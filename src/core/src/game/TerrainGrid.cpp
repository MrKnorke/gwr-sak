#include "TerrainGrid.h"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <limits>

namespace gwr::terrain {

namespace {

// Keeps the grid at a few MB even for maps with unusual pathing bounds; the cell grows instead.
constexpr int64_t kMaxCells = 4'000'000;

struct Run {
    int start, end;  // [start, end) in local cell columns
};

// Same test as GWToolbox: does the trapezoid cover any part of the cell?
bool BoxTouches(float cx0, float cy0, float cx1, float cy1, const Trap& t)
{
    if (cy1 <= t.yb || cy0 >= t.yt) return false;
    const float height = t.yt - t.yb;
    if (height < 0.001f) return cx1 > std::min(t.xbl, t.xtl) && cx0 < std::max(t.xbr, t.xtr);
    const float lo = (std::max(cy0, t.yb) - t.yb) / height;
    const float hi = (std::min(cy1, t.yt) - t.yb) / height;
    const float left = std::min(t.xbl + lo * (t.xtl - t.xbl), t.xbl + hi * (t.xtl - t.xbl));
    const float right = std::max(t.xbr + lo * (t.xtr - t.xbr), t.xbr + hi * (t.xtr - t.xbr));
    return cx1 > left && cx0 < right;
}

bool CellTouches(float cx0, float cy0, float cell, const Trap& t)
{
    return BoxTouches(cx0, cy0, cx0 + cell, cy0 + cell, t);
}

bool Finite(const Trap& t)
{
    return std::isfinite(t.xtl) && std::isfinite(t.xtr) && std::isfinite(t.yt) && std::isfinite(t.xbl) && std::isfinite(t.xbr) &&
           std::isfinite(t.yb);
}

// Bottom edge first, so yb <= yt.
Trap Normalized(const Trap& t)
{
    if (t.yb <= t.yt) return t;
    return Trap{t.xbl, t.xbr, t.yb, t.xtl, t.xtr, t.yt};
}

// Calls emit(start, end) for every maximal run of indices i in [0, n) with pred(i).
template <class Pred, class Emit>
void Runs(int n, Pred pred, Emit emit)
{
    int start = -1;
    for (int i = 0; i < n; ++i) {
        if (pred(i)) {
            if (start < 0) start = i;
        }
        else if (start >= 0) {
            emit(start, i);
            start = -1;
        }
    }
    if (start >= 0) emit(start, n);
}

}

bool Touches(const Trap& raw, float x0, float y0, float x1, float y1)
{
    if (!Finite(raw)) return false;
    return BoxTouches(std::min(x0, x1), std::min(y0, y1), std::max(x0, x1), std::max(y0, y1), Normalized(raw));
}

Grid Build(std::span<const Trap> traps, float cell, bool with_walkable)
{
    Grid g;
    if (!(cell > 0) || !std::isfinite(cell)) return g;

    std::vector<Trap> valid;
    valid.reserve(traps.size());
    float min_x = std::numeric_limits<float>::max(), min_y = min_x;
    float max_x = std::numeric_limits<float>::lowest(), max_y = max_x;
    for (const auto& raw : traps) {
        if (!Finite(raw)) continue;
        const Trap t = Normalized(raw);
        valid.push_back(t);
        min_x = std::min({min_x, t.xtl, t.xbl});
        max_x = std::max({max_x, t.xtr, t.xbr});
        min_y = std::min(min_y, t.yb);
        max_y = std::max(max_y, t.yt);
    }
    if (valid.empty()) return g;

    int x0 = 0, y0 = 0, w = 0, h = 0;
    for (;;) {
        x0 = static_cast<int>(std::floor(min_x / cell)) - 1;
        y0 = static_cast<int>(std::floor(min_y / cell)) - 1;
        w = static_cast<int>(std::ceil(max_x / cell)) + 1 - x0;
        h = static_cast<int>(std::ceil(max_y / cell)) + 1 - y0;
        if (static_cast<int64_t>(w) * h <= kMaxCells) break;
        cell *= 2;
    }

    std::vector<uint8_t> walk(static_cast<size_t>(w) * h, 0);
    for (const auto& t : valid) {
        const int ty0 = std::max(0, static_cast<int>(std::floor(t.yb / cell)) - y0);
        const int ty1 = std::min(h - 1, static_cast<int>(std::ceil(t.yt / cell)) - y0);
        const int tx0 = std::max(0, static_cast<int>(std::floor(std::min(t.xtl, t.xbl) / cell)) - x0);
        const int tx1 = std::min(w - 1, static_cast<int>(std::ceil(std::max(t.xtr, t.xbr) / cell)) - x0);
        for (int cy = ty0; cy <= ty1; ++cy) {
            for (int cx = tx0; cx <= tx1; ++cx) {
                auto& c = walk[static_cast<size_t>(cy) * w + cx];
                if (!c && CellTouches((x0 + cx) * cell, (y0 + cy) * cell, cell, t)) c = 1;
            }
        }
    }
    auto at = [&](int cx, int cy) -> bool {
        return cx >= 0 && cy >= 0 && cx < w && cy < h && walk[static_cast<size_t>(cy) * w + cx];
    };
    auto gx = [&](int cx) { return (x0 + cx) * cell; };
    auto gy = [&](int cy) { return (y0 + cy) * cell; };

    g.cell = cell;
    g.min_x = gx(0);
    g.min_y = gy(0);
    g.max_x = gx(w);
    g.max_y = gy(h);

    // Runs per row; a run with the same columns as one in the row below extends that rectangle
    // instead of starting a new one.
    auto merge = [&](bool want_walkable, std::vector<Box>& out) {
        std::vector<std::pair<Run, size_t>> open, next;
        for (int cy = 0; cy < h; ++cy) {
            next.clear();
            size_t k = 0;
            Runs(w, [&](int cx) { return at(cx, cy) == want_walkable; }, [&](int s, int e) {
                while (k < open.size() && open[k].first.start < s) ++k;
                if (k < open.size() && open[k].first.start == s && open[k].first.end == e) {
                    out[open[k].second].y1 = gy(cy + 1);
                    next.push_back(open[k]);
                }
                else {
                    out.push_back({gx(s), gy(cy), gx(e), gy(cy + 1)});
                    next.push_back({{s, e}, out.size() - 1});
                }
            });
            open.swap(next);
        }
    };
    merge(false, g.blocked);
    if (with_walkable) merge(true, g.walkable);

    // Boundary: horizontal grid lines between rows, then vertical ones between columns.
    for (int cy = 0; cy <= h; ++cy) {
        Runs(w, [&](int cx) { return at(cx, cy - 1) != at(cx, cy); }, [&](int s, int e) {
            g.edges.push_back({gx(s), gy(cy), gx(e), gy(cy)});
        });
    }
    for (int cx = 0; cx <= w; ++cx) {
        Runs(h, [&](int cy) { return at(cx - 1, cy) != at(cx, cy); }, [&](int s, int e) {
            g.edges.push_back({gx(cx), gy(s), gx(cx), gy(e)});
        });
    }
    return g;
}

}
