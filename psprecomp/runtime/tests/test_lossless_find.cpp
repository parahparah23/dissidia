// psp_find_lossless (fg_helper/lossless_find.h) on made-up Steam folders and made-up PE files. `--find` prints what it finds
// for the real user instead.
#include "../fg_helper/lossless_find.h"
#include "../src/hle/psp_cloudsync.h"
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <functional>
#include <map>
#include <string>
#include <vector>

namespace fs = std::filesystem;
using Bytes = std::vector<uint8_t>;

static int g_failed = 0;
#define CHECK(c) do { if (!(c)) { std::printf("  FAIL %s:%d: %s\n", __FILE__, __LINE__, #c); g_failed++; } } while (0)

static void put16(Bytes& b, size_t at, unsigned v) { b[at] = v & 255; b[at + 1] = v >> 8 & 255; }
static void put32(Bytes& b, size_t at, uint32_t v) { put16(b, at, v & 0xffff); put16(b, at + 2, v >> 16); }

// A PE32+ file with one section holding a resource table: {type, id} -> payload, all in language 1033.
static Bytes make_pe(const std::map<std::pair<uint32_t, uint32_t>, Bytes>& res) {
    constexpr uint32_t kRva = 0x1000, kRaw = 0x200;
    std::map<uint32_t, std::map<uint32_t, const Bytes*>> tree;
    for (const auto& [key, data] : res) tree[key.first][key.second] = &data;
    Bytes r;
    auto dir = [&](size_t entries) {
        const size_t at = r.size();
        r.resize(at + 16 + entries * 8);
        put16(r, at + 14, (unsigned)entries);
        return at;
    };
    auto entry = [&](size_t d, size_t i, uint32_t id, uint32_t value) { put32(r, d + 16 + i * 8, id); put32(r, d + 20 + i * 8, value); };
    const size_t root = dir(tree.size());
    size_t t = 0;
    for (const auto& [type, ids] : tree) {
        const size_t types = dir(ids.size());
        entry(root, t++, type, uint32_t(types) | 0x80000000u);
        size_t i = 0;
        for (const auto& [id, data] : ids) {
            const size_t langs = dir(1);
            entry(types, i++, id, uint32_t(langs) | 0x80000000u);
            const size_t leaf = r.size();
            r.resize(leaf + 16);
            entry(langs, 0, 1033, uint32_t(leaf));
            put32(r, leaf, kRva + uint32_t(r.size()));
            put32(r, leaf + 4, uint32_t(data->size()));
            r.insert(r.end(), data->begin(), data->end());
            r.resize((r.size() + 3) & ~size_t(3));
        }
    }
    Bytes f(kRaw, 0);
    f[0] = 'M'; f[1] = 'Z';
    constexpr size_t pe = 0x80, opt = 240, section = pe + 24 + opt;
    put32(f, 60, pe);
    put32(f, pe, 0x4550);
    put16(f, pe + 6, 1);
    put16(f, pe + 20, opt);
    put16(f, pe + 24, 0x20b);
    put32(f, pe + 24 + 128, kRva);
    put32(f, pe + 24 + 132, uint32_t(r.size()));
    put32(f, section + 12, kRva);
    put32(f, section + 16, uint32_t(r.size()));
    put32(f, section + 20, kRaw);
    f.insert(f.end(), r.begin(), r.end());
    return f;
}

static Bytes version_blob() {   // only the fixed part matters: signature, then the file version
    Bytes v(92, 0);
    put32(v, 40, 0xfeef04bd);
    put32(v, 48, 3u << 16 | 3u);
    put32(v, 52, 1u << 16 | 2u);
    return v;
}
static Bytes old_dll() { return make_pe({{{16, 1}, version_blob()}, {{10, 100}, Bytes(64, 1)}}); }
static Bytes other_shaders() {
    std::map<std::pair<uint32_t, uint32_t>, Bytes> res{{{16, 1}, version_blob()}};
    for (uint32_t id = 401; id <= 432; id++) res[{10, id}] = Bytes(48, uint8_t(id));
    return make_pe(res);
}

static void write(const fs::path& p, const Bytes& b) {
    fs::create_directories(p.parent_path());
    std::ofstream(p, std::ios::binary).write(reinterpret_cast<const char*>(b.data()), std::streamsize(b.size()));
}
static void write(const fs::path& p, const std::string& s) { write(p, Bytes(s.begin(), s.end())); }

static void set_dll_override(const fs::path* p) {
#ifdef _WIN32
    _wputenv_s(L"PSPRECOMP_LSFG_DLL", p ? p->c_str() : L"");
#else
    if (p) setenv("PSPRECOMP_LSFG_DLL", p->c_str(), 1);
    else unsetenv("PSPRECOMP_LSFG_DLL");
#endif
}

static fs::path g_tmp, g_home;
static fs::path fresh_home(const char* name) {
    g_home = g_tmp / fs::u8path(name);
    fs::create_directories(g_home);
#ifndef _WIN32
    setenv("HOME", g_home.c_str(), 1);
#endif
    set_dll_override(nullptr);
    return g_home;
}
// The search for the fake user. Windows takes Steam's folder from the registry: injected here, never the real one.
static Lossless find() {
#ifdef _WIN32
    return psp_find_lossless((g_home / "Steam").u8string());
#else
    return psp_find_lossless();
#endif
}
static fs::path steam_root(const fs::path& home, const char* linux_root) {
#ifdef _WIN32
    (void)linux_root;
    return home / "Steam";
#else
    return home / linux_root;
#endif
}
// A path as Steam writes it into its files.
static std::string vdf(const fs::path& p) {
    std::string out;
    for (const char c : p.u8string()) { if (c == '\\') out += c; out += c; }
    return out;
}
// A Steam folder at `root` whose library list names `library`, where the program is installed.
static fs::path install(const fs::path& root, const fs::path& library, const Bytes& dll) {
    write(root / "steamapps/libraryfolders.vdf",
          "\"libraryfolders\"\n{\n\t\"0\"\n\t{\n\t\t\"path\"\t\t\"" + vdf(root) + "\"\n\t}\n\t\"1\"\n\t{\n\t\t\"path\"\t\t\"" + vdf(library) + "\"\n\t}\n}\n");
    write(library / "steamapps/appmanifest_993090.acf", "\"AppState\"\n{\n\t\"appid\"\t\t\"993090\"\n\t\"installdir\"\t\t\"Lossless Scaling\"\n}\n");
    const fs::path p = library / "steamapps/common/Lossless Scaling/Lossless.dll";
    write(p, dll);
    return p;
}

static void finds_in_second_library() {
    const fs::path home = fresh_home("second");
    const fs::path dll = install(steam_root(home, ".local/share/Steam"), home / "games", other_shaders());
    const Lossless l = find();
    CHECK(fs::u8path(l.dll) == dll);
    CHECK(l.version == "3.3.1.2");
}

#ifndef _WIN32
static void follows_steam_symlink() {
    const fs::path home = fresh_home("symlink");
    install(home / "elsewhere", home / "elsewhere", other_shaders());
    fs::create_directories(home / ".steam");
    fs::create_directory_symlink(home / "elsewhere", home / ".steam/steam");
    CHECK(!psp_find_lossless().dll.empty());
    const fs::path flat = fresh_home("flatpak");
    install(flat / ".var/app/com.valvesoftware.Steam/.local/share/Steam", flat / "lib", other_shaders());
    CHECK(!psp_find_lossless().dll.empty());
}
#endif

static void too_old() {
    const fs::path home = fresh_home("old");
    install(steam_root(home, ".steam/steam"), home / "lib", old_dll());
    const Lossless l = find();
    CHECK(!l.ok);
    CHECK(!l.dll.empty());
    CHECK(l.why == "Lossless Scaling 3.3 or newer is needed");
}

static void unknown_shaders() {
    const fs::path home = fresh_home("unknown");
    write(home / "x.dll", other_shaders());
    const fs::path x = home / "x.dll";
    set_dll_override(&x);
    const Lossless l = find();
    CHECK(!l.ok);
    CHECK(l.dll == x.u8string());
    CHECK(l.why == "This version of Lossless Scaling is not supported yet");
}

// Cut short at every length, and with bytes overwritten: an error every time, never a crash (also run under ASan).
static void truncated_dll() {
    const fs::path home = fresh_home("truncated"), path = home / "x.dll";
    set_dll_override(&path);
    const Bytes whole = other_shaders();
    for (size_t n = 0; n < whole.size(); n += n < 1024 ? 1 : 7) {
        write(path, Bytes(whole.begin(), whole.begin() + n));
        const Lossless l = find();
        CHECK(!l.ok && !l.why.empty());
        if (g_failed) return;
    }
    unsigned seed = 1;
    for (int i = 0; i < 4000; i++) {
        Bytes b = whole;
        for (int k = 0; k < 4; k++) {
            seed = seed * 1103515245u + 12345u;
            const size_t at = (seed >> 8) % (b.size() - 4);
            seed = seed * 1103515245u + 12345u;
            put32(b, at, k % 2 ? 0xffffffffu - (seed & 63) : seed);
        }
        write(path, b);
        const Lossless l = find();
        CHECK(!l.ok && !l.why.empty());
        if (g_failed) return;
    }
    set_dll_override(&home);   // a folder
    CHECK(!find().ok);
#ifndef _WIN32
    const fs::path zero = "/dev/zero";   // no end
    set_dll_override(&zero);
    CHECK(!find().ok);
#endif
}

// A user, a library and an override with names outside ASCII (UTF-8 in the program, wide on Windows).
static void non_ascii_names() {
    const fs::path home = fresh_home("J\xc3\xbcrgen \xe3\x83\xa6\xe3\x83\xbc\xe3\x82\xb6\xe3\x83\xbc");
    const fs::path dll = install(steam_root(home, ".local/share/Steam"), home / fs::u8path("Spiele \xc3\xa4\xc3\xb6"), other_shaders());
    Lossless l = find();
    CHECK(fs::u8path(l.dll) == dll);
    CHECK(l.version == "3.3.1.2");
    set_dll_override(&dll);
    CHECK(fs::u8path(find().dll) == dll);
}

// The search is linked into the game: a broken Steam file cannot make it look, read and hash without end.
static void bounded() {
    const fs::path home = fresh_home("bounded"), root = steam_root(home, ".local/share/Steam"), lib = home / "lib";
    install(root, lib, other_shaders());
    const auto libraries = [&](int copies, int others) {
        std::string s = "\"libraryfolders\"\n{\n";
        for (int i = 0; i < copies; i++) s += "\t\t\"path\"\t\t\"" + vdf(root) + "\"\n";
        for (int i = 0; i < others; i++) s += "\t\t\"path\"\t\t\"" + vdf(home / ("none" + std::to_string(i))) + "\"\n";
        write(root / "steamapps/libraryfolders.vdf", s + "\t\t\"path\"\t\t\"" + vdf(lib) + "\"\n}\n");
    };
    libraries(100, 0);   // the same folder again and again counts once
    CHECK(!find().dll.empty());
    libraries(0, 100);   // only so many folders are looked at
    CHECK(find().dll.empty());
    libraries(0, 1);
    write(lib / "steamapps/appmanifest_993090.acf", "\"installdir\"\t\t\"Gone\"\n\"installdir\"\t\t\"Lossless Scaling\"\n");
    CHECK(find().dll.empty());   // one app, one folder: the first
}

static void none() {
    fresh_home("none");
    const Lossless l = find();
    CHECK(!l.ok && l.dll.empty() && !l.why.empty());
}

// A picked file that is no usable Lossless.dll is refused with a reason and the one there is stays; a usable one replaces it.
static void test_take() {
    const fs::path dir = fs::temp_directory_path() / "psp_take_lossless";
    fs::remove_all(dir);
    fs::create_directories(dir);
    const fs::path picked = dir / "picked", dest = dir / "Lossless.dll";
    const Bytes other_pe = make_pe({{{10, 401}, Bytes(8, 1)}}), text = {'h', 'e', 'l', 'l', 'o'};
    for (const Bytes* bad : {&text, &other_pe}) {
        write(dest, text);
        write(picked, *bad);
        CHECK(!psp_take_lossless(picked.u8string(), dest.u8string()).empty());
        CHECK(fs::file_size(dest) == text.size() && fs::exists(picked));
    }
    CHECK(!psp_take_lossless((dir / "none").u8string(), dest.u8string()).empty());
    CHECK(fs::exists(dest));
    Bytes programs;   // what the finder hashes of other_shaders(): each program's length and bytes
    for (uint32_t id = 401; id <= 432; id++) {
        for (int k = 0; k < 4; k++) programs.push_back(uint8_t(48u >> (8 * k)));
        programs.insert(programs.end(), 48, uint8_t(id));
    }
    psp_lossless_test_shaders = psp_cloud::sha256_hex(programs);
    write(picked, other_shaders());   // a usable one takes the place of the file that is there
    CHECK(psp_take_lossless(picked.u8string(), dest.u8string()).empty());
    CHECK(!fs::exists(picked) && fs::file_size(dest) == other_shaders().size());
    psp_lossless_test_shaders.clear();
    fs::remove_all(dir);
}

int main(int argc, char** argv) {
    if (argc > 1 && !std::strcmp(argv[1], "--find")) {
        const Lossless l = psp_find_lossless();
        std::printf("dll: %s\nversion: %s\nok: %d\nwhy: %s\n", l.dll.c_str(), l.version.c_str(), l.ok, l.why.c_str());
        return 0;
    }
    g_tmp = fs::temp_directory_path() / ("psp_lossless_test_" + std::to_string(std::rand() ^ (unsigned)(uintptr_t)&g_failed));
    fs::remove_all(g_tmp);
    const struct { const char* name; void (*fn)(); } tests[] = {
        {"finds_in_second_library", finds_in_second_library}, {"take_keeps_the_good_one", test_take}, 
#ifndef _WIN32
        {"follows_steam_symlink", follows_steam_symlink},
#endif
        {"non_ascii_names", non_ascii_names}, {"too_old", too_old}, {"unknown_shaders", unknown_shaders}, {"truncated_dll", truncated_dll}, {"bounded", bounded}, {"none", none},
    };
    for (auto& t : tests) {
        const int before = g_failed;
        t.fn();
        std::printf("%s %s\n", g_failed == before ? "PASS" : "FAIL", t.name);
    }
    fs::remove_all(g_tmp);
    return g_failed ? 1 : 0;
}
