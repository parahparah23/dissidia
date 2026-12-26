// Test stub: ge_texture_id_of (psp_ge_texture.cpp) for test_ge_vertex, which links psp_ge_vertex.cpp without the texture cache.
// 0 = no content id, so no texture counts as a HUD texture.
#include <cstdint>
struct GeState;
uint64_t ge_texture_id_of(const GeState&) { return 0; }
// ... and ge_draw_through_ip_scale (psp_ge_draw.cpp): 2D marks that follow a fighter, drawn without a renderer.
void ge_draw_through_ip_scale(float, float) {}
