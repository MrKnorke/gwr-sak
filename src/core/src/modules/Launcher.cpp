// Launcher: everything around the Guild Wars window itself.
//  * Login screen: the native link list ("create account", "reset password", ...) is replaced by a GWR SAK account
//    menu in the overlay's style, next to a feed of the seasonal events from guildwars.com (picture, dates, text).
//  * The store page of the character select screen is hidden.
//  * The window flashes in the task bar (or comes to the front) on zoning, trade requests, cinematics, a party
//    member pinging your name and quest updates.
//  * The window title shows the logged-in character.
#include "BuiltinModules.h"

#include "LauncherLogic.h"
#include "../game/Http.h"
#include "../game/WikiImages.h"

#include <gwr/I18n.h>
#include <gwr/Log.h>
#include <gwr/Paths.h>
#include <gwr/TextUtil.h>
#include <gwr/sdk/ModuleBase.h>
#include <gwr/ui/Theme.h>
#include <gwr/ui/Widgets.h>

#include <GWCA/Constants/Constants.h>
#include <GWCA/Context/PreGameContext.h>
#include <GWCA/GameEntities/Frame.h>
#include <GWCA/Managers/ChatMgr.h>
#include <GWCA/Managers/GameThreadMgr.h>
#include <GWCA/Managers/MapMgr.h>
#include <GWCA/Managers/PlayerMgr.h>
#include <GWCA/Managers/UIMgr.h>

#include <Windows.h>
#include <shellapi.h>

#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <cmath>
#include <ctime>
#include <filesystem>
#include <fstream>
#include <map>
#include <memory>
#include <mutex>
#include <optional>
#include <set>
#include <thread>

namespace gwr::core {

inline namespace launcher_impl {

namespace ui_color = gwr::ui::color;

constexpr const char* kRegisterUrl = "https://account.arena.net/register";
constexpr const char* kPasswordUrl = "https://account.arena.net/password-reset";

// What happens on an event: nothing, the task bar button flashes, or the window comes to the front.
enum Reaction { kOff = 0, kFlash = 1, kFront = 2 };

struct LauncherSettings {
    bool login_screen = true;
    bool events_feed = true;  // announcements panel on the login screen
    bool hide_store = true;
    bool title_with_character = true;
    int on_zoning = kFlash;
    int on_trade = kFlash;
    int on_cinematic = kFlash;
    int on_name_ping = kFlash;
    int on_quest = kFlash;
};

struct Node {
    GW::UI::Frame* frame = nullptr;
    int parent = -1;
    int depth = 0;
    bool visible = false;
    launcher::Rect rect;
};

void Walk(GW::UI::Frame* frame, int depth, int parent, GW::UI::Frame* root, std::vector<Node>& out)
{
    if (!frame || depth > 14 || out.size() > 3000) return;
    Node n;
    n.frame = frame;
    n.parent = parent;
    n.depth = depth;
    n.visible = frame->IsVisible();
    const auto tl = frame->position.GetTopLeftOnScreen(root);
    const auto br = frame->position.GetBottomRightOnScreen(root);
    n.rect = {tl.x, tl.y, br.x, br.y};
    const int index = static_cast<int>(out.size());
    out.push_back(n);
    auto* link = frame->relation.children.Get();
    for (int guard = 0; link && guard < 512; ++guard) {
        GW::UI::FrameRelation* rel = link->Next();
        if (!rel) break;
        Walk(rel->GetFrame(), depth + 1, index, root, out);
        link = link->NextLink();
    }
}

std::vector<Node> CollectPregameFrames()
{
    std::vector<Node> nodes;
    const GW::PreGameContext* ctx = GW::GetPreGameContext();
    GW::UI::Frame* root = ctx ? GW::UI::GetFrameById(ctx->frame_id) : nullptr;
    if (root) Walk(root, 0, -1, root, nodes);
    if (nodes.size() < 8) {
        nodes.clear();
        GW::UI::Frame* main_root = GW::UI::GetRootFrame();
        if (main_root) Walk(main_root, 0, -1, main_root, nodes);
    }
    return nodes;
}

launcher::MonthDay Today()
{
    const std::time_t t = std::time(nullptr);
    std::tm lt{};
    localtime_s(&lt, &t);
    return {lt.tm_mon + 1, lt.tm_mday};
}

void OpenUrl(const std::string& url)
{
    ShellExecuteW(nullptr, L"open", text::Widen(url).c_str(), nullptr, nullptr, SW_SHOWNORMAL);
}

std::string ReadFile(const std::filesystem::path& path)
{
    std::ifstream in(path, std::ios::binary);
    return std::string(std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>());
}

// Events as fetched by the worker thread; shared so the worker never touches the module itself.
struct FeedState {
    std::mutex mutex;
    std::vector<launcher::Event> events;
    bool loaded = false;   // events from the page or from the cache
    bool offline = false;  // last fetch failed
    i18n::Language language = i18n::Language::English;
    std::chrono::steady_clock::time_point fetched_at{};
    std::atomic<bool> busy{false};
};

class Launcher final : public sdk::ModuleBase<LauncherSettings> {
public:
    Launcher() : ModuleBase("launcher") {}

    void __cdecl Initialize() override
    {
        hwnd_ = static_cast<HWND>(sdk::Host().game_window());
        if (hwnd_) {
            wchar_t title[256]{};
            GetWindowTextW(hwnd_, title, 256);
            original_title_ = title;
        }
        const auto after_game = 0x8000;
        GW::UI::RegisterUIMessageCallback(&hook_, GW::UI::UIMessage::kTradeSessionStart,
                                          [this](GW::HookStatus*, GW::UI::UIMessage, void*, void*) { React(settings_.on_trade); }, after_game);
        for (const auto message : {GW::UI::UIMessage::kQuestAdded, GW::UI::UIMessage::kQuestDetailsChanged}) {
            GW::UI::RegisterUIMessageCallback(&hook_, message,
                                              [this](GW::HookStatus*, GW::UI::UIMessage, void*, void*) { React(settings_.on_quest); }, after_game);
        }
        GW::UI::RegisterUIMessageCallback(&hook_, GW::UI::UIMessage::kPlayerChatMessage, [this](GW::HookStatus* status, GW::UI::UIMessage, void* wparam, void*) { OnChat(status, wparam); }, after_game);
        GW::UI::RegisterFrameUIMessageCallback(
            &layout_entry_, GW::UI::UIMessage::kSetLayout,
            [this](GW::HookStatus*, const GW::UI::Frame* frame, GW::UI::UIMessage, void*, void*) { OnLayout(frame); }, 0x4000);
        GW::UI::RegisterUIMessageCallback(&hook_, GW::UI::UIMessage::kGetPreGameContext_Value0,
                                          [this](GW::HookStatus*, GW::UI::UIMessage, void*, void*) { if (settings_.hide_store) HideStore(); }, after_game);
    }

    void __cdecl Terminate() override
    {
        GW::UI::RemoveUIMessageCallback(&hook_);
        GW::UI::RemoveFrameUIMessageCallback(&layout_entry_);
        RestoreLinks();
        RestoreTitle();
        if (worker_.joinable()) worker_.join();
    }

    void __cdecl Update(float dt) override
    {
        const bool pregame = GW::GetPreGameContext() != nullptr;
        if (pregame) {
            loaded_ = false;
            if (settings_.hide_store) HideStore();
            scan_timer_ -= dt;
            if (scan_timer_ <= 0.0f) {
                scan_timer_ = 0.5f;
                if (settings_.login_screen) ScanLoginScreen();
                else RestoreLinks();
                if (!login_form_seen_) HideCharSelectAnnouncements();
                if (settings_.login_screen && !login_form_seen_ && GW::GetPreGameContext()->chars.size() > 0) MoveCharInfo();
                if (settings_.hide_store && !login_form_seen_ && !GW::UI::GetFrameByLabel(L"Purchase")) HideStoreByShape();
            }
            if (dump_requested_.exchange(false)) DumpFrames();
            // Character select: dump once so the store tile can be told apart from the other frames. The character
            // count is filled while the login form is still up, so wait until the form is gone.
            if (login_form_seen_) char_dump_wait_ = 3.0f;
            else if (const GW::PreGameContext* ctx = GW::GetPreGameContext();
                     !char_dumped_ && ctx && (login_form_ever_seen_ || (ctx->chars.size() > 0 && ctx->chars.size() < 64))) {
                char_dump_wait_ -= dt;
                if (char_dump_wait_ <= 0.0f) {
                    char_dumped_ = true;
                    log::Info("[launcher] character select: {} characters, Purchase frame {}", ctx->chars.size(), GW::UI::GetFrameByLabel(L"Purchase") ? "found" : "not found");
                    DumpFrames();
                }
            }
            if (!auto_dumped_) {
                dump_wait_ -= dt;
                const GW::PreGameContext* ctx = GW::GetPreGameContext();
                if (dump_wait_ <= 0.0f) {
                    const size_t count = CollectPregameFrames().size();
                    log::Info("[launcher] login screen: pregame context {}, characters {}, frames {}", ctx != nullptr, ctx ? ctx->chars.size() : 0, count);
                    dump_wait_ = 3.0f;
                    if (count > 0) {
                        auto_dumped_ = true;
                        DumpFrames();
                    }
                }
            }
            return;
        }
        if (!links_.ids.empty() || !orig_.empty() || !announcement_ids_.empty()) {
            links_.ids.clear();
            orig_.clear();
            announcement_ids_.clear();
            label_set_.clear();
            layout_ticks_ = 0;
            button_rel_.reset();
            std::scoped_lock lock(links_mutex_);
            links_shared_ = {};
            layout_shared_ = {};
        }
        UpdateTitle(dt);
        WatchGame();
    }

    void __cdecl Draw(bool*) override
    {
        const GW::PreGameContext* pregame = GW::GetPreGameContext();
        // The events feed belongs to the login screen only, i.e. while the login form is found. PreGameContext.chars
        // is no signal: it is already filled on the login screen and read empty on character select (2026-12-16).
        if (!settings_.login_screen || !settings_.events_feed || !pregame || !login_form_seen_) return;
        const ImGuiViewport* vp = ImGui::GetMainViewport();
        EnsureFeed();
        DrawFeed(vp);
    }

    void __cdecl DrawSettings() override
    {
        bool c = false;
        ImGui::SeparatorText(TR("Login screen"));
        c |= ImGui::Checkbox(TR("New login screen (centered login form, events feed)"), &settings_.login_screen);
        ImGui::BeginDisabled(!settings_.login_screen);
        ImGui::Indent();
        c |= ImGui::Checkbox(TR("Show announcements"), &settings_.events_feed);
        ui::HelpTooltip(TR("The events feed beside the login form. Off: no announcements at all, neither ours nor the game's."));
        ImGui::Unindent();
        ImGui::EndDisabled();
        c |= ImGui::Checkbox(TR("Hide the store message on the character select screen"), &settings_.hide_store);
        if (ImGui::SmallButton(TR("Refresh events"))) feed_refresh_ = true;
        ImGui::SameLine();
        if (ImGui::SmallButton(TR("Write login frames to the log"))) dump_requested_ = true;
        ImGui::TextDisabled("%s", TR("The log button helps when the game's link list is not recognized: it lists every frame of the login screen."));

        ImGui::SeparatorText(TR("Game window"));
        c |= ImGui::Checkbox(TR("Window title shows the logged-in character"), &settings_.title_with_character);
        if (!settings_.title_with_character) RestoreTitle();
        ImGui::TextDisabled("%s", TR("Task bar button flashes or the window comes to the front when:"));
        const char* const items[] = {"Nothing", "Flash task bar", "Bring to front"};
        const auto translated = i18n::TrArray(items);
        auto reaction = [&](const char* label, int* value) {
            ImGui::SetNextItemWidth(170.0f * sdk::Scale());
            c |= ImGui::Combo(label, value, translated.data(), static_cast<int>(translated.size()));
        };
        reaction(TR("A map has loaded##r_zoning"), &settings_.on_zoning);
        reaction(TR("A player starts a trade with you##r_trade"), &settings_.on_trade);
        reaction(TR("A cinematic starts or ends##r_cine"), &settings_.on_cinematic);
        reaction(TR("A party member pings your name##r_ping"), &settings_.on_name_ping);
        reaction(TR("A quest is added or updated##r_quest"), &settings_.on_quest);
        if (c) RequestSave();
    }

private:
    // --- window: flash, front, title -----------------------------------------------------

    void React(int reaction)
    {
        if (reaction == kOff || !hwnd_) return;
        if (reaction == kFront) {
            if (IsIconic(hwnd_)) ShowWindow(hwnd_, SW_RESTORE);
            SetForegroundWindow(hwnd_);
            if (GetForegroundWindow() == hwnd_) return;
        }
        if (GetForegroundWindow() == hwnd_) return;
        FLASHWINFO info{sizeof(info), hwnd_, FLASHW_TRAY | FLASHW_TIMERNOFG, 5, 0};
        FlashWindowEx(&info);
    }

    // A party member pinging your name: "I'm following X" / "I'm targeting X" in group chat.
    void OnChat(GW::HookStatus* status, void* wparam)
    {
        if (status->blocked || settings_.on_name_ping == kOff || !wparam) return;
        const auto* packet = static_cast<GW::UI::UIPacket::kPlayerChatMessage*>(wparam);
        if (packet->channel != GW::Chat::Channel::CHANNEL_GROUP || !packet->message) return;
        if (*packet->message != 0x778 && *packet->message != 0x781) return;
        const std::wstring message = packet->message;
        size_t begin = message.find(L"\xba9\x107");
        if (begin == std::wstring::npos) return;
        begin += 2;
        const size_t end = message.find(L'\x1', begin);
        if (end == std::wstring::npos) return;
        const wchar_t* me = GW::PlayerMgr::GetPlayerName();
        if (me && *me && message.substr(begin, end - begin) == me) React(settings_.on_name_ping);
    }

    // Map loaded and cinematic start/end are polled; both are plain game state.
    void WatchGame()
    {
        const bool loaded = GW::Map::GetIsMapLoaded();
        if (loaded && !loaded_ && seen_map_) React(settings_.on_zoning);
        if (loaded) seen_map_ = true;
        loaded_ = loaded;
        const bool cinematic = GW::Map::GetIsInCinematic();
        if (cinematic != in_cinematic_) {
            in_cinematic_ = cinematic;
            React(settings_.on_cinematic);
        }
    }

    void UpdateTitle(float dt)
    {
        title_timer_ -= dt;
        if (title_timer_ > 0.0f || !hwnd_ || !settings_.title_with_character || !GW::Map::GetIsMapLoaded()) return;
        title_timer_ = 1.0f;
        const wchar_t* name = GW::PlayerMgr::GetPlayerName();
        if (!name || !*name) return;
        wchar_t current[256]{};
        GetWindowTextW(hwnd_, current, 256);
        // DefWindowProc, not SetWindowText: the game's window procedure would take the message first.
        if (wcscmp(current, name) != 0) DefWindowProcW(hwnd_, WM_SETTEXT, 0, reinterpret_cast<LPARAM>(name));
    }

    void RestoreTitle()
    {
        if (!hwnd_ || original_title_.empty()) return;
        wchar_t current[256]{};
        GetWindowTextW(hwnd_, current, 256);
        const wchar_t* name = GW::PlayerMgr::GetPlayerName();
        if (name && wcscmp(current, name) == 0) DefWindowProcW(hwnd_, WM_SETTEXT, 0, reinterpret_cast<LPARAM>(original_title_.c_str()));
    }

    // --- login screen frames -------------------------------------------------------------

    // As GWToolbox does it (GameSettings, hide_store_page_on_char_select): the frame labelled "Purchase".
    static void HideStore()
    {
        if (GW::UI::Frame* store = GW::UI::GetFrameByLabel(L"Purchase")) GW::UI::SetFrameVisible(store, false);
    }

    // Fallback when the "Purchase" label is not found (it was not in the 2026-12-16 log): on character select the store
    // carousel ("Guild-Wars-Wiki anzeigen", Discord, page dots) is the outermost visible frame in the top right corner;
    // older clients put it bottom right. Only called while the login form is not on screen.
    void HideStoreByShape()
    {
        const std::vector<Node> nodes = CollectPregameFrames();
        if (nodes.size() < 8) return;
        const float root_w = nodes[0].rect.right - nodes[0].rect.left;
        const float root_h = nodes[0].rect.Height();
        if (root_w < 100.0f || root_h < 100.0f) return;
        std::vector<char> under(nodes.size(), 0);
        for (size_t i = 1; i < nodes.size(); ++i) {
            const Node& n = nodes[i];
            if (n.parent >= 0 && under[static_cast<size_t>(n.parent)]) {
                under[i] = 1;
                continue;
            }
            if (!n.visible) continue;
            const float w = n.rect.right - n.rect.left, h = n.rect.Height();
            if (w < root_w * 0.04f || w > root_w * 0.3f || h < root_h * 0.04f || h > root_h * 0.4f) continue;
            const bool right = n.rect.left >= root_w * 0.7f && n.rect.right >= root_w * 0.9f;
            const bool top = n.rect.top <= root_h * 0.12f;
            const bool bottom = n.rect.top >= root_h * 0.75f && n.rect.bottom < root_h * 0.96f;  // not the bottom bar
            if (!right || (!top && !bottom)) continue;
            under[i] = 1;
            if (store_logs_ < 4) {
                ++store_logs_;
                log::Info("[launcher] store hidden by shape: frame {} rect={:.0f},{:.0f} {:.0f}x{:.0f}", n.frame->frame_id, n.rect.left, n.rect.top, w, h);
            }
            GW::UI::SetFrameVisible(n.frame, false);
        }
    }

    // The announcements panel on the right of the character select screen: the outermost visible frame that is
    // tall, narrow and hugs the right edge of the screen. Hidden frames drop out of later scans.
    void HideCharSelectAnnouncements()
    {
        const std::vector<Node> nodes = CollectPregameFrames();
        if (nodes.size() < 8) return;
        const float root_w = nodes[0].rect.right - nodes[0].rect.left;
        const float root_h = nodes[0].rect.Height();
        if (root_w < 100.0f || root_h < 100.0f) return;
        std::vector<char> under_match(nodes.size(), 0);
        for (size_t i = 1; i < nodes.size(); ++i) {
            const Node& n = nodes[i];
            const int p = n.parent;
            if (p >= 0 && under_match[static_cast<size_t>(p)]) {
                under_match[i] = 1;
                continue;
            }
            if (!n.visible) continue;
            const float w = n.rect.right - n.rect.left, h = n.rect.Height();
            if (w < root_w * 0.08f || w > root_w * 0.25f || h < root_h * 0.6f || h > root_h * 0.98f) continue;
            if (n.rect.left < root_w * 0.75f || n.rect.right < root_w * 0.9f) continue;
            under_match[i] = 1;
            GW::UI::SetFrameVisible(n.frame, false);
        }
    }

    struct Links {
        std::vector<uint32_t> ids;  // frames hidden by us
        bool found = false;
        ImVec2 min{}, max{};
    };

    struct LoginLayout {
        bool active = false;
        float root_w = 1.0f, root_h = 1.0f;
        launcher::Rect green, yellow, red;
    };

    // The login form as the game builds it: a panel holding a container with two labels, two edit fields and two
    // check boxes, a button and below it the link rows. Beside the panel sits the announcements panel.
    struct LoginForm {
        size_t panel = 0, button = 0;
        std::array<size_t, 6> leaf{};  // label, field, check, label, field, check
        std::vector<size_t> links;
        std::vector<size_t> announcements;
    };

    static std::optional<LoginForm> FindLoginForm(const std::vector<Node>& nodes)
    {
        if (nodes.size() < 12) return std::nullopt;
        std::vector<int> visible_children(nodes.size(), 0);
        for (const Node& n : nodes) {
            if (n.parent >= 0 && n.visible) ++visible_children[static_cast<size_t>(n.parent)];
        }
        std::vector<int> leaves_below(nodes.size(), 0);
        std::vector<size_t> leaves;
        for (size_t i = 0; i < nodes.size(); ++i) {
            const Node& n = nodes[i];
            if (!n.visible || visible_children[i] != 0 || n.rect.Height() <= 0 || n.rect.right <= n.rect.left) continue;
            leaves.push_back(i);
            for (int a = n.parent, guard = 0; a >= 0 && guard < 16; a = nodes[static_cast<size_t>(a)].parent, ++guard) ++leaves_below[static_cast<size_t>(a)];
        }
        size_t container = nodes.size();
        for (size_t i = 0; i < nodes.size() && container == nodes.size(); ++i) {
            if (nodes[i].visible && leaves_below[i] == 6) container = i;
        }
        if (container == nodes.size()) return std::nullopt;

        std::vector<size_t> six;
        for (const size_t leaf : leaves) {
            for (int a = nodes[leaf].parent, guard = 0; a >= 0 && guard < 16; a = nodes[static_cast<size_t>(a)].parent, ++guard) {
                if (static_cast<size_t>(a) == container) {
                    six.push_back(leaf);
                    break;
                }
            }
        }
        if (six.size() != 6) return std::nullopt;
        std::ranges::sort(six, [&](size_t a, size_t b) { return nodes[a].rect.top < nodes[b].rect.top; });
        const auto width = [&](size_t i) { return nodes[i].rect.right - nodes[i].rect.left; };
        for (size_t k = 0; k < 6; ++k) {
            const bool wide = width(six[k]) >= 200.0f;
            const bool want_wide = k % 3 != 2;
            if (wide != want_wide) return std::nullopt;
        }

        LoginForm form;
        for (size_t k = 0; k < 6; ++k) form.leaf[k] = six[k];
        std::vector<char> in_chain(nodes.size(), 0);
        in_chain[container] = 1;
        size_t panel = nodes.size();
        for (int a = nodes[container].parent, guard = 0; a >= 0 && guard < 8 && panel == nodes.size(); a = nodes[static_cast<size_t>(a)].parent, ++guard) {
            const size_t ai = static_cast<size_t>(a);
            for (size_t i = 0; i < nodes.size(); ++i) {
                if (nodes[i].parent != a || !nodes[i].visible || in_chain[i]) continue;
                const float w = width(i), h = nodes[i].rect.Height();
                if (w >= 60.0f && w <= 260.0f && h >= 22.0f && h <= 64.0f) {
                    form.button = i;
                    panel = ai;
                    break;
                }
            }
            in_chain[ai] = 1;
        }
        if (panel == nodes.size()) return std::nullopt;
        form.panel = panel;
        const launcher::Rect& button = nodes[form.button].rect;
        for (size_t i = 0; i < nodes.size(); ++i) {
            if (nodes[i].parent != static_cast<int>(panel) || !nodes[i].visible || i == form.button || in_chain[i]) continue;
            if (nodes[i].rect.Height() > 0 && nodes[i].rect.Height() <= 24.0f && nodes[i].rect.top > button.bottom - 2.0f) form.links.push_back(i);
        }
        const int outer = nodes[panel].parent;
        const float root_w = nodes[0].rect.right - nodes[0].rect.left;
        for (size_t i = 0; outer >= 0 && i < nodes.size(); ++i) {
            if (nodes[i].parent != outer || i == panel || !nodes[i].visible) continue;
            const float w = width(i), h = nodes[i].rect.Height();
            if (w >= 200.0f && h >= 150.0f && w < root_w * 0.9f) form.announcements.push_back(i);
        }
        return form;
    }

    static bool Near(const launcher::Rect& r, const launcher::Rect& t)
    {
        return std::fabs(r.left - t.left) < 2.5f && std::fabs(r.top - t.top) < 2.5f && std::fabs(r.right - t.right) < 2.5f && std::fabs(r.bottom - t.bottom) < 2.5f;
    }

    // Where every frame of the login form goes, in screen pixels (the root frame is at 0,0).
    struct Geometry {
        launcher::Rect panel, button, yellow, red;
        std::array<launcher::Rect, 6> leaf;
    };

    static Geometry MakeGeometry(float root_w, float root_h)
    {
        const float k = root_h / 1440.0f;
        const float pad = 56.0f * k, gap = 20.0f * k, check_w = 120.0f * k, field_h = 34.0f * k, label_h = 18.0f * k, button_h = 46.0f * k;
        const float panel_w = 720.0f * k, panel_h = 322.0f * k;
        const float field_w = panel_w - 2.0f * pad - gap - check_w;
        const float left = (root_w - panel_w) * 0.5f;
        const float top = (root_h - panel_h) * 0.42f;
        const float x0 = left + pad;
        const float field_y[2] = {top + 68.0f * k, top + 154.0f * k};
        const float label_y[2] = {top + 44.0f * k, top + 130.0f * k};
        const float button_y = top + 232.0f * k;
        const float button_w = 190.0f * k;
        const float btn_x0 = left + (panel_w - (3.0f * button_w + 2.0f * gap)) * 0.5f;  // the three buttons sit centred in the panel
        const float check_x = x0 + field_w + gap;
        Geometry g;
        g.panel = {left, top, left + panel_w, top + panel_h};
        for (int row = 0; row < 2; ++row) {
            const float check_y = field_y[row] + (field_h - label_h) * 0.5f;
            g.leaf[static_cast<size_t>(row) * 3] = {x0, label_y[row], x0 + field_w, label_y[row] + label_h};
            g.leaf[static_cast<size_t>(row) * 3 + 1] = {x0, field_y[row], x0 + field_w, field_y[row] + field_h};
            g.leaf[static_cast<size_t>(row) * 3 + 2] = {check_x, check_y, check_x + check_w, check_y + label_h};
        }
        g.button = {btn_x0, button_y, btn_x0 + button_w, button_y + button_h};
        g.yellow = {btn_x0 + button_w + gap, button_y, btn_x0 + 2.0f * button_w + gap, button_y + button_h};
        g.red = {btn_x0 + 2.0f * (button_w + gap), button_y, btn_x0 + 3.0f * button_w + 2.0f * gap, button_y + button_h};
        return g;
    }

    static launcher::Rect CenteredRect(float root_w, float root_h, float w, float h)
    {
        const float l = std::round((root_w - w) * 0.5f), t = std::round((root_h - h) * 0.5f);
        return {l, t, l + w, t + h};
    }

    float root_h_ = 0.0f;

    // Lays a frame on the screen rect (x0,y0)-(x1,y1). The rect for SetFramePosition is the frame's position moved by
    // the screen offset, scaled by the frame's own position/screen size ratio (y may point up).
    bool Place(GW::UI::Frame* f, const launcher::Rect& cur, const launcher::Rect& to)
    {
        const auto& p = f->position;
        const float pw = p.right - p.left;
        const float ph = p.bottom - p.top;
        const float cw = cur.right - cur.left;
        const float ch = cur.bottom - cur.top;
        if (cw < 1.0f || ch < 1.0f) return false;
        if (std::fabs(pw) < 0.5f || std::fabs(ph) < 0.5f) {
            // Frames the game lays out by anchors keep left/bottom/right/top at 0 (seen on the login panel). Their
            // live rect then lives in content_*/screen_*: pass the wanted rect in that content space (y up).
            if (root_h_ < 1.0f) return false;
            const bool y_up = p.screen_top > p.screen_bottom;
            const float il = p.content_left - p.screen_left, ir = p.content_right - p.screen_right;
            const float ib = p.content_bottom - p.screen_bottom, it = p.content_top - p.screen_top;
            float rect[4];
            if (y_up) {
                rect[0] = to.left + il;
                rect[1] = (root_h_ - to.bottom) + ib;
                rect[2] = to.right + ir;
                rect[3] = (root_h_ - to.top) + it;
            }
            else {
                rect[0] = to.left + il;
                rect[1] = to.bottom + ib;
                rect[2] = to.right + ir;
                rect[3] = to.top + it;
            }
            GW::UI::SetFramePosition(f, GW::UI::FrameLayoutMode_StretchWidth | GW::UI::FrameLayoutMode_StretchHeight, rect);
            if (place_logs_ < 12) {
                ++place_logs_;
                log::Info("[launcher] Place(anchored) frame {}: {:.0f},{:.0f} -> {:.0f},{:.0f}, now {:.0f},{:.0f}", f->frame_id, cur.left, cur.top, to.left, to.top,
                          f->position.GetTopLeftOnScreen(f).x, f->position.GetTopLeftOnScreen(f).y);
            }
            return true;
        }
        orig_.try_emplace(f->frame_id, std::array<float, 4>{p.left, p.bottom, p.right, p.top});
        const float kx = cw / pw;
        const float ky = ch / ph;
        float rect[4] = {p.left + (to.left - cur.left) / kx, p.bottom + (to.bottom - cur.bottom) / ky, p.right + (to.right - cur.right) / kx,
                         p.top + (to.top - cur.top) / ky};
        GW::UI::SetFramePosition(f, GW::UI::FrameLayoutMode_StretchWidth | GW::UI::FrameLayoutMode_StretchHeight, rect);
        if (place_logs_ < 12) {
            ++place_logs_;
            log::Info("[launcher] Place frame {}: {:.0f},{:.0f} -> {:.0f},{:.0f}, now {:.0f},{:.0f}", f->frame_id, cur.left, cur.top, to.left, to.top,
                      f->position.GetTopLeftOnScreen(f).x, f->position.GetTopLeftOnScreen(f).y);
        }
        return true;
    }

    // Moves a frame to `to` using its current, live screen rect.
    void PlaceLive(const GW::UI::Frame* root, uint32_t id, const launcher::Rect& to)
    {
        GW::UI::Frame* f = GW::UI::GetFrameById(id);
        if (!f || !f->IsCreated() || f->IsBeingDestroyed()) return;
        const auto tl = f->position.GetTopLeftOnScreen(root);
        const auto br = f->position.GetBottomRightOnScreen(root);
        const launcher::Rect cur{tl.x, tl.y, br.x, br.y};
        if (!Near(cur, to)) Place(f, cur, to);
    }

    // The game's own layout of a container has just run: put the login form where we want it. SetFramePosition is
    // meant for this moment (a container placing its children); anywhere else the next layout pass undoes it.
    void OnLayout(const GW::UI::Frame* frame)
    {
        if (!ids_.valid || !settings_.login_screen || in_layout_ || !frame || !GW::GetPreGameContext()) return;
        const uint32_t id = frame->frame_id;
        // The check boxes stay where the game puts them (under their field): moving them through the anchored
        // Place sent them off screen (2274,-550 in the 2026-12-16 log), and the form was no longer found.
        if (id != ids_.parent) return;  // only the panel is moved (native size); its children follow it
        if (layout_hook_logs_ < 12) {
            ++layout_hook_logs_;
            log::Info("[launcher] kSetLayout hook fired for frame {}", id);
        }
        const GW::UI::Frame* root = GW::UI::GetFrameById(ids_.root);
        if (!root) return;
        const auto br = root->position.GetBottomRightOnScreen(root);
        root_h_ = br.y;
        GW::UI::Frame* panel = GW::UI::GetFrameById(ids_.panel);
        if (!panel || !panel->IsCreated() || panel->IsBeingDestroyed()) return;
        const auto tl = panel->position.GetTopLeftOnScreen(root);
        const auto pbr = panel->position.GetBottomRightOnScreen(root);
        const float w = pbr.x - tl.x, h = pbr.y - tl.y;
        if (w < 1.0f || h < 1.0f) return;
        const launcher::Rect to = CenteredRect(br.x, br.y, w, h);
        in_layout_ = true;
        PlaceLive(root, ids_.panel, to);
        in_layout_ = false;
    }

    // Fallback when the layout hook never gets to place the form: shift the native panel and everything below it by
    // writing the frame positions directly. Returns true once the panel sits at the target.
    bool CenterPanel(const std::vector<Node>& nodes, const LoginForm& form, float root_w, float root_h)
    {
        const launcher::Rect& pr = nodes[form.panel].rect;
        const float dx = (root_w - (pr.right - pr.left)) * 0.5f - pr.left;
        const float dy = (root_h - pr.Height()) * 0.42f - pr.top;
        if (std::fabs(dx) < 1.5f && std::fabs(dy) < 1.5f) return true;
        const auto& pp = nodes[form.panel].frame->position;
        // Screen y may run up or down; compare with the measured rect to find out.
        const bool y_down = std::fabs(pp.screen_top - pr.top) < std::fabs(pp.screen_top - (root_h - pr.top));
        const float sdy = y_down ? dy : -dy;
        if (place_logs_ < 12) {
            ++place_logs_;
            log::Info("[launcher] panel pos l={:.1f} b={:.1f} r={:.1f} t={:.1f} content {:.1f},{:.1f},{:.1f},{:.1f} screen {:.1f},{:.1f},{:.1f},{:.1f} scale {:.2f} view {:.0f}x{:.0f} y_down={}",
                      pp.left, pp.bottom, pp.right, pp.top, pp.content_left, pp.content_bottom, pp.content_right, pp.content_top, pp.screen_left, pp.screen_bottom,
                      pp.screen_right, pp.screen_top, pp.scale_factor, pp.viewport_width, pp.viewport_height, y_down);
        }
        for (size_t i = 0; i < nodes.size(); ++i) {
            bool below = i == form.panel;
            for (int a = nodes[i].parent, guard = 0; !below && a >= 0 && guard < 16; a = nodes[static_cast<size_t>(a)].parent, ++guard) below = static_cast<size_t>(a) == form.panel;
            if (!below) continue;
            auto& p = nodes[i].frame->position;
            p.screen_left += dx;
            p.screen_right += dx;
            p.screen_top += sdy;
            p.screen_bottom += sdy;
            if (i == form.panel) {
                const float cw = pr.right - pr.left, ch = pr.Height();
                if (cw > 1.0f && ch > 1.0f) {
                    const float sx = (p.right - p.left) / cw;
                    const float sy = (p.bottom - p.top) / ch;
                    p.left += dx * sx;
                    p.right += dx * sx;
                    p.top += dy * sy;
                    p.bottom += dy * sy;
                }
            }
        }
        GW::UI::TriggerFrameRedraw(nodes[form.panel].frame);
        return false;
    }

    // Puts each "merken" check box right of its edit field (translation by direct position writes, like CenterPanel).
    void MoveChecks(const std::vector<Node>& nodes, const LoginForm& form, float root_h)
    {
        for (const int row : {0, 1}) {
            const Node& field = nodes[form.leaf[static_cast<size_t>(row) * 3 + 1]];
            const Node& check = nodes[form.leaf[static_cast<size_t>(row) * 3 + 2]];
            const float k = root_h / 1440.0f;
            const float to_left = field.rect.right + 12.0f * k;
            const float to_top = field.rect.top + (field.rect.Height() - check.rect.Height()) * 0.5f;
            const float dx = to_left - check.rect.left;
            const float dy = to_top - check.rect.top;
            if (std::fabs(dx) < 1.5f && std::fabs(dy) < 1.5f) continue;
            auto& p = check.frame->position;
            const bool y_down = std::fabs(p.screen_top - check.rect.top) < std::fabs(p.screen_top - (root_h - check.rect.top));
            p.screen_left += dx;
            p.screen_right += dx;
            p.screen_top += y_down ? dy : -dy;
            p.screen_bottom += y_down ? dy : -dy;
            const float cw = check.rect.right - check.rect.left, ch = check.rect.Height();
            if (cw > 1.0f && ch > 1.0f) {
                const float sx = (p.right - p.left) / cw;
                const float sy = (p.bottom - p.top) / ch;
                p.left += dx * sx;
                p.right += dx * sx;
                p.top += dy * sy;
                p.bottom += dy * sy;
            }
            GW::UI::TriggerFrameRedraw(check.frame);
        }
    }

    // Character select: the info block of the highlighted character (name, profession, campaign, level, location) sits
    // in the top left corner. Found by shape (2026-12-16 log: frame 54, 256x140 at 0,36, six text children); it is moved
    // down to the vertical middle of the screen and keeps its left edge. Same direct position writes as MoveChecks.
    void MoveCharInfo()
    {
        const std::vector<Node> nodes = CollectPregameFrames();
        if (nodes.size() < 8) return;
        const float root_w = nodes[0].rect.right - nodes[0].rect.left;
        const float root_h = nodes[0].rect.Height();
        if (root_w < 100.0f || root_h < 100.0f) return;
        for (size_t i = 1; i < nodes.size(); ++i) {
            const Node& n = nodes[i];
            if (n.depth != 2 || !n.visible) continue;
            const float w = n.rect.right - n.rect.left, h = n.rect.Height();
            if (n.rect.left > root_w * 0.02f || w < root_w * 0.06f || w > root_w * 0.2f || h < root_h * 0.06f || h > root_h * 0.2f) continue;
            int kids = 0;
            for (size_t j = i + 1; j < nodes.size() && nodes[j].depth > n.depth; ++j) kids += nodes[j].parent == static_cast<int>(i) && nodes[j].visible;
            if (kids < 5) continue;
            const float dy = std::round((root_h - h) * 0.5f) - n.rect.top;
            if (std::fabs(dy) < 1.5f) return;
            const bool y_down = std::fabs(n.frame->position.screen_top - n.rect.top) < std::fabs(n.frame->position.screen_top - (root_h - n.rect.top));
            const float sdy = y_down ? dy : -dy;
            for (size_t j = i; j < nodes.size() && (j == i || nodes[j].depth > n.depth); ++j) {
                auto& p = nodes[j].frame->position;
                p.screen_top += sdy;
                p.screen_bottom += sdy;
                const float ch = nodes[j].rect.Height();
                if (ch > 1.0f) {
                    const float sy = (p.bottom - p.top) / ch;
                    p.top += dy * sy;
                    p.bottom += dy * sy;
                }
            }
            GW::UI::TriggerFrameRedraw(n.frame);
            return;
        }
    }

    // Asks the game to lay a frame out again; our hook then puts the form in place.
    static void RequestLayout(uint32_t id, bool send_message)
    {
        GW::UI::Frame* f = GW::UI::GetFrameById(id);
        if (!f || !f->IsCreated()) return;
        GW::UI::TriggerFrameRedraw(f);
        if (!send_message) return;
        const auto& p = f->position;
        GW::UI::UIPacket::kSetLayout packet{p.content_right - p.content_left, std::fabs(p.content_top - p.content_bottom), p.content_left, p.content_bottom,
                                            p.content_right, p.content_top};
        GW::UI::SendFrameUIMessage(f, GW::UI::UIMessage::kSetLayout, &packet);
    }

    void ScanLoginScreen()
    {
        const std::vector<Node> nodes = CollectPregameFrames();
        const std::optional<LoginForm> form = FindLoginForm(nodes);
        login_form_seen_ = form.has_value();
        if (!form) {
            // Character select reuses the frame ids of the login screen: the layout hook must not move them any more
            // (it kept moving frame 12, then the store tile at 2369,50, in the 2026-12-16 log).
            ids_.valid = false;
            return;
        }
        login_form_ever_seen_ = true;
        if (!logged_form_) {
            logged_form_ = true;
            log::Info("[launcher] login form found: panel id={}, {} link rows, {} announcement panels", nodes[form->panel].frame->frame_id, form->links.size(),
                      form->announcements.size());
        }

        // The form itself keeps the game's own look (labels, green button, link list); only the announcements panel
        // (replaced by the events feed) is hidden and the panel is centred.
        for (const size_t i : form->announcements) {
            announcement_ids_.insert(nodes[i].frame->frame_id);
            GW::UI::SetFrameVisible(nodes[i].frame, false);
        }

        // Hide the two bottom link rows ("test my computer", support).
        // Hidden rows drop out of form->links on later scans, so only pick rows while none are stored yet.
        if (links_.ids.empty() && form->links.size() >= 2) {
            std::vector<size_t> rows = form->links;
            std::sort(rows.begin(), rows.end(), [&](size_t a, size_t b) { return nodes[a].rect.top < nodes[b].rect.top; });
            for (size_t k = rows.size() - 2; k < rows.size(); ++k) {
                GW::UI::Frame* lf = nodes[rows[k]].frame;
                const uint32_t id = lf->frame_id;
                if (std::find(links_.ids.begin(), links_.ids.end(), id) == links_.ids.end()) links_.ids.push_back(id);
                GW::UI::SetFrameVisible(lf, false);
            }
        }

        const launcher::Rect& root = nodes[0].rect;
        const float root_w = root.right - root.left;
        const float root_h = root.bottom - root.top;
        root_h_ = root_h;

        const size_t leaf_parent = static_cast<size_t>(nodes[form->leaf[0]].parent);
        ids_.root = nodes[0].frame->frame_id;
        ids_.parent = nodes[static_cast<size_t>(nodes[form->panel].parent)].frame->frame_id;
        ids_.panel = nodes[form->panel].frame->frame_id;
        ids_.leaf_parent = nodes[leaf_parent].frame->frame_id;
        ids_.button = nodes[form->button].frame->frame_id;
        for (size_t i = 0; i < 6; ++i) ids_.leaf[i] = nodes[form->leaf[i]].frame->frame_id;
        ids_.valid = layout_ticks_ < 24;

        const launcher::Rect& pr = nodes[form->panel].rect;
        const launcher::Rect target = CenteredRect(root_w, root_h, pr.right - pr.left, pr.Height());
        // The panel's measured rect is a few pixels inside the rect we place, so compare centres with some slack.
        const bool done = std::fabs((pr.left + pr.right) - (target.left + target.right)) < 12.0f && std::fabs((pr.top + pr.bottom) - (target.top + target.bottom)) < 12.0f;
        if (done) {
            if (layout_ticks_ != -1) log::Info("[launcher] login form centred after {} ticks", layout_ticks_);
            layout_ticks_ = -1;
        }
        else {
            if (layout_ticks_ == -1) layout_ticks_ = 0;  // the game moved it back: try again
            if (layout_ticks_ >= 0 && layout_ticks_ < 24) {
                log::Info("[launcher] layout tick {}: panel {:.0f},{:.0f} {:.0f}x{:.0f} -> {:.0f},{:.0f}", layout_ticks_, pr.left, pr.top, pr.right - pr.left, pr.Height(),
                          target.left, target.top);
                // SetFramePosition only sticks inside the parent's layout pass (hook above); ask for one.
                RequestLayout(ids_.parent, false);
                RequestLayout(ids_.panel, false);
                if (++layout_ticks_ >= 24) log::Warn("[launcher] the login panel did not move, giving up");
            }
        }
    }

    void RestoreAnnouncements()
    {
        for (const uint32_t id : announcement_ids_) {
            GW::UI::Frame* f = GW::UI::GetFrameById(id);
            if (f && f->IsCreated()) GW::UI::SetFrameVisible(f, true);
        }
        announcement_ids_.clear();
    }

    void RestorePositions()
    {
        for (const auto& [id, rect] : orig_) {
            GW::UI::Frame* f = GW::UI::GetFrameById(id);
            if (!f || !f->IsCreated()) continue;
            float copy[4] = {rect[0], rect[1], rect[2], rect[3]};
            GW::UI::SetFramePosition(f, GW::UI::FrameLayoutMode_StretchWidth | GW::UI::FrameLayoutMode_StretchHeight, copy);
        }
        orig_.clear();
        ids_.valid = false;
        std::scoped_lock lock(links_mutex_);
        layout_shared_ = {};
    }

    void RestoreLinks()
    {
        if (GW::UI::Frame* nb = native_button_id_ ? GW::UI::GetFrameById(native_button_id_) : nullptr) {
            if (nb->IsCreated()) GW::UI::SetFrameVisible(nb, true);
        }
        native_button_id_ = 0;
        for (const uint32_t id : links_.ids) {
            GW::UI::Frame* f = GW::UI::GetFrameById(id);
            if (f && f->IsCreated()) GW::UI::SetFrameVisible(f, true);
        }
        links_.ids.clear();
        RestoreAnnouncements();
        RestorePositions();
        label_set_.clear();
        layout_ticks_ = 0;
        std::scoped_lock lock(links_mutex_);
        links_shared_ = {};
        layout_shared_ = {};
    }

    static void DumpFrames()
    {
        const auto nodes = CollectPregameFrames();
        log::Info("[launcher] login frame tree: {} frames", nodes.size());
        for (size_t i = 0; i < nodes.size(); ++i) {
            const Node& n = nodes[i];
            log::Info("[launcher] #{} parent={} depth={} id={} type={} visible={} rect={:.0f},{:.0f} {:.0f}x{:.0f}", i, n.parent, n.depth,
                      n.frame->frame_id, n.frame->type, n.visible, n.rect.left, n.rect.top, n.rect.right - n.rect.left, n.rect.Height());
        }
    }

    // --- events ---------------------------------------------------------------------------

    std::filesystem::path CachePath() const
    {
        return paths::SettingsDir() / (i18n::Current() == i18n::Language::German ? L"launcher_events_de.html" : L"launcher_events_en.html");
    }

    static std::string EventsUrl(i18n::Language language)
    {
        return std::string("https://www.guildwars.com/") + (language == i18n::Language::German ? "de" : "en") + "/events";
    }

    void EnsureFeed()
    {
        const i18n::Language language = i18n::Current();
        bool refetch = false;
        {
            std::scoped_lock lock(feed_->mutex);
            if (!started_ || feed_->language != language) {
                started_ = true;
                feed_->language = language;
                // Show the last page at once, then refresh it.
                const std::string cached = ReadFile(CachePath());
                if (!cached.empty()) {
                    auto events = launcher::ParseEvents(cached, "https://www.guildwars.com", EventsUrl(language));
                    if (!events.empty()) {
                        feed_->events = std::move(events);
                        feed_->loaded = true;
                    }
                }
                refetch = true;
            }
            else if (feed_refresh_ || (std::chrono::steady_clock::now() - feed_->fetched_at > std::chrono::hours(6) && feed_->fetched_at.time_since_epoch().count() != 0)) {
                refetch = true;
            }
        }
        if (!refetch || feed_->busy.exchange(true)) return;
        feed_refresh_ = false;
        if (worker_.joinable()) worker_.join();
        worker_ = std::thread([state = feed_, language, cache = CachePath()] {
            const std::string url = EventsUrl(language);
            const auto response = http::Get(text::Widen(url), 8000);
            std::scoped_lock lock(state->mutex);
            if (response.ok && response.status == 200) {
                auto events = launcher::ParseEvents(response.body, "https://www.guildwars.com", url);
                if (!events.empty()) {
                    std::ofstream(cache, std::ios::binary | std::ios::trunc).write(response.body.data(), static_cast<std::streamsize>(response.body.size()));
                    state->events = std::move(events);
                    state->loaded = true;
                    state->offline = false;
                    state->fetched_at = std::chrono::steady_clock::now();
                    state->busy = false;
                    return;
                }
            }
            state->offline = true;
            state->fetched_at = std::chrono::steady_clock::now();
            state->busy = false;
        });
    }

    // --- drawing --------------------------------------------------------------------------

    static ImU32 Alpha(ImU32 c, float a) { return ui::WithAlpha(c, a); }

    void DrawFeed(const ImGuiViewport* vp)
    {
        const float scale = sdk::Scale();
        const float width = std::min(360.0f * scale, vp->Size.x * 0.3f);
        const ImVec2 pos(vp->Pos.x + vp->Size.x - width - 28.0f * scale, vp->Pos.y + 56.0f * scale);
        const ImVec2 size(width, std::max(240.0f, vp->Size.y - 56.0f * scale - 120.0f * scale));
        ImGui::SetNextWindowPos(pos);
        ImGui::SetNextWindowSize(size);
        ImGui::PushStyleVar(ImGuiStyleVar_WindowRounding, 14.0f * scale);
        ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(12.0f * scale, 12.0f * scale));
        ImGui::PushStyleColor(ImGuiCol_WindowBg, Alpha(ui_color::Background, 0.80f));
        ImGui::PushStyleColor(ImGuiCol_Border, Alpha(ui_color::Hairline, 0.9f));
        const ImGuiWindowFlags flags = ImGuiWindowFlags_NoTitleBar | ImGuiWindowFlags_NoResize | ImGuiWindowFlags_NoMove |
                                       ImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoCollapse |
                                       ImGuiWindowFlags_NoFocusOnAppearing | ImGuiWindowFlags_NoNav;
        if (ImGui::Begin("##launcher_feed", nullptr, flags)) {
            ImDrawList* dl = ImGui::GetWindowDrawList();
            const ImVec2 wp = ImGui::GetWindowPos();
            // Gold accent line along the top edge.
            dl->AddRectFilled(ImVec2(wp.x + 14.0f * scale, wp.y), ImVec2(wp.x + 74.0f * scale, wp.y + 3.0f * scale), ui_color::Accent, 2.0f);

            ImGui::PushFont(sdk::Host().font_bold, 18.0f * scale);
            ImGui::TextUnformatted(TR("Announcements"));
            ImGui::PopFont();
            ImGui::SameLine();
            {
                std::scoped_lock lock(feed_->mutex);
                const char* status = feed_->busy ? TR("updating ...") : feed_->offline ? TR("offline, saved copy") : "";
                ImGui::TextColored(ui::ToVec4(ui_color::TextMuted), "%s", status);
            }
            ImGui::SetCursorPosY(ImGui::GetCursorPosY() + 4.0f * scale);

            std::vector<launcher::Event> events;
            bool loaded;
            {
                std::scoped_lock lock(feed_->mutex);
                events = feed_->events;
                loaded = feed_->loaded;
            }
            launcher::SortForFeed(events, Today());
            // Announcements of the native login screen that the events page does not list: on top, undated.
            {
                const std::string events_url = EventsUrl(i18n::Current());
                // The native announcements have no page of their own: text is fixed, the picture is the Reforged
                // key art (Afterlife) or borrowed from a related event of the events page.
                struct Announcement {
                    const char* slug;
                    const char* title;
                    const char* description;
                    const char* image;         // full URL, or empty
                    const char* image_borrow;  // slug of an event whose picture is used when image is empty
                    const char* url;
                };
                const Announcement announcements[] = {
                    {"announce-afterlife", TR("Guild Wars Afterlife DLC Now Available for Pre-Purchase"),
                     TR("The Afterlife DLC for Guild Wars Reforged can be pre-purchased now. Find out more on the official website."),
                     "https://cdn.arena.net/gw-reforged/main/_app/immutable/assets/og-image.DtNRQMah.jpg", "", "https://www.guildwars.com/"},
                    {"announce-factions-support", TR("Factions Support Bonus"),
                     TR("Bonus rewards for characters supporting the Luxon and Kurzick factions. Details in the game and on the events page."), "",
                     "canthan", nullptr},
                    {"announce-gvg-bonus", TR("Guild versus Guild Bonus"),
                     TR("Bonus rewards for Guild versus Guild battles. Details in the game and on the events page."), "", "dragon", nullptr},
                };
                std::vector<launcher::Event> extra;
                for (const auto& a : announcements) {
                    const std::string slug = a.slug;
                    if (std::ranges::any_of(events, [&](const launcher::Event& e) { return e.slug == slug; })) continue;
                    launcher::Event e;
                    e.slug = slug;
                    e.title = a.title;
                    e.description = a.description;
                    e.url = a.url ? a.url : events_url;
                    e.image_url = a.image;
                    if (e.image_url.empty()) {
                        const std::string borrow = a.image_borrow;
                        for (const auto& other : events) {
                            if (other.slug == borrow) {
                                e.image_url = other.image_url;
                                break;
                            }
                        }
                    }
                    extra.push_back(std::move(e));
                }
                events.insert(events.begin(), extra.begin(), extra.end());
            }
            ImGui::BeginChild("##feed_scroll", ImVec2(0, 0), ImGuiChildFlags_None, ImGuiWindowFlags_NoBackground);
            if (!loaded) {
                ImGui::TextColored(ui::ToVec4(ui_color::TextMuted), "%s", TR("Loading events ..."));
            }
            for (const auto& event : events) DrawEventCard(event, scale);
            ImGui::EndChild();
        }
        ImGui::End();
        ImGui::PopStyleColor(2);
        ImGui::PopStyleVar(2);
    }

    void DrawEventCard(const launcher::Event& event, float scale)
    {
        const ImVec2 origin = ImGui::GetCursorScreenPos();
        const float width = ImGui::GetContentRegionAvail().x;
        const float image_h = width * 0.44f;
        const float pad = 10.0f * scale;
        const float rounding = 10.0f * scale;
        const float wrap = width - 2.0f * pad;

        std::string description = event.description;
        if (description.size() > 170) {
            description.resize(170);
            // Do not cut inside a UTF-8 sequence.
            while (!description.empty() && (static_cast<unsigned char>(description.back()) & 0xC0) == 0x80) description.pop_back();
            description += "...";
        }
        ImFont* bold = sdk::Host().font_bold;
        ImFont* regular = sdk::Host().font_regular;
        const float title_size = 16.0f * scale, small_size = 13.0f * scale;
        ImGui::PushFont(bold, title_size);
        const float title_h = ImGui::CalcTextSize(event.title.c_str(), nullptr, false, wrap).y;
        ImGui::PopFont();
        ImGui::PushFont(regular, small_size);
        const float desc_h = ImGui::CalcTextSize(description.c_str(), nullptr, false, wrap).y;
        const float line_h = ImGui::GetTextLineHeight();
        ImGui::PopFont();
        const float body_h = pad + title_h + 2.0f * scale + line_h + 6.0f * scale + desc_h + pad;
        const float total_h = image_h + body_h;

        ImGui::PushID(event.slug.c_str());
        ImGui::InvisibleButton("##card", ImVec2(width, total_h));
        const bool hovered = ImGui::IsItemHovered();
        const bool clicked = ImGui::IsItemClicked();
        ImGui::PopID();
        if (hovered) ImGui::SetMouseCursor(ImGuiMouseCursor_Hand);
        if (clicked) OpenUrl(event.url);

        ImDrawList* dl = ImGui::GetWindowDrawList();
        const ImVec2 end(origin.x + width, origin.y + total_h);
        dl->AddRectFilled(origin, end, hovered ? ui_color::SurfaceHover : ui_color::SurfaceRaised, rounding);

        // Picture: cover the banner, cropped to its aspect ratio.
        const ImVec2 image_end(origin.x + width, origin.y + image_h);
        const ImTextureID texture = event.image_url.empty() ? ImTextureID{} : wiki_images::Texture(event.image_url);
        if (texture) {
            const ImVec2 source = wiki_images::Size(event.image_url);
            const float target = width / image_h;
            ImVec2 uv0(0, 0), uv1(1, 1);
            if (source.x > 0 && source.y > 0) {
                const float aspect = source.x / source.y;
                if (aspect < target) {
                    const float keep = aspect / target;
                    uv0.y = (1.0f - keep) * 0.5f;
                    uv1.y = uv0.y + keep;
                }
                else {
                    const float keep = target / aspect;
                    uv0.x = (1.0f - keep) * 0.5f;
                    uv1.x = uv0.x + keep;
                }
            }
            dl->AddImageRounded(texture, origin, image_end, uv0, uv1, IM_COL32_WHITE, rounding, ImDrawFlags_RoundTop);
        }
        else {
            dl->AddRectFilled(origin, image_end, Alpha(ui_color::Accent, 0.12f), rounding, ImDrawFlags_RoundTop);
        }
        // Fade into the card at the bottom of the picture.
        dl->AddRectFilledMultiColor(ImVec2(origin.x, image_end.y - image_h * 0.45f), image_end, IM_COL32(0, 0, 0, 0), IM_COL32(0, 0, 0, 0),
                                    Alpha(ui_color::SurfaceRaised, 0.9f), Alpha(ui_color::SurfaceRaised, 0.9f));

        // Badge: running now / starts in N days / ongoing.
        const launcher::MonthDay today = Today();
        std::string badge;
        ImU32 badge_color = ui_color::Info;
        if (event.range) {
            if (launcher::IsActive(*event.range, today)) {
                const int left = launcher::DaysLeft(*event.range, today);
                badge = left == 0 ? TR("Last day") : TRF("Now, {} days left", left);
                badge_color = ui_color::Success;
            }
            else {
                const int days = launcher::DaysUntilStart(*event.range, today);
                badge = days == 1 ? TR("Tomorrow") : TRF("In {} days", days);
                badge_color = ui_color::Accent;
            }
        }
        else {
            badge = TR("Ongoing");
        }
        ImGui::PushFont(bold, 12.0f * scale);
        const ImVec2 badge_size = ImGui::CalcTextSize(badge.c_str());
        const ImVec2 badge_pos(origin.x + 8.0f * scale, origin.y + 8.0f * scale);
        const ImVec2 badge_end(badge_pos.x + badge_size.x + 14.0f * scale, badge_pos.y + badge_size.y + 6.0f * scale);
        dl->AddRectFilled(badge_pos, badge_end, IM_COL32(10, 11, 14, 215), 999.0f);
        dl->AddCircleFilled(ImVec2(badge_pos.x + 7.0f * scale, (badge_pos.y + badge_end.y) * 0.5f), 3.0f * scale, badge_color);
        dl->AddText(ImVec2(badge_pos.x + 14.0f * scale, badge_pos.y + 3.0f * scale), ui_color::Text, badge.c_str());
        ImGui::PopFont();

        float y = image_end.y + pad * 0.6f;
        dl->AddText(bold, title_size, ImVec2(origin.x + pad, y), ui_color::Text, event.title.c_str(), nullptr, wrap);
        y += title_h + 2.0f * scale;
        dl->AddText(regular, small_size, ImVec2(origin.x + pad, y), ui_color::Accent, event.dates.c_str());
        y += line_h + 6.0f * scale;
        dl->AddText(regular, small_size, ImVec2(origin.x + pad, y), ui_color::TextSecondary, description.c_str(), nullptr, wrap);
        if (hovered) dl->AddRect(origin, end, Alpha(ui_color::Accent, 0.55f), rounding, 1.5f * scale);
        ImGui::Dummy(ImVec2(0, 8.0f * scale));
    }

    GW::HookEntry hook_;
    HWND hwnd_ = nullptr;
    std::wstring original_title_;
    float title_timer_ = 0.0f;
    float scan_timer_ = 0.0f;
    bool loaded_ = false;
    bool seen_map_ = false;
    bool in_cinematic_ = false;

    Links links_;  // game thread
    Links links_shared_;
    LoginLayout layout_shared_;
    std::map<uint32_t, std::array<float, 4>> orig_;  // positions of the frames we moved, to put them back
    std::set<uint32_t> announcement_ids_;
    std::set<uint32_t> label_set_;
    int layout_ticks_ = 0;
    std::optional<launcher::Rect> button_rel_;
    uint32_t native_button_id_ = 0;
    std::atomic<bool> login_click_{false};
    bool logged_form_ = false;
    bool login_form_seen_ = false;
    bool in_layout_ = false;
    int layout_hook_logs_ = 0, place_logs_ = 0;
    GW::HookEntry layout_entry_;
    struct LoginIds {
        bool valid = false;
        uint32_t root = 0, parent = 0, panel = 0, leaf_parent = 0, button = 0;
        std::array<uint32_t, 6> leaf{};
    } ids_;
    std::mutex links_mutex_;
    std::atomic<bool> dump_requested_{false};
    bool auto_dumped_ = false;
    bool char_dumped_ = false;
    bool login_form_ever_seen_ = false;
    int store_logs_ = 0;
    float char_dump_wait_ = 2.0f;
    float dump_wait_ = 4.0f;

    std::shared_ptr<FeedState> feed_ = std::make_shared<FeedState>();
    std::thread worker_;
    bool started_ = false;
    bool feed_refresh_ = false;
};

}

sdk::IModule* CreateLauncher()
{
    return new Launcher();
}

}
