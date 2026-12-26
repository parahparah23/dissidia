#pragma once
// Netplay helpers on top of the ad-hoc emulation (issue #66, first steps): an input-delay setting and a desync check.
//
// Game-agnostic. The game module applies the input delay to its own lock-step protocol and hands this module each logic
// frame's battle state. This module sends it to the other players over the ad-hoc transport (a reserved PDP port, so
// the relay works too), compares frame by frame and reports the first differing frame and field ([NETSYNC] DESYNC) plus
// periodic summaries.
//
// Environment / settings:
//   PSPRECOMP_NET_DELAY=auto|1..8    the network input delay in frames (default auto: chosen at every battle start from
//                                    the measured ping, see psp_netplay_delay_for; settings.ini net_input_delay, 0 = auto;
//                                    Settings > Network > Network Delay). Old name: PSPRECOMP_NET_INPUT_DELAY.
//   PSPRECOMP_NET_SYNCCHECK=0|1      the desync check (default 1)
//   PSPRECOMP_NETSYNC_EVERY=<n>      it compares every n-th logic frame (default 10, 1 to 30). Use 1 on every player to
//                                    date a split exactly.
//   PSPRECOMP_NET_TRACE=1            log every PTP / PDP message with the frame number ([NETTRACE]); the game module adds
//                                    its lock-step state per update ([NETLS])
#include <cstddef>
#include <cstdint>
#include <string>

/// The game module calls this once per frame end. `battle`: a battle is running, an online one from its first frame to its last
/// without a gap (a cut-in or the pause menu is no new battle).
void psp_netplay_frame_end(bool battle);
bool psp_netplay_in_battle();   // the flag of the last frame end
/// Frame ends seen so far.
uint64_t psp_netplay_frame();

/// The input delay of online battles in effect, in frames (1..8), used by the pad link and the tag team's lock-step.
/// Env PSPRECOMP_NET_DELAY (old name PSPRECOMP_NET_INPUT_DELAY); Settings > Network > Network Delay: Auto (default) or
/// fixed. Auto uses psp_netplay_pick_delay(), and PSP_NETPLAY_DEFAULT_DELAY before the first battle or when the ping is
/// unknown.
int psp_netplay_input_delay();
/// The setting itself: PSP_NETPLAY_AUTO_DELAY (0) or 1..8.
int psp_netplay_delay_setting();
void psp_netplay_set_input_delay(int frames);   // 0 = Auto
constexpr int PSP_NETPLAY_AUTO_DELAY = 0, PSP_NETPLAY_MIN_DELAY = 1, PSP_NETPLAY_DEFAULT_DELAY = 2, PSP_NETPLAY_MAX_DELAY = 8;
/// A battle starts: with Auto, choose the delay from the ping to the slowest of the `n` players this copy fights with
/// (0: of the whole group). Returns the delay in effect. Each copy chooses its own (a pad is labelled with its frame,
/// so they need not agree); it stays for the whole battle.
int psp_netplay_pick_delay(const uint8_t (*macs)[6] = nullptr, int n = 0);
/// The game module's 1-on-1 link runs rollback netcode (no input delay at all): the Network Delay setting then only applies to the
/// battles that still lock-step (team battles), and the settings / ping tips must not promise a delay for 1-on-1 fights.
void psp_netplay_set_rollback(bool on);
bool psp_netplay_rollback();
/// The delay Auto picks for a round trip and jitter (ms): the fewest frames whose budget (66.7 ms per frame: two delays
/// at 30 Hz) covers round trip + 4 x jitter + 12 ms handling, plus one frame for a lost packet when the round trip is
/// over 20 ms (not a LAN).
///
/// It is the delay a battle starts with; the tag team lock-step then follows the link (tagteam_net.cpp), plain battles
/// keep it.
int psp_netplay_delay_for(int rtt_ms, int jitter_ms);

/// Desync check on / off (on by default; PSPRECOMP_NET_SYNCCHECK=0 or the Debug page turn it off).
bool psp_netplay_sync_check();
void psp_netplay_set_rb_owns_repair(bool on);   // tag rollback battle: the rollback engine repairs; no 'still out of sync' toast before 30 s, no automatic upload
void psp_netplay_set_sync_check(bool on);
/// The game module submits only frames whose number is a multiple of this. Players with different values compare the
/// frames both have (a build without it sends every frame).
int psp_netplay_check_every();
/// Names of the values psp_netplay_submit_state sends, in order (static strings; used in the report only).
void psp_netplay_set_fields(const char* const* names, int count);
/// The state at the start of logic frame `frame` of the current lock-step battle (before that frame's update). Frames
/// must be numbered the same way on every player (the game's lock-step frame counter). A frame number lower than the
/// previous one starts a new battle (the old one's summary is logged).
void psp_netplay_submit_state(uint32_t frame, const uint32_t* values, int count);

/// The first frame of the current battle whose values differed from another player's (0xFFFFFFFF = none yet).
uint32_t psp_netplay_first_mismatch();

/// A mismatch the desync check found against one player, queued by every differing comparison. The game module polls
/// them on its own thread for the diagnostics exchange and the host's patch (netplay.cpp "resync"). `fields` = indices
/// into the names given to psp_netplay_set_fields.
struct PspNetMismatch { uint32_t frame; uint8_t mac[6]; int count; uint16_t fields[96]; };
bool psp_netplay_take_mismatch(PspNetMismatch* out);

/// Called by the ad-hoc layer for a desync-check message from another player.
void psp_netplay_on_message(const uint8_t src_mac[6], const uint8_t* data, size_t n);

/// PSPRECOMP_NET_TRACE=1: every PTP / PDP send and receive with data, with the frame number and the first bytes.
bool psp_netplay_trace_on();
void psp_netplay_trace_ptp(const char* what, int sock, const uint8_t* data, uint32_t n);

// ---- Automatic desync report ----
// A match with a desync is remembered and, when it ends, its log is uploaded in the background as an "auto-desync"
// report (the start of the run log and the part of this match, no memory dump: about 0.1 MB), with a toast on arrival.
// At most one per match and 30 per hour; one retry after 2 minutes if the service is unreachable, never in a battle.
// Setting "Send Sync Problem Logs" (auto_desync, PSPRECOMP_AUTO_DESYNC=0 off; default on).
bool psp_netplay_auto_report();
void psp_netplay_set_auto_report(bool on);
/// The game module: names the match kind for the report ("1v1", "tag team").
void psp_netplay_set_mode_hook(std::string (*mode)());
bool psp_settings_report_contact();   // psp_settings.cpp: Debug > Report an issue > Include my names
