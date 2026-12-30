// games/dissidia/runtime/player_models.cpp — Settings > Mods > "HD Models: Player Only".
//
// A replacement fighter model much heavier than retail (the NT ports: ~48k triangles against a few thousand) costs the
// phone most of its frame in the captures that skin every vertex on the CPU (contact shadows, ray-traced reflections).
// With this option on, only the player's fighter (and its assist) is drawn with the mod's model; every other fighter
// that uses the same files gets the retail model.
//
// How:
//   * hooks_io.cpp builds the package overrides with PackageMods::set_keep_retail(is_fighter_model_asset): every overridden
//     obj/p_<code>_<n>p.gmo / _a.gmo is moved to virtual sectors, so the retail bytes stay where the retail index entry
//     points, and that entry is kept (Override::retail). dissidia_player_models_set_retail gets them.
//   * The game finds a file by name with FUN_088713E4 (hooks_index.cpp find_hook). Before the lookup, a model file
//     (obj/P_GST130_2P.gmo) is matched against the battle setup: each side's block (0x09AFB8A0 + side * 0x1060) holds the
//     object table id of its fighter's model (+0xF3A) and of its assist (+0xF3E); the object table entry has the name
//     (P_GST130_2P) at +36. A name that only another side uses gets a copy of the retail entry (a small guest block) in
//     place of the mod's. A name the player's side uses, or one no side names (menus, story scenes), keeps the mod's.
//   * Online (ad-hoc session) "the player" is this copy's own fighter: the game's net object (session + 0x10D8) holds its index at
//     +0x44 (comm_battle.cpp dissidia_comm_local_side); a watcher keeps every model. Each copy chooses for its own screen: the model
//     only changes what is drawn (the skeleton, moves and hit data come from the .objx). Tag team extra fighters are not matched
//     (no side block): they keep the mod's model.
// The mirror match gives the second fighter another costume (P_GST130_2P), so a mirror works; two sides with the same
// costume both keep the mod's model. PSPRECOMP_PLAYER_ONLY_MODELS=0/1 overrides the saved setting (tests).
#include "psp_memory.h"
#include "psp_env_hot.h"
#include "psp_settings.h"
#include "hle/psp_hle.h"
#include "hle/psp_hle_adhoc.h"
#include "package_mods.h"

#include <cctype>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <map>
#include <set>
#include <string>

int dissidia_comm_local_side();   // comm_battle.cpp: this copy's fighter online (-1: none / watcher)

namespace {

const PspModOption kOpt = {
    "HD Models: Player Only",
    "Who uses a mod's model. Online each player chooses for their own screen."
    "\n=On: only your own fighter and its assist, which is much faster on phones.\n=Off: every fighter.",
    "player_only_models",
    false,
};

bool g_on = false;
std::map<std::string, dissidia::IndexEntry> g_retail;   // "P_GST130_2P" -> the retail entry
std::map<std::string, uint32_t> g_guest;                 // its copy in guest memory
uint32_t g_block = 0;

uint32_t r32(const uint8_t* rd, uint32_t a) { uint32_t v; std::memcpy(&v, rd + psp_off(a), 4); return v; }
uint16_t r16(const uint8_t* rd, uint32_t a) { uint16_t v; std::memcpy(&v, rd + psp_off(a), 2); return v; }
bool ok(uint32_t a) { return a >= 0x08800000u && a < 0x0A000000u; }

std::string obj_name(uint8_t* rd, uint32_t id) {   // the object table entry's name (P_GST130_2P), "" = none
    const uint32_t t = r32(rd, 0x089D4968u); if (!ok(t)) return {};
    const uint32_t h = r32(rd, t); if (!ok(h)) return {};
    const uint32_t n = r32(rd, h + 4u);
    for (uint32_t i = 0; i < n && i < 4000u; i++) {
        const uint32_t r = h + 8u + 0x44u * i;
        if (r16(rd, r) != id) continue;
        const char* s = reinterpret_cast<const char*>(rd + psp_off((r + 36u)));
        return std::string(s, strnlen(s, 16));
    }
    return {};
}

std::set<std::string> side_names(uint8_t* rd, uint32_t side, bool fighter_only = false) {
    const uint32_t b = 0x09AFB8A0u + 0x1060u * side;
    std::set<std::string> out;
    for (uint32_t off : {0xF3Au, 0xF3Eu}) {
        if (fighter_only && off != 0xF3Au) break;
        const uint16_t id = r16(rd, b + off);
        if (id == 0xFFFF || (id == 0 && off != 0xF3Au)) continue;   // 0 is Cloud's first costume.  shortcut: as an assist he reads as none, tell them apart when an option needs it
        std::string n = obj_name(rd, id);
        if (!n.empty()) out.insert(n);
    }
    return out;
}

std::string stem_of(const std::string& path) {   // "obj/P_GST130_2P.gmo" -> "P_GST130_2P"; "" when not a model file
    std::string u = path;
    for (char& c : u) c = static_cast<char>(std::toupper(static_cast<unsigned char>(c)));
    if (u.compare(0, 4, "OBJ/") != 0 || u.size() < 9 || u.compare(u.size() - 4, 4, ".GMO") != 0) return {};
    return u.substr(4, u.size() - 8);
}

int g_side = 0;   // the player's side at the last served_retail

bool served_retail(uint8_t* rd, const std::string& s) {   // model s gets its retail version: only the other side's fighter uses it
    if (!g_on || !g_retail.count(s)) return false;
    g_side = 0;
    if (psp_adhoc_in_session()) {   // online: this copy's own fighter (the game's net object); a watcher keeps every model
        g_side = dissidia_comm_local_side();
        if (g_side < 0) return false;
    }
    return !side_names(rd, static_cast<uint32_t>(g_side)).count(s) && side_names(rd, static_cast<uint32_t>(1 - g_side)).count(s);
}

}  // namespace

void dissidia_player_models_register() {   // once; later calls do nothing
    static bool done = false;
    if (done) return;
    done = true;
    psp_settings_add_mod_option(kOpt);
    const char* e = ENV_HOT("PSPRECOMP_PLAYER_ONLY_MODELS");
    g_on = e && e[0] ? e[0] != '0' : psp_mod_option_on(kOpt);
    if (g_on) std::fprintf(stderr, "[PMODELS] HD models for the player only: on\n");
}

/// The names of the models a side of the battle setup uses, fighter and assist ("P_GST130_2P") or only the fighter, and whether one gets its retail version.
std::set<std::string> dissidia_side_models(uint8_t* rd, uint32_t side, bool fighter_only) { return side_names(rd, side, fighter_only); }
bool dissidia_model_served_retail(uint8_t* rd, const std::string& name) { return served_retail(rd, name); }

bool dissidia_player_models_on() { return g_on; }

void dissidia_player_models_set_retail(const std::vector<dissidia::Override>& ovs) {
    g_retail.clear();
    for (const auto& o : ovs) {
        if (!o.has_retail) continue;
        std::string s = stem_of(o.asset);
        if (s.empty()) continue;
        g_retail[s] = o.retail;
    }
    if (!g_retail.empty()) std::fprintf(stderr, "[PMODELS] %zu fighter model file(s) keep their retail version for the other fighters\n", g_retail.size());
}

// find_hook (hooks_index.cpp): the guest address of an index entry to use in place of the lookup of `path`, or 0.
uint32_t dissidia_player_models_redirect(uint8_t* rd, const std::string& path) {
    if (!g_on || g_retail.empty()) return 0;
    const std::string s = stem_of(path);
    if (s.empty() || !served_retail(rd, s)) return 0;
    if (!g_block) {
        g_block = psp_kmem_bump_alloc_named(static_cast<uint32_t>(g_retail.size() * 12u + 64u), "PLAYER_MODELS_RETAIL");
        if (!g_block) { std::fprintf(stderr, "[PMODELS] no guest memory for the retail entries: off\n"); g_on = false; return 0; }
        uint32_t a = g_block;
        for (const auto& kv : g_retail) {
            const uint32_t w[3] = {kv.second.crc, kv.second.sector, kv.second.size_flags};
            std::memcpy(rd + psp_off(a), w, sizeof w);
            g_guest[kv.first] = a; a += 12;
        }
    }
    std::fprintf(stderr, "[PMODELS] %s: the other side's fighter, retail model (this copy plays side %d%s)\n", path.c_str(), g_side, psp_adhoc_in_session() ? ", online" : "");
    return g_guest[s];
}
