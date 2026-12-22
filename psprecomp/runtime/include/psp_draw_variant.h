// psp_draw_variant.h — draws of a replacement model that exist in several variants, one shown at a time (format and build:
// games/dissidia/tools/ntmod/mouth.py, the .face files).
//
// A .face file lists the draws of a model's mouth copies (one per shape) and the draws of the face animation's texture.
// At such a texture draw the runtime reads a marker texel (one colour per shape) and then draws only the copies of that
// shape. Draws are recognised like psp_model_lod's. Drawing only: nothing the game reads changes.
#pragma once
#include <cstdint>
#include <string>

/// Register a .face file (loaded at once; a second registration of the same path is ignored).
void psp_draw_variant_add(const std::string& path);
/// Any registered at all.
bool psp_draw_variant_any();
/// Called by the GE draw path for every skinned, non-through draw before it is drawn. Returns true when the draw is to be skipped.
bool psp_draw_variant_skip(uint8_t* rdram, int count);
