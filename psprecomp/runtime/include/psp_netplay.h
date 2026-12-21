#pragma once
// Netplay helpers on top of the ad-hoc emulation (issue #66, first steps): an input-delay setting and a desync check.
//
// Game-agnostic.
//
// Environment / settings:
//   PSPRECOMP_NET_DELAY=auto|1..8    the network input delay in frames (default auto: chosen at every battle start from
//                                    the measured ping, see psp_netplay_delay_for; settings.ini net_input_delay, 0 = auto;
//                                    Settings > Network > Network Delay). Old name: PSPRECOMP_NET_INPUT_DELAY.
//   PSPRECOMP_NET_SYNCCHECK=0|1      the desync check (default 1)
//   PSPRECOMP_NET_TRACE=1            log every PTP / PDP message with the frame number ([NETTRACE]); the game module adds
//                                    its lock-step state per update ([NETLS])
#include <cstddef>
#include <cstdint>
#include <string>

/// The game module calls this once per frame end. `battle`: a battle is running.
void psp_netplay_frame_end(bool battle);
/// Frame ends seen so far.
uint64_t psp_netplay_frame();

/// THE input delay of online battles in effect, in frames (1..8): the game module's pad link and the tag team's
/// lock-step both use it.
int psp_netplay_input_delay();
/// The setting itself: PSP_NETPLAY_AUTO_DELAY (0) or 1..8.
int psp_netplay_delay_setting();
void psp_netplay_set_input_delay(int frames);   // 0 = Auto
constexpr int PSP_NETPLAY_AUTO_DELAY = 0, PSP_NETPLAY_MIN_DELAY = 1, PSP_NETPLAY_DEFAULT_DELAY = 2, PSP_NETPLAY_MAX_DELAY = 8;
/// A battle starts: with Auto, choose the delay from the ping to the slowest player of the group. Returns the delay in
/// effect.
int psp_netplay_pick_delay();
/// The game module's 1-on-1 link runs rollback netcode (no input delay at all): the Network Delay setting then only applies to the
/// battles that still lock-step (team battles), and the settings / ping tips must not promise a delay for 1-on-1 fights.
void psp_netplay_set_rollback(bool on);
bool psp_netplay_rollback();
/// The delay Auto chooses for a round trip and its jitter (ms): the smallest number of frames whose budget (two delays
/// = 66.7 ms per frame of delay at the battle's 30 Hz logic) covers the round trip + four times the jitter + 12 ms for
/// the two copies' own handling, and one frame more when the round trip is over 20 ms (not a LAN), which covers a lost
/// packet.
int psp_netplay_delay_for(int rtt_ms, int jitter_ms);

/// Desync check on / off (on by default; PSPRECOMP_NET_SYNCCHECK=0 or the Debug page turn it off).
bool psp_netplay_sync_check();
void psp_netplay_set_rb_owns_repair(bool on);   // tag rollback battle: the rollback engine repairs; no 'still out of sync' toast before 30 s, no automatic upload
void psp_netplay_set_sync_check(bool on);
/// Names of the values psp_netplay_submit_state sends, in order (static strings; used in the report only).
void psp_netplay_set_fields(const char* const* names, int count);
/// The state at the start of logic frame `frame` of the current lock-step battle (before that frame's update). Frames
/// must be numbered the same way on every player (the game's lock-step frame counter).
void psp_netplay_submit_state(uint32_t frame, const uint32_t* values, int count);

/// The first frame of the current battle whose values differed from another player's (0xFFFFFFFF = none yet).
uint32_t psp_netplay_first_mismatch();

/// A mismatch the desync check found against one player (queued by every comparison that differs; the game module polls
/// them on its own thread: desync diagnostics exchange and the host's patch, see games/dissidia netplay.cpp "resync").
struct PspNetMismatch { uint32_t frame; uint8_t mac[6]; int count; uint16_t fields[96]; };
bool psp_netplay_take_mismatch(PspNetMismatch* out);

/// Called by the ad-hoc layer for a desync-check message from another player.
void psp_netplay_on_message(const uint8_t src_mac[6], const uint8_t* data, size_t n);

/// PSPRECOMP_NET_TRACE=1: every PTP / PDP send and receive with data, with the frame number and the first bytes.
bool psp_netplay_trace_on();
void psp_netplay_trace_ptp(const char* what, int sock, const uint8_t* data, uint32_t n);

// ---- Automatic desync report ----
// A match that had a desync (the [NETSYNC] DESYNC lines) is remembered (first frame / field, fields, count, peers' MAC
// ids). At most one per match and 30 per hour; nothing when the service cannot be reached (one retry after 2 minutes).
bool psp_netplay_auto_report();
void psp_netplay_set_auto_report(bool on);
/// The game module: names the match kind for the report ("1v1", "tag team").
void psp_netplay_set_mode_hook(std::string (*mode)());
bool psp_settings_report_contact();   // psp_settings.cpp: Debug > Report an issue > Include my names
