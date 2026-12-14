// Build library: browses and manages the skill template folder of the game
// (Documents\Guild Wars\Templates\Skills). Builds stay plain .txt files like the game's own
// template manager writes them; PvE/PvP/Hero flags, favorite/meta/testing and a note are kept
// in one _gwr_meta.json per folder (see BuildLibraryLogic.h).
#include "BuiltinModules.h"
#include "BuildLibraryLogic.h"
#include "game/BuildLoader.h"
#include "game/GameText.h"
#include "game/GameUtil.h"
#include "game/Randomizer.h"
#include "game/SkillIcons.h"
#include "RandomizeLogic.h"

#include <gwr/I18n.h>
#include <gwr/TextUtil.h>
#include <gwr/sdk/ModuleBase.h>
#include <gwr/ui/Theme.h>
#include <gwr/ui/Widgets.h>

#include <GWCA/Constants/Constants.h>
#include <GWCA/GameEntities/Agent.h>
#include <GWCA/GameEntities/Attribute.h>
#include <GWCA/GameEntities/Skill.h>
#include <GWCA/Managers/AgentMgr.h>
#include <GWCA/Managers/MapMgr.h>
#include <GWCA/Managers/PartyMgr.h>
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

class BuildLibrary final : public sdk::ModuleBase<BuildLibrarySettings> {
public:
    BuildLibrary() : ModuleBase("build_library") { library_.SetRemover(MoveToRecycleBin); }

    void __cdecl Update(float) override { randomizer_.Update(); }

    void __cdecl Draw(bool* visible) override
    {
        DrawRandomizer();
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
        ImGui::EndTabBar();
    }

private:
    std::filesystem::path Root() const { return settings_.root.empty() ? DefaultRoot() : bl::FromUtf8(settings_.root); }

    void Rescan()
    {
        library_.Scan(Root());
        if (selected_folder_.empty() || !library_.FindFolder(bl::FromUtf8(selected_folder_))) selected_folder_ = bl::ToUtf8(library_.Root());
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

    bl::Filter MakeFilter() const
    {
        bl::Filter f;
        f.main_mask = settings_.main_mask;
        f.second_mask = settings_.second_mask;
        f.flags = settings_.flags;
        f.status = settings_.status;
        f.text = settings_.search;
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

        place(300 * sdk::Scale());
        if (ui::SearchBox("##search", &settings_.search, TR("Search build name or skill..."), 300 * sdk::Scale())) changed = true;
        place(ImGui::GetFrameHeight() + spacing + ImGui::CalcTextSize(TR("Hide folders without a match")).x);
        ImGui::Checkbox(TR("Hide folders without a match"), &settings_.hide_empty_folders);
        place(ImGui::GetFrameHeight() + spacing + ImGui::CalcTextSize(TR("Show builds of subfolders")).x);
        if (ImGui::Checkbox(TR("Show builds of subfolders"), &settings_.show_subfolder_builds)) changed = true;
        if (MakeFilter().Active()) {
            place(ImGui::CalcTextSize(TR("Clear filters")).x + ImGui::GetStyle().FramePadding.x * 2);
            if (ImGui::SmallButton(TR("Clear filters"))) {
                settings_.search.clear();
                settings_.main_mask = settings_.second_mask = 0;
                settings_.flags = settings_.status = 0;
                changed = true;
            }
        }

        // Narrow window: hide the combo boxes first, then all remaining filter buttons.
        const float width = right - line_start;
        if (width < 420 * sdk::Scale()) {
            if (changed) RequestSave();
            return;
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
        const int matches = active ? bl::CountMatches(folder, filter, names) : bl::CountBuilds(folder);
        if (!root && active && settings_.hide_empty_folders && matches == 0) return;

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
    };

    struct Row {
        const bl::Folder* folder;
        const bl::Build* build;
    };

    static void Collect(const bl::Folder& folder, const bl::Filter& filter, const bl::SkillNames& names, std::vector<Row>& out)
    {
        for (const auto& b : folder.builds) {
            if (bl::Matches(b, filter, names)) out.push_back({&folder, &b});
        }
        for (const auto& f : folder.folders) Collect(f, filter, names, out);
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
            Collect(*folder, filter, Names(), rows);
        }
        else {
            for (const auto& b : folder->builds) rows.push_back({folder, &b});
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
            const auto& [dir, b] = rows[i];
            ImGui::PushID(static_cast<int>(i));
            ImGui::TableNextRow();
            ImGui::TableNextColumn();
            const auto dir_utf8 = bl::ToUtf8(dir->path);
            const bool selected = multi_.contains({dir_utf8, b->file});
            const std::string star = (b->status & bl::kFavorite) ? "* " : "";
            if (ImGui::Selectable((star + b->name + "##row").c_str(), selected, ImGuiSelectableFlags_SpanAllColumns | ImGuiSelectableFlags_AllowDoubleClick)) {
                const auto& io = ImGui::GetIO();
                const Key key{dir_utf8, b->file};
                if (io.KeyShift && anchor_ >= 0 && anchor_ < static_cast<int>(rows.size())) {
                    // Range from the anchor row; with Ctrl it is added to the selection.
                    if (!io.KeyCtrl) multi_.clear();
                    const int lo = std::min(anchor_, static_cast<int>(i)), hi = std::max(anchor_, static_cast<int>(i));
                    for (int k = lo; k <= hi; ++k) multi_.insert({bl::ToUtf8(rows[k].folder->path), rows[k].build->file});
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
            for (const auto& r : rows) multi_.insert({bl::ToUtf8(r.folder->path), r.build->file});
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

    void ShowBuildTooltip(const bl::Build& b) const
    {
        if (!b.valid) {
            ImGui::SetTooltip("%s", TR("Not a valid template code"));
            return;
        }
        const float s = sdk::Scale();
        ImGui::BeginTooltip();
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
        if (!b.note.empty()) {
            ImGui::Separator();
            ImGui::PushTextWrapPos(ImGui::GetCursorPosX() + 4 * tile_w);
            ImGui::TextUnformatted(b.note.c_str());
            ImGui::PopTextWrapPos();
        }
        ImGui::EndTooltip();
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
                for (const uint32_t id : build_loader::SelectableHeroes()) {
                    if (id == 0) continue;
                    if (ImGui::MenuItem(build_loader::HeroName(id))) {
                        // Loading to a hero also gives it the build's nickname.
                        build_loader::LoadTeam({build_loader::Request{id, b.code, -1, b.hero_nickname}}, false, 0);
                    }
                }
                ImGui::EndMenu();
            }
            if (!outpost && ImGui::IsItemHovered()) ImGui::SetTooltip("%s", TR("Heroes can only be changed in an outpost."));
        }
        if (ImGui::MenuItem(TR("Post in party chat"), nullptr, false, std::ranges::any_of(targets, [](const Target& t) { return !t.code.empty(); }))) PostTargets(targets);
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
            if (it == dir->builds.end()) continue;
            out.push_back({dir->path, it->file, it->name, it->code, it->note, it->flags, it->status});
        }
        return out;
    }

    void PostTargets(const std::vector<Target>& targets)
    {
        for (const auto& t : targets) {
            if (t.code.empty()) continue;
            bl::Build b;
            b.name = t.name;
            b.code = t.code;
            game_util::QueueChat('#', ChatCode(b));
        }
    }

    void TagTargets(std::vector<Target> targets, uint8_t flag_bit, uint8_t status_bit, bool set)
    {
        pending_ = [this, targets = std::move(targets), flag_bit, status_bit, set] {
            for (const auto& t : targets) {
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
        ImGui::BeginDisabled(!selected || !selected->valid);
        if (ImGui::Button(TR("Load"))) build_loader::LoadPlayer(selected->code);
        ImGui::EndDisabled();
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
        const float rnd_width = ImGui::CalcTextSize(TR("Randomize")).x + ImGui::GetStyle().FramePadding.x * 2;
        const float rnd_x = ImGui::GetContentRegionAvail().x + ImGui::GetCursorPosX() - rnd_width;
        if (rnd_x > ImGui::GetCursorPosX()) ImGui::SetCursorPosX(rnd_x);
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
