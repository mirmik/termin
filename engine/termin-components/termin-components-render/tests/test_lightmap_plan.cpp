#include "guard_main.h"

#include <components/mesh_component.hpp>
#include <core/tc_scene_render_state.h>
#include <memory>
#include <termin/render/mesh_renderer.hpp>
#include <termin/render/skinned_mesh_renderer.hpp>
#include <termin/tc_scene.hpp>
#include <termin_scene/internal/tc_scene_extension_registry.h>
#include <tgfx/resources/tc_mesh_registry.h>
#include <thread>

GUARD_TEST_MAIN();

TEST_CASE("Lightmap preparation pins inputs and publishes only current receivers") {
    tc_scene_ext_registry_init();
    tc_scene_render_state_extension_init();
    tc_mesh_init();
    const auto baseline = tc_mesh_count();
    {
        auto scene = termin::TcSceneRef::create("prepared-lightmaps");
        const auto handle = scene.handle();
        auto source = termin::TcMesh::adopt(tc_mesh_declare("planned-receiver", "triangle"));
        auto attach = [&](const char* name, termin::MeshRenderer* renderer) {
            auto entity = scene.create_entity(name);
            auto* geometry = new termin::MeshComponent();
            geometry->set_mesh(source);
            entity.add_component(geometry);
            renderer->bake_static = true;
            entity.add_component(renderer);
            return tc_entity_uuid(entity.handle());
        };
        auto* right = new termin::MeshRenderer();
        const float uv[] = {0, 0, 1, 0, 0, 1};
        const tc_lightmap_binding bindings[] = {
            {attach("left", new termin::MeshRenderer()), uv, 3},
            {attach("right", right), uv, 3},
            {attach("skinned", new termin::SkinnedMeshRenderer()), uv, 3},
        };
        const uint8_t sky = 255;
        const float sh[12] = {};
        const float atlas[] = {1, 1, 1, 1};
        const tc_sky_visibility field{&sky, 1, 1, 1, {0, 0, 0}, 1, 0, nullptr, sh, atlas, 1, 1};
        REQUIRE(tc_scene_set_sky_visibility_with_lightmaps(handle, &field, bindings, 3));
        auto plan = [&] {
            return std::unique_ptr<tc_lightmap_plan, decltype(&tc_lightmap_plan_free)>(
                tc_scene_plan_lightmaps(handle, nullptr, nullptr), tc_lightmap_plan_free);
        };
        auto cached_count = [&] {
            size_t count = 0;
            tc_scene_visit_lightmap_meshes(handle, [](tc_mesh_handle source, tc_mesh_handle derived, void* user) {
                CHECK(tc_mesh_is_loaded(source));
                CHECK(tc_mesh_is_loaded(derived));
                ++*static_cast<size_t*>(user);
            }, &count);
            return count;
        };
        CHECK_FALSE(plan());
        CHECK_EQ(cached_count(), 0u);
        CHECK_FALSE(tc_mesh_is_loaded(source.handle));
        const auto layout = tc_vertex_layout_pos();
        const float vertices[][3] = {{0, 0, 0}, {1, 0, 0}, {0, 1, 0}};
        const uint32_t indices[] = {0, 1, 2};
        auto publish = [&] { return tc_mesh_set_data(source.handle, vertices, 3, &layout, indices, 3, "triangle"); };
        REQUIRE(publish());
        CHECK_FALSE(tc_scene_plan_lightmaps(handle, [](tc_mesh_handle, void*) { return false; }, nullptr));
        {
            auto cancelled = plan();
            REQUIRE(cancelled);
            int calls = 0;
            auto stop = [](void* user) { return ++*static_cast<int*>(user) > 1; };
            CHECK_FALSE(tc_lightmap_plan_build(cancelled.get(), stop, &calls));
            CHECK_EQ(tc_mesh_count(), baseline + 2);
            CHECK_EQ(tc_lightmap_plan_publish(cancelled.get()), 0u);
            CHECK_EQ(cached_count(), 0u);
        }
        CHECK_EQ(tc_mesh_count(), baseline + 1);
        {
            auto stale = plan();
            REQUIRE(publish());
            REQUIRE(tc_lightmap_plan_build(stale.get(), nullptr, nullptr));
            CHECK_EQ(tc_lightmap_plan_publish(stale.get()), 0u);
        }
        {
            auto stale = plan();
            REQUIRE(tc_scene_set_sky_visibility_with_lightmaps(handle, &field, bindings, 3));
            REQUIRE(tc_lightmap_plan_build(stale.get(), nullptr, nullptr));
            CHECK_EQ(tc_lightmap_plan_publish(stale.get()), 0u);
        }
        {
            auto prepared = plan();
            bool built = false;
            std::thread worker([&] { built = tc_lightmap_plan_build(prepared.get(), nullptr, nullptr); });
            right->bake_static = false;
            worker.join();
            REQUIRE(built);
            CHECK_EQ(tc_mesh_count(), baseline + 3);
            CHECK_EQ(cached_count(), 0u);
            CHECK_EQ(tc_lightmap_plan_publish(prepared.get()), 1u);
            CHECK_EQ(cached_count(), 1u);
            CHECK_FALSE(plan());
        }
        CHECK_EQ(tc_mesh_count(), baseline + 2);
        REQUIRE(publish());
        CHECK_EQ(cached_count(), 0u);
        right->bake_static = true;
        auto last = plan();
        scene.destroy();
        REQUIRE(tc_lightmap_plan_build(last.get(), nullptr, nullptr));
        CHECK_EQ(tc_lightmap_plan_publish(last.get()), 0u);
    }
    CHECK_EQ(tc_mesh_count(), baseline);
    tc_mesh_shutdown();
}
