// Host TrueType files that stand in for the PSP firmware fonts (sceFont HLE).
#pragma once
#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

// Resolves the regular face (PSPRECOMP_FONT, else DejaVu Sans) and its "<name>-Bold.ttf" sibling (empty when absent).
// Returns false if no regular face is readable.
bool psp_font_host_files(std::string* regular, std::string* bold);

// HD text. The game draws its text lines (item names, descriptions, numbers, subtitles) with sceFontGetCharGlyphImage
// into small 4-bit buffers that it later uses as CLUT4 textures.
int psp_font_hd_scale();
bool psp_font_hd_strip(const uint8_t* mem, size_t avail, int width, int height, int bufw,
                       std::vector<uint8_t>& cov, int& hw, int& hh);
