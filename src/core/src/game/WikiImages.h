#pragma once

#include <imgui.h>

#include <string>

// Pictures from the Guild Wars Wiki (e.g. an item's inventory icon "<Item name>.png"), fetched and
// decoded on a worker thread and kept as ImGui textures for the rest of the session.
namespace gwr::core::wiki_images {

// Texture of the wiki file "<file_name>" (with extension, spaces allowed). 0 until it has been
// downloaded and decoded, and for good if the wiki has no such file. Render thread only.
ImTextureID Texture(const std::string& file_name);

// Stops the worker and releases every texture. Render thread, after the modules are shut down.
void Shutdown();

}
