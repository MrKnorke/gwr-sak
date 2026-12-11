#include <DungeonFinderLogic.h>

#include <catch2/catch_test_macros.hpp>

using namespace gwr::dungeonfinder;

TEST_CASE("FormatPost fills the default template")
{
    CHECK(FormatPost(kDefaultTemplate, "Bogroot Growths [HM]", "Gadd's Encampment", "Europe English 1") ==
          "LFG Bogroot Growths [HM] - meet in Gadd's Encampment (Europe English 1), PM me for an invite!");
}

TEST_CASE("FormatPost drops empty parentheses and extra spaces")
{
    CHECK(FormatPost(kDefaultTemplate, "Ooze Pit", "Longeye's Ledge", "") == "LFG Ooze Pit - meet in Longeye's Ledge, PM me for an invite!");
    CHECK(FormatPost("  LFG   {activity}  ", "Ooze Pit", "", "") == "LFG Ooze Pit");
    CHECK(FormatPost("{activity} {activity}", "A", "", "") == "A A");
}

TEST_CASE("FormatPost cuts long lines at a word boundary")
{
    const std::string activity(70, 'x');
    const auto post = FormatPost(kDefaultTemplate, activity, "Some Rather Long Outpost Name", "Europe English 1");
    CHECK(post.size() <= kMaxChatLength);
    CHECK(post.starts_with("LFG " + activity));
    CHECK(post.back() != ' ');
    CHECK(FormatPost(std::string(200, 'y'), "", "", "").size() == kMaxChatLength);
}

TEST_CASE("DistrictLabel names region, language and number")
{
    CHECK(DistrictLabel(2, 0, 1) == "Europe English 1");
    CHECK(DistrictLabel(2, 3, 2) == "Europe German 2");
    CHECK(DistrictLabel(0, 0, 3) == "America 3");
    CHECK(DistrictLabel(-2, 0, 1) == "International 1");
    CHECK(DistrictLabel(4, 8, 0) == "Japan");
    CHECK(DistrictLabel(99, 0, 5) == "district 5");
}
