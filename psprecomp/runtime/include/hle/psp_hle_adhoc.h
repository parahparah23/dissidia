#pragma once
// PSP ad-hoc networking emulation (sceNetAdhoc*, sceNetAdhocctl*, sceNetAdhocMatching*).
//
// Transport: UDP. Instances find each other with broadcast beacons on the LAN (and on 127.0.0.1 for several instances
// on one machine), or by direct address through PSPRECOMP_ADHOC_PEERS for internet play (forward the UDP port or use a
// VPN).
//
// Environment:
//   PSPRECOMP_ADHOC=0            turn the ad-hoc emulation off (the old no-op stubs remain)
//   PSPRECOMP_ADHOC_MODE=lan|internet  how players find each other (default internet; lan when
//                                 PSPRECOMP_ADHOC_PEERS is set and no mode is given)
//   PSPRECOMP_ADHOC_SERVER=h[:p] the relay server for Internet mode (default party.schindlershadow.com:27500)
//   PSPRECOMP_ADHOC_ROOM=<name>  room on the server; players in one room see each other (default: the public room)
//   PSPRECOMP_ADHOC_PORT=<n>     first UDP port to try (default 27312; tries n..n+7)
//   PSPRECOMP_ADHOC_PEERS=a,b    LAN mode: extra peers to contact directly: host or host:port, comma separated
//   PSPRECOMP_ADHOC_NICK=<name>  nickname shown to other players (default: what the game module passes to psp_adhoc_set_nickname
//                                 (Dissidia: the save's player name), else "Player")
//   PSPRECOMP_ADHOC_MAC=aa:bb:.. override the virtual MAC (default: a random one per installation, kept in net_identity next to settings.ini)
//   PSPRECOMP_ADHOC_LOG=1        log every packet-level event
#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

struct recomp_context;

void psp_hle_register_adhoc();

bool psp_adhoc_ctl_held(const void* owner, int64_t since);   // both transports: an adhocctl event that must wait for the thread that called
void psp_adhoc_test_create_stall(char first);
/// Run queued guest callbacks (adhocctl handlers, matching callbacks) on the calling guest
/// thread. Safe to call often; does nothing when the queue is empty or a dispatch is running.
void psp_adhoc_pump(uint8_t* rdram, recomp_context* ctx);

/// The frame rate (30 or 60) this instance would like. 0 = unknown. Sent to other players.
void psp_adhoc_set_local_fps(int fps);
// Matchmaking by mod set: players with a different tag are not shown / joined ("" = none, the default).
void psp_adhoc_set_network_tag(const char* tag);
// A game module's own bytes in the beacons (at most 24): what it wants the other players in the group to know (a mode, a checksum).
constexpr int kAdhocGameDataMax = 64;   // the game module's beacon bytes (an older build keeps the first 48)
void psp_adhoc_set_game_data(const uint8_t* d, int n);
// The game bytes of the other players in this player's group: returns how many are in the group (0 = not in a group).
int psp_adhoc_group_game_data(uint8_t (*out)[kAdhocGameDataMax], int* lens, int max, uint8_t (*macs)[6] = nullptr);   // macs: each player's MAC, same order
std::string psp_adhoc_peer_nick(const uint8_t* mac);   // a group member's nickname by MAC ("" = unknown)

/// Room menus: this copy hosts a room; the rooms a searching copy lists (MACs, the game's list order); the beacon game bytes of any heard player.
bool psp_adhoc_matching_hosting();
bool psp_adhoc_matching_active();
bool psp_adhoc_matching_joined();
int psp_adhoc_matching_room_count();   // host: players in its room incl. itself and overflow members (0 = not hosting)   // a client is in a room (accepted, or an overflow member)
int psp_adhoc_matching_serial();   // matchings created so far: changes with every new room (0 in PPSSPP-compatible mode)
int psp_adhoc_matching_rooms(uint8_t (*macs)[6], int max);
int psp_adhoc_peer_game_data(const uint8_t mac[6], uint8_t out[kAdhocGameDataMax]);

/// The frame rate the whole connected group should run at: the lowest of every player's
/// preference, or 0 when not in a group with anyone else (no limit).
int psp_adhoc_group_fps_cap();
void psp_adhoc_test_cap_zero(bool on);   // test aid: the group cap reads 0 while on

/// True while this instance is in an ad-hoc group with at least one other player.
bool psp_adhoc_in_session();
bool psp_adhoc_retail_mode();   // PPSSPP-compatible (pro) mode with Extras off: game modules keep the game's own behaviour that retail peers rely on
/// The settings (settings.ini / environment) select PPSSPP-compatible mode with Extras off, known from the start of the program: gameplay mods stay off
/// (PSPRECOMP_RETAIL_MODS=1 keeps them, tests). Not the same as psp_adhoc_retail_mode(), which only becomes true at sceNetAdhocInit.
bool psp_adhoc_retail_configured();
/// The game module's veto for a retail session: returns a reason (shown on screen; sceNetAdhocInit then fails) when something that changes the simulation
/// is loaded (gameplay mods that were applied at start), or null. Asked at sceNetAdhocInit in retail mode only.
void psp_adhoc_set_retail_veto(const char* (*fn)());
bool psp_adhoc_connected();
/// Milliseconds since the game last sent or received PTP bytes (a very large number when it never has): a link that is busy is not stuck.
int64_t psp_adhoc_ptp_idle_ms();
/// Players in this instance's ad-hoc group, itself included; 0 when not in a group (the Discord party size).
int psp_adhoc_group_size();
/// The nicknames of the other players in this instance's group (UTF-8, as they sent them).
std::vector<std::string> psp_adhoc_group_nicks();
/// A string every member of the group gets the same (room + group name), "" when not in a group (the Discord party id).
std::string psp_adhoc_group_key();
/// The nickname other players see: a game module passes the player name of the save (UTF-8, cut to 31 bytes). Empty = "Player".
/// PSPRECOMP_ADHOC_NICK, when set, wins.
void psp_adhoc_set_nickname(const char* utf8);

/// Change the network setup at run time (the settings menu). `internet` selects relay-server mode; `server`/`room`
/// apply to it, `peers` (comma separated) to LAN mode. Takes effect within a few milliseconds; players found so far are
/// forgotten.
void psp_adhoc_configure(bool internet, const char* server, const char* room, const char* peers);

/// Side channel for a game module: datagrams to the reserved PDP port PSP_ADHOC_SIDE_PORT go to `handler` instead of
/// the game. It runs on the network thread: no guest memory, bytes are untrusted. Only the same ad-hoc group is heard.
/// Up to PSP_ADHOC_SIDE_MAX bytes; `mac` all 0xFF = everyone in the group.
constexpr uint16_t PSP_ADHOC_SIDE_PORT = 0xD1D1;
constexpr size_t PSP_ADHOC_SIDE_MAX = 16000;
void psp_adhoc_side_set_handler(void (*handler)(const uint8_t mac[6], const uint8_t* data, size_t len));
bool psp_adhoc_side_send(const uint8_t mac[6], const uint8_t* data, size_t len);
/// The MACs of the players in this instance's ad-hoc group (empty when not in one); `own` gets this instance's.
void psp_adhoc_group_peers(uint8_t (*out)[6], size_t max, size_t* count, uint8_t own[6]);
/// A game module's say on who may start a match with this player: matching packets from a player for whom
/// `allow` returns false are dropped (they never reach the game, so no match with them can start).
void psp_adhoc_set_match_filter(bool (*allow)(const uint8_t mac[6]));
// A game module's own room past the game's matching maxpeers: on a full room's host, allow(mac) decides whether a join
// is kept as an overflow member (no event to the game, the joiner's game keeps waiting); joined(host) runs on the
// joiner when its host does so. Both are called with the layer's lock held: they must not call into this layer. nullptr
// = off (retail: the join is refused).
void psp_adhoc_set_overflow_hooks(bool (*allow)(const uint8_t mac[6]), void (*joined)(const uint8_t host[6]));
// Joiner side, when the host promotes us at its start: the host mirrors one member's stream to us; rewrite(room, len, own, as) lets the game
// module adjust the room data so its game takes that member's place (called under the lock, like the hooks above).
void psp_adhoc_set_overflow_room_rewrite(void (*rewrite)(uint8_t* room, size_t len, const uint8_t own[6], const uint8_t as[6]));
int psp_adhoc_overflow_members(uint8_t (*macs)[6], int max);   // host: the overflow members' MACs, returns their count
bool psp_adhoc_overflow_host(uint8_t host[6]);                  // joiner: true (and the host's MAC) while it is an overflow member

/// Game-data beacon (PPSSPP-compatible mode only): `local` fills what this copy tells others about its game data (<=
/// 512 bytes, 0 = nothing yet), sent every 2 s as an extra datagram a PPSSPP peer drops; `on_peer` gets each arriving
/// beacon; `tick` runs before each send. All three run on the network thread, unlocked.
void psp_adhoc_set_modinfo(size_t (*local)(uint8_t* buf, size_t max), void (*on_peer)(const uint8_t mac[6], const uint8_t* data, size_t len), void (*tick)(void));

/// Called on a guest thread at the start of every psp_adhoc_pump (while the network is up), before the queued
/// callbacks run: where a game module may change guest memory in reaction to the network (side channel).
void psp_adhoc_set_pump_hook(void (*hook)(uint8_t* rdram));
void psp_adhoc_run_pump_hook(uint8_t* rdram);   // game thread, once per pump, in both network modes

/// A one-line description of the network state for the settings menu.
void psp_adhoc_status(char* out, size_t n);

/// One line on screen and in the log about the network (a lost player, the server not answering, high latency, ...), shown at most
/// once per `min_interval_s` for the same `key`. Also for game modules (their battle link).
void psp_net_notice(const char* key, int min_interval_s, const char* fmt, ...);
void psp_net_notice_set_y_fn(int (*fn)());   // where the notices go: ge_draw_toast's y_px, asked for each notice (none: 34)
/// A network notice is on screen right now (other messages should not replace it).
bool psp_net_notice_showing();
/// The round trip to the slowest player in our group, in ms (smoothed, measured once a second), or -1 when unknown (no group, or the
/// others run a build that does not answer pings).
int psp_adhoc_ping_ms();
int psp_adhoc_ping_loss_permille();   // lost pings of the worst path since the players joined, in 1/1000 (0: not known yet)
int psp_adhoc_ping_jitter_ms();   // jitter of that path (mean deviation of single round trips, ms); -1 with no ping
/// The same three values (the round trip is returned) for the slowest of these `n` players only: somebody who just
/// watches must not decide the delay of those who fight. n = 0, or no ping from any of them yet: the whole group.
int psp_adhoc_ping_stats(const uint8_t (*macs)[6], int n, int* jitter_ms, int* loss_permille);
// Side channel for a game module: datagrams to one player (or the broadcast MAC ff:..:ff) of the group on channel
// `chan`, on ports the game never uses. _recv pops the oldest message of that channel (-1 = none). Not reliable, not
// ordered.
void psp_adhoc_local_mac(uint8_t out[6]);
int psp_adhoc_group_macs(uint8_t (*out)[6], char (*nicks)[32], int max);   // the other members of this player's group (MAC, adhocctl nickname)
void psp_adhoc_side_send(const uint8_t mac[6], uint16_t chan, const uint8_t* d, int n);
int psp_adhoc_side_recv(uint16_t chan, uint8_t src[6], uint8_t* buf, int max);
/// Send a runtime message (not the game's) to every player in this instance's group: a PDP datagram on a reserved
/// port; the receivers hand it to psp_netplay_on_message. Does nothing when not in a group.
void psp_adhoc_send_aux(const uint8_t* data, size_t n);
