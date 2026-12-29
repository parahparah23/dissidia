// games/dissidia/runtime/skin_share.cpp - see skin_share.h.
#include "skin_share.h"
#include "ability_merge.h"
#include "package_mods.h"
#include "skin_model.h"
#include "skins.h"

#include "hle/psp_hle_adhoc.h"
#include "psp_memory.h"

#include <chrono>
#include <cstring>
#include <deque>
#include <filesystem>
#include <fstream>
#include <mutex>

std::string dissidia_package_dir();   // hooks_io.cpp
std::string dissidia_mods_dir();
std::string dissidia_net_skins_dir();   // dlc_mod.cpp
void dissidia_dlc_net_files(std::map<std::string, std::string> files);
std::vector<dissidia_skins::Skin> dissidia_dlc_worn_skins();
bool dissidia_in_battle_overlay();     // framerate.cpp
namespace psp_cloud { std::string sha256_hex(const std::vector<uint8_t>& data); }

namespace {
using namespace dissidia_skins;

std::mutex g_in_mu;     // the queue only: the network thread never waits for a model check
std::deque<std::pair<Mac, Bytes>> g_in;
std::mutex g_mu;        // g_net and g_out
SkinNet g_net;
std::vector<std::pair<Mac, Bytes>> g_out;
SkinMatch g_match(g_net);

struct Place { Mac who{}; int member = 0, fighter = 0, k = -1; std::array<uint8_t, 0x44> row{}; };   // k: which of the kept rows, -1 = not used
struct Shared {         // game thread <-> worker, g_in_mu
    uint32_t wanted = 0, ready = 0;      // number of the match: asked for / settled. 0 = none
    bool rows = false;                   // this copy has the kept rows
    int member = 0;
    DissidiaSkinPick picks[2];
    std::vector<Place> places;           // of `ready`
    float progress = 0;
    int64_t since = 0;
} g_sh;

int64_t now_us() { return std::chrono::duration_cast<std::chrono::microseconds>(std::chrono::steady_clock::now().time_since_epoch()).count(); }

const RetailRows& disc_rows() {
    static RetailRows rows;
    Bytes main;
    if (rows.empty() && dissidia::read_asset(dissidia_package_dir(), "", "general_archive/main/main.bin", &main)) rows = retail_rows(dissidia::main_bin_objentry(main));
    return rows;
}

bool disc_model(int fighter, Bytes* out, std::vector<int>* hit_bones) {   // the disc's first costume of a fighter
    const std::string dir = dissidia_package_dir();
    const RetailRows& rows = disc_rows();
    const auto r = rows.find(fighter);
    Bytes objx;
    if (r == rows.end() || !dissidia::read_asset(dir, "", "obj/p_" + row_code(r->second) + "_1p.gmo", out) || !dissidia::read_asset(dir, "", row_objx(r->second), &objx)) return false;
    *hit_bones = skin_hit_bones(objx, *out);
    return true;
}

void setup() {   // g_mu held
    if (g_net.send) return;
    g_net.send = [](const Mac& m, Bytes b) { g_out.emplace_back(m, std::move(b)); };
    g_net.retail = disc_model;
    g_net.sha256 = dissidia_skin_sha256;
}

Bytes read_file(const std::filesystem::path& p, size_t max) {
    std::ifstream f(p, std::ios::binary);
    Bytes b((std::istreambuf_iterator<char>(f)), {});
    if (b.size() > max) b.clear();
    return b;
}
bool write_file(const std::string& path, const Bytes& b) {
    std::ofstream f(std::filesystem::u8path(path), std::ios::binary);
    f.write(reinterpret_cast<const char*>(b.data()), std::streamsize(b.size()));
    return bool(f.flush());
}

// This player's skin for a pick, as announced. The same one as last time is not packed again.
void pick(int slot, DissidiaSkinPick p) {   // g_mu held
    static std::array<std::string, kNetSlots> last;
    std::string id;
    if (p.fighter > 0 && p.look >= kFirstCostume && p.look <= kLastCostume)
        for (const Skin& s : dissidia_dlc_worn_skins()) if (s.fighter == p.fighter && s.costume == p.look) id = s.id;
    if (id == last[size_t(slot)] && (id.empty() || g_net.own_fighter(slot) == p.fighter)) return;
    last[size_t(slot)] = id;
    if (id.empty()) { g_net.pick(slot, 0, nullptr); return; }
    const auto dir = std::filesystem::u8path(dissidia_mods_dir()) / kFolder / id;
    const SkinFiles f{read_file(dir / "model.gmo", kNetMaxRaw), read_file(dir / "aura.exex", kNetMaxRaw), read_file(dir / "face.gim", kNetMaxRaw)};
    if (f.model.empty() || !g_net.pick(slot, p.fighter, &f)) {
        g_net.pick(slot, 0, nullptr);
        psp_net_notice("skin_big", 0, "Your skin is too large to send: the usual outfit is used in this match.");
    }
}

// The files of the settled match, for the game to load. Every copy, its owner's too, uses the same rows and names.
std::vector<Place> install() {   // g_mu held
    std::vector<Place> places;
    std::map<std::string, std::string> files;
    int k = 0;
    for (const SkinMatch::Entry& e : g_match.entries()) {
        Place p;
        p.who = e.who; p.member = e.member; p.fighter = e.fighter;
        const auto row = disc_rows().find(e.fighter);
        SkinFiles f;
        if (e.use) {
            const std::string code = row == disc_rows().end() ? "" : row_code(row->second), base = dissidia_net_skins_dir() + "/" + std::to_string(k);
            Bytes cosx;
            bool ok = !code.empty() && g_net.find(e.sha, e.fighter, &f) && write_file(base + ".gmo", f.model) && (f.aura.empty() || write_file(base + ".exex", f.aura)) && (f.face.empty() || write_file(base + ".gim", f.face));
            if (ok && dissidia::read_asset(dissidia_package_dir(), "", "obj/p_" + code + "_1p.cosx", &cosx)) ok = write_file(base + ".cosx", cosx);
            // (only when the disk got full since skins_net_room: the others wear it all the same, and the checksums of the fight report it)
            if (!ok) std::fprintf(stderr, "[SKINS] a skin of this match could not be written to %s\n", base.c_str());
            else {
                files.merge(skins_net_files(code, k, base));
                const Bytes r = skin_row_file(row->second, kFirstNetRow + k, kFirstNetCostume + k, code, false);
                std::memcpy(p.row.data(), &r[8], p.row.size());
                p.k = k;
            }
            k++;
        }
        char who[20];
        std::snprintf(who, sizeof who, "%02x:%02x:%02x", e.who[3], e.who[4], e.who[5]);
        std::fprintf(stderr, "[SKINS] this match: member %d (%s) fighter %d skin %02x%02x%02x%02x: %s\n", e.member, who, e.fighter, e.sha[0], e.sha[1], e.sha[2], e.sha[3], p.k >= 0 ? "used" : "not used");
        places.push_back(p);
    }
    dissidia_dlc_net_files(std::move(files));
    return places;
}

void remove_files() {
    dissidia_dlc_net_files({});
    std::error_code ec;
    for (int k = 0; k < kNetRows; k++) for (const char* x : {".gmo", ".exex", ".gim", ".cosx"}) std::filesystem::remove(std::filesystem::u8path(dissidia_net_skins_dir() + "/" + std::to_string(k) + x), ec);
}

// ---- the object table (game thread) ----
uint8_t* net_row(uint8_t* rdram, int k) {   // the kept row of place k, by its object id
    const auto r32 = [&](uint32_t a) { uint32_t v; std::memcpy(&v, rdram + psp_off(a), 4); return v; };
    const auto ok = [](uint32_t a) { return a >= 0x08800000u && a < 0x0C000000u; };
    const uint32_t t = r32(0x089D4968u), h = ok(t) ? r32(t) : 0;
    if (!ok(h)) return nullptr;
    const uint32_t n = r32(h + 4);
    for (uint32_t i = 0; i < n && i < 4000; i++) {
        uint8_t* r = rdram + psp_off(h + 8 + 0x44 * i);
        if ((r[0] | r[1] << 8) == 703 + kFirstNetRow + k) return r;
    }
    return nullptr;
}
std::array<std::array<uint8_t, 0x44>, kNetRows> g_empty_row;
bool g_filled = false, g_fought = false;
}  // namespace

std::string dissidia_skin_fighter_code(int fighter) { std::lock_guard<std::mutex> lk(g_mu); const auto r = disc_rows().find(fighter); return r == disc_rows().end() ? "" : row_code(r->second); }
Sha dissidia_skin_sha256(const Bytes& b) { Sha s{}; const std::string h = psp_cloud::sha256_hex(b); for (size_t i = 0; i < 32 && 2 * i + 1 < h.size(); i++) s[i] = uint8_t(std::stoi(h.substr(2 * i, 2), nullptr, 16)); return s; }

void dissidia_skin_match_reset(uint8_t* rdram) {
    if (g_filled) {
        for (int k = 0; k < kNetRows; k++) if (uint8_t* r = net_row(rdram, k)) std::memcpy(r, g_empty_row[size_t(k)].data(), 0x44);
        std::fprintf(stderr, "[SKINS] the match's skins are out again\n");
    }
    g_filled = g_fought = false;
    std::lock_guard<std::mutex> lk(g_in_mu);
    g_sh.wanted = g_sh.ready = 0;
    g_sh.places.clear();
}

bool dissidia_skin_match_wait(uint8_t* rdram, int member, const DissidiaSkinPick picks[2]) {
    static uint32_t number = 0;
    float progress;
    bool slow;
    {
        std::lock_guard<std::mutex> lk(g_in_mu);
        if (!g_sh.wanted) {
            if (!number) number = uint32_t(now_us());
            if (!++number) number = 1;
            g_sh.wanted = number;
            g_sh.member = member;
            g_sh.picks[0] = picks[0]; g_sh.picks[1] = picks[1];
            g_sh.rows = true;
            for (int k = 0; k < kNetRows; k++) g_sh.rows = g_sh.rows && net_row(rdram, k);
            g_sh.progress = 1;
            g_sh.since = now_us();
        }
        progress = g_sh.progress;
        slow = now_us() - g_sh.since > 2000000;
        if (g_sh.ready == g_sh.wanted) {
            if (g_filled) return false;
            for (int k = 0; k < kNetRows; k++) if (const uint8_t* r = net_row(rdram, k)) std::memcpy(g_empty_row[size_t(k)].data(), r, 0x44);
            for (const Place& p : g_sh.places) if (p.k >= 0) if (uint8_t* r = net_row(rdram, p.k)) std::memcpy(r, p.row.data(), 0x44);
            g_filled = true;
            g_fought = false;
            return false;
        }
    }
    if (progress < 1) psp_net_notice("skin_wait", 1, "Receiving skins: %d%%", int(progress * 100));
    else if (slow) psp_net_notice("skin_wait", 5, "Waiting for the other players to receive the skins.");
    return true;
}

int dissidia_skin_match_look(const uint8_t mac[6], int fighter) {
    std::lock_guard<std::mutex> lk(g_in_mu);
    for (const Place& p : g_sh.places) if (p.k >= 0 && p.fighter == fighter && !std::memcmp(p.who.data(), mac, 6)) return kFirstNetCostume + p.k;
    return 1;
}
int dissidia_skin_match_member_look(int member, int fighter, int* object_id) {
    std::lock_guard<std::mutex> lk(g_in_mu);
    for (const Place& p : g_sh.places) if (p.k >= 0 && p.fighter == fighter && p.member == member) { *object_id = 703 + kFirstNetRow + p.k; return kFirstNetCostume + p.k; }
    *object_id = -1;
    return 1;
}

bool dissidia_match_left() {
    static int64_t seen = 0;
    const int64_t t = now_us();
    if (!seen || psp_adhoc_in_session()) seen = t;
    return t - seen > 10000000;
}

void dissidia_skin_match_pump(uint8_t* rdram) {
    const bool left = dissidia_match_left();
    if (!g_filled) return;
    if (dissidia_in_battle_overlay()) { g_fought = true; return; }
    if (g_fought || left) dissidia_skin_match_reset(rdram);   // after the match; or it never began
}

bool dissidia_skin_side(const uint8_t mac[6], const uint8_t* data, size_t len) {
    if (!len || !std::strchr("SsdKXqk", data[0]) || !data[0]) return false;
    Mac m;
    std::memcpy(m.data(), mac, 6);
    std::lock_guard<std::mutex> lk(g_in_mu);
    if (g_in.size() < 1024) g_in.emplace_back(m, Bytes(data, data + len));   // (a flood: drop; a lost piece is asked for again)
    return true;
}

void dissidia_skin_worker(const std::vector<Mac>& group) {
    std::deque<std::pair<Mac, Bytes>> in;
    { std::lock_guard<std::mutex> lk(g_in_mu); in.swap(g_in); }
    std::vector<std::pair<Mac, Bytes>> out;
    {
        std::lock_guard<std::mutex> lk(g_mu);
        setup();
        const int64_t t = now_us();
        static uint32_t running = 0, settled = 0;   // the match g_match is about; the one whose files are in
        uint32_t wanted; int member; DissidiaSkinPick picks[2]; bool rows;
        { std::lock_guard<std::mutex> lk2(g_in_mu); wanted = g_sh.wanted; member = g_sh.member; picks[0] = g_sh.picks[0]; picks[1] = g_sh.picks[1]; rows = g_sh.rows; }
        if (wanted != running) {
            if (running) { g_match.end(); remove_files(); }
            running = wanted;
            if (wanted) {
                if (rows && !skins_net_room(dissidia_net_skins_dir(), uint64_t(kNetRows) * (kNetMaxRaw + 65536))) {
                    rows = false;
                    psp_net_notice("skin_disk", 0, "No room to store skins on this device: this match is played in the usual outfits.");
                }
                g_net.can_show(rows);
                for (int s = 0; s < kNetSlots; s++) pick(s, rows ? picks[s] : DissidiaSkinPick{});
                Mac self;
                psp_adhoc_local_mac(self.data());
                g_match.begin(self, member, wanted, t);
            }
        } else if (!wanted && group.empty()) for (int s = 0; s < kNetSlots; s++) pick(s, {});   // out of the group
        for (const auto& [m, b] : in) { g_net.on_message(m, b.data(), b.size(), t); g_match.on_message(m, b.data(), b.size(), t); }
        g_net.tick(group, t);
        g_match.tick(group, t);
        if (g_match.decided() && settled != wanted) {
            settled = wanted;
            std::vector<Place> places = install();
            for (const Place& p : places) if (p.k < 0 && p.member == member) psp_net_notice("skin_unused", 0, "Your skin is not used in this match: not every player could get it in time.");
            std::lock_guard<std::mutex> lk2(g_in_mu);
            if (g_sh.wanted == wanted) { g_sh.places = std::move(places); g_sh.ready = wanted; }
        } else if (wanted && !g_match.decided()) { std::lock_guard<std::mutex> lk2(g_in_mu); g_sh.progress = g_net.progress(); }
        out.swap(g_out);
    }
    for (const auto& [m, b] : out) psp_adhoc_side_send(m.data(), b.data(), b.size());
}
