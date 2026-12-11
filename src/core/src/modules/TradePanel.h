// Port of GWToolbox++ TradeWindow (MIT): live Kamadan (or Ascalon) trade chat from
// kamadan.gwtoolbox.com, searchable, with alerts for your keywords. /trade <text> searches.
// A part of the SocialNetwork module (no module of its own): shown as a view of its window, like the Dungeon Finder.
#pragma once

#include "game/TradeProtocol.h"
#include "game/WebSocket.h"

#include <gwr/I18n.h>
#include <gwr/TextUtil.h>
#include <gwr/ui/Theme.h>
#include <gwr/ui/Widgets.h>

#include <GWCA/Managers/ChatMgr.h>

#include <glaze/glaze.hpp>
#include <imgui.h>
#include <imgui_stdlib.h>
#include <shellapi.h>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <ctime>
#include <deque>
#include <functional>
#include <sstream>
#include <string>
#include <vector>

namespace gwr::core {

inline namespace trade_impl {

struct TradeMessage {
    std::time_t time;
    std::string sender;
    std::string text;
};

struct TradeSettings {
    bool ascalon = false;
    bool alerts = false;
    std::string alert_words = "wts ecto, wtb";
    int max_messages = 300;
};

inline std::vector<std::string> TradeWords(const std::string& text)
{
    std::vector<std::string> out;
    std::stringstream ss(text);
    std::string w;
    while (std::getline(ss, w, ',')) {
        w = text::ToLowerAscii(text::Trim(w));
        if (!w.empty()) out.push_back(w);
    }
    return out;
}

inline bool TradeMatchesAll(const std::string& text, const std::string& query)
{
    const auto lower = text::ToLowerAscii(text);
    std::stringstream ss(text::ToLowerAscii(query));
    std::string w;
    while (ss >> w) {
        if (lower.find(w) == std::string::npos) return false;
    }
    return true;
}

class TradePanel {
public:
    // `settings` lives in the owner (saved with it); `save` asks the owner to save them.
    TradePanel(TradeSettings& settings, std::function<void()> save) : settings_(settings), save_(std::move(save)) {}

    void Initialize()
    {
        self_ = this;
        GW::Chat::CreateCommand(&chat_entry_, L"trade", [](GW::HookStatus*, const wchar_t*, int argc, const LPWSTR* argv) {
            std::wstring q;
            for (int i = 1; i < argc; ++i) q += (q.empty() ? L"" : L" ") + std::wstring(argv[i]);
            if (self_) self_->Search(text::Narrow(q), true);
        });
    }

    void Terminate()
    {
        GW::Chat::DeleteCommand(&chat_entry_);
        ws_.Close();
        self_ = nullptr;
    }

    // Whether the trade view is on screen (render thread); keeps the connection up while it is.
    void SetShown(bool shown) { shown_ = shown; }

    void Update()
    {
        const bool want = shown_ || settings_.alerts || !pending_query_.empty();
        const auto now = std::chrono::steady_clock::now();
        const auto state = ws_.GetState();
        if (want && (state == WebSocket::State::Closed || state == WebSocket::State::Failed) && now >= next_connect_) {
            next_connect_ = now + std::chrono::seconds(30);
            ws_.Connect(settings_.ascalon ? L"wss://ascalon.gwtoolbox.com" : L"wss://kamadan.gwtoolbox.com");
            sent_query_ = false;
        }
        if (!want && state == WebSocket::State::Open) ws_.Close();
        if (state != WebSocket::State::Open) return;
        if (!sent_query_ && !pending_query_.empty()) {
            ws_.Send(glz::write_json(protocol::TradeSearch{pending_query_}).value_or(""));
            sent_query_ = true;
        }
        std::string raw;
        while (ws_.Poll(&raw)) Handle(raw);
    }

    // Render thread, into the current window or child (the SocialNetwork trade view).
    void DrawBody(float scale)
    {
        const auto state = ws_.GetState();
        const ImU32 dot = state == WebSocket::State::Open ? ui::color::Success : state == WebSocket::State::Connecting ? ui::color::Warning : ui::color::Error;
        ui::StatusDot(dot, settings_.ascalon ? TR("Ascalon trade chat") : TR("Kamadan trade chat"));
        if (state == WebSocket::State::Failed) {
            ImGui::SameLine();
            ImGui::TextDisabled(TR("(%s, retrying)"), ws_.Error().c_str());
        }
        const ImGuiStyle& style = ImGui::GetStyle();
        const float buttons = ImGui::CalcTextSize(TR("Search")).x + ImGui::CalcTextSize(TR("Live")).x + style.FramePadding.x * 4 + style.ItemSpacing.x * 2;
        ImGui::SetNextItemWidth(std::max(80 * scale, ImGui::GetContentRegionAvail().x - buttons));
        if (ImGui::InputTextWithHint("##q", TR("Search trade chat, Enter to search"), &search_, ImGuiInputTextFlags_EnterReturnsTrue)) Search(search_, false);
        ImGui::SameLine();
        if (ImGui::Button(TR("Search"))) Search(search_, false);
        ImGui::SameLine();
        if (ImGui::Button(TR("Live"))) {
            search_.clear();
            active_query_.clear();
            messages_.clear();
        }
        if (!active_query_.empty()) ImGui::TextDisabled(TR("Results for \"%s\" (live messages that match are added)"), active_query_.c_str());

        if (ImGui::BeginTable("##msgs", 3, ImGuiTableFlags_RowBg | ImGuiTableFlags_ScrollY | ImGuiTableFlags_SizingStretchProp | ImGuiTableFlags_Resizable)) {
            ImGui::TableSetupColumn(TR("Time"), ImGuiTableColumnFlags_WidthFixed, 44 * scale);
            ImGui::TableSetupColumn(TR("Player"), ImGuiTableColumnFlags_WidthFixed, 120 * scale);
            ImGui::TableSetupColumn(TR("Message"));
            ImGui::TableSetupScrollFreeze(0, 1);
            ImGui::TableHeadersRow();
            for (size_t i = 0; i < messages_.size(); ++i) {
                const auto& m = messages_[i];
                ImGui::PushID(static_cast<int>(i));
                ImGui::TableNextRow();
                ImGui::TableNextColumn();
                std::tm tm{};
                localtime_s(&tm, &m.time);
                ImGui::TextDisabled("%02d:%02d", tm.tm_hour, tm.tm_min);
                ImGui::TableNextColumn();
                if (ImGui::Selectable(m.sender.c_str())) ImGui::SetClipboardText(m.sender.c_str());
                if (ImGui::IsItemHovered()) ImGui::SetTooltip(TR("Click to copy the name (for /w)"));
                ImGui::TableNextColumn();
                ImGui::TextWrapped("%s", m.text.c_str());
                ImGui::PopID();
            }
            ImGui::EndTable();
        }
    }

    void DrawSettings()
    {
        bool c = false;
        int server = settings_.ascalon ? 1 : 0;
        if (ImGui::RadioButton(TR("Kamadan"), &server, 0) || ImGui::RadioButton(TR("Ascalon (pre-Searing)"), &server, 1)) {
            settings_.ascalon = server == 1;
            ws_.Close();
            messages_.clear();
            c = true;
        }
        c |= ui::CheckboxHelp(TR("Alerts in your chat"), &settings_.alerts, TR("Writes matching trade messages into your game chat, even when the window is closed."));
        c |= ImGui::InputTextWithHint(TR("Alert words"), TR("comma separated, e.g. wts ecto, wtb tome"), &settings_.alert_words);
        c |= ImGui::SliderInt(TR("Messages kept"), &settings_.max_messages, 50, 1000);
        if (ImGui::SmallButton(TR("Open kamadan.gwtoolbox.com"))) ShellExecuteW(nullptr, L"open", L"https://kamadan.gwtoolbox.com", nullptr, nullptr, SW_SHOWNORMAL);
        ImGui::TextDisabled(TR("/trade <text> searches and prints the newest matches in your chat."));
        if (c && save_) save_();
    }

    void Search(const std::string& query, bool print)
    {
        pending_query_ = std::string(text::Trim(query));
        active_query_ = pending_query_;
        print_results_ = print;
        sent_query_ = false;
        if (pending_query_.empty()) messages_.clear();
    }

private:
    void Handle(const std::string& raw)
    {
        protocol::TradeEnvelope e;
        if (glz::read<protocol::kOpts>(e, raw)) return;
        if (!e.query.empty()) {
            if (e.query != pending_query_) return;
            pending_query_.clear();
            messages_.clear();
            for (const auto& r : e.results) Add({static_cast<std::time_t>(protocol::ParseTradeTime(r.t.str) / 1000), r.s, r.m}, false);
            std::ranges::reverse(messages_);
            if (print_results_) {
                if (e.results.empty()) Chat(TR("No trade results for ") + e.query, "");
                for (size_t i = 0; i < e.results.size() && i < 10; ++i) Chat(e.results[i].m, e.results[i].s);
                print_results_ = false;
            }
            return;
        }
        if (e.s.empty() || e.m.empty()) return;
        const TradeMessage m{static_cast<std::time_t>(protocol::ParseTradeTime(e.t.str) / 1000), e.s, e.m};
        if (active_query_.empty() || TradeMatchesAll(m.text, active_query_)) Add(m, true);
        if (settings_.alerts) {
            const auto lower = text::ToLowerAscii(m.text);
            for (const auto& w : TradeWords(settings_.alert_words)) {
                if (TradeMatchesAll(lower, w)) {
                    Chat(m.text, m.sender);
                    break;
                }
            }
        }
    }

    void Add(TradeMessage m, bool front)
    {
        if (front) messages_.push_front(std::move(m));
        else messages_.push_back(std::move(m));
        while (messages_.size() > static_cast<size_t>(std::max(50, settings_.max_messages))) messages_.pop_back();
    }

    static void Chat(const std::string& text, const std::string& sender)
    {
        const auto t = text::Widen(text);
        GW::Chat::WriteChat(GW::Chat::CHANNEL_TRADE, t.c_str(), sender.empty() ? L"GWR SAK" : text::Widen(sender).c_str());
    }

    static inline TradePanel* self_ = nullptr;

    TradeSettings& settings_;
    std::function<void()> save_;
    GW::HookEntry chat_entry_;
    WebSocket ws_;
    std::deque<TradeMessage> messages_;
    std::string search_;
    std::string pending_query_;
    std::string active_query_;
    bool sent_query_ = false;
    bool print_results_ = false;
    std::atomic<bool> shown_{false};
    std::chrono::steady_clock::time_point next_connect_{};
};

}  // namespace trade_impl

}  // namespace gwr::core
