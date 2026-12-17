// Dungeon Finder, a part of the SocialNetwork window: a list of dungeons and today's Zaishen quests. A click travels to the outpost
// groups meet in for it and, once there, posts an English "looking for group" line to the local
// (all) chat of that district and to alliance chat.
#include "DungeonPanel.h"
#include "DungeonData.h"
#include "DungeonFinderLogic.h"
#include "Outposts.h"

#include <DailyQuestsData.h>
#include <DailyRotation.h>
#include <GameText.h>

#include <gwr/TextUtil.h>
#include <gwr/sdk/ModuleBase.h>
#include <gwr/ui/Theme.h>
#include <gwr/ui/Widgets.h>

#include <GWCA/Constants/Constants.h>
#include <GWCA/Managers/ChatMgr.h>
#include <GWCA/Managers/MapMgr.h>
#include <GWCA/Managers/PartyMgr.h>
#include <GWCA/Context/PartyContext.h>
#include <GWCA/GameEntities/Party.h>

#include <imgui.h>
#include <imgui_stdlib.h>
#include <windows.h>

#include <algorithm>
#include <array>
#include <cwctype>
#include <chrono>
#include <ctime>
#include <deque>
#include <format>
#include <functional>
#include <iterator>
#include <mutex>
#include <optional>
#include <string>
#include <vector>
#include <gwr/I18n.h>

namespace gwr::dungeonfinder {

inline namespace dungeonfinder_impl {

using MapID = GW::Constants::MapID;
using District = GW::Constants::District;
using Clock = std::chrono::steady_clock;
namespace game_text = core::game_text;

struct DistrictDef {
    const char* label;
    District district;
    int number;
};

constexpr std::array kDistricts = {
    DistrictDef{"Current district", District::Current, 0},
    DistrictDef{"International", District::International, 0},
    DistrictDef{"American", District::American, 0},
    DistrictDef{"Europe English", District::EuropeEnglish, 0},
    DistrictDef{"Europe French", District::EuropeFrench, 0},
    DistrictDef{"Europe German", District::EuropeGerman, 0},
    DistrictDef{"Europe Italian", District::EuropeItalian, 0},
    DistrictDef{"Europe Spanish", District::EuropeSpanish, 0},
    DistrictDef{"Europe Polish", District::EuropePolish, 0},
    DistrictDef{"Europe Russian", District::EuropeRussian, 0},
    DistrictDef{"Asia Korean", District::AsiaKorean, 0},
    DistrictDef{"Asia Chinese", District::AsiaChinese, 0},
    DistrictDef{"Asia Japanese", District::AsiaJapanese, 0},
};

constexpr auto kTripTimeout = std::chrono::seconds(60);
constexpr auto kTravelRetry = std::chrono::seconds(8);    // "district full" and other refusals
constexpr auto kSettle = std::chrono::milliseconds(1500);  // after arriving, before posting
constexpr auto kChatGap = std::chrono::milliseconds(1000); // keeps the game's spam filter quiet
constexpr auto kTargetRefresh = std::chrono::seconds(5);
constexpr auto kSearchRefresh = std::chrono::milliseconds(1000);

// One entry of the game's party search list, copied on the game thread.
struct PartyAd {
    uint32_t id = 0;
    uint32_t type = 0;
    bool hard_mode = false;
    uint32_t district = 0;
    uint32_t language = 0;
    uint32_t size = 0;
    uint32_t heroes = 0;
    uint32_t level = 0;
    uint32_t primary = 0;
    uint32_t secondary = 0;
    std::string leader;
    std::string message;
    bool mine = false;
};

constexpr std::array<const char*, 5> kSearchTypes = {"Hunting", "Mission", "Quest", "Trade", "Guild"};

const char* LanguageName(uint32_t language)
{
    switch (language) {
    case 0: return "EN";
    case 2: return "FR";
    case 3: return "DE";
    case 4: return "IT";
    case 5: return "ES";
    case 9: return "PL";
    case 10: return "RU";
    default: return "?";
    }
}

bool ContainsNoCase(const std::string& hay, const std::string& needle)
{
    if (needle.empty()) return true;
    return std::search(hay.begin(), hay.end(), needle.begin(), needle.end(),
                       [](char a, char b) { return std::tolower(static_cast<unsigned char>(a)) == std::tolower(static_cast<unsigned char>(b)); }) != hay.end();
}

enum class Zaishen { Mission, Bounty, Vanquish };
constexpr std::array<std::pair<Zaishen, const char*>, 3> kZaishenKinds = {{
    {Zaishen::Mission, "Mission"},
    {Zaishen::Bounty, "Bounty"},
    {Zaishen::Vanquish, "Vanquish"},
}};

// English map name; empty until the game has decoded it (a frame or two).
std::string EnglishMap(MapID id)
{
    if (id == MapID::None) return {};
    const auto& name = game_text::MapName(static_cast<uint32_t>(id), game_text::kEnglish);
    return name == " " ? std::string{} : name;
}

std::string EnglishText(const wchar_t* text)
{
    if (!text || !*text) return {};
    if (static_cast<unsigned>(text[0]) < 0x100) return text::Narrow(text);
    const auto& name = game_text::Decode(text, game_text::kEnglish);
    return name == " " ? std::string{} : name;
}

const daily::Entry& TodaysZaishen(Zaishen kind, std::time_t t)
{
    using namespace daily;
    switch (kind) {
    case Zaishen::Mission: return kZaishenMission[Index(t, kZaishenMissionEpoch, kDay, std::size(kZaishenMission))];
    case Zaishen::Bounty: return kZaishenBounty[Index(t, kZaishenBountyEpoch, kDay, std::size(kZaishenBounty))];
    case Zaishen::Vanquish: break;
    }
    return kZaishenVanquish[Index(t, kZaishenVanquishEpoch, kDay, std::size(kZaishenVanquish))];
}

// What the quest is about, in English: the bounty's boss, else the map.
std::string ZaishenSubject(Zaishen kind, const daily::Entry& e)
{
    if (kind == Zaishen::Bounty) {
        if (auto boss = EnglishText(e.name); !boss.empty()) return boss;
    }
    return EnglishMap(e.map);
}

class DungeonFinderImpl {
public:
    DungeonFinderImpl(DungeonFinderSettings& settings, std::function<void()> save) : settings_(settings), save_(std::move(save)) {}

    void Terminate()
    {
        std::scoped_lock lock(mutex_);
        trip_.reset();
        chat_.clear();
        ads_.clear();
        pending_.clear();
    }

    // ------------------------------------------------------------------ game thread

    void Update()
    {
        std::scoped_lock lock(mutex_);
        const auto now = Clock::now();
        const auto type = GW::Map::GetInstanceType();
        SendNextChat(now, type);
        RefreshPartySearch(now, type);
        if (!trip_) return;
        auto& t = *trip_;
        if (now > t.deadline) {
            sdk::Toast(sdk::LogLevel::Warn, TRF("Dungeon Finder: did not get to {}, nothing posted", OutpostLabel(t.target)));
            trip_.reset();
            return;
        }
        if (type == GW::Constants::InstanceType::Loading || !GW::Map::GetIsMapLoaded()) {
            t.arrived.reset();
            t.travel_at = now + kTravelRetry;  // a travel is underway, never send another meanwhile
            return;
        }
        const bool there = type == GW::Constants::InstanceType::Outpost && GW::Map::GetMapID() == t.target;
        if (!there) {
            if (now >= t.travel_at) {
                const auto& d = kDistricts[static_cast<size_t>(t.district)];
                GW::Map::Travel(t.target, d.district, d.number);
                t.travel_at = now + kTravelRetry;
            }
            return;
        }
        if (!GW::PartyMgr::GetIsPartyLoaded()) return;
        if (!t.arrived) {
            t.arrived = now;
            return;
        }
        if (now - *t.arrived < kSettle) return;
        PostLocked(t);
        trip_.reset();
    }

    // ------------------------------------------------------------------ render thread

    void DrawBody(float s)
    {
        settings_.district = std::clamp(settings_.district, 0, static_cast<int>(kDistricts.size()) - 1);
        DrawControls(s);
        DrawTripStatus();
        if (settings_.show_party_search) DrawPartySearch(s);
        DrawZaishen();
        DrawDungeons();
    }

    // True once after a click when "close after a click" is on.
    bool TakeCloseRequest() { return std::exchange(close_requested_, false); }

    void DrawSettings()
    {
        bool c = false;
        ui::TextSecondary(TR("A click on a dungeon or Zaishen quest travels to the outpost groups meet in for it\n"
                          "and, once there, posts that you are looking for a group."));
        ImGui::SeparatorText(TR("Post to"));
        c |= ui::CheckboxHelp(TR("Local chat (all)"), &settings_.post_local, TR("The \"all\" channel of the district you arrive in."));
        c |= ImGui::Checkbox(TR("Alliance chat"), &settings_.post_alliance);
        c |= ImGui::Checkbox(TR("Guild chat"), &settings_.post_guild);

        ImGui::SeparatorText(TR("Message"));
        ImGui::SetNextItemWidth(-FLT_MIN);
        c |= ImGui::InputTextWithHint("##message", std::string(kDefaultTemplate).c_str(), &settings_.message);
        ui::TextSecondary(TR("{activity} dungeon or quest (with [HM] in hard mode), {outpost} meeting outpost,\n"
                          "{district} e.g. \"Europe English 1\". Keep it English; at most %d characters are sent."),
                          static_cast<int>(kMaxChatLength));
        if (ImGui::SmallButton(TR("Reset message"))) {
            settings_.message = std::string(kDefaultTemplate);
            c = true;
        }
        const auto preview = FormatPost(Template(), "Bogroot Growths [HM]", "Gadd's Encampment", "Europe English 1");
        ImGui::TextWrapped(TR("Preview: %s"), preview.c_str());

        ImGui::SeparatorText(TR("Party search"));
        c |= ui::CheckboxHelp(TR("Show the party search list"), &settings_.show_party_search,
                              TR("Parties currently looking for members in this district, read from the game's own party search."));
        ImGui::SetNextItemWidth(-FLT_MIN);
        c |= ImGui::InputTextWithHint("##whisper", TR("Whisper to a party leader"), &settings_.whisper);

        ImGui::SeparatorText(TR("Window"));
        c |= ImGui::Checkbox(TR("Close the window after a click"), &settings_.close_on_click);
        if (c) RequestSave();
    }

private:
    void RequestSave() const
    {
        if (save_) save_();
    }

    struct Trip {
        MapID target = MapID::None;
        std::string activity;
        int district = 0;
        Clock::time_point deadline;
        Clock::time_point travel_at;  // next (re)try of the map travel
        std::optional<Clock::time_point> arrived;
    };

    struct ZaishenRow {
        const daily::Entry* quest = nullptr;  // the quest the target was computed for
        MapID target = MapID::None;
    };

    // ------------------------------------------------------------------ window parts

    void DrawControls(float s)
    {
        ImGui::SetNextItemWidth(170 * s);
        if (ImGui::Combo("##district", &settings_.district, [](void*, int i) { return kDistricts[static_cast<size_t>(i)].label; }, nullptr,
                         static_cast<int>(kDistricts.size()))) {
            RequestSave();
        }
        if (ImGui::IsItemHovered()) ImGui::SetTooltip(TR("District to travel to. Already in the outpost: you stay where you are."));
        ImGui::SameLine();
        if (ImGui::Checkbox(TR("Hard mode"), &settings_.hard_mode)) RequestSave();
        if (ImGui::IsItemHovered()) ImGui::SetTooltip(TR("Adds [HM] to the post (Zaishen Vanquish is always hard mode)."));
        if (!settings_.post_local && !settings_.post_alliance && !settings_.post_guild) {
            ImGui::TextColored(ui::ToVec4(ui::color::Warning), TR("No chat channel chosen: travel only (see settings)."));
        }
    }

    void DrawTripStatus()
    {
        std::optional<std::pair<MapID, std::string>> trip;
        {
            std::scoped_lock lock(mutex_);
            if (trip_) trip.emplace(trip_->target, trip_->activity);
        }
        if (!trip) return;
        ImGui::Spacing();
        ImGui::TextColored(ui::ToVec4(ui::color::Accent), TR("Going to %s for %s..."), OutpostLabel(trip->first).c_str(), trip->second.c_str());
        ImGui::SameLine();
        if (ImGui::SmallButton(TR("Cancel"))) {
            std::scoped_lock lock(mutex_);
            trip_.reset();
        }
    }

    // ------------------------------------------------------------------ party search

    // Game thread: copies the game's party search list (about once a second) and runs queued requests.
    void RefreshPartySearch(Clock::time_point now, GW::Constants::InstanceType type)
    {
        if (type != GW::Constants::InstanceType::Outpost && type != GW::Constants::InstanceType::Explorable) {
            ads_.clear();
            return;
        }
        for (const auto& p : pending_) {
            switch (p.kind) {
            case Pending::Advertise: GW::PartyMgr::SearchParty(p.type, p.text.empty() ? nullptr : p.text.c_str()); break;
            case Pending::Cancel: GW::PartyMgr::SearchPartyCancel(); break;
            case Pending::Whisper: GW::Chat::SendChat(p.to.c_str(), p.text.c_str()); break;
            }
        }
        pending_.clear();
        if (now < next_search_refresh_) return;
        next_search_refresh_ = now + kSearchRefresh;
        ads_.clear();
        const auto* ctx = GW::GetPartyContext();
        if (!ctx || !ctx->party_search.valid()) return;
        for (const auto* ps : ctx->party_search) {
            if (!ps) continue;
            PartyAd ad;
            ad.id = ps->party_search_id;
            ad.type = ps->party_search_type;
            ad.hard_mode = ps->hardmode != 0;
            ad.district = ps->district;
            ad.language = ps->language;
            ad.size = ps->party_size;
            ad.heroes = ps->hero_count;
            ad.level = ps->level;
            ad.primary = ps->primary;
            ad.secondary = ps->secondary;
            ad.leader = text::Narrow(std::wstring(ps->party_leader, wcsnlen(ps->party_leader, std::size(ps->party_leader))));
            ad.message = text::Narrow(std::wstring(ps->message, wcsnlen(ps->message, std::size(ps->message))));
            ad.mine = ctx->my_party_search_id != 0 && ctx->my_party_search_id == ad.id;
            ads_.push_back(std::move(ad));
        }
    }

    void DrawPartySearch(float s)
    {
        ImGui::SeparatorText(TR("Party search"));
        std::vector<PartyAd> ads;
        {
            std::scoped_lock lock(mutex_);
            ads = ads_;
        }

        ImGui::SetNextItemWidth(110 * s);
        const char* type_label = settings_.party_type < 0 ? TR("All types") : kSearchTypes[static_cast<size_t>(std::min(settings_.party_type, 4))];
        if (ImGui::BeginCombo("##pstype", type_label)) {
            if (ImGui::Selectable(TR("All types"), settings_.party_type < 0)) settings_.party_type = -1, RequestSave();
            for (int i = 0; i < static_cast<int>(kSearchTypes.size()); ++i) {
                if (ImGui::Selectable(kSearchTypes[static_cast<size_t>(i)], settings_.party_type == i)) settings_.party_type = i, RequestSave();
            }
            ImGui::EndCombo();
        }
        ImGui::SameLine();
        if (ImGui::Checkbox(TR("HM only"), &settings_.party_hm_only)) RequestSave();
        ImGui::SameLine();
        if (ImGui::Checkbox(TR("Search filter"), &settings_.party_only_matching)) RequestSave();
        if (ImGui::IsItemHovered()) ImGui::SetTooltip(TR("Only parties whose message or leader contains the text below."));
        if (settings_.party_only_matching) {
            ImGui::SetNextItemWidth(-FLT_MIN);
            ImGui::InputTextWithHint("##psfilter", TR("e.g. Bogroot, UW, vanquish"), &filter_text_);
        }

        // Own advertisement.
        const bool advertising = std::any_of(ads.begin(), ads.end(), [](const PartyAd& a) { return a.mine; });
        ImGui::SetNextItemWidth(-130 * s);
        ImGui::InputTextWithHint("##psmsg", TR("Message of your own party (max 31 characters)"), &settings_.party_search_text);
        if (settings_.party_search_text.size() > 31) settings_.party_search_text.resize(31);
        ImGui::SameLine();
        if (advertising) {
            if (ImGui::Button(TR("Stop search"), ImVec2(120 * s, 0))) Queue({Pending::Cancel});
        } else if (ImGui::Button(TR("Advertise"), ImVec2(120 * s, 0))) {
            const int t = settings_.party_type < 0 ? GW::PartySearchType_Hunting : settings_.party_type;
            Queue({Pending::Advertise, static_cast<uint32_t>(t), {}, text::Widen(settings_.party_search_text)});
            RequestSave();
        }
        if (ImGui::IsItemHovered()) ImGui::SetTooltip(TR("Puts your party into the game's party search (type as chosen above)."));

        if (!ImGui::BeginTable("##partysearch", 4, ImGuiTableFlags_SizingStretchProp | ImGuiTableFlags_RowBg)) return;
        ImGui::TableSetupColumn("who", ImGuiTableColumnFlags_WidthStretch, 3.0f);
        ImGui::TableSetupColumn("lvl", ImGuiTableColumnFlags_WidthFixed);
        ImGui::TableSetupColumn("size", ImGuiTableColumnFlags_WidthFixed);
        ImGui::TableSetupColumn("type", ImGuiTableColumnFlags_WidthFixed);
        int shown = 0;
        for (const auto& a : ads) {
            if (settings_.party_type >= 0 && static_cast<int>(a.type) != settings_.party_type) continue;
            if (settings_.party_hm_only && !a.hard_mode) continue;
            if (settings_.party_only_matching && !ContainsNoCase(a.message + " " + a.leader, filter_text_)) continue;
            ++shown;
            ImGui::PushID(static_cast<int>(a.id));
            ImGui::TableNextRow();
            ImGui::TableNextColumn();
            const auto label = std::format("{}{}", a.leader.empty() ? "?" : a.leader, a.message.empty() ? "" : "  -  " + a.message);
            const bool clicked = ImGui::Selectable(label.c_str(), a.mine, ImGuiSelectableFlags_SpanAllColumns);
            if (ImGui::IsItemHovered()) {
                ImGui::SetTooltip(TR("Click to whisper \"%s\" to %s.\n%s %s, %d heroes, district %u"), settings_.whisper.c_str(), a.leader.c_str(),
                                  kSearchTypes[std::min<size_t>(a.type, 4)], LanguageName(a.language), static_cast<int>(a.heroes), a.district);
            }
            ImGui::TableNextColumn();
            ImGui::TextColored(ui::ToVec4(ui::color::TextSecondary), "%s/%s %u", GW::Constants::GetProfessionAcronym(static_cast<GW::Constants::Profession>(a.primary)),
                               GW::Constants::GetProfessionAcronym(static_cast<GW::Constants::Profession>(a.secondary)), a.level);
            ImGui::TableNextColumn();
            ImGui::Text("%u/8", a.size);
            ImGui::TableNextColumn();
            ImGui::TextColored(ui::ToVec4(ui::color::TextMuted), "%s%s", kSearchTypes[std::min<size_t>(a.type, 4)], a.hard_mode ? " HM" : "");
            ImGui::PopID();
            if (clicked && !a.mine && !a.leader.empty() && !text::Trim(settings_.whisper).empty()) {
                Queue({Pending::Whisper, 0, text::Widen(a.leader), text::Widen(settings_.whisper)});
            }
        }
        ImGui::EndTable();
        if (shown == 0) ui::TextSecondary(TR("No party is searching right now (the list fills while the game's party search is open or in an outpost)."));
    }

    struct Pending {
        enum Kind { Advertise, Cancel, Whisper } kind = Cancel;
        uint32_t type = 0;
        std::wstring to;
        std::wstring text;
    };

    void Queue(Pending p)
    {
        std::scoped_lock lock(mutex_);
        pending_.push_back(std::move(p));
    }

    void DrawZaishen()
    {
        const auto now = std::time(nullptr);
        ImGui::SeparatorText(TR("Zaishen quests today"));
        const auto next = daily::NextRotation(now, daily::kZaishenMissionEpoch, daily::kDay);
        const auto left = std::max<std::time_t>(0, next - now);
        ui::TextSecondary(TR("New quests in %lldh %02lldm"), static_cast<long long>(left / 3600), static_cast<long long>(left / 60 % 60));

        if (!ImGui::BeginTable("##zaishen", 3, ImGuiTableFlags_SizingStretchProp | ImGuiTableFlags_RowBg)) return;
        ImGui::TableSetupColumn("kind", ImGuiTableColumnFlags_WidthFixed);
        ImGui::TableSetupColumn("name", ImGuiTableColumnFlags_WidthStretch, 3.0f);
        ImGui::TableSetupColumn("where", ImGuiTableColumnFlags_WidthStretch, 2.0f);
        const bool refresh = Clock::now() >= next_target_refresh_;
        if (refresh) next_target_refresh_ = Clock::now() + kTargetRefresh;
        for (size_t i = 0; i < kZaishenKinds.size(); ++i) {
            const auto [kind, label] = kZaishenKinds[i];
            const auto& quest = TodaysZaishen(kind, now);
            auto& row = zaishen_[i];
            if (refresh || row.quest != &quest) {
                row.quest = &quest;
                row.target = outposts::MeetingPoint(quest.map);
            }
            std::string subject = ZaishenSubject(kind, quest);
            const bool ready = !subject.empty();
            if (!ready) subject = "...";
            std::string activity = std::format("Zaishen {}: {}", label, subject);
            if (settings_.hard_mode && kind != Zaishen::Vanquish) activity += " [HM]";

            ImGui::PushID(static_cast<int>(i));
            ImGui::TableNextRow();
            ImGui::TableNextColumn();
            ImGui::AlignTextToFramePadding();
            ImGui::TextColored(ui::ToVec4(ui::color::TextSecondary), "%s", label);
            ImGui::TableNextColumn();
            const bool clicked = ImGui::Selectable(subject.c_str(), false, ImGuiSelectableFlags_SpanAllColumns);
            if (ImGui::IsItemHovered()) Tooltip(row.target, activity);
            ImGui::TableNextColumn();
            ImGui::TextColored(ui::ToVec4(ui::color::TextMuted), "%s", WhereLabel(row.target).c_str());
            ImGui::PopID();
            if (clicked && ready) Start(row.target, activity, quest.map);
        }
        ImGui::EndTable();
    }

    void DrawDungeons()
    {
        ImGui::SeparatorText(TR("Dungeons"));
        if (!ImGui::BeginTable("##dungeons", 2, ImGuiTableFlags_SizingStretchProp | ImGuiTableFlags_RowBg)) return;
        ImGui::TableSetupColumn("name", ImGuiTableColumnFlags_WidthStretch, 3.0f);
        ImGui::TableSetupColumn("where", ImGuiTableColumnFlags_WidthStretch, 2.0f);
        const char* region = nullptr;
        for (size_t i = 0; i < kDungeons.size(); ++i) {
            const auto& d = kDungeons[i];
            if (!region || std::string_view(region) != d.region) {
                region = d.region;
                ImGui::TableNextRow();
                ImGui::TableNextColumn();
                ImGui::Spacing();
                ImGui::TextColored(ui::ToVec4(ui::color::Accent), "%s", region);
            }
            std::string activity = d.name;
            if (settings_.hard_mode) activity += " [HM]";
            ImGui::PushID(static_cast<int>(100 + i));
            ImGui::TableNextRow();
            ImGui::TableNextColumn();
            const bool clicked = ImGui::Selectable(d.name, false, ImGuiSelectableFlags_SpanAllColumns);
            if (ImGui::IsItemHovered()) Tooltip(d.outpost, activity);
            ImGui::TableNextColumn();
            ImGui::TextColored(ui::ToVec4(ui::color::TextMuted), "%s", WhereLabel(d.outpost).c_str());
            ImGui::PopID();
            if (clicked) Start(outposts::MeetingPoint(d.level1), activity, d.level1);
        }
        ImGui::EndTable();
    }

    void Tooltip(MapID target, const std::string& activity)
    {
        const auto where = OutpostLabel(target);
        const auto post = FormatPost(Template(), activity, EnglishMap(target), "your district");
        const bool any = settings_.post_local || settings_.post_alliance || settings_.post_guild;
        if (target == MapID::None) ImGui::SetTooltip(TR("No unlocked outpost nearby on this character."));
        else if (any) ImGui::SetTooltip(TR("Travels to %s and posts:\n%s"), where.c_str(), post.c_str());
        else ImGui::SetTooltip(TR("Travels to %s."), where.c_str());
    }

    static std::string WhereLabel(MapID target)
    {
        if (target == MapID::None) return "-";
        const auto name = OutpostLabel(target);
        return outposts::IsTravelTarget(target) ? name : name + " (locked)";
    }

    // Outpost name in the game's language for the window, English in posts.
    static std::string OutpostLabel(MapID id)
    {
        if (id == MapID::None) return "?";
        const auto& name = game_text::MapName(static_cast<uint32_t>(id));
        return name.empty() || name == " " ? std::format("map {}", static_cast<uint32_t>(id)) : name;
    }

    std::string Template() const
    {
        return text::Trim(settings_.message).empty() ? std::string(kDefaultTemplate) : settings_.message;
    }

    // ------------------------------------------------------------------ actions

    void Start(MapID target, const std::string& activity, MapID place)
    {
        if (!sdk::GameplayAllowed()) {
            sdk::Toast(sdk::LogLevel::Warn, TR("Dungeon Finder: not available here (PvP, loading screen or character select)"));
            return;
        }
        if (target == MapID::None) {
            sdk::Toast(sdk::LogLevel::Warn, TR("Dungeon Finder: no unlocked outpost near ") + OutpostLabel(place) + TR(" on this character"));
            return;
        }
        if (!outposts::IsTravelTarget(target)) {
            sdk::Toast(sdk::LogLevel::Warn, TR("Dungeon Finder: this character has not unlocked ") + OutpostLabel(target));
            return;
        }
        EnglishMap(target);  // start decoding the name for the post now
        {
            std::scoped_lock lock(mutex_);
            const auto now = Clock::now();
            trip_ = Trip{target, activity, settings_.district, now + kTripTimeout, now, std::nullopt};
        }
        if (settings_.close_on_click) close_requested_ = true;
    }

    void PostLocked(const Trip& t)
    {
        const bool any = settings_.post_local || settings_.post_alliance || settings_.post_guild;
        if (!any) return;
        const auto district = DistrictLabel(static_cast<int>(GW::Map::GetRegion()), static_cast<int>(GW::Map::GetLanguage()), GW::Map::GetDistrict());
        const auto message = FormatPost(Template(), t.activity, EnglishMap(t.target), district);
        const auto wide = text::Widen(message);
        if (settings_.post_local) chat_.push_back({'!', wide});
        if (settings_.post_alliance) chat_.push_back({'%', wide});
        if (settings_.post_guild) chat_.push_back({'@', wide});
        sdk::Toast(sdk::LogLevel::Info, TR("Dungeon Finder: ") + message);
    }

    void SendNextChat(Clock::time_point now, GW::Constants::InstanceType type)
    {
        if (chat_.empty()) return;
        if (type == GW::Constants::InstanceType::Loading) {
            chat_.clear();  // left the district: the post no longer fits
            return;
        }
        if (now < next_chat_) return;
        const auto [channel, message] = chat_.front();
        chat_.pop_front();
        next_chat_ = now + kChatGap;
        if (!GW::Chat::SendChat(channel, message.c_str())) {
            sdk::Log(sdk::LogLevel::Warn, id_, "could not send to channel {}", channel);
        }
    }

    DungeonFinderSettings& settings_;
    std::function<void()> save_;
    const char* id_ = "social_network";

    std::mutex mutex_;
    std::optional<Trip> trip_;
    std::deque<std::pair<char, std::wstring>> chat_;
    std::vector<PartyAd> ads_;
    std::vector<Pending> pending_;
    Clock::time_point next_search_refresh_{};
    std::string filter_text_;
    Clock::time_point next_chat_{};

    std::array<ZaishenRow, kZaishenKinds.size()> zaishen_{};
    Clock::time_point next_target_refresh_{};
    bool close_requested_ = false;
};

}

}

namespace gwr::dungeonfinder {

DungeonPanel::DungeonPanel(DungeonFinderSettings& settings, std::function<void()> save) : impl_(std::make_unique<DungeonFinderImpl>(settings, std::move(save))) {}
DungeonPanel::~DungeonPanel() = default;
void DungeonPanel::Update() { impl_->Update(); }
void DungeonPanel::Terminate() { impl_->Terminate(); }
void DungeonPanel::DrawBody(float scale) { impl_->DrawBody(scale); }
void DungeonPanel::DrawSettings() { impl_->DrawSettings(); }
bool DungeonPanel::TakeCloseRequest() { return impl_->TakeCloseRequest(); }

}
