// ASTC texture-pack files as GPU blocks (issue #145; src/psp_astc_gl.cpp). Render thread only.
#pragma once
#include <cstddef>
#include <cstdint>
#include <string>

/// Whether the current renderer samples ASTC LDR in the block sizes the pack uses (4x4, 5x5, 6x6): the Vulkan layer's device
/// feature and formats, OpenGL ES 3.2, or GL_KHR_texture_compression_astc_ldr. *why says which (for the log).
bool psp_astc_gpu_detect(std::string* why);
/// Upload an .astc file (psp_astc_levels: level 0 and any pre-built levels) to the bound GL_TEXTURE_2D with glCompressedTexImage2D,
/// BASE_LEVEL 0 / MAX_LEVEL the last level. With check, glGetError is read after it: false (and *gl_error) when the driver refused it.
bool psp_astc_gl_upload(const uint8_t* file, size_t len, bool check, int* levels, unsigned* gl_error);
