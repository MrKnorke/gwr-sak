// Template parsing, filters and the file handling of the Build Library module.
#include <BuildLibraryLogic.h>

#include <catch2/catch_test_macros.hpp>

#include <fstream>

using namespace gwr::build_library;
namespace fs = std::filesystem;

namespace {

// Paragon/Warrior template from the game's template manager.
constexpr const char* kParagonCode = "OQGkUhlpZhyEPB8WM48WNGQYP2ZN";

struct TempDir {
    fs::path path = fs::temp_directory_path() / "gwr_build_library_test";
    TempDir()
    {
        fs::remove_all(path);
        fs::create_directories(path);
    }
    ~TempDir() { fs::remove_all(path); }
};

}

TEST_CASE("Template header gives primary and secondary profession")
{
    const auto header = ParseTemplateHeader(kParagonCode);
    REQUIRE(header);
    CHECK(header->primary == 9);
    CHECK(header->secondary == 1);
    CHECK_FALSE(ParseTemplateHeader("not a code!"));
    CHECK_FALSE(ParseTemplateHeader(""));
}

TEST_CASE("Full template decode reads eight skills")
{
    const auto t = ParseTemplate(kParagonCode);
    REQUIRE(t);
    CHECK(t->primary == 9);
    CHECK(t->secondary == 1);
    int filled = 0;
    for (const auto id : t->skills) filled += id != 0 ? 1 : 0;
    CHECK(filled > 0);
}

TEST_CASE("Filter groups: any inside a group, all across groups")
{
    Build b;
    b.name = "Para Player";
    b.valid = true;
    b.primary = 9;
    b.secondary = 1;
    b.flags = kPvE | kHero;
    b.status = kMeta;

    Filter f;
    CHECK(Matches(b, f));
    f.main_mask = (1u << 9) | (1u << 3);
    CHECK(Matches(b, f));
    f.second_mask = 1u << 2;
    CHECK_FALSE(Matches(b, f));
    f.second_mask |= 1u << 1;
    CHECK(Matches(b, f));
    f.flags = kPvP;
    CHECK_FALSE(Matches(b, f));
    f.flags = kPvP | kHero;
    CHECK(Matches(b, f));
    f.status = kTesting;
    CHECK_FALSE(Matches(b, f));
}

TEST_CASE("Text filter searches the name and the skills of the build")
{
    Build b;
    b.name = "4m Para";
    b.valid = true;
    b.skills = {7, 0, 0, 0, 0, 0, 0, 0};
    const SkillNames names = [](uint32_t id) -> std::string_view { return id == 7 ? "make haste" : ""; };

    Filter f;
    f.text = "PARA";
    CHECK(Matches(b, f, names));
    f.text = "haste";
    CHECK(Matches(b, f, names));
    CHECK_FALSE(Matches(b, f));  // without names only the build name counts
    f.text = "para haste";
    CHECK(Matches(b, f, names));
    f.text = "para fire";
    CHECK_FALSE(Matches(b, f, names));
}

TEST_CASE("Library scans folders, keeps info in the meta file and moves it with the build")
{
    TempDir dir;
    fs::create_directories(dir.path / "Paragon");
    fs::create_directories(dir.path / FromUtf8("M\xC3\xB6nch"));
    {
        std::ofstream(dir.path / "Paragon" / "4m Para.txt") << kParagonCode;
        std::ofstream(dir.path / "Paragon" / "broken.txt") << "xyz";
    }

    Library lib;
    lib.Scan(dir.path);
    const auto para = dir.path / "Paragon";
    REQUIRE(lib.FindFolder(para));
    CHECK(lib.FindFolder(para)->builds.size() == 2);
    CHECK(CountBuilds(lib.Tree()) == 2);

    REQUIRE(lib.SetInfo(para, "4m Para.txt", kPvE | kHero, kFavorite, "note").ok);
    CHECK(fs::exists(para / kMetaFileName));
    {
        const auto& b = lib.FindFolder(para)->builds[0].file == "4m Para.txt" ? lib.FindFolder(para)->builds[0] : lib.FindFolder(para)->builds[1];
        CHECK(b.flags == (kPvE | kHero));
        CHECK(b.status == kFavorite);
        CHECK(b.note == "note");
        CHECK(b.primary == 9);
    }

    const auto monk = dir.path / FromUtf8("M\xC3\xB6nch");
    REQUIRE(lib.MoveBuild(para, "4m Para.txt", monk).ok);
    CHECK(fs::exists(monk / "4m Para.txt"));
    CHECK(fs::exists(monk / kMetaFileName));
    CHECK(lib.FindFolder(monk)->builds.at(0).flags == (kPvE | kHero));

    REQUIRE(lib.RenameBuild(monk, "4m Para.txt", "Renamed").ok);
    CHECK(lib.FindFolder(monk)->builds.at(0).name == "Renamed");
    CHECK(lib.FindFolder(monk)->builds.at(0).status == kFavorite);

    REQUIRE(lib.SetInfo(monk, "Renamed.txt", 0, 0, "").ok);
    CHECK_FALSE(fs::exists(monk / kMetaFileName));
}

TEST_CASE("Library finds a build again after it was renamed outside of the tool")
{
    TempDir dir;
    std::ofstream(dir.path / "a.txt") << kParagonCode;
    Library lib;
    lib.Scan(dir.path);
    REQUIRE(lib.SetInfo(dir.path, "a.txt", kPvP, kMeta, "").ok);
    fs::rename(dir.path / "a.txt", dir.path / "b.txt");
    lib.Scan(dir.path);
    REQUIRE(lib.Tree().builds.size() == 1);
    CHECK(lib.Tree().builds[0].flags == kPvP);
    CHECK(lib.Tree().builds[0].status == kMeta);
}

TEST_CASE("Names are sanitized and paths stay inside the template folder")
{
    CHECK(SanitizeName("a/b:c") == "a_b_c");
    CHECK(SanitizeName("  ..  ").empty());
    CHECK(SanitizeName(kMetaFileName).empty());

    TempDir dir;
    Library lib;
    lib.Scan(dir.path);
    CHECK_FALSE(lib.CreateFolder(dir.path, "").ok);
    CHECK(lib.CreateFolder(dir.path, "New").ok);
    CHECK_FALSE(lib.CreateFolder(dir.path, "New").ok);
    CHECK_FALSE(lib.AddBuild(dir.path / "New", "x", "not a code").ok);
    CHECK(lib.AddBuild(dir.path / "New", "x", kParagonCode).ok);
    CHECK_FALSE(lib.AddBuild(dir.path / ".." , "evil", kParagonCode).ok);
    CHECK_FALSE(IsInside(dir.path, dir.path / ".." / "other"));
    CHECK(IsInside(dir.path, dir.path / "New" / "x.txt"));
}

TEST_CASE("Hero teams are saved next to the builds and found again")
{
    TempDir dir;
    Library lib;
    lib.Scan(dir.path);
    HeroTeam team;
    team.name = "Mein Team";
    team.mode = 2;
    team.members = {{6, kParagonCode, 0}, {2, "", 2}};
    REQUIRE(lib.SaveHeroTeam(dir.path, "", team).ok);
    REQUIRE(lib.Tree().hero_teams.size() == 1);
    const auto& saved = lib.Tree().hero_teams[0];
    CHECK(saved.file == "Mein Team.gwrhero");
    CHECK(saved.mode == 2);
    REQUIRE(saved.members.size() == 2);
    CHECK(saved.members[0].hero_id == 6);
    CHECK(saved.members[0].code == kParagonCode);
    CHECK(saved.members[1].behavior == 2);
    CHECK(CountBuilds(lib.Tree()) == 1);

    // Renaming the team renames the file; a hero team needs 1 to 7 heroes.
    team.name = "Anders";
    REQUIRE(lib.SaveHeroTeam(dir.path, saved.file, team).ok);
    REQUIRE(lib.Tree().hero_teams.size() == 1);
    CHECK(lib.Tree().hero_teams[0].file == "Anders.gwrhero");
    HeroTeam none = team;
    none.members.clear();
    CHECK_FALSE(lib.SaveHeroTeam(dir.path, "Anders.gwrhero", none).ok);
    HeroTeam many = team;
    many.members.assign(8, HeroMember{});
    CHECK_FALSE(lib.SaveHeroTeam(dir.path, "Anders.gwrhero", many).ok);

    REQUIRE(lib.DeleteBuild(dir.path, "Anders.gwrhero").ok);
    CHECK(lib.Tree().hero_teams.empty());
}

TEST_CASE("Hero teams follow the kind and profession filters and the hero names")
{
    HeroTeam team;
    team.name = "Heiler";
    team.members = {{3, kParagonCode, 1}};
    const HeroNames names = [](uint32_t id) -> std::string_view { return id == 3 ? "tahlkora" : "?"; };

    Filter f;
    CHECK(MatchesHeroTeam(team, f, {}, names));
    f.kinds = kKindBuild | kKindTeam;
    CHECK_FALSE(MatchesHeroTeam(team, f, {}, names));
    f.kinds = kKindHeroTeam;
    f.text = "tahlk";
    CHECK(MatchesHeroTeam(team, f, {}, names));
    f.text = "koss";
    CHECK_FALSE(MatchesHeroTeam(team, f, {}, names));
    f.text.clear();
    f.main_mask = 1u << 9;  // Paragon
    CHECK(MatchesHeroTeam(team, f, {}, names));
    f.main_mask = 1u << 1;  // Warrior
    CHECK_FALSE(MatchesHeroTeam(team, f, {}, names));
    f.main_mask = 0;
    f.flags = kPvE;  // tags do not exist on hero teams
    CHECK_FALSE(MatchesHeroTeam(team, f, {}, names));
}

TEST_CASE("Heroes are assigned by primary profession, the rest take free heroes")
{
    // hero 1 Mesmer(5), 2 Warrior(1), 3 Monk(3), 4 Warrior(1)
    const HeroPrimary primary = [](uint32_t id) { return id == 1 ? 5 : id == 2 ? 1 : id == 3 ? 3 : id == 4 ? 1 : 0; };
    const std::vector<uint32_t> candidates = {1, 2, 3, 4};

    // Necromancer first: nobody matches, but it must not take the Monk the Monk build needs.
    auto r = AssignHeroes({4, 3, 1, 1}, {}, candidates, primary);
    CHECK(r[1] == 3);
    CHECK(r[2] == 2);
    CHECK(r[3] == 4);
    CHECK(r[0] == 1);

    // Heroes already in the team are skipped; with no hero left the result is 0.
    r = AssignHeroes({1, 1}, {2}, {2, 4}, primary);
    CHECK(r[0] == 4);
    CHECK(r[1] == 0);

    // Without profession info heroes are simply taken in order.
    r = AssignHeroes({9, 9}, {}, candidates, {});
    CHECK(r[0] == 1);
    CHECK(r[1] == 2);
}

TEST_CASE("Profession filter finds team builds in the team view")
{
    TeamBuild team;
    team.name = "T";
    team.members = {{"a", kParagonCode}};
    Filter f;
    f.kinds = kKindTeam;  // the view only shows team builds
    f.main_mask = 1u << 9;
    CHECK(MatchesTeam(team, f));
    f.main_mask = 1u << 1;
    CHECK_FALSE(MatchesTeam(team, f));
}

TEST_CASE("Team build members keep their pcons in the file")
{
    TempDir dir;
    Library lib;
    lib.Scan(dir.path);
    TeamBuild team;
    team.name = "Mit Pcons";
    team.members = {{"a", kParagonCode, {"cons", "grail"}}, {"b", kParagonCode, {}}};
    REQUIRE(lib.SaveTeam(dir.path, "", team).ok);
    const auto& saved = lib.Tree().teams.at(0);
    REQUIRE(saved.members.size() == 2);
    CHECK(saved.members[0].pcons == std::vector<std::string>{"cons", "grail"});
    CHECK(saved.members[1].pcons.empty());
}
