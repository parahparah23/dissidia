// #18: a voice plays the bytes its sample had at the key-on, also when a load overwrites them while it plays (one-shot and loop).
// PSPRECOMP_SAS_LIVE_OLD=1 fails it.
// A volume outside -0x1000..0x1000 (a NaN direction gives INT_MAX) is refused and the voice keeps its own: PSPRECOMP_SAS_VOL_OLD=1 fails it.
#include "../src/hle/psp_hle_sas.cpp"

void psp_hle_register(const char*, void (*)(unsigned char*, recomp_context*)) {}

static int32_t peak_after_overwrite(uint8_t* mem, bool loop, uint32_t blocks) {
    SasVoice& v = g_voices[0]; v = SasVoice{};
    const uint32_t addr = 0x08900000u, size = blocks * 16; uint8_t* s = mem + psp_off(addr);
    std::memset(s, 0, size);                                             // silence (shift 0, every nibble 0)
    recomp_context c{}; c.r[5] = 0; c.r[6] = addr; c.r[7] = size; c.r[8] = loop; hle_sceSasSetVoice(mem, &c);
    c = {}; c.r[5] = 0; hle_sceSasSetKeyOn(mem, &c);
    for (uint32_t i = 0; i < size; i++) s[i] = i % 16 < 2 ? 0 : 0x77;     // another file's data: loud
    int32_t peak = 0, x = 0;
    for (int i = 0; i < int(blocks * 28 - 100) && pull_sample(mem, v, x); i++) peak = std::max(peak, std::abs(x));
    return peak;
}
int main() {
    uint8_t* mem = static_cast<uint8_t*>(std::calloc(PSP_MEM_SIZE, 1)); int bad = 0;
    for (const bool loop : {false, true}) for (const uint32_t blocks : {64u, 5000u}) {   // (5000: more than 64 KB, PSPRECOMP_SAS_KEEP64_OLD=1 fails it)
        const int32_t p = peak_after_overwrite(mem, loop, blocks); bad += p != 0;
        std::printf("%s %s, %u blocks: peak %d after the overwrite\n", p == 0 ? "ok  " : "FAIL", loop ? "loop" : "one-shot", blocks, p);
    }
    g_voices[0] = SasVoice{};
    recomp_context c{}; c.r[6] = -0x1000; c.r[7] = 0x1000; hle_sceSasSetVolume(mem, &c);
    const bool full = c.r[2] == 0 && g_voices[0].vol_l == -0x1000 && g_voices[0].vol_r == 0x1000;
    c = {}; c.r[6] = c.r[7] = INT32_MAX; hle_sceSasSetVolume(mem, &c);
    const bool refused = uint32_t(c.r[2]) == 0x80420018U && g_voices[0].vol_l == -0x1000 && g_voices[0].vol_r == 0x1000;
    bad += !full || !refused;
    std::printf("%s the full range is taken\n%s an INT_MAX volume is refused (voice at %d / %d)\n", full ? "ok  " : "FAIL", refused ? "ok  " : "FAIL", g_voices[0].vol_l, g_voices[0].vol_r);
    return bad ? 1 : 0;
}
