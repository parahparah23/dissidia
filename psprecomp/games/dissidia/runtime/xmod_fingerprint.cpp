// games/dissidia/runtime/xmod_fingerprint.cpp - which ISO patch (xdelta) the game data of this copy comes from, and whether the other players
// of an online group run the same (docs/multiplayer.md "PPSSPP compatible", docs/xdelta-mods.md "Playing online").
//  * Fingerprint = a 64-bit hash of everything the patch changed in the files this game serves (install/ entries
//    without textures, the PACKAGE.BIN tail, code/EBOOT patch + overlays, usrdir/ files), cached per mod folder in
//    fingerprint.cache.
//  * PPSSPP-compatible mode (pro): the runtime sends a small beacon with it to the group every 2 s
//    (psp_adhoc_set_modinfo) ALSO with Extras off. A copy of this game answers with its own; a PPSSPP player never does
//    (it only knows the product code), so "no beacon" = PPSSPP or an older build.
#include <algorithm>
#include <array>
#include <atomic>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <map>
#include <mutex>
#include <string>
#include <thread>
#include <vector>
#include <chrono>
#include "psp_settings.h"
#include "hle/psp_hle_adhoc.h"

std::vector<std::string> dissidia_xmod_active_dirs();   // xdelta_mods.cpp
bool dissidia_gameplay_mods_loaded();                    // hooks_io.cpp

namespace {
namespace fs = std::filesystem;
struct Item { std::string name; uint64_t result = 0, patch = 0; };
struct Local { bool ready = false; std::vector<Item> items; uint64_t fp = 0; };
std::mutex g_mu;
Local g_local;
bool g_started = false;

uint64_t mix(uint64_t h, uint64_t w) { h = (h ^ w) * 0x9E3779B97F4A7C15ull; return h ^ (h >> 29); }
uint64_t hash_bytes(uint64_t h, const uint8_t* p, size_t n) {
    for (; n >= 8; n -= 8, p += 8) { uint64_t w; std::memcpy(&w, p, 8); h = mix(h, w); }
    uint64_t w = 0;
    if (n) std::memcpy(&w, p, n);
    return mix(mix(h, w), n);
}
uint64_t hash_str(uint64_t h, const std::string& s) { return hash_bytes(h, reinterpret_cast<const uint8_t*>(s.data()), s.size()); }
uint64_t hash_file(const std::string& path, uint64_t seed) {
    std::ifstream f(path, std::ios::binary);
    std::vector<char> buf(1 << 20);
    uint64_t h = seed;
    while (f) {
        f.read(buf.data(), (std::streamsize)buf.size());
        const std::streamsize n = f.gcount();
        if (n > 0) h = hash_bytes(h, reinterpret_cast<const uint8_t*>(buf.data()), (size_t)n);
    }
    return h;
}
std::string read_text(const std::string& p) {
    std::ifstream f(p, std::ios::binary);
    return std::string((std::istreambuf_iterator<char>(f)), std::istreambuf_iterator<char>());
}
std::string json_str(const std::string& js, const char* key) {
    const std::string k = std::string("\"") + key + "\"";
    size_t a = js.find(k);
    if (a == std::string::npos) return "";
    a = js.find(':', a);
    if (a == std::string::npos) return "";
    a = js.find('"', a);
    if (a == std::string::npos) return "";
    const size_t b = js.find('"', a + 1);
    return b == std::string::npos ? "" : js.substr(a + 1, b - a - 1);
}
std::string hex16(uint64_t v) { char b[20]; std::snprintf(b, sizeof b, "%016llx", (unsigned long long)v); return b; }
std::string id6(uint64_t fp) { char b[16]; std::snprintf(b, sizeof b, "%06x", (unsigned)((fp >> 40) & 0xFFFFFF)); return b; }

// The files of a mod folder that make up the patched game data, sorted by relative path.
std::vector<std::pair<std::string, fs::path>> data_files(const std::string& dir) {
    std::vector<std::pair<std::string, fs::path>> v;
    std::error_code ec;
    auto add_tree = [&](const char* sub, bool skip_textures) {
        for (auto it = fs::recursive_directory_iterator(dir + "/" + sub, ec); !ec && it != fs::recursive_directory_iterator(); it.increment(ec)) {
            std::error_code e2;
            if (!it->is_regular_file(e2)) continue;
            const std::string rel = fs::relative(it->path(), dir, e2).generic_string();
            if (skip_textures && rel.compare(0, 17, "install/textures/") == 0) continue;
            v.emplace_back(rel, it->path());
        }
        ec.clear();
    };
    add_tree("install", true);
    add_tree("usrdir", false);
    for (const char* f : {"package_tail.bin", "code/eboot.patch", "code/EBOOT.BIN", "code/OVL_BATTLE_APP.ELF", "code/OVL_MENU_APP.ELF", "code/OVL_EXTRA_APP.ELF"})
        if (fs::is_regular_file(dir + "/" + f, ec)) v.emplace_back(f, fs::path(dir + "/" + f));
    std::sort(v.begin(), v.end());
    return v;
}

uint64_t folder_result(const std::string& dir) {
    const auto files = data_files(dir);
    uint64_t key = 0x1234;   // size + mtime of every file: when none changed, the cached result stands
    std::error_code ec;
    for (const auto& [rel, p] : files) {
        key = hash_str(key, rel);
        key = mix(key, (uint64_t)fs::file_size(p, ec));
        key = mix(key, (uint64_t)fs::last_write_time(p, ec).time_since_epoch().count());
    }
    const std::string cache = read_text(dir + "/fingerprint.cache");
    if (cache.size() >= 33 && cache.compare(0, 16, hex16(key)) == 0)
        return std::strtoull(cache.substr(17, 16).c_str(), nullptr, 16);
    uint64_t h = 0x5151;
    for (const auto& [rel, p] : files) h = hash_file(p.string(), hash_str(h, rel));
    std::ofstream o(dir + "/fingerprint.cache", std::ios::trunc);
    o << hex16(key) << ' ' << hex16(h) << '\n';
    return h;
}

void compute() {
    Local l;
    for (const std::string& dir : dissidia_xmod_active_dirs()) {
        const std::string js = read_text(dir + "/mod.json");
        Item it;
        it.name = json_str(js, "name");
        if (it.name.empty()) it.name = dir.substr(dir.find_last_of('/') + 1);
        const std::string ps = json_str(js, "patch_sha256");
        if (ps.size() >= 16) it.patch = std::strtoull(ps.substr(0, 16).c_str(), nullptr, 16);
        it.result = folder_result(dir);
        l.items.push_back(it);
    }
    std::sort(l.items.begin(), l.items.end(), [](const Item& a, const Item& b) { return a.result < b.result; });
    uint64_t fp = 0;
    for (const Item& it : l.items) fp = mix(fp ? fp : 0x77, it.result);
    l.fp = fp;
    l.ready = true;
    std::lock_guard<std::mutex> lk(g_mu);
    g_local = l;
    std::fprintf(stderr, "[MODINFO] this game's data: %s\n", l.items.empty() ? "retail (no ISO patch)" : "ISO patch");
    for (const Item& it : l.items) std::fprintf(stderr, "[MODINFO]   %s: data %s, patch file %s\n", it.name.c_str(), hex16(it.result).c_str(), hex16(it.patch).c_str());
}

std::string describe(const std::vector<Item>& items, uint64_t fp) {
    if (items.empty()) return "retail (no ISO patch)";
    std::string s;
    for (const Item& it : items) s += (s.empty() ? "" : " + ") + it.name;
    return s + " (" + id6(fp) + ")";
}

// ---- the beacon: "DMI1", flags (bit 0: other gameplay mods loaded), fp u64, n, n x { result u64, patch u64, nameLen, name } ----
size_t make_blob(uint8_t* buf, size_t max) {
    Local l;
    { std::lock_guard<std::mutex> lk(g_mu); l = g_local; }
    if (!l.ready) return 0;
    std::vector<uint8_t> b{'D', 'M', 'I', '1', (uint8_t)(dissidia_gameplay_mods_loaded() ? 1 : 0)};
    auto u64 = [&](uint64_t v) { for (int i = 0; i < 8; i++) b.push_back((uint8_t)(v >> (8 * i))); };
    u64(l.fp);
    b.push_back((uint8_t)std::min<size_t>(l.items.size(), 4));
    for (size_t i = 0; i < l.items.size() && i < 4; i++) {
        u64(l.items[i].result); u64(l.items[i].patch);
        const size_t n = std::min<size_t>(l.items[i].name.size(), 48);
        b.push_back((uint8_t)n);
        b.insert(b.end(), l.items[i].name.begin(), l.items[i].name.begin() + (long)n);
    }
    if (b.size() > max) return 0;
    std::memcpy(buf, b.data(), b.size());
    return b.size();
}

using Mac = std::array<uint8_t, 6>;
struct Peer {
    std::string nick;
    int64_t first_seen = 0;       // ms (steady)
    bool got = false;
    uint64_t fp = 0;
    std::vector<Item> items;
    uint8_t flags = 0;
    int state = 0;                // 0 waiting, 1 match, 2 mismatch, 3 no beacon (PPSSPP / older build)
    int64_t last_toast = 0;
    int hint = 0;                 // 0 none, 1 looks retail, 2 looks modded, 3 differs from ours (dissidia_modinfo_peer_hint)
};
std::map<Mac, Peer> g_peers;
int64_t now_ms() { return std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now().time_since_epoch()).count(); }
std::string mac_s(const Mac& m) { char b[24]; std::snprintf(b, sizeof b, "%02x:%02x:%02x:%02x:%02x:%02x", m[0], m[1], m[2], m[3], m[4], m[5]); return b; }

void on_peer(const uint8_t mac[6], const uint8_t* d, size_t n) {
    if (n < 14 || std::memcmp(d, "DMI1", 4) != 0) return;
    Peer p;
    p.flags = d[4];
    std::memcpy(&p.fp, d + 5, 8);
    const size_t cnt = d[13];
    size_t at = 14;
    for (size_t i = 0; i < cnt; i++) {
        if (at + 17 > n) return;
        Item it;
        std::memcpy(&it.result, d + at, 8); std::memcpy(&it.patch, d + at + 8, 8);
        const size_t nl = d[at + 16];
        at += 17;
        if (at + nl > n) return;
        it.name.assign(reinterpret_cast<const char*>(d + at), nl);
        at += nl;
        p.items.push_back(it);
    }
    Mac m; std::memcpy(m.data(), mac, 6);
    Local l;
    { std::lock_guard<std::mutex> lk(g_mu); l = g_local; }
    std::lock_guard<std::mutex> lk(g_mu);
    Peer& q = g_peers[m];
    const int old = q.state;
    q.got = true; q.fp = p.fp; q.items = p.items; q.flags = p.flags;
    if (!l.ready) return;   // judged at the next beacon
    q.state = (q.fp == l.fp) ? 1 : 2;
    if (q.state != old) {
        const std::string theirs = describe(q.items, q.fp), mine = describe(l.items, l.fp);
        if (q.state == 1) std::fprintf(stderr, "[MODINFO] %s (%s): same game data as ours: %s\n", q.nick.c_str(), mac_s(m).c_str(), mine.c_str());
        else std::fprintf(stderr, "[MODINFO] %s (%s): DIFFERENT game data: theirs %s, ours %s\n", q.nick.c_str(), mac_s(m).c_str(), theirs.c_str(), mine.c_str());
    }
}

// every 2 s before the beacon: who is in the group, what is known about them, the toasts
void tick() {
    uint8_t macs[16][6]; char nicks[16][32];
    const int n = psp_adhoc_group_macs(macs, nicks, 16);
    Local l;
    { std::lock_guard<std::mutex> lk(g_mu); l = g_local; }
    std::vector<std::string> toasts;   // shown after the lock
    {
        std::lock_guard<std::mutex> lk(g_mu);
        const int64_t t = now_ms();
        std::map<Mac, bool> here;
        for (int i = 0; i < n && i < 16; i++) {
            Mac m; std::memcpy(m.data(), macs[i], 6);
            here[m] = true;
            Peer& p = g_peers[m];
            if (!p.first_seen) p.first_seen = t;
            p.nick = nicks[i];
            const std::string mine = describe(l.items, l.fp);
            if (!l.ready) continue;
            const std::string who = p.nick.empty() ? "The other player" : p.nick;
            if (p.got) {
                const int st = (p.fp == l.fp) ? 1 : 2;
                if (st != p.state) { p.state = st; }
                if (st == 1 && p.last_toast == 0) { p.last_toast = t; toasts.push_back("Game data: same as " + who + "'s (" + mine + ")."); }
                if (st == 2 && t - p.last_toast > 12000) {
                    p.last_toast = t;
                    toasts.push_back("Game data differs: yours is " + mine + ", " + who + "'s is " + describe(p.items, p.fp) +
                                     ". The match will go out of sync: both players need the same ISO patch (Settings > Mods).");
                }
            } else if (t - p.first_seen > 6000) {
                if (p.state != 3) { p.state = 3; std::fprintf(stderr, "[MODINFO] %s (%s): no game-data beacon (PPSSPP or an older build): game data unknown\n", p.nick.c_str(), mac_s(m).c_str()); }
                if (t - p.last_toast > 60000) {
                    p.last_toast = t;
                    const char* look = p.hint == 2 ? " Their game data looks modded." : p.hint == 3 ? " Their game data differs from yours." : p.hint == 1 ? " Their game data looks like the retail game." : "";
                    toasts.push_back(l.items.empty() ? who + " plays PPSSPP or an older version: their game data is unknown, assumed retail." + look
                                                     : "Your game: " + mine + ". " + who + " plays PPSSPP or an older version (game data unknown): they must run the same ISO patch." + look);
                }
            }
        }
        for (auto it = g_peers.begin(); it != g_peers.end();) { if (!here.count(it->first)) it = g_peers.erase(it); else ++it; }
    }
    for (const std::string& t : toasts) { std::fprintf(stderr, "[MODINFO] %s\n", t.c_str()); psp_net_notice("modinfo", 0, "%s", t.c_str()); }
}

std::string settings_info() {
    Local l;
    { std::lock_guard<std::mutex> lk(g_mu); l = g_local; }
    if (!l.ready) return "computing...\nThe fingerprint of the game data is being worked out.";
    std::string v, h;
    if (l.items.empty()) {
        v = "retail (no ISO patch)";
        h = "This copy runs the retail game data: no ISO patch (xdelta) mod is on. Players on PPSSPP with an unpatched ISO have the same game data.";
    } else {
        v = describe(l.items, l.fp);
        h = "The fingerprint of the ISO patch (xdelta) mod data this copy runs: " + v + ". Compare it with the other player's (their Settings > Mods): "
            "the same six characters mean the same game data, which online play needs (a PPSSPP player must run an ISO patched with the same .xdelta).";
        for (const Item& it : l.items) h += "\n" + it.name + ": data " + hex16(it.result) + ", patch file " + hex16(it.patch).substr(0, 12);
    }
    std::lock_guard<std::mutex> lk(g_mu);
    if (!g_peers.empty()) {
        h += "\nOnline:";
        for (const auto& [m, p] : g_peers) {
            const std::string who = p.nick.empty() ? mac_s(m) : p.nick;
            h += "\n" + who + ": ";
            if (p.state == 1) h += "same game data";
            else if (p.state == 2) h += "DIFFERENT (" + describe(p.items, p.fp) + ")";
            else if (p.state == 3) h += std::string("PPSSPP or older build: unknown") + (p.hint == 2 ? ", looks modded" : p.hint == 3 ? ", differs from yours" : p.hint == 1 ? ", looks retail" : "");
            else h += "checking";
        }
    }
    return v + "\n" + h;
}
}  // namespace

// The summary line of the other players, for the lobby / Network status.
std::string dissidia_modinfo_summary() {
    std::lock_guard<std::mutex> lk(g_mu);
    std::string s;
    for (const auto& [m, p] : g_peers) {
        const char* st = p.state == 1 ? "same game data" : p.state == 2 ? "different game data" : p.state == 3 ? "PPSSPP/unknown" : "checking";
        s += (s.empty() ? "" : "; ") + (p.nick.empty() ? mac_s(m) : p.nick) + ": " + st;
    }
    return s;
}
// What the game's own data of a player reveals (0 unknown, 1 looks retail, 2 looks modded), for the PPSSPP side.
void dissidia_modinfo_peer_hint(int hint) {
    std::lock_guard<std::mutex> lk(g_mu);
    for (auto& [m, p] : g_peers) if (!p.got) p.hint = hint;
}
// This copy's one-line game-data status for messages ("Emendatus 11.18.26 (a1b2c3)" / "retail (no ISO patch)").
std::string dissidia_modinfo_local_text() {
    std::lock_guard<std::mutex> lk(g_mu);
    return g_local.ready ? describe(g_local.items, g_local.fp) : std::string("retail (no ISO patch)");
}

// register_hooks, after dissidia_xmods_install: the fingerprint is worked out on its own thread (the mod's data can be some hundred MB the first time).
void dissidia_modinfo_install() {
    if (g_started) return;
    g_started = true;
    std::thread(compute).detach();
    psp_adhoc_set_modinfo(make_blob, on_peer, tick);
    psp_settings_set_mods_info(settings_info);
}
