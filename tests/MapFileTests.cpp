// Map files from Gw.dat: bounds and pathing trapezoids, from a hand-built "ffna" file.
#include <MapFile.h>

#include <catch2/catch_test_macros.hpp>

#include <cstring>
#include <vector>

using namespace gwr;

namespace {

struct Bytes {
    std::vector<uint8_t> data;

    template <class T>
    Bytes& Put(T v)
    {
        const auto at = data.size();
        data.resize(at + sizeof(T));
        std::memcpy(data.data() + at, &v, sizeof(T));
        return *this;
    }
    Bytes& Put(const Bytes& other)
    {
        data.insert(data.end(), other.data.begin(), other.data.end());
        return *this;
    }
    Bytes& Zeros(size_t n)
    {
        data.resize(data.size() + n, 0);
        return *this;
    }
    Bytes& Tag(uint8_t tag, const Bytes& body)
    {
        Put(tag).Put(static_cast<uint32_t>(body.data.size()));
        return Put(body);
    }
};

struct TrapRow {
    float yt, yb, xtl, xtr, xbl, xbr;
};

Bytes Plane(const std::vector<TrapRow>& traps, uint32_t polys = 2)
{
    Bytes p;
    Bytes counts;
    counts.Put(polys).Put(0u).Put(static_cast<uint32_t>(traps.size())).Put(0u).Put(0u).Put(0u).Put(0u).Put(0u);
    p.Tag(0, counts);
    p.Tag(11, Bytes().Zeros(polys * 8));
    p.Tag(1, Bytes().Zeros(12));
    Bytes rows;
    for (const auto& t : traps) {
        rows.Zeros(16).Put(uint16_t{0}).Put(uint16_t{0});  // neighbours, portals
        rows.Put(t.yt).Put(t.yb).Put(t.xtl).Put(t.xtr).Put(t.xbl).Put(t.xbr);
    }
    p.Tag(2, rows);
    for (const uint8_t tag : {uint8_t{3}, uint8_t{4}, uint8_t{5}, uint8_t{6}, uint8_t{10}, uint8_t{9}}) p.Tag(tag, Bytes().Zeros(tag == 3 ? 7 : 0));
    return p;
}

Bytes Chunk(uint32_t id, const Bytes& body)
{
    Bytes c;
    c.Put(id).Put(static_cast<uint32_t>(body.data.size()));
    return c.Put(body);
}

Bytes Info(float min_x, float min_y, float max_x, float max_y)
{
    Bytes b;
    b.Put(0x12345678u).Put(uint8_t{1}).Put(min_x).Put(min_y).Put(max_x).Put(max_y).Zeros(8);
    return b;
}

Bytes Pathfinding(const std::vector<Bytes>& planes, uint32_t signature = map_file::kPathfindingSignature)
{
    Bytes b;
    b.Put(signature).Put(5u).Put(0u);
    b.Tag(7, Bytes().Zeros(10));
    Bytes body;
    body.Put(static_cast<uint32_t>(planes.size()));
    for (const auto& p : planes) body.Put(p);
    return b.Tag(8, body);
}

Bytes File(const std::vector<Bytes>& chunks)
{
    Bytes f;
    f.data = {'f', 'f', 'n', 'a', 3};
    for (const auto& c : chunks) f.Put(c);
    return f;
}

Bytes GoodFile()
{
    return File({Chunk(0x20000001, Bytes().Zeros(20)), Chunk(map_file::kChunkInfo, Info(-1000, -2000, 3000, 4000)),
                 Chunk(map_file::kChunkPathfinding,
                       Pathfinding({Plane({{100, 0, 10, 90, 0, 100}, {200, 100, 10, 90, 10, 90}}), Plane({{50, -50, -10, 10, -20, 20}}, 0)}))});
}

}

TEST_CASE("map file: bounds and the trapezoids of every plane")
{
    const Bytes f = GoodFile();
    map_file::Shape shape;
    REQUIRE(map_file::Parse(f.data, &shape));
    CHECK(shape.min_x == -1000);
    CHECK(shape.min_y == -2000);
    CHECK(shape.max_x == 3000);
    CHECK(shape.max_y == 4000);
    REQUIRE(shape.traps.size() == 3);
    const auto& t = shape.traps[0];
    CHECK(t.xtl == 10);
    CHECK(t.xtr == 90);
    CHECK(t.yt == 100);
    CHECK(t.xbl == 0);
    CHECK(t.xbr == 100);
    CHECK(t.yb == 0);
    CHECK(shape.traps[2].xbl == -20);
    CHECK(shape.traps[2].yt == 50);
}

TEST_CASE("map file: not a map file")
{
    map_file::Shape shape;
    CHECK_FALSE(map_file::Parse({}, &shape));
    Bytes f = GoodFile();
    f.data[0] = 'x';
    CHECK_FALSE(map_file::Parse(f.data, &shape));
}

TEST_CASE("map file: missing or malformed chunks")
{
    map_file::Shape shape;
    const auto pathfinding = Chunk(map_file::kChunkPathfinding, Pathfinding({Plane({{100, 0, 0, 100, 0, 100}})}));
    const auto info = Chunk(map_file::kChunkInfo, Info(0, 0, 100, 100));
    CHECK(map_file::Parse(File({info, pathfinding}).data, &shape));
    CHECK_FALSE(map_file::Parse(File({pathfinding}).data, &shape));
    CHECK_FALSE(map_file::Parse(File({info}).data, &shape));
    // Empty or inverted bounds.
    CHECK_FALSE(map_file::Parse(File({Chunk(map_file::kChunkInfo, Info(100, 0, 0, 100)), pathfinding}).data, &shape));
    // Wrong pathfinding signature.
    CHECK_FALSE(map_file::Parse(File({info, Chunk(map_file::kChunkPathfinding, Pathfinding({Plane({})}, 0xDEADBEEF))}).data, &shape));
}

TEST_CASE("map file: truncated data is refused, not read past")
{
    const Bytes f = GoodFile();
    map_file::Shape shape;
    // Every prefix: either refused or (never) a partial read beyond the bytes.
    for (size_t n = 0; n < f.data.size(); ++n) {
        const std::vector<uint8_t> cut(f.data.begin(), f.data.begin() + static_cast<std::ptrdiff_t>(n));
        CHECK_FALSE(map_file::Parse(cut, &shape));
    }
    // A trapezoid count larger than the tag holds.
    Bytes plane = Plane({{100, 0, 0, 100, 0, 100}});
    plane.data[5 + 8] = 50;  // counts[2] (trapezoids) inside tag 0
    const auto bad = File({Chunk(map_file::kChunkInfo, Info(0, 0, 100, 100)), Chunk(map_file::kChunkPathfinding, Pathfinding({plane}))});
    CHECK_FALSE(map_file::Parse(bad.data, &shape));
}
