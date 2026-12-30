// games/dissidia/runtime/gmo_chunks.h - the block tree of a model file (.gmo), for skin_model.cpp and skin_view.cpp. The format is described in
// blender/io_scene_dissidia/dfx/chunks.py and gmo.py.
#pragma once
#include <cmath>
#include <cstdint>
#include <cstring>
#include <string>
#include <vector>

namespace dissidia_skins::gmo {

using Bytes = std::vector<uint8_t>;
constexpr size_t kMaxBytes = 3u * 1024 * 1024, kMaxFile = 2 * kMaxBytes;   // a skin; any model file read here (one with NT's scenes: scene_net.cpp)
enum : uint16_t { FILE_ = 2, MODEL = 3, BONE = 4, PART = 5, MESH = 6, ARRAYS = 7, MATERIAL = 8, LAYER = 9, TEXTURE = 10, MOTION = 11, FCURVE = 12 };
enum : uint16_t { IMAGE = 0x8013, PARENT = 0x8041, VISIBILITY = 0x8042, BLEND_BONES = 0x8044, BLEND_OFFSETS = 0x8045, DRAW_PART = 0x804E, SET_MATERIAL = 0x8061,
                  BLEND_SUBSET = 0x8062, DRAW_ARRAYS = 0x8066, SET_TEXTURE = 0x8091, FRAME_LOOP = 0x80B1, FRAME_RATE = 0x80B2, ANIMATE = 0x80B3 };

inline uint32_t u32(const Bytes& b, size_t o) { uint32_t v; std::memcpy(&v, &b[o], 4); return v; }
inline float f32(const Bytes& b, size_t o) { float v; std::memcpy(&v, &b[o], 4); return v; }
inline uint16_t u16(const Bytes& b, size_t o) { uint16_t v; std::memcpy(&v, &b[o], 2); return v; }

struct Chunk {
    uint16_t type = 0;
    Bytes head;                  // a block's bytes 8 .. header size
    Bytes data;                  // a command's arguments, or the raw body of Arrays / FCurve
    std::vector<Chunk> kids;
    std::string name() const {   // after two u32
        if (head.size() <= 8) return {};
        const char* s = reinterpret_cast<const char*>(head.data()) + 8;
        return std::string(s, strnlen(s, head.size() - 8));
    }
    std::vector<const Chunk*> all(uint16_t t) const { std::vector<const Chunk*> v; for (auto& k : kids) if (k.type == t) v.push_back(&k); return v; }
    const Chunk* first(uint16_t t) const { for (auto& k : kids) if (k.type == t) return &k; return nullptr; }
};

inline bool fail(std::string* why, const std::string& text) { if (why) *why = text; return false; }

inline bool parse(const Bytes& b, size_t at, size_t end, int depth, std::vector<Chunk>* out, std::string* why) {
    if (depth > 8) return fail(why, "blocks nested too deep");
    while (at < end) {
        if (end - at < 8) return fail(why, "stray bytes between chunks");
        Chunk c;
        c.type = u16(b, at);
        const size_t hs = u16(b, at + 2), size = u32(b, at + 4);
        if (size < 8 || size % 4 || size > end - at) return fail(why, "a chunk runs past its end");
        if (c.type & 0x8000) {
            c.data.assign(b.begin() + long(at + 8), b.begin() + long(at + size));
        } else {
            if (hs < 8 || hs > size) return fail(why, "a block header runs past its end");
            c.head.assign(b.begin() + long(at + 8), b.begin() + long(at + hs));
            if (c.type == ARRAYS || c.type == FCURVE) c.data.assign(b.begin() + long(at + hs), b.begin() + long(at + size));
            else if (!parse(b, at + hs, at + size, depth + 1, &c.kids, why)) return false;
            // the header's first two words are offsets from the block's start, which the game follows: its children, or the raw data after its own 16 bytes
            const bool raw = c.type == ARRAYS || c.type == FCURVE;
            if (c.head.size() < 8 || u32(c.head, 0) != (raw ? size : hs) || u32(c.head, 4) != hs + (raw ? 16 : 0)) return fail(why, "a block header points to the wrong place");
        }
        out->push_back(std::move(c));
        at += size;
    }
    return true;
}

inline bool parse_file(const Bytes& b, Chunk* file, std::string* why) {
    if (b.size() > kMaxFile) return fail(why, "larger than 6 MB");
    if (b.size() < 32 || std::memcmp(b.data(), "OMG.00.1PSP", 11) != 0) return fail(why, "not a model file");
    std::vector<Chunk> top;
    if (!parse(b, 16, b.size(), 0, &top, why)) return false;
    if (top.size() != 1 || top[0].type != FILE_) return fail(why, "not one model file");
    *file = std::move(top[0]);
    return true;
}

// a reference: block type << 16 | scope << 12 | index
inline bool ref_ok(uint32_t r, uint16_t type, size_t count) { return r >> 16 == type && (r & 0xFFFu) < count; }
constexpr uint32_t kNone = 0xFFFFFFFFu;   // some exporters write this for "none"; the game takes it
inline bool ref_or_none(uint32_t r, uint16_t type, size_t count) { return r == kNone || ref_ok(r, type, count); }

inline float half(uint16_t h) {
    const int e = h >> 10 & 31, m = h & 1023;
    const float v = e == 0 ? std::ldexp(float(m), -24) : e == 31 ? (m ? NAN : INFINITY) : std::ldexp(float(m + 1024), e - 25);
    return h & 0x8000 ? -v : v;
}

// the size of one vertex of a GE vertex format word
inline size_t vertex_size(uint32_t f) {
    static const size_t sz[4] = {0, 1, 2, 4}, csz[8] = {0, 0, 0, 0, 2, 2, 2, 4};
    size_t o = 0, al = 1;
    const auto put = [&](size_t n, size_t s) { if (s) { o = (o + s - 1) / s * s + n * s; al = std::max(al, s); } };
    put((f >> 14 & 7) + 1, sz[f >> 9 & 3]); put(2, sz[f & 3]); put(1, csz[f >> 2 & 7]); put(3, sz[f >> 5 & 3]); put(3, sz[f >> 7 & 3]);
    return (o + al - 1) / al * al;
}

}  // namespace dissidia_skins::gmo
