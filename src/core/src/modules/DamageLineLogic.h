#pragma once

#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

// Chat lines the Damage module posts (/dmg, Ctrl+click, the Post button). Game independent so it can be unit tested.
namespace gwr::damage_line {

// Guild Wars cuts chat messages after this many characters.
inline constexpr size_t kMaxChat = 120;

struct Options {
    bool dps = false;
    bool prevented = false;           // post prevented damage
    bool prevented_in_healing = false; // healing includes prevented damage ("add to healing")
    bool condi = false;
    bool hex = false;
    bool split = true; // damage as direct / degen, healing as direct / regen
};

struct Values {
    uint64_t damage = 0;    // incl. degen
    uint64_t degen = 0;     // damage through health degeneration
    uint64_t extra = 0;     // companion damage not added to the owner
    uint64_t healing = 0;   // incl. regen, without prevented damage
    uint64_t regen = 0;     // healing through health regeneration
    uint64_t prevented = 0; // damage kept off allies
    uint32_t condi_removed = 0;
    uint32_t hex_removed = 0;
};

// "<total> (direct <total - part> / <label> <part>)", or just the total when there is no part to split off.
std::string Split(uint64_t total, uint64_t part, const char* label);

// One party member: "#1 ~ 34.5% ~ Me/Mo Name 12345 (direct 10000 / degen 2345) ~ heal ...". Lines longer than
// `max_len` continue on the next line, prefixed with the rank.
std::vector<std::string> Member(int rank, double percent, const std::string& prof, const std::string& name, const Values& v,
                                float combat_s, const Options& o, size_t max_len = kMaxChat);

// The party total: "Total ~ 50000 (direct 42000 / degen 8000) ~ 310/s ~ heal ...".
std::vector<std::string> Total(const Values& v, float combat_s, const Options& o, size_t max_len = kMaxChat);

}
