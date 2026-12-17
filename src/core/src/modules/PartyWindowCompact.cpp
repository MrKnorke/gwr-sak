// Compact party window: hides the window title ("Form a party (x/y)"), the normal/hard mode row
// and the four buttons under the health bars (kick, leave, enter, search), to go with the
// Minimalus UI GWR extension. A texture pack can only repaint these, so the frames are hidden.
//
// The child ids of these frames are not known, so the party frame's tree is scanned and frames
// are picked by where they sit relative to the health bars (party_window::Get()). The game shows
// some of them again on party changes, so the scan repeats. "Copy frame tree" puts the scanned
// tree on the clipboard to pin the frames down if the heuristic misses.
//
// "Pets beside their owner": when a party member (player or hero) has a pet, its health bar is
// moved from the pets section into the owner's row, right half, and every party bar is cut to the
// left half. The game lays the bars out again on party changes; a post-hook on kSetLayout of the
// bar containers and a periodic check put them back. The coordinate space SetFramePosition takes
// is not documented, so the new rect is derived from the bar's own position and screen rect (an
// affine map). If the game does not take the rects, the module gives up and restores the bars.
#include "BuiltinModules.h"

#include "../game/PartyWindow.h"
#include "CompanionsPanel.h"

#include <gwr/TextUtil.h>
#include <gwr/sdk/ModuleBase.h>
#include <gwr/ui/Widgets.h>

#include <GWCA/Constants/Constants.h>
#include <GWCA/Context/WorldContext.h>
#include <GWCA/GameEntities/Party.h>
#include <GWCA/Managers/MapMgr.h>
#include <GWCA/Managers/PartyMgr.h>
#include <GWCA/Managers/PlayerMgr.h>
#include <GWCA/Managers/UIMgr.h>
#include <GWCA/Managers/GameThreadMgr.h>
#include <GWCA/Managers/StoCMgr.h>
#include <GWCA/Packets/StoC.h>
#include <mutex>

#include <Windows.h>

#include <gwr/I18n.h>

#include <algorithm>
#include <cmath>
#include <format>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <vector>

namespace gwr::core {

inline namespace party_window_compact_impl {

struct PartyWindowCompactSettings {
    bool hide_title = true;
    bool hide_mode_row = true;
    bool hide_buttons = true;
    bool pets_beside_owner = true;
    // Party invitations and join requests as a popup in the middle of the screen.
    bool invite_popup = true;
    // Companions window (CompanionsPanel): pets, allies, minions and summons in a window of their own.
    bool companions_window = false;
    bool companions_pets = true;
    bool companions_minions = true;
    bool companions_spirits = true;
    bool companions_allies = true;
    bool companions_hide_native = true;
    bool companions_hide_when_empty = true;
    bool companions_title_bar = true;
    bool companions_percent = true;
    float companions_row_height = 20.0f;
};

constexpr uint64_t kScanMs = 500;
constexpr uint64_t kBarsMs = 250;
// Moves the game did not take before the bar layout is given up for the session.
constexpr int kMaxLayoutFailures = 3;
// Gap between the owner's and the pet's bar, in pixels.
constexpr float kBarGap = 2.0f;
constexpr uint32_t kMaxChildId = 48;
constexpr int kMaxDepth = 8;
// The title bar may belong to the window frame around the "Party" frame, i.e. lie above it.
constexpr float kTitleAbove = 48.0f;

struct Box {
    float x0 = 0, y0 = 0, x1 = 0, y1 = 0;
    float W() const { return x1 - x0; }
    float H() const { return y1 - y0; }
};

bool FrameBox(const GW::UI::Frame* frame, const GW::UI::Frame* party, Box* out)
{
    if (!(frame && party && frame->IsCreated())) return false;
    const auto tl = frame->position.GetTopLeftOnScreen(party);
    const auto br = frame->position.GetBottomRightOnScreen(party);
    *out = {std::round(tl.x), std::round(tl.y), std::round(br.x), std::round(br.y)};
    return out->W() > 0 && out->H() > 0;
}

bool Near(const Box& a, const Box& b)
{
    return std::fabs(a.x0 - b.x0) <= 1.0f && std::fabs(a.y0 - b.y0) <= 1.0f && std::fabs(a.x1 - b.x1) <= 1.0f &&
           std::fabs(a.y1 - b.y1) <= 1.0f;
}

GW::UI::Frame* Child(GW::UI::Frame* parent, uint32_t index)
{
    return parent ? GW::UI::GetChildFrame(parent, index) : nullptr;
}

// A health bar of the party window.
struct BarRef {
    GW::UI::Frame* frame = nullptr;
    uint32_t agent_id = 0;
    uint32_t owner_agent_id = 0;  // pets only
    bool pet = false;
};

class PartyWindowCompact final : public sdk::ModuleBase<PartyWindowCompactSettings> {
public:
    PartyWindowCompact() : ModuleBase("party_window_compact") {}

    void OnSettingsLoaded() override
    {
        auto& h = settings_.companions_row_height;
        h = std::isfinite(h) ? std::clamp(h, 12.0f, 40.0f) : 20.0f;
    }

    CompanionConfig Companions() const
    {
        const auto& s = settings_;
        return {s.companions_window, s.companions_pets, s.companions_minions, s.companions_spirits, s.companions_allies,
                s.companions_hide_native, s.companions_hide_when_empty, s.companions_title_bar, s.companions_percent,
                s.companions_row_height};
    }

    void __cdecl Draw(bool*) override
    {
        companions_.Draw();
        DrawInvites();
    }

    void __cdecl Initialize() override
    {
        namespace P = GW::Packet::StoC;
        GW::StoC::RegisterPostPacketCallback<P::PartyInviteReceived_Create>(&invite_entry_, [this](GW::HookStatus* st, P::PartyInviteReceived_Create* p) {
            if (st->blocked) return;
            std::lock_guard lock(invite_mutex_);
            for (const auto& i : invites_) {
                if (i.party_id == p->target_party_id) return;
            }
            invites_.push_back({p->target_party_id, GetTickCount64()});
        });
        GW::StoC::RegisterPostPacketCallback<P::PartyInviteReceived_Cancel>(&invite_entry_, [this](GW::HookStatus*, P::PartyInviteReceived_Cancel* p) { RemoveInvite(p->target_party_id); });
        GW::StoC::RegisterPostPacketCallback<P::PartyInviteReceived_Response>(&invite_entry_, [this](GW::HookStatus*, P::PartyInviteReceived_Response* p) { RemoveInvite(p->target_party_id); });
        GW::StoC::RegisterPostPacketCallback<P::PartyInviteSent_Response>(&invite_entry_, [this](GW::HookStatus*, P::PartyInviteSent_Response* p) { RemoveInvite(p->target_party_id); });
        // After the game's own layout of a bar container: put the moved bars back where they belong.
        GW::UI::RegisterFrameUIMessageCallback(
            &layout_entry_, GW::UI::UIMessage::kSetLayout,
            [this](GW::HookStatus*, const GW::UI::Frame* frame, GW::UI::UIMessage, void*, void*) {
                if (!(frame && containers_.contains(frame->frame_id))) return;
                ++layout_epoch_;
                LayoutBars();
            },
            0x4000);
    }

    // Update and Terminate run on the game's main thread (the render thread).
    void __cdecl Terminate() override
    {
        GW::StoC::RemoveCallbacks(&invite_entry_);
        GW::UI::RemoveFrameUIMessageCallback(&layout_entry_);
        companions_.Terminate();
        if (!moved_.empty() && GW::Map::GetInstanceType() != GW::Constants::InstanceType::Loading) {
            restoring_ = true;
            LayoutBars();
        }
        restoring_ = false;
        containers_.clear();
        moved_.clear();
        RestoreAll();
    }

    void __cdecl Update(float) override
    {
        const uint64_t now = GetTickCount64();
        companions_.Update(Companions());
        if (GW::Map::GetInstanceType() == GW::Constants::InstanceType::Loading) {
            hidden_.clear();  // frames are rebuilt on map change
            moved_.clear();
            containers_.clear();
            failures_ = 0;
            return;
        }
        if (now >= next_bars_) {
            next_bars_ = now + kBarsMs;
            if (settings_.pets_beside_owner || !moved_.empty()) LayoutBars();
        }
        if (now < next_scan_) return;
        next_scan_ = now + kScanMs;
        if (settings_changed_) {
            settings_changed_ = false;
            RestoreAll();
        }
        if (!(settings_.hide_title || settings_.hide_mode_row || settings_.hide_buttons || want_dump_)) return;
        Scan();
    }

    void __cdecl DrawSettings() override
    {
        auto& s = settings_;
        bool c = false;
        ImGui::TextWrapped(TR("Saves space in the game's party window by hiding parts of it. Made for the Minimalus UI GWR extension."));
        c |= ImGui::Checkbox(TR("Hide the window title"), &s.hide_title);
        c |= ImGui::Checkbox(TR("Hide the normal/hard mode buttons"), &s.hide_mode_row);
        c |= ImGui::Checkbox(TR("Hide the buttons below the party (kick, leave, enter, search)"), &s.hide_buttons);
        c |= ui::CheckboxHelp(TR("Party invitations as a popup"), &s.invite_popup,
                              TR("Invitations and join requests open a popup in the middle of the screen with Accept and Decline."));
        if (ImGui::Checkbox(TR("Show pets beside their owner (all health bars half as wide)"), &s.pets_beside_owner)) {
            c = true;
            layout_broken_ = false;
            failures_ = 0;
            next_bars_ = 0;
        }
        if (s.pets_beside_owner && layout_broken_) {
            ImGui::TextDisabled("%s", TR("The game did not take the new bar layout; the bars are back to normal."));
        }
        bool scan = false;
        ImGui::SeparatorText(TR("Companions window"));
        ImGui::TextWrapped("%s", TR("Shows pets, allies, minions and summons in a window of their own instead of the game's party window. "
                                    "The Healpad grid lies on this window's rows too."));
        scan |= ImGui::Checkbox(TR("Show the companions window"), &s.companions_window);
        if (s.companions_window) {
            ImGui::TextUnformatted(TR("Who is shown here"));
            scan |= ImGui::Checkbox(TR("Pets (yours and your heroes')"), &s.companions_pets);
            scan |= ImGui::Checkbox(TR("Minions (necromancer)"), &s.companions_minions);
            scan |= ImGui::Checkbox(TR("Spirits and summoned creatures"), &s.companions_spirits);
            scan |= ImGui::Checkbox(TR("Allies (NPCs fighting with you)"), &s.companions_allies);
            scan |= ImGui::Checkbox(TR("Hide these in the game's party window"), &s.companions_hide_native);
            c |= ImGui::Checkbox(TR("Hide the window while it is empty"), &s.companions_hide_when_empty);
            c |= ImGui::Checkbox(TR("Show the title bar"), &s.companions_title_bar);
            c |= ImGui::Checkbox(TR("Show health in percent"), &s.companions_percent);
            ImGui::SetNextItemWidth(160 * sdk::Scale());
            c |= ImGui::SliderFloat(TR("Row height"), &s.companions_row_height, 12.0f, 40.0f, "%.0f");
        }
        if (scan) {
            c = true;
            companions_.Invalidate();
        }
        ImGui::Separator();
        ImGui::TextDisabled("%s", TRF("Hidden frames: {}", hidden_.size()).c_str());
        if (ImGui::Button(TR("Copy frame tree"))) want_dump_ = true;
        ImGui::SameLine();
        ImGui::TextDisabled("%s", TR("(for troubleshooting: copies the party window's frames to the clipboard)"));
        if (c) {
            settings_changed_ = true;
            next_scan_ = 0;
            RequestSave();
        }
    }

private:
    enum class Kind { None, Title, ModeRow, Button };

    struct Ctx {
        GW::UI::Frame* party = nullptr;
        Box frame;      // the whole window
        float bars_top = 0;
        float bars_bottom = 0;
        std::string dump;
        bool dumping = false;
        bool title_hidden = false;  // a frame classified as the title was hidden in this scan
    };

    Kind Classify(const Ctx& c, const Box& b) const
    {
        const float w = c.frame.W();
        if (w <= 0) return Kind::None;
        // Only frames inside the window horizontally (siblings of the window, e.g. a tooltip bar
        // left of it, were taken for the title and kept the title fallback from running).
        if (b.x0 < c.frame.x0 - 2.0f || b.x1 > c.frame.x1 + 2.0f) return Kind::None;
        // Above the health bars, in the left part (the eye and close buttons sit on the right).
        if (b.y1 <= c.bars_top + 2.0f && b.y0 >= c.frame.y0 - kTitleAbove && b.x1 <= c.frame.x0 + 0.6f * w) {
            if (b.H() > 40.0f) return Kind::None;
            // The title sits in the window's top band; the mode row lies between it and the bars.
            const bool top_band = b.y0 - c.frame.y0 < 0.5f * (c.bars_top - c.frame.y0) && b.y0 - c.frame.y0 < 24.0f;
            return top_band ? Kind::Title : Kind::ModeRow;
        }
        // Below the bars: centered, button shaped (the hero/henchman lists there are wide or right aligned).
        if (b.y0 >= c.bars_bottom - 2.0f && b.y1 <= c.frame.y1 + 2.0f) {
            const float h = b.H();
            const float center = 0.5f * (b.x0 + b.x1);
            const float frame_center = 0.5f * (c.frame.x0 + c.frame.x1);
            if (h >= 12.0f && h <= 48.0f && b.W() >= 1.8f * h && b.W() <= 0.75f * w &&
                std::fabs(center - frame_center) <= 0.1f * w) {
                return Kind::Button;
            }
        }
        return Kind::None;
    }

    bool Wanted(Kind k) const
    {
        switch (k) {
        case Kind::Title: return settings_.hide_title;
        case Kind::ModeRow: return settings_.hide_mode_row;
        case Kind::Button: return settings_.hide_buttons;
        default: return false;
        }
    }

    void Walk(Ctx& c, GW::UI::Frame* parent, int depth, const std::string& path)
    {
        if (depth >= kMaxDepth) return;
        for (uint32_t i = 0; i < kMaxChildId; ++i) {
            GW::UI::Frame* f = GW::UI::GetChildFrame(parent, i);
            Box b;
            if (!FrameBox(f, c.party, &b)) continue;
            const std::string here = path + "/" + std::to_string(i);
            const Kind kind = Classify(c, b);
            if (c.dumping) {
                c.dump += std::format("{:<24} id={:<6} {:>6.0f},{:<6.0f} {:>4.0f}x{:<4.0f} {}{}\n", here, f->frame_id, b.x0 - c.frame.x0,
                                      b.y0 - c.frame.y0, b.W(), b.H(), f->IsVisible() ? "" : "hidden ",
                                      kind == Kind::Title ? "[title]" : kind == Kind::ModeRow ? "[mode]" : kind == Kind::Button ? "[button]" : "");
            }
            if (Wanted(kind)) {
                // Hide the outermost matching frame; its children go with it.
                if (f->IsVisible() && GW::UI::SetFrameVisible(f, false)) hidden_.insert(f->frame_id);
                else if (!f->IsVisible()) hidden_.insert(f->frame_id);
                if (kind == Kind::Title) c.title_hidden = true;
                if (!c.dumping) continue;
            }
            // Only descend where something to hide can be: frames reaching above or below the bars.
            const bool reaches_out = b.y0 < c.bars_top - 1.0f || b.y1 > c.bars_bottom + 1.0f;
            if (reaches_out || c.dumping) Walk(c, f, depth + 1, here);
        }
    }

    void Scan()
    {
        Ctx c;
        c.party = GW::UI::GetFrameByLabel(L"Party");
        if (!(c.party && c.party->IsVisible() && c.party->IsCreated())) return;
        const auto& layout = party_window::Get();
        if (!layout) return;
        if (!FrameBox(c.party, c.party, &c.frame)) return;
        // Layout is in ImGui viewport coordinates; the boxes here are not offset by the viewport.
        const auto* vp = ImGui::GetMainViewport();
        const float bars_top = layout->area_min.y - vp->Pos.y;
        const float bars_bottom = layout->area_max.y - vp->Pos.y;
        if (!(bars_bottom > bars_top)) return;
        c.bars_top = bars_top;
        c.bars_bottom = bars_bottom;
        c.dumping = want_dump_;
        want_dump_ = false;
        if (c.dumping) {
            c.dump = std::format("party frame id={} {:.0f}x{:.0f}, bars y {:.0f}..{:.0f}, instance {}\n", c.party->frame_id, c.frame.W(),
                                 c.frame.H(), bars_top - c.frame.y0, bars_bottom - c.frame.y0,
                                 static_cast<int>(GW::Map::GetInstanceType()));
        }
        // Scan from the window frame around the party frame so a title bar outside it is found too.
        GW::UI::Frame* root = GW::UI::GetParentFrame(c.party);
        if (!(root && root->IsCreated())) root = c.party;
        c.dump += std::format("scan root id={} ({})\n", root->frame_id, root == c.party ? "party frame" : "parent of party frame");
        Walk(c, root, 0, "");
        // The party frame is not necessarily among the first child ids of its parent (the frame tree
        // dump showed it missing), so its own children are always walked too.
        if (root != c.party) Walk(c, c.party, 0, "/party");
        // No title frame found: the title is probably the window frame's own caption. Blank it; the
        // game rewrites it when the party size changes, the next scan blanks it again.
        if (settings_.hide_title && !c.title_hidden && !c.dumping) {
            GW::UI::SetFrameTitle(c.party, L"");
            if (root != c.party) GW::UI::SetFrameTitle(root, L"");
        }
        if (c.dumping) {
            DumpBars(c.dump);
            ImGui::SetClipboardText(c.dump.c_str());
            sdk::Toast(sdk::LogLevel::Info, TR("Party window frame tree copied to the clipboard"));
        }
    }

    void RestoreAll()
    {
        for (const uint32_t id : hidden_) {
            GW::UI::Frame* f = GW::UI::GetFrameById(id);
            if (f && f->IsCreated() && !f->IsBeingDestroyed() && !f->IsVisible()) GW::UI::SetFrameVisible(f, true);
        }
        hidden_.clear();
        RestorePetHeader();
    }

    // ---- pets beside their owner ----

    struct Moved {
        Box natural;                    // where the game put the bar
        Box applied;                    // where it was moved to
        GW::UI::FramePosition original; // before the first move, to undo a move the game got wrong
        uint32_t epoch = 0;             // layout_epoch_ at the move
    };

    // The party window's bars; refreshes containers_ (the frames whose layout places them).
    // Returns the "Party" frame, null while the window is hidden.
    GW::UI::Frame* CollectBars(std::vector<BarRef>& out)
    {
        GW::UI::Frame* party = nullptr;
        GW::UI::Frame* bars = party_window::HealthBarsFrame(&party);
        const GW::PartyInfo* info = GW::PartyMgr::GetPartyInfo();
        if (!(bars && party && party->IsCreated() && info)) return nullptr;
        containers_.clear();
        containers_.insert(bars->frame_id);
        auto add = [&](GW::UI::Frame* f, uint32_t agent_id, uint32_t owner, bool pet) {
            if (f && agent_id && f->IsCreated() && f->IsVisible()) out.push_back({f, agent_id, owner, pet});
        };
        if (GW::UI::Frame* players = Child(bars, 0)) {
            containers_.insert(players->frame_id);
            for (const auto& player : info->players) {
                GW::UI::Frame* row = Child(players, player.login_number);
                if (!row) continue;
                containers_.insert(row->frame_id);
                add(Child(row, 0), GW::PlayerMgr::GetPlayerAgentId(player.login_number), 0, false);
                if (!info->heroes.valid()) continue;
                for (const auto& hero : info->heroes) {
                    if (hero.owner_player_id == player.login_number) add(Child(row, 5 + hero.agent_id), hero.agent_id, 0, false);
                }
            }
        }
        if (GW::UI::Frame* hench = Child(bars, 1); hench && info->henchmen.valid()) {
            containers_.insert(hench->frame_id);
            for (const auto& h : info->henchmen) add(Child(hench, h.agent_id), h.agent_id, 0, false);
        }
        // Pets (own and heroes') are not in PartyInfo; the world context lists them with their owner.
        GW::UI::Frame* pets = Child(bars, 3);
        const auto* world = GW::GetWorldContext();
        if (pets && pets->IsVisible() && world && world->pets.valid()) {
            containers_.insert(pets->frame_id);
            for (const auto& pet : world->pets) add(Child(pets, pet.agent_id), pet.agent_id, pet.owner_agent_id, true);
        }
        return party;
    }

    // Lays a bar on the screen rect `t`. The rect for SetFramePosition is the bar's position moved by
    // the screen offset, scaled by the bar's own position/screen size ratio (y may point up).
    static bool Move(GW::UI::Frame* f, const Box& cur, const Box& t)
    {
        const auto& p = f->position;
        const float pw = p.right - p.left;
        const float ph = p.bottom - p.top;
        if (std::fabs(pw) < 0.5f || std::fabs(ph) < 0.5f) return false;
        const float kx = cur.W() / pw;
        const float ky = cur.H() / ph;
        // GW::UI::FramePosition order: left, bottom, right, top.
        float rect[4] = {p.left + (t.x0 - cur.x0) / kx, p.bottom + (t.y1 - cur.y1) / ky, p.right + (t.x1 - cur.x1) / kx,
                         p.top + (t.y0 - cur.y0) / ky};
        GW::UI::SetFramePosition(f, GW::UI::FrameLayoutMode_StretchWidth | GW::UI::FrameLayoutMode_StretchHeight, rect);
        return true;
    }

    void LayoutBars()
    {
        if (in_layout_) return;  // SetFramePosition lays the bar out, which may come back here
        in_layout_ = true;
        std::vector<BarRef> bars;
        if (GW::UI::Frame* party = CollectBars(bars)) LayoutBars(party, bars);
        in_layout_ = false;
    }

    void LayoutBars(GW::UI::Frame* party, const std::vector<BarRef>& bars)
    {
        std::vector<Box> cur(bars.size());
        std::vector<Box> natural(bars.size());
        std::vector<bool> ok(bars.size(), false);
        std::unordered_map<uint32_t, Box> owner_natural;  // party member bars by agent id
        bool any_kept = false, any_lost = false;
        for (size_t i = 0; i < bars.size(); ++i) {
            const auto& b = bars[i];
            if (!FrameBox(b.frame, party, &cur[i])) continue;
            ok[i] = true;
            natural[i] = cur[i];
            if (auto it = moved_.find(b.frame->frame_id); it != moved_.end()) {
                if (Near(cur[i], it->second.applied)) {
                    natural[i] = it->second.natural;
                    any_kept = true;
                }
                else if (it->second.epoch == layout_epoch_) {
                    // Not laid out again since the move, yet not where it was put: the move did not take.
                    natural[i] = it->second.natural;
                    any_lost = true;
                }
                else {
                    moved_.erase(it);  // the game laid it out again: cur is its natural place
                }
            }
            if (!b.pet) owner_natural[b.agent_id] = natural[i];
        }
        // Counted per pass, so one unnoticed relayout of all bars is not taken for a broken layout.
        if (any_kept) failures_ = 0;
        else if (any_lost) ++failures_;
        if (failures_ >= kMaxLayoutFailures) {
            GiveUp(bars);
            return;
        }

        bool merge = false;
        if (settings_.pets_beside_owner && !layout_broken_ && !restoring_) {
            for (size_t i = 0; i < bars.size(); ++i) merge |= ok[i] && bars[i].pet && owner_natural.contains(bars[i].owner_agent_id);
        }
        HidePetHeader(bars, merge);
        for (size_t i = 0; i < bars.size(); ++i) {
            if (!ok[i]) continue;
            GW::UI::Frame* f = bars[i].frame;
            const Box& n = natural[i];
            Box target = n;
            if (merge && bars[i].pet) {
                if (auto o = owner_natural.find(bars[i].owner_agent_id); o != owner_natural.end()) {
                    const Box& r = o->second;
                    target = {std::round(r.x0 + 0.5f * r.W() + 0.5f * kBarGap), r.y0, r.x1, r.y1};
                }
            }
            else if (merge) {
                target = {n.x0, n.y0, std::round(n.x0 + 0.5f * n.W() - 0.5f * kBarGap), n.y1};
            }
            const bool to_natural = Near(target, n);
            auto it = moved_.find(f->frame_id);
            if (Near(cur[i], target)) {
                if (to_natural && it != moved_.end()) moved_.erase(it);
                continue;
            }
            const GW::UI::FramePosition before = it != moved_.end() ? it->second.original : f->position;
            if (!Move(f, cur[i], target)) continue;
            if (to_natural) {
                if (it != moved_.end()) moved_.erase(it);
            }
            else {
                moved_[f->frame_id] = {n, target, before, layout_epoch_};
            }
        }
    }

    // With the pets beside their owners the "Tiergefährten" section header is empty: hide the pets
    // section's children that are not pet bars (its header), show them again otherwise.
    void HidePetHeader(const std::vector<BarRef>& bars, bool hide)
    {
        if (!hide) {
            RestorePetHeader();
            return;
        }
        GW::UI::Frame* pets = Child(party_window::HealthBarsFrame(), 3);
        if (!pets) return;
        std::unordered_set<uint32_t> pet_ids;
        for (const auto& b : bars) {
            if (b.pet) pet_ids.insert(b.agent_id);
        }
        for (uint32_t i = 0; i < kMaxChildId; ++i) {
            if (pet_ids.contains(i)) continue;
            GW::UI::Frame* f = GW::UI::GetChildFrame(pets, i);
            if (!(f && f->IsCreated() && f->IsVisible())) continue;
            if (GW::UI::SetFrameVisible(f, false)) pet_header_hidden_.insert(f->frame_id);
        }
    }

    void RestorePetHeader()
    {
        for (const uint32_t id : pet_header_hidden_) {
            GW::UI::Frame* f = GW::UI::GetFrameById(id);
            if (f && f->IsCreated() && !f->IsBeingDestroyed() && !f->IsVisible()) GW::UI::SetFrameVisible(f, true);
        }
        pet_header_hidden_.clear();
    }

    // The game does not take the rects: put every moved bar back as it was and stop for this session.
    void GiveUp(const std::vector<BarRef>& bars)
    {
        layout_broken_ = true;
        for (const auto& b : bars) {
            const auto it = moved_.find(b.frame->frame_id);
            if (it == moved_.end()) continue;
            sdk::Log(sdk::LogLevel::Warn, "party_window_compact", "bar layout given up: agent {} wanted {:.0f},{:.0f} {:.0f}x{:.0f}",
                     b.agent_id, it->second.applied.x0, it->second.applied.y0, it->second.applied.W(), it->second.applied.H());
            b.frame->position = it->second.original;
            GW::UI::TriggerFrameRedraw(b.frame);
        }
        moved_.clear();
        sdk::Toast(sdk::LogLevel::Warn, TR("The game did not take the new bar layout; the bars are back to normal."));
    }

    void DumpBars(std::string& out)
    {
        std::vector<BarRef> bars;
        GW::UI::Frame* party = CollectBars(bars);
        if (!party) return;
        out += std::format("bars: {} moved, epoch {}, failures {}{}\n", moved_.size(), layout_epoch_, failures_,
                           layout_broken_ ? ", given up" : "");
        for (const auto& b : bars) {
            Box s;
            FrameBox(b.frame, party, &s);
            const auto& p = b.frame->position;
            out += std::format("  {} agent={:<6} owner={:<6} id={:<6} screen {:.0f},{:.0f} {:.0f}x{:.0f} | flags={:#x} l={:.1f} b={:.1f} r={:.1f} "
                               "t={:.1f} | scr l={:.1f} b={:.1f} r={:.1f} t={:.1f}{}\n",
                               b.pet ? "pet " : "bar ", b.agent_id, b.owner_agent_id, b.frame->frame_id, s.x0, s.y0, s.W(), s.H(), p.flags,
                               p.left, p.bottom, p.right, p.top, p.screen_left, p.screen_bottom, p.screen_right, p.screen_top,
                               moved_.contains(b.frame->frame_id) ? " [moved]" : "");
        }
    }

    CompanionsPanel companions_;
    std::unordered_set<uint32_t> hidden_;
    std::unordered_set<uint32_t> pet_header_hidden_;
    uint64_t next_scan_ = 0;
    uint64_t next_bars_ = 0;
    bool settings_changed_ = false;
    bool want_dump_ = false;

    struct PendingInvite {
        uint32_t party_id;
        uint64_t since;
    };
    GW::HookEntry invite_entry_;
    std::mutex invite_mutex_;
    std::vector<PendingInvite> invites_;

    void RemoveInvite(uint32_t party_id)
    {
        std::lock_guard lock(invite_mutex_);
        std::erase_if(invites_, [&](const PendingInvite& i) { return i.party_id == party_id; });
    }

    // Popup for received party invitations / join requests.
    void DrawInvites()
    {
        if (!settings_.invite_popup) return;
        std::vector<PendingInvite> list;
        {
            std::lock_guard lock(invite_mutex_);
            list = invites_;
        }
        if (list.empty() || GW::Map::GetInstanceType() == GW::Constants::InstanceType::Loading || !GW::Map::GetIsMapLoaded()) return;
        const uint64_t now = GetTickCount64();
        const ImVec2 center(ImGui::GetIO().DisplaySize.x * 0.5f, ImGui::GetIO().DisplaySize.y * 0.5f);
        ImGui::SetNextWindowPos(center, ImGuiCond_Appearing, ImVec2(0.5f, 0.5f));
        constexpr auto flags = ImGuiWindowFlags_AlwaysAutoResize | ImGuiWindowFlags_NoCollapse | ImGuiWindowFlags_NoSavedSettings;
        std::vector<uint32_t> done;
        if (ImGui::Begin(TR("Party invitation##gwr"), nullptr, flags)) {
            for (const auto& inv : list) {
                GW::PartyInfo* info = GW::PartyMgr::GetPartyInfo(inv.party_id);
                if (!info) {
                    if (now - inv.since > 3000) done.push_back(inv.party_id);  // gone without a cancel
                    continue;
                }
                std::string who = "...";
                if (info->players.valid() && info->players.size() > 0) {
                    if (const wchar_t* n = GW::PlayerMgr::GetPlayerName(info->players[0].login_number); n && *n) who = text::Narrow(n);
                }
                GW::PartyInfo* mine = GW::PartyMgr::GetPartyInfo();
                const bool invite = !mine || mine->GetPartySize() <= info->GetPartySize();
                ImGui::PushID(static_cast<int>(inv.party_id));
                ImGui::TextUnformatted(invite ? TRF("{} invites you to their party.", who).c_str() : TRF("{} wants to join your party.", who).c_str());
                bool accept = false, decline = false;
                if (ImGui::Button(TR("Accept"), ImVec2(120 * sdk::Scale(), 0))) accept = true;
                ImGui::SameLine();
                if (ImGui::Button(TR("Decline"), ImVec2(120 * sdk::Scale(), 0))) decline = true;
                ImGui::PopID();
                if ((accept || decline) && sdk::GameplayAllowed()) {
                    const uint32_t id = inv.party_id;
                    GW::GameThread::Enqueue([id, accept] { GW::PartyMgr::RespondToPartyRequest(id, accept); });
                    done.push_back(id);
                }
            }
        }
        ImGui::End();
        for (const uint32_t id : done) RemoveInvite(id);
    }

    GW::HookEntry layout_entry_;
    std::unordered_set<uint32_t> containers_;
    std::unordered_map<uint32_t, Moved> moved_;  // by frame id
    uint32_t layout_epoch_ = 0;                  // container layouts seen by the hook
    int failures_ = 0;
    bool layout_broken_ = false;
    bool restoring_ = false;
    bool in_layout_ = false;
};

}

sdk::IModule* CreatePartyWindowCompact()
{
    return new PartyWindowCompact();
}

}
