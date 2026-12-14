#pragma once

#include <string>
#include <string_view>
#include <utility>
#include <vector>

// Extracts the interesting parts of a Guild Wars Wiki page (what GWToolbox's Target Info
// shows) with plain string scanning: std::regex recurses on large HTML under MSVC.
namespace gwr::wiki {

// One line of a list section: the linked page ("Crippling Slash") and the rest of the
// line ("(elite)", "(unique)", "x2"), empty if there is none.
struct Entry {
    std::string name;
    std::string detail;

    bool operator==(const Entry&) const = default;
};

// One cell of a wiki table: its text ("Istani Cuirass", "30g") and the page its first link
// points to ("Warrior Istani armor"), empty if it has none.
struct Cell {
    std::string text;
    std::string link;

    bool operator==(const Cell&) const = default;
};

// A wiki table as the page shows it: header texts and rows of cells (rowspans repeated into
// every row they cover, columns without any text such as "Icon" dropped).
struct Table {
    std::vector<std::string> columns;
    std::vector<std::vector<Cell>> rows;

    [[nodiscard]] bool Empty() const { return rows.empty(); }
    // The column naming the item ("Item", "Item Name"), else the first one.
    [[nodiscard]] size_t ItemColumn() const;
    bool operator==(const Table&) const = default;
};

// An NPC that takes the item in exchange for something (an item page's "Collectors" section).
struct Collector {
    std::string name;        // NPC page title ("Louise Haup")
    std::string location;    // "Piken Square (northeast corner) (Post-Searing only)", may be empty
    std::string collecting;  // "3 Charr Carvings", or the detail of a list entry ("(Copper)")
    Table rewards;           // what they give in return: Item | Stats | Requirement | Value ...

    bool operator==(const Collector&) const = default;
};

// The first <table> in the html, parsed.
Table ParseTable(std::string_view html);

// A piece of a prose section such as a mission's "Walkthrough", in page order.
struct TextBlock {
    enum class Kind { Heading, Text, Bullet };
    Kind kind = Kind::Text;
    // Heading: 3 for <h3>, 4 for <h4>, 5 for <h5> and the bold <dt> titles.
    // Text and Bullet: how far it is indented (0 = not; 1 = a list inside a list or a <dd>).
    int level = 0;
    std::string text;

    bool operator==(const TextBlock&) const = default;
};

// Headings, paragraphs and list items of a section's html (tables, pictures and edit links left out).
std::vector<TextBlock> TextBlocks(std::string_view section_html);

struct Page {
    std::vector<std::pair<std::string, std::string>> infobox;
    std::vector<Entry> skills_used;
    std::vector<Entry> skills_offered;
    std::vector<Entry> items_dropped;
    std::vector<std::pair<std::string, std::string>> armor;
    std::vector<std::string> notes;
    std::vector<Collector> collectors;
    std::vector<TextBlock> walkthrough;  // a mission's "Walkthrough" section with its sub-sections (Bonus, Hard mode, ...)

    [[nodiscard]] bool Empty() const
    {
        return infobox.empty() && skills_used.empty() && skills_offered.empty() && items_dropped.empty() && armor.empty() && notes.empty() &&
               collectors.empty() && walkthrough.empty();
    }
};

Page Parse(std::string_view html);

// A damage type a foe is weak against: "Fire", "Holy" (English names), and how sure the wiki is.
struct Weakness {
    std::string damage;
    bool uncertain = false;  // only many of the foe's creature type have it
    bool doubled = false;    // the type always takes double damage (Holy against undead)

    bool operator==(const Weakness&) const = default;
};

// The armor types with the lowest rating in the page's armor table (all of them on a tie, none when
// every type is equal), then what the creature type ("Type" row of the infobox) adds: Holy x2 against
// skeletons, zombies, mummies and ghosts; Fire/Slashing for plants, Cold for destroyers (uncertain).
std::vector<Weakness> Weaknesses(const Page& page);
// Same from ready-made ratings ({"Blunt", 60}; English damage type, no " damage") and the creature type.
std::vector<Weakness> Weaknesses(const std::vector<std::pair<std::string, int>>& ratings, std::string_view creature_type);

// The collectors of an item page's "Collectors" section: one heading (<h3>/<h4>) per NPC with
// "Location:", "Collecting:" and a reward table, or a (nested) list of NPC links grouped by place.
std::vector<Collector> Collectors(std::string_view section_html);

std::string StripTags(std::string_view html);
std::string DecodeEntities(std::string text);
// HTML between the headline with this id and the next <h2>, empty if missing.
std::string_view Section(std::string_view html, std::string_view headline_id);
// title="..." of every <a> link, in order, without duplicates and namespace links (File:, Category:).
std::vector<std::string> LinkTitles(std::string_view html);
// Text of every <li> element.
std::vector<std::string> ListItems(std::string_view html);
// Every <li> as its first link plus the remaining text; plain links if the section has no list.
std::vector<Entry> ListEntries(std::string_view html);

}
