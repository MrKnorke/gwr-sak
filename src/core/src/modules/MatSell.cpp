// matSell: sell crafting materials to the material trader faster.
//  - While a trader window is open, a window lists the materials in your bags with the trader's
//    quote ("Angebot einholen") already fetched, so no click per item is needed to see the price.
//  - "Sell stack" sells the whole stack (up to 250) in units of 10 at the shown price: quote, sell,
//    repeat. It stops when a quote is lower than the one shown or the game stops answering.
// The game's own list is not drawn over (its frames are unknown); the prices live in this window.
#include "BuiltinModules.h"

#include "game/GameText.h"

#include <gwr/sdk/ModuleBase.h>

#include <GWCA/Constants/Constants.h>
#include <GWCA/GameEntities/Agent.h>
#include <GWCA/GameEntities/Item.h>
#include <GWCA/Managers/AgentMgr.h>
#include <GWCA/Managers/GameThreadMgr.h>
#include <GWCA/Managers/ItemMgr.h>
#include <GWCA/Managers/MapMgr.h>
#include <GWCA/Managers/MerchantMgr.h>
#include <GWCA/Managers/UIMgr.h>

#include <imgui.h>

#include <Windows.h>

#include <algorithm>
#include <cmath>
#include <format>
#include <mutex>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <vector>
#include <gwr/I18n.h>

namespace gwr::core {

inline namespace mat_sell_impl {

using Bag = GW::Constants::Bag;

struct MatSellSettings {
    bool auto_quote = true;
};

constexpr uint64_t kQuoteTimeoutMs = 2500;
constexpr uint64_t kSellTimeoutMs = 3000;
constexpr uint64_t kRowsEveryMs = 250;
constexpr float kLeaveDistance = 300.0f;  // half of where the game closes the trader window (window hides earlier)

struct Row {
    uint32_t item_id = 0;
    uint32_t model_id = 0;
    uint32_t quantity = 0;
    uint32_t unit = 10;   // common materials are traded by 10, rare ones one by one
    uint32_t price = 0;   // gold per unit, 0 = no quote yet
    std::string name;
};

struct Job {
    bool active = false;
    uint32_t item_id = 0;
    uint32_t model_id = 0;
    uint32_t unit = 10;
    uint32_t expected = 0;  // the price that was shown
    uint32_t total = 0;     // units to sell
    uint32_t done = 0;
    uint64_t gold = 0;
    uint32_t qty_before = 0;
    enum class Phase { Idle, Quoting, Selling } phase = Phase::Idle;
    uint64_t since = 0;
};

class MatSell final : public sdk::ModuleBase<MatSellSettings> {
public:
    MatSell() : ModuleBase("mat_sell") {}

    void __cdecl Initialize() override
    {
        GW::UI::RegisterUIMessageCallback(&entry_, GW::UI::UIMessage::kVendorWindow,
                                          [this](GW::HookStatus*, GW::UI::UIMessage, void* wparam, void*) {
                                              OnWindow(static_cast<const GW::UI::UIPacket::kVendorWindow*>(wparam));
                                          }, 0x4000);
        GW::UI::RegisterUIMessageCallback(&entry_, GW::UI::UIMessage::kVendorItems,
                                          [this](GW::HookStatus*, GW::UI::UIMessage, void* wparam, void*) {
                                              OnItems(static_cast<const GW::UI::UIPacket::kVendorItems*>(wparam));
                                          }, 0x4000);
        GW::UI::RegisterUIMessageCallback(&entry_, GW::UI::UIMessage::kVendorQuote,
                                          [this](GW::HookStatus*, GW::UI::UIMessage, void* wparam, void*) {
                                              OnQuote(static_cast<const GW::UI::UIPacket::kVendorQuote*>(wparam));
                                          }, 0x4000);
    }

    void __cdecl Terminate() override { GW::UI::RemoveUIMessageCallback(&entry_); }

    // Game thread.
    void __cdecl Update(float) override
    {
        if (!open_) return;
        const uint64_t now = GetTickCount64();
        if (GW::Map::GetInstanceType() == GW::Constants::InstanceType::Loading ||
            static_cast<uint32_t>(GW::Map::GetMapID()) != map_ || MerchantGone()) {
            Close();
            return;
        }
        if (job_.active) StepJob(now);
        else if (settings_.auto_quote) StepPrefetch(now);
        if (now - rows_at_ >= kRowsEveryMs) {
            rows_at_ = now;
            RebuildRows();
        }
    }

    void __cdecl Draw(bool* visible) override
    {
        std::vector<Row> rows;
        Job job;
        {
            std::lock_guard lock(mutex_);
            if (!open_) return;
            rows = rows_;
            job = job_;
        }
        if (!*visible) return;

        const auto* vp = ImGui::GetMainViewport();
        ImGui::SetNextWindowPos(ImVec2(vp->Size.x * 0.62f, vp->Size.y * 0.2f), ImGuiCond_FirstUseEver);
        ImGui::SetNextWindowSize(ImVec2(420, 300), ImGuiCond_FirstUseEver);
        if (ImGui::Begin(TR("Material sell##gwr"), nullptr)) {
            if (job.active) {
                ImGui::TextUnformatted(TRF("Selling: {} / {} ({} gold)", job.done, job.total, job.gold).c_str());
                ImGui::SameLine();
                if (ImGui::SmallButton(TR("Cancel"))) GW::GameThread::Enqueue([this] { job_.active = false; });
            }
            else if (rows.empty()) {
                ImGui::TextDisabled("%s", TR("No materials in your bags."));
            }
            else {
                ImGui::TextDisabled("%s", TR("Price per unit of 10 (rare materials: each)."));
            }
            if (ImGui::BeginTable("##mats", 4, ImGuiTableFlags_RowBg | ImGuiTableFlags_ScrollY | ImGuiTableFlags_SizingStretchProp)) {
                ImGui::TableSetupColumn(TR("Material"), ImGuiTableColumnFlags_WidthStretch);
                ImGui::TableSetupColumn(TR("Amount"), ImGuiTableColumnFlags_WidthFixed, 56.0f);
                ImGui::TableSetupColumn(TR("Price"), ImGuiTableColumnFlags_WidthFixed, 56.0f);
                ImGui::TableSetupColumn("##sell", ImGuiTableColumnFlags_WidthFixed, 110.0f);
                ImGui::TableSetupScrollFreeze(0, 1);
                ImGui::TableHeadersRow();
                for (const Row& r : rows) {
                    ImGui::PushID(static_cast<int>(r.item_id));
                    ImGui::TableNextRow();
                    ImGui::TableNextColumn();
                    ImGui::TextUnformatted(r.name.c_str());
                    ImGui::TableNextColumn();
                    ImGui::Text("%u", r.quantity);
                    ImGui::TableNextColumn();
                    if (r.price) ImGui::Text("%u", r.price);
                    else ImGui::TextDisabled("...");
                    ImGui::TableNextColumn();
                    const bool can = r.price && r.quantity >= r.unit && !job.active;
                    ImGui::BeginDisabled(!can);
                    if (ImGui::SmallButton(TR("Sell stack"))) {
                        const uint32_t id = r.item_id;
                        GW::GameThread::Enqueue([this, id] { StartJob(id); });
                    }
                    ImGui::EndDisabled();
                    ImGui::PopID();
                }
                ImGui::EndTable();
            }
        }
        ImGui::End();
    }

    void __cdecl DrawSettings() override
    {
        ImGui::TextWrapped("%s", TR("While a material trader window is open, a window lists the materials in your bags with the trader's price already fetched and a button that sells a whole stack at that price."));
        if (ImGui::Checkbox(TR("Fetch the prices automatically"), &settings_.auto_quote)) RequestSave();
    }

private:
    bool MerchantGone() const
    {
        const GW::AgentLiving* me = GW::Agents::GetControlledCharacter();
        const GW::Agent* npc = merchant_agent_ ? GW::Agents::GetAgentByID(merchant_agent_) : nullptr;
        if (!merchant_agent_) return false;
        if (!me || !npc) return true;
        return std::hypot(me->pos.x - npc->pos.x, me->pos.y - npc->pos.y) > kLeaveDistance;
    }

    void OnWindow(const GW::UI::UIPacket::kVendorWindow* p)
    {
        if (!p) return;
        using T = GW::Merchant::TransactionType;
        if (p->transaction_type != T::TraderBuy && p->transaction_type != T::TraderSell) return;
        std::lock_guard lock(mutex_);
        // Shown only once the item list proves this is a material trader (OnItems).
        const uint32_t agent = p->unk ? p->unk : p->merchant_agent_id;
        if (open_ && merchant_agent_ == agent) return;
        open_ = false;
        merchant_agent_ = agent;
        map_ = static_cast<uint32_t>(GW::Map::GetMapID());
        prices_.clear();
        tried_.clear();
        job_ = {};
        pending_item_ = 0;
        rows_.clear();
    }

    // The trader's stock: a material trader sells nothing but crafting materials.
    void OnItems(const GW::UI::UIPacket::kVendorItems* p)
    {
        if (!p || !merchant_agent_) return;
        using T = GW::Merchant::TransactionType;
        if (p->transaction_type != T::TraderBuy && p->transaction_type != T::TraderSell) return;
        bool materials = p->item_ids_count > 0 && p->item_ids_buffer1;
        for (uint32_t i = 0; materials && i < p->item_ids_count; ++i) {
            const GW::Item* item = GW::Items::GetItemById(p->item_ids_buffer1[i]);
            materials = item && item->GetIsMaterial();
        }
        std::lock_guard lock(mutex_);
        open_ = materials;
        if (!materials) rows_.clear();
    }

    void Close()
    {
        std::lock_guard lock(mutex_);
        open_ = false;
        merchant_agent_ = 0;
        job_ = {};
        pending_item_ = 0;
        rows_.clear();
    }

    void OnQuote(const GW::UI::UIPacket::kVendorQuote* q)
    {
        if (!q || !open_) return;
        const GW::Item* item = GW::Items::GetItemById(q->item_id);
        if (!item) return;
        {
            std::lock_guard lock(mutex_);
            prices_[item->model_id] = q->price;
            if (pending_item_ == q->item_id) pending_item_ = 0;
        }
        if (!job_.active || job_.phase != Job::Phase::Quoting || job_.item_id != q->item_id) return;
        if (job_.expected && q->price < job_.expected) {
            Abort(TRF("Price dropped to {}: selling stopped", q->price));
            return;
        }
        job_.qty_before = item->quantity;
        job_.phase = Job::Phase::Selling;
        job_.since = GetTickCount64();
        job_.expected = job_.expected ? job_.expected : q->price;
        job_gold_pending_ = q->price;
        if (!GW::Merchant::TransactItems()) Abort(TR("The game refused the sale"));
    }

    void Abort(const std::string& why)
    {
        sdk::Toast(sdk::LogLevel::Warn, why);
        std::lock_guard lock(mutex_);
        job_ = {};
    }

    static bool IsMaterial(const GW::Item* item)
    {
        if (!item || !item->bag || !item->GetIsMaterial()) return false;
        return GW::Items::GetMaterialSlot(item) != GW::Constants::MaterialSlot::Count;
    }

    static uint32_t UnitOf(const GW::Item* item)
    {
        return GW::Items::GetMaterialSlot(item) <= GW::Constants::MaterialSlot::Feather ? 10u : 1u;
    }

    void RebuildRows()
    {
        std::vector<Row> rows;
        for (auto id = static_cast<int>(Bag::Backpack); id <= static_cast<int>(Bag::Bag_2); ++id) {
            const GW::Bag* bag = GW::Items::GetBag(static_cast<Bag>(id));
            if (!bag || !bag->items.valid()) continue;
            for (const GW::Item* item : bag->items) {
                if (!IsMaterial(item)) continue;
                Row r;
                r.item_id = item->item_id;
                r.model_id = item->model_id;
                r.quantity = item->quantity;
                r.unit = UnitOf(item);
                const wchar_t* enc = item->single_item_name && *item->single_item_name ? item->single_item_name : item->name_enc;
                r.name = enc ? game_text::Decode(enc) : std::format("Item {}", item->model_id);
                rows.push_back(std::move(r));
            }
        }
        std::lock_guard lock(mutex_);
        for (Row& r : rows) {
            const auto it = prices_.find(r.model_id);
            if (it != prices_.end()) r.price = it->second;
        }
        rows_ = std::move(rows);
    }

    // One quote at a time for materials that have none yet.
    void StepPrefetch(uint64_t now)
    {
        if (pending_item_) {
            if (now - pending_at_ < kQuoteTimeoutMs) return;
            pending_item_ = 0;  // no answer: leave that model alone
        }
        if (now - pending_at_ < 150) return;
        std::vector<Row> rows;
        {
            std::lock_guard lock(mutex_);
            rows = rows_;
        }
        for (const Row& r : rows) {
            if (r.quantity < r.unit) continue;  // "x 0" in the game's list: nothing sellable, no quote needed
            if (r.price || tried_.contains(r.model_id)) continue;
            tried_.insert(r.model_id);
            pending_item_ = r.item_id;
            pending_at_ = now;
            GW::Merchant::RequestQuote(GW::Merchant::TransactionType::TraderSell, r.item_id);
            return;
        }
    }

    void StartJob(uint32_t item_id)
    {
        const GW::Item* item = GW::Items::GetItemById(item_id);
        if (!open_ || job_.active || !IsMaterial(item)) return;
        const uint32_t unit = UnitOf(item);
        const uint32_t units = std::min<uint32_t>(item->quantity, 250) / unit;
        if (!units) return;
        uint32_t expected = 0;
        {
            std::lock_guard lock(mutex_);
            const auto it = prices_.find(item->model_id);
            if (it != prices_.end()) expected = it->second;
            job_ = {};
            job_.active = true;
            job_.item_id = item_id;
            job_.model_id = item->model_id;
            job_.unit = unit;
            job_.expected = expected;
            job_.total = units;
        }
        RequestJobQuote(GetTickCount64());
    }

    void RequestJobQuote(uint64_t now)
    {
        job_.phase = Job::Phase::Quoting;
        job_.since = now;
        if (!GW::Merchant::RequestQuote(GW::Merchant::TransactionType::TraderSell, job_.item_id)) Abort(TR("The game refused the quote"));
    }

    void StepJob(uint64_t now)
    {
        const GW::Item* item = GW::Items::GetItemById(job_.item_id);
        if (job_.phase == Job::Phase::Selling) {
            // Sold: the stack got smaller (or is gone).
            const uint32_t qty = item && item->bag ? item->quantity : 0;
            if (qty < job_.qty_before) {
                std::lock_guard lock(mutex_);
                ++job_.done;
                job_.gold += job_gold_pending_;
                job_.phase = Job::Phase::Idle;
            }
            else if (now - job_.since > kSellTimeoutMs) {
                Abort(TR("The trader did not answer: selling stopped"));
                return;
            }
        }
        if (job_.phase == Job::Phase::Quoting && now - job_.since > kQuoteTimeoutMs) {
            Abort(TR("The trader sent no quote: selling stopped"));
            return;
        }
        if (job_.phase != Job::Phase::Idle) return;
        const uint32_t qty = item && item->bag ? item->quantity : 0;
        if (job_.done >= job_.total || qty < job_.unit) {
            sdk::Toast(sdk::LogLevel::Info, TRF("Sold {} x {} for {} gold", job_.done, job_.unit, job_.gold));
            std::lock_guard lock(mutex_);
            job_ = {};
            return;
        }
        RequestJobQuote(now);
    }

    GW::HookEntry entry_;
    std::mutex mutex_;
    bool open_ = false;
    uint32_t merchant_agent_ = 0;
    uint32_t map_ = 0;
    std::unordered_map<uint32_t, uint32_t> prices_;  // model id -> gold per unit
    std::unordered_set<uint32_t> tried_;
    uint32_t pending_item_ = 0;
    uint64_t pending_at_ = 0;
    uint64_t rows_at_ = 0;
    uint32_t job_gold_pending_ = 0;
    std::vector<Row> rows_;
    Job job_;
};

}

sdk::IModule* CreateMatSell()
{
    return new MatSell();
}

}
