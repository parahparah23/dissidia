// The release folders of earlier versions (payload.h): what counts as old, what is deleted and what stays in its place; links and junctions
// are never followed when something is deleted. Works on small stand-ins in the temp folder.
#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <string>
#include <thread>
#include <vector>

#include "../payload.h"

namespace fs = std::filesystem;
using namespace setup;

static int failures = 0;
#define CHECK(c) do { if (!(c)) { std::printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #c); failures++; } } while (0)

#ifdef _WIN32
static const char* const EXE = "DissidiaRecomp.exe";
#else
static const char* const EXE = "DissidiaRecomp";
#endif

static void put(const fs::path& p, const std::string& text) {
    fs::create_directories(p.parent_path());
    std::ofstream(p, std::ios::binary) << text;
}
static std::string get(const fs::path& p) {
    std::ifstream f(p, std::ios::binary);
    return std::string((std::istreambuf_iterator<char>(f)), std::istreambuf_iterator<char>());
}
static std::string release_json(const std::string& version) {
    return "{\n \"bundle_version\": 4,\n \"components\": {\"game\": {\"version\": \"9.9.9\"}},\n \"files\": {\n  \"" + std::string(EXE) + "\": {\"sha256\": \"01\", \"size\": 1},\n"
           "  \"game/a \\\"b\\\".txt\": {\"sha256\": \"00\", \"size\": 1},\n  \"game/icon/icon.png\": {\"sha256\": \"03\", \"size\": 1},\n  \"toolchain/zig/lib/libcxx/include/vector\": {\"sha256\": \"02\", \"size\": 1}\n },\n"
           " \"list\": [\"version\", \"8.8.8\"],\n \"rebuild_fingerprint\": \"aa" + version + "\",\n \"version\": \"" + version + "\",\n \"zig_target\": \"x\"\n}\n";
}
static fs::path release(const fs::path& home, const std::string& folder, const std::string& version) {
    const fs::path r = home / folder;
    put(r / "release.json", release_json(version));
    put(r / ".payload-ok", version);
    put(r / EXE, "program " + version);
    put(r / "game/icon/icon.png", "icon");
    put(r / "toolchain/zig/lib/libcxx/include/vector", "header");
    return r;
}
static void link_dir(const fs::path& to, const fs::path& at) {   // what the wizard leaves in the per-user folder
#ifdef _WIN32
    std::system(("cmd /c mklink /J \"" + at.string() + "\" \"" + to.string() + "\" >nul 2>nul").c_str());
#else
    fs::create_directory_symlink(to, at);
#endif
}
static std::vector<std::string> names(const std::vector<fs::path>& v) {
    std::vector<std::string> r;
    for (const fs::path& p : v) r.push_back(p.filename().u8string());
    std::sort(r.begin(), r.end());
    return r;
}
static void set_data_home(const fs::path& p) {
#ifdef _WIN32
    _putenv_s("LOCALAPPDATA", p.string().c_str());
#else
    setenv("XDG_DATA_HOME", p.string().c_str(), 1);
#endif
}

int main() {
    const fs::path tmp = fs::temp_directory_path() / "test releases";
    remove_tree(tmp);
    CHECK(!fs::exists(tmp));
    set_data_home(tmp / "user");
    const fs::path data = data_dir(), work = tmp / "my game", home = release_home(work.string());
    const auto quiet = [](const std::string&) {};

    {   // links: seen as links, deleted as links
        put(tmp / "real/deep/save.bin", "save");
        put(tmp / "tree/a/b.txt", "x");
        link_dir(tmp / "real", tmp / "tree/a/link");
        CHECK(is_link(tmp / "tree/a/link") && !is_link(tmp / "real") && !is_link(tmp / "nothing"));
        CHECK(fs::exists(tmp / "tree/a/link/deep/save.bin"));
        CHECK(remove_tree(tmp / "tree") && !fs::exists(tmp / "tree"));
        CHECK(get(tmp / "real/deep/save.bin") == "save");
        link_dir(tmp / "real", tmp / "only");
        CHECK(remove_tree(tmp / "only") && !is_link(tmp / "only") && fs::exists(tmp / "real/deep/save.bin"));
        CHECK(remove_tree(tmp / "nothing"));
        put(tmp / "ro/file.txt", "x");   // a read-only file goes too
        fs::permissions(tmp / "ro/file.txt", fs::perms::owner_read, fs::perm_options::replace);
        CHECK(remove_tree(tmp / "ro"));
    }
    {   // release.json: the outermost object's texts only
        put(tmp / "r.json", release_json("0.1.39"));
        auto m = json_texts(tmp / "r.json");
        CHECK(m["version"] == "0.1.39" && m["rebuild_fingerprint"] == "aa0.1.39" && m.count("sha256") == 0 && m.count("bundle_version") == 0);
        CHECK(json_texts(tmp / "missing.json").empty());
        put(tmp / "cut.json", "{\"version\": \"0.1");
        CHECK(json_texts(tmp / "cut.json")["version"] == "0.1");
    }

    const fs::path v38 = release(home, "v0.1.38", "0.1.38"), v39 = release(home, "v0.1.39", "0.1.39"), v40 = release(home, "v0.1.40", "0.1.40");
    const fs::path u37 = release(data, "v0.1.37", "0.1.37");
    link_dir(v38, data / "v0.1.38");
    put(home / "v2 notes/readme.txt", "the player's");
    put(home / "other/readme.txt", "the player's");
    for (const fs::path& at : {home, data}) {   // a letter that hardly any Windows code page has
        put(at / fs::u8path("v0.1.39 \xF0\x9F\x8E\xAE.txt"), "the player's");
        put(at / fs::u8path("v0.1.39 \xF0\x9F\x8E\xAE/readme.txt"), "the player's");
    }
    release(home, "v0.1.41.partial", "0.1.41");   // being unpacked right now
    put(work / "ms0/PSP/SAVEDATA/s/DATA.BIN", "save");
    put(work / "mods/m/mod.json", "{}");

    CHECK(names(old_releases(v40, work.string())) == (std::vector<std::string>{"v0.1.37", "v0.1.38", "v0.1.39"}));
    CHECK(old_releases(v39, work.string()).empty());                     // a newer one is there: an older Setup was started again
    CHECK(old_releases(tmp / "real", work.string()).empty());            // no release, not in the folders
    CHECK(old_releases(v40, "").empty());
    const fs::path zip = release(tmp / "Downloads", "v0.1.42", "0.1.42");
    CHECK(old_releases(zip, work.string()).empty());                     // run from an unpacked archive
    release(home, "v0.1.40-test", "0.1.40-test");                        // a version nobody can compare: left alone, stops nothing
    CHECK(old_releases(v40, work.string()).size() == 3);
    CHECK(moved_release(v40).empty() && moved_release(tmp / "real").empty());

    int lines = 0;
    remove_old_releases(v40, work.string(), [&](const std::string& l) { lines++; CHECK(l.compare(0, 8, "removed ") == 0); });
    CHECK(lines == 3);
    for (const fs::path& p : {v38, v39, u37}) {
        CHECK(!fs::exists(p / "release.json") && !fs::exists(p / ".payload-ok") && !fs::exists(p / "toolchain") && get(p / EXE) == "program 0.1.40");
#ifdef _WIN32
        CHECK(!fs::exists(p / "game"));
#else
        CHECK(get(p / "game/icon/icon.png") == "icon");                  // the installer's menu entry shows it
#endif
        CHECK(fs::weakly_canonical(moved_release(p)) == fs::weakly_canonical(v40));
    }
    CHECK(fs::weakly_canonical(moved_release(data / "v0.1.38")) == fs::weakly_canonical(v40));   // through the old link, as a Steam entry does
    CHECK(get(v40 / EXE) == "program 0.1.40" && fs::exists(v40 / "toolchain/zig/lib/libcxx/include/vector"));
    CHECK(fs::exists(home / "v0.1.41.partial/release.json") && fs::exists(home / "v0.1.40-test/release.json"));
    CHECK(fs::exists(home / "v2 notes/readme.txt") && fs::exists(home / "other/readme.txt"));
    for (const fs::path& at : {home, data})
        CHECK(fs::exists(at / fs::u8path("v0.1.39 \xF0\x9F\x8E\xAE.txt")) && fs::exists(at / fs::u8path("v0.1.39 \xF0\x9F\x8E\xAE/readme.txt")));
    CHECK(fs::exists(work / "ms0/PSP/SAVEDATA/s/DATA.BIN") && fs::exists(work / "mods/m/mod.json"));
    CHECK(old_releases(v40, work.string()).empty());                     // done: nothing left to do
    for (const auto& e : fs::directory_iterator(home)) CHECK(e.path().extension() != ".del" && e.path().extension() != ".moved");

    {   // the install folder moves to another place: the neighbours still find each other
        const fs::path other = tmp / "other drive";
        fs::rename(work, other);
        CHECK(fs::weakly_canonical(moved_release(other / "setup/v0.1.39")) == fs::weakly_canonical(other / "setup/v0.1.40"));
        fs::rename(other, work);
    }
    {   // the next version: the folders from before lead to the new one, an old unpack that was stopped goes
        fs::last_write_time(home / "v0.1.41.partial", fs::file_time_type::clock::now() - std::chrono::hours(3));
        const fs::path v43 = release(home, "v0.1.43", "0.1.43");
        CHECK(names(old_releases(v43, work.string())) == (std::vector<std::string>{"v0.1.40", "v0.1.41.partial"}));
        remove_old_releases(v43, work.string(), quiet);
        CHECK(!fs::exists(home / "v0.1.41.partial"));
        for (const fs::path& p : {v38, v39, v40, u37}) {
            CHECK(fs::weakly_canonical(moved_release(p)) == fs::weakly_canonical(v43));
            CHECK(get(p / "moved_to.txt") == (p == u37 ? fs::weakly_canonical(v43).u8string() : (fs::path("..") / "v0.1.43").u8string()) + "\n");
        }
        // an update inside the folder: the name stays, release.json says the version
        put(v43 / "release.json", release_json("0.1.44"));
        const fs::path v44 = release(home, "v0.1.44", "0.1.44");
        CHECK(names(old_releases(v44, work.string())) == std::vector<std::string>{"v0.1.43"});
        // stopped between the two renames, and before the last deletion
        fs::rename(v43, home / "v0.1.43.del");
        fs::create_directory(home / "v0.1.43.moved");
        fs::copy_file(v44 / EXE, home / "v0.1.43.moved" / EXE);
        put(home / "v0.1.43.moved/moved_to.txt", "../v0.1.44\n");
        CHECK(names(old_releases(v44, work.string())) == (std::vector<std::string>{"v0.1.43.del", "v0.1.43.moved"}));
        remove_old_releases(v44, work.string(), quiet);
        CHECK(!fs::exists(home / "v0.1.43.del") && !fs::exists(home / "v0.1.43.moved"));
        CHECK(fs::weakly_canonical(moved_release(v43)) == fs::weakly_canonical(v44));
        // a copy of a release that the player gave another name: replaced like the others
        const fs::path copy = release(home, "v0.1.40 x", "0.1.40"), named = home / fs::u8path("v0.1.40 \xF0\x9F\x8E\xAE");
        fs::rename(copy, named);
        std::string said;
        remove_old_releases(v44, work.string(), [&](const std::string& l) { said = l; });
        CHECK(said == "removed " + named.u8string() && !fs::exists(named / "release.json") && fs::weakly_canonical(moved_release(named)) == fs::weakly_canonical(v44));
        CHECK(remove_tree(named));
        // stopped while the small folder was being made: it goes, the old release is still whole
        const fs::path v36 = release(home, "v0.1.36", "0.1.36");
        put(home / "v0.1.36.moved" / EXE, "half");
        remove_old_releases(v44, work.string(), quiet);
        CHECK(!fs::exists(home / "v0.1.36.moved") && fs::exists(v36 / "moved_to.txt") && get(v36 / EXE) == "program 0.1.44");
        // the kept release is not whole: nothing is touched
        release(home, "v0.1.35", "0.1.35");
        fs::remove(v44 / EXE);
        remove_old_releases(v44, work.string(), [](const std::string& l) { CHECK(l.compare(0, 5, "kept ") == 0); });
        CHECK(get(home / "v0.1.35" / EXE) == "program 0.1.35" && !fs::exists(home / "v0.1.35.moved"));
    }
    {   // something in the old folder did not come with it: the folder stays whole; what the tools make in there goes with it
        const fs::path k = release(home, "v0.1.80", "0.1.80");
        for (const char* own : {"game/Dissidia 012.iso", "my install/disc0/PSP_GAME/x.bin", "vector.old", "game/tools/.venv.txt", ".update-mine/x.part", "game/.update-x.part"}) {
            const fs::path p = release(home, "v0.1.70", "0.1.70");
            put(p / own, "mine");
            std::string said;
            remove_old_releases(k, work.string(), [&](const std::string& l) { if (l.find("v0.1.70") != std::string::npos) said = l; });
            CHECK(said.compare(0, 5, "kept ") == 0 && get(p / own) == "mine" && fs::exists(p / "release.json") && fs::exists(p / "toolchain/zig/lib/libcxx/include/vector"));
            CHECK(!fs::exists(home / "v0.1.70.del") && !fs::exists(home / "v0.1.70.moved"));
            CHECK(remove_tree(p));
        }
        const fs::path p = release(home, "v0.1.70", "0.1.70");
        for (const char* made : {"game/tools/__pycache__/x.pyc", "game/tools/.venv/win32-amd64/pyvenv.cfg", "android/ndk/x", "android/.download/ndk.zip", ".update/x.zip", ".update-game-0123456789abcdef.part",
                                 "toolchain/zig/lib/libcxx/include/vector.old"})
            put(p / made, "x");
        put(p / (std::string(EXE) + ".old"), "x");
        link_dir(tmp / "real", p / "toolchain/link");
        remove_old_releases(k, work.string(), [&](const std::string& l) { CHECK(l.compare(0, 8, "removed ") == 0); });
        CHECK(!fs::exists(p / "release.json") && !fs::exists(p / "game/tools") && !fs::exists(p / "android") && get(tmp / "real/deep/save.bin") == "save");
    }
#ifdef _WIN32
    {   // a file of the old folder is open: Windows does not rename the folder, it stays whole
        const fs::path k = release(home, "v0.2.0", "0.2.0"), busy = release(home, "v0.1.90", "0.1.90");
        std::ifstream open_file(busy / "toolchain/zig/lib/libcxx/include/vector");
        std::string said;
        remove_old_releases(k, work.string(), [&](const std::string& l) { if (l.find("v0.1.90") != std::string::npos) said = l; });
        CHECK(said.find("in use") != std::string::npos && fs::exists(busy / "release.json") && !fs::exists(home / "v0.1.90.moved"));
        open_file.close();
        remove_old_releases(k, work.string(), quiet);
        CHECK(!fs::exists(busy / "release.json") && fs::exists(busy / "moved_to.txt"));
    }
    {   // a virus scanner reads the program of the new small folder for a moment
        const fs::path k = release(home, "v0.2.1", "0.2.1"), p = release(home, "v0.1.91", "0.1.91");
        put(k / EXE, std::string(32 << 20, 'x'));   // long enough to be seen while it is copied
        std::atomic<bool> held{false}, done{false};
        std::thread scanner([&] {
            while (!held && !done)
                if (std::ifstream f(home / "v0.1.91.moved" / EXE); f) { held = true; std::this_thread::sleep_for(std::chrono::milliseconds(700)); }
        });
        std::string said;
        remove_old_releases(k, work.string(), [&](const std::string& l) { if (l.find("v0.1.91") != std::string::npos) said = l; });
        done = true;
        scanner.join();
        CHECK(held && said.compare(0, 8, "removed ") == 0 && !fs::exists(p / "release.json") && fs::exists(p / "moved_to.txt"));
        CHECK(!fs::exists(home / "v0.1.91.moved") && !fs::exists(home / "v0.1.91.del"));
    }
#endif
    {   // a Setup started again after its release folder was moved: the per-user folder is a link now, the release it leads to must survive
        remove_tree(data);
        const fs::path from = release(data, "v0.3.0", "0.3.0"), to = home / "v0.3.0", part = home / "v0.3.0.partial";
        put(to / "readme.txt", "the player's");   // not a release and not the small folder of one: it stays, and so does the release
        CHECK(!move_release(from, to).empty() && fs::exists(to / "readme.txt") && fs::exists(from / "release.json") && !fs::exists(part));
        CHECK(remove_tree(to));
        put(to / "moved_to.txt", "../v0.1.80\n");   // the small folder that an update left where this version was
        put(to / EXE, "program 0.1.80");
        CHECK(move_release(from, to).empty() && get(to / EXE) == "program 0.3.0" && !fs::exists(to / "moved_to.txt") && !fs::exists(part));
        finish_release_move(from, to);
        CHECK(is_link(from) && fs::exists(from / "release.json"));
        finish_release_move(from, to);
        CHECK(is_link(from) && get(to / EXE) == "program 0.3.0" && fs::exists(to / "toolchain/zig/lib/libcxx/include/vector"));
    }
    CHECK(remove_tree(tmp));
    std::printf(failures ? "%d FAILED\n" : "all release folder tests passed\n", failures);
    return failures ? 1 : 0;
}
