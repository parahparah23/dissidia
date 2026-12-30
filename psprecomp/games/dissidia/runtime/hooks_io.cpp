#include "psp_startup.h"
#include "psp_env_hot.h"
// games/dissidia/runtime/hooks_io.cpp — loose-file mods (PSPRECOMP_MODS).
//
// Installs the PspIoPolicy overlay-read seam (runtime/include/hle/psp_hle_io.h)
// so files dropped in <mods>/<asset path> replace entries of
// DATA/PACKAGE.BIN without rebuilding the ISO. Logic lives in package_mods.cpp.
//
// Why the IO level and not the EBOOT's lookup (FUN_08883538 -> 0x08883D0C): the game reads all of PACKAGE_INFO.BIN into
// guest memory at boot, then seeks/reads PACKAGE.BIN by (sector * 2048, size) from that index. Patching those bytes
// therefore patches every consumer of size/offset without knowing the engine's data structures.

#include "model_anims.h"
#include "package_mods.h"
#include "nt_scenes.h"
#include "scene_share.h"
#include "ability_merge.h"
#include "extras_merge.h"
#include "roster_max.h"
#include "voice_merge.h"
#include "psp_quit.h"
#include "psp_platform.h"
#include "psp_readahead.h"
#include "psp_settings.h"
#include "psp_model_lod.h"
#include "psp_draw_variant.h"
#include "psp_texpacks.h"
#include "texpack_download.h"
#include "hle/psp_hle_io.h"
#include "hle/psp_hle_adhoc.h"
#include "psp_fx_shader.h"
#include "psp_tex_pack.h"

#include <algorithm>
#include <atomic>
#include <cstring>
#include <functional>
#include <cctype>
#include <chrono>
#include <cstdio>
#include <mutex>
#include <utility>
#include <vector>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <sstream>
#include <set>
#include <map>
#include <iterator>
#include <string>
#include <unistd.h>
#include <dirent.h>
#include <sys/stat.h>

// roster.cpp: in-flight data patches of the overlay blobs (extra roster slots).
extern uint8_t* g_dbg_rdram;   // runtime/src/psp_ge.cpp (guest memory base once the GE thread started)
extern void psp_dump_func_ring(const char* tag);
extern bool dissidia_roster_enabled();
extern int dissidia_roster_overlay_of(const char* lower_path);
extern void dissidia_roster_patch_overlay(int mod, int64_t off, uint32_t size, uint8_t* dest);
std::string dissidia_mods_dir();
std::vector<std::string> dissidia_mod_roots();
const std::string& dissidia_nt_merged_dir();
// xdelta_mods.cpp: installed xdelta (ISO patch) mods
bool dissidia_xmod_folder_usable(const std::string& folder_dir, bool say);
std::string dissidia_xmod_overlay_file(int ovl);
std::string dissidia_xmod_package_tail();
std::string dissidia_xmod_usrdir_file(const std::string& rel_upper);
void dissidia_xmod_tail_read(uint64_t tail_off, uint32_t size, uint32_t addr);
uint8_t* dissidia_xmod_rdram();
std::set<std::string> dissidia_side_models(uint8_t* rd, uint32_t side, bool fighter_only = false);   // player_models.cpp
bool dissidia_model_served_retail(uint8_t* rd, const std::string& name);
uint64_t g_tail_start = 0;   // PACKAGE.BIN offset where an xdelta mod's appended data starts (0 = none)
extern uint32_t dissidia_model_budget_request(uint32_t bytes);
extern uint32_t dissidia_model_budget();
extern uint32_t dissidia_net_packs_biggest_obj();   // net_packs.cpp

void dissidia_xdelta_register_installer();   // xdelta_import.cpp
void dissidia_dlc_register_installers();
void dissidia_player_models_register();   // player_models.cpp: Settings > Mods > HD Models: Player Only
bool dissidia_player_models_on();
void dissidia_player_models_set_retail(const std::vector<dissidia::Override>& ovs);     // dlc_mod.cpp: Settings > Mods > Install DLC
void dissidia_transfer_register();           // mod_transfer.cpp: Settings > Mods > Share Mods
void dissidia_modzip_register_installers();  // modzip_import.cpp: Settings > Mods > Install Mod (.zip / folder)
std::string dissidia_dlc_remap_ms(const std::string& host);   // dlc_mod.cpp: the game's DLC files (ms0:/PSP/GAME/<id>/<hash>.edat)

uint32_t g_mods_fp_all = 0, g_mods_fp_named = 0;   // the mods fingerprint (logged at every online battle start: comm_battle.cpp)
void dissidia_mods_fingerprint(uint32_t* all, uint32_t* named) { *all = g_mods_fp_all; *named = g_mods_fp_named; }

namespace {

enum { TAG_NONE = 0, TAG_INDEX = 1, TAG_PACKAGE = 2, TAG_OVL_BASE = 10 };   // TAG_OVL_BASE + roster module id


dissidia::PackageMods g_mods;
std::recursive_mutex g_mods_mu;   // g_mods can change while the game runs (net_packs.cpp adds a pack received online)
std::atomic<bool> g_lazy_on{false};   // g_mods has lazy model files (dissidia_mods_bind_entry)
bool g_net_possible = false;      // packs may arrive online: keep PACKAGE.BIN tagged even with no mods (dissidia_mods_net_possible)
bool g_built = false;
bool g_active = false;
int g_trace_left = 0;
uint32_t g_index_capacity = dissidia::kIndexBufferBytes;   // raised by hooks_index.cpp once its hooks are installed

// ---- In-flight asset patches ------------------------------------------------
// A game module can edit one retail PACKAGE.BIN entry as the game reads it (dissidia_add_asset_patch): the entry is
// read once, the edit applied, and every PACKAGE.BIN read overlapping the entry gets the edited bytes. An entry a
// loose-file mod replaces is left alone (the mod wins).
struct AssetPatch {
    std::string asset;
    std::function<bool(std::vector<uint8_t>&)> edit;
    std::function<bool()> when;   // asked at every read (empty = always)
    bool match = false;       // of an online match (dissidia_nt_match_serve), taken out after it
    int state = 0;            // 0 not prepared, 2 found, 1 ready, -1 unavailable
    uint64_t off = 0;
    uint32_t size = 0;
    std::vector<uint8_t> bytes;
};
std::vector<AssetPatch>& asset_patches() { static std::vector<AssetPatch> v; return v; }
std::string g_data_dir;       // host folder of PACKAGE.BIN (set when the game first opens it)

void find_patch(AssetPatch& p) {
    p.state = -1;
    if (g_data_dir.empty()) return;
    for (const auto& o : g_mods.overrides())
        if (o.asset == dissidia::normalize_asset_path(p.asset)) { std::fprintf(stderr, "[MODS] %s is replaced by a mod: built-in edit skipped\n", p.asset.c_str()); return; }
    if (dissidia::asset_location(g_data_dir, p.asset, &p.off, &p.size)) p.state = 2;
}
void prepare_patch(AssetPatch& p) {   // the entry is read and edited when the game first reads some of it
    p.state = -1;
    if (!dissidia::read_asset(g_data_dir, "", p.asset, &p.bytes) || p.bytes.size() != p.size) return;
    if (!p.edit(p.bytes)) { std::fprintf(stderr, "[MODS] built-in edit of %s did not apply\n", p.asset.c_str()); return; }
    p.state = 1;
}

void apply_asset_patches(int64_t off, uint32_t n, uint8_t* dest) {
    for (AssetPatch& p : asset_patches()) {
        if (p.state == 0) find_patch(p);
        if (p.state <= 0) continue;
        const int64_t a = std::max<int64_t>(off, (int64_t)p.off), b = std::min<int64_t>(off + n, (int64_t)(p.off + p.size));
        if (a >= b || (p.when && !p.when())) continue;
        if (p.state == 2) prepare_patch(p);
        if (p.state == 1) std::memcpy(dest + (a - off), p.bytes.data() + (a - (int64_t)p.off), size_t(b - a));
    }
}

// ---- NT intro and victory scenes (nt_scenes.h) ------------------------------
std::map<std::string, std::string> g_scene_rigs;            // fighter code -> its .scenes file; empty = off or no such model
std::map<std::string, std::string> g_scene_own;             // ... of all this copy has, also while the setting is off
std::map<std::string, dissidia::SceneSpan> g_scene_spans;   // a mod's file -> what is served in place of its own bytes
std::string scene_code(const std::string& asset) {          // "obj/p_eht200_1p.gmo", "obj/p_eht200.objx" -> "eht200"; "" = no fighter file
    if (asset.compare(0, 6, "obj/p_") != 0) return {};
    const size_t e = asset.find_first_of("_.", 6);
    const std::string end = e == std::string::npos ? "" : asset.substr(e);
    return end == ".objx" || (end.size() == 7 && end.compare(2, 5, "p.gmo") == 0) ? asset.substr(6, e - 6) : std::string();
}
std::set<std::string> g_scene_models;                       // the models that carry NT's motions ("obj/p_eht200_1p.gmo")
std::set<std::string> g_scene_retail;                       // ... whose retail version (HD Models: Player Only) carries them too
// The camera belongs to the fighter, the motions to each costume's model: NT's are used when every fighter of that code in the battle
// has them, so none is filmed with the other game's camera (a DLC costume).
// Online only what the match agreed on: a pose of one copy's own moves the body's position (actor +0x110), and the copies differ.
bool g_scene_match = false;                                 // from an online match's decision to its end
std::map<std::string, float> g_scene_agreed;                // a model whose scenes every player has -> how long its intro goes on
bool scene_agreed(const std::string& code) {
    for (const auto& [asset, until] : g_scene_agreed) if (scene_code(asset) == code) return true;
    return false;
}
bool scene_fits(const std::string& code) {
    if (g_scene_match && !scene_agreed(code)) return false;
    uint8_t* rd = dissidia_xmod_rdram();
    if (!rd) return true;
    for (uint32_t side : {0u, 1u})
        for (const std::string& n : dissidia_side_models(rd, side)) {
            const std::string a = dissidia::normalize_asset_path("obj/" + n + ".gmo");
            if (scene_code(a) == code && (!(dissidia_model_served_retail(rd, n) ? g_scene_retail : g_scene_models).count(a) || (g_scene_match && !g_scene_agreed.count(a)))) return false;
        }
    return true;
}
// Online a fighter model that the match has not agreed on (switched off, refused, a teammate's, a CPU's or a later one's) gets the disc's bones: the game
// keeps things for every bone in the state that all copies must share.
void plain_file_read(const dissidia::Override& o, int64_t off, uint32_t n, uint8_t* dest) {
    if (o.asset.back() != 'o' || scene_code(o.asset).empty() || !(g_scene_match || psp_adhoc_in_session()) || g_scene_agreed.count(o.asset)) return;
    static std::map<std::string, std::map<uint32_t, uint32_t>> have;   // file -> the words to change
    auto [it, fresh] = have.try_emplace(o.file);
    if (fresh) {
        std::ifstream f(std::filesystem::u8path(o.file), std::ios::binary);
        const std::vector<uint8_t> own{std::istreambuf_iterator<char>(f), {}};
        std::vector<uint8_t> disc;
        std::string why = "not on the disc";
        if (dissidia::read_asset(g_data_dir, "", o.asset, &disc)) it->second = dissidia::nt_plain_words(own, disc, &why);
        if (!it->second.empty() || !why.empty()) std::fprintf(stderr, "[NTSCENES] %s: %s\n", o.asset.c_str(), why.empty() ? "the disc's bones for this match" : ("its bones stay as they are (" + why + ")").c_str());
    }
    for (auto w = it->second.lower_bound(uint32_t(std::max<int64_t>(0, off - int64_t(o.start) - 3))); w != it->second.end(); ++w) {
        const int64_t at = int64_t(o.start) + w->first - off;
        if (at >= int64_t(n)) break;
        for (int i = 0; i < 4; i++) if (at + i >= 0 && at + i < int64_t(n)) dest[at + i] = uint8_t(w->second >> (8 * i));
    }
}
void scene_file_read(const dissidia::Override& o, int64_t off, uint32_t n, uint8_t* dest) {
    const std::string code = scene_code(o.asset);
    const auto rig = g_scene_rigs.find(code);
    if (rig == g_scene_rigs.end() || !scene_fits(code)) return;
    auto [it, fresh] = g_scene_spans.try_emplace(o.file);
    if (fresh) {
        if (o.asset.back() == 'o') it->second = dissidia::nt_scene_motions(o.file);
        else {                                              // another mod's moveset: the camera rig in it
            auto all = [](const std::string& f) { std::ifstream s(f, std::ios::binary); return std::vector<uint8_t>(std::istreambuf_iterator<char>(s), {}); };
            const std::vector<uint8_t> nt = all(rig->second);
            uint32_t at = 0, size = 0;
            if (dissidia::nt_scene_rig_at(all(o.file), &at, &size) && nt.size() <= size) it->second = {at, nt};
        }
        std::fprintf(stderr, "[NTSCENES] %s: %s\n", o.asset.c_str(), it->second.bytes.empty() ? "no NT scenes in it" : "NT scenes");
    }
    const int64_t s0 = (int64_t)(o.start + it->second.at), a = std::max(off, s0), b = std::min(off + (int64_t)n, s0 + (int64_t)it->second.bytes.size());
    if (a < b) std::memcpy(dest + (a - off), it->second.bytes.data() + (a - s0), size_t(b - a));
}

bool voice_jp_on();
std::map<std::string, dissidia::NtShots> g_scene_shots;      // fighter code -> NT's intro camera
void scene_patch(const std::string& code, const std::string& file, bool match) {   // 012's own moveset: the camera rig in it
    AssetPatch p;
    p.asset = "obj/p_" + code + ".objx"; p.match = match;
    p.edit = [file](std::vector<uint8_t>& d) {
        std::ifstream s(file, std::ios::binary);
        const std::vector<uint8_t> nt(std::istreambuf_iterator<char>(s), {});
        uint32_t at = 0, size = 0;
        if (nt.empty() || !dissidia::nt_scene_rig_at(d, &at, &size) || nt.size() > size) return false;
        std::copy(nt.begin(), nt.end(), d.begin() + at);
        return true;
    };
    p.when = [code] { return scene_fits(code); };
    asset_patches().push_back(std::move(p));
}
bool g_scenes_on = false;
// ---- of an online match (scene_share.cpp) ----
std::vector<std::string> g_match_models, g_match_codes;     // served from another player's data now

}  // namespace
/// NT's intro camera of a side's fighter (0 the player's); null: none, or 012's scenes are on.
const dissidia::NtShots* dissidia_nt_shots(uint32_t side) {
    uint8_t* rd = dissidia_xmod_rdram();
    if (!rd || g_scene_shots.empty()) return nullptr;
    for (const std::string& n : dissidia_side_models(rd, side, true)) {
        const std::string code = scene_code(dissidia::normalize_asset_path("obj/" + n + ".gmo"));
        if (const auto it = g_scene_shots.find(code); it != g_scene_shots.end() && scene_fits(code)) return &it->second;
    }
    return nullptr;
}
/// NT's sounds of a side's fighter, while NT's scenes are on for him; null: none. Not online: there 012's line stays, the other player may have no NT.
const dissidia::NtSounds* dissidia_nt_sounds(uint32_t side) {
    uint8_t* rd = dissidia_xmod_rdram();
    if (!rd || g_scene_match || !dissidia_nt_shots(side)) return nullptr;
    static std::map<std::string, dissidia::NtSounds> have;      // read when the fighter's scene is first asked for, a few MB each
    for (const std::string& n : dissidia_side_models(rd, side, true)) {
        const std::string code = scene_code(dissidia::normalize_asset_path("obj/" + n + ".gmo"));
        const auto rig = g_scene_rigs.find(code);
        if (rig == g_scene_rigs.end()) continue;
        auto it = have.find(code);
        if (it == have.end()) {
            if (have.size() >= 4) have.clear();
            std::ifstream f(std::filesystem::path(rig->second).replace_extension(".sounds"), std::ios::binary);
            it = have.emplace(code, dissidia::nt_scene_sounds({std::istreambuf_iterator<char>(f), {}}, voice_jp_on() ? 2u : 1u)).first;
            if (!it->second.cues.empty()) std::fprintf(stderr, "[NTSCENES] %s: %zu NT sounds\n", code.c_str(), it->second.cues.size());
        }
        return it->second.cues.empty() ? nullptr : &it->second;
    }
    return nullptr;
}
namespace {

// ---- Load trace -------------------------------------------------------------
// Always on and cheap: the last 32 PACKAGE.BIN reads (time, offset, size, index entry crc, mod asset if a loose file)
// are kept in a ring and printed when the game quits, so a load that never finishes can be traced (quit from the
// settings menu). A short override read is logged when it happens. PSPRECOMP_LOAD_TRACE=0 turns it off.
struct LoadRec {
    int64_t t_ms = 0;
    int64_t off = 0;
    uint32_t size = 0, got = 0, crc = 0;
    const dissidia::Override* ov = nullptr;
    bool served = false;   // served (partly) from a loose file
};
std::mutex g_lt_mu;
LoadRec g_lt[32];
uint64_t g_lt_total = 0;
int64_t g_lt_t0 = 0;
bool g_lt_on = true;
std::vector<std::pair<uint32_t, uint32_t>> g_by_sector;   // (sector, crc) of the patched index, by sector
int g_short_logs = 0;

int64_t lt_now_ms() {
    return std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now().time_since_epoch()).count();
}
uint32_t crc_at(int64_t off) {   // the index entry whose sectors contain `off` (caller holds g_lt_mu)
    if (g_by_sector.empty()) {
        dissidia::PackageIndex idx;
        std::string err;
        const auto& raw = g_mods.patched_index();
        if (raw.empty() || !idx.parse(raw.data(), raw.size(), &err)) return 0;
        g_by_sector.reserve(idx.entries.size());
        for (const auto& e : idx.entries) g_by_sector.emplace_back(e.sector, e.crc);
        std::sort(g_by_sector.begin(), g_by_sector.end());
    }
    const uint32_t sec = uint32_t(off / dissidia::kSectorSize);
    auto it = std::upper_bound(g_by_sector.begin(), g_by_sector.end(), std::make_pair(sec, 0xFFFFFFFFu));
    if (it == g_by_sector.begin()) return 0;
    return std::prev(it)->second;
}
const dissidia::Override* override_at(int64_t off, uint32_t size) {
    for (const auto& o : g_mods.overrides())
        if ((uint64_t)off < o.start + o.span && (uint64_t)off + size > o.start) return &o;
    return nullptr;
}
void load_trace_note(int64_t off, uint32_t size, uint32_t got, bool served) {
    if (!g_lt_on) return;
    std::lock_guard<std::mutex> lk(g_lt_mu);
    const int64_t t = lt_now_ms();
    if (!g_lt_t0) g_lt_t0 = t;
    LoadRec& r = g_lt[g_lt_total % 32];
    r = LoadRec{};
    r.t_ms = t; r.off = off; r.size = size; r.got = got; r.served = served;
    r.crc = crc_at(off);
    r.ov = served ? override_at(off, size) : nullptr;
    g_lt_total++;
    if (served && got < size && g_short_logs < 20) {
        g_short_logs++;
        std::fprintf(stderr, "[LOAD] short read from a mod file: asked %u B at 0x%llX, got %u B (%s)\n", size,
                     (unsigned long long)off, got, r.ov ? r.ov->file.c_str() : "?");
    }
}
void load_trace_dump() {
    if (!g_lt_on) return;
    std::lock_guard<std::mutex> lk(g_lt_mu);
    if (!g_lt_total) return;
    const int64_t now = lt_now_ms();
    const uint64_t n = std::min<uint64_t>(g_lt_total, 32);
    std::fprintf(stderr, "[LOAD] last %llu of %llu PACKAGE.BIN reads (newest last; the game quit %.1f s after the last one):\n",
                 (unsigned long long)n, (unsigned long long)g_lt_total,
                 (now - g_lt[(g_lt_total - 1) % 32].t_ms) / 1000.0);
    for (uint64_t i = g_lt_total - n; i < g_lt_total; i++) {
        const LoadRec& r = g_lt[i % 32];
        std::fprintf(stderr, "[LOAD]   t=%8.2fs  off=0x%09llX  size=%8u  crc=%08X  %s%s\n", (r.t_ms - g_lt_t0) / 1000.0,
                     (unsigned long long)r.off, r.size, r.crc,
                     r.served ? (r.ov ? ("MOD " + r.ov->asset).c_str() : "MOD") : "retail",
                     r.served && r.got < r.size ? "  SHORT" : "");
    }
}

bool ends_with_nocase(const std::string& s, const char* suf) {
    size_t n = std::char_traits<char>::length(suf);
    if (s.size() < n) return false;
    for (size_t i = 0; i < n; i++)
        if (std::tolower((unsigned char)s[s.size() - n + i]) != suf[i]) return false;
    return true;
}

// PPSSPP-compatible mode with Extras off (retail mode, docs/multiplayer.md): the other player runs the retail or
// identically ISO-patched game, so no runtime gameplay mod may change this copy's simulation (mod folders, loose
// overrides, Bartz Dissidia 1 moves, DLC and online packs are left out). Kept: ISO patch (xdelta) mods, texture packs,
// the Japanese voice pack.
//
// Decided once at start; sceNetAdhocInit refuses a retail session if a gameplay mod was loaded anyway (mode switched
// this run; needs a restart). PSPRECOMP_RETAIL_MODS=1 keeps mods (tests only).
bool retail_gate() {
    static const bool g = [] {
        const char* k = ENV_HOT("PSPRECOMP_RETAIL_MODS");
        if (k && k[0] == '1') return false;
        const bool r = psp_adhoc_retail_configured();
        if (r) std::fprintf(stderr, "[MODS] PPSSPP-compatible mode (Extras off): our gameplay mods are off in this run (ISO patch (xdelta) mods, texture packs and voices stay)\n");
        return r;
    }();
    return g;
}
std::atomic<bool> g_gameplay_loaded{false};

std::string mods_dir() {
    if (const char* e = ENV_HOT("PSPRECOMP_MODS")) return e;
    std::string ms0 = psp_io_ms0_host_path();
    while (ms0.size() > 1 && ms0.back() == '/') ms0.pop_back();
    size_t slash = ms0.find_last_of('/');
    std::string parent = slash == std::string::npos ? "." : ms0.substr(0, slash);
    return parent + "/mods";
}

// Installed mod folders: <mods>/<folder>/mod.json + <folder>/install/ with files at their game paths (obj/...,
// textures/..., by_crc/...). Unless mod.json says "enabled": false, install/ is one more mods root and its textures/
// joins the texture pack. The settings Mods page toggles them (applies at next start). Loose files in <mods> win over a
// folder's.
bool mod_json_off(const std::string& path) {
    std::ifstream f(path, std::ios::binary);
    if (!f) return false;
    const std::string js((std::istreambuf_iterator<char>(f)), std::istreambuf_iterator<char>());
    const size_t k = js.find("\"enabled\"");
    if (k == std::string::npos) return false;
    size_t v = js.find(':', k);
    if (v == std::string::npos) return false;
    ++v;
    while (v < js.size() && std::isspace((unsigned char)js[v])) ++v;
    return js.compare(v, 5, "false") == 0;
}
// A model built from the player's own Dissidia NT (tools/nt_mod.py): its files win over every other mod's.
bool mod_json_is_nt(const std::string& path) {
    std::ifstream f(path, std::ios::binary);
    const std::string js((std::istreambuf_iterator<char>(f)), std::istreambuf_iterator<char>());
    return js.find("from your own NT install") != std::string::npos;
}
// While the game starts, the installed mods do not change (switches apply at the next start, received mods are in place before the first look), and
// many places ask the same things. A look costs about a millisecond on Android's shared storage, so each is answered from memory until the index is
// built. PSPRECOMP_MODS_START_OLD=1: always ask the disk.
bool start_old() { static const bool o = ENV_HOT("PSPRECOMP_MODS_START_OLD") != nullptr; return o; }
std::atomic<bool> g_starting{true};
std::recursive_mutex g_start_mu;
template <class K, class V, class F> V start_memo(std::map<K, V>& m, const K& k, F&& f) {
    if (!g_starting.load() || start_old()) return f();
    std::lock_guard<std::recursive_mutex> l(g_start_mu);
    auto it = m.find(k);
    if (it == m.end()) it = m.emplace(k, f()).first;
    return it->second;
}
bool nt_root(const std::string& install) {   // <folder>/install
    static std::map<std::string, bool> m;
    return install.size() > 8 && start_memo(m, install, [&] { return mod_json_is_nt(install.substr(0, install.size() - 8) + "/mod.json"); });
}
// An ISO patch mod folder (mod.json "kind": "xdelta"): the patched disc itself, the one thing retail (PPSSPP-compatible) mode keeps.
bool mod_json_is_xdelta(const std::string& path) {
    std::ifstream f(path, std::ios::binary);
    if (!f) return false;
    const std::string js((std::istreambuf_iterator<char>(f)), std::istreambuf_iterator<char>());
    const size_t k = js.find("\"kind\"");
    if (k == std::string::npos) return false;
    const size_t q = js.find("\"xdelta\"", k), nl = js.find('\n', k);
    return q != std::string::npos && (nl == std::string::npos || q < nl);
}
std::vector<std::string> mod_roots_scan() {
    const bool retail = retail_gate();   // retail: only ISO patch (xdelta) folders
    static bool logged = false;            // asked from several places at start: say which folders are off once
    const bool say = !logged;
    logged = true;
    std::vector<std::string> out;
    const std::string dir = mods_dir();
    DIR* d = ::opendir(dir.c_str());
    if (!d) return out;
    std::vector<std::string> names;
    while (dirent* e = ::readdir(d)) {
        const std::string n = e->d_name;
        if (n.empty() || n[0] == '.' || n[0] == '_') continue;
        names.push_back(n);
    }
    ::closedir(d);
    std::sort(names.begin(), names.end());
    struct stat st;
    for (const std::string& n : names) {
        const std::string root = dir + "/" + n;
        if (::stat((root + "/mod.json").c_str(), &st) != 0 || ::stat((root + "/install").c_str(), &st) != 0 || !S_ISDIR(st.st_mode)) continue;
        if (retail && !mod_json_is_xdelta(root + "/mod.json")) { if (say) std::fprintf(stderr, "[MODS] mod folder %s: off (PPSSPP-compatible mode keeps only ISO patch mods)\n", n.c_str()); continue; }
        if (mod_json_off(root + "/mod.json")) { if (say) std::fprintf(stderr, "[MODS] mod folder %s: off\n", n.c_str()); continue; }
        if (!dissidia_xmod_folder_usable(root, say)) continue;   // an xdelta mod whose code is not in this build
        out.push_back(root + "/install");
    }
    std::stable_partition(out.begin(), out.end(), nt_root);
    return out;
}
bool is_dir(const std::string& d);
// A mod with NT's animations and no NT models (nt_mod.py --animations).
bool mod_json_animations_only(const std::string& path) {
    std::ifstream f(path, std::ios::binary);
    const std::string js((std::istreambuf_iterator<char>(f)), std::istreambuf_iterator<char>());
    return js.find("\"animations_only\"") != std::string::npos;
}
// <mod>/scenes/obj/ of an NT mod: 012's own models with NT's motions (tools/ntmod/build.py write_scenes), for NT's scenes while an NT model's mod is
// off, or of a mod that has only these.
std::vector<std::string> scene_roots_off() {
    std::vector<std::string> out;
    std::error_code ec;
    if (retail_gate()) return out;
    for (auto it = std::filesystem::directory_iterator(mods_dir(), ec); !ec && it != std::filesystem::directory_iterator(); it.increment(ec)) {
        const std::string n = it->path().filename().u8string(), root = mods_dir() + "/" + n;
        if (n.empty() || n[0] == '.' || n[0] == '_' || !is_dir(root + "/scenes/obj")) continue;
        const std::string mj = root + "/mod.json";
        if (mod_json_is_nt(mj) && mod_json_off(mj) != mod_json_animations_only(mj)) out.push_back(root + "/scenes");
    }
    std::sort(out.begin(), out.end());
    return out;
}
std::vector<std::string> mod_roots() {
    static std::map<int, std::vector<std::string>> m;
    return start_memo(m, 0, mod_roots_scan);
}

// Voice language (settings "Voice", PSPRECOMP_VOICE=en|jp). `jp` serves the Japanese voice pack that tools/jp_audio.py
// extracted: archive entries from <workdir>/voice_jp (loose files, scanned after the mods) and movies from
// <workdir>/movie_jp.
bool voice_jp_on() {
    const char* e = ENV_HOT("PSPRECOMP_VOICE");
    return e && (e[0] == 'j' || e[0] == 'J');
}
std::string work_parent() {
    std::string ms0 = psp_io_ms0_host_path();
    while (ms0.size() > 1 && ms0.back() == '/') ms0.pop_back();
    size_t slash = ms0.find_last_of('/');
    return slash == std::string::npos ? "." : ms0.substr(0, slash);
}
bool is_dir(const std::string& d) { struct stat st; return ::stat(d.c_str(), &st) == 0 && S_ISDIR(st.st_mode); }
bool is_file(const std::string& p) { struct stat st; return ::stat(p.c_str(), &st) == 0 && S_ISREG(st.st_mode); }

// DATA/MOVIE/X.PMF of the disc -> movie_jp/X.PMF when the voice is Japanese and that file exists
// A disc file under PSP_GAME/USRDIR that an xdelta mod that is on replaces: its patched overlay (code/OVL_*_APP.ELF) or
// another changed file (<mod>/usrdir/<PATH>). PACKAGE.BIN / PACKAGE_INFO.BIN are never replaced whole.
std::string xmod_disc_path(const std::string& host) {
    std::string up = host;
    for (char& c : up) c = (char)std::toupper((unsigned char)c);
    const size_t u = up.rfind("/USRDIR/");
    if (u == std::string::npos) return "";
    const std::string rel = up.substr(u + 8);
    if (rel == "DATA/PACKAGE.BIN" || rel == "DATA/PACKAGE_INFO.BIN") return "";
    if (rel == "DATA/OVL_BATTLE_APP.ELF") return dissidia_xmod_overlay_file(1);
    if (rel == "DATA/OVL_MENU_APP.ELF") return dissidia_xmod_overlay_file(2);
    if (rel == "DATA/OVL_EXTRA_APP.ELF") return dissidia_xmod_overlay_file(3);
    return dissidia_xmod_usrdir_file(rel);
}

std::string remap_disc_path(const std::string& host) {
    {
        std::string x = xmod_disc_path(host);
        if (!x.empty()) {
            static int said = 0;
            if (said++ < 16) std::fprintf(stderr, "[XMOD] %s -> %s\n", host.c_str(), x.c_str());
            return x;
        }
    }
    if (!voice_jp_on() || !ends_with_nocase(host, ".pmf")) return "";
    const size_t slash = host.find_last_of('/');
    if (slash == std::string::npos) return "";
    std::string dirpart = host.substr(0, slash);
    for (char& c : dirpart) c = (char)std::tolower((unsigned char)c);
    if (dirpart.size() < 11 || dirpart.compare(dirpart.size() - 11, 11, "/data/movie") != 0) return "";
    std::string other = work_parent() + "/movie_jp/" + host.substr(slash + 1);
    struct stat st;
    return ::stat(other.c_str(), &st) == 0 && S_ISREG(st.st_mode) ? other : "";
}

// ---- Mods that lie loose in the mods folder: which files are whose -------------------------------------------------
// A moves mod for a retail character (retail_moves.txt, e.g. Bartz's Dissidia (2008) moves) installs its files loose in
// the mods folder. Its line names them ("files=a;b;..."; older installs: the shipped list below). Switched off, they
// are left out; roster.cpp gives its ability ids inert placeholder records, so a save that learnt or equipped them
// keeps them for later.
struct MovesMod { std::string folder, name; bool on = true; std::vector<std::string> files; };
std::vector<MovesMod> moves_mods(const std::string& dir) {
    std::vector<MovesMod> out;
    std::ifstream f(dir + "/retail_moves.txt");
    std::string line;
    while (std::getline(f, line)) {
        MovesMod m;
        if (line.compare(0, 6, "#off# ") == 0) { m.on = false; line = line.substr(6); }
        else if (line.empty() || line[0] == '#') continue;
        std::istringstream is(line);
        std::string tok;
        if (!(is >> m.folder)) continue;
        while (is >> tok) {
            if (tok.compare(0, 3, "nm=") == 0) { m.name = tok.substr(3); for (char& c : m.name) if (c == '_') c = ' '; }
            else if (tok.compare(0, 6, "files=") == 0)
                for (size_t a = 6; a < tok.size();) {
                    size_t b = tok.find(';', a);
                    if (b == std::string::npos) b = tok.size();
                    if (b > a) m.files.push_back(dissidia::normalize_asset_path(tok.substr(a, b - a)));
                    a = b + 1;
                }
        }
        if (m.files.empty() && m.folder == "bartz-dff")   // installs before the files= field (games/dissidia/d1_moves/manifest.json)
            for (const char* p : {"obj/p_fiv100.objx", "obj/p_fiv100_1p.gmo", "obj/p_fiv100_2p.gmo", "obj/p_fiv100_3p.gmo",
                                  "obj/p_fiv100_zako.gmo", "voice/en/battle/voice_p_fiv100_00.scd"})
                m.files.push_back(p);
        if (m.name.empty()) m.name = m.folder;
        out.push_back(std::move(m));
    }
    return out;
}
// What roster_mainbin.py builds into the mods folder: main.bin with the new characters' / moves' records and the text
// files their names live in. Needed only while something uses them.
bool is_roster_output(const std::string& norm) {
    if (norm == "by_crc/93307c1c.bin" || norm == "general_archive/main/main.bin") return true;
    for (const char* lang : {"en", "fr", "de", "it", "es", "jp"})
        if (norm == std::string("general_archive/main/") + lang + "/main_lang.bin" || norm == std::string("text/") + lang + "/mess_pk_customize_ability_0.bin")
            return true;
    return false;
}
bool roster_has_characters(const std::string& dir) {
    std::ifstream f(dir + "/roster.txt");
    std::string line;
    while (std::getline(f, line)) {
        if (line.empty() || line[0] == '#') continue;
        if (line.find_first_not_of(" \t\r") != std::string::npos) return true;
    }
    return false;
}
// Entry kinds for list_files: the directory entry's own type where the platform has one (no stat() per file), else stat().
// mingw's dirent has no d_type (Windows: stat() for every entry, as before; the cost is a phone's shared storage anyway).
enum { LF_UNKNOWN = 0, LF_DIR = 1, LF_REG = 2 };
static int lf_kind(const dirent* e) {
#if defined(_WIN32) || !defined(DT_DIR)
    (void)e;
    return LF_UNKNOWN;
#else
    return e->d_type == DT_DIR ? LF_DIR : e->d_type == DT_REG ? LF_REG : LF_UNKNOWN;
#endif
}
std::vector<std::string> list_files(const std::string& root, const std::string& rel = "") {   // loose files (not mod folders)
    static const bool scan_old = ENV_HOT("PSPRECOMP_MODS_SCAN_OLD") != nullptr;   // the old stat() of every entry and walk of texpacks/
    std::vector<std::string> out;
    DIR* d = ::opendir((root + (rel.empty() ? "" : "/" + rel)).c_str());
    if (!d) return out;
    while (dirent* e = ::readdir(d)) {
        const std::string n = e->d_name;
        if (n.empty() || n[0] == '.') continue;
        const std::string r = rel.empty() ? n : rel + "/" + n;
        int t = scan_old ? int(LF_UNKNOWN) : lf_kind(e);   // the directory entry says file / folder: no stat() (a millisecond each on a phone's shared storage)
        struct stat st;
        if (t == LF_UNKNOWN) {
            if (::stat((root + "/" + r).c_str(), &st) != 0) continue;
            t = S_ISDIR(st.st_mode) ? LF_DIR : LF_REG;
        }
        if (t == LF_DIR) {
            if (rel.empty() && (n == "textures" || n == "skins")) continue;   // (skins/: skins.cpp shows those to the game as DLC)
            if (rel.empty() && n == "texpacks" && !scan_old) continue;   // texture packs: thousands of PNGs, never mod files
            if (::stat((root + "/" + r + "/mod.json").c_str(), &st) == 0) continue;
            for (std::string& x : list_files(root, r)) out.push_back(std::move(x));
        } else out.push_back(r);
    }
    ::closedir(d);
    return out;
}


// ---- Ability additions of mod folders (install/abilities.add): merged into main.bin / the ability name files at start --------
// A mod folder that adds abilities (an added character, Bartz's Dissidia (2008) moves) carries only its records, not
// whole copies of main.bin, main_lang.bin and the ability help pack, so any number of such folders can be on at once.
// ensure_built merges the ones that are on into the base file (the loose whole file of an older install, else the
// disc's), writes the result to <mods>/.merged/ and serves that ahead of everything else.
struct FolderAdds { std::string name, install, text; bool on = false; };
std::vector<FolderAdds> mod_folder_adds() {
    std::vector<FolderAdds> out;
    if (retail_gate()) return out;
    const std::string dir = mods_dir();
    const std::vector<std::string> on = mod_roots();
    DIR* d = ::opendir(dir.c_str());
    if (!d) return out;
    std::vector<std::string> names;
    while (dirent* e = ::readdir(d)) {
        const std::string n = e->d_name;
        if (n.empty() || n[0] == '.' || n[0] == '_') continue;
        names.push_back(n);
    }
    ::closedir(d);
    std::sort(names.begin(), names.end());
    for (const std::string& n : names) {
        const std::string inst = dir + "/" + n + "/install";
        struct stat st;
        if (::stat((dir + "/" + n + "/mod.json").c_str(), &st) != 0) continue;
        std::ifstream f(inst + "/abilities.add", std::ios::binary);
        if (!f) continue;
        FolderAdds a;
        a.name = n;
        a.install = inst;
        a.text.assign((std::istreambuf_iterator<char>(f)), std::istreambuf_iterator<char>());
        a.on = std::find(on.begin(), on.end(), inst) != on.end();
        out.push_back(std::move(a));
    }
    return out;
}
// Does <root> hold a file or folder named `top` (lower case)?
bool has_top(const std::string& root, const std::string& top) {
    static std::map<std::string, std::set<std::string>> m;
    if (start_old()) return true;
    return start_memo(m, root, [&] {
        std::set<std::string> names;
        if (DIR* d = ::opendir(root.c_str())) {
            while (dirent* e = ::readdir(d)) names.insert(dissidia::normalize_asset_path(e->d_name));
            ::closedir(d);
        }
        return names;
    }).count(top) != 0;
}
bool read_loose_file(const std::string& root, const std::string& asset, std::vector<uint8_t>* out, std::string* path) {
    const std::string norm = dissidia::normalize_asset_path(asset);
    char hex[32];
    std::snprintf(hex, sizeof hex, "by_crc/%08x", dissidia::package_crc(norm));
    for (const std::string& rel : {norm, std::string(hex), std::string(hex) + ".bin"}) {
        if (!has_top(root, rel.substr(0, rel.find('/')))) continue;
        std::ifstream f(root + "/" + rel, std::ios::binary);
        if (!f) continue;
        out->assign((std::istreambuf_iterator<char>(f)), std::istreambuf_iterator<char>());
        if (out->empty()) continue;
        *path = root + "/" + rel;
        return true;
    }
    return false;
}
// The files of the three kinds the merge handles, as the game would be served them now (first of: loose root file,
// folders in order, the disc). `skip`: loose root files of mods that are off (not served). `from` returns where each
// came from.
bool merge_base_file(const std::string& dir, const std::vector<std::string>& roots, const std::set<std::string>& skip, const std::string& data_dir,
                     const std::string& asset, std::vector<uint8_t>* out, std::string* from) {
    const std::string norm = dissidia::normalize_asset_path(asset);
    std::string p;
    if (!skip.count(norm) && read_loose_file(dir, asset, out, &p)) { *from = p; return true; }
    for (const std::string& r : roots)
        if (read_loose_file(r, asset, out, &p)) { *from = p; return true; }
    if (dissidia::read_asset(data_dir, "", asset, out)) { *from = "the disc"; return true; }
    return false;
}
// Writes <dir>/.merged/ and returns true when it holds files that must be served ahead of all others.
bool merge_ability_adds(const std::string& dir, const std::vector<std::string>& roots, const std::set<std::string>& skip, const std::string& data_dir) {
    namespace fs = std::filesystem;
    std::error_code ec;
    const std::string merged = dir + "/.merged";
    fs::remove_all(merged, ec);
    const std::vector<FolderAdds> folders = mod_folder_adds();
    std::vector<dissidia::AbilityAdds> adds;
    for (const FolderAdds& f : folders) {
        if (!f.on) {
            dissidia::AbilityAdds a;
            std::string err;
            const bool ok = dissidia::ability_adds_parse(f.text, f.name, &a, &err);
            std::fprintf(stderr, "[MERGE] mod folder %s: off, contributes nothing (%zu ability ids kept inert for saves)\n", f.name.c_str(), ok ? a.ability_ids().size() : size_t(0));
            continue;
        }
        dissidia::AbilityAdds a;
        std::string err;
        if (!dissidia::ability_adds_parse(f.text, f.name, &a, &err)) { std::fprintf(stderr, "[MERGE] %s/abilities.add: %s: ignored\n", f.name.c_str(), err.c_str()); continue; }
        if (const int to = dissidia::extras_folder_charid(f.install); to > 0 && a.built_charid > 0 && to != a.built_charid) {
            std::fprintf(stderr, "[MERGE] mod folder %s: built as charId %d, moved to charId %d\n", f.name.c_str(), a.built_charid, to);
            dissidia::ability_adds_relocate(&a, to);
        }
        std::fprintf(stderr, "[MERGE] mod folder %s: on, %zu abilities\n", f.name.c_str(), a.ability_ids().size());
        adds.push_back(std::move(a));
    }
    if (adds.empty()) return false;
    for (const std::string& r : roots) {   // an ISO patch mod brings its own main.bin (and character table): its records are not ours to change
        const size_t sl = r.find_last_of('/');
        if (sl == std::string::npos || !mod_json_is_xdelta(r.substr(0, sl) + "/mod.json")) continue;
        std::vector<uint8_t> tmp;
        std::string p;
        if (read_loose_file(r, "general_archive/main/main.bin", &tmp, &p)) {
            std::fprintf(stderr, "[MERGE] ISO patch mod %s brings its own main.bin: the folders' ability additions are not merged\n", p.c_str());
            return false;
        }
    }
    dissidia::MergeFiles base, outf;
    std::string from, err, log;
    if (!merge_base_file(dir, roots, skip, data_dir, "general_archive/main/main.bin", &base.main, &from)) {
        std::fprintf(stderr, "[MERGE] no main.bin to merge into: ability additions not applied\n");
        return false;
    }
    std::fprintf(stderr, "[MERGE] base main.bin: %s\n", from.c_str());
    for (const char* g : {"en", "fr", "de", "it", "es", "jp"}) {
        const std::string a = std::string("general_archive/main/") + g + "/main_lang.bin", h = std::string("text/") + g + "/mess_pk_customize_ability_0.bin";
        std::vector<uint8_t> da, dh;
        std::string fa, fh;
        if (!merge_base_file(dir, roots, skip, data_dir, a, &da, &fa) || !merge_base_file(dir, roots, skip, data_dir, h, &dh, &fh)) continue;
        std::fprintf(stderr, "[MERGE] base %s: %s; %s: %s\n", g, fa.c_str(), "help pack", fh.c_str());
        base.text[a] = std::move(da);
        base.text[h] = std::move(dh);
    }
    if (!dissidia::ability_merge(base, adds, &outf, &log, &err)) {
        std::fprintf(stderr, "[MERGE] failed (%s): ability additions not applied\n", err.c_str());
        return false;
    }
    std::fputs(log.c_str(), stderr);
    auto put = [&](const std::string& rel, const std::vector<uint8_t>& b) {
        fs::create_directories(fs::path(merged + "/" + rel).parent_path(), ec);
        std::ofstream o(merged + "/" + rel, std::ios::binary | std::ios::trunc);
        o.write(reinterpret_cast<const char*>(b.data()), (std::streamsize)b.size());
        std::fprintf(stderr, "[MERGE] wrote %s (%zu B)\n", rel.c_str(), b.size());
    };
    put("by_crc/93307c1c.bin", outf.main);
    for (const auto& kv : outf.text) put(kv.first, kv.second);
    return true;
}

// Stand-in files next to a fighter model x.gmo (tools/model_lod.py): the body, and the EX Mode / second form bodies (ntmod/build.py write_lods)
constexpr const char* kLodSides[] = {".lod", ".ex1.lod", ".ex2.lod"};

// NT fighter models that replace a model another mod brings with other animations (Bartz's Dissidia (2008) moves): the NT model with that mod's
// animations and NT's scene motions, written to <mods>/.merged_models/ and served ahead of all others. Returns that folder, "" when there is nothing to merge.
// An NT mod whose model is off, or that has only animations: the other mod's model with NT's scene motions. With HD Models: Player Only that one also goes to
// .merged_models/012/obj, for the other side's fighter.
// Kept until one of the files changes: a merged model is 8 MB, too much to write at every start of a phone.
std::string merge_nt_models() {
    namespace fs = std::filesystem;
    if (retail_gate()) return "";
    dissidia_player_models_register();   // (asked for below, and this runs before the mods are set up)
    const std::string dir = mods_dir(), merged = dir + "/.merged_models";
    std::error_code ec;
    std::vector<std::string> nt, others{dir};
    for (const std::string& r : mod_roots()) (nt_root(r) ? nt : others).push_back(r);
    std::set<std::string> off;   // loose files of moves mods that are off
    for (const MovesMod& m : moves_mods(dir)) if (!m.on) off.insert(m.files.begin(), m.files.end());
    std::map<std::string, std::string> have;   // "obj/x.gmo" or "by_crc/<crc>" -> the other mods' file; the first folder's wins
    auto names = [&](const std::string& root, const char* sub, auto&& use) {
        for (auto it = fs::directory_iterator(root + "/" + sub, ec); !ec && it != fs::directory_iterator(); it.increment(ec))
            use(dissidia::normalize_asset_path(std::string(sub) + "/" + it->path().filename().u8string()), it->path().u8string());
        ec.clear();
    };
    const std::vector<std::string> scenes = scene_roots_off();
    if (!nt.empty() || !scenes.empty()) for (const std::string& r : others) {
        names(r, "obj", [&](const std::string& n, const std::string& p) { if (r != dir || !off.count(n)) have.emplace(n, p); });
        names(r, "by_crc", [&](const std::string& n, const std::string& p) { have.emplace(n.substr(0, n.find('.')), p); });
    }
    struct Job { std::string asset, model, donor, to, sides; bool scenes; };   // sides: the folder the .scenes, .shots, .share and .sounds are in
    std::vector<Job> jobs;
    std::set<std::string> seen;
    std::string stamp = "3\n";
    auto look = [&](const std::string& r, const std::string& sides, const std::string& to, bool scenes_only) { names(r, "obj", [&](const std::string& n, const std::string& p) {
        if (n.size() < 4 || n.compare(n.size() - 4, 4, ".gmo") != 0 || !seen.insert(to + n).second) return;
        char hex[32];
        std::snprintf(hex, sizeof hex, "by_crc/%08x", dissidia::package_crc(n));
        auto o = have.find(n);
        if (o == have.end()) o = have.find(hex);
        if (o == have.end()) return;
        jobs.push_back({n, p, o->second, to, sides, scenes_only});
    }); };
    auto mod_of = [](const std::string& r) { return r.substr(0, r.find_last_of('/')); };
    if (!have.empty()) {
        for (const std::string& r : nt) look(r, r + "/obj", "", false);
        for (const std::string& r : scenes) look(r, mod_of(r) + "/install/obj", "", true);
        if (dissidia_player_models_on()) for (const std::string& r : nt) if (is_dir(mod_of(r) + "/scenes/obj")) look(mod_of(r) + "/scenes", "", "012/", true);
    }
    std::sort(jobs.begin(), jobs.end(), [](const Job& a, const Job& b) { return a.to + a.asset < b.to + b.asset; });
    constexpr const char* kSceneSides[] = {".scenes", ".shots", ".share", ".sounds"};
    for (const Job& j : jobs) {
        std::vector<std::string> files{j.model, j.donor, j.model.substr(0, j.model.size() - 4) + ".face"};
        if (!j.sides.empty()) for (const char* side : kSceneSides) files.push_back(j.sides + "/p_" + scene_code(j.asset) + side);
        stamp += j.to;
        for (const char* side : kLodSides) files.push_back(j.model.substr(0, j.model.size() - 4) + side);
        for (const std::string& f : files) {
            struct stat st{};   // (zeros: no such side file)
            ::stat(f.c_str(), &st);
            stamp += f + "\t" + std::to_string((long long)st.st_size) + "\t" + std::to_string((long long)st.st_mtime) + "\n";
        }
    }
    if (jobs.empty()) { fs::remove_all(merged, ec); return ""; }
    std::vector<uint8_t> was;
    auto rd = [](const std::string& p, std::vector<uint8_t>* b) {
        std::ifstream in(p, std::ios::binary);
        b->assign((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
        return !b->empty();
    };
    if (rd(merged + "/.stamp", &was) && std::string(was.begin(), was.end()) == stamp) return merged;
    fs::remove_all(merged, ec);
    for (const char* sub : {"/obj", "/012/obj"}) fs::create_directories(merged + sub, ec);
    for (const Job& j : jobs) {
        std::vector<uint8_t> model, donor;
        std::string why;
        if (!rd(j.model, &model) || !rd(j.donor, &donor)) continue;
        const std::vector<uint8_t> out = j.scenes ? dissidia::model_with_scenes(donor, model, &why) : dissidia::model_with_anims(model, donor, &why);
        if (out.empty()) { if (!why.empty()) std::fprintf(stderr, "[MERGE] %s: the NT model keeps its own animations, %s has %s\n", j.asset.c_str(), j.donor.c_str(), why.c_str()); continue; }
        const std::string to = merged + "/" + j.to + j.asset;
        std::ofstream o(to, std::ios::binary | std::ios::trunc);
        o.write(reinterpret_cast<const char*>(out.data()), (std::streamsize)out.size());
        o.close();
        if (!o) { std::fprintf(stderr, "[MERGE] cannot write %s: %s keeps the NT model's own animations\n", to.c_str(), j.asset.c_str()); fs::remove_all(merged, ec); return ""; }
        auto copy_side = [&](const char* side) { fs::copy_file(j.model.substr(0, j.model.size() - 4) + side, to.substr(0, to.size() - 4) + side, ec); };   // looked for next to the model
        if (!j.scenes) { copy_side(".face"); for (const char* side : kLodSides) copy_side(side); }
        if (!j.sides.empty()) for (const char* side : kSceneSides) {
            const std::string f = "/p_" + scene_code(j.asset) + side;
            fs::copy_file(j.sides + f, merged + "/obj" + f, fs::copy_options::overwrite_existing, ec);
        }
        ec.clear();
        std::fprintf(stderr, j.scenes ? "[MERGE] %s%s: %s with NT's scenes (%zu B)\n" : "[MERGE] %s%s: NT model with the animations of %s (%zu B)\n", j.to.c_str(), j.asset.c_str(), j.donor.c_str(), out.size());
    }
    std::ofstream(merged + "/.stamp", std::ios::binary) << stamp;
    return merged;
}

// Menu pictures and names of the added characters that ship as slot-less folders (extras_merge.cpp), merged into the packs and served from
// <mods>/.merged/. Returns true when it wrote files.
bool merge_extras_menus(const std::string& dir, const std::vector<std::string>& roots, const std::set<std::string>& skip, const std::string& data_dir) {
    namespace fs = std::filesystem;
    std::error_code ec;
    const std::string merged = dir + "/.merged";
    std::string log;
    const int n = dissidia::extras_merge_menus(
        [&](const std::string& asset, std::vector<uint8_t>* out) { std::string from; return merge_base_file(dir, roots, skip, data_dir, asset, out, &from); },
        [&](const std::string& rel, const std::vector<uint8_t>& b) {
            fs::create_directories(fs::path(merged + "/" + rel).parent_path(), ec);
            std::ofstream o(merged + "/" + rel, std::ios::binary | std::ios::trunc);
            o.write(reinterpret_cast<const char*>(b.data()), (std::streamsize)b.size());
        }, &log);
    std::fputs(log.c_str(), stderr);
    return n > 0;
}

void ensure_built(const std::string& host_info_path) {
    if (g_built) return;
    g_built = true;
    struct Started { ~Started() { g_starting.store(false); psp_startup_mark("mods: ready"); } } started;
    psp_startup_mark("mods: ensure_built begins");
    std::string dir = mods_dir();
    std::vector<std::string> extra = mod_roots();   // installed mod folders that are on, then the voice pack
    psp_startup_mark("mods: mod roots found");
    for (const std::string& r : extra) std::fprintf(stderr, "[MODS] mod folder on: %s\n", r.c_str());
    std::string jp_dir;                             // the Japanese voice pack, when on and present
    if (voice_jp_on()) {
        const std::string vd = work_parent() + "/voice_jp";
        if (is_dir(vd)) { extra.push_back(vd); jp_dir = vd; std::fprintf(stderr, "[VOICE] Japanese voice pack: %s\n", vd.c_str()); }
        else std::fprintf(stderr, "[VOICE] Japanese voice selected but %s does not exist (run tools/jp_audio.py): English voices\n", vd.c_str());
    }
    const std::string tail = dissidia_xmod_package_tail();   // data an xdelta mod appended to PACKAGE.BIN (an ISO patch is kept in retail mode too)
    if (!is_dir(dir) && extra.empty() && !g_net_possible && tail.empty()) {
        std::fprintf(stderr, "[MODS] no mods directory (%s): loose-file overrides off\n", dir.c_str());
        return;
    }
    std::string pkg_path = host_info_path.substr(0, host_info_path.size() - std::string("_INFO.BIN").size());
    // host paths: ".../PACKAGE_INFO.BIN" -> ".../PACKAGE.BIN" (same case as the INFO file)
    pkg_path += host_info_path.substr(host_info_path.size() - 4);
    struct stat pst;
    if (::stat(pkg_path.c_str(), &pst) != 0) {
        std::fprintf(stderr, "[MODS] cannot stat %s: overrides off\n", pkg_path.c_str());
        return;
    }
    std::ifstream f(host_info_path, std::ios::binary);
    std::vector<uint8_t> orig((std::istreambuf_iterator<char>(f)), std::istreambuf_iterator<char>());
    std::string log, err;
    psp_startup_mark("mods: package info read");
    // Japanese voices + a mod that changes a battle voice bank: the Japanese bank with the mod's added clips, served
    // ahead of both (voice_merge.h); without this the mod's English-based bank would win over voice_jp/
    std::string first = dir;
    std::vector<std::string> rest = extra;
    if (retail_gate()) {   // no loose mod files: the ISO patch mods' folders (mod_roots kept only those) and the voice pack
        if (extra.empty()) first = "/nonexistent-retail-mods";
        else { first = extra.front(); rest.assign(extra.begin() + 1, extra.end()); }
    }
    else if (!jp_dir.empty() && is_dir(dir + "/voice")) {
        namespace fs = std::filesystem;
        const std::string merged = dir + "/.voice_jp_merged";
        int banks = 0;
        std::error_code ec;
        for (auto it = fs::recursive_directory_iterator(dir + "/voice", ec); !ec && it != fs::recursive_directory_iterator(); it.increment(ec)) {
            if (!it->is_regular_file(ec) || it->path().extension() != ".scd") continue;
            const std::string rel = fs::relative(it->path(), dir, ec).generic_string();
            std::vector<uint8_t> mod, jp, out;
            int added = 0;
            auto rd = [](const std::string& p, std::vector<uint8_t>* b) {
                std::ifstream in(p, std::ios::binary);
                if (!in) return false;
                b->assign((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
                return true;
            };
            if (!rd(jp_dir + "/" + rel, &jp) || !rd(it->path().string(), &mod)) continue;
            if (!dissidia::merge_voice_bank(jp, mod, &out, &added)) continue;
            fs::create_directories(fs::path(merged + "/" + rel).parent_path(), ec);
            std::ofstream o(merged + "/" + rel, std::ios::binary | std::ios::trunc);
            o.write(reinterpret_cast<const char*>(out.data()), (std::streamsize)out.size());
            banks++;
            std::fprintf(stderr, "[VOICE] %s: Japanese bank + %d clip(s) the mod adds (no Japanese recording of them)\n", rel.c_str(), added);
        }
        if (banks) { first = merged; rest.insert(rest.begin(), dir); }
    }
    {   // an ISO patch mod's files come first: its code was written for its own versions of them (a roster in main.bin,
        // a model), so a loose file of another mod must not stand in for one (Emendatus's new characters vanished under
        // an older mod's main.bin). Other loose files still apply.
        std::vector<std::string> xd, order{first};
        order.insert(order.end(), rest.begin(), rest.end());
        for (auto it = order.begin(); it != order.end();) {
            const std::string root = *it;
            const size_t sl = root.find_last_of('/');
            std::ifstream mj(sl == std::string::npos ? std::string() : root.substr(0, sl) + "/mod.json");
            const std::string js((std::istreambuf_iterator<char>(mj)), std::istreambuf_iterator<char>());
            const size_t k = js.find("\"kind\"");
            if (k != std::string::npos && js.find("\"xdelta\"", k) != std::string::npos && js.find("\"xdelta\"", k) < js.find('\n', k)) {
                xd.push_back(root);
                it = order.erase(it);
            } else ++it;
        }
        if (!xd.empty()) {
            order.insert(order.begin(), xd.begin(), xd.end());
            first = order.front();
            rest.assign(order.begin() + 1, order.end());
            std::fprintf(stderr, "[MODS] ISO patch mod files first: %s\n", xd.front().c_str());
        }
    }
    psp_startup_mark("mods: voice bank merge + xdelta order done");
    uint64_t tail_size = 0;
    if (!tail.empty()) {
        struct stat tst;
        if (::stat(tail.c_str(), &tst) == 0 && pst.st_size % dissidia::kSectorSize == 0 && tst.st_size > 0 && tst.st_size < (1ll << 31))
            tail_size = (uint64_t)tst.st_size;
        else
            std::fprintf(stderr, "[XMOD] %s cannot be served (PACKAGE.BIN %lld B)\n", tail.c_str(), (long long)pst.st_size);
    }
    // moves mods that are off: their loose files are left out; the roster files too when nothing else needs them
    const std::vector<MovesMod> moves = retail_gate() ? std::vector<MovesMod>() : moves_mods(dir);
    std::map<std::string, std::string> owner, owner_key;   // normalised loose path -> the mod it belongs to (name, row key)
    std::set<std::string> skip;
    {
        bool moves_on = false;
        for (const MovesMod& m : moves) {
            moves_on |= m.on;
            for (const std::string& f : m.files) { if (m.on) { owner[f] = m.name; owner_key[f] = m.folder; } else skip.insert(f); }
        }
        const bool roster_needed = moves_on || roster_has_characters(dir) || is_file(dir + "/bgm.txt");
        for (const std::string& f : list_files(dir)) {
            const std::string norm = dissidia::normalize_asset_path(f);
            if (!is_roster_output(norm)) continue;
            if (!roster_needed) skip.insert(norm);
            else if (!owner.count(norm)) {
                std::string who;
                std::string key;
                for (const MovesMod& m : moves) if (m.on) { who += (who.empty() ? "" : ", ") + m.name; if (key.empty()) key = m.folder; }
                owner[norm] = who.empty() ? "the added characters" : who;
                owner_key[norm] = key;
            }
        }
        psp_startup_mark("mods: moves mods + loose roster files scanned");
        if (!skip.empty()) {
            g_mods.set_skipped(dir, skip);
            std::fprintf(stderr, "[MODS] %zu loose file(s) of mods that are off left out\n", skip.size());
        }
    }
    if (!retail_gate()) {   // ability additions of the mod folders that are on, merged into one set of the three system files
        const std::string dd = pkg_path.substr(0, pkg_path.find_last_of('/'));
        bool merged_any = merge_ability_adds(dir, extra, skip, dd);
        if (!merged_any) { std::error_code ec; std::filesystem::remove_all(dir + "/.merged", ec); }
        psp_startup_mark("mods: ability merge done");
        merged_any = merge_extras_menus(dir, extra, skip, dd) || merged_any;
        psp_startup_mark("mods: extras menus merge done");
        if (merged_any) {
            rest.insert(rest.begin(), first);
            first = dir + "/.merged";
        }
    }
    {   // the NT models last of all put in front of every other file, merged ones first
        std::vector<std::string> order{first};
        order.insert(order.end(), rest.begin(), rest.end());
        std::stable_partition(order.begin(), order.end(), nt_root);
        if (const std::string m = dissidia_nt_merged_dir(); !m.empty()) order.insert(order.begin(), m);
        first = order.front();
        rest.assign(order.begin() + 1, order.end());
    }
    static const PspModOption kScenes{"NT Intro and Victory Scenes",
        "On: Dissidia NT's animations and camera in the intro, victory and defeat scenes of the fighters you have an NT mod of, also while its model "
        "is turned off, and online of those another player of the match has one of. Off: the original scenes, except online for the fighters that a player who has this on brings.",
        "nt_scenes", true};
    const char* scenes_env = ENV_HOT("PSPRECOMP_NT_SCENES");
    const bool scenes_on = g_scenes_on = !retail_gate() && (scenes_env && scenes_env[0] ? scenes_env[0] != '0' : psp_mod_option_on(kScenes));
    const std::vector<std::string> scenes_off = scene_roots_off();
    if (scenes_on) rest.insert(rest.end(), scenes_off.begin(), scenes_off.end());   // last: any mod's model of the fighter goes first
    {
        dissidia_player_models_register();
        if (dissidia_player_models_on()) g_mods.set_keep_retail(dissidia::is_fighter_model_asset);
    }
    // HD Models: Player Only: what the other side's fighter gets in place of the retail entry, served right behind the real package
    struct Own { std::string asset, file; uint64_t start; uint32_t size; bool merged; };   // merged: behind a model of .merged_models
    std::vector<Own> owns;
    const uint64_t pkg_end = ((uint64_t)pst.st_size + dissidia::kSectorSize - 1) / dissidia::kSectorSize * dissidia::kSectorSize + (tail_size + dissidia::kSectorSize - 1) / dissidia::kSectorSize * dissidia::kSectorSize;
    uint64_t owns_end = pkg_end;
    if (!retail_gate() && dissidia_player_models_on()) {   // (also with the scenes off: an online match can ask for them)
        auto own = [&](const std::string& from, bool merged) {
            std::error_code ec;
            for (auto it = std::filesystem::directory_iterator(from, ec); !ec && it != std::filesystem::directory_iterator(); it.increment(ec)) {
                const std::string n = it->path().filename().u8string();
                struct stat st{};
                if (::stat((from + "/" + n).c_str(), &st) != 0 || st.st_size <= 0 || st.st_size > (64 << 20)) continue;
                owns.push_back({dissidia::normalize_asset_path("obj/" + n), from + "/" + n, owns_end, (uint32_t)st.st_size, merged});
                owns_end += ((uint64_t)st.st_size + dissidia::kSectorSize - 1) / dissidia::kSectorSize * dissidia::kSectorSize;
            }
        };
        for (const std::string& r : extra)
            if (nt_root(r) && !mod_json_animations_only(r.substr(0, r.size() - 7) + "mod.json")) own(r.substr(0, r.size() - 7) + "scenes/obj", false);
        if (const std::string& m = dissidia_nt_merged_dir(); !m.empty()) own(m + "/012/obj", true);
    }
    psp_startup_mark("mods: NT models checked");
    // A model over the staging budget would be read past its heap into the effect pool behind it (19.5 MB Gabranth: no effects for the rest of
    // the session). The request raises the budget where the layout still can.
    g_mods.set_size_limit([](const std::string& a, uint32_t size) { return a.compare(0, 4, "obj/") == 0 ? dissidia_model_budget_request(size) : 0u; });
    if (!g_mods.build(orig, owns_end, first, &log, &err,
                      g_index_capacity, rest)) {
        std::fprintf(stderr, "[MODS] cannot parse %s: %s (overrides off)\n", host_info_path.c_str(), err.c_str());
        return;
    }
    if (tail_size) {
        if (g_mods.add_region((uint64_t)pst.st_size, tail, (uint32_t)tail_size)) {
            g_tail_start = (uint64_t)pst.st_size;
            std::fprintf(stderr, "[XMOD] PACKAGE.BIN bytes 0x%llX.. (%llu B appended by an xdelta mod) served from %s\n",
                         (unsigned long long)pst.st_size, (unsigned long long)tail_size, tail.c_str());
        }
        else
            std::fprintf(stderr, "[XMOD] %s overlaps a loose-file override: not served\n", tail.c_str());
    }
    psp_startup_mark("mods: override index built");
    std::fputs(log.c_str(), stderr);
    std::fprintf(stderr, "[MODS] %s: %zu override(s) active\n", dir.c_str(), g_mods.overrides().size());
    {
        std::vector<dissidia::Override> ovs = g_mods.overrides();
        for (auto& o : ovs) if (o.file.find("/scenes/obj/") != std::string::npos) o.has_retail = false;   // the mod is off: this is the original look already
        for (const Own& w : owns)
            for (auto& o : ovs)
                if (o.has_retail && o.asset == w.asset && w.merged == (o.file.find("/.merged_models/") != std::string::npos)
                    && (w.merged || nt_root(o.file.substr(0, o.file.size() - w.asset.size() - 1))) && g_mods.add_region(w.start, w.file, w.size, w.asset)) {
                    o.retail.sector = (uint32_t)(w.start / dissidia::kSectorSize);
                    o.retail.size_flags = (o.retail.flags() << 28) | w.size;
                    g_scene_retail.insert(w.asset);
                }
        dissidia_player_models_set_retail(ovs);
    }
    {   // the models of a partner are read as the fight begins: 28 MB, 200 ms from the Deck's SD card
        std::vector<std::string> models;
        for (const auto& o : g_mods.overrides()) if (o.file.size() > 4 && o.file.compare(o.file.size() - 4, 4, ".gmo") == 0) models.push_back(o.file);
        psp_io_readahead(std::move(models));
    }
    std::map<std::string, std::set<std::string>> listed;   // folder of a model -> its names: one listing instead of three lookups per model
    {   // far-distance stand-ins: a replacement fighter model with a .lod file next to it (tools/model_lod.py) is drawn as the retail
        // model while the fighter is small on screen (psp_model_lod.h). Settings > Mods row only when one is installed.
        static const PspModOption kLodOpt{"HD Models: Simple When Far",
            "On: a far-away fighter with an HD model is drawn with its original model, which is much faster. Off: always the HD model.",
            "model_lod", true};
        static const PspModOption kRaysOpt{"HD Models: Original Model Shadows",
            "On: ray-traced shadows and reflections of a fighter with an HD model use its original model, which is much faster. The fighter itself stays the HD model. Off: they use the HD model.",
            "model_lod_rays", true};
        static bool lod_reg = false;
        for (const auto& o : g_mods.overrides()) {
            const std::string& f = o.file;
            if (f.size() < 5 || f.compare(f.size() - 4, 4, ".gmo") != 0) continue;
            for (const char* side : kLodSides) {
                const std::string lod = f.substr(0, f.size() - 4) + side;
                std::error_code ec;
                if (start_old()) { if (!std::filesystem::exists(lod, ec)) continue; }
                else {
                    const std::filesystem::path lp(lod);
                    auto [it, fresh] = listed.try_emplace(lp.parent_path().string());
                    if (fresh) for (auto e = std::filesystem::directory_iterator(lp.parent_path(), ec); !ec && e != std::filesystem::directory_iterator(); e.increment(ec)) it->second.insert(e->path().filename().string());
                    if (!it->second.count(lp.filename().string())) continue;
                }
                psp_model_lod_add(lod);
                if (!lod_reg) { lod_reg = true; psp_settings_add_mod_option(kLodOpt); psp_settings_add_mod_option(kRaysOpt); }
            }
        }
        if (lod_reg) { psp_model_lod_preload(); psp_model_lod_set_enabled(psp_mod_option_on(kLodOpt)); psp_model_lod_set_rays(psp_mod_option_on(kRaysOpt)); }
    }
    psp_startup_mark("mods: far stand-ins found");
    {   // mouth copies (psp_draw_variant.h): every .face file in the obj/ folders the replaced models come from (a DLC look's
        // model has its .face there too, under the look's name: the files are matched by content, not by name)
        std::set<std::string> dirs;
        for (const auto& o : g_mods.overrides())
            if (o.file.size() > 4 && o.file.compare(o.file.size() - 4, 4, ".gmo") == 0)
                dirs.insert(std::filesystem::path(o.file).parent_path().string());
        for (const auto& d : dirs) {
            if (const auto it = listed.find(d); it != listed.end()) {
                for (const std::string& n : it->second) if (n.size() > 5 && n.compare(n.size() - 5, 5, ".face") == 0) psp_draw_variant_add(d + "/" + n);
                continue;
            }
            std::error_code ec;
            for (const auto& e : std::filesystem::directory_iterator(d, ec))
                if (e.path().extension() == ".face") psp_draw_variant_add(e.path().string());
        }
    }
    psp_startup_mark("mods: mouth files found");
    {   // NT's intro, victory and defeat scenes: the fighters whose replaced model has a camera rig (.scenes) next to it
        std::map<std::string, std::string> rigs;
        for (const auto& o : g_mods.overrides()) {
            const std::string code = scene_code(o.asset);
            if (code.empty() || o.asset.back() != 'o') continue;
            std::filesystem::path dir = std::filesystem::path(o.file).parent_path();
            if (const auto up = dir.parent_path(); up.filename() == "scenes") dir = up.parent_path() / "install" / "obj";   // <mod>/scenes/obj: the camera is the mod's
            const std::string f = (dir / ("p_" + code + ".scenes")).string();
            std::error_code ec;
            if (o.crc && std::filesystem::exists(f, ec)) { rigs.emplace(code, f); g_scene_models.insert(o.asset); }   // (no crc: in g_scene_retail)
        }
        if (!retail_gate()) {   // (always there: another player's scenes come in online matches)
            static bool reg = false;
            if (!reg) { reg = true; psp_settings_add_mod_option(kScenes); }
            g_scene_own = rigs;
            if (scenes_on) {
                g_scene_rigs = rigs;
                for (const auto& [code, f] : rigs)
                    if (auto shots = dissidia::nt_scene_shots(std::filesystem::path(f).replace_extension(".shots").string()); !shots.scripts.empty()) g_scene_shots.emplace(code, std::move(shots));
                for (const auto& [code, f] : g_scene_rigs) scene_patch(code, f, false);
            }
            if (!rigs.empty() || !scenes_off.empty()) std::fprintf(stderr, "[NTSCENES] %zu fighter(s) with NT scenes: %s\n", rigs.size(), g_scene_rigs.empty() ? "off" : "on");
        }
    }
    {   // Order-independent fingerprint of what the mods replace (asset + size): two online players whose fights drift from the first frames can compare it in their logs
        uint64_t sum = 0; uint32_t named = 0, namedsum = 0;
        for (const auto& o : g_mods.overrides()) {
            if (!o.crc && !o.asset.compare(0, 4, "obj/")) continue;   // Player Only's: this copy's screen only
            uint32_t h = 2166136261u;
            for (char c : o.asset) h = (h ^ static_cast<uint8_t>(c)) * 16777619u;
            h = (h ^ o.size) * 16777619u;
            sum += h;
            if (o.asset.rfind("by_crc/", 0) != 0) { named++; namedsum += h; }
        }
        g_mods_fp_all = static_cast<uint32_t>(sum ^ (sum >> 32)); g_mods_fp_named = namedsum;
        std::fprintf(stderr, "[MODS] fingerprint %08X over %zu override(s) (%08X over the %u that are not by_crc)\n", static_cast<uint32_t>(sum ^ (sum >> 32)), g_mods.overrides().size(), namedsum, named);
    }
    {   // Conflicts: two mods that change the same file. Only one version can be served; the Mods page shows the rest
        // (<mods>/.conflicts.txt: "<row key>\t<note>", written at every start; settings reads it).
        auto who = [&](const std::string& file, std::string* key) -> std::string {   // "" = not a mod (voice pack copies)
            key->clear();
            if (file.find("/.voice_jp_merged/") != std::string::npos || file.find("/voice_jp/") != std::string::npos || file.find("/.merged/") != std::string::npos || file.find("/.merged_models/") != std::string::npos || file.find("/scenes/obj/") != std::string::npos) return "";
            if (file.compare(0, dir.size() + 1, dir + "/") != 0) return "";
            const std::string rel = file.substr(dir.size() + 1);
            const size_t inst = rel.find("/install/");
            if (inst != std::string::npos && rel.find('/') == inst) {   // <mods>/<folder>/install/...
                *key = rel.substr(0, inst);
                static std::map<std::string, std::string> shown;
                return start_memo(shown, *key, [&]() -> std::string {
                std::ifstream mj(dir + "/" + *key + "/mod.json");
                const std::string js((std::istreambuf_iterator<char>(mj)), std::istreambuf_iterator<char>());
                for (const char* k : {"\"display\"", "\"name\""}) {
                    size_t a = js.find(k);
                    if (a == std::string::npos) continue;
                    a = js.find('"', js.find(':', a) + 1);
                    const size_t b = a == std::string::npos ? a : js.find('"', a + 1);
                    if (b != std::string::npos) return js.substr(a + 1, b - a - 1);
                }
                return *key;
                });
            }
            const std::string norm = dissidia::normalize_asset_path(rel);
            auto o = owner.find(norm);
            if (o != owner.end()) { *key = owner_key[norm]; return o->second; }
            return "loose files in the mods folder";
        };
        struct Pair { std::string used, unused, used_key, unused_key; std::vector<std::string> files; };
        std::vector<Pair> pairs;
        for (const auto& d : g_mods.duplicates()) {
            std::string ku, kn;
            const std::string u = who(d.used, &ku), n2 = who(d.unused, &kn);
            if (u.empty() || n2.empty() || u == n2) continue;
            Pair* p = nullptr;
            for (Pair& x : pairs) if (x.used == u && x.unused == n2) p = &x;
            if (!p) { pairs.push_back({u, n2, ku, kn, {}}); p = &pairs.back(); }
            p->files.push_back(d.crc == 0x93307C1Cu ? std::string("general_archive/main/main.bin")   // shown by name, not by_crc
                               : d.asset.empty() ? std::to_string(d.crc) : d.asset);
        }
        std::string txt;
        for (const Pair& p : pairs) {
            std::string list;
            for (size_t i = 0; i < p.files.size() && i < 4; i++) list += (i ? ", " : "") + p.files[i];
            if (p.files.size() > 4) list += " and " + std::to_string(p.files.size() - 4) + " more";
            std::fprintf(stderr, "[MODS] conflict: %s and %s change the same %zu file(s) (%s): %s's are used\n", p.used.c_str(),
                         p.unused.c_str(), p.files.size(), list.c_str(), p.used.c_str());
            if (!p.unused_key.empty())
                txt += p.unused_key + "\tNot fully active: " + p.used + " changes the same file" + (p.files.size() == 1 ? "" : "s") + " (" + list +
                       ") and its version is used. Turn one of the two off.\n";
            if (!p.used_key.empty())
                txt += p.used_key + "\tConflict: " + p.unused + " also change" + (p.unused.find("files") != std::string::npos ? "" : "s") + " " + list +
                       "; this mod's version is used.\n";
        }
        // An ISO patch mod that brings its own main.bin (its own characters: Emendatus's Aerith is charId 33) and characters
        // added through roster.txt (charIds from 33 on) claim the same character slots.
        if (!retail_gate() && roster_has_characters(dir))
            for (const std::string& root : extra) {
                const size_t sl = root.find_last_of('/');
                if (sl == std::string::npos || root.compare(sl, std::string::npos, "/install") != 0) continue;
                std::ifstream mj(root.substr(0, sl) + "/mod.json");
                const std::string js((std::istreambuf_iterator<char>(mj)), std::istreambuf_iterator<char>());
                if (js.find("\"xdelta\"") == std::string::npos) continue;
                if (!is_file(root + "/by_crc/93307c1c.bin") && !is_file(root + "/general_archive/main/main.bin")) continue;
                const std::string folder = root.substr(0, sl).substr(root.substr(0, sl).find_last_of('/') + 1);
                std::fprintf(stderr, "[MODS] conflict: %s brings its own characters and roster.txt adds characters: they use the same character slots\n", folder.c_str());
                txt += folder + "\tConflict: the added characters (roster.txt) use the same character slots as this mod's own characters. Turn this mod or the added characters off.\n";
                txt += "roster.txt\tConflict: an ISO patch mod (" + folder + ") brings characters of its own in the slots the added characters use. Turn one of them off.\n";
            }
        for (const auto& t : g_mods.too_big()) {   // the retail model is used instead
            std::string key; who(t.file, &key);
            if (!key.empty()) txt += key + "\tNot fully active: " + t.asset + " is too big for the game (" + std::to_string(t.size) + " bytes, at most " + std::to_string(t.limit) + "). The original model is used.\n";
        }
        for (const std::string& f : dissidia::extras_skipped()) {   // added characters the game has no charId left for
            std::fprintf(stderr, "[MODS] %s: not loaded, the roster is full\n", f.c_str());
            txt += f + "\tNot loaded: the roster is full (at most " + std::to_string(DISSIDIA_ROSTER_MAX - DISSIDIA_RETAIL_SLOTS) + " added characters at once). Turn another added character off to make room.\n";
        }
        std::ofstream cf(dir + "/.conflicts.txt", std::ios::trunc);
        cf << txt;
    }
    g_active = !g_mods.empty();
    g_lazy_on.store(g_mods.lazy_active());
    {   // anything but the voice pack's files and an ISO patch mod's own files is a gameplay mod (retail mode refuses to start then)
        std::vector<std::string> xroots;
        for (const std::string& r : extra) { const size_t sl = r.find_last_of('/'); if (sl != std::string::npos && mod_json_is_xdelta(r.substr(0, sl) + "/mod.json")) xroots.push_back(r.substr(0, sl) + "/"); }   // the whole mod folder: install/ and package_tail.bin
        for (const auto& o : g_mods.overrides()) {
            if (o.file.find("/voice_jp/") != std::string::npos || o.file.find("/.voice_jp_merged/") != std::string::npos) continue;
            bool xd = false;
            for (const std::string& r : xroots) if (o.file.compare(0, r.size(), r) == 0) { xd = true; break; }
            if (!xd) { g_gameplay_loaded.store(true); break; }
        }
    }
    {   // model files are staged in a fixed block (hooks_models.cpp): raise it for the largest override
        uint32_t biggest = 0; std::string which;
        for (const auto& o : g_mods.overrides())
            if (o.asset.compare(0, 4, "obj/") == 0 && o.size > biggest) { biggest = o.size; which = o.asset; }
        const uint32_t retail = dissidia_model_budget();
        // a compiled-in online pack counts too, installed or not: the budget must be the same on every machine of a
        // session (a player who receives the pack has none of its files at boot).
        if (!ENV_HOT("PSPRECOMP_NETPACK_BUDGET_OLD")) { const uint32_t np = dissidia_net_packs_biggest_obj(); if (np > biggest) { biggest = np; which = "online pack file"; } }
        if (biggest > retail) {
            uint32_t b = dissidia_model_budget_request(biggest);
            std::fprintf(stderr, "[MODS] %s (%u B) exceeds the retail model budget (%u B): staging budget raised to %u B\n",
                         which.c_str(), biggest, retail, b);
        }
    }
    if (const char* t = ENV_HOT("PSPRECOMP_MODS_TRACE")) g_trace_left = std::atoi(t);
}

int classify_open(const char* psp_path) {
    std::string p = psp_path ? psp_path : "";
    {   // always: the overlay code reads the relocated roster tables, which are filled from the overlay stream
        std::string lo = p;
        for (char& c : lo) c = (char)std::tolower((unsigned char)c);
        int m = dissidia_roster_overlay_of(lo.c_str());
        if (m >= 0) return TAG_OVL_BASE + m;
    }
    bool info = ends_with_nocase(p, "package_info.bin");
    bool pkg = !info && ends_with_nocase(p, "package.bin");
    if (!info && !pkg) return TAG_NONE;
    if (ENV_HOT("PSPRECOMP_MODS_TRACE")) std::fprintf(stderr, "[MODS] open %s\n", psp_path);
    if (!g_built) {
        std::string host = psp_path_to_host(info ? psp_path : (p.substr(0, p.size() - 4) + "_INFO.BIN").c_str());
        if (host.empty()) return TAG_NONE;
        ensure_built(host);
    }
    if (pkg && g_data_dir.empty()) {
        std::string host = psp_path_to_host(psp_path);
        const size_t slash = host.find_last_of('/');
        if (slash != std::string::npos) g_data_dir = host.substr(0, slash);
    }
    if (!g_active) return (pkg && (!asset_patches().empty() || g_net_possible)) ? TAG_PACKAGE : TAG_NONE;
    return info ? TAG_INDEX : TAG_PACKAGE;
}

bool overlay_read(int tag, int host_fd, int64_t off, uint32_t size, uint8_t* dest, uint32_t* nread) {
    if (tag >= TAG_OVL_BASE) {   // overlay blob: normal read, then patch roster slots in the buffer
        int64_t got = 0;
        while (got < (int64_t)size) {
            ssize_t r = psp_plat::pread_(host_fd, dest + got, size - got, off + got);
            if (r <= 0) break;
            got += r;
        }
        *nread = (uint32_t)got;
        dissidia_roster_patch_overlay(tag - TAG_OVL_BASE, off, (uint32_t)got, dest);
        return true;
    }
    if (tag == TAG_PACKAGE) {
        static const bool pkg_trace2 = ENV_HOT("PSPRECOMP_PKG_TRACE2") != nullptr;   // log every PACKAGE.BIN read, also without mods
        if (pkg_trace2) std::fprintf(stderr, "[PKG2] off=0x%llX sector=%lld size=%u dest=0x%08X\n", (unsigned long long)off, (long long)(off / 2048), size,
                                     g_dbg_rdram ? (uint32_t)(dest - g_dbg_rdram) + 0x08000000u : 0u);
    }
    auto base = [host_fd](uint8_t* d, uint32_t n, int64_t o) -> int64_t {
        int64_t got = 0;
        while (got < (int64_t)n) {
            ssize_t r = psp_plat::pread_(host_fd, d + got, n - got, o + got);
            if (r <= 0) break;
            got += r;
        }
        return got;
    };
    std::lock_guard<std::recursive_mutex> mods_lock(g_mods_mu);
    if (tag == TAG_PACKAGE && !asset_patches().empty() && !g_active) {   // no loose-file mods: plain read plus the built-in edits
        const int64_t got = base(dest, size, off);
        *nread = (uint32_t)std::max<int64_t>(got, 0);
        apply_asset_patches(off, *nread, dest);
        return true;
    }
    if (!g_active) return false;
    if (tag == TAG_INDEX) return g_mods.read_index(off, size, dest, nread);
    if (tag != TAG_PACKAGE) return false;
    static const bool pkg_trace = ENV_HOT("PSPRECOMP_PKG_TRACE") != nullptr;   // log every PACKAGE.BIN read
    if (pkg_trace) std::fprintf(stderr, "[PKG] off=0x%llX sector=%lld size=%u dest=0x%08X\n", (unsigned long long)off, (long long)(off / 2048), size,
                                  g_dbg_rdram ? (uint32_t)(dest - g_dbg_rdram) + 0x08000000u : 0u);
    if (pkg_trace && size >= 0x100000) psp_dump_func_ring("PKG-RING");
    bool hit = g_mods.read_package(off, size, dest, nread, base);
    if (hit && g_tail_start && (uint64_t)off >= g_tail_start) {   // the appended data may hold code the mod runs (xdelta_mods.cpp)
        uint8_t* rd = dissidia_xmod_rdram();
        if (rd && dest >= rd && dest < rd + 0x08000000)
            dissidia_xmod_tail_read((uint64_t)off - g_tail_start, *nread, (uint32_t)(dest - rd) + 0x08000000u);
    }
    if (!asset_patches().empty()) {   // the built-in edits apply to retail entries, so the read is done here when no mod touched it
        if (!hit) { const int64_t got = base(dest, size, off); *nread = (uint32_t)std::max<int64_t>(got, 0); hit = true; }
        apply_asset_patches(off, *nread, dest);
    }
    if (hit) if (const dissidia::Override* o = override_at(off, size)) {
        plain_file_read(*o, off, *nread, dest);
        if (!g_scene_rigs.empty()) scene_file_read(*o, off, *nread, dest);
    }
    load_trace_note(off, size, hit ? *nread : size, hit);
    if (hit && g_trace_left > 0) {
        g_trace_left--;
        std::fprintf(stderr, "[MODS] read off=0x%llX size=%u -> %u B served via overrides dest=0x%08X\n",
                     (unsigned long long)off, size, *nread, g_dbg_rdram ? (uint32_t)(dest - g_dbg_rdram) + 0x08000000u : 0u);
    }
    return hit;
}

}  // namespace

std::string dissidia_mods_dir() { return mods_dir(); }
std::vector<std::string> dissidia_mod_roots() { return mod_roots(); }
bool dissidia_mod_folder_is_nt(const std::string& folder) { return mod_json_is_nt(folder + "/mod.json"); }
const std::string& dissidia_nt_merged_dir() { static const std::string d = merge_nt_models(); return d; }
// Abilities that mod folders add (install/abilities.add), on or off: folder, on, ability ids (roster.cpp: retail moves of a folder).
std::vector<DissidiaFolderAbilities> dissidia_folder_abilities() {
    std::vector<DissidiaFolderAbilities> out;
    for (const FolderAdds& f : mod_folder_adds()) {
        dissidia::AbilityAdds a;
        std::string err;
        if (!dissidia::ability_adds_parse(f.text, f.name, &a, &err)) continue;
        out.push_back({f.name, f.on, a.ability_ids()});
    }
    return out;
}
// the Japanese voice pack folder when Japanese voices are on and the pack exists, else "" (net_packs.cpp merges a
// received voice bank into it, as ensure_built does for installed ones)
std::string dissidia_voice_jp_dir() { const std::string vd = work_parent() + "/voice_jp"; return voice_jp_on() && is_dir(vd) ? vd : std::string(); }
// net_packs.cpp, at registration (before the game opens PACKAGE.BIN): packs may arrive online, so PACKAGE.BIN reads go
// through the override layer even when no mod is installed (it serves nothing until a pack is added).
void dissidia_mods_net_possible() { g_net_possible = true; }
bool dissidia_retail_gate() { return retail_gate(); }
bool dissidia_gameplay_mods_loaded() { return g_gameplay_loaded.load(); }
void dissidia_gameplay_mods_note() { g_gameplay_loaded.store(true); }
// net_packs.cpp, game thread: serve `file` for `asset` from now on (a verified pack received online). The entry moves
// to fresh virtual sectors past every other override, in the patched index and in the game's in-memory copy.
extern bool dissidia_index_set_entry(uint8_t* rdram, uint32_t crc, uint32_t sector, uint32_t size_flags);
// What each online override replaced (the first add of an asset: a second one replaces the online copy, not the install), so the pack can
// be taken out again when its room is over (dissidia_mods_remove_override).
static std::map<std::string, dissidia::PackageMods::OverrideUndo> g_net_undo;
bool dissidia_mods_add_override(uint8_t* rdram, const std::string& asset, const std::string& file, uint32_t size) {
    std::lock_guard<std::recursive_mutex> lk(g_mods_mu);
    if (!g_built) return false;
    dissidia::IndexEntry e;
    dissidia::PackageMods::OverrideUndo u;
    if (!g_mods.add_override(asset, file, size, &e, &u)) return false;
    const std::string key = dissidia::normalize_asset_path(asset);
    const bool first = !g_net_undo.count(key);
    if (first) g_net_undo[key] = u;
    if (!dissidia_index_set_entry(rdram, e.crc, e.sector, e.size_flags)) {   // the game's index has no such entry: put ours back as it was
        dissidia::IndexEntry back;
        g_mods.restore_override(u, &back);
        if (first) g_net_undo.erase(key);
        return false;
    }
    g_active = true;
    { std::lock_guard<std::mutex> l2(g_lt_mu); g_by_sector.clear(); }
    std::fprintf(stderr, "[MODS] online pack: %s now served from %s (%u B, sector %u)\n", asset.c_str(), file.c_str(), size, e.sector);
    return true;
}
// net_packs.cpp, game thread: stop serving the online copy of `asset`; the entry reads as before the pack came (retail, or this player's own
// mod). False if there was no online copy or the game's index has no such entry.
bool dissidia_mods_remove_override(uint8_t* rdram, const std::string& asset) {
    std::lock_guard<std::recursive_mutex> lk(g_mods_mu);
    auto it = g_net_undo.find(dissidia::normalize_asset_path(asset));
    if (it == g_net_undo.end()) return false;
    dissidia::IndexEntry e;
    if (!g_mods.restore_override(it->second, &e)) return false;
    g_net_undo.erase(it);
    { std::lock_guard<std::mutex> l2(g_lt_mu); g_by_sector.clear(); }
    const bool ok = dissidia_index_set_entry(rdram, e.crc, e.sector, e.size_flags);
    std::fprintf(stderr, "[MODS] online pack: %s served as before the pack again (sector %u)%s\n", asset.c_str(), e.sector, ok ? "" : ", NOT in the game's index");
    return ok;
}
std::string dissidia_package_dir() { return g_data_dir; }

// ---- NT's scenes of an online match (scene_share.h) ----
DissidiaSceneOwn dissidia_nt_scenes_own() {
    std::lock_guard<std::recursive_mutex> lk(g_mods_mu);
    DissidiaSceneOwn out;
    out.can = g_built;
    out.on = g_scenes_on && g_built;
    if (!out.can) return out;
    for (const auto& o : g_mods.overrides()) {
        const std::string code = scene_code(o.asset);
        if (code.empty() || o.asset.back() != 'o' || !o.crc) continue;
        const bool original = o.file.find("/scenes/obj/") != std::string::npos;    // (Player Only then has no other version)
        if (g_scene_models.count(o.asset) && (original || !o.has_retail || g_scene_retail.count(o.asset))) out.models.insert(o.asset);
        else out.blocked.insert(code);
    }
    for (const auto& [code, rig] : g_scene_own) {
        const std::string f = std::filesystem::path(rig).replace_extension(".share").string();
        std::error_code ec;
        if (out.blocked.count(code)) continue;
        if (std::filesystem::exists(f, ec)) out.shares[code] = f; else out.blocked.insert(code);   // (none: made by an older converter)
    }
    return out;
}
void dissidia_nt_match_unserve(uint8_t* rdram) {
    std::lock_guard<std::recursive_mutex> lk(g_mods_mu);
    for (const std::string& a : g_match_models) { dissidia_mods_remove_override(rdram, a); g_scene_models.erase(a); }
    for (const std::string& c : g_match_codes) { g_scene_rigs.erase(c); g_scene_shots.erase(c); }
    auto& ps = asset_patches();
    ps.erase(std::remove_if(ps.begin(), ps.end(), [](const AssetPatch& p) { return p.match; }), ps.end());
    if (!g_match_codes.empty()) { g_scene_spans.clear(); std::fprintf(stderr, "[NTSCENES] the match's scenes are out again\n"); }
    g_match_models.clear(); g_match_codes.clear(); g_scene_agreed.clear(); g_scene_match = false;
}
void dissidia_nt_match_serve(uint8_t* rdram, const std::vector<DissidiaSceneUse>& uses) {
    std::lock_guard<std::recursive_mutex> lk(g_mods_mu);
    dissidia_nt_match_unserve(rdram);
    g_scene_match = true;
    for (const DissidiaSceneUse& u : uses) {
        for (int n = 1; n <= 9; n++) if (u.costumes >> n & 1u) g_scene_agreed["obj/p_" + u.code + "_" + std::to_string(n) + "p.gmo"] = dissidia::nt_hold_until(size_t(u.frames));
        if (u.rig.empty()) {
            if (const auto own = g_scene_own.find(u.code); !g_scenes_on && own != g_scene_own.end()) {   // off here, on for another player: its own files, for the match
                g_match_codes.push_back(u.code);
                g_scene_rigs[u.code] = own->second;
                g_scene_shots[u.code] = dissidia::nt_scene_shots(std::filesystem::path(own->second).replace_extension(".shots").string());
                scene_patch(u.code, own->second, true);
            }
            continue;
        }
        for (const auto& [asset, file] : u.models) {
            std::error_code ec;
            const auto size = std::filesystem::file_size(std::filesystem::u8path(file), ec);
            if (ec || !dissidia_mods_add_override(rdram, asset, file, uint32_t(size))) { std::fprintf(stderr, "[NTSCENES] %s could not be served\n", asset.c_str()); continue; }
            g_match_models.push_back(asset); g_scene_models.insert(asset);
        }
        g_match_codes.push_back(u.code);
        g_scene_rigs[u.code] = u.rig; g_scene_shots[u.code] = u.shots;
        scene_patch(u.code, u.rig, true);
    }
    g_scene_spans.clear();
}
float dissidia_nt_agreed_until(uint8_t* rdram, uint32_t side) {
    if (g_scene_agreed.empty()) return 0.f;
    const auto asset = [](const std::string& n) { return dissidia::normalize_asset_path("obj/" + n + ".gmo"); };
    float until = 0.f;
    std::string code;
    for (const std::string& n : dissidia_side_models(rdram, side, true)) if (const auto it = g_scene_agreed.find(asset(n)); it != g_scene_agreed.end()) { until = it->second; code = scene_code(it->first); }
    for (uint32_t s : {0u, 1u})      // as scene_fits, from what all machines know
        for (const std::string& n : dissidia_side_models(rdram, s)) if (scene_code(asset(n)) == code && !g_scene_agreed.count(asset(n))) return 0.f;
    return until;
}
// The package files `assets` (asset paths) will be loaded soon: they are brought into the system's file cache in the
// background, in this order (psp_readahead.h). Where a mod supplies a file, that one; what the package does not have is
// left out. Game thread; only reads the game's index.
extern bool dissidia_index_get_entry(uint8_t* rdram, uint32_t crc, uint32_t* sector, uint32_t* size_flags);
void dissidia_assets_read_ahead(uint8_t* rdram, const std::vector<std::string>& assets) {
    static const std::string package = psp_path_to_host("disc0:/PSP_GAME/USRDIR/DATA/PACKAGE.BIN");
    std::map<uint32_t, std::pair<std::string, uint32_t>> loose;   // crc -> the mod's file and its size
    std::vector<uint32_t> crcs;
    for (const std::string& a : assets) { crcs.push_back(dissidia::package_crc(dissidia::normalize_asset_path(a))); loose[crcs.back()]; }
    {
        std::lock_guard<std::recursive_mutex> lk(g_mods_mu);
        if (g_active) for (const auto& o : g_mods.overrides()) if (const auto it = loose.find(o.crc); it != loose.end()) it->second = {o.file, o.size};
    }
    for (const uint32_t crc : crcs) {
        const auto& own = loose[crc];
        uint32_t sector = 0, sf = 0;
        if (!own.first.empty()) psp_readahead(own.first, 0, own.second);
        else if (dissidia_index_get_entry(rdram, crc, &sector, &sf)) psp_readahead(package, uint64_t(sector) * dissidia::kSectorSize, sf & dissidia::kSizeMask);
    }
}
// hooks_index.cpp, game thread, after every index lookup (by name or by number): a lazy model file (PackageMods::bind) gets its place
// in the virtual PACKAGE.BIN now. -> false when `crc` is not a lazy file; else its entry as the game's index must read.
bool dissidia_mods_bind(uint32_t crc, uint32_t* sector, uint32_t* size_flags) {
    if (!g_lazy_on.load(std::memory_order_relaxed)) return false;
    std::lock_guard<std::recursive_mutex> lk(g_mods_mu);
    if (!g_mods.is_lazy(crc)) return false;
    dissidia::IndexEntry e;
    bool moved = false;
    if (!g_mods.bind(crc, &e, &moved)) return false;
    *sector = e.sector; *size_flags = e.size_flags;
    if (moved) {
        { std::lock_guard<std::mutex> l2(g_lt_mu); g_by_sector.clear(); }
        static int n = 0;
        if (n++ < 300)
            for (const auto& o : g_mods.overrides())
                if (o.crc == crc) { std::fprintf(stderr, "[MODS] placed %s at sector %u (%s)\n", o.asset.c_str(), e.sector, o.file.c_str()); break; }
    }
    return true;
}
void dissidia_add_asset_patch(const std::string& asset, std::function<bool(std::vector<uint8_t>&)> edit) {
    AssetPatch p;
    p.asset = asset;
    p.edit = std::move(edit);
    asset_patches().push_back(std::move(p));
}

// hooks_index.cpp: called by the index loader hook before the game reads PACKAGE_INFO.BIN. Builds the patched
// index (once) and returns its size in bytes, or 0 when no loose-file mods are active.
uint32_t dissidia_package_index_bytes(const std::string& psp_info_path) {
    if (!g_built) {
        std::string host = psp_path_to_host(psp_info_path.c_str());
        if (host.empty()) return 0;
        ensure_built(host);
    }
    return g_active ? (uint32_t)g_mods.patched_index().size() : 0;
}
bool dissidia_in_battle_overlay();   // framerate.cpp: a fight is loaded
void dissidia_package_index_extend(bool on) { g_index_capacity = on ? dissidia::kIndexExtendedBytes : dissidia::kIndexBufferBytes; }

void dissidia_install_mod_io() {
    // network notices: in a fight under the top edge (clear of the HUD), in the menus at the bottom edge (every other place holds a heading or a list there)
    if (!ENV_HOT("PSPRECOMP_NET_NOTICE_Y_OLD")) psp_net_notice_set_y_fn(+[]() -> int { return dissidia_in_battle_overlay() ? 34 : -4; });
    psp_adhoc_set_retail_veto(+[]() -> const char* {   // sceNetAdhocInit in PPSSPP-compatible mode: a gameplay mod that was applied at start would desync the match
        const char* k = ENV_HOT("PSPRECOMP_RETAIL_MODS");
        if (k && k[0] == '1') return nullptr;
        return g_gameplay_loaded.load() ? "PPSSPP-compatible mode: gameplay mods are loaded in this run and would desync the match. Restart the game (they are turned off from the start in this mode)." : nullptr;
    });
    if (const char* e = ENV_HOT("PSPRECOMP_LOAD_TRACE")) g_lt_on = !(e[0] == '0');
    if (g_lt_on) { std::atexit(load_trace_dump); psp_on_quit(load_trace_dump); }
    PspIoPolicy policy{};
    policy.classify_open = classify_open;
    policy.overlay_read = overlay_read;
    policy.remap_disc_path = remap_disc_path;
    policy.remap_ms_path = dissidia_dlc_remap_ms;
    psp_io_set_policy(policy);
    // The settings menu offers a Voice row once a Japanese voice pack has been extracted (tools/jp_audio.py).
    psp_settings_set_voice_hook({+[]() { return is_dir(work_parent() + "/voice_jp"); }});
    PspTexPackHook th{};   // Settings > Graphics > Texture Pack: the installed packs (psp_texpacks.h) or a mod folder's textures/
    th.available = +[]() {
        if (!psp_texpacks_list(mods_dir()).empty()) return true;
        for (const std::string& r : mod_roots()) if (is_dir(r + "/textures")) return true;
        return false;
    };
    th.mods_dir = +[]() { return mods_dir(); };
    dissidia_texpack_download_register(th);   // Download Dissidia Recomp HD when it is not installed (texpack_download.cpp)
    psp_settings_set_texpack_hook(th);
    if (const std::string vd = work_parent() + "/voice_jp"; voice_jp_on() && !start_old() && is_dir(vd)) dissidia::package_mods_prescan(vd);
    dissidia_texpack_autoupdate_start(+[]() { return mods_dir(); });   // bring an installed recomp-hd pack up to date in the background
    // Settings > Mods > Install ISO Patch (.xdelta): xdelta_import.cpp
    dissidia_modzip_register_installers();      // (the Install a Mod row: .zip, folder, then the ISO patch)
    dissidia_xdelta_register_installer();
    dissidia_dlc_register_installers();
    dissidia_transfer_register();
    // Texture packs (runtime/include/psp_tex_pack.h): the one applied of those under <mods>/texpacks (psp_texpacks.h:
    // chosen in Settings, or the newest), plus the textures/ of each installed mod folder that is on. Without any pack,
    // <mods>/textures (dumps).
    psp_texpack_set_dir_provider([]() -> std::string {
        const std::string d = psp_texpacks_active_dir(mods_dir());
        return d.empty() ? mods_dir() + "/textures" : d;
    });
    psp_texpack_set_extra_dirs_provider([]() -> std::vector<std::string> {
        std::vector<std::string> v;
        // While a pack is applied, loose <mods>/textures/<id>.png (e.g. an added character's HD menu pictures) join it
        // too, ahead of the mod folders. Only the top level is read, so dumps in textures/dump/ never count. Without a
        // pack <mods>/textures is the pack itself. Off in PPSSPP-compatible mode.
        const std::string active = psp_texpacks_active_dir(mods_dir());
        if (!retail_gate() && !active.empty() && active != mods_dir() + "/textures" && is_dir(mods_dir() + "/textures"))
            v.push_back(mods_dir() + "/textures");
        for (const std::string& r : mod_roots()) if (is_dir(r + "/textures")) v.push_back(r + "/textures");
        return v;
    });
    psp_texpack_start();
    // FX shader overrides (runtime/include/psp_fx_shader.h, FX_SHADERS.md) live under <mods>/fx_shaders.
    psp_fx_set_dir_provider([]() -> std::string { return mods_dir() + "/fx_shaders"; });
}
