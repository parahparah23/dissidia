// nt_scenes.cpp on made-up files: the motions change places, damaged files give nothing, the intro's camera is blended but not across cuts.
#include "../runtime/nt_scenes.h"
#include <algorithm>
#include <array>
#include <cassert>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <fstream>
#undef NDEBUG
#include <cassert>
using Bytes = std::vector<uint8_t>;
static void put32(Bytes& b, uint32_t v) { for (int i = 0; i < 4; i++) b.push_back(uint8_t(v >> (8 * i))); }
static Bytes chunk(uint16_t type, const std::string& name, const Bytes& body) {
    std::string n = name + '\0'; n.resize((n.size() + 3) / 4 * 4);
    const uint32_t h = uint32_t(16 + n.size());
    Bytes b; b.push_back(uint8_t(type)); b.push_back(0); b.push_back(uint8_t(h)); b.push_back(0);
    put32(b, uint32_t(h + body.size())); put32(b, h); put32(b, h);
    b.insert(b.end(), n.begin(), n.end()); b.insert(b.end(), body.begin(), body.end());
    return b;
}
static void add(Bytes& a, const Bytes& b) { a.insert(a.end(), b.begin(), b.end()); }
static void save(const char* p, const Bytes& b) { std::ofstream(p, std::ios::binary).write((const char*)b.data(), (std::streamsize)b.size()); }
int main() {
    const Bytes bone = chunk(4, "root", {1, 2, 3, 4}), a = chunk(11, "_000A", {1, 1, 1, 1}), v = chunk(11, "_910A", {2, 2, 2, 2}), n = chunk(11, "NT__910A", Bytes(12, 3));
    Bytes in; for (const Bytes* x : {&bone, &a, &v, &n}) add(in, *x);
    Bytes file(16, 0); add(file, chunk(2, "f", chunk(3, "m", in)));
    save("nt_scenes_test.gmo", file);
    auto s = dissidia::nt_scene_motions("nt_scenes_test.gmo");
    Bytes want = a; add(want, n); add(want, v);
    assert(s.bytes == want && std::memcmp(&file[s.at], a.data(), a.size()) == 0);
    save("nt_scenes_test.gmo", Bytes(file.begin(), file.begin() + 60));
    assert(dissidia::nt_scene_motions("nt_scenes_test.gmo").bytes.empty());
    std::remove("nt_scenes_test.gmo");
    Bytes arc{'A', 'R', 'C', 1}; put32(arc, 1); put32(arc, 0); put32(arc, 0); put32(arc, 2); put32(arc, 0); put32(arc, 32); put32(arc, 20);
    add(arc, Bytes{'O', 'M', 'G', '.'}); arc.resize(52);
    uint32_t at = 0, size = 0;
    assert(dissidia::nt_scene_rig_at(arc, &at, &size) && at == 32 && size == 20);
    arc.resize(40); assert(!dissidia::nt_scene_rig_at(arc, &at, &size));
    // the intro's camera: two shots of a script, cut at the third place; between places it is blended, never across the cut
    auto shots = [](std::initializer_list<std::array<float, 11>> rows) {
        Bytes b{'N', 'T', 'S', 'H'}; put32(b, 1); put32(b, 1100); put32(b, uint32_t(rows.size()));
        for (const auto& r : rows) for (float v : r) { uint32_t u; std::memcpy(&u, &v, 4); put32(b, u); }
        return b;
    };
    const Bytes t = shots({{0, 0, 0, 0, 0, 1, 0, 1, 0, 20, 0}, {2, 0, 0, 0, 0, 1, 0, 1, 0, 30, 0}, {9, 0, 0, 0, 0, 1, 0, 1, 0, 40, 1}});
    save("nt_scenes_test.shots", t);
    const auto n3 = dissidia::nt_scene_shots("nt_scenes_test.shots"); dissidia::NtShots::Frame f;
    assert(n3.at(1100, 1.f, &f) && f.eye[0] == 1.f && f.fov == 25.f && f.up[1] == 1.f);
    assert(n3.at(1100, 3.f, &f) && f.eye[0] == 2.f && n3.at(1100, 4.f, &f) && f.eye[0] == 9.f && n3.at(1100, 500.f, &f) && f.eye[0] == 9.f);
    assert(!n3.at(1110, 0.f, &f) && !n3.at(1100, -1.f, &f));
    Bytes fe = t;   // with feathers after the camera
    for (uint32_t x : {0x54414546u, 1u}) for (int i = 0; i < 4; i++) fe.push_back(uint8_t(x >> 8 * i));
    { const float tick = 60.f; const uint32_t bone = 47; uint8_t r[8]; std::memcpy(r, &tick, 4); std::memcpy(r + 4, &bone, 4); fe.insert(fe.end(), r, r + 8); }
    save("nt_scenes_test.shots", fe);
    const auto nf = dissidia::nt_scene_shots("nt_scenes_test.shots");
    assert(nf.scripts.size() == 1 && nf.feathers.size() == 1 && nf.feathers[0].tick == 60.f && nf.feathers[0].bone == 47);
    for (const Bytes& before : {t, fe}) {   // and the parts drawn, with and without feathers
        Bytes pa = before;
        const float tick = 78.f; uint32_t w[6] = {0x54524150u, 1u, 1200u, 0u, 54u, 1u}; std::memcpy(&w[3], &tick, 4);
        for (uint32_t x : w) for (int i = 0; i < 4; i++) pa.push_back(uint8_t(x >> 8 * i));
        save("nt_scenes_test.shots", pa);
        auto np = dissidia::nt_scene_shots("nt_scenes_test.shots");
        assert(np.parts.size() == 1 && np.parts[0].script == 1200 && np.parts[0].tick == 78.f && np.parts[0].bone == 54 && np.parts[0].shown == 1);
        np.parts = {{1200, 0.f, 54, 0}, {1200, 0.f, 55, 0}, {1200, 78.f, 54, 1}};
        assert(np.no_parts(1200, 77.f) && !np.no_parts(1200, 78.f) && !np.no_parts(1100, 0.f));
        Bytes c = pa;                                 // and where the pose jumps, after them
        const uint32_t cn = 1, cs = 1210; const float ct = 60.f;
        c.insert(c.end(), {'C', 'U', 'T', 'S'});
        for (const void* v : {(const void*)&cn, (const void*)&cs, (const void*)&ct}) c.insert(c.end(), (const uint8_t*)v, (const uint8_t*)v + 4);
        const dissidia::NtShots nc = dissidia::nt_scene_shots(c);
        assert(nc.parts.size() == 1 && nc.cuts.size() == 1);
        assert(nc.jumped(0, 0.f, 1210, 0.f) && !nc.jumped(1210, 56.f, 1210, 58.f) && nc.jumped(1210, 58.f, 1210, 60.f) && !nc.jumped(1210, 60.f, 1210, 62.f));
        assert(nc.jumped(1210, 300.f, 1210, 60.f) && !nc.jumped(1200, 58.f, 1200, 60.f));      // back to the cut to loop; another scene's
        c.insert(c.end(), {'H', 'E', 'L', 'D'});      // and the bones the springs leave alone
        const uint32_t pn[3] = {2, 40, 39};
        c.insert(c.end(), (const uint8_t*)pn, (const uint8_t*)(pn + 3));
        const dissidia::NtShots nu = dissidia::nt_scene_shots(c);
        assert(nu.cuts.size() == 1 && nu.held == std::vector<uint32_t>({40, 39}));
        c.pop_back();
        assert(dissidia::nt_scene_shots(c).parts.empty());
        save("nt_scenes_test.shots", Bytes(pa.begin(), pa.end() - 1)); assert(dissidia::nt_scene_shots("nt_scenes_test.shots").scripts.empty());
    }
    save("nt_scenes_test.shots", Bytes(fe.begin(), fe.end() - 1)); assert(dissidia::nt_scene_shots("nt_scenes_test.shots").scripts.empty());
    save("nt_scenes_test.shots", Bytes(t.begin(), t.end() - 1)); assert(dissidia::nt_scene_shots("nt_scenes_test.shots").scripts.empty());
    save("nt_scenes_test.shots", shots({{NAN, 0, 0, 0, 0, 1, 0, 1, 0, 20, 0}})); assert(dissidia::nt_scene_shots("nt_scenes_test.shots").scripts.empty());
    std::remove("nt_scenes_test.shots");
    assert(dissidia::nt_scene_shots("nt_scenes_test.shots").scripts.empty());
    // the hold: 012 leaves the pose at tick 158, NT's 185 frames last to 368; a scene that fits needs none
    assert(dissidia::nt_hold_until(185) - dissidia::kHoldFrom == 368.f - dissidia::kIntroEnd && dissidia::nt_hold_until(60) == 0.f && dissidia::nt_hold_until(0) == 0.f);
    {   // the sounds: one clip for both languages, a line in each, its words; a damaged file gives nothing
        Bytes b{'N', 'T', 'S', 'N'};
        for (uint32_t x : {1u, 3u, 3u, 1u, 2u, 1u, 3u}) put32(b, x);                                   // version, cues, clips, lines, the clips' lengths
        auto cue = [&](uint32_t clip, uint32_t language, uint32_t voice, float tick) {
            for (uint32_t x : {1110u, clip, language, voice}) put32(b, x);
            for (float v : {tick, 0.5f}) { uint32_t u; std::memcpy(&u, &v, 4); put32(b, u); }
        };
        cue(0, 0, 0, 4.f); cue(1, 1, 1, 0.f); cue(2, 2, 1, 0.f);
        put32(b, 1110); put32(b, 2); add(b, Bytes{'H', 0, 'i', 0});
        for (int i = 0; i < 6; i++) { b.push_back(uint8_t(i)); b.push_back(1); }
        const auto en = dissidia::nt_scene_sounds(b, 1), jp = dissidia::nt_scene_sounds(b, 2);
        assert(en.cues.size() == 2 && en.has(1110) && en.speaks(1110) && !en.has(1200) && en.lines.at(1110) == u"Hi");
        assert(en.clips.size() == 3 && en.clips[0]->size() == 2 && (*en.clips[1])[0] == 258 && !en.clips[2]);
        assert(jp.cues.size() == 2 && !jp.clips[1] && jp.clips[2]->size() == 3 && jp.clips[2]->back() == 261);
        for (size_t n = 0; n < b.size(); n++) assert(dissidia::nt_scene_sounds(Bytes(b.begin(), b.begin() + long(n)), 1).cues.empty());
        b[36] = 9; assert(dissidia::nt_scene_sounds(b, 1).cues.empty());                                 // a clip that is not there
    }
    {   // the disc's bones only: the new one behind them goes, its skin to the bone above, its lines in the motions to none
        const auto cmd = [](uint16_t type, std::initializer_list<uint32_t> v) { Bytes b; put32(b, type); put32(b, uint32_t(8 + 4 * v.size())); for (uint32_t x : v) put32(b, x); return b; };
        const auto f = [](float x) { uint32_t v; std::memcpy(&v, &x, 4); return v; };
        const uint32_t one = f(1), half = f(std::sqrt(.5f));
        const auto model = [&](bool nt, const std::string& first = "root", uint32_t scaled = 0) {
            Bytes list = cmd(0x8044, {2, 4u << 16, 4u << 16 | (nt ? 1u : 0u)}), offs = cmd(0x8045, {2, one, 0, 0, 0, 0, one, 0, 0, 0, 0, one, 0, 0, 0, 0, one, one, 0, 0, 0, 0, one, 0, 0, 0, 0, one, 0, 0, 0, 0, one});
            add(list, offs);
            Bytes in = chunk(4, first, list);
            Bytes joint = cmd(0x8041, {4u << 16}); add(joint, cmd(0x8048, {f(5), 0, 0})); add(joint, cmd(0x804B, {0, 0, half, half}));   // a quarter turn about z
            if (scaled) add(joint, cmd(0x804D, {one, one, one}));
            if (nt) add(in, chunk(4, "joint", joint));
            Bytes lines = cmd(0x80B3, {4u << 16, 0x4B, 0, 12u << 16}); add(lines, cmd(0x80B3, {4u << 16 | 1u, 0x4B, 0, 12u << 16}));
            add(in, chunk(11, "_000A", lines));
            Bytes b(16, 0); add(b, chunk(2, "f", chunk(3, "m", in)));
            return b;
        };
        const Bytes nt = model(true), disc = model(false);
        std::string why = "?";
        const auto w = dissidia::nt_plain_words(nt, disc, &why);
        assert(why.empty() && w.size() == 1 + 16 + 2 + 1);
        Bytes b = nt; for (const auto& [at, v] : w) std::memcpy(&b[at], &v, 4);
        assert(dissidia::nt_plain_words(b, disc, &why).empty() && why.empty());                          // it has the disc's bones now
        const auto it = std::find_if(w.begin(), w.end(), [&](auto& x) { return x.second == (4u << 16); });
        assert(it != w.end());
        float m[16]; std::memcpy(m, &b[it->first + 4 + 8 + 4 + 64], 64);                                 // (behind the list: the matrices' head and count, then the first matrix)
        const float want[16] = {0, 1, 0, 0, -1, 0, 0, 0, 0, 0, 1, 0, 5, 0, 0, 1};
        for (int i = 0; i < 16; i++) assert(std::fabs(m[i] - want[i]) < 1e-6f);
        assert(std::count_if(w.begin(), w.end(), [](auto& x) { return x.second == (4u << 16 | 0xFFFu); }) == 1);
        assert(dissidia::nt_plain_words(disc, disc, &why).empty() && why.empty());
        for (const Bytes& other : {model(true, "other"), model(true, "root", 1)}) assert(dissidia::nt_plain_words(other, disc, &why).empty() && !why.empty());
        for (size_t n = 0; n < nt.size(); n++) assert(dissidia::nt_plain_words(Bytes(nt.begin(), nt.begin() + long(n)), disc, &why).empty());
        for (size_t i = 0; i < nt.size(); i++) { Bytes d = nt; d[i] ^= 0xFF; for (const auto& x : dissidia::nt_plain_words(d, disc, &why)) assert(x.first + 4 <= d.size()); }
    }
    std::puts("nt_scenes ok");
}
