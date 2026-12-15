#include "guard_main.h"

GUARD_TEST_MAIN();

#include <termin/render/render_item_submission.hpp>
#include <termin/materials/slang_vertex_inputs.hpp>
#include <termin/render/render_item_collection.hpp>
#include <termin/render/render_task.hpp>
#include <tgfx/resources/tc_mesh_registry.h>
#include <tgfx/tgfx_mesh_handle.hpp>
#include <tgfx/tgfx_material_handle.hpp>
#include <tgfx2/pipeline_cache.hpp>
#include <tgfx2/render_context.hpp>
#include "render_execution_recording_device.hpp"

#include <array>
#include <cstdio>
#include <cstring>
#include <utility>

namespace {

    bool publish_layout(tc_mesh_handle handle, const tc_vertex_layout& layout) {
        const uint32_t indices[] = {0, 1, 2};
        return tc_mesh_set_data(handle, nullptr, 3, &layout, indices, 3, nullptr);
    }

    size_t vertex_contract_diagnostic_count = 0;
    size_t stale_mesh_diagnostic_count = 0;
    size_t palette_diagnostic_count = 0;
    bool missing_uv_diagnostic = false;

    void capture_vertex_contract_diagnostic(tc_log_level level, const char* message) {
        if (level == TC_LOG_ERROR && message && std::strstr(message, "NoTexCoords") &&
            std::strstr(message, "requires vertex semantic 'uv'")) {
            missing_uv_diagnostic = true;
        }
        if (level == TC_LOG_ERROR && message && std::strstr(message, "TestRig") &&
            std::strstr(message, "bones=129, limit=128, required=129")) {
            ++palette_diagnostic_count;
        }
        if (level == TC_LOG_ERROR && message && std::strstr(message, "phase contract requires vertex semantic")) {
            ++vertex_contract_diagnostic_count;
        }
        if (level == TC_LOG_ERROR && message && std::strstr(message, "mesh handle is stale or invalid")) {
            ++stale_mesh_diagnostic_count;
        }
    }

    bool test_encoder(tgfx::RenderContext2& ctx,
                      const tc_render_item& item,
                      const termin::RenderItemDrawSubmitRequest& request,
                      void* user_data) {
        (void)ctx;
        (void)item;
        (void)request;
        (void)user_data;
        return true;
    }

    bool other_test_encoder(tgfx::RenderContext2& ctx,
                            const tc_render_item& item,
                            const termin::RenderItemDrawSubmitRequest& request,
                            void* user_data) {
        (void)ctx;
        (void)item;
        (void)request;
        (void)user_data;
        // Keep this callback observably different from test_encoder: MSVC's
        // identical COMDAT folding otherwise aliases their function pointers.
        return false;
    }

    constexpr const char* kPlannerSurfaceInterface = "struct PlannerSurface { float3 color; };";
    constexpr const char* kPlannerSurfaceEvaluator = R"(
struct FragmentInput {
    float4 screen_pos : SV_Position;
    float3 world_pos : TEXCOORD0;
    float3 normal_world : TEXCOORD1;
};
PlannerSurface evaluate_planner_surface(FragmentInput input) {
    PlannerSurface surface;
    surface.color = abs(input.normal_world) + input.world_pos * 0.0;
    return surface;
}
)";
    constexpr const char* kPlannerSurfaceConsumer = R"(
struct FragmentOutput { float4 color : SV_Target0; };
[shader("fragment")]
FragmentOutput consume_planner_surface(FragmentInput input) {
    PlannerSurface surface = evaluate_planner_surface(input);
    FragmentOutput output;
    output.color = float4(surface.color, 1.0);
    return output;
}
)";

    termin::TcShader planner_surface_producer() {
        tc_shader_fragment_input inputs[2]{};
        std::snprintf(inputs[0].semantic, sizeof(inputs[0].semantic), "%s", "world_pos");
        inputs[0].type = TC_SHADER_CONTRACT_VALUE_FLOAT3;
        std::snprintf(inputs[1].semantic, sizeof(inputs[1].semantic), "%s", "normal_world");
        inputs[1].type = TC_SHADER_CONTRACT_VALUE_FLOAT3;
        const tc_shader_surface_producer_desc producer = {
            TC_SHADER_SURFACE_PRODUCER_SCHEMA_VERSION,
            "test.surface.planner",
            1u,
            "PlannerSurface",
            "evaluate_planner_surface",
            kPlannerSurfaceEvaluator,
            "test.surface.planner@1:evaluator:v1",
            inputs,
            2u,
            nullptr,
            0u,
        };
        termin::TcShaderCreateInfo create_info{};
        create_info.sources.vertex = "";
        create_info.sources.fragment = kPlannerSurfaceEvaluator;
        create_info.sources.name = "planner-surface-producer";
        create_info.sources.fragment_entry = "evaluate_planner_surface";
        create_info.uuid = "planner-surface-producer";
        create_info.language = TC_SHADER_LANGUAGE_SLANG;
        create_info.artifact_policy = TC_SHADER_ARTIFACT_REQUIRED;
        create_info.surface_producer = &producer;
        return termin::TcShader::from_sources(create_info);
    }

    termin::MaterialPipelinePassContract planner_surface_pass(uint32_t version) {
        termin::MaterialPipelinePassContract pass{};
        pass.debug_name = "planner_surface_consumer";
        pass.fragment_composition = termin::MaterialFragmentComposition::SurfaceConsumer;
        termin::MaterialSurfaceConsumerContract consumer{};
        consumer.accepted_surface = {"test.surface.planner", version};
        consumer.consumer_source = kPlannerSurfaceConsumer;
        consumer.fragment_entry = "consume_planner_surface";
        consumer.source_identity = "test.surface.planner:consumer:v1";
        pass.surface_consumer = std::move(consumer);
        pass.vertex_output_adapter = termin::material_pipeline_standard_material_vertex_output_adapter();
        pass.static_vertex_transform = termin::material_pipeline_make_static_mesh_vertex_transform_provider(
            "planner_surface_static", termin::MeshVertexTransformProfile::Material, "draw_data.u_model");
        pass.static_vertex_transform->resources.push_back(
            termin::material_pipeline_draw_resource_decl("draw_data", TC_SHADER_STAGE_VERTEX, 64u));
        return pass;
    }

    termin::RenderItemTaskRejection selecting_test_shader_planner(const termin::RenderItemTaskPlanningRequest& request,
                                                                  termin::RenderItemTaskShaderPlan& out_plan,
                                                                  const char*& out_detail,
                                                                  void* user_data) {
        (void)user_data;
        if (!request.contract || !request.contract->shader_contract) {
            out_detail = "missing pass-owned shader contract";
            return termin::RenderItemTaskRejection::ShaderPlanningRejected;
        }
        if (!request.candidate_shader_version || !out_plan.set_final_shader(*static_cast<termin::TcShader*>(user_data)))
            return termin::RenderItemTaskRejection::ShaderPlanningRejected;
        out_detail = nullptr;
        return termin::RenderItemTaskRejection::None;
    }

    termin::RenderItemTaskRejection owning_test_shader_planner(const termin::RenderItemTaskPlanningRequest& request,
                                                               termin::RenderItemTaskShaderPlan& out_plan,
                                                               const char*& out_detail,
                                                               void* user_data) {
        (void)request;
        (void)user_data;
        termin::TcShaderCreateInfo create_info{};
        create_info.sources.vertex = "void main() {}";
        create_info.sources.fragment = "void main() {}";
        create_info.sources.name = "RenderTaskOwnedShader";
        create_info.uuid = "termin-render-core-task-owned-shader-test";
        create_info.language = TC_SHADER_LANGUAGE_SLANG;
        create_info.artifact_policy = TC_SHADER_ARTIFACT_REQUIRED;
        if (!out_plan.set_final_shader(termin::TcShader::from_sources(create_info))) {
            out_detail = "could not retain the planned shader";
            return termin::RenderItemTaskRejection::ShaderPlanningRejected;
        }
        out_detail = nullptr;
        return termin::RenderItemTaskRejection::None;
    }

} // namespace

TEST_CASE("Mesh RenderItem planner resolves its mesh handle after registry growth") {
    tc_mesh_init();

    const tc_mesh_handle mesh_handle = tc_mesh_create("render-item-position-only-contract-test");
    REQUIRE(!tc_mesh_handle_is_invalid(mesh_handle));
    REQUIRE(publish_layout(mesh_handle, tc_vertex_layout_pos()));

    tc_render_item item{};
    item.kind = TC_RENDER_ITEM_KIND_MESH;
    item.payload.mesh.mesh_handle = mesh_handle;

    {
        std::array<termin::TcMesh, 128> extras;
        for (auto& extra : extras) {
            extra = termin::TcMesh::adopt(tc_mesh_create(nullptr));
            REQUIRE(extra.is_valid());
        }
    }
    REQUIRE(tc_mesh_is_loaded(mesh_handle));

    termin::MaterialPipelinePassContract shader_contract{};
    shader_contract.debug_name = "normal";
    shader_contract.static_vertex_transform = termin::material_pipeline_make_static_mesh_vertex_transform_provider(
        "static_normal", termin::MeshVertexTransformProfile::PositionNormal, "normal_draw.u_model");

    termin::RenderItemTaskPlanningContract contract{};
    contract.phase = TC_PHASE_NORMAL;
    contract.provided_input_mask = termin::render_item_task_input_bit(termin::RenderItemTaskInput::DrawContext);
    contract.accepted_vertex_transform_kind_mask =
        termin::render_item_vertex_transform_kind_bit(termin::VertexTransformKind::StaticMesh);
    contract.shader_contract = &shader_contract;
    contract.debug_pass_name = "NormalPass";

    termin::RenderItemTaskPlanningRequest request{};
    request.item = &item;
    request.contract = &contract;

    vertex_contract_diagnostic_count = 0;
    tc_log_set_callback(capture_vertex_contract_diagnostic);
    termin::RenderTaskList tasks;
    const termin::RenderItemTaskPlanningResult result = termin::plan_render_item_task(request, tasks);
    termin::RenderTaskList repeated_tasks;
    const termin::RenderItemTaskPlanningResult repeated_result = termin::plan_render_item_task(request, repeated_tasks);
    tc_log_set_callback(nullptr);

    CHECK(result.rejection == termin::RenderItemTaskRejection::MeshVertexInputMismatch);
    CHECK(repeated_result.rejection == termin::RenderItemTaskRejection::MeshVertexInputMismatch);
    CHECK(tasks.empty());
    CHECK(repeated_tasks.empty());
    CHECK(vertex_contract_diagnostic_count == 1u);
    REQUIRE(tc_mesh_release(mesh_handle));

    tc_mesh_shutdown();
}

TEST_CASE("Mesh RenderItem planner distinguishes missing geometry from a stale mesh handle") {
    tc_mesh_init();

    const tc_mesh_handle mesh_handle = tc_mesh_declare("render-item-stale-mesh-handle-test", nullptr);
    REQUIRE(!tc_mesh_handle_is_invalid(mesh_handle));

    tc_render_item item{};
    item.kind = TC_RENDER_ITEM_KIND_MESH;
    item.payload.mesh.mesh_handle = mesh_handle;

    termin::MaterialPipelinePassContract shader_contract{};
    termin::RenderItemTaskPlanningContract contract{};
    contract.phase = TC_PHASE_OPAQUE;
    contract.provided_input_mask = termin::render_item_task_input_bit(termin::RenderItemTaskInput::DrawContext);
    contract.shader_contract = &shader_contract;
    contract.debug_pass_name = "StaleMeshHandlePass";

    termin::RenderItemTaskPlanningRequest request{};
    request.item = &item;
    request.contract = &contract;

    tc_resource_load_job* queued = nullptr;
    const auto token = tc_mesh_register_loader({
        [](const tc_resource_load_context*, tc_mesh_data_builder*, void*) { return false; },
        [](tc_resource_load_job* job, void* user) {
            *static_cast<tc_resource_load_job**>(user) = job;
            return true;
        }, nullptr, &queued});
    REQUIRE(token);
    termin::RenderTaskList unavailable_tasks;
    const auto unavailable = termin::plan_render_item_task(request, unavailable_tasks);
    REQUIRE(queued);
    tc_resource_load_cancel(queued);
    CHECK(tc_resource_load_unregister(token));
    CHECK(unavailable.rejection == termin::RenderItemTaskRejection::ResourcePending);
    REQUIRE(unavailable.detail != nullptr);
    CHECK(std::strcmp(unavailable.detail, "mesh geometry is pending") == 0);
    CHECK(unavailable_tasks.empty());
    CHECK_FALSE(tc_mesh_is_loaded(mesh_handle));

    REQUIRE(tc_mesh_release(mesh_handle));

    stale_mesh_diagnostic_count = 0;
    tc_log_set_callback(capture_vertex_contract_diagnostic);
    termin::RenderTaskList tasks;
    const termin::RenderItemTaskPlanningResult result = termin::plan_render_item_task(request, tasks);
    tc_log_set_callback(nullptr);

    CHECK(result.rejection == termin::RenderItemTaskRejection::ShaderPlanningRejected);
    REQUIRE(result.detail != nullptr);
    CHECK(std::strcmp(result.detail, "mesh handle is stale or invalid") == 0);
    CHECK(tasks.empty());
    CHECK(stale_mesh_diagnostic_count >= 1u);

    tc_mesh_shutdown();
}

TEST_CASE("RenderItem draw encoder registry enforces ownership") {
    constexpr uint32_t test_kind = 0x7fff0001u;

    termin::unregister_render_item_draw_encoder(test_kind, test_encoder, nullptr);

    termin::RenderItemDrawEncoderDesc desc{};
    desc.encode = test_encoder;
    desc.plan_task_shader = termin::plan_render_item_passthrough_shader;
    desc.debug_name = "test_encoder";

    CHECK(termin::register_render_item_draw_encoder(test_kind, desc));
    CHECK(!termin::register_render_item_draw_encoder(test_kind, desc));
    CHECK(!termin::unregister_render_item_draw_encoder(test_kind, other_test_encoder, nullptr));
    CHECK(termin::unregister_render_item_draw_encoder(test_kind, test_encoder, nullptr));
    CHECK(!termin::unregister_render_item_draw_encoder(test_kind, test_encoder, nullptr));
}

TEST_CASE("RenderItem draw encoder registry rejects invalid descriptors") {
    termin::RenderItemDrawEncoderDesc desc{};
    CHECK(!termin::register_render_item_draw_encoder(TC_RENDER_ITEM_KIND_INVALID, desc));

    constexpr uint32_t test_kind = 0x7fff0002u;
    CHECK(!termin::register_render_item_draw_encoder(test_kind, desc));
}

TEST_CASE("RenderItem draw encoder registry reserves built-in mesh encoder") {
    termin::RenderItemDrawEncoderDesc desc{};
    desc.encode = test_encoder;
    desc.plan_task_shader = termin::plan_render_item_passthrough_shader;
    desc.debug_name = "replacement_mesh_encoder";

    CHECK(!termin::register_render_item_draw_encoder(TC_RENDER_ITEM_KIND_MESH, desc));
    CHECK(!termin::unregister_render_item_draw_encoder(TC_RENDER_ITEM_KIND_MESH, test_encoder, nullptr));
}

TEST_CASE("RenderItem draw encoder registry exposes built-in mesh capabilities") {
    termin::RenderItemEncoderCapabilities capabilities{};
    REQUIRE(termin::get_render_item_encoder_capabilities(TC_RENDER_ITEM_KIND_MESH, capabilities));
    CHECK(termin::render_item_encoder_supports_phase(TC_RENDER_ITEM_KIND_MESH, TC_PHASE_OPAQUE));
    CHECK(termin::render_item_encoder_supports_phase(TC_RENDER_ITEM_KIND_MESH, TC_PHASE_SHADOW));
    CHECK(termin::render_item_encoder_supports_phase(TC_RENDER_ITEM_KIND_MESH, TC_PHASE_ID));
    CHECK(termin::render_item_encoder_supports_phase(TC_RENDER_ITEM_KIND_MESH, TC_PHASE_DEPTH));
    CHECK(termin::render_item_encoder_supports_phase(TC_RENDER_ITEM_KIND_MESH, TC_PHASE_NORMAL));
    CHECK(capabilities.requires_draw_context);
    CHECK(capabilities.consumes_common_resources);
}

TEST_CASE("RenderItem draw encoder registry stores custom capabilities") {
    constexpr uint32_t test_kind = 0x7fff0003u;

    termin::unregister_render_item_draw_encoder(test_kind, test_encoder, nullptr);

    termin::RenderItemDrawEncoderDesc desc{};
    desc.encode = test_encoder;
    desc.plan_task_shader = termin::plan_render_item_passthrough_shader;
    desc.debug_name = "capability_test_encoder";
    desc.capabilities.phase_mask = TC_PHASE_OPAQUE | TC_PHASE_SHADOW;
    desc.capabilities.requires_draw_context = true;
    desc.capabilities.consumes_common_resources = false;
    desc.capabilities.supported_task_input_mask =
        termin::render_item_task_input_bit(termin::RenderItemTaskInput::DrawContext);
    desc.capabilities.required_task_input_mask =
        termin::render_item_task_input_bit(termin::RenderItemTaskInput::DrawContext);

    REQUIRE(termin::register_render_item_draw_encoder(test_kind, desc));

    termin::RenderItemEncoderCapabilities capabilities{};
    REQUIRE(termin::get_render_item_encoder_capabilities(test_kind, capabilities));
    CHECK(termin::render_item_encoder_supports_phase(test_kind, TC_PHASE_OPAQUE));
    CHECK(termin::render_item_encoder_supports_phase(test_kind, TC_PHASE_SHADOW));
    CHECK(!termin::render_item_encoder_supports_phase(test_kind, TC_PHASE_DEPTH));
    CHECK(capabilities.requires_draw_context);
    CHECK(!capabilities.consumes_common_resources);

    CHECK(termin::unregister_render_item_draw_encoder(test_kind, test_encoder, nullptr));
    CHECK(!termin::get_render_item_encoder_capabilities(test_kind, capabilities));
}

TEST_CASE("RenderItem task planner accepts a supported mesh contract") {
    tc_shader_init();
    tc_mesh_init();

    termin::TcShaderCreateInfo create_info{};
    create_info.sources.fragment = R"(
struct FragmentOutput { float4 color : SV_Target0; };
[shader("fragment")]
FragmentOutput fs_main() {
    FragmentOutput output;
    output.color = float4(1.0, 1.0, 1.0, 1.0);
    return output;
}
)";
    create_info.sources.name = "static-mesh-planner-material";
    create_info.sources.fragment_entry = "fs_main";
    create_info.uuid = "static-mesh-planner-material";
    create_info.language = TC_SHADER_LANGUAGE_SLANG;
    create_info.artifact_policy = TC_SHADER_ARTIFACT_REQUIRED;
    termin::TcShader candidate = termin::TcShader::from_sources(create_info);
    REQUIRE(candidate.is_valid());

    tc_shader_resource_binding material_layout{};
    std::snprintf(material_layout.name, sizeof(material_layout.name), "%s", TC_SHADER_RESOURCE_MATERIAL);
    material_layout.kind = TC_SHADER_RESOURCE_CONSTANT_BUFFER;
    material_layout.scope = TC_SHADER_RESOURCE_SCOPE_MATERIAL;
    material_layout.stage_mask = TC_SHADER_STAGE_FRAGMENT;
    material_layout.size = 64u;
    auto edit = candidate.edit();
    REQUIRE(tc_shader_set_resource_layout(edit.get(), &material_layout, 1u));

    // Reproduce the authored/reflection contract that triggered the runtime
    // regression.  The mesh planner must not pass this original all-graphics
    // requirement through to a fragment-only material layout.
    tc_shader_resource_requirement authored_material{};
    std::snprintf(authored_material.name, sizeof(authored_material.name), "%s", TC_SHADER_RESOURCE_MATERIAL);
    authored_material.kind = TC_SHADER_RESOURCE_CONSTANT_BUFFER;
    authored_material.scope = TC_SHADER_RESOURCE_SCOPE_MATERIAL;
    authored_material.stage_mask = TC_SHADER_STAGE_ALL_GRAPHICS;
    authored_material.size = 64u;
    tc_shader_contract_desc authored_contract{};
    authored_contract.schema_version = TC_SHADER_CONTRACT_SCHEMA_VERSION;
    authored_contract.source_kind = TC_SHADER_CONTRACT_SOURCE_REFLECTION;
    authored_contract.resources = &authored_material;
    authored_contract.resource_count = 1u;
    authored_contract.debug_name = "static-mesh-planner-authored-contract";
    REQUIRE(tc_shader_set_contract(edit.get(), &authored_contract));
    REQUIRE(edit.commit());

    tc_render_item item{};
    item.kind = TC_RENDER_ITEM_KIND_MESH;
    item.flags = TC_RENDER_ITEM_FLAG_HAS_MODEL_MATRIX;
    const tc_mesh_handle mesh_handle = tc_mesh_create("supported-mesh-render-item-planner-test");
    REQUIRE(!tc_mesh_handle_is_invalid(mesh_handle));
    REQUIRE(publish_layout(mesh_handle, tc_vertex_layout_pos_normal_uv_tangent()));
    item.payload.mesh.mesh_handle = mesh_handle;
    tc_material_phase phase{};

    termin::MaterialPipelinePassContract shader_contract{};
    shader_contract.debug_name = "planner_test";
    shader_contract.vertex_output_adapter = termin::material_pipeline_standard_material_vertex_output_adapter();
    shader_contract.static_vertex_transform = termin::material_pipeline_make_static_mesh_vertex_transform_provider(
        "static", termin::MeshVertexTransformProfile::Material, "draw_data.u_model");
    shader_contract.static_vertex_transform->resources.push_back(
        termin::material_pipeline_draw_resource_decl("draw_data", TC_SHADER_STAGE_VERTEX, 64u));
    termin::RenderItemTaskPlanningContract contract{};
    contract.phase = TC_PHASE_OPAQUE;
    contract.material_phase_policy = termin::RenderItemMaterialPhasePolicy::Required;
    contract.provided_input_mask = termin::render_item_task_input_bit(termin::RenderItemTaskInput::DrawContext);
    contract.required_input_mask = termin::render_item_task_input_bit(termin::RenderItemTaskInput::DrawContext);
    contract.accepted_vertex_transform_kind_mask =
        termin::render_item_vertex_transform_kind_bit(termin::VertexTransformKind::StaticMesh);
    contract.shader_contract = &shader_contract;
    contract.debug_pass_name = "planner_test";

    termin::RenderItemTaskPlanningRequest request{};
    request.item = &item;
    request.item_index = 7u;
    request.source_draw_index = 3u;
    request.material_phase = &phase;
    request.candidate_shader = candidate.handle;
    request.contract = &contract;

    termin::RenderTaskList tasks;
    termin::RenderItemTaskPlanningResult result = termin::plan_render_item_task(request, tasks);
    REQUIRE(result.accepted());
    REQUIRE(tasks.size() == 1u);
    const termin::RenderTask& task = tasks.at(result.task_index);
    CHECK(task.item == &item);
    CHECK(task.item_index == 7u);
    CHECK(task.source_draw_index == 3u);
    CHECK(task.material_phase == &phase);
    CHECK(task.phase == TC_PHASE_OPAQUE);
    CHECK(task.has_vertex_transform_kind);
    CHECK(task.vertex_transform_kind == termin::VertexTransformKind::StaticMesh);
    CHECK_FALSE(tc_shader_handle_eq(task.final_shader, candidate.handle));
    const auto selected = task.final_shader_read();
    const tc_shader* planned_shader = selected.get();
    REQUIRE(planned_shader != nullptr);
    tc_shader_contract_view planned_contract{};
    REQUIRE(tc_shader_get_contract_view(planned_shader, &planned_contract));
    REQUIRE(planned_contract.resource_count > 0u);
    const tc_shader_resource_requirement* planned_material = nullptr;
    for (uint32_t i = 0; i < planned_contract.resource_count; ++i) {
        if (std::strcmp(planned_contract.resources[i].name, TC_SHADER_RESOURCE_MATERIAL) == 0) {
            planned_material = &planned_contract.resources[i];
            break;
        }
    }
    REQUIRE(planned_material != nullptr);
    CHECK(planned_material->stage_mask == TC_SHADER_STAGE_FRAGMENT);

    {
        termin::MaterialShaderVariantBatch batch(shader_contract);
        contract.shader_variants = &batch;
        const size_t task_count = tasks.size();
        auto mismatched = termin::plan_render_item_task(request, tasks);
        CHECK(mismatched.rejection == termin::RenderItemTaskRejection::ShaderPlanningRejected);
        CHECK(tasks.size() == task_count);
        contract.shader_contract = &batch.contract();
        auto cached = termin::plan_render_item_task(request, tasks);
        REQUIRE(cached.accepted());
        CHECK(tc_shader_handle_eq(tasks.at(cached.task_index).final_shader, tasks.at(0).final_shader));
        termin::RenderItemCollection frame;
        frame.items.push_back(item);
        REQUIRE(frame.retain_mesh(frame.items[0].payload.mesh));
        // A memoized shader must not bypass validation of each mesh's attributes.
        REQUIRE(publish_layout(mesh_handle, tc_vertex_layout_pos()));
        auto incompatible_mesh = termin::plan_render_item_task(request, tasks);
        CHECK(incompatible_mesh.rejection == termin::RenderItemTaskRejection::MeshVertexInputMismatch);
        CHECK(tasks.size() == task_count + 1u);

        // The frame still plans against the original layout after retirement
        // and reuse of the slot by an incompatible mesh.
        REQUIRE(tc_mesh_release(mesh_handle));
        auto replacement = termin::TcMesh::adopt(tc_mesh_create("supported-mesh-render-item-planner-test"));
        REQUIRE(replacement.handle.index == mesh_handle.index);
        REQUIRE(replacement.handle.generation != mesh_handle.generation);
        REQUIRE(publish_layout(replacement.handle, tc_vertex_layout_pos()));
        request.item = &frame.items[0];
        termin::RenderTaskList frame_tasks;
        CHECK(termin::plan_render_item_task(request, frame_tasks).accepted());
    }

    tc_mesh_shutdown();
    tc_shader_shutdown();
}

TEST_CASE("Skinned planner checks active joints per indexed section and mesh version") {
    tc_shader_init();
    tc_mesh_init();
    termin::TcShaderCreateInfo info{};
    info.sources.fragment = R"(
struct FragmentOutput { float4 color : SV_Target0; };
[shader("fragment")]
FragmentOutput fs_main() {
    FragmentOutput output;
    output.color = float4(1, 1, 1, 1);
    return output;
}
)";
    info.sources.name = "palette-test";
    info.sources.fragment_entry = "fs_main";
    info.uuid = "palette-test";
    info.language = TC_SHADER_LANGUAGE_SLANG;
    info.artifact_policy = TC_SHADER_ARTIFACT_REQUIRED;
    auto candidate = termin::TcShader::from_sources(info);
    REQUIRE(candidate.is_valid());
    termin::MaterialPipelinePassContract pass{};
    pass.debug_name = "skinned_palette";
    pass.vertex_output_adapter = termin::material_pipeline_standard_material_vertex_output_adapter();
    pass.skinned_vertex_transform = termin::material_pipeline_make_skinned_mesh_vertex_transform_provider(
        "skinned", termin::MeshVertexTransformProfile::Material, "draw_data.u_model");
    pass.skinned_vertex_transform->resources.push_back(
        termin::material_pipeline_draw_resource_decl("draw_data", TC_SHADER_STAGE_VERTEX, 64u));
    termin::RenderItemTaskPlanningContract contract{};
    contract.phase = TC_PHASE_OPAQUE;
    contract.provided_input_mask = termin::render_item_task_input_bit(termin::RenderItemTaskInput::DrawContext);
    contract.accepted_vertex_transform_kind_mask =
        termin::render_item_vertex_transform_kind_bit(termin::VertexTransformKind::SkinnedMesh);
    contract.shader_contract = &pass;
    tc_render_item item{};
    item.kind = TC_RENDER_ITEM_KIND_MESH;
    item.flags = TC_RENDER_ITEM_FLAG_HAS_SKINNING_MATRICES;
    auto& payload = item.payload.mesh;
    payload.mesh_handle = tc_mesh_create("palette-test-mesh");
    std::array<float, 129 * 16> matrices{};
    payload.skinning_matrices = matrices.data();
    payload.skinning_matrix_count = 129;
    REQUIRE(tc_mesh_is_valid(payload.mesh_handle));
    const auto layout = tc_vertex_layout_skinned();
    struct Vertex {
        float geometry[12];
        float joints[4];
        float weights[4];
    };
    REQUIRE(sizeof(Vertex) == layout.stride);
    Vertex vertices[4]{};
    vertices[0].joints[0] = 127;
    vertices[0].weights[0] = 1;
    vertices[0].joints[1] = 128; // Zero weight, no palette entry needed.
    vertices[3].joints[0] = 128;
    vertices[3].weights[0] = 1;
    const uint32_t indices[] = {0, 1, 2, 0, 1, 2};
    tc_submesh sections[2]{};
    sections[0].index_count = sections[1].index_count = 3;
    sections[1].first_index = 3;
    sections[1].vertex_offset = 1;
    const auto publish_geometry = [&] {
        tc_mesh_data_builder builder{};
        const auto expected = tc_mesh_version(payload.mesh_handle);
        REQUIRE(tc_mesh_data_builder_allocate(&builder, 4, &layout, 6, 2));
        std::memcpy(builder.vertices, vertices, sizeof(vertices));
        std::memcpy(builder.indices, indices, sizeof(indices));
        std::memcpy(builder.submeshes, sections, sizeof(sections));
        REQUIRE(tc_mesh_data_builder_commit(payload.mesh_handle, expected, &builder, "TestRig"));
    };
    publish_geometry();
    termin::RenderItemTaskPlanningRequest request{};
    request.item = &item;
    request.candidate_shader = candidate.handle;
    request.contract = &contract;
    auto plan = [&]() {
        termin::RenderTaskList tasks;
        auto result = termin::plan_render_item_task(request, tasks);
        CHECK(tasks.empty() == !result.accepted());
        return result.rejection;
    };
    using Rejection = termin::RenderItemTaskRejection;
    CHECK(plan() == Rejection::None);
    payload.skinning_matrix_count = 127;
    CHECK(plan() == Rejection::MeshVertexInputMismatch);
    payload.skinning_matrix_count = 128;
    CHECK(plan() == Rejection::None);
    payload.skinning_matrix_count = 129;
    payload.submesh_index = 1;
    palette_diagnostic_count = 0;
    tc_log_set_callback(capture_vertex_contract_diagnostic);
    CHECK(plan() == Rejection::MeshVertexInputMismatch);
    CHECK(plan() == Rejection::MeshVertexInputMismatch);
    tc_log_set_callback(nullptr);
    CHECK(palette_diagnostic_count == 1u);

    vertices[3].joints[1] = 127;
    vertices[3].weights[0] = vertices[3].weights[1] = 0.5f;
    publish_geometry();
    CHECK(plan() == Rejection::MeshVertexInputMismatch);
    vertices[3].joints[0] = 0;
    vertices[3].weights[0] = 1;
    vertices[3].weights[1] = 0;
    publish_geometry();
    payload.skinning_matrix_count = 1;
    CHECK(plan() == Rejection::None);
    REQUIRE(tc_mesh_release(payload.mesh_handle));
    tc_mesh_shutdown();
    tc_shader_shutdown();
}

TEST_CASE("RenderItem planner assembles surface consumers without fallback") {
    tc_shader_init();
    tc_mesh_init();
    tc_surface_contract_registry_clear();

    const tc_surface_contract_desc descriptor = {
        TC_SURFACE_CONTRACT_DESCRIPTOR_ABI_VERSION,
        {"test.surface.planner", 1u},
        "Planner surface",
        "PlannerSurface",
        kPlannerSurfaceInterface,
        "test.surface.planner@1:interface:v1",
    };
    REQUIRE(tc_surface_contract_registry_register("termin-render-core-item-tests", &descriptor));
    termin::TcShader candidate = planner_surface_producer();
    REQUIRE(candidate.is_valid());
    REQUIRE(candidate.has_surface_producer());

    tc_render_item item{};
    item.kind = TC_RENDER_ITEM_KIND_MESH;
    item.flags = TC_RENDER_ITEM_FLAG_HAS_MODEL_MATRIX;
    const tc_mesh_handle mesh_handle = tc_mesh_create("surface-consumer-render-item-planner-test");
    REQUIRE(!tc_mesh_handle_is_invalid(mesh_handle));
    REQUIRE(publish_layout(mesh_handle, tc_vertex_layout_pos_normal_uv_tangent()));
    item.payload.mesh.mesh_handle = mesh_handle;
    tc_material_phase phase{};

    termin::MaterialPipelinePassContract shader_contract = planner_surface_pass(1u);
    termin::RenderItemTaskPlanningContract contract{};
    contract.phase = TC_PHASE_OPAQUE;
    contract.material_phase_policy = termin::RenderItemMaterialPhasePolicy::Required;
    contract.provided_input_mask = termin::render_item_task_input_bit(termin::RenderItemTaskInput::DrawContext);
    contract.required_input_mask = termin::render_item_task_input_bit(termin::RenderItemTaskInput::DrawContext);
    contract.accepted_vertex_transform_kind_mask =
        termin::render_item_vertex_transform_kind_bit(termin::VertexTransformKind::StaticMesh);
    contract.shader_contract = &shader_contract;
    contract.debug_pass_name = "SurfacePlanner";

    termin::RenderItemTaskPlanningRequest request{};
    request.item = &item;
    request.material_phase = &phase;
    request.candidate_shader = candidate.handle;
    request.contract = &contract;

    termin::RenderTaskList tasks;
    termin::RenderItemTaskPlanningResult accepted = termin::plan_render_item_task(request, tasks);
    REQUIRE(accepted.accepted());
    REQUIRE(tasks.size() == 1u);
    const tc_shader_handle final_shader = tasks.at(accepted.task_index).final_shader;
    CHECK_FALSE(tc_shader_handle_eq(final_shader, candidate.handle));
    REQUIRE(tc_shader_is_valid(final_shader));
    const auto selected = tasks.at(accepted.task_index).final_shader_read();
    CHECK(tc_shader_is_executable(selected.get()));
    CHECK(std::string(selected->fragment_source).find("consume_planner_surface") !=
          std::string::npos);

    termin::MaterialPipelinePassContract incompatible = planner_surface_pass(2u);
    contract.shader_contract = &incompatible;
    termin::RenderTaskList rejected_tasks;
    termin::RenderItemTaskPlanningResult rejected = termin::plan_render_item_task(request, rejected_tasks);
    CHECK(rejected.rejection == termin::RenderItemTaskRejection::ShaderPlanningRejected);
    CHECK(rejected_tasks.empty());
    CHECK(rejected.detail != nullptr);
    CHECK(std::strcmp(rejected.detail, "failed to assemble the mesh shader") == 0);

    tc_surface_contract_registry_clear();
    REQUIRE(tc_mesh_release(mesh_handle));
    tc_mesh_shutdown();
    tc_shader_shutdown();
}

TEST_CASE("Slang position and UV inputs read the mesh UV offset for whole and section draws") {
    class LayoutDevice : public termin::test::ExecutionRecordingDevice {
    public:
        tgfx::VertexLayoutDesc layout{};
        std::pair<tgfx::BufferHandle, tgfx::BufferHandle> ensure_tc_mesh(const tc_mesh*) override {
            return {tgfx::BufferHandle{1}, tgfx::BufferHandle{2}};
        }
        tgfx::PipelineHandle create_pipeline(const tgfx::PipelineDesc& desc) override {
            if (desc.vertex_layouts.size() == 1) layout = desc.vertex_layouts.front();
            return tgfx::PipelineHandle{1};
        }
    };

    tc_shader_init();
    tc_shader_contract_vertex_input inputs[3]{};
    std::snprintf(inputs[0].semantic, sizeof(inputs[0].semantic), "position");
    inputs[0].type = TC_SHADER_CONTRACT_VALUE_FLOAT3;
    std::snprintf(inputs[1].semantic, sizeof(inputs[1].semantic), "uv");
    inputs[1].type = TC_SHADER_CONTRACT_VALUE_FLOAT2;
    std::snprintf(inputs[2].semantic, sizeof(inputs[2].semantic), "normal");
    inputs[2].type = TC_SHADER_CONTRACT_VALUE_FLOAT3;
    for (auto& input : inputs) input.required = 1;
    tc_shader_contract_desc contract{};
    contract.source_kind = TC_SHADER_CONTRACT_SOURCE_DECLARED;
    contract.vertex_inputs = inputs;
    contract.vertex_input_count = 2;
    termin::TcShaderCreateInfo info{};
    info.sources.vertex = R"(
struct VertexInput { float3 position : POSITION; float2 uv : TEXCOORD0; };
struct VertexOutput { float4 position : SV_Position; float2 uv : TEXCOORD0; };
[shader("vertex")] VertexOutput vs_main(VertexInput v) {
    VertexOutput o; o.position = float4(v.position, 1); o.uv = v.uv; return o;
})";
    info.sources.fragment = R"(
[shader("fragment")] float4 fs_main(float2 uv : TEXCOORD0) : SV_Target0 { return float4(uv, 0, 1); }
)";
    info.sources.vertex_entry = "vs_main";
    info.sources.fragment_entry = "fs_main";
    info.sources.name = "position-uv-gradient";
    info.language = TC_SHADER_LANGUAGE_SLANG;
    info.declared_contract = &contract;
    auto shader = termin::TcShader::from_sources(info);
    REQUIRE(shader.is_valid());
    const auto before = shader.read();
    const auto view = termin::material_mesh_vertex_input_for_shader(
        before.get(), termin::MaterialMeshVertexInput::FullMaterial);
    tc_mesh mesh{};
    mesh.layout = tc_vertex_layout_pos_normal_uv();
    mesh.index_count = 3;
    tc_submesh section{};
    section.index_count = 3;
    mesh.submeshes = &section;
    mesh.submesh_count = 1;
    for (bool indexed_section : {false, true}) {
        LayoutDevice device;
        tgfx::PipelineCache cache(device);
        tgfx::RenderContext2 ctx(device, cache);
        ctx.begin_frame();
        tgfx::RenderPassDesc pass;
        pass.colors.resize(1);
        tgfx::TextureDesc target;
        target.usage = tgfx::TextureUsage::ColorAttachment;
        pass.colors[0].texture = device.create_texture(target);
        REQUIRE(ctx.begin_pass(pass));
        ctx.bind_shader(tgfx::ShaderHandle{1}, tgfx::ShaderHandle{2});
        REQUIRE(indexed_section ? termin::draw_material_pipeline_submesh(ctx, &mesh, 0, view)
                                : termin::draw_material_pipeline_mesh(ctx, &mesh, view));
        ctx.end_pass();
        ctx.end_frame();
        const auto& layout = device.layout;
        REQUIRE_EQ(layout.attribute_count, 2u);
        CHECK_EQ(layout.stride, mesh.layout.stride);
        CHECK_EQ(layout.attributes[0].offset, 0u);
        CHECK_EQ(layout.attributes[1].offset, 6u * sizeof(float));
        CHECK(layout.attributes[1].format == tgfx::VertexFormat::Float2);
        CHECK_EQ(layout.attributes[1].location, 1u);
        CHECK(layout.use_shader_input_locations);
    }
    contract.vertex_input_count = 3;
    auto edit = shader.edit();
    REQUIRE(tc_shader_set_contract(edit.get(), &contract));
    REQUIRE(edit.commit());
    const auto after = shader.read();
    CHECK(termin::material_mesh_vertex_input_for_shader(after.get(), termin::MaterialMeshVertexInput::Position) ==
          termin::MaterialMeshVertexInput::FullMaterial);
    tc_shader_shutdown();
}

TEST_CASE("RenderItem planner preserves a compact authored static vertex contract") {
    tc_shader_init();
    tc_material_init();
    tc_mesh_init();

    termin::TcShaderCreateInfo create_info{};
    create_info.sources.vertex = R"(
struct VertexInput { float3 position : POSITION; };
struct VertexOutput { float4 position : SV_Position; float2 coords : TEXCOORD0; };
[shader("vertex")]
VertexOutput vs_main(VertexInput input) {
    VertexOutput output;
    output.position = float4(input.position, 1.0);
    output.coords = input.position.xy;
    return output;
}
)";
    create_info.sources.fragment = R"(
struct FragmentOutput { float4 color : SV_Target0; };
[shader("fragment")]
FragmentOutput fs_main() {
    FragmentOutput output;
    output.color = float4(0.15, 0.9, 1.0, 0.35);
    return output;
}
)";
    create_info.sources.name = "static-position-debug-material";
    create_info.sources.vertex_entry = "vs_main";
    create_info.sources.fragment_entry = "fs_main";
    create_info.language = TC_SHADER_LANGUAGE_SLANG;
    create_info.artifact_policy = TC_SHADER_ARTIFACT_REQUIRED;

    const auto inputs = termin::slang_vertex_inputs(create_info.sources.vertex, create_info.sources.vertex_entry);
    REQUIRE(inputs.size() == 1);
    tc_shader_contract_desc shader_contract_desc{};
    shader_contract_desc.source_kind = TC_SHADER_CONTRACT_SOURCE_DECLARED;
    shader_contract_desc.vertex_inputs = inputs.data();
    shader_contract_desc.vertex_input_count = 1;
    create_info.declared_contract = &shader_contract_desc;
    termin::TcMaterialPhaseFromSourcesInfo phase_info{};
    phase_info.shader = create_info;
    phase_info.phase_mark = "editor_debug_transparent";
    phase_info.state = tc_render_state_transparent();
    termin::TcMaterial material =
        termin::TcMaterial::create("static-position-debug-material", "static-position-debug-material-test");
    REQUIRE(material.is_valid());
    auto draft = material.edit();
    REQUIRE(draft.add_phase_from_sources(phase_info));
    REQUIRE(draft.commit());
    auto retained = material.read();
    const tc_material_phase* phase = retained.default_phase();
    REQUIRE(phase != nullptr);
    termin::TcShader candidate(phase->shader);
    REQUIRE(candidate.is_valid());
    const auto original = candidate.read();
    REQUIRE(tc_shader_has_contract(original.get()));

    tc_render_item item{};
    item.kind = TC_RENDER_ITEM_KIND_MESH;
    item.flags = TC_RENDER_ITEM_FLAG_HAS_MODEL_MATRIX;
    const tc_mesh_handle mesh_handle = tc_mesh_create("static-position-debug-material-mesh");
    REQUIRE(!tc_mesh_handle_is_invalid(mesh_handle));
    REQUIRE(publish_layout(mesh_handle, tc_vertex_layout_pos()));
    item.payload.mesh.mesh_handle = mesh_handle;
    termin::MaterialPipelinePassContract shader_contract{};
    shader_contract.debug_name = "static_color";
    shader_contract.allows_authored_vertex_stage = true;
    shader_contract.required_material_fragment_input = termin::material_pipeline_standard_material_fragment_interface();
    shader_contract.vertex_output_adapter = termin::material_pipeline_standard_material_vertex_output_adapter();
    shader_contract.static_vertex_transform = termin::material_pipeline_make_static_mesh_vertex_transform_provider(
        "static", termin::MeshVertexTransformProfile::Material, "draw_data.u_model");

    termin::RenderItemTaskPlanningContract contract{};
    contract.phase = TC_PHASE_OPAQUE;
    contract.material_phase_policy = termin::RenderItemMaterialPhasePolicy::Required;
    contract.provided_input_mask = termin::render_item_task_input_bit(termin::RenderItemTaskInput::DrawContext);
    contract.required_input_mask = termin::render_item_task_input_bit(termin::RenderItemTaskInput::DrawContext);
    contract.accepted_vertex_transform_kind_mask =
        termin::render_item_vertex_transform_kind_bit(termin::VertexTransformKind::StaticMesh);
    contract.shader_contract = &shader_contract;
    contract.debug_pass_name = "static_color";

    termin::RenderItemTaskPlanningRequest request{};
    request.item = &item;
    request.material_phase = phase;
    request.candidate_shader = candidate.handle;
    request.contract = &contract;

    termin::RenderTaskList tasks;
    termin::RenderItemTaskPlanningResult result = termin::plan_render_item_task(request, tasks);
    REQUIRE(result.accepted());
    REQUIRE_EQ(tasks.size(), 1u);
    const termin::RenderTask& task = tasks.at(result.task_index);
    CHECK(tc_shader_handle_eq(task.final_shader, candidate.handle));
    const auto selected = task.final_shader_read();
    CHECK(termin::material_mesh_vertex_input_for_shader(selected.get(),
                                                        termin::MaterialMeshVertexInput::FullMaterial) ==
          termin::MaterialMeshVertexInput::Position);

    termin::RenderItemCollection captured;
    auto emitted = item;
    emitted.material_phase = phase;
    REQUIRE(captured.retain_material(emitted));
    REQUIRE(captured.retain_mesh(emitted.payload.mesh));

    termin::MaterialPipelinePassContract multiview_contract = shader_contract;
    multiview_contract.debug_name = "multiview_color";
    multiview_contract.allows_authored_vertex_stage = false;
    multiview_contract.vertex_output_adapter = termin::material_pipeline_multiview_material_vertex_output_adapter();
    contract.shader_contract = &multiview_contract;
    termin::RenderTaskList multiview_tasks;
    termin::RenderItemTaskPlanningResult multiview_result =
        termin::plan_render_item_task(request, multiview_tasks);
    CHECK(multiview_result.rejection == termin::RenderItemTaskRejection::MeshVertexInputMismatch);
    CHECK(multiview_tasks.empty());

    contract.shader_contract = &shader_contract;
    const auto textured_inputs = termin::slang_vertex_inputs(
        "float4 vs_main(float3 p : POSITION, float2 uv : TEXCOORD0) : SV_Position { return float4(p.xy + uv, p.z, 1); }",
        "vs_main");
    REQUIRE(textured_inputs.size() == 2);
    shader_contract_desc.vertex_inputs = textured_inputs.data();
    shader_contract_desc.vertex_input_count = 2;
    auto edit = candidate.edit();
    REQUIRE(tc_shader_set_contract(edit.get(), &shader_contract_desc));
    REQUIRE(edit.commit());
    // An existing task continues to use the exact authored ABI it selected.
    const auto previous = task.final_shader_read();
    CHECK(previous.get() == original.get());
    CHECK(previous->version != candidate.version());

    // Both planning and actual submission must still see the position-only
    // program, even though its handle now resolves to the textured shader.
    auto delayed = request;
    delayed.item = &emitted;
    termin::RenderTaskList old_tasks;
    REQUIRE(termin::plan_render_item_task(delayed, old_tasks).accepted());
    const auto old_shader = old_tasks.at(0).final_shader_read();
    REQUIRE(old_shader.get() == original.get());
    class ShaderRecordingDevice final : public termin::test::ExecutionRecordingDevice {
    public:
        const tc_shader* bound = nullptr;
        std::pair<tgfx::BufferHandle, tgfx::BufferHandle> ensure_tc_mesh(const tc_mesh*) override {
            return {tgfx::BufferHandle{1}, tgfx::BufferHandle{2}};
        }
        bool ensure_tc_shader(const tc_shader* source, tgfx::ShaderHandle* vs, tgfx::ShaderHandle* fs,
                              std::shared_ptr<const tc_shader>* resolved,
                              const tgfx::PreparedShader*) override {
            bound = source;
            *vs = tgfx::ShaderHandle{1};
            *fs = tgfx::ShaderHandle{2};
            *resolved = std::shared_ptr<const tc_shader>(tc_shader_clone(source), tc_shader_free_clone);
            return static_cast<bool>(*resolved);
        }
    };
    {
        ShaderRecordingDevice device;
        tgfx::PipelineCache cache(device);
        tgfx::RenderContext2 ctx(device, cache);
        ctx.begin_frame();
        tgfx::RenderPassDesc pass;
        pass.colors.resize(1);
        tgfx::TextureDesc target;
        target.usage = tgfx::TextureUsage::ColorAttachment;
        pass.colors[0].texture = device.create_texture(target);
        REQUIRE(ctx.begin_pass(pass));
        termin::RenderItemDrawSubmitRequest submit{};
        submit.device = &device;
        submit.shader_handle = old_tasks.at(0).final_shader;
        submit.shader = old_shader.get();
        REQUIRE(termin::submit_render_item_draw(ctx, emitted, submit));
        CHECK(device.bound == original.get());
        submit.shader = nullptr;
        device.bound = nullptr;
        REQUIRE(termin::submit_render_item_draw(ctx, emitted, submit));
        CHECK(device.bound == original.get());
        ctx.end_pass();
        ctx.end_frame();
    }
    captured.clear();
    const auto layout = tc_vertex_layout_pos_normal();
    const float vertices[3][6]{};
    const uint32_t indices[] = {0, 1, 2};
    REQUIRE(tc_mesh_set_data(mesh_handle, vertices, 3, &layout, indices, 3, "NoTexCoords"));
    termin::RenderTaskList rejected;
    missing_uv_diagnostic = false;
    tc_log_set_callback(capture_vertex_contract_diagnostic);
    auto missing_uv = termin::plan_render_item_task(request, rejected);
    tc_log_set_callback(nullptr);
    CHECK(missing_uv.rejection == termin::RenderItemTaskRejection::MeshVertexInputMismatch);
    CHECK(rejected.empty());
    CHECK(missing_uv_diagnostic);
    REQUIRE(tc_mesh_release(mesh_handle));
    retained = {};
    material = {};

    tc_mesh_shutdown();
    tc_material_shutdown();
    tc_shader_shutdown();
}

TEST_CASE("RenderItem task planner delegates final shader selection to the encoder hook") {
    constexpr uint32_t test_kind = 0x7fff0004u;
    termin::unregister_render_item_draw_encoder(test_kind, test_encoder, nullptr);

    termin::RenderItemDrawEncoderDesc desc{};
    desc.encode = test_encoder;
    auto candidate = termin::TcShader::adopt(tc_shader_create("encoder-candidate"));
    auto selected = termin::TcShader::adopt(tc_shader_create("encoder-selected"));
    desc.user_data = &selected;
    desc.plan_task_shader = selecting_test_shader_planner;
    desc.debug_name = "selecting_test_encoder";
    desc.capabilities.phase_mask = TC_PHASE_OPAQUE;
    REQUIRE(termin::register_render_item_draw_encoder(test_kind, desc));

    tc_render_item item{};
    item.kind = test_kind;
    termin::MaterialPipelinePassContract shader_contract{};
    termin::RenderItemTaskPlanningContract contract{};
    contract.phase = TC_PHASE_OPAQUE;
    contract.shader_contract = &shader_contract;
    contract.debug_pass_name = "shader_planner_hook_test";

    termin::RenderItemTaskPlanningRequest request{};
    request.item = &item;
    request.candidate_shader = candidate.handle;
    request.contract = &contract;

    termin::RenderTaskList tasks;
    auto result = termin::plan_render_item_task(request, tasks);
    REQUIRE(result.accepted());
    const termin::RenderTask& task = tasks.at(result.task_index);
    CHECK(tc_shader_handle_eq(task.final_shader, selected.handle));
    CHECK(task.final_shader_owner().is_pinned());

    CHECK(termin::unregister_render_item_draw_encoder(test_kind, test_encoder, &selected));
}

TEST_CASE("RenderItem task shaders can be retained by pass draw-call caches") {
    constexpr uint32_t test_kind = 0x7fff0005u;
    constexpr const char* shader_uuid = "termin-render-core-task-owned-shader-test";
    termin::unregister_render_item_draw_encoder(test_kind, test_encoder, nullptr);
    tc_shader_handle stale = tc_shader_find(shader_uuid);
    if (!tc_shader_handle_is_invalid(stale)) {
        tc_shader_destroy(stale);
    }

    termin::RenderItemDrawEncoderDesc desc{};
    desc.encode = test_encoder;
    desc.plan_task_shader = owning_test_shader_planner;
    desc.debug_name = "owning_test_encoder";
    desc.capabilities.phase_mask = TC_PHASE_OPAQUE;
    REQUIRE(termin::register_render_item_draw_encoder(test_kind, desc));

    tc_render_item item{};
    item.kind = test_kind;
    termin::RenderItemTaskPlanningContract contract{};
    contract.phase = TC_PHASE_OPAQUE;
    contract.debug_pass_name = "owned_shader_planner_test";

    termin::RenderItemTaskPlanningRequest request{};
    request.item = &item;
    request.contract = &contract;

    tc_shader_handle planned_handle = tc_shader_handle_invalid();
    termin::TcShader cached_shader;
    {
        termin::RenderTaskList tasks;
        auto result = termin::plan_render_item_task(request, tasks);
        REQUIRE(result.accepted());
        planned_handle = tasks.at(result.task_index).final_shader;
        CHECK(tasks.at(result.task_index).final_shader_owner().is_pinned());
        CHECK(tasks.at(result.task_index).shader_usage_count == 1u);
        CHECK(tc_shader_handle_eq(tasks.at(result.task_index).shader_usages[0], planned_handle));
        cached_shader = tasks.at(result.task_index).final_shader_owner();
    }
    CHECK(cached_shader.is_valid());
    CHECK(cached_shader.fragment_source() == "void main() {}");
    cached_shader = termin::TcShader();
    CHECK(!tc_shader_is_valid(planned_handle));

    CHECK(termin::unregister_render_item_draw_encoder(test_kind, test_encoder, nullptr));
}

TEST_CASE("RenderItem task planner rejects material input transform and output mismatches") {
    tc_render_item item{};
    item.kind = TC_RENDER_ITEM_KIND_MESH;
    item.flags = TC_RENDER_ITEM_FLAG_HAS_SKINNING_MATRICES;

    termin::RenderItemTaskPlanningContract contract{};
    contract.phase = TC_PHASE_OPAQUE;
    contract.material_phase_policy = termin::RenderItemMaterialPhasePolicy::Required;
    contract.provided_input_mask = termin::render_item_task_input_bit(termin::RenderItemTaskInput::DrawContext);
    contract.accepted_vertex_transform_kind_mask =
        termin::render_item_vertex_transform_kind_bit(termin::VertexTransformKind::StaticMesh);
    contract.debug_pass_name = "planner_rejection_test";

    termin::RenderItemTaskPlanningRequest request{};
    request.item = &item;
    request.contract = &contract;
    auto candidate = termin::TcShader::adopt(tc_shader_create("rejection-test-candidate"));
    request.candidate_shader = candidate.handle;
    termin::RenderTaskList tasks;

    auto missing_phase = termin::plan_render_item_task(request, tasks);
    CHECK(missing_phase.rejection == termin::RenderItemTaskRejection::MaterialPhaseRequired);
    CHECK(tasks.empty());

    tc_material_phase phase{};
    request.material_phase = &phase;
    contract.material_phase_policy = termin::RenderItemMaterialPhasePolicy::Forbidden;
    auto forbidden_phase = termin::plan_render_item_task(request, tasks);
    CHECK(forbidden_phase.rejection == termin::RenderItemTaskRejection::MaterialPhaseForbidden);
    CHECK(tasks.empty());

    contract.material_phase_policy = termin::RenderItemMaterialPhasePolicy::Required;
    contract.provided_input_mask = 0u;
    auto missing_input = termin::plan_render_item_task(request, tasks);
    CHECK(missing_input.rejection == termin::RenderItemTaskRejection::RequiredInputMissing);
    CHECK(tasks.empty());

    contract.provided_input_mask = termin::render_item_task_input_bit(termin::RenderItemTaskInput::DrawContext);
    contract.required_input_mask = termin::render_item_task_input_bit(termin::RenderItemTaskInput::OverrideColor);
    auto unsupported_input = termin::plan_render_item_task(request, tasks);
    CHECK(unsupported_input.rejection == termin::RenderItemTaskRejection::RequiredInputUnsupported);
    CHECK(tasks.empty());

    contract.required_input_mask = 0u;
    auto unsupported_transform = termin::plan_render_item_task(request, tasks);
    CHECK(unsupported_transform.rejection == termin::RenderItemTaskRejection::PassVertexTransformUnsupported);
    CHECK(tasks.empty());

    item.flags = 0u;
    contract.accepted_vertex_transform_kind_mask = UINT64_MAX;
    contract.phase = TC_PHASE_OPAQUE | TC_PHASE_SHADOW;
    auto unsupported_output = termin::plan_render_item_task(request, tasks);
    CHECK(unsupported_output.rejection == termin::RenderItemTaskRejection::PassOutputUnsupported);
    CHECK(tasks.empty());
}

TEST_CASE("RenderItem inline uniform owns validated item-local bytes") {
    tc_render_item item{};
    const std::array<uint32_t, 4> payload{{1u, 2u, 3u, 4u}};
    REQUIRE(termin::set_render_item_inline_uniform(
        item, "chrono_effect_draw", payload.data(), static_cast<uint32_t>(sizeof(payload))));
    CHECK((item.flags & TC_RENDER_ITEM_FLAG_HAS_INLINE_UNIFORM) != 0u);
    CHECK(std::strcmp(item.inline_uniform.name, "chrono_effect_draw") == 0);
    CHECK(item.inline_uniform.size == sizeof(payload));
    CHECK(std::memcmp(item.inline_uniform.data, payload.data(), sizeof(payload)) == 0);

    std::array<uint8_t, TC_RENDER_ITEM_INLINE_UNIFORM_DATA_CAPACITY + 1u> oversized{};
    CHECK(!termin::set_render_item_inline_uniform(
        item, "too_large", oversized.data(), static_cast<uint32_t>(oversized.size())));
}
