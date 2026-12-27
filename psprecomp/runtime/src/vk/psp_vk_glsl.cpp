#include <cctype>
#include <string_view>
#include <atomic>
#include "psp_env_hot.h"
#include "psp_vk_glsl.h"
#ifndef PSPVK_NO_GLSLANG
#include <glslang/Public/ShaderLang.h>
#include <glslang/Public/ResourceLimits.h>
#include <SPIRV/GlslangToSpv.h>
#endif
#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <sys/stat.h>
#ifdef _WIN32
#include <direct.h>
#define PSP_MKDIR(p) _mkdir(p)
#else
#define PSP_MKDIR(p) mkdir((p), 0755)
#endif
#include <map>
#include <set>
#include <mutex>
#include <regex>
#include <sstream>

namespace pspvk {

const UniformMember* ConvertedProgram::find(const std::string& name) const {
    for (auto& u : uniforms) if (u.name == name) return &u;
    return nullptr;
}

namespace {

struct TypeInfo { uint32_t size, align; };
bool type_info(const std::string& t, TypeInfo* ti) {
    static const std::map<std::string, TypeInfo> m = {
        {"float", {4, 4}}, {"int", {4, 4}}, {"uint", {4, 4}}, {"bool", {4, 4}},
        {"vec2", {8, 8}}, {"ivec2", {8, 8}}, {"uvec2", {8, 8}},
        {"vec3", {12, 16}}, {"ivec3", {12, 16}}, {"uvec3", {12, 16}},
        {"vec4", {16, 16}}, {"ivec4", {16, 16}}, {"uvec4", {16, 16}},
        {"mat2", {32, 16}}, {"mat3", {48, 16}}, {"mat4", {64, 16}},   // std140: matrix columns are padded to vec4
    };
    auto it = m.find(t);
    if (it == m.end()) return false;
    *ti = it->second;
    return true;
}

struct Shared {
    std::vector<UniformMember> uniforms;
    std::vector<std::string> samplers;
    std::map<std::string, int> varying_loc, attr_loc;
    std::map<std::string, int> frag_out;
    bool rt = false;
};

const std::regex& re_uniform() {
    static const std::regex r(R"(^\s*uniform\s+(\w+)\s+(\w+)\s*(?:\[\s*(\d+)\s*\])?\s*;)");
    return r;
}
const std::regex& re_io() {
    static const std::regex r(R"(^\s*(?:(?:flat|smooth|noperspective)\s+)?(in|out)\s+((?:flat\s+|smooth\s+|noperspective\s+)?\w+)\s+(\w+)\s*(?:\[\s*\d+\s*\])?\s*;)");
    return r;
}

// The first word of a line: the declaration patterns are only tried on lines that can match (std::regex on every line took 55 ms at the
// start of a fight on the RP6).
std::string_view first_word(const std::string& s) {
    size_t a = 0;
    while (a < s.size() && std::isspace((unsigned char)s[a])) a++;
    size_t b = a;
    while (b < s.size() && !std::isspace((unsigned char)s[b])) b++;
    return std::string_view(s).substr(a, b - a);
}

bool convert_stage(Stage st, const std::string& src, Shared& sh, std::string* body, std::string* err) {
    std::istringstream in(src);
    std::string line, out;
    while (std::getline(in, line)) {
        std::smatch m;
        static const std::regex re_vid(R"(\bgl_VertexID\b)"), re_iid(R"(\bgl_InstanceID\b)");
        if (line.find("gl_VertexID") != std::string::npos) line = std::regex_replace(line, re_vid, "gl_VertexIndex");
        if (line.find("gl_InstanceID") != std::string::npos) line = std::regex_replace(line, re_iid, "gl_InstanceIndex");
        const std::string_view word = first_word(line);
        if (word == "uniform" && std::regex_search(line, m, re_uniform())) {
            const std::string type = m[1], name = m[2];
            const int arr = m[3].matched ? std::stoi(m[3]) : 0;
            if (type == "accelerationStructureEXT") {
                sh.rt = true;
                out += "layout(set = 2, binding = 0) uniform accelerationStructureEXT " + name + ";\n";
                out += "layout(set = 2, binding = 1, std430) readonly buffer RtTriColBlock { uint rt_tri_col[]; };\n";   // per-triangle RGBA8 (psp_rt.h)
                out += "layout(set = 2, binding = 2, std430) readonly buffer RtFxColBlock { uint rt_fx_col[]; };\n";   // the effects layer's
                continue;
            }
            if (type.rfind("sampler", 0) == 0) {
                auto it = std::find(sh.samplers.begin(), sh.samplers.end(), name);
                size_t b = it - sh.samplers.begin();
                if (it == sh.samplers.end()) sh.samplers.push_back(name);
                out += "layout(set = 1, binding = " + std::to_string(b) + ") uniform " + type + " " + name + ";\n";
                continue;
            }
            TypeInfo ti;
            if (!type_info(type, &ti)) { if (err) *err = "unsupported uniform type '" + type + "' for " + name; return false; }
            bool known = false;
            for (auto& u : sh.uniforms) if (u.name == name) {
                known = true;
                if (u.type != type || u.array != arr) { if (err) *err = "uniform '" + name + "' declared with different types in the two stages"; return false; }
            }
            if (!known) { UniformMember u; u.name = name; u.type = type; u.array = arr; sh.uniforms.push_back(u); }
            out += "\n";   // keep line numbers; the declaration moves into the block
            continue;
        }
        if ((word == "in" || word == "out" || word == "flat" || word == "smooth" || word == "noperspective") && std::regex_search(line, m, re_io())) {
            const bool is_in = m[1] == "in";
            const std::string name = m[3];
            int loc;
            if (st == Stage::Vertex && is_in) loc = sh.attr_loc.emplace(name, (int)sh.attr_loc.size()).first->second;
            else if (st == Stage::Fragment && !is_in) loc = sh.frag_out.emplace(name, (int)sh.frag_out.size()).first->second;
            else loc = sh.varying_loc.emplace(name, (int)sh.varying_loc.size()).first->second;
            out += "layout(location = " + std::to_string(loc) + ") " + line + "\n";
            continue;
        }
        out += line + "\n";
    }
    *body = out;
    return true;
}

void layout_block(std::vector<UniformMember>& us, uint32_t* total) {
    uint32_t off = 0;
    for (auto& u : us) {
        TypeInfo ti{};
        type_info(u.type, &ti);
        if (u.array) {
            const uint32_t stride = (ti.size + 15) & ~15u;
            u.stride = stride; u.size = stride * (uint32_t)u.array;
            off = (off + 15) & ~15u;
        } else {
            u.stride = 0; u.size = ti.size;
            off = (off + ti.align - 1) & ~(ti.align - 1);
        }
        u.offset = off;
        off += u.size;
    }
    *total = (off + 15) & ~15u;
}

std::string block_text(const std::vector<UniformMember>& us) {
    std::string b = "layout(std140, set = 0, binding = 0) uniform PspUniforms {\n";
    std::string defs;
    for (auto& u : us) {
        if (u.type == "bool") {
            b += "    int " + u.name + "__i;\n";
            defs += "#define " + u.name + " (" + u.name + "__i != 0)\n";
        } else {
            b += "    " + u.type + " " + u.name + (u.array ? "[" + std::to_string(u.array) + "]" : "") + ";\n";
        }
    }
    return b + "};\n" + defs;
}

}  // namespace

std::string strip_glsl_version(const std::string& s) {
    std::string out;
    size_t i = 0;
    while (i < s.size()) {
        size_t e = s.find('\n', i);
        std::string line = s.substr(i, e == std::string::npos ? std::string::npos : e - i);
        size_t k = line.find_first_not_of(" \t");
        if (!(k != std::string::npos && (line.compare(k, 8, "#version") == 0 || line.compare(k, 10, "precision ") == 0))) out += line;
        out += "\n";
        if (e == std::string::npos) break;
        i = e + 1;
    }
    return out;
}

bool convert_glsl_to_vulkan(const std::string& defines, const std::string& vs, const std::string& fs,
                            ConvertedProgram* out, std::string* err) {
    Shared sh;
    std::string vb, fb;
    if (!convert_stage(Stage::Vertex, vs, sh, &vb, err) || !convert_stage(Stage::Fragment, fs, sh, &fb, err)) return false;
    // Pass 1 saw every declaration, so the block can be finalised; bool uniforms keep their GL-visible name via #define
    // (a uniform named like a #define target would recurse; the sources never do that). A sampler-only program would
    // get an empty block, a GLSL syntax error, so it is given one unused member.
    if (sh.uniforms.empty()) { UniformMember u; u.name = "psp_unused_"; u.type = "float"; sh.uniforms.push_back(u); }
    uint32_t total = 0;
    layout_block(sh.uniforms, &total);
    const std::string blk = block_text(sh.uniforms);
    const std::string head = std::string(sh.rt ? "#version 460\n#extension GL_EXT_ray_query : require\n" : "#version 450\n") + defines + blk;

    // The vertex main(): GL clip z in [-w, w] -> Vulkan [0, w] (y is handled by the viewport's negative height).
    size_t p = vb.find("void main()");
    if (p == std::string::npos) { if (err) *err = "vertex shader has no main()"; return false; }
    vb.replace(p, 11, "void ge_gl_main()");
    vb += "\nvoid main() {\n    ge_gl_main();\n    gl_Position.z = (gl_Position.z + gl_Position.w) * 0.5;\n}\n";

    out->vertex_inputs = 0;
    {
        static const std::regex re_in(R"(layout\s*\(\s*location\s*=\s*(\d+)\s*\)\s*in\s)");
        for (auto it = std::sregex_iterator(vb.begin(), vb.end(), re_in); it != std::sregex_iterator(); ++it)
            out->vertex_inputs |= 1u << std::stoi((*it)[1]);
    }
    out->vertex = head + vb;
    out->fragment = head + fb;
    out->uniforms = sh.uniforms;
    out->ubo_size = total;
    out->samplers = sh.samplers;
    out->uses_rt = sh.rt;
    return true;
}

#ifdef PSPVK_NO_GLSLANG
bool compile_to_spirv(Stage, const std::string&, std::vector<uint32_t>*, std::string* err) {
    if (err) *err = "this build has no GLSL compiler (PSPVK_NO_GLSLANG)";
    return false;
}
#else
bool compile_to_spirv(Stage stage, const std::string& glsl, std::vector<uint32_t>* spirv, std::string* err) {
    static std::once_flag once;
    std::call_once(once, [] { glslang::InitializeProcess(); });
    const EShLanguage lang = stage == Stage::Vertex ? EShLangVertex : stage == Stage::Fragment ? EShLangFragment : EShLangCompute;
    const bool v12 = glsl.find("GL_EXT_ray_query") != std::string::npos;
    glslang::TShader shader(lang);
    const char* s = glsl.c_str();
    shader.setStrings(&s, 1);
    shader.setEnvInput(glslang::EShSourceGlsl, lang, glslang::EShClientVulkan, 100);
    shader.setEnvClient(glslang::EShClientVulkan, v12 ? glslang::EShTargetVulkan_1_2 : glslang::EShTargetVulkan_1_1);
    shader.setEnvTarget(glslang::EShTargetSpv, v12 ? glslang::EShTargetSpv_1_4 : glslang::EShTargetSpv_1_3);
    const EShMessages msgs = (EShMessages)(EShMsgSpvRules | EShMsgVulkanRules);
    if (!shader.parse(GetDefaultResources(), 450, false, msgs)) {
        if (err) *err = std::string(shader.getInfoLog()) + shader.getInfoDebugLog();
        return false;
    }
    glslang::TProgram prog;
    prog.addShader(&shader);
    if (!prog.link(msgs)) { if (err) *err = std::string(prog.getInfoLog()) + prog.getInfoDebugLog(); return false; }
    spv::SpvBuildLogger logger;
    glslang::SpvOptions opts;
    opts.disableOptimizer = true;   // the driver optimises; avoids needing SPIRV-Tools-opt at runtime
    glslang::GlslangToSpv(*prog.getIntermediate(lang), *spirv, &logger, &opts);
    return !spirv->empty();
}
#endif

static std::string cache_dir() {
    if (const char* d = std::getenv("PSPRECOMP_VK_CACHE_DIR")) if (*d) return d;
    const char* x = std::getenv("XDG_CACHE_HOME");
    const char* h = std::getenv("HOME");
    if (x && *x) return std::string(x) + "/dissidia-vk";
    if (h && *h) return std::string(h) + "/.cache/dissidia-vk";
#ifdef _WIN32
    if (const char* l = std::getenv("LOCALAPPDATA")) if (*l) return std::string(l) + "/dissidia-vk";
#endif
    return "";
}

uint64_t cache_hash(Stage stage, const std::string& glsl) {
    uint64_t h = 0xcbf29ce484222325ull ^ 0x5053ull;   // salt: bump when the converter's output semantics change
    for (unsigned char c : glsl) { h ^= c; h *= 0x100000001b3ull; }
    h ^= stage == Stage::Vertex ? 1 : stage == Stage::Fragment ? 2 : 3; h *= 0x100000001b3ull;
    return h;
}

static void cache_name_h(Stage stage, uint64_t h, char* name, size_t n, const char** ext_out = nullptr) {
    const char* ext = stage == Stage::Vertex ? "vert" : stage == Stage::Fragment ? "frag" : "comp";
    std::snprintf(name, n, "/%016llx.%s", (unsigned long long)h, ext);   // without ".spv"
    if (ext_out) *ext_out = ext;
}
static void cache_name(Stage stage, const std::string& glsl, char* name, size_t n, const char** ext_out = nullptr) {
    cache_name_h(stage, cache_hash(stage, glsl), name, n, ext_out);
}

std::string cache_directory() { return cache_dir(); }

// A .spv is whole SPIR-V: the magic word and a multiple of four bytes (a write cut off by a kill or a full disk is compiled again).
static bool read_spirv(const std::string& path, std::vector<uint32_t>* spirv) {
    FILE* f = std::fopen(path.c_str(), "rb");
    if (!f) return false;
    std::fseek(f, 0, SEEK_END);
    const long n = std::ftell(f);
    std::fseek(f, 0, SEEK_SET);
    bool ok = false;
    if (n >= 20 && n % 4 == 0) {
        spirv->resize(size_t(n) / 4);
        ok = std::fread(spirv->data(), 1, size_t(n), f) == size_t(n) && (*spirv)[0] == 0x07230203u;
    }
    std::fclose(f);
    return ok;
}

// Written beside the target and renamed over it, so a reader never sees part of a file.
static void write_spirv(const std::string& path, const std::vector<uint32_t>& spirv) {
    static std::atomic<unsigned> serial{0};
    const std::string tmp = path + ".tmp" + std::to_string(serial.fetch_add(1));
    FILE* f = std::fopen(tmp.c_str(), "wb");
    if (!f) return;
    bool ok = std::fwrite(spirv.data(), 4, spirv.size(), f) == spirv.size();
    ok = std::fclose(f) == 0 && ok;
    if (ok) { std::remove(path.c_str()); ok = std::rename(tmp.c_str(), path.c_str()) == 0; }
    if (!ok) std::remove(tmp.c_str());
}

bool load_cached_spirv(Stage stage, uint64_t hash, std::vector<uint32_t>* spirv) {
    const std::string dir = cache_dir();
    if (dir.empty()) return false;
    char name[64];
    cache_name_h(stage, hash, name, sizeof name);
    return read_spirv(dir + name + ".spv", spirv);
}

bool shader_recording() {
    static const bool on = [] {
        const char* e = ENV_HOT("PSPRECOMP_VK_RECORD");
        if (e && e[0]) return e[0] != '0';
        return true;   // every platform records (PSPRECOMP_VK_RECORD=0 turns it off): each device contributes to the shipped pack list
    }();
    return on;
}

// Writes <cache>/src/<name>.glsl once per source (an in-memory set avoids touching the disk again).
static void record_source(const std::string& dir, const char* name, const std::string& glsl) {
    static std::mutex mu;
    static std::set<std::string> seen;
    std::lock_guard<std::mutex> lk(mu);
    if (!seen.insert(name).second) return;
    PSP_MKDIR(dir.c_str());
    PSP_MKDIR((dir + "/src").c_str());
    const std::string path = dir + "/src" + name + ".glsl";
    if (FILE* t = std::fopen(path.c_str(), "rb")) { std::fclose(t); return; }
    if (FILE* f = std::fopen(path.c_str(), "wb")) { std::fwrite(glsl.data(), 1, glsl.size(), f); std::fclose(f); }
}

bool cache_has(Stage stage, const std::string& glsl) {
    const std::string dir = cache_dir();
    if (dir.empty()) return false;
    char name[64];
    cache_name(stage, glsl, name, sizeof name);
    std::vector<uint32_t> spv;
    return read_spirv(dir + name + ".spv", &spv);
}

void cache_mark_failed(Stage stage, const std::string& glsl) {
#ifndef PSPVK_NO_GLSLANG   // a build without a compiler fails everything: that says nothing about the source
    const std::string dir = cache_dir();
    if (dir.empty()) return;
    char name[64];
    cache_name(stage, glsl, name, sizeof name);
    PSP_MKDIR(dir.c_str());
    if (FILE* f = std::fopen((dir + name + ".fail").c_str(), "wb")) std::fclose(f);
#else
    (void)stage; (void)glsl;
#endif
}

bool cache_known_failed(Stage stage, const std::string& glsl) {
    const std::string dir = cache_dir();
    if (dir.empty()) return false;
    char name[64];
    cache_name(stage, glsl, name, sizeof name);
    FILE* f = std::fopen((dir + name + ".fail").c_str(), "rb");
    if (f) std::fclose(f);
    return f != nullptr;
}

bool parse_shader_pack(const std::vector<uint8_t>& d, std::vector<PackShader>* out) {
    auto rd32 = [&](size_t o) { return uint32_t(d[o]) | uint32_t(d[o + 1]) << 8 | uint32_t(d[o + 2]) << 16 | uint32_t(d[o + 3]) << 24; };
    if (d.size() < 8 || std::memcmp(d.data(), "PSHD", 4) != 0) return false;
    const uint32_t n = rd32(4);
    size_t p = 8;
    for (uint32_t i = 0; i < n; i++) {
        if (p + 5 > d.size()) return false;
        const char st = char(d[p]);
        const uint32_t len = rd32(p + 1);
        p += 5;
        if (len > d.size() - p || (st != 'v' && st != 'f' && st != 'c')) return false;
        out->push_back({st == 'v' ? Stage::Vertex : st == 'f' ? Stage::Fragment : Stage::Compute, std::string(reinterpret_cast<const char*>(&d[p]), len)});
        p += len;
    }
    return true;
}

static std::atomic<void (*)()> g_miss_hook{nullptr};
static std::atomic<bool> g_miss_quiet{false};
void set_compile_miss_hook(void (*fn)()) { g_miss_hook.store(fn); }
void compile_miss_quiet(bool quiet) { g_miss_quiet.store(quiet); }
void note_compile_miss() { if (!g_miss_quiet.load()) if (auto h = g_miss_hook.load()) h(); }

bool compile_cached(Stage stage, const std::string& glsl, std::vector<uint32_t>* spirv, std::string* err) {
    const std::string dir = cache_dir();
    char name[64] = {}, base[64] = {};
    if (!dir.empty()) {
        cache_name(stage, glsl, name, sizeof name);
        std::memcpy(base, name, sizeof base);
        std::strcat(name, ".spv");
        if (read_spirv(dir + name, spirv)) {
            if (shader_recording()) record_source(dir, base, glsl);
            return true;
        }
    }
    if (!g_miss_quiet.load()) if (auto h = g_miss_hook.load()) h();
    if (!compile_to_spirv(stage, glsl, spirv, err)) {
        if (err && !dir.empty() && err->find("PSPVK_NO_GLSLANG") != std::string::npos)
        {
            *err = "no precompiled SPIR-V for " + std::string(name + 1) + " in " + dir + " (run the game once on a desktop build with Vulkan and copy the folder)";
            // Keep the exact text so tools/vk_spirv_tool can compile it on a machine that has glslang.
            PSP_MKDIR((dir + "/miss").c_str());
            if (FILE* f = std::fopen((dir + "/miss" + std::string(name, std::strlen(name) - 4) + ".glsl").c_str(), "wb")) { std::fwrite(glsl.data(), 1, glsl.size(), f); std::fclose(f); }
        }
        return false;
    }
    if (!dir.empty()) {
        PSP_MKDIR(dir.c_str());
        write_spirv(dir + name, *spirv);
        if (shader_recording()) record_source(dir, base, glsl);   // only sources that compile: the recordings become the shipped pack
    }
    return true;
}

}  // namespace pspvk
