// games/dissidia/runtime/gim_decode.h — decoder for the menu GIM textures and
// the 'menu pak' archives that hold them (tools/gim_encode.py and
// tools/menu_pack.py are the Python counterparts).
//
// Pure C++17, no runtime dependencies (host-testable: tests/test_gim_decode.cpp).
//
// GIM: "MIG.00.1PSP" file of nested blocks { u16 id, u16 pad, u32 size, u32 next, u32 data }. Block 2/3 = containers, 4
// = image, 5 = palette. Image/palette block: { u16 hdr, pad, format, order, w, h, ..., u32 plane_offset at +0x1C (data
// at header + offset) }.
//
// Formats: 0 RGB565, 1 RGBA5551, 2 RGBA4444, 3 RGBA8888, 4..7 INDEX4/8/16/32; order 1 = PSP swizzled (16x8 byte
// blocks). Indexed images use the picture's palette block.
#pragma once

#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

namespace dissidia {

struct GimImage {
    int w = 0, h = 0;
    std::vector<uint32_t> rgba;   // straight alpha, uint32 = 0xAABBGGRR (R in the low byte)
};

/// Number of image blocks in a GIM file (0 if it is not a GIM).
int gim_image_count(const uint8_t* d, size_t n);
/// Decode image `index` to RGBA8. Returns false (and *err) for malformed or
/// unsupported data.
bool gim_decode(const uint8_t* d, size_t n, int index, GimImage* out, std::string* err = nullptr);

/// Picture 0 of an 8 bit GIM with RGBA8888 colours as the texture pack ids are made from (psp_texpack_make_id): rows packed to the width, 256 colours.
struct GimPlane8 { int w = 0, h = 0; std::vector<uint8_t> texels; uint8_t clut[1024] = {}; };
bool gim_plane8(const uint8_t* d, size_t n, GimPlane8* out);

/// 'menu pak' / 'mess pak' archive: entry `i` as a pointer+length into `d`
/// (len 0 = empty slot). Returns false if the archive is malformed or i is out of range.
bool menu_pak_entry(const uint8_t* d, size_t n, int i, const uint8_t** p, size_t* len);

}  // namespace dissidia
