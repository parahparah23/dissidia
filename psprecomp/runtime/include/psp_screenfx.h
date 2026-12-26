// Screen-space scene effects run on the finished 3D scene of a displayed buffer, before the game's own glow chain and
// the HUD are drawn over it (so neither is darkened or reflected): SSAO, contact shadows, screen-space reflections.
// Render (GL) thread only.
#pragma once
#include <functional>
#include "psp_gl.h"
#include "psp_par_copy.h"

int psp_fx_ssao();               // 0 off, 1..3 strength; PSPRECOMP_SSAO / settings 'ssao'
void psp_fx_set_ssao(int level);
int psp_fx_contact();            // 0 off, 1..3 strength; PSPRECOMP_CONTACT_SHADOWS / settings 'contact_shadows'
void psp_fx_set_contact(int level);
int psp_fx_ssr();                // 0 off, 1..3 strength; PSPRECOMP_SSR / settings 'ssr'
void psp_fx_set_ssr(int level);

/// True when any of the effects is on.
bool psp_screenfx_active();
/// Whether a frame with the effects that are on can be recorded and replayed (psp_ge_draw.h "Frame replay").
bool psp_screenfx_replays();
/// Once per present: the effects' textures go when all effects have been off for PSP_FX_IDLE_PRESENTS presents (psp_post.h).
void psp_screenfx_idle();
/// The game module reports the stage being fought (-1 = unknown / no battle); used for per-stage lighting looks.
void psp_set_stage_id_provider(int (*fn)());
int psp_stage_id();
/// Keep the stage's settled geometry in the ray-traced scene for the whole battle (true unless the stage is on the destructible-objects blacklist).
bool psp_stage_keeps_geometry();
/// Stage light editing (see psp_screenfx.cpp "Stage lights"). Returns true when the key was consumed.
enum {
    PSP_LIGHT_LEFT = 0, PSP_LIGHT_RIGHT, PSP_LIGHT_FWD, PSP_LIGHT_BACK, PSP_LIGHT_DOWN, PSP_LIGHT_UP,   // held: move the selected light (camera relative)
    PSP_LIGHT_RAD_DOWN, PSP_LIGHT_RAD_UP, PSP_LIGHT_INT_DOWN, PSP_LIGHT_INT_UP,                       // held: radius / intensity
    PSP_LIGHT_FAST,                                                                                  // held: 4x speed (not an action itself)
    PSP_LIGHT_NEAREST, PSP_LIGHT_COPY_COLOR, PSP_LIGHT_GLOW,
    PSP_LIGHT_DROP, PSP_LIGHT_REMOVE, PSP_LIGHT_TOGGLE_EDIT, PSP_LIGHT_PREV, PSP_LIGHT_NEXT, PSP_LIGHT_DIST_UP, PSP_LIGHT_DIST_DOWN,
};
bool psp_stage_light_input(int what, bool down);
bool psp_stage_light_edit_get();             // edit mode (the Debug > Light Editor row)
void psp_stage_light_edit_set(bool on);
/// "Copy colour" hand-off between the light editor and the scene capture (render thread): a pending request gives the light's world position;
/// the capture answers with the colour (RGB 0..1) of the triangle nearest to it and the distance.
bool psp_stage_light_pick_request(float* p);
void psp_stage_light_pick_result(const float* rgb, float dist);
/// Pickups that emit light (Dissidia: EX cores): fills up to `max` world positions, returns how many are in the world right now.
void psp_set_pickup_lights_provider(int (*fn)(float (*xyz)[3], int max));
/// Lights from glowing effects on / off at run time (psp_ge_draw.cpp; test scripts use it for an A/B inside one run).
void psp_fx_lights_set(bool on);
/// Effect-light multipliers: 0 = brightness, 1 = reach (1 = default). Settings > Debug changes them live.
float psp_fx_light_scale(int which);
void psp_fx_light_set_scale(int which, float v);
bool psp_player_pos(float* xyz);   // the provider below, false without one
/// Glowing stage pieces (a texture + vertex format marked in the light editor, `glow` lines in stage_lights.txt), render thread.
/// find: the current stage's glow for that texture, spec = r g b radius intensity. has: the stage has any.
bool psp_stage_glow_find(uint32_t tex_hash, uint32_t vtype, float* spec);
bool psp_stage_has_glow();
/// How strongly a stage piece shines in HDR (`shine` lines in stage_lights.txt, else the built-in ones): 1..4 times its own light, 0 = not marked. Render thread.
int psp_stage_shine(uint32_t tex_hash, uint32_t vtype);
int psp_stage_glow_version();   // changes with the stage and when its glowing pieces are edited
/// G key: while a pick is pending, the light's position (p may be null to just ask); the capture answers with the nearest drawn piece.
bool psp_stage_glow_pick_point(float* p);
void psp_stage_glow_pick_result(uint32_t tex_hash, uint32_t vtype, float dist);
void psp_set_player_pos_provider(bool (*fn)(float* xyz));   // world position of the human fighter (for "select the nearest light")

/// What the scene was drawn with (the last 3D draw of the buffer).
struct ScreenFxScene {
    float proj[16];        // PSP projection matrix, column-major
    float view[12];        // PSP view matrix, 4x3 column-major (3 floats per column, the last column the translation)
    float near_z, far_z;   // glDepthRange of the scene's draws
    float clear_z;         // what the buffer's depth was cleared to (the sky / background)
    const float *was_view = nullptr, *was_proj = nullptr;   // recorded for replay: the camera of the frame before (null: none)
    int late = -1;         // and the projection's number for the late turn (ge_shader_set_late)
    bool rt_fx = false;    // psp_rt.h: the scene also has an effects layer (blended draws), traced by the reflection
    GLuint fx_color = 0;   // screen-space effects layer (psp_ge_draw.cpp fxl_*): blended draws, RGBA8 (alpha = coverage) + depth texture; 0 = none
    GLuint fx_depth = 0;
    bool rt_ready = false; // psp_rt.h: this frame's world-space triangles are built; the contact shadow uses ray queries
    bool refl_table = false;   // psp_refl_table.h is active: only surfaces in the reflectivity mask reflect (none without triangles)
    const float* refl_tris = nullptr;   // the reflective draws' triangles (psp_ge_draw.cpp g_rml_tris): per vertex clip x y z w + material byte
    int refl_nverts = 0;
    const float *refl_tris_was = nullptr, *refl_mesh_was = nullptr;   // recorded for replay: both lists on the frame before (null: they stand still)
    const float* refl_mesh = nullptr;   // the stage meshes' part of them: each vertex once (the same five numbers) and the triangles by number
    const uint32_t* refl_mesh_idx = nullptr;
    int refl_mesh_nverts = 0, refl_mesh_n = 0;
    // Or, usually, those as they lie in the stage meshes' own buffers (position first in a vertex of refl_piece_stride bytes): triangles n numbers from byte
    // `at` on, which use the vertices lo..hi; `now` / `was` (recorded for replay) take the position to clip space, column-major.
    struct ReflPiece { float now[16], was[16]; float mat; size_t at; int n; uint32_t lo, hi; };
    const ReflPiece* refl_pieces = nullptr; size_t n_refl_pieces = 0;
    GLuint refl_piece_vbo = 0, refl_piece_ibo = 0; int refl_piece_stride = 0;
    bool fighters = false;     // there are fighter triangles (material byte 1): the shadow pass leaves out a fighter's own body
    bool fighters_inline = false;              // some of them are in refl_tris
    const PspTriPart* fighter_parts = nullptr;   // the others: indexed, the same five floats per vertex
    size_t n_fighter_parts = 0;
    int n_glow_lights = 0;     // lights from glowing stage pieces (psp_ge_draw.cpp glow_draw): same layout as fx_lights
    float glow_lights[12][9];
    int n_fx_lights = 0;       // lights from glowing effects (psp_ge_draw.cpp fx_blob_lights): x y z, r g b, radius, intensity, clear
    float fx_lights[8][9];
    // One eye's picture in a target that holds both side by side (proj and view are that eye's own then):
    int x0 = 0, target_w = 0;          // its first column; the whole target's width (0: this is all of it)
    const float* refl_to = nullptr;    // refl_tris / refl_mesh / refl_pieces: (clip x, clip y, 1, clip w) -> this eye's clip space; null: they are in it
    std::function<bool()> grass;       // draws the grass again as it was drawn, for the whole target; none: psp_grass_draw_again(view)
    int eye = 0, eye_at = -1;          // recorded for replay: which eye, and the entry of the eye table (vkgl.h take_eye_uniform) with view, view_inv, proj, its inverse, refl_to. -1: not
    float edge[4] = {};                // what the lens shows: tangents at the left, bottom, right, top edge. The effects fade out away from its middle. All 0: they do not
    float fx_lights_was[8][9]; // the same ones on the scene before
};

/// Apply the effects to the colour of `fbo` (w x h texels, colour texture `color_tex`, depth renderbuffer attached).
/// Leaves GL state the caller must treat as clobbered: glc::invalidate(), ge_texture_invalidate_bind_cache(),
/// ge_shader_note_external_program(), and the framebuffer binding is the caller's to restore.
void psp_screenfx_run(GLuint fbo, GLuint color_tex, int w, int h, const ScreenFxScene& scene);
