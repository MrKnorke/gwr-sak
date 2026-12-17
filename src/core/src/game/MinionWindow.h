#pragma once

#include <cstdint>
#include <mutex>
#include <utility>
#include <vector>

// Rows of the "Companions" window (pets, allies, minions, summons), in screen pixels. The window
// publishes them every frame it is drawn, so other modules (the Healpad grid) can lie on them like
// they lie on the party window's health bars. Empty while the window is not shown.
namespace gwr::core::minion_window {

struct Row {
    uint32_t agent_id = 0;
    float x = 0, y = 0, w = 0, h = 0;
};

namespace detail {
inline std::mutex g_mutex;
inline std::vector<Row> g_rows;
}

inline void SetRows(std::vector<Row> rows)
{
    std::scoped_lock lock(detail::g_mutex);
    detail::g_rows = std::move(rows);
}

inline std::vector<Row> Rows()
{
    std::scoped_lock lock(detail::g_mutex);
    return detail::g_rows;
}

}
