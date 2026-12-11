#pragma once

#include "HealpadLayout.h"

#include <string>
#include <string_view>
#include <vector>

// Named healpad configurations, ported from the GWR Hub app (HealbotPresets.java).
// A preset holds columns, delay, mode, select/skill keys, skill slots and column colors.
// Rows and position come from the party window; the eye is not part of it.
namespace gwr::healpad {

inline constexpr size_t kMaxNameLength = 32;
inline constexpr size_t kMaxPresets = 30;

enum class PutResult { Added, Replaced, Full };

struct Preset {
    std::string name;
    std::string mode = "direct";  // "direct" (GWCA) or "keys" (key presses, like the app)
    int cols = layout::kDefaultCols;
    int delay_ms = layout::kDefaultDelayMs;
    std::vector<std::string> keys;      // skill key per column (keys mode)
    std::vector<std::string> row_keys;  // select key per party member 1..12 (keys mode)
    std::vector<int> slots;             // skill bar slot per column (direct mode)
    std::vector<int> colors;

    // Clamp values, exactly one key/slot/color per column and one select key per party member.
    Preset& Sanitize();
};

std::string NormalizeName(std::string_view name);
// Error text for a normalized name, empty when it is fine.
std::string ValidateName(std::string_view name);
int IndexOf(const std::vector<Preset>& list, std::string_view name);
PutResult Put(std::vector<Preset>& list, Preset preset);
bool Remove(std::vector<Preset>& list, std::string_view name);
void Sort(std::vector<Preset>& list);

}
