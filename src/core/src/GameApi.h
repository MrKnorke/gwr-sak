#pragma once

#include <Windows.h>

#include <cstdint>
#include <string>

// The few GWCA queries the core itself needs, so only this file and the modules
// include GWCA headers.
namespace gwr::core::game {

HWND WindowHandle();
bool IsMapReady();      // a map is loaded and we are not on a loading screen
bool IsPreGame();       // login screen / character select: no character logged in yet
bool IsPvP();
bool GameplayAllowed();  // IsMapReady() && !IsPvP()
bool InPreSearing();     // IsMapReady() and the current map is in the pre-Searing region
uint32_t MapId();
bool ShouldDrawOverlay();  // false while the game UI is hidden (Ctrl+Shift+H) or in cinematics
bool IsWorldMapShowing();  // the game's world map (M) covers the screen
std::string StatusText();  // short text for the settings window footer

}
