// rendering_manager.cpp - Global rendering manager implementation
#include "termin/render/rendering_manager.hpp"
#include "default_pipeline_factory.hpp"
#include "display_presenter.hpp"
#include "render_display_registry.hpp"
#include "render_frame_planner.hpp"
#include "render_state_store.hpp"
#include "render_target_context_builder.hpp"
#include "rendering_manager_utils.hpp"
#include "scene_light_collector.hpp"
#include "scene_shader_preparation.hpp"
#include "termin/viewport/tc_viewport_handle.hpp"
#include <termin/entity/entity.hpp>
#include <termin/tc_scene.hpp>
#include <termin/render/render_lifecycle.hpp>
#include <termin/render/frame_graph_capture.hpp>
#include <termin/render/scene_render_execution.hpp>
#include <termin/render/render_scene_item_collector.hpp>
#include <termin/render/tc_pipeline_template.hpp>

extern "C" {
#include "core/tc_entity_pool.h"
#include "core/tc_entity_pool_registry.h"
#include "core/tc_scene.h"
#include "core/tc_scene_pool.h"
#include "core/tc_scene_render_mount.h"
#include "render/tc_pipeline.h"
#include "render/tc_pipeline_template_registry.h"
#include "render/tc_render_surface.h"
#include "render/tc_render_target.h"
#include "render/tc_viewport_input_manager.h"
#include "render/tc_viewport_pool.h"
#include "tc_profiler.h"
#include "tc_viewport_config.h"
#include <tcbase/tc_log.h>
#include <tgfx/resources/tc_texture_registry.h>
}

#include <algorithm>
#include <exception>
#include <tcbase/profiler_scope.hpp>
#include <tgfx2/render_context.hpp>

namespace termin {

    RenderingManager::RenderingManager(RenderTopology& topology)
        : topology_(topology) {
        display_registry_ = std::make_unique<rendering_manager_detail::RenderDisplayRegistry>();
        render_states_ = std::make_unique<rendering_manager_detail::RenderStateStore>();
        offscreen_planner_ = std::make_unique<rendering_manager_detail::OffscreenRenderPlanner>();
        presentation_cache_ = std::make_unique<rendering_manager_detail::DisplayPresentationCache>();
    }

    RenderingManager::~RenderingManager() {
        shutdown();
    }

    // ============================================================================
    // Configuration
    // ============================================================================

    void RenderingManager::set_render_engine(RenderEngine* engine) {
        offscreen_planner_->invalidate_outputs();
        presentation_cache_->clear();
        render_engine_ = engine;
        owned_render_engine_.reset(); // Release owned engine if any
    }

    RenderEngine* RenderingManager::render_engine() {
        if (!render_engine_) {
            owned_render_engine_ = std::make_unique<RenderEngine>();
            render_engine_ = owned_render_engine_.get();
        }
        return render_engine_;
    }

    void RenderingManager::set_display_factory(DisplayFactory factory) {
        display_factory_ = std::move(factory);
    }

    void RenderingManager::set_pipeline_factory(PipelineFactory factory) {
        pipeline_factory_ = std::move(factory);
    }

    void RenderingManager::set_render_target_context_provider(tc_render_target_kind kind,
                                                              RenderTargetContextProvider provider) {
        if (!provider) {
            clear_render_target_context_provider(kind);
            return;
        }
        render_target_context_providers_[(int)kind] = std::move(provider);
        missing_render_target_provider_warnings_.clear();
    }

    void RenderingManager::clear_render_target_context_provider(tc_render_target_kind kind) {
        render_target_context_providers_.erase((int)kind);
        missing_render_target_provider_warnings_.clear();
    }

    void RenderingManager::add_render_execution_observer(RenderExecutionObserver& observer) {
        if (std::find(render_execution_observers_.begin(), render_execution_observers_.end(), &observer) ==
            render_execution_observers_.end()) {
            render_execution_observers_.push_back(&observer);
        }
    }

    void RenderingManager::remove_render_execution_observer(RenderExecutionObserver& observer) {
        render_execution_observers_.erase(
            std::remove(render_execution_observers_.begin(), render_execution_observers_.end(), &observer),
            render_execution_observers_.end());
    }

    std::vector<FrameGraphCaptureRequest*>
    RenderingManager::prepare_render_execution(const RenderExecutionInfo& execution) {
        std::vector<FrameGraphCaptureRequest*> requests;
        requests.reserve(render_execution_observers_.size());
        for (RenderExecutionObserver* observer : render_execution_observers_) {
            if (!observer)
                continue;
            FrameGraphCaptureRequest* request = observer->prepare_render_execution(execution);
            if (request)
                requests.push_back(request);
        }
        return requests;
    }

    void RenderingManager::finish_render_execution(const RenderExecutionInfo& execution,
                                                   const std::vector<FrameGraphCaptureRequest*>& requests) {
        for (RenderExecutionObserver* observer : render_execution_observers_) {
            if (!observer)
                continue;
            for (FrameGraphCaptureRequest* request : requests) {
                observer->finish_render_execution(execution, request);
            }
        }
    }

    tc_pipeline_handle RenderingManager::create_pipeline(const std::string& name) {
        if (name == "(Default)" || name == "Default" || name.empty()) {
            const auto* device = render_engine_ ? render_engine_->tgfx2_device() : nullptr;
            return rendering_manager_detail::make_default_pipeline(device);
        }
        if (pipeline_factory_) {
            const auto pipeline = pipeline_factory_(name);
            if (tc_pipeline_handle_valid(pipeline)) {
                return pipeline;
            }
        }
        const auto definition = tc_pipeline_template_find(name.c_str());
        if (tc_pipeline_template_is_valid(definition)) {
            try {
                return RenderPipeline(TcPipelineTemplate(definition)).handle();
            } catch (const std::exception& error) {
                tc_log(TC_LOG_ERROR,
                       "[RenderingManager] Failed to instantiate pipeline template '%s': %s",
                       name.c_str(),
                       error.what());
            }
        }
        return TC_PIPELINE_HANDLE_INVALID;
    }

    size_t RenderingManager::recreate_render_target_pipelines_for_asset(const std::string& asset_name,
                                                                        const std::string& asset_uuid) {
        if (asset_name.empty()) {
            tc_log(TC_LOG_WARN, "[RenderingManager] recreate pipeline requested with empty asset name");
            return 0;
        }
        if (!pipeline_factory_) {
            tc_log(TC_LOG_WARN,
                   "[RenderingManager] cannot recreate pipeline asset '%s': pipeline factory is not set",
                   asset_name.c_str());
            return 0;
        }

        const std::string create_key = asset_uuid.empty() ? asset_name : asset_uuid;
        struct TargetPipeline {
            tc_render_target_handle render_target;
            tc_pipeline_handle old_pipeline;
        };
        std::vector<TargetPipeline> targets;

        // Do not scan the global render-target pool here. RenderTopology owns
        // the render-target lifetime contract;
        // pool scans can accidentally touch stale or foreign editor/game targets.
        for (tc_render_target_handle rt : topology_.managed_render_targets()) {
            if (!tc_render_target_handle_valid(rt)) {
                continue;
            }
            tc_pipeline_handle old_pipeline = tc_render_target_get_pipeline(rt);
            if (!tc_pipeline_pool_alive(old_pipeline)) {
                continue;
            }

            const char* old_name = tc_pipeline_get_name(old_pipeline);
            if (!old_name || *old_name == '\0' || std::string(old_name) != asset_name) {
                continue;
            }

            targets.push_back(TargetPipeline{rt, old_pipeline});
        }

        size_t rebound = 0;
        std::vector<tc_pipeline_handle> old_pipelines;
        old_pipelines.reserve(targets.size());

        for (const TargetPipeline& target : targets) {
            tc_pipeline_handle new_pipeline = create_pipeline(create_key);
            if (!tc_pipeline_pool_alive(new_pipeline)) {
                const char* rt_name = tc_render_target_get_name(target.render_target);
                tc_log(TC_LOG_ERROR,
                       "[RenderingManager] failed to recreate pipeline asset '%s' for render target '%s'",
                       asset_name.c_str(),
                       rt_name ? rt_name : "<unnamed>");
                continue;
            }

            tc_render_target_set_pipeline(target.render_target, new_pipeline);
            tc_scene_handle scene = tc_render_target_get_scene(target.render_target);
            if (tc_scene_handle_valid(scene)) {
                tc_scene_request_render(scene);
            }
            old_pipelines.push_back(target.old_pipeline);
            rebound++;

            const char* rt_name = tc_render_target_get_name(target.render_target);
            tc_log(TC_LOG_INFO,
                   "[RenderingManager] rebound render target '%s' to reloaded pipeline '%s'",
                   rt_name ? rt_name : "<unnamed>",
                   asset_name.c_str());
        }

        for (tc_pipeline_handle old_pipeline : old_pipelines) {
            if (!tc_pipeline_pool_alive(old_pipeline)) {
                continue;
            }
            bool still_used = false;
            for (tc_render_target_handle rt : topology_.managed_render_targets()) {
                if (!tc_render_target_handle_valid(rt)) {
                    continue;
                }
                if (tc_pipeline_handle_eq(tc_render_target_get_pipeline(rt), old_pipeline)) {
                    still_used = true;
                    break;
                }
            }
            if (!still_used) {
                tc_pipeline_destroy(old_pipeline);
            }
        }

        return rebound;
    }

    tc_pipeline_handle RenderingManager::make_default_pipeline() {
        return rendering_manager_detail::make_default_pipeline(nullptr);
    }

    void RenderingManager::set_display_removed_callback(DisplayRemovedCallback callback) {
        display_removed_callback_ = std::move(callback);
    }

    const std::vector<tc_display_handle>& RenderingManager::displays() const {
        return display_registry_->displays();
    }

    const std::vector<tc_display_handle>& RenderingManager::editor_displays() const {
        return display_registry_->editor_displays();
    }

    std::vector<RenderExecutionTargetInfo> RenderingManager::execution_targets() const {
        std::vector<RenderExecutionTargetInfo> result;
        std::vector<tc_render_target_handle> attached_render_targets;

        auto append_display = [&](tc_display_handle display) {
            if (!tc_display_alive(display))
                return;
            const char* display_name = tc_display_get_name(display);
            const size_t viewport_count = tc_display_get_viewport_count(display);
            for (size_t index = 0; index < viewport_count; ++index) {
                const tc_viewport_handle viewport = tc_display_get_viewport_at_index(display, index);
                if (!tc_viewport_alive(viewport))
                    continue;

                const tc_render_target_handle render_target = tc_viewport_get_render_target(viewport);
                if (tc_render_target_alive(render_target)) {
                    bool already_seen = false;
                    for (tc_render_target_handle existing : attached_render_targets) {
                        if (tc_render_target_handle_eq(existing, render_target)) {
                            already_seen = true;
                            break;
                        }
                    }
                    if (!already_seen)
                        attached_render_targets.push_back(render_target);
                }

                const tc_scene_handle scene = tc_viewport_get_scene(viewport);
                tc_pipeline_handle pipeline = TC_PIPELINE_HANDLE_INVALID;
                const char* managed_by = tc_viewport_get_managed_by(viewport);
                if (managed_by && managed_by[0] != '\0' && tc_scene_alive(scene)) {
                    pipeline = topology_.get_pipeline(scene, managed_by);
                } else if (tc_render_target_alive(render_target)) {
                    pipeline = tc_render_target_get_pipeline(render_target);
                }

                const char* viewport_name = tc_viewport_get_name(viewport);
                const char* target_name =
                    tc_render_target_alive(render_target) ? tc_render_target_get_name(render_target) : nullptr;
                std::string label = display_name && display_name[0] ? display_name : "Display";
                label += " / ";
                label += viewport_name && viewport_name[0] ? viewport_name : "Viewport " + std::to_string(index);
                if (target_name && target_name[0]) {
                    label += " / ";
                    label += target_name;
                }

                result.push_back(RenderExecutionTargetInfo{
                    .id =
                        RenderExecutionTargetId{
                            .kind = RenderExecutionTargetKind::Viewport,
                            .viewport = viewport,
                            .render_target = render_target,
                        },
                    .display = display,
                    .scene = scene,
                    .pipeline = pipeline,
                    .label = std::move(label),
                    // Display activation controls ordinary frame roots, not the
                    // target's ability to render when another subsystem demands
                    // it explicitly (for example FrameGraphDebugger).
                    .renderable = tc_viewport_get_enabled(viewport) && tc_render_target_alive(render_target) &&
                                  tc_render_target_get_enabled(render_target) && tc_pipeline_pool_alive(pipeline),
                });
            }
        };

        for (tc_display_handle display : displays())
            append_display(display);
        for (tc_display_handle display : editor_displays())
            append_display(display);

        for (tc_render_target_handle render_target : topology_.managed_render_targets()) {
            if (!tc_render_target_alive(render_target))
                continue;
            bool attached = false;
            for (tc_render_target_handle candidate : attached_render_targets) {
                if (tc_render_target_handle_eq(candidate, render_target)) {
                    attached = true;
                    break;
                }
            }
            if (attached)
                continue;

            const tc_pipeline_handle pipeline = tc_render_target_get_pipeline(render_target);
            const tc_scene_handle scene = tc_render_target_get_scene(render_target);
            const char* target_name = tc_render_target_get_name(render_target);
            std::string label = "RenderTarget / ";
            label += target_name && target_name[0] ? target_name : "unnamed";
            result.push_back(RenderExecutionTargetInfo{
                .id =
                    RenderExecutionTargetId{
                        .kind = RenderExecutionTargetKind::RenderTarget,
                        .viewport = TC_VIEWPORT_HANDLE_INVALID,
                        .render_target = render_target,
                    },
                .display = TC_DISPLAY_HANDLE_INVALID,
                .scene = scene,
                .pipeline = pipeline,
                .label = std::move(label),
                .renderable = tc_render_target_get_enabled(render_target) && tc_scene_alive(scene) &&
                              tc_pipeline_pool_alive(pipeline),
            });
        }

        return result;
    }

    // ============================================================================
    // Display Management
    // ============================================================================

    void RenderingManager::add_display(tc_display_handle display) {
        display_registry_->add_display(display);
        if (!tc_display_alive(display))
            return;
        tc_viewport_handle viewport = tc_display_get_first_viewport(display);
        while (tc_viewport_handle_valid(viewport)) {
            if (tc_scene_handle_valid(tc_viewport_get_scene(viewport))) {
                register_viewport_attachment(display, viewport, true);
            }
            viewport = tc_viewport_get_display_next(viewport);
        }
    }

    void RenderingManager::remove_display(tc_display_handle display) {
        presentation_cache_->invalidate(display);
        display_registry_->remove_display(
            display,
            [this](tc_viewport_handle viewport) {
                unregister_viewport_attachment(viewport);
                remove_viewport_state(viewport);
            },
            display_removed_callback_);
    }

    void RenderingManager::add_editor_display(tc_display_handle display) {
        display_registry_->add_editor_display(display);
        if (!tc_display_alive(display))
            return;
        tc_viewport_handle viewport = tc_display_get_first_viewport(display);
        while (tc_viewport_handle_valid(viewport)) {
            if (tc_scene_handle_valid(tc_viewport_get_scene(viewport))) {
                register_viewport_attachment(display, viewport, false);
            }
            viewport = tc_viewport_get_display_next(viewport);
        }
    }

    void RenderingManager::remove_editor_display(tc_display_handle display) {
        presentation_cache_->invalidate(display);
        display_registry_->remove_editor_display(display, [this](tc_viewport_handle viewport) {
            unregister_viewport_attachment(viewport);
            remove_viewport_state(viewport);
        });
    }

    bool RenderingManager::try_auto_remove_display(tc_display_handle display) {
        const bool removed = display_registry_->try_auto_remove_display(
            display,
            [this](tc_viewport_handle viewport) {
                unregister_viewport_attachment(viewport);
                remove_viewport_state(viewport);
            },
            display_removed_callback_);
        if (removed)
            presentation_cache_->invalidate(display);
        return removed;
    }

    tc_input_manager* RenderingManager::display_input_endpoint(tc_display_handle display) {
        return display_registry_->display_input_endpoint(display);
    }

    tc_display_handle RenderingManager::get_display_by_name(const std::string& name) const {
        return display_registry_->get_display_by_name(name);
    }

    tc_display_handle RenderingManager::get_or_create_display(const std::string& name) {
        return display_registry_->get_or_create_display(name, display_factory_);
    }

    // ============================================================================
    // Scene Mounting
    // ============================================================================

    tc_viewport_handle RenderingManager::mount_scene(const SceneMountRequest& request) {
        tc_scene_handle scene = request.scene;
        tc_display_handle display = request.display;
        tc_component* camera = request.camera;

        if (!tc_scene_can_attach(scene) || !tc_display_alive(display) || !camera) {
            return TC_VIEWPORT_HANDLE_INVALID;
        }

        tc_viewport_handle viewport = tc_viewport_pool_alloc(request.name.c_str());
        if (!tc_viewport_handle_valid(viewport)) {
            tc_log(TC_LOG_ERROR, "[RenderingManager] Failed to create viewport '%s'", request.name.c_str());
            return TC_VIEWPORT_HANDLE_INVALID;
        }

        tc_render_target_handle rt = tc_render_target_new(request.name.c_str());
        tc_render_target_set_scene(rt, scene);
        tc_render_target_set_camera(rt, camera);
        tc_render_target_set_pipeline(rt, request.pipeline);
        tc_render_target_set_dynamic_resolution(rt, true);
        if (!topology_.register_render_target(rt)) {
            tc_render_target_free(rt);
            tc_viewport_free(viewport);
            return TC_VIEWPORT_HANDLE_INVALID;
        }
        tc_viewport_set_render_target(viewport, rt);
        tc_viewport_set_scene(viewport, scene);

        // Set rect
        const Rect2f& region = request.region;
        tc_viewport_set_rect(viewport, region.x, region.y, region.width, region.height);

        // Add to display
        tc_display_add_viewport(display, viewport);
        if (!topology_.register_viewport(scene, viewport, display)) {
            tc_display_remove_viewport(display, viewport);
            unregister_managed_render_target(rt);
            tc_render_target_free(rt);
            tc_viewport_free(viewport);
            return TC_VIEWPORT_HANDLE_INVALID;
        }

        return viewport;
    }

    bool RenderingManager::register_viewport_attachment(tc_display_handle display,
                                                        tc_viewport_handle viewport,
                                                        bool destroy_on_scene_detach) {
        if (!tc_display_alive(display) || !tc_viewport_handle_valid(viewport))
            return false;
        tc_scene_handle scene = tc_viewport_get_scene(viewport);
        if (!tc_scene_handle_valid(scene)) {
            tc_log(TC_LOG_ERROR, "[RenderingManager] Cannot attach viewport without an owning scene");
            return false;
        }
        return topology_.register_viewport(scene, viewport, display, destroy_on_scene_detach);
    }

    bool RenderingManager::unregister_viewport_attachment(tc_viewport_handle viewport) {
        return topology_.unregister_viewport(viewport);
    }

    void
    RenderingManager::unmount_scene(tc_scene_handle scene, tc_display_handle display, bool include_host_viewports) {
        if (!tc_display_alive(display))
            return;

        // Collect from the canonical topology before mutating it.
        std::vector<tc_viewport_handle> to_remove;
        for (const auto& attachment : topology_.viewport_attachments()) {
            if (attachment.display == display && tc_scene_handle_eq(attachment.scene, scene) &&
                (include_host_viewports || attachment.destroy_on_scene_detach)) {
                to_remove.push_back(attachment.viewport);
            }
        }

        // Remove them
        for (tc_viewport_handle viewport : to_remove) {
            tc_render_target_handle rt = tc_viewport_get_render_target(viewport);

            // Remove viewport state
            remove_viewport_state(viewport);
            unregister_viewport_attachment(viewport);

            // Remove from display
            tc_display_remove_viewport(display, viewport);

            // Free viewport
            tc_viewport_free(viewport);

            bool registered_managed = std::find_if(topology_.managed_render_targets().begin(),
                                                   topology_.managed_render_targets().end(),
                                                   [rt](tc_render_target_handle candidate) {
                                                       return tc_render_target_handle_eq(candidate, rt);
                                                   }) != topology_.managed_render_targets().end();

            bool still_referenced = false;
            auto scan_display_list = [&still_referenced, rt](const std::vector<tc_display_handle>& displays) {
                for (tc_display_handle d : displays) {
                    tc_viewport_handle scan = tc_display_get_first_viewport(d);
                    while (tc_viewport_handle_valid(scan)) {
                        if (tc_render_target_handle_eq(tc_viewport_get_render_target(scan), rt)) {
                            still_referenced = true;
                            return;
                        }
                        scan = tc_viewport_get_display_next(scan);
                    }
                }
            };
            scan_display_list(display_registry_->displays());
            if (!still_referenced) {
                scan_display_list(display_registry_->editor_displays());
            }

            if (tc_render_target_handle_valid(rt) && !registered_managed && !still_referenced) {
                render_states_->remove_render_target_state(rt);
                tc_pipeline_handle pipeline = tc_render_target_get_pipeline(rt);
                if (tc_pipeline_handle_valid(pipeline)) {
                    tc_render_target_set_pipeline(rt, TC_PIPELINE_HANDLE_INVALID);
                    tc_pipeline_destroy(pipeline);
                }
                tc_render_target_free(rt);
            }
        }
    }

    bool RenderingManager::attach_scene_render_targets(tc_scene_handle scene) {
        if (!tc_scene_can_attach(scene)) {
            tc_log(TC_LOG_ERROR, "[RenderingManager] attach_scene_render_targets: unavailable scene");
            return false;
        }
        if (topology_.is_attached(scene)) {
            tc_log(TC_LOG_ERROR, "[RenderingManager] attach_scene_render_targets: scene is already attached");
            return false;
        }

        tc_scene_render_mount* mount = tc_scene_render_mount_get(scene);
        tc_entity_pool* pool = tc_scene_entity_pool(scene);
        tc_entity_pool_handle pool_handle = pool ? tc_entity_pool_registry_find(pool) : TC_ENTITY_POOL_HANDLE_INVALID;

        // 1. Restore managed render targets from render_target_configs
        size_t rt_count = mount ? mount->render_target_config_count : 0;
        for (size_t i = 0; i < rt_count; i++) {
            tc_render_target_config* rtc = &mount->render_target_configs[i];
            std::string rt_name = rtc->name ? rtc->name : "";
            if (rt_name.empty())
                continue;

            tc_render_target_handle rt = tc_render_target_new(rt_name.c_str());
            if (!tc_render_target_handle_valid(rt)) {
                tc_log(TC_LOG_ERROR, "[RenderingManager] Failed to allocate render target '%s'", rt_name.c_str());
                detach_scene_full(scene);
                return false;
            }
            tc_render_target_set_scene(rt, scene);
            if (rtc->kind && rtc->kind[0] != '\0') {
                tc_render_target_kind kind;
                if (tc_render_target_kind_from_string(rtc->kind, &kind)) {
                    tc_render_target_set_kind(rt, kind);
                } else {
                    tc_log(TC_LOG_WARN, "[RenderingManager] unknown render target kind '%s'", rtc->kind);
                }
            }
            tc_render_target_set_dynamic_resolution(rt, rtc->dynamic_resolution);
            if (!rtc->dynamic_resolution) {
                tc_render_target_set_width(rt, rtc->width);
                tc_render_target_set_height(rt, rtc->height);
            }
            if (rtc->color_format && rtc->color_format[0] != '\0') {
                tc_texture_format format;
                if (tc_render_target_format_from_string(rtc->color_format, &format)) {
                    tc_render_target_set_color_format(rt, format);
                } else {
                    tc_log(
                        TC_LOG_WARN, "[RenderingManager] unknown render target color_format '%s'", rtc->color_format);
                }
            }
            if (rtc->color_encoding && rtc->color_encoding[0] != '\0') {
                tc_texture_encoding encoding;
                if (tc_render_target_color_encoding_from_string(rtc->color_encoding, &encoding)) {
                    tc_render_target_set_color_encoding(rt, encoding);
                } else {
                    tc_log(TC_LOG_WARN,
                           "[RenderingManager] unknown render target color_encoding '%s'",
                           rtc->color_encoding);
                }
            }
            if (rtc->depth_format && rtc->depth_format[0] != '\0') {
                tc_texture_format format;
                if (tc_render_target_format_from_string(rtc->depth_format, &format)) {
                    tc_render_target_set_depth_format(rt, format);
                } else {
                    tc_log(
                        TC_LOG_WARN, "[RenderingManager] unknown render target depth_format '%s'", rtc->depth_format);
                }
            }
            tc_render_target_set_layer_mask(rt, rtc->layer_mask);
            tc_render_target_set_enabled(rt, rtc->enabled);
            tc_render_target_set_clear_color_enabled(rt, rtc->clear_color);
            tc_render_target_set_clear_linear_color(rt, rtc->clear_linear_color);
            tc_render_target_set_clear_depth_enabled(rt, rtc->clear_depth);
            tc_render_target_set_clear_depth_value(rt, rtc->clear_depth_value);

            if (rtc->camera_uuid && rtc->camera_uuid[0] != '\0' && pool) {
                tc_entity_id eid = tc_entity_pool_find_by_uuid(pool, rtc->camera_uuid);
                if (tc_entity_id_valid(eid)) {
                    tc_entity_handle eh = tc_entity_handle_make(pool_handle, eid);
                    Entity entity(eh);
                    tc_component* camera = entity.get_component_by_type_name("CameraComponent");
                    if (camera) {
                        tc_render_target_set_camera(rt, camera);
                    }
                }
            }
            if (rtc->xr_origin_uuid && rtc->xr_origin_uuid[0] != '\0' && pool) {
                tc_entity_id eid = tc_entity_pool_find_by_uuid(pool, rtc->xr_origin_uuid);
                if (tc_entity_id_valid(eid)) {
                    tc_entity_handle eh = tc_entity_handle_make(pool_handle, eid);
                    Entity entity(eh);
                    tc_component* xr_origin = entity.get_component_by_type_name("XrOriginComponent");
                    if (xr_origin) {
                        tc_render_target_set_xr_origin(rt, xr_origin);
                    } else {
                        tc_log(TC_LOG_ERROR,
                               "[RenderingManager] render target '%s' xr_origin_uuid '%s' has no XrOriginComponent",
                               rt_name.c_str(),
                               rtc->xr_origin_uuid);
                    }
                } else {
                    tc_log(TC_LOG_ERROR,
                           "[RenderingManager] render target '%s' xr_origin_uuid '%s' was not found",
                           rt_name.c_str(),
                           rtc->xr_origin_uuid);
                }
            }

            const auto pipeline = engine_detail::create_target_pipeline(*this, *rtc);
            if (tc_pipeline_handle_valid(pipeline)) {
                tc_render_target_set_pipeline(rt, pipeline);
            }
            if (rtc->pipeline_params.type == TC_VALUE_DICT && tc_value_dict_size(&rtc->pipeline_params) > 0) {
                tc_render_target_set_pipeline_params(rt, &rtc->pipeline_params);
            }

            if (!topology_.register_render_target(rt)) {
                tc_log(TC_LOG_ERROR,
                       "[RenderingManager] Failed to register render target '%s' in scene topology",
                       rt_name.c_str());
                tc_render_target_free(rt);
                detach_scene_full(scene);
                return false;
            }
        }

        return true;
    }

    std::vector<tc_viewport_handle> RenderingManager::attach_scene_full(tc_scene_handle scene) {
        std::vector<tc_viewport_handle> viewports;
        if (!attach_scene_render_targets(scene)) {
            return viewports;
        }

        tc_scene_render_mount* mount = tc_scene_render_mount_get(scene);

        // 2. Create viewports from viewport_configs
        size_t vp_count = mount ? mount->viewport_config_count : 0;
        for (size_t i = 0; i < vp_count; i++) {
            tc_viewport_config* config = &mount->viewport_configs[i];

            std::string display_name = config->display_name ? config->display_name : "Main";
            tc_display_handle display = get_or_create_display(display_name);
            if (!tc_display_alive(display)) {
                tc_log(TC_LOG_ERROR, "[RenderingManager] Cannot create display '%s'", display_name.c_str());
                detach_scene_full(scene);
                return {};
            }

            std::string vp_name = config->name ? config->name : "";
            tc_viewport_handle viewport = tc_viewport_pool_alloc(vp_name.c_str());
            if (!tc_viewport_handle_valid(viewport)) {
                tc_log(TC_LOG_ERROR, "[RenderingManager] Failed to allocate viewport '%s'", vp_name.c_str());
                detach_scene_full(scene);
                return {};
            }

            tc_viewport_set_rect(viewport, config->region[0], config->region[1], config->region[2], config->region[3]);
            tc_viewport_set_depth(viewport, config->depth);
            tc_viewport_set_enabled(viewport, config->enabled);
            if (config->input_mode) {
                tc_viewport_set_input_mode(viewport, config->input_mode);
            }
            tc_viewport_set_block_input_in_editor(viewport, config->block_input_in_editor);

            tc_viewport_set_scene(viewport, scene);

            tc_render_target_handle rt = TC_RENDER_TARGET_HANDLE_INVALID;
            std::string rt_name = config->render_target_name ? config->render_target_name : "";
            if (!rt_name.empty()) {
                rt = topology_.find_render_target(scene, rt_name);
            }

            if (tc_render_target_handle_valid(rt)) {
                tc_viewport_set_render_target(viewport, rt);
            } else if (!rt_name.empty()) {
                tc_log(TC_LOG_WARN,
                       "[RenderingManager] viewport '%s' references missing render target '%s'",
                       vp_name.c_str(),
                       rt_name.c_str());
            }

            tc_display_add_viewport(display, viewport);
            if (!topology_.register_viewport(scene, viewport, display)) {
                tc_display_remove_viewport(display, viewport);
                tc_viewport_free(viewport);
                tc_log(TC_LOG_ERROR, "[RenderingManager] Failed to register viewport in scene topology");
                detach_scene_full(scene);
                return {};
            }
            viewports.push_back(viewport);
        }

        // Apply scene pipelines (compile templates, mark managed viewports)
        if (!apply_scene_pipelines(scene, viewports)) {
            tc_log(TC_LOG_ERROR, "[RenderingManager] Scene attach rolled back after topology failure");
            detach_scene_full(scene);
            return {};
        }

        return viewports;
    }

    void RenderingManager::detach_scene_full(tc_scene_handle scene, bool include_host_viewports) {
        // Lifecycle observers must see the complete live attachment. RenderTopology
        // notifies them before dropping pipelines; viewports and targets follow.
        if (topology_.is_attached(scene)) {
            detach_scene(scene);
        }

        // Unmount every scene viewport (including editor displays) through the
        // canonical topology exactly once.
        std::vector<tc_display_handle> scene_displays;
        for (const auto& attachment : topology_.viewport_attachments()) {
            if (!tc_scene_handle_eq(attachment.scene, scene))
                continue;
            if (!include_host_viewports && !attachment.destroy_on_scene_detach)
                continue;
            if (std::find(scene_displays.begin(), scene_displays.end(), attachment.display) == scene_displays.end()) {
                scene_displays.push_back(attachment.display);
            }
        }
        for (tc_display_handle display : scene_displays) {
            unmount_scene(scene, display, include_host_viewports);
        }

        // Free managed render targets belonging to this scene.
        // Iterate the managed list — never scan the global pool.
        std::vector<tc_render_target_handle> to_free;
        for (tc_render_target_handle rt : topology_.managed_render_targets()) {
            if (!tc_render_target_handle_valid(rt))
                continue;
            tc_scene_handle rt_scene = tc_render_target_get_scene(rt);
            if (tc_scene_handle_eq(rt_scene, scene)) {
                to_free.push_back(rt);
            }
        }
        for (tc_render_target_handle rt : to_free) {
            unregister_managed_render_target(rt);
            render_states_->remove_render_target_state(rt);
            tc_pipeline_handle pipeline = tc_render_target_get_pipeline(rt);
            if (tc_pipeline_handle_valid(pipeline)) {
                tc_render_target_set_pipeline(rt, TC_PIPELINE_HANDLE_INVALID);
                tc_pipeline_destroy(pipeline);
            }
            tc_render_target_free(rt);
        }
    }

    bool RenderingManager::apply_scene_pipelines(tc_scene_handle scene,
                                                 const std::vector<tc_viewport_handle>& viewports) {
        if (!tc_scene_can_attach(scene)) {
            tc_log_error("[RenderingManager] cannot apply pipelines to an unavailable scene");
            return false;
        }
        // Build viewport lookup by name
        std::unordered_map<std::string, tc_viewport_handle> viewport_by_name;
        for (tc_viewport_handle vp : viewports) {
            const char* name = tc_viewport_get_name(vp);
            if (name && name[0] != '\0') {
                viewport_by_name[name] = vp;
            }
        }
        for (tc_viewport_handle vp : topology_.viewports(scene)) {
            const char* name = tc_viewport_get_name(vp);
            if (name && name[0] != '\0' && viewport_by_name.find(name) == viewport_by_name.end()) {
                viewport_by_name[name] = vp;
            }
        }

        struct PipelineViewportAssignment {
            tc_viewport_handle viewport;
            std::string pipeline_name;
        };
        std::vector<PipelineViewportAssignment> assignments;

        // Validate every pipeline target before installing live topology or
        // emitting lifecycle callbacks.
        tc_scene_render_mount* mount = tc_scene_render_mount_get(scene);
        size_t template_count = mount ? mount->pipeline_template_count : 0;
        for (size_t i = 0; i < template_count; i++) {
            const tc_pipeline_template* pipeline_template = tc_pipeline_template_get(mount->pipeline_templates[i]);
            if (!pipeline_template) {
                tc_log(TC_LOG_ERROR, "[RenderingManager] Scene contains a stale pipeline template handle");
                return false;
            }

            std::string pipeline_name = pipeline_template->header.name;
            std::vector<std::string> targets;
            for (uint32_t target_index = 0; target_index < pipeline_template->target_count; ++target_index) {
                const char* viewport_name = pipeline_template->targets[target_index].viewport_name;
                if (!viewport_name || !viewport_name[0])
                    continue;
                if (std::find(targets.begin(), targets.end(), viewport_name) == targets.end()) {
                    targets.emplace_back(viewport_name);
                }
            }

            for (const std::string& vp_name : targets) {
                auto it = viewport_by_name.find(vp_name);
                if (it == viewport_by_name.end()) {
                    tc_log(TC_LOG_ERROR,
                           "[RenderingManager] Scene pipeline '%s' targets viewport '%s' but not found",
                           pipeline_name.c_str(),
                           vp_name.c_str());
                    return false;
                }
                assignments.push_back(PipelineViewportAssignment{it->second, pipeline_name});
            }
        }

        if (!topology_.attach_scene(scene)) {
            return false;
        }
        for (const PipelineViewportAssignment& assignment : assignments) {
            tc_viewport_set_managed_by(assignment.viewport, assignment.pipeline_name.c_str());
        }
        return true;
    }

    // ============================================================================
    // Viewport State Management
    // ============================================================================

    ViewportRenderState* RenderingManager::get_viewport_state(tc_viewport_handle viewport) {
        return render_states_->get_viewport_state(viewport);
    }

    ViewportRenderState* RenderingManager::get_or_create_viewport_state(tc_viewport_handle viewport) {
        return render_states_->get_or_create_viewport_state(viewport);
    }

    void RenderingManager::remove_viewport_state(tc_viewport_handle viewport) {
        render_states_->remove_viewport_state(viewport);
    }

    // ============================================================================
    // Render Target State
    // ============================================================================

    ViewportRenderState* RenderingManager::get_render_target_state(tc_render_target_handle rt) {
        return render_states_->get_render_target_state(rt);
    }

    ViewportRenderState* RenderingManager::get_or_create_render_target_state(tc_render_target_handle rt) {
        return render_states_->get_or_create_render_target_state(rt);
    }

    // ============================================================================
    // Managed Render Target Management
    // ============================================================================

    void RenderingManager::register_managed_render_target(tc_render_target_handle rt) {
        topology_.register_render_target(rt);
    }

    void RenderingManager::unregister_managed_render_target(tc_render_target_handle rt) {
        topology_.unregister_render_target(rt);
    }

    // ============================================================================
    // Rendering - Offscreen-First Model
    // ============================================================================

    void RenderingManager::render_all(bool present) {
        if (!render_engine()) {
            tc_log(TC_LOG_WARN, "[RenderingManager] render_all: no render engine");
            return;
        }
        render_planned_outputs(TC_DISPLAY_HANDLE_INVALID, present);
    }

    void RenderingManager::render_pending(bool force) {
        if (!render_engine()) {
            tc_log(TC_LOG_WARN, "[RenderingManager] render_pending: no render engine");
            return;
        }
        const rendering_manager_detail::OffscreenRenderCacheOptions cache{
            force, [](tc_render_target_handle target) {
                return tc_texture_is_valid(tc_render_target_get_color_texture(target));
            }};
        const tc::ProfilerScope scope("Render pending outputs");
        render_planned_outputs(TC_DISPLAY_HANDLE_INVALID, true, TC_RENDER_TARGET_HANDLE_INVALID, &cache);
    }

    bool RenderingManager::has_cached_presentation(tc_display_handle display) const {
        return presentation_cache_->matches(*offscreen_planner_, display);
    }

    void RenderingManager::render_all_offscreen() {
        render_all(false);
    }

    void RenderingManager::render_display(tc_display_handle display) {
        if (!tc_display_alive(display))
            return;
        if (!tc_display_get_enabled(display))
            return;

        tc_render_surface* surface = tc_display_get_surface(display);
        if (!surface) {
            tc_log(TC_LOG_WARN, "[RenderingManager] render_display: surface is null");
            return;
        }

        int width = 0;
        int height = 0;
        tc_render_surface_get_size(surface, &width, &height);
        if (width <= 0 || height <= 0) {
            return;
        }

        RenderEngine* engine = render_engine();
        if (!engine) {
            tc_log(TC_LOG_WARN, "[RenderingManager] render_display: no render engine");
            return;
        }

        render_planned_outputs(display, true);
    }

    void RenderingManager::render_planned_outputs(tc_display_handle only_display, bool present,
                                                  tc_render_target_handle requested_target,
                                                  const rendering_manager_detail::OffscreenRenderCacheOptions* cache) {
        if (!cache)
            offscreen_planner_->invalidate_outputs();
        std::vector<RenderExecutionTargetId> requested_targets;
        for (const RenderExecutionObserver* observer : render_execution_observers_) {
            if (observer)
                observer->collect_render_demands(requested_targets);
        }
        if (tc_render_target_handle_valid(requested_target)) {
            requested_targets.push_back({
                RenderExecutionTargetKind::RenderTarget,
                TC_VIEWPORT_HANDLE_INVALID,
                requested_target,
            });
        }
        std::vector<rendering_manager_detail::OffscreenRenderDemand> demands;
        demands.reserve(requested_targets.size());
        for (const RenderExecutionTargetId& target : requested_targets) {
            demands.push_back({target.viewport, target.render_target});
        }
        rendering_manager_detail::update_viewport_rects(topology_, only_display, demands.data(), demands.size());
        rendering_manager_detail::sync_viewport_render_target_resolutions(
            topology_, only_display, demands.data(), demands.size());
        struct PreparedOutput {
            const rendering_manager_detail::OffscreenRenderJob* job;
            tc_render_target_handle target;
            tc_viewport_handle viewport;
            std::unordered_map<std::string, RenderTargetContext> contexts;
            SceneInternalEntityMap internal_entities;
            std::string default_context;
        };
        struct PlannedRenderContext {
            struct CompletedCapture {
                RenderExecutionInfo execution;
                std::vector<FrameGraphCaptureRequest*> requests;
            };
            RenderingManager* manager;
            std::vector<tc_scene_handle> prepared_scenes;
            std::vector<std::unique_ptr<PreparedOutput>> outputs;
            tgfx::RenderContextFrameScope backend_frame;
            std::vector<CompletedCapture> completed_captures;

            RenderExecutionInfo describe(const rendering_manager_detail::OffscreenRenderJob* job) const {
                RenderExecutionInfo execution{.scene = job->scene, .pipeline = job->pipeline, .targets = {}};
                for (const auto& output : outputs) {
                    if (output->job != job)
                        continue;
                    execution.targets.push_back({tc_viewport_handle_valid(output->viewport)
                                                     ? RenderExecutionTargetKind::Viewport
                                                     : RenderExecutionTargetKind::RenderTarget,
                                                 output->viewport, output->target});
                }
                return execution;
            }

            void finish_captures(bool submitted) {
                for (auto& capture : completed_captures) {
                    if (!submitted) {
                        for (auto* request : capture.requests) {
                            request->status = FrameGraphCaptureRequestStatus::ResourceUnavailable;
                            if (request->capture)
                                request->capture->reset_capture();
                            if (request->depth_capture)
                                request->depth_capture->reset_capture();
                        }
                    }
                    manager->finish_render_execution(capture.execution, capture.requests);
                }
            }
        } planned_context{this, {}, {}, {}, {}};

        const auto execute_offscreen_jobs = [&] {
            offscreen_planner_->execute(
            topology_,
            only_display,
            [](void* user_data, const rendering_manager_detail::OffscreenRenderJob* job,
               const rendering_manager_detail::OffscreenRenderExecution& execution) {
                PlannedRenderContext* planned = static_cast<PlannedRenderContext*>(user_data);
                RenderingManager* manager = planned->manager;
                std::unordered_map<std::string, RenderTargetContext> contexts;
                SceneInternalEntityMap internal_entities;
                std::string default_context;
                for (auto& prepared : planned->outputs) {
                    if (prepared->job != job)
                        continue;
                    // Views/providers were prepared before graph traversal. GPU
                    // bindings are resolved now, after dependency producers ran.
                    rendering_manager_detail::RenderTargetContextBuildRequest request{
                        *manager, manager->render_engine(), prepared->target, prepared->default_context,
                        TC_ENTITY_HANDLE_INVALID, tc_render_target_get_width(prepared->target),
                        tc_render_target_get_height(prepared->target), manager->topology_.managed_render_targets(),
                        manager->render_target_context_providers_, manager->missing_render_target_provider_warnings_,
                        prepared->contexts, prepared->internal_entities, prepared->default_context, true,
                        &execution.schedule};
                    if (!rendering_manager_detail::bind_render_target_context_resources(request))
                        return false;
                    if (tc_render_target_get_kind(prepared->target) == TC_RENDER_TARGET_TEXTURE_2D &&
                        std::any_of(prepared->contexts.begin(), prepared->contexts.end(), [](const auto& entry) {
                            return !entry.second.output_color.texture || !entry.second.output_depth_tex;
                        })) {
                        tc_log(TC_LOG_ERROR, "[RenderingManager] could not allocate attachments for target '%s'",
                               tc_render_target_get_name(prepared->target));
                        return false;
                    }
                    contexts.merge(prepared->contexts);
                    internal_entities.merge(prepared->internal_entities);
                    if (!prepared->contexts.empty()) {
                        tc_log(TC_LOG_ERROR, "[RenderingManager] duplicate prepared context name in render job");
                        return false;
                    }
                    if (default_context.empty())
                        default_context = prepared->default_context;
                }
                if (contexts.empty())
                    return false;
                const auto lights = manager->collect_lights(job->scene);
                RenderPipeline pipeline(job->pipeline);
                return termin::render_scene_pipeline_offscreen(*manager->render_engine(), pipeline, job->scene, contexts,
                    internal_entities, lights, default_context, execution.captures, &manager->static_mesh_batches_,
                    &execution.schedule, &planned->backend_frame, &execution.materials, &manager->view_lights_);
            },
            &planned_context,
            nullptr,
            nullptr,
            demands.data(),
            demands.size(),
            [](void* user_data, const rendering_manager_detail::OffscreenRenderJob* job,
               tc_render_target_handle output, tc_material_sink* sink) {
                auto& planned = *static_cast<PlannedRenderContext*>(user_data);
                auto& manager = *planned.manager;
                const bool prepared = std::any_of(planned.prepared_scenes.begin(), planned.prepared_scenes.end(),
                    [job](tc_scene_handle scene) { return tc_scene_handle_eq(scene, job->scene); });
                if (!prepared && tc_scene_handle_valid(job->scene)) {
                    const tc::ProfilerScope scope("Scene render prepare");
                    RenderPrepareContext context(job->scene, manager.topology_.render_targets(job->scene));
                    tc_scene_render_mount_prepare(job->scene,
                        reinterpret_cast<const tc_render_prepare_context*>(&context));
                    planned.prepared_scenes.push_back(job->scene);
                }
                auto prepared_output = std::make_unique<PreparedOutput>();
                prepared_output->job = job;
                prepared_output->target = output;
                prepared_output->viewport = job->viewport;
                if (job->kind == rendering_manager_detail::OffscreenRenderJobKind::ScenePipeline) {
                    for (size_t i = 0; i < manager.topology_.pipeline_target_count(job->scene, job->pipeline); ++i) {
                        const auto viewport = manager.topology_.pipeline_target_viewport_at(job->scene, job->pipeline, i);
                        if (tc_viewport_handle_valid(viewport) &&
                            tc_render_target_handle_eq(tc_viewport_get_render_target(viewport), output))
                            prepared_output->viewport = viewport;
                    }
                }
                const auto viewport = prepared_output->viewport;
                const char* name = tc_viewport_handle_valid(viewport) ? tc_viewport_get_name(viewport)
                                                                     : tc_render_target_get_name(output);
                const std::string base_name = name ? name : "";
                const auto internal = tc_viewport_handle_valid(viewport) ? tc_viewport_get_internal_entities(viewport)
                                                                        : TC_ENTITY_HANDLE_INVALID;
                rendering_manager_detail::RenderTargetContextBuildRequest build_request{
                    manager, manager.render_engine(), output, base_name, internal,
                    tc_render_target_get_width(output), tc_render_target_get_height(output),
                    manager.topology_.managed_render_targets(), manager.render_target_context_providers_,
                    manager.missing_render_target_provider_warnings_, prepared_output->contexts,
                    prepared_output->internal_entities, prepared_output->default_context, false};
                if (!rendering_manager_detail::build_render_target_contexts(build_request) ||
                    prepared_output->contexts.empty()) {
                    // A target with no usable view has no execution/geometry.
                    return true;
                }
                const TcSceneRef scene(job->scene);
                bool ok = true;
                for (const auto& [context_name, target] : prepared_output->contexts) {
                    RenderSceneItemCollectRequest request;
                    request.scene = job->scene;
                    request.flags = TC_RENDER_ITEM_COLLECT_FLAG_ALLOW_MISSING_MATERIAL_PHASE;
                    request.layer_mask = target.layer_mask;
                    request.render_category_mask = target.render_category_mask;
                    request.camera = target.view.primary_view();
                    request.scene_context = &scene;
                    request.debug_pass_name = context_name.c_str();
                    if (!collect_scene_materials(request, *sink))
                        ok = false;
                }
                planned.outputs.push_back(std::move(prepared_output));
                return ok;
            },
            &planned_context,
            cache,
            {
                [](void* data, const rendering_manager_detail::OffscreenRenderJob* job,
                   std::vector<FrameGraphCaptureRequest*>& captures) {
                    auto& planned = *static_cast<PlannedRenderContext*>(data);
                    if (!planned.manager->render_execution_observers_.empty())
                        captures = planned.manager->prepare_render_execution(planned.describe(job));
                },
                [](void* data, const rendering_manager_detail::OffscreenRenderJob* job,
                   const std::vector<FrameGraphCaptureRequest*>& captures) {
                    auto& planned = *static_cast<PlannedRenderContext*>(data);
                    planned.completed_captures.push_back({planned.describe(job), captures});
                },
            });
        };
        try {
            auto& frame = planned_context.backend_frame;
            const tc::ProfilerScope batch("Offscreen backend batch");
            {
                const tc::ProfilerScope scope("RenderAll Offscreen");
                execute_offscreen_jobs();
            }
            if (present) {
                // Vulkan records composition at the end of this command list.
                // Other backends composite directly from submitted outputs.
                auto* device = render_engine()->tgfx2_device();
                if (device && device->backend_type() != tgfx::BackendType::Vulkan)
                    frame.finish();
                const tc::ProfilerScope scope("RenderAll Present");
                if (tc_display_handle_valid(only_display))
                    presentation_cache_->present(*this, only_display, frame);
                else
                    presentation_cache_->present_all(*this, *offscreen_planner_, frame, cache);
            }
            frame.finish();
        } catch (...) {
            tc_log(TC_LOG_ERROR, "[RenderingManager] offscreen backend batch failed");
            offscreen_planner_->invalidate_outputs();
            presentation_cache_->clear();
            planned_context.finish_captures(false);
            throw;
        }
        planned_context.finish_captures(true);
    }

    void RenderingManager::render_render_target_tree_offscreen(tc_render_target_handle rt) {
        if (!tc_render_target_alive(rt) || !tc_render_target_get_enabled(rt)) {
            tc_log(TC_LOG_ERROR, "[RenderingManager] render_render_target_tree_offscreen: invalid or disabled target");
            return;
        }

        render_planned_outputs(TC_DISPLAY_HANDLE_INVALID, false, rt);
    }

    void RenderingManager::render_scene_pipeline_offscreen(tc_scene_handle scene, tc_pipeline_handle pipeline) {
        if (!tc_scene_can_attach(scene) || !tc_pipeline_handle_valid(pipeline)) {
            return;
        }

        const size_t target_count = topology_.pipeline_target_count(scene, pipeline);
        if (target_count == 0) {
            return;
        }

        // Collect render target contexts.
        std::unordered_map<std::string, RenderTargetContext> contexts;
        SceneInternalEntityMap internal_entities_by_context;
        std::string first_viewport_name;
        RenderExecutionInfo execution{
            .scene = scene,
            .pipeline = pipeline,
            .targets = {},
        };

        for (size_t target_index = 0; target_index < target_count; ++target_index) {
            tc_viewport_handle viewport = topology_.pipeline_target_viewport_at(scene, pipeline, target_index);
            const char* vp_name = tc_viewport_handle_valid(viewport) ? tc_viewport_get_name(viewport) : nullptr;
            if (!tc_viewport_handle_valid(viewport)) {
                tc_log(TC_LOG_ERROR,
                       "[RenderingManager] Scene pipeline [%u:%u] target viewport %zu NOT FOUND",
                       pipeline.index,
                       pipeline.generation,
                       target_index);
                continue;
            }
            tc_render_target_handle rt = tc_viewport_get_render_target(viewport);
            if (!tc_render_target_handle_valid(rt)) {
                tc_log(TC_LOG_WARN,
                       "[RenderingManager] Viewport '%s' has no render target",
                       vp_name ? vp_name : "<unnamed>");
                continue;
            }
            if (!tc_render_target_get_enabled(rt)) {
                continue;
            }

            execution.targets.push_back(RenderExecutionTargetId{
                .kind = RenderExecutionTargetKind::Viewport,
                .viewport = viewport,
                .render_target = rt,
            });

            const int rw = tc_render_target_get_width(rt);
            const int rh = tc_render_target_get_height(rt);
            if (tc_render_target_get_kind(rt) == TC_RENDER_TARGET_TEXTURE_2D && (rw <= 0 || rh <= 0)) {
                tc_log(TC_LOG_WARN,
                       "[RenderingManager] Scene pipeline [%u:%u] target '%s' has invalid RT size %dx%d",
                       pipeline.index,
                       pipeline.generation,
                       vp_name ? vp_name : "<unnamed>",
                       rw,
                       rh);
                continue;
            }

            std::string default_context;
            if (build_render_target_contexts(rt,
                                             vp_name ? vp_name : "",
                                             tc_viewport_get_internal_entities(viewport),
                                             rw,
                                             rh,
                                             contexts,
                                             internal_entities_by_context,
                                             default_context)) {
                if (first_viewport_name.empty()) {
                    first_viewport_name = default_context.empty() ? (vp_name ? vp_name : "") : default_context;
                }
            }
        }

        if (contexts.empty()) {
            return;
        }

        // Collect lights
        std::vector<Light> lights = collect_lights(scene);

        // Execute pipeline for all contexts
        RenderEngine* engine = render_engine();
        RenderPipeline pipeline_wrapper(pipeline);
        const std::vector<FrameGraphCaptureRequest*> capture_requests = prepare_render_execution(execution);
        termin::render_scene_pipeline_offscreen(*engine,
                                                pipeline_wrapper,
                                                scene,
                                                contexts,
                                                internal_entities_by_context,
                                                lights,
                                                first_viewport_name,
                                                capture_requests, &static_mesh_batches_,
                                                nullptr, nullptr, nullptr, &view_lights_);
        finish_render_execution(execution, capture_requests);
    }

    bool RenderingManager::build_render_target_contexts(
        tc_render_target_handle rt,
        const std::string& base_context_name,
        tc_entity_handle internal_entities,
        int render_width,
        int render_height,
        std::unordered_map<std::string, RenderTargetContext>& contexts,
        std::unordered_map<std::string, tc_entity_handle>& internal_entities_by_context,
        std::string& default_context_name) {
        const tc::ProfilerScope scope("Build render target contexts");
        rendering_manager_detail::RenderTargetContextBuildRequest request{*this,
                                                                          render_engine(),
                                                                          rt,
                                                                          base_context_name,
                                                                          internal_entities,
                                                                          render_width,
                                                                          render_height,
                                                                          topology_.managed_render_targets(),
                                                                          render_target_context_providers_,
                                                                          missing_render_target_provider_warnings_,
                                                                          contexts,
                                                                          internal_entities_by_context,
                                                                          default_context_name};
        return rendering_manager_detail::build_render_target_contexts(request);
    }

    void RenderingManager::render_viewport_offscreen(tc_viewport_handle viewport) {
        const char* vp_name = tc_viewport_get_name(viewport);

        if (!tc_viewport_handle_valid(viewport)) {
            tc_log(TC_LOG_WARN,
                   "[RenderingManager] render_viewport_offscreen('%s'): invalid viewport",
                   vp_name ? vp_name : "(null)");
            return;
        }

        tc_render_target_handle rt = tc_viewport_get_render_target(viewport);
        if (!tc_render_target_handle_valid(rt)) {
            return;
        }
        if (!tc_render_target_get_enabled(rt)) {
            return;
        }

        tc_scene_handle scene = tc_viewport_get_scene(viewport);
        tc_pipeline_handle pipeline = tc_render_target_get_pipeline(rt);

        if (!tc_scene_handle_valid(scene)) {
            return;
        }
        if (!tc_pipeline_handle_valid(pipeline)) {
            return;
        }

        // Wrap pipeline handle
        RenderPipeline render_pipeline(pipeline);

        const int rw = tc_render_target_get_width(rt);
        const int rh = tc_render_target_get_height(rt);
        if (tc_render_target_get_kind(rt) == TC_RENDER_TARGET_TEXTURE_2D && (rw <= 0 || rh <= 0)) {
            tc_log(TC_LOG_WARN,
                   "[RenderingManager] viewport '%s' target has invalid RT size %dx%d",
                   vp_name ? vp_name : "<unnamed>",
                   rw,
                   rh);
            return;
        }

        // Collect lights
        std::vector<Light> lights = collect_lights(scene);

        // Build one or more render target contexts and run scene pipeline.
        tc_entity_handle internal_entities = tc_viewport_get_internal_entities(viewport);
        std::unordered_map<std::string, RenderTargetContext> contexts;
        SceneInternalEntityMap internal_entities_by_context;
        std::string default_context;
        if (!build_render_target_contexts(rt,
                                          vp_name ? vp_name : "",
                                          internal_entities,
                                          rw,
                                          rh,
                                          contexts,
                                          internal_entities_by_context,
                                          default_context)) {
            return;
        }

        RenderEngine* engine = render_engine();
        const RenderExecutionInfo execution{
            .scene = scene,
            .pipeline = pipeline,
            .targets = {RenderExecutionTargetId{
                .kind = RenderExecutionTargetKind::Viewport,
                .viewport = viewport,
                .render_target = rt,
            }},
        };
        const std::vector<FrameGraphCaptureRequest*> capture_requests = prepare_render_execution(execution);
        termin::render_scene_pipeline_offscreen(*engine,
                                                render_pipeline,
                                                scene,
                                                contexts,
                                                internal_entities_by_context,
                                                lights,
                                                default_context,
                                                capture_requests, &static_mesh_batches_,
                                                nullptr, nullptr, nullptr, &view_lights_);
        finish_render_execution(execution, capture_requests);
    }

    void RenderingManager::sync_viewport_resolutions() {
        rendering_manager_detail::sync_viewport_render_target_resolutions(topology_);
    }

    void RenderingManager::render_render_target_offscreen(tc_render_target_handle rt) {
        offscreen_planner_->invalidate_outputs();
        if (!tc_render_target_handle_valid(rt))
            return;
        if (!tc_render_target_get_enabled(rt))
            return;

        const char* rt_name = tc_render_target_get_name(rt);

        tc_scene_handle scene = tc_render_target_get_scene(rt);
        tc_pipeline_handle pipeline = tc_render_target_get_pipeline(rt);

        if (!tc_scene_handle_valid(scene)) {
            tc_log(TC_LOG_WARN, "[RenderingManager] RT '%s': no scene", rt_name ? rt_name : "?");
            return;
        }
        if (!tc_pipeline_handle_valid(pipeline)) {
            return;
        }

        int w = tc_render_target_get_width(rt);
        int h = tc_render_target_get_height(rt);
        if (tc_render_target_get_kind(rt) == TC_RENDER_TARGET_TEXTURE_2D && (w <= 0 || h <= 0)) {
            tc_log(TC_LOG_WARN, "[RenderingManager] RT '%s': invalid size %dx%d", rt_name ? rt_name : "?", w, h);
            return;
        }

        RenderPipeline render_pipeline(pipeline);

        std::vector<Light> lights = collect_lights(scene);

        std::string name = rt_name ? rt_name : "";
        std::unordered_map<std::string, RenderTargetContext> contexts;
        SceneInternalEntityMap internal_entities_by_context;
        std::string default_context;
        RenderEngine* engine = render_engine();
        rendering_manager_detail::RenderTargetContextBuildRequest request{
            *this, engine, rt, name, TC_ENTITY_HANDLE_INVALID, w, h, topology_.managed_render_targets(),
            render_target_context_providers_, missing_render_target_provider_warnings_, contexts,
            internal_entities_by_context, default_context, false};
        if (!rendering_manager_detail::build_render_target_contexts(request)) {
            return;
        }

        const RenderExecutionInfo execution{
            .scene = scene,
            .pipeline = pipeline,
            .targets = {RenderExecutionTargetId{
                .kind = RenderExecutionTargetKind::RenderTarget,
                .viewport = TC_VIEWPORT_HANDLE_INVALID,
                .render_target = rt,
            }},
        };
        const std::vector<FrameGraphCaptureRequest*> capture_requests = prepare_render_execution(execution);
        tc_frame_graph* graph = tc_pipeline_get_frame_graph(pipeline);
        if (!graph || tc_frame_graph_get_error(graph) != TC_FG_OK) {
            const char* error = graph ? tc_frame_graph_get_error_message(graph) : "unavailable";
            tc_log(TC_LOG_ERROR, "[RenderingManager] frame graph for '%s': %s", name.c_str(), error);
            finish_render_execution(execution, capture_requests);
            return;
        }
        const FrameGraphSchedule schedule = select_frame_graph_schedule(render_pipeline, graph, capture_requests);
        request.schedule = &schedule;
        if (schedule.valid && rendering_manager_detail::bind_render_target_context_resources(request)) {
            tgfx::RenderContextFrameScope backend_frame;
            termin::render_scene_pipeline_offscreen(*engine, render_pipeline, scene, contexts,
                internal_entities_by_context, lights, default_context, capture_requests, &static_mesh_batches_,
                &schedule, &backend_frame, nullptr, &view_lights_);
            backend_frame.finish();
        }
        finish_render_execution(execution, capture_requests);
    }

    void RenderingManager::present_all() {
        tgfx::RenderContextFrameScope frame;
        presentation_cache_->present_all(*this, *offscreen_planner_, frame);
        frame.finish();
    }

    void RenderingManager::present_display(tc_display_handle display) {
        tgfx::RenderContextFrameScope frame;
        presentation_cache_->present(*this, display, frame);
        frame.finish();
    }

    // ============================================================================
    // Scene Pipeline Management
    // ============================================================================

    void RenderingManager::attach_scene(tc_scene_handle scene) {
        if (!topology_.attach_scene(scene)) {
            tc_log(TC_LOG_ERROR, "[RenderingManager] Failed to attach scene pipeline topology");
        }
    }

    void RenderingManager::detach_scene(tc_scene_handle scene) {
        static_mesh_batches_.clear_scene(scene);
        view_lights_.clear_scene((uint64_t(scene.index) << 32) | scene.generation);
        if (!tc_scene_handle_valid(scene))
            return;
        topology_.detach_scene(scene);
    }

    tc_pipeline_handle RenderingManager::get_scene_pipeline(tc_scene_handle scene, const std::string& name) const {
        return topology_.get_pipeline(scene, name);
    }

    tc_pipeline_handle RenderingManager::get_scene_pipeline(const std::string& name) const {
        for (tc_scene_handle scene : topology_.attached_scenes()) {
            tc_pipeline_handle pipeline = topology_.get_pipeline(scene, name);
            if (tc_pipeline_handle_valid(pipeline))
                return pipeline;
        }
        tc_log(TC_LOG_WARN, "[RenderingManager] get_scene_pipeline NOT FOUND: '%s'", name.c_str());
        return TC_PIPELINE_HANDLE_INVALID;
    }

    void RenderingManager::set_pipeline_targets(const std::string& pipeline_name,
                                                const std::vector<std::string>& targets) {
        tc_log(TC_LOG_ERROR,
               "[RenderingManager] set_pipeline_targets('%s') requires a scene-qualified API",
               pipeline_name.c_str());
        (void)targets;
    }

    const std::vector<std::string>& RenderingManager::get_pipeline_targets(const std::string& pipeline_name) const {
        tc_log(TC_LOG_ERROR,
               "[RenderingManager] get_pipeline_targets('%s') requires a scene-qualified API",
               pipeline_name.c_str());
        static const std::vector<std::string> empty;
        return empty;
    }

    std::vector<std::string> RenderingManager::get_pipeline_names(tc_scene_handle scene) const {
        return topology_.get_pipeline_names(scene);
    }

    void RenderingManager::clear_scene_pipelines(tc_scene_handle scene) {
        topology_.clear_scene_pipelines(scene);
    }

    void RenderingManager::clear_all_scene_pipelines() {
        topology_.clear_all();
    }

    // ============================================================================
    // Shutdown
    // ============================================================================

    void RenderingManager::shutdown() {
        offscreen_planner_->invalidate_outputs();
        presentation_cache_->clear();
        if (render_states_) {
            render_states_->clear_all();
        }

        // Clear engine-owned topology after hosts have detached live targets.
        clear_all_scene_pipelines();

        if (display_registry_) {
            display_registry_->clear();
        }

        // Clear callbacks
        display_factory_ = nullptr;
        pipeline_factory_ = nullptr;
        display_removed_callback_ = nullptr;

        // Release owned render engine
        owned_render_engine_.reset();
        render_engine_ = nullptr;
    }

    // ============================================================================
    // Helpers
    // ============================================================================

    std::vector<Light> RenderingManager::collect_lights(tc_scene_handle scene) {
        const tc::ProfilerScope scope("Collect scene lights");
        return rendering_manager_detail::collect_lights(scene);
    }

} // namespace termin
