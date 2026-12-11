// Port of GWToolbox++ DailyQuestsWindow (MIT): Zaishen Mission/Bounty/Combat/Vanquish,
// Wanted by the Shining Blade, Vanguard, Nicholas Sandford and the Traveller, weekly bonuses.
// Chat: /zm /zb /zc /zv /wanted /vanguard /nicholas /weekly [tomorrow].
#include "BuiltinModules.h"
#include "DailyQuestsData.h"
#include "DailyRotation.h"
#include "TravelApi.h"
#include "game/GameText.h"
#include "game/Http.h"

#include <gwr/TextUtil.h>
#include <gwr/sdk/ModuleBase.h>
#include <gwr/ui/Theme.h>
#include <gwr/ui/Widgets.h>

#include <GWCA/Managers/ChatMgr.h>

#include <imgui.h>
#include <shellapi.h>

#include <ctime>
#include <format>
#include <iterator>
#include <string>
#include <gwr/I18n.h>

namespace gwr::core {

inline namespace dailyquests_impl {

using namespace gwr::daily;

static_assert(std::size(kZaishenBounty) == 66 && std::size(kZaishenMission) == 69 && std::size(kZaishenCombat) == 28 &&
              std::size(kZaishenVanquish) == 136 && std::size(kNicholasSandford) == 52 && std::size(kNicholasTraveller) == 137 &&
              std::size(kWeeklyPvE) == 9 && std::size(kWeeklyPvP) == 6);

std::string Name(const Entry& e)
{
    if (e.name && *e.name) {
        if (static_cast<unsigned>(e.name[0]) >= 0x100) {
            const auto& decoded = game_text::Decode(e.name);
            return decoded.empty() || decoded == " " ? std::string("...") : decoded;
        }
        return text::Narrow(e.name);
    }
    const auto& map = game_text::MapName(static_cast<uint32_t>(e.map));
    return map.empty() ? std::string("...") : map;
}

std::string MapOf(const Entry& e)
{
    if (e.map == GW::Constants::MapID::None) return {};
    return game_text::MapName(static_cast<uint32_t>(e.map));
}

struct Column {
    const char* title;
    const char* command;
    std::time_t epoch;
    std::time_t period;
};

struct DailyQuestsSettings {
    int days = 7;
    bool show_mission = true, show_bounty = true, show_combat = true, show_vanquish = true;
    bool show_wanted = false, show_vanguard = false, show_sandford = false;
};

std::string Daily(int column, std::time_t t)
{
    switch (column) {
    case 0: return Name(kZaishenMission[Index(t, kZaishenMissionEpoch, kDay, std::size(kZaishenMission))]);
    case 1: return Name(kZaishenBounty[Index(t, kZaishenBountyEpoch, kDay, std::size(kZaishenBounty))]);
    case 2: return Name(kZaishenCombat[Index(t, kZaishenCombatEpoch, kDay, std::size(kZaishenCombat))]);
    case 3: return Name(kZaishenVanquish[Index(t, kZaishenVanquishEpoch, kDay, std::size(kZaishenVanquish))]);
    case 4: return kWanted[Index(t, kWantedEpoch, kDay, kWanted.size())];
    case 5: return kVanguard[Index(t, kVanguardEpoch, kDay, kVanguard.size())];
    case 6: return Name(kNicholasSandford[Index(t, kSandfordEpoch, kDay, std::size(kNicholasSandford))]);
    default: return {};
    }
}

std::string Nicholas(std::time_t t)
{
    const auto& e = kNicholasTraveller[Index(t, kNicholasEpoch, kWeek, std::size(kNicholasTraveller))];
    return std::format("{} {} in {}", e.quantity, Name(e), MapOf(e));
}

std::string WeeklyBonus(std::time_t t, bool pvp)
{
    return pvp ? Name(kWeeklyPvP[Index(t, kWeeklyBonusEpoch, kWeek, std::size(kWeeklyPvP))])
               : Name(kWeeklyPvE[Index(t, kWeeklyBonusEpoch, kWeek, std::size(kWeeklyPvE))]);
}

std::string Until(std::time_t next)
{
    const auto left = std::max<std::time_t>(0, next - std::time(nullptr));
    return std::format("{}h {:02}m", left / 3600, left / 60 % 60);
}

void OpenWiki(const std::string& term)
{
    const auto url = "https://wiki.guildwars.com/wiki/?search=" + http::UrlEncode(term, '_');
    ShellExecuteW(nullptr, L"open", text::Widen(url).c_str(), nullptr, nullptr, SW_SHOWNORMAL);
}

void Print(const std::string& message)
{
    GW::Chat::WriteChat(GW::Chat::CHANNEL_GWCA1, text::Widen(message).c_str(), L"GWR SAK");
}

constexpr const char* kTitles[] = {"Zaishen Mission", "Zaishen Bounty", "Zaishen Combat", "Zaishen Vanquish", "Wanted", "Vanguard", "Nicholas Sandford"};
constexpr const wchar_t* kCommands[] = {L"zm", L"zb", L"zc", L"zv", L"wanted", L"vanguard"};

class DailyQuests final : public sdk::ModuleBase<DailyQuestsSettings> {
public:
    DailyQuests() : ModuleBase("daily_quests") {}

    void __cdecl Initialize() override
    {
        for (const auto* cmd : kCommands) GW::Chat::CreateCommand(&chat_entry_, cmd, OnCommand);
        GW::Chat::CreateCommand(&chat_entry_, L"nicholas", OnCommand);
        GW::Chat::CreateCommand(&chat_entry_, L"weekly", OnCommand);
    }

    void __cdecl Terminate() override { GW::Chat::DeleteCommand(&chat_entry_); }

    void __cdecl Draw(bool* visible) override
    {
        if (!*visible) return;
        ImGui::SetNextWindowSize(ImVec2(760, 360), ImGuiCond_FirstUseEver);
        if (!ImGui::Begin(TR("Daily Quests##gwr"), visible)) {
            ImGui::End();
            return;
        }
        const auto now = std::time(nullptr);
        ImGui::Text(TR("Nicholas the Traveller: %s"), Nicholas(now).c_str());
        ImGui::SameLine();
        ImGui::TextDisabled(TR("(changes in %s)"), Until(NextRotation(now, kNicholasEpoch, kWeek)).c_str());
        ImGui::Text(TR("Weekly bonus: %s  ·  %s"), WeeklyBonus(now, false).c_str(), WeeklyBonus(now, true).c_str());
        ImGui::TextDisabled(TR("Daily quests change in %s"), Until(NextRotation(now, kZaishenMissionEpoch, kDay)).c_str());

        const bool shown[] = {settings_.show_mission, settings_.show_bounty, settings_.show_combat, settings_.show_vanquish,
                              settings_.show_wanted,  settings_.show_vanguard, settings_.show_sandford};
        int columns = 1;
        for (const bool s : shown) columns += s ? 1 : 0;
        if (ImGui::BeginTable("##daily", columns, ImGuiTableFlags_RowBg | ImGuiTableFlags_Borders | ImGuiTableFlags_ScrollY | ImGuiTableFlags_Resizable)) {
            ImGui::TableSetupScrollFreeze(0, 1);
            ImGui::TableSetupColumn(TR("Date"), ImGuiTableColumnFlags_WidthFixed, 70);
            for (int c = 0; c < 7; ++c) {
                if (shown[c]) ImGui::TableSetupColumn(kTitles[c]);
            }
            ImGui::TableHeadersRow();
            for (int d = 0; d < std::clamp(settings_.days, 1, 60); ++d) {
                const auto t = now + d * kDay;
                ImGui::TableNextRow();
                ImGui::TableNextColumn();
                std::tm tm{};
                localtime_s(&tm, &t);
                ImGui::TextUnformatted(d == 0 ? TR("Today") : std::format("{:02}.{:02}.", tm.tm_mday, tm.tm_mon + 1).c_str());
                for (int c = 0; c < 7; ++c) {
                    if (!shown[c]) continue;
                    ImGui::TableNextColumn();
                    const auto name = Daily(c, t);
                    ImGui::PushID(d * 10 + c);
                    if (ImGui::Selectable(name.c_str())) OpenWiki(c == 3 || c == 0 ? name : name);
                    if (ImGui::IsItemHovered()) ImGui::SetTooltip(TR("Click to open the wiki"));
                    ImGui::PopID();
                }
            }
            ImGui::EndTable();
        }
        ImGui::End();
    }

    void __cdecl DrawSettings() override
    {
        auto& s = settings_;
        bool c = ImGui::SliderInt(TR("Days shown"), &s.days, 1, 60);
        c |= ImGui::Checkbox(TR("Zaishen Mission"), &s.show_mission);
        c |= ImGui::Checkbox(TR("Zaishen Bounty"), &s.show_bounty);
        c |= ImGui::Checkbox(TR("Zaishen Combat"), &s.show_combat);
        c |= ImGui::Checkbox(TR("Zaishen Vanquish"), &s.show_vanquish);
        c |= ImGui::Checkbox(TR("Wanted by the Shining Blade"), &s.show_wanted);
        c |= ImGui::Checkbox(TR("Vanguard"), &s.show_vanguard);
        c |= ImGui::Checkbox(TR("Nicholas Sandford (pre-Searing)"), &s.show_sandford);
        ImGui::TextDisabled(TR("Chat: /zm /zb /zc /zv /wanted /vanguard /nicholas /weekly, add 'tomorrow', or 'travel' after /zm /zb /zc /zv."));
        if (c) RequestSave();
    }

private:
    static void __cdecl OnCommand(GW::HookStatus*, const wchar_t* cmd, int argc, const LPWSTR* argv)
    {
        const std::wstring c0 = argc > 0 ? argv[0] : (cmd ? cmd : L"");
        if (argc > 1 && (std::wstring_view(argv[1]) == L"travel" || std::wstring_view(argv[1]) == L"take")) {
            constexpr std::pair<const wchar_t*, travel_api::Zaishen> kTravel[] = {
                {L"zm", travel_api::Zaishen::Mission}, {L"zb", travel_api::Zaishen::Bounty},
                {L"zc", travel_api::Zaishen::Combat}, {L"zv", travel_api::Zaishen::Vanquish}};
            for (const auto& [name, kind] : kTravel) {
                if (c0 != name) continue;
                if (travel_api::Available()) travel_api::TravelZaishen(kind);
                else Print(TR("Turn on the Travel module to travel to Zaishen quests"));
                return;
            }
        }
        const bool tomorrow = argc > 1 && std::wstring_view(argv[1]) == L"tomorrow";
        const auto t = std::time(nullptr) + (tomorrow ? kDay : 0);
        const std::wstring c = argc > 0 ? argv[0] : (cmd ? cmd : L"");
        const char* when = tomorrow ? "Tomorrow" : "Today";
        if (c == L"nicholas") return Print(TRF("Nicholas the Traveller: {}", Nicholas(t)));
        if (c == L"weekly") return Print(TRF("Weekly bonus: {} / {}", WeeklyBonus(t, false), WeeklyBonus(t, true)));
        for (int i = 0; i < 6; ++i) {
            if (c == kCommands[i]) return Print(std::format("{}'s {}: {}", when, kTitles[i], Daily(i, t)));
        }
    }

    GW::HookEntry chat_entry_;
};

}

sdk::IModule* CreateDailyQuests()
{
    return new DailyQuests();
}

}
