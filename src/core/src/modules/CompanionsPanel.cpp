// Companions window, part of the compact party window: pets, allies, minions, spirits and summoned
// creatures in a window of their own instead of the game's party window. Which kinds move over is
// set in the compact party window's options. The native bars of the moved agents are hidden (like
// PartyWindowCompact hides frames), and the window publishes its rows (game/MinionWindow.h) so the
// Healpad grid lies on them too.
#include "CompanionsPanel.h"

#include "game/GameText.h"
#include "game/MinionWindow.h"

#include <gwr/I18n.h>
#include <gwr/sdk/ModuleBase.h>

#include <GWCA/Constants/Constants.h>
#include <GWCA/Context/WorldContext.h>
#include <GWCA/GameEntities/Agent.h>
#include <GWCA/GameEntities/Party.h>
#include <GWCA/Managers/AgentMgr.h>
#include <GWCA/Managers/GameThreadMgr.h>
#include <GWCA/Managers/MapMgr.h>
#include <GWCA/Managers/PartyMgr.h>
#include <GWCA/Managers/PlayerMgr.h>
#include <GWCA/Managers/UIMgr.h>

#include <Windows.h>

#include <algorithm>
#include <atomic>
#include <cmath>
#include <format>
#include <mutex>
#include <string>
#include <unordered_set>
#include <vector>

namespace gwr::core {

inline namespace companions_panel_impl {

constexpr uint64_t kScanMs = 250;

GW::UI::Frame* Child(GW::UI::Frame* parent, uint32_t index)
{
    return parent ? GW::UI::GetChildFrame(parent, index) : nullptr;
}

// The party window's health bar container (same frame path as game/PartyWindow.cpp).
GW::UI::Frame* HealthBars()
{
    GW::UI::Frame* party = GW::UI::GetFrameByLabel(L"Party");
    if (!(party && party->IsVisible() && party->IsCreated())) return nullptr;
    if (GW::Map::GetInstanceType() == GW::Constants::InstanceType::Outpost) {
        return Child(Child(Child(Child(Child(party, 1), 8), 0), 0), 0);
    }
    return Child(Child(Child(party, 0), 0), 0);
}

ImU32 KindColor(CompanionsPanel::Kind k)
{
    switch (k) {
    case CompanionsPanel::Kind::Pet: return IM_COL32(60, 170, 70, 255);
    case CompanionsPanel::Kind::Minion: return IM_COL32(150, 90, 200, 255);
    case CompanionsPanel::Kind::Spirit: return IM_COL32(60, 170, 190, 255);
    default: return IM_COL32(190, 60, 60, 255);
    }
}

}

void CompanionsPanel::Terminate()
{
    minion_window::SetRows({});
    RestoreAll();
}

// Scans for companions and hides their native bars.
void CompanionsPanel::Update(const CompanionConfig& cfg)
{
    cfg_ = cfg;
    const uint64_t now = GetTickCount64();
    if (!cfg_.enabled) {
        if (!hidden_.empty()) RestoreAll();
        window_open_ = false;
        std::scoped_lock lock(mutex_);
        entries_.clear();
        return;
    }
    window_open_ = true;
    if (now < next_scan_) return;
    next_scan_ = now + kScanMs;
    if (GW::Map::GetInstanceType() == GW::Constants::InstanceType::Loading) {
        hidden_.clear();  // frames are rebuilt on map change
        std::scoped_lock lock(mutex_);
        entries_.clear();
        return;
    }
    if (settings_changed_) {
        settings_changed_ = false;
        RestoreAll();
    }
    Scan();
}

void CompanionsPanel::Invalidate()
{
    settings_changed_ = true;
    next_scan_ = 0;
}

void CompanionsPanel::Draw()
{
    {
        if (!cfg_.enabled || GW::Map::GetInstanceType() == GW::Constants::InstanceType::Loading) {
            minion_window::SetRows({});
            return;
        }
        std::vector<Entry> entries;
        {
            std::scoped_lock lock(mutex_);
            entries = entries_;
        }
        if (entries.empty() && cfg_.hide_when_empty) {
            minion_window::SetRows({});
            return;
        }

        const float s = sdk::Scale();
        const float rh = std::round(cfg_.row_height * s);
        const float gap = std::max(1.0f, std::round(2.0f * s));
        const float pad = std::round(4.0f * s);
        const float n = static_cast<float>(entries.size());
        const float height = (cfg_.show_title_bar ? ImGui::GetFrameHeight() : 0.0f) + 2 * pad + n * rh + std::max(0.0f, n - 1) * gap +
                             (entries.empty() ? rh : 0.0f);
        const auto* vp = ImGui::GetMainViewport();
        ImGui::SetNextWindowPos(ImVec2(vp->Pos.x + vp->Size.x - 260 * s, vp->Pos.y + 320 * s), ImGuiCond_FirstUseEver);
        ImGui::SetNextWindowSize(ImVec2(width_ > 0 ? width_ : 220 * s, height), ImGuiCond_Always);
        ImGui::SetNextWindowSizeConstraints(ImVec2(120 * s, height), ImVec2(FLT_MAX, height));
        ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(pad, pad));
        ImGuiWindowFlags flags = ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse | ImGuiWindowFlags_NoBringToFrontOnFocus |
                                 ImGuiWindowFlags_NoCollapse;
        if (!cfg_.show_title_bar) flags |= ImGuiWindowFlags_NoTitleBar;
        const bool open = ImGui::Begin(TR("Companions##gwr_minions"), nullptr, flags);
        ImGui::PopStyleVar();
        if (!open) {
            ImGui::End();
            minion_window::SetRows({});
            return;
        }
        width_ = ImGui::GetWindowWidth();

        if (entries.empty()) {
            ImGui::TextDisabled("%s", TR("No companions."));
            ImGui::End();
            minion_window::SetRows({});
            return;
        }

        auto* d = ImGui::GetWindowDrawList();
        const ImVec2 origin = ImGui::GetCursorScreenPos();
        const float w = ImGui::GetContentRegionAvail().x;
        std::vector<minion_window::Row> rows;
        rows.reserve(entries.size());
        for (size_t i = 0; i < entries.size(); ++i) {
            const Entry& e = entries[i];
            const float y = std::round(origin.y + static_cast<float>(i) * (rh + gap));
            const ImVec2 a(origin.x, y), b(origin.x + w, y + rh);
            ImGui::PushID(static_cast<int>(e.agent_id));
            ImGui::SetCursorScreenPos(a);
            if (ImGui::InvisibleButton("##row", ImVec2(w, rh)) && sdk::GameplayAllowed()) {
                const uint32_t id = e.agent_id;
                GW::GameThread::Enqueue([id] { GW::Agents::ChangeTarget(id); });
            }
            ImGui::PopID();
            DrawRow(d, a, b, e, s);
            rows.push_back({e.agent_id, a.x, a.y, b.x - a.x, b.y - a.y});
        }
        ImGui::End();
        minion_window::SetRows(std::move(rows));
    }
}

bool CompanionsPanel::Wanted(Kind k) const
    {
        switch (k) {
        case CompanionsPanel::Kind::Pet: return cfg_.show_pets;
        case CompanionsPanel::Kind::Minion: return cfg_.show_minions;
        case CompanionsPanel::Kind::Spirit: return cfg_.show_spirits;
        default: return cfg_.show_allies;
        }
    }

    // The native bar of a companion: pets and allies sit in two sections of the party window.
GW::UI::Frame* CompanionsPanel::NativeFrame(GW::UI::Frame* pets, GW::UI::Frame* allies, uint32_t id)
    {
        GW::UI::Frame* f = Child(pets, id);
        if (!(f && f->IsCreated())) f = Child(allies, id);
        return f && f->IsCreated() ? f : nullptr;
    }

void CompanionsPanel::Scan()
    {
        std::unordered_set<uint32_t> members;  // players, heroes, henchmen: never companions
        std::unordered_set<uint32_t> pet_ids;
        std::vector<Entry> found;
        std::unordered_set<uint32_t> seen;

        const GW::PartyInfo* party = GW::PartyMgr::GetPartyInfo();
        if (party) {
            if (party->players.valid()) {
                for (const auto& p : party->players) {
                    if (const uint32_t id = GW::PlayerMgr::GetPlayerAgentId(p.login_number)) members.insert(id);
                }
            }
            if (party->heroes.valid()) {
                for (const auto& h : party->heroes) members.insert(h.agent_id);
            }
            if (party->henchmen.valid()) {
                for (const auto& h : party->henchmen) members.insert(h.agent_id);
            }
        }
        GW::UI::Frame* bars = HealthBars();
        GW::UI::Frame* pets = Child(bars, 3);
        GW::UI::Frame* allies = Child(bars, 4);

        auto classify = [&](uint32_t id) {
            if (pet_ids.contains(id)) return Kind::Pet;
            const GW::Agent* agent = GW::Agents::GetAgentByID(id);
            const GW::AgentLiving* l = agent ? agent->GetAsAgentLiving() : nullptr;
            if (l && l->allegiance == GW::Constants::Allegiance::Minion) return Kind::Minion;
            if (l && l->allegiance == GW::Constants::Allegiance::Spirit_Pet) return Kind::Spirit;
            return Kind::Ally;
        };
        auto add = [&](uint32_t id) {
            if (!id || members.contains(id) || !seen.insert(id).second) return;
            const Kind k = classify(id);
            if (Wanted(k)) found.push_back({id, k});
        };
        // Pets (own and heroes') are not in PartyInfo::others; the world context lists them.
        if (const auto* world = GW::GetWorldContext(); world && world->pets.valid()) {
            for (const auto& pet : world->pets) pet_ids.insert(pet.agent_id);
            for (const auto& pet : world->pets) add(pet.agent_id);
        }
        if (party && party->others.valid()) {
            for (const auto id : party->others) add(id);
        }
        // Summoned creatures are in neither list: they have a bar in the party window's sections.
        std::vector<uint32_t> framed_pets, framed_allies;  // agents with a native bar, per section
        if (pets || allies) {
            if (const auto* agents = GW::Agents::GetAgentArray()) {
                for (const GW::Agent* a : *agents) {
                    const auto* l = a ? a->GetAsAgentLiving() : nullptr;
                    if (!l || l->IsPlayer() || l->allegiance == GW::Constants::Allegiance::Enemy || !l->agent_id) continue;
                    if (!NativeFrame(pets, allies, l->agent_id)) continue;
                    add(l->agent_id);
                    const GW::UI::Frame* pf = Child(pets, l->agent_id);
                    (pf && pf->IsCreated() ? framed_pets : framed_allies).push_back(l->agent_id);
                }
            }
        }
        std::ranges::stable_sort(found, [](const Entry& x, const Entry& y) { return static_cast<int>(x.kind) < static_cast<int>(y.kind); });

        // Hide the native bars of what this window shows, show the others again.
        std::unordered_set<uint32_t> want;
        if (cfg_.hide_in_party_window && window_open_ && !(found.empty() && cfg_.hide_when_empty)) {
            for (const auto& e : found) {
                if (GW::UI::Frame* f = NativeFrame(pets, allies, e.agent_id)) want.insert(f->frame_id);
            }
        }
        // A section ("Allies", "Pets") whose bars all moved over loses its header too.
        std::unordered_set<uint32_t> want_sections;
        if (!want.empty()) {
            auto check = [&](GW::UI::Frame* section, const std::vector<uint32_t>& framed) {
                if (!section || framed.empty()) return;
                for (const uint32_t id : framed) {
                    if (std::ranges::none_of(found, [id](const Entry& e) { return e.agent_id == id; })) return;
                }
                want_sections.insert(section->frame_id);
            };
            check(pets, framed_pets);
            check(allies, framed_allies);
        }
        for (const uint32_t id : want_sections) want.insert(id);
        for (auto it = hidden_.begin(); it != hidden_.end();) {
            if (want.contains(*it)) {
                ++it;
                continue;
            }
            GW::UI::Frame* f = GW::UI::GetFrameById(*it);
            if (f && f->IsCreated() && !f->IsBeingDestroyed() && !f->IsVisible()) GW::UI::SetFrameVisible(f, true);
            it = hidden_.erase(it);
        }
        for (const uint32_t id : want) {
            GW::UI::Frame* f = GW::UI::GetFrameById(id);
            if (f && f->IsCreated() && f->IsVisible() && GW::UI::SetFrameVisible(f, false)) hidden_.insert(id);
            else if (f && !f->IsVisible() && !want_sections.contains(id)) hidden_.insert(id);
        }

        std::scoped_lock lock(mutex_);
        entries_ = std::move(found);
    }

void CompanionsPanel::RestoreAll()
    {
        for (const uint32_t id : hidden_) {
            GW::UI::Frame* f = GW::UI::GetFrameById(id);
            if (f && f->IsCreated() && !f->IsBeingDestroyed() && !f->IsVisible()) GW::UI::SetFrameVisible(f, true);
        }
        hidden_.clear();
    }

void CompanionsPanel::DrawRow(ImDrawList* d, ImVec2 a, ImVec2 b, const Entry& e, float s) const
    {
        const GW::Agent* agent = GW::Agents::GetAgentByID(e.agent_id);
        const GW::AgentLiving* l = agent ? agent->GetAsAgentLiving() : nullptr;
        const bool dead = !l || l->GetIsDead() || l->hp <= 0.0f;
        const float frac = l ? std::clamp(l->hp, 0.0f, 1.0f) : 0.0f;
        d->AddRectFilled(a, b, IM_COL32(12, 12, 12, 230));
        if (frac > 0.0f && !dead) {
            d->AddRectFilled(ImVec2(a.x + 1, a.y + 1), ImVec2(a.x + 1 + (b.x - a.x - 2) * frac, b.y - 1), KindColor(e.kind));
        }
        d->AddRect(a, b, IM_COL32(0, 0, 0, 255));

        ImFont* font = sdk::Host().font_regular;
        const float fs = std::max(9.0f, (b.y - a.y) - 6.0f * s);
        std::string name = game_text::AgentName(e.agent_id);
        if (name.empty()) name = std::format("#{}", e.agent_id);
        std::string pct;
        float pct_w = 0;
        if (cfg_.show_percent && !dead) {
            pct = std::format("{:.0f}%", frac * 100.0f);
            pct_w = font->CalcTextSizeA(fs, FLT_MAX, 0.0f, pct.c_str()).x + 4 * s;
        }
        const float ty = std::round((a.y + b.y - fs) * 0.5f);
        const ImVec4 clip(a.x, a.y, b.x - pct_w, b.y);
        const ImU32 col = dead ? IM_COL32(170, 170, 170, 255) : IM_COL32(255, 255, 255, 255);
        d->AddText(font, fs, ImVec2(a.x + 5 * s, ty + 1), IM_COL32(0, 0, 0, 220), name.c_str(), nullptr, 0.0f, &clip);
        d->AddText(font, fs, ImVec2(a.x + 4 * s, ty), col, name.c_str(), nullptr, 0.0f, &clip);
        if (!pct.empty()) {
            const float px = b.x - pct_w + 2 * s;
            d->AddText(font, fs, ImVec2(px + 1, ty + 1), IM_COL32(0, 0, 0, 220), pct.c_str());
            d->AddText(font, fs, ImVec2(px, ty), col, pct.c_str());
        }
}

}
