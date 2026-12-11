#include "EnemyArmor.h"

#include <algorithm>
#include <cctype>
#include <charconv>

namespace gwr::enemy_armor {

namespace {

constexpr const char* kDamageTypes[] = {"Blunt", "Piercing", "Slashing", "Cold", "Earth", "Fire", "Lightning", "Dark", "Holy"};
constexpr size_t kFirstRatingColumn = 5;

std::string Lower(std::string_view s)
{
    std::string out(s);
    std::ranges::transform(out, out.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
    return out;
}

// One CSV line into fields; "..." quoting with "" for a quote.
std::vector<std::string> SplitLine(std::string_view line)
{
    std::vector<std::string> fields(1);
    bool quoted = false;
    for (size_t i = 0; i < line.size(); ++i) {
        const char c = line[i];
        if (quoted) {
            if (c == '"' && i + 1 < line.size() && line[i + 1] == '"') fields.back() += '"', ++i;
            else if (c == '"') quoted = false;
            else fields.back() += c;
        }
        else if (c == '"') quoted = true;
        else if (c == ',') fields.emplace_back();
        else if (c != '\r') fields.back() += c;
    }
    return fields;
}

}

Table Table::Parse(std::string_view csv)
{
    Table table;
    bool header = true;
    while (!csv.empty()) {
        const size_t nl = csv.find('\n');
        const std::string_view line = csv.substr(0, nl);
        csv = nl == std::string_view::npos ? std::string_view{} : csv.substr(nl + 1);
        if (header) {
            header = false;
            continue;
        }
        if (line.empty()) continue;
        const auto f = SplitLine(line);
        if (f.size() < kFirstRatingColumn || f[0].empty()) continue;
        const auto [it, fresh] = table.entries_.try_emplace(Lower(f[0]));
        if (!fresh) continue;  // later variants of the same page
        Entry& e = it->second;
        e.name = f[0];
        e.type = f[1];
        for (size_t i = 0; i < std::size(kDamageTypes) && kFirstRatingColumn + i < f.size(); ++i) {
            const std::string& cell = f[kFirstRatingColumn + i];
            int n = 0;
            if (!cell.empty() && std::from_chars(cell.data(), cell.data() + cell.size(), n).ec == std::errc()) e.ratings.emplace_back(kDamageTypes[i], n);
        }
    }
    return table;
}

const Entry* Table::Find(std::string_view name) const
{
    const auto it = entries_.find(Lower(name));
    return it == entries_.end() ? nullptr : &it->second;
}

const Table& Embedded()
{
    static const Table table = [] {
        static const char* const kChunks[] = {
#include "EnemyArmorData.inc"
        };
        std::string csv;
        for (const char* chunk : kChunks) csv += chunk;
        return Table::Parse(csv);
    }();
    return table;
}

std::vector<wiki::Weakness> WeaknessesOf(const Table& table, std::string_view name)
{
    const Entry* e = table.Find(name);
    return e ? wiki::Weaknesses(e->ratings, e->type) : std::vector<wiki::Weakness>{};
}

}
