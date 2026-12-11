#pragma once

#include <cstdint>
#include <map>
#include <span>
#include <vector>

// Pings and drawings on the compass, game independent: what the game reports (other players'
// strokes, terrain and agent pings) and the strokes you draw on the minimap yourself, batched for
// GW::UI::DrawOnCompass the way GWToolbox++'s PingsLinesRenderer does (MIT).
namespace gwr::compass {

// Compass packets carry positions in gwinches / 96.
constexpr float kDrawingScale = 96.0f;
constexpr uint64_t kLineTimeoutMs = 5000;
constexpr uint64_t kLineFadeMs = 2000;
constexpr uint32_t kPingMs = 3000;
constexpr size_t kMaxPointsPerBatch = 7;  // the packet takes 8; GWToolbox sends at 7

struct Point {
    float x = 0, y = 0;
};
struct IntPoint {
    int x = 0, y = 0;
};

inline Point FromCompass(IntPoint p)
{
    return {static_cast<float>(p.x) * kDrawingScale, static_cast<float>(p.y) * kDrawingScale};
}
IntPoint ToCompass(Point p);

struct Segment {
    Point a, b;
    uint64_t start_ms = 0;
};

struct Ping {
    Point pos;
    uint32_t agent_id = 0;  // follows the agent when set
    uint64_t start_ms = 0;
    uint32_t duration_ms = kPingMs;
    uint32_t color = 0;  // ARGB from the game, 0 = the minimap's ping colour
};

// 1 while fresh, falling to 0 over the last kLineFadeMs before kLineTimeoutMs.
float LineAlpha(uint64_t start_ms, uint64_t now_ms);

class Store {
public:
    // A compass drawing message (kCompassDraw): a single point opening a new session is a ping,
    // more points are a stroke; a further message of the same session continues the stroke.
    void OnDraw(uint32_t player, uint32_t session, std::span<const IntPoint> pts, uint64_t now);
    void AddPing(Point pos, uint32_t color, uint64_t now);
    // Repeated pings on the same agent extend the running one instead of stacking.
    void AddAgentPing(uint32_t agent_id, uint64_t now);
    void AddSegment(Point a, Point b, uint64_t now);
    void Expire(uint64_t now);
    void Clear();

    const std::vector<Segment>& Segments() const { return segments_; }
    const std::vector<Ping>& Pings() const { return pings_; }

private:
    struct PlayerStroke {
        uint32_t session = 0;
        bool has_last = false;
        Point last;
    };
    std::map<uint32_t, PlayerStroke> players_;
    std::vector<Segment> segments_;
    std::vector<Ping> pings_;
};

// A batch for GW::UI::DrawOnCompass.
struct Batch {
    uint32_t session = 0;
    std::vector<IntPoint> points;
};

// Your own mouse strokes on the minimap: a click is a ping, a drag a stroke. Points are queued
// every 25 ms and sent in batches of 7 or every 250 ms; the stroke is shown locally right away.
class Sender {
public:
    void Down(Point p, uint64_t now);
    void Move(Point p, uint64_t now, Store& local);
    void Up(uint64_t now, Store& local);
    // Drops the press without sending anything (a click that targeted an agent instead).
    void Cancel();
    bool Active() const { return down_; }

    // The next batch to send, if any.
    bool TakeBatch(Batch* out);

private:
    void Accept(uint64_t now, Store& local);
    void Flush();
    void BumpSession();

    bool down_ = false;
    bool moved_ = false;
    bool has_pending_ = false;
    Point last_;     // last point drawn and queued
    Point pending_;  // latest mouse position, not queued yet
    uint64_t last_queued_ = 0;
    uint64_t last_sent_ = 0;
    int session_ = 0;
    std::vector<IntPoint> queue_;
    std::vector<Batch> ready_;
};

}
