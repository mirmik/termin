// tgfx2_bridge.hpp - Interop helpers between Termin C resources and tgfx2
#pragma once

#include <cstdint>
#include <initializer_list>
#include <string_view>

#include "tgfx2/enums.hpp"
#include "tgfx2/handles.hpp"
#include "tgfx2/tc_mesh_bridge.hpp"
#include "tgfx2/vertex_layout.hpp"

#include "termin/render/render_export.hpp"

extern "C" {
#include "tgfx/resources/tc_texture.h"
}

struct tc_mesh;

namespace tgfx {
    class IRenderDevice;
    class RenderContext2;
} // namespace tgfx

namespace termin {

    struct Tgfx2TextureBinding {
        tgfx::TextureHandle texture;
        tgfx::SamplerHandle sampler;
    };

    // Both handles are borrowed from the device. Keep the selected version
    // alive through draw recording. Resolve the image and sampler from one read.
    RENDER_CORE_API Tgfx2TextureBinding resolve_tc_texture_binding(tgfx::IRenderDevice& device,
                                                                  const tc_texture& texture);

    using Tgfx2MeshBinding = tgfx::Tgfx2MeshBinding;

    // Compatibility wrappers. The implementation lives in termin-graphics
    // (tgfx2/tc_mesh_bridge.hpp); render passes keep including this header while
    // the call sites are migrated.
    RENDER_CORE_API Tgfx2MeshBinding wrap_mesh_as_tgfx2(tgfx::IRenderDevice& device, const tc_mesh* mesh);

    // Complement to wrap_mesh_as_tgfx2. Device-owned mesh-cache handles must
    // not be destroyed here; only per-call augmented buffers are released.
    // Safe on a default-constructed Tgfx2MeshBinding (index_count == 0).
    RENDER_CORE_API void release_mesh_binding(tgfx::IRenderDevice& device, const Tgfx2MeshBinding& binding);

    RENDER_CORE_API bool
    draw_tc_mesh(tgfx::RenderContext2& ctx, const tc_mesh* mesh, const tgfx::VertexBufferLayout* layout_override = nullptr);

    RENDER_CORE_API bool draw_tc_submesh(tgfx::RenderContext2& ctx,
                                         const tc_mesh* mesh,
                                         size_t submesh_index,
                                         const tgfx::VertexBufferLayout* layout_override = nullptr);

    RENDER_CORE_API bool draw_tc_mesh(tgfx::RenderContext2& ctx,
                                      const tc_mesh* mesh,
                                      std::initializer_list<uint32_t> used_locations,
                                      bool use_shader_input_locations = false);

    RENDER_CORE_API bool draw_tc_submesh(tgfx::RenderContext2& ctx,
                                         const tc_mesh* mesh,
                                         size_t submesh_index,
                                         std::initializer_list<uint32_t> used_locations,
                                         bool use_shader_input_locations = false);

    RENDER_CORE_API bool draw_tc_mesh(tgfx::RenderContext2& ctx,
                                      const tc_mesh* mesh,
                                      std::initializer_list<std::string_view> used_semantics,
                                      bool use_shader_input_locations = false);

    RENDER_CORE_API bool draw_tc_submesh(tgfx::RenderContext2& ctx,
                                         const tc_mesh* mesh,
                                         size_t submesh_index,
                                         std::initializer_list<std::string_view> used_semantics,
                                         bool use_shader_input_locations = false);

} // namespace termin
