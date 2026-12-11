#pragma once

#include <cstdint>
#include <string>
#include <string_view>

// Decodes Guild Wars' encoded strings (names of skills, maps, NPCs, items) through the
// game's own decoder. Results are cached; the first call starts decoding and returns an
// empty string until the game delivers the text (usually within a frame or two).
namespace gwr::core::game_text {

inline constexpr int kGameLanguage = -1;
inline constexpr int kEnglish = 0;

const std::string& Decode(std::wstring_view encoded, int language = kGameLanguage);
// Like Decode, but keeps the game's markup (<c=@ItemEnhance>...</c>, <br>, newlines), e.g.
// for item descriptions drawn with the game's colours.
const std::string& DecodeMarkup(std::wstring_view encoded, int language = kGameLanguage);
const std::string& DecodeId(uint32_t string_id, int language = kGameLanguage);

const std::string& SkillName(uint32_t skill_id, int language = kGameLanguage);
const std::string& MapName(uint32_t map_id, int language = kGameLanguage);
const std::string& AgentName(uint32_t agent_id, int language = kGameLanguage);

// Initials of the skill name ("Protective Bond" -> "PB"), used where GWToolbox draws icons.
std::string SkillAbbreviation(uint32_t skill_id);

// Decodes still in flight; the core waits for zero before unloading.
int Pending();

}
