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
#include <array>
#include <string>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <map>
#include <set>
#include <vector>

namespace {
constexpr uint16_t CH_OWNREC = 6;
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

// Install (from tagteam_menu.cpp): the record builder hook.
void dissidia_own_session_install(uint8_t* rdram) {
    g_ram = rdram;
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
