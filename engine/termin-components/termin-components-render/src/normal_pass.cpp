#include <termin/render/normal_pass.hpp>

#include <termin/render/camera_capability.hpp>
#include <termin/render/material_pipeline.hpp>
#include <termin/render/render_item_submission.hpp>
#include <termin/render/scene_render_services.hpp>
#include <termin/render/tgfx2_bridge.hpp>

#include <tgfx2/builtin_shader_sources.hpp>
#include <tgfx2/descriptors.hpp>
#include <tgfx2/enums.hpp>
#include <tgfx2/render_context.hpp>
#include <tgfx2/tc_shader_bridge.hpp>

#include <tgfx/resources/tc_shader_registry.h>

#include <tcbase/tc_log.hpp>

#include <array>
#include <cstdlib>
#include <cstring>
#include <span>
#include <string>
#include <vector>

namespace termin {

    constexpr const char* NORMAL_ENGINE_SHADER_UUID = "termin-engine-normal";

    namespace {

        // PerFrame UBO (binding 0): view + projection. 128 bytes std140.
        struct NormalPerFrameStd140 {
            float u_view[16];
            float u_projection[16];
        };
        static_assert(sizeof(NormalPerFrameStd140) == 128, "NormalPerFrameStd140 must be 2 * mat4");

        // Draw-scope per-object model matrix. The shader resource layout maps it to
        // backend storage; render code binds it by reflected resource name.
        struct NormalDrawStd140 {
            float u_model[16];
        };
        static_assert(sizeof(NormalDrawStd140) == 64, "NormalDrawStd140 must be exactly one mat4");

        MaterialFragmentInterface normal_world_interface() {
            MaterialFragmentInterface interface;
            interface.semantics = {
                {"world_pos", MaterialPipelineValueType::Float3},
                {"normal_world", MaterialPipelineValueType::Float3},
            };
            return interface;
        }

        VertexOutputAdapter normal_vertex_output_adapter() {
            VertexOutputAdapter adapter;
            adapter.debug_name = "normal_clip_output";
            adapter.source_module = {"termin_normal_vertex_output_adapter",
                                     "builtin_shaders/termin_normal_vertex_output_adapter.slang"};
            adapter.output_type_name = "VertexOutput";
            adapter.output_function = "termin_normal_vertex_output";
            adapter.consumed_world_semantics = normal_world_interface();
            adapter.produced_output_semantics.semantics = {
                {"clip_position", MaterialPipelineValueType::Float4},
                {"normal_world", MaterialPipelineValueType::Float3},
            };
            adapter.resources.push_back(material_pipeline_abi_resource_decl(
                ShaderAbiResourceId::PerFrame, TC_SHADER_STAGE_VERTEX, MaterialPipelineResourceOwner::Pass));
            return adapter;
        }

        MaterialPipelinePassContract normal_material_pass_contract() {
            MaterialPipelinePassContract contract;
            contract.debug_name = "normal";
            contract.required_material_fragment_input = MaterialFragmentInterface{};
            contract.vertex_output_adapter = normal_vertex_output_adapter();
            contract.static_vertex_transform = material_pipeline_make_static_mesh_vertex_transform_provider(
                "static_normal", MeshVertexTransformProfile::PositionNormal, "normal_draw.u_model");
            contract.static_vertex_transform->resources.push_back(
                material_pipeline_draw_resource_decl("normal_draw", TC_SHADER_STAGE_VERTEX, 64u));
            contract.skinned_vertex_transform = material_pipeline_make_skinned_mesh_vertex_transform_provider(
                "skinned_normal", MeshVertexTransformProfile::PositionNormal, "normal_draw.u_model");
            contract.skinned_vertex_transform->resources.push_back(
                material_pipeline_draw_resource_decl("normal_draw", TC_SHADER_STAGE_VERTEX, 64u));
            contract.foliage_vertex_transform = material_pipeline_make_foliage_vertex_transform_provider(
                "foliage_normal", MeshVertexTransformProfile::PositionNormal);
            return contract;
        }

    } // anonymous namespace

    MaterialPipelinePassContract NormalPass::shader_pass_contract() const {
        return normal_material_pass_contract();
    }

    tc_shader_handle NormalPass::shader_usage_base_shader() const {
        if (tc_shader_handle_is_invalid(normal_shader_handle_)) {
            normal_shader_handle_ = tgfx::register_builtin_shader_from_catalog(NORMAL_ENGINE_SHADER_UUID);
        }
        return normal_shader_handle_;
    }

    void NormalPass::ensure_tgfx2_resources(tgfx::IRenderDevice& device) {
        device2_ = &device;

        if (tc_shader_handle_is_invalid(normal_shader_handle_)) {
            normal_shader_handle_ = tgfx::register_builtin_shader_from_catalog(NORMAL_ENGINE_SHADER_UUID);
        }
    }

    void NormalPass::release_tgfx2_resources() {
        if (!device2_)
            return;
        // normal_shader_handle_ is static engine shader — not released here.
        device2_ = nullptr;
    }

    // ----------------------------------------------------------------------------
    // tgfx2 path — Stage 5.E.
    // ----------------------------------------------------------------------------
    void NormalPass::execute_with_data_tgfx2(ExecuteContext& ctx,
                                             const Rect2i& rect,
                                             tc_scene_handle scene,
                                             const Mat44f& view,
                                             const Mat44f& projection,
                                             uint64_t layer_mask,
                                             uint64_t render_category_mask) {
        if (!ctx.ctx2) {
            tc::Log::error("NormalPass/tgfx2: ctx2 is null");
            return;
        }

        auto color_it = ctx.tex2_writes.find(output_res);
        if (color_it == ctx.tex2_writes.end() || !color_it->second) {
            tc::Log::error("NormalPass/tgfx2: missing tgfx2 color texture for '%s'", output_res.c_str());
            return;
        }
        tgfx::TextureHandle color_tex2 = color_it->second;

        auto depth_it = ctx.tex2_depth_writes.find(output_res);
        tgfx::TextureHandle depth_tex2 =
            (depth_it != ctx.tex2_depth_writes.end()) ? depth_it->second : tgfx::TextureHandle{};

        auto& device = ctx.ctx2->device();
        ensure_tgfx2_resources(device);

        // Use the UBO-based engine shader as the base shader key for RenderItem
        // shader overrides.
        const RenderItemSnapshot* snapshot = require_render_item_snapshot(ctx, "NormalPass");
        if (!snapshot) {
            return;
        }
        const RenderItemCullingView culling(view, projection);
        RenderItemCullingCounters counters{};
        collect_draw_calls(scene, layer_mask, render_category_mask, normal_shader_handle_, *snapshot,
                           &culling, &counters);
        sort_draw_calls_by_shader();

        entity_names.clear();
        std::set<std::string> seen_entities;

        const LinearColor clear_rgba = clear_color();

        ctx.ctx2->begin_pass(color_tex2, depth_tex2, &clear_rgba, 1.0f, true);
        ctx.ctx2->set_viewport(0, 0, rect.width, rect.height);
        ctx.ctx2->set_depth_test(true);
        ctx.ctx2->set_depth_write(true);
        ctx.ctx2->set_blend(false);

        MaterialPipelineShaderBinding normal_shader{};
        if (!ensure_material_pipeline_shader(*ctx.ctx2, device, normal_shader_handle_, "NormalPass", normal_shader)) {
            return;
        }

        NormalPerFrameStd140 per_frame{};
        std::memcpy(per_frame.u_view, view.data, sizeof(float) * 16);
        std::memcpy(per_frame.u_projection, projection.data, sizeof(float) * 16);
        std::array<MaterialPipelineUniformUpload, 1> per_frame_uniforms{{
            {
                tc_shader_find_resource_binding(normal_shader.shader, "per_frame"),
                &per_frame,
                static_cast<uint32_t>(sizeof(per_frame)),
            },
        }};
        MaterialPipelineResourceView normal_resources{};
        normal_resources.material_texture_sources = ctx.material_texture_sources;
        normal_resources.uniforms = per_frame_uniforms.data();
        normal_resources.uniform_count = static_cast<uint32_t>(per_frame_uniforms.size());
        prepare_material_pipeline_resources(*ctx.ctx2, device, normal_shader.shader, nullptr, normal_resources);

        for (const auto& dc : cached_draw_calls_) {
            const char* name = dc.entity.name();
            const tc_render_item& item = snapshot->items()[dc.item_index];
            ctx.ctx2->set_cull(render_item_cull_mode(item));

            if (name && seen_entities.insert(name).second) {
                entity_names.push_back(name);
            }

            const tc_material_phase* material_phase = tc_shader_handle_eq(dc.final_shader.handle, normal_shader_handle_)
                                                    ? nullptr
                                                    : (dc.use_material_phase ? item.material_phase : nullptr);

            NormalDrawStd140 draw{};
            if (item.flags & TC_RENDER_ITEM_FLAG_HAS_MODEL_MATRIX) {
                std::memcpy(draw.u_model, item.model_matrix, sizeof(float) * 16);
            } else {
                Mat44f identity = Mat44f::identity();
                std::memcpy(draw.u_model, identity.data, sizeof(float) * 16);
            }
            std::array<RenderItemNamedUniformBinding, 2> draw_uniforms{{
                {"per_frame", &per_frame, static_cast<uint32_t>(sizeof(per_frame))},
                {"normal_draw", &draw, static_cast<uint32_t>(sizeof(draw)), "normal_draw"},
            }};
            MaterialPipelineResourceView draw_material_resources{};
            draw_material_resources.material_texture_sources = ctx.material_texture_sources;
            RenderItemResourceBinding resource_binding{};
            resource_binding.material_resources = &draw_material_resources;
            resource_binding.named_uniforms = draw_uniforms.data();
            resource_binding.named_uniform_count = static_cast<uint32_t>(draw_uniforms.size());
            RenderItemDrawSubmitRequest encode_request{};
            RenderContext draw_context;
            draw_context.view = view;
            draw_context.projection = projection;
            std::memcpy(draw_context.model.data, draw.u_model, sizeof(draw.u_model));
            draw_context.phase = tc_phase_find(pass_phase_mark.c_str());
            draw_context.pass_contract = shader_pass_contract();
            draw_context.current_tc_shader = dc.final_shader;
            draw_context.layer_mask = layer_mask;
            draw_context.render_category_mask = render_category_mask;
            draw_context.viewport_width = rect.width;
            draw_context.viewport_height = rect.height;
            const auto final_shader = dc.final_shader.read();
            encode_request.shader = final_shader.get();
            encode_request.shader_handle = dc.final_shader.handle;
            encode_request.device = &device;
            encode_request.mesh_vertex_input = MaterialMeshVertexInput::PositionNormal;
            encode_request.material_phase = material_phase;
            encode_request.draw_context = &draw_context;
            encode_request.resources = &resource_binding;
            encode_request.debug_pass_name = "NormalPass";
            encode_request.debug_entity_name = name;
            if (!submit_render_item_draw(*ctx.ctx2, item, encode_request)) {
                continue;
            }
            if (item.kind == TC_RENDER_ITEM_KIND_MESH) ++counters.mesh_draws;
        }

        publish_render_item_culling_counters(ctx.render_target_name.c_str(), get_pass_name().c_str(), -1, counters);
        ctx.ctx2->end_pass();
        // color_tex2/depth_tex2 are persistent FBOPool wrappers — do not destroy.
    }

    void NormalPass::execute(ExecuteContext& ctx) {
        const SceneRenderServices* services = require_scene_render_services(ctx, "NormalPass");
        if (!services) {
            return;
        }
        tc_scene_handle scene = services->scene.handle();
        const RenderCamera* camera = ctx.view.primary_view();
        Rect2i rect = ctx.render_rect;
        RenderCameraSnapshot named_camera_snapshot;
        uint64_t camera_layer_mask = services->layer_mask;
        uint64_t camera_render_category_mask = services->render_category_mask;

        if (!camera_name.empty()) {
            if (!resolve_named_render_camera_for_pass(
                    scene, camera_name.c_str(), 0.0, "NormalPass", named_camera_snapshot)) {
                return;
            }
            camera = &named_camera_snapshot.camera;
            camera_layer_mask = named_camera_snapshot.layer_mask;
            camera_render_category_mask = named_camera_snapshot.render_category_mask;
        }

        if (!camera) {
            tc::Log::error("[NormalPass] primary render view is missing");
            return;
        }

        if (ctx.ctx2) {
            auto it = ctx.tex2_writes.find(output_res);
            if (it != ctx.tex2_writes.end() && it->second) {
                auto desc = ctx.ctx2->device().texture_desc(it->second);
                int w = static_cast<int>(desc.width);
                int h = static_cast<int>(desc.height);
                if (w > 0 && h > 0) {
                    rect = Rect2i(0, 0, w, h);
                    if (!camera_name.empty()) {
                        if (!resolve_named_render_camera_for_pass(scene,
                                                                  camera_name.c_str(),
                                                                  static_cast<double>(w) / std::max(1, h),
                                                                  "NormalPass",
                                                                  named_camera_snapshot)) {
                            return;
                        }
                        camera = &named_camera_snapshot.camera;
                        camera_layer_mask = named_camera_snapshot.layer_mask;
                        camera_render_category_mask = named_camera_snapshot.render_category_mask;
                    }
                }
            }
        }

        Mat44 view_d = camera->get_view_matrix();
        Mat44 proj_d = camera->get_projection_matrix();
        Mat44f view = view_d.to_float();
        Mat44f projection = proj_d.to_float();

        if (!ctx.ctx2) {
            tc::Log::error("[NormalPass] ctx.ctx2 is null — NormalPass is tgfx2-only");
            return;
        }

        execute_with_data_tgfx2(ctx, rect, scene, view, projection, camera_layer_mask, camera_render_category_mask);
    }

    void NormalPass::register_type() {
        auto descriptor = FramePassTypeDescriptorBuilder::native<NormalPass>(
            "NormalPass", "termin-components-render", "GeometryPassBase");
        _register_inspect_pass_phase_mark(descriptor.inspect());
        (void)descriptor.commit();
    }

} // namespace termin
