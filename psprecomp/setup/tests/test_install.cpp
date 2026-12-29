// Unit tests for the wizard's logic that needs no window: progress parsing, ETA, update lines, plan weights, features,
// the disc checks of the picked Dissidia 1 / undub images (SETUP_TEST_DISCS adds real images).
#include <algorithm>
#include <cassert>
#include <cmath>
#include <cstdint>
#include <cstdlib>
#include <string>
#include <cstdio>
#include <filesystem>
#include <fstream>

#include "../extras.h"
#include "../install.h"
#include "../third_party/miniz.h"
#include <algorithm>
#include "../third_party/miniz.h"

using namespace setup;

static int failures = 0;
#define CHECK(c) do { if (!(c)) { std::printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #c); failures++; } } while (0)

// ---- tiny PSP disc images for the disc checks (ISO 9660 with PSP_GAME/PARAM.SFO, optionally a package index) ----
static void put32(std::string& s, size_t o, uint32_t v) { for (int i = 0; i < 4; i++) s[o + i] = (char)(v >> (8 * i)); }
static std::string dirrec(const std::string& name, uint32_t lba, uint32_t size, bool dir) {
    std::string r(33 + name.size() + ((33 + name.size()) & 1), '\0');
    r[0] = (char)r.size(); put32(r, 2, lba); put32(r, 10, size); r[25] = dir ? 2 : 0; r[32] = (char)name.size();
    r.replace(33, name.size(), name);
    return r;
}
static std::string sfo(const std::string& id, const std::string& title) {
    const std::string keys = std::string("DISC_ID\0TITLE\0", 14);
    std::string data(16 + 128, '\0');
    data.replace(0, id.size(), id); data.replace(16, title.size(), title);
    std::string s(20 + 32, '\0');
    s.replace(0, 4, std::string("\0PSF", 4)); put32(s, 4, 0x101); put32(s, 8, 20 + 32); put32(s, 12, 20 + 32 + 16); put32(s, 16, 2);
    // entries: {key off, fmt 0x0204 (utf8)}, len, max, data off
    put32(s, 20, 0 | 0x0204u << 16); put32(s, 24, (uint32_t)id.size() + 1); put32(s, 28, 16); put32(s, 32, 0);
    put32(s, 36, 8 | 0x0204u << 16); put32(s, 40, (uint32_t)title.size() + 1); put32(s, 44, 128); put32(s, 48, 16);
    return s + keys + std::string(2, '\0') + data;
}
// sectors: 16 PVD, 18 root, 19 PSP_GAME, 20 PARAM.SFO, 21 USRDIR, 22 DATA, 23 PACKAGE_INFO.BIN, 24.. PACKAGE.BIN
static std::string make_iso(const std::string& id, const std::string& title, const std::string& pkg_info = "", const std::string& pkg = "") {
    const size_t S = 2048, sectors = 24 + (pkg.size() + S - 1) / S + 1;
    std::string img(sectors * S, '\0');
    std::string pvd(S, '\0');
    pvd[0] = 1; pvd.replace(1, 5, "CD001");
    pvd.replace(156, 34, dirrec(std::string(1, '\0'), 18, S, true).substr(0, 34));
    img.replace(16 * S, S, pvd);
    std::string root = dirrec("PSP_GAME", 19, S, true);
    img.replace(18 * S, root.size(), root);
    const std::string sf = sfo(id, title);
    std::string pg = dirrec("PARAM.SFO;1", 20, (uint32_t)sf.size(), false) + dirrec("USRDIR", 21, S, true);
    img.replace(19 * S, pg.size(), pg);
    img.replace(20 * S, sf.size(), sf);
    std::string ud = dirrec("DATA", 22, S, true);
    img.replace(21 * S, ud.size(), ud);
    if (!pkg_info.empty()) {
        std::string dd = dirrec("PACKAGE_INFO.BIN;1", 23, (uint32_t)pkg_info.size(), false) + dirrec("PACKAGE.BIN;1", 24, (uint32_t)pkg.size(), false);
        img.replace(22 * S, dd.size(), dd);
        img.replace(23 * S, pkg_info.size(), pkg_info);
        img.replace(24 * S, pkg.size(), pkg);
    }
    return img;
}
// the same image as a CSO (CISO v1): even blocks deflated, odd blocks stored
static std::string make_cso(const std::string& iso) {
    const uint32_t B = 2048, n = (uint32_t)((iso.size() + B - 1) / B);
    std::string out(24 + 4 * (n + 1), '\0');
    out.replace(0, 4, "CISO"); put32(out, 4, 24);
    for (int i = 0; i < 8; i++) out[8 + i] = (char)((uint64_t)iso.size() >> (8 * i));
    put32(out, 16, B); out[20] = 1; out[21] = 0;
    for (uint32_t b = 0; b < n; b++) {
        put32(out, 24 + 4 * b, (uint32_t)out.size() | (b & 1 ? 0x80000000u : 0));
        const std::string blk = iso.substr((size_t)b * B, B);
        if (b & 1) out += blk;
        else {
            std::string z(B * 2, '\0');
            const size_t zn = tdefl_compress_mem_to_mem(&z[0], z.size(), blk.data(), blk.size(), TDEFL_DEFAULT_MAX_PROBES);
            out += z.substr(0, zn);
        }
    }
    put32(out, 24 + 4 * n, (uint32_t)out.size());
    return out;
}
static std::string write_file(const std::filesystem::path& p, const std::string& data) {
    std::ofstream(p, std::ios::binary) << data;
    return p.string();
}
// a package index {crc, sector, size} of one entry, and its PACKAGE.BIN
static std::string pkg_index(uint32_t crc, uint32_t size) {
    std::string s(16 + 12, '\0');
    put32(s, 0, 0x09200218u); s.replace(4, 4, "pack"); put32(s, 8, 1);
    put32(s, 16, crc); put32(s, 20, 0); put32(s, 24, size | 0x10000000u);
    return s;
}

static void disc_checks(const std::filesystem::path& tmp) {
    namespace fs = std::filesystem;
    std::string id, title;
    const std::string d1 = write_file(tmp / "d1.iso", make_iso("ULUS10437", "DISSIDIA FINAL FANTASY"));
    CHECK(read_disc_id(d1, &id, &title) && id == "ULUS10437" && title == "DISSIDIA FINAL FANTASY");
    CHECK(d1_disc_problem(d1).empty());
    const std::string d1cso = write_file(tmp / "d1.cso", make_cso(make_iso("ULUS10437", "DISSIDIA FINAL FANTASY")));
    CHECK(read_disc_id(d1cso, &id, &title) && id == "ULUS10437");
    CHECK(d1_disc_problem(d1cso).empty());
    const std::string d012 = write_file(tmp / "012.iso", make_iso("ULUS10566", "DISSIDIA duodecim FINAL FANTASY"));
    CHECK(d1_disc_problem(d012).find("Dissidia 012") != std::string::npos);                  // the reported mistake
    const std::string d012eu = write_file(tmp / "012eu.iso", make_iso("ULES01505", "DISSIDIA 012 FINAL FANTASY"));   // EU: the reference build
    CHECK(read_disc_id(d012eu, &id, &title) && id == "ULES01505");
    CHECK(d1_disc_problem(d012eu).find("Dissidia 012") != std::string::npos);
    CHECK(undub_disc_problem(d012eu).find("not Dissidia 012") == std::string::npos);
    const std::string d012psn = write_file(tmp / "012psn.iso", make_iso("NPUH10110", "DISSIDIA 012 FINAL FANTASY"));   // US PSN: by ID alone
    CHECK(read_disc_id(d012psn, &id, &title) && id == "NPUH10110");
    CHECK(d1_disc_problem(d012psn).find("Dissidia 012") != std::string::npos);
    const std::string d1eu = write_file(tmp / "d1eu.iso", make_iso("ULES01270", "DISSIDIA FINAL FANTASY"));
    CHECK(d1_disc_problem(d1eu).find("another release") != std::string::npos);
    const std::string other = write_file(tmp / "other.iso", make_iso("ULUS10391", "Crisis Core"));
    CHECK(d1_disc_problem(other).find("not Dissidia") != std::string::npos);
    const std::string junk = write_file(tmp / "junk.iso", std::string(40000, 'x'));
    CHECK(!read_disc_id(junk, &id, &title));
    CHECK(!d1_disc_problem(junk).empty());
    CHECK(!d1_disc_problem((tmp / "missing.iso").string()).empty());

    // undub: Dissidia 012 whose voices are not the English ones
    CHECK(undub_disc_problem(d1).find("first Dissidia") != std::string::npos);
    CHECK(undub_disc_problem(other).find("not Dissidia 012") != std::string::npos);
    CHECK(!undub_disc_problem(junk).empty());
    const std::string jpbank(284832, 'j');
    const std::string undub = write_file(tmp / "undub.iso", make_iso("ULUS10566", "DISSIDIA duodecim FINAL FANTASY", pkg_index(0x4300D781u, (uint32_t)jpbank.size()), jpbank));
    CHECK(undub_disc_problem(undub).empty());
    const std::string undubcso = write_file(tmp / "undub.cso", make_cso(make_iso("ULUS10566", "DISSIDIA duodecim FINAL FANTASY", pkg_index(0x4300D781u, (uint32_t)jpbank.size()), jpbank)));
    CHECK(undub_disc_problem(undubcso).empty());
    CHECK(undub_disc_problem(d012).find("cannot be read") != std::string::npos);   // no PACKAGE.BIN: a broken 012 image

    // the extra's disc is looked for next to the first image: right id found, wrong ones and junk skipped
    {
        fs::path dir = tmp / "folder";
        fs::create_directories(dir);
        write_file(dir / "a_012_en.iso", make_iso("ULUS10566", "DISSIDIA duodecim FINAL FANTASY", pkg_index(0x4300D781u, 3), "xyz"));
        write_file(dir / "b_junk.iso", std::string(50000, 'x'));
        const std::string first = write_file(dir / "first.iso", make_iso("ULES01505", "DISSIDIA duodecim FINAL FANTASY"));
        CHECK(find_extra_disc("d1_moves", first).empty());   // no Dissidia 1 in the folder: ask
        write_file(dir / "z_d1.iso", make_iso("ULUS10437", "DISSIDIA FINAL FANTASY"));
        CHECK(find_extra_disc("d1_moves", first) == (dir / "z_d1.iso").string());
        CHECK(find_extra_disc("d1_moves", "fd:7").empty());
        CHECK(find_extra_disc("hd_textures", first).empty());   // not an extra with a disc
    }
    // free space: needed grows with the extras, a failing check names the numbers, the reasons read well
    {
        Options none, hd;
        for (const Extra& e : extras()) none.set(e.key, "0");
        hd = none;
        hd.set("hd_textures", "1");
        CHECK(needed_bytes(false, "", hd, false) > needed_bytes(false, "", none, false));
        CHECK(needed_bytes(true, "", none, false) == kNeededBytesAndroid);
        CHECK(kNeededBytesAndroid < (4LL << 30));   // one copy of the disc: the phone's peak is about 3.5 GB (was 5.5)
        {   // disc files: in the game folder (phone), in an older install's work folder, or gone (ask for the game file again)
            const std::filesystem::path g = tmp / "gamefolder", w = tmp / "workfolder";
            CHECK(!disc_files_present(w.string(), g.string()));
            std::filesystem::create_directories(g / "disc0/PSP_GAME/USRDIR/DATA"); write_file(g / "disc0/PSP_GAME/USRDIR/DATA/PACKAGE.BIN", "x");
            CHECK(disc_files_present(w.string(), g.string()));
            std::filesystem::remove_all(g);
            std::filesystem::create_directories(w / "disc0/PSP_GAME/USRDIR/DATA"); write_file(w / "disc0/PSP_GAME/USRDIR/DATA/PACKAGE.BIN", "x");
            CHECK(disc_files_present(w.string(), g.string()));
        }
        CHECK(needed_bytes(false, "", none, true) < (1LL << 30));
        CHECK(space_problem(tmp.string(), 1LL << 20, false).empty());
        const std::string sp = space_problem(tmp.string(), 1LL << 60, true);
        CHECK(sp.find("Why: ") != std::string::npos && sp.find("What to do: ") != std::string::npos);
        FailureCtx c; c.step = "Building the game on this device"; c.stage = "Compiling the game on this device"; c.workdir = tmp.string(); c.android = true;
        c.error = "compiling failed:\nbatch_0000.cpp:1:1: error: CacheCheckFailed";
        CHECK(explain_failure(c).kind == "space");
        c.error = "compiling failed: x"; c.tail = "Killed"; CHECK(explain_failure(c).kind == "memory");
        CHECK(explain_failure(c).todo.find("Fast build") != std::string::npos);
        c.tail = ""; c.error = "compiling failed: generated/batch_0070.cpp:1:2: error: boo";
        CHECK(explain_failure(c).kind == "compile" && explain_failure(c).why.find("batch_0070.cpp") != std::string::npos);
        { FailureCtx t = c; t.stage = "Translating the game to C++ (recompile)"; t.tail = "UnicodeEncodeError: 'cp932' codec can't encode character"; t.error = "";
          CHECK(explain_failure(t).kind == "translate"); }   // (#261: "recompile" was taken for the compiler)
        c.error = "linking failed: ld.lld: error: undefined symbol: x"; CHECK(explain_failure(c).kind == "link");
        c.step = "Reading your game file"; c.stage = ""; c.error = "not a 2048-byte-sector ISO 9660 image (no 'CD001' at sector 16)"; CHECK(explain_failure(c).kind == "iso");
        c.error = "ISO truncated while reading PSP_GAME/USRDIR/x"; CHECK(explain_failure(c).kind == "damaged");
        c.error = "segment 0 of eboot does not match the binary this analysis was made from (SHA-256 differs)"; c.step = "Building the game"; CHECK(explain_failure(c).kind == "version");
        c.error = ""; c.tail = ""; c.exit_code = 3; c.step = "Something"; CHECK(explain_failure(c).kind == "other");
        c.cancelled = true; CHECK(explain_failure(c).kind == "cancelled");
    }

    // real disc images, when given: SETUP_TEST_DISCS="<D1 USA iso>|<012 iso with English voices>|<undub iso>"
    if (const char* e = std::getenv("SETUP_TEST_DISCS")) {
        std::string v = e;
        const size_t a = v.find('|'), b = v.find('|', a + 1);
        const std::string rd1 = v.substr(0, a), r012 = v.substr(a + 1, b - a - 1), rundub = v.substr(b + 1);
        CHECK(d1_disc_problem(rd1).empty());
        CHECK(d1_disc_problem(r012).find("Dissidia 012") != std::string::npos);
        CHECK(d1_disc_problem(rundub).find("Dissidia 012") != std::string::npos);
        CHECK(undub_disc_problem(rundub).empty());
        CHECK(undub_disc_problem(r012).find("English voices") != std::string::npos);
        CHECK(undub_disc_problem(rd1).find("first Dissidia") != std::string::npos);
        std::printf("real discs:\n  D1 as undub: %s\n  012 as D1: %s\n  012 as undub: %s\n", undub_disc_problem(rd1).c_str(),
                    d1_disc_problem(r012).c_str(), undub_disc_problem(r012).c_str());
    }
}

int main() {
    namespace fs = std::filesystem;
    fs::path tmp = fs::temp_directory_path() / "psp_setup_test";
    fs::remove_all(tmp);
    fs::create_directories(tmp / "game" / "tools");
    { std::ofstream f(tmp / "game" / "features.ini"); f << "hd_textures=1\njp_audio=0\n"; }
    Layout l = find_layout(tmp.string());
    l.python = "python3";
    CHECK(feature_available(l, "hd_textures"));
    CHECK(!feature_available(l, "jp_audio"));
    CHECK(!feature_available(l, "android"));

    // Reset game settings: settings.ini + gpu_drivers go, saves / game data / texture packs stay
    {
        const fs::path g = tmp / "resetgame";
        fs::create_directories(g / "gpu_drivers" / "turnip"); fs::create_directories(g / "ms0" / "PSP" / "SAVEDATA"); fs::create_directories(g / "textures");
        write_file(g / "settings.ini", "gpu_driver=turnip\n"); write_file(g / "gpu_drivers" / ".crashed", "turnip"); write_file(g / "ms0" / "PSP" / "SAVEDATA" / "s.bin", "save"); write_file(g / "textures" / "t.png", "png"); write_file(g / "game.bin", "x");
        bool ok = false;
        const std::string msg = setup::reset_game_settings(g.string(), &ok);
        CHECK(ok && msg.find("defaults") != std::string::npos);
        CHECK(!fs::exists(g / "settings.ini") && !fs::exists(g / "gpu_drivers"));
        CHECK(fs::exists(g / "ms0" / "PSP" / "SAVEDATA" / "s.bin") && fs::exists(g / "textures" / "t.png") && fs::exists(g / "game.bin"));
        CHECK(setup::reset_game_settings(g.string(), &ok).find("no saved settings") != std::string::npos && ok);
    }

    Options o;
    CHECK(o.on("hd_textures"));   // on by default
    CHECK(!o.on("texture_add"));   // adding an own texture pack is an action, off until asked for
    o.set("hd_textures", "0");
    auto plan = plan_install(l, "x.iso", "/w", o);
    CHECK(plan.size() == 2);
    double sum = 0;
    for (auto& s : plan) sum += s.weight;
    CHECK(std::fabs(sum - 1.0) < 1e-9);
    CHECK(std::fabs(plan[1].base - plan[0].weight) < 1e-9);
    {   // Change extras on an installed game: no build step, only what changed (setup/extras.cpp)
        const std::string w = (tmp / "w").string();
        const auto removes_our_pack = [&](const Step& st) {   // one step that deletes our pack and nothing else (remove_paths.py)
            size_t i = 0;
            while (i < st.argv.size() && st.argv[i].find("remove_paths.py") == std::string::npos) i++;
            bool ours = i + 1 < st.argv.size();
            while (++i < st.argv.size()) ours = ours && st.argv[i] == (tmp / "w/mods/texpacks/recomp-hd").string();
            return ours;
        };
        Options prev, e;
        prev.set("hd_textures", "0");
        auto ep = plan_extras(l, w, prev, e);
        CHECK(ep.size() == 1 && !ep[0].is_build);           // turned on: the texture download only
        fs::create_directories(tmp / "w/mods/textures");      // an older release's single pack counts as ours being there: no new download
        { std::ofstream f(tmp / "w/mods/textures/textures.ini"); f << "x"; }
        prev.set("hd_textures", "1");
        CHECK(plan_extras(l, w, prev, e).empty());
        fs::remove_all(tmp / "w/mods/textures");
        fs::create_directories(tmp / "w/mods/texpacks/recomp-hd");
        fs::create_directories(tmp / "w/mods/texpacks/my-pack");
        CHECK(plan_extras(l, w, prev, e).empty());           // our pack in place: nothing to do
        if (extra_problem(*find_extra("hd_astc")).empty()) {   // ASTC turned on later (this PC passes the check): PNG pack removed, astc fetched
            Options pa = prev, ea = e;
            ea.set("hd_astc", "1");
            auto ap = plan_extras(l, w, pa, ea);
            CHECK(ap.size() == 2 && removes_our_pack(ap[0]));
            if (ap.size() == 2) CHECK(std::find(ap[1].argv.begin(), ap[1].argv.end(), "astc") != ap[1].argv.end());
            pa.set("hd_astc", "1");
            CHECK(plan_extras(l, w, pa, ea).empty());          // stays on: nothing to do
        }
        e.set("texture_add", "1");                           // add an own pack: asked for first, nothing planned without it
        CHECK(extras_needing_disc(l, false, e, &prev) == std::vector<std::string>{"texture_add"});
        CHECK(plan_extras(l, w, prev, e).empty());
        e.set("texture_file", "/packs/my pack.zip");         // picked: unpacked next to the others (nothing removed)
        CHECK(extras_needing_disc(l, false, e, &prev).empty());
        ep = plan_extras(l, w, prev, e);
        CHECK(ep.size() == 1 && ep[0].argv.size() >= 4);
        if (ep.size() == 1 && ep[0].argv.size() >= 4)
            CHECK(ep[0].argv.back() == "/packs/my pack.zip" && ep[0].argv[ep[0].argv.size() - 3] == "file");
        CHECK(fs::exists(tmp / "w/mods/texpacks/recomp-hd"));
        Options after = e;                                   // after the run the switch is off again; turned on again it asks again
        after.clear_discs();
        CHECK(!after.on("texture_add") && after.get("texture_file").empty());
        Options again = after;
        again.set("texture_add", "1");
        CHECK(extras_needing_disc(l, false, again, &after) == std::vector<std::string>{"texture_add"});
        Options inst = e;                                    // a whole install forgets the action too
        inst.set("texture_file_name", "my pack.zip");
        inst.clear_actions();
        CHECK(!inst.on("texture_add") && inst.get("texture_file").empty() && inst.get("texture_file_name").empty() && inst.on("hd_textures"));
        { std::ofstream(tmp / "w/mods/texpacks/my-pack/textures.ini") << "x"; }
        Options off;
        off.set("hd_textures", "0");                         // turned off: our pack goes, the player's stays
        ep = plan_extras(l, w, prev, off);
        CHECK(ep.size() == 1 && removes_our_pack(ep[0]));
        CHECK(fs::exists(tmp / "w/mods/texpacks/recomp-hd") && fs::exists(tmp / "w/mods/texpacks/my-pack"));   // planning deletes nothing
        fs::remove_all(tmp / "w/mods/texpacks/recomp-hd");
        prev.set("hd_textures", "0");
        CHECK(plan_extras(l, w, prev, off).empty());
    }
    {   // the shared list: every extra has a title and a known kind; sub-choices name an existing parent
        for (const Extra& x : extras()) {
            CHECK(!x.key.empty() && !x.title.empty());
            CHECK(x.parent.empty() || find_extra(x.parent));
            CHECK(x.disc.key.empty() || !x.disc.what.empty());
        }
        CHECK(extras_json(l, true).find("\"key\":\"jp_audio\"") != std::string::npos);
    }
    {   // every optional step's note stays on the end page
        CHECK(add_note("", "NT models: not done: x.") == "NT models: not done: x");
        CHECK(add_note(add_note("", "NT models: not done: x."), "Added to Steam") == "NT models: not done: x. Added to Steam");
        CHECK(add_note("a", "") == "a");
    }
    {   // the Steam shortcut is one optional step (a failure does not fail the install)
        auto sp = plan_steam(l, "/w");
        CHECK(sp.size() == 1 && sp[0].optional && !sp[0].is_build);
        CHECK(sp[0].argv.size() > 3 && sp[0].argv[1].find("steam_shortcut.py") != std::string::npos);
        CHECK(sp[0].argv[4] == "Dissidia 012 Recompiled");
    }
    o.set("hd_textures", "1");   // available in this release: one more step
    o.android = true;       // not available: no step
    plan = plan_install(l, "x.iso", "/w", o);
    CHECK(plan.size() == 3);
    {
        auto& a = plan.back().argv;
        CHECK(a.size() >= 5 && a[a.size() - 2] == "--pack" && a.back() == "ai");
        Options of = o;                                      // an install that also adds an own pack: both steps
        of.set("texture_add", "1");
        of.set("texture_file", "C:/x/pack.7z");
        auto p2 = plan_install(l, "x.iso", "/w", of);
        CHECK(p2.size() == 4 && p2.back().argv.back() == "C:/x/pack.7z");
        if (!p2.empty()) CHECK(std::find(p2.back().argv.begin(), p2.back().argv.end(), "file") != p2.back().argv.end());
        of.set("texture_file", "");
        CHECK(extras_needing_disc(l, false, of, nullptr) == std::vector<std::string>{"texture_add"});
    }
    {   // the own pack file check (texture_pack_problem): a .zip with a textures.ini in any folder, or id-named PNGs
        auto zip = [&](const std::string& name, const std::vector<std::string>& files) {   // a stored .zip, each file holding "x"
            const std::string zp = (tmp / name).string();
            std::string out, cd;
            auto u16 = [](std::string& o, uint32_t v) { o += (char)(v & 0xFF); o += (char)(v >> 8 & 0xFF); };
            auto u32 = [&](std::string& o, uint32_t v) { u16(o, v & 0xFFFF); u16(o, v >> 16); };
            const uint32_t crc = (uint32_t)mz_crc32(MZ_CRC32_INIT, reinterpret_cast<const unsigned char*>("x"), 1);
            for (const std::string& f : files) {
                const uint32_t at = (uint32_t)out.size();
                u32(out, 0x04034b50); u16(out, 20); u16(out, 0); u16(out, 0); u16(out, 0); u16(out, 0x21);
                u32(out, crc); u32(out, 1); u32(out, 1); u16(out, (uint32_t)f.size()); u16(out, 0); out += f; out += "x";
                u32(cd, 0x02014b50); u16(cd, 20); u16(cd, 20); u16(cd, 0); u16(cd, 0); u16(cd, 0); u16(cd, 0x21);
                u32(cd, crc); u32(cd, 1); u32(cd, 1); u16(cd, (uint32_t)f.size()); u16(cd, 0); u16(cd, 0); u16(cd, 0); u16(cd, 0);
                u32(cd, 0); u32(cd, at); cd += f;
            }
            const uint32_t cd_at = (uint32_t)out.size();
            out += cd;
            u32(out, 0x06054b50); u16(out, 0); u16(out, 0); u16(out, (uint32_t)files.size()); u16(out, (uint32_t)files.size());
            u32(out, (uint32_t)cd.size()); u32(out, cd_at); u16(out, 0);
            std::ofstream(zp, std::ios::binary) << out;
            return zp;
        };
        CHECK(texture_pack_problem(zip("ok.zip", {"My Pack v2/ULUS10566/textures.ini", "My Pack v2/ULUS10566/a/b.png"})).empty());
        CHECK(texture_pack_problem(zip("ids.zip", {"pack/0123456789abcdef.png"})).empty());
        CHECK(texture_pack_problem(zip("mac.zip", {"__MACOSX/p/textures.ini", "p/readme.txt"})).find("no textures.ini") != std::string::npos);
        CHECK(texture_pack_problem(zip("none.zip", {"photos/cat.png"})).find("no textures.ini") != std::string::npos);
        { std::ofstream f(tmp / "x.iso", std::ios::binary); f << "not an archive at all"; }
        CHECK(texture_pack_problem((tmp / "x.iso").string()).find("not a .zip") != std::string::npos);
        { std::ofstream f(tmp / "p.7z", std::ios::binary); f << std::string("7z\xBC\xAF\x27\x1C\x00\x04", 8); }
        const std::string w7 = texture_pack_problem((tmp / "p.7z").string());   // accepted when a tool can unpack it, else says how
        CHECK(archive_tool_available() ? w7.empty() : w7.find("7-Zip") != std::string::npos);
        CHECK(!texture_pack_problem((tmp / "missing.zip").string()).empty());
    }
    sum = 0;
    for (auto& s : plan) sum += s.weight;
    CHECK(std::fabs(sum - 1.0) < 1e-9);

    // psp_build progress lines + ninja counter
    Progress p;
    p.step = 1;
    feed_line(p, plan, "[psp-build] STEP 2/5 Translating the game to C++ (recompile)", 1000);
    CHECK(p.stage.find("Translating") == 0);
    CHECK(p.fraction > plan[1].base && p.fraction < plan[1].base + plan[1].weight);
    double f0 = p.fraction;
    feed_line(p, plan, "[psp-build] STEP 5/5 Compiling the game", 2000);
    feed_line(p, plan, "[psp-build] PROGRESS 10", 2000);
    CHECK(p.fraction > f0);
    feed_line(p, plan, "[10/474] Building CXX object a/b/batch_0001.cpp.o", 3000);
    CHECK(p.compile_i == 10 && p.compile_n == 474);
    CHECK(p.detail.find("10 of 474") != std::string::npos);
    CHECK(p.detail.find("batch_0001.cpp") != std::string::npos);
    feed_line(p, plan, "[237/474] Building CXX object a/b/batch_0002.cpp.o", 3000 + 120000);
    // 227 files in 120 s -> about 0.53 s each, 237 left: about 125 s -> "About 2 minutes left"
    std::string eta = eta_text(p, 3000 + 120000);
    CHECK(eta.find("2 minutes") != std::string::npos);
    feed_line(p, plan, "[psp-build] ERROR the compiler failed", 4000);
    CHECK(p.error == "the compiler failed");
    CHECK(elapsed_text(p, 1000 + 65000).find("1:05") == 0);

    // update lines
    UpdateInfo u = parse_update_line("UPDATE version=1.2.3 current=1.2.0 size=112233 rebuild=1 relink=0");
    CHECK(u.available && u.version == "1.2.3" && u.current == "1.2.0" && u.size == 112233 && u.rebuild && !u.relink);
    CHECK(!parse_update_line("NOUPDATE current=1.2.0").available);
    CHECK(u.parts.empty() && u.game_part() && !u.installer_part());   // an updater from before the split: the whole release
    {   // the installer / game split (update.py --components)
        UpdateInfo g = parse_update_line("UPDATE version=0.2.1 current=0.2.0 size=10 rebuild=1 relink=0 parts=game installer=-");
        CHECK(g.game_part() && !g.installer_part() && g.installer.empty());
        UpdateInfo i = parse_update_line("UPDATE version=0.2.1 current=0.2.1 size=10 rebuild=0 relink=0 parts=installer installer=1.0.1");
        CHECK(!i.game_part() && i.installer_part() && i.installer == "1.0.1");
        UpdateInfo b = parse_update_line("UPDATE version=0.2.1 current=0.2.0 size=10 rebuild=0 relink=1 parts=installer,game installer=1.0.1");
        CHECK(b.game_part() && b.installer_part() && b.relink);
        Layout cl;
        cl.python = "py"; cl.update_script = "/x/game/tools/update.py"; cl.root = "/x";
        auto ca = update_check_argv(cl);
        CHECK(std::find(ca.begin(), ca.end(), "--components") != ca.end());
        auto ip = plan_update(cl, "/w", Options(), i);
        CHECK(ip.size() == 1 && std::find(ip[0].argv.begin(), ip[0].argv.end(), "--components") != ip[0].argv.end());   // installer only: no build
    }
    {
        Layout nl;
        nl.python = "py";
        nl.update_script = "/x/game/tools/update.py";
        auto na = release_notes_argv(nl, "1.2.0", "1.2.3");
        CHECK(na.size() == 6 && na[1] == "/x/game/tools/release_notes.py" && na[3] == "1.2.0" && na[5] == "1.2.3");
    }
    CHECK(parse_update_line("ERROR no network").error == "no network");
    auto up = plan_update(l, "/w", Options(), u);
    CHECK(up.size() == 2);
    u.rebuild = false;
    CHECK(plan_update(l, "/w", Options(), u).size() == 1);
    Progress q;
    q.step = 0;
    auto up1 = plan_update(l, "/w", Options(), u);
    feed_line(q, up1, "[update] PROGRESS 50", 10);
    CHECK(q.detail == "Downloading: 50%" && q.fraction > 0.2 && q.fraction < 0.6);
    feed_line(q, up1, "[update] STEP 3/3 Installing", 20);
    CHECK(q.stage == "Installing");
    { Progress x; feed_line(x, up1, "PROGRESS 65", 10); CHECK(x.fraction > up1[0].base + up1[0].weight * .6 && x.fraction < up1[0].base + up1[0].weight * .7);
      Progress y; feed_line(y, up1, "[textures] STEP 2/2 Unpacking", 10); feed_line(y, up1, "[textures] PROGRESS 50", 10); CHECK(std::abs(y.fraction - up1[0].base - up1[0].weight * .75) < .01); }   // an extra's tool (d1_moves.py)

    // settings opt-out
    { std::ofstream f(tmp / "settings.ini"); f << "fps=60\ncheck_updates=0\n"; }
    CHECK(!update_check_enabled(tmp.string()));
    { std::ofstream f(tmp / "settings.ini"); f << "fps=60\n"; }
    CHECK(update_check_enabled(tmp.string()));

    {   // Bartz's Dissidia 1 moves: a step only with the feature, the option and the disc image
        Options prev, e; prev.set("hd_textures", "0"); e.set("hd_textures", "0"); e.set("d1_moves", "1"); e.set("d1_iso", "/d1.iso");
        CHECK(plan_extras(l, "/w", prev, e).empty());                     // feature off in this release
        CHECK(extras_needing_disc(l, false, e, &prev).empty());
        { std::ofstream f(tmp / "game" / "features.ini"); f << "hd_textures=1\njp_audio=0\nd1_moves=1\n"; }
        auto dp = plan_extras(l, "/w", prev, e);
        CHECK(dp.size() == 1 && dp[0].argv.size() == 7 && dp[0].argv[2] == "install" && dp[0].argv[4] == "/d1.iso" && dp[0].argv[6] == "/w");
        {   // an app update refreshes the installed moves: an optional step of the tool, without the disc (it recorded where it came from)
            UpdateInfo uu; uu.available = true; uu.rebuild = false;
            auto upd = plan_update(l, "/w", e, uu);
            CHECK(upd.size() == 2 && upd[1].optional && upd[1].argv[upd[1].argv.size() - 3] == "--if-outdated" && upd[1].argv[upd[1].argv.size() - 2] == "--near" && upd[1].argv[2] == "install");
            Options none;
            CHECK(plan_update(l, "/w", none, uu).size() == 2);              // on or not: an older install is migrated whatever the options say
        }
        {   // every included mod (an extra whose tool has an `install` step: it builds a mod folder) must also update itself: update_steps
            // runs `<tool> install --work W --if-outdated ...` (docs/installer.md "Included mods"), else an app update leaves it behind
            for (const Extra& x : extras()) {
                if (!x.steps || !x.parent.empty()) continue;
                Options on; on.set(x.key, "1");
                if (!x.disc.key.empty()) on.set(x.disc.key, "/disc.iso");
                std::vector<Step> st;
                x.steps(ExtraCtx{l, "/w", false}, on, st);
                bool mod = false;
                for (const Step& s1 : st) if (s1.argv.size() > 2 && s1.argv[2] == "install") mod = true;
                if (!mod) continue;
                CHECK(x.update_steps != nullptr);
                if (!x.update_steps) { std::fprintf(stderr, "included mod without update_steps: %s\n", x.key.c_str()); continue; }
                std::vector<Step> us;
                x.update_steps(ExtraCtx{l, "/w", false}, on, us);
                bool gated = false;
                for (const Step& s1 : us) gated = gated || (s1.optional && std::find(s1.argv.begin(), s1.argv.end(), "--if-outdated") != s1.argv.end());
                CHECK(gated);
            }
        }
        {   // the Dissidia NT models: one step for all fighters, resumed after a cancel, taken out by their own tool, never rebuilt when the game starts
            { std::ofstream f(tmp / "game" / "features.ini"); f << "nt_models=1\n"; }
            const std::string w = (tmp / "nt w").string();
            fs::create_directories(fs::path(w) / "mods/cloud-nt");
            const auto mark = [&](const char* t) { std::ofstream(fs::path(w) / "mods/.nt_models") << t; };
            Options off, on; off.set("hd_textures", "0"); on.set("hd_textures", "0"); on.set("nt_models", "1");
            const auto plan1 = [&](const Options& was, const Options& now, const char* cmd) {   // exactly that one step ("": none)
                auto q = plan_extras(l, w, was, now);
                return !*cmd ? q.empty() : q.size() == 1 && q[0].argv.size() == (std::string(cmd) == "install" ? 7u : 5u) && q[0].argv[1].find("nt_mod.py") != std::string::npos && q[0].argv[2] == cmd && q[0].argv[4] == w;
            };
            CHECK(plan1(off, off, ""));              // a single fighter built by hand: left alone
            CHECK(plan1(off, on, "install") && plan_extras(l, w, off, on)[0].optional);
            mark("part");                            // cancelled, or a fighter failed
            CHECK(plan1(off, on, "install") && plan1(on, on, "install") && plan1(off, off, "remove") && plan1(on, off, "remove"));
            mark("all");
            CHECK(plan1(on, on, "") && plan1(on, off, "remove"));
            Options few = on, slow = on;             // the chosen fighters and the graphics card switch
            few.set("nt_fighters", "cloud,tifa"); slow.set("nt_gpu", "0");
            CHECK(plan1(on, few, "install") && plan1(few, few, "") && plan_extras(l, w, on, few)[0].argv[6] == "cloud,tifa" && plan_extras(l, w, few, on)[0].argv[6] == "all");
            CHECK(plan_extras(l, w, off, slow).size() == 0 || plan_extras(l, w, off, slow)[0].argv.back() == "--no-gpu");
            CHECK(needed_bytes(false, "", on, true) - needed_bytes(false, "", few, true) == 25 * (120LL << 20));
            Options anim = on; anim.set("nt_animations_only", "1");
            { const auto q = plan_extras(l, w, on, anim); CHECK(q.size() == 1 && q[0].argv.back() == "--animations" && plan_extras(l, w, anim, on).size() == 1); }
            { Options f2 = few; f2.set("nt_animations_only", "1"); CHECK(needed_bytes(false, "", anim, true) - needed_bytes(false, "", f2, true) == 25 * (10LL << 20) && needed_bytes(false, "", anim, true) < needed_bytes(false, "", on, true)); }
            UpdateInfo uu; uu.available = true;
            { const auto last = [&](const Options& o) { return plan_update(l, w, o, uu).back().argv.back(); }; CHECK(last(slow) == "--no-gpu" && last(on) == "--if-outdated"); }
            CHECK(plan_update(l, w, on, uu).size() == 2 && !find_extra("nt_models")->update_at_start);
            { std::ofstream f(tmp / "game" / "features.ini"); f << "hd_textures=1\njp_audio=0\nd1_moves=1\n"; }
        }
        e.set("d1_iso", "");
        CHECK(plan_extras(l, "/w", prev, e).empty());                     // no disc picked: nothing
        CHECK(extras_needing_disc(l, false, e, &prev) == std::vector<std::string>{"d1_moves"});   // the wizard asks for it
        prev.set("d1_moves", "1");
        CHECK(extras_needing_disc(l, false, e, &prev).empty());           // already added: no disc needed
        { std::ofstream f(tmp / "game" / "features.ini"); f << "hd_textures=1\njp_audio=0\n"; }
    }

    {   // the game that is there and the release it was built from; the step that removes the release folders of earlier versions
        const fs::path w = tmp / "game folder", root = w / "setup/v0.1.40", record = w / "build/built_for.json";
        const auto release = [](const fs::path& r, const std::string& version, const std::string& fp) {
            fs::create_directories(r);
            write_file(r / "release.json", "{\"files\": {}, \"rebuild_fingerprint\": \"" + fp + "\", \"relink_fingerprint\": \"l1\", \"version\": \"" + version + "\"}");
        };
        const auto built = [&](const std::string& version, const std::string& re, const std::string& li) {
            write_file(record, "{\"level\": \"v3\", \"rebuild_fingerprint\": \"" + re + "\", \"relink_fingerprint\": \"" + li + "\", \"version\": \"" + version + "\"}\n");
            return game_version(find_layout((w / "setup/v0.1.40").string()), w.string());
        };
        release(root, "0.1.40", "r2");
        fs::create_directories(w / "build");
        const Layout rl = find_layout(root.string());
        CHECK(!game_version(rl, w.string()).known);                                     // no game
        write_file(game_binary(w.string()), "game");
        CHECK(!game_version(rl, w.string()).known && !game_version(rl, w.string()).old);   // a game without a record
        GameVersion g = built("0.1.40", "r2", "l1");
        CHECK(g.known && !g.old && g.game == "0.1.40" && g.release == "0.1.40");
        g = built("0.1.39", "r2", "l1");
        CHECK(g.known && !g.old);                                                       // another version, the same game: only files changed
        g = built("0.1.39", "r1", "l1");
        CHECK(g.known && g.old && g.game == "0.1.39" && g.release == "0.1.40");
        CHECK(built("0.1.40", "r2", "l0").old);                                         // another runtime core
        g = built("", "", "");
        CHECK(g.known && g.old && g.game.empty());                                      // "not known": a build started and did not get to its end
        write_file(record, "");
        CHECK(game_version(rl, w.string()).old);                                        // a damaged record: build it again
        CHECK(!game_version(find_layout((tmp / "game").string()), w.string()).known);   // a folder without release.json (development)

        Options no;
        for (const Extra& e : extras()) no.set(e.key, "0");
        UpdateInfo u2; u2.available = true; u2.relink = true;
        const auto last = [](const std::vector<Step>& p) { return p.empty() ? std::string() : p.back().label; };
        const std::string clean = "Removing old program files";
        CHECK(last(plan_rebuild(rl, w.string(), no)) != clean);                         // nothing old is there
        release(w / "setup/v0.1.39", "0.1.39", "r1");
        CHECK(last(plan_rebuild(rl, w.string(), no)) != clean);                         // no program that could do it (a development folder)
        write_file(rl.self, "wizard");
        for (const auto& p : {plan_rebuild(rl, w.string(), no), plan_install(rl, "x.iso", w.string(), no), plan_update(rl, w.string(), no, u2)}) {
            CHECK(last(p) == clean && p.back().optional && !p.back().is_build && std::fabs(p.back().base + p.back().weight - 1.0) < 1e-9);
            CHECK(std::count_if(p.begin(), p.end(), [&](const Step& s) { return s.label == clean; }) == 1);
            CHECK(p.back().argv == (std::vector<std::string>{rl.self, "--remove-old-releases", "--dir", w.string()}));
        }
        u2.relink = false;
        CHECK(last(plan_update(rl, w.string(), no, u2)) != clean);                      // no build: the game may still need the build of the folder before
        CHECK(plan_extras(rl, w.string(), no, no).empty());

        FailureCtx c; c.step = "Building the game"; c.stage = "Compiling the game"; c.workdir = w.string();
        c.error = "the new game is finished but could not replace the old one ([WinError 32] The process cannot access the file): close the game and build again";
        CHECK(explain_failure(c).kind == "busy" && explain_failure(c).title() == "Game in use" && explain_failure(c).todo.find("Close the game") != std::string::npos);
        c.error = "ninja failed (exit 1)"; c.tail = "ld.lld: error: undefined symbol: fun_08804000\n";
        CHECK(explain_failure(c).kind == "link" && explain_failure(c).todo.find("except the game itself") != std::string::npos);
        c.android = true;
        CHECK(explain_failure(c).todo.find("except the game itself") == std::string::npos);
    }

#ifndef _WIN32
    {   // the app this device gets (Engine.java sets it on a headset); anything else is the phone's
        CHECK(android_game_dir() == "/sdcard/Android/media/org.psprecomp.game/game");
        setenv("PSPRECOMP_ANDROID_PACKAGE", "org.psprecomp.vr", 1);
        CHECK(android_game_dir() == "/sdcard/Android/media/org.psprecomp.vr/game");
        setenv("PSPRECOMP_ANDROID_PACKAGE", "../x", 1);
        CHECK(android_package() == "org.psprecomp.game");
        unsetenv("PSPRECOMP_ANDROID_PACKAGE");
    }
#endif

    // state round trip
    State s;
    s.workdir = "/a b/c"; s.iso = "/i.iso"; s.version = "1"; s.options.android = true; s.options.set("undub_iso", "/u.iso"); s.options.check_updates = false; s.options.set("d1_moves", "1");
    save_state((tmp / "state.ini").string(), s);
    State r = load_state((tmp / "state.ini").string());
    CHECK(r.workdir == s.workdir && r.options.android && r.options.get("undub_iso") == "/u.iso" && !r.options.check_updates && r.options.on("d1_moves"));

#ifndef _WIN32
    {   // the menu entry
        fs::path data = tmp / "xdg", wd = tmp / "my game dir";
        fs::create_directories(wd / "disc0/PSP_GAME");
        { std::ofstream(wd / "disc0/PSP_GAME/ICON0.PNG") << "png"; }
        setenv("XDG_DATA_HOME", data.string().c_str(), 1);
        std::string where, err;
        CHECK(create_shortcut(wd.string(), "", &where, &err));
        CHECK(where == (data / "applications/dissidia-012.desktop").string());
        std::ifstream df(where);
        std::string txt((std::istreambuf_iterator<char>(df)), std::istreambuf_iterator<char>());
        CHECK(txt.find("Exec=\"") == 0 || txt.find("\nExec=\"") != std::string::npos);
        CHECK(txt.find("--launch") != std::string::npos);
        CHECK(txt.find("Icon=" + (wd / "icon.png").string()) != std::string::npos);
        CHECK(txt.find("Categories=Game;") != std::string::npos);
    }
#endif

    disc_checks(tmp);

    fs::remove_all(tmp);
    std::printf(failures ? "%d FAILED\n" : "all setup tests passed\n", failures);
    return failures ? 1 : 0;
}
