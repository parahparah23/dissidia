// PSPRECOMP_TTPROF=<s> (debug aid): after <s> seconds it turns the dispatch function trace on, and a sampler thread
// histograms the newest dispatched guest function every ~100 us, printing the top 30 as "[TTPROF]" every 5 s. A hook's
// own C++ time is booked on the last guest function it entered.
#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <map>
#include <thread>
#include <vector>

extern bool g_func_trace_on;   // psp_dispatch.cpp
void psp_set_checkpoint_hook(void (*fn)(uint32_t addr));

static thread_local bool t_game = false; static std::atomic<uint32_t> g_last{0}; static std::atomic<bool> g_on{false};
void dissidia_tagteam_acc_report(int frames);   // tagteam.cpp
void dissidia_ttprof_mark() {
    static bool want = std::getenv("PSPRECOMP_TTPROF") != nullptr; if (!want) return;
    if (g_on.load(std::memory_order_relaxed)) t_game = true;
    static int n = 0; static auto t0 = std::chrono::steady_clock::now(); n++;
    if (std::chrono::steady_clock::now() - t0 > std::chrono::seconds(5)) { t0 = std::chrono::steady_clock::now(); dissidia_tagteam_acc_report(n); n = 0; }
}   // the game thread, once per frame (framerate.cpp)
void dissidia_ttprof_start() {
    {
        if (!std::getenv("PSPRECOMP_TTPROF")) return;
        const double delay = std::atof(std::getenv("PSPRECOMP_TTPROF"));
        std::thread([delay] {
            std::this_thread::sleep_for(std::chrono::milliseconds((long)(delay * 1000))); g_on = true; psp_set_checkpoint_hook([](uint32_t a) { if (t_game) g_last.store(a, std::memory_order_relaxed); }); g_func_trace_on = true;
            std::map<uint32_t, int> h; int tot = 0; auto t0 = std::chrono::steady_clock::now();
            for (;;) {
                std::this_thread::sleep_for(std::chrono::microseconds(100));
                const uint32_t a = g_last.load(std::memory_order_relaxed); if (a) { h[a]++; tot++; }
                if (std::chrono::steady_clock::now() - t0 > std::chrono::seconds(5)) {
                    t0 = std::chrono::steady_clock::now();
                    std::vector<std::pair<int, uint32_t>> v; for (auto& kv : h) v.push_back({kv.second, kv.first });
                    std::sort(v.rbegin(), v.rend());
                    std::fprintf(stderr, "[TTPROF] %d samples:", tot);
                    for (size_t i = 0; i < v.size() && i < 30; i++) std::fprintf(stderr, " %08X=%.1f%%", v[i].second, 100.0 * v[i].first / (tot ? tot : 1));
                    std::fprintf(stderr, "\n"); h.clear(); tot = 0;
                }
            }
        }).detach();
    }
}

// PSPRECOMP_TT_ACOSLOG=1: logs every call of FUN_089A4520 (the guest's acos, which writes the scratch float at actor
// +0x854 that can differ between machines): lock-step frame, ra, input and output float bits. Run on both machines and
// diff the lines.
#include "hle/psp_hle.h"
#include "recomp.h"
extern uint32_t dissidia_netplay_ls_frame();
namespace {
FuncPtr g_acos_orig = nullptr; int g_acos_n = 0; bool g_acos_all = false; uint32_t g_acos_fr = 0, g_acos_calls = 0, g_acos_sig = 0;
void acos_log_hook(uint8_t* rdram, recomp_context* ctx) {
    const uint32_t in = ctx->fi[12], ra = static_cast<uint32_t>(ctx->r[31]);
    g_acos_orig(rdram, ctx);
    const uint32_t fr = dissidia_netplay_ls_frame(), out = static_cast<uint32_t>(ctx->fi[0]);
    if (g_acos_all) { if (g_acos_n++ < 400000) std::fprintf(stderr, "[ACOSLOG] f%u ra %08X in %08X out %08X\n", fr, ra, in, out); return; }
    // default (no env.txt needed): the calls of one lock-step frame in 30 (all of them: frame, caller, input, output bits), 6000 lines at most; diff the two machines' lines (the two callers also run for per-viewer code, so only compare frames after NETSYNC's first mismatch)
    // (frame 0 = not in a linked fight: nothing to compare, and it was most of an offline log)
    if (fr != 0 && fr % 30 == 0 && g_acos_n++ < 6000) std::fprintf(stderr, "[ACOSLOG] f%u ra %08X in %08X out %08X\n", fr, ra, in, out);
}
}  // namespace
void dissidia_acoslog_install() {
    const char* e = std::getenv("PSPRECOMP_TT_ACOSLOG");   // default on (no env.txt on the user's device): every call of one frame in 30; =0 off, =1 every call of every frame
    if (e && e[0] == '0') return;
    g_acos_all = e && e[0] == '1';
    g_acos_orig = psp_dispatch_probe_lookup(0x089A4520u);
    if (g_acos_orig) psp_dispatch_register(0x089A4520u, acos_log_hook); else std::fprintf(stderr, "[ACOSLOG] no function at 089A4520\n");
}
