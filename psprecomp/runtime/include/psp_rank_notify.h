// psp_rank_notify.h - rank-change notifications while the game is NOT running (issue #179, PROTOCOL_V2.md D.6). The
// token is read from spectate.key, never logged, and only our server is contacted.
#pragma once
#include <string>
int psp_rank_helper_main(int argc, char** argv);   // main(): argv[1] == "--rank-poll"
void psp_rank_alive_tick();                        // game: touch the alive file (30 s) and apply the saved setting once at start
/// Settings > Network > Spectator Site > "Notify me when the game is closed". Installs / removes the scheduled helper;
/// returns a status line ("" = fine).
std::string psp_rank_bg_set(bool on);
bool psp_rank_bg_on();            // the saved choice
std::string psp_rank_bg_status();
void psp_rank_bg_refresh();       // re-apply (after the notification mode changed: Off cancels the job)
