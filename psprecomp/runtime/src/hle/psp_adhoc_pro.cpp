// PPSSPP-compatible ad-hoc transport ("pro" mode). See include/hle/psp_adhoc_pro.h.
//
// Ported behaviour-for-behaviour from PPSSPP (Core/HLE/proAdhoc.cpp, sceNetAdhoc.cpp, sceNetAdhocMatching.cpp, AdhocTransportP2P.cpp,
// proAdhocServer.cpp: the wire formats and the matching state machine), on top of this runtime's guest-callback pump. Isolated from
// psp_hle_adhoc.cpp's DSAH path: psp_hle_adhoc.cpp only dispatches here when the mode is "pro".
//
// Threads: one network thread (server connection, matching timers + inbound matching packets); guest calls take g_mu. Events for guest
// callbacks are queued and run by pump() on a guest thread, like the DSAH path.
#include "hle/psp_adhoc_pro.h"
#include "psp_env_hot.h"
#include "hle/psp_adhoc_pro_server.h"
#include "psp_netplay.h"
#include "hle/psp_upnp.h"
#include "hle/psp_hle.h"
#include "hle/psp_hle_adhoc.h"
#include "hle/psp_hle_kernel.h"
#include "psp_scheduler.h"
#include "psp_memory.h"
#include "recomp.h"
#include "psp_platform.h"

#ifndef _WIN32
#include <fcntl.h>
#include <netdb.h>
#include <netinet/tcp.h>
#include <sys/ioctl.h>
#include <unistd.h>
#include <cerrno>
#endif

#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <deque>
#include <functional>
#include <list>
#include <map>
#include <mutex>
#include <random>
#include <string>
#include <thread>
#include <vector>
#ifndef MSG_NOSIGNAL
#define MSG_NOSIGNAL 0   // Windows has no SIGPIPE (and no MSG_NOSIGNAL)
#endif

bool psp_vfpu_set_accurate_dot(bool on);
bool psp_vfpu_set_dot_pairwise(bool on);
bool psp_vfpu_set_ppsspp_jit(bool on);   // vfpu_ppsspp/psp_vfpu_support.cpp
extern int g_vfpu_native;                   // psp_vfpu_ops.cpp: 2 = inline VFPU code in the recompiled functions
namespace psp_adhoc_pro {
namespace {

using Mac = std::array<uint8_t, 6>;

// ---- PPSSPP error codes (Core/HLE/ErrorCodes.h) ----
constexpr int32_t E_INVALID_SOCKET = (int32_t)0x80410701, E_INVALID_ADDR = (int32_t)0x80410702, E_INVALID_PORT = (int32_t)0x80410703,
                  E_INVALID_DATALEN = (int32_t)0x80410705, E_WOULD_BLOCK = (int32_t)0x80410709, E_PORT_IN_USE = (int32_t)0x8041070a,
                  E_NOT_CONNECTED = (int32_t)0x8041070B, E_DISCONNECTED = (int32_t)0x8041070c, E_NOT_OPENED = (int32_t)0x8040070D,
                  E_SOCKET_ID_NOT_AVAIL = (int32_t)0x8041070F, E_PORT_NOT_AVAIL = (int32_t)0x80410710, E_INVALID_ARG = (int32_t)0x80410711,
                  E_NOT_INITIALIZED = (int32_t)0x80410712, E_TIMEOUT = (int32_t)0x80410715, E_REFUSED = (int32_t)0x80410718;
constexpr int32_t ME_INVALID_MODE = (int32_t)0x80410801, ME_INVALID_MAXNUM = (int32_t)0x80410803, ME_RXBUF_TOO_SHORT = (int32_t)0x80410804,
                  ME_INVALID_OPTLEN = (int32_t)0x80410805, ME_INVALID_ARG = (int32_t)0x80410806, ME_INVALID_ID = (int32_t)0x80410807,
                  ME_ID_NOT_AVAIL = (int32_t)0x80410808, ME_NO_SPACE = (int32_t)0x80410809, ME_IS_RUNNING = (int32_t)0x8041080A,
                  ME_NOT_RUNNING = (int32_t)0x8041080B, ME_UNKNOWN_TARGET = (int32_t)0x8041080C, ME_TARGET_NOT_READY = (int32_t)0x8041080D,
                  ME_EXCEED_MAXNUM = (int32_t)0x8041080E, ME_REQUEST_IN_PROGRESS = (int32_t)0x8041080F, ME_ALREADY_ESTABLISHED = (int32_t)0x80410810,
                  ME_NOT_INITIALIZED = (int32_t)0x80410813, ME_PORT_IN_USE = (int32_t)0x80410814, ME_INVALID_DATALEN = (int32_t)0x80410816,
                  ME_NOT_ESTABLISHED = (int32_t)0x80410817, ME_DATA_BUSY = (int32_t)0x80410818;
constexpr int32_t CE_ALREADY_CONNECTED = (int32_t)0x80410b02, CE_INVALID_ARG = (int32_t)0x80410B04, CE_ALREADY_INITIALIZED = (int32_t)0x80410b07,
                  CE_NOT_INITIALIZED = (int32_t)0x80410b08, CE_BUSY = (int32_t)0x80410b10;

// ---- adhocctl events / states ----
constexpr int EV_ERROR = 0, EV_CONNECT = 1, EV_DISCONNECT = 2, EV_SCAN = 3;
enum CtlState { S_DISCONNECTED = 0, S_CONNECTED = 1, S_SCANNING = 2, S_CONNECTING = 3 };

// ---- pro adhoc server opcodes ----
constexpr uint8_t OP_PING = 0, OP_LOGIN = 1, OP_CONNECT = 2, OP_DISCONNECT = 3, OP_SCAN = 4, OP_SCAN_COMPLETE = 5, OP_CONNECT_BSSID = 6, OP_CHAT = 7;
constexpr size_t LOGIN_LEN = 1 + 6 + 128 + 9, S2C_CONNECT_LEN = 1 + 128 + 6 + 4, S2C_DISCONNECT_LEN = 5, S2C_SCAN_LEN = 1 + 8 + 6,
                 S2C_BSSID_LEN = 7, S2C_CHAT_LEN = 1 + 64 + 128;
constexpr int64_t PING_US = 2000000;   // PSP_ADHOCCTL_PING_TIMEOUT
constexpr int SERVER_DEFAULT_PORT = 27312;

// ---- matching ----
constexpr int MM_PARENT = 1, MM_CHILD = 2, MM_P2P = 3;
constexpr int PEER_OFFER = 1, PEER_PARENT = 2, PEER_CHILD = 3, PEER_P2P = 4, PEER_IN_REQ = 5, PEER_OUT_REQ = 6, PEER_CANCEL = 7;
constexpr uint8_t PK_PING = 0, PK_HELLO = 1, PK_JOIN = 2, PK_ACCEPT = 3, PK_CANCEL = 4, PK_BULK = 5, PK_BULK_ABORT = 6, PK_BIRTH = 7, PK_DEATH = 8, PK_BYE = 9;
constexpr int E_HELLO = 1, E_REQUEST = 2, E_LEAVE = 3, E_DENY = 4, E_CANCEL = 5, E_ACCEPT = 6, E_ESTABLISHED = 7, E_TIMEOUT_EV = 8, E_BYE = 10,
              E_DATA = 11, E_DATA_ACK = 12, E_DATA_TIMEOUT = 13;
constexpr size_t MAX_MATCHING_PEERS = 256;
constexpr int64_t PEER_GONE_US = 11000;
constexpr int PDP_MTU = 65523;
// Extensions between two copies of THIS game (NETSYNC checks, the pad link, mod packs: PSPRECOMP_PRO_EXT=1 / Settings
// "Extras") ride on ONE extra UDP port, tagged with the reserved port number. A PPSSPP peer never opens it and drops
// them; the pad link replaces the game's own exchange, so both players must be this game, hence opt-in.
constexpr int EXT_PORT = 0xFFF0;
constexpr uint16_t TAG_AUX = 0xFFF0, TAG_SIDE0 = 0xFF00, TAG_HANDLER = 0xD1D1;
// The game-data beacon (psp_adhoc_set_modinfo): a few bytes every 2 s to the group on the same extra port, ALSO in PPSSPP-compatible mode with
// Extras off. It does not touch the game's own traffic; a PPSSPP peer drops it (nothing listens there), and an answer tells the sender that the
// other side is a copy of this game, plus which ISO patch (xdelta) its game data comes from.
constexpr uint16_t TAG_MODINFO = 0xFFF1;
void (*g_mi_tick)(void) = nullptr;
size_t (*g_mi_local)(uint8_t* buf, size_t max) = nullptr;
void (*g_mi_peer)(const uint8_t mac[6], const uint8_t* data, size_t len) = nullptr;

enum PtpState { PS_CLOSED = 0, PS_LISTEN = 1, PS_SYN_SENT = 2, PS_SYN_RCVD = 3, PS_ESTABLISHED = 4 };

int64_t now_us() {
    return std::chrono::duration_cast<std::chrono::microseconds>(std::chrono::steady_clock::now().time_since_epoch()).count();
}

std::mutex g_mu;
bool g_log = false;
#define PLOG(...) do { std::fprintf(stderr, "[ADHOC] " __VA_ARGS__); std::fputc('\n', stderr); } while (0)
#define PDBG(...) do { if (g_log) { std::fprintf(stderr, "[ADHOC] " __VA_ARGS__); std::fputc('\n', stderr); } } while (0)

std::string mac_str(const Mac& m) {
    char b[24];
    std::snprintf(b, sizeof b, "%02x:%02x:%02x:%02x:%02x:%02x", m[0], m[1], m[2], m[3], m[4], m[5]);
    return b;
}
std::string ip_str(uint32_t ip_net) {
    char b[24];
    const uint8_t* p = reinterpret_cast<const uint8_t*>(&ip_net);
    std::snprintf(b, sizeof b, "%u.%u.%u.%u", p[0], p[1], p[2], p[3]);
    return b;
}
inline uint8_t* gp(uint8_t* rdram, uint32_t a) { return rdram + psp_off(a); }
inline Mac read_mac(uint8_t* rdram, uint32_t a) { Mac m; std::memcpy(m.data(), gp(rdram, a), 6); return m; }
inline void w32(uint8_t* rdram, uint32_t a, uint32_t v) { std::memcpy(gp(rdram, a), &v, 4); psp_wmark_range(psp_off(a), 4); }
inline void w16(uint8_t* rdram, uint32_t a, uint16_t v) { std::memcpy(gp(rdram, a), &v, 2); psp_wmark_range(psp_off(a), 2); }
inline uint32_t r32(uint8_t* rdram, uint32_t a) { uint32_t v; std::memcpy(&v, gp(rdram, a), 4); return v; }
inline bool is_bcast(const Mac& m) { for (auto b : m) if (b != 0xff) return false; return true; }
inline bool is_zero(const Mac& m) { for (auto b : m) if (b) return false; return true; }

// ---- portable socket helpers ----
#ifdef _WIN32
constexpr int kInProgress = WSAEWOULDBLOCK;
inline int sock_errno() { return WSAGetLastError(); }
inline bool err_again(int e) { return e == WSAEWOULDBLOCK; }
inline bool err_inprogress(int e) { return e == WSAEWOULDBLOCK || e == WSAEINPROGRESS || e == WSAEALREADY; }
inline bool err_refused(int e) { return e == WSAECONNREFUSED; }
void set_nb(int fd) { u_long on = 1; ioctlsocket((SOCKET)fd, FIONBIO, &on); }
#else
inline int sock_errno() { return errno; }
inline bool err_again(int e) { return e == EAGAIN || e == EWOULDBLOCK; }
inline bool err_inprogress(int e) { return e == EINPROGRESS || e == EALREADY || e == EAGAIN || e == EWOULDBLOCK; }
inline bool err_refused(int e) { return e == ECONNREFUSED; }
void set_nb(int fd) { int fl = fcntl(fd, F_GETFL, 0); fcntl(fd, F_SETFL, fl | O_NONBLOCK); }
#endif
void set_int_opt(int fd, int level, int opt, int v) { setsockopt(fd, level, opt, PSP_SOCKOPT_CAST(&v), sizeof v); }
void reuse(int fd) {
    set_int_opt(fd, SOL_SOCKET, SO_REUSEADDR, 1);
#if defined(SO_REUSEPORT) && !defined(_WIN32)
    set_int_opt(fd, SOL_SOCKET, SO_REUSEPORT, 1);
#endif
}
bool is_private_ip(uint32_t ip_net) {
    const uint32_t h = ntohl(ip_net);
    return (h >> 24) == 10 || (h >> 20) == 0xAC1 || (h >> 16) == 0xC0A8 || (h >> 24) == 127 || (h >> 16) == 0xA9FE;
}

// ---- configuration / identity ----
struct Cfg {
    std::string server;        // host[:port]
    int port_offset = 10000;
    uint32_t bind_ip = 0;      // network order, 0 = any
    bool ori_port = false;
    int64_t vis_delay_us = 1230000;
    int64_t min_timeout_us = 0;
    bool forced_first = false;
    int channel = 1;
    bool builtin = false;
    bool ext = false;
    std::string capture;
};
Cfg g_cfg;
bool g_cfg_loaded = false;
Settings g_set;             // Settings > Network (psp_settings.cpp)
FILE* g_cap = nullptr;

const char* envs(const char* k) { const char* e = std::getenv(k); return e && *e ? e : nullptr; }
Settings with_env(Settings s) {
    const char* e;
    if ((e = envs("PSPRECOMP_PRO_SERVER"))) s.server = e;
    if ((e = envs("PSPRECOMP_PRO_PORT_OFFSET"))) s.offset = std::atoi(e);
    if ((e = envs("PSPRECOMP_PRO_MIN_TIMEOUT_MS"))) s.min_timeout_ms = std::atoi(e);
    if ((e = envs("PSPRECOMP_PRO_FORCED_FIRST_CONNECT"))) s.forced_first_connect = e[0] == '1';
    if ((e = envs("PSPRECOMP_PRO_ORIPORT"))) s.ori_port = e[0] == '1';
    if ((e = envs("PSPRECOMP_PRO_CHANNEL"))) s.channel = std::atoi(e);
    if ((e = envs("PSPRECOMP_PRO_BUILTIN_SERVER"))) s.builtin = e[0] == '1';
    if ((e = envs("PSPRECOMP_PRO_EXT"))) s.ext = e[0] == '1';
    if ((e = envs("PSPRECOMP_PRO_NICK"))) s.nick = e;      // (the saved Settings value, via psp_settings.cpp)
    if ((e = envs("PSPRECOMP_PRO_MAC"))) s.mac = e;
    if ((e = envs("PSPRECOMP_ADHOC_NICK"))) s.nick = e;    // the same overrides the DSAH mode has
    if ((e = envs("PSPRECOMP_ADHOC_MAC"))) s.mac = e;
    if (s.server.empty()) s.server = "127.0.0.1";
    return s;
}

void load_cfg() {   // g_mu held
    if (g_cfg_loaded) return;
    g_cfg_loaded = true;
    const Settings s = with_env(g_set);
    g_cfg.server = s.server;
    g_cfg.port_offset = std::clamp(s.offset, 0, 60000);
    g_cfg.ori_port = s.ori_port;
    g_cfg.min_timeout_us = (int64_t)std::max(0, s.min_timeout_ms) * 1000;
    g_cfg.forced_first = s.forced_first_connect;
    g_cfg.channel = s.channel > 0 ? s.channel : 1;   // 0 = automatic: PPSSPP fakes the default channel 1
    g_cfg.builtin = s.builtin;
    g_cfg.ext = s.ext;
    const char* e;
    g_cfg.bind_ip = 0;
    if ((e = envs("PSPRECOMP_PRO_BIND"))) { in_addr a{}; if (inet_pton(AF_INET, e, &a) == 1) g_cfg.bind_ip = a.s_addr; }
    if ((e = envs("PSPRECOMP_PRO_VISDELAY_MS"))) g_cfg.vis_delay_us = (int64_t)std::atoi(e) * 1000;
    if ((e = envs("PSPRECOMP_PRO_CAPTURE")) && !g_cap) { g_cfg.capture = e; g_cap = std::fopen(e, "w"); }
    const char* lg = ENV_HOT("PSPRECOMP_ADHOC_LOG");
    g_log = lg && (lg[0] == '1' || lg[0] == '2');
}
void capture(const char* dir, uint32_t ip, int port, const uint8_t* d, size_t n) {   // g_mu held
    if (!g_cap) return;
    std::fprintf(g_cap, "%lld %s %s:%d %zu ", (long long)(now_us() / 1000), dir, ip_str(ip).c_str(), port, n);
    for (size_t i = 0; i < n; i++) std::fprintf(g_cap, "%02x", d[i]);
    std::fputc('\n', g_cap);
    std::fflush(g_cap);
}

Mac g_mac{};
bool g_mac_set = false;
std::string g_nick;          // the game's player name
char g_product[10] = "ULUS10566";
std::string random_mac_str() {
    std::random_device rd;
    const uint32_t r1 = rd(), r2 = rd();
    char b[24];
    std::snprintf(b, sizeof b, "02:%02x:%02x:%02x:%02x:%02x", (r1 >> 24) & 0xff, (r1 >> 16) & 0xff, (r1 >> 8) & 0xff, r1 & 0xff, r2 & 0xff);
    return b;
}
void ensure_mac() {   // g_mu held
    if (g_mac_set) return;
    g_mac_set = true;
    unsigned m[6];
    const Settings s = with_env(g_set);
    if (!s.mac.empty() && std::sscanf(s.mac.c_str(), "%x:%x:%x:%x:%x:%x", &m[0], &m[1], &m[2], &m[3], &m[4], &m[5]) == 6) {
        for (int i = 0; i < 6; i++) g_mac[i] = (uint8_t)m[i];
    } else {
        const std::string r = random_mac_str();
        std::sscanf(r.c_str(), "%x:%x:%x:%x:%x:%x", &m[0], &m[1], &m[2], &m[3], &m[4], &m[5]);
        for (int i = 0; i < 6; i++) g_mac[i] = (uint8_t)m[i];
    }
}
std::string my_nick() {
    const Settings s = with_env(g_set);
    if (!s.nick.empty()) return s.nick;
    return g_nick.empty() ? "Player" : g_nick;
}

// ---- state ----
std::atomic<bool> g_active{false};
std::atomic<bool> g_active_init{false};
bool g_adhoc_init = false, g_ctl_init = false, g_match_init = false;
std::atomic<bool> g_stop{false};
std::thread g_thread;
bool g_thread_up = false;

struct Ev { const void* owner = nullptr; int64_t queued = 0; int kind = 0; uint32_t func = 0, arg = 0; int a = 0, b = 0; Mac mac{}; std::vector<uint8_t> data; };   // kind 0 handler(flag, error, arg); 1 matching(id, event, mac, optlen, opt)
std::deque<Ev> g_events;
const void* g_ctl_caller = nullptr; int64_t g_ctl_call_t = 0;   // the guest thread of the last connect / disconnect / scan call, and when: psp_adhoc_ctl_held
void ctl_called() { g_ctl_caller = sched_current_thread(); g_ctl_call_t = now_us(); }
std::map<int, std::pair<uint32_t, uint32_t>> g_handlers;
int g_next_handler = 1;

struct Friend {
    Mac mac{};
    char nick[128] = {0};
    uint32_t ip = 0;            // network order
    int port_offset = 0;
    int64_t last_recv = 0;      // 0 = left
    int64_t left_at = 0, visible_at = 0;
};
std::list<Friend> g_friends;
struct Group { char name[8]; Mac bssid; };
std::vector<Group> g_networks, g_new_networks;

int g_state = S_DISCONNECTED;
bool g_in_group = false;      // our CONNECT request went out and no DISCONNECT yet (the server's players belong to us)
char g_group[8] = {0};
Mac g_bssid{};

struct Srv {
    int fd = -1;
    int64_t next_try = 0, last_ping = 0, last_rx = 0;
    std::vector<uint8_t> rx;
    bool want_connect = false; char want_group[8] = {0};
    bool want_scan = false;
    bool sent_connect = false;
} g_srv;
std::string g_srv_status = "not connected";
uint32_t g_my_ip = 0;         // our address toward the server (network order); 0 until connected

Friend* find_friend(const Mac& m) { for (auto& f : g_friends) if (f.mac == m) return &f; return nullptr; }
Friend* find_friend_ip(uint32_t ip) { for (auto& f : g_friends) if (f.ip == ip) return &f; return nullptr; }
bool is_local_mac(const Mac& m) { return m == g_mac; }
// PPSSPP resolveIP / resolveMAC
bool resolve_ip(uint32_t ip, Mac* mac) {
    if (g_my_ip && ip == g_my_ip) { *mac = g_mac; return true; }
    if (Friend* f = find_friend_ip(ip)) { *mac = f->mac; return true; }
    return false;
}
bool resolve_mac(const Mac& mac, uint32_t* ip, int* off) {
    if (mac == g_mac) { *ip = g_my_ip ? g_my_ip : htonl(INADDR_LOOPBACK); if (off) *off = g_cfg.port_offset; return true; }
    if (Friend* f = find_friend(mac)) { *ip = f->ip; if (off) *off = f->port_offset; return true; }
    return false;
}
bool peer_visible(const Friend& f, int64_t now) {
    if (f.last_recv == 0) return f.left_at != 0 && now < f.left_at + PEER_GONE_US && now >= f.visible_at;
    return now >= f.visible_at;
}

template <class F> void drop_ctl_events(F f) {   // g_mu held: a removed handler gets no late event
    g_events.erase(std::remove_if(g_events.begin(), g_events.end(), [&](const Ev& e) { return e.kind == 0 && f(e); }), g_events.end());
}
void queue_ctl(int flag, int err) {
    for (auto& [id, h] : g_handlers) {
        Ev e; e.kind = 0; e.owner = g_ctl_caller; e.queued = g_ctl_call_t; e.func = h.first; e.arg = h.second; e.a = flag; e.b = err;
        g_events.push_back(std::move(e));
    }
}

bool ori_effective() { return g_cfg.ori_port && (psp_upnp_enabled() || envs("PSPRECOMP_PRO_ORIPORT")); }   // PPSSPP: isOriPort = EnableUPnP && UPnPUseOriginalPort
void add_friend(const char* nick, const Mac& mac, uint32_t ip) {   // g_mu held
    const int64_t now = now_us();
    const int off = (ori_effective() && !is_private_ip(ip)) ? 0 : g_cfg.port_offset;
    Friend* f = find_friend(mac);
    if (f) {
        std::memcpy(f->nick, nick, 128); f->nick[127] = 0;
        f->ip = ip; f->port_offset = off;
        if (f->last_recv == 0) f->visible_at = now + g_cfg.vis_delay_us;
        f->last_recv = now; f->left_at = 0;
        return;
    }
    if (g_friends.size() >= 256) return;
    Friend nf;
    nf.mac = mac; std::memcpy(nf.nick, nick, 128); nf.nick[127] = 0; nf.ip = ip; nf.port_offset = off;
    nf.last_recv = now; nf.visible_at = now + g_cfg.vis_delay_us;
    g_friends.push_front(nf);   // PPSSPP links new peers at the head
}

// ================= server client =================
void srv_close(const char* why) {   // g_mu held
    if (g_srv.fd >= 0) { psp_plat::close_socket(g_srv.fd); g_srv.fd = -1; }
    g_srv.rx.clear();
    g_srv.sent_connect = false;
    g_my_ip = 0;
    g_srv_status = why;
    if (g_in_group || g_state != S_DISCONNECTED) {
        const bool was = g_state == S_CONNECTED;
        g_in_group = false;
        g_state = S_DISCONNECTED;
        for (auto& f : g_friends) { f.last_recv = 0; f.left_at = now_us(); }
        if (was) queue_ctl(EV_DISCONNECT, 0);
    }
    g_srv.next_try = now_us() + 1500000;
    PLOG("pro server: %s", why);
}

bool srv_send(const uint8_t* d, size_t n) {   // g_mu held
    if (g_srv.fd < 0) return false;
    capture("srv-tx", 0, 0, d, n);
    size_t off = 0;
    int64_t until = now_us() + 1000000;
    while (off < n) {
        int r = (int)send(g_srv.fd, reinterpret_cast<const char*>(d) + off, n - off, 0);
        if (r > 0) { off += (size_t)r; continue; }
        if (r < 0 && err_again(sock_errno()) && now_us() < until) { std::this_thread::sleep_for(std::chrono::milliseconds(1)); continue; }
        srv_close("send to the server failed");
        return false;
    }
    return true;
}

void srv_login() {   // g_mu held, fd connected
    uint8_t p[LOGIN_LEN] = {0};
    p[0] = OP_LOGIN;
    std::memcpy(p + 1, g_mac.data(), 6);
    const std::string nk = my_nick();
    std::memcpy(p + 7, nk.data(), std::min<size_t>(nk.size(), 127));
    std::memcpy(p + 7 + 128, g_product, 9);
    srv_send(p, sizeof p);
}

void srv_send_connect(const char grp[8]) {
    uint8_t p[9];
    p[0] = OP_CONNECT; std::memcpy(p + 1, grp, 8);
    if (srv_send(p, sizeof p)) g_srv.sent_connect = true;
}

void srv_flush_requests() {   // g_mu held, logged in
    if (g_srv.fd < 0) return;
    if (g_srv.want_connect) { g_srv.want_connect = false; srv_send_connect(g_srv.want_group); }
    if (g_srv.want_scan) { g_srv.want_scan = false; uint8_t o = OP_SCAN; srv_send(&o, 1); }
}

void srv_handle(const uint8_t* p, size_t n) {   // one whole server packet, g_mu held
    capture("srv-rx", 0, 0, p, n);
    switch (p[0]) {
    case OP_CONNECT: {
        if (!g_in_group) { PDBG("server: ignoring a player of a group we are not in"); break; }
        char nick[128]; std::memcpy(nick, p + 1, 128); nick[127] = 0;
        Mac mac; std::memcpy(mac.data(), p + 129, 6);
        uint32_t ip; std::memcpy(&ip, p + 135, 4);
        PLOG("server: player %s [%s] %s", nick, mac_str(mac).c_str(), ip_str(ip).c_str());
        add_friend(nick, mac, ip);
        break;
    }
    case OP_CONNECT_BSSID: {
        std::memcpy(g_bssid.data(), p + 1, 6);
        if (g_state == S_CONNECTING) {
            g_state = S_CONNECTED;
            PLOG("joined group \"%.8s\" (bssid %s)", g_group, mac_str(g_bssid).c_str());
            queue_ctl(EV_CONNECT, 0);
        }
        break;
    }
    case OP_DISCONNECT: {
        uint32_t ip; std::memcpy(&ip, p + 1, 4);
        if (Friend* f = find_friend_ip(ip)) { f->last_recv = 0; f->left_at = now_us(); PLOG("server: player %s left", f->nick); }
        break;
    }
    case OP_SCAN: {
        Group g; std::memcpy(g.name, p + 1, 8); std::memcpy(g.bssid.data(), p + 9, 6);
        if (g_new_networks.size() < 64) g_new_networks.push_back(g);
        break;
    }
    case OP_SCAN_COMPLETE:
        g_networks = g_new_networks; g_new_networks.clear();
        if (g_state == S_SCANNING) g_state = S_DISCONNECTED;
        queue_ctl(EV_SCAN, 0);
        break;
    case OP_CHAT: break;
    default: break;
    }
}

size_t srv_packet_len(uint8_t op) {
    switch (op) {
    case OP_CONNECT: return S2C_CONNECT_LEN;
    case OP_DISCONNECT: return S2C_DISCONNECT_LEN;
    case OP_SCAN: return S2C_SCAN_LEN;
    case OP_SCAN_COMPLETE: return 1;
    case OP_CONNECT_BSSID: return S2C_BSSID_LEN;
    case OP_CHAT: return S2C_CHAT_LEN;
    default: return 0;
    }
}

uint32_t lan_ip() {   // this machine's address toward the internet / LAN (a UDP "connect" sends nothing), network order; 0 if unknown
    const int fd = (int)socket(AF_INET, SOCK_DGRAM, 0);
    if (fd < 0) return 0;
    sockaddr_in a{}; a.sin_family = AF_INET; a.sin_port = htons(53); inet_pton(AF_INET, "192.0.2.1", &a.sin_addr);
    uint32_t ip = 0;
    if (connect(fd, (sockaddr*)&a, sizeof a) == 0) { sockaddr_in l{}; socklen_t ll = sizeof l; if (getsockname(fd, (sockaddr*)&l, &ll) == 0) ip = l.sin_addr.s_addr; }
    psp_plat::close_socket(fd);
    return ip;
}

int connect_server(std::unique_lock<std::mutex>& lk, const std::string& hostport, uint32_t bind_ip, uint32_t* my_ip) {
    std::string host = hostport; int port = SERVER_DEFAULT_PORT;
    const size_t c = host.rfind(':');
    if (c != std::string::npos && host.find(':') == c) { port = std::atoi(host.c_str() + c + 1); host.resize(c); }
    lk.unlock();
    int fd = -1;
    addrinfo hints{}, *res = nullptr;
    hints.ai_family = AF_INET; hints.ai_socktype = SOCK_STREAM;
    if (getaddrinfo(host.c_str(), nullptr, &hints, &res) == 0 && res) {
        sockaddr_in sa = *(sockaddr_in*)res->ai_addr;
        sa.sin_port = htons((uint16_t)port);
        freeaddrinfo(res);
        fd = (int)socket(AF_INET, SOCK_STREAM, 0);
        if (fd >= 0) {
            if (bind_ip) { sockaddr_in b{}; b.sin_family = AF_INET; b.sin_addr.s_addr = bind_ip; b.sin_port = 0; bind(fd, (sockaddr*)&b, sizeof b); }
            set_int_opt(fd, IPPROTO_TCP, TCP_NODELAY, 1);
            set_nb(fd);
            int r = connect(fd, (sockaddr*)&sa, sizeof sa);
            bool ok = r == 0;
            if (!ok && err_inprogress(sock_errno())) {
                pollfd pf{}; pf.fd = fd; pf.events = POLLOUT;
                if (psp_plat::poll_(&pf, 1, 3000) > 0) {
                    int soerr = 0; socklen_t sl = sizeof soerr;
                    getsockopt(fd, SOL_SOCKET, SO_ERROR, (char*)&soerr, &sl);
                    ok = soerr == 0;
                }
            }
            if (ok) {
                sockaddr_in loc{}; socklen_t ll = sizeof loc;
                getsockname(fd, (sockaddr*)&loc, &ll);
                *my_ip = loc.sin_addr.s_addr;
            } else { psp_plat::close_socket(fd); fd = -1; }
        }
    } else if (res) freeaddrinfo(res);
    lk.lock();
    return fd;
}

void srv_service(std::unique_lock<std::mutex>& lk) {   // network thread
    const int64_t now = now_us();
    if (!g_ctl_init) {
        if (g_srv.fd >= 0) srv_close("adhocctl terminated");
        return;
    }
    if (g_srv.fd < 0) {
        if (now < g_srv.next_try) return;
        g_srv.next_try = now + 3000000;
        load_cfg();
        ensure_mac();
        std::string server = g_cfg.server; uint32_t bip = g_cfg.bind_ip;
        if (g_cfg.builtin) {   // our own server: connect to it locally, from the LAN address (so the server tells the others an address they can reach, not 127.0.0.1)
            server = "127.0.0.1";
            if (!bip) bip = lan_ip();
        }
        uint32_t my_ip = 0;
        const int fd = connect_server(lk, server, bip, &my_ip);
        if (!g_ctl_init) { if (fd >= 0) psp_plat::close_socket(fd); return; }
        if (fd < 0) { g_srv_status = "cannot reach " + server; PLOG("pro server: cannot reach %s", server.c_str()); return; }
        g_srv.fd = fd; g_my_ip = my_ip; g_srv.last_ping = now; g_srv.last_rx = now;
        g_srv_status = "connected to " + server;
        PLOG("pro server: connected to %s from %s", server.c_str(), ip_str(my_ip).c_str());
        srv_login();
        srv_flush_requests();
        return;
    }
    // inbound
    uint8_t buf[2048];
    for (;;) {
        int r = (int)recv(g_srv.fd, reinterpret_cast<char*>(buf), sizeof buf, psp_plat::kMsgDontWait);
        if (r > 0) { g_srv.rx.insert(g_srv.rx.end(), buf, buf + r); g_srv.last_rx = now; continue; }
        if (r == 0) { srv_close("the server closed the connection"); return; }
        if (!err_again(sock_errno())) { srv_close("server connection error"); return; }
        break;
    }
    while (!g_srv.rx.empty()) {
        const size_t need = srv_packet_len(g_srv.rx[0]);
        if (!need) { srv_close("unknown packet from the server"); return; }
        if (g_srv.rx.size() < need) break;
        std::vector<uint8_t> pk(g_srv.rx.begin(), g_srv.rx.begin() + need);
        g_srv.rx.erase(g_srv.rx.begin(), g_srv.rx.begin() + need);
        srv_handle(pk.data(), pk.size());
    }
    if (now - g_srv.last_ping >= PING_US) {
        g_srv.last_ping = now;
        uint8_t o = OP_PING;
        srv_send(&o, 1);
    }
}

// ================= PDP =================
struct Pdp {
    int id = 0, fd = -1;
    Mac mac{};
    uint16_t lport = 0;
    int bufsize = 0;
    bool internal = false;   // owned by a matching context
    struct Msg { Mac src; uint16_t sport; std::vector<uint8_t> data; };
    std::deque<Msg> q;
    size_t qbytes = 0;
};
std::map<int, Pdp> g_pdp;
int g_next_sock = 1;
void upnp_sync();
uint16_t g_next_eph = 0x4000;

int g_next_internal = 1000;   // ids of the sockets the game never sees (the extension socket)
int alloc_sock_id() { return g_next_sock++; }

void bind_addr(sockaddr_in& a, int port) {
    a = {}; a.sin_family = AF_INET;
    a.sin_addr.s_addr = g_cfg.bind_ip ? g_cfg.bind_ip : htonl(INADDR_ANY);
    int req = (port + g_cfg.port_offset) & 0xffff;
    if (req == 0 && port > 0) req = 65535;
    a.sin_port = htons((uint16_t)req);
}

int pdp_create(const Mac& mac, int port, int bufsize, bool internal) {   // g_mu held; returns id or error
    load_cfg();
    for (auto& [id, p] : g_pdp) if (port != 0 && p.lport == port) return E_PORT_IN_USE;
    int fd = (int)socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
    if (fd < 0) return E_SOCKET_ID_NOT_AVAIL;
    set_int_opt(fd, SOL_SOCKET, SO_SNDBUF, std::max(bufsize, 0x1000) * 5);
    set_int_opt(fd, SOL_SOCKET, SO_RCVBUF, std::max(bufsize, 0x1000) * 10);
    reuse(fd);
    sockaddr_in a;
    int p = port;
    int rc = -1;
    for (int tries = 0; tries < 32; tries++) {
        if (port == 0) { p = g_next_eph++; if (g_next_eph >= 0xF000) g_next_eph = 0x4000; }
        bind_addr(a, p);
        rc = bind(fd, (sockaddr*)&a, sizeof a);
        if (rc == 0 || port != 0) break;
    }
    if (rc != 0) { PLOG("PDP: cannot bind UDP %d (%d)", p + g_cfg.port_offset, sock_errno()); psp_plat::close_socket(fd); return E_PORT_NOT_AVAIL; }
    set_nb(fd);
    Pdp s; s.id = port == EXT_PORT ? g_next_internal++ : alloc_sock_id(); s.fd = fd; s.mac = mac; s.lport = (uint16_t)p; s.bufsize = bufsize; s.internal = internal;
    const int id = s.id;
    g_pdp[id] = std::move(s);
    upnp_sync();
    PDBG("PDP %d bound to UDP %d (port %d + offset %d)", id, (p + g_cfg.port_offset) & 0xffff, p, g_cfg.port_offset);
    return id;
}

void pdp_close(int id) {
    auto it = g_pdp.find(id);
    if (it == g_pdp.end()) return;
    if (it->second.fd >= 0) psp_plat::close_socket(it->second.fd);
    g_pdp.erase(it);
    upnp_sync();
}

// drain the host socket into the queue (PPSSPP's PdpTakeDatagram: only from players of our group)
void pdp_fill(Pdp& p) {
    static std::vector<uint8_t> big(65536);
    for (int tries = 0; tries < 64; tries++) {
        sockaddr_in sin{}; socklen_t sl = sizeof sin;
        int r = (int)recvfrom(p.fd, reinterpret_cast<char*>(big.data()), (int)big.size(), psp_plat::kMsgDontWait, (sockaddr*)&sin, &sl);
        if (r < 0) return;
        Mac src;
        if (!resolve_ip(sin.sin_addr.s_addr, &src)) { PDBG("PDP %d: datagram from unknown %s dropped", p.id, ip_str(sin.sin_addr.s_addr).c_str()); continue; }
        capture("pdp-rx", sin.sin_addr.s_addr, ntohs(sin.sin_port), big.data(), (size_t)r);
        Pdp::Msg m; m.src = src; m.sport = (uint16_t)(ntohs(sin.sin_port) - g_cfg.port_offset);
        m.data.assign(big.begin(), big.begin() + r);
        p.qbytes += m.data.size();
        p.q.push_back(std::move(m));
    }
}

// one datagram out (the body of sceNetAdhocPdpSend); returns 0 or an error code
int pdp_send(Pdp& p, const Mac& dst, uint16_t dport, const uint8_t* data, int len) {
    if (is_zero(dst) || ((dst[0] & 1) && !is_bcast(dst))) return E_INVALID_ADDR;
    if (dport == 0 || dport == 0xFFFF) return E_INVALID_PORT;
    if (len < 0 || len > PDP_MTU) return E_INVALID_DATALEN;
    if (is_bcast(dst)) {
        const int64_t now = now_us();
        (void)now;
        for (auto& f : g_friends) {
            if (f.last_recv == 0) continue;
            sockaddr_in t{}; t.sin_family = AF_INET; t.sin_addr.s_addr = f.ip; t.sin_port = htons((uint16_t)(dport + f.port_offset));
            capture("pdp-tx", t.sin_addr.s_addr, ntohs(t.sin_port), data, (size_t)len);
            (void)!sendto(p.fd, reinterpret_cast<const char*>(data), len, MSG_NOSIGNAL, (sockaddr*)&t, sizeof t);
        }
        return 0;
    }
    if (is_local_mac(dst)) {   // delivered to our own PDP on that port, as PPSSPP's pdpDeliverLocally
        for (auto& [id, q] : g_pdp)
            if (q.lport == dport) {
                Pdp::Msg m; m.src = g_mac; m.sport = p.lport; m.data.assign(data, data + len);
                q.qbytes += m.data.size(); q.q.push_back(std::move(m));
                break;
            }
        return 0;
    }
    uint32_t ip; int off;
    if (!resolve_mac(dst, &ip, &off)) return 0;   // nobody there: the PSP sends it into the air
    sockaddr_in t{}; t.sin_family = AF_INET; t.sin_addr.s_addr = ip; t.sin_port = htons((uint16_t)(dport + off));
    capture("pdp-tx", ip, ntohs(t.sin_port), data, (size_t)len);
    (void)!sendto(p.fd, reinterpret_cast<const char*>(data), len, MSG_NOSIGNAL, (sockaddr*)&t, sizeof t);
    return 0;
}

// ================= matching =================
struct Member {
    Mac mac{};
    int state = 0, sending = 0, accepting = 0, ack_aborted = 0;
    int64_t lastping = 0, data_timeout_at = 0;
};
struct InMsg { uint8_t op; Mac mac; std::vector<uint8_t> data; };
struct Ctx {
    int id = 0, mode = 0, maxpeers = 0, port = 0, rxbuflen = 0, sock = 0;
    int64_t hello_us = 0, keepalive_us = 0, resend_us = 0, timeout_us = 0;
    int resendcounter = 0;
    uint32_t cb = 0;
    bool running = false;
    std::vector<uint8_t> hello;
    std::list<Member> peers;   // new peers at the front, as PPSSPP's linked list
    std::map<Mac, uint16_t> peer_port;
    int64_t last_hello = 0, last_ping = 0;
    std::deque<InMsg> input;
    Mac mac{};
};
std::map<int, Ctx> g_ctx;
int g_next_ctx = 1;


void spawn(Ctx& c, int event, const Mac& mac, const uint8_t* opt, int optlen) {
    Ev e; e.kind = 1; e.func = c.cb; e.a = c.id; e.b = event; e.mac = mac;
    if (optlen > 0 && opt) e.data.assign(opt, opt + optlen);
    g_events.push_back(std::move(e));
    PDBG("match %d event %d from %s (%d bytes)", c.id, event, mac_str(mac).c_str(), optlen > 0 ? optlen : 0);
}

Member* find_peer(Ctx& c, const Mac& m) { for (auto& p : c.peers) if (p.mac == m) return &p; return nullptr; }
Member* find_state(Ctx& c, int st) { for (auto& p : c.peers) if (p.state == st) return &p; return nullptr; }
int count_children(Ctx& c, bool excl_timedout = false) {
    int n = 0;
    for (auto& p : c.peers) if ((!excl_timedout || p.lastping != 0) && p.state == PEER_CHILD) n++;
    return n;
}
Member* find_p2p(Ctx& c, bool excl_timedout = false) {
    for (auto& p : c.peers) if ((!excl_timedout || p.lastping != 0) && p.state == PEER_P2P) return &p;
    return nullptr;
}
void delete_peer(Ctx& c, const Mac& m) { c.peers.remove_if([&](const Member& p) { return p.mac == m; }); }
Member* add_peer(Ctx& c, const Mac& m, int state) {
    Member p; p.mac = m; p.state = state; p.lastping = now_us();
    c.peers.push_front(p);
    return &c.peers.front();
}
uint32_t count_connected(Ctx& c, bool excl = false) {
    if (c.mode == MM_PARENT) return (uint32_t)count_children(c, excl) + 1;
    if (c.mode == MM_CHILD) { uint32_t n = 1; if (find_state(c, PEER_PARENT)) n += (uint32_t)count_children(c, excl) + 1; return n; }
    return find_p2p(c, excl) ? 2u : 1u;
}

void put32(std::vector<uint8_t>& v, int32_t x) { const uint8_t* p = reinterpret_cast<const uint8_t*>(&x); v.insert(v.end(), p, p + 4); }
int32_t get32i(const uint8_t* p) { int32_t x; std::memcpy(&x, p, 4); return x; }

void ctx_send(Ctx& c, const Mac& mac, const std::vector<uint8_t>& pkt) {   // PdpSend on the matching socket
    auto it = g_pdp.find(c.sock);
    if (it == g_pdp.end()) return;
    auto pp = c.peer_port.find(mac);
    const uint16_t port = pp != c.peer_port.end() ? pp->second : (uint16_t)c.port;
    pdp_send(it->second, mac, port, pkt.data(), (int)pkt.size());
}

void broadcast_ping(Ctx& c) {
    const std::vector<uint8_t> pkt{PK_PING};
    for (auto& f : g_friends) if (f.last_recv != 0) ctx_send(c, f.mac, pkt);
}
void broadcast_hello(Ctx& c) {
    std::vector<uint8_t> pkt{PK_HELLO};
    put32(pkt, (int32_t)c.hello.size());
    pkt.insert(pkt.end(), c.hello.begin(), c.hello.end());
    for (auto& f : g_friends) if (f.last_recv != 0) ctx_send(c, f.mac, pkt);
}
void send_accept(Ctx& c, const Mac& mac, const std::vector<uint8_t>& opt) {
    Member* peer = find_peer(c, mac);
    if (!peer || (peer->state != PEER_CHILD && peer->state != PEER_P2P)) return;
    std::vector<Mac> sibs;
    if (c.mode == MM_PARENT) {
        const int cnt = (int)count_connected(c) - 2;
        for (auto& it : c.peers) { if (&it == peer) continue; if (it.state == PEER_CHILD) sibs.push_back(it.mac); }
        if ((int)sibs.size() != cnt && cnt >= 0) { /* PPSSPP sizes the array from the connected count; the children found are what it fills */ }
        if (cnt < 0) sibs.clear();
    }
    std::vector<uint8_t> pkt{PK_ACCEPT};
    put32(pkt, (int32_t)opt.size());
    put32(pkt, (int32_t)sibs.size());
    pkt.insert(pkt.end(), opt.begin(), opt.end());
    for (auto& s : sibs) pkt.insert(pkt.end(), s.begin(), s.end());
    ctx_send(c, mac, pkt);
    spawn(c, E_ESTABLISHED, mac, nullptr, 0);
}
void send_join(Ctx& c, const Mac& mac, const std::vector<uint8_t>& opt) {
    Member* peer = find_peer(c, mac);
    if (!peer || peer->state != PEER_OUT_REQ) return;
    std::vector<uint8_t> pkt{PK_JOIN};
    put32(pkt, (int32_t)opt.size());
    pkt.insert(pkt.end(), opt.begin(), opt.end());
    ctx_send(c, mac, pkt);
}
void clear_peers(Ctx& c) { c.peers.clear(); }
void send_cancel(Ctx& c, const Mac& mac, const std::vector<uint8_t>& opt) {
    std::vector<uint8_t> pkt{PK_CANCEL};
    put32(pkt, (int32_t)opt.size());
    pkt.insert(pkt.end(), opt.begin(), opt.end());
    ctx_send(c, mac, pkt);
    Member* peer = find_peer(c, mac);
    if (!peer) return;
    if (c.mode == MM_CHILD) clear_peers(c);
    else peer->lastping = now_us();
}
void send_bulk(Ctx& c, const Mac& mac, const std::vector<uint8_t>& data) {
    Member* peer = find_peer(c, mac);
    if (!peer) return;
    std::vector<uint8_t> pkt{PK_BULK};
    put32(pkt, (int32_t)data.size());
    pkt.insert(pkt.end(), data.begin(), data.end());
    ctx_send(c, mac, pkt);
    // P2P transport: no acknowledgement on the wire, DATA_ACK is made locally (PPSSPP's sendBulkDataPacket)
    for (auto& f : g_friends)
        if (f.mac == mac && f.last_recv == 0 && f.left_at != 0) { peer->data_timeout_at = now_us() + c.resend_us * std::max(1, c.resendcounter); return; }
    spawn(c, E_DATA_ACK, mac, nullptr, 0);
}
void send_birth(Ctx& c, const Mac& mac) {
    Member* nb = find_peer(c, mac);
    if (!nb) return;
    std::vector<uint8_t> pkt{PK_BIRTH};
    pkt.insert(pkt.end(), mac.begin(), mac.end());
    for (auto& p : c.peers) {
        if (&p == nb) continue;
        if (p.state != PEER_CHILD) continue;
        ctx_send(c, p.mac, pkt);
        PDBG("matching %d: BIRTH [%s] -> %s", c.id, mac_str(mac).c_str(), mac_str(p.mac).c_str());
    }
}
void send_death(Ctx& c, const Mac& mac) {
    Member* dead = find_peer(c, mac);
    if (!dead) return;
    std::vector<uint8_t> death{PK_DEATH};
    death.insert(death.end(), mac.begin(), mac.end());
    const std::vector<uint8_t> bye{PK_BYE};
    for (auto& p : c.peers) {
        if (&p == dead) ctx_send(c, p.mac, bye);   // "BYE" to the dead child itself (1 byte)
        else if (p.state == PEER_CHILD) ctx_send(c, p.mac, death);
    }
    delete_peer(c, mac);
}
void send_bye_all(Ctx& c) {
    const std::vector<uint8_t> bye{PK_BYE};
    for (auto& p : c.peers)
        if (p.state == PEER_PARENT || p.state == PEER_CHILD || p.state == PEER_P2P || p.state == PEER_CANCEL ||
            (c.mode == MM_CHILD && p.state == PEER_OFFER))
            ctx_send(c, p.mac, bye);
}
void handle_timeouts(Ctx& c, int64_t now) {
    std::vector<Mac> expired;
    for (auto& p : c.peers) {
        if (p.state != 0 && now - p.lastping > c.timeout_us) {
            if ((c.mode == MM_CHILD && p.state == PEER_PARENT) || (c.mode == MM_PARENT && p.state == PEER_CHILD) ||
                (c.mode == MM_P2P && (p.state == PEER_P2P || p.state == PEER_OFFER || p.state == PEER_IN_REQ || p.state == PEER_OUT_REQ || p.state == PEER_CANCEL)))
                expired.push_back(p.mac);
        }
    }
    for (auto& m : expired) {
        spawn(c, E_TIMEOUT_EV, m, nullptr, 0);
        PDBG("matching %d: timed out %s", c.id, mac_str(m).c_str());
        if (c.mode == MM_PARENT) send_death(c, m);
        else send_cancel(c, m, {});
    }
}
void send_queued(Ctx& c) {
    while (!c.input.empty()) {
        InMsg m = std::move(c.input.front());
        c.input.pop_front();
        switch (m.op) {
        case PK_ACCEPT: send_accept(c, m.mac, m.data); break;
        case PK_JOIN: send_join(c, m.mac, m.data); break;
        case PK_CANCEL: send_cancel(c, m.mac, m.data); break;
        case PK_BULK: send_bulk(c, m.mac, m.data); break;
        case PK_BIRTH: send_birth(c, m.mac); break;
        case PK_DEATH: send_death(c, m.mac); break;
        default: break;
        }
    }
}

// ---- inbound matching packets ----
void act_hello(Ctx& c, const Mac& src, const uint8_t* b, int len) {
    if (!((c.mode == MM_CHILD && !find_state(c, PEER_PARENT)) || (c.mode == MM_P2P && !find_p2p(c)))) return;
    if (len < 5) return;
    const int optlen = get32i(b + 1);
    if (optlen < 0 || optlen > len - 5) return;
    Member* peer = find_peer(c, src);
    if (!peer) {
        if (c.peers.size() >= MAX_MATCHING_PEERS) return;
        peer = add_peer(c, src, PEER_OFFER);
    }
    if (peer->state != PEER_OUT_REQ && peer->state != PEER_IN_REQ) spawn(c, E_HELLO, src, optlen > 0 ? b + 5 : nullptr, optlen);
}
void act_join(Ctx& c, const Mac& src, const uint8_t* b, int len) {
    if (c.mode == MM_CHILD) return;
    if ((c.mode == MM_PARENT && count_children(c) < c.maxpeers - 1) || (c.mode == MM_P2P && !find_p2p(c))) {
        if (len >= 5) {
            const int optlen = get32i(b + 1);
            if (optlen >= 0 && optlen <= len - 5) {
                const uint8_t* opt = optlen > 0 ? b + 5 : nullptr;
                Member* peer = find_peer(c, src);
                if (peer && peer->lastping != 0 && c.mode == MM_PARENT && (peer->state == PEER_IN_REQ || peer->state == PEER_CHILD)) return;   // double tap
                if (!peer) {
                    add_peer(c, src, PEER_IN_REQ);
                    spawn(c, E_REQUEST, src, opt, optlen);
                    return;
                }
                peer->state = PEER_IN_REQ; peer->lastping = now_us();
                spawn(c, E_REQUEST, src, opt, optlen);
                return;
            }
        }
    }
    send_cancel(c, src, {});   // auto-reject
}
void post_accept_clean(Ctx& c) {
    c.peers.remove_if([](const Member& p) { return p.state != PEER_CHILD && p.state != PEER_P2P && p.state != PEER_PARENT && p.state != 0; });
}
void post_accept_siblings(Ctx& c, int n, const uint8_t* macs) {
    for (int i = n - 1; i >= 0; i--) {
        Mac m; std::memcpy(m.data(), macs + 6 * i, 6);
        if (Member* p = find_peer(c, m)) { p->state = PEER_CHILD; p->sending = 0; p->lastping = now_us(); }
        else add_peer(c, m, PEER_CHILD);
    }
}
void act_accept(Ctx& c, const Mac& src, const uint8_t* b, int len) {
    if (c.mode == MM_PARENT) return;
    if (!((c.mode == MM_CHILD && !find_state(c, PEER_PARENT)) || (c.mode == MM_P2P && !find_p2p(c)))) return;
    if (len < 9) return;
    const int optlen = get32i(b + 1), sibs = get32i(b + 5);
    if (optlen < 0 || sibs < 0 || (uint64_t)len < 9ull + (uint64_t)optlen + 6ull * (uint64_t)sibs) return;
    Member* req = find_state(c, PEER_OUT_REQ);
    if (!req) return;
    Member* peer = find_peer(c, src);
    if (req != peer) return;
    peer->state = c.mode == MM_CHILD ? PEER_PARENT : PEER_P2P;
    post_accept_clean(c);
    if (c.mode == MM_CHILD) {
        post_accept_siblings(c, sibs, b + 9 + optlen);
        Member self; self.mac = c.mac; self.state = 0; self.lastping = now_us();   // addMember(self): state 0 identifies self
        c.peers.push_front(self);
    }
    std::vector<uint8_t> opt(b + 9, b + 9 + optlen);
    spawn(c, E_ACCEPT, src, optlen > 0 ? opt.data() : nullptr, optlen);
    spawn(c, E_ESTABLISHED, src, nullptr, 0);
}
void act_cancel(Ctx& c, const Mac& src, const uint8_t* b, int len) {
    Member* peer = find_peer(c, src);
    if (!peer) return;
    if (len < 5) return;
    const int optlen = get32i(b + 1);
    if (optlen < 0 || optlen > len - 5) return;
    const uint8_t* opt = optlen > 0 ? b + 5 : nullptr;
    Member* request = find_state(c, PEER_OUT_REQ);
    if (c.mode == MM_CHILD) {
        Member* parent = find_state(c, PEER_PARENT);
        if (request == peer) { spawn(c, E_DENY, src, opt, optlen); peer->state = PEER_OFFER; }
        else if (parent == peer) {
            std::vector<Mac> v;
            for (auto& it : c.peers) if (it.state == PEER_CHILD || it.state == PEER_PARENT) v.push_back(it.mac);
            for (auto& m : v) spawn(c, E_LEAVE, m, opt, optlen);
            clear_peers(c);
        }
    } else if (c.mode == MM_PARENT) {
        if (peer->state == PEER_IN_REQ) { spawn(c, E_CANCEL, src, opt, optlen); peer->state = PEER_OFFER; }
        else if (peer->state == PEER_CHILD) { spawn(c, E_LEAVE, src, opt, optlen); peer->state = PEER_OFFER; }
    } else {
        Member* p2p = find_p2p(c);
        if (request == peer) { spawn(c, E_DENY, src, opt, optlen); peer->state = PEER_OFFER; }
        else if (p2p == peer) { spawn(c, E_LEAVE, src, opt, optlen); peer->lastping = 0; }
        else if (peer->state == PEER_IN_REQ) { spawn(c, E_CANCEL, src, opt, optlen); peer->lastping = 0; }
    }
}
void act_bulk(Ctx& c, const Mac& src, const uint8_t* b, int len) {
    Member* peer = find_peer(c, src);
    if (!peer) return;
    const bool ok = (c.mode == MM_PARENT && peer->state == PEER_CHILD) ||
                    (c.mode == MM_CHILD && (peer->state == PEER_CHILD || peer->state == PEER_PARENT)) ||
                    (c.mode == MM_P2P && peer->state == PEER_P2P);
    if (!ok || len <= 5) return;
    const int dl = get32i(b + 1);
    if (dl > 0 && dl <= len - 5) spawn(c, E_DATA, src, b + 5, dl);
}
void act_birth(Ctx& c, const Mac& src, const uint8_t* b, int len) {
    Member* peer = find_peer(c, src);
    if (!peer || c.mode != MM_CHILD || peer != find_state(c, PEER_PARENT)) return;
    if (len < 7) return;
    Mac m; std::memcpy(m.data(), b + 1, 6);
    if (find_peer(c, m) || m == c.mac) return;
    if (count_children(c) >= c.maxpeers) return;
    add_peer(c, m, PEER_CHILD);
}
void act_death(Ctx& c, const Mac& src, const uint8_t* b, int len) {
    Member* peer = find_peer(c, src);
    if (!peer || c.mode != MM_CHILD || peer != find_state(c, PEER_PARENT)) return;
    if (len < 7) return;
    Mac m; std::memcpy(m.data(), b + 1, 6);
    Member* dead = find_peer(c, m);
    if (!dead || dead->state != PEER_CHILD) return;
    spawn(c, E_LEAVE, m, nullptr, 0);
    delete_peer(c, m);
}
void act_bye(Ctx& c, const Mac& src) {
    Member* peer = find_peer(c, src);
    if (!peer) return;
    if ((c.mode == MM_PARENT && (peer->state == PEER_CHILD || peer->state == PEER_OFFER)) ||
        (c.mode == MM_CHILD && peer->state == PEER_CHILD) ||
        (c.mode == MM_P2P && (peer->state == PEER_P2P || peer->state == PEER_OFFER || peer->state == PEER_IN_REQ || peer->state == PEER_OUT_REQ || peer->state == PEER_CANCEL))) {
        if (c.mode != MM_CHILD) spawn(c, E_BYE, src, nullptr, 0);
        delete_peer(c, src);
    } else if (c.mode == MM_CHILD && peer->state == PEER_PARENT) {
        spawn(c, E_BYE, src, nullptr, 0);
        clear_peers(c);
    }
}

void matching_input(Ctx& c, int64_t now) {   // one pass of PPSSPP's matchingHandleInput
    if ((c.mode == MM_PARENT && count_children(c) < c.maxpeers - 1) || (c.mode == MM_P2P && !find_p2p(c))) {
        if (c.hello_us > 0 && now - c.last_hello >= c.hello_us) { broadcast_hello(c); c.last_hello = now; }
    }
    // pending data timeouts
    for (auto& p : c.peers)
        if (p.data_timeout_at != 0 && now >= p.data_timeout_at) { p.data_timeout_at = 0; spawn(c, E_DATA_TIMEOUT, p.mac, nullptr, 0); }
    handle_timeouts(c, now);
    if (c.keepalive_us > 0 && now - c.last_ping >= c.keepalive_us) { broadcast_ping(c); c.last_ping = now; }
    send_queued(c);
    auto pit = g_pdp.find(c.sock);
    if (pit == g_pdp.end()) return;
    pdp_fill(pit->second);
    while (!pit->second.q.empty()) {
        Pdp::Msg m = std::move(pit->second.q.front());
        pit->second.q.pop_front();
        pit->second.qbytes -= std::min(pit->second.qbytes, m.data.size());
        std::vector<uint8_t> pk = std::move(m.data);
        if ((int)pk.size() > c.rxbuflen) pk.resize((size_t)c.rxbuflen);
        if (pk.empty()) continue;
        if (g_log && pk[0] > 1) PDBG("match %d rx op %u <- %s (%zu bytes)", c.id, pk[0], mac_str(m.src).c_str(), pk.size());
        if (Friend* f = find_friend(m.src)) { if (f->last_recv != 0) f->last_recv = now; }
        if (c.peer_port.size() < MAX_MATCHING_PEERS || c.peer_port.count(m.src)) c.peer_port[m.src] = m.sport;
        const uint8_t* b = pk.data(); const int len = (int)pk.size();
        switch (b[0]) {
        case PK_PING: if (Member* p = find_peer(c, m.src)) p->lastping = now; break;
        case PK_HELLO: act_hello(c, m.src, b, len); break;
        case PK_JOIN: act_join(c, m.src, b, len); break;
        case PK_ACCEPT: act_accept(c, m.src, b, len); break;
        case PK_CANCEL: act_cancel(c, m.src, b, len); break;
        case PK_BULK: act_bulk(c, m.src, b, len); break;
        case PK_BIRTH: act_birth(c, m.src, b, len); break;
        case PK_DEATH: act_death(c, m.src, b, len); break;
        case PK_BYE: act_bye(c, m.src); break;
        default: break;
        }
    }
}

// ================= PTP =================
struct Ptp {
    int id = 0, fd = -1, state = PS_CLOSED;
    Mac lmac{}, pmac{};
    uint16_t lport = 0, pport = 0;
    int bufsize = 0;
    int64_t retry_us = 0; int retry_cnt = 0;
    bool refused = false, listener = false, connect_started = false, bound_port = false;
    int attempts = 0;
    int64_t nobody_since = 0;
};
std::map<int, Ptp> g_ptp;

void tcp_common(int fd, int bufsize) {
    set_int_opt(fd, SOL_SOCKET, SO_SNDBUF, std::max(bufsize, 0x1000) * 5);
    set_int_opt(fd, SOL_SOCKET, SO_RCVBUF, std::max(bufsize, 0x1000) * 10);
    set_int_opt(fd, IPPROTO_TCP, TCP_NODELAY, 1);
    reuse(fd);
}
uint16_t sock_port(int fd) { sockaddr_in a{}; socklen_t l = sizeof a; getsockname(fd, (sockaddr*)&a, &l); return ntohs(a.sin_port); }

void upnp_sync() {   // g_mu held: PPSSPP's UPnP_Add for every PDP port, every PTP listener and every PTP socket opened with a port
    std::vector<PspUpnpPort> v;
    auto add = [&](bool tcp, uint16_t lport) {
        PspUpnpPort pm; pm.tcp = tcp; pm.internal_port = (uint16_t)((lport + g_cfg.port_offset) & 0xffff); pm.external_port = ori_effective() ? lport : pm.internal_port;
        if (std::find(v.begin(), v.end(), pm) == v.end()) v.push_back(pm);
    };
    for (auto& [id, p] : g_pdp) add(false, p.lport);
    for (auto& [id, p] : g_ptp) if (p.listener || p.bound_port) add(true, p.lport);
    psp_upnp_set_ports(v);
}

// has a started non-blocking connect finished? 1 = up, 0 = in progress, -1 = failed (errno out)
int ptp_check_connect(Ptp& p, int* err) {
    pollfd pf{}; pf.fd = p.fd; pf.events = POLLOUT;
    int r = psp_plat::poll_(&pf, 1, 0);
    if (r <= 0) return 0;
    int soerr = 0; socklen_t sl = sizeof soerr;
    getsockopt(p.fd, SOL_SOCKET, SO_ERROR, (char*)&soerr, &sl);
    if (soerr != 0 || (pf.revents & (POLLERR | POLLHUP))) { *err = soerr ? soerr : ECONNREFUSED; return -1; }
    return 1;
}

// PPSSPP's NetAdhocPtp_Connect: 0 connected, else an error code (WOULD_BLOCK for "in progress, ask again")
int ptp_connect_step(Ptp& p) {
    if (p.state == PS_ESTABLISHED) return 0;
    if (p.refused) return E_REFUSED;
    if (p.state == PS_SYN_SENT) {
        int err = 0;
        const int r = ptp_check_connect(p, &err);
        if (r > 0) { p.state = PS_ESTABLISHED; PDBG("PTP %d connected", p.id); return 0; }
        if (r < 0) { p.attempts++; p.refused = true; return E_REFUSED; }
        return E_WOULD_BLOCK;
    }
    if (p.state != PS_CLOSED) return E_NOT_OPENED;
    uint32_t ip; int off;
    if (resolve_mac(p.pmac, &ip, &off)) {
        sockaddr_in sin{}; sin.sin_family = AF_INET; sin.sin_addr.s_addr = ip; sin.sin_port = htons((uint16_t)(p.pport + off));
        capture("ptp-connect", ip, ntohs(sin.sin_port), nullptr, 0);
        int r = connect(p.fd, (sockaddr*)&sin, sizeof sin);
        const int e = sock_errno();
        p.attempts++;
        if (r == 0) { p.state = PS_ESTABLISHED; return 0; }
        if (err_refused(e)) { p.refused = true; return E_REFUSED; }
        if (err_inprogress(e)) { p.state = PS_SYN_SENT; return E_WOULD_BLOCK; }
        p.refused = true; return E_REFUSED;
    }
    const int64_t now = now_us();
    if (p.nobody_since == 0) p.nobody_since = now;
    const int64_t limit = std::max<int64_t>(0, p.retry_us) * (std::max(0, p.retry_cnt) + 1);
    if (now >= p.nobody_since + limit) { p.attempts++; p.refused = true; return E_REFUSED; }
    return E_WOULD_BLOCK;
}

// ================= extensions (between two copies of this game) =================
int g_ext_sock = 0;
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
void (*g_side_handler)(const uint8_t mac[6], const uint8_t* data, size_t len) = nullptr;

void ext_send(const Mac& dst, uint16_t tag, const uint8_t* d, size_t n) {   // g_mu held
    auto it = g_pdp.find(g_ext_sock);
    if ((!g_cfg.ext && tag != TAG_MODINFO) || it == g_pdp.end() || g_state != S_CONNECTED || n > 0x4000) return;
    std::vector<uint8_t> pkt(2 + n);
    pkt[0] = (uint8_t)(tag & 0xff); pkt[1] = (uint8_t)(tag >> 8);
    if (n) std::memcpy(pkt.data() + 2, d, n);
    pdp_send(it->second, dst, (uint16_t)EXT_PORT, pkt.data(), (int)pkt.size());
}
struct ExtOut { Mac src; uint16_t tag; std::vector<uint8_t> data; };
void ext_poll(std::vector<ExtOut>& out) {   // net thread, g_mu held: what arrived on the extension socket
    auto it = g_pdp.find(g_ext_sock);
    if (it == g_pdp.end()) return;
    pdp_fill(it->second);
    while (!it->second.q.empty()) {
        Pdp::Msg m = std::move(it->second.q.front());
        it->second.q.pop_front();
        it->second.qbytes -= std::min(it->second.qbytes, m.data.size());
        if (m.data.size() < 2) continue;
        ExtOut o; o.src = m.src; o.tag = (uint16_t)(m.data[0] | (m.data[1] << 8)); o.data.assign(m.data.begin() + 2, m.data.end());
        if (!g_cfg.ext && o.tag != TAG_MODINFO) continue;   // Extras off: only the game-data beacon is looked at
        if (o.tag >= TAG_SIDE0 && o.tag < TAG_AUX) {
            if (side_q_push(g_side_q, SideMsg{o.src, (uint16_t)(o.tag - TAG_SIDE0), std::move(o.data)})) {}
            else { static int nd = 0; if (++nd <= 10 || nd % 500 == 0) std::fprintf(stderr, "[NET] side channel %u message dropped: queue full (%d dropped)\n", (unsigned)(o.tag - TAG_SIDE0), nd); }
            continue;
        }
        out.push_back(std::move(o));
    }
}

// ================= waiting =================
bool wait_for(uint32_t timeout_us, const std::function<bool()>& pred) {   // pred runs with g_mu held; 0 = forever
    if (timeout_us) { std::lock_guard<std::mutex> lk(g_mu); timeout_us = (uint32_t)std::max<int64_t>(timeout_us, g_cfg.min_timeout_us); }   // "Minimum timeout"
    const int64_t end = timeout_us ? now_us() + timeout_us : 0;
    for (;;) {
        { std::lock_guard<std::mutex> lk(g_mu); if (pred()) return true; }
        if (g_stop.load()) return false;
        if (end && now_us() >= end) return false;
        sched_yield_point();
        std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }
}

void net_thread() {
    std::unique_lock<std::mutex> lk(g_mu);
    while (!g_stop.load()) {
        srv_service(lk);
        const int64_t now = now_us();
        for (auto& [id, c] : g_ctx) if (c.running) matching_input(c, now);
        std::vector<ExtOut> ext;
        if (g_ext_sock) ext_poll(ext);
        void (*handler)(const uint8_t[6], const uint8_t*, size_t) = g_side_handler;
        const bool ext_on_now = g_cfg.ext;
        static int64_t mi_next = 0;
        const bool mi_due = g_mi_local && g_ext_sock && g_state == S_CONNECTED && now >= mi_next;
        const bool idle = !g_adhoc_init && !g_ctl_init && g_srv.fd < 0;   // the game is outside Communications mode
        if (mi_due) mi_next = now + 2000000;
        lk.unlock();
        for (auto& o : ext) {   // outside the lock: these handlers send in turn
            if (o.tag == TAG_MODINFO) { if (g_mi_peer) g_mi_peer(o.src.data(), o.data.data(), o.data.size()); }
            else if (!ext_on_now) continue;
            else if (o.tag == TAG_AUX) psp_netplay_on_message(o.src.data(), o.data.data(), o.data.size());
            else if (o.tag == TAG_HANDLER && handler) handler(o.src.data(), o.data.data(), o.data.size());
        }
        if (mi_due) {   // the game's callbacks run unlocked (they ask for the group's players, which takes g_mu)
            if (g_mi_tick) g_mi_tick();
            uint8_t buf[512];
            const size_t n = g_mi_local(buf, sizeof buf);
            if (n) {
                std::lock_guard<std::mutex> l2(g_mu);
                static const Mac all{0xff, 0xff, 0xff, 0xff, 0xff, 0xff};
                ext_send(all, TAG_MODINFO, buf, n);
            }
        }
        if (!ext.empty()) { std::this_thread::sleep_for(std::chrono::microseconds(100)); lk.lock(); continue; }
        std::this_thread::sleep_for(std::chrono::milliseconds(idle ? 20 : 1));
        lk.lock();
    }
}
void ensure_thread() {   // g_mu held
    if (g_thread_up) return;
    g_thread_up = true;
    g_thread = std::thread(net_thread);
    g_thread.detach();
}

// ================= HLE handlers =================
#define ARG(n) (static_cast<uint32_t>(ctx->r[(n) + 4]))
inline void ret(recomp_context* ctx, int32_t v) { ctx->r[2] = v; }

void h_GetEtherAddr(uint8_t* rdram, recomp_context* ctx) {   // sceWlanGetEtherAddr / sceNetGetLocalEtherAddr
    std::lock_guard<std::mutex> lk(g_mu);
    ensure_mac();
    if (ARG(0)) std::memcpy(gp(rdram, ARG(0)), g_mac.data(), 6);
    ret(ctx, 0);
}


// Retail mode (pro, Extras off: the other player may be PPSSPP): PPSSPP flushes denormal floats to zero and the
// recompiled game does not, so the calling guest thread runs with FTZ + DAZ from sceNetAdhocInit to sceNetAdhocTerm.
// PSPRECOMP_PRO_FTZ=0 / 1 overrides (default: on when Extras are off).
#if defined(__SSE__) || defined(__x86_64__)
#include <xmmintrin.h>
#endif
const char* (*g_retail_veto)() = nullptr;   // psp_adhoc_set_retail_veto
std::atomic<bool> g_retail{false};   // pro mode with Extras off (any peer may be PPSSPP): the game's own exchange, nothing of ours in its inputs
namespace {
unsigned g_saved_fp = 0; bool g_ftz_on = false; unsigned long g_ftz_tid = 0;
void ftz_set(bool on) {
#if defined(__x86_64__) || defined(__i386__)
    if (on && !g_ftz_on) { g_saved_fp = _mm_getcsr(); _mm_setcsr(g_saved_fp | 0x8040u); g_ftz_on = true; }
    else if (!on && g_ftz_on) { _mm_setcsr(g_saved_fp); g_ftz_on = false; }
#elif defined(__aarch64__)
    if (on && !g_ftz_on) { uint64_t v; asm volatile("mrs %0, fpcr" : "=r"(v)); g_saved_fp = (unsigned)v; asm volatile("msr fpcr, %0" :: "r"(v | (1ull << 24))); g_ftz_on = true; }
    else if (!on && g_ftz_on) { asm volatile("msr fpcr, %0" :: "r"((uint64_t)g_saved_fp)); g_ftz_on = false; }
#else
    (void)on;
#endif
}
}

static bool g_dot_saved = true;
static int g_native_saved = -1;   // g_vfpu_native before a retail session lowered it
void h_AdhocInit(uint8_t*, recomp_context* ctx) {
    std::lock_guard<std::mutex> lk(g_mu);
    load_cfg(); ensure_mac(); ensure_thread();
    if (!g_cfg.ext && g_retail_veto) {   // a retail session with a gameplay mod loaded would desync (the other player runs the retail game): not started
        if (const char* why = g_retail_veto()) {
            PLOG("retail mode refused: %s", why);
            psp_net_notice("retail_veto", 5, "%s", why);
            ret(ctx, (int32_t)0x80410001);
            return;
        }
    }
    g_adhoc_init = true;
    g_retail.store(!g_cfg.ext);
    {   // VFPU arithmetic of PPSSPP's x86 JIT (1.19.3) instead of the PSP-exact one. PSPRECOMP_PRO_VDOT: accurate | plain | pair | jit (default in retail mode)
        const char* d = ENV_HOT("PSPRECOMP_PRO_VDOT"); const std::string m = d && d[0] ? d : (g_cfg.ext ? "accurate" : "jit");
        if (m != "accurate") { g_dot_saved = psp_vfpu_set_accurate_dot(false); psp_vfpu_set_dot_pairwise(m == "pair" || m == "jit"); psp_vfpu_set_ppsspp_jit(m == "jit"); PLOG("retail mode: VFPU arithmetic '%s'", m.c_str()); }
        // The recompiled code's inline VFPU ops (issue #159, level 2) are always PSP-exact: they ignore the switch
        // above, so a session on PPSSPP's arithmetic runs without them.
        const char* o = ENV_HOT("PSPRECOMP_PRO_NATIVE_OLD");
        if (m != "accurate" && g_vfpu_native > 1 && !(o && o[0] == '1')) { g_native_saved = g_vfpu_native; g_vfpu_native = 1; PLOG("retail mode: inline VFPU code off"); }
    }
    { const char* f = ENV_HOT("PSPRECOMP_PRO_FTZ"); const bool on = f && f[0] ? f[0] != '0' : !g_cfg.ext; if (on) { ftz_set(true); PLOG("retail mode: FTZ/DAZ on this thread"); } }
    if ((g_cfg.ext || g_mi_local) && !g_ext_sock) { ensure_mac(); const int id = pdp_create(g_mac, EXT_PORT, 0x2000, true); if (id > 0) g_ext_sock = id; }
    PLOG("pro mode: MAC %s, nick \"%s\", server %s, port offset %d%s", mac_str(g_mac).c_str(), my_nick().c_str(), g_cfg.server.c_str(), g_cfg.port_offset,
         g_cfg.bind_ip ? (", bind " + ip_str(g_cfg.bind_ip)).c_str() : "");
    ret(ctx, 0);
}
void h_AdhocTerm(uint8_t*, recomp_context* ctx) {
    std::lock_guard<std::mutex> lk(g_mu);
    for (auto& [id, c] : g_ctx) c.running = false;
    g_ctx.clear();
    std::vector<int> ids; for (auto& [id, p] : g_pdp) ids.push_back(id);
    for (int id : ids) pdp_close(id);
    for (auto& [id, p] : g_ptp) if (p.fd >= 0) psp_plat::close_socket(p.fd);
    g_ptp.clear();
    upnp_sync();
    g_ext_sock = 0;
    g_adhoc_init = false;
    psp_vfpu_set_accurate_dot(g_dot_saved); psp_vfpu_set_dot_pairwise(false); psp_vfpu_set_ppsspp_jit(false);
    if (g_native_saved >= 0) { g_vfpu_native = g_native_saved; g_native_saved = -1; }
    ftz_set(false);
    g_retail.store(false);
    ret(ctx, 0);
}

// ---- adhocctl ----
void h_CtlInit(uint8_t* rdram, recomp_context* ctx) {   // (stacksize, prio, adhocid*)
    std::lock_guard<std::mutex> lk(g_mu);
    if (g_ctl_init) { ret(ctx, CE_ALREADY_INITIALIZED); return; }
    load_cfg(); ensure_mac(); ensure_thread();
    if (ARG(2)) {
        const uint8_t* id = gp(rdram, ARG(2));
        bool ok = true;
        for (int i = 0; i < 9; i++) { char ch = (char)id[4 + i]; if (!((ch >= 'A' && ch <= 'Z') || (ch >= '0' && ch <= '9'))) ok = false; }
        if (ok) { std::memcpy(g_product, id + 4, 9); g_product[9] = 0; }
    }
    g_ctl_init = true;
    if (g_cfg.builtin) psp_adhoc_pro_server::start(); else psp_adhoc_pro_server::stop();
    drop_ctl_events([](const Ev&) { return true; });
    g_srv.next_try = 0;
    PLOG("adhocctl init: product %s", g_product);
    ret(ctx, 0);
}
void h_CtlTerm(uint8_t*, recomp_context* ctx) {
    std::lock_guard<std::mutex> lk(g_mu);
    g_ctl_init = false; g_handlers.clear(); drop_ctl_events([](const Ev&) { return true; });
    if (g_state != S_DISCONNECTED || g_in_group) { uint8_t o = OP_DISCONNECT; srv_send(&o, 1); }
    g_state = S_DISCONNECTED; g_in_group = false; std::memset(g_group, 0, 8);
    g_srv.want_connect = g_srv.want_scan = false;
    for (auto& f : g_friends) { f.last_recv = 0; f.left_at = now_us(); }
    ret(ctx, 0);
}
void h_CtlAddHandler(uint8_t*, recomp_context* ctx) {
    std::lock_guard<std::mutex> lk(g_mu);
    if (!g_ctl_init) { ret(ctx, CE_NOT_INITIALIZED); return; }
    const int id = g_next_handler++;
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
bool valid_group(const char g[8]) {
    for (int i = 0; i < 8; i++) {
        if (g[i] == 0) break;
        const char c = g[i];
        if (!((c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9'))) return false;
    }
    return true;
}
int ctl_connect(const char name[8]) {   // g_mu held
    ctl_called();
    if (!g_ctl_init) return CE_NOT_INITIALIZED;
    if (!valid_group(name)) return CE_INVALID_ARG;
    if (g_state == S_CONNECTED) { queue_ctl(EV_ERROR, CE_ALREADY_CONNECTED); return 0; }
    if (g_state != S_DISCONNECTED) return CE_BUSY;
    std::memcpy(g_group, name, 8);
    g_state = S_CONNECTING;
    g_in_group = true;
    g_friends.clear();
    std::memcpy(g_srv.want_group, name, 8);
    g_srv.want_connect = true;
    srv_flush_requests();
    PDBG("adhocctl connect \"%.8s\"", name);
    return 0;
}
void h_CtlConnect(uint8_t* rdram, recomp_context* ctx) {   // Connect and Create: (group name[8])
    std::unique_lock<std::mutex> lk(g_mu);
    if (!ARG(0)) { ret(ctx, CE_INVALID_ARG); return; }
    char name[8]; std::memcpy(name, gp(rdram, ARG(0)), 8);
    ret(ctx, ctl_connect(name));
    lk.unlock(); psp_adhoc_test_create_stall(name[0]);
}
void h_CtlJoin(uint8_t* rdram, recomp_context* ctx) {   // (scaninfo*): group name at +8
    std::lock_guard<std::mutex> lk(g_mu);
    if (!ARG(0)) { ret(ctx, CE_INVALID_ARG); return; }
    char name[8]; std::memcpy(name, gp(rdram, ARG(0)) + 8, 8);
    ret(ctx, ctl_connect(name));
}
void h_CtlDisconnect(uint8_t*, recomp_context* ctx) {
    std::lock_guard<std::mutex> lk(g_mu);
    ctl_called();
    if (!g_ctl_init) { ret(ctx, CE_NOT_INITIALIZED); return; }
    if (g_state != S_DISCONNECTED || g_in_group) {
        uint8_t o = OP_DISCONNECT;
        srv_send(&o, 1);
        g_srv.want_connect = false;
        g_in_group = false;
        PLOG("left group \"%.8s\"", g_group);
    }
    g_state = S_DISCONNECTED; std::memset(g_group, 0, 8);
    for (auto& f : g_friends) { f.last_recv = 0; f.left_at = now_us(); }
    for (auto& [id, c] : g_ctx) c.peers.clear();
    queue_ctl(EV_DISCONNECT, 0);
    ret(ctx, 0);
}
void h_CtlScan(uint8_t*, recomp_context* ctx) {
    std::lock_guard<std::mutex> lk(g_mu);
    ctl_called();
    if (!g_ctl_init) { ret(ctx, CE_NOT_INITIALIZED); return; }
    if (g_state == S_CONNECTED) { g_networks.clear(); queue_ctl(EV_ERROR, CE_ALREADY_CONNECTED); ret(ctx, 0); return; }
    if (g_state != S_DISCONNECTED) { ret(ctx, CE_BUSY); return; }
    g_state = S_SCANNING;
    g_networks.clear(); g_new_networks.clear();
    g_srv.want_scan = true;
    srv_flush_requests();
    ret(ctx, 0);
}
void h_CtlGetScanInfo(uint8_t* rdram, recomp_context* ctx) {   // (int* buflen, void* buf)
    const uint32_t lenp = ARG(0), buf = ARG(1);
    if (!lenp) { ret(ctx, CE_INVALID_ARG); return; }
    std::lock_guard<std::mutex> lk(g_mu);
    const uint32_t SZ = 28;
    if (!buf) { w32(rdram, lenp, (uint32_t)(g_networks.size() * SZ)); ret(ctx, 0); return; }
    const uint32_t n = std::min<uint32_t>(r32(rdram, lenp) / SZ, (uint32_t)g_networks.size());
    for (uint32_t i = 0; i < n; i++) {
        const uint32_t a = buf + i * SZ;
        psp_wmark_range(psp_off(a), static_cast<uint32_t>(SZ)), std::memset(gp(rdram, a), 0, SZ);
        w32(rdram, a, i + 1 < n ? a + SZ : 0);
        w32(rdram, a + 4, (uint32_t)g_cfg.channel);   // WLAN channel (0 is not a valid active one; automatic = 1)
        psp_wmark_range(psp_off(a + 8), static_cast<uint32_t>(8)), std::memcpy(gp(rdram, a + 8), g_networks[i].name, 8);
        psp_wmark_range(psp_off(a + 16), static_cast<uint32_t>(6)), std::memcpy(gp(rdram, a + 16), g_networks[i].bssid.data(), 6);
        w32(rdram, a + 24, 0);
    }
    w32(rdram, lenp, n * SZ);
    ret(ctx, 0);
}
void fill_peer(uint8_t* rdram, uint32_t a, const char* nick, const Mac& mac, uint32_t next) {
    psp_wmark_range(psp_off(a), static_cast<uint32_t>(152)), std::memset(gp(rdram, a), 0, 152);
    w32(rdram, a, next);
    psp_wmark_range(psp_off(a + 4), static_cast<uint32_t>(128)), std::memcpy(gp(rdram, a + 4), nick, 128);
    gp(rdram, a + 4)[127] = 0;
    psp_wmark_range(psp_off(a + 132), static_cast<uint32_t>(6)), std::memcpy(gp(rdram, a + 132), mac.data(), 6);
    w32(rdram, a + 140, 0x0400);
    const uint64_t sys = psp_system_time_us();   // the game drops peers whose last_recv is more than 20 s old: always "just now"
    w32(rdram, a + 144, (uint32_t)(sys & 0xffffffffu));
    w32(rdram, a + 148, (uint32_t)(sys >> 32));
}
void h_CtlGetPeerList(uint8_t* rdram, recomp_context* ctx) {   // (int* buflen, void* buf)
    const uint32_t lenp = ARG(0), buf = ARG(1);
    if (!lenp) { ret(ctx, CE_INVALID_ARG); return; }
    std::lock_guard<std::mutex> lk(g_mu);
    if (!g_ctl_init) { ret(ctx, CE_NOT_INITIALIZED); return; }
    if (g_state == S_DISCONNECTED) { w32(rdram, lenp, 0); ret(ctx, (int32_t)0x80410682); return; }
    const int64_t now = now_us();
    std::vector<const Friend*> ps;
    for (auto& f : g_friends) if (peer_visible(f, now)) ps.push_back(&f);
    const uint32_t SZ = 152;
    if (!buf) { w32(rdram, lenp, (uint32_t)(ps.size() * SZ)); ret(ctx, 0); return; }
    const uint32_t n = std::min<uint32_t>(r32(rdram, lenp) / SZ, (uint32_t)ps.size());
    for (uint32_t i = 0; i < n; i++) fill_peer(rdram, buf + i * SZ, ps[i]->nick, ps[i]->mac, i + 1 < n ? buf + (i + 1) * SZ : 0);
    w32(rdram, lenp, n * SZ);
    ret(ctx, 0);
}
void h_CtlGetPeerInfo(uint8_t* rdram, recomp_context* ctx) {   // (mac*, size, buf*)
    const uint32_t mp = ARG(0), buf = ARG(2);
    if (!mp || !buf) { ret(ctx, CE_INVALID_ARG); return; }
    const Mac m = read_mac(rdram, mp);
    std::lock_guard<std::mutex> lk(g_mu);
    if (m == g_mac) { fill_peer(rdram, buf, my_nick().c_str(), g_mac, 0); ret(ctx, 0); return; }
    Friend* f = find_friend(m);
    if (!f || f->last_recv == 0) { ret(ctx, (int32_t)0x80410716); return; }
    fill_peer(rdram, buf, f->nick, m, 0);
    ret(ctx, 0);
}

// ---- PDP ----
void h_PdpCreate(uint8_t* rdram, recomp_context* ctx) {   // (mac*, port, bufsize, unk)
    std::lock_guard<std::mutex> lk(g_mu);
    if (!g_adhoc_init) { ret(ctx, E_NOT_INITIALIZED); return; }
    ensure_mac();
    const Mac mac = ARG(0) ? read_mac(rdram, ARG(0)) : g_mac;
    const int port = (int)(ARG(1) & 0xffff), bufsize = (int)ARG(2);
    if (bufsize < 0x1000 && bufsize > 0x4000000) { ret(ctx, E_INVALID_ARG); return; }
    ret(ctx, pdp_create(mac, port, bufsize, false));
}
void h_PdpDelete(uint8_t*, recomp_context* ctx) {
    std::lock_guard<std::mutex> lk(g_mu);
    auto it = g_pdp.find((int)ARG(0));
    if (it == g_pdp.end() || it->second.internal) { ret(ctx, E_INVALID_SOCKET); return; }
    pdp_close((int)ARG(0));
    ret(ctx, 0);
}
void h_PdpSend(uint8_t* rdram, recomp_context* ctx) {   // (id, destmac*, port, data, len, timeout, nonblock)
    std::lock_guard<std::mutex> lk(g_mu);
    if (!g_adhoc_init) { ret(ctx, E_NOT_INITIALIZED); return; }
    auto it = g_pdp.find((int)ARG(0));
    if (it == g_pdp.end() || it->second.internal) { ret(ctx, E_INVALID_SOCKET); return; }
    if (!ARG(1)) { ret(ctx, E_INVALID_ARG); return; }
    const uint32_t len = ARG(4);
    if (len > (uint32_t)PDP_MTU || (ARG(3) == 0 && len != 0)) { ret(ctx, E_INVALID_DATALEN); return; }
    static const uint8_t none = 0;
    ret(ctx, pdp_send(it->second, read_mac(rdram, ARG(1)), (uint16_t)ARG(2), len ? gp(rdram, ARG(3)) : &none, (int)len));
}
void h_PdpRecv(uint8_t* rdram, recomp_context* ctx) {   // (id, srcmac*, port*, data, len*, timeout, nonblock)
    const int id = (int)ARG(0);
    const uint32_t macp = ARG(1), portp = ARG(2), data = ARG(3), lenp = ARG(4), timeout = ARG(5);
    const bool nonblock = ARG(6) != 0;
    if (!data || !lenp) { ret(ctx, E_INVALID_ARG); return; }
    auto have = [&] {
        auto it = g_pdp.find(id);
        if (it == g_pdp.end()) return true;
        pdp_fill(it->second);
        return !it->second.q.empty();
    };
    {
        std::lock_guard<std::mutex> lk(g_mu);
        if (!g_adhoc_init) { ret(ctx, E_NOT_INITIALIZED); return; }
        auto it = g_pdp.find(id);
        if (it == g_pdp.end() || it->second.internal) { ret(ctx, E_INVALID_SOCKET); return; }
        if (nonblock && !have()) { ret(ctx, E_WOULD_BLOCK); return; }
    }
    if (!nonblock && !wait_for(timeout, have)) { ret(ctx, E_TIMEOUT); return; }
    std::lock_guard<std::mutex> lk(g_mu);
    auto it = g_pdp.find(id);
    if (it == g_pdp.end()) { ret(ctx, E_INVALID_SOCKET); return; }
    if (it->second.q.empty()) { ret(ctx, E_WOULD_BLOCK); return; }
    Pdp::Msg m = std::move(it->second.q.front());
    it->second.q.pop_front();
    it->second.qbytes -= std::min(it->second.qbytes, m.data.size());
    const uint32_t cap = r32(rdram, lenp);
    const uint32_t n = std::min<uint32_t>(cap, (uint32_t)m.data.size());
    psp_wmark_range(psp_off(data), static_cast<uint32_t>(n)), std::memcpy(gp(rdram, data), m.data.data(), n);
    w32(rdram, lenp, n);
    if (macp) psp_wmark_range(psp_off(macp), static_cast<uint32_t>(6)), std::memcpy(gp(rdram, macp), m.src.data(), 6);
    if (portp) w16(rdram, portp, m.sport);
    ret(ctx, 0);
}
void h_GetPdpStat(uint8_t* rdram, recomp_context* ctx) {   // (int* buflen, void* buf)
    const uint32_t lenp = ARG(0), buf = ARG(1);
    if (!lenp) { ret(ctx, E_INVALID_ARG); return; }
    std::lock_guard<std::mutex> lk(g_mu);
    if (!g_adhoc_init) { ret(ctx, E_NOT_INITIALIZED); return; }
    const uint32_t SZ = 20;
    if (!buf) { w32(rdram, lenp, (uint32_t)(g_pdp.size() * SZ)); ret(ctx, 0); return; }
    const uint32_t n = std::min<uint32_t>(r32(rdram, lenp) / SZ, (uint32_t)g_pdp.size());
    uint32_t i = 0;
    for (auto& [id, s] : g_pdp) {
        if (i >= n) break;
        pdp_fill(s);
        const uint32_t a = buf + i * SZ;
        psp_wmark_range(psp_off(a), static_cast<uint32_t>(SZ)), std::memset(gp(rdram, a), 0, SZ);
        w32(rdram, a, i + 1 < n ? a + SZ : 0);
        w32(rdram, a + 4, (uint32_t)id);
        psp_wmark_range(psp_off(a + 8), static_cast<uint32_t>(6)), std::memcpy(gp(rdram, a + 8), s.mac.data(), 6);
        w16(rdram, a + 14, s.lport);
        w32(rdram, a + 16, (uint32_t)s.qbytes);
        i++;
    }
    w32(rdram, lenp, n * SZ);
    ret(ctx, 0);
}

// ---- PTP ----
int ptp_new_socket(const Mac& mac, int port, int bufsize, bool listen_, int backlog, int64_t rexmt_us, int rexmt_cnt, Ptp** out) {   // g_mu held; id or error
    load_cfg();
    int fd = (int)socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
    if (fd < 0) return E_SOCKET_ID_NOT_AVAIL;
    tcp_common(fd, bufsize);
    sockaddr_in a;
    bind_addr(a, port);
    if (port == 0) a.sin_port = 0;   // an ephemeral port (PPSSPP binds sport = -portOffset)
    if (bind(fd, (sockaddr*)&a, sizeof a) != 0) {
        PLOG("PTP: cannot bind TCP %d (%d)", (int)ntohs(a.sin_port), sock_errno());
        psp_plat::close_socket(fd);
        return E_PORT_NOT_AVAIL;
    }
    if (listen_ && listen(fd, std::max(backlog, 1)) != 0) { psp_plat::close_socket(fd); return E_PORT_NOT_AVAIL; }
    set_nb(fd);
    Ptp p; p.id = alloc_sock_id(); p.fd = fd; p.lmac = mac; p.bufsize = bufsize; p.retry_us = rexmt_us; p.retry_cnt = rexmt_cnt;
    p.lport = (uint16_t)(sock_port(fd) - g_cfg.port_offset);
    p.listener = listen_; p.state = listen_ ? PS_LISTEN : PS_CLOSED; p.bound_port = port != 0;
    const int id = p.id;
    g_ptp[id] = std::move(p);
    *out = &g_ptp[id];
    upnp_sync();
    return id;
}
void h_PtpListen(uint8_t* rdram, recomp_context* ctx) {   // (mac*, port, bufsize, rexmt_int, rexmt_cnt, backlog, unk)
    std::lock_guard<std::mutex> lk(g_mu);
    if (!g_adhoc_init) { ret(ctx, E_NOT_INITIALIZED); return; }
    ensure_mac();
    for (auto& [id, o] : g_ptp) if (o.listener && o.lport == (ARG(1) & 0xffff)) { ret(ctx, E_PORT_IN_USE); return; }
    Ptp* p;
    const int id = ptp_new_socket(ARG(0) ? read_mac(rdram, ARG(0)) : g_mac, (int)(ARG(1) & 0xffff), (int)ARG(2), true, (int)ARG(5), ARG(3), (int)ARG(4), &p);
    if (id > 0) PDBG("PTP %d listening on TCP %d", id, (int)((p->lport + g_cfg.port_offset) & 0xffff));
    ret(ctx, id);
}
void h_PtpOpen(uint8_t* rdram, recomp_context* ctx) {   // (smac*, sport, dmac*, dport, bufsize, rexmt_int, rexmt_cnt, unk)
    std::unique_lock<std::mutex> lk(g_mu);
    if (!g_adhoc_init) { ret(ctx, E_NOT_INITIALIZED); return; }
    ensure_mac();
    if (!ARG(2)) { ret(ctx, E_INVALID_ARG); return; }
    Ptp* p;
    const int id = ptp_new_socket(ARG(0) ? read_mac(rdram, ARG(0)) : g_mac, (int)(ARG(1) & 0xffff), (int)ARG(4), false, 0, ARG(5), (int)ARG(6), &p);
    if (id <= 0) { ret(ctx, id); return; }
    p->pmac = read_mac(rdram, ARG(2)); p->pport = (uint16_t)ARG(3);
    ptp_connect_step(*p);   // PPSSPP starts the connect right away (NetAdhocPtp_Connect(id, rexmt, nonblock))
    const bool wait_first = g_cfg.forced_first && p->attempts <= 1 && p->state == PS_SYN_SENT;
    const uint32_t rexmt = ARG(5);
    if (wait_first) {   // "Forced First Connect": PtpOpen waits one retransmission interval for the connection (PPSSPP: hleDelayResult(.., rexmt_int))
        lk.unlock();
        wait_for(rexmt, [&] { auto it = g_ptp.find(id); return it == g_ptp.end() || ptp_connect_step(it->second) != E_WOULD_BLOCK; });
        ret(ctx, id);
        return;
    }
    ret(ctx, id);
}
void h_PtpConnect(uint8_t*, recomp_context* ctx) {   // (id, timeout, nonblock)
    const int id = (int)ARG(0); const uint32_t timeout = ARG(1); const bool nb = ARG(2) != 0;
    int rc;
    {
        std::lock_guard<std::mutex> lk(g_mu);
        if (!g_adhoc_init) { ret(ctx, E_NOT_INITIALIZED); return; }
        auto it = g_ptp.find(id);
        if (it == g_ptp.end() || it->second.listener) { ret(ctx, E_INVALID_SOCKET); return; }
        rc = ptp_connect_step(it->second);
    }
    bool forced = false;
    if (rc == E_WOULD_BLOCK && nb) {   // "Forced First Connect": the first non-blocking PtpConnect behaves as a blocking one (up to the retransmission interval)
        std::lock_guard<std::mutex> lk(g_mu);
        auto it = g_ptp.find(id);
        forced = g_cfg.forced_first && it != g_ptp.end() && it->second.attempts <= 1;
    }
    if (rc == E_WOULD_BLOCK && (!nb || forced)) {
        int last = rc;
        uint32_t to = timeout;
        if (forced) { std::lock_guard<std::mutex> lk(g_mu); auto it = g_ptp.find(id); if (it != g_ptp.end()) to = (uint32_t)std::max<int64_t>(it->second.retry_us, timeout); }
        const bool ok = wait_for(to, [&] {
            auto it = g_ptp.find(id);
            if (it == g_ptp.end()) { last = E_INVALID_SOCKET; return true; }
            last = ptp_connect_step(it->second);
            return last != E_WOULD_BLOCK;
        });
        rc = ok ? last : (forced ? E_WOULD_BLOCK : E_TIMEOUT);
    }
    ret(ctx, rc);
}
void h_PtpAccept(uint8_t* rdram, recomp_context* ctx) {   // (id, mac*, port*, timeout, nonblock)
    const int id = (int)ARG(0); const uint32_t macp = ARG(1), portp = ARG(2), timeout = ARG(3); const bool nb = ARG(4) != 0;
    int newid = 0;
    auto try_accept = [&]() -> bool {   // g_mu held
        auto it = g_ptp.find(id);
        if (it == g_ptp.end()) { newid = E_INVALID_SOCKET; return true; }
        for (int k = 0; k < 8; k++) {
            sockaddr_in pa{}; socklen_t pl = sizeof pa;
            const int nfd = (int)accept(it->second.fd, (sockaddr*)&pa, &pl);
            if (nfd < 0) return false;
            Mac mac;
            if (!resolve_ip(pa.sin_addr.s_addr, &mac)) { PDBG("PTP accept: unknown peer %s refused", ip_str(pa.sin_addr.s_addr).c_str()); psp_plat::close_socket(nfd); continue; }
            set_nb(nfd);
            set_int_opt(nfd, IPPROTO_TCP, TCP_NODELAY, 1);
            Ptp c; c.id = alloc_sock_id(); c.fd = nfd; c.state = PS_ESTABLISHED; c.lmac = it->second.lmac; c.pmac = mac;
            c.lport = it->second.lport; c.pport = (uint16_t)(ntohs(pa.sin_port) - g_cfg.port_offset);
            c.bufsize = it->second.bufsize; c.retry_us = it->second.retry_us; c.retry_cnt = it->second.retry_cnt;
            newid = c.id;
            if (macp) psp_wmark_range(psp_off(macp), static_cast<uint32_t>(6)), std::memcpy(gp(rdram, macp), mac.data(), 6);
            if (portp) w16(rdram, portp, c.pport);
            PDBG("PTP %d accepted from %s (port %u)", c.id, mac_str(mac).c_str(), c.pport);
            g_ptp[newid] = std::move(c);
            return true;
        }
        return false;
    };
    {
        std::lock_guard<std::mutex> lk(g_mu);
        if (!g_adhoc_init) { ret(ctx, E_NOT_INITIALIZED); return; }
        auto it = g_ptp.find(id);
        if (it == g_ptp.end() || !it->second.listener) { ret(ctx, E_INVALID_SOCKET); return; }
        if (try_accept()) { ret(ctx, newid); return; }
    }
    if (nb) { ret(ctx, E_WOULD_BLOCK); return; }
    if (wait_for(timeout, try_accept)) ret(ctx, newid);
    else ret(ctx, E_TIMEOUT);
}
void h_PtpSend(uint8_t* rdram, recomp_context* ctx) {   // (id, data, size*, timeout, nonblock)
    const int id = (int)ARG(0); const uint32_t data = ARG(1), sizep = ARG(2), timeout = ARG(3); const bool nb = ARG(4) != 0;
    if (!data || !sizep) { ret(ctx, E_INVALID_ARG); return; }
    int result = 0;
    auto attempt = [&]() -> bool {   // g_mu held; true = done (result set)
        auto it = g_ptp.find(id);
        if (it == g_ptp.end()) { result = E_INVALID_SOCKET; return true; }
        Ptp& p = it->second;
        if (p.listener) { result = E_NOT_CONNECTED; return true; }
        if (p.state == PS_SYN_SENT || p.state == PS_CLOSED) {
            if (p.state == PS_SYN_SENT) { int rc = ptp_connect_step(p); if (rc != 0 && rc != E_WOULD_BLOCK) { result = E_DISCONNECTED; return true; } }
            if (p.state != PS_ESTABLISHED) { result = E_WOULD_BLOCK; return false; }
        }
        const uint32_t len = r32(rdram, sizep);
        int r = (int)send(p.fd, reinterpret_cast<const char*>(gp(rdram, data)), (int)len, MSG_NOSIGNAL);
        if (r > 0) { w32(rdram, sizep, (uint32_t)r); result = 0; return true; }
        if (r < 0 && err_again(sock_errno())) { result = E_WOULD_BLOCK; return false; }
        if (len == 0) { result = 0; return true; }
        p.state = PS_CLOSED; result = E_DISCONNECTED; return true;
    };
    {
        std::lock_guard<std::mutex> lk(g_mu);
        if (!g_adhoc_init) { ret(ctx, E_NOT_INITIALIZED); return; }
        if (attempt()) { ret(ctx, result); return; }
    }
    if (nb) { ret(ctx, E_WOULD_BLOCK); return; }
    if (wait_for(timeout, attempt)) ret(ctx, result);
    else ret(ctx, E_TIMEOUT);
}
void h_PtpRecv(uint8_t* rdram, recomp_context* ctx) {   // (id, buf, size*, timeout, nonblock)
    const int id = (int)ARG(0); const uint32_t buf = ARG(1), sizep = ARG(2), timeout = ARG(3); const bool nb = ARG(4) != 0;
    if (!buf || !sizep) { ret(ctx, E_INVALID_ARG); return; }
    int result = 0;
    auto attempt = [&]() -> bool {
        auto it = g_ptp.find(id);
        if (it == g_ptp.end()) { result = E_INVALID_SOCKET; return true; }
        Ptp& p = it->second;
        if (p.listener) { result = E_NOT_CONNECTED; return true; }
        if (p.state == PS_SYN_SENT) { int rc = ptp_connect_step(p); if (rc != 0 && rc != E_WOULD_BLOCK) { result = E_DISCONNECTED; return true; } }
        if (p.state != PS_ESTABLISHED) { result = E_WOULD_BLOCK; return false; }
        const int len = (int)std::max<int32_t>(0, (int32_t)r32(rdram, sizep));
        int r = (int)recv(p.fd, reinterpret_cast<char*>(gp(rdram, buf)), len, psp_plat::kMsgDontWait);
        if (r > 0) { w32(rdram, sizep, (uint32_t)r); result = 0; return true; }
        if (r < 0 && err_again(sock_errno())) { result = E_WOULD_BLOCK; return false; }
        if (len == 0) { result = 0; return true; }
        p.state = PS_CLOSED; result = E_DISCONNECTED; return true;
    };
    {
        std::lock_guard<std::mutex> lk(g_mu);
        if (!g_adhoc_init) { ret(ctx, E_NOT_INITIALIZED); return; }
        if (attempt()) { ret(ctx, result); return; }
    }
    if (nb) { ret(ctx, E_WOULD_BLOCK); return; }
    if (wait_for(timeout, attempt)) ret(ctx, result);
    else ret(ctx, E_TIMEOUT);
}
void h_PtpFlush(uint8_t*, recomp_context* ctx) {   // (id, timeout, nonblock): TCP_NODELAY is always on, nothing is held back
    std::lock_guard<std::mutex> lk(g_mu);
    if (!g_ptp.count((int)ARG(0))) { ret(ctx, E_INVALID_SOCKET); return; }
    ret(ctx, 0);
}
void h_PtpClose(uint8_t*, recomp_context* ctx) {
    std::lock_guard<std::mutex> lk(g_mu);
    auto it = g_ptp.find((int)ARG(0));
    if (it == g_ptp.end()) { ret(ctx, E_INVALID_SOCKET); return; }
    if (it->second.fd >= 0) psp_plat::close_socket(it->second.fd);
    g_ptp.erase(it);
    upnp_sync();
    ret(ctx, 0);
}
void h_GetPtpStat(uint8_t* rdram, recomp_context* ctx) {   // (int* buflen, void* buf)
    const uint32_t lenp = ARG(0), buf = ARG(1);
    if (!lenp) { ret(ctx, E_INVALID_ARG); return; }
    std::lock_guard<std::mutex> lk(g_mu);
    if (!g_adhoc_init) { ret(ctx, E_NOT_INITIALIZED); return; }
    const uint32_t SZ = 36;
    if (!buf) { w32(rdram, lenp, (uint32_t)(g_ptp.size() * SZ)); ret(ctx, 0); return; }
    const uint32_t n = std::min<uint32_t>(r32(rdram, lenp) / SZ, (uint32_t)g_ptp.size());
    uint32_t i = 0;
    for (auto& [id, p] : g_ptp) {
        if (i >= n) break;
        int st = p.state;
        if (st == PS_SYN_SENT) { int err = 0; if (ptp_check_connect(p, &err) > 0) st = PS_ESTABLISHED; }   // "a connection in progress shows up as established" once it is up
        uint32_t rcv = 0;
#ifndef _WIN32
        int avail = 0; if (p.fd >= 0 && ioctl(p.fd, FIONREAD, &avail) == 0 && avail > 0) rcv = (uint32_t)avail;
#endif
        const uint32_t a = buf + i * SZ;
        psp_wmark_range(psp_off(a), static_cast<uint32_t>(SZ)), std::memset(gp(rdram, a), 0, SZ);
        w32(rdram, a, i + 1 < n ? a + SZ : 0);
        w32(rdram, a + 4, (uint32_t)id);
        psp_wmark_range(psp_off(a + 8), static_cast<uint32_t>(6)), std::memcpy(gp(rdram, a + 8), p.lmac.data(), 6);
        psp_wmark_range(psp_off(a + 14), static_cast<uint32_t>(6)), std::memcpy(gp(rdram, a + 14), p.pmac.data(), 6);
        w16(rdram, a + 20, p.lport); w16(rdram, a + 22, p.pport);
        w32(rdram, a + 24, 0);
        w32(rdram, a + 28, rcv);
        w32(rdram, a + 32, (uint32_t)st);
        i++;
    }
    w32(rdram, lenp, n * SZ);
    ret(ctx, 0);
}

// ---- matching API ----
Ctx* find_ctx(int id) { auto it = g_ctx.find(id); return it == g_ctx.end() ? nullptr : &it->second; }
void h_MInit(uint8_t*, recomp_context* ctx) { std::lock_guard<std::mutex> lk(g_mu); load_cfg(); ensure_thread(); g_match_init = true; ret(ctx, 0); }
void ctx_stop(Ctx& c) {   // PPSSPP's NetAdhocMatching_Stop
    if (!c.running) return;
    c.running = false;
    send_queued(c);
    c.input.clear();
    send_bye_all(c);
    clear_peers(c);
    pdp_close(c.sock);
    c.sock = 0;
}
void h_MTerm(uint8_t*, recomp_context* ctx) {
    std::lock_guard<std::mutex> lk(g_mu);
    for (auto& [id, c] : g_ctx) ctx_stop(c);
    g_ctx.clear(); g_match_init = false;
    ret(ctx, 0);
}
void h_MCreate(uint8_t* rdram, recomp_context* ctx) {   // (mode, maxpeers, port, rxbuflen, hello_int, keepalive_int, init_count, rexmt_int, callback[stack])
    std::lock_guard<std::mutex> lk(g_mu);
    if (!g_match_init) { ret(ctx, ME_NOT_INITIALIZED); return; }
    const int mode = (int)ARG(0), maxnum = (int)ARG(1), port = (int)ARG(2), rxbuflen = (int)ARG(3);
    const uint32_t hello = ARG(4), keep = ARG(5); const int init_count = (int)ARG(6); const uint32_t rexmt = ARG(7);
    if (maxnum <= 1 || maxnum > 16) { ret(ctx, ME_INVALID_MAXNUM); return; }
    if (rxbuflen < 6 * maxnum + 4) { ret(ctx, ME_RXBUF_TOO_SHORT); return; }
    if (rxbuflen > 1024 * 1024) { ret(ctx, ME_NO_SPACE); return; }
    if (mode < 1 || mode > 3) { ret(ctx, ME_INVALID_MODE); return; }
    const bool sends_hello = mode == MM_PARENT || mode == MM_P2P;
    if ((sends_hello && (hello == 0 || keep == 0)) || init_count < 0 || rexmt == 0) { ret(ctx, ME_INVALID_ARG); return; }
    for (auto& [id, c] : g_ctx) if (c.port == port) { ret(ctx, ME_PORT_IN_USE); return; }
    if (g_ctx.size() >= 15) { ret(ctx, ME_ID_NOT_AVAIL); return; }
    ensure_mac();
    Ctx c;
    while (g_ctx.count(g_next_ctx)) g_next_ctx = g_next_ctx % 15 + 1;
    c.id = g_next_ctx; g_next_ctx = g_next_ctx % 15 + 1;
    c.mode = mode; c.maxpeers = maxnum; c.port = port; c.rxbuflen = rxbuflen;
    c.resendcounter = init_count; c.resend_us = rexmt; c.hello_us = hello;
    c.keepalive_us = keep < 1 ? PING_US : keep;
    c.timeout_us = c.keepalive_us * (int64_t)std::max(1, init_count);
    c.cb = r32(rdram, static_cast<uint32_t>(ctx->r[29]));   // the 9th argument is on the stack
    c.mac = g_mac;
    PLOG("matching %d created: mode=%d max=%d port=%d hello=%uus ping=%uus cb=0x%08X", c.id, mode, maxnum, port, hello, keep, c.cb);
    const int id = c.id;
    g_ctx[id] = std::move(c);
    ret(ctx, id);
}
void h_MStart(uint8_t* rdram, recomp_context* ctx) {   // (id, evthpri, evthstack, inthpri, inthstack, optlen, optdata)
    std::lock_guard<std::mutex> lk(g_mu);
    Ctx* c = find_ctx((int)ARG(0));
    if (!c) { ret(ctx, ME_INVALID_ID); return; }
    if (c->running) { ret(ctx, ME_IS_RUNNING); return; }
    const uint32_t optlen = ARG(5), opt = ARG(6);
    if (opt && (int32_t)optlen > 0 && optlen < 0x100000) c->hello.assign(gp(rdram, opt), gp(rdram, opt) + optlen);
    const int sock = pdp_create(c->mac, c->port, c->rxbuflen, true);
    if (sock < 1) { ret(ctx, ME_PORT_IN_USE); return; }
    c->sock = sock;
    c->last_hello = 0; c->last_ping = 0;
    c->running = true;
    PLOG("matching %d started (hello opt %u bytes)", c->id, optlen);
    ret(ctx, 0);
}
void h_MStop(uint8_t*, recomp_context* ctx) {
    std::lock_guard<std::mutex> lk(g_mu);
    Ctx* c = find_ctx((int)ARG(0));
    if (!c) { ret(ctx, ME_INVALID_ID); return; }
    ctx_stop(*c);
    ret(ctx, 0);
}
void h_MDelete(uint8_t*, recomp_context* ctx) {
    std::lock_guard<std::mutex> lk(g_mu);
    const int id = (int)ARG(0);
    Ctx* c = find_ctx(id);
    if (!c) { ret(ctx, ME_INVALID_ID); return; }
    if (c->running) { ret(ctx, ME_IS_RUNNING); return; }
    g_ctx.erase(id);
    g_events.erase(std::remove_if(g_events.begin(), g_events.end(), [&](const Ev& e) { return e.kind == 1 && e.a == id; }), g_events.end());
    ret(ctx, 0);
}
void h_MSelect(uint8_t* rdram, recomp_context* ctx) {   // (id, mac*, optlen, opt*)
    std::lock_guard<std::mutex> lk(g_mu);
    if (!g_match_init) { ret(ctx, ME_NOT_INITIALIZED); return; }
    if (!ARG(1)) { ret(ctx, ME_INVALID_ARG); return; }
    Ctx* c = find_ctx((int)ARG(0));
    if (!c) { ret(ctx, ME_INVALID_ID); return; }
    if (!c->running) { ret(ctx, ME_NOT_RUNNING); return; }
    const Mac mac = read_mac(rdram, ARG(1));
    Member* peer = find_peer(*c, mac);
    if (!peer) { ret(ctx, ME_UNKNOWN_TARGET); return; }
    const int32_t optlen = (int32_t)ARG(2);
    if (optlen != 0 && (optlen <= 0 || ARG(3) == 0)) { ret(ctx, ME_INVALID_OPTLEN); return; }
    std::vector<uint8_t> opt;
    if (optlen > 0) opt.assign(gp(rdram, ARG(3)), gp(rdram, ARG(3)) + optlen);
    auto queue = [&](uint8_t op) { c->input.push_back({op, mac, opt}); };
    if (c->mode == MM_PARENT) {
        if (peer->state == PEER_CHILD && peer->accepting) { ret(ctx, ME_REQUEST_IN_PROGRESS); return; }
        if (peer->state == PEER_CHILD) { ret(ctx, ME_ALREADY_ESTABLISHED); return; }
        if (count_children(*c) == c->maxpeers - 1) { ret(ctx, ME_EXCEED_MAXNUM); return; }
        if (peer->state == PEER_IN_REQ) {
            peer->state = PEER_CHILD; peer->accepting = 1;
            c->input.push_back({PK_BIRTH, mac, {}});
            queue(PK_ACCEPT);
            ret(ctx, 0); return;
        }
    } else if (c->mode == MM_CHILD) {
        if (find_state(*c, PEER_PARENT)) { ret(ctx, ME_ALREADY_ESTABLISHED); return; }
        if (find_state(*c, PEER_OUT_REQ)) { ret(ctx, ME_REQUEST_IN_PROGRESS); return; }
        if (peer->state == PEER_OFFER) { peer->state = PEER_OUT_REQ; queue(PK_JOIN); ret(ctx, 0); return; }
    } else {
        if (find_p2p(*c)) { ret(ctx, ME_ALREADY_ESTABLISHED); return; }
        if (find_state(*c, PEER_OUT_REQ)) { ret(ctx, ME_REQUEST_IN_PROGRESS); return; }
        if (peer->state == PEER_OFFER) { peer->state = PEER_OUT_REQ; queue(PK_JOIN); ret(ctx, 0); return; }
        if (peer->state == PEER_IN_REQ) { peer->state = PEER_P2P; queue(PK_ACCEPT); ret(ctx, 0); return; }
    }
    ret(ctx, ME_TARGET_NOT_READY);
}
void h_MCancel(uint8_t* rdram, recomp_context* ctx) {   // (id, mac*[, optlen, opt*])
    std::lock_guard<std::mutex> lk(g_mu);
    if (!g_match_init) { ret(ctx, ME_NOT_INITIALIZED); return; }
    if (!ARG(1)) { ret(ctx, ME_INVALID_ARG); return; }
    Ctx* c = find_ctx((int)ARG(0));
    if (!c) { ret(ctx, ME_INVALID_ID); return; }
    if (!c->running) { ret(ctx, ME_NOT_RUNNING); return; }
    const Mac mac = read_mac(rdram, ARG(1));
    Member* peer = find_peer(*c, mac);
    if (!peer) { ret(ctx, ME_UNKNOWN_TARGET); return; }
    std::vector<uint8_t> opt;   // sceNetAdhocMatchingCancelTarget has no opt; WithOpt is a different NID the game does not use here
    if ((c->mode == MM_CHILD && (peer->state == PEER_PARENT || peer->state == PEER_OUT_REQ)) ||
        (c->mode == MM_PARENT && (peer->state == PEER_CHILD || peer->state == PEER_IN_REQ)) ||
        (c->mode == MM_P2P && (peer->state == PEER_P2P || peer->state == PEER_IN_REQ))) {
        const bool notify_death = c->mode == MM_PARENT && peer->state == PEER_CHILD && count_connected(*c) > 1;
        if (c->mode == MM_P2P && peer->state == PEER_IN_REQ) {
            c->input.push_back({PK_CANCEL, mac, opt});
            peer->state = PEER_OFFER; peer->lastping = now_us();
            ret(ctx, 0); return;
        }
        peer->state = PEER_CANCEL;
        c->input.push_back({PK_CANCEL, mac, opt});
        if (notify_death) c->input.push_back({PK_DEATH, mac, {}});
        peer->lastping = 0;
    }
    ret(ctx, 0);
}
void h_MSendData(uint8_t* rdram, recomp_context* ctx) {   // (id, mac*, datalen, data*)
    std::lock_guard<std::mutex> lk(g_mu);
    if (!g_match_init) { ret(ctx, ME_NOT_INITIALIZED); return; }
    if (!ARG(1)) { ret(ctx, ME_INVALID_ARG); return; }
    Ctx* c = find_ctx((int)ARG(0));
    if (!c) { ret(ctx, ME_INVALID_ID); return; }
    if (!c->running) { ret(ctx, ME_NOT_RUNNING); return; }
    const int32_t len = (int32_t)ARG(2);
    if (len <= 0 || ARG(3) == 0) { ret(ctx, ME_INVALID_DATALEN); return; }
    const Mac mac = read_mac(rdram, ARG(1));
    Member* peer = find_peer(*c, mac);
    if (!peer) { ret(ctx, ME_UNKNOWN_TARGET); return; }
    if (peer->state != PEER_PARENT && peer->state != PEER_CHILD && peer->state != PEER_P2P) { ret(ctx, ME_NOT_ESTABLISHED); return; }
    if (peer->sending) { ret(ctx, ME_DATA_BUSY); return; }
    peer->sending = 1;
    send_bulk(*c, mac, std::vector<uint8_t>(gp(rdram, ARG(3)), gp(rdram, ARG(3)) + len));
    ret(ctx, 0);
}
void h_MSetHelloOpt(uint8_t* rdram, recomp_context* ctx) {   // (id, optlen, opt*)
    std::lock_guard<std::mutex> lk(g_mu);
    if (!g_match_init) { ret(ctx, ME_NOT_INITIALIZED); return; }
    Ctx* c = find_ctx((int)ARG(0));
    if (!c) { ret(ctx, ME_INVALID_ID); return; }
    if (c->mode == MM_CHILD) { ret(ctx, ME_INVALID_MODE); return; }
    if (!c->running) { ret(ctx, ME_NOT_RUNNING); return; }
    const int32_t optlen = (int32_t)ARG(1);
    if (optlen != 0 && ARG(2) == 0) { ret(ctx, ME_INVALID_OPTLEN); return; }
    c->hello.clear();
    if (optlen > 0) c->hello.assign(gp(rdram, ARG(2)), gp(rdram, ARG(2)) + optlen);
    ret(ctx, 0);
}

struct Entry { const char* name; Fn fn; };
const Entry k_table[] = {
    {"sceWlanGetEtherAddr", h_GetEtherAddr}, {"sceNetGetLocalEtherAddr", h_GetEtherAddr},
    {"sceNetAdhocInit", h_AdhocInit}, {"sceNetAdhocTerm", h_AdhocTerm},
    {"sceNetAdhocPdpCreate", h_PdpCreate}, {"sceNetAdhocPdpDelete", h_PdpDelete}, {"sceNetAdhocPdpSend", h_PdpSend}, {"sceNetAdhocPdpRecv", h_PdpRecv},
    {"sceNetAdhocGetPdpStat", h_GetPdpStat},
    {"sceNetAdhocPtpListen", h_PtpListen}, {"sceNetAdhocPtpOpen", h_PtpOpen}, {"sceNetAdhocPtpConnect", h_PtpConnect}, {"sceNetAdhocPtpAccept", h_PtpAccept},
    {"sceNetAdhocPtpSend", h_PtpSend}, {"sceNetAdhocPtpRecv", h_PtpRecv}, {"sceNetAdhocPtpFlush", h_PtpFlush}, {"sceNetAdhocPtpClose", h_PtpClose},
    {"sceNetAdhocGetPtpStat", h_GetPtpStat},
    {"sceNetAdhocctlInit", h_CtlInit}, {"sceNetAdhocctlTerm", h_CtlTerm}, {"sceNetAdhocctlAddHandler", h_CtlAddHandler}, {"sceNetAdhocctlDelHandler", h_CtlDelHandler},
    {"sceNetAdhocctlConnect", h_CtlConnect}, {"sceNetAdhocctlCreate", h_CtlConnect}, {"sceNetAdhocctlJoin", h_CtlJoin}, {"sceNetAdhocctlDisconnect", h_CtlDisconnect},
    {"sceNetAdhocctlScan", h_CtlScan}, {"sceNetAdhocctlGetScanInfo", h_CtlGetScanInfo}, {"sceNetAdhocctlGetPeerList", h_CtlGetPeerList},
    {"sceNetAdhocctlGetPeerInfo", h_CtlGetPeerInfo},
    {"sceNetAdhocMatchingInit", h_MInit}, {"sceNetAdhocMatchingTerm", h_MTerm}, {"sceNetAdhocMatchingCreate", h_MCreate}, {"sceNetAdhocMatchingStart", h_MStart},
    {"sceNetAdhocMatchingStop", h_MStop}, {"sceNetAdhocMatchingDelete", h_MDelete}, {"sceNetAdhocMatchingSelectTarget", h_MSelect},
    {"sceNetAdhocMatchingCancelTarget", h_MCancel}, {"sceNetAdhocMatchingSendData", h_MSendData}, {"sceNetAdhocMatchingSetHelloOpt", h_MSetHelloOpt},
};

std::vector<uint8_t> g_hold;   // (unused; keeps the anonymous namespace non-empty on every platform)

uint32_t g_scratch = 0;
constexpr uint32_t SCRATCH_SIZE = 0x8000;
std::atomic<bool> g_pumping{false};

}  // namespace

// ================= public =================
bool configured() {
    const char* m = ENV_HOT("PSPRECOMP_ADHOC_MODE");
    return g_set.on || (m && (m[0] == 'p' || m[0] == 'P'));
}
bool active() {
    if (!g_active_init.exchange(true)) g_active.store(configured());
    return g_active.load(std::memory_order_relaxed);
}
void latch() {
    std::lock_guard<std::mutex> lk(g_mu);
    if (g_adhoc_init) return;
    g_active_init.store(true);
    const bool on = configured();
    g_active.store(on);
    load_cfg();
    if (on && !g_cfg.ext && !std::getenv("PSPRECOMP_NET_LINK")) psp_plat::setenv_("PSPRECOMP_NET_LINK", "0");   // the pad link replaces the game's exchange: both players must be this game (extras on)
}
void configure(bool on, const char* server) {
    std::lock_guard<std::mutex> lk(g_mu);
    g_set.on = on;
    if (server && *server) g_set.server = server;
    if (!g_adhoc_init) g_cfg_loaded = false;
    if (!g_adhoc_init && g_active_init.load()) g_active.store(configured());
}
Settings settings() { std::lock_guard<std::mutex> lk(g_mu); return with_env(g_set); }
void set_settings(const Settings& s) {
    std::lock_guard<std::mutex> lk(g_mu);
    g_set = s;
    if (!g_adhoc_init) { g_cfg_loaded = false; g_mac_set = false; }
    if (!g_adhoc_init && g_active_init.load()) g_active.store(configured());
}
std::string random_mac() { return random_mac_str(); }
bool builtin_server_running() { return psp_adhoc_pro_server::running(); }
std::string builtin_server_status() { return psp_adhoc_pro_server::status(); }
Fn lookup(const char* name) {
    for (auto& e : k_table) if (!std::strcmp(e.name, name)) return e.fn;
    return nullptr;
}
void set_nickname(const char* utf8) {
    std::lock_guard<std::mutex> lk(g_mu);
    std::string s = utf8 ? utf8 : "";
    if (s.size() > 31) { size_t n = 31; while (n > 0 && (static_cast<unsigned char>(s[n]) & 0xC0) == 0x80) n--; s.resize(n); }
    g_nick = s;
}
void status(char* out, size_t n) {
    std::lock_guard<std::mutex> lk(g_mu);
    load_cfg();
    int players = 0;
    for (auto& f : g_friends) if (f.last_recv) players++;
    std::snprintf(out, n, "PPSSPP compatible: %s (%s)%s", g_cfg.server.c_str(), g_srv_status.c_str(),
                  g_state == S_CONNECTED ? (", group \"" + std::string(g_group, strnlen(g_group, 8)) + "\", " + std::to_string(players + 1) + " players").c_str() : "");
}

void pump(uint8_t* rdram, recomp_context* ctx) {
    if (!g_adhoc_init && !g_ctl_init) return;
    if (g_pumping.exchange(true)) return;
    // Extras on: the game module's own exchanges (packs, skins) need their pump here too, else a fight waits for the skins for good.
    static const bool hook_old = ENV_HOT("PSPRECOMP_PRO_PUMPHOOK_OLD") != nullptr;
    if (!retail_mode() && !hook_old) psp_adhoc_run_pump_hook(rdram);
    for (;;) {
        Ev e;
        {
            std::lock_guard<std::mutex> lk(g_mu);
            if (g_events.empty()) break;
            const Ev& h = g_events.front();
            if (psp_adhoc_ctl_held(h.owner, now_us() - h.queued)) break;   // not before the game's call returned
            e = std::move(g_events.front());
            g_events.pop_front();
            if (e.kind == 1) {   // PPSSPP's __NetMatchingCallbacks bookkeeping
                Ctx* c = find_ctx(e.a);
                if (!c) continue;
                Member* peer = find_peer(*c, e.mac);
                if (e.b == E_DATA_ACK && peer && peer->ack_aborted) { peer->ack_aborted = 0; continue; }
                if (peer && e.b == E_HELLO && (peer->state == PEER_OUT_REQ || peer->state == PEER_IN_REQ || peer->state == PEER_CANCEL)) continue;
                if ((e.b == E_DATA_ACK || e.b == E_DATA_TIMEOUT) && peer) peer->sending = 0;
                if (e.b == E_ESTABLISHED && peer) peer->accepting = 0;
            }
        }
        if (!e.func) continue;
        FuncPtr fn = RECOMP_LOOKUP(e.func);
        if (!fn) { PLOG("callback 0x%08X not found", e.func); continue; }
        if (!g_scratch) g_scratch = psp_alloc_kernel_memory(SCRATCH_SIZE);
        if (!g_scratch) break;
        int32_t sv[10] = {ctx->r[4], ctx->r[5], ctx->r[6], ctx->r[7], ctx->r[8], ctx->r[9], ctx->r[10], ctx->r[11], ctx->r[31], ctx->r[2]};
        if (e.kind == 0) {   // handler(flag, error, arg)
            ctx->r[4] = e.a; ctx->r[5] = e.b; ctx->r[6] = (int32_t)e.arg;
            PLOG("adhocctl event %d -> handler 0x%08X", e.a, e.func);
        } else {   // callback(id, event, mac*, optlen, opt*)
            const uint32_t macp = g_scratch, optp = g_scratch + 0x10;
            psp_wmark_range(psp_off(macp), static_cast<uint32_t>(6)), std::memcpy(gp(rdram, macp), e.mac.data(), 6);
            const uint32_t n = (uint32_t)std::min<size_t>(e.data.size(), SCRATCH_SIZE - 0x20);
            if (n) psp_wmark_range(psp_off(optp), static_cast<uint32_t>(n)), std::memcpy(gp(rdram, optp), e.data.data(), n);
            ctx->r[4] = e.a; ctx->r[5] = e.b; ctx->r[6] = (int32_t)macp; ctx->r[7] = (int32_t)n; ctx->r[8] = (int32_t)optp;
        }
        ctx->r[31] = 0;
        fn(rdram, ctx);
        ctx->r[4] = sv[0]; ctx->r[5] = sv[1]; ctx->r[6] = sv[2]; ctx->r[7] = sv[3];
        ctx->r[8] = sv[4]; ctx->r[9] = sv[5]; ctx->r[10] = sv[6]; ctx->r[11] = sv[7];
        ctx->r[31] = sv[8]; ctx->r[2] = sv[9];
    }
    g_pumping.store(false);
}

void local_mac(uint8_t out[6]) { std::lock_guard<std::mutex> lk(g_mu); ensure_mac(); std::memcpy(out, g_mac.data(), 6); }
bool connected() { std::lock_guard<std::mutex> lk(g_mu); return g_state == S_CONNECTED; }
bool in_session() {
    std::lock_guard<std::mutex> lk(g_mu);
    if (g_state != S_CONNECTED) return false;
    for (auto& f : g_friends) if (f.last_recv) return true;
    return false;
}
int group_size() {
    std::lock_guard<std::mutex> lk(g_mu);
    if (g_state != S_CONNECTED) return 0;
    int n = 1; for (auto& f : g_friends) if (f.last_recv) n++;
    return n;
}
std::vector<std::string> group_nicks() {
    std::vector<std::string> out;
    std::lock_guard<std::mutex> lk(g_mu);
    if (g_state != S_CONNECTED) return out;
    for (auto& f : g_friends) if (f.last_recv) out.emplace_back(f.nick);
    return out;
}
std::string group_key() {
    std::lock_guard<std::mutex> lk(g_mu);
    if (g_state != S_CONNECTED) return "";
    return "pro/" + g_cfg.server + "/" + std::string(g_group, strnlen(g_group, 8));
}
int group_macs(uint8_t (*out)[6], char (*nicks)[32], int max) {
    std::lock_guard<std::mutex> lk(g_mu);
    if (g_state != S_CONNECTED) return 0;
    int k = 0;
    for (auto& f : g_friends) {
        if (!f.last_recv) continue;
        if (k < max) { std::memcpy(out[k], f.mac.data(), 6); if (nicks) { std::strncpy(nicks[k], f.nick, 31); nicks[k][31] = 0; } }
        k++;
    }
    return k;
}
void group_peers(uint8_t (*out)[6], size_t max, size_t* count, uint8_t own[6]) {
    std::lock_guard<std::mutex> lk(g_mu);
    ensure_mac();
    if (own) std::memcpy(own, g_mac.data(), 6);
    size_t n = 0;
    if (g_state == S_CONNECTED)
        for (auto& f : g_friends) if (f.last_recv && n < max) std::memcpy(out[n++], f.mac.data(), 6);
    *count = n;
}
bool ext_on() { std::lock_guard<std::mutex> lk(g_mu); return g_cfg.ext && g_ext_sock != 0; }
void set_modinfo(size_t (*local)(uint8_t* buf, size_t max), void (*on_peer)(const uint8_t mac[6], const uint8_t* data, size_t len), void (*tick)(void)) {
    std::lock_guard<std::mutex> lk(g_mu);
    g_mi_local = local; g_mi_peer = on_peer; g_mi_tick = tick;
}
bool retail_configured() { std::lock_guard<std::mutex> lk(g_mu); return configured() && !with_env(g_set).ext; }
void set_retail_veto(const char* (*fn)()) { g_retail_veto = fn; }
bool retail_mode() { return g_retail.load(std::memory_order_relaxed); }
void ext_aux(const uint8_t* data, size_t n) {
    std::lock_guard<std::mutex> lk(g_mu);
    static const Mac all{0xff, 0xff, 0xff, 0xff, 0xff, 0xff};
    ext_send(all, TAG_AUX, data, n);
}
void ext_set_handler(void (*handler)(const uint8_t mac[6], const uint8_t* data, size_t len)) { std::lock_guard<std::mutex> lk(g_mu); g_side_handler = handler; }
bool ext_handler_send(const uint8_t mac[6], const uint8_t* data, size_t len) {
    std::lock_guard<std::mutex> lk(g_mu);
    if (!g_cfg.ext || g_ext_sock == 0 || g_state != S_CONNECTED) return false;
    Mac dst; std::memcpy(dst.data(), mac, 6);
    ext_send(dst, TAG_HANDLER, data, len);
    return true;
}
void ext_side_send(const uint8_t mac[6], uint16_t chan, const uint8_t* d, int n) {
    std::lock_guard<std::mutex> lk(g_mu);
    if (n < 0) return;
    Mac dst; std::memcpy(dst.data(), mac, 6);
    ext_send(dst, (uint16_t)(TAG_SIDE0 + chan), d, (size_t)n);
}
int ext_side_recv(uint16_t chan, uint8_t src[6], uint8_t* buf, int max) {
    std::lock_guard<std::mutex> lk(g_mu);
    for (auto it = g_side_q.begin(); it != g_side_q.end(); ++it) {
        if (it->chan != chan) continue;
        const int n = std::min<int>(max, (int)it->data.size());
        std::memcpy(buf, it->data.data(), (size_t)n); std::memcpy(src, it->src.data(), 6);
        g_side_q.erase(it);
        return n;
    }
    return -1;
}
std::string peer_nick(const uint8_t* mac) {
    std::unique_lock<std::mutex> lk(g_mu, std::try_to_lock);
    if (!lk.owns_lock()) return {};
    Mac m; std::memcpy(m.data(), mac, 6);
    Friend* f = find_friend(m);
    return f ? std::string(f->nick) : std::string();
}

}  // namespace psp_adhoc_pro
