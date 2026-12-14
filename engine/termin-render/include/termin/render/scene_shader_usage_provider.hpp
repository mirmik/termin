#pragma once

#include <functional>

#include <termin/render/render_export.hpp>
#include <tgfx/resources/tc_material.h>
#include <tgfx/resources/tc_phase.h>
#include <tgfx/tgfx_shader_handle.hpp>

extern "C" {
#include <core/tc_scene_pool.h>
}

namespace termin {

    // Scene adapter for shader preparation and offline export. It intentionally lives
    // outside CxxFramePass so generic pass interfaces do not depend on tc_scene.
    class RENDER_API SceneShaderUsageProvider {
    public:
        virtual ~SceneShaderUsageProvider() = default;

        virtual void collect_scene_shader_usages(tc_scene_handle scene,
                                                 const std::function<void(TcShader)>& emit) const = 0;
        // A geometry pass can advertise the surface shaders it consumes in a phase.
        virtual bool accepts_scene_surface_shader(tc_phase_mask, const TcShader&) const { return false; }
    };

    // A drawable may swap in a surface only after simulation starts. Describe
    // the possible static draws without creating runtime instances or textures.
    // The consuming pass still selects the phase and the shader contract.
    class RENDER_API StaticSurfaceUsageProvider {
    public:
        virtual ~StaticSurfaceUsageProvider() = default;
        virtual void collect_static_surfaces(const std::function<void(tc_material_handle, bool lightmapped)>& emit)
            const = 0;
    };

} // namespace termin
