// psp_draw_variant.h — draws of a replacement model that exist in several variants, one shown at a time (format and build:
// games/dissidia/tools/ntmod/mouth.py, the .face files).
//
// A .face file lists the draws of a model's mouth copies (one per mouth shape) and the draws that show the face animation's
// texture. When such a texture draw goes by, the runtime reads one texel of its texture (the game's face animation copies a
// marker cell there, one colour per shape) and keeps the shape it names; the copy draws that follow are drawn only when they
// are of that shape. Draws are recognised like psp_model_lod's (vertex format, count, first vertices, and a probe where the
// copies differ). Drawing only: nothing the game reads changes.
#pragma once
#include <cstdint>
#include <string>

/// Register a .face file (loaded at once; a second registration of the same path is ignored).
void psp_draw_variant_add(const std::string& path);
/// Any registered at all.
bool psp_draw_variant_any();
/// Called by the GE draw path for every skinned, non-through draw before it is drawn. Returns true when the draw is to be skipped.
bool psp_draw_variant_skip(uint8_t* rdram, int count);
