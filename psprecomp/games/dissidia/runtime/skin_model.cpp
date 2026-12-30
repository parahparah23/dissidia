// games/dissidia/runtime/skin_model.cpp - see skin_model.h. The format is described in blender/io_scene_dissidia/dfx/chunks.py and gmo.py:
// 16 bytes "OMG.00.1PSP", then one File chunk. A chunk is u16 type, u16 header size, u32 size; a type with the top bit set is a command
// (arguments only), the others are blocks (a header with the name, then child chunks; Arrays and FCurve hold raw data).
#include "skin_model.h"

#include "gim_decode.h"
#include "gmo_chunks.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <map>

namespace dissidia_skins {
namespace {

using namespace gmo;
constexpr size_t kMaxBones = 128;
constexpr int kMaxTexture = 1024;   // retail stays at 512; pack models go to 1024

void write(const Chunk& c, Bytes* out) {
    const size_t at = out->size();
    out->resize(at + 8);
    out->insert(out->end(), c.head.begin(), c.head.end());
    out->insert(out->end(), c.data.begin(), c.data.end());
    for (auto& k : c.kids) write(k, out);
    const uint16_t t = c.type, hs = c.type & 0x8000 ? 0 : uint16_t(8 + c.head.size());
    const uint32_t size = uint32_t(out->size() - at);
    std::memcpy(&(*out)[at], &t, 2); std::memcpy(&(*out)[at + 2], &hs, 2); std::memcpy(&(*out)[at + 4], &size, 4);
}

bool finite(const Bytes& b, size_t at, size_t n) { for (size_t i = 0; i < n; i++) if (!std::isfinite(f32(b, at + 4 * i))) return false; return true; }

bool check_curve(const Chunk& c, std::string* why) {
    if (c.data.size() < 16) return fail(why, "a curve is cut");
    const uint32_t fmt = u32(c.data, 0), dims = u32(c.data, 4), keys = u32(c.data, 8), kind = fmt & 0x7F;
    if (kind > 4 || !dims || dims > 4 || !keys || keys > 65535) return fail(why, "a curve has an unknown form");
    const size_t per = 1 + dims * (kind == 2 ? 3u : 1u), unit = fmt & 0x80 ? 2 : 4;
    if (keys * per * unit > c.data.size() - 16) return fail(why, "a curve has fewer keys than it says");
    float last = -INFINITY;
    for (size_t i = 0; i < keys * per; i++) {
        const size_t o = 16 + i * unit;
        const float v = unit == 2 ? half(u16(c.data, o)) : f32(c.data, o);
        if (!std::isfinite(v)) return fail(why, "a curve holds a value that is not a number");
        if (i % per == 0) { if (v < last) return fail(why, "a curve's keys are out of order"); last = v; }
    }
    return true;
}

constexpr uint32_t kShow = 0x42;   // a motion's line that shows or hides a bone
bool check_motion(const Chunk& m, size_t bones, size_t materials, std::string* why) {
    const auto all = m.all(FCURVE);
    const size_t curves = all.size();
    for (auto& c : m.kids) {
        if (c.type == FCURVE) { if (!check_curve(c, why)) return false; }
        else if (c.type == FRAME_LOOP) { if (c.data.size() < 8 || !finite(c.data, 0, 2) || f32(c.data, 4) < f32(c.data, 0) || f32(c.data, 4) > 20000.f) return fail(why, "a motion has a bad length"); }
        else if (c.type == FRAME_RATE) { if (c.data.size() < 4 || !(f32(c.data, 0) > 0.f && f32(c.data, 0) <= 240.f)) return fail(why, "a motion has a bad rate"); }
        else if (c.type == ANIMATE) {
            if (c.data.size() < 16) return fail(why, "a motion is cut");
            if (u32(c.data, 0) >> 16 == BONE && (u32(c.data, 0) & 0xFFFu) != 0xFFFu && !ref_ok(u32(c.data, 0), BONE, bones))   // (0xFFF: no bone, in the disc's Kuja, Jecht and Shantotto)
                return fail(why, "a motion moves a missing bone");
            if (u32(c.data, 0) >> 16 == MATERIAL && !ref_ok(u32(c.data, 0), MATERIAL, materials)) return fail(why, "a motion changes a missing material");
            if (!ref_ok(u32(c.data, 12), FCURVE, curves)) return fail(why, "a motion uses a missing curve");
            if (u32(c.data, 4) == kShow) {   // the game writes the value where a hidden hit bone has its mark
                const Bytes& d = all[u32(c.data, 12) & 0xFFFu]->data;
                if (d.size() >= 16 && !(u32(d, 0) & 0x80))   // (a short float cannot be that large)
                    for (size_t o = 16; o + 4 <= d.size(); o += 4) if (!(std::fabs(f32(d, o)) <= 65536.f)) return fail(why, "a motion shows a bone with an odd value");
            }
        }
    }
    return true;
}

bool check_part(const Chunk& part, size_t materials, size_t blend, std::string* why) {
    const auto arrays = part.all(ARRAYS);
    for (auto* a : arrays) {
        if (a->data.size() < 16) return fail(why, "a vertex list is cut");
        const uint64_t fmt = u32(a->data, 0), n = u32(a->data, 4), morph = u32(a->data, 8);
        if (!(fmt >> 7 & 3) || (fmt >> 24) != vertex_size(uint32_t(fmt)) || n > 65535 || morph < 1 || morph > 8) return fail(why, "a vertex list has an unknown form");
        if (n * morph * (fmt >> 24) > a->data.size() - 16) return fail(why, "a vertex list is cut");
    }
    for (auto* m : part.all(MESH))
        for (auto& c : m->kids) {
            if (c.type == SET_MATERIAL) { if (c.data.size() < 4 || !ref_or_none(u32(c.data, 0), MATERIAL, materials)) return fail(why, "a mesh uses a missing material"); }
            else if (c.type == BLEND_SUBSET) {
                if (c.data.size() < 4 || u32(c.data, 0) > 8 || 4 + 4 * u32(c.data, 0) > c.data.size()) return fail(why, "a mesh has too many bones");
                for (uint32_t i = 0; i < u32(c.data, 0); i++) if (u32(c.data, 4 + 4 * i) >= blend) return fail(why, "a mesh uses a missing bone");
            } else if (c.type == DRAW_ARRAYS) {
                if (c.data.size() < 16 || !ref_ok(u32(c.data, 0), ARRAYS, arrays.size())) return fail(why, "a mesh uses a missing vertex list");
                if (u32(c.data, 8) > 65535 || u32(c.data, 12) > 65535) return fail(why, "a mesh draws too often");
                const uint64_t n = uint64_t(u32(c.data, 8)) * u32(c.data, 12);
                const uint32_t have = u32(arrays[u32(c.data, 0) & 0xFFFu]->data, 4);
                if (u32(c.data, 4) & 0x100) {   // no index list: the vertices in order, from the one named
                    if (c.data.size() < 18 || u16(c.data, 16) + n > have) return fail(why, "an index points past the vertices");
                    continue;
                }
                if (n * 2 > c.data.size() - 16) return fail(why, "an index list is cut");
                for (uint64_t i = 0; i < n; i++) if (u16(c.data, 16 + 2 * i) >= have) return fail(why, "an index points past the vertices");
            }
        }
    return true;
}

bool check_model(const Chunk& m, std::string* why) {
    const auto bones = m.all(BONE), parts = m.all(PART), textures = m.all(TEXTURE), materials = m.all(MATERIAL);
    if (bones.size() > kMaxBones) return fail(why, "more than 128 bones");
    std::vector<size_t> blend(parts.size(), 0);   // how many bones the owner of each part offers
    for (size_t i = 0; i < bones.size(); i++) {
        size_t nb = 0, no = 0;
        for (auto& c : bones[i]->kids) {
            if (c.type == PARENT) { if (c.data.size() < 4 || !ref_or_none(u32(c.data, 0), BONE, i)) return fail(why, "a bone's parent does not come before it"); }
            else if (c.type >= 0x8048 && c.type <= 0x804D) { if (!finite(c.data, 0, c.data.size() / 4)) return fail(why, "a bone's place is not a number"); }
            else if (c.type == BLEND_BONES) {
                if (c.data.size() < 4 || (nb = u32(c.data, 0)) > 256 || 4 + 4 * nb > c.data.size()) return fail(why, "a bone list is cut");
                for (size_t k = 0; k < nb; k++) if (!ref_or_none(u32(c.data, 4 + 4 * k), BONE, bones.size())) return fail(why, "a bone list names a missing bone");
            } else if (c.type == BLEND_OFFSETS) {
                if (c.data.size() < 4 || (no = u32(c.data, 0)) > 256 || 4 + 64 * no > c.data.size() || !finite(c.data, 4, 16 * no)) return fail(why, "a bone list is cut");
            }
        }
        if (no && no < nb) return fail(why, "a bone list is cut");
        for (auto& c : bones[i]->kids)
            if (c.type == DRAW_PART) {
                if (c.data.size() >= 4 && (u32(c.data, 0) == kNone || parts.empty())) continue;   // draws nothing
                if (c.data.size() < 4 || !ref_ok(u32(c.data, 0), PART, parts.size())) return fail(why, "a bone draws a missing part");
                blend[u32(c.data, 0) & 0xFFFu] = nb;
            }
    }
    for (size_t i = 0; i < parts.size(); i++) if (!check_part(*parts[i], materials.size(), blend[i], why)) return false;
    for (auto* mat : materials)
        for (auto* l : mat->all(LAYER))
            if (const Chunk* t = l->first(SET_TEXTURE); t && (t->data.size() < 4 || !ref_or_none(u32(t->data, 0), TEXTURE, textures.size()))) return fail(why, "a material uses a missing texture");
    for (auto* t : textures)
        for (auto* im : t->all(IMAGE)) {
            if (im->data.size() < 20 || u32(im->data, 0) > im->data.size() - 4) return fail(why, "a texture has a wrong size");   // u32 size, then the GIM file
            const uint8_t* pic = &im->data[4];
            const size_t len = u32(im->data, 0);
            const int n = dissidia::gim_image_count(pic, len);
            if (n < 1 || n > 8) return fail(why, "a texture is not a picture");
            for (int i = 0; i < n; i++) {
                dissidia::GimImage g; std::string e;
                if (!dissidia::gim_decode(pic, len, i, &g, &e)) return fail(why, "a texture is damaged (" + e + ")");
                if (g.w > kMaxTexture || g.h > kMaxTexture) return fail(why, "a texture is larger than 1024");
            }
        }
    for (auto* mo : m.all(MOTION)) if (!check_motion(*mo, bones.size(), materials.size(), why)) return false;
    return true;
}

Chunk* motion_model(Chunk* file) { for (auto& m : file->kids) if (m.type == MODEL && m.first(MOTION)) return &m; return nullptr; }

int travel_bone(const Chunk& model) {
    const auto b = model.all(BONE);
    for (size_t i = 0; i < b.size(); i++) if (b[i]->name() == "trans_include") return int(i);
    return -1;
}

// One motion's travel: what drives the bone (command, index -> the curve's data), and the length and rate.
struct Travel { std::vector<std::pair<uint64_t, const Bytes*>> curves; Bytes loop, rate; };
bool travel_of(const Chunk& motion, int bone, Travel* t) {
    const auto curves = motion.all(FCURVE);
    for (auto& c : motion.kids) {
        if (c.type == FRAME_LOOP) t->loop = c.data;
        else if (c.type == FRAME_RATE) t->rate = c.data;
        else if (c.type == ANIMATE && c.data.size() >= 16 && u32(c.data, 0) >> 16 == BONE && int(u32(c.data, 0) & 0xFFFu) == bone) {
            const uint32_t i = u32(c.data, 12) & 0xFFFu;
            if (i >= curves.size()) return false;
            t->curves.push_back({uint64_t(u32(c.data, 4)) << 32 | u32(c.data, 8), &curves[i]->data});
        }
    }
    std::sort(t->curves.begin(), t->curves.end(), [](auto& a, auto& b) { return a.first < b.first; });
    return true;
}
bool same_curves(const Travel& a, const Travel& b) {
    if (a.curves.size() != b.curves.size()) return false;
    for (size_t i = 0; i < a.curves.size(); i++) if (a.curves[i].first != b.curves[i].first || *a.curves[i].second != *b.curves[i].second) return false;
    return true;
}
bool same(const Travel& a, const Travel& b) { return a.loop == b.loop && a.rate == b.rate && same_curves(a, b); }

}  // namespace

bool skin_aura_check(const std::vector<uint8_t>& b) {   // u32 version, u32 count, records of 80 bytes
    return b.size() >= 8 && u32(b, 4) >= 1 && u32(b, 4) <= 8 && b.size() == 8 + size_t(u32(b, 4)) * 80;
}

bool skin_model_check(const Bytes& gmo, std::string* why, size_t max) {
    if (gmo.size() > max) return fail(why, "larger than " + std::to_string(max >> 20) + " MB");
    Chunk f;
    if (!parse_file(gmo, &f, why)) return false;
    const auto models = f.all(MODEL);
    if (models.empty() || models.size() > 8) return fail(why, "no model inside");
    for (auto* m : models) if (!check_model(*m, why)) return false;
    return true;
}

bool skin_model_same_travel(const Bytes& gmo, const Bytes& retail) {
    Chunk a, b;
    if (!parse_file(gmo, &a, nullptr) || !parse_file(retail, &b, nullptr)) return false;
    const Chunk *ma = motion_model(&a), *mb = motion_model(&b);
    if (!ma || !mb) return false;
    const int ba = travel_bone(*ma), bb = travel_bone(*mb);
    if (ba < 0 || bb < 0) return false;
    const auto own = ma->all(MOTION), want = mb->all(MOTION);
    if (own.size() < want.size()) return false;
    for (size_t i = 0; i < want.size(); i++) {   // the game picks a motion by its place, so the order counts too
        Travel ta, tb;
        if (own[i]->name() != want[i]->name() || !travel_of(*own[i], ba, &ta) || !travel_of(*want[i], bb, &tb) || !same(ta, tb)) return false;
    }
    return true;
}

// The names tools/ntmod/scenes.py uses, for all fighters.
static bool scene_motion(const std::string& n) { for (const char* x : {"_900A", "_902A", "_910A", "_910B", "_911A"}) if (n == x) return true; return false; }
bool skin_model_only_scenes(const Bytes& gmo, const Bytes& retail) {
    Chunk a, b;
    if (!parse_file(gmo, &a, nullptr) || !parse_file(retail, &b, nullptr)) return false;
    const Chunk *ma = motion_model(&a), *mb = motion_model(&b);
    if (!ma || !mb || travel_bone(*ma) < 0) return false;
    const auto own = ma->all(MOTION), want = mb->all(MOTION);
    std::vector<std::string> seen;
    for (size_t i = want.size(); i < own.size(); i++) {
        const std::string n = own[i]->name();
        if (n.compare(0, 3, "NT_") != 0 || !scene_motion(n.substr(3)) || std::find(seen.begin(), seen.end(), n) != seen.end()) return false;
        seen.push_back(n);
        const auto of = std::find_if(want.begin(), want.end(), [&](const Chunk* m) { return m->name() == n.substr(3); });
        Travel ta, tb;
        if (of == want.end() || !travel_of(*own[i], travel_bone(*ma), &ta) || !travel_of(**of, travel_bone(*mb), &tb) || !same_curves(ta, tb)) return false;
    }
    return own.size() >= want.size();
}

static bool same_chunk(const Chunk& a, const Chunk& b) {
    if (a.type == MOTION && b.type == MOTION && a.name() == b.name() && (a.name() == "_010A" || a.name() == "_020A")) return true;
    if (a.type != b.type || a.head != b.head || a.data != b.data || a.kids.size() != b.kids.size()) return false;
    for (size_t i = 0; i < a.kids.size(); i++) if (!same_chunk(a.kids[i], b.kids[i])) return false;
    return true;
}
bool skin_rig_only_scenes(const Bytes& rig, const Bytes& retail) {
    Chunk a, b;
    return parse_file(rig, &a, nullptr) && parse_file(retail, &b, nullptr) && same_chunk(a, b);
}

bool skin_model_travel(Bytes* gmo, const Bytes& retail, std::string* why) {
    Chunk a, b;
    if (!parse_file(*gmo, &a, why) || !parse_file(retail, &b, why)) return false;
    Chunk* ma = motion_model(&a);
    const Chunk* mb = motion_model(&b);
    if (!ma || !mb) return fail(why, "no motions inside");
    const int ba = travel_bone(*ma), bb = travel_bone(*mb);
    if (ba < 0 || bb < 0) return fail(why, "the travel bone is missing");
    const auto want = mb->all(MOTION);
    std::vector<Chunk*> own;
    for (auto& k : ma->kids) if (k.type == MOTION) own.push_back(&k);
    if (own.size() < want.size()) return fail(why, "motions are missing");
    for (size_t i = 0; i < want.size(); i++) {
        Chunk& m = *own[i];
        Travel now, retail_travel;
        if (m.name() != want[i]->name()) return fail(why, "motion " + want[i]->name() + " is missing");
        if (!travel_of(m, ba, &now) || !travel_of(*want[i], bb, &retail_travel)) return fail(why, "a motion uses a missing curve");
        if (same(now, retail_travel)) continue;
        // take the bone's own lines out; a curve only they used is free again
        std::vector<int> uses;
        std::vector<uint32_t> freed;
        for (auto& c : m.kids) if (c.type == FCURVE) uses.push_back(0);
        for (auto& c : m.kids) if (c.type == ANIMATE && c.data.size() >= 16 && (u32(c.data, 12) & 0xFFFu) < uses.size()) uses[u32(c.data, 12) & 0xFFFu]++;
        size_t at = m.kids.size();
        for (size_t k = 0; k < m.kids.size();) {
            const Chunk& c = m.kids[k];
            if (c.type == ANIMATE && c.data.size() >= 16 && u32(c.data, 0) >> 16 == BONE && int(u32(c.data, 0) & 0xFFFu) == ba) {
                const uint32_t i0 = u32(c.data, 12) & 0xFFFu;
                if (--uses[i0] == 0) freed.push_back(i0);
                at = std::min(at, k);
                m.kids.erase(m.kids.begin() + long(k));
            } else k++;
        }
        if (at == m.kids.size()) for (at = 0; at < m.kids.size() && m.kids[at].type != FCURVE; at++) {}
        // put the retail lines there, each with its curve in a freed place or behind the others
        const auto rc = want[i]->all(FCURVE);
        uint32_t curves = uint32_t(uses.size());
        size_t used = 0;
        for (auto& c : want[i]->kids) {
            if (c.type == FRAME_LOOP || c.type == FRAME_RATE) {
                bool put = false;
                for (auto& k : m.kids) if (k.type == c.type) { k.data = c.data; put = true; }
                if (!put) { m.kids.insert(m.kids.begin(), c); at++; }
            }
            if (c.type != ANIMATE || c.data.size() < 16 || u32(c.data, 0) >> 16 != BONE || int(u32(c.data, 0) & 0xFFFu) != bb) continue;
            const Chunk& curve = *rc[u32(c.data, 12) & 0xFFFu];
            Chunk line = c;
            uint32_t to;
            if (used < freed.size()) {
                to = freed[used++];
                uint32_t n = 0;
                for (auto& k : m.kids) if (k.type == FCURVE && n++ == to) { k = curve; break; }
            } else {
                to = curves++;
                m.kids.push_back(curve);
            }
            if (to > 0xFFFu) return fail(why, "too many curves");
            const uint32_t bone = (u32(line.data, 0) & ~0xFFFu) | uint32_t(ba), ref = (u32(line.data, 12) & ~0xFFFu) | to;
            std::memcpy(&line.data[0], &bone, 4); std::memcpy(&line.data[12], &ref, 4);
            m.kids.insert(m.kids.begin() + long(at++), line);
        }
    }
    Bytes out(gmo->begin(), gmo->begin() + 16);
    write(a, &out);
    if (out.size() > kMaxBytes) return fail(why, "larger than 3 MB");
    *gmo = std::move(out);
    return true;
}

// ---- hits: the disc's bones as hidden copies ----
namespace {
constexpr char kPadBone[] = "_hit_pad";   // fills a model up to the place of the copies
int parent_of(const Chunk& bone) {   // the last one counts, as in the game
    int p = -1;
    for (auto& k : bone.kids) if (k.type == PARENT && k.data.size() >= 4) p = u32(k.data, 0) == kNone ? -1 : int(u32(k.data, 0) & 0xFFFu);
    return p;
}
bool is_place(const Chunk& c) { return (c.type >= 0x8046 && c.type <= 0x804D) || c.type == 0x80E1; }
uint32_t channel_of(uint32_t type) { type &= 0xFFu; return type == 0x49 || type == 0x4A ? 0x4Bu : type; }   // the game keeps every kind of turn as one
/// What the motions move of one bone (a mask of channels). A motion that leaves such a channel out takes it from the place in the model with the motions;
/// a channel that none moves stays at the place in the model with the mesh. So a bone has two places, and each counts for its own channels.
enum : int { STILL = 1, MOVED = 2 };
int side_of(const Chunk& c, const std::vector<bool>& moved) { return moved[channel_of(c.type)] ? MOVED : STILL; }
// a bone's own place: everything but its parent and what it draws
std::vector<Chunk> place_of(const Chunk& bone, const std::vector<bool>& moved, int sides) {
    std::vector<Chunk> v;
    for (auto& k : bone.kids) if (is_place(k) && (side_of(k, moved) & sides)) v.push_back(k);
    std::stable_sort(v.begin(), v.end(), [](auto& a, auto& b) { return a.type < b.type; });
    return v;
}
// The same movement: packs were written by other tools, which round the disc's values another way. 0.001 of a unit, or of a turn's sine.
bool near(float a, float b) { return std::fabs(a - b) <= 1e-3f * std::max(1.f, std::fabs(b)); }
bool near_curve(const Bytes& a, const Bytes& b) {
    if (a == b) return true;
    if (a.size() < 16 || b.size() < 16 || (u32(a, 0) & ~0x80u) != (u32(b, 0) & ~0x80u) || u32(a, 4) != u32(b, 4) || u32(a, 8) != u32(b, 8)) return false;
    const size_t n = size_t(u32(a, 8)) * (1 + size_t(u32(a, 4)) * ((u32(a, 0) & 0x7F) == 2 ? 3 : 1)), ua = u32(a, 0) & 0x80 ? 2 : 4, ub = u32(b, 0) & 0x80 ? 2 : 4;
    if (n > (a.size() - 16) / ua || n > (b.size() - 16) / ub) return false;
    const auto at = [](const Bytes& c, size_t unit, size_t i) { return unit == 2 ? half(u16(c, 16 + 2 * i)) : f32(c, 16 + 4 * i); };
    for (size_t i = 0; i < n; i++) if (!near(at(a, ua, i), at(b, ub, i))) return false;
    return true;
}
bool near_words(const Bytes& a, const Bytes& b) {
    if (a.size() != b.size()) return false;
    for (size_t i = 0; i + 4 <= a.size(); i += 4) if (std::memcmp(&a[i], &b[i], 4) && !near(f32(a, i), f32(b, i))) return false;
    return true;
}
bool same_place(const std::vector<Chunk>& x, const std::vector<Chunk>& y) {
    if (x.size() != y.size()) return false;
    for (size_t i = 0; i < x.size(); i++) if (x[i].type != y[i].type || x[i].data != y[i].data) return false;
    return true;
}
// What moves a bone in one motion: all but the lines that show or hide it (these would also overwrite a hidden bone's mark).
bool moves_of(const Chunk& motion, int bone, Travel* t) {
    if (!travel_of(motion, bone, t)) return false;
    t->curves.erase(std::remove_if(t->curves.begin(), t->curves.end(), [](auto& c) { return c.first >> 32 == kShow; }), t->curves.end());
    return true;
}
bool same_moves(const std::vector<const Chunk*>& own, int a, const std::vector<const Chunk*>& want, int b) {
    for (size_t i = 0; i < want.size(); i++) {
        Travel ta, tb;
        if (!moves_of(*own[i], a, &ta) || !moves_of(*want[i], b, &tb) || !same_curves(ta, tb)) return false;
    }
    return true;
}
// The next two give the skin's bone the disc's own numbers wherever the two are the same movement.
void take_place(Chunk* bone, const std::vector<bool>& moved, int sides, const std::vector<Chunk>& disc) {
    std::vector<Chunk*> place;
    for (auto& k : bone->kids) if (is_place(k) && (side_of(k, moved) & sides)) place.push_back(&k);
    std::stable_sort(place.begin(), place.end(), [](auto* a, auto* b) { return a->type < b->type; });
    for (size_t i = 0; i < place.size() && place.size() == disc.size(); i++) if (place[i]->type == disc[i].type && near_words(place[i]->data, disc[i].data)) place[i]->data = disc[i].data;
}
bool take_moves(const std::vector<Chunk*>& own, int bone, const std::vector<const Chunk*>& want) {
    for (size_t i = 0; i < want.size(); i++) {
        Travel ta, tb;
        if (!moves_of(*own[i], bone, &ta) || !moves_of(*want[i], bone, &tb)) return false;
        for (auto& x : ta.curves) for (auto& y : tb.curves)
            if (x.first == y.first && *x.second != *y.second && near_curve(*x.second, *y.second)) *const_cast<Bytes*>(x.second) = *y.second;   // own[i] is ours to change
    }
    return true;
}
uint32_t mark_of(const Chunk& bone) {   // 0: none
    uint32_t v = 0;
    for (auto& k : bone.kids) if (k.type == VISIBILITY && k.data.size() >= 4) v = u32(k.data, 0);
    return (v & 0xFFFFFF00u) == kHitMark ? v : 0;
}
bool drop_spare_curves(Chunk* motion) {   // room for the copies: a curve that nothing uses, or a second equal one
    std::vector<Chunk> all, keep, kids;
    for (auto& k : motion->kids) if (k.type == FCURVE) all.push_back(std::move(k)); else kids.push_back(std::move(k));
    std::map<Bytes, uint32_t> at;
    std::vector<bool> kept(all.size(), false);
    std::vector<uint32_t> to(all.size(), 0);
    for (auto& k : kids) {
        if (k.type != ANIMATE || k.data.size() < 16) continue;
        const uint32_t ref = u32(k.data, 12), from = ref & 0xFFFu;
        if (from >= all.size()) return false;
        if (!kept[from]) {
            const auto [it, first] = at.emplace(all[from].data, uint32_t(keep.size()));
            if (first) keep.push_back(all[from]);
            to[from] = it->second; kept[from] = true;
        }
        const uint32_t v = (ref & ~0xFFFu) | to[from];
        std::memcpy(&k.data[12], &v, 4);
    }
    kids.insert(kids.end(), std::make_move_iterator(keep.begin()), std::make_move_iterator(keep.end()));
    motion->kids = std::move(kids);
    return true;
}
bool hidden(const Chunk& bone) { return bone.name().rfind(kHitBone, 0) == 0; }
Chunk block_named(uint16_t type, std::string name) {
    name.push_back('\0'); while (name.size() % 4) name.push_back('\0');
    Chunk c; c.type = type; c.head.resize(8);
    c.head.insert(c.head.end(), name.begin(), name.end());
    const uint32_t hs = uint32_t(8 + c.head.size());
    std::memcpy(&c.head[0], &hs, 4); std::memcpy(&c.head[4], &hs, 4);
    return c;
}
}  // namespace

bool skin_model_hits(Bytes* gmo, const Bytes& retail, const std::vector<int>& bones, std::string* why, size_t max) {
    Chunk a, b;
    if (!parse_file(*gmo, &a, why) || !parse_file(retail, &b, why)) return false;
    Chunk* ma = motion_model(&a);
    const Chunk* mb = motion_model(&b);
    if (!ma || !mb) return fail(why, "no motions inside");
    // The motions can be in a model of their own; the game poses the bones of the one with the mesh (which places count: place_of).
    const auto drawn = [](const Chunk& m) { return m.type == MODEL && m.first(PART); };
    const Chunk* posed = mb;
    for (auto& m : b.kids) if (drawn(m)) { posed = &m; break; }
    const auto rb = posed->all(BONE), rm = mb->all(BONE), want = mb->all(MOTION), own = ma->all(MOTION);
    if (own.size() < want.size()) return fail(why, "motions are missing");
    std::vector<std::vector<bool>> moved(rb.size(), std::vector<bool>(256, false));
    for (auto* m : want) for (auto& c : m->kids)
        if (c.type == ANIMATE && c.data.size() >= 16 && u32(c.data, 0) >> 16 == BONE && (u32(c.data, 0) & 0xFFFu) < rb.size()) moved[u32(c.data, 0) & 0xFFFu][channel_of(u32(c.data, 4))] = true;
    const auto disc_place = [&](size_t i, int sides) {
        auto v = place_of(*rb[i], moved[i], sides & STILL);
        if (i < rm.size()) for (auto& k : place_of(*rm[i], moved[i], sides & MOVED)) v.push_back(k);
        std::stable_sort(v.begin(), v.end(), [](auto& x, auto& y) { return x.type < y.type; });
        return v;
    };
    std::vector<Chunk*> my_motions;
    for (auto& k : ma->kids) if (k.type == MOTION) my_motions.push_back(&k);
    struct Skel { Chunk* model; std::vector<Chunk*> bones; size_t own; bool counts; int sides; };   // own: without the hidden ones at the end; sides: whose places count here
    std::vector<Skel> skels;
    const bool any_drawn = std::any_of(a.kids.begin(), a.kids.end(), drawn);
    size_t nb = 0;   // every model gets the copies at the same places: behind the longest one's own bones
    bool had = false;
    for (auto& m : a.kids) {
        if (m.type != MODEL) continue;
        Skel k{&m, {}, 0, any_drawn ? drawn(m) : &m == ma, 0};
        k.sides = (k.counts ? STILL : 0) | (&m == ma ? MOVED : 0);
        for (auto& c : m.kids) if (c.type == BONE) k.bones.push_back(&c);
        for (k.own = k.bones.size(); k.own && hidden(*k.bones[k.own - 1]);) k.own--;
        for (size_t i = 0; i < k.own; i++) if (mark_of(*k.bones[i])) return fail(why, "a bone has the mark of a hidden hit bone");
        had |= k.own < k.bones.size();
        nb = std::max(nb, k.own);
        skels.push_back(std::move(k));
    }
    std::vector<bool> used(rb.size(), false);
    for (int h : bones) for (int i = h; i >= 0 && i < int(rb.size()) && !used[size_t(i)]; i = parent_of(*rb[size_t(i)])) used[size_t(i)] = true;
    for (size_t i = 0; i < rb.size(); i++) {
        if (!used[i]) continue;
        for (auto& k : skels) if (i < k.own) take_place(k.bones[i], moved[i], k.sides, disc_place(i, k.sides));
        if (!take_moves(my_motions, int(i), want)) return fail(why, "a motion uses a missing curve");
    }
    // which bones need a copy: one is different when it or any parent is
    std::vector<int> state(rb.size(), 0);   // 1 the same, 2 different
    for (size_t i = 0; i < rb.size(); i++) {
        const int p = parent_of(*rb[i]);
        if (p >= int(i)) return fail(why, "the disc's bones are out of order");
        bool same = used[i] && (p < 0 || state[size_t(p)] == 1);
        for (auto& k : skels) if (same && k.sides) same = i < k.own && (!k.counts || parent_of(*k.bones[i]) == p) && same_place(place_of(*k.bones[i], moved[i], k.sides), disc_place(i, k.sides));
        state[i] = same && same_moves(own, int(i), want, int(i)) ? 1 : 2;
    }
    // One that differs brings all: the game turns the waist, the chest and the head after the motion (aim, look), and does it to a whole skeleton.
    bool all_same = true;
    for (size_t i = 0; i < rb.size(); i++) all_same = all_same && (!used[i] || state[i] == 1);
    std::vector<int> copy(rb.size(), -1);
    std::vector<Chunk> add;
    for (size_t i = 0; i < rb.size(); i++) {
        if (!used[i] || all_same) continue;
        char name[16]; std::snprintf(name, sizeof name, "%s%03d", kHitBone, int(i));
        Chunk c = block_named(BONE, name);
        if (const int p = parent_of(*rb[i]); p >= 0) {
            Chunk k; k.type = PARENT; k.data.resize(4);
            const uint32_t r = uint32_t(BONE) << 16 | 1u << 12 | uint32_t(copy[size_t(p)]);
            std::memcpy(&k.data[0], &r, 4); c.kids.push_back(std::move(k));
        }
        for (auto& k : disc_place(i, STILL | MOVED)) c.kids.push_back(std::move(k));
        Chunk mark; mark.type = VISIBILITY; mark.data.resize(4);
        const uint32_t v = kHitMark + uint32_t(i) + 1;
        std::memcpy(&mark.data[0], &v, 4); c.kids.push_back(std::move(mark));
        copy[i] = int(nb + add.size());
        add.push_back(std::move(c));
    }
    if (nb + add.size() > kMaxBones) return fail(why, "too many bones to add the disc's for hits");
    if (had) {   // it has hidden bones already: they must be exactly these
        bool ok = true;
        const std::vector<bool> none(256, false);
        for (auto& k : skels) {
            const size_t pad = nb - k.own;
            ok = ok && !add.empty() && k.bones.size() == nb + add.size();
            for (size_t i = 0; ok && i < pad; i++) ok = k.bones[k.own + i]->name() == kPadBone && parent_of(*k.bones[k.own + i]) < 0 && std::none_of(k.bones[k.own + i]->kids.begin(), k.bones[k.own + i]->kids.end(), is_place);
            for (size_t i = 0; ok && i < add.size(); i++) ok = k.bones[nb + i]->name() == add[i].name() && parent_of(*k.bones[nb + i]) == parent_of(add[i]) && mark_of(*k.bones[nb + i]) == mark_of(add[i]) && same_place(place_of(*k.bones[nb + i], none, STILL), place_of(add[i], none, STILL));
        }
        for (size_t i = 0; ok && i < rb.size(); i++) if (copy[i] >= 0) ok = same_moves(own, copy[i], want, int(i));
        // nothing else may move them, or show them: that overwrites the mark
        for (auto& k : skels) { size_t at = 0; for (auto* m : k.model->all(MOTION)) { const bool extra = k.model != ma || at++ >= want.size();
            for (auto& c : m->kids) if (c.type == ANIMATE && c.data.size() >= 16 && u32(c.data, 0) >> 16 == BONE && (u32(c.data, 0) & 0xFFFu) >= nb) ok = ok && !extra && u32(c.data, 4) != kShow; } }
        if (!ok) return fail(why, "its hidden hit bones are not the disc's");
        add.clear();
    }
    for (auto& k : skels) {
        if (add.empty()) break;
        size_t at = 0, seen = 0;
        while (seen < k.own) if (k.model->kids[at++].type == BONE) seen++;
        k.model->kids.insert(k.model->kids.begin() + long(at), add.begin(), add.end());
        k.model->kids.insert(k.model->kids.begin() + long(at), nb - k.own, block_named(BONE, kPadBone));
    }
    std::vector<Chunk*> mine;
    for (auto& k : ma->kids) if (k.type == MOTION) mine.push_back(&k);
    for (size_t i = 0; i < want.size() && !add.empty(); i++) {
        Chunk& m = *mine[i];
        const auto rc = want[i]->all(FCURVE);
        std::vector<Bytes> have; std::vector<Chunk> lines, curves;
        for (auto* c : m.all(FCURVE)) have.push_back(c->data);
        for (auto& c : want[i]->kids) {
            if (c.type != ANIMATE || c.data.size() < 16 || u32(c.data, 0) >> 16 != BONE) continue;
            const uint32_t bone = u32(c.data, 0) & 0xFFFu, from = u32(c.data, 12) & 0xFFFu;
            if (bone >= copy.size() || copy[bone] < 0 || u32(c.data, 4) == kShow) continue;
            if (from >= rc.size()) return fail(why, "a motion uses a missing curve");
            size_t to = size_t(std::find(have.begin(), have.end(), rc[from]->data) - have.begin());   // the skin mostly has the same curve
            if (to == have.size()) { have.push_back(rc[from]->data); curves.push_back(*rc[from]); }
            if (to > 0xFFFu) return fail(why, "too many curves");
            Chunk line = c;
            const uint32_t target = (u32(c.data, 0) & ~0xFFFu) | uint32_t(copy[bone]), ref = (u32(c.data, 12) & ~0xFFFu) | uint32_t(to);
            std::memcpy(&line.data[0], &target, 4); std::memcpy(&line.data[12], &ref, 4);
            lines.push_back(std::move(line));
        }
        size_t first = 0;
        while (first < m.kids.size() && m.kids[first].type != FCURVE) first++;
        m.kids.insert(m.kids.begin() + long(first), lines.begin(), lines.end());
        m.kids.insert(m.kids.end(), curves.begin(), curves.end());
        if (!drop_spare_curves(&m)) return fail(why, "a motion uses a missing curve");
    }
    Bytes out(gmo->begin(), gmo->begin() + 16);
    write(a, &out);
    if (out.size() > max) return fail(why, "larger than " + std::to_string(max >> 20) + " MB");
    *gmo = std::move(out);
    return true;
}

bool skin_model_same_hits(const Bytes& gmo, const Bytes& retail, const std::vector<int>& bones) {
    Bytes b = gmo;
    return skin_model_hits(&b, retail, bones, nullptr, kMaxFile) && b == gmo;   // (its size is skin_model_check's matter)
}

std::vector<int> skin_hit_bones(const Bytes& objx, const Bytes& retail) {
    std::vector<int> v;
    // "ASC\1", u32 entries, then 16 bytes each from 16: u32 type, tag, offset, size
    const size_t n = objx.size() < 16 ? 0 : std::min<size_t>(u32(objx, 4), (objx.size() - 16) / 16);
    for (size_t i = 0; i < n; i++) {
        const size_t at = u32(objx, 16 + i * 16 + 8), size = u32(objx, 16 + i * 16 + 12);
        if (u32(objx, 16 + i * 16) != 5 || size < 16 || at > objx.size() || size > objx.size() - at) continue;
        const size_t count = std::min<size_t>(u32(objx, at + 8), (size - 16) / 32);
        for (size_t k = 0; k < count; k++) if (const uint16_t b = u16(objx, at + 16 + k * 32 + 6); !(b & 0x4000)) v.push_back(b);
    }
    Chunk f;
    if (const Chunk* m = parse_file(retail, &f, nullptr) ? motion_model(&f) : nullptr) {
        const auto b = m->all(BONE);
        for (size_t i = 0; i < b.size(); i++) for (const char* w : {"head", "waist", "l_foot", "r_foot"}) if (b[i]->name() == w) v.push_back(int(i));
    }
    std::sort(v.begin(), v.end());
    v.erase(std::unique(v.begin(), v.end()), v.end());
    return v;
}

}  // namespace dissidia_skins
