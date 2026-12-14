#include "guard_main.h"

GUARD_TEST_MAIN();

#include <termin/entity/entity.hpp>
#include <termin/scene/internal/scene_candidate.hpp>
#include <termin/scene/scene_manager.hpp>
#include <termin/tc_scene.hpp>

#include <array>
#include <barrier>
#include <optional>
#include <thread>
#include <type_traits>
#include <vector>

namespace {
    std::vector<std::string> empty_classification_names() {
        return std::vector<std::string>(termin::EntityClassificationRegistry::name_count);
    }
}

TEST_CASE("SceneManager aggregates non-consuming work and scopes explicit update requests") {
    termin::SceneManager manager;
    const auto scene = manager.create_scene(termin::SceneKey("work", termin::SceneRole::Authoring));
    tc_scene_set_mode(scene, TC_SCENE_MODE_STOP);
    CHECK(manager.tick(0.0));
    CHECK_FALSE(manager.render_all_requested_this_tick());
    CHECK_FALSE(manager.work_state().render_requested);
    int wakes = 0;
    manager.set_work_callback([&]() { ++wakes; });
    CHECK_FALSE(manager.work_state().continuous_update);
    {
        termin::SceneUpdateRequest request(scene);
        CHECK(manager.work_state().continuous_update);
        termin::SceneUpdateRequest transferred(std::move(request));
        CHECK(manager.work_state().continuous_update);
    }
    CHECK_FALSE(manager.work_state().continuous_update);
    const uint64_t revision = tc_scene_render_revision(scene);
    tc_scene_request_frame(scene);
    CHECK(manager.tick(0.0));
    CHECK_FALSE(manager.render_all_requested_this_tick());
    CHECK_EQ(tc_scene_render_revision(scene), revision);
    tc_scene_request_render(scene);
    CHECK(manager.tick(0.0));
    CHECK_FALSE(manager.render_all_requested_this_tick());
    CHECK_EQ(tc_scene_render_revision(scene), revision + 1);
    manager.request_render();
    CHECK(manager.work_state().render_requested);
    CHECK(manager.work_state().render_requested);
    CHECK(manager.consume_render_request());
    CHECK_FALSE(manager.work_state().render_requested);
    CHECK(wakes >= 3);
    termin::SceneUpdateRequest request(scene);
    manager.close_all_scenes();
    request.reset(); // owner may outlive the scene
}

TEST_CASE("SceneManager owns an atomic normalized entity classification registry") {
    termin::SceneManager manager;
    auto layers = empty_classification_names();
    auto flags = empty_classification_names();
    layers[1] = "  Gameplay  ";
    flags[3] = " Selectable\t";

    std::string error;
    REQUIRE(manager.configure_entity_classification(layers, flags, &error));
    CHECK(error.empty());
    CHECK_EQ(manager.entity_classification().layer_names()[1], std::string("Gameplay"));
    CHECK_EQ(manager.entity_classification().flag_names()[3], std::string("Selectable"));
    REQUIRE(manager.entity_classification().layer_index(" Gameplay ").has_value());
    CHECK_EQ(*manager.entity_classification().layer_index(" Gameplay "), 1u);
    REQUIRE(manager.entity_classification().flag_index("Selectable").has_value());
    CHECK_EQ(*manager.entity_classification().flag_index("Selectable"), 3u);
    CHECK_FALSE(manager.entity_classification().layer_index(" ").has_value());

    auto duplicate_layers = layers;
    duplicate_layers[5] = "Gameplay";
    CHECK_FALSE(manager.configure_entity_classification(duplicate_layers, flags, &error));
    CHECK_FALSE(error.empty());
    CHECK_EQ(manager.entity_classification().layer_names()[1], std::string("Gameplay"));
    CHECK(manager.entity_classification().layer_names()[5].empty());

    auto short_flags = flags;
    short_flags.pop_back();
    CHECK_FALSE(manager.configure_entity_classification(layers, short_flags, &error));
    CHECK_EQ(manager.entity_classification().flag_names()[3], std::string("Selectable"));
}

TEST_CASE("SceneManager keys scene instances by identity and role") {
    termin::SceneManager manager;
    const termin::SceneKey authoring("Scenes/Main.scene", termin::SceneRole::Authoring);
    const termin::SceneKey runtime("Scenes/Main.scene", termin::SceneRole::Runtime);

    const tc_scene_handle authoring_scene = manager.create_scene(authoring);
    const tc_scene_handle runtime_scene = manager.create_scene(runtime);
    REQUIRE(tc_scene_handle_valid(authoring_scene));
    REQUIRE(tc_scene_handle_valid(runtime_scene));
    CHECK_FALSE(tc_scene_handle_eq(authoring_scene, runtime_scene));

    CHECK(manager.has_scene(authoring));
    CHECK(manager.has_scene(runtime));
    CHECK(tc_scene_handle_eq(manager.get_scene(authoring), authoring_scene));
    CHECK(tc_scene_handle_eq(manager.get_scene(runtime), runtime_scene));
    REQUIRE(manager.key_of(runtime_scene).has_value());
    CHECK_EQ(manager.key_of(runtime_scene)->identity, std::string("Scenes/Main.scene"));
    CHECK(manager.key_of(runtime_scene)->role == termin::SceneRole::Runtime);

    CHECK(manager.set_scene_path(authoring, "/source/Main.scene"));
    CHECK(manager.set_scene_path(runtime_scene, "/package/Main.scene"));
    CHECK_EQ(manager.get_scene_path(authoring_scene), std::string("/source/Main.scene"));
    CHECK_EQ(manager.get_scene_path(runtime), std::string("/package/Main.scene"));

    const auto entries = manager.scene_entries();
    CHECK_EQ(entries.size(), 2u);
    manager.close_scenes(termin::SceneRole::Runtime);
    CHECK(manager.has_scene(authoring));
    CHECK_FALSE(manager.has_scene(runtime));
}

TEST_CASE("SceneManager rejects duplicate keys and handles without replacing entries") {
    termin::SceneManager manager;
    const termin::SceneKey authoring("Scenes/Main.scene", termin::SceneRole::Authoring);
    const termin::SceneKey runtime("Scenes/Main.scene", termin::SceneRole::Runtime);
    const tc_scene_handle first = tc_scene_new();
    const tc_scene_handle second = tc_scene_new();
    REQUIRE(tc_scene_handle_valid(first));
    REQUIRE(tc_scene_handle_valid(second));

    REQUIRE(manager.register_scene(authoring, first));
    CHECK_FALSE(manager.register_scene(authoring, second));
    CHECK_FALSE(manager.register_scene(runtime, first));
    CHECK(tc_scene_handle_eq(manager.get_scene(authoring), first));
    CHECK_FALSE(manager.has_scene(runtime));
    CHECK_EQ(manager.scene_entries().size(), 1u);

    tc_scene_free(second);
    CHECK(manager.unregister_scene(authoring));
    CHECK_FALSE(manager.unregister_scene(authoring));
    tc_scene_free(first);
}

TEST_CASE("SceneManager publishes a loaded candidate once without rebuilding the scene") {
    using namespace termin;
    const SceneKey key("Scenes/Room.scene", SceneRole::Runtime);
    SceneCandidate candidate("Room");
    const auto handle = candidate.handle();
    TcSceneRef scene(handle);
    REQUIRE(scene.is_alive());
    const auto pool = scene.entity_pool_handle();
    int wakes = 0;
    SceneManager manager;
    manager.set_work_callback([&]() {
        if (++wakes == 1) {
            CHECK_FALSE(tc_scene_handle_valid(candidate.handle()));
            CHECK(tc_scene_pool_is_published(handle));
            CHECK(tc_scene_handle_eq(manager.get_scene(key), handle));
            CHECK(manager.work_state().render_requested);
        }
    });

    scene.set_uuid("room-uuid");
    const auto data = nos::json::parse(R"({
        "entities": [{"name": "Room", "uuid": "root-uuid", "children": [
            {"name": "Door", "uuid": "door-uuid"}
        ]}]
    })");
    REQUIRE_EQ(scene.load_from_data(data), 2);
    const Entity root = scene.get_entity("root-uuid");
    const Entity door = scene.find_entity_by_name("Door");
    REQUIRE(root.valid());
    REQUIRE(door.valid());
    CHECK(door.parent() == root);
    CHECK(door.scene() == scene);

    CHECK_FALSE(manager.register_scene(key, handle));
    scene.request_render();
    CHECK_FALSE(tc_scene_pool_is_published(handle));
    CHECK_FALSE(manager.has_scene(key));
    CHECK_FALSE(manager.is_registered(handle));
    CHECK(manager.scene_entries().empty());
    CHECK_FALSE(manager.work_state().render_requested);
    CHECK_FALSE(manager.tick(0.0));
    CHECK(tc_scene_get_work_state(handle).render_requested);
    CHECK_EQ(wakes, 0);

    REQUIRE(manager.publish_scene(key, std::move(candidate)));
    CHECK_EQ(wakes, 1);
    CHECK_FALSE(tc_scene_handle_valid(candidate.handle()));
    CHECK_FALSE(manager.publish_scene(SceneKey("again", SceneRole::Runtime), std::move(candidate)));
    CHECK_EQ(wakes, 1);
    CHECK_EQ(manager.scene_entries().size(), 1u);
    const TcSceneRef published(manager.get_scene(key));
    CHECK(published == scene);
    CHECK(tc_entity_pool_handle_eq(published.entity_pool_handle(), pool));
    CHECK_EQ(published.uuid(), std::string("room-uuid"));
    CHECK(published.get_entity("door-uuid") == door);
    CHECK(door.parent() == root);
    CHECK(manager.get_mode(key) == TC_SCENE_MODE_INACTIVE);
    CHECK(manager.tick(0.0));
    CHECK_FALSE(manager.tick(0.0));
    scene.request_render();
    CHECK_EQ(wakes, 2);
    CHECK(manager.close_scene(key));
    CHECK_FALSE(scene.is_alive());
    CHECK_FALSE(door.valid());
}

TEST_CASE("Exclusive scene access touches only its own slots while other scenes are allocated") {
    using namespace termin;
    // Reserve a lower slot to exercise both reuse and high-water growth.
    const auto first = tc_scene_new();
    SceneCandidate candidate;
    const auto handle = candidate.handle();
    const auto pool = tc_scene_entity_pool_handle(handle);
    auto* entities = tc_scene_entity_pool(handle);
    REQUIRE(entities != nullptr);
    REQUIRE(tc_scene_alive(first));
    tc_scene_free(first);

    constexpr size_t rounds = 16;
    std::array<tc_scene_handle, rounds> others{};
    std::optional<SceneCandidate> result;
    std::barrier step(2);
    bool local_ok = true;
    std::thread worker([&, owner = std::move(candidate)]() mutable {
        for (size_t i = 0; i < rounds; ++i) {
            step.arrive_and_wait();
            const auto scene = owner.handle();
            local_ok &= tc_scene_alive(scene) && !tc_scene_pool_is_published(scene);
            local_ok &= tc_scene_entity_pool(scene) == entities;
            local_ok &= tc_entity_pool_handle_eq(tc_entity_pool_registry_find(entities), pool);
            tc_scene_set_time_scale(scene, double(i + 1));
            step.arrive_and_wait();
        }
        result.emplace(std::move(owner));
    });
    bool visible_ok = true;
    for (size_t i = 0; i < rounds; ++i) {
        step.arrive_and_wait();
        others[i] = tc_scene_new();
        visible_ok &= tc_scene_pool_is_published(others[i]) && tc_scene_pool_count() == i + 1;
        size_t count = 0;
        tc_scene_info* infos = tc_scene_pool_get_all_info(&count);
        visible_ok &= count == i + 1;
        for (size_t j = 0; j < count; ++j)
            visible_ok &= !tc_scene_handle_eq(infos[j].handle, handle);
        free(infos);
        step.arrive_and_wait();
    }
    worker.join();
    for (auto scene : others) tc_scene_free(scene);
    REQUIRE(local_ok);
    REQUIRE(visible_ok);
    REQUIRE(result.has_value());
    CHECK_FALSE(tc_scene_handle_valid(candidate.handle()));
    SceneManager manager;
    const SceneKey key("returned", SceneRole::Runtime);
    REQUIRE(manager.publish_scene(key, std::move(*result)));
    CHECK(tc_scene_handle_eq(manager.get_scene(key), handle));
    CHECK_EQ(tc_scene_time_scale(handle), double(rounds));
}

TEST_CASE("A rejected publication leaves the private scene with its sole owner") {
    using namespace termin;
    static_assert(!std::is_copy_constructible_v<SceneCandidate>);
    static_assert(!std::is_copy_assignable_v<SceneCandidate>);
    const SceneKey key("occupied", SceneRole::Runtime);
    int wakes = 0;
    SceneManager manager;
    const auto current = manager.create_scene(key);
    REQUIRE(tc_scene_pool_is_published(current));
    manager.set_work_callback([&]() { ++wakes; });
    tc_scene_handle discarded = TC_SCENE_HANDLE_INVALID;
    Entity entity;
    {
        SceneCandidate original;
        discarded = original.handle();
        entity = TcSceneRef(discarded).create_entity("unpublished");
        REQUIRE(entity.valid());
        SceneCandidate transferred(std::move(original));
        CHECK_FALSE(tc_scene_handle_valid(original.handle()));
        SceneCandidate owner;
        const auto replaced = owner.handle();
        REQUIRE(tc_scene_alive(replaced));
        owner = std::move(transferred);
        CHECK_FALSE(tc_scene_alive(replaced));
        CHECK_FALSE(tc_scene_handle_valid(transferred.handle()));
        CHECK_FALSE(manager.publish_scene(key, std::move(owner)));
        CHECK(tc_scene_handle_eq(owner.handle(), discarded));
        CHECK(tc_scene_handle_eq(manager.get_scene(key), current));
        CHECK_FALSE(tc_scene_pool_is_published(discarded));
        CHECK(entity.valid());
        tc_scene_request_render(discarded);
        CHECK_EQ(wakes, 0);
    }
    CHECK_FALSE(tc_scene_alive(discarded));
    CHECK_FALSE(entity.valid());
    CHECK(tc_scene_pool_is_published(current));
    CHECK_EQ(wakes, 0);
}

TEST_CASE("SceneManager refuses a candidate during final shutdown without consuming it") {
    using namespace termin;
    SceneCandidate candidate;
    const auto handle = candidate.handle();
    REQUIRE(tc_scene_alive(handle));
    int closes = 0;
    {
        SceneManager manager;
        REQUIRE(tc_scene_alive(manager.create_scene(SceneKey("current", SceneRole::Runtime))));
        manager.set_on_before_scene_close([&](const SceneKey&) {
            ++closes;
            CHECK_FALSE(manager.publish_scene(SceneKey("late", SceneRole::Runtime), std::move(candidate)));
        });
    }
    CHECK_EQ(closes, 1);
    CHECK(tc_scene_handle_eq(candidate.handle(), handle));
    CHECK(tc_scene_alive(handle));
    CHECK_FALSE(tc_scene_pool_is_published(handle));
}

TEST_CASE("SceneManager atomically rekeys a registered scene") {
    termin::SceneManager manager;
    const termin::SceneKey untitled("untitled", termin::SceneRole::Authoring);
    const termin::SceneKey saved("Scenes/Main.scene", termin::SceneRole::Authoring);
    const termin::SceneKey occupied("Scenes/Occupied.scene", termin::SceneRole::Authoring);
    const tc_scene_handle scene = manager.create_scene(untitled);
    const tc_scene_handle other = manager.create_scene(occupied);
    REQUIRE(tc_scene_handle_valid(scene));
    REQUIRE(tc_scene_handle_valid(other));
    REQUIRE(manager.set_scene_path(untitled, "/project/Scenes/Main.scene"));

    REQUIRE(manager.rekey_scene(untitled, saved));
    CHECK_FALSE(manager.has_scene(untitled));
    CHECK(tc_scene_handle_eq(manager.get_scene(saved), scene));
    CHECK_EQ(manager.get_scene_path(saved), std::string("/project/Scenes/Main.scene"));
    REQUIRE(manager.key_of(scene).has_value());
    CHECK(manager.key_of(scene).value() == saved);

    CHECK_FALSE(manager.rekey_scene(saved, occupied));
    CHECK(tc_scene_handle_eq(manager.get_scene(saved), scene));
    CHECK(tc_scene_handle_eq(manager.get_scene(occupied), other));
    CHECK_FALSE(manager.rekey_scene(untitled, saved));
    CHECK_FALSE(manager.rekey_scene(
        saved,
        termin::SceneKey("Scenes/Main.scene", termin::SceneRole::Runtime)));
}

TEST_CASE("SceneManager elevation is explicit, validated and recursion-safe") {
    termin::SceneManager manager;
    const termin::SceneKey runtime("Scenes/Lazy.scene", termin::SceneRole::Runtime);
    int calls = 0;

    CHECK_FALSE(tc_scene_handle_valid(manager.elevate_scene(runtime)));
    manager.set_scene_elevator([&](const termin::SceneKey& key) {
        ++calls;
        CHECK(key == runtime);
        return tc_scene_handle_valid(manager.create_scene(key));
    });
    const tc_scene_handle scene = manager.elevate_scene(runtime);
    REQUIRE(tc_scene_handle_valid(scene));
    CHECK_EQ(calls, 1);
    CHECK(tc_scene_handle_eq(manager.elevate_scene(runtime), scene));
    CHECK_EQ(calls, 1);

    const termin::SceneKey recursive("Scenes/Recursive.scene", termin::SceneRole::Runtime);
    manager.set_scene_elevator([&](const termin::SceneKey& key) {
        CHECK_FALSE(tc_scene_handle_valid(manager.elevate_scene(key)));
        return true;
    });
    CHECK_FALSE(tc_scene_handle_valid(manager.elevate_scene(recursive)));
}

TEST_CASE("SceneManager group close visits only original bindings even after a rehash") {
    using namespace termin;
    for (bool all : {false, true}) {
        const SceneKey a("a", SceneRole::Runtime);
        const SceneKey b("b", SceneRole::Runtime);
        tc_scene_handle replacement = TC_SCENE_HANDLE_INVALID;
        int visits = 0;
        SceneManager manager;
        const auto first = manager.create_scene(a);
        const auto second = manager.create_scene(b);
        REQUIRE(tc_scene_alive(first));
        REQUIRE(tc_scene_alive(second));
        manager.set_on_before_scene_close([&](const SceneKey& key) {
            if (++visits != 1) return;
            const auto& peer = key == a ? b : a;
            CHECK(manager.close_scene(peer));
            replacement = manager.create_scene(peer);
            for (int i = 0; i < 32; ++i) {
                CHECK(tc_scene_alive(manager.create_scene(SceneKey(std::to_string(i), SceneRole::Runtime))));
            }
            CHECK(manager.has_scene(key));
        });
        if (all) manager.close_all_scenes();
        else manager.close_scenes(SceneRole::Runtime);
        manager.set_on_before_scene_close({});
        CHECK_EQ(visits, 2);
        CHECK_FALSE(tc_scene_alive(first));
        CHECK_FALSE(tc_scene_alive(second));
        CHECK(manager.is_registered(replacement));
        CHECK_EQ(manager.scene_entries().size(), 33u);
    }
}

TEST_CASE("SceneManager keeps a closing binding stable through both callbacks") {
    using namespace termin;
    const SceneKey original("a", SceneRole::Runtime);
    const SceneKey renamed("b", SceneRole::Runtime);
    int visits = 0;
    SceneManager manager;
    const auto scene = manager.create_scene(original);
    REQUIRE(tc_scene_alive(scene));
    manager.set_on_before_scene_close([&](const SceneKey& key) {
        if (++visits != 1) return;
        CHECK(manager.is_registered(scene));
        CHECK_FALSE(manager.close_scene(key));
        CHECK_FALSE(manager.unregister_scene(key));
        CHECK_FALSE(manager.rekey_scene(key, renamed));
        manager.close_all_scenes();
    });
    manager.set_before_scene_destroy_guard([&](tc_scene_handle handle) {
        ++visits;
        CHECK(tc_scene_handle_eq(handle, scene));
        CHECK_FALSE(manager.unregister_scene(original));
        CHECK(manager.has_scene(original));
    });
    CHECK(manager.close_scene(scene));
    CHECK_EQ(visits, 2);
    CHECK_FALSE(tc_scene_alive(scene));
    CHECK(manager.scene_entries().empty());
}
