#include <WikiParse.h>

#include <catch2/catch_test_macros.hpp>

namespace {
constexpr std::string_view kPage = R"(
<table class="npc infobox">
<tr><th>Campaign</th><td><a href="/wiki/Prophecies" title="Prophecies">Prophecies</a></td></tr>
<tr><th>Profession</th><td>Elementalist&nbsp;(boss)</td></tr>
<tr><th>Level(s)</th><td>
  24 </td></tr>
</table>
<h2><span class="mw-headline" id="Skills">Skills</span></h2>
<ul><li><a href="/wiki/Fireball" title="Fireball"><img title="File:Fireball.jpg"/></a> <a href="/wiki/Fireball" title="Fireball">Fireball</a></li>
<li><a href="/wiki/Meteor_Shower" title="Meteor Shower">Meteor Shower</a> (<a href="/wiki/Elite" title="Elite">elite</a>)</li></ul>
<h2><span class="mw-headline" id="Armor_ratings">Armor ratings</span></h2>
<table><tr><td><a title="Fire damage">Fire</a></td><td>60 (+40)</td><td><a title="Cold damage">Cold</a></td><td>60</td></tr></table>
<h2><span class="mw-headline" id="Items_dropped">Items dropped</span></h2>
<ul><li><a href="/wiki/Gold" title="Gold &amp; coins">Gold</a></li><li><a title="Category:Drops">x</a></li>
<li><a href="/wiki/Fenrir%27s_Bastion" title="Fenrir's Bastion">Fenrir&#39;s Bastion</a> (<a href="/wiki/Unique" title="Unique">unique</a>)</li></ul>
<h2><span class="mw-headline" id="Notes">Notes</span></h2>
<ul><li>Casts <b>Meteor Shower</b> often.</li><li>  Resurrects   allies. </li></ul>
<h2><span class="mw-headline" id="Trivia">Trivia</span></h2>
)";
}

TEST_CASE("wiki page: infobox rows become key/value pairs")
{
    const auto page = gwr::wiki::Parse(kPage);
    REQUIRE(page.infobox.size() == 3);
    CHECK(page.infobox[0] == std::pair<std::string, std::string>{"Campaign", "Prophecies"});
    CHECK(page.infobox[1].second == "Elementalist (boss)");
    CHECK(page.infobox[2] == std::pair<std::string, std::string>{"Level(s)", "24"});
}

TEST_CASE("wiki page: sections, links, list items and armor")
{
    const auto page = gwr::wiki::Parse(kPage);
    using gwr::wiki::Entry;
    CHECK(page.skills_used == std::vector<Entry>{{"Fireball", ""}, {"Meteor Shower", "(elite)"}});
    CHECK(page.items_dropped == std::vector<Entry>{{"Gold & coins", ""}, {"Fenrir's Bastion", "(unique)"}});
    CHECK(page.notes == std::vector<std::string>{"Casts Meteor Shower often.", "Resurrects allies."});
    REQUIRE(page.armor.size() == 2);
    CHECK(page.armor[0] == std::pair<std::string, std::string>{"Fire damage", "60 (+40)"});
    CHECK(page.skills_offered.empty());
    CHECK_FALSE(page.Empty());
}

TEST_CASE("wiki page: sections without a list fall back to plain links")
{
    const auto entries = gwr::wiki::ListEntries(R"(<p><a title="Gash">Gash</a> and <a title="Sever Artery">Sever Artery</a></p>)");
    CHECK(entries == std::vector<gwr::wiki::Entry>{{"Gash", ""}, {"Sever Artery", ""}});
}

TEST_CASE("wiki item page: collectors with location, what they collect and their rewards")
{
    constexpr std::string_view page_html = R"html(
<link rel="stylesheet" href="/load.php?modules=ext.infobox">
<table class="item-infobox">
<tr valign="top"><th><a href="/wiki/Merchant" title="Merchant">Value</a></th><td>3 <a href="/wiki/Currency" title="Gold"><img alt="Gold"></a></td></tr>
<tr valign="top"><th><span><a href="/wiki/Collector" title="Collector">Collector(s)</a></span></th>
<td><a href="/wiki/Louise_Haup" title="Louise Haup">Louise Haup</a><br><a href="/wiki/Wain_Hughes" title="Wain Hughes">Wain Hughes</a></td></tr>
<tr valign="top"><th><span><a title="Common crafting material">Common salvage</a></span></th><td>1 <a href="/wiki/Wood_Plank" title="Wood Plank">Wood Plank</a></td></tr>
</table>
<div class="mw-heading mw-heading2"><h2 id="Collectors">Collectors</h2><span class="mw-editsection"><a title="Edit section: Collectors">edit</a></span></div>
<div class="mw-heading mw-heading4"><h4 id="Louise_Haup"><a href="/wiki/Louise_Haup" title="Louise Haup">Louise Haup</a></h4><span><a title="Edit section: Louise Haup">edit</a></span></div>
<p><b>Location:</b> <a href="/wiki/Piken_Square" title="Piken Square">Piken Square</a> (northeast corner)<br>
<b>Collecting:</b> 3 <a class="mw-selflink selflink">Charr Carvings</a>
</p>
<table class="sortable"><thead><tr><th>Item</th><th>Stats</th></tr></thead><tbody>
<tr><td><a href="/wiki/Cane_(Illusion)" title="Cane (Illusion)">Cane</a></td><td>Chaos Dmg</td></tr>
<tr><td><a href="/wiki/Grim_Cesta_(gauntlet)" title="Grim Cesta (gauntlet)">Grim Cesta</a></td><td>Energy +6</td></tr>
</tbody></table>
<div class="mw-heading mw-heading4"><h4 id="Wain_Hughes"><a href="/wiki/Wain_Hughes" title="Wain Hughes">Wain Hughes</a></h4></div>
<p><b>Location:</b> <a title="Diessa Lowlands">Diessa Lowlands</a><br><b>Collecting:</b> 3 Charr Carvings</p>
<div class="mw-heading mw-heading2"><h2 id="Notes">Notes</h2></div>
)html";
    const auto page = gwr::wiki::Parse(page_html);
    REQUIRE(page.infobox.size() == 3);
    CHECK(page.infobox[0] == std::pair<std::string, std::string>{"Value", "3"});
    CHECK(page.infobox[2] == std::pair<std::string, std::string>{"Common salvage", "1 Wood Plank"});
    REQUIRE(page.collectors.size() == 2);
    const gwr::wiki::Table rewards{{"Item", "Stats"},
                                   {{{"Cane", "Cane (Illusion)"}, {"Chaos Dmg", ""}}, {{"Grim Cesta", "Grim Cesta (gauntlet)"}, {"Energy +6", ""}}}};
    CHECK(page.collectors[0] == gwr::wiki::Collector{"Louise Haup", "Piken Square (northeast corner)", "3 Charr Carvings", rewards});
    CHECK(page.collectors[1] == gwr::wiki::Collector{"Wain Hughes", "Diessa Lowlands", "3 Charr Carvings", {}});
}

TEST_CASE("wiki table: header row, gold prices, rowspans and picture-only columns")
{
    const auto table = gwr::wiki::ParseTable(R"html(<p>before</p>
<table cellpadding="3"><tbody><tr>
<th>Icon</th><th>Item</th><th>Requirement</th><th>Value
</th></tr>
<tr><td><a href="/wiki/File:Machete.png"><img></a></td><td><a href="/wiki/Machete" title="Machete">Machete</a></td>
<td rowspan="2">5 <a title="Swordsmanship">Swordsmanship</a></td><td>20 <a href="/wiki/Currency" title="Gold"><img alt="Gold"></a>
</td></tr>
<tr><td><img></td><td><a title="Bag">Bag</a></td><td>Can&#39;t be sold</td></tr>
</tbody></table><table><tr><td>other</td></tr></table>)html");
    CHECK(table.columns == std::vector<std::string>{"Item", "Requirement", "Value"});
    REQUIRE(table.rows.size() == 2);
    CHECK(table.rows[0][0] == gwr::wiki::Cell{"Machete", "Machete"});
    CHECK(table.rows[0][2].text == "20g");
    CHECK(table.rows[1][1].text == "5 Swordsmanship");
    CHECK(table.rows[1][2].text == "Can't be sold");
    CHECK(table.ItemColumn() == 0);
}

TEST_CASE("wiki item page: collectors listed by place, or only named in the infobox")
{
    const auto listed = gwr::wiki::Collectors(R"(
<ul><li><a title="The Battle Isles">The Battle Isles</a>
<ul><li><a title="Great Temple of Balthazar">Great Temple of Balthazar</a>
<ul><li><a title="Tesla">Tesla</a> (Copper)</li>
<li><a title="Pokhe">Pokhe</a> (Silver)</li></ul></li></ul></li>
<li><a title="Embark Beach">Embark Beach</a><ul><li><a title="Jessica">Jessica</a></li></ul></li></ul>)");
    CHECK(listed == std::vector<gwr::wiki::Collector>{{"Tesla", "Great Temple of Balthazar", "(Copper)", {}},
                                                       {"Pokhe", "Great Temple of Balthazar", "(Silver)", {}},
                                                       {"Jessica", "Embark Beach", "", {}}});

    const auto page = gwr::wiki::Parse(R"(<table class="item-infobox"><tr><th>Collector(s)</th><td><a title="Gorobei">Gorobei</a></td></tr></table>)");
    CHECK(page.collectors == std::vector<gwr::wiki::Collector>{{"Gorobei", "", "", {}}});
}

TEST_CASE("wiki page: missing sections are empty")
{
    CHECK(gwr::wiki::Parse("<html>nothing here</html>").Empty());
    CHECK(gwr::wiki::Section("<h2><span id=\"Notes\">N</span></h2>text", "Notes") == "text");
}

namespace {
// The Fanged Iboga page's infobox (the real markup) and its armor table: 32 against everything.
constexpr std::string_view kIbogaPage = R"html(
<table class="npc infobox"><tbody>
<tr><th colspan="2">Fanged Iboga </th></tr>
<tr valign="top"> <th><a href="/wiki/Affiliation" title="Affiliation">Affiliation</a> </th> <td><a href="/wiki/Istan" title="Istan">Istan wildlife</a> </td></tr>
<tr valign="top"> <th><a href="/wiki/Creature_type" title="Creature type">Type</a> </th> <td><a href="/wiki/Plant" title="Plant">Plant</a> </td></tr>
<tr valign="top"> <th><a href="/wiki/Level" title="Level">Level(s)</a> </th> <td>1 (22)<br>6 (23)<br>10 (24) </td></tr>
</tbody></table>
<h2><span class="mw-headline" id="Armor_ratings">Armor ratings</span></h2>
<table><tr>
<td><a title="Blunt damage">x</a></td><td>32</td><td><a title="Piercing damage">x</a></td><td>32</td><td><a title="Slashing damage">x</a></td><td>32</td><td><a title="Cold damage">x</a></td><td>32</td></tr><tr>
<td><a title="Earth damage">x</a></td><td>32</td><td><a title="Fire damage">x</a></td><td>32</td><td><a title="Lightning damage">x</a></td><td>32</td></tr></table>
<h2><span class="mw-headline" id="Notes">Notes</span></h2>
)html";
}

TEST_CASE("weaknesses: Fanged Iboga is a plant, so Fire and Slashing show up")
{
    const auto page = gwr::wiki::Parse(kIbogaPage);
    REQUIRE(page.armor.size() == 7);
    using W = gwr::wiki::Weakness;
    CHECK(gwr::wiki::Weaknesses(page) == std::vector<W>{{"Fire", true, false}, {"Slashing", true, false}});
}

TEST_CASE("weaknesses: lowest armor types, ties, equal ratings and creature types")
{
    using W = gwr::wiki::Weakness;
    gwr::wiki::Page page;
    page.armor = {{"Blunt damage", "60"}, {"Piercing damage", "80 (+20)"}, {"Slashing damage", "60"}, {"Cold damage", "-20"}};
    CHECK(gwr::wiki::Weaknesses(page) == std::vector<W>{{"Cold", false, false}});
    page.armor = {{"Blunt damage", "40"}, {"Fire damage", "60"}, {"Cold damage", "40"}};
    CHECK(gwr::wiki::Weaknesses(page) == std::vector<W>{{"Blunt", false, false}, {"Cold", false, false}});
    page.armor = {{"Blunt damage", "40"}, {"Fire damage", "40"}};
    CHECK(gwr::wiki::Weaknesses(page).empty());

    // Skeleton: -20 against blunt from the table, Holy x2 from the type; a plant already weak to Fire doesn't list it twice.
    page.armor = {{"Blunt damage", "40"}, {"Piercing damage", "60"}};
    page.infobox = {{"Type", "Skeleton"}};
    CHECK(gwr::wiki::Weaknesses(page) == std::vector<W>{{"Blunt", false, false}, {"Holy", false, true}});
    page.armor = {{"Fire damage", "20"}, {"Cold damage", "40"}};
    page.infobox = {{"Type", "Plant"}};
    CHECK(gwr::wiki::Weaknesses(page) == std::vector<W>{{"Fire", false, false}, {"Slashing", true, false}});
    CHECK(gwr::wiki::Weaknesses({}).empty());
}

TEST_CASE("wiki page: walkthrough with sub-sections, notes boxes and nested lists")
{
    constexpr std::string_view kMission = R"(
<div class="mw-heading mw-heading2"><h2 id="Walkthrough">Walkthrough</h2><span class="mw-editsection"><span class="mw-editsection-bracket">[</span><a href="/x" title="Edit section: Walkthrough">edit</a><span class="mw-editsection-bracket">]</span></span></div>
<p>Keep <a href="/wiki/Rurik" title="Rurik">Rurik</a> alive (he uses <a title="Defensive Stance">Defensive Stance</a>).
</p><p><small></small></p>
<div style="margin: 1em;"><strong class="hiddenlinks"><span typeof="mw:File"><a href="/wiki/File:Bug.png"><img alt="Bug" src="/b.png" /></a></span> <a href="/wiki/Bug" title="Bug">Bug</a>.</strong>Rurik can get stuck.</div>
<div class="mw-heading mw-heading3"><h3 id="Bonus">Bonus</h3><span class="mw-editsection">[<a>edit</a>]</span></div>
<p>Talk to <a title="Breena Stavinson">Breena Stavinson</a> &amp; follow the Charr.</p>
<dl><dt>Defend the gates</dt></dl>
<ul><li><i>Pro:</i> safe.<ul><li>Really.</li></ul></li>
<li>Second</li></ul>
<table><tr><td>left out</td></tr></table>
<div class="mw-heading mw-heading2"><h2 id="NPCs">NPCs</h2></div>
)";
    using gwr::wiki::TextBlock;
    using K = TextBlock::Kind;
    const auto page = gwr::wiki::Parse(kMission);
    CHECK(page.walkthrough == std::vector<TextBlock>{
                                  {K::Text, 0, "Keep Rurik alive (he uses Defensive Stance)."},
                                  {K::Text, 0, "Bug. Rurik can get stuck."},
                                  {K::Heading, 3, "Bonus"},
                                  {K::Text, 0, "Talk to Breena Stavinson & follow the Charr."},
                                  {K::Heading, 5, "Defend the gates"},
                                  {K::Bullet, 0, "Pro: safe."},
                                  {K::Bullet, 1, "Really."},
                                  {K::Bullet, 0, "Second"},
                              });
}
