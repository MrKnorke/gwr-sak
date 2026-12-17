#include <gwr/Catalog.h>
#include <gwr/Json.h>
#include <gwr/Profile.h>

#include <catch2/catch_test_macros.hpp>

#include <Windows.h>

#include <algorithm>
#include <filesystem>

namespace fs = std::filesystem;

namespace {
fs::path TempDir(std::string_view name)
{
    auto dir = fs::temp_directory_path() / L"gwr-tests" / name / std::to_wstring(GetCurrentProcessId());
    fs::remove_all(dir);
    fs::create_directories(dir);
    return dir;
}
}

TEST_CASE("built-in catalog has unique ids and tiles have text")
{
    const auto& modules = gwr::BuiltinModules();
    REQUIRE(modules.size() >= 5);
    for (const auto& m : modules) {
        CHECK_FALSE(m.name.empty());
        CHECK_FALSE(m.description.empty());
        CHECK(std::ranges::count(modules, m.id, &gwr::ModuleInfo::id) == 1);
    }
}

TEST_CASE("search matches name, tags and category, ignoring case")
{
    const auto& modules = gwr::BuiltinModules();
    const auto clock = std::ranges::find(modules, "clock", &gwr::ModuleInfo::id);
    REQUIRE(clock != modules.end());
    CHECK(gwr::MatchesSearch(*clock, "CLO"));
    CHECK(gwr::MatchesSearch(*clock, "uhr"));
    CHECK(gwr::MatchesSearch(*clock, "window"));
    CHECK(gwr::MatchesSearch(*clock, "alarm"));
    CHECK(gwr::MatchesSearch(*clock, ""));
    CHECK_FALSE(gwr::MatchesSearch(*clock, "healpad"));
}

TEST_CASE("plugins are discovered from plugin.json")
{
    const auto dir = TempDir("catalog");
    fs::create_directories(dir / L"sample");
    REQUIRE(gwr::json::WriteTextFileAtomic(dir / L"sample" / L"plugin.json",
        R"({"id":"sample","name":"Sample","dll":"gwr_sample.dll","category":"tool","tags":["demo"],"gameplay":true,"extra":1})"));
    fs::create_directories(dir / L"broken");
    REQUIRE(gwr::json::WriteTextFileAtomic(dir / L"broken" / L"plugin.json", R"({"name":"no id"})"));

    const auto scan = gwr::LoadCatalog(dir);
    const auto it = std::ranges::find(scan.modules, "sample", &gwr::ModuleInfo::id);
    REQUIRE(it != scan.modules.end());
    CHECK_FALSE(it->builtin);
    CHECK(it->gameplay);
    CHECK(it->category == gwr::Category::Tool);
    CHECK(it->dll == dir / L"sample" / L"gwr_sample.dll");
    CHECK(scan.errors.size() == 1);
}

TEST_CASE("profile round-trips and keeps defaults for missing keys")
{
    const auto dir = TempDir("profile");
    gwr::Profile p;
    p.bar_hotkey = "Alt+F11";
    p.modules["clock"] = gwr::ModuleState{.enabled = true, .visible = true, .in_bar = false};
    p.settings_filter = "widgets";
    p.launcher.window = gwr::WindowPlacement{.x = -1200, .y = 40, .width = 1300, .height = 800, .maximized = true};
    REQUIRE(gwr::SaveProfile(dir / L"profile.json", p));

    gwr::Profile loaded;
    REQUIRE(gwr::LoadProfile(dir / L"profile.json", loaded));
    CHECK(loaded.bar_hotkey == "Alt+F11");
    CHECK(loaded.settings_filter == "widgets");
    CHECK(loaded.launcher.window.x == -1200);
    CHECK(loaded.launcher.window.height == 800);
    CHECK(loaded.launcher.window.maximized);
    CHECK(loaded.modules.at("clock").enabled);
    CHECK_FALSE(loaded.modules.at("clock").in_bar);

    REQUIRE(gwr::json::WriteTextFileAtomic(dir / L"old.json", R"({"schema":1,"unknown":true})"));
    gwr::Profile old;
    REQUIRE(gwr::LoadProfile(dir / L"old.json", old));
    CHECK(old.bar_hotkey == "Strg+F12");
    CHECK(old.settings_filter == "all");
    CHECK(old.launcher.window.width == 0);
}

TEST_CASE("bar shows enabled modules grouped by category, then by name")
{
    const auto& catalog = gwr::BuiltinModules();
    gwr::Profile p;
    for (const auto& m : catalog) p.StateFor(m).enabled = false;
    for (const char* id : {"chat_commands", "market", "notes", "easy_quest", "clock", "instance_timer"}) p.modules[id].enabled = true;
    p.modules["instance_timer"].in_bar = false;

    const auto bar = p.BarModules(catalog);
    REQUIRE(bar.size() == 5);
    CHECK(bar[0]->id == "clock");          // Window "Clock"
    CHECK(bar[1]->id == "easy_quest");     // Window "easyQuest": case-insensitive, before "Market"
    CHECK(bar[2]->id == "market");         // Window: "Market" before "Market"
    CHECK(bar[3]->id == "notes");          // Window
    CHECK(bar[4]->id == "chat_commands");  // Tool
}

TEST_CASE("profile with extra Guild Wars paths and game plugins loads")
{
    const auto dir = std::filesystem::temp_directory_path() / L"gwr_profile_extra";
    std::filesystem::create_directories(dir);
    REQUIRE(gwr::json::WriteTextFileAtomic(dir / L"p.json",
        "{\n   \"schema\": 1,\n   \"launcher\": {\n      \"extra_gw_paths\": [\n         \"D:\\\\GUILD WARS Multi\\\\Gw.exe\"\n      ],\n"
        "      \"game_plugins\": [ {\"file\": \"a.zip\"}, {\"file\": \"b.dll\"} ]\n   }\n}"));
    gwr::Profile p;
    REQUIRE(gwr::LoadProfile(dir / L"p.json", p));
    REQUIRE(p.launcher.extra_gw_paths.size() == 1);
    CHECK(p.launcher.extra_gw_paths[0] == "D:\\GUILD WARS Multi\\Gw.exe");
    CHECK(p.launcher.game_plugins.size() == 2);
}

TEST_CASE("the real settings profile loads")
{
    const char* appdata = std::getenv("LOCALAPPDATA");
    if (!appdata) return;
    const std::filesystem::path f = std::filesystem::path(appdata) / L"GWR-SAK" / L"profile.json";
    if (!std::filesystem::exists(f)) return;
    gwr::Profile p;
    std::string err;
    CHECK(gwr::LoadProfile(f, p, &err));
}
