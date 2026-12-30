#include "nt_scenes.h"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <fstream>
#include <iterator>

namespace dissidia {
namespace {
uint16_t u16(const uint8_t* p) { uint16_t v; std::memcpy(&v, p, 2); return v; }
uint32_t u32(const uint8_t* p) { uint32_t v; std::memcpy(&v, p, 4); return v; }
constexpr uint16_t kFile = 2, kModel = 3, kMotion = 11, kBone = 4, kBlind = 15, kParent = 0x8041, kBlendBones = 0x8044, kBlendOffsets = 0x8045, kMove = 0x8048, kTurn = 0x804B, kAnimate = 0x80B3;
constexpr uint32_t kNoRef = 0xFFFFFFFFu;
struct Node { uint16_t type; uint32_t at, body, end; };   // a chunk; body: after its header
bool nodes(const std::vector<uint8_t>& b, uint32_t at, uint32_t end, std::vector<Node>* out) {
    out->clear();
    while (at < end) {
        if (end - at < 8) return false;
        const uint16_t type = u16(&b[at]);
        const uint32_t size = u32(&b[at + 4]), head = type & 0x8000 ? 8u : u16(&b[at + 2]);
        if (size < 8 || size % 4 || size > end - at || head < 8 || head > size) return false;
        out->push_back({type, at, at + head, at + size});
        at += size;
    }
    return true;
}
bool models(const std::vector<uint8_t>& b, std::vector<std::vector<Node>>* out) {   // what is in each model of the file
    std::vector<Node> top, in;
    if (b.size() < 24 || b.size() > 0x7FFFFFFFu || !nodes(b, 16, uint32_t(b.size()) & ~3u, &top) || top.empty() || top[0].type != kFile || !nodes(b, top[0].body, top[0].end, &in)) return false;
    for (const Node& n : in) if (n.type == kModel) { out->emplace_back(); if (!nodes(b, n.body, n.end, &out->back())) return false; }
    return !out->empty();
}
std::string name_of(const std::vector<uint8_t>& b, const Node& n) { return n.body < n.at + 16 ? "" : std::string(reinterpret_cast<const char*>(&b[n.at]) + 16, strnlen(reinterpret_cast<const char*>(&b[n.at]) + 16, n.body - n.at - 16)); }
}  // namespace

SceneSpan nt_scene_motions(const std::string& path) {
    std::ifstream f(path, std::ios::binary | std::ios::ate);
    if (!f) return {};
    const uint64_t len = (uint64_t)f.tellg();
    struct Head { uint16_t type = 0, head = 0; uint32_t size = 0; char name[40] = {}; };
    auto head = [&](uint64_t at, uint64_t end, Head* h) {   // a chunk: u16 type, u16 header bytes, u32 size; a block's name is 16 bytes in
        uint8_t b[56] = {};
        if (at + 8 > end) return false;
        f.clear(); f.seekg((std::streamoff)at);
        f.read(reinterpret_cast<char*>(b), (std::streamsize)std::min<uint64_t>(sizeof b, end - at));
        h->type = u16(b); h->head = u16(b + 2); h->size = u32(b + 4);
        std::memset(h->name, 0, sizeof h->name);
        if (h->head > 16) std::memcpy(h->name, b + 16, std::min<size_t>(sizeof h->name - 1, h->head - 16u));
        return h->size >= 8 && h->size <= end - at;
    };
    Head h;
    uint64_t at = 16, end = len;
    for (uint16_t want : {kFile, kModel}) {                 // into the first model of the file
        while (head(at, end, &h) && h.type != want) at += h.size;
        if (h.type != want || !head(at, end, &h)) return {};
        end = at + h.size; at += h.head;
    }
    struct Part { uint64_t at; uint32_t size; std::string name; };
    std::vector<Part> m;
    for (; head(at, end, &h); at += h.size) {
        if (h.type != kMotion) { if (m.empty()) continue; break; }
        m.push_back({at, h.size, h.name});
    }
    std::vector<Part> order = m;
    std::map<std::string, size_t> num;
    for (size_t i = 0; i < m.size(); i++) num.emplace(m[i].name, i);
    bool any = false;
    for (size_t i = 0; i < m.size(); i++)
        if (m[i].name.compare(0, 3, "NT_") == 0)
            if (auto it = num.find(m[i].name.substr(3)); it != num.end()) { std::swap(order[i], order[it->second]); any = true; }
    if (!any) return {};
    SceneSpan s;
    s.at = m.front().at;
    s.bytes.resize((size_t)(m.back().at + m.back().size - s.at));
    size_t to = 0;
    for (const Part& p : order) {
        f.clear(); f.seekg((std::streamoff)p.at);
        if (!f.read(reinterpret_cast<char*>(s.bytes.data() + to), p.size)) return {};
        to += p.size;
    }
    return s;
}

std::map<uint32_t, uint32_t> nt_plain_words(const std::vector<uint8_t>& b, const std::vector<uint8_t>& disc, std::string* why) {
    std::map<uint32_t, uint32_t> words;
    const auto no = [&](const char* text) { *why = text; return std::map<uint32_t, uint32_t>(); };
    std::vector<std::vector<Node>> own, want;
    why->clear();
    if (!models(b, &own) || !models(disc, &want)) return no("damaged");
    for (size_t s = 0; s < own.size(); s++) {
        const std::vector<Node>& m = own[s];
        std::vector<Node> bones, theirs, in;
        for (const Node& n : m) if (n.type == kBone) bones.push_back(n);
        for (const Node& n : want[std::min(s, want.size() - 1)]) if (n.type == kBone) theirs.push_back(n);
        const size_t keep = theirs.size();
        if (bones.size() <= keep) continue;
        for (size_t i = 0; i < keep; i++) if (name_of(b, bones[i]) != name_of(disc, theirs[i])) return no("other bones than the disc's");
        for (size_t i = keep; i < bones.size(); i++) if (bones[i].at != bones[i - 1].end) return no("bones in several places");
        struct Extra { uint32_t parent = kNoRef; float move[3] = {}, turn[4] = {0, 0, 0, 1}; bool plain = true; };
        std::vector<Extra> extra(bones.size() - keep);
        for (size_t i = 0; i < bones.size(); i++) {
            if (!nodes(b, bones[i].body, bones[i].end, &in)) return no("damaged");
            for (const Node& c : in) {
                if (c.type == kParent && c.end - c.body >= 4 && u32(&b[c.body]) != kNoRef) {
                    const uint32_t p = u32(&b[c.body]) & 0xFFFu;
                    if (p >= i || (i < keep && p >= keep)) return no("a bone of the disc's under a new one");
                    if (i >= keep) extra[i - keep].parent = p;
                } else if (i >= keep && c.type == kMove && c.end - c.body >= 12) std::memcpy(extra[i - keep].move, &b[c.body], 12);
                else if (i >= keep && c.type == kTurn && c.end - c.body >= 16) std::memcpy(extra[i - keep].turn, &b[c.body], 16);
                else if (i >= keep && c.type >= 0x8046 && c.type <= 0x804D) extra[i - keep].plain = false;
            }
        }
        for (size_t i = 0; i < keep; i++) {                 // the skin on them: to the bone above; the matrix from the skin into its space is theirs, then their own turn and move
            if (!nodes(b, bones[i].body, bones[i].end, &in)) return no("damaged");
            const Node *list = nullptr, *offs = nullptr;
            for (const Node& c : in) { if (c.type == kBlendBones) list = &c; else if (c.type == kBlendOffsets) offs = &c; }
            if (!list) continue;
            const uint32_t n = list->end - list->body < 4 ? 0 : u32(&b[list->body]);
            if (n > 256 || (list->end - list->body) / 4 < 1 + n) return no("damaged");
            for (uint32_t k = 0; k < n; k++) {
                const uint32_t at = list->body + 4 + 4 * k, ref = u32(&b[at]);
                uint32_t to = ref & 0xFFFu;
                if (ref == kNoRef || to < keep) continue;
                if (!offs || (offs->end - offs->body) < 4 + 64 * (k + 1)) return no("damaged");
                const uint32_t o = offs->body + 4 + 64 * k;
                float m4[16];
                std::memcpy(m4, &b[o], 64);
                while (to >= keep) {
                    if (to >= bones.size() || extra[to - keep].parent == kNoRef || !extra[to - keep].plain) return no("skin on a new bone that is scaled or has none above");
                    const Extra& x = extra[to - keep];
                    const float *q = x.turn;
                    for (float* v = m4; v < m4 + 16; v += 4) {   // a row: v + 2 q x (q x v + w v), then the move
                        const float c[3] = {q[1] * v[2] - q[2] * v[1] + q[3] * v[0], q[2] * v[0] - q[0] * v[2] + q[3] * v[1], q[0] * v[1] - q[1] * v[0] + q[3] * v[2]};
                        const float d[3] = {q[1] * c[2] - q[2] * c[1], q[2] * c[0] - q[0] * c[2], q[0] * c[1] - q[1] * c[0]};
                        for (int a = 0; a < 3; a++) v[a] += 2 * d[a] + x.move[a] * v[3];
                    }
                    to = x.parent;
                }
                words[at] = (ref & ~0xFFFu) | to;
                for (uint32_t w = 0; w < 16; w++) std::memcpy(&words[o + 4 * w], &m4[w], 4);
            }
        }
        const Node &first = bones[keep], &last = bones.back();     // one block the game skips
        words[first.at] = (u32(&b[first.at]) & 0xFFFF0000u) | kBlind;
        words[first.at + 4] = last.end - first.at;
        for (const Node& n : m) {
            if (n.type != kMotion) continue;
            if (!nodes(b, n.body, n.end, &in)) return no("damaged");
            for (const Node& c : in)                        // (index 0xFFF: no bone, as in the disc's Kuja, Jecht and Shantotto)
                if (c.type == kAnimate && c.end - c.body >= 4 && u32(&b[c.body]) >> 16 == kBone && (u32(&b[c.body]) & 0xFFFu) >= keep) words[c.body] = u32(&b[c.body]) | 0xFFFu;
        }
    }
    return words;
}

bool nt_scene_rig_at(const std::vector<uint8_t>& d, uint32_t* at, uint32_t* size) {
    if (d.size() < 16 || std::memcmp(d.data(), "ARC\x01", 4) != 0) return false;
    const size_t n = std::min<size_t>(u32(&d[4]), (d.size() - 16) / 16);
    for (size_t i = 0; i < n; i++) {
        const uint8_t* e = &d[16 + 16 * i];
        const uint32_t o = u32(e + 8), s = u32(e + 12);
        if (u32(e) != 2 || o > d.size() || s < 16 || s > d.size() - o || std::memcmp(&d[o], "OMG.", 4) != 0) continue;
        *at = o; *size = s;
        return true;
    }
    return false;
}

NtShots nt_scene_shots(const std::string& path) {
    std::ifstream f(path, std::ios::binary);
    return nt_scene_shots(std::vector<uint8_t>(std::istreambuf_iterator<char>(f), {}));
}
NtShots nt_scene_shots(const std::vector<uint8_t>& d) {
    NtShots s;
    if (d.size() < 8 || std::memcmp(d.data(), "NTSH", 4) != 0) return s;
    size_t at = 8;
    for (uint32_t i = 0; i < u32(&d[4]); i++) {
        if (d.size() - at < 8) return {};
        const uint32_t script = u32(&d[at]), n = u32(&d[at + 4]);
        at += 8;
        if (n == 0 || n > (d.size() - at) / sizeof(NtShots::Frame)) return {};
        auto& v = s.scripts[script];
        v.resize(n);
        std::memcpy(v.data(), &d[at], n * sizeof(NtShots::Frame));
        at += n * sizeof(NtShots::Frame);
        for (const auto& r : v) {
            float x[11]; std::memcpy(x, &r, sizeof x);
            for (float y : x) if (!std::isfinite(y)) return {};
            if (!(r.fov > 1.f && r.fov < 170.f)) return {};
        }
    }
    if (d.size() - at >= 8 && std::memcmp(&d[at], "FEAT", 4) == 0) {
        const uint32_t n = u32(&d[at + 4]);
        at += 8;
        if (n > (d.size() - at) / sizeof(NtShots::Feather)) return {};
        s.feathers.resize(n);
        if (n) std::memcpy(s.feathers.data(), &d[at], n * sizeof(NtShots::Feather));
        for (const auto& r : s.feathers) if (!std::isfinite(r.tick) || r.bone >= 128u) return {};
        at += n * sizeof(NtShots::Feather);
    }
    if (d.size() - at >= 8 && std::memcmp(&d[at], "PART", 4) == 0) {
        const uint32_t n = u32(&d[at + 4]);
        at += 8;
        if (n > (d.size() - at) / sizeof(NtShots::Part)) return {};
        s.parts.resize(n);
        if (n) std::memcpy(s.parts.data(), &d[at], n * sizeof(NtShots::Part));
        for (const auto& r : s.parts) if (!std::isfinite(r.tick) || r.bone >= 128u) return {};
        at += n * sizeof(NtShots::Part);
    }
    if (d.size() - at >= 8 && std::memcmp(&d[at], "CUTS", 4) == 0) {
        const uint32_t n = u32(&d[at + 4]);
        at += 8;
        if (n > (d.size() - at) / sizeof(NtShots::Cut)) return {};
        s.cuts.resize(n);
        if (n) std::memcpy(s.cuts.data(), &d[at], n * sizeof(NtShots::Cut));
        for (const auto& r : s.cuts) if (!std::isfinite(r.tick)) return {};
        at += n * sizeof(NtShots::Cut);
    }
    if (d.size() - at >= 8 && std::memcmp(&d[at], "HELD", 4) == 0) {
        const uint32_t n = u32(&d[at + 4]);
        at += 8;
        if (n > (d.size() - at) / 4u) return {};
        s.held.resize(n);
        if (n) std::memcpy(s.held.data(), &d[at], n * 4u);
        for (uint32_t b : s.held) if (b >= 128u) return {};
    }
    return s;
}

NtSounds nt_scene_sounds(const std::vector<uint8_t>& d, uint32_t language) {
    NtSounds s;
    if (d.size() < 20 || std::memcmp(d.data(), "NTSN", 4) != 0 || u32(&d[4]) != 1) return s;
    const uint32_t cues = u32(&d[8]), clips = u32(&d[12]), lines = u32(&d[16]);
    size_t at = 20;
    auto left = [&](uint64_t n) { return n <= d.size() - at; };
    if (!left(4ull * clips)) return {};
    std::vector<uint32_t> size(clips);
    if (clips) std::memcpy(size.data(), &d[at], 4u * clips);
    at += 4u * size_t(clips);
    if (!left(uint64_t(cues) * sizeof(NtSounds::Cue))) return {};
    std::vector<bool> used(clips);
    for (uint32_t i = 0; i < cues; i++, at += sizeof(NtSounds::Cue)) {
        NtSounds::Cue c; std::memcpy(&c, &d[at], sizeof c);
        if (c.clip >= clips || !std::isfinite(c.tick) || !(c.volume >= 0.f && c.volume <= 4.f)) return {};
        if (c.language != 0 && c.language != language) continue;
        used[c.clip] = true;
        s.cues.push_back(c);
    }
    for (uint32_t i = 0; i < lines; i++) {
        if (!left(8)) return {};
        const uint32_t script = u32(&d[at]), n = u32(&d[at + 4]);
        at += 8;
        if (n > 380 || !left(2ull * n)) return {};
        std::u16string t(n, u'\0');
        if (n) std::memcpy(t.data(), &d[at], 2u * n);
        s.lines[script] = std::move(t);
        at += 2u * size_t(n);
    }
    for (uint32_t i = 0; i < clips; i++) {
        if (!left(2ull * size[i])) return {};
        std::shared_ptr<std::vector<int16_t>> v;
        if (used[i]) { v = std::make_shared<std::vector<int16_t>>(size[i]); if (size[i]) std::memcpy(v->data(), &d[at], 2u * size_t(size[i])); }
        s.clips.push_back(std::move(v));
        at += 2u * size_t(size[i]);
    }
    return s;
}

bool NtShots::at(uint32_t script, float ticks, Frame* out) const {
    const auto it = scripts.find(script);
    if (it == scripts.end() || !(ticks >= 0.f)) return false;
    const auto& v = it->second;
    const float t = std::min(ticks * 0.5f, float(v.size() - 1));
    const size_t i = size_t(t), j = std::min(i + 1, v.size() - 1);
    const float k = v[j].cut != 0.f ? 0.f : t - float(i);
    float a[11], b[11];
    std::memcpy(a, &v[i], sizeof a); std::memcpy(b, &v[j], sizeof b);
    for (int c = 0; c < 11; c++) a[c] += (b[c] - a[c]) * k;
    std::memcpy(out, a, sizeof a);
    return true;
}

}  // namespace dissidia
