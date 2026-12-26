// GL-style GLSL (loose uniforms, version-less body) -> Vulkan GLSL 450 -> SPIR-V. The uber-shader and the user FX
// shaders (FX_SHADERS.md) are written against OpenGL (loose `uniform` declarations, location-less varyings), which
// Vulkan lacks, so the text is converted:
//   * every non-sampler `uniform` becomes a member of ONE std140 block (set 0, binding 0) shared by both stages;
//     `bool` uniforms are stored as int and the name is #defined back to `(name != 0)`;
//   * `uniform sampler2D` gets (set 1, binding n); in/out without a layout get a location (by name across stages);
//   * the vertex main() gets a wrapper that maps GL clip depth [-w,w] to Vulkan's [0,w].
// The block layout (offsets) is reported so the draw path can write values by uniform name.
#pragma once
#include <cstdint>
#include <string>
#include <vector>

namespace pspvk {

struct UniformMember {
    std::string name;       // as in the GLSL source (a bool keeps its name; it is stored as an int)
    std::string type;       // GLSL type
    int array = 0;          // 0 = not an array
    uint32_t offset = 0;    // std140 byte offset in the block
    uint32_t size = 0;      // bytes occupied (array: stride * count)
    uint32_t stride = 0;    // array element stride (0 when not an array)
};

struct ConvertedProgram {
    std::string vertex, fragment;                 // GLSL 450, ready for glslang
    std::vector<UniformMember> uniforms;
    uint32_t ubo_size = 0;                        // rounded to 16
    std::vector<std::string> samplers;            // binding n = index, descriptor set 1
    bool uses_rt = false;                         // declares `uniform accelerationStructureEXT x;` -> set 2, binding 0 (ray query)
    uint32_t vertex_inputs = 0;                   // bit n: the vertex shader declares `layout(location = n) in`
    const UniformMember* find(const std::string& name) const;
};

/// vs/fs: GLSL bodies without "#version" (anything before the first declaration, e.g. "#define PSP_FX 1", goes in `defines`).
bool convert_glsl_to_vulkan(const std::string& defines, const std::string& vs, const std::string& fs,
                            ConvertedProgram* out, std::string* err);

/// Drops "#version" and "precision" lines (the GL front matter) from a GL shader source.
std::string strip_glsl_version(const std::string& src);

// Compute: the ray-query passes (psp_vk_rt.h) and the frame replay (vkgl_core.cpp). What uses GL_EXT_ray_query is compiled for Vulkan 1.2 / SPIR-V 1.4,
// everything else for Vulkan 1.1.
enum class Stage { Vertex, Fragment, Compute };
/// glslang (not available when built with PSPVK_NO_GLSLANG, e.g. Android: those builds only load cached SPIR-V).
/// Thread-safe after the first call.
bool compile_to_spirv(Stage stage, const std::string& glsl450, std::vector<uint32_t>* spirv, std::string* err);

/// SPIR-V through the on-disk cache: the key is a hash of the exact Vulkan GLSL text, so the files are portable between
/// platforms (a desktop run fills the cache; an Android build without glslang loads it). Directory:
/// PSPRECOMP_VK_CACHE_DIR, else ~/.cache/dissidia-vk (XDG_CACHE_HOME). On a miss it compiles (when glslang is built in)
/// and stores the result.
bool compile_cached(Stage stage, const std::string& glsl450, std::vector<uint32_t>* spirv, std::string* err);

/// Called (from any thread) when compile_cached misses the cache and is about to compile, for the "Compiling shaders"
/// toast. set_compile_miss_hook(nullptr) or compile_miss_quiet(true) (boot warm-up, which has its own progress screen)
/// silence it.
void set_compile_miss_hook(void (*fn)());
void compile_miss_quiet(bool quiet);
/// A pipeline (driver-side shader compile) was created during play and took long: the same toast / hook as a SPIR-V miss.
void note_compile_miss();

/// The cache key of a source (the file name of its .spv) and the cache folder; load_cached_spirv reads a .spv by key (pipeline warm-up).
uint64_t cache_hash(Stage stage, const std::string& glsl450);
std::string cache_directory();
bool load_cached_spirv(Stage stage, uint64_t hash, std::vector<uint32_t>* spirv);

/// Whether the cache already holds the SPIR-V for this source (no compile, no read of the file's contents).
bool cache_has(Stage stage, const std::string& glsl450);

/// Shader recording (PSPRECOMP_VK_RECORD=0 off): every source handed to compile_cached is also written once to
/// <cache>/src/<hash>.<stage>.glsl. These lists keep the release's shader pack (android/shaders/,
/// android/sync_shader_list.py) complete, so phones compile nothing during play.
bool shader_recording();

/// A source the warm-up could not compile is marked in the cache (<name>.fail) and not tried again on later starts.
void cache_mark_failed(Stage stage, const std::string& glsl);
bool cache_known_failed(Stage stage, const std::string& glsl);

/// The shader pack (android/pack_shaders.py -> assets/shaders.pack in the APK): GLSL sources to compile ahead of play. Format: "PSHD", u32 count,
/// then per entry u8 stage ('v' 'f' 'c'), u32 length, the text (little endian).
struct PackShader { Stage stage; std::string glsl; };
bool parse_shader_pack(const std::vector<uint8_t>& data, std::vector<PackShader>* out);

}  // namespace pspvk
