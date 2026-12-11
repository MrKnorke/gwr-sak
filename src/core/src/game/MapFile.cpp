#include "MapFile.h"

#include <cmath>
#include <cstring>
#include <initializer_list>

namespace gwr::map_file {

namespace {

class Reader {
public:
    explicit Reader(std::span<const uint8_t> data) : data_(data) {}

    template <class T>
    bool Read(size_t off, T* out) const
    {
        if (off > data_.size() || data_.size() - off < sizeof(T)) return false;
        std::memcpy(out, data_.data() + off, sizeof(T));
        return true;
    }

    [[nodiscard]] size_t Size() const { return data_.size(); }

private:
    std::span<const uint8_t> data_;
};

// Chunks follow the 5-byte "ffna" + type header: u32 id, u32 size (excluding these 8 bytes), data.
std::span<const uint8_t> FindChunk(std::span<const uint8_t> file, uint32_t id)
{
    const Reader r(file);
    size_t off = 5;
    uint32_t chunk_id = 0, size = 0;
    while (r.Read(off, &chunk_id) && r.Read(off + 4, &size)) {
        if (file.size() - off - 8 < size) return {};
        if (chunk_id == id) return file.subspan(off + 8, size);
        off += 8ull + size;
    }
    return {};
}

// One pathing plane: a sequence of tags (u8 tag, u32 size, data), always in this order.
bool ParsePlane(const Reader& r, size_t& off, std::vector<terrain::Trap>& traps)
{
    auto consume = [&](uint8_t expected, uint32_t* size) {
        uint8_t tag = 0;
        if (!r.Read(off, &tag) || tag != expected || !r.Read(off + 1, size)) return false;
        off += 5;
        return true;
    };
    uint32_t size = 0;
    if (!consume(0, &size) || size < 32) return false;
    uint32_t counts[8] = {};  // polys, vectors, trapezoids, x nodes, y nodes, sink nodes, portals, portal trapezoids
    for (int i = 0; i < 8; ++i) {
        if (!r.Read(off + i * 4, &counts[i])) return false;
    }
    off += size;

    // The game reads 8 bytes per poly here, whatever the tag claims.
    if (!consume(11, &size)) return false;
    off += static_cast<size_t>(counts[0]) * 8;

    if (!consume(1, &size)) return false;
    off += size;

    if (!consume(2, &size)) return false;
    const uint32_t trap_count = counts[2];
    if (static_cast<uint64_t>(trap_count) * 44 > size) return false;
    traps.reserve(traps.size() + trap_count);
    for (uint32_t i = 0; i < trap_count; ++i) {
        // 4 x u32 neighbours, 2 x u16 portals, then YT, YB, XTL, XTR, XBL, XBR.
        float v[6];
        for (int k = 0; k < 6; ++k) {
            if (!r.Read(off + i * 44ull + 20 + k * 4, &v[k])) return false;
        }
        traps.push_back(terrain::Trap{v[2], v[3], v[0], v[4], v[5], v[1]});
    }
    off += size;

    for (const uint8_t tag : {3, 4, 5, 6, 10, 9}) {
        if (!consume(tag, &size)) return false;
        off += size;
    }
    return off <= r.Size();
}

}

bool Parse(std::span<const uint8_t> file, Shape* out)
{
    if (file.size() < 5 || std::memcmp(file.data(), "ffna", 4) != 0) return false;

    // Map_Info: u32 signature, u8 version, then the bounds (min x, min y, max x, max y).
    const auto info = FindChunk(file, kChunkInfo);
    const Reader ri(info);
    Shape shape;
    if (!ri.Read(5, &shape.min_x) || !ri.Read(9, &shape.min_y) || !ri.Read(13, &shape.max_x) || !ri.Read(17, &shape.max_y)) return false;
    if (!std::isfinite(shape.min_x) || !std::isfinite(shape.max_x) || !(shape.max_x > shape.min_x) || !(shape.max_y > shape.min_y)) return false;

    // Map_Pathfinding: signature, version, sequence, a preamble tag (7), then tag 8 with the planes.
    const auto path = FindChunk(file, kChunkPathfinding);
    const Reader rp(path);
    uint32_t signature = 0;
    if (!rp.Read(0, &signature) || signature != kPathfindingSignature) return false;
    size_t off = 12;
    uint8_t tag = 0;
    uint32_t size = 0;
    if (!rp.Read(off, &tag) || tag != 7 || !rp.Read(off + 1, &size)) return false;
    off += 5ull + size;
    if (!rp.Read(off, &tag) || tag != 8) return false;
    off += 5;
    uint32_t planes = 0;
    if (!rp.Read(off, &planes) || planes > 256) return false;
    off += 4;
    for (uint32_t i = 0; i < planes; ++i) {
        if (!ParsePlane(rp, off, shape.traps)) return false;
    }
    *out = std::move(shape);
    return true;
}

}
