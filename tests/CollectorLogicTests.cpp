// Collectors on the world map and Minimap: lookup by the NPC's name and their descriptions.
#include <CollectorLogic.h>

#include <catch2/catch_test_macros.hpp>

#include <cstdint>

#include <GWCA/Constants/Maps.h>

#include <string>

using namespace gwr;
using namespace gwr::collectors;
using GW::Constants::MapID;

TEST_CASE("Collectors: found by name, on their map first", "[collectors]")
{
    const auto* innis = Find("Innis the White", static_cast<uint32_t>(MapID::Old_Ascalon));
    REQUIRE(innis);
    CHECK(innis->map == MapID::Old_Ascalon);
    CHECK(innis->kinds == (world_map_data::kGeneralCollector | world_map_data::kArmorCollector));
    CHECK(innis->has_spot);
    // Seen on another map: still the collector.
    CHECK(Find("Innis the White", 0) == innis);
    CHECK(Find("Ascalon Guard", 0) == nullptr);
    CHECK(Find("", 0) == nullptr);
}

TEST_CASE("Collectors: wiki disambiguation is not part of the game name", "[collectors]")
{
    CHECK(GameName("Smuggler (monk)") == "Smuggler");
    CHECK(GameName("Innis the White") == "Innis the White");
    const auto* smuggler = Find("Smuggler", static_cast<uint32_t>(MapID::Command_Post));
    REQUIRE(smuggler);
    CHECK(smuggler->map == MapID::Command_Post);
}

TEST_CASE("Collectors: kinds and descriptions", "[collectors]")
{
    const auto* innis = Find("Innis the White", 0);
    REQUIRE(innis);
    CHECK(Shown(*innis, true, false));
    CHECK(Shown(*innis, false, true));
    CHECK_FALSE(Shown(*innis, false, false));
    CHECK(std::string(KindName(*innis)) == "Collector and armor collector");
    const auto text = Describe(*innis);
    CHECK(text.find("Collects: 4 Singed Gargoyle Skulls") != std::string::npos);
    CHECK(text.find("Armor: Hands (N Me)") != std::string::npos);
    CHECK(text.find("Fire Staff, Diessa Icon") != std::string::npos);

    const auto* sadira = Find("Sadira Powell", 0);
    REQUIRE(sadira);
    CHECK(std::string(KindName(*sadira)) == "Armor collector");
    CHECK_FALSE(sadira->has_spot);
    CHECK(KindColor(*sadira) != KindColor(*Find("Calissa Sedgwick", 0)));
}

TEST_CASE("Collectors: the collected trophy's wiki page", "[collectors]")
{
    CHECK(CollectedItem("5 Skale Fins") == "Skale Fin");
    CHECK(CollectedItem("3 Skale Teeth") == "Skale Tooth");
    CHECK(CollectedItem("5 Patches of Simian Fur") == "Patch of Simian Fur");
    CHECK(CollectedItem("7 Blobs of Ooze") == "Blob of Ooze");
    CHECK(CollectedItem("3 Forgotten Trinket Boxes") == "Forgotten Trinket Box");
    CHECK(CollectedItem("50 Diessa Chalices") == "Diessa Chalice");
    CHECK(CollectedItem("3 Stolen Supplies") == "Stolen Supplies");
    CHECK(CollectedItem("3 Augmented Flesh") == "Augmented Flesh");
    CHECK(CollectedItem("2 Guardian Moss") == "Guardian Moss");
    CHECK(CollectedItem("5 Truffles") == "Truffle");
    CHECK(CollectedItem("1 Monastery Credit") == "Monastery Credit");
    CHECK(CollectedItem("") == "");
}
