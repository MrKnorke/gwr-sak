#pragma once

#include <imgui.h>

#include <array>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>

// Build display as in the build library tooltip: profession, attributes and the 8 skills as
// tiles (icon above, name below). Draws straight into a draw list, so chat bubbles can use it.
// Render thread only.
namespace gwr::core::build_card {

struct Card {
    std::string classes;     // "E" or "W/Mo"
    std::string attributes;  // "Fire Magic 12, Energy Storage 12"
    std::array<uint32_t, 8> skills{};
    std::string code;   // the template code it was decoded from
    std::string title;  // name of the build link (may be empty)
};

// Decodes a skill template code; empty when it is no skill template.
std::optional<Card> FromCode(std::string_view code);

// Height of the card for the given width; `scale` is the UI scale.
float Height(const Card& card, ImFont* font, float font_size, float scale, float width);

// Draws the card with its top left corner at `pos`.
void Draw(ImDrawList* draw, ImVec2 pos, const Card& card, ImFont* font, float font_size, float scale, float width, ImU32 text_color);

}
