// Port of GWToolbox++ DailyQuestsWindow (MIT): Zaishen Mission/Bounty/Combat/Vanquish,
// Wanted by the Shining Blade, Vanguard, Nicholas Sandford and the Traveller, weekly bonuses.
// Chat: /zm /zb /zc /zv /wanted /vanguard /nicholas /weekly [tomorrow].
#include "BuiltinModules.h"
#include "DailyQuestsData.h"
#include "DailyRotation.h"
#include "TravelApi.h"
#include "game/GameText.h"
#include "game/Http.h"
#include "game/WikiCache.h"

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

// The English name of an entry, which is also its wiki page.
std::string WikiName(const Entry& e)
{
    if (e.name && *e.name && static_cast<unsigned>(e.name[0]) < 0x100) return text::Narrow(e.name);
    if (e.name && *e.name) return Name(e);
    return game_text::MapName(static_cast<uint32_t>(e.map), game_text::kEnglish);
}

std::string DailyWiki(int column, std::time_t t)
{
    switch (column) {
    case 0: return WikiName(kZaishenMission[Index(t, kZaishenMissionEpoch, kDay, std::size(kZaishenMission))]);
    case 1: return WikiName(kZaishenBounty[Index(t, kZaishenBountyEpoch, kDay, std::size(kZaishenBounty))]);
    case 2: return WikiName(kZaishenCombat[Index(t, kZaishenCombatEpoch, kDay, std::size(kZaishenCombat))]);
    case 3: return WikiName(kZaishenVanquish[Index(t, kZaishenVanquishEpoch, kDay, std::size(kZaishenVanquish))]);
    case 6: return WikiName(kNicholasSandford[Index(t, kSandfordEpoch, kDay, std::size(kNicholasSandford))]);
    default: return Daily(column, t);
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
        g_instance = this;
        for (const auto* cmd : kCommands) GW::Chat::CreateCommand(&chat_entry_, cmd, OnCommand);
        GW::Chat::CreateCommand(&chat_entry_, L"nicholas", OnCommand);
        GW::Chat::CreateCommand(&chat_entry_, L"weekly", OnCommand);
    }

    void __cdecl Terminate() override
    {
        wiki_cache::Shared().Join();
        g_instance = nullptr;
        GW::Chat::DeleteCommand(&chat_entry_);
    }

    static inline DailyQuests* g_instance = nullptr;

    void __cdecl Draw(bool* visible) override
    {
        if (!*visible) return;
        ImGui::SetNextWindowSize(ImVec2(760, 360), ImGuiCond_FirstUseEver);
        if (!ImGui::Begin(TR("Daily Quests##gwr"), visible)) {
            ImGui::End();
            return;
        }
        DrawContent();
        ImGui::End();
    }

    // with_wiki false: the table only; the selected page is drawn elsewhere (DrawWikiPane).
    void DrawContent(bool with_wiki = true)
    {
        const auto now = std::time(nullptr);
        ImGui::Text(TR("Nicholas the Traveller: %s"), Nicholas(now).c_str());
        ImGui::SameLine();
        ImGui::TextDisabled(TR("(changes in %s)"), Until(NextRotation(now, kNicholasEpoch, kWeek)).c_str());
        ImGui::Text(TR("Weekly bonus: %s  ·  %s"), WeeklyBonus(now, false).c_str(), WeeklyBonus(now, true).c_str());
        ImGui::TextDisabled(TR("Daily quests change in %s"), Until(NextRotation(now, kZaishenMissionEpoch, kDay)).c_str());

        const bool wiki_open = with_wiki && !selected_.empty();
        const float avail = ImGui::GetContentRegionAvail().x;
        if (!ImGui::BeginChild("##dailyleft", ImVec2(wiki_open ? avail * 0.55f : 0.0f, 0.0f))) {
            ImGui::EndChild();
            return;
        }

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
                    const bool picked = selected_col_ == c && selected_day_ == d;
                    if (ImGui::Selectable(name.c_str(), picked, ImGuiSelectableFlags_AllowDoubleClick)) {
                        selected_ = DailyWiki(c, t);
                        selected_col_ = c;
                        selected_day_ = d;
                        if (ImGui::IsMouseDoubleClicked(0) && c <= 3 && d == 0) {
                            if (travel_api::Available()) travel_api::TravelZaishen(static_cast<travel_api::Zaishen>(c));
                            else Print(TR("Turn on the Travel module to travel to Zaishen quests"));
                        }
                    }
                    if (ImGui::IsItemHovered()) ImGui::SetTooltip(c <= 3 && d == 0 ? TR("Click for the wiki, double click to travel") : TR("Click for the wiki"));
                    ImGui::PopID();
                }
            }
            ImGui::EndTable();
        }
        ImGui::EndChild();
        if (wiki_open) {
            ImGui::SameLine();
            if (ImGui::BeginChild("##dailyright", ImVec2(0, 0), ImGuiChildFlags_Borders)) DrawWiki();
            ImGui::EndChild();
        }
    }

    // The Vanguard quest Lieutenant Langmar offers on a day, as its wiki page name.
    static std::string VanguardQuest(std::time_t t)
    {
        const std::string& who = kVanguard[Index(t, kVanguardEpoch, kDay, kVanguard.size())];
        static constexpr std::pair<const char*, const char*> kQuests[] = {
            {"Bandits", "Vanguard Annihilation: Bandits"},
            {"Utini Wupwup", "Vanguard Bounty: Utini Wupwup"},
            {"Ascalonian Noble", "Vanguard Rescue: Save the Ascalonian Noble"},
            {"Undead", "Vanguard Annihilation: Undead"},
            {"Blazefiend Griefblade", "Vanguard Bounty: Blazefiend Griefblade"},
            {"Farmer Hamnet", "Vanguard Rescue: Farmer Hamnet"},
            {"Charr", "Vanguard Annihilation: Charr"},
            {"Countess Nadya", "Vanguard Bounty: Countess Nadya"},
            {"Footman Tate", "Vanguard Rescue: Footman Tate"},
        };
        for (const auto& [key, quest] : kQuests) {
            if (who == key) return quest;
        }
        return who;
    }

    // Pre-Searing: Lieutenant Langmar's Vanguard quest per day (plus Nicholas Sandford's item).
    void DrawPreSearing()
    {
        const auto now = std::time(nullptr);
        ImGui::TextDisabled(TR("Daily quests change in %s"), Until(NextRotation(now, kVanguardEpoch, kDay)).c_str());
        constexpr ImGuiTableFlags flags = ImGuiTableFlags_RowBg | ImGuiTableFlags_Borders | ImGuiTableFlags_Resizable | ImGuiTableFlags_SizingStretchProp;
        if (!ImGui::BeginTable("##predaily", 3, flags)) return;
        ImGui::TableSetupColumn(TR("Date"), ImGuiTableColumnFlags_WidthFixed, 70);
        ImGui::TableSetupColumn(TR("Vanguard"), ImGuiTableColumnFlags_WidthStretch, 3.0f);
        ImGui::TableSetupColumn("Nicholas Sandford", ImGuiTableColumnFlags_WidthStretch, 2.0f);
        ImGui::TableHeadersRow();
        for (int d = 0; d < std::clamp(settings_.days, 7, 30); ++d) {
            const auto t = now + d * kDay;
            ImGui::TableNextRow();
            ImGui::TableNextColumn();
            std::tm tm{};
            localtime_s(&tm, &t);
            ImGui::TextUnformatted(d == 0 ? TR("Today") : std::format("{:02}.{:02}.", tm.tm_mday, tm.tm_mon + 1).c_str());
            ImGui::TableNextColumn();
            ImGui::PushID(d);
            const auto quest = VanguardQuest(t);
            ImGui::TextUnformatted(quest.c_str());
            ImGui::SameLine();
            if (ui::WikiButton()) wiki_cache::Open(quest);
            if (ImGui::IsItemHovered()) ImGui::SetTooltip("%s", TR("Open the wiki page"));
            ImGui::PopID();
            ImGui::TableNextColumn();
            ImGui::TextUnformatted(Name(kNicholasSandford[Index(t, kSandfordEpoch, kDay, std::size(kNicholasSandford))]).c_str());
        }
        ImGui::EndTable();
    }

    void DrawWikiPane()
    {
        if (selected_.empty()) ImGui::TextDisabled("%s", TR("Click a daily quest to read its wiki walkthrough here."));
        else DrawWiki();
    }

    void DrawWiki()
    {
        ImGui::TextColored(ImGui::ColorConvertU32ToFloat4(ui::color::Accent), "%s", selected_.c_str());
        ImGui::SameLine();
        if (ImGui::SmallButton("x")) selected_.clear();
        const auto& lookup = wiki_cache::Shared().Get(selected_);
        if (lookup.state == wiki_cache::State::Loading) return ImGui::TextDisabled("%s", TR("Loading the walkthrough from the wiki...")), void();
        if (lookup.state == wiki_cache::State::Failed || lookup.page.walkthrough.empty()) {
            ImGui::TextDisabled("%s", lookup.state == wiki_cache::State::Failed ? TR("The walkthrough could not be loaded.")
                                                                               : TR("The wiki page has no walkthrough."));
            if (ui::WikiButton()) wiki_cache::Open(selected_);
            return;
        }
        const float indent = ImGui::GetStyle().IndentSpacing;
        ImGui::PushTextWrapPos(0.0f);
        for (const auto& b : lookup.page.walkthrough) {
            using Kind = wiki::TextBlock::Kind;
            if (b.kind == Kind::Heading) {
                ImGui::TextColored(ImGui::ColorConvertU32ToFloat4(b.level <= 3 ? ui::color::Accent : ui::color::TextSecondary), "%s", b.text.c_str());
                continue;
            }
            const float x = indent * static_cast<float>(b.level + (b.kind == Kind::Bullet ? 1 : 0));
            if (x > 0) ImGui::Indent(x);
            if (b.kind == Kind::Bullet) {
                ImGui::Bullet();
                ImGui::SameLine();
            }
            ImGui::TextUnformatted(b.text.c_str());
            if (x > 0) ImGui::Unindent(x);
        }
        ImGui::PopTextWrapPos();
        if (ui::WikiButton()) wiki_cache::Open(selected_);
    }

    std::string selected_;
    int selected_col_ = -1, selected_day_ = -1;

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

void DrawPreSearingDailies()
{
    if (DailyQuests::g_instance) DailyQuests::g_instance->DrawPreSearing();
    else ImGui::TextDisabled(TR("Turn on the Daily Quests module to see the dailies here."));
}

void DrawDailyQuestsWiki()
{
    if (DailyQuests::g_instance) DailyQuests::g_instance->DrawWikiPane();
}

void DrawDailyQuestsContent(bool with_wiki)
{
    if (DailyQuests::g_instance) DailyQuests::g_instance->DrawContent(with_wiki);
    else ImGui::TextDisabled(TR("Turn on the Daily Quests module to see the dailies here."));
}

sdk::IModule* CreateDailyQuests()
{
    return new DailyQuests();
}

}
