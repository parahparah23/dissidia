#pragma once
// Ray-queried shadows hook between the renderer-independent runtime and the Vulkan layer (docs/VULKAN_PORT.md).
// The Vulkan layer fills this in at start when the device has ray query; on GL it stays empty.
#include <cstdint>
#include <cstring>
#include "psp_par_copy.h"

struct PspRtHooks {
    /// True when a scene can be set (ray query device, layer active).
    bool (*available)() = nullptr;
    /// Build this frame's acceleration structure from world-space triangles (9 floats each) into the layer's current
    /// command stream, for later draws declaring `uniform accelerationStructureEXT`. tri_cols (optional RGBA8 per
    /// triangle, R low) is read as rt_tri_col[] (set 2 binding 1). fx_* (blended effects) is a second instance for
    /// reflections only (rt_fx_col[], binding 2); it casts no shadows.
    ///
    /// st_* is static stage geometry, rebuilt only when st_version changes; its colours come first in rt_tri_col[]
    /// (index = instance custom index + primitive index).
    /// xyz_was / fx_was (null: no motion): recorded for replay (vkgl.h takes), the same triangles on the frame before.
    ///
    /// parts: more triangles of the scene, indexed (the fighters: their vertices go to the graphics card once each,
    /// straight from where the capture workers wrote them). They come before xyz, their colours too.
    bool (*set_scene)(const float* xyz, uint32_t tri_count, const uint32_t* tri_cols, const float* fx_xyz, uint32_t fx_tri_count, const uint32_t* fx_cols,
                 const float* st_xyz, uint32_t st_count, const uint32_t* st_cols, uint64_t st_version, const float* xyz_was, const float* fx_was, const PspTriPart* parts, size_t nparts) = nullptr;
    /// Set by the Vulkan layer whenever it is active: why ray tracing is not available on this GPU (null / empty = available).
    const char* (*unavailable_reason)() = nullptr;
    /// psp_rt_level_for of this GPU.
    int (*default_level)() = nullptr;
};
extern PspRtHooks g_psp_rt;
enum class PspGpuKind { discrete, integrated, other };
/// The level (0 off .. 3 high) a GPU with ray query starts with while the player has not chosen one.
inline int psp_rt_level_for(PspGpuKind kind, const char* name, double vram_gb) {
    if (kind == PspGpuKind::other || std::strstr(name, "GTX")) return 0;   // a CPU (llvmpipe), a GeForce GTX: ray query without hardware for it
    if (kind == PspGpuKind::integrated) return 0;                          // Steam Deck, phones: Low takes a third to half of their frame rate in a 3v3 (docs/GRAPHICS.md)
    return vram_gb >= 9.5 ? 3 : 2;                                         // memory as the measure of the card's class
}
/// Graphics built into the processor, by its GL_RENDERER: "Vulkan: integrated" (our own layer), the Deck ("AMD Custom GPU 0932"), "AMD Radeon
/// Graphics", "AMD Radeon(TM) Vega 8 Graphics", "AMD Radeon 780M". A card of the RX, Pro or VII line is not; one older than those counts as built in.
inline bool psp_gpu_integrated_name(const char* n) {
    if (!n) return false;
    if (std::strstr(n, "integrated") || std::strstr(n, "Custom GPU") || std::strstr(n, "Intel")) return true;
    return std::strstr(n, "Radeon") && !std::strstr(n, " RX") && !std::strstr(n, " Pro") && !std::strstr(n, " PRO") && !std::strstr(n, " VII");
}
/// User switch (settings row "Ray-Traced Shadows", env PSPRECOMP_VK_RT=0..3 / saved `rt_shadow_level`; not chosen: the GPU's level). Takes effect at once: the layer always
/// creates the ray-query device when the GPU has it (desktop), this only decides whether scenes are captured and used.
bool psp_rt_enabled();
void psp_rt_set_enabled(bool on);   // on = Medium
int psp_rt_softness();              // 0..4 shadow edge softness (sharp, firm (default), normal, soft, very soft): the half-angle of the light disc the rays are spread over
void psp_rt_set_softness(int level);
float psp_rt_soft_angle();          // that level as the shader's disc half-angle (PSPRECOMP_RT_SOFT=<float> overrides the default level only)
int psp_rt_quality();               // 0 off, 1 low (1 hard ray), 2 medium (3 soft rays), 3 high (6 soft rays)
void psp_rt_set_quality(int q);
/// Text for the settings row when ray tracing cannot be used (never empty then).
const char* psp_rt_unavailable_reason();
/// Ray tracing is available and switched on: contact shadows are replaced by it.
inline bool psp_rt_active();
/// User switch "Ray-Traced Reflections" (env PSPRECOMP_VK_RT_REFL=0..3 / saved `rt_refl_level`; not chosen: the GPU's level): the floor reflection is
/// a ray query along the reflected view ray instead of the screen-space march, so it also shows what is off screen or
/// hidden.
bool psp_rt_refl_enabled();
void psp_rt_refl_set_enabled(bool on);   // on = Medium
int psp_rt_refl_quality();               // 0 off, 1 low (opaque geometry only), 2 medium (+ effects layer), 3 high (+ 3 jittered rays, a glossy blur)
void psp_rt_refl_set_quality(int q);
inline bool psp_rt_available() { return g_psp_rt.available && g_psp_rt.available(); }
inline bool psp_rt_active() { return psp_rt_available() && psp_rt_enabled(); }
/// Settings row "Effect Reflections" (saved `rt_refl_fx`, env PSPRECOMP_RT_REFL_FX=0/1): spell / beam effects in the ray-traced reflection.
/// On by default; used from Medium up (Low traces solid geometry only).
bool psp_rt_refl_fx_enabled();
/// Character Shadows: 0 Off (no ray-traced shadow on fighters), 1 Soft (stage shadows + its own body partly, softened), 2 Sharp (like the stage). Saved as rt_char_shadows.
int psp_rt_char_shadows();
void psp_rt_char_set_shadows(int v);
void psp_rt_refl_fx_set_enabled(bool on);
inline bool psp_rt_refl_active() { return psp_rt_available() && psp_rt_refl_enabled(); }
/// Either ray-traced effect is on: the draw path captures this frame's triangles.
void psp_rt_request_dump();   // F9: log every 3D draw of the next frame ([RTDUMP] lines on stderr)
/// Debug option, off by default: one bounce of ray-traced indirect light (PSPRECOMP_RT_GI=1).
bool psp_rt_gi_enabled();
inline bool psp_rt_gi_active() { return psp_rt_available() && psp_rt_gi_enabled(); }
inline bool psp_rt_scene_wanted() { return psp_rt_available() && (psp_rt_enabled() || psp_rt_refl_enabled() || psp_rt_gi_enabled()); }
