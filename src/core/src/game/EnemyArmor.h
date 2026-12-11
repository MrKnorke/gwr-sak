#pragma once

#include "WikiParse.h"

#include <string>
#include <string_view>
#include <unordered_map>
#include <utility>
#include <vector>

// Armor ratings and creature types of the Guild Wars Wiki's NPCs, read from data/enemy_armor.csv
// (made by tools/crawl_enemy_armor.py, embedded into the DLL at build time).
namespace gwr::enemy_armor {

struct Entry {
    std::string name;  // wiki page title, English
    std::string type;  // creature type ("Plant"), may be empty
    std::vector<std::pair<std::string, int>> ratings;  // {"Blunt", 32}, empty if the wiki lists none
};

class Table {
public:
    // Columns: name,type,profession,level,variant,blunt,piercing,... A page's first row (the lowest
    // variant) is the one kept.
    static Table Parse(std::string_view csv);
    // Case-insensitive; nullptr if the NPC is not in the table.
    [[nodiscard]] const Entry* Find(std::string_view name) const;
    [[nodiscard]] size_t Size() const { return entries_.size(); }

private:
    std::unordered_map<std::string, Entry> entries_;  // key: lower-case name
};

// The table built from the embedded CSV (parsed once).
const Table& Embedded();

// Weaknesses of the NPC with this English name; empty if unknown or it has none.
std::vector<wiki::Weakness> WeaknessesOf(const Table& table, std::string_view name);

}
