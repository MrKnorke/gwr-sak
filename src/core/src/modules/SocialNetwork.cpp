// SocialNetwork: friends and chats laid out like a messenger's chat list: group chats (local, party, guild,
// alliance, trade) with their last message, time and unread count, and one row per friend with
// a round avatar, online dot, name and where they are, plus icon actions behind each friend
// (whisper, party invite, remove). A group chat opens as a conversation with speech bubbles and
// an input line. Whispers, to and from friends or anyone else, become private chats in the same
// list; they are kept on disk per account, together with the last 20 lines of the party, guild
// and alliance chats. The bar at the bottom searches friends (and adds the searched name), ignores a
// player and switches to the ignore list.
#include "BuiltinModules.h"
#include "ChatFilterPanel.h"
#include "ChatLineLogic.h"
#include "game/BuildCard.h"
#include "game/BuildLoader.h"
#include "game/HeroNicknames.h"
#include "BuildLibraryLogic.h"
#include "game/ChatSuggest.h"
#include "game/GameText.h"
#include "game/GameUtil.h"
#include "game/SkillIcons.h"

#include <gwr/I18n.h>
#include <gwr/Json.h>
#include <gwr/Paths.h>
#include <gwr/TextUtil.h>
#include "dungeonfinder/DungeonPanel.h"
#include "TradePanel.h"

#include <gwr/sdk/ModuleBase.h>
#include <gwr/ui/Icons.h>
#include <gwr/ui/Theme.h>
#include <gwr/ui/Widgets.h>

#include <GWCA/Constants/Constants.h>
#include <GWCA/Context/CharContext.h>
#include <GWCA/Context/WorldContext.h>
#include <GWCA/GameEntities/Agent.h>
#include <GWCA/GameEntities/Friendslist.h>
#include <GWCA/GameEntities/Hero.h>
#include <GWCA/Managers/AgentMgr.h>
#include <GWCA/Managers/ChatMgr.h>
#include <GWCA/Managers/FriendListMgr.h>
#include <GWCA/Managers/GameThreadMgr.h>
#include <GWCA/Managers/MapMgr.h>
#include <GWCA/Managers/PartyMgr.h>
#include <GWCA/Managers/PlayerMgr.h>
#include <GWCA/Managers/SkillbarMgr.h>
#include <GWCA/Managers/TradeMgr.h>
#include <GWCA/Managers/UIMgr.h>

#include <imgui.h>

#include <Windows.h>
#include <KnownFolders.h>
#include <ShlObj.h>
#include <mmsystem.h>
#include <cmath>

#include <algorithm>
#include <array>
#include <atomic>
#include <cctype>
#include <chrono>
#include <cstring>
#include <ctime>
#include <cwchar>
#include <cwctype>
#include <deque>
#include <filesystem>
#include <fstream>
#include <format>
#include <map>
#include <mutex>
#include <string>
#include <unordered_map>
#include <vector>

namespace gwr::core {

inline namespace socialnetwork_impl {

enum class Filter : int { All = 0, Online = 1, Offline = 2, Groups = 3 };

// Chat filter and look of the conversations. Lines that are hidden never reach the chat lists
// (and, with `also_in_game`, not the game's chat window either); own lines and whispers are never hidden.
struct ChatSettings {
    // Timestamps
    bool show_timestamps = true;
    bool timestamp_seconds = false;
    bool timestamp_12h = false;
    // Colors
    bool colored_names = true;         // sender names in a colour of their own
    bool tint_by_channel = false;      // bubbles of others in the colour of their channel
    bool custom_colors = false;
    uint32_t own_bubble_color = IM_COL32(0x1F, 0x5C, 0x4A, 0xFF);
    uint32_t other_bubble_color = IM_COL32(0x2A, 0x2D, 0x34, 0xFF);
    uint32_t text_color = IM_COL32(0xE8, 0xE8, 0xE8, 0xFF);
    // Spam
    bool hide_duplicates = false;      // same sender, same text within `duplicate_seconds`
    int duplicate_seconds = 30;
    bool hide_all_caps = false;
    // Hide
    bool hide_trade = false;
    bool hide_news = false;
    bool hide_announcements = false;   // guild announcements
    bool hide_keywords = false;
    std::string keywords;              // one per line or comma separated, matched anywhere in the text
    bool hide_senders = false;
    std::string senders;               // player names, one per line or comma separated
    bool also_in_game = true;          // hide in the game's own chat as well
    // Sound
    bool whisper_sound_on = true;      // play a sound on an incoming private message
    int whisper_sound = 0;             // 0 uh-oh, 1 ao, 2 chime
    int party_sound = 0;               // group chats: 0 off, 1 uh-oh, 2 ao, 3 chime
    int guild_sound = 0;
    int alliance_sound = 0;
};

struct SocialNetworkSettings {
    ChatSettings chat;
    int filter = 0;  // Filter
    bool compact = false;        // minimised to a narrow column of chat avatars
    float expanded_width = 0;    // window width to restore when leaving the compact column
    dungeonfinder::DungeonFinderSettings dungeon;  // the Dungeon Finder view
    TradeSettings trade;                           // the trade chat window (opened from the header)
    ChatFilterSettings chat_filter;                // GWToolbox-style message filter (drops, warnings, words, players)
    std::map<std::string, int> command_uses;       // chat command menu: command -> times sent from it
};

struct Contact {
    std::array<uint8_t, 16> uuid{};
    GW::FriendStatus status = GW::FriendStatus::Offline;
    std::wstring alias;     // account name as added
    std::wstring charname;  // character played right now (empty when offline)
    std::string alias_utf8;
    std::string charname_utf8;
    uint32_t zone_id = 0;

    [[nodiscard]] bool Online() const { return status != GW::FriendStatus::Offline && status != GW::FriendStatus::Unknown; }
    // Name to whisper or invite: the character when known, else the name it was added under.
    [[nodiscard]] const std::wstring& TargetName() const { return charname.empty() ? alias : charname; }
    [[nodiscard]] const std::string& DisplayName() const { return alias_utf8.empty() ? charname_utf8 : alias_utf8; }
};

// One line of a group chat. Lines whose text is not plain (item links, system messages) keep the
// encoded string and are decoded by the game when first drawn.
struct ChatEntry {
    std::string sender;  // empty: system line
    std::string text;
    std::wstring encoded;
    bool own = false;
    bool announcement = false;  // guild announcement (sender: who wrote it; empty if decoded as a whole)
    std::wstring source;        // announcements: the line as received, to spot repeats
    bool news = false;          // world news (Hall of Heroes, titles, favor of the gods)
    int64_t time = 0;
    // Build links ("[Name;code]", bare codes) in the text: shown as the name with the build card below.
    bool builds_parsed = false;
    std::string builds_for;
    std::string shown;
    std::vector<build_card::Card> builds;
};

bool IsCodeChar(char c)
{
    return (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '+' || c == '/';
}

// Finds the build links of a line and keeps their build cards. Recognised: "[Name;code]" (the game
// may send the brackets escaped, "\[Name;code\]"), "[code]" and a bare template code as a word of
// its own. The text shown is the line with every link reduced to its build name (a bare code is
// dropped, the card shows the build).
void ParseBuilds(ChatEntry& e)
{
    if (e.builds_parsed && e.builds_for == e.text) return;
    e.builds_parsed = true;
    e.builds_for = e.text;
    e.shown.clear();
    e.builds.clear();
    const std::string& t = e.text;
    size_t i = 0;
    while (i < t.size()) {
        if (t[i] == '[' || (t[i] == '\\' && i + 1 < t.size() && t[i + 1] == '[')) {
            const size_t open = t[i] == '[' ? i : i + 1;
            const size_t close = t.find(']', open);
            if (close != std::string::npos) {
                const size_t semi = t.rfind(';', close);
                const bool named = semi != std::string::npos && semi > open;
                size_t a = (named ? semi : open) + 1, b = close;
                while (b > a && (t[b - 1] == '\\' || t[b - 1] == ' ')) --b;
                while (a < b && t[a] == ' ') ++a;
                const std::string code = t.substr(a, b - a);
                if (const auto card = build_card::FromCode(code)) {
                    std::string name = named ? t.substr(open + 1, semi - open - 1) : std::string();
                    while (!name.empty() && name.back() == ' ') name.pop_back();
                    e.builds.push_back(*card);
                    e.builds.back().title = name;
                    e.shown += name.empty() ? code : name;
                    i = close + 1;
                    continue;
                }
            }
        } else if ((i == 0 || t[i - 1] == ' ' || t[i - 1] == '\n') && IsCodeChar(t[i])) {
            size_t end = i;
            while (end < t.size() && IsCodeChar(t[end])) ++end;
            while (end < t.size() && t[end] == '=') ++end;
            const bool word_end = end == t.size() || t[end] == ' ' || t[end] == '\n';
            if (word_end && end - i >= 10) {
                if (const auto card = build_card::FromCode(std::string_view(t).substr(i, end - i))) {
                    e.builds.push_back(*card);
                    while (!e.shown.empty() && e.shown.back() == ' ') e.shown.pop_back();
                    i = end;
                    while (i < t.size() && t[i] == ' ') ++i;
                    continue;
                }
            }
        }
        e.shown += t[i++];
    }
}

// Build link actions: save as template file, give to a hero (outposts only).
std::string SaveBuildTemplate(const build_card::Card& card)
{
    namespace fs = std::filesystem;
    PWSTR docs = nullptr;
    fs::path dir;
    if (SUCCEEDED(SHGetKnownFolderPath(FOLDERID_Documents, 0, nullptr, &docs))) dir = fs::path(docs) / L"Guild Wars" / L"Templates" / L"Skills";
    CoTaskMemFree(docs);
    if (dir.empty()) return {};
    std::error_code ec;
    fs::create_directories(dir, ec);
    std::string base = build_library::SanitizeName(card.title.empty() ? card.classes : card.title);
    if (base.empty()) base = "Build";
    fs::path path;
    for (int n = 1; n < 1000; ++n) {
        const std::string name = n == 1 ? base : std::format("{} ({})", base, n);
        path = dir / build_library::FromUtf8(name + ".txt");
        if (!fs::exists(path, ec)) break;
    }
    std::ofstream out(path, std::ios::binary);
    if (!out) return {};
    out << card.code;
    out.close();
    return out ? build_library::ToUtf8(path.stem()) : std::string();
}

// Heroes the character owns (all when the game does not tell), by display name.
std::vector<std::pair<std::string, uint32_t>> OwnedHeroes()
{
    std::vector<std::pair<std::string, uint32_t>> heroes;
    const auto* world = GW::GetWorldContext();
    const bool known = world && world->hero_info.valid() && world->hero_info.size() > 0;
    for (const uint32_t id : build_loader::SelectableHeroes()) {
        if (id == 0) continue;
        if (known) {
            bool owned = false;
            for (const auto& h : world->hero_info) owned = owned || static_cast<uint32_t>(h.hero_id) == id;
            if (!owned) continue;
        }
        std::string label = hero_nicknames::Get(id);
        if (label.empty()) label = build_loader::HeroName(id);
        heroes.emplace_back(std::move(label), id);
    }
    std::ranges::stable_sort(heroes, [](const auto& a, const auto& b) { return text::ToLowerAscii(a.first) < text::ToLowerAscii(b.first); });
    return heroes;
}

// Row of buttons under a build card: save, use, and a hero list to give it to. Returns its height.
float DrawBuildButtons(const build_card::Card& card, ImVec2 pos, float width, float f)
{
    const float h = ImGui::GetFrameHeight();
    const float gap = 4 * f;
    ImGui::PushID(&card);
    const ImVec2 back = ImGui::GetCursorScreenPos();
    ImGui::SetCursorScreenPos(pos);
    if (ImGui::Button(TR("Save build"))) {
        const std::string saved = SaveBuildTemplate(card);
        if (saved.empty()) sdk::Toast(sdk::LogLevel::Warn, TR("Build could not be saved"));
        else sdk::Toast(sdk::LogLevel::Info, TRF("Build saved as {}", saved));
    }
    ImGui::SameLine(0, gap);
    if (ImGui::Button(TR("Use build"))) build_loader::LoadPlayer(card.code);
    ImGui::SameLine(0, gap);
    const bool outpost = GW::Map::GetInstanceType() == GW::Constants::InstanceType::Outpost;
    const float used = ImGui::GetCursorScreenPos().x - pos.x;
    ImGui::SetNextItemWidth(std::max(90 * f, width - used));
    ImGui::BeginDisabled(!outpost);
    if (ImGui::BeginCombo("##hero", TR("Give to hero"))) {
        for (const auto& [label, id] : OwnedHeroes()) {
            if (ImGui::Selectable((label + "##h" + std::to_string(id)).c_str()))
                build_loader::LoadTeam({build_loader::Request{id, card.code, -1, std::string()}}, false, 0);
        }
        ImGui::EndCombo();
    }
    ImGui::EndDisabled();
    if (!outpost && ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled)) ImGui::SetTooltip("%s", TR("Heroes can only be changed in an outpost."));
    ImGui::SetCursorScreenPos(back);
    ImGui::PopID();
    return h;
}

struct GroupChat {
    GW::Chat::Channel channel;
    char prefix;       // chat prefix to send into this channel
    const char* name;  // English key, translated when drawn
    const char* icon;
    ImU32 color;
    std::deque<ChatEntry> messages;
    int unread = 0;
};

// Whisper conversation with one player, friend or not.
struct PrivateChat {
    std::wstring name;  // character name, as whispered
    std::string name_utf8;
    std::deque<ChatEntry> messages;
    int unread = 0;
};

// Private chats on disk, one file per account.
struct StoredLine {
    bool own = false;
    int64_t time = 0;
    std::string text;
};
struct StoredChat {
    std::string name;
    int unread = 0;
    std::vector<StoredLine> lines;
};
// Last lines of the party, guild and alliance chats. Lines the game has not decoded yet keep
// their encoded string, as hex (encoded strings are not valid UTF-16).
struct StoredGroupLine {
    std::string sender;
    std::string text;
    std::string encoded;
    std::string source;  // announcements: the line as received, hex
    bool own = false;
    bool announcement = false;
    int64_t time = 0;
};
struct StoredGroup {
    std::string channel;  // English name of the group chat
    int unread = 0;
    std::vector<StoredGroupLine> lines;
};
struct StoredChats {
    std::vector<StoredChat> chats;
    std::vector<StoredGroup> groups;
};

constexpr size_t kStoredGroupLines = 20;

bool PersistedChannel(GW::Chat::Channel channel)
{
    return channel == GW::Chat::CHANNEL_GROUP || channel == GW::Chat::CHANNEL_GUILD || channel == GW::Chat::CHANNEL_ALLIANCE;
}

std::string ToHex(std::wstring_view s)
{
    std::string out;
    out.reserve(s.size() * 4);
    for (const wchar_t c : s) out += std::format("{:04x}", static_cast<uint16_t>(c));
    return out;
}

std::wstring FromHex(std::string_view s)
{
    std::wstring out;
    for (size_t i = 0; i + 4 <= s.size(); i += 4) {
        uint16_t v = 0;
        for (size_t k = 0; k < 4; ++k) {
            const char c = s[i + k];
            const int d = c >= '0' && c <= '9' ? c - '0' : c >= 'a' && c <= 'f' ? c - 'a' + 10 : c >= 'A' && c <= 'F' ? c - 'A' + 10 : -1;
            if (d < 0) return {};
            v = static_cast<uint16_t>(v * 16 + d);
        }
        out += static_cast<wchar_t>(v);
    }
    return out;
}

// Sender of own lines in a private chat (never shown; it only has to differ from the partner
// and not be empty, which would make it a system line).
constexpr const char* kOwnSender = "\x01";
constexpr auto kSaveDelay = std::chrono::seconds(2);

bool SameName(std::wstring_view a, std::wstring_view b)
{
    return a.size() == b.size() && std::ranges::equal(a, b, [](wchar_t x, wchar_t y) { return std::towlower(x) == std::towlower(y); });
}

std::filesystem::path PrivateChatFile(const std::wstring& account)
{
    uint64_t h = 1469598103934665603ull;
    for (const wchar_t c : account) h = (h ^ static_cast<uint64_t>(std::towlower(c))) * 1099511628211ull;
    return paths::SettingsDir() / L"chats" / std::format(L"{:016x}.json", h);
}

// Chat commands behind the speech bubble next to the own status. `shown` is what the menu
// lists, `send` what goes out (without the slash): /ff is sent as /resign so it works even
// while the Chat Commands module (which adds the /ff alias) is off.
enum class CommandGroup { Gestures, Social, Actions, View, Tools };

struct QuickCommand {
    const char* label;          // English key, translated when drawn
    const char* send;           // what goes out, without the slash (also the key of the usage counter)
    CommandGroup group;
    const char* shown = nullptr;  // text shown instead of "/" + send
};

struct CommandGroupInfo {
    CommandGroup group;
    const char* name;  // English key, translated when drawn
};

// Order of the sub menus under the "most used" rows.
constexpr std::array kCommandGroups = {
    CommandGroupInfo{CommandGroup::Gestures, "Gestures"},
    CommandGroupInfo{CommandGroup::Social, "Social"},
    CommandGroupInfo{CommandGroup::Actions, "Actions"},
    CommandGroupInfo{CommandGroup::View, "View"},
    CommandGroupInfo{CommandGroup::Tools, "GWR SAK"},
};

// Every known command that works without arguments (commands that need one are left out).
constexpr std::array kQuickCommands = {
    // Gestures (emotes of the game)
    QuickCommand{"Bow", "bow", CommandGroup::Gestures},
    QuickCommand{"Cheer", "cheer", CommandGroup::Gestures},
    QuickCommand{"Clap", "clap", CommandGroup::Gestures},
    QuickCommand{"Cry", "cry", CommandGroup::Gestures},
    QuickCommand{"Dance", "dance", CommandGroup::Gestures},
    QuickCommand{"Laugh", "laugh", CommandGroup::Gestures},
    QuickCommand{"Point", "point", CommandGroup::Gestures},
    QuickCommand{"Salute", "salute", CommandGroup::Gestures},
    QuickCommand{"Sit", "sit", CommandGroup::Gestures},
    QuickCommand{"Wave", "wave", CommandGroup::Gestures},
    QuickCommand{"Kneel", "kneel", CommandGroup::Gestures},
    QuickCommand{"Flex", "flex", CommandGroup::Gestures},
    QuickCommand{"Jump", "jump", CommandGroup::Gestures},
    QuickCommand{"No", "no", CommandGroup::Gestures},
    QuickCommand{"Yes", "yes", CommandGroup::Gestures},
    QuickCommand{"Taunt", "taunt", CommandGroup::Gestures},
    QuickCommand{"Sorry", "sorry", CommandGroup::Gestures},
    QuickCommand{"Thank", "thank", CommandGroup::Gestures},
    QuickCommand{"Yawn", "yawn", CommandGroup::Gestures},
    QuickCommand{"Boo", "boo", CommandGroup::Gestures},
    // Social: friend list status and party
    QuickCommand{"Ready", "tick", CommandGroup::Social},
    QuickCommand{"Leave party", "leave", CommandGroup::Social},
    QuickCommand{"Online", "online", CommandGroup::Social},
    QuickCommand{"Away", "away", CommandGroup::Social},
    QuickCommand{"Do not disturb", "dnd", CommandGroup::Social},
    QuickCommand{"Offline", "offline", CommandGroup::Social},
    // Actions
    QuickCommand{"Resign", "resign", CommandGroup::Actions, "/ff"},
    QuickCommand{"Stuck", "stuck", CommandGroup::Actions},
    QuickCommand{"Xunlai storage", "chest", CommandGroup::Actions},
    QuickCommand{"Play time", "age", CommandGroup::Actions},
    QuickCommand{"Hard mode", "hm", CommandGroup::Actions},
    QuickCommand{"Normal mode", "nm", CommandGroup::Actions},
    QuickCommand{"Enter mission", "enter", CommandGroup::Actions},
    QuickCommand{"Cancel action", "cancel", CommandGroup::Actions},
    QuickCommand{"Drop enchantments", "dropbuff", CommandGroup::Actions},
    QuickCommand{"Flag heroes here", "flag", CommandGroup::Actions},
    QuickCommand{"Clear hero flags", "flag clear", CommandGroup::Actions},
    // View: camera and display
    QuickCommand{"Camera distance (default)", "zoom", CommandGroup::View},
    QuickCommand{"Unlock camera", "camera unlock", CommandGroup::View},
    QuickCommand{"Lock camera", "camera lock", CommandGroup::View},
    QuickCommand{"Fog on", "fog on", CommandGroup::View},
    QuickCommand{"Fog off", "fog off", CommandGroup::View},
    QuickCommand{"Show field of view", "fov", CommandGroup::View},
    QuickCommand{"Show frame limit", "fps", CommandGroup::View},
    // GWR SAK commands
    QuickCommand{"GWR SAK settings", "gwr", CommandGroup::Tools},
    QuickCommand{"Toggle top bar", "gwr bar", CommandGroup::Tools},
    QuickCommand{"Command list", "gwrhelp", CommandGroup::Tools},
    QuickCommand{"Guild Wars Wiki", "scwiki", CommandGroup::Tools},
    QuickCommand{"Ping", "ping", CommandGroup::Tools},
    QuickCommand{"Zaishen Mission", "zm", CommandGroup::Tools},
    QuickCommand{"Zaishen Bounty", "zb", CommandGroup::Tools},
    QuickCommand{"Zaishen Combat", "zc", CommandGroup::Tools},
    QuickCommand{"Zaishen Vanquish", "zv", CommandGroup::Tools},
    QuickCommand{"Wanted", "wanted", CommandGroup::Tools},
    QuickCommand{"Vanguard", "vanguard", CommandGroup::Tools},
};

// Shown in the "most used" rows until the player has used enough commands of their own.
constexpr std::array<std::string_view, 3> kDefaultTopCommands = {"resign", "stuck", "chest"};

// Not a game channel: world news from every channel are collected here, read only.
constexpr auto kNewsChannel = static_cast<GW::Chat::Channel>(0x7F);
// Not a game channel either: the game's own notices (quest added, invalid target, item picked up).
constexpr auto kInfoChannel = static_cast<GW::Chat::Channel>(0x7E);

constexpr size_t kMaxMessages = 300;  // per group chat, oldest lines are dropped
constexpr const char* kDot = "  \xC2\xB7  ";

std::wstring FixedName(const wchar_t* text, size_t capacity)
{
    return std::wstring(text, wcsnlen(text, capacity));
}

ImU32 StatusColor(GW::FriendStatus s)
{
    switch (s) {
    case GW::FriendStatus::Online: return ui::color::Success;
    case GW::FriendStatus::Away: return ui::color::Warning;
    case GW::FriendStatus::DND: return ui::color::Error;
    default: return ui::color::TextMuted;
    }
}

const char* StatusName(GW::FriendStatus s)
{
    switch (s) {
    case GW::FriendStatus::Online: return TR("Online");
    case GW::FriendStatus::Away: return TR("Away");
    case GW::FriendStatus::DND: return TR("Busy");
    default: return TR("Offline");
    }
}

std::string ClockTime(int64_t t, bool seconds = false, bool h12 = false)
{
    std::tm tm{};
    const std::time_t tt = t;
    localtime_s(&tm, &tt);
    int hour = tm.tm_hour;
    const char* suffix = "";
    if (h12) {
        suffix = hour >= 12 ? " PM" : " AM";
        hour = hour % 12 == 0 ? 12 : hour % 12;
    }
    if (seconds) return std::format("{:02}:{:02}:{:02}{}", hour, tm.tm_min, tm.tm_sec, suffix);
    return std::format("{:02}:{:02}{}", hour, tm.tm_min, suffix);
}

// Splits a list typed as lines or comma separated values; entries are trimmed and lower case.
std::vector<std::string> SplitList(const std::string& text)
{
    std::vector<std::string> out;
    std::string item;
    const auto flush = [&] {
        const std::string t = text::ToLowerAscii(text::Trim(item));
        if (!t.empty()) out.push_back(t);
        item.clear();
    };
    for (const char c : text) {
        if (c == '\n' || c == '\r' || c == ',') flush();
        else item += c;
    }
    flush();
    return out;
}

bool MostlyUpperCase(const std::string& s)
{
    int letters = 0, upper = 0;
    for (const char c : s) {
        if (std::isalpha(static_cast<unsigned char>(c))) {
            ++letters;
            if (std::isupper(static_cast<unsigned char>(c))) ++upper;
        }
    }
    return letters >= 8 && upper * 10 >= letters * 8;
}

// Stable colour per sender, like the coloured names in a messenger's group chat.
ImU32 SenderColor(const std::string& name)
{
    static constexpr ImU32 kPalette[] = {
        IM_COL32(0x53, 0xBD, 0xEB, 0xFF), IM_COL32(0xF1, 0x9C, 0x5B, 0xFF), IM_COL32(0x7C, 0xD9, 0x92, 0xFF),
        IM_COL32(0xE5, 0x7B, 0xB5, 0xFF), IM_COL32(0xC3, 0xA6, 0xF5, 0xFF), IM_COL32(0xF5, 0xD0, 0x5B, 0xFF),
        IM_COL32(0x6F, 0xD6, 0xCF, 0xFF), IM_COL32(0xFF, 0x8A, 0x80, 0xFF),
    };
    uint32_t h = 2166136261u;
    for (const char c : name) h = (h ^ static_cast<uint8_t>(c)) * 16777619u;
    return kPalette[h % std::size(kPalette)];
}

// Text of a line, asking the game to decode it the first time it is needed.
const std::string& Resolve(ChatEntry& e)
{
    if (e.text.empty() && !e.encoded.empty()) {
        const auto& decoded = game_text::Decode(e.encoded);
        if (!decoded.empty()) {
            e.text = decoded == " " ? std::string() : decoded;
            e.encoded.clear();
        }
    }
    return e.text;
}

class SocialNetwork final : public sdk::ModuleBase<SocialNetworkSettings> {
public:
    SocialNetwork()
        : ModuleBase("social_network"),
          groups_{{
              {GW::Chat::CHANNEL_ALL, '!', "Local", "chat", IM_COL32(0xD8, 0xD4, 0xCC, 0xFF)},
              {GW::Chat::CHANNEL_GROUP, '#', "Party", "users", IM_COL32(0x5B, 0xA8, 0xF5, 0xFF)},
              {GW::Chat::CHANNEL_GUILD, '@', "Guild", "star", IM_COL32(0x7C, 0xD9, 0x92, 0xFF)},
              {GW::Chat::CHANNEL_ALLIANCE, '%', "Alliance", "globe", IM_COL32(0xF1, 0x9C, 0x5B, 0xFF)},
              {GW::Chat::CHANNEL_TRADE, '$', "Trade", "trade", IM_COL32(0xE5, 0x7B, 0xD5, 0xFF)},
              {kNewsChannel, 0, "News", "info", IM_COL32(0x5B, 0xC8, 0xF5, 0xFF)},
              {kInfoChannel, 0, "Infos", "info", IM_COL32(0xB0, 0xB8, 0xC4, 0xFF)},
          }},
          dungeon_(settings_.dungeon, [this] { RequestSave(); }),
          trade_(settings_.trade, [this] { RequestSave(); }),
          chat_filter_(settings_.chat_filter, [this] { RequestSave(); })
    {
    }

    void __cdecl Initialize() override
    {
        RebuildFilterLists();
        trade_.Initialize();
        chat_filter_.Initialize();
        // Chat filter: runs before the game logs the line and may block it.
        GW::UI::RegisterUIMessageCallback(
            &chat_entry_, GW::UI::UIMessage::kLogChatMessage,
            [this](GW::HookStatus* status, GW::UI::UIMessage, void* wparam, void*) {
                hidden_line_ = nullptr;
                if (status->blocked || !wparam) return;
                const auto* packet = static_cast<GW::UI::UIPacket::kLogChatMessage*>(wparam);
                if (!packet->message || !ShouldHide(packet->channel, packet->message)) return;
                if (settings_.chat.also_in_game) status->blocked = true;
                else hidden_line_ = packet->message;  // stays in the game's chat, not in ours
            },
            -0x100);
        // Every line that goes into the chat log, after the game's own filters; runs on the game thread.
        GW::UI::RegisterUIMessageCallback(
            &chat_entry_, GW::UI::UIMessage::kLogChatMessage,
            [this](GW::HookStatus* status, GW::UI::UIMessage, void* wparam, void*) {
                if (status->blocked || !wparam) return;
                const auto* packet = static_cast<GW::UI::UIPacket::kLogChatMessage*>(wparam);
                if (!packet->message || packet->message == hidden_line_.exchange(nullptr)) return;
                OnChatLine(packet->channel, packet->message);
            },
            0x100);
        // Whispers in both directions become private chats.
        GW::UI::RegisterUIMessageCallback(
            &whisper_entry_, GW::UI::UIMessage::kRecvWhisper,
            [this](GW::HookStatus* status, GW::UI::UIMessage, void* wparam, void*) {
                if (status->blocked || !wparam) return;
                const auto* packet = static_cast<GW::UI::UIPacket::kRecvWhisper*>(wparam);
                if (packet->from && packet->message) OnWhisper(packet->from, packet->message, false);
            },
            0x100);
        GW::UI::RegisterUIMessageCallback(
            &whisper_entry_, GW::UI::UIMessage::kSendChatMessage,
            [this](GW::HookStatus* status, GW::UI::UIMessage, void* wparam, void*) {
                if (status->blocked || !wparam) return;
                const auto* packet = static_cast<GW::UI::UIPacket::kSendChatMessage*>(wparam);
                last_send_ms_ = std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now().time_since_epoch()).count();
                // A whisper goes out as "Name,text.
                if (!packet->message || packet->message[0] != L'"') return;
                const std::wstring_view line(packet->message + 1);
                const size_t comma = line.find(L',');
                if (comma == std::wstring_view::npos || comma == 0) return;
                OnWhisper(std::wstring(line.substr(0, comma)), line.substr(comma + 1), true);
            },
            0x100);
    }

    void __cdecl Update(float) override
    {
        dungeon_.Update();
        trade_.Update();
        chat_filter_.Update();
    }

    void __cdecl DrawSettings() override
    {
        if (!ImGui::BeginTabBar("##sntabs")) return;
        if (ImGui::BeginTabItem(TR("Social Network"))) {
            ui::TextSecondary("%s", TR("Chats, friends and the Dungeon Finder. More options are in the module's own window."));
            ImGui::EndTabItem();
        }
        if (ImGui::BeginTabItem(TR("Chat"))) {
            DrawChatSettings();
            ImGui::EndTabItem();
        }
        if (ImGui::BeginTabItem(TR("Chat Filter"))) {
            chat_filter_.DrawSettings();
            ImGui::EndTabItem();
        }
        if (ImGui::BeginTabItem(TR("Dungeon Finder"))) {
            dungeon_.DrawSettings();
            ImGui::EndTabItem();
        }
        if (ImGui::BeginTabItem(TR("Trade"))) {
            trade_.DrawSettings();
            ImGui::EndTabItem();
        }
        ImGui::EndTabBar();
    }

    void OnSettingsLoaded() override
    {
        RebuildFilterLists();
        chat_filter_.SettingsLoaded();
    }

    void __cdecl Terminate() override
    {
        dungeon_.Terminate();
        trade_.Terminate();
        chat_filter_.Terminate();
        GW::UI::RemoveUIMessageCallback(&chat_entry_);
        GW::UI::RemoveUIMessageCallback(&whisper_entry_);
        chat_suggest::SetUsage(nullptr);
        SavePrivateChats(true);
    }

    void __cdecl Draw(bool* visible) override
    {
        window_visible_ = *visible;
        SavePrivateChats(false);
        trade_.SetShown(false);  // set again below while the trade view is drawn
        if (!*visible) return;
        f_ = ImGui::GetFontSize() / ui::kFontSize;
        ImGui::SetNextWindowSize(ImVec2(400 * f_, 600 * f_), ImGuiCond_FirstUseEver);
        if (settings_.compact) {
            const float w = CompactWidth();
            ImGui::SetNextWindowSizeConstraints(ImVec2(w, 200 * f_), ImVec2(w, FLT_MAX));
        }
        else {
            if (restore_width_) {
                const float w = settings_.expanded_width > 0 ? settings_.expanded_width : 400 * f_;
                ImGui::SetNextWindowSize(ImVec2(w, window_h_ > 0 ? window_h_ : 600 * f_), ImGuiCond_Always);
                restore_width_ = false;
            }
            ImGui::SetNextWindowSizeConstraints(ImVec2(300 * f_, 320 * f_), ImVec2(FLT_MAX, FLT_MAX));
        }
        if (!ImGui::Begin(TR("SocialNetwork##gwr"), visible, ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse)) {
            window_visible_ = false;
            ImGui::End();
            return;
        }
        window_h_ = ImGui::GetWindowHeight();
        if (settings_.compact) {
            Read();
            {
                std::scoped_lock lock(chat_mutex_);
                EnsureAccountLocked();
            }
            DrawCompact();
            ImGui::End();
            return;
        }
        const bool available = Read();
        {
            std::scoped_lock lock(chat_mutex_);
            EnsureAccountLocked();
        }
        if (show_dungeons_) {
            DrawDungeonView();
            ImGui::End();
            return;
        }
        if (show_trade_) {
            DrawTradeView();
            ImGui::End();
            return;
        }
        if (open_chat_ >= 0 || open_private_ >= 0) {
            // The chat icon column stays visible next to the open chat.
            int rail_group = -1;
            int rail_private = -1;
            if (ImGui::BeginChild("##rail", ImVec2(CompactWidth() - ImGui::GetStyle().WindowPadding.x, 0), ImGuiChildFlags_None, ImGuiWindowFlags_NoScrollbar)) DrawChatIcons(rail_group, rail_private);
            ImGui::EndChild();
            ImGui::SameLine();
            if (ImGui::BeginChild("##conversation", ImVec2(0, 0), ImGuiChildFlags_None, ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse)) DrawConversation();
            ImGui::EndChild();
            if (rail_group >= 0) OpenChat(rail_group);
            else if (rail_private >= 0) OpenPrivate(rail_private);
            ImGui::End();
            return;
        }
        DrawHeader(available);
        if (!available) {
            ImGui::Spacing();
            ui::TextSecondary("%s", TR("The friend list is available once you are in an outpost or explorable area."));
            ImGui::End();
            return;
        }
        if (!show_ignored_) DrawFilterChips();

        const float search_h = search_open_ ? ImGui::GetFrameHeight() + ImGui::GetStyle().ItemSpacing.y * 2 : 0.0f;
        const float footer_h = BottomBarHeight() + search_h;
        if (ImGui::BeginChild("##contacts", ImVec2(0, -footer_h), ImGuiChildFlags_None, ImGuiWindowFlags_None)) {
            const auto filter = static_cast<Filter>(settings_.filter);
            if (show_ignored_) DrawIgnoreList();
            else if (filter == Filter::Groups) DrawGroupRows();
            else if (filter == Filter::All) {
                bool above = DrawGroupRows(true);
                above = DrawPrivateRows() || above;
                if (above) SectionLabel(TR("Friends"));
                DrawFriendRows();
            }
            else DrawFriendRows();
        }
        ImGui::EndChild();

        if (search_open_) {
            ImGui::Spacing();
            if (focus_search_) {
                ImGui::SetKeyboardFocusHere();
                focus_search_ = false;
            }
            ui::SearchBox("##friendsearch", &search_, show_ignored_ ? TR("Search ignored players...") : TR("Search friends or type a name to add..."),
                          ImGui::GetContentRegionAvail().x);
        }
        DrawBottomBar();
        DrawPopups();
        ImGui::End();
    }

private:
    // Enter focuses the input line of an open conversation instead of opening the game's chat.
    // Only reached while no overlay text field has focus (the overlay swallows keys then).
    bool __cdecl WndProc(uint32_t message, uintptr_t wparam, intptr_t) override
    {
        if (message == WM_KEYDOWN && wparam == VK_RETURN) {
            swallow_enter_char_ = false;
            if (!window_visible_ || settings_.compact) return false;
            const int group = open_chat_;
            const bool group_open = group >= 0 && group < static_cast<int>(groups_.size()) && groups_[group].prefix != 0;
            if (!group_open && open_private_ < 0) return false;
            focus_input_ = true;
            swallow_enter_char_ = true;
            return true;
        }
        // Shift+1..7 switch to Local, Party, Guild, Alliance, Trade, News, Infos; Backspace jumps to the
        // topmost chat with unread messages. Neither focuses the input line, game keys keep working.
        if (message == WM_KEYDOWN && window_visible_ && !settings_.compact && !GW::Chat::GetIsTyping() && !(GetKeyState(VK_CONTROL) & 0x8000) && !(GetKeyState(VK_MENU) & 0x8000)) {
            if (wparam >= '1' && wparam <= '7' && (GetKeyState(VK_SHIFT) & 0x8000)) {
                const int index = static_cast<int>(wparam - '1');
                if (index < static_cast<int>(groups_.size())) {
                    OpenChat(index);
                    focus_input_ = false;
                    return true;
                }
            }
            else if (wparam == VK_BACK && !(GetKeyState(VK_SHIFT) & 0x8000)) {
                if (OpenFirstUnread()) return true;
            }
        }
        if (message == WM_CHAR && wparam == '\r' && swallow_enter_char_) {
            swallow_enter_char_ = false;
            return true;
        }
        return false;
    }

    bool swallow_enter_char_ = false;
    chat_suggest::State suggest_;  // command autocomplete of the chat input

    // Opens the topmost chat of the list with unread messages (group chats first, then private
    // chats by recency, as drawn). Returns whether there was one.
    bool OpenFirstUnread()
    {
        int group = -1;
        int priv = -1;
        {
            std::scoped_lock lock(chat_mutex_);
            for (int i = 0; i < static_cast<int>(groups_.size()); ++i) {
                if (groups_[i].unread > 0) { group = i; break; }
            }
            if (group < 0) {
                int64_t newest = -1;
                for (int i = 0; i < static_cast<int>(private_.size()); ++i) {
                    const PrivateChat& c = private_[i];
                    if (c.unread <= 0 || c.messages.empty()) continue;
                    if (c.messages.back().time > newest) { newest = c.messages.back().time; priv = i; }
                }
            }
        }
        if (group >= 0) OpenChat(group);
        else if (priv >= 0) OpenPrivate(priv);
        else return false;
        focus_input_ = false;
        return true;
    }

    // Chat filter state: lists and recent lines are used on the game thread and rebuilt from the settings.
    std::mutex filter_mutex_;
    std::vector<std::string> keywords_;
    std::vector<std::string> senders_;
    std::unordered_map<std::string, std::chrono::steady_clock::time_point> recent_;
    std::atomic<const wchar_t*> hidden_line_{nullptr};
    std::atomic<int64_t> last_send_ms_{-100000};

    // ---- chat filter ---------------------------------------------------------------------

    std::string Time(int64_t t) const { return ClockTime(t, settings_.chat.timestamp_seconds, settings_.chat.timestamp_12h); }

    void RebuildFilterLists()
    {
        auto keywords = SplitList(settings_.chat.keywords);
        auto senders = SplitList(settings_.chat.senders);
        std::scoped_lock lock(filter_mutex_);
        keywords_ = std::move(keywords);
        senders_ = std::move(senders);
    }

    // Game thread: whether the filter hides this line. Own lines are never hidden.
    bool ShouldHide(GW::Chat::Channel channel, const wchar_t* message)
    {
        const ChatSettings& c = settings_.chat;
        const bool announcement = chat_line::IsGuildAnnouncement(message);
        const bool news = chat_line::IsWorldNews(message);
        if (announcement) return c.hide_announcements;
        if (news) return c.hide_news;
        if (channel == GW::Chat::CHANNEL_TRADE && c.hide_trade) return true;
        if (!c.hide_duplicates && !c.hide_all_caps && !c.hide_keywords && !c.hide_senders) return false;
        // Only lines of players: the others (system, commands) have no sender.
        const auto parsed = chat_line::Parse(message);
        if (parsed.sender.empty()) return false;
        const wchar_t* me = GW::PlayerMgr::GetPlayerName(0);
        if (me && parsed.sender == me) return false;
        const std::string sender = text::ToLowerAscii(text::Narrow(parsed.sender));
        const std::string body = text::Narrow(parsed.text);
        if (body.empty()) return false;
        {
            std::scoped_lock lock(filter_mutex_);
            if (c.hide_senders && std::ranges::find(senders_, sender) != senders_.end()) return true;
            if (c.hide_keywords) {
                for (const std::string& k : keywords_) {
                    if (text::ContainsIgnoreCase(body, k)) return true;
                }
            }
        }
        if (c.hide_all_caps && MostlyUpperCase(body)) return true;
        if (c.hide_duplicates) {
            const auto now = std::chrono::steady_clock::now();
            const auto window = std::chrono::seconds(std::max(1, c.duplicate_seconds));
            std::scoped_lock lock(filter_mutex_);
            if (recent_.size() > 256) {
                std::erase_if(recent_, [&](const auto& kv) { return now - kv.second > window; });
            }
            auto& last = recent_[sender + '\n' + text::ToLowerAscii(body)];
            const bool repeat = last.time_since_epoch().count() != 0 && now - last < window;
            last = now;  // a line that keeps repeating stays hidden
            if (repeat) return true;
        }
        return false;
    }

    void DrawChatSettings()
    {
        ChatSettings& s = settings_.chat;
        bool c = false;
        bool lists = false;

        ImGui::SeparatorText(TR("Sound"));
        c |= ImGui::Checkbox(TR("Sound on private message"), &s.whisper_sound_on);
        ImGui::BeginDisabled(!s.whisper_sound_on);
        {
            const char* names[] = {TR("Uh-oh"), TR("Ao"), TR("Chime")};
            ImGui::SetNextItemWidth(160 * ImGui::GetFontSize() / ui::kFontSize);
            if (ImGui::Combo("##whispersound", &s.whisper_sound, names, 3)) {
                c = true;
                PlayWhisperSound(s.whisper_sound);
            }
            ImGui::SameLine();
            if (ImGui::Button(TR("Play"))) PlayWhisperSound(s.whisper_sound);
        }
        ImGui::EndDisabled();
        const auto channel_sound = [&](const char* label, const char* id, int* value) {
            const char* names[] = {TR("Off"), TR("Uh-oh"), TR("Ao"), TR("Chime")};
            ImGui::SetNextItemWidth(160 * ImGui::GetFontSize() / ui::kFontSize);
            if (ImGui::Combo(id, value, names, 4)) {
                c = true;
                if (*value > 0) PlayWhisperSound(*value - 1);
            }
            ImGui::SameLine();
            ImGui::TextUnformatted(label);
        };
        channel_sound(TR("Party chat"), "##partysound", &s.party_sound);
        channel_sound(TR("Guild chat"), "##guildsound", &s.guild_sound);
        channel_sound(TR("Alliance chat"), "##alliancesound", &s.alliance_sound);

        ImGui::SeparatorText(TR("Timestamps"));
        c |= ImGui::Checkbox(TR("Show timestamps"), &s.show_timestamps);
        ImGui::BeginDisabled(!s.show_timestamps);
        c |= ImGui::Checkbox(TR("Show seconds"), &s.timestamp_seconds);
        c |= ImGui::Checkbox(TR("12-hour clock"), &s.timestamp_12h);
        ImGui::EndDisabled();

        ImGui::SeparatorText(TR("Colors"));
        c |= ImGui::Checkbox(TR("Colored sender names"), &s.colored_names);
        c |= ImGui::Checkbox(TR("Tint bubbles by channel"), &s.tint_by_channel);
        c |= ImGui::Checkbox(TR("Custom bubble colors"), &s.custom_colors);
        ImGui::BeginDisabled(!s.custom_colors);
        c |= ui::ColorEdit(TR("Own bubble"), &s.own_bubble_color);
        c |= ui::ColorEdit(TR("Other bubbles"), &s.other_bubble_color);
        c |= ui::ColorEdit(TR("Text"), &s.text_color);
        ImGui::EndDisabled();

        ImGui::SeparatorText(TR("Spam"));
        c |= ImGui::Checkbox(TR("Hide repeated lines"), &s.hide_duplicates);
        if (s.hide_duplicates) {
            ImGui::SameLine();
            ImGui::SetNextItemWidth(110 * ImGui::GetFontSize() / ui::kFontSize);
            c |= ImGui::DragInt(TR("within##dupe"), &s.duplicate_seconds, 1.f, 1, 600, TR("%d s"), ImGuiSliderFlags_AlwaysClamp);
        }
        c |= ui::CheckboxHelp(TR("Hide lines in ALL CAPS"), &s.hide_all_caps, TR("Lines of at least 8 letters, 80 % or more of them upper case."));

        ImGui::SeparatorText(TR("Hide messages"));
        c |= ImGui::Checkbox(TR("Hide the Trade channel"), &s.hide_trade);
        c |= ImGui::Checkbox(TR("Hide world news"), &s.hide_news);
        c |= ui::CheckboxHelp(TR("Hide guild announcements"), &s.hide_announcements, TR("The guild's message of the day."));
        const auto list_box = [&](const char* id, std::string& value, const char* hint) {
            char buf[1024]{};
            strncpy_s(buf, value.c_str(), _TRUNCATE);
            if (ImGui::InputTextMultiline(id, buf, sizeof(buf), ImVec2(-FLT_MIN, ImGui::GetTextLineHeight() * 4.5f))) {
                value = buf;
                c = true;
                lists = true;
            }
            if (value.empty()) ui::TextSecondary("%s", hint);
        };
        lists |= ImGui::Checkbox(TR("Hide lines with these words"), &s.hide_keywords);
        c |= lists;
        if (s.hide_keywords) list_box("##keywords", s.keywords, TR("One word or phrase per line (or separated by commas)."));
        lists |= ImGui::Checkbox(TR("Hide these players"), &s.hide_senders);
        c |= lists;
        if (s.hide_senders) list_box("##senders", s.senders, TR("One character name per line (or separated by commas)."));
        c |= ui::CheckboxHelp(TR("Also hide in the game's chat"), &s.also_in_game,
                              TR("Off: hidden lines are only left out of the SocialNetwork chats and stay in the game's chat window."));
        ui::TextSecondary("%s", TR("Your own lines and whispers are never hidden."));

        if (lists) RebuildFilterLists();
        if (c) RequestSave();
    }

    // ---- group chat capture (game thread) ------------------------------------------------

    void OnChatLine(GW::Chat::Channel channel, const wchar_t* message)
    {
        // Guild announcements come in on another channel; they belong to the guild chat.
        // World news (Hall of Heroes winners, titles, favor of the gods) go to the News group.
        const bool announcement = chat_line::IsGuildAnnouncement(message);
        const bool news = chat_line::IsWorldNews(message);
        if (announcement) channel = GW::Chat::CHANNEL_GUILD;
        else if (news) channel = kNewsChannel;
        else if (channel == kNewsChannel || channel == kInfoChannel) return;
        const GW::Chat::Channel original_channel = channel;
        bool info = !announcement && !news && chat_line::IsGameInfo(message);
        if (info) channel = kInfoChannel;
        // Replies of chat commands and the game's own notices (/age, /deaths, emotes, warnings,
        // GWCA messages) arrive on channels without a chat of their own: show them as local lines.
        switch (channel) {
        case GW::Chat::CHANNEL_GWCA1:
        case GW::Chat::CHANNEL_GWCA2:
        case GW::Chat::CHANNEL_GWCA3:
        case GW::Chat::CHANNEL_EMOTE:
        case GW::Chat::CHANNEL_WARNING:
        case GW::Chat::CHANNEL_GLOBAL:
        case GW::Chat::CHANNEL_ADVISORY:
        case GW::Chat::CHANNEL_MODERATOR:
        case GW::Chat::CHANNEL_ALLIES:
            channel = GW::Chat::CHANNEL_ALL;
            break;
        default:
            break;
        }
        // Reply to a whisper ("<name> is not online"): belongs to that private chat, not to Local.
        if (!pending_whisper_.empty() && std::chrono::steady_clock::now() - pending_whisper_time_ < std::chrono::seconds(5)
            && channel == GW::Chat::CHANNEL_ALL && std::wstring_view(message).find(pending_whisper_) != std::wstring_view::npos
            && chat_line::Parse(message).sender.empty()) {
            ChatEntry e;
            e.encoded = message;
            e.time = static_cast<int64_t>(std::time(nullptr));
            std::scoped_lock lock(chat_mutex_);
            EnsureAccountLocked();
            const int pi = FindOrAddPrivateLocked(pending_whisper_);
            PrivateChat& chat = private_[pi];
            chat.messages.push_back(std::move(e));
            while (chat.messages.size() > kMaxMessages) chat.messages.pop_front();
            MarkDirtyLocked();
            pending_whisper_.clear();
            return;
        }
        const auto parsed = chat_line::Parse(message);
        // Other lines of the game without a sender (quest added, faction lost, ...) are notices too.
        // Emotes and local lines of players stay in Local.
        if (!info && !announcement && !news && channel == GW::Chat::CHANNEL_ALL && original_channel != GW::Chat::CHANNEL_EMOTE
            && parsed.sender.empty() && !(message[0] == 0x8102 && message[1] == 0xEFE)) {
            info = true;
            channel = kInfoChannel;
        }
        const auto it = std::ranges::find_if(groups_, [channel](const GroupChat& g) { return g.channel == channel; });
        if (it == groups_.end()) return;
        ChatEntry e;
        e.sender = text::Narrow(parsed.sender);
        e.text = text::Narrow(parsed.text);
        if (e.text.empty()) e.encoded = parsed.encoded_text;
        if (e.text.empty() && e.encoded.empty()) return;
        e.time = static_cast<int64_t>(std::time(nullptr));
        e.announcement = announcement;
        e.news = news || info;
        if (news || info) {
            // A sentence of the game with names in it: decode the whole line.
            e.sender.clear();
            e.text.clear();
            e.encoded = message;
        }
        const wchar_t* me = GW::PlayerMgr::GetPlayerName(0);
        e.own = !announcement && me && *me && !parsed.sender.empty() && parsed.sender == me;
        if (announcement) {
            e.source = message;
            if (e.text.empty()) {
                // Not plain text: let the game decode the whole line ("Guild announcement by ...").
                e.sender.clear();
                e.encoded = message;
            }
        }

        const int index = static_cast<int>(it - groups_.begin());
        std::scoped_lock lock(chat_mutex_);
        // Stored lines of this account come first, before the new one.
        EnsureAccountLocked();
        if (announcement) {
            // The game repeats the announcement (login, map changes); keep it once until it changes.
            const auto last = std::find_if(it->messages.rbegin(), it->messages.rend(), [](const ChatEntry& m) { return m.announcement; });
            if (last != it->messages.rend() && last->source == e.source) return;
        }
        it->messages.push_back(std::move(e));
        while (it->messages.size() > kMaxMessages) it->messages.pop_front();
        const bool reading = window_visible_ && open_chat_ == index;
        if (!it->messages.back().own && !reading) ++it->unread;
        if (PersistedChannel(it->channel)) MarkDirtyLocked();
        // NPC dialogue (a sender that is no player in the instance) stays silent.
        bool npc = false;
        if (!parsed.sender.empty()) {
            npc = true;
            for (uint32_t id = 0; id < 256; ++id) {
                const wchar_t* pn = GW::PlayerMgr::GetPlayerName(id);
                if (pn && *pn && parsed.sender == pn) { npc = false; break; }
            }
        }
        // Echo of a line you just sent: no sound either.
        const int64_t now_ms = std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now().time_since_epoch()).count();
        const bool just_sent = now_ms - last_send_ms_.load() < 1500;
        if (!it->messages.back().own && !announcement && !news && !info && !npc && !just_sent) {
            const ChatSettings& cs = settings_.chat;
            const int sound = channel == GW::Chat::CHANNEL_GROUP ? cs.party_sound
                            : channel == GW::Chat::CHANNEL_GUILD ? cs.guild_sound
                            : channel == GW::Chat::CHANNEL_ALLIANCE ? cs.alliance_sound : 0;
            if (sound > 0) PlayWhisperSound(sound - 1);
        }
    }

    // ---- private chats -------------------------------------------------------------------

    // Game thread: a whisper from (`own` false) or to (`own` true) `name`.
    void OnWhisper(std::wstring name, std::wstring_view message, bool own)
    {
        if (name.empty()) return;
        if (own) {
            pending_whisper_ = name;
            pending_whisper_time_ = std::chrono::steady_clock::now();
        }
        // Plain text normally; an encoded literal (0x107 ... 0x1) is unwrapped.
        const bool encoded = !message.empty() && message[0] >= 0x100 && message[0] < 0x110;
        const std::wstring body = encoded ? chat_line::Literal(message) : std::wstring(message);
        if (text::Trim(text::Narrow(body)).empty()) return;
        ChatEntry e;
        e.own = own;
        e.sender = own ? kOwnSender : text::Narrow(name);
        e.text = text::Narrow(body);
        e.time = static_cast<int64_t>(std::time(nullptr));

        // The game echoes a sent whisper back as a received one from the recipient: that echo is
        // not a new message, drop it (only once per sent line, shortly after sending).
        const auto now = std::chrono::steady_clock::now();
        if (own) {
            echo_name_ = name;
            echo_text_ = e.text;
            echo_time_ = now;
        }
        else if (!echo_text_.empty() && now - echo_time_ < std::chrono::seconds(5) && SameName(echo_name_, name)
                 && echo_text_ == e.text) {
            echo_text_.clear();
            return;
        }

        std::scoped_lock lock(chat_mutex_);
        EnsureAccountLocked();
        const int index = FindOrAddPrivateLocked(name);
        PrivateChat& chat = private_[index];
        chat.messages.push_back(std::move(e));
        while (chat.messages.size() > kMaxMessages) chat.messages.pop_front();
        const bool reading = window_visible_ && open_private_ == index;
        if (!own && !reading) ++chat.unread;
        MarkDirtyLocked();
        // Incoming private message: audible notification.
        if (!own && settings_.chat.whisper_sound_on) PlayWhisperSound(settings_.chat.whisper_sound);
    }

    // Notification sounds, synthesized in memory (16-bit mono PCM) and played asynchronously.
    // 0: ICQ-style "uh-oh" (two descending tones), 1: "ao" (rising then falling, with vibrato), 2: soft chime.
    static void PlayWhisperSound(int which)
    {
        which = std::clamp(which, 0, 2);
        static const std::array<std::vector<unsigned char>, 3> wavs = [] {
            constexpr int kRate = 22050;
            std::array<std::vector<unsigned char>, 3> result;
            for (int v = 0; v < 3; ++v) {
                std::vector<short> pcm;
                // Pitch glide f0 -> f1 over `sec`; `vibrato` Hz-deviation at 9 Hz; `harm` adds the octave.
                auto tone = [&](double f0, double f1, double sec, double vibrato = 0, double harm = 0, double peak = 0.5) {
                    const int n = static_cast<int>(sec * kRate);
                    double phase = 0;
                    for (int i = 0; i < n; ++i) {
                        const double t = static_cast<double>(i) / n;
                        double f = f0 + (f1 - f0) * t;
                        if (vibrato > 0) f += vibrato * std::sin(6.28318530717959 * 9.0 * t * sec);
                        phase += 6.28318530717959 * f / kRate;
                        const double env = std::min({1.0, t * 12.0, (1.0 - t) * 6.0});
                        pcm.push_back(static_cast<short>((std::sin(phase) + harm * std::sin(2 * phase)) * env * peak * 18000 / (1 + harm)));
                    }
                };
                auto silence = [&](double sec) { pcm.insert(pcm.end(), static_cast<size_t>(sec * kRate), 0); };
                if (v == 0) {
                    tone(660, 640, 0.13);  // "uh"
                    silence(0.04);
                    tone(500, 420, 0.22);  // "oh"
                } else if (v == 1) {
                    tone(330, 560, 0.12, 12, 0.5);  // "a" rising
                    tone(560, 300, 0.26, 18, 0.5);  // "o" falling
                } else {
                    tone(880, 880, 0.10, 0, 0.3);
                    tone(1320, 1320, 0.28, 0, 0.3);
                }
                const uint32_t data = static_cast<uint32_t>(pcm.size() * 2);
                std::vector<unsigned char>& out = result[v];
                auto put32 = [&](uint32_t x) { for (int i = 0; i < 4; ++i) out.push_back(static_cast<unsigned char>(x >> (8 * i))); };
                auto put16 = [&](uint16_t x) { for (int i = 0; i < 2; ++i) out.push_back(static_cast<unsigned char>(x >> (8 * i))); };
                auto tag = [&](const char* t) { out.insert(out.end(), t, t + 4); };
                tag("RIFF"); put32(36 + data); tag("WAVE"); tag("fmt "); put32(16);
                put16(1); put16(1); put32(kRate); put32(kRate * 2); put16(2); put16(16);
                tag("data"); put32(data);
                for (short smp : pcm) put16(static_cast<uint16_t>(smp));
            }
            return result;
        }();
        PlaySoundA(reinterpret_cast<LPCSTR>(wavs[which].data()), nullptr, SND_MEMORY | SND_ASYNC | SND_NODEFAULT);
    }

    int FindOrAddPrivateLocked(const std::wstring& name)
    {
        for (int i = 0; i < static_cast<int>(private_.size()); ++i) {
            if (SameName(private_[i].name, name)) return i;
        }
        PrivateChat chat;
        chat.name = name;
        chat.name_utf8 = text::Narrow(name);
        private_.push_back(std::move(chat));
        return static_cast<int>(private_.size()) - 1;
    }

    void MarkDirtyLocked()
    {
        dirty_ = true;
        last_change_ = std::chrono::steady_clock::now();
    }

    // Loads the private chats of the account that is logged in, once it is known or changes.
    void EnsureAccountLocked()
    {
        const GW::CharContext* ctx = GW::GetCharContext();
        if (!ctx) return;
        std::wstring account = FixedName(ctx->player_email, std::size(ctx->player_email));
        if (account.empty() || SameName(account, account_)) return;
        const bool switched = !account_.empty();
        if (switched && dirty_) WritePrivateChats(SnapshotLocked());
        account_ = std::move(account);
        open_private_ = -1;
        // Whispers caught before the account was known stay and are merged in.
        std::vector<PrivateChat> early = std::move(private_);
        private_.clear();
        StoredChats stored;
        std::string error;
        if (json::ReadFile(PrivateChatFile(account_), stored, &error)) {
            for (const StoredChat& sc : stored.chats) {
                if (sc.name.empty()) continue;
                PrivateChat chat;
                chat.name_utf8 = sc.name;
                chat.name = text::Widen(sc.name);
                chat.unread = sc.unread;
                for (const StoredLine& line : sc.lines) {
                    ChatEntry e;
                    e.own = line.own;
                    e.sender = line.own ? kOwnSender : sc.name;
                    e.text = line.text;
                    e.time = line.time;
                    chat.messages.push_back(std::move(e));
                }
                private_.push_back(std::move(chat));
            }
        }
        for (PrivateChat& chat : early) {
            PrivateChat& into = private_[FindOrAddPrivateLocked(chat.name)];
            into.unread += chat.unread;
            for (ChatEntry& e : chat.messages) into.messages.push_back(std::move(e));
            while (into.messages.size() > kMaxMessages) into.messages.pop_front();
        }
        // Party, guild and alliance: the stored lines go before those caught before the account
        // was known; after a switch of account the lines of the other account go away.
        bool early_group_lines = false;
        for (GroupChat& g : groups_) {
            if (!PersistedChannel(g.channel)) continue;
            if (switched) {
                g.messages.clear();
                g.unread = 0;
            }
            early_group_lines = early_group_lines || !g.messages.empty();
            const auto sg = std::ranges::find_if(stored.groups, [&g](const StoredGroup& s) { return s.channel == g.name; });
            if (sg == stored.groups.end()) continue;
            std::deque<ChatEntry> loaded;
            for (const StoredGroupLine& line : sg->lines) {
                ChatEntry e;
                e.sender = line.sender;
                e.text = line.text;
                e.encoded = FromHex(line.encoded);
                e.source = FromHex(line.source);
                e.own = line.own;
                e.announcement = line.announcement;
                e.time = line.time;
                if (e.text.empty() && e.encoded.empty()) continue;
                loaded.push_back(std::move(e));
            }
            g.messages.insert(g.messages.begin(), std::make_move_iterator(loaded.begin()), std::make_move_iterator(loaded.end()));
            while (g.messages.size() > kMaxMessages) g.messages.pop_front();
            g.unread += std::min(sg->unread, static_cast<int>(loaded.size()));
        }
        dirty_ = !early.empty() || early_group_lines;
    }

    std::pair<std::filesystem::path, StoredChats> SnapshotLocked() const
    {
        StoredChats stored;
        for (const PrivateChat& chat : private_) {
            if (chat.messages.empty()) continue;
            StoredChat sc;
            sc.name = chat.name_utf8;
            sc.unread = chat.unread;
            for (const ChatEntry& e : chat.messages) sc.lines.push_back({e.own, e.time, e.text});
            stored.chats.push_back(std::move(sc));
        }
        for (const GroupChat& g : groups_) {
            if (!PersistedChannel(g.channel) || g.messages.empty()) continue;
            StoredGroup sg;
            sg.channel = g.name;
            const size_t first = g.messages.size() > kStoredGroupLines ? g.messages.size() - kStoredGroupLines : 0;
            for (size_t i = first; i < g.messages.size(); ++i) {
                const ChatEntry& e = g.messages[i];
                sg.lines.push_back({e.sender, e.text, e.text.empty() ? ToHex(e.encoded) : std::string(), ToHex(e.source), e.own,
                                    e.announcement, e.time});
            }
            sg.unread = std::min(g.unread, static_cast<int>(sg.lines.size()));
            stored.groups.push_back(std::move(sg));
        }
        return {PrivateChatFile(account_), std::move(stored)};
    }

    static void WritePrivateChats(const std::pair<std::filesystem::path, StoredChats>& snapshot)
    {
        std::error_code ec;
        std::filesystem::create_directories(snapshot.first.parent_path(), ec);
        if (!json::WriteFile(snapshot.first, snapshot.second)) {
            sdk::Log(sdk::LogLevel::Warn, "friends", "could not save private chats to {}", snapshot.first.string());
        }
    }

    // Writes changed private chats a moment after the last change (`now`: right away).
    void SavePrivateChats(bool now)
    {
        std::pair<std::filesystem::path, StoredChats> snapshot;
        {
            std::scoped_lock lock(chat_mutex_);
            if (!dirty_ || account_.empty()) return;
            if (!now && std::chrono::steady_clock::now() - last_change_ < kSaveDelay) return;
            snapshot = SnapshotLocked();
            dirty_ = false;
        }
        WritePrivateChats(snapshot);
    }

    const Contact* FindFriend(std::wstring_view name) const
    {
        for (const Contact& c : friends_) {
            if (SameName(c.charname, name) || SameName(c.alias, name)) return &c;
        }
        return nullptr;
    }

    // ---- friend list snapshot ------------------------------------------------------------

    // Snapshot of the game's friend list; false while there is none (character select, loading).
    bool Read()
    {
        friends_.clear();
        ignored_.clear();
        const GW::FriendList* list = GW::FriendListMgr::GetFriendList();
        if (!list || !list->friends.valid()) return false;
        my_status_ = list->player_status;
        for (const GW::Friend* f : list->friends) {
            if (!f) continue;
            if (f->type != GW::FriendType::Friend && f->type != GW::FriendType::Ignore) continue;
            Contact c;
            std::memcpy(c.uuid.data(), f->uuid, c.uuid.size());
            c.status = f->status;
            c.alias = FixedName(f->alias, std::size(f->alias));
            c.charname = FixedName(f->charname, std::size(f->charname));
            c.alias_utf8 = text::Narrow(c.alias);
            c.charname_utf8 = text::Narrow(c.charname);
            c.zone_id = f->zone_id;
            if (c.alias.empty() && c.charname.empty()) continue;
            (f->type == GW::FriendType::Friend ? friends_ : ignored_).push_back(std::move(c));
        }
        const auto by_name = [](const Contact& a, const Contact& b) {
            if (a.Online() != b.Online()) return a.Online();
            return text::ToLowerAscii(a.DisplayName()) < text::ToLowerAscii(b.DisplayName());
        };
        std::ranges::sort(friends_, by_name);
        std::ranges::sort(ignored_, by_name);
        return true;
    }

    [[nodiscard]] bool Matches(const Contact& c) const
    {
        if (search_.empty()) return true;
        return text::ContainsIgnoreCase(c.alias_utf8, search_) || text::ContainsIgnoreCase(c.charname_utf8, search_);
    }

    // ---- header: title, own status, add friend --------------------------------------------

    void DrawHeader(bool available)
    {
        const float icon = ImGui::GetFrameHeight() * 1.15f;
        if (show_ignored_) {
            if (ui::IconButton("##back", "arrow-left", icon, TR("Back to friends"))) show_ignored_ = false;
            ImGui::SameLine();
        }
        ImGui::AlignTextToFramePadding();
        ui::Heading(show_ignored_ ? TR("Ignored") : TR("Chats"), ui::kFontSizeTitle);
        const ImGuiStyle& style = ImGui::GetStyle();
        if (!available || show_ignored_) {
            ImGui::SameLine();
            ImGui::SetCursorPosX(ImGui::GetCursorPosX() + std::max(0.0f, ImGui::GetContentRegionAvail().x - icon));
            DrawMinimizeButton(icon);
            return;
        }

        // Chat commands, own status pill, "+" (add friend) and minimise on the right, like a messenger's top bar.
        const char* status = StatusName(my_status_);
        const float dot = 8 * f_;
        const float pill_w = ImGui::CalcTextSize(status).x + dot + style.FramePadding.x * 3;
        ImGui::SameLine();
        ImGui::SetCursorPosX(ImGui::GetCursorPosX() + std::max(0.0f, ImGui::GetContentRegionAvail().x - icon - pill_w - icon - icon - icon - icon - icon - icon - icon - style.ItemSpacing.x * 8));
        if (ui::IconButton("##quickcmds", "chat", icon, TR("Chat commands"), ImGui::IsPopupOpen("##quickcmdspopup"))) ImGui::OpenPopup("##quickcmdspopup");
        DrawQuickCommands();
        ImGui::SameLine();
        if (ui::IconButton("##dungeonfinder", "compass", icon, TR("Dungeon Finder"))) {
            show_trade_ = false;
            show_dungeons_ = true;
        }
        ImGui::SameLine();
        if (ui::IconButton("##tradechat", "trade", icon, TR("Trade chat (Kamadan)"))) {
            show_dungeons_ = false;
            show_trade_ = true;
        }
        ImGui::SameLine();
        const ImVec2 pos = ImGui::GetCursorScreenPos();
        const ImVec2 size(pill_w, icon);
        if (ImGui::InvisibleButton("##mystatus", size)) ImGui::OpenPopup("##statuspopup");
        const bool hovered = ImGui::IsItemHovered();
        if (hovered) ImGui::SetTooltip("%s", TR("Your status"));
        auto* draw = ImGui::GetWindowDrawList();
        draw->AddRectFilled(pos, ImVec2(pos.x + size.x, pos.y + size.y), hovered ? ui::color::SurfaceHover : ui::color::SurfaceRaised, size.y * 0.5f);
        const float cy = pos.y + size.y * 0.5f;
        draw->AddCircleFilled(ImVec2(pos.x + style.FramePadding.x + dot * 0.5f, cy), dot * 0.5f, StatusColor(my_status_));
        draw->AddText(ImVec2(pos.x + style.FramePadding.x * 2 + dot, cy - ImGui::GetFontSize() * 0.5f), ui::color::Text, status);

        ImGui::SameLine();
        // With a player targeted the whisper and "+" buttons act on that player right away,
        // otherwise they ask for a name.
        const std::string target = TargetedPlayer();
        const std::string whisper_tip = target.empty() ? std::string(TR("Send a message (target a player to write them directly)")) : TRF("Send {} a message", target);
        if (ui::IconButton("##whisper", "send", icon, whisper_tip.c_str(), !target.empty(), ui::color::Accent)) {
            if (!target.empty()) OpenPrivateWith(text::Widen(target));
            else OpenNamePopup(NamePopup::Whisper, search_);
        }
        ImGui::SameLine();
        const std::string add_tip = target.empty() ? std::string(TR("Add friend (target a player to add them directly)")) : TRF("Add {} as friend", target);
        if (ui::IconButton("##addfriend", "user-plus", icon, add_tip.c_str(), !target.empty(), ui::color::Accent)) {
            if (!target.empty()) AddFriend(target);
            else OpenNamePopup(NamePopup::AddFriend, search_);
        }
        ImGui::SameLine();
        const std::string invite_tip = target.empty() ? std::string(TR("Invite to party (target a player to invite them directly)")) : TRF("Invite {} to party", target);
        if (ui::IconButton("##invitetarget", "users", icon, invite_tip.c_str(), !target.empty(), ui::color::Accent)) {
            if (!target.empty()) InvitePlayer(text::Widen(target), target);
            else OpenNamePopup(NamePopup::Invite, search_);
        }
        ImGui::SameLine();
        const std::string trade_tip = target.empty() ? std::string(TR("Trade (target a player to trade with them directly)")) : TRF("Trade with {}", target);
        if (ui::IconButton("##tradetarget", "trade", icon, trade_tip.c_str(), !target.empty(), ui::color::Accent)) {
            if (!target.empty()) TradeWithPlayer(target);
            else OpenNamePopup(NamePopup::Trade, search_);
        }
        ImGui::SameLine();
        DrawMinimizeButton(icon);

        if (ImGui::BeginPopup("##statuspopup")) {
            for (const auto s : {GW::FriendStatus::Online, GW::FriendStatus::Away, GW::FriendStatus::DND, GW::FriendStatus::Offline}) {
                ImGui::PushID(static_cast<int>(s));
                const ImVec2 p = ImGui::GetCursorScreenPos();
                if (ImGui::Selectable("##s", s == my_status_, 0, ImVec2(140 * f_, 0))) SetStatus(s);
                ImGui::GetWindowDrawList()->AddCircleFilled(ImVec2(p.x + dot * 0.5f + 2 * f_, p.y + ImGui::GetTextLineHeight() * 0.5f), dot * 0.5f, StatusColor(s));
                ImGui::GetWindowDrawList()->AddText(ImVec2(p.x + dot + 8 * f_, p.y), ui::color::Text, StatusName(s));
                ImGui::PopID();
            }
            ImGui::EndPopup();
        }
    }

    static std::string ShownCommand(const QuickCommand& q) { return q.shown ? std::string(q.shown) : std::string("/") + q.send; }

    // One row: name of the command on the left, the command itself muted on the right; a click
    // sends it and counts the use.
    void DrawCommandRow(const QuickCommand& q, float w)
    {
        const std::string shown = ShownCommand(q);
        ImGui::PushID(q.send);
        const ImVec2 p = ImGui::GetCursorScreenPos();
        if (ImGui::Selectable("##q", false, 0, ImVec2(w, 0))) {
            game_util::QueueChat('/', text::Widen(q.send));
            ++settings_.command_uses[q.send];
            RequestSave();
        }
        auto* draw = ImGui::GetWindowDrawList();
        draw->AddText(p, ui::color::Text, TR(q.label));
        draw->AddText(ImVec2(p.x + w - ImGui::CalcTextSize(shown.c_str()).x, p.y), ui::color::TextMuted, shown.c_str());
        ImGui::PopID();
    }

    static float CommandRowWidth(const std::vector<const QuickCommand*>& list, float gap)
    {
        float label_w = 0, cmd_w = 0;
        for (const QuickCommand* q : list) {
            label_w = std::max(label_w, ImGui::CalcTextSize(TR(q->label)).x);
            cmd_w = std::max(cmd_w, ImGui::CalcTextSize(ShownCommand(*q).c_str()).x);
        }
        return label_w + gap + cmd_w;
    }

    // The three commands sent most often from the menu, topped up with defaults while fewer were used.
    std::vector<const QuickCommand*> MostUsedCommands() const
    {
        std::vector<std::pair<int, const QuickCommand*>> used;
        for (const auto& q : kQuickCommands) {
            const auto it = settings_.command_uses.find(q.send);
            if (it != settings_.command_uses.end() && it->second > 0) used.emplace_back(it->second, &q);
        }
        std::ranges::stable_sort(used, [](const auto& a, const auto& b) { return a.first > b.first; });
        std::vector<const QuickCommand*> top;
        for (const auto& [count, q] : used) {
            if (top.size() < 3) top.push_back(q);
        }
        for (const std::string_view name : kDefaultTopCommands) {
            if (top.size() >= 3) break;
            for (const auto& q : kQuickCommands) {
                if (name == q.send && std::ranges::find(top, &q) == top.end()) {
                    top.push_back(&q);
                    break;
                }
            }
        }
        return top;
    }

    // Drop-down under the speech bubble: the three most used commands on top, below them the
    // groups (Gestures, Social, Actions, ...) as sub menus with every command.
    void DrawQuickCommands()
    {
        if (!ImGui::BeginPopup("##quickcmdspopup")) return;
        const float gap = 24 * f_;
        const auto top = MostUsedCommands();
        ImGui::TextDisabled("%s", TR("Most used"));
        const float top_w = std::max(CommandRowWidth(top, gap), 180 * f_);
        for (const QuickCommand* q : top) DrawCommandRow(*q, top_w);
        ImGui::Separator();
        for (const auto& g : kCommandGroups) {
            std::vector<const QuickCommand*> list;
            for (const auto& q : kQuickCommands) {
                if (q.group == g.group) list.push_back(&q);
            }
            if (list.empty() || !ImGui::BeginMenu(TR(g.name))) continue;
            const float w = CommandRowWidth(list, gap);
            for (const QuickCommand* q : list) DrawCommandRow(*q, w);
            ImGui::EndMenu();
        }
        ImGui::EndPopup();
    }

    struct Avatar {
        std::string_view icon;
        ImU32 icon_color;
        ImU32 background;
        ImU32 dot = 0;                 // status dot, 0 = none
        const char* glyph = nullptr;  // drawn instead of the icon ("?" for players who are no friends)
    };

    // ---- compact column: only the chat avatars with their unread counts ----------------------

    // Shrinks the window to the avatar column; returns whether it did.
    bool DrawMinimizeButton(float icon)
    {
        if (!ui::IconButton("##minimize", "panel-collapse", icon, TR("Minimize to chat icons"))) return false;
        settings_.expanded_width = ImGui::GetWindowWidth();
        settings_.compact = true;
        open_chat_ = -1;
        open_private_ = -1;
        RequestSave();
        return true;
    }

    void Expand()
    {
        settings_.compact = false;
        restore_width_ = true;
        RequestSave();
    }

    float CompactAvatarRadius() const { return 20 * f_; }
    float CompactWidth() const { return CompactAvatarRadius() * 2 + 16 * f_ + ImGui::GetStyle().WindowPadding.x * 2; }

    // One avatar of the column with the unread badge on its top right; returns whether it was clicked.
    bool CompactItem(const char* id, const Avatar& avatar, const std::string& name, int unread, bool selected = false)
    {
        const float w = ImGui::GetContentRegionAvail().x;
        const float h = CompactAvatarRadius() * 2 + 10 * f_;
        const ImVec2 pos = ImGui::GetCursorScreenPos();
        const bool clicked = ImGui::InvisibleButton(id, ImVec2(w, h));
        const bool hovered = ImGui::IsItemHovered();
        auto* draw = ImGui::GetWindowDrawList();
        if (hovered || selected) draw->AddRectFilled(pos, ImVec2(pos.x + w, pos.y + h), ui::color::SurfaceHover, 6 * f_);
        const float r = CompactAvatarRadius();
        const ImVec2 center(pos.x + w * 0.5f, pos.y + h * 0.5f);
        DrawAvatar(draw, center, r, avatar);
        if (unread > 0) {
            const std::string count = unread > 99 ? "99+" : std::to_string(unread);
            const float small_size = ui::kFontSizeSmall * f_;
            const ImVec2 ts = ImGui::GetFont()->CalcTextSizeA(small_size, FLT_MAX, 0, count.c_str());
            const float bh = small_size + 6 * f_;
            const float bw = std::max(bh, ts.x + 10 * f_);
            const float right = std::min(pos.x + w, center.x + r + bw * 0.35f);
            const ImVec2 b0(right - bw, center.y - r - 2 * f_);
            draw->AddRectFilled(ImVec2(b0.x - 2 * f_, b0.y - 2 * f_), ImVec2(b0.x + bw + 2 * f_, b0.y + bh + 2 * f_), ui::color::Surface, (bh + 4 * f_) * 0.5f);
            draw->AddRectFilled(b0, ImVec2(b0.x + bw, b0.y + bh), ui::color::Success, bh * 0.5f);
            draw->AddText(ImGui::GetFont(), small_size, ImVec2(b0.x + (bw - ts.x) * 0.5f, b0.y + (bh - small_size) * 0.5f), ui::color::OnAccent, count.c_str());
        }
        if (hovered) {
            if (unread > 0) ImGui::SetTooltip("%s", TRF("{} ({} new)", name, unread).c_str());
            else ImGui::SetTooltip("%s", name.c_str());
        }
        return clicked;
    }

    void DrawCompact()
    {
        const float icon = ImGui::GetFrameHeight() * 1.15f;
        ImGui::SetCursorPosX(ImGui::GetCursorPosX() + std::max(0.0f, (ImGui::GetContentRegionAvail().x - icon) * 0.5f));
        if (ui::IconButton("##expand", "panel-expand", icon, TR("Show chats"))) {
            Expand();
            return;
        }
        ImGui::Spacing();

        int open_group = -1;
        int open_private = -1;
        if (ImGui::BeginChild("##compact", ImVec2(0, 0), ImGuiChildFlags_None, ImGuiWindowFlags_NoScrollbar)) DrawChatIcons(open_group, open_private);
        ImGui::EndChild();
        if (open_group < 0 && open_private < 0) return;
        Expand();
        if (open_group >= 0) OpenChat(open_group);
        else OpenPrivate(open_private);
    }

    // The avatar column: every group chat and every private chat with messages. Reports the clicked one;
    // the chat that is open is highlighted.
    void DrawChatIcons(int& open_group, int& open_private)
    {
        std::scoped_lock lock(chat_mutex_);
        for (int i = 0; i < static_cast<int>(groups_.size()); ++i) {
            const GroupChat& g = groups_[i];
            ImGui::PushID(i);
            if (CompactItem("##group", Avatar{g.icon, g.color, ui::WithAlpha(g.color, 0.16f)}, TR(g.name), g.unread, open_chat_ == i)) open_group = i;
            ImGui::PopID();
        }
        std::vector<int> order;
        for (int i = 0; i < static_cast<int>(private_.size()); ++i) {
            if (!private_[i].messages.empty()) order.push_back(i);
        }
        std::ranges::sort(order, [this](int a, int b) { return private_[a].messages.back().time > private_[b].messages.back().time; });
        if (!order.empty()) {
            const ImVec2 p = ImGui::GetCursorScreenPos();
            const float w = ImGui::GetContentRegionAvail().x;
            ImGui::GetWindowDrawList()->AddLine(ImVec2(p.x + 6 * f_, p.y + 3 * f_), ImVec2(p.x + w - 6 * f_, p.y + 3 * f_), ui::color::Hairline);
            ImGui::Dummy(ImVec2(0, 6 * f_));
        }
        for (const int i : order) {
            const PrivateChat& chat = private_[i];
            const Contact* contact = FindFriend(chat.name);
            ImGui::PushID("##private");
            ImGui::PushID(i);
            if (CompactItem("##chat", PartnerAvatar(contact), contact ? contact->DisplayName() : chat.name_utf8, chat.unread, open_private_ == i)) open_private = i;
            ImGui::PopID();
            ImGui::PopID();
        }
    }

    void DrawFilterChips()
    {
        const int online = static_cast<int>(std::ranges::count_if(friends_, [](const Contact& c) { return c.Online(); }));
        const int total = static_cast<int>(friends_.size());
        int unread = 0;
        {
            std::scoped_lock lock(chat_mutex_);
            for (const auto& g : groups_) unread += g.unread;
        }
        const auto chip = [&](Filter f, const char* label, int count) {
            if (ui::Chip(label, settings_.filter == static_cast<int>(f), count)) {
                settings_.filter = static_cast<int>(f);
                RequestSave();
            }
        };
        chip(Filter::All, TR("All"), -1);
        ImGui::SameLine();
        chip(Filter::Online, TR("Online"), online);
        ImGui::SameLine();
        chip(Filter::Offline, TR("Offline"), total - online);
        ImGui::SameLine();
        chip(Filter::Groups, TR("Groups"), unread > 0 ? unread : -1);
        ImGui::Spacing();
    }

    void SectionLabel(const char* label)
    {
        ImGui::Dummy(ImVec2(0, 4 * f_));
        ImGui::PushStyleColor(ImGuiCol_Text, ui::ToVec4(ui::color::TextMuted));
        ImGui::TextUnformatted(label);
        ImGui::PopStyleColor();
    }

    // ---- rows --------------------------------------------------------------------------------

    // Round avatar like a messenger's profile picture.
    void DrawAvatar(ImDrawList* draw, ImVec2 center, float r, const Avatar& avatar) const
    {
        draw->AddCircleFilled(center, r, avatar.background);
        if (avatar.glyph) {
            const auto& fonts = ui::GetFonts();
            ImFont* font = fonts.bold ? fonts.bold : ImGui::GetFont();
            const float size = r * 1.1f;
            const ImVec2 ts = font->CalcTextSizeA(size, FLT_MAX, 0, avatar.glyph);
            draw->AddText(font, size, ImVec2(center.x - ts.x * 0.5f, center.y - ts.y * 0.5f), avatar.icon_color, avatar.glyph);
        }
        else {
            ui::DrawIcon(draw, avatar.icon, center, r * 1.1f, avatar.icon_color);
        }
        if (avatar.dot) {
            const ImVec2 dot(center.x + r * 0.72f, center.y + r * 0.72f);
            draw->AddCircleFilled(dot, 6.5f * f_, ui::color::Surface);
            draw->AddCircleFilled(dot, 4.5f * f_, avatar.dot);
        }
    }

    // Avatar of a private chat partner: the friend's with status dot, or a "?" for anyone else.
    static Avatar PartnerAvatar(const Contact* contact)
    {
        if (contact) return Avatar{"user", ui::color::TextMuted, ui::color::SurfaceRaised, StatusColor(contact->status)};
        return Avatar{"", ui::color::TextSecondary, ui::color::SurfaceRaised, 0, "?"};
    }

    float RowHeight() const { return 58 * f_; }
    float RowButtonSize() const { return ImGui::GetFrameHeight() * 1.15f; }
    float ButtonsWidth(int buttons) const { return buttons * RowButtonSize() + (buttons - 1) * 2 * f_ + 6 * f_; }

    // Draws avatar, title and subtitle of one row and keeps `right_w` free on the right; leaves
    // the cursor where the first row button goes.
    void BeginRow(const std::string& title, const std::string& subtitle, const Avatar& avatar, float right_w)
    {
        const float h = RowHeight();
        const float w = ImGui::GetContentRegionAvail().x;
        const ImVec2 pos = ImGui::GetCursorScreenPos();
        const ImVec2 end(pos.x + w, pos.y + h);
        auto* draw = ImGui::GetWindowDrawList();
        if (ImGui::IsWindowHovered() && ImGui::IsMouseHoveringRect(pos, end)) draw->AddRectFilled(pos, end, ui::color::SurfaceHover, 6 * f_);

        const float r = 20 * f_;
        const ImVec2 center(pos.x + 8 * f_ + r, pos.y + h * 0.5f);
        DrawAvatar(draw, center, r, avatar);

        const float text_x = center.x + r + 12 * f_;
        const float text_right = end.x - right_w - 6 * f_;
        const auto& fonts = ui::GetFonts();
        const float name_size = ui::kFontSize * f_;
        const float sub_size = ui::kFontSizeSmall * f_;
        const float text_h = name_size + 4 * f_ + sub_size;
        const float ty = pos.y + (h - text_h) * 0.5f;
        draw->PushClipRect(ImVec2(text_x, pos.y), ImVec2(std::max(text_x, text_right), end.y), true);
        draw->AddText(fonts.bold ? fonts.bold : ImGui::GetFont(), name_size, ImVec2(text_x, ty), ui::color::Text, title.c_str());
        draw->AddText(ImGui::GetFont(), sub_size, ImVec2(text_x, ty + name_size + 4 * f_), ui::color::TextSecondary, subtitle.c_str());
        draw->PopClipRect();

        // Hairline between rows, starting under the text like in a messenger list.
        draw->AddLine(ImVec2(text_x, end.y - 0.5f), ImVec2(end.x, end.y - 0.5f), ui::color::Hairline, 1.0f);

        ImGui::SetCursorScreenPos(ImVec2(end.x - right_w, pos.y + (h - RowButtonSize()) * 0.5f));
        row_pos_ = pos;
        row_size_ = ImVec2(w, h);
    }

    void BeginContactRow(const Contact& c, const std::string& subtitle, int buttons, bool ignored)
    {
        const Avatar avatar = ignored ? Avatar{"ban", ui::color::Error, ui::color::SurfaceRaised}
                                      : Avatar{"user", ui::color::TextMuted, ui::color::SurfaceRaised, StatusColor(c.status)};
        BeginRow(c.DisplayName(), subtitle, avatar, ButtonsWidth(buttons));
    }

    // Moves below the row; the row's own Dummy keeps the rows flush (no item spacing).
    void EndRow()
    {
        ImGui::SetCursorScreenPos(row_pos_);
        ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, ImVec2(ImGui::GetStyle().ItemSpacing.x, 0));
        ImGui::Dummy(row_size_);
        ImGui::PopStyleVar();
    }

    static void PushUuid(const Contact& c)
    {
        const auto* id = reinterpret_cast<const char*>(c.uuid.data());
        ImGui::PushID(id, id + c.uuid.size());
    }

    bool RowButton(const char* id, std::string_view icon, const char* tooltip, bool enabled, ImU32 color = 0)
    {
        const float size = RowButtonSize();
        if (!enabled) {
            const ImVec2 p = ImGui::GetCursorScreenPos();
            ImGui::Dummy(ImVec2(size, size));
            ui::DrawIcon(ImGui::GetWindowDrawList(), icon, ImVec2(p.x + size * 0.5f, p.y + size * 0.5f), size * 0.56f, ui::WithAlpha(ui::color::TextMuted, 0.45f));
            if (ImGui::IsItemHovered()) ImGui::SetTooltip("%s", TR("Offline"));
            ImGui::SameLine(0, 2 * f_);
            return false;
        }
        const bool clicked = ui::IconButton(id, icon, size, tooltip, false, color);
        ImGui::SameLine(0, 2 * f_);
        return clicked;
    }

    std::string Subtitle(const Contact& c) const
    {
        if (!c.Online()) return TR("Offline");
        std::string s = c.charname_utf8;
        if (c.zone_id) {
            const auto& map = game_text::MapName(c.zone_id);
            if (!map.empty()) s += (s.empty() ? "" : kDot) + map;
        }
        if (c.status != GW::FriendStatus::Online) s = std::string(StatusName(c.status)) + (s.empty() ? "" : kDot) + s;
        return s.empty() ? StatusName(c.status) : s;
    }

    // Group chats with their last line, time and unread badge; a click opens the conversation.
    // Returns whether any row was drawn. With `section` a heading goes above them.
    bool DrawGroupRows(bool section = false)
    {
        std::scoped_lock lock(chat_mutex_);
        bool any = false;
        for (int i = 0; i < static_cast<int>(groups_.size()); ++i) {
            GroupChat& g = groups_[i];
            const std::string name = TR(g.name);
            if (!search_.empty() && !text::ContainsIgnoreCase(name, search_)) continue;
            if (section && !any) SectionLabel(TR("Group chats"));
            any = true;

            std::string subtitle = TR("No messages yet");
            std::string time;
            if (!g.messages.empty()) {
                ChatEntry& last = g.messages.back();
                const std::string& line = Resolve(last);
                if (last.own) subtitle = TRF("You: {}", line);
                else if (last.announcement && !last.sender.empty()) subtitle = TRF("Announcement: {}", line);
                else if (last.sender.empty()) subtitle = line;
                else subtitle = std::format("{}: {}", last.sender, line);
                time = Time(last.time);
            }

            ImGui::PushID(i);
            const ImVec2 pos = ImGui::GetCursorScreenPos();
            const float w = ImGui::GetContentRegionAvail().x;
            const bool clicked = ImGui::InvisibleButton("##open", ImVec2(w, RowHeight()));
            ImGui::SetCursorScreenPos(pos);
            BeginRow(name, subtitle, Avatar{g.icon, g.color, ui::WithAlpha(g.color, 0.16f)}, 58 * f_);
            DrawTimeAndUnread(pos, w, time, g.unread);
            EndRow();
            ImGui::PopID();
            if (clicked) OpenChat(i);
        }
        if (!any && !section) {
            ImGui::Spacing();
            ui::TextSecondary("%s", TR("No group chat matches."));
        }
        return any;
    }

    // Time on top and the unread count below it, at the right edge of a chat row.
    void DrawTimeAndUnread(ImVec2 pos, float w, const std::string& time, int unread)
    {
        auto* draw = ImGui::GetWindowDrawList();
        const float small_size = ui::kFontSizeSmall * f_;
        const float right = pos.x + w - 10 * f_;
        const ImU32 time_color = unread > 0 ? ui::color::Success : ui::color::TextMuted;
        if (!time.empty()) {
            const ImVec2 ts = ImGui::GetFont()->CalcTextSizeA(small_size, FLT_MAX, 0, time.c_str());
            draw->AddText(ImGui::GetFont(), small_size, ImVec2(right - ts.x, pos.y + 11 * f_), time_color, time.c_str());
        }
        if (unread > 0) {
            const std::string count = unread > 99 ? "99+" : std::to_string(unread);
            const ImVec2 ts = ImGui::GetFont()->CalcTextSizeA(small_size, FLT_MAX, 0, count.c_str());
            const float bh = small_size + 6 * f_;
            const float bw = std::max(bh, ts.x + 10 * f_);
            const ImVec2 b0(right - bw, pos.y + RowHeight() - bh - 10 * f_);
            draw->AddRectFilled(b0, ImVec2(b0.x + bw, b0.y + bh), ui::color::Success, bh * 0.5f);
            draw->AddText(ImGui::GetFont(), small_size, ImVec2(b0.x + (bw - ts.x) * 0.5f, b0.y + (bh - small_size) * 0.5f), ui::color::OnAccent, count.c_str());
        }
    }

    // Private chats with messages, newest first, under their own heading. Friends show their
    // avatar and status, anyone else a "?". Returns whether any row was drawn.
    bool DrawPrivateRows()
    {
        std::scoped_lock lock(chat_mutex_);
        std::vector<int> order;
        for (int i = 0; i < static_cast<int>(private_.size()); ++i) {
            if (!private_[i].messages.empty()) order.push_back(i);
        }
        std::ranges::sort(order, [this](int a, int b) { return private_[a].messages.back().time > private_[b].messages.back().time; });
        bool any = false;
        int delete_index = -1;
        for (const int i : order) {
            PrivateChat& chat = private_[i];
            const Contact* contact = FindFriend(chat.name);
            if (contact) continue;  // friends chat inside their friend entry
            const std::string& title = contact ? contact->DisplayName() : chat.name_utf8;
            if (!search_.empty() && !text::ContainsIgnoreCase(title, search_) && !text::ContainsIgnoreCase(chat.name_utf8, search_)) continue;
            if (!any) SectionLabel(TR("Private chats"));
            any = true;

            ChatEntry& last = chat.messages.back();
            const std::string subtitle = last.own ? TRF("You: {}", Resolve(last)) : Resolve(last);

            ImGui::PushID("##private");
            ImGui::PushID(i);
            const ImVec2 pos = ImGui::GetCursorScreenPos();
            const float w = ImGui::GetContentRegionAvail().x;
            ImGui::SetNextItemAllowOverlap();  // the row buttons sit on top
            const bool clicked = ImGui::InvisibleButton("##open", ImVec2(w, RowHeight()));
            const bool hovered = ImGui::IsItemHovered();
            ImGui::SetCursorScreenPos(pos);
            const float time_w = 58 * f_;
            BeginRow(title, subtitle, PartnerAvatar(contact), time_w + ButtonsWidth(contact ? 2 : 4));
            if (RowButton("##inviteprivate", "users", TR("Invite to party"), !contact || contact->Online())) InvitePlayer(chat.name, chat.name_utf8);
            if (!contact) DrawStrangerButtons(chat.name_utf8);
            if (RowButton("##deletechat", "trash", TR("Delete chat"), true, ui::color::Error)) delete_index = i;
            DrawTimeAndUnread(pos, w, Time(last.time), chat.unread);
            EndRow();
            ImGui::PopID();
            ImGui::PopID();
            if (hovered && !contact) ImGui::SetTooltip("%s", TR("Not on your friend list"));
            if (clicked) OpenPrivate(i);
        }
        if (delete_index >= 0) DeletePrivateLocked(delete_index);
        return any;
    }

    // Removes a private chat and its saved lines; the file is rewritten without it.
    void DeletePrivateLocked(int index)
    {
        if (index < 0 || index >= static_cast<int>(private_.size())) return;
        private_.erase(private_.begin() + index);
        if (open_private_ == index) open_private_ = -1;
        else if (open_private_ > index) --open_private_;
        MarkDirtyLocked();
    }

    // Actions for a chat partner who is not a friend: add as friend, ignore.
    void DrawStrangerButtons(const std::string& name)
    {
        if (RowButton("##addstranger", "user-plus", TR("Add friend"), true, ui::color::Accent)) AddFriend(name);
        if (RowButton("##ignorestranger", "ban", TR("Ignore player"), true, ui::color::Error)) IgnorePlayer(name);
    }

    void DrawFriendRows()
    {
        const auto filter = static_cast<Filter>(settings_.filter);
        int shown = 0;
        bool exact = false;
        for (const Contact& c : friends_) {
            if (filter == Filter::Online && !c.Online()) continue;
            if (filter == Filter::Offline && c.Online()) continue;
            if (!Matches(c)) continue;
            if (text::ToLowerAscii(c.alias_utf8) == text::ToLowerAscii(search_) || text::ToLowerAscii(c.charname_utf8) == text::ToLowerAscii(search_)) exact = true;
            ++shown;
            PushUuid(c);
            const ImVec2 row_start = ImGui::GetCursorScreenPos();
            ImGui::SetNextItemAllowOverlap();  // the row buttons sit on top
            const float row_w = ImGui::GetContentRegionAvail().x;
            const bool open_clicked = ImGui::InvisibleButton("##open", ImVec2(row_w, RowHeight()));
            ImGui::SetCursorScreenPos(row_start);
            // The chat with a friend lives in the friend's own entry: last line, time, unread badge.
            std::string subtitle = Subtitle(c);
            std::string last_time;
            int unread = 0;
            {
                std::scoped_lock lock(chat_mutex_);
                const std::wstring target = c.TargetName();
                for (PrivateChat& chat : private_) {
                    if (chat.messages.empty() || !SameName(chat.name, target)) continue;
                    ChatEntry& last = chat.messages.back();
                    subtitle = last.own ? TRF("You: {}", Resolve(last)) : Resolve(last);
                    last_time = Time(last.time);
                    unread = chat.unread;
                    break;
                }
            }
            BeginRow(c.DisplayName(), subtitle, Avatar{"user", ui::color::TextMuted, ui::color::SurfaceRaised, StatusColor(c.status)},
                     58 * f_ + ButtonsWidth(2));
            DrawTimeAndUnread(row_start, row_w, last_time, unread);
            if (RowButton("##invite", "users", TR("Invite to party"), c.Online())) Invite(c);
            if (RowButton("##remove", "user-minus", TR("Remove friend"), true, ui::color::Error)) {
                pending_remove_ = c;
                ImGui::OpenPopup(TR("Remove friend?##confirm"));
            }
            DrawRemoveConfirm();
            EndRow();
            ImGui::PopID();
            if (open_clicked) OpenPrivateWith(c.TargetName());
        }
        const auto name = std::string(text::Trim(search_));
        if (!name.empty() && !exact) DrawAddSearchedRow(name);
        else if (shown == 0) {
            ImGui::Spacing();
            ui::TextSecondary("%s", friends_.empty() ? TR("No friends yet. Add one with the + at the top.") : TR("No friend matches."));
        }
    }

    // "Freunde suchen": a name that is not on the list can be added right from the search.
    void DrawAddSearchedRow(const std::string& name)
    {
        Contact c;
        c.alias_utf8 = name;
        c.status = GW::FriendStatus::Unknown;
        ImGui::PushID("##addsearched");
        BeginContactRow(c, TR("Not on your friend list"), 1, false);
        if (RowButton("##add", "user-plus", TR("Add friend"), true, ui::color::Accent)) AddFriend(name);
        EndRow();
        ImGui::PopID();
    }

    void DrawIgnoreList()
    {
        int shown = 0;
        for (const Contact& c : ignored_) {
            if (!Matches(c)) continue;
            ++shown;
            PushUuid(c);
            BeginContactRow(c, TR("Ignored"), 1, true);
            if (RowButton("##unignore", "eye", TR("Stop ignoring"), true)) Remove(c);
            EndRow();
            ImGui::PopID();
        }
        if (shown == 0) {
            ImGui::Spacing();
            ui::TextSecondary("%s", ignored_.empty() ? TR("You are not ignoring anyone.") : TR("No ignored player matches."));
        }
    }

    // ---- Dungeon Finder and trade views ------------------------------------------------------

    // Looks like a chat: back, round avatar, title and what it is, minimise on the right.
    // Returns false when the view was left (back, Escape or minimise): draw nothing more then.
    bool DrawViewHeader(std::atomic<bool>& shown, const char* avatar_icon, const char* title, const char* subtitle)
    {
        auto* draw = ImGui::GetWindowDrawList();
        const float icon = ImGui::GetFrameHeight() * 1.15f;
        if (ui::IconButton("##back", "arrow-left", icon, TR("Back to chats")) || (ImGui::IsWindowFocused(ImGuiFocusedFlags_ChildWindows) && ImGui::IsKeyPressed(ImGuiKey_Escape))) {
            shown = false;
            return false;
        }
        ImGui::SameLine();
        const float r = 17 * f_;
        const ImVec2 a = ImGui::GetCursorScreenPos();
        ImGui::Dummy(ImVec2(r * 2, icon));
        const ImU32 color = ui::color::Accent;
        DrawAvatar(draw, ImVec2(a.x + r, a.y + icon * 0.5f), r, Avatar{avatar_icon, color, ui::WithAlpha(color, 0.16f)});
        ImGui::SameLine();
        const ImVec2 t = ImGui::GetCursorScreenPos();
        const auto& fonts = ui::GetFonts();
        const float name_size = ui::kFontSize * f_;
        const float sub_size = ui::kFontSizeSmall * f_;
        const float ty = t.y + (icon - name_size - 2 * f_ - sub_size) * 0.5f;
        draw->AddText(fonts.bold ? fonts.bold : ImGui::GetFont(), name_size, ImVec2(t.x, ty), ui::color::Text, title);
        draw->AddText(ImGui::GetFont(), sub_size, ImVec2(t.x, ty + name_size + 2 * f_), ui::color::TextSecondary, subtitle);
        const float avail = ImGui::GetContentRegionAvail().x;
        ImGui::SetCursorScreenPos(ImVec2(t.x + std::max(0.0f, avail - icon), t.y));
        if (DrawMinimizeButton(icon)) return false;
        ImGui::SetCursorScreenPos(ImVec2(a.x, t.y));
        ImGui::Dummy(ImVec2(0, icon));
        const ImVec2 line = ImGui::GetCursorScreenPos();
        draw->AddLine(ImVec2(line.x, line.y - 2 * f_), ImVec2(line.x + ImGui::GetContentRegionAvail().x, line.y - 2 * f_), ui::color::Hairline);
        return true;
    }

    void DrawDungeonView()
    {
        if (!DrawViewHeader(show_dungeons_, "compass", TR("Dungeon Finder"), TR("Dungeons and Zaishen quests: a click looks for a group"))) return;
        ImGui::PushStyleColor(ImGuiCol_ChildBg, ui::ToVec4(ui::WithAlpha(ui::color::Background, 0.6f)));
        if (ImGui::BeginChild("##dungeonview", ImVec2(0, 0), ImGuiChildFlags_None, ImGuiWindowFlags_None)) dungeon_.DrawBody(f_);
        ImGui::EndChild();
        ImGui::PopStyleColor();
        if (dungeon_.TakeCloseRequest()) show_dungeons_ = false;
    }

    void DrawTradeView()
    {
        if (!DrawViewHeader(show_trade_, "trade", TR("Trade"), TR("Live trade chat: search it, a click on a name copies it"))) return;
        trade_.SetShown(true);
        ImGui::PushStyleColor(ImGuiCol_ChildBg, ui::ToVec4(ui::WithAlpha(ui::color::Background, 0.6f)));
        if (ImGui::BeginChild("##tradeview", ImVec2(0, 0), ImGuiChildFlags_None, ImGuiWindowFlags_None)) trade_.DrawBody(f_);
        ImGui::EndChild();
        ImGui::PopStyleColor();
    }

    // ---- conversation ----------------------------------------------------------------------

    void OpenChat(int index)
    {
        show_dungeons_ = false;
        show_trade_ = false;
        open_private_ = -1;
        open_chat_ = index;
        focus_input_ = true;
        scroll_to_bottom_ = true;
        chat_input_.clear();
    }

    void OpenPrivate(int index)
    {
        show_dungeons_ = false;
        show_trade_ = false;
        open_chat_ = -1;
        open_private_ = index;
        focus_input_ = true;
        scroll_to_bottom_ = true;
        chat_input_.clear();
    }

    // Private chat with `name`, started if there is none yet.
    void OpenPrivateWith(const std::wstring& name)
    {
        if (name.empty()) return;
        int index = 0;
        {
            std::scoped_lock lock(chat_mutex_);
            index = FindOrAddPrivateLocked(name);
        }
        OpenPrivate(index);
    }

    void DrawConversation()
    {
        const int group = open_chat_;
        std::string title;
        std::string subtitle;
        Avatar avatar;
        std::wstring partner;
        bool stranger = false;
        if (group >= 0) {
            const GroupChat& g = groups_[group];
            title = TR(g.name);
            subtitle = g.prefix ? TR("Group chat") : g.channel == kInfoChannel ? TR("Notices of the game") : TR("News from the game world");
            avatar = Avatar{g.icon, g.color, ui::WithAlpha(g.color, 0.16f)};
        }
        else {
            {
                std::scoped_lock lock(chat_mutex_);
                const int index = open_private_;
                if (index < 0 || index >= static_cast<int>(private_.size())) {
                    open_private_ = -1;
                    return;
                }
                partner = private_[index].name;
                title = private_[index].name_utf8;
            }
            const Contact* contact = FindFriend(partner);
            if (contact) {
                title = contact->DisplayName();
                subtitle = Subtitle(*contact);
            }
            else {
                subtitle = TR("Not on your friend list");
                stranger = true;
            }
            avatar = PartnerAvatar(contact);
        }
        auto* draw = ImGui::GetWindowDrawList();

        // Header: back, avatar, chat name and what it is.
        const float icon = ImGui::GetFrameHeight() * 1.15f;
        if (ui::IconButton("##back", "arrow-left", icon, TR("Back to chats")) || (ImGui::IsWindowFocused(ImGuiFocusedFlags_ChildWindows) && ImGui::IsKeyPressed(ImGuiKey_Escape))) {
            open_chat_ = -1;
            open_private_ = -1;
            return;
        }
        ImGui::SameLine();
        const float r = 17 * f_;
        const ImVec2 a = ImGui::GetCursorScreenPos();
        ImGui::Dummy(ImVec2(r * 2, icon));
        DrawAvatar(draw, ImVec2(a.x + r, a.y + icon * 0.5f), r, avatar);
        ImGui::SameLine();
        const ImVec2 t = ImGui::GetCursorScreenPos();
        const auto& fonts = ui::GetFonts();
        const float name_size = ui::kFontSize * f_;
        const float sub_size = ui::kFontSizeSmall * f_;
        const float ty = t.y + (icon - name_size - 2 * f_ - sub_size) * 0.5f;
        draw->AddText(fonts.bold ? fonts.bold : ImGui::GetFont(), name_size, ImVec2(t.x, ty), ui::color::Text, title.c_str());
        draw->AddText(ImGui::GetFont(), sub_size, ImVec2(t.x, ty + name_size + 2 * f_), ui::color::TextSecondary, subtitle.c_str());
        // Minimise at the right edge of the header, add / ignore for strangers left of it.
        const float avail = ImGui::GetContentRegionAvail().x;
        ImGui::SetCursorScreenPos(ImVec2(t.x + std::max(0.0f, avail - icon), t.y));
        if (DrawMinimizeButton(icon)) return;
        if (group < 0) {
            const float buttons_w = ButtonsWidth(stranger ? 3 : 1);
            ImGui::SetCursorScreenPos(ImVec2(t.x + std::max(0.0f, avail - icon - ImGui::GetStyle().ItemSpacing.x - buttons_w), t.y + (icon - RowButtonSize()) * 0.5f));
            if (stranger) DrawStrangerButtons(text::Narrow(partner));
            if (RowButton("##deletechat", "trash", TR("Delete chat"), true, ui::color::Error)) {
                {
                    std::scoped_lock lock(chat_mutex_);
                    DeletePrivateLocked(open_private_);
                }
                return;
            }
        }
        ImGui::SetCursorScreenPos(ImVec2(a.x, t.y));
        ImGui::Dummy(ImVec2(0, icon));
        const ImVec2 line = ImGui::GetCursorScreenPos();
        draw->AddLine(ImVec2(line.x, line.y - 2 * f_), ImVec2(line.x + ImGui::GetContentRegionAvail().x, line.y - 2 * f_), ui::color::Hairline);

        // Messages.
        const float input_h = ImGui::GetFrameHeight() * 1.3f + ImGui::GetStyle().ItemSpacing.y * 2;
        ImGui::PushStyleColor(ImGuiCol_ChildBg, ui::ToVec4(ui::WithAlpha(ui::color::Background, 0.6f)));
        if (ImGui::BeginChild("##messages", ImVec2(0, -input_h), ImGuiChildFlags_None, ImGuiWindowFlags_None)) {
            const bool at_bottom = ImGui::GetScrollY() >= ImGui::GetScrollMaxY() - 4 * f_;
            {
                std::scoped_lock lock(chat_mutex_);
                if (group >= 0) {
                    GroupChat& g = groups_[group];
                    if (window_visible_ && g.unread > 0) {
                        g.unread = 0;
                        if (PersistedChannel(g.channel)) MarkDirtyLocked();
                    }
                    DrawMessages(g.messages, g.color, true, TR("No messages yet. Lines of this chat appear here while the SocialNetwork module is on."), g.channel == GW::Chat::CHANNEL_GUILD);
                }
                else if (const int index = open_private_; index >= 0 && index < static_cast<int>(private_.size())) {
                    PrivateChat& chat = private_[index];
                    if (window_visible_ && chat.unread > 0) {
                        chat.unread = 0;
                        MarkDirtyLocked();
                    }
                    DrawMessages(chat.messages, ui::color::Accent, true, TR("No messages yet. Whispers with this player appear here."), false, false);
                }
            }
            DrawMessageMenu();
            if (scroll_to_bottom_ || at_bottom) ImGui::SetScrollHereY(1.0f);
            scroll_to_bottom_ = false;
        }
        ImGui::EndChild();
        ImGui::PopStyleColor();

        if (group >= 0) {
            const GroupChat& g = groups_[group];
            DrawChatInput(g.prefix, TRF("Message to {}", TR(g.name)), {});
        }
        else {
            DrawChatInput('"', TRF("Message to {}", title), partner);
        }
    }

    // Guild lines arrive without a sender argument; the game's text is "Name: message". Split it
    // so the line is drawn as a bubble like in every other chat.
    static void SplitSender(ChatEntry& e)
    {
        const size_t colon = e.text.find(": ");
        if (colon == std::string::npos || colon == 0 || colon > 20 || colon + 2 >= e.text.size()) return;
        const std::string name = e.text.substr(0, colon);
        e.text = e.text.substr(colon + 2);
        e.sender = name;
        const wchar_t* me = GW::PlayerMgr::GetPlayerName(0);
        e.own = me && *me && text::Widen(name) == me;
    }

    // ---- Smileys: ":)" ":(" ":D" ":P" ":O" ";)" ":'(" "<3" are drawn as small faces inside the text.
    // The UI font has no emoji (16 bit glyphs), so the faces are vector shapes.
    struct RichPiece {
        std::string text;
        int face = -1;  // -1: text
        ImVec2 off;
    };
    struct Rich {
        std::vector<RichPiece> pieces;
        ImVec2 size;
    };

    static int MatchFace(const std::string& s, size_t i, size_t& len)
    {
        struct Entry { const char* code; int face; };
        static constexpr Entry kTable[] = {
            {":-)", 0}, {":)", 0}, {"=)", 0}, {":-(", 1}, {":(", 1}, {":'(", 6},
            {":-D", 2}, {":D", 2}, {":-P", 3}, {":P", 3}, {":-p", 3}, {":p", 3},
            {":-O", 4}, {":O", 4}, {":-o", 4}, {":o", 4}, {";-)", 5}, {";)", 5}, {"<3", 7},
        };
        if (i > 0 && !std::isspace(static_cast<unsigned char>(s[i - 1])) && s[i - 1] != '(') return -1;
        for (const Entry& e : kTable) {
            const size_t n = std::strlen(e.code);
            if (s.compare(i, n, e.code) != 0) continue;
            const size_t after = i + n;
            if (after < s.size() && std::isalnum(static_cast<unsigned char>(s[after]))) continue;
            len = n;
            return e.face;
        }
        return -1;
    }

    static bool HasFace(const std::string& s)
    {
        size_t len = 0;
        for (size_t i = 0; i < s.size(); ++i) {
            const char c = s[i];
            if ((c == ':' || c == ';' || c == '=' || c == '<') && MatchFace(s, i, len) >= 0) return true;
        }
        return false;
    }

    static Rich LayoutRich(ImFont* font, float size, const std::string& s, float wrap)
    {
        Rich r;
        const float line_h = font->CalcTextSizeA(size, FLT_MAX, 0, "A").y;
        const float icon_w = size * 0.95f;
        const float space_w = font->CalcTextSizeA(size, FLT_MAX, 0, " ").x;
        float x = 0, y = 0, max_x = 0;
        const auto newline = [&] { max_x = std::max(max_x, x); x = 0; y += line_h; };
        size_t i = 0;
        while (i < s.size()) {
            if (s[i] == '\n') { newline(); ++i; continue; }
            if (s[i] == ' ') { if (x > 0) x += space_w; ++i; continue; }
            size_t len = 0;
            const int face = (s[i] == ':' || s[i] == ';' || s[i] == '=' || s[i] == '<') ? MatchFace(s, i, len) : -1;
            if (face >= 0) {
                if (x > 0 && x + icon_w > wrap) newline();
                r.pieces.push_back({std::string(), face, ImVec2(x, y)});
                x += icon_w;
                i += len;
                continue;
            }
            size_t j = i;
            while (j < s.size() && s[j] != ' ' && s[j] != '\n') ++j;
            std::string word = s.substr(i, j - i);
            i = j;
            while (!word.empty()) {
                float w = font->CalcTextSizeA(size, FLT_MAX, 0, word.c_str()).x;
                if (x > 0 && x + w > wrap) { newline(); }
                if (w > wrap) {
                    // Word wider than the line: cut it by characters.
                    size_t cut = 0;
                    while (cut < word.size()) {
                        size_t next = cut + 1;
                        while (next < word.size() && (static_cast<unsigned char>(word[next]) & 0xC0) == 0x80) ++next;
                        if (font->CalcTextSizeA(size, FLT_MAX, 0, word.substr(0, next).c_str()).x > wrap && cut > 0) break;
                        cut = next;
                    }
                    r.pieces.push_back({word.substr(0, cut), -1, ImVec2(x, y)});
                    word.erase(0, cut);
                    newline();
                    continue;
                }
                r.pieces.push_back({word, -1, ImVec2(x, y)});
                x += w;
                break;
            }
        }
        max_x = std::max(max_x, x);
        r.size = ImVec2(max_x, y + line_h);
        return r;
    }

    static void DrawFace(ImDrawList* d, ImVec2 tl, float size, int face)
    {
        const float r = size * 0.43f;
        const ImVec2 c(tl.x + size * 0.475f, tl.y + size * 0.55f);
        const ImU32 ink = IM_COL32(70, 45, 10, 255);
        const float th = std::max(1.0f, size * 0.08f);
        if (face == 7) {
            const ImU32 red = IM_COL32(225, 50, 70, 255);
            const float h = r * 0.55f;
            d->AddCircleFilled(ImVec2(c.x - h * 0.8f, c.y - h * 0.5f), h, red);
            d->AddCircleFilled(ImVec2(c.x + h * 0.8f, c.y - h * 0.5f), h, red);
            d->AddTriangleFilled(ImVec2(c.x - h * 1.7f, c.y - h * 0.2f), ImVec2(c.x + h * 1.7f, c.y - h * 0.2f), ImVec2(c.x, c.y + r * 0.95f), red);
            return;
        }
        d->AddCircleFilled(c, r, IM_COL32(255, 204, 51, 255));
        d->AddCircle(c, r, IM_COL32(190, 130, 20, 255), 0, std::max(1.0f, size * 0.05f));
        const ImVec2 el(c.x - r * 0.38f, c.y - r * 0.25f);
        const ImVec2 er(c.x + r * 0.38f, c.y - r * 0.25f);
        const float dot = r * 0.14f;
        if (face == 5) {
            d->AddLine(ImVec2(er.x - dot * 1.6f, er.y), ImVec2(er.x + dot * 1.6f, er.y), ink, th);
        } else {
            d->AddCircleFilled(er, dot, ink);
        }
        d->AddCircleFilled(el, dot, ink);
        const auto arc = [&](ImVec2 mid, float rad, float a0, float a1) {
            d->PathArcTo(mid, rad, a0, a1, 10);
            d->PathStroke(ink, th, 0);
        };
        constexpr float kPi = 3.14159265f;
        switch (face) {
        case 0:
        case 5: arc(ImVec2(c.x, c.y + r * 0.05f), r * 0.55f, 0.2f * kPi, 0.8f * kPi); break;
        case 1: arc(ImVec2(c.x, c.y + r * 0.7f), r * 0.45f, 1.2f * kPi, 1.8f * kPi); break;
        case 6:
            arc(ImVec2(c.x, c.y + r * 0.7f), r * 0.45f, 1.2f * kPi, 1.8f * kPi);
            d->AddCircleFilled(ImVec2(el.x - dot, el.y + r * 0.45f), dot * 1.2f, IM_COL32(80, 160, 255, 255));
            break;
        case 2:
            d->PathArcTo(ImVec2(c.x, c.y + r * 0.12f), r * 0.55f, 0.0f, kPi, 10);
            d->PathFillConvex(ink);
            break;
        case 3:
            arc(ImVec2(c.x, c.y + r * 0.05f), r * 0.55f, 0.2f * kPi, 0.8f * kPi);
            d->AddRectFilled(ImVec2(c.x + r * 0.05f, c.y + r * 0.42f), ImVec2(c.x + r * 0.4f, c.y + r * 0.85f), IM_COL32(240, 90, 110, 255), r * 0.17f);
            break;
        case 4: d->AddCircleFilled(ImVec2(c.x, c.y + r * 0.45f), r * 0.22f, ink); break;
        default: break;
        }
    }

    static void DrawRich(ImDrawList* d, ImFont* font, float size, ImVec2 origin, const Rich& r, ImU32 color)
    {
        for (const RichPiece& p : r.pieces) {
            const ImVec2 at(origin.x + p.off.x, origin.y + p.off.y);
            if (p.face >= 0) DrawFace(d, at, size, p.face);
            else d->AddText(font, size, at, color, p.text.c_str());
        }
    }

    // `names`: show the sender above the first bubble of a run (group chats; a private chat has
    // only one partner).
    void DrawMessages(std::deque<ChatEntry>& messages, ImU32 accent_color, bool names, const char* empty, bool split_sender = false, bool tint = true)
    {
        ImGui::Dummy(ImVec2(0, 6 * f_));
        if (messages.empty()) {
            const float w = ImGui::GetContentRegionAvail().x;
            ImGui::PushTextWrapPos(ImGui::GetCursorPosX() + w);
            ui::TextSecondary("%s", empty);
            ImGui::PopTextWrapPos();
            return;
        }
        auto* draw = ImGui::GetWindowDrawList();
        ImFont* font = ImGui::GetFont();
        const auto& fonts = ui::GetFonts();
        ImFont* bold = fonts.bold ? fonts.bold : font;
        const float size = ui::kFontSize * f_;
        const float small_size = ui::kFontSizeSmall * f_;
        const ImVec2 pad(10 * f_, 6 * f_);
        const float margin = 8 * f_;
        const float avail = ImGui::GetContentRegionAvail().x;
        const float max_bubble = std::max(120 * f_, avail * 0.78f);
        const std::string* previous_sender = nullptr;
        const ChatSettings& cs = settings_.chat;
        const bool stamps = cs.show_timestamps;
        const float stamp_h = stamps ? 2 * f_ + small_size : 0.0f;
        const ImU32 text_color = cs.custom_colors ? cs.text_color : ui::color::Text;
        const ImU32 own_bg = cs.custom_colors ? cs.own_bubble_color : IM_COL32(0x1F, 0x5C, 0x4A, 0xFF);
        const ImU32 other_bg = cs.custom_colors ? cs.other_bubble_color : ui::color::SurfaceRaised;

        // Right click on a line opens the message menu (add sender as friend, invite, copy).
        const bool right_click = ImGui::IsWindowHovered() && ImGui::IsMouseClicked(ImGuiMouseButton_Right);
        const auto context = [&](const ChatEntry& e, ImVec2 p0, ImVec2 p1, const std::string& text) {
            if (!right_click || !ImGui::IsMouseHoveringRect(p0, p1)) return;
            const bool player = !e.own && !e.news && !e.sender.empty() && e.sender != kOwnSender;
            menu_sender_ = player ? e.sender : std::string();
            menu_text_ = text;
            ImGui::OpenPopup("##msgmenu");
        };

        ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, ImVec2(ImGui::GetStyle().ItemSpacing.x, 0));
        for (ChatEntry& e : messages) {
            Resolve(e);
            if (split_sender && e.sender.empty() && !e.news && !e.announcement) SplitSender(e);
            const std::string& text = e.text;
            const ImVec2 pos = ImGui::GetCursorScreenPos();
            if (e.news || (e.announcement && !e.sender.empty())) {
                // Card across the chat with a coloured edge, like a pinned post: guild
                // announcements carry their author, news are one sentence of the game.
                const std::string shown = text.empty() ? "..." : text;
                const std::string title = e.announcement ? TRF("Guild announcement by {}", e.sender) : std::string();
                const std::string time = stamps ? Time(e.time) : std::string();
                const float cw = std::min(avail - 2 * margin, std::max(240 * f_, avail * 0.92f));
                const float stripe = 4 * f_;
                const float wrap = cw - stripe - pad.x * 2;
                const ImVec2 ts = font->CalcTextSizeA(size, FLT_MAX, wrap, shown.c_str());
                const float title_h = title.empty() ? 0.0f : bold->CalcTextSizeA(small_size, FLT_MAX, wrap, title.c_str()).y + 4 * f_;
                const float ch = pad.y + title_h + ts.y + stamp_h + pad.y;
                const ImVec2 c0(pos.x + (avail - cw) * 0.5f, pos.y + 6 * f_);
                const ImVec2 c1(c0.x + cw, c0.y + ch);
                const ImU32 accent = accent_color;
                draw->AddRectFilled(c0, c1, ui::color::SurfaceRaised, 9 * f_);
                draw->AddRectFilled(c0, ImVec2(c0.x + stripe, c1.y), accent, 9 * f_, ImDrawFlags_RoundTopLeft | ImDrawFlags_RoundBottomLeft);
                float y = c0.y + pad.y;
                const float x = c0.x + stripe + pad.x;
                if (!title.empty()) {
                    draw->AddText(bold, small_size, ImVec2(x, y), accent, title.c_str(), nullptr, wrap);
                    y += title_h;
                }
                draw->AddText(font, size, ImVec2(x, y), text_color, shown.c_str(), nullptr, wrap);
                y += ts.y + 2 * f_;
                if (stamps) {
                    const ImVec2 time_size = font->CalcTextSizeA(small_size, FLT_MAX, 0, time.c_str());
                    draw->AddText(font, small_size, ImVec2(c1.x - pad.x - time_size.x, y), ui::WithAlpha(ui::color::Text, 0.55f), time.c_str());
                }
                context(e, c0, c1, text);
                ImGui::Dummy(ImVec2(avail, ch + 10 * f_));
                previous_sender = nullptr;
                continue;
            }
            if (e.sender.empty()) {
                // System line: centred pill, like a messenger's info notes.
                const std::string shown = text.empty() ? "..." : text;
                const float wrap = avail - 2 * (margin + pad.x) - 40 * f_;
                const ImVec2 ts = font->CalcTextSizeA(small_size, FLT_MAX, wrap, shown.c_str());
                const float bw = ts.x + pad.x * 2;
                const ImVec2 b0(pos.x + (avail - bw) * 0.5f, pos.y + 3 * f_);
                draw->AddRectFilled(b0, ImVec2(b0.x + bw, b0.y + ts.y + pad.y * 2), ui::color::SurfaceRaised, 8 * f_);
                draw->AddText(font, small_size, ImVec2(b0.x + pad.x, b0.y + pad.y), ui::color::TextSecondary, shown.c_str(), nullptr, wrap);
                context(e, b0, ImVec2(b0.x + bw, b0.y + ts.y + pad.y * 2), text);
                ImGui::Dummy(ImVec2(avail, ts.y + pad.y * 2 + 9 * f_));
                previous_sender = nullptr;
                continue;
            }
            const bool first_of_run = !previous_sender || *previous_sender != e.sender;
            previous_sender = &e.sender;
            const bool show_name = names && !e.own && first_of_run;
            ParseBuilds(e);
            const std::string shown = text.empty() ? "..." : (e.builds.empty() ? text : e.shown);
            const std::string time = stamps ? Time(e.time) : std::string();
            const float wrap = max_bubble - pad.x * 2;
            Rich rich;
            if (!shown.empty() && HasFace(shown)) rich = LayoutRich(font, size, shown, wrap);
            const bool has_rich = !rich.pieces.empty();
            const ImVec2 ts = shown.empty() ? ImVec2(0, 0) : (has_rich ? rich.size : font->CalcTextSizeA(size, FLT_MAX, wrap, shown.c_str()));
            // Build card of every build link below the text: profession, attributes, 8 skills with names.
            const float card_w = std::min(wrap, 4 * 84 * f_);
            const float gap = 4 * f_;
            float bars_h = 0.0f;
            for (const auto& card : e.builds) bars_h += build_card::Height(card, font, small_size, f_, card_w) + gap + ImGui::GetFrameHeight() + gap;
            if (!e.builds.empty()) bars_h += 2 * f_;
            const ImVec2 time_size = font->CalcTextSizeA(small_size, FLT_MAX, 0, time.c_str());
            const float name_w = show_name ? bold->CalcTextSizeA(small_size, FLT_MAX, 0, e.sender.c_str()).x : 0.0f;
            const float name_h = show_name ? small_size + 3 * f_ : 0.0f;
            const float content_w = std::max({ts.x, name_w, time_size.x, e.builds.empty() ? 0.0f : card_w});
            const float bw = std::min(max_bubble, content_w + pad.x * 2);
            const float bh = pad.y + name_h + ts.y + bars_h + stamp_h + pad.y;
            const float top = pos.y + (first_of_run ? 6 * f_ : 2 * f_);
            const float x = e.own ? pos.x + avail - margin - bw : pos.x + margin;
            const ImVec2 b0(x, top);
            const ImVec2 b1(x + bw, top + bh);
            const ImU32 bg = e.own ? own_bg : (cs.tint_by_channel && names && tint ? ui::WithAlpha(accent_color, 0.22f) : other_bg);
            draw->AddRectFilled(b0, b1, bg, 9 * f_);
            if (first_of_run) {
                // Little tail at the top corner of the first bubble of a run.
                if (e.own) draw->AddTriangleFilled(ImVec2(b1.x - 6 * f_, b0.y), ImVec2(b1.x + 7 * f_, b0.y), ImVec2(b1.x, b0.y + 10 * f_), bg);
                else draw->AddTriangleFilled(ImVec2(b0.x + 6 * f_, b0.y), ImVec2(b0.x - 7 * f_, b0.y), ImVec2(b0.x, b0.y + 10 * f_), bg);
            }
            float y = b0.y + pad.y;
            if (show_name) {
                draw->AddText(bold, small_size, ImVec2(b0.x + pad.x, y), cs.colored_names ? SenderColor(e.sender) : ui::color::TextSecondary, e.sender.c_str());
                y += name_h;
            }
            if (has_rich) DrawRich(draw, font, size, ImVec2(b0.x + pad.x, y), rich, text_color);
            else if (!shown.empty()) draw->AddText(font, size, ImVec2(b0.x + pad.x, y), text_color, shown.c_str(), nullptr, wrap);
            y += ts.y + (shown.empty() ? 0.0f : 2 * f_);
            for (const auto& card : e.builds) {
                build_card::Draw(draw, ImVec2(b0.x + pad.x, y), card, font, small_size, f_, card_w, text_color);
                y += build_card::Height(card, font, small_size, f_, card_w) + gap;
                y += DrawBuildButtons(card, ImVec2(b0.x + pad.x, y), card_w, f_) + gap;
            }
            if (!e.builds.empty()) y += 2 * f_;
            if (stamps) draw->AddText(font, small_size, ImVec2(b1.x - pad.x - time_size.x, y), ui::WithAlpha(ui::color::Text, 0.55f), time.c_str());
            context(e, b0, b1, text);
            ImGui::Dummy(ImVec2(avail, top - pos.y + bh));
        }
        ImGui::Dummy(ImVec2(0, 8 * f_));
        ImGui::PopStyleVar();
    }

    // Menu of a right-clicked line: add its sender as friend, invite them, copy the text.
    // Player actions are greyed out for own lines and lines of the game.
    void DrawMessageMenu()
    {
        if (!ImGui::BeginPopup("##msgmenu")) return;
        const std::string& name = menu_sender_;
        const bool player = !name.empty();
        if (player) {
            ui::TextSecondary("%s", name.c_str());
            ImGui::Separator();
        }
        const bool is_friend = player && FindFriend(text::Widen(name)) != nullptr;
        if (ImGui::MenuItem(is_friend ? TR("Already on your friend list") : TR("Add friend"), nullptr, false, player && !is_friend)) AddFriend(name);
        if (ImGui::MenuItem(TR("Invite to party"), nullptr, false, player)) InvitePlayer(text::Widen(name), name);
        if (ImGui::MenuItem(TR("Send private message"), nullptr, false, player)) OpenPrivateWith(text::Widen(name));
        if (ImGui::MenuItem(TR("Copy text"), nullptr, false, !menu_text_.empty())) ImGui::SetClipboardText(menu_text_.c_str());
        ImGui::EndPopup();
    }

    // Input line of a conversation: `prefix` 0 is read only; with `whisper_to` the text goes to
    // that player.
    void DrawChatInput(char prefix, const std::string& hint, const std::wstring& whisper_to)
    {
        ImGui::Spacing();
        if (!prefix) {
            // Read only, like a messenger channel where only the admins post.
            const char* note = TR("Only the game posts here.");
            const float h = ImGui::GetFrameHeight() * 1.3f;
            const ImVec2 pos = ImGui::GetCursorScreenPos();
            const float w = ImGui::GetContentRegionAvail().x;
            ImGui::Dummy(ImVec2(w, h));
            const ImVec2 ts = ImGui::CalcTextSize(note);
            ImGui::GetWindowDrawList()->AddText(ImVec2(pos.x + (w - ts.x) * 0.5f, pos.y + (h - ts.y) * 0.5f), ui::color::TextMuted, note);
            return;
        }
        const float h = ImGui::GetFrameHeight() * 1.3f;
        const float send_w = h;
        const float spacing = ImGui::GetStyle().ItemSpacing.x;
        ImGui::PushStyleVar(ImGuiStyleVar_FrameRounding, h * 0.5f);
        ImGui::PushStyleVar(ImGuiStyleVar_FramePadding, ImVec2(14 * f_, (h - ImGui::GetFontSize()) * 0.5f));
        ImGui::SetNextItemWidth(ImGui::GetContentRegionAvail().x - send_w - spacing);
        if (focus_input_) {
            ImGui::SetKeyboardFocusHere();
            focus_input_ = false;
        }
        char buf[chat_line::kMaxChat * 3 + 1]{};
        strncpy_s(buf, chat_input_.c_str(), _TRUNCATE);
        chat_suggest::SetUsage(&settings_.command_uses);
        chat_suggest::BeforeInput(suggest_);
        bool enter = ImGui::InputTextWithHint("##chatinput", hint.c_str(), buf, sizeof(buf), ImGuiInputTextFlags_EnterReturnsTrue | chat_suggest::kFlags,
                                              chat_suggest::Callback, &suggest_);
        chat_input_ = buf;
        ImGui::PopStyleVar(2);
        chat_suggest::Draw(suggest_);
        // Enter on a suggestion picked with the arrow keys takes it instead of sending.
        if (enter && chat_suggest::AcceptOnEnter(suggest_)) enter = false;
        ImGui::SameLine();

        // Round send button.
        const ImVec2 pos = ImGui::GetCursorScreenPos();
        const bool can_send = !text::Trim(chat_input_).empty();
        const bool clicked = ImGui::InvisibleButton("##send", ImVec2(send_w, h));
        const bool hovered = ImGui::IsItemHovered();
        if (hovered) ImGui::SetTooltip("%s", TR("Send"));
        auto* draw = ImGui::GetWindowDrawList();
        const ImVec2 center(pos.x + send_w * 0.5f, pos.y + h * 0.5f);
        const ImU32 bg = can_send ? (hovered ? ui::color::AccentHover : ui::color::Accent) : ui::color::SurfaceRaised;
        draw->AddCircleFilled(center, h * 0.5f, bg);
        ui::DrawIcon(draw, "send", center, h * 0.5f, can_send ? ui::color::OnAccent : ui::color::TextMuted);

        if ((enter || clicked) && can_send) {
            std::wstring message = text::Widen(std::string(text::Trim(chat_input_)));
            if (message.size() > chat_line::kMaxChat) message.resize(chat_line::kMaxChat);
            // A leading slash is a command (/bonus, /ff, ...), not text for the channel: send it
            // on the command channel so the game and our own chat commands run it.
            if (message.size() > 1 && message.front() == L'/') {
                // Counts for the "most used" commands and the order of the suggestions.
                if (const std::string key = chat_suggest::UsageKey(text::Trim(chat_input_)); !key.empty()) {
                    ++settings_.command_uses[key];
                    RequestSave();
                }
                game_util::QueueChat('/', message.substr(1));
            }
            else if (!whisper_to.empty()) {
                // Logged as a private chat line by the send hook once it goes out.
                game_util::QueueChat('"', whisper_to + L"," + message);
            }
            else {
                game_util::QueueChat(prefix, std::move(message));
            }
            chat_input_.clear();
            scroll_to_bottom_ = true;
        }
        // No refocus after sending: ImGui drops the focus on Enter, so game keys (W to walk) work again; Enter focuses it again.
    }

    // ---- bottom bar ------------------------------------------------------------------------

    float BottomBarHeight() const { return 52 * f_; }

    bool TabButton(const char* id, std::string_view icon, const char* label, bool active, float w)
    {
        const float h = BottomBarHeight();
        const ImVec2 pos = ImGui::GetCursorScreenPos();
        const bool clicked = ImGui::InvisibleButton(id, ImVec2(w, h));
        const bool hovered = ImGui::IsItemHovered();
        auto* draw = ImGui::GetWindowDrawList();
        if (hovered) draw->AddRectFilled(pos, ImVec2(pos.x + w, pos.y + h), ui::color::SurfaceHover, 8 * f_);
        const ImU32 fg = active ? ui::color::Accent : (hovered ? ui::color::Text : ui::color::TextSecondary);
        const float icon_size = 20 * f_;
        const float cx = pos.x + w * 0.5f;
        if (active) draw->AddRectFilled(ImVec2(cx - 26 * f_, pos.y + 5 * f_), ImVec2(cx + 26 * f_, pos.y + 9 * f_ + icon_size), ui::color::AccentSoft, 12 * f_);
        ui::DrawIcon(draw, icon, ImVec2(cx, pos.y + 7 * f_ + icon_size * 0.5f), icon_size, fg);
        const float size = ui::kFontSizeSmall * f_;
        const ImVec2 ts = ImGui::GetFont()->CalcTextSizeA(size, FLT_MAX, 0, label);
        draw->AddText(ImGui::GetFont(), size, ImVec2(cx - ts.x * 0.5f, pos.y + h - size - 5 * f_), fg, label);
        return clicked;
    }

    void DrawBottomBar()
    {
        const ImVec2 start = ImGui::GetCursorScreenPos();
        const float w = ImGui::GetContentRegionAvail().x;
        ImGui::GetWindowDrawList()->AddLine(ImVec2(start.x, start.y - 1), ImVec2(start.x + w, start.y - 1), ui::color::Hairline);
        const float tab = (w - 2 * ImGui::GetStyle().ItemSpacing.x) / 3.0f;
        if (TabButton("##tab_search", "search", TR("Search friends"), search_open_, tab)) {
            search_open_ = !search_open_;
            focus_search_ = search_open_;
            if (!search_open_) search_.clear();
        }
        ImGui::SameLine();
        if (TabButton("##tab_ignore", "ban", TR("Ignore player"), false, tab)) OpenNamePopup(NamePopup::Ignore, search_);
        ImGui::SameLine();
        const std::string list_label = ignored_.empty() ? std::string(TR("Ignore list")) : TRF("Ignore list ({})", ignored_.size());
        if (TabButton("##tab_ignored", "list", list_label.c_str(), show_ignored_, tab)) show_ignored_ = !show_ignored_;
    }

    // ---- popups ----------------------------------------------------------------------------

    enum class NamePopup { None, AddFriend, Ignore, Whisper, Invite, Trade };

    void OpenNamePopup(NamePopup kind, const std::string& prefill)
    {
        name_popup_ = kind;
        name_input_ = std::string(text::Trim(prefill));
        open_name_popup_ = true;
    }

    void DrawRemoveConfirm()
    {
        if (!ImGui::BeginPopupModal(TR("Remove friend?##confirm"), nullptr, ImGuiWindowFlags_AlwaysAutoResize)) return;
        ImGui::TextUnformatted(TRF("Remove {} from your friend list?", pending_remove_.DisplayName()).c_str());
        ImGui::Spacing();
        if (ui::PrimaryButton(TR("Remove"), "user-minus")) {
            Remove(pending_remove_);
            ImGui::CloseCurrentPopup();
        }
        ImGui::SameLine();
        if (ui::SecondaryButton(TR("Cancel")) || ImGui::IsKeyPressed(ImGuiKey_Escape)) ImGui::CloseCurrentPopup();
        ImGui::EndPopup();
    }

    void DrawPopups()
    {
        const bool ignore = name_popup_ == NamePopup::Ignore;
        const bool whisper = name_popup_ == NamePopup::Whisper;
        const bool invite = name_popup_ == NamePopup::Invite;
        const bool trade = name_popup_ == NamePopup::Trade;
        const char* title = ignore ? TR("Ignore player##name") : whisper ? TR("Send message##name") : invite ? TR("Invite to party##name") : trade ? TR("Trade##name") : TR("Add friend##name");
        if (open_name_popup_) {
            ImGui::OpenPopup(title);
            open_name_popup_ = false;
            focus_name_ = true;
        }
        if (!ImGui::BeginPopupModal(title, nullptr, ImGuiWindowFlags_AlwaysAutoResize)) return;
        ui::TextSecondary("%s", ignore ? TR("Character name of the player to ignore:") : whisper ? TR("Character name of the player to write to:") : invite ? TR("Character name of the player to invite:") : trade ? TR("Character name of the player to trade with:") : TR("Character name of your new friend:"));
        if (focus_name_) {
            ImGui::SetKeyboardFocusHere();
            focus_name_ = false;
        }
        ImGui::SetNextItemWidth(260 * f_);
        char buf[64]{};
        strncpy_s(buf, name_input_.c_str(), _TRUNCATE);
        const bool enter = ImGui::InputText("##name", buf, sizeof(buf), ImGuiInputTextFlags_EnterReturnsTrue);
        name_input_ = buf;
        const auto name = std::string(text::Trim(name_input_));
        ImGui::Spacing();
        if (ui::PrimaryButton(ignore ? TR("Ignore") : whisper ? TR("Write") : invite ? TR("Invite") : trade ? TR("Trade") : TR("Add"), ignore ? "ban" : whisper ? "send" : invite ? "users" : trade ? "trade" : "user-plus", ImVec2(0, 0), !name.empty()) || (enter && !name.empty())) {
            if (ignore) IgnorePlayer(name);
            else if (whisper) OpenPrivateWith(text::Widen(name));
            else if (invite) InvitePlayer(text::Widen(name), name);
            else if (trade) TradeWithPlayer(name);
            else AddFriend(name);
            ImGui::CloseCurrentPopup();
        }
        ImGui::SameLine();
        if (ui::SecondaryButton(TR("Cancel")) || ImGui::IsKeyPressed(ImGuiKey_Escape)) ImGui::CloseCurrentPopup();
        ImGui::EndPopup();
    }

    // ---- game actions (all on the game thread) ---------------------------------------------

    // Name of the targeted player (not yourself, not an NPC), empty if there is none.
    static std::string TargetedPlayer()
    {
        const GW::AgentLiving* target = GW::Agents::GetTargetAsAgentLiving();
        if (!target || !target->IsPlayer() || target->agent_id == GW::Agents::GetControlledCharacterId()) return {};
        const wchar_t* name = GW::PlayerMgr::GetPlayerName(target->login_number);
        return name && *name ? text::Narrow(name) : std::string();
    }

    static void Invite(const Contact& c)
    {
        if (c.charname.empty()) return;
        InvitePlayer(c.charname, c.charname_utf8);
    }

    static void InvitePlayer(const std::wstring& name, const std::string& name_utf8)
    {
        if (name.empty()) return;
        if (GW::Map::GetInstanceType() != GW::Constants::InstanceType::Outpost) {
            sdk::Toast(sdk::LogLevel::Warn, TR("Party invites only work in an outpost."));
            return;
        }
        GW::GameThread::Enqueue([name] { GW::PartyMgr::InvitePlayer(name.c_str()); });
        sdk::Toast(sdk::LogLevel::Info, TRF("Invited {} to your party", name_utf8));
    }

    // Opens the trade window with a player standing near you (the game only trades with nearby players).
    static void TradeWithPlayer(const std::string& name)
    {
        if (name.empty()) return;
        const std::wstring wide = text::Widen(name);
        GW::GameThread::Enqueue([wide, name] {
            const GW::AgentArray* agents = GW::Agents::GetAgentArray();
            if (agents) {
                for (const GW::Agent* a : *agents) {
                    const GW::AgentLiving* l = a ? a->GetAsAgentLiving() : nullptr;
                    if (!l || !l->IsPlayer() || l->agent_id == GW::Agents::GetControlledCharacterId()) continue;
                    const wchar_t* n = GW::PlayerMgr::GetPlayerName(l->login_number);
                    if (n && _wcsicmp(n, wide.c_str()) == 0) {
                        GW::Trade::OpenTradeWindow(l->agent_id);
                        return;
                    }
                }
            }
            sdk::Toast(sdk::LogLevel::Warn, TRF("{} is not nearby, so you cannot trade.", name));
        });
    }

    static void Remove(const Contact& c)
    {
        GW::GameThread::Enqueue([uuid = c.uuid] {
            if (GW::Friend* f = GW::FriendListMgr::GetFriend(uuid.data())) GW::FriendListMgr::RemoveFriend(f);
        });
    }

    static void AddFriend(const std::string& name)
    {
        GW::GameThread::Enqueue([w = text::Widen(name)] { GW::FriendListMgr::AddFriend(w.c_str()); });
        sdk::Toast(sdk::LogLevel::Info, TRF("Friend request for {} sent", name));
    }

    static void IgnorePlayer(const std::string& name)
    {
        GW::GameThread::Enqueue([w = text::Widen(name)] { GW::FriendListMgr::AddIgnore(w.c_str()); });
        sdk::Toast(sdk::LogLevel::Info, TRF("{} is now ignored", name));
    }

    static void SetStatus(GW::FriendStatus s)
    {
        GW::GameThread::Enqueue([s] { GW::FriendListMgr::SetFriendListStatus(s); });
    }

    std::vector<Contact> friends_;
    std::vector<Contact> ignored_;
    GW::FriendStatus my_status_ = GW::FriendStatus::Offline;
    Contact pending_remove_;
    ImVec2 row_pos_{};
    ImVec2 row_size_{};
    float f_ = 1.0f;
    float window_h_ = 0;         // last window height, kept when leaving the compact column
    bool restore_width_ = false;  // next frame sets the width back to settings_.expanded_width

    std::string search_;
    bool search_open_ = false;
    bool focus_search_ = false;
    bool show_ignored_ = false;

    NamePopup name_popup_ = NamePopup::None;
    std::string name_input_;
    bool open_name_popup_ = false;
    bool focus_name_ = false;

    // Group chats: filled on the game thread, drawn on the render thread.
    std::array<GroupChat, 7> groups_;
    dungeonfinder::DungeonPanel dungeon_;
    TradePanel trade_;
    ChatFilterPanel chat_filter_;
    std::atomic<bool> show_dungeons_{false};
    std::atomic<bool> show_trade_{false};
    std::mutex chat_mutex_;
    GW::HookEntry chat_entry_;
    std::atomic<bool> window_visible_{false};
    std::atomic<int> open_chat_{-1};

    // Private chats (whispers), guarded by chat_mutex_; indices stay valid (only appended to,
    // replaced as a whole when the account changes).
    std::vector<PrivateChat> private_;
    GW::HookEntry whisper_entry_;
    std::wstring pending_whisper_;  // last whisper recipient (game thread), to catch "not online" replies
    std::chrono::steady_clock::time_point pending_whisper_time_;
    std::wstring echo_name_;  // last own whisper (game thread), to drop the game's echo of it
    std::string echo_text_;
    std::chrono::steady_clock::time_point echo_time_;
    std::atomic<int> open_private_{-1};
    std::wstring account_;  // whose chats are loaded
    bool dirty_ = false;
    std::chrono::steady_clock::time_point last_change_{};

    // Line the message menu was opened on.
    std::string menu_sender_;  // empty: own line or a line of the game
    std::string menu_text_;

    std::string chat_input_;
    bool focus_input_ = false;
    bool scroll_to_bottom_ = false;
};

}

sdk::IModule* CreateSocialNetwork()
{
    return new SocialNetwork();
}

}
