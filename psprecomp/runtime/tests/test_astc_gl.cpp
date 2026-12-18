// GL upload of the texture pack's .astc files as GPU blocks (issue #145): psp_astc_gpu_detect and psp_astc_gl_upload on a real driver.
// Hidden SDL window, OpenGL 3.3 core. Skips (exit 0, "SKIP") without a display or without ASTC in the driver (most desktop GPUs; Mesa's
// llvmpipe has it: run under xvfb-run on a CI machine). Checks: every level stored at its size, the driver's decode of every level =
// our CPU decode (astcenc), and a minified draw with a mipmap filter reads the right level (the chain is complete with MAX_LEVEL).
#include "psp_astc_gl.h"
#include "psp_tex_pack.h"
#include "glad/glad.h"
#include <SDL.h>
#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <vector>

namespace {
const uint8_t kFile[240] = {
    0x13,0xab,0xa1,0x5c,0x06,0x06,0x01,0x14,0x00,0x00,0x0c,0x00,0x00,0x01,0x00,0x00,0xae,0x07,0x89,0x08,0xc8,0x00,0x55,0xff,0xef,0x0f,0x11,0x2e,
    0x01,0x80,0x00,0x00,0x3e,0x84,0x37,0x0c,0xdf,0x4d,0xc1,0x61,0xfc,0x9c,0x2b,0x25,0x8b,0xd1,0x42,0xa0,0x5d,0x84,0x55,0xa3,0xa0,0x11,0xdb,0xb2,
    0x7f,0xab,0x8d,0xdf,0x2b,0x89,0x04,0x00,0x5d,0x84,0xbb,0xa3,0xe0,0x11,0xdb,0x9b,0xf6,0xea,0xad,0x25,0x19,0x89,0x04,0x00,0x32,0x05,0x63,0xae,
    0xc1,0x65,0x83,0xf9,0xa4,0xa9,0x7a,0xc9,0x00,0x1d,0x21,0x04,0x14,0x89,0x83,0x85,0xae,0xee,0x7c,0xe7,0x82,0x4a,0x4a,0x4b,0x6f,0x47,0x47,0x47,
    0x08,0x81,0x5b,0xaf,0xae,0xf1,0x1f,0x2c,0x97,0x1c,0x9c,0x9c,0x70,0x70,0x52,0xc2,0x5d,0x84,0xbb,0x91,0x65,0x11,0x73,0xbf,0xf6,0xda,0x9b,0x25,
    0x19,0xf6,0x04,0x40,0x50,0x52,0x4d,0x50,0x01,0x04,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x02,0xf1,0x01,0x0d,0xd7,0x12,0x33,0xd2,
    0xb6,0xf6,0xf7,0xdf,0x8c,0xff,0x07,0x00,0xdf,0x85,0xdf,0xc6,0x41,0xe7,0x1f,0xff,0xce,0xbf,0x2f,0x7a,0xdf,0xf0,0x31,0x10,0xc2,0x84,0x29,0x39,
    0xfe,0x56,0xff,0xb7,0xf3,0x7f,0x33,0xff,0xb7,0xc3,0x4c,0x00,0x02,0x81,0x71,0x58,0xdd,0xdc,0xb8,0xf2,0xe4,0x1b,0x01,0x00,0x00,0xff,0xf3,0x3f,
    0xfc,0xfd,0xff,0xff,0xff,0xff,0xff,0xff,0x72,0x72,0x6e,0x6e,0x6b,0x6b,0xc0,0xc0};
struct Lv { int w, h; uint64_t fnv; };
const Lv kLevels[5] = {{20, 12, 10491342953607862794ull}, {10, 6, 1518703017524171612ull}, {5, 3, 7829286299455826318ull},
                       {2, 1, 3144701147846635639ull}, {1, 1, 9634358727011350780ull}};
constexpr size_t kLevel0End = 16 + 4 * 2 * 16;
int g_fail = 0;
#define CHECK(c, m) do { if (!(c)) { std::fprintf(stderr, "FAIL %s:%d %s\n", __FILE__, __LINE__, m); g_fail++; } } while (0)

int max_diff(const std::vector<uint8_t>& a, const std::vector<uint8_t>& b) {
    if (a.size() != b.size()) return 999;
    int m = 0;
    for (size_t i = 0; i < a.size(); i++) m = std::max(m, std::abs(int(a[i]) - int(b[i])));
    return m;
}
std::vector<uint8_t> cpu_level(const PspAstcLevels& L, int i, int w, int h) {
    std::vector<uint8_t> f(16 + L.size[i]);
    const uint8_t hdr[16] = {0x13, 0xab, 0xa1, 0x5c, (uint8_t)L.bx, (uint8_t)L.by, 1, (uint8_t)w, 0, 0, (uint8_t)h, 0, 0, 1, 0, 0};
    std::memcpy(f.data(), hdr, 16); std::memcpy(f.data() + 16, L.data[i], L.size[i]);
    std::vector<uint8_t> px; int ow, oh; std::string e;
    psp_astc_decode_rgba(f.data(), f.size(), px, ow, oh, &e);
    return px;
}
GLuint program() {
    const char* vs = "#version 330 core\nconst vec2 p[3] = vec2[3](vec2(-1,-1), vec2(3,-1), vec2(-1,3));\nout vec2 uv;\n"
                     "void main() { gl_Position = vec4(p[gl_VertexID], 0, 1); uv = p[gl_VertexID] * 0.5 + 0.5; }\n";
    const char* fs = "#version 330 core\nin vec2 uv; uniform sampler2D t; uniform float lod; out vec4 o;\n"
                     "void main() { o = lod < 0.0 ? texture(t, uv) : textureLod(t, uv, lod); }\n";
    auto sh = [](GLenum k, const char* s) { GLuint x = glCreateShader(k); glShaderSource(x, 1, &s, nullptr); glCompileShader(x); return x; };
    GLuint p = glCreateProgram();
    glAttachShader(p, sh(GL_VERTEX_SHADER, vs)); glAttachShader(p, sh(GL_FRAGMENT_SHADER, fs)); glLinkProgram(p);
    GLint ok = 0; glGetProgramiv(p, GL_LINK_STATUS, &ok);
    return ok ? p : 0;
}
// Draw the bound texture into a w x h target (texel centres line up with level `lvl` when w x h is that level's size).
std::vector<uint8_t> draw_minified(GLuint prog, int w, int h, float lod = -1.f) {
    GLuint tex_unit_keep = 0; (void)tex_unit_keep;
    GLuint rt, fbo, vao;
    GLint bound = 0; glGetIntegerv(GL_TEXTURE_BINDING_2D, &bound);
    glGenTextures(1, &rt); glBindTexture(GL_TEXTURE_2D, rt);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, w, h, 0, GL_RGBA, GL_UNSIGNED_BYTE, nullptr);
    glGenFramebuffers(1, &fbo); glBindFramebuffer(GL_FRAMEBUFFER, fbo);
    glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, rt, 0);
    glBindTexture(GL_TEXTURE_2D, (GLuint)bound);
    glGenVertexArrays(1, &vao); glBindVertexArray(vao);
    glViewport(0, 0, w, h); glUseProgram(prog); glUniform1f(glGetUniformLocation(prog, "lod"), lod);
    glDrawArrays(GL_TRIANGLES, 0, 3);
    std::vector<uint8_t> px((size_t)w * h * 4);
    glReadPixels(0, 0, w, h, GL_RGBA, GL_UNSIGNED_BYTE, px.data());
    glBindFramebuffer(GL_FRAMEBUFFER, 0); glDeleteFramebuffers(1, &fbo); glDeleteTextures(1, &rt); glDeleteVertexArrays(1, &vao);
    return px;
}
}  // namespace

int main(int, char**) {
    if (SDL_Init(SDL_INIT_VIDEO) != 0) { std::printf("SKIP: no display (%s)\n", SDL_GetError()); return 0; }
    SDL_GL_SetAttribute(SDL_GL_CONTEXT_MAJOR_VERSION, 3); SDL_GL_SetAttribute(SDL_GL_CONTEXT_MINOR_VERSION, 3);
    SDL_GL_SetAttribute(SDL_GL_CONTEXT_PROFILE_MASK, SDL_GL_CONTEXT_PROFILE_CORE);
    SDL_Window* win = SDL_CreateWindow("test_astc_gl", 0, 0, 64, 64, SDL_WINDOW_OPENGL | SDL_WINDOW_HIDDEN);
    SDL_GLContext ctx = win ? SDL_GL_CreateContext(win) : nullptr;
    if (!ctx || !gladLoadGL((GLADloadfunc)SDL_GL_GetProcAddress)) { std::printf("SKIP: no OpenGL 3.3 context (%s)\n", SDL_GetError()); return 0; }
    std::string why;
    const bool have = psp_astc_gpu_detect(&why);
    std::printf("renderer %s: ASTC %s (%s)\n", (const char*)glGetString(GL_RENDERER), have ? "yes" : "no", why.c_str());
    if (!have) { std::printf("SKIP: this driver has no ASTC\n"); return 0; }
    GLuint prog = program();
    CHECK(prog != 0, "shader");
    PspAstcLevels L; std::string err;
    psp_astc_levels(kFile, sizeof kFile, L, &err);

    // the full chain
    GLuint tex; glGenTextures(1, &tex); glBindTexture(GL_TEXTURE_2D, tex);
    int levels = 0; unsigned ge = 0;
    CHECK(psp_astc_gl_upload(kFile, sizeof kFile, true, &levels, &ge) && levels == 5 && ge == 0, "upload with levels");
    for (int i = 0; i < 5; i++) {
        GLint w = 0, h = 0, fmt = 0, comp = 0;
        glGetTexLevelParameteriv(GL_TEXTURE_2D, i, GL_TEXTURE_WIDTH, &w);
        glGetTexLevelParameteriv(GL_TEXTURE_2D, i, GL_TEXTURE_HEIGHT, &h);
        glGetTexLevelParameteriv(GL_TEXTURE_2D, i, GL_TEXTURE_INTERNAL_FORMAT, &fmt);
        glGetTexLevelParameteriv(GL_TEXTURE_2D, i, GL_TEXTURE_COMPRESSED, &comp);
        CHECK(w == kLevels[i].w && h == kLevels[i].h && fmt == (GLint)psp_astc_gl_format(6, 6) && comp, "level stored as ASTC at its size");
    }
    // Each level drawn at its own size with a mipmap filter: the sampler picks that level, texel centres on pixel centres, so the
    // picture is the driver's decode of that level. (Not glGetTexImage: llvmpipe's read-back of a compressed level 0 hits a Mesa
    // "Unexpected format in _mesa_decompress_image" error.) Diff 0 or 1 = the driver's decode equals astcenc's.
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE); glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST_MIPMAP_NEAREST);
    for (int i = 0; i < 5; i++) {   // textureLod(i): that level exactly
        const int d = max_diff(draw_minified(prog, kLevels[i].w, kLevels[i].h, float(i)), cpu_level(L, i, kLevels[i].w, kLevels[i].h));
        std::printf("level %d drawn at %dx%d: vs our CPU decode of it max diff %d\n", i, kLevels[i].w, kLevels[i].h, d);
        CHECK(d <= 1, "the GPU samples the pre-built level, decoded as on the CPU");
    }
    for (int i = 1; i < 3; i++) {   // the sampler's own choice (10x6 / 5x3: both axes halve, LOD = i): the game's case
        const int d = max_diff(draw_minified(prog, kLevels[i].w, kLevels[i].h), cpu_level(L, i, kLevels[i].w, kLevels[i].h));
        std::printf("minified draw at %dx%d: vs level %d max diff %d\n", kLevels[i].w, kLevels[i].h, i, d);
        CHECK(d <= 1, "a minified draw with a mipmap filter reads the pre-built level");
    }
    // level 0 only: MAX_LEVEL 0 keeps it complete under a mipmap filter (a draw at 5x3 reads level 0, not black)
    GLuint t0; glGenTextures(1, &t0); glBindTexture(GL_TEXTURE_2D, t0);
    CHECK(psp_astc_gl_upload(kFile, kLevel0End, true, &levels, &ge) && levels == 1, "upload level 0 only");
    GLint maxl = -1; glGetTexParameteriv(GL_TEXTURE_2D, GL_TEXTURE_MAX_LEVEL, &maxl);
    CHECK(maxl == 0, "MAX_LEVEL 0");
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR_MIPMAP_LINEAR);
    {
        std::vector<uint8_t> px = draw_minified(prog, 5, 3);
        long sum = 0; for (size_t i = 0; i < px.size(); i += 4) sum += px[i] + px[i + 1] + px[i + 2];
        CHECK(sum > 0, "level-0-only texture is complete (not black)");
    }
    // not an .astc: refused before any GL call
    const uint8_t junk[32] = {1, 2, 3};
    CHECK(!psp_astc_gl_upload(junk, sizeof junk, true, &levels, &ge) && ge == 0, "junk refused");
    CHECK(glGetError() == GL_NO_ERROR, "no GL error left");
    SDL_GL_DeleteContext(ctx); SDL_DestroyWindow(win); SDL_Quit();
    if (g_fail) { std::fprintf(stderr, "%d check(s) failed\n", g_fail); return 1; }
    std::printf("all ASTC GL upload tests passed\n");
    return 0;
}
