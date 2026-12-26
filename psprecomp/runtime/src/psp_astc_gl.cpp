// ASTC texture-pack files as GPU blocks: does the renderer sample ASTC LDR, and the upload of a file's levels. Render
// thread only (GL calls). psp_ge_texture.cpp decides with these; runtime/tests/test_astc_gl.cpp runs them on a real
// driver.
#include "psp_astc_gl.h"
#include "psp_tex_pack.h"
#include "psp_gl.h"
#ifdef PSPRECOMP_HAVE_VKGL
#include "vk/vkgl.h"
#endif
#include <algorithm>
#include <cstdio>
#include <cstring>

bool psp_astc_gpu_detect(std::string* why) {
    auto say = [&](const char* s) { if (why) *why = s; };
    // the three block sizes tools/texpack_astc.py writes
    const unsigned fm[3] = {psp_astc_gl_format(4, 4), psp_astc_gl_format(5, 5), psp_astc_gl_format(6, 6)};
#ifdef PSPRECOMP_HAVE_VKGL
    if (vkgl::active()) {
        const bool on = vkgl::astc_ldr(fm[0]) && vkgl::astc_ldr(fm[1]) && vkgl::astc_ldr(fm[2]);
        say(on ? "Vulkan textureCompressionASTC_LDR" : "this Vulkan device has no ASTC LDR");
        return on;
    }
#endif
    (void)fm;
    const char* ver = reinterpret_cast<const char*>(glGetString(GL_VERSION));
    int maj = 0, min = 0;
    if (ver && std::sscanf(ver, "OpenGL ES %d.%d", &maj, &min) == 2 && (maj > 3 || (maj == 3 && min >= 2))) { say("OpenGL ES 3.2"); return true; }
    GLint n = 0;
    while (glGetError() != GL_NO_ERROR) {}
    glGetIntegerv(GL_NUM_EXTENSIONS, &n);
    bool on = false;
    for (GLint i = 0; i < n && !on; i++) {
        const char* x = reinterpret_cast<const char*>(glGetStringi(GL_EXTENSIONS, GLuint(i)));
        if (x && !std::strcmp(x, "GL_KHR_texture_compression_astc_ldr")) on = true;
    }
    while (glGetError() != GL_NO_ERROR) {}
    say(on ? "GL_KHR_texture_compression_astc_ldr" : "the GL driver has no ASTC");
    return on;
}

bool psp_astc_gl_upload(const uint8_t* file, size_t len, bool check, int* levels, unsigned* gl_error) {
    if (gl_error) *gl_error = 0;
    PspAstcLevels L; std::string err;
    if (!psp_astc_levels(file, len, L, &err)) return false;
    const unsigned fm = psp_astc_gl_format(L.bx, L.by);
    if (check) while (glGetError() != GL_NO_ERROR) {}
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_BASE_LEVEL, 0);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAX_LEVEL, L.levels - 1);   // a short chain is complete up to its last level; before level 0: the Vulkan layer makes room for this many
    int w = L.w, h = L.h;
    for (int i = 0; i < L.levels; i++) {
        glCompressedTexImage2D(GL_TEXTURE_2D, i, fm, w, h, 0, (GLsizei)L.size[i], L.data[i]);
        w = std::max(1, w >> 1); h = std::max(1, h >> 1);
    }
    if (check) {
        const GLenum ge = glGetError();
        if (ge != GL_NO_ERROR) {
            if (gl_error) *gl_error = ge;
            glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAX_LEVEL, 1000);
            return false;
        }
    }
    if (levels) *levels = L.levels;
    return true;
}
