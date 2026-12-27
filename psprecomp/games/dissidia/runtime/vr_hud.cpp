// VR: the fight HUD taken apart where the game draws it (docs/battle-engine/camera-hud.md 3).
// The UI manager draws every sheet of sprites in one loop, FUN_088D16F4, and its draw array (manager +0x10) names the node each quad belongs
// to. The HUD object (bs+0x7A4) holds the nodes of its status panels, numbers, icons and so on, so the owner of a node is the struct that
// points to it. Each part's draws get a NOP with its number in the display list; the renderer (GeState::mark) puts them where the part belongs.
// Only with a headset; nothing but the display list is written.
#include "psp_vr.h"
#include "psp_ge_draw.h"
#include "tagteam_hud.h"
#include "psp_memory.h"
#include "psp_runtime.h"
#include "recomp.h"
#include "hle/psp_hle.h"
#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <unordered_map>
#include <vector>

extern FuncPtr psp_dispatch_probe_lookup(uint32_t vaddr);
extern FuncPtr dissidia_ovl_battle_lookup(uint32_t vaddr);
extern std::atomic<bool> g_ge_resim;
uint32_t dissidia_player_actor();   // framerate.cpp
float dissidia_battle_age();
uint32_t dissidia_rb_battle_phase();   // rollback.cpp: 3 = the fight itself
GeInterpTag dissidia_list_tag();
void dissidia_vr_title(bool figures, bool rows);   // vr_title.cpp
void dissidia_vr_place();

namespace {
uint8_t* g_ram = nullptr;
uint32_t r32(uint32_t a) { return psp_mem_read<uint32_t>(g_ram, a); }
bool ok(uint32_t a) { return a >= 0x08800000u && a < 0x0C000000u && !(a & 3u); }

void mark(uint32_t part) {   // the game's display list (writer object *0x09AF6830, cursor +8)
    const uint32_t w = r32(0x09AF6830u); if (!ok(w)) return;
    const uint32_t at = r32(w + 8u);
    psp_mem_write<uint32_t>(g_ram, at, 0x00A50000u | part); psp_mem_write<uint32_t>(g_ram, w + 8u, at + 4u);
}

std::unordered_map<uint32_t, uint32_t> g_owner;      // node -> offset in the HUD object
std::unordered_map<uint32_t, uint32_t> g_layout;     // sheet -> the layout id it was made from
uint32_t g_frame = 0, g_mgr = 0, g_sheet = 0, g_entry = 0, g_quad = 0;
bool g_drawing = false;
bool g_flip = false;   // side 0 is shown on the right (online, second player)

void find_owners() {
    g_owner.clear();
    const uint32_t bs = r32(0x089D6A10u), hud = r32(0x089DD4C0u) == 1u && ok(bs) ? r32(bs + 0x7A4u) : 0u;
    if (!ok(hud)) return;
    for (uint32_t o = 0; o < 0x1D28u; o += 4u) { const uint32_t v = r32(hud + o); if (ok(v)) g_owner.emplace(v, o); }
    const uint32_t panel = r32(hud + 0x82Cu + 0xD0u);   // where the game shows side 0
    if (ok(panel)) g_flip = psp_mem_read<float>(g_ram, panel + 0x10u) > 240.f;
    for (int s = 0; s < 2; s++) {   // damage stands at the fighter's chest; the game's own places of it: row 79, 102 and 378
        const uint32_t f = r32(bs + 0x38u + 4u * uint32_t(s)); if (!ok(f)) continue;
        float p[3]; for (uint32_t i = 0; i < 3u; i++) p[i] = psp_mem_read<float>(g_ram, f + 0x80u + 4u * i);
        p[1] += 1.6f; psp_vr::set_hud_spot(s, p, (s != 0) != g_flip ? 378.f : 102.f, 100.f);
    }
}
// The parts and their places. Distances: the numbers stand a little in front of their panel, the panel behind them.
enum Part { REST, PANEL_L, PANEL_R, BRV_L, BRV_R, STAGE, NOTE_L, NOTE_R, TIMER, TEAM_L, TEAM_R, MAP,
    T_CHAOS_M, T_COSMOS_M, T_CHAOS, T_COSMOS, T_LOGO, T_COPY, T_ROWS, T_FADE,   // the title menu's pieces (vr_title.cpp has their places), T_*_M: the figures' mirror images
    MENU, PARTS = MENU + 4 };   // MENU..: the layers of a menu, the farthest first
constexpr float kPx = 0.0036f;   // metres per pixel of the bars
const psp_vr::HudPart kParts[PARTS] = {
    //  x    y    w    h    yaw  pitch dist   cx   cy   size         lift
    {   0,   0, 480, 272,   0,    3, 2.5f, 240, 136, 2.3f / 480,  0.f, 0, 0, false, 0, true},   // everything else: subtitles, attack names, banners, the burst's prompts
    {   0, 156, 232, 116,  20,  -19, 1.6f, 104, 208, kPx,         0.f},     // status panel: portrait (Feral Chaos's horns: row 164), HP, EX and assist gauges
    { 248, 156, 232, 116, -20,  -19, 1.6f, 376, 208, kPx,         0.f},
    {  20, 140, 216, 132,  20,  -19, 1.6f, 104, 208, kPx,         0.06f},   // Bravery, its popups, the orb, BREAK
    { 244, 140, 216, 132, -20,  -19, 1.6f, 376, 208, kPx,         0.06f},
    { 180, 200, 120,  72,   0,  -20, 1.6f, 240, 256, kPx,         0.03f},   // stage Bravery
    {   0,   0, 240, 140,  21,    1, 1.9f, 104,  70, kPx,         0.f},     // booster, accessories, messages
    { 240,   0, 240, 140, -21,    1, 1.9f, 376,  70, kPx,         0.f},
    { 170,   0, 140,  40,   0,   14, 2.2f, 240,  12, kPx,         0.f},
    {   0,  84, 140,  94,  20,  -19, 1.6f, 104, 208, kPx,         0.f},     // tag team: the partners' panels, over the status panel
    { 340,  84, 140,  94, -20,  -19, 1.6f, 376, 208, kPx,         0.f},
    { 196,  86,  88,  90, -21,   14, 1.9f, 240, 131, kPx,         0.f, 0, 0, false, 0, false, -82},   // the mini map, over the messages; the 3D window: above it and the time limit
    {  60,  28, 184, 120,   0,    0, 0,      0,   0, 0,         0.f,    2, 0},
    { 228,  28, 196, 120,   0,    0, 0,      0,   0, 0,         0.f,    2, 1},
    {  60,   0, 184, 272,   0,    0, 0,      0,   0, 0,         0.f,    2, 2, true, T_CHAOS_M},
    { 228,   0, 196, 272,   0,    0, 0,      0,   0, 0,         0.f,    2, 3, true, T_COSMOS_M},
    {  40,  90, 400, 124,   0,    0, 0,      0,   0, 0,         0.f,    2, 4},
    {   0, 222, 290,  44,   0,    0, 0,      0,   0, 0,         0.f,    2, 5, true},
    { 290, 190, 190,  82,   0,    0, 0,      0,   0, 0,         0.f,    2, 6},
    {   0,   0,  32,  18,   0,    0, 0,      0,   0, 0,         0.f,    2, 7},
    // a menu's layers: 4 m (the flat panel's place), then 30 cm nearer each: about two headset pixels of
    // difference between the eyes per step, as much as 8 cm would be for a menu 2 m away. A few centimetres could not be seen at 4 m
    {   0,   0, 480, 272,   0,    0, 0,      0,   0, 0,         0.f,    true},
    {   0,   0, 480, 272,   0,    0, 0,      0,   0, 0,         0.075f, true},
    {   0,   0, 480, 272,   0,    0, 0,      0,   0, 0,         0.15f,  true},
    {   0,   0, 480, 272,   0,    0, 0,      0,   0, 0,         0.225f, true},
};
int side_part(int left, int side) { return left + ((side != 0) != g_flip ? 1 : 0); }
// The effect of this side's summon while it runs, else 0. The game leaves the pointer behind and gives the instance to the next attack: only its group (+0xC8) tells.
uint32_t summon_fx(uint32_t side) {
    const uint32_t at = 0x09B6C288u + 0x10u * side, fx = r32(at + 0xCu);
    return ok(fx) && r32(at) && r32(fx + 0xC8u) == r32(at) ? fx : 0u;
}
// o: offset of the node's pointer in the HUD object (0xFFFF: not there, then its sheet's layout tells); x: middle of what is drawn
uint32_t part_at(uint32_t o, uint32_t layout, float x) {
    const int half = x < 240.f ? 0 : 1;
    static uint32_t summoned = ~0u - 99u;   // the last list with a summon's sheet
    // only in the fight itself: the white loading page after it is such a sheet too, and covers all the player sees
    if (o == 0xFFFFu && layout >> 8 == 0x72u && dissidia_rb_battle_phase() == 3u) { summoned = g_frame; return psp_vr::kShot; }
    // its flash and the band behind its name are ordinary sheets, which an EX Burst has too (its darkening, 208, stays with the picture: it covers all the player sees)
    if (o == 0xFFFFu && (layout == 0x23Eu || layout == 0x20Eu) && (summon_fx(0) || summon_fx(1) || g_frame - summoned < 8u)) return psp_vr::kShot;
    if (o < 0x1DCu) return o < 0x18u ? REST : psp_vr::kHudSpot + (o - 0x18u) / 0xD8u;                // damage taken by that side's fighter
    if (o < 0x36Cu) { const uint32_t k = (o - 0x1DCu - 0x24u) / 0x54u; return o < 0x200u ? REST : k == 2 ? STAGE : side_part(BRV_L, int(k)); }
    if (o < 0x82Cu) return x < 195.f ? BRV_L : x > 285.f ? BRV_R : STAGE;                              // popups on their way to a number
    if (o < 0x9E4u) return side_part(PANEL_L, int((o - 0x82Cu) / 0xDCu));
    if (o < 0xA34u) return side_part(PANEL_L, int((o - 0x9E4u) / 0x28u));
    if (o < 0xA8Cu) return PANEL_L + half;
    if (o < 0x1C6Cu) return NOTE_L + half;
    switch (layout) {
        case 0x200: case 0x204: return BRV_L + half;    // BREAK, the orb
        case 0x220: return NOTE_L + half;               // message text
    }
    return REST;
}
uint32_t owner_of(uint32_t node) { const auto it = g_owner.find(node); return it == g_owner.end() ? 0xFFFFu : it->second; }
void bounds(uint32_t n, uint32_t vtx, int b[4]) {
    b[0] = b[1] = 9999; b[2] = b[3] = -9999;
    for (uint32_t k = 0; k < n * 4u; k++) { const int x = psp_mem_read<int16_t>(g_ram, vtx + k * 16u + 8u), y = psp_mem_read<int16_t>(g_ram, vtx + k * 16u + 10u); b[0] = std::min(b[0], x); b[2] = std::max(b[2], x); b[1] = std::min(b[1], y); b[3] = std::max(b[3], y); }
}

FuncPtr g_orig_ctrl, g_orig_lock, g_orig_number;
uint32_t arg(const recomp_context* c, int i) { return static_cast<uint32_t>(c->r[i]); }
const bool g_log = std::getenv("PSPRECOMP_VR_HUDLOG") != nullptr;
bool log_now() { return g_log && g_frame % 60 < 2; }   // (the manager has two lists, drawn one after the other)
void log_quads(uint32_t owner, uint32_t layout, uint32_t part, const int b[4]) {   // PSPRECOMP_VR_HUDLOG=1: once a second everything drawn
    if (log_now()) std::fprintf(stderr, "[VRHUD] order %02X layer %u layout %03X owner %04X part %X box %d,%d..%d,%d\n", psp_mem_read<uint8_t>(g_ram, g_sheet + 0x15u), psp_mem_read<uint8_t>(g_ram, g_sheet + 0x16u), layout, owner, part, b[0], b[1], b[2], b[3]);
}

// Our own marks in the world: damage numbers and the lock-on ring. Only read from the game, never written.
// The game asks for each floating number with FUN_08858CB8, which names the fighter: the only source that is right with more than two of
// them, and that has a number exactly when the game shows one.
struct Hit { uint32_t victim; int amount; uint32_t kind; float age, pos[3]; std::chrono::steady_clock::time_point t; bool kept; };   // kind: 1 critical, 2 HP regained; kept: asked for again by the re-simulation
std::vector<Hit> g_hits;
constexpr float kNever = 1e30f;
float g_resim_from = kNever;                                    // battle age at which an online rollback took up the fight again since the last picture
void number_hook(uint8_t* rdram, recomp_context* ctx) {         // FUN_08858CB8(list, fighter, amount, kind)
    const uint32_t f = arg(ctx, 5), kind = arg(ctx, 7); const int amount = int(arg(ctx, 6));
    g_orig_number(rdram, ctx);
    if (amount < 0 || !ok(f)) return;
    const float age = dissidia_battle_age();
    if (g_ge_resim) for (Hit& h : g_hits) if (!h.kept && h.victim == f && h.amount == amount && h.kind == kind && std::fabs(h.age - age) < 1.f) { h.kept = true; return; }
    Hit h{f, amount, kind, age, {}, std::chrono::steady_clock::now(), g_ge_resim.load()};
    for (uint32_t i = 0; i < 3u; i++) h.pos[i] = psp_mem_read<float>(rdram, f + 0x100u + 4u * i);   // the middle of its body, as the game takes it
    static uint32_t n = 0; const float a = 2.4f * float(n++);   // hits in a row stand side by side
    h.pos[0] += 0.3f * std::cos(a); h.pos[1] += 0.6f + 0.15f * float(n % 3u); h.pos[2] += 0.3f * std::sin(a);
    if (g_log) std::fprintf(stderr, "[VRNUM] age %.0f fighter %08X %d kind %u at %.1f %.1f %.1f, feet %.1f %.1f %.1f\n", age, f, amount, kind, h.pos[0], h.pos[1], h.pos[2], psp_mem_read<float>(rdram, f + 0x80u), psp_mem_read<float>(rdram, f + 0x84u), psp_mem_read<float>(rdram, f + 0x88u));
    if (g_hits.size() < 32) g_hits.push_back(h);
}
// The ring's place in the last two gameplay frames: blended like the scene (GeInterpTag), or it would run ahead of the fighter it is on.
struct { float cur[3], prev[3]; uint32_t gen = 0; bool both = false, on = false; std::chrono::steady_clock::time_point t; } g_lock;
void publish_marks() {
    using namespace std::chrono;
    const auto now = steady_clock::now();
    const uint32_t bs = r32(0x089D6A10u); const bool fight = r32(0x089DD4C0u) == 1u && ok(bs);
    g_hits.erase(std::remove_if(g_hits.begin(), g_hits.end(), [&](const Hit& h) { return !fight || now - h.t > milliseconds(1100) || (h.age >= g_resim_from && !h.kept); }), g_hits.end());
    for (Hit& h : g_hits) h.kept = false;
    g_resim_from = kNever;
    const GeInterpTag tag = dissidia_list_tag();
    std::vector<psp_vr::WorldMark> out;
    if (fight && g_lock.on && now - g_lock.t < milliseconds(300)) {
        const float k = g_lock.both && tag.phase > -1.f && tag.gen == g_lock.gen ? tag.phase : 1.f;
        psp_vr::WorldMark m{{}, -1, 1.24f, 0.1f, 1.f};
        for (int i = 0; i < 3; i++) m.pos[i] = g_lock.prev[i] + (g_lock.cur[i] - g_lock.prev[i]) * k;
        out.push_back(std::move(m));
    }
    const uint32_t me = dissidia_player_actor();
    for (const Hit& h : g_hits) {
        const float t = duration<float>(now - h.t).count(), pop = h.kind & 1u ? 2.4f : 1.6f;
        const float high = 0.03f * std::max(1.f, pop - (pop - 1.f) * t / 0.12f);   // the game's own are 0.055 (16 of 272 rows with its 50 degree lens), too large in a headset
        psp_vr::WorldMark m{{h.pos[0], h.pos[1] + 0.5f * t, h.pos[2]}, h.amount, 0.f, high, std::min(1.f, (1.1f - t) / 0.35f)};
        m.tone = h.kind & 2u ? 2 : h.victim == me ? 1 : 0;   // the game's colours
        out.push_back(std::move(m));
    }
    tagteam_vr_marks(out, tag);
    psp_vr::set_world_marks(out.data(), int(out.size()), tag.seq);
}

// Menus in layers (docs/battle-engine/menu-sheets.md). Character Select, reached from the start menu (6xx) and from Quick Battle (72xx).
// Anything else drawn in the same picture, and it is treated as every other menu (below). Only drawn quads count: the list always holds visible sheets that draw nothing.
struct MenuSheet { uint16_t layout; uint8_t layer; };
constexpr MenuSheet kCharSelect[] = {
    {0x612, 0}, {0x61E, 0}, {0x614, 0}, {0x630, 0},   {0x7200, 0}, {0x720E, 0}, {0x7202, 0}, {0x721A, 0},   // backdrop, its big curve, the band at the top, the darkening behind a question
    {0x616, 1}, {0x61A, 1}, {0x632, 1}, {0x634, 1},   {0x7204, 1}, {0x721C, 1}, {0x721E, 1},                // title, button prompts, the character's picture (634: over a question)
    {0x636, 2}, {0x63E, 2}, {0x63C, 2},   {0x7220, 2}, {0x7228, 2}, {0x7226, 2},                           // portraits, frame of the chosen one, name plate
    {0x624, 3}, {0x622, 3}, {0x610, 3}, {0x638, 3},   {0x7214, 3}, {0x7212, 3}, {0x720A, 3}, {0x7222, 3},   // name, level, the logo, the hand and the question's window
};
// Every other menu starts with a sheet that fills the screen, its backdrop; then come a curve on the right and a band with the title. Rows, text and
// hand share their sheets, so all the rest stays together at the panel's place, where our own rows are drawn too, and these stand behind it.
constexpr int kText = 2;
constexpr MenuSheet kBehind[] = {{0x161A, 0}, {0x1602, 1}, {0x162E, 1}, {0x1604, 1}, {0x1606, 1}, {0xE40, 0}, {0xE02, 1}, {0x7230, 1}};   // start menu: curve, pane, logo, silhouettes; Customization; Quick Battle's settings: the two characters
int menu_layer(uint32_t layout) { for (const MenuSheet& s : kCharSelect) if (s.layout == layout) return s.layer; return -1; }
int behind(uint32_t layout, const int b[4]) {   // b: what the sheet draws first
    if (const int k = menu_layer(layout); k >= 0) return k;
    for (const MenuSheet& s : kBehind) if (s.layout == layout) return s.layer;
    if (b[0] >= 200 && b[1] <= 0 && b[2] >= 480 && b[3] >= 240) return 0;
    return b[0] <= 0 && b[3] <= 44 && b[2] >= 240 ? 1 : kText;
}
// The title menu (docs/battle-engine/title-screen.md) is one sheet, 4A00. Its first node is the picture: the white backdrop, the two figures (their part of
// the texture: from row 200 on) and the logo, whose letters come in one by one. The other nodes are the rows, the hand and the copyright line. Each piece
// gets a place of its own in the room that vr_title.cpp makes.
constexpr uint32_t kTitle = 0x4A00;
uint32_t title_part(uint32_t vtx, bool picture) {
    int b[4]; bounds(1, vtx, b);
    if (!picture) return b[0] < 200 && b[1] >= 222 ? T_COPY : T_ROWS;
    if (b[0] <= 0 && b[1] <= 0 && b[2] >= 480 && b[3] >= 272) return psp_vr::kLeaveOut;
    return psp_mem_read<int16_t>(g_ram, vtx + 2u) < 200 ? T_LOGO : b[0] < 200 ? T_CHAOS : T_COSMOS;
}
uint32_t g_title_pic = 0;  // the picture's node, in the list being drawn
bool g_loose = false;      // the list being drawn is such a menu
uint32_t g_told = 0; int g_told_layer = 0;   // the sheet looked at last, and its layer
bool g_menu = false;       // the list being drawn is this menu's
bool g_dim = false;        // its darkening is still to come: all it covers goes into the farthest layer with it, or a bright edge would show beside it
uint32_t g_strange = 0, g_dimmed = ~0u - 9u;   // the last list (g_frame) in which another sheet, or the darkening, drew something
bool hud_up() { const uint32_t bs = r32(0x089D6A10u); return r32(0x089DD4C0u) == 1u && ok(bs) && r32(bs + 0x48u) != 0u; }   // a fight or its opening: the lists are the HUD's, and 72xx is a summon. The page before a fight has phase 0, its fight loads behind it
void find_menu(uint32_t list) {
    g_menu = g_loose = false; g_told = g_title_pic = 0;
    for (uint32_t s = !hud_up() && g_frame - g_strange > 2u ? r32(list) : 0u; ok(s) && !g_menu; s = r32(s + 0x24u)) {   // (a picture draws up to two lists)
        if (psp_mem_read<uint8_t>(g_ram, s + 0x17u) || (psp_mem_read<uint8_t>(g_ram, s + 0x14u) & 0x2Du) != 1u || !r32(s + 0x10u)) continue;   // not drawn
        const auto it = g_layout.find(s);
        g_menu = it != g_layout.end() && (it->second == 0x636u || it->second == 0x7220u);   // the portraits
    }
    g_dim = g_menu && g_frame - g_dimmed <= 2u;
    if (g_menu) { psp_vr::set_menu_layers(true); dissidia_vr_place(); }
}

FuncPtr g_orig_draw, g_orig_node, g_orig_strips, g_orig_callback, g_orig_sheet, g_orig_own[4];

void draw_hook(uint8_t* rdram, recomp_context* ctx) {   // FUN_088D16F4(manager, list of sheets)
    g_ram = rdram; g_mgr = arg(ctx, 4); g_sheet = 0; g_drawing = true; g_frame++;
    if (log_now()) { const uint32_t b = r32(0x089D6A10u); std::fprintf(stderr, "[VRHUD] ---- list %X scene %X phase %u / %u fighter %X hud %X\n", arg(ctx, 5) - g_mgr, b, ok(b) ? r32(b + 0x48u) : 0u, ok(b) ? r32(b + 0x50u) : 0u, ok(b) ? r32(b + 0x38u) : 0u, ok(b) ? r32(b + 0x7A4u) : 0u); }
    find_owners();
    if (!g_ge_resim) { publish_marks(); find_menu(arg(ctx, 5)); }
    g_orig_draw(rdram, ctx);
    g_drawing = false; mark(0);
}
void node_hook(uint8_t* rdram, recomp_context* ctx) {   // FUN_088DBE64(time, sheet, ..): called for each node of a sheet before its quads are drawn
    if (g_drawing && arg(ctx, 4) != g_sheet) { g_sheet = arg(ctx, 4); g_entry = g_quad = 0; }
    g_orig_node(rdram, ctx);
}
// FUN_089A05F0(4 strip, vertex type, 4, quads, 0, vertices). The quads of the draw array's entries follow each other; a call may hold several nodes'.
void strips_hook(uint8_t* rdram, recomp_context* ctx) {
    if (!g_drawing || arg(ctx, 5) != 0x80011Eu) { g_orig_strips(rdram, ctx); return; }
    const recomp_context saved = *ctx;
    const uint32_t entries = r32(g_mgr + 0x10u), n_entries = r32(g_mgr + 0x14u), def = r32(g_sheet + 0xCu);
    uint32_t left = arg(ctx, 7), vtx = arg(ctx, 9);
    uint32_t rest = 0, rest_node = 0;   // quads of a node that go into another layer than the ones before (the title)
    while (left) {
        uint32_t node = rest_node, run = rest;
        while (!rest && g_entry < n_entries && run < left) {   // as many quads as belong to one node
            const uint32_t e = entries + g_entry * 0x50u, kind = psp_mem_read<uint8_t>(rdram, r32(e));
            const uint32_t quads = kind < r32(def + 0x24u) ? r32(r32(def + 4u) + kind * 8u) : 0u;
            if (g_quad >= quads) { g_entry++; g_quad = 0; continue; }
            if (!run) node = r32(e + 8u); else if (r32(e + 8u) != node) break;
            const uint32_t k = std::min(quads - g_quad, left - run); run += k; g_quad += k;
        }
        if (!run) run = left;
        const uint32_t owner = owner_of(node), layout = g_layout.count(g_sheet) ? g_layout[g_sheet] : 0xFFFu; int layer = menu_layer(layout);
        const bool title = layout == kTitle && !hud_up(); uint32_t title_at = 0;
        if (title) {   // as many quads as belong to one layer
            if (!g_title_pic) g_title_pic = node;
            title_at = title_part(vtx, node == g_title_pic);
            uint32_t k = 1; while (k < run && title_part(vtx + k * 0x40u, node == g_title_pic) == title_at) k++;
            rest = run - k; run = k; rest_node = node;
        }
        int b[4]; bounds(run, vtx, b);
        if (layer < 0) g_strange = g_frame;
        if (layout == 0x630u || layout == 0x721Au) { g_dim = false; g_dimmed = g_frame; }
        if ((layout == 0x638u || layout == 0x7222u) && g_frame - g_dimmed > 2u) layer = 2;   // the hand lies on the portraits it points at; with a question open the sheet is the question's window
        if (!g_menu && g_told != g_sheet && !hud_up()) {
            if (!g_told) g_loose = b[0] <= 0 && b[1] <= 0 && b[2] >= 480 && b[3] >= 272;
            g_told_layer = g_told ? behind(layout, b) : 0; g_told = g_sheet;
            if (g_loose) { psp_vr::set_menu_layers(true, kText); if (!title) dissidia_vr_place(); }
        }
        if (title && g_loose) dissidia_vr_title(title_at == T_CHAOS, title_at == T_ROWS);
        const uint32_t part = title && g_loose ? title_at : g_loose ? MENU + uint32_t(g_told_layer) : g_menu ? MENU + uint32_t(g_dim ? 0 : std::max(layer, 0)) : part_at(owner, layout, 0.5f * float(b[0] + b[2]));
        if (g_log) log_quads(owner, layout, part, b);
        mark(part);
        *ctx = saved;
        ctx->r[7] = static_cast<int32_t>(run); ctx->r[9] = static_cast<int32_t>(vtx);
        g_orig_strips(rdram, ctx);
        if (part == psp_vr::kShot) mark(0);   // what the game draws next without a sheet (the darkening) is not the summon's
        left -= run; vtx += run * 0x40u;
    }
}
void callback_hook(uint8_t* rdram, recomp_context* ctx) {   // FUN_088DB318(sheet, ..): a sheet the game draws with its own code
    if (g_drawing) { mark(0); g_strange = g_frame; }
    if (log_now()) std::fprintf(stderr, "[VRHUD] order %02X own code %08X\n", psp_mem_read<uint8_t>(rdram, arg(ctx, 4) + 0x15u), r32(arg(ctx, 4) + 0x1Cu));
    g_orig_callback(rdram, ctx);
    if (g_drawing) mark(0);
}
// The HUD's own drawing: HP digits, accessory row, booster number, timer. The object says whose it is.
struct Own { uint32_t at, side; Part left; };   // function, offset of the side in its object (0: none), part of the left side
constexpr Own kOwn[] = {{0x089E5CACu, 0xCu, PANEL_L}, {0x089E2630u, 0x5Cu, NOTE_L}, {0x089E2CC4u, 0x10u, NOTE_L}, {0x089ED3A0u, 0, TIMER}};
template <int K> void own_hook(uint8_t* rdram, recomp_context* ctx) {
    if (g_drawing) mark(uint32_t(kOwn[K].side ? side_part(kOwn[K].left, int(r32(arg(ctx, 4) + kOwn[K].side))) : kOwn[K].left));
    g_orig_own[K](rdram, ctx);
    if (g_drawing) mark(REST);
}
void sheet_hook(uint8_t* rdram, recomp_context* ctx) {   // FUN_088D0700(manager, group, layout, texture set) = new sheet
    const uint32_t id = arg(ctx, 6);
    g_orig_sheet(rdram, ctx);
    g_layout[arg(ctx, 2)] = id;
}
// A summon: its creature is flat sheets (layouts 72xx), its fire and light are effect pieces that the game puts right before its own camera.
// All of them get the mark kShot, or they would drift apart from any other place. The effect is instance *(0x09B6C294 + 0x10 * side);
// its handle (+0xCC) is also in the part (+0x1A0) that the two functions which draw a piece get as their second argument.
bool of_summon(uint32_t part) {
    const uint32_t handle = r32(part + 0x1A0u);
    for (uint32_t s = 0; s < 2u; s++) { const uint32_t fx = summon_fx(s); if (fx && ok(handle) && r32(fx + 0xCCu) == handle) return true; }
    return false;
}
FuncPtr g_orig_piece[2];
template <int K> void piece_hook(uint8_t* rdram, recomp_context* ctx) {   // FUN_0894A960, FUN_08949E2C (writer, part, piece, pass)
    const bool summon = ok(arg(ctx, 5)) && of_summon(arg(ctx, 5));
    if (log_now()) std::fprintf(stderr, "[VRHUD] effect piece of %08X summon %d (%08X %08X)\n", arg(ctx, 5), summon, r32(0x09B6C294u), r32(0x09B6C2A4u));
    if (summon) mark(psp_vr::kShot);
    g_orig_piece[K](rdram, ctx);
    if (summon) mark(0);
}
void ctrl_hook(uint8_t* rdram, recomp_context* ctx) {   // FUN_08886C88(controller): every tick of a fight
    if (g_ge_resim) g_resim_from = std::min(g_resim_from, dissidia_battle_age());
    g_orig_ctrl(rdram, ctx);
}
void lock_hook(uint8_t* rdram, recomp_context* ctx) {   // FUN_08B41BDC(crosshair, fighter): works out where the crosshair goes (+0x2C, a place in the world)
    const uint32_t c = arg(ctx, 4), actor = arg(ctx, 5);
    g_orig_lock(rdram, ctx);
    if (g_ge_resim || actor != dissidia_player_actor()) return;
    g_lock.on = psp_mem_read<uint8_t>(rdram, c) && psp_mem_read<uint8_t>(rdram, c + 1u) && r32(c + 0x3Cu);
    g_lock.t = std::chrono::steady_clock::now();
    const uint32_t gen = dissidia_list_tag().gen;
    float p[3], d = 0; for (uint32_t i = 0; i < 3u; i++) { p[i] = psp_mem_read<float>(rdram, c + 0x2Cu + 4u * i); d += (p[i] - g_lock.cur[i]) * (p[i] - g_lock.cur[i]); }
    if (gen != g_lock.gen) { g_lock.both = gen == g_lock.gen + 1u && d < 9.f; std::copy(g_lock.cur, g_lock.cur + 3, g_lock.prev); g_lock.gen = gen; }   // (3 m: another target, or a jump)
    std::copy(p, p + 3, g_lock.cur);
    if (g_log) { static uint32_t last = ~0u; if (gen != last && gen % 30 == 0) { last = gen; std::fprintf(stderr, "[VRLOCK] gen %u both %d step %.2f\n", gen, g_lock.both, std::sqrt(d)); } }
}
}  // namespace

// The tag team's own HUD (tagteam_hud.cpp) in the parts of the game's: the left 480 of its layer are what stands in the middle, the right 480 the sides.
void tagteam_vr_pieces(unsigned drawn) {
    static constexpr psp_vr::LayerPiece kAll[8] = {
        {0, 0, 0, 480, 272, REST},                                               // tag menu, notices, hit list
        {480, 0, 84, 140, 94, TEAM_L}, {480, 340, 84, 140, 94, TEAM_R},
        {480, 0, 18, 232, 66, NOTE_L}, {480, 248, 18, 232, 66, NOTE_R},          // reserves
        {480, 20, 180, 216, 92, BRV_L}, {480, 244, 180, 216, 92, BRV_R},         // hits beside the Bravery number, tag cooldown
        {480, 196, 86, 88, 90, MAP},
    };
    psp_vr::LayerPiece p[8]; int n = 0;
    for (int i = 0; i < 8; i++) if (drawn >> i & 1u) p[n++] = kAll[i];
    psp_vr::set_layer_pieces(p, n);
}

extern const int kVrTitleRows, kVrTitleFade;   // vr_title.cpp
const int kVrTitleRows = T_ROWS, kVrTitleFade = T_FADE;
void dissidia_vr_hud_install(uint8_t* rdram) {
    if (!psp_vr::headset_wanted()) return;
    g_ram = rdram;
    psp_vr::set_shot_depth(4.0);   // a summon's effects stand about 3.8 m before the game's camera
    psp_vr::set_hud_parts(kParts, PARTS);
    auto hook = [](uint32_t at, FuncPtr f, FuncPtr& orig) {
        orig = at >= 0x089DD4C0u ? dissidia_ovl_battle_lookup(at) : psp_dispatch_probe_lookup(at);
        if (orig) psp_dispatch_register(at, f); else std::fprintf(stderr, "[VRHUD] no function at %08X\n", at);
    };
    hook(0x088D16F4u, draw_hook, g_orig_draw); hook(0x088DBE64u, node_hook, g_orig_node); hook(0x089A05F0u, strips_hook, g_orig_strips);
    hook(kOwn[0].at, own_hook<0>, g_orig_own[0]); hook(kOwn[1].at, own_hook<1>, g_orig_own[1]); hook(kOwn[2].at, own_hook<2>, g_orig_own[2]); hook(kOwn[3].at, own_hook<3>, g_orig_own[3]);
    hook(0x088DB318u, callback_hook, g_orig_callback); hook(0x088D0700u, sheet_hook, g_orig_sheet);
    hook(0x0894A960u, piece_hook<0>, g_orig_piece[0]); hook(0x08949E2Cu, piece_hook<1>, g_orig_piece[1]);
    hook(0x08886C88u, ctrl_hook, g_orig_ctrl); hook(0x08B41BDCu, lock_hook, g_orig_lock);
    hook(0x08858CB8u, number_hook, g_orig_number);
}
