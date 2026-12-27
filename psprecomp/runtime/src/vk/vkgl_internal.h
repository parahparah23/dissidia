// Internal state of the GL-on-Vulkan layer. Everything runs on the render (GL) thread like GL did, except the presenter thread (vkgl_present.cpp).
#pragma once
#include "psp_par_copy.h"
#include "psp_vk_context.h"
#include "psp_vk_glsl.h"
#include "../../third_party/vk_mem_alloc.h"
#include "psp_gl.h"
#include "vkgl_present_queue.h"
#include <SDL.h>
#include <cstdint>
#include <atomic>
#include <memory>
#include <thread>
#include <unordered_map>
#include <vector>

namespace vkgl {

constexpr int kFrames = 2;           // frames in flight
constexpr int kMaxUnits = 8;
constexpr int kMaxAttribs = 6;   // the runtime's vertex shaders use locations 0..5
constexpr int kMaxSamplerBindings = 5;
constexpr uint32_t kUboRange = 4096; // descriptor range of the dynamic UBO (>= any program's block)

// Where an image stands on the command stream. Shared by every copy of an Img value (a deferred destruction holds one).
struct ImgCell {
    VkImageLayout layout = VK_IMAGE_LAYOUT_UNDEFINED;   // after everything recorded, and every take played, so far
    uint64_t used_serial = 0;                           // submission serial of the last command stream use
    uint64_t take = 0;                                  // newest take that uses the image (vkgl_core.cpp "Takes"; 0 = none) ...
    uint32_t take_ent = 0;                              // ... and its entry in that take's image table
    uint64_t view = 0;                                  // the last take whose play drew into it
};

struct Img {
    VkImage image = VK_NULL_HANDLE;
    VmaAllocation alloc = nullptr;
    VkDeviceMemory own = VK_NULL_HANDLE;     // memory of its own instead of `alloc` (images shared with another program)
    VkImageView view = VK_NULL_HANDLE;
    VkImageView att_view = VK_NULL_HANDLE;   // single-level view for framebuffer attachments (== view when levels == 1)
    VkFormat fmt = VK_FORMAT_UNDEFINED;
    int w = 0, h = 0, levels = 1, valid_levels = 0;
    VkImageAspectFlags aspect = VK_IMAGE_ASPECT_COLOR_BIT;
    bool shared_mem = false;         // its memory can be given to another image (dynamic resolution)
    ImgCell* cell = nullptr;         // made with the image, freed with it
    uint64_t gen = 0;                // unique per created image (framebuffers compare it; handles can be reused)
    bool valid() const { return image != VK_NULL_HANDLE; }
};

struct SamplerParams {
    GLenum min = GL_NEAREST_MIPMAP_LINEAR, mag = GL_LINEAR, wrap_s = GL_REPEAT, wrap_t = GL_REPEAT;
    float lod_bias = 0.f;
    int base_level = 0, max_level = 1000;
};

struct Tex { Img img; SamplerParams sp; GLenum ifmt = 0; void* site = nullptr; bool eyes = false; };   // eyes: a headset's picture, both eyes side by side; site: the caller that made it (PSPRECOMP_VK_TEXSITES)

// The textures by name. A name is never used again (one that is still noted somewhere must not lead to another texture), and tag fights use up thousands a
// minute. So the names are in pieces of 1024, and a piece whose textures are all gone is freed.
struct TexTable {
    struct Piece { std::unique_ptr<Tex> t[1024]; int alive = 0; };
    std::vector<std::unique_ptr<Piece>> pieces;
    GLuint next = 1;
    GLuint add() {
        if (next / 1024 == pieces.size()) pieces.emplace_back(new Piece());
        Piece& p = *pieces[next / 1024];
        p.t[next % 1024].reset(new Tex()); p.alive++;
        return next++;
    }
    Tex* get(GLuint id) const { const Piece* p = id && id < next ? pieces[id / 1024].get() : nullptr; return p ? p->t[id % 1024].get() : nullptr; }
    void remove(GLuint id) {   // (the texture exists)
        std::unique_ptr<Piece>& p = pieces[id / 1024];
        p->t[id % 1024].reset();
        if (!--p->alive && id / 1024 != next / 1024) p.reset();
    }
    template <class F> void each(F f) { for (auto& p : pieces) if (p) for (auto& t : p->t) if (t) f(*t); }
};

struct Rbo { Img img; GLenum ifmt = 0; };
struct Sampler { SamplerParams sp; };

struct Buffer {
    VkBuffer buf = VK_NULL_HANDLE;
    VmaAllocation alloc = nullptr;
    void* map = nullptr;
    size_t size = 0;
    // Draws recorded but possibly not executed yet read [read_lo, read_hi) of this store (submission serial
    // read_serial). A write that overlaps them gets a fresh copy of the store first, so earlier draws keep seeing the
    // old bytes (GL semantics).
    uint64_t read_serial = 0;
    size_t read_lo = 0, read_hi = 0;
    uint64_t mirror_epoch = 0;   // == g_mirror_epoch: noted draws (mirror_to) still have to read [note_lo, note_hi). A range of its own:
    size_t note_lo = 0, note_hi = 0;   // merged with the one above it would grow over the whole ring in a frame and force copies
    uint64_t take = 0;                  // newest take that reads the store: it may do so again until the take is retired
};

struct Fbo {
    GLuint color_tex = 0, color_rb = 0, depth_rb = 0, depth_tex = 0;
    GLuint color_tex1 = 0;              // second colour attachment (GL_COLOR_ATTACHMENT1: the screen-space effects pass writes two targets)
    int ndraw = 1;                      // draw buffers enabled (glDrawBuffers): 1 or 2
    VkFramebuffer fb = VK_NULL_HANDLE;
    VkRenderPass rp = VK_NULL_HANDLE;
    uint64_t built_color = 0, built_color1 = 0, built_depth = 0;
    // The same target without its depth attachment (passes that never test depth: no depth load/store traffic on tiled GPUs).
    VkFramebuffer fb_nd = VK_NULL_HANDLE;
    VkRenderPass rp_nd = VK_NULL_HANDLE;
    uint64_t bnd_color = 0, bnd_color1 = 0;   // Img::gen of the attachments the VkFramebuffer was built from
    uint64_t built_rate = 0, bnd_rate = 0;    // Img::gen of the shading rate image in them (headset foveation; 0 = none)
    int w = 0, h = 0;
};

struct Shader { GLenum type = 0; std::string src; bool ok = false; std::string log; };

struct Program {
    std::vector<GLuint> shaders;
    bool linked = false;
    std::string log;
    pspvk::ConvertedProgram conv;
    VkShaderModule vs = VK_NULL_HANDLE, fs = VK_NULL_HANDLE;
    VkShaderModule fs_shared = VK_NULL_HANDLE;   // fs without its own depth write, for pixels that share a colour (create_pipeline); null: fs has none
    uint64_t vs_h = 0, fs_h = 0;        // pspvk::cache_hash of the two stages (the pipeline warm-up list names programs by these)
    uint64_t uid = 0;                   // unique per link: shader module handles can be reused after a delete, this cannot
    std::vector<uint8_t> shadow;        // uniform block contents
    bool dirty = true;
    uint32_t last_offset = 0;           // dynamic offset of the last upload of `shadow` ...
    VkDescriptorSet last_set0 = VK_NULL_HANDLE;   // ... in the uniform memory this set points at
    uint64_t upload_epoch = ~0ull;      // recording (Frame::stream) of that upload: every recording has its own uniform memory
    // Takes: the matrices a take blends between two game frames. boff: their place in the uniform block (-1 = the program has none), in
    // the order world, view, proj, uvxf, bones. prev: the values of the frame before, for the next draws (take_prev).
    int boff[5] = {-1, -1, -1, -1, -1};
    bool prev_on = false;
    int prev_bones = 0;
    int late = 0, late_proj = 0;        // take_late
    int eoff[4] = {-1, -1, -1, -1};     // u_eye, u_eye1, u_eyepos0, u_eyepos1 in the uniform block
    int eye_slot = -1, eye_which = 0;   // take_eyes
    std::vector<float> prev;
    struct PrevUniform { int loc; uint32_t off; std::vector<float> v; int turn = 0, proj = -1; int eye_op = 0; uint32_t eye_at = 0; std::vector<float> now; };   // eye_*: take_eye_uniform
    std::vector<PrevUniform> prev_u;    // take_prev_uniform
    int unit[kMaxSamplerBindings] = {};
    int psize_idx = -1;                 // index of u_psize in conv.uniforms, if any
};

struct Attrib {
    bool enabled = false;
    int size = 4;
    GLenum type = GL_FLOAT;
    bool normalized = false;
    GLsizei stride = 0;
    size_t offset = 0;
    GLuint buffer = 0;
};
struct Vao { Attrib a[kMaxAttribs]; GLuint element = 0; };

struct BlendState {
    GLenum src_rgb = GL_ONE, dst_rgb = GL_ZERO, src_a = GL_ONE, dst_a = GL_ZERO, eq_rgb = GL_FUNC_ADD, eq_a = GL_FUNC_ADD;
};

// Everything the pipeline depends on. Plain bytes so it can be hashed; zero-initialise before filling.
struct PipeKey {
    uint64_t prog = 0;
    uint64_t rp = 0;
    uint32_t topology = 0;
    uint8_t flags = 0;            // 1 depth test, 2 depth write, 4 stencil, 8 blend, 16 cull, 32 pass has depth, 64 every pixel its own colour in a pass with a shading rate image
    uint8_t cmask = 15;
    uint8_t depth_func = 0, stencil_func = 0, sfail = 0, zfail = 0, zpass = 0, cull = 0;
    uint8_t bsrc_rgb = 0, bdst_rgb = 0, bsrc_a = 0, bdst_a = 0, beq_rgb = 0, beq_a = 0;
    uint8_t nbind = 0, nattr = 0, ncolor = 1, pad_[7] = {};   // (no unnamed bytes: keys are compared and hashed whole)
    uint32_t strides[kMaxAttribs] = {};
    uint32_t attr[kMaxAttribs][4] = {};   // location, binding, format, offset
    uint32_t end_ = 0;
    bool operator==(const PipeKey& o) const;
};
struct PipeKeyHash { size_t operator()(const PipeKey& k) const; };

struct GLState {
    // enables
    bool blend = false, depth_test = false, cull = false, stencil = false, scissor = false, discard = false;
    BlendState bl;
    int sc_rect[4] = {0, 0, 0, 0};   // glScissor rectangle (GL origin)
    float blend_color[4] = {0, 0, 0, 0};
    uint8_t color_mask = 15;
    GLenum depth_func = GL_LESS;
    bool depth_mask = true;
    GLenum stencil_func = GL_ALWAYS;
    int stencil_ref = 0;
    uint32_t stencil_cmask = 0xFFFFFFFFu, stencil_wmask = 0xFFFFFFFFu;
    GLenum sfail = GL_KEEP, zfail = GL_KEEP, zpass = GL_KEEP;
    GLenum cull_mode = GL_BACK;
    int vp[4] = {0, 0, 0, 0};
    double depth_range[2] = {0.0, 1.0};
    float clear_color[4] = {0, 0, 0, 0};
    double clear_depth = 1.0;
    int clear_stencil = 0;
    float point_size = 1.0f;
    bool point_size_set = false;   // glPointSize was called (desktop); on Android the runtime writes u_psize itself
    // bindings
    GLuint program = 0, vao = 0, array_buffer = 0, copy_write_buffer = 0, draw_fbo = 0, read_fbo = 0, renderbuffer = 0;
    int active_unit = 0;
    GLuint unit_tex[kMaxUnits] = {};
    GLuint unit_sampler[kMaxUnits] = {};
    int unpack_row = 0, unpack_align = 4;
};

// ---- core (vkgl_core.cpp) used by the GL entry points (vkgl_api.cpp) ----
struct Frame;
struct Globals;
extern Globals* G;

struct FmtInfo { VkFormat vk; int bpp; bool depth; };
bool fmt_for_internal(GLenum ifmt, FmtInfo* out);

// object tables (names are indices; 0 is "none")
bool core_init(SDL_Window* w, int vsync, std::string* err);
void core_shutdown();
size_t core_warm_pipelines(void (*progress)(int, int));   // vkgl_core.cpp: build the pipelines of earlier runs (see "Pipeline cache + warm-up" there)
bool rt_set_scene(const float* xyz, uint32_t tri_count, const uint32_t* tri_cols, const float* fx_xyz, uint32_t fx_tri_count, const uint32_t* fx_cols,
                 const float* st_xyz, uint32_t st_count, const uint32_t* st_cols, uint64_t st_version, const float* xyz_was, const float* fx_was, const PspTriPart* parts, size_t nparts);   // PSPRECOMP_VK_RT ray-query scene (psp_rt.h)
bool rt_available();
bool core_integrated();   // graphics built into the processor
int rt_default_level();   // rt_available() only
void core_set_hdr(bool on);
bool core_hdr_supported();
bool core_hdr_wanted();
int core_hdr_peak();
int core_hdr_white();
std::string core_hdr_display_id();
bool core_device_info(DeviceInfo* out);
void core_set_profile(bool on);
void core_keep_images(bool on);
double core_take_gpu_ms();
double core_gpu_total_ms();
void core_take_keep(bool on);
bool core_take_perf(PerfSample* out);
int core_hdr_encoding();
const char* core_hdr_reason();
const char* rt_unavailable_reason();
void core_swap();
bool core_swap_ready();
void core_set_vsync(int v);
void core_present_timed(bool on);
void core_present_due(double due_ms, double wait_until, bool real);
void core_present_counts(uint64_t* shown, uint64_t* late, uint64_t* replaced, uint64_t* real_lost);
void core_present_drop();
void core_present_drop_generated();
bool core_present_queued();
bool core_present_drained();
bool core_present_failed();
bool core_minimized();
void core_present_wait_drained(int timeout_ms);
void core_present_keep(bool on);
void blit_to_swapchain(VkCommandBuffer cb, VkImage src, int sw, int sh, VkImage dst, VkExtent2D e);   // src in TRANSFER_SRC, leaves dst ready to present

// The presenter thread (vkgl_present.cpp).
class Presenter {
public:
    ~Presenter();                      // ends the thread
    bool start(pspvk::Context& ctx);
    PresentQueue queue;
    std::atomic<bool> stale{false};    // the swapchain needs a rebuild (render thread)
private:
    void run();
    bool show(const PresentItem& it, bool* shown);
    pspvk::Context* ctx_ = nullptr;
    std::thread thread_;
    VkCommandPool pool_ = VK_NULL_HANDLE;
    VkCommandBuffer cb_[PresentQueue::kSlots] = {};
    VkFence fence_[PresentQueue::kSlots] = {};
    VkSemaphore acquire_[PresentQueue::kSlots] = {};
    std::vector<VkSemaphore> present_;   // one per swapchain image
};
void core_drawable(int* w, int* h);
void core_drawable_query(SDL_Window* window, int* w, int* h);   // current window size; resizes the default framebuffer

void obj_tex_site(GLuint id, void* site);
GLuint obj_gen_tex();   GLuint obj_gen_buf();   GLuint obj_gen_fbo();  GLuint obj_gen_rbo();
GLuint obj_gen_vao();   GLuint obj_gen_sampler(); GLuint obj_gen_shader(GLenum type); GLuint obj_gen_program();
Tex* get_tex(GLuint); Buffer* get_buf(GLuint); Fbo* get_fbo(GLuint); Rbo* get_rbo(GLuint); Vao* get_vao(GLuint);
Sampler* get_sampler(GLuint); Shader* get_shader(GLuint); Program* get_prog(GLuint);
void del_tex(GLuint); void del_buf(GLuint); void del_fbo(GLuint); void del_rbo(GLuint); void del_vao(GLuint);
void del_sampler(GLuint); void del_shader(GLuint); void del_prog(GLuint);
GLState& st();

void buf_data(GLuint id, size_t size, const void* data);
void buf_subdata(GLuint id, size_t off, size_t size, const void* data);
void* buf_map(GLuint id, size_t off, size_t len);
void tex_image(GLuint id, int level, GLenum ifmt, int w, int h, GLenum fmt, GLenum type, const void* data);
void tex_subimage(GLuint id, int level, int x, int y, int w, int h, GLenum fmt, GLenum type, const void* data);
void tex_genmips(GLuint id);
// ASTC LDR blocks (glCompressedTexImage2D with GL_COMPRESSED_RGBA_ASTC_*_KHR; texture packs, issue #145).
VkFormat astc_vk_format(GLenum ifmt);            // VK_FORMAT_ASTC_*_UNORM_BLOCK, or VK_FORMAT_UNDEFINED
bool astc_supported(GLenum ifmt);                // the device samples it (feature on, format usable)
void tex_compressed_image(GLuint id, int level, GLenum ifmt, int w, int h, size_t size, const void* data);
void rbo_storage(GLuint id, GLenum ifmt, int w, int h);
bool link_program(Program& p);
void draw_arrays(GLenum mode, GLint first, GLsizei count);
void draw_elements(GLenum mode, GLsizei count, GLenum type, size_t offset, size_t lo = 0, size_t hi = 0);   // with the vertex array's element buffer; lo..hi: the vertices it uses (hi 0 = not known)
void draw_multi(GLenum mode, const GLint* first, const GLsizei* count, GLsizei n);   // state prepared once, n draws
void clear(GLbitfield mask);
void mirror_begin(int slot, GLuint fbo, GLenum src, GLenum dst, GLenum asrc, GLenum adst, bool clear, int times, bool depth, bool solid = false, GLuint white = 0);   // see vkgl.h
void mirror_end();
uint64_t mirror_run_count();
void mirror_run();
void mirror_forget(GLuint fbo);
void blit(int sx0, int sy0, int sx1, int sy1, int dx0, int dy0, int dx1, int dy1, GLbitfield mask, GLenum filter);
bool read_pixels(int x, int y, int w, int h, GLenum fmt, GLenum type, void* out);
void finish();
void flush();
bool fbo_complete(GLuint id);
void set_draw_buffers(GLsizei n);
// for vkgl_share.cpp
pspvk::Context& core_context();
uint64_t core_new_gen();
/// Layout change and / or queue family ownership transfer, recorded in order (ends the render pass). Always emitted.
void core_image_barrier(Img& im, VkImageLayout layout, uint32_t src_family, uint32_t dst_family);

}  // namespace vkgl
