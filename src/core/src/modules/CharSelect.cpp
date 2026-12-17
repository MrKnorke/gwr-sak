// Character select: features for the character select screen, so far extra sort orders (class, created, last played).
// "Last played" is written down at every login. "Created" comes from /age, which the module sends
// by itself the first time it sees a character in game and reads from the chat reply.
// The list is a window drawn over the character select; clicking a name selects that character.
#include "BuiltinModules.h"
#include "GameApi.h"
#include "game/GameText.h"
#include "game/GameUtil.h"

#include <gwr/TextUtil.h>
#include <gwr/sdk/ModuleBase.h>
#include <gwr/I18n.h>
#include <gwr/Log.h>

#include <GWCA/Constants/Constants.h>
#include <GWCA/Context/PreGameContext.h>
#include <GWCA/GameContainers/Array.h>
#include <GWCA/GameEntities/Frame.h>
#include <GWCA/Managers/PlayerMgr.h>
#include <GWCA/Managers/UIMgr.h>

#include <algorithm>
#include <chrono>
#include <cstring>
#include <ctime>
#include <format>
#include <map>
#include <mutex>
#include <string>
#include <vector>

namespace gwr::core {

inline namespace char_select_impl {

struct CharRecord {
    int64_t created = 0;      // unix time, from /age
    int64_t last_played = 0;  // unix time of the last login
};

struct CharSelectSettings {
    std::map<std::string, CharRecord> chars;
    int sort = 0;  // 0 alphabetical, 1 class, 2 created, 3 last played
    bool descending = false;
};

int64_t Now()
{
    return std::chrono::duration_cast<std::chrono::seconds>(std::chrono::system_clock::now().time_since_epoch()).count();
}

// Reads "95 Monaten 128 Stunden und 56 Minuten" / "95 months, 128 hours and 56 minutes" into seconds.
// Returns -1 when the text has no time units. Months count as 30.44 days.
int64_t ParseAgeSeconds(const std::string& text)
{
    struct Unit { const char* word; double seconds; };
    static const Unit units[] = {{"monat", 2629800.0}, {"month", 2629800.0}, {"jahr", 31557600.0}, {"year", 31557600.0},
                                 {"woche", 604800.0},  {"week", 604800.0},   {"tag", 86400.0},       {"day", 86400.0},
                                 {"stunde", 3600.0},   {"hour", 3600.0},     {"minute", 60.0},       {"sekunde", 1.0},
                                 {"second", 1.0}};
    std::string low = text;
    std::ranges::transform(low, low.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
    double total = 0.0;
    bool any = false;
    for (size_t i = 0; i < low.size();) {
        if (!std::isdigit(static_cast<unsigned char>(low[i]))) { ++i; continue; }
        size_t j = i;
        double n = 0.0;
        while (j < low.size() && std::isdigit(static_cast<unsigned char>(low[j]))) n = n * 10.0 + (low[j++] - '0');
        while (j < low.size() && low[j] == ' ') ++j;
        for (const auto& u : units) {
            if (low.compare(j, std::strlen(u.word), u.word) == 0) {
                total += n * u.seconds;
                any = true;
                break;
            }
        }
        i = j > i ? j : i + 1;
    }
    return any ? static_cast<int64_t>(total) : -1;
}

struct SelectorChar {
    uint32_t h[8];
    wchar_t name[0x14];
};
struct SelectorContext {
    uint32_t vtable;
    uint32_t frame_id;
    GW::Array<SelectorChar*> chars;
};

GW::UI::Frame* SelectorFrame()
{
    return GW::UI::GetFrameByLabel(L"Selector");
}

SelectorContext* Selector(GW::UI::Frame*& frame)
{
    frame = SelectorFrame();
    if (!frame || !frame->IsVisible()) return nullptr;
    auto* ctx = static_cast<SelectorContext*>(GW::UI::GetFrameContext(frame));
    return (reinterpret_cast<uintptr_t>(ctx) > 0xFFFF && ctx->frame_id == frame->frame_id) ? ctx : nullptr;
}

// Moves the game's own selection to the named character (same mouse messages the list sends).
bool SelectCharacter(const std::wstring& name)
{
    GW::UI::Frame* selector = nullptr;
    auto* ctx = Selector(selector);
    if (!ctx || ctx->chars.size() == 0) return false;
    auto* panes = GW::UI::GetChildFrame(selector, 0);
    auto* parent = GW::UI::GetParentFrame(selector);
    if (!panes || !parent) return false;

    uint32_t selected = 0;
    GW::UI::SendFrameUIMessage(panes, GW::UI::UIMessage::kFrameMessage_0x4a, 0, &selected);
    const uint32_t count = static_cast<uint32_t>(ctx->chars.size());
    if (selected >= count) selected = 0;
    uint32_t target = count;
    for (uint32_t i = 0; i < count; ++i) {
        if (ctx->chars[i] && name == ctx->chars[i]->name) { target = i; break; }
    }
    if (target >= count) return false;

    auto step = [&](uint32_t idx) {
        if (idx >= count || !ctx->chars[idx] || !ctx->chars[idx]->name[0]) return false;
        GW::UI::UIPacket::kMouseAction action{};
        action.frame_id = selector->frame_id;
        action.child_offset_id = selector->child_offset_id;
        struct Param { const wchar_t* name; uint32_t play; } param = {ctx->chars[idx]->name, 0u};
        action.wparam = &param;
        action.current_state = GW::UI::UIPacket::ActionState::MouseClick;
        if (!GW::UI::SendFrameUIMessage(parent, GW::UI::UIMessage::kMouseClick2, &action)) return false;
        GW::UI::SendFrameUIMessage(panes, GW::UI::UIMessage::kFrameMessage_0x4a, 0, &selected);
        return selected == idx;
    };
    while (target < selected) { if (!step(selected - 1)) return false; }
    while (target > selected) { if (!step(selected + 1)) return false; }
    return selected == target;
}

// The game's own "Sortieren:" dropdown on the character select (Keins / Alphabetisch / PvP/RS).
GW::DropdownFrame* FindSortDropdown(GW::UI::Frame* selector)
{
    GW::UI::Frame* root = GW::UI::GetParentFrame(selector);
    for (int up = 0; root && up < 3; ++up) {
        if (auto* p = GW::UI::GetParentFrame(root)) root = p; else break;
    }
    GW::DropdownFrame* found = nullptr;
    int budget = 1500;
    auto walk = [&](auto&& self, GW::UI::Frame* f, int depth) -> void {
        if (!f || found || depth > 12 || --budget < 0) return;
        if (f->IsVisible() && f != selector) {
            auto* dd = static_cast<GW::DropdownFrame*>(f);
            uint32_t n = 0;
            if (dd->GetCount(&n) && (n == 3 || n == 5)) { found = dd; return; }
        }
        auto* link = f->relation.children.Get();
        for (int guard = 0; link && guard < 512; ++guard) {
            GW::UI::FrameRelation* rel = link->Next();
            if (!rel) break;
            self(self, rel->GetFrame(), depth + 1);
            link = link->NextLink();
        }
    };
    walk(walk, root, 0);
    return found;
}

class CharSelect final : public sdk::ModuleBase<CharSelectSettings> {
public:
    CharSelect() : ModuleBase("char_select") {}

    void __cdecl Initialize() override
    {
        for (const auto id : {GW::UI::UIMessage::kPrintChatMessage, GW::UI::UIMessage::kWriteToChatLog}) {
            GW::UI::RegisterUIMessageCallback(&entry_, id, [this](GW::HookStatus*, GW::UI::UIMessage message_id, void* wparam, void*) {
                if (!wparam || !awaiting_) return;
                const wchar_t* text = message_id == GW::UI::UIMessage::kPrintChatMessage
                                          ? static_cast<GW::UI::UIPacket::kPrintChatMessage*>(wparam)->message
                                          : static_cast<GW::UI::UIPacket::kWriteToChatLog*>(wparam)->message;
                if (!text) return;
                std::scoped_lock lock(mutex_);
                if (candidates_.size() < 8) candidates_.emplace_back(text);
            }, 0x4000);
        }
    }

    void __cdecl Terminate() override { GW::UI::RemoveUIMessageCallback(&entry_); }

    void __cdecl Update(float) override
    {
        const auto tick = GetTickCount64();
        if (tick < next_check_) return;
        next_check_ = tick + 500;
        if (!game::IsMapReady()) { me_.clear(); UpdateSortDropdown(tick); return; }

        const wchar_t* name = GW::PlayerMgr::GetPlayerName();
        if (!name || !*name) return;
        const std::string me = text::Narrow(name);
        auto& rec = settings_.chars[me];
        if (me != me_) {  // first frame of this login
            me_ = me;
            rec.last_played = Now();
            RequestSave();
            awaiting_ = false;
            age_at_ = rec.created == 0 ? tick + 6000 : 0;
        } else if (Now() - rec.last_played >= 300) {
            rec.last_played = Now();  // refreshed while playing, so a crash still leaves a recent time
            RequestSave();
        }

        if (age_at_ && tick >= age_at_) {
            age_at_ = 0;
            awaiting_ = true;
            age_deadline_ = tick + 15000;
            game_util::QueueChat('/', L"age");
        }
        if (awaiting_) ReadAge(rec, tick);
    }

    void __cdecl Draw(bool*) override
    {
        if (!dropdown_id_) return;
        auto* f = GW::UI::GetFrameById(dropdown_id_);
        if (!f || !f->IsVisible()) return;
        const auto br = f->position.GetBottomRightOnScreen();
        const auto tl = f->position.GetTopLeftOnScreen();
        const float h = br.y - tl.y;
        if (h < 4.0f) return;
        // Sits exactly on top of the game's own dropdown, which hides it (and swallows its clicks).
        ImGui::SetNextWindowPos(ImVec2(tl.x, tl.y),ImGuiCond_Always);
        ImGui::SetNextWindowSize(ImVec2(br.x - tl.x, h), ImGuiCond_Always);
        ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(0.0f, 0.0f));
        ImGui::PushStyleVar(ImGuiStyleVar_WindowBorderSize, 0.0f);
        constexpr ImGuiWindowFlags flags = ImGuiWindowFlags_NoDecoration |
                                           ImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoFocusOnAppearing;
        const bool open = ImGui::Begin("##char_select_sort", nullptr, flags);
        ImGui::PopStyleVar(2);
        if (open) {
            const std::string off = TR("Off"), alpha = TR("Alphabetical"), played = TR("Last played");
            const std::string created_up = std::string(TR("Created")) + " \xE2\x86\x91",
                          created_down = std::string(TR("Created")) + " \xE2\x86\x93";
            // Modes: 0 off, 1 alphabetical, 2 created young->old (up), 3 created old->young (down), 4 last played
            const char* names[] = {off.c_str(), alpha.c_str(), created_up.c_str(), created_down.c_str(), played.c_str()};
            ImGui::SetNextItemWidth(br.x - tl.x);
            if (ImGui::Combo("##own_sort", &own_sort_, names, 5)) {
                settings_.sort = own_sort_;
                RequestSave();
            }
        }
        ImGui::End();
    }

    void __cdecl DrawSettings() override
    {
        ImGui::TextWrapped("%s", TR("Adds \"Created\" and \"Last played\" to the sort dropdown of the character select. "
                                    "The first login of each character reads its age with /age; last played is written down at every login."));
    }

private:
    // Orders the character list itself while "Created" / "Last played" is picked in our own combo (the game's
    // dropdown refuses extra options: they come out greyed). Newest first. Picking something in the game's
    // own dropdown switches ours back to off.
    void UpdateSortDropdown(uint64_t tick)
    {
        GW::UI::Frame* selector = nullptr;
        auto* ctx = Selector(selector);
        if (!ctx) { dropdown_id_ = 0; last_game_index_ = 99; return; }
        if (!loaded_) { loaded_ = true; own_sort_ = std::clamp(settings_.sort, 0, 4); }
        GW::UI::Frame* f = dropdown_id_ ? GW::UI::GetFrameById(dropdown_id_) : nullptr;
        if (!f && tick >= next_find_) {
            next_find_ = tick + 1000;
            if (auto* dd = FindSortDropdown(selector)) {
                dropdown_id_ = dd->frame_id;
                f = dd;
                log::Info("[char_select] sort dropdown found: frame {}", dd->frame_id);
            }
        }
        if (!f) return;
        auto* dd = static_cast<GW::DropdownFrame*>(f);
        uint32_t index = 99;
        if (dd->GetSelectedIndex(&index) && index != last_game_index_) {
            if (last_game_index_ != 99 && own_sort_ != 0) {  // user used the game's dropdown
                own_sort_ = 0;
                settings_.sort = 0;
                RequestSave();
            }
            last_game_index_ = index;
        }
        if (own_sort_ == 0) return;
        const uint32_t n = static_cast<uint32_t>(ctx->chars.size());
        if (n < 2) return;
        SelectorChar** begin = &ctx->chars[0];
        const int mode = own_sort_;
        auto key = [&](const SelectorChar* c) -> int64_t {
            if (!c) return 0;
            const auto it = settings_.chars.find(text::Narrow(c->name));
            if (it == settings_.chars.end()) return 0;
            return mode == 4 ? it->second.last_played : it->second.created;
        };
        auto lower = [](const SelectorChar* c) {
            std::string s = c ? text::Narrow(c->name) : std::string();
            std::ranges::transform(s, s.begin(), [](unsigned char ch) { return static_cast<char>(std::tolower(ch)); });
            return s;
        };
        auto less = [&](const SelectorChar* a, const SelectorChar* b) {
            if (!a || !b) return a != nullptr && b == nullptr;
            if (mode == 1) return lower(a) < lower(b);
            const int64_t ka = key(a), kb = key(b);
            if (!ka != !kb) return ka != 0;  // unknown last
            if (mode == 3) return ka < kb;   // oldest first
            return ka > kb;                  // youngest / most recent first
        };
        if (std::is_sorted(begin, begin + n, less)) return;
        std::stable_sort(begin, begin + n, less);
        log::Info("[char_select] list reordered (mode {})", mode);
    }

    // Decodes the chat lines seen since /age was sent until one reads like an age.
    void ReadAge(CharRecord& rec, uint64_t tick)
    {
        std::vector<std::wstring> list;
        {
            std::scoped_lock lock(mutex_);
            list = candidates_;
        }
        for (auto it = list.begin(); it != list.end(); ++it) {
            const std::string& text = game_text::Decode(*it);
            if (text.empty()) continue;
            const int64_t age = ParseAgeSeconds(text);
            if (age > 0) {
                rec.created = Now() - age;
                RequestSave();
                Finish();
                return;
            }
        }
        if (tick >= age_deadline_) Finish();
    }

    void Finish()
    {
        awaiting_ = false;
        std::scoped_lock lock(mutex_);
        candidates_.clear();
    }

    GW::HookEntry entry_;
    std::mutex mutex_;
    std::vector<std::wstring> candidates_;
    std::string me_;
    bool awaiting_ = false;
    uint64_t next_check_ = 0;
    uint64_t age_at_ = 0;
    uint64_t age_deadline_ = 0;
    uint32_t dropdown_id_ = 0;
    uint32_t last_game_index_ = 99;
    int own_sort_ = 0;  // 0 off, 1 alphabetical, 2 created young->old, 3 created old->young, 4 last played
    bool loaded_ = false;
    uint64_t next_find_ = 0;
};

}

sdk::IModule* CreateCharSelect()
{
    return new CharSelect();
}

}
