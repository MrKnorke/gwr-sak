#pragma once

#include <imgui.h>

#include <cstdint>
#include <vector>

// Reads files out of the client's Gw.dat and turns its images into ImGui textures. Port of
// GWToolbox++ GwDatModule (MIT); the decompression and ATEX decoders in gwdat/ come from
// GuildWarsMapBrowser by Jonathan Bjørn Greve (see gwdat/CREDITS.txt).
//
// The client holds Gw.dat open exclusively, so its own handle is found and mapped read-only.
namespace gwr::core::gw_dat {

// Decompressed contents of a file / stream. Blocks (handle scan, disk reads): never call it on
// the render or game thread.
bool ReadFile(uint32_t file_id, std::vector<uint8_t>& out, uint32_t stream_id = 0);

// File id of a hash-encoded file name as GW stores it (e.g. PropModelInfo::model_file_name).
uint32_t FileHashToFileId(const wchar_t* file_hash);

// Texture of an image in Gw.dat (ATEX/ATTX). Decoded on a worker thread and uploaded the next
// time it is asked for, so this is 0 for the first frames, and stays 0 if the file cannot be read.
// Render thread only.
ImTextureID Texture(uint32_t file_id);

// Inventory icon of an item (GW::Item::model_file_id), loaded like Texture: 0 until it is ready,
// and for the few items whose icon is not an ATEX image (the tile then shows no picture).
ImTextureID ItemIcon(uint32_t model_file_id);

// Stops the worker and releases every texture. Render thread, after the modules are shut down.
void Shutdown();

}
