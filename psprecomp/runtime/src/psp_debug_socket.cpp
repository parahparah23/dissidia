#include "psp_memory.h"
#include "psp_env_hot.h"
#include "psp_debug_cam.h"
#include "psp_mark.h"
#include "psp_debug_socket.h"
#include "psp_runtime.h"
#include "psp_ge.h"
#include "psp_ge_draw.h"
#include "psp_tex_pack.h"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstdio>
#include <cctype>
#include <condition_variable>
#include <cstdlib>
#include <cstring>
#include <deque>
#include <filesystem>
#include <fstream>
#include <mutex>
#include <thread>
#include <vector>

#include "psp_platform.h"
#include <zlib.h>

static constexpr uint32_t PSP_DBG_ADDR_MASK = 0x07FFFFFFU;
static constexpr size_t   MAX_READ_BYTES    = 65536;
static constexpr size_t   MAX_LINE          = 4096;
static constexpr int      SCREENSHOT_WAIT_MS = 10000;
static constexpr int      MAX_RING_ENTRIES  = 64;
static constexpr int      MAX_THREAD_ENTRIES = 64;

static std::atomic<bool>  g_debug_running{false};
static std::thread        g_debug_thread;
static int                g_server_fd = -1;

// Per-client threads + fds, so psp_debug_socket_stop can unblock and join
// every client handler (recv() returns once its fd is shut down).
static std::mutex               g_clients_mutex;
static std::vector<int>         g_client_fds;
static std::condition_variable  g_clients_gone;     // a client handler took its fd off g_client_fds
static std::vector<std::thread> g_client_threads;

// Static rdram pointer and size set by psp_debug_socket_start.
static uint8_t* g_rdram      = nullptr;
static size_t   g_rdram_size = 0;

// Providers for the I and S commands (see psp_debug_socket.h).
static PspDebugHooks g_hooks;
static bool g_bind_lan = false;   // see psp_debug_socket_set_bind_default

// Process start reference for uptime. Set by psp_debug_socket_start; falls
// back to first-use so the unit-testable handler works standalone.
static std::chrono::steady_clock::time_point g_start_time{};
static bool g_start_time_set = false;

// Injected button overlay (declared extern in psp_runtime.h).
// Set by the B command below; consumed by the sceCtrl HLE.
std::atomic<uint32_t> g_injected_buttons{0};
std::atomic<int64_t>  g_injected_buttons_deadline_ms{0};
// Presses no read has seen yet, in order. A press sent while the one before it is still unread waits for its turn: a menu walk sends
// Down, Down, Cross 40 ms apart, and a 160 ms stall (GPU busy) took all but the last. PSPRECOMP_TEST_PRESS_QUEUE_OLD=1: it replaces it.
struct InjectedPress { uint32_t mask; int64_t hold, sent_end; };
static std::mutex g_injected_mu;
static std::deque<InjectedPress> g_injected_unread;
uint32_t psp_injected_buttons_read(int64_t now_ms) {
    std::lock_guard<std::mutex> lk(g_injected_mu);
    static int64_t read_end = 0;   // the end of the last press a read has seen
    static bool queued = false;    // the next press waited behind that one: a frame without buttons comes between them
    while (!g_injected_unread.empty() && (!queued || now_ms >= read_end + 34)) {
        const InjectedPress n = g_injected_unread.front(); g_injected_unread.pop_front();
        const bool stale = now_ms >= n.sent_end + 1000 && !queued;   // (a screen that reads no pad, the press is not for what comes after it)
        if (stale) continue;
        queued = !g_injected_unread.empty();
        read_end = now_ms + n.hold;
        g_injected_buttons.store(n.mask, std::memory_order_relaxed);
        g_injected_buttons_deadline_ms.store(read_end, std::memory_order_relaxed);
        break;
    }
    return now_ms < g_injected_buttons_deadline_ms.load(std::memory_order_relaxed) ? g_injected_buttons.load(std::memory_order_relaxed) : 0;
}
// Injected analogue stick overlay (packed lx | ly<<8) + expiry.
std::atomic<uint32_t> g_injected_analog{0x8080};
std::atomic<int64_t>  g_injected_analog_deadline_ms{0};
std::atomic<uint32_t> g_injected_ranalog{0x8080};
std::atomic<int64_t>  g_injected_ranalog_deadline_ms{0};

static std::atomic<PspDebugGameHandler> g_game_handler{nullptr};
void psp_debug_socket_set_game_handler(PspDebugGameHandler fn) { g_game_handler.store(fn); }
void psp_debug_socket_set_hooks(const PspDebugHooks& hooks) {
    g_hooks = hooks;
}

static double debug_uptime_sec() {
    if (!g_start_time_set) {
        g_start_time = std::chrono::steady_clock::now();
        g_start_time_set = true;
    }
    return std::chrono::duration<double>(
        std::chrono::steady_clock::now() - g_start_time).count();
}

// ---------------------------------------------------------------------------
// Reply helpers
// ---------------------------------------------------------------------------

static PspDebugReply make_err(const char* reason) {
    PspDebugReply r;
    r.header = std::string("ERR ") + reason + "\n";
    return r;
}

static PspDebugReply make_ok(std::vector<uint8_t> payload) {
    PspDebugReply r;
    char hdr[32];
    std::snprintf(hdr, sizeof(hdr), "OK %zu\n", payload.size());
    r.header = hdr;
    r.payload = std::move(payload);
    return r;
}

static PspDebugReply make_ok_empty() {
    return make_ok({});
}

// ---------------------------------------------------------------------------
// Parsing helpers
// ---------------------------------------------------------------------------

/// strtoul wrapper that fails on empty/garbage input (strtoul itself
/// returns 0 for both, which silently masked malformed commands in v1).
static bool parse_ulong(const char* s, int base, unsigned long* out,
                        const char** end_out) {
    if (!s || *s == '\0') return false;
    char* end = nullptr;
    unsigned long v = std::strtoul(s, &end, base);
    if (end == s) return false;
    *out = v;
    if (end_out) *end_out = end;
    return true;
}

static const char* skip_spaces(const char* s) {
    while (*s == ' ') s++;
    return s;
}

static int hex_nibble(char c) {
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'a' && c <= 'f') return c - 'a' + 10;
    if (c >= 'A' && c <= 'F') return c - 'A' + 10;
    return -1;
}

// ---------------------------------------------------------------------------
// Memory read (shared by R and RAW): mask, clamp, zero-fill out-of-range
// ---------------------------------------------------------------------------

static std::vector<uint8_t> read_psp_memory(uint8_t* rdram, size_t rdram_size,
                                            uint32_t addr, size_t size) {
    std::vector<uint8_t> buf(size, 0);
    uint32_t masked = addr & PSP_DBG_ADDR_MASK;
    if (static_cast<size_t>(masked) < rdram_size) {
        size_t valid = rdram_size - static_cast<size_t>(masked);
        if (valid > size) valid = size;
        std::memcpy(buf.data(), rdram + masked, valid);
    }
    return buf;
}

// ---------------------------------------------------------------------------
// I command: one JSON line, designed to be jq-friendly
// ---------------------------------------------------------------------------

/// Escape a (possibly garbage) C string for JSON. Thread names come from
/// game memory; never trust them to be printable.
static void json_append_escaped(std::string& out, const char* s) {
    for (; *s; s++) {
        unsigned char c = static_cast<unsigned char>(*s);
        if (c == '"' || c == '\\') {
            out += '\\';
            out += static_cast<char>(c);
        } else if (c < 0x20 || c >= 0x7F) {
            char buf[8];
            std::snprintf(buf, sizeof(buf), "\\u%04x", c);
            out += buf;
        } else {
            out += static_cast<char>(c);
        }
    }
}

static std::string build_info_json() {
    char buf[128];
    std::string j = "{";

    std::snprintf(buf, sizeof(buf), "\"uptime_sec\":%.1f,", debug_uptime_sec());
    j += buf;

    uint32_t frames = 0;
    int prims = 0, real_ns = 0, sprite = 0, clears = 0;
    if (g_hooks.ge_stats) {
        g_hooks.ge_stats(&frames, &prims, &real_ns, &sprite, &clears);
    }
    std::snprintf(buf, sizeof(buf),
        "\"ge\":{\"frames\":%u,\"prims\":%d,\"real_nonsprite\":%d,"
        "\"sprite_nonclear\":%d,\"clears\":%d},",
        frames, prims, real_ns, sprite, clears);
    j += buf;

    uint32_t miss_unique = 0;
    uint64_t miss_total = 0;
    if (g_hooks.lookup_miss_stats) {
        g_hooks.lookup_miss_stats(&miss_unique, &miss_total);
    }
    std::snprintf(buf, sizeof(buf),
        "\"lookup_miss\":{\"unique\":%u,\"total\":%llu},",
        miss_unique, static_cast<unsigned long long>(miss_total));
    j += buf;

    j += "\"recent_funcs\":[";
    if (g_hooks.recent_funcs) {
        uint32_t ring[MAX_RING_ENTRIES];
        int n = g_hooks.recent_funcs(ring, MAX_RING_ENTRIES);
        for (int i = 0; i < n; i++) {
            std::snprintf(buf, sizeof(buf), "%s\"0x%08X\"",
                          i ? "," : "", ring[i]);
            j += buf;
        }
    }
    j += "],";

    j += "\"threads\":[";
    if (g_hooks.thread_list) {
        PspDebugThreadInfo threads[MAX_THREAD_ENTRIES];
        int n = g_hooks.thread_list(threads, MAX_THREAD_ENTRIES);
        for (int i = 0; i < n; i++) {
            std::snprintf(buf, sizeof(buf), "%s{\"id\":%d,\"name\":\"",
                          i ? "," : "", threads[i].id);
            j += buf;
            json_append_escaped(j, threads[i].name);
            j += "\",\"status\":\"";
            json_append_escaped(j, threads[i].status);
            j += "\",\"wait\":\"";
            json_append_escaped(j, threads[i].wait_reason);
            j += "\"}";
        }
    }
    j += "]}\n";
    return j;
}

// ---------------------------------------------------------------------------
// Command dispatch (testable, no socket I/O)
// ---------------------------------------------------------------------------

/// R / RAW argument parsing + read. `framed` selects v2 framing vs the
/// legacy unframed v1 byte stream.
static PspDebugReply handle_read(const char* args, uint8_t* rdram,
                                 size_t rdram_size, bool framed) {
    unsigned long addr = 0, size = 0;
    const char* end = nullptr;
    if (!parse_ulong(skip_spaces(args), 16, &addr, &end)) {
        return make_err("bad-addr");
    }
    if (*end != ' ' || !parse_ulong(skip_spaces(end), 10, &size, nullptr)) {
        return make_err("bad-size");
    }
    if (size == 0 || size > MAX_READ_BYTES) {
        return make_err("size-out-of-range");
    }
    std::vector<uint8_t> data = read_psp_memory(
        rdram, rdram_size, static_cast<uint32_t>(addr), size);
    if (framed) {
        return make_ok(std::move(data));
    }
    PspDebugReply r;
    r.payload = std::move(data);  // empty header == legacy raw stream
    return r;
}

static PspDebugReply handle_write(const char* args, uint8_t* rdram,
                                  size_t rdram_size) {
    unsigned long addr = 0;
    const char* end = nullptr;
    if (!parse_ulong(skip_spaces(args), 16, &addr, &end)) {
        return make_err("bad-addr");
    }
    if (*end != ' ') return make_err("bad-bytes");
    const char* hex = skip_spaces(end);
    size_t hex_len = std::strlen(hex);
    if (hex_len == 0 || (hex_len % 2) != 0) {
        return make_err("bad-bytes");
    }
    size_t nbytes = hex_len / 2;
    std::vector<uint8_t> bytes(nbytes);
    for (size_t i = 0; i < nbytes; i++) {
        int hi = hex_nibble(hex[i * 2]);
        int lo = hex_nibble(hex[i * 2 + 1]);
        if (hi < 0 || lo < 0) return make_err("bad-bytes");
        bytes[i] = static_cast<uint8_t>((hi << 4) | lo);
    }
    uint32_t masked = static_cast<uint32_t>(addr) & PSP_DBG_ADDR_MASK;
    // Unlike R (which zero-fills), a partial write would silently corrupt
    // intent -- refuse anything not fully in range.
    if (static_cast<size_t>(masked) + nbytes > rdram_size) {
        return make_err("out-of-range");
    }
    std::memcpy(rdram + masked, bytes.data(), nbytes);
    { uint8_t* m = psp_wmap_get(); for (uint32_t l = masked >> 6; nbytes && l <= ((masked + nbytes - 1) >> 6); l++) psp_wmap_mark_line(m, l); }
    return make_ok_empty();
}

static PspDebugReply handle_buttons(const char* args) {
    unsigned long mask = 0, hold_ms = 0;
    const char* end = nullptr;
    if (!parse_ulong(skip_spaces(args), 16, &mask, &end)) {
        return make_err("bad-mask");
    }
    if (*end != ' ' || !parse_ulong(skip_spaces(end), 10, &hold_ms, nullptr)) {
        return make_err("bad-duration");
    }
    // Clamp: bounds how long an injected press can stick
    // and keeps the deadline math overflow-free.
    if (hold_ms > 60000) {
        hold_ms = 60000;
    }
    if (hold_ms > 0) {
        auto now_ms = std::chrono::duration_cast<std::chrono::milliseconds>(
            std::chrono::steady_clock::now().time_since_epoch()).count();
        static const bool old = std::getenv("PSPRECOMP_TEST_PRESS_OLD") != nullptr, queue_old = std::getenv("PSPRECOMP_TEST_PRESS_QUEUE_OLD") != nullptr;
        std::lock_guard<std::mutex> lk(g_injected_mu);
        if (old || queue_old) g_injected_unread.clear();
        if (g_injected_unread.empty()) {
            g_injected_buttons.store(static_cast<uint32_t>(mask), std::memory_order_relaxed);
            g_injected_buttons_deadline_ms.store(now_ms + static_cast<int64_t>(hold_ms), std::memory_order_relaxed);
        }
        if (!old) g_injected_unread.push_back({static_cast<uint32_t>(mask), static_cast<int64_t>(hold_ms), now_ms + static_cast<int64_t>(hold_ms)});
    }
    return make_ok_empty();
}

// A <x> <y> <ms>: hold left analogue stick (A2: right stick) at (x,y) (decimal 0-255, 128 = centre).
static PspDebugReply handle_analog(const char* args, bool right = false) {
    unsigned long x = 0, y = 0, ms = 0;
    const char* end = nullptr;
    if (!parse_ulong(skip_spaces(args), 10, &x, &end) || x > 255) return make_err("bad-x");
    if (*end != ' ' || !parse_ulong(skip_spaces(end), 10, &y, &end) || y > 255) return make_err("bad-y");
    if (*end != ' ' || !parse_ulong(skip_spaces(end), 10, &ms, nullptr)) return make_err("bad-duration");
    if (ms > 60000) ms = 60000;
    auto now_ms = std::chrono::duration_cast<std::chrono::milliseconds>(
        std::chrono::steady_clock::now().time_since_epoch()).count();
    (right ? g_injected_ranalog : g_injected_analog).store(static_cast<uint32_t>(x | (y << 8)), std::memory_order_relaxed);
    (right ? g_injected_ranalog_deadline_ms : g_injected_analog_deadline_ms).store(now_ms + static_cast<int64_t>(ms), std::memory_order_relaxed);
    return make_ok_empty();
}

// P <player 2..4> <mask hex> <x> <y> <ms>: hold a local player's (split screen) buttons and left stick.
void psp_input_local_inject(int p, uint32_t buttons, uint32_t analog, int ms);
static PspDebugReply handle_local_pad(const char* args) {
    int p = 0, ms = 0; unsigned mask = 0, x = 128, y = 128;
    if (std::sscanf(args, "%d %x %u %u %d", &p, &mask, &x, &y, &ms) != 5 || p < 2 || p > 4 || x > 255 || y > 255) return make_err("bad-args");
    psp_input_local_inject(p - 1, mask, x | (y << 8), std::clamp(ms, 0, 60000));
    return make_ok_empty();
}

// J <1..4> <mask hex, bit = SDL_CONTROLLER_BUTTON_*> <x> <y> <ms>: a virtual test controller (PSPRECOMP_TEST_VPADS), sticks -32768..32767.
// J <1..4> off | on: unplugs it / plugs it in again.
void psp_input_test_vpad(int i, uint32_t btn, int lx, int ly, int ms);
void psp_input_test_vpad_plug(int i, bool in);
static PspDebugReply handle_test_vpad(const char* args) {
    int p = 0, x = 0, y = 0, ms = 0; unsigned mask = 0; char w[8] = "";
    if (std::sscanf(args, "%d %7s", &p, w) == 2 && p >= 1 && p <= 4 && (!std::strcmp(w, "on") || !std::strcmp(w, "off"))) { psp_input_test_vpad_plug(p - 1, !std::strcmp(w, "on")); return make_ok_empty(); }
    if (std::sscanf(args, "%d %x %d %d %d", &p, &mask, &x, &y, &ms) != 5 || p < 1 || p > 4) return make_err("bad-args");
    psp_input_test_vpad(p - 1, mask, std::clamp(x, -32768, 32767), std::clamp(y, -32768, 32767), std::clamp(ms, 0, 60000));
    return make_ok_empty();
}

static PspDebugReply handle_screenshot(const char* args) {
    const char* path = skip_spaces(args);
    if (*path == '\0') return make_err("bad-path");
    if (!g_hooks.capture_screenshot) return make_err("unsupported");
    // Blocks this client's thread only (one thread per client), so other
    // clients stay responsive while the render thread services the capture.
    if (!g_hooks.capture_screenshot(path, SCREENSHOT_WAIT_MS)) {
        return make_err("timeout");
    }
    return make_ok_empty();
}


// ---------------------------------------------------------------------------
// Log pull commands (LOGLS / LOGGET / LOGGZ): read-only access to the game's own log files, so a phone / handheld /
// laptop needs neither adb nor ssh to hand over last_run.log. All file IO runs on the calling client's thread (never the
// game or render thread); one request moves at most LOG_MAX_CHUNK bytes, so a 200 MB log is pulled in slices.
//   LOGLS                          -> JSON {"dir":..,"files":[{"name","size","mtime"}..]}
//   LOGGET <name> <offset> <len>   -> OK <n>\n + raw bytes [offset, offset+n) (n < len at the end of the file; 0 past it)
//   LOGGZ  <name> <offset> <len>   -> OK <gzlen> <rawlen>\n + gzip member of those rawlen bytes (members concatenate to a valid gzip)
// <name> is a bare file name or <dir>/<name> with <dir> one of crash, crashes, logs (no .., no absolute paths, no
// backslashes); only log-like files are served (never saves, settings, cloud.ini / cloud/, tokens, keys).
// PSPRECOMP_DEBUG_LOGS=0 switches the three commands off.
// ---------------------------------------------------------------------------

static constexpr size_t LOG_MAX_CHUNK = 4u << 20;
static std::string g_log_dir;   // the game's own folder, fixed when the socket starts (the cwd: the launchers run the game in its work folder)

static std::string lower_s(std::string s) { for (char& c : s) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c))); return s; }

static bool log_name_ok(const std::string& leaf) {
    const std::string l = lower_s(leaf);
    if (l.empty() || l[0] == '.') return false;
    for (const char* bad : {"cloud", "token", "secret", "password", "passwd", "key", "auth", "cred", "save", "settings", ".ini", ".json"})
        if (l.find(bad) != std::string::npos) return false;
    auto ends = [&](const char* e) { const size_t n = std::strlen(e); return l.size() > n && l.compare(l.size() - n, n, e) == 0; };
    if (ends(".log") || ends(".log.gz") || ends(".txt") || ends(".dmp") || ends(".trace")) return true;
    for (const char* pre : {"crash", "hs_err", "tombstone", "sigsegv", "hang", "netdump", "last_run", "prev_run"})
        if (l.rfind(pre, 0) == 0) return true;
    return false;
}

/// Resolve a client-supplied name to a path under g_log_dir; false = refused.
static bool log_resolve(const std::string& name, std::string* rel_out) {
    if (name.empty() || name.size() > 200 || name[0] == '/' || name[0] == '\\' || name.find("..") != std::string::npos
        || name.find('\\') != std::string::npos || name.find(':') != std::string::npos) return false;
    std::string leaf = name;
    const size_t sl = name.find('/');
    if (sl != std::string::npos) {
        const std::string d = name.substr(0, sl);
        leaf = name.substr(sl + 1);
        if ((d != "crash" && d != "crashes" && d != "logs") || leaf.find('/') != std::string::npos) return false;
    }
    if (!log_name_ok(leaf)) return false;
    *rel_out = name;
    return true;
}

static bool log_enabled() {
    static const bool on = [] { const char* e = ENV_HOT("PSPRECOMP_DEBUG_LOGS"); return !(e && e[0] == '0'); }();
    return on;
}

static std::string log_dir() {
    if (!g_log_dir.empty()) return g_log_dir;
    std::error_code ec;
    return std::filesystem::current_path(ec).u8string();
}

static PspDebugReply handle_log_ls() {
    namespace fs = std::filesystem;
    const std::string base = log_dir();
    std::string j = "{\"dir\":\"";
    for (char c : base) { if (c == '"' || c == '\\') j += '\\'; j += c; }
    j += "\",\"files\":[";
    bool first = true;
    std::error_code ec;
    for (const char* sub : {"", "crash", "crashes", "logs"}) {
        const fs::path d = fs::u8path(base) / sub;
        for (fs::directory_iterator it(d, ec); !ec && it != fs::directory_iterator(); it.increment(ec)) {
            std::error_code e2;
            if (!it->is_regular_file(e2)) continue;
            const std::string leaf = it->path().filename().u8string();
            if (!log_name_ok(leaf) || leaf.find('"') != std::string::npos) continue;
            const auto sz = it->file_size(e2);
            if (e2) continue;
            long long mt = 0;
            const auto ft = it->last_write_time(e2);
            if (!e2) mt = static_cast<long long>(std::chrono::duration_cast<std::chrono::seconds>(
                (ft - fs::file_time_type::clock::now()) + std::chrono::system_clock::now().time_since_epoch()).count());
            char b[64];
            std::snprintf(b, sizeof b, "\",\"size\":%llu,\"mtime\":%lld}", static_cast<unsigned long long>(sz), mt);
            if (!first) j += ',';
            first = false;
            j += "{\"name\":\"";
            if (*sub) { j += sub; j += '/'; }
            j += leaf;
            j += b;
        }
        ec.clear();
    }
    j += "]}\n";
    return make_ok(std::vector<uint8_t>(j.begin(), j.end()));
}

static PspDebugReply handle_log_get(const char* args, bool gz) {
    char name[256];
    unsigned long long off = 0, len = 0;
    if (std::sscanf(args, "%255s %llu %llu", name, &off, &len) != 3) return make_err("bad-args");
    std::string rel;
    if (!log_resolve(name, &rel)) return make_err("bad-path");
    if (len > LOG_MAX_CHUNK) len = LOG_MAX_CHUNK;
    std::ifstream f(std::filesystem::u8path(log_dir()) / std::filesystem::u8path(rel), std::ios::binary);
    if (!f) return make_err("not-found");
    f.seekg(0, std::ios::end);
    const unsigned long long size = static_cast<unsigned long long>(f.tellg());
    std::vector<uint8_t> raw;
    if (off < size && len > 0) {
        raw.resize(static_cast<size_t>(std::min<unsigned long long>(len, size - off)));
        f.seekg(static_cast<std::streamoff>(off));
        f.read(reinterpret_cast<char*>(raw.data()), static_cast<std::streamsize>(raw.size()));
        raw.resize(static_cast<size_t>(f.gcount()));   // a file that shrank / is being rewritten: what is there
    }
    if (!gz) return make_ok(std::move(raw));
    std::vector<uint8_t> out(compressBound(static_cast<uLong>(raw.size())) + 32);
    z_stream zs{};
    if (deflateInit2(&zs, 1, Z_DEFLATED, 15 + 16, 8, Z_DEFAULT_STRATEGY) != Z_OK) return make_err("zlib");
    zs.next_in = raw.data(); zs.avail_in = static_cast<uInt>(raw.size());
    zs.next_out = out.data(); zs.avail_out = static_cast<uInt>(out.size());
    const int rc = deflate(&zs, Z_FINISH);
    const size_t gzlen = zs.total_out;
    deflateEnd(&zs);
    if (rc != Z_STREAM_END) return make_err("zlib");
    out.resize(gzlen);
    PspDebugReply r;
    char hdr[48];
    std::snprintf(hdr, sizeof hdr, "OK %zu %zu\n", gzlen, raw.size());
    r.header = hdr;
    r.payload = std::move(out);
    return r;
}

// Peers that are not the local machine (a LAN bind) get only I and the log commands unless PSPRECOMP_DEBUG_LAN_FULL=1.
static thread_local bool g_peer_remote = false;
static bool lan_full() { static const bool v = [] { const char* e = ENV_HOT("PSPRECOMP_DEBUG_LAN_FULL"); return e && e[0] == '1'; }(); return v; }

PspDebugReply psp_debug_handle_line(const char* line,
                                    uint8_t* rdram,
                                    size_t rdram_size) {
    if (!line || line[0] == '\0') return make_err("empty");

    if (std::strncmp(line, "LOG", 3) == 0) {
        if (!log_enabled()) return make_err("logs-disabled");
        if (std::strcmp(line, "LOGLS") == 0 || std::strncmp(line, "LOGLS ", 6) == 0) return handle_log_ls();
        if (std::strncmp(line, "LOGGET ", 7) == 0) return handle_log_get(line + 7, false);
        if (std::strncmp(line, "LOGGZ ", 6) == 0) return handle_log_get(line + 6, true);
    }
    if (g_peer_remote && !lan_full() && !(line[0] == 'I' && (line[1] == '\0' || line[1] == ' '))) return make_err("remote-denied");

    if (line[0] == 'V' && (line[1] == '\0' || (line[1] == ' ' && *skip_spaces(line + 2) == '\0'))) {
        // V (no path): the GE view matrix (12 floats) as of now; sampling a few times
        // finds the 3D scene's (the HUD sets identity). Camera-hunt aid.
        const GeState& g = ge_get_state();
        std::string t;
        char b[40];
        for (int i = 0; i < 12; i++) { std::snprintf(b, sizeof b, "%.6g ", g.view_matrix[i]); t += b; }
        t += "\n";
        return make_ok(std::vector<uint8_t>(t.begin(), t.end()));
    }
    if (line[0] == 'I' && (line[1] == '\0' || line[1] == ' ')) {
        std::string json = build_info_json();
        return make_ok(std::vector<uint8_t>(json.begin(), json.end()));
    }
    if (line[0] == 'G' && line[1] == ' ') {   // a game event action
        const PspDebugGameHandler fn = g_game_handler.load();
        if (!fn) return make_err("no-game-handler");
        std::string reply;
        if (!fn(skip_spaces(line + 2), &reply)) { for (char& ch : reply) if (ch == '\n' || ch == ' ') ch = '_'; return make_err(reply.empty() ? "failed" : reply.c_str()); }
        return make_ok(std::vector<uint8_t>(reply.begin(), reply.end()));
    }
    if (std::strncmp(line, "RAW ", 4) == 0) {
        return handle_read(line + 4, rdram, rdram_size, /*framed=*/false);
    }
    if (line[0] == 'R' && line[1] == ' ') {
        return handle_read(line + 2, rdram, rdram_size, /*framed=*/true);
    }
    if (line[0] == 'W' && line[1] == ' ') {
        return handle_write(line + 2, rdram, rdram_size);
    }
    if (line[0] == 'B' && line[1] == ' ') {
        return handle_buttons(line + 2);
    }
    if (line[0] == 'A' && line[1] == '2' && line[2] == ' ') {
        return handle_analog(line + 3, true);
    }
    if (line[0] == 'P' && line[1] == ' ') {
        return handle_local_pad(line + 2);
    }
    if (line[0] == 'J' && line[1] == ' ') {
        return handle_test_vpad(line + 2);
    }
    if (line[0] == 'K' && line[1] == ' ') {   // K <down|up> <SDL key name>: a key of the keyboard
        extern bool psp_input_test_key(const char* name, bool down);
        const bool down = !std::strncmp(line + 2, "down ", 5);
        return (down || !std::strncmp(line + 2, "up ", 3)) && psp_input_test_key(line + (down ? 7 : 5), down) ? make_ok_empty() : make_err("bad-args");
    }
    if (line[0] == 'A' && line[1] == ' ') {
        return handle_analog(line + 2);
    }
    if (line[0] == 'T' && line[1] == 'S' && line[2] == ' ') {
        // TS <frames> <dir>: list the textures bound in the next frames, the originals of those not replaced into dir
        extern void ge_texture_snapshot(int frames, const char* dir);
        char* end = nullptr;
        const long n = std::strtol(line + 3, &end, 10);
        const char* dir = skip_spaces(end);
        if (n <= 0 || *dir == '\0') return make_err("bad-args");
        ge_texture_snapshot(static_cast<int>(std::min<long>(n, 600)), dir);
        return make_ok_empty();
    }
    if (line[0] == 'T' && line[1] == 'R' && line[2] == ' ') {
        // TR <dir> <id>...: these pack files were added/replaced on disk while the game runs (same path as the texture updater)
        const char* p = skip_spaces(line + 3);
        const char* e = p; while (*e && *e != ' ') ++e;
        std::string dir(p, e);
        std::vector<uint64_t> ids;
        for (p = skip_spaces(e); *p; p = skip_spaces(e)) {
            ids.push_back(std::strtoull(p, const_cast<char**>(&e), 16));
            if (e == p) return make_err("bad-id");
        }
        if (dir.empty() || ids.empty()) return make_err("bad-args");
        psp_texpack_files_changed(dir, ids);
        return make_ok_empty();
    }
    if (line[0] == 'T' && line[1] == ' ') {
        // T <n>: log a compact line for each of the next n GE PRIMs (draw diff aid)
        extern void ge_draw_dyn_trace(int n);
        ge_draw_dyn_trace(std::atoi(line + 2));
        return make_ok_empty();
    }
    if (std::strncmp(line, "GRASS ", 6) == 0) {
        // GRASS <0..3>: the level of the grass, as the settings row (A/B aid; not saved)
        extern void psp_grass_set_level(int level);
        psp_grass_set_level(std::atoi(line + 6));
        return make_ok_empty();
    }
    if (std::strncmp(line, "TREES ", 6) == 0) {   // the same for the leaves of trees
        extern void psp_trees_set_level(int level);
        psp_trees_set_level(std::atoi(line + 6));
        return make_ok_empty();
    }
    if (std::strncmp(line, "CRYSTALS ", 9) == 0) {   // the same for the crystals one sees into
        extern void psp_crystals_set_level(int level);
        psp_crystals_set_level(std::atoi(line + 9));
        return make_ok_empty();
    }
    if (std::strncmp(line, "MARKS ", 6) == 0) {
        // MARKS <0..3>: the same for the broken floors that stay
        extern void psp_marks_set_level(int level);
        psp_marks_set_level(std::atoi(line + 6));
        return make_ok_empty();
    }
    if (std::strncmp(line, "WATER ", 6) == 0) {
        // WATER <0..3>: the same for the rings and splashes on water
        extern void psp_water_set_level(int level);
        psp_water_set_level(std::atoi(line + 6));
        return make_ok_empty();
    }
    if (std::strncmp(line, "AIR ", 4) == 0) {
        // AIR <0..3>: the same for what is in the air
        extern void psp_air_set_level(int level);
        psp_air_set_level(std::atoi(line + 4));
        return make_ok_empty();
    }
    if (line[0] == 'M' && line[1] == 'X' && line[2] == ' ') {
        // MX <0|1|2>: the extra shapes of the stages (gear teeth, corners): off, on, painted green (A/B aid)
        extern void ge_draw_set_mesh_extra_mode(int m);
        ge_draw_set_mesh_extra_mode(std::atoi(line + 3));
        return make_ok_empty();
    }
    if (line[0] == 'S' && line[1] == 'T' && line[2] == ' ') {
        // ST <bits>: stencil emulation mode (bit0 test/ops, bit1 stencil-to-alpha); 0 = off
        extern void ge_draw_set_stencil_mode(int m);
        ge_draw_set_stencil_mode(std::atoi(line + 3));
        return make_ok_empty();
    }
    if (line[0] == 'D' && line[1] == ' ') {
        // D <dir>: dump every live GE render target (colour + alpha) at the next present
        extern void ge_draw_dump_targets(const char* dir);
        ge_draw_dump_targets(skip_spaces(line + 2));
        return make_ok_empty();
    }
    if (line[0] == 'F' && line[1] == 'X' && line[2] == ' ') {
        // FX <ssao> <contact shadows> <ssr>: each 0..3, screen-space effects at run time (A/B aid)
        extern void psp_fx_set_ssao(int), psp_fx_set_contact(int), psp_fx_set_ssr(int);
        int a = 0, c = 0, r = 0;
        std::sscanf(line + 3, "%d %d %d", &a, &c, &r);
        psp_fx_set_ssao(a); psp_fx_set_contact(c); psp_fx_set_ssr(r);
        return make_ok_empty();
    }
    if (line[0] == 'F' && line[1] == 'T' && (line[2] == ' ' || line[2] == 0)) {
        // FT [n]: trace every draw of the next n frames ([FTRACE] lines in the log)
        extern void ge_draw_frame_trace(int n);
        ge_draw_frame_trace(line[2] ? std::max(1, std::atoi(line + 3)) : 1);
        return make_ok_empty();
    }
    if (line[0] == 'P' && line[1] == ' ') {
        // P <0|1>: feedback prefilter (soft glow at render scale > 1) off/on at run time (A/B aid)
        extern void ge_draw_set_fb_prefilter(bool on);
        ge_draw_set_fb_prefilter(std::atoi(line + 2) != 0);
        return make_ok_empty();
    }
    if (line[0] == 'G' && line[1] == ' ') {
        // G <0|1>: switch the batched fast GE path off/on at run time (A/B aid)
        extern void ge_draw_set_fast(bool on);
        ge_draw_set_fast(std::atoi(line + 2) != 0);
        return make_ok_empty();
    }
    if (line[0] == 'F' && line[1] == 'F' && line[2] == ' ') {
        // FF <ms> [x]: fast-forward for up to ms (clamped to 120 s; 0 stops it). The game's clock jumps from vblank to
        // vblank instead of waiting, so it runs as fast as frames render (x > 1: at most x times real time).
        extern void psp_display_fast_forward(int64_t ms, int factor);
        unsigned long ms = 0, x = 0;
        const char* end = nullptr;
        if (!parse_ulong(skip_spaces(line + 3), 10, &ms, &end)) return make_err("bad-duration");
        if (*skip_spaces(end) != '\0' && (!parse_ulong(skip_spaces(end), 10, &x, nullptr) || x > 1000)) {
            return make_err("bad-factor");
        }
        psp_display_fast_forward(static_cast<int64_t>(ms > 120000 ? 120000 : ms), static_cast<int>(x));
        return make_ok_empty();
    }
    if (line[0] == 'F' && line[1] == ' ') {
        // F <path>: dump per-function entry counts (needs PSPRECOMP_PC_TRACE=1)
        extern void psp_dump_func_counts(const char* path);
        psp_dump_func_counts(line + 2);
        return make_ok_empty();
    }
    if (line[0] == 'M' && line[1] == ' ') {
        // M <hex addr>: arm MEM_WATCH on a guest word (logs [MEM_WATCH] with the function ring on change)
        extern void psp_mem_watch_set(uint32_t addr);
        psp_mem_watch_set(static_cast<uint32_t>(std::strtoul(line + 2, nullptr, 16)));
        return make_ok_empty();
    }
    if (std::strcmp(line, "MARK") == 0) { psp_mark_request(); return make_ok_empty(); }   // the F2 key
    if (std::strncmp(line, "DCAM", 4) == 0) {
        // DCAM: debug camera on / off; DCAM 0|1; DCAM RUN (game runs / stops); DCAM POSE <yaw deg> <pitch deg> <x> <y> <z> (in the game camera's eye space); DCAM LOOK <eye xyz> <target xyz> [zoom] (world space); DCAM HUD 0|1 (0 = Debug > Hide HUD on)
        const char* a = skip_spaces(line + 4);
        if (*a == '\0') psp_debug_cam_toggle();
        else if (*a == '0' || *a == '1') psp_debug_cam_set(*a == '1');
        else if (std::strncmp(a, "RUN", 3) == 0) psp_debug_cam_toggle_freeze();
        else if (std::strncmp(a, "HUD ", 4) == 0) ge_draw_set_hide_hud(a[4] == '0');
        else if (std::strncmp(a, "POSE", 4) == 0) {
            double v[5] = {0, 0, 0, 0, 0};
            if (std::sscanf(a + 4, "%lf %lf %lf %lf %lf", &v[0], &v[1], &v[2], &v[3], &v[4]) != 5) return make_err("bad-args");
            psp_debug_cam_pose(v[0], v[1], v[2], v[3], v[4]);
        } else if (std::strncmp(a, "LOOK", 4) == 0) {   // DCAM LOOK <eye x y z> <target x y z> [zoom]: world space (the debug camera must be on)
            double e[3], t[3], zoom = 1.0;
            if (std::sscanf(a + 4, "%lf %lf %lf %lf %lf %lf %lf", &e[0], &e[1], &e[2], &t[0], &t[1], &t[2], &zoom) < 6) return make_err("bad-args");
            psp_debug_cam_look(e, t, zoom);
        } else return make_err("bad-args");
        return make_ok_empty();
    }
    if (line[0] == 'S' && line[1] == ' ') {
        return handle_screenshot(line + 2);
    }
    if (std::strncmp(line, "REC ", 4) == 0) {
        // REC <n> <dir>: write each of the next n presented frames as <dir>/fNNNNN_<ms>.tga (test aid)
        extern void ge_draw_record_frames(int n, const char* dir);
        char* end = nullptr;
        const long n = std::strtol(line + 4, &end, 10);
        const char* dir = skip_spaces(end);
        if (n < 0 || *dir == '\0') return make_err("bad-args");
        ge_draw_record_frames(static_cast<int>(std::min<long>(n, 20000)), dir);
        return make_ok_empty();
    }
    if (line[0] == 'V' && line[1] == ' ') {
        const char* path = skip_spaces(line + 2);
        if (*path == '\0') return make_err("bad-path");
        if (!g_hooks.capture_window) return make_err("unsupported");
        if (!g_hooks.capture_window(path, SCREENSHOT_WAIT_MS)) return make_err("timeout");
        return make_ok_empty();
    }
    return make_err("unknown-command");
}

// ---------------------------------------------------------------------------
// Socket plumbing
// ---------------------------------------------------------------------------

static bool send_all(int fd, const void* data, size_t len) {
    const uint8_t* p = static_cast<const uint8_t*>(data);
    size_t sent = 0;
    while (sent < len) {
        ssize_t w = ::send(fd, reinterpret_cast<const char*>(p + sent), static_cast<int>(len - sent), 0);
        if (w <= 0) return false;
        sent += static_cast<size_t>(w);
    }
    return true;
}

bool psp_debug_is_web_request(const char* line) { return std::strstr(line, " HTTP/") != nullptr; }

/// Handle one connected client: read lines, dispatch commands, send the
/// framed reply. Returns when the client disconnects or the server stops.
static void handle_client(int client_fd, bool remote) {
    g_peer_remote = remote;
    std::vector<char> line(MAX_LINE);
    size_t pos = 0;
    bool overflow = false;
    bool last_was_cr = false;
    bool first_line = true;

    while (g_debug_running.load(std::memory_order_relaxed)) {
        // Read one byte at a time until '\n' (commands are tiny; the
        // bottleneck is the human/agent on the other end, not syscalls)
        char ch;
        ssize_t n = ::recv(client_fd, &ch, 1, 0);
        if (n <= 0) {
            break;
        }
        if (ch != '\n' && ch != '\r') {
            if (pos < MAX_LINE - 1) {
                line[pos++] = ch;
            } else {
                overflow = true;
            }
            last_was_cr = false;
            continue;
        }
        // Swallow only the LF of a CRLF pair; a genuine empty line falls
        // through to the handler and gets "ERR empty" (never silence).
        const bool crlf_lf = (ch == '\n' && last_was_cr);
        last_was_cr = (ch == '\r');
        if (pos == 0 && !overflow && crlf_lf) continue;
        line[pos] = '\0';
        pos = 0;
        if (first_line && psp_debug_is_web_request(line.data())) break;
        first_line = false;

        PspDebugReply reply;
        if (overflow) {
            overflow = false;
            reply.header = "ERR line-too-long\n";
        } else {
            reply = psp_debug_handle_line(line.data(), g_rdram, g_rdram_size);
        }

        if (!reply.header.empty()
            && !send_all(client_fd, reply.header.data(),
                         reply.header.size())) {
            break;
        }
        if (!reply.payload.empty()
            && !send_all(client_fd, reply.payload.data(),
                         reply.payload.size())) {
            break;
        }
    }
    {
        std::lock_guard<std::mutex> lock(g_clients_mutex);
        for (auto it = g_client_fds.begin(); it != g_client_fds.end(); ++it) {
            if (*it == client_fd) { g_client_fds.erase(it); break; }
        }
        g_clients_gone.notify_all();
    }
    psp_plat::close_socket(client_fd);
}

/// Main loop for the background accept thread.
static void server_loop(int port) {
    psp_plat::net_init();
    int fd = (int)::socket(AF_INET, SOCK_STREAM, 0);
    if (fd < 0) {
        std::fprintf(stderr,
            "[DEBUG] Failed to create debug socket\n");
        return;
    }
    g_server_fd = fd;

    int opt = 1;
#ifdef _WIN32   // SO_REUSEADDR there lets a second program take the same port
    ::setsockopt(fd, SOL_SOCKET, SO_EXCLUSIVEADDRUSE, PSP_SOCKOPT_CAST(&opt), sizeof(opt));
#else
    ::setsockopt(fd, SOL_SOCKET, SO_REUSEADDR, PSP_SOCKOPT_CAST(&opt), sizeof(opt));
#endif

    struct sockaddr_in addr{};
    addr.sin_family      = AF_INET;
    addr.sin_port        = htons(static_cast<uint16_t>(port));
    // Dev builds listen on every interface (so pull_log.py can reach a phone / handheld over Wi-Fi; peers other than
    // this machine may only use I and the LOG commands); a tagged release listens on loopback only.
    // PSPRECOMP_DEBUG_BIND=loopback|lan overrides.
    const bool lan = g_bind_lan;
    addr.sin_addr.s_addr = htonl(lan ? INADDR_ANY : INADDR_LOOPBACK);

    if (::bind(fd, reinterpret_cast<sockaddr*>(&addr), sizeof(addr)) < 0) {
        std::fprintf(stderr,
            "[DEBUG] Failed to bind debug socket on port %d\n", port);
        psp_plat::close_socket(fd);
        g_server_fd = -1;
        return;
    }

    if (::listen(fd, 4) < 0) {
        std::fprintf(stderr, "[DEBUG] Failed to listen on debug socket\n");
        psp_plat::close_socket(fd);
        g_server_fd = -1;
        return;
    }

    std::fprintf(stderr,
        "[DEBUG] Debug socket listening on port %d (%s)\n", port, lan ? "all interfaces: LAN peers get I + LOG commands" : "loopback");

    while (g_debug_running.load(std::memory_order_relaxed)) {
        // Use select() with 1-second timeout so we can check g_debug_running
        fd_set rfds;
        FD_ZERO(&rfds);
        FD_SET(fd, &rfds);
        struct timeval tv{1, 0};

        int ready = ::select(fd + 1, &rfds, nullptr, nullptr, &tv);
        if (ready <= 0) continue;

        struct sockaddr_in client_addr{};
        socklen_t client_len = sizeof(client_addr);
        int client_fd = (int)::accept(
            fd, reinterpret_cast<sockaddr*>(&client_addr), &client_len);
        if (client_fd < 0) continue;

        // One thread per client -- concurrent sessions are independent.
        std::lock_guard<std::mutex> lock(g_clients_mutex);
        g_client_fds.push_back(client_fd);
        const bool remote = client_addr.sin_addr.s_addr != htonl(INADDR_LOOPBACK);
        // Detached: kept for a join at the end, every finished client held its 8 MB stack (~20 KB touched) until the
        // game closed; a tool that connects per command (the test harness, 2-4 a second) grew the process by GBs of
        // address space.
        static const bool keep_old = ENV_HOT("PSPRECOMP_DEBUG_THREADS_OLD") != nullptr;
        std::thread t(handle_client, client_fd, remote);
        if (keep_old) g_client_threads.push_back(std::move(t)); else t.detach();
    }

    psp_plat::close_socket(fd);
    g_server_fd = -1;
}

void psp_debug_socket_set_bind_default(bool lan) { g_bind_lan = lan; }

void psp_debug_socket_start(uint8_t* rdram, size_t rdram_size, int port) {
    if (const char* b = ENV_HOT("PSPRECOMP_DEBUG_BIND")) { if (!std::strcmp(b, "lan")) g_bind_lan = true; else if (!std::strcmp(b, "loopback")) g_bind_lan = false; }
    { std::error_code ec; g_log_dir = std::filesystem::current_path(ec).u8string(); }
    g_rdram      = rdram;
    g_rdram_size = rdram_size;
    g_start_time = std::chrono::steady_clock::now();
    g_start_time_set = true;
    if (port <= 0) return;   // no port wanted (main.cpp)
    g_debug_running.store(true, std::memory_order_relaxed);
    g_debug_thread = std::thread(server_loop, port);
}

void psp_debug_socket_stop() {
    if (!g_debug_running.load(std::memory_order_relaxed)) return;
    g_debug_running.store(false, std::memory_order_relaxed);
    // Wake the accept() select() by shutting down the server socket
    if (g_server_fd >= 0) {
        ::shutdown(g_server_fd, psp_plat::kShutBoth);
    }
    if (g_debug_thread.joinable()) {
        g_debug_thread.join();
    }
    // Unblock every client handler stuck in recv(), then wait for them.
    {
        std::unique_lock<std::mutex> lock(g_clients_mutex);
        for (int fd : g_client_fds) {
            ::shutdown(fd, psp_plat::kShutBoth);
        }
        g_clients_gone.wait_for(lock, std::chrono::milliseconds(SCREENSHOT_WAIT_MS + 2000),   // (longer than the longest command)
                                 [] { return g_client_fds.empty(); });
    }
    for (auto& t : g_client_threads) {
        if (t.joinable()) t.join();
    }
    g_client_threads.clear();
}
