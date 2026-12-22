// psp_model_lod.h — far-distance stand-in models for high-detail replacement models (format: games/dissidia/tools/model_lod.py).
//
// A .lod file pairs a replacement model with the model it replaced (draw recognition, bone mapping, original meshes and
// textures). While such a fighter is small on screen, the original is drawn instead, posed by the same matrices. Files
// live in guest memory the game never sees (psp_kmem). Drawing only.
#pragma once
#include <cstdint>
#include <string>

/// Register a .lod file (loaded on first use). Called by the game module for every replacement model that has one.
void psp_model_lod_add(const std::string& path);
/// Any registered at all (the game module shows its settings row only then).
bool psp_model_lod_any();
/// On / off (default on; PSPRECOMP_MODEL_LOD=0 forces off, =2 forces every matched fighter to the stand-in: testing).
void psp_model_lod_set_enabled(bool on);

/// Called by the GE draw path for every skinned, non-through draw before it is drawn. Returns true when the draw is to
/// be skipped (its fighter is far: the stand-in was, or will be, drawn through `emit`, which draws with the current GE
/// state).
bool psp_model_lod_draw(uint8_t* rdram, uint32_t frame, int prim_type, int count, void (*emit)(uint8_t* rdram, int prim_type, int count));
