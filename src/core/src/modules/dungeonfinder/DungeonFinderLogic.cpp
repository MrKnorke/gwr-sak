#include "DungeonFinderLogic.h"

#include <format>

namespace gwr::dungeonfinder {

namespace {

void ReplaceAll(std::string& s, std::string_view token, std::string_view value)
{
    for (size_t at = s.find(token); at != std::string::npos; at = s.find(token, at + value.size())) {
        s.replace(at, token.size(), value);
    }
}

std::string Tidy(std::string_view in)
{
    std::string out;
    out.reserve(in.size());
    for (const char c : in) {
        const char ch = (c == '\t' || c == '\r' || c == '\n') ? ' ' : c;
        if (ch == ' ' && (out.empty() || out.back() == ' ')) continue;
        out += ch;
    }
    while (!out.empty() && out.back() == ' ') out.pop_back();
    return out;
}

}

std::string FormatPost(std::string_view tmpl, std::string_view activity, std::string_view outpost, std::string_view district)
{
    std::string s(tmpl);
    ReplaceAll(s, "{activity}", activity);
    ReplaceAll(s, "{outpost}", outpost);
    ReplaceAll(s, "{district}", district);
    ReplaceAll(s, "()", "");
    ReplaceAll(s, " ,", ",");
    s = Tidy(s);
    if (s.size() <= kMaxChatLength) return s;
    size_t cut = s.rfind(' ', kMaxChatLength);
    if (cut == std::string::npos || cut < kMaxChatLength / 2) cut = kMaxChatLength;
    // Never split a UTF-8 sequence.
    while (cut > 0 && (static_cast<unsigned char>(s[cut]) & 0xC0) == 0x80) --cut;
    s.resize(cut);
    while (!s.empty() && (s.back() == ' ' || s.back() == ',' || s.back() == '-')) s.pop_back();
    return s;
}

std::string DistrictLabel(int region, int language, int district)
{
    std::string name;
    switch (region) {
    case -2: name = "International"; break;
    case 0: name = "America"; break;
    case 1: name = "Korea"; break;
    case 3: name = "China"; break;
    case 4: name = "Japan"; break;
    case 2:
        switch (language) {
        case 0: name = "Europe English"; break;
        case 2: name = "Europe French"; break;
        case 3: name = "Europe German"; break;
        case 4: name = "Europe Italian"; break;
        case 5: name = "Europe Spanish"; break;
        case 9: name = "Europe Polish"; break;
        case 10: name = "Europe Russian"; break;
        default: name = "Europe"; break;
        }
        break;
    default: break;
    }
    if (district <= 0) return name;
    if (name.empty()) return std::format("district {}", district);
    return std::format("{} {}", name, district);
}

}
