#pragma once

#include <string>
#include <vector>

// What other built-in modules (ActionBar) may ask the Hotkeys module, if it is loaded.
namespace gwr::core::hotkeys_api {

bool Available();
// One line per hotkey, in list order: its label or description.
std::vector<std::string> List();
// Runs hotkey `index` as if its key was pressed (its conditions still apply). `name` is what List()
// returned when the caller stored the reference: if the list changed since, the hotkey is found by name.
bool Run(size_t index, const std::string& name);

}
