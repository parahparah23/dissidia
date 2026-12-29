// nt_scenes.cpp on made-up files: the motions change places, damaged files give nothing, only the player's shot is longer.
#include "../runtime/nt_scenes.h"
#include <cassert>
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
    Bytes e(5, 7); add(e, Bytes{'E', 'N', 'C', 'O'}); put32(e, 0); for (uint32_t c : {1u, 0u, 0u, 1u, 2u, 0u}) put32(e, c);
    e.resize(5 + 0x20 + 0x14 + 0x14); const size_t st = e.size(); e.resize(st + 2 * 0x24);
    auto step = [&](size_t k, uint8_t id, uint8_t ticks) { e[st + k * 0x24 + 2] = id; e[st + k * 0x24 + 4] = 6; e[st + k * 0x24 + 8] = ticks; };
    step(0, 1, 60); step(1, 2, 60);
    assert(dissidia::nt_scene_intro_steps(e) == 1 && e[st + 8] + 256 * e[st + 9] == dissidia::kIntroTicks && e[st + 0x24 + 8] == 60);
    e.resize(st + 10); assert(dissidia::nt_scene_intro_steps(e) == 0);
    std::puts("nt_scenes ok");
}
