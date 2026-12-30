// dlc_mod.cpp - Dissidia 012's downloadable content as a mod: the game's view of it, and Mods > Install DLC.
//
// The game opens each DLC asset as ms0:/PSP/GAME/<game id>/<8 hex digits of the name hash>.edat (NPDRM; the HLE
// decrypts it, psp_npdrm). Files live in mod folders (dlc_import.h): while on, they are found whatever the disc
// region's folder name; with all DLC folders off, none are found. Without any DLC folder, hand-copied files are found
// case-insensitively. Changes apply at next start.
#include "dlc_import.h"
#include "ability_merge.h"
#include "gim_decode.h"
#include "package_mods.h"
#include "skin_view.h"
#include "skins.h"
#include "psp_env_hot.h"

#include "hle/psp_hle_io.h"
#include "psp_settings.h"
#include "../../../runtime/src/hle/psp_savearchive.h"

#include <algorithm>
#include <atomic>
#include <cctype>
#include <chrono>
#include <condition_variable>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <map>
#include <mutex>
#include <sstream>
#include <string>
#include <thread>
#include <vector>

namespace fs = std::filesystem;

bool dissidia_mod_folder_is_nt(const std::string& folder);   // hooks_io.cpp
std::string dissidia_mods_dir();   // hooks_io.cpp
std::string dissidia_net_skins_dir();   // below
bool dissidia_retail_gate();       // hooks_io.cpp: PPSSPP-compatible mode, Extras off: no mod folders
const char* dissidia_fighter_name(int id);   // save_summary.cpp

namespace {

std::string lower(std::string s) {
    for (char& c : s) c = char(std::tolower((unsigned char)c));
    return s;
}

struct DlcState {
    bool built = false;
    bool any_folder = false;                       // a mod folder of kind "dlc" exists (on or off)
    std::map<std::string, std::string> files;      // lower-case file name -> host path, of the folders that are on
    // DLC files that a mod folder replaces with its own build (<folder>/install/dlc/<hash>.edat of every folder that is
    // on, e.g. Bartz's Dissidia 1 moves). Used only where the player has that DLC file (a DLC mod folder that is on, or
    // a memory stick copy); otherwise players without the DLC would get it and desync online.
    std::map<std::string, std::string> overrides;
    std::map<std::string, std::string> skins;      // the made-up DLC files of the skins that are on (skins.h), and the empty rows for online matches
    std::vector<dissidia_skins::Skin> worn;        // the installed skins as they were at start: what this run of the game offers
    std::map<std::string, std::string> net;        // the skins of the running online match (skin_share.cpp)
};
std::mutex g_mu;
DlcState g_st;

std::string read_text(const fs::path& p) {
    std::ifstream f(p, std::ios::binary);
    std::stringstream ss;
    ss << f.rdbuf();
    return ss.str();
}

bool json_has(const std::string& js, const char* key, const char* value) {   // "key": "value"
    const size_t k = js.find(std::string("\"") + key + "\"");
    if (k == std::string::npos) return false;
    size_t v = js.find(':', k);
    if (v == std::string::npos) return false;
    ++v;
    while (v < js.size() && std::isspace((unsigned char)js[v])) ++v;
    return js.compare(v, std::char_traits<char>::length(value) + 2, std::string("\"") + value + "\"") == 0;
}
bool json_off(const std::string& js) {
    const size_t k = js.find("\"enabled\"");
    if (k == std::string::npos) return false;
    size_t v = js.find(':', k);
    if (v == std::string::npos) return false;
    ++v;
    while (v < js.size() && std::isspace((unsigned char)js[v])) ++v;
    return js.compare(v, 5, "false") == 0;
}

// The skins that are on, as DLC files. A skin's first time takes about 0.1 s (its model gets the disc's travel): done right after an install, else here.
std::map<std::string, std::string> skin_files() {
    const std::string data = psp_path_to_host("disc0:/PSP_GAME/USRDIR/DATA");
    const auto disc = [&](const std::string& asset, dissidia_skins::Bytes* out) { return dissidia::read_asset(data, "", asset, out); };
    dissidia_skins::Bytes main;
    if (!disc("general_archive/main/main.bin", &main)) return {};
    return dissidia_skins::skins_dlc_files(dissidia_mods_dir(), dissidia_skins::retail_rows(dissidia::main_bin_objentry(main)), disc);
}

void build_state() {
    g_st = DlcState();
    g_st.built = true;
    if (dissidia_retail_gate()) return;
    const fs::path mods = fs::u8path(dissidia_mods_dir());
    std::error_code ec;
    dissidia_skins::skins_clean(dissidia_mods_dir());
    if (fs::is_directory(mods / dissidia_skins::kFolder, ec)) {
        g_st.worn = dissidia_skins::skins_list(dissidia_mods_dir());
        g_st.skins = skin_files();
        std::fprintf(stderr, "[SKINS] %zu file(s) of added skins\n", g_st.skins.size());
    }
    const auto net = dissidia_skins::skins_net_rows(dissidia_net_skins_dir());
    if (net.empty()) std::fprintf(stderr, "[SKINS] %s cannot be written: no skins online\n", dissidia_net_skins_dir().c_str());
    g_st.skins.insert(net.begin(), net.end());
    std::vector<fs::path> dirs;
    for (auto it = fs::directory_iterator(mods, ec); !ec && it != fs::directory_iterator(); it.increment(ec)) {
        std::error_code e2;
        const std::string n = it->path().filename().u8string();
        if (n.empty() || n[0] == '.' || n[0] == '_' || !it->is_directory(e2)) continue;
        dirs.push_back(it->path());
    }
    std::sort(dirs.begin(), dirs.end());
    std::stable_partition(dirs.begin(), dirs.end(), [](const fs::path& d) { return dissidia_mod_folder_is_nt(d.u8string()); });   // as in mod_roots
    for (const fs::path& d : dirs) {
        const std::string js = read_text(d / "mod.json");
        if (!js.empty() && !json_has(js, "kind", "dlc") && !json_off(js) && !ENV_HOT("PSPRECOMP_DLC_OVERRIDE_OLD")) {
            std::error_code e3;
            for (auto it = fs::directory_iterator(d / "install" / "dlc", e3); !e3 && it != fs::directory_iterator(); it.increment(e3)) {
                std::error_code e4;
                if (!it->is_regular_file(e4)) continue;
                if (g_st.overrides.emplace(lower(it->path().filename().u8string()), it->path().u8string()).second)
                    std::fprintf(stderr, "[DLC] mod folder %s replaces DLC file %s\n", d.filename().u8string().c_str(), it->path().filename().u8string().c_str());
            }
        }
        if (js.empty() || !json_has(js, "kind", "dlc")) continue;
        g_st.any_folder = true;
        if (json_off(js)) { std::fprintf(stderr, "[DLC] mod folder %s: off\n", d.filename().u8string().c_str()); continue; }
        int n = 0;
        for (auto it = fs::directory_iterator(d / "dlc", ec); !ec && it != fs::directory_iterator(); it.increment(ec)) {
            std::error_code e2;
            if (!it->is_regular_file(e2)) continue;
            g_st.files.emplace(lower(it->path().filename().u8string()), it->path().u8string());   // the first folder wins
            ++n;
        }
        ec.clear();
        std::fprintf(stderr, "[DLC] mod folder %s: on, %d file(s)\n", d.filename().u8string().c_str(), n);
    }
}

// Windows: ms0 comes from PSPRECOMP_MS0 / the install folder with backslashes (and maybe a trailing one), the game's path is appended with '/':
// compare both with one separator and no doubled ones, or no DLC file of a Windows install is found.
std::string norm_sep(std::string s) {
    for (char& c : s) if (c == '\\') c = '/';
    std::string o;
    for (char c : s) if (!(c == '/' && !o.empty() && o.back() == '/')) o += c;
    return o;
}

bool has_game_dir(const std::string& host, const std::string& ms0) {   // <ms0>/PSP/GAME/<x>/<file>
    if (host.size() <= ms0.size() + 10 || host.compare(0, ms0.size(), ms0) != 0) return false;
    const std::string rest = lower(host.substr(ms0.size()));
    return rest.rfind("/psp/game/", 0) == 0 && rest.find('/', 10) != std::string::npos;
}

std::string resolve_owned(const std::string& host, const std::string& ms0, size_t slash, const std::string& name);

// The path the game's open of `host` (made from ms0:/PSP/GAME/<id>/<hash>.edat) should use, or "" to keep it.
std::string remap_ms_path(const std::string& host) {
    if (host.size() < 6 || lower(host.substr(host.size() - 5)) != ".edat") return "";
    const std::string host_orig = host;
    const std::string nhost = norm_sep(host);
    std::string ms0 = norm_sep(psp_io_ms0_host_path());
    while (ms0.size() > 1 && ms0.back() == '/') ms0.pop_back();
    if (!has_game_dir(nhost, ms0)) return "";
    const size_t slash = host_orig.find_last_of("/\\");
    const std::string name = lower(host_orig.substr(slash + 1));
    std::string ov;
    {
        std::lock_guard<std::mutex> lk(g_mu);
        if (!g_st.built) build_state();
        if (const auto s = g_st.skins.find(name); s != g_st.skins.end()) return s->second;
        if (const auto s = g_st.net.find(name); s != g_st.net.end()) return s->second;
        if (const auto o = g_st.overrides.find(name); o != g_st.overrides.end()) ov = o->second;
    }
    const std::string base = resolve_owned(host, ms0, slash, name);
    if (ov.empty()) return base;
    std::error_code ec;
    const bool have = base.empty() ? fs::exists(fs::u8path(host), ec) : (base.find("/.dlc_off/") == std::string::npos && fs::exists(fs::u8path(base), ec));
    static bool noted = false;
    if (!have && !noted) { noted = true; std::fprintf(stderr, "[DLC] %s: this player has no such DLC file: the mod's replacement is not used\n", name.c_str()); }
    return have ? ov : base;
}

// Where the game's open of a DLC file goes without any mod's replacement: a DLC mod folder's copy, the player's own copy, or "" (the path as is).
std::string resolve_owned(const std::string& host, const std::string& ms0, size_t slash, const std::string& name) {
    std::lock_guard<std::mutex> lk(g_mu);
    const auto it = g_st.files.find(name);
    if (it != g_st.files.end()) return it->second;
    if (g_st.any_folder) {
        // a DLC mod exists but not this file: only what the player copied by hand stays visible while the mod is on
        if (g_st.files.empty()) return ms0 + "/PSP/GAME/.dlc_off/" + name;   // every DLC folder is off: none of the game's DLC
    }
    std::error_code ec;
    if (fs::exists(fs::u8path(host), ec)) return "";
    // the game asks for a lower-case name; PPSSPP's card has F6207479.EDAT
    for (auto d = fs::directory_iterator(fs::u8path(host.substr(0, slash)), ec); !ec && d != fs::directory_iterator(); d.increment(ec))
        if (lower(d->path().filename().u8string()) == name) return d->path().u8string();
    // the DLC folder of another region (ULES01505 with a US game): any folder under PSP/GAME that holds the file, by name without case
    ec.clear();
    for (auto g = fs::directory_iterator(fs::u8path(ms0 + "/PSP/GAME"), ec); !ec && g != fs::directory_iterator(); g.increment(ec)) {
        std::error_code e2;
        if (!g->is_directory(e2)) continue;
        for (auto d = fs::directory_iterator(g->path(), e2); !e2 && d != fs::directory_iterator(); d.increment(e2))
            if (lower(d->path().filename().u8string()) == name) return d->path().u8string();
    }
    return "";
}

// ---- Mods > Install DLC (from a folder / from a .zip) ---------------------------------------------------------------

struct Prog {
    std::mutex mu;
    std::atomic<bool> busy{false};
    unsigned revision = 0;
    std::string text;
    void set(const std::string& t) { std::lock_guard<std::mutex> lk(mu); text = t; ++revision; }
} g_prog;

std::string import_any(const std::string& src, const std::string& mods) {
    std::error_code ec;
    std::string folder = src, tmp, pack;
    if (fs::is_regular_file(fs::u8path(src), ec)) {
        // No check of the file name: Android's picker hands over a copy named ".picked/picked.archive"; extract() knows an archive by its content.
        tmp = mods + "/.dlc_unpack";
        fs::remove_all(fs::u8path(tmp), ec);
        g_prog.set("Unpacking the archive ...");
        const std::string err = psp_savearchive::extract(src, tmp, 4ull << 30, [last = 0ull](unsigned long long n) mutable {   // (a costume pack unpacks to about 1 GB)
            if (n - last >= 16u << 20) { last = n; g_prog.set("Unpacking the archive ... " + std::to_string(n >> 20) + " MB"); }
        });
        if (!err.empty()) { fs::remove_all(fs::u8path(tmp), ec); return "Not installed: " + err; }
        folder = tmp;
        pack = fs::u8path(src).stem().u8string();
        if (pack.empty() || pack == "picked") pack = "Costume pack";
    }
    g_prog.set("Copying the DLC files ...");
    const dissidia_dlc::Result r = dissidia_dlc::import_folder(folder, mods, pack, [](int k, int n) { g_prog.set("Installing skin " + std::to_string(k + 1) + " of " + std::to_string(n) + " ..."); });
    if (!tmp.empty()) fs::remove_all(fs::u8path(tmp), ec);
    if (r.text.find(" skin") != std::string::npos) { g_prog.set("Preparing the skins ..."); skin_files(); }
    return r.text;
}

bool start_import(const std::string& path) {
    bool expected = false;
    if (!g_prog.busy.compare_exchange_strong(expected, true)) return false;
    const std::string mods = dissidia_mods_dir();
    g_prog.set("Reading the DLC ...");
    std::thread([path, mods]() {
        std::string r;
        try { r = import_any(path, mods); }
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

// ---- Mods > Skins: the skins of the installed costume packs, by fighter (skins.h) -------------------------------------

std::vector<dissidia_skins::Skin> g_skins;   // settings thread
bool g_skins_read = false;
unsigned g_skins_rev = 0;                    // the import seen last
std::vector<uint8_t> g_skin_fighters;        // the groups

const std::vector<dissidia_skins::Skin>& skins_now() {
    unsigned rev; bool busy;
    import_status(&rev, &busy, nullptr);
    if (!g_skins_read || (!busy && rev != g_skins_rev)) { g_skins = dissidia_skins::skins_list(dissidia_mods_dir()); g_skins_read = true; g_skins_rev = rev; }
    return g_skins;
}
std::vector<std::string> skin_groups() {
    std::vector<std::string> v;
    g_skin_fighters.clear();
    for (const auto& s : skins_now()) if (g_skin_fighters.empty() || g_skin_fighters.back() != s.fighter) { g_skin_fighters.push_back(s.fighter); v.push_back(dissidia_fighter_name(s.fighter)); }
    return v;
}
std::vector<PspModPick> skin_items(size_t group) {
    std::vector<PspModPick> v;
    std::map<std::string, int> n;
    for (const auto& s : skins_now()) {
        if (group >= g_skin_fighters.size() || s.fighter != g_skin_fighters[group]) continue;
        PspModPick p;
        p.id = s.id; p.name = (s.pack.empty() ? std::string("Costume pack") : s.pack) + " " + std::to_string(++n[s.pack]); p.on = s.on();
        const std::string bad = s.on() ? dissidia_skins::skin_problem(s.id) : "";
        p.note = !bad.empty() ? "On, but it cannot be used: " + bad + ". The fighter keeps the usual look." : (s.on() ? "On: Player Select shows it as LOOK: DLC " + std::to_string(s.costume - 3) + " (Square) the next time the game starts. " : "Off. ") +
                 (s.assist ? "Also as an assist." : "As an assist the fighter keeps the usual look.") + " Up to 8 skins per fighter can be on.";
        v.push_back(std::move(p));
    }
    return v;
}
bool skin_pick_on(const std::string& id, bool on, std::string* why) { g_skins_read = false; return dissidia_skins::skin_set_on(dissidia_mods_dir(), id, on, why); }
bool skin_pick_remove(const std::string& id) { g_skins_read = false; return dissidia_skins::skin_delete(dissidia_mods_dir(), id); }
std::shared_ptr<const PspModPicture> skin_picture(const std::string& id) {
    const std::string b = read_text(fs::u8path(dissidia_mods_dir()) / dissidia_skins::kFolder / id / "face.gim");
    dissidia::GimImage g;
    if (b.empty() || !dissidia::gim_decode(reinterpret_cast<const uint8_t*>(b.data()), b.size(), 0, &g)) return nullptr;
    int x0 = g.w, y0 = g.h, x1 = 0, y1 = 0;   // without the empty border: a square around what is drawn
    for (int y = 0; y < g.h; y++) for (int x = 0; x < g.w; x++) if (g.rgba[size_t(y * g.w + x)] >> 24 > 40) { x0 = std::min(x0, x); x1 = std::max(x1, x + 1); y0 = std::min(y0, y); y1 = std::max(y1, y + 1); }
    if (x0 >= x1) return nullptr;
    const int n = std::max(x1 - x0, y1 - y0), left = (x0 + x1 - n) / 2, top = (y0 + y1 - n) / 2;
    auto p = std::make_shared<PspModPicture>();
    p->w = p->h = n; p->rgba.assign(size_t(n) * size_t(n) * 4, 0);
    for (int y = 0; y < n; y++) for (int x = 0; x < n; x++)
        if (const int sx = x + left, sy = y + top; sx >= 0 && sy >= 0 && sx < g.w && sy < g.h) std::memcpy(&p->rgba[size_t(y * n + x) * 4], &g.rgba[size_t(sy * g.w + sx)], 4);
    return p;
}

// The turning model of the selected skin, drawn on a thread of its own (a big model takes tens of milliseconds): the settings screen shows the
// newest finished picture. Never destroyed: the thread may still draw when the game quits.
struct Viewer {
    std::mutex mu;
    std::condition_variable cv;
    bool started = false, asked = false;
    std::string want, dir;
    double at = 0;
    int w = 0, h = 0;
    std::shared_ptr<const PspModPicture> last;
    std::string last_id;

    void run() {
        dissidia_skins::SkinView view;
        std::string have;
        bool ok = false, smooth = true;
        for (;;) {
            std::string id, folder; double t; int pw, ph;
            {
                std::unique_lock<std::mutex> lk(mu);
                if (!cv.wait_for(lk, std::chrono::seconds(5), [&] { return asked; })) {   // the page is closed: let go of the model
                    view = dissidia_skins::SkinView(); have.clear(); last = nullptr;
                    cv.wait(lk, [&] { return asked; });
                }
                asked = false; id = want; folder = dir; t = at; pw = w; ph = h;
            }
            if (id != have) {
                const std::string b = read_text(fs::u8path(folder) / id / "model.gmo");
                ok = view.load(std::vector<uint8_t>(b.begin(), b.end()));
                have = id;
            }
            if (!ok) continue;
            auto p = std::make_shared<PspModPicture>();
            const auto t0 = std::chrono::steady_clock::now();
            view.render(0.35f + float(t) * 0.6f, t, pw, ph, &p->rgba, smooth);   // once around in ten seconds
            if (std::chrono::steady_clock::now() - t0 > std::chrono::milliseconds(70)) smooth = false;   // a slow device: turning evenly matters more than clean edges
            p->w = pw; p->h = ph;
            std::lock_guard<std::mutex> lk(mu);
            last = std::move(p); last_id = id;
        }
    }
};
std::shared_ptr<const PspModPicture> skin_view(const std::string& id, double seconds, int w, int h) {
    static Viewer* const v = new Viewer;
    std::lock_guard<std::mutex> lk(v->mu);
    if (!v->started) { v->started = true; std::thread([] (Viewer* x) { x->run(); }, v).detach(); }
    if (seconds > 0.12) {   // (not while the cursor runs down the list)
        v->want = id; v->dir = (fs::u8path(dissidia_mods_dir()) / dissidia_skins::kFolder).u8string(); v->at = seconds; v->w = w; v->h = h; v->asked = true;
        v->cv.notify_one();
    }
    return v->last_id == id ? v->last : nullptr;
}

}  // namespace

// modzip_import.cpp: DLC files picked with Install a Mod
bool dissidia_dlc_import_start(const std::string& path) { return start_import(path); }
void dissidia_dlc_import_status(unsigned* revision, bool* busy, std::string* text) { import_status(revision, busy, text); }

std::string dissidia_net_skins_dir() { return dissidia_mods_dir() + "/.net_skins"; }
std::vector<dissidia_skins::Skin> dissidia_dlc_worn_skins() { std::lock_guard<std::mutex> lk(g_mu); return g_st.worn; }
void dissidia_dlc_net_files(std::map<std::string, std::string> files) { std::lock_guard<std::mutex> lk(g_mu); g_st.net = std::move(files); }
// hooks_io.cpp: the ms0 look-up of the game's open / stat
std::string dissidia_dlc_remap_ms(const std::string& host) { return remap_ms_path(host); }

// hooks_main.cpp: Settings > Mods > Install DLC (folder / zip)
void dissidia_dlc_register_installers() {
    static const PspModInstaller folder = {
        "Install DLC from a Folder",
        "Install the DLC\nChoose the folder with Dissidia 012's DLC files: PSP/GAME/ULUS10566 in a PPSSPP install or on a memory stick "
        "(files named like eac7bf53.edat). It becomes the mod Dissidia 012 DLC in the list. DLC skin mods go under Skins. Takes effect the next time the game starts.",
        "Choose the folder with the DLC files",
        "",
        start_import,
        import_status,
        1,
        nullptr, "Install DLC", "From a folder",
    };
    static const PspModInstaller zip = {
        "Install DLC from a Zip",
        "Install the DLC\nChoose a .zip of Dissidia 012's DLC files: the PSP/GAME/ULUS10566 folder of a PPSSPP install or memory stick "
        "(files named like eac7bf53.edat). It becomes the mod Dissidia 012 DLC in the list. DLC skin mods go under Skins. Takes effect the next time the game starts.",
        "Choose a .zip of the DLC",
        ".zip",
        start_import,
        import_status,
        2,
        nullptr, "Install DLC", "From a .zip file",
    };
    psp_settings_add_mod_installer(zip);
    psp_settings_add_mod_installer(folder);
    static const PspModPicks skins = {
        "Skins",
        "Skins\nInstall costume packs made for the PSP game (.zip), look at each skin and choose which ones are on: up to 8 per fighter, beside the "
        "fighter's own costumes. Looks only.",
        "Fighter", skin_groups, skin_items, skin_pick_on, skin_pick_remove, skin_picture, skin_view,
        "Install a Skin Pack",
        "Install a skin pack\nChoose the .zip of a costume pack made for the PSP game (files named like eac7bf53.edat inside). A big pack "
        "takes about a minute and its size again in free space. New skins are on while there is room.",
        start_import,
    };
    psp_settings_set_mod_picks(skins);
    // PSPRECOMP_DLC_IMPORT=<folder or .zip> (tests, scripts): install it at start the way the menu does, print the result and quit
    if (const char* p = ENV_HOT("PSPRECOMP_DLC_IMPORT")) {
        if (p[0] && start_import(p)) {
            while (g_prog.busy.load()) std::this_thread::sleep_for(std::chrono::milliseconds(50));
            std::string t;
            import_status(nullptr, nullptr, &t);
            std::fprintf(stderr, "[DLC_IMPORT] result: %s\n", t.c_str());
            std::fflush(stderr);
            std::_Exit(t.rfind("Installed", 0) == 0 ? 0 : 1);
        }
    }
}
