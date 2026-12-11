#pragma once

#include <atomic>
#include <bitset>
#include <cstdint>
#include <vector>

// Path finding on a map's pathing trapezoids, ported from GWToolbox++ Pathing (MIT):
//  - every shared edge between two walkable trapezoids (also across pathing planes) is a portal,
//  - portal end points at corners a path can bend around are the graph's points,
//  - a funnel walk through the portals from every point finds the points it can see
//    (the visibility graph, built once per map),
//  - a search inserts start and goal the same way and runs A* over that graph.
// Edges remember the planes they cross, so a search can avoid planes the game currently
// blocks (closed gates). Unlike GWToolbox there are no teleporters or travel portals.
// Game independent and unit tested; the game side copies the map into MapData.
namespace gwr::pathing {

constexpr size_t kMaxLayers = 192;
using LayerSet = std::bitset<kMaxLayers>;

struct Vec2 {
    float x = 0, y = 0;
};

// One pathing trapezoid in game coordinates (gwinches): horizontal top and bottom edges.
struct Trapezoid {
    float xtl = 0, xtr = 0, yt = 0, xbl = 0, xbr = 0, yb = 0;
    uint32_t layer = 0;                     // index of its pathing plane
    int32_t adjacent[4] = {-1, -1, -1, -1};  // top-left, top-right, bottom-left, bottom-right (index or -1)
    int32_t portal_left = -1;               // index into MapData::portals or -1
    int32_t portal_right = -1;
};

// A plane portal: where the side of trapezoids of one plane meets those of another.
struct PlanePortal {
    int32_t pair = -1;    // the matching portal on the other plane
    uint32_t flags = 0;   // 0x4: not used for path finding
    std::vector<int32_t> traps;
};

struct MapData {
    std::vector<Trapezoid> traps;
    std::vector<PlanePortal> portals;
};

enum class Status { Ok, NoGraph, NoStart, NoGoal, NoPath };

struct Path {
    Status status = Status::NoGraph;
    std::vector<Vec2> points;  // start .. goal (start and goal moved onto walkable ground if needed)
    float cost = 0;            // length in gwinches
};

class Graph {
public:
    // Builds the visibility graph; takes a while on large maps, so call it on a worker thread.
    // Setting *cancel stops early and leaves an empty graph.
    explicit Graph(MapData data, const std::atomic<bool>* cancel = nullptr);

    // Thread safe. start_layer picks among overlapping planes (bridges) at the start.
    [[nodiscard]] Path Search(Vec2 start, uint32_t start_layer, Vec2 goal, const LayerSet& blocked = {}) const;

    [[nodiscard]] bool Empty() const { return points_.empty(); }
    [[nodiscard]] size_t PointCount() const { return points_.size(); }
    [[nodiscard]] size_t EdgeCount() const;

private:
    struct Point {
        Vec2 pos;
        uint32_t portals[2];
        bool viable;
    };
    struct Portal {
        uint32_t trap;      // the trapezoid this side of the portal belongs to
        uint32_t other;     // the same portal seen from the neighbour
        uint32_t point[2];  // left and right end, looking out of trap
    };
    struct Edge {
        uint32_t to;
        float dist;
        uint32_t layers;  // index into layer_sets_
    };
    struct Neighbour {
        uint32_t trap;
        uint8_t edge;  // 0 top, 1 right, 2 bottom, 3 left (seen from the first trapezoid)
    };
    struct Located {
        int32_t trap = -1;
        Vec2 pos;
    };
    class Walker;

    void FindNeighbours(uint32_t t, std::vector<Neighbour>& out, std::vector<uint32_t>& stamp, uint32_t& cur) const;
    bool IsNeighbourOf(int32_t a, uint32_t b, std::vector<uint32_t>& stamp, uint32_t& cur) const;
    void Link(uint32_t t1, const Neighbour& n, std::vector<uint32_t>& stamp, uint32_t& cur);
    void AddPortalPair(uint32_t t1, uint32_t t2, Vec2 a, bool a_viable, Vec2 b, bool b_viable);
    void BuildVisibility(const std::atomic<bool>* cancel);
    [[nodiscard]] Located Locate(Vec2 p, int64_t layer) const;
    [[nodiscard]] bool Contains(const Trapezoid& t, Vec2 p) const;

    MapData map_;
    std::vector<Point> points_;
    std::vector<Portal> portals_;
    std::vector<std::vector<uint32_t>> trap_portals_;  // portals belonging to each trapezoid
    std::vector<std::vector<Edge>> edges_;             // per point
    std::vector<LayerSet> layer_sets_;                 // [0] is the empty set
};

}
