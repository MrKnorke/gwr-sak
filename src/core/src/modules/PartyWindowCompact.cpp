// Compact party window: hides the window title ("Form a party (x/y)"), the normal/hard mode row
// and the four buttons under the health bars (kick, leave, enter, search), to go with the
// Minimalus UI GWR extension. A texture pack can only repaint these, so the frames are hidden.
//
// The child ids of these frames are not known, so the party frame's tree is scanned and frames
// are picked by where they sit relative to the health bars (party_window::Get()). The game shows
// some of them again on party changes, so the scan repeats. "Copy frame tree" puts the scanned
// tree on the clipboard to pin the frames down if the heuristic misses.
#include "BuiltinModules.h"

#include "../game/PartyWindow.h"

#include <gwr/sdk/ModuleBase.h>

#include <GWCA/Constants/Constants.h>
#include <GWCA/Managers/MapMgr.h>
#include <GWCA/Managers/UIMgr.h>

#include <Windows.h>

#include <gwr/I18n.h>

#include <cmath>
#include <format>
#include <string>
#include <unordered_set>

namespace gwr::core {

inline namespace party_window_compact_impl {

struct PartyWindowCompactSettings {
    bool hide_title = true;
    bool hide_mode_row = true;
    bool hide_buttons = true;
};

constexpr uint64_t kScanMs = 500;
constexpr uint32_t kMaxChildId = 48;
constexpr int kMaxDepth = 8;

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

class PartyWindowCompact final : public sdk::ModuleBase<PartyWindowCompactSettings> {
public:
    PartyWindowCompact() : ModuleBase("party_window_compact") {}

    // Update and Terminate run on the game's main thread (the render thread).
    void __cdecl Terminate() override { RestoreAll(); }

    void __cdecl Update(float) override
    {
        const uint64_t now = GetTickCount64();
        if (now < next_scan_) return;
        next_scan_ = now + kScanMs;
        if (GW::Map::GetInstanceType() == GW::Constants::InstanceType::Loading) {
            hidden_.clear();  // frames are rebuilt on map change
            return;
        }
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
    };

    Kind Classify(const Ctx& c, const Box& b) const
    {
        const float w = c.frame.W();
        if (w <= 0) return Kind::None;
        // Above the health bars, in the left part (the eye and close buttons sit on the right).
        if (b.y1 <= c.bars_top + 2.0f && b.y0 >= c.frame.y0 - 2.0f && b.x1 <= c.frame.x0 + 0.6f * w) {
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
        Walk(c, c.party, 0, "");
        if (c.dumping) {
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
    }

    std::unordered_set<uint32_t> hidden_;
    uint64_t next_scan_ = 0;
    bool settings_changed_ = false;
    bool want_dump_ = false;
};

}

sdk::IModule* CreatePartyWindowCompact()
{
    return new PartyWindowCompact();
}

}
