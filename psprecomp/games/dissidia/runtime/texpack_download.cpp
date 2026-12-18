// games/dissidia/runtime/texpack_download.cpp — Settings > Graphics > Download Dissidia Recomp HD.
//
// The game's own HD texture pack, the one the installers' "HD textures" downloads (tools/fetch_textures.py --pack ai), installed from the
// game when it is missing: our own upscales (github.com/schindlershadow/dissidia-hd-textures, <id>.png files), into
// <mods>/texpacks/recomp-hd (runtime/include/psp_texpacks.h). The zip is streamed to disk (psp_download_to_file: about 1.1 GB, never in
// memory), unpacked with psp_texpacks_install_parts and deleted.
// Registered on the texture pack hook by hooks_io.cpp.
#include "texpack_download.h"

#include "psp_download.h"
#include "psp_texpacks.h"

#include <algorithm>
#include <atomic>
#include <vector>
#include <cstdio>
#include <chrono>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <map>
#include <sstream>
#include <thread>

#include "psp_ge_draw.h"
#include "psp_tex_pack.h"

bool dissidia_in_battle_overlay();   // framerate.cpp
namespace {
// (user 10 Dec) A pack update waits while a fight is loaded (the battle overlay is up) and carries on in the menus: applying
// files mid-fight made the Pixel hitch. Checked before each file.
void wait_out_battle() {
    bool told = false;
    while (dissidia_in_battle_overlay()) {
        if (!told) { told = true; std::fprintf(stderr, "[TEXUPDATE] paused during the battle\n"); }
        std::this_thread::sleep_for(std::chrono::milliseconds(500));
    }
    if (told) std::fprintf(stderr, "[TEXUPDATE] resumed\n");
}
}  // namespace

namespace {

namespace fs = std::filesystem;

struct Download {
    const char* url;
    const char* file;
    uint64_t expect;   // about how big it is (codeload often sends no Content-Length): the progress estimate
};
// Phones get our upscales as ASTC (the repository's "astc" branch: textures/<id>.astc, made by tools/texpack_astc.py), about half
// the size of the PNGs (issue #145); desktops keep the PNGs. PSPRECOMP_TEXPACK_FORMAT=png|astc picks one (tests).
bool use_astc() {
    if (const char* e = std::getenv("PSPRECOMP_TEXPACK_FORMAT")) return std::strcmp(e, "astc") == 0;
#ifdef __ANDROID__
    return true;
#else
    return false;
#endif
}
const Download kDownloads[] = {
    {"https://codeload.github.com/schindlershadow/dissidia-hd-textures/zip/main", ".dl-hdtextures.zip", 1150ull << 20},
    {"https://codeload.github.com/schindlershadow/dissidia-hd-textures/zip/astc", ".dl-hdtextures.zip", 560ull << 20},
};
constexpr int kDownloadPct = 80;   // the downloads are 0-80 %, unpacking 80-100 %

bool fetch(const Download& d, const fs::path& to, uint64_t before, uint64_t all, std::atomic<int>* pct, std::string* err) {
    const uint64_t cap = d.expect - (d.expect >> 6);   // an estimate never reaches its end early
    return psp_download_to_file(d.url, to.u8string(), [&](uint64_t got) { pct->store(int((before + std::min(got, cap)) * kDownloadPct / all)); }, err);
}

bool download_recomp_hd(const std::string& mods_dir, std::atomic<int>* pct, std::string* err) {
    if (!psp_download_available()) { *err = "this build can not download over https"; return false; }
    const fs::path packs = fs::u8path(mods_dir) / "texpacks";
    std::error_code ec;
    fs::create_directories(packs, ec);
    const Download& d = kDownloads[use_astc() ? 1 : 0];
    auto cleanup = [&] { fs::remove(packs / d.file, ec); };
    if (!fetch(d, packs / d.file, 0, d.expect, pct, err)) { cleanup(); return false; }
    PspTexPackPart ids;    // our upscales: textures/<id>.png, flat (the runtime looks those up first)
    ids.zip = (packs / d.file).u8string();
    ids.ids_flat = true;
    const char* credits =
        "HD textures: AI upscales by schindlershadow (https://github.com/schindlershadow/dissidia-hd-textures),\n"
        "made with Real-ESRGAN by Xintao Wang et al. (BSD-3-Clause, https://github.com/xinntao/Real-ESRGAN).\n"
        "The artwork belongs to Square Enix; this is an unofficial fan project.\n";
    const bool ok = psp_texpacks_install_parts(mods_dir, "recomp-hd", "Dissidia Recomp HD", "ai", credits, {ids}, pct, kDownloadPct, 100, err);
    cleanup();
    return ok;
}

}  // namespace

void dissidia_texpack_download_register(PspTexPackHook& hook) {
    hook.download_id = "recomp-hd";
    hook.download_name = "Dissidia Recomp HD";
    hook.download_help = use_astc()
        ? "Our HD texture pack, about 0.7 GB (WiFi is best; about 1.4 GB of free space while it unpacks), stored in the phone GPU format ASTC: "
          "our own AI upscales of the game's textures."
        : "Our HD texture pack, about 1.1 GB (WiFi is best; about 2.5 GB of free space while it unpacks): our own AI upscales of the game's textures.";
    hook.download = download_recomp_hd;
}

// ---- automatic update of an installed recomp-hd pack (texpack_download.h) ----
namespace {

constexpr const char* kRaw = "https://raw.githubusercontent.com/schindlershadow/dissidia-hd-textures/main/";
constexpr const char* kRawAstc = "https://raw.githubusercontent.com/schindlershadow/dissidia-hd-textures/astc/";   // the phone pack

// The installed pack's format: an id-named .astc file means it came from the astc branch (texpack_download.cpp, issue #145).
bool installed_astc(const fs::path& dir) {
    std::error_code ec;
    for (fs::directory_iterator it(dir, ec), end; !ec && it != end; it.increment(ec)) {
        const std::string n = it->path().filename().u8string();
        if (n.size() == 21 && n.compare(16, 5, ".astc") == 0) return true;
        if (n.size() == 20 && n.compare(16, 4, ".png") == 0) return false;
    }
    return false;
}

uint64_t fnv_file(const fs::path& p, bool* ok) {
    std::ifstream f(p, std::ios::binary);
    *ok = bool(f);
    uint64_t h = 1469598103934665603ull;
    char buf[1 << 16];
    while (f) {
        f.read(buf, sizeof buf);
        for (std::streamsize i = 0; i < f.gcount(); i++) h = (h ^ uint8_t(buf[i])) * 1099511628211ull;
    }
    return h;
}

// <id> <hex hash> per line; '#' lines are comments.
std::map<std::string, uint64_t> read_hashes(const fs::path& p) {
    std::map<std::string, uint64_t> m;
    std::ifstream f(p);
    std::string line;
    while (std::getline(f, line)) {
        if (line.empty() || line[0] == '#') continue;
        std::istringstream ss(line);
        std::string id, h;
        if (!(ss >> id >> h) || id.size() != 16 || id.find_first_not_of("0123456789abcdef") != std::string::npos) continue;
        m[id] = std::strtoull(h.c_str(), nullptr, 16);
    }
    return m;
}

void write_hashes(const fs::path& p, const std::map<std::string, uint64_t>& m) {
    const fs::path tmp = p.u8string() + ".tmp";
    {
        std::ofstream f(tmp, std::ios::trunc);
        char b[24];
        for (const auto& kv : m) { std::snprintf(b, sizeof b, "%016llx", (unsigned long long)kv.second); f << kv.first << ' ' << b << '\n'; }
    }
    std::error_code ec;
    fs::rename(tmp, p, ec);
}

void autoupdate(const fs::path dir) {
    std::error_code ec;
    const fs::path state = dir / ".hdtex_hashes";   // what is installed: <id> <hash> of the files this updater knows
    const fs::path stamp = dir / ".hdtex_checked";
    if (fs::exists(stamp, ec)) {
        const auto age = fs::file_time_type::clock::now() - fs::last_write_time(stamp, ec);
        if (!ec && age < std::chrono::hours(6) && age > -std::chrono::hours(1)) return;
    }
    const fs::path remote_f = dir / ".hdtex_remote.tmp";
    std::string err;
    const bool astc = installed_astc(dir);
    std::string raw = astc ? kRawAstc : kRaw;
    const std::string ext = astc ? ".astc" : ".png";
    if (const char* t = std::getenv("PSPRECOMP_TEST_TEXUPDATE_RAW")) raw = t;   // tests: a local copy of the repository
    if (!psp_download_to_file(raw + "hashes.txt", remote_f.u8string(), nullptr, &err)) {
        std::fprintf(stderr, "[TEXUPDATE] could not read the texture list: %s\n", err.c_str());
        fs::remove(remote_f, ec);
        return;
    }
    const auto remote = read_hashes(remote_f);
    fs::remove(remote_f, ec);
    if (remote.size() < 100) { std::fprintf(stderr, "[TEXUPDATE] texture list too short (%zu)\n", remote.size()); return; }
    auto local = read_hashes(state);
    const bool first = local.empty();
    int updated = 0, failed = 0;
    std::vector<uint64_t> changed;
    for (const auto& kv : remote) {
        const fs::path png = dir / (kv.first + ext);
        auto it = local.find(kv.first);
        if (it == local.end() || first) {   // first run (an install from before this updater): hash what is on disk
            bool ok = false;
            const uint64_t h = fnv_file(png, &ok);
            if (ok) { local[kv.first] = h; it = local.find(kv.first); }
        }
        if (it != local.end() && it->second == kv.second && fs::exists(png, ec)) continue;
        wait_out_battle();
        const fs::path tmp = dir / (kv.first + ext + ".dl");
        if (!psp_download_to_file(raw + "textures/" + kv.first + ext, tmp.u8string(), nullptr, &err)) {
            std::fprintf(stderr, "[TEXUPDATE] %s: %s\n", kv.first.c_str(), err.c_str());
            fs::remove(tmp, ec);
            if (++failed >= 5) break;
            continue;
        }
        bool ok = false;
        const uint64_t h = fnv_file(tmp, &ok);
        if (!ok || h != kv.second) { std::fprintf(stderr, "[TEXUPDATE] %s: hash mismatch, kept the old file\n", kv.first.c_str()); fs::remove(tmp, ec); failed++; continue; }
        fs::rename(tmp, png, ec);
        if (ec) { fs::remove(tmp, ec); failed++; continue; }
        local[kv.first] = h;
        updated++;
        changed.push_back(std::strtoull(kv.first.c_str(), nullptr, 16));
        if (changed.size() >= 32) { psp_texpack_files_changed(dir.u8string(), changed); changed.clear(); }   // shown as they arrive
    }
    // Textures dropped from the repository: our flat <id><ext> files the list no longer has go (Niosa's files sit in subfolders).
    std::vector<fs::path> stale;
    for (fs::directory_iterator it(dir, ec), end; !ec && it != end; it.increment(ec)) {
        const std::string n = it->path().filename().u8string();
        if (n.size() == 16 + ext.size() && n.compare(16, std::string::npos, ext) == 0 && n.find_first_not_of("0123456789abcdef") == 16 &&
            !remote.count(n.substr(0, 16)))
            stale.push_back(it->path());
    }
    int removed = 0;
    if (stale.size() * 4 > remote.size()) {   // a list that drops a quarter of the pack is more likely broken than real
        std::fprintf(stderr, "[TEXUPDATE] %zu files not in the list, none removed\n", stale.size());
    } else {
        for (const fs::path& p : stale) {
            std::error_code e2;
            if (!fs::remove(p, e2)) continue;
            const std::string id = p.filename().u8string().substr(0, 16);
            local.erase(id);
            changed.push_back(std::strtoull(id.c_str(), nullptr, 16));
            removed++;
        }
    }
    for (auto it = local.begin(); it != local.end();) it = remote.count(it->first) ? std::next(it) : local.erase(it);
    psp_texpack_files_changed(dir.u8string(), changed);
    write_hashes(state, local);
    if (!failed) std::ofstream(stamp, std::ios::trunc) << "checked\n";
    std::fprintf(stderr, "[TEXUPDATE] %zu textures in the list, %d updated, %d removed, %d failed%s\n", remote.size(), updated, removed, failed,
                 first ? " (first check)" : "");
    if (updated || removed) {
        char msg[96];
        std::snprintf(msg, sizeof msg, "HD textures updated (%d)", updated + removed);
        ge_draw_toast(msg, 5000);
    }
}

// One-time move of a phone's pack from our PNG upscales to the ASTC copy (issue #145): packs installed before the ASTC branch existed.
// Runs in the background while the game plays: each .astc is unpacked complete, then its .png is deleted and the loader told, so a
// texture is always there in one format or the other. Files of an older install not named <id>.png are not touched. Interrupted
// (no network, killed app): the next start carries on, since any <id>.png left in the folder means "not done".
[[maybe_unused]] bool has_flat_png(const fs::path& dir) {
    std::error_code ec;
    for (fs::directory_iterator it(dir, ec), end; !ec && it != end; it.increment(ec)) {
        const std::string n = it->path().filename().u8string();
        if (n.size() == 20 && n.compare(16, 4, ".png") == 0 && n.find_first_not_of("0123456789abcdef") == 16) return true;
    }
    return false;
}

[[maybe_unused]] void migrate_to_astc(const fs::path& dir) {
    std::error_code ec;
    const uint64_t need = 800ull << 20;   // the zip (about 690 MB) while it unpacks; each .png freed makes room for its .astc
    const fs::space_info sp = fs::space(dir, ec);
    if (!ec && sp.available < need) {
        std::fprintf(stderr, "[TEXUPDATE] ASTC switch skipped: %llu MB free, %llu MB needed\n", (unsigned long long)(sp.available >> 20), (unsigned long long)(need >> 20));
        return;
    }
    uint64_t png_bytes = 0;
    for (fs::directory_iterator it(dir, ec), end; !ec && it != end; it.increment(ec)) {
        const std::string n = it->path().filename().u8string();
        if (n.size() == 20 && n.compare(16, 4, ".png") == 0) png_bytes += fs::file_size(it->path(), ec);
    }
    std::fprintf(stderr, "[TEXUPDATE] switching the HD textures to ASTC (%llu MB of PNGs)\n", (unsigned long long)(png_bytes >> 20));
    ge_draw_toast("HD textures: switching to the smaller phone format in the background", 5000);
    const fs::path zip = dir.parent_path() / ".dl-hdtextures-astc.zip";
    std::string err;
    if (!psp_download_to_file(kDownloads[1].url, zip.u8string(), nullptr, &err)) {
        std::fprintf(stderr, "[TEXUPDATE] ASTC download failed: %s (tried again next start)\n", err.c_str());
        fs::remove(zip, ec);
        return;
    }
    std::vector<uint64_t> changed;
    size_t n = 0;
    const bool ok = psp_texpacks_extract_ids(zip.u8string(), dir.u8string(), [&](const std::string& base) {
        if (base.size() != 21) return;   // only .astc files are in that branch
        const std::string id = base.substr(0, 16);
        wait_out_battle();
        std::error_code e2;
        fs::remove(dir / (id + ".png"), e2);
        changed.push_back(std::strtoull(id.c_str(), nullptr, 16));
        n++;
        if (changed.size() >= 64) { psp_texpack_files_changed(dir.u8string(), changed); changed.clear(); }
    }, &err);
    psp_texpack_files_changed(dir.u8string(), changed);
    fs::remove(zip, ec);
    if (!ok) { std::fprintf(stderr, "[TEXUPDATE] ASTC unpack failed after %zu files: %s (carried on next start)\n", n, err.c_str()); return; }
    // our PNGs the ASTC copy no longer has (textures dropped since): the PNG pack goes completely
    std::vector<uint64_t> gone;
    for (fs::directory_iterator it(dir, ec), end; !ec && it != end; it.increment(ec)) {
        const std::string f = it->path().filename().u8string();
        if (f.size() == 20 && f.compare(16, 4, ".png") == 0 && f.find_first_not_of("0123456789abcdef") == 16) {
            std::error_code e2;
            fs::remove(it->path(), e2);
            gone.push_back(std::strtoull(f.substr(0, 16).c_str(), nullptr, 16));
        }
    }
    psp_texpack_files_changed(dir.u8string(), gone);
    fs::remove(dir / ".hdtex_hashes", ec);    // the updater hashes the new files on its next check
    fs::remove(dir / ".hdtex_checked", ec);
    uint64_t astc_bytes = 0;
    for (fs::directory_iterator it(dir, ec), end; !ec && it != end; it.increment(ec))
        if (it->path().extension() == ".astc") astc_bytes += fs::file_size(it->path(), ec);
    std::fprintf(stderr, "[TEXUPDATE] HD textures now ASTC: %zu files, %llu MB (was %llu MB of PNGs)\n", n, (unsigned long long)(astc_bytes >> 20),
                 (unsigned long long)(png_bytes >> 20));
    char msg[96];
    std::snprintf(msg, sizeof msg, "HD textures switched: %llu MB smaller", (unsigned long long)((png_bytes > astc_bytes ? png_bytes - astc_bytes : 0) >> 20));
    ge_draw_toast(msg, 6000);
}

}  // namespace

void dissidia_texpack_autoupdate_start(std::string (*mods_dir)()) {
    if (std::getenv("PSPRECOMP_NO_TEXUPDATE") || !psp_download_available()) return;
    std::thread([mods_dir] {
        const char* d = std::getenv("PSPRECOMP_TEXUPDATE_DELAY");   // tests: seconds before the check
        std::this_thread::sleep_for(std::chrono::seconds(d ? std::atoi(d) : 10));   // after start-up: the save folder (and so the mods folder) is known, the disc is busy less
        const fs::path dir = fs::u8path(mods_dir()) / "texpacks" / "recomp-hd";
        std::error_code ec;
        if (!fs::is_directory(dir, ec)) return;
#ifdef __ANDROID__   // phones only: desktops keep their PNG pack whatever PSPRECOMP_TEXPACK_FORMAT says
        if (use_astc() && !std::getenv("PSPRECOMP_NO_ASTC_MIGRATE") && has_flat_png(dir)) migrate_to_astc(dir);
#endif
        autoupdate(dir);
    }).detach();
}
