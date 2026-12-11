#pragma once

#include <gwr/KeyNames.h>

#include <string>

namespace gwr::healpad {

// Presses a key combination with SendInput (scan codes, like a real German keyboard):
// all keys down in order, then up in reverse. Guild Wars must be the foreground window,
// which it is right after a click on the grid.
bool SendKeys(const keys::Result& combo, std::string* error = nullptr);

}
