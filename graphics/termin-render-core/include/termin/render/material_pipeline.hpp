#pragma once

#include <cstddef>
#include <cstdint>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <type_traits>
#include <vector>

#include "termin/render/frame_uniforms.hpp"
#include "termin/render/material_pipeline_shader_assembler.hpp"
#include "termin/render/material_texture_source.hpp"
#include "termin/render/render_export.hpp"
#include "termin/render/vertex_transform_contracts.hpp"
#include "tgfx/tgfx_shader_handle.hpp"
#include "tgfx2/handles.hpp"
#include "tgfx2/vertex_layout.hpp"

extern "C" {
#include "tgfx/resources/tc_material.h"
#include "tgfx/resources/tc_shader.h"
}

struct tc_mesh;
struct tc_render_item_textures;

namespace tgfx {
    class IRenderDevice;
    class RenderContext2;
} // namespace tgfx

namespace termin {

    struct MaterialPipelineShaderBinding {
        TcShaderRead source;
        std::shared_ptr<const tc_shader> resolved_shader;
        const tc_shader* shader = nullptr;
        tgfx::ShaderHandle vertex;
        tgfx::ShaderHandle fragment;
    };

    struct MaterialPipelineUniformData {
        const char* name = nullptr;
        const void* data = nullptr;
        uint32_t size = 0;
    };

    struct MaterialPipelineUniformUpload {
        const tc_shader_resource_binding* binding = nullptr;
        const void* data = nullptr;
        uint32_t size = 0;
    };

    struct MaterialPipelineTextureUpload {
        const tc_shader_resource_binding* binding = nullptr;
        tgfx::TextureHandle texture;
        tgfx::SamplerHandle sampler;
        uint32_t array_element = 0;
    };

    struct MaterialPipelineResourceView {
        const void* per_frame = nullptr;
        uint32_t per_frame_size = 0;

        const MaterialPipelineUniformUpload* uniforms = nullptr;
        uint32_t uniform_count = 0;

        const MaterialPipelineTextureUpload* textures = nullptr;
        uint32_t texture_count = 0;

        const void* shadow_block = nullptr;
        uint32_t shadow_block_size = 0;

        tgfx::BufferHandle lighting_ubo;

        const tgfx::TextureHandle* shadow_maps = nullptr;
        uint32_t shadow_map_count = 0;
        tgfx::SamplerHandle shadow_sampler;

        const ResolvedMaterialTextureSources* material_texture_sources = nullptr;
    };

    static_assert(std::is_standard_layout_v<MaterialPipelineUniformUpload>);
    static_assert(std::is_trivially_copyable_v<MaterialPipelineUniformUpload>);
    static_assert(std::is_standard_layout_v<MaterialPipelineTextureUpload>);
    static_assert(std::is_trivially_copyable_v<MaterialPipelineTextureUpload>);
    static_assert(std::is_standard_layout_v<MaterialPipelineResourceView>);
    static_assert(std::is_trivially_copyable_v<MaterialPipelineResourceView>);

    // Transitional C++ convenience wrapper. New render-task/submission paths should
    // pass MaterialPipelineResourceView with resolved shader resource bindings.
    struct MaterialPipelineResourceContext {
        const void* per_frame = nullptr;
        uint32_t per_frame_size = 0;
        std::span<const MaterialPipelineUniformData> uniforms;
        const void* shadow_block = nullptr;
        uint32_t shadow_block_size = 0;
        tgfx::BufferHandle lighting_ubo;
        std::span<const tgfx::TextureHandle> shadow_maps;
        tgfx::SamplerHandle shadow_sampler;
        size_t max_shadow_maps = 0;
    };

    struct MaterialShaderOverrideRequest {
        TcShader original_shader;
        VertexTransformKind vertex_transform_kind = VertexTransformKind::StaticMesh;
        std::optional<VertexTransformContract> vertex_transform_contract;
        std::optional<MaterialPipelinePassContract> pass_contract;
        tc_shader_variant_op shader_variant_op = TC_SHADER_VARIANT_NONE;
        const char* debug_context = nullptr;
        bool vertex_color = false;
    };

    // Returns a registry-owned canonical variant for the complete shader/pass/
    // transform intent. Equivalent requests reuse the same handle across frames;
    // changing the original shader version refreshes the stale variant in place.
    RENDER_CORE_API TcShader assemble_material_shader_override(const MaterialShaderOverrideRequest& request);

    // Authored vertex stages may deform positions beyond mesh-local bounds.
    // Consumers can check this before expensive shader/task preparation.
    RENDER_CORE_API bool material_shader_preserves_authored_vertex_stage(
        const TcShader& shader, const MaterialPipelinePassContract& pass);

    // One pass-planning batch. Contracts and provider registrations must remain
    // unchanged during planning; the batch never survives into another frame.
    class RENDER_CORE_API MaterialShaderVariantBatch {
    public:
        explicit MaterialShaderVariantBatch(const MaterialPipelinePassContract& contract);
        const MaterialPipelinePassContract& contract() const { return contract_; }
        TcShader resolve(TcShader original, VertexTransformKind kind, const char* debug_context,
                         bool vertex_color = false);

    private:
        struct Entry {
            tc_shader_handle original;
            uint32_t source_version;
            VertexTransformKind kind;
            bool vertex_color;
            TcShader shader;
        };
        const MaterialPipelinePassContract contract_;
        std::vector<Entry> entries_;
    };

    RENDER_CORE_API std::string
    material_pipeline_shader_intent_fingerprint(TcShader original_shader,
                                                tc_shader_variant_op variant_op,
                                                const VertexTransformContract& vertex_transform,
                                                const MaterialPipelinePassContract& pass_contract);

    enum class MaterialMeshVertexInput {
        FullMaterial,
        Position,
        PositionNormal,
        SkinnedFullMaterial,
        SkinnedPositionJointsWeights,
        SkinnedPositionNormalJointsWeights,
        PositionPickId,
        PositionUv,
        LightmappedMaterial,
        SkinnedColoredMaterial,
        ColoredMaterial,
        LightmappedColoredMaterial,
        PositionNormalColor,
        PositionNormalLightmap,
        PositionNormalLightmapColor,
    };

    RENDER_CORE_API MaterialMeshVertexInput material_mesh_vertex_input_for_shader(const tc_shader* shader,
                                                                                  MaterialMeshVertexInput static_input);

    RENDER_CORE_API bool
    draw_material_pipeline_mesh(tgfx::RenderContext2& ctx, const tc_mesh* mesh, MaterialMeshVertexInput input);

    RENDER_CORE_API bool material_mesh_vertex_layout(const tgfx::VertexLayoutDesc& layout,
                                                      MaterialMeshVertexInput input, tgfx::VertexLayoutDesc& out);

    RENDER_CORE_API bool draw_material_pipeline_submesh(tgfx::RenderContext2& ctx,
                                                        const tc_mesh* mesh,
                                                        size_t submesh_index,
                                                        MaterialMeshVertexInput input);

    RENDER_CORE_API bool ensure_material_pipeline_shader(tgfx::RenderContext2& ctx,
                                                         tgfx::IRenderDevice& device,
                                                         const tc_shader* shader,
                                                         const char* debug_context,
                                                         MaterialPipelineShaderBinding& out);

    RENDER_CORE_API bool ensure_material_pipeline_shader(tgfx::RenderContext2& ctx,
                                                         tgfx::IRenderDevice& device,
                                                         tc_shader_handle shader_handle,
                                                         const char* debug_context,
                                                         MaterialPipelineShaderBinding& out);

    // The caller pins captured phase textures through draw recording, either
    // in the frame snapshot or in MaterialPhaseTextureReads. No resources is
    // a valid case. A false result means the draw must be skipped.
    RENDER_CORE_API bool prepare_material_pipeline_resources(tgfx::RenderContext2& ctx,
                                                             tgfx::IRenderDevice& device,
                                                             const tc_shader* shader,
                                                             const tc_material_phase* phase,
                                                             const MaterialPipelineResourceView& resources,
                                                             const tc_render_item_textures* captured = nullptr);

    RENDER_CORE_API bool prepare_material_pipeline_resources(tgfx::RenderContext2& ctx,
                                                             tgfx::IRenderDevice& device,
                                                             const tc_shader* shader,
                                                             const tc_material_phase* phase,
                                                             const MaterialPipelineResourceContext& resources,
                                                             const tc_render_item_textures* captured = nullptr);

} // namespace termin
