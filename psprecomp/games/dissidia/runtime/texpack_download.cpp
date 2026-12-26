// games/dissidia/runtime/texpack_download.cpp — Settings > Graphics > Download Dissidia Recomp HD.
//
// The game's own HD texture pack (our upscales, <id>.png), installed from the game when missing into
// <mods>/texpacks/recomp-hd (psp_texpacks.h). The zip (about 1.1 GB) is streamed to disk, never held in memory,
// unpacked with psp_texpacks_install_parts and deleted. Registered on the texture pack hook by hooks_io.cpp.
#include "texpack_download.h"

#include "psp_download.h"
#include "psp_texpacks.h"
#ifdef __ANDROID__
#include "psp_android.h"
#endif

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
// A pack update waits while a fight is loaded (the battle overlay is up) and carries on in the menus: applying files
// mid-fight made the Pixel hitch. Checked before each file.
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
    uint64_t expect;   // about how big it is, used only when measured_bytes cannot ask GitHub (codeload often sends no Content-Length)
};
// Phones get our upscales as ASTC (the repository's "astc" branch: textures/<id>.astc, made by tools/texpack_astc.py),
// about half the size of the PNGs; desktops keep the PNGs. PSPRECOMP_TEXPACK_FORMAT=png|astc picks one (tests).
bool use_astc() {
    if (const char* e = std::getenv("PSPRECOMP_TEXPACK_FORMAT")) return std::strcmp(e, "astc") == 0;
#ifdef __ANDROID__
    return true;
#else
    return false;
#endif
}
// Mobile data or a hotspot, as Android sees it: nothing big starts by itself, and the Download row asks once.
// PSPRECOMP_METERED=0|1 overrides it (tests).
bool metered() {
    if (const char* e = std::getenv("PSPRECOMP_METERED")) return std::atoi(e) != 0;
#ifdef __ANDROID__
    return psp_android_metered_network();
#else
    return false;
#endif
}
const Download kDownloads[] = {
    {"https://codeload.github.com/schindlershadow/dissidia-hd-textures/zip/main", ".dl-hdtextures.zip", 1150ull << 20},
    {"https://codeload.github.com/schindlershadow/dissidia-hd-textures/zip/astc", ".dl-hdtextures.zip", 880ull << 20},
};

// The bytes a codeload zip holds, measured: GitHub's tree API lists every file of that commit / branch with its size
// (one request, ~0.5 MB), so a download's progress and the space it needs follow the pack as it is. 0 when it cannot be
// known (offline, the API's rate limit, a truncated list): the caller then uses d.expect.
uint64_t tree_bytes(const std::string& json) {
    if (json.find("\"truncated\":true") != std::string::npos) return 0;
    uint64_t sum = 0;
    size_t files = 0;
    for (size_t at = 0; (at = json.find("\"size\":", at)) != std::string::npos; files++) {   // (only files carry a size)
        at += 7;
        sum += std::strtoull(json.c_str() + at, nullptr, 10);
    }
    return files ? sum : 0;
}
uint64_t measured_bytes(const Download& d, const fs::path& tmp_dir) {
    // https://codeload.github.com/<owner>/<repo>/zip/<ref> -> https://api.github.com/repos/<owner>/<repo>/git/trees/<ref>?recursive=1
    static const std::string pre = "https://codeload.github.com/";
    const std::string u = d.url;
    const size_t z = u.find("/zip/");
    if (u.compare(0, pre.size(), pre) != 0 || z == std::string::npos) return 0;
    const std::string api = "https://api.github.com/repos/" + u.substr(pre.size(), z - pre.size()) + "/git/trees/" + u.substr(z + 5) + "?recursive=1";
    const fs::path f = tmp_dir / ".dl-tree.json";
    std::string err;
    std::error_code ec;
    if (!psp_download_to_file(api, f.u8string(), {}, &err)) {
        std::fprintf(stderr, "[TEXUPDATE] size of %s not known (%s): about %llu MB assumed\n", d.url, err.c_str(), (unsigned long long)(d.expect >> 20));
        return 0;
    }
    std::ifstream in(f, std::ios::binary);
    const std::string json((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
    in.close();
    fs::remove(f, ec);
    const uint64_t n = tree_bytes(json);
    std::fprintf(stderr, "[TEXUPDATE] %s: %llu MB%s\n", d.url, (unsigned long long)(n >> 20), n ? "" : " (not known: the estimate is used)");
    return n;
}
constexpr int kDownloadPct = 80;   // the downloads are 0-80 %, unpacking 80-100 %

bool fetch(const Download& d, uint64_t expect, const fs::path& to, uint64_t before, uint64_t all, std::atomic<int>* pct, std::string* err) {
    const uint64_t cap = expect - (expect >> 6);   // an estimate never reaches its end early
    return psp_download_to_file(d.url, to.u8string(), [&](uint64_t got) { pct->store(int((before + std::min(got, cap)) * kDownloadPct / all)); }, err);
}

bool download_recomp_hd(const std::string& mods_dir, std::atomic<int>* pct, std::string* err) {
    if (!psp_download_available()) { *err = "this build can not download over https"; return false; }
    const Download& d = kDownloads[use_astc() ? 1 : 0];
    static std::atomic<bool> asked{false};
    if (metered() && !asked.exchange(true)) {
        *err = "mobile data is in use\nThe pack is about " + std::to_string(d.expect >> 20) + " MB. Connect to Wi-Fi first, or choose Download again to load it anyway.";
        return false;
    }
    const fs::path packs = fs::u8path(mods_dir) / "texpacks";
    std::error_code ec;
    fs::create_directories(packs, ec);
    const uint64_t m = measured_bytes(d, packs);
    const uint64_t expect = m ? m : d.expect;
    auto cleanup = [&] { fs::remove(packs / d.file, ec); };
    if (!fetch(d, expect, packs / d.file, 0, expect, pct, err)) { cleanup(); return false; }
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
        ? "Our HD texture pack, about 0.9 GB (WiFi is best; about 1.8 GB of free space while it unpacks), stored in the phone GPU format ASTC: "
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
    bool stopped = false;
    std::vector<uint64_t> changed;
    for (const auto& kv : remote) {
        const fs::path png = dir / (kv.first + ext);
        auto it = local.find(kv.first);
        if (it == local.end() || it->second != kv.second) {   // hash what is on disk: an install from before this updater, or an update that was stopped before it wrote `state`
            bool ok = false;
            const uint64_t h = fnv_file(png, &ok);
            if (ok) { local[kv.first] = h; it = local.find(kv.first); }
        }
        if (it != local.end() && it->second == kv.second && fs::exists(png, ec)) continue;
        wait_out_battle();
        if (metered()) { std::fprintf(stderr, "[TEXUPDATE] stopped, the connection is metered now: the rest follows at the next start\n"); stopped = true; break; }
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
    // Textures dropped from the repository: our flat <id><ext> files the list no longer has go (files in subfolders are left alone).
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
    if (!failed && !stopped) std::ofstream(stamp, std::ios::trunc) << "checked\n";
    std::fprintf(stderr, "[TEXUPDATE] %zu textures in the list, %d updated, %d removed, %d failed%s\n", remote.size(), updated, removed, failed,
                 first ? " (first check)" : "");
    if (updated || removed) {
        char msg[96];
        std::snprintf(msg, sizeof msg, "HD textures updated (%d)", updated + removed);
        ge_draw_toast(msg, 5000);
    }
}

// One-time move of a phone's PNG pack to the ASTC copy, in the background while the game plays: each .astc is unpacked
// complete before its .png is deleted and the loader told, so a texture is always there. Files not named <id>.png are
// not touched. Any <id>.png left means "not done", so an interrupted move carries on at the next start.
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
    const uint64_t zip_bytes = measured_bytes(kDownloads[1], dir.parent_path());
    const uint64_t need = (zip_bytes ? zip_bytes : kDownloads[1].expect) + (128ull << 20);   // the zip while it unpacks (each .png freed makes room for its .astc)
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
        if (metered()) { std::fprintf(stderr, "[TEXUPDATE] metered connection (mobile data): no check for newer HD textures\n"); return; }
#ifdef __ANDROID__   // phones only: desktops keep their PNG pack whatever PSPRECOMP_TEXPACK_FORMAT says
        if (use_astc() && !std::getenv("PSPRECOMP_NO_ASTC_MIGRATE") && has_flat_png(dir)) migrate_to_astc(dir);
#endif
        autoupdate(dir);
    }).detach();
}
