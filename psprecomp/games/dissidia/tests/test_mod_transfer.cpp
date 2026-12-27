// Host test for runtime/mod_transfer.cpp: both sides in one process, over this machine's own network. tests/run_mod_transfer_test.sh runs it.
#include "../runtime/mod_transfer.h"
#include "psp_tex_pack.h"

#include <arpa/inet.h>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <netinet/in.h>
#include <sys/socket.h>
#include <thread>
#include <unistd.h>

namespace fs = std::filesystem;
std::string psp_io_ms0_host_path() { return "/nonexistent/ms0"; }   // the real one lives in the IO layer
using namespace dissidia_transfer;
static int g_fail = 0;
static void check(const char* what, bool ok) { std::printf("%s  %s\n", ok ? "ok  " : "FAIL", what); g_fail += !ok; }
static void put(const fs::path& p, const std::string& s) { fs::create_directories(p.parent_path()); std::ofstream(p, std::ios::binary) << s; }
static std::string text(const fs::path& p) { std::ifstream f(p, std::ios::binary); return std::string((std::istreambuf_iterator<char>(f)), std::istreambuf_iterator<char>()); }
static std::string draw(const char* n, int v) { return std::string("{\"name\": \"") + n + "\", \"u\": {\"a\": [" + std::to_string(v) + ", \"]}\"]}}"; }

struct Run { std::string sent, got, there_code, here_code; };
struct Opt { std::string what; bool here_ok = true, there_ok = true, stop_copying = false, restart = true; };
static std::string code_of(const std::string& s) { return s.compare(0, 10, "Same code ") ? "" : s.substr(s.find("? ") + 2, 7); }
static Run transfer(const fs::path& here, const fs::path& there, const Opt& o = {}) {
    Run r;
    Control a, b;
    std::thread t([&] { r.got = receive(there.string(), "Test Phone", b, [&](const std::string& s) {
        if (const std::string k = code_of(s); !k.empty()) { r.there_code = k; if (o.there_ok) b.confirm = true; else b.stop = true; }
        if (o.stop_copying && s.compare(0, 7, "Copying") == 0) b.stop = true;
    }); });
    r.sent = send(here.string(), o.what, "Test PC", a, [&](const std::string& s) {
        if (const std::string k = code_of(s); !k.empty()) { r.here_code = k; if (o.here_ok) a.confirm = true; else a.stop = true; }
    });
    t.join();
    if (o.restart) apply_pending(there.string());   // the next start of the game there
    return r;
}

// hears the next announcement of `role` and returns its TCP port
static int hear(const std::string& role) {
    const int u = socket(AF_INET, SOCK_DGRAM, 0);
    int one = 1, port = 0;
    setsockopt(u, SOL_SOCKET, SO_REUSEADDR, &one, sizeof one);
    sockaddr_in a{};
    a.sin_family = AF_INET; a.sin_port = htons(1900);
    (void)!bind(u, reinterpret_cast<sockaddr*>(&a), sizeof a);
    ip_mreq m{};
    inet_pton(AF_INET, "239.255.255.250", &m.imr_multiaddr);
    setsockopt(u, IPPROTO_IP, IP_ADD_MEMBERSHIP, &m, sizeof m);
    while (!port) {
        char buf[1500];
        const ssize_t n = recv(u, buf, sizeof buf - 1, 0);
        if (n <= 0) continue;
        buf[n] = 0;
        const char* p = std::strstr(buf, "X-PORT: ");
        if (p && std::strstr(buf, ("X-ROLE: " + role + "\r").c_str()) && std::strstr(buf, "psprecomp-mods")) port = std::atoi(p + 8);
    }
    close(u);
    return port;
}
static bool all(int fd, char* p, size_t n, bool out) {
    while (n) { const ssize_t r = out ? ::send(fd, p, n, MSG_NOSIGNAL) : ::recv(fd, p, n, 0); if (r <= 0) return false; p += r; n -= size_t(r); }
    return true;
}
static int dial(int port) {
    const int s = socket(AF_INET, SOCK_STREAM, 0);
    sockaddr_in a{};
    a.sin_family = AF_INET; a.sin_port = htons(uint16_t(port)); inet_pton(AF_INET, "127.0.0.1", &a.sin_addr);
    (void)!connect(s, reinterpret_cast<sockaddr*>(&a), sizeof a);
    return s;
}

int main(int, char** argv) {
    std::setvbuf(stdout, nullptr, _IOLBF, 0);
    const fs::path pc = fs::path(argv[1]) / "pc", phone = fs::path(argv[1]) / "phone";
    const std::string big(3 * 1024 * 1024 + 5, 'B'), js = "{\"name\": \"x\", \"enabled\": true}";
    put(pc / "bartz-nt/mod.json", js); put(pc / "bartz-nt/install/obj/p_fiv100_1p.gmo", big); put(pc / "bartz-nt/install/obj/empty.lod", "");
    put(pc / "cloud-nt/mod.json", js); put(pc / "cloud-nt/install/textures/a.png", "cloud"); put(pc / "cloud-nt/install/run.sh", "no");
    put(pc / "off-mod/mod.json", "{\"enabled\": false}"); put(pc / "off-mod/install/obj/x.gmo", "x");
    put(pc / "patch/mod.json", "{\"kind\": \"xdelta\"}"); put(pc / "patch/install/a.bin", "x"); put(pc / "patch/code.json", "mips");
    put(pc / "texpacks/hd/.source.json", "{}"); put(pc / "texpacks/hd/0123.png", "png"); put(pc / "obj/loose.gmo", "loose");
    fs::create_directories(fs::path(argv[1]) / "empty");
    put(pc / "fx_shaders/manifest.json", "{\"version\": 1, \"draws\": [" + draw("lit/bartz-nt/0", 2) + "," + draw("lit/off-mod/0", 2) + "," + draw("glow", 2) + "]}");
    put(pc / "fx_shaders/lit/character.frag", "void main(){}"); put(pc / "fx_shaders/lit/bartz-nt/m.png", "mat"); put(pc / "fx_shaders/lit/off-mod/m.png", "mat");
    put(phone / "bartz-nt/mod.json", "{\"name\": \"x\", \"enabled\": false}"); put(phone / "bartz-nt/install/obj/old.gmo", "old");
    put(phone / "mine/mod.json", js); put(phone / "mine/install/obj/m.gmo", "mine");
    put(phone / "fx_shaders/manifest.json", "{\"version\": 1, \"textures\": {\"t\": [1]}, \"draws\": [" + draw("lit/bartz-nt/0", 1) + "," + draw("lit/mine/0", 1) + "]}");

    Run r = transfer(pc, phone);
    std::printf("here: %s\nthere: %s\n", r.sent.c_str(), r.got.c_str());
    check("both sides show the same code", r.here_code.size() == 7 && r.here_code == r.there_code);
    check("a changed mod is updated, its old file gone", text(phone / "bartz-nt/install/obj/p_fiv100_1p.gmo") == big && fs::exists(phone / "bartz-nt/install/obj/empty.lod") && !fs::exists(phone / "bartz-nt/install/obj/old.gmo"));
    check("a mod that is off there stays off", text(phone / "bartz-nt/mod.json").find("false") != std::string::npos);
    check("a new mod arrives, an ISO patch with all its files", text(phone / "cloud-nt/install/textures/a.png") == "cloud" && text(phone / "cloud-nt/mod.json") == js && text(phone / "patch/code.json") == "mips");
    check("programs, mods that are off, texture packs and loose files are not sent", !fs::exists(phone / "cloud-nt/install/run.sh") && !fs::exists(phone / "off-mod") && !fs::exists(phone / "texpacks") && !fs::exists(phone / "obj") && !fs::exists(phone / "fx_shaders/lit/off-mod"));
    check("the other mods there are untouched", text(phone / "mine/install/obj/m.gmo") == "mine");
    const std::string m = text(phone / "fx_shaders/manifest.json");
    check("the shader list is merged by mod", m.find(draw("lit/bartz-nt/0", 2)) != std::string::npos && m.find(draw("lit/bartz-nt/0", 1)) == std::string::npos && m.find(draw("lit/mine/0", 1)) != std::string::npos &&
          m.find("off-mod") == std::string::npos && m.find("glow") == std::string::npos && m.find("\"t\": [1]") != std::string::npos && text(phone / "fx_shaders/lit/bartz-nt/m.png") == "mat");
    check("nothing temporary is left", !fs::exists(phone / ".transfer_tmp"));
    const std::string first_code = r.here_code;

    fs::remove(phone / "cloud-nt/install/textures/a.png");
    r = transfer(pc, phone);
    check("a missing file alone is fetched again", text(phone / "cloud-nt/install/textures/a.png") == "cloud" && r.got.compare(0, 11, "Copied 1 MB") == 0);
    check("every pairing has its own code", r.here_code != first_code);
    r = transfer(pc, phone, {"off-mod"});
    check("one mod alone, also one that is off", text(phone / "off-mod/install/obj/x.gmo") == "x");
    r = transfer(pc, phone, {"texpacks/hd"});
    check("a texture pack", text(phone / "texpacks/hd/0123.png") == "png" && fs::exists(phone / "texpacks/hd/.source.json"));
    r = transfer(phone, fs::path(argv[1]) / "empty", {"mine"});
    check("the other way round, into an empty folder", text(fs::path(argv[1]) / "empty/mine/install/obj/m.gmo") == "mine" && text(fs::path(argv[1]) / "empty/fx_shaders/manifest.json").find("lit/mine/0") == std::string::npos);
    r = transfer(pc, phone, {"../pc"});
    check("nothing outside the mods folder can be picked", r.sent.compare(0, 15, "Nothing to send") == 0);

    {   // a phone makes ASTC of a mod's replacement pictures
        const fs::path a = fs::path(argv[1]) / "a2", b = fs::path(argv[1]) / "b2", tex = "nt/install/textures";
        const auto png = [](const fs::path& p, uint8_t v) {
            fs::create_directories(p.parent_path());
            std::vector<uint8_t> px(64 * 48 * 4, v);
            psp_png_encode_rgba(p.string().c_str(), px.data(), 64, 48);
        };
        const auto source = [](const fs::path& p) { const std::string s = text(p); return psp_astc_source(reinterpret_cast<const uint8_t*>(s.data()), s.size()); };
        setenv("PSPRECOMP_TRANSFER_ASTC", "1", 1);
        put(a / "nt/mod.json", js); png(a / tex / "0123456789abcdef.png", 200); png(a / tex / "0123456789abcde0.png", 90); png(a / tex / "icon.png", 9);
        put(a / tex / "0123456789abcde1.png", "not a picture"); png(a / tex / "0123456789abcde2.png", 5); put(a / tex / "0123456789abcde2.astc", "its own");
        png(b / tex / "0123456789abcdef.png", 200); put(b / "nt/mod.json", js);   // here since before phones did this
        r = transfer(a, b);
        check("a phone gets ASTC in place of the PNG", source(b / tex / "0123456789abcdef.astc") && source(b / tex / "0123456789abcde0.astc") && !fs::exists(b / tex / "0123456789abcdef.png") && !fs::exists(b / tex / "0123456789abcde0.png"));
        check("other files stay as they are", fs::exists(b / tex / "icon.png") && text(b / tex / "0123456789abcde1.png") == "not a picture" && fs::exists(b / tex / "0123456789abcde2.png") && text(b / tex / "0123456789abcde2.astc") == "its own");
        fs::remove(a / tex / "0123456789abcde1.png");
        transfer(a, b);
        r = transfer(a, b);
        check("nothing is sent twice", r.got.compare(0, 24, "Everything is up to date") == 0);
        const uint64_t was = source(b / tex / "0123456789abcdef.astc");
        png(a / tex / "0123456789abcdef.png", 30); fs::remove(a / tex / "0123456789abcde0.png");
        r = transfer(a, b);
        check("a changed picture is made again, a deleted one goes", source(b / tex / "0123456789abcdef.astc") != was && !fs::exists(b / tex / "0123456789abcde0.astc") && !fs::exists(b / tex / "0123456789abcdef.png"));
        unsetenv("PSPRECOMP_TRANSFER_ASTC");
        r = transfer(a, b);
        check("a PC gets the PNG", fs::exists(b / tex / "0123456789abcdef.png") && !fs::exists(b / tex / "0123456789abcdef.astc"));
    }
    {   // what arrives waits for the next start; two copies before it add up
        const fs::path a = fs::path(argv[1]) / "a", b = fs::path(argv[1]) / "b";
        const auto man = [&](const char* n, int v) { return "{\"version\": 1, \"draws\": [" + draw(n, v) + "]}"; };
        for (const char* n : {"m1", "m2"}) { put(a / n / "mod.json", js); put(a / n / "install/obj/x.gmo", "new"); put(a / "fx_shaders/lit" / n / "p.png", "p"); }
        put(a / "fx_shaders/manifest.json", "{\"version\": 1, \"draws\": [" + draw("lit/m1/0", 2) + "," + draw("lit/m2/0", 2) + "]}");
        put(a / "fx_shaders/lit/character.frag", "// lit shader version 1");
        put(b / "m1/mod.json", js); put(b / "m1/install/obj/x.gmo", "old"); put(b / "m1/install/obj/gone.gmo", "old"); put(b / "m1/install/notes.sh", "mine");
        put(b / "fx_shaders/manifest.json", man("lit/mine/0", 1)); put(b / "fx_shaders/lit/character.frag", "// lit shader version 2");
        Opt w{"m1"}; w.restart = false;
        r = transfer(a, b, w);
        check("the running game keeps its files", text(b / "m1/install/obj/x.gmo") == "old" && fs::exists(b / "m1/install/obj/gone.gmo") && !fs::exists(b / "fx_shaders/lit/m1"));
        r = transfer(a, b, w);
        check("what waits is not sent again", r.got.compare(0, 11, "Copied 1 MB") == 0 || r.got.compare(0, 11, "Copied 0 MB") == 0);
        w.what = "m2";
        r = transfer(a, b, w);
        check("both are put into place at the next start", apply_pending(b.string()) == 3 && text(b / "m1/install/obj/x.gmo") == "new" && text(b / "m2/install/obj/x.gmo") == "new" && !fs::exists(b / "m1/install/obj/gone.gmo") && !fs::exists(b / ".transfer_new"));
        const std::string k = text(b / "fx_shaders/manifest.json");
        check("with the lighting of both and of the mods here", k.find("lit/m1/0") != std::string::npos && k.find("lit/m2/0") != std::string::npos && k.find("lit/mine/0") != std::string::npos);
        check("a newer shader here stays, and a file of a kind that is never sent", text(b / "fx_shaders/lit/character.frag") == "// lit shader version 2" && text(b / "m1/install/notes.sh") == "mine");

        put(a / "m1/install/obj/x.gmo", "newer"); put(a / "m1/install/aa/y.png", "y");
        w.what = "m1";
        r = transfer(a, b, w);
        if (geteuid() != 0) {
            fs::permissions(b / "m1/install/obj", fs::perms::owner_read | fs::perms::owner_exec);   // x.gmo cannot be replaced
            check("one file fails: the mod stays the old one, whole", apply_pending(b.string()) == 1 && text(b / "m1/install/obj/x.gmo") == "new" && !fs::exists(b / "m1/install/aa/y.png") && fs::exists(b / ".transfer_new"));
            fs::permissions(b / "m1/install/obj", fs::perms::owner_all);
        }
        check("and the next start does it", apply_pending(b.string()) >= 1 && text(b / "m1/install/obj/x.gmo") == "newer" && text(b / "m1/install/aa/y.png") == "y");
        put(b / ".transfer_new/F_m1/files/install/obj/x.gmo", "half"); put(b / ".transfer_tmp/0/x", "half");
        check("a copy that was cut off is thrown away", apply_pending(b.string()) == 0 && text(b / "m1/install/obj/x.gmo") == "newer" && !fs::exists(b / ".transfer_new") && !fs::exists(b / ".transfer_tmp"));

        put(b / "m1/install/obj/x.gmo", "good"); fs::permissions(a / "m1/install/obj/x.gmo", fs::perms::none);
        if (geteuid() != 0) {
            r = transfer(a, b, {"m1"});
            check("a file the sender cannot read: nothing is sent, nothing is deleted", r.sent.compare(0, 8, "Not sent") == 0 && text(b / "m1/install/obj/x.gmo") == "good");
        }
        fs::permissions(a / "m1/install/obj/x.gmo", fs::perms::owner_all);
    }
    {   // a device that sends a byte now and then holds the search up for seconds, not minutes
        Control c;
        std::thread t([&] { receive(phone.string(), "x", c, [](const std::string&) {}); });
        const int s = dial(hear("receive"));
        const auto t0 = std::chrono::steady_clock::now();
        char x = 'D';
        for (int i = 0; i < 12; i++) { if (::send(s, &x, 1, MSG_NOSIGNAL) <= 0) break; std::this_thread::sleep_for(std::chrono::seconds(1)); }
        const auto took = std::chrono::steady_clock::now() - t0;
        c.stop = true; t.join(); close(s);
        check("a slow stranger is dropped", took < std::chrono::seconds(10));
    }

    put(pc / "bartz-nt/install/obj/p_fiv100_1p.gmo", std::string(big.size(), 'C'));
    const auto old = [&] { return text(phone / "bartz-nt/install/obj/p_fiv100_1p.gmo") == big; };
    Opt o; o.stop_copying = true;
    r = transfer(pc, phone, o);
    check("stopped half way: the installed mod is still the old one, whole", r.got.compare(0, 7, "Stopped") == 0 && old());
    o = {}; o.here_ok = false;
    r = transfer(pc, phone, o);
    check("not confirmed by the sender: nothing is copied", r.got.find("ended it") != std::string::npos && old());
    o = {}; o.there_ok = false;
    r = transfer(pc, phone, o);
    check("not confirmed by the receiver: nothing is copied", r.sent.find("ended it") != std::string::npos && old());

    {   // someone who passes everything on but swaps the sender's key (what a device in between has to do): caught before any code is shown
        Control c;
        std::string got;
        bool code = false;
        std::thread t([&] { got = receive(phone.string(), "x", c, [&](const std::string& s) { code |= !code_of(s).empty(); }); });
        const int s = dial(hear("receive"));
        std::string h = "DSMODS2S" + std::string(32, 0) + std::string(40, 'n') + std::string(32, 'N');   // the all-zero key: a shared secret anyone knows
        char back[112];
        all(s, &h[0], h.size(), true);
        all(s, back, sizeof back, false);
        char more[33];
        const bool closed = !all(s, more, 33, false);
        close(s);
        c.stop = true;
        t.join();
        check("a key that makes a known secret is refused", closed && !code);
    }
    {   // a middleman that forwards the pairing untouched and then flips one bit of the encrypted copy
        Control a, b;
        std::string got, sent;
        std::thread t([&] { got = receive(phone.string(), "x", b, [&](const std::string& s) { if (!code_of(s).empty()) b.confirm = true; }); });
        const int out = dial(hear("receive")), in = socket(AF_INET, SOCK_STREAM, 0);
        sockaddr_in me{};
        me.sin_family = AF_INET;
        socklen_t ml = sizeof me;
        (void)!bind(in, reinterpret_cast<sockaddr*>(&me), sizeof me); listen(in, 1); getsockname(in, reinterpret_cast<sockaddr*>(&me), &ml);
        b.stop = false;
        std::thread snd([&] { sent = send(pc.string(), "bartz-nt", "y", a, [&](const std::string& s) { if (!code_of(s).empty()) a.confirm = true; }); });
        const int from = dial(hear("send"));   // it accepts a connection too
        std::thread back([&] { char q[4096]; ssize_t n; while ((n = recv(out, q, sizeof q, 0)) > 0 && all(from, q, size_t(n), true)) {} shutdown(from, SHUT_RDWR); });
        char q[4096];
        size_t seen = 0;
        ssize_t n;
        while ((n = recv(from, q, sizeof q, 0)) > 0) {
            if (seen < 400000 && seen + size_t(n) >= 400000) q[400000 - seen > 0 ? 400000 - seen - 1 : 0] ^= 1;
            seen += size_t(n);
            if (!all(out, q, size_t(n), true)) break;
        }
        shutdown(out, SHUT_RDWR);
        b.stop = got.empty() && seen < 400000;
        snd.join(); back.join(); t.join();
        close(in); close(out); close(from);
        check("a changed bit on the way: the copy ends, the old mod stays", seen >= 400000 && got.compare(0, 12, "Not finished") == 0 && old());
    }

    const std::string h = "5 0000000000000000 ", mj = "F x\n" + h + "mod.json\n";
    std::string said;
    for (const std::string& l : {"F ../x\n" + h + "mod.json\n", "F .x\n" + h + "mod.json\n", mj + h + "install/../../../evil\n", mj + h + "/etc/evil\n", mj + h + "install/a.sh\n", mj + h + "C:\\evil\n",
                                 "F x\n" + h + "install/a.bin\n", "S fx_shaders\n" + h + "x.frag\n", "S other\n" + h + "lit/a\n", "F texpacks\n" + h + "mod.json\n", std::string("F x\n99999999999 0000000000000000 mod.json\n"),
                                 mj + h + "mod.json\n", mj + "S fx_shaders\n" + h + "lit/y/0.frag\n", mj + "S fx_shaders\n" + h + "lit/other.frag\n", std::string("F x\nrubbish\n"), mj + h + "install/a"})
        check(("refused: " + l.substr(0, l.size() - 1)).c_str(), !list_ok(l, &said) && !said.empty());
    check("allowed: a mod, a texture pack and the shaders", list_ok(mj + h + "install/a b.bin\nT hd\n" + h + ".source.json\nS fx_shaders\n" + h + "lit/x/a.png\n" + h + "manifest.json\n", &said));
    check("a full fx path is safe, a parent folder is not", safe_path("lit/bartz-nt/a b.png") && !safe_path("a/..") && !safe_path("a//b") && !safe_path("c:\\x") && !safe_path(""));
    std::printf("%s (test_mod_transfer)\n", g_fail ? "FAILED" : "ok");
    return g_fail != 0;
}
