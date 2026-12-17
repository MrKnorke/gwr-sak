#pragma once

// Game-independent part of the Build Library module: reads the skill template folder of
// the game (Documents\Guild Wars\Templates\Skills) and keeps extra info per build
// (PvE/PvP/Hero flags, favorite/meta/testing, note) in one "_gwr_meta.json" per folder.
// The build files themselves stay exactly as the game writes them (<name>.txt holding
// the template code).
//
// Professions are numbered like GW::Constants::Profession: 0 none, 1 Warrior ... 10 Dervish.

#include <array>
#include <cstdint>
#include <filesystem>
#include <functional>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace gwr::build_library {

inline constexpr const char* kMetaFileName = "_gwr_meta.json";

enum Flag : uint8_t { kPvE = 1, kPvP = 2, kHero = 4 };
enum Status : uint8_t { kFavorite = 1, kMeta = 2, kTesting = 4 };

struct TemplateHeader {
    int primary = 0;
    int secondary = 0;
};

// Reads type, version and professions from the start of a skill template code
// (no game needed). Empty when it is no skill template.
std::optional<TemplateHeader> ParseTemplateHeader(std::string_view code);

struct Template {
    int primary = 0;
    int secondary = 0;
    std::array<uint32_t, 8> skills{};  // 0 = empty slot
    std::vector<std::pair<int, int>> attributes;  // attribute id, rank
};

// Full decode of a skill template code without the game (header, attributes skipped, 8 skills).
std::optional<Template> ParseTemplate(std::string_view code);

struct Build {
    std::string name;  // file name without ".txt"
    std::string file;  // file name with ".txt"
    std::string code;
    int primary = 0;
    int secondary = 0;
    bool valid = false;  // code is a skill template
    std::array<uint32_t, 8> skills{};
    std::vector<std::pair<int, int>> attributes;  // attribute id, rank
    uint8_t flags = 0;
    uint8_t status = 0;
    std::string note;
    std::string hero_nickname;  // set as the hero's nickname when the build is loaded to a hero
};

// A team build: several named template codes saved together in one "<name>.gwrteam" file.
struct TeamMember {
    std::string name;
    std::string code;
    std::vector<std::string> pcons;  // pcons (ids of the Pcons module) switched on when this build is loaded
};

struct TeamBuild {
    std::string name;  // file name without ".gwrteam"
    std::string file;  // file name with ".gwrteam"
    bool numbered = true;  // members are numbered when posted and shown
    std::vector<TeamMember> members;
};

inline constexpr const char* kTeamExtension = ".gwrteam";

// A hero team: up to 7 heroes with their template code and behaviour, saved as "<name>.gwrhero".
inline constexpr const char* kHeroTeamExtension = ".gwrhero";
inline constexpr size_t kMaxHeroTeamMembers = 7;

struct HeroMember {
    uint32_t hero_id = 1;
    std::string code;  // may be empty: hero is added without a template
    int behavior = 1;  // 0 fight, 1 guard, 2 avoid combat
    std::string nickname;  // set as the hero's nickname when the team is loaded (empty = leave)
};

struct HeroTeam {
    std::string name;  // file name without ".gwrhero"
    std::string file;  // file name with ".gwrhero"
    int mode = 0;      // 0 keep, 1 normal, 2 hard
    std::vector<HeroMember> members;
};

struct Folder {
    std::string name;
    std::filesystem::path path;
    std::vector<Folder> folders;
    std::vector<Build> builds;
    std::vector<TeamBuild> teams;
    std::vector<HeroTeam> hero_teams;
};

enum Kind : uint8_t { kKindBuild = 1, kKindTeam = 2, kKindHeroTeam = 4 };

// What the filter bar selects. Within a group any choice matches, all groups must match.
struct Filter {
    uint32_t main_mask = 0;    // bit per profession 1..10, 0 = any
    uint32_t second_mask = 0;  // bit per profession 0..10 (bit 0: no secondary), 0 = any
    uint8_t flags = 0;         // Flag bits, 0 = any
    uint8_t status = 0;        // Status bits, 0 = any
    std::string text;          // part of the build name or of one of its skill names (case-insensitive)
    uint8_t kinds = kKindBuild | kKindTeam | kKindHeroTeam;  // which entries are shown; a view, not a filter (Active() ignores it)

    [[nodiscard]] bool Active() const { return main_mask || second_mask || flags || status || !text.empty(); }
};

// Lowercase skill name for an ID (empty when unknown); lets the text filter find skills.
using SkillNames = std::function<std::string_view(uint32_t)>;
// Lowercase hero name for a hero ID; lets the text filter find hero teams by their heroes.
using HeroNames = std::function<std::string_view(uint32_t)>;

bool Matches(const Build& build, const Filter& filter, const SkillNames& skill_names = {});
// Team builds have no tags: they match when no tag filter is set and the profession and text
// filters match the name or at least one member.
bool MatchesTeam(const TeamBuild& team, const Filter& filter, const SkillNames& skill_names = {});
// Hero teams have no tags either; profession and text filters match the team name, the hero
// names or the members' builds.
bool MatchesHeroTeam(const HeroTeam& team, const Filter& filter, const SkillNames& skill_names = {}, const HeroNames& hero_names = {});
// Builds matching the filter in this folder and everything below it.
int CountMatches(const Folder& folder, const Filter& filter, const SkillNames& skill_names = {}, const HeroNames& hero_names = {});
int CountBuilds(const Folder& folder);

// Chooses one hero per build (by its primary profession) for a hero team. A hero whose primary
// profession equals the build's gets it first; builds left over take the next free hero.
// `taken` heroes are never chosen, `candidates` is the preference order. 0 = no hero left.
using HeroPrimary = std::function<int(uint32_t)>;
std::vector<uint32_t> AssignHeroes(const std::vector<int>& primaries, const std::vector<uint32_t>& taken,
                                   const std::vector<uint32_t>& candidates, const HeroPrimary& hero_primary);

struct Result {
    bool ok = true;
    std::string error;
};

// Characters Windows does not allow in file names are replaced; empty if nothing is left.
std::string SanitizeName(std::string_view name);
// Root itself or below it (after normalizing "..").
bool IsInside(const std::filesystem::path& root, const std::filesystem::path& path);

std::filesystem::path FromUtf8(std::string_view text);
std::string ToUtf8(const std::filesystem::path& path);

class Library {
public:
    // Removes a file; the module swaps in the recycle bin.
    using Remover = std::function<bool(const std::filesystem::path&)>;

    void SetRemover(Remover remover) { remover_ = std::move(remover); }

    // Reads the whole tree below `root` (builds, meta files). Missing root gives an empty tree.
    void Scan(const std::filesystem::path& root);

    [[nodiscard]] const std::filesystem::path& Root() const { return root_; }
    [[nodiscard]] const Folder& Tree() const { return tree_; }
    [[nodiscard]] Folder* FindFolder(const std::filesystem::path& path);
    [[nodiscard]] const Folder* FindFolder(const std::filesystem::path& path) const;

    Result CreateFolder(const std::filesystem::path& parent, std::string_view name);
    Result AddBuild(const std::filesystem::path& folder, std::string_view name, std::string_view code);
    // Replaces the code of an existing build file; tags and note are kept.
    Result OverwriteBuild(const std::filesystem::path& folder, const std::string& file, std::string_view code);
    // `hero_nickname` nullopt keeps the stored one.
    Result SetInfo(const std::filesystem::path& folder, const std::string& file, uint8_t flags, uint8_t status, const std::string& note,
                   const std::optional<std::string>& hero_nickname = std::nullopt);
    Result RenameBuild(const std::filesystem::path& folder, const std::string& file, std::string_view new_name);
    Result MoveBuild(const std::filesystem::path& folder, const std::string& file, const std::filesystem::path& target_folder);
    // Writes a team build. `old_file` empty = new file; otherwise that file is replaced (renamed when the name changed).
    Result SaveTeam(const std::filesystem::path& folder, const std::string& old_file, const TeamBuild& team);
    // Writes a hero team (like SaveTeam). Needs 1 to 7 members.
    Result SaveHeroTeam(const std::filesystem::path& folder, const std::string& old_file, const HeroTeam& team);
    // Deletes a build, team build or hero team file.
    Result DeleteBuild(const std::filesystem::path& folder, const std::string& file);
    // Moves a folder with everything in it below another folder (not into itself).
    Result MoveFolder(const std::filesystem::path& folder, const std::filesystem::path& target_folder);
    Result RenameFolder(const std::filesystem::path& folder, std::string_view new_name);
    // Removes a folder with everything in it (recycle bin via the remover).
    Result DeleteFolder(const std::filesystem::path& folder);

private:
    Result Rescan();
    std::filesystem::path root_;
    Folder tree_;
    Remover remover_;
};

}
