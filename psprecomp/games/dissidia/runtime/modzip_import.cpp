// modzip_import.cpp - Settings > Mods > Install Mod from a Folder / from a Zip (loose-file-mods.md "Installed mod folders").
//
// Reads a shared mod (folder or .zip) and writes it as an installed mod folder <mods>/<name>/ (mod.json + install/),
// which Settings > Mods toggles and mod_roots() (hooks_io.cpp) serves at the next start. Three shapes, found by what is
// in it (also inside one top-level folder):
//   1. a mod folder: mod.json + install/                      copied as it is (an update keeps "enabled": false)
//   2. a loose-file tree: obj/ by_crc/ menu/ text/ ...        wrapped as install/..., mod.json written
//   3. PACKAGE.BIN entries named by CRC: <8 hex>.edat / .bin to install/by_crc/<crc>.bin, those the game's index knows.
//   Refused, nothing written: any program or script, a character source folder (needs PC build tools), or no game
//   files. psp_savearchive unpacks (zip-slip and size limits); a temp folder is then renamed into place.
#include "modzip_import.h"
#include "psp_env_hot.h"

#include "package_mods.h"
#include "psp_settings.h"
#include "../../../runtime/src/hle/psp_savearchive.h"

#include <algorithm>
#include <atomic>
#include <cctype>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

namespace fs = std::filesystem;

namespace dissidia_modzip {
namespace {

std::string lower(std::string s) {
    for (char& c : s) c = char(std::tolower((unsigned char)c));
    return s;
}
std::string u8(const fs::path& p) { return p.u8string(); }

std::string read_text(const fs::path& p) {
    std::ifstream f(p, std::ios::binary);
    return std::string((std::istreambuf_iterator<char>(f)), std::istreambuf_iterator<char>());
}
bool write_text(const fs::path& p, const std::string& s) {
    std::ofstream f(p, std::ios::binary);
    f.write(s.data(), std::streamsize(s.size()));
    return bool(f);
}

bool is_hex8(const std::string& s) {
    if (s.size() != 8) return false;
    for (char c : s) if (!std::isxdigit((unsigned char)c)) return false;
    return true;
}
// "9a5fad56.edat" / ".bin" / ".EDAT" -> the crc text in lower case, else ""
std::string crc_name(const std::string& file) {
    const size_t dot = file.rfind('.');
    if (dot == std::string::npos) return "";
    const std::string ext = lower(file.substr(dot + 1)), stem = file.substr(0, dot);
    if ((ext == "edat" || ext == "bin") && is_hex8(stem)) return lower(stem);
    return "";
}

const char* const kBadExt[] = {".py", ".pyc", ".sh", ".exe", ".dll", ".so", ".bat", ".cmd", ".app", ".js", ".blend", ".ps1", ".vbs",
                               ".jar", ".apk", ".dylib", ".msi", ".com", ".scr", ".lnk"};
}  // namespace
bool bad_ext(const std::string& name) {
    const std::string l = lower(name);
    for (const char* e : kBadExt) {
        const size_t n = std::char_traits<char>::length(e);
        if (l.size() >= n && l.compare(l.size() - n, n, e) == 0) return true;
    }
    return false;
}

namespace {

// the top-level folders of a game's asset tree (loose-file-mods.md)
const char* const kGameDirs[] = {"obj", "by_crc", "menu", "text", "voice", "general_archive", "textures", "sound", "movie", "roster"};
bool game_dir(const std::string& n) {
    const std::string l = lower(n);
    for (const char* g : kGameDirs) if (l == g) return true;
    return false;
}

std::string sanitize(const std::string& in) {
    std::string o;
    for (unsigned char c : in) {
        if (std::isalnum(c) || c == '.' || c == '-' || c == '_' || c >= 0x80) o += char(c);
        else if (c == ' ') o += '_';
    }
    size_t b = 0;
    while (b < o.size() && (o[b] == '.' || o[b] == '_' || o[b] == '-')) ++b;   // a leading '.' or '_' would hide the folder from mod_roots
    o = o.substr(b);
    while (!o.empty() && (o.back() == '.' || o.back() == ' ')) o.pop_back();
    if (o.size() > 60) o.resize(60);
    return o;
}

std::string json_escape(const std::string& s) {
    std::string o;
    for (char c : s) {
        if (c == '"' || c == '\\') { o += '\\'; o += c; }
        else if ((unsigned char)c < 0x20) o += ' ';
        else o += c;
    }
    return o;
}

}  // namespace
// sets "enabled": false in a mod.json (replaces the value, or adds the key)
std::string json_set_off(const std::string& js) {
    const size_t k = js.find("\"enabled\"");
    if (k != std::string::npos) {
        size_t v = js.find(':', k);
        if (v != std::string::npos) {
            ++v;
            while (v < js.size() && std::isspace((unsigned char)js[v])) ++v;
            size_t e = v;
            while (e < js.size() && std::isalpha((unsigned char)js[e])) ++e;
            return js.substr(0, v) + "false" + js.substr(e);
        }
    }
    const size_t b = js.find('{');
    if (b == std::string::npos) return "{\"enabled\": false}";
    return js.substr(0, b + 1) + "\"enabled\": false," + js.substr(b + 1);
}
bool json_is_off(const std::string& js) {
    const size_t k = js.find("\"enabled\"");
    if (k == std::string::npos) return false;
    size_t v = js.find(':', k);
    if (v == std::string::npos) return false;
    ++v;
    while (v < js.size() && std::isspace((unsigned char)js[v])) ++v;
    return js.compare(v, 5, "false") == 0;
}

namespace {

struct Scan {
    std::string bad;   // the first program / script found (relative path)
    unsigned long long bytes = 0;
    int files = 0;
};
Scan scan_tree(const fs::path& root) {
    Scan s;
    std::error_code ec;
    for (auto it = fs::recursive_directory_iterator(root, ec); !ec && it != fs::recursive_directory_iterator(); it.increment(ec)) {
        std::error_code e2;
        const std::string n = u8(it->path().filename());
        if (it->is_symlink(e2)) { if (s.bad.empty()) s.bad = u8(fs::relative(it->path(), root, e2)) + " (a link)"; continue; }
        if (!it->is_regular_file(e2)) continue;
        s.files++;
        s.bytes += (unsigned long long)it->file_size(e2);
        if (s.bad.empty() && bad_ext(n)) s.bad = u8(fs::relative(it->path(), root, e2));
    }
    return s;
}

// the directory holding the mod: `root` itself, or its only child folder (ignoring __MACOSX and hidden entries)
fs::path unwrap(const fs::path& root) {
    std::error_code ec;
    fs::path only;
    int dirs = 0, files = 0;
    for (auto it = fs::directory_iterator(root, ec); !ec && it != fs::directory_iterator(); it.increment(ec)) {
        std::error_code e2;
        const std::string n = u8(it->path().filename());
        if (n.empty() || n[0] == '.' || n == "__MACOSX") continue;
        if (it->is_directory(e2)) { only = it->path(); ++dirs; }
        else ++files;
    }
    // a lone folder that is not itself a game folder (obj/, by_crc/ ...) is the wrapper
    if (dirs == 1 && files == 0 && !game_dir(u8(only.filename())) && lower(u8(only.filename())) != "install") return only;
    return root;
}

bool copy_tree(const fs::path& from, const fs::path& to, std::string* err) {
    std::error_code ec;
    fs::create_directories(to, ec);
    for (auto it = fs::recursive_directory_iterator(from, ec); !ec && it != fs::recursive_directory_iterator(); it.increment(ec)) {
        std::error_code e2;
        const fs::path rel = fs::relative(it->path(), from, e2);
        const std::string rn = u8(rel.filename());
        if (rn == ".DS_Store" || rn == "Thumbs.db" || u8(rel).rfind("__MACOSX", 0) == 0) continue;
        if (it->is_directory(e2)) { fs::create_directories(to / rel, e2); continue; }
        if (!it->is_regular_file(e2)) continue;
        fs::create_directories((to / rel).parent_path(), e2);
        fs::copy_file(it->path(), to / rel, fs::copy_options::overwrite_existing, e2);
        if (e2) { *err = "could not copy " + u8(rel) + " (" + e2.message() + ")."; return false; }
    }
    return true;
}

Result fail(const std::string& why) {
    Result r;
    r.text = "Not installed: " + why;
    return r;
}

void say(void (*progress)(const std::string&), const std::string& t) { if (progress) progress(t); }

Result install_from(const fs::path& base0, const std::string& want_name, const std::string& mods, const std::string& index_file,
                    void (*progress)(const std::string&)) {
    std::error_code ec;
    const fs::path base = unwrap(base0);
    const Scan sc = scan_tree(base);
    if (sc.files == 0) return fail("it holds no files.");
    if (!sc.bad.empty()) return fail("it contains a program or script (" + sc.bad + "). A mod is data only; nothing was installed.");
    if (sc.bytes > psp_savearchive::kMaxTotal) return fail("it is larger than 512 MB.");

    const bool has_json = fs::is_regular_file(base / "mod.json", ec);
    const bool has_install = fs::is_directory(base / "install", ec);
    std::string shape;
    std::string name = sanitize(want_name.empty() ? u8(base.filename()) : want_name);
    std::vector<std::pair<std::string, std::string>> crc_files;   // crc, source path
    std::vector<std::string> skipped;
    bool index_known = false;

    if (has_json && has_install) shape = "folder";
    else if (has_json && fs::is_directory(base / "moveset", ec))
        return fail("this is a character source folder (mod.json + moveset/, no install/). It has to be built with the PC build tools first (charmod.py build); install the result.");
    else {
        bool game = false;
        std::vector<std::string> crcs;
        for (auto it = fs::directory_iterator(base, ec); !ec && it != fs::directory_iterator(); it.increment(ec)) {
            std::error_code e2;
            const std::string n = u8(it->path().filename());
            if (it->is_directory(e2) && game_dir(n)) game = true;
            else if (it->is_regular_file(e2) && !crc_name(n).empty()) crcs.push_back(n);
        }
        if (game) shape = "tree";
        else if (!crcs.empty()) shape = "crc";
        else return fail("no Dissidia mod files found in it (a folder with mod.json and install/, game folders such as obj/ or by_crc/, or files named like 9a5fad56.edat).");
        if (shape == "crc") {
            dissidia::PackageIndex idx;
            std::string err;
            std::vector<uint8_t> raw;
            if (!index_file.empty()) {
                std::ifstream f(fs::u8path(index_file), std::ios::binary);
                raw.assign(std::istreambuf_iterator<char>(f), std::istreambuf_iterator<char>());
            }
            index_known = !raw.empty() && idx.parse(raw.data(), raw.size(), &err);
            std::sort(crcs.begin(), crcs.end());
            for (const std::string& n : crcs) {
                const std::string c = crc_name(n);
                const bool in_index = !index_known || idx.find(uint32_t(std::strtoul(c.c_str(), nullptr, 16))) != nullptr;
                if (in_index) crc_files.push_back({c, u8(base / fs::u8path(n))});
                else skipped.push_back(n);
            }
            if (crc_files.empty()) return fail("none of its files (" + std::to_string(skipped.size()) + ") is an entry of this game's PACKAGE index; it is for another game version.");
        }
    }
    if (name.empty()) name = "mod";

    const fs::path mdir = fs::u8path(mods);
    fs::create_directories(mdir, ec);
    const fs::path stage = mdir / ".modzip_tmp";
    fs::remove_all(stage, ec);
    fs::create_directories(stage, ec);
    if (ec) return fail("the mods folder cannot be written (" + ec.message() + ").");
    struct Cleanup { fs::path p; ~Cleanup() { std::error_code e; fs::remove_all(p, e); } } cleanup{stage};

    say(progress, "Copying the mod files ...");
    std::string err, description;
    if (shape == "folder") {
        if (!copy_tree(base, stage, &err)) return fail(err);
    } else if (shape == "tree") {
        if (!copy_tree(base, stage / "install", &err)) return fail(err);
        description = "Loose files installed from " + want_name + ".";
    } else {
        fs::create_directories(stage / "install" / "by_crc", ec);
        for (const auto& cf : crc_files) {
            fs::copy_file(fs::u8path(cf.second), stage / "install" / "by_crc" / fs::u8path(cf.first + ".bin"), fs::copy_options::overwrite_existing, ec);
            if (ec) return fail("could not copy " + cf.first + " (" + ec.message() + ").");
        }
        description = std::to_string(crc_files.size()) + " PACKAGE.BIN entr" + (crc_files.size() == 1 ? "y" : "ies") + " installed from " + want_name + ".";
    }
    if (shape != "folder")
        write_text(stage / "mod.json", "{\n  \"name\": \"" + json_escape(name) + "\",\n  \"enabled\": true,\n  \"installed_by\": \"game\",\n  \"description\": \"" +
                                           json_escape(description) + "\"\n}\n");
    if (!fs::is_regular_file(stage / "mod.json", ec)) return fail("the mod has no mod.json.");

    // an update of an installed mod folder keeps it off when it was off
    const fs::path dest = mdir / fs::u8path(name);
    bool update = false, keep_off = false;
    if (fs::exists(dest, ec)) {
        if (!fs::is_regular_file(dest / "mod.json", ec)) return fail("the folder " + name + " already exists in the mods folder and is not an installed mod.");
        update = true;
        keep_off = json_is_off(read_text(dest / "mod.json"));
        if (keep_off) write_text(stage / "mod.json", json_set_off(read_text(stage / "mod.json")));
    }
    const bool on = !json_is_off(read_text(stage / "mod.json"));
    const fs::path old = mdir / ".modzip_old";
    fs::remove_all(old, ec);
    if (update) {
        fs::rename(dest, old, ec);
        if (ec) return fail("the earlier version could not be replaced (" + ec.message() + ").");
    }
    fs::rename(stage, dest, ec);
    if (ec) {
        std::error_code e2;
        if (update) fs::rename(old, dest, e2);
        return fail("the mod folder could not be moved into place (" + ec.message() + ").");
    }
    fs::remove_all(old, ec);

    Result r;
    r.ok = true;
    r.name = name;
    r.text = "Installed " + name + (update ? " (update)" : "") + "\nIt is " + (on ? "on" : "off (as the earlier version was)") + " from the next start.";
    if (shape == "crc") {
        r.text += "\n" + std::to_string(crc_files.size()) + " file(s) installed as PACKAGE.BIN entries.";
        if (!index_known) r.text += "\nNote: the game's PACKAGE index was not found, so every file named like a CRC was taken.";
        if (!skipped.empty()) {
            r.text += "\nSkipped (no such entry in this game): ";
            for (size_t i = 0; i < skipped.size() && i < 8; i++) r.text += (i ? ", " : "") + skipped[i];
            if (skipped.size() > 8) r.text += " and " + std::to_string(skipped.size() - 8) + " more";
        }
    }
    return r;
}

}  // namespace

Result install(const std::string& src, const std::string& mods, const std::string& index_file, void (*progress)(const std::string&)) {
    std::error_code ec;
    const fs::path sp = fs::u8path(src);
    if (fs::is_directory(sp, ec)) {
        fs::path leaf = sp.filename().empty() ? sp.parent_path().filename() : sp.filename();
        const fs::path in = unwrap(sp);   // a drop folder holding the mod's folder: that one's name
        if (in != sp) leaf = in.filename();
        if (lower(u8(leaf)) == "picked") {   // Android's picker copy: the mod.json's name
            const std::string js = read_text(in / "mod.json");
            const size_t k = js.find("\"name\"");
            const size_t q1 = k == std::string::npos ? k : js.find('"', js.find(':', k) + 1);
            const size_t q2 = q1 == std::string::npos ? q1 : js.find('"', q1 + 1);
            leaf = q2 == std::string::npos ? fs::path("mod") : fs::path(js.substr(q1 + 1, q2 - q1 - 1));
        }
        return install_from(sp, u8(leaf), mods, index_file, progress);
    }
    if (!fs::is_regular_file(sp, ec)) return fail("the file or folder cannot be read.");
    if (psp_savearchive::detect(src) == psp_savearchive::Kind::None) return fail("this is not a folder or a .zip.");
    fs::create_directories(fs::u8path(mods), ec);
    const fs::path tmp = fs::u8path(mods) / ".modzip_unpack";
    fs::remove_all(tmp, ec);
    say(progress, "Unpacking the archive ...");
    const std::string err = psp_savearchive::extract(src, u8(tmp));
    if (!err.empty()) { fs::remove_all(tmp, ec); return fail(err); }
    // the archive's name is the mod's (Android's picker hands over a copy named picked.*: then the top-level folder's)
    std::string stem = u8(sp.stem());
    if (sanitize(stem).empty() || lower(stem) == "picked") {
        const fs::path in = unwrap(tmp);
        stem = in == tmp ? "mod" : u8(in.filename());
    }
    Result r = install_from(tmp, stem, mods, index_file, progress);
    fs::remove_all(tmp, ec);
    return r;
}

bool is_dlc(const std::string& src, const std::string& index_file) {
    std::error_code ec;
    std::vector<std::string> names;
    if (fs::is_directory(fs::u8path(src), ec)) {
        for (auto it = fs::recursive_directory_iterator(fs::u8path(src), ec); !ec && it != fs::recursive_directory_iterator() && names.size() < size_t(psp_savearchive::kMaxEntries); it.increment(ec))
            names.push_back(it->path().lexically_relative(fs::u8path(src)).generic_u8string());
    } else names = psp_savearchive::zip_names(src);
    dissidia::PackageIndex idx;
    std::string err;
    std::ifstream f(fs::u8path(index_file), std::ios::binary);
    const std::vector<uint8_t> raw((std::istreambuf_iterator<char>(f)), std::istreambuf_iterator<char>());
    if (raw.empty() || !idx.parse(raw.data(), raw.size(), &err)) return false;
    bool any = false;
    for (const std::string& n : names) {
        std::string file;
        for (size_t a = 0, b; a <= n.size(); a = b + 1) {
            b = std::min(n.find_first_of("/\\", a), n.size());
            if (!file.empty() && game_dir(file)) return false;   // (`file` is still the folder above)
            file = n.substr(a, b - a);
        }
        if (lower(file) == "mod.json") return false;
        const std::string crc = crc_name(file);
        if (crc.empty() || lower(file).back() != 't') continue;   // .edat
        if (idx.find(uint32_t(std::strtoul(crc.c_str(), nullptr, 16)))) return false;
        any = true;
    }
    return any;
}

}  // namespace dissidia_modzip

// ---------------------------------------------------------------------------------------------------- Settings > Mods hook
#ifndef MODZIP_HOST_TEST
std::string dissidia_mods_dir();   // hooks_io.cpp
bool dissidia_dlc_import_start(const std::string& path);   // dlc_mod.cpp
void dissidia_dlc_import_status(unsigned* revision, bool* busy, std::string* text);

namespace {

struct Prog {
    std::mutex mu;
    std::atomic<bool> busy{false};
    unsigned revision = 0;
    std::string text;
    void set(const std::string& t) { std::lock_guard<std::mutex> lk(mu); text = t; ++revision; }
} g_prog;

void progress_cb(const std::string& t) { g_prog.set(t); }

std::string index_path() {   // the game's PACKAGE_INFO.BIN (xdelta_import.cpp finds the disc folder the same way)
    const char* d0 = ENV_HOT("PSPRECOMP_DISC0");
    std::error_code ec;
    std::string disc0 = fs::absolute(fs::u8path(d0 && d0[0] ? d0 : "./disc0"), ec).lexically_normal().u8string();
    while (disc0.size() > 1 && disc0.back() == '/') disc0.pop_back();
    for (const char* rel : {"/PSP_GAME/USRDIR/DATA/PACKAGE_INFO.BIN", "/PSP_GAME/USRDIR/DATA/package_info.bin"})
        if (fs::is_regular_file(fs::u8path(disc0 + rel), ec)) return disc0 + rel;
    return "";
}

bool g_to_dlc = false;   // the last start went to the DLC installer, which shows its own progress
bool start_import(const std::string& path) {
    g_to_dlc = !g_prog.busy.load() && dissidia_modzip::is_dlc(path, index_path());
    if (g_to_dlc) return dissidia_dlc_import_start(path);
    bool expected = false;
    if (!g_prog.busy.compare_exchange_strong(expected, true)) return false;
    const std::string mods = dissidia_mods_dir();
    const std::string idx = index_path();
    g_prog.set("Reading the mod ...");
    std::thread([path, mods, idx]() {
        std::string r;
        try { r = dissidia_modzip::install(path, mods, idx, progress_cb).text; }
        catch (const std::exception& e) { r = std::string("Not installed: ") + e.what(); }
        g_prog.set(r);
        g_prog.busy.store(false);
    }).detach();
    return true;
}

void import_status(unsigned* revision, bool* busy, std::string* text) {
    std::lock_guard<std::mutex> lk(g_prog.mu);
    if (revision) *revision = g_prog.revision;
    if (busy) *busy = g_prog.busy.load();
    if (text) *text = g_prog.text;
}

}  // namespace

// hooks_io.cpp: Settings > Mods > Install Mod (.zip / folder)
void dissidia_modzip_register_installers() {
    static const PspModInstaller zip = {
        "Install Mod (.zip)",
        "Install a mod from a .zip\nChoose a .zip of a Dissidia mod: a mod folder with a mod.json, loose game files, or files named by CRC "
        "(like 9a5fad56.edat). DLC skin mods work too and go under Skins. "
        "Mods with a program or script are refused. Takes effect the next time the game starts.",
        "Choose a mod (.zip)",
        ".zip",
        start_import,
        import_status,
        2,
        nullptr, "Install a Mod", "From a .zip file",
    };
    static const PspModInstaller folder = {
        "Install Mod (folder)",
        "Install a mod from a folder\nChoose the folder of a Dissidia mod: a mod folder with a mod.json, loose game files, or files named by CRC "
        "(like 9a5fad56.edat). DLC skin mods work too and go under Skins. "
        "Mods with a program or script are refused. Takes effect the next time the game starts.",
        "Choose the mod folder",
        "",
        start_import,
        import_status,
        1,
        "_modzip_import",
        "Install a Mod", "From a folder",
    };
    psp_settings_add_mod_installer(zip);
    psp_settings_add_mod_installer(folder);
    // PSPRECOMP_MODZIP_IMPORT=<folder or .zip> (tests, scripts): install it at start the way the menu does, print the result and quit
    if (const char* p = ENV_HOT("PSPRECOMP_MODZIP_IMPORT")) {
        if (p[0] && start_import(p)) {
            const auto status = g_to_dlc ? dissidia_dlc_import_status : import_status;
            std::string t;
            for (bool busy = true; busy;) { std::this_thread::sleep_for(std::chrono::milliseconds(50)); status(nullptr, &busy, &t); }
            std::fprintf(stderr, "[MODZIP_IMPORT] result:\n%s\n", t.c_str());
            std::fflush(stderr);
            std::_Exit(t.rfind("Installed", 0) == 0 ? 0 : 1);
        }
    }
}
#endif
