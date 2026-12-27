// mod_transfer.cpp - Settings > Mods > Share Mods: any installed mod from any device to any other on the same network.
//
// Finding: both announce themselves every second (SSDP multicast and broadcast, UDP 1900) with role, name and TCP port. The sender connects to
// the receiver; when a firewall keeps that out, the receiver connects to the sender after three seconds.
// Pairing (Bluetooth's numeric comparison): S -> R "DSMODS2S", X25519 key, name; R -> S "DSMODS2R", key, name, HMAC(Nr, both keys and names);
// S -> R Ns; R -> S Nr. Both show six digits of the hash of all of it, and each player confirms on their device that the codes are equal. Someone
// in between has to commit to a key before knowing the numbers: one chance in a million per try, and both players see it as a wrong code.
// After it everything travels in ChaCha20-Poly1305 records (u32 length, data, 16 bytes tag), one key per direction, the nonce a counter.
// Copying: S the list; R the numbers of the files it wants; S those files in that order; R "DONE".
// The list: "F <mod folder>" / "T <texture pack>" / "S fx_shaders" lines, each followed by its files as "<size> <hash> <path>". S is the folder all
// mods share: the sent mods' own lit/<folder>/ files, the shaders, and a manifest whose draws are merged into the receiver's.
// The receiver trusts nothing in the list: names, paths and sizes are checked, programs refused (as in modzip_import.cpp).
// What arrives waits in <mods>/.transfer_new and goes into place at the next start (apply_pending), before anything reads the mods: the running
// game knows the old files by size and opens them by path.
// Loose files directly in the mods folder are not sent: they belong to no mod.
// A phone keeps a mod's replacement pictures as ASTC, which its GPU reads as they are: a PNG has to be decoded and copied at four times the size,
// a stutter when a fighter comes in. They are made here as they arrive; the file says which PNG it was made from, so it is not sent again.
#include "mod_transfer.h"

void dissidia_transfer_register();
void dissidia_transfer_apply_pending();
#ifndef PSPRECOMP_HAVE_MBEDTLS
void dissidia_transfer_register() {}   // no encryption in this build: not offered
void dissidia_transfer_apply_pending() {}
#else
#include "modzip_import.h"
#include "psp_env_hot.h"
#include "psp_platform.h"
#include "psp_settings.h"
#include "psp_tex_pack.h"

#include <mbedtls/chachapoly.h>
#include <mbedtls/ctr_drbg.h>
#include <mbedtls/ecdh.h>
#include <mbedtls/entropy.h>
#include <mbedtls/md.h>

#include <algorithm>
#include <array>
#include <cerrno>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <deque>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <map>
#include <mutex>
#include <set>
#include <thread>
#include <vector>
#ifndef _WIN32
#include <ifaddrs.h>
#include <net/if.h>
#endif
#ifdef __ANDROID__
#include "psp_android.h"
#include <sys/system_properties.h>
#endif
#ifndef MSG_NOSIGNAL
#define MSG_NOSIGNAL 0   // Windows has no SIGPIPE, macOS a socket option
#endif

namespace fs = std::filesystem;

namespace dissidia_transfer {
namespace {

constexpr char kGroup[] = "239.255.255.250";
constexpr uint16_t kPort = 1900;
constexpr char kService[] = "urn:psprecomp-mods:2";
constexpr char kFx[] = "fx_shaders";
constexpr size_t kMaxList = 64u << 20, kMaxFiles = 400000, kBlock = 1u << 20;
constexpr uint64_t kMaxFile = 4ull << 30, kMaxTotal = 64ull << 30;
using Clock = std::chrono::steady_clock;

std::string u8(const fs::path& p) { return p.u8string(); }
std::string slashes(const fs::path& p) { std::string s = p.generic_u8string(); return s; }
std::string mb(uint64_t b) { return std::to_string((b + (1 << 20) - 1) >> 20) + " MB"; }

std::string read_text(const fs::path& p) {
    std::ifstream f(p, std::ios::binary);
    return std::string((std::istreambuf_iterator<char>(f)), std::istreambuf_iterator<char>());
}
bool write_text(const fs::path& p, const std::string& s) {
    std::ofstream f(p, std::ios::binary | std::ios::trunc);
    f.write(s.data(), std::streamsize(s.size()));
    f.close();
    return bool(f);
}

struct Hash {   // over the bytes in pieces of any size that is a multiple of 8, except the last
    uint64_t x = 0x9E3779B97F4A7C15ull;
    void add(const uint8_t* p, size_t n) {
        const auto mix = [this](uint64_t v) { x = (x ^ v) * 0xFF51AFD7ED558CCDull; x ^= x >> 32; };
        for (; n >= 8; p += 8, n -= 8) { uint64_t v; std::memcpy(&v, p, 8); mix(v); }
        if (n) { uint64_t v = 0; std::memcpy(&v, p, n); mix(v ^ (uint64_t(n) << 56)); }
    }
};
bool hash_file(const fs::path& p, uint64_t size, std::vector<uint8_t>& buf, uint64_t* h) {
    std::ifstream f(p, std::ios::binary);
    Hash a;
    buf.resize(kBlock);
    while (size) {
        const size_t n = size_t(std::min<uint64_t>(size, kBlock));
        if (!f.read(reinterpret_cast<char*>(buf.data()), std::streamsize(n))) return false;
        a.add(buf.data(), n);
        size -= n;
    }
    *h = a.x;
    return true;
}

// ---- sockets
struct Sock {
    int fd = -1;
    Sock() = default;
    explicit Sock(int f) : fd(f) {}
    Sock(const Sock&) = delete;
    Sock& operator=(const Sock&) = delete;
    void reset(int f = -1) { if (fd >= 0) psp_plat::close_socket(fd); fd = f; }
    ~Sock() { reset(); }
};
void no_block(int fd) {
#ifdef _WIN32
    psp_plat::set_nonblocking(fd);
#else
    ::fcntl(fd, F_SETFL, ::fcntl(fd, F_GETFL, 0) | O_NONBLOCK);
#endif
#ifdef SO_NOSIGPIPE
    int one = 1;
    setsockopt(fd, SOL_SOCKET, SO_NOSIGPIPE, &one, sizeof one);
#endif
}
bool wait_for(int fd, short ev, int ms) {
    struct pollfd p{};
    p.fd = decltype(p.fd)(fd);
    p.events = ev;
    return psp_plat::poll_(&p, 1, ms) > 0;
}
// All n bytes, or false: stopped, closed, or nothing moved for `quiet_s` seconds (negative: not done after that many).
bool xfer(int fd, uint8_t* p, size_t n, bool out, const Control& c, int quiet_s) {
    auto last = Clock::now();
    while (n) {
        if (c.stop) return false;
        if (!wait_for(fd, out ? POLLOUT : POLLIN, 200)) {
            if (Clock::now() - last > std::chrono::seconds(std::abs(quiet_s))) return false;
            continue;
        }
        const int want = int(std::min<size_t>(n, 1u << 18));
        const int r = int(out ? ::send(fd, reinterpret_cast<const char*>(p), want, MSG_NOSIGNAL) : ::recv(fd, reinterpret_cast<char*>(p), want, 0));
        if (r == 0) return false;
        if (r < 0) {
#ifdef _WIN32
            if (WSAGetLastError() == WSAEWOULDBLOCK) continue;
#else
            if (errno == EAGAIN || errno == EWOULDBLOCK || errno == EINTR) continue;
#endif
            return false;
        }
        p += r; n -= size_t(r);
        if (quiet_s > 0) last = Clock::now(); else if (n && Clock::now() - last > std::chrono::seconds(-quiet_s)) return false;
    }
    return true;
}
bool put_raw(int fd, const void* p, size_t n, const Control& c, int quiet_s) { return xfer(fd, const_cast<uint8_t*>(static_cast<const uint8_t*>(p)), n, true, c, quiet_s); }
bool take_raw(int fd, void* p, size_t n, const Control& c, int quiet_s) { return xfer(fd, static_cast<uint8_t*>(p), n, false, c, quiet_s); }
std::vector<in_addr> local_addrs() {   // this machine's own IPv4 addresses
    std::vector<in_addr> v;
#ifdef _WIN32
    const SOCKET s = socket(AF_INET, SOCK_DGRAM, 0);
    INTERFACE_INFO info[32]; DWORD got = 0;
    if (s != INVALID_SOCKET && WSAIoctl(s, SIO_GET_INTERFACE_LIST, nullptr, 0, info, sizeof info, &got, nullptr, nullptr) == 0)
        for (DWORD i = 0; i < got / sizeof(INTERFACE_INFO); i++) if (info[i].iiFlags & IFF_UP) v.push_back(info[i].iiAddress.AddressIn.sin_addr);
    if (s != INVALID_SOCKET) closesocket(s);
#else
    ifaddrs* ifs = nullptr;
    if (getifaddrs(&ifs) == 0) {
        for (ifaddrs* f = ifs; f; f = f->ifa_next)
            if (f->ifa_addr && f->ifa_addr->sa_family == AF_INET && (f->ifa_flags & IFF_UP)) v.push_back(reinterpret_cast<sockaddr_in*>(f->ifa_addr)->sin_addr);
        freeifaddrs(ifs);
    }
#endif
    return v;
}
bool home_network(uint32_t a) {   // host order: only private addresses, never the internet
    return a >> 24 == 10 || a >> 24 == 127 || a >> 20 == (172u << 4 | 1) || a >> 16 == (192u << 8 | 168) || a >> 16 == (169u << 8 | 254);
}
std::string plain(const std::string& s) {   // a name from the network, fit to show
    std::string o;
    for (char ch : s) if (ch >= 32 && ch < 127) o += ch;
    if (o.size() > 40) o.resize(40);
    return o.empty() ? "device" : o;
}
std::string field(const std::string& msg, const char* key) {
    const size_t k = msg.find(std::string("\r\n") + key + ": ");
    if (k == std::string::npos) return "";
    const size_t b = k + 4 + std::strlen(key), e = msg.find("\r\n", b);
    return e == std::string::npos ? "" : msg.substr(b, e - b);
}
bool digits(const std::string& s, size_t max) { return !s.empty() && s.size() <= max && s.find_first_not_of("0123456789") == std::string::npos; }

// numbers travel little-endian, as every machine the game runs on stores them

// ---- pairing and encryption
using Key = std::array<uint8_t, 32>;
Key hmac(const uint8_t* key, size_t kn, const std::string& m) {
    Key o{};
    mbedtls_md_hmac(mbedtls_md_info_from_type(MBEDTLS_MD_SHA256), key, kn, reinterpret_cast<const uint8_t*>(m.data()), m.size(), o.data());
    return o;
}
std::string str(const Key& k) { return std::string(reinterpret_cast<const char*>(k.data()), k.size()); }

struct Random {
    mbedtls_entropy_context e;
    mbedtls_ctr_drbg_context d;
    bool ok;
    Random() { mbedtls_entropy_init(&e); mbedtls_ctr_drbg_init(&d); ok = mbedtls_ctr_drbg_seed(&d, mbedtls_entropy_func, &e, nullptr, 0) == 0; }
    ~Random() { mbedtls_ctr_drbg_free(&d); mbedtls_entropy_free(&e); }
    Random(const Random&) = delete;
    Random& operator=(const Random&) = delete;
    bool fill(uint8_t* p, size_t n) { return ok && mbedtls_ctr_drbg_random(&d, p, n) == 0; }
};
struct X25519 {   // one key pair, used for one connection
    mbedtls_ecp_group g;
    mbedtls_mpi secret;
    mbedtls_ecp_point pub;
    X25519() { mbedtls_ecp_group_init(&g); mbedtls_mpi_init(&secret); mbedtls_ecp_point_init(&pub); }
    ~X25519() { mbedtls_ecp_point_free(&pub); mbedtls_mpi_free(&secret); mbedtls_ecp_group_free(&g); }
    X25519(const X25519&) = delete;
    X25519& operator=(const X25519&) = delete;
    bool make(Random& r, Key* out) {
        size_t n = 0;
        return r.ok && mbedtls_ecp_group_load(&g, MBEDTLS_ECP_DP_CURVE25519) == 0 && mbedtls_ecdh_gen_public(&g, &secret, &pub, mbedtls_ctr_drbg_random, &r.d) == 0 &&
               mbedtls_ecp_point_write_binary(&g, &pub, MBEDTLS_ECP_PF_UNCOMPRESSED, &n, out->data(), out->size()) == 0 && n == 32;
    }
    bool agree(Random& r, const Key& theirs, Key* out) {
        mbedtls_ecp_point q;
        mbedtls_mpi z;
        mbedtls_ecp_point_init(&q); mbedtls_mpi_init(&z);
        const bool ok = mbedtls_ecp_point_read_binary(&g, &q, theirs.data(), theirs.size()) == 0 && mbedtls_ecdh_compute_shared(&g, &z, &q, &secret, mbedtls_ctr_drbg_random, &r.d) == 0 &&
                        mbedtls_mpi_cmp_int(&z, 0) != 0 && mbedtls_mpi_write_binary_le(&z, out->data(), out->size()) == 0;
        mbedtls_mpi_free(&z); mbedtls_ecp_point_free(&q);
        return ok;
    }
};

struct Link {   // the connection to the paired device
    Sock s;
    std::string peer, code;   // its name; "123 456"
    mbedtls_chachapoly_context out, in;
    uint64_t sent = 0, got = 0;
    std::vector<uint8_t> buf;
    Link() { mbedtls_chachapoly_init(&out); mbedtls_chachapoly_init(&in); }
    ~Link() { mbedtls_chachapoly_free(&out); mbedtls_chachapoly_free(&in); }
    Link(const Link&) = delete;
    Link& operator=(const Link&) = delete;

    static std::array<uint8_t, 12> nonce(uint64_t n) { std::array<uint8_t, 12> a{}; std::memcpy(&a[4], &n, 8); return a; }
    bool put(const void* p, size_t n, const Control& c, int quiet_s = 30) {   // one record of up to kBlock bytes
        const uint32_t len = uint32_t(n);
        buf.resize(4 + n + 16);
        std::memcpy(buf.data(), &len, 4);
        return mbedtls_chachapoly_encrypt_and_tag(&out, n, nonce(sent++).data(), buf.data(), 4, static_cast<const uint8_t*>(p), buf.data() + 4, buf.data() + 4 + n) == 0 &&
               put_raw(s.fd, buf.data(), buf.size(), c, quiet_s);
    }
    bool take(void* p, size_t n, const Control& c, int quiet_s = 30) {   // the next record, which has to have n bytes
        uint8_t head[4];
        uint32_t len = 0;
        if (!take_raw(s.fd, head, 4, c, quiet_s)) return false;
        std::memcpy(&len, head, 4);
        if (len != n || n > kBlock) return false;
        buf.resize(n + 16);
        return take_raw(s.fd, buf.data(), buf.size(), c, 30) && mbedtls_chachapoly_auth_decrypt(&in, n, nonce(got++).data(), head, 4, buf.data() + n, buf.data(), static_cast<uint8_t*>(p)) == 0;
    }
    bool put_all(const void* p, size_t n, const Control& c) { for (size_t i = 0; i < n; i += kBlock) if (!put(static_cast<const uint8_t*>(p) + i, std::min(kBlock, n - i), c)) return false; return true; }
    bool take_all(void* p, size_t n, const Control& c) { for (size_t i = 0; i < n; i += kBlock) if (!take(static_cast<uint8_t*>(p) + i, std::min(kBlock, n - i), c)) return false; return true; }
};

constexpr size_t kName = 40;
bool handshake(Link& l, bool sender, std::string name, Random& rnd, const Control& c) {
    X25519 dh;
    Key mine, theirs, my_n, their_n, commit, z;
    name.resize(kName, 0);
    if (!dh.make(rnd, &mine) || !rnd.fill(my_n.data(), my_n.size())) return false;
    const auto put = [&](const std::string& m) { return put_raw(l.s.fd, m.data(), m.size(), c, -5); };   // in all: a device that sends a byte now and then must not hold up the search
    const auto take = [&](void* p, size_t n) { return take_raw(l.s.fd, p, n, c, -5); };
    const std::string ms = "DSMODS2S", mr = "DSMODS2R";
    char hi[8], nm[kName];
    const auto hello = [&](const std::string& want) { return take(hi, 8) && !std::memcmp(hi, want.data(), 8) && take(theirs.data(), 32) && take(nm, kName); };
    std::string keys;
    if (sender) {
        if (!put(ms + str(mine) + name) || !hello(mr) || !take(commit.data(), 32)) return false;
        keys = str(mine) + str(theirs) + name + std::string(nm, kName);
        if (!put(str(my_n)) || !take(their_n.data(), 32) || hmac(their_n.data(), 32, keys) != commit) return false;
    } else {
        if (!hello(ms)) return false;
        keys = str(theirs) + str(mine) + std::string(nm, kName) + name;
        if (!put(mr + str(mine) + name + str(hmac(my_n.data(), 32, keys))) || !take(their_n.data(), 32) || !put(str(my_n))) return false;
    }
    if (mine == theirs || !dh.agree(rnd, theirs, &z)) return false;
    const std::string all = keys + (sender ? str(my_n) + str(their_n) : str(their_n) + str(my_n));
    const Key t = hmac(reinterpret_cast<const uint8_t*>("DSMODS2 code"), 12, all), prk = hmac(t.data(), 32, str(z));
    const Key ks = hmac(prk.data(), 32, "sender"), kr = hmac(prk.data(), 32, "receiver");
    mbedtls_chachapoly_setkey(&l.out, (sender ? ks : kr).data());
    mbedtls_chachapoly_setkey(&l.in, (sender ? kr : ks).data());
    uint64_t v = 0;
    std::memcpy(&v, t.data(), 8);
    char code[16];
    std::snprintf(code, sizeof code, "%03u %03u", unsigned(v / 1000 % 1000), unsigned(v % 1000));
    l.code = code;
    l.peer = plain(std::string(nm, strnlen(nm, kName)));
    return true;
}

// ---- the list
struct File { uint64_t size = 0, hash = 0; std::string path; fs::path from; std::string astc; };   // astc: the path it gets when it is made into one
struct Folder { char kind; std::string name; std::vector<File> files; };   // kind F, T, S: see the top
fs::path place(const fs::path& mods, const Folder& f) { return f.kind == 'T' ? mods / "texpacks" / fs::u8path(f.name) : mods / fs::u8path(f.name); }

bool part_ok(const std::string& s) {
    if (s.empty() || s.size() > 200 || s == "." || s == ".." || s.back() == '.' || s.back() == ' ') return false;
    for (unsigned char ch : s) if (ch < 32 || ch == 127 || std::strchr("<>:\"|?*\\/", ch)) return false;
    return true;
}
bool folder_ok(const std::string& s) { return part_ok(s) && s[0] != '.' && s[0] != '_' && s.size() <= 100; }

// the draws of a manifest: where the array starts and ends, and each {...} in it
bool split_draws(const std::string& t, size_t* from, size_t* to, std::vector<std::string>* out) {
    size_t i = t.find("\"draws\"");
    if (i == std::string::npos || (i = t.find('[', i)) == std::string::npos) return false;
    *from = ++i;
    int depth = 0;
    size_t start = 0;
    for (bool str = false; i < t.size(); i++) {
        const char ch = t[i];
        if (str) { if (ch == '\\') i++; else if (ch == '"') str = false; continue; }
        if (ch == '"') str = true;
        else if (ch == '{' || ch == '[') { if (depth++ == 0) start = i; }
        else if (ch == '}' || ch == ']') {
            if (depth == 0) { *to = i; return ch == ']'; }
            if (--depth == 0) out->push_back(t.substr(start, i + 1 - start));
        }
    }
    return false;
}
std::string draw_folder(const std::string& d) {   // "name": "lit/<folder>/0" -> <folder>
    size_t k = d.find("\"name\"");
    if (k == std::string::npos || (k = d.find('"', d.find(':', k))) == std::string::npos || d.compare(k + 1, 4, "lit/") != 0) return "";
    const size_t e = d.find_first_of("/\"", k + 5);
    return e == std::string::npos || d[e] != '/' ? "" : d.substr(k + 5, e - k - 5);
}

std::vector<Folder> list_mods(const fs::path& mods, const std::string& what, const Control& c, const Say& say, std::string* bad) {
    // `bad`: something that cannot be read. The receiver deletes what the list leaves out, so a list with holes is never sent.
    std::vector<Folder> out;
    std::error_code ec;
    auto tree = [&](Folder& f, const fs::path& root, const std::string& prefix) {
        std::error_code e;
        if (!fs::exists(root, e) && !e) return;
        for (auto it = fs::recursive_directory_iterator(root, e); !e && it != fs::recursive_directory_iterator(); it.increment(e)) {
            std::error_code e2;
            if (!it->is_regular_file(e2)) { if (e2) *bad = u8(it->path().filename()); continue; }
            File x;
            x.path = prefix + slashes(it->path().lexically_relative(root));
            x.from = it->path();
            x.size = it->file_size(e2);
            if (!safe_path(x.path)) continue;
            if (e2 || x.size > kMaxFile) *bad = x.path; else f.files.push_back(std::move(x));
        }
        if (e) *bad = f.name;
    };
    Folder fx{'S', kFx, {}};
    if (what.compare(0, 9, "texpacks/") == 0) {
        Folder f{'T', what.substr(9), {}};
        if (folder_ok(f.name)) { tree(f, place(mods, f), ""); if (!f.files.empty()) out.push_back(std::move(f)); }
    } else for (auto it = fs::directory_iterator(mods, ec); !ec && it != fs::directory_iterator(); it.increment(ec)) {
        std::error_code e2;
        const fs::path dir = it->path();
        Folder f{'F', u8(dir.filename()), {}};
        if (!folder_ok(f.name) || !fs::is_directory(dir / "install", e2) || !fs::is_regular_file(dir / "mod.json", e2)) continue;
        if (what.empty() ? dissidia_modzip::json_is_off(read_text(dir / "mod.json")) : f.name != what) continue;
        tree(f, dir, "");
        tree(fx, mods / kFx / "lit" / dir.filename(), "lit/" + f.name + "/");
        out.push_back(std::move(f));
    }
    std::sort(out.begin(), out.end(), [](const Folder& a, const Folder& b) { return a.name < b.name; });
    if (!fx.files.empty()) {
        for (const char* n : {"lit/character.frag", "manifest.json"}) {
            std::error_code e2;
            const uint64_t size = fs::file_size(mods / kFx / n, e2);
            if (!e2) fx.files.push_back({size, 0, n, mods / kFx / n, {}});
        }
        out.push_back(std::move(fx));
    }
    std::vector<uint8_t> buf;
    size_t n = 0;
    for (Folder& f : out) {
        say("Reading " + f.name + " (" + std::to_string(++n) + " of " + std::to_string(out.size()) + ")");
        for (File& x : f.files) {
            if (c.stop || !bad->empty()) return {};
            if (!hash_file(x.from, x.size, buf, &x.hash)) *bad = f.name + "/" + x.path;
        }
    }
    return out;
}

bool makes_astc() {
#ifdef __ANDROID__
    constexpr bool phone = true;
#else
    constexpr bool phone = false;
#endif
    const char* e = std::getenv("PSPRECOMP_TRANSFER_ASTC");
    return e && e[0] ? e[0] != '0' : phone;
}
void name_astc(Folder& f) {   // a mod's replacement pictures (<16 hex>.png) that do not come with an ASTC file of their own
    std::set<std::string> all;
    for (const File& x : f.files) all.insert(x.path);
    for (File& x : f.files) {
        const size_t n = x.path.size();
        if (n < 21 || x.path[n - 21] != '/' || x.path.compare(n - 4, 4, ".png") != 0 || x.path.find_first_not_of("0123456789abcdefABCDEF", n - 20) != n - 4) continue;
        const std::string a = x.path.substr(0, n - 4) + ".astc";
        if (!all.count(a)) x.astc = a;
    }
}
// The pictures among `which` of f, which arrived in dir, as ASTC (their path changes). The sender waits meanwhile, so one that is not done after
// 2 minutes stays a PNG, which works too and is tried again by the next copy. (An NT fighter's 40 pictures: some seconds.)
void make_astc(const fs::path& dir, Folder& f, const std::vector<size_t>& which, const Control& c) {
    std::vector<File*> todo;
    for (size_t k : which) if (!f.files[k].astc.empty()) todo.push_back(&f.files[k]);
    const auto end = Clock::now() + std::chrono::seconds(120);
    std::atomic<size_t> next{0};
    std::mutex large;   // a 4096x8192 one takes 500 MB: one of those at a time
    const auto work = [&] {
        for (size_t i; (i = next++) < todo.size() && !c.stop && Clock::now() < end;) {
            File& x = *todo[i];
            const fs::path png = dir / fs::u8path(x.path), out = dir / fs::u8path(x.astc);
            const std::string in = read_text(png);
            std::unique_lock<std::mutex> one(large, std::defer_lock);
            if (in.size() > 24 && (uint64_t(uint8_t(in[18])) * 256 + uint8_t(in[19])) * (uint8_t(in[22]) * 256 + uint8_t(in[23])) > (8u << 20)) one.lock();   // (width and height in the PNG's header)
            std::vector<uint8_t> px, a;
            int w = 0, h = 0;
            std::string err;
            if (!psp_png_decode_rgba(reinterpret_cast<const uint8_t*>(in.data()), in.size(), px, w, h, &err) || !psp_astc_encode(px.data(), w, h, 40.0, x.hash, a)) continue;
            std::error_code ec;
            if (!write_text(out, std::string(a.begin(), a.end()))) { fs::remove(out, ec); continue; }
            fs::remove(png, ec);
            x.path = x.astc;
        }
    };
    std::vector<std::thread> t;
    for (size_t n = std::min<size_t>({todo.size(), 6, std::max(2u, std::thread::hardware_concurrency()) - 1}); n > 1; n--) t.emplace_back(work);
    work();
    for (std::thread& x : t) x.join();
}
bool made_from(const fs::path& astc, uint64_t hash) {
    std::error_code ec;
    if (!fs::is_regular_file(astc, ec)) return false;
    const std::string s = read_text(astc);
    return hash && psp_astc_source(reinterpret_cast<const uint8_t*>(s.data()), s.size()) == hash;
}

bool parse_list(const std::string& t, std::vector<Folder>* out, std::string* err) {
    size_t files = 0;
    uint64_t total = 0;
    std::set<std::string> names, paths;
    const auto whole = [&] { return out->empty() || out->back().kind != 'F' || paths.count("mod.json"); };
    for (size_t at = 0; at < t.size();) {
        const size_t e = t.find('\n', at);
        if (e == std::string::npos) { *err = "the list is cut off"; return false; }
        const std::string l = t.substr(at, e - at);
        at = e + 1;
        if (l.size() > 2 && l[1] == ' ' && std::strchr("FTS", l[0])) {
            const std::string n = l.substr(2);
            if (!folder_ok(n) || (l[0] == 'S') != (n == kFx) || (l[0] == 'F' && (n == "texpacks" || n == "textures")) || !names.insert(l).second) { *err = "a folder name is not allowed"; return false; }
            if (!whole()) { *err = "a mod has no mod.json"; return false; }
            out->push_back({l[0], n, {}});
            paths.clear();
            continue;
        }
        const size_t a = l.find(' '), b = a == std::string::npos ? a : l.find(' ', a + 1);
        if (b == std::string::npos || out->empty() || !digits(l.substr(0, a), 12) || b - a - 1 != 16 ||
            l.find_first_not_of("0123456789abcdef", a + 1) != b) { *err = "the list cannot be read"; return false; }
        File f;
        f.size = std::strtoull(l.c_str(), nullptr, 10);
        f.hash = std::strtoull(l.c_str() + a + 1, nullptr, 16);
        f.path = l.substr(b + 1);
        total += f.size;
        if ((out->back().kind == 'S' && f.path != "manifest.json" && f.path.compare(0, 4, "lit/") != 0) || !safe_path(f.path) || !paths.insert(f.path).second) { *err = "a file name is not allowed"; return false; }
        if (f.size > kMaxFile || total > kMaxTotal || ++files > kMaxFiles) { *err = "it is too large"; return false; }
        out->back().files.push_back(std::move(f));
    }
    if (!whole()) { *err = "a mod has no mod.json"; return false; }
    for (const Folder& s : *out) if (s.kind == 'S') for (const File& f : s.files) {   // lighting: the shared files, else only that of a mod in this list
        const size_t e = f.path.find('/', 4);
        if (f.path == "manifest.json" || f.path == "lit/character.frag") continue;
        if (e == std::string::npos || std::none_of(out->begin(), out->end(), [&](const Folder& m) { return m.kind == 'F' && f.path.compare(4, e - 4, m.name) == 0; })) { *err = "a file name is not allowed"; return false; }
    }
    return true;
}

bool connect_to(Sock& s, const sockaddr_in& to, const Control& c, int ms) {
    s.reset(int(socket(AF_INET, SOCK_STREAM, 0)));
    if (s.fd < 0) return false;
    no_block(s.fd);
    (void)!::connect(s.fd, reinterpret_cast<const sockaddr*>(&to), sizeof to);
    for (; ms > 0 && !c.stop; ms -= 100) {
        if (!wait_for(s.fd, POLLOUT, 100)) continue;
        int bad = 0;
        socklen_t bl = sizeof bad;
        return getsockopt(s.fd, SOL_SOCKET, SO_ERROR, reinterpret_cast<char*>(&bad), &bl) == 0 && !bad;
    }
    return false;
}

// Finds the other device and pairs with it. "" = `l` is ready, else the text to end with.
// shortcut: with several devices waiting it takes the first one that answers (the players see its name), add a list if anyone needs it
std::string pair(bool sender, const std::string& name, Link& l, Control& c, const Say& say) {
    psp_plat::net_init();
#ifdef __ANDROID__
    // or the Wi-Fi driver drops the other device's announcements
    // shortcut: stays on until a LAN session ends or the app closes (releasing it here could take it from a running session), count users if battery matters
    psp_android_wifi_multicast_lock(true);
#endif
    Random rnd;
    uint8_t idb[4];
    if (!rnd.fill(idb, 4)) return "Not possible: no secure random numbers\nNothing was copied.";
    char id[12];
    std::snprintf(id, sizeof id, "%02x%02x%02x%02x", idb[0], idb[1], idb[2], idb[3]);
    Sock hear(int(socket(AF_INET, SOCK_DGRAM, 0))), tell(int(socket(AF_INET, SOCK_DGRAM, 0))), door(int(socket(AF_INET, SOCK_STREAM, 0)));
    int one = 1;
    sockaddr_in me{};
    me.sin_family = AF_INET;
    socklen_t ml = sizeof me;
    if (hear.fd < 0 || tell.fd < 0 || door.fd < 0 || ::bind(door.fd, reinterpret_cast<sockaddr*>(&me), sizeof me) != 0 || ::listen(door.fd, 4) != 0 ||
        getsockname(door.fd, reinterpret_cast<sockaddr*>(&me), &ml) != 0) return "No network\nConnect both devices to the same network and try again.";
    const uint16_t my_port = ntohs(me.sin_port);
    no_block(door.fd);
    no_block(hear.fd);
    setsockopt(tell.fd, SOL_SOCKET, SO_BROADCAST, PSP_SOCKOPT_CAST(&one), sizeof one);
    setsockopt(hear.fd, SOL_SOCKET, SO_REUSEADDR, PSP_SOCKOPT_CAST(&one), sizeof one);
#ifdef __APPLE__
    setsockopt(hear.fd, SOL_SOCKET, SO_REUSEPORT, &one, sizeof one);
#endif
    me.sin_port = htons(kPort);
    if (::bind(hear.fd, reinterpret_cast<sockaddr*>(&me), sizeof me) != 0)   // the other device can still find this one
        std::fprintf(stderr, "[TRANSFER] UDP port 1900 is taken by another program: waiting to be found\n");
    for (const in_addr& a : local_addrs()) {
        ip_mreq m{};
        inet_pton(AF_INET, kGroup, &m.imr_multiaddr);
        m.imr_interface = a;
        setsockopt(hear.fd, IPPROTO_IP, IP_ADD_MEMBERSHIP, PSP_SOCKOPT_CAST(&m), sizeof m);   // an interface without multicast: broadcast is left
    }
    const std::string note = std::string("NOTIFY * HTTP/1.1\r\nHOST: 239.255.255.250:1900\r\nCACHE-CONTROL: max-age=10\r\nNT: ") + kService + "\r\nNTS: ssdp:alive\r\nUSN: " + id +
                             "\r\nX-ROLE: " + (sender ? "send" : "receive") + "\r\nX-PORT: " + std::to_string(my_port) + "\r\n\r\n";
    const std::string look = std::string("Looking for the other device...\nOn the other device open Settings > Mods > Share Mods and choose ") + (sender ? "Receive" : "what to send") +
                             ". Both have to be on the same network. Choose this row again to stop.";
    say(look);

    auto next = Clock::now(), knock = next;
    const auto until = next + std::chrono::minutes(10);
    sockaddr_in peer{};
    bool known = false, paired = false;
    while (!paired) {
        if (c.stop) return "Stopped\nNothing was copied.";
        const auto now = Clock::now();
        if (now > until) return "No other device found\nBoth have to be on the same network. A firewall or a guest network can keep them apart.";
        if (now >= next) {
            next = now + std::chrono::seconds(1);
            sockaddr_in to{};
            to.sin_family = AF_INET;
            to.sin_port = htons(kPort);
            for (const in_addr& a : local_addrs()) {   // on each network it is on, not only the default one
                setsockopt(tell.fd, IPPROTO_IP, IP_MULTICAST_IF, PSP_SOCKOPT_CAST(&a), sizeof a);
                inet_pton(AF_INET, kGroup, &to.sin_addr);
                (void)!::sendto(tell.fd, note.data(), int(note.size()), MSG_NOSIGNAL, reinterpret_cast<sockaddr*>(&to), sizeof to);
            }
            to.sin_addr.s_addr = htonl(INADDR_BROADCAST);
            (void)!::sendto(tell.fd, note.data(), int(note.size()), MSG_NOSIGNAL, reinterpret_cast<sockaddr*>(&to), sizeof to);
        }
        sockaddr_in from{};
        socklen_t fl = sizeof from;
        if (wait_for(door.fd, POLLIN, 50)) {
            l.s.reset(int(::accept(door.fd, reinterpret_cast<sockaddr*>(&from), &fl)));
            if (l.s.fd >= 0 && home_network(ntohl(from.sin_addr.s_addr))) { no_block(l.s.fd); paired = handshake(l, sender, name, rnd, c); }
            if (!paired) l.s.reset();
            continue;
        }
        if (wait_for(hear.fd, POLLIN, 50)) {
            char b[1500];
            const int n = int(::recvfrom(hear.fd, b, sizeof b, 0, reinterpret_cast<sockaddr*>(&from), &fl));
            const std::string msg(b, size_t(std::max(n, 0))), port = field(msg, "X-PORT");
            if (msg.compare(0, 6, "NOTIFY") == 0 && field(msg, "NT") == kService && field(msg, "X-ROLE") == (sender ? "receive" : "send") && digits(port, 5) && home_network(ntohl(from.sin_addr.s_addr))) {
                const int pn = std::atoi(port.c_str());
                if (pn >= 1024 && pn <= 65535) {
                    if (!known) knock = now + std::chrono::seconds(sender ? 0 : 3);
                    known = true;
                    peer = from;
                    peer.sin_port = htons(uint16_t(pn));
                }
            }
        }
        if (known && now >= knock) {
            knock = now + std::chrono::seconds(6);
            known = false;
            paired = connect_to(l.s, peer, c, 2000) && handshake(l, sender, name, rnd, c);
            if (!paired) l.s.reset();
        }
    }

    c.confirm = false;
    say("Same code on " + l.peer + "? " + l.code + "\nIf " + l.peer + " shows the code " + l.code + " too, choose this row again on both devices. If it shows another code or none, do nothing: this ends by itself in a minute.");
    const auto limit = Clock::now() + std::chrono::seconds(60);
    char ok[4] = "";
    for (bool said = false, heard = false; !said || !heard;) {
        if (c.stop) return "Stopped\nNothing was copied.";
        if (Clock::now() > limit) return "Not confirmed\nNothing was copied. The code has to be confirmed on both devices within a minute.";
        if (!heard && wait_for(l.s.fd, POLLIN, 100)) {
            if (!l.take(ok, 2, c, 5) || std::memcmp(ok, "OK", 2) != 0) return l.peer + " ended it\nNothing was copied.";
            heard = true;
        }
        if (!said && c.confirm) {
            if (!l.put("OK", 2, c)) return l.peer + " ended it\nNothing was copied.";
            said = true;
            if (!heard) say("Waiting for " + l.peer + ", code " + l.code + "\nConfirm the code there too.");
        }
        if (heard) std::this_thread::sleep_for(std::chrono::milliseconds(20));
    }
    return "";
}

bool move_over(const fs::path& from, const fs::path& to) {
    std::error_code ec;
    fs::create_directories(to.parent_path(), ec);
    fs::rename(from, to, ec);
    if (ec != std::errc::cross_device_link) return !ec;   // (a mod folder can be a link to another drive)
    return fs::copy_file(from, to, fs::copy_options::overwrite_existing, ec) && !ec && fs::remove(from, ec);
}

// ---- what waits for the next start: <mods>/.transfer_new/<kind>_<folder>/files/ (what is new or changed) and `list`, written last: every path the
// sent version has, or for S the sent mods' folders. Without `list` it is not whole and is thrown away.
fs::path pending(const fs::path& mods, const Folder& f) { return mods / ".transfer_new" / fs::u8path(std::string(1, f.kind) + "_" + f.name); }
std::string lower(std::string s) { for (char& ch : s) if (ch >= 'A' && ch <= 'Z') ch += 32; return s; }

// the files under dir/install that the sent version no longer has. One spelled in another case is the same file on Windows and Android.
std::vector<fs::path> no_longer_sent(const fs::path& dir, const std::set<std::string>& keep) {
    std::map<std::string, std::string> low;
    for (const std::string& k : keep) low[lower(k)] = k;
    std::vector<fs::path> gone;
    std::error_code ec;
    for (auto it = fs::recursive_directory_iterator(dir / "install", ec); !ec && it != fs::recursive_directory_iterator(); it.increment(ec)) {
        std::error_code e2;
        const std::string rel = slashes(it->path().lexically_relative(dir));
        if (!it->is_regular_file(e2) || keep.count(rel) || !safe_path(rel)) continue;   // (a kind of file that is never sent: the player's own)
        const auto l = low.find(lower(rel));
        if (l != low.end() && fs::equivalent(dir / fs::u8path(l->second), it->path(), e2)) continue;
        gone.push_back(it->path());
    }
    return gone;
}

int shader_version(const std::string& t) {
    const size_t k = t.find("lit shader version ");
    return k == std::string::npos ? 0 : std::atoi(t.c_str() + k + 19);
}

// One waiting folder into place: all of it, or nothing of it ("" = done). Stopped half way (power off), the next start does the rest.
std::string apply_one(const fs::path& mods, const fs::path& p, const Folder& f, const std::string& list) {
    const fs::path dir = place(mods, f), files = p / "files", old = p / "old";
    std::error_code ec;
    std::set<std::string> keep;
    for (size_t at = 0, e; (e = list.find('\n', at)) != std::string::npos; at = e + 1) keep.insert(list.substr(at, e - at));
    if (f.kind == 'F') {
        if (fs::exists(dir, ec) && !fs::is_regular_file(dir / "mod.json", ec) && !fs::exists(old / "mod.json", ec)) return "";   // not a mod folder: leave it alone
        const fs::path mj = files / "mod.json";   // a mod that is off here stays off
        if (fs::is_regular_file(mj, ec) && dissidia_modzip::json_is_off(read_text(dir / "mod.json")) && !write_text(mj, dissidia_modzip::json_set_off(read_text(mj)))) return "mod.json";
    } else if (f.kind == 'S') {   // shared with other mods: only the sent mods' draws are replaced, nothing is deleted
        const fs::path man = files / "manifest.json", frag = files / "lit/character.frag", mine = dir / "lit/character.frag";
        if (fs::is_regular_file(man, ec) && !fs::exists(old / "manifest.json", ec)) {   // (old: merged already, by a start that was stopped here)
            const std::string m = merge_fx_manifest(read_text(dir / "manifest.json"), read_text(man), list);
            if (m.empty() || !write_text(man, m)) return "manifest.json";
        }
        if (fs::is_regular_file(frag, ec) && fs::is_regular_file(mine, ec) && shader_version(read_text(frag)) <= shader_version(read_text(mine))) fs::remove(frag, ec);
    }
    std::vector<std::pair<fs::path, fs::path>> did, todo;   // from, to
    std::vector<fs::path> news;
    for (auto it = fs::recursive_directory_iterator(files, ec); !ec && it != fs::recursive_directory_iterator(); it.increment(ec)) {
        std::error_code e2;
        if (it->is_regular_file(e2)) news.push_back(it->path().lexically_relative(files));
    }
    std::sort(news.begin(), news.end(), [](const fs::path& a, const fs::path& b) { return std::make_pair(a == "mod.json", a) < std::make_pair(b == "mod.json", b); });   // mod.json last
    if (f.kind == 'F') for (const fs::path& g : no_longer_sent(dir, keep)) todo.push_back({g, old / g.lexically_relative(dir)});
    for (const fs::path& n : news) {
        if (fs::exists(dir / n, ec)) todo.push_back({dir / n, old / n});
        todo.push_back({files / n, dir / n});
    }
    for (const auto& t : todo) {
        if (move_over(t.first, t.second)) { did.push_back(t); continue; }
        for (auto it = did.rbegin(); it != did.rend(); ++it) move_over(it->second, it->first);
        return slashes(t.first.lexically_relative(mods));
    }
    return "";
}

}  // namespace

bool safe_path(const std::string& rel) {
    if (rel.size() > 400 || dissidia_modzip::bad_ext(rel)) return false;
    for (size_t at = 0;;) {
        const size_t e = rel.find('/', at);
        if (!part_ok(rel.substr(at, e == std::string::npos ? e : e - at))) return false;
        if (e == std::string::npos) return true;
        at = e + 1;
    }
}

bool list_ok(const std::string& list, std::string* err) { std::vector<Folder> f; err->clear(); return parse_list(list, &f, err); }

std::string merge_fx_manifest(const std::string& mine, const std::string& from, const std::string& folders) {
    size_t a = 0, b = 0, x = 0, y = 0;
    std::vector<std::string> old, add, keep;
    if (!split_draws(from, &x, &y, &add)) return "";
    const std::string base = mine.empty() ? "{\n \"version\": 1,\n \"textures\": {},\n \"draws\": []\n}\n" : mine;
    if (!split_draws(base, &a, &b, &old)) return "";
    const std::string all = "\n" + folders;
    auto ours = [&](const std::string& d) { const std::string f = draw_folder(d); return !f.empty() && all.find("\n" + f + "\n") != std::string::npos; };
    for (std::string& d : old) if (!ours(d)) keep.push_back(std::move(d));
    for (std::string& d : add) if (ours(d)) keep.push_back(std::move(d));
    std::string o = base.substr(0, a);
    for (size_t i = 0; i < keep.size(); i++) o += (i ? ",\n  " : "\n  ") + keep[i];
    return o + "\n " + base.substr(b);
}

std::string send(const std::string& mods, const std::string& what, const std::string& name, Control& c, const Say& say) {
    Link l;
    if (const std::string e = pair(true, name, l, c, say); !e.empty()) return e;
    std::string bad;
    const std::vector<Folder> list = list_mods(fs::u8path(mods), what, c, say, &bad);
    if (c.stop) return "Stopped\nNothing was sent.";
    if (!bad.empty()) return "Not sent: a file cannot be read\n" + bad + ". Nothing was changed on " + l.peer + ".";
    if (list.empty()) return what.empty() ? "Nothing to send\nNo installed mod folder is switched on." : "Nothing to send\n" + what + " is no longer installed.";
    std::string text;
    std::vector<const File*> files;
    for (const Folder& f : list) {
        text += std::string(1, f.kind) + " " + f.name + "\n";
        for (const File& x : f.files) {
            char h[48];
            std::snprintf(h, sizeof h, "%llu %016llx ", (unsigned long long)x.size, (unsigned long long)x.hash);
            text += h + x.path + "\n";
            files.push_back(&x);
        }
    }
    const std::string lost = "Not finished: the connection to " + l.peer + " was lost\nMods that arrived whole are kept. Start it again on both devices and it goes on from there.";
    const uint32_t len = uint32_t(text.size());
    uint32_t count = 0;
    if (!l.put(&len, 4, c) || !l.put_all(text.data(), text.size(), c)) return lost;
    say("Comparing with " + l.peer + "...");
    if (!l.take(&count, 4, c, 600)) return lost;   // it reads its own copies first
    if (count > files.size()) return "Not sent: " + l.peer + " refused it\nIt says why.";
    std::vector<uint32_t> want(count);
    if (!l.take_all(want.data(), size_t(count) * 4, c)) return lost;
    uint64_t total = 0, done = 0;
    for (uint32_t i : want) { if (i >= files.size()) return lost; total += files[i]->size; }
    std::vector<uint8_t> buf(kBlock);
    auto shown = Clock::now() - std::chrono::seconds(9);
    for (uint32_t i : want) {
        std::ifstream f(files[i]->from, std::ios::binary);
        for (uint64_t left = files[i]->size; left;) {
            const size_t n = size_t(std::min<uint64_t>(left, kBlock));
            if (!f.read(reinterpret_cast<char*>(buf.data()), std::streamsize(n))) return "Not finished: a file changed\n" + files[i]->path + " could not be read to its end. Try again.";
            if (!l.put(buf.data(), n, c, 300)) return c.stop ? "Stopped\nMods that arrived whole are kept there." : lost;
            left -= n; done += n;
            if (Clock::now() - shown > std::chrono::milliseconds(500)) { shown = Clock::now(); say("Sending " + mb(done) + " of " + mb(total) + "\nTo " + l.peer + ". Choose this row again to stop."); }
        }
    }
    char end[4];
    if (!l.take(end, 4, c, 300) || std::memcmp(end, "DONE", 4) != 0) return lost;
    return "Sent to " + l.peer + (count ? ": " + mb(total) : ": nothing had changed") + "\nRestart the game there to use the mods.";
}

std::string receive(const std::string& mods_dir, const std::string& name, Control& c, const Say& say) {
    Link l;
    if (const std::string e = pair(false, name, l, c, say); !e.empty()) return e;
    const fs::path mods = fs::u8path(mods_dir);
    const std::string lost = "Not finished: the connection to " + l.peer + " was lost\nThe mods that arrived whole are kept. Start it again on both devices and it goes on from there.";
    const uint32_t no = 0xFFFFFFFFu;
    uint32_t len = 0;
    if (!l.take(&len, 4, c, 600)) return lost;
    if (len > kMaxList) { l.put(&no, 4, c); return "Not copied: the list is too large"; }
    std::string text(len, 0), err;
    if (!l.take_all(&text[0], len, c)) return lost;
    std::vector<Folder> list;
    if (!parse_list(text, &list, &err)) { l.put(&no, 4, c); return "Not copied: " + err + "\nNothing was changed."; }

    // What differs from what is here, or waits for the next start already, folder by folder
    std::error_code ec;
    std::vector<uint8_t> buf(kBlock);
    std::vector<uint32_t> want;
    std::vector<std::vector<size_t>> need(list.size());
    std::vector<char> leave(list.size(), 0);
    std::string skipped, folders;
    uint64_t total = 0;
    uint32_t number = 0;
    const bool astc = makes_astc();
    for (size_t i = 0; i < list.size(); i++) {
        Folder& f = list[i];
        say("Comparing " + f.name + " (" + std::to_string(i + 1) + " of " + std::to_string(list.size()) + ")");
        const fs::path dir = place(mods, f);
        const fs::path wait = pending(mods, f);
        if (!fs::is_regular_file(wait / "list", ec)) fs::remove_all(wait, ec);
        const bool theirs = f.kind == 'F' && fs::exists(dir, ec) && !fs::is_regular_file(dir / "mod.json", ec);   // not a mod folder: leave it alone
        leave[i] = theirs;
        if (theirs) skipped += (skipped.empty() ? "" : ", ") + f.name;
        else if (f.kind == 'F') folders += f.name + "\n";
        if (astc && f.kind == 'F') name_astc(f);
        for (size_t k = 0; k < f.files.size(); k++, number++) {
            if (c.stop) return "Stopped\nNothing was copied.";
            File& x = f.files[k];
            if (!x.astc.empty() && !theirs) {
                const fs::path a = wait / "files" / fs::u8path(x.astc);
                if (made_from(fs::exists(a, ec) ? a : dir / fs::u8path(x.astc), x.hash)) { x.path = x.astc; continue; }
            }
            fs::path p = wait / "files" / fs::u8path(x.path);
            if (!fs::exists(p, ec)) p = dir / fs::u8path(x.path);
            uint64_t h = 0;
            ec.clear();
            if (theirs || (x.astc.empty() && fs::is_regular_file(p, ec) && fs::file_size(p, ec) == x.size && !ec && hash_file(p, x.size, buf, &h) && h == x.hash)) continue;
            want.push_back(number);
            need[i].push_back(k);
            total += x.size;
        }
    }
    uint64_t room = 0;
    if (psp_plat::free_bytes(mods_dir.c_str(), &room) && room < total + (256u << 20)) {
        l.put(&no, 4, c);
        return "Not copied: not enough space\n" + mb(total) + " are needed, " + mb(room) + " are free.";
    }
    const fs::path stage = mods / ".transfer_tmp";
    struct Cleanup { fs::path p; ~Cleanup() { std::error_code e; fs::remove_all(p, e); } } cleanup{stage};
    fs::remove_all(stage, ec);
    const uint32_t count = uint32_t(want.size());
    if (!l.put(&count, 4, c) || !l.put_all(want.data(), want.size() * 4, c)) return lost;

    uint64_t done = 0;
    size_t changed = 0;
    auto shown = Clock::now() - std::chrono::seconds(9);
    for (size_t i = 0; i < list.size(); i++) {
        Folder& f = list[i];
        const fs::path dir = place(mods, f), tmp = stage / std::to_string(i);
        for (size_t k : need[i]) {
            const File& x = f.files[k];
            const fs::path p = tmp / fs::u8path(x.path);
            fs::create_directories(p.parent_path(), ec);
            std::ofstream o(p, std::ios::binary | std::ios::trunc);
            Hash h;
            for (uint64_t left = x.size; left;) {
                const size_t n = size_t(std::min<uint64_t>(left, kBlock));
                if (!l.take(buf.data(), n, c)) return c.stop ? "Stopped\nThe mods that arrived whole are kept." : lost;
                h.add(buf.data(), n);
                o.write(reinterpret_cast<const char*>(buf.data()), std::streamsize(n));
                left -= n; done += n;
                if (Clock::now() - shown > std::chrono::milliseconds(500)) {
                    shown = Clock::now();
                    say("Copying " + mb(done) + " of " + mb(total) + "\n" + f.name + " (" + std::to_string(i + 1) + " of " + std::to_string(list.size()) + "). Choose this row again to stop.");
                }
            }
            o.close();
            if (!o) return "Not finished: a file could not be written\n" + f.name + "/" + x.path + ". Is the storage full?";
            if (h.x != x.hash) return "Not finished: a file arrived damaged\n" + f.name + "/" + x.path + ". Try again.";
        }
        if (leave[i]) continue;
        if (astc) { say("Preparing the pictures of " + f.name + " (" + std::to_string(i + 1) + " of " + std::to_string(list.size()) + ")\nThis device uses them in a smaller form."); make_astc(tmp, f, need[i], c); }
        const fs::path wait = pending(mods, f);
        std::set<std::string> keep;
        for (const File& x : f.files) keep.insert(x.path);
        const bool waits = fs::exists(wait, ec);
        if (need[i].empty() && !waits && (f.kind != 'F' || no_longer_sent(dir, keep).empty())) continue;
        std::string all = f.kind == 'S' ? folders : "";
        if (f.kind == 'S' && waits) {   // an earlier copy that has not been used yet: both copies' mods
            all += read_text(wait / "list");
            const std::string was = read_text(wait / "files/manifest.json"), m = was.empty() ? "x" : merge_fx_manifest(was, read_text(tmp / "manifest.json"), folders);
            if (fs::is_regular_file(tmp / "manifest.json", ec) && !was.empty() && (m.empty() || !write_text(tmp / "manifest.json", m))) return "Not finished: the shader list could not be merged\nThe mods are copied, their lighting may be missing.";
        }
        fs::remove(wait / "list", ec);
        for (size_t k : need[i]) if (!move_over(tmp / fs::u8path(f.files[k].path), wait / "files" / fs::u8path(f.files[k].path))) return "Not finished: a file could not be written\n" + f.name + "/" + f.files[k].path;
        std::vector<fs::path> stale;   // of an earlier copy that has not been used yet
        for (auto it = fs::recursive_directory_iterator(wait / "files", ec); !ec && it != fs::recursive_directory_iterator(); it.increment(ec)) {
            std::error_code e2;
            if (f.kind != 'S' && it->is_regular_file(e2) && !keep.count(slashes(it->path().lexically_relative(wait / "files")))) stale.push_back(it->path());
        }
        for (const fs::path& p : stale) fs::remove(p, ec);
        if (f.kind != 'S') for (const std::string& k : keep) all += k + "\n";
        fs::create_directories(wait, ec);
        if (!write_text(wait / "list.new", all) || !move_over(wait / "list.new", wait / "list")) return "Not finished: a file could not be written\n" + f.name;
        changed++;
        // shortcut: textures the sent version of an installed pack no longer has stay, delete the pack first if that matters
    }
    l.put("DONE", 4, c);
    std::string r = changed ? "Copied " + mb(total) + ", restart the game\n" + std::to_string(changed) + " of " + std::to_string(list.size()) + " folders were new or changed. They are used from the next start."
                            : "Everything is up to date\n" + l.peer + " has nothing newer.";
    if (!skipped.empty()) r += "\nLeft alone, because a folder of that name here is not a mod: " + skipped + ".";
    return r;
}

int apply_pending(const std::string& mods_dir) {
    const fs::path mods = fs::u8path(mods_dir), all = mods / ".transfer_new";
    std::error_code ec;
    fs::remove_all(mods / ".transfer_tmp", ec);   // of a copy the game was closed in
    std::vector<fs::path> dirs;
    for (auto it = fs::directory_iterator(all, ec); !ec && it != fs::directory_iterator(); it.increment(ec)) dirs.push_back(it->path());
    int n = 0;
    bool left = false;
    for (const fs::path& p : dirs) {
        const std::string d = u8(p.filename());
        const Folder f{d.empty() ? ' ' : d[0], d.size() > 2 ? d.substr(2) : "", {}};
        std::string bad;
        if (std::strchr("FTS", f.kind) && folder_ok(f.name) && fs::is_regular_file(p / "list", ec)) {
            bad = apply_one(mods, p, f, read_text(p / "list"));
            std::fprintf(stderr, bad.empty() ? "[TRANSFER] %s is in place\n" : "[TRANSFER] %s: %s could not be replaced, the old version stays until the next start\n", f.name.c_str(), bad.c_str());
            n += bad.empty();
        }
        if (bad.empty()) fs::remove_all(p, ec); else left = true;
    }
    if (!left) fs::remove_all(all, ec);
    return n;
}

}  // namespace dissidia_transfer

// ---------------------------------------------------------------------------------------------------- Settings > Mods hook
#ifndef MODTRANSFER_HOST_TEST
std::string dissidia_mods_dir();   // hooks_io.cpp

namespace {

struct {
    std::mutex mu;
    std::atomic<bool> busy{false};
    unsigned revision = 0;
    std::string text;
    void set(const std::string& t) { std::lock_guard<std::mutex> lk(mu); text = t; ++revision; }
} g_prog;
dissidia_transfer::Control g_ctl;
std::atomic<bool> g_asks{false};
std::atomic<std::chrono::steady_clock::rep> g_asked{0};   // when the code came up
std::atomic<int64_t> g_asked_at{0};   // the text asks to compare the codes

std::string device_name() {
#ifdef __ANDROID__
    char m[PROP_VALUE_MAX] = "";
    __system_property_get("ro.product.model", m);
    return m[0] ? m : "Android";
#else
    psp_plat::net_init();
    char h[128] = "";
    gethostname(h, sizeof h - 1);
    return h[0] ? h : "PC";
#endif
}

// `job`: "receive", or "send:" and what to send. Again while it runs: confirms the code when it is shown, else stops.
bool press(const std::string& job) {
    bool expected = false;
    if (!g_prog.busy.compare_exchange_strong(expected, true)) {
        // a press in the first second was meant to stop the search: nobody has read the code yet
        const bool read = (std::chrono::steady_clock::now().time_since_epoch() - std::chrono::steady_clock::duration(g_asked.load())) > std::chrono::seconds(1);
        if (g_asks.exchange(false) && read) g_ctl.confirm = true; else g_ctl.stop = true;
        return true;
    }
    g_ctl.stop = false; g_ctl.confirm = false; g_asks = false;
    std::thread([job, mods = dissidia_mods_dir()] {
        std::string r;
        const auto say = [](const std::string& t) { g_prog.set(t); const bool asks = t.compare(0, 10, "Same code ") == 0; if (asks) g_asked = std::chrono::steady_clock::now().time_since_epoch().count(); g_asks = asks; };
        try { r = job == "receive" ? dissidia_transfer::receive(mods, device_name(), g_ctl, say) : dissidia_transfer::send(mods, job.substr(5), device_name(), g_ctl, say); }
        catch (const std::exception& e) { r = std::string("Not finished\n") + e.what(); }
        g_prog.set(r);
        std::fprintf(stderr, "[TRANSFER] %s\n", r.c_str());
        g_prog.busy.store(false);
    }).detach();
    return true;
}
void status(unsigned* revision, bool* busy, std::string* text) {
    std::lock_guard<std::mutex> lk(g_prog.mu);
    if (revision) *revision = g_prog.revision;
    if (busy) *busy = g_prog.busy.load();
    if (text) *text = g_prog.text;
}

std::string json_text(const std::string& js, const char* key) {   // a plain string value
    size_t k = js.find(std::string("\"") + key + "\"");
    if (k == std::string::npos || (k = js.find(':', k)) == std::string::npos || (k = js.find('"', k)) == std::string::npos) return "";
    const size_t e = js.find('"', k + 1);
    return e == std::string::npos ? "" : js.substr(k + 1, e - k - 1);
}

}  // namespace

void dissidia_transfer_apply_pending() { dissidia_transfer::apply_pending(dissidia_mods_dir()); }

// hooks_io.cpp: one row; left / right picks receiving, or what to send
void dissidia_transfer_register() {
    static std::deque<std::string> keep;   // the rows point into it
    const auto add = [](const std::string& job, const std::string& variant, const char* help) {
        keep.push_back(job);
        const char* j = keep.back().c_str();
        keep.push_back(variant);
        PspModInstaller in{"Share Mods", help, nullptr, j, press, nullptr, 3};
        in.group = "Share Mods";
        in.variant = keep.back().c_str();
        if (job == "receive") in.status = status;   // one for all
        psp_settings_add_mod_installer(in);
    };
    const char* const send_help = "Send mods to another device\nThe other device (PC, handheld or phone, on the same network) opens Settings > Mods > Share Mods and receives. Both show a code; "
                                  "confirm it on both when it is the same. The copy is encrypted, and files that are already the same are not sent again. Left / right picks what to send. "
                                  "Loose files in the mods folder belong to no mod and are not sent.";
    add("receive", "Receive", "Receive mods from another device\nThe other device (PC, handheld or phone, on the same network) opens Settings > Mods > Share Mods and picks what to send. Both show a code; "
                              "confirm it on both when it is the same. The copy is encrypted. A mod of the same name here is replaced, one that is off here stays off. Takes effect the next time the game starts.");
    add("send:", "Send all that are on", send_help);
    const fs::path mods = fs::u8path(dissidia_mods_dir());
    std::vector<std::pair<std::string, std::string>> one;   // shown, what
    std::error_code ec;
    for (auto it = fs::directory_iterator(mods, ec); !ec && it != fs::directory_iterator(); it.increment(ec)) {
        std::error_code e2;
        const std::string n = it->path().filename().u8string();
        if (n.empty() || n[0] == '.' || n[0] == '_' || !fs::is_directory(it->path() / "install", e2) || !fs::is_regular_file(it->path() / "mod.json", e2)) continue;
        std::ifstream f(it->path() / "mod.json", std::ios::binary);
        const std::string js((std::istreambuf_iterator<char>(f)), std::istreambuf_iterator<char>());
        std::string d = json_text(js, "display");
        if (d.empty()) d = json_text(js, "name");
        one.push_back({d.empty() ? n : d, n});
    }
    ec.clear();
    for (auto it = fs::directory_iterator(mods / "texpacks", ec); !ec && it != fs::directory_iterator(); it.increment(ec)) {
        std::error_code e2;
        const std::string n = it->path().filename().u8string();
        if (!n.empty() && n[0] != '.' && n[0] != '_' && it->is_directory(e2)) one.push_back({"textures " + n, "texpacks/" + n});
    }
    std::sort(one.begin(), one.end());
    for (const auto& o : one) add("send:" + o.second, "Send " + o.first, send_help);
    // PSPRECOMP_MODS_TRANSFER=receive / send: / send:<what> (tests, scripts): starts it with the game and confirms the code by itself
    if (const char* m = ENV_HOT("PSPRECOMP_MODS_TRANSFER"); m && (!std::strcmp(m, "receive") || !std::strncmp(m, "send:", 5))) {
        press(m);
        std::thread([] { while (g_prog.busy) { if (g_asks.exchange(false)) g_ctl.confirm = true; std::this_thread::sleep_for(std::chrono::milliseconds(100)); } }).detach();
    }
}
#endif
#endif
