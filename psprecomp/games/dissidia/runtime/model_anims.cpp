// games/dissidia/runtime/model_anims.cpp — see model_anims.h. Format: tools/charmod_gmo.py, blender/io_scene_dissidia.
#include "model_anims.h"

#include <algorithm>
#include <cstring>
#include <set>
#include <utility>

namespace dissidia {
namespace {

constexpr size_t kMagic = 16;                       // before the root chunk
constexpr uint16_t kRoot = 2, kModel = 3, kBone = 4, kPart = 5, kMotion = 0xB;

struct Chunk { size_t at, head, size; uint16_t type; };

// The chunks of [from, to); false when one does not fit.
bool chunks(const std::vector<uint8_t>& d, size_t from, size_t to, std::vector<Chunk>* out) {
    while (from < to) {
        if (to - from < 8) return false;
        uint16_t t, h; uint32_t s;
        std::memcpy(&t, &d[from], 2); std::memcpy(&h, &d[from + 2], 2); std::memcpy(&s, &d[from + 4], 4);
        const size_t head = t & 0x8000 ? 8 : h;     // a command has no header of its own
        if (s < 8 || s > to - from || head < 8 || head > s) return false;
        out->push_back({from, head, s, t});
        from += s;
    }
    return true;
}

// Both blocks list the bones: the animations' own list is what their numbers refer to.
struct Parts { Chunk mesh{}, anims{}; std::vector<std::string> mesh_bones, anim_bones; std::vector<Chunk> mesh_at, anim_at; std::vector<std::pair<std::string, Chunk>> motions; };

bool parts(const std::vector<uint8_t>& d, Parts* p) {
    std::vector<Chunk> root, blocks;
    if (d.size() < kMagic + 8 || !chunks(d, kMagic, d.size(), &root) || root.size() != 1 || root[0].type != kRoot) return false;
    if (!chunks(d, root[0].at + root[0].head, root[0].at + root[0].size, &blocks)) return false;
    int meshes = 0, anims = 0;
    for (const Chunk& b : blocks) {
        if (b.type != kModel) continue;
        std::vector<Chunk> in;
        if (!chunks(d, b.at + b.head, b.at + b.size, &in)) return false;
        std::vector<std::string> bones;
        std::vector<Chunk> at;
        std::vector<std::pair<std::string, Chunk>> motions;
        auto name = [&](const Chunk& c) { const char* n = reinterpret_cast<const char*>(&d[c.at + 16]); return std::string(n, strnlen(n, c.head - 16)); };
        bool part = false, motion = false;
        for (const Chunk& c : in) {
            part |= c.type == kPart;
            motion |= c.type == kMotion;
            if (c.type == kBone && c.head > 16) { bones.push_back(name(c)); at.push_back(c); }
            if (c.type == kMotion) motions.emplace_back(c.head > 16 ? name(c) : std::string(), c);
        }
        if (part && !motion) { meshes++; p->mesh = b; p->mesh_bones = std::move(bones); p->mesh_at = std::move(at); }
        else if (motion && !part) { anims++; p->anims = b; p->anim_bones = std::move(bones); p->anim_at = std::move(at); p->motions = std::move(motions); }
        else return false;
    }
    return meshes == 1 && anims == 1;
}

bool begins(const std::vector<std::string>& all, const std::vector<std::string>& first) {
    return !first.empty() && first.size() <= all.size() && std::equal(first.begin(), first.end(), all.begin());
}

// NT models have bones of their own behind retail's (finger joints): `d` with those of `from` that it lacks, in both blocks.
bool add_bones(std::vector<uint8_t>* d, Parts* p, const std::vector<uint8_t>& from, const Parts& f) {
    if (p->mesh_bones == f.mesh_bones && p->anim_bones == f.anim_bones) return true;
    if (!begins(f.mesh_bones, p->mesh_bones) || !begins(f.anim_bones, p->anim_bones)) return false;
    struct Put { Chunk block, last; std::vector<uint8_t> bytes; };
    auto extra = [&](const std::vector<Chunk>& theirs, size_t have) {
        std::vector<uint8_t> b;
        for (size_t i = have; i < theirs.size(); i++) b.insert(b.end(), from.begin() + static_cast<std::ptrdiff_t>(theirs[i].at), from.begin() + static_cast<std::ptrdiff_t>(theirs[i].at + theirs[i].size));
        return b;
    };
    std::vector<Put> puts{{p->mesh, p->mesh_at.back(), extra(f.mesh_at, p->mesh_at.size())}, {p->anims, p->anim_at.back(), extra(f.anim_at, p->anim_at.size())}};
    std::sort(puts.begin(), puts.end(), [](const Put& a, const Put& b) { return a.block.at > b.block.at; });   // the later block first: the other's place stays
    std::vector<uint8_t> out = *d;
    for (const Put& x : puts) {
        const uint32_t block = static_cast<uint32_t>(x.block.size + x.bytes.size());
        std::memcpy(&out[x.block.at + 4], &block, 4);
        out.insert(out.begin() + static_cast<std::ptrdiff_t>(x.last.at + x.last.size), x.bytes.begin(), x.bytes.end());
    }
    const uint32_t root = static_cast<uint32_t>(out.size() - kMagic);
    std::memcpy(&out[kMagic + 4], &root, 4);
    *d = std::move(out);
    *p = Parts{};
    return parts(*d, p);
}

}  // namespace

std::vector<uint8_t> model_with_anims(const std::vector<uint8_t>& model, const std::vector<uint8_t>& moves, std::string* why) {
    std::vector<uint8_t> donor = moves;
    Parts m, o;
    why->clear();
    if (!parts(model, &m) || !parts(donor, &o)) { *why = "not a fighter model with one skeleton and one set of animations"; return {}; }
    if (m.mesh_bones.empty() || !add_bones(&donor, &o, model, m) || m.mesh_bones != o.anim_bones) { *why = "another skeleton"; return {}; }
    const auto a = model.begin() + static_cast<std::ptrdiff_t>(m.anims.at), a_end = a + static_cast<std::ptrdiff_t>(m.anims.size);
    const auto b = donor.begin() + static_cast<std::ptrdiff_t>(o.anims.at), b_end = b + static_cast<std::ptrdiff_t>(o.anims.size);
    if (std::equal(a, a_end, b, b_end)) return {};
    std::vector<uint8_t> out(model.begin(), a);
    out.insert(out.end(), b, b_end);
    out.insert(out.end(), a_end, model.end());
    const uint32_t root = static_cast<uint32_t>(out.size() - kMagic);
    std::memcpy(&out[kMagic + 4], &root, 4);
    std::string none;
    std::vector<uint8_t> scenes = model_with_scenes(out, model, &none);
    return scenes.empty() ? out : scenes;
}

std::vector<uint8_t> model_with_scenes(const std::vector<uint8_t>& own, const std::vector<uint8_t>& nt, std::string* why) {
    std::vector<uint8_t> model = own;
    Parts m, o;
    why->clear();
    if (!parts(model, &m) || !parts(nt, &o)) { *why = "not a fighter model with one skeleton and one set of animations"; return {}; }
    std::set<std::string> have;
    for (const auto& [n, c] : m.motions) have.insert(n);
    std::vector<uint8_t> add;
    for (const auto& [n, c] : o.motions)
        if (n.compare(0, 3, "NT_") == 0 && have.count(n.substr(3)) && !have.count(n))
            add.insert(add.end(), nt.begin() + static_cast<std::ptrdiff_t>(c.at), nt.begin() + static_cast<std::ptrdiff_t>(c.at + c.size));
    if (add.empty()) return {};
    if (!add_bones(&model, &m, nt, o)) { *why = "another skeleton"; return {}; }
    std::vector<uint8_t> out = model;
    const Chunk& last = m.motions.back().second;
    out.insert(out.begin() + static_cast<std::ptrdiff_t>(last.at + last.size), add.begin(), add.end());
    const uint32_t block = static_cast<uint32_t>(m.anims.size + add.size()), root = static_cast<uint32_t>(out.size() - kMagic);
    std::memcpy(&out[m.anims.at + 4], &block, 4);
    std::memcpy(&out[kMagic + 4], &root, 4);
    return out;
}

}  // namespace dissidia
