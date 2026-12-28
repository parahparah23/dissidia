// psp_fg.cpp: see psp_fg.h. Per real frame on the render thread: the scene goes to the host, FgPace says which frames to
// show and when, each is the scene (generated or current) with the newest HUD over it, presented through the timed queue.
// The host is started and its context opened on worker threads; until it is ready, and after any failure, real frames are
// presented as without frame generation.
#include "psp_fg.h"
#include "psp_runtime.h"
#include "psp_perfline.h"
#include "psp_render_queue.h"

#ifdef PSPRECOMP_HAVE_FG
#include "../fg_helper/lossless_find.h"
#include "psp_event_loop.h"
#include "psp_fg_host.h"
#include "psp_fg_install.h"
#include "psp_fg_logic.h"
#include "psp_fg_pace.h"
#include "psp_ge_draw.h"
#include "psp_present_sync.h"
#include "psp_settings.h"
#include "vk/vkgl.h"
#include "vk/vkgl_present_queue.h"   // vkgl::present_now_ms
#include <SDL.h>
#include <array>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <memory>
#include <mutex>
#include <thread>
#endif
#include <algorithm>
#include <atomic>

namespace {
std::atomic<FgMode> g_mode{FgMode::Off};
std::atomic<FgEngine> g_engine{FgEngine::Mako};
std::atomic<FgQuality> g_quality{FgQuality::Balanced};
std::atomic<int> g_target{0};
std::atomic<bool> g_unlocked{false};   // Battle Frame Cap "Unlocked": g_target is the refresh rate
bool split_screen() { int n = 0, v = 0; psp_split_get(&n, &v); return n > 1; }
std::atomic<bool> g_allow{false}, g_cut_in{false}, g_in_fight{false};
std::atomic<unsigned> g_rollbacks{0}, g_dll_found{0}, g_picks{0}, g_fights{0};
std::atomic<bool> g_damaged{false};
std::string g_refusal;   // render thread
std::atomic<int> g_real{0}, g_shown{0}, g_generated{0};
std::atomic<bool> g_active{false};
std::atomic<bool> g_real_only{true};   // no generation for now (FgBackoff: measuring Off, or stepped back): no cap either
std::atomic<bool> g_capping{false};   // there is an open host context (destroy_images clears it): a fixed multiple may cap the game
// Frame replay and generation never run at once. Closed (false): replay shows the pictures. Open: replay could not keep up, so
// every picture is drawn from its list and the generator fills in. Where there is no replay, the gate changes nothing.
std::atomic<bool> g_gate{false};
std::atomic<bool> g_stepped{false};   // the generator is out for now (stepped back, or off for the session)
std::atomic<bool> g_test_menu{false};   // test aid: PSPRECOMP_FG_ENGINE_FILE "menu"
std::atomic<bool> g_test_stepback{false};   // test aid: PSPRECOMP_FG_ENGINE_FILE "stepback", as if generation did not pay
std::atomic<double> g_trial_at{-1e9};   // psp_fg_replay_gate: when the replay gate was last comparing
FgPlain g_plain;   // and what it just measured for plain drawing
// Test aid PSPRECOMP_FG_TEST_GATE: 1 = the generator takes over at once and stays, and FgBackoff never switches it off
// (for tests that count pictures); 2 = it stays, FgBackoff as ever (rate tests); N >= 100 = it changes every N ms, no FgBackoff.
int gate_test() { static const int v = [] { const char* e = std::getenv("PSPRECOMP_FG_TEST_GATE"); return e ? std::atoi(e) : 0; }(); return v; }
bool gate_stays() { return gate_test() == 1 || gate_test() == 2; }
bool backoff_allowed() { return gate_test() != 1 && gate_test() < 100; }
#ifdef PSPRECOMP_HAVE_FG
std::mutex g_mutex;
bool g_available = false;
std::string g_why = "Frame generation is not ready yet.";

constexpr int kOut = 3;   // generated frames between two real ones, at most (4x)
// Test aids PSPRECOMP_FG_SIZE=<10..100> (percent of the generator's picture size) and PSPRECOMP_FG_MAX=<1..3> (Fill: generated frames per real one)
int env_int(const char* name, int lo, int hi, int def) { const char* e = std::getenv(name); return e ? std::clamp(std::atoi(e), lo, hi) : def; }
int g_size_pct = env_int("PSPRECOMP_FG_SIZE", 10, 100, 100), g_most = env_int("PSPRECOMP_FG_MAX", 1, kOut, kOut);
void small(int* w, int* h) { if (g_size_pct < 100) { *w = std::max(1, *w * g_size_pct / 100) & ~1; *h = std::max(1, *h * g_size_pct / 100) & ~1; } }
using vkgl::present_now_ms;

// The host process and the worker thread's answer. A thread still busy with an abandoned one keeps it alive and ends it.
struct Session {
    FgHost host;
    std::atomic<int> done{0};   // 0: a worker is busy with it, 1: it succeeded, -1: it failed (err)
    std::string err;
    std::atomic<bool> no_dll{false};   // LSFG without a usable Lossless.dll: not the host's fault, and no use trying again
    FgFail fail = FgFail::NoStart;     // with done == -1
    std::string file;                  // the program's name
};

struct Images {
    int w = 0, h = 0;
    vkgl::SharedImage src[2], out[kOut];
    GLuint src_fbo[2] = {}, read_fbo = 0;       // the shared images are only ever blitted into: they are no colour attachments
    GLuint comp_tex = 0, comp_fbo = 0;          // the scene with the HUD over it, the picture presented
    int cw = 0, ch = 0, hw = 0, hh = 0;         // its size, and that of held[0] and [1]: w x h, or the sharp HUD's
    // Copies for a later collect, the game draws over its own: [0] the HUD, [1] the HUD over white; with a test aid also
    // [2] the previous real scene and [3] this one
    GLuint held[4] = {}, held_fbo[4] = {};
};

enum class Step { None, Starting, Idle, Opening, Ready };

struct State {
    bool on = false, timed = false, off = false;   // off: for the session
    FgEngine engine = FgEngine::Mako;              // the one the host and `off` belong to
    FgNoDll no_dll;
    FgQuality quality = FgQuality::Balanced;       // the one asked for
    FgTune tune;                                   // what the context was opened with
    FgFallback fallback;                           // values that were refused, or killed the host
    bool made = false;                             // the open context has generated a frame
    Step step = Step::None;
    std::shared_ptr<Session> s;
    Images im;
    FgTimeline tl;
    FgPace pace;
    FgHostTime host_time;
    FgWork work;               // the last batch's own GPU work, until seen done (see_backlog)
    FgNeed need;
    FgLosses losses;
    int start_fails = 0;   // in a row
    bool worked = false;   // a context was open: from then on "stopped", not "could not start"
    unsigned picks = 0;
    FgFixed fixed_n;
    FgBackoff backoff;
    FgMode backoff_mode = FgMode::Off;   // the mode `backoff` has judged
    FgJudged judged;                     // and the question it was asked
    unsigned fights = 0;
    bool history = false;    // the last batch sent to the host was history only
    bool late = false;       // a late reply was logged
    bool draining = false;   // one more real frame goes through the queue before presentation is direct again
    double drain_at = 0;
    double due = 0;          // the last real frame's due time
    bool warm = false;       // the first generation after an Open: 2 s for it, and it is not shown
    bool fed = false;        // the host's last source is the previous real frame
    bool behind = false;     // the last real frame wanted pictures while the host still owed some
    double sent_at = 0, restart_at = 0;
    int refused_w = 0, refused_h = 0;
    FgPending pend;
    GLuint pend_fbo = 0;                  // the real frame the pending pictures lead up to
    float pend_t[kOut] = {};
    GeSceneFrame pend_prev, pend_cur;     // with the held copies in place of the game's layers
    GeSceneFrame prev;       // the real frame before, if it was usable
    double last = 0, real_ms = 0, period = 0;
    unsigned rollbacks = 0;
    // the gate: what replay showed (closed), and what a drawn frame cost the GPU (open)
    FgGate gate;
    FgNeed gate_need;
    double replay_wait = 0;   // back to replay: until then nothing is generated while it starts
    bool unasked = false;     // replay shows, so nothing asks for the scene split: the drawn path has to again
    bool base_replay = false;   // the back-off's baseline was measured with frame replay showing (for the log)
    double replay_ms = 0, replay_at = 0;
    int switches = 0;
    const char* why = nullptr;   // why real frames are being presented (logged on a change)
    // the 5 s window of the summary line
    double t0 = 0, delay = 0;
    double wanted = 0;   // generated frames the mode wanted (FgBackoff)
    // generated pictures queued and pictures the presenter skipped, never reset; and where FgBackoff last looked
    int taken = 0, skips = 0, seen_taken = 0, seen_skips = 0;
    int real = 0, shown = 0, generated = 0, dropped = 0, curs = 0, allowed = 0, late_shows = 0, replaced = 0, real_lost = 0;
    uint64_t seen_shown = 0, seen_late = 0, seen_replaced = 0, seen_lost = 0;   // the presenter's counts already taken
} S;

template <class F> void work(std::shared_ptr<Session> s, F f) {
    s->done = 0;
    std::thread([s, f] { s->done = f(*s) ? 1 : -1; }).detach();
}

void destroy_images() {
    g_capping = false;   // every way of ending up without a context comes through here
    Images& im = S.im;
    for (int i = 0; i < 2; i++) { if (im.src_fbo[i]) glDeleteFramebuffers(1, &im.src_fbo[i]); vkgl::destroy_shared_image(&im.src[i]); }
    for (auto& o : im.out) vkgl::destroy_shared_image(&o);
    if (im.read_fbo) glDeleteFramebuffers(1, &im.read_fbo);
    if (im.comp_fbo) { glDeleteFramebuffers(1, &im.comp_fbo); glDeleteTextures(1, &im.comp_tex); }
    for (int i = 0; i < 4; i++) if (im.held_fbo[i]) { glDeleteFramebuffers(1, &im.held_fbo[i]); glDeleteTextures(1, &im.held[i]); }
    S.pend = FgPending{};
    im = Images{};
    vkgl::destroy_timeline();
    S.tl = FgTimeline{};
    S.fed = S.warm = S.history = false;
}

bool make_fbo(GLuint tex, GLuint* fbo) {
    GLint prev = 0;
    glGetIntegerv(GL_DRAW_FRAMEBUFFER_BINDING, &prev);
    glGenFramebuffers(1, fbo);
    glBindFramebuffer(GL_FRAMEBUFFER, *fbo);
    glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, tex, 0);
    const bool ok = glCheckFramebufferStatus(GL_FRAMEBUFFER) == GL_FRAMEBUFFER_COMPLETE;
    glBindFramebuffer(GL_FRAMEBUFFER, (GLuint)prev);
    return ok;
}

// An RGBA8 texture of w x h with a framebuffer of its own.
bool make_picture(int w, int h, GLuint* tex, GLuint* fbo) {
    GLint bound = 0;
    glGetIntegerv(GL_TEXTURE_BINDING_2D, &bound);
    glGenTextures(1, tex);
    glBindTexture(GL_TEXTURE_2D, *tex);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, w, h, 0, GL_RGBA, GL_UNSIGNED_BYTE, nullptr);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
    glBindTexture(GL_TEXTURE_2D, (GLuint)bound);
    return make_fbo(*tex, fbo);
}

// The size the scene and the HUD are put together at: the HUD's when it is sharper than the scene (psp_ge_draw.h).
void comp_size(const GeSceneFrame& f, int* w, int* h) {
    const bool big = f.hud_w > f.w && f.hud_w > S.im.w;
    *w = big ? f.hud_w : S.im.w; *h = big ? f.hud_h : S.im.h;
}
bool fit_picture(int w, int h, int* cw, int* ch, GLuint* tex, GLuint* fbo) {
    if (*cw == w && *ch == h) return true;
    glDeleteFramebuffers(1, fbo); glDeleteTextures(1, tex); *fbo = *tex = 0;
    *cw = w; *ch = h;
    return make_picture(w, h, tex, fbo);
}

// Images of w x h and the timeline, then the context on a worker thread.
bool open_context(int w, int h) {
    Images& im = S.im;
    im.w = w; im.h = h;
    FgHandle timeline = -1;
    bool ok = vkgl::create_timeline(&timeline);
    for (int i = 0; i < 2; i++) ok = ok && vkgl::create_shared_image(w, h, &im.src[i]) && make_fbo(im.src[i].tex, &im.src_fbo[i]);
    for (auto& o : im.out) ok = ok && vkgl::create_shared_image(w, h, &o);
    if (ok) {
        ok = make_picture(w, h, &im.comp_tex, &im.comp_fbo);
        im.cw = im.hw = w; im.ch = im.hh = h;
        for (int i = 0; ok && i < (std::getenv("PSPRECOMP_FG_DUMP_GEN") || std::getenv("PSPRECOMP_FG_TEST_COPY") ? 4 : 2); i++) ok = make_picture(w, h, &im.held[i], &im.held_fbo[i]);
        glGenFramebuffers(1, &im.read_fbo);
    }
    if (!ok) { vkgl::close_handle(timeline); return false; }
    struct { FgHandle src[2], out[kOut], timeline; } h_{};
    for (int i = 0; i < 2; i++) { h_.src[i] = im.src[i].handle; im.src[i].handle = -1; }
    for (int i = 0; i < kOut; i++) { h_.out[i] = im.out[i].handle; im.out[i].handle = -1; }
    h_.timeline = timeline;
    const bool lsfg = S.engine == FgEngine::Lsfg;
    S.tune = S.fallback.pick(lsfg, S.quality, w, h);
    S.made = false;
    work(S.s, [w, h, h_, mako = !lsfg, tune = S.tune](Session& s) {
        if (s.host.open(w, h, h_.src, h_.out, kOut, h_.timeline, &s.err, tune)) return true;
        // MAKO FG's model is read here: a damaged file is not a size that is refused (24 MB are hashed, so on this thread)
        if (mako && !psp_fg_installed(psp_fg_manifest())) s.fail = FgFail::Damaged;
        return false;
    });
    return true;
}

// "shown" is what reached the screen: the presenter's counts while frames are queued (it starts from 0 again after
// timed presentation was off). add = false: only remember where they stand.
void count_presented(bool add) {
    uint64_t shown = 0, late = 0, replaced = 0, lost = 0;
    vkgl::present_counts(&shown, &late, &replaced, &lost);
    if (add) {
        S.shown += int(shown - S.seen_shown); S.late_shows += int(late - S.seen_late);
        S.replaced += int(replaced - S.seen_replaced); S.real_lost += int(lost - S.seen_lost);
        // a lost real frame was not shown either
        S.skips += int(std::max(late - S.seen_late + replaced - S.seen_replaced, lost - S.seen_lost));
    }
    S.seen_shown = shown; S.seen_late = late; S.seen_replaced = replaced; S.seen_lost = lost;
}

// Queued generated frames are forgotten, the game's own are shown (present_drop), and frames are presented directly again.
void stop_output(const char* why) {
    if (S.timed) { vkgl::present_drop(); count_presented(true); vkgl::present_timed(false); S.timed = false; }
    S.pace.reset();
    S.pend = FgPending{};
    S.work = FgWork{};   // its value is of this host's timeline
    S.fed = false;
    S.draining = false;
    g_active = false;
    if (why && why != S.why) std::fprintf(stderr, "[FG] real frames: %s\n", why);
    S.why = why;
}

double fg_target(double hz) {
    const double t = g_target > 0 ? double(g_target) : 60.0;
    return hz > 0 ? std::min(t, hz) : t;
}

// by: the generator takes over because replay is too slow, or gives back for the GPU's sake (FgGate)
void gate_to(bool generate, const char* why, bool by = false) {
    if (g_gate == generate) return;
    const double now = present_now_ms();
    if (generate) S.gate.take_over(now, vkgl::gpu_total_ms(), by);
    else S.gate.close(now, by);
    S.replay_wait = generate ? 0 : now + 1000;
    S.backoff.restart_window();
    S.gate_need.reset();
    S.replay_ms = 0;
    g_gate = generate;
    ge_draw_want_scene(generate, true);
    std::fprintf(stderr, "[FG] gate: %s (%s), switch %d\n", generate ? "generator" : "replay", why, ++S.switches);
}

// Not running, and not about to: LSFG without its dll, a host that failed or died, a size it refused, off for the session.
bool generator_out() { return S.off || S.step == Step::None || (S.step == Step::Idle && S.refused_w); }

// Gate open, a drawn real frame: back to replay when the generator does not help, or when replay would now reach the target.
void gate_watch(double now, double target) {
    if (generator_out()) return gate_to(false, "the generator cannot run");
    if (g_test_stepback.exchange(false)) S.backoff.until = now + S.backoff.pause;
    if (g_fights != S.fights) return;   // a new fight: the last one's retry time and measuring pause decide nothing (present())
    if (S.backoff.until > 0) return gate_to(false, "generation does not help here");
    if (S.backoff.again) {   // staying: a pause would only show the slower replay for a few seconds
        if (!S.gate.stay || S.backoff.base <= 0 || S.backoff.carried) return gate_to(false, "measuring the rate without generation");   // no baseline: the back-off needs this one
        S.backoff.again = false;
    }
    if (ge_draw_take_on_break()) { S.gate.pause(); return; }   // replay is off anyway (a heavy scene)
    if (gate_test() >= 100) { if (!(int64_t(now / gate_test()) & 1)) gate_to(false, "test"); return; }
    if (gate_test()) return;
    double cost = 0;
    if (S.gate.drawn(now, vkgl::gpu_total_ms(), target, &cost)) {
        char why[96];
        std::snprintf(why, sizeof why, "GPU %.1f ms a frame: replay would use %.0f %%", cost, cost * target / 10);
        if (cost <= 0) std::snprintf(why, sizeof why, "one more try with replay");
        gate_to(false, why, cost > 0 || S.gate.stay);   // the one more try of a fight the card limits is not a return for its sake: it may still come back
    }
}

// Another mode, engine or size is another question: what did not help before is tried afresh.
void reset_backoff() {
    ge_draw_want_scene(!S.off);
    S.backoff.reset();
    g_plain.reset();   // (measured with the mode off, say: not this question's)
    g_stepped = false;
    g_real_only = true;
}

void drop_host() {
    stop_output(nullptr);
    // Stops the host (or the busy worker does, when it is done) off the render thread: stopping may wait for a hung host.
    // Its timeline is destroyed below and a new host gets a new one, so nothing is signalled past what it owes.
    std::thread([s = std::move(S.s)] {}).detach();
    destroy_images();
    S.step = Step::None;
    ge_draw_want_scene(!S.off);   // a new context needs the scene's size, also when the old one stepped back
}

const char* engine_name() { return S.engine == FgEngine::Lsfg ? "LSFG" : "MAKO FG"; }

// Off until the player picks a mode again (or another engine): said on screen and on the settings' Result row.
void give_up(FgFail f, const std::string& file) {
    if (S.s) drop_host();
    S.off = true;
    if (f == FgFail::Damaged || f == FgFail::Removed) g_damaged = true;   // the next pick downloads again
    g_refusal = fg_fail_text(engine_name(), f, file);
    std::fprintf(stderr, "[FG] off for this session: %s\n", g_refusal.c_str());
    ge_draw_toast(g_refusal.c_str(), 8000);
}

void host_lost(double now, const std::string& why) {
    std::fprintf(stderr, "[FG] host lost: %s\n", why.c_str());
    const std::string file = S.s->file;
    // A mode's values that kill the host before a frame: Balanced once, and that loss does not count towards giving up
    const bool mode = (S.step == Step::Opening || S.step == Step::Ready) && !S.made &&
                      S.fallback.failed(S.engine == FgEngine::Lsfg, S.tune, S.im.w, S.im.h);
    if (mode) std::fprintf(stderr, "[FG] the host died with this frame gen mode: using Balanced at %dx%d\n", S.im.w, S.im.h);
    drop_host();
    S.restart_at = now + 2000;
    if (!mode && S.losses.add(now)) {
        give_up(S.worked ? FgFail::Stopped : FgFail::NoStart, file);
    }
}

// No context of this size: no retry until it changes; said on screen once, and on the settings' Result row.
void refuse(int w, int h, const std::string& why) {
    S.refused_w = w; S.refused_h = h;
    const bool told = !g_refusal.empty();
    g_refusal = fg_refused_text(w, h);
    std::fprintf(stderr, "[FG] %dx%d refused: %s\n", w, h, why.c_str());
    if (!told) ge_draw_toast(g_refusal.c_str(), 8000);
}

// One step towards a host with a context of w x h (0: size unknown), and the checks on the one there is.
void host_step(double now, int w, int h) {
    if (S.step == Step::Idle || S.step == Step::Ready) {
        if (S.s->host.pending() && S.s->host.collect()) std::fprintf(stderr, "[FG] the late reply came\n");
        if (!S.s->host.pending()) S.late = false;
        if (S.s->host.lost()) return host_lost(now, "it stopped or does not answer");
    }
    if (S.step == Step::Ready && S.tl.owed) {
        if (vkgl::timeline_reached(S.tl.owed, 0)) S.warm = false;
        else if (fg_owed_lost(false, now - S.sent_at)) return host_lost(now, "no generated frame for 2 s");
    }
    switch (S.step) {
    case Step::None: {
        FgGpu gpu{};
        if (S.no_dll.holds(g_mode, g_dll_found) || now < S.restart_at || !vkgl::fg_supported(nullptr) || !vkgl::fg_gpu(&gpu)) return;
        S.s = std::make_shared<Session>();
        S.step = Step::Starting;
        work(S.s, [gpu, engine = S.engine](Session& s) {
            std::string program, model;
            if (engine == FgEngine::Lsfg) {   // our helper beside the game, on the player's dll; looked for on every start
                const Lossless l = psp_find_lossless();
                if (!l.ok) { s.err = l.why; s.no_dll = true; return false; }
                program = psp_fg_lsfg_program();
                model = l.dll;
            } else {
                psp_fg_engine(&program, &model);
                if (!psp_fg_installed()) { s.err = "MAKO FG's files are not installed"; s.fail = FgFail::Damaged; return false; }
            }
            // Test aid PSPRECOMP_FG_TEST_PROGRAM=<file>: run as the host instead (a missing or broken one)
            if (const char* test = std::getenv("PSPRECOMP_FG_TEST_PROGRAM")) program = test;
            const auto path = std::filesystem::u8path(program);
            s.file = program.empty() ? "psprecomp-fg-lsfg" : path.filename().u8string();
            if (!program.empty() && s.host.start(program, model, gpu, &s.err)) return true;
            std::error_code ec;
            s.fail = psp_fg_start_fail(engine == FgEngine::Mako, !program.empty() && std::filesystem::exists(path, ec), s.err);
            return false;
        });
        break;
    }
    case Step::Starting:
        if (S.s->done == 1) { S.step = Step::Idle; S.start_fails = 0; std::fprintf(stderr, "[FG] host started\n"); }
        else if (S.s->done == -1) {
            if (!S.s->no_dll) {
                std::fprintf(stderr, "[FG] start failed: %s\n", S.s->err.c_str());
                FgFail fail = S.s->fail;
                const std::string file = S.s->file;
                drop_host();
                S.restart_at = now + 2000;
                if (fg_start_gives_up(fail, S.start_fails, S.worked)) give_up(fail, file);
                return;
            }
            std::fprintf(stderr, "[FG] %s\n", S.s->err.c_str());
            ge_draw_toast(("Frame Generation: " + S.s->err).c_str(), 5000);
            drop_host();
            S.no_dll.set(g_mode, g_dll_found);
        }
        break;
    case Step::Idle:
        if (!w || (w == S.refused_w && h == S.refused_h)) return;
        if (open_context(w, h)) S.step = Step::Opening;
        else { destroy_images(); refuse(w, h, "the shared images cannot be created"); }
        break;
    case Step::Opening:
        if (S.s->done == 1) {
            S.step = Step::Ready; S.warm = true; S.worked = true; g_capping = true; g_refusal.clear(); S.refused_w = S.refused_h = 0;
            std::fprintf(stderr, "[FG] %dx%d open: flow %.2f, period %u\n", S.im.w, S.im.h, S.tune.flow, S.tune.period);
        }
        else if (S.s->done == -1) {
            if (S.s->fail == FgFail::Damaged) { std::fprintf(stderr, "[FG] open failed: %s\n", S.s->err.c_str()); return give_up(FgFail::Damaged, S.s->file); }
            if (S.s->host.lost()) return host_lost(now, "open failed: " + S.s->err);
            if (S.s->err.find("Lossless.dll") != std::string::npos) { std::fprintf(stderr, "[FG] open failed: %s\n", S.s->err.c_str()); return give_up(FgFail::BadDll, S.s->file); }
            const bool lsfg = S.engine == FgEngine::Lsfg;
            if (S.fallback.failed(lsfg, S.tune, S.im.w, S.im.h))   // the mode is no reason to stop
                std::fprintf(stderr, "[FG] this frame gen mode is not supported at %dx%d (%s): using Balanced\n", S.im.w, S.im.h, S.s->err.c_str());
            else if (S.tune == S.fallback.pick(lsfg, S.quality, S.im.w, S.im.h)) refuse(S.im.w, S.im.h, S.s->err);
            // (else another mode was picked while this one opened: it is tried)
            destroy_images();
            S.step = Step::Idle;
        }
        break;
    case Step::Ready:
        if (const bool size = w && (w != S.im.w || h != S.im.h),
                       mode = S.tune != S.fallback.pick(S.engine == FgEngine::Lsfg, S.quality, S.im.w, S.im.h);
            size || mode) {
            stop_output(size ? "the size changed" : "the frame gen mode changed");
            S.s->host.close_context();
            destroy_images();
            S.step = Step::Idle;
        }
        break;
    }
}

double refresh_hz() {   // while the screen limits what is seen; 0 = no limit
    static double at = 0, hz = 0;
    if (!fg_screen_limited(psp_vsync_wanted() != 0, psp_perfline::present_mode)) return 0;
    const double now = present_now_ms();
    if (now - at > 1000) {
        at = now;
        SDL_DisplayMode dm{};
        SDL_Window* w = psp_get_sdl_window();
        hz = w && SDL_GetCurrentDisplayMode(SDL_GetWindowDisplayIndex(w), &dm) == 0 ? fg_screen_hz(dm.refresh_rate) : 0;
    }
    return hz;
}

void summary(double now) {
    if (now - S.t0 < 5000) return;
    if (S.timed) count_presented(true);
    const double secs = (now - S.t0) / 1000.0;
    g_real = int(S.real / secs + 0.5); g_shown = int(S.shown / secs + 0.5); g_generated = int(S.generated / secs + 0.5);
    if (S.allowed && S.step == Step::Ready && S.t0 > 0)
        std::fprintf(stderr, "[FG] real %d shown %d generated %d (wanted %d, dropped %d, late %d, replaced %d, real frames lost %d, added delay %.1f ms), host %.1f ms (%.1f at most)\n",
                     g_real.load(), g_shown.load(), g_generated.load(), int(std::max(0.0, S.wanted) / secs + 0.5), S.dropped, S.late_shows, S.replaced, S.real_lost, S.curs ? S.delay / S.curs : 0.0, S.host_time.lead(), S.host_time.floor());
    S.t0 = now; S.delay = S.wanted = 0;
    S.real = S.shown = S.generated = S.dropped = S.curs = S.allowed = S.late_shows = S.replaced = S.real_lost = 0;
}

// Test aid PSPRECOMP_FG_DUMP_GEN=<dir>: once <dir>/go exists, every 16th generated frame (24 in all, spread over a few
// seconds) is written with what it was made of: <dir>/gNN_{raw (the host's output), hud (the newest HUD layer), prev,
// white (the HUD over white), next (the real scenes, without HUD), gen (the picture presented, written by show())}.tga. The path prefix for show(), "" when not wanted.
void write_picture(const std::string& path) { ge_draw_write_tga(S.im.comp_fbo, S.im.cw, S.im.ch, path.c_str()); }
std::string dump_sources(unsigned out_tex, const GeSceneFrame& prev, const GeSceneFrame& cur) {
    static const char* dir = std::getenv("PSPRECOMP_FG_DUMP_GEN");
    static int k = 0, seen = 0;
    if (!dir || k >= 24 || !prev.scene_tex || !std::ifstream(std::string(dir) + "/go").good() || seen++ % 16) return "";
    char prefix[600];
    std::snprintf(prefix, sizeof prefix, "%s/g%02d_", dir, k++);
    const struct { const char* name; unsigned scene, hud, white; } pics[] = {
        {"raw", out_tex, 0, 0}, {"hud", cur.hud_tex, 0, 0}, {"white", cur.white_tex, 0, 0}, {"prev", prev.scene_tex, 0, 0}, {"next", cur.scene_tex, 0, 0}};
    for (const auto& p : pics) {
        ge_draw_composite(S.im.comp_fbo, S.im.cw, S.im.ch, p.scene, p.hud, p.white);
        write_picture(std::string(prefix) + p.name + ".tga");
    }
    return prefix;
}

// Test aid PSPRECOMP_FG_TEST_HUDHASH=1 (fg_check hudsame), read back from what really goes out: a hash of the HUD layers
// each picture is composed with, for a generated picture how many pixels of the composed one are not those layers over the
// host's output, and for each input of the host how many pixels are not the scene without HUD.
const bool g_hud_test = std::getenv("PSPRECOMP_FG_TEST_HUDHASH") != nullptr;
std::vector<uint8_t> read_fbo_px(GLuint fbo, int w, int h) {
    std::vector<uint8_t> px(size_t(w) * h * 4);
    GLint bound = 0;
    glGetIntegerv(GL_READ_FRAMEBUFFER_BINDING, &bound);
    glBindFramebuffer(GL_READ_FRAMEBUFFER, fbo);
    glReadPixels(0, 0, w, h, GL_RGBA, GL_UNSIGNED_BYTE, px.data());
    glBindFramebuffer(GL_READ_FRAMEBUFFER, GLuint(bound));
    return px;
}
std::vector<uint8_t> read_tex_px(GLuint tex, int w, int h) {
    GLint bound = 0;
    glGetIntegerv(GL_READ_FRAMEBUFFER_BINDING, &bound);
    glBindFramebuffer(GL_READ_FRAMEBUFFER, S.im.read_fbo);
    glFramebufferTexture2D(GL_READ_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, tex, 0);
    glBindFramebuffer(GL_READ_FRAMEBUFFER, GLuint(bound));
    return read_fbo_px(S.im.read_fbo, w, h);
}
// pixels whose colour differs by more than 2
int apart(const std::vector<uint8_t>& a, const std::vector<uint8_t>& b) {
    int n = 0;
    for (size_t i = 0; i + 3 < a.size(); i += 4)
        n += std::abs(a[i] - b[i]) > 2 || std::abs(a[i + 1] - b[i + 1]) > 2 || std::abs(a[i + 2] - b[i + 2]) > 2;
    return n;
}
void log_hud_picture(unsigned scene, const GeSceneFrame& f, bool real) {
    const auto hud = read_tex_px(f.hud_tex, f.hud_w, f.hud_h), white = read_tex_px(f.white_tex, f.hud_w, f.hud_h);
    uint64_t h = 1469598103934665603ull;
    for (const auto* px : {&hud, &white}) for (uint8_t b : *px) h = (h ^ b) * 1099511628211ull;
    std::fprintf(stderr, "[FGHUD] real=%d %016llx\n", int(real), (unsigned long long)h);
    if (real || f.w != S.im.cw || f.h != S.im.ch || f.hud_w != f.w) return;   // shortcut: compared only where layers and output are one size
    auto want = read_tex_px(scene, f.w, f.h);
    for (size_t i = 0; i + 3 < want.size(); i += 4)
        for (int c = 0; c < 3; c++)
            want[i + c] = uint8_t(std::min<int>(white[i + c], std::min(255, (want[i + c] * (255 - hud[i + 3]) + 127) / 255 + hud[i + c])));
    std::fprintf(stderr, "[FGHUD] composed %d\n", apart(want, read_fbo_px(S.im.comp_fbo, f.w, f.h)));
}
void log_hud_input(const GeSceneFrame& f, GLuint src_fbo) {
    const auto got = read_fbo_px(src_fbo, S.im.w, S.im.h);
    ge_draw_copy_texture(f.scene_tex, f.w, f.h, S.im.read_fbo, S.im.comp_fbo, S.im.w, S.im.h);
    std::fprintf(stderr, "[FGHUD] input %d\n", apart(got, read_fbo_px(S.im.comp_fbo, S.im.w, S.im.h)));
}

// The camera and the moment of the generated picture at t (0: a, 1: b). gen 0: not known, or two shots.
GeLayerPose pose_between(const GeLayerPose& a, const GeLayerPose& b, float t) {
    static const bool old = [] { const char* e = std::getenv("PSPRECOMP_FG_LAYER_POSE_OLD"); return e && e[0] == '1'; }();
    GeLayerPose p;
    const int32_t d = int32_t(b.gen - a.gen);
    if (old || !a.gen || !b.gen || d < 0 || d > 8) return p;
    for (int i = 0; i < 12; i++) p.view[i] = a.view[i] + (b.view[i] - a.view[i]) * t;
    for (int i = 0; i < 16; i++) p.proj[i] = a.proj[i] + (b.proj[i] - a.proj[i]) * t;
    p.gen = b.gen;
    p.at = b.at + (a.at - float(d) - b.at) * (1 - t);
    p.ring = b.ring;
    float far = 0;
    for (int i = 0; i < 3; i++) far += (b.ring_at[i] - a.ring_at[i]) * (b.ring_at[i] - a.ring_at[i]);
    const float k = a.ring && far < 9 ? t : 1;   // (3 m: another target, or a jump)
    for (int i = 0; i < 3; i++) p.ring_at[i] = a.ring_at[i] + (b.ring_at[i] - a.ring_at[i]) * k;
    return p;
}

// Queues one picture for `due`; a full queue is waited for only until `deadline` (vkgl gives it at least 10 ms).
void show(GLuint fbo, unsigned scene, const GeSceneFrame& hud, double due, double deadline, GLuint glow_fbo, bool real, const std::string& dump = "", const GeLayerPose* pose = nullptr) {
    Images& im = S.im;
    int cw = 0, ch = 0;
    comp_size(hud, &cw, &ch);
    fit_picture(cw, ch, &im.cw, &im.ch, &im.comp_tex, &im.comp_fbo);
    const bool posted = ge_draw_composite(im.comp_fbo, cw, ch, scene, hud.hud_tex, hud.white_tex, hud.w, hud.h);
    if (!dump.empty()) write_picture(dump + "gen.tga");
    if (g_hud_test) log_hud_picture(scene, hud, real);
    vkgl::present_due(due, deadline, real);
    if (real) S.due = due;
    ge_draw_game_layer_drawn_reset();   // a picture that skips the layer must not repeat the last one's counts
    ge_draw_set_layer_pose(pose);
    ge_draw_present_image(fbo, im.comp_fbo, im.comp_tex, cw, ch, glow_fbo, real, posted);
    ge_draw_set_layer_pose(nullptr);
    // Test aid PSPRECOMP_FG_TEST_LAYER=1 (fg_check layer): the game module's layer (team HUD bars) each picture went out with
    static const bool layer = std::getenv("PSPRECOMP_FG_TEST_LAYER") != nullptr;
    if (layer) {
        int mesh = 0;
        uint64_t serial = 0;
        double when = 0;
        const int quads = ge_draw_game_layer_drawn(&mesh, &serial, &when);
        std::fprintf(stderr, "[FGLAYER] real=%d quads=%d mesh=%d serial=%llu due=%.2f when=%.3f\n", int(real), quads, mesh, (unsigned long long)serial, due, when);
    }
}

// The scene into a source image, then handed to the host.
bool feed(const FgTimeline::Batch& b, const GeSceneFrame& f) {
    vkgl::discard_contents(S.im.src[b.src].tex);
    ge_draw_copy_texture(f.scene_tex, f.w, f.h, S.im.read_fbo, S.im.src_fbo[b.src], S.im.w, S.im.h);
    // Test aid PSPRECOMP_FG_TEST_HUDFEED=1: the HUD goes through the engine too. =x0,y0,x1,y1: only that rectangle of the PSP's
    // 480 x 272 screen, rows counted from the bottom (fg_check must fail on both)
    static const char* hudfeed = std::getenv("PSPRECOMP_FG_TEST_HUDFEED");
    if (hudfeed) {
        const int w = S.im.w, h = S.im.h;
        int r[4] = {0, 0, 480, 272};
        if (std::sscanf(hudfeed, "%d,%d,%d,%d", &r[0], &r[1], &r[2], &r[3]) != 4) { r[0] = r[1] = 0; r[2] = 480; r[3] = 272; }
        const int x0 = w * r[0] / 480, x1 = w * r[2] / 480, y0 = h * r[1] / 272, y1 = h * r[3] / 272;
        ge_draw_composite(S.im.comp_fbo, w, h, f.scene_tex, f.hud_tex, f.white_tex);
        glBindFramebuffer(GL_READ_FRAMEBUFFER, S.im.comp_fbo);
        glBindFramebuffer(GL_DRAW_FRAMEBUFFER, S.im.src_fbo[b.src]);
        glBlitFramebuffer(x0, y0, x1, y1, x0, y0, x1, y1, GL_COLOR_BUFFER_BIT, GL_NEAREST);
    }
    if (g_hud_test) log_hud_input(f, S.im.src_fbo[b.src]);
    return vkgl::release_to_host(S.im.src[b.src].tex, b.release);
}

// The GPU may be full: the game's own work for a real frame is then done long after its hand-over, with generation off too.
// How long, for the lead. A look only, never a wait.
void see_backlog() {
    S.work.look(present_now_ms(), [](uint64_t v) { return vkgl::timeline_reached(v, 0); }, [](double ms) { S.host_time.backlog(ms); });
}

// Queues what the host has finished of the pending pictures. Never waits for it.
void collect(double queue_until) {
    if (S.pend.empty()) return;
    S.dropped += fg_collect(S.pend, S.host_time, present_now_ms(), [](uint64_t v) { return vkgl::timeline_reached(v, 0); }, [&](int k) {
        if (!vkgl::acquire_from_host(S.im.out[k].tex, S.pend.b.first_out + k)) return false;
        // Test aid PSPRECOMP_FG_TEST_COPY=1: a copy of the real frame instead of the host's picture (fg_check must fail on it)
        static const bool copy = std::getenv("PSPRECOMP_FG_TEST_COPY") != nullptr;
        const unsigned out = copy ? S.pend_cur.scene_tex : S.im.out[k].tex;
        const std::string dump = dump_sources(out, S.pend_prev, S.pend_cur);
        const GeLayerPose pose = pose_between(S.pend_prev.pose, S.pend_cur.pose, S.pend_t[k]);
        show(S.pend_fbo, out, S.pend_cur, S.pend.due[k], queue_until, S.pend_fbo, false, dump, &pose);
        vkgl::return_to_host(S.im.out[k].tex);   // sampled above: the host writes it in GENERAL
        S.generated++;
        S.made = true;
        S.taken++;
        return true;
    });
}

// Ending timed presentation without losing the queued real frame: `put` queues this picture, due at once, until nothing is
// left. False: present it directly.
template <class Put> bool drain(const char* why, double queue_until, Put put) {
    if (!S.timed || (S.draining && vkgl::present_drained())) return false;
    // A presenter no faster than the game (FIFO only, a stuck compositor) never empties it: after 100 ms add nothing
    // more and wait for what is queued. What is still there after that is dropped, and counted as lost.
    if (S.draining && present_now_ms() - S.drain_at > 100) { vkgl::present_wait_drained(500); return false; }
    if (!S.draining) S.drain_at = present_now_ms();
    put(std::max(present_now_ms(), S.due + 1), queue_until);
    S.draining = true;
    S.pace.reset();
    S.pend = FgPending{};
    S.fed = false;
    S.seen_taken = S.taken; S.seen_skips = S.skips;
    g_active = false;
    return true;
}

// What the player changed since the last frame: engine, pick, quality, mode. For the drawn and the replayed path.
void sync_picks() {
    if (const FgEngine e = g_engine; e != S.engine) {   // another engine: its own host, and a fresh start for it
        S.off = S.no_dll.on = false;   // first: what drop_host and reset_backoff ask of the scene split depends on it
        if (S.on) drop_host();
        reset_backoff();
        S.engine = e;
        S.pace = FgPace{};   // its host's time is measured anew
        S.host_time = FgHostTime{};
        std::fprintf(stderr, "[FG] engine %s\n", e == FgEngine::Lsfg ? "LSFG" : "MAKO FG");
        S.picks = g_picks - 1;                                 // and the same fresh start as a pick
    }
    if (const unsigned picks = g_picks; picks != S.picks) {   // the player picked a mode: try again
        S.picks = picks;
        S.off = S.no_dll.on = false;
        if (S.step == Step::None || S.step == Step::Starting) S.worked = false;   // a host that stays has still run
        reset_backoff();   // and what did not help is tried at once
        g_refusal.clear();
        S.losses = {};
        S.start_fails = 0;
        S.restart_at = 0;
        S.refused_w = S.refused_h = 0;
        S.fallback.clear();
        S.gate.question();
    }
    if (const FgQuality q = g_quality; q != S.quality) {   // host_step closes the context and opens one with the new values
        S.quality = q;
        S.refused_w = S.refused_h = 0;
        S.fallback.clear();
        if (!S.off) g_refusal.clear();
        reset_backoff();
        S.host_time = FgHostTime{};
    }
    if (const FgMode m = g_mode; m != S.backoff_mode) { reset_backoff(); S.host_time.backlog_reset(); S.backoff_mode = m; gate_to(false, "mode picked"); S.gate.question(); }
}

// Another target, window or scale is another question for the back-off.
void judge(double limit, double hz, int pw, int ph) {
    if (const FgJudged judged{limit, hz, double(pw), double(ph), psp_settings_render_scale()}; pw > 0 && judged != S.judged) {
        if (judged.limit != S.judged.limit) S.host_time.backlog_reset();   // another target; the backlog is the GPU's, not the window's
        S.judged = judged;
        reset_backoff();
    }
}

// What the replay gate did since the last frame (after any reset: a new question forgets the measurement).
void gate_news(double now) {
    S.backoff.wait = now - g_trial_at < 500;   // (500: a gate that is no longer asked holds nothing up)
    g_plain.give(S.backoff);
}

// Test aid PSPRECOMP_FG_TEST_CYCLE=<seconds>:<size>/<most>;..: the steps in turn over one fight, so that they are compared on the same one (most 0 = real frames
// only; with PSPRECOMP_FG_TEST_GATE=1 nothing else decides). [FGCYCLE]: rates without a step's first 3 s.
void test_cycle(double now) {
    static const char* const env = std::getenv("PSPRECOMP_FG_TEST_CYCLE");
    if (!env || !g_allow) return;
    static const double secs = std::max(4.0, std::atof(env)) * 1000;
    static std::vector<std::pair<int, int>> steps = [] {
        std::vector<std::pair<int, int>> v;
        for (const char* p = std::strchr(env, ':'); p; p = std::strchr(p + 1, ';')) { int a = 100, b = kOut; if (std::sscanf(p + 1, "%d/%d", &a, &b) == 2) v.push_back({std::clamp(a, 10, 100), std::clamp(b, 0, kOut)}); }
        return v; }();
    if (steps.empty()) return;
    static size_t at = 0; static double from = 0, counted = 0; static int real = 0, taken = 0, skips = 0;
    if (from <= 0 || now - from >= secs) {
        if (from > 0) {
            const double s = (now - counted) / 1000; const auto& q = steps[at++ % steps.size()];
            std::fprintf(stderr, "[FGCYCLE] size %d most %d | real %.1f | shown %.1f | host %.1f ms\n", q.first, q.second, real / s, (real + (S.taken - taken) - (S.skips - skips)) / s, S.host_time.lead());
        }
        g_size_pct = steps[at % steps.size()].first; g_most = steps[at % steps.size()].second; from = now; counted = 0;
    }
    if (counted <= 0) { if (now - from < 3000) return; counted = now; real = 0; taken = S.taken; skips = S.skips; }
    real++;
}

bool present(GLuint fbo) {
    const double now = present_now_ms();
    const double queue_until = now + 100;   // one limit for this frame's waits for a free slot of the present queue
    FgHostBudget host;
    GeSceneFrame cur;
    const bool usable = ge_draw_scene_frame(&cur);
    const double dt = now - S.last;
    S.last = now;
    // an EX Burst or a summon cut-in: its frames are left out, without a restart
    const bool cut_in = !g_allow && g_cut_in;
    if (!cut_in && fg_frame_time(dt, &S.real_ms)) { S.need.reset(); S.backoff.restart_window(); }
    const GeSceneFrame prev = S.prev;
    S.prev = usable ? cur : GeSceneFrame{};
    summary(now);
    S.real++;
    test_cycle(now);
    auto direct = [&](const char* why) { stop_output(why); S.shown++; return false; };

    // vkgl shows frames directly by itself then: stop generating and lift the frame rate cap
    if (!S.off && S.timed && vkgl::present_failed()) { count_presented(false); give_up(FgFail::Queue, ""); }
    // while a mode is picked: generation stops and starts often, and a new swapchain each time would be a hitch
    vkgl::present_keep(!S.off);
    if (S.off) {
        g_stepped = true;
        gate_to(false, "off for this session");
        ge_draw_want_scene(false);   // nothing will use the scene split any more
        return direct("off for this session");
    }
    // split screen: several views in one window, the split and the generator know one: real pictures only
    if (split_screen()) { ge_draw_want_scene(false); S.prev = GeSceneFrame{}; return direct("split screen"); }
    // no picture is generated for nobody, and what happens meanwhile is not judged
    if (vkgl::minimized()) { S.backoff.restart_window(); return direct("window minimised"); }
    const bool allow = g_allow, menu = psp_settings_menu_open() || g_test_menu;
    int w = 0, h = 0, pw = 0, ph = 0;
    ge_draw_picture_size(fbo, &pw, &ph);
    if (usable) {
        // at the chosen render scale: a Dynamic Resolution step must not reopen the generator
        fg_scene_size(cur.full_w, cur.full_h, pw, ph, &w, &h); small(&w, &h);
    }
    host_step(now, w, h);
    g_stepped = generator_out() || S.backoff.until > 0;
    see_backlog();
    if ((!allow && !cut_in) || menu) { S.need.reset(); S.backoff.restart_window(); S.gate.pause(); }   // a pause, a menu or a fight's end
    else if (g_gate) gate_watch(now, fg_target(refresh_hz()));
    // replay is off for now (ge_draw_take_on_break): the gate opens, so that the two do not alternate
    else if (ge_draw_take_on_break() && S.step == Step::Ready && !S.backoff.again && S.backoff.until <= 0) gate_to(true, "frame replay is off for this scene");
    if (!allow) return direct("not in a running fight");
    S.allowed++;
    if (menu) return direct("settings menu");
    if (!g_most) { ge_draw_want_scene(false); return direct("test: real frames only"); }
    if (S.step != Step::Ready || (w && (w != S.im.w || h != S.im.h))) return direct("the host is not ready");
    const FgMode mode = g_mode;
    const double hz = refresh_hz();
    const double target = fg_target(hz);
    const bool nx = mode != FgMode::Fill;
    const double limit = fg_limit(target, nx, g_unlocked, hz);
    judge(limit, hz, pw, ph);
    if (const unsigned f = g_fights; f != S.fights) {
        S.fights = f;
        const double base = S.backoff.base;
        S.backoff.new_fight();
        std::fprintf(stderr, "[FG] new fight\n");
        // with the generator running and nothing else changed it goes on; else the fight starts with replay
        if (g_gate && S.gate.next_fight(now, S.judged)) { S.backoff.base = base; S.backoff.carried = base > 0; }   // no pause to learn the rate without generation again
        else { gate_to(false, "new fight"); S.gate.question(); }
    }
    if (g_gate) S.gate.judged = S.judged;
    if (usable && cur.cut) S.backoff.cut();
    bool retry = false;
    gate_news(now);
    const bool stepped_back = S.backoff.off(now, &retry);
    if (retry) std::fprintf(stderr, "[FG] trying again\n");
    const bool wants = !stepped_back && (nx || (S.real_ms > 0 && S.need.update(1000.0 / S.real_ms, target, now)));
    if (!wants && !stepped_back) S.backoff.fill_idle(S.real_ms, limit);
    const bool real_only = stepped_back || (wants && S.backoff.again);
    if ((real_only || !wants) && !g_gate && !S.timed && dt > 0 && dt < FgBackoff::kLong) {   // presented as with Off
        if (S.backoff.off_frame(dt, limit, !nx)) { S.base_replay = false; std::fprintf(stderr, "[FG] %.0f real fps without generation\n", S.backoff.base); }
        if (stepped_back && S.backoff.until <= 0) std::fprintf(stderr, "[FG] trying again: the scene got heavier\n");
    }
    // a retry while plain drawing shows: replay gets its second first, as after the gate closes (the generator's submits would end its recording)
    if (retry || (stepped_back && S.backoff.until <= 0)) { g_stepped = generator_out(); S.replay_wait = now + 1000; }
    g_real_only = S.backoff.until > 0 || S.backoff.again;
    ge_draw_want_scene(!(real_only && !S.timed));   // once the queue is empty: no split either, as with Off
    double stuck_pause = 0;
    if (backoff_allowed() && !S.gate.settling(now) && S.backoff.cannot(usable || !nx || g_real_only || !g_capping, now, dt, &stuck_pause)) {   // else the cap stays for nothing
        std::fprintf(stderr, "[FG] stepping back: the frames cannot be generated from; trying again in %.0f s\n", stuck_pause / 1000);
        g_real_only = true;
        return direct("generation does not help here");
    }
    if (!usable && !(real_only && !S.timed)) {   // a HUD the layer cannot hold: the real picture as it is, now
        if (S.timed) {   // a frame apart from the game's own that is still queued: that one is shown too
            vkgl::present_drop_generated();
            S.due = std::max(present_now_ms(), S.due + S.period);
            vkgl::present_due(S.due, queue_until);
        }
        S.pace.reset();
        S.pend = FgPending{};
        S.fed = false;
        if (!S.timed) S.shown++;   // queued: the presenter counts it
        return false;
    }
    // No generated frame wanted: frames are presented as with Off (no delay, nothing sent to the host). The real frame
    // still queued must reach the screen, so this one goes through the queue, due at once, and the next is direct.
    auto none = [&](const char* why) {
        if (drain(why, queue_until, [&](double due, double until) { show(fbo, cur.scene_tex, cur, due, until, fbo, true); })) return true;
        return direct(why);   // direct() drops what is queued
    };

    if (real_only) {
        return none(stepped_back ? "generation does not help here" : "measuring the rate without generation");
    }
    if (!wants) return none("the game is on its frame rate");
    // every submit of the generator ends replay's recording: with both at once replay would not start again
    if (!g_gate && now < S.replay_wait && ge_draw_take_ok()) { g_real_only = true; return none("frame replay takes over"); }

    const double period = 1000.0 / target;
    const int fixed = mode == FgMode::Fill ? 0 : S.fixed_n.update(int(mode), fg_capped_ms(int(mode), S.real_ms, target), target);
    if (fixed == 1) return none("no room for a generated frame under the frame rate and refresh rate");
    if (!S.timed) {
        vkgl::present_timed(true);
        S.timed = true;
        count_presented(false);
        S.seen_taken = S.taken; S.seen_skips = S.skips;
        std::fprintf(stderr, "[FG] generating at %dx%d, screen limit %.0f Hz\n", S.im.w, S.im.h, hz);
    }
    if (S.backoff.generating(dt, !nx)) S.base_replay = false;
    S.why = nullptr;
    S.draining = false;
    g_active = true;
    const bool rolled = g_rollbacks != S.rollbacks;
    S.rollbacks = g_rollbacks;
    if (cur.cut) std::fprintf(stderr, "[FG] cut\n");
    // never a blend across two shots, a re-simulation or a rate step, and no stale queue
    const bool broke = cur.cut || rolled || period != S.period;
    if (broke) { vkgl::present_drop_generated(); S.pace.reset(); S.pend = FgPending{}; }
    const bool rate_step = period != S.period;
    S.period = period;

    FgShow shows[kOut + 1];
    const int count = S.pace.push(now, period, fixed, shows, (fixed > 0 ? kOut : g_most) + 1, S.host_time.lead(), S.host_time.floor(), S.host_time.extra()), gens = count - 1;

    FgTimeline::Batch b{};
    bool sent = false;
    const bool have_prev = prev.scene_tex && prev.scene_tex != cur.scene_tex && prev.w == cur.w && prev.h == cur.h;
    // asked before collect(): when the host owes nothing, collect() takes every pending picture, and the images are free
    const bool owed_reached = !S.tl.owed || vkgl::timeline_reached(S.tl.owed, 0);
    collect(queue_until);
    const FgSend plan = gens <= 0 ? FgSend::Nothing : fg_send(S.s->host.pending(), owed_reached, S.fed, S.history, have_prev);
    const bool cold = fg_cold_batch(plan, gens, S.behind, now - S.sent_at);
    if (plan != FgSend::Nothing) {
        float t[kOut];
        for (int k = 0; k < gens; k++) t[k] = shows[k].t;
        const float interval = float(S.real_ms / 1000.0);
        auto schedule = [&](const float* times, int n) {
            const double t0 = present_now_ms();
            const bool ok = S.s->host.schedule(times, n, interval, host.left());
            host.charge(present_now_ms() - t0);
            S.history = n == 0;
            return ok;
        };
        bool ok = true, over = false;   // over: the host signalled a value that was ours to signal
        if (plan == FgSend::Both) { over = !feed(S.tl.next(0), prev); ok = !over && schedule(nullptr, 0); }
        if (ok) {
            b = S.tl.next(gens);
            over = !feed(b, cur);
            ok = !over && schedule(t, gens);
            S.sent_at = present_now_ms();
        }
        if (!ok) {
            if (over) { host_lost(now, "it signalled past the timeline values"); S.shown++; return false; }
            if (S.s->host.lost()) { host_lost(now, "schedule failed " + std::to_string(int(host.used)) + " ms into the wait"); S.shown++; return false; }
            if (!S.late) std::fprintf(stderr, "[FG] the host's reply is late: real frames until it comes\n");
            S.late = true;
        }
        S.fed = ok;
        if (cold) S.host_time.restart();
        sent = ok && plan != FgSend::Unshown && !S.warm;
    } else S.fed = false;
    // Did the mode want generated frames of this one? Not across a cut, a rollback or a rate step, without a frame before
    // to blend from, or while a new context warms up.
    const bool counts = !S.warm && have_prev && !cur.cut && !rolled && !rate_step;

    if (sent) {   // queued by later collects, as the host finishes them
        S.pend = FgPending{};
        S.pend.b = b;
        S.pend.gens = gens;
        S.pend.arrived = now;
        S.work = {b.release, now};
        for (int k = 0; k < gens; k++) {
            S.pend.due[k] = shows[k].due_ms;
            S.pend_t[k] = shows[k].t;
            S.pend.slack[k] = (shows[k + 1].due_ms - shows[k].due_ms) / 2;
        }
        S.pend_fbo = fbo;
        S.pend_prev = prev;
        S.pend_cur = cur;
        int hw = 0, hh = 0;
        comp_size(cur, &hw, &hh);
        if (S.im.hw != hw || S.im.hh != hh) {
            fit_picture(hw, hh, &S.im.hw, &S.im.hh, &S.im.held[0], &S.im.held_fbo[0]);
            S.im.hw = 0;   // the second one too
            fit_picture(hw, hh, &S.im.hw, &S.im.hh, &S.im.held[1], &S.im.held_fbo[1]);
        }
        const unsigned from[4] = {cur.hud_tex, cur.white_tex, prev.scene_tex, cur.scene_tex};
        for (int i = 0; i < 4 && S.im.held_fbo[i]; i++)
            if (from[i]) ge_draw_copy_texture(from[i], i < 2 ? cur.hud_w : cur.w, i < 2 ? cur.hud_h : cur.h, S.im.read_fbo, S.im.held_fbo[i], i < 2 ? hw : S.im.w, i < 2 ? hh : S.im.h);
        S.pend_cur.hud_w = hw; S.pend_cur.hud_h = hh;
        S.pend_cur.hud_tex = S.im.held[0];
        S.pend_cur.white_tex = cur.white_tex ? S.im.held[1] : 0;
        if (S.im.held[2]) { S.pend_prev.scene_tex = S.im.held[2]; S.pend_cur.scene_tex = S.im.held[3]; }
        S.pend_prev.w = S.pend_cur.w = S.im.w;   // what the held copies measure
        S.pend_prev.h = S.pend_cur.h = S.im.h;
    }
    if (counts) {
        count_presented(true);
        // The pictures queued since the last judged frame, by this call or by psp_fg_poll, less the presenter's skips: one
        // given up or skipped was not shown. Nothing waits for the host: they are mostly the batch before's, the ones shown
        // during this frame's interval.
        const int n = (S.taken - S.seen_taken) - (S.skips - S.seen_skips);
        S.seen_taken = S.taken; S.seen_skips = S.skips;
        S.wanted += fixed > 0 ? fixed - 1.0 : std::min(double(g_most), dt / period - 1);
        double pause = 0;
        if (!S.gate.settling(now) && !S.backoff.catching_up(S.pace.behind(), dt) && backoff_allowed() && S.backoff.add(now, dt, n, limit, &pause))
            std::fprintf(stderr, "[FG] stepping back: %.0f fps shown (%.0f real) against %.0f without generation (%s); trying again in %.0f s\n",
                         S.backoff.saw_shown, S.backoff.saw_real, std::max(S.backoff.saw_base, S.backoff.saw_plain),
                         S.base_replay && S.backoff.saw_base >= S.backoff.saw_plain ? "frame replay" : "plain drawing", pause / 1000);
        g_real_only = S.backoff.until > 0 || (S.backoff.again && !(g_gate && S.gate.stay && S.backoff.base > 0 && !S.backoff.carried));   // (a skipped pause lifts no cap)
    }
    const double due = shows[gens].due_ms, t1 = present_now_ms();
    // against Off, where the picture is not on screen before the GPU has drawn it either
    S.delay += std::max(0.0, due - now - S.host_time.extra());
    S.curs++;
    // shortcut: highlights (HDR layer) step at the real rate, share a fp16 combined scene (encoding 4) if it shows
    // never before the last real frame: after a reset of the schedule `due` is now, and that one may be queued just ahead
    const double at = std::max({due, t1, S.due + (broke ? period : 1)});
    S.pace.hold(at);   // a short interval next: its generated frames must not sort ahead of this one
    show(fbo, cur.scene_tex, cur, at, queue_until, fbo, true);
    return true;
}

void teardown() {
    gate_to(false, "frame generation off");
    drop_host();
    vkgl::present_keep(false);
    reset_backoff();
    S.no_dll.on = false;
    g_refusal.clear();
    S.refused_w = S.refused_h = 0;
    S.fixed_n = FgFixed{};
    S.pace = FgPace{};   // another engine or GPU: its host's time is measured anew
    S.host_time = FgHostTime{};
    ge_draw_want_scene(false);
    S.on = false;
    S.prev = GeSceneFrame{};
}
#endif
#ifdef PSPRECOMP_HAVE_FG
// (from psp_fg_poll: with the mode off, frame replay shows its pictures without psp_fg_present)
void engine_file_poll() {
    // Test aid PSPRECOMP_FG_ENGINE_FILE=<file>: "mako", "lsfg", "off" or "2x" written there, with an optional
    // frame gen mode after it ("lsfg performance"), changes them in a running game, as the settings rows do (fg_check.py,
    // cases switch and quality). Looked at twice a second.
    if (static const char* file = std::getenv("PSPRECOMP_FG_ENGINE_FILE"); file) {
        static double at = 0;
        if (present_now_ms() - at > 500) {
            at = present_now_ms();
            std::ifstream f(file);
            std::string want, mode;
            static std::string last;
            if (f >> want) {   // "off" and "2x": the mode, as the Frame Generation row; "newfight": once each time it is written anew
                if (want == "newfight") { if (last != want) g_fights++; g_test_menu = false; }
                else if (want == "menu") g_test_menu = true;   // as with a menu open, until "newfight"
                else if (want == "stepback") { if (last != want) g_test_stepback = true; }
                else if (want == "off" || want == "2x") g_mode = want == "off" ? FgMode::Off : FgMode::X2;
                else g_engine = want == "lsfg" ? FgEngine::Lsfg : FgEngine::Mako;
                last = want;
            }
            if (f >> mode) g_quality = fg_quality_from(mode.c_str());
        }
    }
}

#endif
}  // namespace

void psp_fg_set_mode(FgMode m) { g_mode = m; }
FgMode psp_fg_mode() { return g_mode; }
void psp_fg_set_engine(FgEngine e) { g_engine = e; }
void psp_fg_set_quality(FgQuality q) { g_quality = q; }
FgEngine psp_fg_engine() { return g_engine; }
void psp_fg_set_target(int fps, bool unlocked) { g_target = fps; g_unlocked = unlocked; }
void psp_fg_allow(bool fight, bool cut_in) { g_cut_in = cut_in; g_allow = fight; }
void psp_fg_new_fight() { g_fights++; }
void psp_fg_in_fight(bool in_fight) { g_in_fight = in_fight; }
bool psp_fg_can_generate() {
#ifdef PSPRECOMP_HAVE_FG
    return g_mode != FgMode::Off && !split_screen() && !g_stepped;
#else
    return false;
#endif
}
void psp_fg_replay_gate(bool trial, double plain) {
#ifdef PSPRECOMP_HAVE_FG
    if (trial) g_trial_at = present_now_ms();
    g_plain.offer(plain, !split_screen());
#else
    (void)trial; (void)plain;
#endif
}
bool psp_fg_needs_lists() {
#ifdef PSPRECOMP_HAVE_FG
    return g_mode != FgMode::Off && !split_screen() && (g_gate || gate_stays());
#else
    return false;
#endif
}
// What Dynamic Resolution has to reach. 2x / 3x / 4x: the real frames' share all the time, also while frame replay shows the
// pictures: the generator takes over where replay misses the target, so only its share is worth a lower resolution.
int psp_fg_goal(int target) {
    return fg_dynres_goal(int(g_mode.load()), psp_fg_can_generate(), g_in_fight, target, g_target);
}
int psp_fg_real_cap(int target) {
    const FgMode m = g_mode;
    if (!g_capping || g_real_only || m < FgMode::X2 || split_screen()) return target;
#ifdef PSPRECOMP_HAVE_FG
    const int chosen = g_target;
    return fg_real_cap(int(m), chosen > 0 ? std::min(target, chosen) : target);   // Unlocked: the display's refresh rate
#else
    return target;
#endif
}
void psp_fg_note_rollback() { g_rollbacks++; }

bool psp_fg_available(std::string* why) {
#ifdef PSPRECOMP_HAVE_FG
    std::lock_guard<std::mutex> lock(g_mutex);
    // vkgl is for the render thread, the one that opened the window (psp_event_loop.cpp). Not the one running static initialisers:
    // on Android that is Java's, which loads the library.
    if (std::this_thread::get_id() == g_main_thread_id) {
        g_why.clear();
        // On OpenGL it can be picked wherever Vulkan can (picking it switches); the GPU is asked once Vulkan runs.
        g_available = vkgl::active() ? vkgl::fg_supported(&g_why) : vkgl::available(&g_why);
        // (the probe's reason is for the log: it names Vulkan calls)
        if (!g_available && !vkgl::active()) g_why = "Frame generation needs Vulkan, which does not work here. Update the graphics driver.";
    }
    if (why) *why = g_why;
    return g_available;
#else
    if (why) *why = "Frame generation is not available on this platform.";
    return false;
#endif
}

std::string psp_fg_refusal() { return g_refusal; }
bool psp_fg_retry() {
    g_picks++;
    g_refusal.clear();   // the Result row goes with the pick; frames are not presented while the menu is open
    const bool damaged = g_damaged.exchange(false);
#ifdef PSPRECOMP_HAVE_FG
    if (damaged) psp_fg_forget_installed();
#endif
    return damaged;
}
void psp_fg_dll_found() { g_dll_found++; }

void psp_fg_poll() {
#ifdef PSPRECOMP_HAVE_FG
    if (!vkgl::active()) return;
    // Asked every 8th draw, 300 times a list. On Android each look is up to three calls into the driver: a list took 25 ms instead of 9 on the RP6, and the
    // game half its frames with it (user, 28 Dec: "30 real frames with fill on, 80 off").
    static const bool old = std::getenv("PSPRECOMP_FG_POLL_OLD") != nullptr;
    static double last = 0;
    if (const double now = present_now_ms(); !old) { if (now - last < 1) return; last = now; }
    engine_file_poll();
    see_backlog();   // also with no picture pending any more
    if (S.pend.empty()) return;
    static bool busy = false;   // queueing draws too
    if (busy) return;
    // Only a look until a picture is there (or given up): this is asked between the game's draws.
    const int k = S.pend.next;
    if (!vkgl::timeline_reached(S.pend.b.first_out + k, 0) && !fg_past_due(S.pend.due[k] + S.pend.slack[k], present_now_ms())) { S.pend.unready = true; return; }
    // In the middle of the game's frame: what it has drawn so far goes out as it is, and the state it left stays.
    busy = true;
    ge_draw_flush();
    vkgl::state_save();
    collect(present_now_ms() + 10);
    vkgl::state_restore();
    ge_draw_state_clobbered();
    busy = false;
#endif
}

bool psp_fg_present(GLuint fbo) {
#ifdef PSPRECOMP_HAVE_FG
    if (g_mode == FgMode::Off) {
        if (S.on) teardown();
        return false;
    }
    if (!vkgl::active()) return false;
    sync_picks();
    if (!S.on || S.unasked) { S.on = true; S.unasked = false; ge_draw_want_scene(!S.off); }
    // While generating, the game stays at most one frame ahead of its GPU work: a full GPU otherwise has two queued, and the
    // host's work waits behind both. Its own work only, never the host's. A GPU stuck behind a hung host costs 200 ms a
    // frame here until the host is given up.
    if (g_active) vkgl::wait_last_frame(200);
    return present(fbo);
#else
    (void)fbo;
    return false;
#endif
}

void psp_fg_replayed(GLuint fbo) {
#ifdef PSPRECOMP_HAVE_FG
    if (!vkgl::active()) return;
    const double now = present_now_ms();
    // the first replayed pictures after generating: through the queue, so that its last real frame is shown
    if (fbo && S.timed && !drain("frame replay shows the pictures", now + 100, [&](double due, double until) { vkgl::present_due(due, until, true); S.due = due; }))
        stop_output("frame replay shows the pictures");
    const FgMode mode = g_mode;
    // Off closes the host now: with replay showing, the drawn path that does it may not run again
    if (mode == FgMode::Off) { if (S.on) teardown(); return; }
    sync_picks();
    if (split_screen() || S.off) { g_stepped = true; gate_to(false, "no generator"); return; }
    // The host is started and opened while replay shows: the generator can take over at once.
    int pw = 0, ph = 0;
    if (fbo) {
        int fw = 0, fh = 0, w = 0, h = 0;
        ge_draw_picture_size(fbo, &pw, &ph);
        ge_draw_scene_size(fbo, &fw, &fh);
        if (pw > 0) { fg_scene_size(fw, fh, pw, ph, &w, &h); small(&w, &h); }
        S.on = true;
        host_step(now, w, h);
    }
    g_stepped = generator_out() || S.backoff.until > 0;
    if (g_gate) return;   // the pictures replay still had when the gate opened
    S.prev = GeSceneFrame{};   // what was drawn last is from before this stretch: nothing is blended with it later
    S.fed = false;
    ge_draw_want_scene(false, true);   // a replayed picture needs no scene without HUD
    S.unasked = true;
    const double dt = now - S.replay_at;
    S.replay_at = S.last = now;
    if (fg_frame_time(dt, &S.replay_ms)) S.gate_need.reset();
    if (!g_allow || psp_settings_menu_open()) { S.gate_need.reset(); S.backoff.restart_window(); S.gate.pause(); return; }
    const double hz = refresh_hz(), target = fg_target(hz);
    const bool nx = mode != FgMode::Fill;
    const double limit = fg_limit(target, nx, g_unlocked, hz);
    judge(limit, hz, pw, ph);
    if (const unsigned f = g_fights; f != S.fights) { S.fights = f; S.backoff.new_fight(); std::fprintf(stderr, "[FG] new fight\n"); S.gate.question(); }
    // Off, to FgBackoff, is the rate with replay
    bool retry = false;
    gate_news(now);
    const bool stepped_back = S.backoff.off(now, &retry);
    if (retry) std::fprintf(stderr, "[FG] trying again\n");
    if (S.backoff.off_frame(dt, limit, !nx)) { S.base_replay = true; std::fprintf(stderr, "[FG] %.0f real fps without generation\n", S.backoff.base); }
    g_real_only = true;   // no cap on the game
    S.gate.replaying(now, vkgl::gpu_total_ms());
    if (gate_test() >= 100) { if ((int64_t(now / gate_test()) & 1) && S.step == Step::Ready) gate_to(true, "test"); return; }
    if (stepped_back || S.backoff.again || S.backoff.settle > 0 || S.replay_ms <= 0) { S.gate_need.reset(); return; }
    const double rate = 1000.0 / S.replay_ms;
    if (!S.gate_need.update(rate, target, now) || S.step != Step::Ready) return;
    char why[96];
    const int len = std::snprintf(why, sizeof why, "replay shows %.0f of %.0f fps", rate, target);
    if (S.backoff.plain > rate) std::snprintf(why + len, sizeof why - len, ", plain drawing %.0f", S.backoff.plain);
    S.backoff.base = rate;
    S.base_replay = true;
    S.backoff.carried = false;
    // FgNeed has already asked for its 500 ms: the drawn path need not ask again
    S.real_ms = S.replay_ms;
    S.need.reset();
    S.need.update(0, target, now - 500);
    S.need.update(0, target, now);
    gate_to(true, why, true);
#else
    (void)fbo;
#endif
}

void psp_fg_interrupt() {
#ifdef PSPRECOMP_HAVE_FG
    if (S.on && S.timed) stop_output("something else is shown");
#endif
}

void psp_fg_shutdown() {
#ifdef PSPRECOMP_HAVE_FG
    if (S.on) teardown();
#endif
}

FgStats psp_fg_stats() { return {g_real, g_shown, g_generated, g_active}; }

bool psp_fg_counting() {
#ifdef PSPRECOMP_HAVE_FG
    return g_mode != FgMode::Off && !split_screen() && S.on && !generator_out();
#else
    return false;
#endif
}
