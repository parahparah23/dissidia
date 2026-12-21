// games/dissidia/runtime/extras_merge.h — added characters that ship as self-contained mod folders (install/roster.txt
// with a slot-less line, install/menu_add/<code>/menu.txt + pictures, abilities.add built at some charId).
//   * assigns each one a free charId (stable: <mods>/.slots.json code -> charId),
//   * gives the Quick Battle select pack entries, text records and the other menu pack indices (all derived from the charId),
//   * merges the pictures / names into the packs (served from <mods>/.merged/), see docs/roster.md "Added characters: runtime slots".
// Pure C++17 apart from the mods-dir queries (hooks_io.cpp).
#pragma once

#include <cstdint>
#include <functional>
#include <map>
#include <string>
#include <vector>

namespace dissidia {

struct MenuAdd {
    std::map<std::string, std::string> pic;           // kind -> file path (aliases '@kind' resolved)
    std::map<std::string, std::u16string> name;       // language -> display name
    int retail_logo = -1;                              // 0..12: the game's own series logo (no logo picture of its own)
    bool any() const { return !pic.empty() || !name.empty(); }
};

struct ExtraPlan {
    std::string folder, install, code, rest;           // rest: the roster tokens after the like (behaviour keys, nm=...)
    int like = 9, charId = 0, built = 0;
    bool baked = false;                                // numeric slot in roster.txt (older package): kept, never moved
    MenuAdd menu;
    int g3_tile = -1, g3_art = -1, g3_artl = -1, g3_name = -1, g3_logo = -1;   // entries of menu_pk_free_battle_gim_3
    int text = -1;                                      // record of the name in mess_pk_chara_select_0 entry 0
    std::string line() const;                           // the roster line parse_spec reads
};

// The folders that are on, in name order: charIds and menu ids assigned (computed once; writes <mods>/.slots.json).
const std::vector<ExtraPlan>& extras_plan();
// Characters skipped for lack of room (log + <mods>/.extras.txt note).
const std::vector<std::string>& extras_skipped();
// The charId a code has (0 = none) and the charIds of mods-root roster lines.
int extras_charid_of(const std::string& code);
// The charId an abilities.add of this folder is moved to (0 = leave as built).
int extras_folder_charid(const std::string& folder_install);

using ReadAssetFn = std::function<bool(const std::string& asset, std::vector<uint8_t>* out)>;
using PutFileFn = std::function<void(const std::string& rel, const std::vector<uint8_t>&)>;
// Writes the merged packs and text files (game paths under by_crc/ or text/). Returns the number of files written.
int extras_merge_menus(const ReadAssetFn& read_base, const PutFileFn& put, std::string* log);

}  // namespace dissidia
