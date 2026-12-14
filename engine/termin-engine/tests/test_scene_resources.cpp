#include "guard_main.h"
#include <atomic>
#include <termin/engine/scene_resources.hpp>
#include <termin/entity/component_registry.hpp>
#include <termin/render/texture_upload_selection.hpp>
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
        REQUIRE(second.roots().entries().size() == 1);
        CHECK(tc_handle_eq(second.roots().entries().front().handle, key.handle));
        CHECK(roots.entries().empty());
        CHECK_FALSE(second.cancel());
        CHECK(tc_resource_set_add(roots.get(), key));
        auto ready = preload_resources(roots);
        CHECK(ready.status() == TC_LOAD_LOADED && queue.submissions == 1);
        CHECK(tc_resource_set_remove(roots.get(), key));
    }
    CHECK_FALSE(tc_material_is_valid(key.handle));
}

TEST_CASE("Texture selection holds the policy snapshot across scene destruction and material edits") {
    Fixture fixture;
    TextureUploadSelection selected;
    {
        auto descriptor = ComponentTypeDescriptorBuilder::native<Sample>("ResourceSample", "resource-tests", nullptr);
        auto& inspect = descriptor.inspect();
        REQUIRE(inspect.add(&Sample::surface, {"ResourceSample", "surface", "Surface", "tc_material"}));
        REQUIRE(inspect.add(&Sample::textures, {"ResourceSample", "textures", "Textures", "list[tc_texture]"}));
        REQUIRE(descriptor.commit());
        auto scene = TcSceneRef::create("selected");
        auto* sample = new Sample();
        scene.create_entity("sample").add_component(sample);
        const uint8_t bytes[] = {11, 22, 33, 44};
        auto make = [&](size_t i) {
            auto texture = TcTexture::adopt(tc_texture_create(nullptr));
            REQUIRE(texture.set_data({bytes + i, 1, 1, 1, 1}));
            return texture;
        };
        auto direct = make(0);
        auto second = make(1);
        auto added = make(2);
        auto excluded = make(3);
        auto gpu = TcTexture::adopt(tc_texture_create_transient());
        REQUIRE(tc_texture_configure_target(gpu.handle, 4, 4, TC_TEXTURE_RGBA8, TC_TEXTURE_ENCODING_LINEAR,
                                            TC_TEXTURE_USAGE_SAMPLED | TC_TEXTURE_USAGE_COLOR_ATTACHMENT));
        auto fallback = TcTexture::adopt(tc_texture_declare("symbolic-default", "cold"));
        sample->textures = {excluded, direct};
        sample->surface = TcMaterial::create("two phases", "two-phases");
        auto edit = sample->surface.edit();
        auto* first = edit.add_phase(tc_shader_handle_invalid(), "opaque", 0);
        REQUIRE(first);
        REQUIRE(tc_material_phase_set_texture(first, "base", direct.handle));
        REQUIRE(tc_material_phase_declare_texture_slot(first, "unset"));
        REQUIRE(tc_material_phase_declare_texture_slot(first, "history"));
        REQUIRE(tc_material_phase_set_texture(first, "history", fallback.handle));
        REQUIRE(tc_material_set_texture_source(edit.get(), "history", "target", "Previous", "color"));
        auto* shadow = edit.add_phase(tc_shader_handle_invalid(), "shadow", 1);
        REQUIRE(shadow);
        REQUIRE(tc_material_phase_set_texture(shadow, "also_base", direct.handle));
        REQUIRE(tc_material_phase_set_texture(shadow, "mask", second.handle));
        REQUIRE(tc_material_phase_set_texture(shadow, "attachment", gpu.handle));
        REQUIRE(edit.commit());

        auto roots = collect_scene_resources(scene.handle());
        REQUIRE(roots.remove(excluded));
        REQUIRE(roots.add(added));
        auto preload = preload_resources(roots);
        REQUIRE(preload.status() == TC_LOAD_LOADED);
        REQUIRE(roots.remove(added));
        selected = collect_texture_uploads(preload.roots().entries());
        REQUIRE(selected.size() == 3);
        auto original = direct.read();
        const auto key = tgfx::texture_image_key(*original.get());
        REQUIRE(selected.contains(key));
        CHECK(selected.at(key).get() == original.get());
        auto sampler = original->sampler;
        sampler.min_filter = TC_SAMPLER_FILTER_NEAREST;
        REQUIRE(direct.set_sampler(sampler));
        const auto again = collect_texture_uploads(preload.roots().entries());
        REQUIRE(again.size() == selected.size());
        REQUIRE(again.contains(key));
        CHECK(again.at(key)->revision != original->revision);
        CHECK(tc_texture_get_upload(again.at(key).get()) == tc_texture_get_upload(original.get()));

        auto changed = sample->surface.edit();
        REQUIRE(tc_material_phase_set_texture(changed.get_phase(1), "mask", added.handle));
        REQUIRE(changed.commit());
        REQUIRE(direct.set_data({bytes + 3, 1, 1, 1, 1}));
        scene.destroy();
        const auto updated = collect_texture_uploads(preload.roots().entries());
        REQUIRE(updated.size() == 2);
        CHECK_FALSE(updated.contains(key));
        CHECK_FALSE(tc_texture_is_loaded(fallback.handle));
    }
    // No remaining record owners or scene. Check the original immutable pixels.
    std::vector<uint8_t> pixels;
    for (const auto& [key, version] : selected) {
        CHECK(key == tgfx::texture_image_key(*version.get()));
        pixels.push_back(tc_texture_get_upload(version.get())->levels[0].data[0]);
    }
    std::sort(pixels.begin(), pixels.end());
    CHECK(pixels == std::vector<uint8_t>({11, 22, 33}));
}

TEST_CASE("Missing required textures and materials fail selection without running a provider") {
    Fixture fixture;
    tc_resource_load_provider provider{};
    provider.user = &fixture;
    provider.submit = [](tc_resource_load_job*, void* user) {
        ++static_cast<Fixture*>(user)->calls;
        return false;
    };
    provider.prepare = [](const tc_resource_load_context*, void* user) -> void* {
        ++static_cast<Fixture*>(user)->calls;
        return nullptr;
    };
    provider.commit = [](const tc_resource_load_context*, void*, void*) { return false; };
    provider.discard = [](void*, void*) {};
    REQUIRE(tc_texture_register_loader(provider));
    REQUIRE(tc_material_register_loader(provider));
    auto cold = TcTexture::adopt(tc_texture_declare("missing-mask", "missing"));
    auto material = TcMaterial::create("required", "required-material");
    auto edit = material.edit();
    auto* phase = edit.add_phase(tc_shader_handle_invalid(), "shadow", 0);
    REQUIRE(phase);
    REQUIRE(tc_material_phase_set_texture(phase, "mask_slot", cold.handle));
    REQUIRE(edit.commit());
    auto error = [](tc_graphics_resource root) -> std::string {
        try {
            (void)collect_texture_uploads({&root, 1});
        } catch (const std::runtime_error& failure) {
            return failure.what();
        }
        return {};
    };
    const auto detail = error(resource_ref(material));
    for (auto part : {"required-material", "shadow", "mask_slot", "missing-mask"})
        CHECK(detail.find(part) != std::string::npos);
    CHECK(error(resource_ref(cold)).find("missing-mask") != std::string::npos);
    auto absent = TcMaterial::adopt(tc_material_declare("missing-material", "absent"));
    CHECK(error(resource_ref(absent)).find("missing-material") != std::string::npos);
    CHECK(fixture.calls == 0);
}
