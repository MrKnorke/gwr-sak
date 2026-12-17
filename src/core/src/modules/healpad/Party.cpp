#include "Party.h"

#include "../../game/MinionWindow.h"

#include <GWCA/Constants/Constants.h>
#include <GWCA/Context/WorldContext.h>
#include <GWCA/GameEntities/Party.h>
#include <GWCA/Managers/AgentMgr.h>
#include <GWCA/Managers/MapMgr.h>
#include <GWCA/Managers/PartyMgr.h>
#include <GWCA/Managers/PlayerMgr.h>
#include <GWCA/Managers/SkillbarMgr.h>
#include <GWCA/Managers/UIMgr.h>

#include <imgui.h>

#include <algorithm>
#include <chrono>
#include <cmath>

namespace gwr::healpad::party {

namespace {

std::optional<Layout> g_layout;
std::chrono::steady_clock::time_point g_next{};

GW::UI::Frame* Child(GW::UI::Frame* parent, uint32_t index)
{
    return parent ? GW::UI::GetChildFrame(parent, index) : nullptr;
}

// Same frame paths as the core's party window helper (used by the damage meter).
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

bool ScreenRect(const GW::UI::Frame* frame, const GW::UI::Frame* relative_to, layout::BarRect* out)
{
    if (!(frame && relative_to && frame->IsVisible())) return false;
    const auto* vp = ImGui::GetMainViewport();
    const auto tl = frame->position.GetTopLeftOnScreen(relative_to);
    const auto br = frame->position.GetBottomRightOnScreen(relative_to);
    const float x = std::round(tl.x) + vp->Pos.x;
    const float y = std::round(tl.y) + vp->Pos.y;
    *out = {x, y, std::round(br.x) + vp->Pos.x - x, std::round(br.y) + vp->Pos.y - y};
    return out->w > 2 && out->h > 2;
}

// A hero's frame holds the number button (opens the hero panel) left of the health bar. The
// bar is the widest visible child at least half as high as the frame; the frame itself when
// there is no such child.
void InnerBar(GW::UI::Frame* frame, const GW::UI::Frame* relative_to, layout::BarRect* rect)
{
    layout::BarRect best{};
    for (uint32_t i = 0; i < 32; ++i) {
        layout::BarRect r{};
        if (!ScreenRect(Child(frame, i), relative_to, &r)) continue;
        if (r.h * 2 < rect->h || r.w <= best.w) continue;
        if (r.x < rect->x - 1 || r.x + r.w > rect->x + rect->w + 1) continue;
        best = r;
    }
    if (best.w > rect->w / 2) {
        rect->x = best.x;
        rect->w = best.w;
    }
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
    auto find = [&](uint32_t id) { return std::ranges::any_of(layout.bars, [id](const Bar& b) { return b.agent_id == id; }); };
    auto add = [&](GW::UI::Frame* frame, uint32_t agent_id, bool ally) {
        Bar b{agent_id, {}, ally};
        if (!(agent_id && !find(agent_id) && ScreenRect(frame, party_frame, &b.rect))) return;
        InnerBar(frame, party_frame, &b.rect);
        layout.bars.push_back(b);
    };
    if (party->players.valid()) {
        for (const auto& player : party->players) {
            GW::UI::Frame* container = Child(player_bars, player.login_number);
            add(Child(container, 0), GW::PlayerMgr::GetPlayerAgentId(player.login_number), false);
            if (!party->heroes.valid()) continue;
            for (const auto& hero : party->heroes) {
                if (hero.owner_player_id == player.login_number) add(Child(container, 5 + hero.agent_id), hero.agent_id, false);
            }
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
        if (!id || find(id)) return;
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
    if (layout.bars.empty()) return std::nullopt;

    // Same span for every row, as wide as the heroes' health bars, so their number buttons stay clickable.
    std::vector<layout::BarRect> rects;
    rects.reserve(layout.bars.size());
    for (const auto& b : layout.bars) rects.push_back(b.rect);
    layout.area = layout::AlignBars(rects);
    for (size_t i = 0; i < rects.size(); ++i) layout.bars[i].rect = rects[i];
    return layout;
}

}

const std::optional<Layout>& Bars()
{
    const auto now = std::chrono::steady_clock::now();
    if (now >= g_next) {
        g_next = now + std::chrono::milliseconds(250);
        g_layout = CurrentInstance() == Instance::Loading ? std::nullopt : Read();
    }
    return g_layout;
}

std::optional<Layout> ExtraBars()
{
    const auto rows = core::minion_window::Rows();
    if (rows.empty()) return std::nullopt;
    Layout layout;
    std::vector<layout::BarRect> rects;
    for (const auto& r : rows) {
        layout.bars.push_back({r.agent_id, {r.x, r.y, r.w, r.h}, true});
        rects.push_back({r.x, r.y, r.w, r.h});
    }
    layout.area = layout::BarRect{rects.front().x, rects.front().y, rects.front().w, rects.front().h};
    float x1 = layout.area.x + layout.area.w, y1 = layout.area.y + layout.area.h;
    for (const auto& r : rects) {
        layout.area.x = std::min(layout.area.x, r.x);
        layout.area.y = std::min(layout.area.y, r.y);
        x1 = std::max(x1, r.x + r.w);
        y1 = std::max(y1, r.y + r.h);
    }
    layout.area.w = x1 - layout.area.x;
    layout.area.h = y1 - layout.area.y;
    return layout;
}

Instance CurrentInstance()
{
    switch (GW::Map::GetInstanceType()) {
    case GW::Constants::InstanceType::Outpost: return Instance::Outpost;
    case GW::Constants::InstanceType::Explorable: return Instance::Explorable;
    default: return Instance::Loading;
    }
}

void SelectTarget(uint32_t agent_id)
{
    GW::Agents::ChangeTarget(agent_id);
}

bool UseSkill(int slot_1_to_8, uint32_t agent_id)
{
    return GW::SkillbarMgr::UseSkill(static_cast<uint32_t>(std::clamp(slot_1_to_8, 1, 8) - 1), agent_id);
}

}
