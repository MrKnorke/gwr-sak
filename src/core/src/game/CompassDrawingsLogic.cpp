#include "CompassDrawingsLogic.h"

#include <algorithm>
#include <cmath>

namespace gwr::compass {

namespace {
constexpr uint64_t kQueueIntervalMs = 25;
constexpr uint64_t kSendIntervalMs = 250;
}

IntPoint ToCompass(Point p)
{
    return {static_cast<int>(std::lroundf(p.x / kDrawingScale)), static_cast<int>(std::lroundf(p.y / kDrawingScale))};
}

float LineAlpha(uint64_t start_ms, uint64_t now_ms)
{
    if (now_ms < start_ms) return 1.0f;
    const uint64_t age = now_ms - start_ms;
    if (age >= kLineTimeoutMs) return 0.0f;
    const uint64_t left = kLineTimeoutMs - age;
    return left >= kLineFadeMs ? 1.0f : static_cast<float>(left) / static_cast<float>(kLineFadeMs);
}

void Store::OnDraw(uint32_t player, uint32_t session, std::span<const IntPoint> pts, uint64_t now)
{
    if (pts.empty()) return;
    const auto found = players_.find(player);
    const bool new_session = found == players_.end() || found->second.session != session;
    auto& stroke = players_[player];
    stroke.session = session;
    if (new_session) {
        stroke.has_last = false;
        if (pts.size() == 1) {
            AddPing(FromCompass(pts[0]), 0, now);
            return;
        }
    }
    Point prev = stroke.has_last ? stroke.last : FromCompass(pts[0]);
    for (size_t i = stroke.has_last ? 0 : 1; i < pts.size(); ++i) {
        const Point p = FromCompass(pts[i]);
        AddSegment(prev, p, now);
        prev = p;
    }
    stroke.last = prev;
    stroke.has_last = true;
}

void Store::AddPing(Point pos, uint32_t color, uint64_t now)
{
    pings_.push_back({pos, 0, now, kPingMs, color});
}

void Store::AddAgentPing(uint32_t agent_id, uint64_t now)
{
    for (auto& p : pings_) {
        if (p.agent_id == agent_id && now - p.start_ms <= p.duration_ms) {
            p.duration_ms = static_cast<uint32_t>(now - p.start_ms) + kPingMs;
            return;
        }
    }
    pings_.push_back({{}, agent_id, now, kPingMs, 0});
}

void Store::AddSegment(Point a, Point b, uint64_t now)
{
    segments_.push_back({a, b, now});
}

void Store::Expire(uint64_t now)
{
    std::erase_if(segments_, [now](const Segment& s) { return now >= s.start_ms && now - s.start_ms >= kLineTimeoutMs; });
    std::erase_if(pings_, [now](const Ping& p) { return now >= p.start_ms && now - p.start_ms > p.duration_ms; });
}

void Store::Clear()
{
    players_.clear();
    segments_.clear();
    pings_.clear();
}

void Sender::Down(Point p, uint64_t now)
{
    down_ = true;
    moved_ = false;
    has_pending_ = false;
    last_ = p;
    queue_.clear();
    last_sent_ = now;
    last_queued_ = now;
}

void Sender::Move(Point p, uint64_t now, Store& local)
{
    if (!down_) return;
    pending_ = p;
    has_pending_ = true;
    if (!moved_) {
        // A new stroke: its start point opens the batch, so the first batch always has two points
        // and is never mistaken for a ping.
        moved_ = true;
        BumpSession();
        queue_.push_back(ToCompass(last_));
    }
    else if (now - last_queued_ < kQueueIntervalMs && now - last_sent_ < kSendIntervalMs) {
        return;
    }
    Accept(now, local);
}

void Sender::Up(uint64_t now, Store& local)
{
    if (!down_) return;
    down_ = false;
    if (moved_) {
        if (has_pending_) Accept(now, local);
    }
    else {
        BumpSession();
        queue_.push_back(ToCompass(last_));
        local.AddPing(last_, 0, now);
    }
    Flush();
}

void Sender::Cancel()
{
    down_ = false;
    moved_ = false;
    has_pending_ = false;
    queue_.clear();
}

bool Sender::TakeBatch(Batch* out)
{
    if (ready_.empty()) return false;
    *out = std::move(ready_.front());
    ready_.erase(ready_.begin());
    return true;
}

void Sender::Accept(uint64_t now, Store& local)
{
    has_pending_ = false;
    local.AddSegment(last_, pending_, now);
    last_ = pending_;
    queue_.push_back(ToCompass(pending_));
    last_queued_ = now;
    if (queue_.size() >= kMaxPointsPerBatch || now - last_sent_ >= kSendIntervalMs) {
        last_sent_ = now;
        Flush();
    }
}

void Sender::Flush()
{
    if (queue_.empty()) return;
    ready_.push_back({static_cast<uint32_t>(session_), std::move(queue_)});
    queue_.clear();
}

void Sender::BumpSession()
{
    if (--session_ < 0) session_ = 7;
}

}
