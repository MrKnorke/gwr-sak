#pragma once

// GWR SAK module / plugin interface.
//
// Built-in modules and plugin DLLs implement the same IModule interface. Only plain
// C types cross the DLL boundary, so a plugin keeps working across core updates as
// long as kAbiVersion matches. Plugins must be built against the same Dear ImGui
// version as the core (checked at load time) because they draw into its context.

#include <cstddef>
#include <cstdint>

struct ImGuiContext;
struct ImFont;

namespace gwr::sdk {

inline constexpr uint32_t kAbiVersion = 1;

enum class LogLevel : uint32_t { Debug, Info, Warn, Error };

struct HostApi {
    uint32_t abi_version;
    uint32_t struct_size;

    ImGuiContext* imgui_context;
    void* (*imgui_alloc)(size_t size, void* user_data);
    void (*imgui_free)(void* ptr, void* user_data);
    void* imgui_alloc_user_data;
    const char* imgui_version;
    ImFont* font_regular;
    ImFont* font_bold;

    void (*log)(LogLevel level, const char* module_id, const char* message);
    void (*toast)(LogLevel level, const char* message);
    // False in PvP, during loading screens and in character select. Modules that act
    // on the game (skills, targets, key presses) must check this.
    bool (*gameplay_allowed)();
    void* (*game_window)();  // HWND of Guild Wars
    float (*ui_scale)();
    void (*request_save)(const char* module_id);
    // True while the Ctrl+F12 bar is open: widgets may be dragged. Otherwise widgets
    // should let clicks through to the game.
    bool (*layout_mode)();
};

using SettingsWriter = void(__cdecl*)(void* context, const char* data, size_t size);

// Lifetime: Initialize -> (Update | Draw | WndProc)* -> Terminate -> Destroy.
// Update runs on the game thread, Draw and WndProc on the render/window thread
// (in Guild Wars both are the main thread).
class IModule {
public:
    virtual void __cdecl Destroy() = 0;
    virtual void __cdecl Initialize() = 0;
    virtual void __cdecl Terminate() = 0;
    virtual void __cdecl Update(float delta_seconds) = 0;
    // Called every frame while the module is enabled. *visible is the widget/window
    // state driven by the Ctrl+F12 bar; a window may set it to false when closed.
    virtual void __cdecl Draw(bool* visible) = 0;
    virtual void __cdecl DrawSettings() = 0;
    // Return true to swallow the message so Guild Wars does not see it.
    virtual bool __cdecl WndProc(uint32_t message, uintptr_t wparam, intptr_t lparam) = 0;
    virtual void __cdecl LoadSettings(const char* json, size_t size) = 0;
    virtual void __cdecl SaveSettings(SettingsWriter write, void* context) = 0;

protected:
    ~IModule() = default;
};

}

extern "C" {
using GwrPluginAbiFn = uint32_t(__cdecl*)();
using GwrCreateModuleFn = gwr::sdk::IModule*(__cdecl*)(const gwr::sdk::HostApi* host);
}
