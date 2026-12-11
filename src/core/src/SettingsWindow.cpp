#include "SettingsWindow.h"

#include "Core.h"
#include "GameApi.h"
#include "ModuleManager.h"

#include <gwr/KeyNames.h>
#include <gwr/Version.h>
#include <gwr/ui/Icons.h>
#include <gwr/ui/Theme.h>
#include <gwr/ui/Widgets.h>

#include <imgui.h>
#include <imgui_stdlib.h>

#include <algorithm>
#include <gwr/I18n.h>

namespace gwr::core {

void SettingsWindow::Open(std::string_view module_id)
{
    open_ = true;
    focus_ = true;
    if (!module_id.empty()) tiles_.selected = std::string(module_id);
}

void SettingsWindow::Draw(ModuleManager& modules)
{
    if (!open_) return;
    const float scale = ImGui::GetFontSize() / ui::kFontSize;
    ImGui::SetNextWindowSize(ImVec2(980 * scale, 620 * scale), ImGuiCond_FirstUseEver);
    ImGui::SetNextWindowSizeConstraints(ImVec2(640 * scale, 400 * scale), ImVec2(FLT_MAX, FLT_MAX));
    if (focus_) {
        ImGui::SetNextWindowFocus();
        ImGui::SetNextWindowCollapsed(false);
        focus_ = false;
    }
    if (!ImGui::Begin(TR("GWR SAK###gwr_settings"), &open_, ImGuiWindowFlags_NoCollapse)) {
        ImGui::End();
        return;
    }

    std::scoped_lock lock(modules.Mutex());
    auto& profile = modules.GetProfile();
    if (hotkey_text_.empty()) hotkey_text_ = profile.bar_hotkey;
    if (!filter_loaded_) {
        tiles_.filter = profile.settings_filter;
        filter_loaded_ = true;
    }

    ui::TextSecondary(TR("v%s  ·  %s  ·  bar: %s"), kVersion, game::StatusText().c_str(), profile.bar_hotkey.c_str());
    const float lang_w = ui::LanguageComboWidth();
    ImGui::SameLine(ImGui::GetWindowWidth() - ImGui::GetStyle().WindowPadding.x - 110 * scale - ImGui::GetStyle().ItemSpacing.x - lang_w);
    if (ui::LanguageCombo("##language", &profile.language, lang_w)) modules.MarkProfileDirty();
    ImGui::SameLine();
    if (ui::SecondaryButton(TR("Unload"), "power", ImVec2(110 * scale, 0))) RequestUnload();
    ImGui::Spacing();

    const float side_w = std::clamp(ImGui::GetContentRegionAvail().x * 0.36f, 280.0f * scale, 400.0f * scale);
    const float main_w = ImGui::GetContentRegionAvail().x - side_w - ImGui::GetStyle().ItemSpacing.x;

    ImGui::BeginGroup();
    if (ui::DrawTileToolbar(modules.Catalog(), profile, tiles_) && profile.settings_filter != tiles_.filter) {
        profile.settings_filter = tiles_.filter;
        modules.MarkProfileDirty();
    }
    ImGui::BeginChild("##tiles", ImVec2(main_w, 0), ImGuiChildFlags_None, ImGuiWindowFlags_NoBackground);
    ui::TileViewOptions options;
    options.show_visibility = true;
    options.status = [&](const ModuleInfo& m) -> ui::TileStatus {
        if (const auto e = modules.ErrorFor(m.id); !e.empty()) return {TR("Not loaded: ") + e, ui::color::Error};
        if (profile.IsEnabled(m.id) && modules.IsPaused(m)) return {TR("Paused (PvP / loading)"), ui::color::Warning};
        return {};
    };
    if (ui::DrawTileGrid(modules.Catalog(), profile, tiles_, options).profile_changed) {
        modules.MarkProfileDirty();
        modules.ApplyProfile();
    }
    ImGui::EndChild();
    ImGui::EndGroup();

    ImGui::SameLine();
    ImGui::BeginChild("##side", ImVec2(side_w, 0), ImGuiChildFlags_Borders);
    const auto it = std::ranges::find(modules.Catalog(), tiles_.selected, &ModuleInfo::id);
    if (it != modules.Catalog().end()) {
        if (ui::DrawModuleDetails(*it, profile)) {
            modules.MarkProfileDirty();
            modules.ApplyProfile();
        }
        if (auto* module = modules.Find(it->id)) {
            ImGui::Spacing();
            ImGui::SeparatorText(TR("Settings"));
            ImGui::PushID(it->id.c_str());
            module->DrawSettings();
            ImGui::PopID();
        }
        else if (const auto e = modules.ErrorFor(it->id); !e.empty()) {
            ImGui::PushStyleColor(ImGuiCol_Text, ui::color::Error);
            ImGui::TextWrapped(TR("Not loaded: %s"), e.c_str());
            ImGui::PopStyleColor();
        }
    }
    else {
        DrawGeneral(modules);
    }
    ImGui::EndChild();
    ImGui::End();
}

void SettingsWindow::DrawGeneral(ModuleManager& modules)
{
    auto& profile = modules.GetProfile();
    ui::Heading(TR("General"), ui::kFontSizeTitle);
    ui::TextSecondary(TR("Click a tile to see its details and settings."));
    ImGui::Spacing();

    ImGui::TextUnformatted(TR("Bar hotkey"));
    ImGui::SetNextItemWidth(-FLT_MIN);
    if (ImGui::InputTextWithHint("##hotkey", TR("e.g. Strg+F12"), &hotkey_text_)) {
        const auto parsed = keys::Parse(hotkey_text_);
        const bool has_main = parsed.valid() && std::ranges::any_of(parsed.keys, [](const keys::Key& k) { return !k.modifier; });
        hotkey_error_ = !parsed.valid() ? parsed.error : has_main ? "" : TR("Add a key besides the modifiers");
        if (hotkey_error_.empty()) {
            profile.bar_hotkey = parsed.label;
            modules.MarkProfileDirty();
        }
    }
    if (!hotkey_error_.empty()) {
        ImGui::PushStyleColor(ImGuiCol_Text, ui::color::Error);
        ImGui::TextWrapped("%s", hotkey_error_.c_str());
        ImGui::PopStyleColor();
    }

    ImGui::TextUnformatted(TR("UI size"));
    ImGui::SetNextItemWidth(-FLT_MIN);
    if (ImGui::SliderFloat("##scale", &profile.ui_scale, 0.75f, 2.0f, "%.2fx")) modules.MarkProfileDirty();

    if (ui::ToggleSwitch("##labels", &profile.bar_labels)) modules.MarkProfileDirty();
    ImGui::SameLine();
    ImGui::AlignTextToFramePadding();
    ImGui::TextUnformatted(TR("Names under bar icons"));
    if (ui::ToggleSwitch("##autohide", &profile.bar_autohide)) modules.MarkProfileDirty();
    ImGui::SameLine();
    ImGui::AlignTextToFramePadding();
    ImGui::TextUnformatted(TR("Hide bar after a click"));
    if (ui::ToggleSwitch("##openonstart", &profile.bar_open_on_start)) modules.MarkProfileDirty();
    ImGui::SameLine();
    ImGui::AlignTextToFramePadding();
    ImGui::TextUnformatted(TR("Show bar at game start"));

    ImGui::Spacing();
    ImGui::SeparatorText(TR("Tips"));
    ui::TextSecondary(TR("While the bar is open, widgets can be dragged to a new place. When it is closed they let every click through to the game."));
}

}
