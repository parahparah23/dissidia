// psp_rank_notify.h - rank-change notifications while the game is NOT running (issue #179, PROTOCOL_V2.md D.6). A
// scheduled helper (desktop: `--rank-poll`; Android: a JobScheduler job) polls and notifies. The token (spectate.key)
// is never logged. The game keeps `rank_game_alive` fresh so the helper stays quiet.
#pragma once
#include <string>
int psp_rank_helper_main(int argc, char** argv);   // main(): argv[1] == "--rank-poll"
void psp_rank_alive_tick();                        // game: touch the alive file (30 s) and apply the saved setting once at start
/// Settings > Network > Spectator Site > "Notify me when the game is closed". Installs / removes the scheduled helper;
/// returns a status line ("" = fine). On Android the first enable also asks for the notification permission (Android
/// 13+).
std::string psp_rank_bg_set(bool on);
bool psp_rank_bg_on();            // the saved choice
std::string psp_rank_bg_status();
void psp_rank_bg_refresh();       // re-apply (after the notification mode changed: Off cancels the job)
