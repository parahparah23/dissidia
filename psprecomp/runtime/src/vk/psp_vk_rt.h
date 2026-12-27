// Ray-queried shadows, prototype (docs/VULKAN_PORT.md "Ray tracing hook").
// A world-space triangle soup becomes one bottom-level + one top-level acceleration structure; a compute shader casts a
// ray per query point toward the light (VK_KHR_ray_query). Needs a device that exposes ray query
// (Context::has_ray_query()); everything else keeps the raster path.
#pragma once
#include "psp_par_copy.h"
#include "psp_vk_context.h"
#include <string>

namespace pspvk {

class RtShadow {
public:
    ~RtShadow() { destroy(); }
    bool init(Context& ctx, std::string* err);
    void destroy();

    /// Replace the scene. xyz: 3 floats per vertex, 3 vertices per triangle (no index buffer). Blocks until built.
    bool build_scene(const float* xyz, uint32_t tri_count, std::string* err);

    /// For each query point: shadowed_out[i] = 1 when a ray from the point along `dir` (toward the light, unit length)
    /// hits scene geometry between `bias` and `max_dist`, else 0. Blocks until the GPU is done.
    bool trace_points(const float* pts_xyz, uint32_t n, const float dir[3], float max_dist, float bias,
                      uint8_t* shadowed_out, std::string* err);

    double last_build_ms() const { return build_ms_; }
    double last_trace_ms() const { return trace_ms_; }

private:
    struct Buf { VkBuffer buf = VK_NULL_HANDLE; VkDeviceMemory mem = VK_NULL_HANDLE; VkDeviceAddress addr = 0; void* map = nullptr; VkDeviceSize size = 0; };
    bool make_buffer(Buf* b, VkDeviceSize size, VkBufferUsageFlags usage, bool host, std::string* err);
    void free_buffer(Buf* b);
    void free_scene();

    Context* ctx_ = nullptr;
    VkDescriptorSetLayout dsl_ = VK_NULL_HANDLE;
    VkPipelineLayout pl_ = VK_NULL_HANDLE;
    VkPipeline pipe_ = VK_NULL_HANDLE;
    VkDescriptorPool pool_ = VK_NULL_HANDLE;
    VkDescriptorSet set_ = VK_NULL_HANDLE;
    VkAccelerationStructureKHR blas_ = VK_NULL_HANDLE, tlas_ = VK_NULL_HANDLE;
    Buf verts_, blas_buf_, tlas_buf_, inst_buf_, scratch_;
    Buf pts_, out_;
    uint32_t tris_ = 0;
    double build_ms_ = 0, trace_ms_ = 0;
};

/// Per-frame scene acceleration structure: same build as build_scene, but recorded into the caller's command buffer (no
/// wait) and rebuilt in place every frame (one instance per frame in flight, finished before the layer records into it
/// again). Grows, with a device wait, when the scene outgrows it.
class RtAccel {
public:
    ~RtAccel() { destroy(); }
    bool init(Context& ctx);
    void destroy();
    /// Make the driver build its own programs for acceleration structure builds (Turnip: 0.4 s at the first size question, 90 ms more at the
    /// first builds): records one build of every kind that is never submitted. Any thread.
    static void warm_driver(Context& ctx);
    /// Buffers for this many triangles, vertices, effects triangles and static triangles, made before the first build.
    void reserve(const uint32_t caps[4]);
    /// The largest scene so far, in the same order.
    const uint32_t* need() const { return need_; }
    /// Whether a scene fits what is allocated. A bigger one frees the structures first: never while a command buffer being recorded reads them.
    bool fits(uint32_t tris, uint32_t verts, uint32_t fx_tris, uint32_t static_tris) const { return cap_ && tris <= cap_ && verts <= capv_ && fx_tris <= cap2_ && static_tris <= cap3_; }
    /// Record vertex upload, BLAS and TLAS builds and the barrier to shader reads into cb (outside a render pass).
    /// `tri_cols` (optional): one RGBA8 per triangle, read as rt_tri_col[]; grey when null. `st_*`: static stage
    /// geometry, rebuilt only when `st_version` changes; its colours come first and instance custom index = colour
    /// offset. `parts`: indexed triangles, before xyz's (psp_rt.h).
    bool record_build(VkCommandBuffer cb, const float* xyz, uint32_t tri_count, const uint32_t* tri_cols, const float* fx_xyz, uint32_t fx_tri_count, const uint32_t* fx_cols,
                      const float* st_xyz, uint32_t st_count, const uint32_t* st_cols, uint64_t st_version, const PspTriPart* parts, size_t nparts, std::string* err)
        { return upload(xyz, tri_count, tri_cols, fx_xyz, fx_tri_count, fx_cols, st_xyz, st_count, st_cols, st_version, parts, nparts, err) && (record(cb), true); }
    /// Its two halves, for a scene that is built more than once (vkgl takes): the data (grows if needed; the GPU must be done with this
    /// structure), and the builds from what verts_buffer() / fx_verts_buffer() hold when the GPU gets there.
    bool upload(const float* xyz, uint32_t tri_count, const uint32_t* tri_cols, const float* fx_xyz, uint32_t fx_tri_count, const uint32_t* fx_cols,
                const float* st_xyz, uint32_t st_count, const uint32_t* st_cols, uint64_t st_version, const PspTriPart* parts, size_t nparts, std::string* err);
    void record(VkCommandBuffer cb);
    VkBuffer verts_buffer() const { return verts_.buf; }      // 3 floats per vertex, storage buffers too
    VkBuffer fx_verts_buffer() const { return verts2_.buf; }
    bool ready() const { return ctx_ != nullptr; }
    /// The effects layer (second instance, mask 2: blended, depth-tested draws): its per-triangle RGBA8 (alpha = coverage).
    VkBuffer fx_cols_buffer() const { return cols2_.buf; }
    VkDeviceSize fx_cols_size() const { return cols2_.size; }
    VkBuffer cols_buffer() const { return cols_.buf; }
    VkDeviceSize cols_size() const { return cols_.size; }
    VkAccelerationStructureKHR tlas() const { return tlas_; }
    uint32_t generation() const { return gen_; }   // +1 per (re)allocation: handles can be reused by the driver, so compare this, not the handles
    uint32_t tris() const { return tris_; }
private:
    struct Buf { VkBuffer buf = VK_NULL_HANDLE; VkDeviceMemory mem = VK_NULL_HANDLE; VkDeviceAddress addr = 0; void* map = nullptr; VkDeviceSize size = 0; };
    bool make_buffer(Buf* b, VkDeviceSize size, VkBufferUsageFlags usage, bool host, std::string* err, bool on_card = false);
    void free_buffer(Buf* b);
    bool allocate(uint32_t cap, uint32_t capv, uint32_t cap2, uint32_t cap3, std::string* err);
    void free_all();
    uint32_t need_[4] = {};
    Context* ctx_ = nullptr;
    VkAccelerationStructureKHR blas_ = VK_NULL_HANDLE, blas2_ = VK_NULL_HANDLE, blas3_ = VK_NULL_HANDLE, tlas_ = VK_NULL_HANDLE;
    Buf verts_, index_, blas_buf_, tlas_buf_, inst_buf_, scratch_, cols_, verts2_, blas2_buf_, cols2_, verts3_, blas3_buf_;
    VkDeviceSize scratch_align_ = 128;
    uint32_t cap_ = 0, capv_ = 0, cap2_ = 0, cap3_ = 0, tris_ = 0, fx_tris_ = 0, gen_ = 0, st_tris_ = 0;
    uint32_t up_nv_ = 0; uint64_t up_sig_ = 0;            // of the uploaded dynamic part: its vertices, what its triangles are
    bool st_pending_ = false; uint64_t st_ver_ = ~0ull;   // uploaded, not built yet
    uint64_t st_built_ = ~0ull;   // the static version the static structure holds (~0: none)
    uint32_t built_n_[2] = {0, 0}, since_build_[2] = {0, 0};   // dynamic / effects: triangles at the last full build, updates since (refits)
    struct PartIx { uint64_t sig; uint32_t nv, nt; };
    std::vector<PartIx> ix_has_;   // the parts whose triangles index_ holds, in order
    uint64_t built_sig_ = 0;   // the dynamic part's triangles at the last full build (a refit may only move vertices)
};

}  // namespace pspvk
