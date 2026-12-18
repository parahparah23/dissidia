// games/dissidia/runtime/retail_trace.cpp - the battle's per-frame state, for desync hunting against another emulator (PPSSPP,
// docs/multiplayer.md "PPSSPP compatible mode").
//  * PPSSPP-compatible (retail) mode, always on: a ring of the last kRing delivered battle frames (net frame, battle clock, the raw float
//    words of both fighters' origin: exactly what the game's own check value sums). When the game's own exchange reports that the check
//    words of the two players differ (FUN_0890D664 returns 3: the game ends the match), the log gets "[RETAILSYNC]" lines with the frame, the
//    local check values the game computed (net +0x1C: frame / value pairs) and the ring, and a toast says so. Nothing else changes: the
//    game's function is called unchanged.
//  * PSPRECOMP_RETAIL_TRACE=1: one "[RTRACE] f= clk= p0= p1=" line per frame, taken at the entry of the game's per-frame
//    exchange (the same point a PPSSPP breakpoint logs; tools/ppsspp_trace.py compares the two).
#include <cstdint>
#include "psp_memory.h"
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include "psp_game_module.h"
#include "psp_runtime.h"
#include "hle/psp_hle.h"
#include "hle/psp_hle_adhoc.h"
#include "recomp.h"
#include <string>

std::string dissidia_modinfo_local_text();   // xmod_fingerprint.cpp
std::string dissidia_modinfo_summary();
void dissidia_modinfo_peer_hint(int hint);

namespace {
constexpr uint32_t HANDLER = 0x0890D664u, SESSION = 0x089D8364u, BATTLE_PTR = 0x089D6A10u;
constexpr uint32_t N_CHECKS = 0x1Cu, N_CHECK_COUNT = 0x3Cu, N_FRAME = 0x48u;   // net object fields (comm_battle.cpp)
constexpr int kRing = 64;
constexpr uint32_t kEarlyFrames = 30;           // a check-word failure this early = different game data                       // 6 checks' worth of frames
struct Snap { uint32_t frame, clk, p0[3], p1[3]; };
uint8_t* g_ram = nullptr;
FuncPtr g_orig = nullptr;
bool g_trace = false;
uint32_t g_last = 0xFFFFFFFFu;
Snap g_ring[kRing];
uint32_t g_ring_n = 0;                          // snapshots stored since the battle's first frame
bool g_reported = false;
uint32_t r32(uint32_t a) { uint32_t v; std::memcpy(&v, g_ram + psp_off(a), 4); return v; }
bool user(uint32_t a) { return a >= 0x08000000u && a < 0x0C000000u; }

void record(uint32_t frame) {
    const uint32_t bo = r32(BATTLE_PTR);
    if (!user(bo) || frame == g_last) return;
    const uint32_t f0 = r32(bo + 0x38u), f1 = r32(bo + 0x3Cu);
    if (!user(f0) || !user(f1)) return;
    if (frame < g_last || g_last == 0xFFFFFFFFu) { g_ring_n = 0; g_reported = false; }   // a new battle
    g_last = frame;
    Snap& s = g_ring[g_ring_n++ % kRing];
    s.frame = frame; s.clk = r32(bo + 0x60u);
    for (int i = 0; i < 3; i++) { s.p0[i] = r32(f0 + 0x80u + 4u * i); s.p1[i] = r32(f1 + 0x80u + 4u * i); }
    if (g_trace)
        std::fprintf(stderr, "[RTRACE] f=%u clk=%08X p0=%08X,%08X,%08X p1=%08X,%08X,%08X\n", frame, s.clk, s.p0[0], s.p0[1], s.p0[2], s.p1[0], s.p1[1], s.p1[2]);
    if (g_ring_n == 1 && psp_adhoc_retail_mode())
        std::fprintf(stderr, "[RETAILBATTLE] first battle frame with the game's own exchange (net frame %u)\n", frame);
    if (g_ring_n == 1 && psp_adhoc_retail_mode())
        psp_net_notice("retail_match", 10, "Online: PPSSPP-compatible match (the game's own netcode; gameplay mods are off).");
}

void report(uint32_t net) {
    g_reported = true;
    const uint32_t frame = r32(net + N_FRAME), count = r32(net + N_CHECK_COUNT);
    std::fprintf(stderr, "[RETAILSYNC] the game's own check word differs from the other player's at net frame %u (the match ends)\n", frame);
    for (uint32_t i = 0; i < count && i < 4; i++)
        std::fprintf(stderr, "[RETAILSYNC] local check word: frame %u value %08X\n", r32(net + N_CHECKS + 8 * i), r32(net + N_CHECKS + 8 * i + 4));
    const uint32_t n = g_ring_n < (uint32_t)kRing ? g_ring_n : (uint32_t)kRing;
    for (uint32_t i = 0; i < n; i++) {
        const Snap& s = g_ring[(g_ring_n - n + i) % kRing];
        std::fprintf(stderr, "[RETAILSYNC] f=%u clk=%08X p0=%08X,%08X,%08X p1=%08X,%08X,%08X\n", s.frame, s.clk, s.p0[0], s.p0[1], s.p0[2], s.p1[0], s.p1[1], s.p1[2]);
    }
    // The first check words are exchanged at net frame ~10. Different at the first one or two, on an idle start: the two games do not run the same
    // data (another ISO patch, or a patched disc against a retail one), not arithmetic drift (which needs a few hundred frames of movement).
    if (frame <= kEarlyFrames) {
        const std::string mine = dissidia_modinfo_local_text(), peers = dissidia_modinfo_summary();
        std::fprintf(stderr, "[RETAILSYNC] failed at net frame %u (within the first %u): the other player's game data differs from ours (ours: %s%s%s)\n",
                     frame, kEarlyFrames, mine.c_str(), peers.empty() ? "" : "; others: ", peers.c_str());
        dissidia_modinfo_peer_hint(mine.compare(0, 6, "retail") == 0 ? 2 : 3);   // we run retail: they look modded; we run a patch: they differ (retail or another patch)
        psp_net_notice("retail_desync", 0, "The PPSSPP player's game data differs from yours (yours: %s): check you both use the same ISO patch. The match ends.", mine.c_str());
        return;
    }
    psp_net_notice("retail_desync", 0, "Online: out of sync with the other player at frame %u (the game's check word differs). The match ends.", frame);
}

void trace_hook(uint8_t* rdram, recomp_context* ctx) {
    const uint32_t net = static_cast<uint32_t>(ctx->r[4]);
    const bool retail = psp_adhoc_retail_mode();
    if ((retail || g_trace) && user(net)) record(r32(net + N_FRAME));
    g_orig(rdram, ctx);
    if (retail && !g_reported && static_cast<int32_t>(ctx->r[2]) == 3 && user(net)) report(net);   // 3 = the checksums disagree
}
}  // namespace

void dissidia_retail_trace_install(uint8_t* rdram) {
    const char* e = std::getenv("PSPRECOMP_RETAIL_TRACE");
    g_trace = e && e[0] && e[0] != '0';
    g_ram = rdram;
    g_orig = psp_dispatch_probe_lookup(HANDLER);
    if (!g_orig) { std::fprintf(stderr, "[RTRACE] NOT installed\n"); return; }
    psp_dispatch_register(HANDLER, trace_hook);
    if (g_trace) std::fprintf(stderr, "[RTRACE] per-frame battle trace on\n");
}
