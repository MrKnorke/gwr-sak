// Healpad grid ("party skill grid") from the GWR Hub app, as a built-in GWR SAK tool.
//
// The grid lies on the party window's health bars, the same bars the damage meter follows:
// row = one health bar (players, heroes, henchmen, pets, allies, summons), column = skill.
// The rows follow the party automatically, nothing to place or count by hand.
// A click on cell (bar, col) first selects that party member and, `delay_ms` later, uses the skill.
//   direct mode: GW::Agents::ChangeTarget + GW::SkillbarMgr::UseSkill (no key bindings needed)
//   keys mode:   presses the member's select key, then the column's skill key (exactly like the app)

#include "../BuiltinModules.h"
#include "HealpadLayout.h"
#include "HealpadPresets.h"
#include "KeySender.h"
#include "Party.h"

#include <gwr/KeyNames.h>
#include <gwr/sdk/ModuleBase.h>
#include <gwr/ui/Icons.h>
#include <gwr/ui/Theme.h>
#include <gwr/ui/Widgets.h>

#include <imgui.h>
#include <imgui_internal.h>
#include <imgui_stdlib.h>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <format>
#include <mutex>
#include <utility>
#include <gwr/I18n.h>

namespace gwr::healpad {

inline namespace healpad_impl {

namespace L = layout;

struct HealpadSettings {
    Preset grid;
    std::vector<Preset> presets;
    float eye_along = 1.0f;  // eye position along the grid's top edge, 0 = left, 1 = right (default: clear of the hard mode button)
};

constexpr int64_t kMinLockMs = 100;
constexpr int64_t kWatchdogMs = 1500;
constexpr int64_t kFlashMs = 160;
constexpr float kToggle = 36;
constexpr int kShownSelectKeys = 8;  // select key fields shown at least (more for bigger parties)

int64_t NowMs()
{
    return std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now().time_since_epoch()).count();
}

ImU32 Argb(uint32_t c)
{
    return IM_COL32((c >> 16) & 0xFF, (c >> 8) & 0xFF, c & 0xFF, (c >> 24) & 0xFF);
}

// Position among the party members (players, heroes, henchmen) for the "select party member N"
// key, -1 for pets, allies and summons.
int MemberIndex(const std::vector<party::Bar>& bars, size_t bar)
{
    if (bar >= bars.size() || bars[bar].ally) return -1;
    int n = 0;
    for (size_t i = 0; i < bar; ++i) n += bars[i].ally ? 0 : 1;
    return n;
}

enum class Stage { Idle, Select, Skill, Cooldown };

class Healpad final : public sdk::ModuleBase<HealpadSettings> {
public:
    Healpad() : ModuleBase("healpad") {}

    void OnSettingsLoaded() override
    {
        settings_.grid.Sanitize();
        for (auto& p : settings_.presets) p.Sanitize();
        Sort(settings_.presets);
        auto& along = settings_.eye_along;
        along = std::isfinite(along) ? std::clamp(along, 0.0f, 1.0f) : 1.0f;
    }

    void __cdecl Terminate() override { Cancel(); }

    // ------------------------------------------------------------------ game thread

    void __cdecl Update(float) override
    {
        std::scoped_lock lock(mutex_);
        if (stage_ == Stage::Idle) return;
        const int64_t now = NowMs();
        if (now - started_ms_ > kWatchdogMs) {
            sdk::Log(sdk::LogLevel::Warn, id_, "key sequence timed out, releasing grid");
            CancelLocked();
            return;
        }
        switch (stage_) {
        case Stage::Select:
            if (keys_mode_) {
                std::string error;
                if (!SendKeys(select_, &error)) {
                    sdk::Toast(sdk::LogLevel::Warn, TR("Healpad: select key failed (") + error + ")");
                    FlashLocked(agent_, col_, true);
                    CancelLocked();
                    return;
                }
            }
            else {
                party::SelectTarget(agent_);
            }
            stage_ = Stage::Skill;
            due_ms_ = now + settings_.grid.delay_ms;
            break;
        case Stage::Skill:
            if (now < due_ms_) return;
            if (keys_mode_) SendKeys(skill_);
            else party::UseSkill(slot_, agent_);
            stage_ = Stage::Cooldown;
            due_ms_ = started_ms_ + kMinLockMs;
            break;
        case Stage::Cooldown:
            if (now >= due_ms_) CancelLocked();
            break;
        case Stage::Idle:
            break;
        }
    }

    // ------------------------------------------------------------------ render thread

    void __cdecl Draw(bool* visible) override
    {
        // *visible is the tool's switch in the Ctrl+F12 bar: off = neither eye nor grid.
        // shown_ is the eye's temporary state, which also follows outpost/explorable.
        FollowInstance();
        if (!*visible) {
            if (!IsIdle()) Cancel();
            return;
        }
        const auto& layout = party::Bars();
        const auto extra = party::ExtraBars();  // the Companions window's rows
        if (!layout && !extra) return;  // party window hidden or loading screen
        const float s = sdk::Scale();
        DrawToggle(&shown_, layout ? *layout : *extra, s);
        if (shown_) {
            if (layout) DrawGrid(*layout, s, "##healpad_grid");
            if (extra) DrawGrid(*extra, s, "##healpad_grid_companions", true);
        }
    }

    void __cdecl DrawSettings() override
    {
        auto& g = settings_.grid;
        bool changed = false;
        const float s = sdk::Scale();

        ui::TextSecondary(TR("The grid lies on the party window's health bars: one row per bar (players, heroes, henchmen,\n"
                          "pets, allies and summons), following the party automatically.\n"
                          "Its icon in the Ctrl+F12 bar turns the tool on or off; while on, the eye above it shows or hides the grid.\n"
                          "Drag the eye to move it along the grid's top edge."));

        ImGui::Spacing();
        ImGui::TextUnformatted(TR("When a cell is clicked"));
        bool direct = g.mode != "keys";
        if (ImGui::RadioButton(TR("Target + skill directly (recommended)"), direct)) {
            g.mode = "direct";
            changed = true;
        }
        ui::HelpTooltip(TR("Selects the party member and uses the skill slot through the game API. No key bindings needed."));
        if (ImGui::RadioButton(TR("Press select key, then skill key (like the GWR Hub app)"), !direct)) {
            g.mode = "keys";
            changed = true;
        }
        ui::HelpTooltip(TR("Presses your own key for \"select party member N\", then the skill key. Needs those bindings in the game's options.\n"
                        "Pets, allies and summons have no such key; use direct mode for them."));
        direct = g.mode != "keys";

        ImGui::Spacing();
        ImGui::SetNextItemWidth(160 * s);
        if (ImGui::SliderInt(TR("Skills (columns)"), &g.cols, L::kMinCols, L::kMaxCols)) {
            Cancel();
            g.Sanitize();
            changed = true;
        }
        ImGui::SetNextItemWidth(160 * s);
        if (ImGui::SliderInt(TR("Delay select -> skill"), &g.delay_ms, L::kMinDelayMs, L::kMaxDelayMs, TR("%d ms"))) {
            g.delay_ms = L::Clamp((g.delay_ms + L::kDelayStepMs / 2) / L::kDelayStepMs * L::kDelayStepMs, L::kMinDelayMs, L::kMaxDelayMs);
            changed = true;
        }

        ImGui::SeparatorText(direct ? TR("Columns (skill slot, color)") : TR("Columns (skill key, color)"));
        if (ImGui::BeginTable("##cols", 3, ImGuiTableFlags_SizingFixedFit)) {
            for (int c = 0; c < g.cols; ++c) {
                ImGui::PushID(c);
                ImGui::TableNextRow();
                ImGui::TableNextColumn();
                ImGui::AlignTextToFramePadding();
                ImGui::Text("%d", c + 1);
                ImGui::TableNextColumn();
                ImGui::SetNextItemWidth(110 * s);
                if (direct) {
                    changed |= ImGui::SliderInt("##slot", &g.slots[static_cast<size_t>(c)], 1, 8, TR("Skill %d"));
                }
                else {
                    changed |= ImGui::InputTextWithHint("##key", "e.g. 1", &g.keys[static_cast<size_t>(c)]);
                    if (const auto err = KeyError(g.keys[static_cast<size_t>(c)]); !err.empty()) ui::HelpTooltip(err.c_str());
                }
                ImGui::TableNextColumn();
                changed |= ColorPicker(g.colors[static_cast<size_t>(c)], s);
                ImGui::PopID();
            }
            ImGui::EndTable();
        }

        if (!direct) {
            ImGui::SeparatorText(TR("Select keys (party members)"));
            ui::TextSecondary(TR("Your in-game key for \"select party member N\", e.g. F1."));
            const int shown = L::Clamp(std::max(kShownSelectKeys, PartyMembers()), 1, L::kSelectKeys);
            for (int r = 0; r < shown; ++r) {
                ImGui::PushID(100 + r);
                ImGui::SetNextItemWidth(110 * s);
                changed |= ImGui::InputTextWithHint(TRF("Party member {}", r + 1).c_str(), "e.g. F1", &g.row_keys[static_cast<size_t>(r)]);
                const auto err = g.row_keys[static_cast<size_t>(r)].empty() ? std::string("no select key") : KeyError(g.row_keys[static_cast<size_t>(r)]);
                if (!err.empty()) {
                    ImGui::SameLine();
                    ImGui::TextColored(ui::ToVec4(ui::color::Error), "%s", err.c_str());
                }
                ImGui::PopID();
            }
        }

        DrawPresets(changed);
        if (changed) RequestSave();
    }

private:
    static int PartyMembers()
    {
        const auto& layout = party::Bars();
        if (!layout) return 0;
        return static_cast<int>(std::ranges::count_if(layout->bars, [](const party::Bar& b) { return !b.ally; }));
    }

    // ------------------------------------------------------------------ eye toggle

    // Hide the grid when entering an outpost, show it again when leaving for an explorable
    // area. Only acts on the transition, so the eye can still override it inside a zone.
    void FollowInstance()
    {
        const auto now = party::CurrentInstance();
        if (now == party::Instance::Loading || now == last_instance_) return;
        last_instance_ = now;
        shown_ = now == party::Instance::Explorable;
    }

    void DrawToggle(bool* visible, const party::Layout& layout, float s)
    {
        const auto* vp = ImGui::GetMainViewport();
        const int size = static_cast<int>(kToggle * s);
        const auto& a = layout.area;
        const int gx = static_cast<int>(a.x - vp->Pos.x);
        const int gw = static_cast<int>(a.w);
        const auto anchor = L::ToggleAnchor(gx, static_cast<int>(a.y - vp->Pos.y), gw, static_cast<int>(a.h), size,
                                            static_cast<int>(vp->Size.x), static_cast<int>(vp->Size.y), settings_.eye_along);
        ImGui::SetNextWindowPos(ImVec2(vp->Pos.x + static_cast<float>(anchor[0]), vp->Pos.y + static_cast<float>(anchor[1])));
        ImGui::SetNextWindowSize(ImVec2(static_cast<float>(size), static_cast<float>(size)));
        ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(0, 0));
        ImGui::Begin("##healpad_eye", nullptr,
                     ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoBackground | ImGuiWindowFlags_NoSavedSettings |
                         ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoFocusOnAppearing | ImGuiWindowFlags_NoNav);
        ImGui::PopStyleVar();
        const ImVec2 p = ImGui::GetCursorScreenPos();
        const float fs = static_cast<float>(size);
        const bool clicked = ImGui::InvisibleButton("##eye", ImVec2(fs, fs));
        const float mouse_x = ImGui::GetIO().MousePos.x;
        if (ImGui::IsItemActivated()) {
            eye_grab_dx_ = mouse_x - p.x;
            eye_dragged_ = false;
        }
        // A press that moves past the drag threshold slides the eye along the top edge
        // instead of toggling the grid.
        if (ImGui::IsItemActive() && ImGui::IsMouseDragging(ImGuiMouseButton_Left)) eye_dragged_ = true;
        if (ImGui::IsItemActive() && eye_dragged_) {
            settings_.eye_along = L::ToggleAlong(mouse_x - eye_grab_dx_ - vp->Pos.x, gx, gw, size);
            ImGui::SetMouseCursor(ImGuiMouseCursor_ResizeEW);
        }
        if (clicked && !eye_dragged_) *visible = !*visible;
        if (ImGui::IsItemDeactivated() && std::exchange(eye_dragged_, false)) RequestSave();
        if (ImGui::IsItemHovered() && !ImGui::IsItemActive()) {
            ImGui::SetTooltip(*visible ? TR("Hide healpad grid (drag to move)") : TR("Show healpad grid (drag to move)"));
        }
        const bool pressed = ImGui::IsItemActive();
        auto* draw = ImGui::GetWindowDrawList();
        const ImVec2 c(p.x + fs / 2, p.y + fs / 2);
        const float radius = fs / 2 - 2 * s;
        draw->AddCircleFilled(c, radius, pressed ? IM_COL32(0x12, 0x13, 0x17, 0xE6) : *visible ? IM_COL32(0x12, 0x13, 0x17, 0xB3) : IM_COL32(0x12, 0x13, 0x17, 0x80));
        draw->AddCircle(c, radius, *visible ? ui::color::Accent : ui::color::Hairline, 0, 1.5f * s);
        ui::DrawIcon(draw, *visible ? "eye" : "eye-off", c, std::min(20.0f * s, radius * 1.4f), *visible ? ui::color::Accent : ui::color::TextSecondary);
        ImGui::End();
    }

    // ------------------------------------------------------------------ grid

    void DrawGrid(const party::Layout& layout, float s, const char* window_id, bool raise = false)
    {
        const auto& g = settings_.grid;
        const auto& a = layout.area;
        ImGui::SetNextWindowPos(ImVec2(a.x, a.y));
        ImGui::SetNextWindowSize(ImVec2(a.w, a.h));
        ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(0, 0));
        ImGui::PushStyleVar(ImGuiStyleVar_WindowBorderSize, 0.0f);
        ImGui::PushStyleVar(ImGuiStyleVar_WindowMinSize, ImVec2(4, 4));
        ImGui::Begin(window_id, nullptr,
                     ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoBackground | ImGuiWindowFlags_NoSavedSettings |
                         ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoFocusOnAppearing | ImGuiWindowFlags_NoNav);
        ImGui::PopStyleVar(3);
        // The Companions window must not cover its own grid.
        if (raise) ImGui::BringWindowToDisplayFront(ImGui::GetCurrentWindow());

        ImGui::InvisibleButton("##grid", ImVec2(a.w, a.h));
        std::vector<L::BarRect> rects;
        rects.reserve(layout.bars.size());
        for (const auto& b : layout.bars) rects.push_back(b.rect);
        const ImVec2 mouse = ImGui::GetIO().MousePos;
        const int bar = L::BarAt(rects, mouse.x, mouse.y);
        const int col = bar >= 0 ? L::ColAt(mouse.x - rects[static_cast<size_t>(bar)].x, static_cast<int>(rects[static_cast<size_t>(bar)].w), g.cols) : -1;
        const bool idle = IsIdle();

        if (ImGui::IsItemActivated()) {
            pressed_agent_ = 0;
            pressed_col_ = -1;
            if (idle && bar >= 0 && col >= 0) {
                pressed_agent_ = layout.bars[static_cast<size_t>(bar)].agent_id;
                pressed_col_ = col;
            }
        }
        if (ImGui::IsItemDeactivated()) {
            const uint32_t agent = std::exchange(pressed_agent_, 0);
            const int c = std::exchange(pressed_col_, -1);
            // Fire on release, on the same cell the press started on.
            if (agent && c >= 0 && bar >= 0 && col == c && layout.bars[static_cast<size_t>(bar)].agent_id == agent && IsIdle()) {
                OnCellClicked(layout.bars, static_cast<size_t>(bar), c);
            }
        }

        uint32_t hover_agent = 0;
        int hover_col = -1;
        if (idle && ImGui::IsItemHovered() && bar >= 0 && col >= 0) {
            hover_agent = layout.bars[static_cast<size_t>(bar)].agent_id;
            hover_col = col;
        }
        Paint(ImGui::GetWindowDrawList(), layout, s, hover_agent, hover_col);
        ImGui::End();
    }

    void Paint(ImDrawList* d, const party::Layout& layout, float s, uint32_t hover_agent, int hover_col)
    {
        const auto& g = settings_.grid;
        uint32_t active_agent = 0, flash_agent = 0;
        int active_col = -1, flash_col = -1;
        bool flash_error = false;
        {
            std::scoped_lock lock(mutex_);
            if (stage_ != Stage::Idle) {
                active_agent = agent_;
                active_col = col_;
            }
            if (flash_agent_ && NowMs() < flash_until_) {
                flash_agent = flash_agent_;
                flash_col = flash_col_;
                flash_error = flash_error_;
            }
        }

        const float stroke = 1.5f * s;
        for (const auto& bar : layout.bars) {
            const auto& r = bar.rect;
            const int iw = static_cast<int>(r.w);
            auto P = [&](float x, float y) { return ImVec2(r.x + x, r.y + y); };
            auto cell = [&](int c, uint32_t argb) {
                if (c < 0 || c >= g.cols) return;
                d->AddRectFilled(P(L::LineAt(c, iw, g.cols), 0), P(L::LineAt(c + 1, iw, g.cols), r.h), Argb(argb));
            };

            d->AddRectFilled(P(0, 0), P(r.w, r.h), Argb(0x0D121317));
            for (int c = 0; c < g.cols; ++c) {
                if (const auto tint = L::ColumnTintArgb(g.colors[static_cast<size_t>(c)])) cell(c, tint);
            }
            if (bar.agent_id == hover_agent) cell(hover_col, 0x26E3B341);
            if (bar.agent_id == pressed_agent_) cell(pressed_col_, 0x73E3B341);
            if (bar.agent_id == active_agent) cell(active_col, 0x99E3B341);
            if (bar.agent_id == flash_agent) cell(flash_col, flash_error ? 0xB3FF6B5E : 0x99E3B341);

            for (int c = 1; c < g.cols; ++c) {
                const float x = L::LineAt(c, iw, g.cols);
                d->AddLine(P(x, 0), P(x, r.h), Argb(0x8CE3B341), stroke);
            }
            d->AddRect(P(0, 0), P(r.w, r.h), Argb(0xB3E3B341), 0.0f, 1.0f * s);
            DrawCellLabels(d, r, s);
        }
    }

    void DrawCellLabels(ImDrawList* d, const L::BarRect& r, float s)
    {
        const auto& g = settings_.grid;
        const float cell_w = r.w / static_cast<float>(g.cols);
        const float size = std::min(r.h * 0.55f, 12.0f * s);
        if (size < 7.0f) return;
        ImFont* font = sdk::Host().font_bold;
        ImGui::PushFont(font, size);
        for (int c = 0; c < g.cols; ++c) {
            const std::string label = ColumnLabel(c);
            const ImVec2 ts = ImGui::CalcTextSize(label.c_str());
            if (ts.x > cell_w - 4 * s) continue;
            const float cx = r.x + (static_cast<float>(c) + 0.5f) * cell_w;
            const float cy = r.y + r.h / 2;
            const ImVec2 pos(std::round(cx - ts.x / 2), std::round(cy - ts.y / 2));
            d->AddText(font, size, ImVec2(pos.x + 1, pos.y + 1), IM_COL32(0, 0, 0, 0xE6), label.c_str());
            d->AddText(font, size, pos, Argb(0xF2FFE08A), label.c_str());
        }
        ImGui::PopFont();
    }

    // ------------------------------------------------------------------ actions

    std::string ColumnLabel(int c) const
    {
        const auto& g = settings_.grid;
        if (g.mode != "keys") return std::to_string(g.slots[static_cast<size_t>(c)]);
        const auto& t = g.keys[static_cast<size_t>(c)];
        if (t.empty()) return "–";
        const auto k = keys::Parse(t);
        return k.valid() ? k.label : "?";
    }

    static std::string KeyError(const std::string& text)
    {
        if (text.empty()) return "no key";
        const auto k = keys::Parse(text);
        return k.valid() ? std::string{} : k.error;
    }

    bool IsIdle()
    {
        std::scoped_lock lock(mutex_);
        return stage_ == Stage::Idle;
    }

    void OnCellClicked(const std::vector<party::Bar>& bars, size_t bar, int col)
    {
        auto& g = settings_.grid;
        const uint32_t agent = bars[bar].agent_id;
        if (!sdk::GameplayAllowed()) {
            sdk::Toast(sdk::LogLevel::Warn, TR("Healpad: paused here (PvP, loading screen or character select)"));
            return;
        }
        std::scoped_lock lock(mutex_);
        if (stage_ != Stage::Idle) return;
        keys_mode_ = g.mode == "keys";
        if (keys_mode_) {
            const int member = MemberIndex(bars, bar);
            if (member < 0 || member >= L::kSelectKeys) {
                sdk::Toast(sdk::LogLevel::Warn, member < 0 ? TR("Healpad: pets, allies and summons have no select key, use direct mode for them")
                                                           : TRF("Healpad: party member {} has no select key", member + 1));
                FlashLocked(agent, col, true);
                return;
            }
            const auto& select_text = g.row_keys[static_cast<size_t>(member)];
            select_ = keys::Parse(select_text);
            if (select_text.empty() || !select_.valid()) {
                sdk::Toast(sdk::LogLevel::Warn, TRF("Healpad: party member {} has no valid select key", member + 1));
                FlashLocked(agent, col, true);
                return;
            }
            skill_ = keys::Parse(g.keys[static_cast<size_t>(col)]);
            if (!skill_.valid()) {
                sdk::Toast(sdk::LogLevel::Warn, TRF("Healpad: column {} has no valid key", col + 1));
                FlashLocked(agent, col, true);
                return;
            }
        }
        else {
            slot_ = g.slots[static_cast<size_t>(col)];
        }
        agent_ = agent;
        col_ = col;
        started_ms_ = NowMs();
        stage_ = Stage::Select;
    }

    void FlashLocked(uint32_t agent, int col, bool error)
    {
        flash_agent_ = agent;
        flash_col_ = col;
        flash_error_ = error;
        flash_until_ = NowMs() + kFlashMs * (error ? 2 : 1);
    }

    void CancelLocked()
    {
        stage_ = Stage::Idle;
        col_ = -1;
    }

    void Cancel()
    {
        std::scoped_lock lock(mutex_);
        CancelLocked();
    }

    bool ColorPicker(int& color, float s)
    {
        bool changed = false;
        for (int i = 0; i < L::ColumnColorCount(); ++i) {
            if (i) ImGui::SameLine(0, 4 * s);
            ImGui::PushID(i);
            const ImVec2 p = ImGui::GetCursorScreenPos();
            const float size = ImGui::GetFrameHeight() * 0.8f;
            if (ImGui::InvisibleButton("##c", ImVec2(size, size))) {
                color = i;
                changed = true;
            }
            if (ImGui::IsItemHovered()) ImGui::SetTooltip("%s", L::kColorNames[static_cast<size_t>(i)]);
            auto* d = ImGui::GetWindowDrawList();
            const ImVec2 c(p.x + size / 2, p.y + size / 2);
            if (i == L::kColorNone) {
                d->AddCircle(c, size / 2 - 2, ui::color::TextSecondary, 0, 1.5f);
                d->AddLine(ImVec2(c.x - size / 3, c.y + size / 3), ImVec2(c.x + size / 3, c.y - size / 3), ui::color::TextSecondary, 1.5f);
            }
            else {
                d->AddCircleFilled(c, size / 2 - 2, Argb(L::ColumnSwatchArgb(i)));
            }
            if (color == i) d->AddCircle(c, size / 2, ui::color::Accent, 0, 2.0f);
            ImGui::PopID();
        }
        return changed;
    }

    void DrawPresets(bool& changed)
    {
        ImGui::SeparatorText(TR("Saved configurations"));
        const float s = sdk::Scale();
        ImGui::SetNextItemWidth(180 * s);
        ImGui::InputTextWithHint("##preset_name", TR("Name"), &preset_name_);
        ImGui::SameLine();
        if (ui::PrimaryButton(TR("Save"), "save")) {
            Preset p = settings_.grid;
            p.name = NormalizeName(preset_name_);
            if (const auto err = ValidateName(p.name); !err.empty()) {
                sdk::Toast(sdk::LogLevel::Warn, err);
            }
            else {
                p.Sanitize();
                switch (Put(settings_.presets, p)) {
                case PutResult::Added: sdk::Toast(sdk::LogLevel::Info, TR("Healpad: saved \"") + p.name + "\""); break;
                case PutResult::Replaced: sdk::Toast(sdk::LogLevel::Info, TR("Healpad: updated \"") + p.name + "\""); break;
                case PutResult::Full: sdk::Toast(sdk::LogLevel::Warn, TRF("Healpad: at most {} configurations", kMaxPresets)); break;
                }
                changed = true;
            }
        }
        ui::TextSecondary(TR("Saving under an existing name (any case) overwrites it. Click a name to put it into the field."));

        std::string remove;
        for (const auto& p : settings_.presets) {
            ImGui::PushID(p.name.c_str());
            if (ImGui::Selectable(p.name.c_str(), false, ImGuiSelectableFlags_AllowOverlap, ImVec2(ImGui::GetContentRegionAvail().x - 120 * s, 0))) {
                preset_name_ = p.name;
            }
            ImGui::SameLine();
            if (ImGui::SmallButton(TR("Load"))) {
                Cancel();
                settings_.grid = p;
                settings_.grid.name.clear();
                changed = true;
                sdk::Toast(sdk::LogLevel::Info, TR("Healpad: loaded \"") + p.name + "\"");
            }
            ImGui::SameLine();
            const bool armed = delete_armed_ == p.name;
            if (ImGui::SmallButton(armed ? TR("Delete?") : "X")) {
                if (armed) remove = p.name;
                else delete_armed_ = p.name;
            }
            ImGui::PopID();
        }
        if (!remove.empty()) {
            Remove(settings_.presets, remove);
            delete_armed_.clear();
            changed = true;
        }
    }

    std::mutex mutex_;
    Stage stage_ = Stage::Idle;
    bool keys_mode_ = false;
    keys::Result select_;
    keys::Result skill_;
    uint32_t agent_ = 0;
    int slot_ = 1;
    int col_ = -1;
    int64_t started_ms_ = 0;
    int64_t due_ms_ = 0;

    uint32_t flash_agent_ = 0;
    int flash_col_ = -1;
    bool flash_error_ = false;
    int64_t flash_until_ = 0;

    uint32_t pressed_agent_ = 0;
    int pressed_col_ = -1;

    float eye_grab_dx_ = 0.0f;  // mouse x minus the eye's left edge when the press started
    bool eye_dragged_ = false;

    std::string preset_name_;
    std::string delete_armed_;
    party::Instance last_instance_ = party::Instance::Loading;
    bool shown_ = false;  // eye state, not saved: hidden in outposts, shown in explorables
};

}

}

namespace gwr::core {

sdk::IModule* CreateHealpad()
{
    return new healpad::Healpad();
}

}
