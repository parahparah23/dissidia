#version 450
layout(std140, set = 0, binding = 0) uniform PspUniforms {
    int u_xform;
    float u_psize;
    mat4 u_world;
    mat4 u_view;
    mat4 u_proj;
    vec4 u_uvxf;
    int u_skin;
    mat4 u_bones[8];
    int u_lit;
    int u_lflags;
    int u_nl;
    vec4 u_lc[4];
    vec4 u_lt[20];
    int u_texture_enable__i;
    int u_tex_func;
    int u_tex_rgba__i;
    int u_tex_double__i;
    vec3 u_tex_env;
    int u_alpha_double__i;
    int u_alpha_test_enable__i;
    int u_alpha_test_ref;
    int u_alpha_test_mask;
    int u_alpha_test_func;
    float u_fx_time;
    float u_fx_ticks;
    float u_fx_age;
    float u_fx_age_ticks;
    float u_fx_life_ticks;
    float u_fx_progress;
    mat4 u_fx_world;
    mat4 u_fx_view;
    mat4 u_fx_proj;
    vec3 u_fx_camera;
    vec3 u_fx_origin;
    vec2 u_fx_screen_size;
    vec4 u_fx_viewport;
    int u_fx_has_world;
    int u_fx_has_normal;
    float u_fx_env_scale;
    vec3 u_key_dir;
    float u_key;
    float u_wrap;
    float u_threshold;
    float u_edge;
    float u_bands;
    vec3 u_light;
    vec3 u_shadow;
    float u_shadow_sat;
    float u_spec;
    float u_spec_size;
    float u_rim;
    float u_rim_width;
    vec3 u_rim_dir;
    vec3 u_rim_colour;
    float u_mat_on;
    float u_bump;
    float u_metal;
};
#define u_texture_enable (u_texture_enable__i != 0)
#define u_tex_rgba (u_tex_rgba__i != 0)
#define u_tex_double (u_tex_double__i != 0)
#define u_alpha_double (u_alpha_double__i != 0)
#define u_alpha_test_enable (u_alpha_test_enable__i != 0)




// ---- psprecomp FX shader preamble (psp_fx_manifest.cpp) ----
layout(location = 0) in vec2 v_texcoord;     // GE texture coordinates (after the GE UV scale/offset)
layout(location = 1) in vec4 v_color;        // GE vertex colour (after lighting): the FEP colour/alpha keys
layout(location = 2) in vec3 v_fx_opos;      // model-space position (GPU-transform draws; clip-space xyz otherwise)
layout(location = 3) in vec3 v_fx_wpos;      // world-space position (0 on CPU-transformed draws)
layout(location = 4) in vec3 v_fx_wnormal;   // world-space vertex normal (0 when the vertex has none)
layout(location = 5) in vec2 v_fx_uv;        // raw vertex UV (before the GE UV scale/offset)

layout(set = 1, binding = 0) uniform sampler2D u_texture;


























layout(set = 1, binding = 1) uniform sampler2D u_fx_screen;


layout(location = 0) out vec4 frag_color;

#define texture2D texture

// The colour the uber-shader would produce before alpha/colour test.
vec4 fx_ge_color() {
    vec4 color = v_color;
    if (u_texture_enable) {
        vec4 tex = texture(u_texture, v_texcoord);
        if (u_tex_func == 0) { color.rgb *= tex.rgb; if (u_tex_rgba) color.a *= tex.a; }
        else if (u_tex_func == 1) { color.rgb = u_tex_rgba ? mix(color.rgb, tex.rgb, tex.a) : tex.rgb; }
        else if (u_tex_func == 2) { color.rgb = mix(color.rgb, u_tex_env, tex.rgb); if (u_tex_rgba) color.a *= tex.a; }
        else if (u_tex_func == 3) { color.rgb = tex.rgb; if (u_tex_rgba) color.a = tex.a; }
        else if (u_tex_func == 4) { color.rgb += tex.rgb; if (u_tex_rgba) color.a *= tex.a; }
        if (u_tex_double) color.rgb = min(color.rgb * 2.0, vec3(1.0));
    }
    return color;
}
// Envelope / tint driven by the FEP colour keys, in the game's own scale: the
// GE's colour doubling (0x80 = 1.0) and 2*src-alpha blend factors applied.
float fx_env() { return clamp(v_color.a * u_fx_env_scale, 0.0, 1.0); }
vec3 fx_tint() { return u_tex_double ? v_color.rgb * 2.0 : v_color.rgb; }
// Lab-style UV: the mesh's own UV on 3D draws, the GE texture coordinates on sprites.
vec2 fx_uv() { return u_fx_has_world != 0 ? v_fx_uv : v_texcoord; }
// Eye direction (towards the camera) and surface normal in world space. Without
// vertex normals the normal is taken from the mesh origin (right for spheres).
vec3 fx_view_dir() { return u_fx_has_world != 0 ? normalize(u_fx_camera - v_fx_wpos) : vec3(0.0, 0.0, 1.0); }
vec3 fx_normal() {
    if (u_fx_has_normal != 0 && dot(v_fx_wnormal, v_fx_wnormal) > 1e-12) return normalize(v_fx_wnormal);
    if (u_fx_has_world != 0) { vec3 d = v_fx_wpos - u_fx_origin; if (dot(d, d) > 1e-12) return normalize(d); }
    return vec3(0.0, 0.0, 1.0);
}
// 1 at the silhouette, 0 facing the camera (three.js labs: 1 - |dot(N, V)|).
float fx_rim() { return 1.0 - abs(dot(fx_normal(), fx_view_dir())); }
vec2 fx_screen_uv() { return gl_FragCoord.xy / u_fx_screen_size; }
float fx_saturate(float x) { return clamp(x, 0.0, 1.0); }
float fx_ease(float t) { t = clamp(t, 0.0, 1.0); return t * t * (3.0 - 2.0 * t); }
// ---- end of preamble ----
#line 1
// Live lighting for a character body (docs/character-lighting.md, charmod_light.py).
// Cel shading in the style of Dissidia Duellum's models: the body falls into a lit tone and a shadow tone with a crisp
// (anti-aliased) edge between them, the shadow tone is the colour itself, darker and richer (not grey), with a small
// hard highlight on bright parts and a thin rim light round the silhouette. The light follows the camera, so the body
// reads the same from every angle. The game's own colour (painted texture x vertex colour x stage ambient, the GE's
// 2x) stays the base, so stage fades and hit flashes still work. Without vertex normals (a body built before
// lighting, or a CPU-transformed draw) the draw is the game's, unchanged.
















layout(set = 1, binding = 2) uniform sampler2D u_mat;



// the normal map's normal in world space, on a tangent frame from the screen derivatives (the vertices carry no
// tangents): Schueler, "Normal Mapping Without Precomputed Tangents"
vec3 lit_bump(vec3 N, vec2 nxy) {
    vec3 dp1 = dFdx(v_fx_wpos), dp2 = dFdy(v_fx_wpos);
    vec2 du1 = dFdx(v_texcoord), du2 = dFdy(v_texcoord);
    vec3 p2 = cross(dp2, N), p1 = cross(N, dp1);
    vec3 T = p2 * du1.x + p1 * du2.x;
    vec3 B = p2 * du1.y + p1 * du2.y;
    float m = max(dot(T, T), dot(B, B));
    if (m < 1e-20) return N;
    float k = inversesqrt(m);
    vec2 t = (nxy * 2.0 - 1.0) * u_bump;
    return normalize(T * k * t.x + B * k * t.y + N * sqrt(max(1.0 - dot(t, t), 0.05)));
}

float lit_luma(vec3 c) { return dot(c, vec3(0.299, 0.587, 0.114)); }
float lit_step(float x, float at, float e) { return smoothstep(at - e, at + e, x); }

vec4 fx_shade() {
    vec4 base = fx_ge_color();
    if (u_fx_has_normal == 0 || u_fx_has_world == 0) return base;
    vec3 N = fx_normal();
    if (!gl_FrontFacing) N = -N;
    vec4 mat = u_mat_on > 0.5 ? texture(u_mat, v_texcoord) : vec4(0.5, 0.5, 0.0, 1.0);
    if (u_mat_on > 0.5 && u_bump > 0.0) N = lit_bump(N, mat.rg);
    vec3 V = fx_view_dir();
    vec3 Nv = normalize(mat3(u_fx_view) * N);
    vec3 Vv = normalize(mat3(u_fx_view) * V);

    // light: wrapped lambert, then stepped into tones with a crisp, screen-space anti-aliased edge
    float h = clamp((dot(Nv, u_key_dir) + u_wrap) / (1.0 + u_wrap), 0.0, 1.0);
    float e = max(u_edge, fwidth(h) * 0.75);
    float t;
    if (u_bands >= 2.0) {
        float n = floor(u_bands + 0.5) - 1.0;       // edges between the tones
        t = 0.0;
        for (int k = 0; k < 3; k++) {
            if (float(k) >= n) break;
            t += lit_step(h, u_threshold + float(k) * (1.0 - u_threshold) / n, e);
        }
        t /= n;
    } else {
        t = h;
    }
    vec3 lum = vec3(lit_luma(base.rgb));
    vec3 rich = clamp(mix(lum, base.rgb, 1.0 + u_shadow_sat), 0.0, 1.0);
    vec3 shadowed = rich * u_shadow;
    vec3 lit = base.rgb * u_light;
    vec3 col = mix(base.rgb, mix(shadowed, lit, t), u_key);

    // metal (material map): colour from reflections tinted by the paint (sky above, ground below) and a highlight
    // tinted the same, sharper the smoother it is, so a metal suit reads deep and glossy instead of flat paint
    float metal = mat.b * u_metal;
    if (metal > 0.0) {
        vec3 R = reflect(-Vv, Nv);
        float gloss = 1.0 - clamp(mat.a, 0.0, 1.0);
        float env = mix(0.25, 1.35, smoothstep(-0.5, 0.9, R.y));
        float hm = max(dot(Nv, normalize(u_key_dir + Vv)), 0.0);
        float sp = pow(hm, mix(6.0, 80.0, gloss)) * mix(0.3, 1.6, gloss);
        vec3 tint = clamp(mix(lum, base.rgb, 1.6), 0.0, 1.0);       // reflections off coloured metal: richer than its paint
        vec3 mcol = tint * env * mix(0.55, 1.0, t) + tint * sp * u_light * 1.5;
        col = mix(col, mcol, metal * u_key);
    }

    // hard highlight, lit side only, on bright parts (hair, metal, skin): not on dark cloth
    vec3 H = normalize(u_key_dir + Vv);
    float sc = mix(0.995, 0.88, clamp(u_spec_size, 0.0, 1.0));
    float hs = dot(Nv, H);
    float spec = lit_step(hs, sc, max(0.006, fwidth(hs))) * t * smoothstep(0.3, 0.75, lum.r) * u_spec;
    col += u_light * spec * 0.5;

    // rim: a thin light edge round the silhouette, on the rim light's side
    float fres = 1.0 - abs(dot(Nv, Vv));
    float side = clamp(dot(normalize(Nv.xy + 1e-5), normalize(u_rim_dir.xy + 1e-5)) * 0.75 + 0.25, 0.0, 1.0);
    float rw = clamp(u_rim_width, 0.01, 1.0);
    float rim = lit_step(fres, 1.0 - rw, max(0.03, fwidth(fres))) * side * u_rim;
    // the stage's ambient fades darken the game colour (fx_tint 1.0 = normal): the rim fades with them
    float amb = clamp(lit_luma(fx_tint()), 0.0, 1.0);
    col += u_rim_colour * rim * amb * mix(0.45, 1.0, lum.r);
    return vec4(min(col, vec3(1.0)), base.a);
}


// ---- psprecomp FX shader epilogue ----
void main() {
    vec4 c = fx_shade();
    // Without it a clear texel still writes depth (an eyelid's open cell hides the eyeball drawn after it).
    if (u_alpha_test_enable) {
        int a = int(clamp(c.a, 0.0, 1.0) * 255.0 + 0.5) & u_alpha_test_mask;
        int r = u_alpha_test_ref & u_alpha_test_mask;
        int f = u_alpha_test_func;
        bool pass = f == 1 || (f == 2 && a == r) || (f == 3 && a != r) || (f == 4 && a < r) ||
                    (f == 5 && a <= r) || (f == 6 && a > r) || (f == 7 && a >= r);
        if (!pass) discard;
    }
    if (u_alpha_double) c.a = min(c.a * 2.0, 1.0);
    frag_color = c;
}
