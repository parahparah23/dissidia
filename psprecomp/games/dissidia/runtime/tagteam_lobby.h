// games/dissidia/runtime/tagteam_lobby.h - the room's players as the battle lobby screens draw them.
#pragma once
#include <cstdint>
struct LobbyRow {
    char name[32] = {};
    uint8_t regs[5] = {};       // the characters this player registered on the setup screen (his party rows)
    uint8_t n = 0, cpu_mask = 0, own_mask = 0;
    int8_t party = -1;          // 0 = Party A, 1 = Party B, -1 = not chosen yet
    bool host = false, local = false;
    bool ready = false;         // the online FFA players screen's Ready button (beacon byte 29)
    uint8_t job = 0, job_tag = 0;   // the jobs of his main / tag-in rows (beacon bytes 27 / 28)
    uint8_t team = 0xFF;            // his picked team (0xFF = not picked: seat % 2)
    uint16_t icon = 0;              // his friend card icon (user_iconNNN.gim), 0 = none
    uint8_t xp[3] = {};             // his picks 3-5 (0 = none)
    uint8_t xj[3] = {};             // (and their jobs)
    uint8_t pick_main = 0, pick_tag = 0;   // his FFAROSTER picks (beacon bytes 19-20; own: g_me): an overflow member has no retail row for them
    uint8_t mac[6] = {};
};
// (#232 phase 2, the Teams mode; tagteam.cpp)
bool dissidia_tagteam_lobby_teamplay(); void dissidia_tagteam_lobby_teamplay_set(bool on, int humans);
int dissidia_tagteam_cpu_row_team(int k); void dissidia_tagteam_cpu_row_team_step(int k, int dir);
void dissidia_tagteam_set_my_team(int t); int dissidia_tagteam_my_team();
int dissidia_tagteam_lobby_preset(); void dissidia_tagteam_lobby_preset_set(int p); bool dissidia_tagteam_presets_old(); bool dissidia_tagteam_presets_full_old();   // Team 2 vs 2 / 3 vs 3 on the Teams mode
// tagteam.cpp: the room's players in the AGREED order (party, first own character, MAC: the order every machine's battle uses), up to 16; returns the count
int dissidia_tagteam_lobby_roster(LobbyRow out[16]);
void dissidia_tagteam_set_my_job(int job, int tag_job);
bool dissidia_tagteam_ffaroster_on();   // #231 FFAROSTER: online FFA picks are our own (tagteam.cpp ffaroster_on)
void dissidia_tagteam_ffa_pick(bool tag, int ch);
bool dissidia_tagteam_ffao_picking();   // FFAROSTER: this machine's Player Select is open for an FFA pick (tagteam_menu.cpp)   // FFAROSTER: this player's Player Select result for his main / tag-in (ch <= 0: taken back)   // this player's jobs (main row, tag-in row), sent in his beacon
void dissidia_tagteam_set_my_ready(bool on);
void dissidia_tagteam_ready_used(bool start);   // the battle starts: the members' READY of now counts for it alone; false: forget (a new room)
void dissidia_tagteam_set_cpu_jobs(const uint8_t j[4]);   // the host's random jobs of the CPU teams
void dissidia_tagteam_get_cpu_jobs(uint8_t out[4]);
// the host's CPU party (the party opposite a CPU-only side): its characters; returns the count (0 = none), `party` = which party it is (-1 none)
int dissidia_tagteam_lobby_cpu_party(uint8_t regs[5], int* party);
// the online Free-for-all's seats (tagteam_teams.h): which player of the roster (index into dissidia_tagteam_lobby_roster) sits on seat 0..3; -1 = a CPU / empty seat
void dissidia_tagteam_lobby_seats(int seat_player[4]);
uint8_t dissidia_tagteam_lobby_teams_get();
void dissidia_tagteam_lobby_teams_set(uint8_t packed);
int dissidia_tagteam_lobby_stagecap();              // tagteam.cpp: the Teams mode's ON STAGE: fighters at once (0 = every seat, up to 6; else 4 / 3)
int dissidia_tagteam_lobby_banter();                // tagteam.cpp: the host's BANTER INTRO (1 long, 0 short, -1 no lobby)
void dissidia_tagteam_lobby_banter_step();
void dissidia_tagteam_lobby_stagecap_step(int dir);  // the host steps it (Everyone -> 4 -> 3)
// FIGHTERS from 3 up: a TEAM total shared by the members (budget_on); team_budget: per team the fighters humans + CPU
// main reserve (hard) / all used, and each CPU row's count
bool dissidia_tagteam_budget_on(); void dissidia_tagteam_team_budget(int m, const int* hn, const int* ht, int nh, const int* ct, int nc, int hard_out[8], int used_out[8], int cpu_out[12], const uint8_t* cap = nullptr);
// The players' edits of the CPU rows, kept by the room host, per row k and slot q (0 main, 1 tag-in, 2-4 3rd..5th). ch:
// 0 = line-up's fighter, else that character; job: 0 = line-up's, 16 + j = job j; cap: 0 = as many as the budget
// leaves, 1-5 = at most that.
//
// Members ask the host (side channel 8), which applies and broadcasts the table; the battle reads the host's roster
// (tail 'C'). Only when every copy knows it (beacon byte 22 bit 2).
struct CpuEdits { uint8_t cap[12] = {}; uint8_t ch[12][5] = {}; uint8_t job[12][5] = {}; };
static_assert(sizeof(CpuEdits) == 132, "CpuEdits rides the side channel and the roster tail as 132 bytes");
CpuEdits& dissidia_tagteam_cpuedit();          // the menus' table (the host's own, a member's copy of the host's)
bool dissidia_tagteam_cpuedit_all();           // every other copy in the group knows the edits
bool dissidia_tagteam_cpuedit_on();            // the edits apply: all of the above (any FIGHTERS limit)
bool dissidia_tagteam_ffacpupick_old();        // opt-out: the edits need the FIGHTERS team budget (3 and up)
bool dissidia_tagteam_peer_cpuedit(const uint8_t mac[6]);   // that player's copy knows them
bool dissidia_tagteam_host_mac(uint8_t out[6]);             // the room host's MAC; false when there is none or this copy is the host
int dissidia_tagteam_lobby_fpp(); void dissidia_tagteam_lobby_fpp_step(int dir);   // FIGHTERS per player in the Teams mode (1-5, default 2)
int dissidia_tagteam_lobby_tagrule();               // tagteam.cpp: the host's tag-in rules (Teams mode): bit 0 KO only, bits 1-3 cooldown index, bit 4 free (no assist bar), bit 5 any time (not neutral only)
void dissidia_tagteam_lobby_tagrule_step(int which, int dir);   // the host steps one: 0 TAG-IN, 1 TAG COOLDOWN, 2 TAG COST, 3 TAG TIMING
int dissidia_tagteam_tagrule_cd_secs(int rule);     // the cooldown index's seconds (0 = off)
bool dissidia_tagteam_teamplay_seat_teams(int nseat, int* out, bool log);   // tagteam.cpp: the Teams mode's seats' teams (players by seat, then the CPU rows); false = not the Teams mode
