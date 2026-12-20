#include "termin/render/shadow_pass.hpp"
#include <termin/lighting/lighting_ubo.hpp>
#include <termin/render/view_lighting.hpp>
#include <termin/lighting/lighting_upload.hpp>
#include <termin/render/render_item_culling.hpp>
#include "termin/camera/camera_component.hpp"
#include <tcbase/tc_log.hpp>
#include <tgfx/tgfx_shader_handle.hpp>

#include "termin/render/frame_graph_capture.hpp"
#include "termin/render/frame_uniforms.hpp"
#include "termin/render/material_pipeline.hpp"
#include "termin/render/material_pipeline_shader_assembler.hpp"
#include "termin/render/render_item_submission.hpp"
#include "termin/render/render_task.hpp"
#include "termin/render/scene_render_services.hpp"
#include "termin/render/tgfx2_bridge.hpp"
#include "tgfx2/builtin_shader_sources.hpp"
#include "tgfx2/descriptors.hpp"
#include "tgfx2/enums.hpp"
#include "tgfx2/i_render_device.hpp"
#include "tgfx2/render_context.hpp"
#include "tgfx2/tc_shader_bridge.hpp"

extern "C" {
#include "core/tc_drawable_protocol.h"
#include "core/tc_scene_drawable.h"
#include "core/tc_scene_render_state.h"
#include "tc_profiler.h"
#include <tgfx/resources/tc_shader_registry.h>
}

#include <algorithm>
#include <array>
#include <bitset>
#include <cmath>
#include <cstdlib>
#include <cstring>
#include <set>
#include <span>
#include <string>

namespace termin {

    constexpr const char* SHADOW_ENGINE_SHADER_UUID = "termin-engine-shadow";
    constexpr const char* SHADOW_FOLIAGE_TRANSFORM_MODULE = "termin_shadow_foliage_transform";
    constexpr const char* SHADOW_OUTPUT_ADAPTER_MODULE = "termin_shadow_vertex_output_adapter";

    namespace {

        // PerFrame UBO (binding 0): view + projection. Uploaded ONCE per
        // cascade, bound as a regular uniform buffer. 128 bytes, std140
        // mat4-aligned.
        struct ShadowPerFrameStd140 {
            float u_view[16];
            float u_projection[16];
        };
        static_assert(sizeof(ShadowPerFrameStd140) == 128, "ShadowPerFrameStd140 must be 2 * mat4");

        // Draw-scope per-object model matrix. The shader resource layout maps it to
        // the backend-specific storage, while this pass binds by resource name.
        struct ShadowPushStd140 {
            float u_model[16];
        };
        static_assert(sizeof(ShadowPushStd140) == 64, "ShadowPushStd140 must be mat4");

        struct ShadowView {
            int light_index;
            const Light* light;
            int cascade_index;
            float near_plane, far_plane;
            Vec3 eye;
            Mat44f view, projection;
            std::vector<uint8_t> visible_items;
            RenderItemCullingCounters counters{};
        };

        struct ShadowTaskExtension final : RenderTaskExtension {
            ShadowPushStd140 draw_data{};
            bool cacheable = false;
        };

        RenderItemTaskPlanningContract
        shadow_task_planning_contract(const MaterialPipelinePassContract& shader_contract,
                                      const char* debug_pass_name) {
            RenderItemTaskPlanningContract contract{};
            contract.phase = TC_PHASE_SHADOW;
            contract.material_phase_policy = RenderItemMaterialPhasePolicy::Required;
            contract.provided_input_mask = render_item_task_input_bit(RenderItemTaskInput::DrawContext);
            contract.required_input_mask = render_item_task_input_bit(RenderItemTaskInput::DrawContext);
            contract.accepted_vertex_transform_kind_mask =
                render_item_vertex_transform_kind_bit(VertexTransformKind::StaticMesh) |
                render_item_vertex_transform_kind_bit(VertexTransformKind::SkinnedMesh) |
                render_item_vertex_transform_kind_bit(VertexTransformKind::FoliageShadow);
            contract.shader_contract = &shader_contract;
            contract.debug_pass_name = debug_pass_name;
            return contract;
        }

        bool plan_shadow_item_shader(const tc_render_item& item,
                                     const tc_material_phase* phase,
                                     tc_shader_handle base_shader,
                                     MaterialShaderVariantBatch& variants,
                                     const char* debug_pass_name,
                                     RenderTaskList& tasks) {
            auto contract = shadow_task_planning_contract(variants.contract(), debug_pass_name);
            contract.shader_variants = &variants;
            RenderItemTaskPlanningRequest request{};
            request.item = &item;
            request.material_phase = phase;
            request.candidate_shader = base_shader;
            request.contract = &contract;
            return plan_render_item_task(request, tasks).accepted();
        }

        MaterialFragmentInterface shadow_world_position_interface() {
            MaterialFragmentInterface interface;
            interface.semantics.push_back({"world_pos", MaterialPipelineValueType::Float3});
            return interface;
        }

        std::vector<MaterialPipelineResourceDecl> shadow_adapter_resources() {
            return {material_pipeline_abi_resource_decl(
                ShaderAbiResourceId::PerFrame, TC_SHADER_STAGE_VERTEX, MaterialPipelineResourceOwner::Pass)};
        }

        VertexOutputAdapter shadow_vertex_output_adapter() {
            VertexOutputAdapter adapter;
            adapter.debug_name = "shadow_clip_output";
            adapter.source_module = {SHADOW_OUTPUT_ADAPTER_MODULE,
                                     "builtin_shaders/termin_shadow_vertex_output_adapter.slang"};
            adapter.output_type_name = "VertexOutput";
            adapter.output_function = "termin_shadow_clip_output";
            adapter.consumed_world_semantics = shadow_world_position_interface();
            adapter.produced_output_semantics.semantics.push_back({"clip_position", MaterialPipelineValueType::Float4});
            adapter.resources = shadow_adapter_resources();
            return adapter;
        }

        void configure_shadow_foliage_provider(VertexTransformProvider& provider) {
            provider.kind = VertexTransformKind::FoliageShadow;
            std::erase_if(provider.resources, [](const MaterialPipelineResourceDecl& resource) {
                return resource.requirement.name == "per_frame";
            });
            provider.source_module = {SHADOW_FOLIAGE_TRANSFORM_MODULE,
                                      "builtin_shaders/termin_shadow_foliage_transform.slang"};
            provider.entry_input_declaration = R"(
struct VertexInput {
    float3 position : POSITION;
    uint instance_id : SV_InstanceID;
};)";
            provider.adapter_input_expression =
                "termin_shadow_foliage_world_position(input.position, input.instance_id)";
            provider.produced_world_semantics = shadow_world_position_interface();
        }

        MaterialPipelinePassContract shadow_material_pass_contract() {
            MaterialPipelinePassContract contract;
            contract.debug_name = "shadow";
            contract.required_material_fragment_input = MaterialFragmentInterface{};
            contract.vertex_output_adapter = shadow_vertex_output_adapter();

            contract.static_vertex_transform = material_pipeline_make_static_mesh_vertex_transform_provider(
                "static_shadow", MeshVertexTransformProfile::Position, "shadow_draw.u_model");
            contract.static_vertex_transform->resources.push_back(
                material_pipeline_draw_resource_decl("shadow_draw", TC_SHADER_STAGE_VERTEX, 64u));
            contract.skinned_vertex_transform = material_pipeline_make_skinned_mesh_vertex_transform_provider(
                "skinned_shadow", MeshVertexTransformProfile::Position, "shadow_draw.u_model");
            contract.skinned_vertex_transform->resources.push_back(
                material_pipeline_draw_resource_decl("shadow_draw", TC_SHADER_STAGE_VERTEX, 64u));
            contract.foliage_vertex_transform = material_pipeline_make_foliage_vertex_transform_provider(
                "foliage_shadow", MeshVertexTransformProfile::Position);
            configure_shadow_foliage_provider(*contract.foliage_vertex_transform);
            return contract;
        }

        tc_shader_handle register_modular_shadow_shader() {
            const std::string shadow_fragment_source =
                tgfx::load_builtin_shader_stage_source_from_catalog(SHADOW_ENGINE_SHADER_UUID, "fragment");
            if (shadow_fragment_source.empty()) {
                tc::Log::error("[ShadowPass] failed to load shadow fragment source '%s'", SHADOW_ENGINE_SHADER_UUID);
                return tc_shader_handle_invalid();
            }

            TcShaderCreateInfo fragment_create_info{};
            fragment_create_info.sources.fragment = shadow_fragment_source;
            fragment_create_info.sources.name = "ShadowEngineFragmentSource";
            fragment_create_info.sources.source_path = "builtin_shaders/termin-engine-shadow.slang";
            fragment_create_info.sources.fragment_entry = "fs_main";
            fragment_create_info.uuid = "termin-engine-shadow-fragment-source";
            fragment_create_info.language = TC_SHADER_LANGUAGE_SLANG;
            fragment_create_info.artifact_policy = TC_SHADER_ARTIFACT_REQUIRED;
            const auto desc = fragment_create_info.to_c_desc();
            const auto base = tc_shader_register_static_desc(&desc);
            if (tc_shader_handle_is_invalid(base)) {
                tc::Log::error("[ShadowPass] failed to register shadow fragment source");
                return tc_shader_handle_invalid();
            }

            MaterialShaderOverrideRequest request;
            request.original_shader = TcShader(base);
            request.pass_contract = shadow_material_pass_contract();
            request.debug_context = "ShadowPass";
            const TcShader shader = assemble_material_shader_override(request);
            if (!shader.is_valid() || !tc_shader_is_valid(shader.handle)) {
                tc::Log::error("[ShadowPass] failed to register modular shadow shader");
                return tc_shader_handle_invalid();
            }
            return shader.handle;
        }

    } // anonymous namespace

    // Compare the values actually sent to the depth pass. Never retain a
    // snapshot pointer or rely on a scene-wide revision (poses change it).
    struct ShadowPass::StaticCache {
        struct Projection {
            ShadowTile tile;
            float view[16], projection[16], slope;
            bool operator==(const Projection&) const = default;
        };
        struct Caster {
            uint32_t mesh, generation, version, buffer_version;
            size_t section;
            uint32_t shader, shader_generation, shader_version;
            tgfx::CullMode cull;
            float model[16];
            std::bitset<shadow_projection_limit> visible;
            bool operator==(const Caster&) const = default;
        };
        struct Key {
            tc_scene_handle scene{};
            int width = 0, height = 0;
            std::vector<Projection> projections;
            std::vector<Caster> casters;
            bool operator==(const Key& other) const {
                return tc_scene_handle_eq(scene, other.scene) && width == other.width && height == other.height &&
                       projections == other.projections && casters == other.casters;
            }
        };
        Key previous, current;
        size_t eligible_draws = 0;
        bool has_dynamic = false;

        bool prepare(tc_scene_handle scene,
                     const ShadowAtlas& atlas,
                     std::span<const ShadowView> locals,
                     std::span<RenderTask* const> sorted_render_tasks,
                     const ExecuteContext& ctx) {
            eligible_draws = 0;
            has_dynamic = false;
            auto& key = current;
            key.scene = scene;
            key.width = atlas.width;
            key.height = atlas.height;
            key.projections.clear();
            key.casters.clear();
            for (const auto& view : locals) {
                const auto* tile = atlas.find(view.light->stable_id, view.cascade_index);
                if (!tile) {
                    tc::Log::error("[ShadowPass] missing atlas face %d for light %d", view.cascade_index, view.light_index);
                    return false;
                }
                auto& projection = key.projections.emplace_back();
                projection.tile = *tile;
                std::copy_n(view.view.data, 16, projection.view);
                std::copy_n(view.projection.data, 16, projection.projection);
                projection.slope = float(view.light->shadows.normal_bias);
            }
            for (const auto* task : sorted_render_tasks) {
                if (ctx.should_capture_internal(task->debug_name.c_str())) return false;
                std::bitset<shadow_projection_limit> visible;
                for (size_t j = 0; j < locals.size(); ++j)
                    visible[j] = locals[j].visible_items[task->item_index];
                if (visible.none()) continue;
                const auto& item = *task->item;
                if (item.kind != TC_RENDER_ITEM_KIND_MESH ||
                    !(item.flags & TC_RENDER_ITEM_FLAG_STATIC_SHADOW_CASTER) ||
                    (item.flags & TC_RENDER_ITEM_FLAG_HAS_SKINNING_MATRICES) ||
                    task->vertex_transform_kind != VertexTransformKind::StaticMesh || !item.payload.mesh.geometry) {
                    has_dynamic = true;
                    continue;
                }
                const auto& mesh = *item.payload.mesh.geometry;
                const auto buffer_version = tc_mesh_buffer_version(&mesh);
                // Standalone meshes have no retained publication identity.
                if (!buffer_version) {
                    has_dynamic = true;
                    continue;
                }
                auto& extension = *static_cast<ShadowTaskExtension*>(task->extension);
                extension.cacheable = true;
                auto& caster = key.casters.emplace_back();
                caster.mesh = mesh.handle.index;
                caster.generation = mesh.handle.generation;
                caster.version = mesh.header.version;
                caster.buffer_version = buffer_version;
                caster.section = item.payload.mesh.submesh_index;
                caster.shader = task->final_shader.index;
                caster.shader_generation = task->final_shader.generation;
                caster.shader_version = tc_shader_version(task->final_shader);
                caster.cull = render_item_cull_mode(item, tgfx::CullMode::Front);
                std::copy_n(extension.draw_data.u_model, 16, caster.model);
                caster.visible = visible;
                eligible_draws += visible.count();
            }
            return eligible_draws > 0;
        }
    };

    ShadowPass::~ShadowPass() = default;

    ShadowPass::ShadowPass(const std::string& output_res, const std::string& pass_name, float caster_offset)
        : output_res(output_res),
          caster_offset(caster_offset) {
        set_pass_name(pass_name);
    }

    void ShadowPass::destroy() {
        static_cache_.reset();
        if (depth_pool_device_) {
            for (auto& [_, slot] : depth_pool_) {
                if (slot.tex)
                    depth_pool_device_->destroy(slot.tex);
            }
        }
        depth_pool_.clear();
        depth_pool_device_ = nullptr;
        release_tgfx2_resources();
    }

    void ShadowPass::ensure_tgfx2_resources(tgfx::IRenderDevice& device) {
        device2_ = &device;

        // The registry retains the canonical variant across framegraph rebuilds.
        if (!tc_shader_is_valid(shadow_shader_handle_))
            shadow_shader_handle_ = register_modular_shadow_shader();
    }

    void ShadowPass::release_tgfx2_resources() {
        device2_ = nullptr;
    }

    std::vector<ResourceSpec> ShadowPass::get_resource_specs() const {
        return {ResourceSpec{output_res, "shadow_map_array", std::nullopt, std::nullopt, std::nullopt}};
    }

    void ShadowPass::trim_depth_pool(int standalone_count, bool keep_atlas, bool keep_overlay) {
        if (!keep_atlas) static_cache_.reset();
        // Vulkan queues framebuffer and texture destruction behind the submission fence.
        const auto removed = std::erase_if(depth_pool_, [&](const auto& entry) {
            if (entry.first == -2 && keep_overlay) return false;
            if (entry.first == -1 && keep_atlas) return false;
            if (entry.first >= 0 && entry.first < standalone_count) return false;
            depth_pool_device_->destroy(entry.second.tex);
            return true;
        });
        if (removed) depth_pool_device_->invalidate_render_target_cache();
    }

    tgfx::TextureHandle ShadowPass::get_or_create_depth_tex2(tgfx::IRenderDevice& device, int width, int height, int index) {
        if (depth_pool_device_ && depth_pool_device_ != &device) {
            // Device changed — throw the whole pool away.
            static_cache_.reset();
            for (auto& [_, slot] : depth_pool_) {
                if (slot.tex)
                    depth_pool_device_->destroy(slot.tex);
            }
            depth_pool_.clear();
            depth_pool_device_ = nullptr;
        }
        depth_pool_device_ = &device;

        auto it = depth_pool_.find(index);
        if (it != depth_pool_.end() && it->second.width == width && it->second.height == height) {
            return it->second.tex;
        }

        // Resolution changed or slot missing — recreate.
        if (it != depth_pool_.end()) {
            if (it->second.tex)
                device.destroy(it->second.tex);
            // Reusing backend-native texture storage for a new size invalidates
            // cached render targets keyed on the old attachment identity.
            device.invalidate_render_target_cache();
            depth_pool_.erase(it);
        }

        tgfx::TextureDesc desc;
        desc.width = static_cast<uint32_t>(width);
        desc.height = static_cast<uint32_t>(height);
        // D32F is universally supported as a depth attachment across GL/Vulkan
        // drivers. D24_UNorm maps to VK_FORMAT_X8_D24_UNORM_PACK32 on Vulkan,
        // which is an *optional* format — unsupported on AMD and some Intel
        // parts, and produces a silently broken VkImage on affected hardware
        // (no validation error, just garbage depth values in the shadow map).
        desc.format = tgfx::PixelFormat::D32F;
        desc.sample_count = 1;
        desc.usage = tgfx::TextureUsage::Sampled | tgfx::TextureUsage::DepthStencilAttachment |
                     tgfx::TextureUsage::CopySrc; // needed for Frame Debugger blit
        if (index == -2) desc.usage = desc.usage | tgfx::TextureUsage::CopyDst;

        tgfx::TextureHandle tex = device.create_texture(desc);
        if (!tex) {
            tc::Log::error("ShadowPass: failed to create depth texture (%dx%d)", width, height);
            return {};
        }

        depth_pool_[index] = ShadowDepthSlot{tex, width, height};
        return tex;
    }

    namespace {

        struct CollectShadowShaderUsagesData {
            tc_shader_handle base_shader = tc_shader_handle_invalid();
            MaterialShaderVariantBatch variants{shadow_material_pass_contract()};
            const std::function<void(TcShader)>* emit = nullptr;
            ScenePipelineSelection* selection = nullptr;
        };

        bool collect_shadow_drawable_shader_usages(tc_component* tc, void* user_data) {
            auto* data = static_cast<CollectShadowShaderUsagesData*>(user_data);
            if (!tc || !data || !data->emit) {
                return true;
            }

            if (!tc_phase_mask_contains(tc_component_phase_mask(tc), TC_PHASE_SHADOW)) {
                return true;
            }

            tc_render_item_collect_context item_context{};
            item_context.phase = TC_PHASE_SHADOW;
            item_context.layer_mask = UINT64_MAX;
            item_context.render_category_mask = UINT64_MAX;
            item_context.debug_pass_name = "ShadowPass/ShaderUsage";
            item_context.pass_contract = &data->variants.contract();

            RenderItemCollection items;
            if (!collect_drawable_render_items(tc, item_context, items)) {
                return true;
            }

            for (const tc_render_item& item : items.items) {
                const tc_material_phase* phase = item.material_phase;
                if (!phase) {
                    continue;
                }

                RenderTaskList tasks;
                if (!plan_shadow_item_shader(
                        item, phase, data->base_shader, data->variants, "ShadowPass/ShaderUsage", tasks)) {
                    continue;
                }
                // Report every executable pass variant, not evaluator-only planner
                // dependencies retained in shader_usages for ownership and
                // invalidation.
                for (const RenderTask& task : tasks) {
                    if (data->selection) {
                        for (float slope : data->selection->inputs.shadow_slopes) {
                            tgfx::RasterState raster;
                            raster.cull = tgfx::CullMode::Front;
                            raster.depth_bias_enabled = slope != 0.0f;
                            raster.depth_bias_slope = slope;
                            data->selection->add_mesh(task.final_shader_owner(), item,
                                                      ScenePipelineUsage::Input::Position, raster);
                        }
                    }
                    for (uint32_t i = 0; i < task.shader_usage_count; ++i) {
                        const auto& shader = task.owned_shader_usages[i];
                        if (shader.is_executable()) {
                            (*data->emit)(shader);
                        }
                    }
                }
            }

            return true;
        }

    } // anonymous namespace

    void ShadowPass::collect_shadow_casters(tc_scene_handle scene,
                                            uint64_t layer_mask,
                                            uint64_t render_category_mask,
                                            const RenderItemSnapshot& snapshot) {
        cached_draw_calls_.clear();

        if (!tc_scene_handle_valid(scene)) {
            return;
        }

        RenderContext render_context;
        render_context.phase = TC_PHASE_SHADOW;
        render_context.pass_contract = shadow_material_pass_contract();
        render_context.layer_mask = layer_mask;
        render_context.render_category_mask = render_category_mask;

        const auto& items = snapshot.items();
        const std::span<const size_t> routed_items = snapshot.phase_item_indices(TC_PHASE_SHADOW);
        cached_draw_calls_.reserve(routed_items.size());
        for (size_t item_index : routed_items) {
            const tc_render_item& item = items[item_index];
            tc_component* tc = render_scene_item_component(item);
            if (!tc) {
                tc::Log::error("[ShadowPass] collect_shadow_casters: collected item %zu has null component",
                               item_index);
                continue;
            }

            Entity ent(tc->owner);
            if (!ent.valid()) {
                const char* component_name = tc_component_type_name(tc);
                tc::Log::error("[ShadowPass] collect_shadow_casters: drawable component '%s' has invalid owner",
                               component_name ? component_name : "<unknown>");
                continue;
            }

            const tc_material_phase* phase = item.material_phase;
            if (!phase) {
                continue;
            }

            ShadowDrawCall dc;
            dc.entity = ent;
            dc.component = tc;
            dc.item_index = item_index;
            cached_draw_calls_.push_back(dc);
        }
    }

    void ShadowPass::collect_scene_shader_usages(tc_scene_handle scene,
                                                 const std::function<void(TcShader)>& emit) const {
        collect_scene_render_usages(scene, emit, nullptr);
    }

    void ShadowPass::collect_scene_render_usages(tc_scene_handle scene, const std::function<void(TcShader)>& emit,
                                                 ScenePipelineSelection* selection) const {
        if (!emit) {
            return;
        }
        if (!tc_scene_handle_valid(scene)) {
            tc::Log::error("[ShadowPass] cannot collect shader usages for invalid scene");
            return;
        }

        if (!tc_shader_is_valid(shadow_shader_handle_)) {
            shadow_shader_handle_ = register_modular_shadow_shader();
        }
        if (!tc_shader_is_valid(shadow_shader_handle_)) {
            tc::Log::error("[ShadowPass] cannot collect shader usages without a valid base shader");
            return;
        }

        emit(TcShader(shadow_shader_handle_));
        CollectShadowShaderUsagesData data;
        data.base_shader = shadow_shader_handle_;
        data.emit = &emit;
        data.selection = selection;

        tc_scene_foreach_drawable(scene, collect_shadow_drawable_shader_usages, &data, TC_SCENE_FILTER_NONE, 0);
    }

    std::optional<ShadowCameraParams>
    ShadowPass::build_shadow_params(const Light& light, const Mat44& camera_view, const Mat44& camera_projection) {
        // Use frustum fitting for better shadow quality
        return fit_shadow_frustum_to_camera(camera_view,
                                            camera_projection,
                                            light.direction,
                                            1.0f, // padding
                                            light.shadows.map_resolution,
                                            true, // stabilize (texel snapping)
                                            caster_offset);
    }

    // ----------------------------------------------------------------------------
    // tgfx2 path — Stage 5.B.
    // ----------------------------------------------------------------------------
    //
    // Draws shadow casters through RenderContext2. The pass owns tgfx2 depth
    // textures, opens a depth-only render pass for each cascade, and draws
    // mesh-backed drawables through the backend-neutral tc_mesh bridge.
    // Drawables that cannot expose a tc_mesh* cast shadows through typed
    // RenderItems and pass-specific encoders.
    std::vector<ShadowMapResult> ShadowPass::execute_shadow_pass_tgfx2(ExecuteContext& ctx,
                                                                       const ShadowPassExecuteRequest& request) {
        cache_stats_ = {};
        std::vector<ShadowMapResult> results;

        if (!ctx.ctx2) {
            tc::Log::error("ShadowPass/tgfx2: ctx2 is null");
            return results;
        }

        auto& device = ctx.ctx2->device();

        const auto caps = device.capabilities();
        static_assert(MAX_SHADOW_MAPS == shadow_projection_limit && MAX_SHADOW_TEXTURES == view_shadow_limit);
        const auto* atlas = request.atlas && request.atlas->width ? request.atlas : nullptr;
        const size_t texture_limit = std::min<size_t>(MAX_SHADOW_TEXTURES, caps.max_shadow_maps);
        if (!texture_limit) return results;
        const size_t budget = atlas ? shadow_projection_limit : texture_limit;
        const size_t light_count = std::min<size_t>(UBO_MAX_LIGHTS, request.lights.size());
        std::vector<std::pair<int, const Light*>> shadow_lights;
        for (const auto type : {LightType::Directional, LightType::Spot, LightType::Point}) {
            for (size_t i = 0; i < light_count; ++i) {
                const Light& light = request.lights[i];
                if (light.type == type && light.shadows.enabled)
                    shadow_lights.emplace_back(static_cast<int>(i), &light);
            }
        }
        if (shadow_lights.empty()) {
            trim_depth_pool(0, false);
            skipped_light_mask_ = 0;
            return results;
        }

        ensure_tgfx2_resources(device);

        if (!tc_shader_is_valid(shadow_shader_handle_)) {
            tc::Log::error("ShadowPass/tgfx2: shadow_shader_handle_ not registered");
            return results;
        }

        const RenderItemSnapshot* scene_items = require_render_item_snapshot(ctx, "ShadowPass");
        if (!scene_items) {
            return results;
        }
        collect_shadow_casters(request.scene, request.layer_mask, request.render_category_mask, *scene_items);

        const float camera_near = request.camera_near;
        const float camera_far = request.camera_far;
        if (!std::isfinite(camera_near) || !std::isfinite(camera_far) || camera_near <= 0.0f ||
            camera_far <= camera_near) {
            tc::Log::error("ShadowPass/tgfx2: camera range must be finite and satisfy 0 < near < far");
            return results;
        }

        std::vector<ShadowView> views;
        views.reserve(budget);
        std::vector<uint8_t> visible_to_any(scene_items->item_count(), 0);
        uint64_t skipped = 0;
        for (auto [light_index, light] : shadow_lights) {
            const bool local = light->type != LightType::Directional;
            const auto* first_tile = local && atlas ? atlas->find(light->stable_id) : nullptr;
            if (local && atlas && !first_tile) {
                tc::Log::error("[ShadowPass] missing atlas placement for light %d", light_index);
                continue;
            }
            const int resolution = first_tile ? first_tile->resolution : light->shadows.map_resolution;
            if (resolution <= 0 || static_cast<uint32_t>(resolution) > caps.max_texture_dimension_2d) {
                tc::Log::error("[ShadowPass] invalid map resolution %d for light %d", resolution, light_index);
                continue;
            }
            const size_t limit = !local && atlas ? texture_limit - 1 : budget;
            const size_t available = limit - views.size();
            if (available < (light->type == LightType::Point ? 6u : 1u)) {
                skipped |= uint64_t{1} << light_index;
                continue;
            }
            if (light->type != LightType::Directional) {
                const float far_plane = light->range && *light->range > 0
                    ? static_cast<float>(*light->range) : light->shadows.max_distance;
                const float near_plane = std::min(0.05f, far_plane * 0.01f);
                const bool point = light->type == LightType::Point;
                Vec3 direction;
                if (!std::isfinite(far_plane) || !(near_plane > 0) ||
                    !std::isfinite(light->position.x) || !std::isfinite(light->position.y) ||
                    !std::isfinite(light->position.z) ||
                    (!point && (!light->direction.try_normalized(direction, 1e-6) ||
                                !(light->outer_angle > 0 && light->outer_angle < M_PI / 2)))) {
                    tc::Log::error("[ShadowPass] invalid local shadow volume for light %d", light_index);
                    continue;
                }
                // Match compute_point_shadow's +X,-X,+Y,-Y,+Z,-Z order. An
                // overlapping border leaves room for PCF even on a face seam.
                const std::array<Vec3, 6> axes{Vec3::unit_x(), -Vec3::unit_x(), Vec3::unit_y(),
                                               -Vec3::unit_y(), Vec3::unit_z(), -Vec3::unit_z()};
                const float fov = point ? 2.0f * std::atan(1.0f + 16.0f / resolution)
                                        : static_cast<float>(2.0 * light->outer_angle);
                const auto projection = Mat44f::perspective(fov, 1, near_plane, far_plane);
                for (int face = 0; face < (point ? 6 : 1); ++face) {
                    const auto& axis = point ? axes[face] : direction;
                    const Vec3 up = std::abs(axis.z) > 0.99 ? Vec3::unit_y() : Vec3::unit_z();
                    const auto view = Mat44f::look_at(light->position, light->position + axis, up);
                    views.push_back({light_index, light, face, near_plane, far_plane, light->position,
                                     view, projection, {}});
                }
                continue;
            }
            const int cascade_count = std::clamp(light->shadows.cascade_count, 1, 4);
            const float max_distance = std::min(light->shadows.max_distance, camera_far);
            if (!std::isfinite(max_distance) || max_distance <= camera_near) {
                tc::Log::error("ShadowPass/tgfx2: light %d shadow range must be finite and extend beyond camera near",
                               light_index);
                continue;
            }
            const auto splits = compute_cascade_splits(camera_near, max_distance, cascade_count,
                                                       light->shadows.split_lambda);
            if (available < static_cast<size_t>(cascade_count))
                skipped |= uint64_t{1} << light_index;
            for (int c = 0; c < cascade_count && views.size() < budget; ++c) {
                ShadowCascadeFitRequest fit_request;
                fit_request.view_matrix = request.camera_view;
                fit_request.projection_matrix = request.camera_projection;
                fit_request.camera_near = camera_near;
                fit_request.camera_far = camera_far;
                fit_request.light_direction = light->direction;
                fit_request.cascade_near = splits[c];
                // The shader samples this map before its nominal split while
                // blending from the previous cascade. Expand only the fit,
                // keeping the split distances used for cascade selection intact.
                if (c > 0 && light->shadows.cascade_blend && light->shadows.blend_distance > 0.0f) {
                    fit_request.cascade_near = std::max(splits[c - 1], splits[c] - light->shadows.blend_distance);
                }
                fit_request.cascade_far = splits[c + 1];
                fit_request.shadow_map_resolution = light->shadows.map_resolution;
                fit_request.caster_offset = caster_offset;
                const auto params = try_fit_shadow_frustum_for_cascade(fit_request);
                if (!params) {
                    tc::Log::error("ShadowPass/tgfx2: cannot fit shadow camera for cascade %d", c);
                    continue;
                }
                views.push_back({light_index, light, c, splits[c], splits[c + 1], shadow_camera_position(*params),
                                 build_shadow_view_matrix(*params), build_shadow_projection_matrix(*params), {}});
            }
        }
        if (skipped && skipped != skipped_light_mask_) {
            tc::Log::warn("[ShadowPass] budget %zu maps, skipped faces/cascades for light mask 0x%llx", budget,
                          static_cast<unsigned long long>(skipped));
        }
        skipped_light_mask_ = skipped;
        if (views.empty()) {
            trim_depth_pool(0, false);
            return results;
        }
        for (auto& plan : views) {
            plan.visible_items.resize(scene_items->item_count());
            const RenderItemCullingView culling(plan.view, plan.projection);
            for (const auto& dc : cached_draw_calls_) {
                const auto& item = *scene_items->item(dc.item_index);
                if (culling.visible(item, plan.counters)) {
                    plan.visible_items[dc.item_index] = 1;
                    visible_to_any[dc.item_index] = 1;
                }
            }
        }

        const MaterialPipelinePassContract task_shader_contract = shadow_material_pass_contract();
        MaterialShaderVariantBatch shader_variants(task_shader_contract);
        RenderItemTaskPlanningContract task_planning_contract =
            shadow_task_planning_contract(shader_variants.contract(), "ShadowPass");
        task_planning_contract.shader_variants = &shader_variants;
        RenderTaskList render_tasks;
        render_tasks.reserve(cached_draw_calls_.size());

        for (const auto& dc : cached_draw_calls_) {
            if (!visible_to_any[dc.item_index]) {
                continue;
            }
            const tc_render_item* item = scene_items->item(dc.item_index);
            if (!item) {
                tc::Log::error("[ShadowPass/tgfx2] skip planning: invalid item index %zu", dc.item_index);
                continue;
            }
            const tc_material_phase* phase = item->material_phase;
            if (!phase) {
                continue;
            }

            RenderItemTaskPlanningRequest planning_request{};
            planning_request.item = item;
            planning_request.item_index = dc.item_index;
            planning_request.material_phase = phase;
            planning_request.candidate_shader = shadow_shader_handle_;
            planning_request.contract = &task_planning_contract;
            RenderItemTaskPlanningResult planning_result = plan_render_item_task(planning_request, render_tasks);
            if (!planning_result.accepted()) {
                continue;
            }

            ShadowTaskExtension& extension = render_tasks.emplace_extension<ShadowTaskExtension>();
            RenderTask& task = render_tasks.at(planning_result.task_index);
            task.extension = &extension;
            const char* entity_name = dc.entity.name();
            task.debug_name = entity_name ? entity_name : "";
            if (item->flags & TC_RENDER_ITEM_FLAG_HAS_MODEL_MATRIX) {
                std::memcpy(extension.draw_data.u_model, item->model_matrix, sizeof(extension.draw_data.u_model));
            } else {
                Mat44f identity = Mat44f::identity();
                std::memcpy(extension.draw_data.u_model, identity.data, sizeof(extension.draw_data.u_model));
            }

            std::memcpy(task.draw_context.model.data, extension.draw_data.u_model, sizeof(extension.draw_data.u_model));
            task.draw_context.phase = TC_PHASE_SHADOW;
            task.draw_context.pass_contract = task_shader_contract;
            task.draw_context.current_tc_shader = task.final_shader_owner();
            task.draw_context.layer_mask = request.layer_mask;
            task.draw_context.render_category_mask = request.render_category_mask;
        }

        // Keep the owned task storage stable and sort only non-owning submission
        // pointers. This preserves shader/resource RAII while still grouping draws
        // by the fully planned shader variant.
        std::vector<RenderTask*> sorted_render_tasks;
        sorted_render_tasks.reserve(render_tasks.size());
        for (RenderTask& task : render_tasks) {
            sorted_render_tasks.push_back(&task);
        }
        std::sort(sorted_render_tasks.begin(), sorted_render_tasks.end(), [](const RenderTask* a, const RenderTask* b) {
            if (a->final_shader.index != b->final_shader.index) return a->final_shader.index < b->final_shader.index;
            return a->item_index < b->item_index;
        });

        entity_names.clear();
        std::set<std::string> seen;
        for (const RenderTask* task : sorted_render_tasks) {
            if (!task->debug_name.empty() && seen.insert(task->debug_name).second) {
                entity_names.push_back(task->debug_name);
            }
        }

        const auto atlas_texture = atlas ? get_or_create_depth_tex2(device, atlas->width, atlas->height, -1)
                                         : tgfx::TextureHandle{};
        const auto first_local = std::find_if(views.begin(), views.end(), [](const ShadowView& view) {
            return view.light->type != LightType::Directional;
        });
        auto locals = std::span(views).subspan(first_local - views.begin());
        bool cache = atlas_texture && !locals.empty() && request.cache_static_shadows &&
                     device.backend_type() == tgfx::BackendType::Vulkan;
        if (cache) {
            if (!static_cache_) static_cache_ = std::make_unique<StaticCache>();
            cache = static_cache_->prepare(request.scene, *atlas, locals, sorted_render_tasks, ctx);
        }

        // Slot -1 stays immutable on hits. Only a mixed frame needs another
        // image. With no movers we can sample the static atlas directly.
        tgfx::TextureHandle overlay;
        if (cache && static_cache_->has_dynamic) {
            overlay = get_or_create_depth_tex2(device, atlas->width, atlas->height, -2);
            if (!overlay) cache = false;
        }
        if (!cache) static_cache_.reset();
        const bool hit = cache && static_cache_->current == static_cache_->previous;

        enum class Layer { Full, Static, Dynamic };
        auto draw_view = [&](ShadowView& cascade, const ShadowTile* tile, tgfx::TextureHandle depth_tex2, Layer layer) {
            const bool tiled = tile != nullptr;
            const auto* light = cascade.light;
            const int resolution = tile ? tile->resolution : light->shadows.map_resolution;
            const float cascade_near = cascade.near_plane;
            const float cascade_far = cascade.far_plane;
            const float depth_bias_slope = static_cast<float>(light->shadows.normal_bias);
            const Mat44f& view_matrix = cascade.view;
            const Mat44f& proj_matrix = cascade.projection;
            auto included = [&](const RenderTask* task) {
                if (!cascade.visible_items[task->item_index]) return false;
                const bool stationary = static_cast<const ShadowTaskExtension*>(task->extension)->cacheable;
                return layer == Layer::Full || stationary == (layer == Layer::Static);
            };
            if (std::none_of(sorted_render_tasks.begin(), sorted_render_tasks.end(), included)) return true;
            auto set_region = [&] {
                const int x = tile ? tile->x : 0, y = tile ? tile->y : 0;
                ctx.ctx2->set_viewport(x, y, resolution, resolution);
                ctx.ctx2->set_scissor(x, y, resolution, resolution);
            };
            set_region();
            // Render back faces into the shadow map. For closed meshes this
            // avoids front-face self-shadow acne without moving caster geometry
            // in light space; receiver bias remains a pure compare-depth offset
            // in the shader shadow helper.
            auto restore_shadow_raster_state = [&]() {
                ctx.ctx2->set_depth_test(true);
                ctx.ctx2->set_depth_write(true);
                ctx.ctx2->set_blend(false);
                ctx.ctx2->set_depth_bias(depth_bias_slope != 0.0f, 0.0f, depth_bias_slope, 0.0f);
            };

            restore_shadow_raster_state();

            // Fetch cached VkShaderModule handles from the tc_shader slot.
            // First call on a fresh device compiles via shaderc; every
            // subsequent ShadowPass lifetime hits the slot cache.
            MaterialPipelineShaderBinding shadow_shader{};
            if (!ensure_material_pipeline_shader(
                    *ctx.ctx2, device, shadow_shader_handle_, "ShadowPass", shadow_shader)) {
                return false;
            }

            // PerFrame UBO through the ring: a fresh offset per cascade,
            // so the per-cascade matrices survive into draw-execute time
            // without a slot-per-cascade pool (the shared ring buffer and
            // dynamic descriptor offsets do what per_frame_ubo_pool_ used
            // to do on the per-UBO path).
            ShadowPerFrameStd140 per_frame{};
            std::memcpy(per_frame.u_view, view_matrix.data, sizeof(float) * 16);
            std::memcpy(per_frame.u_projection, proj_matrix.data, sizeof(float) * 16);
            EnginePerFrameStd140 typed_per_frame = make_engine_per_frame_uniforms(view_matrix,
                                                                                  proj_matrix,
                                                                                  cascade.eye,
                                                                                  static_cast<float>(resolution),
                                                                                  static_cast<float>(resolution),
                                                                                  cascade_near,
                                                                                  cascade_far);
            std::array<MaterialPipelineUniformUpload, 1> per_frame_uniforms{{
                {
                    tc_shader_find_resource_binding(shadow_shader.shader, "per_frame"),
                    &per_frame,
                    static_cast<uint32_t>(sizeof(per_frame)),
                },
            }};
            MaterialPipelineResourceView shadow_resources{};
            shadow_resources.material_texture_sources = ctx.material_texture_sources;
            shadow_resources.uniforms = per_frame_uniforms.data();
            shadow_resources.uniform_count = static_cast<uint32_t>(per_frame_uniforms.size());
            prepare_material_pipeline_resources(*ctx.ctx2, device, shadow_shader.shader, nullptr, shadow_resources);

            auto capture_debug_symbol = [&](const char* entity_name) {
                if (!ctx.should_capture_internal(entity_name)) {
                    return;
                }

                ctx.ctx2->end_pass();
                ctx.capture_internal(entity_name, depth_tex2, tiled ? atlas->width : resolution,
                                     tiled ? atlas->height : resolution, tgfx::PixelFormat::D32F);
                ctx.ctx2->begin_pass(tgfx::TextureHandle{}, depth_tex2, nullptr, 1.0f, false);
                set_region();
                restore_shadow_raster_state();
                ctx.ctx2->bind_shader(shadow_shader.vertex, shadow_shader.fragment);
                ctx.ctx2->use_shader_resource_layout(shadow_shader.resolved_shader);
                prepare_material_pipeline_resources(
                    *ctx.ctx2, device, shadow_shader.shader, nullptr, shadow_resources);
            };
            MaterialPipelineResourceView draw_material_resources{};
            draw_material_resources.material_texture_sources = ctx.material_texture_sources;
            for (RenderTask* task_ptr : sorted_render_tasks) {
                if (!included(task_ptr)) continue;
                RenderTask& task = *task_ptr;
                task.draw_context.view = view_matrix;
                task.draw_context.projection = proj_matrix;
                task.draw_context.camera_position = cascade.eye;
                task.draw_context.viewport_width = resolution;
                task.draw_context.viewport_height = resolution;
                auto& extension = *static_cast<ShadowTaskExtension*>(task.extension);
                // Both paths share the same draw-scope model matrix + PerFrame
                // UBO layout. Mesh encoder binds payload-specific resources
                // such as BoneBlock. Bias is applied receiver-side while
                // sampling so the caster's projected XY footprint stays stable.
                const std::array<RenderItemNamedUniformBinding, 3> uniforms{{
                    {"per_frame", &per_frame, static_cast<uint32_t>(sizeof(per_frame)), "shadow_draw", nullptr},
                    {"shadow_draw",
                     &extension.draw_data,
                     static_cast<uint32_t>(sizeof(extension.draw_data)),
                     "shadow_draw",
                     nullptr},
                    {"per_frame",
                     &typed_per_frame,
                     static_cast<uint32_t>(sizeof(typed_per_frame)),
                     nullptr,
                     "shadow_draw"},
                }};
                task.set_resources(&draw_material_resources, uniforms);
            }

            bool success = true;
            for (const RenderTask* task_ptr : sorted_render_tasks) {
                if (!included(task_ptr)) continue;
                const RenderTask& task = *task_ptr;
                RenderItemDrawSubmitRequest encode_request{};
                const auto final_shader = task.final_shader_read();
                encode_request.shader = final_shader.get();
                encode_request.shader_handle = task.final_shader;
                encode_request.device = &device;
                encode_request.mesh_vertex_input = MaterialMeshVertexInput::Position;
                encode_request.draw_context = &task.draw_context;
                encode_request.material_phase = task.material_phase;
                encode_request.phase = TC_PHASE_SHADOW;
                encode_request.debug_pass_name = "ShadowPass";
                encode_request.debug_entity_name = task.debug_name.c_str();
                encode_request.resources = &task.resources;
                ctx.ctx2->set_cull(render_item_cull_mode(*task.item, tgfx::CullMode::Front));
                if (!submit_render_item_draw(*ctx.ctx2, *task.item, encode_request)) {
                    success = false;
                    continue;
                }
                if (tiled) {
                    if (task.item->flags & TC_RENDER_ITEM_FLAG_STATIC_SHADOW_CASTER) ++cache_stats_.static_draws;
                    else ++cache_stats_.dynamic_draws;
                }
                if (task.item->kind == TC_RENDER_ITEM_KIND_MESH) ++cascade.counters.mesh_draws;
                capture_debug_symbol(task.debug_name.c_str());
                restore_shadow_raster_state();
                ctx.ctx2->bind_shader(shadow_shader.vertex, shadow_shader.fragment);
                ctx.ctx2->use_shader_resource_layout(shadow_shader.resolved_shader);
                prepare_material_pipeline_resources(
                    *ctx.ctx2, device, shadow_shader.shader, nullptr, shadow_resources);
            }

            return success;
        };

        auto publish = [&](const ShadowView& view, const ShadowTile* tile, tgfx::TextureHandle texture) {
            publish_render_item_culling_counters(ctx.render_target_name.c_str(), get_pass_name().c_str(),
                                                 view.light_index * 6 + view.cascade_index, view.counters);
            const int resolution = tile ? tile->resolution : view.light->shadows.map_resolution;
            auto& map = results.emplace_back(texture, resolution, resolution, view.projection * view.view,
                                             view.light_index, view.cascade_index, view.near_plane, view.far_plane);
            if (tile) {
                map.atlas_x = tile->x;
                map.atlas_y = tile->y;
                map.atlas_width = atlas->width;
                map.atlas_height = atlas->height;
            }
        };
        auto begin_depth = [&](tgfx::TextureHandle texture, tgfx::LoadOp load) {
            tgfx::RenderPassDesc pass;
            pass.has_depth = true;
            pass.depth.texture = texture;
            pass.depth.load = load;
            pass.depth.clear_depth = 1.f;
            if (ctx.ctx2->begin_pass(pass)) return true;
            tc::Log::error("[ShadowPass] cannot begin depth pass for texture %u", texture.id);
            return false;
        };
        auto end_depth = [&] {
            ctx.ctx2->set_depth_bias(false);
            ctx.ctx2->end_pass();
        };

        int fbo_index = 0;
        for (auto& view : views) {
            if (atlas && view.light->type != LightType::Directional) break;
            const int resolution = view.light->shadows.map_resolution;
            const auto texture = get_or_create_depth_tex2(device, resolution, resolution, fbo_index++);
            if (!texture || !begin_depth(texture, tgfx::LoadOp::Clear)) continue;
            const bool ok = draw_view(view, nullptr, texture, Layer::Full);
            end_depth();
            if (ok) publish(view, nullptr, texture);
        }

        if (atlas_texture && !locals.empty()) {
            auto render_layer = [&](tgfx::TextureHandle texture, Layer layer) {
                if (!begin_depth(texture, layer == Layer::Dynamic ? tgfx::LoadOp::Load : tgfx::LoadOp::Clear))
                    return false;
                bool success = true;
                for (auto& view : locals) {
                    const auto* tile = atlas->find(view.light->stable_id, view.cascade_index);
                    if (!tile || !draw_view(view, tile, texture, layer)) success = false;
                }
                end_depth();
                return success;
            };
            bool ready = true;
            if (hit) {
                cache_stats_.reused_tiles = locals.size();
                cache_stats_.saved_draws = static_cache_->eligible_draws;
            } else {
                ready = render_layer(atlas_texture, cache ? Layer::Static : Layer::Full);
                if (cache && ready) {
                    cache_stats_.rebuilt_tiles = locals.size();
                    std::swap(static_cache_->current, static_cache_->previous);
                } else {
                    static_cache_.reset();
                }
            }
            if (ready && overlay) {
                cache_stats_.extra_bytes = size_t(atlas->width) * atlas->height * sizeof(float);
                ctx.ctx2->blit(atlas_texture, overlay);
                ready = render_layer(overlay, Layer::Dynamic);
            }
            if (ready) {
                for (const auto& view : locals)
                    publish(view, atlas->find(view.light->stable_id, view.cascade_index), overlay ? overlay : atlas_texture);
            }
            if (std::getenv("TERMIN_TRACE_SHADOW_CACHE")) {
                tc::Log::debug("[ShadowCache] %s reused=%zu rebuilt=%zu static=%zu dynamic=%zu saved=%zu extra=%zu",
                               ctx.render_target_name.c_str(), cache_stats_.reused_tiles, cache_stats_.rebuilt_tiles,
                               cache_stats_.static_draws, cache_stats_.dynamic_draws, cache_stats_.saved_draws,
                               cache_stats_.extra_bytes);
            }
        }
        trim_depth_pool(fbo_index, atlas != nullptr, bool(overlay));

        // A failed face allocation/encode must not expose an incomplete cube.
        std::array<int, UBO_MAX_LIGHTS> counts{};
        for (const auto& result : results) ++counts[result.light_index];
        std::erase_if(results, [&](const auto& result) {
            return request.lights[result.light_index].type == LightType::Point && counts[result.light_index] != 6;
        });
        return results;
    }

    void ShadowPass::execute(ExecuteContext& ctx) {
        bool profile = tc_profiler_enabled();
        if (profile)
            tc_profiler_begin_section("ShadowPass");

        ShadowMapArrayResource* shadow_array = ctx.get_frame_graph_resource_as<ShadowMapArrayResource>(output_res);
        if (!shadow_array) {
            tc::Log::error("[ShadowPass] output resource '%s' is missing or is not a shadow_map_array",
                           output_res.c_str());
            if (profile)
                tc_profiler_end_section();
            return;
        }

        // Clear previous frame's entries
        shadow_array->clear();

        const SceneRenderServices* services = require_scene_render_services(ctx, "ShadowPass");
        if (!services) {
            if (profile)
                tc_profiler_end_section();
            return;
        }

        if (services->lights.empty()) {
            cache_stats_ = {};
            trim_depth_pool(0, false);
            if (profile)
                tc_profiler_end_section();
            return;
        }

        const RenderCamera* primary_view = ctx.view.primary_view();
        if (!primary_view) {
            tc::Log::error("[ShadowPass] primary render view is missing");
            if (profile)
                tc_profiler_end_section();
            return;
        }

        // Get camera matrices
        const Mat44 camera_view = primary_view->get_view_matrix();
        const Mat44 camera_projection = primary_view->get_projection_matrix();
        float camera_near = static_cast<float>(primary_view->near_clip);
        float camera_far = static_cast<float>(primary_view->far_clip);

        if (!ctx.ctx2) {
            tc::Log::error("[ShadowPass] ctx.ctx2 is null — ShadowPass is tgfx2-only");
            if (profile)
                tc_profiler_end_section();
            return;
        }

        ShadowPassExecuteRequest request;
        request.scene = services->scene.handle();
        request.cache_static_shadows = !std::getenv("TERMIN_DISABLE_SHADOW_CACHE");
        request.lights = services->lights;
        request.atlas = services->view_lighting ? &services->view_lighting->atlas : nullptr;
        request.camera_view = camera_view;
        request.camera_projection = camera_projection;
        request.camera_near = camera_near;
        request.camera_far = camera_far;
        request.layer_mask = services->layer_mask;
        request.render_category_mask = services->render_category_mask;
        std::vector<ShadowMapResult> results = execute_shadow_pass_tgfx2(ctx, request);

        // Add results to shadow array
        for (const auto& result : results) {
            ShadowMapArrayEntry entry;
            entry.depth_tex2 = result.depth_tex2;
            entry.width = result.width;
            entry.height = result.height;
            entry.light_space_matrix = result.light_space_matrix;
            entry.light_index = result.light_index;
            entry.cascade_index = result.cascade_index;
            entry.cascade_split_near = result.cascade_split_near;
            entry.cascade_split_far = result.cascade_split_far;
            entry.atlas_x = result.atlas_x;
            entry.atlas_y = result.atlas_y;
            entry.atlas_width = result.atlas_width;
            entry.atlas_height = result.atlas_height;
            shadow_array->add_entry(entry);
        }

        if (profile)
            tc_profiler_end_section();
    }

    // Register ShadowPass in tc_pass_registry for C#/standalone C++ usage
    void ShadowPass::register_type() {
        (void)register_shadow_map_array_resource_type();
        auto descriptor = FramePassTypeDescriptorBuilder::native<ShadowPass>("ShadowPass", "termin-render-passes");
        auto& inspect = descriptor.inspect();
        _register_inspect_output_res(inspect);
        _register_inspect_caster_offset(inspect);
        _register_inspect_metadata_graph(inspect);
        (void)descriptor.commit();
    }

} // namespace termin
