#include "HealpadPresets.h"

#include <algorithm>
#include <cctype>

namespace gwr::healpad {

namespace {

std::string Key(std::string_view name)
{
    std::string k(name);
    std::ranges::transform(k, k.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
    return k;
}

std::string TrimCopy(std::string_view s)
{
    const auto b = s.find_first_not_of(" \t\r\n");
    if (b == std::string_view::npos) return {};
    const auto e = s.find_last_not_of(" \t\r\n");
    return std::string(s.substr(b, e - b + 1));
}

void FitStrings(std::vector<std::string>& list, int count, bool columns)
{
    list.resize(std::min(list.size(), static_cast<size_t>(count)));
    for (auto& k : list) k = TrimCopy(k);
    while (list.size() < static_cast<size_t>(count)) {
        const int i = static_cast<int>(list.size());
        list.push_back(columns ? layout::DefaultKey(i) : layout::DefaultSelectKey(i));
    }
}

}

Preset& Preset::Sanitize()
{
    name = NormalizeName(name);
    if (mode != "keys") mode = "direct";
    cols = layout::Clamp(cols, layout::kMinCols, layout::kMaxCols);
    delay_ms = layout::Clamp(delay_ms, layout::kMinDelayMs, layout::kMaxDelayMs);
    FitStrings(keys, cols, true);
    FitStrings(row_keys, layout::kSelectKeys, false);
    slots.resize(std::min(slots.size(), static_cast<size_t>(cols)));
    for (auto& s : slots) s = layout::Clamp(s, 1, 8);
    while (slots.size() < static_cast<size_t>(cols)) slots.push_back(layout::DefaultSlot(static_cast<int>(slots.size())));
    colors.resize(static_cast<size_t>(cols), layout::kColorNone);
    for (auto& c : colors) c = layout::NormalizeColor(c);
    return *this;
}

std::string NormalizeName(std::string_view name)
{
    std::string out;
    bool space = false;
    for (const char c : TrimCopy(name)) {
        if (std::isspace(static_cast<unsigned char>(c))) {
            space = true;
            continue;
        }
        if (space && !out.empty()) out += ' ';
        space = false;
        out += c;
    }
    if (out.size() > kMaxNameLength) out = TrimCopy(std::string_view(out).substr(0, kMaxNameLength));
    return out;
}

std::string ValidateName(std::string_view name)
{
    return name.empty() ? "Enter a name for the configuration." : std::string{};
}

int IndexOf(const std::vector<Preset>& list, std::string_view name)
{
    const auto wanted = Key(NormalizeName(name));
    for (size_t i = 0; i < list.size(); ++i) {
        if (Key(list[i].name) == wanted) return static_cast<int>(i);
    }
    return -1;
}

PutResult Put(std::vector<Preset>& list, Preset preset)
{
    if (const int i = IndexOf(list, preset.name); i >= 0) {
        list[static_cast<size_t>(i)] = std::move(preset);
        Sort(list);
        return PutResult::Replaced;
    }
    if (list.size() >= kMaxPresets) return PutResult::Full;
    list.push_back(std::move(preset));
    Sort(list);
    return PutResult::Added;
}

bool Remove(std::vector<Preset>& list, std::string_view name)
{
    const int i = IndexOf(list, name);
    if (i < 0) return false;
    list.erase(list.begin() + i);
    return true;
}

void Sort(std::vector<Preset>& list)
{
    std::ranges::sort(list, [](const Preset& a, const Preset& b) {
        const auto ka = Key(a.name);
        const auto kb = Key(b.name);
        return ka != kb ? ka < kb : a.name < b.name;
    });
}

}
