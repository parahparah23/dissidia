// Test stub: psp_ge.cpp's re-simulation flag and HUD mark (the render queue sets them per list); test_render_queue does not link the GE.
#include <cstdint>
bool g_ge_skip_draws = false;
uint32_t g_ge_hud_mark = 0;
bool g_ge_hud_hidden = false;
uint32_t ge_draw_take_hud_mark() { return 0; }
