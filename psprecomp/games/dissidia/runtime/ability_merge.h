// games/dissidia/runtime/ability_merge.h: merges the install/abilities.add of mod folders into main.bin and the ability
// name / help text files (format and reference: tools/ability_add.py; C++ must give the same bytes,
// tests/run_ability_merge_test.sh). Pure C++17, no runtime dependencies.
#pragma once

#include <cstdint>
#include <map>
#include <string>
#include <vector>

namespace dissidia {

struct AbilityAdds {
    std::string folder;                              // the mod folder's name (log lines)
    uint32_t names_base = 0, help_base = 0;          // text ids >= these are local to the file
    int built_charid = 0;                            // 'built-charid N': the charId the file was built at (0 = fixed ids, nothing to relocate)
    std::vector<std::vector<std::string>> ops;       // chrp / obj / wpnp / ablt / chrl / amas lines, split at spaces
    std::map<std::string, std::map<int, std::u16string>> names, helps;   // lang -> local id -> text
    std::vector<uint16_t> ability_ids() const;       // ids of the 'ablt' records it adds / replaces
};

// Moves the additions of the character built at `built_charid` to charId `to`: its chrp / objentry / wpnp charId, the
// owner byte and every own ability id ((charId << 8) | n) of the ablt, chrl and amas lines. A no-op when built_charid
// is 0 or equals `to`.
void ability_adds_relocate(AbilityAdds* a, int to);

bool ability_adds_parse(const std::string& text, const std::string& folder, AbilityAdds* out, std::string* err);

struct MergeFiles {
    std::vector<uint8_t> main;                       // main.bin (MPK)
    // game path -> bytes: general_archive/main/<lang>/main_lang.bin and text/<lang>/mess_pk_customize_ability_0.bin
    std::map<std::string, std::vector<uint8_t>> text;
};

// Applies `adds` in order to `base`. `out` gets the new main.bin and every text file that gained records. false (with
// *err): a base file that cannot be read (the merge then changes nothing).
bool ability_merge(const MergeFiles& base, const std::vector<AbilityAdds>& adds, MergeFiles* out, std::string* log, std::string* err);


// ---- menu packs and mess text, shared with extras_merge.cpp (same code as the merge's own copies)
struct MenuPak { std::vector<uint8_t> magic; uint16_t ver = 1; uint32_t base = 0; std::vector<std::vector<uint8_t>> blobs; };
bool menu_pak_parse(const std::vector<uint8_t>& d, MenuPak* out, std::string* err);
std::vector<uint8_t> menu_pak_build(const MenuPak& p);
bool mess_text_records(const std::vector<uint8_t>& entry, std::vector<std::u16string>* out, std::string* err);
std::vector<uint8_t> mess_text_build(const std::vector<std::u16string>& t);   // plain layout when it fits, else OFF4

}  // namespace dissidia

// hooks_io.cpp: the abilities each mod folder adds (install/abilities.add), folders that are on and off (roster.cpp: moves of retail characters).
struct DissidiaFolderAbilities { std::string folder; bool on; std::vector<uint16_t> ids; };
std::vector<DissidiaFolderAbilities> dissidia_folder_abilities();
