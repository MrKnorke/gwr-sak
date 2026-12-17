// Build library: browses and manages the skill template folder of the game
// (Documents\Guild Wars\Templates\Skills). Builds stay plain .txt files like the game's own
// template manager writes them; PvE/PvP/Hero flags, favorite/meta/testing and a note are kept
// in one _gwr_meta.json per folder (see BuildLibraryLogic.h).
#include "BuiltinModules.h"
#include "BuildLibraryLogic.h"
#include "PconsApi.h"
#include "game/BuildLoader.h"
#include "game/GameText.h"
#include "game/GameUtil.h"
#include "game/HeroNicknames.h"
#include "game/PartyWindow.h"
#include "game/Randomizer.h"
#include "game/SkillIcons.h"
#include "RandomizeLogic.h"

#include <gwr/I18n.h>
#include <gwr/Json.h>
#include <gwr/Paths.h>
#include <gwr/TextUtil.h>
#include <gwr/sdk/ModuleBase.h>
#include <gwr/ui/Theme.h>
#include <gwr/ui/Widgets.h>

#include <GWCA/Constants/Constants.h>
#include <GWCA/Context/WorldContext.h>
#include <GWCA/GameEntities/Agent.h>
#include <GWCA/GameEntities/Attribute.h>
#include <GWCA/GameEntities/Hero.h>
#include <GWCA/GameEntities/Party.h>
#include <GWCA/GameEntities/Skill.h>
#include <GWCA/Managers/AgentMgr.h>
#include <GWCA/Managers/MapMgr.h>
#include <GWCA/Managers/PartyMgr.h>
#include <GWCA/Managers/PlayerMgr.h>
#include <GWCA/Managers/SkillbarMgr.h>

#include <imgui.h>
#include <imgui_stdlib.h>

#include <algorithm>
#include <format>
#include <functional>
#include <set>
#include <unordered_map>

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#include <shellapi.h>
#include <shlobj.h>

namespace gwr::core {

// Settings layout of the removed Builds and Hero Builds modules, only read to import their teams.
// Named namespace: glaze cannot reflect types with internal linkage.
namespace legacy_types {
struct BuildEntry {
    std::string name;
    std::string code;
    std::vector<std::string> pcons;
};
struct TeamBuild {
    std::string name;
    bool show_numbers = true;
    std::vector<BuildEntry> builds;
};
struct BuildsSettings {
    std::vector<TeamBuild> teambuilds;
    bool auto_load_pcons = true;
    bool auto_send_pcons = true;
    bool order_by_name = false;
};
struct HeroEntry {
    uint32_t hero_id = 0;
    std::string code;
    int behavior = 1;
};
struct HeroTeam {
    std::string name;
    int mode = 0;
    std::vector<HeroEntry> members;
};
struct HeroBuildsSettings {
    std::vector<HeroTeam> teams;
    bool kick_heroes_first = true;
};
}

inline namespace build_library_impl {

namespace bl = build_library;
namespace rnd = gwr::randomize;

struct BuildLibrarySettings {
    std::string root;  // empty = Documents\Guild Wars\Templates\Skills
    std::string drive_folder;  // empty = auto-detect Google Drive for desktop; backup goes to <this>\GWR-SAK\Builds
    std::string search;
    uint32_t main_mask = 0;
    uint32_t second_mask = 0;
    uint8_t flags = 0;
    uint8_t status = 0;
    bool hide_empty_folders = true;
    bool show_subfolder_builds = false;
    bool team_view = false;  // list team builds instead of single builds
    bool hero_team_view = false;  // list hero teams (wins over team_view)
    bool kick_heroes_first = true;  // loading a hero team kicks the current heroes first
    bool load_pcons = true;  // loading a team member turns on exactly its pcons in the Pcons module
    bool send_pcons = true;  // posting a team build also posts the pcons of each member
    bool legacy_imported = false;  // teams of the old Builds / Hero Builds modules were copied into the library
    bool rnd_equip_weapon = true;
    bool rnd_load_template = true;
};

constexpr const char* kProfessions[] = {"-", "W", "R", "Mo", "N", "Me", "E", "A", "Rt", "P", "D"};
constexpr const char* kProfessionNames[] = {"None", "Warrior", "Ranger", "Monk", "Necromancer", "Mesmer",
                                             "Elementalist", "Assassin", "Ritualist", "Paragon", "Dervish"};
const char* ProfName(int p)
{
    return p == 0 ? TR("none") : TR(kProfessionNames[p]);
}
constexpr const char* kHeroModes[] = {"Keep mode", "Normal mode", "Hard mode"};
constexpr const char* kHeroBehaviors[] = {"Fight", "Guard", "Avoid combat"};
constexpr const char* kFlagLabels[] = {"PvE", "PvP", "Hero"};
constexpr bl::Flag kFlagBits[] = {bl::kPvE, bl::kPvP, bl::kHero};

// Template code of the player's current skill bar; empty when it cannot be read.
std::string CurrentBuildCode()
{
    const auto* agent = GW::Agents::GetControlledCharacter();
    const auto* bar = GW::SkillbarMgr::GetPlayerSkillbar();
    if (!agent || !bar) return {};
    rnd::Build b;
    b.primary = static_cast<int>(agent->primary);
    b.secondary = static_cast<int>(agent->secondary);
    if (const auto* attrs = GW::PartyMgr::GetAgentAttributes(agent->agent_id)) {
        for (int i = 0; i < 45; ++i) {  // 45+ are title tracks, which the game refuses in a template
            if (attrs[i].level_base > 0) b.attributes.push_back({i, static_cast<int>(attrs[i].level_base)});
        }
    }
    for (size_t i = 0; i < 8; ++i) b.skills[i] = static_cast<uint32_t>(bar->skills[i].skill_id);
    return rnd::TemplateCode(b);
}

// The party's own heroes with their current builds and behaviour (heroes whose build cannot be read get an empty code).
std::vector<bl::HeroMember> CurrentHeroMembers()
{
    std::vector<bl::HeroMember> out;
    const GW::PartyInfo* party = GW::PartyMgr::GetPartyInfo();
    const auto* world = GW::GetWorldContext();
    if (!party || !world) return out;
    const uint32_t me = static_cast<uint32_t>(GW::PlayerMgr::GetPlayerNumber());
    for (const auto& h : party->heroes) {
        if (h.owner_player_id != me) continue;
        bl::HeroMember m;
        m.hero_id = static_cast<uint32_t>(h.hero_id);
        m.behavior = 1;
        if (world->hero_flags.valid()) {
            for (const auto& f : world->hero_flags) {
                if (f.agent_id == h.agent_id) m.behavior = std::clamp(static_cast<int>(f.hero_behavior), 0, 2);
            }
        }
        const GW::Skillbar* bar = GW::SkillbarMgr::GetSkillbar(h.agent_id);
        rnd::Build b;
        const GW::Agent* agent = GW::Agents::GetAgentByID(h.agent_id);
        const GW::AgentLiving* living = agent ? agent->GetAsAgentLiving() : nullptr;
        if (living) {
            b.primary = static_cast<int>(living->primary);
            b.secondary = static_cast<int>(living->secondary);
        }
        else if (world->party_profession_states.valid()) {  // in an outpost heroes are no agents
            for (const auto& p : world->party_profession_states) {
                if (p.agent_id != h.agent_id) continue;
                b.primary = static_cast<int>(p.primary);
                b.secondary = static_cast<int>(p.secondary);
                break;
            }
        }
        if (bar && b.primary != 0) {
            if (world->attributes.valid()) {
                for (const auto& pa : world->attributes) {
                    if (pa.agent_id != h.agent_id) continue;
                    const int n = std::min(45, static_cast<int>(std::size(pa.attribute)));
                    for (int i = 0; i < n; ++i) {
                        if (pa.attribute[i].level_base > 0) b.attributes.push_back({i, static_cast<int>(pa.attribute[i].level_base)});
                    }
                    break;
                }
            }
            for (size_t i = 0; i < 8; ++i) b.skills[i] = static_cast<uint32_t>(bar->skills[i].skill_id);
            m.code = rnd::TemplateCode(b);
        }
        out.push_back(std::move(m));
        if (out.size() >= bl::kMaxHeroTeamMembers) break;
    }
    return out;
}

std::filesystem::path DefaultRoot()
{
    PWSTR docs = nullptr;
    std::filesystem::path path;
    if (SUCCEEDED(SHGetKnownFolderPath(FOLDERID_Documents, 0, nullptr, &docs))) path = std::filesystem::path(docs) / L"Guild Wars" / L"Templates" / L"Skills";
    CoTaskMemFree(docs);
    return path;
}

// Google Drive for desktop exposes the drive as a normal folder ("My Drive" / "Meine Ablage"),
// either on a virtual drive letter or below the user profile.
std::filesystem::path DetectGoogleDrive()
{
    namespace fs = std::filesystem;
    std::error_code ec;
    const wchar_t* names[] = {L"My Drive", L"Meine Ablage"};
    for (wchar_t letter = L'C'; letter <= L'Z'; ++letter) {
        for (const wchar_t* name : names) {
            const fs::path p = std::wstring(1, letter) + L":\\" + name;
            if (fs::is_directory(p, ec)) return p;
        }
    }
    PWSTR profile = nullptr;
    fs::path base;
    if (SUCCEEDED(SHGetKnownFolderPath(FOLDERID_Profile, 0, nullptr, &profile))) base = profile;
    CoTaskMemFree(profile);
    if (!base.empty()) {
        for (const wchar_t* name : {L"Google Drive", L"My Drive", L"Meine Ablage"}) {
            const fs::path p = base / name;
            if (fs::is_directory(p, ec)) {
                if (fs::is_directory(p / L"My Drive", ec)) return p / L"My Drive";
                if (fs::is_directory(p / L"Meine Ablage", ec)) return p / L"Meine Ablage";
                return p;
            }
        }
    }
    return {};
}

bool MoveToRecycleBin(const std::filesystem::path& file)
{
    std::wstring from = file.wstring();
    from.push_back(L'\0');  // double-null terminated list
    SHFILEOPSTRUCTW op{};
    op.wFunc = FO_DELETE;
    op.pFrom = from.c_str();
    op.fFlags = FOF_ALLOWUNDO | FOF_NOCONFIRMATION | FOF_SILENT | FOF_NOERRORUI;
    return SHFileOperationW(&op) == 0 && !op.fAnyOperationsAborted;
}

std::string ClassLabel(const bl::Build& b)
{
    if (!b.valid) return "?";
    if (b.secondary == 0) return kProfessions[b.primary];
    return std::format("{}/{}", kProfessions[b.primary], kProfessions[b.secondary]);
}

constexpr int kTeamIcon = -1;
constexpr int kHeroTeamIcon = -2;

// Icon in front of a list entry: the main class (coloured tile with its letters) for a build,
// two little figures for a team build (primary < 0).
void DrawRowIcon(ImDrawList* draw, ImVec2 a, float h, int primary, bool valid)
{
    const ImVec2 b(a.x + h, a.y + h);
    if (primary == kHeroTeamIcon) {
        // Hero team: one figure with a small star, in blue.
        const ImU32 blue = IM_COL32(95, 165, 235, 255);
        draw->PushClipRect(a, b, true);
        draw->AddCircleFilled(ImVec2(a.x + h * 0.42f, a.y + h * 0.30f), h * 0.19f, blue);
        draw->AddCircleFilled(ImVec2(a.x + h * 0.42f, a.y + h * 1.00f), h * 0.40f, blue);
        draw->AddCircleFilled(ImVec2(a.x + h * 0.82f, a.y + h * 0.22f), h * 0.13f, IM_COL32(235, 190, 70, 255));
        draw->PopClipRect();
        return;
    }
    if (primary < 0) {
        const ImU32 gold = IM_COL32(235, 190, 70, 255);
        draw->PushClipRect(a, b, true);
        for (int k = 0; k < 2; ++k) {
            const float cx = a.x + h * (k == 0 ? 0.33f : 0.67f);
            const float top = a.y + h * (k == 0 ? 0.12f : 0.22f);
            draw->AddCircleFilled(ImVec2(cx, top + h * 0.17f), h * 0.17f, gold);
            draw->AddCircleFilled(ImVec2(cx, top + h * 0.80f), h * 0.32f, gold);
        }
        draw->PopClipRect();
        return;
    }
    constexpr ImU32 colors[] = {IM_COL32(110, 110, 110, 255), IM_COL32(215, 140, 30, 255), IM_COL32(105, 165, 45, 255), IM_COL32(70, 140, 220, 255),
                                IM_COL32(55, 150, 105, 255), IM_COL32(165, 75, 195, 255), IM_COL32(215, 60, 50, 255), IM_COL32(125, 125, 170, 255),
                                IM_COL32(55, 180, 190, 255), IM_COL32(215, 185, 50, 255), IM_COL32(190, 125, 65, 255)};
    const int p = valid && primary >= 0 && primary <= 10 ? primary : 0;
    draw->AddRectFilled(a, b, colors[p], h * 0.2f);
    const char* letters = valid ? kProfessions[p] : "?";
    const float size = h * 0.62f;
    const ImVec2 ts = ImGui::GetFont()->CalcTextSizeA(size, FLT_MAX, 0.0f, letters);
    draw->AddText(ImGui::GetFont(), size, ImVec2(a.x + (h - ts.x) * 0.5f, a.y + (h - ts.y) * 0.5f), IM_COL32(255, 255, 255, 255), letters);
}

// Selectable row that spans all columns, with icon and text drawn into it. Returns Selectable's result.
bool IconSelectable(const std::string& text, int primary, bool valid, bool selected)
{
    const ImVec2 pos = ImGui::GetCursorScreenPos();
    const bool clicked = ImGui::Selectable("##row", selected, ImGuiSelectableFlags_SpanAllColumns | ImGuiSelectableFlags_AllowDoubleClick);
    const float h = ImGui::GetTextLineHeight();
    auto* draw = ImGui::GetWindowDrawList();
    DrawRowIcon(draw, pos, h, primary, valid);
    draw->AddText(ImVec2(pos.x + h + 4 * sdk::Scale(), pos.y), ImGui::GetColorU32(ImGuiCol_Text), text.c_str());
    return clicked;
}

class BuildLibrary final : public sdk::ModuleBase<BuildLibrarySettings> {
public:
    BuildLibrary() : ModuleBase("build_library") { library_.SetRemover(MoveToRecycleBin); }

    void __cdecl Update(float) override { randomizer_.Update(); }

    void __cdecl Draw(bool* visible) override
    {
        DrawRandomizer();
        DrawTeamEditor();
        DrawHeroEditor();
        if (!*visible) {
            was_visible_ = false;
            return;
        }
        if (!was_visible_) {
            was_visible_ = true;
            Rescan();
        }
        ImGui::SetNextWindowSize(ImVec2(760, 520), ImGuiCond_FirstUseEver);
        // Never smaller than the chrome (filters + footer) plus the table header and 3 builds.
        ImGui::SetNextWindowSizeConstraints(ImVec2(0, min_height_), ImVec2(FLT_MAX, FLT_MAX));
        if (!ImGui::Begin(TR("Build Library##gwr"), visible, ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse)) {
            ImGui::End();
            return;
        }

        DrawFilterBar();
        ImGui::Separator();

        // Footer: button row, note field, hero nickname field.
        const float footer = ImGui::GetFrameHeightWithSpacing() * 3 + ImGui::GetStyle().ItemSpacing.y;
        {
            const auto& style = ImGui::GetStyle();
            const float row_h = ImGui::GetTextLineHeight() + style.CellPadding.y * 2;
            const float list_min = row_h * 4 + style.WindowPadding.y * 2;  // header + 3 builds + child padding
            min_height_ = ImGui::GetCursorPosY() + list_min + footer + style.WindowPadding.y;
        }
        ImGui::BeginChild("##folders", ImVec2(210 * sdk::Scale(), -footer), ImGuiChildFlags_Borders);
        DrawFolderTree(library_.Tree(), true);
        ImGui::EndChild();
        ImGui::SameLine();
        ImGui::BeginChild("##builds", ImVec2(0, -footer), ImGuiChildFlags_Borders);
        DrawBuildList();
        ImGui::EndChild();

        DrawFooter();
        DrawPopups();
        ImGui::End();

        if (pending_) {
            auto action = std::move(pending_);
            pending_ = nullptr;
            action();
        }
    }

    void DrawRandomizer()
    {
        if (!show_randomizer_) return;
        RandomizerOptions options{settings_.rnd_equip_weapon, settings_.rnd_load_template};
        if (randomizer_.Draw(&show_randomizer_, options)) {
            settings_.rnd_equip_weapon = options.equip_weapon;
            settings_.rnd_load_template = options.load_template;
            RequestSave();
        }
        if (auto save = randomizer_.TakeSaveRequest()) {
            Rescan();
            Report(library_.AddBuild(selected_folder_.empty() ? library_.Root() : bl::FromUtf8(selected_folder_), save->name, save->code));
            sdk::Toast(sdk::LogLevel::Info, TR("Build saved to the library"));
        }
    }

    void __cdecl DrawSettings() override
    {
        if (!ImGui::BeginTabBar("##bltabs")) return;
        if (ImGui::BeginTabItem(TR("Library"))) {
            ImGui::TextUnformatted(TR("Template folder"));
            ImGui::SetNextItemWidth(-FLT_MIN);
            if (ImGui::InputTextWithHint("##root", bl::ToUtf8(DefaultRoot()).c_str(), &settings_.root)) {
                RequestSave();
                was_visible_ = false;
            }
            ui::TextSecondary("%s", TR("Empty = the folder of the game's template manager. Build files are not changed; extra info is saved next to them in _gwr_meta.json."));
            ImGui::Spacing();
            ImGui::TextUnformatted(TR("Google Drive folder"));
            ImGui::SetNextItemWidth(-FLT_MIN);
            if (ImGui::InputTextWithHint("##drive", bl::ToUtf8(DetectGoogleDrive()).c_str(), &settings_.drive_folder)) RequestSave();
            ui::TextSecondary("%s", TR("Empty = detect Google Drive for desktop automatically. The backup is copied to GWR-SAK\\Builds inside this folder."));
            ImGui::EndTabItem();
        }
        if (ImGui::BeginTabItem(TR("Randomize"))) {
            bool c = false;
            c |= ImGui::Checkbox(TR("Equip weapon"), &settings_.rnd_equip_weapon);
            c |= ImGui::Checkbox(TR("Load template"), &settings_.rnd_load_template);
            if (c) RequestSave();
            ImGui::EndTabItem();
        }
        if (ImGui::BeginTabItem(TR("Team builds"))) {
            bool c = false;
            c |= ui::CheckboxHelp(TR("Load pcons with a build"), &settings_.load_pcons, TR("Loading a build turns on exactly its pcons in the Pcons module."));
            c |= ui::CheckboxHelp(TR("Send pcons with a build"), &settings_.send_pcons, TR("Posting a build also posts its pcons in party chat."));
            if (c) RequestSave();
            ImGui::EndTabItem();
        }
        if (ImGui::BeginTabItem(TR("Hero teams"))) {
            if (ImGui::Checkbox(TR("Kick all heroes before loading a team"), &settings_.kick_heroes_first)) RequestSave();
            ImGui::EndTabItem();
        }
        ImGui::EndTabBar();
    }

private:
    std::filesystem::path Root() const { return settings_.root.empty() ? DefaultRoot() : bl::FromUtf8(settings_.root); }

    void Rescan()
    {
        library_.Scan(Root());
        if (!settings_.legacy_imported) ImportLegacy();
        if (selected_folder_.empty() || !library_.FindFolder(bl::FromUtf8(selected_folder_))) selected_folder_ = bl::ToUtf8(library_.Root());
    }

    // One-time copy of the teams saved by the removed Builds and Hero Builds modules into the library
    // as .gwrteam / .gwrhero files (their settings files stay untouched). A name already in use gets a number.
    void ImportLegacy()
    {
        settings_.legacy_imported = true;
        RequestSave();
        namespace fs = std::filesystem;
        std::error_code ec;
        fs::create_directories(Root(), ec);
        const auto dir = library_.Root();
        int teams = 0, heroes = 0;

        legacy_types::BuildsSettings builds;
        if (json::ReadFile(paths::ModuleSettingsFile("builds"), builds)) {
            for (const auto& t : builds.teambuilds) {
                bl::TeamBuild out;
                out.name = t.name;
                out.numbered = t.show_numbers;
                for (const auto& b : t.builds) {
                    if (bl::ParseTemplate(b.code)) out.members.push_back({b.name, b.code, b.pcons});
                }
                if (out.members.empty()) continue;
                if (library_.SaveTeam(dir, {}, out).ok) ++teams;
            }
        }
        legacy_types::HeroBuildsSettings hero_builds;
        if (json::ReadFile(paths::ModuleSettingsFile("hero_builds"), hero_builds)) {
            if (!hero_builds.kick_heroes_first) settings_.kick_heroes_first = false;
            for (const auto& t : hero_builds.teams) {
                bl::HeroTeam out;
                out.name = t.name;
                out.mode = t.mode;
                for (const auto& m : t.members) {
                    if (out.members.size() >= bl::kMaxHeroTeamMembers) break;
                    out.members.push_back({m.hero_id ? m.hero_id : 1, m.code, m.behavior, {}});
                }
                if (out.members.empty()) continue;
                if (library_.SaveHeroTeam(dir, {}, out).ok) ++heroes;
            }
        }
        if (teams + heroes) sdk::Toast(sdk::LogLevel::Info, TRF("Imported {} team builds and {} hero teams from the old modules", teams, heroes));
    }

    // Copies the whole library (builds + _gwr_meta.json, all subfolders) into the Google Drive folder.
    void BackupToDrive()
    {
        namespace fs = std::filesystem;
        const fs::path drive = settings_.drive_folder.empty() ? DetectGoogleDrive() : bl::FromUtf8(settings_.drive_folder);
        std::error_code ec;
        if (drive.empty() || !fs::is_directory(drive, ec)) {
            sdk::Toast(sdk::LogLevel::Warn, TR("Google Drive folder not found. Install Google Drive for desktop or set the folder in the module settings."));
            return;
        }
        const fs::path root = Root();
        if (!fs::is_directory(root, ec)) {
            sdk::Toast(sdk::LogLevel::Warn, TR("Template folder not found. Set it in the module settings."));
            return;
        }
        const fs::path target = drive / L"GWR-SAK" / L"Builds";
        fs::create_directories(target, ec);
        int copied = 0, failed = 0;
        for (fs::recursive_directory_iterator it(root, fs::directory_options::skip_permission_denied, ec), end; !ec && it != end; it.increment(ec)) {
            const fs::path dest = target / fs::relative(it->path(), root, ec);
            std::error_code e2;
            if (it->is_directory(e2)) {
                fs::create_directories(dest, e2);
            } else if (it->is_regular_file(e2)) {
                fs::create_directories(dest.parent_path(), e2);
                fs::copy_file(it->path(), dest, fs::copy_options::overwrite_existing, e2);
                e2 ? ++failed : ++copied;
            }
        }
        if (failed > 0) sdk::Toast(sdk::LogLevel::Warn, TRF("Google Drive backup: {} files copied, {} failed", copied, failed));
        else sdk::Toast(sdk::LogLevel::Info, TRF("Google Drive backup: {} files copied", copied));
    }

    void Report(const bl::Result& r)
    {
        if (!r.ok) sdk::Toast(sdk::LogLevel::Warn, TRF("Build library: {}", r.error));
        if (selected_folder_.empty() || !library_.FindFolder(bl::FromUtf8(selected_folder_))) selected_folder_ = bl::ToUtf8(library_.Root());
    }

    std::string_view LowerSkillName(uint32_t id)
    {
        auto it = skill_names_.find(id);
        if (it == skill_names_.end()) it = skill_names_.emplace(id, text::ToLowerAscii(game_text::SkillName(id))).first;
        return it->second;
    }

    std::string_view LowerHeroName(uint32_t id)
    {
        auto it = hero_names_.find(id);
        if (it == hero_names_.end()) it = hero_names_.emplace(id, text::ToLowerAscii(build_loader::HeroName(id))).first;
        return it->second;
    }

    bl::HeroNames HeroNamesFn()
    {
        return [this](uint32_t id) { return LowerHeroName(id); };
    }

    bool OtherViewActive() const { return settings_.team_view || settings_.hero_team_view; }

    bl::Filter MakeFilter() const
    {
        bl::Filter f;
        f.main_mask = settings_.main_mask;
        f.second_mask = settings_.second_mask;
        f.flags = settings_.flags;
        f.status = settings_.status;
        f.text = settings_.search;
        f.kinds = settings_.hero_team_view ? bl::kKindHeroTeam : settings_.team_view ? bl::kKindTeam : bl::kKindBuild;
        return f;
    }

    bl::SkillNames Names()
    {
        return [this](uint32_t id) { return LowerSkillName(id); };
    }

    // Multi-select combo over professions; `mask` bit p = profession p selected.
    bool ProfessionCombo(const char* id, const char* title, uint32_t* mask, bool with_none)
    {
        std::string preview;
        for (int p = with_none ? 0 : 1; p <= 10; ++p)
            if (*mask >> p & 1) preview += (preview.empty() ? "" : ", ") + std::string(ProfName(p));
        if (preview.empty()) preview = TR("All");
        const std::string shown = std::format("{}: {}", title, preview);
        bool changed = false;
        ImGui::SetNextItemWidth(220 * sdk::Scale());
        if (ImGui::BeginCombo(id, shown.c_str())) {
            for (int p = with_none ? 0 : 1; p <= 10; ++p) {
                const bool on = *mask >> p & 1;
                if (ImGui::Selectable(ProfName(p), on, ImGuiSelectableFlags_NoAutoClosePopups)) {
                    *mask ^= 1u << p;
                    changed = true;
                }
            }
            ImGui::EndCombo();
        }
        return changed;
    }

    void DrawFilterBar()
    {
        bool changed = false;
        const float spacing = ImGui::GetStyle().ItemSpacing.x;
        const float line_start = ImGui::GetCursorScreenPos().x;
        const float right = line_start + ImGui::GetContentRegionAvail().x;
        bool first = true;
        // Places the next item on the current line, or wraps when it would not fit.
        auto place = [&](float width) {
            if (!first && ImGui::GetItemRectMax().x + spacing + width <= right) ImGui::SameLine();
            first = false;
        };

        place(140 * sdk::Scale());
        ImGui::SetNextItemWidth(140 * sdk::Scale());
        {
            const char* kinds[] = {TR("Builds"), TR("Team builds"), TR("Hero teams")};
            int current = settings_.hero_team_view ? 2 : settings_.team_view ? 1 : 0;
            if (ImGui::Combo("##kind", &current, kinds, 3)) {
                settings_.team_view = current == 1;
                settings_.hero_team_view = current == 2;
                changed = true;
            }
        }
        place(300 * sdk::Scale());
        if (ui::SearchBox("##search", &settings_.search, TR("Search build name or skill..."), 300 * sdk::Scale())) changed = true;
        place(ImGui::GetFrameHeight() + spacing + ImGui::CalcTextSize(TR("Hide folders without a match")).x);
        ImGui::Checkbox(TR("Hide folders without a match"), &settings_.hide_empty_folders);
        place(ImGui::GetFrameHeight() + spacing + ImGui::CalcTextSize(TR("Show builds of subfolders")).x);
        if (ImGui::Checkbox(TR("Show builds of subfolders"), &settings_.show_subfolder_builds)) changed = true;

        // Narrow window: hide the combo boxes first, then all remaining filter buttons.
        const float width = right - line_start;
        if (width < 420 * sdk::Scale()) {
            if (changed) RequestSave();
            return;
        }

        // The filters always start on a new line below the search row.
        first = true;
        if (MakeFilter().Active()) {
            place(ImGui::CalcTextSize(TR("Clear filters")).x + ImGui::GetStyle().FramePadding.x * 2);
            if (ImGui::SmallButton(TR("Clear filters"))) {
                settings_.search.clear();
                settings_.main_mask = settings_.second_mask = 0;
                settings_.flags = settings_.status = 0;
                changed = true;
            }
        }
        if (width >= 640 * sdk::Scale()) {
            place(220 * sdk::Scale());
            if (ProfessionCombo("##mainprof", TR("Primary"), &settings_.main_mask, false)) changed = true;
            place(220 * sdk::Scale());
            if (ProfessionCombo("##secprof", TR("Secondary"), &settings_.second_mask, true)) changed = true;
        }

        for (size_t i = 0; i < 3; ++i) {
            const auto label = std::format("{}##f{}", kFlagLabels[i], i);
            place(ui::ChipWidth(label.c_str()));
            if (ui::Chip(label.c_str(), settings_.flags & kFlagBits[i])) {
                settings_.flags ^= kFlagBits[i];
                changed = true;
            }
        }
        const char* status_labels[] = {TR("Favorite"), TR("Meta"), TR("Testing")};
        constexpr bl::Status status_bits[] = {bl::kFavorite, bl::kMeta, bl::kTesting};
        for (size_t i = 0; i < 3; ++i) {
            const auto label = std::format("{}##st{}", status_labels[i], i);
            place(ui::ChipWidth(label.c_str()));
            if (ui::Chip(label.c_str(), settings_.status & status_bits[i])) {
                settings_.status ^= status_bits[i];
                changed = true;
            }
        }
        if (changed) RequestSave();
    }

    void DrawFolderTree(const bl::Folder& folder, bool root, int index = 0)
    {
        const auto filter = MakeFilter();
        const bool active = filter.Active();
        const auto names = Names();
        const int matches = bl::CountMatches(folder, filter, names, HeroNamesFn());
        if (!root && settings_.hide_empty_folders && matches == 0 && (active || OtherViewActive())) return;

        const auto path_utf8 = bl::ToUtf8(folder.path);
        ImGuiTreeNodeFlags flags = ImGuiTreeNodeFlags_OpenOnArrow | ImGuiTreeNodeFlags_SpanAvailWidth | ImGuiTreeNodeFlags_DefaultOpen;
        if (folder.folders.empty()) flags |= ImGuiTreeNodeFlags_Leaf;
        if (path_utf8 == selected_folder_) flags |= ImGuiTreeNodeFlags_Selected;
        const std::string label = std::format("{} ({})##tree", root ? std::string(TR("All builds")) : folder.name, matches);
        ImGui::PushID(path_utf8.c_str());
        ImGui::PushID(index);
        if (active && matches == 0) ImGui::PushStyleColor(ImGuiCol_Text, ui::color::TextMuted);
        const bool open = ImGui::TreeNodeEx(label.c_str(), flags);
        if (active && matches == 0) ImGui::PopStyleColor();
        if (ImGui::IsItemClicked() && !ImGui::IsItemToggledOpen()) {
            if (selected_folder_ != path_utf8) ClearSelection();
            selected_folder_ = path_utf8;
        }

        if (ImGui::BeginDragDropTarget()) {
            if (ImGui::AcceptDragDropPayload("GWR_BUILD")) {
                MoveTargets(Targets(), folder.path);
            }
            ImGui::EndDragDropTarget();
        }
        if (ImGui::BeginPopupContextItem("##foldermenu")) {
            if (ImGui::MenuItem(TR("New folder..."))) {
                selected_folder_ = path_utf8;
                open_popup_ = Popup::NewFolder;
                text_input_.clear();
            }
            if (!root) {
                ImGui::Separator();
                if (ImGui::MenuItem(TR("Rename..."))) {
                    folder_target_ = path_utf8;
                    text_input_ = folder.name;
                    open_popup_ = Popup::RenameFolder;
                }
                if (ImGui::BeginMenu(TR("Move folder to"))) {
                    DrawFolderMoveMenu(library_.Tree(), folder.path, true);
                    ImGui::EndMenu();
                }
                if (ImGui::MenuItem(TR("Delete"))) {
                    folder_target_ = path_utf8;
                    open_popup_ = Popup::DeleteFolder;
                }
            }
            ImGui::EndPopup();
        }
        if (open) {
            int child_index = 0;
            for (const auto& child : folder.folders) DrawFolderTree(child, false, child_index++);
            ImGui::TreePop();
        }
        ImGui::PopID();
        ImGui::PopID();
    }

    using Key = std::pair<std::string, std::string>;  // folder path (utf8), file name

    struct Target {
        std::filesystem::path dir;
        std::string file, name, code, note;
        uint8_t flags = 0, status = 0;
        std::optional<bl::TeamBuild> team;
        std::optional<bl::HeroTeam> hero;
    };

    struct Row {
        const bl::Folder* folder;
        const bl::Build* build;  // null for a team build
        const bl::TeamBuild* team = nullptr;
        const bl::HeroTeam* hero = nullptr;
        const std::string& File() const { return build ? build->file : team ? team->file : hero->file; }
        const std::string& Name() const { return build ? build->name : team ? team->name : hero->name; }
    };

    static void Collect(const bl::Folder& folder, const bl::Filter& filter, const bl::SkillNames& names, const bl::HeroNames& hero_names, std::vector<Row>& out)
    {
        for (const auto& b : folder.builds) {
            if (bl::Matches(b, filter, names)) out.push_back({&folder, &b, nullptr});
        }
        for (const auto& t : folder.teams) {
            if (bl::MatchesTeam(t, filter, names)) out.push_back({&folder, nullptr, &t});
        }
        for (const auto& h : folder.hero_teams) {
            if (bl::MatchesHeroTeam(h, filter, names, hero_names)) out.push_back({&folder, nullptr, nullptr, &h});
        }
        for (const auto& f : folder.folders) Collect(f, filter, names, hero_names, out);
    }

    void DrawBuildList()
    {
        const auto* folder = library_.FindFolder(bl::FromUtf8(selected_folder_));
        if (!folder) {
            ui::TextSecondary("%s", TR("Template folder not found. Set it in the module settings."));
            return;
        }
        const auto filter = MakeFilter();
        const bool recursive = filter.Active() || folder == &library_.Tree() || settings_.show_subfolder_builds;
        std::vector<Row> rows;
        if (recursive) {
            Collect(*folder, filter, Names(), HeroNamesFn(), rows);
        }
        else {
            if (filter.kinds & bl::kKindBuild) {
                for (const auto& b : folder->builds) rows.push_back({folder, &b, nullptr});
            }
            if (filter.kinds & bl::kKindTeam) {
                for (const auto& t : folder->teams) rows.push_back({folder, nullptr, &t});
            }
            if (filter.kinds & bl::kKindHeroTeam) {
                for (const auto& h : folder->hero_teams) rows.push_back({folder, nullptr, nullptr, &h});
            }
        }

        if (rows.empty()) {
            ui::TextSecondary("%s", filter.Active() ? TR("No build matches the filters.") : TR("This folder has no builds."));
            return;
        }

        constexpr ImGuiTableFlags table_flags = ImGuiTableFlags_Resizable | ImGuiTableFlags_ScrollY | ImGuiTableFlags_RowBg | ImGuiTableFlags_SizingStretchProp;
        const float avail_w = ImGui::GetContentRegionAvail().x;
        if (!ImGui::BeginTable("##table", recursive ? 5 : 4, table_flags)) return;
        ImGui::TableSetupScrollFreeze(0, 1);
        ImGui::TableSetupColumn(TR("Name"), ImGuiTableColumnFlags_WidthStretch, 3.0f);
        // Narrow window: drop columns in the order Folder, Status, Type, Class.
        const auto col_flags = [&](float min_width) {
            return ImGuiTableColumnFlags_WidthStretch | (avail_w < min_width * sdk::Scale() ? ImGuiTableColumnFlags_Disabled : 0);
        };
        ImGui::TableSetupColumn(TR("Class"), col_flags(300), 0.9f);
        ImGui::TableSetupColumn(TR("Type"), col_flags(420), 1.1f);
        ImGui::TableSetupColumn(TR("Status"), col_flags(550), 1.3f);
        if (recursive) ImGui::TableSetupColumn(TR("Folder"), col_flags(700), 1.5f);
        ImGui::TableHeadersRow();

        for (size_t i = 0; i < rows.size(); ++i) {
            const auto* dir = rows[i].folder;
            const auto* b = rows[i].build;
            if (!b) {
                DrawTeamRow(rows, i, recursive);
                continue;
            }
            ImGui::PushID(static_cast<int>(i));
            ImGui::TableNextRow();
            ImGui::TableNextColumn();
            const auto dir_utf8 = bl::ToUtf8(dir->path);
            const bool selected = multi_.contains({dir_utf8, b->file});
            const std::string star = (b->status & bl::kFavorite) ? "* " : "";
            if (IconSelectable(star + b->name, b->primary, b->valid, selected)) {
                const auto& io = ImGui::GetIO();
                const Key key{dir_utf8, b->file};
                if (io.KeyShift && anchor_ >= 0 && anchor_ < static_cast<int>(rows.size())) {
                    // Range from the anchor row; with Ctrl it is added to the selection.
                    if (!io.KeyCtrl) multi_.clear();
                    const int lo = std::min(anchor_, static_cast<int>(i)), hi = std::max(anchor_, static_cast<int>(i));
                    for (int k = lo; k <= hi; ++k) multi_.insert({bl::ToUtf8(rows[k].folder->path), rows[k].File()});
                }
                else if (io.KeyCtrl) {
                    if (!multi_.erase(key)) multi_.insert(key);
                    anchor_ = static_cast<int>(i);
                }
                else {
                    multi_.clear();
                    multi_.insert(key);
                    anchor_ = static_cast<int>(i);
                }
                if (multi_.contains(key)) {
                    selected_dir_ = dir_utf8;
                    selected_file_ = b->file;
                }
                else if (!multi_.empty()) {
                    selected_dir_ = multi_.begin()->first;
                    selected_file_ = multi_.begin()->second;
                }
                else {
                    selected_dir_.clear();
                    selected_file_.clear();
                }
                if (ImGui::IsMouseDoubleClicked(0) && !io.KeyCtrl && !io.KeyShift && b->valid) build_loader::LoadPlayer(b->code);
            }
            if (ImGui::IsItemClicked(ImGuiMouseButton_Right) && !selected) {
                multi_.clear();
                multi_.insert({dir_utf8, b->file});
                anchor_ = static_cast<int>(i);
                selected_dir_ = dir_utf8;
                selected_file_ = b->file;
            }
            if (ImGui::IsItemHovered()) ShowBuildTooltip(*b);
            if (ImGui::BeginDragDropSource()) {
                if (!multi_.contains({dir_utf8, b->file})) {
                    multi_.clear();
                    multi_.insert({dir_utf8, b->file});
                    selected_dir_ = dir_utf8;
                    selected_file_ = b->file;
                }
                int dummy = 1;
                ImGui::SetDragDropPayload("GWR_BUILD", &dummy, sizeof(dummy));
                if (multi_.size() > 1) ImGui::Text(TR("%d builds"), static_cast<int>(multi_.size()));
                else ImGui::TextUnformatted(b->name.c_str());
                ImGui::EndDragDropSource();
            }
            DrawBuildMenu(*dir, *b);

            ImGui::TableNextColumn();
            ImGui::TextUnformatted(ClassLabel(*b).c_str());
            ImGui::TableNextColumn();
            ImGui::TextUnformatted(JoinFlags(b->flags).c_str());
            ImGui::TableNextColumn();
            ImGui::TextUnformatted(JoinStatus(b->status).c_str());
            if (recursive) {
                ImGui::TableNextColumn();
                ImGui::TextDisabled("%s", dir->name.c_str());
            }
            ImGui::PopID();
        }
        if (ImGui::IsWindowFocused(ImGuiFocusedFlags_ChildWindows) && ImGui::GetIO().KeyCtrl && ImGui::IsKeyPressed(ImGuiKey_A, false)) {
            for (const auto& r : rows) multi_.insert({bl::ToUtf8(r.folder->path), r.File()});
        }
        ImGui::EndTable();
    }

    static std::string JoinFlags(uint8_t flags)
    {
        std::string s;
        for (size_t i = 0; i < 3; ++i) {
            if (flags & kFlagBits[i]) s += (s.empty() ? "" : ", ") + std::string(kFlagLabels[i]);
        }
        return s;
    }

    static std::string JoinStatus(uint8_t status)
    {
        std::string s;
        const std::pair<bl::Status, const char*> table[] = {{bl::kFavorite, TR("Favorite")}, {bl::kMeta, TR("Meta")}, {bl::kTesting, TR("Testing")}};
        for (const auto& [bit, label] : table) {
            if (status & bit) s += (s.empty() ? "" : ", ") + std::string(label);
        }
        return s;
    }

    void DrawTeamRow(const std::vector<Row>& rows, size_t i, bool recursive)
    {
        const auto* dir = rows[i].folder;
        const auto* team = rows[i].team;
        const auto* hero = rows[i].hero;
        const std::string& file = rows[i].File();
        const std::string& name = rows[i].Name();
        ImGui::PushID(static_cast<int>(i));
        ImGui::TableNextRow();
        ImGui::TableNextColumn();
        const auto dir_utf8 = bl::ToUtf8(dir->path);
        const Key key{dir_utf8, file};
        const bool selected = multi_.contains(key);
        if (IconSelectable(name, hero ? kHeroTeamIcon : kTeamIcon, true, selected)) {
            const auto& io = ImGui::GetIO();
            if (io.KeyShift && anchor_ >= 0 && anchor_ < static_cast<int>(rows.size())) {
                if (!io.KeyCtrl) multi_.clear();
                const int lo = std::min(anchor_, static_cast<int>(i)), hi = std::max(anchor_, static_cast<int>(i));
                for (int k = lo; k <= hi; ++k) multi_.insert({bl::ToUtf8(rows[k].folder->path), rows[k].File()});
            }
            else if (io.KeyCtrl) {
                if (!multi_.erase(key)) multi_.insert(key);
                anchor_ = static_cast<int>(i);
            }
            else {
                multi_.clear();
                multi_.insert(key);
                anchor_ = static_cast<int>(i);
            }
            if (multi_.contains(key)) {
                selected_dir_ = dir_utf8;
                selected_file_ = file;
            }
            else if (!multi_.empty()) {
                selected_dir_ = multi_.begin()->first;
                selected_file_ = multi_.begin()->second;
            }
            else {
                selected_dir_.clear();
                selected_file_.clear();
            }
            if (ImGui::IsMouseDoubleClicked(0) && !io.KeyCtrl && !io.KeyShift) {
                if (hero) OpenHeroEditor(dir->path, hero);
                else OpenTeamEditor(dir->path, team);
            }
        }
        if (ImGui::IsItemClicked(ImGuiMouseButton_Right) && !selected) {
            multi_.clear();
            multi_.insert(key);
            anchor_ = static_cast<int>(i);
            selected_dir_ = dir_utf8;
            selected_file_ = file;
        }
        if (ImGui::IsItemHovered()) {
            if (hero) ShowHeroTeamTooltip(*hero);
            else ShowTeamTooltip(*team);
        }
        if (ImGui::BeginDragDropSource()) {
            if (!multi_.contains(key)) {
                multi_.clear();
                multi_.insert(key);
                selected_dir_ = dir_utf8;
                selected_file_ = file;
            }
            int dummy = 1;
            ImGui::SetDragDropPayload("GWR_BUILD", &dummy, sizeof(dummy));
            if (multi_.size() > 1) ImGui::Text(TR("%d builds"), static_cast<int>(multi_.size()));
            else ImGui::TextUnformatted(name.c_str());
            ImGui::EndDragDropSource();
        }
        if (hero) DrawHeroTeamMenu(*dir, *hero);
        else DrawTeamMenu(*dir, *team);

        ImGui::TableNextColumn();
        ImGui::TextUnformatted(std::format("{}x", team ? team->members.size() : hero->members.size()).c_str());
        ImGui::TableNextColumn();
        ImGui::TableNextColumn();
        if (recursive) {
            ImGui::TableNextColumn();
            ImGui::TextDisabled("%s", dir->name.c_str());
        }
        ImGui::PopID();
    }

    void ShowTeamTooltip(const bl::TeamBuild& team) const
    {
        ImGui::BeginTooltip();
        ImGui::TextUnformatted(team.name.c_str());
        ImGui::Spacing();
        int shown = 0;
        for (size_t i = 0; i < team.members.size(); ++i) {
            const auto& m = team.members[i];
            bl::Build b;
            b.name = m.name;
            b.code = m.code;
            if (const auto t = bl::ParseTemplate(m.code)) {
                b.valid = true;
                b.primary = t->primary;
                b.secondary = t->secondary;
                b.skills = t->skills;
                b.attributes = t->attributes;
            }
            if (shown % 2 == 1) ImGui::SameLine(0, 16 * sdk::Scale());
            ++shown;
            ImGui::BeginGroup();
            const std::string title = team.numbered ? std::format("{}. {}", i + 1, m.name) : m.name;
            ImGui::TextUnformatted(title.c_str());
            if (b.valid) DrawBuildBody(b, 0.75f);
            else ImGui::TextDisabled("%s", TR("Not a valid template code"));
            if (!m.pcons.empty() && pcons_api::Available()) {
                std::string line;
                for (const auto& [id, short_name] : pcons_api::List()) {
                    if (std::ranges::find(m.pcons, id) != m.pcons.end()) line += (line.empty() ? "" : ", ") + short_name;
                }
                ImGui::TextDisabled("%s", TRF("Pcons: {}", line).c_str());
            }
            ImGui::EndGroup();
            if (shown % 2 == 0 && i + 1 < team.members.size()) ImGui::Spacing();
        }
        ImGui::EndTooltip();
    }

    static bl::Build ParsedBuild(const std::string& name, const std::string& code)
    {
        bl::Build b;
        b.name = name;
        b.code = code;
        if (const auto t = bl::ParseTemplate(code)) {
            b.valid = true;
            b.primary = t->primary;
            b.secondary = t->secondary;
            b.skills = t->skills;
            b.attributes = t->attributes;
        }
        return b;
    }

    void ShowHeroTeamTooltip(const bl::HeroTeam& team) const
    {
        ImGui::BeginTooltip();
        ImGui::TextUnformatted(team.name.c_str());
        ImGui::SameLine();
        ImGui::TextDisabled("%s", TR(kHeroModes[std::clamp(team.mode, 0, 2)]));
        ImGui::Spacing();
        int shown = 0;
        for (size_t i = 0; i < team.members.size(); ++i) {
            const auto& m = team.members[i];
            if (shown % 2 == 1) ImGui::SameLine(0, 16 * sdk::Scale());
            ++shown;
            ImGui::BeginGroup();
            ImGui::TextUnformatted(build_loader::HeroName(m.hero_id));
            ImGui::SameLine();
            ImGui::TextDisabled("%s", TR(kHeroBehaviors[std::clamp(m.behavior, 0, 2)]));
            if (m.code.empty()) {
                ImGui::TextDisabled("%s", TR("(no build)"));
            }
            else {
                const auto b = ParsedBuild({}, m.code);
                if (b.valid) DrawBuildBody(b, 0.75f);
                else ImGui::TextDisabled("%s", TR("Not a valid template code"));
            }
            ImGui::EndGroup();
            if (shown % 2 == 0 && i + 1 < team.members.size()) ImGui::Spacing();
        }
        ImGui::EndTooltip();
    }

    void ShowBuildTooltip(const bl::Build& b) const
    {
        if (!b.valid) {
            ImGui::SetTooltip("%s", TR("Not a valid template code"));
            return;
        }
        ImGui::BeginTooltip();
        DrawBuildBody(b, 1.0f);
        if (!b.note.empty()) {
            ImGui::Separator();
            ImGui::PushTextWrapPos(ImGui::GetCursorPosX() + 4 * 84 * sdk::Scale());
            ImGui::TextUnformatted(b.note.c_str());
            ImGui::PopTextWrapPos();
        }
        ImGui::EndTooltip();
    }

    // Class, attributes and the 8 skill tiles of a build (inside a tooltip).
    void DrawBuildBody(const bl::Build& b, float zoom) const
    {
        const float s = sdk::Scale() * zoom;
        ImGui::TextUnformatted(ClassLabel(b).c_str());

        std::string attrs;
        for (const auto& [id, rank] : b.attributes) {
            const auto* info = GW::SkillbarMgr::GetAttributeConstantData(static_cast<GW::Constants::Attribute>(id));
            std::string name = info ? game_text::DecodeId(info->name_id) : std::string();
            if (name.empty()) name = std::format("#{}", id);
            attrs += (attrs.empty() ? "" : ", ") + std::format("{} {}", name, rank);
        }
        if (!attrs.empty()) {
            ImGui::PushTextWrapPos(ImGui::GetCursorPosX() + 4 * 84 * s);
            ImGui::TextWrapped("%s", attrs.c_str());
            ImGui::PopTextWrapPos();
        }
        ImGui::Spacing();

        // 8 skill tiles in 2 rows of 4: icon above, wrapped name below.
        const float icon = 48 * s, tile_w = 84 * s, text_h = ImGui::GetTextLineHeight() * 2, tile_h = icon + 2 * s + text_h + 6 * s;
        const ImVec2 origin = ImGui::GetCursorScreenPos();
        auto* draw = ImGui::GetWindowDrawList();
        for (size_t i = 0; i < b.skills.size(); ++i) {
            const auto id = b.skills[i];
            const ImVec2 tile(origin.x + static_cast<float>(i % 4) * tile_w, origin.y + static_cast<float>(i / 4) * tile_h);
            const ImVec2 a(tile.x + (tile_w - icon) * 0.5f, tile.y);
            if (id == 0) {
                draw->AddRect(a, ImVec2(a.x + icon, a.y + icon), IM_COL32(255, 255, 255, 50));
            } else {
                skill_icons::Draw(draw, id, a, ImVec2(a.x + icon, a.y + icon));
            }
            const std::string name = id == 0 ? std::string(TR("(empty)")) : game_text::SkillName(id);
            ImGui::SetCursorScreenPos(ImVec2(tile.x + 2 * s, tile.y + icon + 2 * s));
            ImGui::PushTextWrapPos(ImGui::GetCursorPosX() + tile_w - 4 * s);
            ImGui::TextWrapped("%s", name.c_str());
            ImGui::PopTextWrapPos();
        }
        ImGui::SetCursorScreenPos(ImVec2(origin.x, origin.y + 2 * tile_h));
        ImGui::Dummy(ImVec2(4 * tile_w, 1));
    }

    void DrawBuildMenu(const bl::Folder& dir, const bl::Build& b)
    {
        if (!ImGui::BeginPopupContextItem("##buildmenu")) return;
        const auto targets = Targets();
        const bool single = targets.size() <= 1;
        const auto dir_path = dir.path;

        if (!single) ui::TextSecondary("%s", TRF("{} builds selected", targets.size()).c_str());
        if (single) {
            if (ImGui::MenuItem(TR("Load"), nullptr, false, b.valid)) build_loader::LoadPlayer(b.code);
            const bool outpost = GW::Map::GetInstanceType() == GW::Constants::InstanceType::Outpost;
            if (ImGui::BeginMenu(TR("Load to hero"), b.valid && outpost)) {
                if (!b.hero_nickname.empty()) ui::TextSecondary("%s", TRF("Nickname: {}", b.hero_nickname).c_str());
                // Sorted class > name; mercenaries show the name saved for them (their nickname).
                std::vector<std::pair<std::string, uint32_t>> heroes;
                for (const uint32_t id : build_loader::SelectableHeroes()) {
                    if (id == 0 || !HeroUnlocked(id)) continue;
                    std::string label = gwr::core::hero_nicknames::Get(id);
                    if (label.empty()) label = build_loader::HeroName(id);
                    heroes.emplace_back(std::move(label), id);
                }
                // Class first (heroes without a known class last), then name.
                std::ranges::stable_sort(heroes, [](const auto& a, const auto& c) {
                    int pa = HeroPrimaryProfession(a.second), pc = HeroPrimaryProfession(c.second);
                    if (pa <= 0) pa = 99;
                    if (pc <= 0) pc = 99;
                    if (pa != pc) return pa < pc;
                    return text::ToLowerAscii(a.first) < text::ToLowerAscii(c.first);
                });
                for (const auto& [label, id] : heroes) {
                    const int prim = HeroPrimaryProfession(id);
                    if (prim > 0) ImGui::PushStyleColor(ImGuiCol_Text, party_window::ProfessionColor(static_cast<uint32_t>(prim)));
                    const std::string shown = prim > 0 ? std::string(gwr::i18n::ProfessionShort(static_cast<size_t>(prim))) + " " + label : label;
                    const bool clicked = ImGui::MenuItem((shown + "##lh" + std::to_string(id)).c_str());
                    if (prim > 0) ImGui::PopStyleColor();
                    if (clicked) {
                        // Loading to a hero also gives it the build's nickname.
                        build_loader::LoadTeam({build_loader::Request{id, b.code, -1, b.hero_nickname}}, false, 0);
                    }
                }
                ImGui::EndMenu();
            }
            if (!outpost && ImGui::IsItemHovered()) ImGui::SetTooltip("%s", TR("Heroes can only be changed in an outpost."));
        }
        if (ImGui::MenuItem(TR("Post in party chat"), nullptr, false, std::ranges::any_of(targets, [](const Target& t) { return !t.code.empty() || t.team || t.hero; }))) PostTargets(targets);
        if (single && ImGui::MenuItem(TR("Copy code"), nullptr, false, !b.code.empty())) ImGui::SetClipboardText(b.code.c_str());
        ImGui::Separator();
        // A tag is switched off when every selected build has it, otherwise it is set on all.
        for (size_t i = 0; i < 3; ++i) {
            const bool all = std::ranges::all_of(targets, [&](const Target& t) { return t.flags & kFlagBits[i]; });
            if (ImGui::MenuItem(kFlagLabels[i], nullptr, all)) TagTargets(targets, kFlagBits[i], 0, !all);
        }
        ImGui::Separator();
        const std::pair<bl::Status, const char*> statuses[] = {{bl::kFavorite, TR("Favorite")}, {bl::kMeta, TR("Meta")}, {bl::kTesting, TR("Testing")}};
        for (const auto& [bit, label] : statuses) {
            const bool all = std::ranges::all_of(targets, [&](const Target& t) { return t.status & bit; });
            if (ImGui::MenuItem(label, nullptr, all)) TagTargets(targets, 0, bit, !all);
        }
        ImGui::Separator();
        if (ImGui::BeginMenu(TR("Move build to"))) {
            DrawMoveMenu(library_.Tree(), targets, true);
            ImGui::EndMenu();
        }
        if (single && ImGui::MenuItem(TR("Rename..."))) {
            open_popup_ = Popup::Rename;
            text_input_ = b.name;
        }
        if (ImGui::MenuItem(TR("Delete"))) open_popup_ = Popup::Delete;
        ImGui::EndPopup();
    }

    void DrawTeamMenu(const bl::Folder& dir, const bl::TeamBuild& team)
    {
        if (!ImGui::BeginPopupContextItem("##teammenu")) return;
        const auto targets = Targets();
        const bool single = targets.size() <= 1;
        if (!single) ui::TextSecondary("%s", TRF("{} builds selected", targets.size()).c_str());
        if (single && ImGui::MenuItem(TR("Edit team build..."))) OpenTeamEditor(dir.path, &team);
        if (single && ImGui::BeginMenu(TR("Load build"), !team.members.empty())) {
            for (size_t i = 0; i < team.members.size(); ++i) {
                const auto& m = team.members[i];
                const std::string label = std::format("{}##load{}", m.name.empty() ? std::format("{} {}", team.name, i + 1) : m.name, i);
                if (ImGui::MenuItem(label.c_str(), nullptr, false, !m.code.empty())) LoadTeamMember(m);
            }
            ImGui::EndMenu();
        }
        if (ImGui::MenuItem(TR("Post in party chat"))) PostTargets(targets);
        if (single && ImGui::BeginMenu(TR("Post one build"), !team.members.empty())) {
            for (size_t i = 0; i < team.members.size(); ++i) {
                const auto& m = team.members[i];
                const std::string label = std::format("{}##post{}", m.name.empty() ? std::format("{} {}", team.name, i + 1) : m.name, i);
                if (ImGui::MenuItem(label.c_str(), nullptr, false, !m.code.empty())) PostTeamMember(team, i);
            }
            ImGui::EndMenu();
        }
        ImGui::Separator();
        if (ImGui::BeginMenu(TR("Move build to"))) {
            DrawMoveMenu(library_.Tree(), targets, true);
            ImGui::EndMenu();
        }
        if (single && ImGui::MenuItem(TR("Rename..."))) {
            open_popup_ = Popup::Rename;
            text_input_ = team.name;
        }
        if (ImGui::MenuItem(TR("Delete"))) open_popup_ = Popup::Delete;
        ImGui::EndPopup();
    }

    void DrawHeroTeamMenu(const bl::Folder& dir, const bl::HeroTeam& team)
    {
        if (!ImGui::BeginPopupContextItem("##heromenu")) return;
        const auto targets = Targets();
        const bool single = targets.size() <= 1;
        if (!single) ui::TextSecondary("%s", TRF("{} builds selected", targets.size()).c_str());
        if (single) {
            const bool outpost = GW::Map::GetInstanceType() == GW::Constants::InstanceType::Outpost;
            if (ImGui::MenuItem(TR("Load team"), nullptr, false, outpost)) LoadHeroTeam(team);
            if (!outpost && ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled)) ImGui::SetTooltip("%s", TR("Heroes can only be changed in an outpost."));
            if (ImGui::MenuItem(TR("Edit hero team..."))) OpenHeroEditor(dir.path, &team);
        }
        if (ImGui::MenuItem(TR("Post in party chat"))) PostTargets(targets);
        if (single && ImGui::BeginMenu(TR("Post one build"))) {
            for (size_t i = 0; i < team.members.size(); ++i) {
                const auto& m = team.members[i];
                const std::string label = std::format("{}##hpost{}", build_loader::HeroName(m.hero_id), i);
                if (ImGui::MenuItem(label.c_str(), nullptr, false, !m.code.empty())) {
                    bl::Build b;
                    b.name = build_loader::HeroName(m.hero_id);
                    b.code = m.code;
                    game_util::QueueChat('#', ChatCode(b));
                }
            }
            ImGui::EndMenu();
        }
        ImGui::Separator();
        if (ImGui::BeginMenu(TR("Move build to"))) {
            DrawMoveMenu(library_.Tree(), targets, true);
            ImGui::EndMenu();
        }
        if (single && ImGui::MenuItem(TR("Rename..."))) {
            open_popup_ = Popup::Rename;
            text_input_ = team.name;
        }
        if (ImGui::MenuItem(TR("Delete"))) open_popup_ = Popup::Delete;
        ImGui::EndPopup();
    }

    // Hero nickname of the first saved build with this template code ("" when none has one).
    static std::string NicknameForCode(const bl::Folder& folder, const std::string& code)
    {
        if (code.empty()) return {};
        for (const auto& b : folder.builds) {
            if (!b.hero_nickname.empty() && b.code == code) return b.hero_nickname;
        }
        for (const auto& f : folder.folders) {
            if (auto n = NicknameForCode(f, code); !n.empty()) return n;
        }
        return {};
    }

    void LoadHeroTeam(const bl::HeroTeam& team) const
    {
        std::vector<build_loader::Request> requests;
        // Every hero also gets the nickname of its build from the library.
        for (const auto& m : team.members) requests.push_back({m.hero_id, m.code, m.behavior, m.nickname.empty() ? NicknameForCode(library_.Tree(), m.code) : m.nickname});
        build_loader::LoadTeam(requests, settings_.kick_heroes_first, team.mode);
    }

    // --- Team build editor -----------------------------------------------------------------
    struct TeamEdit {
        bool open = false;
        std::string folder;  // utf8 path
        std::string file;    // existing file, empty for a new team build
        std::string name;
        bool numbered = true;
        std::vector<bl::TeamMember> members;
        int pick_row = -1;
    };

    void OpenTeamEditor(const std::filesystem::path& dir, const bl::TeamBuild* team)
    {
        team_ = {};
        team_.open = true;
        team_focus_ = true;
        if (team) {
            team_.folder = bl::ToUtf8(dir);
            team_.file = team->file;
            team_.name = team->name;
            team_.numbered = team->numbered;
            team_.members = team->members;
        }
        else {
            team_.folder = selected_folder_.empty() ? bl::ToUtf8(library_.Root()) : selected_folder_;
            team_.name = TR("New team build");
            team_.members.resize(2);
        }
    }

    // Menu of the saved builds (folders as submenus) for the code field of a team member.
    // `choose(code, name)` gets the picked code; the name is empty for the current build.
    using PickFn = std::function<void(const std::string& code, const std::string& name)>;

    void DrawPickMenu(const bl::Folder& folder, bool root, const PickFn& choose)
    {
        if (root) {
            if (ImGui::MenuItem(TR("Current build"))) {
                const auto code = CurrentBuildCode();
                if (!code.empty()) choose(code, {});
            }
            ImGui::Separator();
        }
        for (const auto& child : folder.folders) {
            if (bl::CountBuilds(child) == 0) continue;
            if (ImGui::BeginMenu(child.name.c_str())) {
                DrawPickMenu(child, false, choose);
                ImGui::EndMenu();
            }
        }
        for (const auto& b : folder.builds) {
            if (!b.valid) continue;
            if (ImGui::MenuItem(b.name.c_str())) choose(b.code, b.name);
            if (ImGui::IsItemHovered()) ShowBuildTooltip(b);
        }
    }

    static int CountTeams(const bl::Folder& folder)
    {
        int n = static_cast<int>(folder.teams.size());
        for (const auto& f : folder.folders) n += CountTeams(f);
        return n;
    }

    // Menu of the saved team builds (folders as submenus).
    void DrawTeamPickMenu(const bl::Folder& folder, const std::function<void(const bl::TeamBuild&)>& choose)
    {
        for (const auto& child : folder.folders) {
            if (CountTeams(child) == 0) continue;
            if (ImGui::BeginMenu(child.name.c_str())) {
                DrawTeamPickMenu(child, choose);
                ImGui::EndMenu();
            }
        }
        for (const auto& t : folder.teams) {
            if (ImGui::MenuItem(t.name.c_str())) choose(t);
            if (ImGui::IsItemHovered()) ShowTeamTooltip(t);
        }
    }

    void AddClipboardBuilds()
    {
        const char* clip = ImGui::GetClipboardText();
        if (!clip) return;
        const std::string text = clip;
        int added = 0;
        const auto add = [&](const std::string& part) {
            std::string name, code;
            if (build_loader::ParseChatBuild(part, &name, &code) && bl::ParseTemplate(code)) {
                team_.members.push_back({name, code});
                ++added;
            }
        };
        // Several chat links "[name;code]" or one per line.
        size_t pos = 0;
        while ((pos = text.find('[', pos)) != std::string::npos) {
            const auto end = text.find(']', pos);
            if (end == std::string::npos) break;
            add(text.substr(pos, end - pos + 1));
            pos = end + 1;
        }
        if (!added) {
            size_t start = 0;
            while (start <= text.size()) {
                auto end = text.find_first_of("\r\n", start);
                if (end == std::string::npos) end = text.size();
                if (end > start) add(text.substr(start, end - start));
                start = end + 1;
            }
        }
        if (!added) sdk::Toast(sdk::LogLevel::Warn, TR("No build found in the clipboard"));
    }

    void DrawTeamEditor()
    {
        if (!team_.open) return;
        if (team_focus_) {
            ImGui::SetNextWindowFocus();
            team_focus_ = false;
        }
        ImGui::SetNextWindowSize(ImVec2(640 * sdk::Scale(), 360 * sdk::Scale()), ImGuiCond_Appearing);
        if (!ImGui::Begin(TR("Team build##gwrteam"), &team_.open)) {
            ImGui::End();
            return;
        }
        const float s = sdk::Scale();
        ImGui::SetNextItemWidth(300 * s);
        ImGui::InputTextWithHint("##teamname", TR("Name"), &team_.name);
        ImGui::SameLine();
        ImGui::Checkbox(TR("Numbers"), &team_.numbered);

        const float x_w = ImGui::GetFrameHeight() * 1.2f;
        const float pick_w = ImGui::GetFrameHeight();
        const float spacing = ImGui::GetStyle().ItemSpacing.x;
        const bool pcons = pcons_api::Available();
        const float pcons_w = pcons ? 78 * s : 0.0f;
        int remove = -1;
        bool open_pick = false;
        // The build list scrolls; the button row below stays visible.
        const float footer_h = ImGui::GetStyle().ItemSpacing.y * 2 + ImGui::GetFrameHeight() + ImGui::GetStyle().WindowPadding.y * 0.5f;
        ImGui::BeginChild("##teamscroll", ImVec2(0, -footer_h), false);
        const float total = ImGui::GetContentRegionAvail().x - x_w - pick_w - pcons_w - spacing * (pcons ? 4 : 3);
        for (size_t i = 0; i < team_.members.size(); ++i) {
            auto& m = team_.members[i];
            ImGui::PushID(static_cast<int>(i));
            ImGui::SetNextItemWidth(total * 0.4f);
            ImGui::InputTextWithHint("##name", TR("Name"), &m.name);
            ImGui::SameLine();
            ImGui::SetNextItemWidth(total * 0.6f);
            ImGui::InputTextWithHint("##code", TR("Template code"), &m.code);
            if (!m.code.empty() && !bl::ParseTemplate(m.code) && ImGui::IsItemHovered()) ImGui::SetTooltip("%s", TR("Not a valid template code"));
            ImGui::SameLine();
            if (ImGui::Button("...", ImVec2(pick_w, 0))) {
                team_.pick_row = static_cast<int>(i);
                open_pick = true;
            }
            if (ImGui::IsItemHovered()) ImGui::SetTooltip("%s", TR("Pick from saved builds"));
            if (pcons) {
                ImGui::SameLine();
                if (ImGui::Button(TRF("Pcons ({})", m.pcons.size()).c_str(), ImVec2(pcons_w, 0))) ImGui::OpenPopup("##memberpcons");
                if (ImGui::BeginPopup("##memberpcons")) {
                    for (const auto& [id, short_name] : pcons_api::List()) {
                        bool on = std::ranges::find(m.pcons, id) != m.pcons.end();
                        if (ImGui::Checkbox(short_name.c_str(), &on)) {
                            if (on) m.pcons.push_back(id);
                            else std::erase(m.pcons, id);
                        }
                    }
                    ImGui::EndPopup();
                }
            }
            ImGui::SameLine();
            if (ImGui::Button("X", ImVec2(x_w, 0))) remove = static_cast<int>(i);
            ImGui::PopID();
        }
        ImGui::EndChild();
        if (remove >= 0) team_.members.erase(team_.members.begin() + remove);
        if (open_pick) ImGui::OpenPopup("##pickbuild"); // outside PushID so the ID matches BeginPopup

        if (ImGui::BeginPopup("##pickbuild")) {
            if (team_.pick_row >= 0 && team_.pick_row < static_cast<int>(team_.members.size())) {
                DrawPickMenu(library_.Tree(), true, [this](const std::string& code, const std::string& name) {
                    auto& m = team_.members[static_cast<size_t>(team_.pick_row)];
                    m.code = code;
                    if (m.name.empty()) m.name = name;
                });
            }
            ImGui::EndPopup();
        }

        ImGui::Spacing();
        if (ImGui::Button(TR("+ Build"))) team_.members.emplace_back();
        ImGui::SameLine();
        if (ImGui::Button(TR("From clipboard"))) AddClipboardBuilds();
        ImGui::SameLine();
        if (!team_.file.empty()) {
            if (ImGui::Button(TR("Delete team build"))) {
                Report(library_.DeleteBuild(bl::FromUtf8(team_.folder), team_.file));
                ClearSelection();
                team_.open = false;
            }
            ImGui::SameLine();
        }
        const bool any_valid = std::ranges::any_of(team_.members, [](const bl::TeamMember& m) { return bl::ParseTemplate(m.code).has_value(); });
        ImGui::BeginDisabled(!any_valid || bl::SanitizeName(team_.name).empty());
        if (ImGui::Button(TR("Done"))) {
            bl::TeamBuild t;
            t.name = team_.name;
            t.numbered = team_.numbered;
            for (const auto& m : team_.members) {
                if (bl::ParseTemplate(m.code)) t.members.push_back(m);
            }
            Report(library_.SaveTeam(bl::FromUtf8(team_.folder), team_.file, t));
            if (team_.members.size() != t.members.size()) sdk::Toast(sdk::LogLevel::Warn, TR("Entries without a valid template code were skipped"));
            ClearSelection();
            team_.open = false;
        }
        ImGui::EndDisabled();
        ImGui::End();
    }

    // --- Hero team editor ------------------------------------------------------------------
    struct HeroEdit {
        bool open = false;
        std::string folder;  // utf8 path
        std::string file;    // existing file, empty for a new hero team
        std::string name;
        int mode = 0;
        std::vector<bl::HeroMember> members;
        int pick_row = -1;
    };

    // Preference order for automatically chosen heroes: the named ones first, mercenaries last.
    static std::vector<uint32_t> HeroCandidates()
    {
        using GW::Constants::HeroID;
        std::vector<uint32_t> ids;
        for (uint32_t id = 1; id <= static_cast<uint32_t>(HeroID::Ogden); ++id) ids.push_back(id);
        ids.push_back(static_cast<uint32_t>(HeroID::Miku));
        ids.push_back(static_cast<uint32_t>(HeroID::ZeiRi));
        for (uint32_t id = static_cast<uint32_t>(HeroID::Merc1); id <= static_cast<uint32_t>(HeroID::Merc8); ++id) ids.push_back(id);
        return ids;
    }

    // True when the active character owns the hero (listed in the game's hero info; true if the data is unavailable).
    static bool HeroUnlocked(uint32_t hero_id)
    {
        const auto* world = GW::GetWorldContext();
        if (!world || !world->hero_info.valid() || world->hero_info.size() == 0) return true;
        for (const auto& h : world->hero_info) {
            if (static_cast<uint32_t>(h.hero_id) == hero_id) return true;
        }
        return false;
    }

    // Primary profession of a hero from the game data (0 when the game does not tell).
    static int HeroPrimaryProfession(uint32_t hero_id)
    {
        const auto* world = GW::GetWorldContext();
        if (!world || !world->hero_info.valid()) return 0;
        for (const auto& h : world->hero_info) {
            if (static_cast<uint32_t>(h.hero_id) == hero_id) return static_cast<int>(h.primary);
        }
        return 0;
    }

    uint32_t FreeHero() const
    {
        std::vector<uint32_t> taken;
        for (const auto& m : hero_.members) taken.push_back(m.hero_id);
        const auto r = bl::AssignHeroes({0}, taken, HeroCandidates(), {});
        return r[0] ? r[0] : 1;
    }

    void OpenHeroEditor(const std::filesystem::path& dir, const bl::HeroTeam* team)
    {
        hero_ = {};
        hero_.open = true;
        hero_focus_ = true;
        if (team) {
            hero_.folder = bl::ToUtf8(dir);
            hero_.file = team->file;
            hero_.name = team->name;
            hero_.mode = team->mode;
            hero_.members = team->members;
            if (hero_.members.empty()) hero_.members.push_back({FreeHero(), {}, 1});
        }
        else {
            hero_.folder = selected_folder_.empty() ? bl::ToUtf8(library_.Root()) : selected_folder_;
            hero_.name = TR("New hero team");
            hero_.members.push_back({FreeHero(), {}, 1});
        }
    }

    // Adds a member with a fitting hero for every build of the team build (up to 7 heroes in total).
    // As long as no member has a build yet, the loaded builds replace the empty starting members.
    void AddTeamBuildToHeroTeam(const bl::TeamBuild& team_build)
    {
        auto& members = hero_.members;
        if (std::ranges::all_of(members, [](const bl::HeroMember& m) { return m.code.empty(); })) members.clear();
        std::vector<int> primaries;
        std::vector<std::string> codes;
        std::vector<std::string> names;
        for (const auto& m : team_build.members) {
            if (const auto t = bl::ParseTemplate(m.code)) {
                primaries.push_back(t->primary);
                codes.push_back(m.code);
                names.push_back(m.name);
            }
        }
        size_t skipped = 0;
        std::vector<uint32_t> taken;
        for (const auto& m : members) taken.push_back(m.hero_id);
        const auto heroes = bl::AssignHeroes(primaries, taken, HeroCandidates(), HeroPrimaryProfession);
        for (size_t i = 0; i < heroes.size(); ++i) {
            if (!heroes[i]) {
                ++skipped;
                continue;
            }
            members.push_back({heroes[i], codes[i], 1, names[i]});
        }
        if (members.empty()) members.push_back({FreeHero(), {}, 1});
        if (hero_.name.empty() || hero_.name == TR("New hero team")) hero_.name = team_build.name;
        if (skipped) sdk::Toast(sdk::LogLevel::Warn, TRF("No free hero left: {} builds were skipped", skipped));
        if (members.size() > bl::kMaxHeroTeamMembers) sdk::Toast(sdk::LogLevel::Warn, TR("A hero team has at most 7 heroes."));
    }

    void DrawHeroEditor()
    {
        if (!hero_.open) return;
        if (hero_focus_) {
            ImGui::SetNextWindowFocus();
            hero_focus_ = false;
        }
        const float s = sdk::Scale();
        ImGui::SetNextWindowSize(ImVec2(780 * s, 340 * s), ImGuiCond_Appearing);
        if (!ImGui::Begin(TR("Hero team##gwrhero"), &hero_.open)) {
            ImGui::End();
            return;
        }
        ImGui::SetNextItemWidth(-150 * s);
        ImGui::InputTextWithHint("##heroteamname", TR("Name"), &hero_.name);
        ImGui::SameLine();
        ImGui::SetNextItemWidth(-FLT_MIN);
        ImGui::Combo("##heromode", &hero_.mode, i18n::TrArray(kHeroModes).data(), 3);

        int remove = -1;
        bool open_pick = false;
        // The member list scrolls; the button row below stays visible.
        const float footer_h = ImGui::GetStyle().ItemSpacing.y * 2 + ImGui::GetFrameHeight() + ImGui::GetStyle().WindowPadding.y * 0.5f;
        ImGui::BeginChild("##heroscroll", ImVec2(0, -footer_h), false);
        if (ImGui::BeginTable("##heromembers", 6, ImGuiTableFlags_SizingStretchProp)) {
            ImGui::TableSetupColumn("hero", ImGuiTableColumnFlags_WidthStretch, 1.0f);
            ImGui::TableSetupColumn("nick", ImGuiTableColumnFlags_WidthStretch, 0.9f);
            ImGui::TableSetupColumn("code", ImGuiTableColumnFlags_WidthStretch, 1.4f);
            ImGui::TableSetupColumn("pick", ImGuiTableColumnFlags_WidthFixed, ImGui::GetFrameHeight());
            ImGui::TableSetupColumn("behavior", ImGuiTableColumnFlags_WidthFixed, 120 * s);
            ImGui::TableSetupColumn("remove", ImGuiTableColumnFlags_WidthFixed, ImGui::GetFrameHeight() * 1.2f);
            for (size_t i = 0; i < hero_.members.size(); ++i) {
                auto& m = hero_.members[i];
                ImGui::PushID(static_cast<int>(i));
                ImGui::TableNextRow();
                ImGui::TableNextColumn();
                ImGui::SetNextItemWidth(-FLT_MIN);
                if (ImGui::BeginCombo("##hero", build_loader::HeroName(m.hero_id))) {
                    for (const auto id : build_loader::SelectableHeroes()) {
                        if (id == 0) continue;
                        if (ImGui::Selectable(build_loader::HeroName(id), id == m.hero_id)) m.hero_id = id;
                    }
                    ImGui::EndCombo();
                }
                ImGui::TableNextColumn();
                ImGui::SetNextItemWidth(-FLT_MIN);
                ImGui::InputTextWithHint("##nick", TR("Nickname"), &m.nickname);
                ImGui::TableNextColumn();
                ImGui::SetNextItemWidth(-FLT_MIN);
                ImGui::InputTextWithHint("##code", TR("Template code"), &m.code);
                if (!m.code.empty() && !bl::ParseTemplate(m.code) && ImGui::IsItemHovered()) ImGui::SetTooltip("%s", TR("Not a valid template code"));
                ImGui::TableNextColumn();
                if (ImGui::Button("...", ImVec2(-FLT_MIN, 0))) {
                    hero_.pick_row = static_cast<int>(i);
                    open_pick = true;
                }
                if (ImGui::IsItemHovered()) ImGui::SetTooltip("%s", TR("Pick from saved builds"));
                ImGui::TableNextColumn();
                ImGui::SetNextItemWidth(-FLT_MIN);
                ImGui::Combo("##beh", &m.behavior, i18n::TrArray(kHeroBehaviors).data(), 3);
                ImGui::TableNextColumn();
                ImGui::BeginDisabled(hero_.members.size() <= 1);  // a hero team needs at least one hero
                if (ImGui::Button("X", ImVec2(-FLT_MIN, 0))) remove = static_cast<int>(i);
                ImGui::EndDisabled();
                ImGui::PopID();
            }
            ImGui::EndTable();
        }
        ImGui::EndChild();
        if (remove >= 0) hero_.members.erase(hero_.members.begin() + remove);
        if (open_pick) ImGui::OpenPopup("##pickherobuild");  // outside PushID so the ID matches BeginPopup
        if (ImGui::BeginPopup("##pickherobuild")) {
            if (hero_.pick_row >= 0 && hero_.pick_row < static_cast<int>(hero_.members.size())) {
                DrawPickMenu(library_.Tree(), true, [this](const std::string& code, const std::string&) { hero_.members[static_cast<size_t>(hero_.pick_row)].code = code; });
            }
            ImGui::EndPopup();
        }

        ImGui::Spacing();
        const bool full = hero_.members.size() >= bl::kMaxHeroTeamMembers;
        ImGui::BeginDisabled(full);
        if (ImGui::Button(TR("+ Member"))) hero_.members.push_back({FreeHero(), {}, 1});
        ImGui::EndDisabled();
        if (full && ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled)) ImGui::SetTooltip("%s", TR("A hero team has at most 7 heroes."));
        ImGui::SameLine();
        if (ImGui::Button(TR("Load team build"))) ImGui::OpenPopup("##pickteambuild");
        if (ImGui::IsItemHovered()) ImGui::SetTooltip("%s", TR("Adds a hero with a fitting profession for every build of a saved team build."));
        if (ImGui::BeginPopup("##pickteambuild")) {
            if (CountTeams(library_.Tree()) == 0) ImGui::TextDisabled("%s", TR("No team builds saved."));
            DrawTeamPickMenu(library_.Tree(), [this](const bl::TeamBuild& t) { AddTeamBuildToHeroTeam(t); });
            ImGui::EndPopup();
        }
        ImGui::SameLine();
        if (ImGui::Button(TR("Save current hero team"))) {
            auto current = CurrentHeroMembers();
            if (current.empty()) {
                sdk::Toast(sdk::LogLevel::Warn, TR("No heroes in the party."));
            }
            else {
                hero_.members = std::move(current);
                if (hero_.name.empty() || hero_.name == TR("New hero team")) hero_.name = TR("Current hero team");
                bl::HeroTeam t;
                t.name = hero_.name;
                t.mode = hero_.mode;
                t.members = hero_.members;
                Report(library_.SaveHeroTeam(bl::FromUtf8(hero_.folder), hero_.file, t));
                ClearSelection();
                hero_.open = false;
            }
        }
        if (ImGui::IsItemHovered()) ImGui::SetTooltip("%s", TR("Saves your party's current heroes with their builds and behaviour."));
        ImGui::SameLine();
        if (!hero_.file.empty()) {
            if (ImGui::Button(TR("Delete team"))) {
                Report(library_.DeleteBuild(bl::FromUtf8(hero_.folder), hero_.file));
                ClearSelection();
                hero_.open = false;
            }
            ImGui::SameLine();
        }
        const bool too_many = hero_.members.size() > bl::kMaxHeroTeamMembers;
        ImGui::BeginDisabled(hero_.members.empty() || too_many || bl::SanitizeName(hero_.name).empty());
        const bool done_clicked = ImGui::Button(TR("Done"));
        if (too_many && ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled))
            ImGui::SetTooltip("%s", TR("A hero team has at most 7 heroes. Remove members to save."));
        if (done_clicked) {
            bl::HeroTeam t;
            t.name = hero_.name;
            t.mode = hero_.mode;
            t.members = hero_.members;
            Report(library_.SaveHeroTeam(bl::FromUtf8(hero_.folder), hero_.file, t));
            ClearSelection();
            hero_.open = false;
        }
        ImGui::EndDisabled();
        ImGui::End();
    }

    // Target list for moving a folder; the folder itself and everything below it is left out.
    void DrawFolderMoveMenu(const bl::Folder& target, const std::filesystem::path& moving, bool root)
    {
        const auto norm = [](const std::filesystem::path& p) { return p.lexically_normal(); };
        if (norm(target.path) == norm(moving)) return;
        const bool same = norm(target.path) == norm(moving.parent_path());
        const std::string label = root ? std::string(TR("All builds")) : target.name;
        const auto move = [&] {
            const auto to = target.path;
            pending_ = [this, moving, to] {
                Report(library_.MoveFolder(moving, to));
                selected_folder_ = bl::ToUtf8(library_.Root());
            };
        };
        const bool has_children = std::ranges::any_of(target.folders, [&](const bl::Folder& f) { return norm(f.path) != norm(moving); });
        if (!has_children) {
            if (ImGui::MenuItem(label.c_str(), nullptr, false, !same)) move();
            return;
        }
        if (ImGui::BeginMenu(label.c_str())) {
            if (ImGui::MenuItem(TR("Here"), nullptr, false, !same)) move();
            ImGui::Separator();
            for (const auto& child : target.folders) DrawFolderMoveMenu(child, moving, false);
            ImGui::EndMenu();
        }
    }

    void DrawMoveMenu(const bl::Folder& folder, const std::vector<Target>& targets, bool root)
    {
        const auto norm = folder.path.lexically_normal();
        const bool same = std::ranges::all_of(targets, [&](const Target& t) { return t.dir.lexically_normal() == norm; });
        const std::string label = root ? std::string(TR("All builds")) : folder.name;
        if (folder.folders.empty()) {
            if (ImGui::MenuItem(label.c_str(), nullptr, false, !same)) MoveTargets(targets, folder.path);
            return;
        }
        if (ImGui::BeginMenu(label.c_str())) {
            if (ImGui::MenuItem(TR("Here"), nullptr, false, !same)) MoveTargets(targets, folder.path);
            ImGui::Separator();
            for (const auto& child : folder.folders) DrawMoveMenu(child, targets, false);
            ImGui::EndMenu();
        }
    }

    // --- Multi-selection -------------------------------------------------------------------
    void ClearSelection()
    {
        multi_.clear();
        anchor_ = -1;
        selected_dir_.clear();
        selected_file_.clear();
    }

    // The selected builds that still exist.
    std::vector<Target> Targets() const
    {
        std::vector<Target> out;
        for (const auto& [dir_utf8, file] : multi_) {
            const auto* dir = library_.FindFolder(bl::FromUtf8(dir_utf8));
            if (!dir) continue;
            const auto it = std::ranges::find(dir->builds, file, &bl::Build::file);
            if (it == dir->builds.end()) {
                const auto tit = std::ranges::find(dir->teams, file, &bl::TeamBuild::file);
                if (tit != dir->teams.end()) {
                    out.push_back({dir->path, tit->file, tit->name, {}, {}, 0, 0, *tit});
                    continue;
                }
                const auto hit = std::ranges::find(dir->hero_teams, file, &bl::HeroTeam::file);
                if (hit != dir->hero_teams.end()) out.push_back({dir->path, hit->file, hit->name, {}, {}, 0, 0, std::nullopt, *hit});
                continue;
            }
            out.push_back({dir->path, it->file, it->name, it->code, it->note, it->flags, it->status, std::nullopt});
        }
        return out;
    }

    void PostTargets(const std::vector<Target>& targets)
    {
        for (const auto& t : targets) {
            if (t.team) {
                PostTeam(*t.team);
                continue;
            }
            if (t.hero) {
                PostHeroTeam(*t.hero);
                continue;
            }
            if (t.code.empty()) continue;
            bl::Build b;
            b.name = t.name;
            b.code = t.code;
            game_util::QueueChat('#', ChatCode(b));
        }
    }

    // Team name first, then one chat link per member (like the Builds module).
    void PostTeam(const bl::TeamBuild& team)
    {
        game_util::QueueChat('#', text::Widen(team.name));
        int n = 0;
        for (const auto& m : team.members) {
            if (m.code.empty()) continue;
            ++n;
            PostTeamMember(team, static_cast<size_t>(&m - team.members.data()), n);
        }
    }

    // One chat link for a team member, followed by its pcons when "send pcons" is on.
    void PostTeamMember(const bl::TeamBuild& team, size_t index, int number = 0)
    {
        const auto& m = team.members[index];
        if (m.code.empty()) return;
        bl::Build b;
        b.name = m.name.empty() ? std::format("{} {}", team.name, number ? number : static_cast<int>(index) + 1) : m.name;
        b.code = m.code;
        game_util::QueueChat('#', ChatCode(b));
        if (!settings_.send_pcons || m.pcons.empty()) return;
        std::string line = std::format("[Pcons][{}] ", b.name);
        bool first = true;
        for (const auto& [id, short_name] : pcons_api::List()) {
            if (std::ranges::find(m.pcons, id) == m.pcons.end()) continue;
            line += (first ? "" : ", ") + short_name;
            first = false;
        }
        if (!first) game_util::QueueChat('#', text::Widen(line));
    }

    // Equips the build and sets the Pcons module to exactly the member's pcons.
    void LoadTeamMember(const bl::TeamMember& m) const
    {
        if (!m.code.empty()) build_loader::LoadPlayer(m.code);
        if (settings_.load_pcons && !m.pcons.empty() && pcons_api::Available()) {
            for (const auto& [id, short_name] : pcons_api::List()) pcons_api::SetActive(id, std::ranges::find(m.pcons, id) != m.pcons.end());
        }
    }

    // Team name first, then one chat link per hero that has a build, named after the hero.
    void PostHeroTeam(const bl::HeroTeam& team)
    {
        game_util::QueueChat('#', text::Widen(team.name));
        for (const auto& m : team.members) {
            if (m.code.empty()) continue;
            bl::Build b;
            b.name = build_loader::HeroName(m.hero_id);
            b.code = m.code;
            game_util::QueueChat('#', ChatCode(b));
        }
    }

    void TagTargets(std::vector<Target> targets, uint8_t flag_bit, uint8_t status_bit, bool set)
    {
        pending_ = [this, targets = std::move(targets), flag_bit, status_bit, set] {
            for (const auto& t : targets) {
                if (t.team || t.hero) continue;
                uint8_t flags = t.flags, status = t.status;
                if (set) { flags |= flag_bit; status |= status_bit; }
                else { flags &= ~flag_bit; status &= ~status_bit; }
                Report(library_.SetInfo(t.dir, t.file, flags, status, t.note));
            }
        };
    }

    void MoveTargets(std::vector<Target> targets, std::filesystem::path to)
    {
        pending_ = [this, targets = std::move(targets), to = std::move(to)] {
            for (const auto& t : targets) {
                if (t.dir.lexically_normal() != to.lexically_normal()) Report(library_.MoveBuild(t.dir, t.file, to));
            }
            ClearSelection();
        };
    }

    std::wstring ChatCode(const bl::Build& b) const
    {
        const size_t max_name = b.code.size() + 3 < 120 ? 120 - b.code.size() - 3 : 0;
        return text::Widen(std::format("[{};{}]", b.name.substr(0, max_name), b.code));
    }

    void DrawFooter()
    {
        const bl::Build* selected = nullptr;
        const auto targets = Targets();
        if (targets.size() <= 1)
        if (const auto* dir = library_.FindFolder(bl::FromUtf8(selected_dir_))) {
            const auto it = std::ranges::find(dir->builds, selected_file_, &bl::Build::file);
            if (it != dir->builds.end()) selected = &*it;
        }

        if (ImGui::Button(TR("Refresh"))) Rescan();
        ImGui::SameLine();
        if (ImGui::Button(TR("Backup to Google Drive"))) BackupToDrive();
        if (ImGui::IsItemHovered()) ImGui::SetTooltip("%s", TR("Copies all builds and folders to Google Drive (GWR-SAK\\Builds)."));
        ImGui::SameLine();
        if (ImGui::Button(TR("New folder..."))) {
            open_popup_ = Popup::NewFolder;
            text_input_.clear();
        }
        ImGui::SameLine();
        if (ImGui::Button(TR("Add build..."))) {
            open_popup_ = Popup::AddBuild;
            text_input_.clear();
            code_input_ = CurrentBuildCode();
            add_flags_ = add_status_ = 0;
            add_note_.clear();
            add_folder_ = selected_folder_.empty() ? bl::ToUtf8(library_.Root()) : selected_folder_;
            std::string name, code;
            const char* clip = ImGui::GetClipboardText();
            if (clip && build_loader::ParseChatBuild(clip, &name, &code)) {
                text_input_ = name;
                code_input_ = code;
            }
        }
        ImGui::SameLine();
        const bl::HeroTeam* selected_hero = nullptr;
        if (targets.size() <= 1 && !selected) {
            if (const auto* dir = library_.FindFolder(bl::FromUtf8(selected_dir_))) {
                const auto it = std::ranges::find(dir->hero_teams, selected_file_, &bl::HeroTeam::file);
                if (it != dir->hero_teams.end()) selected_hero = &*it;
            }
        }
        const bool in_outpost = GW::Map::GetInstanceType() == GW::Constants::InstanceType::Outpost;
        ImGui::BeginDisabled(selected_hero ? !in_outpost : (!selected || !selected->valid));
        if (ImGui::Button(TR("Load"))) {
            if (selected_hero) LoadHeroTeam(*selected_hero);
            else build_loader::LoadPlayer(selected->code);
        }
        ImGui::EndDisabled();
        if (selected_hero && !in_outpost && ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled))
            ImGui::SetTooltip("%s", TR("Heroes can only be changed in an outpost."));
        ImGui::SameLine();
        ImGui::BeginDisabled(!selected || targets.size() > 1);
        if (ImGui::Button(TR("Overwrite"))) {
            overwrite_code_ = CurrentBuildCode();
            overwrite_name_ = selected->name;
            if (overwrite_code_.empty() || !bl::ParseTemplate(overwrite_code_)) Report({false, TR("No current build available")});
            else open_popup_ = Popup::Overwrite;
        }
        ImGui::EndDisabled();
        ImGui::SameLine();
        ImGui::BeginDisabled(targets.empty());
        if (ImGui::Button(TR("Post in party chat"))) PostTargets(targets);
        ImGui::EndDisabled();
        if (targets.size() > 1) {
            ImGui::SameLine();
            ui::TextSecondary("%s", TRF("{} builds selected", targets.size()).c_str());
        }
        // Bottom right: random build for you or a hero.
        ImGui::SameLine();
        const float pad = ImGui::GetStyle().FramePadding.x * 2;
        const float rnd_width = ImGui::CalcTextSize(TR("Randomize")).x + pad;
        const float team_width = ImGui::CalcTextSize(TR("Create team build")).x + pad;
        const float hero_width = ImGui::CalcTextSize(TR("Create hero team")).x + pad;
        const float spacing = ImGui::GetStyle().ItemSpacing.x;
        const float all_x = ImGui::GetContentRegionAvail().x + ImGui::GetCursorPosX() - rnd_width - team_width - hero_width - spacing * 2;
        if (all_x > ImGui::GetCursorPosX()) ImGui::SetCursorPosX(all_x);
        if (ImGui::Button(TR("Create hero team"))) {
            OpenHeroEditor(bl::FromUtf8(selected_folder_.empty() ? bl::ToUtf8(library_.Root()) : selected_folder_), nullptr);
        }
        ImGui::SameLine();
        if (ImGui::Button(TR("Create team build"))) {
            OpenTeamEditor(bl::FromUtf8(selected_folder_.empty() ? bl::ToUtf8(library_.Root()) : selected_folder_), nullptr);
        }
        ImGui::SameLine();
        if (ImGui::Button(TR("Randomize"))) show_randomizer_ = !show_randomizer_;

        // Note of the selected build, saved when the field loses focus.
        ImGui::BeginDisabled(!selected);
        if (selected && note_for_ != selected_dir_ + "|" + selected_file_) {
            note_for_ = selected_dir_ + "|" + selected_file_;
            note_ = selected->note;
        }
        ImGui::SetNextItemWidth(-FLT_MIN);
        ImGui::InputTextWithHint("##note", TR("Note for the selected build"), &note_);
        if (selected && ImGui::IsItemDeactivatedAfterEdit()) {
            const auto dir = bl::FromUtf8(selected_dir_);
            pending_ = [this, dir, file = selected_file_, flags = selected->flags, status = selected->status, note = note_] { Report(library_.SetInfo(dir, file, flags, status, note)); };
        }

        // Nickname the hero gets when this build is loaded to it ("Load to hero").
        if (selected && nick_for_ != selected_dir_ + "|" + selected_file_) {
            nick_for_ = selected_dir_ + "|" + selected_file_;
            nick_ = selected->hero_nickname;
        }
        ImGui::SetNextItemWidth(-FLT_MIN);
        ImGui::InputTextWithHint("##heronick", TR("Hero nickname for the selected build"), &nick_);
        if (selected && ImGui::IsItemDeactivatedAfterEdit()) {
            const auto dir = bl::FromUtf8(selected_dir_);
            pending_ = [this, dir, file = selected_file_, flags = selected->flags, status = selected->status, note = selected->note, nick = nick_] {
                Report(library_.SetInfo(dir, file, flags, status, note, nick));
            };
        }
        ImGui::EndDisabled();
    }

    void DrawFolderCombo(const bl::Folder& folder, bool root, int depth)
    {
        const auto path = bl::ToUtf8(folder.path);
        const std::string label = std::string(static_cast<size_t>(depth) * 2, ' ') + (root ? std::string(TR("All builds")) : folder.name) + "##af" + path;
        if (ImGui::Selectable(label.c_str(), path == add_folder_)) add_folder_ = path;
        for (const auto& child : folder.folders) DrawFolderCombo(child, false, depth + 1);
    }

    enum class Popup { None, NewFolder, AddBuild, Rename, Delete, DeleteFolder, RenameFolder, Overwrite };

    void DrawPopups()
    {
        const char* titles[] = {"", "##newfolder", "##addbuild", "##rename", "##delete", "##deletefolder", "##renamefolder", "##overwrite"};
        if (open_popup_ != Popup::None) {
            ImGui::OpenPopup(titles[static_cast<int>(open_popup_)]);
            open_popup_ = Popup::None;
            focus_frames_ = 3;  // popup content is skipped on its first frame; request focus for a few frames
        }
        const auto center = ImGui::GetMainViewport()->GetCenter();
        ImGui::SetNextWindowPos(center, ImGuiCond_Appearing, ImVec2(0.5f, 0.5f));

        if (ImGui::BeginPopupModal("##newfolder", nullptr, ImGuiWindowFlags_AlwaysAutoResize)) {
            ImGui::TextUnformatted(TR("New folder"));
            ImGui::SetNextItemWidth(280 * sdk::Scale());
            if (focus_frames_ > 0) ImGui::SetKeyboardFocusHere();
            const bool enter = ImGui::InputText("##name", &text_input_, ImGuiInputTextFlags_EnterReturnsTrue);
            if (ImGui::Button(TR("Create")) || enter) {
                Report(library_.CreateFolder(bl::FromUtf8(selected_folder_), text_input_));
                ImGui::CloseCurrentPopup();
            }
            ImGui::SameLine();
            if (ImGui::Button(TR("Cancel"))) ImGui::CloseCurrentPopup();
            ImGui::EndPopup();
        }

        if (ImGui::BeginPopupModal("##addbuild", nullptr, ImGuiWindowFlags_AlwaysAutoResize)) {
            ImGui::TextUnformatted(TR("Add build"));
            ImGui::SetNextItemWidth(320 * sdk::Scale());
            ImGui::InputTextWithHint("##name", TR("Name"), &text_input_);
            ImGui::SetNextItemWidth(320 * sdk::Scale());
            ImGui::InputTextWithHint("##code", TR("Template code"), &code_input_);
            const bool valid = bl::ParseTemplate(code_input_).has_value();
            if (!code_input_.empty() && !valid) ui::TextSecondary("%s", TR("Not a valid template code"));

            // Folder
            std::string folder_label = TR("All builds");
            if (const auto* f = library_.FindFolder(bl::FromUtf8(add_folder_)); f && f != &library_.Tree()) folder_label = f->name;
            ImGui::SetNextItemWidth(320 * sdk::Scale());
            if (ImGui::BeginCombo("##addfolder", folder_label.c_str())) {
                DrawFolderCombo(library_.Tree(), true, 0);
                ImGui::EndCombo();
            }

            // Tags
            for (size_t i = 0; i < 3; ++i) {
                if (i) ImGui::SameLine();
                const auto label = std::format("{}##af{}", kFlagLabels[i], i);
                if (ui::Chip(label.c_str(), add_flags_ & kFlagBits[i])) add_flags_ ^= kFlagBits[i];
            }
            const char* status_labels[] = {TR("Favorite"), TR("Meta"), TR("Testing")};
            constexpr bl::Status status_bits[] = {bl::kFavorite, bl::kMeta, bl::kTesting};
            for (size_t i = 0; i < 3; ++i) {
                ImGui::SameLine();
                const auto label = std::format("{}##as{}", status_labels[i], i);
                if (ui::Chip(label.c_str(), add_status_ & status_bits[i])) add_status_ ^= status_bits[i];
            }

            ImGui::SetNextItemWidth(320 * sdk::Scale());
            ImGui::InputTextWithHint("##addnote", TR("Note"), &add_note_);

            ImGui::BeginDisabled(!valid || text_input_.empty());
            if (ImGui::Button(TR("Add"))) {
                const auto folder = bl::FromUtf8(add_folder_);
                auto r = library_.AddBuild(folder, text_input_, code_input_);
                if (r.ok && (add_flags_ || add_status_ || !add_note_.empty())) {
                    r = library_.SetInfo(folder, bl::SanitizeName(text_input_) + ".txt", add_flags_, add_status_, add_note_);
                }
                Report(r);
                ImGui::CloseCurrentPopup();
            }
            ImGui::EndDisabled();
            ImGui::SameLine();
            if (ImGui::Button(TR("Cancel"))) ImGui::CloseCurrentPopup();
            ImGui::EndPopup();
        }

        if (ImGui::BeginPopupModal("##rename", nullptr, ImGuiWindowFlags_AlwaysAutoResize)) {
            ImGui::TextUnformatted(TR("Rename build"));
            ImGui::SetNextItemWidth(280 * sdk::Scale());
            if (focus_frames_ > 0) ImGui::SetKeyboardFocusHere();
            const bool enter = ImGui::InputText("##name", &text_input_, ImGuiInputTextFlags_EnterReturnsTrue);
            if (ImGui::Button(TR("Rename")) || enter) {
                Report(library_.RenameBuild(bl::FromUtf8(selected_dir_), selected_file_, text_input_));
                ClearSelection();  // the file may have got a "(2)" suffix
                ImGui::CloseCurrentPopup();
            }
            ImGui::SameLine();
            if (ImGui::Button(TR("Cancel"))) ImGui::CloseCurrentPopup();
            ImGui::EndPopup();
        }

        if (ImGui::BeginPopupModal("##delete", nullptr, ImGuiWindowFlags_AlwaysAutoResize)) {
            const auto targets = Targets();
            if (targets.size() > 1) ImGui::Text(TR("Move %d builds to the recycle bin?"), static_cast<int>(targets.size()));
            else ImGui::Text(TR("Move \"%s\" to the recycle bin?"), selected_file_.c_str());
            if (ImGui::Button(TR("Delete"))) {
                for (const auto& t : targets) Report(library_.DeleteBuild(t.dir, t.file));
                ClearSelection();
                ImGui::CloseCurrentPopup();
            }
            ImGui::SameLine();
            if (ImGui::Button(TR("Cancel"))) ImGui::CloseCurrentPopup();
            ImGui::EndPopup();
        }

        if (ImGui::BeginPopupModal("##overwrite", nullptr, ImGuiWindowFlags_AlwaysAutoResize)) {
            ImGui::TextUnformatted(TRF("Save the current build into the template '{}'?", overwrite_name_).c_str());
            ImGui::TextUnformatted(TR("The existing template code will be replaced."));
            if (ImGui::Button(TR("Overwrite"))) {
                Report(library_.OverwriteBuild(bl::FromUtf8(selected_dir_), selected_file_, overwrite_code_));
                ImGui::CloseCurrentPopup();
            }
            ImGui::SameLine();
            if (ImGui::Button(TR("Cancel"))) ImGui::CloseCurrentPopup();
            ImGui::EndPopup();
        }

        if (ImGui::BeginPopupModal("##renamefolder", nullptr, ImGuiWindowFlags_AlwaysAutoResize)) {
            ImGui::TextUnformatted(TR("Rename folder"));
            ImGui::SetNextItemWidth(280 * sdk::Scale());
            if (focus_frames_ > 0) ImGui::SetKeyboardFocusHere();
            const bool enter = ImGui::InputText("##name", &text_input_, ImGuiInputTextFlags_EnterReturnsTrue);
            if (ImGui::Button(TR("Rename")) || enter) {
                Report(library_.RenameFolder(bl::FromUtf8(folder_target_), text_input_));
                selected_folder_ = bl::ToUtf8(library_.Root());
                ClearSelection();
                ImGui::CloseCurrentPopup();
            }
            ImGui::SameLine();
            if (ImGui::Button(TR("Cancel"))) ImGui::CloseCurrentPopup();
            ImGui::EndPopup();
        }

        if (ImGui::BeginPopupModal("##deletefolder", nullptr, ImGuiWindowFlags_AlwaysAutoResize)) {
            const auto name = bl::FromUtf8(folder_target_).filename();
            ImGui::Text(TR("Move folder \"%s\" with all its builds to the recycle bin?"), bl::ToUtf8(name).c_str());
            if (ImGui::Button(TR("Delete"))) {
                Report(library_.DeleteFolder(bl::FromUtf8(folder_target_)));
                selected_folder_ = bl::ToUtf8(library_.Root());
                ClearSelection();
                ImGui::CloseCurrentPopup();
            }
            ImGui::SameLine();
            if (ImGui::Button(TR("Cancel"))) ImGui::CloseCurrentPopup();
            ImGui::EndPopup();
        }

        if (focus_frames_ > 0) --focus_frames_;
    }

    bl::Library library_;
    bool was_visible_ = false;
    float min_height_ = 300.0f;
    bool show_randomizer_ = false;
    TeamEdit team_;
    bool team_focus_ = false;
    HeroEdit hero_;
    bool hero_focus_ = false;
    std::unordered_map<uint32_t, std::string> hero_names_;
    Randomizer randomizer_;
    std::string selected_folder_;
    std::string selected_dir_;
    std::string selected_file_;
    std::string folder_target_;
    std::set<Key> multi_;
    int anchor_ = -1;
    std::string text_input_;
    std::string code_input_;
    std::string note_;
    std::string note_for_;
    std::string nick_;
    std::string nick_for_;
    std::string overwrite_code_;
    std::string overwrite_name_;
    std::string add_folder_;
    std::string add_note_;
    uint8_t add_flags_ = 0;
    uint8_t add_status_ = 0;
    Popup open_popup_ = Popup::None;
    int focus_frames_ = 0;
    std::function<void()> pending_;
    std::unordered_map<uint32_t, std::string> skill_names_;
};

}

sdk::IModule* CreateBuildLibrary()
{
    return new BuildLibrary();
}

}
