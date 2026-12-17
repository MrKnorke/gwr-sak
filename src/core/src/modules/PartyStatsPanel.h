// Port of GWToolbox++ PartyStatisticsWindow (MIT): how often every party member used each skill, read from the
// game's skill packets. Counts start when you leave an outpost and are kept through all explorable maps of a run
// (and in the outpost afterwards), like in GWToolbox. Skills are drawn as their Gw.dat icons (profession-
// coloured tiles with the skill's initials while an icon loads). /skillstats posts them in party chat.
#pragma once
#include "PartyStatsLogic.h"
#include "game/GameText.h"
#include "game/GameUtil.h"
#include "game/PartyWindow.h"
#include "game/SkillIcons.h"

#include <gwr/TextUtil.h>
#include <gwr/sdk/ModuleBase.h>
#include <gwr/ui/Theme.h>
#include <gwr/ui/Widgets.h>

#include <GWCA/Constants/Constants.h>
#include <GWCA/GameEntities/Skill.h>
#include <GWCA/Managers/AgentMgr.h>
#include <GWCA/Managers/ChatMgr.h>
#include <GWCA/Managers/MapMgr.h>
#include <GWCA/Managers/PartyMgr.h>
#include <GWCA/Managers/SkillbarMgr.h>
#include <GWCA/Managers/StoCMgr.h>
#include <GWCA/Packets/StoC.h>

#include <algorithm>
#include <chrono>
#include <format>
#include <mutex>
#include <optional>
#include <gwr/I18n.h>

namespace gwr::core {

inline namespace heroboard_impl {

namespace V = GW::Packet::StoC::GenericValueID;
namespace ps = gwr::party_stats;
using Clock = std::chrono::steady_clock;

struct PartyStatisticsSettings {
    bool show_abs_values = true;
    bool show_perc_values = true;
    bool print_by_click = true;
};

constexpr auto kPartyStatsRefresh = std::chrono::seconds(1);


class PartyStatistics {
public:
    explicit PartyStatistics(PartyStatisticsSettings* settings) : settings_(settings) {}

    void Initialize()
    {
        GW::StoC::RegisterPostPacketCallback<GW::Packet::StoC::MapLoaded>(&map_entry_, [this](GW::HookStatus*, GW::Packet::StoC::MapLoaded*) { OnMapLoaded(); });
        // Skill on self or a party member.
        GW::StoC::RegisterPacketCallback<GW::Packet::StoC::GenericValue>(
            &value_entry_, [this](GW::HookStatus*, GW::Packet::StoC::GenericValue* p) { OnSkill(p->value_id, p->agent_id, p->value); }, 0x8000);
        // Skill on another agent: for skill activations GW puts the caster into `target`.
        GW::StoC::RegisterPacketCallback<GW::Packet::StoC::GenericValueTarget>(
            &value_target_entry_, [this](GW::HookStatus*, GW::Packet::StoC::GenericValueTarget* p) { OnSkill(p->Value_id, p->target, p->value); }, 0x8000);
        GW::Chat::CreateCommand(&chat_entry_, L"skillstats", [](GW::HookStatus*, const wchar_t*, int argc, const LPWSTR* argv) {
            if (s_instance) s_instance->OnCommand(argc, argv);
        });
        s_instance = this;
        in_explorable_ = GW::Map::GetInstanceType() == GW::Constants::InstanceType::Explorable;
    }

    void Terminate()
    {
        GW::StoC::RemoveCallbacks(&map_entry_);
        GW::StoC::RemoveCallbacks(&value_entry_);
        GW::StoC::RemoveCallbacks(&value_target_entry_);
        GW::Chat::DeleteCommand(&chat_entry_);
        s_instance = nullptr;
    }

    void Update()
    {
        const auto now = Clock::now();
        if (!pending_ && now < next_refresh_) return;
        if (const auto slots = CurrentParty()) {
            std::scoped_lock lock(mutex_);
            stats_.SetMembers(*slots);
            pending_ = false;
            next_refresh_ = now + kPartyStatsRefresh;
        }
    }

    // Skills this agent has used so far this run, in order of first use (at most 8; the game does not send
    // other players' skill bars, so this is all there is to show for them).
    std::vector<uint32_t> UsedSkills(uint32_t agent_id)
    {
        std::vector<uint32_t> out;
        std::scoped_lock lock(mutex_);
        if (const auto* m = stats_.ByAgent(agent_id)) {
            for (const auto& s : m->skills) {
                if (s.count && out.size() < 8) out.push_back(s.skill_id);
            }
        }
        return out;
    }

    // Body of the HeroBoard window while the group statistics are shown.
    void DrawContent()
    {
        if (!GW::Map::GetIsMapLoaded()) return;
        std::scoped_lock lock(mutex_);
        if (!in_explorable_) ui::TextSecondary(TR("Statistics will update in explorable area"));
        if (stats_.Members().empty()) ui::TextSecondary(TR("Waiting for the party..."));
        for (const auto& m : stats_.Members()) DrawMember(m);
    }

    bool DrawSettings()
    {
        bool c = false;
        c |= ImGui::Checkbox(TR("Show the absolute skill count"), &settings_->show_abs_values);
        ImGui::SameLine();
        c |= ImGui::Checkbox(TR("Show the percentage skill count"), &settings_->show_perc_values);
        c |= ui::CheckboxHelp(TR("Print skill statistics by Ctrl+click"), &settings_->print_by_click,
                              TR("Ctrl+click a skill posts how often that member used it in party chat,\n"
                              "Ctrl+click next to the skills posts all of that member's skills."));
        if (ImGui::Button(TR("Reset now"))) Reset();
        ImGui::TextDisabled(TR("Counts reset when you leave an outpost and stay through all explorable maps of a run.\n"
                            "/skillstats posts your skills, /skillstats <member> that member's, /skillstats <member> <skill> one skill,\n"
                            "/skillstats reset clears the counts. Members and skills are numbered from 1 as in the window."));
        return c;
    }

private:
    static inline PartyStatistics* s_instance = nullptr;

    // --- party ---------------------------------------------------------------------------------------

    static const GW::Skillbar* SkillbarOf(uint32_t agent_id)
    {
        const GW::SkillbarArray* bars = GW::SkillbarMgr::GetSkillbarArray();
        if (!bars || !bars->valid()) return nullptr;
        for (const auto& bar : *bars) {
            if (bar.agent_id == agent_id) return &bar;
        }
        return nullptr;
    }

    // The party in party window order, or nothing while the game has not loaded all of it yet.
    static std::optional<std::vector<ps::Slot>> CurrentParty()
    {
        if (GW::Map::GetInstanceType() == GW::Constants::InstanceType::Loading || !GW::Map::GetIsMapLoaded() || !GW::PartyMgr::GetIsPartyLoaded()) return std::nullopt;
        const uint32_t self = GW::Agents::GetControlledCharacterId();
        if (!self || !SkillbarOf(self)) return std::nullopt;
        const auto ids = game_util::PartyAgentIds(false);
        if (ids.empty()) return std::nullopt;
        std::vector<ps::Slot> slots;
        slots.reserve(ids.size());
        for (const auto id : ids) {
            const wchar_t* enc = GW::Agents::GetAgentEncName(id);
            if (!enc || !*enc) return std::nullopt;
            ps::Slot slot;
            slot.key = ps::SanitizeName(enc);
            slot.agent_id = id;
            // Only the own character's and heroes' bars are known; other players' and henchmen's
            // skills appear as they use them.
            if (const auto* bar = SkillbarOf(id)) {
                for (const auto& sk : bar->skills) slot.bar_skills.push_back(static_cast<uint32_t>(sk.skill_id));
            }
            slots.push_back(std::move(slot));
        }
        return slots;
    }

    void OnMapLoaded()
    {
        std::scoped_lock lock(mutex_);
        if (!in_explorable_) stats_.Clear(); // just left an outpost: a new run
        pending_ = true;
        in_explorable_ = GW::Map::GetInstanceType() == GW::Constants::InstanceType::Explorable;
    }

    void OnSkill(uint32_t value_id, uint32_t caster, uint32_t skill)
    {
        switch (value_id) {
        case V::skill_activated:
        case V::instant_skill_activated:
        case V::attack_skill_activated: break;
        default: return;
        }
        std::scoped_lock lock(mutex_);
        // Agent ids of the old map may be reused by others until the party is read again.
        if (pending_) return;
        stats_.Record(caster, skill);
    }

    void Reset()
    {
        std::scoped_lock lock(mutex_);
        stats_.Clear();
        pending_ = true;
    }

    // --- text ----------------------------------------------------------------------------------------

    static std::string MemberName(const ps::Member& m)
    {
        const auto& decoded = game_text::Decode(m.key);
        if (decoded.empty()) return TRF("Party member {}", m.party_idx + 1);
        return text::Narrow(ps::SanitizeName(text::Widen(decoded)));
    }

    static std::string SkillNameOf(uint32_t skill_id)
    {
        const auto& name = game_text::SkillName(skill_id);
        return name.empty() ? std::format("Skill {}", skill_id) : name;
    }

    static void PostSkill(const ps::Member& m, const ps::SkillCount& s)
    {
        game_util::QueueChat('#', text::Widen(ps::SkillLine(MemberName(m), SkillNameOf(s.skill_id), s.count)));
    }

    static void PostAll(const ps::Member& m)
    {
        for (const auto& s : m.skills) {
            if (s.count) PostSkill(m, s);
        }
    }

    void OnCommand(int argc, const LPWSTR* argv)
    {
        if (GW::Map::GetInstanceType() == GW::Constants::InstanceType::Loading) return;
        std::vector<std::wstring> args;
        for (int i = 1; i < argc; ++i) args.emplace_back(argv[i]);
        std::scoped_lock lock(mutex_);
        const auto cmd = ps::ParseCommand(args, stats_.Members().size());
        switch (cmd.kind) {
        case ps::Command::Kind::Self:
            if (const auto* m = stats_.ByAgent(GW::Agents::GetControlledCharacterId())) PostAll(*m);
            return;
        case ps::Command::Kind::Reset:
            Reset();
            sdk::Toast(sdk::LogLevel::Info, TR("Party statistics reset"));
            return;
        case ps::Command::Kind::Member:
            if (const auto* m = stats_.ByIndex(cmd.member)) PostAll(*m);
            return;
        case ps::Command::Kind::MemberSkill:
            if (const auto* m = stats_.ByIndex(cmd.member)) {
                if (cmd.skill < m->skills.size()) PostSkill(*m, m->skills[cmd.skill]);
                else sdk::Toast(sdk::LogLevel::Warn, TRF("Invalid skill number, {} has {} skills", MemberName(*m), m->skills.size()));
            }
            return;
        case ps::Command::Kind::Error: sdk::Toast(sdk::LogLevel::Warn, cmd.error); return;
        }
    }

    // --- drawing -------------------------------------------------------------------------------------

    static void DrawSkillTile(ImDrawList* draw, uint32_t skill_id, ImVec2 a, float size)
    {
        skill_icons::Draw(draw, skill_id, a, ImVec2(a.x + size, a.y + size));
    }

    void DrawMember(const ps::Member& m)
    {
        const auto label = std::format("{}. {}  ({})###member{}", m.party_idx + 1, MemberName(m), m.total, m.party_idx);
        // Open by default; what the user collapses stays collapsed for the session (ImGui keeps the state).
        ImGui::SetNextItemOpen(true, ImGuiCond_Once);
        if (!ImGui::CollapsingHeader(label.c_str())) return;
        if (m.skills.empty()) {
            ui::TextSecondary(TR("No skills used yet"));
            return;
        }
        ImGui::PushID(static_cast<int>(m.party_idx));
        const float scale = sdk::Scale();
        const float tile = 32.0f * scale;
        const float gap = 6.0f * scale;
        const float avail = ImGui::GetContentRegionAvail().x;
        const ImVec2 body_min = ImGui::GetCursorScreenPos();
        const bool ctrl = ImGui::GetIO().KeyCtrl;
        bool tile_clicked = false;
        float line_x = 0;
        for (size_t i = 0; i < m.skills.size(); ++i) {
            const auto& s = m.skills[i];
            const auto count_text = std::to_string(s.count);
            const auto perc_text = std::format("{:.2f}%", m.Percent(s));
            float cell = tile;
            if (settings_->show_abs_values) cell = std::max(cell, ImGui::CalcTextSize(count_text.c_str()).x);
            if (settings_->show_perc_values) cell = std::max(cell, ImGui::CalcTextSize(perc_text.c_str()).x);
            if (i > 0) {
                if (line_x + gap + cell <= avail) {
                    ImGui::SameLine(0, gap);
                    line_x += gap;
                }
                else {
                    line_x = 0;
                }
            }
            line_x += cell;

            ImGui::BeginGroup();
            const ImVec2 pos = ImGui::GetCursorScreenPos();
            const float tile_x = pos.x + (cell - tile) / 2;
            ImGui::PushID(static_cast<int>(i));
            ImGui::InvisibleButton("##skill", ImVec2(cell, tile));
            const bool hovered = ImGui::IsItemHovered();
            if (ImGui::IsItemClicked() && ctrl && settings_->print_by_click) {
                PostSkill(m, s);
                tile_clicked = true;
            }
            ImGui::PopID();
            DrawSkillTile(ImGui::GetWindowDrawList(), s.skill_id, ImVec2(tile_x, pos.y), tile);
            auto centered = [&](const std::string& t, bool dim) {
                const float w = ImGui::CalcTextSize(t.c_str()).x;
                ImGui::SetCursorScreenPos(ImVec2(pos.x + (cell - w) / 2, ImGui::GetCursorScreenPos().y));
                if (dim) ui::TextSecondary("%s", t.c_str());
                else ImGui::TextUnformatted(t.c_str());
            };
            if (settings_->show_abs_values) centered(count_text, s.count == 0);
            if (settings_->show_perc_values) centered(perc_text, true);
            ImGui::EndGroup();
            if (hovered) {
                ImGui::BeginTooltip();
                ImGui::TextUnformatted(SkillNameOf(s.skill_id).c_str());
                ImGui::Text(TR("Used %u time%s (%.2f%%)"), s.count, s.count == 1 ? "" : "s", m.Percent(s));
                if (settings_->print_by_click) ui::TextSecondary(TR("Ctrl+click posts it in party chat"));
                ImGui::EndTooltip();
            }
        }
        const ImVec2 body_max(body_min.x + avail, ImGui::GetItemRectMax().y);
        if (settings_->print_by_click && ctrl && !tile_clicked && ImGui::IsWindowHovered() && ImGui::IsMouseHoveringRect(body_min, body_max) &&
            ImGui::IsMouseClicked(ImGuiMouseButton_Left)) {
            PostAll(m);
        }
        ImGui::PopID();
    }

    PartyStatisticsSettings* settings_;
    GW::HookEntry map_entry_;
    GW::HookEntry value_entry_;
    GW::HookEntry value_target_entry_;
    GW::HookEntry chat_entry_;
    std::recursive_mutex mutex_;
    ps::Stats stats_;
    bool pending_ = true;
    bool in_explorable_ = false;
    Clock::time_point next_refresh_{};
};

}

}
