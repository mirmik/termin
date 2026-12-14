// material_ubo_apply.hpp - Apply material phase resources by reflected names.
#pragma once

#include <cstdint>
#include <span>
#include <vector>

#include <core/tc_render_item.h>
#include <termin/render/material_texture_source.hpp>
#include <termin/render/render_export.hpp>
#include <tgfx/tgfx_texture_handle.hpp>
#include <tgfx2/handles.hpp>

extern "C" {
#include "tgfx/resources/tc_material.h"
#include "tgfx/resources/tc_shader.h"
}

namespace tgfx {
    class FrameDataCache;
    class IRenderDevice;
    class RenderContext2;
} // namespace tgfx

namespace termin {

    // Pack one material uniform value into a std140 field. Scalar numeric
    // compatibility is intentionally narrow: Float<->Int follow existing material
    // coercion, and Bool fields accept either TC_UNIFORM_BOOL or TC_UNIFORM_INT,
    // normalized to int32 0/1. Color semantic types require exact enum/type matches;
    // SrgbColor is decoded to LinearColor once. Returns false without touching dst on
    // mismatch and logs the incompatible uniform/reflected field types.
    RENDER_CORE_API bool
    pack_material_uniform_value_to_std140_field(const tc_uniform_value& uniform, const char* field_type, uint8_t* dst);

    // Packs uniforms with frame-owned reuse. Exact source and layout snapshots
    // detect edits even when registry versions do not change. Returned bytes are
    // valid until the same cache key is replaced or the frame cache is cleared.
    // Empty output means no usable layout or a packing error (logged).
    RENDER_CORE_API std::span<const uint8_t> pack_material_phase_uniforms(
        const tc_material_phase* phase, const tc_shader* shader, tgfx::FrameDataCache& cache);

    // Direct passes without a RenderItemCollection keep this object alive
    // until the last draw for this phase has been recorded. No heap storage.
    class RENDER_CORE_API MaterialPhaseTextureReads {
        TcTextureRead reads_[TC_MATERIAL_MAX_TEXTURES];
        tc_render_item_textures captured_{};
        bool pending_ = false;

    public:
        enum class Access { Frame, Synchronous };
        explicit MaterialPhaseTextureReads(const tc_material_phase& phase, Access access = Access::Frame);
        bool pending() const { return pending_; }
        MaterialPhaseTextureReads(const MaterialPhaseTextureReads&) = delete;
        MaterialPhaseTextureReads& operator=(const MaterialPhaseTextureReads&) = delete;
        const tc_render_item_textures* captured() const& { return &captured_; }
        const tc_render_item_textures* captured() const&& = delete;
    };

    struct MaterialPhaseTextureBinding {
        const tc_shader_resource_binding* resource;
        tgfx::TextureHandle texture;
        tgfx::SamplerHandle sampler;
        // Deferred consumers keep the selected image alive through submission.
        // Symbolic sources are owned separately by the render target context.
        TcTextureRead source;
    };

    // The returned resource pointers belong to the shader's reflected layout.
    RENDER_CORE_API std::vector<MaterialPhaseTextureBinding> resolve_material_phase_textures(
        const tc_material_phase& phase,
        const tc_shader& shader,
        tgfx::IRenderDevice& device,
        const ResolvedMaterialTextureSources* texture_sources = nullptr,
        const tc_render_item_textures* captured = nullptr);

    // Dispatch entry point: if `shader` declares a material UBO layout,
    // packs + binds the phase's uniforms. Textures from phase->textures[] are
    // bound by reflected resource name. Missing reflected resources are logged.
    // Authored textures require a capture retained by the caller through
    // draw recording. A phase with no resources is a successful no-op.
    // Returns false if a required texture could not be bound. Skip the draw.
    RENDER_CORE_API bool apply_material_phase_ubo(const tc_material_phase* phase,
                                                  const tc_shader* shader,
                                                  tgfx::IRenderDevice& device,
                                                  tgfx::RenderContext2& ctx,
                                                  const ResolvedMaterialTextureSources* texture_sources = nullptr,
                                                  const tc_render_item_textures* captured = nullptr);

} // namespace termin
