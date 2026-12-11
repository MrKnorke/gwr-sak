#pragma once

// One hook on IDirect3DDevice9::SetTexture shared by everything that looks at (or swaps) the
// textures the game draws with: the Texture Recorder and the built-in texture mods. A callback may
// replace the texture that is about to be set.

#include "TexmodHash.h"

#include <d3d9.h>

#include <functional>
#include <string>
#include <vector>

namespace gwr::texhook {

using Callback = std::function<void(IDirect3DBaseTexture9*& texture)>;

// Adds a callback (called on the render thread for every SetTexture). Installs the hook when it is
// the first one. False when the Direct3D 9 device is not there yet or the hook failed: try again later.
bool Subscribe(const void* owner, Callback callback);
// Removes the owner's callback; the last one removes the hook.
void Unsubscribe(const void* owner);

// --- Reading a texture the way texture mods hash it ---

texmod::Format FromD3D(D3DFORMAT f);
std::string D3DFormatName(D3DFORMAT f);
// Why a texture cannot be hashed, or empty when it can (lockable and in a known format).
std::string Unhashable(const D3DSURFACE_DESC& desc);
// Packed top mip level of a lockable texture; empty when it cannot be read.
std::vector<uint8_t> ReadLevel0(IDirect3DTexture9* tex, D3DSURFACE_DESC& desc, texmod::Format& format);

}
