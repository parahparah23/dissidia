// Unit + socket-level tests for the debug socket v2 protocol.
//
// Layer 1: psp_debug_handle_line() against a fake rdram buffer and fake
//          hooks — framing, ERR paths, W/R round-trip, I JSON shape.
// Layer 2: a real server on a test port with two CONCURRENT clients —
//          proves the multi-client accept loop (v1 served one at a time).
//
// Mirrors the test_vfpu harness conventions (counters + exit code).

#include "psp_runtime.h"
#include "psp_debug_socket.h"

#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <vector>

#include <arpa/inet.h>
#include <netinet/in.h>
#include <sys/socket.h>
#include <unistd.h>

// psp_debug_socket.cpp reaches into the GE, dispatcher, memory watch and display
// for its V/T/F/M/FF commands; the runtime provides these, the test links only the socket.
#include "psp_ge.h"
const GeState& ge_get_state() { static GeState g{}; return g; }
void ge_draw_dyn_trace(int) {}
void ge_draw_frame_trace(int) {}
void psp_fx_set_ssao(int) {}
void psp_fx_set_contact(int) {}
void psp_fx_set_ssr(int) {}
void psp_dump_func_counts(const char*) {}
void psp_mem_watch_set(uint32_t) {}
void ge_draw_set_fast(bool) {}
void ge_draw_set_fb_prefilter(bool) {}
void psp_input_local_inject(int, uint32_t, uint32_t, int) {}
void psp_input_test_vpad(int, uint32_t, int, int, int) {}
void psp_input_test_vpad_plug(int, bool) {}
static std::string g_test_key;   // what K last asked for
bool psp_input_test_key(const char* name, bool down) { g_test_key = std::string(down ? "+" : "-") + name; return std::strcmp(name, "Nokey") != 0; }
// debug camera (psp_debug_cam.cpp needs SDL): the DCAM commands only
void psp_debug_cam_set(bool) {}
void ge_draw_set_hide_hud(bool) {}
void psp_debug_cam_toggle() {}
void psp_debug_cam_toggle_freeze() {}
void psp_mark_request() {}
void psp_debug_cam_pose(double, double, double, double, double) {}
void psp_debug_cam_look(const double*, const double*, double) {}
// texture commands TS / TR (psp_ge_texture.cpp, psp_tex_pack.cpp)
void ge_texture_snapshot(int, const char*) {}
void psp_texpack_files_changed(const std::string&, const std::vector<uint64_t>&) {}
void ge_draw_set_stencil_mode(int) {}
void ge_draw_set_mesh_extra_mode(int) {}
void psp_grass_set_level(int) {}
void psp_trees_set_level(int) {}
void psp_crystals_set_level(int) {}
void psp_marks_set_level(int) {}
void psp_water_set_level(int) {}
void psp_air_set_level(int) {}
void ge_draw_dump_targets(const char*) {}
void ge_draw_record_frames(int, const char*) {}
static int64_t g_fast_forward_ms = -1;   // what FF last asked the display for
static int g_fast_forward_factor = -1;
void psp_display_fast_forward(int64_t ms, int factor) { g_fast_forward_ms = ms; g_fast_forward_factor = factor; }

static int failures = 0;
static int tests_run = 0;

#define ASSERT_TRUE(cond, msg) \
    do { \
        tests_run++; \
        if (!(cond)) { \
            std::fprintf(stderr, "FAIL: %s\n", msg); \
            failures++; \
        } \
    } while (0)

#define ASSERT_STR_EQ(actual, expected, msg) \
    do { \
        tests_run++; \
        if (std::string(actual) != std::string(expected)) { \
            std::fprintf(stderr, "FAIL: %s: got \"%s\", expected \"%s\"\n", \
                msg, std::string(actual).c_str(), \
                std::string(expected).c_str()); \
            failures++; \
        } \
    } while (0)

static constexpr size_t TEST_RDRAM_SIZE = 1 << 20;  // 1MB fake rdram
static constexpr int TEST_PORT = 38999;

// ===================================================================
// Fake hooks for I and S
// ===================================================================

static void fake_ge_stats(uint32_t* frames, int* prims, int* real_ns,
                          int* sprite, int* clears) {
    *frames = 42;
    *prims = 1234;
    *real_ns = 7;
    *sprite = 100;
    *clears = 50;
}

static void fake_miss_stats(uint32_t* unique_addrs, uint64_t* total) {
    *unique_addrs = 3;
    *total = 99;
}

static int fake_recent_funcs(uint32_t* out, int max) {
    if (max < 3) return 0;
    out[0] = 0x08123456;
    out[1] = 0x0885FE90;
    out[2] = 0x089ACCD0;
    return 3;
}

static int fake_thread_list(PspDebugThreadInfo* out, int max) {
    if (max < 2) return 0;
    out[0] = PspDebugThreadInfo{0, "user_main", "RUNNING", ""};
    // Hostile name: embedded quote + control char must be JSON-escaped.
    out[1] = PspDebugThreadInfo{1, "ev\"il\x01", "WAIT", "sema:259"};
    return 2;
}

static bool fake_capture_ok(const char* path, int timeout_ms) {
    (void)path; (void)timeout_ms;
    return true;
}

static bool fake_capture_fail(const char* path, int timeout_ms) {
    (void)path; (void)timeout_ms;
    return false;
}

// ===================================================================
// Layer 1: command handler unit tests
// ===================================================================

static void test_err_framing(uint8_t* rdram) {
    PspDebugReply r;

    r = psp_debug_handle_line("X 1 2", rdram, TEST_RDRAM_SIZE);
    ASSERT_STR_EQ(r.header, "ERR unknown-command\n", "unknown command");
    ASSERT_TRUE(r.payload.empty(), "ERR has no payload");

    r = psp_debug_handle_line("", rdram, TEST_RDRAM_SIZE);
    ASSERT_TRUE(r.header.rfind("ERR ", 0) == 0, "empty line gets ERR");

    r = psp_debug_handle_line("R", rdram, TEST_RDRAM_SIZE);
    ASSERT_TRUE(r.header.rfind("ERR ", 0) == 0, "bare R gets ERR");

    r = psp_debug_handle_line("R zz 4", rdram, TEST_RDRAM_SIZE);
    ASSERT_STR_EQ(r.header, "ERR bad-addr\n", "R with garbage addr");

    r = psp_debug_handle_line("R 1000", rdram, TEST_RDRAM_SIZE);
    ASSERT_STR_EQ(r.header, "ERR bad-size\n", "R missing size");

    r = psp_debug_handle_line("R 1000 0", rdram, TEST_RDRAM_SIZE);
    ASSERT_STR_EQ(r.header, "ERR size-out-of-range\n", "R size 0");

    r = psp_debug_handle_line("R 1000 999999", rdram, TEST_RDRAM_SIZE);
    ASSERT_STR_EQ(r.header, "ERR size-out-of-range\n", "R size too big");

    r = psp_debug_handle_line("W 1000 XYZ1", rdram, TEST_RDRAM_SIZE);
    ASSERT_STR_EQ(r.header, "ERR bad-bytes\n", "W non-hex bytes");

    r = psp_debug_handle_line("W 1000 ABC", rdram, TEST_RDRAM_SIZE);
    ASSERT_STR_EQ(r.header, "ERR bad-bytes\n", "W odd-length hex");

    r = psp_debug_handle_line("W FFFFC 0102030405060708",
                              rdram, TEST_RDRAM_SIZE);
    ASSERT_STR_EQ(r.header, "ERR out-of-range\n", "W past end of rdram");

    r = psp_debug_handle_line("B 4000", rdram, TEST_RDRAM_SIZE);
    ASSERT_STR_EQ(r.header, "ERR bad-duration\n", "B missing duration");

    r = psp_debug_handle_line("B zz 5", rdram, TEST_RDRAM_SIZE);
    ASSERT_STR_EQ(r.header, "ERR bad-mask\n", "B garbage mask");

    r = psp_debug_handle_line("S ", rdram, TEST_RDRAM_SIZE);
    ASSERT_STR_EQ(r.header, "ERR bad-path\n", "S empty path");
}

static void test_write_read_roundtrip(uint8_t* rdram) {
    PspDebugReply r;

    r = psp_debug_handle_line("W 1000 DEADBEEF", rdram, TEST_RDRAM_SIZE);
    ASSERT_STR_EQ(r.header, "OK 0\n", "W replies OK 0");
    ASSERT_TRUE(r.payload.empty(), "W has no payload");

    r = psp_debug_handle_line("R 1000 4", rdram, TEST_RDRAM_SIZE);
    ASSERT_STR_EQ(r.header, "OK 4\n", "R replies OK 4");
    ASSERT_TRUE(r.payload.size() == 4, "R payload is 4 bytes");
    const uint8_t expect[4] = {0xDE, 0xAD, 0xBE, 0xEF};
    ASSERT_TRUE(std::memcmp(r.payload.data(), expect, 4) == 0,
                "W then R round-trips the bytes");

    // Address masking: 0x08001000 & 0x07FFFFFF == 0x1000 -- same bytes.
    r = psp_debug_handle_line("R 08001000 4", rdram, TEST_RDRAM_SIZE);
    ASSERT_TRUE(r.payload.size() == 4
                && std::memcmp(r.payload.data(), expect, 4) == 0,
                "R masks the PSP address with 0x07FFFFFF");

    // Legacy RAW: same bytes, NO framing header.
    r = psp_debug_handle_line("RAW 1000 4", rdram, TEST_RDRAM_SIZE);
    ASSERT_TRUE(r.header.empty(), "RAW reply is unframed");
    ASSERT_TRUE(r.payload.size() == 4
                && std::memcmp(r.payload.data(), expect, 4) == 0,
                "RAW returns the legacy raw byte stream");

    // Reads past the end of rdram zero-fill (legacy semantics kept).
    r = psp_debug_handle_line("R FFFFC 8", rdram, TEST_RDRAM_SIZE);
    ASSERT_STR_EQ(r.header, "OK 8\n", "partially out-of-range R still OK");
    ASSERT_TRUE(r.payload.size() == 8 && r.payload[4] == 0
                && r.payload[7] == 0,
                "out-of-range R portion is zero-filled");
}

static void test_buttons(uint8_t* rdram) {
    PspDebugReply r = psp_debug_handle_line("B 4000 250",
                                            rdram, TEST_RDRAM_SIZE);
    ASSERT_STR_EQ(r.header, "OK 0\n", "B replies OK 0");
    // a slow machine: the game reads its pad only after the hold is over (PSPRECOMP_TEST_PRESS_OLD=1 loses the press)
    const int64_t t = g_injected_buttons_deadline_ms.load();   // the hold's end
    ASSERT_TRUE(psp_injected_buttons_read(t + 200) == 0x4000, "a press the game has not read yet is still there after its hold");
    ASSERT_TRUE(psp_injected_buttons_read(t + 449) == 0x4000, "it is held for its time from the first read");
    ASSERT_TRUE(psp_injected_buttons_read(t + 451) == 0, "then it is let go");
    psp_debug_handle_line("B 4000 250", rdram, TEST_RDRAM_SIZE);
    ASSERT_TRUE(psp_injected_buttons_read(g_injected_buttons_deadline_ms.load() + 1001) == 0, "a press nothing read for a second is dropped");
    // a menu walk's Down, Down, Cross sent during a stall: each arrives, with a frame without buttons between them (PSPRECOMP_TEST_PRESS_QUEUE_OLD=1: only the Cross)
    psp_debug_handle_line("B 40 50", rdram, TEST_RDRAM_SIZE);
    const int64_t q = g_injected_buttons_deadline_ms.load();
    psp_debug_handle_line("B 40 50", rdram, TEST_RDRAM_SIZE);
    psp_debug_handle_line("B 4000 50", rdram, TEST_RDRAM_SIZE);
    std::string seen; uint32_t was = 0;
    for (int64_t t2 = q + 150; t2 < q + 500; t2 += 16) { const uint32_t b = psp_injected_buttons_read(t2); if (b != was) seen += b == 0x40 ? 'D' : b == 0x4000 ? 'X' : '.'; was = b; }
    ASSERT_TRUE(seen == "D.D.X.", "presses sent while the game stood still all arrive, one after the other");
    psp_debug_handle_line("B 40 250", rdram, TEST_RDRAM_SIZE);
    const int64_t q2 = g_injected_buttons_deadline_ms.load() - 200;
    psp_injected_buttons_read(q2);
    psp_debug_handle_line("B 4000 50", rdram, TEST_RDRAM_SIZE);
    ASSERT_TRUE(psp_injected_buttons_read(q2 + 10) == 0x4000, "a press the game is already reading is replaced at once");
}

static void test_keys(uint8_t* rdram) {   // K <down|up> <key name>
    ASSERT_STR_EQ(psp_debug_handle_line("K down Return", rdram, TEST_RDRAM_SIZE).header, "OK 0\n", "K down is accepted");
    ASSERT_STR_EQ(g_test_key, "+Return", "K down presses the named key");
    ASSERT_STR_EQ(psp_debug_handle_line("K up Left Shift", rdram, TEST_RDRAM_SIZE).header, "OK 0\n", "K up is accepted");
    ASSERT_STR_EQ(g_test_key, "-Left Shift", "K up releases a key with a space in its name");
    ASSERT_STR_EQ(psp_debug_handle_line("K down Nokey", rdram, TEST_RDRAM_SIZE).header, "ERR bad-args\n", "K with an unknown key");
    ASSERT_STR_EQ(psp_debug_handle_line("K Return", rdram, TEST_RDRAM_SIZE).header, "ERR bad-args\n", "K without down or up");
}

static void test_fast_forward(uint8_t* rdram) {
    PspDebugReply r = psp_debug_handle_line("FF 5000", rdram, TEST_RDRAM_SIZE);
    ASSERT_STR_EQ(r.header, "OK 0\n", "FF replies OK 0");
    ASSERT_TRUE(g_fast_forward_ms == 5000 && g_fast_forward_factor == 0, "FF passes its duration, no cap");
    r = psp_debug_handle_line("FF 5000 4", rdram, TEST_RDRAM_SIZE);
    ASSERT_STR_EQ(r.header, "OK 0\n", "FF with a speed cap replies OK 0");
    ASSERT_TRUE(g_fast_forward_ms == 5000 && g_fast_forward_factor == 4, "FF passes its speed cap");
    psp_debug_handle_line("FF 999999", rdram, TEST_RDRAM_SIZE);
    ASSERT_TRUE(g_fast_forward_ms == 120000, "FF clamps to 120 s");
    psp_debug_handle_line("FF 0", rdram, TEST_RDRAM_SIZE);
    ASSERT_TRUE(g_fast_forward_ms == 0, "FF 0 stops it");
    r = psp_debug_handle_line("FF soon", rdram, TEST_RDRAM_SIZE);
    ASSERT_STR_EQ(r.header, "ERR bad-duration\n", "FF garbage duration");
    r = psp_debug_handle_line("FF 5000 fast", rdram, TEST_RDRAM_SIZE);
    ASSERT_STR_EQ(r.header, "ERR bad-factor\n", "FF garbage speed cap");
    r = psp_debug_handle_line("FF 5000 5000", rdram, TEST_RDRAM_SIZE);
    ASSERT_STR_EQ(r.header, "ERR bad-factor\n", "FF speed cap over 1000");
    r = psp_debug_handle_line("F /tmp/x", rdram, TEST_RDRAM_SIZE);   // F (function counts) is still F
    ASSERT_STR_EQ(r.header, "OK 0\n", "F still reaches the function-count dump");
}

static bool test_game_handler(const char* cmd, std::string* reply) {
    if (std::strcmp(cmd, "ping") == 0) { *reply = "pong"; return true; }
    *reply = "no such action"; return false;
}
static void test_game_events(uint8_t* rdram) {   // G <text> goes to the game's handler
    PspDebugReply r = psp_debug_handle_line("G ping", rdram, TEST_RDRAM_SIZE);
    ASSERT_STR_EQ(r.header, "ERR no-game-handler\n", "G without a handler");
    psp_debug_socket_set_game_handler(test_game_handler);
    r = psp_debug_handle_line("G ping", rdram, TEST_RDRAM_SIZE);
    ASSERT_STR_EQ(r.header, "OK 4\n", "G ping replies OK 4");
    ASSERT_TRUE(std::string(r.payload.begin(), r.payload.end()) == "pong", "G ping payload");
    r = psp_debug_handle_line("G  other", rdram, TEST_RDRAM_SIZE);
    ASSERT_STR_EQ(r.header, "ERR no_such_action\n", "G failure is an ERR, spaces folded");
    psp_debug_socket_set_game_handler(nullptr);
}

static void test_screenshot_hooks(uint8_t* rdram) {
    PspDebugReply r;

    PspDebugHooks none;
    psp_debug_socket_set_hooks(none);
    r = psp_debug_handle_line("S /tmp/x.tga", rdram, TEST_RDRAM_SIZE);
    ASSERT_STR_EQ(r.header, "ERR unsupported\n", "S without hook");

    PspDebugHooks ok_hooks;
    ok_hooks.capture_screenshot = fake_capture_ok;
    psp_debug_socket_set_hooks(ok_hooks);
    r = psp_debug_handle_line("S /tmp/x.tga", rdram, TEST_RDRAM_SIZE);
    ASSERT_STR_EQ(r.header, "OK 0\n", "S success path");

    PspDebugHooks fail_hooks;
    fail_hooks.capture_screenshot = fake_capture_fail;
    psp_debug_socket_set_hooks(fail_hooks);
    r = psp_debug_handle_line("S /tmp/x.tga", rdram, TEST_RDRAM_SIZE);
    ASSERT_STR_EQ(r.header, "ERR timeout\n", "S timeout path");
}

/// Light JSON sanity check (no jq in-process): balanced braces/brackets,
/// even quote count, expected substrings present.
static void test_info_json(uint8_t* rdram) {
    PspDebugHooks hooks;
    hooks.ge_stats = fake_ge_stats;
    hooks.lookup_miss_stats = fake_miss_stats;
    hooks.recent_funcs = fake_recent_funcs;
    hooks.thread_list = fake_thread_list;
    psp_debug_socket_set_hooks(hooks);

    PspDebugReply r = psp_debug_handle_line("I", rdram, TEST_RDRAM_SIZE);
    ASSERT_TRUE(r.header.rfind("OK ", 0) == 0, "I replies OK");
    size_t announced = std::strtoul(r.header.c_str() + 3, nullptr, 10);
    ASSERT_TRUE(announced == r.payload.size(),
                "I header length matches payload length");

    std::string j(r.payload.begin(), r.payload.end());
    ASSERT_TRUE(!j.empty() && j.front() == '{', "JSON starts with {");
    ASSERT_TRUE(j.size() >= 2 && j[j.size() - 2] == '}'
                && j.back() == '\n',
                "JSON is one }-terminated line");

    int braces = 0, brackets = 0, quotes = 0;
    bool in_str = false;
    for (size_t i = 0; i < j.size(); i++) {
        char c = j[i];
        if (c == '"' && (i == 0 || j[i - 1] != '\\')) {
            in_str = !in_str;
            quotes++;
        }
        if (in_str) continue;
        if (c == '{') braces++;
        if (c == '}') braces--;
        if (c == '[') brackets++;
        if (c == ']') brackets--;
    }
    ASSERT_TRUE(braces == 0, "JSON braces balanced");
    ASSERT_TRUE(brackets == 0, "JSON brackets balanced");
    ASSERT_TRUE(quotes % 2 == 0, "JSON quotes balanced");

    ASSERT_TRUE(j.find("\"uptime_sec\":") != std::string::npos,
                "JSON has uptime_sec");
    ASSERT_TRUE(j.find("\"frames\":42") != std::string::npos,
                "JSON carries ge.frames from hook");
    ASSERT_TRUE(j.find("\"prims\":1234") != std::string::npos,
                "JSON carries ge.prims from hook");
    ASSERT_TRUE(j.find("\"unique\":3") != std::string::npos,
                "JSON carries lookup_miss.unique from hook");
    ASSERT_TRUE(j.find("\"total\":99") != std::string::npos,
                "JSON carries lookup_miss.total from hook");
    ASSERT_TRUE(j.find("\"0x08123456\"") != std::string::npos,
                "JSON carries recent_funcs entries");
    ASSERT_TRUE(j.find("\"name\":\"user_main\"") != std::string::npos,
                "JSON carries thread name");
    ASSERT_TRUE(j.find("\"wait\":\"sema:259\"") != std::string::npos,
                "JSON carries wait reason");
    ASSERT_TRUE(j.find("ev\\\"il\\u0001") != std::string::npos,
                "hostile thread name is JSON-escaped");

    // Null hooks degrade to zeros/empty arrays, still valid framing.
    PspDebugHooks none;
    psp_debug_socket_set_hooks(none);
    r = psp_debug_handle_line("I", rdram, TEST_RDRAM_SIZE);
    std::string j2(r.payload.begin(), r.payload.end());
    ASSERT_TRUE(r.header.rfind("OK ", 0) == 0
                && j2.find("\"recent_funcs\":[]") != std::string::npos
                && j2.find("\"threads\":[]") != std::string::npos,
                "I degrades gracefully with no hooks");
}

// ===================================================================
// Layer 2: real server, two concurrent clients
// ===================================================================

static int connect_client() {
    int fd = ::socket(AF_INET, SOCK_STREAM, 0);
    if (fd < 0) return -1;
    struct sockaddr_in addr{};
    addr.sin_family = AF_INET;
    addr.sin_port = htons(TEST_PORT);
    addr.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    for (int attempt = 0; attempt < 50; attempt++) {
        if (::connect(fd, reinterpret_cast<sockaddr*>(&addr),
                      sizeof(addr)) == 0) {
            return fd;
        }
        ::usleep(20000);
    }
    ::close(fd);
    return -1;
}

static bool send_str(int fd, const char* s) {
    size_t len = std::strlen(s);
    return ::send(fd, s, len, 0) == static_cast<ssize_t>(len);
}

static std::string recv_line(int fd) {
    std::string line;
    char ch;
    while (::recv(fd, &ch, 1, 0) == 1) {
        line += ch;
        if (ch == '\n') break;
    }
    return line;
}

static std::vector<uint8_t> recv_exact(int fd, size_t n) {
    std::vector<uint8_t> buf(n);
    size_t got = 0;
    while (got < n) {
        ssize_t r = ::recv(fd, buf.data() + got, n - got, 0);
        if (r <= 0) break;
        got += static_cast<size_t>(r);
    }
    buf.resize(got);
    return buf;
}

static void test_concurrent_clients(uint8_t* rdram) {
    psp_debug_socket_set_hooks(PspDebugHooks{});
    psp_debug_socket_start(rdram, TEST_RDRAM_SIZE, TEST_PORT);

    int a = connect_client();
    int b = connect_client();
    ASSERT_TRUE(a >= 0 && b >= 0, "two clients connect");
    if (a < 0 || b < 0) {
        psp_debug_socket_stop();
        return;
    }

    // Client B works while A stays connected and idle -- the v1 server
    // (one client at a time) would leave B unanswered here.
    ASSERT_TRUE(send_str(b, "W 3000 0102\n"), "B sends W");
    ASSERT_STR_EQ(recv_line(b), "OK 0\n", "client B write while A idle");

    // Now interleave both clients.
    ASSERT_TRUE(send_str(a, "R 3000 2\n"), "A sends R");
    std::string ha = recv_line(a);
    ASSERT_STR_EQ(ha, "OK 2\n", "client A read header");
    std::vector<uint8_t> pa = recv_exact(a, 2);
    ASSERT_TRUE(pa.size() == 2 && pa[0] == 0x01 && pa[1] == 0x02,
                "client A sees client B's write");

    ASSERT_TRUE(send_str(b, "I\n"), "B sends I");
    std::string hb = recv_line(b);
    ASSERT_TRUE(hb.rfind("OK ", 0) == 0, "client B info header");
    size_t blen = std::strtoul(hb.c_str() + 3, nullptr, 10);
    std::vector<uint8_t> pb = recv_exact(b, blen);
    ASSERT_TRUE(pb.size() == blen && !pb.empty() && pb[0] == '{',
                "client B info payload");

    // Oversized line gets ERR, connection stays usable.
    std::string longline(5000, 'A');
    longline += '\n';
    ASSERT_TRUE(send_str(a, longline.c_str()), "A sends oversized line");
    ASSERT_STR_EQ(recv_line(a), "ERR line-too-long\n",
                  "oversized line gets ERR");
    ASSERT_TRUE(send_str(a, "R 3000 2\n"), "A sends R after ERR");
    ASSERT_STR_EQ(recv_line(a), "OK 2\n",
                  "connection survives an oversized line");
    recv_exact(a, 2);

    // A web page can make the browser talk to a port of this computer: its request is not a command, and no line after it is.
    int w = connect_client();
    ASSERT_TRUE(w >= 0, "a third client connects");
    ASSERT_TRUE(send_str(w, "POST / HTTP/1.1\r\nHost: 127.0.0.1\r\n\r\nW 3000 7777\n"), "a browser's request");
    ASSERT_STR_EQ(recv_line(w), "", "a browser's request: closed without an answer");
    ::close(w);
    ASSERT_TRUE(send_str(a, "R 3000 2\n"), "A reads again");
    ASSERT_STR_EQ(recv_line(a), "OK 2\n", "client A still served");
    pa = recv_exact(a, 2);
    ASSERT_TRUE(pa.size() == 2 && pa[0] == 0x01 && pa[1] == 0x02, "the command inside the request was not run");

    ::close(a);
    ::close(b);
    psp_debug_socket_stop();
    tests_run++;  // reaching here without hanging is the assertion
}

// ===================================================================
// main
// ===================================================================

int main() {
    std::printf("Running debug socket v2 tests...\n\n");

    std::vector<uint8_t> rdram(TEST_RDRAM_SIZE, 0);

    test_err_framing(rdram.data());
    test_write_read_roundtrip(rdram.data());
    test_buttons(rdram.data());
    test_keys(rdram.data());
    test_fast_forward(rdram.data());
    test_game_events(rdram.data());
    test_screenshot_hooks(rdram.data());
    test_info_json(rdram.data());
    test_concurrent_clients(rdram.data());

    std::printf("\n%d tests run, %d failures\n", tests_run, failures);

    if (failures == 0) {
        std::printf("ALL TESTS PASSED\n");
        return 0;
    }
    std::printf("SOME TESTS FAILED\n");
    return 1;
}
