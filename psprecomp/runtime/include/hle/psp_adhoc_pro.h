#pragma once
// PPSSPP-compatible ad-hoc transport ("pro" mode, opt-in): the same HLE entry points as psp_hle_adhoc.cpp's DSAH/relay path, but
// speaking PPSSPP's protocol on the wire so a copy of this game can play with PPSSPP (and with other copies through a pro adhoc server):
//   * adhocctl: TCP to a pro adhoc server (default port 27312): login (MAC, nickname, product code), connect / disconnect group, scan,
//     ping every 2 s; the MAC <-> IP map comes from the server's notifications.
//   * PDP: a real UDP socket per PDP id bound to port + portOffset (default offset 10000); the payload goes out raw, no header, to the peer's
//     IP : port + offset (offset 0 toward public IPs when PSPRECOMP_PRO_ORIPORT=1, as PPSSPP's "use original port" does).
//   * PTP: real TCP connections on port + offset.
//   * Adhoc matching: PPSSPP's own packets inside PDP on the matching port (opcode byte, int32 length, optional data).
//
// Environment (all optional):
//   PSPRECOMP_ADHOC_MODE=pro        select this transport (Settings > Network > "PPSSPP compatible" sets the same)
//   PSPRECOMP_PRO_SERVER=host[:port] the pro adhoc server (default 127.0.0.1:27312)
//   PSPRECOMP_PRO_PORT_OFFSET=<n>    PPSSPP's port offset (default 10000); every player of one session must use the same
//   PSPRECOMP_PRO_BIND=<ip>          local address for the server connection and every PDP / PTP socket (two copies on one host: 127.0.0.2 and 127.0.0.3)
//   PSPRECOMP_PRO_ORIPORT=1          offset 0 toward public (non-private) IPs
//   PSPRECOMP_PRO_VISDELAY_MS=<n>    how long a new player stays out of sceNetAdhocctlGetPeerList (PPSSPP: 1230)
//   PSPRECOMP_PRO_CAPTURE=<file>     text capture of every PDP datagram and server packet (direction, addresses, hex) for wire comparisons
//   PSPRECOMP_ADHOC_NICK / _MAC      nickname / MAC as in the DSAH mode
#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

struct recomp_context;

namespace psp_adhoc_pro {

using Fn = void (*)(uint8_t*, recomp_context*);

// The "PPSSPP compatible" options of Settings > Network. Saved in settings.ini by psp_settings.cpp; the environment
// variables above override the saved values. Everything but `on` is read when a session starts (sceNetAdhocInit /
// sceNetAdhocctlInit).
struct Settings {
    bool on = false;
    std::string server = "127.0.0.1";   // host[:port]
    bool builtin = false;               // "Enable built-in PRO Adhoc server": this copy hosts the server (port 27312)
    int offset = 10000;                 // Port offset
    int min_timeout_ms = 0;             // Minimum timeout of blocking calls (0 = as the game asks)
    bool forced_first_connect = false;  // the first PtpConnect / PtpOpen waits for the connection even when non-blocking
    bool ori_port = false;              // "UPnP use original port": offset 0 toward public IPs (PSP compatibility)
    int channel = 0;                    // WLAN channel (0 = automatic, 1, 6, 11)
    bool ext = false;                   // "Extras": NETSYNC checks / pad link / mod packs ride along between two copies of this game (PSPRECOMP_PRO_EXT)
    std::string nick;                   // empty = the player name of the save
    std::string mac;                    // aa:bb:cc:dd:ee:ff, empty = random each launch
};
Settings settings();                    // the current values (saved values + environment)
void set_settings(const Settings&);     // Settings page
std::string random_mac();               // a fresh locally administered MAC string
bool builtin_server_running();
std::string builtin_server_status();

bool configured();            // the player asked for this transport (env or Settings)
bool active();                // this run's ad-hoc calls go to the pro transport (latched at sceNetAdhocInit)
void latch();                 // sceNetAdhocInit: take the configured mode for this session
void configure(bool on, const char* server);   // Settings > Network
Fn lookup(const char* hle_name);               // the pro handler for a registered name, or nullptr
void pump(uint8_t* rdram, recomp_context* ctx);   // queued guest callbacks (adhocctl handlers, matching events)
void set_nickname(const char* utf8);
void status(char* out, size_t n);

// the public accessors of psp_hle_adhoc.h, answered from the pro state
void local_mac(uint8_t out[6]);
bool connected();
bool in_session();
int group_size();
std::vector<std::string> group_nicks();
std::string group_key();
int group_macs(uint8_t (*out)[6], char (*nicks)[32], int max);
void group_peers(uint8_t (*out)[6], size_t max, size_t* count, uint8_t own[6]);
std::string peer_nick(const uint8_t* mac);

}  // namespace psp_adhoc_pro

// The DSAH side channels, answered in pro mode when the extras are on (psp_hle_adhoc.h: psp_adhoc_send_aux, psp_adhoc_side_*)
namespace psp_adhoc_pro {
bool ext_on();
void set_modinfo(size_t (*local)(uint8_t* buf, size_t max), void (*on_peer)(const uint8_t mac[6], const uint8_t* data, size_t len), void (*tick)(void));
bool retail_configured();     // the saved / env settings say PPSSPP-compatible + Extras off (valid before sceNetAdhocInit: the boot-time decision for gameplay mods)
void set_retail_veto(const char* (*fn)());
bool retail_mode();           // pro mode with Extras off, adhoc initialised: the other player may be PPSSPP (retail behaviour, no runtime changes to the game's inputs)
void ext_aux(const uint8_t* data, size_t n);
void ext_set_handler(void (*handler)(const uint8_t mac[6], const uint8_t* data, size_t len));
bool ext_handler_send(const uint8_t mac[6], const uint8_t* data, size_t len);
void ext_side_send(const uint8_t mac[6], uint16_t chan, const uint8_t* d, int n);
int ext_side_recv(uint16_t chan, uint8_t src[6], uint8_t* buf, int max);
}  // namespace psp_adhoc_pro
