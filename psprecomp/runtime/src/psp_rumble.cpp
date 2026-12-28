// Controller vibration: see include/psp_rumble.h.
#include "psp_rumble.h"
#include "psp_env_hot.h"
#include "psp_settings.h"

#include <SDL.h>
#ifdef __ANDROID__
#include <SDL_system.h>
#include <jni.h>
#endif

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <mutex>
#include <string>
#include <vector>

// psp_event_loop.cpp: the controller to vibrate (nullptr: none), and whether the device's own vibrator may stand in.
SDL_GameController* psp_rumble_p1_pad(bool* device);

namespace {
std::atomic<int> g_level{2};
std::atomic<bool> g_stop{false}, g_focus{true};
SDL_JoystickID g_on_pad = -1;                           // the controller that got the last step
std::mutex g_m;
struct Req { std::vector<PspRumbleStep> steps; float prio = 0; bool fresh = false; } g_req;
// the pattern playing (event loop thread only)
std::vector<PspRumbleStep> g_play; size_t g_step = 0; std::chrono::steady_clock::time_point g_step_end{};
std::chrono::steady_clock::time_point g_busy_until{};
float g_busy_prio = 0;
bool g_log = false;
SDL_Haptic* g_haptic = nullptr;
bool g_haptic_tried = false;
bool g_device_ran = false;                              // the pattern used the device's vibrator
std::chrono::steady_clock::time_point g_still_at{};     // when to stop it once more

float scale() { const int v = g_level.load(); return v <= 0 ? 0.f : v == 1 ? 0.45f : v == 2 ? 0.75f : 1.f; }

#ifdef __ANDROID__
// The device's own vibrator (an SDL haptic device on Android). SDL's haptic JNI calls do not check for Java exceptions:
// one thrown by the vibrator service stays pending and the next JNI call aborts the app. Clear it here and stop using
// the device vibrator for the session.
bool clear_java_exception(const char* what) {
    JNIEnv* env = static_cast<JNIEnv*>(SDL_AndroidGetJNIEnv());
    if (!env || !env->ExceptionCheck()) return true;
    env->ExceptionDescribe();
    env->ExceptionClear();
    std::fprintf(stderr, "[RUMBLE] device vibrator threw on %s: turned off for this session\n", what);
    SDL_HapticClose(g_haptic); g_haptic = nullptr;
    return false;
}

bool device_vibrate(float strength, int ms) {
    if (ENV_HOT("PSPRECOMP_NO_DEVICE_RUMBLE")) g_haptic_tried = true;
    if (!g_haptic_tried) {
        g_haptic_tried = true;
        if (SDL_InitSubSystem(SDL_INIT_HAPTIC) == 0 && SDL_NumHaptics() > 0) {
            g_haptic = SDL_HapticOpen(0);
            if (g_haptic && SDL_HapticRumbleInit(g_haptic) != 0) { SDL_HapticClose(g_haptic); g_haptic = nullptr; }
        }
        std::fprintf(stderr, "[RUMBLE] device vibrator %s\n", g_haptic ? "found" : "not available");
    }
    if (!g_haptic) return false;
    const bool ok = SDL_HapticRumblePlay(g_haptic, std::clamp(strength, 0.f, 1.f), static_cast<Uint32>(std::max(ms, 30))) == 0;
    return clear_java_exception("play") && ok;
}

void device_stop() {
    if (!g_haptic) return;
    SDL_HapticRumbleStop(g_haptic);
    clear_java_exception("stop");
}
#else
bool device_vibrate(float, int) { return false; }
void device_stop() {}
#endif
}  // namespace

int psp_rumble_level() { return g_level.load(); }
void psp_rumble_set_level(int v) { g_level = std::clamp(v, 0, 3); }

void psp_rumble_pattern(const PspRumbleStep* steps, int n, float priority) {
    static const bool init = [] { const char* e = ENV_HOT("PSPRECOMP_RUMBLE_LOG"); g_log = e && *e && *e != '0';
        if (const char* l = ENV_HOT("PSPRECOMP_RUMBLE")) psp_rumble_set_level(std::atoi(l)); return true; }();
    (void)init;
    if (g_level.load() <= 0 || n <= 0 || !steps) return;
    std::lock_guard<std::mutex> lk(g_m);
    if (std::chrono::steady_clock::now() < g_busy_until && priority < g_busy_prio) return;
    if (g_req.fresh && priority < g_req.prio) return;
    g_req.steps.clear();
    int total = 0;
    for (int i = 0; i < n && i < 8; i++) { PspRumbleStep st{std::clamp(steps[i].low, 0.f, 1.f), std::clamp(steps[i].high, 0.f, 1.f), std::clamp(steps[i].ms, 1, 2000)}; total += st.ms; g_req.steps.push_back(st); }
    g_req.prio = priority; g_req.fresh = true;
    g_busy_until = std::chrono::steady_clock::now() + std::chrono::milliseconds(total);
    g_busy_prio = priority;
}

// Per-event strength (psp_rumble.h).
namespace {
struct Ev { std::string key, label, help; int pct = 100; };
std::mutex& ev_m() { static std::mutex m; return m; }
std::vector<Ev>& evs() {
    static std::vector<Ev> v;
    static bool init = false;
    if (!init) {   // test aid: PSPRECOMP_RUMBLE_EVENTS="key=pct,..."
        init = true;
        if (const char* e = ENV_HOT("PSPRECOMP_RUMBLE_EVENTS")) {
            std::string all(e);
            size_t i = 0;
            while (i < all.size()) {
                size_t j = all.find(',', i); if (j == std::string::npos) j = all.size();
                const std::string kv = all.substr(i, j - i);
                const size_t q = kv.find('=');
                if (q != std::string::npos) { Ev ev; ev.key = kv.substr(0, q); ev.pct = std::clamp(std::atoi(kv.c_str() + q + 1), 0, 200); v.push_back(ev); }
                i = j + 1;
            }
        }
    }
    return v;
}
int ev_find(const char* key) { auto& v = evs(); for (size_t i = 0; i < v.size(); i++) if (v[i].key == key) return int(i); return -1; }
// The listed events are the labelled ones; a strength loaded before the game registered its event sits unlabelled until then.
int ev_index(int id) { auto& v = evs(); int n = 0; for (size_t i = 0; i < v.size(); i++) if (!v[i].label.empty() && n++ == id) return int(i); return -1; }
}  // namespace

int psp_rumble_event(const char* key, const char* label, const char* help) {
    std::lock_guard<std::mutex> lk(ev_m());
    auto& v = evs();
    int i = ev_find(key);
    if (i < 0) { v.push_back(Ev{key, "", "", 100}); i = int(v.size()) - 1; }
    if (v[size_t(i)].label.empty()) {   // keep register order for the listing: move it behind the labelled ones
        Ev e = v[size_t(i)]; e.label = label ? label : key; e.help = help ? help : "";
        v.erase(v.begin() + i);
        size_t at = 0; while (at < v.size() && !v[at].label.empty()) at++;
        v.insert(v.begin() + long(at), e);
        i = int(at);
    }
    return i;   // labelled events sit first in register order, so the index is the id
}
int psp_rumble_event_count() { std::lock_guard<std::mutex> lk(ev_m()); int n = 0; for (auto& e : evs()) n += !e.label.empty(); return n; }
const char* psp_rumble_event_key(int id) { std::lock_guard<std::mutex> lk(ev_m()); const int i = ev_index(id); return i < 0 ? "" : evs()[size_t(i)].key.c_str(); }
const char* psp_rumble_event_label(int id) { std::lock_guard<std::mutex> lk(ev_m()); const int i = ev_index(id); return i < 0 ? "" : evs()[size_t(i)].label.c_str(); }
const char* psp_rumble_event_help(int id) { std::lock_guard<std::mutex> lk(ev_m()); const int i = ev_index(id); return i < 0 ? "" : evs()[size_t(i)].help.c_str(); }
int psp_rumble_event_pct(int id) { std::lock_guard<std::mutex> lk(ev_m()); const int i = ev_index(id); return i < 0 ? 100 : evs()[size_t(i)].pct; }
void psp_rumble_set_event_pct(int id, int pct) { std::lock_guard<std::mutex> lk(ev_m()); const int i = ev_index(id); if (i >= 0) evs()[size_t(i)].pct = std::clamp(pct, 0, 200); }
void psp_rumble_set_event_pct_key(const char* key, int pct) {
    std::lock_guard<std::mutex> lk(ev_m());
    static const bool test = ENV_HOT("PSPRECOMP_RUMBLE_EVENTS") != nullptr;   // the test aid wins over saved settings
    int i = ev_find(key);
    if (i >= 0 && test) return;
    if (i < 0) { evs().push_back(Ev{key, "", "", 100}); i = int(evs().size()) - 1; }
    evs()[size_t(i)].pct = std::clamp(pct, 0, 200);
}
void psp_rumble_event_pattern(int id, const PspRumbleStep* steps, int n, float priority) {
    const float k = static_cast<float>(psp_rumble_event_pct(id)) / 100.f;
    if (k <= 0.f || n <= 0 || !steps) return;   // 0 %: this event never vibrates (and never cuts another short)
    PspRumbleStep sc[8];
    n = std::min(n, 8);
    for (int i = 0; i < n; i++) sc[i] = PspRumbleStep{std::min(1.f, steps[i].low * k), std::min(1.f, steps[i].high * k), steps[i].ms};
    psp_rumble_pattern(sc, n, priority);
}

void psp_rumble(float low, float high, int ms) { const PspRumbleStep st{low, high, ms}; psp_rumble_pattern(&st, 1, std::max(low, high)); }

namespace {
// The motors off: the pad that got the last step (also after another pad took over) and the device.
void silence() {
    if (g_on_pad >= 0) if (SDL_GameController* gc = SDL_GameControllerFromInstanceID(g_on_pad)) SDL_GameControllerRumble(gc, 0, 0, 1);
    g_on_pad = -1;
    if (g_device_ran) { device_stop(); g_device_ran = false; g_still_at = std::chrono::steady_clock::now() + std::chrono::milliseconds(150); }
}
void play_step(const PspRumbleStep& r) {
    const float k = scale();
    if (k <= 0) return;
    bool done = false, device = true;
    SDL_GameController* gc = psp_rumble_p1_pad(&device);
    const SDL_JoystickID id = gc ? SDL_JoystickInstanceID(SDL_GameControllerGetJoystick(gc)) : -1;
    if (g_on_pad >= 0 && g_on_pad != id) silence();
    if (gc) {
        done = SDL_GameControllerRumble(gc, static_cast<Uint16>(std::min(1.f, r.low * k) * 65535.f), static_cast<Uint16>(std::min(1.f, r.high * k) * 65535.f),
                                        static_cast<Uint32>(r.ms + 20)) == 0;   // (+20 ms: no gap before the next step starts)
        if (done) g_on_pad = id;
    }
    if (!done && device) {
        if (r.low <= 0.f && r.high <= 0.f) { device_stop(); done = true; }
        else g_device_ran |= done = device_vibrate(std::max(r.low, r.high) * k, r.ms + 20);
    }
    if (g_log) std::fprintf(stderr, "[RUMBLE] t=%u ms low %.2f high %.2f %d ms x%.2f -> %s\n", static_cast<unsigned>(SDL_GetTicks()), r.low, r.high, r.ms, k, done ? "played" : "no vibration device");
}
}  // namespace

void psp_rumble_stop() {
    static const bool old = [] { const char* e = ENV_HOT("PSPRECOMP_RUMBLE_STOP_OLD"); return e && *e && *e != '0'; }();   // =1: a pattern plays on
    if (old) return;
    std::lock_guard<std::mutex> lk(g_m);
    g_req.fresh = false; g_busy_until = {};
    g_stop = true;
}
void psp_rumble_focus(bool on) {
    static const bool old = ENV_HOT("PSPRECOMP_RUMBLE_STOP_OLD") != nullptr;
    g_focus = on || old;
    if (!on) psp_rumble_stop();
}

void psp_rumble_pump() {
    const auto now = std::chrono::steady_clock::now();
    // The settings menu opening ends what plays (its own taste of a strength comes later and plays).
    static bool menu = false;
    const bool menu_now = psp_settings_menu_open();
    if (menu_now && !menu) psp_rumble_stop();
    menu = menu_now;
    if (g_stop.exchange(false)) { g_play.clear(); silence(); }
    if (!g_focus) { std::lock_guard<std::mutex> lk(g_m); g_req.fresh = false; }
    // Test aid: PSPRECOMP_TEST_RUMBLE=1 plays a pattern with a pause step every 2 s (exercises play + stop on the device vibrator).
    static const bool test = [] { const char* e = ENV_HOT("PSPRECOMP_TEST_RUMBLE"); return e && *e && *e != '0'; }();
    static std::chrono::steady_clock::time_point test_next = now + std::chrono::seconds(5);
    if (test && now >= test_next) {
        test_next = now + std::chrono::seconds(2);
        static const PspRumbleStep pat[] = {{0.8f, 0.8f, 60}, {0.f, 0.f, 40}, {0.3f, 0.3f, 10}, {0.f, 0.f, 30}, {1.f, 1.f, 120}};
        psp_rumble_pattern(pat, 5, 1.f);
    }
    {
        std::lock_guard<std::mutex> lk(g_m);
        if (g_req.fresh) { g_play.swap(g_req.steps); g_req.steps.clear(); g_req.fresh = false; g_step = 0; g_step_end = now; g_still_at = {}; if (g_play.empty()) return; play_step(g_play[0]); g_step_end = now + std::chrono::milliseconds(g_play[0].ms); return; }
    }
    // A Bluetooth pad behind Android's vibrator can lose the stop and hums on until the next vibration; Android sends nothing for a
    // vibrator it takes for idle, so: one hardly felt vibration, which ends with a stop of its own.
    if (g_still_at != std::chrono::steady_clock::time_point{} && now >= g_still_at) { g_still_at = {}; device_vibrate(0.004f, 30); }
    if (g_play.empty() || now < g_step_end) return;
    if (++g_step >= g_play.size()) {   // the pattern is over: make sure the motors stop
        g_play.clear();
        silence();
        return;
    }
    play_step(g_play[g_step]);
    g_step_end = now + std::chrono::milliseconds(g_play[g_step].ms);
}
