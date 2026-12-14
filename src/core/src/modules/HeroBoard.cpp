// HeroBoard: all your heroes in one window, one under the other. The more room the window has,
// the more it shows: one line per hero (name, health, energy, status), then the game's layout
// with the status next to the bars, then the status sorted into conditions/hexes and buffs.
// A bar on top sets the behaviour of all heroes at once.
#include "BuiltinModules.h"
#include "game/BuildLoader.h"
#include "game/GameText.h"
#include "game/HeroNicknames.h"
#include "game/PartyWindow.h"
#include "game/SkillIcons.h"
#include "game/WorldRenderer.h"
#include "PartyStatsPanel.h"

#include <gwr/I18n.h>
#include <gwr/sdk/ModuleBase.h>
#include <gwr/ui/Widgets.h>

#include <GWCA/Constants/Constants.h>
#include <GWCA/Constants/Skills.h>
#include <GWCA/Context/WorldContext.h>
#include <GWCA/GameEntities/Agent.h>
#include <GWCA/GameEntities/Hero.h>
#include <GWCA/GameEntities/Party.h>
#include <GWCA/GameEntities/Skill.h>
#include <GWCA/Managers/AgentMgr.h>
#include <GWCA/Managers/EffectMgr.h>
#include <GWCA/Managers/GameThreadMgr.h>
#include <GWCA/Managers/MapMgr.h>
#include <GWCA/Managers/PartyMgr.h>
#include <GWCA/Managers/PlayerMgr.h>
#include <GWCA/Managers/SkillbarMgr.h>
#include <GWCA/Managers/UIMgr.h>

#include <windows.h>
#include <windowsx.h>

#include <algorithm>
#include <cmath>
#include <cstring>
#include <format>
#include <map>
#include <utility>
#include <string>
#include <vector>

namespace gwr::core {

inline namespace heroboard_impl {

struct CustomFormation {
    std::string name;
    std::string rows;
};

struct HeroBoardSettings {
    int mode = 0;  // 0 automatic by window height, 1 one line, 2 standard layout, 3 sorted status
    bool show_all_bar = true;
    bool show_skills = true;
    bool show_nick_bar = true;
    bool show_formation_bar = true;
    int formation = 0;
    std::vector<CustomFormation> custom_formations;
    int spacing_range = 0;
    std::map<std::string, std::string> nicknames;  // hero id -> nickname
    PartyStatisticsSettings stats;
};

enum class Mode { Compact, Medium, Max };

constexpr const char* kModeNames[] = {"Automatic", "One line per hero", "Standard", "Standard, sorted status"};
constexpr const char* kBehaviorNames[] = {"Fight", "Guard", "Avoid combat"};
constexpr const char* kFormationNames[] = {"1-3 back, 4-5 middle, 6-7 front", "1-4 front, 5-7 back"};
// Plain arrays on purpose: nested std::initializer_lists have temporary backing storage and dangle (crash).
// Rows are 0-terminated, formations are lists of rows.
constexpr int kRowA0[] = {6, 7, 0}, kRowA1[] = {4, 5, 0}, kRowA2[] = {1, 2, 3, 0};
constexpr int kRowB0[] = {1, 2, 3, 4, 0}, kRowB1[] = {5, 6, 7, 0};
constexpr const int* kFormationA[] = {kRowA0, kRowA1, kRowA2, nullptr};
constexpr const int* kFormationB[] = {kRowB0, kRowB1, nullptr};
constexpr const int* const* kFormationRows[] = {kFormationA, kFormationB};
constexpr const char* kRangeNames[] = {"Adjacent", "Nearby", "Area", "Earshot"};
constexpr float kRangeUnits[] = {GW::Constants::Range::Adjacent, GW::Constants::Range::Nearby, GW::Constants::Range::Area, GW::Constants::Range::Earshot};
constexpr float kRangeMargin = 20.0f;

struct Status {
    uint32_t skill_id;
    bool harmful;  // condition or hex
};

struct Hero {
    uint32_t agent_id = 0;
    uint32_t hero_id = 0;
    int number = 0;
    const GW::AgentLiving* living = nullptr;
};

class HeroBoard final : public sdk::ModuleBase<HeroBoardSettings> {
public:
    HeroBoard() : ModuleBase("hero_board"), stats_panel_(&settings_.stats) {}

    void __cdecl Initialize() override
    {
        hero_nicknames::Replace(settings_.nicknames);
        seen_version_ = hero_nicknames::Version();
        GW::GameThread::Enqueue([] { hero_nicknames::InstallHook(); });
        stats_panel_.Initialize();
    }

    void __cdecl Terminate() override
    {
        hero_nicknames::RemoveHook();
        stats_panel_.Terminate();
    }

    // Nicknames set elsewhere (build library) are saved with the board's settings.
    void __cdecl Update(float) override
    {
        stats_panel_.Update();
        const uint32_t v = hero_nicknames::Version();
        if (v == seen_version_) return;
        seen_version_ = v;
        settings_.nicknames = hero_nicknames::All();
        RequestSave();
    }

    bool __cdecl WndProc(uint32_t message, uintptr_t wparam, intptr_t lparam) override
    {
        if (message == WM_LBUTTONUP && std::exchange(eat_left_up_, false)) return true;
        if (message == WM_RBUTTONUP && std::exchange(eat_right_up_, false)) return true;
        if (!placing_) return false;
        if (message == WM_KEYDOWN && wparam == VK_ESCAPE) {
            placing_ = false;
            return true;
        }
        if (message == WM_LBUTTONDOWN && !ImGui::GetIO().WantCaptureMouse) {
            place_click_ = true;
            place_click_pos_ = ImVec2(static_cast<float>(GET_X_LPARAM(lparam)), static_cast<float>(GET_Y_LPARAM(lparam)));
            eat_left_up_ = true;
            return true;
        }
        if (message == WM_RBUTTONDOWN && !ImGui::GetIO().WantCaptureMouse) {
            placing_ = false;
            eat_right_up_ = true;
            return true;
        }
        return false;
    }

    void __cdecl Draw(bool* visible) override
    {
        DrawPlacement();
        if (!*visible) return;
        const float s = sdk::Scale();
        ImGui::SetNextWindowSize(ImVec2(340 * s, 500 * s), ImGuiCond_FirstUseEver);
        ImGui::SetNextWindowSizeConstraints(ImVec2(220 * s, 60 * s), ImVec2(FLT_MAX, FLT_MAX));
        ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(6 * s, 4 * s));
        const bool open = ImGui::Begin(TR("HeroBoard##gwr"), visible, ImGuiWindowFlags_NoScrollbar);
        ImGui::PopStyleVar();
        if (!open) {
            ImGui::End();
            return;
        }

        const auto heroes = CollectHeroes();
        if (settings_.show_all_bar) DrawAllBar(heroes, s);
        if (settings_.show_formation_bar && !heroes.empty()) DrawFormationBar(heroes, s);
        if (settings_.show_nick_bar && !heroes.empty()) DrawNicknameBar(heroes, s);
        if (show_stats_) {
            if (settings_.show_nick_bar && heroes.empty()) DrawNicknameBar(heroes, s);
            ImGui::BeginChild("##partystats", ImVec2(0, 0), false);
            stats_panel_.DrawContent();
            ImGui::EndChild();
            ImGui::End();
            return;
        }
        if (heroes.empty()) {
            ui::TextSecondary(TR("No heroes in your party."));
            ImGui::End();
            return;
        }

        const float avail_h = ImGui::GetContentRegionAvail().y;
        const float per_hero = avail_h / static_cast<float>(heroes.size());
        Mode mode = Mode::Compact;
        if (settings_.mode == 1) mode = Mode::Compact;
        else if (settings_.mode == 2) mode = Mode::Medium;
        else if (settings_.mode == 3) mode = Mode::Max;
        else if (per_hero >= HeroHeight(Mode::Max, s)) mode = Mode::Max;
        else if (per_hero >= HeroHeight(Mode::Medium, s)) mode = Mode::Medium;

        const float width = ImGui::GetContentRegionAvail().x;
        if (mode == Mode::Compact) ComputeCompactLayout(heroes, width, s);
        UpdateSharedIcons(heroes, mode, width, s);
        for (const auto& hero : heroes) {
            ImGui::PushID(static_cast<int>(hero.agent_id));
            DrawHero(hero, mode, width, s);
            ImGui::PopID();
        }
        ImGui::End();
    }

    void __cdecl DrawSettings() override
    {
        bool c = false;
        c |= ImGui::Combo(TR("Detail level"), &settings_.mode, i18n::TrArray(kModeNames).data(), 4);
        ui::HelpTooltip(TR("Automatic: shows more the taller the window is."));
        c |= ImGui::Checkbox(TR("Behavior bar for all heroes"), &settings_.show_all_bar);
        c |= ImGui::Checkbox(TR("Formation bar"), &settings_.show_formation_bar);
        c |= ImGui::Checkbox(TR("Show skill bars"), &settings_.show_skills);
        c |= ImGui::Checkbox(TR("Nickname buttons"), &settings_.show_nick_bar);
        ui::HelpTooltip(TR("Click the pencil next to a hero's name (or right click the name) to give it a nickname."));
        c |= stats_panel_.DrawSettings();
        if (c) RequestSave();
    }

protected:
    void OnSettingsLoaded() override
    {
        hero_nicknames::Replace(settings_.nicknames);
        seen_version_ = hero_nicknames::Version();
    }

private:
    uint32_t seen_version_ = 0;

    // ---- formation -------------------------------------------------------------------------

    void DrawFormationBar(const std::vector<Hero>& heroes, float s)
    {
        ImGui::AlignTextToFramePadding();
        ImGui::TextUnformatted(TR("Formation:"));
        ImGui::SameLine();
        ImGui::SetNextItemWidth(170 * s);
        bool c = false;
        const int builtin = static_cast<int>(std::size(kFormationNames));
        const int total = builtin + static_cast<int>(settings_.custom_formations.size());
        settings_.formation = std::clamp(settings_.formation, 0, total - 1);
        const std::string current = settings_.formation < builtin ? std::string(TR(kFormationNames[settings_.formation])) : settings_.custom_formations[static_cast<size_t>(settings_.formation - builtin)].name;
        if (ImGui::BeginCombo("##formation", current.c_str())) {
            for (int i = 0; i < total; ++i) {
                const std::string label = i < builtin ? std::string(TR(kFormationNames[i])) : settings_.custom_formations[static_cast<size_t>(i - builtin)].name;
                if (ImGui::Selectable(std::format("{}##f{}", label, i).c_str(), i == settings_.formation)) {
                    settings_.formation = i;
                    c = true;
                }
            }
            ImGui::EndCombo();
        }
        ImGui::SameLine();
        ImGui::SetNextItemWidth(90 * s);
        c |= ImGui::Combo("##formrange", &settings_.spacing_range, i18n::TrArray(kRangeNames).data(), static_cast<int>(std::size(kRangeNames)));
        ui::HelpTooltip(TR("Distance between the heroes: they stand just outside this range of each other, so they do not count as in range (e.g. adjacent)."));
        ImGui::SameLine();
        if (ImGui::Button(TR("Flag##formation")) && sdk::GameplayAllowed()) {
            placing_ = true;
            place_hero_count_ = heroes.size();
        }
        ui::HelpTooltip(TR("Click in the game world to set the centre of this formation and flag the heroes around it. Front is towards your target, otherwise towards the spot from you. Right click or Esc cancels."));
        ImGui::SameLine();
        if (ImGui::Button(TR("Clear flags##formation")) && sdk::GameplayAllowed()) GW::GameThread::Enqueue([] { GW::PartyMgr::UnflagAll(); });
        ImGui::SameLine();
        if (ImGui::Button(TR("New##formation"))) OpenFormationEditor(-1);
        ui::HelpTooltip(TR("Create your own formation."));
        if (settings_.formation >= builtin) {
            ImGui::SameLine();
            if (ImGui::Button(TR("Edit##formation"))) OpenFormationEditor(settings_.formation - builtin);
            ImGui::SameLine();
            if (ImGui::Button(TR("Delete##formation"))) {
                settings_.custom_formations.erase(settings_.custom_formations.begin() + (settings_.formation - builtin));
                settings_.formation = std::max(0, settings_.formation - 1);
                c = true;
            }
        }
        c |= DrawFormationEditor();
        if (c) RequestSave();
        ImGui::Dummy(ImVec2(0, 2 * s));
    }

    // "6 7 / 4 5 / 1 2 3": rows from front to back, hero numbers 1-7, each at most once.
    static std::vector<std::vector<int>> ParseRows(const std::string& text)
    {
        std::vector<std::vector<int>> rows;
        std::vector<int> row;
        bool used[8] = {};
        auto flush = [&] {
            if (!row.empty()) rows.push_back(std::move(row));
            row.clear();
        };
        for (const char ch : text) {
            if (ch >= '1' && ch <= '7') {
                const int n = ch - '0';
                if (!used[n]) { used[n] = true; row.push_back(n); }
            }
            else if (ch == '/' || ch == '\n' || ch == '|' || ch == ';') flush();
        }
        flush();
        return rows;
    }

    std::vector<std::vector<int>> FormationRows(int index) const
    {
        const int builtin = static_cast<int>(std::size(kFormationRows));
        if (index < 0) index = 0;
        if (index < builtin) {
            std::vector<std::vector<int>> rows;
            for (const int* const* row = kFormationRows[index]; *row; ++row) {
                std::vector<int>& r = rows.emplace_back();
                for (const int* n = *row; *n; ++n) r.push_back(*n);
            }
            return rows;
        }
        const size_t custom = static_cast<size_t>(index - builtin);
        return custom < settings_.custom_formations.size() ? ParseRows(settings_.custom_formations[custom].rows) : std::vector<std::vector<int>>{};
    }

    int edit_index_ = -1;
    char edit_name_[64] = {};
    char edit_rows_[128] = {};
    bool open_editor_ = false;

    void OpenFormationEditor(int custom_index)
    {
        edit_index_ = custom_index;
        const CustomFormation* f = custom_index >= 0 ? &settings_.custom_formations[static_cast<size_t>(custom_index)] : nullptr;
        std::snprintf(edit_name_, sizeof(edit_name_), "%s", f ? f->name.c_str() : "");
        std::snprintf(edit_rows_, sizeof(edit_rows_), "%s", f ? f->rows.c_str() : "6 7 / 4 5 / 1 2 3");
        open_editor_ = true;
    }

    bool DrawFormationEditor()
    {
        if (open_editor_) {
            ImGui::OpenPopup("##formedit");
            open_editor_ = false;
        }
        bool changed = false;
        if (ImGui::BeginPopup("##formedit")) {
            ImGui::TextUnformatted(TR("Name:"));
            ImGui::SetNextItemWidth(220 * sdk::Scale());
            ImGui::InputText("##formname", edit_name_, sizeof(edit_name_));
            ImGui::TextUnformatted(TR("Rows, front to back:"));
            ImGui::SetNextItemWidth(220 * sdk::Scale());
            ImGui::InputText("##formrows", edit_rows_, sizeof(edit_rows_));
            ui::HelpTooltip(TR("Hero numbers 1-7, a slash starts a new row. Example: 6 7 / 4 5 / 1 2 3 puts heroes 6 and 7 in front and 1, 2 and 3 in the back."));
            const bool valid = !ParseRows(edit_rows_).empty();
            if (!valid) ui::TextSecondary(TR("Enter at least one hero number."));
            ImGui::BeginDisabled(!valid);
            if (ImGui::Button(TR("Save##formedit"))) {
                CustomFormation f{edit_name_[0] ? edit_name_ : edit_rows_, edit_rows_};
                if (edit_index_ >= 0) settings_.custom_formations[static_cast<size_t>(edit_index_)] = std::move(f);
                else {
                    settings_.custom_formations.push_back(std::move(f));
                    edit_index_ = static_cast<int>(settings_.custom_formations.size()) - 1;
                }
                settings_.formation = static_cast<int>(std::size(kFormationNames)) + edit_index_;
                changed = true;
                ImGui::CloseCurrentPopup();
            }
            ImGui::EndDisabled();
            ImGui::SameLine();
            if (ImGui::Button(TR("Cancel##formedit"))) ImGui::CloseCurrentPopup();
            ImGui::EndPopup();
        }
        return changed;
    }

    struct Placement { int number; GW::GamePos pos; };

    // Formation slots around (cx, cy). Front is towards the target, else towards the centre from the
    // player (else the facing direction).
    std::vector<Placement> ComputePlacements(size_t hero_count, const GW::AgentLiving* me, float cx, float cy) const
    {
        float fx = me->rotation_cos, fy = me->rotation_sin;
        if (const auto* target = GW::Agents::GetTarget(); target && target->agent_id != me->agent_id) {
            const float dx = target->pos.x - me->pos.x, dy = target->pos.y - me->pos.y;
            const float len = std::sqrt(dx * dx + dy * dy);
            if (len > 1.0f) { fx = dx / len; fy = dy / len; }
        }
        else {
            const float dx = cx - me->pos.x, dy = cy - me->pos.y;
            const float len = std::sqrt(dx * dx + dy * dy);
            if (len > 1.0f) { fx = dx / len; fy = dy / len; }
        }
        const float rx = fy, ry = -fx;
        const int range_index = std::clamp(settings_.spacing_range, 0, static_cast<int>(std::size(kRangeUnits)) - 1);
        const float d = kRangeUnits[range_index] + kRangeMargin;

        std::vector<std::vector<int>> rows;
        for (const auto& row : FormationRows(settings_.formation)) {
            std::vector<int> present;
            for (const int number : row) {
                if (static_cast<size_t>(number) <= hero_count) present.push_back(number);
            }
            if (!present.empty()) rows.push_back(std::move(present));
        }

        std::vector<Placement> placements;
        const float rows_mid = (static_cast<float>(rows.size()) - 1.0f) * 0.5f;
        for (size_t r = 0; r < rows.size(); ++r) {
            const float forward = (rows_mid - static_cast<float>(r)) * d;
            const float cols_mid = (static_cast<float>(rows[r].size()) - 1.0f) * 0.5f;
            for (size_t c = 0; c < rows[r].size(); ++c) {
                const float side = (static_cast<float>(c) - cols_mid) * d;
                placements.push_back({rows[r][c], GW::GamePos(cx + fx * forward + rx * side, cy + fy * forward + ry * side, me->pos.zplane)});
            }
        }
        return placements;
    }

    // The ground point under a screen pixel: the player's height first, then refined with the map altitude.
    static bool PickGround(ImVec2 mouse, const GW::AgentLiving* me, float& x, float& y)
    {
        float z = me->z;
        for (int i = 0; i < 3; ++i) {
            if (!world_renderer::ScreenToWorld(mouse.x, mouse.y, z, x, y)) return false;
            const GW::GamePos probe(x, y, me->pos.zplane);
            const float alt = GW::Map::QueryAltitude(&probe, 5.f);
            if (std::isfinite(alt) && alt != 0.f) z = alt;
        }
        return true;
    }

    // Placement mode after "Flag": a preview of the formation follows the cursor, a left click flags.
    void DrawPlacement()
    {
        if (!placing_) return;
        const auto* me = sdk::GameplayAllowed() ? GW::Agents::GetControlledCharacter() : nullptr;
        if (!me) {
            placing_ = false;
            place_click_ = false;
            return;
        }
        const bool clicked = std::exchange(place_click_, false);
        const ImVec2 mouse = clicked ? place_click_pos_ : ImGui::GetIO().MousePos;
        float cx = 0, cy = 0;
        const bool on_ground = PickGround(mouse, me, cx, cy);
        if (clicked) {
            placing_ = false;
            if (on_ground) {
                const auto placements = ComputePlacements(place_hero_count_, me, cx, cy);
                GW::GameThread::Enqueue([placements] {
                    for (const auto& p : placements) GW::PartyMgr::FlagHero(static_cast<uint32_t>(p.number), p.pos);
                });
            }
            return;
        }
        ImDrawList* d = ImGui::GetForegroundDrawList();
        const float s = sdk::Scale();
        if (on_ground) {
            for (const auto& p : ComputePlacements(place_hero_count_, me, cx, cy)) {
                float sx, sy;
                if (!world_renderer::WorldToScreen(p.pos.x, p.pos.y, me->z, sx, sy)) continue;
                const float r = 9.f * s;
                d->AddCircleFilled(ImVec2(sx, sy), r, IM_COL32(40, 120, 220, 170));
                d->AddCircle(ImVec2(sx, sy), r, IM_COL32(255, 255, 255, 220), 0, 1.5f);
                const std::string label = std::to_string(p.number);
                const ImVec2 ts = ImGui::CalcTextSize(label.c_str());
                d->AddText(ImVec2(sx - ts.x * 0.5f, sy - ts.y * 0.5f), IM_COL32(255, 255, 255, 255), label.c_str());
            }
        }
        const std::string hint = TR("Click to set the formation centre - right click / Esc cancels");
        d->AddText(ImVec2(mouse.x + 16 * s, mouse.y + 16 * s), IM_COL32(255, 255, 255, 240), hint.c_str());
    }

    bool placing_ = false;
    bool place_click_ = false;
    bool eat_left_up_ = false;
    bool eat_right_up_ = false;
    size_t place_hero_count_ = 0;
    ImVec2 place_click_pos_{};

    // ---- nicknames ---------------------------------------------------------------------------

    // The nicknames live in hero_nicknames (also set by the build loader); the settings only persist them.
    static std::string NicknameOf(uint32_t hero_id) { return hero_nicknames::Get(hero_id); }
    static void SetNickname(uint32_t hero_id, const std::string& name) { hero_nicknames::Set(hero_id, name); }

    void DrawNicknameBar(const std::vector<Hero>& heroes, float s)
    {
        if (ImGui::Button(TR("Reset nicknames##nick"))) {
            for (const auto& h : heroes) SetNickname(h.hero_id, std::string());
        }
        ImGui::SameLine();
        // Toggle: shows the group statistics instead of the heroes, and back.
        if (ImGui::Button(show_stats_ ? TR("HeroBoard##toggle") : TR("Group statistics##toggle"))) show_stats_ = !show_stats_;
        ImGui::Dummy(ImVec2(0, 2 * s));
    }

    // Right click on the hero's name area: rename by hand.
    void NicknamePopup(const Hero& hero, ImVec2 a, ImVec2 b, bool edit_clicked)
    {
        if (edit_clicked || (ImGui::IsMouseHoveringRect(a, b) && ImGui::IsWindowHovered() && ImGui::IsMouseClicked(ImGuiMouseButton_Right))) {
            std::snprintf(edit_buf_, sizeof(edit_buf_), "%s", NicknameOf(hero.hero_id).c_str());
            ImGui::OpenPopup("##nickedit");
        }
        if (ImGui::BeginPopup("##nickedit")) {
            ImGui::TextUnformatted(TR("Nickname:"));
            ImGui::SetNextItemWidth(160 * sdk::Scale());
            if (ImGui::IsWindowAppearing()) ImGui::SetKeyboardFocusHere();
            const bool enter = ImGui::InputText("##nickin", edit_buf_, sizeof(edit_buf_), ImGuiInputTextFlags_EnterReturnsTrue);
            const bool ok = ImGui::Button(TR("OK##nick"));
            ImGui::SameLine();
            const bool reset = ImGui::Button(TR("Reset##nick"));
            if (enter || ok || reset) {
                SetNickname(hero.hero_id, reset ? std::string() : std::string(edit_buf_));
                ImGui::CloseCurrentPopup();
            }
            ImGui::EndPopup();
        }
    }

    char edit_buf_[64] = {};
    bool show_stats_ = false;
    PartyStatistics stats_panel_;

    // Per hero block heights in unscaled pixels: header, bars, skills, spacing.
    float HeroHeight(Mode mode, float s) const
    {
        switch (mode) {
        case Mode::Compact: return 24 * s;
        case Mode::Medium: return (2 * 20 + (settings_.show_skills ? 34 : 0) + 6) * s;
        case Mode::Max: return (18 + 46 + (settings_.show_skills ? 31 : 0) + 8) * s;
        }
        return 24 * s;
    }

    // Icon size is shared by all heroes: if one hero's icons no longer fit, all shrink; when everything fits again,
    // all grow back. Changes are applied at most every 5 seconds.
    bool shared_big_ = true;
    float shared_compact_ = 0.0f;
    double last_icon_change_ = -1000.0;

    void UpdateSharedIcons(const std::vector<Hero>& heroes, Mode mode, float width, float s)
    {
        const float status_x0 = StatusX0(mode, width, s);
        const float gw = width - status_x0;
        const float region_h = mode == Mode::Compact ? HeroHeight(mode, s) - 4 * s : 64 * s;
        bool want_big = true;
        float want_compact = BaseIcon(mode, s);
        for (const auto& hero : heroes) {
            if (!hero.living) continue;
            std::vector<Status> harmful, buffs;
            CollectStatus(hero.agent_id, harmful, buffs);
            if (mode == Mode::Compact) {
                int rows = 1;
                want_compact = std::min(want_compact, FitIcons(gw, region_h, harmful.size() + buffs.size(), BaseIcon(mode, s), 9 * s, 2, rows));
            }
            else {
                const float quarter = (region_h - 6.0f) * 0.25f;
                const float big = quarter * 2.0f + 2.0f;
                const int per_row = std::max(1, static_cast<int>((gw + 2.0f) / (big + 2.0f)));
                if (static_cast<int>(buffs.size()) > per_row || static_cast<int>(harmful.size()) > per_row) want_big = false;
            }
        }
        const double now = ImGui::GetTime();
        if (shared_compact_ <= 0.0f) { shared_compact_ = want_compact; shared_big_ = want_big; return; }
        if (mode == Mode::Compact ? std::fabs(want_compact - shared_compact_) > 0.5f : want_big != shared_big_) {
            if (now - last_icon_change_ >= 5.0) {
                shared_compact_ = want_compact;
                shared_big_ = want_big;
                last_icon_change_ = now;
            }
        }
        // Never draw larger than what fits in compact mode when the window just got narrower than the held size.
        if (mode == Mode::Compact) shared_compact_ = std::min(shared_compact_, BaseIcon(mode, s));
    }

    static std::vector<Hero> CollectHeroes()
    {
        std::vector<Hero> out;
        const GW::PartyInfo* party = GW::PartyMgr::GetPartyInfo();
        if (!party) return out;
        const uint32_t me = static_cast<uint32_t>(GW::PlayerMgr::GetPlayerNumber());
        int n = 0;
        for (const auto& h : party->heroes) {
            if (h.owner_player_id != me) continue;
            Hero hero;
            hero.agent_id = h.agent_id;
            hero.hero_id = static_cast<uint32_t>(h.hero_id);
            hero.number = ++n;
            const GW::Agent* agent = GW::Agents::GetAgentByID(h.agent_id);
            hero.living = agent ? agent->GetAsAgentLiving() : nullptr;
            out.push_back(hero);
        }
        return out;
    }

    static int BehaviorOf(uint32_t agent_id)
    {
        if (const auto* world = GW::GetWorldContext(); world && world->hero_flags.valid()) {
            for (const auto& f : world->hero_flags) {
                if (f.agent_id == agent_id) return std::clamp(static_cast<int>(f.hero_behavior), 0, 2);
            }
        }
        return -1;
    }

    static void SetBehavior(uint32_t agent_id, int behavior)
    {
        if (!sdk::GameplayAllowed()) return;
        GW::GameThread::Enqueue([agent_id, behavior] { GW::PartyMgr::SetHeroBehavior(agent_id, static_cast<GW::HeroBehavior>(behavior)); });
    }

    // ---- drawing helpers --------------------------------------------------------------------

    static ImVec2 TextSize(float size, const char* text)
    {
        return sdk::Host().font_regular->CalcTextSizeA(size, FLT_MAX, 0.0f, text);
    }

    static void Text(ImDrawList* d, ImVec2 pos, float size, ImU32 color, const std::string& text, bool bold = false)
    {
        ImFont* font = bold ? sdk::Host().font_bold : sdk::Host().font_regular;
        constexpr ImU32 shadow = IM_COL32(0, 0, 0, 220);
        d->AddText(font, size, ImVec2(pos.x + 1, pos.y + 1), shadow, text.c_str());
        d->AddText(font, size, pos, color, text.c_str());
    }

    struct Vitals {
        float hp_frac = 0, hp = 0, en_frac = 0, en = 0;
        float hp_pips = 0, en_pips = 0;  // regeneration (+) / degeneration (-) in whole pips
    };

    // The game only refreshes a hero's energy now and then. Between two refreshes the value is
    // advanced with the regeneration rate, so the bar does not stand still.
    struct EnergyTrack {
        float raw = -1.0f;
        double since = 0.0;
    };

    static float ExtrapolateEnergy(uint32_t agent_id, float raw, float max_en, float rate_per_sec)
    {
        static std::map<uint32_t, EnergyTrack> tracks;
        const double now = ImGui::GetTime();
        auto& t = tracks[agent_id];
        if (std::fabs(t.raw - raw) > 0.01f || now < t.since) {
            t.raw = raw;
            t.since = now;
        }
        // Only bridge a short gap: a hero that spends energy is not reported between refreshes,
        // so a longer extrapolation drifts to a full bar while the game shows an empty one.
        const float elapsed = static_cast<float>(std::min(now - t.since, 2.0));
        return std::clamp(raw + rate_per_sec * elapsed, 0.0f, max_en);
    }

    // A regeneration value is a fraction of the maximum per second; anything larger is already whole pips.
    static float HealthPips(float regen, float max_hp)
    {
        if (std::fabs(regen) > 1.0f) return regen;
        return max_hp > 1.0f ? regen * max_hp / 2.0f : 0.0f;
    }

    static float EnergyPips(float regen, float max_en)
    {
        if (std::fabs(regen) > 1.0f) return regen;
        if (max_en <= 1.0f) return 0.0f;
        // As a fraction of the maximum per second (1 pip = 1/3 energy per second) ...
        const float as_fraction = regen * max_en * 3.0f;
        // ... but if that gives more than the game's 10 pips the value is energy per second.
        return std::fabs(as_fraction) <= 10.5f ? as_fraction : regen * 3.0f;
    }

    // Small arrows at the right edge of a bar: green up = regeneration, red down = degeneration, one per pip.
    static void DrawPips(ImDrawList* d, ImVec2 a, ImVec2 b, float pips)
    {
        const int n = std::min(10, static_cast<int>(std::lround(std::fabs(pips))));
        if (n == 0) return;
        const bool up = pips > 0;
        const float h = std::max(4.0f, (b.y - a.y) * 0.42f), w = h * 1.1f;
        const ImU32 col = up ? IM_COL32(90, 230, 90, 255) : IM_COL32(240, 70, 70, 255);
        const float cy = (a.y + b.y) * 0.5f;
        float x = b.x - 3.0f - w;
        for (int i = 0; i < n && x > a.x; ++i, x -= w + 1.0f) {
            if (up) {
                d->AddTriangleFilled(ImVec2(x + w * 0.5f, cy - h * 0.5f), ImVec2(x, cy + h * 0.5f), ImVec2(x + w, cy + h * 0.5f), col);
                d->AddTriangle(ImVec2(x + w * 0.5f, cy - h * 0.5f), ImVec2(x, cy + h * 0.5f), ImVec2(x + w, cy + h * 0.5f), IM_COL32(0, 0, 0, 200));
            }
            else {
                d->AddTriangleFilled(ImVec2(x, cy - h * 0.5f), ImVec2(x + w, cy - h * 0.5f), ImVec2(x + w * 0.5f, cy + h * 0.5f), col);
                d->AddTriangle(ImVec2(x, cy - h * 0.5f), ImVec2(x + w, cy - h * 0.5f), ImVec2(x + w * 0.5f, cy + h * 0.5f), IM_COL32(0, 0, 0, 200));
            }
        }
    }

    // Health and energy of another agent: the fractions are on the agent, the absolute values come
    // from the map agent when the game fills them.
    // Without a living agent (heroes in towns have none): the map agent, else full bars, since
    // heroes are always restored in a town.
    static Vitals ReadVitalsNoAgent(uint32_t agent_id)
    {
        Vitals v;
        v.hp_frac = v.en_frac = 1.0f;
        v.hp = v.en = -1.0f;
        if (const auto* m = GW::Agents::GetMapAgentByID(agent_id)) {
            if (m->max_health > 1.0f && m->cur_health >= 0.0f && m->cur_health <= m->max_health) {
                v.hp = m->cur_health;
                v.hp_frac = m->cur_health / m->max_health;
                v.hp_pips = HealthPips(m->health_regen, m->max_health);
            }
            if (m->max_energy > 1.0f && m->cur_energy >= 0.0f && m->cur_energy <= m->max_energy) {
                v.en_pips = EnergyPips(m->energy_regen, m->max_energy);
                v.en = ExtrapolateEnergy(agent_id, m->cur_energy, m->max_energy, v.en_pips / 3.0f);
                v.en_frac = v.en / m->max_energy;
            }
        }
        return v;
    }

    static Vitals ReadVitals(const GW::AgentLiving& l)
    {
        Vitals v;
        v.hp_frac = std::clamp(l.hp, 0.0f, 1.0f);
        float max_hp = static_cast<float>(l.max_hp), max_en = static_cast<float>(l.max_energy);
        v.en_frac = l.energy;
        float en_regen = l.energy_regen;
        bool have_map = false;
        if (const auto* m = GW::Agents::GetMapAgentByID(l.agent_id)) {
            if (m->max_health > 1.0f) max_hp = m->max_health;
            if (m->max_energy > 1.0f) {
                max_en = m->max_energy;
                en_regen = m->energy_regen;
                if (m->cur_energy >= 0.0f && m->cur_energy <= m->max_energy) {
                    // Two sources: the map agent's absolute value and the living agent's fraction.
                    // Either can be stale (a hero that spends energy), so use whichever changed last.
                    static std::map<uint32_t, std::pair<double, double>> changed;  // map, agent
                    static std::map<uint32_t, std::pair<float, float>> last;
                    const double now = ImGui::GetTime();
                    auto& c = changed[l.agent_id];
                    auto& ls = last[l.agent_id];
                    if (std::fabs(ls.first - m->cur_energy) > 0.01f) { ls.first = m->cur_energy; c.first = now; }
                    if (std::fabs(ls.second - l.energy) > 0.001f) { ls.second = l.energy; c.second = now; }
                    if (c.second > c.first + 0.01 && l.energy >= 0.0f && l.energy <= 1.0f) {
                        v.en = l.energy * m->max_energy;
                        v.en_frac = l.energy;
                    }
                    else {
                        v.en = ExtrapolateEnergy(l.agent_id, m->cur_energy, m->max_energy, EnergyPips(en_regen, max_en) / 3.0f);
                        v.en_frac = v.en / m->max_energy;
                    }
                    have_map = true;
                }
            }
        }
        v.en_frac = std::clamp(v.en_frac, 0.0f, 1.0f);
        v.hp = max_hp > 1.0f ? v.hp_frac * max_hp : -1.0f;
        if (!have_map) v.en = max_en > 1.0f ? v.en_frac * max_en : -1.0f;
        v.hp_pips = HealthPips(l.hp_pips, max_hp);
        v.en_pips = EnergyPips(en_regen, max_en);
        return v;
    }

    static std::string Number(float value, float frac)
    {
        return value >= 0.0f ? std::format("{}", static_cast<int>(std::lround(value))) : std::format("{:.0f}%", frac * 100.0f);
    }

    static void Bar(ImDrawList* d, ImVec2 a, ImVec2 b, float frac, ImU32 fill, const std::string& text, bool dead, float pips = 0.0f)
    {
        d->AddRectFilled(a, b, IM_COL32(12, 12, 12, 230));
        frac = std::clamp(frac, 0.0f, 1.0f);
        if (frac > 0.0f) d->AddRectFilled(ImVec2(a.x + 1, a.y + 1), ImVec2(a.x + 1 + (b.x - a.x - 2) * frac, b.y - 1), dead ? IM_COL32(70, 70, 70, 255) : fill);
        d->AddRect(a, b, IM_COL32(0, 0, 0, 255));
        const float fs = std::max(9.0f, (b.y - a.y) - 3.0f);
        const ImVec2 ts = TextSize(fs, text.c_str());
        Text(d, ImVec2((a.x + b.x - ts.x) * 0.5f, (a.y + b.y - ts.y) * 0.5f), fs, IM_COL32(255, 255, 255, 255), text);
        if (!dead) DrawPips(d, a, b, pips);
    }

    // Lightning bolt, shield, cross: the three behaviours, like the game's own buttons.
    static bool BehaviorButton(const char* id, int behavior, bool active, ImVec2 pos, float size)
    {
        ImGui::SetCursorScreenPos(pos);
        const bool pressed = ImGui::InvisibleButton(id, ImVec2(size, size));
        const bool hover = ImGui::IsItemHovered();
        auto* d = ImGui::GetWindowDrawList();
        const ImVec2 a = pos, b(pos.x + size, pos.y + size);
        d->AddRectFilled(a, b, active ? IM_COL32(70, 70, 70, 240) : IM_COL32(20, 20, 20, 220), size * 0.12f);
        d->AddRect(a, b, hover ? IM_COL32(255, 255, 255, 255) : (active ? IM_COL32(200, 200, 200, 255) : IM_COL32(90, 90, 90, 255)), size * 0.12f);
        const float u = size / 10.0f;
        auto P = [&](float x, float y) { return ImVec2(pos.x + x * u, pos.y + y * u); };
        const ImU32 white = IM_COL32(235, 235, 235, 255);
        if (behavior == 0) {
            d->AddTriangleFilled(P(6, 1.5f), P(2.5f, 5.5f), P(5, 5.5f), white);
            d->AddTriangleFilled(P(5, 4.5f), P(7.5f, 4.5f), P(4, 8.5f), white);
            d->AddTriangleFilled(P(4.6f, 4.5f), P(7.5f, 4.5f), P(5.3f, 5.8f), white);
        }
        else if (behavior == 1) {
            const ImU32 yellow = IM_COL32(235, 215, 20, 255);
            d->AddTriangleFilled(P(2, 2), P(8, 2), P(5, 8.6f), yellow);
            d->AddRectFilled(P(2, 2), P(8, 5), yellow);
            d->AddRect(P(2, 2), P(8, 5), IM_COL32(0, 0, 0, 120));
        }
        else {
            d->AddLine(P(2.5f, 2.5f), P(7.5f, 7.5f), white, std::max(1.5f, u * 1.3f));
            d->AddLine(P(7.5f, 2.5f), P(2.5f, 7.5f), white, std::max(1.5f, u * 1.3f));
        }
        if (hover) ImGui::SetTooltip("%s", TR(kBehaviorNames[behavior]));
        return pressed;
    }

    void DrawAllBar(const std::vector<Hero>& heroes, float s)
    {
        ImGui::AlignTextToFramePadding();
        ImGui::TextUnformatted(TR("All heroes:"));
        for (int b = 0; b < 3; ++b) {
            ImGui::SameLine();
            if (ImGui::Button(std::format("{}##all{}", TR(kBehaviorNames[b]), b).c_str())) {
                for (const auto& h : heroes) SetBehavior(h.agent_id, b);
            }
        }
        ImGui::Dummy(ImVec2(0, 2 * s));
    }

    // ---- status ----------------------------------------------------------------------------

    static void CollectStatus(uint32_t agent_id, std::vector<Status>& harmful, std::vector<Status>& buffs)
    {
        const auto* effects = GW::Effects::GetAgentEffects(agent_id);
        if (!effects || !effects->valid()) return;
        for (const auto& e : *effects) {
            if (e.skill_id == GW::Constants::SkillID::No_Skill) continue;
            const auto* data = GW::SkillbarMgr::GetSkillConstantData(e.skill_id);
            if (!data) continue;
            using T = GW::Constants::SkillType;
            const uint32_t id = static_cast<uint32_t>(e.skill_id);
            switch (data->type) {
            case T::Condition:
            case T::Hex: harmful.push_back({id, true}); break;
            case T::Title:
            case T::Bounty:
            case T::Scroll:
            case T::Environmental:
            case T::EnvironmentalTrap:
            case T::Disguise: break;
            default: buffs.push_back({id, false}); break;
            }
        }
        // Conditions before hexes.
        std::ranges::stable_sort(harmful, [](const Status& a, const Status& b) { return IsCondition(a.skill_id) && !IsCondition(b.skill_id); });
    }

    static bool IsCondition(uint32_t skill_id)
    {
        const auto* data = GW::SkillbarMgr::GetSkillConstantData(static_cast<GW::Constants::SkillID>(skill_id));
        return data && data->type == GW::Constants::SkillType::Condition;
    }

    // Largest icon size (<= base) so `count` icons fit `width` x `height` in at most `max_rows` rows.
    static float FitIcons(float width, float height, size_t count, float base, float min_icon, int max_rows, int& rows_out)
    {
        const float gap = 2.0f;
        float icon = min_icon;
        rows_out = max_rows;
        for (int r = 1; r <= max_rows; ++r) {
            const float sz = std::min(base, (height - static_cast<float>(r - 1) * gap) / static_cast<float>(r));
            if (sz < min_icon) break;
            const int per_row = std::max(1, static_cast<int>((width + gap) / (sz + gap)));
            icon = sz;
            rows_out = r;
            if (static_cast<size_t>(per_row * r) >= count) return sz;
        }
        return std::max(icon, min_icon);
    }

    // Icons from `origin` rightwards in rows, `rows` rows at most; what does not fit becomes "+N".
    static void IconGrid(ImDrawList* d, ImVec2 origin, float width, float icon, int rows, const std::vector<Status>& list)
    {
        if (list.empty() || width < icon) return;
        const float gap = 2.0f;
        const int per_row = std::max(1, static_cast<int>((width + gap) / (icon + gap)));
        const int capacity = per_row * rows;
        const bool overflow = static_cast<int>(list.size()) > capacity;
        const int shown = overflow ? capacity - 1 : static_cast<int>(list.size());
        for (int i = 0; i < shown; ++i) {
            const ImVec2 a(origin.x + static_cast<float>(i % per_row) * (icon + gap), origin.y + static_cast<float>(i / per_row) * (icon + gap));
            DrawStatusIcon(d, list[static_cast<size_t>(i)], a, icon);
        }
        if (overflow) {
            const int i = capacity - 1;
            const ImVec2 a(origin.x + static_cast<float>(i % per_row) * (icon + gap), origin.y + static_cast<float>(i / per_row) * (icon + gap));
            const std::string more = std::format("+{}", static_cast<int>(list.size()) - shown);
            d->AddRectFilled(a, ImVec2(a.x + icon, a.y + icon), IM_COL32(0, 0, 0, 200));
            const float fs = std::max(8.0f, icon * 0.6f);
            const ImVec2 ts = TextSize(fs, more.c_str());
            Text(d, ImVec2(a.x + (icon - ts.x) * 0.5f, a.y + (icon - ts.y) * 0.5f), fs, IM_COL32(255, 255, 255, 255), more);
            if (ImGui::IsMouseHoveringRect(a, ImVec2(a.x + icon, a.y + icon))) {
                std::string all;
                for (size_t k = static_cast<size_t>(shown); k < list.size(); ++k) all += (k > static_cast<size_t>(shown) ? "\n" : "") + game_text::SkillName(list[k].skill_id);
                ImGui::SetTooltip("%s", all.c_str());
            }
        }
    }

    static void DrawStatusIcon(ImDrawList* d, const Status& st, ImVec2 a, float icon)
    {
        const ImVec2 b(a.x + icon, a.y + icon);
        d->AddRectFilled(a, b, IM_COL32(0, 0, 0, 200));
        skill_icons::Draw(d, st.skill_id, ImVec2(a.x + 1, a.y + 1), ImVec2(b.x - 1, b.y - 1));
        d->AddRect(a, b, st.harmful ? IM_COL32(200, 120, 255, 255) : IM_COL32(120, 200, 255, 255));
        if (ImGui::IsMouseHoveringRect(a, b)) ImGui::SetTooltip("%s", game_text::SkillName(st.skill_id).c_str());
    }

    // ---- hero ------------------------------------------------------------------------------

    void HeroParts(const Hero& h, std::string& prof, std::string& name) const
    {
        name = NicknameOf(h.hero_id);
        if (name.empty()) name = game_text::AgentName(h.agent_id);
        if (name.empty()) name = build_loader::HeroName(h.hero_id);
        prof.clear();
        if (h.living) {
            const auto p = std::min<size_t>(static_cast<size_t>(h.living->primary), 10);
            const auto sc = std::min<size_t>(static_cast<size_t>(h.living->secondary), 10);
            prof = std::format("{}{}{}{} ", gwr::i18n::ProfessionShort(p), sc ? "/" : "", gwr::i18n::ProfessionShort(sc), h.living->level);
        }
    }

    std::string HeroLabel(const Hero& h, bool with_number) const
    {
        std::string prof, name;
        HeroParts(h, prof, name);
        return with_number ? TRF("Hero {}: {}{}", h.number, prof, name) : std::format("{}{}", prof, name);
    }

    // Compact (one line) column widths. Wider window: only the status grows. Narrower: first class/level
    // disappear, then health/energy shrink, and last the name is cut. Room for 3 status icons is always kept.
    struct CompactLayout {
        float prof_w = 0, name_w = 0, hp_w = 0, en_w = 0;
    };
    CompactLayout cl_;

    void ComputeCompactLayout(const std::vector<Hero>& heroes, float width, float s)
    {
        const float fs = 13 * s, btn_sz = 16 * s;
        float prof_ideal = 0, name_ideal = 0;
        for (const auto& h : heroes) {
            std::string prof, name;
            HeroParts(h, prof, name);
            prof_ideal = std::max(prof_ideal, TextSize(fs, prof.c_str()).x);
            name_ideal = std::max(name_ideal, TextSize(fs, name.c_str()).x);
        }
        name_ideal += 17 * s;  // pencil
        const float hp_max = 92 * s, en_max = 58 * s, hp_min = 40 * s, en_min = 30 * s, name_min = 22 * s;
        const float status_min = 3 * (BaseIcon(Mode::Compact, s) + 2 * s);
        const float avail = width - 3 * (btn_sz + 2 * s) - 3 * s - status_min;

        CompactLayout c;
        c.prof_w = prof_ideal;
        c.name_w = name_ideal;
        c.hp_w = hp_max;
        c.en_w = en_max;
        if (avail < c.prof_w + c.name_w + c.hp_w + c.en_w) c.prof_w = 0;
        if (avail < c.name_w + c.hp_w + c.en_w) {
            const float bars_avail = std::max(hp_min + en_min, avail - c.name_w);
            const float t = std::clamp((bars_avail - (hp_min + en_min)) / ((hp_max + en_max) - (hp_min + en_min)), 0.0f, 1.0f);
            c.hp_w = hp_min + (hp_max - hp_min) * t;
            c.en_w = en_min + (en_max - en_min) * t;
            c.name_w = std::clamp(avail - c.hp_w - c.en_w, name_min, name_ideal);
        }
        cl_ = c;
    }

    static float BaseIcon(Mode mode, float s) { return mode == Mode::Compact ? 16 * s : (mode == Mode::Max ? 26 * s : 22 * s); }
    float StatusX0(Mode mode, float width, float s) const
    {
        const float btn_sz = mode == Mode::Compact ? 16 * s : (mode == Mode::Max ? 20 * s : 18 * s);
        const float bw0 = std::clamp(width * 0.38f, 90 * s, 170 * s);
        return mode == Mode::Compact
                   ? cl_.prof_w + cl_.name_w + cl_.hp_w + cl_.en_w + 3 * (btn_sz + 2 * s) + 3 * s
                   : bw0 + 6 * s + 3 * (btn_sz + 2 * s) + 4 * s;
    }

    void DrawHero(const Hero& hero, Mode mode, float width, float s)
    {
        auto* d = ImGui::GetWindowDrawList();
        const ImVec2 origin = ImGui::GetCursorScreenPos();
        const bool alive = hero.living != nullptr;
        bool edit_clicked = false;
        const bool dead = alive && hero.living->GetIsDead();
        const Vitals v = alive ? ReadVitals(*hero.living) : ReadVitalsNoAgent(hero.agent_id);
        const ImU32 hp_col = IM_COL32(190, 25, 25, 255), en_col = IM_COL32(40, 100, 210, 255);
        const int beh = BehaviorOf(hero.agent_id);
        std::vector<Status> harmful, buffs;
        if (alive) CollectStatus(hero.agent_id, harmful, buffs);
        const ImU32 name_col = alive ? party_window::ProfessionColor(static_cast<uint32_t>(hero.living->primary)) : IM_COL32(150, 150, 150, 255);
        std::vector<Status> all = harmful;
        all.insert(all.end(), buffs.begin(), buffs.end());
        const bool max = mode == Mode::Max;
        const float base_icon = BaseIcon(mode, s);
        const float btn_sz = mode == Mode::Compact ? 16 * s : (max ? 20 * s : 18 * s);
        const float bw0 = std::clamp(width * 0.38f, 90 * s, 170 * s);
        const float status_x0 = StatusX0(mode, width, s);
        // Fixed hero height; the status icons adapt to the room they have (up to 4 rows, 2 when compact).
        const float height = HeroHeight(mode, s);
        const float region_h = mode == Mode::Compact ? height - 4 * s : 64 * s;
        int rows = 1;
        float icon_sz = FitIcons(width - status_x0, region_h, all.size(), base_icon, (mode == Mode::Compact ? 9 : 12) * s, mode == Mode::Compact ? 2 : 4, rows);
        if (mode == Mode::Compact && shared_compact_ > 0.0f) {
            icon_sz = shared_compact_;
            rows = std::clamp(static_cast<int>((region_h + 2.0f) / (icon_sz + 2.0f)), 1, 2);
        }
        // Full-size modes: four equal rows; top two for buffs, bottom two for debuffs. Icons start two rows high
        // (one row) and shrink to one row high (two rows) once the width is used up.
        const float quarter = (region_h - 6.0f) * 0.25f;
        float buff_sz = 0, harm_sz = 0;
        int buff_rows = 1, harm_rows = 1;
        if (mode != Mode::Compact) {
            auto layout = [&](size_t, float& sz, int& r) {
                const float big = quarter * 2.0f + 2.0f;
                if (shared_big_) { sz = big; r = 1; }
                else { sz = quarter; r = 2; }
            };
            layout(buffs.size(), buff_sz, buff_rows);
            layout(harmful.size(), harm_sz, harm_rows);
        }

        if (mode == Mode::Compact) {
            const float rh = height - 2 * s, bar_h = 14 * s, y = origin.y + (rh - bar_h) * 0.5f + 1 * s;
            const float fs = 13 * s, btn = btn_sz;
            float x = origin.x;
            const float name_w = cl_.prof_w + cl_.name_w, hp_w = cl_.hp_w, en_w = cl_.en_w;
            std::string prof, nm;
            HeroParts(hero, prof, nm);
            const std::string label = cl_.prof_w > 0 ? prof + nm : nm;
            d->PushClipRect(ImVec2(x, origin.y), ImVec2(x + name_w - 3 * s, origin.y + height), true);
            Text(d, ImVec2(x, origin.y + (rh - fs) * 0.5f), fs, name_col, label);
            d->PopClipRect();
            edit_clicked = EditButton(d, ImVec2(x + std::min(TextSize(fs, label.c_str()).x + 3 * s, name_w - 14 * s), origin.y + (rh - 11 * s) * 0.5f), 11 * s);
            x += name_w;
            Bar(d, ImVec2(x, y), ImVec2(x + hp_w - 3 * s, y + bar_h), v.hp_frac, hp_col, Number(v.hp, v.hp_frac), dead, v.hp_pips);
            x += hp_w;
            Bar(d, ImVec2(x, y), ImVec2(x + en_w - 3 * s, y + bar_h), v.en_frac, en_col, Number(v.en, v.en_frac), dead, v.en_pips);
            x += en_w;
            const float by = origin.y + (rh - btn) * 0.5f + 1 * s;
            for (int b = 0; b < 3; ++b) {
                if (BehaviorButton(std::format("##b{}", b).c_str(), b, beh == b, ImVec2(x, by), btn)) SetBehavior(hero.agent_id, b);
                x += btn + 2 * s;
            }
            x += 3 * s;
            IconGrid(d, ImVec2(x, origin.y + (region_h - (static_cast<float>(rows) * (icon_sz + 2.0f) - 2.0f)) * 0.5f + 1 * s), origin.x + width - x, icon_sz, rows, all);
        }
        else if (mode == Mode::Medium) {
            // 2 rows x 2 columns: name | buffs, health+energy | debuffs.
            const float row_h = 20 * s, lw = bw0;
            const std::string label = HeroLabel(hero, true);
            d->PushClipRect(ImVec2(origin.x, origin.y), ImVec2(origin.x + lw, origin.y + row_h), true);
            Text(d, ImVec2(origin.x, origin.y + (row_h - 14 * s) * 0.5f), 14 * s, name_col, label, true);
            d->PopClipRect();
            edit_clicked = EditButton(d, ImVec2(origin.x + std::min(TextSize(14 * s, label.c_str()).x + 4 * s, lw - 14 * s), origin.y + (row_h - 12 * s) * 0.5f), 12 * s);
            const float bar_h = 16 * s, by2 = origin.y + row_h + (row_h - bar_h) * 0.5f;
            const float en_w = std::max(30 * s, lw * 0.36f), hp_w = lw - en_w;
            Bar(d, ImVec2(origin.x, by2), ImVec2(origin.x + hp_w - 3 * s, by2 + bar_h), v.hp_frac, hp_col, Number(v.hp, v.hp_frac), dead, v.hp_pips);
            Bar(d, ImVec2(origin.x + hp_w, by2), ImVec2(origin.x + lw, by2 + bar_h), v.en_frac, en_col, Number(v.en, v.en_frac), dead, v.en_pips);
            float x = origin.x + lw + 6 * s;
            const float by = origin.y + (2 * row_h - btn_sz) * 0.5f;
            for (int b = 0; b < 3; ++b) {
                if (BehaviorButton(std::format("##b{}", b).c_str(), b, beh == b, ImVec2(x, by), btn_sz)) SetBehavior(hero.agent_id, b);
                x += btn_sz + 2 * s;
            }
            x += 4 * s;
            const float status_w = origin.x + width - x;
            int r1 = 1, r2 = 1;
            const float isz = std::min(FitIcons(status_w, row_h - 2 * s, buffs.size(), row_h - 2 * s, 10 * s, 1, r1),
                                       FitIcons(status_w, row_h - 2 * s, harmful.size(), row_h - 2 * s, 10 * s, 1, r2));
            IconGrid(d, ImVec2(x, origin.y + 1 * s), status_w, isz, 1, buffs);
            IconGrid(d, ImVec2(x, origin.y + row_h + 1 * s), status_w, isz, 1, harmful);
            if (settings_.show_skills) DrawSkills(hero, ImVec2(origin.x, origin.y + 2 * row_h + 3 * s), width, s);
        }
        else {
            const float head_h = 18 * s, bars_h = 46 * s, bar_h = (max ? 22 : 14) * s;
            const std::string label = HeroLabel(hero, true);
            Text(d, origin, 14 * s, name_col, label, true);
            edit_clicked = EditButton(d, ImVec2(origin.x + TextSize(14 * s, label.c_str()).x + 4 * s, origin.y + 2 * s), 12 * s);
            const float body_y = origin.y + head_h;
            const float bw = bw0;
            Bar(d, ImVec2(origin.x, body_y), ImVec2(origin.x + bw, body_y + bar_h), v.hp_frac, hp_col, Number(v.hp, v.hp_frac), dead, v.hp_pips);
            const float y2 = body_y + bars_h - bar_h;
            Bar(d, ImVec2(origin.x, y2), ImVec2(origin.x + bw, y2 + bar_h), v.en_frac, en_col, Number(v.en, v.en_frac), dead, v.en_pips);
            const float btn = btn_sz;
            float x = origin.x + bw + 6 * s;
            const float by = body_y + (bars_h - btn) * 0.5f;
            for (int b = 0; b < 3; ++b) {
                if (BehaviorButton(std::format("##b{}", b).c_str(), b, beh == b, ImVec2(x, by), btn)) SetBehavior(hero.agent_id, b);
                x += btn + 2 * s;
            }
            x += 4 * s;
            const float status_w = origin.x + width - x;
            IconGrid(d, ImVec2(x, origin.y), status_w, buff_sz, buff_rows, buffs);
            IconGrid(d, ImVec2(x, origin.y + 2.0f * (quarter + 2.0f)), status_w, harm_sz, harm_rows, harmful);
            const float body_h = bars_h;
            if (settings_.show_skills) DrawSkills(hero, ImVec2(origin.x, body_y + body_h + 3 * s), width, s);
        }

        ImGui::SetCursorScreenPos(origin);
        ImGui::Dummy(ImVec2(width, height));
        {
            const float name_w = mode == Mode::Compact ? cl_.prof_w + cl_.name_w : bw0;
            const float name_h = mode == Mode::Compact ? height : (mode == Mode::Medium ? 20 * s : 18 * s);
            NicknamePopup(hero, origin, ImVec2(origin.x + name_w, origin.y + name_h), edit_clicked);
        }
        const float line_y = origin.y + height - 3 * s;
        d->AddLine(ImVec2(origin.x, line_y), ImVec2(origin.x + width, line_y), IM_COL32(255, 255, 255, 30));
    }

    // Small pencil button behind the hero's name.
    static bool EditButton(ImDrawList* d, ImVec2 pos, float size)
    {
        ImGui::SetCursorScreenPos(pos);
        const bool pressed = ImGui::InvisibleButton("##editnick", ImVec2(size, size));
        const bool hover = ImGui::IsItemHovered();
        if (hover) ImGui::SetTooltip("%s", TR("Edit nickname"));
        const ImU32 col = hover ? IM_COL32(255, 255, 255, 255) : IM_COL32(170, 170, 170, 230);
        const float u = size / 10.0f;
        auto P = [&](float x, float y) { return ImVec2(pos.x + x * u, pos.y + y * u); };
        d->AddLine(P(2, 8), P(8, 2), col, std::max(1.5f, u * 1.6f));
        d->AddTriangleFilled(P(1, 9), P(1.5f, 6.8f), P(3.2f, 8.5f), col);
        return pressed;
    }

    void DrawSkills(const Hero& hero, ImVec2 pos, float width, float s)
    {
        const GW::Skillbar* bar = GW::SkillbarMgr::GetSkillbar(hero.agent_id);
        if (!bar || !bar->IsValid()) return;
        auto* d = ImGui::GetWindowDrawList();
        const float gap = 2 * s;
        const float size = std::min(28 * s, (width - 7 * gap) / 8.0f);
        for (int i = 0; i < 8; ++i) {
            const auto& sk = bar->skills[i];
            if (sk.skill_id == GW::Constants::SkillID::No_Skill) continue;
            const ImVec2 a(pos.x + static_cast<float>(i) * (size + gap), pos.y), b(a.x + size, a.y + size);
            skill_icons::Draw(d, static_cast<uint32_t>(sk.skill_id), a, b);
            const bool disabled = (bar->disabled >> i) & 1;
            const uint32_t recharge = sk.GetRecharge();
            if (recharge != 0) {
                d->AddRectFilled(a, b, IM_COL32(0, 0, 0, 150));
                if (recharge <= 1'800'000u) {
                    const uint32_t secs = (recharge + 999u) / 1000u;
                    const std::string cd = secs >= 60 ? std::format("{}m", (secs + 59) / 60) : std::format("{}", secs);
                    const float fs = std::max(9.0f, size * 0.5f);
                    const ImVec2 ts = TextSize(fs, cd.c_str());
                    Text(d, ImVec2(a.x + (size - ts.x) * 0.5f, a.y + (size - ts.y) * 0.5f), fs, IM_COL32(255, 255, 255, 255), cd, true);
                }
            }
            if (disabled) {
                d->AddRectFilled(a, b, IM_COL32(120, 0, 0, 120));
                d->AddLine(a, b, IM_COL32(255, 80, 80, 255), 2.0f);
            }
            d->AddRect(a, b, IM_COL32(0, 0, 0, 255));
            if (ImGui::IsMouseHoveringRect(a, b)) {
                ImGui::SetTooltip("%s\n%s", game_text::SkillName(static_cast<uint32_t>(sk.skill_id)).c_str(), TR("Left click: hero casts this skill on your target. Right click: forbid / allow it."));
                const bool left = ImGui::IsMouseClicked(ImGuiMouseButton_Left);
                const bool right = ImGui::IsMouseClicked(ImGuiMouseButton_Right);
                if ((left || right) && sdk::GameplayAllowed()) {
                    if (left && hero.number >= 1 && hero.number <= 7) {
                        // The hero casts the skill on the current target, like the game's own hero skill key.
                        const uint32_t h = static_cast<uint32_t>(hero.number - 1);
                        const uint32_t first = h < 3 ? GW::UI::ControlAction_Hero1Skill1 + h * 8 : GW::UI::ControlAction_Hero4Skill1 + (h - 3) * 8;
                        const uint32_t action = first + static_cast<uint32_t>(i);
                        GW::GameThread::Enqueue([action] { GW::UI::Keypress(static_cast<GW::UI::ControlAction>(action)); });
                    }
                    else if (right) {
                        const uint32_t agent = hero.agent_id;
                        const uint32_t slot = static_cast<uint32_t>(i);
                        const bool forbid = !disabled;  // right click toggles: forbid, or allow again
                        GW::GameThread::Enqueue([agent, slot, forbid] { GW::PartyMgr::SetHeroSkillDisabled(agent, slot, forbid); });
                    }
                }
            }
        }
    }
};

}

sdk::IModule* CreateHeroBoard()
{
    return new HeroBoard();
}

}
