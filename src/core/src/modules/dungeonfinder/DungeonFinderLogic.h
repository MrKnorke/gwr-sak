#pragma once

// Game-independent parts of the Dungeon Finder module, shared with the unit tests.

#include <string>
#include <string_view>

namespace gwr::dungeonfinder {

// Guild Wars cuts longer chat lines.
inline constexpr size_t kMaxChatLength = 120;

inline constexpr std::string_view kDefaultTemplate = "LFG {activity} - meet in {outpost} ({district}), PM me for an invite!";

// Fills {activity}, {outpost} and {district} into the template, collapses runs of spaces,
// drops a "()" left by an empty value and cuts the result to kMaxChatLength at a word boundary.
std::string FormatPost(std::string_view tmpl, std::string_view activity, std::string_view outpost, std::string_view district);

// "Europe English 1", "America 2", "International 3" from GW::Map::GetRegion(), GetLanguage()
// and GetDistrict() (as plain ints). District 0 or less leaves the number out.
std::string DistrictLabel(int region, int language, int district);

}
