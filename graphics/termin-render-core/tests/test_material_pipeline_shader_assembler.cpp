#include "guard_main.h"

GUARD_TEST_MAIN();

#include <algorithm>
#include <cstdio>
#include <cstring>
#include <string>
#include <utility>

#include <tcbase/tc_log.h>
#include <termin/render/material_pipeline.hpp>
#include <termin/render/material_pipeline_shader_assembler.hpp>

namespace {

    using Diagnostic = termin::MaterialPipelineDiagnosticCode;
    using MeshInput = termin::MaterialMeshVertexInput;
    using Profile = termin::MeshVertexTransformProfile;
    using Transform = termin::VertexTransformKind;

    struct ShaderRegistry {
        ShaderRegistry() { tc_shader_init(); }
        ~ShaderRegistry() { tc_shader_shutdown(); }
    };

    int stale_shader_log_count = 0;

    void capture_stale_shader_log(tc_log_level level, const char* message) {
        if (level == TC_LOG_ERROR && message &&
            std::strstr(message, "stale resource handle dereference: type=tc_shader")) {
            ++stale_shader_log_count;
        }
    }

    constexpr const char* kVertexSource = R"(
import termin_prelude;
struct VertexOutput { float4 position : SV_Position; };
[shader("vertex")]
VertexOutput vs_main() {
    VertexOutput output;
    output.position = float4(0.0, 0.0, 0.0, 1.0);
    return output;
}
)";

    constexpr const char* kPositionVertexSource = R"(
import termin_prelude;
struct VertexInput { float3 position : POSITION; };
struct VertexOutput { float4 position : SV_Position; };
[shader("vertex")]
VertexOutput vs_main(VertexInput input) {
    VertexOutput output;
    output.position = float4(input.position, 1.0);
    return output;
}
)";

    constexpr const char* kFragmentSource = R"(
struct FragmentOutput { float4 color : SV_Target0; };
[shader("fragment")]
FragmentOutput fs_main() {
    FragmentOutput output;
    output.color = float4(1.0, 1.0, 1.0, 1.0);
    return output;
}
)";

    constexpr const char* kStandardNormalFragmentSource = R"(
struct FragmentInput
{
    float4 screen_pos : SV_Position;
    float3 world_pos : TEXCOORD0;
    float3 normal_world : TEXCOORD1;
};

struct FragmentOutput { float4 color : SV_Target0; };

[shader("fragment")]
FragmentOutput fs_main(FragmentInput input)
{
    FragmentOutput output;
    float3 n = normalize(input.normal_world);
    output.color = float4(n * 0.5 + 0.5, 1.0);
    return output;
}
)";

    constexpr const char* kTestSurfaceInterface = R"(
struct TerminTestSurface {
    float3 color;
};
)";

    constexpr const char* kTestSurfaceEvaluator = R"(
struct FragmentInput {
    float4 screen_pos : SV_Position;
    float3 world_pos : TEXCOORD0;
    float3 normal_world : TEXCOORD1;
};

TerminTestSurface evaluate_test_surface(FragmentInput input) {
    TerminTestSurface surface;
    surface.color = abs(input.normal_world) + input.world_pos * 0.0;
    return surface;
}
)";

    constexpr const char* kTestSurfaceConsumerA = R"(
struct FragmentOutput { float4 color : SV_Target0; };
[shader("fragment")]
FragmentOutput consume_test_surface_a(FragmentInput input) {
    TerminTestSurface surface = evaluate_test_surface(input);
    FragmentOutput output;
    output.color = float4(surface.color, 1.0);
    return output;
}
)";

    constexpr const char* kTestSurfaceConsumerB = R"(
struct FragmentOutput { float4 color : SV_Target0; };
[shader("fragment")]
FragmentOutput consume_test_surface_b(FragmentInput input) {
    TerminTestSurface surface = evaluate_test_surface(input);
    FragmentOutput output;
    output.color = float4(surface.color.bgr, 1.0);
    return output;
}
)";

    bool contract_has_vertex_input(const tc_shader_contract_view& view, const char* semantic) {
        for (uint32_t i = 0; i < view.vertex_input_count; ++i) {
            if (std::strcmp(view.vertex_inputs[i].semantic, semantic) == 0) {
                return true;
            }
        }
        return false;
    }

    const tc_shader_resource_requirement* contract_resource(const tc_shader_contract_view& view, const char* name) {
        for (uint32_t i = 0; i < view.resource_count; ++i) {
            if (std::strcmp(view.resources[i].name, name) == 0) {
                return &view.resources[i];
            }
        }
        return nullptr;
    }

    termin::TcShader fragment_shader(const char* source, const char* name) {
        termin::TcShaderCreateInfo create_info{};
        create_info.sources.vertex = "";
        create_info.sources.fragment = source;
        create_info.sources.name = name;
        create_info.sources.fragment_entry = "fs_main";
        create_info.language = TC_SHADER_LANGUAGE_SLANG;
        create_info.artifact_policy = TC_SHADER_ARTIFACT_REQUIRED;
        termin::TcShader shader = termin::TcShader::from_sources(create_info);
        REQUIRE(shader.is_valid());
        return shader;
    }

    termin::MaterialPipelineMaterialContract material_contract() {
        auto shader = fragment_shader(kFragmentSource, "assembler-material-fragment");
        auto edit = shader.edit();
        REQUIRE(edit.get() != nullptr);
        tc_shader_set_feature(edit.get(), TC_SHADER_FEATURE_LIGHTING_UBO);

        tc_shader_resource_binding resources[2]{};
        std::snprintf(resources[0].name, sizeof(resources[0].name), "%s", TC_SHADER_RESOURCE_MATERIAL);
        resources[0].kind = TC_SHADER_RESOURCE_CONSTANT_BUFFER;
        resources[0].scope = TC_SHADER_RESOURCE_SCOPE_MATERIAL;
        resources[0].set = TC_SHADER_RESOURCE_SET_DEFAULT;
        resources[0].binding = 1;
        resources[0].stage_mask = TC_SHADER_STAGE_VERTEX | TC_SHADER_STAGE_FRAGMENT;
        resources[0].size = 64;

        std::snprintf(resources[1].name, sizeof(resources[1].name), "%s", "draw_data");
        resources[1].kind = TC_SHADER_RESOURCE_CONSTANT_BUFFER;
        resources[1].scope = TC_SHADER_RESOURCE_SCOPE_DRAW;
        resources[1].set = TC_SHADER_RESOURCE_SET_DEFAULT;
        resources[1].binding = 24;
        resources[1].stage_mask = TC_SHADER_STAGE_VERTEX;
        resources[1].size = 64;

        REQUIRE(tc_shader_set_resource_layout(edit.get(), resources, 2));
        REQUIRE(edit.commit());

        return termin::material_pipeline_material_contract_from_shader(
            shader, termin::material_pipeline_standard_material_fragment_interface());
    }

    termin::MaterialPipelinePassContract material_pass_contract();

    void register_test_surface_contract(const char* source_identity) {
        const tc_surface_contract_desc descriptor = {
            TC_SURFACE_CONTRACT_DESCRIPTOR_ABI_VERSION,
            {"test.surface.synthetic", 1u},
            "Synthetic test surface",
            "TerminTestSurface",
            kTestSurfaceInterface,
            source_identity,
        };
        REQUIRE(tc_surface_contract_registry_register("termin-render-core-tests", &descriptor));
    }

    struct SurfaceRegistry : ShaderRegistry {
        SurfaceRegistry() {
            tc_surface_contract_registry_clear();
            register_test_surface_contract("test.surface.synthetic@1:interface:v1");
        }
        ~SurfaceRegistry() { tc_surface_contract_registry_clear(); }
    };

    termin::MaterialPipelineMaterialContract
    surface_material_contract(const char* uuid = "assembler-test-surface-producer",
                              const char* vertex = "",
                              const char* vertex_entry = "main",
                              uint32_t material_stages = TC_SHADER_STAGE_FRAGMENT) {
        tc_shader_fragment_input inputs[2]{};
        std::snprintf(inputs[0].semantic, sizeof(inputs[0].semantic), "%s", "world_pos");
        inputs[0].type = TC_SHADER_CONTRACT_VALUE_FLOAT3;
        std::snprintf(inputs[1].semantic, sizeof(inputs[1].semantic), "%s", "normal_world");
        inputs[1].type = TC_SHADER_CONTRACT_VALUE_FLOAT3;

        tc_shader_resource_requirement resources[1]{};
        std::snprintf(resources[0].name, sizeof(resources[0].name), "%s", TC_SHADER_RESOURCE_MATERIAL);
        resources[0].kind = TC_SHADER_RESOURCE_CONSTANT_BUFFER;
        resources[0].scope = TC_SHADER_RESOURCE_SCOPE_MATERIAL;
        resources[0].stage_mask = material_stages;
        resources[0].size = 32u;

        const tc_shader_surface_producer_desc producer = {
            TC_SHADER_SURFACE_PRODUCER_SCHEMA_VERSION,
            "test.surface.synthetic",
            1u,
            "TerminTestSurface",
            "evaluate_test_surface",
            kTestSurfaceEvaluator,
            "test.surface.synthetic@1:evaluator:v1",
            inputs,
            2u,
            resources,
            1u,
        };

        termin::TcShaderCreateInfo create_info{};
        create_info.sources.vertex = vertex;
        create_info.sources.vertex_entry = vertex_entry;
        create_info.sources.fragment = kTestSurfaceEvaluator;
        create_info.sources.name = "assembler-test-surface-producer";
        create_info.sources.fragment_entry = "evaluate_test_surface";
        create_info.uuid = uuid;
        create_info.language = TC_SHADER_LANGUAGE_SLANG;
        create_info.artifact_policy = TC_SHADER_ARTIFACT_REQUIRED;
        create_info.surface_producer = &producer;
        termin::TcShader shader = termin::TcShader::from_sources(create_info);
        REQUIRE(shader.is_valid());
        REQUIRE(shader.has_surface_producer());
        return termin::material_pipeline_material_contract_from_shader(shader);
    }

    termin::MaterialPipelinePassContract
    surface_consumer_pass(const char* debug_name, const char* source = kTestSurfaceConsumerA,
                          const char* entry = "consume_test_surface_a", const char* source_identity = "consumer:a:v1") {
        termin::MaterialPipelinePassContract pass = material_pass_contract();
        pass.debug_name = debug_name;
        pass.fragment_composition = termin::MaterialFragmentComposition::SurfaceConsumer;
        termin::MaterialSurfaceConsumerContract consumer{};
        consumer.accepted_surface = {"test.surface.synthetic", 1u};
        consumer.consumer_source = source;
        consumer.fragment_entry = entry;
        consumer.source_identity = source_identity;
        consumer.required_fragment_input.semantics.push_back({"world_pos", termin::MaterialPipelineValueType::Float3});
        consumer.resources.push_back({
            {
                std::string(debug_name) + "_output",
                TC_SHADER_RESOURCE_STORAGE_TEXTURE,
                TC_SHADER_RESOURCE_SCOPE_PASS,
                TC_SHADER_STAGE_FRAGMENT,
                0u,
            },
            termin::MaterialPipelineResourceOwner::Pass,
        });
        pass.surface_consumer = std::move(consumer);
        return pass;
    }

    termin::MaterialPipelinePassContract material_pass_contract() {
        termin::MaterialPipelinePassContract contract;
        contract.debug_name = "assembler_material_pass";
        contract.allows_authored_vertex_stage = true;
        contract.required_material_fragment_input = termin::material_pipeline_standard_material_fragment_interface();
        contract.vertex_output_adapter = termin::material_pipeline_standard_material_vertex_output_adapter();
        contract.static_vertex_transform = termin::material_pipeline_make_static_mesh_vertex_transform_provider(
            "static", Profile::Material, "draw_data.u_model");
        contract.skinned_vertex_transform = termin::material_pipeline_make_skinned_mesh_vertex_transform_provider(
            "skinned", Profile::Material, "draw_data.u_model");
        contract.static_vertex_transform->resources.push_back(
            termin::material_pipeline_draw_resource_decl("draw_data", TC_SHADER_STAGE_VERTEX, 64u));
        contract.skinned_vertex_transform->resources.push_back(
            termin::material_pipeline_draw_resource_decl("draw_data", TC_SHADER_STAGE_VERTEX, 64u));
        contract.foliage_vertex_transform =
            termin::material_pipeline_make_foliage_material_vertex_transform_provider("foliage");
        return contract;
    }

    termin::MaterialFragmentInterface world_position_interface() {
        termin::MaterialFragmentInterface interface;
        interface.semantics.push_back({"world_pos", termin::MaterialPipelineValueType::Float3});
        return interface;
    }

    termin::MaterialFragmentInterface world_position_normal_interface() {
        termin::MaterialFragmentInterface interface = world_position_interface();
        interface.semantics.push_back({"normal_world", termin::MaterialPipelineValueType::Float3});
        return interface;
    }

    termin::VertexOutputAdapter auxiliary_output_adapter(const char* module,
                                                         const char* function,
                                                         const char* draw_resource,
                                                         termin::MaterialFragmentInterface consumed_world) {
        termin::VertexOutputAdapter adapter;
        adapter.debug_name = std::string(module) + "_test";
        adapter.source_module = {module, std::string("builtin_shaders/") + module + ".slang"};
        adapter.output_type_name = "VertexOutput";
        adapter.output_function = function;
        adapter.consumed_world_semantics = std::move(consumed_world);
        adapter.produced_output_semantics.semantics.push_back(
            {"clip_position", termin::MaterialPipelineValueType::Float4});
        adapter.resources = termin::material_pipeline_pass_vertex_resources(draw_resource, 64u);
        return adapter;
    }

    termin::VertexTransformProvider modular_shadow_provider(bool skinned) {
        return skinned
                   ? termin::material_pipeline_make_skinned_mesh_vertex_transform_provider(
                         "skinned_shadow_provider", Profile::Position, "shadow_draw.u_model")
                   : termin::material_pipeline_make_static_mesh_vertex_transform_provider(
                         "static_shadow_provider", Profile::Position, "shadow_draw.u_model");
    }

    termin::VertexOutputAdapter modular_shadow_adapter() {
        termin::VertexOutputAdapter adapter;
        adapter.debug_name = "shadow_adapter";
        adapter.source_module = {"termin_shadow_vertex_output_adapter",
                                 "builtin_shaders/termin_shadow_vertex_output_adapter.slang"};
        adapter.output_type_name = "VertexOutput";
        adapter.output_function = "termin_shadow_clip_output";
        adapter.consumed_world_semantics = world_position_interface();
        adapter.produced_output_semantics.semantics.push_back(
            {"clip_position", termin::MaterialPipelineValueType::Float4});
        adapter.resources.push_back(
            termin::material_pipeline_abi_resource_decl(termin::ShaderAbiResourceId::PerFrame,
                                                        TC_SHADER_STAGE_VERTEX,
                                                        termin::MaterialPipelineResourceOwner::Pass));
        return adapter;
    }

    termin::MaterialPipelinePassContract modular_shadow_pass_contract() {
        termin::MaterialPipelinePassContract pass;
        pass.debug_name = "modular_shadow";
        pass.vertex_output_adapter = modular_shadow_adapter();
        pass.static_vertex_transform = modular_shadow_provider(false);
        pass.static_vertex_transform->resources.push_back(
            termin::material_pipeline_draw_resource_decl("shadow_draw", TC_SHADER_STAGE_VERTEX, 64u));
        pass.skinned_vertex_transform = modular_shadow_provider(true);
        pass.skinned_vertex_transform->resources.push_back(
            termin::material_pipeline_draw_resource_decl("shadow_draw", TC_SHADER_STAGE_VERTEX, 64u));
        pass.foliage_vertex_transform = termin::material_pipeline_make_foliage_vertex_transform_provider(
            "foliage_shadow_provider", Profile::Position);
        pass.foliage_vertex_transform->kind = Transform::FoliageShadow;
        pass.foliage_vertex_transform->source_module = {"termin_shadow_foliage_transform",
                                                        "builtin_shaders/termin_shadow_foliage_transform.slang"};
        pass.foliage_vertex_transform->adapter_input_expression =
            "termin_shadow_foliage_world_position(input.position, input.instance_id)";
        pass.foliage_vertex_transform->produced_world_semantics = world_position_interface();
        return pass;
    }

    termin::TcShader assemble(const termin::MaterialPipelineShaderAssemblyRequest& request) {
        auto result = termin::material_pipeline_assemble_shader(request);
        if (!result.ok()) {
            std::string message = request.shader_uuid + " failed to assemble";
            for (const auto& issue : result.diagnostics)
                message += "\n" + issue.message;
            FAIL(message);
        }
        return std::move(result.shader);
    }

    void expect_diagnostic(const termin::MaterialPipelineShaderAssemblyRequest& request, Diagnostic expected) {
        const auto result = termin::material_pipeline_assemble_shader(request);
        const auto matches = [expected](const auto& item) { return item.code == expected; };
        if (result.ok() || !std::any_of(result.diagnostics.begin(), result.diagnostics.end(), matches)) {
            std::string message =
                request.shader_uuid + " expected " + termin::material_pipeline_diagnostic_code_name(expected);
            for (const auto& issue : result.diagnostics)
                message += "\n" + issue.message;
            FAIL(message);
        }
    }

    tc_shader_contract_view shader_contract(const termin::TcShaderRead& read) {
        tc_shader_contract_view view{};
        REQUIRE(read && tc_shader_get_contract_view(read.get(), &view));
        return view;
    }

} // namespace

TEST_CASE("material contract projects reflected resources to fragment stage") {
    const ShaderRegistry registry;

    termin::MaterialPipelineMaterialContract material = material_contract();

    REQUIRE(material.resources.size() == 1);
    CHECK(material.resources[0].requirement.name == TC_SHADER_RESOURCE_MATERIAL);
    CHECK_EQ(material.resources[0].requirement.stage_mask, static_cast<uint32_t>(TC_SHADER_STAGE_FRAGMENT));
}

TEST_CASE("a material contract keeps its source and resources together until assembly") {
    const ShaderRegistry registry;
    termin::MaterialPipelineShaderAssemblyRequest request{};
    request.material = material_contract();
    request.pass = material_pass_contract();
    request.vertex_transform = *request.pass.static_vertex_transform;
    request.shader_name = "frozen-material-contract";
    request.shader_uuid = "frozen-material-contract";
    const auto version = request.material.shader.version();
    termin::TcShaderSources changed;
    changed.fragment = std::string(kFragmentSource) + "\n// new program\n";
    changed.fragment_entry = "fs_main";
    REQUIRE(request.material.shader.set_sources(changed));
    CHECK(request.material.shader.version() != version);
    const auto result = termin::material_pipeline_assemble_shader(request);
    REQUIRE(result.ok());
    CHECK(result.shader.fragment_source() == kFragmentSource);
    auto retained = result.shader.read();
    REQUIRE(retained && retained->has_contract);
    CHECK(retained->contract.resource_count > 0);
}

TEST_CASE("assembled material shader preserves authored color semantics") {
    const ShaderRegistry registry;

    termin::MaterialPipelineMaterialContract material = material_contract();
    REQUIRE_EQ(material.resources.size(), 1u);

    tc_material_ubo_entry entry{};
    std::snprintf(entry.name, sizeof(entry.name), "%s", "u_color");
    std::snprintf(entry.property_type, sizeof(entry.property_type), "%s", "SrgbColor");
    entry.offset = 0u;
    entry.size = 16u;
    auto edit = material.shader.edit();
    REQUIRE(tc_shader_set_material_ubo_layout(edit.get(), &entry, 1u, 16u));
    REQUIRE(edit.commit());
    material = termin::material_pipeline_material_contract_from_shader(
        material.shader, termin::material_pipeline_standard_material_fragment_interface());
    REQUIRE_EQ(material.resources.size(), 1u);
    REQUIRE_EQ(material.resources[0].requirement.fields.size(), 1u);
    CHECK_EQ(std::string(material.resources[0].requirement.fields[0].type), std::string("SrgbColor"));

    termin::MaterialPipelineShaderAssemblyRequest request{};
    request.material = material;
    request.pass = material_pass_contract();
    request.vertex_transform = *request.pass.static_vertex_transform;
    request.shader_name = "assembler-srgb-color-semantics";
    request.shader_uuid = "assembler-srgb-color-semantics";

    termin::MaterialPipelineShaderAssemblyResult result = termin::material_pipeline_assemble_shader(request);
    REQUIRE(result.ok());

    const auto result_shader_read = result.shader.read();
    REQUIRE_EQ(tc_shader_material_ubo_entry_count(result_shader_read.get()), 1u);
    const tc_material_ubo_entry* assembled_entries = tc_shader_material_ubo_entries(result_shader_read.get());
    REQUIRE(assembled_entries != nullptr);
    CHECK_EQ(std::string(assembled_entries[0].property_type), std::string("SrgbColor"));

    tc_shader_contract_view view{};
    REQUIRE(tc_shader_get_contract_view(result_shader_read.get(), &view));
    const tc_shader_resource_requirement* resource = contract_resource(view, TC_SHADER_RESOURCE_MATERIAL);
    REQUIRE(resource != nullptr);
    REQUIRE_EQ(resource->field_count, 1u);
    REQUIRE(resource->fields != nullptr);
    CHECK_EQ(std::string(resource->fields[0].type), std::string("SrgbColor"));
}

TEST_CASE("mesh selection uses compact picking IDs and preserves extra authored attributes") {
    const ShaderRegistry registry;
    const tc_shader_contract_vertex_input position{"position", TC_SHADER_CONTRACT_VALUE_FLOAT3, 1};
    const tc_shader_contract_vertex_input pick{"pick_id", TC_SHADER_CONTRACT_VALUE_UINT, 1};
    const tc_shader_contract_vertex_input color{"color", TC_SHADER_CONTRACT_VALUE_FLOAT3, 1};
    const tc_shader_contract_vertex_input inputs[] = {position, pick, color};
    tc_shader_contract_desc contract{};
    contract.schema_version = TC_SHADER_CONTRACT_SCHEMA_VERSION;
    contract.source_kind = TC_SHADER_CONTRACT_SOURCE_DECLARED;
    contract.vertex_inputs = inputs;
    contract.vertex_input_count = 2;

    termin::TcShaderCreateInfo info;
    info.sources.vertex = "void main() {}";
    info.sources.fragment = "void main() {}";
    info.sources.name = "authored-attributes";
    info.language = TC_SHADER_LANGUAGE_GLSL;
    info.declared_contract = &contract;
    auto shader = termin::TcShader::from_sources(info);
    REQUIRE(shader.is_valid());
    const auto selected = [&] {
        const auto read = shader.read();
        REQUIRE(read.get() != nullptr);
        return termin::material_mesh_vertex_input_for_shader(read.get(), MeshInput::Position);
    };
    CHECK(selected() == MeshInput::PositionPickId);

    const tc_shader_contract_vertex_input colored[] = {position, color};
    for (bool include_pick : {false, true}) {
        contract.vertex_inputs = include_pick ? inputs : colored;
        contract.vertex_input_count = include_pick ? 3 : 2;
        auto edit = shader.edit();
        REQUIRE(tc_shader_set_contract(edit.get(), &contract));
        REQUIRE(edit.commit());
        CHECK(selected() == MeshInput::FullMaterial);
    }
}

TEST_CASE("surface producer composes with distinct pass consumers") {
    const SurfaceRegistry registry;
    const auto material = surface_material_contract();
    REQUIRE_EQ(material.required_fragment_input.semantics.size(), 2u);
    REQUIRE_EQ(material.resources.size(), 1u);
    CHECK(material.resources[0].requirement.name == TC_SHADER_RESOURCE_MATERIAL);

    const auto pass_a = surface_consumer_pass("surface_consumer_a");
    const auto pass_b = surface_consumer_pass(
        "surface_consumer_b", kTestSurfaceConsumerB, "consume_test_surface_b", "consumer:b:v1");
    const auto compose = [&](const auto& pass) {
        termin::MaterialPipelineShaderAssemblyRequest request{};
        request.material = material;
        request.pass = pass;
        request.vertex_transform = *pass.static_vertex_transform;
        request.shader_uuid = request.shader_name = pass.debug_name;
        auto shader = assemble(request);
        REQUIRE(shader.is_executable());
        CHECK_FALSE(shader.has_surface_producer());
        const auto read = shader.read();
        const auto view = shader_contract(read);
        REQUIRE(read->fragment_entry != nullptr);
        CHECK_EQ(std::string(read->fragment_entry), pass.surface_consumer->fragment_entry);
        const std::string source = shader.fragment_source();
        CHECK(source.find(kTestSurfaceInterface) != std::string::npos);
        CHECK(source.find(kTestSurfaceEvaluator) != std::string::npos);
        CHECK(source.find(pass.surface_consumer->consumer_source) != std::string::npos);
        REQUIRE(contract_resource(view, TC_SHADER_RESOURCE_MATERIAL) != nullptr);
        REQUIRE(contract_resource(view, (pass.debug_name + "_output").c_str()) != nullptr);
        return shader;
    };
    const auto a = compose(pass_a);
    const auto b = compose(pass_b);
    CHECK(std::string(a.source_hash()) != b.source_hash());

    const auto fingerprint = [&](const auto& pass) {
        return termin::material_pipeline_shader_intent_fingerprint(
            material.shader, TC_SHADER_VARIANT_NONE, *pass.static_vertex_transform, pass);
    };
    CHECK(fingerprint(pass_a) != fingerprint(pass_b));

    termin::MaterialShaderOverrideRequest variant{};
    variant.original_shader = material.shader;
    variant.pass_contract = pass_a;
    const auto first = termin::assemble_material_shader_override(variant);
    REQUIRE(first.is_executable());
    const auto cached = termin::assemble_material_shader_override(variant);
    CHECK(tc_shader_handle_eq(first.handle, cached.handle));
    variant.pass_contract = pass_b;
    const auto other = termin::assemble_material_shader_override(variant);
    REQUIRE(other.is_executable());
    CHECK_FALSE(tc_shader_handle_eq(first.handle, other.handle));
}

TEST_CASE("world deformation follows skinning only for the surface consumer") {
    const SurfaceRegistry registry;
    const char* source = R"(
TerminWorldVertex termin_deform_world(TerminWorldVertex v) {
    v.position.x += v.position.z;
    return v;
})";
    termin::MaterialPipelineShaderAssemblyRequest request{};
    request.material = surface_material_contract(
        "world-deformer", source, "termin_deform_world", TC_SHADER_STAGE_VERTEX | TC_SHADER_STAGE_FRAGMENT);
    request.pass = surface_consumer_pass("surface_a");
    request.pass.fragment_composition = termin::MaterialFragmentComposition::SurfaceConsumerOrFinalColor;
    for (bool skinned : {false, true}) {
        request.vertex_transform =
            skinned ? *request.pass.skinned_vertex_transform : *request.pass.static_vertex_transform;
        request.shader_uuid = skinned ? "deformed-posed" : "deformed-static";
        const auto result = termin::material_pipeline_assemble_shader(request);
        REQUIRE(result.ok());
        const std::string vertex(result.shader.vertex_source());
        CHECK(vertex.find(source) != std::string::npos);
        CHECK(vertex.find(skinned ? "termin_material_vertex_output(termin_deform_world(termin_skinned_world_vertex("
                                  : "termin_material_vertex_output(termin_deform_world(termin_static_world_vertex(") !=
              std::string::npos);
        tc_shader_contract_view view{};
        const auto read = result.shader.read();
        REQUIRE(tc_shader_get_contract_view(read.get(), &view));
        const auto* params = contract_resource(view, TC_SHADER_RESOURCE_MATERIAL);
        REQUIRE(params != nullptr);
        CHECK_EQ(params->stage_mask, uint32_t(TC_SHADER_STAGE_VERTEX | TC_SHADER_STAGE_FRAGMENT));
    }

    auto compact = request;
    compact.shader_uuid = "deformed-compact";
    compact.vertex_transform.produced_world_semantics = world_position_interface();
    expect_diagnostic(compact, Diagnostic::MissingVertexOutputSemantic);

    auto ordinary = request;
    ordinary.shader_uuid = "surface-standalone";
    ordinary.material = surface_material_contract("standalone", "void ordinary() {}", "ordinary");
    const auto untouched = termin::material_pipeline_assemble_shader(ordinary);
    REQUIRE(untouched.ok());
    CHECK(std::string(untouched.shader.vertex_source()).find("ordinary") == std::string::npos);

    auto invalid = request;
    invalid.shader_uuid = "deformed-invalid";
    invalid.material = surface_material_contract("world-deformer-invalid", "void other() {}", "termin_deform_world");
    expect_diagnostic(invalid, Diagnostic::MissingVertexTransformTemplate);

    request.shader_uuid = "deformed-shadow";
    request.pass = modular_shadow_pass_contract();
    request.pass.fragment_composition = termin::MaterialFragmentComposition::PassOwned;
    request.pass.fragment_source_override = kFragmentSource;
    request.vertex_transform = *request.pass.skinned_vertex_transform;
    const auto shadow = termin::material_pipeline_assemble_shader(request);
    REQUIRE(shadow.ok());
    CHECK(std::string(shadow.shader.vertex_source()).find("termin_deform_world") == std::string::npos);
    tc_shader_contract_view view{};
    const auto read = shadow.shader.read();
    REQUIRE(tc_shader_get_contract_view(read.get(), &view));
    CHECK(contract_resource(view, TC_SHADER_RESOURCE_MATERIAL) == nullptr);
}

TEST_CASE("hybrid color composition selects the same fragment and fingerprint as the explicit pass") {
    const SurfaceRegistry registry;
    using Composition = termin::MaterialFragmentComposition;
    auto pass = surface_consumer_pass("hybrid_color");
    pass.fragment_composition = Composition::SurfaceConsumerOrFinalColor;

    const auto check_route = [&](const auto& material, Composition expected, const char* entry) {
        termin::MaterialPipelineShaderAssemblyRequest request{};
        request.pass = pass;
        request.material = material;
        request.vertex_transform = *pass.static_vertex_transform;
        request.shader_uuid = request.shader_name = std::string("hybrid-") + entry;
        const auto read = assemble(request).read();
        REQUIRE(read && read->fragment_entry);
        CHECK_EQ(std::string(read->fragment_entry), entry);

        const auto fingerprint = [&] {
            return termin::material_pipeline_shader_intent_fingerprint(
                material.shader, TC_SHADER_VARIANT_NONE, request.vertex_transform, request.pass);
        };
        const auto hybrid = fingerprint();
        request.pass.fragment_composition = expected;
        CHECK_EQ(fingerprint(), hybrid);
    };
    check_route(material_contract(), Composition::FinalColor, "fs_main");
    check_route(surface_material_contract(), Composition::SurfaceConsumer, "consume_test_surface_a");
}

TEST_CASE("surface composition rejects incompatible fragment roles and contracts") {
    const SurfaceRegistry registry;
    const auto pass = surface_consumer_pass("surface_consumer");
    termin::MaterialPipelineShaderAssemblyRequest request{};
    request.material = material_contract();
    request.pass = pass;
    request.vertex_transform = *pass.static_vertex_transform;
    request.shader_uuid = "final-color-as-surface";
    expect_diagnostic(request, Diagnostic::FragmentCompositionMismatch);

    request.material = surface_material_contract();
    request.pass = material_pass_contract();
    request.vertex_transform = *request.pass.static_vertex_transform;
    request.shader_uuid = "surface-as-final-color";
    expect_diagnostic(request, Diagnostic::FragmentCompositionMismatch);

    request.pass = pass;
    request.vertex_transform = *pass.static_vertex_transform;
    request.pass.surface_consumer->accepted_surface.version = 2u;
    request.shader_uuid = "surface-contract-mismatch";
    expect_diagnostic(request, Diagnostic::SurfaceContractMismatch);

    request.pass = pass;
    request.pass.surface_consumer->fragment_entry = "missing_consumer_entry";
    request.shader_uuid = "surface-missing-consumer";
    expect_diagnostic(request, Diagnostic::MissingFragmentEntry);

    request.pass = pass;
    request.vertex_transform = termin::material_pipeline_make_static_mesh_vertex_transform_provider(
        "surface_position_only", Profile::Position, "draw_data.u_model");
    request.pass.vertex_output_adapter = modular_shadow_adapter();
    request.shader_uuid = "surface-missing-semantic";
    expect_diagnostic(request, Diagnostic::MissingVertexOutputSemantic);
}

TEST_CASE("surface composition preserves static skinned and foliage resources") {
    const SurfaceRegistry registry;

    const auto material = surface_material_contract();
    const auto pass = surface_consumer_pass("surface_transform_variants");

    struct TransformCase {
        const char* name;
        const termin::VertexTransformContract* transform;
        const char* expected_resource;
    };
    const TransformCase cases[] = {
        {"static", &*pass.static_vertex_transform, "draw_data"},
        {"skinned", &*pass.skinned_vertex_transform, TC_SHADER_RESOURCE_BONE_BLOCK},
        {"foliage", &*pass.foliage_vertex_transform, "foliage_instances"},
    };

    for (const TransformCase& transform_case : cases) {
        termin::MaterialPipelineShaderAssemblyRequest request{};
        request.material = material;
        request.pass = pass;
        request.vertex_transform = *transform_case.transform;
        request.shader_name = std::string("surface-transform-") + transform_case.name;
        request.shader_uuid = std::string("surface-transform-") + transform_case.name;
        const auto read = assemble(request).read();
        const auto view = shader_contract(read);
        REQUIRE(contract_resource(view, TC_SHADER_RESOURCE_MATERIAL) != nullptr);
        REQUIRE(contract_resource(view, transform_case.expected_resource) != nullptr);
        CHECK(contract_has_vertex_input(view, "position"));
    }
}

TEST_CASE("surface fingerprint tracks producer consumer and interface identities") {
    const SurfaceRegistry registry;

    termin::MaterialPipelineMaterialContract material = surface_material_contract();
    auto pass = surface_consumer_pass("surface_identity");
    const termin::VertexTransformContract& transform = *pass.static_vertex_transform;
    const std::string original =
        termin::material_pipeline_shader_intent_fingerprint(material.shader, TC_SHADER_VARIANT_NONE, transform, pass);

    termin::MaterialPipelinePassContract changed_consumer = pass;
    changed_consumer.surface_consumer->source_identity = "consumer:a:v2";
    CHECK(original != termin::material_pipeline_shader_intent_fingerprint(
                          material.shader, TC_SHADER_VARIANT_NONE, transform, changed_consumer));

    REQUIRE(tc_surface_contract_registry_unregister("termin-render-core-tests", {"test.surface.synthetic", 1u}));
    register_test_surface_contract("test.surface.synthetic@1:interface:v2");
    const std::string changed_interface =
        termin::material_pipeline_shader_intent_fingerprint(material.shader, TC_SHADER_VARIANT_NONE, transform, pass);
    CHECK(original != changed_interface);

    tc_shader_surface_producer_view producer{};
    const auto material_shader_read = material.shader.read();
    REQUIRE(tc_shader_get_surface_producer_view(material_shader_read.get(), &producer));
    tc_shader_surface_producer_desc changed_producer = {
        producer.schema_version,
        producer.contract_id,
        producer.contract_version,
        producer.surface_type_name,
        producer.evaluator_entry,
        producer.evaluator_source,
        "test.surface.synthetic@1:evaluator:v2",
        producer.fragment_inputs,
        producer.fragment_input_count,
        producer.resources,
        producer.resource_count,
    };
    auto edit = material.shader.edit();
    REQUIRE(tc_shader_set_surface_producer(edit.get(), &changed_producer));
    REQUIRE(edit.commit());
    const std::string changed_all =
        termin::material_pipeline_shader_intent_fingerprint(material.shader, TC_SHADER_VARIANT_NONE, transform, pass);
    CHECK(changed_interface != changed_all);
}

TEST_CASE("pass-owned fragment is explicit and ignores material resources") {
    const ShaderRegistry registry;

    termin::MaterialPipelinePassContract pass = material_pass_contract();
    pass.debug_name = "pass_owned";
    pass.fragment_composition = termin::MaterialFragmentComposition::PassOwned;
    pass.fragment_source_override = kFragmentSource;
    pass.fragment_entry_override = "fs_main";
    pass.required_material_fragment_input = {};

    termin::MaterialPipelineShaderAssemblyRequest request{};
    request.material = material_contract();
    request.pass = pass;
    request.vertex_transform = *pass.static_vertex_transform;
    request.shader_name = "pass-owned-fragment";
    request.shader_uuid = "pass-owned-fragment";
    termin::MaterialPipelineShaderAssemblyResult result = termin::material_pipeline_assemble_shader(request);
    REQUIRE(result.ok());
    CHECK(std::string(result.shader.fragment_source()) == kFragmentSource);
    tc_shader_contract_view view{};
    const auto result_shader_read = result.shader.read();
    REQUIRE(tc_shader_get_contract_view(result_shader_read.get(), &view));
    CHECK(contract_resource(view, TC_SHADER_RESOURCE_MATERIAL) == nullptr);
}

TEST_CASE("assembled mesh contracts select full skinned and instanced foliage inputs before reflection") {
    const ShaderRegistry registry;
    termin::MaterialPipelineShaderAssemblyRequest request{};
    request.material = material_contract();
    request.pass = material_pass_contract();
    request.vertex_source_override = kVertexSource;
    const auto check = [&](const auto& transform, const char* resource, MeshInput expected) {
        request.vertex_transform = transform;
        request.shader_uuid = request.shader_name = transform.debug_name;
        const auto read = assemble(request).read();
        const auto view = shader_contract(read);
        CHECK_EQ(view.source_kind, TC_SHADER_CONTRACT_SOURCE_ASSEMBLED);
        CHECK(tc_shader_has_feature(read.get(), TC_SHADER_FEATURE_LIGHTING_UBO));
        CHECK_FALSE(tc_shader_has_resource_layout(read.get()));
        CHECK(tc_shader_find_resource_binding(read.get(), resource) == nullptr);
        CHECK(termin::material_mesh_vertex_input_for_shader(read.get(), MeshInput::Position) == expected);
        for (const char* attribute : {"position", "normal", "uv"})
            CHECK(contract_has_vertex_input(view, attribute));
        const auto* binding = contract_resource(view, resource);
        REQUIRE(binding != nullptr);
        CHECK_EQ(binding->scope, TC_SHADER_RESOURCE_SCOPE_DRAW);
        if (expected == MeshInput::SkinnedFullMaterial) {
            CHECK(contract_has_vertex_input(view, "joints"));
            CHECK(contract_has_vertex_input(view, "weights"));
        } else {
            CHECK_EQ(binding->kind, TC_SHADER_RESOURCE_STORAGE_BUFFER);
            CHECK_EQ(binding->element_stride, 48u);
        }
    };
    check(*request.pass.skinned_vertex_transform, TC_SHADER_RESOURCE_BONE_BLOCK, MeshInput::SkinnedFullMaterial);
    check(*request.pass.foliage_vertex_transform, "foliage_instances", MeshInput::FullMaterial);
}

TEST_CASE("skinned output adapter preserves the authored normal fragment stage") {
    const ShaderRegistry registry;
    termin::MaterialPipelineShaderAssemblyRequest request{};
    request.material = termin::material_pipeline_material_contract_from_shader(
        fragment_shader(kStandardNormalFragmentSource, "assembler-standard-normal-fragment"),
        termin::material_pipeline_standard_material_fragment_interface());
    request.pass = material_pass_contract();
    request.vertex_transform = *request.pass.skinned_vertex_transform;
    request.shader_uuid = "assembler-skinned-standard-normal";
    const auto shader = assemble(request);
    CHECK_EQ(shader.fragment_source(), kStandardNormalFragmentSource);
    CHECK(shader.vertex_source().find("termin_skinned_world_vertex") != std::string::npos);
}

TEST_CASE("skinned adapter programs expose the vertex layout and resources of their pass") {
    const ShaderRegistry registry;
    struct AdapterCase {
        const char* module;
        const char* function;
        const char* draw_resource;
        const char* model_expression;
        Profile profile;
        MeshInput expected;
    };
    const AdapterCase cases[] = {
        {"termin_material_vertex_output_adapter", "termin_material_vertex_output", "draw_data", "draw_data.u_model",
         Profile::Material, MeshInput::SkinnedFullMaterial},
        {"termin_depth_vertex_output_adapter", "termin_depth_vertex_output", "depth_draw", "depth_draw.u_model",
         Profile::Position, MeshInput::SkinnedPositionJointsWeights},
        {"termin_id_vertex_output_adapter", "termin_id_vertex_output", "id_model", "id_model.model",
         Profile::Position, MeshInput::SkinnedPositionJointsWeights},
        {"termin_normal_vertex_output_adapter", "termin_normal_vertex_output", "normal_draw", "normal_draw.u_model",
         Profile::PositionNormal, MeshInput::SkinnedPositionNormalJointsWeights},
    };

    for (const auto& item : cases) {
        termin::MaterialPipelineShaderAssemblyRequest request{};
        request.material = material_contract();
        request.shader_uuid = request.shader_name = item.module;
        request.vertex_transform = termin::material_pipeline_make_skinned_mesh_vertex_transform_provider(
            item.module, item.profile, item.model_expression);
        if (item.profile == Profile::Material) {
            request.pass.vertex_output_adapter = termin::material_pipeline_standard_material_vertex_output_adapter();
            request.vertex_transform.resources.push_back(
                termin::material_pipeline_draw_resource_decl(item.draw_resource, TC_SHADER_STAGE_VERTEX, 64u));
        } else {
            request.material.required_fragment_input = {};
            request.pass.vertex_output_adapter = auxiliary_output_adapter(
                item.module, item.function, item.draw_resource,
                item.profile == Profile::PositionNormal ? world_position_normal_interface() : world_position_interface());
        }

        const auto shader = assemble(request);
        const auto source = shader.vertex_source();
        CHECK(source.find("import termin_vertex_transform;") != std::string::npos);
        CHECK(source.find(std::string("import ") + item.module + ";") != std::string::npos);
        CHECK(source.find(std::string(item.function) + "(") != std::string::npos);
        CHECK(source.find(item.model_expression) != std::string::npos);
        const auto read = shader.read();
        const auto view = shader_contract(read);
        if (termin::material_mesh_vertex_input_for_shader(read.get(), MeshInput::FullMaterial) != item.expected)
            FAIL(std::string("Wrong skinned vertex layout for ") + item.module);
        CHECK(contract_has_vertex_input(view, "normal") == (item.profile != Profile::Position));
        REQUIRE(contract_resource(view, TC_SHADER_RESOURCE_BONE_BLOCK) != nullptr);
        REQUIRE(contract_resource(view, item.draw_resource) != nullptr);
    }
}

TEST_CASE("shadow providers expose compact inputs and keep their own draw resources") {
    const ShaderRegistry registry;
    termin::MaterialPipelineShaderAssemblyRequest request{};
    request.material = material_contract();
    request.material.required_fragment_input = {};
    request.pass = modular_shadow_pass_contract();
    const auto check = [&](const auto& provider, const char* function, MeshInput expected) {
        request.vertex_transform = provider;
        request.shader_uuid = request.shader_name = provider.debug_name;
        const auto shader = assemble(request);
        const auto source = shader.vertex_source();
        CHECK(source.find("import termin_shadow_vertex_output_adapter;") != std::string::npos);
        CHECK(source.find(std::string("import ") + provider.source_module.module_name + ";") != std::string::npos);
        CHECK(source.find(function) != std::string::npos);

        const auto read = shader.read();
        const auto view = shader_contract(read);
        if (termin::material_mesh_vertex_input_for_shader(read.get(), MeshInput::FullMaterial) != expected)
            FAIL("Wrong shadow vertex layout for " + provider.debug_name);
        CHECK(contract_resource(view, "per_frame") != nullptr);
        const bool foliage = provider.kind == Transform::FoliageShadow;
        CHECK((contract_resource(view, "shadow_draw") != nullptr) == !foliage);
        const auto* bone = contract_resource(view, TC_SHADER_RESOURCE_BONE_BLOCK);
        CHECK((bone != nullptr) == (provider.kind == Transform::SkinnedMesh));
        if (bone)
            CHECK_EQ(bone->scope, TC_SHADER_RESOURCE_SCOPE_DRAW);
        if (foliage) {
            CHECK(source.find("SV_InstanceID") != std::string::npos);
            CHECK(contract_resource(view, "foliage_draw") != nullptr);
            const auto* instances = contract_resource(view, "foliage_instances");
            REQUIRE(instances != nullptr);
            CHECK_EQ(instances->scope, TC_SHADER_RESOURCE_SCOPE_DRAW);
            CHECK_EQ(instances->element_stride, 48u);
        }
    };
    check(*request.pass.static_vertex_transform, "termin_static_world_position", MeshInput::Position);
    check(*request.pass.skinned_vertex_transform, "termin_skinned_world_position", MeshInput::SkinnedPositionJointsWeights);
    check(*request.pass.foliage_vertex_transform, "termin_shadow_foliage_world_position", MeshInput::Position);
}

TEST_CASE("material shader intent fingerprint includes skinned vertex transform") {
    const ShaderRegistry registry;

    termin::MaterialPipelineMaterialContract material = material_contract();
    const auto pass_a = modular_shadow_pass_contract();
    termin::MaterialPipelinePassContract pass_b = pass_a;
    pass_b.skinned_vertex_transform->adapter_input_expression += " ";

    const std::string fingerprint_a = termin::material_pipeline_shader_intent_fingerprint(
        material.shader, TC_SHADER_VARIANT_SKINNING, *pass_a.skinned_vertex_transform, pass_a);
    const std::string fingerprint_b = termin::material_pipeline_shader_intent_fingerprint(
        material.shader, TC_SHADER_VARIANT_SKINNING, *pass_b.skinned_vertex_transform, pass_b);

    CHECK(fingerprint_a != fingerprint_b);
}

TEST_CASE("material shader intent fingerprint includes modular source identities") {
    const ShaderRegistry registry;

    termin::MaterialPipelineMaterialContract material = material_contract();
    const auto pass_a = modular_shadow_pass_contract();
    termin::MaterialPipelinePassContract pass_b = pass_a;
    pass_b.vertex_output_adapter->source_module.source_identity =
        "builtin_shaders/termin_shadow_vertex_output_adapter.changed.slang";

    const std::string fingerprint_a = termin::material_pipeline_shader_intent_fingerprint(
        material.shader, TC_SHADER_VARIANT_NONE, *pass_a.static_vertex_transform, pass_a);
    const std::string fingerprint_b = termin::material_pipeline_shader_intent_fingerprint(
        material.shader, TC_SHADER_VARIANT_NONE, *pass_b.static_vertex_transform, pass_b);

    CHECK(fingerprint_a != fingerprint_b);

    termin::VertexTransformContract changed_provider = *pass_a.static_vertex_transform;
    changed_provider.source_module.source_identity = "builtin_shaders/termin_vertex_transform.changed.slang";
    const std::string provider_fingerprint = termin::material_pipeline_shader_intent_fingerprint(
        material.shader, TC_SHADER_VARIANT_NONE, changed_provider, pass_a);

    CHECK(fingerprint_a != provider_fingerprint);
}

TEST_CASE("derived shader handles survive frame owners and refresh in place on reimport") {
    const ShaderRegistry registry;
    const auto check = [](const auto& pass, Transform kind, tc_shader_variant_op operation) {
        auto material = material_contract();
        termin::MaterialShaderOverrideRequest request{};
        request.original_shader = material.shader;
        request.vertex_transform_kind = kind;
        request.pass_contract = pass;
        request.shader_variant_op = operation;
        request.debug_context = "canonical-override-test";

        tc_shader_handle handle{};
        {
            const auto first = termin::assemble_material_shader_override(request);
            REQUIRE(first.is_valid());
            handle = first.handle;
            CHECK_FALSE(tc_shader_handle_eq(handle, material.shader.handle));
            CHECK(first.is_variant());
            CHECK(first.variant_op() == operation);
            CHECK(tc_shader_handle_eq(first.original().handle, material.shader.handle));
            CHECK(tc_shader_owner_count(handle) > 0u);
            CHECK_FALSE(tc_shader_variant_is_stale(handle));
            const auto read = first.read();
            const auto view = shader_contract(read);
            const auto* params = contract_resource(view, TC_SHADER_RESOURCE_MATERIAL);
            REQUIRE(params != nullptr);
            CHECK_EQ(params->stage_mask, uint32_t(TC_SHADER_STAGE_FRAGMENT));
        }
        // Only registry ownership remains when the frame ends.
        REQUIRE(tc_shader_is_valid(handle));
        const auto second = termin::assemble_material_shader_override(request);
        CHECK(tc_shader_handle_eq(second.handle, handle));

        material.shader.bump_version();
        CHECK(tc_shader_variant_is_stale(handle));
        const auto refreshed = termin::assemble_material_shader_override(request);
        REQUIRE(refreshed.is_valid());
        CHECK(tc_shader_handle_eq(refreshed.handle, handle));
        CHECK_FALSE(tc_shader_variant_is_stale(refreshed.handle));
    };
    check(material_pass_contract(), Transform::StaticMesh, TC_SHADER_VARIANT_NONE);
    check(modular_shadow_pass_contract(), Transform::SkinnedMesh, TC_SHADER_VARIANT_SKINNING);
}

TEST_CASE("an older frame can still assemble its variant after reimport without replacing the new one") {
    const ShaderRegistry registry;
    auto material = material_contract();
    const auto old = material.shader.pinned();
    const auto kind = Transform::StaticMesh;
    const auto pass = material_pass_contract();
    termin::MaterialShaderVariantBatch batch(pass);
    const auto first = batch.resolve(old, kind, "versioned-variant");
    REQUIRE(first.is_valid());
    const auto original = first.read();
    REQUIRE(original->original_version == old.version());

    termin::TcShaderSources changed;
    changed.fragment = std::string(kFragmentSource) + "\n// reimported\n";
    changed.fragment_entry = "fs_main";
    REQUIRE(material.shader.set_sources(changed));
    const auto current = batch.resolve(material.shader, kind, "versioned-variant");
    REQUIRE(current.is_valid());
    CHECK(tc_shader_handle_eq(current.handle, first.handle));
    CHECK(current.version() != first.version());
    CHECK(current.fragment_source() == changed.fragment);
    CHECK(first.fragment_source() == kFragmentSource);
    const auto cached = batch.resolve(old, kind, "versioned-variant").read();
    CHECK(cached.get() == original.get());

    // A different batch has no old cache entry. It must assemble against
    // the captured source while preserving the package's public UUID.
    termin::MaterialShaderVariantBatch late_batch(pass);
    const auto late = late_batch.resolve(old, kind, "late-versioned-variant");
    REQUIRE(late.is_valid());
    const auto version = late.read();
    REQUIRE(version->original_version == old.version());
    CHECK(late.fragment_source() == kFragmentSource);
    CHECK(std::string(late.uuid()) == current.uuid());
    CHECK_FALSE(tc_shader_handle_eq(late.handle, current.handle));
    CHECK(tc_shader_handle_eq(tc_shader_find(late.uuid()), current.handle));
    const auto latest = termin::TcShaderRead::read(current.handle);
    REQUIRE(latest.get() != nullptr);
    CHECK(latest->version == current.version());
    CHECK(latest->original_version == material.shader.version());
    CHECK(std::string(latest->fragment_source) == changed.fragment);
}

TEST_CASE("material shader batch isolates transforms and refreshes changed sources") {
    const ShaderRegistry registry;
    auto material = material_contract();
    termin::MaterialShaderVariantBatch batch(material_pass_contract());
    const auto static_kind = Transform::StaticMesh;
    const auto skinned_kind = Transform::SkinnedMesh;
    termin::TcShader first = batch.resolve(material.shader, static_kind, "batch-test");
    REQUIRE(first.is_valid());
    termin::TcShader repeated = batch.resolve(material.shader, static_kind, "batch-test");
    CHECK(tc_shader_handle_eq(first.handle, repeated.handle));
    termin::TcShader skinned = batch.resolve(material.shader, skinned_kind, "batch-test");
    REQUIRE(skinned.is_valid());
    CHECK_FALSE(tc_shader_handle_eq(first.handle, skinned.handle));
    CHECK(skinned.variant_op() == TC_SHADER_VARIANT_SKINNING);
    CHECK(tc_shader_handle_eq(skinned.handle, batch.resolve(material.shader, skinned_kind, "batch-test").handle));

    material.shader.bump_version();
    REQUIRE(tc_shader_variant_is_stale(first.handle));
    termin::TcShader refreshed = batch.resolve(material.shader, static_kind, "batch-test");
    REQUIRE(refreshed.is_valid());
    CHECK(tc_shader_handle_eq(first.handle, refreshed.handle));
    CHECK_FALSE(tc_shader_variant_is_stale(refreshed.handle));
    CHECK(tc_shader_variant_is_stale(skinned.handle));
    REQUIRE(batch.resolve(material.shader, skinned_kind, "batch-test").is_valid());
    CHECK_FALSE(tc_shader_variant_is_stale(skinned.handle));
}

TEST_CASE("material shader batch owns its contract and separates subsequent pass changes") {
    const ShaderRegistry registry;
    const termin::MaterialPipelineMaterialContract material = material_contract();
    termin::MaterialPipelinePassContract pass = material_pass_contract();
    termin::MaterialShaderVariantBatch first_batch(pass);
    pass.debug_name = "changed-batch-pass";
    pass.static_vertex_transform->adapter_input_expression += " ";
    CHECK(first_batch.contract().debug_name != pass.debug_name);
    const auto kind = Transform::StaticMesh;
    termin::TcShader first = first_batch.resolve(material.shader, kind, "batch-contract-test");
    REQUIRE(first.is_valid());
    termin::MaterialShaderVariantBatch next_batch(pass);
    termin::TcShader changed = next_batch.resolve(material.shader, kind, "batch-contract-test");
    REQUIRE(changed.is_valid());
    CHECK_FALSE(tc_shader_handle_eq(first.handle, changed.handle));
    CHECK(tc_shader_handle_eq(first.handle, first_batch.resolve(material.shader, kind, "batch-contract-test").handle));
}

TEST_CASE("destroyed variant originals are quiet cache invalidation probes") {
    const ShaderRegistry registry;

    auto original = fragment_shader(kFragmentSource, "variant-original");
    auto variant = termin::TcShader::adopt(tc_shader_create("variant-derived"));
    REQUIRE(variant.is_valid());
    auto edit = variant.edit();
    REQUIRE(edit.get() != nullptr);
    tc_shader_set_variant_info(edit.get(), original.handle, TC_SHADER_VARIANT_SKINNING);
    REQUIRE(edit.commit());
    CHECK_FALSE(tc_shader_variant_is_stale(variant.handle));
    original = {};

    stale_shader_log_count = 0;
    tc_log_set_callback(capture_stale_shader_log);
    CHECK(tc_shader_variant_is_stale(variant.handle));
    tc_log_set_callback(nullptr);
    CHECK_EQ(stale_shader_log_count, 0);
}

TEST_CASE("static authored vertex interface is not widened by material pipeline planning") {
    const ShaderRegistry registry;

    termin::TcShaderCreateInfo create_info{};
    create_info.sources.vertex = kPositionVertexSource;
    create_info.sources.fragment = kFragmentSource;
    create_info.sources.name = "authored-static-position-material";
    create_info.sources.vertex_entry = "vs_main";
    create_info.sources.fragment_entry = "fs_main";
    create_info.language = TC_SHADER_LANGUAGE_SLANG;
    create_info.artifact_policy = TC_SHADER_ARTIFACT_REQUIRED;
    termin::TcShader shader = termin::TcShader::from_sources(create_info);
    REQUIRE(shader.is_valid());

    const tc_shader_contract_vertex_input position{"position", TC_SHADER_CONTRACT_VALUE_FLOAT3, 1};
    tc_shader_contract_desc contract{};
    contract.source_kind = TC_SHADER_CONTRACT_SOURCE_DECLARED;
    contract.vertex_inputs = &position;
    contract.vertex_input_count = 1;
    contract.debug_name = "authored-static-position-material";
    auto edit = shader.edit();
    REQUIRE(tc_shader_set_contract(edit.get(), &contract));
    REQUIRE(edit.commit());

    termin::MaterialShaderOverrideRequest request{};
    request.original_shader = shader;
    request.vertex_transform_kind = Transform::StaticMesh;
    request.pass_contract = material_pass_contract();
    request.debug_context = "authored-static-position-test";

    termin::TcShader planned = termin::assemble_material_shader_override(request);
    REQUIRE(planned.is_valid());
    CHECK(tc_shader_handle_eq(planned.handle, shader.handle));
    CHECK_FALSE(planned.is_variant());
    const auto planned_read = planned.read();
    CHECK(termin::material_mesh_vertex_input_for_shader(planned_read.get(), MeshInput::FullMaterial) ==
          MeshInput::Position);

    tc_shader_contract_view view{};
    REQUIRE(tc_shader_get_contract_view(planned_read.get(), &view));
    CHECK(contract_has_vertex_input(view, "position"));
    CHECK_FALSE(contract_has_vertex_input(view, "normal"));
    CHECK_FALSE(contract_has_vertex_input(view, "uv"));
    CHECK_FALSE(contract_has_vertex_input(view, "tangent"));
}
