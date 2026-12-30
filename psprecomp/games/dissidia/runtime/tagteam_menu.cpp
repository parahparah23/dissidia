// games/dissidia/runtime/tagteam_menu.cpp - Communications Mode > Tag Team Battle: the Group Battle Tournament setup screen.
// See docs/tag-team.md "Communications Mode: CPU picks".
//
// The retail screen already lets each player register more than one character. Every row is the player's own character;
// in tag team mode Square on a row from the second on makes it a CPU (AI) and back.
//
// This file draws on the game layer: the "CPU" plate, "Add a character", the Square key, and with three or more players
// the host's fighters-per-side choice (L). Retail Group Battle (tag team mode off) is untouched.
//
//   ovl_menu FUN_08AA8F9C(screen): the setup screen's per-frame update (runs only while it is up, not under Player Select).
//   screen + 0x7CC4: the cursor's column (0 = the left column), screen + 0x5A4: its row there (0 = the player's own).
#include "psp_event_loop.h"
#include "psp_runtime.h"
#include "psp_env_hot.h"
#include "psp_memory.h"
#include "recomp.h"
#include "gw.h"
#include "hle/psp_hle.h"
#include "hle/psp_hle_adhoc.h"
#include "menu_layer.h"
#include "menu_hints.h"
#include "prompt_glyphs.h"
#include "gim_decode.h"
#include "tagteam_result.h"
#include "tagteam_lobby.h"
#include "tagteam_teams.h"
#include "replay_play.h"
#include "watch.h"
void dissidia_tagteam_result_install(FuncPtr orig_request);
#include "psp_ge_draw.h"
#include "../../../runtime/src/hle/psp_savedata_dialog.h"
#include <map>
#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <set>
#include <vector>
#include <atomic>
#include <memory>
#include <mutex>
#include <condition_variable>
#include "psp_debug_socket.h"

extern FuncPtr ovl_menu_lookup(uint32_t vaddr);
uint64_t dissidia_direct_poll();   // direct_battle.cpp
void dissidia_tagteam_menu_mode(bool on); void dissidia_tagteam_lobby_pending(bool on);   // tagteam.cpp / below (the fast Communications start)
extern FuncPtr ovl_battle_lookup(uint32_t vaddr);
bool dissidia_tagteam_group_on();
void dissidia_tagteam_gb_setup_frame(int cursor_row);
void dissidia_tagteam_snap_drop();   // tagteam.cpp: the last battle's player list is forgotten (another group)
uint8_t dissidia_tagteam_local_own_mask();
int dissidia_tagteam_local_regs(uint8_t out[5]);
int dissidia_tagteam_group_size();
bool dissidia_tagteam_is_host();
int dissidia_tagteam_lobby_team_of(int seat); void dissidia_tagteam_lobby_team_step(int seat, int nseat, int dir);   // tagteam.cpp
uint8_t dissidia_tagteam_cpu_row_job(int k, const uint8_t cj[4]);   // tagteam.cpp: CPU row k's job byte (rows 5..: from the host's seed)
bool dissidia_tagteam_ownteams_on();   // tagteam.cpp: (#232 phase 2) own teams on
bool dissidia_tagteam_lobby_is_ffa(); int dissidia_tagteam_ffa_seat(int* total); void dissidia_tagteam_lobby_flags_get(bool* go, bool* busy); void dissidia_tagteam_lobby_flags_set(bool go, bool busy);
void dissidia_tagteam_room_host_set(bool on); int dissidia_tagteam_room_type(const uint8_t mac[6]); bool dissidia_tagteam_menu_mode_on();   // tagteam.cpp
bool dissidia_tagteam_lobby_editable();   // the host, or single player
bool dissidia_tagteam_lobby_sp();
void dissidia_tagteam_ffa_x0_set(const uint8_t ch[3], const uint8_t job[3]);   // tagteam.cpp
bool dissidia_tagteam_sp_plan_rules(); bool dissidia_tagteam_ffasolo_on();   // tagteam.cpp: the offline Free-for-all has the online seats, teams and tag-in rules
void dissidia_tagteam_ffa_get(int slot, uint8_t out[4]);   // Free-for-all CPU slots P2..P4 (0..2): {on, main, tag-in, strength}
void dissidia_tagteam_ffa_set(int slot, const uint8_t in[4]);
int dissidia_tagteam_roster(uint8_t out[40]);   // the characters that can be picked
void dissidia_tagteam_ffa_job_get(int slot, uint8_t out[2]); void dissidia_tagteam_ffa_job_set(int slot, int field, int job); bool dissidia_tagteam_ffa_jobs_ui();   // tagteam.cpp: the offline FFA's JOB per fighter
void dissidia_tagteam_ffa_p1_get(uint8_t out[2]);   // P1 (you): {main, tag-in}
void dissidia_tagteam_sp_plan_set(const int* n, const uint8_t ch[2][5], const uint8_t job[2][5], uint8_t cpu_mask, int strength);   // tagteam.cpp: the offline team battle's fighters ([0] = your team)
int dissidia_tagteam_sp_plan_party(uint8_t mine[5], int* foe);
void dissidia_tagteam_ffa_p1_set(const uint8_t in[2]);
void dissidia_tagteam_ffa_look_set(int slot, int field, int look);
void dissidia_tagteam_result_players_back();   // tagteam_result.cpp
uint32_t dissidia_tagteam_battle_gen();   // tagteam.cpp: +1 at every battle setup
bool dissidia_tagteam_inject_old();   // below: PSPRECOMP_TAGTEAM_INJECT_OLD / _FFA_PSOLD   // tagteam.cpp: the LOOK picked in Player Select for a Free-for-all fighter (slot 0..3, field 1 main / 2 tag-in)
int dissidia_tagteam_ffa_players();   // P1 + the CPU slots that are on
void dissidia_menu_draw_hand(dissidia::MenuLayer& L, float x, float y, float a);
const dissidia::GimImage* dissidia_menu_art(int which); const dissidia::GimImage* dissidia_face_strip(const std::string& code, bool mirrored); const dissidia::GimImage* dissidia_user_icon(int n); std::string dissidia_tagteam_face_code(int id);
int dissidia_game_rand(); void dissidia_tagteam_set_cpu_seed(uint8_t s); void dissidia_tagteam_cpu_plan_menu(const int* chars, int nc, uint8_t main_out[12], uint8_t tag_out[12], uint8_t ext_out[3][12], int crows); bool partypanel_old_menu() { static const bool v = ENV_HOT("PSPRECOMP_TAGTEAM_PARTYPANEL_OLD") != nullptr; return v; } bool cpuplan_old_menu() { static const bool v = ENV_HOT("PSPRECOMP_TAGTEAM_CPUPLAN_OLD") != nullptr; return v; }   // tagteam_result.cpp: the retail Group Battle menu art   // menu_settings.cpp: the game's pointing hand
void dissidia_tagteam_sp_write_round_online(uint32_t screen);
void dissidia_tagteam_sp_write_round_online1(uint32_t screen);
void dissidia_tagteam_sp_write_round(uint32_t screen);   // single player: round 1's stage / rules / judgement from the lobby   // single player: the player is the host, no beacon; Assist stays on Square
uint8_t dissidia_tagteam_mode_byte();
bool dissidia_tagteam_lobby_get(uint8_t out[10]);
void dissidia_split_owner_set(const int8_t own[2][5]); bool dissidia_tagteam_noassist(); void dissidia_tagteam_noassist_set(bool on); bool dissidia_split_ffa_notag(); void dissidia_split_ffa_notag_set(bool on); void dissidia_split_stack_set(bool on);   // tagteam.cpp
int dissidia_split_local_players(); void dissidia_split_ui_set(int n, const char* teams); std::string dissidia_split_ui_label(); int dissidia_split_ui_max(); int dissidia_split_ui_side(); int dissidia_split_row_player(int row); int dissidia_split_cpu_player(int side, int k); int dissidia_split_enemy_row_player(int row);   // tagteam.cpp: split screen (LOCAL PLAYERS)
int dissidia_tagteam_stage_visible(uint8_t out[35]);   // the stages this save lists in the round dialog (0 = not seen yet)
void dissidia_tagteam_lobby_set(const uint8_t in[10]);
int dissidia_tagteam_lobby_players(char names[16][32], uint8_t chars[16], int8_t parties[16], bool hosts[16]);
void dissidia_tagteam_ffa_teams_set(const uint8_t* team, int count);
std::string dissidia_tagteam_char_name(int id);
int dissidia_tagteam_char_level(int ch, bool own = true);
float dissidia_battle_age();   // framerate.cpp: ticks (1/60 s) since the battle started running
int dissidia_tagteam_char_level_of(int ch, bool mine, const uint8_t* mac);
void dissidia_tagteam_result_tick();
void dissidia_tagteam_result_done();
std::string dissidia_tagteam_char_code(int id);
const uint32_t* dissidia_tagteam_face_px(const std::string& code, int* w, int* h);
void dissidia_tagteam_set_mode_byte(uint8_t m);
uint8_t dissidia_tagteam_local_cpu_mask();
void dissidia_tagteam_toggle_cpu_row(int row);
void dissidia_tagteam_get_cpu_cfg(int row, uint8_t out[3]);
void dissidia_tagteam_set_cpu_cfg(int row, const uint8_t in[3]);
int dissidia_tagteam_menu_cpu_row(int party, int row, uint8_t out[3]);
int dissidia_tagteam_local_party();
bool dissidia_tagteam_cpu_party_on();
int dissidia_tagteam_defect_side();
void dissidia_tagteam_add_cpu_request(bool on);
int dissidia_tagteam_bp_party();
bool dissidia_tagteam_bp_can_edit();
int dissidia_tagteam_bp_count();
int dissidia_tagteam_bp_row(int i, uint8_t cfg[3]);
void dissidia_tagteam_bp_add(int ch);
void dissidia_tagteam_bp_remove(int row);
void dissidia_tagteam_bp_set_cfg(int row, const uint8_t in[3]);
void dissidia_tagteam_all_cpu_strength(int v, bool sp);   // tagteam.cpp: the lobby ALL CPUs row
int dissidia_tagteam_bp_pick_list(uint8_t out[64]);
bool dissidia_tagteam_bp_enter_blocked();
int dissidia_tagteam_bp_party_for_select();
void dissidia_tagteam_bp_finalize(uint8_t* rdram, recomp_context* ctx); void dissidia_tagteam_ovf_rows(uint8_t* rdram, recomp_context* ctx); void dissidia_tagteam_rowless_rows(uint8_t* rdram, recomp_context* ctx);
bool dissidia_tagteam_add_cpu_pending();
bool dissidia_tagteam_sp_tag_on();
bool dissidia_tagteam_sp_mode();
void dissidia_tagteam_menu_resident();   // tagteam.cpp: drops a forfeited battle's stale state while the menu overlay is up
int dissidia_tagteam_sp_rows(uint32_t screen, uint8_t out[5]);
uint8_t dissidia_tagteam_sp_cpu_mask();
void dissidia_tagteam_sp_toggle(int row);
bool dissidia_tagteam_sp_assist_on();
void dissidia_tagteam_sp_assist_toggle();
void dissidia_tagteam_sp_get_cfg(int row, uint8_t out[3]);
void dissidia_tagteam_sp_set_cfg(int row, const uint8_t in[3]);

int dissidia_tagteam_room_overflow(std::string* names, uint16_t* icons, int max); int dissidia_tagteam_room_count();   // tagteam.cpp: the room's overflow members
bool dissidia_tagteam_overflow_member();   // tagteam.cpp: this copy joined as an overflow member
void dissidia_own_session_install(uint8_t* rdram); void dissidia_ownrec_pump(uint8_t* rdram); int dissidia_ownrec_compare(uint8_t* rdram);
void dissidia_own_member_table(uint8_t* rd); bool dissidia_own_status_post(uint8_t* rd, uint32_t view, uint32_t rec); void dissidia_own_status_reset(uint8_t* rd);   // own_session.cpp
uint64_t dissidia_tagteam_ffa_taken(bool tag); int dissidia_tagteam_ffa_pick_conflicts();   // tagteam.cpp
void dissidia_tagteam_ffa_pick(bool tag, int ch);   // tagteam.cpp: the own Player Select result (tt.char)
uint64_t dissidia_tagteam_ffa_taken_slot(int slot); void dissidia_tagteam_ffa_pick_x(int k, int ch); void dissidia_tagteam_ffa_xjob(int k, int j);   // tagteam.cpp
namespace {

using dissidia::LayerColor;
constexpr uint32_t OVL_BASE = 0x089DD4C0u;
constexpr uint32_t READY_TEST = 0x08A7046Cu, ENTER_STEP = 0x08AB78E8u;   // ovl_menu: Party Select's 'both parties have a member' test (a0 = the screen; list p at +280 + 12 p, count at +10), Enter Battle's table step
constexpr uint32_t SETUP_TICK = 0x08AA8F9Cu;   // ovl_menu: Tournament setup screen update (a0 = the screen)
// The single player Tournament screen (Quick Battle > Party): its per-frame function and the round dialog's update. screen + 0x7CFC = M: +4 the state, +1444 the round
// the dialog is open on (0 = 1st), +1488 the dialog's cursor row (0 STAGE, 1 STRENGTH, 2 LEVEL, 3 TYPE, 4 RULES, 5 JUDGEMENT).
constexpr uint32_t SP_TICK = 0x08AAB514u, SP_DLG = 0x08AA8C78u, SCR_M = 0x7CFCu;
constexpr uint32_t PLAY_SE = 0x088D4BF4u;      // EBOOT: menu sound effect (1 cursor)
constexpr uint32_t BTN_L = 0x100u, BTN_SQUARE = 0x8000u;
constexpr uint32_t SCR_COLUMN = 0x7CC4u, SCR_ROW = 0x5A4u;
// The left column: five rows of 20 units from y 120 (row 0 = the player's own character), the job name centred at x ~110.
constexpr float kRowY0 = 120.f, kRowPitch = 20.f, kColX0 = 2.f, kColX1 = 164.f;
// The single player Tournament screen (Quick Battle > Party; Battle Mode > Tag Team Battle): its per-frame update.
// screen + 0x7CFC = M (seen = the screen itself): M + 4 the state (2 = the list), M + 1444 the cursor row (0..4 =
// 1st..5th, 5 = Enter Battle).

uint8_t* g_ram = nullptr;
FuncPtr g_orig_preview = nullptr;
FuncPtr g_orig_ready = nullptr, g_orig_enter = nullptr, g_orig_tick = nullptr, g_play_se = nullptr, g_orig_sp_tick = nullptr, g_orig_sp_dlg = nullptr;
bool g_lob_sp = false;   // the battle lobby (modes 2..4) was opened by the single player screen (else by the Communications setup screen)
bool g_dlg_sp = false;   // the CPU settings dialog edits a single player CPU row (else a Communications row)
dissidia::MenuLayer g_layer("menu", true);
const bool g_min_em = (g_layer.min_em = ENV_HOT("PSPRECOMP_MENU_SMALLTEXT_OLD") ? 0.f : 6.f, true);   // column heads, "not ready", job chips: nothing under 6
float gs_hints(const std::string& s, float x, float by, float em, LayerColor key, LayerColor label, bool measure, float gap = 12.f);
const char* dlg_tag();   // the screen the layer shows (the timing log's label)
uint32_t g_prev_buttons = 0;
// The CPU settings dialog (a CPU row's STRENGTH / LEVEL / TYPE), opened with Select on one of the player's own CPU rows
// (Triangle is the screen's Customization). While open it takes the pad (dissidia_tagteam_menu_pad is in the game's
// button filter chain), so the setup screen underneath sees no buttons.
constexpr uint32_t BTN_TRI = 0x1000u;
constexpr uint32_t BTN_UP = 0x10u, BTN_RIGHT = 0x20u, BTN_DOWN = 0x40u, BTN_LEFTK = 0x80u, BTN_R = 0x200u, BTN_OPEN = 0x1u, BTN_CIRCLE = 0x2000u, BTN_CROSS = 0x4000u;
// A direction held in the lobby, players screen or pickers repeats like the retail lists (first after 400 ms, then
// every 100 ms); it is the player's own press, nothing is injected. Called with the pad state of every poll.
// PSPRECOMP_TAGTEAM_MENUREPEAT_OFF=1: edges only.
uint32_t dir_repeat(uint32_t b, uint32_t pressed, bool active) {
    static const bool off = ENV_HOT("PSPRECOMP_TAGTEAM_MENUREPEAT_OFF") != nullptr;
    static uint32_t held = 0; static std::chrono::steady_clock::time_point next{};
    const uint32_t dir = b & (BTN_UP | BTN_RIGHT | BTN_DOWN | BTN_LEFTK), d = dir & (~dir + 1u);   // (one direction at a time)
    if (!d || !active || off) { held = 0; return pressed; }
    const auto now = std::chrono::steady_clock::now();
    if (d != held || (pressed & dir)) { held = d; next = now + std::chrono::milliseconds(400); }
    else if (now >= next) { pressed |= d; next = std::max(next + std::chrono::milliseconds(100), now - std::chrono::milliseconds(100)); }
    return pressed;
}
std::atomic<uint32_t> g_raw_pad{0};   // the pad as the filter saw it before the dialog took it
std::atomic<bool> g_dlg_open{false};
std::atomic<int> g_inject_cross{0};
void add_cpu_direct(uint8_t* rdram, recomp_context* ctx, uint32_t screen);
void sp_enter_battle(uint8_t* rdram, recomp_context* ctx, uint32_t screen);
bool ownstart_test(uint8_t* rdram, recomp_context* ctx, uint32_t screen);
std::atomic<int> g_ffao_pick_x{-1};   // the open Player Select is for pick 3 + this (fields 7-9), -1 = main / tag-in
std::atomic<int> g_ffao_pick_clear{-1};   // party * 8 + row of a held row the next Player Select opens on: cleared on this machine first (the layout waits meanwhile)
bool g_ffao_seen = false, g_ffao_pick_nl = false; std::atomic<bool> g_ffao_own{false}, g_ffao_list{false}, g_ffao_picking{false}; std::atomic<int64_t> g_ffao_pick_ms{0}; std::atomic<int> g_ffao_pick_req{-1}; std::atomic<bool> g_ffao_pick_tag{false}, g_ffao_dlg{false}; /* g_ffao_dlg: my FFA Player Select is open (set when it opens, cleared by its result) */ int g_ffao_pick_row = -1; std::atomic<bool> g_ffao_enter_req{false}; int64_t g_ffao_setup_ms = 0;   // the online Free-for-all screen (below)
bool spshared_on(); bool sps_up(); void sps_draw(float white); void sps_card(float x0, float x1); bool sps_return(); void sps_open(); int sps_frame(); bool g_sps_on = false, g_sps_lobby_first = false;   // the offline host of the players screen (below)
bool ffao_active(); bool propermenu_old(); bool propermenu_cover(); void prop_mark(bool cover, int ttl); void prop_check();
std::atomic<bool> g_add_cpu_direct{false};   // "Add CPU" (L on the free row): the screen's own Cross step is called (no press) before the next update
const char* g_inj_why = nullptr;   // why the pad filter is about to add bits to the player's pad (always-on [INJECT] log in dissidia_tagteam_menu_pad)
// The single player chain is Battle Mode list > Mode Select > Party Select > setup screen + Battle Lobby. Circle on the
// setup screen's list reopens the lobby, Circle in that lobby goes back to Party Select, and menu_settings.cpp reopens
// the Mode Select when the Battle Mode / Communications list comes back. PSPRECOMP_TAGTEAM_MENUBACK_OLD=1: off.
bool g_lob_flow = false;   // the lobby is a step of the menu chain (opened by the flow or by Circle on the setup screen): Circle goes back a screen, Cross goes on
std::atomic<int> g_nudge_unused{0};   // the setup screen's stage preview only follows the cursor row: after the lobby closed, one Down + Up reloads it
std::atomic<int> g_inject_circle{0};   // a Circle for retail's setup screen after the lobby closed (6 .. 1: down while 5 .. 3)
std::atomic<int64_t> g_circle_stamp{0};   // steady-clock ms of the last setup screen tick that took Circle (the pad filter hides Circle from the screen for 100 ms after)
int64_t steady_ms() { return std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now().time_since_epoch()).count(); }
const int kRearmMs = ENV_HOT("PSPRECOMP_TAGTEAM_SLOWMENU") ? 500 : 120, kHoldTtlMs = ENV_HOT("PSPRECOMP_TAGTEAM_SLOWMENU") ? 450 : 150;
bool menuback_old() { static const bool o = ENV_HOT("PSPRECOMP_TAGTEAM_MENUBACK_OLD") != nullptr; return o; }
std::atomic<int> g_script_t{-1};   // the Free-for-all's scripted pass through retail's Party Select and CPU Select (single player): polls since the confirm, -1 = off
std::atomic<int> g_inject_late{0};   // a confirm for the start menu after the mode select closed: pressed once the dialog hold is over (6 .. 1: Cross is down while 5 .. 3)   // "Add CPU" (L on the free row) presses Cross for the screen: it opens Player Select for the new row
std::atomic<int> g_linkdlg_ok{0};   // Cross is pressed for retail's "A member has disconnected ..." dialog (the press countdown, 5 .. 3 = down), see the app frame hook
std::atomic<uint32_t> g_pad_polls{0}, g_sq_stamp{0};   // pad polls; the poll at which the setup screen last ran with Square taken (the block ends a few polls after the screen stops ticking)
std::atomic<int64_t> g_l_stamp{0};
std::atomic<bool> g_sp_l_block{false};    // single player setup list, cursor on a team row we can switch to / from a CPU: L is ours, the screen must not open its rules view
std::atomic<bool> g_sp_sq_block{false};   // single player setup list: Square is ours (Assist On / Off), the screen does not see it
int g_dlg_row = 0, g_dlg_field = 0;
bool g_dlg_bp = false;   // the CPU settings dialog edits a row of the host's CPU party (docs "Proper PvE")
int g_dlg_mode = 0;      // 0 = the CPU settings dialog, 1 = the CPU party's character picker, 2 = the battle lobby
int g_lob_row = 0;       // the battle lobby's cursor row
uint8_t g_pick_list[64] = {}; int g_pick_n = 0, g_pick_sel = 0;
std::atomic<int> g_enter_block{0};   // 1 = Start is ours (blocked), 2 = Cross too (the cursor is on Enter Battle): the CPU party has no row yet
std::atomic<uint32_t> g_enter_stamp{0};
std::atomic<int> g_col_fix{0};   // the battle lobby replaces the Tournament column: 1 = the cursor is in the party column (Left / Right are ours), 2 = it is on a round row (Cross is ours; Right takes it back to the party column)
uint8_t g_dlg_cfg[3] = {5, 0, 0};
float g_dlg_hold = 0.f;
std::chrono::steady_clock::time_point g_last{};
float g_appear = 0.f;

uint32_t r32(uint32_t a) { uint32_t v; std::memcpy(&v, g_ram + psp_off(a), 4); return v; }
void w32(uint32_t a, uint32_t v) { gw_memcpy(g_ram, g_ram + psp_off(a), &v, 4); }
// The online Group Battle's "Please select a battle format" dialog. ovl_menu FUN_08A7AE08(list, ctx) handles its input;
// Cross posts FUN_08A6FC24(owner, 0x0A, rec, 6), rec = {format, rounds, enabled, 7, 0, state}, sets list state (+184)
// to 2 and closes it (FUN_08A77614(list, 1)).
//
// The hook runs that branch for row 0 (Tournament) at the first call, with no pad bit and no cursor move.
constexpr uint32_t FMT_DLG = 0x08A7AE08u, FMT_POST = 0x08A6FC24u, FMT_CLOSE = 0x08A77614u, FMT_OWNER_PTR = 0x08A6D7E0u;
FuncPtr g_orig_fmt = nullptr;
uint32_t g_fmt_done_obj = 0;
void fmt_dlg_hook(uint8_t* rdram, recomp_context* ctx) {
    if (r32(OVL_BASE) != 2) { if (FuncPtr f = ovl_battle_lookup(FMT_DLG)) f(rdram, ctx); return; }
    const uint32_t obj = static_cast<uint32_t>(ctx->r[4]), param = static_cast<uint32_t>(ctx->r[5]);
    static const bool log = ENV_HOT("PSPRECOMP_TAGTEAM_LOG") != nullptr;
    if (log) { static uint32_t lo = 0, ls = 0xFFFFFFFFu; const uint32_t st = r32(obj + 184u); if (lo != obj || ls != st) { lo = obj; ls = st; std::fprintf(stderr, "[TTFMT] handler list %08X state184=%u param %08X group=%d done=%08X\n", obj, st, param, dissidia_tagteam_group_on() ? 1 : 0, g_fmt_done_obj); } }
    // The dialog list object sits at the same address in every match of a session (the overlay's pool), so a
    // once-per-object marker is not enough. The init FUN_08A7ADD8 sets state +184 = 1 for every opening and the answer
    // sets 2, so the state says whether this call belongs to a live dialog.
    static const bool once = ENV_HOT("PSPRECOMP_TAGTEAM_FMTDLG_ONCE") != nullptr;
    if (!dissidia_tagteam_group_on() || (once ? obj == g_fmt_done_obj : r32(obj + 184u) != 1u)) {
        if (obj != g_fmt_done_obj) { static uint32_t seen = 0; if (log && seen != obj) { seen = obj; std::fprintf(stderr, "[TTFMT] dialog handler on %08X, tag group off or not live: left to the player\n", obj); } }
        g_orig_fmt(rdram, ctx); return;
    }
    const uint32_t owner = r32(r32(FMT_OWNER_PTR));
    FuncPtr post = ovl_menu_lookup(FMT_POST), close = ovl_menu_lookup(FMT_CLOSE);
    if (!owner || !post || !close) { g_orig_fmt(rdram, ctx); return; }
    g_fmt_done_obj = obj;
    const recomp_context save = *ctx;
    const uint32_t rec = static_cast<uint32_t>(save.r[29]) - 2048u;   // free stack below the handler (the callees' frames are small)
    const int32_t state = static_cast<int32_t>(r32(param + 604u));
    const uint8_t b[6] = {0, 0, static_cast<uint8_t>(state >= 0 ? 1 : 0), 7, 0, static_cast<uint8_t>(state)};   // row 0: Tournament (format 0, no rounds)
    for (int i = 0; i < 6; i++) gw_b(g_ram, psp_off((rec + i))) = b[i];
    ctx->r[4] = static_cast<int32_t>(owner); ctx->r[5] = 0x0A; ctx->r[6] = static_cast<int32_t>(rec); ctx->r[7] = 6; post(rdram, ctx); *ctx = save;
    w32(obj + 184u, 2u);
    ctx->r[4] = static_cast<int32_t>(obj); ctx->r[5] = 1; close(rdram, ctx); *ctx = save;
    std::fprintf(stderr, "[TTFMT] battle format dialog answered with Tournament (list %08X, owner %08X)\n", obj, owner);
}

bool okp(uint32_t a) { return a >= 0x08800000u && a < 0x0C000000u; }   // main RAM with the host heap blocks

bool g_swallow_close = false; int64_t g_swallow_t = 0;   // the press that closes the online lobby is swallowed until released
bool dupteam_off() { static const bool v = ENV_HOT("PSPRECOMP_TAGTEAM_DUPTEAM_OFF") != nullptr; return v; }   // one team never has the same character twice (retail Group Battle blocks it too)
// the players screen and its job drawer run in the pad poll (ffao_tick), which has no guest context: play_se(nullptr,
// nullptr, id) returned. Now it is queued and the Quick Battle app's frame hook (qb_frame_hook) plays it.
int g_se_pending = -1;
bool menuse_old() { static const bool v = ENV_HOT("PSPRECOMP_TAGTEAM_MENUSE_OLD") != nullptr; return v; }
void play_se(uint8_t* rdram, recomp_context* ctx, int id) {
    if (!ctx && !menuse_old()) { g_se_pending = id; return; }
    if (!g_play_se || !ctx) return;
    static const bool lg = ENV_HOT("PSPRECOMP_TAGTEAM_MENUSE_LOG") != nullptr; if (lg) std::fprintf(stderr, "[MENUSE] sound %d\n", id);
    recomp_context save = *ctx;
    ctx->r[4] = id;
    g_play_se(rdram, ctx);
    *ctx = save;
}

// Back from the single player setup screen (the lobby's Circle) the way the screen's own Circle leaves:
// FUN_08AAB8B4(screen, 1) = M + 4 = 5 (its teardown) with no result byte set, so its state 6 reports 2 (back) and the
// Quick Battle app returns to Party Select / CPU Select.
uint32_t g_sp_screen_last_fwd();
void sp_back_direct(uint8_t* rdram, recomp_context* ctx) {
    const uint32_t screen = g_sp_screen_last_fwd(); FuncPtr f = ovl_menu_lookup(0x08AAB8B4u);
    if (!okp(screen) || !f) {   // no press as a fallback
        if (dissidia_tagteam_inject_old()) g_inject_circle.store(6, std::memory_order_relaxed);
        else std::fprintf(stderr, "[TTLOBBY] back from the setup screen: screen pointer %08X / teardown function invalid, nothing done (no press injected)\n", screen);
        return;
    }
    const recomp_context save = *ctx; ctx->r[4] = static_cast<int32_t>(screen); ctx->r[5] = 1; f(rdram, ctx); *ctx = save;
    std::fprintf(stderr, "[TTLOBBY] setup screen left the way its Circle does (no press)\n");
}
// The fighters-per-side choices the host cycles through (byte 6 of the tag bytes: bits 0-1 Party A, bits 2-3 Party B).
constexpr int kModeCount = 5;
constexpr uint8_t kModes[kModeCount] = {2 | (2 << 2), 2 | (1 << 2), 1 | (2 << 2), 1 | (1 << 2), 3 | (3 << 2)};   // the last: 3 v 3
std::string mode_label(uint8_t m) {
    auto per = [](int c) { return c == 1 ? 1 : c == 3 ? 3 : 2; };
    const int a = per(m & 3), b = per((m >> 2) & 3);
    return std::to_string(a) + " vs " + std::to_string(b);
}

// A small tag in the style of the screen's plates: a dark blue rounded band with white bold letters.
void tag(float x0, float y0, float x1, float y1, const char* s, float a) {
    g_layer.band(x0, y0, x1, y1, [&](float x, float y) {
        const float edge = std::min({x - x0, x1 - x, 1.5f}) / 1.5f;
        const float t = (y - y0) / (y1 - y0);
        return LayerColor{50 + 30 * (1 - t), 46 + 30 * (1 - t), 120 + 40 * (1 - t), a * 0.92f * std::max(0.f, edge)};
    });
    const float em = 6.2f, w = g_layer.text(s, true, em, 0, 0, LayerColor{0, 0, 0, 0}, true);
    g_layer.text(s, true, em, (x0 + x1) / 2.f - w / 2.f, y1 - (y1 - y0 - em * 0.72f) / 2.f - 0.4f, LayerColor{255, 255, 255, a});
}

// A button key of the bar, drawn like the screen's own: the face button as a dark disc with a white symbol, a shoulder
// button as a light key with a dark outline and letter. A device with other buttons: as it has them (prompt_glyphs.h). Returns the key's left edge.
float key(float right, int button, float a) {
    if (psp_input_prompts().style != PSP_PROMPT_PSP) {
        const float r = 5.6f, w = dissidia::prompt_glyph_width(g_layer, button, r), o = g_layer.opacity;
        g_layer.opacity = o * a;
        dissidia::prompt_glyph(g_layer, button, right - w / 2.f, 15.4f, r);
        g_layer.opacity = o;
        return right - w;
    }
    if (button == PSP_BTN_SQUARE) {
        const float cx = right - 5.5f, cy = 15.4f, rad = 5.3f;
        g_layer.band(cx - rad - 1.f, cy - rad - 1.f, cx + rad + 1.f, cy + rad + 1.f, [&](float x, float y) {
            const float d = std::sqrt((x - cx) * (x - cx) + (y - cy) * (y - cy));
            return LayerColor{22, 22, 40, a * std::min(1.f, std::max(0.f, (rad - d) * 2.f))};
        });
        const float h = 2.5f, t = 0.75f;
        const LayerColor w{255, 255, 255, a};
        g_layer.band(cx - h, cy - h, cx + h, cy - h + t, [&](float, float) { return w; });
        g_layer.band(cx - h, cy + h - t, cx + h, cy + h, [&](float, float) { return w; });
        g_layer.band(cx - h, cy - h, cx - h + t, cy + h, [&](float, float) { return w; });
        g_layer.band(cx + h - t, cy - h, cx + h, cy + h, [&](float, float) { return w; });
        return cx - rad;
    }
    const float kx1 = right, kx0 = kx1 - 12.f, y0 = 9.8f, y1 = 21.f;
    g_layer.band(kx0, y0, kx1, y1, [&](float x, float y) {
        const float e = std::min({x - kx0, kx1 - x, y - y0, y1 - y});
        return e < 0.8f ? LayerColor{60, 60, 76, a} : LayerColor{236, 236, 242, a};
    });
    const char* letter = button == PSP_BTN_R ? "R" : "L";
    const float lw = g_layer.text(letter, true, 7.4f, 0, 0, LayerColor{0, 0, 0, 0}, true);
    g_layer.text(letter, true, 7.4f, (kx0 + kx1) / 2.f - lw / 2.f, 18.6f, LayerColor{40, 40, 52, a});
    return kx0;
}
// (the texts may hold button markers: prompt_text)
float bar_text(float right, const std::string& text, float a) {
    const std::string s = dissidia::prompt_text(text);
    const float em = 7.0f, w = g_layer.text(s, true, em, 0, 0, LayerColor{0, 0, 0, 0}, true);
    g_layer.text(s, true, em, right - w, 19.2f, LayerColor{40, 42, 65, a});
    return right - w;
}
// The letter size at which a line is at most `room` wide (some keys have long names).
float fit_em(const std::string& s, float em, float room) { const float w = g_layer.text(s, true, em, 0, 0, LayerColor{0, 0, 0, 0}, true); return w > room ? em * room / w : em; }
void hint_line(const std::string& text, float em, float cx, float baseline, float room, LayerColor c) {
    const std::string s = dissidia::prompt_text(text);
    em = fit_em(s, em, room);
    g_layer.text(s, true, em, cx - g_layer.text(s, true, em, 0, 0, LayerColor{0, 0, 0, 0}, true) / 2.f, baseline, c);
}

const char* kFieldName[3] = {"STRENGTH", "LEVEL", "TYPE"};
// The TYPE names of the single player Tournament dialog (read off its screen): entry 1 = Random, entries 2-9 = builder index 0-7 = our TYPE 1-8.
const char* kTypeName[8] = {"Tactician", "Valiant", "Survivor", "Cautious", "Calm", "Extreme", "Conservative", "Vicious"};
std::string type_name(int t) { return t >= 1 && t <= 8 ? kTypeName[t - 1] : "Random"; }
// A CPU row's settings as a short tag ("S5 L-- Random": strength, level (-- = Auto), type).
std::string cfg_text(const uint8_t* c) { return "S" + std::to_string(c[0]) + " L" + (c[1] ? std::to_string(c[1]) : std::string("--")) + " " + type_name(c[2]); }
std::string field_value(int f, const uint8_t* c) {
    if (f == 0) return std::to_string(c[0]);
    if (f == 1) return c[1] ? std::to_string(c[1]) : "Auto";
    return type_name(c[2]);
}
void change_field(int f, int dir, bool big) {
    uint8_t* c = g_dlg_cfg;
    if (f == 0) c[0] = static_cast<uint8_t>(std::clamp(int(c[0]) + dir, 1, 9));
    else if (f == 1) c[1] = static_cast<uint8_t>(std::clamp(int(c[1]) + dir * (big ? 10 : 1), 0, 100));
    else c[2] = static_cast<uint8_t>((int(c[2]) + dir + 9) % 9);
    if (g_dlg_sp) dissidia_tagteam_sp_set_cfg(g_dlg_row, c); else if (g_dlg_bp) dissidia_tagteam_bp_set_cfg(g_dlg_row, c); else dissidia_tagteam_set_cpu_cfg(g_dlg_row, c);
}
// The dialog: a dark blue panel in the style of the screen's plates, three rows "NAME  < value >", the selected row lit.
void dialog(uint8_t* rdram, recomp_context* ctx, uint32_t pressed, float dt, float a) {
    const float x0 = 150.f, x1 = 330.f, y0 = 78.f, y1 = 188.f;
    uint32_t b = g_raw_pad.load(std::memory_order_relaxed);
    if (pressed & (BTN_CIRCLE | BTN_CROSS | BTN_OPEN)) { g_dlg_open = false; play_se(rdram, ctx, 1); return; }
    if (pressed & BTN_UP) { g_dlg_field = (g_dlg_field + 2) % 3; play_se(rdram, ctx, 1); }
    if (pressed & BTN_DOWN) { g_dlg_field = (g_dlg_field + 1) % 3; play_se(rdram, ctx, 1); }
    const bool big = (b & (BTN_L | BTN_R)) != 0;
    int dir = 0;
    if (pressed & (BTN_RIGHT | BTN_LEFTK)) { dir = (pressed & BTN_RIGHT) ? 1 : -1; g_dlg_hold = -0.35f; }   // first repeat after 0.35 s
    else if (b & (BTN_RIGHT | BTN_LEFTK)) { g_dlg_hold += dt; if (g_dlg_hold >= 0.07f) { g_dlg_hold = 0.f; dir = (b & BTN_RIGHT) ? 1 : -1; } }
    if (dir) { const uint8_t before[3] = {g_dlg_cfg[0], g_dlg_cfg[1], g_dlg_cfg[2]}; change_field(g_dlg_field, dir, big); if (std::memcmp(before, g_dlg_cfg, 3)) play_se(rdram, ctx, 1); }
    g_layer.band(x0, y0, x1, y1, [&](float x, float y) {
        const float edge = std::min({x - x0, x1 - x, y - y0, y1 - y, 2.f}) / 2.f;
        const float t = (y - y0) / (y1 - y0);
        return LayerColor{26 + 20 * (1 - t), 28 + 20 * (1 - t), 78 + 40 * (1 - t), 0.95f * a * std::max(0.f, edge)};
    });
    const char* title = "CPU SETTINGS";
    const float tw = g_layer.text(title, true, 8.2f, 0, 0, LayerColor{0, 0, 0, 0}, true);
    g_layer.text(title, true, 8.2f, (x0 + x1) / 2.f - tw / 2.f, y0 + 13.f, LayerColor{255, 255, 255, a});
    for (int f = 0; f < 3; f++) {
        const float ry = y0 + 24.f + 24.f * float(f);
        if (f == g_dlg_field) g_layer.band(x0 + 8.f, ry, x1 - 8.f, ry + 20.f, [&](float, float y) { return LayerColor{120, 150, 230, 0.55f * a * (1.f - 0.4f * (y - ry) / 20.f)}; });
        g_layer.text(kFieldName[f], true, 7.6f, x0 + 16.f, ry + 14.f, LayerColor{235, 238, 255, a});
        const std::string v = std::string(f == g_dlg_field ? "< " : "  ") + field_value(f, g_dlg_cfg) + (f == g_dlg_field ? " >" : "");
        const float vw = g_layer.text(v, true, 7.6f, 0, 0, LayerColor{0, 0, 0, 0}, true);
        g_layer.text(v, true, 7.6f, x1 - 16.f - vw, ry + 14.f, LayerColor{255, 255, 255, a});
    }
    hint_line("Up/Down  Left/Right  ({l}/{r}: x10)  {select}: close", 5.6f, (x0 + x1) / 2.f, y1 - 5.f, x1 - x0 - 12.f, LayerColor{200, 205, 240, a});
}

// The CPU party's character picker (host, setup screen: L on the order column): a list of the roster, Up / Down (L / R: a page), Cross adds, Circle closes.
void picker(uint8_t* rdram, recomp_context* ctx, uint32_t pressed, float a) {
    if (pressed & BTN_CIRCLE) { g_dlg_open = false; play_se(rdram, ctx, 1); return; }
    if (g_pick_n <= 0) { g_dlg_open = false; return; }
    if (pressed & BTN_CROSS) { dissidia_tagteam_bp_add(g_pick_list[g_pick_sel]); g_dlg_open = false; play_se(rdram, ctx, 1); return; }
    if (pressed & BTN_UP) { g_pick_sel = (g_pick_sel + g_pick_n - 1) % g_pick_n; play_se(rdram, ctx, 1); }
    if (pressed & BTN_DOWN) { g_pick_sel = (g_pick_sel + 1) % g_pick_n; play_se(rdram, ctx, 1); }
    if (pressed & BTN_L) { g_pick_sel = std::max(0, g_pick_sel - 7); play_se(rdram, ctx, 1); }
    if (pressed & BTN_R) { g_pick_sel = std::min(g_pick_n - 1, g_pick_sel + 7); play_se(rdram, ctx, 1); }
    const float x0 = 150.f, x1 = 330.f, y0 = 44.f, y1 = 236.f;
    g_layer.band(x0, y0, x1, y1, [&](float x, float y) {
        const float edge = std::min({x - x0, x1 - x, y - y0, y1 - y, 2.f}) / 2.f;
        const float t = (y - y0) / (y1 - y0);
        return LayerColor{26 + 20 * (1 - t), 28 + 20 * (1 - t), 78 + 40 * (1 - t), 0.95f * a * std::max(0.f, edge)};
    });
    const char* title = "ADD CPU OPPONENT";
    const float tw = g_layer.text(title, true, 8.2f, 0, 0, LayerColor{0, 0, 0, 0}, true);
    g_layer.text(title, true, 8.2f, (x0 + x1) / 2.f - tw / 2.f, y0 + 13.f, LayerColor{255, 255, 255, a});
    const int vis = 8; const int top = std::clamp(g_pick_sel - vis / 2, 0, std::max(0, g_pick_n - vis));
    for (int i = 0; i < vis && top + i < g_pick_n; i++) {
        const int k = top + i; const float ry = y0 + 22.f + 20.f * float(i);
        if (k == g_pick_sel) g_layer.band(x0 + 8.f, ry, x1 - 8.f, ry + 18.f, [&](float, float y) { return LayerColor{120, 150, 230, 0.55f * a * (1.f - 0.4f * (y - ry) / 18.f)}; });
        g_layer.text(dissidia_tagteam_char_name(g_pick_list[k]), true, 7.6f, x0 + 16.f, ry + 13.f, LayerColor{235, 238, 255, a});
    }
    const char* hint = "Up/Down: choose   L/R: page   Cross: add   Circle: close";
    gs_hints(hint, (x0 + x1) / 2.f - gs_hints(hint, 0.f, 0.f, 6.f, LayerColor{}, LayerColor{}, true, 8.f) / 2.f, y1 - 5.f, 6.f, LayerColor{235, 238, 255, a}, LayerColor{235, 238, 255, a}, false, 8.f);
}

// ---- The battle lobby (docs/tag-team.md "Battle lobby"): Select on one of the player's own rows (not a CPU row) opens it. The host edits every row; the
// others see the host's settings. Mode first (it sets how many players the battle needs), then the battle's rules.
const char* const kStages[35] = {"Random", "Old Chaos Shrine", "Pandaemonium", "World of Darkness", "Lunar Subterrane", "The Rift", "Kefka's Tower", "Planet's Core",
    "Ultimecia's Castle", "Crystal World", "Dream's End", "Order's Sanctuary", "Edge of Madness", "Empyreal Paradox", "Sky Fortress Bahamut", "Orphan's Cradle",
    "Pandaemonium - Top Floor", "Crystal Tower", "Phantom Train", "M.S. Prima Vista", "Old Chaos Shrine (Omega)", "Pandaemonium (Omega)", "World of Darkness (Omega)",
    "Lunar Subterrane (Omega)", "The Rift (Omega)", "Kefka's Tower (Omega)", "Planet's Core (Omega)", "Ultimecia's Castle (Omega)", "Crystal World (Omega)",
    "Dream's End (Omega)", "Order's Sanctuary (Omega)", "Edge of Madness (Omega)", "Empyreal Paradox (Omega)", "Sky Fortress Bahamut (Omega)", "Orphan's Cradle (Omega)"};   // the round dialog's list, in its order
const char* const kStrName[9] = {"Minimal", "Very Low", "Low (Actions)", "Low (Equipment)", "Average", "High (Equipment)", "High (Actions)", "Very High", "Maximum"};   // retail's CPU STRENGTH labels 1..9 (read off the Tournament round dialog)
const char* const kRules[6] = {"None", "Official", "Official (Skill)", "EX Centric", "Assist Centric", "BRV Centric"};
const char* const kJudge[5] = {"None", "Cosmos Judgment", "Chaos Judgment", "Double Judgment", "Random"};
struct LobbyMode { uint8_t mode, size; const char* label; const char* help; bool teams = false; };
bool ms_row_on(int i, bool online);   // the Mode Select's rows (below)
bool title3_old(); const char* mode3_title(); const char* mode3_sub();   // the online mode-3 screens' title (below)
const LobbyMode kLobbyModes[] = {
    // 1 vs 1 Duel and Tag Duel are no longer offered (the engine code stays; PSPRECOMP_TAGTEAM_* debug overrides still
    // reach it)
    {1, 1, "Team 1 vs 1", "One fighter a side, with tag-ins"},   // online only (ms_row_on)
    {1, 2, "Team 2 vs 2", "Two fighters per team"},
    {1, 3, "Team 3 vs 3", "Three fighters per team"},
    {3, 4, "Free-for-all", "Every fighter for themselves (up to 4)"},
    {3, 4, "Custom", "Pick your team: two or more teams, up to six fighters", true},   // online only (ms_row_on), a Free-for-all whose players pick teams
};
constexpr int kLobbyModeCount = sizeof kLobbyModes / sizeof kLobbyModes[0];
int lobby_mode_index(const uint8_t* L) { const bool tp = L[0] == 3 && dissidia_tagteam_lobby_teamplay(); if (const int pr = L[0] == 3 ? dissidia_tagteam_lobby_preset() : 0) { for (int i = 0; i < kLobbyModeCount; i++) if (kLobbyModes[i].mode == 1 && kLobbyModes[i].size == pr) return i; } for (int i = 0; i < kLobbyModeCount; i++) if (kLobbyModes[i].mode == L[0] && (L[0] == 3 ? kLobbyModes[i].teams == tp : kLobbyModes[i].size == L[1])) return i; return 0; }
int lobby_needed(const uint8_t*) { return 2; }   // players the room needs: party members fill the other places in team and free-for-all battles
bool teams12_on() { static const bool o = ENV_HOT("PSPRECOMP_TAGTEAM_TEAMS12_OLD") != nullptr; return !o && dissidia_tagteam_ownteams_on() && dissidia_tagteam_lobby_teamplay(); }   // the Teams mode holds up to 12 seats (players + CPU rows; ON STAGE fight, the rest wait). =1: six
std::atomic<int> g_ffa_humans{0};   // the players in the online room (ffao_rows): a Free-for-all has a row for each of them, however many
int ffa_seats_max() { if (!teams12_on() && spshared_on() && dissidia_tagteam_lobby_sp() && !dissidia_tagteam_ffasolo_on()) return 4;   /* offline: you and three CPUs (g_ffa_cfg) */ static const bool s16o = ENV_HOT("PSPRECOMP_TAGTEAM_SEATS16_OLD") != nullptr; return teams12_on() ? (s16o ? 12 : 16) : dissidia_tagteam_ownteams_on() ? std::max(6, g_ffa_humans.load(std::memory_order_relaxed)) : 4; }   // teams on the online Free-for-all screen: six with our own teams (a Free-for-all of six fighters), else four
bool ffaqueue_old() { static const bool v = ENV_HOT("PSPRECOMP_TAGTEAM_FFAQUEUE_OLD") != nullptr; return v; }
int lobby_fighters(const uint8_t* L, int players) { if (L[0] == 3 && L[2] && teams12_on()) return std::clamp<int>(dissidia_tagteam_presets_full_old() ? L[1] : std::max<int>(L[1], players), 2, ffa_seats_max()); return L[0] == 1 ? 2 * L[1] : L[0] == 3 ? (L[2] ? (L[1] > 4 && ffa_seats_max() > 4 ? 6 : 4) : std::clamp(players, 2, dissidia_tagteam_ownteams_on() && !ffaqueue_old() ? 16 : 4)) : 2; }   // (CPU fill: free-for-all of four)   // fighters on the stage at once
bool ffa_fill_hidden() { static const bool o = ENV_HOT("PSPRECOMP_TAGTEAM_FFAFILL_OLD") != nullptr; return !o; }
int ffa_first_slot() { static const bool o = ENV_HOT("PSPRECOMP_TAGTEAM_FFACUR_OLD") != nullptr; std::fprintf(stderr, "[FFACUR] players screen opens with the cursor on P%d\n", o ? 2 : 1); return o ? 1 : 0; }
std::string lobby_summary(const uint8_t* L) {
    return std::string(kLobbyModes[lobby_mode_index(L)].label) + "  /  " + kStages[std::min<int>(L[4], 34)] + "  /  " + kRules[std::min<int>(L[5], 5)] + "  /  " + kJudge[std::min<int>(L[6], 4)];
}
const LayerColor kTeamCol[6] = {{40, 110, 230, 1.f}, {220, 60, 70, 1.f}, {50, 170, 90, 1.f}, {230, 160, 30, 1.f}, {150, 60, 190, 1.f}, {30, 160, 170, 1.f}};
const char kTeamLetter[6] = {'A', 'B', 'C', 'D', 'E', 'F'};
int ffao_fpp_floor();   // below
// The host's FIGHTERS row: 1 and 2 are per player and fit any team; from 3 up it is a team total, never below the biggest team's members (humans + CPU rows): those numbers are skipped.
bool fpp_step_floor(int dir) {
    const int fl = partypanel_old_menu() ? 0 : ffao_fpp_floor();
    for (int g = 0; g < 6; g++) { dissidia_tagteam_lobby_fpp_step(dir); if (const int f = dissidia_tagteam_lobby_fpp(); f < 3 || f >= fl) break; }
    return true;
}
constexpr int kLobbyRows = 21;   //    //   //   //   // MODE, STAGE, RULES, JUDGMENT, EX BURST, ASSIST, CPU FILL, CPU STRENGTH, PLAYERS (single player free-for-all), ALL CPUs
int g_all_str = 5;   // the ALL CPUs row's strength (1..9)
uint32_t g_sp_screen_last = 0;
uint32_t g_sp_screen_last_fwd() { return g_sp_screen_last; }   // the single player setup screen the lobby opened over (sp_draw)
bool g_no_allcpu = ENV_HOT("PSPRECOMP_TAGTEAM_NOALLCPU") != nullptr;
// The rows the dialog shows (logical row numbers): single player has no ASSIST row (Square on the setup screen toggles it), CPU STRENGTH only with CPU FILL on.
// TAG-IN offline can also be Off: every player and CPU has one fighter. In the team modes that is FIGHTERS 1; the split screen's Free-for-all has its own switch.
bool lobby_split_ffa(const uint8_t* L) { return L[0] == 3 && !dissidia_tagteam_lobby_teamplay() && dissidia_split_local_players() > 1; }
bool lobby_tag_choice(const uint8_t* L) { return dissidia_tagteam_lobby_sp() && spshared_on() && ((L[0] == 3 && dissidia_tagteam_lobby_preset()) || lobby_split_ffa(L)); }
bool lobby_tag_off(const uint8_t* L) { return lobby_tag_choice(L) && (lobby_split_ffa(L) ? dissidia_split_ffa_notag() : dissidia_tagteam_lobby_fpp() == 1); }
void lobby_tag_step(const uint8_t* L, int dir) {   // Menu + KO, KO only, Off (with local players there is no tag menu: On a KO, Off)
    const bool split = dissidia_split_local_players() > 1; const int first = split ? 1 : 0, n = 3 - first;
    const int cur = lobby_tag_off(L) ? 2 : split || (dissidia_tagteam_lobby_tagrule() & 1) ? 1 : 0, nx = first + (cur - first + dir + n) % n;
    if (lobby_split_ffa(L)) { dissidia_split_ffa_notag_set(nx == 2); return; }
    const int want = nx == 2 ? 1 : 2; if ((cur == 2) != (nx == 2)) for (int i = 0; i < 5 && dissidia_tagteam_lobby_fpp() != want; i++) dissidia_tagteam_lobby_fpp_step(want == 1 ? -1 : 1);
    if (!split && nx < 2 && (dissidia_tagteam_lobby_tagrule() & 1) != nx) dissidia_tagteam_lobby_tagrule_step(0, 1);
}
int lobby_visible(const uint8_t* L, int out[kLobbyRows]) {
    int n = 0; const bool sp = dissidia_tagteam_lobby_sp();
    static const bool split_rows = std::getenv("PSPRECOMP_SPLIT_LOBBY") != nullptr;   // split screen is not offered to players yet (docs/split-screen.md)
    if (split_rows && sp && !(L[0] == 3 && dissidia_tagteam_lobby_teamplay() && !dissidia_tagteam_lobby_preset())) { out[n++] = 19; if (dissidia_split_local_players() == 2) out[n++] = 20; }   // split screen on this PC: first, single player only
    const bool spr = sp && !(spshared_on() && dissidia_tagteam_ffasolo_on() && L[0] == 3 && !dissidia_tagteam_sp_plan_rules());   // offline without the online Free-for-all's rows
    for (int r = 1; r < 19; r++) { if (r == 4) continue; /* EX BURST rule: not offered (freeze always; keep fighting is a debug setting, docs Batch sixty-six) */ if (r == 5 && (sp ? !spshared_on() : (L[0] == 3 && !ENV_HOT("PSPRECOMP_TAGTEAM_FFAASSISTROW_OLD")))) continue; /* FFA: assist is always on, no row */ if (r == 7 && !L[2]) continue; if ((r == 6 || r == 7) && L[0] == 3 && ffa_fill_hidden()) continue; /* no CPU fill in the Free-for-all (the
                                                                                                                                                                                                                                                                                                                                                                                                                      players screen sets every CPU) */ if ((r == 6 || r == 7 || r == 9) && (!sp || spshared_on()) && L[0] == 3 && !ENV_HOT("PSPRECOMP_TAGTEAM_FFAMENU_OLD")) continue; /* the online Free-for-all's CPU teams and
                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                        their STRENGTH are on the players
                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                        screen: no CPU FILL / CPU STRENGTH / ALL
                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                        CPUs here */ if ((r == 6 || r == 7) && !sp && !ENV_HOT("PSPRECOMP_TAGTEAM_LOBBYCPUROWS_OLD")) continue; /* online, the CPU rows of the setup screen
                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                   carry their own strength; CPU FILL / CPU
                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                   STRENGTH did nothing for CPUs added
                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                   later */ if (r == 7 && sp && !ENV_HOT("PSPRECOMP_TAGTEAM_SPCPUROWS_OLD")) continue; /* single player keeps ONE CPU row (CPU
                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                          FILL); the strength of the round dialog
                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                          / setup screen applies */ if (r == 8 && (!(sp && L[0] == 3) || spshared_on())) continue; if (r == 9 && (g_no_allcpu || !dissidia_tagteam_lobby_editable())) continue; if (r == 11 && (sp || L[0] != 3 || !ENV_HOT("PSPRECOMP_TAGTEAM_FFAMENU_OLD"))) continue;   if (r == 12 && (spr || L[0] != 3 || !dissidia_tagteam_lobby_teamplay() || dissidia_tagteam_lobby_preset() || ENV_HOT("PSPRECOMP_TAGTEAM_ROTATE_OLD"))) continue; /* ON STAGE: the Teams mode only */ if (r >= 14 && r <= 16 && sp && lobby_tag_off(L)) continue; if (r >= 13 && !(r == 17 && sp && spshared_on()) && !(r == 13 && lobby_tag_choice(L)) && (r <= 17 || ENV_HOT("PSPRECOMP_TAGTEAM_BANTERROWFFA_OLD")) && (spr || L[0] != 3 || (!dissidia_tagteam_lobby_teamplay() && (r > 16 || ENV_HOT("PSPRECOMP_TAGTEAM_FFATAG_OLD"))) || ENV_HOT("PSPRECOMP_TAGTEAM_TAGRULEROWS_OLD"))) continue; /* the tag-in rules: the Teams mode and the
                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                        plain online Free-for-all */ if (r == 17 && ((sp && !spshared_on()) || L[0] != 3 || !dissidia_tagteam_lobby_teamplay() || ENV_HOT("PSPRECOMP_TAGTEAM_FIGHTERS_OLD"))) continue; /* FIGHTERS per player: the Teams mode */ if (r == 18 && (spr || ENV_HOT("PSPRECOMP_TAGTEAM_BANTERROW_OLD"))) continue; /* BANTER INTRO: online only */ out[n++] = r; }
    return n;
}
const char* kLobbyRowName[kLobbyRows] = {"MODE", "STAGE", "RULES", "JUDGMENT", "EX BURST", "ASSIST", "CPU FILL", "CPU STRENGTH", "PLAYERS", "ALL CPUs", "CHASE SLOW", "TEAMS", "ON STAGE", "TAG-IN", "TAG COOLDOWN", "TAG COST", "TAG TIMING", "FIGHTERS", "BANTER INTRO", "LOCAL PLAYERS", "SPLIT VIEW"};
// test aid PSPRECOMP_TEST_LOBBYROWS=1 (tools/tagteam_test.py checks): the rows the battle lobby shows, logged (when they change, with `dedupe`)
void lobby_rows_log(const uint8_t* L, bool host, bool sp, const int* vis, int rows, bool dedupe) {
    static std::string last; std::string cur; for (int i = 0; i < rows; i++) { if (i) cur += ","; cur += kLobbyRowName[vis[i]]; }
    char hd[64]; std::snprintf(hd, sizeof hd, "sp %d host %d mode %d assist %d: ", (int)sp, (int)host, (int)L[0], (int)L[5]);
    if (!dedupe || cur != last) { last = cur; std::fprintf(stderr, "[TTLOBBYROWS] %s%s\n", hd, cur.c_str()); }
}
int join_lost() { const uint32_t m = dissidia_split_local_players() > 1 ? psp_input_local_missing() : 0u; for (int p = 0; p < 4; p++) if (m >> p & 1u) return p + 1; return 0; }   // the first local player without a controller, 0 = everybody has one
std::string lobby_value(int r, const uint8_t* L) {
    switch (r) {
    case 0: return kLobbyModes[lobby_mode_index(L)].label;
    case 1: return kStages[std::min<int>(L[4], 34)];
    case 2: return kRules[std::min<int>(L[5], 5)];
    case 3: return kJudge[std::min<int>(L[6], 4)];
    case 4: return L[7] ? "Keep fighting" : "Freeze";
    case 5: if (dissidia_tagteam_lobby_sp()) return dissidia_tagteam_noassist() ? "Off" : "On"; return ENV_HOT("PSPRECOMP_TAGTEAM_ASSISTLABEL_OLD") ? (L[8] ? "On" : "Off") : (L[8] ? "Normal" : "Partner");
    case 6: return L[2] ? "On" : "Off";
    case 10: return L[9] ? "Chasers only" : "Everyone (retail)";
    case 11: { const int ns = (L[1] > 4 && L[2] && ffa_seats_max() > 4) ? 6 : 4; bool deflt = true; for (int i = 0; i < ns; i++) if (dissidia_tagteam_lobby_team_of(i) != i) deflt = false;
               if (deflt) return "Free-for-all  >"; std::string v; for (int i = 0; i < ns; i++) { if (i) v += " "; v += kTeamLetter[std::clamp(dissidia_tagteam_lobby_team_of(i), 0, 5)]; } return v + "  >"; }
    case 8: { const int n = dissidia_tagteam_ffa_players(), h = std::clamp(dissidia_split_local_players(), 1, n); std::string v = "P1"; for (int p = 1; p < h; p++) v += " P" + std::to_string(p + 1); return v + (n > h ? " + " + std::to_string(n - h) + " CPU  >" : "  >"); }   // (local players of split screen)
    case 9: return kStrName[std::clamp(g_all_str, 1, 9) - 1];
    case 13: if (lobby_tag_choice(L)) { if (lobby_tag_off(L)) return "Off"; if (dissidia_split_local_players() > 1) return "On a KO"; } return (dissidia_tagteam_lobby_tagrule() & 1) ? "KO only" : "Menu + KO";
    case 14: { const int c = dissidia_tagteam_tagrule_cd_secs(dissidia_tagteam_lobby_tagrule()); return c ? std::to_string(c) + " s" : "Off"; }
    case 15: return (dissidia_tagteam_lobby_tagrule() & 16) ? "Free" : "1 assist bar";
    case 16: return (dissidia_tagteam_lobby_tagrule() & 32) ? "Any time" : "Neutral only";
    case 17: { const int f = dissidia_tagteam_lobby_fpp(); if (dissidia_tagteam_budget_on()) { return std::to_string(f) + " per team"; } return std::to_string(f) + " per player"; }
    case 20: return ge_draw_split_stack() ? "Top / Bottom" : "Side by side";
    case 19: { const std::string v = dissidia_split_ui_label(); return (v.empty() ? "1" : v) + (join_lost() ? "  !  >" : "  >"); }
    case 12: { const int c = dissidia_tagteam_lobby_stagecap(); return c ? std::to_string(c) + " fighters" : "Everyone (up to 6)"; }
    case 18: return dissidia_tagteam_lobby_banter() == 0 ? "Off (short intro)" : "On (long intro)";
    default: return kStrName[std::clamp<int>(L[3], 1, 9) - 1];
    }
}
void lobby_change(int r, int dir, uint8_t* L) {
    switch (r) {
    case 0: { const int k = (lobby_mode_index(L) + dir + kLobbyModeCount) % kLobbyModeCount; L[0] = kLobbyModes[k].mode; L[1] = kLobbyModes[k].size; break; }
    case 1: {   // only the stages the game lists (a locked one cannot be picked: the battle would load another)
        uint8_t vis[35]; const int n = dissidia_tagteam_stage_visible(vis);
        if (n <= 0) { L[4] = static_cast<uint8_t>((L[4] + dir + 35) % 35); break; }
        int k = 0; for (int i = 0; i < n; i++) if (vis[i] <= L[4]) k = i;   // the listed stage at or below the current one
        if (vis[k] == L[4]) k = (k + dir + n) % n; else if (dir > 0) k = (k + 1) % n;   // (a stage that is not listed: the next listed one in the direction pressed)
        L[4] = vis[k]; break; }
    case 2: L[5] = static_cast<uint8_t>((L[5] + dir + 6) % 6); break;
    case 3: L[6] = static_cast<uint8_t>((L[6] + dir + 5) % 5); break;
    case 4: L[7] ^= 1; break;
    case 5: if (dissidia_tagteam_lobby_sp()) dissidia_tagteam_noassist_set(!dissidia_tagteam_noassist()); else L[8] ^= 1; break;
    case 6: L[2] ^= 1; break;
    case 10: L[9] ^= 1; break;
    case 8: case 11: break;
    case 12: dissidia_tagteam_lobby_stagecap_step(dir); break;
    case 18: dissidia_tagteam_lobby_banter_step(); break;
    case 17: fpp_step_floor(dir); break;
    case 20: dissidia_split_stack_set(!ge_draw_split_stack()); break;
    case 13: if (lobby_tag_choice(L)) { lobby_tag_step(L, dir); break; } [[fallthrough]];
    case 14: case 15: case 16: dissidia_tagteam_lobby_tagrule_step(r - 13, dir); break;
    case 9: {   // every CPU at once: CPU fill, the CPU partners, the free-for-all players, (single player) the enemy rounds' STRENGTH
        g_all_str = std::clamp(g_all_str + dir, 1, 9); L[3] = static_cast<uint8_t>(g_all_str);
        const bool sp = dissidia_tagteam_lobby_sp(); dissidia_tagteam_all_cpu_strength(g_all_str, sp);
        if (sp && okp(g_sp_screen_last) && !ENV_HOT("PSPRECOMP_TAGTEAM_ALLCPU_NOENEMY"))
            for (uint32_t i = 0; i < 5; i++) { uint8_t& t = g_ram[psp_off((g_sp_screen_last + 0xA5Bu + 0x16DCu * i))]; if (t <= 8) t = static_cast<uint8_t>(g_all_str - 1); }
        break;
    }
    default: L[3] = static_cast<uint8_t>(std::clamp(int(L[3]) + dir, 1, 9)); break;
    }
}
// Single player: the party rows of the Tournament screen (character, CPU flag) for the lobby's right half.
uint8_t g_sp_rows_c[5] = {}; int g_sp_rows_n = 0;   // set by sp_draw every frame
// ---- Full-screen screens in the game's look: opaque pale-lavender background like the Tournament screen, a dark navy title band that fades out to the right (as "Party A"),
// the selected row in the menus' blue band with white text, idle rows with a thin line under them, a navy button bar at the bottom.
constexpr float kScrW = 480.f, kScrH = 272.f;
// Styled after the retail Options screen: periwinkle ground with soft swirls, navy title ribbon with a white serif
// title, pale bevelled bars with blue bullets and the value between blue triangles, the selected bar royal blue with
// the pointing hand, and a navy help panel with the button hints at the bottom.
bool style_old() { static const bool v = ENV_HOT("PSPRECOMP_TAGTEAM_LOBBYSTYLE_OLD") != nullptr; return v; }
void gs_tri(float cx, float cy, float r, bool right, LayerColor c);
// The retail Group Battle look, drawn with the game's own menu art (dissidia_menu_art): pale lavender ground with scan
// lines, retail-style headings, chamfered plates (the selected one deep blue with a light sweep), a gliding pointing
// hand and framed white panels with gems. A newly opened screen slides its rows in one after another.
bool look_old() { static const bool v = ENV_HOT("PSPRECOMP_TAGTEAM_MENULOOK_OLD") != nullptr; return v; }
struct LookAnim { int64_t t0 = 0, last = 0, hand_ms = 0, sel_t = 0; std::string title; int row = 0; float hx = -1.f, hy = -1.f, sel_y = -1.f, sel_x = -1.f; bool logged = false; } g_la;
float la_t() { return float(steady_ms() - g_la.t0) / 1000.f; }
float la_ease(float t) { t = std::clamp(t, 0.f, 1.f); return 1.f - (1.f - t) * (1.f - t) * (1.f - t); }
void la_art(int which, int sx, int sy, int sw, int sh, float x, float y, float w, float h, float a) {
    const dissidia::GimImage* g = dissidia_menu_art(which);
    if (g && a > 0.f) g_layer.image(g->rgba.data(), g->w, g->h, sx, sy, sw, sh, x, y, w, h, a);
}
void la_gem(float x, float y, float w, float h, float a = 1.f) { la_art(2, 64, 0, 31, 25, x, y, w, h, a); }   // (the party setting sheet's pale gem)
// a chamfered plate: style 0 silver, 1 selected (deep blue), 2 blue team, 3 red team; ends cut at 45 degrees over `c` units
void la_plate(float x0, float x1, float y, float h, int style, float c = -1.f) {
    if (c < 0.f) c = h * 0.5f;
    const float cy = y + h / 2.f;
    g_layer.band(x0, y, x1, y + h, [&](float x, float yy) {
        const float dx = std::min(x - x0, x1 - x), half = h / 2.f * std::min(1.f, dx / c), dy = std::fabs(yy - cy);
        const float e = (half - dy) * (dx < c ? 0.707f : 1.f), m = std::clamp(e * 2.f, 0.f, 1.f);
        if (m <= 0.f) return LayerColor{0, 0, 0, 0};
        const float t = (yy - y) / h;
        LayerColor col;
        if (e < 0.8f) col = style == 1 ? LayerColor{20, 16, 110, 1.f} : style == 2 ? LayerColor{30, 50, 140, 1.f} : style == 3 ? LayerColor{120, 30, 50, 1.f} : LayerColor{124, 126, 168, 1.f};
        else if (style == 1) { col = LayerColor{96 - 60 * t, 88 - 64 * t, 255 - 75 * t, 1.f}; if (t < 0.5f) { const float k = 40.f * (1.f - 2.f * t); col.r += k; col.g += k; col.b = std::min(255.f, col.b + k * 0.3f); } }
        else if (style == 2) col = LayerColor{110 - 60 * t, 150 - 60 * t, 245 - 35 * t, 1.f};
        else if (style == 3) col = LayerColor{240 - 50 * t, 110 - 60 * t, 120 - 50 * t, 1.f};
        else col = LayerColor{252 - 46 * t, 252 - 44 * t, 255 - 27 * t, 1.f};
        col.a *= m; return col;
    });
}
// the light sweep over a plate, at phase p (0..1)
void la_shine_now(float x0, float x1, float y, float h, float p, float c);
// Drawn last in the frame (MenuLayer::late), so its sweep redraws only the plate.
float la_shine_p(int64_t ms) { const float t = float(ms) / 450.f; return dissidia::MenuLayer::late_old() ? std::floor(t * 12.f) / 12.f : t; }
void la_shine(float x0, float x1, float y, float h, float p, float c = -1.f) { g_layer.late([=] { la_shine_now(x0, x1, y, h, p, c); }); }
void la_shine_now(float x0, float x1, float y, float h, float p, float c) {
    if (c < 0.f) c = h * 0.5f;
    const float cy = y + h / 2.f, w = x1 - x0, sx = x0 - 0.2f * w + p * 1.4f * w;
    g_layer.band(std::max(x0, sx - 0.12f * w - h), y, std::min(x1, sx + 0.12f * w + h), y + h, [&](float x, float yy) {
        const float dx = std::min(x - x0, x1 - x), half = h / 2.f * std::min(1.f, dx / c), dy = std::fabs(yy - cy);
        const float m = std::clamp((half - dy - 1.f) * 2.f, 0.f, 1.f), d = std::fabs((x - sx) + (yy - cy) * 0.6f);
        return LayerColor{255, 255, 255, 0.55f * m * std::clamp(1.f - d / (0.07f * w), 0.f, 1.f)};
    });
}
void la_background() {
    const int64_t now = steady_ms();
    if (now - g_la.last > 400) { g_la.t0 = now; g_la.hx = g_la.hy = -1.f; g_la.sel_y = -1.f; g_la.title.clear(); }
    g_la.last = now; g_la.row = 0;
    g_layer.band(0.f, 0.f, kScrW, kScrH, [&](float x, float y) { const float t = y / kScrH; return LayerColor{238 - 38 * t + 4 * (x / kScrW), 238 - 36 * t, 252 - 20 * t, 1.f}; });
    g_layer.band(0.f, 0.f, kScrW, kScrH, [&](float x, float y) {   // the lighter diagonal sweep
        const float d = (x / kScrW) * 0.8f - (y / kScrH) * 0.6f + 0.35f, k = std::clamp(1.f - std::fabs(d - 0.5f) * 3.2f, 0.f, 1.f);
        return LayerColor{255, 255, 255, 0.30f * k};
    });
    const dissidia::GimImage* wing = dissidia_menu_art(0); const dissidia::GimImage* crest = dissidia_menu_art(1);
    if (wing) g_layer.image(wing->rgba.data(), wing->w, wing->h, 0, 0, wing->w, wing->h, 250.f, -10.f, 290.f, 290.f, 0.55f);
    if (crest) g_layer.image(crest->rgba.data(), crest->w, crest->h, 0, 0, crest->w, crest->h, -40.f, 120.f, 200.f, 200.f, 0.07f);
    g_layer.band(0.f, 0.f, kScrW, kScrH, [&](float, float y) { return std::fmod(y, 2.f) < 0.5f ? LayerColor{255, 255, 255, 0.16f} : LayerColor{255, 255, 255, 0.f}; });   // the setup screen's fine lines
    if (!g_la.logged) { g_la.logged = true; std::fprintf(stderr, "[MENULOOK] retail look: wing %s, crest %s, parts %s\n", wing ? "loaded" : "MISSING", crest ? "loaded" : "MISSING", dissidia_menu_art(2) ? "loaded" : "MISSING"); }
}
void la_title(const std::string& s, const std::string& sub) {
    if (s != g_la.title) { if (!g_la.title.empty()) { g_la.t0 = steady_ms(); g_la.hx = g_la.hy = -1.f; g_la.sel_y = -1.f; } g_la.title = s; }
    g_layer.band(0.f, 0.f, kScrW, 30.f, [&](float, float y) { return LayerColor{255 - 19 * y / 30.f, 255 - 19 * y / 30.f, 255 - 3 * y / 30.f, 0.66f - 0.2f * y / 30.f}; });
    g_layer.band(0.f, 30.f, kScrW, 32.f, [&](float x, float) { return LayerColor{40, 36, 120, std::max(0.f, 1.f - x / kScrW)}; });
    const float e = la_ease(la_t() / 0.3f), keep = g_layer.opacity;
    g_layer.set_shift(-14.f * (1.f - e)); g_layer.opacity = keep * e;
    const float x0 = 12.f, base = 23.5f, em = 16.5f;
    for (const auto& o : {std::pair<float, float>{1.1f, 1.1f}, {-0.6f, 0.f}, {0.6f, 0.f}, {0.f, -0.6f}, {0.f, 0.8f}})
        g_layer.serif_caps(s, em, 0.74f, 0.5f, x0 + o.first, base + o.second, LayerColor{30, 28, 70, 0.9f});
    g_layer.serif_caps(s, em, 0.74f, 0.5f, x0, base, LayerColor{246, 246, 255, 1.f});
    g_layer.set_shift(0.f); g_layer.opacity = keep;
    if (!sub.empty()) {   // the breadcrumb between two gems, fading in after the title
        const float tw0 = g_layer.serif_caps(s, em, 0.74f, 0.5f, 0, 0, LayerColor{0, 0, 0, 0}, true);
        float cem = 7.2f; const float cx = x0 + tw0 + 12.f, room = kScrW - 12.f - cx - 28.f;
        float w = g_layer.text(sub, true, cem, 0, 0, LayerColor{0, 0, 0, 0}, true); if (w > room && room > 40.f) { cem *= room / w; w = room; }
        const float a = la_ease((la_t() - 0.12f) / 0.3f);
        la_gem(cx, 15.f, 8.f, 6.5f, a);
        g_layer.text(sub, true, cem, cx + 12.f, 21.f, LayerColor{50, 60, 190, a});
        la_gem(cx + 16.f + w, 15.f, 8.f, 6.5f, a);
    }
}
// a framed white panel (the retail dialogs): soft shadow, white body, a lavender rim and an inner white line; gems on the edges of a big one
void la_card(float x0, float y0, float x1, float y1) {
    const float r = 4.f;
    auto rr = [&](float x, float y, float ax0, float ay0, float ax1, float ay1, float rad) {   // inside distance of a rounded rectangle
        const float cx = std::clamp(x, ax0 + rad, ax1 - rad), cy = std::clamp(y, ay0 + rad, ay1 - rad), dx = x - cx, dy = y - cy;
        const bool corner = (x < ax0 + rad || x > ax1 - rad) && (y < ay0 + rad || y > ay1 - rad);
        return corner ? rad - std::sqrt(dx * dx + dy * dy) : std::min({x - ax0, ax1 - x, y - ay0, ay1 - y});
    };
    g_layer.band(x0 - 2.f, y0 - 1.f, x1 + 5.f, y1 + 5.f, [&](float x, float y) { const float d = rr(x, y, x0 + 1.f, y0 + 2.f, x1 + 3.f, y1 + 3.f, r + 2.f); return LayerColor{40, 40, 100, 0.22f * std::clamp((d + 2.5f) / 3.f, 0.f, 1.f)}; });
    g_layer.band(x0, y0, x1, y1, [&](float x, float y) {
        const float d = rr(x, y, x0, y0, x1, y1, r), m = std::clamp(d * 2.f, 0.f, 1.f), t = (y - y0) / (y1 - y0);
        if (m <= 0.f) return LayerColor{0, 0, 0, 0};
        if (d < 0.9f) return LayerColor{150, 154, 200, m};
        if (d > 1.3f && d < 1.9f) return LayerColor{255, 255, 255, 1.f};
        return LayerColor{255 - 16 * t, 255 - 16 * t, 255 - 4 * t, 0.94f};
    });
    if (y1 - y0 > 40.f && x1 - x0 > 120.f) { la_gem((x0 + x1) / 2.f - 4.5f, y0 - 3.5f, 9.f, 7.f); la_gem((x0 + x1) / 2.f - 4.5f, y1 - 3.5f, 9.f, 7.f); la_gem(x0 - 4.5f, (y0 + y1) / 2.f - 3.5f, 9.f, 7.f); la_gem(x1 - 4.5f, (y0 + y1) / 2.f - 3.5f, 9.f, 7.f); }
}
// the hand at a row: glides from the last row (eased, ~120 ms) and bobs (eight steps a second, so the frame cache keeps every pose)
void la_hand(float tx, float ty) {
    const int64_t now = steady_ms(); const float dt = g_la.hand_ms ? std::min(0.1f, float(now - g_la.hand_ms) / 1000.f) : 1.f; g_la.hand_ms = now;
    if (g_la.hy < 0.f) { g_la.hx = tx; g_la.hy = ty; }
    else { const float k = std::min(1.f, dt * 16.f); g_la.hx += (tx - g_la.hx) * k; g_la.hy += (ty - g_la.hy) * k; if (std::fabs(tx - g_la.hx) < 0.3f) g_la.hx = tx; if (std::fabs(ty - g_la.hy) < 0.3f) g_la.hy = ty; }
    const bool lo = dissidia::MenuLayer::late_old();
    const float bob = 1.6f * std::sin(lo ? float((now / 125) % 8) * 0.785398f : float(now % 1000) / 1000.f * 6.2832f);
    const float hx = g_la.hx + bob, hy = g_la.hy;
    g_layer.late([=] { dissidia_menu_draw_hand(g_layer, hx, hy, 1.f); });
}
void la_row(float x0, float x1, float y, float h, bool sel, const std::string& name, const std::string& val, bool arrows, float em) {
    const int idx = g_la.row++; const float e = la_ease((la_t() - 0.08f - 0.035f * float(idx)) / 0.22f), keep = g_layer.opacity;
    if (e < 1.f) { g_layer.set_shift(18.f * (1.f - e)); g_layer.opacity = keep * e; }
    const float cy = y + h * 0.5f, by = cy + em * 0.36f;
    la_plate(x0, x1, y, h, sel ? 1 : 0, std::min(9.f, h * 0.5f));
    if (sel) {   // the light sweep once when the cursor lands
        if (std::fabs(g_la.sel_y - y) > 0.5f || std::fabs(g_la.sel_x - x0) > 0.5f) { g_la.sel_y = y; g_la.sel_x = x0; g_la.sel_t = steady_ms(); }
        const float p = la_shine_p(steady_ms() - g_la.sel_t);
        if (p < 1.f) la_shine(x0, x1, y, h, p, std::min(9.f, h * 0.5f));
    }
    const LayerColor tc = sel ? LayerColor{255, 255, 255, 1.f} : LayerColor{40, 42, 66, 1.f};
    auto put = [&](const std::string& t, float x) {
        if (sel) g_layer.text(t, true, em, x + 0.6f, by + 0.6f, LayerColor{20, 10, 80, 0.55f});
        g_layer.text(t, true, em, x, by, tc);
    };
    const float bx = x0 + 13.f;
    la_gem(bx, cy - 2.6f, 6.4f, 5.2f, sel ? 1.f : 0.85f);
    put(name, bx + 11.f);
    if (!val.empty()) {
        // right-aligned as Settings has it: the right arrow never moves, so values line up down the list
        const float vx1 = x1 - 26.f, room = vx1 - 16.f - (bx + 11.f + g_layer.text(name, true, em, 0, 0, LayerColor{0, 0, 0, 0}, true)); float vw = g_layer.text(val, true, em, 0, 0, LayerColor{0, 0, 0, 0}, true);
        if (vw > room && room > 20.f) { em *= room / vw; vw = room; }   // (a long value never runs into the row's name)
        put(val, vx1 - vw);
        if (arrows) {
            const LayerColor tcol = sel ? LayerColor{255, 255, 255, 1.f} : LayerColor{70, 74, 200, 1.f};
            gs_tri(vx1 - vw - 9.f, cy, 3.4f, false, tcol);
            gs_tri(vx1 + 9.f, cy, 3.4f, true, tcol);
        }
    }
    if (e < 1.f) { g_layer.set_shift(0.f); g_layer.opacity = keep; }
    if (sel) la_hand(x0 - 22.f, cy - 12.f);
}
bool look_new() { return !look_old() && !style_old(); }
void gs_background() {
    if (look_new()) { la_background(); return; }
    g_layer.band(0.f, 0.f, kScrW, kScrH, [&](float x, float y) { const float t = y / kScrH; return LayerColor{230 - 18 * t + 6 * (x / kScrW), 234 - 16 * t, 252 - 8 * t, 1.f}; });
    if (style_old()) { g_layer.band(0.f, 36.f, kScrW, 37.f, [&](float, float) { return LayerColor{170, 176, 220, 1.f}; }); return; }
    g_layer.band(0.f, 0.f, kScrW, kScrH, [&](float x, float y) {   // a lighter diagonal sweep from the top right, a darker lavender haze at the lower left (the retail ground)
        const float d = (x / kScrW) * 0.8f - (y / kScrH) * 0.6f + 0.35f, k = std::clamp(1.f - std::fabs(d - 0.5f) * 3.2f, 0.f, 1.f);
        return LayerColor{255, 255, 255, 0.34f * k};
    });
    g_layer.glow(400.f, 70.f, 90.f, LayerColor{255, 255, 255, 0.22f});
    g_layer.glow(60.f, 230.f, 110.f, LayerColor{150, 150, 215, 0.20f});
    g_layer.glow(440.f, 200.f, 70.f, LayerColor{255, 255, 255, 0.18f});
}
void gs_title(const std::string& s, const std::string& sub = std::string()) {
    if (look_new()) { la_title(s, sub); return; }
    if (style_old()) {
        g_layer.band(0.f, 8.f, kScrW, 30.f, [&](float x, float y) {
            const float t = (y - 8.f) / 22.f, fade = x < 450.f ? 1.f : std::max(0.f, 1.f - (x - 450.f) / 30.f);
            return LayerColor{22 + 28 * (1 - t), 20 + 26 * (1 - t), 104 + 46 * (1 - t), fade};
        });
        g_layer.text(s, true, 10.5f, 16.f, 25.5f, LayerColor{255, 255, 255, 1.f});
        if (!sub.empty()) { const float w = g_layer.text(sub, true, 6.4f, 0, 0, LayerColor{0, 0, 0, 0}, true); g_layer.text(sub, true, 6.4f, kScrW - 24.f - w, 22.f, LayerColor{225, 228, 255, 1.f}); }
        return;
    }
    g_layer.band(0.f, 6.f, kScrW, 31.f, [&](float x, float y) {   // the navy ribbon: lighter at the top, a pale bevel line under it
        const float t = (y - 6.f) / 25.f, fade = x < 440.f ? 1.f : std::max(0.f, 1.f - (x - 440.f) / 40.f);
        if (y > 29.6f) return LayerColor{214, 218, 244, 0.95f * fade};
        return LayerColor{20 + 40 * (1 - t), 22 + 38 * (1 - t), 96 + 56 * (1 - t), fade};
    });
    // the serif title in small capitals with the dark edge the game's headings carry
    const std::string up = s;
    for (const auto& o : {std::pair<float, float>{0.9f, 0.9f}, {0.9f, 0.f}, {0.f, 0.9f}, {-0.6f, 0.f}, {0.f, -0.6f}, {0.9f, -0.6f}})
        g_layer.serif_caps(up, 15.5f, 0.76f, 0.5f, 16.f + o.first, 26.f + o.second, LayerColor{18, 16, 64, 0.8f});
    g_layer.serif_caps(up, 15.5f, 0.76f, 0.5f, 16.f, 26.f, LayerColor{255, 255, 255, 1.f});
    if (!sub.empty()) {   // the Options screen's "START Default" pill: a dark navy capsule with white text
        const float em = 6.2f, w = g_layer.text(sub, true, em, 0, 0, LayerColor{0, 0, 0, 0}, true), x1 = kScrW - 14.f, x0 = x1 - w - 22.f, y0 = 9.f, y1 = 25.f;
        g_layer.band(x0, y0, x1, y1, [&](float x, float y) {
            const float rr = (y1 - y0) / 2.f, cx = std::clamp(x, x0 + rr, x1 - rr), dy = y - (y0 + y1) / 2.f, d = std::sqrt((x - cx) * (x - cx) + dy * dy);
            const float t = (y - y0) / (y1 - y0);
            return LayerColor{14 + 22 * (1 - t), 14 + 22 * (1 - t), 40 + 40 * (1 - t), std::clamp((rr - d) * 2.f, 0.f, 1.f)};
        });
        g_layer.text(sub, true, em, x0 + 11.f, 20.4f, LayerColor{255, 255, 255, 1.f});
    }
}
using dissidia::hints;
float gs_hints(const std::string& s, float x, float by, float em, LayerColor key, LayerColor label, bool measure, float gap) { return hints(g_layer, s, x, by, em, key, label, measure, gap); }
void gs_arrow(float cx, float cy, float r, int dir, LayerColor c) { dissidia::hint_arrow(g_layer, cx, cy, r, dir, c); }
// The hint line: "Key: action   Key: action"; the key part in the cyan of the Options screen's help panel, the action white. `help` (optional) is the row's help text above it.
// Both may hold button markers (prompt_text).
void gs_footer(const std::string& hints, const std::string& help_text = std::string()) {
    const std::string s = dissidia::prompt_text(hints), help = dissidia::prompt_text(help_text);
    if (style_old()) {
        g_layer.band(0.f, 248.f, kScrW, kScrH, [&](float, float y) { const float t = (y - 248.f) / 24.f; return LayerColor{30 + 18 * (1 - t), 30 + 18 * (1 - t), 100 + 30 * (1 - t), 1.f}; });
        const float em = fit_em(s, 6.4f, kScrW - 8.f), w = g_layer.text(s, true, em, 0, 0, LayerColor{0, 0, 0, 0}, true);
        g_layer.text(s, true, em, kScrW / 2.f - w / 2.f, 264.f, LayerColor{235, 238, 255, 1.f});
        return;
    }
    const float top = help.empty() ? 244.f : 222.f;
    g_layer.band(0.f, top, kScrW, kScrH, [&](float, float y) {   // the help panel: lavender-navy, lighter at its upper edge
        const float t = (y - top) / (kScrH - top);
        if (y < top + 1.2f) return LayerColor{206, 210, 244, 1.f};
        return LayerColor{66 - 28 * t, 62 - 26 * t, 150 - 40 * t, 1.f};
    });
    if (!help.empty()) {   // word-wrapped to the panel's width: one line as before, two lines, or three at a smaller size
        static const bool wrap_old = ENV_HOT("PSPRECOMP_MENU_HELPWRAP_OLD") != nullptr;
        const float maxw = kScrW - 44.f;
        auto wrap = [&](float em) {
            std::vector<std::string> lines; std::string cur; size_t i = 0;
            while (i < help.size()) {
                size_t e = help.find(' ', i); if (e == std::string::npos) e = help.size();
                const std::string w = help.substr(i, e - i), cand = cur.empty() ? w : cur + " " + w;
                if (!cur.empty() && g_layer.text(cand, true, em, 0, 0, LayerColor{0, 0, 0, 0}, true) > maxw) { lines.push_back(cur); cur = w; } else cur = cand;
                i = e + 1;
            }
            if (!cur.empty()) lines.push_back(cur);
            return lines;
        };
        float em = 6.6f; std::vector<std::string> lines = wrap_old ? std::vector<std::string>{help} : wrap(em);
        if (lines.size() > 2) { em = 5.6f; lines = wrap(em); }
        const float lh = em + 3.6f, y0 = lines.size() == 1 ? top + 15.f : top + 11.f;
        for (size_t k = 0; k < lines.size() && k < 3; k++) g_layer.text(lines[k], true, em, 22.f, y0 + lh * float(k), LayerColor{255, 255, 255, 1.f});
    }
    const float em = 6.6f, by = kScrH - 8.f, tw = gs_hints(hints, 0.f, by, em, LayerColor{}, LayerColor{}, true);
    gs_hints(hints, kScrW / 2.f - tw / 2.f, by, em, LayerColor{255, 255, 255, 1.f}, LayerColor{255, 255, 255, 1.f}, false);
}
// a white-ish panel with a silver bevel and a soft shadow (the Party Select's party panel)
void gs_card(float x0, float y0, float x1, float y1) {
    if (look_new()) { la_card(x0, y0, x1, y1); return; }
    if (style_old()) {
        g_layer.band(x0, y0, x1, y1, [&](float x, float y) {
            const float e = std::min({x - x0, x1 - x, y - y0, y1 - y});
            return e < 1.f ? LayerColor{150, 156, 214, 1.f} : LayerColor{246, 247, 255, 1.f};
        });
        return;
    }
    g_layer.band(x0 + 1.5f, y0 + 2.f, x1 + 2.5f, y1 + 3.f, [&](float, float) { return LayerColor{90, 90, 150, 0.18f}; });
    g_layer.band(x0, y0, x1, y1, [&](float x, float y) {
        const float e = std::min({x - x0, x1 - x, y - y0, y1 - y}), t = (y - y0) / (y1 - y0);
        if (e < 1.f) return LayerColor{120, 124, 188, 1.f};
        if (e < 2.2f) return LayerColor{255, 255, 255, 1.f};
        return LayerColor{244 - 12 * t, 246 - 12 * t, 255 - 6 * t, 1.f};
    });
}
// a bar with pointed ends (the retail option bars): colour_at(t = 0..1 across, v = 0..1 down)
template <class F> void gs_bar(float x0, float x1, float y, float h, F colour_at) {
    const float pt = std::min(9.f, h * 0.55f);
    g_layer.band(x0, y, x1, y + h, [&](float x, float yy) {
        const float dx = std::min(x - x0, x1 - x), half = h / 2.f * (dx >= pt ? 1.f : 0.45f + 0.55f * dx / pt), dy = std::fabs(yy - (y + h / 2.f));
        const float m = std::clamp((half - dy) * 2.f, 0.f, 1.f);
        LayerColor c = colour_at(std::clamp((x - x0) / (x1 - x0), 0.f, 1.f), (yy - y) / h, std::min(dy / std::max(half, 0.01f), 1.f)); c.a *= m; return c;
    });
}
void gs_tri(float cx, float cy, float r, bool right, LayerColor c) {   // a solid triangle pointing right / left
    g_layer.band(cx - r, cy - r, cx + r, cy + r, [&](float x, float y) {
        const float u = right ? (cx + r - x) / (2 * r) : (x - (cx - r)) / (2 * r), half = r * u, m = std::clamp((half - std::fabs(y - cy)) * 2.f, 0.f, 1.f);
        return LayerColor{c.r, c.g, c.b, c.a * m * std::clamp((1.f - u) * 8.f + 0.2f, 0.f, 1.f) * 1.f};
    });
}
// a menu row: the selected one is the blue band with white text (value with < > when `arrows`), idle ones carry dark text and a thin line under them
void gs_row(float x0, float x1, float y, float h, bool sel, const std::string& name, const std::string& val, bool arrows, float em = 7.6f) {
    if (look_new()) { la_row(x0, x1, y, h, sel, name, val, arrows, em); return; }
    if (style_old()) {
        if (sel) g_layer.band(x0, y, x1, y + h, [&](float x, float yy) {
            const float t = std::clamp((x - x0) / (x1 - x0), 0.f, 1.f), v = (yy - y) / h;
            float r = 63 + 71 * t, g = 53 + 83 * t, b = 174 + 33 * t;
            if (v < 0.25f) { r += 24; g += 26; b += 9; } else if (v > 0.8f) { r -= 8; g -= 8; b -= 10; }
            return LayerColor{r, g, b, 1.f};
        });
        else g_layer.band(x0 + 4.f, y + h - 0.8f, x1 - 4.f, y + h, [&](float, float) { return LayerColor{119, 114, 149, 0.8f}; });
        const LayerColor tc = sel ? LayerColor{255, 255, 255, 1.f} : LayerColor{40, 42, 65, 1.f};
        const float by = y + h * 0.5f + em * 0.36f;
        g_layer.text(name, true, em, x0 + 10.f, by, tc);
        if (!val.empty()) {
            const std::string v = (sel && arrows ? "< " : "") + val + (sel && arrows ? " >" : "");
            const float vw = g_layer.text(v, true, em, 0, 0, LayerColor{0, 0, 0, 0}, true);
            g_layer.text(v, true, em, x1 - 10.f - vw, by, tc);
        }
        return;
    }
    if (sel) gs_bar(x0, x1, y, h, [&](float t, float v, float) {   // royal blue, lighter top edge and right end (as the Options bar)
        float r = 63 + 71 * t * t, g = 53 + 83 * t * t, b = 174 + 33 * t * t;
        if (v < 0.22f) { r += 34; g += 36; b += 14; } else if (v > 0.82f) { r -= 12; g -= 12; b -= 18; }
        return LayerColor{r, g, b, 1.f};
    });
    else gs_bar(x0, x1, y, h, [&](float, float v, float e) {   // pale silver, a darker rim
        if (e > 0.86f) return LayerColor{128, 126, 164, 1.f};
        return LayerColor{248 - 40 * v, 249 - 40 * v, 255 - 26 * v, 1.f};
    });
    const LayerColor tc = sel ? LayerColor{255, 255, 255, 1.f} : LayerColor{40, 42, 65, 1.f};
    const float by = y + h * 0.5f + em * 0.36f, cy = y + h * 0.5f;
    auto put = [&](const std::string& t, float x) {
        if (sel) for (const auto& o : {std::pair<float, float>{0.6f, 0.6f}, {0.6f, 0.f}, {0.f, 0.6f}}) g_layer.text(t, true, em, x + o.first, by + o.second, LayerColor{30, 24, 80, 0.6f});
        g_layer.text(t, true, em, x, by, tc);
    };
    const float bx = x0 + 15.f;
    g_layer.band(bx, cy - 2.4f, bx + 4.8f, cy + 2.4f, [&](float, float) { return sel ? LayerColor{255, 255, 255, 1.f} : LayerColor{96, 98, 190, 1.f}; });
    put(name, bx + 9.f);
    if (!val.empty()) {
        const float cx = x0 + (x1 - x0) * 0.70f, vw = g_layer.text(val, true, em, 0, 0, LayerColor{0, 0, 0, 0}, true);
        put(val, cx - vw / 2.f);
        if (arrows) {
            const LayerColor tcol = sel ? LayerColor{255, 255, 255, 1.f} : LayerColor{70, 74, 200, 1.f};
            gs_tri(cx - vw / 2.f - 9.f, cy, 3.4f, false, tcol);
            gs_tri(cx + vw / 2.f + 9.f, cy, 3.4f, true, tcol);
        }
    }
    if (sel) dissidia_menu_draw_hand(g_layer, x0 - 22.f, cy - 12.f, 1.f);
}

// ---- The mode select: the first screen after choosing the entry; its choice decides the screens that follow
// (team modes: Party Select, the lobby; Free-for-all: Party Select, the Free-for-all player setup, the lobby).
int g_ffa_slot = 0, g_ffa_field = 0;
   // the cursor: slot 0..3, field 0 TYPE, 1 MAIN, 2 TAG-IN, 3 STRENGTH
int64_t g_ffa_walk_t0 = 0; bool g_ffa_walk_seen = false;   // the FFA battle-start walk (list confirm > state 16 -> 28 > setup screen > Enter Battle > app 0x1D .. 0x30), logged as [FFAWALK]
// The single player Free-for-all battle is started directly, with no menu walk: at the first app frame in state 29 (the
// setup screen object exists; its data is what the app hands to the battle) the lobby's stage / rules / judgement are
// written into it and the screen's Enter Battle step is called; after the battle the same first frame leaves the app
// for the players screen. [DIRECTSTART] / [DIRECTBACK] log. PSPRECOMP_TAGTEAM_MENUWALK_OLD=1: off.
bool menuwalk_old() { static const bool o = ENV_HOT("PSPRECOMP_TAGTEAM_MENUWALK_OLD") != nullptr; return o; }
bool g_nw_start = false, g_nw_armed = false, g_nw_direct = false; int64_t g_nw_t0 = 0;   // g_nw_start: a direct start is waiting for the app's state 29; g_nw_armed: the battle has run (the app left), the next state 29 is the way back
bool ffawalk_old() { static const bool o = ENV_HOT("PSPRECOMP_TAGTEAM_FFAWALK_OLD") != nullptr; return o; }
void ffawalk_log(const char* step, int st) { std::fprintf(stderr, "[FFAWALK] %s (t=+%.1fs, app state %d)\n", step, g_ffa_walk_t0 ? (steady_ms() - g_ffa_walk_t0) / 1000.0 : 0.0, st); }
bool g_rearm = ENV_HOT("PSPRECOMP_TAGTEAM_TEST_REARM") != nullptr;   // set when the flow was backed out of; once the setup screen has been gone for 0.5 s the lobby (FFA: the players screen) is pending again.
bool g_ffa_then_lobby = false, g_lobby_pending = false, g_ffa_flow = false, g_ffa_autostart = false;
bool g_ms_pre = false, g_ms_hop = false, g_ms_done = false;   // the players screen and the lobby are hosted by the Mode Select (retail's Party Select / CPU Select are passed by a script afterwards; g_ms_hop: the player asked for the game's selector instead)
std::atomic<int> g_script_lim{1000}; std::atomic<int> g_ps_frames{0};   // frames Party Select's ready test ran since the script started   // the scripted pass stops after the event that starts at or before this poll
// The Quick Battle app (ovl_menu, app = *0x08AA3F44, P = app + 0x154) is one state machine: P + 0x910 = state (PMF
// table 0x08AA3F48, run by FUN_08A97DA8), P + 0x914 = state after a transition. 1-on-1: state 4 makes Player Select, 5
// runs it (pick to P + 0x804C). Party route: 16/17 Party Select, 20/21 CPU Select, 28 builds the setup screen from the
// party records, 29 runs it.
//
// The Free-for-all picks through the 1-on-1 route, then sends the app to 0x30 (back to the list). The battle jumps from
// 16 to 28 with the party records written (P + 0x7C10 Party A, P + 0x7D4C CPU party, P + 0x82F8 lineup).
enum QbMode { QB_NONE = 0, QB_PICK, QB_RETURN, QB_START, QB_DETOUR };   // QB_DETOUR: Player Select went to another app (Customization, state 50) and comes back to the same Player Select
int g_qb_mode = QB_NONE;
int g_trip_out = 0; bool g_trip_online = false; int64_t g_trip_t0 = 0, g_qb_last_ms = 0, g_main_seen_ms = 0, g_trip_in_t0 = 0;   // the trips' fades (trip_tick)
void trip_draw(float white, bool own_frame); float trip_in_white(); void start_cover_draw(); float post_white();
int64_t g_post_exit_t0 = 0, g_post_in_t0 = 0;
// "Leave the room?" on the online players screen: retail's own dialog opened over its Group Battle screen. PSPRECOMP_TAGTEAM_LEAVEDLG_OLD=1: retail's.
struct LeaveDlg { bool open = false, leave = false; } g_lvd;   // leave: the cursor is on LEAVE
bool leavedlg_on() { static const bool old = ENV_HOT("PSPRECOMP_TAGTEAM_LEAVEDLG_OLD") != nullptr; return !old; }
void leavedlg_close(const char* why) { if (g_lvd.open) { g_lvd.open = false; std::fprintf(stderr, "[LEAVEDLG] %s\n", why); } }
std::atomic<bool> g_leave_room{false};   // LEAVE was chosen (net_poll_hook)
bool g_leave_app = false, g_trip_post = false, g_start_cover = false; int64_t g_start_exit_t0 = 0;   // app levers (qb hooks below) and the start card
bool ps_old() { static const bool o = ENV_HOT("PSPRECOMP_TAGTEAM_FFA_PSOLD") != nullptr; return o; }
int g_ps_pick = 0, g_ps_look = 0;   // the last Player Select pick (charId, 0 = none / cancelled) and its LOOK (save record +0x774)
// The offline players screen with several local players: everybody chooses on their own row with their own controller, all at the same time (Left / Right the
// fighter, Up / Down MAIN / TAG-IN, Cross the game's Player Select, Triangle / Square the job). Player 1's controller has the rest of the screen. A trip to
// Player Select is driven by the player it is for. PSPRECOMP_SPLIT_OWNPICK_OLD=1: every controller moves the one cursor.
int g_sps_q = 0, g_sps_trip = -1;            // the trip: the fighter's slot in that row; the player (0..3) who drives it, -1 = none
int g_sps_f[4] = {}; uint32_t g_sps_pp[4] = {0, ~0u, ~0u, ~0u}; int64_t g_sps_rep[4] = {}, g_sps_seen[4] = {};
bool sps_own_pads() { static const bool old = std::getenv("PSPRECOMP_SPLIT_OWNPICK_OLD") != nullptr; return !old && dissidia_split_local_players() > 1; }
uint32_t sps_local_bits(int p, bool* there = nullptr) {   // the buttons of local player p + 1, the stick as the D-pad
    uint32_t b = 0, a = 0x8080; const bool in = psp_input_local_pad(p, &b, &a); if (there) *there = in; if (!in) return 0;
    const int x = static_cast<int>(a & 255u), y = static_cast<int>((a >> 8) & 255u);
    return b | (x < 48 ? 0x80u : x > 208 ? 0x20u : 0u) | (y < 48 ? 0x10u : y > 208 ? 0x40u : 0u);
}
// The split choosing screen: every local player has a part of the window with their own fighter grid; when all are READY the players screen follows (CPU rows, Done).
// Offline only, like the whole sps_ flow. PSPRECOMP_SPLIT_PANES_OLD=1: straight to the players screen.
struct SplPane { bool init = false, ready = false; int q = 0, cur = 0; std::string msg; int64_t msg_t = 0; } g_spl[4];
bool g_spl_on = false; int g_spl_n = 0;   // up; the number of players it was opened for (0 = not yet in this flow)
void spl_reset() { g_spl_on = false; g_spl_n = 0; }
bool spl_wanted() { static const bool old = std::getenv("PSPRECOMP_SPLIT_PANES_OLD") != nullptr; return !old && g_sps_on && sps_own_pads(); }
int g_sps_row = -1;   // the CPU row (a local player's, split screen) the game's Player Select picks for, -1 = player 1's own
int g_hop_slot = -1, g_hop_field = 1;   // the cursor to restore when the players screen comes back from a retail selector
uint8_t g_seen_p1[2] = {0xFF, 0xFF}, g_seen_pick[3] = {0xFF, 0xFF, 0xFF};   // the retail values (party's first two, CPU Select's picks) already taken over (0xFF = none yet)
bool g_ms_first = true, g_ms_ffa = false; int g_ms_sel = 0; int g_ms_last = -1;   // (the Mode Select row last chosen, -1 = none yet this run)
int64_t g_om_back_t = 0;   // when Circle on the host's Game Type screen was handed to the room screen (0 = not)
bool g_ms_room = false;   // the Mode Select is the room host's, drawn after Create Room (Group Battle > Create Room > Game Type)
const char* const kModeSelHelp[] = {
    "One fighter a side while the rest of the team waits. {select} tags a team mate in; a KO brings in the next one.",
    "Two fighters a side. CPUs fill the empty places. Next: Party Select, then the lobby.",
    "Three fighters a side. CPUs fill the empty places. Next: Party Select, then the lobby.",
    "Everyone for themselves: up to 4 players, each with a fighter and a tag-in.",
    "Teams of your choice, up to 6 fighters. Everyone picks a team on the players screen; the last team standing wins.",
};
bool onevone_old() { static const bool v = ENV_HOT("PSPRECOMP_TAGTEAM_ONEVONE_OLD") != nullptr; return v; }   // no Team 1 vs 1 row
bool ms_row_on(int i, bool online) {   // the Mode Select's rows: Custom (offline: with the online seat rules); Team 1 vs 1 (online a preset of the Teams mode)
    const bool on = online || g_ms_room;
    if (kLobbyModes[i].mode == 1 && kLobbyModes[i].size == 1) return !onevone_old() && (!on || (!dissidia_tagteam_presets_old() && dissidia_tagteam_ownteams_on()));
    if (i == kLobbyModeCount - 1) return on ? ffa_seats_max() > 4 : spshared_on() && dissidia_tagteam_ffasolo_on();
    return true;
}
int ms_step(int sel, int dir, bool online) { for (int k = 0; k < kLobbyModeCount; k++) { sel = (sel + dir + kLobbyModeCount) % kLobbyModeCount; if (ms_row_on(sel, online)) return sel; } return sel; }
std::atomic<int> g_ms_result{0};
// PSPRECOMP_TAGTEAM_MSLOG=1 logs the press -> detect -> drawn latency and the draw cost per frame ([MSLAT])
bool ms_log() { static const bool v = ENV_HOT("PSPRECOMP_TAGTEAM_MSLOG") != nullptr; return v; }
std::chrono::steady_clock::time_point g_ms_press_t{};
bool ms_lag_old() { static const bool v = ENV_HOT("PSPRECOMP_TAGTEAM_MSLAG_OLD") != nullptr; return v; }
void modesel_draw(bool group_online); void modesel_prebake(bool group_online);
// Returns 0 while open, 1 = chosen (the lobby holds the mode now), 2 = cancelled.
int modesel_frame(uint8_t* rdram, recomp_context* ctx, bool group_online) {
    const auto now = std::chrono::steady_clock::now();
    const float dt = std::min(0.1f, std::chrono::duration<float>(now - g_last).count());
    g_last = now;
    const uint32_t b = g_raw_pad.load(std::memory_order_relaxed);
    uint32_t pressed = b & ~g_prev_buttons; g_prev_buttons = b;
    uint8_t L[10] = {1, 2, 0, 5, 0, 0, 0, 0, 0, 1};
    dissidia_tagteam_lobby_get(L);
    if (g_ms_first) { g_ms_first = false; pressed = 0; g_ms_sel = lobby_mode_index(L); if (g_ms_last >= 0 && !ENV_HOT("PSPRECOMP_TAGTEAM_MSLAST_OLD")) g_ms_sel = g_ms_last; else if (ms_row_on(0, group_online)) g_ms_sel = 0; if (g_ms_room) std::fprintf(stderr, "[ONLINEMS] sel %d (%s)\n", g_ms_sel, kLobbyModes[g_ms_sel].label); std::fprintf(stderr, "[MODESEL] open: cursor on %s%s\n", kLobbyModes[g_ms_sel].label, g_ms_last < 0 ? " (first time)" : " (the last chosen)"); (void)dt; }
    int result = 0;
    static auto last_f = now;
    if (ms_log()) { std::fprintf(stderr, "[MSLAT] frame gap %.1f ms%s\n", std::chrono::duration<double, std::milli>(now - last_f).count(), (pressed & (BTN_UP | BTN_DOWN)) ? " PRESS" : ""); last_f = now; }
    // A held Up / Down repeats like the retail lists (first after 400 ms, then every 100 ms).
    uint32_t moves = pressed & (BTN_UP | BTN_DOWN);
    if (!ms_lag_old()) {
        static std::chrono::steady_clock::time_point next{}; static uint32_t held = 0;
        const uint32_t dir = b & (BTN_UP | BTN_DOWN) & ~((b & BTN_UP) ? BTN_DOWN : 0u);   // (Up wins when both are down)
        if (!dir) held = 0;
        else if (dir != held || moves) { held = dir; next = now + std::chrono::milliseconds(400); }
        else if (now >= next) { moves |= dir; if (ms_log()) std::fprintf(stderr, "[MSLAT] repeat\n"); next = std::max(next + std::chrono::milliseconds(100), now - std::chrono::milliseconds(100)); }
    }
    if (!ms_row_on(std::clamp(g_ms_sel, 0, kLobbyModeCount - 1), group_online)) g_ms_sel = ms_step(std::clamp(g_ms_sel, 0, kLobbyModeCount - 1), 1, group_online);
    if (moves & BTN_UP) { g_ms_sel = ms_step(g_ms_sel, -1, group_online); play_se(rdram, ctx, 1); }
    else if (moves & BTN_DOWN) { g_ms_sel = ms_step(g_ms_sel, 1, group_online); play_se(rdram, ctx, 1); }
    if (moves & (BTN_UP | BTN_DOWN)) std::fprintf(stderr, g_ms_room ? "[ONLINEMS] sel %d (%s)\n" : "[MODESEL] sel %d (%s)\n", g_ms_sel, kLobbyModes[g_ms_sel].label);
    if (pressed & BTN_CROSS) { g_ms_last = g_ms_sel; g_ms_ffa = kLobbyModes[g_ms_sel].mode == 3; g_seen_p1[0] = g_seen_p1[1] = 0xFF; g_seen_pick[0] = g_seen_pick[1] = g_seen_pick[2] = 0xFF; g_hop_slot = -1; g_ms_hop = false; g_ms_done = false; L[0] = kLobbyModes[g_ms_sel].mode; L[1] = kLobbyModes[g_ms_sel].size; const int preset = (group_online || g_ms_room || spshared_on()) && kLobbyModes[g_ms_sel].mode == 1 && !dissidia_tagteam_presets_old() && dissidia_tagteam_ownteams_on() ? kLobbyModes[g_ms_sel].size : 0; if (preset) { L[0] = 3; L[1] = static_cast<uint8_t>(2 * preset); L[2] = 1; g_ms_ffa = true; } dissidia_tagteam_lobby_set(L); { LobbyRow lrt[16]; dissidia_tagteam_lobby_teamplay_set(kLobbyModes[g_ms_sel].teams || preset, std::max(1, dissidia_tagteam_lobby_roster(lrt))); } dissidia_tagteam_lobby_preset_set(preset); if (preset) std::fprintf(stderr, "[ONLINEMS] %s: the Teams mode with two teams of %d (16 Dec preset)\n", kLobbyModes[g_ms_sel].label, preset); play_se(rdram, ctx, 2); result = 1;
        if (g_ms_ffa && !group_online && !ENV_HOT("PSPRECOMP_TAGTEAM_FFA_PREOLD")) {   // the Free-for-all: no Party Select first, the players screen (then the lobby) right here
            result = 0; g_ms_pre = true; g_ffa_flow = true; g_ffa_then_lobby = true; g_dlg_mode = 3; g_lob_sp = true; g_dlg_bp = false; g_dlg_sp = false; g_ffa_slot = ffa_first_slot(); g_ffa_field = 1; g_lob_row = 0;
            if (spshared_on()) sps_open();
            std::fprintf(stderr, "[FFA] Mode Select: Free-for-all, the players screen first\n");
        } }
    else if ((pressed & BTN_CIRCLE) && !g_ms_room) { play_se(rdram, ctx, 1); result = 2; }
    else if (pressed & BTN_CIRCLE) { play_se(rdram, ctx, 1); result = 2; }   // the room host's: back goes to the room screen under this one with the same press (online_modesel_tick), and that screen closes the room
    const auto d0 = std::chrono::steady_clock::now();
    modesel_draw(group_online);
    if (!result && !moves) modesel_prebake(group_online);
    if (ms_log()) { const auto d1 = std::chrono::steady_clock::now(); std::fprintf(stderr, "[MSLAT] draw %.1f ms%s\n", std::chrono::duration<double, std::milli>(d1 - d0).count(),
        (pressed & (BTN_UP | BTN_DOWN)) ? "" : ""); if (pressed & (BTN_UP | BTN_DOWN)) std::fprintf(stderr, "[MSLAT] press -> published %.1f ms (sel %d)\n", std::chrono::duration<double, std::milli>(d1 - g_ms_press_t).count(), g_ms_sel); }
    return result;
}
void modesel_draw_body(bool group_online);
const char* dlg_tag() { switch (g_dlg_mode) { case 0: return "cpu_dialog"; case 1: return "picker"; case 2: return "lobby"; case 3: return "ffa_players"; case 4: return "ffa_picker"; case 5: return "modesel"; default: return "dialog"; } }
// Rasterising the whole 960x544 layer every frame is too slow. Each finished image (cursor row x online x scale) is
// baked once and kept: an unchanged frame only extends the layer's life, a move publishes the cached image of the new
// row, and the other rows are rendered ahead on idle frames.
struct MsImg { std::shared_ptr<const std::vector<uint32_t>> img; int w = 0, h = 0; };
std::map<int, MsImg> g_ms_cache; uint64_t g_ms_pub_serial = 0; int g_ms_pub_key = -1;
int ms_key(int sel, bool online, int sc) { return (sc << 8) | (online ? 16 : 0) | (g_ms_room ? 32 : 0) | sel; }
const MsImg& ms_bake(int sel, bool online, int sc) {
    auto it = g_ms_cache.find(ms_key(sel, online, sc));
    if (it != g_ms_cache.end()) return it->second;
    const int keep = g_ms_sel; g_ms_sel = sel;
    g_layer.begin_raw(sc); modesel_draw_body(online); g_ms_sel = keep;
    MsImg m; m.img = g_layer.bake(); m.w = g_layer.width(); m.h = g_layer.height(); g_layer.skip();
    return g_ms_cache.emplace(ms_key(sel, online, sc), std::move(m)).first->second;
}
void modesel_draw(bool group_online) {
    const int sc = std::max(2, psp_sddialog::output_scale());
    if (ms_lag_old()) { g_layer.begin_raw(sc); modesel_draw_body(group_online); g_layer.publish(); return; }
    if (look_new() || dissidia::MenuLayer::sprites_on()) { g_layer.begin(sc); modesel_draw_body(group_online); g_layer.tag("modesel"); g_layer.publish(); return; }
    const int key = ms_key(g_ms_sel, group_online, sc);
    if (key == g_ms_pub_key && ge_draw_game_layer_serial() == g_ms_pub_serial && ge_draw_game_layer_touch()) return;
    const MsImg& m = ms_bake(g_ms_sel, group_online, sc);
    dissidia::MenuLayer::publish_baked(*m.img, m.w, m.h);
    g_ms_pub_serial = ge_draw_game_layer_serial(); g_ms_pub_key = key;
}
void modesel_prebake(bool group_online) {   // one missing row's image per idle frame
    if (ms_lag_old() || look_new() || dissidia::MenuLayer::sprites_on()) return;   // (sprites: nothing to bake)
    const int sc = std::max(2, psp_sddialog::output_scale());
    for (int k = 0; k < kLobbyModeCount; k++) if (ms_row_on(k, group_online) && !g_ms_cache.count(ms_key(k, group_online, sc))) { ms_bake(k, group_online, sc); return; }
}
void modesel_draw_body(bool group_online) {
    gs_background(); gs_title(g_ms_room ? "GAME TYPE" : "MODE SELECT", g_ms_room ? "Communications  >  Tag Team Battle  >  Create Room" : group_online ? "Communications  >  Tag Team Battle" : "Battle Mode  >  Tag Team Battle");
    const float x0 = 70.f, x1 = 410.f, y0 = 56.f, h = 28.f;
    for (int i = 0, r = 0; i < kLobbyModeCount; i++) if (ms_row_on(i, group_online)) gs_row(x0, x1, y0 + h * float(r++), h - 2.f, i == g_ms_sel, kLobbyModes[i].label, "", false, 9.f);
    gs_card(40.f, 204.f, 440.f, 240.f);
    static_assert(sizeof kModeSelHelp / sizeof kModeSelHelp[0] == kLobbyModeCount, "one help line per mode");
    static const char* const shared[] = {"Two fighters a side; the rest wait as tag-ins. Next: the lobby, then your fighters.", "Three fighters a side. Next: the lobby, then your fighters.",
                                         "Everyone for themselves: up to 4 players, each with a fighter and a tag-in. Next: your fighters, then the lobby."};
    static const char* const solo[] = {"Everyone for themselves: you and up to 5 CPUs, each with a fighter and a tag-in. Next: your fighters, then the lobby.",
                                       "Teams of your choice with CPUs in the other seats, up to 6 fighters on the stage. The last team standing wins."};
    const std::string help = dissidia::prompt_text(spshared_on() && dissidia_tagteam_ffasolo_on() && !group_online && !g_ms_room && g_ms_sel >= 3 && g_ms_sel <= 4 ? solo[g_ms_sel - 3] : spshared_on() && !group_online && !g_ms_room && g_ms_sel >= 1 && g_ms_sel <= 3 ? shared[g_ms_sel - 1] : kModeSelHelp[std::clamp(g_ms_sel, 0, kLobbyModeCount - 1)]);
    // two lines at most, broken at the last space that still fits the box
    std::string l1 = help, l2;
    for (size_t c = help.size(); g_layer.text(l1, true, 6.4f, 0, 0, LayerColor{0, 0, 0, 0}, true) > 376.f && (c = help.rfind(' ', c - 1)) != std::string::npos && c > 0;) { l1 = help.substr(0, c); l2 = help.substr(c + 1); }
    g_layer.text(l1, true, 6.4f, 50.f, 220.f, LayerColor{40, 42, 80, 1.f});
    if (!l2.empty()) g_layer.text(l2, true, 6.4f, 50.f, 232.f, LayerColor{40, 42, 80, 1.f});
    gs_footer(g_ms_room ? "Up/Down: choose   {cross}: confirm   {circle}: close the room" : "Up/Down: choose   {cross}: confirm   {circle}: back");
}

// ---- The Free-for-all player setup (single player): up to four players, each with his own colour. P1 is you (his characters are the first two rows of your party from Party Select),
// P2..P4 are CPU slots with a main character, a tag-in character and a strength. Random (main 0) = a character picked by CPU fill's picker.
const LayerColor kSlotCol[16] = {{40, 90, 220, 1.f}, {210, 50, 60, 1.f}, {40, 160, 80, 1.f}, {220, 150, 20, 1.f}, {150, 60, 190, 1.f}, {30, 160, 170, 1.f},
                                  {200, 80, 150, 1.f}, {110, 120, 40, 1.f}, {90, 90, 110, 1.f}, {170, 100, 50, 1.f}, {60, 120, 160, 1.f}, {130, 60, 90, 1.f},
                                  {40, 90, 220, 1.f}, {210, 50, 60, 1.f}, {40, 160, 80, 1.f}, {220, 150, 20, 1.f}};
const char* const kSlotName[16] = {"P1", "P2", "P3", "P4", "P5", "P6", "P7", "P8", "P9", "P10", "P11", "P12", "P13", "P14", "P15", "P16"};
int g_ffa_after = 0;   // a Free-for-all battle started from the flow: 1 = started, 2 = the setup screen went away (the battle ran), 0 = off
// Cross on a MAIN (or P1's tag-in) of the players screen opens the game's own selector: retail's setup screen is taken
// back to CPU Select (P2..P4) or Party Select (P1), and the picks come back when the players screen opens again
// (ffa_prefill). PSPRECOMP_TAGTEAM_FFA_GRIDMAIN=1: the grid instead.
std::chrono::steady_clock::time_point g_cover_until{};   // the Free-for-all starts without the retail setup screen: it is covered meanwhile
uint8_t g_roster[40] = {}; int g_roster_n = 0, g_pk_sel = 0, g_pk_field = 0, g_pk_slot = 0;
std::string ffao_lv_suffix(int ch, bool mine = true, const uint8_t* mac = nullptr);
std::string slot_char_text(uint8_t c, bool tag) { return c == 254 ? std::string("Off") : c == 255 ? std::string("None") : c ? dissidia_tagteam_char_name(c) : std::string("Random"); }   // tag-in 255 = None
bool ffa_picker_open() { return g_dlg_mode == 4; }
std::vector<uint8_t> g_pk_opts;   // the list's entries: 0 = Random, 255 = None (tag-in only), then the roster
// The picker is a grid of the characters' face strips (the battle HUD's "menu/jp/common/chara_face_in_name"), like the
// game's CPU Select: the d-pad moves, Cross picks, Circle goes back to the players screen. The special entries (Random,
// None for a tag-in, Off for P3 / P4) are text tiles in front.
bool pk_grid() { static const bool g = ENV_HOT("PSPRECOMP_TAGTEAM_FFA_LISTPICK") == nullptr; return g; }
constexpr int kPkCols = 5;
void ffa_picker(uint8_t* rdram, recomp_context* ctx, uint32_t pressed) {
    const int n = static_cast<int>(g_pk_opts.size());
    const bool grid = pk_grid();
    if (pressed & BTN_CIRCLE) { g_dlg_mode = 3; play_se(rdram, ctx, 1); return; }
    if (grid) {
        if (pressed & BTN_UP) { g_pk_sel = g_pk_sel >= kPkCols ? g_pk_sel - kPkCols : std::min(n - 1, ((n - 1) / kPkCols) * kPkCols + g_pk_sel % kPkCols); play_se(rdram, ctx, 1); }
        if (pressed & BTN_DOWN) { g_pk_sel = g_pk_sel + kPkCols < n ? g_pk_sel + kPkCols : g_pk_sel % kPkCols; play_se(rdram, ctx, 1); }
        if (pressed & BTN_LEFTK) { g_pk_sel = (g_pk_sel + n - 1) % n; play_se(rdram, ctx, 1); }
        if (pressed & BTN_RIGHT) { g_pk_sel = (g_pk_sel + 1) % n; play_se(rdram, ctx, 1); }
    } else {
        if (pressed & BTN_UP) { g_pk_sel = (g_pk_sel + n - 1) % n; play_se(rdram, ctx, 1); }
        if (pressed & BTN_DOWN) { g_pk_sel = (g_pk_sel + 1) % n; play_se(rdram, ctx, 1); }
        if (pressed & BTN_L) { g_pk_sel = std::max(0, g_pk_sel - 7); play_se(rdram, ctx, 1); }
        if (pressed & BTN_R) { g_pk_sel = std::min(n - 1, g_pk_sel + 7); play_se(rdram, ctx, 1); }
    }
    if (pressed & BTN_CROSS) {
        const uint8_t v = g_pk_opts[g_pk_sel];
        if (g_pk_slot == 0) { uint8_t p[2]; dissidia_tagteam_ffa_p1_get(p); if (g_pk_field == 2 && v && v < 254 && v == p[0] && !dupteam_off()) { play_se(rdram, ctx, 3); return; } p[g_pk_field - 1] = v; if (g_pk_field == 1 && v && v == p[1]) p[1] = 0; dissidia_tagteam_ffa_p1_set(p); }
        else { uint8_t sl[4] = {1, 0, 0, 5}; dissidia_tagteam_ffa_get(g_pk_slot - 1, sl); if (g_pk_field == 1 && v == 254) { sl[0] = 0; sl[1] = 0; } else { if (g_pk_field == 2 && v && v < 254 && v == sl[1] && !dupteam_off()) { play_se(rdram, ctx, 3); return; } sl[g_pk_field] = v; if (g_pk_field == 1) sl[0] = 1; } if (g_pk_field == 1 && v && v == sl[2]) sl[2] = 0; dissidia_tagteam_ffa_set(g_pk_slot - 1, sl); }
        g_dlg_mode = 3; play_se(rdram, ctx, 2); return;
    }
    gs_background(); gs_title(std::string("CHARACTER FOR ") + kSlotName[g_pk_slot], g_pk_field == 1 ? "Main fighter" : "Tag-in fighter");
    if (!grid) {
        const int vis = 8, top = std::clamp(g_pk_sel - vis / 2, 0, std::max(0, n - vis));
        for (int i = 0; i < vis && top + i < n; i++) {
            const int k = top + i;
            gs_row(110.f, 370.f, 48.f + 24.f * float(i), 22.f, k == g_pk_sel, slot_char_text(g_pk_opts[k], g_pk_field == 2), "", false, 8.f);
        }
        gs_footer("Up/Down: choose   L/R: page   Cross: confirm   Circle: back");
        return;
    }
    const float tw = 88.f, th = 20.f, gx = 8.f, gy = 2.f, x0 = (kScrW - (kPkCols * tw + (kPkCols - 1) * gx)) / 2.f, y0 = 44.f;
    const int rows = (n + kPkCols - 1) / kPkCols;
    const float ph = rows > 8 ? 17.f : th, pgy = rows > 8 ? 2.f : gy;
    for (int k = 0; k < n; k++) {
        const float x = x0 + float(k % kPkCols) * (tw + gx), y = y0 + float(k / kPkCols) * (ph + pgy);
        const bool sel = k == g_pk_sel; const uint8_t v = g_pk_opts[k];
        g_layer.band(x - (sel ? 2.f : 1.f), y - (sel ? 2.f : 1.f), x + tw + (sel ? 2.f : 1.f), y + ph + (sel ? 2.f : 1.f), [&](float, float) { return sel ? LayerColor{255, 150, 40, 1.f} : LayerColor{150, 156, 214, 1.f}; });
        g_layer.band(x, y, x + tw, y + ph, [&](float, float yy) { const float t = (yy - y) / ph; return sel ? LayerColor{90 + 50 * (1 - t), 96 + 50 * (1 - t), 210.f, 1.f} : LayerColor{30, 32, 60, 1.f}; });
        int iw = 0, ih = 0; const uint32_t* px = (v >= 1 && v <= 33) ? dissidia_tagteam_face_px(dissidia_tagteam_char_code(v), &iw, &ih) : nullptr;
        if (px && iw > 0) g_layer.image(px, iw, ih, 0, 0, iw, std::min(ih, 26), x, y, tw, ph, sel ? 1.f : 0.85f);
        else { const std::string t = slot_char_text(v, g_pk_field == 2); const float w = g_layer.text(t, true, 7.f, 0, 0, LayerColor{0, 0, 0, 0}, true); g_layer.text(t, true, 7.f, x + (tw - w) / 2.f, y + ph / 2.f + 2.6f, LayerColor{235, 238, 255, 1.f}); }
    }
    const std::string cur = slot_char_text(g_pk_opts[g_pk_sel], g_pk_field == 2);
    const float cw = g_layer.text(cur, true, 9.f, 0, 0, LayerColor{0, 0, 0, 0}, true);
    g_layer.text(cur, true, 9.f, (kScrW - cw) / 2.f, 240.f, LayerColor{40, 42, 80, 1.f});
    gs_footer("Arrows: choose   {cross}: confirm   {circle}: back");
}
// The TEAM column: team letters A..D per player (default: everyone on their own team = FFA). The players that are in go
// to the team model (dissidia_tagteam_ffa_teams_set); any grouping with at least two teams works.
uint8_t g_ffa_team_ui[4] = {0, 1, 2, 3};
bool ffa_team_custom(int* nin = nullptr, int* nteams = nullptr) {   // the players in (P1 always, P2.. unless Off), their team letters; true = not the default
    int tm[4]; int n = 0; bool seen[4] = {}; int k = 0;
    for (int p = 0; p < 4; p++) { bool on = p == 0; if (p) { uint8_t sl[4] = {1, 0, 0, 5}; dissidia_tagteam_ffa_get(p - 1, sl); on = sl[0] != 0; } if (on) { tm[n++] = g_ffa_team_ui[p]; if (!seen[g_ffa_team_ui[p]]) { seen[g_ffa_team_ui[p]] = true; k++; } } }
    bool def = true; for (int i = 0; i < n; i++) if (tm[i] != i) def = false;
    if (nin) *nin = n; if (nteams) *nteams = k; (void)tm;
    return !def;
}
void ffa_push_teams() {
    int n = 0, k = 0; const bool custom = ffa_team_custom(&n, &k);
    static int last = -1; int key = 0; for (int i = 0; i < 4; i++) key = key * 5 + g_ffa_team_ui[i]; key = key * 2 + (custom ? 1 : 0);
    uint8_t sl1[4] = {}, sl2[4] = {}; dissidia_tagteam_ffa_get(1, sl1); dissidia_tagteam_ffa_get(2, sl2); key = key * 4 + (sl1[0] ? 2 : 0) + (sl2[0] ? 1 : 0);
    if (key == last) return; last = key;
    if (!custom) { dissidia_tagteam_ffa_teams_set(nullptr, 0); return; }
    uint8_t t[4]; int c = 0;
    for (int p = 0; p < 4; p++) { bool on = p == 0; if (p) { uint8_t sl[4] = {1, 0, 0, 5}; dissidia_tagteam_ffa_get(p - 1, sl); on = sl[0] != 0; } if (on) t[c++] = g_ffa_team_ui[p]; }
    dissidia_tagteam_ffa_teams_set(t, c);
    std::fprintf(stderr, "[FFA] teams: %d player(s), %d team(s)%s\n", n, k, k < 2 ? " (needs two: the default is used)" : "");
}
// which fields of a slot can be selected: bit 1 MAIN, bit 2 TAG-IN, bit 3 STRENGTH, bit 4 TEAM (P1: no strength; an Off
// slot: only MAIN, where "Off" is an entry) the job names / powers of the online players screen (kFfaoJob / kFfaoFx),
// now also on the single player Free-for-all screen
const char* const kFfaoJob[16] = {"Freelancer", "Warrior", "Monk", "Thief", "Dark Knight", "Dragoon", "White Mage", "Black Mage", "Summoner", "Mime", "Knight", "Samurai", "Berserker", "Mystic Knight", "Ninja", "Sage"};
const char* const kFfaoFx[16] = {"no bonus effects", "Attack +3", "physical attack power x 1.5", "EX and assist gauges start 50% full", "Attack +5, Defense -3", "higher jumps, drains 10% HP", "bravery recovery x 2", "magic attack power x 1.5",
    "summonstone use +1", "add foe's advanced job effect", "Attack +2, Defense +2", "iai strike with first strike", "initial bravery x 2", "half damage, double attacks at critical HP", "assist gauge filled, depletes slowly", "EX gauge increase x 2"};   // each job's power, after the game's own wording but with the stat codes spelled out (the "Party received strong powers of the <job>" texts, tagteam.cpp job_notice)
const int kFfaOrd[6] = {1, 5, 2, 6, 3, 4};   // the fields in the order of the columns: MAIN, JOB, TAG-IN, JOB, STRENGTH, TEAM (5 = main's job, 6 = tag-in's job)
std::string ffa_job_text(int j) { return j >= 16 ? std::string("Random") : std::string(kFfaoJob[j & 15]); }
// The job drawer. Cross on a JOB field slides in a panel with the 16 jobs (and Random for a single player CPU slot).
// The six advanced jobs (Knight .. Sage, ids 10-15) are greyed and cannot be set; their job combination shows beside
// them and in the tooltip. Up / Down move, Cross sets, Circle closes.
bool jobmenu_old() { static const bool v = ENV_HOT("PSPRECOMP_TAGTEAM_JOBMENU_OLD") != nullptr; return v; }
const char* const kJobShort[16] = {"FL", "WR", "MO", "TF", "DK", "DG", "WM", "BM", "SM", "MM", "KN", "SA", "BR", "MK", "NJ", "SG"};
const char* const kJobCombo[16] = {"", "", "", "", "", "", "", "", "", "", "Warrior + White Mage", "Warrior + Dragoon", "Monk + Dark Knight", "Black Mage + Dark Knight", "Warrior + Monk + Thief", "White Mage + Black Mage + Summoner"};
const char* const kJobComboShort[16] = {"", "", "", "", "", "", "", "", "", "", "WR+WM", "WR+DG", "MO+DK", "BM+DK", "WR+MO+TF", "WM+BM+SM"};
bool job_advanced(int j) { return j >= 10 && j < 16; }
int job_step_basic(int j, int dir, int n) { for (int k = 0; k < n; k++) { j = (j + dir + n) % n; if (!job_advanced(j)) return j; } return j; }   // (the old stepping, now skipping the advanced jobs)
struct JobMenu { bool open = false, closing = false, tag = false, random_ok = false; int cur = 0, now_job = 0, ch = 0, slot = -1, field = 0; int64_t t0 = 0, close_t = 0, move_t = 0, shake_t = 0; } g_jm;
int jm_count() { return g_jm.random_ok ? 17 : 16; }
void jobmenu_open(int cur_job, int ch, bool tag, bool random_ok, int slot, int field) {
    g_jm = JobMenu{}; g_jm.open = true; g_jm.tag = tag; g_jm.random_ok = random_ok; g_jm.now_job = cur_job; g_jm.cur = std::clamp(cur_job, 0, (random_ok ? 17 : 16) - 1);
    g_jm.ch = ch; g_jm.slot = slot; g_jm.field = field; g_jm.t0 = g_jm.move_t = steady_ms();
    std::fprintf(stderr, "[JOBMENU] open for the %s (%s), now %s\n", tag ? "tag-in" : "main", ch ? dissidia_tagteam_char_name(static_cast<uint8_t>(ch)).c_str() : "-", cur_job >= 16 ? "Random" : kFfaoJob[cur_job & 15]);
}
void jobmenu_close() { if (g_jm.open && !g_jm.closing) { g_jm.closing = true; g_jm.close_t = steady_ms(); } }
bool jobmenu_up() { if (g_jm.open && g_jm.closing && steady_ms() - g_jm.close_t > 160) g_jm.open = false; return g_jm.open; }
// returns -1 nothing, -2 closed, else the job set (16 = Random)
int jobmenu_input(uint8_t* rdram, recomp_context* ctx, uint32_t pressed) {
    if (!g_jm.open || g_jm.closing) return -1;
    const int n = jm_count();
    if (pressed & BTN_UP) { g_jm.cur = (g_jm.cur + n - 1) % n; g_jm.move_t = steady_ms(); play_se(rdram, ctx, 1); }
    if (pressed & BTN_DOWN) { g_jm.cur = (g_jm.cur + 1) % n; g_jm.move_t = steady_ms(); play_se(rdram, ctx, 1); }
    if (pressed & BTN_CIRCLE) { jobmenu_close(); play_se(rdram, ctx, 1); std::fprintf(stderr, "[JOBMENU] closed, no change\n"); return -2; }
    if (pressed & BTN_CROSS) {
        if (g_jm.cur < 16 && job_advanced(g_jm.cur)) { g_jm.shake_t = steady_ms(); std::fprintf(stderr, "[JOBMENU] %s is an advanced job (%s): it cannot be set\n", kFfaoJob[g_jm.cur], kJobCombo[g_jm.cur]); return -1; }
        const int j = g_jm.cur; jobmenu_close(); play_se(rdram, ctx, 1);
        std::fprintf(stderr, "[JOBMENU] set %s\n", j >= 16 ? "Random" : kFfaoJob[j]); return j;
    }
    return -1;
}
void jobmenu_draw() {
    if (!jobmenu_up()) return;
    const int64_t now = steady_ms();
    const float e = g_jm.closing ? 1.f - la_ease(float(now - g_jm.close_t) / 150.f) : la_ease(float(now - g_jm.t0) / 190.f);
    const float W = 178.f, x0 = kScrW - W * e, keep = g_layer.opacity;
    g_layer.band(0.f, 0.f, kScrW, kScrH, [&](float, float) { return LayerColor{20, 18, 60, 0.28f * e}; });   // the screen dims behind the drawer
    g_layer.band(x0 - 12.f, 0.f, x0, kScrH, [&](float x, float) { const float t = (x - (x0 - 12.f)) / 12.f; return LayerColor{20, 20, 70, 0.35f * t * t}; });
    g_layer.band(x0, 0.f, kScrW, kScrH, [&](float, float y) { const float t = y / kScrH; return LayerColor{250 - 26 * t, 250 - 24 * t, 255 - 10 * t, 1.f}; });
    la_art(0, 0, 0, 256, 256, x0 + 40.f, 110.f, 170.f, 170.f, 0.16f);
    g_layer.band(x0, 0.f, x0 + 1.6f, kScrH, [&](float, float) { return LayerColor{40, 36, 120, 1.f}; });
    g_layer.band(x0 + 1.6f, 0.f, x0 + 2.4f, kScrH, [&](float, float) { return LayerColor{255, 255, 255, 0.9f}; });
    // heading: JOB in the retail serif, the fighter's face strip and name
    for (const auto& o : {std::pair<float, float>{1.f, 1.f}, {-0.5f, 0.f}, {0.5f, 0.f}, {0.f, -0.5f}})
        g_layer.serif_caps("Job", 16.f, 0.74f, 0.5f, x0 + 12.f + o.first, 24.f + o.second, LayerColor{30, 28, 70, 0.9f});
    g_layer.serif_caps("Job", 16.f, 0.74f, 0.5f, x0 + 12.f, 24.f, LayerColor{246, 246, 255, 1.f});
    if (g_jm.ch) {
        const std::string code = dissidia_tagteam_face_code(g_jm.ch);
        if (const dissidia::GimImage* f = dissidia_face_strip(code, true)) g_layer.image(f->rgba.data(), f->w, f->h, f->w - 96, 0, 96, 26, x0 + W - 92.f, 6.f, 86.f, 23.f, 1.f);
        const std::string nm = dissidia_tagteam_char_name(static_cast<uint8_t>(g_jm.ch)) + (g_jm.tag ? "  (tag-in)" : "");
        const float w = g_layer.text(nm, true, 5.8f, 0, 0, LayerColor{0, 0, 0, 0}, true);
        g_layer.text(nm, true, 5.8f, x0 + W - 8.f - w, 36.f, LayerColor{50, 60, 190, 1.f});
    }
    g_layer.band(x0 + 8.f, 39.5f, x0 + W - 8.f, 40.2f, [&](float x, float) { return LayerColor{150, 152, 200, 0.9f}; });
    // The heading has its own gap before the advanced rows.
    static const bool hdr_old = ENV_HOT("PSPRECOMP_TAGTEAM_JOBHDR_OLD") != nullptr; const float hdr = hdr_old ? 0.f : 7.f;
    const int n = jm_count(); const float y0 = 43.f, step = std::min(11.6f, (kScrH - 30.f - y0 - hdr) / float(n));
    float cur_y = y0;
    for (int j = 0; j < n; j++) {
        const float y = y0 + step * float(j) + (j >= 10 ? hdr : 0.f); const bool sel = j == g_jm.cur, adv = j < 16 && job_advanced(j), now_j = j == g_jm.now_job;
        const float ri = la_ease((float(now - g_jm.t0) - 60.f - 14.f * float(j)) / 160.f);   // (the rows slide in one after another)
        if (ri < 1.f) { g_layer.set_shift(14.f * (1.f - ri)); g_layer.opacity = keep * ri; }
        if (j == 10) g_layer.text("ADVANCED JOBS  -  combine basic jobs", true, 4.4f, x0 + 22.f, y - (hdr_old ? 0.8f : 1.6f), LayerColor{120, 110, 170, 1.f});
        if (sel) {
            const float sx = g_jm.shake_t && now - g_jm.shake_t < 300 ? 2.2f * std::sin(float(now - g_jm.shake_t) / 300.f * 18.85f) * (1.f - float(now - g_jm.shake_t) / 300.f) : 0.f;
            la_plate(x0 + 8.f + sx, x0 + W - 6.f + sx, y - 0.5f, step - 0.6f, adv ? 0 : 1, 5.f);
            if (!adv) { const float p = la_shine_p(now - g_jm.move_t); if (p < 1.f) la_shine(x0 + 8.f, x0 + W - 6.f, y - 0.5f, step - 0.6f, p, 5.f); }
            cur_y = y;
        }
        const std::string nm = j >= 16 ? std::string("Random") : std::string(kFfaoJob[j]);
        const LayerColor tc = sel && !adv ? LayerColor{255, 255, 255, 1.f} : adv ? LayerColor{150, 150, 172, 1.f} : LayerColor{40, 42, 66, 1.f};
        if (j < 16) g_layer.text(kJobShort[j], true, 4.6f, x0 + 22.f, y + step * 0.62f, sel && !adv ? LayerColor{200, 210, 255, 1.f} : LayerColor{120, 124, 180, adv ? 0.6f : 1.f});
        g_layer.text(nm, true, 6.4f, x0 + 36.f, y + step * 0.68f, tc);
        if (adv) { const float w = g_layer.text(kJobComboShort[j], true, 4.6f, 0, 0, LayerColor{0, 0, 0, 0}, true); g_layer.text(kJobComboShort[j], true, 4.6f, x0 + W - 12.f - w, y + step * 0.64f, LayerColor{140, 120, 180, 1.f}); }
        if (now_j) la_gem(x0 + 11.5f, y + step * 0.5f - 2.5f, 6.f, 5.f);   // (the job set now)
        if (ri < 1.f) { g_layer.set_shift(0.f); g_layer.opacity = keep; }
    }
    // the tooltip beside the cursor row: the job's power; an advanced job also says what makes it
    if (!g_jm.closing && e >= 1.f) {
        const int j = g_jm.cur; const float ta = la_ease(float(now - g_jm.move_t - 120) / 160.f);
        std::string l1, l2;
        if (j >= 16) { l1 = "Random"; l2 = "a random job, drawn when the battle starts"; }
        else if (job_advanced(j)) { l1 = std::string(kFfaoJob[j]) + ": " + kFfaoFx[j]; l2 = std::string("Advanced job: combine ") + kJobCombo[j]; }
        else { l1 = kFfaoJob[j]; l2 = kFfaoFx[j]; }
        if (ta > 0.f) {
            const float w = std::max(g_layer.text(l1, true, 5.6f, 0, 0, LayerColor{0, 0, 0, 0}, true), g_layer.text(l2, true, 5.2f, 0, 0, LayerColor{0, 0, 0, 0}, true)) + 14.f;
            const float bx1 = x0 - 10.f, bx0 = bx1 - w, by0 = std::clamp(cur_y - 6.f, 34.f, kScrH - 40.f), by1 = by0 + 22.f; const float oa = g_layer.opacity; g_layer.opacity = oa * ta;
            g_layer.band(bx0 + 1.f, by0 + 1.5f, bx1 + 1.f, by1 + 1.5f, [&](float, float) { return LayerColor{20, 20, 70, 0.25f}; });
            g_layer.band(bx0, by0, bx1, by1, [&](float x, float y) { const float ed = std::min({x - bx0, bx1 - x, y - by0, by1 - y}); const float t = (y - by0) / 22.f; return ed < 0.8f ? LayerColor{40, 36, 120, 1.f} : LayerColor{58 - 20 * t, 54 - 18 * t, 150 - 40 * t, 0.97f}; });
            gs_tri(bx1 + 3.f, std::clamp(cur_y + step * 0.5f, by0 + 4.f, by1 - 4.f), 3.f, true, LayerColor{40, 36, 120, 1.f});
            g_layer.text(l1, true, 5.6f, bx0 + 7.f, by0 + 9.f, job_advanced(j) ? LayerColor{255, 214, 120, 1.f} : LayerColor{110, 232, 240, 1.f});
            g_layer.text(l2, true, 5.2f, bx0 + 7.f, by0 + 17.5f, LayerColor{255, 255, 255, 1.f});
            g_layer.opacity = oa;
        }
    }
    // the drawer's own hint line
    g_layer.band(x0, kScrH - 16.f, kScrW, kScrH, [&](float, float y) { const float t = (y - (kScrH - 16.f)) / 16.f; return LayerColor{58 - 20 * t, 54 - 18 * t, 140 - 30 * t, 1.f}; });
    gs_hints("Up/Down: job   Cross: set   Circle: back", x0 + 10.f, kScrH - 5.f, 6.f, LayerColor{255, 255, 255, 1.f}, LayerColor{255, 255, 255, 1.f}, false, 8.f);
    if (ENV_HOT("PSPRECOMP_TAGTEAM_JOBMENU_LOG")) { static int lc = -1; if (lc != g_jm.cur) { lc = g_jm.cur; std::fprintf(stderr, "[JOBMENU] cursor on %s\n", g_jm.cur >= 16 ? "Random" : kFfaoJob[g_jm.cur]); } }
}
int ffa_fields(int slot) {
    const int jb = dissidia_tagteam_ffa_jobs_ui() ? 0x20 : 0;   // the main's JOB
    if (slot == 0) { uint8_t p1[2] = {0, 255}; dissidia_tagteam_ffa_p1_get(p1); return 0x16 | jb | (jb && p1[1] != 255 ? 0x40 : 0); }
    uint8_t sl[4] = {1, 0, 0, 5}; dissidia_tagteam_ffa_get(slot - 1, sl);
    return sl[0] ? 0x1E | jb | (jb && sl[2] != 255 ? 0x40 : 0) : 0x2;
}
void ffa_screen(uint8_t* rdram, recomp_context* ctx, uint32_t pressed) {
    if (g_dlg_mode == 4) { ffa_picker(rdram, ctx, pressed); return; }
    if (jobmenu_up() && g_jm.slot >= 100) {   // the job drawer of a single player Free-for-all slot (slot 100 + n) has the pad
        const int j = jobmenu_input(rdram, ctx, pressed); pressed = 0;
        if (j >= 0) dissidia_tagteam_ffa_job_set(g_jm.slot - 100, g_jm.field - 5, j);
    }
    uint8_t slots[3][4]; for (int i = 0; i < 3; i++) dissidia_tagteam_ffa_get(i, slots[i]);
    auto finish = [&]() { g_dlg_open = false; g_dlg_mode = 0; play_se(rdram, ctx, 1); if (g_ffa_then_lobby) { g_ffa_then_lobby = false; g_dlg_mode = 2; g_dlg_open = true; } };
    if ((pressed & BTN_CIRCLE) && g_ms_pre) { g_ms_pre = false; g_dlg_mode = 5; g_ms_first = true; g_ffa_flow = false; g_ffa_then_lobby = false; play_se(rdram, ctx, 1); return; }   // (hosted by the Mode Select: back to it)
    if ((pressed & BTN_CIRCLE) && g_ffa_flow && !ENV_HOT("PSPRECOMP_TAGTEAM_FFA_OLDBACK")) {   // user "Circle on the players screen starts the battle instead of going back":
        // in the Free-for-all flow Circle leaves the flow (no battle starts); the setup screen under it is back (Select: the lobby, Circle: retail's way back)
        g_dlg_open = false; g_dlg_mode = 0; g_ffa_then_lobby = false; g_ffa_flow = false; g_rearm = true; play_se(rdram, ctx, 1);
        std::fprintf(stderr, "[FFA] players screen: Circle, back to the setup screen (no battle)\n");
        return;
    }
    if (pressed & (BTN_CIRCLE | BTN_OPEN)) { finish(); return; }
    auto clamp_field = [&]() { const int m = ffa_fields(g_ffa_slot); if (!((m >> g_ffa_field) & 1)) { for (int i = 0; i < 6; i++) if ((m >> kFfaOrd[i]) & 1) { g_ffa_field = kFfaOrd[i]; break; } } };
    if (pressed & BTN_UP) { g_ffa_slot = (g_ffa_slot + 4) % 5; clamp_field(); play_se(rdram, ctx, 1); }
    if (pressed & BTN_DOWN) { g_ffa_slot = (g_ffa_slot + 1) % 5; clamp_field(); play_se(rdram, ctx, 1); }
    if (g_ffa_slot < 4 && (pressed & (BTN_LEFTK | BTN_RIGHT))) {
        const int m = ffa_fields(g_ffa_slot), d = (pressed & BTN_RIGHT) ? 1 : -1;
        int ci = 0; for (int i = 0; i < 6; i++) if (kFfaOrd[i] == g_ffa_field) ci = i;
        for (int k = 1, i = ci; k <= 6; k++) { i += d; if (i < 0 || i > 5) break; if ((m >> kFfaOrd[i]) & 1) { g_ffa_field = kFfaOrd[i]; play_se(rdram, ctx, 1); break; } }
    }
    clamp_field();
    if ((pressed & BTN_L) && g_ffa_slot < 4 && (g_ffa_field == 1 || g_ffa_field == 2)) {   // L: P3 / P4 on <-> Off (MAIN), a tag-in Random <-> None
        if (g_ffa_field == 1 && g_ffa_slot >= 2) { uint8_t sl[4] = {1, 0, 0, 5}; dissidia_tagteam_ffa_get(g_ffa_slot - 1, sl); sl[0] = sl[0] ? 0 : 1; if (!sl[0]) sl[1] = 0; dissidia_tagteam_ffa_set(g_ffa_slot - 1, sl); play_se(rdram, ctx, 1); }
        else if (g_ffa_field == 2) { if (g_ffa_slot == 0) { uint8_t p1[2]; dissidia_tagteam_ffa_p1_get(p1); p1[1] = p1[1] == 255 ? 0 : 255; dissidia_tagteam_ffa_p1_set(p1); } else { uint8_t sl[4] = {1, 0, 0, 5}; dissidia_tagteam_ffa_get(g_ffa_slot - 1, sl); sl[2] = sl[2] == 255 ? 0 : 255; dissidia_tagteam_ffa_set(g_ffa_slot - 1, sl); } play_se(rdram, ctx, 1); }
    }
    if ((pressed & BTN_SQUARE) && ENV_HOT("PSPRECOMP_TAGTEAM_FFA_GRIDPICK") && g_ffa_slot < 4 && g_ffa_field == 1) {   // Square on a MAIN: the quick grid (Random / Off, no trip to the game's selector)
        uint8_t sl[4] = {1, 0, 0, 5}; uint8_t p1[2] = {0, 0}; if (g_ffa_slot == 0) dissidia_tagteam_ffa_p1_get(p1); else dissidia_tagteam_ffa_get(g_ffa_slot - 1, sl);
        uint8_t ros[40]; const int rn = dissidia_tagteam_roster(ros); const uint8_t cur = g_ffa_slot == 0 ? p1[0] : (!sl[0] ? 254 : sl[1]);
        g_pk_opts.clear(); g_pk_opts.push_back(0); if (g_ffa_slot >= 2) g_pk_opts.push_back(254); for (int k = 0; k < rn; k++) g_pk_opts.push_back(ros[k]);
        g_pk_slot = g_ffa_slot; g_pk_field = 1; g_pk_sel = 0; for (size_t k = 0; k < g_pk_opts.size(); k++) if (g_pk_opts[k] == cur) g_pk_sel = static_cast<int>(k);
        g_dlg_mode = 4; play_se(rdram, ctx, 1); return;
    }
    const bool job_cell = g_ffa_slot < 4 && (g_ffa_field == 5 || g_ffa_field == 6) && ((ffa_fields(g_ffa_slot) >> g_ffa_field) & 1);
    if (job_cell && !jobmenu_old() && (pressed & BTN_CROSS)) {   // Cross opens the job drawer (Random for a CPU slot)
        uint8_t jb[2]; dissidia_tagteam_ffa_job_get(g_ffa_slot, jb); const int f = g_ffa_field - 5; int ch = 0;
        if (g_ffa_slot == 0) { uint8_t p1[2] = {0, 255}; dissidia_tagteam_ffa_p1_get(p1); ch = f ? (p1[1] == 255 ? 0 : p1[1]) : p1[0]; } else { uint8_t sl[4] = {1, 0, 0, 5}; dissidia_tagteam_ffa_get(g_ffa_slot - 1, sl); ch = f ? (sl[2] == 255 ? 0 : sl[2]) : sl[1]; }
        jobmenu_open(jb[f], ch, f == 1, g_ffa_slot != 0, 100 + g_ffa_slot, g_ffa_field); play_se(rdram, ctx, 1); pressed = 0;
    }
    if (job_cell && !jobmenu_old()) pressed &= ~BTN_SQUARE;
    if (job_cell && (pressed & (BTN_CROSS | BTN_SQUARE))) {   // the job of ONE fighter (his main's or his tag-in's): Cross next, Square previous (a CPU also has Random)
        uint8_t jb[2]; dissidia_tagteam_ffa_job_get(g_ffa_slot, jb); const int f = g_ffa_field - 5, n = g_ffa_slot == 0 ? 16 : 17;
        dissidia_tagteam_ffa_job_set(g_ffa_slot, f, (jb[f] + ((pressed & BTN_SQUARE) ? n - 1 : 1)) % n); play_se(rdram, ctx, 1);
    }
    const bool team_cell = g_ffa_slot < 4 && g_ffa_field == 4 && ((ffa_fields(g_ffa_slot) >> 4) & 1);
    if (team_cell && (pressed & (BTN_CROSS | BTN_R))) { uint8_t& t = g_ffa_team_ui[g_ffa_slot]; t = static_cast<uint8_t>((t + ((pressed & BTN_R) ? 3 : 1)) & 3); play_se(rdram, ctx, 1); }   // Cross: next team letter, R: back
    if (!team_cell && !job_cell && (pressed & BTN_CROSS)) {
        if (g_ffa_slot == 4) { finish(); return; }
        uint8_t sl[4] = {1, 0, 0, 5}; uint8_t p1[2] = {0, 0}; if (g_ffa_slot == 0) dissidia_tagteam_ffa_p1_get(p1); else dissidia_tagteam_ffa_get(g_ffa_slot - 1, sl);
        auto open_list = [&](uint8_t cur) {
            uint8_t ros[40]; const int rn = dissidia_tagteam_roster(ros);
            g_pk_opts.clear(); g_pk_opts.push_back(0);
            if (g_ffa_field == 2) g_pk_opts.push_back(255);          // tag-in: None
            if (g_ffa_field == 1 && g_ffa_slot >= 2) g_pk_opts.push_back(254);   // P3 / P4: Off
            for (int k = 0; k < rn; k++) g_pk_opts.push_back(ros[k]);
            g_pk_slot = g_ffa_slot; g_pk_field = g_ffa_field; g_pk_sel = 0;
            for (size_t k = 0; k < g_pk_opts.size(); k++) if (g_pk_opts[k] == cur) g_pk_sel = static_cast<int>(k);
            g_dlg_mode = 4; play_se(rdram, ctx, 1);
        };
        static const bool grid_main = ENV_HOT("PSPRECOMP_TAGTEAM_FFA_GRIDMAIN") != nullptr;
        if (g_ffa_flow && !grid_main && g_ffa_field <= 2 && g_ms_pre && !ps_old()) {   // the game's real Player Select (Quick Battle 1-on-1) for every fighter field
            g_hop_slot = g_ffa_slot; g_hop_field = g_ffa_field;
            g_ms_pre = false; g_ms_hop = true; g_dlg_open = false; g_dlg_mode = 0; g_ffa_then_lobby = false; g_ffa_flow = false; play_se(rdram, ctx, 2);
            g_qb_mode = QB_PICK;
            std::fprintf(stderr, "[FFA] players screen: P%d %s -> the game's Player Select (Quick Battle 1-on-1)\n", g_ffa_slot + 1, g_ffa_field == 1 ? "main" : "tag-in");
            return;
        }
        if (g_ffa_flow && !grid_main && g_ffa_field <= 2) {   // the game's own character grid (CPU Select) for every fighter field; its 1st pick comes back
            g_hop_slot = g_ffa_slot; g_hop_field = g_ffa_field;
            if (okp(g_sp_screen_last)) for (uint32_t k = 0; k < 40u; k++) gw_b(g_ram, psp_off((g_sp_screen_last + 0x8B4u + k))) = 0;   // CPU Select starts empty: its 1st pick is the answer
            if (g_ms_pre) {   // still in the Mode Select: let retail's screens come now (Party Select first; P2..P4: one scripted Cross on it, then CPU Select is the player's)
                g_ms_pre = false; g_ms_hop = true; g_dlg_open = false; g_dlg_mode = 0; g_ffa_then_lobby = false; g_ffa_flow = false; play_se(rdram, ctx, 2);
                std::fprintf(stderr, "[FFA] players screen (Mode Select): P%d %s -> the game's %s\n", g_ffa_slot + 1, g_ffa_field == 1 ? "main" : "tag-in", "character select");
                return;
            }
            g_dlg_open = false; g_dlg_mode = 0; g_ffa_then_lobby = false; g_ffa_flow = false; g_rearm = true; play_se(rdram, ctx, 2);
            if (dissidia_tagteam_inject_old()) g_inject_circle.store(6, std::memory_order_relaxed); else sp_back_direct(rdram, ctx);
            std::fprintf(stderr, "[FFA] players screen: P%d %s -> the game's %s\n", g_ffa_slot + 1, g_ffa_field == 1 ? "main" : "tag-in", "character select");
            return;
        }
        if (g_ffa_slot == 0) open_list(p1[g_ffa_field - 1]);
        else if (g_ffa_field == 3) { sl[3] = static_cast<uint8_t>(sl[3] % 9 + 1); dissidia_tagteam_ffa_set(g_ffa_slot - 1, sl); play_se(rdram, ctx, 1); }
        else open_list(g_ffa_field == 1 && !sl[0] ? 254 : sl[g_ffa_field]);
    }
    gs_background(); gs_title("FREE-FOR-ALL", "Every fighter for themselves");
    ffa_push_teams();
    const bool jobs_ui = dissidia_tagteam_ffa_jobs_ui();
    const float xa = 24.f, xb = 456.f;
    // text x of each field: the old screen MAIN 62, TAG-IN 170, STRENGTH 278, TEAM 378; with jobs MAIN, JOB, TAG-IN, JOB, STRENGTH, TEAM (fields 1, 5, 2, 6, 3, 4)
    const float tx_old[7] = {0.f, 62.f, 170.f, 278.f, 378.f, 0.f, 0.f}, tx_new[7] = {0.f, 60.f, 206.f, 352.f, 402.f, 136.f, 282.f};
    const float* tx = jobs_ui ? tx_new : tx_old; const float txe[7] = {0.f, jobs_ui ? 132.f : 170.f, jobs_ui ? 278.f : 278.f, jobs_ui ? 398.f : 378.f, 456.f, 202.f, 348.f};
    const char* head[7] = {"", "MAIN", "TAG-IN", "STRENGTH", "TEAM", "JOB", "JOB"};
    for (int f = 1; f < 7; f++) if (jobs_ui || f < 5) g_layer.text(head[f], true, 5.6f, tx[f], 46.f, LayerColor{80, 84, 140, 1.f});
    std::string jhelp;
    for (int p = 0; p < 4; p++) {
        const float y = 50.f + 42.f * float(p), h = 38.f;
        const bool human = p == 0, on = human || slots[p - 1][0];
        gs_card(xa, y, xb, y + h);
        const LayerColor col = kSlotCol[p];
        g_layer.band(xa, y, xa + 30.f, y + h, [&](float, float) { return LayerColor{on ? col.r : 150.f, on ? col.g : 150.f, on ? col.b : 160.f, 1.f}; });
        g_layer.text(kSlotName[p], true, 10.f, xa + 4.f, y + 23.f, LayerColor{255, 255, 255, 1.f});
        g_layer.text(p < dissidia_split_local_players() ? "Local player" : human ? "You" : on ? "CPU" : "Off", true, 5.4f, xa + 36.f, y + 11.f, LayerColor{110, 114, 160, 1.f});
        std::string vals[7]; uint8_t jb[2] = {0, 0}; dissidia_tagteam_ffa_job_get(p, jb); bool tagnone = false;
        if (human) { uint8_t p1[2]; dissidia_tagteam_ffa_p1_get(p1); vals[1] = slot_char_text(p1[0], false); vals[2] = slot_char_text(p1[1], true); tagnone = p1[1] == 255;
            if (!ENV_HOT("PSPRECOMP_TAGTEAM_FFASPLV_OLD")) { if (p1[0] > 0 && p1[0] < 254) vals[1] += ffao_lv_suffix(p1[0]); if (p1[1] > 0 && p1[1] < 254) vals[2] += ffao_lv_suffix(p1[1]); } }   // P1's levels like the online players screen's
        else { const uint8_t* s = slots[p - 1]; vals[1] = s[0] ? slot_char_text(s[1], false) : "Off"; vals[2] = s[0] ? slot_char_text(s[2], true) : "-"; vals[3] = s[0] ? kStrName[std::clamp<int>(s[3], 1, 9) - 1] : "-"; tagnone = s[2] == 255; }
        if (jobs_ui) { vals[5] = on ? ffa_job_text(jb[0]) : "-"; vals[6] = on && !tagnone ? ffa_job_text(jb[1]) : "-"; }
        if (on) vals[4] = std::string("Team ") + kTeamLetter[g_ffa_team_ui[p] & 3]; else vals[4] = "-";
        const int m = ffa_fields(p);
        for (int f = 1; f < 7; f++) {
            if (vals[f].empty()) continue;
            const bool sel = p == g_ffa_slot && f == g_ffa_field && ((m >> f) & 1);
            const float fx0 = tx[f] - 6.f, fx1 = txe[f] - 8.f;
            if (sel && f >= 5) { const int j = f == 5 ? jb[0] : jb[1]; jhelp = j >= 16 ? std::string("Random: a random job, drawn when the battle starts") : std::string(kFfaoJob[j & 15]) + ": " + kFfaoFx[j & 15]; }
            if (f == 4 && on) {   // the team chip: the team's colour, like the colour of the player's number
                const LayerColor tc = kTeamCol[g_ffa_team_ui[p] & 3];
                g_layer.band(fx0 - 1.f, y + 15.f, fx0 + 2.f, y + h - 5.f, [&](float, float) { return tc; });
            }
            if (sel) g_layer.band(fx0, y + 14.f, fx1, y + h - 4.f, [&](float, float yy) { return LayerColor{90 + 40 * (yy - y) / h, 96 + 40 * (yy - y) / h, 200.f, 1.f}; });
            float em = f == 4 ? 7.f : f >= 5 ? 6.2f : 7.4f; { const float mw = fx1 - tx[f] + 2.f, tw = g_layer.text(vals[f], true, em, 0, 0, LayerColor{0, 0, 0, 0}, true); if (jobs_ui && tw > mw) em *= mw / tw; }
            g_layer.text(vals[f], true, em, tx[f] + (f == 4 && on ? 3.f : 0.f), y + 28.f, sel ? LayerColor{255, 255, 255, 1.f} : (on ? LayerColor{40, 42, 65, 1.f} : LayerColor{130, 130, 150, 1.f}));
        }
    }
    {   // who fights whom: the teams in a line, or a warning when everybody is on one team
        int nin = 0, nt = 0; const bool custom = ffa_team_custom(&nin, &nt); std::string line; LayerColor lc{60, 62, 120, 1.f};
        if (nt < 2) { line = "Everybody is on one team: pick at least two teams"; lc = LayerColor{190, 50, 40, 1.f}; }
        else if (!custom) line = "Free-for-all: every fighter for themselves";
        else {
            int pi = 0; for (int t = 0; t < 4; t++) { std::string m; int cnt = 0;
                for (int p = 0; p < 4; p++) { bool on = p == 0; if (p) { uint8_t sl[4] = {1, 0, 0, 5}; dissidia_tagteam_ffa_get(p - 1, sl); on = sl[0] != 0; } if (on && g_ffa_team_ui[p] == t) { m += std::string(m.empty() ? "" : " + ") + kSlotName[p]; cnt++; } }
                if (cnt) { if (pi++) line += "   vs   "; line += std::string("Team ") + kTeamLetter[t] + ": " + m; } }
        }
        const float w = g_layer.text(line, true, 6.2f, 0, 0, LayerColor{0, 0, 0, 0}, true); g_layer.text(line, true, 6.2f, (kScrW - w) / 2.f, 225.f, lc);
    }
    gs_row(170.f, 310.f, 228.f, 15.f, g_ffa_slot == 4, "DONE", "", false, 7.2f);
    gs_footer(g_ffa_flow ? "Arrows: move   Cross: select   L: clear   Circle: back" : "Arrows: move   Cross: change   Circle: done", jobmenu_old() ? jhelp : std::string());
    jobmenu_draw();
}

void card_head(float cx0, float cx1) {   // the pale pill behind a card's heading (retail's "Party A" plate)
    if (style_old()) return;
    gs_bar(cx0 + 5.f, cx1 - 5.f, 51.f, 15.f, [&](float, float v, float e) { return e > 0.88f ? LayerColor{150, 154, 205, 1.f} : LayerColor{226 - 24 * v, 228 - 24 * v, 250 - 14 * v, 1.f}; });
}


// Who is on which team, for the online lobby's card and the setup screen's panel: the sides as retail knows them (Party
// A royal blue, Party B red), each player with face strip, HUMAN / CPU mark and tag-in faces, "VS" between.
//
// The Free-for-all groups seats by TEAM (tagteam_teams.h); a seat without a team mate is a team of one. Read live from
// the room's beacons every frame.
struct TvMember { std::string name; int ch = 0; bool host = false, cpu = false, me = false, empty = false; uint8_t res[4] = {}; int nres = 0; int seat = -1; };
struct TvGroup { std::string title; LayerColor col{60, 60, 120, 1.f}; std::vector<TvMember> m; };
int tv_collect(const uint8_t* L, std::vector<TvGroup>& out) {
    out.clear(); LobbyRow r[16]; const int np = dissidia_tagteam_lobby_roster(r);
    auto member = [&](int i, int seat) { TvMember t; const LobbyRow& q = r[i]; t.name = q.name; t.host = q.host; t.me = q.local; t.seat = seat;
        // the fighter he drives: his first own row that is not a CPU row (the battle's rule, ffa_player_char), else his first own row, else the first row; the others are his reserve
        int fr = -1; for (int k = 0; k < q.n && fr < 0; k++) if (((q.own_mask >> k) & 1) && !((q.cpu_mask >> k) & 1)) fr = k;
        for (int k = 0; k < q.n && fr < 0; k++) if ((q.own_mask >> k) & 1) fr = k;
        if (fr < 0 && q.n > 0) fr = 0;
        t.ch = fr >= 0 ? q.regs[fr] : 0; t.cpu = fr >= 0 && ((q.cpu_mask >> fr) & 1);
        for (int k = 0; k < q.n && t.nres < 4; k++) if (k != fr && q.regs[k] && (!q.own_mask || ((q.own_mask >> k) & 1))) t.res[t.nres++] = q.regs[k]; return t; };
    if (L[0] == 3) {   // the seats grouped by team
        int seat[16]; std::fill(seat, seat + 16, -1); dissidia_tagteam_lobby_seats(seat); { int hm = 0; for (int i = 0; i < 4; i++) if (seat[i] >= 0) hm = i + 1; for (int i = 4; i < 16; i++) seat[i] = i < np && hm >= 4 ? i : -1; }   // (seats 5 and up: humans past four)
        const int nseat = lobby_fighters(L, np);
        // The seats' teams are the players' own picks and the host's CPU rows (as the roster sends them), players in
        // seat order.
        int tp[16]; const bool tpl = !ENV_HOT("PSPRECOMP_TAGTEAM_TEAMSPANEL_OLD") && dissidia_tagteam_teamplay_seat_teams(std::min(nseat, 16), tp, false);
        if (tpl) { for (int i = 0; i < 16; i++) seat[i] = i < np ? i : -1;
            static std::string last; std::string cur; for (int i = 0; i < std::min(nseat, 12); i++) { if (i) cur += ","; cur += std::to_string(tp[i]); }
            if (cur != last) { last = cur; std::fprintf(stderr, "[TTLOBBY] Teams panel: the seats' teams %s\n", cur.c_str()); } }
        for (int sidx = 0; sidx < nseat && sidx < 16; sidx++) {
            if (!tpl && sidx >= 6) { out.push_back(TvGroup{std::string(1, static_cast<char>('A' + sidx)), kSlotCol[sidx], {}}); if (seat[sidx] >= 0) out.back().m.push_back(member(seat[sidx], sidx)); else out.pop_back(); continue; }   // (the host's team layout has six seats; the players past them play for themselves)
            const int t = std::clamp(tpl ? tp[sidx] : dissidia_tagteam_lobby_team_of(sidx), 0, 5); TvGroup* g = nullptr;
            for (TvGroup& x : out) if (x.title.size() == 1 && x.title[0] == kTeamLetter[t]) g = &x;
            if (!g) { out.push_back(TvGroup{std::string(1, kTeamLetter[t]), kTeamCol[t], {}}); g = &out.back(); }
            TvMember m; if (seat[sidx] >= 0) m = member(seat[sidx], sidx); else { m.seat = sidx; m.empty = true; m.cpu = L[2] != 0; m.name = L[2] ? "CPU fighter" : "waiting for a player"; }
            g->m.push_back(m);
        }
        return static_cast<int>(out.size());
    }
    TvGroup pa{"PARTY A", LayerColor{40, 90, 220, 1.f}, {}}, pb{"PARTY B", LayerColor{210, 50, 60, 1.f}, {}}, none{"CHOOSING A PARTY", LayerColor{110, 112, 150, 1.f}, {}};
    for (int i = 0; i < np; i++) (r[i].party == 0 ? pa : r[i].party == 1 ? pb : none).m.push_back(member(i, -1));
    uint8_t cr[5] = {}; int cparty = -1; const int cn = dissidia_tagteam_lobby_cpu_party(cr, &cparty);
    if (cn > 0 && (cparty == 0 || cparty == 1)) { TvGroup& g = cparty == 0 ? pa : pb; for (int k = 0; k < cn; k++) { TvMember t; t.name = "CPU"; t.ch = cr[k]; t.cpu = true; g.m.push_back(t); } }
    out.push_back(pa); out.push_back(pb); if (!none.m.empty()) out.push_back(none);
    return static_cast<int>(out.size());
}
// draws the groups into the box; `dark`: on the setup screen's navy panel, else on a pale card. sel_seat: the Free-for-all seat the host is editing (-1 none)
void tv_draw(const uint8_t* L, float x0, float y0, float x1, float y1, bool dark, float a, int sel_seat) {
    std::vector<TvGroup> grp; tv_collect(L, grp);
    const bool ffa = L[0] == 3; int rows = 0, heads = 0; for (const TvGroup& g : grp) { rows += std::max<int>(1, g.m.size()); if (!ffa || g.m.size() > 1) heads++; }
    const bool many = ffa && grp.size() > 6;   // (no "VS" lines: the room is for the players)
    const int vs = many ? 0 : std::max(0, static_cast<int>(grp.size()) - 1 - (ffa ? 0 : (grp.size() > 2 ? 1 : 0)));
    float rh = 15.f; const float avail = y1 - y0 - 4.f;
    while (rh > (rows > 6 ? 7.f : 9.f) && rows * rh + heads * 11.f + vs * 9.f > avail) rh -= 1.f;
    const LayerColor ink = dark ? LayerColor{235, 238, 255, a} : LayerColor{40, 42, 65, a}, dim = dark ? LayerColor{170, 180, 235, a} : LayerColor{100, 104, 150, a};
    float y = y0 + 2.f; int gi = 0;
    for (const TvGroup& g : grp) {
        if (gi++ > 0 && !many && (ffa || g.title != "CHOOSING A PARTY")) { const float w = g_layer.text("VS", true, 6.f, 0, 0, LayerColor{0, 0, 0, 0}, true); g_layer.text("VS", true, 6.f, (x0 + x1) / 2.f - w / 2.f, y + 7.f, LayerColor{200, 70, 70, a}); y += 9.f; }
        const bool head = !ffa || g.m.size() > 1;
        if (head) {   // the side's plate: its colour as a pill with the name in white
            std::string t = g.title; if (ffa) t = "TEAM " + t;
            gs_bar(x0 + 4.f, x1 - 4.f, y, 10.f, [&](float, float v, float e) { return e > 0.9f ? LayerColor{g.col.r * 0.6f, g.col.g * 0.6f, g.col.b * 0.6f, a} : LayerColor{g.col.r * (1.15f - 0.35f * v), g.col.g * (1.15f - 0.35f * v), g.col.b * (1.15f - 0.35f * v), a}; });
            g_layer.text(t, true, 5.8f, x0 + 14.f, y + 7.6f, LayerColor{255, 255, 255, a});
            if (!ffa) { const std::string c = std::to_string(g.m.size()) + (g.m.size() == 1 ? " player" : " players"); const float w = g_layer.text(c, true, 5.2f, 0, 0, LayerColor{0, 0, 0, 0}, true); if (!g.m.empty()) g_layer.text(c, true, 5.2f, x1 - 14.f - w, y + 7.4f, LayerColor{235, 238, 255, a * 0.9f}); }
            y += 11.f;
        }
        if (g.m.empty()) { g_layer.text("nobody yet", true, 5.6f, x0 + 14.f, y + rh * 0.7f, dim); y += rh; continue; }
        for (const TvMember& m : g.m) {
            const bool sel = ffa && m.seat >= 0 && m.seat == sel_seat;
            if (sel) g_layer.band(x0 + 2.f, y - 0.5f, x1 - 2.f, y + rh - 0.5f, [&](float, float) { return LayerColor{255, 170, 60, 0.55f * a}; });
            const float fh = std::min(rh - 2.f, 13.f), fw = fh * 3.f;
            if (ffa && g.title.size() == 1) {   // Free-for-all: the team letter in a chip in the team's colour (a team of one has no plate)
                g_layer.band(x0 + 3.f, y + 1.f, x0 + 11.f, y + rh - 1.f, [&](float, float) { return LayerColor{g.col.r, g.col.g, g.col.b, a * (m.empty ? 0.5f : 1.f)}; });
                g_layer.text(g.title, true, 5.4f, x0 + 5.2f, y + rh * 0.5f + 2.f, LayerColor{255, 255, 255, a});
            } else g_layer.band(x0 + 5.f, y + 1.f, x0 + 8.f, y + rh - 1.f, [&](float, float) { return LayerColor{g.col.r, g.col.g, g.col.b, a * (m.empty ? 0.4f : 1.f)}; });
            int iw = 0, ih = 0; const uint32_t* px = (m.ch >= 1 && m.ch <= 33) ? dissidia_tagteam_face_px(dissidia_tagteam_char_code(m.ch), &iw, &ih) : nullptr;
            const float fx = x0 + (ffa ? 14.f : 11.f);
            if (px && iw > 0) g_layer.image(px, iw, ih, 0, 0, iw, std::min(ih, 26), fx, y + 1.f, fw, fh, a);
            else {   // no fighter yet: the box says so (an empty grey box reads as a picture that failed to load)
                g_layer.band(fx, y + 1.f, fx + fw, y + 1.f + fh, [&](float, float) { return dark ? LayerColor{50, 56, 110, a} : LayerColor{196, 200, 228, a}; });
                const float qe = std::min(fh * 0.8f, 7.f), qw = g_layer.text("?", true, qe, 0, 0, LayerColor{0, 0, 0, 0}, true);
                g_layer.text("?", true, qe, fx + (fw - qw) / 2.f, y + 1.f + fh / 2.f + qe * 0.36f, dark ? LayerColor{170, 180, 235, a} : LayerColor{255, 255, 255, a});
            }
            const float tx = fx + fw + 4.f, by = y + rh * 0.5f + 2.3f;
            std::string nm = m.name + (m.host ? " *" : ""); const float em = rh >= 13.f ? 6.2f : 5.6f;
            float nw = g_layer.text(nm, true, em, 0, 0, LayerColor{0, 0, 0, 0}, true); const float maxn = (x1 - x0) * 0.40f; while (nw > maxn && nm.size() > 3) { nm.pop_back(); nw = g_layer.text(nm + "..", true, em, 0, 0, LayerColor{0, 0, 0, 0}, true); }
            if (nm.size() != (m.name + (m.host ? " *" : "")).size()) nm += "..";
            g_layer.text(nm, true, em, tx, by, m.me ? (dark ? LayerColor{150, 240, 160, a} : LayerColor{20, 110, 50, a}) : ink);
            // HUMAN / CPU mark, then the character and the reserves
            const char* mk = m.empty ? (m.cpu ? "CPU" : "") : m.cpu ? "CPU" : "";
            float rx = x1 - 6.f;
            for (int k = m.nres - 1; k >= 0; k--) {   // the tag-in reserve: the next members, small faces (the first one is the next to come)
                int ew = 0, eh = 0; const uint32_t* ep = dissidia_tagteam_face_px(dissidia_tagteam_char_code(m.res[k]), &ew, &eh);
                const float sw = fh * 1.9f; rx -= sw; if (ep && ew > 0) g_layer.image(ep, ew, eh, 0, 0, ew, std::min(eh, 26), rx, y + 1.f, sw, fh, a * (k == 0 ? 1.f : 0.75f)); rx -= 1.5f;
            }
            if (*mk) { const float w = g_layer.text(mk, true, 5.2f, 0, 0, LayerColor{0, 0, 0, 0}, true); rx -= w + 1.f; g_layer.text(mk, true, 5.2f, rx, by, LayerColor{dark ? 255.f : 200.f, dark ? 150.f : 60.f, dark ? 150.f : 60.f, a}); rx -= 3.f; }
            else if (!m.empty) { const float w = g_layer.text("HUMAN", true, 4.8f, 0, 0, LayerColor{0, 0, 0, 0}, true); rx -= w + 1.f; g_layer.text("HUMAN", true, 4.8f, rx, by, dim); rx -= 3.f; }
            if (m.ch >= 1 && tx + nw + 6.f < rx) { const std::string cn = dissidia_tagteam_char_name(m.ch); const float w = g_layer.text(cn, true, 5.6f, 0, 0, LayerColor{0, 0, 0, 0}, true); if (rx - w > tx + nw + 4.f) g_layer.text(cn, true, 5.6f, rx - w, by, dim); }
            y += rh;
        }
    }
}
bool g_lob_team_edit = false; int g_lob_team_seat = 0;   // the host edits the online Free-for-all's team layout (the TEAMS row, Cross)
// ---- LOCAL PLAYERS: the join screen of split screen (docs/split-screen.md). One card per player, placed like the parts of the window. Everybody
// uses their own controller: every device is read by itself here (psp_input_join_poll), whoever it belongs to otherwise.
struct JoinSeat { PspJoinDevice d; int team = 0; bool gone = false; int64_t lit = 0; };
struct JoinUi { bool open = false; std::vector<JoinSeat> s; std::string warn; int64_t warn_t = 0, closed = 0; } g_join;   // (s stays: opened again, the players are still in)
void join_open() { g_join.open = true; g_join.warn.clear(); psp_input_join_watch(true); std::fprintf(stderr, "[JOIN] opened, %zu players in\n", g_join.s.size()); }
void join_close(bool take) {
    g_join.open = false; g_join.closed = steady_ms(); psp_input_join_watch(false);
    if (!take) g_join.s.clear();
    std::vector<PspJoinDevice> who; std::string t;
    for (const JoinSeat& j : g_join.s) { who.push_back(j.d); t += j.team == g_join.s[0].team ? 'A' : 'B'; }   // (the game's own side is player 1's)
    psp_input_local_assign(who); dissidia_split_ui_set(static_cast<int>(std::max<size_t>(1, who.size())), t.c_str());
}
void join_screen(uint8_t* rdram, recomp_context* ctx) {
    std::vector<PspJoinDevice> dev = psp_input_join_poll(); std::vector<JoinSeat>& s = g_join.s; const int64_t now = steady_ms();
    const int mx = std::clamp(dissidia_split_ui_max(), 2, 4), side = dissidia_split_ui_side();
    const auto seat_of = [&](int id) { for (size_t i = 0; i < s.size(); i++) if (!s[i].gone && s[i].d.id == id) return static_cast<int>(i); return -1; };
    const auto say = [&](const std::string& t) { g_join.warn = t; g_join.warn_t = now; };
    if (!dev.empty()) {
        for (JoinSeat& j : s) {   // who is still connected; one that came back is known by its serial number, or by its make where that is the only one missing
            const auto here = std::find_if(dev.begin(), dev.end(), [&](const PspJoinDevice& d) { return d.id == j.d.id; });
            if (here != dev.end()) { j.gone = false; continue; }
            j.gone = true;
        }
        for (JoinSeat& j : s) if (j.gone) {
            int alike = 0; for (const JoinSeat& o : s) alike += o.gone && o.d.guid == j.d.guid;
            for (const PspJoinDevice& d : dev) if (seat_of(d.id) < 0 && d.guid == j.d.guid && (d.serial.empty() ? alike == 1 : d.serial == j.d.serial)) { j.d = d; j.gone = false; j.lit = now; break; }
        }
    }
    while (static_cast<int>(s.size()) > mx) s.pop_back();   // (the mode was changed: fewer fit)
    if (!s.empty() && s[0].team) for (JoinSeat& j : s) j.team ^= 1;   // player 1's team is A, as in the lobby (another one may be first now)
    bool done = false, back = false;
    for (const PspJoinDevice& d : dev) {
        if (!d.pressed) continue;
        const int k = seat_of(d.id);
        if (k < 0) {
            if (d.pressed & (BTN_CROSS | 8u)) {   // Cross or START: in, on a lost player's place first
                size_t p = 0; while (p < s.size() && !s[p].gone) p++;
                if (p == s.size() && static_cast<int>(s.size()) >= mx) { say(std::to_string(mx) + " players at most in this mode"); play_se(rdram, ctx, 2); continue; }
                if (p == s.size()) { int a = 0; for (const JoinSeat& j : s) a += j.team == 0; JoinSeat n; n.team = a > static_cast<int>(s.size()) - a ? 1 : 0; if (s.size() == 1) n.team = 1 - s[0].team; s.push_back(n); }
                s[p].d = d; s[p].gone = false; s[p].lit = now; g_join.warn.clear(); play_se(rdram, ctx, 1);
                std::fprintf(stderr, "[JOIN] player %zu: %s (id %d), team %d\n", p + 1, d.name.c_str(), d.id, s[p].team + 1);
            } else if ((d.pressed & BTN_CIRCLE) && s.empty()) back = true;
            continue;
        }
        JoinSeat& j = s[static_cast<size_t>(k)]; j.lit = now;
        if (d.pressed & BTN_CIRCLE) { std::fprintf(stderr, "[JOIN] player %d left\n", k + 1); s.erase(s.begin() + k); g_join.warn.clear(); play_se(rdram, ctx, 2); break; }   // (the places move up: the rest next time)
        if (side && k == 0 && (d.pressed & (BTN_LEFTK | BTN_RIGHT))) say("Player 1's team is always team A: the others change sides");
        else if (side && (d.pressed & (BTN_LEFTK | BTN_RIGHT))) { j.team ^= 1; g_join.warn.clear(); play_se(rdram, ctx, 1); }
        if (d.pressed & 8u) done = true;
    }
    int cnt[2] = {0, 0}, lost = 0; for (size_t i = 0; i < s.size(); i++) { cnt[s[i].team & 1]++; if (s[i].gone && !lost) lost = static_cast<int>(i) + 1; }
    std::string bad;
    if (s.size() < 2) bad = "Two players at least: the next one presses {cross}";
    else if (side && std::max(cnt[0], cnt[1]) > side) bad = std::string("Team ") + (cnt[0] > cnt[1] ? "A" : "B") + " has " + std::to_string(std::max(cnt[0], cnt[1])) + " players, " + std::to_string(side) + (side == 1 ? " fits" : " fit") + ": somebody changes with Left / Right";
    else if (lost) bad = "Player " + std::to_string(lost) + " has no controller: connect it, or press {cross} on another one";
    if (back) { play_se(rdram, ctx, 2); join_close(false); }
    else if (done) { if (bad.empty()) { play_se(rdram, ctx, 1); join_close(true); } else { say(bad); play_se(rdram, ctx, 2); } }
    // ---- the picture
    gs_background(); gs_title("LOCAL PLAYERS", side ? std::to_string(side) + " vs " + std::to_string(side) : "Free-for-all");
    const LayerColor ink{40, 42, 65, 1.f}, dim{120, 122, 150, 1.f}, white{255, 255, 255, 1.f}, red{190, 50, 40, 1.f};
    const auto wide = [&](const std::string& t, float em) { return g_layer.text(t, true, em, 0, 0, LayerColor{0, 0, 0, 0}, true); };
    for (int p = 0; p < 4; p++) {
        const float x0 = p % 2 ? 244.f : 24.f, x1 = x0 + 212.f, y0 = p < 2 ? 40.f : 130.f, y1 = y0 + 84.f; const bool in = p < static_cast<int>(s.size()), fits = p < mx;
        gs_card(x0, y0, x1, y1);
        const LayerColor col = !in ? LayerColor{160, 162, 184, 1.f} : side ? kTeamCol[s[static_cast<size_t>(p)].team & 1] : kSlotCol[p];
        g_layer.band(x0, y0, x0 + 34.f, y1, [&](float, float) { return col; });
        g_layer.text(kSlotName[p], true, 12.f, x0 + 17.f - wide(kSlotName[p], 12.f) / 2.f, y0 + 47.f, white);
        const float tx = x0 + 44.f, tw = x1 - tx - 8.f;
        if (!in) {
            const std::string t = dissidia::prompt_text(!fits ? "No place in this mode" : "Press {cross} to join");
            g_layer.text(t, true, fit_em(t, fits ? 8.f : 6.6f, tw), tx, y0 + 40.f, fits && p == static_cast<int>(s.size()) ? ink : dim);
            if (fits) { const std::string u = "Free: a CPU fighter"; g_layer.text(u, true, 5.6f, tx, y0 + 54.f, dim); }
            continue;
        }
        const JoinSeat& j = s[static_cast<size_t>(p)]; int same = 0, nth = 0; for (int q = 0; q < static_cast<int>(s.size()); q++) if (s[static_cast<size_t>(q)].d.name == j.d.name) { same++; if (q <= p) nth++; }
        const std::string nm = j.d.name + (same > 1 ? " (" + std::to_string(nth) + ")" : "");   // (two of a kind)
        if (now - j.lit < 350) g_layer.band(x0 + 34.f, y0 + 1.5f, x1 - 1.5f, y1 - 1.5f, [&](float, float) { return LayerColor{255, 226, 120, 0.45f}; });   // whose controller this is: the card answers a press
        g_layer.text(nm, true, fit_em(nm, 7.4f, tw), tx, y0 + 24.f, j.gone ? dim : ink);
        if (j.gone) { const std::string t = dissidia::prompt_text("Not connected: connect it, or press {cross} on another one"); g_layer.text("NO CONTROLLER", true, 7.4f, tx, y0 + 44.f, red); g_layer.text(t, true, fit_em(t, 5.6f, tw), tx, y0 + 58.f, red); continue; }
        if (side) {
            const std::string t = j.team ? "TEAM B" : "TEAM A"; const float w = wide(t, 8.f), bx0 = tx + 14.f, bx1 = bx0 + w + 20.f;
            dissidia::layer_round_box(g_layer, bx0, y0 + 38.f, bx1, y0 + 56.f, 5.f, col, col); g_layer.text(t, true, 8.f, bx0 + 10.f, y0 + 50.f, white);
            if (p) { gs_tri(tx + 5.f, y0 + 47.f, 4.f, false, ink); gs_tri(bx1 + 9.f, y0 + 47.f, 4.f, true, ink); }   // (player 1's stays)
        } else g_layer.text("Ready", true, 8.f, tx, y0 + 48.f, LayerColor{30, 130, 60, 1.f});
    }
    const std::string help = !g_join.warn.empty() && now - g_join.warn_t < 5000 ? g_join.warn : !bad.empty() ? bad : "Press {start} when everybody is in. Free places are CPU fighters.";
    gs_footer(s.empty() ? "Cross: join   Circle: back, one player" : side ? "{cross}: join   Left/Right: team   {circle}: leave   {start}: done" : "{cross}: join   {circle}: leave   {start}: done", help);
}
void lobby_dialog(uint8_t* rdram, recomp_context* ctx, uint32_t pressed, float a) {
    (void)a;
    if (g_join.open) { if (dissidia_tagteam_lobby_sp()) { join_screen(rdram, ctx); return; } join_close(true); }
    if (pressed && steady_ms() - g_join.closed < 300) pressed = 0;   // the press that closed the join screen is not the lobby's (it reads the devices ahead of the pad)
    uint8_t L[10] = {1, 2, 0, 5, 0, 0, 0, 0, 0, 1};
    const bool have = dissidia_tagteam_lobby_get(L);
    const bool host = dissidia_tagteam_lobby_editable(), sp = dissidia_tagteam_lobby_sp();
    int vis[kLobbyRows]; int rows = lobby_visible(L, vis);
    if (ENV_HOT("PSPRECOMP_TEST_LOBBYROWS")) lobby_rows_log(L, host, sp, vis, rows, true);
    if (g_lob_row >= rows) g_lob_row = rows - 1;
    if (g_lob_team_edit && (!host || sp || L[0] != 3)) g_lob_team_edit = false;
    if (g_lob_team_edit) {   // the seats: Up / Down pick one, Left / Right / Cross change its team, Circle is done (the layout is the host's: the beacon carries it to everybody)
        char nm0[16][32]; uint8_t ch0[16]; int8_t pa0[16]; bool ho0[16]; const int nseat = std::clamp(lobby_fighters(L, dissidia_tagteam_lobby_players(nm0, ch0, pa0, ho0)), 2, 6);
        if (g_lob_team_seat >= nseat) g_lob_team_seat = nseat - 1;
        if (pressed & BTN_UP) { g_lob_team_seat = (g_lob_team_seat + nseat - 1) % nseat; play_se(rdram, ctx, 1); }
        if (pressed & BTN_DOWN) { g_lob_team_seat = (g_lob_team_seat + 1) % nseat; play_se(rdram, ctx, 1); }
        if (pressed & (BTN_LEFTK | BTN_RIGHT | BTN_CROSS)) {
            dissidia_tagteam_lobby_team_step(g_lob_team_seat, nseat, (pressed & BTN_LEFTK) ? -1 : 1); play_se(rdram, ctx, 1);
        }
        if (pressed & (BTN_CIRCLE | BTN_OPEN)) { g_lob_team_edit = false; play_se(rdram, ctx, 1); }
        pressed = 0u;
    }
    if ((pressed & BTN_CIRCLE) && g_ffa_flow && sp && L[0] == 3 && !ENV_HOT("PSPRECOMP_TAGTEAM_FFA_OLDBACK")) {   // the Free-for-all flow: Circle goes back to the players screen, only Cross starts
        g_dlg_mode = 3; g_ffa_then_lobby = true; play_se(rdram, ctx, 1);
        std::fprintf(stderr, "[FFA] lobby: Circle, back to the players screen\n");
        return;
    }
    if ((pressed & BTN_CIRCLE) && g_lob_flow && sp && L[0] != 3 && !menuback_old()) {   // a step of the chain: back to Party Select (retail's setup screen gets one Circle once the hold is over)
        std::fprintf(stderr, "[TTLOBBY] lobby: Circle, back to Party Select\n");
        g_dlg_open = false; g_dlg_mode = 0; g_lob_flow = false; g_rearm = true; play_se(rdram, ctx, 1); if (dissidia_tagteam_inject_old()) g_inject_circle.store(6, std::memory_order_relaxed); else sp_back_direct(rdram, ctx);
        return;
    }
    if ((pressed & (BTN_CROSS | BTN_RIGHT)) && vis[g_lob_row] == 19) { join_open(); play_se(rdram, ctx, 1); return; }   // LOCAL PLAYERS: the join screen
    if (pressed & (BTN_CIRCLE | BTN_CROSS | BTN_OPEN)) {
        if ((pressed & BTN_CROSS) && vis[g_lob_row] == 11 && host) { g_lob_team_edit = true; g_lob_team_seat = 0; play_se(rdram, ctx, 1); return; }   // TEAMS: the seats' team letters
        if ((pressed & BTN_CROSS) && vis[g_lob_row] == 8) { g_dlg_mode = 3; g_ffa_then_lobby = true; g_ffa_slot = ffa_first_slot(); g_ffa_field = 1; play_se(rdram, ctx, 1); return; }   // PLAYERS: the Free-for-all setup
        std::fprintf(stderr, "[TTLOBBY] lobby closed by a press %04X (sp %d)\n", pressed, (int)sp);
        if (!sp && !ENV_HOT("PSPRECOMP_TAGTEAM_LOBBYSWALLOW_OFF")) { g_swallow_close = true; g_swallow_t = steady_ms(); }
        g_dlg_open = false; g_dlg_mode = 0; g_lob_flow = false; play_se(rdram, ctx, 1);
        if (g_ffa_flow && sp) { g_ffa_flow = false; g_ffa_autostart = true; g_cover_until = std::chrono::steady_clock::now() + std::chrono::seconds(8); }   // Free-for-all: the battle starts from here
        return;
    }
    if (pressed & BTN_UP) { g_lob_row = (g_lob_row + rows - 1) % rows; play_se(rdram, ctx, 1); }
    if (pressed & BTN_DOWN) { g_lob_row = (g_lob_row + 1) % rows; play_se(rdram, ctx, 1); }
    if (host && (pressed & (BTN_RIGHT | BTN_LEFTK))) { lobby_change(vis[g_lob_row], (pressed & BTN_RIGHT) ? 1 : -1, L); dissidia_tagteam_lobby_set(L); play_se(rdram, ctx, 1); rows = lobby_visible(L, vis); if (g_lob_row >= rows) g_lob_row = rows - 1; }
    gs_background();
    gs_title("BATTLE LOBBY", std::string(kLobbyModes[lobby_mode_index(L)].label));
    const float x0 = style_old() ? 16.f : 38.f, x1 = style_old() ? 262.f : 268.f, y0 = style_old() ? 46.f : 42.f, h = style_old() ? (rows > 8 ? 19.f : 22.f) : (rows > 8 ? 18.f : 20.f);
    // two groups, the battle's rules and the tag rules (rows 12 and up), with a gap and a line between them; the rows give the gap's height back
    int split = -1; for (int i = 1; i < rows; i++) if (vis[i] >= 12 && vis[i - 1] < 12) split = i;
    const float gap = split > 0 && !style_old() ? 6.f : 0.f, hh = std::min(h, (178.f - gap) / float(rows));
    for (int i = 0; i < rows; i++) {
        const int r = vis[i]; const float y = y0 + hh * float(i) + (i >= split && split > 0 ? gap : 0.f);
        if (gap > 0.f && i == split) g_layer.line(x0 + 10.f, x1 - 10.f, y - gap / 2.f - 0.2f, 0.7f, LayerColor{120, 124, 188, 0.7f});
        gs_row(x0, x1, y, hh - 1.f, i == g_lob_row, kLobbyRowName[r], lobby_value(r, L), host && r != 8 && r != 11 && r != 19, 7.2f);
    }
    const int cur = vis[g_lob_row];
    const std::string help = [&]() -> std::string {
        static const char* const kRowHelp[] = {"", "The stage of the battle. Random picks one when it starts.", "The rules of the match (None, Official, or a centred rule set).", "The judgment setting of the match (None, Cosmos, Chaos, Double, Random).", "How the EX Burst behaves in this battle.", "How the Assist gauge behaves in this battle.", "On: empty places are filled with CPU fighters.", "Strength of the CPU fill fighters.", "", "", ""};
        std::string h = cur == 20 ? std::string("Side by side: player 1 left, player 2 right. Top / Bottom: player 1 above, player 2 below") : cur == 19 ? (join_lost() ? "Player " + std::to_string(join_lost()) + " has no controller: connect it, or press {cross} here to choose again" : std::string("Friends on this PC, in a split window. {cross}: everybody joins with their own controller or the keyboard")) : cur == 0 ? kLobbyModes[lobby_mode_index(L)].help : cur == 12 ? std::string("Fighters on the stage at once; the other seats wait and come in when a teammate falls") : cur == 18 ? std::string("On: every player sees the full intro with the banters. Off: the short intro for everyone") : cur == 8 ? "{cross}: choose the players of the free-for-all" : cur == 11 ? (host ? "{cross}: group the fighters into teams (A-D); everybody in the room sees it" : "The host groups the fighters into teams") : cur == 9 ? "Left/Right: every CPU (fill, partners, enemies, free-for-all) gets this strength" : cur == 10 ? "Chasers only: the slow motion of a Chase affects only the two fighters in it. Everyone: retail, the whole battle slows (the host decides online)" 
                      : cur == 5 && sp ? "Off: nobody can call an assist, players and CPUs alike" : cur == 13 && dissidia_split_local_players() > 1 ? "On a KO: a second fighter comes in when one falls. Off: one fighter each, no tag-in" : cur == 13 && lobby_tag_choice(L) ? "Menu + KO: hold Select in the fight. KO only: when a fighter falls. Off: one fighter each, no tag-in" : cur == 13 ? "Menu + KO: hold Select in the fight and pick who comes in. KO only: the next one comes in when a fighter falls" : cur == 14 ? "How long a team waits between two tag-ins" : cur == 15 ? "What a tag-in from the menu costs" : cur == 16 ? "Neutral only: no tag-in while attacking or being hit" : cur == 17 ? "How many fighters are brought into the battle. From 3 up a team shares that number"
                      : (cur >= 6 ? "Empty places are filled with CPU fighters of this strength" : "");
        if (h.empty() && cur >= 1 && cur <= 7) h = kRowHelp[cur];
        return dissidia::prompt_text(h);
    }();
    if (style_old() && !help.empty()) g_layer.text(help, true, 5.6f, x0 + 6.f, y0 + h * float(rows) + 12.f, LayerColor{60, 62, 120, 1.f});
    // the right card: your party (single player) / the room's players
    const float cx0 = 280.f, cx1 = 466.f;
    gs_card(cx0, style_old() ? 46.f : 42.f, cx1, style_old() ? 238.f : 216.f);
    if (sp) {
        const int per = L[0] == 1 ? L[1] : 1;
        card_head(cx0, cx1);
        const int spre = L[0] == 3 ? dissidia_tagteam_lobby_preset() : 0;
        g_layer.text(spre ? "TEAMS" : L[0] == 3 ? (dissidia_tagteam_lobby_teamplay() ? "CUSTOM" : "FREE-FOR-ALL") : "YOUR PARTY", true, 7.4f, cx0 + 10.f, 62.f, LayerColor{40, 50, 140, 1.f});
        g_layer.text(std::string("Fighters on stage  ") + (spre ? std::to_string(2 * spre) : L[0] == 3 ? "up to " + std::to_string(spshared_on() && dissidia_tagteam_lobby_sp() && dissidia_tagteam_ffasolo_on() ? (dissidia_tagteam_lobby_stagecap() ? dissidia_tagteam_lobby_stagecap() : 6) : 4) : std::to_string(2 * per)), true, 6.2f, cx0 + 10.f, 74.f, LayerColor{40, 120, 60, 1.f});
        if (L[0] == 3 && spshared_on()) sps_card(cx0, cx1);
        else if (L[0] == 3) {   // the free-for-all's players
            uint8_t p1[2]; dissidia_tagteam_ffa_p1_get(p1);
            for (int p = 0; p < 4; p++) {
                uint8_t sl[4] = {1, 0, 0, 5}; if (p) dissidia_tagteam_ffa_get(p - 1, sl);
                const float ry = 92.f + 18.f * float(p);
                g_layer.text(kSlotName[p], true, 7.f, cx0 + 10.f, ry, kSlotCol[p]);
                if (sl[0] && ffa_team_custom()) { const int t = g_ffa_team_ui[p] & 3; g_layer.band(cx0 + 30.f, ry - 7.f, cx0 + 41.f, ry + 2.f, [&](float, float) { return kTeamCol[t]; }); g_layer.text(std::string(1, kTeamLetter[t]), true, 6.4f, cx0 + 33.f, ry, LayerColor{255, 255, 255, 1.f}); }
                const std::string c = p == 0 ? slot_char_text(p1[0], false) + (p1[1] == 255 ? "" : " + " + slot_char_text(p1[1], true)) : sl[0] ? slot_char_text(sl[1], false) + (p < dissidia_split_local_players() ? std::string() : std::string(" (") + kStrName[std::clamp<int>(sl[3], 1, 9) - 1] + ")") : std::string("Off");
                const float cw = g_layer.text(c, true, 5.6f, 0, 0, LayerColor{0, 0, 0, 0}, true);
                g_layer.text(c, true, 5.6f, cx1 - 10.f - std::min(cw, 150.f), ry, LayerColor{40, 42, 65, 1.f});
            }
        } else
        {
        const uint8_t cm = dissidia_tagteam_sp_cpu_mask();
        for (int i = 0; i < g_sp_rows_n && i < 5; i++) {
            const float ry = 92.f + 16.f * float(i);
            const int lp = dissidia_split_local_players() > 1 ? dissidia_split_row_player(i) : -1; const bool cpu = ((cm >> i) & 1) && lp < 0;
            g_layer.text(cpu ? std::string("CPU") : lp >= 0 ? "P" + std::to_string(lp + 1) : std::string("You"), true, 6.4f, cx0 + 10.f, ry, cpu ? LayerColor{200, 60, 60, 1.f} : LayerColor{40, 90, 220, 1.f});
            const std::string c = dissidia_tagteam_char_name(g_sp_rows_c[i]);
            const float cw = g_layer.text(c, true, 6.4f, 0, 0, LayerColor{0, 0, 0, 0}, true);
            g_layer.text(c, true, 6.4f, cx1 - 10.f - cw, ry, LayerColor{40, 42, 65, 1.f});
        }
        }
        std::string note = L[0] == 3 && spshared_on() ? "The fighters of the players screen" : L[0] == 3 ? (dissidia_split_local_players() > 1 ? "Everybody's characters: PLAYERS" : "You + the CPU players of the player setup") : L[0] == 1 ? dissidia::prompt_text("CPU rows ({l} on the setup screen) are your partners") : "One fighter each; party members tag in on a KO";
        if (L[0] == 3 && ffa_team_custom()) {   // who fights whom
            note.clear(); for (int t = 0; t < 4; t++) { std::string m; for (int p = 0; p < 4; p++) { uint8_t sl[4] = {1, 0, 0, 5}; if (p) dissidia_tagteam_ffa_get(p - 1, sl); if (sl[0] && (g_ffa_team_ui[p] & 3) == t) m += std::string(m.empty() ? "" : "+") + kSlotName[p]; }
                if (!m.empty()) note += std::string(note.empty() ? "" : " vs ") + kTeamLetter[t] + ": " + m; }
        }
        g_layer.text(note, true, 5.2f, cx0 + 10.f, style_old() ? 214.f : 202.f, LayerColor{70, 72, 130, 1.f});
        if (L[2] && !(L[0] == 3 && ffa_fill_hidden())) g_layer.text("CPU fill on: empty places get a CPU fighter", true, 5.2f, cx0 + 10.f, style_old() ? 226.f : 211.f, LayerColor{170, 100, 20, 1.f});
    } else {
        char names[16][32] = {}; uint8_t chars[16] = {}; int8_t parties[16] = {}; bool hosts[16] = {};
        const int np = dissidia_tagteam_lobby_players(names, chars, parties, hosts);
        const int need = lobby_needed(L);
        card_head(cx0, cx1);
        g_layer.text("PLAYERS  " + std::to_string(np), true, 7.4f, cx0 + 10.f, 62.f, LayerColor{40, 50, 140, 1.f});
        g_layer.text("On stage  " + (dissidia_tagteam_lobby_stagecap() && dissidia_tagteam_lobby_stagecap() < lobby_fighters(L, np) && !ENV_HOT("PSPRECOMP_TAGTEAM_TEAMSPANEL_OLD") ? std::to_string(dissidia_tagteam_lobby_stagecap()) + " of " : lobby_fighters(L, np) > 6 && !ffaqueue_old() ? std::string("6 of ") : std::string()) + std::to_string(lobby_fighters(L, np)), true, 6.2f, cx0 + 104.f, 62.f, np >= need ? LayerColor{40, 120, 60, 1.f} : LayerColor{190, 100, 20, 1.f});
        tv_draw(L, cx0, 68.f, cx1, style_old() ? 224.f : 202.f, false, 1.f, g_lob_team_edit ? g_lob_team_seat : -1);
        if (np < need && L[0] != 3) g_layer.text("Waiting for " + std::to_string(need - np) + " more player(s)", true, 5.6f, cx0 + 10.f, style_old() ? 226.f : 211.f, LayerColor{190, 100, 20, 1.f});
        else if (L[0] == 3) { const int nsx = std::clamp(lobby_fighters(L, np), 2, 6); bool seen[6] = {}; int k = 0, nd = 0; for (int i = 0; i < nsx; i++) { const int t = std::clamp(dissidia_tagteam_lobby_team_of(i), 0, 5); if (t != i) nd++; if (!seen[t]) { seen[t] = true; k++; } }
                              if (nd && k < 2) g_layer.text("Needs two teams: the default is used", true, 5.6f, cx0 + 10.f, 211.f, LayerColor{190, 50, 40, 1.f}); }
    }
    if (g_lob_team_edit) { gs_footer("Up/Down: fighter   Left/Right: team   Circle: done"); (void)have; return; }
    gs_footer(g_ffa_flow && sp && L[0] == 3 ? "Up/Down: row   Left/Right: change   Cross: start   Circle: back" : host ? (g_lob_flow && sp && L[0] != 3 && !menuback_old() ? "Up/Down: row   Left/Right: change   Cross: done   Circle: back" : "Up/Down: row   Left/Right: change   Circle: done") : "Circle: close", style_old() ? std::string() : (help.empty() ? std::string(host ? "Change the selected row with Left / Right." : "The host sets these.") : help));
    (void)have;
}

// The Tournament column's place on the setup screen: the battle lobby's settings and the players (read-only; Select opens the lobby).
void lobby_panel(const uint8_t* L, float a) {
    const float x0 = 172.f, x1 = 478.f, y0 = 30.f, y1 = 220.f, xm = 330.f;
    // the retail name bars, character banner, "?" box and Party A / B labels: covered in the screen's own pale blue
    g_layer.band(0.f, 26.f, 480.f, 112.f, [&](float, float y) { const float t = (y - 26.f) / 86.f; return LayerColor{226 - 10 * t, 232 - 10 * t, 253 - 5 * t, a}; });
    g_layer.text("YOUR PARTY", true, 6.6f, 12.f, 108.f, LayerColor{40, 46, 100, a});
    g_layer.band(x0, y0, x1, y1, [&](float x, float y) {
        const float edge = std::min({x - x0, x1 - x, y - y0, y1 - y, 2.f}) / 2.f;
        const float t = (y - y0) / (y1 - y0);
        return LayerColor{40 + 16 * (1 - t), 44 + 16 * (1 - t), 96 + 36 * (1 - t), 1.0f * a * std::max(0.f, edge)};
    });
    const char* title = "BATTLE LOBBY";
    const float tw = g_layer.text(title, true, 8.4f, 0, 0, LayerColor{0, 0, 0, 0}, true);
    g_layer.text(title, true, 8.4f, x0 + 8.f, y0 + 16.f, LayerColor{255, 255, 255, a}); (void)tw;
    {   // the mode and the rules in two short lines, the rest of the panel shows who is on which side (tv_draw)
        const std::string mode = kLobbyModes[lobby_mode_index(L)].label;
        const float mw = g_layer.text(mode, true, 6.8f, 0, 0, LayerColor{0, 0, 0, 0}, true); g_layer.text(mode, true, 6.8f, x1 - 10.f - mw, y0 + 16.f, LayerColor{255, 236, 190, a});
        const std::string l1 = std::string(kStages[std::min<int>(L[4], 34)]) + "  /  " + kRules[std::min<int>(L[5], 5)] + "  /  " + kJudge[std::min<int>(L[6], 4)];
        const std::string l2 = std::string("Assist ") + (L[8] ? "Normal" : "Partner") + ((dissidia_tagteam_lobby_sp() || ENV_HOT("PSPRECOMP_TAGTEAM_LOBBYCPUROWS_OLD")) && !(L[0] == 3 && ffa_fill_hidden()) ? std::string("  /  CPU fill ") + (L[2] ? "on" : "off") : std::string()) + dissidia::prompt_text("  /  {select}: Battle Lobby");
        g_layer.text(l1, true, 5.8f, x0 + 8.f, y0 + 30.f, LayerColor{200, 210, 250, a}); g_layer.text(l2, true, 5.4f, x0 + 8.f, y0 + 40.f, LayerColor{150, 164, 225, a});
        g_layer.band(x0 + 6.f, y0 + 44.f, x1 - 6.f, y0 + 44.8f, [&](float, float) { return LayerColor{150, 160, 230, 0.6f * a}; });
        char names[16][32] = {}; uint8_t chars[16] = {}; int8_t parties[16] = {}; bool hosts[16] = {};
        const int np = dissidia_tagteam_lobby_players(names, chars, parties, hosts);
        tv_draw(L, x0 + 2.f, y0 + 47.f, x1 - 2.f, y1 - 3.f, true, a, -1);
        (void)np;
    }
}

void draw(uint8_t* rdram, recomp_context* ctx, uint32_t screen) {
    const auto now = std::chrono::steady_clock::now();
    const float dt = std::min(0.1f, std::chrono::duration<float>(now - g_last).count());
    g_last = now;
    g_appear = dt >= 0.1f ? 0.f : std::min(1.f, g_appear + dt / 0.25f);
    const float a = g_appear;
    uint8_t regs[5] = {};
    const int n = dissidia_tagteam_local_regs(regs);
    uint32_t b = g_raw_pad.load(std::memory_order_relaxed);
    const uint32_t pressed = dir_repeat(b, b & ~g_prev_buttons, g_dlg_open && g_dlg_mode >= 1 && g_dlg_mode <= 4);
    g_prev_buttons = b;
    // Square on a registered row from the second on: CPU <-> the player's own.
    const bool left = r32(screen + SCR_COLUMN) == 0u;
    const int row = static_cast<int>(r32(screen + SCR_ROW));
    const uint8_t own = dissidia_tagteam_local_own_mask();
    int first = -1; for (int i = 0; i < 5 && first < 0; i++) if ((own >> i) & 1) first = i;
    const bool switchable = left && row >= 0 && row < n && row < 5 && ((own >> row) & 1) && (row != first || dissidia_tagteam_cpu_party_on());   // the player's own rows after his first (the first too: a CPU first row makes him the keeper of a CPU party)
    const bool cpu_row = switchable && ((dissidia_tagteam_local_cpu_mask() >> row) & 1) && row != first;   // (the settings of a keeper's first row are not in the beacon bytes: default strength 5 / Auto / Random)
    if (g_dlg_open && !g_dlg_bp && g_dlg_mode == 0 && !cpu_row) g_dlg_open = false;   // the row went away / is a player again
    const bool free_row = left && n >= 1 && n < 5 && row == n && !g_dlg_open;   // the cursor is on the next free row: L = Add CPU
    if (free_row && (pressed & BTN_L)) { dissidia_tagteam_add_cpu_request(true); if (dissidia_tagteam_inject_old()) { g_inj_why = "Add CPU: Cross for the setup screen (INJECT_OLD)"; g_inject_cross.store(3, std::memory_order_relaxed); play_se(rdram, ctx, 1); } else g_add_cpu_direct.store(true, std::memory_order_relaxed); }   // the screen's own Cross step is called (add_cpu_direct), no press
    bool opened_now = false;
    // The host's CPU party (docs "Proper PvE"): when every human chose one party the other is a CPU party. Its rows are
    // the order column's (1st..5th): L adds one (picker), Select opens a row's STRENGTH / LEVEL / TYPE, Square removes
    // it. Everyone sees the rows (plates at the right edge); only the host edits.
    const int bpp = dissidia_tagteam_bp_party();
    const bool bp_host = bpp >= 0 && dissidia_tagteam_is_host();
    const int bpn = bpp >= 0 ? dissidia_tagteam_bp_count() : 0;
    const bool ord = bpp >= 0 && r32(screen + SCR_COLUMN) == 1u && row >= 0 && row < 5;
    if (g_dlg_open && (g_dlg_bp || g_dlg_mode == 1) && !(bp_host && ord)) { g_dlg_open = false; g_dlg_bp = false; g_dlg_mode = 0; }
    if (bp_host && ord && !g_dlg_open) {
        if ((pressed & BTN_L) && bpn < 5) { g_pick_n = dissidia_tagteam_bp_pick_list(g_pick_list); g_pick_sel = 0; g_dlg_mode = 1; g_dlg_bp = false; g_dlg_open = true; opened_now = true; play_se(rdram, ctx, 1); }
        else if ((pressed & BTN_SQUARE) && row < bpn) { dissidia_tagteam_bp_remove(row); play_se(rdram, ctx, 1); }
        else if ((pressed & BTN_OPEN) && row < bpn) { opened_now = true; g_dlg_mode = 0; g_dlg_bp = true; g_dlg_sp = false; g_dlg_row = row; g_dlg_field = 0; g_dlg_hold = 0.f; uint8_t cf[3] = {5, 0, 0}; dissidia_tagteam_bp_row(row, cf); std::memcpy(g_dlg_cfg, cf, 3); g_dlg_open = true; play_se(rdram, ctx, 1); }
    }
    // The battle lobby's mode needs this many players: Enter Battle waits until they are all in the room.
    int lob_short = 0;
    if (bpp < 0) {
        uint8_t L[10] = {1, 2, 0, 5, 0, 0, 0, 0, 0, 1};
        if (dissidia_tagteam_lobby_get(L) && L[0] != 3) {   // free-for-all starts with whoever is in the room
            char nm[16][32] = {}; uint8_t ch[16] = {}; int8_t pa[16] = {}; bool ho[16] = {};
            lob_short = std::max(0, lobby_needed(L) - dissidia_tagteam_lobby_players(nm, ch, pa, ho));
        }
    }
    const bool enter_blocked = (bpp >= 0 && dissidia_tagteam_bp_enter_blocked()) || lob_short > 0;
    {
        uint8_t L[10];
        const bool lob = bpp < 0 && dissidia_tagteam_lobby_get(L) && !ENV_HOT("PSPRECOMP_TAGTEAM_TOURNAMENT");
        const uint32_t col = r32(screen + SCR_COLUMN);
        g_col_fix.store(!lob ? 0 : col == 0u ? 1 : (col == 1u && row >= 0 && row < 5) ? 2 : 0, std::memory_order_relaxed);
    }
    g_enter_block.store(enter_blocked ? (r32(screen + SCR_COLUMN) == 1u && row == 5 ? 2 : 1) : 0, std::memory_order_relaxed); g_enter_stamp.store(g_pad_polls.load(std::memory_order_relaxed), std::memory_order_relaxed);
    if (!g_dlg_open && left && !cpu_row && (pressed & BTN_OPEN)) { opened_now = true; g_lob_sp = false; g_dlg_mode = 2; g_dlg_bp = false; g_dlg_sp = false; g_dlg_open = true; play_se(rdram, ctx, 1); }   // the battle lobby
    if (bpp < 0 && !ffao_active() && !ENV_HOT("PSPRECOMP_TAGTEAM_TEAMROUND_OFF") && !ENV_HOT("PSPRECOMP_TAGTEAM_TOURNAMENT")) {   // the online 2v2 / 3v3 battle lobby is a step of the flow, not a Select press: the host's lobby opens by itself when the setup screen shows, and every machine writes the host's stage / rules / judgement into the screen's round blocks (retail's Group Battle never did: "round 1 record not at ..., not written")
        uint8_t Lb[10]; const bool lob2 = dissidia_tagteam_lobby_get(Lb) && Lb[0] != 3;
        static int64_t last_vis = 0; static bool auto_done = false; const int64_t nowv = steady_ms(); if (nowv - last_vis > 120000) auto_done = false; last_vis = nowv;   // (once per room visit: the screen is away while the players pick)
        // Also once per ROOM: the 120 s rule alone misses a room made again soon after leaving one. A new room is a new
        // matching; a rematch stays in its room.
        static int room_serial = -1; static const bool room_old = ENV_HOT("PSPRECOMP_TAGTEAM_INLINELOBBY_ROOM_OLD") != nullptr;
        if (const int rs = psp_adhoc_matching_serial(); rs != room_serial) { if (room_serial >= 0 && !room_old && auto_done) { auto_done = false; std::fprintf(stderr, "[ONLINEMS] team lobby: a new room: its Battle Lobby opens by itself again\n"); } room_serial = rs; }
        if (lob2) dissidia_tagteam_sp_write_round_online1(screen);
        if (lob2 && !auto_done && !g_dlg_open && !ENV_HOT("PSPRECOMP_TAGTEAM_INLINELOBBY_OFF") && dissidia_tagteam_lobby_editable() && row >= 0 && r32(screen + SCR_COLUMN) <= 1u) { auto_done = true; opened_now = true; g_lob_sp = false; g_dlg_mode = 2; g_dlg_bp = false; g_dlg_sp = false; g_dlg_open = true; g_lob_row = 0; play_se(rdram, ctx, 1); std::fprintf(stderr, "[ONLINEMS] team lobby: the host's Battle Lobby opens by itself (inline step)\n"); }
    }
    if (!g_dlg_open && cpu_row && (pressed & BTN_OPEN)) { opened_now = true; g_dlg_sp = false; g_dlg_bp = false; g_dlg_mode = 0; g_dlg_row = row; g_dlg_field = 0; g_dlg_hold = 0.f; dissidia_tagteam_get_cpu_cfg(row, g_dlg_cfg); g_dlg_open = true; play_se(rdram, ctx, 1); }
    if (!g_dlg_open && switchable && (pressed & BTN_SQUARE)) { dissidia_tagteam_toggle_cpu_row(row); play_se(rdram, ctx, 1); }
    const uint8_t mask = dissidia_tagteam_local_cpu_mask();
    g_layer.begin(std::max(2, psp_sddialog::output_scale()));
    if (propermenu_cover()) {   // our flow owns the screen: our background, never the retail list
        // the Battle Lobby draws its own title, and a title that changes restarts the screen's entry animation
        // (la_title), so "TEAMS" then "BATTLE LOBBY" in one frame kept every row at opacity 0.
        static const bool title_old = ENV_HOT("PSPRECOMP_TAGTEAM_LOBBYTITLE_OLD") != nullptr;
        gs_background(); if (title_old || !(g_dlg_open && g_dlg_mode == 2)) gs_title(title3_old() ? (dissidia_tagteam_lobby_teamplay() ? "CUSTOM" : "FREE-FOR-ALL") : mode3_title(), g_dlg_open ? "Battle Lobby" : "Please wait...");
        { static bool po = false; static int pm = -1; const bool o2 = g_dlg_open.load(); if (o2 != po || (o2 && g_dlg_mode != pm)) { po = o2; pm = g_dlg_mode; std::fprintf(stderr, "[TTLOBBY] setup screen dialog %s (mode %d, column %u row %d, pressed %04X)\n", o2 ? "open" : "closed", g_dlg_mode, r32(screen + SCR_COLUMN), row, pressed); } }
        if (g_dlg_open) { if (g_dlg_mode == 1) picker(rdram, ctx, opened_now ? 0u : pressed, a); else if (g_dlg_mode == 2) lobby_dialog(rdram, ctx, opened_now ? 0u : pressed, a); else dialog(rdram, ctx, opened_now ? 0u : pressed, dt, a); }
        { static int64_t lg = 0; const int64_t nw = steady_ms(); if (nw - lg > 500) { lg = nw; std::fprintf(stderr, "[PROPERMENU] the retail setup screen is covered by ours (%s)\n", g_dlg_open ? "the Battle Lobby" : "between our screens"); } }
        ge_draw_set_game_layer_ttl(1000); g_layer.tag(g_dlg_open ? dlg_tag() : "ffao_cover"); g_layer.publish(); prop_mark(true, 1000); return;
    }
    for (int i = 0; i < n && i < 5; i++) if ((mask >> i) & 1) {   // the CPU rows (the first too, a CPU party's keeper)
        const float y = kRowY0 + kRowPitch * float(i);
        tag(139.f, y + 5.f, 160.f, y + 14.f, "CPU", a);   // after the job name (the left column's hand covers x 45..80 of the row)
    }
    const int dside = dissidia_tagteam_defect_side();   // this player keeps a CPU party: his player rows fight for the other party
    if (dside >= 0) {
        for (int i = 0; i < n && i < 5; i++) if (((own >> i) & 1) && !((mask >> i) & 1)) { const float y = kRowY0 + kRowPitch * float(i); tag(121.f, y + 5.f, 160.f, y + 14.f, dside == 0 ? "-> Party A" : "-> Party B", a); }
        const std::string note = std::string("You keep the CPU party: CPU rows fight for Party ") + (dside == 0 ? "B" : "A") + ", Player rows for Party " + (dside == 0 ? "A" : "B");
        const float em = 5.6f, w = g_layer.text(note, true, em, 0, 0, LayerColor{0, 0, 0, 0}, true);
        g_layer.text(note, true, em, 240.f - w / 2.f, 266.f, LayerColor{60, 60, 110, a});
    }
    // CPU rows' settings, read-only: this player's party on the left column (the player's own rows and the party mates' rows), the other party's on the right edge
    const int me_party = dissidia_tagteam_local_party();
    if (me_party == 0 || me_party == 1) for (int col = 0; col < 2; col++) for (int i = 0; i < 5; i++) {
        uint8_t c[3]; bool cpu = false;
        if (col == 0 && i < n && ((mask >> i) & 1)) { dissidia_tagteam_get_cpu_cfg(i, c); cpu = true; }   // (own rows: live, before the beacon round trip)
        else cpu = dissidia_tagteam_menu_cpu_row(col == 0 ? me_party : 1 - me_party, i, c) != 0;
        if (!cpu) continue;
        const float y = kRowY0 + kRowPitch * float(i);
        if (col == 0 && !((i < n) && ((mask >> i) & 1))) tag(139.f, y + 5.f, 160.f, y + 14.f, "CPU", a);   // a party mate's CPU row also gets the plate
        const std::string t = col == 0 ? cfg_text(c) : "CPU " + cfg_text(c);
        const float em = 4.6f, w = g_layer.text(t, true, em, 0, 0, LayerColor{0, 0, 0, 0}, true);
        const float x0 = col == 0 ? kColX0 + 1.f : 478.f - w - 5.f;
        tag(x0, y + 9.f, x0 + w + 5.f, y + 16.f, "", a);
        g_layer.text(t, true, em, x0 + 2.5f, y + 14.4f, LayerColor{255, 255, 255, a});
    }
    if (n >= 1 && n < 5) {   // the next free row: it adds a character (yours; Square makes it a CPU)
        const float y = kRowY0 + kRowPitch * float(n);
        hint_line("Add a character   ({l}: Add CPU)", 7.0f, (kColX0 + kColX1) / 2.f + 12.f, y + 12.6f, kColX1 - kColX0 - 28.f, LayerColor{92, 88, 128, 0.85f * a});
    }
    // The button bar, right to left from the screen's own R hint: Square (on a switchable row), then the host's choice.
    float right = 318.f;
    if (bpp >= 0) {   // the CPU party's hints
        const std::string pname = std::string("Party ") + (bpp == 0 ? "A" : "B");
        if (bp_host && ord && !g_dlg_open) {
            if (row < bpn) { right = bar_text(right, "{select}: CPU Settings", a) - 8.f; right = bar_text(right, "Remove", a); right = key(right - 3.f, PSP_BTN_SQUARE, a) - 8.f; }
            else if (bpn < 5) { right = bar_text(right, "Add CPU opponent", a); right = key(right - 3.f, PSP_BTN_L, a) - 8.f; }
        }
        std::string note = pname + " is a CPU party (" + std::to_string(bpn) + (bpn == 1 ? " opponent" : " opponents") + ")";
        if (bp_host) note += bpn < 5 ? ":  move to the 1st-5th rows, {l} adds an opponent" : "";
        else note += ": the host sets it up";
        if (enter_blocked) note = bp_host ? "Add at least one CPU opponent (cursor on a 1st-5th row, {l}) before Enter Battle" : "Waiting for the host to add the CPU opponents";
        hint_line(note, 5.6f, 240.f, 266.f, kScrW - 8.f, enter_blocked ? LayerColor{150, 40, 40, a} : LayerColor{60, 60, 110, a});
    }
    if (cpu_row && !g_dlg_open) right = bar_text(right, "{select}: CPU Settings", a) - 8.f;
    if (switchable) {
        right = bar_text(right, (mask >> row) & 1 ? "Player" : "CPU", a);
        right = key(right - 3.f, PSP_BTN_SQUARE, a) - 8.f;
    }
    // The battle lobby (Select on one of the player's own rows): its hint in the button bar, the host's settings on one line at the bottom.
    {
        uint8_t L[10] = {1, 2, 0, 5, 0, 0, 0, 0, 0, 1};
        const bool have = dissidia_tagteam_lobby_get(L);
        if (left && !cpu_row && !g_dlg_open) right = bar_text(right, "{select}: Battle Lobby", a) - 8.f;
        if (have && bpp < 0 && !ENV_HOT("PSPRECOMP_TAGTEAM_TOURNAMENT")) lobby_panel(L, a);
        if (have && bpp < 0 && !g_dlg_open && lob_short > 0) {
            const std::string s = lob_short > 0 ? "Waiting for " + std::to_string(lob_short) + " more player(s) for " + kLobbyModes[lobby_mode_index(L)].label + "  ({select}: Battle Lobby to change the mode)" : lobby_summary(L);
            hint_line(s, 5.6f, 240.f, 266.f, kScrW - 8.f, lob_short > 0 ? LayerColor{150, 40, 40, a} : LayerColor{60, 60, 110, a});
        }
    }
    { static bool po = false; static int pm = -1; const bool o2 = g_dlg_open.load(); if (o2 != po || (o2 && g_dlg_mode != pm)) { po = o2; pm = g_dlg_mode;
        std::fprintf(stderr, "[TTLOBBY] setup screen dialog %s (mode %d, column %u row %d, pressed %04X)\n", o2 ? "open" : "closed", g_dlg_mode, r32(screen + SCR_COLUMN), row, pressed); } }
    if (g_dlg_open) { if (g_dlg_mode == 1) picker(rdram, ctx, opened_now ? 0u : pressed, a); else if (g_dlg_mode == 2) lobby_dialog(rdram, ctx, opened_now ? 0u : pressed, a); else dialog(rdram, ctx, opened_now ? 0u : pressed, dt, a); }
    g_layer.tag(g_dlg_open ? dlg_tag() : "partysel"); g_layer.publish(); if (ffao_active()) prop_mark(false, 0);   // (a dialog over the retail list: it covers nothing)
}


int g_ps_ca = 0, g_ps_cb = 0; int64_t g_ps_seen_ms = 0;   // Party Select's member counts of Party A / B (ready_hook), and when
// The online Free-for-all has no sides and shows nothing of Party Select, though retail needs both parties non-empty:
// each member's party is its seat parity (host first, the others by MAC, the same on every machine). No pad is touched.
//
// The players screen (ffao_*, below) is on top from that moment; the countdown only leads to the setup screen under it.
int64_t g_ffao_ps_ms = 0; float g_ffao_t0 = 0.f, g_ffao_t = 0.f; bool onlineflow_old();
void ps_screen_hook(uint8_t* rdram, recomp_context* ctx) {
    static FuncPtr o = ovl_menu_lookup(0x08A7D500u);
    const uint32_t sc = static_cast<uint32_t>(ctx->r[4]);
    if (r32(OVL_BASE) == 2 && !onlineflow_old() && ffao_active() && okp(sc)) {
        { const int64_t nw0 = steady_ms(); if (nw0 - g_ffao_ps_ms > 2000) { g_ffao_t0 = 0.f; } g_ffao_ps_ms = nw0; }
        { const uint32_t tw = r32(sc + 0x224u); float tf; std::memcpy(&tf, &tw, 4); if (tf > 0.f && tf < 5000.f) { g_ffao_t = tf; g_ffao_t0 = std::max(g_ffao_t0, tf); } }   // the screen's countdown (a float, counts down); read only
        const uint32_t blk = r32(0x089D7F3Cu); const uint32_t party = okp(blk) ? r32(blk + 0x18u) : 0xFFFFFFFFu; const bool seated = party <= 1u;
        static int64_t last = 0; const int64_t nw = steady_ms(); int total = 0; const int seat = dissidia_tagteam_ffa_seat(&total);
        // Our seats (beacons) can be more than the game's room members, whose joins alone it places; a join restarts
        // its 10 s countdown, so posting on while the room table (DAT_09B6DF08, menu-multilobby.md 5.2: 10 x 0x1C
        // entries, id at +0x1A; +0x118 two party lists {5 ids, count}; +0x140 watcher count) has every member placed
        // kept the countdown from ever ending.
        { static uint32_t lc = 0xFFFFFFFFu, la = 0xFFFFFFFFu; static bool cd = false; const uint32_t c = r32(0x09B6EEF0u), ar = r32(0x09B6EEF4u);
          if (c != lc || ar != la) { lc = c; la = ar; std::string tb; char t[16];
              for (uint32_t i = 0; i < 10; i++) { int16_t id; std::memcpy(&id, g_ram + psp_off((0x09B6DF08u + i * 0x1Cu + 0x1Au)), 2); std::snprintf(t, sizeof t, " %d", id); tb += t; }
              tb += " | parties"; for (uint32_t k = 0; k < 12; k++) { int16_t v; std::memcpy(&v, g_ram + psp_off((0x09B6DF08u + 0x118u + 2 * k)), 2); std::snprintf(t, sizeof t, " %d", v); tb += t; }
              std::fprintf(stderr, "[OWNROOM] Party Select result code %u arg %u; room table ids%s\n", c, ar, tb.c_str()); }
          if (g_ffao_t > 0.f && !cd) { cd = true; std::fprintf(stderr, "[OWNROOM] Party Select countdown running (%.0f)\n", g_ffao_t); } }
        // #231: nobody joins a party. Once the member table is complete (result code 6, the screen's input state) every
        // copy fills what retail's joins, lock and format dialog would leave behind, the same on every machine: member k in
        // party list k & 1, the party record's header from the room record's level (row 0, Tournament). Then it leaves as
        // the format screens do (exit result 1, screen 12). No message is sent.
        static const bool ownparty_old = ENV_HOT("PSPRECOMP_TAGTEAM_OWNPARTY_OLD") != nullptr;
        const uint32_t app = static_cast<uint32_t>(ctx->r[5]), lob = okp(app) ? r32(app + 0x238u) : 0u;
        if (FuncPtr go = ovl_menu_lookup(0x08A79E68u); !ownparty_old && go && okp(lob) && r32(sc + 0x228u) == 1u && r32(0x09B6EEF0u) == 6u) {
            static int64_t since = 0, seen = 0; if (nw - seen > 1000) since = nw; seen = nw;   // (the table's first frame on this screen)
            static const int part_env = ENV_HOT("PSPRECOMP_TEST_OWNPARTY_PARTIAL") ? std::atoi(ENV_HOT("PSPRECOMP_TEST_OWNPARTY_PARTIAL")) : 0;   // test aid: on a guest the members from this id on come 2.5 s late
            const uint32_t nroot = r32(0x089D8364u); const int part = okp(nroot) && r32(nroot + 0x1644u) != 0u ? part_env : 0;
            dissidia_own_member_table(rdram);
            const uint32_t rt = 0x09B6DF08u; int16_t list[2][6]; int n = 0; for (auto& l : list) { std::fill(l, l + 5, int16_t(-1)); l[5] = 0; }
            for (uint32_t i = 0; i < 10; i++) { int16_t id; std::memcpy(&id, g_ram + psp_off((rt + i * 0x1Cu + 0x1Au)), 2); if (id < 0 || id >= 10 || (part && nw - since < 2500 && id >= part)) continue; int16_t* l = list[id & 1]; l[l[5]++] = id; n++; }
            // The host sends the table for each member it takes in, and result code 6 comes with the first of them: later ones may still be on their way, or
            // were dropped (then dissidia_own_member_table brings them). So it waits until everybody in the group who is not an overflow member is in the
            // table, 8 s at most (somebody may have left the room and still be in the group).
            static const bool partial_old = ENV_HOT("PSPRECOMP_TAGTEAM_OWNPARTY_PARTIAL_OLD") != nullptr;
            const int want = std::min(10, psp_adhoc_group_size() - dissidia_tagteam_room_overflow(nullptr, nullptr, 0) - (dissidia_tagteam_overflow_member() ? 1 : 0));
            const bool wait = !partial_old && n < want && nw - since < 8000;
            static int told_n = -1; if (n < want && n != told_n) { told_n = n; std::fprintf(stderr, "[OWNPARTY] the member table has %d of %d members%s\n", n, want, wait ? ": waiting for the rest" : ""); }
            if (n >= 2 && !wait) { told_n = -1;
                gw_memcpy(g_ram, g_ram + psp_off((rt + 0x118u)), list, sizeof list);
                int16_t lv; std::memcpy(&lv, g_ram + psp_off((lob + 0x228u + 0x962u)), 2);
                const uint8_t head[6] = {0, 0, static_cast<uint8_t>(lv >= 0 ? 1 : 0), 7, 0, static_cast<uint8_t>(lv)};
                gw_memcpy(g_ram, g_ram + psp_off(0x09B6E050u), head, sizeof head);
                w32(app + 0x274u, 1u);
                const recomp_context save = *ctx; ctx->r[4] = static_cast<int32_t>(app + 0x1B0u); ctx->r[5] = 12; go(rdram, ctx); *ctx = save;
                std::string o2; for (int p = 0; p < 2; p++) { o2 += p ? " B:" : "A:"; for (int k = 0; k < list[p][5]; k++) o2 += " " + std::to_string(list[p][k]); }
                std::fprintf(stderr, "[OWNPARTY] %d members placed from the member table (%s; level %d), Party Select skipped\n", n, o2.c_str(), lv);
                w32(sc + 0x228u, 2u);   // the screen's waiting state: this runs once
            }
            o(rdram, ctx); return;
        }
        bool all_placed = false; int mem = 0;
        if (!ENV_HOT("PSPRECOMP_TAGTEAM_OWNROOM_OLD")) {
            const uint32_t rt = 0x09B6DF08u;
            for (uint32_t i = 0; i < 10; i++) { int16_t id; std::memcpy(&id, g_ram + psp_off((rt + i * 0x1Cu + 0x1Au)), 2); if (id >= 0) mem++; }
            uint16_t c0, c1, cw; std::memcpy(&c0, g_ram + psp_off((rt + 0x118u + 10u)), 2); std::memcpy(&c1, g_ram + psp_off((rt + 0x118u + 22u)), 2); std::memcpy(&cw, g_ram + psp_off((rt + 0x140u)), 2);
            all_placed = mem >= 2 && c0 + c1 + cw >= mem && mem < psp_adhoc_group_size();   // (overflow members only: more humans in the group than room members; total counts CPU seats too, run os3)
            static bool told = false; if (all_placed && !told) { told = true; std::fprintf(stderr, "[OWNROOM] Party Select: the game's %d room members are all placed (%d humans with the overflow members): no more join messages\n", mem, psp_adhoc_group_size()); }
        }
        // The game's host (member 0) places every room member itself (id k, party k & 1) as soon as the room table is
        // complete (result code 6) and locks the room (type 3) once the game says all are placed (code 0), instead of
        // the 10 s countdown.
        static const bool fastps_old = ENV_HOT("PSPRECOMP_TAGTEAM_FASTPS_OLD") != nullptr;
        if (!fastps_old) {
            const uint32_t root = r32(0x089D8364u); const bool ghost = okp(root) && r32(root + 0x1644u) == 0u;
            const uint32_t rt = 0x09B6DF08u; int n = 0; bool placed[10] = {};
            for (uint32_t i = 0; i < 10; i++) { int16_t id; std::memcpy(&id, g_ram + psp_off((rt + i * 0x1Cu + 0x1Au)), 2); if (id >= 0 && id < 10) n = std::max(n, id + 1); }
            for (uint32_t sd = 0; sd < 2; sd++) { uint16_t c; std::memcpy(&c, g_ram + psp_off((rt + 0x118u + sd * 12u + 10u)), 2);
                for (uint32_t k = 0; k < std::min<uint32_t>(c, 5u); k++) { int16_t id; std::memcpy(&id, g_ram + psp_off((rt + 0x118u + sd * 12u + 2u * k)), 2); if (id >= 0 && id < 10) placed[id] = true; } }
            const uint32_t code = r32(0x09B6EEF0u);
            static int64_t lpost = 0; static bool locked = false;
            static int64_t prev_seen = 0; if (nw - prev_seen > 2000) { locked = false; lpost = 0; } prev_seen = nw;
            FuncPtr post = ovl_menu_lookup(FMT_POST); const uint32_t owner = r32(r32(FMT_OWNER_PTR));
            if (ghost && post && owner && n >= 2 && nw - lpost > 300) {
                int all = 0; for (int k = 0; k < n; k++) all += placed[k];
                if (all < n) {
                    lpost = nw; const recomp_context save = *ctx; const uint32_t rec = static_cast<uint32_t>(save.r[29]) - 2048u; std::string who;
                    for (int k = 0; k < n; k++) if (!placed[k]) {
                        w32(rec, (static_cast<uint32_t>(k & 1) << 16) | static_cast<uint32_t>(k));
                        ctx->r[4] = static_cast<int32_t>(owner); ctx->r[5] = 1; ctx->r[6] = static_cast<int32_t>(rec); ctx->r[7] = 4; post(rdram, ctx); *ctx = save;
                        who += ' '; who += std::to_string(k); who += (k & 1) ? 'B' : 'A';
                    }
                    std::fprintf(stderr, "[FASTPS] host placed the room's members at once:%s\n", who.c_str());
                } else if (code == 0u && !locked) {
                    locked = true; const recomp_context save = *ctx; const uint32_t rec = static_cast<uint32_t>(save.r[29]) - 2048u; w32(rec, 0u);
                    ctx->r[4] = static_cast<int32_t>(owner); ctx->r[5] = 3; ctx->r[6] = static_cast<int32_t>(rec); ctx->r[7] = 0; post(rdram, ctx); *ctx = save;
                    std::fprintf(stderr, "[FASTPS] all %d members placed: the host locks the room now (no 10 s countdown)\n", n);
                }
            }
        }
        if (fastps_old && !seated && !all_placed && total >= 2 && total >= psp_adhoc_group_size() && g_ps_ca + g_ps_cb < total && nw - last > 800) {
            last = nw; FuncPtr post = ovl_menu_lookup(FMT_POST); const uint32_t owner = r32(r32(FMT_OWNER_PTR));
            if (post && owner) {
                const recomp_context save = *ctx; const uint32_t rec = static_cast<uint32_t>(save.r[29]) - 2048u; const uint32_t want = seat & 1;
                uint32_t mid = static_cast<uint32_t>(seat);   // the join carries the game's member id (the net session root's local peer, +0x1644), which is the
                // seat only while every seat is a room member: with overflow members counted, member 2 was posted as
                // "3" and never placed (run or8). (only with overflow members, fewer room members than seats: the other
                // paths expect the seat numbers in the party lists; a member id there broke the rematch of
                // mp_ffa_own_session, run os1)
                if (!ENV_HOT("PSPRECOMP_TAGTEAM_OWNROOM_OLD") && mem >= 2 && mem < psp_adhoc_group_size()) { const uint32_t root = r32(0x089D8364u); if (okp(root) && r32(root + 0x1644u) < 10u) mid = r32(root + 0x1644u); }
                w32(rec, (want << 16) | mid);   // {order u16, party u16}: seen with real joins A = 0, B (second, Party B) = 0x00010001, C (third, Party A) = 2
                ctx->r[4] = static_cast<int32_t>(owner); ctx->r[5] = 1; ctx->r[6] = static_cast<int32_t>(rec); ctx->r[7] = 4; post(rdram, ctx); *ctx = save;
                std::fprintf(stderr, "[ONLINEMS] free-for-all: seat %d of %d (member %u) joins Party %c by the screen's own join message (no pad)\n", seat, total, mid, want ? 'B' : 'A');
            }
        }
    }
    o(rdram, ctx);
}

// Party Select's test FUN_08A7046C(screen) returns 1 when every member chose a party and both party lists (screen + 280
// + 12 p, count at +10) are non-empty. If the humans all chose one party the other is the host's CPU party and may be
// empty, so the test is rerun with a stand-in entry, then the list is restored.
void ready_hook(uint8_t* rdram, recomp_context* ctx) {
    if (r32(OVL_BASE) != 2) { if (FuncPtr f = ovl_battle_lookup(READY_TEST)) f(rdram, ctx); return; }
    if (g_script_t.load(std::memory_order_relaxed) == 0) g_ps_frames.fetch_add(1, std::memory_order_relaxed);
    const uint32_t base = static_cast<uint32_t>(ctx->r[4]);
    g_orig_ready(rdram, ctx);
    if (ENV_HOT("PSPRECOMP_TTMENUS_PSDUMP")) {   // debug (online menus): small words of the Party Select object that changed
        static std::vector<uint32_t> prev; static uint32_t pb = 0; std::vector<uint32_t> now(0x1000 / 4); std::memcpy(now.data(), rdram + psp_off(base), 0x1000);
        if (pb == base && prev.size() == now.size()) { std::string o; char b[48]; for (size_t i = 0; i < now.size(); i++) if (now[i] != prev[i] && (ENV_HOT("PSPRECOMP_TTMENUS_PSDUMP")[0] == '2' || (now[i] < 64 && prev[i] < 64))) { std::snprintf(b, sizeof b, " +%zX:%X>%X", i * 4, prev[i], now[i]); o += b; } if (!o.empty()) std::fprintf(stderr, "[PSDUMP] %08X:%s\n", base, o.c_str()); }
        prev = now; pb = base;
    }
    {   // test aid (tools/mp_fast.py's markers, any mode): "[PARTYSEL] up" when the screen is built / its parties change, with the member counts of Party A / Party B
        uint16_t a0, a1; std::memcpy(&a0, g_ram + psp_off((base + 290u)), 2); std::memcpy(&a1, g_ram + psp_off((base + 302u)), 2);
        static uint64_t last_poll = 0; static int la = -1, lb = -1; const uint64_t pl = dissidia_direct_poll();
        const bool fresh = pl > 0 ? pl - last_poll > 20 : false; last_poll = pl;
        g_ps_ca = a0; g_ps_cb = a1; g_ps_seen_ms = steady_ms();
        if (fresh || a0 != la || a1 != lb) { std::fprintf(stderr, "[PARTYSEL] %s party A %u, party B %u\n", fresh ? "up:" : "now", a0, a1); la = a0; lb = a1; }
    }
    if (ctx->r[2] != 0 || !dissidia_tagteam_group_on()) return;
    uint16_t c0, c1; std::memcpy(&c0, g_ram + psp_off((base + 290u)), 2); std::memcpy(&c1, g_ram + psp_off((base + 302u)), 2);
    if ((c0 == 0) == (c1 == 0) || std::max<int>(c0, c1) < 2) return;   // the humans (two or more) all chose one party: the other is the CPU party
    const int cp = c0 == 0 ? 0 : 1;
    const uint32_t list = base + 280u + 12u * static_cast<uint32_t>(cp);
    uint16_t cnt, id0; std::memcpy(&cnt, g_ram + psp_off((list + 10u)), 2); std::memcpy(&id0, g_ram + psp_off(list), 2);
    const uint16_t one = 1, stand = 0x7FFE;
    gw_memcpy(g_ram, g_ram + psp_off((list + 10u)), &one, 2); gw_memcpy(g_ram, g_ram + psp_off(list), &stand, 2);
    ctx->r[4] = base; g_orig_ready(rdram, ctx);
    gw_memcpy(g_ram, g_ram + psp_off((list + 10u)), &cnt, 2); gw_memcpy(g_ram, g_ram + psp_off(list), &id0, 2);
    static bool logged = false; if (ctx->r[2] != 0 && !logged) { logged = true; std::fprintf(stderr, "[TTBP] Party Select: the CPU party (Party %c) may be empty, the match can start\n", cp ? 'B' : 'A'); }
}
void enter_hook(uint8_t* rdram, recomp_context* ctx) {
    if (r32(OVL_BASE) != 2) { if (FuncPtr f = ovl_battle_lookup(ENTER_STEP)) f(rdram, ctx); return; }
    if (dissidia_tagteam_group_on()) { dissidia_tagteam_bp_finalize(rdram, ctx); dissidia_tagteam_ovf_rows(rdram, ctx); dissidia_tagteam_rowless_rows(rdram, ctx); }
    g_orig_enter(rdram, ctx);
}

void setup_tick_hook(uint8_t* rdram, recomp_context* ctx) {
    if (r32(OVL_BASE) != 2) { if (FuncPtr f = ovl_battle_lookup(SETUP_TICK)) f(rdram, ctx); return; }
    const uint32_t screen = static_cast<uint32_t>(ctx->r[4]);
    prop_check();
    // the lobby panel covers the Tournament column; when the cursor lands on one of its round rows (Up from Enter
    // Battle) it is put on the same row of the party column before the screen's update (the old way pressed Right for
    // the screen).
    if (!dissidia_tagteam_inject_old() && dissidia_tagteam_group_on() && !ENV_HOT("PSPRECOMP_TAGTEAM_TOURNAMENT") && r32(screen + SCR_COLUMN) == 1u && r32(screen + SCR_ROW) < 5u) {
        uint8_t L[10]; if (dissidia_tagteam_bp_party() < 0 && dissidia_tagteam_lobby_get(L)) { w32(screen + SCR_COLUMN, 0u); std::fprintf(stderr, "[TTLOBBY] cursor on a covered round row: party column, same row (no press)\n"); }
    }
    if (g_add_cpu_direct.exchange(false, std::memory_order_relaxed)) add_cpu_direct(rdram, ctx, screen);
    g_orig_tick(rdram, ctx);
    if (ENV_HOT("PSPRECOMP_TTCPU_CURDUMP")) {   // debug: small words of the screen object that changed this frame
        static std::vector<uint32_t> prev; static uint32_t prev_scr = 0;
        std::vector<uint32_t> now(0x8000 / 4); std::memcpy(now.data(), rdram + psp_off(screen), 0x8000);
        if (prev_scr == screen && prev.size() == now.size()) {
            std::string out; char b[48];
            for (size_t i = 0; i < now.size(); i++) if (now[i] != prev[i] && now[i] < 16 && prev[i] < 16) { std::snprintf(b, sizeof b, " +%zX:%u>%u", i * 4, prev[i], now[i]); out += b; }
            if (!out.empty()) std::fprintf(stderr, "[TTCPU] screen %08X:%s\n", screen, out.c_str());
        }
        prev = now; prev_scr = screen;
    }
    // logged in the plain Group Battle too, before the tag-only part below: mp_fast.py times the plain walk's presses
    // by it (a fixed gap lost a Cross on the slower desktop display: one copy stayed on "Play as this character?")
    { static uint32_t pc = ~0u, pr = ~0u, ps = ~0u; static int pser = -1;
      if (const int ser = psp_adhoc_matching_serial(); ser != pser) { pser = ser; pc = pr = ps = ~0u; }
      const uint32_t col = r32(screen + SCR_COLUMN), rw = r32(screen + SCR_ROW), M = r32(screen + SCR_M), st = okp(M) ? r32(M + 4u) : 0xFFFFFFFFu;
      if (col != pc || rw != pr || st != ps) { pc = col; pr = rw; ps = st; std::fprintf(stderr, "[TTGB] setup screen %08X: column %u row %u state %u\n", screen, col, rw, st); } }
    if (!dissidia_tagteam_group_on()) return;
    if (ENV_HOT("PSPRECOMP_TTMENUS_ROWDUMP")) {   // debug: the party row table (58 bytes per party) and the registered rows, when they change
        static uint8_t prev[132] = {}; uint8_t now[132]; std::memcpy(now, g_ram + psp_off(0x09B6E056u), 116); std::memcpy(now + 116, g_ram + psp_off(0x09B6F2B4u), 16);
        if (std::memcmp(prev, now, sizeof now)) { std::memcpy(prev, now, sizeof now); std::string o; char b[8]; for (int i = 0; i < 132; i++) { std::snprintf(b, sizeof b, "%02X%s", now[i], (i % 6 == 5) ? " " : ""); o += b; } std::fprintf(stderr, "[ROWDUMP] %s\n", o.c_str()); }
    }
    if (ffao_active()) {   // the online Free-for-all players screen is over this screen: its requests, with the screen's own steps (no press)
        const uint32_t M0 = r32(screen + SCR_M), st0 = okp(M0) ? r32(M0 + 4u) : 0xFFFFFFFFu;
        g_ffao_setup_ms = steady_ms(); g_ffao_list.store(st0 == 7u || st0 == 2u);
        if (g_ffao_picking.load()) { static int64_t pk = 0; if (pk != g_ffao_pick_ms.load()) { pk = g_ffao_pick_ms.load(); g_ffao_pick_nl = false; }   // my pick is over when the setup screen shows its list AGAIN after it left it (the list still shows for a few frames after the request)
            if (!(st0 == 7u || st0 == 2u)) g_ffao_pick_nl = true; else if (g_ffao_pick_nl) g_ffao_picking.store(false); }
        if (st0 == 7u || st0 == 2u) {
            if (const int k = g_ffao_pick_req.exchange(-1); k >= 0) { if (const int pc = g_ffao_pick_clear.exchange(-1); pc >= 0 && pc % 8 == k) { uint8_t* e = g_ram + psp_off((0x09B6E056u + 58u * uint32_t(pc / 8) + 6u * uint32_t(k))); e[0] = e[1] = e[2] = 0xFF; e[3] = e[4] = e[5] = 0; std::fprintf(stderr, "[FFAROSTER] row %d of party %d cleared on this machine for my Player Select (more members than free rows)\n", k, pc / 8); } g_ffao_pick_row = k; g_ffao_picking.store(true); g_ffao_dlg.store(true); g_ffao_pick_ms.store(steady_ms()); w32(screen + SCR_ROW, static_cast<uint32_t>(k)); w32(screen + 31944u, static_cast<uint32_t>(k)); w32(screen + SCR_COLUMN, 0u); add_cpu_direct(rdram, ctx, screen); }
            else if (g_ffao_enter_req.exchange(false)) { dissidia_tagteam_sp_write_round_online(screen);
            if (static const bool pr = ENV_HOT("PSPRECOMP_OWNSTART_PROBE") != nullptr; pr) {   // #232 phase 1 probe: what each machine holds at Enter Battle, before retail's transfers
                auto h = [&](uint32_t a, uint32_t n) { uint32_t x = 2166136261u; for (uint32_t i = 0; i < n; i++) x = (x ^ rdram[psp_off((a + i))]) * 16777619u; return x; };
                const uint32_t st = r32(0x089D8508u), pt = r32(0x089D7F38u); std::string rows; char b[40];
                if (okp(pt)) for (uint32_t k = 0; k < 10; k++) { std::snprintf(b, sizeof b, " %u/%u:%08X", k / 5, k % 5, h(pt + 0x70Cu + 0x6A68u * (k / 5) + 0x1548u * (k % 5), 0x1548u)); rows += b; }
                std::fprintf(stderr, "[OWNSTART] at Enter Battle: setup table %08X, party header %08X, rows%s\n", okp(st) ? h(st, 0x2A80u) : 0u, okp(pt) ? h(pt, 0x70Cu) : 0u, rows.c_str());
            } if (!ownstart_test(rdram, ctx, screen)) sp_enter_battle(rdram, ctx, screen); }   // the host's stage / rules / judgement into the round blocks first (they were never written online: stage 0, no rules)
        }
    }
    dissidia_tagteam_gb_setup_frame(r32(screen + SCR_COLUMN) == 0u ? static_cast<int>(r32(screen + SCR_ROW)) : -1);
    if (dissidia_tagteam_add_cpu_pending()) {   // "Add CPU": Player Select was opened for the new row; if it closes without a row (Circle) nothing stays pending
        static bool seen = false; static int calm = 0;
        const uint32_t M = r32(screen + SCR_M), st = okp(M) ? r32(M + 4u) : 7u;
        if (st != 7u) { seen = true; calm = 0; } else if (seen && ++calm > 20) { dissidia_tagteam_add_cpu_request(false); seen = false; calm = 0; std::fprintf(stderr, "[TTCPU] Add CPU: Player Select was closed without a character\n"); }
    }
    if (g_ffao_own.load(std::memory_order_relaxed)) return;   // the online Free-for-all players screen is drawn over the setup screen
    if (ffao_active() && !propermenu_cover()) { static int64_t lg = 0; const int64_t nw = steady_ms(); if (nw - lg > 300) std::fprintf(stderr, "[FFAFLASH] the old Group Battle menu ran and was blanked (the Free-for-all screen is up, own=%d)\n", int(g_ffao_own.load())); lg = nw; }
    const bool cover = propermenu_cover();
    draw(rdram, ctx, screen);
    if (ffao_active() && !cover && !g_dlg_open && !ENV_HOT("PSPRECOMP_TAGTEAM_FFAFLASH_OLD")) { ge_draw_set_game_layer_ttl(60); g_layer.begin(std::max(2, psp_sddialog::output_scale())); g_layer.tag("ffao"); g_layer.publish(); prop_mark(false, 0); }   // the old menu's state machine runs (its input handling is needed) but what it drew is replaced by an empty layer: it is never shown while the Free-for-all screen is up
}


// ---- single player tag mode: the round dialog of matchups 2.. ----
// The tag match is one continuous battle, so only the first matchup's STAGE / RULES / JUDGEMENT apply. Later round
// dialogs keep STRENGTH / LEVEL / TYPE (per enemy member); the other rows are covered and the pad filter keeps the
// cursor off them. Writing the cursor row itself desyncs the highlight bar.
bool g_sp_dlg_ran = false; int g_sp_hide_round = -1; std::atomic<int> g_sp_row{-1};   // g_sp_row: the dialog cursor row while the rows are hidden, else -1 (read by the pad filter)
int g_sp_row_set_round = -1;   // the round whose dialog hides STAGE (set after its first update; the next update starts it on STRENGTH)
bool sp_hidden_row(int r) { return r == 0 || r == 4 || r == 5; }
void sp_dlg_hook(uint8_t* rdram, recomp_context* ctx) {
    const uint32_t screen = static_cast<uint32_t>(ctx->r[4]);
    // The round dialog opens on STAGE, a row the tag mode hides. Its cursor helper (M + 0x5CC, index + 4) is started on
    // STRENGTH and the dialog's row-changed step FUN_08AAD670(screen) runs before its first update, so nothing is
    // pressed or moves on screen.
    if (!dissidia_tagteam_inject_old() && dissidia_tagteam_sp_tag_on() && g_sp_row_set_round >= 0) {
        const uint32_t M0 = r32(screen + SCR_M);
        if (okp(M0) && r32(M0 + 1488u) == 0u && static_cast<int>(r32(M0 + 1444u)) == g_sp_row_set_round) {
            w32(M0 + 1488u, 1u);
            if (FuncPtr f = ovl_menu_lookup(0x08AAD670u)) { const recomp_context save = *ctx; ctx->r[4] = static_cast<int32_t>(screen); f(rdram, ctx); *ctx = save; }
            std::fprintf(stderr, "[TTSP] round dialog %d: opens on STRENGTH (hidden STAGE row skipped, no press)\n", g_sp_row_set_round + 1);
        }
    }
    g_orig_sp_dlg(rdram, ctx);
    if (!dissidia_tagteam_sp_tag_on()) return;
    const uint32_t M = r32(screen + SCR_M); if (!okp(M)) return;
    const uint32_t round = r32(M + 1444u); const int row = static_cast<int>(r32(M + 1488u));
    static const bool r1rows = ENV_HOT("PSPRECOMP_TAGTEAM_R1ROWS") || ENV_HOT("PSPRECOMP_TAGTEAM_SPLOBBY_OFF");
    g_sp_dlg_ran = true; g_sp_hide_round = round >= (r1rows ? 1u : 0u) && round < 5u ? static_cast<int>(round) : -1;
    g_sp_row.store(g_sp_hide_round >= 0 ? row : -1, std::memory_order_relaxed);
    g_sp_row_set_round = g_sp_hide_round;
}
// ---- Single player: CPU rows on the Tournament screen (docs/tag-team.md "Single player: CPU rows") ----
// Square on one of the player's matchup rows from the 2nd on makes his member of that row a CPU partner and back;
// Select on a CPU row opens the CPU settings dialog (the same one as Communications).
bool g_sp_layer_up = false;
void sp_dump(uint32_t screen) {   // debug (PSPRECOMP_TTSP_CURDUMP=1): small words of the screen object and of M that changed this frame
    static std::vector<uint32_t> prev, prevm; static uint32_t prev_scr = 0;
    const uint32_t M = r32(screen + SCR_M);
    std::vector<uint32_t> now(0x8000 / 4), nowm(0x800 / 4, 0); std::memcpy(now.data(), g_ram + psp_off(screen), 0x8000);
    if (okp(M)) std::memcpy(nowm.data(), g_ram + psp_off(M), 0x800);
    if (prev_scr == screen && prev.size() == now.size()) {
        std::string out; char b[48];
        for (size_t i = 0; i < now.size(); i++) if (now[i] != prev[i] && now[i] < 16 && prev[i] < 16) { std::snprintf(b, sizeof b, " +%zX:%u>%u", i * 4, prev[i], now[i]); out += b; }
        for (size_t i = 0; i < nowm.size(); i++) if (nowm[i] != prevm[i] && nowm[i] < 16 && prevm[i] < 16) { std::snprintf(b, sizeof b, " M+%zu:%u>%u", i * 4, prevm[i], nowm[i]); out += b; }
        if (ENV_HOT("PSPRECOMP_TTSP_CURDUMP")[0] == '2') { int cnt = 0; std::string all; for (size_t i = 0; i < now.size(); i++) if (now[i] != prev[i]) { cnt++; std::snprintf(b, sizeof b, " +%zX:%X>%X", i * 4, prev[i], now[i]); all += b; } if (cnt && cnt <= 10) std::fprintf(stderr, "[TTSP] ALL%s\n", all.c_str()); }
        if (!out.empty()) std::fprintf(stderr, "[TTSP] screen %08X M %08X:%s\n", screen, M, out.c_str());
    }
    prev = now; prevm = nowm; prev_scr = screen;
}
void sp_scrdump(uint32_t screen) {   // debug (PSPRECOMP_TTSP_SCRDUMP=<file>): the setup screen object (0x8000 bytes) once, 120 ticks in
    static int tick = 0; if (++tick != 120) return;
    if (FILE* f = std::fopen(ENV_HOT("PSPRECOMP_TTSP_SCRDUMP"), "wb")) { std::fwrite(g_ram + psp_off(screen), 1, 0x8000, f); std::fclose(f); }
}
void sp_partyscan(uint32_t screen) {   // debug (PSPRECOMP_TTSP_PARTYSCAN="c0,c1,c4"): where are the player's party members (first, second, fifth) while the screen runs
    static bool done = false; if (done) return; done = true;
    int c0 = 0, c1 = 0, c4 = 0; if (std::sscanf(ENV_HOT("PSPRECOMP_TTSP_PARTYSCAN"), "%d,%d,%d", &c0, &c1, &c4) != 3) return;
    for (uint32_t a = 0x08800000u; a < 0x09FF0000u; a++) {
        if (g_ram[psp_off(a)] != c0) continue;
        for (uint32_t st : {1u, 2u, 4u, 8u, 12u, 16u, 20u, 24u, 32u, 40u, 48u, 64u, 0x78u, 0x80u, 0xC6u, 0x100u, 0x778u})
            if (g_ram[psp_off((a + st))] == c1 && g_ram[psp_off((a + 4u * st))] == c4) std::fprintf(stderr, "[TTSP] party at %08X stride %u (screen %08X, %+d): %u %u %u %u %u\n", a, st, screen, static_cast<int>(a - screen),
                g_ram[psp_off(a)], g_ram[psp_off((a + st))], g_ram[psp_off((a + 2u * st))], g_ram[psp_off((a + 3u * st))], g_ram[psp_off((a + 4u * st))]);
    }
}

// Single player Tournament labels: the format bar reads "Assists: ON / OFF" and each matchup row shows who plays that
// member instead of the stage. Both are drawn over the game's text with the bar's measured colours (a plain horizontal
// gradient). PSPRECOMP_TAGTEAM_SPLABELS_OFF=1: keep the game's text.
constexpr uint32_t PLAYER_NAME_ADDR = 0x08BCEB40u;   // the save's player name, UTF-16 (same address as discord_presence.cpp)
std::string sp_player_name() {
    std::string out;
    for (int i = 0; i < 16; i++) {
        uint16_t c; std::memcpy(&c, g_ram + psp_off((PLAYER_NAME_ADDR + 2u * i)), 2);
        if (c == 0) break;
        if (c < 0x20 || c == 0xFFFF) return "Player";
        out += c < 0x80 ? char(c) : '?';
    }
    while (!out.empty() && out.back() == ' ') out.pop_back();
    return out.empty() ? "Player" : out;
}
LayerColor lerp_col(float x, float x0, float x1, const float c0[3], const float c1[3], float a = 1.f) {
    const float t = std::clamp((x - x0) / (x1 - x0), 0.f, 1.f);
    return LayerColor{c0[0] + (c1[0] - c0[0]) * t, c0[1] + (c1[1] - c0[1]) * t, c0[2] + (c1[2] - c0[2]) * t, a};
}
void sp_label(float cx, float baseline, const std::string& txt, float em, LayerColor col, float maxw) {
    std::string t = txt;
    while (t.size() > 1 && g_layer.text(t.c_str(), true, em, 0, 0, LayerColor{0, 0, 0, 0}, true) > maxw) t.pop_back();
    const float w = g_layer.text(t.c_str(), true, em, 0, 0, LayerColor{0, 0, 0, 0}, true);
    g_layer.text(t.c_str(), true, em, cx - w / 2.f, baseline, col);
}
void sp_format_bar(bool assists) {   // "Tournament" / "Round-Robin" -> "Assists: ON / OFF"
    static const float a0[3] = {114, 123, 161}, a1[3] = {124, 134, 167};
    g_layer.band(198.f, 103.f, 284.f, 115.f, [&](float x, float) { return lerp_col(x, 200.f, 300.f, a0, a1); });
    sp_label(240.f, 112.f, assists ? "Assists: DEFAULT" : "Assists: PARTNER", 8.f, LayerColor{255, 255, 255, 1.f}, 80.f);
}
// The enemy side's CPU strength of round i: the round dialog keeps its STRENGTH in the screen object, one block of 0x16DC bytes per round (found with PSPRECOMP_TTSP_CURDUMP=2 as the
// word at +0x2134 / +0x3810 whose top byte was 4 > 3 > 2 / 4 > 5 while the dialog's STRENGTH of round 2 / 3 moved; tier = screen value - 1).
int sp_enemy_strength(uint32_t screen, int i) {
    const int tier = g_ram[psp_off((screen + 0xA5Bu + 0x16DCu * uint32_t(i)))];
    return tier >= 0 && tier <= 8 ? tier + 1 : 0;
}
void sp_row_label(int i, bool hi, const std::string& ours, const std::string& foe) {   // the stage text of matchup row i: our side on the left, the enemy's on the right
    static const float n0[3] = {194, 200, 216}, n1[3] = {160, 166, 179}, h0[3] = {64, 49, 211}, h1[3] = {37, 19, 158};
    const float y0 = 123.f + 20.f * float(i), y1 = y0 + 11.f;
    g_layer.band(246.f, y0, 342.f, y1, [&](float x, float) { return hi ? lerp_col(x, 276.f, 380.f, h0, h1) : lerp_col(x, 276.f, 380.f, n0, n1); });
    const LayerColor col = hi ? LayerColor{255, 255, 255, 1.f} : LayerColor{58, 60, 76, 1.f};
    sp_label(293.f, y0 + 9.f, ours, 7.5f, col, 62.f);
    if (!foe.empty()) {
        g_layer.band(336.f, y0 + 2.f, 337.f, y1 - 1.f, [&](float, float) { return LayerColor{col.r, col.g, col.b, 0.5f}; });
        sp_label(363.f, y0 + 9.f, foe, 7.5f, col, 46.f);
    }
}
void sp_hide_bands() {   // the round dialog (every matchup, the lobby sets them): STAGE / RULES / JUDGEMENT covered
    for (const auto& r : {std::pair<float, float>{103.f, 125.f}, std::pair<float, float>{183.f, 229.f}})
        g_layer.band(66.f, r.first, 414.f, r.second, [&](float, float) { return LayerColor{208, 210, 219, 1.f}; });
}
// Fills the players screen from retail's selectors. CPU Select keeps its picks on the screen object at +0x8B4, 8 bytes
// apart (charId, 0 = empty). With only >= 0, its first pick answers the field that opened it; otherwise only what
// retail changed is taken over.
void ffa_prefill(uint32_t screen, const uint8_t* rows, int n, int only) {
    if (only >= 0) {   // the player opened the character grid (CPU Select) for one field: its first pick is the answer (the picks were cleared before)
        int pick = 0; for (int i = 0; i < 5 && !pick; i++) { const int c = g_ram[psp_off((screen + 0x8B4u + 8u * uint32_t(i)))]; if (c >= 1 && c <= 33) pick = c; }
        std::fprintf(stderr, "[FFA] character select for P%d %s: pick %d\n", only + 1, g_hop_field == 1 ? "main" : "tag-in", pick);
        if (pick) {
            if (only == 0) { uint8_t p1[2] = {0, 255}; dissidia_tagteam_ffa_p1_get(p1); const int f = g_hop_field - 1; if (f == 1 && p1[0] == pick && !dupteam_off()) { std::fprintf(stderr, "[FFA] tag-in %d is the main: not allowed\n", pick); } else p1[f] = static_cast<uint8_t>(pick); if (f == 0 && p1[1] == pick) p1[1] = 255; if (f == 1 && p1[0] == pick && dupteam_off()) p1[0] = 0; dissidia_tagteam_ffa_p1_set(p1); }
            else { uint8_t sl[4] = {1, 0, 0, 5}; dissidia_tagteam_ffa_get(only - 1, sl); if (g_hop_field == 1) { sl[0] = 1; sl[1] = static_cast<uint8_t>(pick); if (sl[2] == pick) sl[2] = 0; } else if (!(sl[1] == pick && !dupteam_off())) sl[2] = static_cast<uint8_t>(pick); dissidia_tagteam_ffa_set(only - 1, sl); }
        }
        for (uint32_t k = 0; k < 40u; k++) gw_b(g_ram, psp_off((screen + 0x8B4u + k))) = 0;
        return;
    }
    // legacy (the setup screen came back some other way): only what retail's screens changed is taken over
    uint8_t p1[2] = {0, 255}; dissidia_tagteam_ffa_p1_get(p1);
    if (n >= 1 && rows[0]) {
        const uint8_t r0 = rows[0], r1 = (n >= 2 && rows[1] && rows[1] != rows[0]) ? rows[1] : 255;
        if (r0 != g_seen_p1[0] || r1 != g_seen_p1[1]) { p1[0] = r0; p1[1] = r1; dissidia_tagteam_ffa_p1_set(p1); }
        g_seen_p1[0] = r0; g_seen_p1[1] = r1;
    }
    for (int i = 0; i < 3; i++) {
        const int c = g_ram[psp_off((screen + 0x8B4u + 8u * uint32_t(i)))];
        const uint8_t pick = (c >= 1 && c <= 33) ? static_cast<uint8_t>(c) : 0;
        if (!pick || pick == g_seen_pick[i]) { g_seen_pick[i] = pick; continue; }
        g_seen_pick[i] = pick;
        uint8_t sl[4] = {1, 0, 0, 5}; dissidia_tagteam_ffa_get(i, sl);
        sl[0] = 1; sl[1] = pick; if (sl[2] == pick) sl[2] = 0;
        dissidia_tagteam_ffa_set(i, sl);
    }
}
// #232 spike 0.2a (docs/own-session.md): PSPRECOMP_TEST_OWNSTART_TABLES=<dir> (setup.bin + party.bin written by
// PSPRECOMP_OWNSTART_DUMP on the host): the online Free-for-all's Enter Battle skips retail's Communications Enter (the
// members' sync phases FUN_08AB5F38 / 5F70 / 5F14, the row blocks FUN_08AB78E8, the host's table send): this machine
// writes both tables itself, calls Enter Battle and arms g_ownstart_armed: while armed the members' sync waits
// (FUN_08AB5F38 / 5F70 / 5F14) answer ready, the session sends (FUN_08AB5790) and the row blocks (FUN_08AB78E8) are
// skipped, so retail's own state-37 handler sets Enter confirmed (P + 0x8058), fades out and leaves (38 -> 48 -> 49 ->
// FUN_08A9D72C -> FUN_08AB74FC, the mode-5 start; disarmed there).
bool g_ownstart_armed = false;
bool g_ownpick_mask = false;   // #232 spike 0.1 (qb_frame_hook): my Player Select trip runs with the Communications bits clear
bool ownstart_test(uint8_t* rdram, recomp_context* ctx, uint32_t screen) {
    const char* dir = ENV_HOT("PSPRECOMP_TEST_OWNSTART_TABLES"); if (!dir) return false;
    const uint32_t st = r32(0x089D8508u), pt = r32(0x089D7F38u), app = r32(0x08AA3F44u), P = okp(app) ? r32(app + 0x154u) : 0u, root = r32(0x089D8364u);
    if (!okp(st) || !okp(pt) || !okp(P)) { std::fprintf(stderr, "[OWNSTART] test start: no table / app (%08X %08X %08X), retail's Enter\n", st, pt, P); return false; }
    std::vector<uint8_t> a(0x2A80u), b(56284u); bool ok = true;
    for (auto& e : {std::make_pair(std::string(dir) + "/setup.bin", &a), std::make_pair(std::string(dir) + "/party.bin", &b)}) {
        FILE* f = std::fopen(e.first.c_str(), "rb"); if (!f || std::fread(e.second->data(), 1, e.second->size(), f) != e.second->size()) ok = false; if (f) std::fclose(f); }
    if (!ok) { std::fprintf(stderr, "[OWNSTART] test start: tables in %s not readable, retail's Enter\n", dir); return false; }
    std::fprintf(stderr, "[OWNSTART] test start: app %08X state %u next %u sub %u flags %08X, root %08X state %u: tables written, Enter confirmed, exit route (no sync phases, no row blocks)\n",
        app, r32(P + 0x910u), r32(P + 0x914u), r32(P + 0x91Cu), r32(P + 0x81B4u), root, okp(root) ? r32(root + 0x1658u) : 0u);
    std::memcpy(rdram + psp_off(st), a.data(), a.size()); std::memcpy(rdram + psp_off(pt), b.data(), b.size());
    g_ownstart_armed = true;
    sp_enter_battle(rdram, ctx, screen);   // retail's own Enter path runs on (state 37's handler FUN_08A9F904): the hooks below answer its sync waits and skip its row blocks
    return true;
}
// Enter Battle without a press: what the list does on Cross with the cursor on Enter Battle (ovl_menu 0x08AABCD8): the
// row's select animation (FUN_088D9F5C(M + 0x6C, 5, 1)), sound 0x11, M + 0x624 = 1 (the result the screen reports: 1 =
// Enter Battle) and M + 4 = 5 (its own leave: 5 tears down, 6 reports the result) = FUN_08AAB8B4(screen, 0).
void sp_enter_battle(uint8_t* rdram, recomp_context* ctx, uint32_t screen) {
    const uint32_t M = r32(screen + SCR_M); if (!okp(M)) return;
    const recomp_context save = *ctx;
    if (FuncPtr f = psp_dispatch_probe_lookup(0x088D9F5Cu); f && okp(r32(M + 0x6Cu))) { ctx->r[4] = static_cast<int32_t>(r32(M + 0x6Cu)); ctx->r[5] = 5; ctx->r[6] = 1; f(rdram, ctx); *ctx = save; }
    play_se(rdram, ctx, 0x11);
    if (FuncPtr f = ovl_menu_lookup(0x08AAB8B4u)) { ctx->r[4] = static_cast<int32_t>(screen); ctx->r[5] = 0; f(rdram, ctx); *ctx = save; }
    else { gw_b(g_ram, psp_off((M + 0x624u))) = 1; w32(M + 4u, 5u); }
    std::fprintf(stderr, "[FFA] setup screen: Enter Battle (the list's own step, no press)\n");
}
// "Add CPU" (L on the free row) = what the Communications setup screen's list does on Cross with the cursor on a row
// other than Enter Battle (ovl_menu 0x08AAF010: with screen flags (screen + 0x7CC0) bit 1 and no pending word
// (+0x7CC4): FUN_08AAA608(screen, +0x7CC8) must accept, then flags |= 8, M + 4 = 5, the cursor object's +8 / +12 =
// +0x7CC4 / +0x7CC8 and FUN_08AAB0B8(screen), sound 1 (refused: sound 4); the plain path: sound 1, FUN_08AA9634(screen)
// (opens the row's selector), M + 4 = 3 and, with flags bit 0, the row's animation steps FUN_08AB58E0(obj, 9, row),
// (obj, 6, 3), (obj, 7, 0) and FUN_08AB5790(obj, 2) on obj = *(screen + 0x7CBC).
void add_cpu_direct(uint8_t* rdram, recomp_context* ctx, uint32_t screen) {
    const uint32_t M = r32(screen + SCR_M); FuncPtr f9634 = ovl_menu_lookup(0x08AA9634u), fA608 = ovl_menu_lookup(0x08AAA608u), fB0B8 = ovl_menu_lookup(0x08AAB0B8u);
    const uint32_t st = okp(M) ? r32(M + 4u) : 0xFFFFFFFFu;
    if (!okp(screen) || !okp(M) || (st != 2u && st != 7u)) { std::fprintf(stderr, "[TTCPU] Add CPU: setup screen not on its list (state %u), nothing done (no press injected)\n", st); dissidia_tagteam_add_cpu_request(false); return; }
    const uint32_t flags = r32(screen + 31936u);
    const recomp_context save = *ctx;
    if ((flags & 2u) && r32(screen + 31940u) == 0u) {   // the Communications setup screen: the row's own selector (state 7 = its list)
        const uint32_t obj = r32(screen + 31908u);
        if (!fA608 || !fB0B8 || !okp(obj)) { std::fprintf(stderr, "[TTCPU] Add CPU: the screen's selector step is not reachable, nothing done (no press injected)\n"); dissidia_tagteam_add_cpu_request(false); return; }
        ctx->r[4] = static_cast<int32_t>(screen); ctx->r[5] = static_cast<int32_t>(r32(screen + 31944u)); fA608(rdram, ctx); const bool ok = ctx->r[2] != 0; *ctx = save;
        if (!ok) { play_se(rdram, ctx, 4); std::fprintf(stderr, "[TTCPU] Add CPU: the screen refuses the row (its own buzz), nothing opened\n"); dissidia_tagteam_add_cpu_request(false); return; }
        w32(screen + 31936u, flags | 8u); w32(M + 4u, 5u); w32(obj + 8u, r32(screen + 31940u)); w32(obj + 12u, r32(screen + 31944u));
        ctx->r[4] = static_cast<int32_t>(screen); fB0B8(rdram, ctx); *ctx = save;
        play_se(rdram, ctx, 1);
        std::fprintf(stderr, "[TTCPU] Add CPU: the Communications setup screen's own Cross step called on row %u, flags %08X (no press)\n", r32(screen + SCR_ROW), flags);
        return;
    }
    if (!f9634) { dissidia_tagteam_add_cpu_request(false); return; }
    play_se(rdram, ctx, 1);
    ctx->r[4] = static_cast<int32_t>(screen); f9634(rdram, ctx); *ctx = save;
    w32(M + 4u, 3u);
    if (flags & 1u) {
        const uint32_t obj = r32(screen + 31948u), row = r32(screen + SCR_ROW);
        if (okp(obj)) {
            if (FuncPtr f = ovl_menu_lookup(0x08AB58E0u)) { const uint32_t a[3][2] = {{9, row}, {6, 3}, {7, 0}}; for (auto& e : a) { ctx->r[4] = static_cast<int32_t>(obj); ctx->r[5] = e[0]; ctx->r[6] = e[1]; f(rdram, ctx); *ctx = save; } }
            if (FuncPtr f = ovl_menu_lookup(0x08AB5790u)) { ctx->r[4] = static_cast<int32_t>(obj); ctx->r[5] = 2; f(rdram, ctx); *ctx = save; }
        }
    }
    std::fprintf(stderr, "[TTCPU] Add CPU: the setup screen's own Cross step called on row %u, flags %08X (no press)\n", r32(screen + SCR_ROW), flags);
}
void sp_draw(uint8_t* rdram, recomp_context* ctx, uint32_t screen, bool hide) {
    dissidia_tagteam_result_done();
    g_sp_screen_last = screen;
    const auto now = std::chrono::steady_clock::now();
    const float dt = std::min(0.1f, std::chrono::duration<float>(now - g_last).count());
    g_last = now;
    g_appear = dt >= 0.1f ? 0.f : std::min(1.f, g_appear + dt / 0.25f);
    const float a = g_appear;
    uint8_t rows[5] = {};
    const int n = dissidia_tagteam_sp_rows(screen, rows);
    const uint32_t b = g_raw_pad.load(std::memory_order_relaxed);
    const uint32_t pressed = dir_repeat(b, b & ~g_prev_buttons, g_dlg_open && g_dlg_mode >= 1 && g_dlg_mode <= 4);
    g_prev_buttons = b;
    const uint32_t M = r32(screen + SCR_M);
    const bool mok = okp(M);
    const uint32_t state = mok ? r32(M + 4u) : 0xFFFFFFFFu;
    static const uint32_t kListState = ENV_HOT("PSPRECOMP_TTSP_LISTSTATE") ? static_cast<uint32_t>(std::atoi(ENV_HOT("PSPRECOMP_TTSP_LISTSTATE"))) : 2u;   // M + 4: 2 = the matchup list, 3 / 4 = the round dialog opening / open (seen with PSPRECOMP_TTSP_CURDUMP)
    const bool list = mok && state == kListState;   // the matchup list has the cursor (not the round dialog, Player Select, ...)
    const int row = mok ? static_cast<int>(r32(M + 1444u)) : -1;
    const bool switchable = list && row >= 1 && row < n && row < 5;
    { static int pn = -1, prow = -9; static uint32_t pst = 0; if (n != pn || row != prow || state != pst) { pn = n; prow = row; pst = state;
        std::fprintf(stderr, "[TTSP] setup screen: %d rows (%d %d %d %d %d), state %u, cursor row %d\n", n, rows[0], rows[1], rows[2], rows[3], rows[4], state, row); } }
    if (ENV_HOT("PSPRECOMP_TTSP_GNODES")) {   // debug: the group struct's type-5 commands (CPU side) while the screen runs
        static std::string prev; const uint32_t base = r32(0x089D8508u); std::string cur; char bb[64];
        if (okp(base)) for (int i = 0; i < 10; i++) for (int j = 0; j < 23; j++) {
            const uint32_t c = base + 104u + 744u * uint32_t(i) + 0x20u * uint32_t(j); uint16_t t; std::memcpy(&t, g_ram + psp_off(c), 2);
            if (t == 5 || t == 0) { std::snprintf(bb, sizeof bb, " n%d.%d t%u:", i, j, t); cur += bb; for (int k = 0; k < 8; k++) { std::snprintf(bb, sizeof bb, "%d,", int(int8_t(g_ram[psp_off((c + 0x10u + k))]))); cur += bb; } }
        }
        if (cur != prev) { prev = cur; std::fprintf(stderr, "[TTGN] state %u cursor %d base %08X:%s\n", state, row, base, cur.c_str()); }
    }
    const uint8_t mask0 = dissidia_tagteam_sp_cpu_mask();
    const bool cpu_row = switchable && ((mask0 >> row) & 1);
    std::memcpy(g_sp_rows_c, rows, 5); g_sp_rows_n = n;
    if (g_dlg_open && g_dlg_mode == 0 && (!cpu_row || row != g_dlg_row)) g_dlg_open = false;   // (the CPU settings dialog follows its row; the lobby stays)
    if (g_dlg_open && g_dlg_mode >= 2 && g_dlg_mode <= 4 && !list) g_dlg_open = false;
    bool opened_now = false;
    const bool lobby_ok = list && row >= 0 && row < 5 && !cpu_row && !ENV_HOT("PSPRECOMP_TAGTEAM_SPLOBBY_OFF");   // Select on the player's own row: the battle lobby
    if (!g_dlg_open && lobby_ok && (pressed & BTN_OPEN)) { opened_now = true; g_lob_flow = false; g_lob_sp = true; g_dlg_mode = 2; g_dlg_bp = false; g_dlg_sp = false; g_dlg_open = true; play_se(rdram, ctx, 1); }
    // Free-for-all, after the battle (23 Nov, PR #129 TODO "after the battle the player lands in the Group Battle menu, which makes no sense"): "Return to
    // Battle Setup" brought back retail's Group Battle setup screen, which the flow had only passed through. Now the Free-for-all players screen opens over
    // it again (fighters, then the lobby, then the next battle); Circle there leaves the flow as before. The setup screen's tick does not run during the
    // battle, so a gap of more than 2 s after the start marks the way back. PSPRECOMP_TAGTEAM_FFA_NOREOPEN=1: old.
    {   static auto last = std::chrono::steady_clock::now(); const auto now = std::chrono::steady_clock::now();
        if (g_ffa_after == 1 && now - last > std::chrono::seconds(2) && !g_nw_direct) g_ffa_after = 2;   // (new: the app's state 29 hook, qb_frame_hook)
        last = now;
        if (g_ffa_after == 2 && list && !g_dlg_open && !g_ffa_autostart && !ps_old()) {   // leave the app (as on Circle) for the players screen over the list
            sp_back_direct(rdram, ctx);   // (the screen's own teardown: state 0x1E of the app waits for it before 0x30)
            g_ffa_after = 0; g_leave_app = true; g_qb_mode = QB_RETURN; g_post_exit_t0 = 0; g_post_in_t0 = 0; g_ps_pick = 0; g_hop_slot = -1; g_hop_field = 1; g_ms_ffa = true; g_trip_post = true;
            std::fprintf(stderr, "[FFA] back from the battle: the app leaves to the list, the players screen opens there\n");
        }
        if (g_ffa_after == 2 && list && !g_dlg_open && !g_ffa_autostart) {
            g_ffa_after = 0; opened_now = true; g_lob_sp = true; g_dlg_bp = false; g_dlg_sp = false; g_dlg_open = true; g_lob_row = 0;
            g_ffa_flow = true; g_dlg_mode = 3; g_ffa_then_lobby = true; g_ffa_slot = ffa_first_slot(); g_ffa_field = 1;
            std::fprintf(stderr, "[FFA] back from the battle: the players screen again (not the Group Battle setup)\n");
        }
    }
    {   static auto last_sp = std::chrono::steady_clock::now() - (ENV_HOT("PSPRECOMP_TAGTEAM_TEST_REARM") ? std::chrono::seconds(10) : std::chrono::seconds(0)); const auto nw = std::chrono::steady_clock::now();
        if (g_rearm && (g_ffa_autostart || g_qb_mode == QB_START || g_start_cover) && !ffawalk_old()) { g_rearm = false; ffawalk_log("stale re-arm dropped (a start is under way)", -1); }
        if (g_rearm && nw - last_sp > std::chrono::milliseconds(kRearmMs) && !menuback_old()) { g_rearm = false; g_lobby_pending = true; std::fprintf(stderr, "[TTLOBBY] the setup screen is back after backing out: the lobby again\n"); }
        last_sp = nw; }
    if (g_lobby_pending && (g_ffa_autostart || g_qb_mode == QB_START) && !ffawalk_old()) { g_lobby_pending = false; ffawalk_log("stale lobby request dropped (a start is under way)", -1); }
    if (!g_dlg_open && g_lobby_pending && list && !ENV_HOT("PSPRECOMP_TAGTEAM_SPLOBBY_OFF")) {   // the flow: Tag Team Battle > mode select > Party Select > (the Free-for-all player setup >) the lobby > this screen
        g_lobby_pending = false; opened_now = true; g_lob_sp = true; g_dlg_bp = false; g_dlg_sp = false; g_dlg_open = true; g_lob_row = 0;
        uint8_t L0[10] = {1, 2, 0, 5, 0, 0, 0, 0, 0, 1}; dissidia_tagteam_lobby_get(L0);
        if (L0[0] == 3) {
            g_ffa_flow = true; g_dlg_mode = 3; g_ffa_then_lobby = true; g_ffa_slot = ffa_first_slot(); g_ffa_field = 1;
            const int only = g_hop_slot; g_ms_hop = false;
            if (g_hop_slot >= 0) { g_ffa_slot = g_hop_slot; g_ffa_field = g_hop_field; g_hop_slot = -1; }
            if (!ENV_HOT("PSPRECOMP_TAGTEAM_FFA_NOPREFILL")) ffa_prefill(screen, rows, n, only);
        } else { g_dlg_mode = 2; g_lob_flow = true; }
    }
    {   // Circle on the setup screen's list (no dialog): back to the Battle Lobby, the step before (the Free-for-all keeps retail's Circle)
        uint8_t Lc[10] = {1, 2, 0, 5, 0, 0, 0, 0, 0, 1}; dissidia_tagteam_lobby_get(Lc);
        const bool ours = list && Lc[0] != 3 && !g_ffa_flow && !ENV_HOT("PSPRECOMP_TAGTEAM_SPLOBBY_OFF") && !menuback_old();
        if (ours) g_circle_stamp.store(steady_ms(), std::memory_order_relaxed);   // (the pad filter hides Circle from the list while it is ticking)
        if (ours && !g_dlg_open && (pressed & BTN_CIRCLE)) { opened_now = true; g_lob_sp = true; g_lob_flow = true; g_dlg_mode = 2; g_dlg_bp = false; g_dlg_sp = false; g_dlg_open = true; g_lob_row = 0; play_se(rdram, ctx, 1); std::fprintf(stderr, "[TTLOBBY] setup screen: Circle, back to the Battle Lobby\n"); }
    }
    if (!g_dlg_open && cpu_row && (pressed & BTN_OPEN)) { opened_now = true; g_dlg_mode = 0; g_dlg_bp = false; g_dlg_sp = true; g_dlg_row = row; g_dlg_field = 0; g_dlg_hold = 0.f; dissidia_tagteam_sp_get_cfg(row, g_dlg_cfg); g_dlg_open = true; play_se(rdram, ctx, 1); }
    g_sp_l_block.store(switchable && !g_dlg_open && !ENV_HOT("PSPRECOMP_TAGTEAM_SPL_OLD"), std::memory_order_relaxed); g_l_stamp.store(steady_ms(), std::memory_order_relaxed);   // (with rules other than None the screen's own L = view the rules took the press: no CPU on the team)
    if (!g_dlg_open && switchable && (pressed & BTN_L)) { dissidia_tagteam_sp_toggle(row); play_se(rdram, ctx, 1); }   // L (Square: Assist On / Off, below)
    const bool sq_ours = list && !ENV_HOT("PSPRECOMP_TAGTEAM_ASSISTTOGGLE_OFF") && !(ENV_HOT("PSPRECOMP_TAGTEAM_ASSISTTOGGLE") && ENV_HOT("PSPRECOMP_TAGTEAM_ASSISTTOGGLE")[0] == '0');
    g_sp_sq_block.store(sq_ours, std::memory_order_relaxed); g_sq_stamp.store(g_pad_polls.load(std::memory_order_relaxed), std::memory_order_relaxed);   // the pad filter hides Square from the screen (no "Swap format" = no Round-Robin) while the list has the cursor
    if (!g_dlg_open && sq_ours && (pressed & BTN_SQUARE)) { dissidia_tagteam_sp_assist_toggle(); play_se(rdram, ctx, 1); }
    const uint8_t mask = dissidia_tagteam_sp_cpu_mask();
    { uint8_t L[10]; dissidia_tagteam_lobby_get(L); if (mok && list && !ENV_HOT("PSPRECOMP_TAGTEAM_SPLOBBY_OFF")) dissidia_tagteam_sp_write_round(screen); }   // (the saved lobby is read once, the mode's switches follow it)
    if (list) g_script_t.store(-1, std::memory_order_relaxed);   // the scripted Party Select pass is over
    if (g_ffa_autostart && list && !ffawalk_old()) {   // the walk's watchdog: whatever dialog is up, the start goes on
        if (!g_ffa_walk_seen) { g_ffa_walk_seen = true; ffawalk_log("setup screen is up", row); }
        if (g_dlg_open) { g_dlg_open = false; g_dlg_mode = 0; g_ffa_then_lobby = false; ffawalk_log("a dialog was open over the start: closed", row); }
    }
    if (g_ffa_autostart && list && !g_dlg_open) {   // Enter Battle (the cursor starts on it)
        g_ffa_autostart = false; if (dissidia_tagteam_inject_old()) g_inject_late.store(9, std::memory_order_relaxed); else sp_enter_battle(rdram, ctx, screen); if (!ENV_HOT("PSPRECOMP_TAGTEAM_FFA_NOREOPEN")) g_ffa_after = 1; std::fprintf(stderr, "[FFA] lobby done: Enter Battle (cursor row %d)\n", row); ffawalk_log("Enter Battle called", row);
    }
    {   // when the lobby closes over the list, the screen's preview step FUN_08AA9350 (the one the list runs on a
        // cursor move) is called once.
        static bool lob_was = false; const bool lob_now = g_dlg_open && g_dlg_mode == 2;
        if (lob_was && !lob_now && list && !ENV_HOT("PSPRECOMP_TAGTEAM_PREVIEW_OLD")) if (FuncPtr f = psp_dispatch_probe_lookup(0x08AA9350u)) {
            const recomp_context save = *ctx; ctx->r[4] = static_cast<int32_t>(screen); f(rdram, ctx); *ctx = save; std::fprintf(stderr, "[TTLOBBY] lobby closed: the stage preview step called\n"); }
        lob_was = lob_now;
    }
    if (g_start_cover && !ps_old()) { start_cover_draw(); g_sp_layer_up = true; return; }
    if (g_trip_post && !ps_old()) { trip_draw(post_white(), true); g_sp_layer_up = true; return; }   // after a battle: the setup screen is only passed   // the Free-for-all start card is the only layer while the setup screen passes
    const bool cover = std::chrono::steady_clock::now() < g_cover_until && ps_old();
    const bool labels = mok && (list || g_dlg_open) && !ENV_HOT("PSPRECOMP_TAGTEAM_SPLABELS_OFF");
    if (!mask && !switchable && !sq_ours && !g_sp_layer_up && !hide && !labels && !cover) return;   // nothing to draw (the layer is left to the screen's other users)
    g_layer.begin(std::max(2, psp_sddialog::output_scale()));
    if (hide) sp_hide_bands();
    if (labels) {
        sp_format_bar(dissidia_tagteam_sp_assist_on());
        const std::string me = sp_player_name();
        for (int i = 0; i < n && i < 5; i++) {
            std::string t = me;
            const int lp = dissidia_split_local_players() > 1 ? dissidia_split_row_player(i) : -1;
            if (lp >= 0) t = "Player " + std::to_string(lp + 1);
            else if ((mask >> i) & 1) { uint8_t cf[3]; dissidia_tagteam_sp_get_cfg(i, cf); t = "CPU STR " + std::to_string(cf[0]); }
            const int es = sp_enemy_strength(screen, i);
            const int ep = es && dissidia_split_local_players() > 1 ? dissidia_split_enemy_row_player(i) : -1;
            sp_row_label(i, row == i, t, ep > 0 ? "Player " + std::to_string(ep + 1) : es ? "CPU STR " + std::to_string(es) : std::string());
        }
    }
    if (mok && (list || g_dlg_open)) {
        for (int i = 1; i < n && i < 5; i++) if ((mask >> i) & 1) {
            const float y = kRowY0 + kRowPitch * float(i);
            const int lp = dissidia_split_local_players() > 1 ? dissidia_split_row_player(i) : -1; const std::string pn = "P" + std::to_string(lp + 1);
            tag(141.f, y + 5.f, 162.f, y + 14.f, lp >= 0 ? pn.c_str() : "CPU", a);   // after the member's job name, before the matchup's "2nd"
        }
        float right = 334.f;   // the bar at the top, left of the screen's own hints
        if (sq_ours && !g_dlg_open) { right = bar_text(right, dissidia_tagteam_sp_assist_on() ? "Assist: Default" : "Assist: Partner", a); right = key(right - 3.f, PSP_BTN_SQUARE, a) - 6.2f; }   // Square (not drawn by the game: its "Swap format" is blocked); host-unverified placement
        if (cpu_row && !g_dlg_open) right = bar_text(right, "{select}: CPU Settings", a) - 8.f;
        if (lobby_ok && !g_dlg_open) right = bar_text(right, "{select}: Lobby", a) - 8.f;
        if (switchable && !g_dlg_open) { right = bar_text(right, (mask >> row) & 1 ? "Player" : "CPU", a); key(right - 3.f, PSP_BTN_L, a); }
        if (list && !g_dlg_open && !ENV_HOT("PSPRECOMP_TAGTEAM_SPLOBBY_OFF")) {   // the lobby's choice on one line at the bottom
            uint8_t L[10] = {1, 2, 0, 5, 0, 0, 0, 0, 0, 1};
            if (dissidia_tagteam_lobby_get(L)) {
                const std::string t = lobby_summary(L) + (L[2] && !(L[0] == 3 && ffa_fill_hidden()) ? "  /  CPU fill " + std::to_string(L[3]) : std::string());
                const float em = 5.6f, w = g_layer.text(t, true, em, 0, 0, LayerColor{0, 0, 0, 0}, true);
                g_layer.text(t, true, em, 240.f - w / 2.f, 266.f, LayerColor{60, 60, 110, a});
            }
        }
        if (g_dlg_open) { if (g_dlg_mode == 2) lobby_dialog(rdram, ctx, opened_now ? 0u : pressed, a); else if (g_dlg_mode == 3 || g_dlg_mode == 4) ffa_screen(rdram, ctx, opened_now ? 0u : pressed); else dialog(rdram, ctx, opened_now ? 0u : pressed, dt, a); }
    }
    if (cover && !g_dlg_open) { gs_background(); const std::string t = "Starting the battle..."; const float w = g_layer.text(t, true, 10.f, 0, 0, LayerColor{0, 0, 0, 0}, true); g_layer.text(t, true, 10.f, kScrW / 2.f - w / 2.f, 140.f, LayerColor{40, 42, 100, 1.f}); }
    g_layer.tag(g_dlg_open ? dlg_tag() : "sp_setup"); g_layer.publish(); g_sp_layer_up = mask || switchable || sq_ours || g_dlg_open || hide || labels || cover;
}
void sp_tick_hook(uint8_t* rdram, recomp_context* ctx) {
    if (r32(OVL_BASE) != 2) { if (FuncPtr f = ovl_battle_lookup(SP_TICK)) f(rdram, ctx); return; }
    dissidia_tagteam_menu_resident();
    const uint32_t screen = static_cast<uint32_t>(ctx->r[4]);
    g_sp_dlg_ran = false; g_sp_hide_round = -1;
    g_orig_sp_tick(rdram, ctx);
    if (!g_sp_dlg_ran) g_sp_row.store(-1, std::memory_order_relaxed);
    const bool hide = g_sp_dlg_ran && g_sp_hide_round >= 0;
    if (ENV_HOT("PSPRECOMP_TTSP_CURDUMP")) sp_dump(screen);
    if (ENV_HOT("PSPRECOMP_TTSP_PARTYSCAN")) sp_partyscan(screen);
    if (ENV_HOT("PSPRECOMP_TTSP_SCRDUMP") && g_ram[psp_off((screen + 0x788u))]) sp_scrdump(screen);
    if (ENV_HOT("PSPRECOMP_TAGTEAM_NOSPCPU") || !dissidia_tagteam_sp_mode()) {
        if (g_dlg_open && (g_dlg_sp || (g_lob_sp && g_dlg_mode >= 2 && g_dlg_mode <= 4))) g_dlg_open = false;
        if (hide || g_sp_layer_up) { g_layer.begin(std::max(2, psp_sddialog::output_scale())); if (hide) sp_hide_bands(); g_layer.tag("sp_hide"); g_layer.publish(); g_sp_layer_up = hide; }
        return;
    }
    sp_draw(rdram, ctx, screen, hide);
}

// ---- the Quick Battle app (see QbMode above) ----
constexpr uint32_t QB_APP_FRAME = 0x08A97DA8u, QB_SAVE_PTR = 0x089D712Cu, QB_SAVE_PARTY_A = 0x3E75Cu;   // the save's Party A: flags, name, five members (charId, word) = the 0x48 bytes at Party record + 0xF4
FuncPtr g_orig_qb_frame = nullptr, g_orig_sel_tick = nullptr;
// FUN_08AA1C1C(app): the network poll the states 5 / 29 call first; 1 = leave (their own fade out and state 0x30, to the list). Offline it returns -1: forced to 1 once to leave.
constexpr uint32_t QB_NET_POLL = 0x08AA1C1Cu;
FuncPtr g_orig_net_poll = nullptr;
void net_poll_hook(uint8_t* rdram, recomp_context* ctx) {
    if (r32(OVL_BASE) != 2) { if (FuncPtr f = ovl_battle_lookup(QB_NET_POLL)) f(rdram, ctx); return; }
    const uint32_t app = static_cast<uint32_t>(ctx->r[4]);
    g_orig_net_poll(rdram, ctx);
    if (g_leave_room.exchange(false)) {   // LEAVE in our dialog: what FUN_08AA1C1C does when retail's own leave dialog is answered with yes (session stopped, 1 = leave)
        const uint32_t P = okp(app) ? r32(app + 0x154u) : 0u; FuncPtr stop = ovl_menu_lookup(0x08AB5FA8u);
        if (okp(P) && stop && !(r32(P + 0x81B4u) & 0x2000u)) {
            w32(P + 0x81B4u, (r32(P + 0x81B4u) & ~0x1000u) | 0x2000u);
            ctx->r[4] = static_cast<int32_t>(app + 0x894u); stop(rdram, ctx); ctx->r[2] = 1;
            std::fprintf(stderr, "[LEAVEDLG] the session is stopped, the setup screen leaves\n");
        }
    }
    if (g_leave_app) { g_leave_app = false; ctx->r[2] = 1; std::fprintf(stderr, "[FFA] the Quick Battle app leaves to the list (its own way out)\n"); }
}
constexpr uint32_t QB_SEL_TICK = 0x08A9A460u;   // FUN_08A9A460(app): ticks the select object (P + 0x92C), returns its result (2 = YES, 4 = Circle, 0 = running)
int g_sel_force = 0;
void sel_tick_hook(uint8_t* rdram, recomp_context* ctx) {
    if (r32(OVL_BASE) != 2) { if (FuncPtr f = ovl_battle_lookup(QB_SEL_TICK)) f(rdram, ctx); return; }
    if (g_sel_force) { ctx->r[2] = g_sel_force; g_sel_force = 0; return; }
    g_orig_sel_tick(rdram, ctx);
}
// The party records Party Select / CPU Select leave in P (seen after a retail pass: Party A = the save's Party A, the
// CPU party = one pick), written for the jump from state 16 to 28.
const uint8_t kPartyHead[0x4C] = {0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x01,0x00,0x00,0x00,0xFF,0xFF,0xFF,0xFF,0x00,0x84,0x7F,0x79,0x00,0x00,0x00,0x00,0x7E,0x78,0x76,0x7D,0x7D,0x78,0x73,0xAE,
    0xFC,0xD8,0xF4,0xF1,0xEE,0xEB,0xE9,0xE6,0x05,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00};
void ffa_fill_party(uint32_t P, int cpu_char) {
    uint8_t* A = g_ram + psp_off((P + 0x7C10u));
    std::memset(A, 0, 0x13C); std::memcpy(A, kPartyHead, sizeof kPartyHead); std::memset(A + 0x4C, 0xFF, 20);
    const uint32_t save = r32(QB_SAVE_PTR);
    uint8_t blk[0x48] = {};
    if (okp(save)) std::memcpy(blk, g_ram + psp_off((save + QB_SAVE_PARTY_A)), sizeof blk);
    int n = 0; for (int i = 0; i < 5; i++) { const uint32_t c = blk[0x20 + 8 * i]; if (c >= 1 && c <= 40) n++; }
    if (n == 0) {   // no saved Party A: the Free-for-all's own P1 (the battle uses its own team anyway)
        uint8_t p1[2] = {0, 255}; dissidia_tagteam_ffa_p1_get(p1); const uint8_t c = p1[0] ? p1[0] : 31;
        std::memset(blk, 0, sizeof blk); blk[0] = 1; blk[2] = 1; blk[0x20] = c; blk[0x24] = 1; n = 1;
    }
    std::memcpy(A + 0xF4, blk, sizeof blk);
    uint8_t* C = g_ram + psp_off((P + 0x7D4Cu));   // the CPU party: one member
    std::memset(C, 0, 0x13C); C[0] = 1; std::memset(C + 8, 0xFF, 4); C[0xC] = 5; C[0xE6] = 1; C[0x104] = static_cast<uint8_t>(cpu_char);
    for (int k = 0; k < 4; k++) std::memset(C + 0x110 + 8 * k, 0xFF, 4);
    uint8_t* L = g_ram + psp_off((P + 0x82F8u));   // the lineup: the party's five, then the CPU's
    std::memset(L, 0, 0x50);
    for (int i = 0; i < 5; i++) std::memcpy(L + 8 * i, blk + 0x20 + 8 * i, 8);
    L[0x28] = static_cast<uint8_t>(cpu_char); L[0x2C] = 1; std::memset(L + 0x34, 0xFF, 4); L[0x44] = 1; std::memset(L + 0x4C, 0xFF, 4);
    std::fprintf(stderr, "[FFA] party records written for the setup screen (Party A: %d members, CPU %d)\n", n, cpu_char);
}
// PSPRECOMP_TEST_FAST_BOOT=1 (test aid, docs/testing.md "Fast start"): the title goes straight to the Quick Battle app,
// which is driven by its state with no pad (party records at 16, jump to 28, Enter Battle at 29; [FASTBOOT] lines).
// PSPRECOMP_TEST_PLAYER_CHAR=<charId> (15), PSPRECOMP_TEST_FB_CPU=<charId> (31).
//
// _STAGE=<stage list index> (kStages order, -1: Random; tools/battle_test.py STAGE_INDEX maps stage ids), _RULES /
// _JUDGE=<index> (-1: as built), _STRENGTH=<1..9> (0: as built).
struct FbCfg { bool on = false; int player = 15, cpu = 31, stage = 11, rules = -1, judge = -1, strength = 0; bool party_save = false; };
const FbCfg& fb_cfg() {
    static const FbCfg c = [] {
        FbCfg f; const char* e = ENV_HOT("PSPRECOMP_TEST_FAST_BOOT"); f.on = e && e[0] && e[0] != '0';
        auto iv = [](const char* k, int d) { const char* v = std::getenv(k); return v && v[0] ? std::atoi(v) : d; };
        f.player = iv("PSPRECOMP_TEST_PLAYER_CHAR", 15); f.cpu = iv("PSPRECOMP_TEST_FB_CPU", 31); f.stage = iv("PSPRECOMP_TEST_FB_STAGE", 11);
        f.party_save = iv("PSPRECOMP_TEST_FB_PARTY_SAVE", 0) != 0; f.rules = iv("PSPRECOMP_TEST_FB_RULES", -1); f.judge = iv("PSPRECOMP_TEST_FB_JUDGE", -1); f.strength = iv("PSPRECOMP_TEST_FB_STRENGTH", 0);
        return f;
    }();
    return c;
}
int g_fb_step = 0;   // 0 waiting for the app, 1 party written (state 28), 2 Enter Battle called, 3 the app left for the battle
bool g_fb_pushed = false;   // the Quick Battle app was pushed in place of the start menu
bool g_fb_comm = false;     // PSPRECOMP_TEST_FAST_COMM: the Communications list was launched in place of the start menu
int fc_mode() { static const int v = [] { const char* e = ENV_HOT("PSPRECOMP_TEST_FAST_COMM"); return e && e[0] ? std::atoi(e) : -1; }(); return v; }
// The title's way out (ovl_menu FUN_089DE548, after the save has loaded) pushes the start menu app: FUN_089E0BDC(*0x089E75C4, 0). With PSPRECOMP_TEST_FAST_BOOT the first such push
// pushes the Quick Battle (Party) app instead, the way the start menu's launcher does for that Battle Mode row (FUN_089E0CEC case 0x089E0E20: FUN_08A97E34(*0x08AA3F44, 0, 1, 0, 0)),
// so no start menu / Battle Mode list is ever made.
constexpr uint32_t SM_PUSH = 0x089E0BDCu;
FuncPtr g_orig_sm_push = nullptr;
void sm_push_hook(uint8_t* rdram, recomp_context* ctx) {
    FuncPtr qb = ovl_menu_lookup(0x08A97E34u); const uint32_t app = r32(0x08AA3F44u);
    if (r32(OVL_BASE) != 2 || g_fb_pushed || ctx->r[5] != 0 || !qb || !okp(app)) { if (r32(OVL_BASE) != 2) { if (FuncPtr f = ovl_battle_lookup(SM_PUSH)) f(rdram, ctx); return; } g_orig_sm_push(rdram, ctx); return; }
    g_fb_pushed = true;
    const recomp_context save = *ctx;
    if (dissidia_watch_test_on()) {   // PSPRECOMP_TEST_FAST_WATCH (watch.cpp): the start menu comes up with its Communications list open, as after leaving a Communications screen
        w32(0x09B6D830u, 2u); w32(0x09B6D834u, 0u); w32(0x09B6D838u, 0xFFFFFFFFu); w32(0x09B6D83Cu, 1u);
        g_fb_step = 3; g_orig_sm_push(rdram, ctx); return;
    }
    if (dissidia_watch_file_on()) {   // PSPRECOMP_WATCH_FILE (watch.cpp): a match from the spectator server
        if (dissidia_watch_launch(rdram, ctx)) { g_fb_step = 3; return; }
        std::fflush(stderr); std::_Exit(3);
    }
    if (dissidia_replay_on()) {   // PSPRECOMP_REPLAY_PLAY (replay_play.cpp): a Battle Replay save instead of a fight
        if (dissidia_replay_launch(rdram, ctx)) { g_fb_step = 3; return; }
        std::fflush(stderr); std::_Exit(3);
    }
    if (const int fc = fc_mode(); fc >= 0) {   // PSPRECOMP_TEST_FAST_COMM=<launcher arg>: the Communications list's own launch (FUN_089E0CEC cases 6/8/9/10: FUN_088ECF90, FUN_0890E61C, then
        // FUN_08A1B278(*0x08A23FF0, arg, 0) with the start menu's selector word 0x09B6D848 = 0; arg 0 / 2 / 4 / 5) instead of the Quick Battle (Party) app: straight into the lobby, no menu walk
        if (FuncPtr f = psp_dispatch_probe_lookup(0x088ECF90u)) f(rdram, ctx);
        if (FuncPtr f = psp_dispatch_probe_lookup(0x0890E61Cu)) f(rdram, ctx);
        const bool gb = fc == 7;   // 7 = case 7: Group Battle, FUN_08A6CF2C(*0x08A6D710)
        FuncPtr lob = ovl_menu_lookup(gb ? 0x08A6CF2Cu : 0x08A1B278u); const uint32_t capp = r32(gb ? 0x08A6D710u : 0x08A23FF0u);
        w32(0x09B6D830u, 2u); w32(0x09B6D838u, static_cast<uint32_t>(gb ? 7 : fc == 0 ? 6 : fc == 2 ? 8 : fc == 4 ? 9 : 10)); w32(0x09B6D83Cu, 1u);   // the start menu's request record (FUN_089E1014 / its selector at +8)
        if (!gb) w32(0x09B6D848u, 0u);
        if (ENV_HOT("PSPRECOMP_TEST_FAST_COMM_TAG")) { dissidia_tagteam_menu_mode(true); dissidia_tagteam_lobby_pending(true); }   // the Mode Select's choice (the host's lobby record is the settings file's)
        ctx->r[4] = static_cast<int32_t>(capp); ctx->r[5] = fc; ctx->r[6] = 0;
        if (lob) lob(rdram, ctx);
        *ctx = save; g_fb_comm = true;
        std::fprintf(stderr, "[FASTBOOT] poll %llu: the title's way out: Communications launch (arg %d, app %08X) instead of the start menu\n", static_cast<unsigned long long>(dissidia_direct_poll()), fc, capp);
        return;
    }
    ctx->r[4] = static_cast<int32_t>(app); ctx->r[5] = 0; ctx->r[6] = 1; ctx->r[7] = 0; ctx->r[8] = 0;
    qb(rdram, ctx); *ctx = save;
    std::fprintf(stderr, "[FASTBOOT] poll %llu: the title's way out: Quick Battle (Party) app %08X pushed instead of the start menu (no start menu / Battle Mode list)\n", static_cast<unsigned long long>(dissidia_direct_poll()), app);
}
// PSPRECOMP_TEST_FB_THEN=ffa2v2 (test aid, with PSPRECOMP_TAGTEAM=1): ONE game process plays a real single player
// Free-for-all (the lobby's mode 3 with the players screen's P1 picks, as the menus leave them: state 16 writes
// ffa_fill_party) and, once the app is back in state 29 after that battle (forfeit / KO), a Tag Team 2v2 (lobby mode 1
// size 2, Party A = PSPRECOMP_TEST_FB_2V2="11,24,20,22,15", the CPU party one fighter PSPRECOMP_TEST_FB_2V2_CPU=31)
// through the same app: the menu path "FFA > back > Tag Team 2v2" without its screens. tools/tagteam_test.py
// sp_ffa_then_2v2 reads [FB2V2] lines. g_fb_round 0 = the FFA, 1 = the 2v2.
int g_fb_round = 0; bool g_fb_left = false;
void write_party(uint32_t P, const uint8_t* ch, int n, int cpu);
bool fb_then() { static const bool on = [] { const char* e = ENV_HOT("PSPRECOMP_TEST_FB_THEN"); return e && (!std::strcmp(e, "ffa2v2") || !std::strcmp(e, "ffa2ffa")); }(); return on; }
bool fb_then_ffa() { static const bool on = [] { const char* e = ENV_HOT("PSPRECOMP_TEST_FB_THEN"); return e && !std::strcmp(e, "ffa2ffa"); }(); return on; }   // the second battle is a Free-for-all again (a battle after a battle in one app run: tools/ffa_banter_test.py)
void fb_write_2v2(uint32_t P) {
    uint8_t ch[5] = {11, 24, 20, 22, 15}; int n = 0;
    if (const char* e = ENV_HOT("PSPRECOMP_TEST_FB_2V2")) { n = 0; for (const char* q = e; *q && n < 5; ) { ch[n++] = static_cast<uint8_t>(std::strtoul(q, const_cast<char**>(&q), 10)); if (*q == ',') q++; } } else n = 5;
    const int cpu = ENV_HOT("PSPRECOMP_TEST_FB_2V2_CPU") ? std::atoi(ENV_HOT("PSPRECOMP_TEST_FB_2V2_CPU")) : 31;
    write_party(P, ch, n, cpu);
    std::fprintf(stderr, "[FB2V2] second battle: Tag Team 2v2, Party A %d %d %d %d %d, CPU %d\n", ch[0], ch[1], ch[2], ch[3], ch[4], cpu);
}
void write_party(uint32_t P, const uint8_t* ch, int n, int cpu) {   // Party A = the n fighters, the CPU party = one fighter, and the lineup of both
    uint8_t* A = g_ram + psp_off((P + 0x7C10u));
    std::memset(A, 0, 0x13C); std::memcpy(A, kPartyHead, sizeof kPartyHead); std::memset(A + 0x4C, 0xFF, 20);
    uint8_t blk[0x48] = {}; blk[0] = 1; blk[2] = 1;
    for (int i = 0; i < 5; i++) { blk[0x20 + 8 * i] = i < n ? ch[i] : 0; blk[0x24 + 8 * i] = i < n ? 1 : 0; }
    std::memcpy(A + 0xF4, blk, sizeof blk);
    uint8_t* C = g_ram + psp_off((P + 0x7D4Cu));
    std::memset(C, 0, 0x13C); C[0] = 1; std::memset(C + 8, 0xFF, 4); C[0xC] = 5; C[0xE6] = 1; C[0x104] = static_cast<uint8_t>(cpu);
    for (int k = 0; k < 4; k++) std::memset(C + 0x110 + 8 * k, 0xFF, 4);
    uint8_t* L = g_ram + psp_off((P + 0x82F8u));
    std::memset(L, 0, 0x50);
    for (int i = 0; i < 5; i++) std::memcpy(L + 8 * i, blk + 0x20 + 8 * i, 8);
    L[0x28] = static_cast<uint8_t>(cpu); L[0x2C] = 1; std::memset(L + 0x34, 0xFF, 4); L[0x44] = 1; std::memset(L + 0x4C, 0xFF, 4);
}
void fb_app_frame(uint8_t* rdram, recomp_context* ctx, uint32_t P, int st) {
    const FbCfg& c = fb_cfg();
    if (!c.on) return;
    if (fb_then() && g_fb_round == 0 && g_fb_step == 0 && st == 16) {   // the FFA: the lobby and the players screen's picks as the menus leave them
        const uint8_t L[10] = {3, 4, 1, 9, 14, 0, 0, 0, 0, 1}; dissidia_tagteam_lobby_set(L);
        const uint8_t p1[2] = {24, 11}; dissidia_tagteam_ffa_p1_set(p1);
        uint8_t sl[4] = {1, 0, 0, 5}; dissidia_tagteam_ffa_get(0, sl);
        ffa_fill_party(P, sl[1] ? sl[1] : c.cpu);
        w32(P + 0x910u, 28u); g_fb_step = 1;
        std::fprintf(stderr, "[FB2V2] first battle: Free-for-all (human 24 / 11), state 16 -> 28\n");
        if (ENV_HOT("PSPRECOMP_TEST_LOBBYROWS")) { uint8_t Lr[10] = {0}; dissidia_tagteam_lobby_get(Lr); int vr[kLobbyRows]; const int nr = lobby_visible(Lr, vr); lobby_rows_log(Lr, true, dissidia_tagteam_lobby_sp(), vr, nr, false); }
        return;
    }
    if (fb_then() && g_fb_round == 0 && g_fb_step >= 3) {   // the battle has run: the app is back in a state-29 frame with its screen list up
        const uint32_t screen = r32(P + 0x8044u), M = okp(screen) ? r32(screen + SCR_M) : 0u;
        if (st < 0x30) g_fb_left = true;   // (it had left for the battle, now it is below 0x30 again)
        if (g_fb_left && st == 29 && okp(M) && r32(M + 4u) == 2u) {
            if (fb_then_ffa()) {   // the second battle: the same Free-for-all again
                const uint8_t L[10] = {3, 4, 1, 9, 14, 0, 0, 0, 0, 1}; dissidia_tagteam_lobby_set(L);
                const uint8_t p1[2] = {24, 11}; dissidia_tagteam_ffa_p1_set(p1);
                uint8_t sl[4] = {1, 0, 0, 5}; dissidia_tagteam_ffa_get(0, sl);
                ffa_fill_party(P, sl[1] ? sl[1] : c.cpu); g_fb_round = 1; g_fb_step = 1;
                std::fprintf(stderr, "[FB2V2] second battle: Free-for-all again\n");
            } else {
            const uint8_t L[10] = {1, 2, 1, 9, 14, 0, 0, 0, 0, 1}; dissidia_tagteam_lobby_set(L);
            fb_write_2v2(P); g_fb_round = 1; g_fb_step = 1; }
            if (ENV_HOT("PSPRECOMP_TEST_LOBBYROWS")) { uint8_t Lr[10] = {0}; dissidia_tagteam_lobby_get(Lr); int vr[kLobbyRows]; const int nr = lobby_visible(Lr, vr); lobby_rows_log(Lr, true, dissidia_tagteam_lobby_sp(), vr, nr, false); }
            std::fprintf(stderr, "[FB2V2] back in the app after the FFA: the 2v2 starts from the setup screen\n");
            sp_enter_battle(rdram, ctx, screen); g_fb_step = 2; g_fb_left = false;
        }
        return;
    }
    // PSPRECOMP_TEST_FB_PAIRS="24:9,13:4" (test aid, tools/match_cycle_test.py): each time the app is back after a battle, the next pair fights in the
    // same process.
    static const char* s_pairs = ENV_HOT("PSPRECOMP_TEST_FB_PAIRS");
    if (g_fb_step >= 3 && s_pairs && !fb_then()) {
        const uint32_t scr = r32(P + 0x8044u), M2 = okp(scr) ? r32(scr + SCR_M) : 0u;
        if (st < 0x30) g_fb_left = true;
        int a = 0, b = 0;
        if (g_fb_left && st == 29 && okp(M2) && r32(M2 + 4u) == 2u && std::sscanf(s_pairs, "%d:%d", &a, &b) == 2) {
            const char* nx = std::strchr(s_pairs, ','); s_pairs = nx ? nx + 1 : "";
            const uint8_t one = static_cast<uint8_t>(a); write_party(P, &one, 1, b);
            std::fprintf(stderr, "[FASTBOOT] next pair: player %d, CPU %d\n", a, b);
            sp_enter_battle(rdram, ctx, scr); g_fb_step = 2; g_fb_left = false;
        }
        if (g_fb_step >= 3) return;
    }
    if (g_fb_step >= 3) return;
    if (g_fb_step == 0 && st == 16) {
        if (const char* lk = ENV_HOT("PSPRECOMP_TEST_FB_LOOK")) {   // test aid "<charId>:<look>[,..]": the look byte (+0x774) of that character's SAVE record, as Player Select's Square leaves it in memory
            const uint32_t save = r32(QB_SAVE_PTR);
            for (const char* q = lk; q && *q; q = std::strchr(q, ',') ? std::strchr(q, ',') + 1 : nullptr) { int ch = 0, l = 0; if (std::sscanf(q, "%d:%d", &ch, &l) != 2) break;
                for (uint32_t i = 0; i < 31 && okp(save); i++) if (g_ram[psp_off((0x089CBC98u + i))] == ch) { gw_b(g_ram, psp_off((save + 0xF58u + 0x778u * i + 0x774u))) = static_cast<uint8_t>(l); std::fprintf(stderr, "[FASTBOOT] save record of char %d: look %d\n", ch, l); } }
        }
        uint8_t* A = g_ram + psp_off((P + 0x7C10u));   // Party A: one member, the player's fighter (the fighter record is built from its own save record)
        std::memset(A, 0, 0x13C); std::memcpy(A, kPartyHead, sizeof kPartyHead); std::memset(A + 0x4C, 0xFF, 20);
        uint8_t blk[0x48] = {}; blk[0] = 1; blk[2] = 1; blk[0x20] = static_cast<uint8_t>(c.player); blk[0x24] = 1;
        if (c.party_save) {   // PSPRECOMP_TEST_FB_PARTY_SAVE=1: the save's own Party A (what Party Select > Party A gives: up to five members), as ffa_fill_party
            const uint32_t save = r32(QB_SAVE_PTR);
            if (okp(save)) {
                uint8_t sb[0x48]; std::memcpy(sb, g_ram + psp_off((save + QB_SAVE_PARTY_A)), sizeof sb);
                int n = 0; for (int i = 0; i < 5; i++) { const uint32_t ch = sb[0x20 + 8 * i]; if (ch >= 1 && ch <= 40) n++; }
                if (n) std::memcpy(blk, sb, sizeof blk);
            }
        }
        std::memcpy(A + 0xF4, blk, sizeof blk);
        uint8_t* C = g_ram + psp_off((P + 0x7D4Cu));   // the CPU party: one member
        std::memset(C, 0, 0x13C); C[0] = 1; std::memset(C + 8, 0xFF, 4); C[0xC] = 5; C[0xE6] = 1; C[0x104] = static_cast<uint8_t>(c.cpu);
        for (int k = 0; k < 4; k++) std::memset(C + 0x110 + 8 * k, 0xFF, 4);
        uint8_t* L = g_ram + psp_off((P + 0x82F8u));   // the lineup: the party's five, then the CPU's
        std::memset(L, 0, 0x50);
        for (int i = 0; i < 5; i++) std::memcpy(L + 8 * i, blk + 0x20 + 8 * i, 8);
        L[0x28] = static_cast<uint8_t>(c.cpu); L[0x2C] = 1; std::memset(L + 0x34, 0xFF, 4); L[0x44] = 1; std::memset(L + 0x4C, 0xFF, 4);
        w32(P + 0x910u, 28u); g_fb_step = 1;
        std::fprintf(stderr, "[FASTBOOT] app state 16 -> 28: party records written (player %d, CPU %d), no Party Select / CPU Select\n", c.player, c.cpu);
        return;
    }
    const uint32_t screen = r32(P + 0x8044u), M = okp(screen) ? r32(screen + SCR_M) : 0u;
    if (g_fb_step == 1 && st == 29 && okp(M) && r32(M + 4u) == 2u) {
        int n = 0; const uint8_t built = g_ram[psp_off((screen + 0xA58u))];
        for (uint32_t i = 0; i < 5u; i++) {   // round blocks (screen + 0xA58 + 0x16DC * i): +0 stage, +3 CPU strength tier, +4 judgement, +5 rules, +7 0x65
            uint8_t* q = g_ram + psp_off((screen + 0xA58u + 0x16DCu * i));
            if (q[7] != 0x65 || q[3] > 8) break;
            if (c.stage >= 0) q[0] = static_cast<uint8_t>(c.stage);
            if (c.strength >= 1 && c.strength <= 9) q[3] = static_cast<uint8_t>(c.strength - 1);
            if (c.judge >= 0) q[4] = static_cast<uint8_t>(c.judge);
            if (c.rules >= 0) q[5] = static_cast<uint8_t>(c.rules);
            n++;
        }
        const uint8_t* q0 = g_ram + psp_off((screen + 0xA58u));
        std::fprintf(stderr, "[FASTBOOT] app state 29: %d round blocks: stage list index %d (built %d), CPU strength %d, judgement %d, rules %d; Enter Battle (the screen's own step, no press)\n", n, q0[0], built, q0[3] + 1, q0[4], q0[5]);
        sp_enter_battle(rdram, ctx, screen); g_fb_step = 2;
        return;
    }
    if (g_fb_step == 2 && st >= 0x30) { g_fb_step = 3; std::fprintf(stderr, "[FASTBOOT] the app leaves for the battle (state %d)\n", st); }
}
void qb_frame_hook(uint8_t* rdram, recomp_context* ctx) {
    dissidia_tagteam_result_frame(rdram, ctx);   // (the result screen's sound cues)
    if (g_se_pending >= 0) { const int id = g_se_pending; g_se_pending = -1; play_se(rdram, ctx, id); }   // (a sound the pad poll asked for: play_se above)
        static bool s_after_battle = false;   // a battle has run since the app was last at its start (the white screen after an online match, below)
    if (r32(OVL_BASE) != 2) { if (FuncPtr f = ovl_battle_lookup(QB_APP_FRAME)) f(rdram, ctx); return; }
    dissidia_tagteam_menu_resident();
    const uint32_t app = static_cast<uint32_t>(ctx->r[4]), P = okp(app) ? r32(app + 0x154u) : 0u;
    const int before = okp(P) ? static_cast<int>(r32(P + 0x910u)) : -1;
    g_qb_last_ms = steady_ms();
    if (static const bool at = ENV_HOT("PSPRECOMP_TEST_APPTRACE") != nullptr; at) {   // test aid: every state change of the app, with the pad poll number
        static int last = -2; if (before != last) { last = before; std::fprintf(stderr, "[APPST] poll %llu app %08X P %08X state %d next %u sub %u\n", static_cast<unsigned long long>(dissidia_direct_poll()), app, P, before, okp(P) ? r32(P + 0x914u) : 0u, okp(P) ? r32(P + 0x91Cu) : 0u); }
    }
    if (static const bool at2 = ENV_HOT("PSPRECOMP_TEST_APPTRACE") != nullptr; at2 && okp(app)) {   // the app's link object (app +2196): its flag words move with the net events
        static uint32_t l44 = 1, l48 = 1, lo = 1; const uint32_t f44 = r32(app + 2196u + 44u), f48 = r32(app + 2196u + 48u), ow = r32(0x08A6D7E0u);
        if (f44 != l44 || f48 != l48 || ow != lo) { l44 = f44; l48 = f48; lo = ow; std::fprintf(stderr, "[APPST] link object %08X flags %08X / %08X (state %d), owner ptr %08X -> %08X\n", app + 2196u, f44, f48, before, ow, okp(ow) ? r32(ow) : 0u); }
    }
    // The three rescues below (POSTBATTLE, LEAVEWATCH, REMATCHLINK) are off: their cause, the battle net object's owner
    // pointer cleared by a second finish pop, is fixed at the source (tagteam.cpp ownerpop_hook; tag-team.md "Online
    // link layer: ...").
    static const bool linkq_old = ENV_HOT("PSPRECOMP_LINKQUEUE_OLD") != nullptr;
    if (okp(app) && before >= 0 && before <= 3) {   // test signal (tag-team regression mp_link_cycle): the net object's owner (+0x1660) must be the static listener whenever the app runs
        static uint32_t last_P = 0; const uint32_t net = r32(0x089D8364u);
        if (okp(net) && P != last_P && r32(net + 0x1660u) == 0u) { last_P = P; std::fprintf(stderr, "[LINKQUEUE] BAD: the net object has no owner (app state %d): barrier / close / connect events go nowhere (the white screens)\n", before); }
    }
    // retail's net layer did close everything (PtpClose, adhocctl disconnect, event 2; the net object is idle, link
    // flags +0x2C = 0x200 "closed"), and the dialog (the menu overlay's dialog widget FUN_08AB3C10, state 0x131) is
    // waiting for a confirm press - but it draws no button, so nobody knows to press.
    if (static const bool ld_old = ENV_HOT("PSPRECOMP_TAGTEAM_LINKDLG_OLD") != nullptr; !ld_old && okp(app) && okp(P) && before >= 0) {
        static int64_t t_up = 0, t_press = 0;
        const bool up = (r32(app + 2196u + 44u) & 0x200u) && (r32(P + 0x81B4u) & 0x1000u);
        if (!up) t_up = 0;
        else if (!t_up) t_up = steady_ms();
        else if (steady_ms() - t_up > 2500 && steady_ms() - t_press > 4000) { t_press = steady_ms(); g_linkdlg_ok.store(8, std::memory_order_relaxed); std::fprintf(stderr, "[LINKDLG] the link is closed and retail's disconnect dialog has waited %lld ms for an OK it never shows (app state %d, flags %08X / %08X): confirmed for the player\n", static_cast<long long>(steady_ms() - t_up), before, r32(app + 2196u + 44u), r32(P + 0x81B4u)); }
    }
    // White screen after an online match: the restarted app's link object (app +2196) sends a request to the host and
    // waits in state 1 until pending flag 0x20 of word +48 clears. If both machines restart together the reply is
    // consumed before the flag is set, and both wait for ever. After 2.5 s the flag is cleared.
    if (linkq_old && okp(app) && !ENV_HOT("PSPRECOMP_TAGTEAM_POSTBATTLE_OLD")) {
        static int64_t t1 = 0; static uint32_t tp = 0;
        const uint32_t lo = app + 2196u, f48 = r32(lo + 48u);
        if (s_after_battle && before == 1 && okp(P) && (f48 & 0x20u)) {
            if (P != tp) { tp = P; t1 = steady_ms(); }
            else if (steady_ms() - t1 > 2500) { w32(lo + 48u, f48 & ~0x20u); t1 = steady_ms(); std::fprintf(stderr, "[POSTBATTLE] the app waited 2.5 s in state 1 for the host's reply (link object %08X flags %08X / %08X): the pending flag is cleared, the app goes on to the room\n", lo, r32(lo + 44u), f48); }
        } else t1 = 0;
        if (before >= 0x30) s_after_battle = true;   // (the app's states 48 / 49: it leaves for the battle)
        else if (before >= 2) s_after_battle = false;
    }
    // White screen after Disconnect: state 49 (leaving the room) waits for the link object (app +2196) to report closed
    // (flag 0x200 of word +44) or failed (0x1A of +48), which never happens if the peer is already gone. After 2.5 s
    // with neither set, the close is reported so the app goes on to the menu.
    if (linkq_old && okp(app) && !ENV_HOT("PSPRECOMP_TAGTEAM_LEAVEWATCH_OLD")) {
        static int64_t t49 = 0; static uint32_t p49 = 0;
        const uint32_t lo = app + 2196u, f44 = r32(lo + 44u), f48 = r32(lo + 48u);
        if (before == 49 && okp(P) && !(f44 & 0x200u) && !(f48 & 0x1Au)) {
            if (P != p49 || !t49) { p49 = P; t49 = steady_ms(); }
            else if (steady_ms() - t49 > 2500) { w32(lo + 44u, f44 | 0x200u); t49 = 0; std::fprintf(stderr, "[LEAVEWATCH] the app waited 2.5 s in state 49 for its link to close (flags %08X / %08X): the close is reported, the app goes on to the menu\n", f44, f48); }
        } else t49 = 0;
    }
    // Rematch freeze on white: state 38 (0x26, battle start from the room) waits for the link object (app +2196) to
    // report connected (flag 1 of +44), but the reply was consumed before the app asked. The flag is forced when the
    // link has carried nothing for 15 s (60 s at the latest).
    //
    // Only armed after an earlier battle: forcing it on a slow first connect desyncs the copies.
    static bool s_battle_ran = false;
    if (before >= 0x30) s_battle_ran = true;
    if (linkq_old && okp(app) && okp(P) && !ENV_HOT("PSPRECOMP_TAGTEAM_REMATCHLINK_OLD")) {
        static const bool ungated = ENV_HOT("PSPRECOMP_TAGTEAM_REMATCHGATE_OLD") != nullptr;
        static int64_t t38 = 0, quiet = 0; static uint32_t p38 = 0;
        const uint32_t lo = app + 2196u, f44 = r32(lo + 44u), f48 = r32(lo + 48u);
        if (before == 38 && !(f44 & 1u) && !(f48 & 0x1Au)) {
            if (P != p38 || !t38) { p38 = P; t38 = steady_ms(); quiet = 0; }
            quiet = std::max(quiet, std::min<int64_t>(psp_adhoc_ptp_idle_ms(), steady_ms() - t38));
            const int64_t waited = steady_ms() - t38;
            if (ungated ? waited > 2500 : s_battle_ran && waited > 15000 && (psp_adhoc_ptp_idle_ms() > 15000 || waited > 60000)) {
                w32(lo + 44u, f44 | 1u); t38 = 0;
                std::fprintf(stderr, "[REMATCHLINK] the app waited %lld ms in state 38 for its link to report connected (flags %08X / %08X): reported, the battle starts\n", static_cast<long long>(waited), f44, f48);
            }
        } else {
            if (t38 && before == 38 && (f44 & 1u)) std::fprintf(stderr, "[REMATCHLINK] state 38: the link reported connected by itself after %lld ms (longest PTP silence %lld ms)\n", static_cast<long long>(steady_ms() - t38), static_cast<long long>(quiet));
            t38 = 0;
        }
    }
    if (okp(P)) fb_app_frame(rdram, ctx, P, before);
    if (g_qb_mode == QB_START && before == 16) {   // the Free-for-all battle: no Party Select / CPU Select, straight to the setup screen
        uint8_t sl[4] = {1, 0, 0, 5}; dissidia_tagteam_ffa_get(0, sl);
        uint8_t mine[5]; int foe = 0; const int nm = dissidia_tagteam_sp_plan_party(mine, &foe);
        if (nm) write_party(P, mine, nm, foe); else ffa_fill_party(P, sl[1] ? sl[1] : 31);
        w32(P + 0x910u, 28u); g_qb_mode = QB_NONE; g_start_cover = true; g_start_exit_t0 = 0;
        std::fprintf(stderr, "[FFA] Quick Battle (Party): state 16 -> 28 (setup screen)\n"); ffawalk_log("state 16 -> 28", before);
    }
    if (g_qb_mode == QB_PICK && before == 16) { g_qb_mode = QB_NONE; std::fprintf(stderr, "[FFA] Player Select trip: the app took the Party route (state 16), dropped\n"); }
    if (g_qb_mode == QB_DETOUR && before == 5) { g_qb_mode = QB_PICK; std::fprintf(stderr, "[FFA] Player Select: back from the detour, picking again\n"); }
    if (okp(P) && !menuwalk_old()) {   // the direct start / way back (see menuwalk_old)
        const int st29 = static_cast<int>(r32(P + 0x910u));
        const uint32_t screen = r32(P + 0x8044u), M = okp(screen) ? r32(screen + SCR_M) : 0u;
        if (okp(screen) && st29 == 29) g_sp_screen_last = screen;
        const bool ready = st29 == 29 && okp(M) && r32(M + 4u) == 2u;   // the screen is built and its list is up (the app ticked it in its own frames; nothing of it is shown)
        if (g_nw_start && ready) {
            g_nw_start = false; g_ffa_autostart = false; g_rearm = false; g_lobby_pending = false; g_dlg_open = false; g_dlg_mode = 0;
            dissidia_tagteam_sp_write_round(screen);   // stage / rules / judgement / CPU strength of the lobby into the screen's round blocks
            sp_enter_battle(rdram, ctx, screen);
            if (!ENV_HOT("PSPRECOMP_TAGTEAM_FFA_NOREOPEN")) g_ffa_after = 1;
            g_nw_t0 = steady_ms(); g_nw_armed = false; g_nw_direct = (g_ffa_after == 1);
            std::fprintf(stderr, "[DIRECTSTART] Free-for-all: battle start request handed to the app (state 29, screen %08X not shown / not pressed): lobby stage / rules / judgement into the round blocks, Enter Battle; fighters from the players screen, CPU strength %d\n", screen, sp_enemy_strength(screen, 0));
            ffawalk_log("DIRECTSTART: Enter Battle called", 29);
        } else if (g_nw_direct && g_ffa_after == 1 && !g_nw_armed && st29 >= 0x30) g_nw_armed = true;   // the app left for the battle
        else if (g_nw_direct && g_ffa_after == 1 && g_nw_armed && ready && !g_nw_start && !ps_old()) {   // the battle has run: the app is back in state 29
            g_ffa_after = 0; g_nw_armed = false; g_nw_direct = false;
            sp_back_direct(rdram, ctx);   // (the screen's own teardown: the app waits for it before 0x30)
            g_leave_app = true; g_qb_mode = QB_RETURN; g_post_exit_t0 = 0; g_post_in_t0 = 0; g_ps_pick = 0; g_hop_slot = -1; g_hop_field = 1; g_ms_ffa = true; g_trip_post = true;
            std::fprintf(stderr, "[DIRECTBACK] Free-for-all: back from the battle, the app leaves for the players screen without a retail screen shown\n");
        }
    }
    // #232 (docs/own-session.md): the online Free-for-all's Player Select runs as retail's local one. While it is up,
    // the Communications bits of the app flags (P + 0x81B4: 0x200 Group Battle, 0x1 online; 0x80 stays) are clear, so
    // states 40 / 41 send nothing and write no group row. The result is read from P + 0x804C when the app leaves state
    // 41.
    static const bool ownpick = !ENV_HOT("PSPRECOMP_TAGTEAM_OWNPICK_OLD");
    static uint32_t op_bits = 0; bool& op_mask = g_ownpick_mask; static uint32_t op_before = 0;
    if (ownpick && okp(P)) {
        if (!op_mask && g_ffao_picking.load() && g_ffao_dlg.load() && (before == 38 || before == 40) && (r32(P + 0x81B4u) & 0x201u)) {
            op_bits = r32(P + 0x81B4u) & 0x201u; op_before = r32(P + 0x804Cu); op_mask = true; w32(P + 0x81B4u, r32(P + 0x81B4u) & ~0x201u);
            std::fprintf(stderr, "[OWNPICK] Player Select trip (state %d): Communications bits %03X cleared, local panel (char before %d)\n", before, op_bits, static_cast<int>(op_before));
        }
    }
    g_orig_qb_frame(rdram, ctx);
    if (static const bool orc = ENV_HOT("PSPRECOMP_TEST_OWNREC") != nullptr; orc) dissidia_ownrec_pump(rdram);   // #232 spike 0.3 (own_session.cpp)
    if (ownpick && op_mask && okp(P)) {
        const int after = static_cast<int>(r32(P + 0x910u));
        if (before == 40 && after == 41) w32(P + 0x804Cu, 0xFFFFFFFFu);   // the panel is open (state 40 read its start cursor from here): a sentinel for the result
        if (before == 41 && after != 41) {
            // (P + 0x804C is -1 while the panel is open, below: the state-41 handler writes the YES char there, 0 when the pick is taken back, nothing on a cancel)
            const uint32_t v = r32(P + 0x804Cu); const int ch = static_cast<int>(v);
            std::fprintf(stderr, "[OWNPICK] Player Select %s: char %d (before %d)\n", v == 0xFFFFFFFFu ? "cancelled" : v == 0u ? "taken back" : "YES", ch, static_cast<int>(op_before));
            g_ffao_dlg.store(false);
            if (v == 0xFFFFFFFFu) { w32(P + 0x804Cu, op_before); g_ffao_pick_x.store(-1); }
            else if (const int xk = g_ffao_pick_x.exchange(-1); xk >= 0) dissidia_tagteam_ffa_pick_x(xk, v == 0u ? -1 : ch);
            else dissidia_tagteam_ffa_pick(g_ffao_pick_tag.load(), v == 0u ? -1 : ch);
        }
        if (after == 36 || after == 37 || after < 4) { w32(P + 0x81B4u, r32(P + 0x81B4u) | op_bits); op_mask = false; std::fprintf(stderr, "[OWNPICK] back on the setup screen (state %d): bits %03X restored\n", after, op_bits); }
    }
    if (g_ffa_walk_t0 && okp(P)) {   // [FFAWALK]: every app state change of the start, and a note every 5 s while it sits
        static int last_st = -1; static int64_t last_note = 0; const int st = static_cast<int>(r32(P + 0x910u)), sub = static_cast<int>(r32(P + 0x91Cu)); const int64_t nw = steady_ms();
        if (st != last_st) { last_st = st; last_note = nw; ffawalk_log(("app state change, sub " + std::to_string(sub)).c_str(), st); }
        else if (nw - last_note > 5000) { last_note = nw; ffawalk_log(("STALL: app state unchanged, sub " + std::to_string(sub) + (g_ffa_autostart ? ", Enter Battle still pending" : "")).c_str(), st); }
        if (st >= 0x30) g_ffa_walk_t0 = 0;
    }
    if (g_start_cover && !g_start_exit_t0 && okp(P) && r32(P + 0x910u) >= 0x30u) g_start_exit_t0 = steady_ms();   // the battle start's fade out
    if (g_trip_post && !g_post_exit_t0 && okp(P) && r32(P + 0x910u) >= 0x30u) g_post_exit_t0 = steady_ms();   // after a battle: the app's way out to the list
    if (g_qb_mode == QB_PICK && before == 5 && okp(P) && r32(P + 0x910u) == 6u) {
        const uint32_t next = r32(P + 0x914u);
        if (next == 8u || next == 0xCu) {   // YES on "Play as this character?": the pick, then back to the list instead of CPU Select
            g_ps_pick = static_cast<int>(r32(P + 0x804Cu));
            const uint32_t save = r32(QB_SAVE_PTR); g_ps_look = 0;
            for (uint32_t i = 0; i < 31 && okp(save); i++) if (g_ram[psp_off((0x089CBC98u + i))] == g_ps_pick) { g_ps_look = g_ram[psp_off((save + 0xF58u + 0x778u * i + 0x774u))]; break; }
            // leave the way Circle does (its fade out, then 0x30): the state goes back to 5 and the next select tick reports 4 (= Circle) to the state's own code
            w32(P + 0x910u, 5u); g_sel_force = 4; g_qb_mode = QB_RETURN;
            std::fprintf(stderr, "[FFA] Player Select: YES on char %d (look %d): the app leaves to the list as on Circle (not CPU Select, state %u)\n", g_ps_pick, g_ps_look, next);
        } else if (next != 0x30u && next != 0x31u && !ENV_HOT("PSPRECOMP_TAGTEAM_FFA_CUSTOLD")) {
            // State 50 is the Customization app; retail returns to this same Player Select (state 5) when it closes. It
            // must not count as leaving without a pick: nothing of ours draws there and the pick goes on afterwards.
            g_qb_mode = QB_DETOUR; std::fprintf(stderr, "[FFA] Player Select: detour to state %u (Customization): it comes back to the Player Select, the pick goes on\n", next);
        } else { g_ps_pick = 0; g_qb_mode = QB_RETURN; std::fprintf(stderr, "[FFA] Player Select: left without a pick (next state %u)\n", next); }
    }
}

// The Free-for-all trips to the Quick Battle app and back, drawn so that no other screen shows: retail fades the list to white (~10 frames), stays white while the app
// loads, then fades the next screen in; the players screen (or the "Starting the battle" card) follows the same fades on the game layer.
constexpr float kTripFadeMs = 330.f;
void trip_draw(float white, bool own_frame) {
    if (own_frame && g_sps_on && spshared_on() && g_trip_out != 2 && !(g_qb_mode == QB_START || g_ms_done || g_start_cover)) { sps_draw(white); return; }
    if (own_frame) { ge_draw_set_game_layer_ttl(90); g_layer.begin(std::max(2, psp_sddialog::output_scale())); }
    else g_layer.begin(std::max(2, psp_sddialog::output_scale()));
    if (g_trip_out == 2) modesel_draw_body(g_trip_online);
    else if (g_qb_mode == QB_START || g_ms_done || g_start_cover) { gs_background(); gs_title(mode3_title(), mode3_sub()); const char* t = "Starting the battle..."; const float w = g_layer.text(t, true, 9.f, 0, 0, LayerColor{0, 0, 0, 0}, true); g_layer.text(t, true, 9.f, (kScrW - w) / 2.f, 140.f, LayerColor{40, 42, 80, 1.f}); }
    else { const int sl = g_ffa_slot, fi = g_ffa_field, dm = g_dlg_mode; const bool fl = g_ffa_flow; g_ffa_flow = true; g_dlg_mode = 3; ffa_screen(nullptr, nullptr, 0u); g_ffa_flow = fl; g_ffa_slot = sl; g_ffa_field = fi; g_dlg_mode = dm; }
    if (white > 0.f) g_layer.band(0.f, 0.f, kScrW, 272.f, [&](float, float) { return LayerColor{255, 255, 255, std::min(1.f, white)}; });
    g_layer.tag("trip"); if (own_frame) g_layer.publish();
}

float post_white() {   // after a battle: fade in from retail's white as the setup screen comes, fade out with the app's way out
    const int64_t now = steady_ms(); if (!g_post_in_t0) g_post_in_t0 = now;
    const float in = std::max(0.f, 1.f - static_cast<float>(now - g_post_in_t0) / kTripFadeMs);
    return std::max(in, g_post_exit_t0 ? std::min(1.f, static_cast<float>(now - g_post_exit_t0) / kTripFadeMs) : 0.f);
}
void start_cover_draw() {   // the battle start: the card from the lobby's Cross until the app leaves for the battle, then its fade to white with retail's
    if (!g_start_exit_t0) { trip_draw(0.f, true); return; }
    const float t = static_cast<float>(steady_ms() - g_start_exit_t0) / kTripFadeMs;
    if (t < 1.3f) trip_draw(t, true); else g_start_cover = false;
}
float trip_in_white() {   // the fade in after the trip back (1 = white .. 0)
    if (!g_trip_in_t0) return 0.f;
    const float t = static_cast<float>(steady_ms() - g_trip_in_t0) / kTripFadeMs;
    if (t >= 1.f) { g_trip_in_t0 = 0; return 0.f; }
    return 1.f - t;
}

// Online menu flow: Communications > Tag Team Battle goes straight to the game's Group Battle screen. The HOST's Mode
// Select is drawn once the room exists, and the chosen lobby goes out in the host's beacon.
//
// A JOINER never sees a mode menu: the room search shows each room's game type (from the host's beacon) and the joiner
// follows the host's lobby.
bool onlineflow_old() { static const bool o = ENV_HOT("PSPRECOMP_TAGTEAM_ONLINEFLOW_OLD") != nullptr; return o; }
bool g_om_open = false, g_om_done = false;
// The online mode-3 screens' title names the Teams mode or its preset.
bool title3_old() { static const bool v = ENV_HOT("PSPRECOMP_TAGTEAM_TITLE3_OLD") != nullptr; return v; }
const char* mode3_title() { if (title3_old()) return "FREE-FOR-ALL"; const int pr = dissidia_tagteam_lobby_preset(); return pr == 1 ? "TEAM 1 VS 1" : pr == 2 ? "TEAM 2 VS 2" : pr == 3 ? "TEAM 3 VS 3" : dissidia_tagteam_lobby_teamplay() ? "CUSTOM" : "FREE-FOR-ALL"; }
const char* mode3_sub() { return !title3_old() && dissidia_tagteam_lobby_teamplay() ? "Team battle" : "Every fighter for themselves"; }
const char* room_type_text(int t) {
    if (t < 0) return "-";
    const int mode = t & 255, size = (t >> 8) & 255, tp = (t >> 16) & 1, pr = (t >> 17) & 3;
    if (mode == 3 && tp) return pr == 1 ? "1 v 1" : pr == 2 ? "2 v 2" : pr == 3 ? "3 v 3" : "Custom";
    switch (mode) { case 0: return "1 v 1"; case 1: return size == 3 ? "3 v 3" : "2 v 2"; case 2: return "Tag Duel"; case 3: return "FFA"; default: return "?"; }
}
// The room screens' title "Group Battle" is a picture, so ours is drawn over it: the mode once the host has picked one, else "Tag Team Battle".
// Drawn inside whichever of our frames is up over these screens; room_title_tick publishes a frame of its own when none is.
std::atomic<int64_t> g_lobby_app_ms{0};   // the Group Battle app (create / search / room) ran last
int64_t g_room_title_ms = 0;
bool room_title_on() {
    static const bool old = ENV_HOT("PSPRECOMP_TAGTEAM_ROOMTITLE_OLD") != nullptr;
    return !old && g_ram && r32(OVL_BASE) == 2 && dissidia_tagteam_menu_mode_on() && steady_ms() - g_lobby_app_ms.load() < 200 && !g_dlg_open && !g_ffao_own.load() &&
           steady_ms() - g_ffao_ps_ms > 400 && steady_ms() - g_ffao_setup_ms > 400;
}
void room_title_draw() {
    if (!room_title_on()) return;
    g_room_title_ms = steady_ms();
    std::string t = "Tag Team Battle";
    if (psp_adhoc_matching_hosting() && g_om_done) { uint8_t L[10]; dissidia_tagteam_lobby_get(L); t = kLobbyModes[lobby_mode_index(L)].label; }
    static const float kBar[][4] = {{0, 233, 240, 255}, {3, 234, 242, 255}, {8, 234, 242, 255}, {14, 223, 231, 248}, {20, 199, 207, 228}, {25, 163, 171, 196}, {27, 145, 152, 178}};   // retail's title bar
    g_layer.band(0.f, 0.f, 145.f, 26.7f, [&](float x, float y) {
        int i = 0; while (i < 5 && y > kBar[i + 1][0]) i++;
        const float* a = kBar[i]; const float* b = kBar[i + 1]; const float k = std::clamp((y - a[0]) / (b[0] - a[0]), 0.f, 1.f);
        return LayerColor{a[1] + (b[1] - a[1]) * k, a[2] + (b[2] - a[2]) * k, a[3] + (b[3] - a[3]) * k, std::clamp((145.f - x) / 6.f, 0.f, 1.f)};
    });
    float em = 16.5f; const float w = g_layer.serif_caps(t, em, 0.74f, 0.5f, 0, 0, LayerColor{0, 0, 0, 0}, true); if (w > 134.f) em *= 134.f / w;
    for (const auto& o : {std::pair<float, float>{1.1f, 1.1f}, {-0.6f, 0.f}, {0.6f, 0.f}, {0.f, -0.6f}, {0.f, 0.8f}}) g_layer.serif_caps(t, em, 0.74f, 0.5f, 5.f + o.first, 22.5f + o.second, LayerColor{30, 28, 70, 0.9f});
    g_layer.serif_caps(t, em, 0.74f, 0.5f, 5.f, 22.5f, LayerColor{246, 246, 255, 1.f});
    static std::string last; if (t != last) { last = t; std::fprintf(stderr, "[ROOMTITLE] %s\n", t.c_str()); }
}
void room_title_tick() {
    if (!room_title_on() || steady_ms() - g_room_title_ms < 60) return;
    ge_draw_set_game_layer_ttl(120); g_layer.begin(std::max(2, psp_sddialog::output_scale())); room_title_draw(); g_layer.tag("roomtitle"); g_layer.publish();
}
void room_list_draw() {   // the room search's rows (retail: y 74 + 18 n, 14 high, host / battle format / entrants at x 97..373): the game type at the right edge
    uint8_t macs[5][6]; const int n = std::min(5, psp_adhoc_matching_rooms(macs, 5));
    if (n <= 0) return;
    ge_draw_set_game_layer_ttl(120); g_layer.begin(std::max(2, psp_sddialog::output_scale()));
    const float x0 = 380.f, x1 = 468.f;
    g_layer.band(x0, 43.f, x1, 58.f, [&](float, float y) { const float v = (y - 43.f) / 15.f; return LayerColor{79 + 12 * (1 - v), 74 + 12 * (1 - v), 123 + 20 * (1 - v), 1.f}; });
    { const float w = g_layer.text("Game Type", true, 6.6f, 0, 0, LayerColor{0, 0, 0, 0}, true); g_layer.text("Game Type", true, 6.6f, (x0 + x1) / 2.f - w / 2.f, 54.f, LayerColor{255, 255, 255, 1.f}); }
    for (int i = 0; i < n; i++) {
        const float y = 74.f + 18.f * float(i);
        const int t = dissidia_tagteam_room_type(macs[i]);
        g_layer.band(x0, y, x1, y + 14.f, [&](float, float yy) { const float v = (yy - y) / 14.f; return LayerColor{186 - 8 * v, 192 - 8 * v, 211 - 6 * v, 1.f}; });
        std::string tx = room_type_text(t);   // shown with the Game Type menu's words (the log keeps the short form)
        if (const size_t v = tx.find(" v "); v != std::string::npos) tx.replace(v, 3, " vs ");
        if (tx == "FFA") tx = "Free-for-all";
        const float w = g_layer.text(tx, true, 7.f, 0, 0, LayerColor{0, 0, 0, 0}, true);
        g_layer.text(tx, true, 7.f, (x0 + x1) / 2.f - w / 2.f, y + 10.6f, t < 0 ? LayerColor{110, 110, 130, 1.f} : LayerColor{40, 42, 80, 1.f});
    }
    room_title_draw(); g_layer.tag("roomlist"); g_layer.publish();
    static int last_n = -1; static int last_t = -2; const int t0 = dissidia_tagteam_room_type(macs[0]);
    if (n != last_n || t0 != last_t) { last_n = n; last_t = t0; std::fprintf(stderr, "[ONLINEMS] room list: %d room(s), first room type %s\n", n, room_type_text(t0)); }
}

// The room screen's page 2 (#232). Retail draws its ten member slots from the room record and cannot grow, so overflow
// members (docs/own-session.md "Own room design") are listed on our own page over those slots: R shows it, L or any
// other button goes back. Every copy in the room draws it.
int g_room_page = 0;
void rb_icon(uint16_t icon, bool cpu, float x, float y, float s, const char* tag = nullptr);   // below (the players screen's friend card icon)
void room_slot(int idx, float a, const std::string* name, uint16_t icon) {   // one slot in retail's place: idx 0-9 (two columns of five), number disc + bar
    const int col = idx / 5, row = idx % 5;
    const float nx = col ? 275.f : 42.f, bx0 = col ? 294.f : 62.f, bx1 = col ? 455.f : 226.f, cy = 74.f + 23.1f * float(row), y0 = cy - 8.f, y1 = cy + 8.f;
    const bool on = name != nullptr;
    g_layer.band(bx0, y0, bx1, y1, [&](float x, float y) {   // the bar: rounded ends, a white rim, lavender (a member) or pale grey (empty)
        const float r = 8.f, dx = std::min(x - bx0, bx1 - x), dy = std::fabs(y - cy), lim = dx < r ? std::sqrt(std::max(0.f, r * r - (r - dx) * (r - dx))) : r;
        const float m = std::clamp((lim - dy) * 1.5f, 0.f, 1.f); if (m <= 0.f) return LayerColor{0, 0, 0, 0};
        const float t = (y - y0) / 16.f; LayerColor c = lim - dy < 1.2f ? LayerColor{250, 250, 255, 1.f} : on ? LayerColor{214 - 24 * t, 212 - 24 * t, 236 - 16 * t, 1.f} : LayerColor{226 - 14 * t, 226 - 14 * t, 236 - 10 * t, 1.f};
        c.a = a * m; return c;
    });
    const float ncx = nx + 8.f;
    g_layer.band(ncx - 9.f, cy - 9.f, ncx + 9.f, cy + 9.f, [&](float x, float y) {   // the number disc
        const float d = std::sqrt((x - ncx) * (x - ncx) + (y - cy) * (y - cy)); const float m = std::clamp((8.6f - d) * 1.5f, 0.f, 1.f); if (m <= 0.f) return LayerColor{0, 0, 0, 0};
        const float t = (y - cy + 8.f) / 16.f; LayerColor c = d > 7.2f ? LayerColor{250, 250, 255, 1.f} : LayerColor{226 - 30 * t, 226 - 30 * t, 240 - 20 * t, 1.f}; c.a = a * m; return c;
    });
    char num[8]; std::snprintf(num, sizeof num, "%d", idx + 11);
    { const float w = g_layer.text(num, true, 8.f, 0, 0, LayerColor{0, 0, 0, 0}, true); g_layer.text(num, true, 8.f, ncx - w / 2.f, cy + 3.f, LayerColor{40, 40, 60, a}); }
    if (!on) return;
    rb_icon(icon, false, bx0 + 6.f, cy - 6.5f, 13.f);
    g_layer.text(*name, true, 7.6f, bx0 + 24.f, cy + 2.8f, LayerColor{30, 30, 50, a});
}
uint32_t room_page_tick(uint32_t raw) {   // every pad poll (menu_pad_inner): returns the pad the retail screen sees
    static const bool old = ENV_HOT("PSPRECOMP_TAGTEAM_ROOMPAGE_OLD") != nullptr;
    static uint32_t prev = 0; const uint32_t edge = raw & ~prev; prev = raw;
    if (old || !g_ram || r32(OVL_BASE) != 2 || !dissidia_tagteam_menu_mode_on()) { g_room_page = 0; return raw; }
    const bool in_room = ((psp_adhoc_matching_hosting() && g_om_done) || psp_adhoc_matching_joined()) 
        && !g_ffao_own.load() && steady_ms() - g_ffao_ps_ms > 400 && steady_ms() - g_ffao_setup_ms > 400;   // (not ffao_active(): the host's lobby beacon makes that true from the room's creation on)
    std::string names[10]; uint16_t icons[10] = {};
    const int n = in_room ? std::min(10, dissidia_tagteam_room_overflow(names, icons, 10)) : 0;
    { static int ln = -1; static std::string lk; std::string k; for (int i = 0; i < n; i++) k += (i ? ", " : "") + names[i];
      if (n != ln || k != lk) { ln = n; lk = k; if (in_room || n) std::fprintf(stderr, "[ROOMPAGE] room screen: %d member(s) past the game's ten%s%s\n", n, n ? ": " : "", k.c_str()); } }
    const int total = in_room ? dissidia_tagteam_room_count() : 0;
    { static int lt = -1; if (total != lt) { lt = total; if (in_room) std::fprintf(stderr, "[ROOMPAGE] players in the room: %d\n", total); } }
    // A member (an overflow member too) never sees retail's slots: until the start it waits on "Entered <host>'s room. Please wait while the members are finalized."
    // It gets the count inside that dialog; page 2 is the host's (the slots are his screen only).
    const bool host_screen = psp_adhoc_matching_hosting();
    if (!host_screen) {
        if (total <= 0) return raw;
        ge_draw_set_game_layer_ttl(120); g_layer.begin(std::max(2, psp_sddialog::output_scale()));
        char t[48]; std::snprintf(t, sizeof t, "Players in the room: %d", total);
        const float w = g_layer.text(t, true, 7.6f, 0, 0, LayerColor{0, 0, 0, 0}, true); g_layer.text(t, true, 7.6f, (kScrW - w) / 2.f, 172.f, LayerColor{60, 60, 110, 1.f});
        room_title_draw(); g_layer.tag("roompage"); g_layer.publish();
        return raw;
    }
    if (n <= 0) g_room_page = 0;
    if (n <= 0 && total <= 0) return raw;
    const int was = g_room_page;
    if (n > 0) { if (edge & BTN_R) g_room_page = 1; else if (edge & BTN_L) g_room_page = 0; else if (edge) g_room_page = 0; }
    if (g_room_page != was) std::fprintf(stderr, "[ROOMPAGE] page %d (%s)\n", g_room_page + 1, g_room_page ? "members 11 on" : "retail's 1-10");
    ge_draw_set_game_layer_ttl(120); g_layer.begin(std::max(2, psp_sddialog::output_scale()));
    if (g_room_page == 1) {
        g_layer.band(36.f, 62.f, 462.f, 178.f, [&](float, float y) { const float t = (y - 62.f) / 116.f; return LayerColor{238 - 10 * t, 238 - 10 * t, 246 - 6 * t, 0.97f}; });   // over retail's slots
        for (int i = 0; i < 10; i++) room_slot(i, 1.f, i < n ? &names[i] : nullptr, i < n ? icons[i] : 0);
    }
    // The pills at the right end of retail's "Customize" header (its text ends near x 385): the page key (with members past ten), then the player count left of it.
    auto pill = [&](const char* t, float x1, bool dark, float y0 = 42.f) -> float {
        const float w = g_layer.text(t, true, 6.6f, 0, 0, LayerColor{0, 0, 0, 0}, true), x0 = x1 - w - 10.f, y1 = y0 + 12.f, cy = (y0 + y1) / 2.f;
        g_layer.band(x0, y0, x1, y1, [&](float x, float y) { const float r = 6.f, dx = std::min(x - x0, x1 - x), dy = std::fabs(y - cy), lim = dx < r ? std::sqrt(std::max(0.f, r * r - (r - dx) * (r - dx))) : r;
            const float m = std::clamp((lim - dy) * 1.5f, 0.f, 1.f); return dark ? LayerColor{50, 46, 130, 0.92f * m} : LayerColor{246, 246, 252, 0.95f * m}; });
        g_layer.text(t, true, 6.6f, x0 + 5.f, cy + 2.4f, dark ? LayerColor{255, 255, 255, 1.f} : LayerColor{40, 42, 80, 1.f});
        return x0;
    };
    if (n > 0) { const std::string t = g_room_page ? "{l}  1-10" : n == 1 ? "{r}  11" : "{r}  11-" + std::to_string(10 + n); pill(dissidia::prompt_text(t).c_str(), 454.f, true); }
    if (total > 0) { char t[32]; std::snprintf(t, sizeof t, "%d player%s", total, total == 1 ? "" : "s"); pill(t, 474.f, false, 23.f); }   // (the count: the title bar's right end, under "Cancel wireless")
    room_title_draw(); g_layer.tag("roompage"); g_layer.publish();
    return n > 0 ? raw & ~(BTN_L | BTN_R) : raw;
}

// ---- The online Free-for-all players screen ----
// The single player Free-for-all screen's layout, live over the room: one row per team (every human has one team, up to
// 2 characters: MAIN and TAG-IN; CPU teams follow, up to 4 teams in all). The host edits the CPU teams (Left / Right:
// strength, Square: remove, "Add CPU team"); a member changes only his own row; the other rows are grey. A human picks
// MAIN / TAG-IN with the game's own Player Select (the setup screen under this one). The host's DONE opens the Battle
// Lobby; when it closes, the host's "go" flag (lobby byte 6 bit 3) sends everybody into Enter Battle.
int64_t g_ffao_dir_ms = 0; int g_ffao_lf = -9;
int64_t g_ffao_go_ms = 0; int g_ffao_cur = 0, g_ffao_fld = 1; bool g_ffao_lobby = false, g_ffao_started = false, g_ffao_was_ps = false, g_ffao_entered = false;
// The host's go must not be taken as a level: after a battle the host's beacon can still carry last match's go. A
// member only takes a go it has seen come on, i.e. the flag was off since this screen (re)opened (g_ffao_go_armed).
bool g_ffao_go_armed = false;
// The host's Battle Lobby (FIGHTERS, ON STAGE, tag rules) opens once when the host's players screen is first ready,
// while members pick (no busy flag). Closing it returns to the players screen; DONE opens it again before the go.
bool g_ffao_pre = false, g_ffao_pre_done = false;
bool ffao_active() {
    // The room's lobby lookup can fail for a frame while a beacon is being replaced, which would hand the client's
    // screen to the old Group Battle menu. The lobby is held for 2 s.
    static int64_t last = 0; const int64_t now = steady_ms();
    if (!onlineflow_old() && dissidia_tagteam_group_on() && dissidia_tagteam_lobby_is_ffa()) { last = now; return true; }
    return last && now - last < 2000 && !ENV_HOT("PSPRECOMP_TAGTEAM_FFAFLASH_OLD") && dissidia_tagteam_group_on();
}
// The retail setup screen keeps running under the online Teams / Free-for-all flow. While the flow is active and that
// screen is at its list or one of our dialogs is up, setup_tick draws our background so the retail list never shows.
// Retail pictures show only for the game's Player Select and loading screens.
bool propermenu_old() { static const bool v = ENV_HOT("PSPRECOMP_TAGTEAM_PROPERMENU_OLD") != nullptr; return v; }
// what covers the retail setup screen now: set at every publish / clear of the flow's layers; setup_tick checks it ([PROPERMENU] lines: tagteam_test mp_proper_menu)
struct PropCov { bool on = false; int64_t t = 0; int ttl = 0; int64_t seen = 0; } g_propcov;
void prop_mark(bool cover, int ttl) { g_propcov.on = cover; g_propcov.t = steady_ms(); g_propcov.ttl = ttl; }
void prop_check() {   // the previous frame: the retail list ran under the flow with none of our pictures over it
    const int64_t now = steady_ms(); if (!ffao_active() || !g_ffao_list.load() || now - g_ffao_setup_ms > 100) return;   // (the last frame was a setup screen frame at its list: not the game's Player Select, whose frames do not run this tick)
    if (g_propcov.on && now - g_propcov.t < g_propcov.ttl) return;
    static int64_t lg = 0; g_propcov.seen++; if (now - lg > 400) { lg = now; std::fprintf(stderr, "[PROPERMENU] the retail setup screen was on screen under the online flow (%lld frame(s) so far)\n", static_cast<long long>(g_propcov.seen)); }
}
bool propermenu_cover() { return !propermenu_old() && !ENV_HOT("PSPRECOMP_TAGTEAM_FFAFLASH_OLD") && ffao_active() && !g_ffao_own.load(std::memory_order_relaxed) && (g_dlg_open.load() || g_ffao_list.load()); }
void ffao_off(const char* why, bool keep = false) {   // keep: one of our screens takes over (the Battle Lobby): the last picture stays until it publishes
    leavedlg_close("closed: the players screen is gone"); g_leave_room.store(false);
    if (g_ffao_own.exchange(false)) { const bool k = keep && !propermenu_old(); std::fprintf(stderr, "[FFAFLASH] the players screen let go of the setup screen: %s%s\n", why, k ? " (its picture stays until ours replaces it)" : ""); if (!k) { g_layer.clear(); prop_mark(false, 0); } } }   // (the layer lives 1 s: when the screen lets go it goes at once)
struct FfaoRow { int x[3] = {}, xj[3] = {}; int kind = 0; int main = 0, tag = 0, main_row = -1, tag_row = -1, nrows = 0, party = -1, job = 0, job_tag = 0; bool local = false, host = false, ready = false; char name[32] = {}; uint8_t team = 0xFF; uint16_t icon = 0; uint8_t mac[6] = {}; };   // kind 0 human, 1 CPU, 2 add, 3 done
uint8_t g_ffao_cpu_job[4] = {0, 0, 0, 0}; bool g_ffao_cpu_job_set = false;
uint8_t ffao_row_job(int party, int row) { return std::min<int>(15, g_ram[psp_off((0x09B6E056u + 58u * uint32_t(party) + 6u * uint32_t(row) + 2u))]); }
// The team of players screen row p (humans first in seat order, then the CPU rows): a human's own pick (unpicked: seat
// % 2), a CPU row's from the host's lobby.
int ffao_row_team(const FfaoRow* rows, int n, int p) {
    int h = 0; for (int i = 0; i < n; i++) if (rows[i].kind == 0) h++;
    if (p < 0 || p >= n) return 0;
    if (rows[p].kind == 0) return rows[p].team < 4 ? rows[p].team : (p & 1);
    return dissidia_tagteam_cpu_row_team(p - h);
}
int row_local(const FfaoRow* rows, int n, int p) {   // split screen: the local player (1..3) who gets the fighter of CPU row p, -1 = the CPU keeps it
    if (!g_sps_on || rows[p].kind != 1 || dissidia_split_local_players() < 2) return -1;
    const bool tp = dissidia_tagteam_lobby_teamplay(); int own = 0; while (own < n && !(rows[own].kind == 0 && rows[own].local)) own++;
    const int mt = tp && own < n ? ffao_row_team(rows, n, own) : 0, t = tp ? ffao_row_team(rows, n, p) : 0; int k = 0;
    for (int i = 0; i < p; i++) if (rows[i].kind == 1 && (!tp || ffao_row_team(rows, n, i) == t)) k++;
    return dissidia_split_cpu_player(tp ? (t == mt ? 0 : 1) : -1, k);
}
// The team budget of the players screen's rows (tagteam.cpp team_budget: humans keep their main, CPU rows take what is
// left of their team).
struct FfaoBud { int hard[8] = {}, used[8] = {}, cpu[12] = {}; int m = 0; bool on = false; };
FfaoBud ffao_bud(const FfaoRow* rows, int n, const uint8_t* cap = nullptr) {   // cap: the CPU rows' caps (nullptr: the CPU edits' table when they apply)
    FfaoBud b; b.on = dissidia_tagteam_budget_on(); b.m = dissidia_tagteam_lobby_fpp(); if (!b.on) return b;
    int hn[16], ht[16], ct[12], nh = 0, nc = 0;
    for (int i = 0; i < n; i++) { const int t = ffao_row_team(rows, n, i);
        if (rows[i].kind == 0 && nh < 16) { int c = 1 + (rows[i].tag ? 1 : 0); for (int q = 0; q < 3; q++) if (rows[i].x[q]) c++; hn[nh] = c; ht[nh++] = t; }
        else if (rows[i].kind == 1 && nc < 12) ct[nc++] = t; }
    if (!cap && dissidia_tagteam_cpuedit_on()) cap = dissidia_tagteam_cpuedit().cap;
    dissidia_tagteam_team_budget(b.m, hn, ht, nh, ct, nc, b.hard, b.used, b.cpu, cap); return b;
}
bool sps_one_each() { return g_sps_on && dissidia_tagteam_lobby_preset() && dissidia_tagteam_lobby_fpp() == 1; }   // offline, FIGHTERS 1 / TAG-IN Off: nobody has a second fighter
int ffao_rows_all(FfaoRow* out, uint8_t L[10], int* humans);
int ffao_rows(FfaoRow* out, uint8_t L[10], int* humans) {
    const int n = ffao_rows_all(out, L, humans);
    if (sps_one_each()) for (int i = 0; i < n; i++) { out[i].tag = 0; out[i].job_tag = 0; for (int q = 0; q < 3; q++) out[i].x[q] = 0; }
    return n;
}
int ffao_rows_all(FfaoRow* out, uint8_t L[10], int* humans) {
    static const bool sb_old = ENV_HOT("PSPRECOMP_TAGTEAM_SEATSBEACON_OLD") != nullptr;
    LobbyRow lr[16]; const int hr = dissidia_tagteam_lobby_roster(lr); int n = 0;
    g_ffa_humans.store(ffaqueue_old() || dissidia_tagteam_lobby_sp() ? 0 : std::min(hr, 16), std::memory_order_relaxed);
    const int h = std::min(sb_old ? 4 : ffa_seats_max(), hr);
    for (int i = 0; i < h; i++) {
        FfaoRow& r = out[n++]; r = FfaoRow{}; r.kind = 0; r.local = lr[i].local; r.host = lr[i].host; std::memcpy(r.mac, lr[i].mac, 6); r.nrows = lr[i].n; r.party = lr[i].party; std::snprintf(r.name, 32, "%s", lr[i].name);
        int k = 0; for (int b = 0; b < 5; b++) if ((lr[i].own_mask >> b) & 1) { if (k == 0) { r.main_row = b; r.main = lr[i].regs[b]; } else if (k == 1) { r.tag_row = b; r.tag = lr[i].regs[b]; } k++; }
        if (r.local && g_sps_on && dissidia_tagteam_lobby_sp()) { r.main_row = r.tag_row = r.party = -1; r.main = lr[i].pick_main; r.tag = lr[i].pick_tag; }   // offline: no setup screen rows, the picks only
        if (!sb_old && r.main == 0 && lr[i].pick_main) { r.main = lr[i].pick_main; if (lr[i].pick_tag && r.tag == 0) r.tag = lr[i].pick_tag; }
        // A party column holds five rows: the third player's tag-in of a column gets none and lives in his beacon only.
        if (static const bool rl_old = ENV_HOT("PSPRECOMP_TAGTEAM_ROWLESS_OLD") != nullptr; !rl_old && r.tag == 0 && r.main && r.main == lr[i].pick_main && lr[i].pick_tag) {
            r.tag = lr[i].pick_tag; static std::map<std::string, int> said; if (int& q = said[r.name]; q != r.tag) { q = r.tag; std::fprintf(stderr, "[ROWLESS] players screen: %s's tag-in char %d has no row, taken from the beacon\n", r.name, r.tag); } }
        // No tag-in picked: the second own row is a 3RD+ pick. It comes and goes with the team mates' picks (five rows a party) and is no tag-in: taken for one it cleared this player's READY.
        if (static const bool xt_old = ENV_HOT("PSPRECOMP_TAGTEAM_XASTAG_OLD") != nullptr; !xt_old && r.tag && !lr[i].pick_tag && (r.tag == lr[i].xp[0] || r.tag == lr[i].xp[1] || r.tag == lr[i].xp[2])) { r.tag = 0; r.tag_row = -1; }
        for (int q = 0; q < 3; q++) { r.x[q] = lr[i].xp[q]; r.xj[q] = lr[i].xj[q] & 15; }
        r.ready = lr[i].ready; r.job = lr[i].job; r.job_tag = lr[i].job_tag; r.team = lr[i].team; r.icon = lr[i].icon;   // the others' jobs come in their beacons (live); his own are read from his row table entries (byte 2: the game carries them into the battle's team record)
        if (r.local && (r.party == 0 || r.party == 1)) {
            if (r.main_row >= 0) r.job = ffao_row_job(r.party, r.main_row);
            if (r.tag_row >= 0) r.job_tag = ffao_row_job(r.party, r.tag_row);
            dissidia_tagteam_set_my_job(r.job, r.job_tag);
        }
    }
    uint8_t l[10] = {3, 4, 0, 5, 0, 0, 0, 0, 0, 1}; dissidia_tagteam_lobby_get(l); std::memcpy(L, l, 10);
    const int T = std::clamp<int>(l[1], 2, ffa_seats_max()), c = l[2] ? std::min(12, std::max(0, T - h)) : 0;
    uint8_t cj[4]; if (dissidia_tagteam_lobby_editable()) std::memcpy(cj, g_ffao_cpu_job, 4); else dissidia_tagteam_get_cpu_jobs(cj);
    uint8_t pm[12], pt[12], px[3][12]; { int hc[24]; int k = 0; for (int i = 0; i < n && k < 20; i++) { if (out[i].main) hc[k++] = out[i].main; if (out[i].tag) hc[k++] = out[i].tag; for (int q = 0; q < 3; q++) if (out[i].x[q]) hc[k++] = out[i].x[q]; } dissidia_tagteam_cpu_plan_menu(hc, k, pm, pt, px, c); }
    for (int i = 0; i < c && n < ffa_seats_max(); i++) { FfaoRow& r = out[n++]; r = FfaoRow{}; r.kind = 1; const uint8_t rj = dissidia_tagteam_cpu_row_job(i, cj); r.job = rj & 15; r.job_tag = rj >> 4; if (i < 12) { r.main = pm[i]; r.tag = pt[i]; if (!partypanel_old_menu()) for (int q = 0; q < 3 && q + 3 <= dissidia_tagteam_lobby_fpp(); q++) { r.x[q] = px[q][i]; r.xj[q] = rj >> 4; } } }   // CPU picks 3.. are planned like the tag-in and share its job
    if (dissidia_tagteam_cpuedit_on()) { const CpuEdits& E = dissidia_tagteam_cpuedit(); int ci = 0;
        for (int i = 0; i < n; i++) if (out[i].kind == 1) { if (ci < 12) for (int q = 0; q < 5; q++) if (E.job[ci][q] & 16) { const int j = E.job[ci][q] & 15; if (q == 0) out[i].job = j; else if (q == 1) out[i].job_tag = j; else out[i].xj[q - 2] = j; } ci++; } }
    if (dissidia_tagteam_budget_on()) { const FfaoBud bd = ffao_bud(out, n); int ci = 0; for (int i = 0; i < n; i++) if (out[i].kind == 1) { const int cnt = ci < 12 ? bd.cpu[ci] : 1; if (cnt < 2) out[i].tag = 0; for (int q = 0; q < 3; q++) if (cnt < 3 + q) out[i].x[q] = 0; ci++; } }   // (the CPU row shows as many fighters as its team's budget leaves it)
    if (static const bool lg = ENV_HOT("PSPRECOMP_TAGTEAM_LOG") != nullptr; lg) {   // the CPU fighters' jobs this screen shows, char:job (mp_cpu_jobs12 compares the battle's)
        std::string o; for (int i = 0; i < n; i++) if (out[i].kind == 1) { char t[64]; std::snprintf(t, sizeof t, " %d:%d", out[i].main, out[i].job); o += t; if (out[i].tag) { std::snprintf(t, sizeof t, " %d:%d", out[i].tag, out[i].job_tag); o += t; } for (int q = 0; q < 3; q++) if (out[i].x[q]) { std::snprintf(t, sizeof t, " %d:%d", out[i].x[q], out[i].xj[q]); o += t; } o += " |"; }
        static std::string last; if (o != last) { last = o; std::fprintf(stderr, "[CPUJOB] players screen CPU fighters' jobs (char:job, | = next row):%s\n", o.c_str()); } }
    if (dissidia_tagteam_budget_on()) { std::string cl; for (int i = 0; i < n; i++) if (out[i].kind == 1) { char t[16]; std::snprintf(t, sizeof t, "%s%d", cl.empty() ? "" : " ", 1 + (out[i].tag ? 1 : 0) + (out[i].x[0] ? 1 : 0) + (out[i].x[1] ? 1 : 0) + (out[i].x[2] ? 1 : 0)); cl += t; }
        static std::string lastc; if (cl != lastc) { lastc = cl; std::fprintf(stderr, "[FIGHTERS] CPU rows' fighters (team budget %d): %s\n", dissidia_tagteam_lobby_fpp(), cl.c_str()); } }
    { std::string ln; for (int i = 0; i < c && i < 12; i++) { char t[24]; std::snprintf(t, sizeof t, "%s%d/%d", i ? " " : "", pm[i], pt[i]); ln += t; if (!partypanel_old_menu()) for (int q = 0; q < 3 && q + 3 <= dissidia_tagteam_lobby_fpp(); q++) { std::snprintf(t, sizeof t, "/%d", px[q][i]); ln += t; } }   /* (FIGHTERS: main/tag-in/3rd/4th/5th) */ static std::string last; if (c > 0 && ln != last && pm[0]) { last = ln; std::fprintf(stderr, "[CPUPLAN] players screen CPU rows (main/tag-in): %s\n", ln.c_str()); } }
    if (humans) *humans = h;
    return n;
}
int ffao_fpp_floor() {   // the biggest team's members (humans + CPU rows): FIGHTERS is a team total from 3 up and never goes below that
    FfaoRow rows[16]; uint8_t L[10]; int h = 0; const int n = ffao_rows(rows, L, &h); int cnt[8] = {}, mx = 0;
    for (int i = 0; i < n; i++) mx = std::max(mx, ++cnt[std::clamp(ffao_row_team(rows, n, i), 0, 7)]);
    return std::min(mx, 5);
}
uint32_t g_ffao_rsig = 0;
uint32_t ffao_my_sig(const FfaoRow* rows, int n) { for (int i = 0; i < n; i++) if (rows[i].kind == 0 && rows[i].local) return static_cast<uint32_t>(rows[i].main | rows[i].tag << 8 | (rows[i].job & 15) << 16 | (rows[i].job_tag & 15) << 20) | 0x80000000u; return 0; }
void ffao_set_job(const FfaoRow& r, bool tag, int job) {   // the job of ONE fighter (his main row or his tag-in row): byte 2 of the setup screen's row table entry
    if (g_sps_on && dissidia_tagteam_lobby_sp()) { dissidia_tagteam_set_my_job(tag ? r.job : (job & 15), tag ? (job & 15) : r.job_tag); return; }
    const int row = tag ? r.tag_row : r.main_row;
    if (row < 0 && tag && r.tag && dissidia_tagteam_ffaroster_on()) { dissidia_tagteam_set_my_job(r.job, job & 15); return; }   // (his tag-in has no row)
    if ((r.party != 0 && r.party != 1) || row < 0 || row >= 5) return;
    gw_b(g_ram, psp_off((0x09B6E056u + 58u * uint32_t(r.party) + 6u * uint32_t(row) + 2u))) = static_cast<uint8_t>(job & 15);
    if (dissidia_tagteam_ffaroster_on()) dissidia_tagteam_set_my_job(tag ? r.job : (job & 15), tag ? (job & 15) : r.job_tag);   // FFAROSTER: the layout writes byte 2 from the beacon's jobs every frame
    std::fprintf(stderr, "[ONLINEMS] free-for-all: JOB of the %s: %s\n", tag ? "tag-in" : "main", kFfaoJob[job & 15]);
}
// a Free-for-all of five fighters was skipped (ADD CPU TEAM added two CPUs to reach six). Now only the Teams mode skips
// five.
bool five_skipped() { static const bool o = ENV_HOT("PSPRECOMP_TAGTEAM_FFA5_OLD") != nullptr; return o || dissidia_tagteam_lobby_teamplay(); }
void ffao_set_cpus(uint8_t L[10], int humans, int c) {   // the host's CPU team count: the lobby's team count and CPU fill (the battle fills the free places with CPU teams)
    c = std::clamp(c, 0, std::min(12, ffa_seats_max() - humans)); L[2] = c > 0;   /* at most 12 CPU rows: their teams / plans hold 12 */ L[1] = static_cast<uint8_t>(c > 0 ? humans + c : 4); L[0] = 3; dissidia_tagteam_lobby_set(L);
}
// A row that is not mine shows only the level the lobby's party table has for it (none before the exchange), never this
// machine's save.
std::string ffao_lv_suffix(int ch, bool mine, const uint8_t* mac) { static const bool o = ENV_HOT("PSPRECOMP_TAGTEAM_LVOWN_OLD") != nullptr; const int lv = ENV_HOT("PSPRECOMP_TAGTEAM_FFALV_OFF") ? 0 : dissidia_tagteam_char_level_of(ch, mine || o, mac);
    if (ch > 0 && ch < 64) { static std::set<std::string> said; char k[64]; std::snprintf(k, sizeof k, "%02x%02x%02x char %d: Lv %d", mac ? mac[3] : 0, mac ? mac[4] : 0, mac ? mac[5] : 0, ch, lv);
        if (said.insert(k).second) std::fprintf(stderr, "[FFALV] row %s (%s)\n", k, mine ? "mine, own save" : "another player's, his beacon"); }
    if (!mine && !o && ch > 0 && ch < 64) { static uint64_t said = 0; const int sv = dissidia_tagteam_char_level(ch, true); if (sv != lv && !((said >> ch) & 1u)) { said |= 1ull << ch; std::fprintf(stderr, "[FFALV] char %d on another player's row: Lv %d, not this machine's save level %d\n", ch, lv, sv); } }
    return lv > 0 ? "  Lv" + std::to_string(lv) : std::string(); }   // the fighter's (adjusted) level, live like the other columns
// ---- The players screen as retail Group Battle plates: rows grouped by team (Teams mode) under a team ribbon, each
// row sliding to its new place when its team changes; a player's friend card icon and name, each fighter's face strip;
// the rows this copy may edit glow. PSPRECOMP_TAGTEAM_ROSTERB_OLD=1: the plain list.
bool rosterb_old() { static const bool v = ENV_HOT("PSPRECOMP_TAGTEAM_ROSTERB_OLD") != nullptr; return v; }
bool rosterb_on() { return look_new() && !rosterb_old(); }
// From 3 fighters up the TAG-IN column is a PARTY cell (mini faces, n / cap) and Cross opens the party panel with one
// slot per fighter. Team 1 vs 1 puts each player on their own team, so the TEAM pill, field 6 and the team verb are
// absent.
bool team_locked() { static const bool o = ENV_HOT("PSPRECOMP_TAGTEAM_TEAMLOCK1_OLD") != nullptr; return !o && dissidia_tagteam_lobby_preset() == 1; }
bool partypanel_on() { return !partypanel_old_menu() && rosterb_on() && dissidia_tagteam_lobby_teamplay() && dissidia_tagteam_lobby_fpp() >= 3; }
bool cpupick_on() { return partypanel_on() || (!partypanel_old_menu() && rosterb_on() && !dissidia_tagteam_ffacpupick_old()); }   // the CPU rows' fighters can be picked: from the party panel, or (Free-for-all, FIGHTERS below 3) from the grid alone
struct PartyPanel { bool open = false; int row = -1, slot = 0; } g_pp;
bool g_pp_pick = false;   // a Cross from the panel (or a test verb): the pick opens the Player Select, never the job drawer
int pp_slot_ch(const FfaoRow& r, int s) { return s == 0 ? r.main : s == 1 ? r.tag : r.x[s - 2]; }
int pp_slot_job(const FfaoRow& r, int s) { return (s == 0 ? r.job : s == 1 ? r.job_tag : r.xj[s - 2]) & 15; }
int pp_filled(const FfaoRow& r) { int c = 0; for (int s = 0; s < 5; s++) if (pp_slot_ch(r, s)) c++; return c; }
int pp_room(const FfaoBud& b, int team) { return std::max(0, b.m - b.hard[std::clamp(team, 0, 7)]); }   // fighters the team can still take (CPU rows give theirs back)
int pp_cap(const FfaoRow& r, const FfaoBud& b, int team) {   // slots the row shows: what it has, and what its team's budget still allows a human
    int hi = 1; for (int s = 0; s < 5; s++) if (pp_slot_ch(r, s)) hi = s + 1;
    if (r.kind != 0) return hi;
    return std::clamp(std::max(hi, std::max(1, pp_filled(r)) + pp_room(b, team)), 1, std::min(5, std::max(b.m, hi)));
}
// the display order: by team in the Teams mode (then seat order), seat order otherwise
std::vector<int> ffao_display_order(const FfaoRow* rows, int n) {
    std::vector<int> o; for (int i = 0; i < n; i++) o.push_back(i);
    if (rosterb_on() && dissidia_tagteam_lobby_teamplay()) std::stable_sort(o.begin(), o.end(), [&](int a, int b) { return ffao_row_team(rows, n, a) < ffao_row_team(rows, n, b); });
    return o;
}
struct RbAnim { float y[16] = {}; bool have[16] = {}; int64_t born[16] = {}; int64_t last = 0; float scroll = 0.f; } g_rb;
// Where a crop of `sw` of the strip's 96 px starts. The face sits at a different place in every strip, so the crop is
// centred on the middle between hair and chin, read off the disc's strips (PSPRECOMP_TAGTEAM_FACEDUMP); a strip not in
// the table (a mod) uses the middle.
int face_start(int ch, int sw) {
    static const std::map<std::string, int> kFaceX = {
        {"one100", 25}, {"one200", 30}, {"two100", 33}, {"two200", 40}, {"thr100", 27}, {"thr200", 28}, {"for100", 29}, {"for110", 32}, {"for200", 33},
        {"fiv100", 32}, {"fiv200", 38}, {"six100", 25}, {"six200", 33}, {"sev100", 33}, {"sev200", 45}, {"eht100", 28}, {"eht200", 46}, {"nin100", 26},
        {"nin200", 46}, {"ten100", 29}, {"ten200", 50}, {"gst100", 30}, {"gst200", 47}, {"org200", 38}, {"fiv210", 41}, {"sev110", 32}, {"eht110", 37},
        {"ten110", 29}, {"gst110", 34}, {"gst120", 31}, {"gst130", 30}, {"org210", 29}, {"sev120", 32}};
    static const bool old = ENV_HOT("PSPRECOMP_TAGTEAM_FACEX_OLD") != nullptr;
    int s = (96 - sw) / 2;
    if (!old && sw < 96) { const auto it = kFaceX.find(dissidia_tagteam_face_code(ch)); if (it != kFaceX.end()) s = std::clamp(it->second - sw / 2, 0, 96 - sw); }
    return s;
}
void rb_face(int ch, float x, float y, float w, float h, float a = 1.f) {   // a fighter's face strip (the Group Battle row art), a soft "?" plate without one
    const dissidia::GimImage* f = ch > 0 ? dissidia_face_strip(dissidia_tagteam_face_code(ch), false) : nullptr;
    if (static bool dumped = false; !dumped) if (const char* dd = ENV_HOT("PSPRECOMP_TAGTEAM_FACEDUMP")) { dumped = true;   // test aid: every character's face strip as a .ppm (char id, face code)
        for (int c = 1; c <= 0x3F; c++) if (const dissidia::GimImage* g = dissidia_face_strip(dissidia_tagteam_face_code(c), false); g && g->w > 0) {
            char fn[512]; std::snprintf(fn, sizeof fn, "%s/face_%02d_%s.ppm", dd, c, dissidia_tagteam_face_code(c).c_str());
            if (FILE* fp = std::fopen(fn, "wb")) { std::fprintf(fp, "P6 %d %d 255\n", g->w, g->h); for (int i = 0; i < g->w * g->h; i++) std::fwrite(&g->rgba[static_cast<size_t>(i)], 1, 3, fp); std::fclose(fp); } } }
    // A box narrower than the strip's 96:26 shows the strip's middle part at its own shape instead of squeezing the
    // whole strip.
    static const bool crop_old = ENV_HOT("PSPRECOMP_TAGTEAM_FACECROP_OLD") != nullptr;
    int sw = 96; if (!crop_old && h > 0.f && w / h < 96.f / 26.f) sw = std::max(8, static_cast<int>(26.f * w / h + 0.5f));
    auto start = [&](int c) { return face_start(c, sw); };
    const int sx = start(ch);
    if (static bool logged = false; !logged && sw < 96 && ENV_HOT("PSPRECOMP_TAGTEAM_LOG")) { logged = true; std::string q;   // [FACECROP]: every character's window for this box
        for (int c = 1; c <= 33; c++) { char b[40]; std::snprintf(b, sizeof b, " %d:%s:%d", c, dissidia_tagteam_face_code(c).c_str(), start(c)); q += b; }
        std::fprintf(stderr, "[FACECROP] %d of 96 px across, start per char (char:strip:x):%s\n", sw, q.c_str()); }
    if (f && f->w >= 96) { g_layer.image(f->rgba.data(), f->w, f->h, sx, 0, sw, 26, x, y, w, h, a); return; }
    g_layer.band(x, y, x + w, y + h, [&](float xx, float yy) { const float t = (yy - y) / h; return LayerColor{150 - 30 * t, 152 - 30 * t, 200 - 20 * t, 0.55f * a}; });
    g_layer.text("?", true, h * 0.55f, x + w / 2.f - h * 0.15f, y + h * 0.78f, LayerColor{255, 255, 255, 0.9f * a});
}
void rb_icon(uint16_t icon, bool cpu, float x, float y, float s, const char* tag) {   // the friend card icon (a CPU: a badge)
    g_layer.band(x - 1.f, y - 1.f, x + s + 1.f, y + s + 1.f, [&](float, float) { return LayerColor{40, 36, 120, 1.f}; });
    const dissidia::GimImage* im = (!cpu && icon) ? dissidia_user_icon(icon) : nullptr;
    if (im) { g_layer.image(im->rgba.data(), im->w, im->h, 0, 0, im->w, im->h, x, y, s, s, 1.f); return; }
    g_layer.band(x, y, x + s, y + s, [&](float, float yy) { const float t = (yy - y) / s; return cpu ? LayerColor{90 - 30 * t, 96 - 30 * t, 120 - 30 * t, 1.f} : LayerColor{210 - 40 * t, 214 - 40 * t, 245 - 30 * t, 1.f}; });
    const char* t = tag ? tag : cpu ? "CPU" : "?"; const float em = tag ? s * 0.42f : cpu ? s * 0.3f : s * 0.55f, w = g_layer.text(t, true, em, 0, 0, LayerColor{0, 0, 0, 0}, true);
    g_layer.text(t, true, em, x + (s - w) / 2.f, y + s * 0.5f + em * 0.36f, LayerColor{255, 255, 255, 1.f});
}
void rb_pill(float x0, float x1, float y, float h, const std::string& t, bool sel, bool live, bool grey, const LayerColor* tint = nullptr) {   // a small value pill (a job, a team)
    const float r = h * 0.5f;
    g_layer.band(x0, y, x1, y + h, [&](float x, float yy) {
        const float dx = std::min(x - x0, x1 - x), cy = y + r, dy = std::fabs(yy - cy), lim = dx < r ? std::sqrt(std::max(0.f, r * r - (r - dx) * (r - dx))) : r;
        const float m = std::clamp((lim - dy) * 1.5f, 0.f, 1.f); if (m <= 0.f) return LayerColor{0, 0, 0, 0};
        const float t = (yy - y) / h; const bool rim = lim - dy < 0.8f;
        LayerColor c = tint ? LayerColor{tint->r + 30 * (1 - t), tint->g + 30 * (1 - t), tint->b + 20 * (1 - t), 1.f}
                     : sel ? LayerColor{96 - 50 * t, 88 - 54 * t, 255 - 65 * t, 1.f} : grey ? LayerColor{222 - 20 * t, 222 - 20 * t, 232 - 16 * t, 1.f} : LayerColor{236 - 30 * t, 238 - 30 * t, 255 - 18 * t, 1.f};
        if (rim) c = tint ? LayerColor{tint->r * 0.6f, tint->g * 0.6f, tint->b * 0.6f, 1.f} : sel ? LayerColor{20, 16, 110, 1.f} : LayerColor{150, 152, 200, 1.f};
        c.a *= m; return c;
    });
    float em = h * 0.62f; const float mw = x1 - x0 - h; float w = g_layer.text(t, true, em, 0, 0, LayerColor{0, 0, 0, 0}, true); if (w > mw) { em *= mw / w; w = mw; }
    const LayerColor tc = (sel || tint) ? LayerColor{255, 255, 255, 1.f} : grey ? LayerColor{140, 140, 160, 1.f} : live ? LayerColor{40, 42, 110, 1.f} : LayerColor{70, 72, 100, 1.f};
    g_layer.text(t, true, em, (x0 + x1 - w) / 2.f, y + h * 0.5f + em * 0.36f, tc);
}
// ---- (FIGHTERS): the party cell of a row, the party panel and the host's settings strip ----
void pp_box(float x0, float y0, float x1, float y1, float r, LayerColor fill, LayerColor rim) {   // a rounded box with a 1 px rim
    g_layer.band(x0, y0, x1, y1, [&](float x, float y) {
        const float dx = std::min(x - x0, x1 - x), dy = std::min(y - y0, y1 - y); float e = std::min(dx, dy);
        if (dx < r && dy < r) { const float cx = r - dx, cy = r - dy; e = r - std::sqrt(cx * cx + cy * cy); }
        if (e < 0.f) return LayerColor{0, 0, 0, 0};
        LayerColor c = e < 1.f ? rim : fill; c.a *= std::clamp(e * 2.f, 0.f, 1.f); return c; });
}
void pp_face(int ch, float x, float y, float w, float h, bool empty_plus, bool strong) {   // a fighter's face (never squeezed), a plate with "+" when empty
    const dissidia::GimImage* f = ch > 0 ? dissidia_face_strip(dissidia_tagteam_face_code(ch), false) : nullptr;
    if (f && f->w >= 96) { const int sw = std::clamp(int(26.f * w / h + 0.5f), 12, 96); g_layer.image(f->rgba.data(), f->w, f->h, face_start(ch, sw), 0, sw, 26, x, y, w, h, 1.f); return; }
    g_layer.band(x, y, x + w, y + h, [&](float, float) { return LayerColor{200, 204, 225, strong ? 0.95f : 0.55f}; });
    if (empty_plus) { const float tw = g_layer.text("+", true, h * 0.55f, 0, 0, LayerColor{0, 0, 0, 0}, true); g_layer.text("+", true, h * 0.55f, x + (w - tw) / 2.f, y + h * 0.5f + h * 0.2f, LayerColor{110, 114, 160, 1.f}); }
}
// the PARTY cell of a row (the TAG-IN column): the tag-in and the picks 3.. as mini faces, "PARTY n / cap" and a ">"
void pp_cell(const FfaoRow& r, int team, const FfaoBud& bud, bool sel, float x0, float x1, float y, float h) {
    const int cap = pp_cap(r, bud, team), n = pp_filled(r), ns = std::max(0, cap - 1);
    if (sel) la_plate(x0 - 2.f, x1, y + 1.5f, h - 3.f, 1, 4.f);
    const float fh = h - 6.f; float fw = std::min(fh * 24.f / 17.f, (x1 - x0 - 58.f) / std::max(1, ns) - 3.f); fw = std::max(fw, 8.f);
    float x = x0 + 2.f;
    for (int i = 0; i < ns; i++, x += fw + 3.f) pp_face(pp_slot_ch(r, 1 + i), x, y + 3.f, fw, fh, true, r.kind == 0 && r.local);
    const LayerColor tc = sel ? LayerColor{255, 255, 255, 1.f} : LayerColor{110, 114, 160, 1.f}, nc = sel ? LayerColor{255, 255, 255, 1.f} : LayerColor{30, 32, 70, 1.f};
    g_layer.text("PARTY", true, 5.0f, x + 2.f, y + h * 0.40f, tc);
    g_layer.text(std::to_string(n) + " / " + std::to_string(cap), true, 6.6f, x + 2.f, y + h * 0.86f, nc);
    g_layer.text(">", true, 8.f, x1 - 9.f, y + h * 0.5f + 3.f, tc);
}
// the host's settings, at the top right for everybody: fighters used / limit of every team, ON STAGE and the tag-in rules
void pp_strip(const FfaoRow* rows, int n, const FfaoBud& bud) {
    const float xr = 474.f, room = 214.f; const LayerColor none{0, 0, 0, 0};
    bool seen[6] = {}; std::vector<int> ts; for (int i = 0; i < n; i++) { const int t = std::clamp(ffao_row_team(rows, n, i), 0, 5); if (!seen[t]) { seen[t] = true; ts.push_back(t); } }
    std::sort(ts.begin(), ts.end());
    struct Part { std::string s; LayerColor c; float w; };
    std::vector<Part> parts{{"FIGHTERS PER TEAM  " + std::to_string(bud.m), LayerColor{60, 64, 140, 1.f}, 0.f}};
    for (int t : ts) { const LayerColor c = kTeamCol[t]; parts.push_back({std::string("TEAM ") + kTeamLetter[t] + " " + std::to_string(bud.used[t]) + "/" + std::to_string(bud.m), LayerColor{c.r * 0.8f, c.g * 0.8f, c.b * 0.8f, 1.f}, 0.f}); }
    auto width = [&](float em) { float w = 0; for (Part& q : parts) { q.w = g_layer.text(q.s, true, em, 0, 0, none, true); w += q.w + 8.f; } return w - 8.f; };
    float em = 6.2f; float w = width(em); if (w > room) { em = std::max(5.4f, em * room / w); w = width(em); } if (w > room) { parts.resize(1); em = 6.2f; w = width(em); }
    float x = xr - w; for (const Part& q : parts) { g_layer.text(q.s, true, em, x, 14.f, q.c); x += q.w + 8.f; }
    const int sc = dissidia_tagteam_lobby_stagecap(), tr = dissidia_tagteam_lobby_tagrule(), cd = dissidia_tagteam_tagrule_cd_secs(tr);
    std::string l2 = std::string("ON STAGE ") + (sc ? std::to_string(sc) : std::string("everyone")) + "   TAG-IN " + ((tr & 1) ? "KO only" : "menu + KO") + "   COOLDOWN " + (cd ? std::to_string(cd) + " s" : std::string("off")) + "   " + ((tr & 32) ? "any time" : "neutral only");
    const float room2 = 330.f;   // (line 2 sits below the subtitle: it may reach as far left as the title)
    float e2 = 6.0f, w2 = g_layer.text(l2, true, e2, 0, 0, none, true);
    if (w2 > room2) { e2 = std::max(5.4f, e2 * room2 / w2); w2 = g_layer.text(l2, true, e2, 0, 0, none, true); }
    if (w2 > room2) { l2 = std::string("STAGE ") + (sc ? std::to_string(sc) : std::string("all")) + "  TAG " + ((tr & 1) ? "KO" : "menu+KO") + "  CD " + (cd ? std::to_string(cd) + "s" : std::string("off")) + "  " + ((tr & 32) ? "any time" : "neutral"); w2 = g_layer.text(l2, true, e2, 0, 0, none, true); }
    g_layer.text(l2, true, e2, xr - w2, 26.f, LayerColor{90, 94, 150, 1.f});
}
bool ce_can_edit(const FfaoRow* rows, int n, bool host, int row);   // below
int pp_cpu_cap(const FfaoRow& r, const FfaoBud& b, int team) { const int f = std::max(1, pp_filled(r)); if (!b.on) return f; return std::min(5, f + ((b.used[std::clamp(team, 0, 7)] < b.m && f < 5) ? 1 : 0)); }   // an editable CPU row: its fighters and a "+" while its team has a place
void pp_draw(bool host, const FfaoRow* rows, int n, const uint8_t L[10], const FfaoBud& bud) {
    if (!g_pp.open || g_pp.row < 0 || g_pp.row >= n) return;
    const FfaoRow& r = rows[g_pp.row]; const bool human = r.kind == 0, mine = human && r.local, cpued = !human && ce_can_edit(rows, n, host, g_pp.row), live = mine || cpued;
    const int tm = std::clamp(ffao_row_team(rows, n, g_pp.row), 0, 5); const LayerColor tc = kTeamCol[tm];
    g_layer.band(0.f, 32.f, kScrW, 246.f, [&](float, float) { return LayerColor{20, 22, 60, 0.5f}; });
    const float px0 = 82.f, px1 = 398.f, py0 = 40.f, py1 = 236.f;
    pp_box(px0 + 2.f, py0 + 3.f, px1 + 2.f, py1 + 3.f, 6.f, LayerColor{0, 0, 30, 0.35f}, LayerColor{0, 0, 30, 0.35f});
    pp_box(px0, py0, px1, py1, 6.f, LayerColor{244, 245, 252, 1.f}, LayerColor{150, 154, 210, 1.f});
    g_layer.band(px0 + 1.f, py0 + 6.f, px0 + 134.f, py0 + 22.f, [&](float x, float y) { const float edge = px0 + 121.f + (y - (py0 + 6.f)) * 0.75f; if (x > edge) return LayerColor{0, 0, 0, 0}; const float t = (y - py0 - 6.f) / 16.f; return LayerColor{tc.r * (1.1f - 0.25f * t), tc.g * (1.1f - 0.25f * t), tc.b * (1.1f - 0.25f * t), std::min(1.f, edge - x)}; });
    g_layer.serif_caps("PARTY", 9.f, 0.78f, 0.4f, px0 + 8.f, py0 + 18.f, LayerColor{255, 255, 255, 1.f});
    const std::string who = human ? (mine ? std::string("You") : std::string(r.name)) : std::string("CPU");
    g_layer.text("P" + std::to_string(g_pp.row + 1) + "  " + who + (dissidia_tagteam_lobby_teamplay() ? std::string("  -  TEAM ") + kTeamLetter[tm] : std::string()), true, 6.4f, px0 + 140.f, py0 + 13.f, LayerColor{30, 32, 70, 1.f});
    const int cap = cpued ? pp_cpu_cap(r, bud, tm) : pp_cap(r, bud, tm), nf = pp_filled(r);
    std::string l2 = std::to_string(nf) + (nf == 1 ? " fighter" : " fighters") + (bud.on ? "  -  team " + std::to_string(bud.used[tm]) + " / " + std::to_string(bud.m) : std::string());
    if (!human) l2 += std::string("  -  ") + kStrName[std::clamp<int>(L[3], 1, 9) - 1];
    if (live && bud.on && bud.used[tm] >= bud.m && pp_room(bud, tm) == 0) l2 += "  -  TEAM FULL";
    if (!human && !cpued && dissidia_tagteam_cpuedit_on() && !dissidia_tagteam_lobby_preset()) l2 += std::string("  -  TEAM ") + kTeamLetter[tm] + " edits it";
    { float e2 = 5.6f; const float w = g_layer.text(l2, true, e2, 0, 0, LayerColor{0, 0, 0, 0}, true), mw = px1 - 10.f - (px0 + 140.f); if (w > mw) e2 *= mw / w; g_layer.text(l2, true, e2, px0 + 140.f, py0 + 23.f, LayerColor{100, 104, 150, 1.f}); }
    const bool dense = cap > 4; const float sh = dense ? 28.f : 34.f, gap = dense ? 3.f : 5.f, sy = py0 + 30.f;
    static const char* lab[5] = {"MAIN", "TAG-IN", "3RD", "4TH", "5TH"};
    g_pp.slot = std::clamp(g_pp.slot, 0, cap - 1);
    for (int i = 0; i < cap; i++) {
        const float y = sy + float(i) * (sh + gap); const bool cur = i == g_pp.slot; const int ch = pp_slot_ch(r, i);
        if (cur) g_layer.band(px0 + 3.f, y - 5.f, px1 - 3.f, y + sh + 5.f, [&](float x, float yv) {
            const float dx = std::max({px0 + 8.f - x, x - (px1 - 8.f), 0.f}), dy = std::max({y - yv, yv - (y + sh), 0.f}), d = std::sqrt(dx * dx + dy * dy);
            if (d <= 0.f) return LayerColor{0, 0, 0, 0}; return LayerColor{120, 200, 255, 0.5f * std::clamp(1.f - d / 4.5f, 0.f, 1.f)}; });
        pp_box(px0 + 8.f, y, px1 - 8.f, y + sh, 5.f, cur ? LayerColor{236, 242, 255, 1.f} : LayerColor{255, 255, 255, 1.f}, LayerColor{190, 194, 225, 1.f});
        g_layer.band(px0 + 11.f, y + 3.f, px0 + 33.f, y + sh - 3.f, [&](float, float yv) { const float t = (yv - y) / sh; return LayerColor{tc.r * (1.1f - 0.3f * t), tc.g * (1.1f - 0.3f * t), tc.b * (1.1f - 0.3f * t), 1.f}; });
        { const std::string nn = std::to_string(i + 1); const float nw = g_layer.text(nn, true, 9.f, 0, 0, LayerColor{0, 0, 0, 0}, true); g_layer.text(nn, true, 9.f, px0 + 22.f - nw / 2.f, y + sh / 2.f + 1.f, LayerColor{255, 255, 255, 1.f});
          float le = 4.2f; const float lw = g_layer.text(lab[i], true, le, 0, 0, LayerColor{0, 0, 0, 0}, true); if (lw > 20.f) le *= 20.f / lw; const float lw2 = g_layer.text(lab[i], true, le, 0, 0, LayerColor{0, 0, 0, 0}, true); g_layer.text(lab[i], true, le, px0 + 22.f - lw2 / 2.f, y + sh - 4.5f, LayerColor{255, 255, 255, 1.f}); }
        const float fh = sh - 8.f, fw = fh * 72.f / 26.f, fx = px0 + 40.f; pp_face(ch, fx, y + 4.f, fw, fh, true, live);
        const float tx = fx + fw + 8.f;
        std::string nm = ch ? dissidia_tagteam_char_name(static_cast<uint8_t>(ch)) : (human ? std::string("Pick a fighter") : cpued ? std::string("Add a fighter") : std::string("Random"));
        if (ch && human) nm += ffao_lv_suffix(ch, mine, r.mac);
        g_layer.text(nm, true, 7.f, tx, y + sh * 0.4f, ch ? LayerColor{30, 32, 70, 1.f} : LayerColor{110, 114, 160, 1.f});
        if (ch) rb_pill(tx, tx + 80.f, y + sh * 0.56f, 10.f, kFfaoJob[pp_slot_job(r, i)], false, live, human && !mine);
        if (cur && live) {   // (the hints of the slot under the cursor, 5.2: was 4.4)
            std::vector<std::string> hs{ch ? "{cross}: change" : (cpued ? "{cross}: add" : "{cross}: pick")}; if (ch) hs.push_back("{triangle}: job"); if (cpued && ch && (i == 0 ? !dissidia_tagteam_lobby_preset() : bud.on)) hs.push_back(i == 0 ? "{square}: remove CPU" : "{square}: remove");
            for (std::string& h : hs) h = dissidia::prompt_text(h);
            const float step = hs.size() > 2 ? sh * 0.28f : sh * 0.32f, y0 = y + sh * 0.5f - step * float(hs.size() - 1) / 2.f + 2.f;
            for (size_t li = 0; li < hs.size(); li++) { const LayerColor hc{60, 70, 200, 1.f}; const float w1 = gs_hints(hs[li], 0.f, 0.f, 6.f, hc, hc, true); gs_hints(hs[li], px1 - 14.f - w1, y0 + step * float(li), 6.f, hc, hc, false); } }
    }
}
void pp_open(int row, int slot, const char* how) { g_pp.open = true; g_pp.row = row; g_pp.slot = slot; std::fprintf(stderr, "[PARTYPANEL] opened: row %d slot %d (%s)\n", row, slot, how); }
// CPU edits (party panel). The host owns the table (tagteam_lobby.h CpuEdits). A member asks over side channel 8 ('C'
// 'R', resent every 250 ms for up to 3 s for the answer 'C' 'A'); the host validates, applies and sends 'C' 'T' on
// every change and once a second.
//
// Only copies whose beacon says they know it (byte 22 bit 2) are sent to, or their side queue would fill. With an older
// copy in the group the table is off and empty.
constexpr uint16_t kChCpuEdit = 8;
enum { CE_SET = 1, CE_DEL = 2, CE_ADD = 3 };
enum { CE_OK = 0, CE_NOTEAM, CE_FULL, CE_TAKEN, CE_BAD, CE_FIVE, CE_ADV, CE_OFF, CE_NOANSWER, CE_PRESET, CE_ROOM, CE_NOCHAR };
const char* ce_why(int r) {
    switch (r) {
    case CE_OK: return "done"; case CE_NOTEAM: return "That CPU is on another team"; case CE_FULL: return "Your team is full"; case CE_TAKEN: return "That fighter is taken";
    case CE_BAD: return "That cannot be changed now"; case CE_FIVE: return "Five seats are not offered: ask the host"; case CE_ADV: return "Advanced jobs come from combining basic jobs";
    case CE_OFF: return "CPU editing is off: a player has an older version"; case CE_NOANSWER: return "The host did not answer"; case CE_PRESET: return "This mode fixes how many CPUs there are";
    case CE_ROOM: return "The players screen is full"; case CE_NOCHAR: return "No fighter is left for a Random pick"; default: return "Refused"; }
}
std::atomic<uint32_t> g_ffao_eat{0};   // buttons one of our panels used: hidden from the retail screen until released (menu_pad_inner)
struct CeState { uint32_t seq = 0, rx_seq = 0; uint8_t rx_mac[6] = {}; bool rx_have = false; int64_t sent_t = 0; uint32_t sent_h = 0;
    bool req = false; uint8_t nonce = 0, rq[6] = {}, host[6] = {}; int64_t rq_t0 = 0, rq_last = 0;
    struct Seen { uint8_t mac[6]; uint8_t nonce, res; }; std::vector<Seen> seen; } g_ce;
struct CePick { bool open = false, add = false; int k = 0, q = 0, cur = 0; std::vector<uint8_t> opts; int64_t shake_t = 0; } g_cpk;   // the CPU fighter grid
struct CeConfirm { bool open = false; int k = 0, row = -1; bool remove = false; } g_ccf;   // remove: the cursor is on Remove (it opens on Keep)   // "Remove this CPU?"
bool g_ce_noconfirm = false;   // (the test verb remove_cpu: the host's Square removes without the confirm)
void leavedlg_input(uint32_t pressed) {
    if (pressed & (BTN_UP | BTN_DOWN | BTN_LEFTK | BTN_RIGHT)) { g_lvd.leave = !g_lvd.leave; play_se(nullptr, nullptr, 1); }
    if ((pressed & BTN_CIRCLE) || ((pressed & BTN_CROSS) && !g_lvd.leave)) { play_se(nullptr, nullptr, 1); leavedlg_close("stay"); }
    else if (pressed & BTN_CROSS) { play_se(nullptr, nullptr, 2); leavedlg_close("leave"); g_leave_room.store(true); }
}
void leavedlg_draw() {
    if (!g_lvd.open) return;
    const float W = 220.f, H = 64.f, x0 = (kScrW - W) / 2.f, y0 = 96.f;
    g_layer.band(0.f, 32.f, kScrW, 246.f, [&](float, float) { return LayerColor{20, 22, 60, 0.4f}; });
    pp_box(x0 + 2.f, y0 + 3.f, x0 + W + 2.f, y0 + H + 3.f, 6.f, LayerColor{0, 0, 30, 0.35f}, LayerColor{0, 0, 30, 0.35f});
    pp_box(x0, y0, x0 + W, y0 + H, 6.f, LayerColor{244, 245, 252, 1.f}, LayerColor{150, 154, 210, 1.f});
    const char *l1 = "Leave the room?", *l2 = "The room closes for everybody.";
    const float w1 = g_layer.text(l1, true, 9.f, 0, 0, LayerColor{0, 0, 0, 0}, true); g_layer.text(l1, true, 9.f, x0 + (W - w1) / 2.f, y0 + 20.f, LayerColor{30, 32, 70, 1.f});
    const float w2 = g_layer.text(l2, true, 6.2f, 0, 0, LayerColor{0, 0, 0, 0}, true); g_layer.text(l2, true, 6.2f, x0 + (W - w2) / 2.f, y0 + 33.f, LayerColor{90, 94, 150, 1.f});
    la_row(x0 + 30.f, x0 + 108.f, y0 + 41.f, 14.f, !g_lvd.leave, "Stay", "", false, 6.2f);
    la_row(x0 + 120.f, x0 + 198.f, y0 + 41.f, 14.f, g_lvd.leave, "Leave", "", false, 6.2f);
}
bool ce_modal_up();
bool ffao_panel_up() { return g_pp.open || ce_modal_up() || jobmenu_up(); }   // (menu_pad_inner: our panels own Circle)
bool ce_modal_up() { return g_cpk.open || g_ccf.open; }
int ce_humans(const FfaoRow* rows, int n) { int h = 0; for (int i = 0; i < n; i++) if (rows[i].kind == 0) h++; return h; }
int ce_own(const FfaoRow* rows, int n) { for (int i = 0; i < n; i++) if (rows[i].kind == 0 && rows[i].local) return i; return -1; }
void ce_row_team(int k, int t) { for (int s = 0; s < 4 && dissidia_tagteam_cpu_row_team(k) != t; s++) dissidia_tagteam_cpu_row_team_step(k, 1); }
// may this copy edit CPU row `row` (host: any; a member: the CPUs of his own team)
// The host gives the CPUs their fighters and jobs in every mode: Team 1 / 2 / 3 vs 3 fix only how many CPUs there are and their teams, and the
// panel (the jobs) opens for a CPU row below 3 FIGHTERS too. PSPRECOMP_TAGTEAM_CPUPANEL_OLD=1 = as before.
bool cpupanel_old() { static const bool o = ENV_HOT("PSPRECOMP_TAGTEAM_CPUPANEL_OLD") != nullptr; return o; }
bool ce_can_edit(const FfaoRow* rows, int n, bool host, int row) {
    if (row < 0 || row >= n || rows[row].kind != 1 || !cpupick_on() || !dissidia_tagteam_cpuedit_on() || (dissidia_tagteam_lobby_preset() && (!host || cpupanel_old()))) return false;
    if (host) return true; if (!partypanel_on()) return false; const int own = ce_own(rows, n); return own >= 0 && ffao_row_team(rows, n, own) == ffao_row_team(rows, n, row);
}
void ce_store(CpuEdits& E, int j, const FfaoRow& r) { for (int s = 0; s < 5; s++) { const int c = pp_slot_ch(r, s); E.ch[j][s] = static_cast<uint8_t>(c); E.job[j][s] = c ? static_cast<uint8_t>(16 + pp_slot_job(r, s)) : 0; } }   // the row as it shows now, fixed
void ce_clear(CpuEdits& E, int j) { E.cap[j] = 0; std::memset(E.ch[j], 0, 5); std::memset(E.job[j], 0, 5); }
// the host applies an edit: mac = the member who asked (nullptr: the host itself). k = CPU row (ADD from the host: the team), q = slot 0-4, ch = character (0 = keep), job = 0-15 (-1 = keep)
int ce_apply(const uint8_t* mac, int op, int k, int q, int ch, int job) {
    if (!dissidia_tagteam_cpuedit_on() || !cpupick_on()) return CE_OFF;
    if (dissidia_tagteam_lobby_preset() && (mac || cpupanel_old() || op == CE_ADD || (op == CE_DEL && q == 0))) return CE_PRESET;
    FfaoRow rows[16]; uint8_t L[10]; int h = 0; const int n = ffao_rows(rows, L, &h); const int c = n - h;
    int me = -1; for (int i = 0; i < n; i++) if (rows[i].kind == 0 && (mac ? (!rows[i].local && std::memcmp(rows[i].mac, mac, 6) == 0) : rows[i].local)) me = i;
    if (me < 0) return CE_BAD;
    const int mt = std::clamp(ffao_row_team(rows, n, me), 0, 7); CpuEdits& E = dissidia_tagteam_cpuedit(); const FfaoBud bud = ffao_bud(rows, n);
    if (op == CE_ADD) {
        const int t = mac ? mt : std::clamp(k, 0, 3);
        if (n >= ffa_seats_max() || c >= 12) return CE_ROOM;
        if (bud.hard[t] + 1 > bud.m) return CE_FULL;
        if (h + c + 1 == 5 && five_skipped()) return CE_FIVE;   // (as the host's ADD CPU TEAM: five seats are not offered)
        ce_clear(E, c); ffao_set_cpus(L, h, c + 1); ce_row_team(c, t);
        std::fprintf(stderr, "[CPUEDIT] CPU row %d added on TEAM %c (%s)\n", c, kTeamLetter[std::clamp(t, 0, 5)], mac ? "a member asked" : "the host"); return CE_OK;
    }
    if (k < 0 || k >= c || k >= 12) return CE_BAD;
    const FfaoRow& r = rows[h + k]; const int rt = std::clamp(ffao_row_team(rows, n, h + k), 0, 7), cnt = std::max(1, pp_filled(r));
    if (mac && rt != mt) return CE_NOTEAM;
    if (op == CE_SET) {
        if (q < 0 || q > cnt || q > 4 || (q == cnt && !bud.on)) return CE_BAD;   // (no team budget: main and tag-in, no more)
        if (job > 15 || (job >= 0 && job_advanced(job))) return CE_ADV;
        if (q == cnt && bud.used[rt] >= bud.m) return CE_FULL;   // (one more fighter for the CPU: its team must have a place left)
        if (ch > 0) { uint8_t ros[40]; const int rn = dissidia_tagteam_roster(ros); bool ok = false; for (int i = 0; i < rn; i++) if (ros[i] == ch) ok = true; if (!ok) return CE_BAD;
            for (int i = 0; i < n; i++) for (int s = 0; s < 5; s++) if (pp_slot_ch(rows[i], s) == ch && !(i == h + k && s == q)) return CE_TAKEN; }
        // For a Random add to a slot past the line-up's plan, the host draws a fighter nobody has (the table carries it
        // to every copy); if none is left the add is refused with the reason.
        static const bool rand_old = ENV_HOT("PSPRECOMP_TAGTEAM_CPURAND_OLD") != nullptr;
        if (q == cnt && ch == 0 && !rand_old) { uint8_t ros[40]; const int rn = dissidia_tagteam_roster(ros); std::vector<int> fr;
            for (int i = 0; i < rn; i++) { bool tk = !ros[i]; for (int r2 = 0; r2 < n && !tk; r2++) for (int s2 = 0; s2 < 5; s2++) if (pp_slot_ch(rows[r2], s2) == ros[i]) tk = true; if (!tk) fr.push_back(ros[i]); }
            if (fr.empty()) return CE_NOCHAR;
            static uint32_t rs = static_cast<uint32_t>(steady_ms()) * 2654435761u; rs = rs * 1664525u + 1013904223u; ch = fr[(rs >> 8) % fr.size()];
            std::fprintf(stderr, "[CPUEDIT] Random add on CPU row %d slot %d: the host drew %s (%d free)\n", k, q, dissidia_tagteam_char_name(ch).c_str(), static_cast<int>(fr.size())); }
        if (q == cnt) { ce_store(E, k, r); E.cap[k] = static_cast<uint8_t>(cnt + 1); }
        if (ch > 0) E.ch[k][q] = static_cast<uint8_t>(ch);
        if (job >= 0) E.job[k][q] = static_cast<uint8_t>(16 + job);
        std::fprintf(stderr, "[CPUEDIT] CPU row %d slot %d: %s, job %s (%s)\n", k, q, ch > 0 ? dissidia_tagteam_char_name(ch).c_str() : "line-up's", job >= 0 ? kFfaoJob[job] : "kept", mac ? "a member asked" : "the host");
        return CE_OK;
    }
    if (op != CE_DEL) return CE_BAD;
    if (q > 0) {   // one fighter: the later ones move up
        if (q >= cnt) return CE_BAD;
        ce_store(E, k, r); for (int s = q; s < 4; s++) { E.ch[k][s] = E.ch[k][s + 1]; E.job[k][s] = E.job[k][s + 1]; } E.ch[k][4] = 0; E.job[k][4] = 0; E.cap[k] = static_cast<uint8_t>(cnt - 1);
        std::fprintf(stderr, "[CPUEDIT] CPU row %d: fighter %d removed, %d left (%s)\n", k, q, cnt - 1, mac ? "a member asked" : "the host"); return CE_OK;
    }
    const bool five = teams12_on() && h + c - 1 == 5 && five_skipped(); if (five && mac) return CE_FIVE;
    int tms[12]; for (int j = 0; j < c && j < 12; j++) tms[j] = ffao_row_team(rows, n, h + j);
    for (int j = k; j + 1 < c && j + 1 < 12; j++) { const uint8_t cp = E.cap[j + 1]; ce_store(E, j, rows[h + j + 1]); E.cap[j] = cp; ce_row_team(j, tms[j + 1]); }   // (the later rows move up and keep their fighters, jobs and teams)
    ce_clear(E, c - 1); int nc = c - 1; if (five && nc > 0) { ce_clear(E, nc - 1); nc--; }   // (the host: five seats are not offered, the last CPU goes too)
    ffao_set_cpus(L, h, nc);
    std::fprintf(stderr, "[CPUEDIT] CPU row %d removed, %d CPU row(s) left (%s)\n", k, nc, mac ? "a member asked" : "the host"); return CE_OK;
}
void ce_toast(int res, const FfaoRow* rows, int n, int team = -1) {
    if (res == CE_OK) return;
    std::string m = ce_why(res);
    if (res == CE_FULL) { const int own = ce_own(rows, n); if (own >= 0 || team >= 0) { const FfaoBud b = ffao_bud(rows, n); const int t = std::clamp(team >= 0 ? team : ffao_row_team(rows, n, own), 0, 5); m = std::string("TEAM ") + kTeamLetter[t] + " is full: " + std::to_string(b.used[t]) + " / " + std::to_string(b.m) + " fighters"; } }
    ge_draw_toast(m.c_str(), 3000); std::fprintf(stderr, "[CPUEDIT] refused: %s\n", m.c_str());
}
// an edit from this copy: the host applies it, a member asks the host
int ce_do(int op, int k, int q, int ch, int job, const FfaoRow* rows, int n, bool host) {   // the host: the result; a member: -1 (asked)
    if (host) { const int r = ce_apply(nullptr, op, k, q, ch, job); ce_toast(r, rows, n); return r; }
    if (!dissidia_tagteam_cpuedit_on() || !dissidia_tagteam_host_mac(g_ce.host)) { ce_toast(CE_OFF, rows, n); return CE_OFF; }
    if (g_ce.req) { ge_draw_toast("Waiting for the host...", 1500); return CE_BAD; }
    g_ce.req = true; g_ce.nonce++; g_ce.rq[0] = static_cast<uint8_t>(op); g_ce.rq[1] = static_cast<uint8_t>(k); g_ce.rq[2] = static_cast<uint8_t>(q); g_ce.rq[3] = static_cast<uint8_t>(ch); g_ce.rq[4] = static_cast<uint8_t>(job < 0 ? 0xFF : job);
    g_ce.rq_t0 = steady_ms(); g_ce.rq_last = 0;
    std::fprintf(stderr, "[CPUEDIT] asked the host: op %d CPU row %d slot %d char %d job %d\n", op, k, q, ch, job); return -1;
}
// every tick of the players screen: requests, answers and the table
void ce_pump(bool host) {
    const int64_t now = steady_ms(); uint8_t src[6], buf[200]; int len;
    CpuEdits& E = dissidia_tagteam_cpuedit(); const bool on = dissidia_tagteam_cpuedit_on();
    FfaoRow rows[16]; uint8_t L[10]; int h = 0; const int n = ffao_rows(rows, L, &h);
    while ((len = psp_adhoc_side_recv(kChCpuEdit, src, buf, sizeof buf)) >= 0) {
        if (len < 3 || buf[0] != 'C') continue;
        if (buf[1] == 'R' && len >= 9 && host) {   // a member's request (deduplicated: a resend gets the same answer)
            uint8_t res = 0xFF; for (const CeState::Seen& s : g_ce.seen) if (std::memcmp(s.mac, src, 6) == 0 && s.nonce == buf[2]) res = s.res;
            if (res == 0xFF) { res = static_cast<uint8_t>(ce_apply(src, buf[3], buf[4], buf[5], buf[6], buf[7] == 0xFF ? -1 : buf[7]));
                bool f = false; for (CeState::Seen& s : g_ce.seen) if (std::memcmp(s.mac, src, 6) == 0) { s.nonce = buf[2]; s.res = res; f = true; } if (!f) { CeState::Seen s; std::memcpy(s.mac, src, 6); s.nonce = buf[2]; s.res = res; g_ce.seen.push_back(s); }
                std::fprintf(stderr, "[CPUEDIT] host: request from %02x%02x op %d CPU row %d slot %d -> %s\n", src[4], src[5], buf[3], buf[4], buf[5], ce_why(res)); }
            if (dissidia_tagteam_peer_cpuedit(src)) { const uint8_t a[4] = {'C', 'A', buf[2], res}; psp_adhoc_side_send(src, kChCpuEdit, a, 4); }
        } else if (buf[1] == 'A' && len >= 4 && !host) {   // the host's answer
            if (g_ce.req && buf[2] == g_ce.nonce && std::memcmp(src, g_ce.host, 6) == 0) { g_ce.req = false; std::fprintf(stderr, "[CPUEDIT] the host answered: %s\n", ce_why(buf[3])); ce_toast(buf[3], rows, n); }
        } else if (buf[1] == 'T' && len >= 6 + static_cast<int>(sizeof(CpuEdits)) && !host) {   // the host's table
            uint8_t hm[6]; if (!dissidia_tagteam_host_mac(hm) || std::memcmp(hm, src, 6) != 0) continue;
            uint32_t sq; std::memcpy(&sq, buf + 2, 4);
            if (g_ce.rx_have && std::memcmp(g_ce.rx_mac, src, 6) == 0 && static_cast<int32_t>(sq - g_ce.rx_seq) < 0) continue;   // (an older table, out of order)
            g_ce.rx_have = true; g_ce.rx_seq = sq; std::memcpy(g_ce.rx_mac, src, 6);
            if (std::memcmp(&E, buf + 6, sizeof(CpuEdits)) != 0) { std::memcpy(&E, buf + 6, sizeof(CpuEdits)); std::fprintf(stderr, "[CPUEDIT] member: the host's CPU edits table (seq %u)\n", sq); }
        }
    }
    if (!on) { static const CpuEdits z{}; if (std::memcmp(&E, &z, sizeof z) != 0) { E = CpuEdits{}; std::fprintf(stderr, "[CPUEDIT] off (an older copy in the group, or the party panel is off): table cleared\n"); } g_ce.req = false; return; }
    if (host) {
        for (int j = n - h; j < 12; j++) if (j >= 0 && (E.cap[j] || E.ch[j][0] || E.ch[j][1] || E.ch[j][2] || E.ch[j][3] || E.ch[j][4] || E.job[j][0] || E.job[j][1] || E.job[j][2] || E.job[j][3] || E.job[j][4])) ce_clear(E, j);   // (rows past the CPU count)
        uint32_t hh = 2166136261u; { const uint8_t* b = reinterpret_cast<const uint8_t*>(&E); for (size_t i = 0; i < sizeof E; i++) hh = (hh ^ b[i]) * 16777619u; }
        if (hh != g_ce.sent_h || now - g_ce.sent_t >= 1000) {
            if (hh != g_ce.sent_h) g_ce.seq = static_cast<uint32_t>(now);
            g_ce.sent_h = hh; g_ce.sent_t = now; uint8_t m[6 + sizeof(CpuEdits)] = {'C', 'T'}; std::memcpy(m + 2, &g_ce.seq, 4); std::memcpy(m + 6, &E, sizeof E);
            for (int i = 0; i < n; i++) if (rows[i].kind == 0 && !rows[i].local && dissidia_tagteam_peer_cpuedit(rows[i].mac)) psp_adhoc_side_send(rows[i].mac, kChCpuEdit, m, static_cast<int>(sizeof m));
        }
        return;
    }
    { uint8_t hm[6]; if (dissidia_tagteam_host_mac(hm) && g_ce.rx_have && std::memcmp(hm, g_ce.rx_mac, 6) != 0) { E = CpuEdits{}; g_ce.rx_have = false; std::fprintf(stderr, "[CPUEDIT] member: another host: table cleared\n"); } }
    if (g_ce.req) {
        if (now - g_ce.rq_t0 > 3000) { g_ce.req = false; ce_toast(CE_NOANSWER, rows, n); }
        else if (now - g_ce.rq_last >= 250) { g_ce.rq_last = now; const uint8_t m[9] = {'C', 'R', g_ce.nonce, g_ce.rq[0], g_ce.rq[1], g_ce.rq[2], g_ce.rq[3], g_ce.rq[4], 0}; psp_adhoc_side_send(g_ce.host, kChCpuEdit, m, 9); }
    }
}
// the CPU fighter grid (Cross on a CPU slot): every character of the roster, the ones a fighter of the screen has are greyed
void ce_pick_open(const FfaoRow* rows, int n, int row, int k, int q, bool add) {
    g_cpk = CePick{}; g_cpk.open = true; g_cpk.k = k; g_cpk.q = q; g_cpk.add = add;
    if (add) g_cpk.opts.push_back(0);   // (Random: the line-up's)
    uint8_t ros[40]; const int rn = dissidia_tagteam_roster(ros); for (int i = 0; i < rn; i++) if (ros[i]) g_cpk.opts.push_back(ros[i]);
    const int cur = pp_slot_ch(rows[row], q); for (size_t i = 0; i < g_cpk.opts.size(); i++) if (g_cpk.opts[i] == cur && cur) g_cpk.cur = static_cast<int>(i);
    (void)n; std::fprintf(stderr, "[CPUEDIT] fighter grid open: CPU row %d slot %d (%s)\n", k, q, add ? "add" : "change");
}
bool ce_taken(const FfaoRow* rows, int n, int ch, int row, int q) { if (!ch) return false; for (int i = 0; i < n; i++) for (int s = 0; s < 5; s++) if (pp_slot_ch(rows[i], s) == ch && !(i == row && s == q)) return true; return false; }
constexpr int kCpkCols = 6;
void ce_modal_input(const FfaoRow* rows, int n, bool host, uint32_t pressed) {
    const int h = ce_humans(rows, n);
    if (g_ccf.open) {
        if (pressed & (BTN_LEFTK | BTN_RIGHT | BTN_UP | BTN_DOWN)) { g_ccf.remove = !g_ccf.remove; play_se(nullptr, nullptr, 1); }
        else if ((pressed & BTN_CROSS) && g_ccf.remove) { g_ccf.open = false; play_se(nullptr, nullptr, 2); std::fprintf(stderr, "[CPUEDIT] remove CPU row %d: confirmed\n", g_ccf.k); g_pp.open = false; ce_do(CE_DEL, g_ccf.k, 0, 0, -1, rows, n, host); }
        else if (pressed & (BTN_CIRCLE | BTN_CROSS)) { g_ccf.open = false; play_se(nullptr, nullptr, 1); std::fprintf(stderr, "[CPUEDIT] remove CPU row %d: kept\n", g_ccf.k); }
        return;
    }
    if (!g_cpk.open) return;
    const int m = static_cast<int>(g_cpk.opts.size()); if (m <= 0) { g_cpk.open = false; return; }
    if (pressed & BTN_CIRCLE) { g_cpk.open = false; play_se(nullptr, nullptr, 1); return; }
    if ((pressed & BTN_TRI) && !partypanel_on() && h + g_cpk.k < n && rows[h + g_cpk.k].tag) { ce_pick_open(rows, n, h + g_cpk.k, g_cpk.k, g_cpk.q ^ 1, false); play_se(nullptr, nullptr, 1); return; }   // MAIN <-> TAG-IN
    if (pressed & BTN_UP) { g_cpk.cur = g_cpk.cur >= kCpkCols ? g_cpk.cur - kCpkCols : std::min(m - 1, ((m - 1) / kCpkCols) * kCpkCols + g_cpk.cur % kCpkCols); play_se(nullptr, nullptr, 1); }
    if (pressed & BTN_DOWN) { g_cpk.cur = g_cpk.cur + kCpkCols < m ? g_cpk.cur + kCpkCols : g_cpk.cur % kCpkCols; play_se(nullptr, nullptr, 1); }
    if (pressed & BTN_LEFTK) { g_cpk.cur = (g_cpk.cur + m - 1) % m; play_se(nullptr, nullptr, 1); }
    if (pressed & BTN_RIGHT) { g_cpk.cur = (g_cpk.cur + 1) % m; play_se(nullptr, nullptr, 1); }
    if (pressed & BTN_CROSS) {
        const int ch = g_cpk.opts[static_cast<size_t>(g_cpk.cur)];
        if (ce_taken(rows, n, ch, h + g_cpk.k, g_cpk.q)) { g_cpk.shake_t = steady_ms(); ge_draw_toast("That fighter is taken", 2000); return; }
        g_cpk.open = false; play_se(nullptr, nullptr, 2);
        ce_do(CE_SET, g_cpk.k, g_cpk.q, ch, -1, rows, n, host);
    }
}
void ce_draw(const FfaoRow* rows, int n) {
    const int h = ce_humans(rows, n);
    if (g_cpk.open) {
        const int m = static_cast<int>(g_cpk.opts.size()), nr = (m + kCpkCols - 1) / kCpkCols; const float tw = 46.f, th = 17.f, gx = 4.f, gy = 4.f;
        const float W = kCpkCols * tw + (kCpkCols - 1) * gx + 20.f, x0 = (kScrW - W) / 2.f, y0 = 44.f, H = 32.f + nr * (th + gy) + 18.f;
        g_layer.band(0.f, 32.f, kScrW, 246.f, [&](float, float) { return LayerColor{20, 22, 60, 0.35f}; });
        pp_box(x0 + 2.f, y0 + 3.f, x0 + W + 2.f, y0 + H + 3.f, 6.f, LayerColor{0, 0, 30, 0.35f}, LayerColor{0, 0, 30, 0.35f});
        pp_box(x0, y0, x0 + W, y0 + H, 6.f, LayerColor{244, 245, 252, 1.f}, LayerColor{150, 154, 210, 1.f});
        static const char* lab[5] = {"MAIN", "TAG-IN", "3RD", "4TH", "5TH"};
        g_layer.serif_caps("CPU FIGHTER", 9.f, 0.78f, 0.4f, x0 + 10.f, y0 + 16.f, LayerColor{40, 42, 110, 1.f});
        { const std::string s = std::string("P") + std::to_string(h + g_cpk.k + 1) + "  CPU  -  " + lab[std::clamp(g_cpk.q, 0, 4)]; const float w = g_layer.text(s, true, 6.4f, 0, 0, LayerColor{0, 0, 0, 0}, true); g_layer.text(s, true, 6.4f, x0 + W - 10.f - w, y0 + 15.f, LayerColor{30, 32, 70, 1.f}); }
        const int64_t now = steady_ms(); const float sx = g_cpk.shake_t && now - g_cpk.shake_t < 300 ? 2.2f * std::sin(float(now - g_cpk.shake_t) / 300.f * 18.85f) * (1.f - float(now - g_cpk.shake_t) / 300.f) : 0.f;
        for (int i = 0; i < m; i++) {
            const float x = x0 + 10.f + float(i % kCpkCols) * (tw + gx), y = y0 + 26.f + float(i / kCpkCols) * (th + gy); const bool sel = i == g_cpk.cur; const int ch = g_cpk.opts[static_cast<size_t>(i)];
            const bool tk = ce_taken(rows, n, ch, h + g_cpk.k, g_cpk.q); const float dx = sel ? sx : 0.f;
            g_layer.band(x - (sel ? 2.f : 0.8f) + dx, y - (sel ? 2.f : 0.8f), x + tw + (sel ? 2.f : 0.8f) + dx, y + th + (sel ? 2.f : 0.8f), [&](float, float) { return sel ? LayerColor{58, 74, 226, 1.f} : LayerColor{170, 174, 214, 1.f}; });   // (the cursor is the menus' blue, as on every other screen)
            if (ch) { pp_face(ch, x + dx, y, tw, th, false, true); if (tk) g_layer.band(x + dx, y, x + tw + dx, y + th, [&](float, float) { return LayerColor{230, 232, 240, 0.72f}; }); }
            else { g_layer.band(x, y, x + tw, y + th, [&](float, float yy) { const float t = (yy - y) / th; return LayerColor{90 + 40 * (1 - t), 96 + 40 * (1 - t), 200.f, 1.f}; }); const float w = g_layer.text("Random", true, 6.4f, 0, 0, LayerColor{0, 0, 0, 0}, true); g_layer.text("Random", true, 6.4f, x + (tw - w) / 2.f, y + th / 2.f + 2.3f, LayerColor{255, 255, 255, 1.f}); }
        }
        const int cc = g_cpk.opts[static_cast<size_t>(std::clamp(g_cpk.cur, 0, m - 1))];
        std::string nm = cc ? dissidia_tagteam_char_name(cc) : std::string("Random (the line-up's fighter)"); if (ce_taken(rows, n, cc, h + g_cpk.k, g_cpk.q)) {   // who has it, so the player knows where to free it
            int by = -1; for (int i = 0; i < n && by < 0; i++) for (int q = 0; q < 5; q++) if (pp_slot_ch(rows[i], q) == cc && !(i == h + g_cpk.k && q == g_cpk.q)) { by = i; break; }
            nm += by == h + g_cpk.k ? "  -  already in this party" : "  -  taken by P" + std::to_string(by + 1); }
        const float w = g_layer.text(nm, true, 7.f, 0, 0, LayerColor{0, 0, 0, 0}, true); g_layer.text(nm, true, 7.f, x0 + (W - w) / 2.f, y0 + H - 6.f, LayerColor{30, 32, 70, 1.f});
    }
    if (g_ccf.open) {
        const int row = h + g_ccf.k; const int nf = row < n ? std::max(1, pp_filled(rows[row])) : 1; const int t = row < n ? std::clamp(ffao_row_team(rows, n, row), 0, 5) : 0;
        const float W = 220.f, H = 64.f, x0 = (kScrW - W) / 2.f, y0 = 96.f;
        g_layer.band(0.f, 32.f, kScrW, 246.f, [&](float, float) { return LayerColor{20, 22, 60, 0.4f}; });
        pp_box(x0 + 2.f, y0 + 3.f, x0 + W + 2.f, y0 + H + 3.f, 6.f, LayerColor{0, 0, 30, 0.35f}, LayerColor{0, 0, 30, 0.35f});
        pp_box(x0, y0, x0 + W, y0 + H, 6.f, LayerColor{244, 245, 252, 1.f}, LayerColor{150, 154, 210, 1.f});
        const LayerColor tc = kTeamCol[t]; g_layer.band(x0 + 1.f, y0 + 6.f, x0 + 8.f, y0 + H - 6.f, [&](float, float) { return tc; });
        const std::string l1 = "Remove this CPU?", l2 = "P" + std::to_string(row + 1) + " CPU and its " + std::to_string(nf) + (nf == 1 ? " fighter leave TEAM " : " fighters leave TEAM ") + kTeamLetter[t];
        const float w1 = g_layer.text(l1, true, 9.f, 0, 0, LayerColor{0, 0, 0, 0}, true); g_layer.text(l1, true, 9.f, x0 + (W - w1) / 2.f, y0 + 20.f, LayerColor{30, 32, 70, 1.f});
        const float w2 = g_layer.text(l2, true, 6.2f, 0, 0, LayerColor{0, 0, 0, 0}, true); g_layer.text(l2, true, 6.2f, x0 + (W - w2) / 2.f, y0 + 33.f, LayerColor{90, 94, 150, 1.f});
        la_row(x0 + 30.f, x0 + 108.f, y0 + 41.f, 14.f, !g_ccf.remove, "Keep", "", false, 6.2f);
        la_row(x0 + 120.f, x0 + 198.f, y0 + 41.f, 14.f, g_ccf.remove, "Remove", "", false, 6.2f);
    }
}
// The players screen's hints: four at most, one meaning each (what Cross does on the field under the cursor is on the row itself).
const char* lobby_footer(bool host) {
    const bool cpu = host && !dissidia_tagteam_lobby_preset();
    return cpu ? (g_sps_on ? "Arrows: move   Cross: select   Square: remove CPU   Circle: back" : "Arrows: move   Cross: select   Square: remove CPU   Circle: leave")
               : (g_sps_on ? "Arrows: move   Cross: select   Circle: back" : host ? "Arrows: move   Cross: select   Circle: leave" : "Left/Right: move   Cross: select   Circle: leave");
}
const char* modal_footer(bool host, const FfaoRow* rows, int n, int id) {   // our dialogs, and (no party panel) a CPU row the host can pick for; nullptr: the screen's own
    if (g_lvd.open || g_ccf.open) return "Left/Right: choose   Cross: confirm   Circle: cancel";
    if (g_cpk.open) return partypanel_on() ? "Arrows: fighter   Cross: set   Circle: back" : "Arrows: fighter   Cross: set   Triangle: main / tag-in   Circle: back";
    if (!g_pp.open && id >= 0 && id < n && row_local(rows, n, id) > 0) return "Cross: fighter, set and equipment   Triangle: jobs   Circle: back";
    if (partypanel_on() || !host || !ce_can_edit(rows, n, host, id)) return nullptr;
    if (!cpupanel_old()) {
        if (g_pp.open) return "Up/Down: fighter   Cross: change   Triangle: job   Circle: back";
        if (dissidia_tagteam_lobby_preset()) return "Left/Right: strength   Cross: fighters and jobs   Circle: leave";
        return dissidia_tagteam_lobby_teamplay() ? "Left/Right: strength   Cross: team   Triangle: fighters and jobs   Square: remove CPU" : "Left/Right: strength   Cross: fighters   Triangle: jobs   Square: remove CPU"; }
    return dissidia_tagteam_lobby_teamplay() ? "Left/Right: strength   Cross: team   Triangle: fighters   Square: remove CPU" : "Left/Right: strength   Cross: fighters   Square: remove CPU   Circle: leave";
}
const char* pp_footer(bool host, const FfaoRow* rows, int n) {
    if (g_pp.open) { const bool ok = g_pp.row >= 0 && g_pp.row < n;
        if (ok && rows[g_pp.row].kind == 0 && rows[g_pp.row].local) return "Up/Down: fighter   Cross: pick   Triangle: job   Circle: back";
        if (ok && ce_can_edit(rows, n, host, g_pp.row)) return "Cross: change   Triangle: job   Square: remove   Circle: back";
        return "Up/Down: fighter   Circle: back"; }
    if (host || dissidia_tagteam_cpuedit_on()) return "Arrows: move   Cross: select   Triangle: party   Circle: leave";
    return "Left/Right: move   Cross: select   Triangle: party   Circle: leave";
}
bool ffao_me_ready(const FfaoRow* rows, int n, bool host) { if (host || ENV_HOT("PSPRECOMP_TAGTEAM_READYLOOK_OLD")) return false; for (int i = 0; i < n; i++) if (rows[i].kind == 0 && rows[i].local) return rows[i].ready; return false; }
// A member's READY once pressed: retail's confirmed command bar (Group Battle's Enter Battle: deep blue, light rim, white text), a tick, one sweep at the press
// and a glow that breathes, so it can't be taken for the plain button under the cursor. PSPRECOMP_TAGTEAM_READYLOOK_OLD=1 = green text on the plain plate.
// A breathing glow is GPU triangles (MenuLayer::mesh), never a band: a band with a new alpha is a new sprite every frame (25 a frame on the Free-for-all
// screen, under 120 fps on a RP6), and as a late() band it lay over the windows opened on the screen. PSPRECOMP_MENUGLOW_OLD=1 = the bands.
bool glow_mesh() { static const bool old = ENV_HOT("PSPRECOMP_MENUGLOW_OLD") != nullptr; return !old && g_layer.has_marks(); }
using GlowTris = std::vector<dissidia::MenuLayer::Point>;
// round a rectangle: alpha c.a at its edge, 0 at `reach` outside it, cut `ex` left / right and `ey` above / below
void glow_ring(GlowTris& v, float x0, float y0, float x1, float y1, float reach, float ex, float ey, LayerColor c) {
    ex = std::min(ex, reach); ey = std::min(ey, reach);
    auto pt = [&](float x, float y, float d) { return dissidia::MenuLayer::Point{x, y, LayerColor{c.r, c.g, c.b, c.a * std::max(0.f, 1.f - d / reach)}}; };
    auto quad = [&](float ax, float ay, float bx, float by, float ox, float oy, float d) {   // the edge a-b, moved out by (ox, oy)
        for (const auto& p : {pt(ax, ay, 0.f), pt(bx, by, 0.f), pt(bx + ox, by + oy, d), pt(ax, ay, 0.f), pt(bx + ox, by + oy, d), pt(ax + ox, ay + oy, d)}) v.push_back(p); };
    quad(x0, y0, x1, y0, 0.f, -ey, ey); quad(x0, y1, x1, y1, 0.f, ey, ey); quad(x0, y0, x0, y1, -ex, 0.f, ex); quad(x1, y0, x1, y1, ex, 0.f, ex);
    for (int k = 0; k < 4; k++) {   // the corners: quarter circles of 8 slices
        const float sx = k & 1 ? 1.f : -1.f, sy = k & 2 ? 1.f : -1.f, cx = k & 1 ? x1 : x0, cy = k & 2 ? y1 : y0;
        dissidia::MenuLayer::Point last = pt(cx + sx * ex, cy, ex);
        for (int i = 1; i <= 8; i++) {
            const float an = float(i) * 0.19635f, px = reach * std::max(0.f, std::cos(an)), py = reach * std::sin(an), f = std::min({1.f, px > ex ? ex / px : 1.f, py > ey ? ey / py : 1.f});
            const auto p = pt(cx + sx * px * f, cy + sy * py * f, reach * f);
            v.push_back(pt(cx, cy, 0.f)); v.push_back(last); v.push_back(p); last = p;
        }
    }
}
// round la_plate's pointed button (ends at 45 degrees, c = h / 2): alpha c.a at its edge, 0 at 5 outside it, cut 6 above / below
void glow_plate(GlowTris& v, float x0, float x1, float y, float h, LayerColor c) {
    const float h2 = h * 0.5f, cy = y + h2, far = 7.07f, top = h2 + 6.f;
    auto pt = [&](float x, float yy, float a) { return dissidia::MenuLayer::Point{x, yy, LayerColor{c.r, c.g, c.b, c.a * a}}; };
    for (const float sy : {-1.f, 1.f}) {
        const float in = cy + sy * h2, out = cy + sy * (h2 + 5.f);
        for (const auto& p : {pt(x0 + h2, in, 1.f), pt(x1 - h2, in, 1.f), pt(x1 - h2, out, 0.f), pt(x0 + h2, in, 1.f), pt(x1 - h2, out, 0.f), pt(x0 + h2, out, 0.f)}) v.push_back(p);
        for (const float sx : {1.f, -1.f}) {   // the two pointed ends, mirrored
            const float tip = sx > 0.f ? x0 : x1;
            const dissidia::MenuLayer::Point q[5] = {pt(tip, cy, 1.f), pt(tip + sx * h2, in, 1.f), pt(tip + sx * h2, cy + sy * top, 1.f - 6.f * 0.707f / 5.f), pt(tip + sx * (top - far), cy + sy * top, 0.f), pt(tip - sx * far, cy, 0.f)};
            for (int i = 1; i < 4; i++) { v.push_back(q[0]); v.push_back(q[i]); v.push_back(q[i + 1]); }
        }
    }
}
void ready_bar(float x0, float x1, float y, float h, int64_t since, float ga) {
    const bool gm = glow_mesh(); if (gm) { GlowTris v; glow_ring(v, x0, y, x1, y + h, 6.f, 7.f, 7.f, LayerColor{120, 190, 255, ga}); g_layer.mesh(v); }
    g_layer.band(x0 - 7.f, y - 7.f, x1 + 7.f, y + h + 7.f, [&](float x, float yy) {
        const float dx = std::max({x0 - x, x - x1, 0.f}), dy = std::max({y - yy, yy - (y + h), 0.f}), d = std::sqrt(dx * dx + dy * dy);
        if (d > 0.f) return gm ? LayerColor{0, 0, 0, 0} : LayerColor{120, 190, 255, ga * std::clamp(1.f - d / 6.f, 0.f, 1.f)};
        const float e = std::min({x - x0, x1 - x, yy - y, y + h - yy}), t = (yy - y) / h;
        if (e < 1.2f) return LayerColor{226, 234, 255, 1.f};
        if (e < 2.2f) return LayerColor{90, 110, 230, 1.f};
        return LayerColor{58 - 40 * t, 62 - 46 * t, 226 - 80 * t, 1.f}; });
    const std::string s = "READY"; const float em = 8.f, w = g_layer.text(s, true, em, 0, 0, LayerColor{0, 0, 0, 0}, true), tx = (x0 + x1) / 2.f - w / 2.f + 7.f, cy = y + h / 2.f;
    g_layer.text(s, true, em, tx + 0.6f, cy + 3.4f, LayerColor{10, 6, 70, 0.7f}); g_layer.text(s, true, em, tx, cy + 2.8f, LayerColor{255, 255, 255, 1.f});
    const float ax = tx - 15.f, ay = cy + 0.2f, bx = ax + 3.2f, by = cy + 3.4f, cx = ax + 9.5f, cty = cy - 4.f;   // the tick
    auto seg = [](float px, float py, float x1_, float y1_, float x2_, float y2_) { const float vx = x2_ - x1_, vy = y2_ - y1_, u = std::clamp(((px - x1_) * vx + (py - y1_) * vy) / (vx * vx + vy * vy), 0.f, 1.f), ex = px - x1_ - u * vx, ey = py - y1_ - u * vy; return std::sqrt(ex * ex + ey * ey); };
    g_layer.band(ax - 2.f, cy - 6.f, cx + 2.f, cy + 6.f, [&](float x, float yy) { const float d = std::min(seg(x, yy, ax, ay, bx, by), seg(x, yy, bx, by, cx, cty)); return LayerColor{150, 255, 170, std::clamp((1.5f - d) * 2.f, 0.f, 1.f)}; });
    if (const float p = la_shine_p(since); p < 1.f) la_shine(x0, x1, y, h, p, 1.f);
}
void ffao_draw_b(bool host, const FfaoRow* rows, int n, const uint8_t L[10], const std::vector<int>& sel, bool lobby_busy) {
    const int64_t now = steady_ms(); const float dt = g_rb.last ? std::min(0.1f, float(now - g_rb.last) / 1000.f) : 1.f; g_rb.last = now;
    const bool teamplay = dissidia_tagteam_lobby_teamplay();
    const std::vector<int> ord = ffao_display_order(rows, n);
    const int cur_id = sel.empty() ? -1 : sel[std::clamp(g_ffao_cur, 0, int(sel.size()) - 1)];
    // the layout: a ribbon above each team's first row (Teams mode), the rows below it
    const float top = 43.f, bottom = 208.f, rh = n > 6 ? 21.f : n > 4 ? 22.f : 27.f, gap = 2.f, rib = teamplay ? 10.f : 0.f;
    float yy = 0.f; float ty[16] = {}; std::vector<std::pair<int, float>> ribbons; int lastt = -1; float cur_y = 0.f; int tcount[8] = {};
    for (int k = 0; k < n; k++) { const int p = ord[size_t(k)]; const int t = teamplay ? ffao_row_team(rows, n, p) : -1;
        if (teamplay && t != lastt) { if (lastt >= 0) yy += 3.f; ribbons.push_back({t, yy}); yy += rib; lastt = t; }
        if (t >= 0 && t < 8) tcount[t]++; ty[p] = yy; if (p == cur_id) cur_y = yy; yy += rh + gap; }
    const float total = yy;
    // scroll so that the cursor row (with its ribbon) is in view, eased
    float want = g_rb.scroll; const float view = bottom - top;
    if (total <= view) want = 0.f; else if (cur_id >= 0 && cur_id < 100) { if (cur_y - rib - 2.f < want) want = std::max(0.f, cur_y - rib - 2.f); if (cur_y + rh > want + view) want = cur_y + rh - view; } else if (cur_id >= 100) want = std::max(0.f, total - view);
    want = std::clamp(want, 0.f, std::max(0.f, total - view));
    g_rb.scroll += (want - g_rb.scroll) * std::min(1.f, dt * 14.f); if (std::fabs(want - g_rb.scroll) < 0.3f) g_rb.scroll = want;
    // the same rows-shown line as the old screen once the scroll settles (display order; mp_teams12 reads it)
    if (total > view && g_rb.scroll == want) { int a = -1, b = -1; for (int k = 0; k < n; k++) { const float y = ty[ord[size_t(k)]] - want; if (y >= -0.5f && y + rh <= view + 0.5f) { if (a < 0) a = k; b = k; } }
        static int la = -1, lb = -1; if (a >= 0 && (a != la || b != lb)) { la = a; lb = b; std::fprintf(stderr, "[ONLINEMS] players screen: rows %d-%d of %d shown\n", a + 1, b + 1, n); } }
    // each row's y slides toward its place (a team change moves it; ~0.25 s, eased)
    for (int p = 0; p < n && p < 16; p++) {
        if (!g_rb.have[p]) { g_rb.have[p] = true; g_rb.y[p] = ty[p]; g_rb.born[p] = now; }
        const float d = ty[p] - g_rb.y[p]; g_rb.y[p] += d * std::min(1.f, dt * 12.f); if (std::fabs(ty[p] - g_rb.y[p]) < 0.25f) g_rb.y[p] = ty[p];
        static float lastd[16] = {}; if (std::fabs(d) > 4.f && std::fabs(lastd[p]) <= 4.f) std::fprintf(stderr, "[ROSTERB] row %d slides %+.0f px to its team's place\n", p, d); lastd[p] = d;
    }
    for (int p = n; p < 16; p++) g_rb.have[p] = false;
    // The fade of a row scrolled past the list's ends starts outside the list, so the top row (the host's, P1) is not
    // faded when unscrolled.
    static const bool rowfade_old = ENV_HOT("PSPRECOMP_TAGTEAM_ROWFADE_OLD") != nullptr; const float fm = rowfade_old ? 4.f : 10.f;
    auto vis = [&](float y, float h) { const float a = std::clamp((y - (top - fm)) / 6.f, 0.f, 1.f) * std::clamp(((bottom + fm) - (y + h)) / 6.f, 0.f, 1.f); return a; };
    // column heads
    const bool pm = partypanel_on(); const FfaoBud bud = ffao_bud(rows, n);
    const int xnd = (teamplay && !pm) ? std::max(0, dissidia_tagteam_lobby_fpp() - 2) : 0; const float xcw = 22.f, xw = xnd ? xcw * float(xnd) + 6.f : 0.f;
    const float xa = 20.f, xb = 460.f, xm = 132.f, xr = 400.f, xt = xnd ? xm + (xr - xw - xm) / 2.f : 266.f, xx = xr - xw;
    const char* heads[3] = {"MAIN  /  JOB", pm ? "PARTY" : sps_one_each() ? "" : "TAG-IN  /  JOB", teamplay ? (team_locked() ? "" : "TEAM") : "STRENGTH"}; const float hx[3] = {xm, xt, xr};
    for (int i = 0; i < 3; i++) g_layer.text(heads[i], true, 4.6f, hx[i] + 2.f, top - 4.f, LayerColor{90, 94, 150, 1.f});
    if (xnd) g_layer.text(xnd == 1 ? "3RD" : xnd == 2 ? "3RD 4TH" : "3RD 4TH 5TH", true, 4.0f, xx + 1.f, top - 4.f, LayerColor{90, 94, 150, 1.f});
    // team ribbons and the divider line between teams
    for (const auto& rb : ribbons) {
        const float y = top + rb.second - g_rb.scroll; const float a = vis(y, rib); if (a <= 0.f) continue;
        const float keep = g_layer.opacity; g_layer.opacity = keep * a;
        const LayerColor tc = kTeamCol[std::clamp(rb.first, 0, 5)];
        if (rb.second > 0.f) g_layer.band(xa + 6.f, y - 2.2f, xb - 6.f, y - 1.4f, [&](float x, float) { const float t = std::min(x - xa, xb - x) / 60.f; return LayerColor{120, 124, 180, 0.8f * std::min(1.f, t)}; });   // the divider
        g_layer.band(xa, y, xa + 74.f, y + rib - 1.f, [&](float x, float yv) { const float e = (xa + 74.f) - x - (yv - y) * 0.8f; if (e < 0.f) return LayerColor{0, 0, 0, 0}; const float t = (yv - y) / rib; return LayerColor{tc.r * (1.f - 0.25f * t), tc.g * (1.f - 0.25f * t), tc.b * (1.f - 0.25f * t), std::min(1.f, e)}; });
        g_layer.band(xa + 74.f, y + rib - 1.6f, xb, y + rib - 1.f, [&](float x, float) { return LayerColor{tc.r, tc.g, tc.b, 0.55f * std::clamp(1.f - (x - xa - 74.f) / 300.f, 0.f, 1.f)}; });
        const int cnt = rb.first >= 0 && rb.first < 8 ? tcount[rb.first] : 0;
        const std::string lab = std::string("TEAM ") + kTeamLetter[std::clamp(rb.first, 0, 5)];
        g_layer.serif_caps(lab, 7.6f, 0.78f, 0.4f, xa + 6.f, y + rib - 2.4f, LayerColor{255, 255, 255, 1.f});
        const std::string c2 = pm && rb.first >= 0 && rb.first < 8 ? std::to_string(bud.used[rb.first]) + " / " + std::to_string(bud.m) + " fighters" : std::to_string(cnt) + (cnt == 1 ? " fighter" : " fighters");   // (party panel: the team's fighters used / its limit)
        g_layer.text(c2, true, 5.4f, xa + 80.f, y + rib - 2.4f, LayerColor{tc.r * 0.7f, tc.g * 0.7f, tc.b * 0.7f, 1.f});
        g_layer.opacity = keep;
    }
    // rows
    static const char* const test_p = ENV_HOT("PSPRECOMP_TEST_GLOW_PHASE");   // test aid: the breathing held at this phase (0..1)
    static const bool mc_old = ENV_HOT("PSPRECOMP_MENUCACHE_OLD") != nullptr; const float glow_p = mc_old ? float((now / 100) % 16) / 16.f : dissidia::MenuLayer::late_old() ? float((now / 125) % 8) / 8.f : float(now % 1000) / 1000.f, glow = 0.5f + 0.5f * std::sin((test_p ? float(std::atof(test_p)) : glow_p) * 6.2832f);
    GlowTris glows;   // the rows' halos (and Done's), one mesh under whatever is opened on the screen
    float hand_x = -1.f, hand_y = -1.f;
    // The hand points at the field under the cursor (MAIN / JOB / TAG-IN / its JOB / picks 3.. / TEAM / a CPU row's
    // strength), not at the row's left end.
    static const bool fh_old = ENV_HOT("PSPRECOMP_TAGTEAM_FIELDHAND_OLD") != nullptr;
    auto point = [&](float fx, float fy) { if (!fh_old && hand_x < 0.f) { hand_x = fx - 18.f; hand_y = fy - 12.f; } };
    for (int k = 0; k < n; k++) {
        const int p = ord[size_t(k)]; const FfaoRow& r = rows[p]; const bool human = r.kind == 0, mine = human && r.local, editable = mine || (r.kind == 1 && (host || ce_can_edit(rows, n, host, p)));
        const float y = top + (p < 16 ? g_rb.y[p] : ty[p]) - g_rb.scroll, h = rh; const float a = vis(y, h); if (a <= 0.f) continue;
        const bool cur = cur_id == p; const float keep = g_layer.opacity;
        const float bi = p < 16 ? la_ease(float(now - g_rb.born[p]) / 260.f) : 1.f;   // (a row that appears slides in from the right)
        g_layer.opacity = keep * a * bi; if (bi < 1.f) g_layer.set_shift(24.f * (1.f - bi));
        // No glow under the job drawer either (the same late() halo).
        static const bool jg_old = ENV_HOT("PSPRECOMP_TAGTEAM_JOBGLOW_OLD") != nullptr;
        if (editable && !g_pp.open && !ce_modal_up() && (jg_old || !jobmenu_up())) {   // the glow: a soft halo that breathes around the rows this copy may change (not under the party panel: late() parts are drawn after everything, so the halo would land on top of the panel)
            const LayerColor gc = cur ? LayerColor{120, 200, 255, 1.f} : LayerColor{255, 214, 110, 1.f}; const float ga = (cur ? 0.55f : 0.35f) + 0.3f * glow;
            auto halo = [=](float bx0, float by0, float bx1, float by1) { g_layer.band(bx0, by0, bx1, by1, [&](float x, float yv) {
                const float dx = std::max({xa - x, x - xb, 0.f}), dy = std::max({y - yv, yv - (y + h), 0.f}), d = std::sqrt(dx * dx + dy * dy);
                if (d <= 0.f) return LayerColor{0, 0, 0, 0}; return LayerColor{gc.r, gc.g, gc.b, ga * std::clamp(1.f - d / 4.5f, 0.f, 1.f)}; }); };
            const float gs = bi < 1.f ? 24.f * (1.f - bi) : 0.f;
            if (glow_mesh()) glow_ring(glows, xa + gs, y, xb + gs, y + h, 4.5f, 5.f, 4.f, LayerColor{gc.r, gc.g, gc.b, ga * a * bi});
            else if (dissidia::MenuLayer::late_old()) halo(xa - 5.f, y - 4.f, xb + 5.f, y + h + 4.f);
            else g_layer.late([=] { halo(xa - 5.f, y - 4.f, xb + 5.f, y); halo(xa - 5.f, y + h, xb + 5.f, y + h + 4.f); halo(xa - 5.f, y, xa, y + h); halo(xb, y, xb + 5.f, y + h); });
        }
        la_plate(xa, xb, y, h, 0, 5.f);
        if (cur) { const float p2 = la_shine_p(now - g_la.sel_t); if (std::fabs(g_la.sel_y - y) > 0.5f) { g_la.sel_y = y; g_la.sel_t = now; } if (p2 < 1.f) la_shine(xa, xb, y, h, p2, 5.f); }
        // the seat chip (team colour in the Teams mode), the icon and the name
        const LayerColor chip = teamplay ? kTeamCol[std::clamp(ffao_row_team(rows, n, p), 0, 5)] : kSlotCol[p % 6];
        if (k == 0 && ENV_HOT("PSPRECOMP_TAGTEAM_LOG")) {
            static std::string lastl; const float fhh = h - 6.f, fww = std::min(fhh * 96.f / 26.f * 0.82f, 46.f); const int srcw = (ENV_HOT("PSPRECOMP_TAGTEAM_FACECROP_OLD") || fww / fhh >= 96.f / 26.f) ? 96 : std::max(8, static_cast<int>(26.f * fww / fhh + 0.5f));
            char b[160]; std::snprintf(b, sizeof b, "[PSLOOK] top row opacity %.2f, seat chip from %.1f (plate %.1f), face %d of 96 px across for a %.0fx%.0f box", a, ENV_HOT("PSPRECOMP_TAGTEAM_SEATCHIP_OLD") ? xa + 3.f : xa + 5.5f, xa, srcw, fww, fhh);
            if (lastl != b && !g_rb.scroll) { lastl = b; std::fprintf(stderr, "%s\n", b); } }
        // The chip starts after the plate's pointed end, so it stays inside the plate.
        static const bool chip_old = ENV_HOT("PSPRECOMP_TAGTEAM_SEATCHIP_OLD") != nullptr; const float cx0 = chip_old ? xa + 3.f : xa + 5.5f, cx1 = chip_old ? xa + 17.f : xa + 18.5f, ccx = (cx0 + cx1) / 2.f;
        g_layer.band(cx0, y + 2.f, cx1, y + h - 2.f, [&](float, float yv) { const float t = (yv - y) / h; return LayerColor{chip.r * (1.1f - 0.3f * t), chip.g * (1.1f - 0.3f * t), chip.b * (1.1f - 0.3f * t), 1.f}; });
        const int lp = row_local(rows, n, p); const bool lps = g_sps_on && dissidia_split_local_players() > 1;   // split screen: the local players have their own numbers
        { const std::string pn = lps && !human && lp < 0 ? std::string() : "P" + std::to_string(lp > 0 ? lp + 1 : p + 1); const float em = 5.f, w = g_layer.text(pn, true, em, 0, 0, LayerColor{0, 0, 0, 0}, true); g_layer.text(pn, true, em, (chip_old ? xa + 10.f : ccx) - w / 2.f, y + h / 2.f + 1.8f, LayerColor{255, 255, 255, 1.f}); }
        const float is = h - 6.f; rb_icon(r.icon, !human, xa + 21.f, y + 3.f, is, lp > 0 ? kSlotName[lp & 3] : nullptr);
        const float nx = xa + 21.f + is + 4.f;
        std::string who = lp > 0 ? "Player " + std::to_string(lp + 1) : human ? (r.local ? std::string(lps ? "Player 1" : "You") : std::string(r.name)) : std::string("CPU");
        { float em = 6.f; const float mw = xm - nx - 4.f; const float w = g_layer.text(who, true, em, 0, 0, LayerColor{0, 0, 0, 0}, true); if (w > mw) em *= mw / w; g_layer.text(who, true, em, nx, y + h * 0.45f, LayerColor{30, 32, 70, 1.f}); }
        { std::string st; LayerColor sc{110, 114, 160, 1.f};
          if (human) { if (r.host) { st = "HOST"; sc = LayerColor{70, 80, 200, 1.f}; } else if (r.ready) { st = "READY"; sc = LayerColor{40, 150, 80, 1.f}; } else if (!g_sps_on) { st = "not ready"; sc = LayerColor{170, 120, 80, 1.f}; } }
          else if (lp > 0) st = "Local player";
          else { st = kStrName[std::clamp<int>(L[3], 1, 9) - 1]; if (cur && host && g_ffao_fld == 5) { point(nx - 4.f, y + h * 0.8f - 1.5f); const float w = g_layer.text(st, true, 4.6f, 0, 0, LayerColor{0, 0, 0, 0}, true); gs_tri(nx - 3.f, y + h * 0.8f - 1.5f, 2.2f, false, LayerColor{70, 74, 200, 1.f}); gs_tri(nx + w + 3.f, y + h * 0.8f - 1.5f, 2.2f, true, LayerColor{70, 74, 200, 1.f}); sc = LayerColor{60, 60, 220, 1.f}; } }
          g_layer.text(st, true, 4.6f, nx, y + h * 0.8f, sc); }
        // the two fighters: face strip, name (level), job pill
        for (int f = 0; f < (sps_one_each() ? 1 : 2); f++) {
            if (pm && f == 1) { if (cur && mine && g_ffao_fld == 3) point(xt, y + h * 0.5f); pp_cell(r, ffao_row_team(rows, n, p), bud, cur && mine && g_ffao_fld == 3, xt, xr - 4.f, y, h); continue; }   // (the TAG-IN column is the party cell)
            const float x0 = f ? xt : xm, x1 = (f ? (xnd ? xx : xr) : xt) - 6.f; const int ch = f ? r.tag : r.main; const int job = (f ? r.job_tag : r.job) & 15;
            const bool fsel = cur && mine && g_ffao_fld == (f ? 3 : 1), jsel = cur && mine && g_ffao_fld == (f ? 4 : 2);
            const float fh = h - 6.f, fw = fh * 96.f / 26.f * 0.82f;
            const bool lsel = lp > 0 && sps_own_pads() && (f == 1) == (g_sps_f[lp & 3] == 1 && r.tag && !sps_one_each());   // the player's own cursor
            if (fsel || lsel) la_plate(x0 - 2.f, x1, y + 1.5f, h - 3.f, 1, 4.f);
            if (fsel) point(x0 - 1.f, y + h * 0.5f);
            if (lsel) { gs_tri(x0 - 6.f, y + h * 0.5f, 2.8f, false, chip); gs_tri(x1 + 4.f, y + h * 0.5f, 2.8f, true, chip); }
            rb_face(ch, x0 + 1.f, y + 3.f, std::min(fw, 46.f), fh, ch ? 1.f : 0.7f);
            const float tx = x0 + std::min(fw, 46.f) + 4.f;
            std::string nm = ch ? dissidia_tagteam_char_name(static_cast<uint8_t>(ch)) : (human ? (f ? "None" : "...") : "Random");
            if (ch && (human || lp > 0)) nm += ffao_lv_suffix(ch, mine || lp > 0, r.mac);
            { float em = 5.6f; const float mw = x1 - tx - 2.f, w = g_layer.text(nm, true, em, 0, 0, LayerColor{0, 0, 0, 0}, true); if (w > mw) em *= mw / w;
              g_layer.text(nm, true, em, tx, y + h * 0.42f, fsel || lsel ? LayerColor{255, 255, 255, 1.f} : (human && !mine) ? LayerColor{90, 92, 120, 1.f} : LayerColor{36, 38, 70, 1.f}); }
            if (jsel) point(tx - 1.f, y + h * 0.55f + std::min(9.f, h * 0.36f) * 0.5f);
            if (ch || !human) rb_pill(tx, std::min(x1 - 2.f, tx + 66.f), y + h * 0.55f, std::min(9.f, h * 0.36f), kFfaoJob[job], jsel, mine, human && !mine);

        }
        // picks 3.. (FIGHTERS): one face chip each, "+" when empty; the own row's chip under the cursor is lit (Cross: Player Select, Square: take it back)
        for (int q = 0; q < xnd && human; q++) {
            const float cx0 = xx + xcw * float(q), cx1 = cx0 + xcw - 2.f; const int ch = r.x[q]; const bool xsel = cur && mine && g_ffao_fld == 7 + q;
            if (xsel) { la_plate(cx0 - 1.f, cx1 + 1.f, y + 1.5f, h - 3.f, 1, 4.f); point(cx0, y + h * 0.5f); }
            if (ch) rb_face(ch, cx0 + 1.f, y + 3.f, cx1 - cx0 - 2.f, h - 6.f, 1.f);
            else { g_layer.band(cx0 + 1.f, y + 3.f, cx1 - 1.f, y + h - 3.f, [&](float, float) { return LayerColor{200, 204, 225, mine ? 0.8f : 0.45f}; }); const float w = g_layer.text("+", true, 7.f, 0, 0, LayerColor{0, 0, 0, 0}, true); g_layer.text("+", true, 7.f, (cx0 + cx1) / 2.f - w / 2.f, y + h * 0.5f + 2.5f, xsel ? LayerColor{255, 255, 255, 1.f} : LayerColor{110, 114, 160, 1.f}); }
            if (xsel && ch) { const std::string nm = dissidia_tagteam_char_name(static_cast<uint8_t>(ch)) + "  /  " + kFfaoJob[r.xj[q] & 15]; const float w = g_layer.text(nm, true, 4.2f, 0, 0, LayerColor{0, 0, 0, 0}, true); g_layer.text(nm, true, 4.2f, std::min(xb - w, (cx0 + cx1) / 2.f - w / 2.f), y + h + 4.f, LayerColor{40, 42, 90, 1.f}); }
        }
        // the right column: the team pill (Teams mode)
        if (teamplay && !team_locked()) {
            const int tm = ffao_row_team(rows, n, p); const bool tsel = cur && ((mine && g_ffao_fld == 6) || (!human && host));
            const LayerColor tc = kTeamCol[std::clamp(tm, 0, 5)];
            if (tsel && mine && g_ffao_fld == 6) point(xr - 6.f, y + h * 0.5f);
            if (tsel) g_layer.band(xr - 1.f, y + h * 0.5f - 6.5f, xr + 53.f, y + h * 0.5f + 6.5f, [&](float, float) { return LayerColor{255, 255, 255, 0.9f}; });
            rb_pill(xr, xr + 52.f, y + h * 0.5f - 5.5f, 11.f, std::string("TEAM ") + kTeamLetter[std::clamp(tm, 0, 5)], false, true, false, &tc);
            if (tsel) { gs_tri(xr - 5.f, y + h * 0.5f, 2.6f, false, tc); gs_tri(xr + 57.f, y + h * 0.5f, 2.6f, true, tc); }
        } else if (!human && lp <= 0) { const std::string s = kStrName[std::clamp<int>(L[3], 1, 9) - 1]; rb_pill(xr, xb - 6.f, y + h * 0.5f - 5.f, 10.f, s, cur && host, true, !host); }
        if (cur && hand_x < 0.f) { hand_x = xa - 18.f; hand_y = y + h * 0.5f - 12.f; }
        if (bi < 1.f) g_layer.set_shift(0.f);
        g_layer.opacity = keep;
    }
    // "more above / below" marks
    if (g_rb.scroll > 0.5f) gs_tri(240.f, top + 2.f, 3.f, false, LayerColor{70, 74, 200, 0.8f});
    if (g_rb.scroll < total - view - 0.5f) { const std::string m = "more below"; const float w = g_layer.text(m, true, 4.4f, 0, 0, LayerColor{0, 0, 0, 0}, true); g_layer.text(m, true, 4.4f, 240.f - w / 2.f, bottom + 6.f, LayerColor{90, 94, 160, 1.f}); }
    // the buttons: ADD CPU TEAM / DONE (host), READY (member), side by side; the status under them
    const float by = 212.f, bh = 14.f; int ncpu_rows = 0; for (int i = 0; i < n; i++) if (rows[i].kind == 1) ncpu_rows++; const bool can_add = host && n < ffa_seats_max() && ncpu_rows < 12 && !dissidia_tagteam_lobby_preset();
    const float bw = 120.f, bgap = 12.f, nb = can_add ? 2.f : 1.f, bx0 = 240.f - (bw * nb + bgap * (nb - 1.f)) / 2.f;
    if (can_add) { la_row(bx0, bx0 + bw, by, bh, cur_id == 100, "Add CPU team", "", false, 6.2f); }
    const float b2_ = can_add ? bx0 + bw + bgap : bx0;
    if (host) la_row(b2_, b2_ + bw, by, bh, cur_id == 101, "Done", "", false, 6.6f);
    else { bool me = false; for (int i = 0; i < n; i++) if (rows[i].kind == 0 && rows[i].local) me = rows[i].ready;
        if (!host && dissidia_tagteam_cpuedit_on() && partypanel_on() && !dissidia_tagteam_lobby_preset()) {
            const float a0 = 240.f - bw - bgap / 2.f; la_row(a0, a0 + bw, by, bh, cur_id == 103, "Add CPU", "", false, 6.2f); }
        const float b2 = (!host && dissidia_tagteam_cpuedit_on() && partypanel_on() && !dissidia_tagteam_lobby_preset()) ? 240.f + bgap / 2.f : b2_;
        static const bool look_old = ENV_HOT("PSPRECOMP_TAGTEAM_READYLOOK_OLD") != nullptr; static bool was = false; static int64_t on_t = 0; if (me && !was) on_t = now; was = me;
        if (me && !look_old) ready_bar(b2 - 6.f, b2 + bw + 6.f, by - 2.f, bh + 4.f, now - on_t, 0.35f + 0.4f * glow);
        else if (me) { la_plate(b2, b2 + bw, by, bh, 0, 7.f); const float w = g_layer.text("Ready!", true, 6.6f, 0, 0, LayerColor{0, 0, 0, 0}, true); g_layer.text("Ready!", true, 6.6f, b2 + bw / 2.f - w / 2.f, by + bh / 2.f + 2.4f, LayerColor{40, 150, 80, 1.f}); if (cur_id == 102) la_hand(b2 - 22.f, by + bh / 2.f - 12.f); }
        else la_row(b2, b2 + bw, by, bh, cur_id == 102, "Ready", "", false, 6.6f); }
    int wait_n = 0; if (host) for (int i = 0; i < n; i++) if (rows[i].kind == 0 && !rows[i].host && !rows[i].local && !rows[i].ready) wait_n++;
    // A chime when the last member turns ready, and Done breathes while everybody is ready.
    static const bool cue_old = ENV_HOT("PSPRECOMP_TAGTEAM_READYCUE_OLD") != nullptr;
    if (host && !cue_old) { int others = 0; for (int i = 0; i < n; i++) if (rows[i].kind == 0 && !rows[i].local) others++;
        static int last_wait = -1; if (others > 0 && wait_n == 0 && last_wait > 0) { {   // id 8, retail's notice-window chime (FUN_0892DC48), not 2;
                static const int se = ENV_HOT("PSPRECOMP_TAGTEAM_READYSE_OLD") ? 2 : ENV_HOT("PSPRECOMP_TAGTEAM_READY_SE") ? std::atoi(ENV_HOT("PSPRECOMP_TAGTEAM_READY_SE")) : 8;
                play_se(nullptr, nullptr, se); std::fprintf(stderr, "[TTREADY] everybody is ready: the host's chime (sound %d)\n", se); } } last_wait = others > 0 ? wait_n : -1;
        if (wait_n == 0) { const float gx0 = b2_, gx1 = b2_ + bw, ga = 0.45f + 0.4f * glow;
            if (glow_mesh()) { if (!g_pp.open && !ce_modal_up() && !jobmenu_up()) glow_plate(glows, gx0, gx1, by, bh, LayerColor{255, 214, 110, ga}); }
            else g_layer.late([=] { g_layer.band(gx0 - 7.f, by - 6.f, gx1 + 7.f, by + bh + 6.f, [&](float x, float yv) {
                // (the button's own shape: la_plate's pointed ends, c = min(9, h / 2); d = how far outside it)
                const float c = std::min(9.f, bh * 0.5f), ex = std::min(x - gx0, gx1 - x), dyc = std::fabs(yv - (by + bh * 0.5f));
                const float half = bh * 0.5f * std::min(1.f, ex / c), d = (dyc - half) * (ex < c ? 0.707f : 1.f);
                if (d <= 0.f) return LayerColor{0, 0, 0, 0}; return LayerColor{255, 214, 110, ga * std::clamp(1.f - d / 5.f, 0.f, 1.f)}; }); }); } }
    const bool me_ready = ffao_me_ready(rows, n, host);
    std::string st = host ? (wait_n ? ("Waiting for " + std::to_string(wait_n) + (wait_n == 1 ? " player" : " players") + " to be ready") : std::string(!g_sps_on ? "Everybody is ready: Done opens the Battle Lobby" : sps_own_pads() ? "Everybody on their own row: Left / Right fighter, {cross} set and equipment, {triangle} job. Player 1: Done" : dissidia_tagteam_lobby_preset() ? "Pick your fighters, then Done starts the battle" : "Pick your fighters, then Done opens the Battle Lobby"))
                          : (lobby_busy ? std::string("The host is setting up the match...") : me_ready ? std::string("You are ready: waiting for the host") : std::string("Pick your fighters, then Ready"));
    st = dissidia::prompt_text(st);
    { const float w = g_layer.text(st, true, 5.2f, 0, 0, LayerColor{0, 0, 0, 0}, true); g_layer.text(st, true, 5.2f, 240.f - w / 2.f, by + bh + 9.f, LayerColor{70, 72, 130, 1.f}); }
    g_layer.mesh(glows);   // (here, not late(): the hand, the panels and the dialogs come over it)
    if (hand_x >= 0.f && cur_id < 100 && !jobmenu_up() && !g_pp.open && !ce_modal_up()) { la_hand(hand_x, hand_y);
        static const bool hl = ENV_HOT("PSPRECOMP_TAGTEAM_HANDLOG") != nullptr; static int lx = -1, lf = -1; if (hl && (int(hand_x) != lx || g_ffao_fld != lf)) { lx = int(hand_x); lf = g_ffao_fld; std::fprintf(stderr, "[HAND] row id %d field %d: hand at %.0f,%.0f\n", cur_id, g_ffao_fld, hand_x, hand_y); } }
    if (pm) pp_strip(rows, n, bud);
    if (pm || (g_pp.row < n && g_pp.row >= 0 && rows[g_pp.row].kind == 1)) pp_draw(host, rows, n, L, bud);
    ce_draw(rows, n);
}
float g_ffao_white = 0.f; int g_ffao_ttl = 0;   // the offline trips: a white fade over the screen, a short layer life
void ffao_publish() {
    if (g_ffao_white > 0.f) { const float w = std::min(1.f, g_ffao_white); g_layer.late([=] { g_layer.band(0.f, 0.f, kScrW, 272.f, [&](float, float) { return LayerColor{255, 255, 255, w}; }); }); }
    g_layer.tag("ffao"); g_layer.publish(); prop_mark(true, ENV_HOT("PSPRECOMP_TAGTEAM_FFAFLASH_OLD") ? 120 : 1000);
}
void spl_draw(const FfaoRow* rows, int n, int humans, const uint8_t* L);
void ffao_draw(bool ready, bool host, const FfaoRow* rows, int n, int humans, const uint8_t L[10], const std::vector<int>& sel, bool lobby_busy, bool started, float prog) {
    // A state drawn for the first time takes 20-30 ms or more to rasterise, longer than a short layer life, which would
    // let the retail Group Battle screen show. The layer lives 1 s without a publish.
    { static int64_t lastp = 0; const int64_t nw = steady_ms(); if (lastp && nw - lastp > 90) std::fprintf(stderr, "[FFAFLASH] overlay gap: %d ms between two frames of the players screen\n", int(nw - lastp)); lastp = nw; }
    ge_draw_set_game_layer_ttl(g_ffao_ttl ? g_ffao_ttl : ENV_HOT("PSPRECOMP_TAGTEAM_FFAFLASH_OLD") ? 120 : 1000); g_layer.begin(std::max(2, psp_sddialog::output_scale()));
    if (ready && !started && g_spl_on && spl_wanted()) { spl_draw(rows, n, humans, L); ffao_publish(); return; }
    const char* const ttl_sub = partypanel_on() ? "" : "Pick your fighter and your team";   // (the party panel's rule strip has that place; the line under the buttons says what to do)
    gs_background(); if (const int pr = dissidia_tagteam_lobby_preset()) gs_title(pr == 1 ? "TEAM 1 VS 1" : pr == 2 ? "TEAM 2 VS 2" : "TEAM 3 VS 3", ttl_sub); else if (dissidia_tagteam_lobby_teamplay() && !ENV_HOT("PSPRECOMP_TAGTEAM_TEAMS12_OLD")) gs_title("CUSTOM", ttl_sub); else gs_title("FREE-FOR-ALL", "Every fighter for themselves");
    if (!ready && !started) {   // a loading bar: how far the match is toward the setup screen (members seated, then the screen's own countdown)
        const float x0 = 90.f, x1 = 390.f, y0 = 128.f, y1 = 144.f, pr = std::clamp(prog, 0.f, 1.f);
        const char* t = "Loading"; const float w = g_layer.text(t, true, 8.f, 0, 0, LayerColor{0, 0, 0, 0}, true); g_layer.text(t, true, 8.f, (kScrW - w) / 2.f, 116.f, LayerColor{40, 42, 80, 1.f});
        g_layer.band(x0 - 2.f, y0 - 2.f, x1 + 2.f, y1 + 2.f, [&](float, float) { return LayerColor{70, 72, 130, 1.f}; });
        g_layer.band(x0, y0, x1, y1, [&](float, float) { return LayerColor{214, 218, 238, 1.f}; });
        if (pr > 0.f) g_layer.band(x0, y0, x0 + (x1 - x0) * pr, y1, [&](float, float yy) { const float v = (yy - y0) / (y1 - y0); return LayerColor{70 + 50 * v, 80 + 50 * v, 200.f - 20 * v, 1.f}; });
        char pc[16]; std::snprintf(pc, sizeof pc, "%d%%", int(pr * 100.f + 0.5f)); const float w2 = g_layer.text(pc, true, 6.6f, 0, 0, LayerColor{0, 0, 0, 0}, true); g_layer.text(pc, true, 6.6f, (kScrW - w2) / 2.f, y1 + 16.f, LayerColor{60, 62, 120, 1.f});
        gs_footer("{circle}: leave");
        ffao_publish(); return;
    }
    if (started) {
        const char* t = "Starting the battle..."; const float w = g_layer.text(t, true, 9.f, 0, 0, LayerColor{0, 0, 0, 0}, true); g_layer.text(t, true, 9.f, (kScrW - w) / 2.f, 140.f, LayerColor{40, 42, 80, 1.f});
        ffao_publish(); return;
    }
    if (rosterb_on()) {   // mock-up B
        ffao_draw_b(host, rows, n, L, sel, lobby_busy);
        const char* mf = modal_footer(host, rows, n, sel.empty() ? -1 : sel[std::clamp(g_ffao_cur, 0, int(sel.size()) - 1)]);
        gs_footer(mf ? mf : ffao_me_ready(rows, n, host) ? "Cross: not ready   Circle: leave" : partypanel_on() ? pp_footer(host, rows, n) : lobby_footer(host));
        jobmenu_draw(); leavedlg_draw(); ffao_publish(); return;
    }
    const float xa = 24.f, xb = 456.f, cx[6] = {0.f, 26.f, 104.f, 182.f, 260.f, 338.f};
    const char* head[6] = {"", "MAIN", "JOB", "TAG-IN", "JOB", "STRENGTH"};
    for (int f = 1; f < 6; f++) g_layer.text(head[f], true, 5.6f, cx[f] + 36.f, 42.f, LayerColor{80, 84, 140, 1.f});
    const int teams = std::min(ffa_seats_max(), n); std::string help; const bool teamplay = dissidia_tagteam_lobby_teamplay();
    const bool tight = teams > 4 || (host && n >= 4 && ffa_seats_max() > 4);
    const float step = tight ? 23.f : 36.f, rh = tight ? 21.f : 32.f, ty = tight ? 8.f : 10.f, vy = tight ? 18.f : 25.f, ny = tight ? 16.f : 22.f;
    // Six rows show at once; the list scrolls with the cursor and a line says how many rows are above or below.
    static int first = 0; const int vis = std::min(teams, 6);
    { const int cr = sel.empty() ? -1 : sel[std::clamp(g_ffao_cur, 0, int(sel.size()) - 1)]; if (cr >= 0 && cr < 100) { if (cr < first) first = cr; if (cr >= first + vis) first = cr - vis + 1; } first = std::clamp(first, 0, std::max(0, teams - vis));
      static int lf = -1; if (teams > vis && lf != first) { lf = first; std::fprintf(stderr, "[ONLINEMS] players screen: rows %d-%d of %d shown\n", first + 1, first + vis, teams); } }
    if (first > 0) { const std::string m = std::to_string(first) + " MORE ABOVE"; g_layer.text(m, true, 5.f, xa, 36.f, LayerColor{200, 90, 60, 1.f}); }
    if (first + vis < teams) { const std::string m = std::to_string(teams - first - vis) + " MORE BELOW"; g_layer.text(m, true, 5.f, xa, 46.f + step * float(vis) + 9.f, LayerColor{200, 90, 60, 1.f}); }
    for (int p = first; p < first + vis; p++) {
        const FfaoRow& r = rows[p]; const float y = 46.f + step * float(p - first), h = rh; const bool human = r.kind == 0;
        const bool cur = !sel.empty() && sel[std::clamp(g_ffao_cur, 0, int(sel.size()) - 1)] == p;
        const bool mine = human && r.local, editable = mine || (r.kind == 1 && host);
        gs_card(xa, y, xb, y + h);
        const LayerColor col = kSlotCol[p];
        g_layer.band(xa, y, xa + 30.f, y + h, [&](float, float) { return col; });
        g_layer.text(kSlotName[p], true, tight ? 8.f : 10.f, xa + 4.f, y + ny, LayerColor{255, 255, 255, 1.f});
        std::string who = human ? (r.local ? std::string("You") : std::string(r.name)) + (r.host ? "  (host)" : r.ready ? "  - READY" : "  - not ready") : std::string("CPU team");
        if (teamplay) {   // the row's team as a pill at the top right; the own row's TEAM field / the host's CPU rows (Cross) change it
            const int tmv = ffao_row_team(rows, n, p); const bool tsel = cur && ((human && mine && g_ffao_fld == 6) || (!human && host));
            const LayerColor tc = kTeamCol[std::clamp(tmv, 0, 5)]; const float px0 = xb - 62.f, px1 = xb - 6.f, py0 = y + 2.f, py1 = y + (tight ? 10.f : 12.f);
            g_layer.band(px0 - (tsel ? 2.f : 0.f), py0 - (tsel ? 1.f : 0.f), px1 + (tsel ? 2.f : 0.f), py1 + (tsel ? 1.f : 0.f), [&](float, float) { return tsel ? LayerColor{255, 255, 255, 1.f} : tc; });
            if (tsel) g_layer.band(px0, py0, px1, py1, [&](float, float) { return tc; });
            const std::string tl = std::string("TEAM ") + kTeamLetter[std::clamp(tmv, 0, 5)]; const float tw0 = g_layer.text(tl, true, 5.f, 0, 0, LayerColor{0, 0, 0, 0}, true);
            g_layer.text(tl, true, 5.f, (px0 + px1) / 2.f - tw0 / 2.f, py1 - 2.f, LayerColor{255, 255, 255, 1.f});
        }
        g_layer.text(who, true, tight ? 4.8f : 5.4f, xa + 36.f, y + ty, editable || !human ? LayerColor{110, 114, 160, 1.f} : LayerColor{150, 150, 170, 1.f});
        std::string vals[6];
        if (human) { vals[1] = r.main ? dissidia_tagteam_char_name(static_cast<uint8_t>(r.main)) + ffao_lv_suffix(r.main, mine, r.mac) : "..."; vals[2] = r.main ? kFfaoJob[r.job & 15] : "-"; vals[3] = r.tag ? dissidia_tagteam_char_name(static_cast<uint8_t>(r.tag)) + ffao_lv_suffix(r.tag, mine) : "None"; vals[4] = r.tag ? kFfaoJob[r.job_tag & 15] : "-"; }
        else { vals[1] = r.main ? dissidia_tagteam_char_name(static_cast<uint8_t>(r.main)) : std::string("Random"); vals[2] = kFfaoJob[r.job & 15]; vals[3] = r.tag ? dissidia_tagteam_char_name(static_cast<uint8_t>(r.tag)) : std::string("Random"); vals[4] = kFfaoJob[r.job_tag & 15]; vals[5] = kStrName[std::clamp<int>(L[3], 1, 9) - 1]; }
        for (int f = 1; f < 6; f++) {
            if (vals[f].empty()) continue;
            const bool fsel = cur && g_ffao_fld == f && ((human && mine && f <= 4) || (!human && host && f == 5));
            const float fx0 = cx[f] + 36.f - 6.f, fx1 = (f == 5 ? xb : cx[f + 1] + 36.f) - 6.f;
            if (fsel) g_layer.band(fx0, y + (tight ? 9.f : 12.f), fx1, y + h - (tight ? 1.f : 3.f), [&](float, float yy) { return LayerColor{90 + 40 * (yy - y) / h, 96 + 40 * (yy - y) / h, 200.f, 1.f}; });
            const bool grey = human ? !mine : !host;
            float em = 6.4f; { const float mw = (f == 5 ? xb : cx[f + 1] + 36.f) - (cx[f] + 36.f) - 8.f, tw = g_layer.text(vals[f], true, em, 0, 0, LayerColor{0, 0, 0, 0}, true); if (tw > mw) em *= mw / tw; }   // (long names shrink to their column)
            g_layer.text(vals[f], true, tight ? std::min(em, 5.6f) : em, cx[f] + 36.f, y + vy, fsel ? LayerColor{255, 255, 255, 1.f} : grey ? LayerColor{140, 140, 160, 1.f} : LayerColor{40, 42, 65, 1.f});
            if (cur && g_ffao_fld == f && (f == 2 || f == 4) && human && mine) { const int j = (f == 2 ? r.job : r.job_tag) & 15; help = std::string(kFfaoJob[j]) + ": " + kFfaoFx[j]; }
        }
    }
    if (host && n < ffa_seats_max()) gs_row(170.f, 310.f, 46.f + step * float(vis) + 2.f, tight ? 13.f : 15.f, !sel.empty() && sel[std::clamp(g_ffao_cur, 0, int(sel.size()) - 1)] == 100, "+ ADD CPU TEAM", "", false, 6.6f);
    if (!host) { bool me = false; for (int i = 0; i < n; i++) if (rows[i].kind == 0 && rows[i].local) me = rows[i].ready; if (me) { g_layer.band(170.f, 205.f, 310.f, 219.f, [&](float, float) { return LayerColor{170, 172, 190, 1.f}; }); const float w = g_layer.text("READY", true, 7.2f, 0, 0, LayerColor{0, 0, 0, 0}, true); g_layer.text("READY", true, 7.2f, 240.f - w / 2.f, 215.f, LayerColor{110, 112, 135, 1.f}); } else gs_row(170.f, 310.f, 205.f, 14.f, !sel.empty() && sel[std::clamp(g_ffao_cur, 0, int(sel.size()) - 1)] == 102, "READY", "", false, 7.2f); }
    if (host) gs_row(170.f, 310.f, 205.f, 14.f, !sel.empty() && sel[std::clamp(g_ffao_cur, 0, int(sel.size()) - 1)] == 101, "DONE", "", false, 7.2f);
    std::string st;
    int wait_n = 0; if (host) for (int i = 0; i < n; i++) if (rows[i].kind == 0 && !rows[i].host && !rows[i].local && !rows[i].ready) wait_n++;
    if (host) st = wait_n ? ("Waiting for " + std::to_string(wait_n) + " player(s) to be ready") : std::string("Everybody is ready: DONE opens the Battle Lobby");
    else st = lobby_busy ? "The host is setting up the match..." : "Pick your fighter, then press READY";
    if (help.empty()) { const float w = g_layer.text(st, true, 6.2f, 0, 0, LayerColor{0, 0, 0, 0}, true); g_layer.text(st, true, 6.2f, (kScrW - w) / 2.f, 199.f, LayerColor{60, 62, 120, 1.f}); }
    (void)humans;
    if (!jobmenu_old()) help.clear();
    gs_footer(lobby_footer(host), help);
    jobmenu_draw(); leavedlg_draw();
    ffao_publish();
}
// The players screen's actions over the debug socket's G command: "G tt.<action>" is queued for the game thread, run on
// the screen's next tick and answered with the outcome. state, pick main|tag, job main|tag <0-15>, team <0-5>, cpu_team
// <k> <0-5>, strength <1-9>, add_cpu, remove_cpu, ready, done. clock (any screen): the battle's seconds, for test presses.
//
// ERR not-on-players-screen when the screen is not up.
struct FfaoEvent { std::string cmd, reply; bool done = false, ok = false; };
std::mutex g_ev_mu; std::condition_variable g_ev_cv; std::vector<std::shared_ptr<FfaoEvent>> g_ev_q;   // (shared: the game may answer after the caller timed out)
bool ffao_event_handler(const char* cmd, std::string* reply) {
    if (std::strncmp(cmd, "tt.", 3) != 0) { *reply = "unknown (tt.<action>)"; return false; }
    if (std::strcmp(cmd, "tt.clock") == 0) { char b[32]; std::snprintf(b, sizeof b, "%.2f", dissidia_battle_age() / 60.f); *reply = b; return true; }   // answered here, any screen: seconds of battle (0: none runs)
    if (!g_ffao_own.load()) { if (std::strcmp(cmd, "tt.state") == 0) { *reply = "{\"screen\":false}"; return true; } *reply = "not-on-players-screen"; return false; }
    const auto ev = std::make_shared<FfaoEvent>(); ev->cmd = cmd + 3;
    std::unique_lock<std::mutex> lk(g_ev_mu); g_ev_q.push_back(ev);
    if (!g_ev_cv.wait_for(lk, std::chrono::seconds(4), [&] { return ev->done; })) { g_ev_q.erase(std::remove(g_ev_q.begin(), g_ev_q.end(), ev), g_ev_q.end()); *reply = g_ffao_own.load() ? "timeout" : "not-on-players-screen"; return false; }
    *reply = ev->reply; return ev->ok;
}
struct FfaoEventReg { FfaoEventReg() { if (!ENV_HOT("PSPRECOMP_TAGTEAM_EVENTS_OFF")) psp_debug_socket_set_game_handler(ffao_event_handler); } } g_ffao_event_reg;
// one queued action per tick; `pressed` gets the press it stands for (with the cursor / field put on its target first)
void ffao_events(FfaoRow* rows, int n, const std::vector<int>& sel, bool host, int humans, uint8_t L[10], uint32_t& pressed) {
    std::shared_ptr<FfaoEvent> ev; { std::lock_guard<std::mutex> lk(g_ev_mu); if (!g_ev_q.empty()) { ev = g_ev_q.front(); g_ev_q.erase(g_ev_q.begin()); } }
    if (!ev) return;
    auto finish = [&](bool ok, const std::string& r) { std::lock_guard<std::mutex> lk(g_ev_mu); ev->ok = ok; ev->reply = r; ev->done = true; g_ev_cv.notify_all(); std::fprintf(stderr, "[EVENT] tt.%s -> %s %s\n", ev->cmd.c_str(), ok ? "OK" : "ERR", r.c_str()); };
    char a1[16] = {}; int x = -1, y = -1; const int na = std::sscanf(ev->cmd.c_str(), "%*s %15s %d", a1, &y); (void)na; std::sscanf(ev->cmd.c_str(), "%*s %d %d", &x, &y);
    const std::string verb = ev->cmd.substr(0, ev->cmd.find(' '));
    int own = -1; for (int i = 0; i < n; i++) if (rows[i].kind == 0 && rows[i].local) own = i;
    auto aim = [&](int id, int fld) -> bool { for (size_t k = 0; k < sel.size(); k++) if (sel[k] == id) { g_ffao_cur = static_cast<int>(k); if (fld) g_ffao_fld = fld; return true; } return false; };
    if (verb == "state") {
        std::string s = "{\"screen\":" + std::string(g_ffao_own.load() ? "true" : "false") + ",\"host\":" + (host ? "true" : "false") + ",\"humans\":" + std::to_string(humans) + ",\"rows\":[";
        for (int i = 0; i < n; i++) { const FfaoRow& r = rows[i]; char b[240]; std::snprintf(b, sizeof b, "%s{\"kind\":%d,\"local\":%d,\"main\":%d,\"tag\":%d,\"job\":%d,\"job_tag\":%d,\"team\":%d,\"ready\":%d,\"x\":[%d,%d,%d]}", i ? "," : "", r.kind, r.local, r.main, r.tag, r.job, r.job_tag, ffao_row_team(rows, n, i), r.ready, r.x[0], r.x[1], r.x[2]); s += b; }
        s += "],\"panel\":[" + std::to_string(g_pp.open ? 1 : 0) + "," + std::to_string(g_pp.row) + "," + std::to_string(g_pp.slot) + "],\"cursor\":" + std::to_string(sel.empty() ? -1 : sel[std::clamp(g_ffao_cur, 0, int(sel.size()) - 1)]) + ",\"field\":" + std::to_string(g_ffao_fld) + ",\"drawer\":" + (jobmenu_up() ? "true" : "false") + ",\"cpuedit\":[" + (dissidia_tagteam_cpuedit_on() ? "1," : "0,") + (g_cpk.open ? "1," : "0,") + (g_ccf.open ? "1" : "0") + "],\"roster\":[";
        { uint8_t ros[40]; const int rn = dissidia_tagteam_roster(ros); for (int i = 0; i < rn; i++) s += (i ? "," : "") + std::to_string(ros[i]); } s += "]}";
        finish(true, s); return;
    }
    if (g_ffao_started) { finish(false, "the battle is starting"); return; }
    if (verb == "fpp") { if (!host) { finish(false, "host only"); return; } const bool ok_ = fpp_step_floor(x < 0 ? -1 : 1); finish(ok_, std::string(ok_ ? "FIGHTERS " : "FIGHTERS floor: stays ") + std::to_string(dissidia_tagteam_lobby_fpp())); return; }
    if (verb == "party") {   // the party panel: party open | party cpu <k> | party slot <n> | party close
        if (!partypanel_on()) { finish(false, "the party panel is off (FIGHTERS below 3, or PARTYPANEL_OLD)"); return; }
        if (std::strcmp(a1, "close") == 0) { g_pp.open = false; g_cpk.open = false; g_ccf.open = false; finish(true, "closed"); return; }
        if (std::strcmp(a1, "slot") == 0) { if (!g_pp.open) { finish(false, "not open"); return; } g_pp.slot = std::max(0, y); finish(true, "slot " + std::to_string(g_pp.slot)); return; }
        const int row = std::strcmp(a1, "cpu") == 0 ? humans + y : own; if (row < 0 || row >= n || (!host && row != own && !ce_can_edit(rows, n, host, row))) { finish(false, "no such row"); return; }
        aim(row, 3); pp_open(row, 0, "event"); finish(true, "open"); return; }
    if (verb == "xpick" && a1[0] >= '3' && a1[0] <= '5' && !a1[1]) {
        const int k = a1[0] - '3'; if (k + 3 > dissidia_tagteam_lobby_fpp()) { finish(false, "the host's FIGHTERS limit is " + std::to_string(dissidia_tagteam_lobby_fpp())); return; }
        if (own < 0 || !rows[own].main) { finish(false, "pick a main first"); return; } if (y < 1 || y > 31) { finish(false, "char 1-31"); return; }
        if ((dissidia_tagteam_ffa_taken_slot(2 + k) >> y) & 1) { finish(false, "taken"); return; }
        dissidia_tagteam_ffa_pick_x(k, y); finish(true, "picked"); return; }
    if (verb == "char") {   // the own MAIN / TAG-IN by char id, the Player Select's result
        // without the grid walk (the same call the Player Select ends in); refused when another player has that fighter
        const bool tg = std::strcmp(a1, "tag") == 0; if (!tg && std::strcmp(a1, "main") != 0) { finish(false, "char main|tag <1-31>"); return; }
        if (own < 0) { finish(false, "no own row"); return; } if (y < 1 || y > 31) { finish(false, "char 1-31"); return; } if (tg && !rows[own].main) { finish(false, "pick a main first"); return; }
        if ((dissidia_tagteam_ffa_taken(tg) >> y) & 1) { finish(false, "taken"); return; }
        dissidia_tagteam_ffa_pick(tg, y); finish(true, std::string(tg ? "tag-in " : "main ") + std::to_string(y)); return; }
    if (verb == "pick" && a1[0] >= '3' && a1[0] <= '5' && !a1[1]) { const int k = a1[0] - '3'; if (k + 3 > dissidia_tagteam_lobby_fpp()) { finish(false, "the host's FIGHTERS limit is " + std::to_string(dissidia_tagteam_lobby_fpp())); return; }
        if (own < 0 || !rows[own].main) { finish(false, "pick a main first"); return; } if (!aim(own, 7 + k)) { finish(false, "no own row"); return; }
        if (partypanel_on()) { const FfaoBud eb = ffao_bud(rows, n); const int et = ffao_row_team(rows, n, own); if (!rows[own].x[k] && pp_room(eb, et) <= 0) { finish(false, "team full (" + std::to_string(eb.used[et]) + " / " + std::to_string(eb.m) + ")"); return; } pp_open(own, 2 + k, "event"); }
        pressed |= BTN_CROSS; finish(true, std::string(k == 0 ? "3rd" : k == 1 ? "4th" : "5th") + ": Player Select"); return; }
    if (verb == "pick") { const bool tg = std::strcmp(a1, "tag") == 0; if (own < 0 || !aim(own, tg ? 3 : 1)) { finish(false, "no own row"); return; }
        if (tg && partypanel_on()) { const FfaoBud eb = ffao_bud(rows, n); const int et = ffao_row_team(rows, n, own); if (!rows[own].tag && pp_room(eb, et) <= 0) { finish(false, "team full (" + std::to_string(eb.used[et]) + " / " + std::to_string(eb.m) + ")"); return; } pp_open(own, 1, "event"); }
        pressed |= BTN_CROSS; finish(true, tg ? "tag-in: Player Select" : "main: Player Select"); return; }
    if (verb == "job" && a1[0] >= '3' && a1[0] <= '5' && !a1[1]) {
        const int k = a1[0] - '3'; if (own < 0 || !rows[own].x[k]) { finish(false, "no fighter there"); return; } if (y < 0 || y > 15) { finish(false, "job 0-15"); return; }
        aim(own, 7 + k); jobmenu_open(rows[own].xj[k], rows[own].x[k], false, false, own, 7 + k); g_jm.t0 -= 1000; g_jm.cur = y;
        const int j = jobmenu_input(nullptr, nullptr, BTN_CROSS);
        if (j >= 0 && j < 16) { dissidia_tagteam_ffa_xjob(k, j); finish(true, kFfaoJob[j]); } else { jobmenu_close(); finish(false, job_advanced(y) ? std::string("advanced job: combine ") + kJobCombo[y] : std::string("refused")); }
        return;
    }
    if (verb == "job") {
        const bool tg = std::strcmp(a1, "tag") == 0; if (own < 0) { finish(false, "no own row"); return; }
        const int ch = tg ? rows[own].tag : rows[own].main; if (ch <= 0) { finish(false, "no fighter there"); return; }
        if (y < 0 || y > 15) { finish(false, "job 0-15"); return; }
        if (jobmenu_old()) { ffao_set_job(rows[own], tg, y); finish(true, kFfaoJob[y]); return; }
        aim(own, tg ? 4 : 2); jobmenu_open(tg ? rows[own].job_tag : rows[own].job, ch, tg, false, own, tg ? 4 : 2); g_jm.t0 -= 1000; g_jm.cur = y;   // (the drawer as a player opens it; its Cross decides)
        const int j = jobmenu_input(nullptr, nullptr, BTN_CROSS);
        if (j >= 0 && j < 16) { ffao_set_job(rows[own], tg, j); finish(true, kFfaoJob[j]); }
        else { jobmenu_close(); finish(false, job_advanced(y) ? std::string("advanced job: combine ") + kJobCombo[y] : std::string("refused")); }
        return;
    }
    if (verb == "cpu") {   // cpu set <k> <slot> <char|0> <job|-1> | cpu del <k> <slot> (slot 0: the confirm) | cpu confirm | cpu cancel | cpu add | cpu pick <k> <slot>
        int k = -1, q = -1, c = 0, j = -1; std::sscanf(ev->cmd.c_str(), "%*s %*s %d %d %d %d", &k, &q, &c, &j);
        if (std::strcmp(a1, "confirm") == 0 || std::strcmp(a1, "cancel") == 0) { if (!g_ccf.open) { finish(false, "no confirm open"); return; } g_ccf.remove = std::strcmp(a1, "confirm") == 0; ce_modal_input(rows, n, host, std::strcmp(a1, "confirm") == 0 ? BTN_CROSS : BTN_CIRCLE); finish(true, a1); return; }
        if (std::strcmp(a1, "add") == 0) { if (!host && !aim(103, 0)) { finish(false, "no ADD CPU button (CPU edits off?)"); return; } const int r = ce_do(CE_ADD, host ? std::max(0, k) : 0, 0, 0, -1, rows, n, host); finish(r <= 0, r < 0 ? "asked the host" : ce_why(r)); return; }
        const int row = humans + k; if (k < 0 || row >= n || rows[row].kind != 1) { finish(false, "no CPU row " + std::to_string(k)); return; }
        if (!ce_can_edit(rows, n, host, row)) { const int own = ce_own(rows, n); finish(false, !dissidia_tagteam_cpuedit_on() ? "CPU edits off" : (own >= 0 && ffao_row_team(rows, n, own) != ffao_row_team(rows, n, row)) ? "not your team's CPU" : "cannot edit"); return; }
        aim(row, 5);
        if (std::strcmp(a1, "pick") == 0) { pp_open(row, std::max(0, q), "event"); ce_pick_open(rows, n, row, k, std::max(0, q), pp_slot_ch(rows[row], std::max(0, q)) == 0); finish(true, "grid open"); return; }
        if (std::strcmp(a1, "del") == 0 && q == 0) { g_ccf = CeConfirm{true, k, row}; std::fprintf(stderr, "[CPUEDIT] remove CPU row %d? (confirm)\n", k); finish(true, "confirm open"); return; }
        if (std::strcmp(a1, "del") == 0 || std::strcmp(a1, "set") == 0) { const int r = std::strcmp(a1, "del") == 0 ? ce_do(CE_DEL, k, q, 0, -1, rows, n, host) : ce_do(CE_SET, k, q, c, j, rows, n, host); finish(r <= 0, r < 0 ? "asked the host" : ce_why(r)); return; }
        finish(false, "cpu set|del|confirm|cancel|add|pick"); return; }
    if (verb == "team") { if (!dissidia_tagteam_lobby_teamplay()) { finish(false, "not the Teams mode"); return; } if (team_locked()) { finish(false, "Team 1 vs 1: the teams are fixed"); return; } if (dissidia_tagteam_lobby_preset() && (x < 0 || x > 1)) { finish(false, "team 0-1 (two teams)"); return; } if (x < 0 || x > 5) { finish(false, "team 0-5"); return; } dissidia_tagteam_set_my_team(x); finish(true, std::string("team ") + kTeamLetter[x]); return; }
    if (verb == "cpu_team") {
        if (!host) { finish(false, "host only"); return; } const int row = humans + x; if (x < 0 || row >= n || rows[row].kind != 1 || y < 0 || y > 3) { finish(false, "cpu_team <k> <0-3>"); return; }
        for (int s = 0; s < 4 && dissidia_tagteam_cpu_row_team(x) != y; s++) dissidia_tagteam_cpu_row_team_step(x, 1);
        aim(row, 5); finish(dissidia_tagteam_cpu_row_team(x) == y, std::string("CPU row ") + std::to_string(x) + " team " + kTeamLetter[std::clamp(dissidia_tagteam_cpu_row_team(x), 0, 5)]); return;
    }
    if (verb == "strength") { if (!host) { finish(false, "host only"); return; } if (x < 1 || x > 9) { finish(false, "strength 1-9"); return; } L[3] = static_cast<uint8_t>(x); L[0] = 3; dissidia_tagteam_lobby_set(L); finish(true, kStrName[x - 1]); return; }
    if (verb == "add_cpu") { if (!host || !aim(100, 0)) { finish(false, host ? "the players screen is full" : "host only"); return; } pressed |= BTN_CROSS; finish(true, "CPU team added"); return; }
    if (verb == "remove_cpu") { int last = -1; for (int i = 0; i < n; i++) if (rows[i].kind == 1) last = i; if (!host || last < 0 || !aim(last, 5)) { finish(false, host ? "no CPU row" : "host only"); return; } pressed |= BTN_SQUARE; g_ce_noconfirm = true; finish(true, "CPU team removed"); return; }
    if (verb == "ready") { g_pp.open = false; if (host || !aim(102, 1)) { finish(false, "members only"); return; } if (own >= 0 && !rows[own].main) { finish(false, "pick a fighter first"); return; } pressed |= BTN_CROSS; finish(true, rows[own].ready ? "ready off" : "ready on"); return; }
    if (verb == "done") { g_pp.open = false; if (!host || !aim(101, 1)) { finish(false, "host only"); return; } pressed |= BTN_CROSS; finish(true, "done pressed (the Battle Lobby opens when everybody is ready)"); return; }
    finish(false, "unknown action " + verb);
}
void ffao_draw_cpu_jobs() {
    static uint32_t rs = 0; rs = rs * 1664525u + 1013904223u + static_cast<uint32_t>(steady_ms()); for (int k = 0; k < 4; k++) { rs = rs * 1664525u + 1013904223u; g_ffao_cpu_job[k] = static_cast<uint8_t>(((rs >> 16) % 16) | (((rs >> 20) % 16) << 4)); }
        if (!cpuplan_old_menu()) { for (int k = 0; k < 4; k++) { const int a = dissidia_game_rand(), b = dissidia_game_rand(); g_ffao_cpu_job[k] = static_cast<uint8_t>((jobmenu_old() ? a % 16 : a % 10) | ((jobmenu_old() ? b % 16 : b % 10) << 4)); }
            const uint8_t sd = static_cast<uint8_t>(dissidia_game_rand() & 0xFF); dissidia_tagteam_set_cpu_seed(sd); std::fprintf(stderr, "[CPUPLAN] host drew the CPU jobs %02X %02X %02X %02X and seed byte %02X with the game's rand()\n", g_ffao_cpu_job[0], g_ffao_cpu_job[1], g_ffao_cpu_job[2], g_ffao_cpu_job[3], sd); }
        else if (!jobmenu_old()) for (int k = 0; k < 4; k++) g_ffao_cpu_job[k] = static_cast<uint8_t>((g_ffao_cpu_job[k] & 15) % 10 | (((g_ffao_cpu_job[k] >> 4) % 10) << 4));
        dissidia_tagteam_set_cpu_jobs(g_ffao_cpu_job);
}
std::vector<int> ffao_sel(const FfaoRow* rows, int n, bool host) {   // the ids the cursor can reach, in display order
    std::vector<int> sel;
    if (!host) { const bool ced = partypanel_on() && dissidia_tagteam_cpuedit_on() && !dissidia_tagteam_lobby_preset();
        for (int i : ffao_display_order(rows, n)) if ((rows[i].kind == 0 && rows[i].local) || (ced && ce_can_edit(rows, n, false, i))) sel.push_back(i);
        if (ced) sel.push_back(103); sel.push_back(102); }
    else { for (int i : ffao_display_order(rows, n)) if ((rows[i].kind == 0 && rows[i].local) || rows[i].kind == 1) sel.push_back(i); if (n < ffa_seats_max() && [&] { int k = 0; for (int i = 0; i < n; i++) if (rows[i].kind == 1) k++; return k < 12; }() && !dissidia_tagteam_lobby_preset()) sel.push_back(100); sel.push_back(101); }
    return sel;
}
struct PsHost { bool online, list, setup, host, busy; };   // what hosts the players screen this frame: the online setup screen, or the offline Mode Select (sps_frame)
void sps_players(const FfaoRow* rows, int n, int humans); void sps_back(); void sps_pick(int field); void sps_done(const FfaoRow* rows, int n, int humans, const uint8_t* L);
void spl_open(); bool spl_input(uint32_t pressed);
void ps_frame(const PsHost& H) {   // one frame of the players screen: input, events, drawing. Shared by the online and the offline flow
    const int64_t now = steady_ms(); const bool list = H.list, setup = H.setup, host = H.host, busy = H.busy;
    FfaoRow rows[16]; uint8_t L[10]; int humans = 0; const int n = ffao_rows(rows, L, &humans);
    { bool rdy = false; for (int i = 0; i < n; i++) if (rows[i].kind == 0 && rows[i].local) rdy = rows[i].ready; if (rdy && ffao_my_sig(rows, n) != g_ffao_rsig) { dissidia_tagteam_set_my_ready(false); std::fprintf(stderr, "[ONLINEMS] free-for-all: my row changed: READY cleared\n"); } }
    const std::vector<int> sel = ffao_sel(rows, n, host);
    const uint32_t b = g_raw_pad.load(std::memory_order_relaxed); uint32_t pressed = dir_repeat(b, b & ~g_prev_buttons, true); g_prev_buttons = b;

    g_ffao_own.store(true);
    { static bool rl = false; static int lc = -9; if (list && !rl) std::fprintf(stderr, "[ONLINEMS] free-for-all: setup screen ready, picks enabled\n"); rl = list;
      const int cid = sel.empty() ? -1 : sel[std::clamp(g_ffao_cur, 0, int(sel.size()) - 1)]; const bool moved = (cid != lc && lc != -9) || (g_ffao_fld != g_ffao_lf && g_ffao_lf != -9); if (cid != lc) { lc = cid; std::fprintf(stderr, "[ONLINEMS] ffao cursor row id %d (%d rows, %d humans)\n", cid, n, humans); } if (g_ffao_fld != g_ffao_lf) { g_ffao_lf = g_ffao_fld; std::fprintf(stderr, "[ONLINEMS] ffao field %d (row id %d)\n", g_ffao_lf, cid); }
      if (moved && now - g_ffao_dir_ms < 300 && !menuse_old()) play_se(nullptr, nullptr, 1); }   //    //
    { static const bool lf_old = ENV_HOT("PSPRECOMP_TAGTEAM_LOBBYFIRST_OLD") != nullptr;
      if (H.online && host && list && !lf_old && !g_ffao_pre_done && !g_ffao_started && dissidia_tagteam_lobby_teamplay()) {
          g_ffao_pre_done = true; g_ffao_pre = true; g_dlg_mode = 2; g_lob_sp = false; g_dlg_bp = false; g_dlg_sp = false; g_dlg_open = true; g_lob_row = 0;
          std::fprintf(stderr, "[ONLINEMS] Teams: the Battle Lobby first (the members pick meanwhile)\n"); return; } }
    if (const int pr = dissidia_tagteam_lobby_preset(); pr && !g_ffao_started) {   // two teams; the host fills each team's free places with CPU rows
        int own = -1; for (int i = 0; i < n; i++) if (rows[i].kind == 0 && rows[i].local) own = i;
        if (own >= 0 && ffao_row_team(rows, n, own) > 1) dissidia_tagteam_set_my_team(ffao_row_team(rows, n, own) & 1);
        if (host) {
            int hum[2] = {}; for (int i = 0; i < n; i++) if (rows[i].kind == 0) hum[ffao_row_team(rows, n, i) & 1]++;
            const int want = dissidia_tagteam_presets_full_old() ? std::max(0, 2 * pr - humans) : std::max(0, pr - hum[0]) + std::max(0, pr - hum[1]); int have = 0;   // (a team with more players than places does not take the other team's CPUs)
            for (int i = 0; i < n; i++) if (rows[i].kind == 1) have++;
            static int logged = -1;   // log the fill once per count (also when the rows were already right)
            if (have != want) { ffao_set_cpus(L, humans, want); std::fprintf(stderr, "[ONLINEMS] Team %d vs %d: %d CPU row(s) for %d player(s)\n", pr, pr, want, humans); logged = pr * 100 + want * 10 + humans; }
            else { if (logged != pr * 100 + want * 10 + humans) { logged = pr * 100 + want * 10 + humans; std::fprintf(stderr, "[ONLINEMS] Team %d vs %d: %d CPU row(s) for %d player(s)\n", pr, pr, want, humans); } int cnt[2] = {}; for (int i = 0; i < n; i++) if (rows[i].kind == 0) cnt[ffao_row_team(rows, n, i) & 1]++;
                const int mt = !H.online && !dissidia_tagteam_sp_plan_rules() && own >= 0 ? ffao_row_team(rows, n, own) & 1 : -1;   // offline on the seat rules CPU row 0 is the other slot fighter: an enemy
                for (int k = 0; k < want; k++) { const int t = mt >= 0 ? mt ^ (~k & 1) : cnt[0] < pr ? 0 : 1; cnt[t]++; for (int s2 = 0; s2 < 4 && dissidia_tagteam_cpu_row_team(k) != t; s2++) dissidia_tagteam_cpu_row_team_step(k, 1); } }
        }
    }
    if (!g_ffao_started && dissidia_tagteam_budget_on() && list) {   // the limit can drop or two members take the last place at once: the highest seat's last pick goes back, every copy decides the same
        static int64_t lt = 0; const FfaoBud tb = ffao_bud(rows, n);
        for (int t = 0; t < 8 && now - lt > 700; t++) if (tb.hard[t] > tb.m) {
            int who = -1; for (int i = 0; i < n; i++) if (rows[i].kind == 0 && std::clamp(ffao_row_team(rows, n, i), 0, 7) == t && (rows[i].tag || rows[i].x[0] || rows[i].x[1] || rows[i].x[2])) who = i;
            if (who >= 0 && rows[who].local) { lt = now; const FfaoRow& w = rows[who]; int q = 2; while (q >= 0 && !w.x[q]) q--; char b[110];
                if (q >= 0) { dissidia_tagteam_ffa_pick_x(q, -1); std::snprintf(b, sizeof b, "TEAM %c is over its %d fighters: your %s pick went back", kTeamLetter[std::clamp(t, 0, 5)], tb.m, q == 0 ? "3RD" : q == 1 ? "4TH" : "5TH"); }
                else { dissidia_tagteam_ffa_pick(true, -1); std::snprintf(b, sizeof b, "TEAM %c is over its %d fighters: your tag-in went back", kTeamLetter[std::clamp(t, 0, 5)], tb.m); }
                ge_draw_toast(b, 3500); std::fprintf(stderr, "[PARTYPANEL] over the limit: %s\n", b); }
            break; } }
    // A team never has more members than FIGHTERS. A member whose team was never picked and is over the limit moves to
    // the team with the most room; if every team stays full, the host raises FIGHTERS to the biggest team's size (5 at
    // most), with a toast.
    if (!g_ffao_started && partypanel_on() && list) {
        const bool preset = dissidia_tagteam_lobby_preset() != 0;   // (two teams, no other team to move to)
        int mem[8] = {}; for (int i = 0; i < n; i++) mem[std::clamp(ffao_row_team(rows, n, i), 0, 7)]++;
        const int m = dissidia_tagteam_lobby_fpp(); const int own = ce_own(rows, n); static int64_t over_t = 0, move_t = 0;
        int mx = 0; for (int t = 0; t < 8; t++) mx = std::max(mx, mem[t]);
        if (mx <= m) over_t = 0; else if (!over_t) over_t = now;
        if (!preset && own >= 0 && dissidia_tagteam_my_team() >= 4 && mem[std::clamp(ffao_row_team(rows, n, own), 0, 7)] > m && now - move_t > 1000) {
            int bt = -1; for (int t = 0; t < 4; t++) if (mem[t] < m && (bt < 0 || mem[t] < mem[bt])) bt = t;
            if (bt >= 0) { move_t = now; dissidia_tagteam_set_my_team(bt); char b[96]; std::snprintf(b, sizeof b, "Your team was full: you play on TEAM %c", kTeamLetter[bt]); ge_draw_toast(b, 3000); std::fprintf(stderr, "[PARTYPANEL] floor: %s\n", b); } }
        if (host && over_t && now - over_t > 1500 && m < 5) { over_t = now; const int want = std::min(5, mx); while (dissidia_tagteam_lobby_fpp() < want) { const int was = dissidia_tagteam_lobby_fpp(); dissidia_tagteam_lobby_fpp_step(1); if (dissidia_tagteam_lobby_fpp() == was) break; }
            char b[110]; std::snprintf(b, sizeof b, "A team has %d members: FIGHTERS rose to %d", mx, dissidia_tagteam_lobby_fpp()); ge_draw_toast(b, 3500); std::fprintf(stderr, "[PARTYPANEL] floor: %s\n", b); }
    }
    ffao_events(rows, n, sel, host, humans, L, pressed);   // a harness's queued action (debug socket G tt.<action>)
    if (jobmenu_up() && g_jm.slot >= 0 && g_jm.slot < n && (rows[g_jm.slot].local || (g_jm.field >= 20 && ce_can_edit(rows, n, host, g_jm.slot))) && !g_ffao_started) {   // the job drawer has the pad
        const int j = jobmenu_input(nullptr, nullptr, pressed); pressed = 0;
        if (j >= 0 && j < 16) { if (g_jm.field >= 20) ce_do(CE_SET, g_jm.slot - humans, g_jm.field - 20, 0, j, rows, n, host); else if (g_jm.field >= 7) dissidia_tagteam_ffa_xjob(g_jm.field - 7, j); else ffao_set_job(rows[g_jm.slot], g_jm.tag, j); }
    } else if (jobmenu_up() && !g_jm.closing) jobmenu_close();
    if (ce_modal_up()) { if (g_ffao_started || !cpupick_on()) { g_cpk.open = false; g_ccf.open = false; } else { ce_modal_input(rows, n, host, pressed); pressed = 0; } }
    if (!H.online && !g_ffao_started && spl_wanted()) {   // the split choosing screen has every pad
        if (g_spl_n != dissidia_split_local_players()) spl_open();
        if (g_spl_on) {
            if (!spl_input(pressed)) return;   // (back to the Mode Select, or a trip to the game's Player Select)
            pressed = 0;
            if (!g_spl_on && dissidia_tagteam_lobby_teamplay() && !partypanel_on()) {   // no CPU to choose for: the battle starts
                FfaoRow r2[16]; uint8_t L2[10]; int h2 = 0; const int n2 = ffao_rows(r2, L2, &h2); bool cpus = false; for (int i = 0; i < n2; i++) cpus = cpus || (r2[i].kind == 1 && row_local(r2, n2, i) < 0);
                if (!cpus) { sps_done(r2, n2, h2, L2); return; } }
            if (!g_spl_on) for (size_t k = 0; k < sel.size(); k++) if (sel[k] == 101) g_ffao_cur = static_cast<int>(k);   // everybody is ready: the cursor on Done
        } else if ((pressed & BTN_CIRCLE) && !g_pp.open) { spl_open(); pressed = 0; play_se(nullptr, nullptr, 1); }
    }
    if (!H.online && g_sps_on && !g_ffao_started && sps_own_pads() && !g_spl_on) { sps_players(rows, n, humans); if (g_sps_trip > 0) return; }
    if (!H.online && (pressed & BTN_CIRCLE) && !g_pp.open) { sps_back(); return; }
    if (g_lvd.open) { if (g_ffao_started) leavedlg_close("closed: the battle starts"); else leavedlg_input(pressed); pressed = 0; }
    else if ((pressed & BTN_CIRCLE) && leavedlg_on() && list && !g_ffao_started && !g_pp.open) { g_lvd = LeaveDlg{true, false}; pressed = 0; play_se(nullptr, nullptr, 2); std::fprintf(stderr, "[LEAVEDLG] open\n"); }
    if (!g_ffao_started && !sel.empty() && !(busy && !host)) {
        g_ffao_cur = std::clamp(g_ffao_cur, 0, int(sel.size()) - 1);
        bool locked = false; if (!host) for (int i = 0; i < n; i++) if (rows[i].kind == 0 && rows[i].local && rows[i].ready) locked = true;
        if (locked) { g_ffao_cur = int(sel.size()) - 1; pressed &= (BTN_CROSS | BTN_CIRCLE); }   // ready = the READY button greyed, the cursor locked on it until Cross takes the ready back
        if (g_pp.open && (partypanel_on() || (!cpupanel_old() && g_pp.row >= humans))) {   // the party panel has the pad
            int pi = -1; for (size_t k = 0; k < sel.size(); k++) if (sel[k] == g_pp.row) pi = int(k);
            if (locked || pi < 0 || g_pp.row >= n) g_pp.open = false;
            else {
                const FfaoBud pb = ffao_bud(rows, n); const FfaoRow& pr = rows[g_pp.row]; const int pt2 = ffao_row_team(rows, n, g_pp.row); const bool pmine = pr.kind == 0 && pr.local;
                const bool pcpu = pr.kind == 1 && ce_can_edit(rows, n, host, g_pp.row); const int cap = pcpu ? pp_cpu_cap(pr, pb, pt2) : pp_cap(pr, pb, pt2), pk = g_pp.row - humans;
                g_ffao_cur = pi; g_pp.slot = std::clamp(g_pp.slot, 0, cap - 1);
                const uint32_t pp = pressed; pressed = 0; const int sl = g_pp.slot, ch = pp_slot_ch(pr, sl);
                if (pp & BTN_UP) g_pp.slot = std::max(0, sl - 1);
                else if (pp & BTN_DOWN) g_pp.slot = std::min(cap - 1, sl + 1);
                else if (pp & BTN_CIRCLE) { g_pp.open = false; play_se(nullptr, nullptr, 1); std::fprintf(stderr, "[PARTYPANEL] closed\n"); }
                else if (pcpu && (pp & BTN_TRI)) { if (ch) { jobmenu_open(pp_slot_job(pr, sl), ch, sl == 1, false, g_pp.row, 20 + sl); play_se(nullptr, nullptr, 1); } }
                else if (pcpu && (pp & BTN_SQUARE)) { if (ch && sl == 0 && dissidia_tagteam_lobby_preset()) ce_toast(CE_PRESET, rows, n); else if (sl > 0 && !pb.on) {} else if (ch && sl == 0) { g_ccf = CeConfirm{true, pk, g_pp.row}; std::fprintf(stderr, "[CPUEDIT] remove CPU row %d? (confirm)\n", pk); } else if (ch) ce_do(CE_DEL, pk, sl, 0, -1, rows, n, host); }
                else if (pcpu && (pp & BTN_CROSS)) { if (!ch && pb.used[std::clamp(pt2, 0, 7)] >= pb.m) ce_toast(CE_FULL, rows, n, pt2); else { ce_pick_open(rows, n, g_pp.row, pk, sl, !ch); play_se(nullptr, nullptr, 1); } }
                else if (pmine && (pp & BTN_TRI)) { if (ch) { jobmenu_open(pp_slot_job(pr, sl), ch, sl == 1, false, g_pp.row, sl == 0 ? 2 : sl == 1 ? 4 : 7 + (sl - 2)); play_se(nullptr, nullptr, 1); } }
                else if (pmine && (pp & BTN_SQUARE)) { if (sl == 1 && ch) dissidia_tagteam_ffa_pick(true, -1); else if (sl >= 2 && ch) dissidia_tagteam_ffa_pick_x(sl - 2, -1); }
                else if (pmine && (pp & BTN_CROSS)) {
                    if (sl > 0 && !pr.main) ge_draw_toast("Pick your main fighter first", 2500);
                    else if (!ch && pp_room(pb, pt2) <= 0) { char b[96]; std::snprintf(b, sizeof b, "TEAM %c is full: %d / %d fighters", kTeamLetter[std::clamp(pt2, 0, 5)], pb.used[std::clamp(pt2, 0, 7)], pb.m); ge_draw_toast(b, 3000); std::fprintf(stderr, "[PARTYPANEL] refused: %s\n", b); }
                    else { g_ffao_fld = sl == 0 ? 1 : sl == 1 ? 3 : 7 + (sl - 2); pressed = BTN_CROSS; g_pp_pick = true; }
                }
            }
        }
        if (pressed & (BTN_UP | BTN_DOWN | BTN_LEFTK | BTN_RIGHT)) g_ffao_dir_ms = steady_ms();   // (the cursor sound: a move within 300 ms of this)
        if (pressed & BTN_UP) { g_ffao_cur = (g_ffao_cur + int(sel.size()) - 1) % int(sel.size()); }
        if (pressed & BTN_DOWN) { g_ffao_cur = (g_ffao_cur + 1) % int(sel.size()); }
        // Roster B draws ADD CPU TEAM and DONE side by side, so Left / Right go between them.
        if (static const bool lr_old = ENV_HOT("PSPRECOMP_TAGTEAM_BTNLR_OLD") != nullptr; !lr_old && rosterb_on() && (sel[g_ffao_cur] == 100 || sel[g_ffao_cur] == 101) && (pressed & (BTN_LEFTK | BTN_RIGHT))) {
            const int want = (pressed & BTN_RIGHT) ? 101 : 100; for (size_t k = 0; k < sel.size(); k++) if (sel[k] == want) g_ffao_cur = static_cast<int>(k);
            pressed &= ~(BTN_LEFTK | BTN_RIGHT); }
        // A member's ADD CPU (103) and READY (102) are side by side too.
        if (static const bool lr2_old = ENV_HOT("PSPRECOMP_TAGTEAM_BTNLR2_OLD") != nullptr; !lr2_old && rosterb_on() && (sel[g_ffao_cur] == 102 || sel[g_ffao_cur] == 103) && (pressed & (BTN_LEFTK | BTN_RIGHT))) {
            const int want = (pressed & BTN_RIGHT) ? 102 : 103; for (size_t k = 0; k < sel.size(); k++) if (sel[k] == want) g_ffao_cur = static_cast<int>(k);
            pressed &= ~(BTN_LEFTK | BTN_RIGHT); }
        const int id = sel[g_ffao_cur]; const bool human = id < 100 && rows[id].kind == 0, cpu = id < 100 && rows[id].kind == 1;
        const bool tplay = dissidia_tagteam_lobby_teamplay();   // field 6 = TEAM, left of MAIN on his own row
        const int xn = (rosterb_on() && human && rows[id].local) ? std::max(0, dissidia_tagteam_lobby_fpp() - 2) : 0;
        if (g_ffao_fld >= 7 && g_ffao_fld - 7 >= xn) g_ffao_fld = 4;
        if (partypanel_on() && human && rows[id].local && g_ffao_fld == 6 && (pressed & BTN_LEFTK)) { g_ffao_fld = 3; pressed &= ~BTN_LEFTK; }
        // roster B draws TEAM at the right end, so Left from it goes to the field before it (the last pick chip, else
        // the TAG-IN's JOB; the JOB skip below goes on to TAG-IN when that has no fighter).
        static const bool teamleft_old = ENV_HOT("PSPRECOMP_TAGTEAM_TEAMLEFT_OLD") != nullptr;
        if (human && (pressed & BTN_RIGHT)) g_ffao_fld = g_ffao_fld == 6 ? 1 : (g_ffao_fld == 4 && xn > 0) ? 7 : (g_ffao_fld >= 7) ? (g_ffao_fld < 6 + xn ? g_ffao_fld + 1 : (tplay && rows[id].local) ? 6 : 1) : (g_ffao_fld == 4 && rosterb_on() && tplay && rows[id].local) ? 6 : std::min(4, g_ffao_fld + 1);
        else if (human && (pressed & BTN_LEFTK)) g_ffao_fld = (g_ffao_fld == 6 && !teamleft_old && rosterb_on()) ? (xn > 0 ? 6 + xn : 4) : g_ffao_fld == 6 ? 6 : (g_ffao_fld >= 7) ? (g_ffao_fld == 7 ? 4 : g_ffao_fld - 1) : (g_ffao_fld == 1 && tplay && rows[id].local) ? 6 : std::max(1, g_ffao_fld - 1);
        // Roster B draws no JOB pill for an empty MAIN / TAG-IN, so Left / Right skip that JOB field (twice at most:
        // field 2 then 4).
        if (static const bool js_old = ENV_HOT("PSPRECOMP_TAGTEAM_JOBSKIP_OLD") != nullptr; !js_old && rosterb_on() && human && rows[id].local && (pressed & (BTN_LEFTK | BTN_RIGHT)))
            for (int g = 0; g < 2 && ((g_ffao_fld == 2 && rows[id].main == 0) || (g_ffao_fld == 4 && rows[id].tag == 0)); g++)
                g_ffao_fld = (pressed & BTN_RIGHT) ? (g_ffao_fld == 4 ? (xn > 0 ? 7 : (tplay ? 6 : 3)) : 3) : g_ffao_fld - 1;
        if (human && g_ffao_fld >= 7 && rows[id].local && (pressed & BTN_CROSS) && rows[id].x[g_ffao_fld - 7] > 0 && !jobmenu_old() && !g_pp_pick) { jobmenu_open(rows[id].xj[g_ffao_fld - 7], rows[id].x[g_ffao_fld - 7], false, false, id, g_ffao_fld); play_se(nullptr, nullptr, 1); pressed &= ~BTN_CROSS; }   // (a chip with a fighter: Cross = its job drawer; Square takes the fighter back)
        if (human && g_ffao_fld >= 7 && rows[id].local && (pressed & BTN_SQUARE)) { if (rows[id].x[g_ffao_fld - 7]) dissidia_tagteam_ffa_pick_x(g_ffao_fld - 7, -1); pressed &= ~BTN_SQUARE; }   // (Square: that pick taken back)
        if (partypanel_on() && !g_pp_pick && (g_ffao_fld == 4 || g_ffao_fld >= 7)) g_ffao_fld = (pressed & BTN_LEFTK) ? 3 : (tplay && human && rows[id].local) ? 6 : 1;   // (the TAG-IN pick and the chips are the party panel's now)
        if (sps_one_each() && human && (g_ffao_fld == 3 || g_ffao_fld == 4)) g_ffao_fld = (pressed & BTN_LEFTK) ? (rows[id].main ? 2 : 1) : 6;   // (no TAG-IN column)
        if (g_ffao_fld == 6 && !(tplay && human && rows[id].local)) g_ffao_fld = 1;
        else if (g_ffao_fld == 6 && team_locked()) g_ffao_fld = (pressed & BTN_LEFTK) ? (xn > 0 ? 6 + xn : 4) : 1;   // (Team 1 vs 1: no TEAM field, Left wraps to the last field)
        if (human && g_ffao_fld == 6 && (pressed & (BTN_CROSS | BTN_SQUARE))) {
            const int nt = dissidia_tagteam_lobby_preset() ? (ffao_row_team(rows, n, id) ^ 1) & 1 : (ffao_row_team(rows, n, id) + ((pressed & BTN_SQUARE) ? 3 : 1)) & 3;
            const FfaoBud tb = ffao_bud(rows, n);
            if (tb.on && nt != ffao_row_team(rows, n, id) && tb.hard[nt] + std::max(1, pp_filled(rows[id])) > tb.m) { char b[110]; std::snprintf(b, sizeof b, "TEAM %c has no room for %d fighters (%d / %d)", kTeamLetter[nt], std::max(1, pp_filled(rows[id])), tb.hard[nt], tb.m); ge_draw_toast(b, 3200); std::fprintf(stderr, "[PARTYPANEL] team change refused: %s\n", b); }
            else dissidia_tagteam_set_my_team(nt);
            pressed &= ~(BTN_CROSS | BTN_SQUARE); }
        if (cpu && !H.online && g_sps_on && (pressed & BTN_CROSS) && row_local(rows, n, id) > 0 && ce_can_edit(rows, n, host, id)) { sps_pick(1); g_sps_row = id - humans; pressed &= ~(BTN_CROSS | BTN_TRI); std::fprintf(stderr, "[SPSHARED] for player %d\n", row_local(rows, n, id) + 1); return; }   // split screen: a local player's fighter, set and equipment in the game's own Player Select
        if (cpu && host && dissidia_tagteam_lobby_preset() && !cpupanel_old() && (pressed & BTN_CROSS)) pressed |= BTN_TRI;   // (its Cross has nothing else to do: the CPU's panel)
        if (cpu && dissidia_tagteam_lobby_preset()) pressed &= ~(BTN_CROSS | BTN_SQUARE);   // (the preset fills and balances the CPU rows itself)
        if (cpu && tplay && host && (pressed & BTN_CROSS)) { int h = 0; for (int i = 0; i < n; i++) if (rows[i].kind == 0) h++; dissidia_tagteam_cpu_row_team_step(id - h, 1); pressed &= ~BTN_CROSS;
            if (dissidia_tagteam_budget_on()) { FfaoRow r2[16]; uint8_t L2[10]; int h2 = 0; const int n2 = ffao_rows(r2, L2, &h2); const FfaoBud b2 = ffao_bud(r2, n2); const int t2 = ffao_row_team(r2, n2, id);
                if (b2.hard[std::clamp(t2, 0, 7)] > b2.m) { dissidia_tagteam_cpu_row_team_step(id - h, -1); char b[110]; std::snprintf(b, sizeof b, "TEAM %c is full: a CPU needs a place (%d / %d)", kTeamLetter[std::clamp(t2, 0, 5)], b2.hard[std::clamp(t2, 0, 7)] - 1, b2.m); ge_draw_toast(b, 3200); std::fprintf(stderr, "[PARTYPANEL] CPU team change refused: %s\n", b); } } }
        if (!human) g_ffao_fld = 5;
        if (human && g_ffao_fld == 5) g_ffao_fld = 1;
        if (partypanel_on() && !g_pp.open && id < 100 && (((pressed & BTN_CROSS) && human && rows[id].local && g_ffao_fld == 3) || ((pressed & BTN_CROSS) && cpu && !host) || (pressed & BTN_TRI))) { pp_open(id, 0, "pad"); pressed &= ~(BTN_CROSS | BTN_TRI); }   // (Cross on the PARTY cell of his row, Triangle on any row the cursor can reach)
        if (cpu && host && !partypanel_on() && !cpupanel_old() && (pressed & BTN_TRI) && ce_can_edit(rows, n, host, id)) { pp_open(id, 0, "pad"); play_se(nullptr, nullptr, 2); pressed &= ~(BTN_CROSS | BTN_TRI); }   // the CPU's fighters and jobs
        if (cpu && host && !partypanel_on() && (pressed & (BTN_CROSS | BTN_TRI)) && ce_can_edit(rows, n, host, id)) { ce_pick_open(rows, n, id, id - humans, 0, false); play_se(nullptr, nullptr, 2); pressed &= ~(BTN_CROSS | BTN_TRI); }   // the CPU's fighter grid
        if (human && (g_ffao_fld == 2 || g_ffao_fld == 4) && rows[id].local && (pressed & BTN_CROSS) && !jobmenu_old()) {   // Cross opens the job drawer
            const bool tg = g_ffao_fld == 4; const int ch = tg ? rows[id].tag : rows[id].main; if (ch > 0) { jobmenu_open(tg ? rows[id].job_tag : rows[id].job, ch, tg, false, id, g_ffao_fld); play_se(nullptr, nullptr, 1); }
            pressed &= ~(BTN_CROSS | BTN_SQUARE);
        }
        if (!jobmenu_old()) pressed &= (human && (g_ffao_fld == 2 || g_ffao_fld == 4)) ? ~BTN_SQUARE : ~0u;
        if (human && (g_ffao_fld == 2 || g_ffao_fld == 4) && rows[id].local && (pressed & (BTN_CROSS | BTN_SQUARE))) {   // the job of ONE fighter: the main's or the tag-in's
            const bool tg = g_ffao_fld == 4; if ((tg ? rows[id].tag : rows[id].main) > 0) { const int cj = tg ? rows[id].job_tag : rows[id].job; ffao_set_job(rows[id], tg, (cj + ((pressed & BTN_SQUARE) ? 15 : 1)) & 15); }
            pressed &= ~(BTN_CROSS | BTN_SQUARE);
        }
        if (cpu && host && (pressed & (BTN_LEFTK | BTN_RIGHT))) { L[3] = static_cast<uint8_t>(std::clamp<int>(L[3] + ((pressed & BTN_RIGHT) ? 1 : -1), 1, 9)); L[0] = 3; dissidia_tagteam_lobby_set(L); }
        if (cpu && (pressed & BTN_SQUARE) && ce_can_edit(rows, n, host, id) && !g_ce_noconfirm) { g_ccf = CeConfirm{true, id - humans, id}; pressed &= ~BTN_SQUARE; std::fprintf(stderr, "[CPUEDIT] remove CPU row %d? (confirm)\n", id - humans); }
        else if (cpu && (pressed & BTN_SQUARE) && host && ce_can_edit(rows, n, host, id)) { ce_do(CE_DEL, id - humans, 0, 0, -1, rows, n, host); pressed &= ~BTN_SQUARE; }   // (the test verb remove_cpu: no confirm)
        g_ce_noconfirm = false;
        if (cpu && host && (pressed & BTN_SQUARE)) { const int mx = teams12_on() ? ffa_seats_max() : 4; const int c = std::max(0, std::min(mx, std::clamp<int>(L[1], 2, mx)) - humans); ffao_set_cpus(L, humans, teams12_on() && humans + c - 1 == 5 && five_skipped() ? c - 2 : c - 1); }
        if (pressed & BTN_CROSS) {
            if (id == 100) { const int mx = ffa_seats_max(); const int c = L[2] ? std::max(0, std::min(mx, std::clamp<int>(L[1], 2, mx)) - humans) : 0; const int add = humans + c + 1 == 5 && five_skipped() ? 2 : 1;
                // With the team budget a new CPU row goes to the team with the most room (the floor rule below raises
                // FIGHTERS if every team is full).
                int room[4] = {}; bool inuse[4] = {}; const bool steer = partypanel_on() && tplay && !dissidia_tagteam_lobby_preset();
                if (steer) { const FfaoBud ab = ffao_bud(rows, n); for (int t = 0; t < 4; t++) room[t] = ab.m - ab.hard[t]; for (int i = 0; i < n; i++) { const int t = ffao_row_team(rows, n, i); if (t >= 0 && t < 4) inuse[t] = true; } }
                ffao_set_cpus(L, humans, c + add);
                if (steer) for (int j = c; j < c + add && j < 12; j++) { int bt = -1; for (int t = 0; t < 4; t++) if (inuse[t] && room[t] > 0 && (bt < 0 || room[t] > room[bt])) bt = t;   // (the teams in play first; a new team when they are all full)
                    if (bt < 0) for (int t = 0; t < 4 && bt < 0; t++) if (!inuse[t]) bt = t; if (bt < 0) bt = 0; inuse[bt] = true; ce_row_team(j, bt); room[bt]--; std::fprintf(stderr, "[PARTYPANEL] new CPU row %d goes to TEAM %c (the most room)\n", j, kTeamLetter[bt]); } }   // (own teams: four teams -> six, a Free-for-all of five is not offered)
            else if (id == 103) { ce_do(CE_ADD, 0, 0, 0, -1, rows, n, host); play_se(nullptr, nullptr, 2); }
            else if (id == 102) { bool me = false, has = false; for (int i = 0; i < n; i++) if (rows[i].kind == 0 && rows[i].local) { me = rows[i].ready; has = rows[i].main > 0; } if (has) { dissidia_tagteam_set_my_ready(!me); g_ffao_rsig = ffao_my_sig(rows, n); std::fprintf(stderr, "[ONLINEMS] free-for-all: READY %s\n", !me ? "on" : "off"); } }
            else if (id == 101) {
                // Why Done does nothing, on the host's screen too: it was only in the log.
                std::string why; const auto name = [&](int i) { return rows[i].local ? std::string("You") : rows[i].name[0] ? std::string(rows[i].name) : "P" + std::to_string(i + 1); };
                if (H.online && humans < 2) why = "Another player has to join first"; else if (n < 2) why = "Add a CPU first"; else if (!list) why = "The players list is not ready yet, try again";
                for (int i = 0; i < n && why.empty(); i++) if (rows[i].kind == 0 && !rows[i].main) why = rows[i].local ? "Pick your main fighter first" : name(i) + " has not picked a fighter yet";
                for (int i = 0; i < n && why.empty(); i++) if (rows[i].kind == 0 && !rows[i].host && !rows[i].local && !rows[i].ready) why = name(i) + " is not ready yet";
                if (why.empty() && dissidia_tagteam_lobby_teamplay()) {
                    int c2[8] = {}, k = 0; for (int i = 0; i < n; i++) if (!c2[std::clamp(ffao_row_team(rows, n, i), 0, 7)]++) k++;
                    const int pr = dissidia_tagteam_lobby_preset();
                    if (k < 2) why = "Everybody is on one team: somebody has to change teams";
                    else if (pr) { const int less = c2[0] < c2[1] ? 0 : 1; char b[96];
                        if (c2[less] < pr) { std::snprintf(b, sizeof b, "TEAM %c needs %d more", kTeamLetter[less], pr - c2[less]); why = b; }
                        else if (n != 2 * pr && (pr == 1 || dissidia_tagteam_presets_full_old())) { std::snprintf(b, sizeof b, "Team %d vs %d takes %d players, you are %d: choose another mode", pr, pr, 2 * pr, n); why = b; }   // (more than the stage holds: the rest wait)
                        else if (n > 2 * pr) std::fprintf(stderr, "[ONLINEMS] Team %d vs %d: the teams are %d and %d, %d wait for a place\n", pr, pr, c2[0], c2[1], n - 2 * pr); } }
                const bool all = why.empty();
                if (!all) { ge_draw_toast(why.c_str(), 3500); play_se(nullptr, nullptr, 3); std::fprintf(stderr, "[ONLINEMS] DONE refused: %s\n", why.c_str()); }
                // the Teams mode's Battle Lobby came first already (LOBBYFIRST): DONE goes straight to the battle.
                if (!H.online) { if (all) { sps_done(rows, n, humans, L); return; } }
                static const bool once_old = ENV_HOT("PSPRECOMP_TAGTEAM_LOBBYONCE_OLD") != nullptr;
                if (all && g_ffao_pre_done && !once_old) { g_ffao_lobby = true; dissidia_tagteam_lobby_flags_set(false, true); std::fprintf(stderr, "[ONLINEMS] free-for-all: DONE, the Battle Lobby was set first: straight to the battle\n"); }
                else if (all) { g_dlg_mode = 2; g_lob_sp = false; g_dlg_bp = false; g_dlg_sp = false; g_dlg_open = true; g_lob_row = 0; g_ffao_lobby = true; dissidia_tagteam_lobby_flags_set(false, true); std::fprintf(stderr, "[ONLINEMS] free-for-all: DONE, the host's Battle Lobby\n"); }
            }
            else if (!H.online && human && rows[id].local) { if (g_ffao_fld == 1 || rows[id].main) sps_pick(g_ffao_fld); else ge_draw_toast("Pick your main fighter first", 2500); g_pp_pick = false; }
            else if (human && rows[id].local && list) {
                const int fld_keep = g_ffao_fld, xk = g_ffao_fld >= 7 ? g_ffao_fld - 7 : -1; if (xk >= 0) g_ffao_fld = 3;
                struct FldBack { int& f; int v; ~FldBack() { f = v; } } fld_back_{g_ffao_fld, fld_keep};
                int row = g_ffao_fld == 1 ? rows[id].main_row : g_ffao_fld == 3 ? rows[id].tag_row : -2;
                // The row of a first pick is planned from our roster, not raced for. Member k of a party column (seat
                // order, the same on every machine) takes row k for their MAIN, so rows 0..m-1 are filled before Enter
                // Battle and retail sees no gap. A TAG-IN takes the first row from m up that nobody holds in the row
                // table.
                static const bool rowold = ENV_HOT("PSPRECOMP_TAGTEAM_FFAROW_OLD") != nullptr || ENV_HOT("PSPRECOMP_TAGTEAM_FFAGRP_OLD") != nullptr;
                int pty = rows[id].party; int gid_own = -1;
                if (!ENV_HOT("PSPRECOMP_TAGTEAM_SEATSBEACON_OLD")) { const uint32_t pp0 = r32(0x08A6D7E0u); const uint32_t vw = okp(pp0) ? r32(pp0) : 0u; const int gid = okp(vw) ? static_cast<int>(r32(vw + 0x210u)) : -1; gid_own = gid;
                    for (int q = 0; q < 2 && gid >= 0; q++) { const uint32_t Lq = 0x09B6E020u + 12u * uint32_t(q); int16_t cq; std::memcpy(&cq, g_ram + psp_off((Lq + 10u)), 2);
                        for (int j = 0; j < std::clamp<int>(cq, 0, 5); j++) { int16_t v; std::memcpy(&v, g_ram + psp_off((Lq + 2u * uint32_t(j))), 2); if (v == gid && q != pty) { std::fprintf(stderr, "[FFAROSTER] my game's column is party %d (member %d), not %d\n", q, gid, pty); pty = q; } } } }
                auto row_free = [&](int r) { const uint32_t e = 0x09B6E056u + 58u * uint32_t(pty) + 6u * uint32_t(r); return static_cast<int8_t>(g_ram[psp_off(e)]) < 0; };
                if (row == -1 && !rowold && (pty == 0 || pty == 1)) {
                    // k (this machine's member index) and m (member count) come from retail's party member list:
                    // 0x09B6E020 + 12 * party (room member ids, s16, join order), count at +10, sent to every machine;
                    // this machine's id is view + 0x210. Neither seat parity nor the party beacons are reliable for
                    // this.
                    int k = -1, m = 0, myid = -1; {
                        const uint32_t pp = r32(0x08A6D7E0u); const uint32_t view = okp(pp) ? r32(pp) : 0u; if (okp(view)) myid = static_cast<int>(r32(view + 0x210u));
                        const uint32_t L = 0x09B6E020u + 12u * static_cast<uint32_t>(pty); int16_t cnt; std::memcpy(&cnt, g_ram + psp_off((L + 10u)), 2);
                        m = std::clamp<int>(cnt, 0, 5); std::string ids;
                        for (int q = 0; q < m; q++) { int16_t v; std::memcpy(&v, g_ram + psp_off((L + 2u * uint32_t(q))), 2); ids += " " + std::to_string(v); if (v == myid) k = q; }
                        std::fprintf(stderr, "[FFAROW] party %d member list:%s (count %d), me %d\n", pty, ids.c_str(), m, myid);
                    }
                    if (k < 0) {}   // not in the list yet: the table search below
                    else if (g_ffao_fld == 1) row = k;
                    else if (g_ffao_fld == 3) { for (int r = m; r < 5; r++) if (row_free(r)) { row = r; break; } }
                    // (TAG-IN: the first free row from m up. A planned m + k removed the tag-in race too (conc6), but a lower mate without a tag-in leaves a gap and retail's
                    // Enter Battle never starts with one (gap4): needs the host to close gaps first, docs/ffa-roster-picks.md.)
                    std::fprintf(stderr, "[FFAROW] %s of party %d member %d of %d: planned row %d\n", g_ffao_fld == 1 ? "MAIN" : "TAG-IN", pty, k, m, row);
                }
                if (row == -1 && rowold) row = rows[id].nrows;   // the next free row of his party's column (old)
                if (row == -1 && !ENV_HOT("PSPRECOMP_TAGTEAM_FFAGRP_OLD") && (pty == 0 || pty == 1)) { for (int r = 0; r < 5; r++) if (row_free(r)) { row = r; break; } }   // the first row nobody holds
                if (row == -1) row = rows[id].nrows;
                if (g_ffao_fld == 3 && !rows[id].main) row = -2;
                if (row != -2 && dissidia_tagteam_ffaroster_on() && (pty == 0 || pty == 1)) {   // FFAROSTER (#231, tagteam.cpp ffaroster_on): the pick is ours; Player Select opens on a row nobody holds (row 4 while the layout is shorter), its result goes in my beacon
                    // (roster5: a shared free row 4 still had C's open Player Select closed by retail's posts for that row; each member of the party gets his own
                    // free row from the bottom: 4 - k, k = his index in retail's member list)
                    int kk = 0; { const uint32_t pp = r32(0x08A6D7E0u); const uint32_t view = okp(pp) ? r32(pp) : 0u; const int me = okp(view) ? static_cast<int>(r32(view + 0x210u)) : -1;
                        const uint32_t L = 0x09B6E020u + 12u * static_cast<uint32_t>(pty); int16_t cnt; std::memcpy(&cnt, g_ram + psp_off((L + 10u)), 2);
                        for (int q = 0; q < std::clamp<int>(cnt, 0, 5); q++) { int16_t v; std::memcpy(&v, g_ram + psp_off((L + 2u * uint32_t(q))), 2); if (v == me) kk = q; } }
                    int sr = -1; for (int r = 4 - kk; r >= 0 && sr < 0; r--) if (row_free(r)) sr = r;
                    if (sr < 0) sr = g_ffao_fld == 1 ? rows[id].main_row : rows[id].tag_row;
                    // More members than free rows: the pick is ours (beacon) and this machine's layout waits while it
                    // is open (ffa_inject_layout), so Player Select opens on the member's scratch row even when another
                    // pick holds it. An overflow member opens the row whose owner byte is the game's id, with no clear.
                    if (!ENV_HOT("PSPRECOMP_TAGTEAM_SEATSBEACON_OLD") && dissidia_tagteam_overflow_member() && gid_own >= 0) { for (int r = 0; r < 5; r++) { const uint32_t e = 0x09B6E056u + 58u * uint32_t(pty) + 6u * uint32_t(r); if (g_ram[psp_off(e)] == static_cast<uint8_t>(gid_own)) { sr = r; std::fprintf(stderr, "[FFAROSTER] overflow member: Player Select on my game's own row %d (member %d)\n", r, gid_own); break; } } }
                    if (sr < 0 && !ENV_HOT("PSPRECOMP_TAGTEAM_SEATSBEACON_OLD")) { sr = std::clamp(4 - kk, 0, 4); g_ffao_pick_clear.store(pty * 8 + sr); }   // (retail refuses a row another member owns: it is cleared here first)
                    row = sr; g_ffao_pick_tag = g_ffao_fld == 3;
                    std::fprintf(stderr, "[FFAROSTER] %s pick: Player Select on the free row %d\n", g_ffao_fld == 1 ? "MAIN" : "TAG-IN", row);
                }
                if (row >= 0 && row < 5) { g_ffao_pick_x.store(xk); g_ffao_pick_req.store(row); std::fprintf(stderr, "[ONLINEMS] free-for-all: %s -> the game's Player Select on row %d\n", xk >= 0 ? (xk == 0 ? "3RD" : xk == 1 ? "4TH" : "5TH") : g_ffao_fld == 1 ? "MAIN" : "TAG-IN", row); }
            }
        }
    }
    g_pp_pick = false;
    float prog = 0.f;
    if (!list) { const int total = std::max(2, psp_adhoc_group_size()); const float seated = std::min(1.f, float(g_ps_ca + g_ps_cb) / float(total)); float cd = 0.f; if (setup) cd = 0.95f; else if (seated >= 1.f && g_ffao_t0 > 0.f) cd = std::clamp(1.f - g_ffao_t / g_ffao_t0, 0.f, 1.f) * 0.95f; prog = setup ? 0.95f : 0.4f * seated + 0.6f * cd; }
    ffao_draw(list, host, rows, n, humans, L, sel, busy, g_ffao_started, prog);
}
// ---- The offline host of the players screen: every Tag Team mode of Battle Mode shows the online flow's screen (ps_frame) over the Battle Mode list. A pick opens the
// game's Player Select through Quick Battle (1-on-1) (QB_PICK), Done starts the battle through Quick Battle (Party) (QB_START): the Free-for-all from its slot settings
// (g_ffa_cfg), the team modes from a plan of both teams (tagteam.cpp sp_plan). PSPRECOMP_TAGTEAM_SPSHARED_OLD=1: Party Select, and ffa_screen for the Free-for-all.
struct SpsKeep { int main = 0, tag = 0, x[3] = {}, xj[3] = {}, job = 0, job_tag = 0; } g_sps_keep;   // your picks while another screen is up (leaving a room clears the beacon's)
bool spshared_on() {
    static const bool old = ENV_HOT("PSPRECOMP_TAGTEAM_SPSHARED_OLD") != nullptr || ENV_HOT("PSPRECOMP_TAGTEAM_FFA_PREOLD") != nullptr || ENV_HOT("PSPRECOMP_TAGTEAM_FFA_KEEPPARTY") != nullptr
        || ENV_HOT("PSPRECOMP_TAGTEAM_FFAROSTER_OLD") != nullptr || ENV_HOT("PSPRECOMP_TAGTEAM_FFAROW_OLD") != nullptr || ENV_HOT("PSPRECOMP_TAGTEAM_FFAGRP_OLD") != nullptr;   // (not ffaroster_on(): that is false until the lobby holds the mode)
    return !old && !ps_old() && !menuwalk_old() && !onlineflow_old() && !dissidia_tagteam_presets_old() && dissidia_tagteam_ownteams_on();
}
bool sps_up() { return g_sps_on && g_ms_pre && g_dlg_open && g_dlg_mode == 3; }
const char* sps_mode_name() { const int pr = dissidia_tagteam_lobby_preset(); return pr == 1 ? "1 vs 1" : pr == 2 ? "2 vs 2" : pr == 3 ? "3 vs 3" : dissidia_tagteam_lobby_teamplay() ? "Custom" : "Free-for-all"; }
int sps_own(FfaoRow* rows, uint8_t L[10], int* n, int* humans) { *n = ffao_rows(rows, L, humans); return ce_own(rows, *n); }
void sps_open() {   // the Mode Select chose a mode
    spl_reset();
    g_sps_on = true; g_ffao_started = g_ffao_entered = g_ffao_lobby = false; g_ffao_cur = 0; g_ffao_fld = 1; g_pp.open = false; g_cpk.open = false; g_ccf.open = false;
    dissidia_tagteam_cpuedit() = CpuEdits{}; g_ce = CeState{}; dissidia_tagteam_set_my_ready(false); dissidia_tagteam_set_my_team(0);
    dissidia_tagteam_ffa_teams_set(nullptr, 0);
    const SpsKeep k = g_sps_keep;
    if (k.main) { dissidia_tagteam_ffa_pick(false, k.main); if (k.tag) dissidia_tagteam_ffa_pick(true, k.tag); for (int q = 0; q < 3; q++) if (k.x[q]) { dissidia_tagteam_ffa_pick_x(q, k.x[q]); dissidia_tagteam_ffa_xjob(q, k.xj[q]); } dissidia_tagteam_set_my_job(k.job, k.job_tag); }
    uint8_t L[10] = {3, 4, 1, 5, 0, 0, 0, 0, 0, 1}; dissidia_tagteam_lobby_get(L); if (!dissidia_tagteam_lobby_preset()) { L[1] = dissidia_tagteam_ffasolo_on() ? 6 : 4; L[2] = 1; dissidia_tagteam_lobby_set(L); }   // the Free-for-all opens with five CPUs (FFASOLO_OLD: three)
    ffao_draw_cpu_jobs();
    if (dissidia_tagteam_lobby_teamplay()) for (int k = 0; k < 5; k++) ce_row_team(k, (k + 1) & 1);   // (the lobby's default covers four CPU rows, 3 vs 3 has five)
    g_sps_lobby_first = dissidia_tagteam_lobby_teamplay(); if (g_sps_lobby_first) { g_dlg_mode = 2; g_lob_row = 0; }   // (as online: FIGHTERS is set before the picks)
    std::fprintf(stderr, "[SPSHARED] players screen up (offline, %s)%s\n", sps_mode_name(), g_sps_lobby_first ? ", the Battle Lobby first" : "");
}
void sps_remember() {
    FfaoRow rows[16]; uint8_t L[10]; int n = 0, h = 0; const int own = sps_own(rows, L, &n, &h); if (own < 0) return; const FfaoRow& r = rows[own];
    g_sps_keep.main = r.main; g_sps_keep.tag = r.tag; g_sps_keep.job = r.job; g_sps_keep.job_tag = r.job_tag; for (int q = 0; q < 3; q++) { g_sps_keep.x[q] = r.x[q]; g_sps_keep.xj[q] = r.xj[q]; }
}
void sps_no_plan() { const int no[2] = {0, 0}; const uint8_t none[2][5] = {}; dissidia_tagteam_sp_plan_set(no, none, none, 0, 0); }
void sps_end() {   // the offline flow is over: nothing of it reaches an online room or another battle
    g_sps_trip = -1; if (!g_sps_on) return;
    spl_reset(); g_sps_on = false; sps_no_plan(); dissidia_tagteam_cpuedit() = CpuEdits{}; g_ce = CeState{}; dissidia_tagteam_set_my_team(-1);
    std::fprintf(stderr, "[SPSHARED] the offline flow is over: team, CPU picks and battle plan cleared\n");
}
void sps_back() {   // Circle: the Mode Select again
    sps_remember(); sps_end(); g_ms_pre = false; g_dlg_mode = 5; g_ms_first = true; g_ffa_flow = false; g_ffa_then_lobby = false; play_se(nullptr, nullptr, 1);
    std::fprintf(stderr, "[SPSHARED] Circle: back to the Mode Select\n");
}
void sps_pick(int field) {   // the game's Player Select for one of your fighters (1 MAIN, 3 TAG-IN, 7..9 3RD..5TH)
    g_sps_row = -1; g_sps_q = 0; g_sps_trip = 0; g_hop_slot = 0; g_hop_field = field; g_ms_pre = false; g_ms_hop = true; g_dlg_open = false; g_dlg_mode = 0; g_ffa_then_lobby = false; g_ffa_flow = false; g_qb_mode = QB_PICK; play_se(nullptr, nullptr, 2);
    std::fprintf(stderr, "[SPSHARED] field %d -> the game's Player Select\n", field);
}
// Players 2 to 4 on their own rows.
void sps_players(const FfaoRow* rows, int n, int humans) {
    const int64_t now = steady_ms();
    for (int id = humans; id < n; id++) {
        const int p = row_local(rows, n, id); if (p < 1 || p > 3) continue;
        const uint32_t b = sps_local_bits(p), was = g_sps_pp[p]; const bool fresh = now - g_sps_seen[p] > 500; g_sps_pp[p] = b; g_sps_seen[p] = now;
        if (fresh) continue;   // (held since another screen: no press)
        uint32_t e = b & ~was; const uint32_t lr = b & (BTN_LEFTK | BTN_RIGHT);
        if (e & (BTN_LEFTK | BTN_RIGHT)) g_sps_rep[p] = now + 420; else if (lr && now >= g_sps_rep[p]) { e |= lr; g_sps_rep[p] = now + 130; }
        if (!e || (g_pp.open && g_pp.row == id) || (jobmenu_up() && g_jm.slot == id)) continue;
        const int k = id - humans; const bool one = sps_one_each() || !rows[id].tag; int& q = g_sps_f[p]; if (one) q = 0;
        if (!one && (e & (BTN_UP | BTN_DOWN))) { q ^= 1; play_se(nullptr, nullptr, 1); }
        if (e & BTN_CROSS) { sps_pick(q ? 3 : 1); g_sps_row = k; g_sps_q = q; g_sps_trip = p; std::fprintf(stderr, "[SPSHARED] player %d chooses with their own controller (%s)\n", p + 1, q ? "tag-in" : "main"); return; }
        if (e & (BTN_LEFTK | BTN_RIGHT)) {   // the next fighter nobody has
            uint8_t ros[40]; const int rn = dissidia_tagteam_roster(ros), d = (e & BTN_RIGHT) ? 1 : -1, cur = pp_slot_ch(rows[id], q); int at = d > 0 ? -1 : 0; for (int i = 0; i < rn; i++) if (ros[i] == cur) at = i;
            for (int i = 1; i <= rn; i++) { const int c = ros[((at + d * i) % rn + rn) % rn]; if (c > 0 && c != cur && ce_apply(nullptr, CE_SET, k, q, c, -1) == CE_OK) { play_se(nullptr, nullptr, 1); break; } }
        } else if (e & (BTN_TRI | BTN_SQUARE)) {   // the next job
            const int j0 = pp_slot_job(rows[id], q); for (int i = 1; i < 16; i++) if (ce_apply(nullptr, CE_SET, k, q, 0, (j0 + ((e & BTN_TRI) ? i : 16 - i)) & 15) == CE_OK) { play_se(nullptr, nullptr, 1); break; }
        }
        return;   // (the rows changed: the others in the next frame, their presses are kept)
    }
}
// ---- the split choosing screen ----
void spl_open() {
    g_spl_n = dissidia_split_local_players(); g_spl_on = true; for (SplPane& s : g_spl) s = SplPane{};
    std::fprintf(stderr, "[SPLITPICK] up: %d players choose, each in their own part\n", g_spl_n);
}
int spl_row(const FfaoRow* rows, int n, int p) { if (p == 0) return ce_own(rows, n); for (int i = 0; i < n; i++) if (rows[i].kind == 1 && row_local(rows, n, i) == p) return i; return -1; }
int spl_who(const FfaoRow* rows, int n, int id) { return id == ce_own(rows, n) ? 0 : rows[id].kind == 1 ? row_local(rows, n, id) : -1; }   // the local player of a row, -1 = a CPU
int spl_slots(const FfaoRow* rows, int id, const uint8_t* L) { return sps_one_each() || (lobby_split_ffa(L) && dissidia_split_ffa_notag()) || (rows[id].kind == 1 && !rows[id].tag) ? 1 : 2; }
bool spl_fixed(int p, int s) { return p >= 0 && p < g_spl_n && (g_spl[p].ready || g_spl[p].q > s); }   // this player has chosen that fighter (not only the one the line-up gave)
void spl_put(const FfaoRow* rows, int humans, int id, int s, int ch) {   // ch 0 = none
    if (rows[id].kind == 1) { if (ch) ce_apply(nullptr, CE_SET, id - humans, s, ch, -1); return; }
    if (s >= 2) { dissidia_tagteam_ffa_pick_x(s - 2, ch ? ch : -1); return; }
    dissidia_tagteam_ffa_pick(s == 1, ch ? ch : -1); int look = 0; const uint32_t save = r32(QB_SAVE_PTR);   // the outfit of the save, as the game's Player Select gives it
    for (uint32_t i = 0; i < 31 && okp(save) && ch; i++) if (g_ram[psp_off((0x089CBC98u + i))] == ch) { look = g_ram[psp_off((save + 0xF58u + 0x778u * i + 0x774u))]; break; }
    dissidia_tagteam_ffa_look_set(0, s + 1, look);
}
// Player p takes fighter ch: a CPU, or a player who has not chosen yet, moves to a free one; another player's choice stays theirs.
bool spl_take(int p, int ch) {
    SplPane& S = g_spl[p]; const auto no = [&](const std::string& m) { S.msg = m; S.msg_t = steady_ms(); std::fprintf(stderr, "[SPLITPICK] player %d refused: %s\n", p + 1, m.c_str()); play_se(nullptr, nullptr, 1); return false; };
    FfaoRow rows[16]; uint8_t L[10]; int h = 0; int n = ffao_rows(rows, L, &h); const int id = spl_row(rows, n, p); if (id < 0 || ch <= 0) return false;
    for (int i = 0; i < n; i++) for (int s = 0; s < 5; s++) if (pp_slot_ch(rows[i], s) == ch && !(i == id && s == S.q)) {
        const int w = spl_who(rows, n, i);
        if (spl_fixed(w, s) && s < 2) return no(w == p ? "Already your fighter" : "Player " + std::to_string(w + 1) + " has that fighter");
        if (rows[i].kind == 0 && s > 0) { spl_put(rows, h, i, s, 0); continue; }
        uint8_t ros[40]; const int rn = dissidia_tagteam_roster(ros); int fr = 0;
        for (int c = 0; c < rn && !fr; c++) if (ros[c] && !ce_taken(rows, n, ros[c], -1, -1)) fr = ros[c];
        if (!fr) return no("That fighter is taken");
        spl_put(rows, h, i, s, fr); std::fprintf(stderr, "[SPLITPICK] row %d gives %s up for player %d\n", i, dissidia_tagteam_char_name(ch).c_str(), p + 1);
    }
    spl_put(rows, h, id, S.q, ch); std::fprintf(stderr, "[SPLITPICK] player %d %s: %s (place %d)\n", p + 1, S.q ? "tag-in" : "main", dissidia_tagteam_char_name(ch).c_str(), S.cur);
    return true;
}
void spl_cursor(const FfaoRow* rows, int id, SplPane& S) {   // onto the fighter the slot has
    uint8_t ros[40]; const int rn = dissidia_tagteam_roster(ros), c = pp_slot_ch(rows[id], S.q); for (int i = 0; i < rn; i++) if (c && ros[i] == c) { S.cur = i; return; }
    for (int g = 0; g < rn && S.q && !c && pp_slot_ch(rows[id], 0) == ros[S.cur % rn]; g++) S.cur = (S.cur + 1) % rn;   // (nobody yet: not on the own main fighter)
}
struct SplLay { float x, y, w, h; int cols, kind; };   // kind 0 half beside, 1 half above, 2 quarter
SplLay spl_lay(int p) {
    if (g_spl_n == 2) return ge_draw_split_stack() ? SplLay{0.f, 136.f * float(p), kScrW, 136.f, 8, 1} : SplLay{kScrW / 2.f * float(p), 0.f, kScrW / 2.f, 272.f, 5, 0};
    return SplLay{kScrW / 2.f * float(p & 1), 136.f * float(p >> 1), kScrW / 2.f, 136.f, 9, 2};
}
bool spl_input(uint32_t pressed) {   // false = the screen is left this frame
    const int64_t now = steady_ms();
    for (int p = 0; p < g_spl_n; p++) {
        uint32_t e = pressed;
        if (p) { const uint32_t dir = BTN_LEFTK | BTN_RIGHT | BTN_UP | BTN_DOWN, b = sps_local_bits(p), was = g_sps_pp[p]; const bool fresh = now - g_sps_seen[p] > 500; g_sps_pp[p] = b; g_sps_seen[p] = now; if (fresh) continue;
            e = b & ~was; if (e & dir) g_sps_rep[p] = now + 420; else if ((b & dir) && now >= g_sps_rep[p]) { e |= b & dir; g_sps_rep[p] = now + 130; } }
        FfaoRow rows[16]; uint8_t L[10]; int h = 0; const int n = ffao_rows(rows, L, &h), id = spl_row(rows, n, p); SplPane& S = g_spl[p]; if (id < 0) continue;
        const int slots = spl_slots(rows, id, L); S.q = std::min(S.q, slots - 1);
        if (!S.init) { S.init = true; spl_cursor(rows, id, S); std::fprintf(stderr, "[SPLITPICK] player %d %s: starts on place %d\n", p + 1, S.q ? "tag-in" : "main", S.cur); }
        if (!e) continue;
        if (e & BTN_CIRCLE) {
            if (S.ready) S.ready = false; else if (S.q > 0) S.q--; else if (p == 0) { sps_back(); return false; } else continue;
            spl_cursor(rows, id, S); play_se(nullptr, nullptr, 1); continue; }
        if (S.ready) continue;
        uint8_t ros[40]; const int rn = dissidia_tagteam_roster(ros), cols = spl_lay(p).cols; if (rn <= 0) continue; S.cur = std::clamp(S.cur, 0, rn - 1); const int c0 = S.cur;
        if (e & BTN_LEFTK) S.cur = (S.cur + rn - 1) % rn; else if (e & BTN_RIGHT) S.cur = (S.cur + 1) % rn;
        else if (e & BTN_UP) S.cur = S.cur >= cols ? S.cur - cols : std::min(rn - 1, (rn - 1) / cols * cols + S.cur % cols);
        else if (e & BTN_DOWN) S.cur = S.cur + cols < rn ? S.cur + cols : S.cur / cols < (rn - 1) / cols ? rn - 1 : S.cur % cols;
        if (S.cur != c0) { S.msg.clear(); play_se(nullptr, nullptr, 1); }
        if (e & BTN_CROSS) { if (spl_take(p, ros[S.cur])) { S.msg.clear(); play_se(nullptr, nullptr, 2); if (S.q + 1 < slots) { S.q++; S.init = false; } else { S.ready = true; std::fprintf(stderr, "[SPLITPICK] player %d ready\n", p + 1); } } }
        else if (e & BTN_TRI) { const int j = job_step_basic(pp_slot_job(rows[id], S.q), 1, 16); if (rows[id].kind == 0) ffao_set_job(rows[id], S.q == 1, j); else ce_apply(nullptr, CE_SET, id - h, S.q, 0, j); play_se(nullptr, nullptr, 1); }
        else if ((e & BTN_SQUARE) && spl_take(p, ros[S.cur])) {   // the game's own Player Select: set and equipment (one player at a time, the others wait)
            sps_pick(S.q ? 3 : 1); if (p) { g_sps_row = id - h; g_sps_q = S.q; } g_sps_trip = p; S.init = false; std::fprintf(stderr, "[SPLITPICK] player %d opens the game's Player Select\n", p + 1); return false; }
    }
    bool all = true; for (int p = 0; p < g_spl_n; p++) all = all && g_spl[p].ready;
    if (all) { g_spl_on = false; std::fprintf(stderr, "[SPLITPICK] everybody is ready\n"); }
    return true;
}
void spl_text(const std::string& s, float em, float x, float base, float mw, LayerColor c, int align = 0) {   // align 0 left, 1 middle, 2 right of the width mw
    const LayerColor z{0, 0, 0, 0}; float w = g_layer.text(s, true, em, 0, 0, z, true); if (w > mw) { em *= mw / w; w = mw; }
    g_layer.text(s, true, em, align == 0 ? x : align == 1 ? x + (mw - w) / 2.f : x + mw - w, base, c);
}
void spl_pane(const FfaoRow* rows, int n, int p, const uint8_t* L) {
    const SplLay A = spl_lay(p); const SplPane& S = g_spl[p]; const LayerColor col = kSlotCol[p], dark{30, 32, 70, 1.f}, soft{90, 94, 150, 1.f}, white{255, 255, 255, 1.f}; const int id = spl_row(rows, n, p); const int64_t now = steady_ms();
    const float hh = A.kind == 0 ? 18.f : 14.f; const bool small = A.kind == 2;
    g_layer.band(A.x, A.y, A.x + A.w, A.y + hh, [&](float, float y) { const float t = (y - A.y) / hh; return LayerColor{col.r * (1.f - 0.35f * t), col.g * (1.f - 0.35f * t), col.b * (1.f - 0.35f * t), 1.f}; });
    spl_text("PLAYER " + std::to_string(p + 1), hh * 0.58f, A.x + 10.f, A.y + hh * 0.72f, 100.f, white);
    if (id < 0) return;
    const int slots = spl_slots(rows, id, L), sq = std::min(S.q, slots - 1);
    { std::string r = S.ready ? "Ready" : slots == 1 ? "Choose your fighter" : sq ? "Choose your tag-in fighter" : "Choose your main fighter"; if (dissidia_tagteam_lobby_teamplay()) r = std::string("Team ") + kTeamLetter[std::clamp(ffao_row_team(rows, n, id), 0, 5)] + "  -  " + r; spl_text(r, hh * 0.42f, A.x + 110.f, A.y + hh * 0.69f, A.w - 120.f, white, 2); }
    uint8_t ros[40]; const int rn = dissidia_tagteam_roster(ros); const int ch = S.ready ? pp_slot_ch(rows[id], 0) : rn > 0 ? ros[std::clamp(S.cur, 0, rn - 1)] : 0;
    // the fighter under the cursor
    const float fx = A.x + (small ? 8.f : 12.f), fy = A.y + hh + (small ? 4.f : 6.f), fw = A.kind == 0 ? A.w - 24.f : A.kind == 1 ? 150.f : 66.f, fh = fw * 26.f / 96.f;
    pp_box(fx - 1.5f, fy - 1.5f, fx + fw + 1.5f, fy + fh + 1.5f, 2.f, col, col); rb_face(ch, fx, fy, fw, fh);
    const std::string nm = ch ? dissidia_tagteam_char_name(ch) + ffao_lv_suffix(ch, true, rows[id].mac) : std::string();
    if (small) spl_text(nm, 7.6f, fx + fw + 7.f, fy + 12.f, A.w - fw - 24.f, dark); else spl_text(nm, 10.f, fx, fy + fh + 12.f, fw, dark);
    // what is chosen: MAIN, TAG-IN
    for (int s = 0; s < slots; s++) {
        const bool act = s == sq && !S.ready, fx_ = spl_fixed(p, s); const float gap = 4.f, cw = A.kind == 1 ? fw : A.kind == 0 ? (fw - gap * float(slots - 1)) / float(slots) : (A.w - 16.f - gap * float(slots - 1)) / float(slots), chh = small ? 10.f : 17.f;
        const float cx = A.kind == 1 ? fx : fx + float(s) * (cw + gap), cy = A.kind == 0 ? fy + fh + 17.f : A.kind == 1 ? fy + fh + 16.f + float(s) * (chh + 2.f) : fy + fh + 3.f;
        pp_box(cx, cy, cx + cw, cy + chh, 3.f, act ? LayerColor{col.r, col.g, col.b, 0.95f} : LayerColor{246, 247, 253, 0.95f}, act ? col : LayerColor{160, 164, 214, 1.f});
        const int c = pp_slot_ch(rows[id], s); const std::string lab = slots == 1 ? "FIGHTER" : s ? "TAG-IN" : "MAIN", who = fx_ && c ? dissidia_tagteam_char_name(c) : std::string("..."), jb = kFfaoJob[pp_slot_job(rows[id], s) & 15];
        const LayerColor a = act ? white : dark, b = act ? LayerColor{235, 238, 255, 1.f} : soft;
        if (small) spl_text(lab + ": " + who + "  /  " + jb, 5.f, cx + 4.f, cy + 6.9f, cw - 8.f, a);
        else { spl_text(lab + ":  " + who, 5.8f, cx + 5.f, cy + 7.4f, cw - 10.f, a); spl_text("Job: " + jb, 4.8f, cx + 5.f, cy + 14.2f, cw - 10.f, b); }
    }
    // the grid
    const float gx = A.kind == 1 ? A.x + 174.f : fx, gw = A.x + A.w - (small ? 8.f : 12.f) - gx, gap = small ? 2.f : 3.f, tw = (gw - gap * float(A.cols - 1)) / float(A.cols), foot = A.y + A.h - (A.kind == 0 ? 12.f : 9.f);
    const float gy = A.kind == 0 ? fy + fh + 39.f : A.kind == 1 ? A.y + hh + 5.f : fy + fh + 16.f; const int nr = std::max(1, (rn + A.cols - 1) / A.cols); const float th = std::min(tw * (A.kind ? 0.62f : 0.5f), (foot - gy - gap * float(nr)) / float(nr));
    const float keep = g_layer.opacity; if (S.ready) g_layer.opacity = keep * 0.3f;
    for (int pass = 0; pass < 2; pass++) for (int i = 0; i < rn; i++) {
        const bool cur = i == S.cur && !S.ready; if (cur != (pass == 1)) continue;   // (the cursor's tile over its neighbours)
        const float x = gx + float(i % A.cols) * (tw + gap), y = gy + float(i / A.cols) * (th + gap), o = cur ? 1.8f : 0.6f; const int c = ros[i];
        g_layer.band(x - o, y - o, x + tw + o, y + th + o, [&](float, float) { return cur ? col : LayerColor{170, 174, 214, 1.f}; }); pp_face(c, x, y, tw, th, false, true);
        int by = -1; for (int r = 0; r < n && by < 0; r++) for (int s = 0; s < 2; s++) if (pp_slot_ch(rows[r], s) == c && spl_fixed(spl_who(rows, n, r), s)) by = spl_who(rows, n, r);
        if (by >= 0) { g_layer.band(x, y, x + tw, y + th, [&](float, float) { return LayerColor{230, 232, 240, 0.7f}; }); spl_text("P" + std::to_string(by + 1), std::min(7.f, th * 0.6f), x, y + th * 0.5f + std::min(7.f, th * 0.6f) * 0.36f, tw, kSlotCol[by], 1); }
    }
    g_layer.opacity = keep;
    if (S.ready) { const float my = (gy + foot) / 2.f, em = A.kind == 0 ? 26.f : 20.f, w = g_layer.serif_caps("READY", em, 0.78f, 0.4f, 0, 0, LayerColor{0, 0, 0, 0}, true); g_layer.serif_caps("READY", em, 0.78f, 0.4f, gx + (gw - w) / 2.f, my + em * 0.35f, LayerColor{30, 140, 70, 1.f}); }
    bool there = true; if (p) sps_local_bits(p, &there);
    const bool msg = !S.msg.empty() && now - S.msg_t < 2500;
    spl_text(!there ? "No controller for this player" : msg ? S.msg : dissidia::prompt_text(S.ready ? "{circle} change     Waiting for the others" : "{cross} choose   {triangle} job   {square} equipment   {circle} back"), A.kind == 0 ? 6.f : 5.2f, A.x + 6.f, A.y + A.h - (A.kind == 0 ? 5.f : 3.2f), A.w - 12.f, !there || msg ? LayerColor{200, 40, 50, 1.f} : LayerColor{60, 62, 120, 1.f}, 1);
}
void spl_draw(const FfaoRow* rows, int n, int humans, const uint8_t* L) {
    (void)humans; gs_background(); for (int p = 0; p < g_spl_n; p++) spl_pane(rows, n, p, L);
    const LayerColor ln{24, 24, 60, 1.f};
    if (!(g_spl_n == 2 && ge_draw_split_stack())) g_layer.band(kScrW / 2.f - 0.8f, 0.f, kScrW / 2.f + 0.8f, 272.f, [&](float, float) { return ln; });
    if (g_spl_n > 2 || ge_draw_split_stack()) g_layer.band(0.f, 135.2f, kScrW, 136.8f, [&](float, float) { return ln; });
    if (g_spl_n == 3) spl_text("When everybody is ready: the CPU fighters, then Done", 6.f, kScrW / 2.f + 10.f, 206.f, kScrW / 2.f - 20.f, LayerColor{90, 94, 150, 1.f}, 1);
}
void sps_done(const FfaoRow* rows, int n, int humans, const uint8_t* L) {
    sps_remember(); const int own = ce_own(rows, n), str = std::clamp<int>(L[3], 1, 9); if (own < 0) return; const FfaoRow& me = rows[own];
    play_se(nullptr, nullptr, 2);
    if (!dissidia_tagteam_sp_plan_rules()) {   // on the seat rules: you and the first three CPUs into its slots (the seat rules draw the rest at the battle), then the Battle Lobby starts it
        sps_no_plan();
        { uint8_t x[3] = {}, xj[3] = {}; if (humans < n) for (int q = 0; q < 3; q++) { x[q] = static_cast<uint8_t>(pp_slot_ch(rows[humans], q + 2)); xj[q] = static_cast<uint8_t>(pp_slot_job(rows[humans], q + 2)); } dissidia_tagteam_ffa_x0_set(x, xj); }
        const bool notag = lobby_split_ffa(L) && dissidia_split_ffa_notag();
        const uint8_t p1[2] = {static_cast<uint8_t>(me.main), static_cast<uint8_t>(me.tag && !notag ? me.tag : 255)}; dissidia_tagteam_ffa_p1_set(p1);
        dissidia_tagteam_ffa_job_set(0, 0, me.job); dissidia_tagteam_ffa_job_set(0, 1, me.job_tag);
        for (int k = 0; k < 3; k++) { const bool on = humans + k < n; const FfaoRow r = on ? rows[humans + k] : FfaoRow{};
            const uint8_t sl[4] = {static_cast<uint8_t>(on), static_cast<uint8_t>(r.main), static_cast<uint8_t>(notag ? 255 : r.tag ? r.tag : r.main ? 255 : 0), static_cast<uint8_t>(str)}; dissidia_tagteam_ffa_set(k, sl);
            dissidia_tagteam_ffa_job_set(k + 1, 0, r.job); dissidia_tagteam_ffa_job_set(k + 1, 1, r.job_tag); }
        if (!dissidia_tagteam_lobby_teamplay()) { g_dlg_mode = 2; g_lob_row = 0; std::fprintf(stderr, "[SPSHARED] Done: the Battle Lobby\n"); return; }
        g_dlg_open = false; g_dlg_mode = 0; g_ffa_flow = false; g_ffa_autostart = true; g_cover_until = std::chrono::steady_clock::now() + std::chrono::seconds(8);   // the team modes had their lobby before the picks
        std::fprintf(stderr, "[SPSHARED] Done: the battle starts (%s)\n", sps_mode_name()); return;
    }
    int cnt[2] = {}; uint8_t ch[2][5] = {}, job[2][5] = {}, cpu = 0; const int mt = ffao_row_team(rows, n, own);
    int8_t who[2][5]; std::memset(who, -1, sizeof who); const int fpp = dissidia_tagteam_lobby_fpp();
    auto add = [&](int side, int c, int j, bool is_cpu, int owner) { if (cnt[side] >= 5) return; for (int i = 0; i < cnt[side]; i++) if (c && ch[side][i] == c) c = 0;
        if (side == 0 && is_cpu) cpu |= static_cast<uint8_t>(1u << cnt[side]); who[side][cnt[side]] = static_cast<int8_t>(owner); ch[side][cnt[side]] = static_cast<uint8_t>(c); job[side][cnt[side]++] = static_cast<uint8_t>(j & 15); };
    const FfaoBud b = ffao_bud(rows, n); const int most = b.on ? 5 : std::clamp(fpp, 1, 5);   // (FIGHTERS 1 used to bring a second fighter for every row but player 1's)
    for (int s = 0; s < most; s++) if (pp_slot_ch(me, s)) add(0, pp_slot_ch(me, s), pp_slot_job(me, s), false, 0);
    for (int s = 0; s < most; s++) for (int i = 0; i < n; i++) if (rows[i].kind == 1 && (pp_slot_ch(rows[i], s) || s < (b.on ? std::max(1, b.cpu[std::clamp(i - humans, 0, 11)]) : 2))) add(ffao_row_team(rows, n, i) == mt ? 0 : 1, pp_slot_ch(rows[i], s), pp_slot_job(rows[i], s), true, row_local(rows, n, i));   // every CPU row's first fighter, then the second ones: the first ones start on the stage (0 = Random, drawn by sp_plan_set)
    dissidia_split_owner_set(who); dissidia_tagteam_sp_plan_set(cnt, ch, job, cpu, str);
    g_dlg_open = false; g_dlg_mode = 0; g_ffa_flow = false; g_ffa_autostart = true; g_cover_until = std::chrono::steady_clock::now() + std::chrono::seconds(8);
    std::fprintf(stderr, "[SPSHARED] Done: the battle starts (%s)\n", sps_mode_name());
}
int sps_frame() {   // the Mode Select's frame while the players screen is up: 1 = a trip or the battle was chosen
    g_ffao_white = trip_in_white();
    ps_frame(PsHost{false, true, true, true, false});
    g_ffao_white = 0.f;
    if (sps_up()) return 0;
    ffao_off("the offline flow goes on", true);
    if (g_ms_pre && !g_dlg_open) { g_ms_pre = false; g_ms_done = true; g_start_cover = true; trip_draw(0.f, true); return 1; }
    return !g_ms_pre && g_ms_hop && !g_dlg_open ? 1 : 0;
}
void sps_draw(float white) {   // the screen without input, during the trips
    FfaoRow rows[16]; uint8_t L[10]; int h = 0; const int n = ffao_rows(rows, L, &h);
    g_ffao_white = white; g_ffao_ttl = 90; ffao_draw(true, true, rows, n, h, L, ffao_sel(rows, n, true), false, false, 0.f); g_ffao_white = 0.f; g_ffao_ttl = 0;
}
bool sps_return() {   // back on the Battle Mode list from Player Select (g_ps_pick) or from the battle
    g_sps_trip = -1; if (!g_sps_on || !spshared_on()) return false;
    const int f = g_hop_field, slot = f == 1 ? 0 : f == 3 ? 1 : f - 5;
    if (g_sps_row >= 0 && !g_trip_post) {   // a local player's fighter: the set is the one shown there (the save keeps it with the character)
        const int k = g_sps_row; g_sps_row = -1; if (g_ps_pick < 1 || g_ps_pick > 33) return true;
        FfaoRow rows[16]; uint8_t L[10]; int h = 0; const int n = ffao_rows(rows, L, &h); const int res = ce_do(CE_SET, k, g_sps_q, g_ps_pick, -1, rows, n, true);
        std::fprintf(stderr, "[SPSHARED] back from Player Select: CPU row %d = %d (%s)\n", k, g_ps_pick, ce_why(res)); return true;
    }
    if (g_hop_slot == 0 && g_ps_pick >= 1 && g_ps_pick <= 33) {
        const bool taken = slot > 0 && ((dissidia_tagteam_ffa_taken_slot(slot) >> g_ps_pick) & 1);
        if (taken) ge_draw_toast("That fighter is already on your team", 2500);
        else {
            if (slot == 0) { FfaoRow rows[16]; uint8_t L[10]; int n = 0, h = 0; const int own = sps_own(rows, L, &n, &h); if (own >= 0) for (int q = 0; q < 3; q++) if (rows[own].x[q] == g_ps_pick) dissidia_tagteam_ffa_pick_x(q, -1);
                             if (own >= 0 && rows[own].tag == g_ps_pick) dissidia_tagteam_ffa_pick(true, -1); }   // the new MAIN leaves the place it had
            if (slot <= 1) { dissidia_tagteam_ffa_pick(slot == 1, g_ps_pick); dissidia_tagteam_ffa_look_set(0, slot + 1, g_ps_look); } else dissidia_tagteam_ffa_pick_x(slot - 2, g_ps_pick); }
        std::fprintf(stderr, "[SPSHARED] back from Player Select: field %d = %d%s\n", f, g_ps_pick, taken ? " (already on the team: refused)" : "");
    } else if (g_trip_post) { sps_no_plan(); ffao_draw_cpu_jobs(); sps_remember(); std::fprintf(stderr, "[SPSHARED] back from the battle: picks main %d tag %d\n", g_sps_keep.main, g_sps_keep.tag); }
    else std::fprintf(stderr, "[SPSHARED] back from Player Select: field %d, no pick\n", f);
    return true;
}
void sps_card(float x0, float x1) {   // the Battle Lobby's card: the rows of the players screen
    FfaoRow rows[16]; uint8_t L[10]; int h = 0; const int n = ffao_rows(rows, L, &h); const bool tp = dissidia_tagteam_lobby_teamplay();
    for (int p = 0; p < n && p < 6; p++) {
        const float ry = 92.f + 18.f * float(p); const int t = std::clamp(ffao_row_team(rows, n, p), 0, 5);
        g_layer.text(tp ? std::string("TEAM ") + kTeamLetter[t] : std::string(kSlotName[p]), true, 6.4f, x0 + 10.f, ry, tp ? kTeamCol[t] : kSlotCol[p]);
        const int lp = row_local(rows, n, p); std::string c = lp > 0 ? "PLAYER " + std::to_string(lp + 1) : rows[p].kind == 0 ? (dissidia_split_local_players() > 1 ? "PLAYER 1" : "You") : "CPU"; if (rows[p].main) c += "  " + dissidia_tagteam_char_name(static_cast<uint8_t>(rows[p].main)); if (const int more = pp_filled(rows[p]) - 1; more > 0) c += " +" + std::to_string(more);
        const float w = g_layer.text(c, true, 5.6f, 0, 0, LayerColor{0, 0, 0, 0}, true); g_layer.text(c, true, 5.6f, x1 - 10.f - w, ry, LayerColor{40, 42, 65, 1.f});
    }
}
void ffao_tick() {   // every pad poll, from online_flow_tick
    if (g_ffao_own.load() && !g_ffao_dlg.load()) dissidia_tagteam_ffa_pick_conflicts();   // #232: same fighter picked by two players at once: the lower member id keeps it (tagteam.cpp)
    const int64_t now = steady_ms();
    // ffao_tick runs only inside the online flow, so a guest that left a room for the menus and joined a new one never
    // passed the "screen gone" resets below: its players screen state (was_ps, READY, the cursor on READY, the pick
    // flags) came from the room before, it logged no "players screen up" and its cursor sat on READY.
    { static const bool old = ENV_HOT("PSPRECOMP_TAGTEAM_FFAO_GROUP_OLD") != nullptr; static const bool step_old = ENV_HOT("PSPRECOMP_TAGTEAM_FFAO_LOBBYSTEP_OLD") != nullptr; static std::string key;
      const std::string k = psp_adhoc_group_key();
      auto lobby = [](const std::string& g) { return g.size() >= 7 && g.compare(g.size() - 7, 7, "/MLOBBY") == 0; };
      if (!old && !k.empty() && k != key) {
          if (!key.empty() && (step_old || !lobby(key))) { g_ffao_was_ps = false; g_ffao_seen = false; g_ffao_picking.store(false); g_ffao_dlg.store(false); g_ffao_pick_req.store(-1); g_ffao_pick_row = -1; g_ffao_enter_req.store(false);
              g_ffao_lobby = false; g_ffao_pre = false; g_ffao_pre_done = false; g_ffao_started = false; g_ffao_entered = false; g_ffao_go_armed = false; g_ffao_cur = 0; g_ffao_fld = 1;
              g_ffao_cpu_job_set = false; dissidia_tagteam_set_my_ready(false); dissidia_tagteam_lobby_flags_set(false, false);   // (READY: a ready row locks the cursor on READY)
              dissidia_tagteam_snap_drop();
              std::fprintf(stderr, "[ONLINEMS] free-for-all: a new battle group (%s -> %s): the players screen state from the room before is cleared\n", key.c_str(), k.c_str()); }
          key = k; } }
    if (!ffao_active()) { if (g_pp.open || ce_modal_up() || g_ce.rx_have) { g_pp.open = false; g_cpk.open = false; g_ccf.open = false; dissidia_tagteam_cpuedit() = CpuEdits{}; g_ce = CeState{}; std::fprintf(stderr, "[CPUEDIT] left the Teams lobby: panels closed, CPU edits cleared\n"); }
        g_ffao_seen = false; ffao_off("the lobby is no longer Free-for-all"); g_ffao_lobby = false; g_ffao_pre = false; g_ffao_pre_done = false; g_ffao_started = false; g_ffao_entered = false; g_ffao_was_ps = false; return; }
    const bool ps = now - g_ffao_ps_ms < 400, setup = now - g_ffao_setup_ms < 400, list = setup && g_ffao_list.load();
    if (ps && !g_ffao_was_ps) { g_ffao_lobby = false; g_ffao_pre = false; g_ffao_pre_done = false; g_ffao_started = false; g_ffao_entered = false; g_ffao_go_armed = false; g_ffao_cur = 0; g_ffao_fld = 1; dissidia_tagteam_lobby_flags_set(false, false);
        g_ffao_cpu_job_set = false; dissidia_tagteam_set_my_ready(false); dissidia_tagteam_ready_used(false); std::fprintf(stderr, "[ONLINEMS] free-for-all players screen up\n"); }
    if ((ps || (setup && !cpuplan_old_menu())) && !g_ffao_cpu_job_set && dissidia_tagteam_lobby_editable()) {
        g_ffao_cpu_job_set = true; ffao_draw_cpu_jobs(); }   // the host draws each CPU team's random job once; it goes out in his beacon
    { static bool prev_setup = false; static int64_t entered_ms = 0; static uint32_t entered_gen = 0; if (g_ffao_entered && !entered_ms) { entered_ms = now; entered_gen = dissidia_tagteam_battle_gen(); } if (!g_ffao_entered) entered_ms = 0;
      static const bool gen_old = ENV_HOT("PSPRECOMP_TAGTEAM_FFAOBACK15_OLD") != nullptr;   // (a battle that ran counts, however short: 15 s alone left the host's screen locked after a match given up at once)
      if (setup && !prev_setup && g_ffao_started && g_ffao_entered && entered_ms && (now - entered_ms > 15000 || (!gen_old && dissidia_tagteam_battle_gen() != entered_gen)) && !ENV_HOT("PSPRECOMP_TAGTEAM_FFAOBACK_OLD")) {   // the setup screen is back after the battle: the players screen is editable again, Ready reset
            g_ffao_lobby = false; g_ffao_started = false; g_ffao_entered = false; g_ffao_go_armed = false; entered_ms = 0; g_ffao_cur = 0; g_ffao_fld = 1; dissidia_tagteam_lobby_flags_set(false, false);
            g_ffao_cpu_job_set = false; static const char* keep = ENV_HOT("PSPRECOMP_TAGTEAM_TEST_READYKEEP"); if (!keep) dissidia_tagteam_set_my_ready(false); std::fprintf(stderr, "[ONLINEMS] free-for-all: back from the battle: the players screen is editable again, READY reset\n"); dissidia_tagteam_result_players_back(); }
      prev_setup = setup; }
    g_ffao_was_ps = ps || setup;
    if (!(ps || setup)) { ffao_off("neither the party select nor the setup screen ran for 0.4 s"); return; }   // (my own Player Select, the loading gaps: the retail screens are idle then)
    bool go = false, busy = false; dissidia_tagteam_lobby_flags_get(&go, &busy);
    const bool host = dissidia_tagteam_lobby_editable();
    if (!partypanel_old_menu()) ce_pump(host);   // requests, answers and the table, also while the host's Battle Lobby is up
    if (g_dlg_open) { ffao_off("the host's Battle Lobby dialog", true); return; }   // the host's Battle Lobby is up
    if (g_ffao_pre) { g_ffao_pre = false; g_prev_buttons = g_raw_pad.load(std::memory_order_relaxed); std::fprintf(stderr, "[ONLINEMS] Teams: the first Battle Lobby is closed: the players screen\n"); }   // (the closing press is not a press on the players screen)
    else if (g_ffao_lobby) { g_ffao_lobby = false; dissidia_tagteam_lobby_flags_set(true, false); g_ffao_go_ms = now; g_ffao_started = true; std::fprintf(stderr, "[ONLINEMS] free-for-all: the Battle Lobby is done, go\n"); }
    { static const bool go_old = ENV_HOT("PSPRECOMP_TAGTEAM_FFAOGO_OLD") != nullptr; if (go_old) g_ffao_go_armed = true; else if (!go) g_ffao_go_armed = true;
      static bool told = false; if (!host && go && !g_ffao_started && !g_ffao_go_armed) { if (!told) { told = true; std::fprintf(stderr, "[ONLINEMS] free-for-all: the host's go is still the last match's: wait until it is off, then a new go\n"); } }
      else told = false; }
    if (!host && go && !g_ffao_started && g_ffao_go_armed) { g_ffao_started = true; g_ffao_go_armed = false; std::fprintf(stderr, "[ONLINEMS] free-for-all: the host's go, entering the battle\n"); }
    if (g_ffao_started && !g_ffao_entered && list && (host ? now - g_ffao_go_ms > 1800 : true)) { g_ffao_entered = true; g_ffao_enter_req.store(true); dissidia_tagteam_ready_used(true); }
    if (steady_ms() - g_ffao_pick_ms.load() > 20000) g_ffao_picking.store(false);
    // Only my own pick (the game's Player Select) takes the screen; a row changed by the host or a member makes the
    // setup screen step through other states for a frame, which would flash the old menu.
    if (setup && !list && !g_ffao_started) { ffao_off("the setup screen is not at its list (my own Player Select)"); return; }   // the game's Player Select (or another retail step) has the screen
    ps_frame(PsHost{true, list, setup, host, busy});
}
void online_flow_tick() {   // every pad poll
    // The players screen lets go of the pad once the menu overlay is gone: a start that leaves the setup screen without
    // retail's fade gap would otherwise keep the pad in battle.
    static const bool ffaopad_old = ENV_HOT("PSPRECOMP_TAGTEAM_FFAOPAD_OLD") != nullptr;
    if (g_ram && !ffaopad_old && r32(OVL_BASE) != 2) ffao_off("the menu overlay is gone");
    if (g_sps_on && spshared_on() && dissidia_tagteam_lobby_sp()) return;   // the offline players screen (sps_frame draws it)
    if (onlineflow_old() || !g_ram || r32(OVL_BASE) != 2 || !dissidia_tagteam_menu_mode_on()) { if (g_om_open) { g_om_open = false; g_ms_room = false; if (g_dlg_mode == 5) { g_dlg_open = false; g_dlg_mode = 0; } } return; }
    const bool hosting = psp_adhoc_matching_hosting();
    if (ENV_HOT("PSPRECOMP_TTMENUS_LOG")) { static int64_t lt = 0; const int64_t nw = steady_ms(); if (nw - lt > 1000) { lt = nw; uint8_t mm[5][6]; std::fprintf(stderr, "[ONLINEMS] tick: hosting %d in_session %d rooms %d\n", hosting, psp_adhoc_in_session(), psp_adhoc_matching_rooms(mm, 5)); } }
    if (!hosting && !g_om_open) {
        g_om_back_t = 0;
        // a room that closes after its Mode Select was done (g_om_open off) never dropped the room-host flag, so this
        // machine kept saying "host" in its beacon as a member of the next room.
        static const bool rh_old = ENV_HOT("PSPRECOMP_TAGTEAM_ROOMHOSTLEAVE_OLD") != nullptr, rs_old = ENV_HOT("PSPRECOMP_TAGTEAM_ROOMHOSTSTART_OLD") != nullptr;
        if (!rh_old && (rs_old ? g_om_done : psp_adhoc_matching_active())) dissidia_tagteam_room_host_set(false);
        g_om_done = false;
        room_list_draw(); room_title_tick();
        ffao_tick();
        return;
    }
    if (!hosting) {   // the room was closed under the Mode Select
        g_om_open = false; g_ms_room = false; if (g_dlg_mode == 5) { g_dlg_open = false; g_dlg_mode = 0; }
        dissidia_tagteam_room_host_set(false); return;
    }
    if (!g_om_open) {
        if (g_om_done) { room_title_tick(); ffao_tick(); return; }
        if (g_om_back_t && steady_ms() - g_om_back_t < 4000) return;   // (Circle was handed to the room screen: give it time to close the room)
        g_om_back_t = 0;
        // test aid: the fast Communications start (mp_fast.py) gives the host's lobby through settings.ini; PSPRECOMP_TTMENUS_TEST=1 (mp_menus.py) walks the new menu
        if (ENV_HOT("PSPRECOMP_TEST_FAST_COMM_TAG") && !ENV_HOT("PSPRECOMP_TTMENUS_TEST")) { g_om_done = true; dissidia_tagteam_room_host_set(true); ffao_tick(); return; }
        dissidia_tagteam_room_host_set(true);
        g_om_open = true; g_ms_room = true; g_ms_first = true; g_dlg_mode = 5; g_dlg_open = true;
        std::fprintf(stderr, "[ONLINEMS] mode select open (room host)\n");
    }
    ge_draw_set_game_layer_ttl(160);
    const int r = modesel_frame(nullptr, nullptr, true);
    if (r == 2) {   // Circle: the player's press is handed to the retail room screen below, whose own Circle closes the room. This screen comes back if the room is still open after 4 s.
        g_om_open = false; g_ms_room = false; g_dlg_open = false; g_dlg_mode = 0; g_om_back_t = steady_ms();
        g_inj_why = "Game Type: the player's Circle handed to the room screen"; g_inject_circle.store(6, std::memory_order_relaxed);
        std::fprintf(stderr, "[ONLINEMS] Circle: handed to the room screen (it closes the room)\n");
    }
    if (r == 1) {
        uint8_t L[10]; dissidia_tagteam_lobby_get(L);
        g_om_open = false; g_om_done = true; g_ms_room = false; g_dlg_open = false; g_dlg_mode = 0;
        std::fprintf(stderr, "[ONLINEMS] chosen: mode %d size %d (%s)\n", L[0], L[1], kLobbyModes[lobby_mode_index(L)].label);
    }
}
void trip_tick() {   // every pad poll
    if (ps_old()) return;
    const int64_t now = steady_ms();
    if (g_start_cover) start_cover_draw();
    if (g_trip_post && g_qb_mode == QB_RETURN && now - g_qb_last_ms <= 100) trip_draw(post_white(), true);   // after a battle: the players screen over the setup screen, fading to white with the app's way out
    if (g_trip_out) { const float t = static_cast<float>(now - g_trip_t0) / kTripFadeMs; if (t < 1.3f && now - g_qb_last_ms > 200) trip_draw(t, true); else g_trip_out = 0; }
    if (g_qb_mode == QB_RETURN && now - g_qb_last_ms > 100) {   // the app is gone: white until the start menu runs again, then the players screen fades in
        if (g_main_seen_ms > g_qb_last_ms + 50) { if (!g_trip_in_t0) g_trip_in_t0 = now; trip_draw(trip_in_white(), true); }
        else trip_draw(1.f, true);
    }
}

}  // namespace

bool dissidia_tagteam_onlineflow() { return !onlineflow_old(); }   // menu_settings.cpp: Communications > Tag Team Battle opens the Group Battle screen at once (the host's Mode Select comes with his room)
bool dissidia_tagteam_sps_on() { return g_sps_on; }   // the offline players screen flow is running
bool dissidia_tagteam_post_flow() { return g_trip_post && g_qb_mode == QB_RETURN; }
void dissidia_tagteam_main_tick_seen() { g_main_seen_ms = steady_ms(); }   // menu_settings.cpp: the start menu's top level or sub-list ran

void dissidia_menu_rows_fade_tick();
static uint32_t menu_pad_inner(uint32_t raw) {
    {   // (the battle hands the pads out itself: here only while the players screen or a trip from it is up)
        static bool own = false; const bool want = g_sps_on && sps_own_pads() && (g_sps_trip >= 0 || (g_dlg_open.load(std::memory_order_relaxed) && g_dlg_mode == 3 && !g_sps_lobby_first));
        if (want != own) { own = want; psp_input_set_local_players(want ? dissidia_split_local_players() : 0); std::fprintf(stderr, "[SPSHARED] %s\n", want ? "everybody has their own controller" : "every controller works the menus"); }
        if (want && g_sps_trip > 0) { bool there = false; const uint32_t b = sps_local_bits(g_sps_trip, &there); if (there) raw = b; }   // the player it is for
    }
    trip_tick(); online_flow_tick(); dissidia_menu_rows_fade_tick();
    raw = room_page_tick(raw);
    if (ms_log()) { static uint32_t prev = 0; const uint32_t e = raw & ~prev; prev = raw; if (e & (BTN_UP | BTN_DOWN)) g_ms_press_t = std::chrono::steady_clock::now(); }
    g_raw_pad.store(raw, std::memory_order_relaxed);
    // The players screen reads a poll's pad only at the next poll, so a Circle that closes one of our panels would
    // reach retail first and leave. A Circle held while a party panel, CPU fighter grid, remove confirm or job drawer
    // is up stays ours until released.
    if (static const bool pc_old = ENV_HOT("PSPRECOMP_TAGTEAM_PANELCIRCLE_OLD") != nullptr; !pc_old && g_ffao_own.load(std::memory_order_relaxed) && (raw & BTN_CIRCLE) && !(g_ffao_eat.load() & BTN_CIRCLE) && ffao_panel_up()) {
        g_ffao_eat.fetch_or(BTN_CIRCLE); std::fprintf(stderr, "[PARTYPANEL] the Circle that closes one of our panels is ours: hidden from the retail screen until released\n"); }
    if (leavedlg_on() && g_ffao_own.load(std::memory_order_relaxed) && g_ffao_list.load() && !g_ffao_started) g_ffao_eat.fetch_or(raw & BTN_CIRCLE);   // Circle opens our leave dialog
    { const uint32_t eat = g_ffao_eat.load(std::memory_order_relaxed) & raw; g_ffao_eat.store(eat, std::memory_order_relaxed);
      if (g_ffao_own.load(std::memory_order_relaxed)) return (raw & BTN_CIRCLE & ~eat) ? BTN_CIRCLE : 0u; }   // the online Free-for-all screen has the pad (Circle goes to the game: leave)
    const int sr = g_sp_row.load(std::memory_order_relaxed);
    if (sr >= 0) {   // single player tag mode, round dialog of the 2nd round on: the cursor stays on STRENGTH / LEVEL / TYPE
        static bool inj = false;
        if (sr == 0 && dissidia_tagteam_inject_old()) { g_inj_why = "round dialog opened on STAGE: Down (INJECT_OLD)"; inj = !inj; raw = inj ? (raw | BTN_DOWN) : (raw & ~BTN_DOWN); }   // opened on STAGE: one Down (old; now sp_dlg_hook starts it on STRENGTH)
        else if (sr == 0) raw &= ~BTN_UP;
        else if (sr == 1) raw &= ~BTN_UP;
        else if (sr == 3) raw &= ~BTN_DOWN;
    }
    if (int ij = g_inject_cross.load(std::memory_order_relaxed); ij > 0) { g_inj_why = "Add CPU: Cross for the setup screen (INJECT_OLD)"; g_inject_cross.store(ij - 1, std::memory_order_relaxed); raw = (ij == 2) ? (raw | BTN_CROSS) : (raw & ~BTN_CROSS); }   // Add CPU: one Cross press (edge) for the screen
    if (steady_ms() - g_circle_stamp.load(std::memory_order_relaxed) < 100) raw &= ~BTN_CIRCLE;   // the setup screen's list: Circle is ours (back to the lobby)
    if (g_sp_l_block.load(std::memory_order_relaxed) && steady_ms() - g_l_stamp.load(std::memory_order_relaxed) < 100) raw &= ~BTN_L;
    if (g_sp_sq_block.load(std::memory_order_relaxed) && g_pad_polls.fetch_add(1, std::memory_order_relaxed) - g_sq_stamp.load(std::memory_order_relaxed) < 40u) raw &= ~BTN_SQUARE;
    else g_pad_polls.fetch_add(1, std::memory_order_relaxed);
    if (const int eb = g_enter_block.load(std::memory_order_relaxed); eb && g_pad_polls.load(std::memory_order_relaxed) - g_enter_stamp.load(std::memory_order_relaxed) < 40u) { raw &= ~0x8u; if (eb == 2) raw &= ~BTN_CROSS; }   // the CPU party has no opponent yet: Start (and Cross on Enter Battle) do nothing
    if (int st = g_script_t.load(std::memory_order_relaxed); st >= 0) {   // the scripted pass (Party A, the CPU's 1st slot, a character, down to OK, OK)
        // The scripted pass starts at poll 40 (Party Select is up after ~0.5 s) and later steps follow at kScriptScale
        // of their nominal spacing (PSPRECOMP_TAGTEAM_SCRIPT_SCALE; 1 = unscaled). The first event alone is a hop to
        // CPU Select (g_script_lim < 1000).
        static const float sc = ENV_HOT("PSPRECOMP_TAGTEAM_SCRIPT_SCALE") ? static_cast<float>(std::atof(ENV_HOT("PSPRECOMP_TAGTEAM_SCRIPT_SCALE"))) : 0.3f;
        static const bool old_t = ENV_HOT("PSPRECOMP_TAGTEAM_SLOWMENU") != nullptr;
        const int lim = g_script_lim.load(std::memory_order_relaxed);
        {
            const int base0 = old_t ? 220 : (ENV_HOT("PSPRECOMP_TAGTEAM_SCRIPT_WAIT") ? std::atoi(ENV_HOT("PSPRECOMP_TAGTEAM_SCRIPT_WAIT")) : 40), sp = old_t ? 1 : 0;
            struct Ev { int t; uint32_t b; };
            const Ev ev[] = {{0, BTN_CROSS}, {int(120 * (old_t ? 1.f : sc)), BTN_CROSS}, {int(240 * (old_t ? 1.f : sc)), BTN_CROSS}, {int(360 * (old_t ? 1.f : sc)), BTN_DOWN}, {int(380 * (old_t ? 1.f : sc)), BTN_DOWN}, {int(400 * (old_t ? 1.f : sc)), BTN_DOWN}, {int(420 * (old_t ? 1.f : sc)), BTN_DOWN}, {int(440 * (old_t ? 1.f : sc)), BTN_DOWN}, {int(500 * (old_t ? 1.f : sc)), BTN_CROSS}};
            (void)sp;
            static int zero = -1; if (st == 0 || zero < 0) { /* st counts polls since Party Select was up */ }
            uint32_t m = 0; for (size_t i = 0; i < sizeof ev / sizeof ev[0]; i++) { if (lim < 1000 && i > 0) break; const int t0 = ev[i].t + base0; if (st >= t0 && st < t0 + 4) m |= ev[i].b; }
            const int endt = (lim < 1000 ? 4 + 20 : ev[8].t + 40) + base0;
            if (!old_t && !ENV_HOT("PSPRECOMP_TAGTEAM_FFA_NOCOVER")) {   // the screens the script passes are covered by the players screen's background
                ge_draw_set_game_layer_ttl(160); g_layer.begin(std::max(2, psp_sddialog::output_scale()));
                gs_background(); gs_title(mode3_title(), mode3_sub());
                const char* t = lim < 1000 ? "Opening the character select..." : "Starting the battle...";
                const float w = g_layer.text(t, true, 9.f, 0, 0, LayerColor{0, 0, 0, 0}, true); g_layer.text(t, true, 9.f, (kScrW - w) / 2.f, 140.f, LayerColor{40, 42, 80, 1.f});
                g_layer.tag("ffa_cover"); g_layer.publish();
            }
            g_script_t.store(st > endt ? -1 : st + 1, std::memory_order_relaxed);
            { static bool logged = false; if (st == 0 && !logged) { logged = true; std::fprintf(stderr, "[INJECT] scripted Party Select / CPU Select pass active (it overrides Cross / Down / Up / Circle of the player's pad; FFA_PSOLD / KEEPPARTY / PREOLD only)\n"); } else if (st > 0) logged = false; }
            if (m) g_inj_why = "scripted Party Select / CPU Select pass (FFA_PSOLD / KEEPPARTY / PREOLD)";
            raw = (raw & ~(BTN_CROSS | BTN_DOWN | BTN_UP | BTN_CIRCLE)) | m;
        }
    }
    if (const int cf = g_col_fix.load(std::memory_order_relaxed); cf && (cf == 1 || dissidia_tagteam_inject_old()) && !ENV_HOT("PSPRECOMP_TAGTEAM_COLFIX_OFF") && g_pad_polls.load(std::memory_order_relaxed) - g_enter_stamp.load(std::memory_order_relaxed) < 40u) {
        if (cf == 1) raw &= ~(BTN_RIGHT | BTN_LEFTK);
        else { g_inj_why = "Communications setup: Right from a round row (INJECT_OLD)"; static bool inj = false; inj = !inj; raw &= ~(BTN_CROSS | BTN_LEFTK); raw = inj ? (raw | BTN_RIGHT) : (raw & ~BTN_RIGHT); }   // a round row: back to the party column
    }
    dissidia_tagteam_result_tick();   // (a decided Free-for-all: the result screen's rows)
    raw = dissidia_tagteam_result_pad(raw);   // the Free-for-all result screen (own, tagteam_result.cpp)
    if (g_swallow_close) {   // the press that closed the battle lobby never reaches the retail screen below (a Circle there asks to disconnect: the host left the group and the members fell back to the room / Party Select)
        const uint32_t held = raw & (BTN_CIRCLE | BTN_CROSS);
        if (held && steady_ms() - g_swallow_t < 1500) { static int64_t logged_t = 0; if (logged_t != g_swallow_t) { logged_t = g_swallow_t; std::fprintf(stderr, "[TTLOBBY] the press that closed the lobby is swallowed (%04X held)\n", (unsigned)held); } raw &= ~held; } else g_swallow_close = false;
    }
    if (dissidia_tagteam_result_active()) return raw;
    static std::atomic<int> hold{0};   // a button that closed a dialog stays down for a few polls: the screen under it must not see it
    // The poll hold below can end while a slow press is still down, and retail's screen would take that Cross as a new
    // press (starting the battle from Enter Battle). The buttons that closed one of our dialogs stay hidden from retail
    // until released.
    static uint32_t dlg_held = 0; static int64_t dlg_held_t = 0; static bool dlg_was = false;
    static const bool dlg_swallow_old = ENV_HOT("PSPRECOMP_TAGTEAM_DLGSWALLOW_OLD") != nullptr;
    const bool dlg_now = g_dlg_open.load(std::memory_order_relaxed);
    if (dlg_was && !dlg_now && !dlg_swallow_old) { dlg_held = raw & (BTN_CIRCLE | BTN_CROSS); dlg_held_t = steady_ms(); }
    dlg_was = dlg_now;
    if (dlg_now) { hold.store(12, std::memory_order_relaxed); return 0u; }
    if (const int h = hold.load(std::memory_order_relaxed); h > 0) { hold.store(h - 1, std::memory_order_relaxed); return 0u; }
    if (dlg_held) {
        dlg_held &= raw;   // (a released button is let go for good)
        if (dlg_held && steady_ms() - dlg_held_t < 3000) { static int64_t logged_t = 0; if (logged_t != dlg_held_t) { logged_t = dlg_held_t; std::fprintf(stderr, "[DLGSWALLOW] the press that closed a dialog is still down after the hold: hidden from the screen until released (%04X)\n", (unsigned)dlg_held); } raw &= ~dlg_held; }
        else dlg_held = 0;
    }
    if (int ic = g_inject_circle.load(std::memory_order_relaxed); ic > 0) { g_inj_why = "Circle for retail's setup screen (INJECT_OLD)"; g_inject_circle.store(ic - 1, std::memory_order_relaxed); raw = (ic >= 3 && ic <= 5) ? (raw | BTN_CIRCLE) : (raw & ~BTN_CIRCLE); }
    if (int lk = g_linkdlg_ok.load(std::memory_order_relaxed); lk > 0) { g_inj_why = "OK for retail's link-lost dialog (LINKDLG)"; g_linkdlg_ok.store(lk - 1, std::memory_order_relaxed); raw = (lk >= 3 && lk <= 5) ? (raw | BTN_CROSS) : (raw & ~BTN_CROSS); }
    if (int il = g_inject_late.load(std::memory_order_relaxed); il > 0) { g_inj_why = "list confirm Cross after the Mode Select (INJECT_OLD)"; g_inject_late.store(il - 1, std::memory_order_relaxed); raw = (il >= 3 && il <= 5) ? (raw | BTN_CROSS) : (raw & ~BTN_CROSS); }
    return raw;
}

// Proof that no button is pressed for the player: any bit this filter adds to the pad is logged with its reason.
// Default paths add none; the injections are opt-in.
void dissidia_tagteam_inject_log(const char* who, uint32_t before, uint32_t after, const char* why) {
    static uint32_t lasts[2] = {0, 0}; uint32_t& last = lasts[who[0] == 't' && who[1] == 'a' ? 0 : 1];
    const uint32_t added = after & ~before;
    if (added != last) { if (added) std::fprintf(stderr, "[INJECT] %s adds pad bits %04X to the player's pad (%04X -> %04X): %s\n", who, added, before, after, why ? why : "unknown"); last = added; }
}
void dissidia_tagteam_inject_why(const char* why) { g_inj_why = why; }
// test aid PSPRECOMP_TAGTEAM_TEST_DLGSWALLOW=1 (regression check sp_dlg_swallow): on the first pad poll, run the real filter through a dialog closed by a Cross that stays
// down for 20 polls, then a release and a new press; logs how many held polls reached the screen and whether the new press did ([DLGSWALLOW] self-test).
void dlg_swallow_selftest() {
    static bool done = false; if (done || !ENV_HOT("PSPRECOMP_TAGTEAM_TEST_DLGSWALLOW") || g_dlg_open.load()) return; done = true;
    g_dlg_open = true; for (int i = 0; i < 3; i++) menu_pad_inner(BTN_CROSS);
    g_dlg_open = false; int leaked = 0; for (int i = 0; i < 20; i++) if (menu_pad_inner(BTN_CROSS) & BTN_CROSS) leaked++;
    menu_pad_inner(0u); const bool fresh = (menu_pad_inner(BTN_CROSS) & BTN_CROSS) != 0; menu_pad_inner(0u);
    std::fprintf(stderr, "[DLGSWALLOW] self-test: the held Cross that closed a dialog reached the screen on %d of 20 polls; a new press after the release %s\n", leaked, fresh ? "passed" : "was blocked");
}
uint32_t dissidia_tagteam_menu_pad(uint32_t raw) {
    dlg_swallow_selftest();
    g_inj_why = nullptr;
    const uint32_t out = menu_pad_inner(raw);
    dissidia_tagteam_inject_log("tag menu pad filter", raw, out, g_inj_why);
    return out;
}
// The mode select (menu_settings.cpp calls these from the start menu's updates): the screen after choosing Tag Team Battle.
uint32_t dissidia_tagteam_raw_pad() { return g_raw_pad.load(std::memory_order_relaxed); }   // the pad before the dialogs took it
void dissidia_tagteam_modesel_open() { sps_end(); g_ms_first = true; g_dlg_mode = 5; g_dlg_open = true; }
bool dissidia_tagteam_modesel_active() { return g_dlg_open.load() && (g_dlg_mode == 5 || g_ms_pre); }
int dissidia_tagteam_modesel_frame(uint8_t* rdram, recomp_context* ctx, bool online) {
    if (g_ms_pre && g_dlg_mode == 2 && !g_sps_lobby_first && !g_join.open && spshared_on() && spl_wanted() && g_spl_n != dissidia_split_local_players()) {   // players joined in the Free-for-all's lobby (it comes after the picks): they choose now
        g_dlg_mode = 3; g_dlg_open = true; std::fprintf(stderr, "[SPLITPICK] players joined in the lobby: they choose first\n"); }
    if (g_ms_pre && spshared_on() && g_dlg_mode != 2) return sps_frame();
    if (g_ms_pre) {   // the Free-for-all's players screen / lobby, hosted here
        const uint32_t b = g_raw_pad.load(std::memory_order_relaxed), pressed = dir_repeat(b, b & ~g_prev_buttons, g_dlg_open && g_dlg_mode >= 2 && g_dlg_mode <= 4); g_prev_buttons = b;
        g_layer.begin(std::max(2, psp_sddialog::output_scale()));
        const bool was_lobby = g_dlg_mode == 2;
        if (g_dlg_mode == 2) lobby_dialog(rdram, ctx, pressed, 1.f); else ffa_screen(rdram, ctx, pressed);
        if (g_sps_lobby_first && (g_dlg_mode != 2 || !g_dlg_open)) {   // the team modes' lobby before the picks: any way out of it is the players screen
            g_sps_lobby_first = false; g_ffa_autostart = false; g_ffa_flow = true; g_dlg_mode = 3; g_dlg_open = true; g_cover_until = std::chrono::steady_clock::now();
            std::fprintf(stderr, "[SPSHARED] the first Battle Lobby is closed: the players screen\n"); }
        if (!ps_old() && (!g_ms_pre || !g_dlg_open)) { if (was_lobby && !g_dlg_open) g_start_cover = true; trip_draw(0.f, false); }   // the choice was made this frame: the screen stays (the trip's fade to white follows)
        else { const float w = trip_in_white(); if (w > 0.f) g_layer.band(0.f, 0.f, kScrW, 272.f, [&](float, float) { return LayerColor{255, 255, 255, w}; }); }
        g_layer.tag(dlg_tag()); g_layer.publish();
        if (g_ms_pre && !g_dlg_open) { g_ms_pre = false; g_ms_done = true; g_dlg_mode = 0; std::fprintf(stderr, "[FFA] Mode Select: players and lobby done, the game's screens are passed by the script\n"); return 1; }
        if (!g_ms_pre && g_ms_hop && !g_dlg_open) return 1;
        return 0;
    }
    const int r = modesel_frame(rdram, ctx, online);
    if (g_ms_pre) return 0;
    if (r) { g_dlg_open = false; g_dlg_mode = 0; }
    return r;
}
// A list screen in the menu style (the Battle Lobby's look) for other modes: Training's options panel (training.cpp). rows = label / value; publishes the game layer.
void dissidia_menu_style_list(const std::string& title, const std::string& sub, const std::vector<std::pair<std::string, std::string>>& rows, int sel, const std::string& help, const std::string& footer, int more) {
    g_layer.begin(std::max(2, psp_sddialog::output_scale()));
    gs_background(); gs_title(title, sub);
    const float x0 = 38.f, x1 = 442.f, y0 = 40.f, h = 16.f;
    for (size_t i = 0; i < rows.size(); i++) gs_row(x0, x1, y0 + h * float(i), h - 1.f, static_cast<int>(i) == sel, rows[i].first, rows[i].second, !rows[i].second.empty(), 6.6f);
    // more rows above (bit 0) / below (bit 1) the window: an arrow at that end of the list
    if (more & 1) gs_arrow((x0 + x1) / 2.f, y0 - 3.f, 3.2f, 0, LayerColor{70, 74, 200, 1.f});
    if (more & 2) gs_arrow((x0 + x1) / 2.f, y0 + h * float(rows.size()) + 2.5f, 3.2f, 1, LayerColor{70, 74, 200, 1.f});
    gs_footer(footer, help);
    g_layer.tag("train_options"); g_layer.publish();
}
void dissidia_menu_style_clear() { g_layer.begin(std::max(2, psp_sddialog::output_scale())); g_layer.tag("style_clear"); g_layer.publish(); }
void dissidia_menu_play_se(uint8_t* rdram, recomp_context* ctx, int id) { play_se(rdram, ctx, id); }
void dissidia_tagteam_modesel_draw_frozen(bool online) {
    if (g_trip_out && !dissidia_tagteam_inject_old()) return;   // (trip_tick draws it)
    ge_draw_set_game_layer_ttl(kHoldTtlMs);
    if (g_ms_ffa && !ps_old() && (g_qb_mode == QB_PICK || g_qb_mode == QB_START || g_qb_mode == QB_DETOUR)) return;   // the Free-for-all trips draw their own fade (trip_tick)
    modesel_draw(online);
}   // after a choice: the Mode Select stays on screen, cursor on the chosen row, until the next menu opens (the layer expires 150 ms after the last draw)
// The list row the confirm starts (menu_settings.cpp writes it to the sub-list cursor): a Free-for-all pick opens Quick Battle (1-on-1) (row 0) for its Player Select.
uint32_t dissidia_tagteam_modesel_target(bool sp, uint32_t def) { return (sp && g_ms_ffa && !ps_old() && g_qb_mode == QB_PICK) ? 0u : def; }
bool dissidia_tagteam_inject_old() { static const bool o = ENV_HOT("PSPRECOMP_TAGTEAM_INJECT_OLD") != nullptr || ENV_HOT("PSPRECOMP_TAGTEAM_FFA_PSOLD") != nullptr; return o; }   // the list confirm is called, not pressed
void dissidia_tagteam_modesel_confirm(bool sp) {
    if (dissidia_tagteam_inject_old()) g_inject_late.store(9, std::memory_order_relaxed);
    else { g_trip_out = 2; g_trip_online = !sp; g_trip_t0 = steady_ms(); }   // the Mode Select fades to white with the list (the list is never seen behind it)
    if (sp && g_ms_ffa && !ps_old() && !ENV_HOT("PSPRECOMP_TAGTEAM_FFA_KEEPPARTY") && !ENV_HOT("PSPRECOMP_TAGTEAM_FFA_PREOLD")) {
        if (g_ms_hop) g_qb_mode = QB_PICK; else { g_qb_mode = QB_START; g_ffa_autostart = menuwalk_old(); g_nw_start = !menuwalk_old(); g_nw_armed = false; if (!ffawalk_old()) { g_rearm = false; g_lobby_pending = false; g_dlg_open = false; g_dlg_mode = 0; g_ffa_walk_t0 = steady_ms(); g_ffa_walk_seen = false; ffawalk_log("start", 0); } }
        if (g_qb_mode == QB_PICK) { g_trip_out = 1; g_trip_t0 = steady_ms(); } else { g_trip_out = 0; g_start_cover = true; g_start_exit_t0 = 0; }
        g_trip_in_t0 = 0;
        std::fprintf(stderr, "[FFA] list confirm: %s\n", g_qb_mode == QB_PICK ? "Quick Battle (1-on-1) for the Player Select pick" : "Quick Battle (Party) straight to the setup screen (no Party Select / CPU Select)");
        return;
    }
    if (sp && g_ms_ffa && !ENV_HOT("PSPRECOMP_TAGTEAM_FFA_KEEPPARTY") && !ENV_HOT("PSPRECOMP_TAGTEAM_FFA_PREOLD")) {
        if (g_ms_hop) { g_lobby_pending = true; g_script_lim.store(220, std::memory_order_relaxed); }   // the player's own trip to the game's selector (P2..P4: Party Select is passed for him)
        else g_script_lim.store(1000, std::memory_order_relaxed);
        g_ps_frames.store(0, std::memory_order_relaxed);
        if (g_script_lim.load() >= 0) g_script_t.store(0, std::memory_order_relaxed);
    }
}   // the start menu sees a Cross press after the hold
// menu_settings.cpp, when the Battle Mode list returns after the Quick Battle app: a Free-for-all pick trip ends on the
// players screen with the pick in its field. Returns true when it took over (the Mode Select is not reopened).
bool dissidia_tagteam_ffa_ps_return() {
    if (g_qb_mode != QB_RETURN && g_qb_mode != QB_DETOUR) return false;   // (a detour that ended on the list: no pick)
    if (g_qb_mode == QB_DETOUR) g_ps_pick = 0;
    g_qb_mode = QB_NONE;
    if (!sps_return()) {
    if (g_ps_pick >= 1 && g_ps_pick <= 33 && g_hop_slot >= 0) {
        const int pick = g_ps_pick;
        if (g_hop_slot == 0) { uint8_t p1[2] = {0, 255}; dissidia_tagteam_ffa_p1_get(p1); const int f = g_hop_field - 1; if (f == 1 && p1[0] == pick && !dupteam_off()) { std::fprintf(stderr, "[FFA] tag-in %d is the main: not allowed\n", pick); } else p1[f] = static_cast<uint8_t>(pick); if (f == 0 && p1[1] == pick) p1[1] = 255; if (f == 1 && p1[0] == pick && dupteam_off()) p1[0] = 0; dissidia_tagteam_ffa_p1_set(p1); }
        else { uint8_t sl[4] = {1, 0, 0, 5}; dissidia_tagteam_ffa_get(g_hop_slot - 1, sl); if (g_hop_field == 1) { sl[0] = 1; sl[1] = static_cast<uint8_t>(pick); if (sl[2] == pick) sl[2] = 0; } else if (!(sl[1] == pick && !dupteam_off())) sl[2] = static_cast<uint8_t>(pick); dissidia_tagteam_ffa_set(g_hop_slot - 1, sl); }
        dissidia_tagteam_ffa_look_set(g_hop_slot, g_hop_field, g_ps_look);
    }
    std::fprintf(stderr, "[FFA] back from Player Select: P%d %s = %d (look %d): the players screen again\n", g_hop_slot + 1, g_hop_field == 1 ? "main" : "tag-in", g_ps_pick, g_ps_look);
    }
    g_ms_pre = true; g_ms_hop = false; g_ms_ffa = true; g_ffa_flow = true; g_ffa_then_lobby = true; g_dlg_mode = 3; g_dlg_open = true; g_lob_sp = true; g_dlg_bp = false; g_dlg_sp = false; g_lob_row = 0;
    g_ffa_slot = g_hop_slot >= 0 ? g_hop_slot : ffa_first_slot(); g_ffa_field = g_hop_field; g_hop_slot = -1; g_ps_pick = 0; g_prev_buttons = g_raw_pad.load(std::memory_order_relaxed);
    if (!g_trip_in_t0) g_trip_in_t0 = steady_ms();
    g_trip_post = false;
    return true;
}
void dissidia_tagteam_lobby_pending(bool on) {
    if (on && !ps_old() && (g_qb_mode == QB_PICK || g_qb_mode == QB_START || g_qb_mode == QB_DETOUR || g_start_cover)) { g_lobby_pending = false; g_ms_done = false; return; }
    if (on && g_ms_done) { g_ms_done = false; return; } g_lobby_pending = on;
}   // (a Free-for-all that was set up in the Mode Select goes straight on)

// 9 Dec (TODO "the room host must never stay stuck on Creating room", seen 7 Dec on v0.1.36): the Group Battle app's lobby state machine (lobby object L = A2 + 0x238,
// state machine at L + 0x1D4 = {state*, heap, curId, nextId, ..}, docs/battle-engine/menu-multilobby.md section 3.2) only takes the "create room" event in its idle state 0.
// A host whose start never completes (state 4: every accept / the EXIT marker must be answered by each member, and a lost packet used to leave it waiting for ever; the
// matching layer retransmits now, psp_hle_adhoc.cpp) or whose group never comes up (state 1) stays in that state, the old matching is never deleted, and the next "Create
// Room" press just shows "Creating room..." for ever (the event is dropped). After 15 s in state 4 / 12 s in state 1 (a normal start takes under 3 s) the room is abandoned
// the way the app's own error path does it: the state machine is asked for its close state (2: matching stopped and deleted, group left, port released; then idle) and the
// screen goes to 15 (text 218 "Room has been deleted due to a connection error", OK leads back to the room menu). PSPRECOMP_ROOM_WATCHDOG_OLD=1: off.
FuncPtr g_orig_lobby_update = nullptr;
void lobby_update_hook(uint8_t* rdram, recomp_context* ctx) {
    static const bool off = ENV_HOT("PSPRECOMP_ROOM_WATCHDOG_OLD") != nullptr;
    const uint32_t A2 = static_cast<uint32_t>(ctx->r[4]);
    g_lobby_app_ms.store(steady_ms());
    if (!off && okp(A2) && static_cast<int32_t>(r32(A2 + 0x274u)) == -1 && r32(A2 + 0x258u) < 2u) {   // the app runs, in a create-room mode (host)
        const uint32_t L = r32(A2 + 0x238u);
        if (okp(L)) {
            const uint32_t sm = L + 0x1D4u, cur = r32(sm + 8u), nxt = r32(sm + 0xCu);
            static uint32_t w_A2 = 0, w_cur = 99; static int64_t w_t0 = 0;
            const int64_t now = steady_ms();
            if (A2 != w_A2 || cur != w_cur || nxt != cur) { w_A2 = A2; w_cur = cur; w_t0 = now; }
            else if ((cur == 4 && now - w_t0 > 15000) || (cur == 1 && now - w_t0 > 12000)) {
                const uint32_t mgr = A2 + 0x1B0u; const uint32_t depth = r32(mgr + 0x84u);
                std::fprintf(stderr, "[ROOMWATCH] the room host sat in lobby state %d for %lld ms (matching state %u): abandoning the room, closing the lobby (state 2) and showing the connection-lost screen\n",
                             static_cast<int>(cur), static_cast<long long>(now - w_t0), r32(L + 8u + 0x190u));
                w32(sm + 0xCu, 2u);                  // FUN_08A6E2CC(sm, 2, 0, 0): the close state (stop + delete the matching, adhocctl disconnect, release the port)
                if (depth < 8u) w32(mgr + depth * 0x10u + 0xCu, 15u);   // FUN_08A79E68(mgr, 15): "connection error" screen, then the tear-down screen 10
                w_t0 = now; w_cur = 99;
            }
        }
    }
    g_orig_lobby_update(rdram, ctx);
}

void dissidia_tagteam_menu_install(uint8_t* rdram) {
    g_ram = rdram;
    if (!ENV_HOT("PSPRECOMP_ROOM_WATCHDOG_OLD") && (g_orig_lobby_update = ovl_menu_lookup(0x08A6CFA8u))) psp_dispatch_register(0x08A6CFA8u, lobby_update_hook);
    if (fb_cfg().on && (g_orig_sm_push = ovl_menu_lookup(SM_PUSH))) psp_dispatch_register(SM_PUSH, sm_push_hook);
    if (ENV_HOT("PSPRECOMP_MENU_NOTAGTEAM")) return;
    g_orig_tick = ovl_menu_lookup(SETUP_TICK);
    g_play_se = psp_dispatch_probe_lookup(PLAY_SE);
    {   // every sound request of the game passes here: the SELOG debug log, and the retail result scene's own requests are replaced while our result screen is up (tagteam_result.cpp)
        static FuncPtr o_se = g_play_se, o_req = psp_dispatch_probe_lookup(0x088A24D4u);
        static const bool lg = ENV_HOT("PSPRECOMP_TAGTEAM_SELOG") != nullptr;
        if (o_req) {
            dissidia_tagteam_result_install(o_req);
            psp_dispatch_register(0x088A24D4u, [](uint8_t* rdram, recomp_context* ctx) {
                const uint32_t ra = static_cast<uint32_t>(ctx->r[31]);
                if (lg) std::fprintf(stderr, "[SELOG] t=%lld request a0=%u a1=%u a2=%u (ra %08X)%s\n", static_cast<long long>(steady_ms()), static_cast<uint32_t>(ctx->r[4]), static_cast<uint32_t>(ctx->r[5]), static_cast<uint32_t>(ctx->r[6]), ra, dissidia_tagteam_result_mute_scene(ra) ? " muted" : "");
                if (dissidia_tagteam_result_mute_scene(ra)) { ctx->r[2] = 0; return; }
                o_req(rdram, ctx);
            });
        }
        (void)o_se;
    }
    if (!g_orig_tick) { std::fprintf(stderr, "[TTCPU] setup screen hook not installed\n"); return; }
    // #232 spike 0.2 (docs/own-session.md): PSPRECOMP_OWNSTART_PROBE=1 logs, at retail's Communications battle start FUN_08AB74FC(local index), what the battle is
    // started from: the setup table *0x089D8508 (0x2A80 bytes), the party data table *0x089D7F38 (56284 bytes), whole and per 1 KB, and the session root's
    // fields, so the copies can be compared ([OWNSTART]: what is the same everywhere, what is per machine).
    dissidia_own_session_install(rdram);   // own_session.cpp (#232 spike 0.3: PSPRECOMP_TEST_OWNREC)
    if ((ENV_HOT("PSPRECOMP_OWNSTART_PROBE") || ENV_HOT("PSPRECOMP_TEST_OWNREC")) && ovl_menu_lookup(0x08AB74FCu)) psp_dispatch_register(0x08AB74FCu, [](uint8_t* rdram, recomp_context* ctx) {
        static FuncPtr o = ovl_menu_lookup(0x08AB74FCu);
        if (static const bool orc = ENV_HOT("PSPRECOMP_TEST_OWNREC") != nullptr; orc) { dissidia_ownrec_compare(rdram); if (!ENV_HOT("PSPRECOMP_OWNSTART_PROBE")) { o(rdram, ctx); return; } }
        auto h = [&](uint32_t a, uint32_t n) { uint32_t x = 2166136261u; for (uint32_t i = 0; i < n; i++) x = (x ^ rdram[psp_off((a + i))]) * 16777619u; return x; };
        auto dump = [&](const char* what, uint32_t a, uint32_t n) {
            if (!okp(a)) { std::fprintf(stderr, "[OWNSTART] %s: no table (%08X)\n", what, a); return; }
            std::string o; char b[24]; for (uint32_t k = 0; k < n; k += 1024u) { std::snprintf(b, sizeof b, " %08X", h(a + k, std::min(1024u, n - k))); o += b; }
            std::fprintf(stderr, "[OWNSTART] %s %08X (%u bytes): hash %08X, per KB:%s\n", what, a, n, h(a, n), o.c_str());
        };
        const uint32_t root = r32(0x089D8364u), bs = r32(0x089D6A10u);
        std::fprintf(stderr, "[OWNSTART] FUN_08AB74FC(local index %d): root %08X peers %u local peer %u state %u; bs %08X; online flag %u\n", static_cast<int>(ctx->r[4]), root,
            okp(root) ? r32(root + 0x804u) : 0u, okp(root) ? r32(root + 0x1644u) : 0u, okp(root) ? r32(root + 0x1658u) : 0u, bs, r32(r32(0x089D8140u) + 0x1Cu) & 1u);
        dump("setup table", r32(0x089D8508u), 0x2A80u);
        dump("party table", r32(0x089D7F38u), 56284u);
        if (g_ownstart_armed) { g_ownstart_armed = false; std::fprintf(stderr, "[OWNSTART] test start reached retail's mode-5 start: disarmed\n"); }
        if (const char* dir = ENV_HOT("PSPRECOMP_OWNSTART_DUMP")) {   // the two tables as files (spike 0.2a: an own start from them)
            const std::pair<const char*, std::pair<uint32_t, uint32_t>> t[2] = {{"setup.bin", {r32(0x089D8508u), 0x2A80u}}, {"party.bin", {r32(0x089D7F38u), 56284u}}};
            for (const auto& e : t) if (okp(e.second.first)) { const std::string p = std::string(dir) + "/" + e.first, tmp = p + ".tmp" + std::to_string(r32(0x089D8364u) ? r32(r32(0x089D8364u) + 0x1644u) : 0u); if (FILE* f = std::fopen(tmp.c_str(), "wb")) { std::fwrite(rdram + psp_off(e.second.first), 1, e.second.second, f); std::fclose(f); std::rename(tmp.c_str(), p.c_str());   /* (every copy of a test writes the same tables: whole files only) */ std::fprintf(stderr, "[OWNSTART] wrote %s\n", p.c_str()); } }
        }
        o(rdram, ctx);
    });
    psp_dispatch_register(SETUP_TICK, setup_tick_hook);
    if (!ENV_HOT("PSPRECOMP_TAGTEAM_OWNPICK_OLD")) {   // #232 spike 0.1 (phase 1: default): retail's group row arbiter FUN_08A9C984 (every Player Select tick; it sets P + 0x81B4 bit 0x200 from the session) does not run in my local trip
        static FuncPtr o = ovl_menu_lookup(0x08A9C984u);
        if (o) psp_dispatch_register(0x08A9C984u, [](uint8_t* rdram, recomp_context* ctx) { if (g_ownpick_mask) { static int n = 0; if (n++ < 2) std::fprintf(stderr, "[OWNPICK] group row arbiter FUN_08A9C984 skipped (local trip)\n"); return; } o(rdram, ctx); });
    }
    // #232 spike 0.2a (ownstart_test): while an own start is armed, retail's Communications Enter path is answered here (sync waits ready, no sends, no row blocks)
    if (ENV_HOT("PSPRECOMP_TEST_OWNSTART_TABLES")) {
#define OWNSTART_READY(A) if (ovl_menu_lookup(A)) psp_dispatch_register(A, [](uint8_t* rdram, recomp_context* ctx) { static FuncPtr o = ovl_menu_lookup(A); if (g_ownstart_armed) { static int n = 0; if (n++ < 3) std::fprintf(stderr, "[OWNSTART] %08X (members' sync wait): ready\n", A); ctx->r[2] = 1; return; } o(rdram, ctx); });
#define OWNSTART_SKIP(A, W) if (ovl_menu_lookup(A)) psp_dispatch_register(A, [](uint8_t* rdram, recomp_context* ctx) { static FuncPtr o = ovl_menu_lookup(A); if (g_ownstart_armed) { std::fprintf(stderr, "[OWNSTART] %08X (%s) skipped (a1 %d)\n", A, W, static_cast<int>(ctx->r[5])); ctx->r[2] = 0; return; } o(rdram, ctx); });
        OWNSTART_READY(0x08AB5F38u) OWNSTART_READY(0x08AB5F70u) OWNSTART_READY(0x08AB5F14u)
        OWNSTART_SKIP(0x08AB5790u, "session send") OWNSTART_SKIP(0x08AB78E8u, "row blocks")
#undef OWNSTART_READY
#undef OWNSTART_SKIP
    }
    // The online host's battle format dialog (Tournament / Round-Robin 3 / 5 Rounds) is answered by its own confirm at
    // its first frame with Tournament, the only format the tag tally supports.
    if (!ENV_HOT("PSPRECOMP_TAGTEAM_FMTDLG_OLD") && (g_orig_fmt = ovl_menu_lookup(FMT_DLG))) psp_dispatch_register(FMT_DLG, fmt_dlg_hook);
    // Proper PvE (docs/tag-team.md): Party Select accepts an empty CPU party; Enter Battle's table step builds the CPU party's blocks on its owner's machine
    g_orig_ready = ovl_menu_lookup(READY_TEST); g_orig_enter = ovl_menu_lookup(ENTER_STEP);
    if (ovl_menu_lookup(0x08A7D500u)) psp_dispatch_register(0x08A7D500u, ps_screen_hook);
    // The online Free-for-all seats humans 0 and 2 (and 1 and 3) on one retail party column, where retail forbids
    // duplicate characters. So the Player Select is created with the five greyed-out words of 0x09B6F2B4 empty
    // (restored at once), and the host handler FUN_08A7161C skips the uniqueness test.
    //
    // The claim check, broadcast FUN_08A71F78 and refusal FUN_08A71E44 for a row not the sender's still apply.
    if (!ENV_HOT("PSPRECOMP_TAGTEAM_FFAGRP_OLD")) {
        if (ovl_menu_lookup(0x08AA0D48u)) psp_dispatch_register(0x08AA0D48u, [](uint8_t* rdram, recomp_context* ctx) {
            static FuncPtr o = ovl_menu_lookup(0x08AA0D48u);
            if (g_ownpick_mask && r32(OVL_BASE) == 2 && ffao_active()) {   // #232 spike 0.1, the local panel: FFA greys out every fighter another player took and my own other pick
                const uint32_t save_a0 = static_cast<uint32_t>(ctx->r[4]);
                uint32_t sv[5]; for (int i = 0; i < 5; i++) { sv[i] = r32(0x09B6F2B4u + 4u * i); w32(0x09B6F2B4u + 4u * i, 0u); }   // (retail's group rows grey nothing: our list below does)
                o(rdram, ctx);
                for (int i = 0; i < 5; i++) w32(0x09B6F2B4u + 4u * i, sv[i]);
                const uint32_t app = save_a0, P = okp(app) ? r32(app + 0x154u) : 0u, panel = okp(P) ? r32(P + 0x92Cu) : 0u;
                const uint64_t taken = g_ffao_pick_x.load() >= 0 ? dissidia_tagteam_ffa_taken_slot(2 + g_ffao_pick_x.load()) : dissidia_tagteam_ffa_taken(g_ffao_pick_tag.load());
                std::string list;
                if (FuncPtr grey = ovl_menu_lookup(0x08A810A4u); grey && okp(panel)) {
                    const recomp_context sv = *ctx;
                    for (int c = 1; c < 64; c++) if ((taken >> c) & 1ull) { ctx->r[4] = static_cast<int32_t>(panel); ctx->r[5] = 1; ctx->r[6] = c; grey(rdram, ctx); *ctx = sv; list += " " + std::to_string(c); }
                }
                std::fprintf(stderr, "[OWNPICK] Player Select (%s) opened: greyed out (taken):%s\n", g_ffao_pick_x.load() >= 0 ? (g_ffao_pick_x.load() == 0 ? "3RD" : g_ffao_pick_x.load() == 1 ? "4TH" : "5TH") : g_ffao_pick_tag.load() ? "TAG-IN" : "MAIN", list.empty() ? " none" : list.c_str());
                return;
            }
            if (r32(OVL_BASE) == 2 && !onlineflow_old() && ffao_active()) {
                // The player's OWN other row stays greyed out (the main while picking the tag-in and vice versa); group
                // mates' rows do not.
                static const bool dup_old = ENV_HOT("PSPRECOMP_TAGTEAM_FFADUP_OLD") != nullptr;
                uint8_t own = 0; if (!dup_old) { LobbyRow lr[16]; const int h = dissidia_tagteam_lobby_roster(lr); for (int i = 0; i < h; i++) if (lr[i].local) own = lr[i].own_mask; }
                const int prow = g_ffao_pick_row;
                uint32_t sv[5]; for (int i = 0; i < 5; i++) { sv[i] = r32(0x09B6F2B4u + 4u * i); if (!((own >> i) & 1u) || i == prow) w32(0x09B6F2B4u + 4u * i, 0u); }
                if (!dup_old && (own & ~(prow >= 0 ? (1u << prow) : 0u) & 31u)) std::fprintf(stderr, "[FFADUP] Player Select on row %d: the player's own rows (mask %02X) stay greyed out\n", prow, own);
                o(rdram, ctx);
                for (int i = 0; i < 5; i++) w32(0x09B6F2B4u + 4u * i, sv[i]);
                static int n = 0; if (n++ < 6) std::fprintf(stderr, "[FFAGRP] Player Select created with no character of the party column greyed out (column %u %u %u %u %u)\n", sv[0], sv[1], sv[2], sv[3], sv[4]);
                return;
            }
            o(rdram, ctx);
        });
        if (ovl_menu_lookup(0x08A7161Cu)) psp_dispatch_register(0x08A7161Cu, [](uint8_t* rdram, recomp_context* ctx) {
            static FuncPtr o = ovl_menu_lookup(0x08A7161Cu);
            if (!onlineflow_old() && ffao_active()) {
                const uint32_t rec = static_cast<uint32_t>(ctx->r[6]);
                const int id = static_cast<int16_t>(r32(rec) & 0xFFFFu), side = static_cast<int16_t>(r32(rec) >> 16), slot = static_cast<int16_t>(r32(rec + 4u) & 0xFFFFu), ch = static_cast<int16_t>(r32(rec + 4u) >> 16);
                if (side >= 0 && side <= 1 && slot >= 0 && slot <= 4) {
                    const uint32_t e = 0x09B6E056u + 58u * static_cast<uint32_t>(side) + 6u * static_cast<uint32_t>(slot);
                    const recomp_context save = *ctx;
                    bool dup = false;   // the same member already has the character on another row of the side (see FFADUP above)
                    if (!ENV_HOT("PSPRECOMP_TAGTEAM_FFADUP_OLD")) for (int s2 = 0; s2 < 5; s2++) { if (s2 == slot) continue; const uint32_t e2 = 0x09B6E056u + 58u * static_cast<uint32_t>(side) + 6u * static_cast<uint32_t>(s2);
                        if (static_cast<int8_t>(g_ram[psp_off(e2)]) == id && static_cast<int8_t>(g_ram[psp_off((e2 + 1u))]) == ch) dup = true; }
                    if (dup) std::fprintf(stderr, "[FFADUP] host: member %d already has char %d on side %d: slot %d refused\n", id, ch, side, slot);
                    if (!dup && static_cast<int8_t>(g_ram[psp_off(e)]) == id) {
                        gw_b(g_ram, psp_off((e + 1u))) = static_cast<uint8_t>(ch);
                        if (FuncPtr f = ovl_menu_lookup(0x08A71F78u)) { ctx->r[4] = save.r[4]; ctx->r[5] = save.r[5]; ctx->r[6] = side; ctx->r[7] = slot; f(rdram, ctx); }
                        std::fprintf(stderr, "[FFAGRP] host: member %d takes char %d on side %d slot %d (no uniqueness test)\n", id, ch, side, slot);
                    } else {
                        w32(0x09B6EEF0u, 3u); w32(0x09B6EEF4u, 3u);
                        if (FuncPtr f = ovl_menu_lookup(0x08A71E44u)) { ctx->r[4] = save.r[4]; ctx->r[5] = save.r[5]; f(rdram, ctx); }
                    }
                    *ctx = save; return;
                }
            }
            o(rdram, ctx);
        });
    }
    // FFAROSTER: the client's row reserve + claim at Player Select's YES (FUN_08AB4A70(obj, row, char, flag); char -1 =
    // taken back) and its row value posts (types 7 / 8: FUN_08AB5008 / FUN_08AB5170) are not sent while the online
    // Free-for-all screen is up: the result is this player's own pick, sent in his beacon, and every machine writes the
    // columns itself (tagteam.cpp ffa_inject_layout).
    if (FuncPtr o0 = ovl_menu_lookup(0x08AB4A70u)) { (void)o0; psp_dispatch_register(0x08AB4A70u, [](uint8_t* rdram, recomp_context* ctx) {
        static FuncPtr o = ovl_menu_lookup(0x08AB4A70u);
        if (dissidia_tagteam_ffaroster_on() && ffao_active()) {
            const int row = static_cast<int16_t>(ctx->r[5] & 0xFFFF), ch = static_cast<int16_t>(ctx->r[6] & 0xFFFF);
            if (static const bool opl = !ENV_HOT("PSPRECOMP_TAGTEAM_OWNPICK_OLD"); opl) std::fprintf(stderr, "[OWNPICK] retail reserve / claim FUN_08AB4A70(row %d, char %d) called, ra %08X, app flags %08X\n", row, ch, static_cast<uint32_t>(ctx->r[31]), [] { const uint32_t a = r32(0x08AA3F44u), q = okp(a) ? r32(a + 0x154u) : 0u; return okp(q) ? r32(q + 0x81B4u) : 0u; }());
            if (g_ffao_picking.load() && row == g_ffao_pick_row) { g_ffao_dlg.store(false); if (const int xk = g_ffao_pick_x.exchange(-1); xk >= 0) dissidia_tagteam_ffa_pick_x(xk, ch); else dissidia_tagteam_ffa_pick(g_ffao_pick_tag.load(), ch); }
            else std::fprintf(stderr, "[FFAROSTER] row %d char %d: retail's reserve / claim not sent (not my open pick)\n", row, ch);
            return;
        }
        o(rdram, ctx);
    }); }
    // A pick reaches the host as reserve (type 5) + claim (type 6) but is answered as two row updates (type 0x17), the
    // first with char -1. Retail's row sync FUN_08AAFA0C would release such a half-answered row of this machine, so it
    // waits while one exists (up to 2 s).
    //
    // PSPRECOMP_TAGTEAM_TEST_ROWSYNC_NOW=1 (test aid): the sync's 30-frame wait ends as soon as a row is half answered.
    if (ovl_menu_lookup(0x08AAFA0Cu) && (!ENV_HOT("PSPRECOMP_TAGTEAM_ROWHOLD_OLD") || ENV_HOT("PSPRECOMP_TAGTEAM_TEST_ROWSYNC_NOW"))) psp_dispatch_register(0x08AAFA0Cu, [](uint8_t* rdram, recomp_context* ctx) {
        static FuncPtr o = ovl_menu_lookup(0x08AAFA0Cu);
        if (r32(OVL_BASE) != 2) { if (FuncPtr f = ovl_battle_lookup(0x08AAFA0Cu)) f(rdram, ctx); return; }
        static int64_t since = 0; int half = -1;
        const uint32_t pp = r32(0x08A6D7E0u), view = okp(pp) ? r32(pp) : 0u; const int me = okp(view) ? static_cast<int>(r32(view + 0x210u)) : -1;
        if (me >= 0 && me < 16) for (int k = 0; k < 10 && half < 0; k++) { const uint32_t e = 0x09B6E056u + 58u * static_cast<uint32_t>(k / 5) + 6u * static_cast<uint32_t>(k % 5); if (static_cast<int8_t>(g_ram[psp_off(e)]) == me && g_ram[psp_off(e + 1u)] == 0xFFu) half = k; }
        if (half < 0) { since = 0; o(rdram, ctx); return; }
        if (static const bool now_aid = ENV_HOT("PSPRECOMP_TAGTEAM_TEST_ROWSYNC_NOW") != nullptr; now_aid) if (const uint32_t sy = r32(static_cast<uint32_t>(ctx->r[4]) + 0x7CFCu); okp(sy)) {
            if (!since) std::fprintf(stderr, "[ROWHOLD] test: party %d row %d half answered: the row sync is due now\n", half / 5, half % 5);
            w32(sy + 0x7CDCu, 0u); w32(sy + 0x7CC0u, r32(sy + 0x7CC0u) | 0x400u); }
        if (static const bool old = ENV_HOT("PSPRECOMP_TAGTEAM_ROWHOLD_OLD") != nullptr; old) { since = 1; o(rdram, ctx); return; }
        const int64_t now = steady_ms(); if (!since) { since = now; std::fprintf(stderr, "[ROWHOLD] party %d row %d: the host's reserve of my pick is here, its claim not yet: the row sync waits\n", half / 5, half % 5); }
        if (now - since < 2000) { ctx->r[2] = 0; return; }
        static int n = 0; if (n++ < 4) std::fprintf(stderr, "[ROWHOLD] party %d row %d: no claim after 2 s: the row sync runs (the row goes back)\n", half / 5, half % 5);
        o(rdram, ctx);
    });
    // (and the row posts the host relays to every member inside type 0x16: ids 0x61 / 0x62 / 0x160 from FUN_08AB4B4C / FUN_08AB51F4 / FUN_08AB508C. roster2: everybody
    // picks on the same free row, so A's "row 4 = char 30" post closed C's open Player Select on row 4 as taken by another member.)
#define FFAROSTER_MUTE(A) if (ovl_menu_lookup(A)) psp_dispatch_register(A, [](uint8_t* rdram, recomp_context* ctx) { static FuncPtr o = ovl_menu_lookup(A); if (dissidia_tagteam_ffaroster_on() && ffao_active()) return; o(rdram, ctx); });
    FFAROSTER_MUTE(0x08AB5008u) FFAROSTER_MUTE(0x08AB5170u) FFAROSTER_MUTE(0x08AB4B4Cu) FFAROSTER_MUTE(0x08AB51F4u) FFAROSTER_MUTE(0x08AB508Cu)
#undef FFAROSTER_MUTE
    if (ovl_menu_lookup(0x08AB7644u)) psp_dispatch_register(0x08AB7644u, [](uint8_t* rdram, recomp_context* ctx) { static FuncPtr o = ovl_menu_lookup(0x08AB7644u); if (r32(OVL_BASE) != 2) { if (FuncPtr f = ovl_battle_lookup(0x08AB7644u)) f(rdram, ctx); return; } dissidia_own_status_reset(rdram); o(rdram, ctx); });
    {   // the screens' message post FUN_08A6FC24(owner, code, rec, size): member status goes on our channel (#232); PSPRECOMP_TTMENUS_POSTLOG=1 (debug) logs what retail still sends
        static FuncPtr o = ovl_menu_lookup(0x08A6FC24u);
        if (o) psp_dispatch_register(0x08A6FC24u, [](uint8_t* rdram, recomp_context* ctx) {
            if (r32(OVL_BASE) != 2) { if (FuncPtr f = ovl_battle_lookup(0x08A6FC24u)) f(rdram, ctx); return; }
            if (static_cast<uint32_t>(ctx->r[5]) == 0x12u && dissidia_own_status_post(rdram, static_cast<uint32_t>(ctx->r[4]), static_cast<uint32_t>(ctx->r[6]))) { ctx->r[2] = 1; return; }
            static const bool plog = ENV_HOT("PSPRECOMP_TTMENUS_POSTLOG") != nullptr; if (!plog) { o(rdram, ctx); return; }
            const uint32_t rec = static_cast<uint32_t>(ctx->r[6]); char b[96] = {};
            if (rec) std::snprintf(b, sizeof b, "%08X %08X %08X %08X", r32(rec), r32(rec + 4), r32(rec + 8), r32(rec + 12));
            std::fprintf(stderr, "[POST] owner %08X code %u rec %08X size %u [%s] ra %08X\n", static_cast<uint32_t>(ctx->r[4]), static_cast<uint32_t>(ctx->r[5]), rec, static_cast<uint32_t>(ctx->r[7]), b, static_cast<uint32_t>(ctx->r[31]));
            o(rdram, ctx);
        });
    }
    if (g_orig_ready) psp_dispatch_register(READY_TEST, ready_hook);
    if (g_orig_enter) psp_dispatch_register(ENTER_STEP, enter_hook);
    // single player Tournament screen: the round dialog of matchups 2.. (tag mode) and the CPU rows (docs/tag-team.md "Single player: CPU rows"), one tick hook
    if (!ENV_HOT("PSPRECOMP_TAGTEAM_FFA_PSOLD") && (g_orig_qb_frame = ovl_menu_lookup(QB_APP_FRAME))) { psp_dispatch_register(QB_APP_FRAME, qb_frame_hook); if ((g_orig_sel_tick = ovl_menu_lookup(QB_SEL_TICK))) psp_dispatch_register(QB_SEL_TICK, sel_tick_hook);
        if ((g_orig_net_poll = ovl_menu_lookup(QB_NET_POLL))) psp_dispatch_register(QB_NET_POLL, net_poll_hook);
}
    g_orig_sp_tick = ovl_menu_lookup(SP_TICK); g_orig_sp_dlg = ovl_menu_lookup(SP_DLG);
    if (g_orig_sp_tick) psp_dispatch_register(SP_TICK, sp_tick_hook);
    else std::fprintf(stderr, "[TTSP] Tournament screen hook not installed\n");
    // FUN_08AA9350 picks the preview texture: the stage of the cursor row's round block for rows 0-4, "?" (index + 35)
    // for the Enter Battle row (row 5). In tag mode that row is passed as the 5th round row for the call, then
    // restored, so it shows the lobby's stage.
    if (!ENV_HOT("PSPRECOMP_TAGTEAM_ENTERPREVIEW_OFF") && !ENV_HOT("PSPRECOMP_TAGTEAM_NOSPCPU") && ovl_menu_lookup(0x08AA9350u)) {
        g_orig_preview = ovl_menu_lookup(0x08AA9350u);
        psp_dispatch_register(0x08AA9350u, [](uint8_t* rdram, recomp_context* ctx) {
            if (r32(OVL_BASE) != 2) { if (FuncPtr f = ovl_battle_lookup(0x08AA9350u)) f(rdram, ctx); return; }
            const uint32_t M = r32(static_cast<uint32_t>(ctx->r[4]) + 31996u);
            const bool fake = dissidia_tagteam_sp_mode() && okp(M) && r32(M + 1444u) == 5u;
            if (fake) w32(M + 1444u, 4u);
            g_orig_preview(rdram, ctx);
            if (fake) w32(M + 1444u, 5u);
        });
    }
    if (g_orig_sp_dlg && !ENV_HOT("PSPRECOMP_TAGTEAM_SPDLG_OFF"))
        psp_dispatch_register(SP_DLG, [](uint8_t* rdram, recomp_context* ctx) { if (r32(OVL_BASE) != 2) { if (FuncPtr f = ovl_battle_lookup(SP_DLG)) f(rdram, ctx); return; } sp_dlg_hook(rdram, ctx); });
}
bool dissidia_test_fastboot_left() { return g_fb_step >= 3; }   // direct_battle.cpp: the PSPRECOMP_TEST_FAST_BOOT start has left the app for the battle
bool dissidia_test_fastboot_pushed() { return g_fb_pushed; }
bool dissidia_test_fastcomm() { return g_fb_comm; }   // direct_battle.cpp: the Communications list was launched (the pad is the harness's)   // direct_battle.cpp: the Quick Battle app has been pushed
bool dissidia_test_fastboot_on() { return fb_cfg().on; }
void dissidia_test_fastboot_again() { g_fb_step = 0; }   // the next Quick Battle (Party) app is taken to its fight as the first one is
bool dissidia_tagteam_ffao_picking() { return g_ffao_dlg.load() && g_ffao_picking.load() && steady_ms() - g_ffao_pick_ms.load() < 60000; }   // (roster4: g_ffao_picking alone stays set seconds after YES; the harness gave up and picked again)   // FFAROSTER (tagteam.cpp ffa_inject_layout): this machine's Player Select is open for an FFA pick
bool dissidia_tagteam_ffao_on() { return ffao_active(); }   // own_session.cpp (#232 phase 1): the online Free-for-all flow is running
