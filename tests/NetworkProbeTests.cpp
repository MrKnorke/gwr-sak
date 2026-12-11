// Live checks against the public trade/market services and the wiki. Hidden: run with
//   gwr_tests.exe "[.network]"
#include <Http.h>
#include <TradeProtocol.h>
#include <WebSocket.h>
#include <WikiParse.h>

#include <catch2/catch_test_macros.hpp>

#include <Windows.h>

#include <chrono>
#include <algorithm>
#include <iostream>
#include <string>
#include <thread>
#include <vector>

namespace {
std::vector<std::string> Collect(gwr::core::WebSocket& ws, std::chrono::milliseconds duration, size_t max = 50)
{
    std::vector<std::string> out;
    const auto end = std::chrono::steady_clock::now() + duration;
    std::string m;
    while (std::chrono::steady_clock::now() < end && out.size() < max) {
        if (ws.Poll(&m)) out.push_back(m);
        else std::this_thread::sleep_for(std::chrono::milliseconds(50));
    }
    return out;
}

void WaitOpen(gwr::core::WebSocket& ws)
{
    for (int i = 0; i < 200 && ws.GetState() == gwr::core::WebSocket::State::Connecting; ++i) std::this_thread::sleep_for(std::chrono::milliseconds(50));
}
}

TEST_CASE("kamadan trade chat answers a search", "[.network]")
{
    gwr::core::WebSocket ws;
    ws.Connect(L"wss://kamadan.gwtoolbox.com");
    WaitOpen(ws);
    INFO(ws.Error());
    REQUIRE(ws.GetState() == gwr::core::WebSocket::State::Open);
    REQUIRE(ws.Send(R"({"query":"ecto"})"));
    const auto msgs = Collect(ws, std::chrono::seconds(6), 1);
    REQUIRE_FALSE(msgs.empty());
    gwr::protocol::TradeEnvelope e;
    REQUIRE_FALSE(glz::read<gwr::protocol::kOpts>(e, msgs.front()));
    CHECK(e.query == "ecto");
    REQUIRE_FALSE(e.results.empty());
    CHECK_FALSE(e.results.front().s.empty());
    CHECK(gwr::protocol::ParseTradeTime(e.results.front().t.str) > 1'600'000'000'000ULL);
    std::cout << "KAMADAN: " << e.results.size() << " results, first by " << e.results.front().s << "\n";
}

TEST_CASE("gwmarket socket.io handshake and orders", "[.network]")
{
    gwr::core::WebSocket ws;
    ws.Connect(L"wss://gwmarket.net/socket.io/?EIO=4&transport=websocket");
    WaitOpen(ws);
    INFO(ws.Error());
    REQUIRE(ws.GetState() == gwr::core::WebSocket::State::Open);
    auto msgs = Collect(ws, std::chrono::seconds(3), 1);
    REQUIRE_FALSE(msgs.empty());
    CHECK(msgs[0].starts_with("0{"));
    REQUIRE(ws.Send("40"));
    msgs = Collect(ws, std::chrono::seconds(3), 1);
    REQUIRE_FALSE(msgs.empty());
    CHECK(msgs[0].starts_with("40"));
    REQUIRE(ws.Send(R"(42["SocketStarted"])"));
    REQUIRE(ws.Send(R"(42["getAvailableOrders"])"));
    REQUIRE(ws.Send(R"(42["getItemOrders","Glob of Ectoplasm"])"));
    msgs = Collect(ws, std::chrono::seconds(6), 6);
    bool saw_available = false, saw_orders = false;
    for (const auto& m : msgs) {
        std::string event, data;
        if (!gwr::protocol::ParseSocketIoEvent(m, &event, &data)) continue;
        if (event == "GetAvailableOrders") {
            std::map<std::string, gwr::protocol::MarketAvailability> all;
            REQUIRE_FALSE(glz::read<gwr::protocol::kOpts>(all, data));
            saw_available = !all.empty();
            std::cout << "MARKET: " << all.size() << " items listed\n";
        }
        if (event == "GetItemOrders") {
            std::vector<gwr::protocol::MarketOrder> orders;
            REQUIRE_FALSE(glz::read<gwr::protocol::kOpts>(orders, data));
            saw_orders = !orders.empty() && orders.front().name == "Glob of Ectoplasm" && !orders.front().prices.empty();
            std::cout << "MARKET: " << orders.size() << " ecto orders\n";
        }
    }
    CHECK(saw_available);
    CHECK(saw_orders);
}

TEST_CASE("wiki boss page lists skills and drops", "[.network]")
{
    // Same URL form as wiki_cache::Url; the search redirects to the page.
    const auto r = gwr::core::http::Get(L"https://wiki.guildwars.com/wiki/?search=Fenrir");
    INFO(r.error);
    REQUIRE(r.ok);
    const auto page = gwr::wiki::Parse(r.body);
    for (const auto& e : page.skills_used) std::cout << "skill: " << e.name << " " << e.detail << '\n';
    for (const auto& e : page.items_dropped) std::cout << "drop:  " << e.name << " " << e.detail << '\n';
    const auto has = [](const auto& list, const char* name, const char* detail) {
        return std::ranges::any_of(list, [&](const gwr::wiki::Entry& e) { return e.name == name && e.detail == detail; });
    };
    CHECK(has(page.skills_used, "Crippling Slash", "(elite)"));
    CHECK(has(page.items_dropped, "Fenrir's Bastion", "(unique)"));
}

TEST_CASE("wiki: Fanged Iboga shows Fire and Slashing as weaknesses", "[.network]")
{
    const auto r = gwr::core::http::Get(L"https://wiki.guildwars.com/wiki/?search=Fanged_Iboga");
    INFO(r.error);
    REQUIRE(r.ok);
    const auto page = gwr::wiki::Parse(r.body);
    for (const auto& [k, v] : page.infobox) std::cout << "info: [" << k << "] = [" << v << "]\n";
    for (const auto& [k, v] : page.armor) std::cout << "armor: [" << k << "] = [" << v << "]\n";
    const auto weak = gwr::wiki::Weaknesses(page);
    for (const auto& w : weak) std::cout << "weak: " << w.damage << (w.uncertain ? "?" : "") << '\n';
    REQUIRE(weak.size() == 2);
    CHECK(weak[0].damage == "Fire");
    CHECK(weak[1].damage == "Slashing");
}
