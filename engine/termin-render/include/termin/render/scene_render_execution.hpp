#pragma once

#include <string>
#include <unordered_map>
#include <vector>

#include <termin/lighting/light.hpp>
#include <termin/render/render_engine.hpp>
#include <termin/render/render_export.hpp>
#include <tgfx/resources/tc_material.h>

extern "C" {
#include <core/tc_entity_pool.h>
#include <core/tc_scene_pool.h>
}

namespace termin {
    class StaticMeshBatchCache;
    struct RenderItemCollection;

    // One job's lightweight enumeration. Version zero marks a pending material.
    // Keep entries without targets too: a reload can introduce the first edge.
    class RENDER_API SceneMaterialPlan {
        struct Stamp {
            uint32_t version;
            bool uses_target;
        };
        std::unordered_map<uint64_t, Stamp> versions_;

    public:
        bool record(tc_scene_handle scene, tc_material_handle handle, const tc_material* material);
        bool validate(tc_scene_handle scene, const RenderItemCollection& items) const;
    };

    class ViewLightCache;
    using SceneInternalEntityMap = std::unordered_map<std::string, tc_entity_handle>;

    // tc_scene adapter for the scene-neutral RenderEngine::execute_pipeline().
    // It publishes one immutable item snapshot and one typed capability bundle per
    // target, then keeps those borrowed values alive for the complete execution.
    RENDER_API bool
    render_scene_pipeline_offscreen(RenderEngine& engine,
                                    RenderPipeline& pipeline,
                                    tc_scene_handle scene,
                                    const std::unordered_map<std::string, RenderTargetContext>& render_target_contexts,
                                    const SceneInternalEntityMap& internal_entities,
                                    const std::vector<Light>& lights,
                                    const std::string& default_render_target = "",
                                    const std::vector<FrameGraphCaptureRequest*>& debug_capture_requests = {},
                                    StaticMeshBatchCache* batches = nullptr,
                                    const FrameGraphSchedule* schedule = nullptr,
                                    tgfx::RenderContextFrameScope* backend_frame = nullptr,
                                    const SceneMaterialPlan* materials = nullptr,
                                    ViewLightCache* light_cache = nullptr);

} // namespace termin
