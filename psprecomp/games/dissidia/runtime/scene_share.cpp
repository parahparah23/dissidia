// games/dissidia/runtime/scene_share.cpp - see scene_share.h. Built like skin_share.cpp: the game thread asks and waits, the worker sends, checks and stores.
#include "scene_share.h"
#include "package_mods.h"
#include "scene_net.h"

#include "hle/psp_hle_adhoc.h"

#include <chrono>
#include <cstdio>
#include <cstring>
#include <deque>
#include <filesystem>
#include <fstream>
#include <mutex>

std::string dissidia_package_dir();   // hooks_io.cpp
std::string dissidia_mods_dir();
bool dissidia_in_battle_overlay();     // framerate.cpp

namespace {
using namespace dissidia_skins;

std::mutex g_in_mu;     // the queue and g_sh
std::deque<std::pair<Mac, Bytes>> g_in;
struct Shared {         // game thread <-> worker
    uint32_t wanted = 0, ready = 0;      // number of the match: asked for / settled. 0 = none
    int member = 0;
    DissidiaSkinPick picks[2];
    DissidiaSceneOwn own;
    std::vector<DissidiaSceneUse> uses;  // of `ready`
    float progress = 1;
    int64_t since = 0;
} g_sh;

// worker only
SkinNet g_net(kSceneSlots);
std::vector<std::pair<Mac, Bytes>> g_out;
SceneMatch g_match(g_net);
std::map<int, std::string> g_own;        // fighter -> this copy's .share

int64_t now_us() { return std::chrono::duration_cast<std::chrono::microseconds>(std::chrono::steady_clock::now().time_since_epoch()).count(); }
std::string store() { return dissidia_mods_dir() + "/.net_scenes"; }
bool disc(const std::string& asset, Bytes* out) { return dissidia::read_asset(dissidia_package_dir(), "", asset, out); }

Bytes read_file(const std::string& p) {
    std::ifstream f(std::filesystem::u8path(p), std::ios::binary);
    return Bytes((std::istreambuf_iterator<char>(f)), {});
}
bool write_file(const std::string& path, const Bytes& b) {
    std::ofstream f(std::filesystem::u8path(path), std::ios::binary);
    f.write(reinterpret_cast<const char*>(b.data()), std::streamsize(b.size()));
    return bool(f.flush());
}

void setup() {
    if (g_net.send) return;
    g_net.send = [](const Mac& m, Bytes b) { b.insert(b.begin(), 'N'); g_out.emplace_back(m, std::move(b)); };
    g_net.retail = [](int f, Bytes* model, std::vector<int>*) { const std::string code = dissidia_skin_fighter_code(f); return !code.empty() && disc("obj/p_" + code + "_1p.gmo", model); };
    g_net.sha256 = dissidia_skin_sha256;
    g_net.check = [](int f, const SkinFiles& got, std::string* why) {
        SceneFiles s;
        const bool ok = scene_share_open(got.model, dissidia_skin_fighter_code(f), disc, &s, why);
        if (!ok) std::fprintf(stderr, "[NTSCENES] received scenes of fighter %d are refused: %s\n", f, why->c_str());
        return ok;
    };
    g_net.own_already = [](int f) { return g_own.count(f) != 0; };
    g_match.load = [](int f, Bytes* share) { const auto o = g_own.find(f); if (o != g_own.end()) *share = read_file(o->second); return !share->empty(); };
}

SceneMatch::Self self_of(const DissidiaSceneOwn& own, int member, uint32_t nonce, const DissidiaSkinPick picks[2]) {
    static std::map<std::string, SceneFiles> heads;   // by path: the files do not change while the game runs
    SceneMatch::Self s;
    psp_adhoc_local_mac(s.mac.data());
    s.member = member; s.nonce = nonce; s.picks = {picks[0].fighter, picks[1].fighter}; s.on = own.on;
    g_own.clear();
    std::map<int, int> versions;
    for (int f = 1; f < 32; f++) {
        const std::string code = dissidia_skin_fighter_code(f);
        if (code.empty()) continue;
        if (own.blocked.count(code)) s.blocked |= 1u << f;
        const auto it = own.shares.find(code);
        if (it == own.shares.end()) continue;
        auto [h, fresh] = heads.try_emplace(it->second);
        if (fresh) scene_share_head(read_file(it->second), &h->second);
        bool all = h->second.costumes != 0;           // the hold counts for every costume in the file: all of them must have the motions here
        for (int n = 1; n <= 9; n++) all = all && (!(h->second.costumes >> n & 1u) || own.models.count("obj/p_" + code + "_" + std::to_string(n) + "p.gmo"));
        if (!all) { s.blocked |= 1u << f; continue; }
        g_own[f] = it->second; versions[f] = h->second.version;
        s.version = std::max(s.version, h->second.version);
    }
    for (const auto& [f, v] : versions) { if (v == s.version) s.has |= 1u << f; else { g_own.erase(f); s.blocked |= 1u << f; } }   // (one version travels per player)
    return s;
}

void clear_store() { std::error_code ec; std::filesystem::remove_all(std::filesystem::u8path(store()), ec); }

std::vector<DissidiaSceneUse> install(uint32_t number) {
    std::vector<DissidiaSceneUse> out;
    for (const SceneMatch::Entry& e : g_match.entries()) {
        const std::string code = dissidia_skin_fighter_code(e.fighter);
        const bool own = g_own.count(e.fighter) != 0;
        const auto say = [&](const char* what) { std::fprintf(stderr, "[NTSCENES] this match: fighter %d (%s): %s\n", e.fighter, code.c_str(), what); };
        if (!e.use || code.empty()) { say("not used"); continue; }
        DissidiaSceneUse u;
        u.code = code; u.frames = e.frames; u.costumes = e.costumes;
        SkinFiles f; SceneFiles s; std::string why;
        if (!own && g_net.find(e.sha, e.fighter, &f) && scene_share_open(f.model, code, disc, &s, &why)) {
            const std::string base = store() + "/" + std::to_string(number) + "_";   // (a name of its own for every match: the last one's may still be open)
            std::error_code ec;
            std::filesystem::create_directories(std::filesystem::u8path(store()), ec);
            bool ok = write_file(base + code + ".scenes", s.rig);
            for (const auto& [asset, bytes] : s.models) { const std::string p = base + asset.substr(4); ok = ok && write_file(p, bytes); u.models[asset] = p; }
            if (ok) { u.rig = base + code + ".scenes"; u.shots = dissidia::nt_scene_shots(s.shots); }
            else {   // the match goes on: its clock is agreed, only the picture is 012's here
                u.models.clear();
                psp_net_notice("scene_disk", 0, "No room to store the NT animations on this device: the original ones are shown.");
            }
        }
        say(own ? "own files" : !u.rig.empty() ? "received" : "received, but not stored");
        out.push_back(std::move(u));
    }
    return out;
}

bool g_served = false, g_fought = false;   // game thread
}  // namespace

void dissidia_scene_match_reset(uint8_t* rdram) {
    if (g_served) dissidia_nt_match_unserve(rdram);
    g_served = g_fought = false;
    std::lock_guard<std::mutex> lk(g_in_mu);
    g_sh.wanted = g_sh.ready = 0;
    g_sh.uses.clear();
}

bool dissidia_scene_match_wait(uint8_t* rdram, int member, const DissidiaSkinPick picks[2]) {
    static uint32_t number = 0;
    float progress;
    int64_t waited;
    if (g_served) return false;
    {
        std::unique_lock<std::mutex> lk(g_in_mu);
        if (!g_sh.wanted) {
            lk.unlock();
            DissidiaSceneOwn own = dissidia_nt_scenes_own();   // (locks the mods: not under ours)
            lk.lock();
            if (!number) number = uint32_t(now_us());
            if (!++number) number = 1;
            g_sh.wanted = number;
            g_sh.member = member;
            g_sh.picks[0] = picks[0]; g_sh.picks[1] = picks[1];
            g_sh.own = std::move(own);
            g_sh.progress = 1;
            g_sh.since = now_us();
        }
        progress = g_sh.progress;
        waited = now_us() - g_sh.since;
        if (g_sh.ready == g_sh.wanted) {
            const std::vector<DissidiaSceneUse> uses = std::move(g_sh.uses);
            lk.unlock();
            dissidia_nt_match_serve(rdram, uses);
            g_served = true; g_fought = false;
            return false;
        }
    }
    if (waited < 700000) return true;   // (at home it is done before anyone could read it)
    if (progress < 1) psp_net_notice("scene_wait", 1, "Receiving NT animations: %d%%", int(progress * 100));
    else if (waited > 4000000) psp_net_notice("scene_wait", 5, "Waiting for the other players to receive the NT animations.");
    return true;
}

void dissidia_scene_match_pump(uint8_t* rdram) {
    if (!g_served) return;
    if (dissidia_in_battle_overlay()) { g_fought = true; return; }
    if (g_fought || dissidia_match_left()) dissidia_scene_match_reset(rdram);   // after the match; or it never began
}

bool dissidia_scene_side(const uint8_t mac[6], const uint8_t* data, size_t len) {
    if (len < 2 || data[0] != 'N') return false;
    Mac m;
    std::memcpy(m.data(), mac, 6);
    std::lock_guard<std::mutex> lk(g_in_mu);
    if (g_in.size() < 1024) g_in.emplace_back(m, Bytes(data + 1, data + len));   // (a flood: drop; a lost piece is asked for again)
    return true;
}

void dissidia_scene_worker(const std::vector<Mac>& group) {
    static uint32_t running = 0, settled = 0;   // the match g_match is about; the one whose files are in
    static bool first = true, alone = true;
    std::deque<std::pair<Mac, Bytes>> in;
    uint32_t wanted;
    { std::lock_guard<std::mutex> lk(g_in_mu); in.swap(g_in); wanted = g_sh.wanted; }
    if (first) { first = false; setup(); clear_store(); }                        // (left over when the game was closed in a match)
    const int64_t t = now_us();
    if (wanted != running) {
        if (running) { g_match.end(); clear_store(); }
        running = wanted;
        if (wanted) {
            DissidiaSceneOwn own; int member; DissidiaSkinPick picks[2];
            { std::lock_guard<std::mutex> lk(g_in_mu); own = g_sh.own; member = g_sh.member; picks[0] = g_sh.picks[0]; picks[1] = g_sh.picks[1]; }
            const SceneMatch::Self s = self_of(own, member, wanted, picks);
            g_net.can_show(own.can);
            g_match.begin(s, t);
        }
    } else if (!wanted && group.empty() && !alone) { g_net.clear(); alone = true; }   // out of the group: what was received goes
    if (!group.empty()) alone = false;
    for (const auto& [m, b] : in) { g_net.on_message(m, b.data(), b.size(), t); g_match.on_message(m, b.data(), b.size(), t); }
    g_net.tick(group, t);
    g_match.tick(group, t);
    if (wanted && g_match.decided() && settled != wanted) {
        settled = wanted;
        std::vector<DissidiaSceneUse> uses = install(wanted);
        std::lock_guard<std::mutex> lk(g_in_mu);
        if (g_sh.wanted == wanted) { g_sh.uses = std::move(uses); g_sh.ready = wanted; }
    } else if (wanted && !g_match.decided()) { std::lock_guard<std::mutex> lk(g_in_mu); g_sh.progress = g_net.progress(); }
    std::vector<std::pair<Mac, Bytes>> out;
    out.swap(g_out);
    for (const auto& [m, b] : out) psp_adhoc_side_send(m.data(), b.data(), b.size());
}
