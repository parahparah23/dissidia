// Host TrueType files that stand in for the PSP firmware fonts (sceFont HLE).
#pragma once
#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

// Resolves the regular face (PSPRECOMP_FONT, else DejaVu Sans) and its "<name>-Bold.ttf" sibling (empty when absent).
// Returns false if no regular face is readable. sceFont text uses exactly these files, so UI the runtime draws can
// match it.
bool psp_font_host_files(std::string* regular, std::string* bold);

// HD text. The game draws its text lines (item names, descriptions, numbers, subtitles) with sceFontGetCharGlyphImage
// into small 4-bit buffers that it later uses as CLUT4 textures. The HLE also draws each glyph at PSPRECOMP_TEXT_SCALE
// x (default 3, 1 = off) into a shadow canvas; psp_font_hd_strip() returns it as 8-bit coverage when such a buffer is
// bound (non-font parts upscaled). False for other textures or after any content change.
int psp_font_hd_scale();
bool psp_font_hd_strip(const uint8_t* mem, size_t avail, int width, int height, int bufw,
                       std::vector<uint8_t>& cov, int& hw, int& hh);
