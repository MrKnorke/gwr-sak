#pragma once

#include <imgui.h>

#include <string>
#include <string_view>

namespace gwr::ui {

// Animated on/off switch. Returns true when toggled.
bool ToggleSwitch(const char* id, bool* value, const char* tooltip = nullptr);

// Filter chip with optional count. Returns true when clicked.
bool Chip(const char* label, bool selected, int count = -1);

// Width a Chip with this label/count will take (for manual line wrapping).
float ChipWidth(const char* label, int count = -1);

// Search field with a magnifier and a clear button.
bool SearchBox(const char* id, std::string* text, const char* hint, float width);

// Square icon button; `active` draws it highlighted (e.g. an open widget).
bool IconButton(const char* id, std::string_view icon, float size, const char* tooltip = nullptr, bool active = false,
                ImU32 icon_color = 0);

// Filled gold call-to-action button (optional leading icon).
bool PrimaryButton(const char* label, std::string_view icon = {}, ImVec2 size = ImVec2(0, 0), bool enabled = true);
bool SecondaryButton(const char* label, std::string_view icon = {}, ImVec2 size = ImVec2(0, 0), bool enabled = true);

// Small "GW Wiki" button that opens a wiki page; `id` keeps several of them in one window apart.
inline bool WikiButton(const char* id = "")
{
    const std::string label = std::string("GW Wiki##gwwiki") + id;
    return ImGui::SmallButton(label.c_str());
}

// Small rounded label, e.g. a category.
void Badge(const char* text, ImU32 fg, ImU32 bg);

// Status dot + text.
void StatusDot(ImU32 color, const char* text);

void TextSecondary(const char* fmt, ...) IM_FMTARGS(1);

// Title in the bold font at the given size.
void Heading(const char* text, float size);

void HelpTooltip(const char* text);

// Color picker for a packed ImU32 (with alpha).
bool ColorEdit(const char* label, ImU32* color);

// Checkbox followed by a (?) help tooltip.
bool CheckboxHelp(const char* label, bool* value, const char* help);

// UI language picker (Deutsch / English). Switches the language right away and writes "de" / "en"
// to *code (Profile::language). Returns true when the user picked another language.
bool LanguageCombo(const char* id, std::string* code, float width);
float LanguageComboWidth();

}
