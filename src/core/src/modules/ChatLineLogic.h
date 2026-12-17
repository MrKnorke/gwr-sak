#pragma once

#include <string>
#include <string_view>

// Splits Guild Wars' encoded chat log lines into sender and text, so the SocialNetwork window can show
// group chats as conversations. Game independent so it can be unit tested.
//
// A player message in the log is a template with two arguments:
//   0x76B 0x10A 0x108 0x107 <sender> 0x1 0x1 0x10B 0x108 0x107 <text> 0x1 0x1
// 0x10A/0x10B start the first/second argument, 0x107 starts a literal string, 0x1 ends it.
namespace gwr::chat_line {

struct Parsed {
    std::wstring sender;        // empty for system lines
    std::wstring text;          // literal message text, when it is plain text
    std::wstring encoded_text;  // otherwise the part to decode with the game: the message argument
                                // (item links, emotes) or, without a sender, the whole line
};

Parsed Parse(std::wstring_view line);

// Literal string that starts at the first 0x107 at or after `from` (empty if there is none
// before `until`).
std::wstring Literal(std::wstring_view s, size_t from = 0, size_t until = std::wstring_view::npos);

// "Guild announcement by <name>: <text>". The game prints it outside the guild channel (on
// login and when the guild changes it); the SocialNetwork window shows it in the guild chat.
inline constexpr wchar_t kGuildAnnouncement = 0x314;
inline bool IsGuildAnnouncement(std::wstring_view line)
{
    return !line.empty() && line[0] == kGuildAnnouncement;
}

// Server-wide news the game prints into the chat: a team won in the Hall of Heroes, a player
// achieved a title, the gods blessed the world with their favor (or no longer do).
bool IsWorldNews(std::wstring_view line);

// The game's short notices (invalid spell target, own item pickup) by known code; the "Infos" chat.
// SocialNetwork also puts other lines without a sender there (quest added, faction lost, ...).
bool IsGameInfo(std::wstring_view line);

// Guild Wars cuts chat messages after this many characters.
inline constexpr size_t kMaxChat = 120;

}
