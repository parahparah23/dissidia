#include "nt_scenes.h"

#include <algorithm>
#include <cstring>
#include <fstream>
#include <map>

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

int nt_scene_intro_steps(std::vector<uint8_t>& d) {
    const uint8_t magic[4] = {'E', 'N', 'C', 'O'};
    const auto it = std::search(d.begin(), d.end(), magic, magic + 4);
    const size_t e = (size_t)(it - d.begin());
    if (d.size() - e < 0x20) return 0;
    uint64_t n[5];
    for (int i = 0; i < 5; i++) n[i] = u32(&d[e + 8 + 4 * (size_t)i]);   // spots, places, A, cameras, steps
    const uint64_t at = e + 0x20 + n[0] * 0x14 + n[1] * 8 + n[2] * 0x24 + n[3] * 0x14;
    if (at + n[4] * 0x24 > d.size()) return 0;
    int done = 0;
    for (uint64_t k = 0; k < n[4]; k++) {                   // step 1, ends after a time, 60 ticks: the player's shot (camera 2000)
        uint8_t* s = &d[(size_t)(at + k * 0x24)];
        if (u16(s + 2) != 1 || u16(s + 4) != 6 || u16(s + 8) != 60) continue;
        const uint16_t t = kIntroTicks;
        std::memcpy(s + 8, &t, 2);
        done++;
    }
    return done;
}

}  // namespace dissidia
