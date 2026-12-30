// games/dissidia/runtime/nt_scenes.h: Dissidia NT's intro, victory and defeat scenes (tools/ntmod/scenes.py).
//
// An NT body model carries NT's motions after 012's own (NT_<012 motion's name>), and p_<code>.scenes next to it is the fighter's camera
// rig (obj/d_<code>.gmo) with NT's victory and defeat shots. With Settings > Mods > "NT Intro and Victory Scenes" on, hooks_io.cpp serves both in place of
// 012's while the game reads the files. Nothing on disk changes.
#pragma once
#include <cstdint>
#include <map>
#include <memory>
#include <string>
#include <vector>

namespace dissidia {

/// The part of a GMO that differs when each NT_<x> motion changes places with <x> (the motions are found by number, so <x>'s number then
/// plays NT's). Empty bytes: the model has none, or is damaged.
struct SceneSpan { uint64_t at = 0; std::vector<uint8_t> bytes; };
SceneSpan nt_scene_motions(const std::string& gmo_path);

/// The words to change (place in the file -> value) so that a fighter's model has the disc model's bones and no more: NT's finger joints, tails and hems come
/// behind them. Their skin goes with the last bone of the disc's above them. Empty: it has no more, or (why) it is built in another way.
/// Online the bone count is part of the fight: a fighter that not every player has with the joints must have the disc's on all of them.
std::map<uint32_t, uint32_t> nt_plain_words(const std::vector<uint8_t>& gmo, const std::vector<uint8_t>& disc, std::string* why);

/// Where a moveset file (.objx: 'ARC\x01') holds the camera rig (entry type 2). False: none.
bool nt_scene_rig_at(const std::vector<uint8_t>& objx, uint32_t* at, uint32_t* size);

/// NT's camera in the intro (p_<code>.shots next to the model, scenes.py): one place a frame, 30 a second, in the fighter's own space.
/// It is only drawn: 012's camera goes on underneath, since fighters are steered by it (replays, online).
struct NtShots {
    struct Frame { float eye[3], look[3], up[3], fov, cut; };   // vertical field of view in degrees; cut: a new shot starts here
    std::map<uint32_t, std::vector<Frame>> scripts;             // 1100 the intro, 1110 the "vs" picture
    struct Feather { float tick; uint32_t bone; };
    std::vector<Feather> feathers;                              // in the intro, by time: a feather falls from the bone (Ultimecia, Sephiroth)
    struct Part { uint32_t script; float tick; uint32_t bone, shown; };
    std::vector<Part> parts;                                    // parts NT draws other than 012 (Gabranth's joined swords), by script and time
    struct Cut { uint32_t script; float tick; };
    std::vector<Cut> cuts;                                      // where the pose jumps in any of the four scenes (camera cuts), by script and time
    std::vector<uint32_t> held;                                 // the bones that follow the motion in the scenes, not the game's springs (capes hung as cloth, drape.py)
    /// The pose jumped since the last call, at motion time `was` of script `was_script`: a scene began, a cut came, or its motion went back to a cut to loop.
    bool jumped(uint32_t was_script, float was, uint32_t script, float ticks) const {
        if (script != was_script) return true;
        for (const Cut& c : cuts) if (c.script == script && c.tick <= ticks && c.tick > (ticks < was ? ticks - 4.f : was)) return true;
        return false;
    }
    /// The place at a motion time in ticks (1/60 s). False: none for this script.
    bool at(uint32_t script, float ticks, Frame* out) const;
    /// NT shows none of the weapons 012 has here. False: one, or 012's own choice is left.
    bool no_parts(uint32_t script, float ticks) const {
        std::map<uint32_t, bool> on;
        for (const Part& p : parts) if (p.script == script && p.tick <= ticks) on[p.bone] = p.shown != 0;
        for (const auto& p : on) if (p.second) return false;
        return !on.empty();
    }
};
NtShots nt_scene_shots(const std::string& path);   // empty: no such file, or a damaged one
NtShots nt_scene_shots(const std::vector<uint8_t>& bytes);

/// NT's voices and sound effects of the scenes (p_<code>.sounds next to the model, tools/ntmod/sound.py), and the words of each script's line.
struct NtSounds {
    struct Cue { uint32_t script, clip, language, voice; float tick, volume; };   // tick: motion time, 1/60 s
    std::vector<Cue> cues;
    std::vector<std::shared_ptr<const std::vector<int16_t>>> clips;               // mono, 44.1 kHz; null: only for the other language
    std::map<uint32_t, std::u16string> lines;
    bool has(uint32_t script) const { for (const Cue& c : cues) if (c.script == script) return true; return false; }
    bool speaks(uint32_t script) const { for (const Cue& c : cues) if (c.script == script && c.voice) return true; return false; }
};
/// With the speech of one language (1 English, 2 Japanese). Empty: no such file, or a damaged one.
NtSounds nt_scene_sounds(const std::vector<uint8_t>& bytes, uint32_t language);

/// How long the game's flow is held for the rest of NT's intro: 012 leaves the pose after 158 ticks. 0: not.
constexpr float kHoldFrom = 140.f, kIntroEnd = 158.f;
inline float nt_hold_until(size_t frames) { const float over = 2.f * float(frames) - 2.f - kIntroEnd; return over > 0.f ? kHoldFrom + over : 0.f; }

}  // namespace dissidia
