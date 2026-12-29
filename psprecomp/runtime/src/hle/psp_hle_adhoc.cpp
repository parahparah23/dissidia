// PSP ad-hoc networking over UDP: sceNetAdhocctl*, sceNetAdhocMatching*, sceNetAdhoc (PDP/PTP).
// See include/hle/psp_hle_adhoc.h for the environment variables.
//
// Design
//  * One UDP socket and one network thread. Everything the network thread and the guest
//    threads share is guarded by g_mu.
//  * Peers are found by beacons (LAN broadcast, 127.0.0.1 for same-machine tests, and the
//    PSPRECOMP_ADHOC_PEERS list). A beacon carries the MAC, nickname, group name and the
//    frame rate the player wants.
//  * Guest callbacks (adhocctl handlers, matching callbacks) are queued and run on a guest
//    thread by psp_adhoc_pump(), which psp_kernel_check_callbacks() and the vblank wait call.
//  * PTP is a small reliable byte stream (go-back-N) over the same UDP socket.
#include "hle/psp_hle.h"
#include "psp_env_hot.h"
#include "hle/psp_hle_adhoc.h"
#include "hle/psp_adhoc_pro.h"
#include "psp_netplay.h"
#include "hle/psp_hle_kernel.h"
#include "psp_scheduler.h"
#include "psp_memory.h"
#include "recomp.h"

#include "psp_platform.h"
#include "psp_ge_draw.h"
#include "hle/psp_upnp.h"
#include "psp_quit.h"
#ifdef __ANDROID__
#include "psp_android.h"
#endif
#ifndef _WIN32
#include <ifaddrs.h>
#include <net/if.h>
#include <sys/un.h>
#endif

#include <algorithm>
#include <filesystem>
#include <array>
#include <atomic>
#include <cstdarg>
#include <chrono>
#include <condition_variable>
#include <cstddef>
#include <cstdio>
#include <cstdlib>
#include <cmath>
#include <cstring>
#include <deque>
#include <fstream>
#include <functional>
#include <iterator>
#include <map>
#include <set>
#include <mutex>
#include <random>
#include <string>
#include <thread>
#include <vector>

namespace {

// ---- error codes (PPSSPP/pspnet) ----
constexpr int32_t E_INVALID_SOCKET = (int32_t)0x80410701;
constexpr int32_t E_INVALID_ARG = (int32_t)0x80410711;
constexpr int32_t E_INVALID_PORT = (int32_t)0x80410703;
constexpr int32_t E_INVALID_DATALEN = (int32_t)0x80410705;
constexpr int32_t E_WOULD_BLOCK = (int32_t)0x80410709;
constexpr int32_t E_PORT_IN_USE = (int32_t)0x8041070B;
constexpr int32_t E_NOT_INIT = (int32_t)0x80410712;
constexpr int32_t E_TIMEOUT = (int32_t)0x80410715;
constexpr int32_t E_NO_ENTRY = (int32_t)0x80410716;
constexpr int32_t E_REFUSED = (int32_t)0x80410718;
constexpr int32_t E_NOT_CONNECTED = (int32_t)0x8041071B;
constexpr int32_t E_DISCONNECTED = (int32_t)0x80410719;

// ---- adhocctl events ----
constexpr int CTL_ERROR = 0, CTL_CONNECT = 1, CTL_DISCONNECT = 2, CTL_SCAN = 3;

// ---- matching events ----
constexpr int M_HELLO = 1, M_REQUEST = 2, M_LEAVE = 3, M_DENY = 4, M_CANCEL = 5, M_ACCEPT = 6,
              M_ESTABLISHED = 7, M_TIMEOUT = 8, M_BYE = 10, M_DATA = 11, M_DATA_ACK = 12, M_DATA_TIMEOUT = 13;
// ---- matching wire ops ----
constexpr uint8_t MO_HELLO = 1, MO_JOIN = 2, MO_ACCEPT = 3, MO_CANCEL = 4, MO_ESTAB = 5, MO_BYE = 6,
                  MO_DATA = 7, MO_DATA_ACK = 8, MO_PING = 9,
                  MO_OVERFLOW = 10;   // ours: the room is full, the request is kept as an overflow member (a game module's own room)

// ---- wire packet types ----
constexpr uint8_t T_BEACON = 1, T_PDP = 2, T_MATCH = 3, T_PTP = 4, T_RELAY = 5, T_FRAG = 6, T_PUNCH = 7;   // 7: direct path (never through the relay)
constexpr uint8_t RO_HELLO = 1, RO_CHALLENGE = 2, RO_OK = 3, RO_BYE = 4, RO_INTRO = 5, RO_PEER = 6;   // relay server ops (tools/adhoc_relay)
constexpr uint8_t P_SYN = 1, P_SYNACK = 2, P_DATA = 3, P_ACK = 4, P_FIN = 5, P_RST = 6;

using Mac = std::array<uint8_t, 6>;
constexpr size_t HDR = 13;  // magic(4) type(1) srcmac(6) bodylen(2)

int64_t now_us() {
    return std::chrono::duration_cast<std::chrono::microseconds>(
               std::chrono::steady_clock::now().time_since_epoch()).count();
}

bool g_log = false;
bool g_trace = false;   // PSPRECOMP_ADHOC_LOG=2: also every matching message sent / received per peer (op, size, verdict)
#define ALOG(...) do { if (g_log) { std::fprintf(stderr, "[ADHOC] " __VA_ARGS__); std::fputc('\n', stderr); } } while (0)
#define ANOTE(...) do { std::fprintf(stderr, "[ADHOC] " __VA_ARGS__); std::fputc('\n', stderr); } while (0)

std::string mac_str(const Mac& m) {
    char b[24];
    std::snprintf(b, sizeof b, "%02x:%02x:%02x:%02x:%02x:%02x", m[0], m[1], m[2], m[3], m[4], m[5]);
    return b;
}

inline uint8_t* gp(uint8_t* rdram, uint32_t a) { return rdram + psp_off(a); }
inline Mac read_mac(uint8_t* rdram, uint32_t a) { Mac m; std::memcpy(m.data(), gp(rdram, a), 6); return m; }
inline void w32(uint8_t* rdram, uint32_t a, uint32_t v) { std::memcpy(gp(rdram, a), &v, 4); psp_wmark_range(psp_off(a), 4); }
inline void w16(uint8_t* rdram, uint32_t a, uint16_t v) { std::memcpy(gp(rdram, a), &v, 2); psp_wmark_range(psp_off(a), 2); }
inline uint32_t r32(uint8_t* rdram, uint32_t a) { uint32_t v; std::memcpy(&v, gp(rdram, a), 4); return v; }
inline bool is_bcast(const Mac& m) { for (auto b : m) if (b != 0xff) return false; return true; }

// ---- state ----
struct Peer {
    sockaddr_in addr{};
    char nick[32] = {0};
    char group[8] = {0};
    bool in_group = false;
    uint8_t fps = 0;
    uint8_t game_data[kAdhocGameDataMax] = {0}; uint8_t game_len = 0;   // the game module's own bytes (psp_adhoc_set_game_data)
    int64_t last_seen = 0;
};

// Ping: a PDP datagram to a reserved port, once a second to every player in our group, answered at once (any build with
// this code; older builds never answer and simply show no ping).
constexpr uint16_t PING_PORT = 0xD1D2;
struct PingStat {
    double srtt_ms = -1;                    // smoothed round trip
    double var_ms = 0;                      // smoothed deviation of the round trip from srtt_ms (jitter; as TCP's RTTVAR)
    uint32_t asked = 0, answered = 0;       // pings sent to / answered by this player since it joined (psp_adhoc_ping_loss_permille)
    uint32_t seq = 0;
    std::map<uint32_t, int64_t> outstanding;   // seq -> sent at
    std::deque<bool> window;                // the last answers: true answered, false lost (2 s)
    bool ever = false;                      // this peer answered once (an older build never does)
    int high = 0;                           // seconds in a row over the latency limit
};

struct Ev {  // queued guest callback
    const void* owner = nullptr;  // adhocctl: the guest thread whose call queued it (null: the network thread)
    int64_t queued = 0;           // adhocctl: now_us() at that call
    int kind = 0;  // 0 adhocctl handler, 1 matching
    uint32_t func = 0, arg = 0;
    int a = 0, b = 0;  // ctl: flag,error ; matching: id,event
    Mac mac{};
    std::vector<uint8_t> data;
};

struct MPeer {
    enum S { HELLO, REQ_BY, REQ_OF, ACCEPTED, ESTAB, OVERFLOWED } s = HELLO;   // OVERFLOWED: host side, a join past maxpeers the game module took (the game never hears of it)
    std::vector<uint8_t> opt;
    int64_t last_seen = 0, last_event = 0, first_seen = 0;   // first_seen: the room list's order (psp_adhoc_matching_rooms)
    bool parent = false;
    // 9 Dec (matching reliability, TODO "room host stuck on Creating room"): the real PSP matching library retransmits its join / accept /
    // data messages (init_count tries, msg_delay apart); ours were one-shot, so one lost packet left both sides half-open for good.
    std::vector<uint8_t> joinopt, acc;   // our JOIN / ACCEPT payload, kept for the retransmits
    int64_t state_at = 0, tx_at = 0;     // when the pending state began / its message was last (re)sent
    int tries = 0;
    bool heard = false;                  // REQ_OF: the host answered something (its keep-alive), so the JOIN arrived
    std::deque<uint32_t> seen_ids;       // data ids already delivered (a retransmitted data message is only acked again)
    int64_t left_at = 0;                 // it left while data messages were under way: the game is told when they are through (leave_due)
};

struct OutData { Mac mac; uint32_t id = 0; std::vector<uint8_t> d; int64_t first = 0, next = 0; int tries = 0; };

struct Match {
    int id = 0, mode = 0, maxpeers = 0, port = 0, rxbuf = 0;
    uint32_t hello_us = 0, ping_us = 0, msg_us = 0;
    int init_count = 0;
    uint32_t cb = 0;
    bool started = false;
    std::vector<uint8_t> hello_opt;
    std::vector<uint8_t> last_acc, last_data;   // the game's latest accept payload / data message, replayed to overflow members when the room starts
    std::map<Mac, MPeer> peers;
    int64_t next_hello = 0, last_hello = 0, next_ping = 0;
    int64_t fast_until = 0;              // hellos go out at the quick pace until then
    std::map<Mac, std::pair<int, int64_t>> greet;   // players that just came into the group -> hellos still to send straight to them, when the next one
    uint32_t data_id = 1;
    std::vector<OutData> outq;           // data messages not acknowledged yet (retransmitted until acked, see periodic())
    int64_t data_at = 0;                 // when the last data message was sent or acknowledged
};

struct PdpMsg { Mac src; uint16_t sport; std::vector<uint8_t> data; };
struct Pdp { int id; Mac mac; uint16_t port; int bufsize; std::deque<PdpMsg> q; };

struct Ptp {
    enum S { LISTEN, SYN_SENT, ESTAB, CLOSED, REFUSED } s = CLOSED;
    int id = 0;
    Mac smac{}, dmac{};
    uint16_t sport = 0, dport = 0;
    int bufsize = 0;
    int64_t rexmt_us = 200000;
    int rexmt_cnt = 10;
    // stream
    std::deque<uint8_t> sendq;  // unacked + unsent bytes; sendq[0] has seq snd_una
    uint32_t snd_una = 0, snd_next = 0;
    int64_t last_progress = 0, last_syn = 0;
    int retries = 0;
    std::deque<uint8_t> rxq;
    uint32_t rcv_next = 0;
    std::map<uint32_t, std::vector<uint8_t>> ooo;   // segments that arrived ahead of rcv_next (kept until the gap before them fills)
    bool fin_rx = false;
    std::deque<int> accept_q;  // listener only
    int parent = 0;
    uint32_t cid = 0;  // connection id: carried in SYN, echoed in SYNACK
    bool abandoned = false;   // a non-blocking connect told the game "would block": the game opens a new socket to the same place (h_PtpOpen adopts this one)
    // A shadow connection is an overflow member's link to one of our listeners (a game module's own room). The game
    // never accepts it; it gets a copy of the stream our game sends to the listener's first member (the mirror source,
    // kept in hist so a late shadow gets it all), and what it sends is acknowledged and dropped.
    bool shadow = false;
    std::vector<uint8_t> hist;
};

std::mutex g_mu;
std::condition_variable_any* g_unused = nullptr;
bool g_enabled = true;
const char* g_off_reason = "Off (PSPRECOMP_ADHOC=0)";
bool g_mac_known = false;   // the MAC and the nickname are set (game thread)
bool g_net_ready = false;
std::atomic<bool> g_stop{false};
int g_sock = -1;
int g_base_port = 27312;
int g_span = 16;   // ports tried / probed: base..base+span-1 (several instances per machine)
uint16_t g_my_port = 0;
Mac g_mac{};
char g_nick[32] = {0};
std::string g_game_nick;   // psp_adhoc_set_nickname (the game's player name); PSPRECOMP_ADHOC_NICK wins over it
std::thread g_thread;
std::vector<sockaddr_in> g_extra_peers;
std::map<Mac, Peer> g_peers;

// ---- network mode: LAN (broadcast / loopback / listed peers) or Internet (relay server) ----
constexpr const char* DEFAULT_SERVER = "party.schindlershadow.com:27500";
std::once_flag g_cfg_once;
bool g_relay_mode = true;                 // Internet
std::string g_cfg_server = DEFAULT_SERVER, g_cfg_room, g_cfg_peers;
sockaddr_in g_relay_addr{};
bool g_relay_resolved = false, g_relay_resolve_failed = false, g_relay_ok = false;
uint64_t g_relay_cookie = 0;
int g_relay_players = 0;
int64_t g_relay_hello_next = 0, g_relay_ok_at = 0;
int64_t g_relay_resolve_next = 0, g_relay_resolve_wait = 0;   // the next name lookup, and how long after it the one after that
std::string g_dns_for;                    // the server a lookup thread works on, "" = none
int64_t g_relay_last_rx = 0;              // anything heard from the server
// Direct paths (Internet mode): the relay introduces two players (INTRO / PEER, relay version 2), both send T_PUNCH to
// the other's public and LAN address, and once one arrives packets go straight to its source. The relay stays the path
// for broadcasts and the fallback: a direct path silent for 3 s is dropped and retried later.
struct Direct {
    sockaddr_in pub{}, lan{}, active{};
    int state = 0;                     // 0 none, 1 punching, 2 up
    int64_t started = 0, last_rx = 0, next_punch = 0, asked = 0, up_at = 0;
    int64_t retry = 0;                 // state 0: when to ask the server again
    int asks = 0, fails = 0;           // INTROs without an answer; hole punches in a row that found no path
    bool tell = false;                 // introduced by the other side: the server has to learn our LAN address too
    uint32_t sweep = 0;                // punch round counter (port prediction)
    sockaddr_in prev{}; int64_t prev_until = 0;   // the address the path just moved away from: its packets still count for a moment
    std::string reason;                // why this player is reached through the relay (last failure), shown in the notification
};
std::map<Mac, Direct> g_direct;
int64_t g_intro_next = 0;              // the server handles one INTRO of a client every 250 ms and drops the others
struct ConnTold { int mode = 0; int64_t since = 0; };   // per player of the group: 0 nothing shown yet, 1 "connected directly" shown, 2 "via relay" shown
std::map<Mac, ConnTold> g_conn_told;
int g_relay_version = 0;
bool g_direct_off = false;             // PSPRECOMP_ADHOC_DIRECT=0
uint32_t g_lan_ip = 0;                 // this machine's address toward the relay (network order), for two players behind one router
void lan_ip_find();                    // fills g_lan_ip (below)
// A path can come up before our own INTRO is out (a fast LAN): the other side then never learnt our LAN address and stayed on the
// router's. It is sent all the same, and an address that comes after the path is up is taken. PSPRECOMP_ADHOC_LANTELL_OLD=1: neither.
bool lantell_old() { static const bool o = ENV_HOT("PSPRECOMP_ADHOC_LANTELL_OLD") != nullptr; return o; }
int64_t g_ctl_init_at = 0;                // when the game started using the network (adhocctl init)
std::map<Mac, PingStat> g_ping;
int64_t g_next_net_check = 0;
bool g_cfg_dirty = false;                 // set by psp_adhoc_configure; the network thread applies it
std::string g_relay_host_shown;
// Peers other players told us about (address -> give-up time). They are probed with beacons and, if
// they answer, become normal peers. This builds a full mesh from a single configured address.
std::map<uint64_t, int64_t> g_gossip;
constexpr int MAX_GOSSIP = 64;
uint64_t addr_key(const sockaddr_in& a) { return ((uint64_t)ntohl(a.sin_addr.s_addr) << 16) | ntohs(a.sin_port); }

bool g_adhoc_init = false, g_ctl_init = false, g_match_init = false;
constexpr int64_t PARK_US = 10000000;     // so long after the game ended sceNetAdhoc and sceNetAdhocctl the network thread leaves the server and sleeps
int64_t g_idle_since = 0;                 // when it ended them, 0 = in use
bool g_parked = false;
std::condition_variable g_wake;           // with g_mu
void in_use(bool& flag, bool on) {        // g_adhoc_init / g_ctl_init; caller holds g_mu
    flag = on;
    if (g_adhoc_init || g_ctl_init) { g_idle_since = 0; g_wake.notify_all(); }
    else if (!g_idle_since) g_idle_since = now_us();
}
bool g_connected = false;
char g_group[8] = {0};
int g_next_handler = 1;
std::map<int, std::pair<uint32_t, uint32_t>> g_handlers;  // id -> (func,arg)
int64_t g_scan_due = 0;
int g_local_fps = 0;
std::string g_net_tag;                 // the mod set this player runs ("" = vanilla); players with another tag never see each other (psp_adhoc_set_network_tag)
int64_t g_tag_mismatch_at = 0;         // last time a beacon of a player with another mod set was ignored
uint8_t g_game_data[kAdhocGameDataMax] = {0}; uint8_t g_game_len = 0;   // this player's game module bytes, sent in the beacons

std::deque<Ev> g_events;
std::map<int, Match> g_match;
int g_next_match = 1;
std::map<int, Pdp> g_pdp;
int g_next_pdp = 1;
std::map<int, Ptp> g_ptp;
int g_next_ptp = 1;
uint16_t g_next_eph = 0x4000;

uint32_t g_scratch = 0;  // guest scratch memory for callback arguments
constexpr uint32_t SCRATCH_SIZE = 0x8000;
std::atomic<bool> g_pumping{false};

// ---- test aid: PSPRECOMP_TEST_NETDROP (games/dissidia net_pause.cpp arms it): every packet, both directions, is dropped inside the window ----
std::atomic<int64_t> g_test_drop_from{0}, g_test_drop_until{0};
bool test_dropping() {
    const int64_t u = g_test_drop_until.load(std::memory_order_relaxed);
    if (u == 0) return false;
    const int64_t t = now_us();
    return t >= g_test_drop_from.load(std::memory_order_relaxed) && t < u;
}

// ---- pause on disconnect (games/dissidia net_pause.cpp): while a battle is held for a silent peer, the layers below must not drop that peer ----
// (the 4 s peer expiry -> "left group", the 6 s matching time-out, and the peer list's age the game itself drops at 20 s). The hold runs out by itself.
std::atomic<int64_t> g_hold_until{0};
bool peers_held() { const int64_t u = g_hold_until.load(std::memory_order_relaxed); return u != 0 && now_us() < u; }
// How long a player may be silent before the layers above drop it: the lobby's peer list ("peer left") and the matching
// layer (a host in HELLO, an established peer). 10 s rides out the multi-second gaps of lossy mobile links; a player
// who really leaves sends RO_BYE / leaves the group and is gone at once.
// test aid: LAN mode stays on this machine (nothing broadcast, packets from other machines ignored), so that two machines running the same checks don't join each other's rooms
bool test_local() { static const bool v = ENV_HOT("PSPRECOMP_ADHOC_TEST_LOCAL") != nullptr; return v; }
bool peer_expiry_old() { static const bool v = ENV_HOT("PSPRECOMP_ADHOC_PEER_EXPIRY_OLD") != nullptr; return v; }
int64_t peer_expiry_us() { return peer_expiry_old() ? 4000000 : 10000000; }
int64_t match_silence_us() { return peer_expiry_old() ? 6000000 : 10000000; }

// ---- send ----
void send_dgram(const sockaddr_in& to, uint8_t type, const std::vector<uint8_t>& body) {
    if (g_sock < 0 || test_dropping()) return;
    std::vector<uint8_t> p(HDR + body.size());
    p[0] = 'D'; p[1] = 'S'; p[2] = 'A'; p[3] = 'H';
    p[4] = type;
    std::memcpy(&p[5], g_mac.data(), 6);
    uint16_t n = (uint16_t)body.size();
    std::memcpy(&p[11], &n, 2);
    if (!body.empty()) std::memcpy(&p[HDR], body.data(), body.size());
    (void)!sendto(g_sock, reinterpret_cast<const char*>(p.data()), (int)p.size(), 0, (const sockaddr*)&to, sizeof to);
}

// Many routers drop IP fragments, and the game's lobby hello is 4.7 KB, so large datagrams are split here: T_FRAG = dst
// MAC(6), message id(4), index(1), count(1), original type(1), then a chunk of the body. The relay routes a T_FRAG by
// its destination like a PDP packet.
constexpr size_t MAX_SINGLE = 1300, FRAG_CHUNK = 1100, MAX_FRAGS = 16;
uint32_t g_frag_id = 1;   // caller holds g_mu

void send_raw(const sockaddr_in& to, uint8_t type, const std::vector<uint8_t>& body) {
    if (HDR + body.size() <= MAX_SINGLE || type < T_PDP || type > T_PTP || body.size() < 6) {
        send_dgram(to, type, body);
        return;
    }
    const size_t count = (body.size() + FRAG_CHUNK - 1) / FRAG_CHUNK;
    if (count > MAX_FRAGS) return;
    const uint32_t id = g_frag_id++;
    for (size_t i = 0; i < count; i++) {
        const size_t off = i * FRAG_CHUNK, n = std::min(FRAG_CHUNK, body.size() - off);
        std::vector<uint8_t> f;
        f.reserve(13 + n);
        f.insert(f.end(), body.begin(), body.begin() + 6);   // destination MAC (all of these types start with it)
        for (int k = 0; k < 4; k++) f.push_back((id >> (8 * k)) & 0xff);
        f.push_back((uint8_t)i); f.push_back((uint8_t)count); f.push_back(type);
        f.insert(f.end(), body.begin() + off, body.begin() + off + n);
        send_dgram(to, T_FRAG, f);
    }
}

bool same_group_peer_known(const Mac& m) {   // caller holds g_mu
    auto it = g_peers.find(m);
    return it != g_peers.end() && it->second.in_group;
}

// Caller holds g_mu. Sends to one MAC (or, for broadcast, every peer in our group).
void send_to_mac(const Mac& dst, uint8_t type, const std::vector<uint8_t>& body) {
    if (g_relay_mode && !is_bcast(dst)) {   // a direct path to this player: straight to it
        auto dit = g_direct.find(dst);
        if (dit != g_direct.end() && dit->second.state == 2 && now_us() - dit->second.last_rx < 3000000) {
            send_raw(dit->second.active, type, body);
            return;
        }
    }
    if (g_relay_mode) {   // everything goes through the server, which fans broadcasts out itself
        if (g_relay_ok && (is_bcast(dst) || same_group_peer_known(dst))) send_raw(g_relay_addr, type, body);
        return;
    }
    if (is_bcast(dst)) {
        for (auto& [m, p] : g_peers)
            if (p.in_group && g_connected && std::strncmp(p.group, g_group, 8) == 0)
                send_raw(p.addr, type, body);
        return;
    }
    auto it = g_peers.find(dst);
    if (it != g_peers.end()) send_raw(it->second.addr, type, body);
}

void put16(std::vector<uint8_t>& v, uint16_t x) { v.push_back(x & 0xff); v.push_back(x >> 8); }
void put32(std::vector<uint8_t>& v, uint32_t x) { for (int i = 0; i < 4; i++) v.push_back((x >> (8 * i)) & 0xff); }
uint16_t get16(const uint8_t* p) { return p[0] | (p[1] << 8); }
uint32_t get32(const uint8_t* p) { return p[0] | (p[1] << 8) | (p[2] << 16) | ((uint32_t)p[3] << 24); }

bool same_group(const Mac& m) {
    auto it = g_peers.find(m);
    return g_connected && it != g_peers.end() && it->second.in_group &&
           std::strncmp(it->second.group, g_group, 8) == 0;
}

// The address of a message to the whole group. Internet mode sends a broadcast through the server, which copies it to
// everyone in the room; with one other player in the group and a direct path to it, it goes straight there. Caller holds g_mu.
Mac everyone() {
    const Mac all{0xff, 0xff, 0xff, 0xff, 0xff, 0xff};
    if (!g_relay_mode) return all;
    const Mac* one = nullptr;
    for (auto& [m, p] : g_peers) {
        if (!same_group(m)) continue;
        if (one) return all;
        one = &m;
    }
    if (!one) return all;
    auto it = g_direct.find(*one);
    return it != g_direct.end() && it->second.state == 2 && now_us() - it->second.last_rx < 3000000 ? *one : all;
}

void queue_ctl(int flag, int err) {
    for (auto& [id, h] : g_handlers) {
        Ev e; e.kind = 0; e.owner = sched_current_thread(); e.queued = now_us(); e.func = h.first; e.arg = h.second; e.a = flag; e.b = err;
        g_events.push_back(std::move(e));
    }
}

template <class F> void drop_ctl_events(F f) {   // g_mu held: a removed handler gets no late event
    g_events.erase(std::remove_if(g_events.begin(), g_events.end(), [&](const Ev& e) { return e.kind == 0 && f(e); }), g_events.end());
}

void queue_match(Match& m, int ev, const Mac& mac, const std::vector<uint8_t>& data) {
    Ev e; e.kind = 1; e.func = m.cb; e.a = m.id; e.b = ev; e.mac = mac; e.data = data;
    g_events.push_back(std::move(e));
    ALOG("match %d event %d from %s (%zu bytes)", m.id, ev, mac_str(mac).c_str(), data.size());
}

// ---- matching wire helpers ----
const char* mo_name(uint8_t op) {
    static const char* n[] = {"?", "HELLO", "JOIN", "ACCEPT", "CANCEL", "ESTAB", "BYE", "DATA", "DATA_ACK", "PING"};
    return op < sizeof n / sizeof *n ? n[op] : "?";
}
void match_send(Match& m, const Mac& to, uint8_t op, const std::vector<uint8_t>& payload, uint32_t extra = 0) {
    std::vector<uint8_t> b;
    b.insert(b.end(), to.begin(), to.end());
    put16(b, (uint16_t)m.port);
    b.push_back(op);
    put32(b, extra);
    b.insert(b.end(), payload.begin(), payload.end());
    if (g_trace) ALOG("match %d tx op %s -> %s (%zu bytes)", m.id, mo_name(op), mac_str(to).c_str(), payload.size());
    send_to_mac(to, T_MATCH, b);
}

bool match_rel() { static const bool on = !(ENV_HOT("PSPRECOMP_ADHOC_MATCHREL_OLD") && std::atoi(ENV_HOT("PSPRECOMP_ADHOC_MATCHREL_OLD")) != 0); return on; }
bool data_dropped(uint32_t id, int tries) {   // test aid: the first <n> sends of every data message after the first one get lost
    static const int n = ENV_HOT("PSPRECOMP_ADHOC_TEST_DATADROP") ? std::atoi(ENV_HOT("PSPRECOMP_ADHOC_TEST_DATADROP")) : 0; return id > 1 && tries < n;
}
bool hello_old() { static const bool on = ENV_HOT("PSPRECOMP_ADHOC_HELLO_OLD") != nullptr; return on; }   // a hello every second for as long as the lobby is open
constexpr int64_t MATCH_REXMT_US = 400000;        // retransmit period of join / accept / data
// 8 s -> 12 s: above the 10 s silence limit (peer_expiry_us), so a lossy link's gap drops a peer in one place only.
#define MATCH_ACCEPT_TIMEOUT_US (peer_expiry_old() ? 8000000 : 12000000)   // an accepted request that never becomes established
#define MATCH_DATA_TIMEOUT_US (peer_expiry_old() ? 8000000 : 12000000)     // a data message nobody acknowledges
constexpr int MATCH_JOIN_TRIES = 12;
// Always-on matching event log (the next stuck room shows where it stopped): "[ADHOC] matching <id> <what>".
#define MLOG(m, ...) do { std::fprintf(stderr, "[ADHOC] matching %d ", (m).id); std::fprintf(stderr, __VA_ARGS__); std::fputc('\n', stderr); } while (0)
std::string data_tag(const std::vector<uint8_t>& d) {   // short payloads (the room's "EXIT" marker) are shown as text
    if (d.size() > 16) return std::to_string(d.size()) + " bytes";
    std::string s = "\"";
    for (uint8_t c : d) s += (c >= 32 && c < 127) ? (char)c : '.';
    return s + "\"";
}
void match_remove_peer(Match& m, const Mac& mac) {
    m.peers.erase(mac);
    m.outq.erase(std::remove_if(m.outq.begin(), m.outq.end(), [&](const OutData& o) { return o.mac == mac; }), m.outq.end());
}

// A member that leaves while the host's data messages are under way. A room's host sends its "the room starts" message to one member after the other, and each member
// leaves the matching as soon as it has it. With one message repeated (400 ms) the first members were gone before the last one was told: the game took that for members
// who quit and deleted the room ("Room has been deleted due to a connection error" for all 10 players, 27 Dec). So the game hears of the leave when no data message was
// sent or acknowledged for a second; by then a starting room has stopped the matching. PSPRECOMP_ADHOC_LEAVEHOLD_OLD=1: told at once (old).
constexpr int64_t LEAVE_QUIET_US = 1000000, LEAVE_HOLD_MAX_US = 15000000;
bool leave_due(const Match& m, const MPeer& p, int64_t t) {
    static const bool old = ENV_HOT("PSPRECOMP_ADHOC_LEAVEHOLD_OLD") != nullptr;
    return old || !m.data_at || (m.outq.empty() && t - m.data_at > LEAVE_QUIET_US) || (p.left_at && t - p.left_at > LEAVE_HOLD_MAX_US);
}
void leave_tell(Match& m, const Mac& mac) { match_remove_peer(m, mac); queue_match(m, M_LEAVE, mac, {}); }

int established_count(Match& m) {
    int n = 0;
    for (auto& [k, p] : m.peers) if (p.s == MPeer::ESTAB) n++;
    return n;
}

// ---- side channel (psp_adhoc_side_*): PDP to the reserved port, handed to the game module, never to the game ----
void (*g_side_handler)(const uint8_t mac[6], const uint8_t* data, size_t len) = nullptr;
bool (*g_match_filter)(const uint8_t mac[6]) = nullptr;
// Overflow hooks for a game module's own room past the game's maxpeers: allow(mac) on the host when a join comes to a
// full room (true = keep as an overflow member, answered MO_OVERFLOW, no event to the game); joined(host) on the
// joining side (its game keeps waiting). Both run under g_mu: they must not call back into this layer.
bool (*g_overflow_allow)(const uint8_t mac[6]) = nullptr;
void (*g_overflow_joined)(const uint8_t host[6]) = nullptr;
Mac g_overflow_host{}; bool g_overflow_is = false;
Mac g_overflow_mirror{}; bool g_overflow_has_mirror = false;   // joiner: the member whose stream the host mirrors to us (its MO_OVERFLOW payload at the start)
void (*g_overflow_rewrite)(uint8_t* room, size_t len, const uint8_t own[6], const uint8_t as[6]) = nullptr;   // joiner: the game module adjusts the room data (it takes that member's place)
Mac g_mirror_mac{}; bool g_mirror_set = false;                  // host: the member whose links the shadows mirror
std::set<Mac> g_overflow_macs;          // host: overflow members promoted at the start (their links become shadow connections)
std::map<int, int> g_mirror_src;        // host: listener id -> its first member's connection (the stream the shadows get)

void handle_match(const Mac& src, const uint8_t* body, size_t len) {
    if (len < 6 + 2 + 1 + 4) return;
    Mac dst; std::memcpy(dst.data(), body, 6);
    if (dst != g_mac && !is_bcast(dst)) return;
    if (g_trace) ALOG("match rx op %s <- %s (%zu bytes)%s", mo_name(body[8]), mac_str(src).c_str(), len - 13,
                      !same_group(src) ? ": DROPPED (not in our group)" : g_match_filter && !g_match_filter(src.data()) ? ": DROPPED (the game module refuses this player)" : "");
    if (!same_group(src)) return;
    if (g_match_filter && !g_match_filter(src.data())) return;   // the game module refuses matches with this player
    int port = get16(body + 6);
    uint8_t op = body[8];
    uint32_t extra = get32(body + 9);
    std::vector<uint8_t> payload(body + 13, body + len);
    int64_t t = now_us();
    for (auto& [id, m] : g_match) {
        if (!m.started || m.port != port) continue;
        bool host = m.mode == 1, client = m.mode == 2, p2p = m.mode == 3;
        auto it = m.peers.find(src);
        switch (op) {
        case MO_HELLO: {
            if (host) break;
            MPeer& p = m.peers[src];
            bool changed = p.s == MPeer::HELLO && (p.opt != payload || t - p.last_event > 2000000);
            bool isnew = p.last_seen == 0;
            if (isnew) p.first_seen = t;
            if (isnew) MLOG(m, "first hello from %s (the peer is listed)", mac_str(src).c_str());   // (once per peer and session: test walks wait for it before a request)
            p.last_seen = t;
            if (p.s == MPeer::HELLO) {
                if (isnew || changed) { p.opt = payload; p.last_event = t; queue_match(m, M_HELLO, src, payload); }
            }
            break;
        }
        case MO_JOIN: {
            if (client) break;
            int held = 0; for (auto& [k2, p2] : m.peers) if (k2 != src && (p2.s == MPeer::REQ_BY || p2.s == MPeer::ACCEPTED || p2.s == MPeer::ESTAB)) held++;
            if (held >= m.maxpeers - 1 && g_overflow_allow) {   // (the game takes its requests in when the battle starts: pending ones fill the room too)
                MPeer& p = m.peers[src];
                if (p.s == MPeer::OVERFLOWED || (p.s == MPeer::HELLO && g_overflow_allow(src.data()))) {
                    if (p.s != MPeer::OVERFLOWED) MLOG(m, "request from %s: room full (%d established), kept as an overflow member", mac_str(src).c_str(), held);
                    p.s = MPeer::OVERFLOWED; p.opt = payload; p.last_seen = t; p.state_at = t;
                    match_send(m, src, MO_OVERFLOW, {}); break;
                }
                if (p.s == MPeer::HELLO && p.last_seen == 0) m.peers.erase(src);
            }
            if (established_count(m) >= m.maxpeers - 1) { MLOG(m, "request from %s refused: room full (%d established)", mac_str(src).c_str(), established_count(m)); match_send(m, src, MO_CANCEL, {}); break; }
            if (const auto l = m.peers.find(src); l != m.peers.end() && l->second.left_at) leave_tell(m, src);   // it left and is back
            MPeer& p = m.peers[src];
            if (p.s == MPeer::REQ_BY || p.s == MPeer::ESTAB) { p.last_seen = t; break; }
            if (p.s == MPeer::ACCEPTED && match_rel()) {   // its JOIN was retransmitted: our ACCEPT has not reached it yet
                p.last_seen = t; match_send(m, src, MO_ACCEPT, p.acc); p.tx_at = t; break;
            }
            p.s = MPeer::REQ_BY; p.opt = payload; p.last_seen = t; p.state_at = t;
            MLOG(m, "request from %s (%zu bytes)", mac_str(src).c_str(), payload.size());
            queue_match(m, M_REQUEST, src, payload);
            break;
        }
        case MO_ACCEPT: {
            if (it != m.peers.end() && it->second.s == MPeer::ESTAB && match_rel()) {   // retransmitted ACCEPT: our ESTAB was lost
                it->second.last_seen = t; match_send(m, src, MO_ESTAB, {}); break;
            }
            if (it == m.peers.end() || it->second.s != MPeer::REQ_OF) break;
            if (g_overflow_is && src == g_overflow_host && g_overflow_has_mirror && g_overflow_rewrite && !payload.empty()) {
                g_overflow_rewrite(payload.data(), payload.size(), g_mac.data(), g_overflow_mirror.data());
                MLOG(m, "overflow member: the room data adjusted by the game module (we take %s's place)", mac_str(g_overflow_mirror).c_str());
            }
            it->second.s = MPeer::ESTAB; it->second.parent = !p2p || true; it->second.last_seen = t;
            MLOG(m, "accepted by %s (%zu bytes of room data): established", mac_str(src).c_str(), payload.size());
            queue_match(m, M_ACCEPT, src, payload);
            match_send(m, src, MO_ESTAB, {});
            queue_match(m, M_ESTABLISHED, src, {});
            break;
        }
        case MO_ESTAB: {
            if (it == m.peers.end()) break;
            if (it->second.s == MPeer::ACCEPTED) {
                it->second.s = MPeer::ESTAB; it->second.last_seen = t;
                MLOG(m, "established with %s (its establish message)", mac_str(src).c_str());
                queue_match(m, M_ESTABLISHED, src, {});
            }
            break;
        }
        case MO_CANCEL: {
            if (it == m.peers.end()) break;
            MPeer::S st = it->second.s;
            MLOG(m, "cancel from %s (state %d: %s)", mac_str(src).c_str(), (int)st, st == MPeer::REQ_OF ? "deny" : st == MPeer::REQ_BY || st == MPeer::ACCEPTED ? "cancel" : "ignored");
            if (st == MPeer::REQ_OF) queue_match(m, M_DENY, src, {});
            else if (st == MPeer::REQ_BY || st == MPeer::ACCEPTED) queue_match(m, M_CANCEL, src, {});
            if (st != MPeer::HELLO) match_remove_peer(m, src);
            break;
        }
        case MO_BYE: {
            if (it == m.peers.end() || it->second.s != MPeer::ESTAB || it->second.left_at) break;
            bool was_parent = it->second.parent;
            const bool hold = !was_parent && !leave_due(m, it->second, t);
            MLOG(m, "bye from %s (%s%s)", mac_str(src).c_str(), was_parent ? "bye" : "leave", hold ? ", held: data messages under way" : "");
            if (hold) {
                it->second.left_at = t;
                // It will not acknowledge anything any more. It left because it was told: count its open messages as received (their acknowledgement got lost).
                for (size_t i = 0; i < m.outq.size();) {
                    if (m.outq[i].mac != src) { i++; continue; }
                    MLOG(m, "data %u counts as acknowledged by %s (it left)", m.outq[i].id, mac_str(src).c_str());
                    m.outq.erase(m.outq.begin() + i); m.data_at = t; queue_match(m, M_DATA_ACK, src, {});
                }
                break;
            }
            match_remove_peer(m, src);
            queue_match(m, was_parent ? M_BYE : M_LEAVE, src, {});
            break;
        }
        case MO_DATA: {
            if (it == m.peers.end() || it->second.s != MPeer::ESTAB) break;
            it->second.last_seen = t;
            static const bool ack_lost = ENV_HOT("PSPRECOMP_ADHOC_TEST_ACKDROP") != nullptr;   // test aid: no acknowledgement arrives
            if (match_rel()) {   // a retransmit of a message already delivered: acknowledge it again, deliver it once
                auto& seen = it->second.seen_ids;
                if (std::find(seen.begin(), seen.end(), extra) != seen.end()) { if (!ack_lost) match_send(m, src, MO_DATA_ACK, {}, extra); break; }
                seen.push_back(extra); if (seen.size() > 64) seen.pop_front();
            }
            MLOG(m, "data %u from %s: %s", extra, mac_str(src).c_str(), data_tag(payload).c_str());
            queue_match(m, M_DATA, src, payload);
            if (!ack_lost) match_send(m, src, MO_DATA_ACK, {}, extra);
            break;
        }
        case MO_DATA_ACK: {
            if (it == m.peers.end()) break;
            it->second.last_seen = t;
            if (match_rel()) {   // only the first ack of a message counts (the retransmits are each acked)
                auto o = std::find_if(m.outq.begin(), m.outq.end(), [&](const OutData& q) { return q.mac == src && q.id == extra; });
                if (o == m.outq.end()) break;
                MLOG(m, "data %u acknowledged by %s (%d tries)", extra, mac_str(src).c_str(), o->tries + 1);
                m.outq.erase(o); m.data_at = t;
            } else MLOG(m, "data %u acknowledged by %s", extra, mac_str(src).c_str());
            queue_match(m, M_DATA_ACK, src, {});
            break;
        }
        case MO_OVERFLOW: {   // our request reached a full room whose host keeps us as an overflow member
            if (it == m.peers.end() || it->second.s != MPeer::REQ_OF) break;
            it->second.heard = true; it->second.last_seen = t;
            if (payload.size() >= 6) { std::memcpy(g_overflow_mirror.data(), payload.data(), 6); g_overflow_has_mirror = true; MLOG(m, "the host mirrors %s's stream to us", mac_str(g_overflow_mirror).c_str()); }
            if (!g_overflow_is || g_overflow_host != src) { MLOG(m, "%s keeps us as an overflow member (its room is full)", mac_str(src).c_str()); g_overflow_is = true; g_overflow_host = src; if (g_overflow_joined) g_overflow_joined(src.data()); }
            break;
        }
        case MO_PING: {   // extra 1: the sender holds us as a pending request, 0: as established
            const bool pending = extra & 1;
            if (it == m.peers.end() || it->second.s == MPeer::HELLO) {
                if (pending) match_send(m, src, MO_CANCEL, {});   // no such request here (its cancel was lost): let the sender drop it
                else if (match_rel()) match_send(m, src, MO_BYE, {});   // it holds us as established but we have no link (our bye was lost): let it drop us
                break;
            }
            it->second.last_seen = t;
            if (pending && it->second.s == MPeer::REQ_OF) it->second.heard = true;   // the host knows our request: stop retransmitting the JOIN
            if (!pending && it->second.s == MPeer::ACCEPTED) {   // the requester has our accept but its MO_ESTAB was lost
                it->second.s = MPeer::ESTAB;
                MLOG(m, "established with %s (its keep-alive)", mac_str(src).c_str());
                queue_match(m, M_ESTABLISHED, src, {});
            }
            break;
        }
        }
    }
}

// ---- PDP ----
// Side channel for a game module (psp_adhoc_side_send / _recv): PDP datagrams on ports SIDE_PORT0+ (the PSP game never
// opens them), so they take the same paths as game PDP traffic (LAN, relay). Queued here, read by the game thread.
constexpr uint16_t SIDE_PORT0 = 0xFF00;
struct SideMsg { Mac src; uint16_t chan; std::vector<uint8_t> data; };
std::deque<SideMsg> g_side_q;
// one channel nobody reads (a copy past the roster exchange still sent the roster until each member answered) filled
// the shared 4096 queue and every other channel's messages were dropped, the ready barrier's too, so that copy saw its
// peers "silent" until the group dropped. Now a channel keeps its newest 512 unread messages (its oldest goes) and
// cannot starve the others.
template <class Q, class M> static bool side_q_push(Q& q, M m) {
    static const bool old = ENV_HOT("PSPRECOMP_ADHOC_SIDEQ_OLD") != nullptr;
    {   // test aid PSPRECOMP_ADHOC_TEST_SIDEFILL=<chan>: at the first side message, 4096 unread junk messages ('ZZ') on that channel
        static const int fill = ENV_HOT("PSPRECOMP_ADHOC_TEST_SIDEFILL") ? std::atoi(ENV_HOT("PSPRECOMP_ADHOC_TEST_SIDEFILL")) : -1; static bool done = false;
        if (fill >= 0 && !done) { done = true; for (int k = 0; k < 4096; k++) { M j = m; j.chan = static_cast<uint16_t>(fill); j.data = {'Z', 'Z'}; q.push_back(std::move(j)); }
            std::fprintf(stderr, "[NET] test: SIDEFILL: 4096 unread messages on side channel %d\n", fill); }
    }
    if (old) { if (q.size() >= 4096) return false; q.push_back(std::move(m)); return true; }
    if (q.size() >= 512) {
        size_t n = 0; for (const auto& e : q) n += e.chan == m.chan;
        if (n >= 512 || q.size() >= 4096) {
            auto it = q.begin(); if (n >= 512) while (it->chan != m.chan) ++it;   // (all channels together full: the oldest of any, never the new message)
            q.erase(it);
            static int nd = 0; if (++nd <= 10 || nd % 500 == 0) std::fprintf(stderr, "[NET] side channel %u: too many messages unread, the oldest dropped (%d so far; this one from %02x:%02x:%02x:%02x:%02x:%02x, %zu bytes, first %02X%02X)\n", (unsigned)m.chan, nd,
                m.src[0], m.src[1], m.src[2], m.src[3], m.src[4], m.src[5], m.data.size(), m.data.size() > 0 ? m.data[0] : 0, m.data.size() > 1 ? m.data[1] : 0);
        }
    }
    q.push_back(std::move(m)); return true;
}
// The runtime's own messages (the netplay desync check) travel as PDP between this port on both ends: the game never
// uses it, older builds drop it (no socket on it), and the relay forwards it like any PDP packet.
constexpr uint16_t AUX_PORT = 0xFFF0;
void handle_pdp(const Mac& src, const uint8_t* body, size_t len) {
    if (len < 6 + 2 + 2) return;
    Mac dst; std::memcpy(dst.data(), body, 6);
    if (dst != g_mac && !is_bcast(dst)) return;
    if (!same_group(src)) {   // say so, rate limited
        static int nd = 0; if (++nd <= 10 || nd % 500 == 0) std::fprintf(stderr, "[NET] PDP from %02x:%02x:%02x:%02x:%02x:%02x to port %u dropped: not in this group (%d dropped)\n", src[0], src[1], src[2], src[3], src[4], src[5], (unsigned)get16(body + 8), nd);
        return;
    }
    uint16_t sport = get16(body + 6), dport = get16(body + 8);
    if (dport == AUX_PORT && sport == AUX_PORT) { psp_netplay_on_message(src.data(), body + 10, len - 10); return; }
    if (dport == PING_PORT) {   // ping: 0 = ask (answered at once), 1 = answer
        if (len < 10 + 13) return;
        const uint8_t* q = body + 10;
        if (q[0] == 0) {
            std::vector<uint8_t> b(src.begin(), src.end());
            put16(b, PING_PORT); put16(b, PING_PORT);
            b.insert(b.end(), q, q + 13);
            b[10] = 1;   // after dst MAC (6) and the two ports (4): the kind byte
            send_to_mac(src, T_PDP, b);
        } else if (q[0] == 1) {
            PingStat& st = g_ping[src];
            const uint32_t seq = get32(q + 1);
            auto it = st.outstanding.find(seq);
            if (it == st.outstanding.end()) return;
            const double rtt = (now_us() - it->second) / 1000.0;
            st.outstanding.erase(it);
            st.answered++;
            st.var_ms = st.srtt_ms < 0 ? 0.0 : st.var_ms * 0.75 + std::fabs(rtt - st.srtt_ms) * 0.25;
            st.srtt_ms = st.srtt_ms < 0 ? rtt : st.srtt_ms * 0.75 + rtt * 0.25;
            st.ever = true;
            st.window.push_back(true);
            if (st.window.size() > 20) st.window.pop_front();
        }
        return;
    }
    if (dport == PSP_ADHOC_SIDE_PORT) {      // (g_mu is held: the handler only copies the bytes and returns)
        if (g_side_handler && len - 10 <= PSP_ADHOC_SIDE_MAX) g_side_handler(src.data(), body + 10, len - 10);
        return;
    }
    if (dport >= SIDE_PORT0) {   // a game module's side channel (psp_adhoc_side_send), never a game socket
        if (side_q_push(g_side_q, SideMsg{src, (uint16_t)(dport - SIDE_PORT0), std::vector<uint8_t>(body + 10, body + len)})) {}
        else { static int nd = 0; if (++nd <= 10 || nd % 500 == 0) { int c[16] = {}; for (const SideMsg& q : g_side_q) c[q.chan & 15]++; std::string t; for (int i = 0; i < 16; i++) if (c[i]) t += " ch" + std::to_string(i) + "=" + std::to_string(c[i]);
            std::fprintf(stderr, "[NET] side channel %u message dropped: queue full (%d dropped; queued:%s)\n", (unsigned)(dport - SIDE_PORT0), nd, t.c_str()); } }
        return;
    }
    (void)sport;
    for (auto& [id, s] : g_pdp) {
        if (s.port != dport) continue;
        size_t used = 0;
        for (auto& m : s.q) used += m.data.size();
        static const size_t kBufMul = ENV_HOT("PSPRECOMP_ADHOC_PDP_BUF") ? (size_t)std::max(1, std::atoi(ENV_HOT("PSPRECOMP_ADHOC_PDP_BUF"))) : 1;   // diagnosis: multiply the receive buffer
        if (used + (len - 10) > (size_t)std::max(s.bufsize, 0x4000) * kBufMul) {   // drop when full
            static int dropped = 0; dropped++;
            if (dropped <= 20 || dropped % 200 == 0) std::fprintf(stderr, "[NET] PDP port %u receive queue full (%zu bytes queued, buffer %d): a %zu byte message from the peer was dropped (%d dropped)\n", (unsigned)dport, used, s.bufsize, len - 10, dropped);
            break;
        }
        s.q.push_back({src, sport, std::vector<uint8_t>(body + 10, body + len)});
        break;
    }
}

// ---- PTP ----
void ptp_send_pkt(Ptp& p, uint8_t flags, uint32_t seq, uint32_t ack, const uint8_t* data = nullptr, size_t n = 0) {
    std::vector<uint8_t> b;
    b.insert(b.end(), p.dmac.begin(), p.dmac.end());
    put16(b, p.sport); put16(b, p.dport);
    b.push_back(flags);
    put32(b, seq); put32(b, ack); put32(b, p.cid);
    if (n) b.insert(b.end(), data, data + n);
    send_to_mac(p.dmac, T_PTP, b);
}

void handle_ptp(const Mac& src, const uint8_t* body, size_t len) {
    if (len < 6 + 2 + 2 + 1 + 4 + 4 + 4) return;
    Mac dst; std::memcpy(dst.data(), body, 6);
    if (dst != g_mac) return;
    if (!same_group(src)) return;
    uint16_t sport = get16(body + 6), dport = get16(body + 8);  // sender's sport -> our dport match
    uint8_t flags = body[10];
    uint32_t seq = get32(body + 11), ack = get32(body + 15), cid = get32(body + 19);
    const uint8_t* data = body + 23;
    size_t n = len - 23;
    int64_t t = now_us();

    if (flags == P_SYN) {
        // Like TCP: every SYN with a new connection id is a new connection and gets its own
        // child socket. A repeated SYN (same id) only repeats the SYNACK.
        for (auto& [id, c] : g_ptp)
            if (c.s == Ptp::ESTAB && c.parent && c.cid == cid && c.dmac == src) {
                ptp_send_pkt(c, P_SYNACK, 0, 0);
                return;
            }
        for (auto& [id, l] : g_ptp) {
            if (l.s != Ptp::LISTEN || l.sport != dport) continue;
            if (g_overflow_macs.count(src)) {   // an overflow member: a shadow link the game never sees
                Ptp c;
                c.id = g_next_ptp++; c.s = Ptp::ESTAB; c.smac = g_mac; c.dmac = src; c.sport = dport; c.dport = sport;
                c.bufsize = l.bufsize; c.rexmt_us = l.rexmt_us; c.rexmt_cnt = l.rexmt_cnt; c.parent = l.id; c.cid = cid; c.last_progress = t; c.shadow = true;
                auto ms = g_mirror_src.find(l.id); auto src_it = ms == g_mirror_src.end() ? g_ptp.end() : g_ptp.find(ms->second);
                if (src_it != g_ptp.end()) c.sendq.insert(c.sendq.end(), src_it->second.hist.begin(), src_it->second.hist.end());
                const int child = c.id; const size_t replay = c.sendq.size();
                ptp_send_pkt(c, P_SYNACK, 0, 0);
                g_ptp[child] = std::move(c);
                ALOG("ptp %d: overflow member %s:%u -> shadow %d (mirrors the first member's stream, %zu bytes so far)", l.id, mac_str(src).c_str(), sport, child, replay);
                return;
            }
            Ptp c;
            c.id = g_next_ptp++;
            c.s = Ptp::ESTAB; c.smac = g_mac; c.dmac = src; c.sport = dport; c.dport = sport;
            c.bufsize = l.bufsize; c.rexmt_us = l.rexmt_us; c.rexmt_cnt = l.rexmt_cnt;
            c.parent = l.id; c.cid = cid; c.last_progress = t;
            int child = c.id, lid = l.id;
            ptp_send_pkt(c, P_SYNACK, 0, 0);
            g_ptp[child] = std::move(c);
            g_ptp[lid].accept_q.push_back(child);
            if (!g_overflow_macs.empty() && g_mirror_set && src == g_mirror_mac) g_mirror_src[lid] = child;   // (only while there are overflow members: the mirrored member's link)
            ALOG("ptp %d: incoming connection from %s:%u -> child %d", lid, mac_str(src).c_str(), sport, child);
            return;
        }
        // Nobody listens: refuse, as a closed TCP port does. The game reopens and retries.
        Ptp tmp; tmp.smac = g_mac; tmp.dmac = src; tmp.sport = dport; tmp.dport = sport; tmp.cid = cid;
        ptp_send_pkt(tmp, P_RST, 0, 0);
        return;
    }

    // Every other packet belongs to exactly one connection, found by its id.
    Ptp* p = nullptr;
    for (auto& [id, q] : g_ptp)
        if (q.cid == cid && q.dmac == src && q.sport == dport && q.dport == sport && q.s != Ptp::LISTEN) { p = &q; break; }
    if (!p) {
        if (flags == P_DATA) {  // stale stream; tell the peer
            Ptp tmp; tmp.smac = g_mac; tmp.dmac = src; tmp.sport = dport; tmp.dport = sport; tmp.cid = cid;
            ptp_send_pkt(tmp, P_RST, 0, 0);
        }
        return;
    }
    switch (flags) {
    case P_SYNACK:
        if (p->s == Ptp::SYN_SENT) { p->s = Ptp::ESTAB; p->last_progress = t; ALOG("ptp %d connected", p->id); }
        break;
    case P_DATA: {
        if (p->s != Ptp::ESTAB) break;
        // Segments ahead of rcv_next are kept, not dropped: the sender is go-back-N with cumulative ACKs, so on a lossy
        // link dropping them moves only one chunk per round trip.
        static const bool ooo_old = ENV_HOT("PSPRECOMP_ADHOC_PTP_OOO_OLD") != nullptr;
        const int32_t ahead = (int32_t)(seq - p->rcv_next);
        if (ahead == 0) {
            p->rxq.insert(p->rxq.end(), data, data + n);
            p->rcv_next += (uint32_t)n;
        } else if (!ooo_old && ahead > 0 && ahead < 256 * 1024 && n > 0 && !p->ooo.count(seq)) {
            p->ooo.emplace(seq, std::vector<uint8_t>(data, data + n));
        }
        while (!p->ooo.empty()) {   // the kept segments the stream has reached (one may overlap rcv_next: a resend cut at another boundary)
            auto it = p->ooo.begin();
            const int32_t off = (int32_t)(p->rcv_next - it->first);
            if (off < 0) break;
            if ((size_t)off < it->second.size()) {
                p->rxq.insert(p->rxq.end(), it->second.begin() + off, it->second.end());
                p->rcv_next += (uint32_t)(it->second.size() - (size_t)off);
            }
            p->ooo.erase(it);
        }
        if (p->shadow) p->rxq.clear();   // an overflow member's bytes: acknowledged, never read
        ptp_send_pkt(*p, P_ACK, 0, p->rcv_next);
        break;
    }
    case P_ACK: {
        if (p->s != Ptp::ESTAB) break;
        uint32_t acked = ack - p->snd_una;
        if (acked > 0 && acked <= p->sendq.size()) {
            p->sendq.erase(p->sendq.begin(), p->sendq.begin() + acked);
            p->snd_una = ack;
            if ((int32_t)(p->snd_next - p->snd_una) < 0) p->snd_next = p->snd_una;
            p->last_progress = t; p->retries = 0;
        }
        break;
    }
    case P_FIN:
        p->fin_rx = true;
        break;
    case P_RST:
        p->fin_rx = true;
        p->s = (p->s == Ptp::SYN_SENT) ? Ptp::REFUSED : Ptp::CLOSED;
        break;
    }
}

// ---- beacons / packet intake ----
std::atomic<bool> g_beacon_now{false};   // the next beacon goes out at once (the group changed, the server answered, someone came in)
constexpr int64_t HELLO_US = 1000000, HELLO_CALM_US = 2200000;   // the pace of the lobby's hello (several KB to the whole group): while things change / afterwards. The game gets the event of an unchanged one every 2 s at most and asks for one hello in 5 s.
// A ping of a member got lost within the last 20: a hello travels in several pieces and is lost with any of them, so it stays at the quick pace.
bool group_loses_packets() {   // caller holds g_mu
    for (auto& [mac, st] : g_ping) if (same_group(mac) && std::find(st.window.begin(), st.window.end(), false) != st.window.end()) return true;
    return false;
}
// A player came into our group: it lists us with our next hello. In a lobby that is calm it gets that at once, and alone.
void member_came_in(const Mac& mac) {   // caller holds g_mu
    const int64_t t = now_us();
    g_beacon_now = true;   // without it the newcomer does not know our group yet and drops the hello
    for (auto& [id, m] : g_match) {
        if (!m.started || m.mode == 2) continue;
        if (t < m.fast_until) m.next_hello = std::min(m.next_hello, std::max(t + 60000, m.last_hello + 300000));
        else m.greet[mac] = {3, t + 60000};
    }
}
void handle_beacon(const Mac& src, const sockaddr_in& from, const uint8_t* body, size_t len) {
    if (len < 32 + 8 + 2) return;   // older beacons end here; newer ones append a peer list
    {   // matchmaking by mod set: 'M' 'T' <len> <tag> after the game bytes (absent = vanilla); another tag = not a peer for us
        size_t at = len >= 43 ? 43 + (size_t)body[42] * 6 : len;
        if (at + 3 <= len && body[at] == 'G' && body[at + 1] == 'D') at += 3 + (size_t)body[at + 2];
        std::string tag; if (at + 3 <= len && body[at] == 'M' && body[at + 1] == 'T' && at + 3 + body[at + 2] <= len) tag.assign((const char*)body + at + 3, body[at + 2]);
        if (tag != g_net_tag) { g_peers.erase(src); g_tag_mismatch_at = now_us(); return; }
    }
    const bool was_member = same_group(src);
    Peer& p = g_peers[src];
    bool fresh = p.last_seen == 0;
    p.addr = from;
    std::memcpy(p.nick, body, 32); p.nick[31] = 0;
    std::memcpy(p.group, body + 32, 8);
    p.in_group = body[40] != 0;
    p.fps = body[41];
    p.last_seen = now_us();
    g_gossip.erase(addr_key(from));   // it answered: now a real peer
    if (!g_relay_mode && len >= 43) {
        int n = body[42];
        for (int i = 0; i < n && 43 + (size_t)(i + 1) * 6 <= len; i++) {
            sockaddr_in a{}; a.sin_family = AF_INET;
            std::memcpy(&a.sin_addr.s_addr, body + 43 + i * 6, 4);
            std::memcpy(&a.sin_port, body + 43 + i * 6 + 4, 2);
            uint16_t port = ntohs(a.sin_port);
            if (!port || a.sin_addr.s_addr == 0 || a.sin_addr.s_addr == htonl(INADDR_BROADCAST)) continue;
            bool known = false;
            for (auto& [m2, p2] : g_peers) if (addr_key(p2.addr) == addr_key(a)) { known = true; break; }
            if (known || (int)g_gossip.size() >= MAX_GOSSIP) continue;
            g_gossip.emplace(addr_key(a), now_us() + 15000000);   // probe for 15 s
        }
    }
    {   // the game module's bytes: after the peer list, 'G' 'D' <len> <bytes> (absent in older beacons)
        const size_t at = len >= 43 ? 43 + (size_t)body[42] * 6 : len;
        p.game_len = 0;
        if (at + 3 <= len && body[at] == 'G' && body[at + 1] == 'D') { const size_t n = std::min<size_t>(body[at + 2], sizeof p.game_data); if (at + 3 + n <= len) { std::memcpy(p.game_data, body + at + 3, n); p.game_len = (uint8_t)n; } }
    }
    if (fresh) ANOTE("peer %s (\"%s\") at %s:%u", mac_str(src).c_str(), p.nick, inet_ntoa(from.sin_addr), ntohs(from.sin_port));
    if (!was_member && same_group(src)) member_came_in(src);
}

struct Reasm {
    uint8_t count = 0, type = 0;
    uint32_t got = 0;
    std::vector<std::vector<uint8_t>> parts;
    int64_t first = 0;
};
std::map<std::pair<Mac, uint32_t>, Reasm> g_reasm;

void dispatch_packet(uint8_t type, const Mac& src, const sockaddr_in& from, const uint8_t* body, size_t blen);

void handle_frag(const Mac& src, const sockaddr_in& from, const uint8_t* body, size_t len) {
    if (len < 6 + 4 + 1 + 1 + 1) return;
    Mac dst; std::memcpy(dst.data(), body, 6);
    if (dst != g_mac && !is_bcast(dst)) return;
    const uint32_t id = get32(body + 6);
    const uint8_t idx = body[10], count = body[11], type = body[12];
    if (count == 0 || count > MAX_FRAGS || idx >= count || type < T_PDP || type > T_PTP) return;
    if (!same_group(src)) return;   // the server copies a lobby's hellos to the whole room, fights included: nothing of another group is ever taken
    if (type == T_MATCH && idx == 0 && len > 13 + 8 && body[13 + 8] == MO_HELLO)   // one lost piece loses the hello, but its sender is still there
        for (auto& [mid, m] : g_match) { auto it = m.peers.find(src); if (m.port == get16(body + 13 + 6) && it != m.peers.end() && it->second.s == MPeer::HELLO) it->second.last_seen = now_us(); }
    if (g_reasm.size() > 64 && !g_reasm.count({src, id})) g_reasm.erase(std::min_element(g_reasm.begin(), g_reasm.end(), [](auto& a, auto& b) { return a.second.first < b.second.first; }));   // bounded memory: the oldest incomplete one goes
    Reasm& r = g_reasm[{src, id}];
    if (r.count == 0) { r.count = count; r.type = type; r.parts.resize(count); r.first = now_us(); }
    if (r.count != count || r.parts[idx].size()) return;
    r.parts[idx].assign(body + 13, body + len);
    if (r.parts[idx].empty()) return;
    if (++r.got < r.count) return;
    std::vector<uint8_t> whole;
    for (auto& part : r.parts) whole.insert(whole.end(), part.begin(), part.end());
    const uint8_t t = r.type;
    g_reasm.erase({src, id});
    dispatch_packet(t, src, from, whole.data(), whole.size());
}

void dispatch_packet(uint8_t type, const Mac& src, const sockaddr_in& from, const uint8_t* body, size_t blen) {
    // Any packet from a known player is a sign of life, not only its beacon (2 a second): on a lossy mobile link many
    // beacons in a row can be lost while game packets keep arriving, and peer expiry would drop a player who is still
    // fighting. PSPRECOMP_ADHOC_SEEN_BEACON_ONLY=1: only beacons count.
    static const bool beacon_only = ENV_HOT("PSPRECOMP_ADHOC_SEEN_BEACON_ONLY") != nullptr;
    if (!beacon_only && type != T_BEACON) { auto it = g_peers.find(src); if (it != g_peers.end()) it->second.last_seen = now_us(); }
    switch (type) {
    case T_BEACON: handle_beacon(src, from, body, blen); break;
    case T_PDP: handle_pdp(src, body, blen); break;
    case T_MATCH: handle_match(src, body, blen); break;
    case T_PTP: handle_ptp(src, body, blen); break;
    case T_FRAG: handle_frag(src, from, body, blen); break;
    }
}

// Test option: artificial network delay on what this instance receives (PSPRECOMP_NET_LAG_MS=<one-way ms>,
// PSPRECOMP_NET_JITTER_MS=<extra 0..n ms per packet>, PSPRECOMP_NET_LOSS=<percent dropped>). Game traffic only (PDP,
// matching, PTP and their fragments); beacons are late but never lost, so peers do not time out, and the relay handshake is left alone. Set it
// on both copies for a round trip of twice the delay. With jitter, packets may arrive out of order, as on a real path.
struct Delayed { int64_t due; std::vector<uint8_t> data; sockaddr_in from; };
int g_lag_us = 0, g_jitter_us = 0, g_loss_pct = 0;
uint64_t g_lag_rng = 0x2545F4914F6CDD1Dull;
std::deque<Delayed> g_delayed;   // net thread only
uint32_t lag_rand() { g_lag_rng ^= g_lag_rng << 13; g_lag_rng ^= g_lag_rng >> 7; g_lag_rng ^= g_lag_rng << 17; return (uint32_t)g_lag_rng; }
void load_lag_cfg() {
    static bool done = false;
    if (done) return;
    done = true;
    if (const char* e = ENV_HOT("PSPRECOMP_NET_LAG_MS")) g_lag_us = std::max(0, std::atoi(e)) * 1000;
    if (const char* e = ENV_HOT("PSPRECOMP_NET_JITTER_MS")) g_jitter_us = std::max(0, std::atoi(e)) * 1000;
    if (const char* e = ENV_HOT("PSPRECOMP_NET_LOSS")) g_loss_pct = std::clamp(std::atoi(e), 0, 100);
    // PSPRECOMP_NET_SIMLAG=<one-way ms>,<jitter ms>,<loss %> : the three above in one (rollback tests); the single variables win when also set
    if (const char* e = ENV_HOT("PSPRECOMP_NET_SIMLAG")) {
        int l = 0, j = 0, p = 0;
        std::sscanf(e, "%d,%d,%d", &l, &j, &p);
        if (!ENV_HOT("PSPRECOMP_NET_LAG_MS")) g_lag_us = std::max(0, l) * 1000;
        if (!ENV_HOT("PSPRECOMP_NET_JITTER_MS")) g_jitter_us = std::max(0, j) * 1000;
        if (!ENV_HOT("PSPRECOMP_NET_LOSS")) g_loss_pct = std::clamp(p, 0, 100);
    }
    if (g_lag_us || g_jitter_us || g_loss_pct)
        ANOTE("test network: +%d ms one-way, jitter %d ms, loss %d%% on received game packets", g_lag_us / 1000, g_jitter_us / 1000, g_loss_pct);
}
void on_packet_now(const uint8_t* d, size_t n, const sockaddr_in& from);
void on_packet(const uint8_t* d, size_t n, const sockaddr_in& from) {
    // PSPRECOMP_NET_SIM_ALL=1: the test loss / lag applies to every received packet (beacons, relay presence and
    // control too), not only game packets: a lossy mobile link loses the lobby's presence traffic as well.
    static const bool sim_all = ENV_HOT("PSPRECOMP_NET_SIM_ALL") && ENV_HOT("PSPRECOMP_NET_SIM_ALL")[0] != '0';
    const bool game = sim_all || (n > HDR && std::memcmp(d, "DSAH", 4) == 0 && d[4] >= T_PDP && d[4] != T_RELAY && d[4] != T_BEACON);
    // PSPRECOMP_NET_SIMLAG_GATE=<file>: the test lag applies only while that file exists (so a menu walk is not slowed down; checked every 200 ms)
    static const char* gate = ENV_HOT("PSPRECOMP_NET_SIMLAG_GATE");
    static bool gate_open = true; static int64_t gate_at = 0;
    if (gate && now_us() - gate_at > 200000) { gate_at = now_us(); gate_open = std::filesystem::exists(gate); }
    // PSPRECOMP_NET_SIMLAG_FILE=<file> (test hook of tools/rollback_suite.py): "<one-way ms>,<jitter ms>,<loss %>"
    // re-read every 200 ms; no file = no test lag. A test can change the lag mid-fight, drop a burst of packets (loss
    // 100) or stall a peer. Net thread only, like the gate.
    static const char* lag_file = ENV_HOT("PSPRECOMP_NET_SIMLAG_FILE");
    static int64_t lag_file_at = 0;
    if (lag_file && now_us() - lag_file_at > 200000) {
        lag_file_at = now_us();
        int l = 0, j = 0, p = 0;
        if (FILE* f = std::fopen(lag_file, "r")) { if (std::fscanf(f, "%d,%d,%d", &l, &j, &p) < 1) l = j = p = 0; std::fclose(f); }
        g_lag_us = std::max(0, l) * 1000; g_jitter_us = std::max(0, j) * 1000; g_loss_pct = std::clamp(p, 0, 100);
    }
    // PSPRECOMP_NET_SIMLAG_FROM=<udp port>[,<port>...]: the test lag applies only to packets from those source ports
    // (the two LAN copies lag the phone's packets only; the phone itself sets the plain lag on everything it receives).
    static std::vector<int> lag_from; static bool lag_from_read = false;
    if (!lag_from_read) { lag_from_read = true; if (const char* e = ENV_HOT("PSPRECOMP_NET_SIMLAG_FROM")) for (const char* p = e; *p;) { char* q; const long v = std::strtol(p, &q, 10); if (q == p) break; lag_from.push_back(static_cast<int>(v)); p = *q ? q + 1 : q; } }
    const bool lag_this = lag_from.empty() || std::find(lag_from.begin(), lag_from.end(), static_cast<int>(ntohs(from.sin_port))) != lag_from.end();
    // Beacons are never lost here, but they come as late as everything else: one that says "I left the group" overtook the bye sent before it, which was then dropped as a stranger's
    // (29 Dec; a real path keeps the order). PSPRECOMP_NET_SIM_BEACON_OLD=1: at once.
    static const bool beacon_old = ENV_HOT("PSPRECOMP_NET_SIM_BEACON_OLD") != nullptr;
    if (!game && !beacon_old && gate_open && lag_this && (g_lag_us || g_jitter_us) && n > HDR && std::memcmp(d, "DSAH", 4) == 0 && d[4] == T_BEACON) {
        const int64_t due = now_us() + g_lag_us + g_jitter_us;   // behind the slowest packet sent before it
        auto at = g_delayed.end();
        while (at != g_delayed.begin() && std::prev(at)->due > due) --at;
        g_delayed.insert(at, Delayed{due, std::vector<uint8_t>(d, d + n), from});
        return;
    }
    if (game && gate_open && lag_this && (g_lag_us || g_jitter_us || g_loss_pct)) {
        if (g_loss_pct && (int)(lag_rand() % 100) < g_loss_pct) return;
        int64_t due = now_us() + g_lag_us + (g_jitter_us ? (int64_t)(lag_rand() % (uint32_t)g_jitter_us) : 0);
        // PSPRECOMP_NET_SIMSPIKE=<extra one-way ms>,<length ms>,<every ms>: every <every> ms, for <length> ms, each
        // received game packet is held <extra> ms more, in order (a queue that backs up, as a real lag spike: nothing
        // overtakes).
        static int sp_x = -1, sp_len = 0, sp_every = 0; static int64_t sp_t0 = 0, sp_last = 0;
        if (sp_x < 0) { sp_x = 0; if (const char* e = ENV_HOT("PSPRECOMP_NET_SIMSPIKE")) { std::sscanf(e, "%d,%d,%d", &sp_x, &sp_len, &sp_every); sp_x = std::max(0, sp_x); sp_t0 = now_us(); ANOTE("test network: lag spikes of +%d ms one-way for %d ms every %d ms", sp_x, sp_len, sp_every); } }
        if (sp_x > 0 && sp_every > 0) {
            const int64_t ph = (now_us() - sp_t0) % ((int64_t)sp_every * 1000);
            if (ph < (int64_t)sp_len * 1000) { due += (int64_t)sp_x * 1000 * (ph + 1) / ((int64_t)sp_len * 1000) + (int64_t)sp_x * 1000 / 2; due = std::max(due, sp_last); sp_last = due; }
        }
        auto at = g_delayed.end();
        while (at != g_delayed.begin() && std::prev(at)->due > due) --at;
        g_delayed.insert(at, Delayed{due, std::vector<uint8_t>(d, d + n), from});
        return;
    }
    on_packet_now(d, n, from);
}
void flush_delayed() {
    const int64_t t = now_us();
    while (!g_delayed.empty() && g_delayed.front().due <= t) {
        Delayed p = std::move(g_delayed.front());
        g_delayed.pop_front();
        on_packet_now(p.data.data(), p.data.size(), p.from);
    }
}
void on_packet_now(const uint8_t* d, size_t n, const sockaddr_in& from) {
    if (n < HDR || std::memcmp(d, "DSAH", 4) != 0) return;
    uint16_t blen = get16(d + 11);
    if (HDR + blen > n) return;
    Mac src; std::memcpy(src.data(), d + 5, 6);
    if (src == g_mac) return;
    if (test_local() && !g_relay_mode && (ntohl(from.sin_addr.s_addr) >> 24) != 127u) return;
    const uint8_t* body = d + HDR;
    std::lock_guard<std::mutex> lk(g_mu);
    if (g_relay_mode) {   // Internet: only the relay server may talk to us
        const bool from_relay = g_relay_resolved && from.sin_addr.s_addr == g_relay_addr.sin_addr.s_addr && from.sin_port == g_relay_addr.sin_port;
        if (!from_relay) {   // a direct path: a punch from an introduced player, or traffic from the address its punch came from
            auto dit = g_direct.find(src);
            if (dit == g_direct.end() || g_direct_off) return;
            {   // test aid: PSPRECOMP_ADHOC_DIRECT_DROP=<s>: direct packets are ignored from <s> seconds after the first one on (0: all; shows the "via relay" notices)
                static const char* dd = ENV_HOT("PSPRECOMP_ADHOC_DIRECT_DROP"); static int64_t d0 = 0; if (!d0) d0 = now_us();
                if (dd && now_us() - d0 >= (int64_t)(std::atof(dd) * 1e6)) return;
            }
            Direct& dp = dit->second;
            auto same = [&](const sockaddr_in& a) { return a.sin_port && a.sin_addr.s_addr == from.sin_addr.s_addr && a.sin_port == from.sin_port; };
            // The two sides come up a moment apart, and the first one sends everything straight at once. While punching, any
            // packet from an address the relay introduced counts as the punch: waiting for the next punch (up to 500 ms when
            // one is lost) would drop the fight's packets until then.
            const bool punch = d[4] == T_PUNCH, early = !punch && dp.state == 1 && (same(dp.pub) || same(dp.lan));
            if (punch || early) {
                if (punch && (blen < 6 || std::memcmp(body, g_mac.data(), 6) != 0)) return;
                // the first punch to arrive set the path, often the one through the router's public address (its
                // loop-back NAT) when the LAN one was a few ms later, and the path stayed there: an extra hop, and the
                // notice said "Internet". The LAN address wins now: a path up elsewhere keeps punching it (below) and
                // moves to it when its punch arrives, and a path on it stays (a punch through the router only refreshes
                // it).
                static const bool lanpref_old = ENV_HOT("PSPRECOMP_ADHOC_LANPREF_OLD") != nullptr;
                auto eq = [](const sockaddr_in& a, const sockaddr_in& b) { return a.sin_addr.s_addr == b.sin_addr.s_addr && a.sin_port == b.sin_port; };
                const bool lan_ok = dp.lan.sin_port && dp.lan.sin_addr.s_addr && dp.lan.sin_addr.s_addr != dp.pub.sin_addr.s_addr;
                if (!lanpref_old && lan_ok && dp.state == 2) {
                    // (nothing from the LAN address itself for 1.2 s, two of its punches: that player changed network, the new address takes over below)
                    if (eq(dp.active, dp.lan) && !eq(from, dp.lan) && now_us() - dp.last_rx < 1200000) return;
                    if (eq(from, dp.lan) && !eq(dp.active, dp.lan)) {
                        ANOTE("direct: path to %s moved to its LAN address (%s:%u)", mac_str(src).c_str(), inet_ntoa(from.sin_addr), ntohs(from.sin_port));
                        dp.prev = dp.active; dp.prev_until = now_us() + 1500000; dp.next_punch = 0;   // (he hears of it at once, and what he sent to the old address meanwhile still counts)
                        dp.active = from; dp.last_rx = now_us(); g_conn_told[src].mode = 0;   // (the notice again: "same network")
                        return;
                    }
                }
                if (dp.state != 2) ANOTE("direct: path to %s is up (%s:%u)", mac_str(src).c_str(), inet_ntoa(from.sin_addr), ntohs(from.sin_port));
                if (dp.state != 2) {   // tell the other side before the first packet that goes straight there (an older build ignores those until a punch came)
                    dp.up_at = now_us(); dp.next_punch = dp.up_at + 40000; dp.asks = dp.fails = 0; if (lantell_old()) dp.tell = false;
                    send_raw(from, T_PUNCH, std::vector<uint8_t>(src.begin(), src.end()));
                }
                // The ping so far went through the relay (the lobby toast showed 825 / 477 ms for a 7 ms LAN peer): start the smoothing over on the direct path.
                // PSPRECOMP_PING_KEEP=1: keep the relay's numbers (the old behaviour).
                if (dp.state != 2) { static const bool keep = ENV_HOT("PSPRECOMP_PING_KEEP") != nullptr; auto pg = g_ping.find(src); if (!keep && pg != g_ping.end()) { PingStat& st = pg->second; st.srtt_ms = -1; st.var_ms = 0; st.ever = false; st.outstanding.clear(); st.window.clear(); st.high = 0; } }
                dp.active = from; dp.state = 2; dp.last_rx = now_us(); dp.reason.clear();
                if (punch) return;
            }
            if (dp.state != 2) return;
            static const bool one_addr = ENV_HOT("PSPRECOMP_ADHOC_LANPREF_OLD") != nullptr;
            if (same(dp.active)) dp.last_rx = now_us();
            else if (one_addr || !(same(dp.lan) || (same(dp.prev) && now_us() < dp.prev_until))) return;   // (the other side moved to the LAN address first, or has not heard yet that this one did)
            if (d[4] == T_RELAY || d[4] == T_BEACON) return;
            dispatch_packet(d[4], src, from, body, blen);
            return;
        }
        g_relay_last_rx = now_us();
        if (d[4] == T_RELAY) {
            if (blen < 1) return;
            if (body[0] == RO_CHALLENGE && blen >= 9) {
                std::memcpy(&g_relay_cookie, body + 1, 8);
                g_relay_hello_next = 0;   // answer at once
            } else if (body[0] == RO_OK && blen >= 3) {
                if (!g_relay_ok) {   // what was sent before went nowhere
                    ANOTE("connected to %s", g_relay_host_shown.c_str());
                    g_beacon_now = true;
                    for (auto& [id, m] : g_match) m.next_hello = now_us() + 60000;
                }
                g_relay_ok = true; g_relay_ok_at = now_us();
                g_relay_resolve_failed = false; g_relay_resolve_next = g_relay_resolve_wait = 0;
                g_relay_players = get16(body + 1);
                if (blen >= 4) g_relay_version = body[3];
            } else if (body[0] == RO_PEER && blen >= 19 && !g_direct_off) {   // introduced: punch to both of its addresses
                Mac m; std::memcpy(m.data(), body + 1, 6);
                Direct& dp = g_direct[m];
                auto addr = [](const uint8_t* p) {
                    sockaddr_in a{}; a.sin_family = AF_INET;
                    std::memcpy(&a.sin_addr.s_addr, p, 4);
                    a.sin_port = htons(get16(p + 4));
                    return a;
                };
                const sockaddr_in to = addr(body + 7);
                if (dp.state == 2) {
                    const sockaddr_in la = addr(body + 13);
                    if (!lantell_old() && !dp.lan.sin_addr.s_addr && la.sin_addr.s_addr && to.sin_addr.s_addr == dp.pub.sin_addr.s_addr && to.sin_port == dp.pub.sin_port) {
                        dp.lan = la; dp.next_punch = 0;
                        ANOTE("direct: LAN address of %s after its path came up (%s:%u)", mac_str(m).c_str(), inet_ntoa(la.sin_addr), ntohs(la.sin_port));
                    }
                    return;
                }
                if (to.sin_addr.s_addr != dp.pub.sin_addr.s_addr || to.sin_port != dp.pub.sin_port) dp.fails = 0;   // a new address: a new chance
                else if (dp.state == 0 && dp.fails && psp_netplay_in_battle()) return;   // no path at this address before: not during a fight
                dp.pub = to;
                dp.lan = addr(body + 13);
                if (dp.state == 0) { dp.started = now_us(); dp.next_punch = 0; }
                dp.state = 1; dp.asks = 0;
                if (now_us() - dp.asked > 2000000) dp.tell = true;   // introduced by the other side's request: send ours too, so the relay learns our LAN address and introduces us again with both (two players behind one router)
                char pub[32], lan[32];
                std::snprintf(pub, sizeof pub, "%s:%u", inet_ntoa(dp.pub.sin_addr), ntohs(dp.pub.sin_port));
                std::snprintf(lan, sizeof lan, "%s:%u", inet_ntoa(dp.lan.sin_addr), ntohs(dp.lan.sin_port));
                ANOTE("direct: introduced to %s (%s, LAN %s)", mac_str(m).c_str(), pub, lan);
            }
            return;
        }
    } else if (d[4] == T_RELAY) return;
    dispatch_packet(d[4], src, from, body, blen);
}

// LAN beacons: on Windows 255.255.255.255 goes out of one interface only (often a virtual adapter), and many Wi-Fi
// access points and phones drop it. So every up IPv4 interface's subnet broadcast (address | ~netmask) is sent to as
// well, refreshed every 10 s. PSPRECOMP_ADHOC_NOSUBNETCAST=1: only 255.255.255.255.
std::vector<uint32_t> lan_broadcasts() {   // network byte order
    static std::vector<uint32_t> cache; static int64_t at = -1;
    const int64_t t = now_us();
    if (at >= 0 && t - at < 10000000) return cache;
    at = t; cache.clear();
    if (ENV_HOT("PSPRECOMP_ADHOC_NOSUBNETCAST")) return cache;
#ifdef _WIN32
    SOCKET fd = socket(AF_INET, SOCK_DGRAM, 0);
    if (fd != INVALID_SOCKET) {
        INTERFACE_INFO info[32]; DWORD got = 0;
        if (WSAIoctl(fd, SIO_GET_INTERFACE_LIST, nullptr, 0, info, sizeof info, &got, nullptr, nullptr) == 0) {
            for (DWORD i = 0; i < got / sizeof(INTERFACE_INFO); i++) {
                const INTERFACE_INFO& f = info[i];
                if (!(f.iiFlags & IFF_UP) || (f.iiFlags & IFF_LOOPBACK)) continue;
                const uint32_t a = f.iiAddress.AddressIn.sin_addr.s_addr, m = f.iiNetmask.AddressIn.sin_addr.s_addr;
                if (!a || !m || m == 0xFFFFFFFFu) continue;
                cache.push_back(a | ~m);
            }
        }
        closesocket(fd);
    }
#else
    ifaddrs* ifs = nullptr;
    if (getifaddrs(&ifs) == 0) {
        for (ifaddrs* f = ifs; f; f = f->ifa_next) {
            if (!f->ifa_addr || f->ifa_addr->sa_family != AF_INET || !f->ifa_netmask) continue;
            if (!(f->ifa_flags & IFF_UP) || (f->ifa_flags & IFF_LOOPBACK)) continue;
            const uint32_t a = ((sockaddr_in*)f->ifa_addr)->sin_addr.s_addr, m = ((sockaddr_in*)f->ifa_netmask)->sin_addr.s_addr;
            if (!a || !m || m == 0xFFFFFFFFu) continue;
            cache.push_back(a | ~m);
        }
        freeifaddrs(ifs);
    }
#endif
    std::sort(cache.begin(), cache.end()); cache.erase(std::unique(cache.begin(), cache.end()), cache.end());
    static std::string shown;
    std::string now; for (uint32_t b : cache) { in_addr x; x.s_addr = b; now += " "; now += inet_ntoa(x); }
    if (now != shown) { shown = now; ANOTE("LAN broadcast addresses:%s", now.empty() ? " (none found; 255.255.255.255 only)" : now.c_str()); }
    return cache;
}

// ---- periodic work (network thread) ----
void send_beacons() {
    if (g_relay_mode && !g_relay_ok) return;
    std::vector<uint8_t> b(42, 0);
    std::memcpy(b.data(), g_nick, 31);
    std::memcpy(b.data() + 32, g_group, 8);
    b[40] = g_connected ? 1 : 0;
    b[41] = (uint8_t)g_local_fps;
    auto game_trailer = [&]() {
        if (g_game_len) { b.push_back('G'); b.push_back('D'); b.push_back(g_game_len); b.insert(b.end(), g_game_data, g_game_data + g_game_len); }
        if (!g_net_tag.empty()) { b.push_back('M'); b.push_back('T'); b.push_back((uint8_t)g_net_tag.size()); b.insert(b.end(), g_net_tag.begin(), g_net_tag.end()); }   // mod set (psp_adhoc_set_network_tag)
    };
    if (g_relay_mode) {   // one copy to the server; it fans it out to the room
        b.push_back(0);   // no gossip list
        game_trailer();
        send_raw(g_relay_addr, T_BEACON, b);
        return;
    }
    // gossip: addresses of the peers we hear directly (so everyone learns everyone)
    {
        std::vector<uint8_t> list;
        for (auto& [m, p] : g_peers) {
            if (list.size() >= 6 * 32) break;
            list.insert(list.end(), (const uint8_t*)&p.addr.sin_addr.s_addr, (const uint8_t*)&p.addr.sin_addr.s_addr + 4);
            list.insert(list.end(), (const uint8_t*)&p.addr.sin_port, (const uint8_t*)&p.addr.sin_port + 2);
        }
        b.push_back((uint8_t)(list.size() / 6));
        b.insert(b.end(), list.begin(), list.end());
    }
    game_trailer();
    std::vector<sockaddr_in> targets;
    // every peer we hear gets our beacon directly too: if only one direction's broadcast gets through, both still find
    // each other
    static const bool direct_beacon = !ENV_HOT("PSPRECOMP_ADHOC_NODIRECTBEACON");
    int64_t now = now_us();
    // The whole port range by broadcast (Wi-Fi sends those at its lowest rate, in everyone's air time) while nobody is
    // known, then every 5 s: a newcomer's own search finds us, and the known players get this beacon directly.
    static int64_t next_search = 0;
    const bool search = !direct_beacon || g_peers.empty() || now >= next_search;
    if (search) {
        next_search = now + 5000000;
        for (int i = 0; i < g_span; i++) {
            uint16_t port = (uint16_t)(g_base_port + i);
            sockaddr_in a{}; a.sin_family = AF_INET; a.sin_port = htons(port);
            if (port != g_my_port) { a.sin_addr.s_addr = htonl(INADDR_LOOPBACK); targets.push_back(a); }
            if (test_local()) continue;
            a.sin_addr.s_addr = htonl(INADDR_BROADCAST); targets.push_back(a);   // (our own port too: another machine has the same one)
            for (uint32_t bc : lan_broadcasts()) { a.sin_addr.s_addr = bc; targets.push_back(a); }
        }
        for (auto& a : g_extra_peers) targets.push_back(a);
    }
    if (direct_beacon) for (auto& [m, pe] : g_peers) if (pe.addr.sin_port && pe.addr.sin_addr.s_addr && !(search && pe.addr.sin_addr.s_addr == htonl(INADDR_LOOPBACK))) targets.push_back(pe.addr);
    for (auto it = g_gossip.begin(); it != g_gossip.end();) {
        if (it->second < now) { it = g_gossip.erase(it); continue; }
        sockaddr_in a{}; a.sin_family = AF_INET;
        a.sin_addr.s_addr = htonl((uint32_t)(it->first >> 16)); a.sin_port = htons((uint16_t)(it->first & 0xffff));
        targets.push_back(a);
        ++it;
    }
    for (auto& a : targets) send_raw(a, T_BEACON, b);
}

// ---- what the player is told about the network ----
// Carrier-grade NAT: a mobile / carrier network gives many customers one public address and its NAT never lets an unknown
// sender in, so the hole punch cannot work (T-Mobile: 172.56.0.0/13; shared address space: 100.64.0.0/10).
bool msg_old() { static const bool o = ENV_HOT("PSPRECOMP_ADHOC_MSG_OLD") != nullptr; return o; }
// Our address toward the relay (the route's source address; no packet is sent), for the LAN address in INTRO.
void lan_ip_find() {
    if (g_lan_ip) return;
    const int fd = (int)socket(AF_INET, SOCK_DGRAM, 0);
    if (fd < 0) return;
    if (connect(fd, (const sockaddr*)&g_relay_addr, sizeof g_relay_addr) == 0) {
        sockaddr_in me{}; socklen_t ml = sizeof me;
        if (getsockname(fd, (sockaddr*)&me, &ml) == 0) g_lan_ip = me.sin_addr.s_addr;
        if (const char* tl = ENV_HOT("PSPRECOMP_ADHOC_TEST_LANIP")) { in_addr ia{}; if (inet_pton(AF_INET, tl, &ia) == 1) g_lan_ip = ia.s_addr; }   // test aid: the LAN address to report (two copies on one machine: this machine's LAN IP against the relay's 127.0.0.1)
    }
    psp_plat::close_socket(fd);
}
bool ip_cgnat(uint32_t h) { return (h >> 22) == (0x64400000u >> 22) || (h >> 19) == (0xAC380000u >> 19); }   // 100.64.0.0/10, 172.56.0.0/13
bool ip_private(uint32_t h) { return (h >> 24) == 10 || (h >> 20) == (0xAC100000u >> 20) || (h >> 16) == 0xC0A8; }   // 10/8, 172.16/12, 192.168/16
// Test aid PSPRECOMP_ADHOC_FAKE_NAT=a.b.c.d: that address stands in for every introduced player's public address in the messages.
uint32_t fake_nat_ip() {
    static uint32_t ip = [] { const char* e = ENV_HOT("PSPRECOMP_ADHOC_FAKE_NAT"); in_addr a{}; return e && inet_pton(AF_INET, e, &a) == 1 ? ntohl(a.s_addr) : 0u; }();
    return ip;
}
// "Ender's network (mobile / carrier-grade NAT) blocks a direct connection" for a failed punch; empty = no known cause.
std::string nat_cause(const Direct& dp, const char* who) {
    const uint32_t pub = fake_nat_ip() ? fake_nat_ip() : ntohl(dp.pub.sin_addr.s_addr), lan = ntohl(dp.lan.sin_addr.s_addr);
    const uint32_t mine = ntohl(g_lan_ip);
    if (mine && ip_cgnat(mine)) return "Your network blocks a direct connection";
    if (pub && ip_cgnat(pub)) return std::string(who) + "'s network blocks a direct connection";
    if (pub && ip_private(pub)) return std::string(who) + "'s network blocks a direct connection";
    if (pub && !ip_private(pub) && (lan >> 24) == 10 && lan != pub) return std::string(who) + "'s network blocks a direct connection";
    return "";
}
// The Network Delay tip for a slow path (ping over 120 ms): what the setting is and what this ping needs.
std::string delay_tip(int ping, int jitter) {
    const int need = psp_netplay_delay_for(ping, std::max(0, jitter));
    char b[200];
    if (psp_netplay_rollback()) return "Rollback netcode active";
    const int set = psp_netplay_delay_setting();
    if (set == PSP_NETPLAY_AUTO_DELAY) std::snprintf(b, sizeof b, "Auto Network Delay: %d frames", psp_netplay_input_delay());
    else std::snprintf(b, sizeof b, "Network Delay is %d; this ping needs %d", set, need);
    return b;
}

// What the player is told about the connection to each other player of the group: direct (LAN, or a punched Internet
// path) or through the relay and why; told again when it switches. Called once a second from net_check (g_mu held).
void conn_toasts(int64_t t) {
    for (auto& [mac, p] : g_peers) {
        if (!same_group(mac)) continue;
        ConnTold& ct = g_conn_told[mac];
        if (!ct.since) ct.since = t;
        const char* who = p.nick[0] ? p.nick : "a player";
        const std::string id = mac_str(mac);
        auto pit = g_ping.find(mac);
        const double ping = pit != g_ping.end() && pit->second.ever ? pit->second.srtt_ms : -1;
        char pg[32] = ""; if (ping >= 0) std::snprintf(pg, sizeof pg, ", ping %d ms", (int)ping);
        if (!g_relay_mode) {   // LAN: every player is reached directly
            if (ct.mode != 1 && (ping >= 0 || t - ct.since > 3000000)) { ct.mode = 1; psp_net_notice(("conn:" + id).c_str(), 1, "Connected directly to %s (LAN%s)", who, pg); }
            continue;
        }
        auto dit = g_direct.find(mac);
        Direct* dp = dit == g_direct.end() ? nullptr : &dit->second;
        if (dp && dp->state == 2) {
            if (ct.mode != 1 && (ping >= 0 || t - dp->up_at > 2500000)) {
                ct.mode = 1;
                const bool lan = dp->active.sin_addr.s_addr == dp->lan.sin_addr.s_addr && dp->lan.sin_addr.s_addr && dp->lan.sin_addr.s_addr != dp->pub.sin_addr.s_addr;
                psp_net_notice(("conn:" + id).c_str(), 1, "Connected directly to %s (%s%s)", who, lan ? "same network" : "Internet", pg);
            }
            continue;
        }
        std::string why;
        if (g_direct_off) why = "direct connections are turned off";
        else if (g_relay_ok && g_relay_version < 2) why = "server too old for direct connections";
        else if (dp && !dp->reason.empty()) why = dp->reason;
        else if (ct.mode == 0 && t - ct.since > 25000000) why = "no introduction from the server (peer in LAN mode / old version?)";
        if (!why.empty() && ct.mode != 2 && t - ct.since > 1000000) {
            if (msg_old()) { ct.mode = 2; psp_net_notice(("conn:" + id).c_str(), 1, "Playing via relay with %s: %s", who, why.c_str()); continue; }
            if (ping < 0 && t - ct.since < 4000000) continue;   // a second more for the ping through the relay
            ct.mode = 2;
            std::string cause = dp && dp->state == 0 && dp->started ? nat_cause(*dp, who) : "";
            if (cause.empty()) cause = std::string("No direct connection to ") + who + ": " + why + ".";
            else cause += ".";
            const int jit = pit != g_ping.end() ? (int)(pit->second.var_ms + 0.5) : 0;
            std::string m = std::string("Playing through the relay with ") + who + (ping >= 0 ? std::string(" (ping ") + std::to_string((int)ping) + " ms)" : "") + "\n" + cause + "\nThe relay adds ping.";
            if (ping > 120 && !psp_netplay_rollback()) m += "\n" + delay_tip((int)ping, jit);
            psp_net_notice(("conn:" + id).c_str(), 60, "%s", m.c_str());
        }
    }
    for (auto it = g_conn_told.begin(); it != g_conn_told.end();)
        if (!g_peers.count(it->first) || !same_group(it->first)) it = g_conn_told.erase(it); else ++it;
}

// Once a second (network thread, g_mu held): pings to the players in our group, and what the player is told about network trouble.
void net_check(int64_t t) {
    // the party server
    if (g_relay_mode && g_ctl_init && !g_relay_ok && t - g_ctl_init_at > 6000000)
        psp_net_notice("server", 30, "No answer from the server %s. Check your internet connection or the server setting.", g_cfg_server.c_str());
    if (g_relay_mode && g_relay_ok && g_relay_last_rx && t - g_relay_last_rx > 6000000)
        psp_net_notice("server_lost", 30, "Lost the connection to the server (nothing for %d s)", (int)((t - g_relay_last_rx) / 1000000));
    if (!g_connected) { g_ping.clear(); g_direct.clear(); g_conn_told.clear(); return; }
    for (auto it = g_direct.begin(); it != g_direct.end();)   // players who left
        if (!g_peers.count(it->first) || !same_group(it->first)) it = g_direct.erase(it); else ++it;
    conn_toasts(t);
    for (auto it = g_ping.begin(); it != g_ping.end();)   // forget players who left the group
        if (!g_peers.count(it->first) || !same_group(it->first)) it = g_ping.erase(it); else ++it;
    for (auto& [mac, p] : g_peers) {
        if (!same_group(mac)) continue;
        const char* who = p.nick[0] ? p.nick : "a player";
        const std::string id = mac_str(mac);
        if (t - p.last_seen > 2500000)
            psp_net_notice(("silent:" + id).c_str(), 15, "Connection to %s dropped out for %d s", who, (int)((t - p.last_seen) / 1000000));
        PingStat& st = g_ping[mac];
        for (auto o = st.outstanding.begin(); o != st.outstanding.end();)   // unanswered for 2 s: lost
            if (t - o->second > 2000000) {
                if (st.ever) { st.window.push_back(false); if (st.window.size() > 20) st.window.pop_front(); }
                o = st.outstanding.erase(o);
            } else ++o;
        std::vector<uint8_t> b(mac.begin(), mac.end());
        put16(b, PING_PORT); put16(b, PING_PORT);
        b.push_back(0); put32(b, ++st.seq);
        for (int i = 0; i < 8; i++) b.push_back(0);
        st.outstanding[st.seq] = t; if (st.ever) st.asked++;   // (counted once the player has answered a first time)
        send_to_mac(mac, T_PDP, b);
        if (!st.ever) continue;
        if (msg_old()) st.high = st.srtt_ms > 150 ? st.high + 1 : 0;
        if (msg_old()) { if (st.high >= 3) psp_net_notice(("lat:" + id).c_str(), 30, "Network: high latency to %s: %d ms", who, (int)st.srtt_ms); }
        else {   // over 120 ms for 3 s: the ping, which path it takes, and the Network Delay tip
            st.high = st.srtt_ms > 120 ? st.high + 1 : 0;
            if (st.high >= 3 && !psp_netplay_rollback()) {
                auto dit = g_direct.find(mac);
                const bool direct = !g_relay_mode || (dit != g_direct.end() && dit->second.state == 2);
                const std::string tip = delay_tip((int)st.srtt_ms, (int)(st.var_ms + 0.5));
                psp_net_notice(("lat:" + id).c_str(), 45, "Ping to %s is %d ms (%s): expect input lag\n%s",
                               who, (int)st.srtt_ms, direct ? "direct" : g_relay_mode ? "through the relay" : "LAN", tip.c_str());
            }
        }
        if (st.window.size() >= 10) {
            int lost = 0;
            for (bool ok : st.window) lost += !ok;
            const int pct = lost * 100 / (int)st.window.size();
            if (pct >= (psp_netplay_rollback() ? 40 : 15)) psp_net_notice(("loss:" + id).c_str(), 30, "Unstable connection to %s: %d%% of packets lost", who, pct);   // (rollback sends every pad several times: the fight's own notices say when loss hurts)
        }
    }
}

// Internet mode: ask the relay to introduce us to the others, one at a time (several at once would be dropped but for the
// first). No answer: again after 1.5 s, from the fourth time on every 15 s. A hole punch that found no path is tried
// again after 15 s, 30 s, 1, 2 and 4 minutes, then every 5 minutes, and never during a fight. Caller holds g_mu.
void ask_introductions(int64_t t) {
    if (t < g_intro_next || !g_connected || !g_relay_mode || !g_relay_ok || g_relay_version < 2 || g_direct_off) return;
    const bool battle = psp_netplay_in_battle();
    const Mac* who = nullptr; Direct* best = nullptr;
    for (auto& [mac, p] : g_peers) {
        if (!same_group(mac)) continue;
        Direct& dp = g_direct[mac];
        static const bool tell_late = ENV_HOT("PSPRECOMP_ADHOC_TEST_TELL_LATE") != nullptr;   // test aid: this copy never asks, and tells its LAN address only once the path is up
        if (tell_late && dp.state != 2) continue;
        if (dp.state == 2 ? !dp.tell : !(dp.tell || (dp.state == 0 && t >= dp.retry && !(battle && dp.fails)))) continue;
        if (!best || dp.asked < best->asked) { best = &dp; who = &mac; }
    }
    if (!best) return;
    lan_ip_find();
    g_intro_next = t + 300000;
    best->asked = t; best->tell = false; if (best->state != 2) best->asks++;
    best->retry = t + (best->asks < 4 ? 1500000 : 15000000);
    std::vector<uint8_t> b{RO_INTRO};
    b.insert(b.end(), who->begin(), who->end());
    const uint8_t* ip = (const uint8_t*)&g_lan_ip;
    b.insert(b.end(), ip, ip + 4);
    put16(b, (uint16_t)g_my_port);
    send_raw(g_relay_addr, T_RELAY, b);
}

void periodic() {
    int64_t t = now_us();
    std::lock_guard<std::mutex> lk(g_mu);
    // expire peers
    for (auto it = g_peers.begin(); it != g_peers.end();) {
        if (t - it->second.last_seen > peer_expiry_us() && !peers_held()) {
            ANOTE("peer %s left", mac_str(it->first).c_str());
            if (g_connected && same_group(it->first))
                psp_net_notice(("left:" + mac_str(it->first)).c_str(), 10, "%s left (nothing received for %d s)", it->second.nick[0] ? it->second.nick : "A player", (int)(peer_expiry_us() / 1000000));
            it = g_peers.erase(it);
        } else ++it;
    }
    if (g_scan_due && t >= g_scan_due) { g_scan_due = 0; queue_ctl(CTL_SCAN, 0); }
    if (t >= g_next_net_check) { g_next_net_check = t + 1000000; net_check(t); }
    ask_introductions(t);
    for (auto& [mac, dp] : g_direct) {   // punch while trying, keep the path (and the routers' mappings) alive once up
        if (dp.state == 0 || t < dp.next_punch) continue;
        if (dp.state == 1 && t - dp.started > 8000000) {
            char pub[32], lan[32];
            std::snprintf(pub, sizeof pub, "%s:%u", inet_ntoa(dp.pub.sin_addr), ntohs(dp.pub.sin_port));
            std::snprintf(lan, sizeof lan, "%s:%u", inet_ntoa(dp.lan.sin_addr), ntohs(dp.lan.sin_port));
            (void)lan; dp.reason = std::string("no reply from ") + pub + " in 8 s (NAT/firewall, yours or theirs)";
            ANOTE("direct: no answer from %s; staying on the relay", mac_str(mac).c_str());
            dp.state = 0; dp.tell = false;
            dp.retry = t + std::min<int64_t>(300000000, 15000000ll << std::min(dp.fails++, 5));
            continue;
        }
        if (dp.state == 2 && t - dp.last_rx > 3000000) {
            dp.reason = "direct path silent for 3 s (NAT mapping dropped?)";
            ANOTE("direct: path to %s went quiet; back to the relay", mac_str(mac).c_str());
            dp.state = 0; dp.retry = dp.asked + 15000000;
            continue;
        }
        dp.next_punch = t + (dp.state == 1 ? 100000 : t - dp.up_at < 400000 ? 40000 : 500000);   // (just up: several, so that one lost punch does not leave the other side deaf)
        std::vector<uint8_t> b(mac.begin(), mac.end());
        if (dp.state == 2) {
            send_raw(dp.active, T_PUNCH, b);
            static const bool lanpref_old = ENV_HOT("PSPRECOMP_ADHOC_LANPREF_OLD") != nullptr;
            if (!lanpref_old && dp.lan.sin_port && dp.lan.sin_addr.s_addr && dp.lan.sin_addr.s_addr != dp.pub.sin_addr.s_addr
                && (dp.active.sin_addr.s_addr != dp.lan.sin_addr.s_addr || dp.active.sin_port != dp.lan.sin_port)) send_raw(dp.lan, T_PUNCH, b);   // (the LAN path, see T_PUNCH)
        } else {
            if (dp.pub.sin_port) send_raw(dp.pub, T_PUNCH, b);
            if (dp.lan.sin_port && dp.lan.sin_addr.s_addr && dp.lan.sin_addr.s_addr != dp.pub.sin_addr.s_addr) send_raw(dp.lan, T_PUNCH, b);
            // A NAT that gives every destination its own port (symmetric) maps the other side to a port the relay never
            // saw. Routers usually hand those out in sequence, so after the first 1.5 s the punches also go to the
            // ports next to the reported one (a few per round).
            if (dp.pub.sin_port && t - dp.started > 1500000) {
                static const int offs[] = {1, 2, 3, 4, 5, 6, 7, 8, -1, -2, -3, -4, 9, 10, 11, 12, 13, 14, 15, 16};
                for (int k = 0; k < 4; k++) {
                    const int o = offs[(dp.sweep * 4 + k) % (sizeof offs / sizeof offs[0])];
                    const int port = (int)ntohs(dp.pub.sin_port) + o;
                    if (port < 1024 || port > 65535) continue;
                    sockaddr_in a = dp.pub; a.sin_port = htons((uint16_t)port);
                    send_raw(a, T_PUNCH, b);
                }
                dp.sweep++;
            }
        }
    }
    for (auto it = g_reasm.begin(); it != g_reasm.end();)   // drop half-received messages
        if (t - it->second.first > 3000000) it = g_reasm.erase(it); else ++it;
    // matching timers
    for (auto& [id, m] : g_match) {
        if (!m.started) continue;
        if ((m.mode == 1 || m.mode == 3) && t >= m.next_hello) {
            m.last_hello = t;
            m.next_hello = t + std::clamp<int64_t>(m.hello_us, 200000, t < m.fast_until || hello_old() || group_loses_packets() ? HELLO_US : HELLO_CALM_US);
            if (g_connected) match_send(m, everyone(), MO_HELLO, m.hello_opt);
        }
        for (auto it = m.greet.begin(); it != m.greet.end();) {
            auto& [left, due] = it->second;
            if (left > 0 && t >= due) { left--; due = t + HELLO_US; if (same_group(it->first)) match_send(m, it->first, MO_HELLO, m.hello_opt); }
            if (left <= 0) it = m.greet.erase(it); else ++it;
        }
        if (t >= m.next_ping) {
            // Keep-alive to every peer we have a request or a link with. A pending request stays until it is accepted
            // or cancelled, as on a PSP, so both sides ping it too; extra = 1 marks "I hold you as pending".
            m.next_ping = t + 1000000;
            // Pending requests are pinged too: a room's host (Group Battle) leaves a join request open until it starts the
            // battle, and without traffic both sides dropped the request after the 6 s timeout below.
            for (auto& [mac, p] : m.peers)
                if (p.s != MPeer::HELLO) match_send(m, mac, MO_PING, {}, p.s == MPeer::ESTAB ? 0 : 1);
        }
        // Retransmits of the one-shot messages (the PSP library does the same), and abandoning what never completes.
        if (match_rel() && !peers_held()) {
            for (auto it = m.peers.begin(); it != m.peers.end();) {
                MPeer& p = it->second;
                bool gone = false;
                if (p.s == MPeer::REQ_OF && !p.heard && t - p.tx_at >= MATCH_REXMT_US && p.tries < MATCH_JOIN_TRIES) {
                    p.tx_at = t; p.tries++;
                    match_send(m, it->first, MO_JOIN, p.joinopt);
                } else if (p.s == MPeer::ACCEPTED) {
                    if (t - p.state_at > MATCH_ACCEPT_TIMEOUT_US) {   // the guest never became established: drop it as the PSP's matching time-out does
                        MLOG(m, "accept timeout: %s did not establish within %d s (%d accept retransmits): abandoned", mac_str(it->first).c_str(), (int)(MATCH_ACCEPT_TIMEOUT_US / 1000000), p.tries);
                        match_send(m, it->first, MO_CANCEL, {});
                        queue_match(m, M_CANCEL, it->first, {});   // the event of a cancelled request (the game's room app has a path for it: member gone, room goes on)
                        gone = true;
                    } else if (t - p.tx_at >= MATCH_REXMT_US) {
                        p.tx_at = t; p.tries++;
                        match_send(m, it->first, MO_ACCEPT, p.acc);
                    }
                }
                if (gone) { const Mac k = it->first; ++it; match_remove_peer(m, k); } else ++it;
            }
            for (size_t i = 0; i < m.outq.size();) {
                OutData& o = m.outq[i];
                auto pit = m.peers.find(o.mac);
                if (pit == m.peers.end() || pit->second.s != MPeer::ESTAB) { m.outq.erase(m.outq.begin() + i); continue; }
                if (t - o.first > MATCH_DATA_TIMEOUT_US) {
                    const Mac k = o.mac; const uint32_t id = o.id; const int tr = o.tries;
                    MLOG(m, "data %u to %s not acknowledged after %d tries: data timeout, peer abandoned", id, mac_str(k).c_str(), tr + 1);
                    queue_match(m, M_DATA_TIMEOUT, k, {});
                    queue_match(m, M_TIMEOUT, k, {});
                    match_remove_peer(m, k);   // (erases the queue entries of k: restart the scan)
                    i = 0; continue;
                }
                if (t >= o.next) {
                    o.tries++; o.next = t + MATCH_REXMT_US;
                    if (o.tries <= 3 || o.tries % 5 == 0) MLOG(m, "data %u to %s retransmit %d", o.id, mac_str(o.mac).c_str(), o.tries);
                    if (!data_dropped(o.id, o.tries)) match_send(m, o.mac, MO_DATA, o.d, o.id);
                }
                i++;
            }
        }
        for (auto it = m.peers.begin(); it != m.peers.end();) {
            const Mac k = it->first; const bool tell = it->second.left_at && leave_due(m, it->second, t); ++it;
            if (tell) { MLOG(m, "the leave of %s is told now", mac_str(k).c_str()); leave_tell(m, k); }
        }
        const int64_t timeout = match_silence_us();  // the game's ping_delay is far longer than a LAN needs
        for (auto it = m.peers.begin(); it != m.peers.end();) {
            MPeer& p = it->second;
            bool drop = false;
            if (p.s == MPeer::HELLO) drop = t - p.last_seen > match_silence_us();  // host vanished
            else if (p.s != MPeer::ESTAB) {
                // A join request waiting for the host's answer (Group Battle: the host takes everyone in at once, often
                // long after they asked) sends nothing while it waits: it is dropped only when the player itself is
                // gone (its beacons stop), not after the established peers' silence timeout.
                drop = !g_peers.count(it->first);
                // The player vanished with our request (or its request to us) still open: tell the game the way an
                // explicit cancel does, or it can wait forever (white lobby screen).
                // PSPRECOMP_ADHOC_PENDINGDROP_EVENT=0: no event.
                static const bool quiet = ENV_HOT("PSPRECOMP_ADHOC_PENDINGDROP_EVENT") && std::atoi(ENV_HOT("PSPRECOMP_ADHOC_PENDINGDROP_EVENT")) == 0;
                if (drop && !quiet) {
                    ANOTE("matching %d: pending peer %s vanished (state %d): sending %s", m.id, mac_str(it->first).c_str(), (int)p.s, p.s == MPeer::REQ_OF ? "deny" : "cancel");
                    queue_match(m, p.s == MPeer::REQ_OF ? M_DENY : M_CANCEL, it->first, {});
                }
            } else if (t - p.last_seen > timeout && !peers_held()) {
                MLOG(m, "timeout: %s silent for %lld ms (state %d)", mac_str(it->first).c_str(), (long long)((t - p.last_seen) / 1000), (int)p.s);
                if (p.s == MPeer::ESTAB) queue_match(m, M_TIMEOUT, it->first, {});
                drop = true;
            }
            if (drop) { const Mac k = it->first; it = m.peers.erase(it); m.outq.erase(std::remove_if(m.outq.begin(), m.outq.end(), [&](const OutData& o) { return o.mac == k; }), m.outq.end()); } else ++it;
        }
    }
    // ptp
    for (auto& [id, p] : g_ptp) {
        if (p.s == Ptp::SYN_SENT && t - p.last_syn > p.rexmt_us) {
            if (++p.retries > std::max(p.rexmt_cnt, 5)) { p.s = Ptp::REFUSED; continue; }
            p.last_syn = t;
            ptp_send_pkt(p, P_SYN, p.cid, 0);
        }
        if (p.s == Ptp::ESTAB) {
            uint32_t sent = p.snd_next - p.snd_una;
            if (!p.sendq.empty() && t - p.last_progress > p.rexmt_us) {
                p.snd_next = p.snd_una; sent = 0; p.last_progress = t;  // go back N
            }
            const uint32_t window = 32 * 1200;
            while (sent < p.sendq.size() && sent < window) {
                size_t n = std::min<size_t>(1200, p.sendq.size() - sent);
                std::vector<uint8_t> chunk(n);
                for (size_t i = 0; i < n; i++) chunk[i] = p.sendq[sent + i];
                ptp_send_pkt(p, P_DATA, p.snd_una + sent, 0, chunk.data(), n);
                sent += (uint32_t)n;
            }
            p.snd_next = p.snd_una + sent;
        }
    }
}

void apply_pending_config();
void relay_service();
void send_bye() { if (g_relay_mode && g_relay_ok) send_raw(g_relay_addr, T_RELAY, std::vector<uint8_t>(1, RO_BYE)); }   // caller holds g_mu

// Outside Communications mode the player is in nobody's room, sends nothing and the thread does not run. Returns true
// when it slept. Settings changed meanwhile are applied after it.
bool park() {
    std::unique_lock<std::mutex> lk(g_mu);
    if (!g_idle_since || now_us() - g_idle_since < PARK_US) return false;
    send_bye();
    g_relay_ok = false; g_relay_players = 0;
    g_peers.clear(); g_gossip.clear();
    g_parked = true;
    ANOTE("Communications mode was left: the network sleeps");
#ifdef __ANDROID__
    lk.unlock();
    psp_android_wifi_multicast_lock(false); psp_android_wifi_low_latency_lock(false);
    lk.lock();
#endif
    g_wake.wait(lk, [] { return g_stop.load() || !g_idle_since; });
    g_parked = false;
    g_relay_hello_next = g_relay_resolve_next = g_relay_resolve_wait = 0;
#ifdef __ANDROID__
    lk.unlock();
    psp_android_wifi_multicast_lock(true); psp_android_wifi_low_latency_lock(true);
#endif
    return true;
}
// The process ends (main thread; a stopped game thread may still hold the lock): the others see this player leave at once instead of 8 s later.
void leave_at_quit() {
    std::unique_lock<std::mutex> lk(g_mu, std::try_to_lock);
    for (int i = 0; !lk.owns_lock() && i < 50; i++) { std::this_thread::sleep_for(std::chrono::milliseconds(1)); (void)lk.try_lock(); }
    if (!lk.owns_lock()) return;
    send_bye();
    g_stop = true;   // no new HELLO
    g_wake.notify_all();
}

void net_thread() {
    load_lag_cfg();
    int64_t next_beacon = 0, next_tick = 0;
    uint8_t buf[65536];
    while (!g_stop.load()) {
        pollfd pfd{}; pfd.fd = g_sock; pfd.events = POLLIN;
        int wait_ms = 5;
        if (!g_delayed.empty()) wait_ms = (int)std::clamp<int64_t>((g_delayed.front().due - now_us()) / 1000, 0, 5);
        int r = psp_plat::poll_(&pfd, 1, wait_ms);
        if (r > 0 && (pfd.revents & POLLIN)) {
            for (int i = 0; i < 64; i++) {
                sockaddr_in from{}; socklen_t fl = sizeof from;
                ssize_t n = recvfrom(g_sock, reinterpret_cast<char*>(buf), (int)sizeof buf, psp_plat::kMsgDontWait, (sockaddr*)&from, &fl);
                if (n <= 0) break;
                if (test_dropping()) continue;
                on_packet(buf, (size_t)n, from);
            }
        }
        flush_delayed();
        int64_t t = now_us();
        if (t >= next_beacon || (t >= next_beacon - 400000 && g_beacon_now)) {
            next_beacon = t + 500000; g_beacon_now = false;
            std::lock_guard<std::mutex> lk(g_mu);
            send_beacons();
        }
        { static const char* sw = ENV_HOT("PSPRECOMP_ADHOC_TEST_TOLAN"); static int64_t sw_at = sw ? t + (int64_t)(std::atof(sw) * 1e6) : -1;   // test aid: Settings > Network = LAN after <s> seconds
          if (sw_at >= 0 && t >= sw_at) { sw_at = -1; psp_adhoc_configure(false, "", "", ""); } }
        if (t >= next_tick) {
            next_tick = t + 10000; apply_pending_config(); relay_service(); periodic();
            if (park()) {   // what the socket took in meanwhile is old
                for (int i = 0; i < 4096 && recvfrom(g_sock, reinterpret_cast<char*>(buf), (int)sizeof buf, psp_plat::kMsgDontWait, nullptr, nullptr) > 0; i++) {}
                g_delayed.clear(); next_beacon = 0; next_tick = 0;
            }
        }
    }
}

void load_cfg_from_env() {
    std::call_once(g_cfg_once, [] {
        const char* m = ENV_HOT("PSPRECOMP_ADHOC_MODE");
        const char* pe = ENV_HOT("PSPRECOMP_ADHOC_PEERS");
        if (m && *m) g_relay_mode = !(m[0] == 'l' || m[0] == 'L');   // "lan" / "internet"
        else if (pe && *pe) g_relay_mode = false;                    // listing peers means a direct (LAN) setup
        if (const char* sv = ENV_HOT("PSPRECOMP_ADHOC_SERVER")) if (*sv) g_cfg_server = sv;
        if (const char* r = ENV_HOT("PSPRECOMP_ADHOC_ROOM")) g_cfg_room = r;
        if (pe) g_cfg_peers = pe;
    });
}

std::vector<sockaddr_in> parse_peers_list(const std::string& str);

// Network thread: applies a configuration change made from the settings menu.
void apply_pending_config() {
    std::string peers; bool relay;
    {
        std::lock_guard<std::mutex> lk(g_mu);
        if (!g_cfg_dirty) return;
        g_cfg_dirty = false;
        peers = g_cfg_peers; relay = g_relay_mode;
        if (g_relay_ok) send_raw(g_relay_addr, T_RELAY, std::vector<uint8_t>(1, RO_BYE));   // tell the old server we are leaving
        g_peers.clear(); g_gossip.clear(); g_extra_peers.clear();
        g_relay_resolved = g_relay_resolve_failed = g_relay_ok = false;
        g_relay_cookie = 0; g_relay_players = 0; g_relay_hello_next = g_relay_resolve_next = g_relay_resolve_wait = 0;
        for (auto& [id, m] : g_match) m.peers.clear();
        ANOTE("network: %s%s", relay ? "Internet via " : "LAN", relay ? g_cfg_server.c_str() : "");
    }
    // Internet -> LAN: an Internet-mode socket is bound to a port the OS picked, but LAN beacons go only to the
    // well-known ports g_base_port.., so nobody would hear each other. The socket is bound again to the first free
    // well-known port. PSPRECOMP_ADHOC_NOREBIND=1: no rebind.
    if (!relay && g_sock >= 0 && (g_my_port < g_base_port || g_my_port >= g_base_port + g_span) && !ENV_HOT("PSPRECOMP_ADHOC_NOREBIND")) {
        const int ns = (int)socket(AF_INET, SOCK_DGRAM, 0);
        uint16_t np = 0;
        if (ns >= 0) {
            int one = 1;
            setsockopt(ns, SOL_SOCKET, SO_BROADCAST, PSP_SOCKOPT_CAST(&one), sizeof one);
            psp_plat::set_nonblocking(ns);
            for (int i = 0; i < g_span && !np; i++) {
                sockaddr_in a{}; a.sin_family = AF_INET; a.sin_addr.s_addr = htonl(INADDR_ANY); a.sin_port = htons((uint16_t)(g_base_port + i));
                if (bind(ns, (sockaddr*)&a, sizeof a) == 0) np = (uint16_t)(g_base_port + i);
            }
        }
        if (np) {
            int old;
            { std::lock_guard<std::mutex> lk(g_mu); old = g_sock; g_sock = ns; ANOTE("LAN: socket moved from UDP %u to %u (the LAN ports %d-%d)", g_my_port, np, g_base_port, g_base_port + g_span - 1); g_my_port = np; }
            psp_plat::close_socket(old);
        } else {
            if (ns >= 0) psp_plat::close_socket(ns);
            ANOTE("LAN: could not bind any of UDP %d-%d; staying on %u (other players will not find this one by broadcast)", g_base_port, g_base_port + g_span - 1, g_my_port);
        }
    }
    std::vector<sockaddr_in> ps;
    if (!relay && !peers.empty()) ps = parse_peers_list(peers);   // DNS lookups happen without the lock
    psp_upnp_port(relay ? 0 : (uint16_t)g_my_port);
    std::lock_guard<std::mutex> lk(g_mu);
    if (!g_relay_mode) g_extra_peers = ps;
}

// The address of the relay server. A name is looked up in a thread of its own: that can take many seconds, and the
// network thread carries the packets of a fight. A numeric address is there at once.
void look_up_relay(const std::string& server) {
    std::string host = server, port = "27500";
    const size_t c = server.rfind(':');
    if (c != std::string::npos) { host = server.substr(0, c); port = server.substr(c + 1); }
    auto look = [=](int flags) {
        addrinfo hints{}; hints.ai_family = AF_INET; hints.ai_socktype = SOCK_DGRAM; hints.ai_flags = flags;
        addrinfo* res = nullptr;
        const int rc = getaddrinfo(host.c_str(), port.c_str(), &hints, &res);
        const bool ok = rc == 0 && res;
        if (!ok && (flags & AI_NUMERICHOST)) return false;
        std::lock_guard<std::mutex> lk(g_mu);
        if (g_dns_for == server) g_dns_for.clear();
        const bool wanted = server == g_cfg_server;   // false: the setting was changed meanwhile
        if (wanted && ok) {
            const sockaddr_in a = *(const sockaddr_in*)res->ai_addr;
            if (!g_relay_resolved || (!g_relay_ok && (a.sin_addr.s_addr != g_relay_addr.sin_addr.s_addr || a.sin_port != g_relay_addr.sin_port))) {   // (a late answer does not take a server away that answers again)
                g_relay_addr = a; g_relay_ok = false; g_relay_cookie = 0; g_relay_hello_next = 0;
                ANOTE("relay %s is %s:%u", host.c_str(), inet_ntoa(a.sin_addr), ntohs(a.sin_port));
            }
            g_relay_resolved = true; g_relay_resolve_failed = false;
            g_relay_host_shown = host;
        } else if (wanted) {
            if (!g_relay_resolve_failed) ANOTE("cannot look up %s: %s", host.c_str(), gai_strerror(rc));
            g_relay_resolve_failed = true;
        }
        if (res) freeaddrinfo(res);
        return true;
    };
    if (look(AI_NUMERICHOST)) return;
    {
        std::lock_guard<std::mutex> lk(g_mu);
        if (g_dns_for == server) return;   // the lookup before this one still waits for its answer
        g_dns_for = server;
    }
    std::thread([=] { look(0); }).detach();
}

// Network thread: keeps the registration with the relay server alive (lookup, hello, cookie). The name is looked up at the start and
// again while the server does not answer (its address may have changed): after 5, 10, then every 20 s.
void relay_service() {
    std::string server, room; bool need_resolve = false;
    const int64_t t = now_us();
    {
        std::lock_guard<std::mutex> lk(g_mu);
        if (!g_relay_mode) return;
        server = g_cfg_server; room = g_cfg_room;
        need_resolve = t >= g_relay_resolve_next && (!g_relay_resolved || (!g_relay_ok && t - g_relay_ok_at > 5000000));
        if (need_resolve) {
            g_relay_resolve_wait = std::clamp<int64_t>(g_relay_resolve_wait * 2, 5000000, 20000000);
            g_relay_resolve_next = t + g_relay_resolve_wait;
        }
    }
    if (need_resolve) look_up_relay(server);
    std::lock_guard<std::mutex> lk(g_mu);
    if (!g_relay_mode || !g_relay_resolved) return;
    if (g_relay_ok && t - g_relay_ok_at > 5000000) { g_relay_ok = false; ANOTE("relay stopped answering"); }
    if (t >= g_relay_hello_next) {
        g_relay_hello_next = t + 1000000;
        std::vector<uint8_t> h(1 + 32 + 8, 0);
        h[0] = RO_HELLO;
        std::memcpy(h.data() + 1, room.data(), std::min<size_t>(room.size(), 31));
        std::memcpy(h.data() + 33, &g_relay_cookie, 8);
        send_raw(g_relay_addr, T_RELAY, h);
    }
}

std::vector<sockaddr_in> parse_peers_list(const std::string& str) {
    std::vector<sockaddr_in> out;
    size_t pos = 0;
    while (pos < str.size()) {
        size_t e = str.find(',', pos);
        if (e == std::string::npos) e = str.size();
        std::string item = str.substr(pos, e - pos);
        pos = e + 1;
        if (item.empty()) continue;
        int port = -1;
        size_t c = item.rfind(':');
        std::string host = item;
        if (c != std::string::npos) { port = std::atoi(item.c_str() + c + 1); host = item.substr(0, c); }
        addrinfo hints{}; hints.ai_family = AF_INET; hints.ai_socktype = SOCK_DGRAM;
        addrinfo* res = nullptr;
        if (getaddrinfo(host.c_str(), nullptr, &hints, &res) != 0 || !res) {
            ANOTE("cannot resolve peer \"%s\"", host.c_str());
            continue;
        }
        sockaddr_in a = *(sockaddr_in*)res->ai_addr;
        freeaddrinfo(res);
        a.sin_family = AF_INET;
        if (port > 0) { a.sin_port = htons((uint16_t)port); out.push_back(a); }
        else for (int i = 0; i < g_span; i++) { a.sin_port = htons((uint16_t)(g_base_port + i)); out.push_back(a); }
        ANOTE("extra peer %s%s", host.c_str(), port > 0 ? "" : " (ports scan)");
    }
    return out;
}

// ---- the MAC of this installation ----
// The game knows a player's Friend Card by the MAC and by a number it makes anew whenever the MAC differs from the one in the save. With another MAC
// at every start friends collect copies of one player until other cards are overwritten. So a random MAC is kept in the file net_identity next to
// settings.ini, with a hash of the machine: a game folder copied to another machine gets its own (the server throws out the older of two players with
// one MAC). Not taken from the save: people share save files.
Mac random_mac() {   // locally administered. (A host-name hash collides: every Steam Deck is called "steamdeck")
    std::random_device rd;
    const uint32_t r1 = rd(), r2 = rd();
    return Mac{0x02, (uint8_t)(r1 >> 24), (uint8_t)(r1 >> 16), (uint8_t)(r1 >> 8), (uint8_t)r1, (uint8_t)r2};
}
uint64_t machine_hash() {   // 0 = this machine cannot be told from another one
    std::string id;
#ifdef _WIN32
    char win[MAX_PATH] = {}, name[128] = {}; DWORD serial = 0, n = sizeof name;
    if (GetWindowsDirectoryA(win, sizeof win) && GetVolumeInformationA(std::string(win, 3).c_str(), nullptr, 0, &serial, nullptr, nullptr, nullptr, 0) && GetComputerNameA(name, &n))
        id = std::to_string(serial) + " " + name;
#elif defined(__ANDROID__)
    id = psp_android_device_id();
#elif defined(__linux__)
    for (const char* f : {"/etc/machine-id", "/var/lib/dbus/machine-id"}) if (id.empty()) { std::ifstream in(f); std::getline(in, id); }
#endif
    if (id.empty()) return 0;
    uint64_t h = 0xCBF29CE484222325ull;
    for (unsigned char c : "psprecomp net " + id) h = (h ^ c) * 0x100000001B3ull;
    return h ? h : 1;
}
bool claim_mac(const Mac& m) {   // held until the process ends; false: another running copy on this machine has it
#ifdef _WIN32
    const HANDLE h = CreateMutexA(nullptr, FALSE, ("Global\\psprecomp-net-" + mac_str(m)).c_str());
    if (h && GetLastError() != ERROR_ALREADY_EXISTS) return true;
    if (h) CloseHandle(h);
    return false;
#elif defined(__linux__)   // a socket name in the abstract namespace: no file, gone with the process
    const std::string name = "psprecomp-net-" + mac_str(m);
    sockaddr_un a{}; a.sun_family = AF_UNIX;
    std::memcpy(a.sun_path + 1, name.data(), name.size());
    const int fd = ::socket(AF_UNIX, SOCK_DGRAM | SOCK_CLOEXEC, 0);
    if (fd >= 0 && ::bind(fd, (const sockaddr*)&a, (socklen_t)(offsetof(sockaddr_un, sun_path) + 1 + name.size())) == 0) return true;
    if (fd >= 0) ::close(fd);
    return false;
#else
    (void)m; return false;
#endif
}
Mac own_mac() {
    const uint64_t host = machine_hash();
    if (!host) return random_mac();
    const char* e = std::getenv("PSPRECOMP_SETTINGS");
    const std::string s = e && *e ? e : "settings.ini";
    const size_t at = s.find_last_of("/\\") + 1;   // npos + 1 = 0
    const std::string path = s.compare(at, std::string::npos, "settings.ini") == 0 ? s.substr(0, at) + "net_identity" : s + ".net_identity";
    unsigned v[6]; unsigned long long saved = 0;
    Mac m{};
    bool have = false;
    if (FILE* f = std::fopen(path.c_str(), "rb")) {
        have = std::fscanf(f, "%2x:%2x:%2x:%2x:%2x:%2x %16llx", &v[0], &v[1], &v[2], &v[3], &v[4], &v[5], &saved) == 7 && saved == host && (v[0] & 3) == 2;
        std::fclose(f);
    }
    if (have) for (int i = 0; i < 6; i++) m[i] = (uint8_t)v[i];
    else {
        m = random_mac();
        if (FILE* f = std::fopen(path.c_str(), "wb")) { std::fprintf(f, "%s %016llx\n", mac_str(m).c_str(), (unsigned long long)host); std::fclose(f); }
        else ANOTE("cannot write %s: another MAC at the next start", path.c_str());
    }
    if (claim_mac(m)) return m;
    ANOTE("another running copy has this installation's MAC: a random one for this run");
    return random_mac();
}

// The virtual MAC and the nickname. The game asks for the MAC after every save load, also when nobody wants to play online: nothing is opened or sent here.
void ensure_mac() {
    static std::once_flag once;
    std::call_once(once, [] {
        const char* en = ENV_HOT("PSPRECOMP_ADHOC");
        if (en && en[0] == '0') { g_enabled = false; return; }
        const char* lg = ENV_HOT("PSPRECOMP_ADHOC_LOG");
        g_log = lg && (lg[0] == '1' || lg[0] == '2');
        g_trace = lg && lg[0] == '2';
        const char* mc = ENV_HOT("PSPRECOMP_ADHOC_MAC");
        unsigned m[6];
        Mac mac;
        if (mc && std::sscanf(mc, "%x:%x:%x:%x:%x:%x", &m[0], &m[1], &m[2], &m[3], &m[4], &m[5]) == 6)
            for (int i = 0; i < 6; i++) mac[i] = (uint8_t)m[i];
        else mac = own_mac();
        const char* nick = ENV_HOT("PSPRECOMP_ADHOC_NICK");
        std::lock_guard<std::mutex> lk(g_mu);
        g_mac = mac;
        std::snprintf(g_nick, sizeof g_nick, "%s", nick && *nick ? nick : (!g_game_nick.empty() ? g_game_nick.c_str() : "Player"));
        g_mac_known = true;
    });
}

// Starts the socket and thread on first use (Communications mode). Returns false when networking is off or failed.
bool ensure_net() {
    ensure_mac();
    static std::once_flag once;
    std::call_once(once, [] {
        if (!g_enabled) return;
        if (const char* dr = ENV_HOT("PSPRECOMP_ADHOC_DIRECT"); dr && dr[0] == '0') g_direct_off = true;
        if (const char* bp = ENV_HOT("PSPRECOMP_ADHOC_PORT")) g_base_port = std::atoi(bp);
        load_cfg_from_env();
        psp_plat::net_init();
        g_sock = (int)socket(AF_INET, SOCK_DGRAM, 0);
        if (g_sock < 0) { ANOTE("socket() failed; ad-hoc networking off"); g_off_reason = "Off: cannot open a socket (Android: INTERNET permission missing?)"; g_enabled = false; return; }
        int one = 1;
        setsockopt(g_sock, SOL_SOCKET, SO_BROADCAST, PSP_SOCKOPT_CAST(&one), sizeof one);
        psp_plat::set_nonblocking(g_sock);
#ifndef _WIN32
        fcntl(g_sock, F_SETFD, FD_CLOEXEC);   // "Restart now" (exec) must not leave the port taken
#endif
#ifdef __ANDROID__
        psp_android_wifi_multicast_lock(true);   // LAN broadcasts reach us (Wi-Fi power save filters them otherwise)
        psp_android_wifi_low_latency_lock(true);   // and the radio does not sleep between packets (jitter)
#endif
        if (const char* sp = ENV_HOT("PSPRECOMP_ADHOC_SPAN")) g_span = std::clamp(std::atoi(sp), 1, 64);
        for (int i = 0; i < g_span && !g_my_port; i++) {
            sockaddr_in a{}; a.sin_family = AF_INET; a.sin_addr.s_addr = htonl(INADDR_ANY);
            // Internet mode needs no well-known port (all traffic goes to the server): let the OS pick.
            a.sin_port = g_relay_mode ? 0 : htons((uint16_t)(g_base_port + i));
            if (bind(g_sock, (sockaddr*)&a, sizeof a) == 0) {
                sockaddr_in got{}; socklen_t gl = sizeof got;
                getsockname(g_sock, (sockaddr*)&got, &gl);
                g_my_port = ntohs(got.sin_port);
            }
        }
        if (const char* up = ENV_HOT("PSPRECOMP_ADHOC_UPNP"); up && up[0] == '1') psp_upnp_set_enabled(true);
        if (g_my_port) psp_upnp_port(g_relay_mode ? 0 : (uint16_t)g_my_port);   // direct (LAN) play only: Internet goes through the server
        if (!g_my_port) { ANOTE("could not bind UDP ports %d-%d; ad-hoc networking off", g_base_port, g_base_port + g_span - 1); psp_plat::close_socket(g_sock); g_sock = -1; g_off_reason = "Off: could not bind a UDP port"; g_enabled = false; return; }

        g_cfg_dirty = true;   // the network thread resolves the server / peers
        g_net_ready = true;
        ANOTE("ready: UDP %u, MAC %s, nick \"%s\", %s", g_my_port, mac_str(g_mac).c_str(), g_nick,
              g_relay_mode ? "Internet" : "LAN");
        psp_on_quit(leave_at_quit);
        g_thread = std::thread(net_thread);
        g_thread.detach();
    });
    return g_net_ready;
}

// ---- wait helper for blocking calls ----
// timeout_us == 0 means wait forever. pred is evaluated with g_mu held.
// Returns true when pred became true; false on timeout or shutdown.
bool wait_for(uint32_t timeout_us, const std::function<bool()>& pred) {
    int64_t end = timeout_us ? now_us() + timeout_us : 0;
    for (;;) {
        {
            std::lock_guard<std::mutex> lk(g_mu);
            if (pred()) return true;
        }
        if (g_stop.load()) return false;
        if (end && now_us() >= end) return false;
        sched_yield_point();
        std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }
}

#define ARG(n) (static_cast<uint32_t>(ctx->r[(n) + 4]))
inline void ret(recomp_context* ctx, int32_t v) { ctx->r[2] = v; }

// ================= Wlan / Net helpers =================
void h_GetEtherAddr(uint8_t* rdram, recomp_context* ctx) {  // sceWlanGetEtherAddr / sceNetGetLocalEtherAddr
    ensure_mac();
    uint32_t p = ARG(0);
    if (p) psp_wmark_range(psp_off(p), static_cast<uint32_t>(6)), std::memcpy(gp(rdram, p), g_mac.data(), 6);
    ret(ctx, 0);
}
void h_WlanSwitch(uint8_t*, recomp_context* ctx) { ret(ctx, 1); }
void h_EtherNtostr(uint8_t* rdram, recomp_context* ctx) {
    uint32_t mp = ARG(0), out = ARG(1);
    if (!mp || !out) { ret(ctx, E_INVALID_ARG); return; }
    Mac m = read_mac(rdram, mp);
    std::string s = mac_str(m);
    psp_wmark_range(psp_off(out), static_cast<uint32_t>(s.size() + 1)), std::memcpy(gp(rdram, out), s.c_str(), s.size() + 1);
    ret(ctx, 0);
}

// ================= sceNetAdhoc =================
void h_AdhocInit(uint8_t*, recomp_context* ctx) {
    ensure_net();
    std::lock_guard<std::mutex> lk(g_mu);
    in_use(g_adhoc_init, true);
    ret(ctx, 0);
}
void h_AdhocTerm(uint8_t*, recomp_context* ctx) {
    std::lock_guard<std::mutex> lk(g_mu);
    g_pdp.clear(); g_ptp.clear(); in_use(g_adhoc_init, false);
    ret(ctx, 0);
}

// ================= sceNetAdhocctl =================
void h_CtlInit(uint8_t*, recomp_context* ctx) {
    ensure_net();
    std::lock_guard<std::mutex> lk(g_mu);
    if (!g_ctl_init) g_ctl_init_at = now_us();
    in_use(g_ctl_init, true);
    ret(ctx, 0);
}
void h_CtlTerm(uint8_t*, recomp_context* ctx) {
    std::lock_guard<std::mutex> lk(g_mu);
    in_use(g_ctl_init, false); g_connected = false; std::memset(g_group, 0, 8); g_handlers.clear();
    drop_ctl_events([](const Ev&) { return true; });
    ret(ctx, 0);
}
void h_CtlAddHandler(uint8_t*, recomp_context* ctx) {
    std::lock_guard<std::mutex> lk(g_mu);
    int id = g_next_handler++;
    g_handlers[id] = {ARG(0), ARG(1)};
    ret(ctx, id);
}
void h_CtlDelHandler(uint8_t*, recomp_context* ctx) {
    std::lock_guard<std::mutex> lk(g_mu);
    if (const auto h = g_handlers.find((int)ARG(0)); h != g_handlers.end()) {
        drop_ctl_events([&](const Ev& e) { return e.func == h->second.first && e.arg == h->second.second; });
        g_handlers.erase(h);
    }
    ret(ctx, 0);
}
void join_group(const char name[8]) {
    // caller holds g_mu
    if (g_connected) queue_ctl(CTL_DISCONNECT, 0);
    std::memcpy(g_group, name, 8);
    g_connected = true; g_beacon_now = true;
    ANOTE("joined group \"%.8s\"", g_group);
    queue_ctl(CTL_CONNECT, 0);
}
void h_CtlConnect(uint8_t* rdram, recomp_context* ctx) {  // also Create: (const char group[8])
    if (!ensure_net() || !ARG(0)) { ret(ctx, E_INVALID_ARG); return; }
    char name[8]; std::memcpy(name, gp(rdram, ARG(0)), 8);
    { std::lock_guard<std::mutex> lk(g_mu); join_group(name); }
    psp_adhoc_test_create_stall(name[0]);
    ret(ctx, 0);
}
void h_CtlJoin(uint8_t* rdram, recomp_context* ctx) {  // (scaninfo*) group name at +8
    if (!ensure_net() || !ARG(0)) { ret(ctx, E_INVALID_ARG); return; }
    char name[8]; std::memcpy(name, gp(rdram, ARG(0)) + 8, 8);
    std::lock_guard<std::mutex> lk(g_mu);
    join_group(name);
    ret(ctx, 0);
}
void h_CtlDisconnect(uint8_t*, recomp_context* ctx) {
    std::lock_guard<std::mutex> lk(g_mu);
    if (g_connected) {
        g_connected = false; g_beacon_now = true;
        std::memset(g_group, 0, 8);
        for (auto& [id, m] : g_match) m.peers.clear();
        ANOTE("left group");
    }
    queue_ctl(CTL_DISCONNECT, 0);  // always answer, even if we were not connected
    ret(ctx, 0);
}
void h_CtlScan(uint8_t*, recomp_context* ctx) {
    ensure_net();
    std::lock_guard<std::mutex> lk(g_mu);
    g_scan_due = now_us() + 700000;
    ret(ctx, 0);
}
void h_CtlGetScanInfo(uint8_t* rdram, recomp_context* ctx) {  // (int* buflen, void* buf)
    uint32_t lenp = ARG(0), buf = ARG(1);
    if (!lenp) { ret(ctx, E_INVALID_ARG); return; }
    std::lock_guard<std::mutex> lk(g_mu);
    struct G { char name[8]; Mac mac; };
    std::vector<G> gs;
    for (auto& [m, p] : g_peers) {
        if (!p.in_group) continue;
        bool dup = false;
        for (auto& g : gs) if (!std::strncmp(g.name, p.group, 8)) dup = true;
        if (dup) continue;
        G g; std::memcpy(g.name, p.group, 8); g.mac = m; gs.push_back(g);
    }
    const uint32_t SZ = 28;
    if (!buf) { w32(rdram, lenp, (uint32_t)(gs.size() * SZ)); ret(ctx, 0); return; }
    uint32_t cap = r32(rdram, lenp) / SZ;
    uint32_t n = std::min<uint32_t>(cap, (uint32_t)gs.size());
    for (uint32_t i = 0; i < n; i++) {
        uint32_t a = buf + i * SZ;
        psp_wmark_range(psp_off(a), static_cast<uint32_t>(SZ)), std::memset(gp(rdram, a), 0, SZ);
        w32(rdram, a, i + 1 < n ? a + SZ : 0);
        w32(rdram, a + 4, 1);
        psp_wmark_range(psp_off(a + 8), static_cast<uint32_t>(8)), std::memcpy(gp(rdram, a + 8), gs[i].name, 8);
        psp_wmark_range(psp_off(a + 16), static_cast<uint32_t>(6)), std::memcpy(gp(rdram, a + 16), gs[i].mac.data(), 6);
        w32(rdram, a + 24, 0);
    }
    w32(rdram, lenp, n * SZ);
    ret(ctx, 0);
}
// last_seen_us is on now_us()'s clock. The game drops peers whose last_recv (game clock) is
// more than 20 s old, so a zero here would remove every peer at once.
void fill_peer(uint8_t* rdram, uint32_t a, const char* nick, const Mac& mac, uint32_t next, int64_t last_seen_us) {
    psp_wmark_range(psp_off(a), static_cast<uint32_t>(152)), std::memset(gp(rdram, a), 0, 152);
    w32(rdram, a, next);
    std::strncpy((char*)gp(rdram, a + 4), nick, 127); psp_wmark_range(psp_off(a + 4), 127);
    psp_wmark_range(psp_off(a + 132), static_cast<uint32_t>(6)), std::memcpy(gp(rdram, a + 132), mac.data(), 6);
    w32(rdram, a + 140, 0x0400);
    uint64_t age = last_seen_us > 0 ? (uint64_t)std::max<int64_t>(0, now_us() - last_seen_us) : 0;
    if (peers_held()) age = std::min<uint64_t>(age, 3000000);   // pause on disconnect: the game must not time the held peer out
    uint64_t sys = psp_system_time_us();
    uint64_t lr = sys > age ? sys - age : sys;
    w32(rdram, a + 144, (uint32_t)(lr & 0xffffffffu));
    w32(rdram, a + 148, (uint32_t)(lr >> 32));
}
void h_CtlGetPeerList(uint8_t* rdram, recomp_context* ctx) {  // (int* buflen, void* buf)
    uint32_t lenp = ARG(0), buf = ARG(1);
    if (!lenp) { ret(ctx, E_INVALID_ARG); return; }
    std::lock_guard<std::mutex> lk(g_mu);
    std::vector<std::pair<Mac, Peer>> ps;
    if (g_connected)
        for (auto& [m, p] : g_peers)
            if (p.in_group && !std::strncmp(p.group, g_group, 8)) ps.push_back({m, p});
    const uint32_t SZ = 152;
    if (!buf) { w32(rdram, lenp, (uint32_t)(ps.size() * SZ)); ret(ctx, 0); return; }
    uint32_t n = std::min<uint32_t>(r32(rdram, lenp) / SZ, (uint32_t)ps.size());
    for (uint32_t i = 0; i < n; i++) {
        uint32_t a = buf + i * SZ;
        fill_peer(rdram, a, ps[i].second.nick, ps[i].first, i + 1 < n ? a + SZ : 0, ps[i].second.last_seen);
    }
    w32(rdram, lenp, n * SZ);
    ret(ctx, 0);
}
void h_CtlGetPeerInfo(uint8_t* rdram, recomp_context* ctx) {  // (mac*, size, buf*)
    uint32_t mp = ARG(0), buf = ARG(2);
    if (!mp || !buf) { ret(ctx, E_INVALID_ARG); return; }
    Mac m = read_mac(rdram, mp);
    std::lock_guard<std::mutex> lk(g_mu);
    if (m == g_mac) { fill_peer(rdram, buf, g_nick, g_mac, 0, now_us()); ret(ctx, 0); return; }
    auto it = g_peers.find(m);
    if (it == g_peers.end() || !same_group(m)) { ret(ctx, E_NO_ENTRY); return; }
    fill_peer(rdram, buf, it->second.nick, m, 0, it->second.last_seen);
    ret(ctx, 0);
}

// ================= sceNetAdhocMatching =================
Match* find_match(int id) { auto it = g_match.find(id); return it == g_match.end() ? nullptr : &it->second; }

void h_MInit(uint8_t*, recomp_context* ctx) { ensure_net(); g_match_init = true; ret(ctx, 0); }
void h_MTerm(uint8_t*, recomp_context* ctx) {
    std::lock_guard<std::mutex> lk(g_mu);
    g_match.clear(); g_match_init = false;
    ret(ctx, 0);
}
void h_MCreate(uint8_t* rdram, recomp_context* ctx) {
    // (mode, maxpeers, port, rxbuflen, hello_delay, ping_delay, init_count, msg_delay, callback)
    std::lock_guard<std::mutex> lk(g_mu);
    Match m;
    m.id = g_next_match++;
    m.mode = (int)ARG(0); m.maxpeers = (int)ARG(1); m.port = (int)ARG(2); m.rxbuf = (int)ARG(3);
    m.hello_us = ARG(4); m.ping_us = ARG(5); m.init_count = (int)ARG(6); m.msg_us = ARG(7);
    m.cb = r32(rdram, static_cast<uint32_t>(ctx->r[29]));  // 9th argument is on the stack
    if (const char* e = ENV_HOT("PSPRECOMP_ADHOC_MAXPEERS_TEST"); e && std::atoi(e) >= 2 && std::atoi(e) < m.maxpeers) {   // test aid: a smaller room (overflow tests with few copies)
        ANOTE("matching: maxpeers %d -> %d (PSPRECOMP_ADHOC_MAXPEERS_TEST)", m.maxpeers, std::atoi(e)); m.maxpeers = std::atoi(e); }
    ANOTE("matching %d created: mode=%d max=%d port=%d hello=%uus ping=%uus cb=0x%08X", m.id, m.mode, m.maxpeers,
          m.port, m.hello_us, m.ping_us, m.cb);
    int id = m.id;
    g_match[id] = std::move(m);
    ret(ctx, id);
}
void h_MStart(uint8_t* rdram, recomp_context* ctx) {
    // (id, evthpri, evthstack, inthpri, inthstack, optlen, optdata)
    std::lock_guard<std::mutex> lk(g_mu);
    Match* m = find_match((int)ARG(0));
    if (!m) { ret(ctx, E_INVALID_ARG); return; }
    uint32_t optlen = ARG(5), opt = ARG(6);
    m->hello_opt.clear();
    if (opt && optlen && optlen < 0x4000) m->hello_opt.assign(gp(rdram, opt), gp(rdram, opt) + optlen);
    m->started = true; m->next_hello = 0; m->next_ping = 0; m->fast_until = now_us() + 10000000;
    ANOTE("matching %d started (hello opt %u bytes)", m->id, optlen);
    ret(ctx, 0);
}
void h_MStop(uint8_t*, recomp_context* ctx) {
    std::lock_guard<std::mutex> lk(g_mu);
    Match* m = find_match((int)ARG(0));
    if (!m) { ret(ctx, E_INVALID_ARG); return; }
    MLOG(*m, "stopped (%zu peer(s), %zu unacknowledged data)", m->peers.size(), m->outq.size());
    // A game module's own room: when the host starts (stops matching after its members got their last data message),
    // overflow members get what a member got: an accept with the room data, that last message, a bye. Their games
    // follow into the next group; their links there are shadows (no game sees them, they get the mirrored member's
    // stream).
    //
    // On when the game module set the overflow hooks; PSPRECOMP_ADHOC_OVERFLOW_PROMOTE=0: they are cancelled at the
    // start.
    static const bool promote = !(ENV_HOT("PSPRECOMP_ADHOC_OVERFLOW_PROMOTE") && std::atoi(ENV_HOT("PSPRECOMP_ADHOC_OVERFLOW_PROMOTE")) == 0);
    if (promote && m->mode == 1 && !m->last_data.empty()) {
        g_mirror_set = false;
        for (auto& [mac, p] : m->peers) if (p.s == MPeer::ESTAB) { g_mirror_mac = mac; g_mirror_set = true; break; }
    }
    if (promote && m->mode == 1 && !m->last_data.empty() && g_mirror_set)
        for (auto& [mac, p] : m->peers) if (p.s == MPeer::OVERFLOWED) {
            const std::vector<uint8_t>& acc = m->last_acc.empty() ? m->hello_opt : m->last_acc;
            MLOG(*m, "overflow member %s: accept (%zu bytes), the last data message (%zu bytes), bye", mac_str(mac).c_str(), acc.size(), m->last_data.size());
            g_overflow_macs.insert(mac); g_mirror_src.clear();
            const std::vector<uint8_t> mm(g_mirror_mac.begin(), g_mirror_mac.end());
            for (int rep = 0; rep < (match_rel() ? 2 : 1); rep++) {
                match_send(*m, mac, MO_OVERFLOW, mm); match_send(*m, mac, MO_ACCEPT, acc); match_send(*m, mac, MO_DATA, m->last_data, m->data_id + 0x40000000u); match_send(*m, mac, MO_BYE, {}); }
            p.s = MPeer::HELLO;   // (done: no cancel below)
        }
    for (auto& [mac, p] : m->peers)
        for (int rep = 0; rep < (match_rel() ? 2 : 1); rep++) {   // sent twice: a lost bye / cancel left the other side waiting for its time-out
            if (p.s == MPeer::ESTAB) match_send(*m, mac, MO_BYE, {});
            else if (p.s == MPeer::REQ_BY || p.s == MPeer::REQ_OF || p.s == MPeer::ACCEPTED || p.s == MPeer::OVERFLOWED) match_send(*m, mac, MO_CANCEL, {});
        }
    m->peers.clear(); m->outq.clear(); m->greet.clear(); m->started = false;
    ret(ctx, 0);
}
void h_MDelete(uint8_t*, recomp_context* ctx) {
    std::lock_guard<std::mutex> lk(g_mu);
    Match* m = find_match((int)ARG(0));
    if (m) {
        MLOG(*m, "deleted (%zu peer(s) still linked)", m->peers.size());
        for (auto& [mac, p] : m->peers)
            for (int rep = 0; rep < (match_rel() ? 2 : 1); rep++) {
                if (p.s == MPeer::ESTAB) match_send(*m, mac, MO_BYE, {});
                else if (match_rel() && (p.s == MPeer::REQ_BY || p.s == MPeer::REQ_OF || p.s == MPeer::ACCEPTED || p.s == MPeer::OVERFLOWED)) match_send(*m, mac, MO_CANCEL, {});
            }
        g_match.erase((int)ARG(0));
    } else ANOTE("matching %d delete: no such matching", (int)ARG(0));
    // Drop queued events for the deleted id so no callback runs afterwards.
    g_events.erase(std::remove_if(g_events.begin(), g_events.end(),
                                  [&](const Ev& e) { return e.kind == 1 && e.a == (int)ARG(0); }),
                   g_events.end());
    ret(ctx, 0);
}
void h_MSelect(uint8_t* rdram, recomp_context* ctx) {  // (id, mac*, optlen, opt*)
    std::lock_guard<std::mutex> lk(g_mu);
    Match* m = find_match((int)ARG(0));
    if (!m || !ARG(1)) { ret(ctx, E_INVALID_ARG); return; }
    Mac mac = read_mac(rdram, ARG(1));
    uint32_t optlen = ARG(2), opt = ARG(3);
    std::vector<uint8_t> o;
    if (opt && optlen && optlen < 0x4000) o.assign(gp(rdram, opt), gp(rdram, opt) + optlen);
    auto it = m->peers.find(mac);
    int64_t t = now_us();
    if (it != m->peers.end() && it->second.s == MPeer::REQ_BY) {
        it->second.s = MPeer::ACCEPTED; it->second.last_seen = t; it->second.acc = o; m->last_acc = o; it->second.state_at = it->second.tx_at = t;
        MLOG(*m, "accept sent to %s (%zu bytes of room data)", mac_str(mac).c_str(), o.size());
        match_send(*m, mac, MO_ACCEPT, o);
    } else if (m->mode != 1) {
        if (it == m->peers.end() && !same_group(mac)) { ret(ctx, E_NO_ENTRY); return; }
        MPeer& p = m->peers[mac];
        p.s = MPeer::REQ_OF; p.last_seen = t; p.joinopt = o; p.state_at = p.tx_at = t; p.tries = 0; p.heard = false;
        MLOG(*m, "request sent to %s (%zu bytes)", mac_str(mac).c_str(), o.size());
        match_send(*m, mac, MO_JOIN, o);
    } else { ret(ctx, E_NO_ENTRY); return; }
    ret(ctx, 0);
}
void h_MCancel(uint8_t* rdram, recomp_context* ctx) {  // (id, mac*)
    std::lock_guard<std::mutex> lk(g_mu);
    Match* m = find_match((int)ARG(0));
    if (!m || !ARG(1)) { ret(ctx, E_INVALID_ARG); return; }
    Mac mac = read_mac(rdram, ARG(1));
    auto it = m->peers.find(mac);
    if (it == m->peers.end()) { ret(ctx, 0); return; }
    if (it->second.s != MPeer::HELLO) MLOG(*m, "cancel target %s (state %d)", mac_str(mac).c_str(), (int)it->second.s);
    if (it->second.s == MPeer::ESTAB) { match_send(*m, mac, MO_BYE, {}); if (match_rel()) match_send(*m, mac, MO_BYE, {}); }
    else if (it->second.s != MPeer::HELLO) { match_send(*m, mac, MO_CANCEL, {}); if (match_rel()) match_send(*m, mac, MO_CANCEL, {}); }
    if (it->second.s == MPeer::HELLO) it->second.last_event = 0;
    else match_remove_peer(*m, mac);
    ret(ctx, 0);
}
void h_MSendData(uint8_t* rdram, recomp_context* ctx) {  // (id, mac*, datalen, data*)
    std::lock_guard<std::mutex> lk(g_mu);
    Match* m = find_match((int)ARG(0));
    if (!m || !ARG(1)) { ret(ctx, E_INVALID_ARG); return; }
    Mac mac = read_mac(rdram, ARG(1));
    uint32_t len = ARG(2), data = ARG(3);
    auto it = m->peers.find(mac);
    if (it == m->peers.end() || it->second.s != MPeer::ESTAB || it->second.left_at) { ret(ctx, E_NO_ENTRY); return; }
    if (!data || len == 0 || len > 0x2800) { ret(ctx, E_INVALID_DATALEN); return; }
    std::vector<uint8_t> d(gp(rdram, data), gp(rdram, data) + len);
    const uint32_t did = m->data_id++;
    MLOG(*m, "data %u sent to %s: %s", did, mac_str(mac).c_str(), data_tag(d).c_str());
    if (!data_dropped(did, 0)) match_send(*m, mac, MO_DATA, d, did);
    m->last_data = d; m->data_at = now_us();
    if (match_rel()) { const int64_t t = now_us(); m->outq.push_back({mac, did, d, t, t + MATCH_REXMT_US, 0}); }
    ret(ctx, 0);
}
void h_MSetHelloOpt(uint8_t* rdram, recomp_context* ctx) {  // (id, optlen, opt*)
    std::lock_guard<std::mutex> lk(g_mu);
    Match* m = find_match((int)ARG(0));
    if (!m) { ret(ctx, E_INVALID_ARG); return; }
    uint32_t optlen = ARG(1), opt = ARG(2);
    std::vector<uint8_t> was; was.swap(m->hello_opt);
    if (opt && optlen && optlen < 0x4000) m->hello_opt.assign(gp(rdram, opt), gp(rdram, opt) + optlen);
    if (was != m->hello_opt) {   // something changed: the quick pace for a while
        m->fast_until = std::max(m->fast_until, now_us() + 3000000);
        m->next_hello = std::min(m->next_hello, m->last_hello + HELLO_US);
    }
    ret(ctx, 0);
}

// ================= PDP =================
void h_PdpCreate(uint8_t* rdram, recomp_context* ctx) {  // (mac*, port, bufsize, unk)
    ensure_net();
    std::lock_guard<std::mutex> lk(g_mu);
    if (!g_adhoc_init) { ret(ctx, E_NOT_INIT); return; }
    Pdp s; s.id = g_next_pdp;
    s.mac = ARG(0) ? read_mac(rdram, ARG(0)) : g_mac;
    s.port = (uint16_t)ARG(1);
    s.bufsize = (int)ARG(2);
    if (s.port == 0) s.port = g_next_eph++;
    for (auto& [id, o] : g_pdp) if (o.port == s.port) { ret(ctx, E_PORT_IN_USE); return; }
    g_next_pdp++;
    int id = s.id;
    g_pdp[id] = std::move(s);
    ret(ctx, id);
}
void h_PdpDelete(uint8_t*, recomp_context* ctx) {
    std::lock_guard<std::mutex> lk(g_mu);
    g_pdp.erase((int)ARG(0));
    ret(ctx, 0);
}
void h_PdpSend(uint8_t* rdram, recomp_context* ctx) {  // (id, destmac*, port, data, len, timeout, nonblock)
    std::lock_guard<std::mutex> lk(g_mu);
    auto it = g_pdp.find((int)ARG(0));
    if (it == g_pdp.end()) { ret(ctx, E_INVALID_SOCKET); return; }
    if (!ARG(1) || !ARG(3)) { ret(ctx, E_INVALID_ARG); return; }
    uint32_t len = ARG(4);
    if (len > 0x2000) { ret(ctx, E_INVALID_DATALEN); return; }
    Mac dst = read_mac(rdram, ARG(1));
    std::vector<uint8_t> b;
    b.insert(b.end(), dst.begin(), dst.end());
    put16(b, it->second.port); put16(b, (uint16_t)ARG(2));
    b.insert(b.end(), gp(rdram, ARG(3)), gp(rdram, ARG(3)) + len);
    psp_netplay_trace_ptp("pdp-send", (int)ARG(0), gp(rdram, ARG(3)), len);
    send_to_mac(dst, T_PDP, b);
    ret(ctx, 0);
}
void h_PdpRecv(uint8_t* rdram, recomp_context* ctx) {  // (id, srcmac*, port*, data, len*, timeout, nonblock)
    int id = (int)ARG(0);
    uint32_t macp = ARG(1), portp = ARG(2), data = ARG(3), lenp = ARG(4), timeout = ARG(5);
    bool nonblock = ARG(6) != 0;
    if (!data || !lenp) { ret(ctx, E_INVALID_ARG); return; }
    auto have = [&] { auto it = g_pdp.find(id); return it == g_pdp.end() || !it->second.q.empty(); };
    {
        std::lock_guard<std::mutex> lk(g_mu);
        if (!g_pdp.count(id)) { ret(ctx, E_INVALID_SOCKET); return; }
    }
    if (nonblock) {
        std::lock_guard<std::mutex> lk(g_mu);
        if (!have()) { ret(ctx, E_WOULD_BLOCK); return; }
    } else if (!wait_for(timeout, have)) { ret(ctx, E_TIMEOUT); return; }
    std::lock_guard<std::mutex> lk(g_mu);
    auto it = g_pdp.find(id);
    if (it == g_pdp.end()) { ret(ctx, E_INVALID_SOCKET); return; }
    if (it->second.q.empty()) { ret(ctx, E_WOULD_BLOCK); return; }
    PdpMsg m = std::move(it->second.q.front());
    it->second.q.pop_front();
    uint32_t cap = r32(rdram, lenp);
    uint32_t n = std::min<uint32_t>(cap, (uint32_t)m.data.size());
    psp_wmark_range(psp_off(data), static_cast<uint32_t>(n)), std::memcpy(gp(rdram, data), m.data.data(), n);
    psp_netplay_trace_ptp("pdp-recv", id, m.data.data(), n);
    w32(rdram, lenp, n);
    if (macp) psp_wmark_range(psp_off(macp), static_cast<uint32_t>(6)), std::memcpy(gp(rdram, macp), m.src.data(), 6);
    if (portp) w16(rdram, portp, m.sport);
    ret(ctx, 0);
}
void h_GetPdpStat(uint8_t* rdram, recomp_context* ctx) {  // (int* buflen, void* buf)
    uint32_t lenp = ARG(0), buf = ARG(1);
    if (!lenp) { ret(ctx, E_INVALID_ARG); return; }
    std::lock_guard<std::mutex> lk(g_mu);
    const uint32_t SZ = 20;
    if (!buf) { w32(rdram, lenp, (uint32_t)(g_pdp.size() * SZ)); ret(ctx, 0); return; }
    uint32_t n = std::min<uint32_t>(r32(rdram, lenp) / SZ, (uint32_t)g_pdp.size());
    uint32_t i = 0;
    for (auto& [id, s] : g_pdp) {
        if (i >= n) break;
        uint32_t a = buf + i * SZ;
        psp_wmark_range(psp_off(a), static_cast<uint32_t>(SZ)), std::memset(gp(rdram, a), 0, SZ);
        w32(rdram, a, i + 1 < n ? a + SZ : 0);
        w32(rdram, a + 4, (uint32_t)id);
        psp_wmark_range(psp_off(a + 8), static_cast<uint32_t>(6)), std::memcpy(gp(rdram, a + 8), s.mac.data(), 6);
        w16(rdram, a + 14, s.port);
        uint32_t used = 0; for (auto& m : s.q) used += (uint32_t)m.data.size();
        w32(rdram, a + 16, used);
        i++;
    }
    w32(rdram, lenp, n * SZ);
    ret(ctx, 0);
}

// ================= PTP =================
void h_PtpListen(uint8_t* rdram, recomp_context* ctx) {  // (mac*, port, bufsize, rexmt_int, rexmt_cnt, backlog, unk)
    ensure_net();
    std::lock_guard<std::mutex> lk(g_mu);
    if (!g_adhoc_init) { ret(ctx, E_NOT_INIT); return; }
    Ptp p; p.id = g_next_ptp;
    p.s = Ptp::LISTEN;
    p.smac = ARG(0) ? read_mac(rdram, ARG(0)) : g_mac;
    p.sport = (uint16_t)ARG(1); p.bufsize = (int)ARG(2);
    p.rexmt_us = std::clamp<int64_t>(ARG(3), 50000, 1000000);
    p.rexmt_cnt = (int)ARG(4);
    for (auto& [id, o] : g_ptp) if (o.s == Ptp::LISTEN && o.sport == p.sport) { ret(ctx, E_PORT_IN_USE); return; }
    g_next_ptp++;
    int id = p.id;
    g_ptp[id] = std::move(p);
    ret(ctx, id);
}
void h_PtpOpen(uint8_t* rdram, recomp_context* ctx) {  // (smac*, sport, dmac*, dport, bufsize, rexmt_int, rexmt_cnt, unk)
    ensure_net();
    std::lock_guard<std::mutex> lk(g_mu);
    if (!g_adhoc_init) { ret(ctx, E_NOT_INIT); return; }
    if (!ARG(2)) { ret(ctx, E_INVALID_ARG); return; }
    Ptp p; p.id = g_next_ptp++;
    p.s = Ptp::SYN_SENT;
    p.smac = ARG(0) ? read_mac(rdram, ARG(0)) : g_mac;
    p.dmac = read_mac(rdram, ARG(2));
    p.sport = (uint16_t)ARG(1); if (!p.sport) p.sport = g_next_eph++;
    p.dport = (uint16_t)ARG(3);
    p.bufsize = (int)ARG(4);
    p.rexmt_us = std::clamp<int64_t>(ARG(5), 50000, 1000000);
    p.rexmt_cnt = (int)ARG(6);
    p.last_syn = now_us();
    p.cid = (uint32_t)(now_us() ^ ((uint64_t)p.id << 20) ^ 0x5bd1e995u);
    // A connect still in its handshake after h_PtpConnect's wait tells the game "would block"; the game takes that as
    // failure and opens a new socket to the same port without closing the old one, so the host gets two links from one
    // member and hangs. The new socket takes over the abandoned one (connection id, and state if already connected).
    // PSPRECOMP_ADHOC_PTP_ADOPT_OLD=1: a fresh connection.
    static const bool adopt_old = ENV_HOT("PSPRECOMP_ADHOC_PTP_ADOPT_OLD") != nullptr;
    if (!adopt_old) for (auto it = g_ptp.begin(); it != g_ptp.end(); ++it) {
        Ptp& q = it->second;
        if (!q.abandoned || q.parent || q.smac != p.smac || q.sport != p.sport || q.dmac != p.dmac || q.dport != p.dport) continue;
        if (!(q.s == Ptp::SYN_SENT || (q.s == Ptp::ESTAB && q.snd_next == 0 && q.rcv_next == 0 && q.sendq.empty()))) continue;
        const int old_id = q.id; Ptp a = std::move(q); g_ptp.erase(it);
        a.id = p.id; a.abandoned = false; a.bufsize = p.bufsize; a.rexmt_us = p.rexmt_us; a.rexmt_cnt = p.rexmt_cnt;
        if (a.s == Ptp::SYN_SENT) { a.last_syn = now_us(); ptp_send_pkt(a, P_SYN, a.cid, 0); }
        ALOG("ptp %d takes over ptp %d (%s:%u, %s): the game reopened after a would-block connect", a.id, old_id, mac_str(a.dmac).c_str(), a.dport, a.s == Ptp::ESTAB ? "already connected" : "handshake goes on");
        const int id = a.id; g_ptp[id] = std::move(a); ret(ctx, id); return;
    }
    ptp_send_pkt(p, P_SYN, p.cid, 0);
    int id = p.id;
    g_ptp[id] = std::move(p);
    ret(ctx, id);
}
void h_PtpConnect(uint8_t*, recomp_context* ctx) {  // (id, timeout, nonblock)
    int id = (int)ARG(0); uint32_t timeout = ARG(1); bool nb = ARG(2) != 0;
    auto st = [&]() -> Ptp::S { auto it = g_ptp.find(id); return it == g_ptp.end() ? Ptp::CLOSED : it->second.s; };
    {
        std::lock_guard<std::mutex> lk(g_mu);
        if (!g_ptp.count(id)) { ret(ctx, E_INVALID_SOCKET); return; }
    }
    // A non-blocking connect still waits for the handshake for a while: the game treats a would-block here as a failed
    // connect and opens a new socket, so over any real round trip (the SYNACK takes longer than the game's next poll)
    // it never got connected and "Preparing for online battle" hung with hundreds of sockets.
    wait_for(nb ? std::min<uint32_t>(timeout ? timeout : 1500000u, 1500000u) : timeout, [&] { return st() != Ptp::SYN_SENT; });
    std::lock_guard<std::mutex> lk(g_mu);
    Ptp::S s = st();
    // (test aid PSPRECOMP_ADHOC_PTPCONNECT_WOULDBLOCK_TEST=1: the first non-blocking connect to each peer port says "would block" whatever its state, as over a slow link)
    static const bool wb_test = ENV_HOT("PSPRECOMP_ADHOC_PTPCONNECT_WOULDBLOCK_TEST") != nullptr; static std::set<std::pair<Mac, uint16_t>> wb_done;
    if (wb_test && nb && (s == Ptp::ESTAB || s == Ptp::SYN_SENT)) { auto it = g_ptp.find(id); if (it != g_ptp.end() && wb_done.insert({it->second.dmac, it->second.dport}).second) { it->second.abandoned = true; ret(ctx, E_WOULD_BLOCK); return; } }
    if (s == Ptp::ESTAB) ret(ctx, 0);
    else if (s == Ptp::SYN_SENT) { if (nb) { auto it = g_ptp.find(id); if (it != g_ptp.end()) it->second.abandoned = true; } ret(ctx, nb ? E_WOULD_BLOCK : E_TIMEOUT); }
    else ret(ctx, E_REFUSED);
}
void h_PtpAccept(uint8_t* rdram, recomp_context* ctx) {  // (id, mac*, port*, timeout, nonblock)
    int id = (int)ARG(0); uint32_t macp = ARG(1), portp = ARG(2), timeout = ARG(3); bool nb = ARG(4) != 0;
    auto ready = [&] { auto it = g_ptp.find(id); return it == g_ptp.end() || !it->second.accept_q.empty(); };
    {
        std::lock_guard<std::mutex> lk(g_mu);
        if (!g_ptp.count(id)) { ret(ctx, E_INVALID_SOCKET); return; }
        if (nb && !ready()) { ret(ctx, E_WOULD_BLOCK); return; }
    }
    if (!nb && !wait_for(timeout, ready)) { ret(ctx, E_TIMEOUT); return; }
    std::lock_guard<std::mutex> lk(g_mu);
    auto it = g_ptp.find(id);
    if (it == g_ptp.end()) { ret(ctx, E_INVALID_SOCKET); return; }
    if (it->second.accept_q.empty()) { ret(ctx, E_WOULD_BLOCK); return; }
    int cid = it->second.accept_q.front(); it->second.accept_q.pop_front();
    Ptp& c = g_ptp[cid];
    if (macp) psp_wmark_range(psp_off(macp), static_cast<uint32_t>(6)), std::memcpy(gp(rdram, macp), c.dmac.data(), 6);
    if (portp) w16(rdram, portp, c.dport);
    ret(ctx, cid);
}
std::atomic<int64_t> g_ptp_data_us{0};     // the last time the game sent or received PTP bytes (psp_adhoc_ptp_idle_ms)
void h_PtpSend(uint8_t* rdram, recomp_context* ctx) {  // (id, data, size*, timeout, nonblock)
    // Stream semantics like TCP send(): queue as many bytes as the send buffer has room for and
    // report that count in *size (0 on would-block/timeout - the game adds *size to what it has sent).
    int id = (int)ARG(0); uint32_t data = ARG(1), sizep = ARG(2), timeout = ARG(3); bool nb = ARG(4) != 0;
    if (!data || !sizep) { ret(ctx, E_INVALID_ARG); return; }
    uint32_t len = r32(rdram, sizep);
    auto space = [&]() -> size_t {
        auto it = g_ptp.find(id);
        if (it == g_ptp.end()) return 1;
        size_t cap = (size_t)std::max(it->second.bufsize, 0x2000), used = it->second.sendq.size();
        return cap > used ? cap - used : 0;
    };
    {
        std::lock_guard<std::mutex> lk(g_mu);
        auto it = g_ptp.find(id);
        if (it == g_ptp.end()) { ret(ctx, E_INVALID_SOCKET); return; }
        if (it->second.s != Ptp::ESTAB) { ret(ctx, E_NOT_CONNECTED); return; }
        if (nb && space() == 0) { w32(rdram, sizep, 0); ret(ctx, E_WOULD_BLOCK); return; }
    }
    if (!nb && !wait_for(timeout, [&] {
            auto it = g_ptp.find(id);
            return it == g_ptp.end() || it->second.s != Ptp::ESTAB || space() > 0; })) {
        w32(rdram, sizep, 0); ret(ctx, E_TIMEOUT); return;
    }
    std::lock_guard<std::mutex> lk(g_mu);
    auto it = g_ptp.find(id);
    if (it == g_ptp.end() || it->second.s != Ptp::ESTAB) { ret(ctx, E_NOT_CONNECTED); return; }
    uint32_t n = (uint32_t)std::min<size_t>(len, space());
    it->second.sendq.insert(it->second.sendq.end(), gp(rdram, data), gp(rdram, data) + n);
    if (n && it->second.parent) {   // the mirror source: keep the bytes, copy them to the listener's shadow links
        auto ms = g_mirror_src.find(it->second.parent);
        if (ms != g_mirror_src.end() && ms->second == id) {
            Ptp& srcp = it->second; srcp.hist.insert(srcp.hist.end(), gp(rdram, data), gp(rdram, data) + n);
            for (auto& [sid, sp] : g_ptp) if (sp.shadow && sp.parent == srcp.parent && sp.s == Ptp::ESTAB) sp.sendq.insert(sp.sendq.end(), gp(rdram, data), gp(rdram, data) + n);
        }
    }
    psp_netplay_trace_ptp("send", id, gp(rdram, data), n);
    if (n) g_ptp_data_us = now_us();
    w32(rdram, sizep, n);
    ret(ctx, 0);
}
void h_PtpRecv(uint8_t* rdram, recomp_context* ctx) {  // (id, buf, size*, timeout, nonblock)
    int id = (int)ARG(0); uint32_t buf = ARG(1), sizep = ARG(2), timeout = ARG(3); bool nb = ARG(4) != 0;
    if (!buf || !sizep) { ret(ctx, E_INVALID_ARG); return; }
    auto ready = [&] {
        auto it = g_ptp.find(id);
        return it == g_ptp.end() || !it->second.rxq.empty() || it->second.fin_rx || it->second.s != Ptp::ESTAB;
    };
    {
        std::lock_guard<std::mutex> lk(g_mu);
        if (!g_ptp.count(id)) { ret(ctx, E_INVALID_SOCKET); return; }
        if (nb && !ready()) { w32(rdram, sizep, 0); ret(ctx, E_WOULD_BLOCK); return; }
    }
    if (!nb && !wait_for(timeout, ready)) { w32(rdram, sizep, 0); ret(ctx, E_TIMEOUT); return; }
    std::lock_guard<std::mutex> lk(g_mu);
    auto it = g_ptp.find(id);
    if (it == g_ptp.end()) { ret(ctx, E_INVALID_SOCKET); return; }
    Ptp& p = it->second;
    if (p.rxq.empty()) {
        w32(rdram, sizep, 0); ret(ctx, (p.fin_rx || p.s != Ptp::ESTAB) ? E_DISCONNECTED : E_WOULD_BLOCK); return; }
    uint32_t n = std::min<uint32_t>(r32(rdram, sizep), (uint32_t)p.rxq.size());
    for (uint32_t i = 0; i < n; i++) { gp(rdram, buf)[i] = p.rxq.front(); p.rxq.pop_front(); }
    psp_netplay_trace_ptp("recv", id, gp(rdram, buf), n);
    if (n) g_ptp_data_us = now_us();
    w32(rdram, sizep, n);
    ret(ctx, 0);
}
void h_PtpFlush(uint8_t*, recomp_context* ctx) {  // (id, timeout, nonblock)
    int id = (int)ARG(0); uint32_t timeout = ARG(1); bool nb = ARG(2) != 0;
    auto done = [&] { auto it = g_ptp.find(id); return it == g_ptp.end() || it->second.s != Ptp::ESTAB || it->second.sendq.empty(); };
    {
        std::lock_guard<std::mutex> lk(g_mu);
        if (!g_ptp.count(id)) { ret(ctx, E_INVALID_SOCKET); return; }
        if (nb && !done()) { ret(ctx, E_WOULD_BLOCK); return; }
    }
    if (!nb && !wait_for(timeout, done)) { ret(ctx, E_TIMEOUT); return; }
    ret(ctx, 0);
}
void h_PtpClose(uint8_t*, recomp_context* ctx) {
    std::lock_guard<std::mutex> lk(g_mu);
    auto it = g_ptp.find((int)ARG(0));
    if (it == g_ptp.end()) { ret(ctx, E_INVALID_SOCKET); return; }
    if (it->second.s == Ptp::ESTAB) ptp_send_pkt(it->second, P_FIN, 0, 0);
    g_ptp.erase(it);
    ret(ctx, 0);
}
void h_GetPtpStat(uint8_t* rdram, recomp_context* ctx) {  // (int* buflen, void* buf)
    uint32_t lenp = ARG(0), buf = ARG(1);
    if (!lenp) { ret(ctx, E_INVALID_ARG); return; }
    std::lock_guard<std::mutex> lk(g_mu);
    const uint32_t SZ = 36;
    if (!buf) { w32(rdram, lenp, (uint32_t)(g_ptp.size() * SZ)); ret(ctx, 0); return; }
    uint32_t n = std::min<uint32_t>(r32(rdram, lenp) / SZ, (uint32_t)g_ptp.size());
    uint32_t i = 0;
    for (auto& [id, p] : g_ptp) {
        if (i >= n) break;
        uint32_t a = buf + i * SZ;
        psp_wmark_range(psp_off(a), static_cast<uint32_t>(SZ)), std::memset(gp(rdram, a), 0, SZ);
        w32(rdram, a, i + 1 < n ? a + SZ : 0);
        w32(rdram, a + 4, (uint32_t)id);
        psp_wmark_range(psp_off(a + 8), static_cast<uint32_t>(6)), std::memcpy(gp(rdram, a + 8), p.smac.data(), 6);
        psp_wmark_range(psp_off(a + 14), static_cast<uint32_t>(6)), std::memcpy(gp(rdram, a + 14), p.dmac.data(), 6);
        w16(rdram, a + 20, p.sport); w16(rdram, a + 22, p.dport);
        w32(rdram, a + 24, (uint32_t)p.sendq.size());
        w32(rdram, a + 28, (uint32_t)p.rxq.size());
        w32(rdram, a + 32, p.s == Ptp::LISTEN ? 1 : p.s == Ptp::SYN_SENT ? 2 : p.s == Ptp::ESTAB ? 4 : 0);
        i++;
    }
    w32(rdram, lenp, n * SZ);
    ret(ctx, 0);
}

// Call tracing (PSPRECOMP_ADHOC_LOG=1): arguments, result and, for data calls, the first bytes.
// Polling results (would-block / timeout) are logged only the first few times per call.
#define TRACED(NAME, FN) \
    void t_##FN(uint8_t* rdram, recomp_context* ctx) { \
        static int quiet = 0; \
        uint32_t a0 = ARG(0), a1 = ARG(1), a2 = ARG(2), a3 = ARG(3), a4 = ARG(4); \
        FN(rdram, ctx); \
        if (!g_log) return; \
        int32_t rc = ctx->r[2]; \
        bool poll = rc == E_WOULD_BLOCK || rc == E_TIMEOUT; \
        if (poll && ++quiet > 8) return; \
        std::fprintf(stderr, "[ADHOC] " NAME "(0x%X, 0x%X, 0x%X, 0x%X, 0x%X) -> 0x%08X\n", a0, a1, a2, a3, a4, (uint32_t)rc); \
    }
// Same as TRACED, plus a hex dump of the first bytes of the message (first 300 messages per call).
// BUFARG is the index of the argument holding the buffer address; LENARG of the one holding the length or a pointer to
// it (LENPTR=1 when it is a pointer, as in PtpSend/PtpRecv/PdpRecv).
#define TRACED_DATA(NAME, FN, BUFARG, LENARG, LENPTR) \
    void t_##FN(uint8_t* rdram, recomp_context* ctx) { \
        static int quiet = 0, shown = 0; \
        uint32_t a0 = ARG(0), a1 = ARG(1), a2 = ARG(2), a3 = ARG(3), a4 = ARG(4); \
        uint32_t args[5] = {a0, a1, a2, a3, a4}; \
        uint32_t pre_len = (LENPTR && args[LENARG]) ? r32(rdram, args[LENARG]) : 0; \
        FN(rdram, ctx); \
        if (!g_log) return; \
        int32_t rc = ctx->r[2]; \
        bool poll = rc == E_WOULD_BLOCK || rc == E_TIMEOUT; \
        if (poll && ++quiet > 8) return; \
        char hex[3 * 32 + 1] = {0}; \
        uint32_t n = 0; \
        if (rc == 0 && args[BUFARG]) { \
            n = LENPTR ? (args[LENARG] ? r32(rdram, args[LENARG]) : 0) : args[LENARG]; \
            if (n > 0x10000) n = 0; \
            for (uint32_t i = 0; i < n && i < 32; i++) std::snprintf(hex + i * 3, 4, "%02x ", gp(rdram, args[BUFARG])[i]); \
        } \
        if (rc == 0 && ++shown > 300) return; \
        std::fprintf(stderr, "[ADHOC] " NAME "(0x%X, 0x%X, 0x%X, 0x%X, 0x%X) -> 0x%08X len=%u (asked %u) %s\n", a0, a1, a2, a3, a4, (uint32_t)rc, n, pre_len, hex); \
    }
TRACED("PdpCreate", h_PdpCreate) TRACED("PdpDelete", h_PdpDelete)  
TRACED("PtpListen", h_PtpListen) TRACED("PtpOpen", h_PtpOpen) TRACED("PtpConnect", h_PtpConnect)
TRACED("PtpAccept", h_PtpAccept)  
TRACED("PtpFlush", h_PtpFlush) TRACED("PtpClose", h_PtpClose) TRACED("GetPtpStat", h_GetPtpStat)
TRACED("GetPdpStat", h_GetPdpStat)
TRACED_DATA("PtpSend", h_PtpSend, 1, 2, 1) TRACED_DATA("PtpRecv", h_PtpRecv, 1, 2, 1)
TRACED_DATA("PdpSend", h_PdpSend, 3, 4, 0) TRACED_DATA("PdpRecv", h_PdpRecv, 3, 4, 1)
TRACED_DATA("MatchingSendData", h_MSendData, 3, 2, 0)

TRACED("MatchingSelectTarget", h_MSelect) TRACED("MatchingCancelTarget", h_MCancel)
 TRACED("MatchingStop", h_MStop) TRACED("MatchingDelete", h_MDelete)
TRACED("AdhocctlDisconnect", h_CtlDisconnect)

}  // namespace

// ================= public =================
void psp_adhoc_send_aux(const uint8_t* data, size_t n) {
    if (psp_adhoc_pro::active()) { psp_adhoc_pro::ext_aux(data, n); return; }
    if (!g_net_ready || n > 0x2000) return;
    std::lock_guard<std::mutex> lk(g_mu);
    if (!g_connected) return;
    const Mac to = everyone();
    std::vector<uint8_t> b(to.begin(), to.end());
    put16(b, AUX_PORT); put16(b, AUX_PORT);
    b.insert(b.end(), data, data + n);
    send_to_mac(to, T_PDP, b);
}
void psp_adhoc_configure(bool internet, const char* server, const char* room, const char* peers) {
    load_cfg_from_env();   // consume the environment first so it cannot overwrite what the menu sets
    std::lock_guard<std::mutex> lk(g_mu);
    g_relay_mode = internet;
    g_cfg_server = (server && *server) ? server : DEFAULT_SERVER;
    g_cfg_room = room ? room : "";
    g_cfg_peers = peers ? peers : "";
    g_cfg_dirty = true;
}

void psp_adhoc_status(char* out, size_t n) {
    if (psp_adhoc_pro::active()) { psp_adhoc_pro::status(out, n); return; }
    load_cfg_from_env();
    std::lock_guard<std::mutex> lk(g_mu);
    if (!g_enabled) { std::snprintf(out, n, "%s", g_off_reason); return; }
    if (!g_net_ready || g_parked) { std::snprintf(out, n, "Starts in Communications mode"); return; }
    if (g_relay_mode) {
        if (g_relay_resolve_failed) std::snprintf(out, n, "Cannot find %s", g_cfg_server.c_str());
        else if (!g_relay_resolved) std::snprintf(out, n, "Looking up %s ...", g_cfg_server.c_str());
        else if (!g_relay_ok) std::snprintf(out, n, "No answer from the server yet");
        else if (g_tag_mismatch_at && now_us() - g_tag_mismatch_at < 15000000) std::snprintf(out, n, "Connected, %d online", g_relay_players);
        else std::snprintf(out, n, "Connected, %d online%s%s", g_relay_players, g_cfg_room.empty() ? "" : " in ", g_cfg_room.c_str());
    } else {
        if (g_tag_mismatch_at && now_us() - g_tag_mismatch_at < 15000000) std::snprintf(out, n, "LAN: %d nearby", (int)g_peers.size());
        else std::snprintf(out, n, "LAN: %d nearby", (int)g_peers.size());
    }
}

void psp_adhoc_side_set_handler(void (*handler)(const uint8_t mac[6], const uint8_t* data, size_t len)) {
    psp_adhoc_pro::ext_set_handler(handler);
    std::lock_guard<std::mutex> lk(g_mu);
    g_side_handler = handler;
}
void psp_adhoc_set_modinfo(size_t (*local)(uint8_t* buf, size_t max), void (*on_peer)(const uint8_t mac[6], const uint8_t* data, size_t len), void (*tick)(void)) {
    psp_adhoc_pro::set_modinfo(local, on_peer, tick);
}
void psp_adhoc_set_overflow_hooks(bool (*allow)(const uint8_t mac[6]), void (*joined)(const uint8_t host[6])) {
    std::lock_guard<std::mutex> lk(g_mu);
    g_overflow_allow = allow; g_overflow_joined = joined;
}
void psp_adhoc_set_overflow_room_rewrite(void (*rewrite)(uint8_t* room, size_t len, const uint8_t own[6], const uint8_t as[6])) {
    std::lock_guard<std::mutex> lk(g_mu);
    g_overflow_rewrite = rewrite;
}
int psp_adhoc_overflow_members(uint8_t (*macs)[6], int max) {
    std::lock_guard<std::mutex> lk(g_mu);
    int k = 0;
    for (auto& [id, m] : g_match) for (auto& [mac, p] : m.peers) if (p.s == MPeer::OVERFLOWED) { if (k < max && macs) std::memcpy(macs[k], mac.data(), 6); k++; }
    return k;
}
bool psp_adhoc_overflow_host(uint8_t host[6]) {
    std::lock_guard<std::mutex> lk(g_mu);
    bool live = false;   // still pending with that host (a cancel / start / leave ends it)
    if (g_overflow_is) for (auto& [id, m] : g_match) { auto it = m.peers.find(g_overflow_host); if (it != m.peers.end() && it->second.s == MPeer::REQ_OF) live = true; }
    if (live && host) std::memcpy(host, g_overflow_host.data(), 6);
    return live;
}
void psp_adhoc_set_match_filter(bool (*allow)(const uint8_t mac[6])) {
    std::lock_guard<std::mutex> lk(g_mu);
    g_match_filter = allow;
}
bool psp_adhoc_side_send(const uint8_t mac[6], const uint8_t* data, size_t len) {
    if (psp_adhoc_pro::active()) return psp_adhoc_pro::ext_handler_send(mac, data, len);
    if (len > PSP_ADHOC_SIDE_MAX) return false;
    std::lock_guard<std::mutex> lk(g_mu);
    if (!g_net_ready || !g_connected) return false;
    Mac dst; std::memcpy(dst.data(), mac, 6);
    std::vector<uint8_t> b(dst.begin(), dst.end());
    put16(b, PSP_ADHOC_SIDE_PORT);
    put16(b, PSP_ADHOC_SIDE_PORT);
    b.insert(b.end(), data, data + len);
    send_to_mac(dst, T_PDP, b);
    return true;
}
void psp_adhoc_group_peers(uint8_t (*out)[6], size_t max, size_t* count, uint8_t own[6]) {
    if (psp_adhoc_pro::active()) { psp_adhoc_pro::group_peers(out, max, count, own); return; }
    std::lock_guard<std::mutex> lk(g_mu);
    if (own) std::memcpy(own, g_mac.data(), 6);
    size_t n = 0;
    if (g_connected)
        for (auto& [m, p] : g_peers)
            if (n < max && same_group(m)) std::memcpy(out[n++], m.data(), 6);
    *count = n;
}
void psp_adhoc_set_local_fps(int fps) { std::lock_guard<std::mutex> lk(g_mu); g_local_fps = fps; }

// Matchmaking by mod set: only players with the same tag see each other ("" = vanilla / mods that are transferred in battle).
void psp_adhoc_set_network_tag(const char* tag) {
    std::lock_guard<std::mutex> lk(g_mu);
    g_net_tag = tag ? tag : ""; if (g_net_tag.size() > 16) g_net_tag.resize(16);
    g_peers.clear();   // re-learn them under the new tag
}
// Up to 24 bytes of the game module's own (a mode it wants everyone in the group to run, a state checksum), sent in every beacon.
void psp_adhoc_set_game_data(const uint8_t* d, int n) {
    std::lock_guard<std::mutex> lk(g_mu);
    g_game_len = (uint8_t)std::max(0, std::min<int>(n, (int)sizeof g_game_data));
    if (g_game_len) std::memcpy(g_game_data, d, g_game_len);
}
// The game bytes of the other players in this player's group (up to `max`): out[i] gets peer i's bytes, lens[i] their
// count; returns the number of peers in the group (0 when not in a group).
int psp_adhoc_group_game_data(uint8_t (*out)[kAdhocGameDataMax], int* lens, int max, uint8_t (*macs)[6]) {
    std::lock_guard<std::mutex> lk(g_mu);
    if (!g_connected) return 0;
    int k = 0;
    for (auto& [m, p] : g_peers)
        if (p.in_group && !std::strncmp(p.group, g_group, 8)) {
            if (k < max) { std::memcpy(out[k], p.game_data, sizeof p.game_data); lens[k] = p.game_len; if (macs) std::memcpy(macs[k], m.data(), 6); }
            k++;
        }
    return k;
}

static std::atomic<bool> g_test_cap_zero{false};
void psp_adhoc_test_cap_zero(bool on) { g_test_cap_zero = on; }
int psp_adhoc_group_fps_cap() {
    std::lock_guard<std::mutex> lk(g_mu);
    if (!g_connected || g_test_cap_zero) return 0;
    int cap = 0;
    bool any = false;
    for (auto& [m, p] : g_peers)
        if (p.in_group && !std::strncmp(p.group, g_group, 8)) {
            any = true;
            if (p.fps) cap = cap ? std::min<int>(cap, p.fps) : p.fps;
        }
    if (!any) return 0;
    if (g_local_fps) cap = cap ? std::min(cap, g_local_fps) : g_local_fps;
    return cap;
}

// Room search / creation state for a game module's menus (Dissidia's tag team room list column and host Mode Select): this copy hosts a room (a started matching in host mode).
bool psp_adhoc_matching_hosting() {
    std::lock_guard<std::mutex> lk(g_mu);
    for (auto& [id, m] : g_match) if (m.started && m.mode == 1) return true;
    return false;
}
int psp_adhoc_matching_room_count() {   // host: the players in its room (itself, accepted members, overflow members); 0 when not hosting
    std::lock_guard<std::mutex> lk(g_mu);
    for (auto& [id, m] : g_match) if (m.started && m.mode == 1) { int n = 1; for (auto& [mac, p] : m.peers) if (p.s == MPeer::REQ_BY || p.s == MPeer::ACCEPTED || p.s == MPeer::ESTAB || p.s == MPeer::OVERFLOWED) n++; return n; }   // (REQ_BY: a game accepts its room's joins only at the start)
    return 0;
}
bool psp_adhoc_matching_joined() {   // a client-mode matching is in a room: its host accepted it (ESTAB) or holds its join (REQ_OF, an overflow member too)
    std::lock_guard<std::mutex> lk(g_mu);
    for (auto& [id, m] : g_match) if (m.started && m.mode == 2) for (auto& [mac, p] : m.peers) if (p.s == MPeer::ESTAB || p.s == MPeer::REQ_OF) return true;   // (REQ_OF: our join waits for the host's start: retail's "Please wait while the members are finalized"; an overflow member waits the same way)
    return false;
}
int psp_adhoc_matching_serial() {   // matchings created so far (a new room changes it; a rematch in the same room does not)
    std::lock_guard<std::mutex> lk(g_mu);
    return g_next_match;
}
bool psp_adhoc_matching_active() {   // a room is being hosted or searched (any started matching)
    std::lock_guard<std::mutex> lk(g_mu);
    for (auto& [id, m] : g_match) if (m.started) return true;
    return false;
}
// The rooms a searching copy lists (its client-mode matching's hosts that are still in the hello state), oldest first = the game's list order.
int psp_adhoc_matching_rooms(uint8_t (*macs)[6], int max) {
    std::lock_guard<std::mutex> lk(g_mu);
    std::vector<std::pair<int64_t, Mac>> v;
    for (auto& [id, m] : g_match) if (m.started && m.mode == 2) for (auto& [mac, p] : m.peers) if (p.s == MPeer::HELLO) v.emplace_back(p.first_seen, mac);
    std::sort(v.begin(), v.end());
    int k = 0; for (auto& e : v) { if (k < max) std::memcpy(macs[k], e.second.data(), 6); k++; }
    return k;
}
// The game bytes (beacon) of any player this copy has heard, in or out of its group; returns their length (0 = none).
int psp_adhoc_peer_game_data(const uint8_t mac[6], uint8_t out[kAdhocGameDataMax]) {
    std::lock_guard<std::mutex> lk(g_mu);
    Mac k; std::memcpy(k.data(), mac, 6);
    auto it = g_peers.find(k); if (it == g_peers.end()) return 0;
    std::memcpy(out, it->second.game_data, sizeof it->second.game_data); return it->second.game_len;
}

int64_t psp_adhoc_ptp_idle_ms() {
    const int64_t t = g_ptp_data_us.load();
    return t ? (now_us() - t) / 1000 : INT64_MAX;
}
bool psp_adhoc_connected() {
    if (psp_adhoc_pro::active()) return psp_adhoc_pro::connected();   // the game has joined an ad-hoc group (lobby or match): pausing would stall the other players
    std::lock_guard<std::mutex> lk(g_mu);
    return g_connected;
}

bool psp_adhoc_retail_mode() { return psp_adhoc_pro::retail_mode(); }
void psp_adhoc_set_retail_veto(const char* (*fn)()) { psp_adhoc_pro::set_retail_veto(fn); }
bool psp_adhoc_retail_configured() { return psp_adhoc_pro::retail_configured(); }
bool psp_adhoc_in_session() {
    if (psp_adhoc_pro::active()) return psp_adhoc_pro::in_session();
    std::lock_guard<std::mutex> lk(g_mu);
    if (!g_connected) return false;
    for (auto& [m, p] : g_peers)
        if (p.in_group && !std::strncmp(p.group, g_group, 8)) return true;
    return false;
}

// UTF-8 cut to at most `max` bytes on a character boundary (a beacon carries 31 bytes of nickname).
static std::string utf8_cut(const std::string& s, size_t max) {
    if (s.size() <= max) return s;
    size_t n = max;
    while (n > 0 && (static_cast<unsigned char>(s[n]) & 0xC0) == 0x80) n--;
    return s.substr(0, n);
}

void psp_adhoc_set_nickname(const char* utf8) {
    psp_adhoc_pro::set_nickname(utf8);
    const char* forced = ENV_HOT("PSPRECOMP_ADHOC_NICK");
    std::lock_guard<std::mutex> lk(g_mu);
    g_game_nick = utf8_cut(utf8 ? utf8 : "", 31);
    if (forced && *forced) return;
    const std::string n = g_game_nick.empty() ? std::string("Player") : g_game_nick;
    if (n == g_nick) return;
    std::snprintf(g_nick, sizeof g_nick, "%s", n.c_str());
    if (g_net_ready) ANOTE("nickname \"%s\"", g_nick);
}

std::vector<std::string> psp_adhoc_group_nicks() {
    if (psp_adhoc_pro::active()) return psp_adhoc_pro::group_nicks();
    std::vector<std::string> out;
    std::lock_guard<std::mutex> lk(g_mu);
    if (!g_connected) return out;
    for (auto& [m, p] : g_peers)
        if (p.in_group && !std::strncmp(p.group, g_group, 8)) out.emplace_back(p.nick);
    return out;
}

std::string psp_adhoc_group_key() {
    if (psp_adhoc_pro::active()) return psp_adhoc_pro::group_key();
    std::lock_guard<std::mutex> lk(g_mu);
    if (!g_connected) return "";
    // the same for every member: where they meet (server + room, or LAN) and the game's group name
    std::string k = g_relay_mode ? g_cfg_server + "/" + g_cfg_room : std::string("lan");
    k += '/';
    k.append(g_group, strnlen(g_group, 8));
    return k;
}

int psp_adhoc_group_size() {
    if (psp_adhoc_pro::active()) return psp_adhoc_pro::group_size();
    std::lock_guard<std::mutex> lk(g_mu);
    if (!g_connected) return 0;
    int n = 1;
    for (auto& [m, p] : g_peers)
        if (p.in_group && !std::strncmp(p.group, g_group, 8)) n++;
    return n;
}

// The event of a Connect / Disconnect / Scan call waits for the thread that called (`since` us ago). Not for one that ended,
// and 15 s at most (stalls of 3.7 s were seen): every later event is behind it.
bool psp_adhoc_ctl_held(const void* owner, int64_t since) {
    static const bool old = ENV_HOT("PSPRECOMP_ADHOC_CTLOWNER_OLD") != nullptr;
    return !old && owner && owner != sched_current_thread() && static_cast<const PspThread*>(owner)->status != DEAD && since < 15000000;
}
// Test aid PSPRECOMP_ADHOC_TEST_CREATE_STALL_MS=<ms>[:<characters>]: the calling thread is late; only for groups whose name starts with one of them.
void psp_adhoc_test_create_stall(char first) {
    const char* t = ENV_HOT("PSPRECOMP_ADHOC_TEST_CREATE_STALL_MS"); if (!t) return;
    const char* only = std::strchr(t, ':');
    if (!only || (first && std::strchr(only + 1, first))) std::this_thread::sleep_for(std::chrono::milliseconds(std::atoi(t)));
}

void (*g_pump_hook)(uint8_t* rdram) = nullptr;
void psp_adhoc_set_pump_hook(void (*hook)(uint8_t* rdram)) { g_pump_hook = hook; }
void psp_adhoc_run_pump_hook(uint8_t* rdram) { if (g_pump_hook) g_pump_hook(rdram); }
void psp_adhoc_pump(uint8_t* rdram, recomp_context* ctx) {
    if (psp_adhoc_pro::active()) { psp_adhoc_pro::pump(rdram, ctx); return; }
    if (!g_mac_known) return;   // from the first save load on: the game module gets its files ready before the lobby
    if (g_pumping.exchange(true)) return;
    psp_adhoc_run_pump_hook(rdram);   // the game module's game-thread work, before the queued callbacks run
    for (;;) {
        Ev e;
        {
            std::lock_guard<std::mutex> lk(g_mu);
            if (g_events.empty()) break;
            // The game stores its new state after its Create / Join call returns: another thread's pump must not run the handler before that.
            const Ev& h = g_events.front();
            if (psp_adhoc_ctl_held(h.owner, now_us() - h.queued)) break;
            e = std::move(g_events.front());
            g_events.pop_front();
        }
        if (!e.func) continue;
        FuncPtr fn = RECOMP_LOOKUP(e.func);
        if (!fn) { ANOTE("callback 0x%08X not found", e.func); continue; }
        if (!g_scratch) g_scratch = psp_alloc_kernel_memory(SCRATCH_SIZE);
        if (!g_scratch) break;

        int32_t sv[10] = {ctx->r[4], ctx->r[5], ctx->r[6], ctx->r[7], ctx->r[8], ctx->r[9], ctx->r[10], ctx->r[11], ctx->r[31], ctx->r[2]};
        if (e.kind == 0) {  // handler(flag, error, arg)
            ctx->r[4] = e.a; ctx->r[5] = e.b; ctx->r[6] = (int32_t)e.arg;
            ANOTE("adhocctl event %d -> handler 0x%08X", e.a, e.func);
        } else {  // callback(id, event, mac*, optlen, opt*)
            uint32_t macp = g_scratch, optp = g_scratch + 0x10;
            psp_wmark_range(psp_off(macp), static_cast<uint32_t>(6)), std::memcpy(gp(rdram, macp), e.mac.data(), 6);
            uint32_t n = (uint32_t)std::min<size_t>(e.data.size(), SCRATCH_SIZE - 0x20);
            if (n) psp_wmark_range(psp_off(optp), static_cast<uint32_t>(n)), std::memcpy(gp(rdram, optp), e.data.data(), n);
            ctx->r[4] = e.a; ctx->r[5] = e.b; ctx->r[6] = (int32_t)macp; ctx->r[7] = (int32_t)n;
            ctx->r[8] = (int32_t)optp;
        }
        ctx->r[31] = 0;
        fn(rdram, ctx);
        ctx->r[4] = sv[0]; ctx->r[5] = sv[1]; ctx->r[6] = sv[2]; ctx->r[7] = sv[3];
        ctx->r[8] = sv[4]; ctx->r[9] = sv[5]; ctx->r[10] = sv[6]; ctx->r[11] = sv[7];
        ctx->r[31] = sv[8]; ctx->r[2] = sv[9];
    }
    g_pumping.store(false);
}

// ---- PPSSPP-compatible mode (psp_adhoc_pro.cpp): every entry point the pro transport implements is registered through reg_d, which sends the
// call to it while the pro mode is active (latched at sceNetAdhocInit) and to the DSAH / relay handler below otherwise. ----
namespace {
constexpr int MAX_DISP = 64;
HleFunc g_disp_dsah[MAX_DISP], g_disp_pro[MAX_DISP];
int g_disp_n = 0;
template <int N> void disp_fn(uint8_t* r, recomp_context* c) { (psp_adhoc_pro::active() ? g_disp_pro[N] : g_disp_dsah[N])(r, c); }
template <int N> void disp_init_fn(uint8_t* r, recomp_context* c) { psp_adhoc_pro::latch(); (psp_adhoc_pro::active() ? g_disp_pro[N] : g_disp_dsah[N])(r, c); }
template <int... I> constexpr std::array<HleFunc, sizeof...(I)> make_disp(std::integer_sequence<int, I...>) { return {{&disp_fn<I>...}}; }
template <int... I> constexpr std::array<HleFunc, sizeof...(I)> make_disp_init(std::integer_sequence<int, I...>) { return {{&disp_init_fn<I>...}}; }
void reg_d(const char* name, HleFunc dsah) {
    static const auto table = make_disp(std::make_integer_sequence<int, MAX_DISP>{});
    static const auto table_init = make_disp_init(std::make_integer_sequence<int, MAX_DISP>{});
    HleFunc pro = psp_adhoc_pro::lookup(name);
    if (!pro || g_disp_n >= MAX_DISP) { psp_hle_register(name, dsah); return; }
    const int n = g_disp_n++;
    g_disp_dsah[n] = dsah; g_disp_pro[n] = pro;
    psp_hle_register(name, std::strcmp(name, "sceNetAdhocInit") == 0 ? table_init[n] : table[n]);
}
}  // namespace

void psp_hle_register_adhoc() {
    const char* en = ENV_HOT("PSPRECOMP_ADHOC");
    if (en && en[0] == '0') return;  // leave the old no-op stubs in place
    // helpers
    reg_d("sceWlanGetEtherAddr", h_GetEtherAddr);
    reg_d("sceNetGetLocalEtherAddr", h_GetEtherAddr);
    reg_d("sceWlanGetSwitchState", h_WlanSwitch);
    reg_d("sceNetEtherNtostr", h_EtherNtostr);
    // adhoc
    reg_d("sceNetAdhocInit", h_AdhocInit);
    reg_d("sceNetAdhocTerm", h_AdhocTerm);
    reg_d("sceNetAdhocPdpCreate", t_h_PdpCreate);
    reg_d("sceNetAdhocPdpDelete", t_h_PdpDelete);
    reg_d("sceNetAdhocPdpSend", t_h_PdpSend);
    reg_d("sceNetAdhocPdpRecv", t_h_PdpRecv);
    reg_d("sceNetAdhocGetPdpStat", t_h_GetPdpStat);
    reg_d("sceNetAdhocPtpListen", t_h_PtpListen);
    reg_d("sceNetAdhocPtpOpen", t_h_PtpOpen);
    reg_d("sceNetAdhocPtpConnect", t_h_PtpConnect);
    reg_d("sceNetAdhocPtpAccept", t_h_PtpAccept);
    reg_d("sceNetAdhocPtpSend", t_h_PtpSend);
    reg_d("sceNetAdhocPtpRecv", t_h_PtpRecv);
    reg_d("sceNetAdhocPtpFlush", t_h_PtpFlush);
    reg_d("sceNetAdhocPtpClose", t_h_PtpClose);
    reg_d("sceNetAdhocGetPtpStat", t_h_GetPtpStat);
    // adhocctl
    reg_d("sceNetAdhocctlInit", h_CtlInit);
    reg_d("sceNetAdhocctlTerm", h_CtlTerm);
    reg_d("sceNetAdhocctlAddHandler", h_CtlAddHandler);
    reg_d("sceNetAdhocctlDelHandler", h_CtlDelHandler);
    reg_d("sceNetAdhocctlConnect", h_CtlConnect);
    reg_d("sceNetAdhocctlCreate", h_CtlConnect);
    reg_d("sceNetAdhocctlJoin", h_CtlJoin);
    reg_d("sceNetAdhocctlDisconnect", t_h_CtlDisconnect);
    reg_d("sceNetAdhocctlScan", h_CtlScan);
    reg_d("sceNetAdhocctlGetScanInfo", h_CtlGetScanInfo);
    reg_d("sceNetAdhocctlGetPeerList", h_CtlGetPeerList);
    reg_d("sceNetAdhocctlGetPeerInfo", h_CtlGetPeerInfo);
    // matching
    reg_d("sceNetAdhocMatchingInit", h_MInit);
    reg_d("sceNetAdhocMatchingTerm", h_MTerm);
    reg_d("sceNetAdhocMatchingCreate", h_MCreate);
    reg_d("sceNetAdhocMatchingStart", h_MStart);
    reg_d("sceNetAdhocMatchingStop", t_h_MStop);
    reg_d("sceNetAdhocMatchingDelete", t_h_MDelete);
    reg_d("sceNetAdhocMatchingSelectTarget", t_h_MSelect);
    reg_d("sceNetAdhocMatchingCancelTarget", t_h_MCancel);
    reg_d("sceNetAdhocMatchingSendData", t_h_MSendData);
    reg_d("sceNetAdhocMatchingSetHelloOpt", h_MSetHelloOpt);
}

void psp_adhoc_hold_peers(int64_t until_us) { g_hold_until.store(until_us); }   // now_us() clock (steady_clock microseconds); 0 = release
void psp_adhoc_test_drop_window(int64_t from_us, int64_t until_us) {   // test aid (see test_dropping)
    g_test_drop_from.store(from_us); g_test_drop_until.store(until_us);
}
static std::atomic<int64_t> g_notice_at{-100000000};
static int (*g_notice_y_fn)() = nullptr;   // the game says where a notice is out of the way right now (ge_draw_toast's y; negative = from the bottom)
void psp_net_notice_set_y_fn(int (*fn)()) { g_notice_y_fn = fn; }
// ---- network notices: one line on screen (and in the log), at most once per min_interval_s per key ----
void psp_net_notice(const char* key, int min_interval_s, const char* fmt, ...) {
    static std::mutex mu;
    static std::map<std::string, int64_t> last;
    char buf[600];
    va_list ap;
    va_start(ap, fmt);
    std::vsnprintf(buf, sizeof buf, fmt, ap);
    va_end(ap);
    std::string msg = buf;
    if (!ENV_HOT("PSPRECOMP_ADHOC_MSG_OLD")) {   // the toast box does not wrap: break lines of more than 78 characters at a space
        std::string out; size_t col = 0;
        for (size_t i = 0; i < msg.size();) {
            size_t e = msg.find_first_of(" \n", i); if (e == std::string::npos) e = msg.size();
            const size_t w = e - i;
            if (col && col + 1 + w > 78) { out += '\n'; col = 0; } else if (col) { out += ' '; col++; }
            out.append(msg, i, w); col += w;
            if (e < msg.size() && msg[e] == '\n') { out += '\n'; col = 0; }
            i = e + 1;
        }
        msg = out;
    }
    const int64_t t = now_us();
    {
        std::lock_guard<std::mutex> lk(mu);
        auto it = last.find(key ? key : "");
        if (it != last.end() && t - it->second < (int64_t)min_interval_s * 1000000) return;
        last[key ? key : ""] = t;
    }
    std::fprintf(stderr, "[NET] %s\n", msg.c_str());
    ge_draw_toast(msg.c_str(), msg.find('\n') == std::string::npos ? 6000 : 9000, g_notice_y_fn ? g_notice_y_fn() : 34);   // 34: under a menu's heading, not over it
    g_notice_at.store(t, std::memory_order_relaxed);
}
bool psp_net_notice_showing() { return now_us() - g_notice_at.load(std::memory_order_relaxed) < 6000000; }

// The worst of the paths to `macs` (to every player of our group: n = 0, or none of them has a ping yet).
// Loss: the pings lost since a player joined, in 1/1000 (a ping is lost when either direction loses it); 0 with fewer
// than 30 pings sent (half a minute in the room). The last two pings are not counted (their answers may still be on
// the way). Jitter: how far single round trips are from the smoothed one, on average, on the slowest path.
int psp_adhoc_ping_stats(const uint8_t (*macs)[6], int n, int* jitter_ms, int* loss_permille) {
    std::lock_guard<std::mutex> lk(g_mu);
    double worst = -1, slow = -1, var = -1;
    int lost = 0;
    for (bool all = n <= 0; g_connected; all = true) {
        for (auto& [mac, st] : g_ping) {
            if (!st.ever || !same_group(mac)) continue;
            bool counts = all;
            for (int i = 0; i < n && !counts; i++) counts = !std::memcmp(macs[i], mac.data(), 6);
            if (!counts) continue;
            if (st.asked >= 32) lost = std::max(lost, (int)(1000.0 * std::max(0.0, double(st.asked - 2) - st.answered) / (st.asked - 2)));
            if (st.srtt_ms < 0) continue;
            worst = std::max(worst, st.srtt_ms);
            if (st.srtt_ms + 2 * st.var_ms > slow) { slow = st.srtt_ms + 2 * st.var_ms; var = st.var_ms; }
        }
        if (all || worst >= 0) break;
    }
    if (jitter_ms) *jitter_ms = var < 0 ? -1 : (int)(var + 0.5);
    if (loss_permille) *loss_permille = lost;
    return worst < 0 ? -1 : (int)(worst + 0.5);
}
int psp_adhoc_ping_ms() { return psp_adhoc_ping_stats(nullptr, 0, nullptr, nullptr); }
int psp_adhoc_ping_loss_permille() { int v = 0; psp_adhoc_ping_stats(nullptr, 0, nullptr, &v); return v; }
int psp_adhoc_ping_jitter_ms() { int v = -1; psp_adhoc_ping_stats(nullptr, 0, &v, nullptr); return v; }
// ---- side channel for game modules (see handle_pdp) ----
void psp_adhoc_local_mac(uint8_t out[6]) { if (psp_adhoc_pro::active()) { psp_adhoc_pro::local_mac(out); return; } std::lock_guard<std::mutex> lk(g_mu); std::memcpy(out, g_mac.data(), 6); }
int psp_adhoc_group_macs(uint8_t (*out)[6], char (*nicks)[32], int max) {
    if (psp_adhoc_pro::active()) return psp_adhoc_pro::group_macs(out, nicks, max);
    std::lock_guard<std::mutex> lk(g_mu);
    if (!g_connected) return 0;
    int k = 0;
    for (auto& [m, p] : g_peers)
        if (p.in_group && !std::strncmp(p.group, g_group, 8)) {
            if (k < max) { std::memcpy(out[k], m.data(), 6); if (nicks) { std::strncpy(nicks[k], p.nick, 31); nicks[k][31] = 0; } }
            k++;
        }
    return k;
}
void psp_adhoc_side_send(const uint8_t mac[6], uint16_t chan, const uint8_t* d, int n) {
    if (psp_adhoc_pro::active()) { psp_adhoc_pro::ext_side_send(mac, chan, d, n); return; }
    std::lock_guard<std::mutex> lk(g_mu);
    if (!g_connected || n < 0 || n > 0x1000) return;
    Mac dst; std::memcpy(dst.data(), mac, 6);
    if (is_bcast(dst)) dst = everyone();
    std::vector<uint8_t> b;
    b.insert(b.end(), dst.begin(), dst.end());
    put16(b, (uint16_t)(SIDE_PORT0 + chan)); put16(b, (uint16_t)(SIDE_PORT0 + chan));
    b.insert(b.end(), d, d + n);
    send_to_mac(dst, T_PDP, b);
}
int psp_adhoc_side_recv(uint16_t chan, uint8_t src[6], uint8_t* buf, int max) {
    if (psp_adhoc_pro::active()) return psp_adhoc_pro::ext_side_recv(chan, src, buf, max);
    std::lock_guard<std::mutex> lk(g_mu);
    for (auto it = g_side_q.begin(); it != g_side_q.end(); ++it) {
        if (it->chan != chan) continue;
        const int n = std::min<int>(max, (int)it->data.size());
        std::memcpy(buf, it->data.data(), n); std::memcpy(src, it->src.data(), 6);
        g_side_q.erase(it);
        return n;
    }
    return -1;
}

// The nickname of the peer with this MAC (the out-of-sync notice names who differs); "" when unknown or the peer table is busy.
std::string psp_adhoc_peer_nick(const uint8_t* mac) {
    if (psp_adhoc_pro::active()) return psp_adhoc_pro::peer_nick(mac);
    // The network thread has the lock now and then: the last known name then, not none (a name on the screen blinked to
    // "PLAYER 2" for a frame). PSPRECOMP_ADHOC_NICKLAST_OLD=1: none, as before.
    static const bool old = std::getenv("PSPRECOMP_ADHOC_NICKLAST_OLD") != nullptr;
    static thread_local std::map<Mac, std::string> last;
    Mac m{}; std::memcpy(m.data(), mac, 6);
    std::unique_lock<std::mutex> lk(g_mu, std::try_to_lock);
    if (!lk.owns_lock()) return old ? std::string() : last[m];
    auto it = g_peers.find(m);
    return last[m] = it == g_peers.end() ? std::string() : std::string(it->second.nick);
}
