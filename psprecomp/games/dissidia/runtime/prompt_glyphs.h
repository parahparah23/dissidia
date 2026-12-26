// games/dissidia/runtime/prompt_glyphs.h — the PSP's buttons on the screens this module adds (tag team, training, results), shown as the device in
// use has them (psp_input_prompts), like the game's own symbols (button_prompts.cpp). Any thread.
#pragma once
#include <string>
#include <vector>
#include "menu_layer.h"
#include "psp_runtime.h"

namespace dissidia {

// What is printed on the button or key that presses a PSP button (PspPromptButton), for running text: "A", "LB", "SPACE", "Cross".
std::string prompt_word(int button);
// `text` with {cross} {circle} {square} {triangle} {l} {r} {start} {select} replaced by those words.
std::string prompt_text(const std::string& text);
// The button drawn centred on (cx, cy): a face button as a disc of radius r, any other button or key as tall with its word on it, at most `max_w` wide
// (0: as wide as the word needs). dim: greyed.
void prompt_glyph(MenuLayer& layer, int button, float cx, float cy, float r, bool dim = false, float max_w = 0.f);
float prompt_glyph_width(MenuLayer& layer, int button, float r);

// Shapes, in design units with smooth edges: a rounded box shaded top to bottom, a disc (ring > 0: only a ring that thick), lines (pairs of points).
void layer_round_box(MenuLayer& layer, float x0, float y0, float x1, float y1, float rad, LayerColor top, LayerColor bot);
void layer_disc(MenuLayer& layer, float cx, float cy, float r, LayerColor c, float ring = 0.f);
void layer_lines(MenuLayer& layer, const std::vector<float>& seg, float thick, LayerColor c);

}  // namespace dissidia
