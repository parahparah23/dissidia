#pragma once
// sceMpeg HLE (PSMF / MPEG-PS movie playback). See psp_hle_mpeg.cpp.
// Registered from psp_hle_register_all_modules() via psp_hle_register_mpeg()
// (declared in hle/psp_hle.h).
#include "hle/psp_hle.h"

// Movie frame registry for the GE texture cache. sceMpeg writes each decoded frame into a guest buffer; this reports
// whether `masked_addr` (exact address, 128 MB mask) is such a buffer in GE format `pixel_format`, the serial of its
// latest frame and the valid rows. Thread-safe (game thread writes, GE thread reads).
#include <cstdint>
bool psp_mpeg_frame_info(uint32_t masked_addr, int pixel_format, uint32_t* serial, int* rows);
