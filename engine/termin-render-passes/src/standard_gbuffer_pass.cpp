#include <termin/render/standard_gbuffer_pass.hpp>
#include <termin/render/render_item_culling.hpp>
#include "static_surface_usages.hpp"

#include <algorithm>
#include <array>
#include <cstring>
#include <optional>
#include <span>
#include <vector>

#include <tcbase/tc_log.hpp>

#include <termin/render/camera_capability.hpp>
#include <termin/render/execute_context.hpp>
#include <termin/render/frame_uniforms.hpp>
#include <termin/render/material_pipeline.hpp>
#include <termin/render/render_item_submission.hpp>
#include <termin/render/render_pipeline.hpp>
#include <termin/render/render_scene_item_collector.hpp>
#include <termin/render/render_task.hpp>
#include <termin/render/scene_render_services.hpp>
#include <termin/render/tgfx2_bridge.hpp>

#include <tgfx/resources/tc_material.h>
#include <tgfx/resources/tc_shader.h>
#include <tgfx/resources/tc_shader_registry.h>
#include <tgfx2/i_render_device.hpp>
#include <tgfx2/render_context.hpp>

extern "C" {
#include <core/tc_component.h>
#include <core/tc_drawable_protocol.h>
#include <core/tc_scene_drawable.h>
#include <core/tc_scene_render_state.h>
}

#include <termin/entity/entity.hpp>

namespace termin {
    namespace {

        constexpr const char* STANDARD_GBUFFER_CONSUMER = R"slang(
#ifdef TERMIN_LIGHTMAPPED
import termin_lightmap;
import termin_lighting;
#endif

struct TerminStandardGBufferOutput {
    float4 base_ao : SV_Target0;
    float4 normal_rough : SV_Target1;
    float4 metal_emit : SV_Target2;
};

// A covered MSAA sample can belong to a triangle that misses the pixel
// centre. Extrapolating its colour or normal there creates bright outliers.
[shader("fragment")]
TerminStandardGBufferOutput termin_standard_gbuffer_fs(centroid FragmentInput input
#ifdef TERMIN_LIGHTMAPPED
    , [[vk::location(6)]] centroid float2 lightmap_uv : TEXCOORD6
#endif
#ifdef TERMIN_VERTEX_COLOR
#ifdef TERMIN_LIGHTMAPPED
    , [[vk::location(7)]] centroid float4 vertex_color : TEXCOORD7
#else
    , [[vk::location(6)]] centroid float4 vertex_color : TEXCOORD6
#endif
#endif
) {
    TerminStandardSurfaceV1 surface = evaluate_standard_surface(input);
#ifdef TERMIN_VERTEX_COLOR
    surface.base_color *= vertex_color.rgb;
    surface.opacity *= vertex_color.a;
#endif
    TerminStandardGBufferOutput output;
    float roughness = saturate(surface.perceptual_roughness);
#ifdef TERMIN_LIGHTMAPPED
    // Use the sign of the signed floating-point roughness channel to flag
    // lightmapped diffuse. The PBR floor avoids negative zero on mirrors.
    // Contact darkens baked light here, never the material's own emission.
    roughness = -max(roughness, 0.04);
    surface.emission += lightmap_diffuse(lightmap_uv, surface.base_color, surface.metallic, surface.occlusion)
        * contact_visibility(input.world_pos, normalize(surface.normal_world));
#endif
    output.base_ao = float4(surface.base_color, saturate(surface.occlusion));
    output.normal_rough = float4(normalize(surface.normal_world), roughness);
    output.metal_emit = float4(saturate(surface.metallic), surface.emission);
    return output;
}
)slang";

        constexpr const char* OPAQUE_PHASE = "opaque";

        struct GBufferDrawData {
            float u_model[16];
        };

        struct GBufferTaskExtension final : RenderTaskExtension {
            GBufferDrawData draw_data{};
            bool lightmapped = false;
        };

        RenderItemTaskPlanningContract gbuffer_task_contract(tc_phase_mask phase,
                                                             const MaterialPipelinePassContract& shader_contract,
                                                             const char* pass_name) {
            RenderItemTaskPlanningContract contract{};
            contract.phase = phase;
            contract.material_phase_policy = RenderItemMaterialPhasePolicy::Required;
            contract.provided_input_mask = render_item_task_input_bit(RenderItemTaskInput::DrawContext);
            contract.required_input_mask = render_item_task_input_bit(RenderItemTaskInput::DrawContext);
            contract.accepted_vertex_transform_kind_mask =
                render_item_vertex_transform_kind_bit(VertexTransformKind::StaticMesh) |
                render_item_vertex_transform_kind_bit(VertexTransformKind::SkinnedMesh) |
                render_item_vertex_transform_kind_bit(VertexTransformKind::Foliage);
            contract.shader_contract = &shader_contract;
            contract.debug_pass_name = pass_name;
            return contract;
        }

        bool standard_gbuffer_routes_shader(const MaterialPipelinePassContract& contract,
                                            const tc_shader* shader) {
            return material_pipeline_pass_accepts_shader(contract, TcShader::snapshot(shader));
        }

        bool pipeline_accepts_surface(const RenderPipeline& pipeline, tc_phase_mask phase, const TcShader& shader) {
            for (size_t i = 0; i < pipeline.pass_count(); ++i) {
                const tc_pass* pass = pipeline.get_pass_at(i);
                if (!pass || !pass->enabled || pass->passthrough) {
                    continue;
                }
                const auto* provider = dynamic_cast<const SceneShaderUsageProvider*>(CxxFramePass::from_tc(pass));
                if (provider && provider->accepts_scene_surface_shader(phase, shader)) {
                    return true;
                }
            }
            return false;
        }

        struct UsageCollectionData {
            tc_phase_mask phase = TC_PHASE_NONE;
            MaterialShaderVariantBatch variants{standard_gbuffer_material_pass_contract()};
            std::optional<MaterialShaderVariantBatch> lightmapped;
            const std::function<void(TcShader)>* emit = nullptr;
        };

        bool collect_gbuffer_shader_usages(tc_component* component, void* user_data) {
            auto* data = static_cast<UsageCollectionData*>(user_data);
            if (!component || !data || !data->emit) {
                tc::Log::error("[StandardGBufferPass] shader usage callback received invalid data");
                return true;
            }
            detail::collect_static_surface_variants(
                component, OPAQUE_PHASE, data->variants, data->lightmapped, "StandardGBufferPass/ShaderUsage",
                [&](const TcShader& shader, const tc_material_phase&, bool) { (*data->emit)(shader); });
            if (!tc_phase_mask_contains(tc_component_phase_mask(component), data->phase)) {
                return true;
            }

            tc_render_item_collect_context collect_context{};
            collect_context.phase = data->phase;
            collect_context.layer_mask = UINT64_MAX;
            collect_context.render_category_mask = UINT64_MAX;
            collect_context.debug_pass_name = "StandardGBufferPass/ShaderUsage";
            collect_context.pass_contract = &data->variants.contract();

            RenderItemCollection items;
            if (!collect_drawable_render_items(component, collect_context, items)) {
                return true;
            }

            const RenderItemTaskPlanningContract task_contract =
                gbuffer_task_contract(data->phase, data->variants.contract(), "StandardGBufferPass/ShaderUsage");
            for (const tc_render_item& item : items.items) {
                const tc_material_phase* phase = item.material_phase;
                if (!phase || !standard_gbuffer_routes_shader(data->variants.contract(), item.material_shader)) {
                    continue;
                }
                RenderTaskList tasks;
                RenderItemTaskPlanningRequest request{};
                request.item = &item;
                request.material_phase = phase;
                request.candidate_shader = phase->shader;
                request.candidate_shader_version = item.material_shader;
                auto selected = task_contract;
                auto& variants = data->lightmapped && (item.flags & TC_RENDER_ITEM_FLAG_LIGHTMAPPED)
                                     ? *data->lightmapped : data->variants;
                selected.shader_contract = &variants.contract();
                selected.shader_variants = &variants;
                request.contract = &selected;
                if (!plan_render_item_task(request, tasks).accepted()) {
                    continue;
                }
                for (const RenderTask& task : tasks) {
                    for (uint32_t index = 0; index < task.shader_usage_count; ++index) {
                        const auto& shader = task.owned_shader_usages[index];
                        if (shader.is_executable()) {
                            (*data->emit)(shader);
                        }
                    }
                }
            }
            return true;
        }

    } // namespace

    MaterialPipelinePassContract standard_gbuffer_material_pass_contract() {
        MaterialPipelinePassContract contract;
        contract.debug_name = "standard_gbuffer";
        contract.allows_authored_vertex_stage = false;
        contract.fragment_composition = MaterialFragmentComposition::SurfaceConsumer;
        contract.vertex_output_adapter = material_pipeline_standard_material_vertex_output_adapter();
        contract.static_vertex_transform = material_pipeline_make_static_mesh_vertex_transform_provider(
            "static", MeshVertexTransformProfile::Material, "draw_data.u_model");
        contract.skinned_vertex_transform = material_pipeline_make_skinned_mesh_vertex_transform_provider(
            "skinned", MeshVertexTransformProfile::Material, "draw_data.u_model");
        contract.static_vertex_transform->resources.push_back(
            material_pipeline_draw_resource_decl("draw_data", TC_SHADER_STAGE_VERTEX, 64u));
        contract.skinned_vertex_transform->resources.push_back(
            material_pipeline_draw_resource_decl("draw_data", TC_SHADER_STAGE_VERTEX, 64u));
        contract.foliage_vertex_transform =
            material_pipeline_make_foliage_material_vertex_transform_provider("foliage");

        MaterialSurfaceConsumerContract consumer;
        consumer.accepted_surface = {
            TC_STANDARD_PBR_SURFACE_CONTRACT_ID,
            TC_STANDARD_PBR_SURFACE_CONTRACT_VERSION,
        };
        consumer.consumer_source = STANDARD_GBUFFER_CONSUMER;
        consumer.fragment_entry = "termin_standard_gbuffer_fs";
        consumer.supports_vertex_color = true;
        consumer.source_identity = "termin.surface.standard-pbr@1:gbuffer-consumer:v5";
        contract.surface_consumer = std::move(consumer);
        return contract;
    }

    StandardGBufferPass::StandardGBufferPass(const StandardGBufferPassConfig& config)
        : base_ao_res(config.base_ao_res),
          normal_rough_res(config.normal_rough_res),
          metal_emit_res(config.metal_emit_res),
          depth_res(config.depth_res),
          camera_name(config.camera_name) {
        set_pass_name(config.pass_name);
    }

    tc_value StandardGBufferPass::graph_metadata() {
        auto graph = make_pass_graph_metadata({}, {{"base_ao_res", "color_texture"},
                                                   {"normal_rough_res", "color_texture"},
                                                   {"metal_emit_res", "color_texture"},
                                                   {"depth_res", "depth_texture"}});
        auto surface = tc_value_dict_new();
        tc_value_dict_set(&surface, "id", tc_value_string(TC_STANDARD_PBR_SURFACE_CONTRACT_ID));
        tc_value_dict_set(&surface, "version", tc_value_int(TC_STANDARD_PBR_SURFACE_CONTRACT_VERSION));
        tc_value_dict_set(&graph, "accepted_surface_contract", surface);
        return graph;
    }

    bool StandardGBufferPass::accepts_scene_surface_shader(tc_phase_mask phase, const TcShader& shader) const {
        const auto read = shader.read();
        tc_shader_surface_producer_view producer{};
        return phase == tc_phase_find(OPAQUE_PHASE) && tc_shader_get_surface_producer_view(read.get(), &producer) &&
               std::strcmp(producer.contract_id, TC_STANDARD_PBR_SURFACE_CONTRACT_ID) == 0 &&
               producer.contract_version == TC_STANDARD_PBR_SURFACE_CONTRACT_VERSION;
    }

    std::set<const char*> StandardGBufferPass::compute_reads() const {
        return {};
    }

    std::set<const char*> StandardGBufferPass::compute_writes() const {
        return {base_ao_res.c_str(), normal_rough_res.c_str(), metal_emit_res.c_str(), depth_res.c_str()};
    }

    std::vector<ResourceSpec> StandardGBufferPass::get_resource_specs() const {
        ResourceSpec base_ao{base_ao_res, "color_texture"};
        ResourceSpec normal_rough{normal_rough_res, "color_texture"};
        ResourceSpec metal_emit{metal_emit_res, "color_texture"};
        ResourceSpec depth{depth_res, "depth_texture"};
        base_ao.format = "rgba16f";
        normal_rough.format = "rgba16f";
        metal_emit.format = "rgba16f";
        depth.format = "depth32f";
        depth.clear_depth = 1.0f;
        return {std::move(base_ao), std::move(normal_rough), std::move(metal_emit), std::move(depth)};
    }

    void StandardGBufferPass::collect_scene_shader_usages(tc_scene_handle scene,
                                                          const std::function<void(TcShader)>& emit) const {
        if (!emit) {
            return;
        }
        if (!tc_scene_handle_valid(scene)) {
            tc::Log::error("[StandardGBufferPass] cannot collect shader usages for an invalid scene");
            return;
        }
        const tc_phase_mask phase = tc_phase_find(OPAQUE_PHASE);
        if (phase == TC_PHASE_NONE) {
            tc::Log::error("[StandardGBufferPass] opaque phase is not registered");
            return;
        }
        UsageCollectionData data;
        data.phase = phase;
        const auto* sky = tc_scene_get_sky_visibility(scene);
        if (sky && sky->lightmap)
            data.lightmapped.emplace(lightmapped_surface_contract(data.variants.contract()));
        data.emit = &emit;
        tc_scene_foreach_drawable(scene, collect_gbuffer_shader_usages, &data, TC_SCENE_FILTER_NONE, 0);
    }

    void StandardGBufferPass::execute(ExecuteContext& ctx) {
        if (!ctx.ctx2) {
            tc::Log::error("[StandardGBufferPass] render context is unavailable");
            return;
        }
        const SceneRenderServices* services = require_scene_render_services(ctx, "StandardGBufferPass");
        if (!services) {
            return;
        }
        const RenderItemSnapshot* snapshot = require_render_item_snapshot(ctx, "StandardGBufferPass");
        if (!snapshot) {
            return;
        }

        const tc_phase_mask opaque_phase = tc_phase_find(OPAQUE_PHASE);
        if (opaque_phase == TC_PHASE_NONE) {
            tc::Log::error("[StandardGBufferPass] opaque phase is not registered");
            return;
        }

        const RenderCamera* camera = ctx.view.primary_view();
        RenderCameraSnapshot named_camera_snapshot;
        uint64_t layer_mask = services->layer_mask;
        uint64_t render_category_mask = services->render_category_mask;
        const tc_scene_handle scene = services->scene.handle();
        if (!camera_name.empty()) {
            if (!resolve_named_render_camera_for_pass(
                    scene, camera_name.c_str(), 0.0, "StandardGBufferPass", named_camera_snapshot)) {
                return;
            }
            camera = &named_camera_snapshot.camera;
            layer_mask = named_camera_snapshot.layer_mask;
            render_category_mask = named_camera_snapshot.render_category_mask;
        }
        if (!camera) {
            tc::Log::error("[StandardGBufferPass] no primary or named camera is available");
            return;
        }

        const auto base_output = ctx.tex2_writes.find(base_ao_res);
        if (base_output == ctx.tex2_writes.end() || !base_output->second) {
            tc::Log::error("[StandardGBufferPass] base/AO output '%s' is unavailable", base_ao_res.c_str());
            return;
        }
        const tgfx::TextureDesc base_desc = ctx.ctx2->device().texture_desc(base_output->second);
        Rect2i rect{0, 0, static_cast<int>(base_desc.width), static_cast<int>(base_desc.height)};
        if (rect.width <= 0 || rect.height <= 0) {
            tc::Log::error("[StandardGBufferPass] output extent is invalid");
            return;
        }
        if (!camera_name.empty()) {
            if (!resolve_named_render_camera_for_pass(scene,
                                                      camera_name.c_str(),
                                                      static_cast<double>(rect.width) / rect.height,
                                                      "StandardGBufferPass",
                                                      named_camera_snapshot)) {
                return;
            }
            camera = &named_camera_snapshot.camera;
            layer_mask = named_camera_snapshot.layer_mask;
            render_category_mask = named_camera_snapshot.render_category_mask;
        }

        const Mat44f view = camera->get_view_matrix().to_float();
        const Mat44f projection = camera->get_projection_matrix().to_float();
        const Vec3 camera_position = camera->get_position();
        EnginePerFrameStd140 per_frame = make_engine_per_frame_uniforms(view,
                                                                        projection,
                                                                        camera_position,
                                                                        static_cast<float>(rect.width),
                                                                        static_cast<float>(rect.height),
                                                                        static_cast<float>(camera->near_clip),
                                                                        static_cast<float>(camera->far_clip));

        const MaterialPipelinePassContract shader_contract = standard_gbuffer_material_pass_contract();
        const std::string pass_name = get_pass_name();
        const RenderItemTaskPlanningContract task_contract =
            gbuffer_task_contract(opaque_phase, shader_contract, pass_name.c_str());
        const auto* bake = render_scene_baked_lighting(scene, snapshot);
        const auto* sky = tc_baked_lighting_field(bake);
        const bool has_lightmap = sky && sky->lightmap;
        if (!has_lightmap)
            lightmap_.destroy();
        std::optional<MaterialShaderVariantBatch> lightmapped_variants;
        auto lightmapped_planning = task_contract;
        RenderTaskList tasks;
        const std::span<const size_t> routed_items = snapshot->phase_item_indices(opaque_phase);
        tasks.reserve(routed_items.size());
        const RenderItemCullingView culling(view, projection);
        RenderItemCullingCounters culling_counters{};

        for (size_t item_index : routed_items) {
            const tc_render_item* item = snapshot->item(item_index);
            if (!item) {
                tc::Log::error("[StandardGBufferPass] snapshot returned no item for index %zu", item_index);
                continue;
            }
            const tc_material_phase* phase = item->material_phase;
            if (!phase) {
                continue;
            }
            if (!standard_gbuffer_routes_shader(shader_contract, item->material_shader)) {
                const auto shader = TcShader::snapshot(item->material_shader);
                tc_shader_surface_producer_view producer{};
                if (services->pipeline && tc_shader_get_surface_producer_view(item->material_shader, &producer) &&
                    !reported_unhandled_surfaces_.contains(shader.uuid()) &&
                    !pipeline_accepts_surface(*services->pipeline, opaque_phase, shader)) {
                    reported_unhandled_surfaces_.insert(shader.uuid());
                    tc::Log::warn("[StandardGBufferPass] pipeline '%s' has no opaque pass for shader '%s' "
                                  "with surface contract '%s@%u'",
                                  services->pipeline->name().c_str(), shader.name(), producer.contract_id,
                                  producer.contract_version);
                }
                continue;
            }
            if (!culling.visible(*item, culling_counters, !material_pipeline_deforms_world(item->material_shader))) {
                continue;
            }

            RenderItemTaskPlanningRequest request{};
            request.item = item;
            request.item_index = item_index;
            request.source_draw_index = item_index;
            request.material_phase = phase;
            request.candidate_shader = phase->shader;
            request.candidate_shader_version = item->material_shader;
            const bool lightmapped = has_lightmap && (item->flags & TC_RENDER_ITEM_FLAG_LIGHTMAPPED);
            if (lightmapped && !lightmapped_variants) {
                lightmapped_variants.emplace(lightmapped_surface_contract(shader_contract));
                lightmapped_planning.shader_contract = &lightmapped_variants->contract();
                lightmapped_planning.shader_variants = &*lightmapped_variants;
            }
            request.contract = lightmapped ? &lightmapped_planning : &task_contract;
            const RenderItemTaskPlanningResult planned = plan_render_item_task(request, tasks);
            if (!planned.accepted()) {
                continue;
            }

            GBufferTaskExtension& extension = tasks.emplace_extension<GBufferTaskExtension>();
            extension.lightmapped = lightmapped;
            RenderTask& task = tasks.at(planned.task_index);
            task.extension = &extension;
            if ((item->flags & TC_RENDER_ITEM_FLAG_HAS_MODEL_MATRIX) != 0u) {
                std::memcpy(extension.draw_data.u_model, item->model_matrix, sizeof(extension.draw_data.u_model));
            } else {
                const Mat44f identity = Mat44f::identity();
                std::memcpy(extension.draw_data.u_model, identity.data, sizeof(extension.draw_data.u_model));
            }
            std::memcpy(task.draw_context.model.data, extension.draw_data.u_model, sizeof(extension.draw_data.u_model));
            task.draw_context.view = view;
            task.draw_context.projection = projection;
            task.draw_context.phase = opaque_phase;
            task.draw_context.pass_contract = *request.contract->shader_contract;
            task.draw_context.current_tc_shader = task.final_shader_owner();
            task.draw_context.layer_mask = layer_mask;
            task.draw_context.render_category_mask = render_category_mask;
            task.draw_context.camera_position = camera_position;
            task.draw_context.viewport_width = rect.width;
            task.draw_context.viewport_height = rect.height;
            tc_component* component = render_scene_item_component(*item);
            Entity entity(component ? component->owner : TC_ENTITY_HANDLE_INVALID);
            const char* entity_name = entity.valid() ? entity.name() : nullptr;
            task.debug_name = entity_name ? entity_name : "";
        }

        if (lightmapped_variants) {
            if (!lightmap_.prepare(ctx.ctx2->device(), sky, bake)) return;
            contact_lighting_.create(ctx.ctx2->device());
            contact_lighting_.data.contacts =
                services->view_lighting ? services->view_lighting->contacts : ContactShadows{};
            contact_lighting_.upload();
        }

        std::array<FrameGraphColorAttachment, 3> colors{{
            {base_ao_res.c_str(), tgfx::LoadOp::Clear, tgfx::StoreOp::Store, {0, 0, 0, 0}},
            {normal_rough_res.c_str(), tgfx::LoadOp::Clear, tgfx::StoreOp::Store, {0, 0, 0, 0}},
            {metal_emit_res.c_str(), tgfx::LoadOp::Clear, tgfx::StoreOp::Store, {0, 0, 0, 0}},
        }};
        FrameGraphDepthAttachment depth;
        depth.resource_name = depth_res.c_str();
        depth.load = tgfx::LoadOp::Clear;
        depth.store = tgfx::StoreOp::Store;
        depth.clear_depth = 1.0f;
        tgfx::RenderPassDesc render_pass;
        if (!ctx.build_render_pass(colors, &depth, render_pass) || !ctx.ctx2->begin_pass(render_pass)) {
            tc::Log::error("[StandardGBufferPass] failed to begin ordered MRT pass");
            return;
        }

        ctx.ctx2->set_viewport(0, 0, rect.width, rect.height);
        ctx.ctx2->set_depth_test(true);
        ctx.ctx2->set_depth_write(true);
        ctx.ctx2->set_blend(false);
        ctx.ctx2->set_polygon_mode(tgfx::PolygonMode::Fill);

        MaterialPipelineResourceView material_resources{};
        if (lightmapped_variants) material_resources.lighting_ubo = contact_lighting_.buffer;
        material_resources.per_frame = &per_frame;
        material_resources.per_frame_size = static_cast<uint32_t>(sizeof(per_frame));
        material_resources.material_texture_sources = ctx.material_texture_sources;

        for (RenderTask& task : tasks) {
            auto& extension = *static_cast<GBufferTaskExtension*>(task.extension);
            const std::array<RenderItemNamedUniformBinding, 2> uniforms{{
                {"draw_data",
                 &extension.draw_data,
                 static_cast<uint32_t>(sizeof(extension.draw_data)),
                 "draw_data",
                 nullptr},
                {"lightmap_params", &lightmap_.params(), sizeof(LightmapParams), "lightmap_params", nullptr},
            }};
            if (extension.lightmapped) {
                const RenderItemNamedTextureBinding texture{"lightmap", lightmap_.texture(), lightmap_.sampler(), true};
                task.set_resources(&material_resources, uniforms, std::span(&texture, 1));
            } else {
                task.set_resources(&material_resources, std::span(uniforms).first<1>());
            }

            ctx.ctx2->clear_resource_bindings();
            const tc_render_state& state = task.material_phase->state;
            ctx.ctx2->set_cull(state.cull ? tgfx::CullMode::Back : tgfx::CullMode::None);

            RenderItemDrawSubmitRequest submit{};
            const auto final_shader = task.final_shader_read();
            submit.shader = final_shader.get();
            submit.shader_handle = task.final_shader;
            submit.device = &ctx.ctx2->device();
            submit.mesh_vertex_input = MaterialMeshVertexInput::FullMaterial;
            submit.draw_context = &task.draw_context;
            submit.material_phase = task.material_phase;
            submit.phase = opaque_phase;
            submit.debug_pass_name = pass_name.c_str();
            submit.debug_entity_name = task.debug_name.c_str();
            submit.resources = &task.resources;
            if (submit_render_item_draw(*ctx.ctx2, *task.item, submit) &&
                task.item->kind == TC_RENDER_ITEM_KIND_MESH) ++culling_counters.mesh_draws;
        }
        publish_render_item_culling_counters(ctx.render_target_name.c_str(), get_pass_name().c_str(),
                                            -1, culling_counters);
        ctx.ctx2->end_pass();
    }

    void StandardGBufferPass::register_type() {
        auto descriptor =
            FramePassTypeDescriptorBuilder::native<StandardGBufferPass>("StandardGBufferPass", "termin-render-passes");
        auto& inspect = descriptor.inspect();
        _register_inspect_base_ao_res(inspect);
        _register_inspect_normal_rough_res(inspect);
        _register_inspect_metal_emit_res(inspect);
        _register_inspect_depth_res(inspect);
        _register_inspect_camera_name(inspect);
        _register_inspect_metadata_graph(inspect);
        (void)descriptor.commit();
    }

} // namespace termin
