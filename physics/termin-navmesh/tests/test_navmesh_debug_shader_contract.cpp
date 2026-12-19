#include "guard_main.h"

GUARD_TEST_MAIN();

#include <core/tc_scene_render_mount.h>
#include <render/tc_render_category_flags.h>
#include <tcbase/tc_resource.h>
#include <termin/entity/unknown_component.hpp>
#include <termin/navmesh/components_bootstrap.hpp>
#include <termin/navmesh/detour_navmesh_asset_utils.hpp>
#include <termin/navmesh/detour_navmesh_build.hpp>
#include <termin/navmesh/navmesh_keeper_component.hpp>
#include <termin/navmesh/off_mesh_link_component.hpp>
#include <termin/navmesh/recast_navmesh_builder_component.hpp>
#include <termin/render/material_pipeline.hpp>
#include <termin/render/render_item_submission.hpp>
#include <termin/tc_scene.hpp>
#include <termin/render/render_task.hpp>
#include <termin/render/vertex_transform_contracts.hpp>
#include <termin_scene/internal/tc_scene_extension_registry.h>
#include <tgfx/resources/tc_material_registry.h>
#include <tgfx/resources/tc_mesh_registry.h>
#include <tgfx/resources/tc_shader_registry.h>

#include <cstring>
#include <vector>

namespace {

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
    termin::RenderItemCollection check_materials_match_render_items(
        Producer& producer, const tc_render_item_collect_context& context) {
        const auto materials = enumerate_materials(producer, context);
        termin::RenderItemCollection collection;
        REQUIRE(termin::collect_drawable_render_items(producer.tc_component_ptr(), context, collection));
        REQUIRE_EQ(materials.size(), collection.items.size());
        for (size_t i = 0; i < materials.size(); ++i) {
            CHECK(tc_material_handle_eq(materials[i], collection.items[i].material));
        }
        return collection;
    }

    termin::RenderItemCollection check_link_picking(termin::OffMeshLinkComponent& link,
                                                     const tc_render_item_collect_context& context) {
        CHECK(enumerate_materials(link, context).empty());
        termin::RenderItemCollection collection;
        REQUIRE(termin::collect_drawable_render_items(link.tc_component_ptr(), context, collection));
        REQUIRE_EQ(collection.items.size(), 1u);
        const auto& item = collection.items.front();
        CHECK_FALSE(item.flags & TC_RENDER_ITEM_FLAG_HAS_MATERIAL_PHASE);
        CHECK(tc_material_handle_is_invalid(item.material));
        CHECK(item.material_phase == nullptr);
        return collection;
    }

    void check_keeper_cache(termin::NavMeshKeeperComponent& keeper,
                            termin::RecastNavMeshBuilderComponent& builder,
                            tc_navmesh_handle handle,
                            const tc_navmesh_tile& stored) {
        using namespace termin;
        tc_render_item_collect_context context{};
        context.phase = TC_PHASE_EDITOR_DEBUG;
        context.render_category_mask = TC_RENDER_CATEGORY_DEBUG_GEOMETRY;
        auto prepare_keeper = [&] {
            keeper.prepare_render(RenderPrepareContext(keeper.entity().scene().handle()));
            return check_materials_match_render_items(keeper, context);
        };
        auto extent_x = [](const RenderItemCollection& collection) {
            REQUIRE_EQ(collection.items.size(), 1u);
            const auto* mesh = collection.items.front().payload.mesh.geometry;
            REQUIRE(mesh != nullptr);
            tc_aabb bounds{};
            REQUIRE(tc_mesh_get_submesh_bounds(mesh, 0, &bounds));
            return bounds.max_point.x - bounds.min_point.x;
        };
        const auto original = prepare_keeper();
        const double original_width = extent_x(original);
        REQUIRE(original_width > 0);
        REQUIRE(tc_navmesh_set_metadata(tc_navmesh_get(handle), "Renamed", nullptr, nullptr));
        const auto renamed = prepare_keeper();
        REQUIRE_EQ(renamed.items.size(), 1u);
        CHECK(renamed.items.front().payload.mesh.geometry == original.items.front().payload.mesh.geometry);

        tc_navmesh_clear_tiles(tc_navmesh_get(handle));
        CHECK(enumerate_materials(keeper, context).empty());
        CHECK(prepare_keeper().items.empty());
        constexpr float wider_floor[] = {0, 0, 0, 0, 0, 8, 16, 0, 8, 16, 0, 0};
        constexpr int triangles[] = {0, 1, 2, 0, 2, 3};
        const auto wider_build = builder.build(wider_floor, 4, triangles, 2);
        REQUIRE(wider_build.success);
        auto wider_tile = builder.build_detour_tile_data(wider_build);
        REQUIRE(wider_tile.success);
        const tc_navmesh_tile wider{0, 0, 0, wider_tile.data.data(), wider_tile.data.size()};
        REQUIRE(tc_navmesh_set_tiles(tc_navmesh_get(handle), &wider, 1));
        CHECK(extent_x(prepare_keeper()) > original_width);

        REQUIRE(tc_navmesh_destroy(handle));
        CHECK(prepare_keeper().items.empty());
        const auto late = tc_navmesh_create(keeper.navmesh_uuid.c_str());
        REQUIRE(tc_navmesh_set_tiles(tc_navmesh_get(late), &stored, 1));
        CHECK_EQ(extent_x(prepare_keeper()), original_width);

        // Identical UUID and tile revision, but a different handle generation.
        const auto previous_version = tc_navmesh_get(late)->tile_version;
        REQUIRE(tc_navmesh_destroy(late));
        const auto replacement = tc_navmesh_create(keeper.navmesh_uuid.c_str());
        REQUIRE_FALSE(tc_navmesh_handle_eq(late, replacement));
        REQUIRE(tc_navmesh_set_tiles(tc_navmesh_get(replacement), &wider, 1));
        REQUIRE_EQ(tc_navmesh_get(replacement)->tile_version, previous_version);
        CHECK(extent_x(prepare_keeper()) > original_width);

        // Standalone collection may load a declared asset. Material discovery
        // must never load it or expose a stale dependency.
        REQUIRE(tc_navmesh_destroy(replacement));
        const auto deferred = tc_navmesh_declare(keeper.navmesh_uuid.c_str(), "Deferred");
        struct LoadProbe {
            const tc_navmesh_tile& tile;
            int attempts = 0;
            bool available = true;
            ~LoadProbe() { tc_resource_clear_loader(); }
        } probe{stored};
        tc_resource_set_loader([](const char* uuid, void* data) {
            auto& loader = *static_cast<LoadProbe*>(data);
            ++loader.attempts;
            return loader.available && tc_navmesh_set_tiles(tc_navmesh_get(tc_navmesh_find(uuid)), &loader.tile, 1);
        }, &probe);
        CHECK(enumerate_materials(keeper, context).empty());
        CHECK_EQ(probe.attempts, 0);
        RenderItemCollection standalone;
        REQUIRE(collect_drawable_render_items(keeper.tc_component_ptr(), context, standalone));
        REQUIRE(tc_navmesh_is_loaded(deferred));
        CHECK_EQ(extent_x(standalone), original_width);
        CHECK_EQ(probe.attempts, 1);
        CHECK_EQ(extent_x(prepare_keeper()), original_width);

        // A failed load is cached until the resource changes. Publishing a tile
        // on the same handle must recover without another call to the loader.
        REQUIRE(tc_navmesh_destroy(deferred));
        const auto pending = tc_navmesh_declare(keeper.navmesh_uuid.c_str(), "Pending");
        probe.available = false;
        CHECK(prepare_keeper().items.empty());
        CHECK(prepare_keeper().items.empty());
        CHECK_EQ(probe.attempts, 2);
        REQUIRE(tc_navmesh_set_tiles(tc_navmesh_get(pending), &wider, 1));
        CHECK(extent_x(prepare_keeper()) > original_width);
        CHECK_EQ(probe.attempts, 2);
    }

    struct CountingOffMeshLink : termin::OffMeshLinkComponent {
        mutable size_t model_queries = 0;
        termin::Mat44f get_model_matrix(const termin::Entity&) const override {
            ++model_queries;
            return termin::Mat44f::identity();
        }
    };

    bool contract_has_required_input(const tc_shader_contract_view& contract, const char* semantic) {
        for (uint32_t i = 0; i < contract.vertex_input_count; ++i) {
            if (contract.vertex_inputs[i].required && std::strcmp(contract.vertex_inputs[i].semantic, semantic) == 0) {
                return true;
            }
        }
        return false;
    }

} // namespace

TEST_CASE("navmesh debug shader publishes its authored vertex interface") {
    tc_shader_init();
    tc_material_init();
    tc_mesh_init();

    termin::TcMaterial material;
    material = termin::get_or_create_navmesh_debug_material(material);
    REQUIRE(material.is_valid());
    const auto held = material.read_loaded();
    const tc_material_phase* phase = held.find_phase(termin::NAVMESH_DEBUG_PHASE);
    REQUIRE(phase != nullptr);

    const auto shader = termin::TcShaderRead::read(phase->shader);
    REQUIRE(shader.get() != nullptr);
    tc_shader_contract_view shader_contract_view{};
    REQUIRE(tc_shader_get_contract_view(shader.get(), &shader_contract_view));
    CHECK(contract_has_required_input(shader_contract_view, "position"));
    CHECK(contract_has_required_input(shader_contract_view, "color"));
    CHECK_FALSE(contract_has_required_input(shader_contract_view, "normal"));
    CHECK_FALSE(contract_has_required_input(shader_contract_view, "uv"));
    CHECK_FALSE(contract_has_required_input(shader_contract_view, "tangent"));

    tc_vertex_layout layout{};
    tc_vertex_layout_init(&layout);
    tc_vertex_layout_add(&layout, "position", 3, TC_ATTRIB_FLOAT32, 0);
    tc_vertex_layout_add(&layout, "color", 4, TC_ATTRIB_FLOAT32, 1);
    const tc_mesh_handle mesh_handle = tc_mesh_create("navmesh-debug-shader-contract-test-mesh");
    REQUIRE(!tc_mesh_handle_is_invalid(mesh_handle));
    const float vertices[3][7]{};
    const uint32_t indices[] = {0, 1, 2};
    REQUIRE(tc_mesh_set_data(mesh_handle, vertices, 3, &layout, indices, 3, nullptr));

    tc_render_item item{};
    item.kind = TC_RENDER_ITEM_KIND_MESH;
    item.flags = TC_RENDER_ITEM_FLAG_HAS_MODEL_MATRIX | TC_RENDER_ITEM_FLAG_HAS_MATERIAL_PHASE;
    item.material = material.handle;
    item.material_phase = phase;
    item.material_shader = shader.get();
    item.material_phase_index = 0;
    item.payload.mesh.mesh_handle = mesh_handle;

    termin::MaterialPipelinePassContract color_contract{};
    color_contract.debug_name = "color";
    color_contract.allows_authored_vertex_stage = true;
    color_contract.required_material_fragment_input = termin::material_pipeline_standard_material_fragment_interface();
    color_contract.vertex_output_adapter = termin::material_pipeline_standard_material_vertex_output_adapter();
    color_contract.static_vertex_transform = termin::material_pipeline_make_static_mesh_vertex_transform_provider(
        "static", termin::MeshVertexTransformProfile::Material, "draw_data.u_model");

    termin::RenderItemTaskPlanningContract planning_contract{};
    planning_contract.phase = TC_PHASE_EDITOR_DEBUG;
    planning_contract.material_phase_policy = termin::RenderItemMaterialPhasePolicy::Required;
    planning_contract.provided_input_mask =
        termin::render_item_task_input_bit(termin::RenderItemTaskInput::DrawContext);
    planning_contract.required_input_mask =
        termin::render_item_task_input_bit(termin::RenderItemTaskInput::DrawContext);
    planning_contract.accepted_vertex_transform_kind_mask =
        termin::render_item_vertex_transform_kind_bit(termin::VertexTransformKind::StaticMesh);
    planning_contract.shader_contract = &color_contract;
    planning_contract.debug_pass_name = "EditorDebug";

    termin::RenderItemTaskPlanningRequest request{};
    request.item = &item;
    request.material_phase = phase;
    request.candidate_shader = phase->shader;
    request.candidate_shader_version = item.material_shader;
    request.contract = &planning_contract;

    termin::RenderTaskList tasks;
    const termin::RenderItemTaskPlanningResult result = termin::plan_render_item_task(request, tasks);
    REQUIRE(result.accepted());
    REQUIRE_EQ(tasks.size(), 1u);
    CHECK(tc_shader_handle_eq(tasks.at(result.task_index).final_shader, phase->shader));
    const auto planned = tasks.at(result.task_index).final_shader_read();
    CHECK(planned.get() == shader.get());

    REQUIRE(tc_mesh_release(mesh_handle));
    tc_mesh_shutdown();
    tc_material_shutdown();
    tc_shader_shutdown();
}

TEST_CASE("OffMeshLink without a debug pass prepares no material and keeps picking geometry fresh") {
    tc_shader_init();
    tc_material_init();
    tc_mesh_init();
    {
        CountingOffMeshLink link;
        tc_render_item_collect_context context{};
        const auto shaders = tc_shader_count();
        const auto materials = tc_material_count();
        const auto meshes = tc_mesh_count();
        context.phase = TC_PHASE_OPAQUE;
        for (int frame = 0; frame < 3; ++frame) {
            link.prepare_render(termin::RenderPrepareContext(TC_SCENE_HANDLE_INVALID));
            CHECK(check_materials_match_render_items(link, context).items.empty());
        }
        CHECK_EQ(tc_mesh_count(), meshes);
        context.phase = TC_PHASE_NONE;
        context.flags = TC_RENDER_ITEM_COLLECT_FLAG_ALLOW_MISSING_MATERIAL_PHASE;
        CHECK(enumerate_materials(link, context).empty());
        CHECK_EQ(link.model_queries, 0u);
        auto items = check_link_picking(link, context);
        const auto& payload = items.items[0].payload.mesh;
        const tc_mesh* mesh = payload.geometry;
        REQUIRE(mesh != nullptr);
        const tc_submesh* submesh = tc_mesh_get_submesh(mesh, 0);
        REQUIRE(submesh != nullptr);
        CHECK_EQ(submesh->draw_mode, TC_DRAW_LINES);
        const uint32_t version = mesh->header.version;
        link.end_local = {2.0, 3.0, 4.0};
        CHECK(enumerate_materials(link, context).empty());
        CHECK_EQ(mesh->header.version, version);
        CHECK_EQ(link.model_queries, 1u);
        link.prepare_render(termin::RenderPrepareContext(TC_SCENE_HANDLE_INVALID));
        const auto refreshed = termin::TcMeshRead::read(payload.mesh_handle);
        REQUIRE(refreshed.get() != nullptr);
        CHECK(refreshed->header.version > version);
        CHECK_EQ(mesh->header.version, version);
        CHECK_EQ(mesh->draw_mode, TC_DRAW_LINES);
        CHECK_EQ(refreshed->draw_mode, TC_DRAW_LINES);
        CHECK(refreshed.get() != mesh);
        const uint32_t refreshed_version = refreshed->header.version;
        link.prepare_render(termin::RenderPrepareContext(TC_SCENE_HANDLE_INVALID));
        CHECK_EQ(tc_mesh_version(payload.mesh_handle), refreshed_version);
        link.enabled = false;
        context.phase = TC_PHASE_ID;
        check_link_picking(link, context);
        CHECK_EQ(tc_material_count(), materials);
        CHECK_EQ(tc_shader_count(), shaders);
        context.phase = TC_PHASE_OPAQUE;
        CHECK(enumerate_materials(link, context).empty());
        check_materials_match_render_items(link, context);
        context.phase = TC_PHASE_EDITOR_DEBUG_TRANSPARENT;
        context.render_category_mask = 0;
        CHECK(enumerate_materials(link, context).empty());
        check_materials_match_render_items(link, context);
    }
    tc_mesh_shutdown();
    tc_material_shutdown();
    tc_shader_shutdown();
}

TEST_CASE("Empty native navmesh producers enumerate no dependencies") {
    tc_shader_init();
    tc_material_init();
    tc_mesh_init();
    {
        termin::NavMeshKeeperComponent keeper;
        termin::RecastNavMeshBuilderComponent builder;
        tc_render_item_collect_context context{};
        context.phase = TC_PHASE_EDITOR_DEBUG;
        context.render_category_mask = TC_RENDER_CATEGORY_DEBUG_GEOMETRY;
        keeper.prepare_render(termin::RenderPrepareContext(TC_SCENE_HANDLE_INVALID));
        CHECK(enumerate_materials(keeper, context).empty());
        check_materials_match_render_items(keeper, context);
        builder.show_input_mesh = true;
        CHECK(enumerate_materials(builder, context).empty());
        check_materials_match_render_items(builder, context);
    }
    tc_mesh_shutdown();
    tc_material_shutdown();
    tc_shader_shutdown();
}

TEST_CASE("NavMesh registry setting controls native overlays while preserving link picking") {
    using namespace termin;

    tc_shader_init();
    tc_material_init();
    tc_mesh_init();
    tc_navmesh_init();
    tc_scene_ext_registry_init();
    tc_scene_render_mount_extension_init();
    register_builtin_scene_component_types();
    register_builtin_navmesh_component_types();

    TcSceneRef scene = TcSceneRef::create("Navigation debug");
    REQUIRE(tc_scene_render_mount_ensure(scene.handle()));
    const auto type = tc_debug_geometry_type_find("navigation.navmesh");
    REQUIRE(type != TC_DEBUG_GEOMETRY_TYPE_INVALID);
    CHECK_FALSE(tc_scene_debug_geometry_enabled(scene.handle(), type));

    Entity entity = scene.create_entity("Navigation");
    auto* builder = new RecastNavMeshBuilderComponent();
    entity.add_component(builder);
    builder->show_input_mesh = true;
    builder->capture_contours = true;
    builder->show_contours = true;
    constexpr float floor[] = {0, 0, 0, 0, 0, 8, 8, 0, 8, 8, 0, 0};
    constexpr int triangles[] = {0, 1, 2, 0, 2, 3};
    const auto build = builder->build(floor, 4, triangles, 2);
    REQUIRE(build.success);
    auto tile = builder->build_detour_tile_data(build);
    REQUIRE(tile.success);
    const auto handle = tc_navmesh_create("navigation-debug-test");
    const tc_navmesh_tile stored{0, 0, 0, tile.data.data(), tile.data.size()};
    REQUIRE(tc_navmesh_set_tiles(tc_navmesh_get(handle), &stored, 1));

    auto* keeper = entity.get_component<NavMeshKeeperComponent>();
    REQUIRE(keeper != nullptr);
    keeper->navmesh_uuid = "navigation-debug-test";
    auto* link = new OffMeshLinkComponent();
    entity.add_component(link);
    link->prepare_render(RenderPrepareContext(scene.handle()));
    CHECK_EQ(link->get_phase_mask(), TC_PHASE_EDITOR_DEBUG_TRANSPARENT | TC_PHASE_ID);

    tc_render_item_collect_context context{};
    context.phase = TC_PHASE_EDITOR_DEBUG;
    context.render_category_mask = TC_RENDER_CATEGORY_DEBUG_GEOMETRY;
    auto check_visible = [&](bool visible) {
        const size_t count = visible ? 1u : 0u;
        keeper->prepare_render(RenderPrepareContext(scene.handle()));
        link->prepare_render(RenderPrepareContext(scene.handle()));
        context.phase = TC_PHASE_EDITOR_DEBUG;
        const auto generated = check_materials_match_render_items(*builder, context);
        REQUIRE_EQ(generated.items.size(), count * 2u);
        if (visible) {
            const tc_mesh* contour_mesh = generated.items[1].payload.mesh.geometry;
            REQUIRE(contour_mesh != nullptr);
            const tc_submesh* contour = tc_mesh_get_submesh(contour_mesh, 0);
            REQUIRE(contour != nullptr);
            CHECK_EQ(contour->draw_mode, TC_DRAW_LINES);
        }
        CHECK_EQ(check_materials_match_render_items(*keeper, context).items.size(), count);
        CHECK(check_materials_match_render_items(*link, context).items.empty());
        context.phase = TC_PHASE_EDITOR_DEBUG_TRANSPARENT;
        const auto arrow = check_materials_match_render_items(*link, context);
        REQUIRE_EQ(arrow.items.size(), count);
        if (visible) {
            REQUIRE(arrow.items[0].material_phase != nullptr);
            CHECK(arrow.items[0].material_phase->phase == TC_PHASE_EDITOR_DEBUG_TRANSPARENT);
        }
    };
    check_visible(false);
    REQUIRE(tc_scene_debug_geometry_set_enabled(scene.handle(), type, true));
    check_visible(true);

    check_keeper_cache(*keeper, *builder, handle, stored);

    link->enabled = false;
    CHECK(check_materials_match_render_items(*link, context).items.empty());
    link->enabled = true;
    context.phase = TC_PHASE_NONE;
    context.flags = TC_RENDER_ITEM_COLLECT_FLAG_ALLOW_MISSING_MATERIAL_PHASE;
    {
        const auto visible_snapshot = check_materials_match_render_items(*link, context);
        REQUIRE_EQ(visible_snapshot.items.size(), 1u);
        REQUIRE(visible_snapshot.items[0].material_phase != nullptr);
        CHECK(visible_snapshot.items[0].material_phase->phase == TC_PHASE_EDITOR_DEBUG_TRANSPARENT);
    }

    context.render_category_mask = 0;
    check_visible(false);
    context.render_category_mask = TC_RENDER_CATEGORY_DEBUG_GEOMETRY;
    REQUIRE(tc_scene_debug_geometry_set_enabled(scene.handle(), type, false));
    check_visible(false);

    context.flags = TC_RENDER_ITEM_COLLECT_FLAG_ALLOW_MISSING_MATERIAL_PHASE;
    for (const auto phase : {TC_PHASE_ID, TC_PHASE_NONE}) {
        context.phase = phase;
        check_link_picking(*link, context);
    }

    scene.destroy();
    tc_navmesh_shutdown();
    tc_mesh_shutdown();
    tc_material_shutdown();
    tc_shader_shutdown();
}
