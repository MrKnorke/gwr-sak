#pragma once

#include <map>
#include <string>
#include <string_view>
#include <vector>

#include <imgui.h>

// Autocomplete for chat commands in a text field: "/" alone lists the five most popular
// commands, every further letter narrows the list to the (at most five) most popular ones
// starting with what was typed. Tab or a click takes a suggestion, Up/Down pick one, Enter
// takes the picked one.
//
//   chat_suggest::BeforeInput(state);
//   ImGui::InputText("##x", ..., flags | chat_suggest::kFlags, chat_suggest::Callback, &state);
//   chat_suggest::Draw(state, command_mode);
namespace gwr::core::chat_suggest {

struct State {
    // Filled by the input callback / Draw, keep the object alive across frames (one per field).
    std::string live;                    // text of the field while it is being edited
    std::vector<std::string> items;      // replacements of the shown suggestions
    int selected = -1;                   // highlighted row, -1 = none picked with the arrows yet
    bool hovered = false;                // mouse over the list last frame
    bool shown = false;
    std::string pending;                 // replacement to write into the field
    bool apply = false;
    bool refocus = false;
    std::string last_query;
};

inline constexpr ImGuiInputTextFlags kFlags =
    ImGuiInputTextFlags_CallbackAlways | ImGuiInputTextFlags_CallbackHistory | ImGuiInputTextFlags_CallbackCompletion;

int Callback(ImGuiInputTextCallbackData* data);  // UserData = State*

// Call right before the InputText: gives the field its focus back after a click on a suggestion.
void BeforeInput(State& state);

// Call right after the InputText. `command_mode`: the field holds a command without its slash
// (hotkey channel "Command"), otherwise suggestions only show while the text starts with "/".
void Draw(State& state, bool command_mode = false);

// Enter was pressed in the field: true if it took the highlighted suggestion instead (then do
// not send the text).
bool AcceptOnEnter(State& state);

// Usage counts that rank the commands (command -> times sent), may be null.
void SetUsage(const std::map<std::string, int>* usage);

// The usage key of a sent line ("/flag clear" -> "flag clear", "/deposit 50" -> "deposit"),
// empty if it is no known command.
std::string UsageKey(std::string_view line);

}
