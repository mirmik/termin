#include "guard_main.h"
#include <atomic>
#include <termin/engine/scene_resources.hpp>
#include <termin/entity/component_registry.hpp>
#include <termin/tc_scene.hpp>
#include <termin_scene/internal/tc_scene_extension_registry.h>
#include <thread>

GUARD_TEST_MAIN();

namespace {
    using namespace termin;

    struct Sample : CxxComponent {
        Sample()
            : CxxComponent("ResourceSample") {}
        TcMesh mesh;
        TcMaterial surface;
        std::vector<TcTexture> textures;
        TcMaterial extra;
        int visits = 0;
    };

    bool extend(tc_component* component, tc_resource_set* set) {
        auto* sample = static_cast<Sample*>(CxxComponent::from_tc(component));
        ++sample->visits;
        return tc_component_collect_inspect_resources(component, set) &&
               tc_resource_set_add(set, resource_ref(sample->extra));
    }

    struct Fixture {
        int calls = 0;
        tc_component_resource_binding binding{extend};

        Fixture() {
            tc_scene_ext_registry_init();
            tc_scene_pool_init();
            tc_mesh_init();
            tc_material_init();
            tc_texture_init();
        }
        ~Fixture() {
            tc_scene_pool_shutdown();
            tc_scene_ext_registry_shutdown();
            tc_runtime_type_registry_unregister_owner("resource-tests");
            tc_material_shutdown();
            tc_texture_shutdown();
            tc_mesh_shutdown();
        }
    };
} // namespace

TEST_CASE("Inspect traversal retains cold records by registry and generation without starting a provider") {
    Fixture fixture;
    tc_resource_load_provider provider{};
    provider.user = &fixture;
    provider.prepare = [](const tc_resource_load_context*, void* user) -> void* {
        ++static_cast<Fixture*>(user)->calls;
        return nullptr;
    };
    provider.commit = [](const tc_resource_load_context*, void*, void*) {
        return false;
    };
    provider.discard = [](void*, void*) {
    };
    REQUIRE(tc_material_register_loader(provider) != 0);

    auto descriptor = ComponentTypeDescriptorBuilder::native<Sample>("ResourceSample", "resource-tests", nullptr);
    auto& inspect = descriptor.inspect();
    REQUIRE(inspect.add(&Sample::mesh, {"ResourceSample", "mesh", "Mesh", "tc_mesh"}));
    REQUIRE(inspect.add(&Sample::surface, {"ResourceSample", "surface", "Surface", "tc_material"}));
    REQUIRE(inspect.add(&Sample::textures, {"ResourceSample", "textures", "Textures", "list[tc_texture]"}));
    descriptor.runtime_binding(TC_COMPONENT_RESOURCE_BINDING, &fixture.binding);
    REQUIRE(descriptor.commit());

    auto scene = TcSceneRef::create("resources");
    auto* sample = new Sample();
    sample->mesh = TcMesh::adopt(tc_mesh_declare("shared-id", "mesh"));
    sample->surface = TcMaterial::adopt(tc_material_declare("shared-id", "surface"));
    sample->extra = TcMaterial::adopt(tc_material_declare("extra", "extra"));
    sample->textures.emplace_back();
    sample->textures.push_back(TcTexture::adopt(tc_texture_declare("texture", "texture")));
    sample->textures.push_back(sample->textures.back());
    const auto mesh = resource_ref(sample->mesh);
    const auto material = resource_ref(sample->surface);
    REQUIRE(tc_handle_eq(mesh.handle, material.handle));
    scene.create_entity("sample").add_component(sample);
    REQUIRE(tc_scene_get_mode(scene.handle()) == TC_SCENE_MODE_INACTIVE);

    {
        auto result = collect_scene_resources(scene.handle());
        REQUIRE(result.size() == 4);
        CHECK(sample->visits == 1);
        CHECK(result.contains(sample->mesh));
        CHECK(result.contains(sample->surface));
        CHECK(result.contains(sample->textures.back()));
        CHECK(result.contains(sample->extra));
        CHECK(result.remove(sample->surface));
        CHECK_FALSE(result.remove(sample->surface));
        CHECK(result.contains(sample->mesh));
        CHECK(result.add(sample->surface));
        CHECK(result.add(sample->surface));
        CHECK(result.size() == 4);
        CHECK(tc_scene_get_mode(scene.handle()) == TC_SCENE_MODE_INACTIVE);
        scene.destroy();
        CHECK(tc_material_is_valid(material.handle));
        CHECK_FALSE(tc_material_is_loaded(material.handle));
        CHECK(tc_resource_set_remove(result.get(), material));
        CHECK_FALSE(tc_material_is_valid(material.handle));
        auto next = TcMaterial::adopt(tc_material_declare("replacement", "replacement"));
        CHECK_FALSE(tc_resource_set_add(result.get(), material));
        CHECK(result.add(next));
        CHECK_FALSE(tc_resource_set_contains(result.get(), material));
        CHECK(tc_mesh_is_valid(mesh.handle));
    }
    CHECK_FALSE(tc_mesh_is_valid(mesh.handle));
    CHECK(fixture.calls == 0);
}

TEST_CASE("preload snapshots the input, wakes idle observers once and only cancels one consumer") {
    Fixture fixture;
    ResourceSet roots;
    auto empty = preload_resources(roots);
    CHECK(empty.status() == TC_LOAD_LOADED);
    CHECK_FALSE(empty.cancel());

    auto material = TcMaterial::adopt(tc_material_declare("preload-shared", "shared"));
    const auto key = resource_ref(material);
    REQUIRE(roots.add(material));
    {
        auto missing = preload_resources(roots);
        CHECK(missing.status() == TC_LOAD_NO_PROVIDER);
        CHECK(std::strstr(missing.error(), "preload-shared") != nullptr);
    }
    struct Queue {
        tc_resource_load_job* job = nullptr;
        int submissions = 0;
    } queue;
    tc_resource_load_provider provider{};
    provider.user = &queue;
    provider.submit = [](tc_resource_load_job* job, void* data) {
        auto& queue = *static_cast<Queue*>(data);
        if (++queue.submissions != 1)
            return false;
        queue.job = job;
        return true;
    };
    provider.prepare = [](const tc_resource_load_context* context, void*) -> void* {
        return tc_material_edit_empty(context->handle, context->expected_version);
    };
    provider.commit = [](const tc_resource_load_context*, void* edit, void*) {
        return tc_material_edit_commit(static_cast<tc_material*>(edit));
    };
    provider.discard = [](void* edit, void*) {
        tc_material_edit_discard(static_cast<tc_material*>(edit));
    };
    REQUIRE(tc_material_register_loader(provider));
    {
        auto first = preload_resources(roots);
        auto second = preload_resources(roots);
        { auto abandoned = preload_resources(roots); }
        REQUIRE(queue.job && queue.submissions == 1);
        REQUIRE(roots.remove(material));
        material = {};
        int cancelled = 0;
        first.on_complete([&](auto status) {
            if (status == TC_LOAD_CANCELLED && first.status() == status)
                ++cancelled;
        });
        CHECK(first.cancel());
        CHECK_FALSE(first.cancel());
        CHECK(first.wait() == TC_LOAD_CANCELLED);
        CHECK(second.status() == TC_LOAD_PENDING);
        std::atomic<int> signals{0};
        second.on_complete([&](auto status) {
            if (status == TC_LOAD_LOADED && second.status() == status)
                ++signals;
        });
        std::thread worker(tc_resource_load_run, queue.job);
        CHECK(second.wait() == TC_LOAD_LOADED);
        worker.join();
        CHECK(signals == 1 && cancelled == 1);
        CHECK(tc_material_is_loaded(key.handle));
        CHECK_FALSE(second.cancel());
        CHECK(tc_resource_set_add(roots.get(), key));
        auto ready = preload_resources(roots);
        CHECK(ready.status() == TC_LOAD_LOADED && queue.submissions == 1);
        CHECK(tc_resource_set_remove(roots.get(), key));
    }
    CHECK_FALSE(tc_material_is_valid(key.handle));
}
