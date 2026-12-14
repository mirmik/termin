#include "termin/render/tgfx2_bridge.hpp"

#include <string>
#include <string_view>

#include <tcbase/tc_log.hpp>

#include "tgfx/resources/tc_texture.h"
#include "tgfx2/descriptors.hpp"
#include "tgfx2/i_render_device.hpp"
#include "tgfx2/tc_sampler_bridge.hpp"

namespace termin {

    Tgfx2TextureBinding resolve_tc_texture_binding(tgfx::IRenderDevice& device, const tc_texture& texture) {
        const tgfx::TextureHandle image = device.ensure_tc_texture(&texture);
        if (!image)
            return {};
        tgfx::SamplerDesc descriptor;
        if (!tgfx::tc_sampler_to_tgfx2(texture.sampler, descriptor)) {
            tc::Log::error("resolve_tc_texture_binding: invalid sampler (index=%u gen=%u)",
                           texture.pool_index, texture.pool_generation);
            return {};
        }
        const tgfx::SamplerHandle sampler = device.ensure_sampler(descriptor);
        if (!sampler)
            return {};
        return {image, sampler};
    }

    Tgfx2MeshBinding wrap_mesh_as_tgfx2(tgfx::IRenderDevice& device, const tc_mesh* mesh) {
        return tgfx::wrap_mesh_as_tgfx2(device, mesh);
    }

    void release_mesh_binding(tgfx::IRenderDevice& device, const Tgfx2MeshBinding& binding) {
        tgfx::release_mesh_binding(device, binding);
    }

    bool draw_tc_mesh(tgfx::RenderContext2& ctx, const tc_mesh* mesh, const tgfx::VertexBufferLayout* layout_override) {
        return tgfx::draw_tc_mesh(ctx, mesh, layout_override);
    }

    bool draw_tc_submesh(tgfx::RenderContext2& ctx,
                         const tc_mesh* mesh,
                         size_t submesh_index,
                         const tgfx::VertexBufferLayout* layout_override) {
        return tgfx::draw_tc_submesh(ctx, mesh, submesh_index, layout_override);
    }

    bool draw_tc_mesh(tgfx::RenderContext2& ctx,
                      const tc_mesh* mesh,
                      std::initializer_list<uint32_t> used_locations,
                      bool use_shader_input_locations) {
        return tgfx::draw_tc_mesh(ctx, mesh, used_locations, use_shader_input_locations);
    }

    bool draw_tc_submesh(tgfx::RenderContext2& ctx,
                         const tc_mesh* mesh,
                         size_t submesh_index,
                         std::initializer_list<uint32_t> used_locations,
                         bool use_shader_input_locations) {
        return tgfx::draw_tc_submesh(ctx, mesh, submesh_index, used_locations, use_shader_input_locations);
    }

    bool draw_tc_mesh(tgfx::RenderContext2& ctx,
                      const tc_mesh* mesh,
                      std::initializer_list<std::string_view> used_semantics,
                      bool use_shader_input_locations) {
        return tgfx::draw_tc_mesh(ctx, mesh, used_semantics, use_shader_input_locations);
    }

    bool draw_tc_submesh(tgfx::RenderContext2& ctx,
                         const tc_mesh* mesh,
                         size_t submesh_index,
                         std::initializer_list<std::string_view> used_semantics,
                         bool use_shader_input_locations) {
        return tgfx::draw_tc_submesh(ctx, mesh, submesh_index, used_semantics, use_shader_input_locations);
    }

} // namespace termin
