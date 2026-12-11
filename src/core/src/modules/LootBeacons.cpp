// Port of GWToolbox++ LootBeaconsModule (MIT): a pillar of light with two pulsing rings on drops
// chosen by rarity, Kamadan trader price or your own item name rules. Drawn through world_renderer;
// the rings are drawn as geometry instead of GWToolbox' textured sprite from Gw.dat.
#include "BuiltinModules.h"
#include "game/GameText.h"
#include "game/Http.h"
#include "game/TerrainDrape.h"
#include "game/WorldOverlayLogic.h"
#include "game/WorldRenderer.h"

#include <gwr/sdk/ModuleBase.h>
#include <gwr/ui/Widgets.h>

#include <imgui_stdlib.h>

#include <GWCA/Constants/Constants.h>
#include <GWCA/GameContainers/Array.h>
#include <GWCA/GameEntities/Agent.h>
#include <GWCA/GameEntities/Camera.h>
#include <GWCA/GameEntities/Item.h>
#include <GWCA/Managers/AgentMgr.h>
#include <GWCA/Managers/CameraMgr.h>
#include <GWCA/Managers/ChatMgr.h>
#include <GWCA/Managers/GameThreadMgr.h>
#include <GWCA/Managers/ItemMgr.h>
#include <GWCA/Managers/MapMgr.h>

#include <Windows.h>

#include <algorithm>
#include <atomic>
#include <cmath>
#include <map>
#include <memory>
#include <mutex>
#include <numbers>
#include <string>
#include <thread>
#include <unordered_map>
#include <unordered_set>
#include <vector>
#include <gwr/I18n.h>
#include <gwr/TextUtil.h>

namespace gwr::core {

inline namespace loot_beacons_impl {

namespace wr = world_renderer;
namespace wo = world_overlay;

struct NameRule {
    std::string match;
    uint32_t color = 0;        // ImU32; alpha 0 = colour of the item's rarity
    uint32_t rarities = 0x1f;  // bit per rarity: white, blue, purple, gold, green
    bool enabled = true;
};

struct ValueTier {
    bool enabled = true;
    int threshold = 0;  // gold, against the Kamadan trader price
    uint32_t color = 0;
};

struct LootBeaconsSettings {
    float beam_height = 225.f;
    bool show_reserved_for_others = false;
    ValueTier value_low{true, 1000, IM_COL32(255, 140, 0, 50)};
    ValueTier value_high{true, 15000, IM_COL32(255, 140, 0, 170)};
    bool white = false;
    bool blue = false;
    bool purple = true;
    bool gold = true;
    bool green = true;
    std::vector<NameRule> name_rules;
    bool chat_drops = true;           // write drops to the local chat
    bool chat_only_beacons = true;    // ... only those that get a beacon
};

constexpr float kRingSpacing = 4.f;     // how far the two rings start from the true radius
constexpr float kRingRadius = 45.f;     // the radius both rings pulse around
constexpr float kRingWidth = 5.f;
constexpr int kRingSegments = 40;
constexpr float kBeamWidth = 35.f;
constexpr float kBeamSolidFraction = 0.25f;  // bottom share of the beam that stays solid before fading
constexpr float kPulseInterval = 0.85f;      // seconds for the rings to go from apart to meeting
constexpr float kDimmed = 0.4f;              // reserved for another party member
constexpr uint32_t kRarityAlpha = 170;
constexpr uint64_t kScanInterval = 250;
constexpr uint64_t kPriceInterval = 5 * 60 * 1000;
constexpr uint64_t kShownTimeout = 250;

wo::Rarity RarityOf(const GW::Item* item)
{
    if ((item->interaction & 0x10) != 0) return wo::Rarity::Green;
    if ((item->interaction & 0x400000) != 0) return wo::Rarity::Purple;
    if ((item->interaction & 0x20000) != 0) return wo::Rarity::Gold;
    if (item->single_item_name && item->single_item_name[0] == 0xA3F) return wo::Rarity::Blue;
    return wo::Rarity::White;
}

// D3DCOLOR of the item's name tag in game, so the beacon matches it.
uint32_t RarityColor(wo::Rarity rarity)
{
    uint32_t argb = 0;
    switch (rarity) {
    case wo::Rarity::White: argb = GW::Chat::TextColor::ColorItemCommon; break;
    case wo::Rarity::Blue: argb = GW::Chat::TextColor::ColorItemEnhance; break;
    case wo::Rarity::Purple: argb = GW::Chat::TextColor::ColorItemUncommon; break;
    case wo::Rarity::Gold: argb = GW::Chat::TextColor::ColorItemRare; break;
    case wo::Rarity::Green: argb = GW::Chat::TextColor::ColorItemUnique; break;
    default: return 0;
    }
    return (kRarityAlpha << 24) | (argb & 0x00FFFFFFu);
}

uint32_t ScaleAlpha(uint32_t d3d_color, float f)
{
    const auto a = static_cast<uint32_t>(std::clamp(static_cast<float>(d3d_color >> 24) * f, 0.f, 255.f));
    return (d3d_color & 0x00FFFFFFu) | (a << 24);
}

class LootBeacons;
LootBeacons* g_self = nullptr;

class LootBeacons final : public sdk::ModuleBase<LootBeaconsSettings> {
public:
    LootBeacons() : ModuleBase("loot_beacons") {}

    void __cdecl Initialize() override
    {
        g_self = this;
        wr::RegisterDraw(&LootBeacons::DrawInWorld);
    }

    void __cdecl Terminate() override
    {
        wr::UnregisterDraw(&LootBeacons::DrawInWorld);
        if (price_thread_.joinable()) price_thread_.join();
        beacons_.clear();
        g_self = nullptr;
    }

    void __cdecl Draw(bool* visible) override
    {
        if (*visible) shown_at_ = GetTickCount64();
    }

    void __cdecl DrawSettings() override
    {
        auto& s = settings_;
        if (wr::HasFailed()) ImGui::TextColored(ImVec4(1, 0.4f, 0.4f, 1), TR("In-world drawing could not hook the game; beacons are drawn on top of the HUD."));
        bool c = false;

        ImGui::TextUnformatted(TR("Beacon by gold value"));
        ImGui::TextDisabled(TR("Drops whose Kamadan trader price reaches a threshold, whatever their rarity (ectos, gems, runes, ...).\n"
                            "An item above both thresholds takes the higher tier's colour."));
        int i = 0;
        for (auto* tier : {&s.value_low, &s.value_high}) {
            ImGui::PushID(i++);
            c |= ImGui::Checkbox("##enabled", &tier->enabled);
            ImGui::SameLine();
            ImGui::SetNextItemWidth(110.f * sdk::Scale());
            c |= ImGui::DragInt("gold##threshold", &tier->threshold, 50.f, 0, 1000000);
            ImGui::SameLine();
            c |= ui::ColorEdit("##color", &tier->color);
            ImGui::PopID();
        }
        {
            std::scoped_lock lock(price_mutex_);
            if (prices_.empty()) ImGui::TextDisabled(TR("Trader prices: %s"), price_error_.empty() ? TR("loading ...") : price_error_.c_str());
            else ImGui::TextDisabled(TR("Trader prices: %zu items from kamadan.gwtoolbox.com"), prices_.size());
        }

        ImGui::Separator();
        ImGui::TextUnformatted(TR("Custom item beacons"));
        ImGui::TextDisabled(TR("Drops whose name contains the text (any case), e.g. \"scroll\" or \"glob of ectoplasm\".\n"
                            "/text/ is a regular expression, flag I after the slash makes it case sensitive.\n"
                            "Colour with alpha 0 uses the rarity colour. Checked first; the first matching rule wins."));
        static constexpr const char* kRarityNames[] = {"White", "Blue", "Purple", "Gold", "Green"};
        for (size_t r = 0; r < s.name_rules.size(); ++r) {
            auto& rule = s.name_rules[r];
            ImGui::PushID(static_cast<int>(r));
            bool rc = ImGui::Checkbox("##enabled", &rule.enabled);
            ImGui::SameLine();
            ImGui::SetNextItemWidth(180.f * sdk::Scale());
            rc |= ImGui::InputText("##match", &rule.match);
            ImGui::SameLine();
            rc |= ui::ColorEdit("##color", &rule.color);
            for (uint32_t b = 0; b < 5; ++b) {
                ImGui::SameLine();
                bool on = (rule.rarities & (1u << b)) != 0;
                if (ImGui::Checkbox(kRarityNames[b], &on)) {
                    rule.rarities = on ? rule.rarities | (1u << b) : rule.rarities & ~(1u << b);
                    rc = true;
                }
            }
            ImGui::SameLine();
            const bool remove = ImGui::SmallButton("x");
            if (!rule.match.empty() && !wo::NamePattern(rule.match).Valid()) {
                ImGui::SameLine();
                ImGui::TextColored(ImVec4(1, 0.4f, 0.4f, 1), TR("invalid regex"));
            }
            ImGui::PopID();
            if (remove) {
                s.name_rules.erase(s.name_rules.begin() + static_cast<std::ptrdiff_t>(r));
                c = true;
                break;
            }
            c |= rc;
        }
        if (ImGui::Button(TR("Add item beacon"))) {
            s.name_rules.emplace_back();
            c = true;
        }

        ImGui::Separator();
        ImGui::TextUnformatted(TR("Beacon by rarity"));
        ImGui::SameLine();
        ImGui::TextDisabled(TR("(colour of the item's name tag)"));
        c |= ImGui::Checkbox(TR("Gold"), &s.gold);
        ImGui::SameLine();
        c |= ImGui::Checkbox(TR("Green"), &s.green);
        ImGui::SameLine();
        c |= ImGui::Checkbox(TR("Purple"), &s.purple);
        ImGui::SameLine();
        c |= ImGui::Checkbox(TR("Blue"), &s.blue);
        ImGui::SameLine();
        c |= ImGui::Checkbox(TR("White"), &s.white);
        c |= ImGui::Checkbox(TR("Show beacons on items reserved for other party members (dimmed)"), &s.show_reserved_for_others);

        ImGui::Separator();
        c |= ImGui::Checkbox(TR("Write drops to the local chat"), &s.chat_drops);
        if (s.chat_drops) {
            ImGui::Indent();
            c |= ImGui::Checkbox(TR("Only drops that get a beacon"), &s.chat_only_beacons);
            ImGui::Unindent();
        }

        ImGui::Separator();
        c |= ImGui::DragFloat(TR("Beam height"), &s.beam_height, 5.f, 10.f, 2000.f, "%.0f", ImGuiSliderFlags_AlwaysClamp);
        if (c) {
            Invalidate();
            RequestSave();
        }
    }

protected:
    void OnSettingsLoaded() override { Invalidate(); }

private:
    struct Beacon {
        uint32_t item_id = 0;
        float x = 0, y = 0, z = 0;  // z: ground under the item (GW up is -z)
        uint32_t color = 0;         // D3DCOLOR, alpha 0 = no beacon
        bool dimmed = false;
        bool named = false;         // name rules were checked against the decoded name
        uint64_t seen = 0;
        std::vector<float> ring_z;  // surface height around the ring, sampled once
    };

    static void DrawInWorld(IDirect3DDevice9* device)
    {
        if (g_self) g_self->Render(device);
    }

    void Invalidate()
    {
        beacons_.clear();
        rules_.clear();
        for (const auto& rule : settings_.name_rules) {
            if (!rule.enabled || rule.match.empty() || !rule.rarities) continue;
            wo::NamePattern pattern(rule.match);
            if (pattern.Valid()) rules_.push_back({std::move(pattern), rule.color, rule.rarities});
        }
    }

    bool ValueTiersEnabled() const
    {
        return (settings_.value_low.enabled && settings_.value_low.threshold > 0) ||
               (settings_.value_high.enabled && settings_.value_high.threshold > 0);
    }

    void RefreshPrices(uint64_t now)
    {
        if (!ValueTiersEnabled() || fetching_ || (prices_at_ && now - prices_at_ < kPriceInterval)) return;
        if (price_thread_.joinable()) price_thread_.join();
        fetching_ = true;
        prices_at_ = now;
        price_thread_ = std::thread([this] {
            const auto response = http::Get(L"https://kamadan.gwtoolbox.com/trader_quotes", 10000);
            auto parsed = response.ok ? wo::ParseTraderQuotes(response.body) : decltype(prices_){};
            {
                std::scoped_lock lock(price_mutex_);
                if (!parsed.empty()) {
                    prices_ = std::move(parsed);
                    price_error_.clear();
                    prices_changed_ = true;
                }
                else {
                    price_error_ = response.ok ? "unexpected answer" : response.error;
                    prices_at_ = GetTickCount64() + 30000 - kPriceInterval;  // retry in 30 s
                }
            }
            fetching_ = false;
        });
    }

    uint32_t PriceOf(const GW::Item* item)
    {
        std::vector<uint32_t> mods;
        if (item->mod_struct) {
            for (uint32_t i = 0; i < item->mod_struct_size; ++i) mods.push_back(item->mod_struct[i].mod);
        }
        const char* id = wo::TraderPriceId(static_cast<uint32_t>(item->type), item->model_id, mods);
        if (!id) return 0;
        std::scoped_lock lock(price_mutex_);
        const auto it = prices_.find(id);
        return it == prices_.end() ? 0 : it->second;
    }

    // Decides colour and dimming of one drop. Returns false while its name is still being decoded.
    bool Classify(const GW::AgentItem& agent, const GW::Item& item, Beacon& beacon)
    {
        const auto& s = settings_;
        const uint32_t me = GW::Agents::GetControlledCharacterId();
        const bool mine = !agent.owner || agent.owner == me;
        beacon.dimmed = !mine;
        beacon.color = 0;
        beacon.named = true;
        if (!mine && !s.show_reserved_for_others) return true;

        const auto rarity = RarityOf(&item);
        if (!rules_.empty()) {
            const wchar_t* enc = item.single_item_name && *item.single_item_name ? item.single_item_name : item.name_enc;
            const std::string& name = enc && *enc ? game_text::Decode(enc) : empty_;
            if (name.empty() && enc && *enc) beacon.named = false;  // retried on the next scan
            for (const auto& rule : rules_) {
                if (!(rule.rarities & (1u << static_cast<uint32_t>(rarity)))) continue;
                if (name.empty() || !rule.pattern.Matches(name)) continue;
                beacon.color = (rule.color >> 24) ? wr::ToD3D(rule.color) : RarityColor(rarity);
                beacon.named = true;
                return true;
            }
        }

        const uint32_t price = ValueTiersEnabled() ? PriceOf(&item) : 0;
        const ValueTier* tier = nullptr;
        for (const auto* t : {&s.value_low, &s.value_high}) {
            if (t->enabled && t->threshold > 0 && price >= static_cast<uint32_t>(t->threshold) && (!tier || t->threshold > tier->threshold)) tier = t;
        }
        if (tier) {
            beacon.color = wr::ToD3D(tier->color);
            return beacon.named;
        }
        bool by_rarity = false;
        switch (rarity) {
        case wo::Rarity::White: by_rarity = s.white; break;
        case wo::Rarity::Blue: by_rarity = s.blue; break;
        case wo::Rarity::Purple: by_rarity = s.purple; break;
        case wo::Rarity::Gold: by_rarity = s.gold; break;
        case wo::Rarity::Green: by_rarity = s.green; break;
        default: break;
        }
        if (by_rarity) beacon.color = RarityColor(rarity);
        return beacon.named;
    }

    // Writes a new drop to the local chat once, in its rarity colour.
    void AnnounceDrop(const GW::AgentItem& agent, const GW::Item& item, const Beacon& b, bool baseline)
    {
        if (announced_.contains(agent.agent_id)) return;
        if (!baseline) {
            const uint32_t me = GW::Agents::GetControlledCharacterId();
            const bool mine = !agent.owner || agent.owner == me;
            if (!mine && !settings_.show_reserved_for_others) {
                announced_.insert(agent.agent_id);
                return;
            }
            if (settings_.chat_only_beacons && (b.color >> 24) == 0) {
                announced_.insert(agent.agent_id);
                return;
            }
            const wchar_t* enc = item.single_item_name && *item.single_item_name ? item.single_item_name : item.name_enc;
            if (!enc || !*enc) {
                announced_.insert(agent.agent_id);
                return;
            }
            const std::string& name = game_text::Decode(enc);
            if (name.empty()) return;  // still decoding, retried on the next scan
            const uint32_t rgb = (RarityColor(RarityOf(&item)) & 0x00FFFFFFu);
            wchar_t color[16];
            swprintf_s(color, L"%06X", rgb);
            const std::wstring line = std::wstring(L"<c=#") + color + L">" + text::Widen(name) + L"</c>";
            GW::GameThread::Enqueue([line] { GW::Chat::WriteChat(GW::Chat::CHANNEL_ALL, line.c_str(), L"Drop"); });
        }
        announced_.insert(agent.agent_id);
    }

    void Scan(uint64_t now)
    {
        const auto* agents = GW::Agents::GetAgentArray();
        if (!agents) {
            beacons_.clear();
            return;
        }
        const bool baseline = !scanned_once_;  // items already on the ground when scanning starts are not "drops"
        bool reclassify = false;
        {
            std::scoped_lock lock(price_mutex_);
            reclassify = std::exchange(prices_changed_, false);
        }
        for (const GW::Agent* agent : *agents) {
            const GW::AgentItem* agent_item = agent ? agent->GetAsAgentItem() : nullptr;
            if (!agent_item) continue;
            const GW::Item* item = GW::Items::GetItemById(agent_item->item_id);
            if (!item) continue;
            auto [it, inserted] = beacons_.try_emplace(agent_item->agent_id);
            Beacon& b = it->second;
            b.seen = now;
            if (inserted || b.item_id != agent_item->item_id || reclassify || !b.named) {
                if (b.item_id != agent_item->item_id) b.ring_z.clear();
                b.item_id = agent_item->item_id;
                b.x = agent_item->pos.x;
                b.y = agent_item->pos.y;
                b.z = agent_item->z;
                Classify(*agent_item, *item, b);
            }
            if (settings_.chat_drops && b.named) AnnounceDrop(*agent_item, *item, b, baseline);
        }
        scanned_once_ = true;
        std::erase_if(beacons_, [now](const auto& entry) { return entry.second.seen != now; });
    }

    void EmitBeam(const Beacon& b, float right_x, float right_y)
    {
        const float half = kBeamWidth * 0.5f;
        const float z_solid = b.z - settings_.beam_height * kBeamSolidFraction;
        const float z_top = b.z - settings_.beam_height;
        const uint32_t full = ScaleAlpha(b.color, b.dimmed ? kDimmed : 1.f);
        const uint32_t zero = b.color & 0x00FFFFFFu;
        const auto at = [&](float t, float z, uint32_t col) { return wr::Vertex{b.x + right_x * half * t, b.y + right_y * half * t, z, col}; };
        // Columns left/centre/right; only the centre carries alpha, so the beam tapers to both edges.
        const wr::Vertex base[3] = {at(-1, b.z, zero), at(0, b.z, full), at(1, b.z, zero)};
        const wr::Vertex solid[3] = {at(-1, z_solid, zero), at(0, z_solid, full), at(1, z_solid, zero)};
        const wr::Vertex top[3] = {at(-1, z_top, zero), at(0, z_top, zero), at(1, z_top, zero)};
        const auto quad = [this](const wr::Vertex& a0, const wr::Vertex& a1, const wr::Vertex& b0, const wr::Vertex& b1) {
            frame_.insert(frame_.end(), {a0, a1, b1, a0, b1, b0});
        };
        quad(base[0], base[1], solid[0], solid[1]);
        quad(base[1], base[2], solid[1], solid[2]);
        quad(solid[0], solid[1], top[0], top[1]);
        quad(solid[1], solid[2], top[1], top[2]);
    }

    void EmitRing(const Beacon& b, float radius, uint32_t col)
    {
        const float r_in = std::max(1.f, radius - kRingWidth * 0.5f);
        const float r_out = radius + kRingWidth * 0.5f;
        constexpr float kLift = 3.f;
        for (int i = 0; i < kRingSegments; ++i) {
            const int i1 = (i + 1) % kRingSegments;
            const float a0 = static_cast<float>(i) * 2.f * std::numbers::pi_v<float> / kRingSegments;
            const float a1 = static_cast<float>(i1) * 2.f * std::numbers::pi_v<float> / kRingSegments;
            const float z0 = b.ring_z[i] - kLift, z1 = b.ring_z[i1] - kLift;
            const wr::Vertex in0{b.x + std::cos(a0) * r_in, b.y + std::sin(a0) * r_in, z0, col};
            const wr::Vertex out0{b.x + std::cos(a0) * r_out, b.y + std::sin(a0) * r_out, z0, col};
            const wr::Vertex in1{b.x + std::cos(a1) * r_in, b.y + std::sin(a1) * r_in, z1, col};
            const wr::Vertex out1{b.x + std::cos(a1) * r_out, b.y + std::sin(a1) * r_out, z1, col};
            frame_.insert(frame_.end(), {in0, out0, out1, in0, out1, in1});
        }
    }

    void Render(IDirect3DDevice9* device)
    {
        const auto now = GetTickCount64();
        if (now - shown_at_ > kShownTimeout || GW::Map::GetInstanceType() != GW::Constants::InstanceType::Explorable ||
            !GW::Map::GetIsMapLoaded()) {
            beacons_.clear();
            announced_.clear();
            scanned_once_ = false;
            return;
        }
        RefreshPrices(now);
        if (now - scanned_at_ >= kScanInterval) {
            scanned_at_ = now;
            Scan(now);
        }
        if (beacons_.empty()) return;

        const GW::Camera* cam = GW::CameraMgr::GetCamera();
        if (!cam) return;
        // Horizontal axis perpendicular to the view direction, for an upright billboard.
        float right_x = 1.f, right_y = 0.f;
        const float fx = cam->look_at_target.x - cam->position.x, fy = cam->look_at_target.y - cam->position.y;
        if (const float len = std::sqrt(fx * fx + fy * fy); len > 0.0001f) {
            right_x = fy / len;
            right_y = -fx / len;
        }

        // One shared pulse for all beacons: the rings move between apart and meeting in the middle.
        constexpr auto kPeriod = static_cast<uint64_t>(4 * kPulseInterval * 1000);
        const float cycle = static_cast<float>(now % kPeriod) * (2.f * std::numbers::pi_v<float> / static_cast<float>(kPeriod));
        const float osc = 0.5f - 0.5f * std::cos(cycle);
        const float r_min = kRingRadius - kRingSpacing, r_max = kRingRadius + kRingSpacing;
        const float r_outer = std::lerp(r_max, r_min, osc), r_inner = std::lerp(r_min, r_max, osc);

        const auto n_planes = terrain_drape::PathingPlaneCount();
        frame_.clear();
        int builds = 0;
        for (auto& [id, b] : beacons_) {
            if ((b.color >> 24) == 0) continue;
            const float dx = b.x - cam->look_at_target.x, dy = b.y - cam->look_at_target.y;
            if (dx * dx + dy * dy > GW::Constants::SqrRange::Compass) continue;
            if (b.ring_z.empty()) {
                if (!n_planes || builds >= 4) continue;  // bounded surface queries per frame
                ++builds;
                b.ring_z.resize(kRingSegments);
                for (int i = 0; i < kRingSegments; ++i) {
                    const float a = static_cast<float>(i) * 2.f * std::numbers::pi_v<float> / kRingSegments;
                    const float z = terrain_drape::SurfaceZ(b.x + std::cos(a) * kRingRadius, b.y + std::sin(a) * kRingRadius, n_planes);
                    b.ring_z[i] = z != 0.f ? z : b.z;
                }
                if (b.z == 0.f) b.z = b.ring_z[0];
            }
            EmitBeam(b, right_x, right_y);
            const uint32_t ring_col = b.dimmed ? ScaleAlpha(b.color, kDimmed) : b.color;
            EmitRing(b, r_outer, ring_col);
            EmitRing(b, r_inner, ring_col);
        }
        wr::DrawTriangles(device, frame_, true);
    }

    struct CompiledRule {
        wo::NamePattern pattern;
        uint32_t color;
        uint32_t rarities;
    };

    std::unordered_map<uint32_t, Beacon> beacons_;
    std::vector<CompiledRule> rules_;
    std::vector<wr::Vertex> frame_;
    const std::string empty_;
    uint64_t scanned_at_ = 0;
    uint64_t shown_at_ = 0;
    std::unordered_set<uint32_t> announced_;  // agent ids already written to chat
    bool scanned_once_ = false;

    std::mutex price_mutex_;
    std::map<std::string, uint32_t, std::less<>> prices_;
    std::string price_error_;
    bool prices_changed_ = false;
    std::atomic<bool> fetching_ = false;
    std::atomic<uint64_t> prices_at_ = 0;
    std::thread price_thread_;
};

}

sdk::IModule* CreateLootBeacons()
{
    return new LootBeacons();
}

}
