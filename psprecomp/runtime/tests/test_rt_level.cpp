// Which ray tracing level a GPU starts with (psp_rt.h psp_rt_level_for).
#include "psp_rt.h"
#include <cstdio>
static int fails = 0;
static void want(const char* name, PspGpuKind kind, double gb, int level) {
    const int got = psp_rt_level_for(kind, name, gb);
    if (got != level) { std::printf("FAIL %s: level %d, want %d\n", name, got, level); ++fails; }
}
int main() {
    want("AMD Radeon RX 7900 GRE (RADV NAVI31)", PspGpuKind::discrete, 16.0, 3);
    want("NVIDIA GeForce RTX 4070", PspGpuKind::discrete, 12.0, 3);
    want("AMD Radeon RX 6600 (RADV NAVI23)", PspGpuKind::discrete, 8.0, 2);
    want("NVIDIA GeForce RTX 3050 Laptop GPU", PspGpuKind::discrete, 4.0, 2);
    want("AMD Custom GPU 0405 (RADV VANGOGH)", PspGpuKind::integrated, 10.0, 0);   // Steam Deck: only when chosen
    want("Turnip Adreno (TM) 740", PspGpuKind::integrated, 11.5, 0);
    want("NVIDIA GeForce GTX 1080 Ti", PspGpuKind::discrete, 11.0, 0);   // its driver lists ray query and computes it in shaders
    want("NVIDIA GeForce GTX 1660 SUPER", PspGpuKind::discrete, 6.0, 0);
    want("llvmpipe (LLVM 19.1.7, 256 bits)", PspGpuKind::other, 31.0, 0);   // a CPU
    for (const char* n : {"Vulkan: integrated", "AMD Custom GPU 0932 (radeonsi, vangogh, LLVM 19.1.7)", "AMD Radeon Graphics (radeonsi, renoir)", "AMD Radeon(TM) Graphics",
                          "AMD Radeon(TM) Vega 8 Graphics", "AMD Radeon 780M Graphics (radeonsi, phoenix)", "Mesa Intel(R) UHD Graphics 620 (KBL GT2)"})
        if (!psp_gpu_integrated_name(n)) { std::printf("FAIL %s: not taken as built in\n", n); ++fails; }
    for (const char* n : {"Vulkan: device", "AMD Radeon RX 7900 GRE (radeonsi, navi31)", "Radeon RX Vega", "AMD Radeon Pro WX 7100", "AMD Radeon VII", "NVIDIA GeForce RTX 4070/PCIe/SSE2"})
        if (psp_gpu_integrated_name(n)) { std::printf("FAIL %s: taken as built in\n", n); ++fails; }
    if (psp_gpu_integrated_name(nullptr)) ++fails;
    if (!fails) std::printf("rt_level: ok\n");
    return fails != 0;
}
