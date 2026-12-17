// Enemy list: kinds of foes and one spawn mark per kind and radar radius.
#include <EnemyLogic.h>

#include <catch2/catch_test_macros.hpp>

using namespace gwr::enemy_list;

namespace {
struct Mark {
    std::string name;
    uint32_t map_id = 0;
    float x = 0, y = 0;
    uint32_t level = 0;
};
}  // namespace

TEST_CASE("EnemyList: variants of a creature share one kind", "[enemylist]")
{
    CHECK(FamilyOf("Charr Prowler", "Charr") == "Charr");
    CHECK(FamilyOf("Charr Shaman", "Charr") == "Charr");
    CHECK(FamilyOf("Bandit", "Human") == "Bandit");  // humans are not one kind
    CHECK(FamilyOf("Unknown Thing", "") == "Unknown Thing");
}

TEST_CASE("EnemyList: one mark per kind within the radar radius", "[enemylist]")
{
    std::vector<Mark> marks{{"Charr", 1, 0, 0, 2}};
    CHECK(HasMarkNear(marks, 1, "Charr", 4900, 0));
    CHECK_FALSE(HasMarkNear(marks, 1, "Charr", 5100, 0));
    CHECK_FALSE(HasMarkNear(marks, 2, "Charr", 0, 0));  // other area
    CHECK_FALSE(HasMarkNear(marks, 1, "Skale", 0, 0));  // other kind
}

TEST_CASE("EnemyList: old per-name marks collapse to kinds", "[enemylist]")
{
    std::vector<Mark> marks{
        {"Charr Prowler", 1, 0, 0, 2},   {"Charr Shaman", 1, 800, 0, 3}, {"Charr Seeker", 1, 9000, 0, 3},
        {"Skale", 1, 100, 0, 1},         {"Charr Prowler", 2, 0, 0, 2},
    };
    const auto dropped = Collapse(marks, [](const std::string& n) { return n.starts_with("Charr") ? std::string("Charr") : n; });
    CHECK(dropped == 1);
    REQUIRE(marks.size() == 4);
    CHECK(marks[0].name == "Charr");
    CHECK(marks[1].name == "Charr");  // the far one
    CHECK(marks[1].x == 9000);
    CHECK(marks[2].name == "Skale");
    CHECK(marks[3].map_id == 2);
}
