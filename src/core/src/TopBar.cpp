#include "TopBar.h"

#include "Core.h"
#include "GameApi.h"
#include "ModuleManager.h"

#include <gwr/ui/Icons.h>
#include <gwr/ui/Theme.h>
#include <gwr/ui/Widgets.h>

#include <imgui.h>

#include <algorithm>
#include <format>
#include <gwr/I18n.h>

namespace gwr::core {

void TopBar::Draw(ModuleManager& modules, bool open)
{
    const float dt = ImGui::GetIO().DeltaTime;
    slide_ = std::clamp(slide_ + (open ? dt : -dt) * 7.0f, 0.0f, 1.0f);
    if (slide_ <= 0.0f) {
        visible_height_ = 0.0f;
        return;
    }
    const float ease = 1.0f - (1.0f - slide_) * (1.0f - slide_);

    std::scoped_lock lock(modules.Mutex());
    auto& profile = modules.GetProfile();
    auto bar = profile.BarModules(modules.Catalog());
    std::erase_if(bar, [](const ModuleInfo* m) { return m->pre_searing_only && !game::InPreSearing(); });

    const float scale = ImGui::GetFontSize() / ui::kFontSize;
    const float icon = 40.0f * scale;
    const float label_h = profile.bar_labels ? ImGui::GetTextLineHeight() : 0.0f;
    const float pad = 8.0f * scale;
    const float gap = 4.0f * scale;
    const float cell_w = profile.bar_labels ? std::max(icon, 64.0f * scale) : icon;
    const int count = static_cast<int>(bar.size()) + 2;  // + settings + close
    const float width = pad * 2 + static_cast<float>(count) * cell_w + static_cast<float>(count - 1) * gap + 10.0f * scale;
    const float height = pad * 2 + icon + label_h;

    const ImGuiViewport* vp = ImGui::GetMainViewport();
    const float y = vp->Pos.y - height + (height + 6.0f * scale) * ease;
    visible_height_ = (height + 6.0f * scale) * ease;

    ImGui::SetNextWindowPos(ImVec2(vp->Pos.x + vp->Size.x * 0.5f, y), ImGuiCond_Always, ImVec2(0.5f, 0.0f));
    ImGui::SetNextWindowSize(ImVec2(width, height));
    ImGui::SetNextWindowBgAlpha(0.94f * ease);
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(pad, pad));
    ImGui::PushStyleVar(ImGuiStyleVar_WindowRounding, 14.0f * scale);
    ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, ImVec2(gap, 0));
    ImGui::PushStyleColor(ImGuiCol_Border, ui::WithAlpha(ui::color::Accent, 0.45f));
    ImGui::Begin("##gwr_topbar", nullptr,
                 ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoSavedSettings |
                     ImGuiWindowFlags_NoFocusOnAppearing | ImGuiWindowFlags_NoNav);

    bool clicked_any = false;
    auto cell = [&](const char* id, std::string_view icon_name, const char* label, const char* tooltip, bool active, ImU32 tint) {
        ImGui::BeginGroup();
        const float x0 = ImGui::GetCursorPosX();
        ImGui::SetCursorPosX(x0 + (cell_w - icon) * 0.5f);
        const bool pressed = ui::IconButton(id, icon_name, icon, nullptr, active, tint);
        const bool hovered = ImGui::IsItemHovered();
        const bool right = ImGui::IsItemClicked(ImGuiMouseButton_Right);
        if (profile.bar_labels) {
            const ImVec2 ts = ImGui::CalcTextSize(label);
            ImGui::SetCursorPosX(x0 + std::max(0.0f, (cell_w - ts.x) * 0.5f));
            ImGui::PushStyleColor(ImGuiCol_Text, active ? ui::color::Accent : ui::color::TextSecondary);
            ImGui::PushClipRect(ImGui::GetCursorScreenPos(), ImVec2(ImGui::GetCursorScreenPos().x + cell_w, ImGui::GetCursorScreenPos().y + label_h), true);
            ImGui::TextUnformatted(label);
            ImGui::PopClipRect();
            ImGui::PopStyleColor();
        }
        ImGui::EndGroup();
        if (hovered && tooltip) {
            ImGui::BeginTooltip();
            ImGui::PushFont(ui::GetFonts().bold, 0.0f);
            ImGui::TextUnformatted(label);
            ImGui::PopFont();
            ui::TextSecondary("%s", tooltip);
            ImGui::EndTooltip();
        }
        ImGui::SameLine();
        return std::pair{pressed, right};
    };

    if (auto [pressed, right] = cell("##settings", "gear", TR("GWR SAK"), TR("Settings and all modules"), false, 0); pressed || right) {
        OpenSettings();
        clicked_any = true;
    }
    {
        const ImVec2 p = ImGui::GetCursorScreenPos();
        ImGui::GetWindowDrawList()->AddLine(ImVec2(p.x + 2 * scale, p.y + 6 * scale), ImVec2(p.x + 2 * scale, p.y + icon - 6 * scale),
                                            ui::color::Hairline, 1.0f);
        ImGui::Dummy(ImVec2(6 * scale, icon));
        ImGui::SameLine();
    }

    for (const ModuleInfo* m : bar) {
        auto& state = profile.modules[m->id];
        const auto error = modules.ErrorFor(m->id);
        const bool paused = modules.IsPaused(*m);
        std::string tooltip;
        if (!error.empty()) tooltip = TR("Not loaded: ") + error;
        else if (paused) tooltip = TR("Paused here (PvP, loading screen or character select)");
        else {
            const bool widget = m->category == Category::Widget;
            const char* action = state.visible ? (widget ? TR("hide") : TR("close")) : (widget ? TR("show") : TR("open"));
            tooltip = TRF("{} · click to {}, right click for settings", TR(CategoryName(m->category).data()), action);
        }
        const ImU32 tint = !error.empty() ? ui::color::Error : paused ? ui::color::TextMuted : 0;
        auto [pressed, right] = cell(m->id.c_str(), m->icon, TR(m->name), tooltip.c_str(), state.visible && error.empty(), tint);
        if (pressed && error.empty()) {
            state.visible = !state.visible;
            modules.MarkProfileDirty();
            clicked_any = true;
        }
        if (right) {
            OpenSettings(m->id);
            clicked_any = true;
        }
    }

    if (auto [pressed, right] = cell("##close", "close", TR("Close"), TR("Close the bar (Esc or the hotkey)"), false, 0); pressed) SetBarOpen(false);

    ImGui::End();
    ImGui::PopStyleColor();
    ImGui::PopStyleVar(3);

    if (clicked_any && profile.bar_autohide) SetBarOpen(false);
}

}
