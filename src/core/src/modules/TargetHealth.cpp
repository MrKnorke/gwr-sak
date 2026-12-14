#include "BuiltinModules.h"
#include "TargetInfoPanel.h"

#include "GameText.h"
#include "SkillIcons.h"
#include "GameUtil.h"
#include "EnemyArmor.h"

#include <gwr/sdk/Widget.h>
#include <gwr/ui/Theme.h>
#include <gwr/ui/Widgets.h>

#include <GWCA/Constants/Constants.h>
#include <GWCA/Constants/Skills.h>
#include <GWCA/GameEntities/Agent.h>
#include <GWCA/GameEntities/Item.h>
#include <GWCA/GameEntities/Skill.h>
#include <GWCA/Managers/AgentMgr.h>
#include <GWCA/Managers/GameThreadMgr.h>
#include <GWCA/Managers/ItemMgr.h>
#include <GWCA/Managers/MapMgr.h>
#include <GWCA/Managers/SkillbarMgr.h>
#include <GWCA/Managers/StoCMgr.h>
#include <GWCA/Packets/StoC.h>

#include <imgui_stdlib.h>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <format>
#include <mutex>
#include <string>
#include <unordered_map>
#include <utility>
#include <vector>
#include <gwr/I18n.h>

namespace gwr::core {

inline namespace targethealth_impl {

// GWToolbox's health thresholds: the first active one whose conditions match and whose
// percentage is above the target's health picks the color.
struct HealthThreshold {
    bool active = true;
    std::string name;
    int model_id = 0;  // 0 = any target
    int skill_id = 0;  // 0 = always; else only while this skill is on your bar
    int map_id = 0;    // 0 = any map
    int value = 0;     // percent; applies below this
    ImU32 color = IM_COL32(255, 255, 255, 255);
};

struct TargetHealthSettings {
    bool show_bar = true;
    bool show_absolute = true;
    bool show_name = true;  // "Lv. 23 Name" on a line above the percentage
    bool show_weaknesses = true;  // the foe's lowest armor ratings (from data/enemy_armor.csv) next to the percentage
    bool hide_in_outposts = false;
    bool lock_position = false;  // fixed: no moving, no layout-mode background or outline
    bool band_colors = true;  // green/orange/red when no threshold matches
    bool tint_background = true;  // red foes, green friendly NPCs, yellow items/gadgets, blue players/heroes/henchmen
    float size = 22.0f;
    float name_size = 16.0f;
    float bar_width = 180.0f;
    bool show_conditions = true;    // Bleeding, Burning, Poisoned, ... below the bar, as icons
    bool show_hexes = true;         // hexes, hex degeneration
    bool show_enchantments = true;  // enchantments and weapon spells
    float status_icon_size = 24.0f;
    std::vector<HealthThreshold> thresholds;
    bool thresholds_seeded = false;
    TargetInfoSettings info;  // the wiki window (formerly the separate Target Info module)
};

class TargetHealth final : public sdk::ModuleBase<TargetHealthSettings> {
public:
    TargetHealth() : ModuleBase("target_health") {}

    void __cdecl Initialize() override
    {
        GW::StoC::RegisterPacketCallback<GW::Packet::StoC::GenericValue>(
            &value_entry_, [this](GW::HookStatus*, GW::Packet::StoC::GenericValue* p) { OnValue(p->value_id, p->agent_id, 0, p->value); },
            0x8000);
        // For skill activations GW fills this packet the other way round: `target` is the caster, `caster` the victim.
        GW::StoC::RegisterPacketCallback<GW::Packet::StoC::GenericValueTarget>(
            &value_target_entry_,
            [this](GW::HookStatus*, GW::Packet::StoC::GenericValueTarget* p) {
                uint32_t caster = p->target, victim = p->caster;
                // Cross-check with the agents' current skill in case the order differs for some packet.
                const auto* a = Living(caster);
                const auto* b = Living(victim);
                if (a && b && a->skill != p->value && b->skill == p->value) std::swap(caster, victim);
                OnValue(p->Value_id, caster, victim, p->value);
            },
            0x8000);
        GW::StoC::RegisterPacketCallback<GW::Packet::StoC::MapLoaded>(&map_entry_, [this](GW::HookStatus*, GW::Packet::StoC::MapLoaded*) {
            std::scoped_lock lock(mutex_);
            casting_.clear();
            seen_.clear();
        }, 0x8000);
    }

    void __cdecl Terminate() override
    {
        GW::StoC::RemoveCallbacks(&value_entry_);
        GW::StoC::RemoveCallbacks(&value_target_entry_);
        GW::StoC::RemoveCallbacks(&map_entry_);
        info_panel_.Terminate();
    }

    void __cdecl Draw(bool* visible) override
    {
        // The normal target window is always drawn while the module is active; the top-bar toggle only
        // shows or hides the wiki detail window.
        info_panel_.Draw(settings_.info, visible);
        if (settings_.hide_in_outposts && GW::Map::GetInstanceType() == GW::Constants::InstanceType::Outpost && !sdk::LayoutMode()) return;
        // Nothing targeted: the window is hidden, in layout mode too.
        const GW::Agent* agent = GW::Agents::GetTarget();
        if (!agent) return;
        const GW::AgentLiving* target = agent->GetAsAgentLiving();
        const auto* vp = ImGui::GetMainViewport();
        const ImVec2 default_pos(vp->Size.x * 0.5f - 90.0f, 150.0f);

        CloseAnchor close;
        if (!target) {
            // An item on the ground or a gadget (signal fire, chest, lever): its name, nothing else.
            const std::string name = agent->GetIsItemType() ? ItemName(agent->GetAsAgentItem()) : game_text::AgentName(agent->agent_id);
            if (name.empty()) return;
            if (BeginTinted(agent, default_pos)) {
                auto* draw = ImGui::GetWindowDrawList();
                draw->ChannelsSplit(2);
                draw->ChannelsSetCurrent(1);
                sdk::OutlinedText(sdk::Host().font_bold, settings_.name_size, ui::color::Text, name.c_str());
                close = ReserveClose();
                draw->ChannelsSetCurrent(0);
                DrawTint(draw, ImGui::GetCursorScreenPos().y);
                draw->ChannelsMerge();
            }
            sdk::EndWidget();
            DrawCloseButton(close);
            return;
        }

        const float hp = std::clamp(target->hp, 0.0f, 1.0f);
        std::string text = std::format("{:.0f} %", hp * 100.0f);
        if (settings_.show_absolute && target->max_hp > 0) {
            text += std::format("   {} / {}", static_cast<int>(std::round(hp * static_cast<float>(target->max_hp))), target->max_hp);
        }

        if (BeginTinted(agent, default_pos)) {
            auto* window_draw = ImGui::GetWindowDrawList();
            window_draw->ChannelsSplit(2);
            window_draw->ChannelsSetCurrent(1);
            const ImU32 color = ColorFor(target, hp);
            const std::string label = NameLabel(target);
            if (!label.empty()) {
                sdk::OutlinedText(sdk::Host().font_regular, settings_.name_size, ui::color::Text, label.c_str());
                close = ReserveClose();
            }
            sdk::OutlinedText(sdk::Host().font_bold, settings_.size, color, text.c_str());
            const ImVec2 hp_min = ImGui::GetItemRectMin();
            const ImVec2 hp_max = ImGui::GetItemRectMax();
            // The foe's weakest armor types beside the percentage: the wiki's armor ratings (embedded table), English names.
            if (const std::string weak = WeaknessLabel(target); !weak.empty()) {
                const float weak_size = std::max(12.0f, settings_.size * 0.6f);
                ImGui::SameLine(0, 10.0f * sdk::Scale());
                ImGui::PushFont(sdk::Host().font_regular, weak_size);
                const float weak_h = ImGui::CalcTextSize(weak.c_str()).y;
                ImGui::PopFont();
                ImGui::SetCursorPosY(ImGui::GetCursorPosY() + std::max(0.0f, (hp_max.y - hp_min.y - weak_h) * 0.5f));
                sdk::OutlinedText(sdk::Host().font_regular, weak_size, kWeaknessColor, weak.c_str());
            }
            if (label.empty()) close = ReserveClose(hp_min, hp_max);
            if (settings_.show_bar) {
                const ImVec2 p = ImGui::GetCursorScreenPos();
                const float w = settings_.bar_width * sdk::Scale();
                const float h = 6.0f * sdk::Scale();
                auto* draw = ImGui::GetWindowDrawList();
                draw->AddRectFilled(p, ImVec2(p.x + w, p.y + h), IM_COL32(0, 0, 0, 160), h * 0.5f);
                draw->AddRectFilled(p, ImVec2(p.x + w * hp, p.y + h), color, h * 0.5f);
                ImGui::Dummy(ImVec2(w, h));
            }
            // The tint only backs the details above; the status icons below sit on the bare window.
            window_draw->ChannelsSetCurrent(0);
            DrawTint(window_draw, ImGui::GetCursorScreenPos().y);
            window_draw->ChannelsMerge();
            DrawStatus(target);
        }
        sdk::EndWidget();
        DrawCloseButton(close);
    }

    void __cdecl DrawSettings() override
    {
        bool changed = false;
        if (ImGui::BeginTabBar("##target_tabs")) {
            if (ImGui::BeginTabItem(TR("Display"))) {
                changed |= DrawDisplaySettings();
                ImGui::EndTabItem();
            }
            if (ImGui::BeginTabItem(TR("Wiki info"))) {
                changed |= info_panel_.DrawSettings(settings_.info);
                ImGui::EndTabItem();
            }
            ImGui::EndTabBar();
        }
        if (changed) RequestSave();
    }

private:
    bool DrawDisplaySettings()
    {
        bool changed = ImGui::Checkbox(TR("Show health bar"), &settings_.show_bar);
        changed |= ImGui::Checkbox(TR("Show absolute HP (when the game reports it)"), &settings_.show_absolute);
        changed |= ImGui::Checkbox(TR("Show target name and level"), &settings_.show_name);
        changed |= ui::CheckboxHelp(TR("Show weaknesses"), &settings_.show_weaknesses,
                                    TR("The armor types a foe resists least (Guild Wars Wiki data bundled with the tool), next to the "
                                       "percentage. Undead (skeletons, zombies, mummies) also take double damage from Holy; a \"?\" "
                                       "marks a weakness only many of that creature type have (plants: Fire, Slashing)."));
        changed |= ImGui::Checkbox(TR("Hide in outposts"), &settings_.hide_in_outposts);
        changed |= ui::CheckboxHelp(TR("Lock position"), &settings_.lock_position,
                                    TR("Keeps the target window where it is: it can't be moved in layout mode and gets no dark layout background."));
        changed |= ui::CheckboxHelp(TR("Color by health band"), &settings_.band_colors,
                                    TR("Green above 50%, orange above 25%, red below, when no threshold matches. "
                                    "Off: white unless a threshold matches."));
        changed |= ui::CheckboxHelp(TR("Tint background by target type"), &settings_.tint_background,
                                    TR("Red for foes, green for friendly NPCs, yellow for items and objects, blue for players, heroes and henchmen."));
        changed |= ImGui::SliderFloat(TR("Text size"), &settings_.size, 12.0f, 64.0f, TR("%.0f px"));
        if (settings_.show_name) changed |= ImGui::SliderFloat(TR("Name text size"), &settings_.name_size, 10.0f, 48.0f, TR("%.0f px"));
        {
            // Stored in pixels; shown as a percentage of the default width (180 px = 100 %).
            float pct = settings_.bar_width / 1.8f;
            if (ImGui::SliderFloat(TR("Bar width"), &pct, 30.0f, 330.0f, "%.0f %%")) {
                settings_.bar_width = pct * 1.8f;
                changed = true;
            }
        }
        changed |= ui::CheckboxHelp(TR("Show conditions"), &settings_.show_conditions,
                                    TR("Every condition on the target as its icon: Bleeding, Burning, Poison, Disease, Blindness, "
                                       "Dazed, Weakness or Cracked Armor (the game shows both the same), Deep Wound and Crippled."));
        changed |= ui::CheckboxHelp(TR("Show hexes"), &settings_.show_hexes,
                                    TR("Hexes as their skill icons, plus a purple tile with an arrow when a hex degenerates the "
                                       "target's Health. The game only says whether a foe is hexed, not with what: the icons come "
                                       "from casts seen nearby. A hex cast before you came close shows as a purple \"?\"."));
        changed |= ui::CheckboxHelp(TR("Show enchantments"), &settings_.show_enchantments,
                                    TR("Enchantments and weapon spells as their skill icons, from casts seen nearby. Ones cast "
                                       "earlier show as a blue (enchantment) or yellow (weapon spell) \"?\"."));
        if (settings_.show_conditions || settings_.show_hexes || settings_.show_enchantments) {
            changed |= ImGui::SliderFloat(TR("Status icon size"), &settings_.status_icon_size, 12.0f, 64.0f, TR("%.0f px"));
        }
        changed |= DrawThresholds();
        return changed;
    }

    TargetInfoPanel info_panel_;

protected:
    void OnSettingsLoaded() override
    {
        if (settings_.thresholds_seeded) return;
        // GWToolbox's two starting thresholds, off until the player turns them on.
        settings_.thresholds.push_back({false, "\"Finish Him!\"", 0, static_cast<int>(GW::Constants::SkillID::Finish_Him), 0, 50,
                                        IM_COL32(255, 255, 0, 255)});
        settings_.thresholds.push_back({false, "Edge of Extinction", 0, 0, 0, 90, IM_COL32(0, 255, 0, 255)});
        settings_.thresholds_seeded = true;
    }

private:
    using Clock = std::chrono::steady_clock;

    // One icon below the bar: a skill's icon (conditions are skills too), or without a skill a tile in
    // `color` that says the target has something of that kind, cast before it could be seen.
    struct StatusTag {
        uint32_t skill_id;
        ImU32 color;          // frame around the icon, fill of the tile
        bool degen = false;   // tile: degeneration arrow instead of "?"
    };

    enum class EffectKind : uint8_t { Hex, Enchantment, WeaponSpell };

    static constexpr ImU32 kWeaknessColor = IM_COL32(255, 170, 70, 255);

    static const char* DamageTypeName(const std::string& type)
    {
        if (type == "Blunt") return TR("Blunt");
        if (type == "Piercing") return TR("Piercing");
        if (type == "Slashing") return TR("Slashing");
        if (type == "Cold") return TR("Cold");
        if (type == "Earth") return TR("Earth");
        if (type == "Fire") return TR("Fire");
        if (type == "Lightning") return TR("Lightning");
        if (type == "Holy") return TR("Holy");
        if (type == "Dark") return TR("Dark");
        return type.c_str();
    }

    // "Weak: Blunt, Fire" for the armor types with the lowest rating in the embedded wiki table (all of them
    // on a tie, nothing when every type is equal) plus what its creature type adds. Empty for NPCs the
    // table doesn't know. Cached for the last NPC name.
    const std::string& WeaknessLabel(const GW::AgentLiving* target)
    {
        static const std::string kNone;
        const std::string name = game_text::AgentName(target->agent_id, game_text::kEnglish);
        // One log line per target (not per frame) saying why no weakness is shown.
        if (target->agent_id != logged_agent_ || name != logged_name_) {
            logged_agent_ = target->agent_id;
            logged_name_ = name;
            sdk::Log(sdk::LogLevel::Info, "target_health", "weakness check: agent {} name '{}' npc={} setting={} layout={}", target->agent_id, name,
                     target->IsNPC(), settings_.show_weaknesses, sdk::LayoutMode());
        }
        if (!settings_.show_weaknesses || !target->IsNPC()) return kNone;
        if (name.empty() || name == " ") return kNone;
        if (weakness_name_ == name) return weakness_text_;
        weakness_name_ = name;
        weakness_text_.clear();
        const auto weak = enemy_armor::WeaknessesOf(enemy_armor::Embedded(), name);
        sdk::Log(sdk::LogLevel::Debug, "target_health", "weaknesses for '{}': {} found{}", name, weak.size(),
                 enemy_armor::Embedded().Find(name) ? "" : " (not in the armor table)");
        if (weak.empty()) return weakness_text_;
        weakness_text_ = std::string(TR("Weak")) + ": ";
        for (size_t i = 0; i < weak.size(); ++i) {
            weakness_text_ += (i ? ", " : "") + std::string(DamageTypeName(weak[i].damage));
            if (weak[i].doubled) weakness_text_ += " x2";
            if (weak[i].uncertain) weakness_text_ += "?";
        }
        return weakness_text_;
    }

    // A hex, enchantment or weapon spell seen landing on an agent.
    struct SeenEffect {
        uint32_t skill_id;
        EffectKind kind;
        Clock::time_point expires;  // time_point::max(): maintained or unknown duration
    };

    // Where the clear-target button goes: the top line's height and the widget window's right edge.
    struct CloseAnchor {
        bool valid = false;
        float right = 0.0f;
        float top = 0.0f;
        float height = 0.0f;
    };

    static float CloseSize() { return 14.0f * sdk::Scale(); }

    // Called right after the widget's first line: keeps room for the X at its end.
    static CloseAnchor ReserveClose() { return ReserveClose(ImGui::GetItemRectMin(), ImGui::GetItemRectMax()); }

    // Same, for a first line whose height is `min`..`max` (the last item may be a smaller one beside it).
    static CloseAnchor ReserveClose(ImVec2 min, ImVec2 max)
    {
        ImGui::SameLine(0, 6.0f * sdk::Scale());
        ImGui::Dummy(ImVec2(CloseSize(), max.y - min.y));
        // BeginWidget pads the window by 8 px on the sides.
        return {true, ImGui::GetWindowPos().x + ImGui::GetWindowSize().x - 8.0f, min.y, max.y - min.y};
    }

    // A small X at the top right that clears the target. Its own window: the widget is click-through.
    static void DrawCloseButton(const CloseAnchor& anchor)
    {
        if (!anchor.valid || sdk::LayoutMode()) return;
        const float s = CloseSize();
        ImGui::SetNextWindowPos(ImVec2(anchor.right - s, anchor.top + std::max(0.0f, (anchor.height - s) * 0.5f)));
        ImGui::SetNextWindowSize(ImVec2(s, s));
        ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(0, 0));
        ImGui::PushStyleVar(ImGuiStyleVar_WindowBorderSize, 0.0f);
        ImGui::PushStyleVar(ImGuiStyleVar_WindowMinSize, ImVec2(4, 4));
        const bool open = ImGui::Begin("##gwr_target_clear", nullptr,
                                       ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoBackground | ImGuiWindowFlags_NoSavedSettings |
                                           ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoFocusOnAppearing | ImGuiWindowFlags_NoNav |
                                           ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse);        ImGui::PopStyleVar(3);
        if (open) {
            const ImVec2 p = ImGui::GetCursorScreenPos();
            const bool clicked = ImGui::InvisibleButton("##clear", ImVec2(s, s));
            const bool hovered = ImGui::IsItemHovered();
            auto* draw = ImGui::GetWindowDrawList();
            draw->AddRectFilled(p, ImVec2(p.x + s, p.y + s), hovered ? IM_COL32(200, 40, 40, 230) : IM_COL32(0, 0, 0, 140), 3.0f * sdk::Scale());
            const float m = s * 0.28f;
            const ImVec2 a(p.x + m, p.y + m), b(p.x + s - m, p.y + s - m);
            const float thick = 1.6f * sdk::Scale();
            const ImU32 color = hovered ? IM_COL32(255, 255, 255, 255) : IM_COL32(220, 220, 220, 170);
            for (const auto& [c, t] : {std::pair{IM_COL32(0, 0, 0, 200), thick + 1.5f}, std::pair{color, thick}}) {
                draw->AddLine(a, b, c, t);
                draw->AddLine(ImVec2(a.x, b.y), ImVec2(b.x, a.y), c, t);
            }
            if (hovered) ImGui::SetTooltip("%s", TR("Clear target"));
            if (clicked) GW::GameThread::Enqueue([] { GW::Agents::ChangeTarget(static_cast<GW::AgentID>(0)); });
        }
        ImGui::End();
    }

    // Conditions, hexes and enchantments of the target as icons below the bar, one row per group.
    void DrawStatus(const GW::AgentLiving* target)
    {
        if (!settings_.show_conditions && !settings_.show_hexes && !settings_.show_enchantments) return;
        // No target, no status: not even sample icons in layout mode.
        if (!target || target->GetIsDead()) return;
        std::vector<StatusTag> conditions, hexes, enchantments, weapon_spells;
        AddConditions(*target, conditions);
        CollectSeenEffects(*target, hexes, enchantments, weapon_spells);
        if (target->GetIsDegenHexed()) hexes.push_back({0, kHexDegenColor, true});
        // Four fixed rows of equal height (conditions, hexes, enchantments, weapon spells), each reserved even
        // when empty so the area never jumps; they sit on the transparent part of the window. One size for all: up to twice the set size while everything fits
        // on one line, shrinking as icons pile up (a row never wraps).
        const float min_size = std::max(settings_.status_icon_size, 8.0f) * sdk::Scale();
        const float max_w = std::max(settings_.bar_width * sdk::Scale(), min_size);
        size_t n = 1;
        n = std::max({n, conditions.size(), hexes.size(), enchantments.size(), weapon_spells.size()});
        const float gaps = static_cast<float>(n - 1);
        float size = max_w / (static_cast<float>(n) + 0.12f * gaps);
        const float gap_guess = std::max(2.0f, size * 0.12f);
        size = std::min(size, (max_w - gap_guess * gaps) / static_cast<float>(n));
        size = std::clamp(size, 8.0f * sdk::Scale(), min_size * 2.0f);
        FlowIcons(settings_.show_conditions ? conditions : std::vector<StatusTag>{}, size);
        FlowIcons(settings_.show_hexes ? hexes : std::vector<StatusTag>{}, size);
        FlowIcons(settings_.show_enchantments ? enchantments : std::vector<StatusTag>{}, size);
        FlowIcons(settings_.show_enchantments ? weapon_spells : std::vector<StatusTag>{}, size);
    }

    // One row of icons side by side; an empty row still takes its height.
    void FlowIcons(const std::vector<StatusTag>& tags, float size) const
    {
        if (tags.empty()) {
            ImGui::Dummy(ImVec2(1.0f, size));
            return;
        }
        const float gap = std::max(2.0f, size * 0.12f);
        for (size_t i = 0; i < tags.size(); ++i) {
            if (i) ImGui::SameLine(0, gap);
            const ImVec2 a = ImGui::GetCursorScreenPos();
            ImGui::Dummy(ImVec2(size, size));
            DrawIcon(ImGui::GetWindowDrawList(), tags[i], a, ImVec2(a.x + size, a.y + size));
        }
    }

    static void DrawIcon(ImDrawList* draw, const StatusTag& tag, ImVec2 a, ImVec2 b)
    {
        const float s = b.x - a.x;
        const float frame = std::max(1.0f, s * 0.07f);
        if (tag.skill_id) {
            draw->AddRectFilled(a, b, IM_COL32(0, 0, 0, 200));
            skill_icons::Draw(draw, tag.skill_id, ImVec2(a.x + frame, a.y + frame), ImVec2(b.x - frame, b.y - frame));
            draw->AddRect(a, b, tag.color, 0.0f, frame);
            return;
        }
        draw->AddRectFilled(a, b, ui::WithAlpha(tag.color, 0.85f), s * 0.12f);
        draw->AddRect(a, b, IM_COL32(0, 0, 0, 200), s * 0.12f, frame);
        const ImU32 ink = IM_COL32(0x10, 0x10, 0x10, 0xFF);
        if (tag.degen) {
            // Two arrows pointing down, like the game's degeneration pips.
            const float cx = (a.x + b.x) * 0.5f, w = s * 0.22f, h = s * 0.2f;
            for (const float y : {a.y + s * 0.25f, a.y + s * 0.52f}) {
                draw->AddTriangleFilled(ImVec2(cx - w, y), ImVec2(cx + w, y), ImVec2(cx, y + h), ink);
            }
            return;
        }
        ImFont* font = sdk::Host().font_bold;
        const float font_size = s * 0.7f;
        ImGui::PushFont(font, font_size);
        const ImVec2 ts = ImGui::CalcTextSize("?");
        ImGui::PopFont();
        draw->AddText(font, font_size, ImVec2((a.x + b.x - ts.x) * 0.5f, (a.y + b.y - ts.y) * 0.5f), ink, "?");
    }

    // Conditions show as visual effects on the model, which the game keeps for every agent.
    enum Condition : uint32_t {
        kBleed = 1 << 0, kBurn = 1 << 1, kPoison = 1 << 2, kDisease = 1 << 3, kBlind = 1 << 4,
        kDazed = 1 << 5, kWeakness = 1 << 6, kDeepWound = 1 << 7, kCrippled = 1 << 8,
    };

    static uint32_t VisibleConditions(const GW::AgentLiving& t)
    {
        using E = GW::Constants::EffectID;
        auto& list = const_cast<GW::VisibleEffectList&>(t.visible_effects);
        uint32_t found = 0;
        auto* link = list.Get();
        for (int guard = 0; guard < 128; ++guard) {
            const GW::VisibleEffect* e = link->Next();
            if (!e) break;
            if (!e->has_ended) {
                switch (e->id) {
                case E::bleeding: found |= kBleed; break;
                case E::burning: found |= kBurn; break;
                case E::poison: found |= kPoison; break;
                case E::disease: found |= kDisease; break;
                case E::blind: found |= kBlind; break;
                case E::dazed: found |= kDazed; break;
                case E::weakness: found |= kWeakness; break;  // also Cracked Armor
                default: break;
                }
            }
            link = link->NextLink();
        }
        return found;
    }

    static void AddConditions(const GW::AgentLiving& t, std::vector<StatusTag>& tags)
    {
        uint32_t c = VisibleConditions(t);
        // Burning has no flag of its own: without the visual effect, estimate it from the degeneration.
        if (!c && LikelyBurning(t)) c |= kBurn;
        if (t.GetIsBleeding()) c |= kBleed;
        if (t.GetIsPoisoned()) c |= kPoison;
        if (t.GetIsDeepWounded()) c |= kDeepWound;
        if (t.GetIsCrippled()) c |= kCrippled;
        using S = GW::Constants::SkillID;
        static constexpr struct {
            uint32_t bit;
            S skill;
        } kSkills[] = {
            {kBleed, S::Bleeding}, {kBurn, S::Burning},       {kPoison, S::Poison},
            {kDisease, S::Disease}, {kBlind, S::Blind},        {kDazed, S::Dazed},
            {kWeakness, S::Weakness}, {kDeepWound, S::Deep_Wound}, {kCrippled, S::Crippled},
        };
        for (const auto& n : kSkills) {
            if (c & n.bit) tags.push_back({static_cast<uint32_t>(n.skill), kConditionColor});
        }
        if (!c && t.GetIsConditioned()) tags.push_back({0, kConditionColor});
    }

    // Burning has no flag of its own. Bleeding (-3) and Poison (-4) are known; a conditioned target whose
    // Health drops by at least Burning's 7 pips more than those explain is most likely burning. Under a
    // degen hex the share of the hex is unknown (Disease plus a 3-pip hex would look the same), so no guess.
    static bool LikelyBurning(const GW::AgentLiving& t)
    {
        if (!t.GetIsConditioned() || t.GetIsDegenHexed()) return false;
        const float max_hp = t.max_hp > 0 && t.max_hp < 100000 ? static_cast<float>(t.max_hp)
                                                               : static_cast<float>(t.level * 20 + 100);
        // hp_pips is the fraction of max Health per second; values beyond any real fraction are whole pips.
        const float pips = std::fabs(t.hp_pips) > 1.0f ? t.hp_pips : t.hp_pips * max_hp / 2.0f;
        const float known = (t.GetIsBleeding() ? 3.0f : 0.0f) + (t.GetIsPoisoned() ? 4.0f : 0.0f);
        return -pips - known >= 6.5f;
    }

    // Hexes and enchantments seen landing on the target. The game only flags that a foe is
    // hexed or enchanted: a flag that went off drops every tracked effect of that kind.
    void CollectSeenEffects(const GW::AgentLiving& t, std::vector<StatusTag>& hexes, std::vector<StatusTag>& enchantments,
                            std::vector<StatusTag>& weapon_spells)
    {
        bool named_hex = false, named_enchant = false, named_weapon = false;
        {
            std::scoped_lock lock(mutex_);
            if (const auto it = seen_.find(t.agent_id); it != seen_.end()) {
                const auto now = Clock::now();
                auto& list = it->second;
                std::erase_if(list, [&](const SeenEffect& e) {
                    if (e.expires <= now) return true;
                    switch (e.kind) {
                    case EffectKind::Hex: return !t.GetIsHexed();
                    case EffectKind::Enchantment: return !t.GetIsEnchanted();
                    default: return !t.GetIsWeaponSpelled();
                    }
                });
                for (const auto& e : list) {
                    if (e.kind == EffectKind::Hex) {
                        hexes.push_back({e.skill_id, kHexColor});
                        named_hex = true;
                    }
                    else if (e.kind == EffectKind::Enchantment) {
                        enchantments.push_back({e.skill_id, kEnchantColor});
                        named_enchant = true;
                    }
                    else {
                        weapon_spells.push_back({e.skill_id, kWeaponSpellColor});
                        named_weapon = true;
                    }
                }
                if (list.empty()) seen_.erase(it);
            }
        }
        if (!named_hex && t.GetIsHexed()) hexes.push_back({0, kHexColor});
        if (!named_enchant && t.GetIsEnchanted()) enchantments.push_back({0, kEnchantColor});
        if (!named_weapon && t.GetIsWeaponSpelled()) weapon_spells.push_back({0, kWeaponSpellColor});
    }

    // --- cast tracking ------------------------------------------------------------------------------

    static const GW::AgentLiving* Living(uint32_t id)
    {
        const auto* a = GW::Agents::GetAgentByID(id);
        return a ? a->GetAsAgentLiving() : nullptr;
    }

    void OnValue(uint32_t value_id, uint32_t caster, uint32_t victim, uint32_t skill_id)
    {
        namespace V = GW::Packet::StoC::GenericValueID;
        switch (value_id) {
        case V::skill_activated:
        case V::attack_skill_activated:
        case V::instant_skill_activated:
        case V::skill_finished:
        case V::attack_skill_finished:
        case V::skill_stopped:
        case V::attack_skill_stopped:
        case V::interrupted: break;
        default: return;
        }
        if (!victim) victim = caster;
        std::scoped_lock lock(mutex_);
        switch (value_id) {
        case V::skill_activated:
        case V::attack_skill_activated:
            casting_[caster] = {skill_id, victim};
            return;
        case V::instant_skill_activated:
            Land(skill_id, victim);
            return;
        case V::skill_finished:
        case V::attack_skill_finished:
            if (const auto it = casting_.find(caster); it != casting_.end()) {
                Land(it->second.first, it->second.second);
                casting_.erase(it);
            }
            return;
        default:  // stopped or interrupted: nothing landed
            casting_.erase(caster);
            return;
        }
    }

    // Called with mutex_ held.
    void Land(uint32_t skill_id, uint32_t victim)
    {
        const GW::Skill* s = GW::SkillbarMgr::GetSkillConstantData(static_cast<GW::Constants::SkillID>(skill_id));
        if (!s) return;
        EffectKind kind;
        switch (s->type) {
        case GW::Constants::SkillType::Hex: kind = EffectKind::Hex; break;
        case GW::Constants::SkillType::Enchantment: kind = EffectKind::Enchantment; break;
        case GW::Constants::SkillType::WeaponSpell: kind = EffectKind::WeaponSpell; break;
        default: return;
        }
        // The caster's attribute rank is unknown: keep it for the longest duration the skill can have.
        const auto now = Clock::now();
        const uint32_t seconds = std::max(s->duration0, s->duration15);
        const auto expires = seconds ? now + std::chrono::seconds(seconds + 1) : Clock::time_point::max();
        auto& list = seen_[victim];
        std::erase_if(list, [&](const SeenEffect& e) { return e.skill_id == skill_id || e.expires <= now; });
        list.push_back({skill_id, kind, expires});
    }

    static constexpr ImU32 kConditionColor = IM_COL32(230, 200, 140, 255);
    static constexpr ImU32 kHexColor = IM_COL32(190, 120, 255, 255);
    static constexpr ImU32 kHexDegenColor = IM_COL32(230, 80, 230, 255);
    static constexpr ImU32 kEnchantColor = IM_COL32(120, 200, 255, 255);
    static constexpr ImU32 kWeaponSpellColor = IM_COL32(255, 215, 120, 255);

    uint32_t logged_agent_ = 0;
    std::string logged_name_;
    std::string weakness_name_;  // the NPC weakness_text_ was built for
    std::string weakness_text_;
    std::mutex mutex_;
    std::unordered_map<uint32_t, std::pair<uint32_t, uint32_t>> casting_;  // caster -> (skill, victim)
    std::unordered_map<uint32_t, std::vector<SeenEffect>> seen_;           // agent -> effects seen landing
    GW::HookEntry value_entry_;
    GW::HookEntry value_target_entry_;
    GW::HookEntry map_entry_;

    // "Lv. 23 Carrion Devourer" in the game's language; empty when off or not decoded yet.
    std::string NameLabel(const GW::AgentLiving* target) const
    {
        if (!settings_.show_name || !target) return {};
        const auto& name = game_text::AgentName(target->agent_id);
        if (name.empty()) return {};
        // Players, heroes and henchmen: show the class; the level only while below the cap.
        bool ours = target->IsPlayer();
        if (!ours) {
            const auto party = game_util::PartyAgentIds(false);
            ours = std::find(party.begin(), party.end(), target->agent_id) != party.end();
        }
        if (!ours) return target->level > 0 ? TRF("Lv. {} {}", target->level, name) : name;

        // Class first, in the usual short form: "W/Rt Lv. 12 Devona".
        static constexpr const char* kClasses[] = {"", "W", "R", "Mo", "N", "Me", "E", "A", "Rt", "P", "D"};
        std::string label = target->level > 0 && target->level < 20 ? TRF("Lv. {} {}", target->level, name) : name;
        const auto prim = static_cast<unsigned>(target->primary);
        const auto sec = static_cast<unsigned>(target->secondary);
        if (prim > 0 && prim < 11) {
            std::string cls = kClasses[prim];
            if (sec > 0 && sec < 11) cls += std::string("/") + kClasses[sec];
            label = cls + " " + label;
        }
        return label;
    }

    // "250 Gold" / "Bone Staff" in the game's language, with the quantity; empty until decoded.
    static std::string ItemName(const GW::AgentItem* agent)
    {
        if (!agent) return {};
        const GW::Item* item = GW::Items::GetItemById(agent->item_id);
        if (item) {
            const wchar_t* enc = item->complete_name_enc ? item->complete_name_enc : item->name_enc;
            if (enc) return game_text::Decode(enc);
        }
        return game_text::AgentName(agent->agent_id);
    }

    // Begins the widget with a background tinted by what is targeted.
    bool BeginTinted(const GW::Agent* agent, ImVec2 default_pos)
    {
        tint_ = 0;
        if (!settings_.tint_background) return sdk::BeginWidget("Target Health##gwr", default_pos, 0.0f, settings_.lock_position);
        ImU32 tint = IM_COL32(200, 170, 30, 255);  // items, gadgets
        if (const GW::AgentLiving* l = agent->GetAsAgentLiving()) {
            const auto party = game_util::PartyAgentIds(false);
            const bool ours = l->IsPlayer() || std::find(party.begin(), party.end(), l->agent_id) != party.end();
            if (ours) tint = IM_COL32(40, 100, 220, 255);
            else if (l->allegiance == GW::Constants::Allegiance::Enemy) tint = IM_COL32(190, 30, 30, 255);
            else tint = IM_COL32(40, 160, 60, 255);
        }
        tint_ = ui::WithAlpha(tint, 0.6f);
        // The window itself stays clear: the tint is drawn by DrawTint behind the detail lines only.
        return sdk::BeginWidget("Target Health##gwr", default_pos, 0.0f, settings_.lock_position);
    }

    // Fills the top of the window down to screen y `bottom` with the target-type tint.
    void DrawTint(ImDrawList* draw, float bottom) const
    {
        if (!tint_) return;
        const ImVec2 pos = ImGui::GetWindowPos();
        draw->AddRectFilled(pos, ImVec2(pos.x + ImGui::GetWindowSize().x, bottom), tint_, ImGui::GetStyle().WindowRounding);
    }

    ImU32 tint_ = 0;

    ImU32 ColorFor(const GW::AgentLiving* target, float hp) const
    {
        if (target) {
            const auto map_id = static_cast<int>(GW::Map::GetMapID());
            for (const auto& t : settings_.thresholds) {
                if (!t.active) continue;
                if (t.model_id && t.model_id != static_cast<int>(target->player_number)) continue;
                if (t.map_id && t.map_id != map_id) continue;
                if (t.skill_id && !SkillOnBar(t.skill_id)) continue;
                if (hp * 100.0f < static_cast<float>(t.value)) return t.color;
            }
        }
        if (!settings_.band_colors) return ui::color::Text;
        return hp > 0.5f ? ui::color::Success : hp > 0.25f ? ui::color::Warning : ui::color::Error;
    }

    static bool SkillOnBar(int skill_id)
    {
        GW::Skillbar* bar = GW::SkillbarMgr::GetPlayerSkillbar();
        return bar && bar->IsValid() && bar->GetSkillById(static_cast<GW::Constants::SkillID>(skill_id));
    }

    bool DrawThresholds()
    {
        bool changed = false;
        const bool node = ImGui::TreeNodeEx(TR("Thresholds"), ImGuiTreeNodeFlags_FramePadding | ImGuiTreeNodeFlags_SpanAvailWidth);
        if (ImGui::IsItemHovered()) ImGui::SetTooltip(TR("The first matching threshold sets the color."));
        if (!node) return false;

        auto& list = settings_.thresholds;
        int move_up = -1, move_down = -1, remove = -1;
        for (int i = 0; i < static_cast<int>(list.size()); ++i) {
            auto& t = list[i];
            ImGui::PushID(i);
            const bool open = ImGui::TreeNodeEx("##params", ImGuiTreeNodeFlags_FramePadding | ImGuiTreeNodeFlags_SpanAvailWidth | ImGuiTreeNodeFlags_AllowOverlap);
            changed |= DrawThresholdHeader(t);
            if (open) {
                changed |= ImGui::InputText(TR("Name"), &t.name);
                ui::HelpTooltip(TR("A name to remember what this is for. Optional."));
                changed |= ImGui::InputInt(TR("Model ID"), &t.model_id);
                ui::HelpTooltip(TR("Only for targets with this model ID. 0 = any target."));
                changed |= ImGui::InputInt(TR("Skill ID"), &t.skill_id);
                ui::HelpTooltip(TR("Only while this skill is on your skill bar. 0 = always."));
                changed |= ImGui::InputInt(TR("Map ID"), &t.map_id);
                ui::HelpTooltip(TR("Only in this map. 0 = any map."));
                changed |= ImGui::SliderInt(TR("Percentage"), &t.value, 0, 100, TR("below %d %%"));
                changed |= ui::ColorEdit(TR("Color"), &t.color);

                const GW::AgentLiving* target = GW::Agents::GetTargetAsAgentLiving();
                ImGui::BeginDisabled(!target);
                if (ImGui::SmallButton(TR("Use target's model"))) {
                    t.model_id = static_cast<int>(target->player_number);
                    changed = true;
                }
                ImGui::EndDisabled();
                ImGui::SameLine();
                ImGui::BeginDisabled(!GW::Map::GetIsMapLoaded());
                if (ImGui::SmallButton(TR("Use current map"))) {
                    t.map_id = static_cast<int>(GW::Map::GetMapID());
                    changed = true;
                }
                ImGui::EndDisabled();

                const float spacing = ImGui::GetStyle().ItemInnerSpacing.x;
                const float width = (ImGui::CalcItemWidth() - spacing * 2) / 3;
                ImGui::BeginDisabled(i == 0);
                if (ImGui::Button(TR("Move up"), ImVec2(width, 0))) move_up = i;
                ImGui::EndDisabled();
                ImGui::SameLine(0, spacing);
                ImGui::BeginDisabled(i + 1 == static_cast<int>(list.size()));
                if (ImGui::Button(TR("Move down"), ImVec2(width, 0))) move_down = i;
                ImGui::EndDisabled();
                ImGui::SameLine(0, spacing);
                if (ImGui::Button(TR("Delete"), ImVec2(width, 0))) remove = i;
                ImGui::TreePop();
            }
            ImGui::PopID();
        }
        if (move_up > 0) std::swap(list[move_up], list[move_up - 1]);
        if (move_down >= 0 && move_down + 1 < static_cast<int>(list.size())) std::swap(list[move_down], list[move_down + 1]);
        if (remove >= 0) list.erase(list.begin() + remove);
        changed |= move_up > 0 || move_down >= 0 || remove >= 0;

        if (ImGui::Button(TR("Add threshold"))) {
            list.push_back({true, TR("New threshold"), 0, 0, 0, 50, IM_COL32(255, 255, 255, 255)});
            changed = true;
        }
        ImGui::TreePop();
        return changed;
    }

    static bool DrawThresholdHeader(HealthThreshold& t)
    {
        ImGui::SameLine(0, 18);
        const bool changed = ImGui::Checkbox("##active", &t.active);
        ImGui::SameLine();
        ImGui::ColorButton("##color", ImGui::ColorConvertU32ToFloat4(t.color), ImGuiColorEditFlags_NoTooltip);
        ImGui::SameLine();
        std::string label = std::format("{} (< {}%)", t.name.empty() ? "<unnamed>" : t.name, t.value);
        if (t.map_id) {
            const auto& map = game_text::MapName(static_cast<uint32_t>(t.map_id));
            label += map.empty() ? std::format("  map {}", t.map_id) : "  " + map;
        }
        ImGui::TextUnformatted(label.c_str());
        return changed;
    }
};

}

sdk::IModule* CreateTargetHealth()
{
    return new TargetHealth();
}

}
