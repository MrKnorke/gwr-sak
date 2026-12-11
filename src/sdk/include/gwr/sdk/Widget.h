#pragma once

#include <gwr/sdk/ModuleBase.h>

#include <imgui.h>

#include <algorithm>

namespace gwr::sdk {

inline bool LayoutMode()
{
    return g_host && g_host->layout_mode && g_host->layout_mode();
}

// Begins a HUD widget window: borderless and click-through while playing, movable
// with an outline while the Ctrl+F12 bar is open. Always pair with EndWidget().
inline bool BeginWidget(const char* name, ImVec2 default_pos, float background_alpha = 0.0f, bool locked = false)
{
    // `locked`: stays click-through, unmoved and clear even while the layout bar is open.
    const bool layout = LayoutMode() && !locked;
    ImGuiWindowFlags flags = ImGuiWindowFlags_NoTitleBar | ImGuiWindowFlags_NoResize | ImGuiWindowFlags_AlwaysAutoResize |
                             ImGuiWindowFlags_NoFocusOnAppearing | ImGuiWindowFlags_NoNav | ImGuiWindowFlags_NoCollapse |
                             ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoBringToFrontOnFocus;
    if (!layout) flags |= ImGuiWindowFlags_NoInputs | ImGuiWindowFlags_NoMove;
    const ImGuiViewport* vp = ImGui::GetMainViewport();
    ImGui::SetNextWindowPos(ImVec2(vp->Pos.x + default_pos.x, vp->Pos.y + default_pos.y), ImGuiCond_FirstUseEver);
    ImGui::SetNextWindowBgAlpha(layout ? std::max(background_alpha, 0.55f) : background_alpha);
    ImGui::PushStyleVar(ImGuiStyleVar_WindowBorderSize, layout ? 1.0f : 0.0f);
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(8, 4));
    const bool open = ImGui::Begin(name, nullptr, flags);
    ImGui::PopStyleVar(2);
    return open;
}

inline void EndWidget()
{
    ImGui::End();
}

// Text with a dark outline so it stays readable on bright game scenes.
inline void OutlinedText(ImFont* font, float size, ImU32 color, const char* text)
{
    const ImVec2 pos = ImGui::GetCursorScreenPos();
    ImGui::PushFont(font, size);
    const ImVec2 ts = ImGui::CalcTextSize(text);
    auto* draw = ImGui::GetWindowDrawList();
    constexpr ImU32 shadow = IM_COL32(0, 0, 0, 200);
    for (const ImVec2 o : {ImVec2(-1, 0), ImVec2(1, 0), ImVec2(0, -1), ImVec2(0, 1), ImVec2(1, 1)}) {
        draw->AddText(ImVec2(pos.x + o.x, pos.y + o.y), shadow, text);
    }
    draw->AddText(pos, color, text);
    ImGui::Dummy(ts);
    ImGui::PopFont();
}

}
