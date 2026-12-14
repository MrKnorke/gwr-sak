#include <gwr/ui/TileView.h>

#include <gwr/TextUtil.h>
#include <gwr/ui/Icons.h>
#include <gwr/ui/Theme.h>
#include <gwr/ui/Widgets.h>

#include <imgui_internal.h>

#include <algorithm>
#include <array>
#include <format>
#include <gwr/I18n.h>

namespace gwr::ui {

namespace {

struct FilterDef {
    const char* key;
    const char* label;
};

constexpr std::array kFilters = {
    FilterDef{"all", "All"},
    FilterDef{"enabled", "Enabled"},
    FilterDef{"disabled", "Inactive"},
    FilterDef{"chat", "Chat & Social"},
    FilterDef{"party", "Party & Dungeon Finder"},
    FilterDef{"inventory", "Inventory & Storage"},
    FilterDef{"builds", "Builds & Team Builds"},
    FilterDef{"overlay", "Overlay, Controls & Tools"},
    FilterDef{"system", "Launcher, System & Settings"},
};

// Group of a module. Third-party plugins and game mods (texture mods) belong to "system".
std::string_view GroupOf(const ModuleInfo& m)
{
    if (!m.builtin || m.game_mod || m.category == Category::Plugin) return "system";
    static constexpr std::array<std::pair<std::string_view, std::string_view>, 19> kGroups = {{
        {"social_network", "chat"},     {"trade", "chat"},              {"chat_commands", "chat"},
        {"travel", "party"},            {"hero_board", "party"},
        {"bonds", "party"},             {"damage", "party"},            {"skill_monitor", "party"},
        {"party_window_compact", "party"},
        {"inventory_manager", "inventory"}, {"market", "inventory"},    {"loot_beacons", "inventory"}, {"item_collector", "inventory"},
        {"builds", "builds"},           {"build_library", "builds"},    {"hero_builds", "builds"},
        {"ui_storage", "system"},       {"latency", "system"},
    }};
    for (const auto& [id, group] : kGroups) {
        if (m.id == id) return group;
    }
    if (m.id == "server_info" || m.id == "info" || m.id == "texture_recorder") return "system";
    return "overlay";
}

bool PassesFilter(const ModuleInfo& m, const Profile& profile, std::string_view filter)
{
    if (filter == "enabled") return profile.IsEnabled(m.id);
    if (filter == "disabled") return !profile.IsEnabled(m.id);
    for (const auto& f : kFilters) {
        if (filter == f.key && filter != "all") return GroupOf(m) == filter;
    }
    return true;  // "all" and stale values from older settings (widget/window/tool/plugin)
}

ImU32 CategoryColor(Category c)
{
    switch (c) {
    case Category::Widget: return IM_COL32(0x3B, 0x82, 0xF6, 0xFF);
    case Category::Window: return IM_COL32(0x30, 0xC4, 0x63, 0xFF);
    case Category::Tool: return IM_COL32(0xA8, 0x55, 0xF7, 0xFF);
    case Category::Plugin: return color::Accent;
    }
    return color::TextSecondary;
}

}

std::vector<const ModuleInfo*> FilterModules(const std::vector<ModuleInfo>& catalog, const Profile& profile,
                                             const TileViewState& state)
{
    std::vector<const ModuleInfo*> result;
    for (const auto& m : catalog) {
        if (PassesFilter(m, profile, state.filter) && MatchesSearch(m, state.search)) result.push_back(&m);
    }
    std::ranges::sort(result, [](const ModuleInfo* a, const ModuleInfo* b) {
        return text::ToLowerAscii(a->name) < text::ToLowerAscii(b->name);
    });
    return result;
}

bool DrawTileToolbar(const std::vector<ModuleInfo>& catalog, const Profile& profile, TileViewState& state)
{
    bool changed = false;
    const float search_w = std::min(ImGui::GetContentRegionAvail().x, ImGui::GetFontSize() * 22.0f);
    changed |= SearchBox("##search", &state.search, TR("Search modules, tags, categories..."), search_w);

    ImGui::Dummy(ImVec2(0, 2));
    for (const auto& f : kFilters) {
        int count = 0;
        for (const auto& m : catalog) count += PassesFilter(m, profile, f.key) ? 1 : 0;
        if (Chip(TR(f.label), state.filter == f.key, count)) {
            state.filter = f.key;
            changed = true;
        }
        ImGui::SameLine(0, ImGui::GetStyle().ItemInnerSpacing.x);
    }
    ImGui::NewLine();
    return changed;
}

TileViewResult DrawTileGrid(const std::vector<ModuleInfo>& catalog, Profile& profile, TileViewState& state,
                            const TileViewOptions& options)
{
    TileViewResult result;
    const auto modules = FilterModules(catalog, profile, state);
    if (modules.empty()) {
        ImGui::Dummy(ImVec2(0, ImGui::GetFontSize() * 2));
        TextSecondary(TR("No module matches \"%s\"."), state.search.c_str());
        return result;
    }

    const float scale = ImGui::GetFontSize() / kFontSize;
    const float spacing = ImGui::GetStyle().ItemSpacing.x;
    const float avail = ImGui::GetContentRegionAvail().x;
    const float min_w = 250.0f * scale;
    const int columns = std::max(1, static_cast<int>((avail + spacing) / (min_w + spacing)));
    const float tile_w = (avail - spacing * static_cast<float>(columns - 1)) / static_cast<float>(columns);
    const float tile_h = 132.0f * scale;
    const float pad = 12.0f * scale;
    const float icon_box = 40.0f * scale;

    auto* draw = ImGui::GetWindowDrawList();
    auto* fonts = &GetFonts();

    for (size_t i = 0; i < modules.size(); ++i) {
        const ModuleInfo& m = *modules[i];
        ModuleState& st = profile.StateFor(m);
        if (i % static_cast<size_t>(columns) != 0) ImGui::SameLine(0, spacing);

        ImGui::PushID(m.id.c_str());
        const ImVec2 p0 = ImGui::GetCursorScreenPos();
        const ImVec2 p1(p0.x + tile_w, p0.y + tile_h);

        ImGui::SetNextItemAllowOverlap();
        const bool clicked = ImGui::InvisibleButton("##tile", ImVec2(tile_w, tile_h));
        const bool hovered = ImGui::IsItemHovered();
        if (clicked) state.selected = m.id;
        const bool selected = state.selected == m.id;

        draw->AddRectFilled(p0, p1, hovered ? color::SurfaceRaised : color::Surface, 10.0f * scale);
        draw->AddRect(p0, p1, selected ? color::Accent : (st.enabled ? WithAlpha(color::Accent, 0.35f) : color::Hairline),
                      10.0f * scale, selected ? 1.6f * scale : 1.0f);

        const ImVec2 icon_min(p0.x + pad, p0.y + pad);
        const ImVec2 icon_max(icon_min.x + icon_box, icon_min.y + icon_box);
        draw->AddRectFilled(icon_min, icon_max, st.enabled ? color::AccentSoft : color::SurfaceRaised, 9.0f * scale);
        DrawIcon(draw, m.icon, ImVec2((icon_min.x + icon_max.x) * 0.5f, (icon_min.y + icon_max.y) * 0.5f), icon_box * 0.58f,
                 st.enabled ? color::Accent : color::TextSecondary);

        const float text_x = icon_max.x + pad * 0.9f;
        const float right_reserved = 46.0f * scale;
        const ImVec4 title_clip(text_x, p0.y, p1.x - right_reserved, p1.y);
        draw->AddText(fonts->bold, kFontSize * 1.08f * scale, ImVec2(text_x, p0.y + pad - 1.0f * scale), color::Text,
                      TR(m.name), nullptr, 0.0f, &title_clip);

        const auto category = m.game_mod ? m.version
                                         : std::string(TR(CategoryName(m.category).data())) + (m.builtin ? "" : " · Plugin");
        draw->AddText(fonts->regular, kFontSizeSmall * scale, ImVec2(text_x, p0.y + pad + 20.0f * scale),
                      CategoryColor(m.builtin ? m.category : Category::Plugin), category.c_str());

        const float desc_y = icon_max.y + pad * 0.6f;
        const float bottom_bar = 34.0f * scale;
        const ImVec4 desc_clip(p0.x + pad, desc_y, p1.x - pad, p1.y - bottom_bar);
        draw->AddText(fonts->regular, kFontSizeSmall * scale, ImVec2(p0.x + pad, desc_y), color::TextSecondary,
                      TR(m.description), nullptr, tile_w - pad * 2, &desc_clip);

        // Bottom row: status on the left, bar pin + visibility + enable switch on the right.
        const float row_y = p1.y - bottom_bar + 4.0f * scale;
        TileStatus status;
        if (options.status) status = options.status(m);
        if (!status.text.empty()) {
            const ImVec4 status_clip(p0.x + pad, row_y, p1.x - 150.0f * scale, p1.y);
            draw->AddText(fonts->regular, kFontSizeSmall * scale, ImVec2(p0.x + pad, row_y + 5.0f * scale),
                          status.color ? status.color : color::TextMuted, status.text.c_str(), nullptr, 0.0f, &status_clip);
        }
        else if (!m.tags.empty()) {
            std::string tags;
            for (const auto& t : m.tags) tags += (tags.empty() ? "#" : "  #") + t;
            const ImVec4 tag_clip(p0.x + pad, row_y, p1.x - 150.0f * scale, p1.y);
            draw->AddText(fonts->regular, kFontSizeSmall * scale, ImVec2(p0.x + pad, row_y + 5.0f * scale), color::TextMuted,
                          tags.c_str(), nullptr, 0.0f, &tag_clip);
        }

        const float button = 26.0f * scale;
        const float switch_w = ImGui::GetFrameHeight() * 0.78f * 1.8f;
        float x = p1.x - pad - switch_w;
        ImGui::SetCursorScreenPos(ImVec2(x, row_y));
        if (ToggleSwitch("##enabled", &st.enabled, st.enabled ? TR("Enabled - click to disable") : TR("Disabled - click to enable"))) {
            if (st.enabled && m.category == Category::Widget) st.visible = true;
            result.profile_changed = true;
        }

        ImGui::BeginDisabled(!st.enabled);
        x -= button + 4.0f * scale;
        ImGui::SetCursorScreenPos(ImVec2(x, row_y + (ImGui::GetFrameHeight() - button) * 0.5f));
        if (!m.game_mod && IconButton("##bar", "bar", button, st.in_bar ? TR("Shown in the Ctrl+F12 bar") : TR("Hidden from the Ctrl+F12 bar"),
                       st.in_bar && st.enabled)) {
            st.in_bar = !st.in_bar;
            result.profile_changed = true;
        }
        if (options.show_visibility && !m.game_mod) {
            x -= button + 2.0f * scale;
            ImGui::SetCursorScreenPos(ImVec2(x, row_y + (ImGui::GetFrameHeight() - button) * 0.5f));
            if (IconButton("##visible", st.visible ? "eye" : "eye-off", button, st.visible ? TR("Hide") : TR("Show"),
                           st.visible && st.enabled)) {
                st.visible = !st.visible;
                result.profile_changed = true;
            }
        }
        ImGui::EndDisabled();

        ImGui::SetCursorScreenPos(p0);
        ImGui::Dummy(ImVec2(tile_w, tile_h));
        ImGui::PopID();
    }
    return result;
}

bool DrawModuleDetails(const ModuleInfo& info, Profile& profile)
{
    bool changed = false;
    ModuleState& st = profile.StateFor(info);
    const float scale = ImGui::GetFontSize() / kFontSize;

    const float icon_box = 48.0f * scale;
    const ImVec2 pos = ImGui::GetCursorScreenPos();
    auto* draw = ImGui::GetWindowDrawList();
    draw->AddRectFilled(pos, ImVec2(pos.x + icon_box, pos.y + icon_box), color::AccentSoft, 10.0f * scale);
    DrawIcon(draw, info.icon, ImVec2(pos.x + icon_box * 0.5f, pos.y + icon_box * 0.5f), icon_box * 0.58f, color::Accent);
    ImGui::Dummy(ImVec2(icon_box, icon_box));
    ImGui::SameLine();
    ImGui::BeginGroup();
    Heading(TR(info.name), kFontSizeTitle);
    const auto meta = info.game_mod ? info.version
                                    : std::format("{}{}{}", TR(CategoryName(info.category).data()), info.builtin ? TR(" · Built-in") : " · Plugin",
                                                  info.version.empty() ? "" : " · v" + info.version);
    TextSecondary("%s", meta.c_str());
    ImGui::EndGroup();

    ImGui::Spacing();
    ImGui::PushTextWrapPos(0.0f);
    ImGui::TextUnformatted(TR(info.description));
    ImGui::PopTextWrapPos();
    if (!info.author.empty() && !info.builtin) TextSecondary(TR("by %s"), info.author.c_str());
    if (info.gameplay) {
        ImGui::Spacing();
        ImGui::PushStyleColor(ImGuiCol_Text, color::Warning);
        ImGui::TextWrapped(TR("Acts in the game. Paused automatically in PvP, loading screens and character select."));
        ImGui::PopStyleColor();
    }

    ImGui::Spacing();
    ImGui::SeparatorText(TR("Options"));
    auto row = [&](const char* id, const char* label, bool* value, const char* help) {
        ImGui::PushID(id);
        if (ToggleSwitch("##switch", value)) changed = true;
        ImGui::SameLine();
        ImGui::AlignTextToFramePadding();
        ImGui::TextUnformatted(TR(label));
        if (help) HelpTooltip(TR(help));
        ImGui::PopID();
    };
    const bool was_enabled = st.enabled;
    row("enabled", "Enabled", &st.enabled,
        info.game_mod ? "Loaded when Guild Wars is started with Play." : "Load this module into Guild Wars.");
    if (info.game_mod) return changed;
    if (!was_enabled && st.enabled && info.category == Category::Widget) st.visible = true;
    ImGui::BeginDisabled(!st.enabled);
    row("in_bar", "Show in Ctrl+F12 bar", &st.in_bar, "Adds an icon to the bar at the top of the game window.");
    row("visible", info.category == Category::Widget ? "Visible" : "Open", &st.visible,
        "Widgets: shown on screen. Windows: open. Also switchable from the Ctrl+F12 bar.");
    ImGui::EndDisabled();

    if (!info.tags.empty()) {
        ImGui::Spacing();
        for (const auto& tag : info.tags) {
            Badge(("#" + tag).c_str(), color::TextSecondary, color::SurfaceRaised);
            ImGui::SameLine(0, 4);
        }
        ImGui::NewLine();
    }
    return changed;
}

}
