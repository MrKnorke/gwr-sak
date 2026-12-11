#include "HealpadLayout.h"

#include <algorithm>
#include <cmath>

namespace gwr::healpad::layout {

namespace {
constexpr std::array<uint32_t, 6> kSwatches = {0x00000000, 0xFFE5484D, 0xFFF5D90A, 0xFF3B82F6, 0xFF30C463, 0xFFFFFFFF};
constexpr std::array<uint32_t, 6> kTintAlpha = {0x00, 0x33, 0x2B, 0x33, 0x2E, 0x24};
}

int ColumnColorCount()
{
    return static_cast<int>(kSwatches.size());
}

int NormalizeColor(int index)
{
    return index >= 0 && index < ColumnColorCount() ? index : kColorNone;
}

uint32_t ColumnSwatchArgb(int index)
{
    return kSwatches[static_cast<size_t>(NormalizeColor(index))];
}

uint32_t ColumnTintArgb(int index)
{
    const auto i = static_cast<size_t>(NormalizeColor(index));
    return (kTintAlpha[i] << 24) | (kSwatches[i] & 0x00FFFFFF);
}

std::string DefaultKey(int col)
{
    return std::to_string(col + 1);
}

std::string DefaultSelectKey(int)
{
    return {};
}

int DefaultSlot(int col)
{
    return Clamp(col + 1, 1, 8);
}

int Clamp(int v, int min, int max)
{
    return std::max(min, std::min(v, max));
}

int ColAt(float x, int width, int cols)
{
    if (width <= 0 || cols <= 0 || x < 0 || x >= static_cast<float>(width)) return -1;
    return std::min(cols - 1, static_cast<int>(x * static_cast<float>(cols) / static_cast<float>(width)));
}

float LineAt(int index, int size, int count)
{
    return count <= 0 ? 0.0f : static_cast<float>(index) * static_cast<float>(size) / static_cast<float>(count);
}

int BarAt(const std::vector<BarRect>& bars, float x, float y)
{
    for (size_t i = 0; i < bars.size(); ++i) {
        const auto& b = bars[i];
        if (b.w > 0 && b.h > 0 && x >= b.x && x < b.x + b.w && y >= b.y && y < b.y + b.h) return static_cast<int>(i);
    }
    return -1;
}

BarRect AlignBars(std::vector<BarRect>& bars)
{
    if (bars.empty()) return {};
    float left = bars.front().x, right = bars.front().x + bars.front().w;
    for (const auto& b : bars) {
        left = std::max(left, b.x);
        right = std::min(right, b.x + b.w);
    }
    if (right - left > 2) {
        for (auto& b : bars) {
            b.x = left;
            b.w = right - left;
        }
    }
    float x0 = bars.front().x, y0 = bars.front().y;
    float x1 = x0 + bars.front().w, y1 = y0 + bars.front().h;
    for (const auto& b : bars) {
        x0 = std::min(x0, b.x);
        y0 = std::min(y0, b.y);
        x1 = std::max(x1, b.x + b.w);
        y1 = std::max(y1, b.y + b.h);
    }
    return {x0, y0, x1 - x0, y1 - y0};
}

std::array<int, 2> ToggleAnchor(int gx, int gy, int gw, int gh, int size, int screen_w, int screen_h, float along)
{
    const float t = std::isfinite(along) ? std::clamp(along, 0.0f, 1.0f) : 0.0f;
    const int offset = static_cast<int>(std::lround(t * static_cast<float>(std::max(0, gw - size))));
    const int x = Clamp(gx + offset, 0, std::max(0, screen_w - size));
    int y;
    if (gy - size >= 0) y = gy - size;
    else if (gy + gh + size <= screen_h) y = gy + gh;
    else y = std::max(0, gy);
    return {x, y};
}

float ToggleAlong(float x, int gx, int gw, int size)
{
    const int span = gw - size;
    if (span <= 0 || !std::isfinite(x)) return 0.0f;
    return std::clamp((x - static_cast<float>(gx)) / static_cast<float>(span), 0.0f, 1.0f);
}

}
