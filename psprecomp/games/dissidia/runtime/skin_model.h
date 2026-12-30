// games/dissidia/runtime/skin_model.h - checks a costume model (GMO) from outside and gives it the retail travel and hit bones (docs/formats.md).
//
// A costume model carries every animation of its fighter. The `trans_include` bone holds how far the fighter travels, so a costume with
// other curves there changes a fight. skin_model_travel puts the curves of the disc's own model back.
// Pure C++17 without runtime dependencies (host test: tests/run_skin_model_test.sh).
#pragma once
#include <cstdint>
#include <string>
#include <vector>

namespace dissidia_skins {

/// True when every size, reference, curve and vertex index of the model stays inside it and inside the game's limits. Else *why says what is wrong.
bool skin_model_check(const std::vector<uint8_t>& gmo, std::string* why, size_t max = 3u << 20);
/// The same for the aura file (.exex) of a costume: 1 to 8 whole records.
bool skin_aura_check(const std::vector<uint8_t>& exex);
/// Gives every motion the retail model has the retail length, rate and `trans_include` curves. False (gmo unchanged) if a motion or the bone is missing.
bool skin_model_travel(std::vector<uint8_t>* gmo, const std::vector<uint8_t>& retail, std::string* why);
/// True when every retail motion is there with the same length, rate and `trans_include` curves, to the byte.
bool skin_model_same_travel(const std::vector<uint8_t>& gmo, const std::vector<uint8_t>& retail);

/// NT's scenes in a model (nt_scenes.h) or camera file another player sent. True when nothing but them differs from the disc's: every motion past the
/// retail ones is NT's version of an intro, "vs", victory or defeat motion with that motion's own travel, which leaves the moves of the fight alone ...
bool skin_model_only_scenes(const std::vector<uint8_t>& gmo, const std::vector<uint8_t>& retail);
/// ... and in the camera file everything but the victory and defeat shots is the disc's to the byte: the fighters are steered by the others.
bool skin_rig_only_scenes(const std::vector<uint8_t>& rig, const std::vector<uint8_t>& retail);

/// Hits follow the disc's skeleton, never the skin's: when one of `bones` (or a parent) is another one or moves in another way than on the
/// disc, all of them get a hidden copy of the disc's bone with all its curves, at the end of the bones of every model in the file
/// (docs/formats.md "Hit bones"). skin_hits.cpp makes the game read those. Curves that nothing uses go, to make room.
/// Call it after skin_model_travel. False (gmo unchanged): no room, or it came with hidden bones that are not the disc's.
bool skin_model_hits(std::vector<uint8_t>* gmo, const std::vector<uint8_t>& retail, const std::vector<int>& bones, std::string* why, size_t max = 3u << 20);
/// True when the model has exactly the hidden bones it needs.
bool skin_model_same_hits(const std::vector<uint8_t>& gmo, const std::vector<uint8_t>& retail, const std::vector<int>& bones);
/// The bones that hit volumes, throws and aim read: from the fighter's .objx (section 5) and the disc's model (head, waist, feet). Sorted.
std::vector<int> skin_hit_bones(const std::vector<uint8_t>& objx, const std::vector<uint8_t>& retail);
inline constexpr char kHitBone[] = "_hit_";
inline constexpr uint32_t kHitMark = 0x54480000u;   // + its number + 1: the mask of drawn parts of a hidden bone (it has none). The names are gone once the game has loaded a model.

}  // namespace dissidia_skins
