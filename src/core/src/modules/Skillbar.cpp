// Port of GWToolbox++ SkillbarWidget (MIT): recharge timers and effect uptime drawn
// over the game's own skill bar, plus an optional effect monitor per skill.
#include "BuiltinModules.h"

#include <gwr/sdk/Widget.h>
#include <gwr/ui/Theme.h>
#include <gwr/ui/Widgets.h>

#include <GWCA/Constants/Constants.h>
#include <GWCA/Constants/Skills.h>
#include <GWCA/GameEntities/Skill.h>
#include <GWCA/Managers/EffectMgr.h>
#include <GWCA/Managers/MapMgr.h>
#include <GWCA/Managers/SkillbarMgr.h>
#include <GWCA/Managers/UIMgr.h>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <format>
#include <gwr/I18n.h>

namespace gwr::core {

inline namespace skillbar_impl {

struct SkillbarSettings {
    int medium_threshold = 5000;
    int short_threshold = 2500;
    uint32_t color_long = IM_COL32(0, 255, 0, 50);
    uint32_t color_medium = IM_COL32(255, 255, 0, 50);
    uint32_t color_short = IM_COL32(255, 0, 0, 80);
    int decimal_threshold = 600;
    bool round_up = true;
    bool display_skill_overlay = true;
    float font_recharge = 32.0f;
    uint32_t color_text_recharge = IM_COL32_WHITE;
    uint32_t color_text_outline = IM_COL32(0, 0, 0, 200);
    uint32_t color_border = IM_COL32(255, 255, 255, 100);
    bool display_effect_monitor = false;
    float effect_monitor_size = 20.0f;
    int effect_monitor_offset = -100;
    bool effects_symmetric = true;
    bool display_multiple_effects = false;
    bool effects_flip_order = false;
    bool effect_text_color = false;
    bool effect_progress_bar_color = false;
    float font_effects = 16.0f;
    uint32_t color_text_effects = IM_COL32_WHITE;
    uint32_t color_effect_background = IM_COL32(0, 0, 0, 100);
    uint32_t color_effect_border = IM_COL32(0, 0, 0, 255);
    uint32_t color_effect_progress = IM_COL32(0, 0, 255, 255);
};

enum class Layout { Row, Rows, Column, Columns };

struct EffectView {
    float progress = 1.0f;
    uint32_t remaining = 0;
    std::string text;
    ImU32 color = 0;
};

struct SkillView {
    std::string cooldown;
    ImU32 color = 0;
    std::vector<EffectView> effects;
};

ImU32 Mix(ImU32 a, ImU32 b, float t)
{
    const ImVec4 va = ImGui::ColorConvertU32ToFloat4(a);
    const ImVec4 vb = ImGui::ColorConvertU32ToFloat4(b);
    return ImGui::ColorConvertFloat4ToU32(ImVec4(va.x + (vb.x - va.x) * t, va.y + (vb.y - va.y) * t, va.z + (vb.z - va.z) * t, va.w + (vb.w - va.w) * t));
}

class Skillbar final : public sdk::ModuleBase<SkillbarSettings> {
public:
    Skillbar() : ModuleBase("skillbar") {}

    void __cdecl Update(float) override
    {
        if (GW::Map::GetInstanceType() == GW::Constants::InstanceType::Loading) return;
        const GW::Skillbar* bar = GW::SkillbarMgr::GetPlayerSkillbar();
        if (!bar) return;
        const auto& s = settings_;

        bool has_shadow_form = false;
        for (const auto& sk : bar->skills) has_shadow_form |= sk.skill_id == GW::Constants::SkillID::Shadow_Form;

        const bool want_effects = s.display_skill_overlay || s.display_effect_monitor;
        std::array<const GW::Skill*, 8> data{};
        std::array<EffectView, 8> longest{};
        std::array<std::vector<EffectView>, 8> stacked;
        if (want_effects) {
            for (size_t i = 0; i < 8; ++i) data[i] = GW::SkillbarMgr::GetSkillConstantData(bar->skills[i].skill_id);
        }
        if (const auto* effects = want_effects ? GW::Effects::GetPlayerEffects() : nullptr) {
            for (const GW::Effect& effect : *effects) {
                for (size_t i = 0; i < 8; ++i) {
                    if (effect.skill_id != bar->skills[i].skill_id) continue;
                    const auto* sd = data[i];
                    if (sd && sd->type == GW::Constants::SkillType::Hex) continue;
                    const auto remaining = static_cast<uint32_t>(effect.GetTimeRemaining());
                    const float progress = effect.duration ? remaining / 1000.0f / effect.duration : 1.0f;
                    if (longest[i].remaining < remaining) longest[i] = {progress, remaining};
                    if (s.display_multiple_effects && has_shadow_form && sd && sd->profession == GW::Constants::ProfessionByte::Assassin &&
                        sd->type == GW::Constants::SkillType::Enchantment) {
                        stacked[i].push_back({progress, remaining});
                    }
                }
            }
        }

        for (size_t i = 0; i < 8; ++i) {
            auto& view = skills_[i];
            view.cooldown = CooldownText(bar->skills[i].GetRecharge());
            if (!want_effects) continue;
            view.color = UptimeColor(longest[i].remaining);
            view.effects.clear();
            if (!s.display_effect_monitor) continue;
            if (!stacked[i].empty()) {
                view.effects = std::move(stacked[i]);
                std::ranges::sort(view.effects, [](const EffectView& a, const EffectView& b) { return a.remaining > b.remaining; });
            }
            else if (longest[i].remaining > 0) {
                view.effects.push_back(longest[i]);
            }
            for (auto& e : view.effects) {
                e.text = CooldownText(e.remaining);
                e.color = UptimeColor(e.remaining);
            }
        }
    }

    void __cdecl Draw(bool* visible) override
    {
        if (!*visible || GW::Map::GetInstanceType() == GW::Constants::InstanceType::Loading) return;
        if (!RefreshPositions()) return;
        auto* draw = ImGui::GetBackgroundDrawList();
        const auto& s = settings_;
        ImFont* font = sdk::Host().font_bold;
        const float font_size = std::min(s.font_recharge, skill_w_);
        for (size_t i = 0; i < 8; ++i) {
            const auto& view = skills_[i];
            const ImVec2 tl = positions_[i];
            const ImVec2 br(tl.x + skill_w_, tl.y + skill_h_);
            if (s.display_skill_overlay && view.color) draw->AddRectFilled(tl, br, view.color);
            draw->AddRect(tl, br, s.color_border);
            if (!view.cooldown.empty()) {
                ImGui::PushFont(font, font_size);
                const ImVec2 ts = ImGui::CalcTextSize(view.cooldown.c_str());
                ImGui::PopFont();
                const ImVec2 p(tl.x + skill_w_ / 2 - ts.x / 2, tl.y + skill_h_ / 2 - ts.y / 2);
                if (s.color_text_outline >> IM_COL32_A_SHIFT) {
                    for (const ImVec2 o : {ImVec2(-1, 0), ImVec2(1, 0), ImVec2(0, -1), ImVec2(0, 1)}) {
                        draw->AddText(font, font_size, ImVec2(p.x + o.x, p.y + o.y), s.color_text_outline, view.cooldown.c_str());
                    }
                }
                draw->AddText(font, font_size, p, s.color_text_recharge, view.cooldown.c_str());
            }
            if (s.display_effect_monitor) DrawEffects(draw, i, tl);
        }
    }

    void __cdecl DrawSettings() override
    {
        auto& s = settings_;
        bool c = false;
        ImGui::SeparatorText(TR("Skill overlay"));
        c |= ImGui::SliderFloat(TR("Text size##rech"), &s.font_recharge, 12.0f, 72.0f, "%.0f");
        c |= ui::ColorEdit(TR("Text color##rech"), &s.color_text_recharge);
        ImGui::SameLine();
        c |= ui::ColorEdit(TR("Outline##rech"), &s.color_text_outline);
        ImGui::SameLine();
        c |= ui::ColorEdit(TR("Border"), &s.color_border);
        c |= ui::CheckboxHelp(TR("Paint skills by effect duration"), &s.display_skill_overlay, TR("Colors a skill by how long its effect on you still lasts."));
        if (s.display_skill_overlay || s.effect_text_color || s.effect_progress_bar_color) c |= DrawThresholds();
        c |= ImGui::InputInt(TR("Decimal threshold (ms)"), &s.decimal_threshold);
        c |= ImGui::Checkbox(TR("Round up whole seconds"), &s.round_up);

        ImGui::SeparatorText(TR("Effect monitor"));
        c |= ImGui::Checkbox(TR("Show effect monitor"), &s.display_effect_monitor);
        if (s.display_effect_monitor) {
            const bool vertical = layout_ == Layout::Column || layout_ == Layout::Columns;
            c |= ImGui::SliderFloat(vertical ? TR("Effect width") : TR("Effect height"), &s.effect_monitor_size, 8.0f, 64.0f, "%.0f");
            c |= ImGui::SliderInt(TR("Offset"), &s.effect_monitor_offset, -200, 200);
            if (layout_ == Layout::Rows || layout_ == Layout::Columns) c |= ImGui::Checkbox(TR("Effects on both sides of the skill bar"), &s.effects_symmetric);
            c |= ui::CheckboxHelp(TR("Show stacking effects"), &s.display_multiple_effects, TR("E.g. Shroud of Distress cast several times with Shadow Form."));
            if (s.display_multiple_effects) c |= ImGui::Checkbox(TR("Newest effect last"), &s.effects_flip_order);
            c |= ImGui::Checkbox(TR("Color text by duration"), &s.effect_text_color);
            c |= ImGui::Checkbox(TR("Color progress bar by duration"), &s.effect_progress_bar_color);
            c |= ImGui::SliderFloat(TR("Text size##eff"), &s.font_effects, 10.0f, 48.0f, "%.0f");
            if (!s.effect_text_color) c |= ui::ColorEdit(TR("Text color##eff"), &s.color_text_effects);
            c |= ui::ColorEdit(TR("Background##eff"), &s.color_effect_background);
            if (!s.effect_progress_bar_color) c |= ui::ColorEdit(TR("Progress bar"), &s.color_effect_progress);
            c |= ui::ColorEdit(TR("Border##eff"), &s.color_effect_border);
        }
        if (c) RequestSave();
    }

private:
    bool DrawThresholds()
    {
        auto& s = settings_;
        bool c = false;
        ImGui::Indent();
        c |= ui::ColorEdit(TR("Long"), &s.color_long);
        c |= ui::ColorEdit(TR("Medium"), &s.color_medium);
        ImGui::SameLine();
        ImGui::SetNextItemWidth(120);
        c |= ImGui::DragInt(TR("ms left##m"), &s.medium_threshold, 10.0f, 1, 180000);
        c |= ui::ColorEdit(TR("Short"), &s.color_short);
        ImGui::SameLine();
        ImGui::SetNextItemWidth(120);
        c |= ImGui::DragInt(TR("ms left##s"), &s.short_threshold, 10.0f, 1, 180000);
        ImGui::Unindent();
        return c;
    }

    std::string CooldownText(uint32_t cd) const
    {
        if (cd > 1'800'000u || cd == 0) return {};
        if (cd >= static_cast<uint32_t>(settings_.decimal_threshold)) {
            if (settings_.round_up) cd += 1000;
            return std::to_string(cd / 1000);
        }
        return std::format("{:.1f}", cd / 1000.0f);
    }

    ImU32 UptimeColor(uint32_t uptime) const
    {
        const auto& s = settings_;
        if (uptime > static_cast<uint32_t>(s.medium_threshold)) return s.color_long;
        if (uptime > static_cast<uint32_t>(s.short_threshold)) {
            const float span = static_cast<float>(std::max(1, s.medium_threshold - s.short_threshold));
            const float t = 1.0f - static_cast<float>(s.medium_threshold - static_cast<int>(uptime)) / span;
            return Mix(s.color_medium, s.color_long, t);
        }
        if (uptime > 0) return Mix(s.color_short, s.color_medium, static_cast<float>(uptime) / static_cast<float>(std::max(1, s.short_threshold)));
        return 0;
    }

    bool RefreshPositions()
    {
        const auto now = std::chrono::steady_clock::now();
        if (now < next_refresh_ && have_positions_) return true;
        next_refresh_ = now + std::chrono::milliseconds(500);
        GW::UI::Frame* frame = GW::UI::GetFrameByLabel(L"Skillbar");
        if (!frame) frame = GW::UI::GetFrameByLabel(L"MobileActionCluster");
        have_positions_ = false;
        if (!(frame && frame->IsVisible() && frame->IsCreated())) return false;
        const auto* vp = ImGui::GetMainViewport();
        std::array<GW::UI::FramePosition, 8> raw{};
        for (uint32_t i = 0; i < 8; ++i) {
            const auto* child = GW::UI::GetChildFrame(frame, i);
            if (!child) return false;
            raw[i] = child->position;
            const auto tl = raw[i].GetTopLeftOnScreen();
            positions_[i] = ImVec2(tl.x + vp->Pos.x, tl.y + vp->Pos.y);
        }
        const auto size = raw[0].GetSizeOnScreen();
        skill_w_ = size.x;
        skill_h_ = size.y;
        if (raw[0].screen_top == raw[7].screen_top) layout_ = Layout::Row;
        else if (raw[0].screen_left == raw[7].screen_left) layout_ = Layout::Column;
        else if (raw[0].screen_top == raw[3].screen_top) layout_ = Layout::Rows;
        else layout_ = Layout::Columns;
        have_positions_ = true;
        return true;
    }

    void DrawEffects(ImDrawList* draw, size_t idx, ImVec2 pos) const
    {
        const auto& s = settings_;
        const auto& view = skills_[idx];
        if (view.effects.empty()) return;
        const float widget = std::max(s.font_effects, s.effect_monitor_size);
        const auto offset = static_cast<float>(s.effect_monitor_offset);
        ImVec2 base = pos;
        const bool first_half = (layout_ == Layout::Rows && idx / 4 == 0) || (layout_ == Layout::Columns && idx % 2 == 0);
        switch (layout_) {
        case Layout::Row: base.y += offset; break;
        case Layout::Rows:
            if (s.effects_symmetric && first_half) base.y += skill_h_ - widget + offset;
            else base.y -= offset;
            break;
        case Layout::Column: base.x += offset; break;
        case Layout::Columns:
            if (s.effects_symmetric && first_half) base.x += skill_w_ - widget + offset;
            else base.x -= offset;
            break;
        }
        const bool vertical = layout_ == Layout::Column || layout_ == Layout::Columns;
        const ImVec2 size = vertical ? ImVec2(widget, skill_h_) : ImVec2(skill_w_, widget);
        bool flip = s.effects_flip_order;
        if (s.effects_symmetric && !first_half) flip = !flip;
        const bool shift = s.effects_symmetric && first_half;
        ImFont* font = sdk::Host().font_regular;
        const size_t n = view.effects.size();
        for (size_t i = 0; i < n; ++i) {
            const auto& e = view.effects[i];
            const auto index = static_cast<float>(flip ? i : n - i - 1);
            ImVec2 p1 = base;
            if (vertical) p1.x += size.x * index - (shift ? size.x * static_cast<float>(n - 1) : 0.0f);
            else p1.y += size.y * index - (shift ? size.y * static_cast<float>(n - 1) : 0.0f);
            const ImVec2 p2(p1.x + size.x, p1.y + size.y);
            draw->AddRectFilled(p1, p2, s.color_effect_background);
            if (e.progress >= 0.0f && e.progress <= 1.0f) {
                const ImVec2 a = vertical ? ImVec2(p1.x, p2.y - size.y * e.progress) : p1;
                const ImVec2 b = vertical ? p2 : ImVec2(p1.x + size.x * e.progress, p2.y);
                draw->AddRectFilled(a, b, s.effect_progress_bar_color ? e.color : s.color_effect_progress);
            }
            draw->AddRect(p1, p2, s.color_effect_border);
            ImGui::PushFont(font, s.font_effects);
            const ImVec2 ts = ImGui::CalcTextSize(e.text.c_str());
            ImGui::PopFont();
            const ImU32 text_color = s.effect_text_color ? (e.color | IM_COL32_A_MASK) : s.color_text_effects;
            draw->AddText(font, s.font_effects, ImVec2(p1.x + size.x / 2 - ts.x / 2, p1.y + size.y / 2 - ts.y / 2), text_color, e.text.c_str());
        }
    }

    std::array<SkillView, 8> skills_{};
    std::array<ImVec2, 8> positions_{};
    float skill_w_ = 50.0f;
    float skill_h_ = 50.0f;
    Layout layout_ = Layout::Row;
    bool have_positions_ = false;
    std::chrono::steady_clock::time_point next_refresh_{};
};

}

sdk::IModule* CreateSkillbar()
{
    return new Skillbar();
}

}
