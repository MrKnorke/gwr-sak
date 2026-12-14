#pragma once

#include <string>
#include <utility>
#include <vector>

// What other built-in modules (Builds, Hotkeys) may ask the Pcons module, if it is loaded.
namespace gwr::core::pcons_api {

bool Available();
bool MasterEnabled();
void SetMasterEnabled(bool enabled);
void SetActive(const std::string& id, bool active);
bool IsActive(const std::string& id);
// (id, short name) of every consumable, in display order.
std::vector<std::pair<std::string, std::string>> List();

}
