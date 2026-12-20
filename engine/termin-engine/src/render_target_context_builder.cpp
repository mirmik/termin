#include "render_target_context_builder.hpp"

#include "pipeline_texture_ref.hpp"
#include "rendering_manager_utils.hpp"
#include "termin/render/camera_capability.hpp"
#include "termin/render/frame_graph_schedule.hpp"
#include "termin/render/render_camera.hpp"

#include <algorithm>
#include <string>
#include <unordered_set>
#include <utility>
#include <vector>

#include <tgfx2/i_render_device.hpp>

extern "C" {
#include "core/tc_scene.h"
#include "render/tc_render_target.h"
#include "tgfx/resources/tc_texture_registry.h"
#include <tcbase/tc_log.h>
}

namespace termin::rendering_manager_detail {

    static uint64_t render_target_key(tc_render_target_handle h) {
        return (static_cast<uint64_t>(h.index) << 32) | h.generation;
    }

    static uint64_t effective_layer_mask(uint64_t camera_mask, tc_render_target_handle rt) {
        uint64_t target_mask =
            tc_render_target_handle_valid(rt) ? tc_render_target_get_layer_mask(rt) : 0xFFFFFFFFFFFFFFFFULL;
        return camera_mask & target_mask;
    }

    static void fill_render_target_clear_settings(RenderTargetContext& ctx, tc_render_target_handle rt) {
        if (!tc_render_target_handle_valid(rt))
            return;
        ctx.clear_color_enabled = tc_render_target_get_clear_color_enabled(rt);
        tc_linear_color clear_color{};
        tc_render_target_get_clear_linear_color(rt, &clear_color);
        ctx.clear_linear_color = {clear_color.r, clear_color.g, clear_color.b, clear_color.a};
        ctx.clear_depth_enabled = tc_render_target_get_clear_depth_enabled(rt);
        ctx.clear_depth = tc_render_target_get_clear_depth_value(rt);
    }

    static tgfx::TextureHandle bind_texture(RenderTargetContext& ctx, tgfx::IRenderDevice& device,
                                             tc_texture_handle handle) {
        if (tc_texture_handle_is_invalid(handle))
            return {};
        // A named input may also be exposed as a material source. Both must
        // reference the same image even if a reload intervenes during binding.
        for (const auto& version : ctx.texture_versions) {
            if (version->pool_index == handle.index && version->pool_generation == handle.generation)
                return device.ensure_tc_texture(version.get());
        }
        auto version = TcTextureRead::read_for_frame(handle);
        if (!version) {
            if (!tc_texture_is_valid(handle))
                tc_log_error("[RenderingManager] stale texture (%u,%u)", handle.index, handle.generation);
            return {};
        }
        const auto image = device.ensure_tc_texture(version.get());
        if (image)
            ctx.texture_versions.push_back(std::move(version));
        return image;
    }

    static tgfx::TextureHandle resolve_pipeline_texture_ref(RenderTargetContext& ctx, tgfx::IRenderDevice& device,
                                                            tc_scene_handle preferred_scene,
                                                            const std::vector<tc_render_target_handle>& render_targets,
                                                            const char* ref) {
        if (!ref || ref[0] == '\0') {
            return {};
        }

        PipelineTextureRef classified =
            classify_pipeline_texture_ref(ref, preferred_scene, render_targets.data(), render_targets.size());
        if (classified.kind == PipelineTextureRefKind::FileTexture) {
            const char* texture_name = classified.texture_name;
            tc_texture_handle tex = tc_texture_find(texture_name);
            if (tc_texture_handle_is_invalid(tex)) {
                tex = tc_texture_find_by_name(texture_name);
            }
            if (tc_texture_handle_is_invalid(tex)) {
                tc_log(TC_LOG_WARN, "[RenderingManager] pipeline texture ref '%s' not found", ref);
                return {};
            }
            return bind_texture(ctx, device, tex);
        }

        if (classified.kind == PipelineTextureRefKind::RenderTarget) {
            tc_render_target_ensure_textures(classified.render_target);
            return bind_texture(ctx, device, tc_render_target_get_color_texture(classified.render_target));
        }

        const char* texture_name = classified.texture_name;
        tc_texture_handle tex = tc_texture_find_by_name(texture_name);
        if (tc_texture_handle_is_invalid(tex)) {
            tex = tc_texture_find(texture_name);
        }
        if (tc_texture_handle_is_invalid(tex)) {
            tc_log(TC_LOG_WARN, "[RenderingManager] pipeline texture ref '%s' not found", ref);
            return {};
        }
        return bind_texture(ctx, device, tex);
    }

    static void fill_external_textures_from_render_target(RenderTargetContext& ctx,
                                                          tc_render_target_handle rt,
                                                          tgfx::IRenderDevice& device,
                                                          const std::vector<tc_render_target_handle>& render_targets,
                                                          const FrameGraphSchedule* schedule) {
        const tc_value* params = tc_render_target_get_pipeline_params(rt);
        if (!params || params->type != TC_VALUE_DICT) {
            return;
        }

        // An upload callback can replace the whole parameter dictionary, including
        // keys and values. Select all inputs before calling out to it.
        std::vector<std::pair<std::string, std::string>> inputs;
        for (size_t i = 0; i < params->data.dict.count; i++) {
            const char* slot = params->data.dict.entries[i].key;
            const tc_value* value = params->data.dict.entries[i].value;
            if (!slot || slot[0] == '\0' || !value || value->type != TC_VALUE_STRING || !value->data.s ||
                (schedule && !schedule->resources.contains(slot))) {
                continue;
            }
            inputs.emplace_back(slot, value->data.s);
        }
        const tc_scene_handle scene = tc_render_target_get_scene(rt);
        for (const auto& [slot, ref] : inputs) {
            tgfx::TextureHandle tex = resolve_pipeline_texture_ref(ctx, device, scene, render_targets, ref.c_str());
            if (tex) {
                ctx.external_textures[slot] = tex;
            }
        }
    }

    static void fill_material_texture_sources(RenderTargetContext& ctx,
                                              tc_scene_handle scene,
                                              tgfx::IRenderDevice& device,
                                              const std::vector<tc_render_target_handle>& render_targets) {
        // Device callbacks can rename targets or change the managed list.
        // Never keep a borrowed name or iterator across an upload.
        struct Source {
            std::string name;
            tc_texture_handle color;
            tc_texture_handle depth;
        };
        std::vector<Source> sources;
        for (tc_render_target_handle target : render_targets) {
            if (!tc_render_target_alive(target) || !tc_scene_handle_eq(tc_render_target_get_scene(target), scene))
                continue;
            const char* name = tc_render_target_get_name(target);
            if (!name || !name[0])
                continue;
            const auto color = tc_render_target_get_color_texture(target);
            const auto depth = tc_render_target_get_depth_texture(target);
            if (!tc_texture_handle_is_invalid(color) || !tc_texture_handle_is_invalid(depth))
                sources.push_back({name, color, depth});
        }
        for (const auto& [name, color_handle, depth_handle] : sources) {
            const tgfx::TextureHandle color = bind_texture(ctx, device, color_handle);
            if (color) {
                ctx.material_texture_sources.push_back({"render_target", name, "color", color});
            }
            const tgfx::TextureHandle depth = bind_texture(ctx, device, depth_handle);
            if (depth) {
                ctx.material_texture_sources.push_back({"render_target", name, "depth", depth});
            }
        }
    }

    static bool bind_resources(const RenderTargetContextBuildRequest& request, RenderTargetContext* single) {
        if (request.engine)
            request.engine->ensure_tgfx2();
        tgfx::IRenderDevice* device = request.engine ? request.engine->tgfx2_device() : nullptr;
        if (!device) {
            tc_log(TC_LOG_ERROR, "[RenderingManager] cannot bind target '%s': tgfx2 device unavailable",
                   tc_render_target_get_name(request.rt));
            return false;
        }
        const bool texture_target = tc_render_target_get_kind(request.rt) == TC_RENDER_TARGET_TEXTURE_2D;
        if (texture_target)
            tc_render_target_ensure_textures(request.rt);
        const auto bind = [&](RenderTargetContext& context) {
            if (texture_target) {
                context.output_color.texture = bind_texture(context, *device, tc_render_target_get_color_texture(request.rt));
                context.output_depth_tex = bind_texture(context, *device, tc_render_target_get_depth_texture(request.rt));
            }
            fill_external_textures_from_render_target(context, request.rt, *device, request.managed_render_targets,
                                                      request.schedule);
            context.material_texture_sources.clear();
            fill_material_texture_sources(context, tc_render_target_get_scene(request.rt), *device,
                                          request.managed_render_targets);
        };
        if (single) {
            bind(*single);
        } else {
            for (auto& [name, context] : request.contexts)
                bind(context);
        }
        return true;
    }

    bool build_render_target_contexts(const RenderTargetContextBuildRequest& request) {
        tc_render_target_handle rt = request.rt;
        if (!tc_render_target_handle_valid(rt)) {
            return false;
        }
        if (!tc_render_target_get_enabled(rt)) {
            return false;
        }

        const tc_render_target_kind kind = tc_render_target_get_kind(rt);
        if (kind != TC_RENDER_TARGET_TEXTURE_2D) {
            auto it = request.providers.find((int)kind);
            if (it == request.providers.end() || !it->second) {
                const char* rt_name = tc_render_target_get_name(rt);
                const uint64_t warning_key = render_target_key(rt);
                if (request.missing_provider_warnings.insert(warning_key).second) {
                    tc_log(TC_LOG_WARN,
                           "[RenderingManager] render target '%s' kind '%s' has no context provider",
                           rt_name ? rt_name : "(unnamed)",
                           tc_render_target_kind_to_string(kind));
                }
                return false;
            }
            std::unordered_set<std::string> existing_contexts;
            existing_contexts.reserve(request.contexts.size());
            for (const auto& [name, context] : request.contexts) {
                (void)context;
                existing_contexts.insert(name);
            }

            const bool ok = it->second(request.manager,
                                       rt,
                                       request.base_context_name,
                                       request.internal_entities,
                                       request.contexts,
                                       request.default_context_name);
            if (ok) {
                for (const auto& [name, context] : request.contexts) {
                    (void)context;
                    if (!existing_contexts.contains(name)) {
                        request.internal_entities_by_context[name] = request.internal_entities;
                    }
                }
            }
            if (ok && request.engine && request.bind_resources) {
                request.engine->ensure_tgfx2();
                tgfx::IRenderDevice* device = request.engine->tgfx2_device();
                if (!device) {
                    tc_log(TC_LOG_ERROR,
                           "[RenderingManager] special render target '%s' provider "
                           "returned contexts without a tgfx2 device",
                           tc_render_target_get_name(rt));
                    return false;
                }
                for (auto& [name, context] : request.contexts) {
                    if (existing_contexts.contains(name)) {
                        continue;
                    }
                    fill_external_textures_from_render_target(context, rt, *device, request.managed_render_targets,
                                                              request.schedule);
                    fill_material_texture_sources(context,
                                                  tc_render_target_get_scene(rt),
                                                  *device,
                                                  request.managed_render_targets);
                }
            }
            if (ok && request.default_context_name.empty() && !request.contexts.empty()) {
                request.default_context_name = request.contexts.begin()->first;
            }
            return ok;
        }

        const char* rt_name = tc_render_target_get_name(rt);
        tc_component* camera_comp = tc_render_target_get_camera(rt);
        if (!camera_comp) {
            return false;
        }

        if (request.render_width <= 0 || request.render_height <= 0) {
            tc_log(TC_LOG_WARN,
                   "[RenderingManager] RT '%s': invalid size %dx%d",
                   rt_name ? rt_name : "?",
                   request.render_width,
                   request.render_height);
            return false;
        }

        double aspect = static_cast<double>(request.render_width) / std::max(1, request.render_height);
        RenderCameraSnapshot camera_snapshot;
        if (!resolve_render_camera(camera_comp, aspect, camera_snapshot)) {
            tc_log(TC_LOG_WARN,
                   "[RenderingManager] render target '%s': no camera capability",
                   rt_name ? rt_name : "(null)");
            return false;
        }
        RenderCamera& render_camera = camera_snapshot.camera;
        const uint64_t camera_layer_mask = camera_snapshot.layer_mask;
        const uint64_t camera_render_category_mask = camera_snapshot.render_category_mask;

        const std::string context_name =
            request.base_context_name.empty() ? (rt_name ? rt_name : "") : request.base_context_name;

        RenderTargetContext ctx;
        ctx.name = context_name;
        ctx.view_id = render_target_key(rt) ^ (uint64_t(reinterpret_cast<uintptr_t>(camera_comp)) * 1099511628211ull);
        ctx.view.primary = render_camera;
        ctx.render_rect = {0, 0, request.render_width, request.render_height};
        ctx.layer_mask = effective_layer_mask(camera_layer_mask, rt);
        ctx.render_category_mask = camera_render_category_mask;
        ctx.output_depth_format = render_target_format_to_tgfx2(tc_render_target_get_depth_format(rt));
        fill_render_target_clear_settings(ctx, rt);
        // A multi-viewport request may already hold bound contexts from
        // earlier targets. Their images and named inputs belong to those views.
        if (request.bind_resources && !bind_resources(request, &ctx))
            return false;
        request.contexts[context_name] = std::move(ctx);
        request.internal_entities_by_context[context_name] = request.internal_entities;

        if (request.default_context_name.empty()) {
            request.default_context_name = context_name;
        }
        return true;
    }

    bool bind_render_target_context_resources(const RenderTargetContextBuildRequest& request) {
        return bind_resources(request, nullptr);
    }

} // namespace termin::rendering_manager_detail
