#include "hle/psp_audio_sink.h"
#include "psp_env_hot.h"
#include "hle/psp_audio_depth.h"
#include "hle/psp_hle_adhoc.h"
#include "hle/psp_hle_io.h"

#include <SDL.h>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <condition_variable>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <mutex>
#include <thread>
#include <vector>

namespace {

using Clock = std::chrono::steady_clock;

constexpr int SINK_RATE = 44100;
// Drop (rather than grow) beyond ~0.5 s of backlog per source.
constexpr size_t MAX_BACKLOG_FRAMES = SINK_RATE / 2;

std::atomic<int> g_channels{2};       // of the open device; changes under g_mtx
std::atomic<int> g_speakers{0};       // the setting

struct Source {
    std::vector<int16_t> fifo;  // interleaved, g_channels wide
    size_t head = 0;            // read offset in int16 units
    // A source only starts draining once `prime` frames are queued (and keeps
    // draining until it runs dry), so a producer that is a little bursty
    // gets one clean re-buffer instead of a stream of micro-dropouts.
    bool primed = false;
    size_t grain = 0;           // frames of the most recent push
    Clock::time_point last_push{};
    // Non-audio-driven pacing timeline (sink disabled, or nothing to queue).
    Clock::time_point deadline{};
    AudioDepth depth;           // (PSPRECOMP_AUDIO_ADAPT)
    // Stats
    uint64_t pushed_frames = 0;
    uint64_t pushes = 0, underruns = 0, short_frames = 0, overruns = 0;
    uint64_t wait_us = 0, waits = 0, wait_timeouts = 0;
    int64_t push_gap_max_us = 0;
    size_t fill_min = SIZE_MAX, fill_max = 0;
    size_t frames_queued() const { return (fifo.size() - head) / size_t(g_channels); }
};

std::atomic<bool> g_mute_unfocused{true};    // settings "mute_unfocused" (default on): silence while the game window has no focus
std::atomic<bool> g_window_focused{true};
std::atomic<int> g_master_vol{100};   // 0..100 percent, applied to the final mix
std::mutex g_mtx;
std::condition_variable g_cv;  // signalled by the SDL callback after consuming
Source g_src[PSP_AUDIO_SRC_COUNT];
struct Shot { std::shared_ptr<const std::vector<int16_t>> pcm; size_t at = 0; float volume = 1.f, fade = 0.f; };   // fade: volume lost per frame
std::vector<Shot> g_shots;     // psp_audio_play; under g_mtx
std::once_flag g_init_once;
std::atomic<SDL_AudioDeviceID> g_dev{0};
std::atomic<bool> g_opened{false};   // init_sink got a device; g_dev can still be 0 later, when a change of the speakers failed
bool g_enabled = true;
FILE* g_dump = nullptr;
uint64_t g_dump_frames = 0, g_dump_nonzero = 0;
// Queue depth (ms) the blocking calls hold the producer at (at least one
// grain). The PSP keeps ~1 grain in flight; the host game loop runs at ~30 fps
// with multi-ms stalls, so keep a little more than that queued.
int g_lat_ms = 64;
bool g_adapt = false;   // each source's own depth instead
constexpr int kLeadMs = 160;   // the depth while a long step of the game is about to come (psp_audio_lead)
std::atomic<Clock::rep> g_lead_until{0};
int g_dev_samples = 1024;
bool g_stats = false;
uint64_t g_cb_count = 0, g_clip_frames = 0, g_cb_late = 0;
int64_t g_cb_gap_max_us = 0;
Clock::time_point g_cb_last{}, g_stat_last{};

void print_stats_locked() {
    std::fprintf(stderr,
                 "[AUDIO] cb=%llu late_cb=%llu cb_gap_max=%.1fms clip=%llu dumped=%.1fs\n",
                 (unsigned long long)g_cb_count, (unsigned long long)g_cb_late,
                 g_cb_gap_max_us / 1000.0, (unsigned long long)g_clip_frames,
                 g_dump_frames / double(SINK_RATE));
    for (int i = 0; i < PSP_AUDIO_SRC_COUNT; i++) {
        Source& s = g_src[i];
        if (!s.pushes) continue;
        std::fprintf(stderr,
                     "[AUDIO]  src%d grain=%zu pushed=%.1fs pushes=%llu underruns=%llu short=%llu overruns=%llu "
                     "fill=%zu..%zu now=%zu push_gap_max=%.1fms wait_avg=%.2fms timeouts=%llu depth=%dms\n",
                     i, s.grain, s.pushed_frames / double(SINK_RATE),
                     (unsigned long long)s.pushes, (unsigned long long)s.underruns,
                     (unsigned long long)s.short_frames, (unsigned long long)s.overruns,
                     s.fill_min == SIZE_MAX ? 0 : s.fill_min, s.fill_max, s.frames_queued(),
                     s.push_gap_max_us / 1000.0,
                     s.waits ? s.wait_us / 1000.0 / s.waits : 0.0,
                     (unsigned long long)s.wait_timeouts, g_adapt ? s.depth.ms() : g_lat_ms);
        s.fill_min = SIZE_MAX; s.fill_max = 0; s.push_gap_max_us = 0;
    }
}

void mix(int16_t* out, int frames) {
    static std::vector<int32_t> acc;
    const size_t w = size_t(g_channels);
    acc.assign(static_cast<size_t>(frames) * w, 0);
    bool shots = false;
    const auto now = Clock::now();
    {
        std::lock_guard<std::mutex> lk(g_mtx);
        for (auto& s : g_src) {
            size_t avail = s.frames_queued();
            if (!s.primed) {
                // Start draining once ~2 grains are queued, or once the
                // producer has gone quiet (play out a short tail).
                bool quiet = now - s.last_push > std::chrono::milliseconds(40);
                if (avail && (avail >= s.grain * 2 || quiet)) s.primed = true;
                else { s.depth.callback(0.0, 0.0, false, false); continue; }
            }
            size_t n = std::min(avail, static_cast<size_t>(frames));
            if (g_stats) { s.fill_min = std::min(s.fill_min, avail); s.fill_max = std::max(s.fill_max, avail); }
            for (size_t i = 0; i < n * w; i++) acc[i] += s.fifo[s.head + i];
            s.head += n * w;
            const bool live = now - s.last_push < std::chrono::milliseconds(100), dry = n < static_cast<size_t>(frames);
            if (dry) {
                // Ran dry. It is an underrun only if the producer is still
                // live (pushed within the last 100 ms), not a sound that ended.
                if (live) {
                    s.underruns++;
                    static int said = 0;
                    if (said < 40) { said++; std::fprintf(stderr, "[AUDIO] src%d ran dry: %.0f ms since its last push\n", static_cast<int>(&s - g_src), std::chrono::duration<double, std::milli>(now - s.last_push).count()); }
                    s.short_frames += static_cast<uint64_t>(frames) - n;
                }
                s.primed = false;
            }
            const int depth = s.depth.ms();
            if (g_adapt && s.depth.callback(frames * 1000.0 / SINK_RATE, s.frames_queued() * 1000.0 / SINK_RATE, live, dry && live))
                std::fprintf(stderr, "[AUDIO] src%d ran dry with a queue of %d ms: now %d ms\n", static_cast<int>(&s - g_src), depth, s.depth.ms());
            if (s.head == s.fifo.size()) { s.fifo.clear(); s.head = 0; }
            else if (s.head > 65536) {
                s.fifo.erase(s.fifo.begin(), s.fifo.begin() + static_cast<long>(s.head));
                s.head = 0;
            }
        }
        shots = !g_shots.empty();
        for (Shot& s : g_shots) {
            for (int i = 0; i < frames && s.at < s.pcm->size() && s.volume > 0.f; i++, s.at++, s.volume -= s.fade) {
                const int32_t v = static_cast<int32_t>((*s.pcm)[s.at] * s.volume);
                acc[size_t(i) * w] += v; acc[size_t(i) * w + 1] += v;
            }
        }
        g_shots.erase(std::remove_if(g_shots.begin(), g_shots.end(), [](const Shot& s) { return s.at >= s.pcm->size() || s.volume <= 0.f; }), g_shots.end());
    }
    bool clipped = false;
    for (size_t i = 0; i < acc.size(); i++) {
        int v = acc[i];
        constexpr float kKnee = 22000.f, kRoom = 32767.f - kKnee;
        if (shots && std::abs(v) > int(kKnee))   // one-shots come on top of a full mix: rounded off instead of cut
            v = int(std::copysign(kKnee + kRoom * std::tanh((std::abs(float(v)) - kKnee) / kRoom), float(v)));
        if (v > 32767) { v = 32767; clipped = true; }
        else if (v < -32768) { v = -32768; clipped = true; }
        out[i] = static_cast<int16_t>(v);
    }
    const int mv = g_master_vol.load(std::memory_order_relaxed);
    if (mv < 100) psp_audio_apply_gain(out, acc.size(), mv);
    if (g_mute_unfocused.load(std::memory_order_relaxed) && !g_window_focused.load(std::memory_order_relaxed))
        std::fill(out, out + acc.size(), int16_t(0));   // (the queues above were still consumed: playback stays in step)
    if (clipped) g_clip_frames++;
}

}  // namespace

void psp_audio_apply_gain(int16_t* s, size_t n, int percent) {
    if (percent >= 100) return;   // bit-exact passthrough
    percent = std::max(percent, 0);
    for (size_t i = 0; i < n; i++) s[i] = static_cast<int16_t>((static_cast<int>(s[i]) * percent) / 100);
}
void psp_audio_set_mute_unfocused(bool on) { g_mute_unfocused.store(on); }
bool psp_audio_mute_unfocused() { return g_mute_unfocused.load(); }
void psp_audio_set_window_focused(bool focused) { g_window_focused.store(focused); }
void psp_audio_set_master_volume(int percent) { g_master_vol.store(std::clamp(percent, 0, 100)); }
int psp_audio_master_volume() { return g_master_vol.load(); }

namespace {

void SDLCALL audio_cb(void*, Uint8* stream, int len) {
    const int w = g_channels;
    int frames = len / (2 * w);
    int16_t* out = reinterpret_cast<int16_t*>(stream);
    const auto t0 = Clock::now();
    mix(out, frames);
    if (g_dump) {
        std::fwrite(out, size_t(2 * w), static_cast<size_t>(frames), g_dump);
        g_dump_frames += static_cast<uint64_t>(frames);
        for (int i = 0; i < frames * w; i++) if (out[i]) { g_dump_nonzero++; }
    }
    g_cb_count++;
    if (g_cb_last.time_since_epoch().count()) {
        int64_t gap = std::chrono::duration_cast<std::chrono::microseconds>(t0 - g_cb_last).count();
        g_cb_gap_max_us = std::max(g_cb_gap_max_us, gap);
        // A callback arriving > 2x its period late is a device/CPU hiccup.
        if (gap > 2LL * frames * 1000000 / SINK_RATE) g_cb_late++;
    }
    g_cb_last = t0;
    g_cv.notify_all();
    if (g_stats && t0 - g_stat_last > std::chrono::seconds(5)) {
        g_stat_last = t0;
        std::lock_guard<std::mutex> lk(g_mtx);
        print_stats_locked();
        g_cb_gap_max_us = 0;
    }
}

bool open_device() {
    SDL_AudioSpec want{}, have{};
    want.freq = SINK_RATE;
    want.format = AUDIO_S16SYS;
    int ch = g_speakers;
    if (ch == 0) {
        char* name = nullptr;
        SDL_AudioSpec dev{};
        ch = SDL_GetDefaultAudioInfo(&name, &dev, 0) == 0 && dev.channels >= 6 ? 6 : 2;
        SDL_free(name);
    }
    {
        std::lock_guard<std::mutex> lk(g_mtx);
        for (Source& s : g_src) { s.fifo.clear(); s.head = 0; s.primed = false; }
        g_channels = ch;
    }
    want.channels = Uint8(ch);
    want.samples = static_cast<Uint16>(g_dev_samples);
    want.callback = audio_cb;
    g_dev = SDL_OpenAudioDevice(nullptr, 0, &want, &have, 0);
    if (!g_dev) return false;
    if (have.freq != SINK_RATE || have.format != AUDIO_S16SYS || have.channels != ch) {
        // Never expect this (allowed_changes = 0 makes SDL convert), but be safe.
        SDL_CloseAudioDevice(g_dev);
        g_dev = 0;
        return false;
    }
    SDL_PauseAudioDevice(g_dev, 0);
    return true;
}

void init_sink() {
    const char* en = ENV_HOT("PSPRECOMP_AUDIO");
    if (en && std::strcmp(en, "0") == 0) { g_enabled = false; return; }
    if (const char* v = ENV_HOT("PSPRECOMP_AUDIO_ADAPT")) g_adapt = v[0] == '1' && !ENV_HOT("PSPRECOMP_AUDIO_LAT_MS");
#if !defined(__ANDROID__)
    if (g_adapt) g_dev_samples = 512;
#endif
    if (const char* v = ENV_HOT("PSPRECOMP_AUDIO_LAT_MS")) g_lat_ms = std::max(0, std::atoi(v));
    if (const char* v = ENV_HOT("PSPRECOMP_AUDIO_DEV_SAMPLES")) g_dev_samples = std::max(128, std::atoi(v));
    if (const char* v = ENV_HOT("PSPRECOMP_AUDIO_STATS")) g_stats = *v && *v != '0';
    if (const char* dump = ENV_HOT("PSPRECOMP_AUDIO_DUMP")) {
        if (*dump) g_dump = std::fopen(dump, "ab");
        if (!g_dump) std::fprintf(stderr, "[AUDIO] cannot open PSPRECOMP_AUDIO_DUMP=%s\n", dump);
    }
    bool ok = SDL_InitSubSystem(SDL_INIT_AUDIO) == 0 && open_device();
    if (!ok && g_channels == 6) { g_speakers = 2; ok = open_device(); }
    if (!ok) {
        std::fprintf(stderr, "[AUDIO] SDL audio unavailable (%s); retrying with the dummy driver\n", SDL_GetError());
        SDL_QuitSubSystem(SDL_INIT_AUDIO);
        SDL_setenv("SDL_AUDIODRIVER", "dummy", 1);
        ok = SDL_InitSubSystem(SDL_INIT_AUDIO) == 0 && open_device();
    }
    if (!ok) {
        std::fprintf(stderr, "[AUDIO] no audio output: %s\n", SDL_GetError());
        g_enabled = false;
        return;
    }
    g_opened = true;
    g_stat_last = Clock::now();
    std::fprintf(stderr, "[AUDIO] sink open: driver=%s%s channels=%d dev_samples=%d lat_ms=%d%s%s\n",
                 SDL_GetCurrentAudioDriver(), g_dump ? " (dumping)" : "", g_channels.load(), g_dev_samples,
                 g_lat_ms, g_adapt ? " (adapts)" : "", g_stats ? " stats=on" : "");
}

// The fixed depth for every source while files are loaded (more than 256 KB within a quarter of a second: every core may
// be busy; music alone reads about 16 KB a second) and while a session is linked. Under g_mtx.
void hold_depths(Clock::time_point now, bool linked) {
    static uint64_t bytes = 0; static Clock::time_point since{};
    const uint64_t b = psp_io_bytes_total(); const bool load = b - bytes > 256u * 1024u;
    if (load || now - since > std::chrono::milliseconds(250)) { bytes = b; since = now; }
    if (load || linked) for (Source& s : g_src) s.depth.hold();
}

}  // namespace

int psp_audio_channels() { return g_channels; }
int psp_audio_speakers() { return g_speakers; }
void psp_audio_set_speakers(int mode) {
    mode = mode == 2 || mode == 6 ? mode : 0;
    if (g_speakers.exchange(mode) == mode || !g_opened) return;   // (not open yet: the first sound opens it with this)
    if (g_dev) SDL_CloseAudioDevice(g_dev);
    g_dev = 0;
    if (!open_device() && g_channels == 6) { g_speakers = 2; open_device(); }
    if (!g_dev) std::fprintf(stderr, "[AUDIO] could not reopen the device: %s\n", SDL_GetError());
    std::fprintf(stderr, "[AUDIO] speakers %d: %d channels\n", mode, g_channels.load());
}

void psp_audio_push(int source, const int16_t* pcm, int frames, int channels, int volL, int volR) {
    if (!pcm || frames <= 0 || source < 0 || source >= PSP_AUDIO_SRC_COUNT) return;
    std::call_once(g_init_once, init_sink);
    if (!g_enabled || !g_dev) return;   // no device after a failed change of the speakers: nothing would take it out again
    volL = std::max(0, std::min(volL, 0x8000));
    volR = std::max(0, std::min(volR, 0x8000));
    const auto now = Clock::now();
    std::lock_guard<std::mutex> lk(g_mtx);
    Source& s = g_src[source];
    s.pushes++;
    if (s.last_push.time_since_epoch().count()) {
        int64_t gap = std::chrono::duration_cast<std::chrono::microseconds>(now - s.last_push).count();
        s.push_gap_max_us = std::max(s.push_gap_max_us, gap);
    }
    s.last_push = now;
    s.grain = static_cast<size_t>(frames);
    s.pushed_frames += static_cast<uint64_t>(frames);
    if (s.frames_queued() + static_cast<size_t>(frames) > MAX_BACKLOG_FRAMES) { s.overruns++; return; }
    size_t base = s.fifo.size();
    const int w = g_channels;
    s.fifo.resize(base + static_cast<size_t>(frames) * size_t(w));
    static const bool chk = ENV_HOT("PSPRECOMP_AUDIOCHK") != nullptr;   // debug: one line per second per source: pushes, peak after volume, last volume (headless has no device)
    struct Chk { uint64_t pushes = 0; int peak = 0, vl = 0, vr = 0; };
    static Chk ck[PSP_AUDIO_SRC_COUNT]; static Clock::time_point ck_t{};
    if (chk) {
        Chk& c = ck[source]; c.pushes++; c.vl = volL; c.vr = volR;
        for (int i = 0; i < frames * channels; i++) c.peak = std::max(c.peak, std::abs((pcm[i] * volL) >> 15));
        if (now - ck_t > std::chrono::seconds(1)) {
            ck_t = now;
            for (int k = 0; k < PSP_AUDIO_SRC_COUNT; k++) if (ck[k].pushes) { std::fprintf(stderr, "[AUDIOCHK] src%d pushes %llu peak %d vol %d/%d\n", k, (unsigned long long)ck[k].pushes, ck[k].peak, ck[k].vl, ck[k].vr); ck[k] = Chk(); }
        }
    }
    for (int i = 0; i < frames; i++) {
        int l, r;
        if (channels == 1) { l = r = pcm[i]; }
        else { l = pcm[i * channels]; r = pcm[i * channels + 1]; }
        int16_t* o = &s.fifo[base + size_t(i) * size_t(w)];
        o[0] = static_cast<int16_t>((l * volL) >> 15);
        o[1] = static_cast<int16_t>((r * volR) >> 15);
        for (int c = 2; c < w; c++)   // (a stereo grain on 5.1 speakers: the front pair)
            o[c] = channels == w ? static_cast<int16_t>((pcm[i * channels + c] * (c == 4 ? volL : c == 5 ? volR : (volL + volR) / 2)) >> 15) : int16_t(0);
    }
}

void psp_audio_play(std::shared_ptr<const std::vector<int16_t>> pcm, float volume) {
    if (!pcm || pcm->empty() || !(volume > 0.f)) return;
    std::call_once(g_init_once, init_sink);
    if (!g_enabled || !g_dev) return;
    std::lock_guard<std::mutex> lk(g_mtx);
    if (g_shots.size() < 32) g_shots.push_back({std::move(pcm), 0, volume, 0.f});
}
void psp_audio_play_stop() {
    std::lock_guard<std::mutex> lk(g_mtx);
    for (Shot& s : g_shots) s.fade = std::max(s.fade, s.volume / (0.15f * SINK_RATE));
}

// Pace the caller: preferably hold it until the sink has drained `source` to at most g_lat_ms of audio (or the source's
// own depth), so it can neither starve nor overrun the ring. Fallback (sink off, or nothing queued): sleep to an absolute
// per-source timeline, which absorbs the caller's own compute time.
void psp_audio_pace(int source, int frames, bool queued) {
    if (frames <= 0 || source < 0 || source >= PSP_AUDIO_SRC_COUNT) return;
    std::call_once(g_init_once, init_sink);
    const auto period = std::chrono::microseconds(int64_t(frames) * 1000000 / SINK_RATE);
    Source& s = g_src[source];
    if (g_enabled && g_dev && queued) {
        const bool linked = g_adapt && psp_adhoc_connected();
        const auto t0 = Clock::now();
        std::unique_lock<std::mutex> lk(g_mtx);
        if (g_adapt) hold_depths(t0, linked);
        const int depth = std::max(g_adapt ? s.depth.ms() : g_lat_ms, t0.time_since_epoch().count() < g_lead_until.load(std::memory_order_relaxed) ? kLeadMs : 0);
        const size_t target = std::max(static_cast<size_t>(frames),
                                       static_cast<size_t>(depth) * SINK_RATE / 1000);
        bool ok = g_cv.wait_for(lk, period * 4 + std::chrono::milliseconds(depth),
                                [&] { return s.frames_queued() <= target; });
        s.waits++;
        s.wait_us += static_cast<uint64_t>(
            std::chrono::duration_cast<std::chrono::microseconds>(Clock::now() - t0).count());
        if (!ok) s.wait_timeouts++;
        return;
    }
    std::unique_lock<std::mutex> lk(g_mtx);
    auto now = Clock::now();
    if (s.deadline < now - std::chrono::milliseconds(100)) s.deadline = now;  // resync after a long gap
    s.deadline += period;
    auto dl = s.deadline;
    lk.unlock();
    std::this_thread::sleep_until(dl);
}

void psp_audio_lead() { g_lead_until.store((Clock::now() + std::chrono::milliseconds(200)).time_since_epoch().count(), std::memory_order_relaxed); }

size_t psp_audio_queued_frames(int source) {
    if (source < 0 || source >= PSP_AUDIO_SRC_COUNT) return 0;
    std::lock_guard<std::mutex> lk(g_mtx);
    return g_src[source].frames_queued();
}
