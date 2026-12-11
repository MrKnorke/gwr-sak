#pragma once

#include <imgui.h>

#include <cstdint>
#include <string>

// Skill icons from Gw.dat (see GwDat.h), shared by the modules that show skills. Render thread only.
namespace gwr::core::skill_icons {

// The skill's icon, or 0 while it is loading or when it cannot be read.
ImTextureID Icon(uint32_t skill_id);

// Draws the skill into [a, b]: its icon, or until that is available a tile in profession colour
// with the skill's abbreviation (font size = tile height * font_scale).
void Draw(ImDrawList* draw, uint32_t skill_id, ImVec2 a, ImVec2 b, float font_scale = 0.42f);

// Skill id for an English skill name as the wiki writes it, 0 if unknown. The index fills over a
// few frames while the game decodes the names; player versions win over monster/PvP copies.
uint32_t IdByEnglishName(const std::string& name);

}
