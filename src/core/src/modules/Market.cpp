// Port of the browsing part of GWToolbox++ GWMarketWindow (MIT): items listed on
// gwmarket.net with their buy/sell orders, live over the site's socket.io connection.
// Not ported: managing your own shop.
#include "BuiltinModules.h"
#include "game/Http.h"
#include "game/TradeProtocol.h"
#include "game/WebSocket.h"

#include <gwr/TextUtil.h>
#include <gwr/sdk/ModuleBase.h>
#include <gwr/ui/Theme.h>
#include <gwr/ui/Widgets.h>

#include <glaze/glaze.hpp>
#include <imgui.h>
#include <imgui_stdlib.h>
#include <shellapi.h>

#include <algorithm>
#include <chrono>
#include <ctime>
#include <format>
#include <map>
#include <optional>
#include <gwr/I18n.h>

namespace gwr::core {

inline namespace market_impl {

using protocol::kOpts;
using Availability = protocol::MarketAvailability;
using Order = protocol::MarketOrder;

constexpr const char* kCurrency[] = {"plat", "ecto", "zkeys", "arms"};

const char* CurrencyName(int type)
{
    return type >= 0 && type < 4 ? kCurrency[type] : "?";
}

struct MarketSettings {
    std::vector<std::string> favorites;
};

struct Listed {
    std::string name;
    Availability a;
};

class Market final : public sdk::ModuleBase<MarketSettings> {
public:
    Market() : ModuleBase("market") {}

    void __cdecl Terminate() override { ws_.Close(); }

    void __cdecl Update(float) override
    {
        const auto now = std::chrono::steady_clock::now();
        const auto state = ws_.GetState();
        if (visible_ && (state == WebSocket::State::Closed || state == WebSocket::State::Failed) && now >= next_connect_) {
            next_connect_ = now + std::chrono::seconds(30);
            ready_ = false;
            ws_.Connect(L"wss://gwmarket.net/socket.io/?EIO=4&transport=websocket");
        }
        if (!visible_ && state == WebSocket::State::Open) ws_.Close();
        std::string msg;
        while (ws_.Poll(&msg)) Handle(msg);
    }

    void __cdecl Draw(bool* visible) override
    {
        visible_ = *visible;
        if (!*visible) return;
        ImGui::SetNextWindowSize(ImVec2(760, 460), ImGuiCond_FirstUseEver);
        if (!ImGui::Begin(TR("Market##gwr"), visible)) {
            ImGui::End();
            return;
        }
        const auto state = ws_.GetState();
        ui::StatusDot(ready_ ? ui::color::Success : state == WebSocket::State::Failed ? ui::color::Error : ui::color::Warning,
                      ready_ ? TR("gwmarket.net connected") : state == WebSocket::State::Failed ? ws_.Error().c_str() : TR("connecting to gwmarket.net..."));
        ImGui::SameLine();
        if (ImGui::SmallButton(TR("Website"))) Open("https://gwmarket.net");

        ImGui::BeginChild("##items", ImVec2(260, 0), ImGuiChildFlags_Borders);
        ImGui::SetNextItemWidth(-FLT_MIN);
        ImGui::InputTextWithHint("##filter", TR("Filter items"), &filter_);
        for (const auto& item : listed_) {
            if (!filter_.empty() && text::ToLowerAscii(item.name).find(text::ToLowerAscii(filter_)) == std::string::npos) continue;
            const bool fav = std::ranges::find(settings_.favorites, item.name) != settings_.favorites.end();
            const auto label = std::format("{}{}  ({} / {})##{}", fav ? "* " : "", item.name, item.a.sellWeek, item.a.buyWeek, item.name);
            if (ImGui::Selectable(label.c_str(), item.name == current_)) Request(item.name);
            if (ImGui::BeginPopupContextItem()) {
                if (ImGui::MenuItem(fav ? TR("Remove favourite") : TR("Add favourite"))) {
                    if (fav) std::erase(settings_.favorites, item.name);
                    else settings_.favorites.push_back(item.name);
                    SortListed();
                    RequestSave();
                }
                ImGui::EndPopup();
            }
        }
        ImGui::EndChild();
        ImGui::SameLine();
        ImGui::BeginChild("##orders");
        if (current_.empty()) {
            ui::TextSecondary(TR("Pick an item on the left. Numbers are sell / buy orders this week. Right click to mark favourites."));
        }
        else {
            ui::Heading(current_.c_str(), ui::kFontSizeTitle);
            ImGui::SameLine();
            if (ImGui::SmallButton(TR("Open on gwmarket.net"))) Open("https://gwmarket.net/item/" + http::UrlEncode(current_, ' '));
            if (orders_.empty()) ui::TextSecondary(TR("No orders received yet."));
            if (ImGui::BeginTable("##o", 5, ImGuiTableFlags_RowBg | ImGuiTableFlags_ScrollY | ImGuiTableFlags_SizingStretchProp | ImGuiTableFlags_Sortable)) {
                ImGui::TableSetupColumn(TR("Type"), ImGuiTableColumnFlags_WidthFixed, 40);
                ImGui::TableSetupColumn(TR("Qty"), ImGuiTableColumnFlags_WidthFixed, 45);
                ImGui::TableSetupColumn(TR("Price"));
                ImGui::TableSetupColumn(TR("Player"));
                ImGui::TableSetupColumn(TR("Updated"), ImGuiTableColumnFlags_WidthFixed, 80);
                ImGui::TableSetupScrollFreeze(0, 1);
                ImGui::TableHeadersRow();
                const auto now = std::time(nullptr);
                for (const auto& o : orders_) {
                    ImGui::TableNextRow();
                    ImGui::TableNextColumn();
                    ImGui::TextColored(ui::ToVec4(o.orderType == 0 ? ui::color::Success : ui::color::Info), "%s", o.orderType == 0 ? TR("WTS") : TR("WTB"));
                    ImGui::TableNextColumn();
                    ImGui::Text("%d", o.quantity);
                    ImGui::TableNextColumn();
                    std::string price;
                    for (const auto& p : o.prices) {
                        if (!price.empty()) price += " or ";
                        price += std::format("{:g} {}", p.price, CurrencyName(p.type));
                        if (p.unit && o.quantity > 1) price += TRF(" ({:.3g} each)", *p.unit);
                    }
                    ImGui::TextWrapped("%s", price.c_str());
                    if (!o.description.empty() && ImGui::IsItemHovered()) ImGui::SetTooltip("%s", o.description.c_str());
                    ImGui::TableNextColumn();
                    if (ImGui::Selectable(o.player.c_str())) ImGui::SetClipboardText(o.player.c_str());
                    ImGui::TableNextColumn();
                    const auto age = o.lastRefresh ? now - static_cast<std::time_t>(o.lastRefresh / 1000) : 0;
                    ImGui::TextDisabled("%s", age < 3600 ? TRF("{} min", age / 60).c_str() : age < 86400 ? std::format("{} h", age / 3600).c_str()
                                                                                                    : std::format("{} d", age / 86400).c_str());
                }
                ImGui::EndTable();
            }
        }
        ImGui::EndChild();
        ImGui::End();
    }

    void __cdecl DrawSettings() override
    {
        ImGui::Text(TR("%zu favourites, %zu items listed."), settings_.favorites.size(), listed_.size());
        ImGui::TextDisabled(TR("Data comes live from gwmarket.net while the window is open."));
    }

private:
    static void Open(const std::string& url) { ShellExecuteW(nullptr, L"open", text::Widen(url).c_str(), nullptr, nullptr, SW_SHOWNORMAL); }

    void Request(const std::string& name)
    {
        current_ = name;
        orders_.clear();
        if (ready_) ws_.Send("42" + glz::write_json(std::vector<std::string>{"getItemOrders", name}).value_or(""));
    }

    void SortListed()
    {
        const auto& fav = settings_.favorites;
        std::ranges::sort(listed_, [&](const Listed& a, const Listed& b) {
            const bool fa = std::ranges::find(fav, a.name) != fav.end();
            const bool fb = std::ranges::find(fav, b.name) != fav.end();
            if (fa != fb) return fa;
            const int ta = a.a.sellWeek + a.a.buyWeek, tb = b.a.sellWeek + b.a.buyWeek;
            return ta != tb ? ta > tb : a.name < b.name;
        });
    }

    void Handle(const std::string& msg)
    {
        if (msg.empty()) return;
        if (msg[0] == '0') {
            ws_.Send("40");
            return;
        }
        if (msg == "2") {
            ws_.Send("3");
            return;
        }
        if (msg.starts_with("40")) {
            ready_ = true;
            ws_.Send(R"(42["SocketStarted"])");
            ws_.Send(R"(42["getAvailableOrders"])");
            if (!current_.empty()) Request(current_);
            return;
        }
        std::string event, data;
        if (!protocol::ParseSocketIoEvent(msg, &event, &data)) return;
        if (event == "GetAvailableOrders") {
            std::map<std::string, Availability> all;
            if (glz::read<kOpts>(all, data)) return;
            listed_.clear();
            for (auto& [name, a] : all) listed_.push_back({name, a});
            SortListed();
        }
        else if (event == "GetItemOrders") {
            std::vector<Order> orders;
            if (glz::read<kOpts>(orders, data)) return;
            if (!orders.empty() && orders.front().name != current_) return;
            std::ranges::sort(orders, [](const Order& a, const Order& b) { return a.lastRefresh > b.lastRefresh; });
            orders_ = std::move(orders);
        }
    }

    WebSocket ws_;
    bool ready_ = false;
    bool visible_ = false;
    std::chrono::steady_clock::time_point next_connect_{};
    std::vector<Listed> listed_;
    std::vector<Order> orders_;
    std::string current_;
    std::string filter_;
};

}

sdk::IModule* CreateMarket()
{
    return new Market();
}

}
