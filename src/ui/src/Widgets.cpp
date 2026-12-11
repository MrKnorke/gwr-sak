#include <gwr/ui/Widgets.h>

#include <gwr/I18n.h>
#include <gwr/ui/Icons.h>
#include <gwr/ui/Theme.h>

#include <imgui_internal.h>
#include <imgui_stdlib.h>

#include <algorithm>
#include <cstdarg>
#include <format>

namespace gwr::ui {

namespace {
ImU32 Lerp(ImU32 a, ImU32 b, float t)
{
    const ImVec4 va = ToVec4(a);
    const ImVec4 vb = ToVec4(b);
    return ImGui::ColorConvertFloat4ToU32(ImVec4(va.x + (vb.x - va.x) * t, va.y + (vb.y - va.y) * t, va.z + (vb.z - va.z) * t,
                                                 va.w + (vb.w - va.w) * t));
}

float Animate(ImGuiID id, float target, float speed = 14.0f)
{
    ImGuiStorage* storage = ImGui::GetStateStorage();
    float value = storage->GetFloat(id, target);
    const float dt = ImGui::GetIO().DeltaTime;
    value += (target - value) * std::clamp(dt * speed, 0.0f, 1.0f);
    if (std::abs(value - target) < 0.001f) value = target;
    storage->SetFloat(id, value);
    return value;
}

bool ButtonWithIcon(const char* label, std::string_view icon, ImVec2 size, bool enabled, ImU32 bg, ImU32 bg_hover, ImU32 fg)
{
    const float h = ImGui::GetFrameHeight();
    const float icon_size = h * 0.55f;
    const ImVec2 text_size = ImGui::CalcTextSize(label, nullptr, true);
    const float pad = ImGui::GetStyle().FramePadding.x * 1.4f;
    // Icon-only buttons ("##id" labels) need no gap between icon and text.
    const float icon_w = icon.empty() ? 0.0f : icon_size + (text_size.x > 0 ? ImGui::GetStyle().ItemInnerSpacing.x : 0.0f);
    if (size.x <= 0) size.x = text_size.x + icon_w + pad * 2;
    if (size.y <= 0) size.y = h;

    const ImVec2 pos = ImGui::GetCursorScreenPos();
    ImGui::BeginDisabled(!enabled);
    const bool clicked = ImGui::InvisibleButton(label, size);
    const bool hovered = ImGui::IsItemHovered();
    const bool held = ImGui::IsItemActive();
    ImGui::EndDisabled();

    ImU32 fill = hovered ? bg_hover : bg;
    if (held) fill = Lerp(fill, IM_COL32_BLACK, 0.12f);
    if (!enabled) fill = WithAlpha(fill, 0.45f);
    auto* draw = ImGui::GetWindowDrawList();
    draw->AddRectFilled(pos, ImVec2(pos.x + size.x, pos.y + size.y), fill, ImGui::GetStyle().FrameRounding);

    const float content_w = text_size.x + icon_w;
    float x = pos.x + (size.x - content_w) * 0.5f;
    const ImU32 text_color = enabled ? fg : WithAlpha(fg, 0.5f);
    if (!icon.empty()) {
        DrawIcon(draw, icon, ImVec2(x + icon_size * 0.5f, pos.y + size.y * 0.5f), icon_size, text_color);
        x += icon_w;
    }
    draw->AddText(ImVec2(x, pos.y + (size.y - text_size.y) * 0.5f), text_color, label, ImGui::FindRenderedTextEnd(label));
    return clicked && enabled;
}
}

bool ToggleSwitch(const char* id, bool* value, const char* tooltip)
{
    const float h = ImGui::GetFrameHeight() * 0.78f;
    const float w = h * 1.8f;
    const ImVec2 pos = ImGui::GetCursorScreenPos();
    const float y_offset = (ImGui::GetFrameHeight() - h) * 0.5f;
    ImGui::InvisibleButton(id, ImVec2(w, ImGui::GetFrameHeight()));
    bool changed = false;
    if (ImGui::IsItemClicked()) {
        *value = !*value;
        changed = true;
    }
    if (tooltip && ImGui::IsItemHovered(ImGuiHoveredFlags_DelayShort)) ImGui::SetTooltip("%s", tooltip);

    const float t = Animate(ImGui::GetItemID(), *value ? 1.0f : 0.0f);
    auto* draw = ImGui::GetWindowDrawList();
    const ImVec2 a(pos.x, pos.y + y_offset);
    const ImVec2 b(pos.x + w, pos.y + y_offset + h);
    const ImU32 track = Lerp(ImGui::IsItemHovered() ? color::SurfaceHover : color::Hairline, color::Accent, t);
    draw->AddRectFilled(a, b, track, h * 0.5f);
    const float r = h * 0.5f - 2.5f;
    const float cx = a.x + h * 0.5f + (w - h) * t;
    draw->AddCircleFilled(ImVec2(cx, a.y + h * 0.5f), r, Lerp(color::TextSecondary, color::OnAccent, t));
    return changed;
}

bool Chip(const char* label, bool selected, int count)
{
    const std::string shown(label, ImGui::FindRenderedTextEnd(label));
    const std::string text = count >= 0 ? std::format("{}  {}", shown, count) : shown;
    const ImVec2 text_size = ImGui::CalcTextSize(text.c_str());
    const ImVec2 pad(ImGui::GetStyle().FramePadding.x * 1.2f, ImGui::GetStyle().FramePadding.y * 0.8f);
    const ImVec2 size(text_size.x + pad.x * 2, text_size.y + pad.y * 2);
    const ImVec2 pos = ImGui::GetCursorScreenPos();
    ImGui::PushID(label);
    const bool clicked = ImGui::InvisibleButton("##chip", size);
    ImGui::PopID();
    const bool hovered = ImGui::IsItemHovered();

    auto* draw = ImGui::GetWindowDrawList();
    const ImVec2 end(pos.x + size.x, pos.y + size.y);
    if (selected) {
        draw->AddRectFilled(pos, end, color::AccentSoft, size.y * 0.5f);
        draw->AddRect(pos, end, color::Accent, size.y * 0.5f, 1.0f);
    }
    else {
        draw->AddRectFilled(pos, end, hovered ? color::SurfaceHover : color::SurfaceRaised, size.y * 0.5f);
    }
    draw->AddText(ImVec2(pos.x + pad.x, pos.y + pad.y), selected ? color::Accent : color::TextSecondary, text.c_str());
    return clicked;
}

float ChipWidth(const char* label, int count)
{
    const std::string shown(label, ImGui::FindRenderedTextEnd(label));
    const std::string text = count >= 0 ? std::format("{}  {}", shown, count) : shown;
    return ImGui::CalcTextSize(text.c_str()).x + ImGui::GetStyle().FramePadding.x * 1.2f * 2;
}

bool SearchBox(const char* id, std::string* text, const char* hint, float width)
{
    const float h = ImGui::GetFrameHeight();
    const float icon = h * 0.5f;
    const ImVec2 pos = ImGui::GetCursorScreenPos();
    ImGui::PushStyleVar(ImGuiStyleVar_FramePadding, ImVec2(h * 1.05f, ImGui::GetStyle().FramePadding.y));
    ImGui::PushStyleVar(ImGuiStyleVar_FrameRounding, h * 0.5f);
    ImGui::SetNextItemWidth(width);
    const bool changed = ImGui::InputTextWithHint(id, hint, text);
    ImGui::PopStyleVar(2);

    auto* draw = ImGui::GetWindowDrawList();
    DrawIcon(draw, "search", ImVec2(pos.x + h * 0.55f, pos.y + h * 0.5f), icon, color::TextMuted);
    if (!text->empty()) {
        const ImVec2 clear_center(pos.x + width - h * 0.5f, pos.y + h * 0.5f);
        const ImVec2 backup = ImGui::GetCursorScreenPos();
        ImGui::SetCursorScreenPos(ImVec2(clear_center.x - h * 0.4f, clear_center.y - h * 0.4f));
        ImGui::PushID(id);
        if (ImGui::InvisibleButton("##clear", ImVec2(h * 0.8f, h * 0.8f))) {
            text->clear();
            ImGui::PopID();
            ImGui::SetCursorScreenPos(backup);
            return true;
        }
        const bool hovered = ImGui::IsItemHovered();
        ImGui::PopID();
        DrawIcon(draw, "close", clear_center, icon * 0.8f, hovered ? color::Text : color::TextMuted);
        ImGui::SetCursorScreenPos(backup);
    }
    return changed;
}

bool IconButton(const char* id, std::string_view icon, float size, const char* tooltip, bool active, ImU32 icon_color)
{
    const ImVec2 pos = ImGui::GetCursorScreenPos();
    const bool clicked = ImGui::InvisibleButton(id, ImVec2(size, size));
    const bool hovered = ImGui::IsItemHovered();
    const bool held = ImGui::IsItemActive();
    auto* draw = ImGui::GetWindowDrawList();
    const ImVec2 end(pos.x + size, pos.y + size);
    const float rounding = size * 0.28f;
    if (active) draw->AddRectFilled(pos, end, held ? WithAlpha(color::Accent, 0.4f) : color::AccentSoft, rounding);
    else if (hovered) draw->AddRectFilled(pos, end, held ? color::Hairline : color::SurfaceHover, rounding);
    const ImU32 fg = icon_color ? icon_color : (active ? color::Accent : (hovered ? color::Text : color::TextSecondary));
    DrawIcon(draw, icon, ImVec2(pos.x + size * 0.5f, pos.y + size * 0.5f), size * 0.56f, fg);
    if (tooltip && hovered) ImGui::SetTooltip("%s", tooltip);
    return clicked;
}

bool PrimaryButton(const char* label, std::string_view icon, ImVec2 size, bool enabled)
{
    return ButtonWithIcon(label, icon, size, enabled, color::Accent, color::AccentHover, color::OnAccent);
}

bool SecondaryButton(const char* label, std::string_view icon, ImVec2 size, bool enabled)
{
    return ButtonWithIcon(label, icon, size, enabled, color::SurfaceRaised, color::SurfaceHover, color::Text);
}

void Badge(const char* text, ImU32 fg, ImU32 bg)
{
    const ImVec2 text_size = ImGui::CalcTextSize(text);
    const ImVec2 pad(6, 1.5f);
    const ImVec2 pos = ImGui::GetCursorScreenPos();
    const ImVec2 size(text_size.x + pad.x * 2, text_size.y + pad.y * 2);
    ImGui::Dummy(size);
    auto* draw = ImGui::GetWindowDrawList();
    draw->AddRectFilled(pos, ImVec2(pos.x + size.x, pos.y + size.y), bg, 4.0f);
    draw->AddText(ImVec2(pos.x + pad.x, pos.y + pad.y), fg, text);
}

void StatusDot(ImU32 c, const char* text)
{
    const float h = ImGui::GetTextLineHeight();
    const ImVec2 pos = ImGui::GetCursorScreenPos();
    ImGui::Dummy(ImVec2(h * 0.6f, h));
    ImGui::GetWindowDrawList()->AddCircleFilled(ImVec2(pos.x + h * 0.3f, pos.y + h * 0.55f), h * 0.22f, c);
    ImGui::SameLine(0, ImGui::GetStyle().ItemInnerSpacing.x);
    ImGui::TextUnformatted(text);
}

void TextSecondary(const char* fmt, ...)
{
    va_list args;
    va_start(args, fmt);
    ImGui::PushStyleColor(ImGuiCol_Text, color::TextSecondary);
    ImGui::TextWrappedV(fmt, args);
    ImGui::PopStyleColor();
    va_end(args);
}

void Heading(const char* text, float size)
{
    ImGui::PushFont(GetFonts().bold, size);
    ImGui::TextUnformatted(text);
    ImGui::PopFont();
}

bool ColorEdit(const char* label, ImU32* color)
{
    ImVec4 v = ImGui::ColorConvertU32ToFloat4(*color);
    if (!ImGui::ColorEdit4(label, &v.x, ImGuiColorEditFlags_AlphaBar | ImGuiColorEditFlags_NoInputs | ImGuiColorEditFlags_AlphaPreviewHalf)) {
        return false;
    }
    *color = ImGui::ColorConvertFloat4ToU32(v);
    return true;
}

bool CheckboxHelp(const char* label, bool* value, const char* help)
{
    const bool changed = ImGui::Checkbox(label, value);
    ImGui::SameLine();
    ImGui::TextDisabled("(?)");
    HelpTooltip(help);
    return changed;
}

float LanguageComboWidth()
{
    return ImGui::CalcTextSize("Deutsch").x + ImGui::GetFrameHeight() + ImGui::GetStyle().FramePadding.x * 2.0f +
           ImGui::GetFontSize() * 1.4f;
}

bool LanguageCombo(const char* id, std::string* code, float width)
{
    struct Item {
        i18n::Language language;
        const char* name;  // always in its own language
    };
    static constexpr Item kItems[] = {{i18n::Language::German, "Deutsch"}, {i18n::Language::English, "English"}};

    const auto current = i18n::Current();
    const ImVec2 start = ImGui::GetCursorScreenPos();
    const float icon = ImGui::GetFontSize();
    const float pad = ImGui::GetStyle().FramePadding.x;
    bool changed = false;
    ImGui::SetNextItemWidth(width);
    // Leading spaces leave room for the globe drawn over the preview.
    const std::string preview = std::string("      ") + (current == i18n::Language::German ? "Deutsch" : "English");
    if (ImGui::BeginCombo(id, preview.c_str())) {
        for (const auto& item : kItems) {
            if (ImGui::Selectable(item.name, item.language == current) && item.language != current) {
                i18n::SetLanguage(item.language);
                *code = i18n::Code(item.language);
                changed = true;
            }
        }
        ImGui::EndCombo();
    }
    if (ImGui::IsItemHovered(ImGuiHoveredFlags_DelayShort)) ImGui::SetTooltip("%s", TR("Language"));
    DrawIcon(ImGui::GetWindowDrawList(), "globe", ImVec2(start.x + pad + icon * 0.55f, start.y + ImGui::GetFrameHeight() * 0.5f), icon,
             color::Accent);
    return changed;
}

void HelpTooltip(const char* text)
{
    if (ImGui::IsItemHovered(ImGuiHoveredFlags_DelayShort)) {
        ImGui::BeginTooltip();
        ImGui::PushTextWrapPos(ImGui::GetFontSize() * 24.0f);
        ImGui::TextUnformatted(text);
        ImGui::PopTextWrapPos();
        ImGui::EndTooltip();
    }
}

}
