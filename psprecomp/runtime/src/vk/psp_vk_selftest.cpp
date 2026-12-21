// A known-picture check of the Vulkan layer on the driver in use. A broken driver (a custom one a player installed, an
// old vendor one) can start without a single error and then draw garbage (thin noise columns, a black screen): nothing
// crashes, so nothing falls back.
#include "vkgl.h"
#include "../../include/psp_gl.h"

#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <vector>

namespace vkgl {
namespace {

const char* const kVs = R"GLSL(
layout(location = 0) in vec2 a_pos;
layout(location = 1) in vec4 a_col;
out vec4 v_col;
out vec2 v_uv;
uniform vec4 u_k;
void main() {
    v_col = a_col * u_k;
    v_uv = a_pos * 0.5 + 0.5;
    gl_Position = vec4(a_pos, 0.0, 1.0);
}
)GLSL";

const char* const kFs = R"GLSL(
in vec4 v_col;
in vec2 v_uv;
uniform sampler2D u_tex;
out vec4 o_col;
void main() {
    o_col = v_col * texture(u_tex, v_uv);
}
)GLSL";

bool near(int a, int b, int tol) { return a >= b - tol && a <= b + tol; }

}  // namespace

bool selftest(std::string* why) {
    auto fail = [&](const std::string& m) { if (why) *why = m; return false; };
    if (const char* f = std::getenv("PSPRECOMP_VK_SELFTEST")) if (!std::strcmp(f, "fail")) return fail("forced to fail by PSPRECOMP_VK_SELFTEST=fail (testing the fallback)");
    while (glGetError() != GL_NO_ERROR) {}
    GLuint tex = 0, tgt = 0, fbo = 0, vbo = 0, vao = 0, vs = 0, fs = 0, prog = 0;
    auto cleanup = [&] {
        if (prog) glDeleteProgram(prog);
        if (vs) glDeleteShader(vs);
        if (fs) glDeleteShader(fs);
        if (vao) glDeleteVertexArrays(1, &vao);
        if (vbo) glDeleteBuffers(1, &vbo);
        if (fbo) glDeleteFramebuffers(1, &fbo);
        const GLuint t[2] = {tex, tgt};
        glDeleteTextures(2, t);
    };
    const int N = 16;
    // a 2x2 texture, every texel (255, 255, 128, 255)
    uint8_t texels[16];
    for (int i = 0; i < 4; i++) { texels[i * 4] = 255; texels[i * 4 + 1] = 255; texels[i * 4 + 2] = 128; texels[i * 4 + 3] = 255; }
    glGenTextures(1, &tex);
    glBindTexture(GL_TEXTURE_2D, tex);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA, 2, 2, 0, GL_RGBA, GL_UNSIGNED_BYTE, texels);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
    glGenTextures(1, &tgt);
    glBindTexture(GL_TEXTURE_2D, tgt);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA, N, N, 0, GL_RGBA, GL_UNSIGNED_BYTE, nullptr);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
    glGenFramebuffers(1, &fbo);
    glBindFramebuffer(GL_FRAMEBUFFER, fbo);
    glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, tgt, 0);
    if (glCheckFramebufferStatus(GL_FRAMEBUFFER) != GL_FRAMEBUFFER_COMPLETE) { glBindFramebuffer(GL_FRAMEBUFFER, 0); cleanup(); return fail("test target incomplete"); }

    auto compile = [&](GLenum type, const char* body, GLuint* out) {
        const char* src[2] = {PSP_GLSL_VERSION, body};
        *out = glCreateShader(type);
        glShaderSource(*out, 2, src, nullptr);
        glCompileShader(*out);
        GLint ok = 0;
        glGetShaderiv(*out, GL_COMPILE_STATUS, &ok);
        return ok != 0;
    };
    if (!compile(GL_VERTEX_SHADER, kVs, &vs) || !compile(GL_FRAGMENT_SHADER, kFs, &fs)) { glBindFramebuffer(GL_FRAMEBUFFER, 0); cleanup(); return fail("test shader did not compile"); }
    prog = glCreateProgram();
    glAttachShader(prog, vs);
    glAttachShader(prog, fs);
    glLinkProgram(prog);
    GLint ok = 0;
    glGetProgramiv(prog, GL_LINK_STATUS, &ok);
    if (!ok) { glBindFramebuffer(GL_FRAMEBUFFER, 0); cleanup(); return fail("test program did not link"); }

    // one triangle covering the target; colour (0.25, 0.5, 0.75, 1) per vertex
    const float verts[3 * 6] = {-1, -1, 0.25f, 0.5f, 0.75f, 1, 3, -1, 0.25f, 0.5f, 0.75f, 1, -1, 3, 0.25f, 0.5f, 0.75f, 1};
    glGenVertexArrays(1, &vao);
    glBindVertexArray(vao);
    glGenBuffers(1, &vbo);
    glBindBuffer(GL_ARRAY_BUFFER, vbo);
    glBufferData(GL_ARRAY_BUFFER, sizeof verts, verts, GL_STATIC_DRAW);
    glEnableVertexAttribArray(0);
    glVertexAttribPointer(0, 2, GL_FLOAT, GL_FALSE, 6 * 4, reinterpret_cast<void*>(0));
    glEnableVertexAttribArray(1);
    glVertexAttribPointer(1, 4, GL_FLOAT, GL_FALSE, 6 * 4, reinterpret_cast<void*>(8));

    glDisable(GL_BLEND); glDisable(GL_DEPTH_TEST); glDisable(GL_CULL_FACE); glDisable(GL_SCISSOR_TEST);
    glColorMask(GL_TRUE, GL_TRUE, GL_TRUE, GL_TRUE);
    glViewport(0, 0, N, N);
    glUseProgram(prog);
    glActiveTexture(GL_TEXTURE0);
    glBindTexture(GL_TEXTURE_2D, tex);
    glUniform1i(glGetUniformLocation(prog, "u_tex"), 0);

    // scene 1: u_k = (1, 0.5, 1, 1): expect (0.25, 0.25, 0.75*0.5, 1) = (64, 64, 96, 255)
    // scene 2: u_k = (0, 1, 0.5, 1): expect (0, 0.5, 0.75*0.5*0.5, 1) = (0, 128, 48, 255): a second uniform value must not leave scene 1's behind
    struct Scene { float k[4]; int want[4]; } scenes[2] = {{{1, 0.5f, 1, 1}, {64, 64, 96, 255}}, {{0, 1, 0.5f, 1}, {0, 128, 48, 255}}};
    std::string bad;
    for (int s = 0; s < 2 && bad.empty(); s++) {
        glClearColor(1, 0, 1, 1);
        glClear(GL_COLOR_BUFFER_BIT);
        glUniform4f(glGetUniformLocation(prog, "u_k"), scenes[s].k[0], scenes[s].k[1], scenes[s].k[2], scenes[s].k[3]);
        glDrawArrays(GL_TRIANGLES, 0, 3);
        std::vector<uint8_t> px(size_t(N) * N * 4, 0xAB);
        glReadPixels(0, 0, N, N, GL_RGBA, GL_UNSIGNED_BYTE, px.data());
        int wrong = 0;
        for (int i = 0; i < N * N; i++) {
            const uint8_t* p = &px[size_t(i) * 4];
            if (!(near(p[0], scenes[s].want[0], 3) && near(p[1], scenes[s].want[1], 3) && near(p[2], scenes[s].want[2], 3) && near(p[3], scenes[s].want[3], 3))) wrong++;
        }
        if (wrong) {
            const uint8_t* p = &px[size_t(N / 2 * N + N / 2) * 4];
            char b[200];
            std::snprintf(b, sizeof b, "test scene %d: %d of %d pixels wrong (centre %d,%d,%d,%d, wanted %d,%d,%d,%d)", s + 1, wrong, N * N, p[0], p[1], p[2], p[3],
                          scenes[s].want[0], scenes[s].want[1], scenes[s].want[2], scenes[s].want[3]);
            bad = b;
        }
    }
    glBindFramebuffer(GL_FRAMEBUFFER, 0);
    glBindVertexArray(0);
    glUseProgram(0);
    cleanup();
    const GLenum e = glGetError();
    if (!bad.empty()) return fail(bad);
    if (e != GL_NO_ERROR) { char b[64]; std::snprintf(b, sizeof b, "GL error 0x%x in the test", unsigned(e)); return fail(b); }
    std::fprintf(stderr, "[VKGL] self-test passed (two test scenes drew the expected pixels)\n");
    return true;
}

}  // namespace vkgl
