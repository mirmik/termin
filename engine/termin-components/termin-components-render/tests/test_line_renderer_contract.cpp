#include "guard_main.h"
#include "../src/material_pass_parameters.hpp"

GUARD_TEST_MAIN();

#include <cstring>
#include <initializer_list>
#include <vector>

#include <components/mesh_component.hpp>
#include <termin/entity/unknown_component.hpp>
#include <termin/render/depth_pass.hpp>
#include <termin/render/line_renderer.hpp>
#include <termin/render/material_pipeline.hpp>
#include <termin/render/mesh_renderer.hpp>
#include <termin/render/skinned_mesh_renderer.hpp>
#include <termin/render/skeleton_controller.hpp>
#include <termin/render/normal_pass.hpp>
#include <termin/render/render_item_submission.hpp>
#include <termin/render/render_scene_item_collector.hpp>
#include <termin/render/render_task.hpp>
#include <termin/render/world_text_component.hpp>
#include <termin/tc_scene.hpp>
#include <tgfx/tgfx_mesh_handle.hpp>

extern "C" {
#include <core/tc_drawable_protocol.h>
#include <core/tc_entity_pool.h>
#include <core/tc_scene_render_state.h>
#include <termin_scene/internal/tc_scene_extension_registry.h>
#include <tgfx/resources/tc_material_registry.h>
#include <tgfx/resources/tc_mesh_registry.h>
#include <tgfx/resources/tc_shader_registry.h>
#include <tgfx/resources/tc_texture_registry.h>
}

namespace {

    void register_line_test_types() {
        static const bool initialized = [] {
            termin::register_builtin_scene_component_types();
            termin::LineRenderer::register_type();
            return tc_component_registry_has("LineRenderer");
        }();
        REQUIRE(initialized);
    }

    termin::TcMaterial make_test_material(const char* uuid, std::initializer_list<const char*> marks, int priority = 0) {
        auto owner = termin::TcMaterial::create(uuid, uuid);
        REQUIRE(owner.is_valid());
        auto edit = owner.edit();
        REQUIRE(edit.get() != nullptr);
        for (const char* mark : marks)
            REQUIRE(edit.add_phase(tc_shader_handle_invalid(), mark, priority) != nullptr);
        REQUIRE(edit.commit());
        return owner;
    }

    template <typename Producer>
    std::vector<tc_material_handle> enumerate_materials(Producer& producer,
                                                       const tc_render_item_collect_context& context) {
        std::vector<tc_material_handle> materials;
        tc_material_sink sink{};
        sink.emit = [](tc_material_handle material, void* user_data) {
            static_cast<std::vector<tc_material_handle>*>(user_data)->push_back(material);
            return true;
        };
        sink.user_data = &materials;
        REQUIRE(producer.collect_materials(context, sink));
        return materials;
    }

    template <typename Producer>
    void check_materials_match_render_items(Producer& producer,
                                             const tc_render_item_collect_context& context) {
        const auto materials = enumerate_materials(producer, context);
        termin::RenderItemCollection collection;
        REQUIRE(termin::collect_drawable_render_items(producer.tc_component_ptr(), context, collection));
        REQUIRE_EQ(materials.size(), collection.items.size());
        for (size_t i = 0; i < materials.size(); ++i) {
            CHECK(tc_material_handle_eq(materials[i], collection.items[i].material));
        }
    }

    struct CountingSkinnedRenderer : termin::SkinnedMeshRenderer {
        mutable size_t model_queries = 0;
        size_t skin_payload_queries = 0;
        size_t skin_preparations = 0;

        termin::Mat44f get_model_matrix(const termin::Entity& owner) const override {
            ++model_queries;
            return termin::SkinnedMeshRenderer::get_model_matrix(owner);
        }
        void populate_mesh_render_item(tc_render_item& item) override {
            ++skin_payload_queries;
            termin::SkinnedMeshRenderer::populate_mesh_render_item(item);
        }
        void prepare_mesh_render_items() override {
            ++skin_preparations;
            termin::SkinnedMeshRenderer::prepare_mesh_render_items();
        }
    };

    struct ExposedSkinnedRenderer : termin::SkinnedMeshRenderer {
        using termin::SkinnedMeshRenderer::populate_mesh_render_item;
    };

    struct CountingMeshRenderer : termin::MeshRenderer {
        size_t preparations = 0;
        size_t populated_items = 0;
        void prepare_mesh_render_items() override {
            ++preparations;
            termin::MeshRenderer::prepare_mesh_render_items();
        }
        void populate_mesh_render_item(tc_render_item& item) override {
            ++populated_items;
            termin::MeshRenderer::populate_mesh_render_item(item);
            item.override_color.x = 0.125f;
        }
    };

    struct CountingLineRenderer : termin::LineRenderer {
        mutable size_t model_queries = 0;
        termin::Mat44f get_model_matrix(const termin::Entity& owner) const override {
            ++model_queries;
            return termin::Mat44f::identity();
        }
    };

    struct CountingWorldText : termin::WorldTextComponent {
        mutable size_t model_queries = 0;
        termin::Mat44f get_model_matrix(const termin::Entity& owner) const override {
            ++model_queries;
            return termin::Mat44f::identity();
        }
    };

    constexpr const char* kVertexSource = R"(
struct VertexOutput { float4 position : SV_Position; };

[shader("vertex")]
VertexOutput vs_main() {
    VertexOutput output;
    output.position = float4(0.0, 0.0, 0.0, 1.0);
    return output;
}
)";

    constexpr const char* kFragmentSource = R"(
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
    output.color = float4(abs(input.normal_world), 1.0);
    return output;
}
)";

    termin::TcShader make_test_material_shader(const char* uuid) {
        const tc_shader_create_desc shader_desc = {{kVertexSource,
                                                    kFragmentSource,
                                                    nullptr,
                                                    "LineRendererContractMaterial",
                                                    "/virtual/line_renderer_contract.shader",
                                                    "vs_main",
                                                    "fs_main",
                                                    nullptr},
                                                   uuid,
                                                   TC_SHADER_LANGUAGE_SLANG,
                                                   TC_SHADER_ARTIFACT_REQUIRED};
        return termin::TcShader::adopt(tc_shader_from_sources_desc(&shader_desc));
    }

    termin::MaterialPipelinePassContract line_material_fragment_contract() {
        termin::MaterialPipelinePassContract contract;
        contract.debug_name = "custom_line_material_fragment";
        contract.required_material_fragment_input = termin::material_pipeline_standard_material_fragment_interface();
        contract.vertex_output_adapter = termin::material_pipeline_standard_material_vertex_output_adapter();
        return contract;
    }

    termin::MaterialPipelinePassContract line_auxiliary_contract() {
        termin::MaterialPipelinePassContract contract;
        contract.debug_name = "custom_line_auxiliary";
        contract.required_material_fragment_input = termin::MaterialFragmentInterface{};
        contract.vertex_output_adapter = termin::material_pipeline_standard_material_vertex_output_adapter();
        return contract;
    }

    bool has_variant(const std::vector<termin::TcShader>& shaders, tc_shader_variant_op variant_op) {
        for (const termin::TcShader& shader : shaders) {
            if (shader.variant_op() == variant_op) {
                return true;
            }
        }
        return false;
    }

    std::vector<termin::TcShader> plan_line_shader_usages(termin::TcShader candidate,
                                                          const termin::MaterialPipelinePassContract& shader_contract) {
        register_line_test_types();
        tc_render_item item{};
        item.kind = TC_RENDER_ITEM_KIND_LINE_BATCH;

        termin::RenderItemTaskPlanningContract contract{};
        contract.phase = TC_PHASE_OPAQUE;
        contract.material_phase_policy = termin::RenderItemMaterialPhasePolicy::Optional;
        contract.provided_input_mask = termin::render_item_task_input_bit(termin::RenderItemTaskInput::DrawContext);
        contract.required_input_mask = termin::render_item_task_input_bit(termin::RenderItemTaskInput::DrawContext);
        contract.shader_contract = &shader_contract;
        contract.debug_pass_name = "LineRendererContractTest";

        termin::RenderItemTaskPlanningRequest request{};
        request.item = &item;
        const auto version = candidate.read();
        request.candidate_shader = candidate.handle;
        request.candidate_shader_version = version.get();
        request.contract = &contract;
        termin::RenderTaskList tasks;
        termin::RenderItemTaskPlanningResult result = termin::plan_render_item_task(request, tasks);
        REQUIRE(result.accepted());

        const termin::RenderTask& task = tasks.at(result.task_index);
        std::vector<termin::TcShader> usages;
        for (uint32_t i = 0; i < task.shader_usage_count; ++i) {
            usages.push_back(task.owned_shader_usages[i]);
        }
        return usages;
    }

    const termin::RenderTask& plan_line_shader_task(termin::TcShader candidate,
                                                    const termin::MaterialPipelinePassContract& shader_contract,
                                                    tc_render_item& item,
                                                    termin::RenderTaskList& tasks) {
        register_line_test_types();
        item = {};
        item.kind = TC_RENDER_ITEM_KIND_LINE_BATCH;

        termin::RenderItemTaskPlanningContract contract{};
        contract.phase = TC_PHASE_OPAQUE;
        contract.material_phase_policy = termin::RenderItemMaterialPhasePolicy::Optional;
        contract.provided_input_mask = termin::render_item_task_input_bit(termin::RenderItemTaskInput::DrawContext);
        contract.required_input_mask = termin::render_item_task_input_bit(termin::RenderItemTaskInput::DrawContext);
        contract.shader_contract = &shader_contract;
        contract.debug_pass_name = "LineRendererLifetimeContractTest";

        termin::RenderItemTaskPlanningRequest request{};
        request.item = &item;
        const auto version = candidate.read();
        request.candidate_shader = candidate.handle;
        request.candidate_shader_version = version.get();
        request.contract = &contract;
        const termin::RenderItemTaskPlanningResult result = termin::plan_render_item_task(request, tasks);
        REQUIRE(result.accepted());
        return tasks.at(result.task_index);
    }

    const termin::TcShader* find_owned_variant(const termin::RenderTask& task, tc_shader_variant_op variant_op) {
        for (uint32_t i = 0; i < task.shader_usage_count; ++i) {
            if (task.owned_shader_usages[i].variant_op() == variant_op) {
                return &task.owned_shader_usages[i];
            }
        }
        return nullptr;
    }

    bool resource_decls_contain(const std::vector<termin::MaterialPipelineResourceDecl>& resources,
                                const char* name) {
        for (const auto& resource : resources) {
            if (resource.requirement.name == name) {
                return true;
            }
        }
        return false;
    }

    bool shader_contract_contains(const tc_shader_contract_view& contract, const char* name) {
        for (uint32_t i = 0; i < contract.resource_count; ++i) {
            if (std::strcmp(contract.resources[i].name, name) == 0) {
                return true;
            }
        }
        return false;
    }

    class ExposedDepthPass : public termin::DepthPass {
    public:
        using termin::DepthPass::shader_pass_contract;
    };

    class ExposedNormalPass : public termin::NormalPass {
    public:
        using termin::NormalPass::shader_pass_contract;
    };

    termin::TcMeshDraft make_two_submesh_draft() {
        const float vertices[] = {
            0.0f,
            0.0f,
            0.0f,
            1.0f,
            0.0f,
            0.0f,
            0.0f,
            1.0f,
            0.0f,
            2.0f,
            0.0f,
            0.0f,
            3.0f,
            0.0f,
            0.0f,
            2.0f,
            1.0f,
            0.0f,
        };
        const uint32_t indices[] = {0, 1, 2, 3, 4, 5};
        auto make_submesh = [](uint32_t first_index, uint32_t index_count, uint32_t material_slot, const char* name) {
            tc_submesh submesh{};
            submesh.first_index = first_index;
            submesh.index_count = index_count;
            submesh.material_slot = material_slot;
            submesh.draw_mode = TC_DRAW_TRIANGLES;
            std::strncpy(submesh.name, name, TC_SUBMESH_NAME_MAX - 1);
            return submesh;
        };
        const std::vector<tc_submesh> submeshes = {
            make_submesh(0, 3, 0, "left"),
            make_submesh(3, 3, 1, "right"),
        };
        tc_vertex_layout layout = tc_vertex_layout_pos();
        termin::TcMeshCreateInfo create_info;
        create_info.data = termin::TcMeshInterleavedDataView{vertices, 6, indices, 6, &layout};
        create_info.submeshes = submeshes.data();
        create_info.submesh_count = submeshes.size();
        return termin::TcMeshDraft::from_interleaved(create_info);
    }

    termin::TcMesh make_two_submesh_mesh() {
        auto mesh = termin::TcMesh::get_or_create("mesh-renderer-geometry-ids-test");
        auto draft = make_two_submesh_draft();
        if (!mesh.version() && !tc_mesh_data_builder_commit(mesh.handle, 0, &draft.data, "mesh-renderer-geometry-ids-test"))
            return {};
        return mesh;
    }

} // namespace

TEST_CASE("typed LineBatch task planning enumerates pass-owned shader usages") {
    tc_shader_init();

    termin::TcShader material_shader = make_test_material_shader("line-contract-material");
    REQUIRE(material_shader.is_valid());

    std::vector<termin::TcShader> emitted = plan_line_shader_usages(material_shader, line_material_fragment_contract());

    CHECK(emitted.size() >= 2u);
    CHECK(has_variant(emitted, TC_SHADER_VARIANT_LINE_TUBE));

    std::vector<termin::TcShader> auxiliary_emitted =
        plan_line_shader_usages(material_shader, line_auxiliary_contract());

    CHECK(has_variant(auxiliary_emitted, TC_SHADER_VARIANT_LINE_TUBE));

    std::vector<termin::TcShader> material_emitted =
        plan_line_shader_usages(material_shader, line_material_fragment_contract());

    CHECK(has_variant(material_emitted, TC_SHADER_VARIANT_LINE_TUBE));

    tc_render_item owned_item{};
    termin::RenderTaskList owned_tasks;
    const termin::RenderTask& owned_task =
        plan_line_shader_task(material_shader, line_material_fragment_contract(), owned_item, owned_tasks);
    const termin::TcShader* body_variant = find_owned_variant(owned_task, TC_SHADER_VARIANT_LINE_TUBE);
    REQUIRE(body_variant != nullptr);
    CHECK(body_variant->is_valid());
    CHECK(tc_shader_handle_eq(owned_task.final_shader, body_variant->handle));

    emitted.clear();
    auxiliary_emitted.clear();
    material_emitted.clear();
    material_shader = termin::TcShader();
    CHECK(body_variant->is_valid());

    tc_shader_shutdown();
}

TEST_CASE("WorldTube plans and retains the shader captured before reimport") {
    tc_shader_init();
    auto material = make_test_material_shader("line-contract-reimport");
    const auto captured = material.pinned();
    REQUIRE(captured.is_valid());
    const auto old_version = captured.version();
    auto draft = material.edit();
    REQUIRE(draft.commit());
    REQUIRE(material.version() > old_version);

    tc_render_item first_item{}, second_item{};
    termin::RenderTaskList first_tasks, second_tasks;
    const auto contract = line_material_fragment_contract();
    const auto& first = plan_line_shader_task(captured, contract, first_item, first_tasks);
    const auto first_variant = first.final_shader_read();
    REQUIRE(first_variant.get() != nullptr);
    CHECK_EQ(first_variant->original_version, old_version);
    const auto& second = plan_line_shader_task(material, contract, second_item, second_tasks);
    const auto second_variant = second.final_shader_read();
    REQUIRE(second_variant.get() != nullptr);
    CHECK_EQ(second_variant->original_version, material.version());
    const auto retained = first.final_shader_read();
    CHECK(retained.get() == first_variant.get());
    CHECK(retained.get() != second_variant.get());
    tc_shader_shutdown();
}

TEST_CASE("LineRenderer composes WorldTube with the multiview pass adapter") {
    tc_shader_init();

    termin::TcShader material_shader = make_test_material_shader("line-contract-owned-slang-material");
    REQUIRE(material_shader.is_valid());

    termin::MaterialPipelinePassContract shader_contract = line_material_fragment_contract();
    shader_contract.debug_name = "multiview_line_material_fragment";
    shader_contract.vertex_output_adapter = termin::material_pipeline_multiview_material_vertex_output_adapter();
    tc_render_item item{};
    termin::RenderTaskList tasks;
    const termin::RenderTask& task = plan_line_shader_task(material_shader, shader_contract, item, tasks);

    const termin::TcShader* variant = find_owned_variant(task, TC_SHADER_VARIANT_LINE_TUBE);
    REQUIRE(variant != nullptr);
    REQUIRE(variant->is_valid());
    CHECK(tc_shader_handle_eq(task.final_shader, variant->handle));
    CHECK(variant->language() == TC_SHADER_LANGUAGE_SLANG);
    CHECK(variant->artifact_policy() == TC_SHADER_ARTIFACT_REQUIRED);
    const auto version = variant->read();
    REQUIRE(version.get() != nullptr);
    CHECK(std::strcmp(version->fragment_entry, "fs_main") == 0);
    REQUIRE(version->vertex_source != nullptr);
    const std::string source(version->vertex_source);
    CHECK(source.find("import termin_world_tube_line_transform;") != std::string::npos);
    CHECK(source.find("import termin_multiview_material_vertex_output_adapter;") != std::string::npos);
    CHECK(source.find("SV_ViewID") != std::string::npos);

    material_shader = termin::TcShader();
    CHECK(variant->is_valid());

    tc_shader_shutdown();
}

TEST_CASE("Auxiliary pass model resources belong to mesh transforms and are absent from WorldTube") {
    tc_shader_init();

    ExposedDepthPass depth_pass;
    termin::MaterialPipelinePassContract contract = depth_pass.shader_pass_contract();
    REQUIRE(contract.vertex_output_adapter.has_value());
    REQUIRE(contract.static_vertex_transform.has_value());
    REQUIRE(contract.skinned_vertex_transform.has_value());
    CHECK_FALSE(resource_decls_contain(contract.vertex_output_adapter->resources, "depth_draw"));
    CHECK(resource_decls_contain(contract.static_vertex_transform->resources, "depth_draw"));
    CHECK(resource_decls_contain(contract.skinned_vertex_transform->resources, "depth_draw"));

    termin::TcShader material_shader = make_test_material_shader("line-contract-depth-resource-ownership");
    REQUIRE(material_shader.is_valid());
    tc_render_item item{};
    termin::RenderTaskList tasks;
    const termin::RenderTask& task = plan_line_shader_task(material_shader, contract, item, tasks);
    const termin::TcShader* variant = find_owned_variant(task, TC_SHADER_VARIANT_LINE_TUBE);
    REQUIRE(variant != nullptr);

    tc_shader_contract_view shader_contract{};
    const auto depth_shader = variant->read();
    REQUIRE(tc_shader_get_contract_view(depth_shader.get(), &shader_contract));
    CHECK(shader_contract_contains(shader_contract, TC_SHADER_RESOURCE_PER_FRAME));
    CHECK_FALSE(shader_contract_contains(shader_contract, "depth_draw"));

    ExposedNormalPass normal_pass;
    contract = normal_pass.shader_pass_contract();
    REQUIRE(contract.vertex_output_adapter.has_value());
    REQUIRE(contract.static_vertex_transform.has_value());
    REQUIRE(contract.skinned_vertex_transform.has_value());
    CHECK_FALSE(resource_decls_contain(contract.vertex_output_adapter->resources, "normal_draw"));
    CHECK(resource_decls_contain(contract.static_vertex_transform->resources, "normal_draw"));
    CHECK(resource_decls_contain(contract.skinned_vertex_transform->resources, "normal_draw"));

    tc_render_item normal_item{};
    termin::RenderTaskList normal_tasks;
    const termin::RenderTask& normal_task =
        plan_line_shader_task(material_shader, contract, normal_item, normal_tasks);
    variant = find_owned_variant(normal_task, TC_SHADER_VARIANT_LINE_TUBE);
    REQUIRE(variant != nullptr);
    shader_contract = {};
    const auto normal_shader = variant->read();
    REQUIRE(tc_shader_get_contract_view(normal_shader.get(), &shader_contract));
    CHECK(shader_contract_contains(shader_contract, TC_SHADER_RESOURCE_PER_FRAME));
    CHECK_FALSE(shader_contract_contains(shader_contract, "normal_draw"));

    tc_shader_shutdown();
}

TEST_CASE("MeshRenderer render items are permissive for pass phase labels") {
    tc_material_init();
    tc_mesh_init();

    auto material = make_test_material("mesh-renderer-permissive-material", {"opaque"});

    termin::TcMesh mesh = make_two_submesh_mesh();
    REQUIRE(mesh.is_valid());

    termin::TcSceneRef scene = termin::TcSceneRef::create("mesh-renderer-geometry-ids");
    termin::Entity entity = scene.create_entity("mesh");

    auto* mesh_component = new termin::MeshComponent();
    mesh_component->set_mesh(mesh);
    entity.add_component(mesh_component);

    auto* renderer = new termin::MeshRenderer();
    renderer->set_material(material);
    renderer->set_material_slot(1, material);
    entity.add_component(renderer);

    tc_render_item_collect_context collect_context{};
    REQUIRE(tc_phase_set_project_name(0, "custom_depth"));
    collect_context.phase = tc_phase_find("custom_depth");
    collect_context.flags = TC_RENDER_ITEM_COLLECT_FLAG_ALLOW_MISSING_MATERIAL_PHASE;
    collect_context.debug_pass_name = "test";

    termin::RenderItemCollection collection;
    REQUIRE(termin::collect_drawable_render_items(renderer->tc_component_ptr(), collect_context, collection));

    REQUIRE(collection.items.size() == 2u);
    CHECK(collection.items[0].kind == TC_RENDER_ITEM_KIND_MESH);
    CHECK(collection.items[0].geometry_id == 0);
    CHECK(collection.items[1].kind == TC_RENDER_ITEM_KIND_MESH);
    CHECK(collection.items[1].geometry_id == 1);

    scene.destroy();
    tc_mesh_shutdown();
    tc_material_shutdown();
}

TEST_CASE("MeshRenderer override data treats builtin textures as symbolic defaults") {
    tc_material_init();
    tc_texture_init();

    auto material = termin::TcMaterial::create("mesh-renderer-symbolic-default-material", "mesh-renderer-symbolic-default-material");
    auto edit = material.edit();
    auto* phase = edit.add_phase(tc_shader_handle_invalid(), "opaque");
    REQUIRE(phase != nullptr);
    REQUIRE(tc_material_phase_declare_texture(phase, "u_albedo", TC_TEXTURE_ENCODING_SRGB));
    REQUIRE(tc_material_phase_set_texture(phase, "u_albedo", tc_texture_get_white_1x1_srgb()));
    REQUIRE(edit.commit());

    termin::MeshRenderer renderer;
    renderer.set_material(material);
    renderer.set_override_material(true);

    tc_value serialized = renderer.get_override_data();
    tc_value* serialized_phases = tc_value_dict_get(&serialized, "phases_textures");
    REQUIRE(serialized_phases != nullptr);
    REQUIRE(serialized_phases->type == TC_VALUE_LIST);
    tc_value* serialized_phase = tc_value_list_get(serialized_phases, 0);
    REQUIRE(serialized_phase != nullptr);
    CHECK_EQ(tc_value_dict_size(serialized_phase), 0u);
    tc_value_free(&serialized);

    tc_value legacy = tc_value_dict_new();
    tc_value legacy_phases = tc_value_list_new();
    tc_value legacy_phase = tc_value_dict_new();
    tc_value legacy_texture = tc_value_dict_new();
    tc_value_dict_set(&legacy_texture, "uuid", tc_value_string("__white_1x1__"));
    tc_value_dict_set(&legacy_texture, "name", tc_value_string("__white_1x1__"));
    tc_value_dict_set(&legacy_phase, "u_albedo", legacy_texture);
    tc_value_list_push(&legacy_phases, legacy_phase);
    tc_value_dict_set(&legacy, "phases_textures", legacy_phases);
    renderer.set_override_data(&legacy);
    tc_value_free(&legacy);

    termin::TcMaterial overridden = renderer.get_overridden_material();
    REQUIRE(overridden.is_valid());
    const auto read = overridden.read();
    const auto* binding = tc_material_phase_find_texture(read.default_phase(), "u_albedo");
    REQUIRE(binding != nullptr);
    auto texture = termin::TcTextureRead::read(binding->texture);
    REQUIRE(texture);
    CHECK_EQ(texture->encoding, TC_TEXTURE_ENCODING_SRGB);

    tc_material_shutdown();
    tc_texture_shutdown();
}

TEST_CASE("MeshRenderer migrates legacy Color override arrays to schema-declared SrgbColor") {
    tc_material_init();
    {
        auto material = termin::TcMaterial::create("mesh-renderer-legacy-color-material", "mesh-renderer-legacy-color-material");
        auto edit = material.edit();
        auto* phase = edit.add_phase(tc_shader_handle_invalid(), "opaque");
        REQUIRE(phase != nullptr);
        REQUIRE(tc_material_phase_set_srgb_color(phase, "u_color", tc_srgb_color{1.0f, 1.0f, 1.0f, 1.0f}));
        REQUIRE(edit.commit());

        termin::MeshRenderer renderer;
        renderer.set_material(material);
        renderer.set_override_material(true);

        tc_value legacy = tc_value_dict_new();
        tc_value legacy_phases = tc_value_list_new();
        tc_value legacy_phase = tc_value_dict_new();
        tc_value legacy_color = tc_value_list_new();
        tc_value_list_push(&legacy_color, tc_value_float(0.125f));
        tc_value_list_push(&legacy_color, tc_value_float(0.5f));
        tc_value_list_push(&legacy_color, tc_value_float(0.75f));
        tc_value_list_push(&legacy_color, tc_value_float(0.8f));
        tc_value_dict_set(&legacy_phase, "u_color", legacy_color);
        tc_value_list_push(&legacy_phases, legacy_phase);
        tc_value_dict_set(&legacy, "phases_uniforms", legacy_phases);
        renderer.set_override_data(&legacy);
        tc_value_free(&legacy);

        termin::TcMaterial overridden = renderer.get_overridden_material();
        REQUIRE(overridden.is_valid());
        tc_srgb_color restored{};
        const auto read = overridden.read();
        REQUIRE(tc_material_phase_get_srgb_color(read.default_phase(), "u_color", &restored));
        CHECK_EQ(restored.r, 0.125f);
        CHECK_EQ(restored.g, 0.5f);
        CHECK_EQ(restored.b, 0.75f);
        CHECK_EQ(restored.a, 0.8f);

        tc_value serialized = renderer.get_override_data();
        tc_value* serialized_phases = tc_value_dict_get(&serialized, "phases_uniforms");
        REQUIRE(serialized_phases != nullptr);
        tc_value* serialized_phase = tc_value_list_get(serialized_phases, 0);
        REQUIRE(serialized_phase != nullptr);
        tc_value* serialized_color = tc_value_dict_get(serialized_phase, "u_color");
        REQUIRE(serialized_color != nullptr);
        REQUIRE(serialized_color->type == TC_VALUE_DICT);
        tc_value* kind = tc_value_dict_get(serialized_color, "kind");
        REQUIRE(kind != nullptr);
        REQUIRE(kind->type == TC_VALUE_STRING);
        CHECK_EQ(std::string(kind->data.s), "SrgbColor");
        tc_value_free(&serialized);
    }
    tc_material_shutdown();
}

TEST_CASE("MeshRenderer waits for a complete base version before creating a frame override") {
    tc_material_init();
    tc_mesh_init();
    {
        struct Queue {
            tc_resource_load_job* job = nullptr;
            int submissions = 0;
            int preparations = 0;
        } queue;
        tc_resource_load_provider provider{};
        provider.user = &queue;
        provider.submit = [](tc_resource_load_job* job, void* user) {
            auto& state = *static_cast<Queue*>(user);
            ++state.submissions;
            if (state.job)
                return false;
            state.job = job;
            return true;
        };
        provider.prepare = [](const tc_resource_load_context* context, void* user) -> void* {
            ++static_cast<Queue*>(user)->preparations;
            auto* edit = tc_material_edit_empty(context->handle, static_cast<uint32_t>(context->expected_version));
            if (!edit || !tc_material_add_phase(edit, tc_shader_handle_invalid(), "opaque", 17)) {
                tc_material_edit_discard(edit);
                return nullptr;
            }
            return edit;
        };
        provider.commit = [](const tc_resource_load_context*, void* candidate, void*) {
            return tc_material_edit_commit(static_cast<tc_material*>(candidate));
        };
        provider.discard = [](void* candidate, void*) { tc_material_edit_discard(static_cast<tc_material*>(candidate)); };
        const auto token = tc_material_register_loader(provider);
        REQUIRE(token);

        auto base = termin::TcMaterial::adopt(tc_material_declare("pending-frame-override", "base"));
        auto scene = termin::TcSceneRef::create("pending-frame-material");
        auto entity = scene.create_entity("mesh");
        auto* geometry = new termin::MeshComponent();
        geometry->set_mesh(make_two_submesh_mesh());
        entity.add_component(geometry);
        auto* renderer = new CountingMeshRenderer();
        renderer->set_material(base);
        renderer->set_material_slot(1, base);
        renderer->set_override_material(true);
        entity.add_component(renderer);

        tc_render_item_collect_context context{};
        context.phase = TC_PHASE_OPAQUE;
        context.flags = TC_RENDER_ITEM_COLLECT_FLAG_ALLOW_MISSING_MATERIAL_PHASE;
        termin::RenderItemCollection collection;
        CHECK_FALSE(renderer->get_phase_mask() & TC_PHASE_OPAQUE);
        CHECK(enumerate_materials(*renderer, context).empty());
        REQUIRE(termin::collect_drawable_render_items(renderer->tc_component_ptr(), context, collection));
        CHECK(collection.items.empty());
        CHECK_FALSE(renderer->_overridden_material.is_valid());
        CHECK_FALSE(base.is_loaded());
        CHECK_EQ(renderer->preparations, 0u);
        CHECK_EQ(queue.submissions, 1);
        CHECK_EQ(queue.preparations, 0);
        REQUIRE(queue.job);
        tc_resource_load_run(queue.job);
        CHECK(tc_resource_load_unregister(token));

        REQUIRE(termin::collect_drawable_render_items(renderer->tc_component_ptr(), context, collection));
        CHECK_EQ(queue.preparations, 1);
        REQUIRE_EQ(collection.items.size(), 2u);
        CHECK(tc_material_handle_eq(collection.items[0].material, renderer->_overridden_material.handle));
        CHECK_FALSE(tc_material_handle_eq(collection.items[0].material, base.handle));
        CHECK(tc_material_handle_eq(collection.items[1].material, base.handle));
        for (const auto& item : collection.items) {
            REQUIRE(item.material_phase);
            CHECK_EQ(item.material_phase->priority, 17);
        }
        scene.destroy();
    }
    tc_mesh_shutdown();
    tc_material_shutdown();
}

TEST_CASE("MeshRenderer emits mesh render items through drawable protocol") {
    tc_material_init();
    tc_mesh_init();

    auto material = make_test_material("mesh-renderer-render-item-material", {"opaque"}, 11);
    const auto held = material.read();
    const auto* phase = held.default_phase();
    REQUIRE(phase != nullptr);

    auto mesh = termin::TcMesh::adopt(tc_mesh_declare("mesh-renderer-lazy-geometry", "Geometry"));
    REQUIRE(mesh.is_valid());

    termin::TcSceneRef scene = termin::TcSceneRef::create("mesh-renderer-render-items");
    termin::Entity entity = scene.create_entity("mesh");

    auto* mesh_component = new termin::MeshComponent();
    mesh_component->set_mesh(mesh);
    entity.add_component(mesh_component);

    auto* renderer = new CountingMeshRenderer();
    renderer->static_batching = true;
    renderer->set_material(material);
    renderer->set_material_slot(1, material);
    entity.add_component(renderer);

    tc_render_item_collect_context collect_context{};
    collect_context.phase = TC_PHASE_OPAQUE;
    collect_context.debug_pass_name = "test";

    termin::RenderItemCollection collection;
    CHECK_FALSE(tc_mesh_is_loaded(mesh.handle));
    struct Queue {
        tc_resource_load_job* job = nullptr;
        int preparations = 0;
    } queue;
    auto prepare = [](const tc_resource_load_context*, tc_mesh_data_builder* builder, void* user) {
        ++static_cast<Queue*>(user)->preparations;
        auto draft = make_two_submesh_draft();
        *builder = std::exchange(draft.data, {});
        return true;
    };
    auto submit = [](tc_resource_load_job* job, void* user) {
        auto& pending = static_cast<Queue*>(user)->job;
        if (pending)
            return false;
        pending = job;
        return true;
    };
    auto token = tc_mesh_register_loader({prepare, submit, nullptr, &queue});
    REQUIRE(token);
    REQUIRE(termin::collect_drawable_render_items(renderer->tc_component_ptr(), collect_context, collection));
    REQUIRE(queue.job);
    CHECK(collection.items.empty());
    CHECK_EQ(queue.preparations, 0);
    CHECK_EQ(renderer->preparations, 0u);
    tc_resource_load_run(queue.job);
    CHECK(tc_resource_load_unregister(token));
    REQUIRE(termin::collect_drawable_render_items(renderer->tc_component_ptr(), collect_context, collection));
    CHECK_EQ(queue.preparations, 1);

    const std::vector<tc_render_item>& items = collection.items;
    REQUIRE(items.size() == 2u);
    CHECK(items[0].kind == TC_RENDER_ITEM_KIND_MESH);
    CHECK(termin::render_scene_item_component(items[0]) == renderer->tc_component_ptr());
    CHECK(items[0].geometry_id == 0);
    CHECK(items[0].material_phase == phase);
    CHECK(tc_mesh_handle_eq(items[0].payload.mesh.mesh_handle, mesh.handle));
    CHECK(items[0].payload.mesh.submesh_index == 0u);
    CHECK((items[0].flags & TC_RENDER_ITEM_FLAG_HAS_MODEL_MATRIX) != 0u);
    CHECK((items[0].flags & TC_RENDER_ITEM_FLAG_HAS_MATERIAL_PHASE) != 0u);

    CHECK(items[1].kind == TC_RENDER_ITEM_KIND_MESH);
    CHECK(items[1].geometry_id == 1);
    CHECK(items[1].material_phase == phase);
    CHECK(tc_mesh_handle_eq(items[1].payload.mesh.mesh_handle, mesh.handle));
    CHECK(items[1].payload.mesh.submesh_index == 1u);
    CHECK_EQ(renderer->preparations, 1u);
    CHECK_EQ(renderer->populated_items, 2u);
    for (const auto& item : items) {
        CHECK_EQ(item.override_color.x, 0.125f);
        CHECK((item.flags & TC_RENDER_ITEM_FLAG_CONSERVATIVE_MESH_BOUNDS) != 0u);
        CHECK((item.flags & TC_RENDER_ITEM_FLAG_STATIC_BATCH_ELIGIBLE) != 0u);
    }

    tc_render_item_sink rejecting_sink{};
    rejecting_sink.emit = [](const tc_render_item*, void*) { return false; };
    CHECK_FALSE(renderer->collect_render_items(collect_context, rejecting_sink));
    CHECK_EQ(renderer->preparations, 2u);
    CHECK_EQ(renderer->populated_items, 3u);
    termin::RenderItemCollection retry;
    REQUIRE(termin::collect_drawable_render_items(renderer->tc_component_ptr(), collect_context, retry));
    CHECK_EQ(renderer->preparations, 3u);
    CHECK_EQ(renderer->populated_items, 5u);

    // Eligibility for the old position-only frame must survive a layout change.
    const auto normal_layout = tc_vertex_layout_pos_normal();
    const float revised[18] = {};
    const uint32_t indices[] = {0, 1, 2};
    REQUIRE(tc_mesh_set_data(mesh.handle, revised, 3, &normal_layout, indices, 3, nullptr));
    auto* component = renderer->tc_component_ptr();
    REQUIRE(tc_phase_mask_contains(tc_component_phase_mask(component), TC_PHASE_NORMAL));
    for (const auto& item : items) {
        const auto mask = tc_render_item_component_phase_mask(&item, component);
        CHECK(tc_phase_mask_contains(mask, TC_PHASE_DEPTH));
        CHECK_FALSE(tc_phase_mask_contains(mask, TC_PHASE_NORMAL));
    }
    // Producers without a stored mask retain the live component contract.
    tc_render_item uncaptured{};
    CHECK(tc_phase_mask_contains(tc_render_item_component_phase_mask(&uncaptured, component), TC_PHASE_NORMAL));

    scene.destroy();
    tc_mesh_shutdown();
    tc_material_shutdown();
}

TEST_CASE("MeshRenderer keeps one material publication across a reload inside an emit callback") {
    tc_material_init();
    tc_mesh_init();
    {
        auto material = make_test_material("mesh-emit-reload", {"opaque"});
        const auto mesh = make_two_submesh_mesh();
        auto scene = termin::TcSceneRef::create("mesh-emit-reload");
        auto entity = scene.create_entity("mesh");
        auto* geometry = new termin::MeshComponent();
        geometry->set_mesh(mesh);
        entity.add_component(geometry);
        auto* renderer = new termin::MeshRenderer();
        renderer->set_material(material);
        renderer->set_material_slot(1, material);
        entity.add_component(renderer);

        struct Reload {
            termin::TcMaterial& owner;
            uint32_t version;
            unsigned visits = 0;
        } reload{material, material.version()};
        tc_render_item_collect_context context{};
        context.phase = TC_PHASE_OPAQUE;
        tc_render_item_sink sink{};
        sink.user_data = &reload;
        sink.emit = [](const tc_render_item* item, void* data) {
            auto& state = *static_cast<Reload*>(data);
            const auto* phase = item->material_phase;
            if (!phase || !phase->owner_version || phase->owner_version->header.version != state.version ||
                phase->phase != TC_PHASE_OPAQUE || item->material_phase_index != 0 ||
                !tc_phase_mask_contains(item->payload.mesh.component_phases, TC_PHASE_OPAQUE)) {
                return false;
            }
            if (++state.visits == 1) {
                auto edit = state.owner.edit_empty(state.version);
                return edit && edit.add_phase(tc_shader_handle_invalid(), "transparent") && edit.commit();
            }
            return true;
        };
        REQUIRE(renderer->collect_render_items(context, sink));
        CHECK_EQ(reload.visits, 2u);
        CHECK_EQ(material.version(), reload.version + 1);
        CHECK(enumerate_materials(*renderer, context).empty());
        context.phase = TC_PHASE_TRANSPARENT;
        CHECK_EQ(enumerate_materials(*renderer, context).size(), 2u);
        scene.destroy();
    }
    tc_mesh_shutdown();
    tc_material_shutdown();
}

TEST_CASE("Scene snapshots distinguish a captured empty bake from a standalone pass") {
    tc_scene_ext_registry_init();
    tc_scene_render_state_extension_init();
    auto scene = termin::TcSceneRef::create("lighting-only");
    const auto handle = scene.handle();
    const auto baseline = tc_baked_lighting_count();
    termin::TcSceneRenderItemSource source(handle);
    termin::RenderItemSourceRequest request{};
    request.layer_mask = 0;
    termin::RenderItemSnapshot unlit;
    REQUIRE(source.publish(unlit, request));
    CHECK_EQ(unlit.item_count(), 0u);

    uint8_t sample = 45;
    const tc_sky_visibility field{&sample, 1, 1, 1, {0, 0, 0}, 1};
    REQUIRE(tc_scene_set_sky_visibility(handle, &field));
    CHECK(termin::render_scene_sky_visibility(handle, &unlit) == nullptr);
    CHECK(termin::render_scene_sky_visibility(handle, nullptr) == tc_scene_get_sky_visibility(handle));

    termin::RenderItemSnapshot lit;
    REQUIRE(source.publish(lit, request));
    const auto* first = termin::render_scene_sky_visibility(handle, &lit);
    REQUIRE(first && first == tc_scene_get_sky_visibility(handle));
    auto moved = std::move(lit);
    sample = 91;
    REQUIRE(tc_scene_set_sky_visibility(handle, &field));
    CHECK_EQ(tc_baked_lighting_count(), baseline + 1); // The frame retains data, not the record.
    CHECK(termin::render_scene_sky_visibility(handle, &moved) == first);
    CHECK_EQ(first->values[0], 45u);
    CHECK(termin::render_scene_sky_visibility(handle, &unlit) == nullptr);

    // Reusing the same storage for a different source drops the tc_scene
    // adapter tag as well as any retained data.
    struct ManualSource final : termin::RenderItemSource {
        const char* source_name() const noexcept override { return "manual"; }
        bool collect_items(const termin::RenderItemSourceRequest&, termin::RenderItemCollection&,
                           termin::RenderItemSnapshotCounters&) override { return true; }
    } manual;
    REQUIRE(manual.publish(unlit, {}));
    CHECK(termin::render_scene_sky_visibility(handle, &unlit) == tc_scene_get_sky_visibility(handle));
    REQUIRE(source.publish(unlit, request));
    REQUIRE(tc_scene_set_sky_visibility(handle, nullptr));
    const auto* second = termin::render_scene_sky_visibility(handle, &unlit);
    REQUIRE(second);
    CHECK_NEQ(second->revision, first->revision);
    CHECK_EQ(second->values[0], 91u);
    CHECK_EQ(tc_baked_lighting_count(), baseline);
    scene.destroy();
    CHECK_EQ(first->values[0], 45u);
    CHECK_EQ(second->values[0], 91u);
}

TEST_CASE("MeshRenderer keeps lightmap seams and section remapping local to each scene instance") {
    tc_scene_ext_registry_init();
    tc_scene_render_state_extension_init();
    tc_material_init();
    tc_mesh_init();
    {
        const auto material_owner = make_test_material("lightmap-instance", {"opaque", "shadow"});
        const auto material = material_owner.handle;
        auto source = termin::TcMesh::adopt(tc_mesh_create("lightmap-shared-geometry"));
        float vertices[][8] = {
            {0, 0, 0, 0, 0, 1, 0, 0}, {1, 0, 0, 0, 0, 1, 1, 0},
            {1, 1, 0, 0, 0, 1, 1, 1}, {0, 1, 0, 0, 0, 1, 0, 1},
        };
        const uint32_t indices[] = {0, 1, 2, 1, 3, 4};
        const auto layout = tc_vertex_layout_pos_normal_uv();
        REQUIRE(tc_mesh_set_data(source.handle, vertices, 4, &layout, indices, 6, "shared quad"));
        const tc_submesh sections[] = {
            {3, 3, -1, 1, TC_DRAW_TRIANGLES, "second"},
            {0, 3, 0, 0, TC_DRAW_TRIANGLES, "first"},
        };
        REQUIRE(tc_mesh_set_submeshes(source.handle, sections, 2));
        const auto version = source.version();
        // Empty sections are rejected at publication. The last valid version remains current.
        const tc_submesh invalid[] = {sections[0], {}, sections[1]};
        CHECK_FALSE(tc_mesh_set_submeshes(source.handle, invalid, 3));
        REQUIRE_EQ(source.version(), version);
        auto scene = termin::TcSceneRef::create("lightmap-scene");
        auto left = scene.create_entity("left");
        auto right = scene.create_entity("right");
        auto attach = [&](termin::Entity entity) {
            auto* geometry = new termin::MeshComponent();
            geometry->set_mesh(source);
            entity.add_component(geometry);
            auto* renderer = new termin::MeshRenderer();
            renderer->set_material(termin::TcMaterial(material));
            renderer->set_material_slot(1, termin::TcMaterial(material));
            renderer->static_batching = true;
            renderer->bake_static = true;
            entity.add_component(renderer);
            return renderer;
        };
        auto* left_renderer = attach(left);
        auto* right_renderer = attach(right);
        const uint8_t sky = 255;
        const float sh[12] = {0.25f, 0.5f, 0.75f};
        float atlas[8] = {1, 0, 0, 2, 0.5f, 0, 100000, 0};
        tc_sky_visibility field{&sky, 1, 1, 1, {0, 0, 0}, 1, 0, nullptr, sh, atlas, 2, 1};
        const float left_uv[] = {0, 0, 0.5f, 1, 0, 1, 0.25f, 0, 0.5f, 0, 0.5f, 1};
        const float right_uv[] = {0.5f, 0, 1, 1, 0.5f, 1, 0.5f, 0, 1, 0, 1, 1};
        const tc_lightmap_binding bindings[] = {
            {tc_entity_uuid(right.handle()), right_uv, 6}, {tc_entity_uuid(left.handle()), left_uv, 6}};
        const auto handle = scene.handle();
        const auto before = tc_mesh_count();
        REQUIRE(tc_scene_set_sky_visibility_with_lightmaps(handle, &field, bindings, 2));
        CHECK_EQ(tc_mesh_count(), before);
        const auto revision = tc_scene_get_sky_visibility(handle)->revision;
        atlas[6] = 0;
        CHECK_EQ(tc_scene_get_sky_visibility(handle)->lightmap[6], 100000.0f);
        auto inspect = [&](termin::MeshRenderer* renderer, const float* uv, size_t expected_vertices) {
            tc_render_item_collect_context context{};
            context.phase = TC_PHASE_NONE;
            termin::RenderItemCollection collection;
            REQUIRE(termin::collect_drawable_render_items(renderer->tc_component_ptr(), context, collection));
            REQUIRE_EQ(collection.items.size(), 4u);
            tc_mesh_handle derived = tc_mesh_handle_invalid();
            size_t opaque = 0;
            for (const auto& item : collection.items) {
                const auto& payload = item.payload.mesh;
                CHECK(tc_material_handle_eq(item.material, material));
                if (!uv || item.material_phase->phase == TC_PHASE_SHADOW) {
                    CHECK(tc_mesh_handle_eq(payload.mesh_handle, source.handle));
                    CHECK_EQ(payload.submesh_index, static_cast<size_t>(item.geometry_id));
                    CHECK_FALSE(item.flags & TC_RENDER_ITEM_FLAG_LIGHTMAPPED);
                    CHECK_EQ((item.flags & TC_RENDER_ITEM_FLAG_STATIC_BATCH_ELIGIBLE) != 0, uv == nullptr);
                    continue;
                }
                if (!opaque)
                    derived = payload.mesh_handle;
                CHECK_EQ(item.geometry_id, static_cast<int>(opaque));
                CHECK_EQ(payload.submesh_index, opaque);
                ++opaque;
                CHECK(tc_mesh_handle_eq(derived, payload.mesh_handle));
                CHECK(item.flags & TC_RENDER_ITEM_FLAG_LIGHTMAPPED);
                CHECK_FALSE(item.flags & TC_RENDER_ITEM_FLAG_STATIC_BATCH_ELIGIBLE);
            }
            if (!uv)
                return derived;
            REQUIRE_EQ(opaque, 2u);
            const auto mesh = termin::TcMeshRead::read(derived);
            REQUIRE(mesh.get() != nullptr);
            CHECK_FALSE(tc_mesh_handle_eq(derived, source.handle));
            CHECK_FALSE(tc_mesh_contains(mesh->header.uuid));
            REQUIRE_EQ(mesh->vertex_count, expected_vertices);
            REQUIRE_EQ(mesh->index_count, 6u);
            REQUIRE_EQ(mesh->submesh_count, 2u);
            CHECK_EQ(mesh->submeshes[0].material_slot, 1u);
            CHECK_EQ(mesh->submeshes[0].first_index, 0u);
            CHECK_EQ(mesh->submeshes[0].vertex_offset, 0);
            CHECK_EQ(mesh->submeshes[1].material_slot, 0u);
            CHECK_EQ(mesh->submeshes[1].first_index, 3u);
            CHECK_EQ(std::strcmp(mesh->submeshes[1].name, "first"), 0);
            const auto* attr = tc_vertex_layout_find(&mesh->layout, "lightmap_uv");
            REQUIRE(attr != nullptr);
            CHECK_EQ(attr->location, 4);
            const auto* tangent = tc_vertex_layout_find(&mesh->layout, "tangent");
            REQUIRE(tangent != nullptr);
            CHECK_EQ(tangent->offset, layout.stride);
            CHECK_EQ(attr->offset, layout.stride + 4 * sizeof(float));
            const size_t order[] = {0, 2, 3, 0, 1, 2};
            for (size_t i = 0; i < 6; ++i) {
                const auto* data = static_cast<const char*>(mesh->vertices) + mesh->indices[i] * mesh->layout.stride;
                CHECK_EQ(std::memcmp(data, vertices[order[i]], layout.stride), 0);
                const float zero_tangent[4]{};
                CHECK_EQ(std::memcmp(data + tangent->offset, zero_tangent, sizeof(zero_tangent)), 0);
                CHECK_EQ(std::memcmp(data + attr->offset, uv + i * 2, 2 * sizeof(float)), 0);
            }
            return derived;
        };
        // Dependency enumeration and non-baked draws require no transient mesh.
        CHECK_EQ(enumerate_materials(*left_renderer, {}).size(), 4u);
        left_renderer->bake_static = false;
        inspect(left_renderer, nullptr, 0);
        left_renderer->bake_static = true;
        CHECK_EQ(tc_mesh_count(), before);
        // Compare prepared and on-demand receivers against the same seam
        // and section contract, including all source vertex attributes.
        right_renderer->bake_static = false;
        auto* prepared = tc_scene_plan_lightmaps(handle, nullptr, nullptr);
        REQUIRE(prepared);
        REQUIRE(tc_lightmap_plan_build(prepared, nullptr, nullptr));
        CHECK_EQ(tc_lightmap_plan_publish(prepared), 1u);
        tc_lightmap_plan_free(prepared);
        right_renderer->bake_static = true;
        CHECK_EQ(tc_mesh_count(), before + 1);
        const auto a = inspect(left_renderer, left_uv, 5);
        CHECK_EQ(tc_mesh_count(), before + 1);
        const auto b = inspect(right_renderer, right_uv, 4);
        CHECK_EQ(tc_mesh_count(), before + 2);
        CHECK_FALSE(tc_scene_plan_lightmaps(handle, nullptr, nullptr));
        CHECK_FALSE(tc_mesh_handle_eq(a, b));
        const auto original = source.read();
        REQUIRE(original.get() != nullptr);
        CHECK_EQ(original->header.version, version);
        CHECK_EQ(std::memcmp(original->vertices, vertices, sizeof(vertices)), 0);
        CHECK_EQ(std::memcmp(original->indices, indices, sizeof(indices)), 0);
        CHECK(tc_vertex_layout_find(&original->layout, "lightmap_uv") == nullptr);
        const auto live = tc_mesh_count();
        const tc_lightmap_binding duplicate[] = {bindings[0], bindings[0]};
        CHECK_FALSE(tc_scene_set_sky_visibility_with_lightmaps(handle, &field, duplicate, 2));
        CHECK_EQ(tc_mesh_count(), live);
        CHECK_EQ(tc_scene_get_sky_visibility(handle)->revision, revision);
        CHECK(tc_mesh_handle_eq(a, inspect(left_renderer, left_uv, 5)));
        termin::TcSceneRenderItemSource items(handle);
        termin::RenderItemSnapshot frame;
        REQUIRE(items.publish(frame, {}));
        const auto* captured_light = termin::render_scene_sky_visibility(handle, &frame);
        REQUIRE(captured_light && captured_light->lightmap && captured_light->sh);
        CHECK_EQ(captured_light->revision, revision);
        const tc_mesh* captured = nullptr;
        for (const auto& item : frame.items()) {
            if ((item.flags & TC_RENDER_ITEM_FLAG_LIGHTMAPPED) && tc_mesh_handle_eq(item.payload.mesh.mesh_handle, a))
                captured = item.payload.mesh.geometry;
        }
        REQUIRE(captured);
        const auto first_x = [](const tc_mesh* mesh) {
            const auto* data = static_cast<const char*>(mesh->vertices) + mesh->indices[0] * mesh->layout.stride;
            float value;
            std::memcpy(&value, data, sizeof(value));
            return value;
        };
        CHECK_EQ(first_x(captured), 0.0f);

        // A compatible reimport changes positions but retains the baked corner order.
        vertices[0][0] = -2.0f;
        REQUIRE(tc_mesh_set_data(source.handle, vertices, 4, &layout, indices, 6, "moved quad"));
        REQUIRE(tc_mesh_set_submeshes(source.handle, sections, 2));
        const auto moved = inspect(left_renderer, left_uv, 5);
        CHECK_FALSE(tc_mesh_handle_eq(a, moved));
        CHECK_FALSE(tc_mesh_is_valid(a));
        CHECK_EQ(tc_mesh_count(), live);
        CHECK_EQ(tc_scene_get_sky_visibility(handle)->revision, revision);
        CHECK_EQ(first_x(captured), 0.0f);
        CHECK(tc_mesh_handle_eq(moved, inspect(left_renderer, left_uv, 5)));
        REQUIRE(tc_mesh_replace_content(source.handle, source.version(), original.get()));
        vertices[0][0] = 0.0f;
        const auto restored = inspect(left_renderer, left_uv, 5);
        CHECK_FALSE(tc_mesh_is_valid(moved));
        CHECK_EQ(tc_mesh_count(), live);
        REQUIRE(tc_scene_set_sky_visibility_with_lightmaps(handle, &field, bindings, 1));
        CHECK_FALSE(tc_mesh_is_valid(restored));
        CHECK_FALSE(tc_mesh_is_valid(b));
        CHECK_EQ(tc_mesh_count(), before);
        inspect(left_renderer, nullptr, 0);
        const auto replacement = inspect(right_renderer, right_uv, 4);
        REQUIRE(tc_scene_set_sky_visibility(handle, nullptr));
        CHECK_FALSE(tc_mesh_is_valid(replacement));
        CHECK(termin::render_scene_sky_visibility(handle, &frame) == captured_light);
        CHECK_EQ(captured_light->lightmap[6], 100000.0f);
        inspect(right_renderer, nullptr, 0);
        REQUIRE(tc_scene_set_sky_visibility_with_lightmaps(handle, &field, bindings, 1));
        const auto last = inspect(right_renderer, right_uv, 4);
        scene.remove_entity(right);
        auto recycled = scene.create_entity("recycled");
        REQUIRE_EQ(recycled.handle().id.index, right.handle().id.index);
        CHECK_NEQ(recycled.handle().id.generation, right.handle().id.generation);
        size_t section = 0;
        CHECK(tc_mesh_handle_is_invalid(tc_scene_get_lightmap_mesh(right.handle(), source.handle, &section)));
        CHECK(tc_mesh_handle_is_invalid(tc_scene_get_lightmap_mesh(recycled.handle(), source.handle, &section)));
        scene.destroy();
        CHECK_FALSE(tc_mesh_is_valid(last));
        CHECK_EQ(tc_mesh_count(), before);
        CHECK_EQ(first_x(captured), 0.0f);
        CHECK(tc_vertex_layout_find(&captured->layout, "lightmap_uv") != nullptr);
        CHECK_EQ(captured_light->lightmap[6], 100000.0f);
        CHECK_EQ(captured_light->sh[0], 0.25f);
    }
    tc_mesh_shutdown();
    tc_material_shutdown();
}

TEST_CASE("Lightmap bindings can precede their receivers and recover independently after reimport") {
    tc_scene_ext_registry_init();
    tc_scene_render_state_extension_init();
    tc_mesh_init();
    const auto baseline = tc_mesh_count();
    {
        auto scene = termin::TcSceneRef::create("lazy-lightmaps");
        auto stable = scene.create_entity("stable");
        const uint8_t sky = 173;
        const float sh[12] = {0.25f};
        const float atlas[] = {1, 2, 3, 4};
        const tc_sky_visibility field{&sky, 1, 1, 1, {0, 0, 0}, 1, 0, nullptr, sh, atlas, 1, 1};
        constexpr char future_uuid[] = "27e2c40d-2a55-419a-82fb-051eaf719259";
        char input_uuid[sizeof(future_uuid)];
        std::memcpy(input_uuid, future_uuid, sizeof(future_uuid));
        float uv[] = {0.25f, 0, 1, 0, 0, 1};
        const tc_lightmap_binding bindings[] = {
            {tc_entity_uuid(stable.handle()), uv, 3}, {input_uuid, uv, 3}};
        REQUIRE(tc_scene_set_sky_visibility_with_lightmaps(scene.handle(), &field, bindings, 2));
        const auto revision = tc_scene_get_sky_visibility(scene.handle())->revision;
        CHECK_EQ(tc_mesh_count(), baseline);
        input_uuid[0] = 'a';
        uv[0] = 0.75f;

        auto receiver = scene.create_entity("late");
        tc_entity_set_uuid(receiver.handle(), future_uuid);
        auto source = termin::TcMesh::adopt(tc_mesh_declare("late-source", "late"));
        size_t section = 0;
        CHECK(tc_mesh_handle_is_invalid(tc_scene_get_lightmap_mesh(receiver.handle(), source.handle, &section)));
        CHECK_FALSE(tc_mesh_is_loaded(source.handle));
        CHECK_EQ(tc_mesh_count(), baseline + 1);

        const auto layout = tc_vertex_layout_pos();
        const uint32_t indices[] = {0, 1, 2, 0, 2, 3};
        float vertices[][3] = {{0, 0, 0}, {1, 0, 0}, {1, 1, 0}, {0, 1, 0}};
        const auto publish = [&](tc_mesh_handle mesh, size_t count) {
            REQUIRE(tc_mesh_set_data(mesh, vertices, 4, &layout, indices, count, "receiver"));
        };
        auto other = termin::TcMesh::adopt(tc_mesh_create("stable-source"));
        publish(other.handle, 3);
        const auto permanent = tc_scene_get_lightmap_mesh(stable.handle(), other.handle, &section);
        REQUIRE(tc_mesh_is_valid(permanent));
        const auto check_geometry = [](tc_mesh_handle derived, float x) {
            const auto mesh = termin::TcMeshRead::read(derived);
            REQUIRE(mesh);
            const auto* attr = tc_vertex_layout_find(&mesh->layout, "lightmap_uv");
            REQUIRE(attr);
            const auto* data = static_cast<const char*>(mesh->vertices) + mesh->indices[0] * mesh->layout.stride;
            const float expected_uv[] = {0.25f, 0};
            CHECK_EQ(std::memcmp(data, &x, sizeof(x)), 0);
            CHECK_EQ(std::memcmp(data + attr->offset, expected_uv, sizeof(expected_uv)), 0);
        };
        publish(source.handle, 3);
        const auto first = tc_scene_get_lightmap_mesh(receiver.handle(), source.handle, &section);
        check_geometry(first, 0.0f);
        CHECK_EQ(tc_mesh_count(), baseline + 4);

        // The cache owns only its derived record. Reusing the source slot
        // with the same UUID and version still selects a different generation.
        const auto old = source.read();
        REQUIRE(old);
        source = {};
        REQUIRE_FALSE(tc_mesh_is_valid(old->handle));
        source = termin::TcMesh::adopt(tc_mesh_declare("late-source", "late"));
        REQUIRE_EQ(source.handle.index, old->handle.index);
        REQUIRE_NEQ(source.handle.generation, old->handle.generation);
        vertices[0][0] = -1;
        publish(source.handle, 3);
        REQUIRE_EQ(source.version(), old->header.version);
        const auto next = tc_scene_get_lightmap_mesh(receiver.handle(), source.handle, &section);
        check_geometry(next, -1.0f);
        CHECK_FALSE(tc_mesh_is_valid(first));
        CHECK_EQ(tc_mesh_count(), baseline + 4);

        // The held input, not a fresh lookup at its old index, defines this draw.
        check_geometry(tc_scene_get_lightmap_mesh_for_geometry(receiver.handle(), old.get(), &section), 0.0f);
        check_geometry(tc_scene_get_lightmap_mesh(receiver.handle(), source.handle, &section), -1.0f);
        CHECK_EQ(tc_mesh_count(), baseline + 4);

        // Two triangles no longer fit the three baked corners. Neither the
        // other instance nor the shared lighting data is discarded.
        publish(source.handle, 6);
        for (int attempt = 0; attempt < 2; ++attempt) {
            CHECK(tc_mesh_handle_is_invalid(tc_scene_get_lightmap_mesh(receiver.handle(), source.handle, &section)));
            CHECK(tc_mesh_handle_eq(permanent, tc_scene_get_lightmap_mesh(stable.handle(), other.handle, &section)));
            const auto* current = tc_scene_get_sky_visibility(scene.handle());
            REQUIRE(current && current->values && current->sh && current->lightmap);
            CHECK_EQ(current->revision, revision);
            CHECK_EQ(current->values[0], sky);
            CHECK_EQ(current->sh[0], sh[0]);
            CHECK_EQ(current->lightmap[1], atlas[1]);
        }
        publish(source.handle, 3);
        const auto recovered = tc_scene_get_lightmap_mesh(receiver.handle(), source.handle, &section);
        check_geometry(recovered, -1.0f);
        CHECK_EQ(tc_mesh_count(), baseline + 4);
        scene.destroy();
        CHECK_FALSE(tc_mesh_is_valid(recovered));
        CHECK_FALSE(tc_mesh_is_valid(permanent));
        CHECK_EQ(tc_mesh_count(), baseline + 2);
    }
    CHECK_EQ(tc_mesh_count(), baseline);
    tc_mesh_shutdown();
}

TEST_CASE("Lightmap derives flat normals and missing material inputs without overwriting custom attributes") {
    tc_scene_ext_registry_init();
    tc_scene_render_state_extension_init();
    tc_mesh_init();
    {
        auto scene = termin::TcSceneRef::create("lightmap-flat");
        auto entity = scene.create_entity("wedge");
        auto source = termin::TcMesh::adopt(tc_mesh_create("lightmap-wedge"));
        auto layout = tc_vertex_layout_pos();
        REQUIRE(tc_vertex_layout_add(&layout, "custom", 1, TC_ATTRIB_FLOAT32, 4));
        const float vertices[][4] = {{0, 0, 0, 7}, {1, 0, 0, 8}, {0, 1, 0, 9}, {0, 0, 1, 10}};
        const uint32_t indices[] = {0, 1, 2, 0, 3, 1};
        REQUIRE(tc_mesh_set_data(source.handle, vertices, 4, &layout, indices, 6, "wedge"));
        const uint8_t sky = 255;
        const float sh[12] = {};
        const float atlas[] = {1, 1, 1, 1};
        const float uv[] = {0, 0, 1, 0, 0, 1, 0, 0, 1, 1, 1, 0};
        const tc_sky_visibility field{&sky, 1, 1, 1, {0, 0, 0}, 1, 0, nullptr, sh, atlas, 1, 1};
        const tc_lightmap_binding binding{tc_entity_uuid(entity.handle()), uv, 6};
        REQUIRE(tc_scene_set_sky_visibility_with_lightmaps(scene.handle(), &field, &binding, 1));
        size_t section = 0;
        const auto mesh = termin::TcMeshRead::read(tc_scene_get_lightmap_mesh(entity.handle(), source.handle, &section));
        REQUIRE(mesh.get() != nullptr);
        const auto original = source.read();
        REQUIRE(original.get() != nullptr);
        REQUIRE_EQ(mesh->vertex_count, 6u);
        CHECK_EQ(original->layout.attrib_count, 2u);
        CHECK_EQ(original->vertex_count, 4u);
        const auto* lightmap = tc_vertex_layout_find(&mesh->layout, "lightmap_uv");
        const auto* normal = tc_vertex_layout_find(&mesh->layout, "normal");
        const auto* uv0 = tc_vertex_layout_find(&mesh->layout, "uv");
        const auto* tangent = tc_vertex_layout_find(&mesh->layout, "tangent");
        REQUIRE(lightmap && normal && uv0 && tangent);
        CHECK_EQ(lightmap->location, 5u);
        const float expected[][3] = {{0, 0, 1}, {0, 1, 0}};
        const float zeros[4] = {};
        for (size_t i = 0; i < 6; ++i) {
            const auto* data = static_cast<const char*>(mesh->vertices) + mesh->indices[i] * mesh->layout.stride;
            CHECK_EQ(std::memcmp(data, vertices[indices[i]], layout.stride), 0);
            CHECK_EQ(std::memcmp(data + uv0->offset, zeros, 2 * sizeof(float)), 0);
            CHECK_EQ(std::memcmp(data + tangent->offset, zeros, 4 * sizeof(float)), 0);
            CHECK_EQ(std::memcmp(data + lightmap->offset, uv + i * 2, 2 * sizeof(float)), 0);
            float actual[3];
            std::memcpy(actual, data + normal->offset, sizeof(actual));
            for (size_t j = 0; j < 3; ++j)
                CHECK_EQ(actual[j], expected[i / 3][j]);
        }
        scene.destroy();
    }
    tc_mesh_shutdown();
}

TEST_CASE("MeshRenderer honors cast_shadow for render items and shader usage collection") {
    tc_material_init();
    tc_mesh_init();
    {
        const auto owner = make_test_material("mesh-shadow-toggle", {"opaque", "shadow"});
        const auto handle = owner.handle;

        termin::TcMesh mesh = make_two_submesh_mesh();
        REQUIRE(mesh.is_valid());
        auto scene = termin::TcSceneRef::create("mesh-shadow-toggle");
        auto entity = scene.create_entity("mesh");
        auto* mesh_component = new termin::MeshComponent();
        mesh_component->set_mesh(mesh);
        entity.add_component(mesh_component);
        auto* renderer = new termin::MeshRenderer();
        renderer->set_material(termin::TcMaterial(handle));
        entity.add_component(renderer);

        for (const bool casts_shadow : {true, false, true}) {
            renderer->cast_shadow = casts_shadow;
            CHECK_EQ(tc_phase_mask_contains(renderer->get_phase_mask(), TC_PHASE_SHADOW), casts_shadow);
            for (const auto phase : {TC_PHASE_OPAQUE, TC_PHASE_SHADOW, TC_PHASE_NONE}) {
                tc_render_item_collect_context context{};
                context.phase = phase;
                context.flags = TC_RENDER_ITEM_COLLECT_FLAG_ALLOW_MISSING_MATERIAL_PHASE;
                termin::RenderItemCollection collection;
                REQUIRE(termin::collect_drawable_render_items(renderer->tc_component_ptr(), context, collection));
                size_t opaque_count = 0;
                size_t shadow_count = 0;
                for (const auto& item : collection.items) {
                    REQUIRE(item.material_phase != nullptr);
                    opaque_count += item.material_phase->phase == TC_PHASE_OPAQUE;
                    shadow_count += item.material_phase->phase == TC_PHASE_SHADOW;
                }
                CHECK_EQ(opaque_count, phase != TC_PHASE_SHADOW ? 2u : 0u);
                CHECK_EQ(shadow_count, phase != TC_PHASE_OPAQUE && casts_shadow ? 2u : 0u);
                check_materials_match_render_items(*renderer, context);
            }
        }

        renderer->bake_static = true;
        renderer->visible_in_camera = false;
        CHECK_EQ(renderer->get_phase_mask(), TC_PHASE_SHADOW);
        for (const auto phase : {TC_PHASE_OPAQUE, TC_PHASE_DEPTH, TC_PHASE_NORMAL, TC_PHASE_ID,
                                 TC_PHASE_SHADOW, TC_PHASE_NONE}) {
            tc_render_item_collect_context context{};
            context.phase = phase;
            context.flags = TC_RENDER_ITEM_COLLECT_FLAG_ALLOW_MISSING_MATERIAL_PHASE;
            auto materials = enumerate_materials(*renderer, context);
            CHECK_EQ(materials.size(), phase == TC_PHASE_SHADOW || phase == TC_PHASE_NONE ? 2u : 0u);
            check_materials_match_render_items(*renderer, context);
        }

        termin::TcSceneRenderItemSource source(scene.handle());
        termin::RenderItemSnapshot snapshot;
        REQUIRE(source.publish(snapshot, {}));
        CHECK_EQ(snapshot.item_count(), 2u);
        CHECK_EQ(snapshot.phase_item_indices(TC_PHASE_SHADOW).size(), 2u);
        renderer->cast_shadow = false;
        CHECK_EQ(renderer->get_phase_mask(), TC_PHASE_NONE);
        REQUIRE(source.publish(snapshot, {}));
        CHECK_EQ(snapshot.item_count(), 0u);
        renderer->visible_in_camera = true;
        REQUIRE(source.publish(snapshot, {}));
        CHECK_EQ(snapshot.phase_item_indices(TC_PHASE_OPAQUE).size(), 2u);
        CHECK(snapshot.phase_item_indices(TC_PHASE_SHADOW).empty());
        renderer->cast_shadow = true;
        entity.set_visible(false);
        REQUIRE(source.publish(snapshot, {}));
        CHECK_EQ(snapshot.item_count(), 0u);
        scene.destroy();
    }
    tc_mesh_shutdown();
    tc_material_shutdown();
}

TEST_CASE("MeshRenderer can emit material-phaseless mesh render items for pick passes") {
    tc_material_init();
    tc_mesh_init();

    auto material = make_test_material("mesh-renderer-render-item-opaque-only", {"opaque"});

    termin::TcMesh mesh = make_two_submesh_mesh();
    REQUIRE(mesh.is_valid());

    termin::TcSceneRef scene = termin::TcSceneRef::create("mesh-renderer-render-items-pick");
    termin::Entity entity = scene.create_entity("mesh");

    auto* mesh_component = new termin::MeshComponent();
    mesh_component->set_mesh(mesh);
    entity.add_component(mesh_component);

    auto* renderer = new termin::MeshRenderer();
    renderer->set_material(material);
    renderer->set_material_slot(1, material);
    entity.add_component(renderer);

    tc_render_item_collect_context collect_context{};
    collect_context.phase = TC_PHASE_ID;
    collect_context.flags = TC_RENDER_ITEM_COLLECT_FLAG_ALLOW_MISSING_MATERIAL_PHASE;
    collect_context.debug_pass_name = "IdPass";

    termin::RenderItemCollection collection;
    REQUIRE(termin::collect_drawable_render_items(renderer->tc_component_ptr(), collect_context, collection));

    const std::vector<tc_render_item>& items = collection.items;
    REQUIRE(items.size() == 2u);
    CHECK(items[0].kind == TC_RENDER_ITEM_KIND_MESH);
    CHECK(items[0].material_phase == nullptr);
    CHECK((items[0].flags & TC_RENDER_ITEM_FLAG_HAS_MATERIAL_PHASE) == 0u);
    CHECK(items[1].kind == TC_RENDER_ITEM_KIND_MESH);
    CHECK(items[1].material_phase == nullptr);
    CHECK((items[1].flags & TC_RENDER_ITEM_FLAG_HAS_MATERIAL_PHASE) == 0u);

    renderer->visible_in_camera = false;
    CHECK(enumerate_materials(*renderer, collect_context).empty());
    collect_context.phase = TC_PHASE_SHADOW;
    CHECK_EQ(enumerate_materials(*renderer, collect_context).size(), 2u);
    check_materials_match_render_items(*renderer, collect_context);
    collect_context.phase = TC_PHASE_NONE;
    CHECK(enumerate_materials(*renderer, collect_context).empty());
    auto edit = material.edit();
    REQUIRE(tc_material_remove_phase(edit.get(), 0));
    REQUIRE(edit.commit());
    CHECK(enumerate_materials(*renderer, collect_context).empty());

    scene.destroy();
    tc_mesh_shutdown();
    tc_material_shutdown();
}

TEST_CASE("LineRenderer emits canonical world tube as a line batch render item") {
    tc_material_init();
    tc_shader_init();

    termin::TcSceneRef scene = termin::TcSceneRef::create("line-renderer-render-items");
    termin::Entity entity = scene.create_entity("line");

    auto* renderer = new termin::LineRenderer();
    renderer->set_points({tc_vec3{0, 0, 0}, tc_vec3{1, 0, 0}});
    renderer->set_width(0.25f);
    entity.add_component(renderer);

    tc_render_item_collect_context collect_context{};
    collect_context.phase = TC_PHASE_OPAQUE;
    collect_context.debug_pass_name = "test";

    termin::RenderItemCollection collection;
    REQUIRE(termin::collect_drawable_render_items(renderer->tc_component_ptr(), collect_context, collection));

    const std::vector<tc_render_item>& items = collection.items;
    REQUIRE(items.size() == 1u);
    CHECK(items[0].kind == TC_RENDER_ITEM_KIND_LINE_BATCH);
    CHECK(termin::render_scene_item_component(items[0]) == renderer->tc_component_ptr());
    CHECK(items[0].geometry_id == 0);
    CHECK(items[0].payload.line_batch.points != nullptr);
    CHECK(items[0].payload.line_batch.point_count == 2u);
    CHECK(items[0].payload.line_batch.width == 0.25f);
    CHECK(items[0].payload.line_batch.tube_sides == 6);
    CHECK((items[0].flags & TC_RENDER_ITEM_FLAG_HAS_MODEL_MATRIX) != 0u);
    CHECK((items[0].flags & TC_RENDER_ITEM_FLAG_HAS_MATERIAL_PHASE) != 0u);

    const tc_render_item_vec3* collected_points = items[0].payload.line_batch.points;
    renderer->set_points({tc_vec3{5, 0, 0}, tc_vec3{6, 0, 0}});
    REQUIRE(items[0].payload.line_batch.points == collected_points);
    CHECK(items[0].payload.line_batch.points[0].x == 0.0);
    CHECK(items[0].payload.line_batch.points[1].x == 1.0);

    scene.destroy();
    tc_material_shutdown();
    tc_shader_shutdown();
}

TEST_CASE("LineRenderer can emit material-phaseless line render items for pick passes") {
    tc_material_init();
    tc_shader_init();

    register_line_test_types();
    CHECK(termin::render_item_encoder_supports_phase(TC_RENDER_ITEM_KIND_LINE_BATCH, TC_PHASE_ID));
    termin::RenderItemEncoderCapabilities line_capabilities{};
    REQUIRE(termin::get_render_item_encoder_capabilities(TC_RENDER_ITEM_KIND_LINE_BATCH, line_capabilities));
    CHECK(line_capabilities.phase_mask != TC_PHASE_NONE);
    CHECK(line_capabilities.supported_task_input_mask ==
          (termin::render_item_task_input_bit(termin::RenderItemTaskInput::DrawContext) |
           termin::render_item_task_input_bit(termin::RenderItemTaskInput::ModelMatrix) |
           termin::render_item_task_input_bit(termin::RenderItemTaskInput::OverrideColor)));
    CHECK(line_capabilities.required_task_input_mask ==
          termin::render_item_task_input_bit(termin::RenderItemTaskInput::DrawContext));

    termin::TcSceneRef scene = termin::TcSceneRef::create("line-renderer-render-items-pick");
    termin::Entity entity = scene.create_entity("line");

    auto* renderer = new termin::LineRenderer();
    renderer->set_points({tc_vec3{0, 0, 0}, tc_vec3{1, 0, 0}});
    auto material = make_test_material("line-renderer-render-item-pick-opaque-only", {"opaque"});
    renderer->set_material(material);
    entity.add_component(renderer);

    tc_render_item_collect_context collect_context{};
    collect_context.phase = TC_PHASE_ID;
    collect_context.flags = TC_RENDER_ITEM_COLLECT_FLAG_ALLOW_MISSING_MATERIAL_PHASE;
    collect_context.debug_pass_name = "IdPass";

    termin::RenderItemCollection collection;
    REQUIRE(termin::collect_drawable_render_items(renderer->tc_component_ptr(), collect_context, collection));

    const std::vector<tc_render_item>& items = collection.items;
    REQUIRE(items.size() == 1u);
    CHECK(items[0].kind == TC_RENDER_ITEM_KIND_LINE_BATCH);
    CHECK(items[0].material_phase == nullptr);
    CHECK((items[0].flags & TC_RENDER_ITEM_FLAG_HAS_MATERIAL_PHASE) == 0u);
    CHECK((items[0].flags & TC_RENDER_ITEM_FLAG_HAS_MODEL_MATRIX) != 0u);

    scene.destroy();
    tc_material_shutdown();
    tc_shader_shutdown();
}

TEST_CASE("MaterialPass graph input suppresses only the overridden authored texture") {
    tc_material_phase phase{};
    const tc_texture_handle color{4, 1}, depth{5, 1};
    REQUIRE(tc_material_phase_set_texture(&phase, "u_color", color));
    REQUIRE(tc_material_phase_set_texture(&phase, "u_depth", depth));
    termin::detail::MaterialPassParameters parameters(phase);
    parameters.override_texture("u_color");
    CHECK(tc_texture_handle_is_invalid(parameters.phase().textures[0].texture));
    CHECK(tc_texture_handle_eq(parameters.phase().textures[1].texture, depth));
    CHECK(tc_texture_handle_eq(phase.textures[0].texture, color));
}

TEST_CASE("MaterialPass texel sizes are local to the current fullscreen draw") {
    tc_material_init();
    {
        auto material = make_test_material("fullscreen-input-dimensions", {"opaque"});
        const auto held = material.read();
        const auto* phase = held.default_phase();
        REQUIRE(phase != nullptr);
        termin::detail::MaterialPassParameters first(*phase);
        CHECK(&first.phase() == phase);
        REQUIRE(first.set_texel_size("u_color_texel_size", 16, 8));
        REQUIRE(first.set_texel_size("u_depth_texel_size", 32, 4));
        termin::detail::MaterialPassParameters second(*phase);
        REQUIRE(second.set_texel_size("u_color_texel_size", 64, 32));
        const auto* color = tc_material_phase_find_uniform(&first.phase(), "u_color_texel_size");
        REQUIRE(color != nullptr);
        CHECK_EQ(color->data.v2[0], 1.0f / 16);
        CHECK_EQ(color->data.v2[1], 1.0f / 8);
        CHECK(tc_material_phase_find_uniform(&first.phase(), "u_depth_texel_size") != nullptr);
        CHECK(tc_material_phase_find_uniform(&second.phase(), "u_depth_texel_size") == nullptr);
        CHECK_EQ(second.phase().uniforms[0].data.v2[0], 1.0f / 64);
        CHECK_EQ(phase->uniform_count, 0u);
        CHECK_EQ(material.version(), held->header.version);
        CHECK(first.phase().owner_version == held.get());
    }
    tc_material_shutdown();
}

TEST_CASE("WorldTextComponent emits text batch render items with owned text payload") {
    tc_material_init();
    tc_shader_init();

    termin::TcSceneRef scene = termin::TcSceneRef::create("world-text-render-items");
    termin::Entity entity = scene.create_entity("label");

    auto* text = new termin::WorldTextComponent();
    text->set_text("hello");
    text->set_font_path("font-a.ttf");
    text->set_phase_mark("transparent");
    text->set_size(0.75f);
    text->set_anchor(termin::WorldTextAnchor::Right);
    text->set_orientation(termin::WorldTextOrientation::Fixed);
    text->set_local_offset(termin::Vec3{1.0, 2.0, 3.0});
    entity.add_component(text);

    tc_render_item_collect_context collect_context{};
    collect_context.phase = TC_PHASE_TRANSPARENT;
    collect_context.debug_pass_name = "ColorPass";

    termin::RenderItemCollection collection;
    REQUIRE(termin::collect_drawable_render_items(text->tc_component_ptr(), collect_context, collection));

    REQUIRE(collection.items.size() == 1u);
    const tc_render_item& item = collection.items[0];
    CHECK(item.kind == TC_RENDER_ITEM_KIND_TEXT_BATCH);
    CHECK(termin::render_scene_item_component(item) == text->tc_component_ptr());
    CHECK(item.geometry_id == 0);
    CHECK(item.material_phase != nullptr);
    REQUIRE(item.payload.text_batch.text != nullptr);
    REQUIRE(item.payload.text_batch.font_path != nullptr);
    CHECK(std::strcmp(item.payload.text_batch.text, "hello") == 0);
    CHECK(std::strcmp(item.payload.text_batch.font_path, "font-a.ttf") == 0);
    CHECK(item.payload.text_batch.size == 0.75f);
    CHECK(item.payload.text_batch.anchor == static_cast<uint32_t>(termin::WorldTextAnchor::Right));
    CHECK(item.payload.text_batch.orientation == static_cast<uint32_t>(termin::WorldTextOrientation::Fixed));
    CHECK(item.payload.text_batch.local_offset.x == 1.0);
    CHECK(item.payload.text_batch.local_offset.y == 2.0);
    CHECK(item.payload.text_batch.local_offset.z == 3.0);

    tc_render_item_collect_context id_collect_context{};
    id_collect_context.phase = TC_PHASE_ID;
    id_collect_context.debug_pass_name = "IdPass";
    termin::RenderItemCollection id_collection;
    REQUIRE(termin::collect_drawable_render_items(text->tc_component_ptr(), id_collect_context, id_collection));
    REQUIRE(id_collection.items.size() == 1u);
    CHECK(id_collection.items[0].kind == TC_RENDER_ITEM_KIND_TEXT_BATCH);
    CHECK(id_collection.items[0].material_phase == item.material_phase);

    // Per-label color changes affect only the next item's payload. A routing
    // change publishes one new version and leaves the collected phase intact.
    text->set_color(termin::SrgbColor{0.0f, 1.0f, 0.0f, 0.5f});
    termin::RenderItemCollection green;
    REQUIRE(termin::collect_drawable_render_items(text->tc_component_ptr(), collect_context, green));
    REQUIRE_EQ(green.items.size(), 1u);
    CHECK(green.items[0].material_phase == item.material_phase);
    CHECK_EQ(green.items[0].payload.text_batch.color.x, 0.0f);
    CHECK_EQ(item.payload.text_batch.color.x, 1.0f);
    text->set_priority(17);
    termin::RenderItemCollection changed;
    REQUIRE(termin::collect_drawable_render_items(text->tc_component_ptr(), collect_context, changed));
    REQUIRE_EQ(changed.items.size(), 1u);
    REQUIRE(changed.items[0].material_phase != nullptr);
    CHECK_EQ(changed.items[0].material_phase->priority, 17);
    CHECK_EQ(item.material_phase->priority, 0);
    CHECK_EQ(changed.items[0].material_phase->owner_version->header.version,
             item.material_phase->owner_version->header.version + 1);

    const char* collected_text = item.payload.text_batch.text;
    const char* collected_font_path = item.payload.text_batch.font_path;
    text->set_text("changed");
    text->set_font_path("font-b.ttf");
    REQUIRE(item.payload.text_batch.text == collected_text);
    REQUIRE(item.payload.text_batch.font_path == collected_font_path);
    CHECK(std::strcmp(item.payload.text_batch.text, "hello") == 0);
    CHECK(std::strcmp(item.payload.text_batch.font_path, "font-a.ttf") == 0);

    scene.destroy();
    tc_material_shutdown();
    tc_shader_shutdown();
}

TEST_CASE("Skinned material enumeration excludes unused slots and never prepares deformation") {
    tc_material_init();
    tc_mesh_init();
    {
        const auto used_owner = make_test_material("enumerated-mesh-used", {"opaque", "transparent"});
        const auto used = used_owner.handle;
        const auto unused_owner = make_test_material("enumerated-mesh-unused", {"opaque"});
        const auto unused = unused_owner.handle;
        termin::TcMesh mesh = make_two_submesh_mesh();
        REQUIRE(mesh.is_valid());
        const auto original = mesh.read();
        REQUIRE(original.get() != nullptr);
        REQUIRE(tc_mesh_set_submeshes(mesh.handle, original->submeshes, 1));

        termin::TcSceneRef scene = termin::TcSceneRef::create("enumerated-skinned-mesh");
        termin::Entity owner = scene.create_entity("mesh");
        auto* mesh_component = new termin::MeshComponent();
        mesh_component->set_mesh(mesh);
        owner.add_component(mesh_component);
        auto* renderer = new CountingSkinnedRenderer();
        renderer->set_material(termin::TcMaterial(used));
        renderer->set_material_slot(1, termin::TcMaterial(unused));
        renderer->set_material_slot(2, termin::TcMaterial(unused));
        renderer->_bone_count = 7;
        renderer->_bone_matrices_flat = {123.0f};
        owner.add_component(renderer);

        tc_render_item_collect_context context{};
        auto materials = enumerate_materials(*renderer, context);
        REQUIRE_EQ(materials.size(), 2u);
        for (const auto material : materials) {
            CHECK(tc_material_handle_eq(material, used));
        }
        CHECK_EQ(renderer->model_queries, 0u);
        CHECK_EQ(renderer->skin_payload_queries, 0u);
        CHECK_EQ(renderer->skin_preparations, 0u);
        CHECK_EQ(renderer->_bone_count, 7);
        CHECK_EQ(renderer->_bone_matrices_flat.front(), 123.0f);
        check_materials_match_render_items(*renderer, context);
        CHECK_EQ(renderer->model_queries, 1u);
        CHECK_EQ(renderer->skin_payload_queries, 2u);
        CHECK_EQ(renderer->skin_preparations, 1u);

        context.phase = TC_PHASE_TRANSPARENT;
        check_materials_match_render_items(*renderer, context);
        context.phase = TC_PHASE_ID;
        CHECK(enumerate_materials(*renderer, context).empty());
        context.flags = TC_RENDER_ITEM_COLLECT_FLAG_ALLOW_MISSING_MATERIAL_PHASE;
        check_materials_match_render_items(*renderer, context);
        renderer->visible_in_camera = false;
        const size_t before_cutaway = renderer->skin_preparations;
        check_materials_match_render_items(*renderer, context);
        CHECK_EQ(renderer->skin_preparations, before_cutaway);
        renderer->visible_in_camera = true;
        REQUIRE(tc_mesh_set_data(mesh.handle, original->vertices, original->vertex_count, &original->layout,
                                 nullptr, 0, nullptr));
        CHECK(enumerate_materials(*renderer, context).empty());
        const size_t preparations = renderer->skin_preparations;
        check_materials_match_render_items(*renderer, context);
        CHECK_EQ(renderer->skin_preparations, preparations);
        scene.destroy();
    }
    tc_mesh_shutdown();
    tc_material_shutdown();
}

TEST_CASE("Skinned collection prepares one fresh pose for all submeshes and phases") {
    tc_material_init();
    tc_mesh_init();
    tc_skeleton_init();
    {
        const auto material_owner = make_test_material("skin-collection-material", {"opaque", "transparent"});
        const auto material = material_owner.handle;
        termin::TcMesh mesh = make_two_submesh_mesh();
        REQUIRE(mesh.is_valid());
        termin::TcSkeleton skeleton = termin::TcSkeleton::create("skin-collection-skeleton", "skin-collection-skeleton");
        tc_skeleton_bone_desc bones[2]{};
        for (size_t index = 0; index < 2; ++index) {
            bones[index].name = index == 0 ? "root" : "child";
            bones[index].parent_index = -1;
            bones[index].inverse_bind_matrix = tc_mat44_identity();
            bones[index].bind_rotation = tc_quat_identity();
            bones[index].bind_scale = tc_vec3_one();
        }
        REQUIRE(skeleton.replace_bones(bones, 2));

        termin::TcSceneRef scene = termin::TcSceneRef::create("skin-collection");
        termin::Entity first = scene.create_entity("first-mesh");
        termin::Entity second = scene.create_entity("second-mesh");
        termin::Entity bone = scene.create_entity("root");
        termin::Entity child = scene.create_entity("child");
        first.transform().set_local_position({3, 0, 0});
        second.transform().set_local_position({-2, 0, 0});
        bone.transform().set_local_position({7, 0, 0});
        child.transform().set_local_position({11, 0, 0});
        auto* controller = new termin::SkeletonController();
        controller->set_skeleton(skeleton);
        controller->set_bone_entities({bone, child});
        first.add_component(controller);
        // Direct collection must refresh even if lifecycle preparation is skipped.
        controller->set_enabled(false);

        auto make_renderer = [&](termin::Entity owner) {
            auto* mesh_component = new termin::MeshComponent();
            mesh_component->set_mesh(mesh);
            owner.add_component(mesh_component);
            auto* renderer = new CountingSkinnedRenderer();
            renderer->set_material(termin::TcMaterial(material));
            renderer->set_material_slot(1, termin::TcMaterial(material));
            owner.add_component(renderer);
            renderer->set_skeleton_controller(controller);
            return renderer;
        };
        auto* renderer = make_renderer(first);
        auto* other = make_renderer(second);
        tc_render_item_collect_context context{};
        auto collect = [&](CountingSkinnedRenderer* producer) {
            termin::RenderItemCollection result;
            REQUIRE(termin::collect_drawable_render_items(producer->tc_component_ptr(), context, result));
            return result;
        };
        auto check_pose = [](const termin::RenderItemCollection& result, float root_x, float child_x) {
            REQUIRE_EQ(result.items.size(), 4u);
            for (size_t index = 0; index < result.items.size(); ++index) {
                const auto& item = result.items[index];
                CHECK_EQ(item.geometry_id, static_cast<int>(index / 2));
                CHECK_EQ(item.payload.mesh.submesh_index, index / 2);
                CHECK((item.flags & TC_RENDER_ITEM_FLAG_HAS_SKINNING_MATRICES) != 0u);
                REQUIRE_EQ(item.payload.mesh.skinning_matrix_count, 2u);
                REQUIRE(item.payload.mesh.skinning_matrices != nullptr);
                CHECK_EQ(item.payload.mesh.skinning_matrices[12], root_x);
                CHECK_EQ(item.payload.mesh.skinning_matrices[28], child_x);
                CHECK_EQ(item.payload.mesh.skinning_matrices[0], 1.0f);
                CHECK_EQ(item.payload.mesh.skinning_matrices[31], 1.0f);
            }
        };
        const auto initial = collect(renderer);
        check_pose(initial, 4.0f, 8.0f);
        CHECK_EQ(renderer->skin_preparations, 1u);
        CHECK_EQ(renderer->skin_payload_queries, 4u);
        const float* retained_pose = renderer->_bone_matrices_flat.data();
        const auto shared_root = collect(other);
        check_pose(shared_root, 9.0f, 13.0f);
        CHECK_EQ(other->skin_preparations, 1u);
        check_pose(initial, 4.0f, 8.0f);

        bone.transform().set_local_position({15, 0, 0});
        child.transform().set_local_position({19, 0, 0});
        check_pose(collect(renderer), 12.0f, 16.0f);
        CHECK_EQ(renderer->_bone_matrices_flat.data(), retained_pose);
        // Rewind-like backwards transforms and a changed renderer root are fresh.
        bone.transform().set_local_position({1, 0, 0});
        child.transform().set_local_position({5, 0, 0});
        first.transform().set_local_position({4, 0, 0});
        check_pose(collect(renderer), -3.0f, 1.0f);
        CHECK_EQ(renderer->skin_preparations, 3u);
        CHECK_EQ(renderer->skin_payload_queries, 12u);
        check_pose(shared_root, 9.0f, 13.0f);

        // A failed refresh cannot attach the previous valid skinning payload.
        controller->set_bone_entities({bone, termin::Entity()});
        const auto failed = collect(renderer);
        REQUIRE_EQ(failed.items.size(), 4u);
        CHECK_EQ(renderer->_bone_count, 0);
        CHECK(renderer->_bone_matrices_flat.empty());
        for (const auto& item : failed.items) {
            CHECK((item.flags & TC_RENDER_ITEM_FLAG_HAS_SKINNING_MATRICES) == 0u);
            CHECK((item.flags & TC_RENDER_ITEM_FLAG_CONSERVATIVE_MESH_BOUNDS) != 0u);
            CHECK_EQ(item.payload.mesh.skinning_matrix_count, 0u);
            CHECK(item.payload.mesh.skinning_matrices == nullptr);
        }
        controller->set_bone_entities({bone, child});
        check_pose(collect(renderer), -3.0f, 1.0f);
        CHECK_EQ(renderer->skin_preparations, 5u);

        context.phase = TC_PHASE_ID;
        const size_t before_empty = renderer->skin_preparations;
        CHECK(collect(renderer).items.empty());
        CHECK_EQ(renderer->skin_preparations, before_empty);
        context.flags = TC_RENDER_ITEM_COLLECT_FLAG_ALLOW_MISSING_MATERIAL_PHASE;
        const auto pick = collect(renderer);
        REQUIRE_EQ(pick.items.size(), 2u);
        CHECK_EQ(renderer->skin_preparations, before_empty + 1);
        for (const auto& item : pick.items) {
            CHECK(item.material_phase == nullptr);
            CHECK_EQ(item.payload.mesh.skinning_matrices[12], -3.0f);
        }
        scene.destroy();
    }
    tc_skeleton_shutdown();
    tc_mesh_shutdown();
    tc_material_shutdown();
}

TEST_CASE("SkinnedMeshRenderer opts into approximate undeformed bounds while retaining bone payload") {
    tc_skeleton_init();
    {
        termin::TcSkeleton skeleton = termin::TcSkeleton::create("culling-policy-skeleton", "culling-policy-skeleton");
        tc_skeleton_bone_desc bone_desc{};
        bone_desc.name = "root";
        bone_desc.parent_index = -1;
        bone_desc.inverse_bind_matrix = tc_mat44_identity();
        bone_desc.bind_rotation = tc_quat_identity();
        bone_desc.bind_scale = tc_vec3_one();
        REQUIRE(skeleton.replace_bones(&bone_desc, 1));

        termin::TcSceneRef scene = termin::TcSceneRef::create("skinned-bounds-policy");
        termin::Entity owner = scene.create_entity("mesh");
        termin::Entity bone = scene.create_entity("root");
        bone.transform().set_local_position({7, 0, 0});
        auto* controller = new termin::SkeletonController();
        controller->set_skeleton(skeleton);
        controller->set_bone_entities({bone});
        owner.add_component(controller);
        auto* renderer = new ExposedSkinnedRenderer();
        owner.add_component(renderer);
        renderer->set_skeleton_controller(controller);

        tc_render_item item{};
        item.kind = TC_RENDER_ITEM_KIND_MESH;
        item.flags = TC_RENDER_ITEM_FLAG_CONSERVATIVE_MESH_BOUNDS;
        renderer->update_bone_matrices();
        renderer->populate_mesh_render_item(item);
        CHECK((item.flags & TC_RENDER_ITEM_FLAG_CONSERVATIVE_MESH_BOUNDS) == 0u);
        CHECK((item.flags & TC_RENDER_ITEM_FLAG_UNDEFORMED_SKINNED_MESH_BOUNDS) != 0u);
        CHECK((item.flags & TC_RENDER_ITEM_FLAG_HAS_SKINNING_MATRICES) != 0u);
        CHECK((item.flags & TC_RENDER_ITEM_FLAG_STATIC_BATCH_ELIGIBLE) == 0u);
        REQUIRE_EQ(item.payload.mesh.skinning_matrix_count, 1u);
        REQUIRE(item.payload.mesh.skinning_matrices != nullptr);
        CHECK_EQ(item.payload.mesh.skinning_matrices[12], 7.0f);
        bone.transform().set_local_position({12, 0, 0});
        tc_render_item next_pose{};
        next_pose.kind = TC_RENDER_ITEM_KIND_MESH;
        renderer->update_bone_matrices();
        renderer->populate_mesh_render_item(next_pose);
        CHECK((next_pose.flags & TC_RENDER_ITEM_FLAG_UNDEFORMED_SKINNED_MESH_BOUNDS) != 0u);
        CHECK_EQ(next_pose.payload.mesh.skinning_matrices[12], 12.0f);

        ExposedSkinnedRenderer without_skeleton;
        tc_render_item undeformed{};
        undeformed.kind = TC_RENDER_ITEM_KIND_MESH;
        without_skeleton.populate_mesh_render_item(undeformed);
        CHECK((undeformed.flags & TC_RENDER_ITEM_FLAG_CONSERVATIVE_MESH_BOUNDS) != 0u);
        CHECK((undeformed.flags & TC_RENDER_ITEM_FLAG_UNDEFORMED_SKINNED_MESH_BOUNDS) == 0u);
        CHECK((undeformed.flags & TC_RENDER_ITEM_FLAG_HAS_SKINNING_MATRICES) == 0u);
        scene.destroy();
    }
    tc_skeleton_shutdown();
}

TEST_CASE("Line material enumeration preserves fallback owners and phase eligibility without model payload") {
    tc_material_init();
    tc_shader_init();
    {
        const auto used_owner = make_test_material("enumerated-line-used", {"opaque"});
        const auto used = used_owner.handle;
        CountingLineRenderer renderer;
        renderer.set_material(termin::TcMaterial(used));
        renderer.set_segment({0.0, 0.0, 0.0}, {1.0, 0.0, 0.0});
        renderer.cast_shadow = true;
        tc_render_item_collect_context context{};
        auto materials = enumerate_materials(renderer, context);
        REQUIRE_EQ(materials.size(), 2u);
        CHECK(tc_material_handle_eq(materials[0], used));
        CHECK_FALSE(tc_material_handle_eq(materials[1], used));
        CHECK_EQ(renderer.model_queries, 0u);
        check_materials_match_render_items(renderer, context);
        context.phase = TC_PHASE_SHADOW;
        check_materials_match_render_items(renderer, context);
        renderer.cast_shadow = false;
        CHECK(enumerate_materials(renderer, context).empty());
        check_materials_match_render_items(renderer, context);
        context.phase = TC_PHASE_ID;
        context.flags = TC_RENDER_ITEM_COLLECT_FLAG_ALLOW_MISSING_MATERIAL_PHASE;
        check_materials_match_render_items(renderer, context);
        renderer.clear_points();
        CHECK(enumerate_materials(renderer, context).empty());
        check_materials_match_render_items(renderer, context);
    }
    tc_material_shutdown();
    tc_shader_shutdown();
}

TEST_CASE("World text material enumeration follows text and phase eligibility without font or model payload") {
    tc_material_init();
    tc_shader_init();
    {
        CountingWorldText text;
        tc_render_item_collect_context context{};
        CHECK(enumerate_materials(text, context).empty());
        text.text = "hello";
        text.font_path = "/missing/font/that/must/not/be/loaded.ttf";
        auto materials = enumerate_materials(text, context);
        REQUIRE_EQ(materials.size(), 1u);
        CHECK_EQ(text.model_queries, 0u);
        check_materials_match_render_items(text, context);
        context.phase = TC_PHASE_ID;
        check_materials_match_render_items(text, context);
        context.phase = TC_PHASE_OPAQUE;
        CHECK(enumerate_materials(text, context).empty());
        text.phase_mark = "opaque";
        check_materials_match_render_items(text, context);
        text.text.clear();
        CHECK(enumerate_materials(text, context).empty());
    }
    tc_material_shutdown();
    tc_shader_shutdown();
}
