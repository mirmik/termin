#pragma once

#include <functional>

#include <termin/render/render_export.hpp>
#include <tgfx/resources/tc_material.h>
#include <tgfx/resources/tc_phase.h>
#include <tgfx/tgfx_shader_handle.hpp>
#include <tgfx2/pipeline_cache.hpp>

extern "C" {
#include <core/tc_scene_pool.h>
}

namespace termin {

    // The device-specific shader handles remain empty until shader artifacts
    // are available. The snapshot pins the exact version used for planning.
    struct RENDER_API ScenePipelineUsage {
        TcShader shader;
        tgfx::PipelineCacheKey state;
        enum class Input { Exact, MaterialMesh };
        Input input = Input::Exact;

        tgfx::PipelineCacheKey resolve(tgfx::IRenderDevice& device) const;
    };

    struct ScenePipelineSelection {
        const tgfx::PipelineCacheKeyState& target;
        std::vector<ScenePipelineUsage>& usages;
    };

    // Scene adapter for shader preparation and offline export. It intentionally lives
    // outside CxxFramePass so generic pass interfaces do not depend on tc_scene.
    class RENDER_API SceneShaderUsageProvider {
    public:
        virtual ~SceneShaderUsageProvider() = default;

        virtual void collect_scene_shader_usages(tc_scene_handle scene,
                                                 const std::function<void(TcShader)>& emit) const = 0;
        virtual void collect_scene_render_usages(tc_scene_handle scene,
                                                 const std::function<void(TcShader)>& emit,
                                                 ScenePipelineSelection*) const {
            collect_scene_shader_usages(scene, emit);
        }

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
