// #232 own session (docs/own-session.md): the pieces of an online battle we run ourselves instead of retail's Communications Group Battle.
//
// Spike 0.3 (PSPRECOMP_TEST_OWNREC=1): send the fighter record blocks over side channel 6 and compare them with what
// retail's transfer put in its party table (*0x089D7F38, 56284 bytes: 0x70C header, 2 parties x 5 rows of 0x1548 bytes,
// row at 0x70C + p * 0x6A68 + r * 0x1548) at mode-5 start (FUN_08AB74FC). [OWNREC] lines.
#include "psp_runtime.h"
#include "psp_env_hot.h"
#include "psp_memory.h"
#include "recomp.h"
#include "gw.h"
#include "hle/psp_hle.h"
#include "hle/psp_hle_adhoc.h"
#include "scene_share.h"
#include "skin_share.h"
#include "skins.h"
#include <atomic>
#include <algorithm>
#include <chrono>
#include <array>
#include <string>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <map>
#include <set>
#include <vector>

bool dissidia_tagteam_overflow_member(); int overflow_index();   // tagteam.cpp
bool dissidia_tagteam_own_picks(DissidiaSkinPick out[2]);   // tagteam.cpp: of a tag battle or Free-for-all
namespace {
constexpr uint16_t CH_OWNREC = 6, CH_OWNBAR = 7, CH_OWNSTAT = 9, CH_OWNTAB = 10;   // (8: tagteam_menu.cpp kChCpuEdit)
constexpr uint32_t kPartyTablePtr = 0x089D7F38u, kRowOff = 0x70Cu, kPartySz = 0x6A68u, kRowSz = 0x1548u, kChunk = 960u;
constexpr uint32_t kChunks = (kRowSz + kChunk - 1) / kChunk;
using Mac = std::array<uint8_t, 6>;
uint8_t* g_ram = nullptr;
uint32_t r32(uint32_t a) { uint32_t v; std::memcpy(&v, g_ram + psp_off(a), 4); return v; }
bool okp(uint32_t a) { return a >= 0x08000000u && a < 0x0C000000u; }
uint32_t crc32(const uint8_t* d, size_t n) { uint32_t c = 0xFFFFFFFFu; for (size_t i = 0; i < n; i++) { c ^= d[i]; for (int k = 0; k < 8; k++) c = (c >> 1) ^ (0xEDB88320u & (0u - (c & 1u))); } return ~c; }
std::string mac_str(const uint8_t* m) { char b[24]; std::snprintf(b, sizeof b, "%02x:%02x:%02x:%02x:%02x:%02x", m[0], m[1], m[2], m[3], m[4], m[5]); return b; }

struct Mine { std::vector<uint8_t> d; uint32_t crc = 0; std::set<Mac> acked; uint32_t sends = 0; int64_t next = 0; };   // next: now_ms() of the next resend
struct Rx { std::vector<uint8_t> d = std::vector<uint8_t>(kRowSz); uint32_t got = 0; uint32_t crc = 0; bool done = false; Mac from{}; int nx = 0; };   // nx: how many pick records without a row its sender has
std::map<int, Mine> g_mine;   // key party * 5 + row; a pick without a row: (2 + room id) * 5 + index
// Retail's party table has ten rows (two columns of five), our rooms have more fighters. A pick without a row travels
// here: its owner builds the block (tagteam.cpp dissidia_tagteam_rowless_rows), the host adds every one to the table it
// sends to everyone, so all machines hold the same set. Only bytes 0..0x105F of such a block are read; `job` goes with it (in a guest's packet: the block's last byte).
struct PickRec { Mac mac{}; std::vector<uint8_t> d; uint8_t job = 0; };
std::vector<PickRec> g_px_mine, g_px_all;
std::map<int, Rx> g_rx;
uint32_t g_pump_n = 0;
int64_t now_ms() { return static_cast<int64_t>(std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now().time_since_epoch()).count()); }
// Resent by the clock until acknowledged. It was counted in frames and stopped after 400 sends: at 240 fps that was used up in seconds, while a player
// still held for skins or NT scenes read nothing, and the match never started (29 Dec).
constexpr int64_t kResendMs = 200;
bool resend_old() { static const bool old = ENV_HOT("PSPRECOMP_TAGTEAM_OWNREC_RESEND_OLD") != nullptr; return old; }

void send_block(const uint8_t mac[6], int key, const Mine& m) {
    uint8_t pkt[10 + kChunk];
    for (uint32_t c = 0; c < kChunks; c++) {
        const uint32_t off = c * kChunk, len = std::min(kChunk, kRowSz - off);
        pkt[0] = 'O'; pkt[1] = 'R'; pkt[2] = static_cast<uint8_t>(key / 5); pkt[3] = static_cast<uint8_t>(key % 5 | g_px_mine.size() << 4); pkt[4] = static_cast<uint8_t>(c); pkt[5] = static_cast<uint8_t>(kChunks);
        std::memcpy(pkt + 6, &m.crc, 4); std::memcpy(pkt + 10, m.d.data() + off, len);
        psp_adhoc_side_send(mac, CH_OWNREC, pkt, static_cast<int>(10 + len));
    }
}
}  // namespace

void dissidia_ownrec_picks_reset() { g_px_mine.clear(); g_px_all.clear(); }
void dissidia_ownrec_pick_add(uint8_t* rdram, int p, int r, int job) {   // the block just built in row r of party p is one of my picks without a row
    g_ram = rdram; const uint32_t t = r32(kPartyTablePtr); if (!okp(t) || g_px_mine.size() >= 5) return;
    const uint8_t* b = rdram + psp_off((t + kRowOff + kPartySz * static_cast<uint32_t>(p) + kRowSz * static_cast<uint32_t>(r)));
    PickRec x; psp_adhoc_local_mac(x.mac.data()); x.d.assign(b, b + kRowSz); x.d.back() = x.job = static_cast<uint8_t>(job); g_px_mine.push_back(x);
}
int dissidia_ownrec_picks() { return static_cast<int>(g_px_all.size()); }   // the agreed set, the same on every machine
const uint8_t* dissidia_ownrec_pick(int k, uint8_t mac[6], int* job) { const PickRec& x = g_px_all[static_cast<size_t>(k)]; std::memcpy(mac, x.mac.data(), 6); if (job) *job = x.job; return x.d.data(); }

// A record block this machine built (party p, row r): kept and sent to every member until each acknowledges it.
void dissidia_ownrec_offer(uint8_t* rdram, int p, int r) {
    g_ram = rdram;
    const uint32_t t = r32(kPartyTablePtr);
    if (!okp(t) || p < 0 || p > 1 || r < 0 || r > 4) return;
    const uint8_t* b = rdram + psp_off((t + kRowOff + kPartySz * static_cast<uint32_t>(p) + kRowSz * static_cast<uint32_t>(r)));
    Mine& m = g_mine[p * 5 + r]; m.d.assign(b, b + kRowSz); m.crc = crc32(b, kRowSz); m.acked.clear(); m.sends = 0; m.next = 0;
    std::fprintf(stderr, "[OWNREC] my block party %d row %d built: crc %08X, sent on the side channel\n", p, r, m.crc);
}

static bool ownx_packet(const uint8_t src[6], const uint8_t* buf, int n);
void dissidia_ownrec_pump(uint8_t* rdram) {
    g_ram = rdram;
    uint8_t src[6], buf[16 + kChunk]; int n;
    while ((n = psp_adhoc_side_recv(CH_OWNREC, src, buf, sizeof buf)) >= 0) {
        if (n >= 10 && buf[0] == 'O' && buf[1] == 'R' && buf[2] < 18 && (buf[3] & 15) < 5 && buf[4] < kChunks) {
            const int row = buf[3] & 15, key = buf[2] * 5 + row; uint32_t crc; std::memcpy(&crc, buf + 6, 4);
            Rx& x = g_rx[key];
            if (x.crc != crc) { x.crc = crc; x.got = 0; x.done = false; std::memcpy(x.from.data(), src, 6); }
            x.nx = buf[3] >> 4;
            const uint32_t off = buf[4] * kChunk, len = std::min(kChunk, kRowSz - off);
            if (static_cast<uint32_t>(n) >= 10 + len) { std::memcpy(x.d.data() + off, buf + 10, len); x.got |= 1u << buf[4]; }
            if (!x.done && x.got == (1u << kChunks) - 1u) {
                x.done = crc32(x.d.data(), kRowSz) == crc;
                std::fprintf(stderr, "[OWNREC] block party %d row %d from %s: %s (crc %08X)\n", buf[2], row, mac_str(src).c_str(), x.done ? "complete" : "CRC MISMATCH, waiting for a resend", crc);
                if (!x.done) x.got = 0;
            }
            if (x.done) { uint8_t k[8] = {'O', 'K', buf[2], static_cast<uint8_t>(row)}; std::memcpy(k + 4, &crc, 4); psp_adhoc_side_send(src, CH_OWNREC, k, 8); }
        } else if (ownx_packet(src, buf, n)) {
        } else if (n >= 8 && buf[0] == 'O' && buf[1] == 'K' && buf[2] < 18 && buf[3] < 5) {
            const int key = buf[2] * 5 + buf[3]; uint32_t crc; std::memcpy(&crc, buf + 4, 4);
            auto it = g_mine.find(key); if (it == g_mine.end() || it->second.crc != crc) continue;
            Mac m; std::memcpy(m.data(), src, 6);
            if (it->second.acked.insert(m).second) std::fprintf(stderr, "[OWNREC] my block party %d row %d: %s has it\n", buf[2], buf[3], mac_str(src).c_str());
        }
    }
    const int64_t now = now_ms();
    if (resend_old() && (g_pump_n++ % 10) != 0) return;
    uint8_t macs[16][6]; const int k = psp_adhoc_group_macs(macs, nullptr, 16);
    for (auto& [key, m] : g_mine) {
        if (!resend_old()) { if (now < m.next) continue; m.next = now + kResendMs; }
        for (int i = 0; i < k && i < 16; i++) { Mac mm; std::memcpy(mm.data(), macs[i], 6); if (!m.acked.count(mm) && (!resend_old() || m.sends < 400)) { send_block(macs[i], key, m); m.sends++; } }
    }
}

// At retail's mode-5 start: every block received on our channel against the same bytes of the party table retail's transfer filled. Returns mismatches.
int dissidia_ownrec_compare(uint8_t* rdram) {
    g_ram = rdram; dissidia_ownrec_pump(rdram);
    const uint32_t t = r32(kPartyTablePtr); if (!okp(t)) return -1;
    int bad = 0, n = 0;
    for (const auto& [key, x] : g_rx) {
        if (key >= 10) continue;   // (a pick without a row: not in retail's table)
        const uint8_t* b = rdram + psp_off((t + kRowOff + kPartySz * static_cast<uint32_t>(key / 5) + kRowSz * static_cast<uint32_t>(key % 5)));
        const uint32_t tc = crc32(b, kRowSz);
        int first = -1, diff = 0; if (x.done) for (uint32_t i = 0; i < kRowSz; i++) if (x.d[i] != b[i]) { if (first < 0) first = static_cast<int>(i); diff++; }
        const bool same = x.done && diff == 0; if (!same) bad++; n++;
        std::fprintf(stderr, "[OWNREC] compare party %d row %d (from %s): ours %s crc %08X, retail's table crc %08X: %s", key / 5, key % 5, mac_str(x.from.data()).c_str(), x.done ? "complete" : "INCOMPLETE", x.crc, tc, same ? "SAME bytes\n" : "DIFFERENT");
        if (!same && x.done) std::fprintf(stderr, " (%d bytes differ, first at +0x%X)\n", diff, first); else if (!same) std::fprintf(stderr, "\n");
    }
    std::fprintf(stderr, "[OWNREC] at the battle start: %d block(s) received on our channel, %d differ from retail's table\n", n, bad);
    return bad;
}

void dissidia_ownrec_reset() { g_mine.clear(); g_rx.clear(); }

// ---- Phase 1 step 1: the setup exchange on our channel (FFA online) ---- Replaces retail's state 8 (FUN_089080C0) PTP
// exchange: guests send their rows on side channel 6, the host writes them into its party table (0xDBDC bytes) and
// sends the whole table back ('OB' chunks, acknowledged with 'OC'), then each machine finishes like retail (owner
// +0x2C, state 6).
bool dissidia_tagteam_ffao_on();   // tagteam_menu.cpp: the online Free-for-all flow is running
namespace {
constexpr uint32_t kTableSz = 0xDBDCu, kPickRec = 0x1060u, kPickSz = 6u + 1u + kPickRec;   // the host's packet: the table, then (only when there are any) a count and the picks without a row (MAC, job, the block's used part): every pick of a full room (16 x 5) fits a channel's 512 messages
constexpr uint32_t kOwnerTablePtr = 0x089D7F40u, kOwnIdAddr = 0x089D7F44u;
struct Xchg {
    bool on = false, done = false; uint32_t root = 0; uint32_t frames = 0; std::string key;   // key: the group it ran in (psp_adhoc_group_key)
    std::vector<uint8_t> blk; uint32_t crc = 0; std::set<Mac> acked; uint32_t sends = 0; int64_t next = 0;   // host: the merged table and who has it
    std::vector<uint8_t> rx; std::set<uint32_t> got; uint32_t rx_len = 0, rx_crc = 0; bool rx_done = false;   // guest: the host's table
};
Xchg g_x;
// a finished exchange of the last match (another group) said "done" to the next match's first state 8 on the two
// guests, so they skipped retail's exchange and the setup screen and waited at our barrier for a host that ran
// retail's.
bool stale_x() { static const bool old = ENV_HOT("PSPRECOMP_TAGTEAM_OWNSESSION_GROUP_OLD") != nullptr; return !old && g_x.on && g_x.key != psp_adhoc_group_key(); }
int8_t owner_of(int p, int r) { const uint32_t t = r32(kOwnerTablePtr); return okp(t) ? static_cast<int8_t>(g_ram[psp_off((t + static_cast<uint32_t>(p * 5 + r)))]) : -1; }
// An overflow member is room member 10+k (his rows carry that id), not the member his game mirrors.
int own_id() { static const bool old = ENV_HOT("PSPRECOMP_TAGTEAM_OVFROW_OLD") != nullptr;
    if (!old && dissidia_tagteam_overflow_member()) { const int k = overflow_index(); if (k >= 0) return 10 + k; }
    return static_cast<int8_t>(g_ram[psp_off(kOwnIdAddr)]); }
uint8_t* table() { const uint32_t t = r32(kPartyTablePtr); return okp(t) ? g_ram + psp_off(t) : nullptr; }

void send_table(const uint8_t mac[6]) {
    uint8_t pkt[10 + kChunk];
    const uint32_t size = static_cast<uint32_t>(g_x.blk.size()), chunks = (size + kChunk - 1) / kChunk;
    for (uint32_t c = 0; c < chunks; c++) {
        const uint32_t off = c * kChunk, len = std::min(kChunk, size - off);
        pkt[0] = 'O'; pkt[1] = 'B'; pkt[2] = static_cast<uint8_t>(c >> 8); pkt[3] = static_cast<uint8_t>(chunks >> 8); pkt[4] = static_cast<uint8_t>(c); pkt[5] = static_cast<uint8_t>(chunks);
        std::memcpy(pkt + 6, &g_x.crc, 4); std::memcpy(pkt + 10, g_x.blk.data() + off, len);
        psp_adhoc_side_send(mac, CH_OWNREC, pkt, static_cast<int>(10 + len));
    }
}
}  // namespace

// The table packets ('OB' / 'OC'), read by dissidia_ownrec_pump's loop for anything that is not a record block.
static bool ownx_packet(const uint8_t src[6], const uint8_t* buf, int n) {
    if (const uint32_t ci = static_cast<uint32_t>(buf[2] << 8 | buf[4]), cn = static_cast<uint32_t>(buf[3] << 8 | buf[5]); n > 10 && buf[0] == 'O' && buf[1] == 'B' && ci < cn && cn * kChunk >= kTableSz && cn <= 512) {
        uint32_t crc; std::memcpy(&crc, buf + 6, 4);
        if (g_x.rx_crc != crc || g_x.rx.size() != cn * kChunk) { g_x.rx_crc = crc; g_x.rx.assign(cn * kChunk, 0); g_x.got.clear(); g_x.rx_len = 0; g_x.rx_done = false; }
        const uint32_t len = static_cast<uint32_t>(n) - 10u; const bool last = ci + 1 == cn;
        if (last ? len <= kChunk : len == kChunk) { std::memcpy(g_x.rx.data() + ci * kChunk, buf + 10, len); g_x.got.insert(ci); if (last) g_x.rx_len = ci * kChunk + len; }
        if (!g_x.rx_done && g_x.got.size() == cn) {
            g_x.rx_done = g_x.rx_len >= kTableSz && crc32(g_x.rx.data(), g_x.rx_len) == crc;
            std::fprintf(stderr, "[OWNSESSION] the host's party table from %s: %s (crc %08X)\n", mac_str(src).c_str(), g_x.rx_done ? "complete" : "CRC MISMATCH, waiting for a resend", crc);
            if (!g_x.rx_done) g_x.got.clear();
        }
        if (g_x.rx_done) { uint8_t k[8] = {'O', 'C', 0, 0}; std::memcpy(k + 4, &crc, 4); psp_adhoc_side_send(src, CH_OWNREC, k, 8); }
        return true;
    }
    if (n >= 8 && buf[0] == 'O' && buf[1] == 'C') {
        uint32_t crc; std::memcpy(&crc, buf + 4, 4);
        if (!g_x.blk.empty() && crc == g_x.crc) { Mac m; std::memcpy(m.data(), src, 6); if (g_x.acked.insert(m).second) std::fprintf(stderr, "[OWNSESSION] %s has my party table\n", mac_str(src).c_str()); }
        return true;
    }
    return false;
}

static void w32(uint32_t a, uint32_t v) { std::memcpy(g_ram + psp_off(a), &v, 4); }
// The net object's owner (root + 0x1660) vtable slot `slot` (its this-adjust at slot - 4), as retail calls it; arg >= 0 = a second argument.
static void owner_call(uint8_t* rd, recomp_context* ctx, uint32_t root, uint32_t slot, int arg) {
    const uint32_t own = r32(root + 0x1660); if (!okp(own)) return;
    const uint32_t vt = r32(own), fn = r32(vt + slot); int16_t adj; std::memcpy(&adj, g_ram + psp_off((vt + slot - 4)), 2);
    FuncPtr f = psp_dispatch_probe_lookup(fn);
    if (!f) { std::fprintf(stderr, "[OWNSESSION] owner +0x%X %08X not found\n", slot, fn); return; }
    const recomp_context saved = *ctx;
    ctx->r[4] = static_cast<int32_t>(own + static_cast<uint32_t>(static_cast<int32_t>(adj))); ctx->r[5] = arg; ctx->r[29] = static_cast<int32_t>(saved.r[29] - 256);
    f(rd, ctx); *ctx = saved;
}

// The host: my picks and the guests' without a row, complete? (each guest's packets say how many it has). out = all of them, by room id.
static bool picks_in(std::vector<PickRec>& out) {
    out = g_px_mine; std::map<int, int> want; std::set<int> rows;   // room id -> its picks without a row
    for (int p = 0; p < 2; p++) for (int r = 0; r < 5; r++) if (const int o = owner_of(p, r); o >= 0) { rows.insert(o); if (o > 0) want[o] = g_rx[p * 5 + r].nx; }
    for (const auto& [key, x] : g_rx) if (key >= 10) want[key / 5 - 2] = x.nx;
    for (const auto& [id, n] : want) for (int i = 0; i < n; i++) { auto it = g_rx.find((2 + id) * 5 + i); if (it == g_rx.end() || !it->second.done) return false; out.push_back({it->second.from, it->second.d, it->second.d.back()}); }
    // a member with no row at all (past the tenth fighter) is only known by his picks: wait for them, 10 s at most
    int none = 0; for (const auto& [id, n] : want) if (!rows.count(id) && n) none++;
    const int members = 1 + psp_adhoc_group_macs(nullptr, nullptr, 0);
    return static_cast<int>(rows.size()) + none >= members || g_x.frames > 600;
}
static void picks_adopt(const std::vector<uint8_t>& b, size_t len) {   // the same bytes on every machine
    g_px_all.clear(); if (len <= kTableSz) return;
    const int n = b[kTableSz]; if (len != kTableSz + 1u + kPickSz * static_cast<size_t>(n)) { std::fprintf(stderr, "[ROWLESS] bad pick list (%d, %zu bytes)\n", n, len); return; }
    std::string t; for (int i = 0; i < n; i++) { const uint8_t* q = b.data() + kTableSz + 1u + kPickSz * static_cast<size_t>(i); PickRec x; std::memcpy(x.mac.data(), q, 6); x.job = q[6]; x.d.assign(q + 7, q + kPickSz); t += " " + mac_str(q) + "=char " + std::to_string(q[7]) + " Lv" + std::to_string(q[8]); g_px_all.push_back(x); }
    std::fprintf(stderr, "[ROWLESS] %d pick(s) without a retail row, records shared:%s\n", n, t.c_str());
}

// One frame of our state 8 (root = the battle net object *0x089D8364). Returns false when retail's exchange should run instead.
static bool ownx_tick(uint8_t* rd, recomp_context* ctx, uint32_t root) {
    g_ram = rd;
    if (!g_x.on || g_x.root != root || stale_x()) {   // the first frame of a new exchange
        static const bool old = ENV_HOT("PSPRECOMP_TAGTEAM_OWNSESSION_OLD") != nullptr;
        if (old || !dissidia_tagteam_ffao_on() || !table()) return false;
        g_x = Xchg{}; g_x.on = true; g_x.root = root; g_x.key = psp_adhoc_group_key();
        g_px_all.clear();
        { uint8_t src[6], buf[16 + kChunk]; while (psp_adhoc_side_recv(CH_OWNREC, src, buf, sizeof buf) >= 0) {} }   // (late packets of the last match; this match's are sent again until acknowledged)
        const int me = own_id(); int mine = 0, want = 0;
        for (int p = 0; p < 2; p++) for (int r = 0; r < 5; r++) {
            const int o = owner_of(p, r);
            if (me != 0 && o == me) { dissidia_ownrec_offer(rd, p, r); mine++; }   // a guest's own rows go out on our channel
            if (me == 0 && o > 0) want++;
        }
        if (me > 0) for (size_t i = 0; i < g_px_mine.size(); i++) { Mine& m = g_mine[(2 + me) * 5 + static_cast<int>(i)]; m.d = g_px_mine[i].d; m.crc = crc32(m.d.data(), kRowSz); m.acked.clear(); m.sends = 0; m.next = 0; }
        std::fprintf(stderr, "[OWNSESSION] setup exchange on our channel (retail's state 8 skipped): member %d, %s %d row(s)\n", me, me == 0 ? "waiting for" : "sending", me == 0 ? want : mine);
    }
    if (g_x.done) return true;
    dissidia_ownrec_pump(rd);
    g_x.frames++;
    const int me = own_id();
    if (me == 0 && g_x.blk.empty()) {   // host: every guest row in?
        bool all = true;
        for (int p = 0; p < 2 && all; p++) for (int r = 0; r < 5; r++) if (owner_of(p, r) > 0) { auto it = g_rx.find(p * 5 + r); if (it == g_rx.end() || !it->second.done) { all = false; break; } }
        std::vector<PickRec> px; if (all) all = picks_in(px);
        if (all) {
            uint8_t* t = table();
            for (int p = 0; p < 2; p++) for (int r = 0; r < 5; r++) if (owner_of(p, r) > 0)
                std::memcpy(t + kRowOff + kPartySz * static_cast<uint32_t>(p) + kRowSz * static_cast<uint32_t>(r), g_rx[p * 5 + r].d.data(), kRowSz);
            g_x.blk.assign(t, t + kTableSz);
            if (!px.empty()) { g_x.blk.push_back(static_cast<uint8_t>(px.size())); for (const PickRec& x : px) { g_x.blk.insert(g_x.blk.end(), x.mac.begin(), x.mac.end()); g_x.blk.push_back(x.job); g_x.blk.insert(g_x.blk.end(), x.d.begin(), x.d.begin() + kPickRec); } }
            g_x.crc = crc32(g_x.blk.data(), g_x.blk.size());
            std::fprintf(stderr, "[OWNSESSION] host: every guest row is in (frame %u), party table crc %08X goes to everyone\n", g_x.frames, g_x.crc);
        }
    }
    bool finished = false;
    if (me == 0 && !g_x.blk.empty()) {
        uint8_t macs[16][6]; const int k = std::min(16, psp_adhoc_group_macs(macs, nullptr, 16)); int have = 0;
        const int64_t now = now_ms(); const bool due = resend_old() ? (g_x.frames % 10) == 1 && g_x.sends < 600 : now >= g_x.next;
        if (due) g_x.next = now + kResendMs;
        for (int i = 0; i < k; i++) { Mac m; std::memcpy(m.data(), macs[i], 6); if (g_x.acked.count(m)) have++; else if (due) { send_table(macs[i]); g_x.sends++; } }
        finished = have >= k; if (finished) picks_adopt(g_x.blk, g_x.blk.size());
    } else if (me != 0 && g_x.rx_done) {
        uint8_t* t = table(); std::memcpy(t, g_x.rx.data(), kTableSz); picks_adopt(g_x.rx, g_x.rx_len); finished = true;
    }
    if (!finished) {
        if ((g_x.frames % 300) == 0) std::fprintf(stderr, "[OWNSESSION] still waiting (frame %u): member %d, %zu row(s) received, table %s\n", g_x.frames, me, g_rx.size(), me == 0 ? (g_x.blk.empty() ? "not built" : "sent, not all acknowledged") : (!g_x.got.empty() ? "partly in" : "not in"));
        return true;
    }
    // done: retail's end of state 8 (FUN_089080C0): the owner's "setup received" (vtable +0x2C), then state 6
    g_x.done = true;
    owner_call(rd, ctx, root, 0x2C, -1);
    w32(root + 0x1658, 6);
    std::fprintf(stderr, "[OWNSESSION] setup exchange done in %u frame(s): party table crc %08X, net state 6\n", g_x.frames, crc32(table(), kTableSz));
    g_rx.clear(); g_mine.clear();
    return true;
}

// ---- Phase 1 step 2: the ready barrier (net state 9) on our channel, for a session whose setup exchange was ours ----
// Retail: FUN_08907300(root, seconds) starts the barrier, FUN_08908628 ticks it; all ready -> owner +0x34, else event
// 4; timer out -> event 3; every end sets state 6. Ours: each machine sends 'RY' to all peers every 5 frames, answered
// with 'RA'; a peer that sent either is ready. It keeps answering for 2 s after it is through, for peers that missed
// one.
namespace {
struct Barrier { bool on = false; uint32_t root = 0, frames = 0, n = 0; std::set<Mac> ready; int64_t linger_until = 0; };
Barrier g_b;
std::atomic<uint32_t> g_barriers{0};   // barriers started so far (the result screen: the retail scene under it has taken the Cross)
}
uint32_t dissidia_own_session_barriers() { return g_barriers.load(std::memory_order_relaxed); }
static bool barrier_own(uint32_t root) { static const bool old = ENV_HOT("PSPRECOMP_TAGTEAM_OWNSESSION_OLD") != nullptr; return !old && g_x.done && g_x.root == root && !stale_x(); }
static void barrier_packets() {
    uint8_t src[6], buf[16]; int n;
    while ((n = psp_adhoc_side_recv(CH_OWNBAR, src, buf, sizeof buf)) >= 0) {
        if (n < 2 || buf[0] != 'R' || (buf[1] != 'Y' && buf[1] != 'A')) continue;
        Mac m; std::memcpy(m.data(), src, 6);
        if (g_b.on && g_b.ready.insert(m).second) std::fprintf(stderr, "[OWNSESSION] barrier: %s is ready ('R%c')\n", mac_str(src).c_str(), buf[1]);
        if (buf[1] == 'Y' && (g_b.on || now_ms() < g_b.linger_until)) { const uint8_t a[2] = {'R', 'A'}; psp_adhoc_side_send(src, CH_OWNBAR, a, 2); }
    }
}

// ---- #232: the setup app's member status on our channel ----
// Retail: every change of a member's status record (18 bytes, DAT_09B6EEF8 + id * 0x12; byte 5 = the start's confirm
// bits: 0x10 Enter pressed, 4 all pressed, 1 go) is posted as type 0x12 to the host, who sends it on as type 0x16 and
// answers "everybody has bit 1" with result code 4. Ours: each machine keeps sending its newest record to everybody, each
// writes what it gets into its own table and finds code 4 itself. Retail's start steps read the same table as before.
namespace {
struct Stat { std::array<uint8_t, 18> d{}; int id = -1; };
Stat g_st_mine; std::map<int, Stat> g_st_peer; uint32_t g_st_n = 0; int64_t g_st_until = 0, g_st_change = 0; bool g_st_all = false;
constexpr uint32_t kStatTab = 0x09B6EEF8u, kMemberTab = 0x09B6DF08u, kResult = 0x09B6EEF0u;
bool menu_up() { return r32(0x089DD4C0u) == 2u; }   // (the menu overlay: the room view and its tables exist)
uint32_t room_view() { const uint32_t pp = r32(0x08A6D7E0u); return okp(pp) ? r32(pp) : 0u; }
void owner_flag(uint32_t view, uint32_t bit) { const uint32_t v = r32(view + 0x214u) | bit; std::memcpy(g_ram + psp_off((view + 0x214u)), &v, 4); }   // (the view's pending flags: its pump FUN_08A6FBC4 hands them to the app, as for a received message)
void stat_send() {
    uint8_t m[21] = {'S', 'T', static_cast<uint8_t>(g_st_mine.id)}; std::memcpy(m + 3, g_st_mine.d.data(), 18);
    uint8_t macs[16][6]; const int k = std::min(16, psp_adhoc_group_macs(macs, nullptr, 16));
    for (int i = 0; i < k; i++) psp_adhoc_side_send(macs[i], CH_OWNSTAT, m, sizeof m);
}
void stat_apply(uint32_t view, const Stat& s) {
    uint8_t* e = g_ram + psp_off((kStatTab + 18u * static_cast<uint32_t>(s.id)));
    if (std::memcmp(e, s.d.data(), 18) != 0) { std::memcpy(e, s.d.data(), 18); owner_flag(view, 8u); }
    int n = 0, go = 0;
    for (uint32_t i = 0; i < 10; i++) { int16_t id; std::memcpy(&id, g_ram + psp_off((kMemberTab + i * 0x1Cu + 0x1Au)), 2); if (id < 0 || id >= 10) continue; n++; go += g_ram[psp_off((kStatTab + 18u * static_cast<uint32_t>(id) + 5u))] & 1; }
    const bool all = n >= 2 && go == n;
    if (all && !g_st_all) { const uint32_t c[2] = {4u, 0u}; std::memcpy(g_ram + psp_off(kResult), c, 8); owner_flag(view, 4u); std::fprintf(stderr, "[OWNSTART] all %d members confirmed the start (our channel)\n", n); }
    g_st_all = all;
}
void stat_tick() {
    static const bool old = ENV_HOT("PSPRECOMP_TAGTEAM_OWNSTART_OLD") != nullptr; if (old) return;
    uint8_t src[6], b[32]; int n;
    while ((n = psp_adhoc_side_recv(CH_OWNSTAT, src, b, sizeof b)) >= 0) {
        if (n != 21 || b[0] != 'S' || b[1] != 'T' || b[2] >= 10) continue;
        Stat s; s.id = b[2]; std::memcpy(s.d.data(), b + 3, 18); g_st_peer[s.id] = s;
    }
    const int64_t now = now_ms();
    if (menu_up()) g_st_until = now + 3000;   // (after the start: 3 s more, for a member that missed the last one)
    else if (now > g_st_until) { g_st_mine.id = -1; g_st_peer.clear(); }
    static const int64_t hold = ENV_HOT("PSPRECOMP_TEST_OWNSTART_LAG") ? std::atoll(ENV_HOT("PSPRECOMP_TEST_OWNSTART_LAG")) : 0;   // test aid: my records leave this many ms late
    if (g_st_mine.id >= 0 && !dissidia_tagteam_overflow_member() && now - g_st_change >= hold && (g_st_n++ % 10) == 0) stat_send();
    const uint32_t view = menu_up() ? room_view() : 0u; if (!okp(view) || !dissidia_tagteam_ffao_on()) return;
    for (const auto& e : g_st_peer) if (e.first != g_st_mine.id) stat_apply(view, e.second);
}
}
// ---- the room's member table on our channel ----
// Retail's send queue to a guest is 16 KB (FUN_08904C6C). When many join at once the host fills it with party records (type 0x14,
// 3,756 B each) and the member tables behind them (type 0x13) are dropped and not sent again: guests stayed at 5 of 10 members,
// and the five without a party held everybody's start on a black screen. Ours: the host keeps sending its table while the menu is up.
namespace {
constexpr int kTabBytes = 10 * 0x1C;
uint8_t g_mt[kTabBytes]; int64_t g_mt_t = 0; uint32_t g_mt_n = 0;
bool room_guest() { const uint32_t r = r32(0x089D8364u); return okp(r) && r32(r + 0x1644u) != 0u; }
int tab_count(const uint8_t* t) { int n = 0; for (int i = 0; i < 10; i++) { int16_t id; std::memcpy(&id, t + i * 0x1C + 0x1A, 2); n += id >= 0 && id < 10; } return n; }
bool tab_old() { static const bool old = ENV_HOT("PSPRECOMP_TAGTEAM_OWNTABLE_OLD") != nullptr; return old; }
void tab_tick() {
    if (tab_old()) return;
    uint8_t src[6], b[kTabBytes + 8]; int n;
    while ((n = psp_adhoc_side_recv(CH_OWNTAB, src, b, sizeof b)) >= 0) if (n == kTabBytes + 2 && b[0] == 'M' && b[1] == 'T') { std::memcpy(g_mt, b + 2, kTabBytes); g_mt_t = now_ms(); }
    if (!menu_up() || !dissidia_tagteam_ffao_on() || room_guest() || dissidia_tagteam_overflow_member() || (g_mt_n++ % 10) != 0) return;
    uint8_t m[kTabBytes + 2] = {'M', 'T'}; std::memcpy(m + 2, g_ram + psp_off(kMemberTab), kTabBytes);
    if (tab_count(m + 2) < 2) return;
    uint8_t macs[16][6]; const int k = std::min(16, psp_adhoc_group_macs(macs, nullptr, 16));
    for (int i = 0; i < k; i++) psp_adhoc_side_send(macs[i], CH_OWNTAB, m, sizeof m);
}
}
// Party Select on a guest: take the host's table when it has more members than the one retail delivered.
void dissidia_own_member_table(uint8_t* rd) {
    g_ram = rd; if (!room_guest()) return;
    uint8_t* t = g_ram + psp_off(kMemberTab);
    static const int lost = ENV_HOT("PSPRECOMP_TEST_OWNPARTY_LOST") ? std::atoi(ENV_HOT("PSPRECOMP_TEST_OWNPARTY_LOST")) : 0;   // test aid: retail never delivers the members from this id on
    if (lost) for (int i = 0; i < 10; i++) { int16_t id; std::memcpy(&id, t + i * 0x1C + 0x1A, 2); if (id >= lost) { id = -1; std::memcpy(t + i * 0x1C + 0x1A, &id, 2); } }
    if (tab_old() || now_ms() - g_mt_t > 1500) return;
    const int have = tab_count(t), all = tab_count(g_mt);
    if (all > have) { std::memcpy(t, g_mt, kTabBytes); std::fprintf(stderr, "[OWNTABLE] member table from the host on our channel: %d members, retail delivered %d\n", all, have); }
}
// The setup app's post of my status record (type 0x12: 18 bytes + my member id). True = taken, retail sends nothing.
bool dissidia_own_status_post(uint8_t* rd, uint32_t view, uint32_t rec) {
    static const bool old = ENV_HOT("PSPRECOMP_TAGTEAM_OWNSTART_OLD") != nullptr;
    g_ram = rd; if (old || !dissidia_tagteam_ffao_on() || !okp(view) || !okp(rec)) return false;
    int16_t id; std::memcpy(&id, g_ram + psp_off((rec + 18u)), 2); if (id < 0 || id >= 10) return false;
    if (g_st_mine.id != id || std::memcmp(g_st_mine.d.data(), g_ram + psp_off(rec), 18) != 0) { g_st_change = now_ms(); g_st_n = 0; }
    g_st_mine.id = id; std::memcpy(g_st_mine.d.data(), g_ram + psp_off(rec), 18);
    stat_apply(view, g_st_mine);
    return true;
}
// A new setup app (FUN_08AB7644): the last match's confirm bits must not count for this one. The others send theirs again.
void dissidia_own_status_reset(uint8_t* rd) {
    static const bool old = ENV_HOT("PSPRECOMP_TAGTEAM_OWNSTART_OLD") != nullptr;
    g_ram = rd; if (old || !dissidia_tagteam_ffao_on()) return;
    g_st_mine.id = -1; g_st_peer.clear(); g_st_all = false; std::memset(g_ram + psp_off(kStatTab), 0, 10 * 18);
}

// ---- the skins of the match (docs/multiplayer.md "Skins") ----
static int call_object_id(uint8_t* rd, recomp_context* ctx, int ch, int costume, int kind) {   // FUN_088FB934: a model's object id, -1 = none
    const FuncPtr f = psp_dispatch_probe_lookup(0x088FB934u);
    if (!f) return -1;
    const recomp_context saved = *ctx;
    ctx->r[4] = ch; ctx->r[5] = costume; ctx->r[6] = kind; ctx->r[29] = static_cast<int32_t>(saved.r[29] - 256);
    f(rd, ctx);
    const int id = static_cast<int>(ctx->r[2]);
    *ctx = saved;
    return id;
}
static FuncPtr g_link_check = nullptr;   // FUN_08907C0C: retail's link check (lost -> event 5)
// Before the setup exchange (either kind) runs: every machine must load the same models, so it waits here until the group has agreed on the skins and NT scenes.
static bool skins_wait(uint8_t* rd, recomp_context* ctx, uint32_t root) {
    g_ram = rd;
    if (psp_adhoc_retail_mode() || !table()) return false;   // (a PPSSPP player has no skins: member_look then gives the usual outfit)
    if (const char* t = ENV_HOT("PSPRECOMP_TAGTEAM_TEST_SAVELOOK"))   // test aid, as in tagteam.cpp save_look: also in the records the others get
        for (int p = 0; p < 2; p++) for (int r = 0; r < 5; r++) if (owner_of(p, r) == own_id()) table()[kRowOff + kPartySz * static_cast<uint32_t>(p) + kRowSz * static_cast<uint32_t>(r) + 0x774] = static_cast<uint8_t>(std::atoi(t));
    DissidiaSkinPick picks[2];
    if (!dissidia_tagteam_own_picks(picks)) {
        int n = 0;
        for (int p = 0; p < 2; p++) for (int r = 0; r < 5; r++) {
            const uint8_t* row = table() + kRowOff + kPartySz * static_cast<uint32_t>(p) + kRowSz * static_cast<uint32_t>(r);
            if (owner_of(p, r) == own_id() && row[0] && n < 2) picks[n++] = {row[0], row[0x774]};
        }
    }
    const bool skins = dissidia_skin_match_wait(rd, own_id(), picks), scenes = dissidia_scene_match_wait(rd, own_id(), picks);   // (both at once)
    if (!skins && !scenes) return false;
    if (g_link_check) { const recomp_context saved = *ctx; ctx->r[4] = static_cast<int32_t>(root); ctx->r[29] = static_cast<int32_t>(saved.r[29] - 256); g_link_check(rd, ctx); *ctx = saved; }
    return true;
}
// FUN_088FABA4(side, row of the party table) makes a side's record for the fight. A look that is an added skin's means nothing on the other
// machines: the agreed skin or the first outfit takes its place, and an assist wears its first outfit.
static void side_from_row(uint8_t* rd, recomp_context* ctx, FuncPtr orig) {
    const uint32_t side = static_cast<uint32_t>(ctx->r[4]), row = static_cast<uint32_t>(ctx->r[5]);
    orig(rd, ctx);
    g_ram = rd;
    const uint32_t t = r32(kPartyTablePtr);
    if (side > 1 || !okp(t) || row < t + kRowOff || !psp_adhoc_in_session()) return;
    const uint32_t p = (row - t - kRowOff) / kPartySz, r = (row - t - kRowOff) % kPartySz / kRowSz;
    if (p > 1 || r > 4) return;
    uint8_t* s = rd + psp_off(0x09AFB8A0u + 0x1060u * side);   // +0x774 look, +0xF3A model id, +0xF3E assist id, +0x1058 the characters and costumes of both
    const auto first = [&](int ch, int kind) { return static_cast<uint16_t>(call_object_id(rd, ctx, ch, 1, kind)); };
    if (s[0x774] >= dissidia_skins::kFirstCostume) {
        int id = -1;
        const int look = dissidia_skin_match_member_look(owner_of(static_cast<int>(p), static_cast<int>(r)), s[0], &id);
        const uint16_t m = id >= 0 ? static_cast<uint16_t>(id) : first(s[0], 0);
        std::fprintf(stderr, "[SKINS] side %u fighter %d: look %d -> %d (object %u)\n", side, s[0], s[0x774], look, m);
        s[0x774] = s[0x1059] = static_cast<uint8_t>(look);
        std::memcpy(s + 0xF3A, &m, 2);
    }
    if (s[0x105B] >= dissidia_skins::kFirstCostume && s[0x105B] < 0x80) {
        const uint16_t m = first(s[0x105A], 1);
        s[0x105B] = 1;
        std::memcpy(s + 0xF3E, &m, 2);
    }
}

// Install (from tagteam_menu.cpp): the record builder hook (spike 0.3) and our state 8.
void dissidia_own_session_install(uint8_t* rdram) {
    g_ram = rdram;
    if (static FuncPtr o8 = psp_dispatch_probe_lookup(0x089080C0u); o8) {
        static bool done = false;
        if (!done) { done = true; psp_dispatch_register(0x089080C0u, [](uint8_t* rd, recomp_context* ctx) {
            const uint32_t root = static_cast<uint32_t>(ctx->r[4]);
            if (skins_wait(rd, ctx, root)) return;
            if (!ownx_tick(rd, ctx, root)) { if (g_x.root == root || stale_x()) g_x = Xchg{}; o8(rd, ctx); }
        }); }
    } else std::fprintf(stderr, "[OWNSESSION] FUN_089080C0 not found: retail's setup exchange stays\n");
    // Retail starts every setup exchange with FUN_089072DC(root, seconds) (state 8): a new one begins here, also for the next match on the same net object
    // (round 2 of a room used to find the first match's exchange "done" and never finish state 8: white screen at the second Enter Battle).
    if (static FuncPtr o72 = psp_dispatch_probe_lookup(0x089072DCu); o72) {
        static bool done = false;
        if (!done) { done = true; psp_dispatch_register(0x089072DCu, [](uint8_t* rd, recomp_context* ctx) {
            o72(rd, ctx);
            dissidia_skin_match_reset(rd);
            dissidia_scene_match_reset(rd);
            static const bool old = ENV_HOT("PSPRECOMP_TAGTEAM_OWNSESSION_RESET_OLD") != nullptr;
            if (!old && g_x.on) { std::fprintf(stderr, "[OWNSESSION] retail starts a new setup exchange: ours starts over\n"); g_x = Xchg{}; }
        }); }
    }
    g_link_check = psp_dispatch_probe_lookup(0x08907C0Cu);
    if (static FuncPtr oside = psp_dispatch_probe_lookup(0x088FABA4u); oside) {
        static bool done = false;
        if (!done) { done = true; psp_dispatch_register(0x088FABA4u, [](uint8_t* rd, recomp_context* ctx) { side_from_row(rd, ctx, oside); }); }
    }
    static FuncPtr ob0 = psp_dispatch_probe_lookup(0x08907300u), ob1 = psp_dispatch_probe_lookup(0x08908628u), otk = psp_dispatch_probe_lookup(0x08907F14u), olive = psp_dispatch_probe_lookup(0x08907C0Cu);
    if (ob0 && ob1 && otk && olive) {
        static bool done = false;
        if (!done) { done = true;
            psp_dispatch_register(0x08907300u, [](uint8_t* rd, recomp_context* ctx) {   // barrier start
                g_ram = rd; const uint32_t root = static_cast<uint32_t>(ctx->r[4]);
                if (!barrier_own(root)) { ob0(rd, ctx); return; }
                float k; std::memcpy(&k, g_ram + psp_off(0x089C9F54u), 4); const float t = static_cast<float>(static_cast<int32_t>(ctx->r[5])) * k;
                w32(root + 0x1690, 0x12345u); std::memcpy(g_ram + psp_off((root + 0x168C)), &t, 4); std::memset(g_ram + psp_off((root + 0x1694)), 0, 0x40);
                w32(root + 0x16D4, 0); w32(root + 0x1658, 9);
                const uint32_t n = g_b.n + 1; g_b = Barrier{}; g_b.on = true; g_b.root = root; g_b.n = n;
                g_barriers.store(n, std::memory_order_relaxed);
                std::fprintf(stderr, "[OWNSESSION] ready barrier %u on our channel (retail's state 9 skipped), timer %.0f\n", n, t);
            });
            psp_dispatch_register(0x08908628u, [](uint8_t* rd, recomp_context* ctx) {   // barrier tick
                g_ram = rd; const uint32_t root = static_cast<uint32_t>(ctx->r[4]);
                if (!g_b.on || g_b.root != root) { ob1(rd, ctx); return; }
                { const recomp_context saved = *ctx; ctx->r[29] = static_cast<int32_t>(saved.r[29] - 256); olive(rd, ctx); *ctx = saved; }   // retail's link check (lost -> event 5)
                if (r32(root + 0x1658) != 9) { g_b.on = false; return; }
                barrier_packets();
                uint8_t macs[16][6]; const int k = std::min(16, psp_adhoc_group_macs(macs, nullptr, 16)); int have = 0;
                for (int i = 0; i < k; i++) { Mac m; std::memcpy(m.data(), macs[i], 6); if (g_b.ready.count(m)) have++; if ((g_b.frames % 5) == 0) { const uint8_t y[2] = {'R', 'Y'}; psp_adhoc_side_send(macs[i], CH_OWNBAR, y, 2); } }
                g_b.frames++;
                if (have >= k) {
                    g_b.on = false; g_b.linger_until = now_ms() + 2000;
                    owner_call(rd, ctx, root, 0x34, -1); w32(root + 0x1658, 6);
                    std::fprintf(stderr, "[OWNSESSION] ready barrier %u done in %u frame(s): %d peer(s) ready, net state 6\n", g_b.n, g_b.frames, k);
                    return;
                }
                float t; std::memcpy(&t, g_ram + psp_off((root + 0x168C)), 4);
                if (t > 0.0f) {
                    float d; std::memcpy(&d, g_ram + psp_off((r32(0x089D69E0u) + 0x18)), 4); t -= d; std::memcpy(g_ram + psp_off((root + 0x168C)), &t, 4);
                    if (t <= 0.0f) { g_b.on = false; owner_call(rd, ctx, root, 0x1C, 3); w32(root + 0x1658, 6); std::fprintf(stderr, "[OWNSESSION] ready barrier %u timed out: %d of %d peer(s) ready\n", g_b.n, have, k); return; }
                }
                if ((g_b.frames % 300) == 0) { std::string w; for (int i = 0; i < k; i++) { Mac m; std::memcpy(m.data(), macs[i], 6); w += " " + mac_str(macs[i]) + (g_b.ready.count(m) ? "(ready)" : "(silent)"); }
                    std::fprintf(stderr, "[OWNSESSION] ready barrier %u still waiting (frame %u): %d of %d peer(s) ready:%s\n", g_b.n, g_b.frames, have, k, w.c_str()); }
            });
            psp_dispatch_register(0x08907F14u, [](uint8_t* rd, recomp_context* ctx) {   // the net tick: answer late 'RY's after our barrier
                otk(rd, ctx); g_ram = rd; stat_tick(); tab_tick();
                if (!g_b.on && g_b.linger_until && now_ms() < g_b.linger_until) barrier_packets();
            });
        }
    } else std::fprintf(stderr, "[OWNSESSION] barrier functions not found: retail's ready barrier stays\n");
    if (!ENV_HOT("PSPRECOMP_TEST_OWNREC")) return;
    // FUN_08AB78E8 calls FUN_088F6D80 (which calls FUN_088F6A58 and adds two fields) or FUN_088F6A58 alone, by a session flag: both are hooked
    static FuncPtr o = psp_dispatch_probe_lookup(0x088F6D80u), o2 = psp_dispatch_probe_lookup(0x088F6A58u);
    if (!o || !o2) { std::fprintf(stderr, "[OWNREC] FUN_088F6D80 / FUN_088F6A58 not found: spike off\n"); return; }
    psp_dispatch_register(0x088F6D80u, [](uint8_t* rd, recomp_context* ctx) {
        const int p = static_cast<int>(ctx->r[4]), r = static_cast<int>(ctx->r[5]), ch = static_cast<int>(ctx->r[6]);
        o(rd, ctx);
        if (ch > 0) { dissidia_ownrec_offer(rd, p, r); dissidia_ownrec_pump(rd); }
    });
    psp_dispatch_register(0x088F6A58u, [](uint8_t* rd, recomp_context* ctx) {
        const int p = static_cast<int>(ctx->r[4]), r = static_cast<int>(ctx->r[5]), ch = static_cast<int>(ctx->r[6]);
        o2(rd, ctx);
        if (ch > 0) { dissidia_ownrec_offer(rd, p, r); dissidia_ownrec_pump(rd); }
    });
    std::fprintf(stderr, "[OWNREC] spike 0.3 on: record blocks also go over side channel %u\n", CH_OWNREC);
}
