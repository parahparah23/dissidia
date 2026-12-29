// games/dissidia/runtime/tagteam_hud.h - the tag team battle's own HUD: a panel for each extra fighter and the reserve
// roster of each side, drawn into the engine's game overlay canvas (ge_draw_set_game_overlay).
#pragma once
#include <mutex>
#include <functional>
#include <cstdint>
#include <string>
#include <vector>

struct TagHudFighter {
    std::string name;       // short label (the character's code, e.g. "SQU")
    int side = 0;           // 0 = the human's team (left), 1 = the enemy team (right)
    int hp = 0, hp_max = 1;
    int brv = -1;           // bravery (-1: not shown)
    bool active = false;    // the one the pad drives (later: the tag swap), marked with an arrow
    std::string code;       // file code of the character ("gst120"): its face strip
    bool broken = false;        // in break status (from the break until the BRV is back at base): "BREAK" stays beside the BRV number
    float break_flash = -1.f;   // 0..1: a BREAK flash at this panel's BRV number (its fighter was just broken); < 0: none
    float ex = -1.f;            // EX gauge 0..1 (status +0x18 / 10000); < 0: not shown
    float assist = -1.f;        // assist gauge 0..1 (status +0x1C / 10000, two levels of 0.5); < 0: not shown
    bool ex_mode = false;       // in EX Mode (actor +0x5B2 bit 2)
    uint32_t id = 0;            // the actor this panel shows (HP hit indicator / trail key)
    bool lethal = false;        // BRV >= the HP of this fighter's own target: the BRV number glows purple (retail's lethal-BRV look)
    int stone = -1;             // the member's summonstone id (-1: none); drawn as the retail summon orb
    bool stone_auto = false;    // an AUTO stone (label "A") rather than a manual one ("R+O")
    bool stone_used = false;    // its use is spent (the orb is greyed)
    bool has_assist = true;     // the fighter has an assist (actor +0x1108); without one retail never fills the gauge: drawn dim
    float tag_cd = -1.f;        // Teams mode: his team's tag-in cooldown left, 1..0 of the whole (< 0: none running); a ring beside the panel
    int tag_cd_s = 0;           // in whole seconds
    int num = 0, tgt_num = 0;   // his number on the stage, that of the fighter he is locked on to (0: not shown)
    uint16_t icon = 0, tgt_icon = 0;   // online: the friend card icons of the players who drive them (0: the number)
    int tgt_side = 1;           // that fighter's side (0 = yours: a blue badge)
};
// The tag-in menu's strip (Teams mode), drawn while this machine's player holds SELECT: the bench in pick order
// (Triangle, Circle, Cross, Square), the chosen place lit, and a reason line when a tag is not allowed now. View only.
struct TagHudMenu {
    bool on = false;
    int sel = -1;                     // the chosen bench place (0..3), -1 = none yet
    std::vector<std::string> names;   // bench entries: name
    std::vector<std::string> codes;   // per entry: the character's file code (its face icon)
    std::vector<std::string> players; // per entry: whose he is ("YOU", the player's nickname, "CPU")
    std::vector<std::string> notes;   // per entry: extra word
    std::vector<int> hp, hp_max, brv; // per entry: bench HP / max HP / BRV (hp < 0: never played, comes in fresh)
    std::vector<std::string> blocked; // per entry: why this one cannot come in now ("" = he can)
    std::string block;                // why no tag at all is allowed now ("" = allowed)
    // The lock-on enemy list (lockhold.cpp) uses the same window: a card per standing enemy.
    std::vector<int> ids;             // per entry: its place among the battle's fighters (a tapped card sends it)
    std::vector<bool> aims;           // per entry: he has you as his target (orange)
    std::string title;                // "LOCK ON", or with a player number in split screen
};
// Who a card is about: a fighter's file code (his half-body picture, chara_art.h), name, badge and, online, the player's nickname.
struct TagHudWho {
    std::string code, name, player;
    int num = 0; uint16_t icon = 0;
    bool ally = false;                // on the player's side (blue)
};
// A summon is playing: whose it is and whom it is used on (himself: owner and target are one). left: the summon's picture stands in the left half. Call every step
// while it plays; the cards go when the calls stop. The other parts of the overlay are hidden meanwhile. View only.
void tagteam_hud_summon(const TagHudWho& target, const TagHudWho& owner, bool self, bool left);
// A knock-out: the band above the fight HUD with the fallen fighter and the one who beat him (no code and no name: nobody did). View only.
void tagteam_hud_ko(const TagHudWho& fallen, const TagHudWho& by);
struct TagHudReserve {
    std::vector<std::string> names;   // waiting fighters, in the order they come in; names[0] is next
    std::vector<std::string> codes;   // their file codes (face strips), same order
    int side = 0;
    float countdown = -1.f;           // seconds until this side's next member is called in (< 0: nobody is waiting)
    int team = -1;                    // Teams mode: the team (A.. = 0..): the row's colour and its cooldown ring's key
    float cd = -1.f; int cd_s = 0;    // Teams mode: the team's tag-in cooldown left (1..0, < 0 none) and seconds
    std::string label = "RESERVE";    // the strip's word (Teams mode: "IF KO'D", the order who comes in when this machine's fighter falls)
    int num = 0; uint16_t icon = 0;   // the row of one player (free-for-all): his badge as on the panels and the map stands there and not the word (num 0: the word)
};

// An HP bar over a fighter's head (Settings > Debug > Overhead HP Bars): the enemies of the fighter this machine controls. The position is
// read from the actor (+0x80, the feet) every frame, so the bar follows the fighter between HUD ticks.
struct TagHudOverhead {
    uint32_t actor = 0;
    int hp = 0, hp_max = 1;
    int brv = -1;           // bravery (-1: not shown)
    bool target = false;    // the lock target: brighter, wider, with its bravery
    bool ally = false;      // on the player's side: blue
    std::string name;       // short label (mini panel styles)
    std::string code;       // file code of the character: its face strip (style 3)
    int num = 0;            // the player's number in the badge (style 1)
    uint16_t icon = 0;   // the player's friend card icon (user_iconNNN), drawn in the badge; 0 = none / a CPU: the number
    std::string who;        // under the bar: the player's nickname, a CPU's character (style 1)
};
// The bars for the next frames (once per HUD tick); an empty list removes them. style: 0 = off; 1 = a thin HP bar (the
// target's with its Bravery); 2 = a mini status panel; 3 = the PPSSPP plugin's HUD (half-size panels with faces over
// enemies, ally and other enemy at the bottom). With 1, 2 or 3 the side panels are not drawn.
void tagteam_hud_overhead(const std::vector<TagHudOverhead>& bars, int style = 1, bool hide_panels = false);
// Lock-on indicator (view only): enemies targeting the local player's fighter. `me` = the player's actor, `by` = the
// locked-on enemies, `fresh` = those that just locked on (flash + cue). Call every HUD tick; an empty `by` (or me == 0)
// removes the markers. oh_style = overhead bar style (0..3), to place the eye above the bar.
// links: who is locked on to whom, everybody on the stage; attack = he is in an attack now (the line is red, as in Dissidia NT). map: the fighters on the mini map
// (empty: no map), side 0 = you and your side.
struct TagHudLink { uint32_t from = 0, to = 0; bool attack = false; };
struct TagHudMapDot { uint32_t actor = 0; int num = 0, side = 1; uint16_t icon = 0; };
struct TagHudLockInd { uint32_t me = 0, target = 0; std::vector<uint32_t> by, fresh; int oh_style = 0; bool lines = false; std::vector<TagHudLink> links; std::vector<TagHudMapDot> map; };
void tagteam_hud_lockind(const TagHudLockInd& li);
// Height of a fighter's top (head / horns, metres above its feet, margin included), from tagteam.cpp; every marker drawn above a fighter is anchored with it.
void tagteam_hud_set_top_fn(float (*fn)(uint32_t actor));
// true until the fight has started (battle-start banters / retail intro): the side panels are not drawn.
void tagteam_hud_set_intro(bool intro_running);
// Guest memory, for the bars' positions (tagteam.cpp, every frame before tagteam_layer_frame).
void tagteam_hud_set_ram(const uint8_t* rdram);

// Draws the overlay for these fighters and reserves and hands it to the engine; draws nothing (and clears an earlier overlay)
// when both lists are empty.
void tagteam_hud_draw(const std::vector<TagHudFighter>& fighters, const std::vector<TagHudReserve>& reserves);

// A line of text centred near the top of the screen ("NAME JOINS THE BATTLE"); empty string removes it. Shown with the next draw.
void tagteam_hud_set_banner(const std::string& text);
void tagteam_hud_netcode(int mode, int ping_ms, int delay);   // the netcode badge at the top: 0 off, 1 lock step, 2 rollback; ping (-1: unknown), input delay frames
void tagteam_hud_spectate(const std::string& text);   // "Spectating NAME - L: next" label (empty = off)

// Once per frame (tagteam.cpp's frame end): draws the HUD and the effects (tagteam_fx.cpp) on the game layer; in_battle = false clears it.
void tagteam_layer_frame(bool in_battle);
/// VR: what belongs to a fighter (overhead bars, the eye, the arrow, floating hits, the entrance's light) as marks in the world. View only.
namespace psp_vr { struct WorldMark; }
struct GeInterpTag;
void tagteam_vr_marks(std::vector<psp_vr::WorldMark>& out, const GeInterpTag& tag);   // tag: of the display list that is being built
void tagteam_fx_marks(std::vector<psp_vr::WorldMark>& out);   // tagteam_fx.cpp: the entrance alone
/// VR: which parts of the layer have something in them, a bit for each of vr_hud.cpp's pieces; 0: the layer is an ordinary flat picture.
void tagteam_vr_pieces(unsigned drawn);
// Same, but the raster runs on a worker thread (the game thread only posts the request; the HUD shows one frame late). PSPRECOMP_TAGTEAM_HUDTHREAD_OFF=1: draws in the call.
void tagteam_layer_frame_async(bool in_battle);
// A small overlay layer drawn off the game thread too (Training): `job` rasters and publishes it; slot 0..1, the newest job of a slot wins. HUDTHREAD_OFF=1: run in the call.
void dissidia_layer_job_post(int slot, std::function<void()> job);
std::recursive_mutex& tagteam_hud_mutex();   // guards every piece of HUD / fx state (the setters take it; the raster holds it while it draws)

// A short self-clearing message at the top of the screen ("NAME IS DOWN", job powers): kind 0 = a fall, 1 = job power,
// 2 = advanced job. Shown for `secs` seconds of wall clock, newest last; tagteam_hud_clear() removes them all.
void tagteam_hud_notice(const std::string& text, int kind, float secs = 4.0f);
void tagteam_hud_tagmenu(const TagHudMenu& m);   // the tag-in menu's strip (on = false: hidden)
void tagteam_hud_locklists(const std::vector<TagHudMenu>& lists);   // the lock-on enemy lists of this machine's players (empty: none)
/// What became of this machine's tag-in request: 0 it waits (another entrance runs), 1 it went through (text: who comes
/// in), 2 refused (text: why), 3 you were chosen (a waiting player of this machine tags in; text: the one he replaces).
/// View only.
void tagteam_hud_tagmenu_result(int kind, const std::string& text);
/// Teams mode: the tag-in cooldown of the teams of the two big (retail) panels' fighters, as TagHudFighter::tag_cd (< 0: none). View only.
void tagteam_hud_team_cd(float left, int left_s, float right, int right_s);
void tagteam_hud_clear();

// HP damage indicator (presentation only): one call per HP hit on any fighter. side = the victim's / attacker's HUD side (0 = the human's team, left).
// pos = the victim's world position (for the optional floating number, PSPRECOMP_TAGTEAM_HPDMG=2), may be null.
struct TagHudHit { uint32_t victim = 0, attacker = 0; int vside = 0, aside = 0, dmg = 0, hp_before = 0, hp_after = 0, hp_max = 1; bool ko = false; std::string vname, aname; float pos[3] = {0, 0, 0}; bool have_pos = false; };
void tagteam_hud_hp_hit(const TagHudHit& h);
// Which actor each big (retail) panel shows, by HUD side (0 = left); 0 = unknown. Called every tick with the fighters.
void tagteam_hud_big_panels(uint32_t left_actor, uint32_t right_actor);
bool tagteam_fx_project(const float p[3], float& sx, float& sy);   // tagteam_fx.cpp

// View smoothing: called once per frame, at its end, before tagteam_hud_pos / tagteam_layer_frame. on = the pictures shown are blended between
// 30 Hz game frames, gen = the number of the frame that just ran (dissidia_frame_gen), slow_rate = the battle's slow-motion rate (1 = normal;
// the HUD's pulse clock follows it). Takes down where the fighters the HUD follows are in this frame.
void tagteam_hud_view(bool on, uint32_t gen, float slow_rate);
// A point `up` metres over a fighter's feet as a mark of the layer (menu_layer.h): in the frame tagteam_hud_view() was called for and in the one before.
// false: not known (a fighter it does not follow, one parked away from the stage).
struct GeLayerMark;
bool tagteam_hud_mark(uint32_t actor, float up, GeLayerMark& m);
void tagteam_hud_track(uint32_t actor);   // follow this one too in this frame (after tagteam_hud_view, game thread)
bool tagteam_hud_jumped(const float* before, const float* was, const float* now);   // a teleport between two game frames, not a flight (before: a frame earlier, may be null)
// A fighter's feet (actor + 0x80) as the renderer's interpolated scene has them (the position to project with ge_draw_last_view_proj); false = no actor / memory.
bool tagteam_hud_pos(uint32_t actor, float p[3]);
// The actor the retail lock-on ring is on (0 = none): its position goes to the renderer so the ring is moved with the interpolated scene (call after tagteam_hud_view).
void tagteam_hud_follow_target(uint32_t actor, bool has_target = true);   // actor 0 with has_target: a target whose position cannot be used (an EX core still at the origin): the ring is left where the game puts it (no offset)
