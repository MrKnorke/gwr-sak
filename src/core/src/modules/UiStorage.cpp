// UI Storage: saves where the game's interface windows are and how big they are (the per-window
// entries of the game's interface preferences, GW::UI::Get/SetWindowPosition, as GWToolbox++'s
// GuildWarsSettingsModule does), plus the positions and sizes of GWR's own ImGui windows and
// widgets, as named layouts, and loads them again. /uistorage [save|load] <name>.
#include "BuiltinModules.h"
#include "game/GameText.h"

#include <gwr/I18n.h>
#include <gwr/TextUtil.h>
#include <gwr/sdk/ModuleBase.h>

#include <GWCA/Managers/ChatMgr.h>
#include <GWCA/Managers/GameThreadMgr.h>
#include <GWCA/Managers/UIMgr.h>

#include <imgui.h>
#include <imgui_internal.h>
#include <imgui_stdlib.h>

#include <algorithm>
#include <cstring>
#include <ctime>
#include <mutex>
#include <string>
#include <string_view>
#include <unordered_set>
#include <vector>

namespace gwr::core {

inline namespace ui_storage_impl {

struct GameWindowEntry {
    uint32_t id = 0;
    uint32_t state = 0;  // & 1 == visible; the other bits are the anchor
    float x1 = 0.0f;
    float y1 = 0.0f;
    float x2 = 0.0f;
    float y2 = 0.0f;
    bool enabled = true;  // restored on load
};

struct OverlayWindowEntry {
    std::string name;  // full ImGui window name, so "Label###id" still finds the window in either language
    float x = 0.0f;
    float y = 0.0f;
    float w = 0.0f;
    float h = 0.0f;
    bool enabled = true;
};

struct UiLayout {
    std::string name;
    int64_t saved_at = 0;
    std::vector<GameWindowEntry> game;
    std::vector<OverlayWindowEntry> overlay;
};

struct UiStorageSettings {
    std::vector<UiLayout> layouts;
    bool save_game = true;
    bool save_overlay = true;
    bool restore_visibility = true;
};

struct KnownWindow {
    GW::UI::WindowID id;
    uint32_t name_id;  // the game's own name for it (as in Options > Interface); 0 = none known
    const char* fallback;
};

// Name string ids from GWToolbox++'s GuildWarsPreferencesWindow.
constexpr KnownWindow kKnownWindows[] = {
    {GW::UI::WindowID_Chat, 0x34d, "Chat"},
    {GW::UI::WindowID_PartyWindow, 0x357, "Party Window"},
    {GW::UI::WindowID_Skillbar, 0x2e9, "Skill Bar"},
    {GW::UI::WindowID_WeaponBar, 0x2f0, "Weapon Bar"},
    {GW::UI::WindowID_HealthBar, 0x2e4, "Health Bar"},
    {GW::UI::WindowID_EnergyBar, 0x2e2, "Energy Bar"},
    {GW::UI::WindowID_ExperienceBar, 0x2e3, "Experience Bar"},
    {GW::UI::WindowID_TargetDisplay, 0x2ee, "Target Display"},
    {GW::UI::WindowID_Compass, 0x2df, "Compass"},
    {GW::UI::WindowID_EffectsMonitor, 0x2e1, "Effects Monitor"},
    {GW::UI::WindowID_UpkeepMonitor, 0x2ec, "Upkeep Monitor"},
    {GW::UI::WindowID_SkillMonitor, 0x2ea, "Skill Monitor"},
    {GW::UI::WindowID_SkillWarmup, 0x2eb, "Skill Warmup"},
    {GW::UI::WindowID_DamageMonitor, 0, "Damage Monitor"},
    {GW::UI::WindowID_PerformanceMonitor, 0, "Performance Monitor"},
    {GW::UI::WindowID_Menu, 0x2ed, "Menu"},
    {GW::UI::WindowID_TradeButton, 0x99c8, "Trade Button"},
    {GW::UI::WindowID_InGameClock, 0x13418, "In-Game Clock"},
    {GW::UI::WindowID_MissionGoals, 0x2dd, "Mission Goals"},
    {GW::UI::WindowID_MissionProgress, 0x2e6, "Mission Progress"},
    {GW::UI::WindowID_MissionStatusAndScoreDisplay, 0, "Mission Status and Score"},
    {GW::UI::WindowID_Hints, 0x2e5, "Hints"},
    {GW::UI::WindowID_Notifications, 0, "Notifications"},
    {GW::UI::WindowID_Dialogue1, 0x2db, "Dialog 1"},
    {GW::UI::WindowID_Dialogue2, 0x2dc, "Dialog 2"},
    {GW::UI::WindowID_DropBundle, 0x2de, "Drop Bundle"},
    {GW::UI::WindowID_Inventory, 0x351, "Inventory"},
    {GW::UI::WindowID_InventoryBags, 0x34b, "Inventory Bags"},
    {GW::UI::WindowID_VaultBox, 0x31b, "Xunlai Storage"},
    {GW::UI::WindowID_Merchant, 0xbdf, "Merchant"},
    {GW::UI::WindowID_SkillsAndAttributes, 0, "Skills and Attributes"},
    {GW::UI::WindowID_Hero, 0x34c, "Hero"},
    {GW::UI::WindowID_Hero1, 0, "Hero panel 1"},
    {GW::UI::WindowID_Hero2, 0, "Hero panel 2"},
    {GW::UI::WindowID_Hero3, 0, "Hero panel 3"},
    {GW::UI::WindowID_Hero4, 0, "Hero panel 4"},
    {GW::UI::WindowID_Hero5, 0, "Hero panel 5"},
    {GW::UI::WindowID_Hero6, 0, "Hero panel 6"},
    {GW::UI::WindowID_Hero7, 0, "Hero panel 7"},
    {GW::UI::WindowID_QuestLog, 0x358, "Quest Log"},
    {GW::UI::WindowID_MissionMap, 0x353, "Mission Map"},
    {GW::UI::WindowID_Friends, 0x34f, "Friends"},
    {GW::UI::WindowID_Guild, 0x350, "Guild"},
    {GW::UI::WindowID_PartySearch, 0xcc2a, "Party Search"},
    {GW::UI::WindowID_Observe, 0x354, "Observe"},
    {GW::UI::WindowID_Options, 0x356, "Options"},
    {GW::UI::WindowID_Help, 0, "Help"},
};

const KnownWindow* FindKnown(uint32_t id)
{
    for (const auto& k : kKnownWindows) {
        if (static_cast<uint32_t>(k.id) == id) return &k;
    }
    return nullptr;
}

// Position in kKnownWindows, unknown ids after all known ones.
size_t SortKey(uint32_t id)
{
    for (size_t i = 0; i < std::size(kKnownWindows); ++i) {
        if (static_cast<uint32_t>(kKnownWindows[i].id) == id) return i;
    }
    return std::size(kKnownWindows) + id;
}

std::string GameWindowName(uint32_t id)
{
    const KnownWindow* k = FindKnown(id);
    if (!k) return TRF("Window {}", id);
    if (k->name_id) {
        const std::string& decoded = game_text::DecodeId(k->name_id);
        if (!decoded.empty()) return decoded;
    }
    return TR(k->fallback);
}

std::string OverlayWindowName(std::string_view name)
{
    const size_t hashes = name.find("##");
    if (hashes == 0 || hashes == std::string_view::npos) return std::string(name);
    return std::string(name.substr(0, hashes));
}

std::string FormatTime(int64_t t)
{
    if (t <= 0) return "-";
    std::tm tm{};
    const std::time_t tt = static_cast<std::time_t>(t);
    if (localtime_s(&tm, &tt) != 0) return "-";
    char buffer[32];
    std::strftime(buffer, sizeof(buffer), "%Y-%m-%d %H:%M", &tm);
    return buffer;
}

std::string Trimmed(std::string_view s)
{
    const auto first = s.find_first_not_of(" \t");
    if (first == std::string_view::npos) return {};
    const auto last = s.find_last_not_of(" \t");
    return std::string(s.substr(first, last - first + 1));
}

// Render thread. Reading the preference array needs no game thread (GWToolbox reads it while drawing).
std::vector<GameWindowEntry> CaptureGame()
{
    std::vector<GameWindowEntry> out;
    for (uint32_t i = 0; i < static_cast<uint32_t>(GW::UI::WindowID_Count); ++i) {
        const GW::UI::WindowPosition* pos = GW::UI::GetWindowPosition(static_cast<GW::UI::WindowID>(i));
        if (!pos) continue;
        // Ids the game does not use stay all zero; nothing to restore there.
        if (!FindKnown(i) && pos->state == 0 && pos->p1.x == 0.0f && pos->p1.y == 0.0f && pos->p2.x == 0.0f && pos->p2.y == 0.0f) continue;
        out.push_back({i, pos->state, pos->p1.x, pos->p1.y, pos->p2.x, pos->p2.y, true});
    }
    std::ranges::sort(out, {}, [](const GameWindowEntry& e) { return SortKey(e.id); });
    return out;
}

bool SkipOverlayName(const char* name)
{
    return !name || !*name || (name[0] == '#' && name[1] == '#') || std::strcmp(name, "Debug##Default") == 0;
}

// Render thread, inside the ImGui frame. Windows seen this session first, then the ones that only
// exist in imgui.ini (closed modules), so their saved place is kept as well.
std::vector<OverlayWindowEntry> CaptureOverlay()
{
    constexpr ImGuiWindowFlags kSkip = ImGuiWindowFlags_ChildWindow | ImGuiWindowFlags_Tooltip | ImGuiWindowFlags_Popup |
                                       ImGuiWindowFlags_Modal | ImGuiWindowFlags_NoSavedSettings;
    ImGuiContext& g = *GImGui;
    const ImVec2 origin = ImGui::GetMainViewport()->Pos;
    std::vector<OverlayWindowEntry> out;
    std::unordered_set<ImGuiID> seen;
    for (ImGuiWindow* w : g.Windows) {
        if (!w || (w->Flags & kSkip) || w->IsFallbackWindow || SkipOverlayName(w->Name)) continue;
        if (!seen.insert(w->ID).second) continue;
        out.push_back({w->Name, w->Pos.x, w->Pos.y, w->SizeFull.x, w->SizeFull.y, true});
    }
    for (ImGuiWindowSettings* s = g.SettingsWindows.begin(); s; s = g.SettingsWindows.next_chunk(s)) {
        if (s->WantDelete || s->IsChild || SkipOverlayName(s->GetName())) continue;
        if (!seen.insert(s->ID).second) continue;
        out.push_back({s->GetName(), origin.x + s->Pos.x, origin.y + s->Pos.y, static_cast<float>(s->Size.x),
                       static_cast<float>(s->Size.y), true});
    }
    std::ranges::sort(out, [](const OverlayWindowEntry& a, const OverlayWindowEntry& b) {
        return OverlayWindowName(a.name) < OverlayWindowName(b.name);
    });
    return out;
}

void ApplyGame(std::vector<GameWindowEntry> entries, bool restore_visibility)
{
    std::erase_if(entries, [](const GameWindowEntry& e) { return !e.enabled || e.id >= static_cast<uint32_t>(GW::UI::WindowID_Count); });
    if (entries.empty()) return;
    GW::GameThread::Enqueue([entries = std::move(entries), restore_visibility] {
        for (const auto& e : entries) {
            const auto id = static_cast<GW::UI::WindowID>(e.id);
            const GW::UI::WindowPosition* current = GW::UI::GetWindowPosition(id);
            if (!current) continue;
            GW::UI::WindowPosition pos = *current;
            pos.state = restore_visibility ? e.state : ((e.state & ~1u) | (current->state & 1u));
            pos.p1 = GW::Vec2f(e.x1, e.y1);
            pos.p2 = GW::Vec2f(e.x2, e.y2);
            if (std::memcmp(&pos, current, sizeof(pos)) == 0) continue;
            GW::UI::SetWindowPosition(id, &pos);
        }
    });
}

// Render thread, inside the ImGui frame.
void ApplyOverlay(const std::vector<OverlayWindowEntry>& entries)
{
    const ImVec2 origin = ImGui::GetMainViewport()->Pos;
    bool any = false;
    for (const auto& e : entries) {
        if (!e.enabled || SkipOverlayName(e.name.c_str())) continue;
        any = true;
        if (ImGuiWindow* w = ImGui::FindWindowByName(e.name.c_str())) {
            ImGui::SetWindowPos(w, ImVec2(e.x, e.y));
            // Widgets size themselves to their content.
            if (!(w->Flags & ImGuiWindowFlags_AlwaysAutoResize) && e.w > 0.0f && e.h > 0.0f) ImGui::SetWindowSize(w, ImVec2(e.w, e.h));
            continue;
        }
        // Not created yet (module closed or off): place it through its imgui.ini entry.
        ImGuiWindowSettings* s = ImGui::FindWindowSettingsByID(ImHashStr(e.name.c_str()));
        if (!s) s = ImGui::CreateNewWindowSettings(e.name.c_str());
        if (!s) continue;
        s->Pos = ImVec2ih(ImVec2(e.x - origin.x, e.y - origin.y));
        if (e.w > 0.0f && e.h > 0.0f) s->Size = ImVec2ih(ImVec2(e.w, e.h));
    }
    if (any) ImGui::MarkIniSettingsDirty();
}

struct ChatRequest {
    enum class Kind { Open, Load, Save } kind = Kind::Open;
    std::string name;
};

class UiStorage;
UiStorage* g_instance = nullptr;

class UiStorage final : public sdk::ModuleBase<UiStorageSettings> {
public:
    UiStorage() : ModuleBase("ui_storage") {}

    void __cdecl Initialize() override
    {
        g_instance = this;
        GW::Chat::CreateCommand(&chat_entry_, L"uistorage", OnChatCommand);
    }

    void __cdecl Terminate() override
    {
        GW::Chat::DeleteCommand(&chat_entry_);
        g_instance = nullptr;
    }

    void __cdecl Draw(bool* visible) override
    {
        HandleChatRequests(visible);
        if (!*visible) return;
        ImGui::SetNextWindowSize(ImVec2(520, 420), ImGuiCond_FirstUseEver);
        if (ImGui::Begin(TR("UI Storage##gwr"), visible)) DrawContent();
        ImGui::End();
    }

    void __cdecl DrawSettings() override
    {
        bool c = false;
        c |= ImGui::Checkbox(TR("Loading also opens and closes game windows as saved"), &settings_.restore_visibility);
        ImGui::TextDisabled(TR("/uistorage opens this window, /uistorage <name> loads a layout, /uistorage save <name> saves one."));
        ImGui::TextDisabled("%s", TRF("{} layouts saved.", settings_.layouts.size()).c_str());
        if (c) RequestSave();
    }

private:
    static void OnChatCommand(GW::HookStatus*, const wchar_t*, int argc, const LPWSTR* argv)
    {
        ChatRequest request;
        int first = 1;
        if (argc > 1) {
            const std::wstring_view verb = argv[1];
            if (verb == L"save") {
                request.kind = ChatRequest::Kind::Save;
                first = 2;
            }
            else {
                request.kind = ChatRequest::Kind::Load;
                if (verb == L"load") first = 2;
            }
        }
        std::wstring name;
        for (int i = first; i < argc; ++i) {
            if (!name.empty()) name += L' ';
            name += argv[i];
        }
        request.name = Trimmed(text::Narrow(name));
        if (request.kind != ChatRequest::Kind::Open && request.name.empty()) request.kind = ChatRequest::Kind::Open;
        if (!g_instance) return;
        std::scoped_lock lock(g_instance->requests_mutex_);
        g_instance->requests_.push_back(std::move(request));
    }

    void HandleChatRequests(bool* visible)
    {
        std::vector<ChatRequest> requests;
        {
            std::scoped_lock lock(requests_mutex_);
            requests.swap(requests_);
        }
        for (const auto& r : requests) {
            switch (r.kind) {
            case ChatRequest::Kind::Open: *visible = true; break;
            case ChatRequest::Kind::Save: SaveLayout(r.name); break;
            case ChatRequest::Kind::Load: {
                const int i = Find(r.name);
                if (i < 0) sdk::Toast(sdk::LogLevel::Warn, TRF("No layout named \"{}\"", r.name));
                else LoadLayout(settings_.layouts[i]);
                break;
            }
            }
        }
    }

    int Find(std::string_view name) const
    {
        const std::string wanted = text::ToLowerAscii(name);
        for (size_t i = 0; i < settings_.layouts.size(); ++i) {
            if (text::ToLowerAscii(settings_.layouts[i].name) == wanted) return static_cast<int>(i);
        }
        return -1;
    }

    // Overwriting keeps the parts that are not ticked and the per-window choices of what to restore.
    void SaveLayout(const std::string& name)
    {
        if (name.empty()) return;
        int i = Find(name);
        if (i < 0) {
            settings_.layouts.push_back({name});
            i = static_cast<int>(settings_.layouts.size()) - 1;
        }
        UiLayout& layout = settings_.layouts[i];
        if (settings_.save_game) {
            auto fresh = CaptureGame();
            for (auto& e : fresh) {
                const auto old = std::ranges::find(layout.game, e.id, &GameWindowEntry::id);
                if (old != layout.game.end()) e.enabled = old->enabled;
            }
            layout.game = std::move(fresh);
        }
        if (settings_.save_overlay) {
            auto fresh = CaptureOverlay();
            for (auto& e : fresh) {
                const auto old = std::ranges::find(layout.overlay, e.name, &OverlayWindowEntry::name);
                if (old != layout.overlay.end()) e.enabled = old->enabled;
            }
            layout.overlay = std::move(fresh);
        }
        layout.saved_at = static_cast<int64_t>(std::time(nullptr));
        selected_ = i;
        RequestSave();
        sdk::Toast(sdk::LogLevel::Info, TRF("Layout \"{}\" saved", layout.name));
    }

    void LoadLayout(const UiLayout& layout)
    {
        ApplyGame(layout.game, settings_.restore_visibility);
        ApplyOverlay(layout.overlay);
        sdk::Toast(sdk::LogLevel::Info, TRF("Layout \"{}\" loaded", layout.name));
    }

    void DrawContent()
    {
        auto& s = settings_;
        bool changed = false;
        ImGui::TextWrapped(TR("Saves where the game's interface windows and GWR's windows and widgets are and how big they are, "
                              "as named layouts you can load again."));

        const std::string name = Trimmed(new_name_);
        const int existing = Find(name);
        ImGui::SetNextItemWidth(std::max(120.0f, ImGui::GetContentRegionAvail().x - 160.0f * sdk::Scale()));
        const bool enter = ImGui::InputTextWithHint("##name", TR("Layout name"), &new_name_, ImGuiInputTextFlags_EnterReturnsTrue);
        ImGui::SameLine();
        ImGui::BeginDisabled(name.empty() || (!s.save_game && !s.save_overlay));
        if (ImGui::Button(existing >= 0 ? TR("Overwrite") : TR("Save current")) || (enter && !name.empty())) {
            SaveLayout(existing >= 0 ? s.layouts[existing].name : name);
            new_name_.clear();
        }
        ImGui::EndDisabled();
        if (existing >= 0 && ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled)) {
            ImGui::SetTooltip("%s", TR("Replaces the ticked parts of this layout with the current positions. Parts that are not ticked stay as they were."));
        }
        changed |= ImGui::Checkbox(TR("Guild Wars windows"), &s.save_game);
        ImGui::SameLine();
        changed |= ImGui::Checkbox(TR("GWR windows and widgets"), &s.save_overlay);
        changed |= ImGui::Checkbox(TR("Loading also opens and closes game windows as saved"), &s.restore_visibility);

        ImGui::Separator();
        if (s.layouts.empty()) {
            ImGui::TextDisabled(TR("No layouts saved yet."));
            if (changed) RequestSave();
            return;
        }

        const float list_height = std::min(ImGui::GetContentRegionAvail().y * 0.45f,
                                           ImGui::GetFrameHeightWithSpacing() * (static_cast<float>(s.layouts.size()) + 1.5f));
        int remove = -1;
        constexpr ImGuiTableFlags kTable = ImGuiTableFlags_RowBg | ImGuiTableFlags_BordersInnerV | ImGuiTableFlags_ScrollY |
                                           ImGuiTableFlags_SizingStretchProp;
        if (ImGui::BeginTable("##layouts", 4, kTable, ImVec2(0, list_height))) {
            ImGui::TableSetupScrollFreeze(0, 1);
            ImGui::TableSetupColumn(TR("Name"), ImGuiTableColumnFlags_WidthStretch, 2.0f);
            ImGui::TableSetupColumn(TR("Saved"), ImGuiTableColumnFlags_WidthFixed);
            ImGui::TableSetupColumn(TR("Contents"), ImGuiTableColumnFlags_WidthFixed);
            ImGui::TableSetupColumn("##actions", ImGuiTableColumnFlags_WidthFixed);
            ImGui::TableHeadersRow();
            for (int i = 0; i < static_cast<int>(s.layouts.size()); ++i) {
                const UiLayout& layout = s.layouts[i];
                ImGui::PushID(i);
                ImGui::TableNextRow();
                ImGui::TableNextColumn();
                if (ImGui::Selectable(layout.name.c_str(), selected_ == i, ImGuiSelectableFlags_AllowOverlap)) {
                    selected_ = selected_ == i ? -1 : i;
                    rename_ = layout.name;
                }
                if (ImGui::IsItemHovered() && ImGui::IsMouseDoubleClicked(ImGuiMouseButton_Left)) LoadLayout(layout);
                ImGui::TableNextColumn();
                ImGui::TextUnformatted(FormatTime(layout.saved_at).c_str());
                ImGui::TableNextColumn();
                const auto game = std::ranges::count_if(layout.game, &GameWindowEntry::enabled);
                const auto overlay = std::ranges::count_if(layout.overlay, &OverlayWindowEntry::enabled);
                ImGui::TextUnformatted(TRF("{} game, {} GWR", game, overlay).c_str());
                ImGui::TableNextColumn();
                if (ImGui::SmallButton(TR("Load"))) LoadLayout(layout);
                ImGui::SameLine();
                if (ImGui::SmallButton(TR("Update"))) SaveLayout(layout.name);
                if (ImGui::IsItemHovered()) {
                    ImGui::SetTooltip("%s", TR("Replaces the ticked parts of this layout with the current positions. Parts that are not ticked stay as they were."));
                }
                ImGui::SameLine();
                if (ImGui::SmallButton(TR("Delete"))) ImGui::OpenPopup("##delete");
                if (ImGui::BeginPopup("##delete")) {
                    ImGui::TextUnformatted(TRF("Delete layout \"{}\"?", layout.name).c_str());
                    if (ImGui::Button(TR("Delete"))) {
                        remove = i;
                        ImGui::CloseCurrentPopup();
                    }
                    ImGui::SameLine();
                    if (ImGui::Button(TR("Cancel"))) ImGui::CloseCurrentPopup();
                    ImGui::EndPopup();
                }
                ImGui::PopID();
            }
            ImGui::EndTable();
        }
        if (remove >= 0) {
            s.layouts.erase(s.layouts.begin() + remove);
            if (selected_ == remove) selected_ = -1;
            else if (selected_ > remove) --selected_;
            changed = true;
        }

        if (selected_ >= 0 && selected_ < static_cast<int>(s.layouts.size())) changed |= DrawDetails(s.layouts[selected_]);
        else ImGui::TextDisabled(TR("Click a layout to see and choose the windows it restores. Double-click loads it."));
        if (changed) RequestSave();
    }

    bool DrawDetails(UiLayout& layout)
    {
        bool changed = false;
        ImGui::Spacing();
        ImGui::SetNextItemWidth(std::max(120.0f, ImGui::GetContentRegionAvail().x - 120.0f * sdk::Scale()));
        ImGui::InputText("##rename", &rename_);
        ImGui::SameLine();
        const std::string new_name = Trimmed(rename_);
        const int clash = Find(new_name);
        ImGui::BeginDisabled(new_name.empty() || new_name == layout.name || (clash >= 0 && clash != selected_));
        if (ImGui::Button(TR("Rename"))) {
            layout.name = new_name;
            changed = true;
        }
        ImGui::EndDisabled();

        if (!ImGui::BeginChild("##details", ImVec2(0, 0), ImGuiChildFlags_Borders)) {
            ImGui::EndChild();
            return changed;
        }
        constexpr ImGuiTableFlags kTable = ImGuiTableFlags_RowBg | ImGuiTableFlags_SizingFixedFit;
        if (!layout.game.empty() && ImGui::CollapsingHeader((TRF("Guild Wars windows ({})", layout.game.size()) + "###game").c_str(), ImGuiTreeNodeFlags_DefaultOpen)) {
            changed |= SetAll(layout.game, "game");
            if (ImGui::BeginTable("##game", 6, kTable)) {
                ImGui::TableSetupColumn("##on");
                ImGui::TableSetupColumn(TR("Window"), ImGuiTableColumnFlags_WidthStretch);
                ImGui::TableSetupColumn(TR("Left"));
                ImGui::TableSetupColumn(TR("Top"));
                ImGui::TableSetupColumn(TR("Size"));
                ImGui::TableSetupColumn(TR("Shown"));
                ImGui::TableHeadersRow();
                for (auto& e : layout.game) {
                    ImGui::PushID(static_cast<int>(e.id));
                    const GW::UI::WindowPosition pos{e.state, GW::Vec2f(e.x1, e.y1), GW::Vec2f(e.x2, e.y2)};
                    ImGui::TableNextRow();
                    ImGui::TableNextColumn();
                    changed |= ImGui::Checkbox("##on", &e.enabled);
                    ImGui::TableNextColumn();
                    ImGui::BeginDisabled(!e.enabled);
                    ImGui::TextUnformatted(GameWindowName(e.id).c_str());
                    ImGui::TableNextColumn();
                    ImGui::Text("%.0f", pos.left(1.0f, false));
                    ImGui::TableNextColumn();
                    ImGui::Text("%.0f", pos.top(1.0f, false));
                    ImGui::TableNextColumn();
                    ImGui::Text("%.0f x %.0f", pos.width(), pos.height());
                    ImGui::TableNextColumn();
                    ImGui::TextUnformatted(pos.visible() ? TR("yes") : TR("no"));
                    ImGui::EndDisabled();
                    ImGui::PopID();
                }
                ImGui::EndTable();
            }
        }
        if (!layout.overlay.empty() && ImGui::CollapsingHeader((TRF("GWR windows and widgets ({})", layout.overlay.size()) + "###overlay").c_str(), ImGuiTreeNodeFlags_DefaultOpen)) {
            changed |= SetAll(layout.overlay, "overlay");
            if (ImGui::BeginTable("##overlay", 5, kTable)) {
                ImGui::TableSetupColumn("##on");
                ImGui::TableSetupColumn(TR("Window"), ImGuiTableColumnFlags_WidthStretch);
                ImGui::TableSetupColumn(TR("Left"));
                ImGui::TableSetupColumn(TR("Top"));
                ImGui::TableSetupColumn(TR("Size"));
                ImGui::TableHeadersRow();
                for (size_t i = 0; i < layout.overlay.size(); ++i) {
                    auto& e = layout.overlay[i];
                    ImGui::PushID(static_cast<int>(i));
                    ImGui::TableNextRow();
                    ImGui::TableNextColumn();
                    changed |= ImGui::Checkbox("##on", &e.enabled);
                    ImGui::TableNextColumn();
                    ImGui::BeginDisabled(!e.enabled);
                    ImGui::TextUnformatted(OverlayWindowName(e.name).c_str());
                    ImGui::TableNextColumn();
                    ImGui::Text("%.0f", e.x);
                    ImGui::TableNextColumn();
                    ImGui::Text("%.0f", e.y);
                    ImGui::TableNextColumn();
                    ImGui::Text("%.0f x %.0f", e.w, e.h);
                    ImGui::EndDisabled();
                    ImGui::PopID();
                }
                ImGui::EndTable();
            }
        }
        ImGui::EndChild();
        return changed;
    }

    template <class Entry>
    static bool SetAll(std::vector<Entry>& entries, const char* id)
    {
        bool changed = false;
        ImGui::PushID(id);
        if (ImGui::SmallButton(TR("All"))) {
            for (auto& e : entries) e.enabled = true;
            changed = true;
        }
        ImGui::SameLine();
        if (ImGui::SmallButton(TR("None"))) {
            for (auto& e : entries) e.enabled = false;
            changed = true;
        }
        ImGui::PopID();
        return changed;
    }

    GW::HookEntry chat_entry_;
    std::mutex requests_mutex_;
    std::vector<ChatRequest> requests_;
    std::string new_name_;
    std::string rename_;
    int selected_ = -1;
};

}

sdk::IModule* CreateUiStorage()
{
    return new UiStorage();
}

}
