#include <EnemyArmor.h>

#include <catch2/catch_test_macros.hpp>

using gwr::wiki::Weakness;

TEST_CASE("enemy armor csv: rows, first variant wins, case-insensitive lookup")
{
    const auto table = gwr::enemy_armor::Table::Parse(
        "name,type,profession,level,variant,blunt,piercing,slashing,cold,earth,fire,lightning,dark,holy\n"
        "Bone Fiend,Skeleton,Necromancer,20,0,20,60,40,40,40,40,40,,\n"
        "Bone Fiend,Skeleton,Necromancer,24,1,30,70,50,50,50,50,50,,\n"
        "\"Quoted, Name\",Plant,,,0,,,,,,,,,\n");
    REQUIRE(table.Size() == 2);
    const auto* fiend = table.Find("bone FIEND");
    REQUIRE(fiend);
    CHECK(fiend->type == "Skeleton");
    REQUIRE(fiend->ratings.size() == 7);
    CHECK(fiend->ratings[0] == std::pair<std::string, int>{"Blunt", 20});
    CHECK(table.Find("Nobody") == nullptr);
    CHECK(gwr::enemy_armor::WeaknessesOf(table, "Bone Fiend") == std::vector<Weakness>{{"Blunt", false, false}, {"Holy", false, true}});
    // No ratings, only a type: the type's rules apply.
    CHECK(gwr::enemy_armor::WeaknessesOf(table, "Quoted, Name") == std::vector<Weakness>{{"Fire", true, false}, {"Slashing", true, false}});
    CHECK(gwr::enemy_armor::WeaknessesOf(table, "Nobody").empty());
}

TEST_CASE("enemy armor: the embedded wiki table knows the Fanged Iboga")
{
    const auto& table = gwr::enemy_armor::Embedded();
    CHECK(table.Size() > 500);
    const auto* iboga = table.Find("Fanged Iboga");
    REQUIRE(iboga);
    CHECK(iboga->type == "Plant");
    CHECK(gwr::enemy_armor::WeaknessesOf(table, "Fanged Iboga") == std::vector<Weakness>{{"Fire", true, false}, {"Slashing", true, false}});
}
