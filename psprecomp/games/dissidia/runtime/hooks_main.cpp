void dissidia_cheats_register();   // cheats.cpp: System > Cheats
void dissidia_credits_register();  // credits.cpp: System > Credits
#include "psp_mark.h"
#include "psp_screenfx.h"
#include "psp_env_hot.h"
#include "psp_memory.h"
#include <string>
std::string dissidia_save_summary(const std::string& dir);   // save_summary.cpp
#include "psp_settings.h"
#include "psp_app_icon_dissidia.h"
#include "psp_splash_art_dissidia.h"
#include "psp_event_loop.h"
#include <cmath>
// games/dissidia/runtime/hooks_main.cpp — Dissidia 012 Duodecim game module.
//
// Overlays. The game keeps one of three flat code+data overlays resident at OVL_BASE (0x089DD4C0): OVL_BATTLE_APP (id
// 1), OVL_MENU_APP (id 2), OVL_EXTRA_APP (id 3), and jumps straight into the window. Each is recompiled as its own
// prefixed function set (games/dissidia/tools/build_overlay.py); the resolver below picks the lookup table by the id
// word at the window head.

#include "psp_game_module.h"
#include "hle/psp_hle.h"
#include "hle/psp_hle_kernel.h"   // psp_kernel_check_callbacks
#include "recomp.h"   // psp_mem_read
#include "../../../runtime/src/hle/psp_savemgr.h"
#include <string>
#include <vector>
#include <cstdint>
float dissidia_battle_age();   // framerate.cpp: ticks (1/60 s) since the battle started running
#include <cstdio>
#include <cstdlib>
#include <cstring>
void dissidia_sound3d_install();   // sound3d.cpp
void dissidia_pose_install();      // pose_blend.cpp
void dissidia_skin_hits_install(); // skin_hits.cpp
void dissidia_register_reflectivity();   // refl_materials.cpp
void dissidia_register_relief();         // relief_materials.cpp
void dissidia_register_stage_meshes();   // stage_meshes.cpp
void dissidia_register_live_stages();    // stage_live.cpp

extern FuncPtr dissidia_ovl_battle_lookup(uint32_t vaddr);
extern FuncPtr dissidia_ovl_menu_lookup(uint32_t vaddr);
extern FuncPtr dissidia_ovl_extra_lookup(uint32_t vaddr);
extern void ovl_battle_init_dispatch_table();
extern void ovl_menu_init_dispatch_table();
extern void ovl_extra_init_dispatch_table();

// LIBSUPPREACC.PRX (scesupPreAcc_library): a relocatable Square Enix support module in USRDIR/DATA/MODULE, loaded with
// sceKernelLoadModule. It is recompiled as its own set (build_overlay.py --module) rebased to SUPACC_BASE; we load its
// data sections, bind its import stubs and point the EBOOT's scesupPreAcc stubs at its exports.
extern FuncPtr supacc_lookup(uint32_t vaddr);
extern void supacc_init_dispatch_table();
extern void supacc_init_data_sections(uint8_t* rdram);
extern "C" {
extern const RecompNidStub supacc_nid_stubs[];
extern const int supacc_nid_stub_count;
}

// hooks_io.cpp: PSPRECOMP_MODS loose-file overrides of PACKAGE.BIN entries.
extern void dissidia_install_mod_io();
extern void dissidia_transfer_apply_pending();   // mod_transfer.cpp
extern void dissidia_index_install();
// savedata_theme.cpp: Load/Save dialog drawn from the game's own menu textures.
extern void dissidia_install_savedata_theme();
// hooks_models.cpp: battle model staging budget (PSPRECOMP_MODEL_BUDGET, mods larger than the retail files).
extern void dissidia_models_install();
// roster.cpp: extra roster slots (charId 34) by data patching (see docs/roster.md).
extern void dissidia_roster_init(uint8_t* rdram);
extern void dissidia_saveguard_init();
extern void dissidia_roster_boot_patch(uint8_t* rdram);
extern void dissidia_roster_grid_install();
extern void dissidia_wpnp_install();
extern void dissidia_loader_guard_install();
extern void dissidia_acoslog_install();
extern void dissidia_net_packs_install();
// camera.cpp: analogue right-stick battle camera.
extern void dissidia_camera_install(uint8_t* rdram);
extern void dissidia_menu_settings_install(uint8_t* rdram);
extern void dissidia_labyrinth_log_install(uint8_t* rdram);
extern void dissidia_tagteam_menu_install(uint8_t* rdram);   // tagteam_menu.cpp: Group Battle setup screen marks (CPU picks)
extern void dissidia_discord_install(uint8_t* rdram);   // discord_presence.cpp
extern void dissidia_spectate_install(uint8_t* rdram);   // spectate.cpp
extern void dissidia_tagteam_install(uint8_t* rdram);
extern void dissidia_tagteam_frame(uint8_t* rdram, recomp_context* ctx);   // tagteam.cpp: the swap's safe point, once per scene tick
// direct_battle.cpp: test-only, skips the menus (PSPRECOMP_TEST_DIRECT_BATTLE=1).
extern void dissidia_direct_battle_install(uint8_t* rdram);
extern void dissidia_load_wait_install();   // load_wait.cpp
extern void dissidia_native_fns_install();   // native_fns.cpp
extern void dissidia_tagteam_install(uint8_t* rdram);
// input.cpp: continuous analogue stick direction (the game's own processing is 8-way).
extern void dissidia_input_install(uint8_t* rdram);
extern void dissidia_replay_walk_install(uint8_t* rdram);
extern void dissidia_button_prompts_install();
extern void dissidia_comm_battle_install(uint8_t* rdram);
extern void dissidia_rollback_install(uint8_t* rdram);
extern void dissidia_retail_trace_install(uint8_t* rdram);   // retail_trace.cpp
// framerate.cpp: native 60 Hz battle logic (PSPRECOMP_FPS / settings menu).
extern void dissidia_framerate_install(uint8_t* rdram);
extern void dissidia_rbj_install(uint8_t* rdram);
// xdelta_mods.cpp: recompiled code of installed xdelta (ISO patch) mods.
extern void dissidia_xmods_install();
extern void dissidia_modinfo_install();   // xmod_fingerprint.cpp
extern bool dissidia_retail_gate();   // hooks_io.cpp: PPSSPP-compatible mode, Extras off: no gameplay mods this run
extern void dissidia_xmods_boot_patch(uint8_t* rdram);
extern FuncPtr dissidia_xmod_dynamic_lookup(uint32_t vaddr);
extern FuncPtr dissidia_xmod_changed_code(uint32_t vaddr);
extern void dissidia_xmods_watch_begin(uint8_t* rdram);
extern void dissidia_xmods_watch_boot();
extern void dissidia_xmods_overlay_loaded(int ovl);
extern void dissidia_netplay_install(uint8_t* rdram);

bool dissidia_player_pos(float* P);   // camera.cpp
int dissidia_fighter_places(float* xyz, int max);   // framerate.cpp
void psp_grass_set_walkers(int (*fn)(float* xyz, int max));   // psp_grass.h
std::string dissidia_mark_info();     // discord_presence.cpp
int dissidia_ex_cores(float (*P)[3], int max);   // framerate.cpp

namespace {

constexpr uint32_t OVL_BASE = 0x089DD4C0u;
constexpr uint32_t OVL_END  = 0x08B63170u;
constexpr uint32_t SUPACC_BASE = 0x0B800000u;   // --load-base used for analysis_supacc.json

// scesupPreAcc exports (NID -> offset from module base, from .rodata.sceResident)
// and the EBOOT's import stub for each (from analysis.json imports[]).
struct SupaccBinding { uint32_t nid; uint32_t export_off; uint32_t eboot_stub; };
constexpr SupaccBinding k_supacc[] = {
    { 0x110E318Bu, 0x60Cu, 0x089C5D10u },
    { 0x13AE25B3u, 0x804u, 0x089C5D18u },
    { 0x28C5F696u, 0xEE0u, 0x089C5D20u },
    { 0x2EC3F4D9u, 0x370u, 0x089C5D28u },
    { 0x348BA3E2u, 0x24Cu, 0x089C5D30u },
    { 0x86DEBD66u, 0x160u, 0x089C5D38u },
    { 0xA0EAF444u, 0x6B0u, 0x089C5D40u },
    { 0xB03FF882u, 0xA28u, 0x089C5D48u },
};

uint8_t* g_rdram = nullptr;
uint32_t g_last_id = 0;

constexpr uint32_t SUPACC_END = SUPACC_BASE + 0x10000u;

FuncPtr dissidia_overlay_resolver(uint32_t vaddr) {
    // LIBSUPPREACC's own internal indirect calls (function-pointer tables)
    // land here too: its set is not in the EBOOT dispatch map.
    if (vaddr >= SUPACC_BASE && vaddr < SUPACC_END) return supacc_lookup(vaddr);
    // code an xdelta mod loaded into the heap at run time (xdelta_mods.cpp)
    if (vaddr >= OVL_END) if (FuncPtr f = dissidia_xmod_dynamic_lookup(vaddr)) return f;
    if (vaddr < OVL_BASE) return dissidia_xmod_changed_code(vaddr);   // EBOOT code an xdelta mod changed
    if (vaddr >= OVL_END || !g_rdram) return nullptr;
    uint32_t id;
    std::memcpy(&id, g_rdram + psp_off(OVL_BASE), 4);
    if (id != g_last_id) {
        std::fprintf(stderr, "[OVL] resident overlay id=%u (%s)\n", id,
                     id == 1 ? "battle" : id == 2 ? "menu" : id == 3 ? "extra" : "?");
        g_last_id = id;
        dissidia_xmods_overlay_loaded((int)id);   // xdelta mods: functions of it that differ from the compiled code
    }
    FuncPtr fn = nullptr;   // (the lookups put an xdelta mod's version first: xdelta_mods.cpp)
    switch (id) {
        case 1: fn = dissidia_ovl_battle_lookup(vaddr); break;
        case 2: fn = dissidia_ovl_menu_lookup(vaddr); break;
        case 3: fn = dissidia_ovl_extra_lookup(vaddr); break;
        default: break;
    }
    if (!fn) fn = dissidia_xmod_changed_code(vaddr);   // code an xdelta mod added that nothing compiled covers
    static int logged = 0;
    if (logged < 40 || !fn) {
        if (logged < 40 || (logged < 400 && !fn)) {
            std::fprintf(stderr, "[OVL] resolve 0x%08X (id %u) -> %s\n", vaddr, id, fn ? "ok" : "MISSING");
            logged++;
        }
    }
    return fn;
}


// FUN_08A50154 (battle overlay) returns the burster of Feral Chaos' battlefield (*0x08A50568, +4). The forced entry at
// its delay slot 0x08A50160 (overlay_battle.toml) cuts the function before `lw v0, 4(a0)`, so Nexus Ultimus never
// started. This provides the same code, for the battle overlay only (other overlays use the address for something
// else).
static void dissidia_feral_field_burster(uint8_t* rdram, recomp_context* ctx) {
    static const bool old = ENV_HOT("PSPRECOMP_TAGTEAM_REGNUM_OLD") != nullptr;
    uint32_t id; std::memcpy(&id, rdram + psp_off(OVL_BASE), 4);
    if (old || id != 1) { if (FuncPtr f = dissidia_overlay_resolver(0x08A50154u)) f(rdram, ctx); return; }
    ctx->r[4] = static_cast<int32_t>(psp_mem_read<uint32_t>(rdram, 0x08A50568u));
    ctx->r[2] = static_cast<int32_t>(psp_mem_read<uint32_t>(rdram, static_cast<uint32_t>(ctx->r[4]) + 4u));
}

// Story-intro movie wait (data/movie/LOP.pmf). The talk-event script VM (FUN_088E150C) blocks until
// FUN_088EA530(movie_obj) reports that the movie clock (movie_obj+0x48, float seconds) passed 2.0. There is no sceMpeg
// decode, so the clock stays 0.0; an idle movie object (state word 0) therefore counts as "wait satisfied" and the
// movie is skipped.
void dissidia_movie_time_wait(uint8_t* rdram, recomp_context* ctx) {
    uint32_t obj = static_cast<uint32_t>(ctx->r[4]);
    uint32_t state = psp_mem_read<uint32_t>(rdram, obj);
    uint32_t bits = psp_mem_read<uint32_t>(rdram, obj + 0x48);
    float t; std::memcpy(&t, &bits, 4);
    bool done = (t > 2.0f) || state == 0;
    static bool logged = false;
    if (done && state == 0 && !logged) {
        std::fprintf(stderr, "[MOVIE] idle movie object 0x%08X: treating 0x088EA530 wait as satisfied (movie skipped)\n", obj);
        logged = true;
    }
    ctx->r[2] = done ? 1 : 0;
}

// Talk-event timeline. Script waits (FUN_088E150C: "0 < entry[1] and scene+0x13A4 < entry[1]") are keyed to the movie
// clock movie_obj+0x48 (movie_obj = scene+0x135C). With the movie skipped it stays 0.0, so before each scene tick, if
// the movie object is idle (state 0), the clock is pinned far in the future.
FuncPtr g_orig_scene_tick = nullptr;
void dissidia_scene_tick(uint8_t* rdram, recomp_context* ctx) {
    dissidia_tagteam_frame(rdram, ctx);
    uint32_t scene = static_cast<uint32_t>(ctx->r[4]);
    uint32_t movie = scene + 0x135Cu;
    if (psp_mem_read<uint32_t>(rdram, movie) == 0) {
        const float big = 1.0e9f;
        uint32_t bits; std::memcpy(&bits, &big, 4);
        psp_mem_write<uint32_t>(rdram, movie + 0x48, bits);
    }
    g_orig_scene_tick(rdram, ctx);
}

// Debug aid (PSPRECOMP_TRACE_DRAWARRAY=<n>): log the first n non-through calls
// of the engine's sceGuDrawArray equivalent (FUN_089A0520: r4=prim, r5=vtype,
// r6=count, r7=indices, r8=vertices) to see which pointers the engine passes.
FuncPtr g_orig_drawarray = nullptr;
int g_drawarray_left = 0;
int g_drawarray_skip = 0;
void dissidia_drawarray_trace(uint8_t* rdram, recomp_context* ctx) {
    uint32_t vtype = static_cast<uint32_t>(ctx->r[5]);
    if (g_drawarray_left > 0 && !(vtype & 0x800000u) && g_drawarray_skip-- <= 0) {
        g_drawarray_left--;
        std::fprintf(stderr, "[DRAWARRAY] prim=%u vtype=0x%06X count=%u idx=0x%08X verts=0x%08X ra=0x%08X\n",
            (unsigned)(ctx->r[4] & 7), vtype, (unsigned)ctx->r[6], (unsigned)ctx->r[7], (unsigned)ctx->r[8],
            (unsigned)ctx->r[31]);
    }
    g_orig_drawarray(rdram, ctx);
}

// Debug aid (PSPRECOMP_TRACE_CALLS=hexaddr,hexaddr,...): log (first 40 calls
// each) the entry registers a0..a5 and ra of up to 8 guest functions.
constexpr int kMaxTraceCalls = 8;
uint32_t g_tc_addr[kMaxTraceCalls];
FuncPtr g_tc_orig[kMaxTraceCalls];
int g_tc_count[kMaxTraceCalls];
template <int I>
void dissidia_trace_call(uint8_t* rdram, recomp_context* ctx) {
    static const bool vram_only = ENV_HOT("PSPRECOMP_TRACE_CALLS_VRAM") != nullptr;
    const uint32_t a0 = static_cast<uint32_t>(ctx->r[4]) & 0x0FFFFFFFu;
    const bool in_vram = a0 >= 0x04000000u && a0 < 0x04800000u;
    if ((!vram_only || in_vram) && g_tc_count[I]++ < 400) {
        std::fprintf(stderr, "[CALL 0x%08X #%d] a0=%08X a1=%08X a2=%08X a3=%08X t0=%08X t1=%08X ra=%08X\n",
            g_tc_addr[I], g_tc_count[I], (unsigned)ctx->r[4], (unsigned)ctx->r[5], (unsigned)ctx->r[6],
            (unsigned)ctx->r[7], (unsigned)ctx->r[8], (unsigned)ctx->r[9], (unsigned)ctx->r[31]);
    }
    g_tc_orig[I](rdram, ctx);
}
using TraceFn = void (*)(uint8_t*, recomp_context*);
const TraceFn k_trace_fns[kMaxTraceCalls] = {
    dissidia_trace_call<0>, dissidia_trace_call<1>, dissidia_trace_call<2>, dissidia_trace_call<3>,
    dissidia_trace_call<4>, dissidia_trace_call<5>, dissidia_trace_call<6>, dissidia_trace_call<7>};


// Debug aid (PSPRECOMP_TRACE_POOL=1): log model-pool sizing (FUN_089AB938) and
// allocation (FUN_089ABA0C) for sub-pool kind 1 (macros + vertex buffers).
FuncPtr g_orig_pool_size = nullptr, g_orig_pool_alloc = nullptr, g_orig_pool_build = nullptr;
int g_pool_log = 0;
void dissidia_pool_size(uint8_t* rdram, recomp_context* ctx) {
    uint32_t pool = (uint32_t)ctx->r[4], kind = (uint32_t)ctx->r[5], al = (uint32_t)ctx->r[6], sz = (uint32_t)ctx->r[7];
    g_orig_pool_size(rdram, ctx);
    if (kind == 1 && g_pool_log < 300) { g_pool_log++;
        std::fprintf(stderr, "[POOLSZ] pool=%08X kind=%u al=%u size=%u (0x%X) ra=%08X\n", pool, kind, al, sz, sz, (unsigned)ctx->r[31]); }
}
void dissidia_pool_alloc(uint8_t* rdram, recomp_context* ctx) {
    uint32_t pool = (uint32_t)ctx->r[4], kind = (uint32_t)ctx->r[5], al = (uint32_t)ctx->r[6], sz = (uint32_t)ctx->r[7];
    uint32_t rem = 0;
    if (pool && kind == 1) { uint32_t cls = al <= 4 ? 3 : (al <= 16 ? 2 : (al < 65 ? 1 : 0));
        rem = psp_mem_read<uint32_t>(rdram, pool + (kind * 4 + cls) * 4 + 0xc); }
    g_orig_pool_alloc(rdram, ctx);
    if (kind == 1 && g_pool_log < 300) { g_pool_log++;
        std::fprintf(stderr, "[POOLAL] pool=%08X kind=%u al=%u size=%u rem_before=%u -> %08X\n", pool, kind, al, sz, rem, (unsigned)ctx->r[2]); }
}
void dissidia_pool_build(uint8_t* rdram, recomp_context* ctx) {
    uint32_t pool = (uint32_t)ctx->r[4];
    if (g_pool_log < 300) { g_pool_log++;
        uint32_t w[28]; for (int i = 0; i < 28; i++) w[i] = psp_mem_read<uint32_t>(rdram, pool + i * 4);
        std::fprintf(stderr, "[POOLBLD-pre] pool=%08X sizes:", pool);
        for (int i = 3; i < 19; i++) std::fprintf(stderr, " %X", w[i]);
        std::fprintf(stderr, " | flag089DAF0B=%u\n", psp_mem_read<uint8_t>(rdram, 0x089DAF0Bu)); }
    g_orig_pool_build(rdram, ctx);
    if (g_pool_log < 300) {
        std::fprintf(stderr, "[POOLBLD] ret=%u arenas:", (unsigned)ctx->r[2]);
        for (int i = 0; i < 3; i++) std::fprintf(stderr, " %08X", psp_mem_read<uint32_t>(rdram, pool + i * 4));
        std::fprintf(stderr, " ptrs:");
        for (int i = 19; i < 23; i++) std::fprintf(stderr, " %08X", psp_mem_read<uint32_t>(rdram, pool + i * 4));
        std::fprintf(stderr, "\n"); }
}


// Debug aid (PSPRECOMP_TRACE_BONE=1): dump inputs/outputs of FUN_089B2974 (skeleton matrix builder).
FuncPtr g_orig_bone = nullptr;
int g_bone_log = 0;
static void bone_dump(uint8_t* rdram, uint32_t base, const char* tag, int idx) {
    auto f = [&](uint32_t o){ uint32_t u = psp_mem_read<uint32_t>(rdram, base + o); float v; std::memcpy(&v, &u, 4); return v; };
    std::fprintf(stderr, "[BONE] %s b%d @%08X q=%g %g %g %g | s80=%g %g %g %g | s112=%g %g %g %g | M=%g %g %g %g / %g %g %g %g / %g %g %g %g / %g %g %g %g\n", tag, idx, base,
        f(96),f(100),f(104),f(108), f(80),f(84),f(88),f(92), f(112),f(116),f(120),f(124),
        f(128),f(132),f(136),f(140), f(144),f(148),f(152),f(156), f(160),f(164),f(168),f(172), f(176),f(180),f(184),f(188));
}
void dissidia_bone_trace(uint8_t* rdram, recomp_context* ctx) {
    uint32_t node = (uint32_t)ctx->r[4];
    uint32_t b = node ? psp_mem_read<uint32_t>(rdram, node + 12) : 0;
    uint32_t n = node ? psp_mem_read<uint16_t>(rdram, node + 32) : 0;
    bool log = b && g_bone_log < 12;
    if (log) { g_bone_log++;
        std::fprintf(stderr, "[BONE] call node=%08X base=%08X nbones=%u flags=%08X\n", node, b, n, psp_mem_read<uint32_t>(rdram, node + 48));
        for (uint32_t i = 0; i < n && i < 3; i++) bone_dump(rdram, b + 256 * i, "pre ", i); }
    g_orig_bone(rdram, ctx);
    if (log) for (uint32_t i = 0; i < n && i < 3; i++) bone_dump(rdram, b + 256 * i, "post", i);
}

// Debug aid (PSPRECOMP_TRACE_ATAN=1): log FUN_089A457C (VFPU atan2) args/result.
FuncPtr g_orig_atan = nullptr; int g_atan_log = 0, g_atan_bad = 0;
void dissidia_atan_trace(uint8_t* rdram, recomp_context* ctx) {
    float a = ctx->f[12], b = ctx->f[13];
    g_orig_atan(rdram, ctx);
    float r = ctx->f[0];
    bool bad = !std::isfinite(r);
    static const int atan_max = std::atoi(ENV_HOT("PSPRECOMP_TRACE_ATAN") ? ENV_HOT("PSPRECOMP_TRACE_ATAN") : "20") > 1 ? std::atoi(ENV_HOT("PSPRECOMP_TRACE_ATAN")) : 20;
    if ((g_atan_log < atan_max) || (bad && g_atan_bad < 30)) { g_atan_log++; if (bad) g_atan_bad++;
        std::fprintf(stderr, "[ATAN] f12=%g f13=%g -> f0=%g%s ra=%08X\n", a, b, r, bad ? " BAD" : "", (unsigned)ctx->r[31]); }
}

// Menu-overlay completion callbacks that the recompiled overlay set does not contain (no function boundary was found
// for them: tiny leaf functions reached only through a callback pointer, so the call from FUN_088740DC ended in a
// LOOKUP_MISS and the main menu never accepted input). 0x089E0A88: scene->flags(+4) |= 4 and 0x089E0AA4: |= 2, where
// scene = *(*(0x089E75C4) + 0x140).
template <uint32_t BIT>
void dissidia_menu_flag_cb(uint8_t* rdram, recomp_context* ctx) {
    uint32_t holder = psp_mem_read<uint32_t>(rdram, 0x089E75C4u);
    uint32_t obj = psp_mem_read<uint32_t>(rdram, holder + 0x140u);
    psp_mem_write<uint32_t>(rdram, obj + 4u, psp_mem_read<uint32_t>(rdram, obj + 4u) | BIT);
    (void)ctx;
}

extern "C" void psp_savedata_set_shared_ids(const char* const* ids, int n);
extern "C" void psp_savedata_add_shared_group(const char* const* ids, int n);
static uint8_t* g_stage_ram = nullptr;
// The battle overlay is loaded (OVL_BASE word == 1) and the stage id word of the battle setup is valid; found by diffing RAM across stages.
static int dissidia_stage_id() {
    if (!g_stage_ram) return -1;
    if (psp_mem_read<uint32_t>(g_stage_ram, 0x089DD4C0u) != 1u) return -1;
    return int(psp_mem_read<uint32_t>(g_stage_ram, 0x08B98854u));
}
// Battle music loops. A battle can run far longer than the retail 1v1 and some tracks (U_URACHOAS, 7:21) are played
// once by the game, so during a running battle a long (>= 60 s: no jingles, results, events) streamed track with loop
// info loops. PSPRECOMP_BGM_LOOP=0: off.
static bool bgm_loop_policy(int endSample, int) {
    static const bool off = ENV_HOT("PSPRECOMP_BGM_LOOP") && std::atoi(ENV_HOT("PSPRECOMP_BGM_LOOP")) == 0;
    return !off && dissidia_battle_age() > 0.f && endSample >= 60 * 44100;
}
// Streamed music (fights, some menus) is refilled by the sound task on the game thread, one step a frame: FUN_088A0098. The settings menu
// holds that thread, so the 98 KB buffer ran dry after about 6 s and the track played silence. While the menu is open that one step goes on.
// PSPRECOMP_PAUSE_MUSIC_OLD=1: off.
static FuncPtr g_bgm_step = nullptr;
static thread_local bool t_bgm_thread = false;   // this guest thread runs the sound task (a loading thread can be parked too)
static void bgm_step(uint8_t* rdram, recomp_context* ctx) { t_bgm_thread = true; g_bgm_step(rdram, ctx); }
static void bgm_pause_tick(uint8_t* rdram, recomp_context* ctx) {
    static const bool old = ENV_HOT("PSPRECOMP_PAUSE_MUSIC_OLD") != nullptr;
    if (old || !t_bgm_thread || psp_mem_read<uint32_t>(rdram, 0x089D6C50u) == 0u) return;   // the streamer's state: 0 = nothing plays, 4 = a track is streaming
    const recomp_context saved = *ctx;
    ctx->r[29] = static_cast<int32_t>(saved.r[29] - 256);
    g_bgm_step(rdram, ctx);
    psp_kernel_check_callbacks(rdram, ctx);   // the read's completion callback hands the data to the decoder
    *ctx = saved;
}
void dissidia_register_hooks(uint8_t* rdram) {
    dissidia_cheats_register();   // System > Cheats
    dissidia_credits_register();  // System > Credits (credits.cpp)
    g_stage_ram = rdram;
    psp_savemgr::set_summary_hook(dissidia_save_summary);   // the cloud conflict screen compares saves by it
    psp_atrac_set_loop_policy(bgm_loop_policy);
    if ((g_bgm_step = psp_dispatch_probe_lookup(0x088A0098u))) { psp_dispatch_register(0x088A0098u, bgm_step); psp_settings_set_pause_tick(bgm_pause_tick); }
    psp_set_stage_id_provider(dissidia_stage_id);
    dissidia_register_reflectivity();
    dissidia_register_relief();
    dissidia_register_stage_meshes();
    dissidia_register_live_stages();
    psp_mark_set_info(dissidia_mark_info);
    psp_set_player_pos_provider(dissidia_player_pos);
    psp_grass_set_walkers(dissidia_fighter_places);
    psp_set_pickup_lights_provider(dissidia_ex_cores);
    psp_settings_add_debug_toggle({"Light Editor", "Stage light editor (debug)\nShows a marker at every stage light and turns on the editing keys: F6 adds a light, F7 removes the selected one, J/L I/K U/O move it. Needs Ray-Traced Shadows. The lights and the full key list are in stage_lights.txt in the game folder. This session only.",
                                   +[]() { return psp_stage_light_edit_get(); }, +[](bool on) { psp_stage_light_edit_set(on); }});
    // One save set for every region: the shared list of Dissidia 012 IDs (psp_savemgr::dissidia012_ids).
    {
        std::vector<const char*> ids;
        for (const std::string& id : psp_savemgr::dissidia012_ids()) ids.push_back(id.c_str());
        psp_savedata_set_shared_ids(ids.data(), (int)ids.size());
        // the first Dissidia's regions are one set too: the New Game "Transfer save data" asks for ULUS10437 whatever the disc
        std::vector<const char*> d1;
        for (const std::string& id : psp_savemgr::dissidia1_ids()) d1.push_back(id.c_str());
        psp_savedata_add_shared_group(d1.data(), (int)d1.size());
    }
    psp_set_window_title("Dissidia 012 Duodecim Final Fantasy");
    psp_set_window_icon(k_app_icon_rgba, k_app_icon_w, k_app_icon_h);
    psp_set_splash_art(k_splash_icon_rgba, k_splash_icon_w, k_splash_icon_h, k_splash_text_a, k_splash_text_w, k_splash_text_h);
    dissidia_transfer_apply_pending();   // mods received in the last run (Share Mods), before anything reads the mods folder
    dissidia_native_fns_install();    // native_fns.cpp: the copy / fill loops and the model library's chunk search; first, so that a mod's version of one of them replaces it
    dissidia_xmods_install();    // xdelta mods' code first (also in PPSSPP-compatible mode: an ISO patch is the patched disc a PPSSPP player runs; mod_roots lists nothing else there): the hooks below wrap the mod's version (xdelta_mods.cpp)
    dissidia_modinfo_install();    // game-data fingerprint of the ISO patch mods (runs on its own thread; xmod_fingerprint.cpp)
    dissidia_sound3d_install();    // directions for 5.1 speakers (sound3d.cpp)
    psp_dispatch_register(0x089E0A88u, dissidia_menu_flag_cb<4>);
    psp_dispatch_register(0x089E0AA4u, dissidia_menu_flag_cb<2>);
    dissidia_index_install();    // package-index buffer relocation (hooks_index.cpp); before the first build
    dissidia_install_mod_io();   // loose-file mods (hooks_io.cpp)
    dissidia_install_savedata_theme();   // savedata dialog theme (savedata_theme.cpp)
    dissidia_models_install();   // model staging budget (hooks_models.cpp)
    dissidia_roster_init(rdram); // extra roster slots (roster.cpp)
    dissidia_saveguard_init();   // keeps the save's character records from being damaged by tag / FFA code (saveguard.cpp)
    dissidia_wpnp_install();     // battle.bin wpnp table bigger than its retail buffer (roster.cpp)
    dissidia_loader_guard_install();   // one file request at a time (loader_guard.cpp)
    dissidia_acoslog_install();  // PSPRECOMP_TT_ACOSLOG=1 diagnostic (ttprof.cpp)
    if (!dissidia_retail_gate()) dissidia_net_packs_install();   // verified packs from online players (net_packs.cpp)
    if (ENV_HOT("PSPRECOMP_TRACE_ATAN")) { g_orig_atan = psp_dispatch_probe_lookup(0x089A457Cu); if (g_orig_atan) psp_dispatch_register(0x089A457Cu, dissidia_atan_trace); }
    if (ENV_HOT("PSPRECOMP_TRACE_BONE")) { g_orig_bone = psp_dispatch_probe_lookup(0x089B2974u); if (g_orig_bone) psp_dispatch_register(0x089B2974u, dissidia_bone_trace); }
    if (ENV_HOT("PSPRECOMP_TRACE_POOL")) {
        g_orig_pool_size = psp_dispatch_probe_lookup(0x089AB938u); g_orig_pool_alloc = psp_dispatch_probe_lookup(0x089ABA0Cu); g_orig_pool_build = psp_dispatch_probe_lookup(0x089ABD28u);
        if (g_orig_pool_size) psp_dispatch_register(0x089AB938u, dissidia_pool_size);
        if (g_orig_pool_alloc) psp_dispatch_register(0x089ABA0Cu, dissidia_pool_alloc);
        if (g_orig_pool_build) psp_dispatch_register(0x089ABD28u, dissidia_pool_build);
    }
    g_rdram = rdram;
    if (const char* e = ENV_HOT("PSPRECOMP_TRACE_CALLS")) {
        int n = 0;
        const char* p = e;
        while (*p && n < kMaxTraceCalls) {
            char* end = nullptr;
            uint32_t a = static_cast<uint32_t>(std::strtoul(p, &end, 16));
            if (end == p) break;
            g_tc_addr[n] = a;
            g_tc_orig[n] = psp_dispatch_probe_lookup(a);
            if (g_tc_orig[n]) { psp_dispatch_register(a, k_trace_fns[n]); n++; }
            p = (*end == ',') ? end + 1 : end;
            if (*end != ',') break;
        }
    }
    if (const char* e = ENV_HOT("PSPRECOMP_TRACE_DRAWARRAY")) {
        g_drawarray_left = std::atoi(e);
        if (const char* k = ENV_HOT("PSPRECOMP_TRACE_DRAWARRAY_SKIP")) g_drawarray_skip = std::atoi(k);
        g_orig_drawarray = psp_dispatch_probe_lookup(0x089A0520u);
        if (g_orig_drawarray) psp_dispatch_register(0x089A0520u, dissidia_drawarray_trace);
    }
    psp_dispatch_register(0x088EA530u, dissidia_movie_time_wait);
    g_orig_scene_tick = psp_dispatch_probe_lookup(0x088E0F14u);   // must precede register
    if (g_orig_scene_tick) psp_dispatch_register(0x088E0F14u, dissidia_scene_tick);
    ovl_battle_init_dispatch_table();
    ovl_menu_init_dispatch_table();
    ovl_extra_init_dispatch_table();
    psp_dispatch_set_overlay_resolver(dissidia_overlay_resolver);
    psp_dispatch_register(0x08A50154u, dissidia_feral_field_burster);   // Regnum Dei's burster query (above)
    dissidia_roster_grid_install();   // wraps overlay functions: needs the overlay dispatch tables
    dissidia_direct_battle_install(rdram);  // direct_battle.cpp
    dissidia_load_wait_install();    // load_wait.cpp: PSPRECOMP_LOAD_TURBO=1
    dissidia_tagteam_install(rdram);  // tagteam.cpp (2 v 2 battles, experimental)
    dissidia_camera_install(rdram);   // camera.cpp (wraps a battle-overlay function too)
    dissidia_labyrinth_log_install(rdram);   // labyrinth_log.cpp: [LABY] diagnostic log
    dissidia_menu_settings_install(rdram);   // menu_settings.cpp: Settings entries in the title / start menu / pause menu
    dissidia_tagteam_menu_install(rdram);    // tagteam_menu.cpp: Communications Mode tag team: CPU picks on the Group Battle setup screen
    dissidia_discord_install(rdram);         // discord_presence.cpp: Discord Rich Presence
    dissidia_spectate_install(rdram);        // spectate.cpp: spectator-site publisher (online matches only)
    dissidia_input_install(rdram);    // input.cpp
    dissidia_replay_walk_install(rdram);   // replay_walk.cpp: Battle Replays keep the analogue walk
    dissidia_button_prompts_install();   // button_prompts.cpp: the game's button symbols in the controller's style
    dissidia_comm_battle_install(rdram);   // comm_battle.cpp: online battles on our pad link
    dissidia_pose_install();   // pose_blend.cpp: PSPRECOMP_POSE_LOG=1
    dissidia_skin_hits_install();   // skin_hits.cpp: hits read the disc's bones, whatever costume is worn
    dissidia_retail_trace_install(rdram);  // retail_trace.cpp: PSPRECOMP_RETAIL_TRACE=1 per-frame battle trace (pad link off)
    dissidia_rbj_install(rdram);         // rb_journal.cpp: the native task runner (the write journal's per-task maps). FIRST on the runner:
                                         // framerate.cpp's task_run_hook and rollback.cpp's root hook wrap it (installed after it, they call it)
    dissidia_framerate_install(rdram);   // framerate.cpp (wraps a battle-overlay function too)
    dissidia_netplay_install(rdram);     // netplay.cpp: the lock-step battle's input delay and desync check
    dissidia_rollback_install(rdram);    // rollback.cpp: rollback netcode (PSPRECOMP_ROLLBACK=1)

    supacc_init_dispatch_table();
    supacc_init_data_sections(rdram);
    psp_hle_bind_stub_table(supacc_nid_stubs, supacc_nid_stub_count);
    int bound = 0;
    for (const auto& b : k_supacc) {
        FuncPtr fn = supacc_lookup(SUPACC_BASE + b.export_off);
        if (fn) { psp_dispatch_register(b.eboot_stub, fn); bound++; }
        else std::fprintf(stderr, "[SUPACC] no function at export 0x%08X (NID 0x%08X)\n", SUPACC_BASE + b.export_off, b.nid);
    }
    std::fprintf(stderr, "[SUPACC] LIBSUPPREACC loaded at 0x%08X; %d/8 exports bound to EBOOT stubs\n", SUPACC_BASE, bound);
    std::fprintf(stderr, "[OVL] overlay resolver installed (window 0x%08X..0x%08X)\n", OVL_BASE, OVL_END);
}

void dissidia_on_boot_context(uint8_t* rdram, recomp_context* /*ctx*/) {
    dissidia_xmods_watch_begin(rdram);   // the EBOOT as compiled, before an xdelta mod's bytes go in
    dissidia_xmods_boot_patch(rdram);    // EBOOT data is initialised by now: xdelta mods' byte changes first
    dissidia_xmods_watch_boot();
    dissidia_roster_boot_patch(rdram);
}
void dissidia_on_thread_start(uint8_t* /*rdram*/, uint32_t /*k0_addr*/) {}

// A 3v3 with everybody fighting on the Phantom Train (stage list index 17), the slowest of the stages (docs/GRAPHICS.md "Quality presets").
const char* const k_benchmark[] = {
    "PSPRECOMP_TEST_FAST_BOOT=1", "PSPRECOMP_TAGTEAM_SPLOBBY_OFF=1", "PSPRECOMP_TEST_FB_CPU=22", "PSPRECOMP_TEST_FB_STAGE=17", "PSPRECOMP_TEST_PLAYER_CHAR=15",
    "PSPRECOMP_TAGTEAM=1", "PSPRECOMP_TAGTEAM_3V3=1", "PSPRECOMP_TAGTEAM_CLONES=1", "PSPRECOMP_TAGTEAM_PARTNER_CHAR=31", "PSPRECOMP_TAGTEAM_ENEMY2_CHAR=27",
    "PSPRECOMP_TAGTEAM_NOBANTER=1", "PSPRECOMP_TEST_SCRIPT=benchmark", "PSPRECOMP_L30_PACE=clock", nullptr};

const PspGameModule g_module = {
    /* id              */ "dissidia",
    /* register_hooks  */ dissidia_register_hooks,
    /* on_boot_context */ dissidia_on_boot_context,
    /* on_thread_start */ dissidia_on_thread_start,
    /* benchmark_env   */ k_benchmark,
};

}  // namespace

const PspGameModule* psp_game_module() {
    return &g_module;
}
