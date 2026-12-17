#include <termin/render/scene_render_execution.hpp>

#include <tcbase/tc_log.hpp>
#include <tcbase/profiler_scope.hpp>
#include <termin/render/render_scene_item_collector.hpp>
#include <termin/render/scene_render_services.hpp>
#include <cstring>
#include <cstdlib>
#include <tgfx2/i_render_device.hpp>
#include <termin/render/view_lighting.hpp>

namespace termin {
    namespace {
        uint64_t material_key(tc_material_handle handle) {
            return (uint64_t(handle.generation) << 32) | handle.index;
        }

        bool uses_target(const tc_material& material) {
            for (size_t i = 0; i < material.texture_source_count; ++i)
                if (std::strcmp(material.texture_sources[i].kind, "render_target") == 0)
                    return true;
            return false;
        }

        bool changed_material(tc_scene_handle scene, tc_material_handle handle) {
            tc::Log::error("[SceneMaterialPlan] material (%u,%u) changed while planning render targets, retrying",
                           handle.index, handle.generation);
            tc_scene_request_render(scene);
            return false;
        }
    }

    bool SceneMaterialPlan::record(tc_scene_handle scene, tc_material_handle handle, const tc_material* material) {
        const Stamp stamp{material ? material->header.version : 0, material && uses_target(*material)};
        const auto [it, inserted] = versions_.try_emplace(material_key(handle), stamp);
        if (!inserted && it->second.version != stamp.version && (stamp.uses_target || it->second.uses_target))
            return changed_material(scene, handle);
        return true;
    }

    bool SceneMaterialPlan::validate(tc_scene_handle scene, const RenderItemCollection& items) const {
        // Compare only the immutable publications selected at emission. A later
        // change to the live handle cannot invalidate an already captured draw.
        for (const auto& material : items.material_versions()) {
            const auto handle = material->self_handle;
            const auto it = versions_.find(material_key(handle));
            if (it == versions_.end()) {
                if (!uses_target(*material))
                    continue;
                tc::Log::error("[SceneMaterialPlan] undeclared render-target material (%u,%u)",
                               handle.index, handle.generation);
                return false;
            }
            if (material->header.version != it->second.version && (it->second.uses_target || uses_target(*material)))
                return changed_material(scene, handle);
        }
        return true;
    }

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
                                    tgfx::RenderContextFrameScope* backend_frame,
                                    const SceneMaterialPlan* materials,
                                    ViewLightCache* light_cache) {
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
        engine.ensure_tgfx2();
        const auto* device = engine.tgfx2_device();
        const bool clustered = device && device->backend_type() == tgfx::BackendType::Vulkan;
        const size_t budget = device ? device->capabilities().max_shadow_maps : 0;
        std::vector<ViewLighting> plans;
        plans.reserve(target_count);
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

            ViewLightHistory transient;
            auto& history = light_cache ? light_cache->get((uint64_t(scene.index) << 32) | scene.generation,
                                                          target.view_id, name) : transient;
            const ShadowAtlasConfig atlas{target.render_rect.width, target.render_rect.height,
                clustered ? int(device->capabilities().max_texture_dimension_2d) : 0};
            auto& plan = plans.emplace_back(plan_view_lighting(lights, target.view, clustered, budget, history, atlas));
            if (plan.atlas_changed || plan.decisions != history.last_report) {
                tc::Log::debug("[ViewLighting] %s candidates=%zu selected=%zu outside=%zu light_limit=%zu "
                               "shadow_limit=%zu maps=%zu/%zu", name.c_str(), lights.size(), plan.lights.size(),
                               plan.outside, plan.light_limit, plan.shadow_limit, plan.maps, plan.map_budget);
                if (plan.atlas_changed || plan.atlas.width) {
                    const auto& layout = plan.atlas;
                    tc::Log::debug("[ShadowAtlas] %s size=%dx%d occupied=%d/%d bindings=%zu/%zu evictions=%zu",
                                   name.c_str(), layout.width, layout.height, layout.occupied, layout.width * layout.height,
                                   plan.textures, plan.texture_budget, plan.evictions);
                    for (const auto& tile : plan.atlas.tiles)
                        tc::Log::debug("[ShadowAtlas] %s id=%016llx face=%d x=%d y=%d resolution=%d",
                                       name.c_str(), static_cast<unsigned long long>(tile.id), tile.face,
                                       tile.x, tile.y, tile.resolution);
                }
                for (const auto& d : plan.decisions) {
                    if (d.decision == LightDecision::Outside) continue;
                    const char* reason = d.decision == LightDecision::LightLimit ? "light_limit" :
                                         d.decision == LightDecision::BindingLimit ? "binding_limit" :
                                         d.decision == LightDecision::AtlasFull ? "atlas_full" :
                                         d.decision == LightDecision::ShadowLimit ? "shadow_limit" : "selected";
                    tc::Log::debug("[ViewLighting] %s id=%016llx %s index=%d maps=%d", name.c_str(),
                                   static_cast<unsigned long long>(d.id), reason, d.index, d.maps);
                }
                history.last_report = plan.decisions;
            }
            scene_services.emplace_back(
                TcSceneRef(scene), internal, plan.lights, target.layer_mask, target.render_category_mask);
            scene_services.back().view_lighting = &plan;
            scene_services.back().pipeline = &pipeline;

            ContactShadowCollector contacts(target.view);
            TcSceneRenderItemSource item_source(scene, &scene_services.back().scene,
                TC_SCENE_FILTER_ENABLED | TC_SCENE_FILTER_VISIBLE | TC_SCENE_FILTER_ENTITY_ENABLED, batches,
                std::getenv("TERMIN_DISABLE_CONTACT_SHADOWS") ? nullptr : &contacts);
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

            contacts.finish(plan.contacts);
            if (std::getenv("TERMIN_TRACE_CONTACT_SHADOWS"))
                tc::Log::debug("[ContactShadows] %s segments=%zu", name.c_str(), contacts.size());

            if (materials && !materials->validate(scene, snapshots[target_index].storage()))
                return false;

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
