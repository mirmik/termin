#include "guard_main.h"
#include <termin/engine/scene_resources.hpp>
#include <termin/entity/component_registry.hpp>
#include <termin/tc_scene.hpp>
#include <termin_scene/internal/tc_scene_extension_registry.h>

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
