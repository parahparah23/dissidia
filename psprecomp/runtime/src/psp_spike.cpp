// Game-thread SPIKE logger: see include/psp_spike.h.
#include "psp_spike.h"
#include <algorithm>
#include <cerrno>
#include <string>
#include <thread>
#include <utility>
#include <vector>
#ifdef PSP_SPIKE_SAMPLER
#include <dlfcn.h>
#include <signal.h>
#include <sys/syscall.h>
#include <time.h>
#include <ucontext.h>
#include <unistd.h>
#endif

extern thread_local uint32_t g_last_func_addr;   // psp_dispatch.cpp (only recorded while function tracing is on)

namespace psp_spike {
namespace {
struct Sample { uintptr_t pc; uint32_t guest; int32_t hle; };
constexpr uint32_t kRing = 512;
Sample g_ring[kRing];
std::atomic<uint32_t> g_head{0};
std::atomic<uint64_t> g_frame_start_ns{0};   // 0 = no frame being watched
std::atomic<bool> g_sampling{false};
uint64_t g_frame_start_tk = 0;
uint64_t g_win_start = 0; int g_win_lines = 0;
[[maybe_unused]] int g_sample_after_ms = 40;
#ifdef PSP_SPIKE_SAMPLER
std::atomic<int> g_game_tid{0};
std::atomic<bool> g_started{false};

void handler(int, siginfo_t*, void* uc_) {
    if (!g_sampling.load(std::memory_order_relaxed)) return;
    const int saved_errno = errno;
    const ucontext_t* uc = (const ucontext_t*)uc_;
    uintptr_t pc = 0;
#if defined(__x86_64__)
    pc = (uintptr_t)uc->uc_mcontext.gregs[REG_RIP];
#elif defined(__aarch64__)
    pc = (uintptr_t)uc->uc_mcontext.pc;
#endif
    const uint32_t i = g_head.fetch_add(1, std::memory_order_relaxed);
    if (i < kRing) g_ring[i] = Sample{pc, g_last_func_addr, g_hle_cur};
    errno = saved_errno;
}
void watchdog(int tid) {
    for (;;) {
        timespec ts{0, 5 * 1000 * 1000};
        nanosleep(&ts, nullptr);
        const uint64_t st = g_frame_start_ns.load(std::memory_order_acquire);
        if (!st) continue;
        if ((mono_ns() - st) / 1000000 < (uint64_t)g_sample_after_ms) continue;
        g_sampling.store(true, std::memory_order_relaxed);
        syscall(SYS_tgkill, (pid_t)getpid(), (pid_t)tid, SIGPROF);
    }
}
std::string pc_name(uintptr_t pc) {
    char b[200];
    Dl_info di;
    if (pc && dladdr((void*)pc, &di) && di.dli_fname) {
        const char* base = std::strrchr(di.dli_fname, '/'); base = base ? base + 1 : di.dli_fname;
        std::snprintf(b, sizeof b, "%s+0x%zx", base, (size_t)(pc - (uintptr_t)di.dli_fbase));
    } else std::snprintf(b, sizeof b, "?0x%zx", (size_t)pc);
    return b;
}
#endif
}  // namespace

#ifdef PSP_SPIKE_SAMPLER
void start_sampler() {
    if (!enabled() || g_started.exchange(true)) return;
    if (const char* e = std::getenv("PSPRECOMP_SPIKE_NOSAMPLE")) if (e[0] == '1') return;
    g_sample_after_ms = std::min(40, std::max(1, limit_ms() / 2));
    struct sigaction sa; std::memset(&sa, 0, sizeof sa);
    sa.sa_sigaction = handler; sa.sa_flags = SA_SIGINFO | SA_RESTART; sigemptyset(&sa.sa_mask);
    sigaction(SIGPROF, &sa, nullptr);
    std::thread(watchdog, (int)syscall(SYS_gettid)).detach();
}
#endif

void frame_begin(uint64_t now_ns) {
    if (!enabled()) return;
#ifdef PSP_SPIKE_SAMPLER
    start_sampler();
#endif
    std::memset(&g_f, 0, sizeof g_f);
    g_head.store(0); g_frame_start_tk = ticks();
    g_frame_start_ns.store(now_ns, std::memory_order_release);
}

void frame_end(uint64_t now_ns, uint64_t frame_ns, const uint64_t waits_ns[4]) {
    if (!enabled()) return;
    g_frame_start_ns.store(0, std::memory_order_release);
    g_sampling.store(false, std::memory_order_relaxed);
    const uint64_t tk_now = ticks();
    if (frame_ns / 1000000 >= (uint64_t)limit_ms()) {
        if (now_ns - g_win_start > 5000000000ull) { g_win_start = now_ns; g_win_lines = 0; }
        if (g_win_lines++ < 20) {
            const double tk_ns = (tk_now > g_frame_start_tk) ? (double)frame_ns / (double)(tk_now - g_frame_start_tk) : 1.0;
            auto ms = [&](uint64_t tk) { return tk * tk_ns / 1e6; };
            const double total = frame_ns / 1e6;
            double waits = 0; for (int i = 0; i < 4; i++) waits += waits_ns[i] / 1e6;
            const double ge = ms(g_f.tk[P_GE]), pres = ms(g_f.tk[P_PRESENT]);
            std::string s;
            char t[256];
            std::snprintf(t, sizeof t, "[SPIKE] %.1fms logic %.1f ge %.1f present %.1f waits %.1f (vblank %.1f post %.1f drawsync %.1f sleep %.1f) | lists %u prims %u draws %u |",
                          total, std::max(0.0, total - waits - ge - pres), ge, pres, waits, waits_ns[0] / 1e6, waits_ns[1] / 1e6, waits_ns[2] / 1e6, waits_ns[3] / 1e6,
                          g_f.lists, g_f.prims, g_f.draws);
            s += t;
            for (int p = P_PRIM; p < P_N; p++) {
                if (!g_f.cnt[p]) continue;
                std::snprintf(t, sizeof t, " %s %.1f/%u", kPhName[p], ms(g_f.tk[p]), g_f.cnt[p]); s += t;
            }
            // top 3 HLE calls by time
            int top[3] = {-1, -1, -1};
            for (int i = 0; i < kHleSlots; i++) {
                if (!g_f.hle_cnt[i]) continue;
                for (int k = 0; k < 3; k++)
                    if (top[k] < 0 || g_f.hle_tk[i] > g_f.hle_tk[top[k]]) { for (int j = 2; j > k; j--) top[j] = top[j - 1]; top[k] = i; break; }
            }
            s += " | hle";
            for (int k = 0; k < 3 && top[k] >= 0; k++) { std::snprintf(t, sizeof t, " %s %.1f/%u", g_hle_name[top[k]] ? g_hle_name[top[k]] : "?", ms(g_f.hle_tk[top[k]]), g_f.hle_cnt[top[k]]); s += t; }
            if (top[0] < 0) s += " -";
            const uint32_t n = std::min(g_head.load(), kRing);
            std::snprintf(t, sizeof t, " | samples %u", n); s += t;
            if (n) {
                std::vector<std::pair<uintptr_t, int>> pcs; std::vector<std::pair<uint32_t, int>> guest; std::vector<std::pair<int, int>> hle;
                auto bump = [](auto& v, auto key) { for (auto& e : v) if (e.first == key) { e.second++; return; } v.emplace_back(key, 1); };
                for (uint32_t i = 0; i < n; i++) { bump(pcs, g_ring[i].pc); if (g_ring[i].guest) bump(guest, g_ring[i].guest); if (g_ring[i].hle >= 0) bump(hle, g_ring[i].hle); }
                auto byc = [](const auto& a, const auto& b) { return a.second > b.second; };
                std::sort(pcs.begin(), pcs.end(), byc); std::sort(guest.begin(), guest.end(), byc); std::sort(hle.begin(), hle.end(), byc);
                s += " pc"; 
#ifdef PSP_SPIKE_SAMPLER
                for (size_t i = 0; i < pcs.size() && i < 8; i++) { std::snprintf(t, sizeof t, " %s:%d", pc_name(pcs[i].first).c_str(), pcs[i].second); s += t; }
#endif
                if (!guest.empty()) { s += " guest"; for (size_t i = 0; i < guest.size() && i < 4; i++) { std::snprintf(t, sizeof t, " %08X:%d", guest[i].first, guest[i].second); s += t; } }
                if (!hle.empty()) { s += " in_hle"; for (size_t i = 0; i < hle.size() && i < 3; i++) { std::snprintf(t, sizeof t, " %s:%d", g_hle_name[hle[i].first] ? g_hle_name[hle[i].first] : "?", hle[i].second); s += t; } }
            }
            std::snprintf(t, sizeof t, " | t %.3f", now_ns / 1e9); s += t;  // monotonic seconds at frame end
            std::fprintf(stderr, "%s\n", s.c_str());
        }
    }
    // next frame
    std::memset(&g_f, 0, sizeof g_f);
    g_head.store(0); g_frame_start_tk = tk_now;
    g_frame_start_ns.store(now_ns, std::memory_order_release);
}
}  // namespace psp_spike
