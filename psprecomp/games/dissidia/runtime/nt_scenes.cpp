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
constexpr uint16_t kFile = 2, kModel = 3, kMotion = 11;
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
