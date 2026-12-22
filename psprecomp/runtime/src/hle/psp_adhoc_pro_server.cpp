// The built-in PRO ad-hoc server ("Enable built-in PRO Adhoc server"): a C++ port of PPSSPP's proAdhocServer.cpp (same
// protocol and limits; tools/pro_adhoc_server.py is the Python version). Other players enter this machine's address as
// their server.
#include "hle/psp_adhoc_pro_server.h"
#include "psp_platform.h"

#ifndef _WIN32
#include <fcntl.h>
#include <unistd.h>
#include <cerrno>
#endif

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstdio>
#include <cstring>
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

namespace psp_adhoc_pro_server {
namespace {

constexpr uint8_t OP_PING = 0, OP_LOGIN = 1, OP_CONNECT = 2, OP_DISCONNECT = 3, OP_SCAN = 4, OP_SCAN_COMPLETE = 5, OP_CONNECT_BSSID = 6, OP_CHAT = 7;
constexpr size_t LOGIN_LEN = 144, CONNECT_LEN = 9, CHAT_LEN = 65;
constexpr int USER_TIMEOUT_S = 15, LOGIN_TIMEOUT_S = 15, MAX_PER_IP = 16, MAX_USERS = 256;

struct Group;
struct User {
    int fd = -1;
    uint32_t ip = 0;   // network order
    std::vector<uint8_t> rx;
    uint8_t mac[6] = {0};
    uint8_t name[128] = {0};
    std::string game;  // empty until logged in
    Group* group = nullptr;
    int64_t last_recv = 0, connected_at = 0;
    bool dead = false;   // dropped: closed, reaped at the end of the pass
};
struct Group { std::string name; uint8_t bssid[6]; std::string game; std::list<User*> players; };

std::mutex g_mu;
std::atomic<bool> g_run{false};
std::thread g_thread;
int g_listen = -1;
int g_port = 0;
std::string g_status = "off";
std::list<User> g_users;
std::map<std::string, std::list<Group>> g_games;   // game -> groups

int64_t now_s() { return std::chrono::duration_cast<std::chrono::seconds>(std::chrono::steady_clock::now().time_since_epoch()).count(); }
void set_nb(int fd) {
#ifdef _WIN32
    u_long on = 1; ioctlsocket((SOCKET)fd, FIONBIO, &on);
#else
    fcntl(fd, F_SETFL, fcntl(fd, F_GETFL, 0) | O_NONBLOCK);
#endif
}
bool err_again() {
#ifdef _WIN32
    return WSAGetLastError() == WSAEWOULDBLOCK;
#else
    return errno == EAGAIN || errno == EWOULDBLOCK;
#endif
}
std::string crosslink(const std::string& g) {   // the original's default_crosslinks rows for Dissidia 012
    if (g == "ULES01505" || g == "NPJH50377") return "ULUS10566";
    return g;
}
void send_to(User& u, const void* d, size_t n) { (void)!send(u.fd, static_cast<const char*>(d), (int)n, MSG_NOSIGNAL); }

void logout(User* u);
void disconnect(User& u) {
    if (!u.group) return;
    Group* g = u.group;
    g->players.remove(&u);
    uint8_t p[5] = {OP_DISCONNECT};
    std::memcpy(p + 1, &u.ip, 4);
    for (User* peer : g->players) send_to(*peer, p, sizeof p);
    u.group = nullptr;
    if (g->players.empty()) {
        auto& gl = g_games[g->game];
        for (auto it = gl.begin(); it != gl.end(); ++it) if (&*it == g) { gl.erase(it); break; }
    }
}
void drop(User* u) {
    if (u->dead) return;
    disconnect(*u);
    u->dead = true;
    if (u->fd >= 0) psp_plat::close_socket(u->fd);
    u->fd = -1;
}
void connect_group(User& u, const uint8_t* name8) {
    for (int i = 0; i < 8; i++) {
        const uint8_t c = name8[i];
        if (c == 0) break;
        if (!((c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9'))) { drop(&u); return; }
    }
    if (u.group) { drop(&u); return; }
    const std::string nm(reinterpret_cast<const char*>(name8), 8);
    auto& gl = g_games[u.game];
    Group* g = nullptr;
    for (auto& x : gl) if (x.name == nm) g = &x;
    if (!g) {
        gl.emplace_back();
        g = &gl.back();
        g->name = nm; g->game = u.game;
        std::random_device rd;
        for (int i = 0; i < 6; i++) g->bssid[i] = (uint8_t)rd();
        g->bssid[0] = (g->bssid[0] & 0xFC) | 0x02;
    }
    for (User* peer : g->players) {
        uint8_t p[139] = {OP_CONNECT};
        std::memcpy(p + 1, u.name, 128); std::memcpy(p + 129, u.mac, 6); std::memcpy(p + 135, &u.ip, 4);
        send_to(*peer, p, sizeof p);
        std::memcpy(p + 1, peer->name, 128); std::memcpy(p + 129, peer->mac, 6); std::memcpy(p + 135, &peer->ip, 4);
        send_to(u, p, sizeof p);
    }
    g->players.push_front(&u);
    u.group = g;
    uint8_t b[7] = {OP_CONNECT_BSSID};
    std::memcpy(b + 1, g->bssid, 6);
    send_to(u, b, sizeof b);
}
void feed(User* u) {
    while (!u->dead && !u->rx.empty()) {
        const uint8_t op = u->rx[0];
        if (u->game.empty()) {
            if (op != OP_LOGIN) { drop(u); return; }
            if (u->rx.size() < LOGIN_LEN) return;
            std::vector<uint8_t> pk(u->rx.begin(), u->rx.begin() + LOGIN_LEN);
            u->rx.erase(u->rx.begin(), u->rx.begin() + LOGIN_LEN);
            bool ok = true;
            for (int i = 0; i < 9; i++) { const uint8_t c = pk[135 + i]; if (!((c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9'))) ok = false; }
            static const uint8_t ff[6] = {0xff, 0xff, 0xff, 0xff, 0xff, 0xff}, zero[6] = {0};
            if (!ok || !std::memcmp(&pk[1], ff, 6) || !std::memcmp(&pk[1], zero, 6) || pk[7] == 0) { drop(u); return; }
            std::memcpy(u->mac, &pk[1], 6);
            std::memcpy(u->name, &pk[7], 128); u->name[127] = 0;
            u->game = crosslink(std::string(reinterpret_cast<const char*>(&pk[135]), 9));
            continue;
        }
        if (op == OP_PING) { u->rx.erase(u->rx.begin()); }
        else if (op == OP_CONNECT) {
            if (u->rx.size() < CONNECT_LEN) return;
            uint8_t n8[8]; std::memcpy(n8, &u->rx[1], 8);
            u->rx.erase(u->rx.begin(), u->rx.begin() + CONNECT_LEN);
            connect_group(*u, n8);
        } else if (op == OP_DISCONNECT) {
            u->rx.erase(u->rx.begin());
            if (!u->group) { drop(u); return; }
            disconnect(*u);
        } else if (op == OP_SCAN) {
            u->rx.erase(u->rx.begin());
            if (u->group) { drop(u); return; }
            for (auto& g : g_games[u->game]) {
                uint8_t p[15] = {OP_SCAN};
                std::memcpy(p + 1, g.name.data(), 8); std::memcpy(p + 9, g.bssid, 6);
                send_to(*u, p, sizeof p);
            }
            const uint8_t done = OP_SCAN_COMPLETE;
            send_to(*u, &done, 1);
        } else if (op == OP_CHAT) {
            if (u->rx.size() < CHAT_LEN) return;
            uint8_t msg[64]; std::memcpy(msg, &u->rx[1], 64); msg[63] = 0;
            u->rx.erase(u->rx.begin(), u->rx.begin() + CHAT_LEN);
            if (u->group) {
                uint8_t p[193] = {OP_CHAT};
                std::memcpy(p + 1, msg, 64); std::memcpy(p + 65, u->name, 128);
                for (User* peer : u->group->players) if (peer != u) send_to(*peer, p, sizeof p);
            }
        } else { drop(u); return; }
    }
}

void loop() {
    while (g_run.load()) {
        std::vector<pollfd> pfs;
        {
            std::lock_guard<std::mutex> lk(g_mu);
            pollfd l{}; l.fd = g_listen; l.events = POLLIN; pfs.push_back(l);
            for (auto& u : g_users) { pollfd p{}; p.fd = u.fd; p.events = POLLIN; pfs.push_back(p); }
        }
        psp_plat::poll_(pfs.data(), (unsigned)pfs.size(), 100);
        std::lock_guard<std::mutex> lk(g_mu);
        if (pfs[0].revents & POLLIN) {
            for (;;) {
                sockaddr_in a{}; socklen_t al = sizeof a;
                const int fd = (int)accept(g_listen, (sockaddr*)&a, &al);
                if (fd < 0) break;
                int same = 0;
                for (auto& u : g_users) if (u.ip == a.sin_addr.s_addr) same++;
                if ((int)g_users.size() >= MAX_USERS || same >= MAX_PER_IP) { psp_plat::close_socket(fd); continue; }
                set_nb(fd);
                g_users.emplace_front();
                User& u = g_users.front();
                u.fd = fd; u.ip = a.sin_addr.s_addr; u.last_recv = u.connected_at = now_s();
            }
        }
        for (auto& ur : g_users) {
            User* u = &ur;
            if (u->dead) continue;
            uint8_t buf[2048];
            for (;;) {
                const int r = (int)recv(u->fd, reinterpret_cast<char*>(buf), sizeof buf, psp_plat::kMsgDontWait);
                if (r > 0) { u->rx.insert(u->rx.end(), buf, buf + r); u->last_recv = now_s(); continue; }
                if (r == 0 || !err_again()) drop(u);
                break;
            }
            feed(u);
        }
        const int64_t t = now_s();
        std::vector<User*> old;
        for (auto& u : g_users) if (!u.dead && t - u.last_recv >= USER_TIMEOUT_S || (u.game.empty() && t - u.connected_at >= LOGIN_TIMEOUT_S)) old.push_back(&u);
        for (User* u : old) drop(u);
        g_users.remove_if([](const User& u) { return u.dead; });
        int players = 0; for (auto& u : g_users) if (!u.game.empty()) players++;
        g_status = "running on port " + std::to_string(g_port) + ", " + std::to_string(players) + " player" + (players == 1 ? "" : "s");
    }
}

}  // namespace

bool start(int port) {
    std::lock_guard<std::mutex> lk(g_mu);
    if (g_run.load()) return true;
    psp_plat::net_init();
    const int fd = (int)socket(AF_INET, SOCK_STREAM, 0);
    if (fd < 0) { g_status = "cannot open a socket"; return false; }
    int one = 1;
    setsockopt(fd, SOL_SOCKET, SO_REUSEADDR, PSP_SOCKOPT_CAST(&one), sizeof one);
    sockaddr_in a{}; a.sin_family = AF_INET; a.sin_addr.s_addr = htonl(INADDR_ANY); a.sin_port = htons((uint16_t)port);
    if (bind(fd, (sockaddr*)&a, sizeof a) != 0 || listen(fd, 32) != 0) {
        psp_plat::close_socket(fd);
        g_status = "cannot listen on port " + std::to_string(port) + " (another server running?)";
        std::fprintf(stderr, "[ADHOC] built-in PRO server: %s\n", g_status.c_str());
        return false;
    }
    set_nb(fd);
    g_listen = fd; g_port = port;
    g_run.store(true);
    g_status = "running on port " + std::to_string(port);
    g_thread = std::thread(loop);
    std::fprintf(stderr, "[ADHOC] built-in PRO server listening on TCP %d\n", port);
    return true;
}
void stop() {
    if (!g_run.exchange(false)) return;
    if (g_thread.joinable()) g_thread.join();
    std::lock_guard<std::mutex> lk(g_mu);
    for (auto& u : g_users) if (u.fd >= 0) psp_plat::close_socket(u.fd);
    g_users.clear(); g_games.clear();
    psp_plat::close_socket(g_listen);
    g_listen = -1;
    g_status = "off";
}
bool running() { return g_run.load(); }
std::string status() { std::lock_guard<std::mutex> lk(g_mu); return g_status; }

}  // namespace psp_adhoc_pro_server
