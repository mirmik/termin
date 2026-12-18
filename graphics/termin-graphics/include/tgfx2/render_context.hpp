// render_context.hpp - Mid-level rendering abstraction over tgfx2.
// Bridges the state-machine pattern (set_depth_test, bind_texture, draw)
// to the pipeline + command buffer model.
//
// Usage:
//   RenderContext2 ctx(device, pipeline_cache);
//   ctx.begin_frame();
//   ctx.begin_pass(color_tex, depth_tex);
//   ctx.set_depth_test(false);
//   ctx.set_blend(false);
//   ctx.bind_shader(vs, fs);
//   ctx.bind_texture("u_texture", tex);
//   ctx.set_viewport(0, 0, w, h);
//   ctx.draw_fullscreen_quad();
//   ctx.end_pass();
//   ctx.end_frame();
#pragma once

#include <array>
#include <cstdint>
#include <memory>
#include <span>
#include <string_view>
#include <vector>
#include <unordered_map>
#include "tgfx2/frame_data_cache.hpp"

#include "tgfx2/backend_binding_plan.hpp"
#include "tgfx2/descriptors.hpp"
#include "tgfx2/enums.hpp"
#include "tgfx2/handles.hpp"
#include "tgfx2/i_command_list.hpp"
#include "tgfx2/render_state.hpp"
#include "tgfx2/tgfx2_api.h"
#include "tgfx2/vertex_layout.hpp"
#include <termin/geom/bounds2.hpp>

// Forward declaration for C-level shader type (global namespace, extern "C").
struct tc_shader;
struct tc_shader_resource_binding;

namespace termin {
    enum class ShaderArtifactLoadStatus;
}

namespace tgfx {

    class GraphicsHost;

    class IRenderDevice;
    class ICommandList;
    class PipelineCache;

    class TGFX2_TYPE_API RenderContext2 {
    public:
        struct IndexedInstancedDraw {
            BufferHandle vertex_buffer;
            uint64_t vertex_offset = 0;
            BufferHandle index_buffer;
            uint64_t index_offset = 0;
            BufferHandle instance_buffer;
            uint64_t instance_offset = 0;
            uint32_t index_count = 0;
            uint32_t instance_count = 0;
            IndexType index_type = IndexType::Uint32;
        };

    private:
        static constexpr uint32_t kTrackedVertexBufferMax = 2;

        bool begin_pass_impl(const RenderPassDesc& pass,
                             uint32_t view_count,
                             bool multiview,
                             MultiviewColorFinalState color_final_state);

        IRenderDevice& device_;
        PipelineCache& cache_;
        GraphicsHost* graphics_host_ = nullptr;
        std::unique_ptr<ICommandList> cmd_;
        std::unique_ptr<IGpuPassCapture> gpu_pass_capture_;

        // --- Pending state ---
        RasterState raster_;
        DepthStencilState depth_stencil_;
        BlendState blend_;
        ColorMask color_mask_;

        ShaderHandle bound_vs_, bound_fs_, bound_gs_;
        std::vector<VertexLayoutDesc> vertex_layouts_;
        // Hash of `vertex_layouts_`, recomputed only when set_vertex_layout* is
        // called. Fed into PipelineCacheLookupKey so flush_pipeline's lookup skips
        // re-hashing vertex attributes on every draw.
        size_t vertex_layouts_hash_ = 0;
        PrimitiveTopology topology_ = PrimitiveTopology::TriangleList;
        StripIndexFormat strip_index_format_ = StripIndexFormat::Undefined;

        // Synced from begin_pass() with the actual attachment formats.
        // `Undefined` means "no attachment of this kind in the current
        // pass" — the pipeline cache builds a VkRenderPass with matching
        // attachment count, so vkCmdDraw's compatibility check passes.
        std::array<PixelFormat, TGFX2_MAX_COLOR_ATTACHMENTS> color_formats_{};
        uint32_t color_format_count_ = 0;
        PixelFormat depth_format_ = PixelFormat::Undefined;
        uint32_t sample_count_ = 1;
        uint32_t view_count_ = 1;
        uint32_t color_resolve_mask_ = 0;

        bool in_pass_ = false;
        bool pipeline_dirty_ = true;

        int viewport_x_ = 0;
        int viewport_y_ = 0;
        int viewport_w_ = 1;
        int viewport_h_ = 1;

        enum class ResourceScope : uint8_t {
            Unknown = 0,
            Frame,
            Pass,
            Material,
            Draw,
            Transient,
            Count,
        };

        struct ResourceBindingBucket {
            std::vector<BoundResourceBinding> planned;
        };

        // Pending resource bindings grouped by update scope. Resolved paths are
        // emitted as BoundResourceSetDesc so command lists can apply native placement.
        std::array<ResourceBindingBucket, static_cast<size_t>(ResourceScope::Count)> pending_binding_buckets_;
        std::array<bool, static_cast<size_t>(ResourceScope::Count)> dirty_binding_scopes_{};
        bool bindings_dirty_ = true;
        ResourceSetHandle current_resource_set_;

        // Shader resource layout for named/resolved resource binding. Set by
        // use_shader_resource_layout() until the next layout selection.
        std::shared_ptr<const ::tc_shader> retained_shader_layout_;
        const struct ::tc_shader* active_shader_layout_ = nullptr;
        BackendBindingPlan active_backend_binding_plan_;
        bool active_backend_binding_plan_valid_ = false;

        // Queued push-constant bytes. Re-emitted after every flush_pipeline
        // so the data lands on the freshly-bound VkPipelineLayout (Vulkan)
        // or the current ring UBO offset (OpenGL). Cleared when the caller
        // passes an empty payload.
        std::array<uint8_t, TGFX2_PUSH_CONSTANTS_MAX_BYTES> pending_push_constants_{};
        uint32_t pending_push_constants_size_ = 0;
        // True when pending_push_constants_ hasn't been emitted into the cmd
        // buffer yet since the last set_push_constants() call. Cleared after
        // flush_pipeline() pushes them. Kills the double-emit that happened
        // when set_push_constants() pushed immediately *and* flush_pipeline
        // re-pushed after a state change — visible as pushC ~1.4 per draw.
        bool push_constants_dirty_ = false;

        struct UniformUploadEntry {
            std::vector<uint8_t> bytes;
            BoundResourceValue value;
        };
        // Immutable upload slices are reusable only while this command list is
        // recording. Compare bytes after hashing; never trust a caller pointer.
        std::unordered_multimap<size_t, UniformUploadEntry> uniform_upload_cache_;
        size_t uniform_upload_cache_bytes_ = 0;
        FrameDataCache derived_data_cache_;

        // Per-frame deferred-destruction list for non-owning external
        // wrappers (register_external_texture / register_external_buffer)
        // created and used inside a single frame. Drained in end_frame().
        std::vector<TextureHandle> deferred_destroy_textures_;
        std::vector<BufferHandle> deferred_destroy_buffers_;
        std::vector<ResourceSetHandle> deferred_destroy_resource_sets_;

        // Fullscreen quad resources (created on first use)
        BufferHandle fsq_vbo_;
        BufferHandle fsq_ibo_;
        ShaderHandle fsq_vs_;
        TextureHandle empty_depth_texture_;

        // Last vbo/ibo bound on the command list — lets draw() skip the
        // redundant vkCmdBindVertexBuffers / vkCmdBindIndexBuffer when the
        // next draw reuses the same mesh (chronosquad scenes hit the same
        // VBO for hundreds of instanced draws — thousand-scale reduction in
        // bind cmd recording). Reset to {} at begin_pass so a new pass
        // always re-binds.
        std::array<BufferHandle, kTrackedVertexBufferMax> last_bound_vbos_{};
        std::array<uint64_t, kTrackedVertexBufferMax> last_bound_vbo_offsets_{};
        uint32_t last_bound_vbo_count_ = 0;
        BufferHandle last_bound_ibo_ = {};
        uint64_t last_bound_ibo_offset_ = 0;
        IndexType last_bound_index_type_ = IndexType::Uint32;
        // Last pipeline handle passed to cmd_->bind_pipeline(). Used by
        // flush_pipeline() to skip a redundant vkCmdBindPipeline when the
        // pipeline cache returned the same handle again (same state combo).
        PipelineHandle last_bound_pipeline_ = {};
        uint64_t last_bound_resource_layout_token_ = 0;
        static ResourceScope scope_from_shader_resource(uint32_t shader_scope);
        static ShaderResourceScope shader_scope_from_resource_scope(ResourceScope scope);
        void mark_binding_scope_dirty(ResourceScope scope);
        void mark_all_binding_scopes_dirty();
        void clear_dirty_binding_scopes();
        bool pending_binding_buckets_empty() const;
        void clear_pending_binding_buckets();
        bool any_dirty_binding_scope() const;
        void reset_cached_vertex_buffers();
        void release_frame_resources();
        void prepare_strip_index_format(bool indexed, IndexType index_type = IndexType::Uint32);
        void ensure_cached_vertex_buffer_slots(uint32_t count);
        static BoundResourceBinding* find_planned_binding(std::vector<BoundResourceBinding>& bindings,
                                                          const BackendBoundResourceSlot& slot,
                                                          const BoundResourceValue& value);
        void upsert_pending_planned_binding(ResourceScope scope,
                                            const BackendBoundResourceSlot& slot,
                                            const BoundResourceValue& value);
        BoundResourceSetDesc build_pending_bound_resource_set(uintptr_t resource_layout_token,
                                                              std::span<BoundResourceGroupView> group_views) const;
        const BackendBindingPlanEntry* active_backend_binding_for(const struct ::tc_shader_resource_binding* rb,
                                                                  const char* action) const;
        const struct ::tc_shader_resource_binding* active_resource_binding_by_name(std::string_view name,
                                                                                   const char* action) const;

    public:
        RenderContext2(IRenderDevice& device, PipelineCache& cache, GraphicsHost* graphics_host = nullptr);
        // Virtual so the compiler emits a vtable + typeinfo in a single
        // translation unit (render_context.cpp) and exports them from
        // libtermin_graphics2.so. Without this, each nanobind extension
        // module that includes render_context.hpp generates its own
        // hidden-visibility typeinfo, and cross-module
        // nb::class_<RenderContext2> lookups fail with
        // "Unable to convert function return value to a Python type".
        virtual ~RenderContext2();

        // Non-copyable
        RenderContext2(const RenderContext2&) = delete;
        RenderContext2& operator=(const RenderContext2&) = delete;

        // --- Frame lifecycle ---
        FrameDataCache& derived_data_cache() { return derived_data_cache_; }

        void begin_frame();
        // Begin just after begin_frame(), read once after end_frame(). Only
        // supported on backends with per-pass GPU timestamp instrumentation.
        void begin_gpu_pass_capture();
        std::vector<GpuPassTiming> read_gpu_pass_timings();
        IGpuPassCapture* gpu_pass_capture() const {
            return in_frame() ? gpu_pass_capture_.get() : nullptr;
        }
        void end_frame(); // submits command list
        // True between begin_frame() and end_frame() — i.e. command list
        // is live and draws/passes can be recorded. Used by guest renderers
        // (UIRenderer, Python frame passes) to decide whether they need to open a
        // frame themselves or the host already has one running.
        bool in_frame() const {
            return cmd_ != nullptr;
        }
        bool in_pass() const { return in_pass_; }

        // --- Render pass ---
        // Begin render pass with color attachment (and optional depth).
        // clear_color = nullptr means LoadOp::Load for the color attachment.
        // Pass `color = {}` (id=0) for a depth-only pass (e.g. shadow maps);
        // the backend will set glDrawBuffer/ReadBuffer = NONE.
        // `clear_depth_enabled` controls depth LoadOp independently of color.
        void begin_pass(TextureHandle color,
                        TextureHandle depth = {},
                        const termin::LinearColor* clear_color = nullptr,
                        float clear_depth = 1.0f,
                        bool clear_depth_enabled = true);
        // Begin a pass with an ordered attachment set. Color attachment N maps to
        // fragment output SV_TargetN. Returns false when validation rejects the
        // descriptor; no backend render pass is opened in that case.
        bool begin_pass(const RenderPassDesc& pass);
        bool begin_multiview_pass(const MultiviewRenderPassDesc& pass);
        // Begin a new logical pass inside the active physical render scope.
        // Attachment bindings and contents are preserved; pass-local resource,
        // vertex/index and pipeline caches are reset.
        void begin_logical_pass();
        void end_pass();
        // Insert an attachment read/write ordering point while preserving the
        // active render pass and tile-local contents.
        void framebuffer_local_barrier();

        // --- Mutable render state (applied at draw time) ---
        void set_depth_test(bool enabled);
        void set_depth_write(bool enabled);
        void set_depth_func(CompareOp op);
        void set_blend(bool enabled);
        void set_blend_func(BlendFactor src, BlendFactor dst);
        void set_blend_func_separate(BlendFactor src_color, BlendFactor dst_color,
                                     BlendFactor src_alpha, BlendFactor dst_alpha);
        void set_cull(CullMode mode);
        void set_polygon_mode(PolygonMode mode);
        void set_depth_bias(bool enabled, float constant = 0.0f, float slope = 0.0f, float clamp = 0.0f);
        void set_color_mask(bool r, bool g, bool b, bool a);

        // --- Shader binding ---
        void bind_shader(ShaderHandle vs, ShaderHandle fs, ShaderHandle gs = {});

        // --- Vertex layout ---
        void set_vertex_layout(const VertexBufferLayout& layout);
        void set_vertex_layouts(const std::vector<VertexBufferLayout>& layouts);
        void set_vertex_layout(const VertexLayoutDesc& layout);
        void set_vertex_layouts(const VertexLayoutDesc* layouts, uint32_t count);
        void set_topology(PrimitiveTopology topo);

        // --- Resource bindings (UBOs, textures, samplers) ---
        // Named resource binding — resolved immediately to backend placement from the
        // shader layout set via use_shader_resource_layout().
        // Falls back to a logged warning + no-op when the name is not
        // found in the active layout.
        void bind_uniform(std::string_view name, BufferHandle buffer, uint64_t offset = 0, uint64_t range = 0);
        void bind_uniform(const struct ::tc_shader_resource_binding* rb,
                          BufferHandle buffer,
                          uint64_t offset = 0,
                          uint64_t range = 0);
        void bind_storage_buffer(std::string_view name, BufferHandle buffer, uint64_t offset = 0, uint64_t range = 0);
        void bind_storage_buffer(const struct ::tc_shader_resource_binding* rb,
                                 BufferHandle buffer,
                                 uint64_t offset = 0,
                                 uint64_t range = 0);
        void bind_texture(std::string_view name, TextureHandle texture, SamplerHandle sampler = {});
        // Valid descriptor for optional depth inputs guarded by their shader's active count.
        TextureHandle empty_depth_texture();
        void
        bind_texture(const struct ::tc_shader_resource_binding* rb, TextureHandle texture, SamplerHandle sampler = {});
        void bind_texture_array_element(std::string_view name,
                                        uint32_t array_element,
                                        TextureHandle texture,
                                        SamplerHandle sampler = {});
        void bind_texture_array_element(const struct ::tc_shader_resource_binding* rb,
                                        uint32_t array_element,
                                        TextureHandle texture,
                                        SamplerHandle sampler = {});
        // Named/resolved uniform with inline data — writes
        // to the ring UBO at the resolved binding. Convenience for Python
        // passes that only need small per-draw uniform data without managing
        // a BufferHandle.
        void bind_uniform_data(std::string_view name, const void* data, uint32_t size);
        void bind_uniform_data(const struct ::tc_shader_resource_binding* rb, const void* data, uint32_t size);

        // Set the shader resource layout used for named/resolved binding
        // resolution. Call once after bind_shader() when named/resolved
        // bind_uniform / bind_texture will be used later in the pass.
        // Passing nullptr clears the layout and any pending resource bindings.
        void use_shader_resource_layout(std::shared_ptr<const ::tc_shader> shader);
        // Borrowed layouts (including stack-built test layouts) must remain
        // valid until cleared or replaced.
        void use_shader_resource_layout(const struct ::tc_shader* shader);
        const struct ::tc_shader* active_shader_resource_layout() const {
            return active_shader_layout_;
        }

        // Set per-draw push constants. Payload becomes visible to the next
        // draw call at binding slot TGFX2_PUSH_CONSTANTS_BINDING (GL) or via
        // `layout(push_constant)` on Vulkan. Max payload is
        // TGFX2_PUSH_CONSTANTS_MAX_BYTES (128 bytes, Vulkan-compat). Typical
        // use: model matrix and other per-object data that changes every
        // draw — avoids the churn of uploading/rebinding a full UBO.
        void set_push_constants(const void* data, uint32_t size);

        // Queue a handle for destruction at the end of the current frame.
        // Used by pass code that wraps externally owned GL resources as non-owning
        // tgfx2 handles (register_external_texture / register_external_buffer)
        // and needs them alive only for the draws in this frame. The
        // underlying GL object is preserved; only the tgfx2 HandlePool entry
        // is removed.
        void defer_destroy(TextureHandle handle);
        void defer_destroy(BufferHandle handle);

        // Drop all pending resource bindings — next draw starts from an empty
        // resource set.
        void clear_resource_bindings();

        // --- Viewport / Scissor ---
        void set_viewport(int x, int y, int w, int h);
        int viewport_width() const {
            return viewport_w_;
        }
        int viewport_height() const {
            return viewport_h_;
        }
        void set_scissor(int x, int y, int w, int h);
        // Restore the scissor to the current viewport in top-left coordinates.
        // A new render pass starts with a viewport covering its attachments.
        void clear_scissor();

        // --- Drawing ---
        // Fullscreen quad (built-in, for post-processing passes).
        void draw_fullscreen_quad();
        // Fullscreen quad geometry with the currently bound shader program.
        // Use when a pass has its own vertex shader for the same quad stream.
        void draw_fullscreen_quad_with_bound_shader();

        // Draw with bound vertex/index buffers.
        void draw(BufferHandle vbo, BufferHandle ibo, uint32_t index_count, IndexType idx_type = IndexType::Uint32);
        void draw(BufferHandle vbo,
                  BufferHandle ibo,
                  uint64_t index_offset,
                  uint32_t index_count,
                  int32_t vertex_offset,
                  IndexType idx_type = IndexType::Uint32);
        void draw_indexed_instanced(const IndexedInstancedDraw& draw);

        // Draw non-indexed.
        void draw_arrays(BufferHandle vbo, uint32_t vertex_count);
        void draw_arrays(BufferHandle vbo, uint64_t vertex_offset, uint32_t vertex_count);
        void draw_arrays_instanced(BufferHandle vbo, uint32_t vertex_count, uint32_t instance_count);
        void draw_arrays_instanced(BufferHandle vertex_vbo,
                                   BufferHandle instance_vbo,
                                   uint32_t vertex_count,
                                   uint32_t instance_count);
        void draw_arrays_instanced(BufferHandle vertex_vbo,
                                   uint64_t vertex_offset,
                                   BufferHandle instance_vbo,
                                   uint64_t instance_offset,
                                   uint32_t vertex_count,
                                   uint32_t instance_count);

        // Draw a caller-owned transient vertex stream with an explicit vertex
        // layout. This is for renderer-owned streams whose vertex contract is not
        // the legacy immediate [pos,color] shape, e.g. billboard text.
        void draw_transient_arrays(const void* data,
                                   uint32_t byte_size,
                                   uint32_t vertex_count,
                                   const VertexBufferLayout& layout,
                                   PrimitiveTopology topology);
        void draw_transient_arrays(const void* data,
                                   uint32_t byte_size,
                                   uint32_t vertex_count,
                                   const VertexLayoutDesc& layout,
                                   PrimitiveTopology topology);

        // --- Immediate drawing ---
        // Fast-path for transient UI/debug streams: hands vertices to the
        // device's transient vertex ring (persistent VBO with sub-upload)
        // when available, falls back to per-draw buffer creation when the
        // backend doesn't provide a ring. Vertex layout is fixed:
        // [x,y,z, r,g,b,a] — 7 floats per vertex.
        void draw_immediate_lines(const float* data, uint32_t vertex_count);
        void draw_immediate_triangles(const float* data, uint32_t vertex_count);

        // --- Blit ---
        void blit(TextureHandle src, TextureHandle dst);
        void blit_region(TextureHandle src, TextureHandle dst, termin::Bounds2i src_rect, termin::Bounds2i dst_rect);

        // --- Access ---
        IRenderDevice& device() {
            return device_;
        }
        GraphicsHost* graphics_host() const {
            return graphics_host_;
        }

        // Pipeline preparation needs the actual context-owned VS, but no buffers.
        ShaderHandle fsq_vertex_shader();
        static VertexLayoutDesc fullscreen_quad_vertex_layout_desc();
        CompareOp depth_func() const { return depth_stencil_.depth_compare; }
        const BlendState& blend_state() const { return blend_; }

    private:
        // Shared body for draw_immediate_lines / draw_immediate_triangles.
        void draw_immediate_generic(const float* data, uint32_t vertex_count, PrimitiveTopology topo);

        void ensure_fsq_resources(termin::ShaderArtifactLoadStatus* status = nullptr);
        void ensure_fsq_shader(termin::ShaderArtifactLoadStatus* status);
        // Returns false when the backend cannot create the requested pipeline.
        // Callers must not issue a draw in that case: an old bound pipeline may
        // still be active on the command list.
        bool flush_pipeline();
        void flush_resource_set();
    };

    // Lazily owns a frame when the caller supplies an idle context. A frame
    // already opened by the host is borrowed and remains open at finish().
    class TGFX2_TYPE_API RenderContextFrameScope {
    public:
        RenderContextFrameScope() = default;
        ~RenderContextFrameScope() noexcept;
        RenderContextFrameScope(const RenderContextFrameScope&) = delete;
        RenderContextFrameScope& operator=(const RenderContextFrameScope&) = delete;

        void begin(RenderContext2& context);
        void finish();

    private:
        RenderContext2* owned_context_ = nullptr;
    };

} // namespace tgfx
