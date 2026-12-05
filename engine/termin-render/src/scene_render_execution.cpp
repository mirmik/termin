#include <termin/render/scene_render_execution.hpp>

#include <tcbase/tc_log.hpp>
#include <tcbase/profiler_scope.hpp>
#include <termin/render/render_scene_item_collector.hpp>
#include <termin/render/scene_render_services.hpp>

namespace termin {

    bool
    render_scene_pipeline_offscreen(RenderEngine& engine,
                                    RenderPipeline& pipeline,
                                    tc_scene_handle scene,
                                    const std::unordered_map<std::string, RenderTargetContext>& render_target_contexts,
                                    const SceneInternalEntityMap& internal_entities,
                                    const std::vector<Light>& lights,
                                    const std::string& default_render_target,
                                    const std::vector<FrameGraphCaptureRequest*>& debug_capture_requests,
                                    StaticMeshBatchCache* batches,
                                    const FrameGraphSchedule* schedule,
                                    tgfx::RenderContextFrameScope* backend_frame) {
        const tc::ProfilerScope scope("Scene render execution");
        if (!tc_scene_handle_valid(scene)) {
            tc::Log::error("render_scene_pipeline_offscreen: invalid scene handle");
            return false;
        }
        if (render_target_contexts.empty()) {
            tc::Log::error("render_scene_pipeline_offscreen: no render target contexts");
            return false;
        }

        const size_t target_count = render_target_contexts.size();
        std::vector<RenderItemSnapshot> snapshots(target_count);
        std::vector<SceneRenderServices> scene_services;
        std::vector<RenderExecutionCapabilities> capabilities;
        scene_services.reserve(target_count);
        capabilities.reserve(target_count);

        RenderExecution execution;
        execution.pipeline = &pipeline;
        execution.targets.reserve(target_count);
        execution.default_render_target = default_render_target;
        execution.debug_capture_requests = debug_capture_requests;
        execution.schedule = schedule;
        execution.backend_frame = backend_frame;

        size_t target_index = 0;
        for (const auto& [name, target] : render_target_contexts) {
            tc_entity_handle internal = TC_ENTITY_HANDLE_INVALID;
            const auto internal_it = internal_entities.find(name);
            if (internal_it != internal_entities.end()) {
                internal = internal_it->second;
            }

            scene_services.emplace_back(
                TcSceneRef(scene), internal, lights, target.layer_mask, target.render_category_mask);
            scene_services.back().pipeline = &pipeline;

            TcSceneRenderItemSource item_source(scene, &scene_services.back().scene,
                TC_SCENE_FILTER_ENABLED | TC_SCENE_FILTER_VISIBLE | TC_SCENE_FILTER_ENTITY_ENABLED, batches);
            RenderItemSourceRequest source_request{};
            source_request.view = &target.view;
            source_request.layer_mask = target.layer_mask;
            source_request.render_category_mask = target.render_category_mask;
            source_request.debug_name = name.c_str();
            if (!item_source.publish(snapshots[target_index], source_request)) {
                tc::Log::error("render_scene_pipeline_offscreen: failed to publish RenderItem snapshot for target '%s'",
                               name.c_str());
                return false;
            }

            capabilities.emplace_back();
            capabilities.back().add(scene_services.back());
            execution.targets.emplace(name,
                                      RenderExecutionTarget{
                                          .context = &target,
                                          .render_items = &snapshots[target_index],
                                          .capabilities = &capabilities.back(),
                                      });
            ++target_index;
        }

        return engine.execute_pipeline(execution);
    }

} // namespace termin
