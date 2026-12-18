// #232 own session (docs/own-session.md): the pieces of an online battle we run ourselves instead of retail's Communications Group Battle.
//
// Spike 0.3 (PSPRECOMP_TEST_OWNREC=1): the fighter record blocks over our side channel. Retail's party table (*0x089D7F38, 56284 bytes) is a 0x70C
// header and 2 parties x 5 rows of 0x1548 bytes (the row block at 0x70C + p * 0x6A68 + r * 0x1548). Each machine builds the blocks of its own rows
// from its save (FUN_088F6D80(party, row, char, job), called by retail's row step FUN_08AB78E8); retail then carries them to the host over PTP
// (5448 bytes each) and the host's assembled table back to everyone. Here every block this machine builds is also sent on side channel 6 to every
// group member (chunks with a CRC, resent until each acknowledges it), and at retail's mode-5 start (FUN_08AB74FC) each machine compares the blocks
// it received with what retail's transfer put in its table ([OWNREC] lines). Same bytes = our channel can replace the PTP record exchange.
#include "psp_runtime.h"
#include "recomp.h"
#include "gw.h"
#include "hle/psp_hle.h"
#include "hle/psp_hle_adhoc.h"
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

bool dissidia_tagteam_overflow_member(); int overflow_index();   // tagteam.cpp (16 Dec: an overflow member's own id)
namespace {
constexpr uint16_t CH_OWNREC = 6, CH_OWNBAR = 7;
constexpr uint32_t kPartyTablePtr = 0x089D7F38u, kRowOff = 0x70Cu, kPartySz = 0x6A68u, kRowSz = 0x1548u, kChunk = 960u;
constexpr uint32_t kChunks = (kRowSz + kChunk - 1) / kChunk;
using Mac = std::array<uint8_t, 6>;
uint8_t* g_ram = nullptr;
uint32_t r32(uint32_t a) { uint32_t v; std::memcpy(&v, g_ram + (a & 0x07FFFFFFu), 4); return v; }
bool okp(uint32_t a) { return a >= 0x08000000u && a < 0x0C000000u; }
uint32_t crc32(const uint8_t* d, size_t n) { uint32_t c = 0xFFFFFFFFu; for (size_t i = 0; i < n; i++) { c ^= d[i]; for (int k = 0; k < 8; k++) c = (c >> 1) ^ (0xEDB88320u & (0u - (c & 1u))); } return ~c; }
std::string mac_str(const uint8_t* m) { char b[24]; std::snprintf(b, sizeof b, "%02x:%02x:%02x:%02x:%02x:%02x", m[0], m[1], m[2], m[3], m[4], m[5]); return b; }

struct Mine { std::vector<uint8_t> d; uint32_t crc = 0; std::set<Mac> acked; uint32_t sends = 0; };
struct Rx { std::vector<uint8_t> d = std::vector<uint8_t>(kRowSz); uint32_t got = 0; uint32_t crc = 0; bool done = false; Mac from{}; };
std::map<int, Mine> g_mine;   // key party * 5 + row
std::map<int, Rx> g_rx;
uint32_t g_pump_n = 0;

void send_block(const uint8_t mac[6], int key, const Mine& m) {
    uint8_t pkt[10 + kChunk];
    for (uint32_t c = 0; c < kChunks; c++) {
        const uint32_t off = c * kChunk, len = std::min(kChunk, kRowSz - off);
        pkt[0] = 'O'; pkt[1] = 'R'; pkt[2] = static_cast<uint8_t>(key / 5); pkt[3] = static_cast<uint8_t>(key % 5); pkt[4] = static_cast<uint8_t>(c); pkt[5] = static_cast<uint8_t>(kChunks);
        std::memcpy(pkt + 6, &m.crc, 4); std::memcpy(pkt + 10, m.d.data() + off, len);
        psp_adhoc_side_send(mac, CH_OWNREC, pkt, static_cast<int>(10 + len));
    }
}
}  // namespace

// A record block this machine built (party p, row r): kept and sent to every member until each acknowledges it.
void dissidia_ownrec_offer(uint8_t* rdram, int p, int r) {
    g_ram = rdram;
    const uint32_t t = r32(kPartyTablePtr);
    if (!okp(t) || p < 0 || p > 1 || r < 0 || r > 4) return;
    const uint8_t* b = rdram + ((t + kRowOff + kPartySz * static_cast<uint32_t>(p) + kRowSz * static_cast<uint32_t>(r)) & 0x07FFFFFFu);
    Mine& m = g_mine[p * 5 + r]; m.d.assign(b, b + kRowSz); m.crc = crc32(b, kRowSz); m.acked.clear(); m.sends = 0;
    std::fprintf(stderr, "[OWNREC] my block party %d row %d built: crc %08X, sent on the side channel\n", p, r, m.crc);
}

static bool ownx_packet(const uint8_t src[6], const uint8_t* buf, int n);
void dissidia_ownrec_pump(uint8_t* rdram) {
    g_ram = rdram;
    uint8_t src[6], buf[16 + kChunk]; int n;
    while ((n = psp_adhoc_side_recv(CH_OWNREC, src, buf, sizeof buf)) >= 0) {
        if (n >= 10 && buf[0] == 'O' && buf[1] == 'R' && buf[2] < 2 && buf[3] < 5 && buf[4] < kChunks) {
            const int key = buf[2] * 5 + buf[3]; uint32_t crc; std::memcpy(&crc, buf + 6, 4);
            Rx& x = g_rx[key];
            if (x.crc != crc) { x.crc = crc; x.got = 0; x.done = false; std::memcpy(x.from.data(), src, 6); }
            const uint32_t off = buf[4] * kChunk, len = std::min(kChunk, kRowSz - off);
            if (static_cast<uint32_t>(n) >= 10 + len) { std::memcpy(x.d.data() + off, buf + 10, len); x.got |= 1u << buf[4]; }
            if (!x.done && x.got == (1u << kChunks) - 1u) {
                x.done = crc32(x.d.data(), kRowSz) == crc;
                std::fprintf(stderr, "[OWNREC] block party %d row %d from %s: %s (crc %08X)\n", buf[2], buf[3], mac_str(src).c_str(), x.done ? "complete" : "CRC MISMATCH, waiting for a resend", crc);
                if (!x.done) x.got = 0;
            }
            if (x.done) { uint8_t k[8] = {'O', 'K', buf[2], buf[3]}; std::memcpy(k + 4, &crc, 4); psp_adhoc_side_send(src, CH_OWNREC, k, 8); }
        } else if (ownx_packet(src, buf, n)) {
        } else if (n >= 8 && buf[0] == 'O' && buf[1] == 'K' && buf[2] < 2 && buf[3] < 5) {
            const int key = buf[2] * 5 + buf[3]; uint32_t crc; std::memcpy(&crc, buf + 4, 4);
            auto it = g_mine.find(key); if (it == g_mine.end() || it->second.crc != crc) continue;
            Mac m; std::memcpy(m.data(), src, 6);
            if (it->second.acked.insert(m).second) std::fprintf(stderr, "[OWNREC] my block party %d row %d: %s has it\n", buf[2], buf[3], mac_str(src).c_str());
        }
    }
    if ((g_pump_n++ % 10) != 0) return;   // resend what is not acknowledged every 10th call
    uint8_t macs[16][6]; const int k = psp_adhoc_group_macs(macs, nullptr, 16);
    for (auto& [key, m] : g_mine)
        for (int i = 0; i < k && i < 16; i++) { Mac mm; std::memcpy(mm.data(), macs[i], 6); if (!m.acked.count(mm) && m.sends < 400) { send_block(macs[i], key, m); m.sends++; } }
}

// At retail's mode-5 start: every block received on our channel against the same bytes of the party table retail's transfer filled. Returns mismatches.
int dissidia_ownrec_compare(uint8_t* rdram) {
    g_ram = rdram; dissidia_ownrec_pump(rdram);
    const uint32_t t = r32(kPartyTablePtr); if (!okp(t)) return -1;
    int bad = 0, n = 0;
    for (const auto& [key, x] : g_rx) {
        const uint8_t* b = rdram + ((t + kRowOff + kPartySz * static_cast<uint32_t>(key / 5) + kRowSz * static_cast<uint32_t>(key % 5)) & 0x07FFFFFFu);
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

// ---- Phase 1 step 1: the setup exchange on our channel (FFA online; PSPRECOMP_TAGTEAM_OWNSESSION_OLD=1: retail's PTP exchange) ----
// Retail's state 8 (FUN_089080C0, started by FUN_088F6A24 -> FUN_089072DC) carries every guest's own rows (slot owner table *0x089D7F40 == its member id)
// to the host and the host's whole party table (0xDBDC bytes) back to every guest over PTP channel 0, then calls the owner's "setup received" (+0x2C) and
// sets state 6. Here the state 8 tick is ours: every guest sends its rows on side channel 6 (the record blocks of spike 0.3), the host writes the rows it
// receives into its table and sends the whole table back ('OB' chunks, acknowledged with 'OC'), and each machine finishes like retail once it is done.
bool dissidia_tagteam_ffao_on();   // tagteam_menu.cpp: the online Free-for-all flow is running
namespace {
constexpr uint32_t kTableSz = 0xDBDCu, kTChunks = (kTableSz + kChunk - 1) / kChunk;
constexpr uint32_t kOwnerTablePtr = 0x089D7F40u, kOwnIdAddr = 0x089D7F44u;
struct Xchg {
    bool on = false, done = false; uint32_t root = 0; uint32_t frames = 0;
    std::vector<uint8_t> blk; uint32_t crc = 0; std::set<Mac> acked; uint32_t sends = 0;   // host: the merged table and who has it
    std::vector<uint8_t> rx = std::vector<uint8_t>(kTableSz); uint64_t got = 0; uint32_t rx_crc = 0; bool rx_done = false;   // guest: the host's table
};
Xchg g_x;
int8_t owner_of(int p, int r) { const uint32_t t = r32(kOwnerTablePtr); return okp(t) ? static_cast<int8_t>(g_ram[(t + static_cast<uint32_t>(p * 5 + r)) & 0x07FFFFFFu]) : -1; }
// 16 Dec (reg232 mp_room_overflow): an overflow member is room member 10+k (his rows carry that id), not the member his game mirrors. PSPRECOMP_TAGTEAM_OVFROW_OLD=1: the game's byte.
int own_id() { static const bool old = std::getenv("PSPRECOMP_TAGTEAM_OVFROW_OLD") != nullptr;
    if (!old && dissidia_tagteam_overflow_member()) { const int k = overflow_index(); if (k >= 0) return 10 + k; }
    return static_cast<int8_t>(g_ram[kOwnIdAddr & 0x07FFFFFFu]); }
uint8_t* table() { const uint32_t t = r32(kPartyTablePtr); return okp(t) ? g_ram + (t & 0x07FFFFFFu) : nullptr; }

void send_table(const uint8_t mac[6]) {
    uint8_t pkt[10 + kChunk];
    for (uint32_t c = 0; c < kTChunks; c++) {
        const uint32_t off = c * kChunk, len = std::min(kChunk, kTableSz - off);
        pkt[0] = 'O'; pkt[1] = 'B'; pkt[2] = 0; pkt[3] = 0; pkt[4] = static_cast<uint8_t>(c); pkt[5] = static_cast<uint8_t>(kTChunks);
        std::memcpy(pkt + 6, &g_x.crc, 4); std::memcpy(pkt + 10, g_x.blk.data() + off, len);
        psp_adhoc_side_send(mac, CH_OWNREC, pkt, static_cast<int>(10 + len));
    }
}
}  // namespace

// The table packets ('OB' / 'OC'), read by dissidia_ownrec_pump's loop for anything that is not a record block.
static bool ownx_packet(const uint8_t src[6], const uint8_t* buf, int n) {
    if (n >= 10 && buf[0] == 'O' && buf[1] == 'B' && buf[4] < kTChunks) {
        uint32_t crc; std::memcpy(&crc, buf + 6, 4);
        if (g_x.rx_crc != crc) { g_x.rx_crc = crc; g_x.got = 0; g_x.rx_done = false; }
        const uint32_t off = buf[4] * kChunk, len = std::min(kChunk, kTableSz - off);
        if (static_cast<uint32_t>(n) >= 10 + len) { std::memcpy(g_x.rx.data() + off, buf + 10, len); g_x.got |= 1ull << buf[4]; }
        if (!g_x.rx_done && g_x.got == (1ull << kTChunks) - 1ull) {
            g_x.rx_done = crc32(g_x.rx.data(), kTableSz) == crc;
            std::fprintf(stderr, "[OWNSESSION] the host's party table from %s: %s (crc %08X)\n", mac_str(src).c_str(), g_x.rx_done ? "complete" : "CRC MISMATCH, waiting for a resend", crc);
            if (!g_x.rx_done) g_x.got = 0;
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

static void w32(uint32_t a, uint32_t v) { std::memcpy(g_ram + (a & 0x07FFFFFFu), &v, 4); }
// The net object's owner (root + 0x1660) vtable slot `slot` (its this-adjust at slot - 4), as retail calls it; arg >= 0 = a second argument.
static void owner_call(uint8_t* rd, recomp_context* ctx, uint32_t root, uint32_t slot, int arg) {
    const uint32_t own = r32(root + 0x1660); if (!okp(own)) return;
    const uint32_t vt = r32(own), fn = r32(vt + slot); int16_t adj; std::memcpy(&adj, g_ram + ((vt + slot - 4) & 0x07FFFFFFu), 2);
    FuncPtr f = psp_dispatch_probe_lookup(fn);
    if (!f) { std::fprintf(stderr, "[OWNSESSION] owner +0x%X %08X not found\n", slot, fn); return; }
    const recomp_context saved = *ctx;
    ctx->r[4] = static_cast<int32_t>(own + static_cast<uint32_t>(static_cast<int32_t>(adj))); ctx->r[5] = arg; ctx->r[29] = static_cast<int32_t>(saved.r[29] - 256);
    f(rd, ctx); *ctx = saved;
}

// One frame of our state 8 (root = the battle net object *0x089D8364). Returns false when retail's exchange should run instead.
static bool ownx_tick(uint8_t* rd, recomp_context* ctx, uint32_t root) {
    g_ram = rd;
    if (!g_x.on || g_x.root != root) {   // the first frame of a new exchange
        static const bool old = std::getenv("PSPRECOMP_TAGTEAM_OWNSESSION_OLD") != nullptr;
        if (old || !dissidia_tagteam_ffao_on() || !table()) return false;
        g_x = Xchg{}; g_x.on = true; g_x.root = root;
        const int me = own_id(); int mine = 0, want = 0;
        for (int p = 0; p < 2; p++) for (int r = 0; r < 5; r++) {
            const int o = owner_of(p, r);
            if (me != 0 && o == me) { dissidia_ownrec_offer(rd, p, r); mine++; }   // a guest's own rows go out on our channel
            if (me == 0 && o > 0) want++;
        }
        std::fprintf(stderr, "[OWNSESSION] setup exchange on our channel (retail's state 8 skipped): member %d, %s %d row(s)\n", me, me == 0 ? "waiting for" : "sending", me == 0 ? want : mine);
    }
    if (g_x.done) return true;
    dissidia_ownrec_pump(rd);
    g_x.frames++;
    const int me = own_id();
    if (me == 0 && g_x.blk.empty()) {   // host: every guest row in?
        bool all = true;
        for (int p = 0; p < 2 && all; p++) for (int r = 0; r < 5; r++) if (owner_of(p, r) > 0) { auto it = g_rx.find(p * 5 + r); if (it == g_rx.end() || !it->second.done) { all = false; break; } }
        if (all) {
            uint8_t* t = table();
            for (int p = 0; p < 2; p++) for (int r = 0; r < 5; r++) if (owner_of(p, r) > 0)
                std::memcpy(t + kRowOff + kPartySz * static_cast<uint32_t>(p) + kRowSz * static_cast<uint32_t>(r), g_rx[p * 5 + r].d.data(), kRowSz);
            g_x.blk.assign(t, t + kTableSz); g_x.crc = crc32(t, kTableSz);
            std::fprintf(stderr, "[OWNSESSION] host: every guest row is in (frame %u), party table crc %08X goes to everyone\n", g_x.frames, g_x.crc);
        }
    }
    bool finished = false;
    if (me == 0 && !g_x.blk.empty()) {
        uint8_t macs[16][6]; const int k = std::min(16, psp_adhoc_group_macs(macs, nullptr, 16)); int have = 0;
        for (int i = 0; i < k; i++) { Mac m; std::memcpy(m.data(), macs[i], 6); if (g_x.acked.count(m)) have++; else if ((g_x.frames % 10) == 1 && g_x.sends < 600) { send_table(macs[i]); g_x.sends++; } }
        finished = have >= k;
    } else if (me != 0 && g_x.rx_done) {
        uint8_t* t = table(); std::memcpy(t, g_x.rx.data(), kTableSz); finished = true;
    }
    if (!finished) {
        if ((g_x.frames % 300) == 0) std::fprintf(stderr, "[OWNSESSION] still waiting (frame %u): member %d, %zu row(s) received, table %s\n", g_x.frames, me, g_rx.size(), me == 0 ? (g_x.blk.empty() ? "not built" : "sent, not all acknowledged") : (g_x.got ? "partly in" : "not in"));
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
// Retail: FUN_08907300(root, seconds) starts it (magic 0x12345, timer +0x168C, guests send the magic to the host over PTP channel 2, the host answers
// with a 64-byte table), FUN_08908628 ticks it; all ready -> owner +0x34, else event 4; timer out -> event 3; every end sets state 6.
// Ours: every machine at the barrier sends 'RY' to every peer every 5 frames; 'RY' is answered with 'RA'; a peer that sent either is ready. Done when
// every peer is. A machine keeps answering for 2 s after it is through (the net tick FUN_08907F14), so a peer that missed its 'RY' still gets an 'RA'.
namespace {
struct Barrier { bool on = false; uint32_t root = 0, frames = 0, n = 0; std::set<Mac> ready; int64_t linger_until = 0; };
Barrier g_b;
int64_t now_ms() { return static_cast<int64_t>(std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now().time_since_epoch()).count()); }
}
static bool barrier_own(uint32_t root) { static const bool old = std::getenv("PSPRECOMP_TAGTEAM_OWNSESSION_OLD") != nullptr; return !old && g_x.done && g_x.root == root; }
static void barrier_packets() {
    uint8_t src[6], buf[16]; int n;
    while ((n = psp_adhoc_side_recv(CH_OWNBAR, src, buf, sizeof buf)) >= 0) {
        if (n < 2 || buf[0] != 'R' || (buf[1] != 'Y' && buf[1] != 'A')) continue;
        Mac m; std::memcpy(m.data(), src, 6);
        if (g_b.on && g_b.ready.insert(m).second) std::fprintf(stderr, "[OWNSESSION] barrier: %s is ready ('R%c')\n", mac_str(src).c_str(), buf[1]);
        if (buf[1] == 'Y' && (g_b.on || now_ms() < g_b.linger_until)) { const uint8_t a[2] = {'R', 'A'}; psp_adhoc_side_send(src, CH_OWNBAR, a, 2); }
    }
}

// Install (from tagteam_menu.cpp): the record builder hook (spike 0.3) and our state 8.
void dissidia_own_session_install(uint8_t* rdram) {
    g_ram = rdram;
    if (static FuncPtr o8 = psp_dispatch_probe_lookup(0x089080C0u); o8) {
        static bool done = false;
        if (!done) { done = true; psp_dispatch_register(0x089080C0u, [](uint8_t* rd, recomp_context* ctx) {
            const uint32_t root = static_cast<uint32_t>(ctx->r[4]);
            if (!ownx_tick(rd, ctx, root)) { if (g_x.root == root) g_x = Xchg{}; o8(rd, ctx); }
        }); }
    } else std::fprintf(stderr, "[OWNSESSION] FUN_089080C0 not found: retail's setup exchange stays\n");
    // Retail starts every setup exchange with FUN_089072DC(root, seconds) (state 8): a new one begins here, also for the next match on the same net object
    // (round 2 of a room used to find the first match's exchange "done" and never finish state 8: white screen at the second Enter Battle).
    if (static FuncPtr o72 = psp_dispatch_probe_lookup(0x089072DCu); o72) {
        static bool done = false;
        if (!done) { done = true; psp_dispatch_register(0x089072DCu, [](uint8_t* rd, recomp_context* ctx) {
            o72(rd, ctx);
            static const bool old = std::getenv("PSPRECOMP_TAGTEAM_OWNSESSION_RESET_OLD") != nullptr;
            if (!old && g_x.on) { std::fprintf(stderr, "[OWNSESSION] retail starts a new setup exchange: ours starts over\n"); g_x = Xchg{}; }
        }); }
    }
    static FuncPtr ob0 = psp_dispatch_probe_lookup(0x08907300u), ob1 = psp_dispatch_probe_lookup(0x08908628u), otk = psp_dispatch_probe_lookup(0x08907F14u), olive = psp_dispatch_probe_lookup(0x08907C0Cu);
    if (ob0 && ob1 && otk && olive) {
        static bool done = false;
        if (!done) { done = true;
            psp_dispatch_register(0x08907300u, [](uint8_t* rd, recomp_context* ctx) {   // barrier start
                g_ram = rd; const uint32_t root = static_cast<uint32_t>(ctx->r[4]);
                if (!barrier_own(root)) { ob0(rd, ctx); return; }
                float k; std::memcpy(&k, g_ram + (0x089C9F54u & 0x07FFFFFFu), 4); const float t = static_cast<float>(static_cast<int32_t>(ctx->r[5])) * k;
                w32(root + 0x1690, 0x12345u); std::memcpy(g_ram + ((root + 0x168C) & 0x07FFFFFFu), &t, 4); std::memset(g_ram + ((root + 0x1694) & 0x07FFFFFFu), 0, 0x40);
                w32(root + 0x16D4, 0); w32(root + 0x1658, 9);
                const uint32_t n = g_b.n + 1; g_b = Barrier{}; g_b.on = true; g_b.root = root; g_b.n = n;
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
                float t; std::memcpy(&t, g_ram + ((root + 0x168C) & 0x07FFFFFFu), 4);
                if (t > 0.0f) {
                    float d; std::memcpy(&d, g_ram + ((r32(0x089D69E0u) + 0x18) & 0x07FFFFFFu), 4); t -= d; std::memcpy(g_ram + ((root + 0x168C) & 0x07FFFFFFu), &t, 4);
                    if (t <= 0.0f) { g_b.on = false; owner_call(rd, ctx, root, 0x1C, 3); w32(root + 0x1658, 6); std::fprintf(stderr, "[OWNSESSION] ready barrier %u timed out: %d of %d peer(s) ready\n", g_b.n, have, k); return; }
                }
                if ((g_b.frames % 300) == 0) std::fprintf(stderr, "[OWNSESSION] ready barrier %u still waiting (frame %u): %d of %d peer(s) ready\n", g_b.n, g_b.frames, have, k);
            });
            psp_dispatch_register(0x08907F14u, [](uint8_t* rd, recomp_context* ctx) {   // the net tick: answer late 'RY's after our barrier
                otk(rd, ctx); g_ram = rd;
                if (!g_b.on && g_b.linger_until && now_ms() < g_b.linger_until) barrier_packets();
            });
        }
    } else std::fprintf(stderr, "[OWNSESSION] barrier functions not found: retail's ready barrier stays\n");
    if (!std::getenv("PSPRECOMP_TEST_OWNREC")) return;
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
