#include "PartyWindow.h"

#include <GWCA/Constants/Constants.h>
#include <GWCA/Context/WorldContext.h>
#include <GWCA/GameEntities/Party.h>
#include <GWCA/GameEntities/Agent.h>
#include <GWCA/Managers/AgentMgr.h>
#include <GWCA/Managers/MapMgr.h>
#include <GWCA/Managers/PartyMgr.h>
#include <GWCA/Managers/PlayerMgr.h>
#include <GWCA/Managers/UIMgr.h>

#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>

namespace gwr::core::party_window {

namespace {

std::optional<Layout> g_layout;
std::chrono::steady_clock::time_point g_next{};

GW::UI::Frame* Child(GW::UI::Frame* parent, uint32_t index)
{
    return parent ? GW::UI::GetChildFrame(parent, index) : nullptr;
}

GW::UI::Frame* HealthBars(GW::UI::Frame** party_out)
{
    GW::UI::Frame* party = GW::UI::GetFrameByLabel(L"Party");
    *party_out = party;
    if (!(party && party->IsVisible())) return nullptr;
    if (GW::Map::GetInstanceType() == GW::Constants::InstanceType::Outpost) {
        return Child(Child(Child(Child(Child(party, 1), 8), 0), 0), 0);
    }
    return Child(Child(Child(party, 0), 0), 0);
}

bool Rect(const GW::UI::Frame* frame, const GW::UI::Frame* relative_to, ImVec2* min, ImVec2* max)
{
    if (!(frame && relative_to && frame->IsVisible())) return false;
    const auto* vp = ImGui::GetMainViewport();
    const auto tl = frame->position.GetTopLeftOnScreen(relative_to);
    const auto br = frame->position.GetBottomRightOnScreen(relative_to);
    *min = ImVec2(std::round(tl.x) + vp->Pos.x, std::round(tl.y) + vp->Pos.y);
    *max = ImVec2(std::round(br.x) + vp->Pos.x, std::round(br.y) + vp->Pos.y);
    return true;
}

std::optional<Layout> Read()
{
    const GW::PartyInfo* party = GW::PartyMgr::GetPartyInfo();
    if (!party) return std::nullopt;
    GW::UI::Frame* party_frame = nullptr;
    GW::UI::Frame* bars = HealthBars(&party_frame);
    if (!bars) return std::nullopt;
    GW::UI::Frame* player_bars = Child(bars, 0);
    if (!player_bars) return std::nullopt;

    Layout layout;
    if (!Rect(bars->relation.GetParent(), party_frame, &layout.area_min, &layout.area_max)) return std::nullopt;
    ImVec2 pmin, pmax;
    if (Rect(party_frame, party_frame, &pmin, &pmax)) {
        layout.frame_min = pmin;
        layout.frame_max = pmax;
        const float pad = (layout.area_min.x - pmin.x) / 2.0f;
        layout.area_min.x -= pad;
        layout.area_max.x += pad;
        // Title bar buttons (eye, close): small squares above the health bars. Their child ids are not known,
        // so the first ids are scanned.
        for (uint32_t i = 0; i < 64; ++i) {
            ImVec2 bmin, bmax;
            if (!Rect(Child(party_frame, i), party_frame, &bmin, &bmax)) continue;
            const float w = bmax.x - bmin.x, h = bmax.y - bmin.y;
            if (bmin.y < pmin.y || bmax.y > layout.area_min.y + 2.0f || w < 8.0f || h < 8.0f || w > 64.0f) continue;
            if (std::fabs(w - h) > 0.35f * std::max(w, h)) continue;
            if (!layout.header_button_min || bmin.x < layout.header_button_min->x) {
                layout.header_button_min = bmin;
                layout.header_button_max = bmax;
            }
        }
    }

    auto add = [&](GW::UI::Frame* frame, uint32_t agent_id, bool ally) {
        Bar b{agent_id, {}, {}, ally};
        if (agent_id && Rect(frame, party_frame, &b.min, &b.max)) layout.bars.push_back(b);
    };
    for (const auto& player : party->players) {
        GW::UI::Frame* container = Child(player_bars, player.login_number);
        add(Child(container, 0), GW::PlayerMgr::GetPlayerAgentId(player.login_number), false);
        if (!party->heroes.valid()) continue;
        for (const auto& hero : party->heroes) {
            if (hero.owner_player_id == player.login_number) add(Child(container, 5 + hero.agent_id), hero.agent_id, false);
        }
    }
    if (party->henchmen.valid()) {
        GW::UI::Frame* hench_bars = Child(bars, 1);
        for (const auto& hench : party->henchmen) add(Child(hench_bars, hench.agent_id), hench.agent_id, false);
    }
    GW::UI::Frame* pets = Child(bars, 3);
    GW::UI::Frame* allies = Child(bars, 4);
    if (pets && !pets->IsVisible()) pets = nullptr;
    if (allies && !allies->IsVisible()) allies = nullptr;
    auto add_other = [&](uint32_t id) {
        if (!id || layout.Find(id)) return;
        GW::UI::Frame* f = Child(pets, id);
        if (!f) f = Child(allies, id);
        add(f, id, true);
    };
    // Pets (own and heroes') are not in PartyInfo::others; the world context lists them.
    if (const auto* world = GW::GetWorldContext(); world && world->pets.valid()) {
        for (const auto& pet : world->pets) add_other(pet.agent_id);
    }
    if (party->others.valid()) {
        for (const auto id : party->others) add_other(id);
    }
    // Summoned allies (e.g. a Fire Imp) have a bar in the "Allies" section but are in neither list above:
    // find them by their bar, which is keyed by agent id like the others.
    if (pets || allies) {
        if (const auto* agents = GW::Agents::GetAgentArray()) {
            for (const GW::Agent* a : *agents) {
                const auto* l = a ? a->GetAsAgentLiving() : nullptr;
                if (!l || l->IsPlayer() || l->allegiance == GW::Constants::Allegiance::Enemy || !l->agent_id) continue;
                add_other(l->agent_id);
            }
        }
    }
    if (layout.bars.empty()) return std::nullopt;
    return layout;
}

}

GW::UI::Frame* HealthBarsFrame(GW::UI::Frame** party_out)
{
    GW::UI::Frame* party = nullptr;
    GW::UI::Frame* bars = HealthBars(&party);
    if (party_out) *party_out = party;
    return bars;
}

const Bar* Layout::Find(uint32_t agent_id) const
{
    for (const auto& b : bars) {
        if (b.agent_id == agent_id) return &b;
    }
    return nullptr;
}

const std::optional<Layout>& Get()
{
    const auto now = std::chrono::steady_clock::now();
    if (now >= g_next) {
        g_next = now + std::chrono::milliseconds(250);
        g_layout = Read();
    }
    return g_layout;
}

ImU32 ProfessionColor(uint32_t profession)
{
    static constexpr std::array<ImU32, 11> colors = {
        IM_COL32(0x90, 0x90, 0x90, 0xFF), IM_COL32(0xE6, 0xA5, 0x4A, 0xFF), IM_COL32(0x7C, 0xC4, 0x5A, 0xFF),
        IM_COL32(0x6C, 0xA7, 0xF0, 0xFF), IM_COL32(0x4E, 0xC2, 0x8E, 0xFF), IM_COL32(0xB4, 0x7E, 0xE8, 0xFF),
        IM_COL32(0xF0, 0x5A, 0x4A, 0xFF), IM_COL32(0xD8, 0x6E, 0xB0, 0xFF), IM_COL32(0x4E, 0xC8, 0xD0, 0xFF),
        IM_COL32(0xF2, 0xC4, 0x4A, 0xFF), IM_COL32(0x9C, 0x8C, 0xE0, 0xFF)};
    return colors[profession < colors.size() ? profession : 0];
}

}
