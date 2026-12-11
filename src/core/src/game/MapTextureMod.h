#pragma once

// The Realm of Torment world map texture mod (formerly the "Realm_of_Torment_New_Map.tpf" game
// plugin, loaded through gMod): swaps the two world map tiles the game draws for the redrawn ones
// embedded in the DLL. The swap happens in the SetTexture hook, so switching it off is immediate.

namespace gwr::map_texmod {

// Starts or stops swapping. Needs the Direct3D 9 device: when it is not there yet this returns
// false while `on` and should be called again later.
bool SetEnabled(bool on);
// Releases the hook and the replacement textures (module shutdown).
void Shutdown();

}
