// games/dissidia/runtime/nt_scenes.h: Dissidia NT's intro, victory and defeat scenes (tools/ntmod/scenes.py).
//
// An NT body model carries NT's motions after 012's own (NT_<012 motion's name>), and p_<code>.scenes next to it is the fighter's camera
// rig (obj/d_<code>.gmo) with NT's shots. With Settings > Mods > "NT Intro and Victory Scenes" on, hooks_io.cpp serves both in place of
// 012's while the game reads the files. Nothing on disk changes.
#pragma once
#include <cstdint>
#include <string>
#include <vector>

namespace dissidia {

/// The part of a GMO that differs when each NT_<x> motion changes places with <x> (the motions are found by number, so <x>'s number then
/// plays NT's). Empty bytes: the model has none, or is damaged.
struct SceneSpan { uint64_t at = 0; std::vector<uint8_t> bytes; };
SceneSpan nt_scene_motions(const std::string& gmo_path);

/// Where a moveset file (.objx: 'ARC\x01') holds the camera rig (entry type 2). False: none.
bool nt_scene_rig_at(const std::vector<uint8_t>& objx, uint32_t* at, uint32_t* size);

/// The player's own first shot of the intro lasts as long as NT's (185 frames, scenes.py INTRO_SHOTS, instead of 30) in a stage's map archive ('ENCO',
/// docs/battle-engine/intro-camera.md). Returns the steps changed.
constexpr uint16_t kIntroTicks = 370;
int nt_scene_intro_steps(std::vector<uint8_t>& mpk);

}  // namespace dissidia
