#pragma once

#include <imgui.h>

#include <string_view>

namespace gwr::ui {

// Vector line icons drawn with ImDrawList (24x24 design grid, stroke ~1.8),
// crisp at any DPI and without an icon font. Unknown names draw a puzzle piece.
//
// Names: clock, timer, heart, ruler, stopwatch, notes, info, puzzle, heal, gear,
// search, close, pin, power, eye, eye-off, lock, unlock, grid, play, pause, stop,
// plus, minus, inject, folder, refresh, check, star, bar, alert, user, user-plus, user-minus,
// ban, arrow-left, send, chat, save, trash.
void DrawIcon(ImDrawList* draw, std::string_view name, ImVec2 center, float size, ImU32 color, float stroke = 0.0f);

// Icon as an inline ImGui item of the given size.
void Icon(std::string_view name, float size, ImU32 color);

}
