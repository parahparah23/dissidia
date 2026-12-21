#pragma once
// Always-on, low-overhead performance log: one "[PERF]" line every 5 s (PSPRECOMP_PERF=0 turns it off).
//                present, DrawSync, guest thread sleeps)
//   render thread: GE list time, present time, and inside the Vulkan backend submit / fence wait / acquire / queue
//   present GE frames vs swapchain presents per second, logic rate (30 Hz logic state), fps cap, present mode host: CPU
//   clock (avg / min / max over cores), GPU clock + busy + temperatures, battery power (sysfs, Linux only) Cost: a few
//   clock reads per frame and ~30 tiny sysfs reads per 5 s.
#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <mutex>
#include <string>
#include <thread>
#include <vector>
#include "psp_spike.h"

void vfpu_ab_frame(double logic_ms);  // psp_vfpu_ops.cpp

namespace psp_perfline {

inline const bool enabled = [] { const char* e = std::getenv("PSPRECOMP_PERF"); return !(e && e[0] == '0'); }();

inline uint64_t now_ns() {
    return (uint64_t)std::chrono::duration_cast<std::chrono::nanoseconds>(std::chrono::steady_clock::now().time_since_epoch()).count();
}

// Waits on the game thread (the one that calls sceDisplayWaitVblankStart first)
enum GtWait { GW_VBLANK = 0, GW_POST, GW_DRAWSYNC, GW_SLEEP, GW_N };
// Render thread sections
enum RtSect { RT_LIST = 0, RT_PRESENT, RT_SUBMIT, RT_FENCE, RT_ACQUIRE, RT_QPRESENT, RT_N };

// Set by the game layer / the Vulkan context
inline std::atomic<int> logic_hz{0};      // rate the game logic runs at (framerate.cpp)
inline std::atomic<int> logic30{0};       // 1 while 30 Hz battle logic with interpolated frames is active
inline std::atomic<int> fps_cap{0};       // frame rate target in effect
inline const char* present_mode = "?";    // set once by the Vulkan context

namespace detail {
struct State {
    std::mutex mu;
    std::atomic<std::thread::id> game_tid{};
    std::atomic<bool> have_game{false};
    uint64_t gt_wait_ns[GW_N] = {};      // accumulated for the frame in progress (game thread only)
    uint64_t gt_last_ns = 0;
    std::vector<float> frame_ms, logic_ms;
    double wait_sum_ms[GW_N] = {};
    std::atomic<uint64_t> rt_ns[RT_N] = {};
    std::atomic<uint32_t> rt_calls[RT_N] = {};
    std::atomic<uint32_t> ge_frames{0}, presents{0};
    uint64_t last_report_ns = 0;
    State() { frame_ms.reserve(1024); logic_ms.reserve(1024); }
};
inline State& st() { static State s; return s; }
inline thread_local int tl_is_game = -1;   // -1 unknown, 0 no, 1 yes
inline bool is_game() {
    if (tl_is_game < 0) tl_is_game = (st().have_game.load(std::memory_order_acquire) && st().game_tid.load() == std::this_thread::get_id()) ? 1 : 0;
    return tl_is_game == 1;
}
inline double read_num(const char* path, bool* ok = nullptr) {
    FILE* f = std::fopen(path, "r");
    if (!f) { if (ok) *ok = false; return 0; }
    char b[128]; size_t n = std::fread(b, 1, sizeof b - 1, f); b[n] = 0; std::fclose(f);
    if (ok) *ok = n > 0;
    return std::atof(b);
}
inline std::string read_str(const char* path) {
    FILE* f = std::fopen(path, "r");
    if (!f) return "";
    char b[256]; size_t n = std::fread(b, 1, sizeof b - 1, f); b[n] = 0; std::fclose(f);
    while (n && (b[n - 1] == '\n' || b[n - 1] == ' ')) b[--n] = 0;
    return b;
}
inline std::string host_stats() {
    std::string out;
#ifdef __linux__
    char t[192];
    // CPU clocks (kHz -> MHz): average, min and max over the cores
    double sum = 0, mn = 1e12, mx = 0; int n = 0;
    for (int i = 0; i < 64; i++) {
        char p[96]; std::snprintf(p, sizeof p, "/sys/devices/system/cpu/cpu%d/cpufreq/scaling_cur_freq", i);
        bool ok = false; const double v = read_num(p, &ok);
        if (!ok) { if (i >= 16) break; continue; }
        sum += v; mn = std::min(mn, v); mx = std::max(mx, v); n++;
    }
    if (n) { std::snprintf(t, sizeof t, " cpu_mhz=%.0f(min %.0f max %.0f)", sum / n / 1000, mn / 1000, mx / 1000); out += t; }
    { const std::string g = read_str("/sys/devices/system/cpu/cpu0/cpufreq/scaling_governor"), e = read_str("/sys/devices/system/cpu/cpu0/cpufreq/energy_performance_preference");
      if (!g.empty()) { out += " gov=" + g; if (!e.empty()) out += "/" + e; } }
    // GPU (amdgpu): current sclk from pp_dpm_sclk ("1: 1040Mhz *"), busy %, power level, temps, power
    for (int c = 0; c < 4; c++) {
        char base[96]; std::snprintf(base, sizeof base, "/sys/class/drm/card%d/device", c);
        char p[160]; std::snprintf(p, sizeof p, "%s/pp_dpm_sclk", base);
        FILE* f = std::fopen(p, "r");
        if (!f) continue;
        char line[128]; double mhz = -1;
        while (std::fgets(line, sizeof line, f)) if (std::strchr(line, '*')) { const char* col = std::strchr(line, ':'); if (col) mhz = std::atof(col + 1); }
        std::fclose(f);
        std::snprintf(t, sizeof t, " gpu_mhz=%.0f", mhz); out += t;
        std::snprintf(p, sizeof p, "%s/gpu_busy_percent", base);
        bool ok = false; const double busy = read_num(p, &ok);
        if (ok) { std::snprintf(t, sizeof t, " gpu_busy=%.0f%%", busy); out += t; }
        std::snprintf(p, sizeof p, "%s/power_dpm_force_performance_level", base);
        const std::string lvl = read_str(p); if (!lvl.empty()) out += " gpu_level=" + lvl;
        for (int h = 0; h < 12; h++) {
            std::snprintf(p, sizeof p, "%s/hwmon/hwmon%d/temp1_input", base, h);
            bool tok = false; const double tv = read_num(p, &tok);
            if (!tok) continue;
            std::snprintf(t, sizeof t, " gpu_temp=%.0fC", tv / 1000); out += t;
            std::snprintf(p, sizeof p, "%s/hwmon/hwmon%d/temp2_input", base, h);
            bool t2 = false; const double v2 = read_num(p, &t2); if (t2) { std::snprintf(t, sizeof t, "/%.0fC", v2 / 1000); out += t; }
            std::snprintf(p, sizeof p, "%s/hwmon/hwmon%d/power1_average", base, h);
            bool pok = false; double pv = read_num(p, &pok);
            if (!pok) { std::snprintf(p, sizeof p, "%s/hwmon/hwmon%d/power1_input", base, h); pv = read_num(p, &pok); }
            if (pok) { std::snprintf(t, sizeof t, " gpu_w=%.1f", pv / 1e6); out += t; }
            break;
        }
        break;
    }
    // CPU package temperature (k10temp on the Deck's APU)
    for (int h = 0; h < 16; h++) {
        char p[96]; std::snprintf(p, sizeof p, "/sys/class/hwmon/hwmon%d/name", h);
        const std::string nm = read_str(p);
        if (nm == "k10temp" || nm == "coretemp") {
            std::snprintf(p, sizeof p, "/sys/class/hwmon/hwmon%d/temp1_input", h);
            bool ok = false; const double v = read_num(p, &ok);
            if (ok) { std::snprintf(t, sizeof t, " cpu_temp=%.0fC", v / 1000); out += t; }
            break;
        }
    }
    // Battery / charger (Deck: BAT1 or BAT0): level, state, power draw
    for (const char* b : {"BAT1", "BAT0"}) {
        char p[96]; std::snprintf(p, sizeof p, "/sys/class/power_supply/%s/capacity", b);
        bool ok = false; const double cap = read_num(p, &ok);
        if (!ok) continue;
        std::snprintf(p, sizeof p, "/sys/class/power_supply/%s/status", b);
        const std::string state = read_str(p);
        std::snprintf(p, sizeof p, "/sys/class/power_supply/%s/power_now", b);
        bool pk = false; const double pw = read_num(p, &pk);
        std::snprintf(t, sizeof t, " batt=%.0f%%(%s", cap, state.c_str()); out += t;
        if (pk) { std::snprintf(t, sizeof t, " %.1fW", pw / 1e6); out += t; }
        out += ")";
        break;
    }
    // Machine-wide memory and stall pressure (a busy second app, swapping, a sleeping SD card)
    { FILE* f = std::fopen("/proc/meminfo", "r");
      if (f) { char line[128]; double avail = -1;
          while (std::fgets(line, sizeof line, f)) if (!std::strncmp(line, "MemAvailable:", 13)) { avail = std::atof(line + 13); break; }
          std::fclose(f);
          if (avail >= 0) { std::snprintf(t, sizeof t, " mem_avail=%.0fMB", avail / 1024); out += t; } } }
    { const std::string c = read_str("/proc/pressure/cpu"); const size_t k = c.find("avg10=");
      if (k != std::string::npos) { std::snprintf(t, sizeof t, " cpu_psi10=%.1f", std::atof(c.c_str() + k + 6)); out += t; } }
    { const std::string c = read_str("/proc/pressure/io"); const size_t k = c.find("avg10=");
      if (k != std::string::npos) { std::snprintf(t, sizeof t, " io_psi10=%.1f", std::atof(c.c_str() + k + 6)); out += t; } }
#endif
    return out;
}
inline void pct(std::vector<float>& v, float& avg, float& p95, float& mx) {
    avg = p95 = mx = 0;
    if (v.empty()) return;
    double s = 0; for (float x : v) s += x;
    avg = (float)(s / v.size());
    std::sort(v.begin(), v.end());
    p95 = v[std::min(v.size() - 1, (size_t)(v.size() * 95 / 100))];
    mx = v.back();
}
}  // namespace detail

// Scoped timers
struct GtScope {   // a wait on the game thread (no-op on any other thread)
    GtWait w; uint64_t t0;
    explicit GtScope(GtWait wait) : w(wait), t0(0) { if (enabled && detail::is_game()) t0 = now_ns(); }
    ~GtScope() { if (t0) detail::st().gt_wait_ns[w] += now_ns() - t0; }
};
struct RtScope {   // a section on the render thread
    RtSect s; uint64_t t0;
    explicit RtScope(RtSect sect) : s(sect), t0(enabled ? now_ns() : 0) {}
    ~RtScope() { if (t0) { auto& S = detail::st(); S.rt_ns[s].fetch_add(now_ns() - t0, std::memory_order_relaxed); S.rt_calls[s].fetch_add(1, std::memory_order_relaxed); } }
};

// Game-thread frame boundary: call right after sceDisplayWaitVblankStart returns (the vblank sleep is already accounted for).
inline void game_frame_end() {
    if (!enabled) return;
    auto& S = detail::st();
    if (!S.have_game.load(std::memory_order_acquire)) {
        S.game_tid.store(std::this_thread::get_id()); S.have_game.store(true, std::memory_order_release);
        detail::tl_is_game = 1; psp_spike::tl_game = true; S.gt_last_ns = now_ns(); std::memset(S.gt_wait_ns, 0, sizeof S.gt_wait_ns);
        psp_spike::frame_begin(S.gt_last_ns);
        return;
    }
    if (!detail::is_game()) return;
    const uint64_t t = now_ns();
    const double frame = (t - S.gt_last_ns) / 1e6;
    double waits = 0;
    for (int i = 0; i < GW_N; i++) waits += S.gt_wait_ns[i] / 1e6;
    {
        std::lock_guard<std::mutex> lk(S.mu);
        if (S.frame_ms.size() < 4096) {
            S.frame_ms.push_back((float)frame);
            S.logic_ms.push_back((float)std::max(0.0, frame - waits));
        }
        for (int i = 0; i < GW_N; i++) S.wait_sum_ms[i] += S.gt_wait_ns[i] / 1e6;
    }
    vfpu_ab_frame(std::max(0.0, frame - waits));   // PSPRECOMP_VFPU_AB (psp_vfpu_ops.cpp): per-mode game-thread time
    psp_spike::frame_end(t, t - S.gt_last_ns, S.gt_wait_ns);
    std::memset(S.gt_wait_ns, 0, sizeof S.gt_wait_ns);
    S.gt_last_ns = t;
}

inline void count_present() { if (enabled) detail::st().presents.fetch_add(1, std::memory_order_relaxed); }

// Once at startup: settings that matter for performance (all reach the runtime as PSPRECOMP_* environment variables)
inline void log_config() {
    if (!enabled) return;
    static bool done = false; if (done) return; done = true;
    static const char* const keys[] = {"RENDERER", "VK_RT", "VK_RT_REFL", "VK_RT_SOFT", "SSAO", "CONTACT_SHADOWS", "HDR", "HDR_SCENE", "UPSCALE", "RENDER_SCALE", "SCALE",
                                       "FPS", "VSYNC", "VK_PRESENT", "POST_AA", "ANISO", "HD_TEXTURES", "LOGIC30", "INTERP", "GE_SYNC", "FULLSCREEN", "SOFT_FOCUS", "FPS_COUNTER", "ASYNC_PRESENT"};
    std::string s;
    for (const char* k : keys) { char n[64]; std::snprintf(n, sizeof n, "PSPRECOMP_%s", k); if (const char* v = std::getenv(n)) { s += " "; s += k; s += "="; s += v; } }
    std::fprintf(stderr, "[PERF] config:%s (PSPRECOMP_PERF=0 turns the [PERF] lines off)\n", s.c_str());
}

// Render thread, every ge_present_frame: counts the GE frame and writes the [PERF] line when 5 s have passed.
inline void ge_frame_tick() {
    if (!enabled) return;
    auto& S = detail::st();
    S.ge_frames.fetch_add(1, std::memory_order_relaxed);
    const uint64_t t = now_ns();
    if (!S.last_report_ns) { S.last_report_ns = t; return; }
    const double dt = (t - S.last_report_ns) / 1e9;
    if (dt < 5.0) return;
    S.last_report_ns = t;
    std::vector<float> fr, lg; double wsum[GW_N];
    {
        std::lock_guard<std::mutex> lk(S.mu);
        fr.swap(S.frame_ms); lg.swap(S.logic_ms); S.frame_ms.reserve(1024); S.logic_ms.reserve(1024);
        for (int i = 0; i < GW_N; i++) { wsum[i] = S.wait_sum_ms[i]; S.wait_sum_ms[i] = 0; }
    }
    const double nf = fr.empty() ? 1.0 : (double)fr.size();
    const size_t nfr = fr.size();
    float fa, fp, fm, la, lp, lm;
    detail::pct(fr, fa, fp, fm); detail::pct(lg, la, lp, lm);
    const uint32_t ge = S.ge_frames.exchange(0), pr = S.presents.exchange(0);
    double rt[RT_N]; uint32_t rc[RT_N];
    for (int i = 0; i < RT_N; i++) { rt[i] = S.rt_ns[i].exchange(0) / 1e6; rc[i] = S.rt_calls[i].exchange(0); }
    const double gef = ge ? ge : 1;
    std::fprintf(stderr,
        "[PERF] %.1fs game(ms/frame, n=%zu): frame avg %.2f p95 %.2f max %.2f | logic avg %.2f p95 %.2f max %.2f | wait vblank %.2f post %.2f drawsync %.2f sleep %.2f"
        " || render(ms/GE frame): list %.2f present %.2f [submit %.2f x%.1f fence %.2f acquire %.2f qpresent %.2f]"
        " || ge_fps %.1f present_fps %.1f || logic_hz %d logic30 %d cap %d mode %s |%s\n",
        dt, nfr, fa, fp, fm, la, lp, lm, wsum[GW_VBLANK] / nf, wsum[GW_POST] / nf, wsum[GW_DRAWSYNC] / nf, wsum[GW_SLEEP] / nf,
        rt[RT_LIST] / gef, rt[RT_PRESENT] / gef, rt[RT_SUBMIT] / gef, rc[RT_SUBMIT] / gef, rt[RT_FENCE] / gef, rt[RT_ACQUIRE] / gef, rt[RT_QPRESENT] / gef,
        ge / dt, pr / dt, logic_hz.load(), logic30.load(), fps_cap.load(), present_mode, detail::host_stats().c_str());
}

}  // namespace psp_perfline
