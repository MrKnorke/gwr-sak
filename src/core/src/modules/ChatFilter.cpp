// Chat Filter: port of GWToolbox++'s Chat Filter, a part of the SocialNetwork module. Hides game messages
// by kind (drops, pickups, announcements, warnings, ...), messages that contain chosen words or match
// regular expressions, and messages from chosen players. Hooks the UI messages that put a chat line into
// the window and the persistent chat log; a blocked message never shows up.
#include "ChatFilterPanel.h"

#include <gwr/TextUtil.h>
#include <gwr/ui/Widgets.h>

#include <GWCA/Constants/Constants.h>
#include <GWCA/GameEntities/Friendslist.h>
#include <GWCA/GameEntities/Map.h>
#include <GWCA/Managers/ChatMgr.h>
#include <GWCA/Managers/FriendListMgr.h>
#include <GWCA/Managers/MapMgr.h>
#include <GWCA/Managers/PlayerMgr.h>
#include <GWCA/Managers/UIMgr.h>

#include <imgui.h>
#include <imgui_stdlib.h>

#include <Windows.h>

#include <algorithm>
#include <cwctype>
#include <functional>
#include <initializer_list>
#include <mutex>
#include <regex>
#include <string>
#include <vector>
#include <gwr/I18n.h>

namespace gwr::core {

inline namespace chat_filter_impl {

constexpr uint64_t kReparseDelayMs = 1000;

// --- text matching: one pattern per line; "/pattern/flags" is a regular expression

enum class Fallback { Substring, Exact, Regex };

std::wstring Fold(std::wstring_view text)
{
    if (text.empty()) return {};
    const int length = static_cast<int>(text.size());
    const int needed = FoldStringW(MAP_COMPOSITE, text.data(), length, nullptr, 0);
    std::wstring folded(static_cast<size_t>(std::max(needed, 0)), L'\0');
    if (needed > 0) FoldStringW(MAP_COMPOSITE, text.data(), length, folded.data(), needed);
    else folded.assign(text);
    std::wstring out;
    out.reserve(folded.size());
    for (const wchar_t c : folded) {
        if (c >= 0x300 && c <= 0x36F) continue;
        out += static_cast<wchar_t>(std::towlower(c));
    }
    return out;
}

std::regex_constants::syntax_option_type RegexFlags(std::string_view letters, bool* ok)
{
    using std::regex_constants::syntax_option_type;
    syntax_option_type flags = std::regex_constants::optimize;
    bool syntax_set = false;
    for (const char c : letters) {
        switch (c) {
            case 'i': flags |= std::regex_constants::icase; break;
            case 'c': flags |= std::regex_constants::collate; break;
            case 'n': flags |= std::regex_constants::nosubs; break;
            case 's': case 'b': case 'x': case 'a': case 'g': case 'e':
                if (syntax_set) { *ok = false; return flags; }
                syntax_set = true;
                flags |= c == 's' ? std::regex_constants::ECMAScript
                          : c == 'b' ? std::regex_constants::basic
                          : c == 'x' ? std::regex_constants::extended
                          : c == 'a' ? std::regex_constants::awk
                          : c == 'g' ? std::regex_constants::grep
                                     : std::regex_constants::egrep;
                break;
            default: *ok = false; return flags;
        }
    }
    if (!syntax_set) flags |= std::regex_constants::ECMAScript;
    return flags;
}

struct Pattern {
    enum class Kind { Substring, Exact, Regex } kind = Kind::Substring;
    std::wstring text;
    std::wregex regex;
    bool valid = true;
    std::string source;

    bool Matches(const std::wstring& folded) const
    {
        if (!valid) return false;
        switch (kind) {
            case Kind::Substring: return folded.find(text) != std::wstring::npos;
            case Kind::Exact: return folded == text;
            case Kind::Regex: {
                try {
                    return std::regex_search(folded, regex);
                }
                catch (const std::regex_error&) {
                    return false;
                }
            }
        }
        return false;
    }
};

std::vector<Pattern> ParsePatterns(const std::string& lines, Fallback fallback)
{
    std::vector<Pattern> out;
    size_t pos = 0;
    while (pos <= lines.size()) {
        size_t end = lines.find('\n', pos);
        if (end == std::string::npos) end = lines.size();
        const std::string line(text::Trim(std::string_view(lines).substr(pos, end - pos)));
        pos = end + 1;
        if (line.empty()) continue;

        Pattern p;
        p.source = line;
        const size_t closing = line.size() > 1 && line[0] == '/' ? line.rfind('/') : std::string::npos;
        const bool slashed = closing != std::string::npos && closing > 0;
        if (slashed || fallback == Fallback::Regex) {
            p.kind = Pattern::Kind::Regex;
            std::string body = line;
            std::string letters;
            if (slashed) {
                body = line.substr(1, closing - 1);
                letters = line.substr(closing + 1);
            }
            bool ok = true;
            auto flags = RegexFlags(letters, &ok);
            if (!slashed || letters.empty()) flags |= std::regex_constants::icase;
            p.text = Fold(text::Widen(body));
            if (ok) {
                try {
                    p.regex = std::wregex(p.text, flags);
                }
                catch (const std::regex_error&) {
                    ok = false;
                }
            }
            p.valid = ok;
        }
        else {
            p.kind = fallback == Fallback::Exact ? Pattern::Kind::Exact : Pattern::Kind::Substring;
            p.text = Fold(text::Widen(line));
        }
        out.push_back(std::move(p));
    }
    return out;
}

// --- encoded game messages

size_t SegmentLength(const wchar_t* encoded_segment)
{
    if (!(encoded_segment && *encoded_segment > 0x100)) return 0;
    size_t length = 0;
    do {
        ++length;
    } while (*encoded_segment++ & 0x8000);
    return length;
}

const wchar_t* Segment(const wchar_t* encoded_string, wchar_t identifier)
{
    if (!encoded_string) return nullptr;
    const wchar_t* found = wcschr(encoded_string, identifier);
    return found ? found + 1 : nullptr;
}

const wchar_t* FirstSegment(const wchar_t* encoded_string) { return Segment(encoded_string, 0x10a); }

const wchar_t* SecondSegment(const wchar_t* encoded_string) { return Segment(encoded_string, 0x10b); }

uint32_t NumericSegment(const wchar_t* encoded_string, wchar_t identifier = 0x101)
{
    const wchar_t* found = Segment(encoded_string, identifier);
    return found ? static_cast<uint32_t>(*found) - 0x100 : 0;
}

bool FullMatch(const wchar_t* s, std::initializer_list<wchar_t> expected)
{
    size_t i = 0;
    for (const wchar_t c : expected) {
        if (s[i++] != c) return false;
    }
    return true;
}

const wchar_t* const kRareItemNames[] = {
    L"\x22D9\xE7B8\xE9DD\x2322",  // Glob of ectoplasm
    L"\x22EA\xFDA9\xDE53\x2D16",  // Obsidian shard
    L"\x8101\x730E",              // Lockpick
};

bool IsRare(const wchar_t* encoded_string)
{
    if (!encoded_string) return false;
    if (encoded_string[0] == 0xA40) return true;  // gold items
    const wchar_t* name = FirstSegment(encoded_string);
    if (!name) return false;
    const size_t length = SegmentLength(name);
    for (const wchar_t* rare : kRareItemNames) {
        if (wcsncmp(name, rare, length) == 0) return true;
    }
    return false;
}

const wchar_t* const kAshesNames[] = {
    L"\x6C1F", L"\x6C21", L"\x6C22", L"\x6C23", L"\x6C24", L"\x6C25", L"\x6C26", L"\x6C27", L"\x6C28", L"\x6C29", L"\x6C2A", L"\x6C2B", L"\x6C2C",
    L"\x8101\x45D1", L"\x8101\x45D2", L"\x8101\x6B78", L"\x8101\x7325", L"\x8102\x5F7F",
};

bool IsAshes(const wchar_t* encoded_string)
{
    if (!encoded_string) return false;
    const size_t length = SegmentLength(encoded_string);
    for (const wchar_t* ashes : kAshesNames) {
        if (wcsncmp(encoded_string, ashes, length) == 0) return true;
    }
    return false;
}

bool IsInChallengeMission()
{
    const GW::AreaInfo* area = GW::Map::GetCurrentMapInfo();
    return area && area->type == GW::RegionType::Challenge;
}

bool IsPlayerNameToken(const wchar_t* encoded_string)
{
    return encoded_string && wcsncmp(encoded_string, L"\xba9\x107", 2) == 0;
}

bool IsCurrentPlayerName(const wchar_t* name)
{
    const wchar_t* mine = name ? GW::PlayerMgr::GetPlayerName() : nullptr;
    return mine && wcsncmp(mine, name, wcslen(mine)) == 0;
}

std::wstring SanitizePlayerName(std::wstring_view name)
{
    std::wstring out;
    wchar_t closing = 0;
    for (const wchar_t c : name) {
        if (closing) {
            if (c == closing) closing = 0;
            continue;
        }
        if (c == L'[') closing = L']';
        else if (c == L'(') closing = L')';
        else out += c;
    }
    const size_t first = out.find_first_not_of(L' ');
    const size_t last = out.find_last_not_of(L' ');
    return first == std::wstring::npos ? std::wstring() : out.substr(first, last - first + 1);
}

class ChatFilterImpl {
public:
    ChatFilterImpl(ChatFilterSettings& settings, std::function<void()> save) : settings_(settings), save_(std::move(save)) {}

    void Initialize()
    {
        constexpr GW::UI::UIMessage ids[] = {GW::UI::UIMessage::kPrintChatMessage, GW::UI::UIMessage::kLogChatMessage,
                                             GW::UI::UIMessage::kWriteToChatLog, GW::UI::UIMessage::kPlayerChatMessage};
        for (const auto id : ids) {
            GW::UI::RegisterUIMessageCallback(&entry_, id, [this](GW::HookStatus* status, GW::UI::UIMessage message_id, void* wparam, void*) {
                OnUIMessage(status, message_id, wparam);
            }, -0x8001);
        }
    }

    void Terminate() { GW::UI::RemoveUIMessageCallback(&entry_); }

    void Update()
    {
        if (!reparse_at_) return;
        if (GetTickCount64() < reparse_at_) return;
        reparse_at_ = 0;
        Reparse();
    }

    void DrawSettings()
    {
        auto& s = settings_;
        bool c = false;
        const auto box = [&c](const char* label, bool* value, const char* help = nullptr) {
            ImGui::TableNextColumn();
            c |= help ? ui::CheckboxHelp(label, value, help) : ImGui::Checkbox(label, value);
        };
        const auto section = [](const char* title) { ImGui::SeparatorText(title); };
        const auto begin = [](const char* id) { return ImGui::BeginTable(id, 2, ImGuiTableFlags_SizingStretchSame); };

        ImGui::TextUnformatted(TR("Block the following messages:"));

        section(TR("Drops"));
        ImGui::TextDisabled("%s", TR("'Rare' stands for a gold item, ectoplasm, obsidian shard or lockpick"));
        if (begin("##drops")) {
            box(TR("A rare item drops for you"), &s.self_drop_rare);
            box(TR("A common item drops for you"), &s.self_drop_common);
            box(TR("A rare item drops for an ally"), &s.ally_drop_rare);
            box(TR("A common item drops for an ally"), &s.ally_drop_common);
            box(TR("An ally picks up a rare item"), &s.ally_pickup_rare);
            box(TR("An ally picks up a common item"), &s.ally_pickup_common);
            box(TR("You pick up a rare item"), &s.player_pickup_rare);
            box(TR("You pick up a common item"), &s.player_pickup_common);
            ImGui::EndTable();
        }

        section(TR("Announcements"));
        if (begin("##announce")) {
            box(TR("Guild announcement"), &s.guild_announcement);
            box(TR("Hall of Heroes winners"), &s.hoh_messages);
            box(TR("Favor of the Gods announcements"), &s.favor);
            box(TR("'You have been playing for...'"), &s.you_have_been_playing_for);
            box(TR("'Player x has achieved title...'"), &s.player_has_achieved_title);
            box(TR("'You gain x faction'"), &s.faction_gain);
            ImGui::EndTable();
        }

        section(TR("Warnings"));
        if (begin("##warn")) {
            box(TR("Unable to use item"), &s.item_cannot_be_used,
                TR("'Item can only/cannot be used in towns or outposts.'\n'This item cannot be used here.'\n"
                   "'Cannot use this item when no party members are dead.'\n"
                   "'There is already an ally from a summoning stone present in this instance.'\n"
                   "'You have already used a summoning stone within the last 10 minutes.'\n'That item has no uses remaining.'\n"
                   "'You must wait before using another tonic.'\n'This item can only be used in a guild hall'"));
            box(TR("Invalid target"), &s.invalid_target,
                TR("'Invalid spell/attack target.'\n'Spell failed. Spirits are not affected by this spell.'\n"
                   "'Your view of the target is obstructed.'\n'That skill requires a different weapon type.'\n"
                   "'Target is out of range.'\n'Target is immune to bleeding/disease/poison (no flesh.)'"));
            box(TR("'Inventory is full'"), &s.inventory_is_full);
            box(TR("Opening chests"), &s.opening_chest_messages,
                TR("'Chest is being used'\n'The chest is locked. You must use a lockpick to open it.'\n"
                   "'The chest is locked. You must have the correct key or a lockpick.'\n'The chest is empty.'"));
            box(TR("Item already identified"), &s.item_already_identified);
            box(TR("Not enough Adrenaline/Energy"), &s.not_enough_energy);
            ImGui::EndTable();
        }

        section(TR("Others"));
        if (begin("##others")) {
            box(TR("Earning skill points"), &s.skill_points);
            box(TR("PvP messages"), &s.pvp_messages, TR("Such as 'A skill was updated for pvp!'"));
            box(TR("9 Rings messages"), &s.ninerings);
            box(TR("Lunar fortunes messages"), &s.lunars);
            box(TR("Challenge mission messages"), &s.challenge_mission_messages, TR("Such as 'Hold-out bonus: +2 points'"));
            box(TR("'No one hears you...'"), &s.noonehearsyou);
            box(TR("'Player x might not reply...'"), &s.away, TR("...because the player's status is set to away"));
            box(TR("Salvaging messages"), &s.salvage_messages);
            box(TR("Ashes dropped messages"), &s.ashes_dropped);
            box(TR("Targetting messages from me"), &s.targetting_messages_from_me,
                TR("'I'm following <target>.'\n'I'm attacking <target>.'\n'I'm targetting <target>.'\n'I'm using <skill> on <target>'"));
            box(TR("Targetting messages from others"), &s.targetting_messages_from_others,
                TR("'I'm following <target>.'\n'I'm attacking <target>.'\n'I'm targetting <target>.'\n'I'm using <skill> on <target>'"));
            ImGui::EndTable();
        }

        ImGui::Separator();
        c |= ui::CheckboxHelp(TR("Block messages from inactive chat channels"), &s.block_messages_from_inactive_channels,
                              TR("Chat history in Guild Wars isn't unlimited.\n\nTurn this on to stop the game from logging messages in channels you have turned off."));
        if (s.block_messages_from_inactive_channels) {
            ImGui::TextColored(ImVec4(1.f, 1.f, 0.f, 1.f), "%s", TR("Messages from channels you have turned off in chat are not logged in the game"));
        }

        ImGui::Separator();
        c |= ImGui::Checkbox(TR("Hide any messages containing:"), &s.messagebycontent);
        ImGui::Indent();
        ImGui::TextDisabled("%s", TR("(Each in a separate line. Not case sensitive)"));
        c |= ImGui::Checkbox(TR("Local"), &s.filter_channel_local);
        ImGui::SameLine();
        c |= ImGui::Checkbox(TR("Guild"), &s.filter_channel_guild);
        ImGui::SameLine();
        c |= ImGui::Checkbox(TR("Team"), &s.filter_channel_team);
        ImGui::SameLine();
        c |= ImGui::Checkbox(TR("Trade"), &s.filter_channel_trade);
        ImGui::SameLine();
        c |= ImGui::Checkbox(TR("Alliance"), &s.filter_channel_alliance);
        ImGui::SameLine();
        c |= ImGui::Checkbox(TR("Emotes"), &s.filter_channel_emotes);
        if (ImGui::InputTextMultiline("##bycontent", &s.content_words, ImVec2(-FLT_MIN, 0.0f))) {
            reparse_at_ = GetTickCount64() + kReparseDelayMs;
            c = true;
        }
        ImGui::TextUnformatted(TR("And messages matching regular expressions:"));
        ImGui::SameLine();
        ui::TextSecondary("(?)");
        if (ImGui::IsItemHovered()) {
            ImGui::SetTooltip("%s", TR("Regular expressions allow wildcards and more (ECMAScript syntax).\n"
                                       "To block only if the whole message matches, use ^...$ (^ start, $ end).\n"
                                       "Flags go after a closing slash: /^...$/ics\n"
                                       "i case-insensitive, c locale-sensitive ranges, n no marked sub-expressions,\n"
                                       "s ECMAScript (default), b basic, x extended POSIX, a awk, g grep, e egrep.\n"
                                       "Use at most one syntax flag."));
        }
        if (ImGui::InputTextMultiline("##bycontent_regex", &s.content_regex, ImVec2(-FLT_MIN, 0.0f))) {
            reparse_at_ = GetTickCount64() + kReparseDelayMs;
            c = true;
        }
        ImGui::Unindent();

        ImGui::Separator();
        c |= ImGui::Checkbox(TR("Hide any messages from these players:"), &s.messagebyauthor);
        ImGui::Indent();
        ImGui::TextDisabled("%s", TR("(One player name per line. Not case sensitive. Also hides their trade chat.)"));
        if (ImGui::InputTextMultiline("##byauthor", &s.authors, ImVec2(-FLT_MIN, 0.0f))) {
            reparse_at_ = GetTickCount64() + kReparseDelayMs;
            c = true;
        }
        ImGui::Unindent();

        size_t invalid = 0;
        {
            std::lock_guard lock(mutex_);
            for (const auto* list : {&words_, &regexes_, &authors_}) {
                invalid += static_cast<size_t>(std::ranges::count_if(*list, [](const Pattern& p) { return !p.valid; }));
            }
        }
        if (invalid) ImGui::TextColored(ImVec4(1.f, 0.4f, 0.3f, 1.f), "%s", TRF("{} lines are not valid patterns and never match", invalid).c_str());

        if (c && save_) save_();
    }

    void Reparse()
    {
        auto words = ParsePatterns(settings_.content_words, Fallback::Substring);
        auto regexes = ParsePatterns(settings_.content_regex, Fallback::Regex);
        auto authors = ParsePatterns(settings_.authors, Fallback::Exact);
        std::lock_guard lock(mutex_);
        words_ = std::move(words);
        regexes_ = std::move(regexes);
        authors_ = std::move(authors);
    }

    bool AuthorBlocked(const std::wstring& sender) const
    {
        if (!settings_.messagebyauthor) return false;
        const std::wstring folded = Fold(SanitizePlayerName(sender));
        std::lock_guard lock(mutex_);
        return std::ranges::any_of(authors_, [&](const Pattern& p) { return p.Matches(folded); });
    }

    bool IgnoredSender(const std::wstring& sender) const
    {
        if (!settings_.messagebyauthor && GW::FriendListMgr::GetNumberOfIgnores() == 0) return false;
        const std::wstring clean = SanitizePlayerName(sender);
        return AuthorBlocked(sender) || GW::FriendListMgr::GetFriend(nullptr, clean.c_str(), GW::FriendType::Ignore) != nullptr;
    }

    bool IgnoreByKind(const wchar_t* message, const wchar_t* sender) const
    {
        const auto& s = settings_;
        if (!message) return false;
        if (sender && IgnoredSender(sender)) return true;

        switch (message[0]) {
            case 0x76b: {
                const wchar_t* sender_segment = wcsstr(message, L"\x107");
                if (!sender_segment) break;
                ++sender_segment;
                const wchar_t* end_token = wcschr(sender_segment, 0x1);
                if (!end_token) break;
                if (IgnoredSender(std::wstring(sender_segment, end_token))) return true;
            } break;
            case 0x108: return false;
            case 0x2AFC: return false;
            case 0x0314: return s.guild_announcement;
            case 0x4C32: return s.item_cannot_be_used;
            case 0x76D: return false;
            case 0x76E: return false;
            case 0x777: return false;
            case 0x76F: case 0x781: case 0x782: case 0x783: case 0x778:
                return IsCurrentPlayerName(sender) ? s.targetting_messages_from_me : s.targetting_messages_from_others;
            case 0x77B: case 0x77C: case 0x77D: return false;
            case 0x7C8: case 0x7C9: case 0x7CB: return false;
            case 0x7CC:
                if (FullMatch(&message[1], {0x962D, 0xFEB5, 0x1D08, 0x10A, 0xAC2, 0x101, 0x164, 0x1})) return s.lunars;
                break;
            case 0x7CD: return false;
            case 0x7E0: return s.ally_pickup_common;
            case 0x7ED: return false;
            case 0x7DF: return s.ally_pickup_common;
            case 0x7F0: {
                const wchar_t* item = SecondSegment(message);
                if (IsAshes(FirstSegment(item))) return s.ashes_dropped;
                if (IsPlayerNameToken(FirstSegment(message))) return false;
                return IsRare(item) ? s.self_drop_rare : s.self_drop_common;
            }
            case 0x7F1: {
                const uint32_t player_number = NumericSegment(message, 0x10f);
                bool for_player = false;
                if (player_number) {
                    for_player = player_number == GW::PlayerMgr::GetPlayerNumber();
                }
                else {
                    const wchar_t* name = wcsstr(message, L"\xba9\x107");
                    for_player = name && IsCurrentPlayerName(name + 2);
                }
                const bool rare = IsRare(SecondSegment(message));
                if (for_player) return rare ? s.self_drop_rare : s.self_drop_common;
                return rare ? s.ally_drop_rare : s.ally_drop_common;
            }
            case 0x7F2:
                if (IsAshes(FirstSegment(FirstSegment(message)))) return s.ashes_dropped;
                return false;
            case 0x7F6: return IsRare(FirstSegment(message)) ? s.ally_pickup_rare : s.ally_pickup_common;
            case 0x7FC: return IsRare(FirstSegment(message)) ? s.player_pickup_rare : s.player_pickup_common;
            case 0x807: return false;
            case 0x816: case 0x817: return s.skill_points;
            case 0x846: return false;
            case 0x87B: case 0x87C: return s.noonehearsyou;
            case 0x87D: return s.away;
            case 0x87F: case 0x880: case 0x881: return false;
            case 0x88E: return s.invalid_target;
            case 0x89B: return s.item_cannot_be_used;
            case 0x89C: case 0x89D: case 0x89E: case 0x8A0: return s.opening_chest_messages;
            case 0x8A5: case 0x8A6: case 0x8A7: return s.invalid_target;
            case 0x8A8: case 0x8A9: return s.not_enough_energy;
            case 0x8AA: return s.inventory_is_full;
            case 0x8AB: case 0x8C1: case 0x8C2: case 0x8C3: case 0x8C4: return s.invalid_target;
            case 0x52C3:
                return FullMatch(&message[1], {0xDE9C, 0xCD2F, 0x78E4, 0x101}) && s.challenge_mission_messages;
            case 0x6C9C:
                if (!FullMatch(&message[1], {0x866F, 0xB8D2, 0x5A20, 0x101})) break;
                return s.faction_gain || (s.challenge_mission_messages && IsInChallengeMission());
            case 0x6D4D:
                if (!FullMatch(&message[1], {0xDD4E, 0xB502, 0x71CE, 0x101})) break;
                return s.faction_gain || (s.challenge_mission_messages && IsInChallengeMission());
            case 0x7BF4: case 0x7BF5: return s.you_have_been_playing_for;
            case 0x8101:
                switch (message[1]) {
                    case 0x1867: case 0x1868: case 0x1869: case 0x186A: case 0x186B: case 0x186C: case 0x186D:
                    case 0x1526: case 0x1529: case 0x152A: case 0x152B: case 0x152C:
                    case 0x39CD:
                        return s.ninerings;
                    case 0x3E3: case 0x6FD: return s.invalid_target;
                    case 0x679C: return false;
                    case 0x72EB: return s.opening_chest_messages;
                    case 0x7B91: case 0x7B92: return s.favor;
                    case 0x7C3E: return s.item_cannot_be_used;
                    default: break;
                }
                if (FullMatch(&message[1], {0x6649, 0xA2F9, 0xBBFA, 0x3C27})) return s.lunars;
                if (FullMatch(&message[1], {0x664B, 0xDBAB, 0x9F4C, 0x6742})) return s.lunars;
                if (FullMatch(&message[1], {0x6648, 0xB765, 0xBC0D, 0x1F73})) return s.lunars;
                if (FullMatch(&message[1], {0x664C, 0xD634, 0x91F8, 0x76EF})) return s.lunars;
                if (FullMatch(&message[1], {0x664A, 0xEFB8, 0xDE25, 0x363})) return s.lunars;
                break;
            case 0x8102:
                switch (message[1]) {
                    case 0x1443: return s.player_has_achieved_title;
                    case 0x42ad: return IsCurrentPlayerName(sender) ? s.targetting_messages_from_me : s.targetting_messages_from_others;
                    case 0x4650: case 0x4651: return s.pvp_messages;
                    case 0x223F: return false;
                    case 0x223B: return s.hoh_messages;
                    case 0x23E2: case 0x23E5: case 0x23E6: return s.player_has_achieved_title;
                    case 0x23E3: case 0x23E4: return s.favor;
                    case 0x29F1: case 0x3DCA: case 0x4684: case 0x4685: return s.item_cannot_be_used;
                    case 0x3772: return false;
                    default: break;
                }
                break;
            case 0x8103:
                if (message[1] == 0x9CD) return s.item_cannot_be_used;
                break;
            case 0xAD2: return s.item_already_identified;
            case 0xAD7: return s.salvage_messages;
            case 0xADD: return s.item_cannot_be_used;
            default: break;
        }
        return false;
    }

    bool IgnoreByContent(const wchar_t* message) const
    {
        if (!settings_.messagebycontent || !(message && *message)) return false;
        const bool player_line = message[0] == 0x108 && message[1] == 0x107;
        const bool emote_line = message[0] == 0x8102 && message[1] == 0xEFE && message[2] == 0x107;
        if (!player_line && !emote_line) return false;
        const wchar_t* start = nullptr;
        size_t i = 0;
        while (!start && message[i]) {
            if (message[i] == 0x107) start = &message[i + 1];
            ++i;
        }
        if (!start) return false;
        const wchar_t* end = nullptr;
        while (!end && message[i]) {
            if (message[i] == 0x1) end = &message[i];
            ++i;
        }
        if (!end) end = &message[i];
        const std::wstring body(start, end);
        if (body.empty()) return false;
        const std::wstring folded = Fold(body);
        std::lock_guard lock(mutex_);
        const auto matches = [&](const Pattern& p) { return p.Matches(folded); };
        return std::ranges::any_of(words_, matches) || std::ranges::any_of(regexes_, matches);
    }

    bool FilterChannel(uint32_t channel) const
    {
        const auto& s = settings_;
        switch (static_cast<GW::Chat::Channel>(channel)) {
            case GW::Chat::Channel::CHANNEL_ALL: return s.filter_channel_local;
            case GW::Chat::Channel::CHANNEL_GUILD: return s.filter_channel_guild;
            case GW::Chat::Channel::CHANNEL_GROUP: return s.filter_channel_team;
            case GW::Chat::Channel::CHANNEL_TRADE: return s.filter_channel_trade;
            case GW::Chat::Channel::CHANNEL_ALLIANCE: return s.filter_channel_alliance;
            case GW::Chat::Channel::CHANNEL_EMOTE: return s.filter_channel_emotes;
            default: return false;
        }
    }

    bool BlockInactiveChannel(uint32_t channel) const
    {
        if (!settings_.block_messages_from_inactive_channels) return false;
        auto preference = static_cast<GW::UI::FlagPreference>(0xffff);
        switch (static_cast<GW::Chat::Channel>(channel)) {
            case GW::Chat::Channel::CHANNEL_ALL: preference = GW::UI::FlagPreference::ChannelLocal; break;
            case GW::Chat::Channel::CHANNEL_GROUP:
            case GW::Chat::Channel::CHANNEL_ALLIES: preference = GW::UI::FlagPreference::ChannelGroup; break;
            case GW::Chat::Channel::CHANNEL_EMOTE: preference = GW::UI::FlagPreference::ChannelEmotes; break;
            case GW::Chat::Channel::CHANNEL_GUILD: preference = GW::UI::FlagPreference::ChannelGuild; break;
            case GW::Chat::Channel::CHANNEL_ALLIANCE: preference = GW::UI::FlagPreference::ChannelAlliance; break;
            case GW::Chat::Channel::CHANNEL_TRADE: preference = GW::UI::FlagPreference::ChannelTrade; break;
            default: break;
        }
        return preference != static_cast<GW::UI::FlagPreference>(0xffff) && GW::UI::GetPreference(preference);
    }

    bool ShouldBlock(const wchar_t* message, uint32_t channel, const wchar_t* player_name = nullptr) const
    {
        if (BlockInactiveChannel(channel)) return true;
        if (IgnoreByKind(message, player_name)) return true;
        return FilterChannel(channel) && IgnoreByContent(message);
    }

    void OnUIMessage(GW::HookStatus* status, GW::UI::UIMessage message_id, void* wparam) const
    {
        if (status->blocked || !wparam) return;
        switch (message_id) {
            case GW::UI::UIMessage::kLogChatMessage: {
                const auto* packet = static_cast<GW::UI::UIPacket::kLogChatMessage*>(wparam);
                status->blocked = ShouldBlock(packet->message, packet->channel);
            } break;
            case GW::UI::UIMessage::kPrintChatMessage: {
                const auto* packet = static_cast<GW::UI::UIPacket::kPrintChatMessage*>(wparam);
                status->blocked = ShouldBlock(packet->message, packet->channel);
            } break;
            case GW::UI::UIMessage::kPlayerChatMessage: {
                const auto* packet = static_cast<GW::UI::UIPacket::kPlayerChatMessage*>(wparam);
                status->blocked = ShouldBlock(packet->message, packet->channel, GW::PlayerMgr::GetPlayerName(packet->player_number));
            } break;
            case GW::UI::UIMessage::kWriteToChatLog: {
                const auto* packet = static_cast<GW::UI::UIPacket::kWriteToChatLog*>(wparam);
                status->blocked = ShouldBlock(packet->message, packet->channel);
            } break;
            default: break;
        }
    }

private:
    ChatFilterSettings& settings_;
    std::function<void()> save_;
    GW::HookEntry entry_;
    mutable std::mutex mutex_;
    std::vector<Pattern> words_;
    std::vector<Pattern> regexes_;
    std::vector<Pattern> authors_;
    uint64_t reparse_at_ = 0;
};

}

ChatFilterPanel::ChatFilterPanel(ChatFilterSettings& settings, std::function<void()> save)
    : impl_(std::make_unique<ChatFilterImpl>(settings, std::move(save)))
{
}

ChatFilterPanel::~ChatFilterPanel() = default;

void ChatFilterPanel::Initialize() { impl_->Initialize(); }
void ChatFilterPanel::Terminate() { impl_->Terminate(); }
void ChatFilterPanel::Update() { impl_->Update(); }
void ChatFilterPanel::SettingsLoaded() { impl_->Reparse(); }
void ChatFilterPanel::DrawSettings() { impl_->DrawSettings(); }

}
