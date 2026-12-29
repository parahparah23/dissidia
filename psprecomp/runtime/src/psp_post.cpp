// Present-time post-processing, see include/psp_post.h.
#include "psp_perf.h"
#include "psp_env_hot.h"
#include "psp_post.h"
#include "psp_android.h"
#include "psp_smaa_data.h"

#include <string>

#include <atomic>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <cmath>
#include <algorithm>

namespace {

std::atomic<int> g_aa{-1}, g_sharp{-1}, g_up{-1};

int env_int(const char* name, int dflt) {
    const char* v = std::getenv(name);
    if (!v || !v[0]) return dflt;
    return std::atoi(v);
}

const char* const k_vs = R"GLSL(
out vec2 v_uv;
void main() {
    // One oversized triangle covering the viewport.
    vec2 p = vec2(float((gl_VertexID << 1) & 2), float(gl_VertexID & 2));
    v_uv = p;
    gl_Position = vec4(p * 2.0 - 1.0, 0.0, 1.0);
}
)GLSL";

const char* const k_fs = R"GLSL(
in vec2 v_uv;
out vec4 o_color;
uniform sampler2D u_tex;
uniform vec2 u_size;        // source size in texels
uniform float u_scale;      // output pixels per source texel (horizontal)
uniform int u_mode;         // 0 bilinear, 1 sharp bilinear, 2 bicubic (Catmull-Rom)
uniform int u_aa;           // 1 = FXAA, 2 = with the long reach it had before
uniform float u_sharp;      // 0 = off, else contrast-adaptive sharpening amount 0..1

vec3 fetch(vec2 uv) { return texture(u_tex, uv).rgb; }
float luma(vec3 c) { return dot(c, vec3(0.299, 0.587, 0.114)); }

vec3 bicubic(vec2 uv) {
    vec2 tc = uv * u_size;
    vec2 t1 = floor(tc - 0.5) + 0.5;
    vec2 f = tc - t1;
    vec2 w0 = f * (-0.5 + f * (1.0 - 0.5 * f));
    vec2 w1 = 1.0 + f * f * (-2.5 + 1.5 * f);
    vec2 w2 = f * (0.5 + f * (2.0 - 1.5 * f));
    vec2 w3 = f * f * (-0.5 + 0.5 * f);
    vec2 s12 = w1 + w2;
    vec2 t12 = (t1 + w2 / s12) / u_size;
    vec2 t0 = (t1 - 1.0) / u_size;
    vec2 t3 = (t1 + 2.0) / u_size;
    vec3 c = fetch(vec2(t0.x, t0.y)) * (w0.x * w0.y) + fetch(vec2(t12.x, t0.y)) * (s12.x * w0.y) + fetch(vec2(t3.x, t0.y)) * (w3.x * w0.y)
           + fetch(vec2(t0.x, t12.y)) * (w0.x * s12.y) + fetch(vec2(t12.x, t12.y)) * (s12.x * s12.y) + fetch(vec2(t3.x, t12.y)) * (w3.x * s12.y)
           + fetch(vec2(t0.x, t3.y)) * (w0.x * w3.y) + fetch(vec2(t12.x, t3.y)) * (s12.x * w3.y) + fetch(vec2(t3.x, t3.y)) * (w3.x * w3.y);
    return max(c, vec3(0.0));
}

vec3 center(vec2 uv) {
    if (u_mode == 2) return bicubic(uv);
    if (u_mode == 1 && u_scale > 1.0) {
        // Sharp bilinear: the blend between two texels is squeezed into about one output pixel.
        vec2 t = uv * u_size;
        vec2 fl = floor(t);
        vec2 cd = fract(t) - 0.5;                       // distance from the texel centre
        float rr = 0.5 - 0.5 / u_scale;                 // flat region around the centre
        vec2 f = (cd - clamp(cd, -rr, rr)) * u_scale + 0.5;
        return fetch((fl + f) / u_size);
    }
    return fetch(uv);
}

void main() {
    vec2 inv = 1.0 / u_size;
    vec3 m = center(v_uv);
    if (u_aa != 0) {
        // FXAA (the compact edge-directed blend): taps one texel away along the detected edge.
        vec3 nw = fetch(v_uv + vec2(-1.0, -1.0) * inv), ne = fetch(v_uv + vec2(1.0, -1.0) * inv);
        vec3 sw = fetch(v_uv + vec2(-1.0, 1.0) * inv),  se = fetch(v_uv + vec2(1.0, 1.0) * inv);
        float lnw = luma(nw), lne = luma(ne), lsw = luma(sw), lse = luma(se), lm = luma(m);
        float lmin = min(lm, min(min(lnw, lne), min(lsw, lse)));
        float lmax = max(lm, max(max(lnw, lne), max(lsw, lse)));
        vec2 dir = vec2(-((lnw + lne) - (lsw + lse)), (lnw + lsw) - (lne + lse));
        float reduce = max((lnw + lne + lsw + lse) * (0.25 / 8.0), 1.0 / 128.0);
        float rcp = 1.0 / (min(abs(dir.x), abs(dir.y)) + reduce);
        float reach = u_aa == 2 ? 8.0 : 2.0;             // texels; longer ones cross the strokes of small text
        dir = clamp(dir * rcp, vec2(-reach), vec2(reach)) * inv;
        vec3 a = 0.5 * (fetch(v_uv + dir * (1.0 / 3.0 - 0.5)) + fetch(v_uv + dir * (2.0 / 3.0 - 0.5)));
        vec3 b = a * 0.5 + 0.25 * (fetch(v_uv + dir * -0.5) + fetch(v_uv + dir * 0.5));
        float lb = luma(b);
        m = (lb < lmin || lb > lmax) ? a : b;
    }
    if (u_sharp > 0.0) {
        // Contrast-adaptive sharpening (after AMD CAS): sharpen less where the neighbourhood is already contrasty.
        vec3 n = fetch(v_uv + vec2(0.0, -1.0) * inv), s = fetch(v_uv + vec2(0.0, 1.0) * inv);
        vec3 w = fetch(v_uv + vec2(-1.0, 0.0) * inv), e = fetch(v_uv + vec2(1.0, 0.0) * inv);
        vec3 mn = min(m, min(min(n, s), min(w, e)));
        vec3 mx = max(m, max(max(n, s), max(w, e)));
        vec3 amp = sqrt(clamp(min(mn, 1.0 - mx) / max(mx, vec3(1e-4)), 0.0, 1.0));
        vec3 wgt = amp * (-1.0 / mix(8.0, 5.0, u_sharp));
        m = clamp((m + wgt * (n + s + w + e)) / (1.0 + 4.0 * wgt), 0.0, 1.0);
    }
    o_color = vec4(m, 1.0);
}
)GLSL";

GLuint g_prog = 0, g_vao = 0, g_sampler_lin = 0, g_sampler_nn = 0;
bool g_failed = false;
GLint u_tex = -1, u_size = -1, u_scale = -1, u_mode = -1, u_aa = -1, u_sharp = -1;

GLuint compile(GLenum type, const char* body) {
    const char* src[2] = {PSP_GLSL_VERSION, body};
    GLuint s = glCreateShader(type);
    glShaderSource(s, 2, src, nullptr);
    glCompileShader(s);
    GLint ok = 0;
    glGetShaderiv(s, GL_COMPILE_STATUS, &ok);
    if (!ok) {
        char log[1024];
        glGetShaderInfoLog(s, sizeof log, nullptr, log);
        std::fprintf(stderr, "[POST] %s shader failed:\n%s\n", type == GL_VERTEX_SHADER ? "vertex" : "fragment", log);
        glDeleteShader(s);
        return 0;
    }
    return s;
}

bool ensure_program() {
    if (g_prog) return true;
    if (g_failed) return false;
    GLuint vs = compile(GL_VERTEX_SHADER, k_vs), fs = vs ? compile(GL_FRAGMENT_SHADER, k_fs) : 0;
    if (!vs || !fs) { g_failed = true; if (vs) glDeleteShader(vs); return false; }
    GLuint p = glCreateProgram();
    glAttachShader(p, vs);
    glAttachShader(p, fs);
    glLinkProgram(p);
    glDeleteShader(vs);
    glDeleteShader(fs);
    GLint ok = 0;
    glGetProgramiv(p, GL_LINK_STATUS, &ok);
    if (!ok) {
        char log[1024];
        glGetProgramInfoLog(p, sizeof log, nullptr, log);
        std::fprintf(stderr, "[POST] link failed:\n%s\n", log);
        glDeleteProgram(p);
        g_failed = true;
        return false;
    }
    g_prog = p;
    u_tex = glGetUniformLocation(p, "u_tex");
    u_size = glGetUniformLocation(p, "u_size");
    u_scale = glGetUniformLocation(p, "u_scale");
    u_mode = glGetUniformLocation(p, "u_mode");
    u_aa = glGetUniformLocation(p, "u_aa");
    u_sharp = glGetUniformLocation(p, "u_sharp");
    glGenVertexArrays(1, &g_vao);
    glGenSamplers(1, &g_sampler_lin);
    glGenSamplers(1, &g_sampler_nn);
    for (int i = 0; i < 2; ++i) {
        const GLuint s = i ? g_sampler_nn : g_sampler_lin;
        const GLint f = i ? GL_NEAREST : GL_LINEAR;
        glSamplerParameteri(s, GL_TEXTURE_MIN_FILTER, f);
        glSamplerParameteri(s, GL_TEXTURE_MAG_FILTER, f);
        glSamplerParameteri(s, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
        glSamplerParameteri(s, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
    }
    std::fprintf(stderr, "[POST] program ready\n");
    return true;
}

// ---- AMD FidelityFX Super Resolution 1 (EASU + RCAS), MIT, third_party/fsr1 -----------------------------------------------
// A plain-GLSL port of FsrEasuF / FsrRcasF (fp32 only: desktop GL, Vulkan layer and GLES): textureGather is replaced by
// texelFetch with the same 12-tap layout. The picture is in display (gamma) space here, as FSR expects; HDR expansion
// and grade run later, in the final pass.
const char* const k_fsr_common = R"GLSL(
uniform sampler2D u_tex;
uniform vec2 u_isize;   // texel size of u_tex (float: the GL-on-Vulkan layer has no glUniform2i)
uniform vec2 u_ratio;    // EASU: source texels per output pixel
uniform vec2 u_org;      // origin of the output rectangle in window pixels
uniform float u_rcas;    // RCAS: 2^-stops (the sharpening attenuation)
out vec4 o_color;
vec3 ld(ivec2 p) { return max(texelFetch(u_tex, clamp(p, ivec2(0), ivec2(u_isize) - ivec2(1)), 0).rgb, vec3(0.0)); }
float lum2(vec3 c) { return c.b * 0.5 + (c.r * 0.5 + c.g); }
)GLSL";

const char* const k_fsr_easu = R"GLSL(
float rcpLo(float a) { return uintBitsToFloat(0x7ef07ebbu - floatBitsToUint(a)); }
float rsqLo(float a) { return uintBitsToFloat(0x5f347d74u - (floatBitsToUint(a) >> 1u)); }
void easuTap(inout vec3 aC, inout float aW, vec2 off, vec2 dir, vec2 len, float lob, float clp, vec3 c) {
    vec2 v = vec2(off.x * dir.x + off.y * dir.y, off.x * -dir.y + off.y * dir.x);
    v *= len;
    float d2 = min(v.x * v.x + v.y * v.y, clp);
    float wB = 2.0 / 5.0 * d2 - 1.0;
    float wA = lob * d2 - 1.0;
    wB *= wB; wA *= wA;
    wB = 25.0 / 16.0 * wB - (25.0 / 16.0 - 1.0);
    float w = wB * wA;
    aC += c * w; aW += w;
}
void easuSet(inout vec2 dir, inout float len, vec2 pp, bool biS, bool biT, bool biU, bool biV, float lA, float lB, float lC, float lD, float lE) {
    float w = 0.0;
    if (biS) w = (1.0 - pp.x) * (1.0 - pp.y);
    if (biT) w = pp.x * (1.0 - pp.y);
    if (biU) w = (1.0 - pp.x) * pp.y;
    if (biV) w = pp.x * pp.y;
    float dc = lD - lC, cb = lC - lB;
    float lenX = rcpLo(max(abs(dc), abs(cb)));
    float dirX = lD - lB;
    dir.x += dirX * w;
    lenX = clamp(abs(dirX) * lenX, 0.0, 1.0);
    len += lenX * lenX * w;
    float ec = lE - lC, ca = lC - lA;
    float lenY = rcpLo(max(abs(ec), abs(ca)));
    float dirY = lE - lA;
    dir.y += dirY * w;
    lenY = clamp(abs(dirY) * lenY, 0.0, 1.0);
    len += lenY * lenY * w;
}
void main() {
    vec2 ip = floor(gl_FragCoord.xy - u_org);
    vec2 pp = ip * u_ratio + (0.5 * u_ratio - 0.5);
    vec2 fp = floor(pp);
    pp -= fp;
    ivec2 F = ivec2(fp);
    //       b c
    //   e f g h
    //   i j k l
    //       n o
    vec3 cb = ld(F + ivec2(0, -1)), cc = ld(F + ivec2(1, -1));
    vec3 ce = ld(F + ivec2(-1, 0)), cf = ld(F), cg = ld(F + ivec2(1, 0)), ch = ld(F + ivec2(2, 0));
    vec3 ci = ld(F + ivec2(-1, 1)), cj = ld(F + ivec2(0, 1)), ck = ld(F + ivec2(1, 1)), cl = ld(F + ivec2(2, 1));
    vec3 cn = ld(F + ivec2(0, 2)), co = ld(F + ivec2(1, 2));
    float bL = lum2(cb), cL = lum2(cc), eL = lum2(ce), fL = lum2(cf), gL = lum2(cg), hL = lum2(ch);
    float iL = lum2(ci), jL = lum2(cj), kL = lum2(ck), lL = lum2(cl), nL = lum2(cn), oL = lum2(co);
    vec2 dir = vec2(0.0);
    float len = 0.0;
    easuSet(dir, len, pp, true, false, false, false, bL, eL, fL, gL, jL);
    easuSet(dir, len, pp, false, true, false, false, cL, fL, gL, hL, kL);
    easuSet(dir, len, pp, false, false, true, false, fL, iL, jL, kL, nL);
    easuSet(dir, len, pp, false, false, false, true, gL, jL, kL, lL, oL);
    vec2 dir2 = dir * dir;
    float dirR = dir2.x + dir2.y;
    bool zro = dirR < 1.0 / 32768.0;
    dirR = rsqLo(dirR);
    dirR = zro ? 1.0 : dirR;
    dir.x = zro ? 1.0 : dir.x;
    dir *= vec2(dirR);
    len = len * 0.5;
    len *= len;
    float stretch = (dir.x * dir.x + dir.y * dir.y) * rcpLo(max(abs(dir.x), abs(dir.y)));
    vec2 len2 = vec2(1.0 + (stretch - 1.0) * len, 1.0 - 0.5 * len);
    float lob = 0.5 + ((1.0 / 4.0 - 0.04) - 0.5) * len;
    float clp = rcpLo(lob);
    vec3 min4 = min(min(cf, min(cg, cj)), ck);
    vec3 max4 = max(max(cf, max(cg, cj)), ck);
    vec3 aC = vec3(0.0);
    float aW = 0.0;
    easuTap(aC, aW, vec2( 0.0, -1.0) - pp, dir, len2, lob, clp, cb);
    easuTap(aC, aW, vec2( 1.0, -1.0) - pp, dir, len2, lob, clp, cc);
    easuTap(aC, aW, vec2(-1.0,  1.0) - pp, dir, len2, lob, clp, ci);
    easuTap(aC, aW, vec2( 0.0,  1.0) - pp, dir, len2, lob, clp, cj);
    easuTap(aC, aW, vec2( 0.0,  0.0) - pp, dir, len2, lob, clp, cf);
    easuTap(aC, aW, vec2(-1.0,  0.0) - pp, dir, len2, lob, clp, ce);
    easuTap(aC, aW, vec2( 1.0,  1.0) - pp, dir, len2, lob, clp, ck);
    easuTap(aC, aW, vec2( 2.0,  1.0) - pp, dir, len2, lob, clp, cl);
    easuTap(aC, aW, vec2( 2.0,  0.0) - pp, dir, len2, lob, clp, ch);
    easuTap(aC, aW, vec2( 1.0,  0.0) - pp, dir, len2, lob, clp, cg);
    easuTap(aC, aW, vec2( 1.0,  2.0) - pp, dir, len2, lob, clp, co);
    easuTap(aC, aW, vec2( 0.0,  2.0) - pp, dir, len2, lob, clp, cn);
    o_color = vec4(min(max4, max(min4, aC / aW)), 1.0);
}
)GLSL";

const char* const k_fsr_rcas = R"GLSL(
float rcpMed(float a) { float b = uintBitsToFloat(0x7ef19fffu - floatBitsToUint(a)); return b * (-b * a + 2.0); }
void main() {
    ivec2 sp = ivec2(floor(gl_FragCoord.xy - u_org));
    vec3 b = ld(sp + ivec2(0, -1)), d = ld(sp + ivec2(-1, 0)), e = ld(sp), f = ld(sp + ivec2(1, 0)), h = ld(sp + ivec2(0, 1));
    float bL = lum2(b), dL = lum2(d), eL = lum2(e), fL = lum2(f), hL = lum2(h);
    vec3 mn4 = min(min(b, min(d, f)), h);
    vec3 mx4 = max(max(b, max(d, f)), h);
    vec2 peakC = vec2(1.0, -4.0);
    vec3 hitMin = min(mn4, e) * (vec3(rcpMed(4.0 * mx4.r), rcpMed(4.0 * mx4.g), rcpMed(4.0 * mx4.b)));
    vec3 hitMax = (peakC.x - max(mx4, e)) * vec3(rcpMed(4.0 * mn4.r + peakC.y), rcpMed(4.0 * mn4.g + peakC.y), rcpMed(4.0 * mn4.b + peakC.y));
    vec3 lobeV = max(-hitMin, hitMax);
    float lobe = max(-0.1875, min(max(lobeV.r, max(lobeV.g, lobeV.b)), 0.0)) * u_rcas;   // FSR_RCAS_LIMIT = 0.25 - 1/16
    float rcpL = rcpMed(4.0 * lobe + 1.0);
    o_color = vec4((lobe * (b + d + h + f) + e) * rcpL, 1.0);
}
)GLSL";

uint32_t g_presents = 0;   // psp_post_idle calls. Each group of textures below notes the one it was last used at
void free_target(GLuint& tex, GLuint& fbo) {
    if (fbo) glDeleteFramebuffers(1, &fbo);
    if (tex) glDeleteTextures(1, &tex);
    tex = fbo = 0;
}

GLuint g_fsr_prog[2] = {0, 0}, g_fsr_fbo = 0, g_fsr_tex = 0;
uint32_t g_fsr_used = 0;
int g_fsr_w = 0, g_fsr_h = 0;
bool g_fsr_failed = false;
std::atomic<int> g_fsr_sharp{-2};   // hundredths of a stop of RCAS attenuation (0 = sharpest); -1 = RCAS off; -2 = not read yet

// ---- SMAA 1x (Jimenez, Echevarria, Sousa, Gutierrez, Masia; reference shaders embedded by tools/gen_smaa.py) ----------------
// Three passes at the source (render target) resolution, before the upscale / sharpen pass: luma edge detection, blend
// weight calculation (area + search lookup textures), neighbourhood blending. The result replaces the source texture of
// psp_post_draw.

GLuint g_sm_prog[3] = {0, 0, 0};
GLuint g_sm_edges = 0, g_sm_blend = 0, g_sm_out = 0, g_sm_area = 0, g_sm_search = 0;
GLuint g_sm_fbo[3] = {0, 0, 0};
int g_sm_w = 0, g_sm_h = 0;
uint32_t g_sm_used = 0;
bool g_sm_failed = false;

const char* const k_sm_main[3] = {
R"GLSL(
in vec2 v_uv;
out vec4 o_color;
uniform sampler2D u_color;
void main() {
    vec4 off[3]; SMAAEdgeDetectionVS(v_uv, off);
    o_color = vec4(SMAALumaEdgeDetectionPS(v_uv, off, u_color), 0.0, 0.0);
}
)GLSL",
R"GLSL(
in vec2 v_uv;
out vec4 o_color;
uniform sampler2D u_edges;
uniform sampler2D u_area;
uniform sampler2D u_search;
void main() {
    vec2 pix; vec4 off[3]; SMAABlendingWeightCalculationVS(v_uv, pix, off);
    o_color = SMAABlendingWeightCalculationPS(v_uv, pix, off, u_edges, u_area, u_search, vec4(0.0));
}
)GLSL",
R"GLSL(
in vec2 v_uv;
out vec4 o_color;
uniform sampler2D u_color;
uniform sampler2D u_blend;
void main() {
    vec4 off; SMAANeighborhoodBlendingVS(v_uv, off);
    o_color = vec4(SMAANeighborhoodBlendingPS(v_uv, off, u_color, u_blend).rgb, 1.0);
}
)GLSL"};

GLuint build_program(const std::string& vs_src, const std::string& fs_src, const char* what) {
    auto comp = [&](GLenum type, const std::string& body) {
        const char* src[2] = {PSP_GLSL_VERSION, body.c_str()};
        GLuint sh = glCreateShader(type);
        glShaderSource(sh, 2, src, nullptr);
        glCompileShader(sh);
        GLint ok = 0; glGetShaderiv(sh, GL_COMPILE_STATUS, &ok);
        if (!ok) {
            char log[2048]; glGetShaderInfoLog(sh, sizeof log, nullptr, log);
            std::fprintf(stderr, "[POST] %s shader failed:\n%s\n", what, log);
            glDeleteShader(sh); return GLuint(0);
        }
        return sh;
    };
    GLuint vs = comp(GL_VERTEX_SHADER, vs_src), fs = vs ? comp(GL_FRAGMENT_SHADER, fs_src) : 0;
    if (!vs || !fs) { if (vs) glDeleteShader(vs); return 0; }
    GLuint p = glCreateProgram();
    glAttachShader(p, vs); glAttachShader(p, fs); glLinkProgram(p);
    glDeleteShader(vs); glDeleteShader(fs);
    GLint ok = 0; glGetProgramiv(p, GL_LINK_STATUS, &ok);
    if (!ok) {
        char log[2048]; glGetProgramInfoLog(p, sizeof log, nullptr, log);
        std::fprintf(stderr, "[POST] %s link failed:\n%s\n", what, log);
        glDeleteProgram(p); return 0;
    }
    return p;
}

void make_sm_tex(GLuint& tex, GLenum ifmt, GLenum fmt, int w, int h, const void* data) {
    glGenTextures(1, &tex);
    glBindTexture(GL_TEXTURE_2D, tex);
    glPixelStorei(GL_UNPACK_ALIGNMENT, 1);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAX_LEVEL, 0);   // no mip levels: a quarter less memory
    glTexImage2D(GL_TEXTURE_2D, 0, ifmt, w, h, 0, fmt, GL_UNSIGNED_BYTE, data);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
}

bool ensure_smaa(int w, int h) {
    if (g_sm_failed) return false;
    if (!g_sm_prog[0]) {
        std::string lib = "#define SMAA_GLSL_3 1\n#define SMAA_PRESET_HIGH 1\n#define SMAA_RT_METRICS u_rt\nuniform vec4 u_rt;\n";
        for (int i = 0; psp_smaa_lib[i]; ++i) lib += psp_smaa_lib[i];
        const std::string vs = std::string(k_vs);
        for (int i = 0; i < 3; ++i) {
            g_sm_prog[i] = build_program(vs, lib + k_sm_main[i], i == 0 ? "SMAA edges" : i == 1 ? "SMAA weights" : "SMAA blend");
            if (!g_sm_prog[i]) { g_sm_failed = true; return false; }
        }
        make_sm_tex(g_sm_area, GL_RG8, GL_RG, 160, 560, psp_smaa_area);
        make_sm_tex(g_sm_search, GL_R8, GL_RED, 64, 16, psp_smaa_search);
        glBindTexture(GL_TEXTURE_2D, g_sm_search);   // the search lookup is read with exact texel coordinates
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
        std::fprintf(stderr, "[POST] SMAA ready\n");
    }
    g_sm_used = g_presents;
    if (g_sm_w != w || g_sm_h != h) {
        GLuint* texs[3] = {&g_sm_edges, &g_sm_blend, &g_sm_out};
        for (int i = 0; i < 3; ++i) {
            if (*texs[i]) glDeleteTextures(1, texs[i]);
            make_sm_tex(*texs[i], GL_RGBA8, GL_RGBA, w, h, nullptr);
            if (!g_sm_fbo[i]) glGenFramebuffers(1, &g_sm_fbo[i]);
            glBindFramebuffer(GL_FRAMEBUFFER, g_sm_fbo[i]);
            glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, *texs[i], 0);
        }
        g_sm_w = w; g_sm_h = h;
    }
    return true;
}

GLuint g_dst = 0;   // the framebuffer psp_post_draw draws into (0 = the window)
// Runs the three passes on `tex` (w x h); returns the anti-aliased texture, or 0 on failure (the caller then uses FXAA / none).
GLuint smaa_run(GLuint tex, int w, int h) {
    if (!ensure_smaa(w, h)) return 0;
    glDisable(GL_SCISSOR_TEST); glDisable(GL_BLEND); glDisable(GL_DEPTH_TEST); glDisable(GL_STENCIL_TEST); glDisable(GL_CULL_FACE);
    glColorMask(GL_TRUE, GL_TRUE, GL_TRUE, GL_TRUE);
    glViewport(0, 0, w, h);
    glBindVertexArray(g_vao);
    auto bind = [&](int unit, GLuint t, GLuint samp) { glActiveTexture(GL_TEXTURE0 + unit); glBindTexture(GL_TEXTURE_2D, t); glBindSampler(unit, samp); };
    auto pass = [&](int i, GLuint target_fbo) {
        glBindFramebuffer(GL_FRAMEBUFFER, target_fbo);
        glUseProgram(g_sm_prog[i]);
        glUniform4f(glGetUniformLocation(g_sm_prog[i], "u_rt"), 1.f / w, 1.f / h, float(w), float(h));
        return g_sm_prog[i];
    };
    GLuint p = pass(0, g_sm_fbo[0]);                                   // 1: edges. Pixels without one are discarded, so the last frame's must go first
    glClearColor(0.f, 0.f, 0.f, 0.f); glClear(GL_COLOR_BUFFER_BIT);
    bind(0, tex, g_sampler_lin); glUniform1i(glGetUniformLocation(p, "u_color"), 0);
    glDrawArrays(GL_TRIANGLES, 0, 3);
    p = pass(1, g_sm_fbo[1]);                                          // 2: blend weights
    bind(0, g_sm_edges, g_sampler_lin); bind(1, g_sm_area, g_sampler_lin); bind(2, g_sm_search, g_sampler_nn);
    glUniform1i(glGetUniformLocation(p, "u_edges"), 0); glUniform1i(glGetUniformLocation(p, "u_area"), 1); glUniform1i(glGetUniformLocation(p, "u_search"), 2);
    glDrawArrays(GL_TRIANGLES, 0, 3);
    p = pass(2, g_sm_fbo[2]);                                          // 3: neighbourhood blending
    bind(0, tex, g_sampler_lin); bind(1, g_sm_blend, g_sampler_lin);
    glUniform1i(glGetUniformLocation(p, "u_color"), 0); glUniform1i(glGetUniformLocation(p, "u_blend"), 1);
    glDrawArrays(GL_TRIANGLES, 0, 3);
    for (int u = 2; u >= 0; --u) { glActiveTexture(GL_TEXTURE0 + u); glBindSampler(u, 0); glBindTexture(GL_TEXTURE_2D, 0); }
    glBindVertexArray(0);
    glBindFramebuffer(GL_FRAMEBUFFER, g_dst);
    glUseProgram(0);
    return g_sm_out;
}

// ---- Final pass: colour grade + HDR ------------------------------------------------------------------------------------

std::atomic<int> g_sat{-1}, g_bright{-1}, g_contrast{-1}, g_hdr{-1}, g_peak{-1}, g_paper{-1}, g_hboost{-1}, g_hgamut{-1};

int env_clamped(const char* name, int dflt, int lo, int hi) {
    int v = env_int(name, dflt);
    return v < lo ? lo : v > hi ? hi : v;
}

const char* const k_final_fs = R"GLSL(
in vec2 v_uv;
out vec4 o_color;
uniform sampler2D u_scene;   // the picture before the HUD / overlays
uniform sampler2D u_comp;    // the finished window picture
uniform float u_sat;         // 1 = unchanged
uniform float u_bright;      // gamma exponent applied as pow(c, 1 / u_bright)
uniform float u_contrast;    // 1 = unchanged
uniform int u_enc;           // 0 SDR out, 1 scRGB linear, 2 HDR10 PQ, 3 panel headroom (see psp_vk_context.cpp)
uniform float u_panel;       // enc 3: ordinary white as a share of the panel's full brightness
uniform float u_peak;        // nits
uniform float u_paper;       // nits
uniform float u_scrgb_nits;  // nits that scRGB 1.0 stands for: 80 per the spec (desktop, gamescope); Android makes 1.0 the system's SDR white
uniform float u_boost;       // 0..1 how much of the headroom small highlights may use
uniform float u_gamut;       // 0..1 how far the picture is stretched from sRGB towards the Display-P3 primaries
uniform sampler2D u_glow;    // the effects' additive light, unclipped (the highlight layer of psp_ge_draw.cpp)
uniform vec4 u_test;         // where the settings' HDR page shows the test picture, uv: x0, y0, width, height; width 0 = nowhere
uniform int u_deband;        // 1 smooth gradients, 0 off, 2 on with the unsmoothed green in alpha (hdr_check.py)
uniform vec4 u_grect;        // the picture's rectangle in the window, uv: x0, y0, width, height; width 0 = no highlight layer

vec3 srgb_to_lin(vec3 c) { return mix(c / 12.92, pow((c + 0.055) / 1.055, vec3(2.4)), step(vec3(0.04045), c)); }

vec3 pq_encode(vec3 nits) {
    vec3 y = clamp(nits / 10000.0, 0.0, 1.0);
    const float m1 = 0.1593017578125, m2 = 78.84375, c1 = 0.8359375, c2 = 18.8515625, c3 = 18.6875;
    vec3 p = pow(y, vec3(m1));
    return pow((c1 + c2 * p) / (1.0 + c3 * p), vec3(m2));
}

// How far the effects' light g raises a pixel (a factor per channel). top = its brightest SDR channel. Light counts from 0.6 (the
// stage's own faint light passes stay below) and levels off at about 1.5, so what the white hides stays hidden. The pixel leans
// towards the light's own hue on the way up, except where the light is white-hot (far above 1), which keeps the hue the game's
// artists saw. Without headroom (peak = paper white) nothing changes.
vec3 lift(vec3 lin, float top, vec3 g) {
    float light = max(g.r, max(g.g, g.b));
    float room = max(u_peak / u_paper - 1.0, 0.0);
    float amt = u_boost * smoothstep(0.45, 1.0, top) * (1.0 - exp(-2.5 * max(light - 0.6, 0.0)));
    float k = amt * min(room, 1.0) * exp(-1.2 * max(light - 1.0, 0.0));
    vec3 hue = min(lin, g / max(light, 1e-4) * max(lin.r, max(lin.g, lin.b)));
    return (1.0 + room * amt) * mix(vec3(1.0), hue / max(lin, vec3(1e-5)), k);
}

// The HDR page's test picture, t = 0..1 in its rectangle: a sheet of paper white with dark lines, a patch far above any display's
// maximum with a diamond at the peak setting (it vanishes when the setting reaches what the display can show), two sample glows.
vec3 test_picture(vec2 t, out vec3 c) {
    vec2 px = u_test.zw * vec2(textureSize(u_comp, 0));
    float a = px.x / px.y;
    vec2 p = vec2(t.x * a, t.y) - vec2(0.0, 0.5);   // unit = the height
    c = vec3(0.0);
    vec2 q = abs(p - vec2(a / 6.0, 0.0));
    if (q.x < a / 7.0 && q.y < 0.4) { c = vec3(q.x < a / 9.0 && q.y < 0.25 && fract(p.y * 6.0) < 0.35 ? 0.1 : 1.0); return vec3(1.0); }
    q = abs(p - vec2(a / 2.0, 0.0));
    if (q.x < a / 7.0 && q.y < 0.4) { c = vec3(1.0); return vec3((q.x + q.y < 0.28 ? u_peak : 10000.0) / u_paper); }
    float d0 = length(p - vec2(a * 0.76, 0.0)), d1 = length(p - vec2(a * 0.91, 0.0));
    vec3 g = 2.2 * (vec3(1.0, 0.45, 0.1) * exp(-14.0 * d0 * d0) + vec3(0.5, 0.25, 1.0) * exp(-14.0 * d1 * d1)) * smoothstep(0.5, 0.35, abs(p.y));
    c = min(g, 1.0);
    return lift(srgb_to_lin(c), max(c.r, max(c.g, c.b)), g);
}

float noise(vec2 p) { return fract(52.9829189 * fract(dot(p, vec2(0.06711056, 0.00583715)))); }

// The scene has 8 bits, which an HDR display shows as bands in dark skies and fog. Where two points on opposite sides of the pixel are both
// within 1.5 steps of it, there is only a gradient: take the average. Anything with detail stays as it is. (Four points cost the RP6 3 fps.)
vec3 deband(vec3 c) {
    float a = 6.2831853 * noise(gl_FragCoord.xy), r = mix(4.0, 16.0, noise(gl_FragCoord.yx + 37.0));
    vec2 d = vec2(cos(a), sin(a)) * r / vec2(textureSize(u_scene, 0));
    vec3 t0 = texture(u_scene, v_uv + d).rgb, t1 = texture(u_scene, v_uv - d).rgb;
    return mix(c, 0.5 * (t0 + t1), step(max(abs(t0 - c), abs(t1 - c)), vec3(1.5 / 255.0)));
}

void main() {
    vec3 c = texture(u_comp, v_uv).rgb;
    vec3 sc = texture(u_scene, v_uv).rgb;
    // Pixels the overlays changed (HUD, menus, dialogs) stay at SDR level; only the 3D picture is expanded.
    const bool scene_px = max(abs(c.r - sc.r), max(abs(c.g - sc.g), abs(c.b - sc.b))) < (2.5 / 255.0);
    float raw = c.g;
    if (u_deband != 0 && u_enc != 0 && scene_px) c = deband(c);
    // Grade, in display (gamma) space.
    c = clamp((c - 0.5) * u_contrast + 0.5, 0.0, 1.0);
    c = pow(c, vec3(1.0 / u_bright));
    float l = dot(c, vec3(0.299, 0.587, 0.114));
    c = clamp(mix(vec3(l), c, u_sat), 0.0, 1.0);
    if (u_enc == 0) { o_color = vec4(c, 1.0); return; }
    // HDR. The picture is the SDR one at paper white; only the light of the effects changes it (lift).
    vec3 lin = srgb_to_lin(c);
    vec3 gain = vec3(1.0);
    vec2 g_uv = (v_uv - u_grect.xy) / max(u_grect.zw, vec2(1e-6));
    if (scene_px && u_boost > 0.0 && u_grect.z > 0.0 && all(greaterThanEqual(g_uv, vec2(0.0))) && all(lessThanEqual(g_uv, vec2(1.0))))
        gain = lift(lin, max(sc.r, max(sc.g, sc.b)), texture(u_glow, g_uv).rgb);
    vec2 t_uv = (v_uv - u_test.xy) / max(u_test.zw, vec2(1e-6));
    if (u_test.z > 0.0 && all(greaterThanEqual(t_uv, vec2(0.0))) && all(lessThanEqual(t_uv, vec2(1.0)))) {
        gain = test_picture(t_uv, c);
        lin = srgb_to_lin(c);
    }
    if (u_enc == 3) {   // the panel is at full brightness: scale the picture down to the user's level. A pure power keeps its tones.
        c *= pow(min(u_panel * gain, 1.0), vec3(1.0 / 2.2));
        float n = noise(gl_FragCoord.xy) - 0.5;   // hides steps in dark gradients
        o_color = vec4(clamp(c + n / 1023.0, 0.0, 1.0), 1.0);
        return;
    }
    // Colour: a wide-gamut panel shows plain sRGB colour dull next to its own SDR mode (the compositor stretches SDR colour to the
    // panel gamut, but not HDR content). u_gamut stretches the picture the same way, treating the PSP's RGB as Display-P3 by that amount.
    // Matrices are written column by column. scRGB (enc 1) takes BT.709 primaries and may go negative; HDR10 (enc 2) takes BT.2020.
    const mat3 p3_to_709 = mat3(1.2249401, -0.0420569, -0.0196376,  -0.2249404, 1.0420571, -0.0786361,  0.0, 0.0, 1.0982735);
    const mat3 p3_to_2020 = mat3(0.7538330, 0.0457438, -0.0012110,  0.1985970, 0.9417770, 0.0176042,  0.0475700, 0.0124792, 0.9836070);
    const mat3 srgb_to_2020 = mat3(0.6274040, 0.0690970, 0.0163916,  0.3292820, 0.9195400, 0.0880132,  0.0433136, 0.0113612, 0.8955950);
    if (u_enc == 1) lin = mix(lin, p3_to_709 * lin, u_gamut);
    else lin = mix(srgb_to_2020 * lin, p3_to_2020 * lin, u_gamut);
    vec3 nits = lin * u_paper * gain;
    if (u_enc == 1) o_color = vec4(nits / u_scrgb_nits, 1.0);   // scRGB: 1.0 = 80 nits (Android: 1.0 = SDR white, so paper white is the system's)
    else o_color = vec4(pq_encode(nits) + (noise(gl_FragCoord.xy) - 0.5) / 1023.0, 1.0);
    if (u_deband == 2) o_color.a = srgb_to_lin(vec3(raw)).g * gain.g * u_paper / u_scrgb_nits;
}
)GLSL";

GLuint g_fprog = 0, g_scene_tex = 0, g_comp_tex = 0, g_scene_fbo = 0, g_comp_fbo = 0;
uint32_t g_scene_used = 0, g_comp_used = 0;
int g_ftw = 0, g_fth = 0;
GLuint g_glow_tex = 0; int g_glow_rect[4] = {0, 0, 0, 0};   // psp_post_set_glow
bool g_ffailed = false, g_scene_valid = false;
GLint fu_scene = -1, fu_comp = -1, fu_sat = -1, fu_bright = -1, fu_contrast = -1, fu_enc = -1, fu_peak = -1, fu_paper = -1, fu_boost = -1, fu_panel = -1, fu_glow = -1, fu_grect = -1, fu_gamut = -1, fu_scrgb = -1, fu_test = -1, fu_deband = -1;
float g_test_rect[4] = {0, 0, 0, 0};   // psp_hdr_set_test

bool ensure_final_program() {
    if (g_fprog) return true;
    if (g_ffailed) return false;
    if (!ensure_program()) return false;   // shares the vertex shader / VAO / samplers
    GLuint vs = compile(GL_VERTEX_SHADER, k_vs), fs = vs ? compile(GL_FRAGMENT_SHADER, k_final_fs) : 0;
    if (!vs || !fs) { g_ffailed = true; if (vs) glDeleteShader(vs); return false; }
    GLuint p = glCreateProgram();
    glAttachShader(p, vs); glAttachShader(p, fs); glLinkProgram(p);
    glDeleteShader(vs); glDeleteShader(fs);
    GLint ok = 0; glGetProgramiv(p, GL_LINK_STATUS, &ok);
    if (!ok) { std::fprintf(stderr, "[POST] final pass link failed\n"); glDeleteProgram(p); g_ffailed = true; return false; }
    g_fprog = p;
    fu_scene = glGetUniformLocation(p, "u_scene"); fu_comp = glGetUniformLocation(p, "u_comp");
    fu_sat = glGetUniformLocation(p, "u_sat"); fu_bright = glGetUniformLocation(p, "u_bright");
    fu_contrast = glGetUniformLocation(p, "u_contrast"); fu_enc = glGetUniformLocation(p, "u_enc");
    fu_peak = glGetUniformLocation(p, "u_peak"); fu_paper = glGetUniformLocation(p, "u_paper");
    fu_boost = glGetUniformLocation(p, "u_boost"); fu_scrgb = glGetUniformLocation(p, "u_scrgb_nits"); fu_gamut = glGetUniformLocation(p, "u_gamut"); fu_panel = glGetUniformLocation(p, "u_panel"); fu_glow = glGetUniformLocation(p, "u_glow"); fu_grect = glGetUniformLocation(p, "u_grect"); fu_test = glGetUniformLocation(p, "u_test"); fu_deband = glGetUniformLocation(p, "u_deband");
    std::fprintf(stderr, "[POST] final pass ready\n");
    return true;
}

void make_copy_target(GLuint& tex, GLuint& fbo, int w, int h) {
    if (!tex) glGenTextures(1, &tex);
    glBindTexture(GL_TEXTURE_2D, tex);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAX_LEVEL, 0);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, w, h, 0, GL_RGBA, GL_UNSIGNED_BYTE, nullptr);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
    if (!fbo) glGenFramebuffers(1, &fbo);
    glBindFramebuffer(GL_FRAMEBUFFER, fbo);
    glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, tex, 0);
}

// One of the two copies: only HDR output reads the scene's, a colour grade alone makes do with the finished picture's.
void ensure_copy_target(GLuint& tex, GLuint& fbo, uint32_t& used, int w, int h) {
    used = g_presents;
    if (g_ftw != w || g_fth != h) {
        free_target(g_scene_tex, g_scene_fbo); free_target(g_comp_tex, g_comp_fbo);
        g_scene_valid = false;
        g_ftw = w; g_fth = h;
    }
    if (tex) return;
    make_copy_target(tex, fbo, w, h);
    glBindFramebuffer(GL_FRAMEBUFFER, 0);
    glBindTexture(GL_TEXTURE_2D, 0);
}

}  // namespace

PspHdrHooks g_psp_hdr;

int psp_post_saturation() {
    int v = g_sat.load();
    if (v < 0) { v = env_clamped("PSPRECOMP_SATURATION", 100, 0, 200); g_sat.store(v); }
    return v;
}
void psp_post_set_saturation(int pct) { g_sat.store(pct < 0 ? 0 : pct > 200 ? 200 : pct); }
int psp_post_brightness() {
    int v = g_bright.load();
    if (v < 0) { v = env_clamped("PSPRECOMP_BRIGHTNESS", 100, 50, 150); g_bright.store(v); }
    return v;
}
void psp_post_set_brightness(int pct) { g_bright.store(pct < 50 ? 50 : pct > 150 ? 150 : pct); }
int psp_post_contrast() {
    int v = g_contrast.load();
    if (v < 0) { v = env_clamped("PSPRECOMP_CONTRAST", 100, 50, 150); g_contrast.store(v); }
    return v;
}
void psp_post_set_contrast(int pct) { g_contrast.store(pct < 50 ? 50 : pct > 150 ? 150 : pct); }

bool psp_hdr_wanted() {
    int v = g_hdr.load();
    if (v < 0) {
        const char* e = std::getenv("PSPRECOMP_HDR");
        if (!e || !e[0]) return g_psp_hdr.wanted && g_psp_hdr.wanted();   // no choice made: automatic
        v = e[0] != '0'; g_hdr.store(v);
    }
    return v != 0;
}
void psp_hdr_set_wanted(bool on) { g_hdr.store(on ? 1 : 0); if (g_psp_hdr.set_wanted) g_psp_hdr.set_wanted(on); }
bool psp_hdr_available() { return g_psp_hdr.available && g_psp_hdr.available(); }
int psp_hdr_encoding() { return g_psp_hdr.encoding ? g_psp_hdr.encoding() : 0; }
bool psp_hdr_highlights_live() { return psp_hdr_encoding() != 0 && psp_hdr_boost() > 0; }
int psp_hdr_peak() {
    int v = g_peak.load();
    if (v < 0) { v = env_int("PSPRECOMP_HDR_PEAK", 0); if (v > 0) v = std::clamp(v, 400, 4000); else v = 0; g_peak.store(v); }
    if (v) return v;
    const int d = g_psp_hdr.peak ? g_psp_hdr.peak() : 0;
    return d > 0 ? std::clamp(d, 250, 4000) : 1000;
}
bool psp_hdr_peak_auto() { psp_hdr_peak(); return g_peak.load() == 0; }
void psp_hdr_set_peak(int nits) { g_peak.store(nits <= 0 ? 0 : std::clamp(nits, 400, 4000)); }
int psp_hdr_paper() {
    int v = g_paper.load();
    if (v < 0) { v = env_int("PSPRECOMP_HDR_PAPER", 0); v = v > 0 ? std::clamp(v, 80, 1000) : 0; g_paper.store(v); }
    if (v) return v;
    const int d = g_psp_hdr.white ? g_psp_hdr.white() : 0;
    return d > 0 ? std::clamp(d, 80, 1000) : 203;
}
bool psp_hdr_paper_auto() { psp_hdr_paper(); return g_paper.load() == 0; }
int psp_hdr_boost() {
    int v = g_hboost.load();
    if (v < 0) { v = env_clamped("PSPRECOMP_HDR_BOOST", 1, 0, 3); g_hboost.store(v); }
    return v;
}
void psp_hdr_set_boost(int level) { g_hboost.store(level < 0 ? 0 : level > 3 ? 3 : level); }
int psp_hdr_gamut() {
    int v = g_hgamut.load();
    if (v < 0) {
#ifdef __ANDROID__
        v = env_clamped("PSPRECOMP_HDR_GAMUT", 4, 0, 4);   // a phone's SDR mode boosts colour well past P3
#else
        v = env_clamped("PSPRECOMP_HDR_GAMUT", 2, 0, 4);
#endif
        g_hgamut.store(v);
    }
    return v;
}
void psp_hdr_set_gamut(int level) { g_hgamut.store(level < 0 ? 0 : level > 4 ? 4 : level); }
void psp_hdr_set_paper(int nits) { g_paper.store(nits <= 0 ? 0 : std::clamp(nits, 80, 1000)); }
void psp_hdr_set_test(float x0, float y0, float x1, float y1) { g_test_rect[0] = x0; g_test_rect[1] = 1.f - y1; g_test_rect[2] = x1 - x0; g_test_rect[3] = y1 - y0; }

void psp_post_set_glow(GLuint tex, int x0, int y0, int x1, int y1) {
    g_glow_tex = tex;
    g_glow_rect[0] = x0; g_glow_rect[1] = y0; g_glow_rect[2] = x1; g_glow_rect[3] = y1;
}

bool psp_post_final_active() {
    return psp_post_saturation() != 100 || psp_post_brightness() != 100 || psp_post_contrast() != 100 || psp_hdr_encoding() != 0;
}

unsigned psp_post_sdr_fbo() { return psp_hdr_encoding() != 0 && !g_ffailed ? g_comp_fbo : 0; }

void psp_post_scene_snapshot(int dw, int dh) {
    g_scene_valid = false;
    if (dw <= 0 || dh <= 0 || psp_hdr_encoding() == 0 || !ensure_final_program()) return;
    ensure_copy_target(g_scene_tex, g_scene_fbo, g_scene_used, dw, dh);
    glBindFramebuffer(GL_READ_FRAMEBUFFER, 0);
    glBindFramebuffer(GL_DRAW_FRAMEBUFFER, g_scene_fbo);
    glBlitFramebuffer(0, 0, dw, dh, 0, 0, dw, dh, GL_COLOR_BUFFER_BIT, GL_NEAREST);
    glBindFramebuffer(GL_FRAMEBUFFER, 0);
    g_scene_valid = true;
}

bool psp_post_final(int dw, int dh) {
    psp_perf::Scope perf_scope_(psp_perf::POST);
    if (dw <= 0 || dh <= 0 || !psp_post_final_active() || !ensure_final_program()) return false;
    ensure_copy_target(g_comp_tex, g_comp_fbo, g_comp_used, dw, dh);
    const int enc = psp_hdr_encoding();
    glBindFramebuffer(GL_READ_FRAMEBUFFER, 0);
    glBindFramebuffer(GL_DRAW_FRAMEBUFFER, g_comp_fbo);
    glBlitFramebuffer(0, 0, dw, dh, 0, 0, dw, dh, GL_COLOR_BUFFER_BIT, GL_NEAREST);
    glBindFramebuffer(GL_FRAMEBUFFER, 0);
    glDisable(GL_SCISSOR_TEST); glDisable(GL_BLEND); glDisable(GL_DEPTH_TEST); glDisable(GL_STENCIL_TEST); glDisable(GL_CULL_FACE);
    glColorMask(GL_TRUE, GL_TRUE, GL_TRUE, GL_TRUE);
    glViewport(0, 0, dw, dh);
    glUseProgram(g_fprog);
    glActiveTexture(GL_TEXTURE0); glBindTexture(GL_TEXTURE_2D, g_comp_tex);
    glActiveTexture(GL_TEXTURE1); glBindTexture(GL_TEXTURE_2D, g_scene_valid ? g_scene_tex : g_comp_tex);
    glUniform1i(fu_comp, 0); glUniform1i(fu_scene, 1);
    glUniform1f(fu_sat, psp_post_saturation() / 100.f);
    glUniform1f(fu_bright, psp_post_brightness() / 100.f);
    glUniform1f(fu_contrast, psp_post_contrast() / 100.f);
    glUniform1i(fu_enc, enc);
    glUniform1f(fu_peak, float(psp_hdr_peak()));
    glUniform1f(fu_paper, float(psp_hdr_paper()));
#ifdef __ANDROID__
    glUniform1f(fu_scrgb, 203.f);   // Android: scRGB 1.0 is the SDR white the user's brightness slider sets (taken as the 203-nit reference): paper white 350 shows white at 1.7x that
#else
    glUniform1f(fu_scrgb, 80.f);
#endif
    if (enc == 3) {   // 203 nits (the default paper white) = exactly the brightness the user has set
#ifdef __ANDROID__
        const float user = psp_android_system_brightness();
#else
        const float user = 0.25f;   // PSPRECOMP_VK_TEST_HDR=3
#endif
        const float white = std::min(1.f, std::max(user, 0.004f) * float(psp_hdr_paper()) / 203.f);
        glUniform1f(fu_panel, white);
        // Highlights end at the panel's maximum, not above it, where they would clip flat. On a dim screen that is far away: no more than 5x.
        glUniform1f(fu_peak, float(psp_hdr_paper()) * std::min(1.f / white, 5.f));
    }
    { static const float k_boost[4] = {0.f, 0.35f, 0.65f, 1.f}; glUniform1f(fu_boost, k_boost[psp_hdr_boost()]); }
    glActiveTexture(GL_TEXTURE2); glBindTexture(GL_TEXTURE_2D, g_glow_tex ? g_glow_tex : g_comp_tex);
    glUniform1i(fu_glow, 2);
    const float gw = g_glow_tex ? float(g_glow_rect[2] - g_glow_rect[0]) / dw : 0.f;
    glUniform4f(fu_grect, float(g_glow_rect[0]) / dw, float(g_glow_rect[1]) / dh, gw, float(g_glow_rect[3] - g_glow_rect[1]) / dh);
    glUniform4fv(fu_test, 1, g_test_rect);
    { static const int deband = env_int("PSPRECOMP_HDR_DEBAND", 1); glUniform1i(fu_deband, deband); }
    { static const float k_gamut[5] = {0.f, 0.4f, 0.7f, 1.f, 1.7f}; glUniform1f(fu_gamut, k_gamut[psp_hdr_gamut()]); }   // level 4 = 1.7: extrapolated past Display-P3
    glBindVertexArray(g_vao);
    glDrawArrays(GL_TRIANGLES, 0, 3);
    glBindVertexArray(0);
    glActiveTexture(GL_TEXTURE2); glBindTexture(GL_TEXTURE_2D, 0);
    glActiveTexture(GL_TEXTURE1); glBindTexture(GL_TEXTURE_2D, 0);
    glActiveTexture(GL_TEXTURE0); glBindTexture(GL_TEXTURE_2D, 0);
    glUseProgram(0);
    g_scene_valid = false;
    return true;
}

namespace {
// FSR 1: EASU (source -> output size, into an intermediate) then RCAS into the window rectangle. Same size in and out: RCAS only.
// `mid`: both passes run, so the picture between them needs its texture.
bool fsr_ensure(int ow, int oh, bool mid) {
    if (g_fsr_failed) return false;
    if (!g_fsr_prog[0]) {
        if (!glBindSampler || !glGetUniformLocation || !glUniform1i || !glUniform1f || !glUniform2f || !glGenFramebuffers || !glFramebufferTexture2D || !glCheckFramebufferStatus) {   // a GL layer without these (a null call = a crash): plain upscale instead
            std::fprintf(stderr, "[POST] FSR 1 unavailable (the GL layer lacks a needed function), using the normal upscale\n");
            g_fsr_failed = true; return false;
        }
        const std::string vs = std::string(k_vs), common = k_fsr_common;
        g_fsr_prog[0] = build_program(vs, common + k_fsr_easu, "FSR EASU");
        g_fsr_prog[1] = g_fsr_prog[0] ? build_program(vs, common + k_fsr_rcas, "FSR RCAS") : 0;
        if (!g_fsr_prog[0] || !g_fsr_prog[1]) { g_fsr_failed = true; return false; }
        std::fprintf(stderr, "[POST] FSR 1 ready\n");
    }
    if (!mid) return true;
    g_fsr_used = g_presents;
    if (g_fsr_w != ow || g_fsr_h != oh || !g_fsr_tex) {
        if (g_fsr_tex) glDeleteTextures(1, &g_fsr_tex);
        make_sm_tex(g_fsr_tex, GL_RGBA8, GL_RGBA, ow, oh, nullptr);
        if (!g_fsr_fbo) glGenFramebuffers(1, &g_fsr_fbo);
        glBindFramebuffer(GL_FRAMEBUFFER, g_fsr_fbo);
        glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, g_fsr_tex, 0);
        const GLenum st = glCheckFramebufferStatus(GL_FRAMEBUFFER);
        glBindFramebuffer(GL_FRAMEBUFFER, g_dst);
        if (st != GL_FRAMEBUFFER_COMPLETE) {
            std::fprintf(stderr, "[POST] FSR 1 intermediate target incomplete (0x%x, %dx%d), using the normal upscale\n", unsigned(st), ow, oh);
            g_fsr_failed = true; return false;
        }
        g_fsr_w = ow; g_fsr_h = oh;
    }
    return true;
}

bool fsr_draw(GLuint tex, int sw, int sh, int x0, int y0, int x1, int y1, GLuint sampler_nn) {
    const int ow = x1 - x0, oh = y1 - y0;
    const int sharp = psp_post_fsr_sharpness();
    const bool same = (ow == sw && oh == sh);
    if (!fsr_ensure(ow, oh, !same && sharp >= 0)) return false;
    if (same && sharp < 0) return false;   // nothing to do: plain blit
    glDisable(GL_SCISSOR_TEST); glDisable(GL_BLEND); glDisable(GL_DEPTH_TEST); glDisable(GL_STENCIL_TEST); glDisable(GL_CULL_FACE);
    glColorMask(GL_TRUE, GL_TRUE, GL_TRUE, GL_TRUE);
    glBindVertexArray(g_vao);
    glActiveTexture(GL_TEXTURE0);
#if defined(__ANDROID__)
    constexpr bool stats = false;   // GLES has no GL_TIME_ELAPSED / 64-bit query results
#else
    static const bool stats = ENV_HOT("PSPRECOMP_FSR_STATS") != nullptr && glGetQueryObjectui64v != nullptr;   // (null under the GL-on-Vulkan layer: no stats there)   // GPU time of the FSR passes (GL timer query), printed every 120 frames
#endif
    static GLuint q = 0; static double acc_ms = 0; static int acc_n = 0;
#ifndef __ANDROID__
    if (stats) { if (!q) glGenQueries(1, &q); glBeginQuery(GL_TIME_ELAPSED, q); }
#endif
    GLuint src = tex; int srcw = sw, srch = sh;
    if (!same) {
        glBindFramebuffer(GL_FRAMEBUFFER, sharp < 0 ? g_dst : g_fsr_fbo);
        const GLuint p = g_fsr_prog[0];
        glUseProgram(p);
        if (sharp < 0) glViewport(x0, y0, ow, oh); else glViewport(0, 0, ow, oh);
        glBindTexture(GL_TEXTURE_2D, tex); glBindSampler(0, sampler_nn);
        glUniform1i(glGetUniformLocation(p, "u_tex"), 0);
        glUniform2f(glGetUniformLocation(p, "u_isize"), float(sw), float(sh));
        glUniform2f(glGetUniformLocation(p, "u_ratio"), float(sw) / float(ow), float(sh) / float(oh));
        glUniform2f(glGetUniformLocation(p, "u_org"), sharp < 0 ? float(x0) : 0.f, sharp < 0 ? float(y0) : 0.f);
        glDrawArrays(GL_TRIANGLES, 0, 3);
        src = g_fsr_tex; srcw = ow; srch = oh;
    }
    if (sharp >= 0) {
        glBindFramebuffer(GL_FRAMEBUFFER, g_dst);
        const GLuint p = g_fsr_prog[1];
        glUseProgram(p);
        glViewport(x0, y0, ow, oh);
        glBindTexture(GL_TEXTURE_2D, src); glBindSampler(0, sampler_nn);
        glUniform1i(glGetUniformLocation(p, "u_tex"), 0);
        glUniform2f(glGetUniformLocation(p, "u_isize"), float(srcw), float(srch));
        glUniform2f(glGetUniformLocation(p, "u_org"), float(x0), float(y0));
        glUniform1f(glGetUniformLocation(p, "u_rcas"), std::exp2(-float(sharp) / 100.f));
        glDrawArrays(GL_TRIANGLES, 0, 3);
    }
    glBindFramebuffer(GL_FRAMEBUFFER, g_dst);
    glBindVertexArray(0);
    glBindSampler(0, 0);
    glBindTexture(GL_TEXTURE_2D, 0);
    glUseProgram(0);
#ifndef __ANDROID__
    if (stats) {
        glEndQuery(GL_TIME_ELAPSED);
        GLuint64 ns = 0; glGetQueryObjectui64v(q, GL_QUERY_RESULT, &ns);   // stalls: debug only
        acc_ms += double(ns) / 1e6; if (++acc_n == 120) { std::fprintf(stderr, "[FSR] %dx%d -> %dx%d: %.3f ms GPU per frame (avg of 120)\n", sw, sh, ow, oh, acc_ms / acc_n); acc_ms = 0; acc_n = 0; }
    }
#endif
    return true;
}

}  // namespace

int psp_post_aa() {
    int v = g_aa.load();
    if (v < 0) { v = env_int("PSPRECOMP_POST_AA", 0); v = v < 0 ? 0 : v > POST_AA_SMAA ? POST_AA_SMAA : v; g_aa.store(v); }
    return v;
}
void psp_post_set_aa(int mode) { g_aa.store(mode < 0 ? 0 : mode > POST_AA_SMAA ? POST_AA_SMAA : mode); }

int psp_post_sharpen() {
    int v = g_sharp.load();
    if (v < 0) { v = env_int("PSPRECOMP_SHARPEN", 0); if (v < 0) v = 0; if (v > 4) v = 4; g_sharp.store(v); }
    return v;
}
void psp_post_set_sharpen(int level) { g_sharp.store(level < 0 ? 0 : level > 4 ? 4 : level); }

int psp_post_upscale() {
    int v = g_up.load();
    if (v < 0) {
        const char* e = ENV_HOT("PSPRECOMP_UPSCALE");
        v = POST_UP_BILINEAR;
        if (e && !std::strcmp(e, "sharp")) v = POST_UP_SHARP;
        else if (e && !std::strcmp(e, "bicubic")) v = POST_UP_BICUBIC;
        else if (e && !std::strcmp(e, "fsr")) v = POST_UP_FSR;
        g_up.store(v);
    }
    return v;
}
void psp_post_set_upscale(int mode) { g_up.store(mode < 0 ? 0 : mode > POST_UP_FSR ? POST_UP_FSR : mode); }

int psp_post_fsr_sharpness() {
    // The Sharpening setting (CAS levels 0-4) drives FSR's RCAS too; the CAS pass does not run with FSR. Level 0 = no
    // RCAS, 1-4 = 1.5 / 1.0 / 0.5 / 0.2 stops of attenuation. PSPRECOMP_FSR_SHARPNESS=0..2|off (or
    // psp_post_set_fsr_sharpness) overrides it.
    int v = g_fsr_sharp.load();
    if (v == -2) {
        const char* e = ENV_HOT("PSPRECOMP_FSR_SHARPNESS");
        v = -3;   // follow the Sharpening level
        if (e && e[0]) v = (!std::strcmp(e, "off") || std::atof(e) < 0.0) ? -1 : int(std::lround(std::min(2.0, std::max(0.0, std::atof(e))) * 100.0));
        g_fsr_sharp.store(v);
    }
    if (v == -3) { static const int k_lv[5] = {-1, 150, 100, 50, 20}; const int l = psp_post_sharpen(); return k_lv[l < 0 ? 0 : l > 4 ? 4 : l]; }
    return v;
}
void psp_post_set_fsr_sharpness(int hundredths) { g_fsr_sharp.store(hundredths < 0 ? -1 : hundredths > 200 ? 200 : hundredths); }

void psp_post_idle() {
    ++g_presents;
    const auto stale = [](uint32_t used) { return g_presents - used > (uint32_t)PSP_FX_IDLE_PRESENTS; };
    if (g_sm_w && stale(g_sm_used)) {
        free_target(g_sm_edges, g_sm_fbo[0]); free_target(g_sm_blend, g_sm_fbo[1]); free_target(g_sm_out, g_sm_fbo[2]);
        g_sm_w = g_sm_h = 0;
    }
    if (g_fsr_tex && stale(g_fsr_used)) free_target(g_fsr_tex, g_fsr_fbo);
    if (g_scene_tex && stale(g_scene_used)) free_target(g_scene_tex, g_scene_fbo);
    if (g_comp_tex && stale(g_comp_used)) free_target(g_comp_tex, g_comp_fbo);
}

bool psp_post_active() {
    return psp_post_aa() != POST_AA_OFF || psp_post_sharpen() > 0 || psp_post_upscale() != POST_UP_BILINEAR;
}

bool psp_post_draw(GLuint tex, int sw, int sh, int x0, int y0, int x1, int y1, bool nearest, GLuint dst) {
    psp_perf::Scope perf_scope_(psp_perf::POST);
    if (!ensure_program() || x1 <= x0 || y1 <= y0) return false;
    struct Dst { Dst(GLuint f) { g_dst = f; if (f) glBindFramebuffer(GL_FRAMEBUFFER, f); } ~Dst() { g_dst = 0; } } to(dst);
    int aa = psp_post_aa();
    if (aa == POST_AA_SMAA) {
        const GLuint sm = smaa_run(tex, sw, sh);   // restores the default framebuffer; a failed build falls back to FXAA
        if (sm) { tex = sm; aa = POST_AA_OFF; } else aa = POST_AA_FXAA;
    }
    {   // test hook: PSPRECOMP_TEST_UPSCALE_CYCLE=N switches the upscale filter every N frames (the settings-menu change at runtime)
        static const int cyc = ENV_HOT("PSPRECOMP_TEST_UPSCALE_CYCLE") ? std::atoi(ENV_HOT("PSPRECOMP_TEST_UPSCALE_CYCLE")) : 0;
        static int fr = 0;
        if (cyc > 0 && ++fr % cyc == 0) { const int m = (psp_post_upscale() + 1) % (POST_UP_FSR + 1); psp_post_set_upscale(m); std::fprintf(stderr, "[POST] test: upscale -> %d\n", m); }
    }
    if (!nearest && psp_post_upscale() == POST_UP_FSR && fsr_draw(tex, sw, sh, x0, y0, x1, y1, g_sampler_nn)) return true;   // else the bilinear path below
    glDisable(GL_SCISSOR_TEST);
    glDisable(GL_BLEND);
    glDisable(GL_DEPTH_TEST);
    glDisable(GL_STENCIL_TEST);
    glDisable(GL_CULL_FACE);
    glColorMask(GL_TRUE, GL_TRUE, GL_TRUE, GL_TRUE);
    glViewport(x0, y0, x1 - x0, y1 - y0);
    glUseProgram(g_prog);
    glActiveTexture(GL_TEXTURE0);
    glBindTexture(GL_TEXTURE_2D, tex);
    glBindSampler(0, nearest ? g_sampler_nn : g_sampler_lin);
    glUniform1i(u_tex, 0);
    glUniform2f(u_size, float(sw), float(sh));
    glUniform1f(u_scale, float(x1 - x0) / float(sw));
    // A nearest present (integer scale) keeps its hard pixels: the smoothing modes do not apply to it.
    glUniform1i(u_mode, nearest ? 0 : psp_post_upscale());
    static const bool fxaa_old = ENV_HOT("PSPRECOMP_FXAA_OLD") != nullptr;
    glUniform1i(u_aa, aa == POST_AA_FXAA && fxaa_old ? 2 : aa);
    static const float k_amt[5] = {0.f, 0.25f, 0.5f, 0.75f, 1.0f};
    glUniform1f(u_sharp, k_amt[psp_post_sharpen()]);
    glBindVertexArray(g_vao);
    glDrawArrays(GL_TRIANGLES, 0, 3);
    glBindVertexArray(0);
    glBindSampler(0, 0);
    glBindTexture(GL_TEXTURE_2D, 0);
    glUseProgram(0);
    return true;
}
