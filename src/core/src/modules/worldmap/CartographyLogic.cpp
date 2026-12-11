#include "CartographyLogic.h"

#include "CartographyData.h"

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <limits>
#include <set>

namespace gwr::cartography {

namespace {

constexpr float kGwinchesPerUnit = 96.0f;
// wm.y arrives through two divides, so it carries a few ulp; 1/64 is 1/2048 of a square.
constexpr float kCellEps = 1.0f / 64.0f;

const CartographyData::Continent* Find(int continent)
{
    for (const auto& c : CartographyData::kContinents) {
        if (c.id == continent) return &c;
    }
    return nullptr;
}

bool Sample(const CartographyData::Mask& m, int x, int y)
{
    const int lx = x - m.x0, ly = y - m.y0;
    if (lx < 0 || ly < 0 || lx >= m.width || ly >= m.height) return false;
    const size_t bit = static_cast<size_t>(ly) * m.width + lx;
    if (bit / 8 >= static_cast<size_t>(m.byte_count)) return false;
    return (m.bits[bit >> 3] >> (bit & 7)) & 1;
}

// The undercity stopped counting, so its ground still dilates into these (GWToolbox's list).
bool NeverCredits(int continent, int x, int y)
{
    return continent == 2 && y == 42 && (x == 104 || x == 105);
}

bool CreditableIn(const CartographyData::Continent& c, int continent, int x, int y)
{
    return !NeverCredits(continent, x, y) && Sample(c.creditable, x, y);
}

bool GroundNearIn(const CartographyData::Continent& c, int x, int y, int radius)
{
    for (int dy = -radius; dy <= radius; ++dy) {
        for (int dx = -radius; dx <= radius; ++dx) {
            if (Sample(c.standable_any, x + dx, y + dy)) return true;
        }
    }
    return false;
}

Rect Clip(Rect r, const CartographyData::Mask& m)
{
    return {std::max(r.x0, m.x0), std::max(r.y0, m.y0), std::min(r.x1, m.x0 + m.width), std::min(r.y1, m.y0 + m.height)};
}

}

Cell CellAt(float world_x, float world_y)
{
    return {static_cast<int>(std::floor((world_x + kCellEps) / kUnitsPerCell)), static_cast<int>(std::ceil((world_y - kCellEps) / kUnitsPerCell)) - 1};
}

bool Baked(int continent, Rect* extent)
{
    const auto* c = Find(continent);
    if (!c) return false;
    if (extent) *extent = {c->creditable.x0, c->creditable.y0, c->creditable.x0 + c->creditable.width, c->creditable.y0 + c->creditable.height};
    return true;
}

bool Creditable(int continent, int x, int y)
{
    const auto* c = Find(continent);
    return c && CreditableIn(*c, continent, x, y);
}

bool GlitchOnly(int continent, int x, int y)
{
    const auto* c = Find(continent);
    return c && !CreditableIn(*c, continent, x, y) && Sample(c->creditable_glitched, x, y);
}

bool GroundNear(int continent, int x, int y, int radius)
{
    const auto* c = Find(continent);
    return c && GroundNearIn(*c, x, y, radius);
}

std::vector<Run> FogRuns(const Bits& bits, int continent, Rect area, Fog kind)
{
    std::vector<Run> out;
    const auto* c = Find(continent);
    if (!c || bits.Empty()) return out;
    // Glitch-only and uncoverable squares need ground within one ring, which can sit a square
    // outside the credit mask.
    const Rect r = kind == Fog::Coverable ? Clip(area, c->creditable)
                                          : Rect{std::max(area.x0, c->standable_any.x0 - 1), std::max(area.y0, c->standable_any.y0 - 1),
                                                 std::min(area.x1, c->standable_any.x0 + c->standable_any.width + 1),
                                                 std::min(area.y1, c->standable_any.y0 + c->standable_any.height + 1)};
    auto matches = [&](int x, int y) {
        if (!bits.InGrid(x, y) || bits.Explored(x, y)) return false;
        const bool creditable = CreditableIn(*c, continent, x, y);
        switch (kind) {
        case Fog::Coverable: return creditable;
        case Fog::GlitchOnly: return !creditable && Sample(c->creditable_glitched, x, y);
        case Fog::Uncoverable:
            return !creditable && !Sample(c->creditable_glitched, x, y) && GroundNearIn(*c, x, y, kRevealRadius);
        }
        return false;
    };
    for (int y = r.y0; y < r.y1; ++y) {
        int start = std::numeric_limits<int>::min();
        for (int x = r.x0; x <= r.x1; ++x) {
            const bool m = x < r.x1 && matches(x, y);
            if (m && start == std::numeric_limits<int>::min()) start = x;
            if (!m && start != std::numeric_limits<int>::min()) {
                out.push_back({y, start, x});
                start = std::numeric_limits<int>::min();
            }
        }
    }
    return out;
}

Progress Count(const Bits& bits, int continent, Rect area)
{
    Progress p;
    const auto* c = Find(continent);
    if (!c) return p;
    const Rect r = Clip(area, c->creditable);
    for (int y = r.y0; y < r.y1; ++y) {
        for (int x = r.x0; x < r.x1; ++x) {
            // Squares outside the game's grid can never be explored: they are no fog either.
            if (!bits.InGrid(x, y) || !CreditableIn(*c, continent, x, y)) continue;
            ++p.total;
            if (bits.Explored(x, y)) ++p.explored;
        }
    }
    return p;
}

int Reveals(const Bits& bits, int continent, int x, int y, int radius)
{
    const auto* c = Find(continent);
    if (!c) return 0;
    int n = 0;
    for (int dy = -radius; dy <= radius; ++dy) {
        for (int dx = -radius; dx <= radius; ++dx) {
            const int fx = x + dx, fy = y + dy;
            if (bits.InGrid(fx, fy) && !bits.Explored(fx, fy) && CreditableIn(*c, continent, fx, fy)) ++n;
        }
    }
    return n;
}

std::vector<Cell> StandableCells(std::span<const terrain::Trap> traps, float origin_x, float origin_y)
{
    std::set<Cell> cells;
    // World x = game x / 96 + origin x, world y = -game y / 96 + origin y.
    auto game_x = [&](float wx) { return (wx - origin_x) * kGwinchesPerUnit; };
    auto game_y = [&](float wy) { return -(wy - origin_y) * kGwinchesPerUnit; };
    for (const auto& t : traps) {
        if (!std::isfinite(t.xtl) || !std::isfinite(t.xtr) || !std::isfinite(t.xbl) || !std::isfinite(t.xbr) || !std::isfinite(t.yt) ||
            !std::isfinite(t.yb)) {
            continue;
        }
        const float wx0 = std::min(t.xtl, t.xbl) / kGwinchesPerUnit + origin_x, wx1 = std::max(t.xtr, t.xbr) / kGwinchesPerUnit + origin_x;
        const float wy0 = -std::max(t.yt, t.yb) / kGwinchesPerUnit + origin_y, wy1 = -std::min(t.yt, t.yb) / kGwinchesPerUnit + origin_y;
        const int cx0 = static_cast<int>(std::floor(wx0 / kUnitsPerCell)), cx1 = static_cast<int>(std::floor(wx1 / kUnitsPerCell));
        const int cy0 = static_cast<int>(std::floor(wy0 / kUnitsPerCell)), cy1 = static_cast<int>(std::floor(wy1 / kUnitsPerCell));
        if (static_cast<int64_t>(cx1 - cx0 + 1) * (cy1 - cy0 + 1) > 4096) continue;  // nonsense coordinates
        for (int cy = cy0; cy <= cy1; ++cy) {
            for (int cx = cx0; cx <= cx1; ++cx) {
                if (cells.contains({cx, cy})) continue;
                const float bx0 = game_x(cx * kUnitsPerCell), bx1 = game_x((cx + 1) * kUnitsPerCell);
                const float by0 = game_y((cy + 1) * kUnitsPerCell), by1 = game_y(cy * kUnitsPerCell);
                if (terrain::Touches(t, bx0, by0, bx1, by1)) cells.insert({cx, cy});
            }
        }
    }
    return {cells.begin(), cells.end()};
}

int BestStandCell(std::span<const Cell> cells, std::span<const int> reveals, Cell from, std::span<const Cell> skip)
{
    int best = -1;
    float best_value = 0;
    for (size_t i = 0; i < cells.size() && i < reveals.size(); ++i) {
        if (reveals[i] <= 0 || std::ranges::find(skip, cells[i]) != skip.end()) continue;
        const float dx = static_cast<float>(cells[i].x - from.x), dy = static_cast<float>(cells[i].y - from.y);
        // A square crediting several is worth a few extra steps (GWToolbox's ranking).
        const float value = static_cast<float>(reveals[i]) / (std::sqrt(dx * dx + dy * dy) + 2.0f);
        if (value > best_value) {
            best_value = value;
            best = static_cast<int>(i);
        }
    }
    return best;
}

namespace {

std::optional<ImageFit> FitAll(std::span<const ImageAnchor> a)
{
    if (a.size() < 2) return std::nullopt;
    const auto n = static_cast<float>(a.size());
    float px = 0, py = 0, wx = 0, wy = 0;
    for (const auto& p : a) {
        px += p.px, py += p.py, wx += p.wx, wy += p.wy;
    }
    px /= n, py /= n, wx /= n, wy /= n;
    float num = 0, den = 0;
    for (const auto& p : a) {
        num += (p.px - px) * (p.wx - wx) + (p.py - py) * (p.wy - wy);
        den += (p.px - px) * (p.px - px) + (p.py - py) * (p.py - py);
    }
    // Anchors within ~5% of the picture's width of each other say nothing about its scale.
    if (den < 0.0025f || num <= 0) return std::nullopt;
    ImageFit f;
    f.scale = num / den;
    f.ox = wx - f.scale * px;
    f.oy = wy - f.scale * py;
    return f;
}

float Miss(const ImageFit& f, const ImageAnchor& a)
{
    return std::hypot(f.X(a.px) - a.wx, f.Y(a.py) - a.wy);
}

}

std::optional<ImageFit> FitImage(std::span<const ImageAnchor> anchors)
{
    std::vector<ImageAnchor> a(anchors.begin(), anchors.end());
    auto fit = FitAll(a);
    while (fit && a.size() >= 3) {
        // The worst anchor goes when it misses by over 8% of the picture's width and twice the next.
        size_t worst = 0;
        float worst_miss = -1, next_miss = 0;
        for (size_t i = 0; i < a.size(); ++i) {
            const float m = Miss(*fit, a[i]);
            if (m > worst_miss) {
                next_miss = worst_miss;
                worst_miss = m;
                worst = i;
            }
            else {
                next_miss = std::max(next_miss, m);
            }
        }
        if (worst_miss <= 0.08f * fit->scale || worst_miss <= 2 * std::max(next_miss, 0.0f)) break;
        a.erase(a.begin() + static_cast<std::ptrdiff_t>(worst));
        fit = FitAll(a);
    }
    return fit;
}

}
