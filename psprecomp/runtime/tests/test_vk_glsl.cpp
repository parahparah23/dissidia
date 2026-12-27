// Converts the shipped uber-shader (and its PSP_FX variant) to Vulkan GLSL, compiles both stages to SPIR-V and checks the
// reported std140 block layout. No GPU needed.
#include "../src/vk/psp_vk_glsl.h"
#include "psp_ge_shader_src.h"
#include "../src/psp_screenfx_glsl.h"
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iterator>

using namespace pspvk;
static int fails = 0;
#define CHECK(c) do { if (!(c)) { std::printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #c); fails++; } } while (0)

static void one(const char* tag, const std::string& defines) {
    ConvertedProgram p; std::string err;
    if (!convert_glsl_to_vulkan(defines, k_vertex_shader_src, k_fragment_shader_src, &p, &err)) { std::printf("FAIL %s convert: %s\n", tag, err.c_str()); fails++; return; }
    std::vector<uint32_t> v, f;
    if (!compile_to_spirv(Stage::Vertex, p.vertex, &v, &err)) { std::printf("FAIL %s vertex: %s\n", tag, err.c_str()); fails++; }
    if (!compile_to_spirv(Stage::Fragment, p.fragment, &f, &err)) { std::printf("FAIL %s fragment: %s\n", tag, err.c_str()); fails++; }
    std::printf("%s: vertex %zu words, fragment %zu words, ubo %u bytes, %zu uniforms\n", tag, v.size(), f.size(), p.ubo_size, p.uniforms.size());
    CHECK(!v.empty() && v[0] == 0x07230203u);
    CHECK(p.fragment.find("clamp(color, 0.0, 1.0)") != std::string::npos);   // HDR Scene: un-blended draws stay 0..1 on fp16 targets
    CHECK(p.samplers.size() == 1 && p.samplers[0] == "u_texture");
    const UniformMember* w = p.find("u_world"); const UniformMember* lt = p.find("u_lt"); const UniformMember* b = p.find("u_bones");
    CHECK(w && w->offset % 16 == 0 && w->size == 64);
    CHECK(b && b->array == 8 && b->stride == 64 && b->size == 512);
    CHECK(lt && lt->array == 20 && lt->size == 320);
    const UniformMember* cr = p.find("u_color_test_ref");
    CHECK(cr && cr->offset % 16 == 0 && cr->size == 12);
    for (auto& u : p.uniforms) for (auto& o : p.uniforms) if (&u != &o) CHECK(u.offset + u.size <= o.offset || o.offset + o.size <= u.offset);   // no overlaps
    CHECK(p.ubo_size % 16 == 0);
}

// The two orders GLSL allows, as the headset's shaders write them: both stages get the same location.
static void interpolation_first() {
    ConvertedProgram p; std::string err; std::vector<uint32_t> spv;
    CHECK(convert_glsl_to_vulkan("", "flat out vec3 v_a;\nout flat vec3 v_b;\nvoid main() { v_a = v_b = vec3(1.0); gl_Position = vec4(0.0); }\n",
                                 "flat in vec3 v_a;\nin flat vec3 v_b;\nout vec4 c;\nvoid main() { c = vec4(v_a + v_b, 1.0); }\n", &p, &err));
    CHECK(compile_to_spirv(Stage::Vertex, p.vertex, &spv, &err)); CHECK(compile_to_spirv(Stage::Fragment, p.fragment, &spv, &err));
}

// Every source of the shipped pack (android/shaders/) compiles: one that does not is retried by players' devices and shows the compile screen.
static void pack_compiles() {
    int n = 0;
    for (const auto& e : std::filesystem::directory_iterator(PSPVK_SHADER_LIST_DIR)) {
        const std::string name = e.path().filename().string();
        if (e.path().extension() != ".glsl") continue;
        const Stage st = name.find(".vert.") != std::string::npos ? Stage::Vertex : name.find(".frag.") != std::string::npos ? Stage::Fragment : Stage::Compute;
        std::ifstream in(e.path(), std::ios::binary);
        const std::string src((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
        std::vector<uint32_t> spv; std::string err;
        if (!compile_to_spirv(st, src, &spv, &err)) { std::printf("FAIL pack shader %s: %s\n", name.c_str(), err.c_str()); fails++; }
        n++;
    }
    std::printf("shader list: %d sources\n", n);
    CHECK(n > 0);
}

// The SPIR-V cache: a cut-off file is compiled again, and a source that failed is remembered and not recorded.
static void cache_checks() {
    namespace fs = std::filesystem;
    const fs::path dir = fs::temp_directory_path() / "pspvk_cache_test";
    fs::remove_all(dir);
    setenv("PSPRECOMP_VK_CACHE_DIR", dir.string().c_str(), 1);
    const std::string good = "#version 450\nvoid main() { gl_Position = vec4(0.0); }\n", bad = "#version 450\nuniform U { };\nvoid main() {}\n";
    std::vector<uint32_t> spv; std::string err;
    CHECK(!cache_has(Stage::Vertex, good));
    CHECK(compile_cached(Stage::Vertex, good, &spv, &err));
    CHECK(cache_has(Stage::Vertex, good));
    for (const auto& e : fs::directory_iterator(dir)) if (e.path().extension() == ".spv") fs::resize_file(e.path(), 8);
    CHECK(!cache_has(Stage::Vertex, good));
    spv.clear();
    CHECK(compile_cached(Stage::Vertex, good, &spv, &err) && spv.size() > 5);
    CHECK(cache_has(Stage::Vertex, good));
    CHECK(!compile_cached(Stage::Vertex, bad, &spv, &err));
    CHECK(!cache_known_failed(Stage::Vertex, bad));
    cache_mark_failed(Stage::Vertex, bad);
    CHECK(cache_known_failed(Stage::Vertex, bad) && !cache_known_failed(Stage::Vertex, good));
    int recorded = 0;
    for (const auto& e : fs::directory_iterator(dir / "src")) { (void)e; recorded++; }
    CHECK(recorded == 1);
    fs::remove_all(dir);
}

// The path-traced light trial (PSPRECOMP_RT_GI): every pass converts and compiles within the layer's 4 samplers.
static void gi_compiles() {
    const struct { const char* name; std::string body; bool rt; } passes[] = {
        {"trace", rt_gi_source(), true}, {"temporal", k_fs_gi_temporal, false}, {"blur", k_fs_gi_blur, false}, {"mean", k_fs_gi_mean, false}, {"apply", k_fs_gi_apply, false}};
    for (const auto& p : passes) {
        ConvertedProgram q; std::vector<uint32_t> f; std::string err;
        if (!convert_glsl_to_vulkan("", k_vs, std::string(k_common) + p.body, &q, &err) || !compile_to_spirv(Stage::Fragment, q.fragment, &f, &err)) {
            std::printf("FAIL light trial %s: %s\n", p.name, err.c_str()); fails++;
        }
        CHECK(q.samplers.size() <= 4 && q.uses_rt == p.rt);
    }
}

int main() {
    interpolation_first();
    gi_compiles();
    pack_compiles();
    cache_checks();
    one("uber", "");
    one("uber+FX", "#define PSP_FX 1\n");
    // A bool in the second stage only, mismatching types, and unsupported types are reported.
    ConvertedProgram p; std::string err;
    CHECK(!convert_glsl_to_vulkan("", "void main(){}", "uniform float a;\nuniform int a;\nvoid main(){}", &p, &err));
    CHECK(!convert_glsl_to_vulkan("", "void main(){}", "uniform dmat4 m;\nvoid main(){}", &p, &err));
    {   // only a sampler (the settings screen's overlay quad): the block must not be empty, and both stages compile
        ConvertedProgram q; std::vector<uint32_t> v, f;
        CHECK(convert_glsl_to_vulkan("", "in vec2 a_pos;\nin vec2 a_uv;\nout vec2 v_uv;\nvoid main() { v_uv = a_uv; gl_Position = vec4(a_pos, 0.0, 1.0); }\n",
                                     "in vec2 v_uv;\nout vec4 o_col;\nuniform sampler2D u_tex;\nvoid main() { o_col = texture(u_tex, v_uv); }\n", &q, &err));
        CHECK(compile_to_spirv(Stage::Vertex, q.vertex, &v, &err));
        CHECK(compile_to_spirv(Stage::Fragment, q.fragment, &f, &err));
        CHECK(q.samplers.size() == 1 && q.ubo_size > 0);
    }
    std::printf(fails ? "FAILED\n" : "PASS\n");
    return fails ? 1 : 0;
}
