// games/dissidia/runtime/watch.cpp: Watch mode, a match from the spectator server shown by the game's own engine (docs/watch-mode.md).
//
// Start menu > Communications > Watch lists the live and the stored matches. The chosen one is fought on its stage by two of its fighters
// in the game's replay mode (mode 9: no lobby, no session, no lock-step) with a record made here whose pads are empty; the further fighters
// of a Tag Team or Free-for-all match are added by the tag code (watch_tag.h). All of them are puppets: every logic frame each one gets the position, facing, script, motion time, HP, Bravery and gauges the stream has
// for that moment, and nothing in the game may steer, hit or restart it. Their scripts still run, so their moves bring their own effects,
// projectiles, voices and sounds; what only a real hit would cause is taken from the stream's events.
//
//   PSPRECOMP_WATCH_FILE=<replay.bin>     start this match from the title (GET /api/matches/ID/replay.bin; needs PSPRECOMP_TEST_FAST_BOOT=1)
//   PSPRECOMP_WATCH_LOG=1                 [WATCH] lines every 300 ticks: how far the puppets were from the stream before each correction
//
// All of it is off unless a watched battle runs (g_on). An online match never starts one.
#include "psp_game_module.h"
#include "psp_env_hot.h"
#include "psp_memory.h"
#include "hle/psp_hle.h"
#include "hle/psp_http.h"
#include "../../../runtime/src/hle/psp_savedata_dialog.h"
#include "psp_debug_cam.h"
#include "psp_ge_draw.h"
#include "psp_runtime.h"
#include "psp_spectate_cfg.h"
#include "recomp.h"
#include "gw.h"
#include "menu_layer.h"
#include "replay_play.h"
#include "tagteam_hud.h"
#include "watch.h"
#include "watch_json.h"
#include "watch_stream.h"
#include "watch_tag.h"

#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <iterator>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

extern FuncPtr dissidia_ovl_battle_lookup(uint32_t vaddr);
std::string dissidia_roster_name(int char_id);          // a character the player's mods add ("" = none)
std::string dissidia_tagteam_char_name(int id);
uint32_t dissidia_tagteam_raw_pad();
void dissidia_menu_style_list(const std::string& title, const std::string& sub, const std::vector<std::pair<std::string, std::string>>& rows, int sel, const std::string& help, const std::string& footer, int more = 0);   // tagteam_menu.cpp
void dissidia_menu_style_clear();
void dissidia_menu_play_se(uint8_t* rdram, recomp_context* ctx, int id);
void dissidia_camera_set_view_slot(int slot);
int psp_stage_id();

namespace {

using watch::Json;
constexpr uint32_t BS_PTR = 0x089D6A10u, FRAME_STEP = 0x089D5EACu, SETUP = 0x09AFB8A0u, SETUP_SIDE = 0x1060u, STAGE_BRV = 0x08AE7CA0u;
constexpr uint32_t UPDATE = 0x0883C2E8u, SCRIPT_PLAY = 0x0882F0D4u, STATE_SET = 0x08834C10u, FACE = 0x08835BA4u, YAW_SET = 0x08835C54u;   // EBOOT
constexpr uint32_t SOUND = 0x088A24D4u, BGM_START = 0x0889F234u, CPU_RECORD = 0x088FA2ACu, STAGE_MAP = 0x08AB23A0u;
constexpr uint32_t CONTROL = 0x08B3526Cu, TAKE_HIT = 0x08B2DE00u, EX_ENTER = 0x08ACAFACu, EX_LEAVE = 0x08ACA77Cu;   // battle overlay
constexpr uint32_t EXC = 0x784u;                                                                                    // the fighter's EX controller
constexpr uint32_t B_START = 0x8, B_UP = 0x10, B_RIGHT = 0x20, B_DOWN = 0x40, B_LEFT = 0x80, B_L = 0x100, B_R = 0x200, B_TRI = 0x1000, B_CIRCLE = 0x2000, B_CROSS = 0x4000, B_SQUARE = 0x8000;
constexpr int MAXF = watch::MAXF, kMostFighters = 12;                                                                // two slots and the ten extras the tag code has room for
enum : uint8_t { E_HP_MOVE = 23, E_SE = 24, E_VOICE = 25, E_BGM = 26 };

uint8_t* g_ram = nullptr;
bool env_log() { static const bool v = ENV_HOT("PSPRECOMP_WATCH_LOG") != nullptr; return v; }
bool watch_old() { static const bool v = std::getenv("PSPRECOMP_WATCH_OLD") != nullptr; return v; }   // the stage list, first track and way out as they were before 27 Dec 2026
uint32_t r32(uint32_t a) { uint32_t v; std::memcpy(&v, g_ram + psp_off(a), 4); return v; }
uint32_t r16(uint32_t a) { uint16_t v; std::memcpy(&v, g_ram + psp_off(a), 2); return v; }
float rdf(uint32_t a) { float v; std::memcpy(&v, g_ram + psp_off(a), 4); return v; }
void w32(uint32_t a, uint32_t v) { gw_memcpy(g_ram, g_ram + psp_off(a), &v, 4); }
void wrf(uint32_t a, float v) { gw_memcpy(g_ram, g_ram + psp_off(a), &v, 4); }
bool ok(uint32_t a) { return psp_guest_user_ok(a); }

// ================= the match =================
struct Match {
    watch::Stream s;
    struct Who { int team = 0, ch = 0, costume = 1, level = 100, assist = -1, assist_costume = 1, hp_max = 0; std::vector<watch::Stream::Body> bodies; std::string name; };
    std::vector<Who> f;              // by the stream's fighter number
    std::vector<std::array<int, 3>> outfits;   // fighter, character, costume: every character a fighter was
    int slot[2] = {0, 1};            // the fighters who are the battle's own two; the others are extras
    int stage = -1; bool ffa = false;
    bool multi() const { return f.size() > 2; }
    void set_bodies(size_t i) { f[i].bodies = multi() ? s.bodies(int(i), f[i].ch, f[i].hp_max) : std::vector<watch::Stream::Body>{{0, f[i].ch, f[i].hp_max}}; }
    const watch::Stream::Body& body(int i, double t) const { const auto& b = f[size_t(i)].bodies; size_t k = b.size() - 1; while (k && b[k].from > t) k--; return b[k]; }
    int costume(int i, int ch) const {
        for (const auto& o : outfits) if (o[0] == i && o[1] == ch && o[2] >= 0 && o[2] < 64) return o[2];
        return ch == f[size_t(i)].ch ? f[size_t(i)].costume : 1;
    }
    int16_t scalers[21];
    bool live = false, ended = false;
};
std::mutex g_mu;                                     // g_dl
struct Download { std::atomic<bool> busy{false}; std::vector<uint8_t> body; std::string err; int status = 0, next = 0; bool ready = false; };
std::shared_ptr<Download> g_dl;                      // the request now running or answered (a dropped one finishes on its own copy)
std::unique_ptr<Match> g_m;
std::string g_live_id; int g_live_from = 0; std::chrono::steady_clock::time_point g_live_next{}; int g_live_fail = 0;

bool http_get(const std::string& path) {             // one request at a time; the answer is in g_dl
    const std::string base = psp_spectate_cfg::http_base();
    if (base.empty() || (g_dl && g_dl->busy.load())) return false;
    auto d = std::make_shared<Download>(); d->busy = true; g_dl = d;
    const std::string url = base + path;
    std::thread([d, url] {
        psp_http::Request q; q.url = url; q.timeout_ms = 10000; q.max_redirects = 3;
        psp_http::Response r = psp_http::perform(q);
        if (!r.status && url.find("from=") == std::string::npos) {   // a reply lost on weak Wi-Fi: once more (a live match asks again by itself)
            std::fprintf(stderr, "[WATCH] %s: %s, asking again\n", url.c_str(), r.error.c_str());
            r = psp_http::perform(q);
        }
        { std::lock_guard<std::mutex> l(g_mu); d->status = r.status; d->err = r.error; d->next = std::atoi(r.header("X-Next").c_str()); d->body = std::move(r.body); d->ready = true; }
        d->busy = false;
    }).detach();
    return true;
}
// true once: the answer has come
bool http_done(int& status, std::vector<uint8_t>& body, std::string& err, int& next) {
    if (!g_dl) return false;
    std::lock_guard<std::mutex> l(g_mu);
    if (!g_dl->ready) return false;
    status = g_dl->status; body = std::move(g_dl->body); err = g_dl->err; next = g_dl->next; g_dl.reset();
    return true;
}

bool known_char(int c) { return c >= 1 && c <= 255 && (c <= 33 || !dissidia_roster_name(c).empty()); }
// Why the game cannot show this match ("" = it can)
std::string refuse(const Json& fighters, int mode) {
    if (fighters.size() < 2 || (fighters.size() > 2 && ((mode != 3 && mode != 4 && mode != 5) || fighters.size() > size_t(kMostFighters)))) return "Only 1 vs 1, 2 vs 2, 3 vs 3 and Free-for-all matches can be shown in the game. This one is on the website.";
    for (size_t i = 0; i < fighters.size(); i++) if (!known_char(fighters[i]["char"].i())) return "A fighter in this match is not in your game.";
    return {};
}
// Reads the INFO record into the match. "" = fine, else why not
std::string read_info(Match& m) {
    Json j; if (!Json::parse(m.s.info, j)) return "The match could not be read.";
    const Json& f = j["fighters"]; const int mode = j["mode"].i(9);
    if (std::string w = refuse(f, mode); !w.empty()) return w;
    m.stage = j["stage"].i(-1); m.ffa = mode == 5; m.f.assign(f.size(), {});
    for (const Json& u : j["used"].arr) if (u.size() >= 3) m.outfits.push_back({u[size_t(0)].i(-1), u[size_t(1)].i(), u[size_t(2)].i(255)});
    for (size_t i = 0; i < f.size(); i++) {
        Match::Who& w = m.f[i];
        w.team = f[i]["team"].i(int(i)); w.ch = f[i]["char"].i(); w.costume = std::clamp(f[i]["costume"].i(1), 0, 63); w.hp_max = std::clamp(f[i]["hp_max"].i(), 0, 99999);
        const Json& b = f[i]["build"];
        w.level = std::clamp(b["level"].i(100), 1, 100); w.assist = b["assist"].i(-1); w.assist_costume = std::clamp(b["assist_costume"].i(1), 0, 63);
        if (w.assist > 127 || !known_char(w.assist)) w.assist = -1;
        for (const Json& p : j["players"].arr) if (p["pid"].i(-1) == f[i]["owner"].i(-2)) w.name = p["name"].s();
        if (w.name.empty()) w.name = "CPU";
        m.set_bodies(i);
        for (const auto& k : w.bodies) if (!known_char(k.ch)) return "A fighter in this match is not in your game.";
    }
    if (m.multi() && !m.s.ticks.empty()) {   // the battle's own two: on the stage from the first tick on, one of each side
        auto on = [&](size_t i) { const watch::Fighter* p = m.s.at(0, int(i)); return p && !(p->flags & watch::F_OUT); };
        size_t a = 0; while (a + 1 < m.f.size() && !on(a)) a++;
        int b = -1; for (size_t i = 0; i < m.f.size() && b < 0; i++) if (i != a && on(i) && m.f[i].team != m.f[a].team) b = int(i);
        for (size_t i = 0; i < m.f.size() && b < 0; i++) if (m.f[i].team != m.f[a].team) b = int(i);
        if (b < 0) return "The match could not be read.";
        m.slot[0] = int(a); m.slot[1] = b;
    }
    static const int16_t kScalers[21] = {100, 100, 100, 100, 100, 100, 2, 100, 100, 20, 25, 10, 100, 100, 100, 100, 100, 100, 100, 100, 5};   // the rules "None"
    const Json& sc = j["details"]["scalers"];
    for (size_t i = 0; i < 21; i++) m.scalers[i] = static_cast<int16_t>(sc.size() == 21 ? sc[i].i(kScalers[i]) : kScalers[i]);
    return {};
}
bool load_records(Match& m, const std::vector<uint8_t>& b) { return m.s.load(b.data(), b.size()); }

// ================= the battle's record =================
constexpr size_t REC = 48568, REC_SETUP = 4, REC_TAIL = REC_SETUP + 2 * 0x1060, REC_RUNS = 8936, REC_COUNT = 41336, REC_FRAMES = 48556;

// The stream's stage id (what the battle loaded) -> the setup block's stage value, the menu's map number (docs/battle-replay.md)
uint32_t battle_stage(int id) {
    if (watch_old()) {
        static const int8_t kIds[19] = {-1, 0, 1, 3, 4, 5, 6, 7, 8, 9, 10, 12, 15, 16, 17, 21, 20, 18, 19};
        int row = 11; for (int i = 1; i < 19; i++) if (kIds[i] == id) row = i;
        return r16(STAGE_MAP + 2u * static_cast<uint32_t>(id == 11 ? 31 : row));
    }
    static const uint8_t kMap[22] = {21, 22, 23, 24, 26, 27, 28, 29, 30, 31, 32, 36, 37, 0, 0, 33, 34, 35, 137, 138, 139, 140};
    return id >= 0 && id < 22 && kMap[id] ? kMap[id] : 37u;   // (13 and 14 have no map: Order's Sanctuary)
}
// One fighter's 0x1060 byte setup record, by the game's own CPU record builder (it writes the live setup block, which is put back)
bool fighter_record(uint8_t* rdram, recomp_context* ctx, const Match& m, uint32_t side, uint8_t* out) {
    FuncPtr f = psp_dispatch_probe_lookup(CPU_RECORD); if (!f) return false;
    const uint32_t rec = SETUP + SETUP_SIDE * side;
    const std::vector<uint8_t> keep(g_ram + psp_off(rec), g_ram + psp_off(rec) + SETUP_SIDE);
    const recomp_context save = *ctx;
    const uint32_t sp = static_cast<uint32_t>(ctx->r[29]) - 0x100u;
    ctx->r[29] = static_cast<int32_t>(sp);
    const Match::Who& w = m.f[size_t(m.slot[side])]; const int ch = w.bodies[0].ch;
    w32(sp + 0x80u, 0xFFFFFFFFu); w32(sp + 0x84u, 0xFFFFFFFFu);           // no item overrides
    w32(sp, sp + 0x80u); w32(sp + 4u, static_cast<uint32_t>(m.costume(m.slot[side], ch)));
    const int32_t a[8] = {static_cast<int32_t>(side), ch, 8, w.level, 0, w.level, w.assist, w.assist < 0 ? -1 : w.assist_costume};
    for (int i = 0; i < 8; i++) ctx->r[4 + i] = a[i];
    f(rdram, ctx);
    *ctx = save;
    std::memcpy(out, g_ram + psp_off(rec), SETUP_SIDE);
    gw_memcpy(g_ram, g_ram + psp_off(rec), keep.data(), SETUP_SIDE);
    const int16_t human[3] = {0, -1, -1}; std::memcpy(out + 0xF34, human, 6);   // nobody's brain: no CPU type, level, strength
    int16_t model; std::memcpy(&model, out + 0xF3A, 2);
    return model > 0;
}
bool make_record(uint8_t* rdram, recomp_context* ctx, const Match& m, std::vector<uint8_t>& rec) {
    rec.assign(REC, 0);
    auto p16 = [&](size_t o, uint32_t v) { rec[o] = uint8_t(v); rec[o + 1] = uint8_t(v >> 8); };
    auto p32 = [&](size_t o, uint32_t v) { std::memcpy(&rec[o], &v, 4); };
    p32(0, 0x20081106u);
    for (uint32_t s = 0; s < 2; s++) if (!fighter_record(rdram, ctx, m, s, &rec[REC_SETUP + SETUP_SIDE * s])) return false;
    // the rest of the setup block, as a retail one-on-one's replay has it (docs/battle-replay.md)
    const size_t t = REC_TAIL;
    p32(t, 0x0001007Fu); p32(t + 4, 0x0001007Fu);
    p32(t + 8, 1u); p16(t + 12, battle_stage(m.stage)); p16(t + 14, 0xFFFF);    // seed, stage
    p32(t + 16, 0xFF000103u);                                                   // the rule header: no judgement
    for (size_t i = 0; i < 21; i++) p16(t + 46 + 2 * i, static_cast<uint16_t>(m.scalers[i]));
    p32(t + 360, 0x0000FFFFu); p32(t + 364, 0x0000FFFFu);                       // no quest judges
    for (uint32_t s = 0; s < 2; s++) {                                          // the team lists: one member each
        uint8_t* q = &rec[t + 399 + 56 * s];
        q[0] = 1; q[6] = static_cast<uint8_t>(m.f[size_t(m.slot[s])].bodies[0].ch); std::memset(q + 7, 0xFF, 9); std::memset(q + 21, 0xFF, 3); std::memset(q + 25, 0xFF, 3);
        std::memset(&rec[t + 496 + 16 * s], 0xFF, 14);
    }
    rec[t + 528] = 0x64;
    for (uint32_t p = 0; p < 2; p++) {                                          // pads: nothing pressed, 85 minutes of it
        const uint32_t n = 1200; p32(REC_COUNT + 4 * p, n);
        for (uint32_t i = 0; i < n; i++) rec[REC_RUNS + 16200 * p + 3 * i + 2] = 255;
    }
    p32(REC_FRAMES, 1200u * 255u);
    return true;
}

// ================= the puppets =================
bool g_on = false, g_starting = false;
double g_pos = 0, g_base = 0;    // the tick shown; its value at the last 30 Hz step
uint32_t g_counter = 0;          // the replay mode's own frame counter, at the last frame
int g_idx = -1, g_view = 0;     // g_view = the fighter the camera shows
bool g_ready = false;            // the battle runs, its puppets are being gathered
float g_speed = 1.f; bool g_paused = false;
uint32_t g_scratch = 0;
size_t g_event = 0;              // the next event
bool g_ours = false;             // a script started or a facing set by this file is let through
FuncPtr g_o_update = nullptr, g_o_play = nullptr, g_o_state = nullptr, g_o_yaw = nullptr, g_o_control = nullptr, g_o_hit = nullptr;
struct Puppet {
    uint32_t actor = 0; uint16_t script = 0, mtime = 0; bool ex = false;
    int add = -1, ch = 0; bool asked = false, changing = false;      // an extra's number (watch_tag.h); the character it is now; made / being made into another one
} g_p[MAXF], g_a[MAXF];              // the fighters, by the stream's number; their assists
struct Err { double pos = 0, mt = 0; uint32_t n = 0, late = 0, scripts = 0; } g_err;
struct Cue { uint8_t kind; uint32_t cue; double at; };
std::vector<Cue> g_heard, g_wait;            // sounds the game made by itself; the stream's, waiting to see whether the game makes them
uint32_t g_bgm[4] = {};                      // the last track start's arguments
int64_t now_ms() { return std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now().time_since_epoch()).count(); }
std::string g_banner; int g_banner_side = 0; int64_t g_banner_until = 0, g_bar_until = 0;

int fighters() { return g_m ? int(g_m->f.size()) : 0; }
int puppet(uint32_t actor) { if (g_on && actor) for (int i = 0, n = fighters(); i < n; i++) if (g_p[i].actor == actor) return g_p[i].changing ? -1 : i; return -1; }   // (one that becomes another character is the tag code's until it stands)
int assist_of(uint32_t actor) { if (g_on && actor) for (int i = 0, n = fighters(); i < n; i++) if (g_a[i].actor == actor) return i; return -1; }
bool shown(const watch::Fighter* f) { return f && !((f->flags & watch::F_OUT) && (std::fabs(f->x) >= 900.f || std::fabs(f->z) >= 900.f || f->y < -500.f)); }   // (a fallen fighter stays where he lies until he is parked)

void place(uint32_t a, const float v[3]) {
    for (uint32_t i = 0; i < 3; i++) {
        const float d = v[i] - rdf(a + 0x80u + 4u * i);
        for (uint32_t o : {0x30u, 0x80u, 0x100u, 0x110u}) wrf(a + o + 4u * i, rdf(a + o + 4u * i) + d);   // the root and its copies keep their offsets
        wrf(a + 0xE0u + 4u * i, 0.f);                                                                     // no velocity of its own
    }
}
void face(uint8_t* rdram, recomp_context* ctx, uint32_t a, uint8_t yaw) {
    const float t = yaw / 256.f * 6.2831853f; const recomp_context in = *ctx;
    wrf(g_scratch, std::sin(t)); wrf(g_scratch + 4, 0.f); wrf(g_scratch + 8, std::cos(t));
    ctx->r[4] = static_cast<int32_t>(a); ctx->r[5] = static_cast<int32_t>(g_scratch);
    const bool was = g_ours; g_ours = true; if (FuncPtr f = psp_dispatch_probe_lookup(FACE)) f(rdram, ctx); g_ours = was;
    *ctx = in;
}
void start_script(uint8_t* rdram, recomp_context* ctx, uint32_t a, uint16_t script) {
    const recomp_context in = *ctx;
    ctx->r[4] = static_cast<int32_t>(a + 0x130u); ctx->r[5] = script; ctx->r[6] = 0; ctx->f[12] = 0.f; ctx->f[13] = 0.f;
    g_ours = true; if (FuncPtr f = psp_dispatch_probe_lookup(0x0882FA10u)) f(rdram, ctx); g_ours = false;
    *ctx = in; g_err.scripts++;
}
void stats(uint32_t a, const watch::Fighter& f, int hp_max) {
    const uint32_t st = r32(a + 0x52Cu); if (!ok(st)) return;
    if (hp_max > 0 && r32(st + 0xCu) != uint32_t(hp_max)) w32(st + 0xCu, uint32_t(hp_max));
    w32(st + 8u, r32(st + 0xCu) - std::min<uint32_t>(f.hp, r32(st + 0xCu)));                      // damage taken
    w32(st + 0x14u, (r32(st + 0x14u) & 0xFFFF0000u) | uint16_t(f.brv));
    wrf(st + 0x18u, f.ex * 50.f);
    if (f.assist != 255) wrf(st + 0x1Cu, f.assist * 50.f);
}
void ex_mode(uint8_t* rdram, recomp_context* ctx, uint32_t a, Puppet& p, bool want) {
    if (p.ex == want) return;
    p.ex = want;
    const recomp_context in = *ctx;
    ctx->r[4] = static_cast<int32_t>(a + EXC);
    const uint32_t state = r32(a + EXC + 4u);
    if (want && state == 0) { if (FuncPtr f = dissidia_ovl_battle_lookup(EX_ENTER)) f(rdram, ctx); }
    else if (!want && state != 0) { if (FuncPtr f = dissidia_ovl_battle_lookup(EX_LEAVE)) f(rdram, ctx); w32(a + EXC + 4u, 0u); }
    *ctx = in;
    std::fprintf(stderr, "[WATCH] tick %.0f: EX Mode %s\n", g_pos, want ? "on" : "off");
}

void fighter_update(uint8_t* rdram, recomp_context* ctx, uint32_t a, int i, const watch::Fighter& f, const watch::Fighter* next) {
    Puppet& p = g_p[i];
    ex_mode(rdram, ctx, a, p, (f.flags & watch::F_EX) != 0);
    const bool restarted = p.script == f.script && f.mtime + 8 < p.mtime;   // the same script again
    if (f.script && (r16(a + 0x180u) != f.script || restarted)) start_script(rdram, ctx, a, f.script);
    p.script = f.script; p.mtime = f.mtime;
    const float u = static_cast<float>(g_pos - std::floor(g_pos));
    float v[3] = {f.x, f.y, f.z}, want = f.mtime / 4.f;
    if (g_m->multi() && !shown(&f)) { v[0] = v[2] = 5000.f; next = nullptr; }   // where the tag code parks a fighter (the stream's numbers end at 1023)
    if (next && u > 0.f) {   // between two ticks (60 frames a second, slow motion); a jump is not smoothed
        const float dx = next->x - f.x, dy = next->y - f.y, dz = next->z - f.z;
        if (dx * dx + dy * dy + dz * dz < 25.f) { v[0] += dx * u; v[1] += dy * u; v[2] += dz * u; }
        if (next->script == f.script && next->mtime > f.mtime && next->mtime - f.mtime < 16) want += (next->mtime - f.mtime) / 4.f * u;
    }
    place(a, v); face(rdram, ctx, a, f.yaw);
    if (const float ahead = rdf(a + 0x1A8u) - want; !(ahead >= 0.f && ahead < 0.25f)) { wrf(a + 0x1A8u, want); g_err.late++; }   // this update poses the model at the motion time it finds. The stream's is cut down to quarters: the true one is up to 0.25 above it, never below
    g_o_update(rdram, ctx);
    const float dx = rdf(a + 0x80u) - v[0], dy = rdf(a + 0x84u) - v[1], dz = rdf(a + 0x88u) - v[2];
    g_err.pos += std::sqrt(dx * dx + dy * dy + dz * dz); g_err.mt += std::fabs(rdf(a + 0x1A8u) - want); g_err.n++;
    place(a, v); stats(a, f, g_m->body(i, g_pos).hp_max);
}
void update_hook(uint8_t* rdram, recomp_context* ctx) {
    const uint32_t a = static_cast<uint32_t>(ctx->r[4]);
    const int i = puppet(a);
    if (i >= 0) if (const watch::Fighter* f = g_m->s.at(g_idx, i)) { fighter_update(rdram, ctx, a, i, *f, g_m->s.at(g_idx + 1, i)); return; }
    if (const int k = i < 0 ? assist_of(a) : -1; k >= 0) if (const watch::Ents* e = g_m->s.ents_at(uint32_t(g_pos)); e && e->assist[k].on) {   // the assist: no motion time in the stream, its script plays from where it starts
        const watch::Assist& s = e->assist[k]; const float v[3] = {s.x, s.y, s.z};
        if (s.script && s.script != g_a[k].script) start_script(rdram, ctx, a, s.script);
        g_a[k].script = s.script;
        place(a, v); face(rdram, ctx, a, s.yaw); g_o_update(rdram, ctx); place(a, v);
        return;
    }
    g_o_update(rdram, ctx);
}
// FUN_0882F0D4 is the one place every script start goes through (FUN_0882FA10, the state logic, a script's own follow-up)
void play_hook(uint8_t* rdram, recomp_context* ctx) { const int i = puppet(static_cast<uint32_t>(ctx->r[4]) - 0x130u); if (g_ours || i < 0) g_o_play(rdram, ctx); }
void state_hook(uint8_t* rdram, recomp_context* ctx) { const int i = puppet(static_cast<uint32_t>(ctx->r[4])); if (i < 0) g_o_state(rdram, ctx); }
// Every facing goes through FUN_08835C54, also a homing move's turn to its target after the update
void yaw_hook(uint8_t* rdram, recomp_context* ctx) { if (g_ours || puppet(static_cast<uint32_t>(ctx->r[4])) < 0) g_o_yaw(rdram, ctx); }
bool ours(uint32_t a) { return puppet(a) >= 0 || assist_of(a) >= 0; }
void control_hook(uint8_t* rdram, recomp_context* ctx) { if (!ours(static_cast<uint32_t>(ctx->r[4]))) g_o_control(rdram, ctx); }
void hit_hook(uint8_t* rdram, recomp_context* ctx) { if (!ours(static_cast<uint32_t>(ctx->r[4]))) g_o_hit(rdram, ctx); }
// The hooks are only there while a watched battle runs: every other battle runs what was registered before (the original function, or the tag code's own hook)
struct Hook { uint32_t at; FuncPtr* o; FuncPtr h; bool ovl; FuncPtr before = nullptr; };
Hook g_hooks[] = {{UPDATE, &g_o_update, update_hook, false}, {SCRIPT_PLAY, &g_o_play, play_hook, false}, {STATE_SET, &g_o_state, state_hook, false}, {YAW_SET, &g_o_yaw, yaw_hook, false}, {CONTROL, &g_o_control, control_hook, true}, {TAKE_HIT, &g_o_hit, hit_hook, true}};
bool g_leaving = false;   // the viewer left: the battle is being taken down
void hooks(bool on) {
    static bool in = false; if (in == on) return;
    in = on;
    for (Hook& k : g_hooks) {
        if (on) {
            k.before = psp_dispatch_probe_lookup(k.at); if (!k.before && k.ovl) k.before = dissidia_ovl_battle_lookup(k.at);
            *k.o = k.before;
            if (!k.before) { std::fprintf(stderr, "[WATCH] %08X not found\n", k.at); continue; }
            psp_dispatch_register(k.at, k.h);
        } else if (k.before) psp_dispatch_register(k.at, k.before);
    }
}

// ================= more than two fighters =================
// Adds the extras the stream is about to need, and takes over those that stand. True: everyone on the stage at `t` is there.
bool cast(double t, double ahead) {
    if (!g_m->multi()) return true;
    const watch::Stream& s = g_m->s; bool all = true;
    const int now = std::max(0, s.find(uint32_t(t))), soon = std::max(0, s.find(uint32_t(t + ahead)));
    int side = 0;
    for (int i = 0, n = fighters(); i < n; i++) {
        Puppet& p = g_p[i];
        if (i == g_m->slot[0] || i == g_m->slot[1]) continue;
        const int in_team = g_m->ffa ? side++ & 1 : g_m->f[size_t(i)].team == g_m->f[size_t(g_m->slot[1])].team;   // the game has two sides: a team is one of them, a Free-for-all's fighters are on either
        bool want = shown(s.at(now, i)); for (int k = now; k <= soon && !want; k += 10) want = shown(s.at(k, i));
        if (!want && !p.asked) continue;
        if (!p.asked) {
            p.asked = true; p.ch = g_m->body(i, t + ahead).ch;
            p.add = dissidia_tagteam_watch_add(uint32_t(in_team), p.ch, g_m->costume(i, p.ch), g_m->f[size_t(i)].assist, g_m->f[size_t(i)].assist_costume);
            std::fprintf(stderr, "[WATCH] tick %.0f: fighter %d (char %d, team %d) comes in as extra %d\n", t, i, p.ch, g_m->f[size_t(i)].team, p.add);
        }
        if (p.actor || p.add < 0) continue;
        const uint32_t a = dissidia_tagteam_watch_actor(p.add);
        if (a == 0xFFFFFFFFu) { std::fprintf(stderr, "[WATCH] FAILED: fighter %d could not be made\n", i); p.add = -1; continue; }
        if (!a) { all = false; continue; }
        p.actor = a; p.script = p.mtime = 0; p.ex = false;
        std::fprintf(stderr, "[WATCH] tick %.0f: fighter %d is %08X\n", t, i, a);
    }
    for (int i = 0, n = fighters(); i < n; i++) {   // a tag-in: the same fighter as another character, also after a jump back
        Puppet& p = g_p[i]; if (!p.actor) continue;
        if (p.changing) { if (dissidia_tagteam_watch_changing(p.actor)) { all = false; continue; } p.changing = false; p.script = p.mtime = 0; p.ex = false; }
        const auto& b = g_m->body(i, t);
        if (b.ch != p.ch) {
            const watch::Fighter* f = s.at(now, i);
            std::fprintf(stderr, "[WATCH] tick %.0f: fighter %d changes from char %d to %d\n", t, i, p.ch, b.ch);
            p.ch = b.ch; p.changing = true; all = false; dissidia_tagteam_watch_body(p.actor, b.ch, g_m->costume(i, b.ch), f ? f->hp : 1);
        }
    }
    return all;
}
void follow(uint8_t* rdram, recomp_context* ctx) {   // per frame: the assists, who is locked on whom, whom the camera shows
    if (!g_m->multi()) return;
    const int n = fighters();
    for (int i = 0; i < n; i++) {
        const uint32_t a = g_p[i].actor; if (!a || g_p[i].changing) { g_a[i].actor = 0; continue; }
        const uint32_t as = r32(a + 0x1108u); if (g_a[i].actor != as) { g_a[i] = Puppet{}; if (ok(as)) g_a[i].actor = as; }
        const watch::Fighter* f = g_m->s.at(g_idx, i); if (!f || f->target >= n || f->target == i) continue;
        const uint32_t foe = g_p[f->target].actor;
        if (foe && !g_p[f->target].changing && (r32(a + 0x300u) != foe || r32(a + 0x2FCu) != foe)) dissidia_tagteam_watch_target(rdram, ctx, a, foe);
    }
    for (int k = 0; k < n && !(shown(g_m->s.at(g_idx, g_view)) && g_p[g_view].actor); k++) g_view = (g_view + 1) % n;   // the one shown has left the stage
    dissidia_tagteam_watch_view(g_p[g_view].actor);
}
std::string short_name(const std::string& s) { size_t n = std::min<size_t>(s.size(), 12); while (n && n < s.size() && (s[n] & 0xC0) == 0x80) n--; return s.substr(0, n); }
std::string team_names(int team) {   // its players, each once (a team of CPUs: its characters)
    std::vector<std::string> v;
    for (int i = 0; i < fighters(); i++) { const Match::Who& w = g_m->f[size_t(i)]; if (w.team != team) continue; const std::string t = w.name == "CPU" ? dissidia_tagteam_char_name(g_m->body(i, g_pos).ch) : short_name(w.name); if (std::find(v.begin(), v.end(), t) == v.end()) v.push_back(t); }
    std::string o; for (size_t i = 0; i < v.size() && i < 3; i++) o += (i ? ", " : "") + v[i];
    return o;
}
std::string head_text() {
    if (!g_m->multi()) return g_m->f[0].name + "  vs  " + g_m->f[1].name;
    if (g_m->ffa) return "Free-for-all, " + std::to_string(fighters()) + " fighters";
    return team_names(g_m->f[size_t(g_m->slot[0])].team) + "  vs  " + team_names(g_m->f[size_t(g_m->slot[1])].team);
}

// ================= the stream's events =================
void sound(uint8_t* rdram, recomp_context* ctx, const Cue& c) {
    FuncPtr f = psp_dispatch_probe_lookup(SOUND); if (!f) return;
    const recomp_context in = *ctx;
    ctx->r[4] = 1; ctx->r[5] = static_cast<int32_t>(c.cue); ctx->r[6] = c.kind; ctx->r[7] = 0;
    f(rdram, ctx); *ctx = in;
}
void events(uint8_t* rdram, recomp_context* ctx, bool quiet) {
    const auto& ev = g_m->s.events;
    static uint32_t made = 0;
    for (; g_event < ev.size() && ev[g_event].tick <= g_pos; g_event++) {
        const watch::Event& e = ev[g_event];
        if (e.type == E_BGM && e.b == 1) {
            const uint32_t id = uint32_t(e.value) & 1023u;
            if (g_bgm[0] && id != g_bgm[1]) if (FuncPtr f = psp_dispatch_probe_lookup(BGM_START)) {
                const recomp_context in = *ctx;
                ctx->r[4] = static_cast<int32_t>(g_bgm[0]); ctx->r[5] = static_cast<int32_t>(id); ctx->r[6] = static_cast<int32_t>(g_bgm[2]); ctx->r[7] = static_cast<int32_t>(g_bgm[3]);
                std::fprintf(stderr, "[WATCH] tick %.0f: music %u -> %u\n", g_pos, g_bgm[1], id);
                f(rdram, ctx); *ctx = in; g_bgm[1] = id;
            }
        }
        if (quiet) continue;
        if (e.type == E_SE || e.type == E_VOICE) g_wait.push_back({uint8_t(e.type == E_SE ? 1 : 2), uint32_t(e.value), double(e.tick)});
        if (e.type == E_HP_MOVE && e.a < fighters()) { g_banner = e.extra; g_banner_side = g_m->multi() ? g_m->f[e.a].team != g_m->f[size_t(g_view)].team : e.a; g_banner_until = now_ms() + 2500; }
    }
    // The puppets' scripts ask for their own sounds within a few ticks of the recorded ones. What has not come by then is a sound of a hit, a guard, an orb: made here.
    for (size_t i = 0; i < g_wait.size();) {
        auto h = std::find_if(g_heard.begin(), g_heard.end(), [&](const Cue& c) { return c.kind == g_wait[i].kind && c.cue == g_wait[i].cue && std::fabs(c.at - g_wait[i].at) <= 4; });
        if (h != g_heard.end()) g_heard.erase(h);
        else if (g_pos - g_wait[i].at < 3) { i++; continue; }
        else { sound(rdram, ctx, g_wait[i]); made++; }
        g_wait.erase(g_wait.begin() + static_cast<long>(i));
    }
    g_heard.erase(std::remove_if(g_heard.begin(), g_heard.end(), [](const Cue& c) { return g_pos - c.at > 8 || c.at > g_pos + 1; }), g_heard.end());
    if (env_log()) { static uint32_t next = 0; if (g_pos >= next || g_pos + 900 < next) { next = uint32_t(g_pos) + 900; std::fprintf(stderr, "[WATCH] tick %.0f: %u sounds made from the stream so far\n", g_pos, made); } }
}

// ================= the viewer =================
std::atomic<uint32_t> g_pressed{0};
constexpr float kSpeeds[] = {0.25f, 0.5f, 1.f, 2.f, 4.f};
uint32_t first_tick() { return g_m->s.ticks.empty() ? 0 : g_m->s.ticks.front().tick; }
uint32_t last_tick() { return g_m->s.ticks.empty() ? 0 : g_m->s.ticks.back().tick; }
double start_tick() {   // where the match is joined
    static const char* from = std::getenv("PSPRECOMP_WATCH_FROM");   // test aid: a stored match starts at this tick
    return std::clamp(g_m->live ? double(last_tick()) - 30 : from ? std::atof(from) : 0, double(first_tick()), double(last_tick()));
}
void seek(double to) {
    g_pos = std::clamp(to, double(first_tick()), double(last_tick())); g_base = g_pos;
    const auto& ev = g_m->s.events;
    g_event = static_cast<size_t>(std::upper_bound(ev.begin(), ev.end(), g_pos, [](double v, const watch::Event& e) { return v < e.tick; }) - ev.begin());
    if (g_event) for (size_t i = g_event; i-- > 0;) if (ev[i].type == E_BGM) { g_event = i; break; }   // the track playing there (events() runs over the rest quietly)
    g_wait.clear(); g_heard.clear(); g_banner_until = 0; for (Puppet& p : g_p) p.script = p.mtime = 0; for (Puppet& p : g_a) p.script = p.mtime = 0;
}
bool free_camera() { static const bool v = std::getenv("PSPRECOMP_WATCH_FREECAM") != nullptr; return v; }   // not offered: it does not work in a watched match yet (#265)
void controls() {
    if (!free_camera() && psp_debug_cam_active()) psp_debug_cam_set(false);   // F5, Select + R3, the settings' debug row
    const uint32_t b = g_pressed.exchange(0); if (!b) return;
    g_bar_until = now_ms() + 4000;
    if (b & B_LEFT) seek(g_pos - 150);
    if (b & B_RIGHT) seek(g_pos + 150);
    if (b & B_CROSS) g_paused = !g_paused;
    if (b & (B_UP | B_DOWN)) { int i = 0; while (i < 4 && kSpeeds[i] < g_speed) i++; g_speed = kSpeeds[std::clamp(i + ((b & B_UP) ? 1 : -1), 0, 4)]; }
    if (b & B_TRI) { g_view = (g_view + 1) % fighters(); if (!g_m->multi()) dissidia_camera_set_view_slot(g_view); }   // (more than two: follow() skips those who are not on the stage)
    if ((b & B_SQUARE) && free_camera()) { psp_debug_cam_set(true); if (psp_debug_cam_frozen()) psp_debug_cam_toggle_freeze(); }
}
std::string clock_text(double ticks) { char b[24]; const int s = int(std::max(0.0, ticks) / 30); std::snprintf(b, sizeof b, "%d:%02d", s / 60, s % 60); return b; }
bool g_bar_shown = false;
void overlay() {
    static std::string last; static int skip = 0;
    if (++skip % 6 && !g_paused) return;
    const int64_t t = now_ms();
    const bool bar = t < g_bar_until || g_paused, ban = t < g_banner_until;
    const double a = first_tick(), z = last_tick(); const float part = z > a ? float((g_pos - a) / (z - a)) : 0.f;
    char sp[16]; std::snprintf(sp, sizeof sp, "%gx", g_speed);
    std::string head = head_text(), state = (g_m->multi() ? dissidia_tagteam_char_name(g_p[g_view].ch) + "  -  " : std::string()) + std::string(g_paused ? "Paused" : g_m->live && !g_m->ended ? "Live" : "Replay") + "  " + sp + "  " + clock_text(g_pos - a) + " / " + clock_text(z - a);
    const std::string banner = ban ? g_banner : std::string(); const int side = g_banner_side;
    const std::string key = (bar ? head + state : std::string()) + "|" + banner + "|" + std::to_string(side);
    if (key == last) return;
    last = key; g_bar_shown = bar || ban;
    dissidia_layer_job_post(0, [=] {
        if (!bar && banner.empty()) { ge_draw_set_game_overlay(nullptr, 0, 0); return; }
        std::lock_guard<std::recursive_mutex> hl(tagteam_hud_mutex());
        static dissidia::MenuLayer l; using C = dissidia::LayerColor;
        l.begin_raw(2);
        if (bar) {
            l.band(100.f, 24.f, 380.f, 69.f, [](float, float) { return C{14, 18, 50, 0.62f}; });
            const C w{255, 255, 255, 0.95f};
            l.text(head, true, 7.f, 240.f - l.text(head, true, 7.f, 0, 0, w, true) / 2, 33.f, w);
            l.text(state, true, 6.f, 240.f - l.text(state, true, 6.f, 0, 0, w, true) / 2, 42.f, C{190, 205, 255, 0.95f});
            l.band(112.f, 46.f, 368.f, 48.f, [&](float x, float) { return x < 112.f + 256.f * part ? C{120, 170, 255, 0.95f} : C{255, 255, 255, 0.25f}; });
            const char* const h[2] = {"Cross: pause    Left / Right: 5 s    Up / Down: speed", free_camera() ? "Triangle: next fighter    Square: free camera    Circle: leave" : "Triangle: next fighter    Circle: leave"};
            for (int i = 0; i < 2; i++) l.text(h[i], false, 6.f, 240.f - l.text(h[i], false, 6.f, 0, 0, w, true) / 2, 57.f + 8.f * float(i), C{220, 224, 240, 0.9f});
        }
        if (!banner.empty()) {
            const float bw = l.text(banner, true, 8.f, 0, 0, C{0, 0, 0, 0}, true), x = side == 0 ? 14.f : side == 1 ? 466.f - bw : 240.f - bw / 2;
            l.band(x - 8.f, 73.f, x + bw + 8.f, 86.f, [](float, float) { return C{14, 18, 50, 0.6f}; });
            l.text(banner, true, 8.f, x, 82.5f, C{255, 255, 255, 0.95f});
        }
        const auto img = l.bake(); ge_draw_set_game_overlay(img->data(), l.width(), l.height());
    });
}

// A live match: the records since the last answer, twice a second
void live_poll() {
    if (!g_m->live || g_m->ended) return;
    int st = 0, next = 0; std::vector<uint8_t> b; std::string err;
    if (http_done(st, b, err, next)) {
        if (st == 200) {
            g_live_fail = 0; g_live_from = next; const std::string info = g_m->s.info;
            for (size_t o = 0; o + 4 <= b.size();) { uint32_t n; std::memcpy(&n, &b[o], 4); o += 4; if (!n || n > b.size() - o) break; g_m->s.add(&b[o], n); o += n; }
            if (!g_m->s.end.empty()) g_m->ended = true;
            if (g_m->multi()) {
                if (g_m->s.info != info) {   // a new header: a fighter called in later has a number of its own
                    const auto f = g_m->f; const auto o = g_m->outfits; const int a = g_m->slot[0], z = g_m->slot[1];
                    g_m->outfits.clear();
                    if (std::string why = read_info(*g_m); !why.empty() || g_m->f.size() < f.size() || g_m->slot[0] != a || g_m->slot[1] != z) { std::fprintf(stderr, "[WATCH] the match's new header is not used: %s\n", why.c_str()); g_m->f = f; g_m->outfits = o; g_m->slot[0] = a; g_m->slot[1] = z; }
                    else std::fprintf(stderr, "[WATCH] a new header: %zu fighters\n", g_m->f.size());
                }
                for (size_t i = 0; i < g_m->f.size(); i++) g_m->set_bodies(i);
            }
        } else if (st == 404 || st == 410 || ++g_live_fail > 20) { g_m->ended = true; std::fprintf(stderr, "[WATCH] the live match is over (%d %s)\n", st, err.c_str()); }
    }
    if (const auto t = std::chrono::steady_clock::now(); !g_dl && t >= g_live_next) { g_live_next = t + std::chrono::milliseconds(500); http_get("/api/live/" + g_live_id + "/replay.bin?from=" + std::to_string(g_live_from)); }
}

void leave_battle() {
    g_on = false; hooks(false); dissidia_tagteam_watch_end(); g_paused = false; g_speed = 1.f; g_view = 0; dissidia_camera_set_view_slot(-1);
    if (psp_debug_cam_active()) psp_debug_cam_set(false);
    if (g_bar_shown) { g_bar_shown = false; dissidia_layer_job_post(0, [] { ge_draw_set_game_overlay(nullptr, 0, 0); }); }
}

const char* file() { static const char* e = [] { const char* v = std::getenv("PSPRECOMP_WATCH_FILE"); return v && v[0] ? v : nullptr; }(); return e; }

// ================= the start menu's screen =================
struct Item { std::string id, left, right, why; bool live = false; };
struct Screen { bool open = false; int step = 0, sel = 0, wait = 0; uint32_t prev = 0xFFFFFFFFu; std::vector<Item> items; std::string note; } g_scr;   // step: 0 live list, 1 stored list, 2 list shown, 3 the match loads
constexpr int kRows = 11;
bool g_reopen = false; std::string g_back;   // a match was left: the list opens again, with that match under the cursor

std::string row_name(const Json& f) { const int c = f["char"].i(); return c > 33 && dissidia_roster_name(c).empty() ? "?" : dissidia_tagteam_char_name(c); }
void add_items(const std::vector<uint8_t>& body, bool live) {
    Json j; if (!Json::parse(std::string(body.begin(), body.end()), j)) { g_scr.note = "The server's answer could not be read."; return; }
    for (const Json& m : j["matches"].arr) {
        Item it; it.live = live; it.id = m["id"].s(); const Json& f = m["fighters"];
        if (it.id.empty() || it.id.find_first_not_of("0123456789abcdefr") != std::string::npos) continue;
        it.why = refuse(f, m["mode"].i(9));
        if (f.size() == 2) it.left = row_name(f[size_t(0)]) + " vs " + row_name(f[size_t(1)]); else it.left = m["mode_name"].s() + ", " + std::to_string(f.size()) + " fighters";
        it.right = f[size_t(0)]["name"].s() + " / " + f[f.size() > 1 ? f.size() - 1 : 0]["name"].s();
        it.right = (live ? "LIVE  " : clock_text(m["duration"].d() * 30) + "  ") + it.right.substr(0, 40);
        while (!it.right.empty() && (it.right.back() & 0xC0) == 0x80) it.right.pop_back();   // (not in the middle of a letter)
        g_scr.items.push_back(std::move(it));
    }
}

// PSPRECOMP_TEST_FAST_WATCH=<live | stored | match id>[,...] (test aid, with PSPRECOMP_TEST_FAST_BOOT=1): the start menu opens on its Communications
// list, Watch opens by itself and takes the first match of that kind; after that match is left, the next one of the list.
// "fight" = the fast start's own Quick Battle fight instead (is a normal battle still normal after a watched one?).
struct Test { std::vector<std::string> want; size_t at = 0; int wait = 0; };
Test& test() {
    static Test t = [] { Test o; const char* e = std::getenv("PSPRECOMP_TEST_FAST_WATCH"); for (std::string s = e ? e : ""; !s.empty(); ) { const size_t c = s.find(','); o.want.push_back(s.substr(0, c)); s = c == std::string::npos ? "" : s.substr(c + 1); } return o; }();
    return t;
}
bool test_choose() {   // the list is up: moves the cursor to the wanted match; true = confirm it
    Test& t = test(); if (t.at == 0 || t.at > t.want.size() || ++t.wait != 60) return false;
    const std::string& w = t.want[t.at - 1];
    for (size_t i = 0; i < g_scr.items.size(); i++) {
        const Item& it = g_scr.items[i];
        if (w == "live" ? it.live : w == "stored" ? !it.live : it.id == w) { g_scr.sel = int(i); std::fprintf(stderr, "[WATCH] test: match %s chosen (%zu listed)\n", it.id.c_str(), g_scr.items.size()); return true; }
    }
    std::fprintf(stderr, "[WATCH] test: no match '%s' in the list (%zu listed)\n", w.c_str(), g_scr.items.size()); return false;
}
}  // namespace

// ---- API ----
bool dissidia_watch_test_on() { return !test().want.empty(); }
bool dissidia_watch_test_open() { Test& t = test(); if (t.at >= t.want.size() || g_on || g_starting) return false; if (++t.wait < 30) return false; t.wait = 0; t.at++; return true; }
bool dissidia_watch_test_fight() { const Test& t = test(); return t.at && t.at <= t.want.size() && t.want[t.at - 1] == "fight"; }
bool dissidia_watch_file_on() { return file() != nullptr; }
bool dissidia_watch_active() { return g_on || g_starting; }
bool dissidia_watch_frozen() { return g_on && g_paused; }
void dissidia_watch_note_sound(uint32_t kind, uint32_t cue) { if (g_on && g_heard.size() < 256) g_heard.push_back({uint8_t(kind), cue, g_pos}); }
uint32_t dissidia_watch_note_bgm(uint32_t a0, uint32_t id, uint32_t a2, uint32_t a3) {
    if (g_starting && !g_on && g_m && !watch_old()) {   // the battle loads: the match's own track instead of the stage's
        const double at = start_tick(); int own = -1;
        for (const watch::Event& e : g_m->s.events) { if (own >= 0 && e.tick > at) break; if (e.type == E_BGM && e.b == 1) own = int(uint32_t(e.value) & 1023u); }
        std::fprintf(stderr, "[WATCH] first track: %u, the match has %d\n", id, own);
        if (own >= 0) id = uint32_t(own);
    }
    g_bgm[0] = a0; g_bgm[1] = id; g_bgm[2] = a2; g_bgm[3] = a3;
    return id;
}

uint32_t dissidia_watch_pad(uint32_t raw) {
    static uint32_t prev = 0;
    if (g_starting && g_ram && r32(0x089DD4C0u) == 1) {                 // the VS page waits for Cross: nobody plays, so it goes on by itself
        static uint32_t polls = 0; const uint32_t m = r32(BS_PTR);
        prev = raw; return ok(m) && r32(m + 0x48u) < 2u && ++polls % 12 < 3 ? B_CROSS : 0u;
    }
    if (!g_on) { prev = raw; return raw; }
    g_pressed.fetch_or(raw & ~prev & (B_LEFT | B_RIGHT | B_UP | B_DOWN | B_CROSS | B_TRI | B_SQUARE | B_CIRCLE | B_START)); prev = raw;
    return 0u;   // (Start would open the replay editor's menu: camera data, "Save data")
}

bool dissidia_watch_reopen() { const bool v = g_reopen; g_reopen = false; return v; }
void dissidia_watch_open(bool back) { if (!back) g_back.clear(); g_scr = Screen{}; g_scr.open = true; g_dl.reset(); if (!http_get("/api/live")) { g_scr.step = 2; g_scr.note = "No spectator server is set (Settings > Network)."; } }
bool dissidia_watch_screen_active() { return g_scr.open; }

int dissidia_watch_screen_frame(uint8_t* rdram, recomp_context* ctx) {
    g_ram = rdram;
    Screen& s = g_scr;
    const uint32_t raw = dissidia_tagteam_raw_pad(), pressed = raw & ~s.prev; s.prev = raw;
    int st = 0, next = 0; std::vector<uint8_t> b; std::string err;
    if (s.step != 2 && http_done(st, b, err, next)) {
        if (s.step == 0 || s.step == 1) {
            if (st == 200) add_items(b, s.step == 0); else s.note = err.empty() ? "The spectator server answered " + std::to_string(st) + "." : "No answer from the spectator server: " + err;
            if (s.step == 0) { s.step = 1; http_get("/api/matches?limit=100"); } else s.step = 2;
        } else {
            auto m = std::make_unique<Match>(); const Item& it = s.items[size_t(s.sel)];
            std::string why = st == 200 && load_records(*m, b) ? read_info(*m) : "The match could not be loaded.";
            if (why.empty() && m->s.ticks.empty()) why = "The match has not started yet.";
            if (!why.empty()) { s.note = why; s.step = 2; }
            else { m->live = it.live; m->ended = !it.live; g_live_id = g_back = it.id; g_live_from = next; g_live_fail = 0; g_m = std::move(m); s.open = false; dissidia_menu_style_clear(); return 1; }
        }
    }
    const int n = int(s.items.size());
    if (s.step == 2 && !g_back.empty()) {
        for (int i = 0; i < n; i++) if (s.items[size_t(i)].id == g_back) s.sel = i;
        std::fprintf(stderr, "[WATCH] back on the list, row %d of %d\n", s.sel + 1, n); g_back.clear();
        if (test().at < test().want.size()) { s.open = false; dissidia_menu_style_clear(); return 2; }   // (the test goes on from the menu)
    }
    if (s.step == 2 || s.step == 1) {
        if (n && (pressed & (B_UP | B_DOWN | B_L | B_R))) { s.sel = (pressed & B_UP) ? (s.sel + n - 1) % n : (pressed & B_DOWN) ? (s.sel + 1) % n : std::clamp(s.sel + ((pressed & B_R) ? kRows : -kRows), 0, n - 1); s.note.clear(); dissidia_menu_play_se(rdram, ctx, 1); }
        if (s.step == 2 && n && ((pressed & B_CROSS) || test_choose())) {
            const Item& it = s.items[size_t(s.sel)];
            if (!it.why.empty()) { s.note = it.why; dissidia_menu_play_se(rdram, ctx, 4); }
            else if (http_get(it.live ? "/api/live/" + it.id + "/replay.bin?from=0" : "/api/matches/" + it.id + "/replay.bin")) { s.step = 3; s.note.clear(); dissidia_menu_play_se(rdram, ctx, 1); }
        }
    }
    if (pressed & B_CIRCLE) {
        dissidia_menu_play_se(rdram, ctx, 2); g_dl.reset();
        if (s.step == 3) s.step = 2; else { s.open = false; dissidia_menu_style_clear(); return 2; }
    }
    std::vector<std::pair<std::string, std::string>> rows; const int top = std::clamp(s.sel - kRows / 2, 0, std::max(0, n - kRows));
    for (int i = top; i < std::min(n, top + kRows); i++) rows.push_back({s.items[size_t(i)].left, s.items[size_t(i)].right});
    const std::string help = !s.note.empty() ? s.note : s.step == 3 ? "Loading the match ..." : s.step < 2 ? "Asking the spectator server ..." : n ? s.items[size_t(s.sel)].why : "No matches yet.";
    dissidia_menu_style_list("WATCH", n ? "Matches  (" + std::to_string(s.sel + 1) + " / " + std::to_string(n) + ")" : "Matches", rows, s.sel - top, help, "Up/Down: match   L/R: page   Cross: watch   Circle: back", (top > 0 ? 1 : 0) | (top + int(rows.size()) < n ? 2 : 0));
    return 0;
}

// FUN_0888A8C8, how a replay battle (mode 9) is left: it opens the replay editor on its save list. A watched match goes back to the start menu, with the list it was
// chosen from open (0x09B6D830: list, row, launch code, "list open"; docs/battle-engine/main-menu.md).
static FuncPtr g_o_leave = nullptr; static bool g_watched = false;
// The save data in memory (save root 0x08BAED38 + 0xF08, docs/research/vcking101/roster-and-save.md): a battle's end pays out PP and counts records. A watched
// match is nobody's battle, so what it changed there is put back before the menu (and its autosave) comes up.
constexpr uint32_t SAVE_AT = 0x08BAED38u + 0xF08u, SAVE_LEN = 0x3ECC8u;
static std::vector<uint8_t> g_save;
static void save_restore() {
    if (g_save.size() != SAVE_LEN) return;
    uint8_t* now = g_ram + psp_off(SAVE_AT); uint32_t n = 0, first = 0;
    for (uint32_t i = 0; i < SAVE_LEN; i++) if (now[i] != g_save[i] && !n++) first = i;
    if (n) gw_memcpy(g_ram, now, g_save.data(), SAVE_LEN);
    std::fprintf(stderr, "[WATCH] save data in memory put back: %u byte(s) differed, the first at +0x%X\n", n, first);
    g_save.clear();
}
static void leave_hook(uint8_t* rdram, recomp_context* ctx) {
    FuncPtr f = g_watched ? psp_dispatch_probe_lookup(0x089E0BDCu) : nullptr;
    if (!f) { g_o_leave(rdram, ctx); return; }
    g_watched = false; g_ram = rdram; save_restore(); g_reopen = !file() && !watch_old();
    w32(0x09B6D830u, 2u); w32(0x09B6D834u, 0u); w32(0x09B6D838u, 0xFFFFFFFFu); w32(0x09B6D83Cu, 1u);
    const recomp_context save = *ctx; ctx->r[4] = static_cast<int32_t>(r32(0x089E75C4u)); ctx->r[5] = 0;
    f(rdram, ctx); *ctx = save;
    std::fprintf(stderr, "[WATCH] back to the start menu\n");
}

bool dissidia_watch_launch(uint8_t* rdram, recomp_context* ctx) {
    g_ram = rdram;
    if (file() && !g_m) {
        std::ifstream in(file(), std::ios::binary); const std::vector<uint8_t> b((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
        auto m = std::make_unique<Match>();
        std::string why = load_records(*m, b) && !m->s.ticks.empty() ? read_info(*m) : "damaged or no recording";
        if (!why.empty()) { std::fprintf(stderr, "[WATCH] FAILED: %s: %s\n", file(), why.c_str()); return false; }
        m->ended = true; g_m = std::move(m);
    }
    if (std::getenv("PSPRECOMP_TEST_WATCH_LOCKED")) {   // test aid: a player who has unlocked no stage (the profile flags behind FUN_088AD574's stage mask)
        const uint32_t at = r32(0x089D726Cu); for (uint32_t f = 0x37Cu; f <= 0x393u; f++) w32(at + f / 32u * 4u, r32(at + f / 32u * 4u) & ~(1u << (f & 31u)));
        const recomp_context in = *ctx; if (FuncPtr m = psp_dispatch_probe_lookup(0x088AD574u)) m(rdram, ctx);
        std::fprintf(stderr, "[WATCH] test: open stages now %08X %08X\n", static_cast<uint32_t>(ctx->r[3]), static_cast<uint32_t>(ctx->r[2])); *ctx = in;
    }
    std::vector<uint8_t> rec;
    if (g_m && g_m->multi()) dissidia_tagteam_watch_begin(fighters(), g_m->ffa);
    if (!g_m || !make_record(rdram, ctx, *g_m, rec) || !dissidia_replay_play_record(rdram, ctx, rec.data())) { std::fprintf(stderr, "[WATCH] FAILED: the battle could not be made\n"); dissidia_tagteam_watch_end(); g_m.reset(); return false; }
    g_starting = g_watched = true; g_ready = false;
    { const uint8_t* at = rdram + psp_off(SAVE_AT); g_save.assign(at, at + SAVE_LEN); }
    if (!g_o_leave && (g_o_leave = psp_dispatch_probe_lookup(0x0888A8C8u))) psp_dispatch_register(0x0888A8C8u, leave_hook);
    std::string who; for (int i = 0; i < fighters(); i++) for (const auto& k : g_m->f[size_t(i)].bodies) who += " " + std::to_string(i) + ":" + std::to_string(k.ch) + "/" + std::to_string(g_m->costume(i, k.ch));
    std::fprintf(stderr, "[WATCH] %s match: fighters (number:char/costume)%s, slots %d and %d, stage %d, %zu ticks, %zu events\n", g_m->live ? "live" : "stored", who.c_str(), g_m->slot[0], g_m->slot[1], g_m->stage, g_m->s.ticks.size(), g_m->s.events.size());
    return true;
}

void dissidia_watch_frame(uint8_t* rdram, recomp_context* ctx) {
    if (!g_starting && !g_on) return;
    g_ram = rdram;
    const uint32_t bs = r32(BS_PTR);
    const bool battle = ok(bs) && r32(0x089DD4C0u) == 1;                              // the battle overlay
    if (g_on && !battle) { std::fprintf(stderr, "[WATCH] left at tick %.0f\n", g_pos); leave_battle(); g_starting = false; g_m.reset(); g_dl.reset(); dissidia_replay_stop(); return; }
    if (g_m) live_poll();
    if (!battle) return;
    const bool fight = r32(bs + 0x48u) == 3 && ok(r32(bs + 56u)) && ok(r32(bs + 60u));
    uint32_t counter = 0; bool pads = false; dissidia_replay_progress(&counter, &pads);
    if (!g_on) {
        if (!fight) return;
        const double start = start_tick();
        static int64_t since = 0;
        if (!g_ready) {
            g_ready = true; since = now_ms(); g_pos = start;
            if (const int st = psp_stage_id(); st != g_m->stage) std::fprintf(stderr, "[WATCH] FAILED: the match was fought on stage %d, stage %d is loaded\n", g_m->stage, st);
            for (Puppet& p : g_p) p = Puppet{}; for (Puppet& p : g_a) p = Puppet{};
            for (uint32_t i = 0; i < 2; i++) {
                const int f = g_m->slot[i]; Puppet& p = g_p[f]; p.actor = r32(bs + 56u + 4u * i); p.ch = g_m->f[size_t(f)].bodies[0].ch;
                const uint32_t as = r32(p.actor + 0x1108u); g_a[f].actor = ok(as) ? as : 0u;
            }
            g_view = g_m->slot[0];
        }
        if (!cast(start, 300) && now_ms() - since < 15000) return;   // the others load; the two stand and wait
        if (!g_scratch) g_scratch = psp_kmem_bump_alloc_named(16, "WATCH_VEC");
        g_on = true; g_starting = g_leaving = false; g_counter = counter; g_pressed = 0; g_bar_until = now_ms() + 6000;
        seek(start);
        g_idx = std::max(0, g_m->s.find(uint32_t(g_pos)));
        hooks(true);
        std::string who; for (int i = 0; i < fighters(); i++) { char t[40]; std::snprintf(t, sizeof t, " %08X/%08X", g_p[i].actor, g_a[i].actor); who += t; }
        std::fprintf(stderr, "[WATCH] puppets (fighter/assist)%s, from tick %.0f\n", who.c_str(), g_pos);
        return;
    }
    {   // Circle / Start leaves; the end of the fight is left after its VICTORY, before the rewards. FUN_0888A8EC = "Return to Creation" in the replay editor's menu
        static int64_t over = 0; const uint32_t ph = r32(bs + 0x48u), b = g_pressed.load();
        if (ph != 4u) over = 0; else if (!over) over = now_ms();
        // (more than two: the rules see nobody fall, so the end of the stream is the end; its last picture stays with the winner's name)
        static int64_t done = 0; const bool end = g_m->multi() && ph == 3u && g_m->ended && !g_paused && g_base >= last_tick();
        if (!end) done = 0; else if (!done) { done = now_ms(); Json j; const int t = Json::parse(g_m->s.end, j) ? j["winner_team"].i(255) : 255; if (std::string w = team_names(t); !w.empty()) { g_banner = "Winner: " + w; g_banner_side = 2; g_banner_until = done + 6000; std::fprintf(stderr, "[WATCH] the stream is over, winner team %d (%s)\n", t, w.c_str()); } }
        const bool go = ph == 3u ? (b & (B_CIRCLE | B_START)) != 0 || (done && now_ms() - done > 6000) : ph == 4u && ((b & (B_CIRCLE | B_START | B_CROSS)) || now_ms() - over > 7000);
        if (go && !g_leaving) {
            g_leaving = true; g_paused = false;
            const recomp_context save = *ctx;
            if (FuncPtr f = psp_dispatch_probe_lookup(0x0888A8ECu)) f(rdram, ctx);
            *ctx = save; std::fprintf(stderr, "[WATCH] leaving at tick %.0f (phase %u)\n", g_pos, ph);
        }
        if (g_leaving) return;
    }
    if (!fight) { if (g_bar_shown && r32(bs + 0x48u) > 3u) { g_bar_shown = false; g_bar_until = g_banner_until = 0; dissidia_layer_job_post(0, [] { ge_draw_set_game_overlay(nullptr, 0, 0); }); } return; }   // the result
    controls();
    const double before = g_pos;
    if (!g_paused) {
        // the replay mode counts one frame per 30 Hz step; a frame drawn between two steps shows the time between two ticks
        const uint32_t d = counter - g_counter; g_counter = counter;
        if (d && d < 100) { g_base += d * double(g_speed); g_pos = g_base; } else g_pos = g_base + 0.5 * g_speed;
        if (g_base > last_tick()) g_base = last_tick();   // the end, or a live stream that has not got further yet
        if (g_pos > last_tick()) g_pos = last_tick();
    } else g_counter = counter;
    g_idx = std::max(0, g_m->s.find(uint32_t(g_pos)));
    cast(g_pos, 150); follow(rdram, ctx);
    events(rdram, ctx, g_speed > 2.f || g_pos - before > 30);
    if (const watch::Ents* e = g_m->s.ents_at(uint32_t(g_pos))) if (const uint32_t b = r32(STAGE_BRV); ok(b)) w32(b + 8u, e->stage_brv);
    overlay();
    if (env_log() && g_err.n >= 600) {
        std::fprintf(stderr, "[WATCH] tick %.0f: %.3f m and %.2f motion ticks off before the correction, %u scripts started, %u motion jumps\n", g_pos, g_err.pos / g_err.n, g_err.mt / g_err.n, g_err.scripts, g_err.late);
        g_err = Err{};
    }
}
