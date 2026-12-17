#include "ChatLineLogic.h"

namespace gwr::chat_line {

namespace {
constexpr wchar_t kArg1 = 0x10A;
constexpr wchar_t kArg2 = 0x10B;
constexpr wchar_t kLiteral = 0x107;
constexpr wchar_t kLiteralWrap = 0x108;
constexpr wchar_t kEnd = 0x1;
}

bool IsWorldNews(std::wstring_view line)
{
    if (line.size() < 2 || line[0] != 0x8102) return false;
    switch (line[1]) {
    case 0x223B:  // <team> has won a battle in the Hall of Heroes
    case 0x1443:  // <player> has achieved the title ...
    case 0x23E2:  // ... achieved ... The gods have blessed the world with their favor
    case 0x23E3:  // The gods have blessed the world
    case 0x23E4:  // The world no longer has the favor of the gods
    case 0x23E5:  // ... achieved ... The gods have extended their blessings
    case 0x23E6:  // ... achieved ... N more achievements will earn the favor of the gods
        return true;
    default: return false;
    }
}

bool IsGameInfo(std::wstring_view line)
{
    if (line.empty()) return false;
    // Codes as in the Chat Filter.
    switch (line[0]) {
    case 0x88E: case 0x8A5: case 0x8A6: case 0x8A7: case 0x8AB:  // invalid target
    case 0x8C1: case 0x8C2: case 0x8C3: case 0x8C4:
    case 0x7FC:                                                  // "You picked up: <item>"
        return true;
    case 0x8101:
        return line.size() >= 2 && (line[1] == 0x3E3 || line[1] == 0x6FD);  // invalid target
    default: return false;
    }
}

std::wstring Literal(std::wstring_view s, size_t from, size_t until)
{
    const size_t start = s.find(kLiteral, from);
    if (start == std::wstring_view::npos || (until != std::wstring_view::npos && start >= until)) return {};
    const size_t end = s.find(kEnd, start + 1);
    return std::wstring(s.substr(start + 1, end == std::wstring_view::npos ? std::wstring_view::npos : end - start - 1));
}

Parsed Parse(std::wstring_view line)
{
    Parsed out;
    if (line.empty()) return out;

    // A bare literal (0x108 0x107 text 0x1): message without a template.
    if (line[0] == kLiteralWrap || line[0] == kLiteral) {
        out.text = Literal(line);
        if (out.text.empty()) out.encoded_text = std::wstring(line);
        return out;
    }

    const size_t arg1 = line.find(kArg1);
    const size_t arg2 = line.find(kArg2);
    if (arg1 == std::wstring_view::npos || arg2 == std::wstring_view::npos || arg2 < arg1) {
        out.encoded_text = std::wstring(line);
        return out;
    }
    out.sender = Literal(line, arg1 + 1, arg2);
    if (out.sender.empty()) {
        out.encoded_text = std::wstring(line);
        return out;
    }

    // Message argument: up to the 0x1 that closes it, i.e. the last one of the line.
    std::wstring_view message = line.substr(arg2 + 1);
    if (!message.empty() && message.back() == kEnd) message.remove_suffix(1);
    // Plain text is exactly one literal: [0x108] 0x107 text 0x1.
    std::wstring_view plain = message;
    if (!plain.empty() && plain[0] == kLiteralWrap) plain.remove_prefix(1);
    if (!plain.empty() && plain[0] == kLiteral) {
        const size_t end = plain.find(kEnd);
        if (end == std::wstring_view::npos || end + 1 == plain.size()) {
            out.text = std::wstring(plain.substr(1, end == std::wstring_view::npos ? std::wstring_view::npos : end - 1));
            return out;
        }
    }
    out.encoded_text = std::wstring(message);
    return out;
}

}
