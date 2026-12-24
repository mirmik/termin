#include "guard_main.h"

#include <termin/engine/engine_core.hpp>
#include <termin/engine/scene_resources.hpp>
#include <core/tc_scene_render_mount.h>
#include <tc_viewport_config.h>

#include <atomic>
#include <chrono>
#include <semaphore>
#include <stdexcept>

namespace {
    using namespace termin;
    using namespace std::chrono_literals;

    const SceneKey menu{"menu", SceneRole::Runtime};
    const SceneKey room{"room", SceneRole::Runtime};

    // No test assertion or shared service runs on the worker. A semaphore
    // transfers the test observations, never access to the private scene.
    struct Run {
        std::binary_semaphore entered{0};
        std::counting_semaphore<> resume{0};
        std::binary_semaphore posted{0};
        std::atomic<bool> signal_completion{false};
        std::atomic<bool> cancelled{false};
        std::atomic<int> calls{0};
        tc_scene_handle seen = TC_SCENE_HANDLE_INVALID;
        tc_entity_id door = TC_ENTITY_ID_INVALID;
        bool throw_on_load = false;
        bool invalid_load = false;
        int updates = 0;
        tc_component_vtable vtable{};
        tc_component component{};
        EngineCore engine;
        WorldContext world;
        tc_scene_handle first = TC_SCENE_HANDLE_INVALID;
        EngineLoopClientConnection connection;

        void start(bool active = true) {
            tc_scene_render_mount_extension_init();
            REQUIRE(engine.begin_session());
            first = engine.scene_manager.create_scene(menu);
            REQUIRE(engine.bind_runtime_scene(first));
            world = WorldContext::from_scene(first);
            REQUIRE(engine.set_scene_load_provider([this](const SceneKey& key, tc_scene_handle h, std::stop_token stop) {
                ++calls;
                seen = h;
                invalid_load = key != room || !tc_scene_alive(h) || tc_scene_can_attach(h) ||
                               tc_scene_get_mode(h) != TC_SCENE_MODE_INACTIVE || tc_scene_entity_count(h) != 0;
                // Use a supplied UUID and the scene-local event bus only.
                door = tc_entity_pool_alloc_with_uuid(tc_scene_entity_pool(h), "Door", "door-uuid");
                tc_scene_set_time_scale(h, 7.0);
                tc_scene_request_render(h);
                std::stop_callback unblock(stop, [this] { resume.release(); });
                entered.release();
                resume.acquire();
                if (stop.stop_requested()) {
                    cancelled = true;
                    return;
                }
                signal_completion = true;
                if (throw_on_load) throw std::runtime_error("controlled provider failure");
            }, EngineCore::SceneLoadExecution::Background));
            if (active) {
                vtable.update = [](tc_component* c, float) { ++*static_cast<int*>(c->body); };
                tc_component_init(&component, &vtable);
                component.body = &updates;
                component._started = true;
                tc_scene_register_component(first, &component);
                REQUIRE(world.transition_to(menu.identity));
                engine.tick(0);
                REQUIRE(tc_scene_handle_eq(world.primary_scene(), first));
            }
            engine.set_target_fps(0);
        }

        void observe_completion() {
            connection = engine.attach_loop_client(EngineLoopClient{
                .poll_events = [] {}, .should_continue = [] { return false; }, .on_shutdown = [] {},
                .plan_work = [](double) { return EngineLoopPlan{}; },
                .wait_until = [](std::optional<double>) {},
                .wake = [this] { if (signal_completion.exchange(false)) posted.release(); },
            });
        }

        void dispatch() {
            CHECK(world.scene_load_status().state == SceneLoadState::Queued);
            engine.tick(0.01);
            REQUIRE(entered.try_acquire_for(5s));
            CHECK_FALSE(invalid_load);
            CHECK(world.scene_load_status().state == SceneLoadState::Loading);
        }

        void complete() {
            resume.release();
            REQUIRE(posted.try_acquire_for(5s));
        }
    };
}

TEST_CASE("C scene request snapshots own both strings across retry and session destruction") {
    const tc_scene_load_status* failed = nullptr;
    {
        Run run;
        run.start();
        run.observe_completion();
        run.throw_on_load = true;
        auto* context = run.world.native_handle();
        REQUIRE(tc_world_context_preload_scene(context, "room"));
        run.dispatch();
        const auto* loading = tc_world_context_scene_load_status(context);
        REQUIRE(loading != nullptr);
        CHECK(loading->pending);
        CHECK(loading->explicit_preload);
        CHECK(loading->state == TC_SCENE_LOAD_LOADING);
        CHECK(loading->transition == TC_SCENE_TRANSITION_NONE);
        REQUIRE(tc_world_context_transition_to(context, "room"));
        run.complete();
        run.engine.tick(0);
        failed = tc_world_context_scene_load_status(context);
        REQUIRE(failed != nullptr);
        CHECK_EQ(failed->id, loading->id);
        CHECK(loading->state == TC_SCENE_LOAD_LOADING);
        tc_scene_load_status_release(loading);
        CHECK(tc_world_context_preload_scene(context, "another-room"));
        CHECK(run.engine.end_session());
        const auto* cancelled = tc_world_context_scene_load_status(context);
        REQUIRE(cancelled != nullptr);
        CHECK(cancelled->state == TC_SCENE_LOAD_CANCELLED);
        CHECK(cancelled->id > failed->id);
        tc_scene_load_status_release(cancelled);
    }
    CHECK_FALSE(failed->pending);
    CHECK(failed->state == TC_SCENE_LOAD_FAILED);
    CHECK(failed->transition == TC_SCENE_TRANSITION_FAILED);
    CHECK_EQ(std::string(failed->identity), std::string("room"));
    CHECK_EQ(std::string(failed->error), std::string("controlled provider failure"));
    tc_scene_load_status_release(failed);
    tc_scene_load_status_release(nullptr);
    CHECK(tc_world_context_scene_load_status(nullptr) == nullptr);
}

TEST_CASE("Preload leaves the old world running and registers one coherent inactive binding") {
    Run run;
    run.start();
    run.observe_completion();
    auto& manager = run.engine.scene_manager;
    REQUIRE(run.world.preload_scene(room.identity));
    CHECK_EQ(run.calls.load(), 0);
    run.dispatch();
    const auto request = run.world.scene_load_status();
    CHECK(run.world.preload_scene(room.identity));
    CHECK_FALSE(run.world.transition_to("different"));
    const int before = run.updates;
    for (int i = 0; i < 4; ++i) {
        CHECK(run.engine.tick_and_render(0.01));
        CHECK(tc_scene_handle_eq(run.world.primary_scene(), run.first));
        CHECK_FALSE(manager.has_scene(room));
        CHECK_EQ(tc_scene_pool_count(), 2u);
        size_t count = 0;
        auto* infos = tc_scene_pool_get_all_info(&count);
        CHECK_EQ(count, 2u);
        for (size_t j = 0; j < count; ++j) {
            const bool menu_scene = tc_scene_handle_eq(infos[j].handle, run.first);
            CHECK_EQ(infos[j].details_available, menu_scene);
            if (!menu_scene) CHECK(tc_scene_handle_eq(infos[j].handle, run.seen));
        }
        free(infos);
        CHECK(run.world.scene_identities() == std::vector<std::string>{"menu"});
    }
    CHECK_EQ(run.updates, before + 4);
    run.complete();
    CHECK_FALSE(manager.has_scene(room));
    bool coherent = false;
    manager.set_work_callback([&] {
        const auto h = manager.get_scene(room);
        coherent = tc_scene_can_attach(h) && WorldContext::from_scene(h) == run.world &&
                   run.world.scene_load_status().state == SceneLoadState::Ready &&
                   tc_scene_get_mode(h) == TC_SCENE_MODE_INACTIVE;
        manager.set_work_callback({});
        throw std::runtime_error("observer after commit");
    });
    CHECK(run.engine.tick(0.01));
    CHECK(coherent);
    const auto h = manager.get_scene(room);
    CHECK(tc_scene_handle_eq(h, run.seen));
    CHECK_EQ(tc_scene_time_scale(h), 7.0);
    REQUIRE(tc_entity_id_valid(run.door));
    CHECK(tc_entity_id_eq(tc_entity_pool_find_by_uuid(tc_scene_entity_pool(h), "door-uuid"), run.door));
    CHECK_FALSE(run.engine.render_topology.is_attached(h));
    CHECK(tc_scene_handle_eq(run.world.primary_scene(), run.first));
    CHECK_EQ(run.world.scene_load_status().id, request.id);
    CHECK(run.world.scene_load_status().transition == SceneTransitionState::None);
    CHECK(run.world.preload_scene(room.identity));
    CHECK(run.world.scene_load_status().state == SceneLoadState::Queued);
    run.engine.tick(0);
    CHECK(run.world.scene_load_status().state == SceneLoadState::Ready);
    REQUIRE(run.world.transition_to(room.identity));
    run.engine.tick(0);
    CHECK(tc_scene_handle_eq(run.world.primary_scene(), h));
    CHECK(run.world.scene_load_status().transition == SceneTransitionState::Succeeded);
    CHECK_EQ(run.calls.load(), 1);
}

TEST_CASE("Joining a preload before acceptance switches exactly once and preserves STOP") {
    Run run;
    run.start();
    run.observe_completion();
    tc_scene_set_mode(run.first, TC_SCENE_MODE_STOP);
    REQUIRE(run.world.preload_scene(room.identity));
    run.dispatch();
    const auto id = run.world.scene_load_status().id;
    REQUIRE(run.world.transition_to(room.identity));
    run.complete();
    REQUIRE(run.world.transition_to(room.identity));
    CHECK(run.world.scene_load_status().transition == SceneTransitionState::Pending);
    CHECK(tc_scene_handle_eq(run.world.primary_scene(), run.first));
    run.engine.tick(0);
    const auto h = run.engine.scene_manager.get_scene(room);
    REQUIRE(tc_scene_handle_eq(run.world.primary_scene(), h));
    CHECK_EQ(run.world.scene_load_status().id, id);
    CHECK(tc_scene_get_mode(h) == TC_SCENE_MODE_STOP);
    CHECK(tc_scene_get_mode(run.first) == TC_SCENE_MODE_INACTIVE);
    const auto revision = tc_scene_render_revision(h);
    for (int i = 0; i < 3; ++i) run.engine.tick(0);
    CHECK_EQ(tc_scene_render_revision(h), revision);
    CHECK_EQ(run.calls.load(), 1);
}

TEST_CASE("Restart keeps the current primary throughout background loading and retries after failure") {
    Run run;
    run.start();
    run.observe_completion();
    auto& manager = run.engine.scene_manager;
    // The test menu is externally owned, including when it is primary.
    REQUIRE(run.world.replace_scene(menu.identity, menu.identity));
    run.engine.tick(0);
    CHECK(run.world.scene_load_status().transition == SceneTransitionState::Failed);
    CHECK(tc_scene_handle_eq(run.world.primary_scene(), run.first));
    CHECK_EQ(run.calls.load(), 0);

    REQUIRE(run.world.transition_to(room.identity));
    run.dispatch();
    run.complete();
    run.engine.tick(0);
    const auto old = run.world.primary_scene();
    tc_scene_set_time_scale(old, 0.0);
    run.throw_on_load = true;
    REQUIRE(run.world.replace_scene(room.identity, room.identity));
    const auto id = run.world.scene_load_status().id;
    run.dispatch();
    CHECK(run.world.replace_scene(room.identity, room.identity));
    CHECK_EQ(run.world.scene_load_status().id, id);
    CHECK_FALSE(run.world.transition_to(room.identity));
    CHECK_FALSE(run.world.preload_scene(room.identity));
    CHECK_FALSE(run.world.replace_scene(room.identity, "other"));
    CHECK(tc_scene_handle_eq(manager.get_scene(room), old));
    CHECK(tc_scene_handle_eq(run.world.primary_scene(), old));
    CHECK(run.engine.render_topology.is_attached(old));
    CHECK(tc_scene_get_mode(old) == TC_SCENE_MODE_PLAY);
    run.complete();
    run.engine.tick(0);
    CHECK(run.world.scene_load_status().transition == SceneTransitionState::Failed);
    CHECK(tc_scene_handle_eq(run.world.primary_scene(), old));
    CHECK_EQ(tc_scene_time_scale(old), 0.0);
    CHECK_FALSE(tc_scene_alive(run.seen));

    run.throw_on_load = false;
    REQUIRE(tc_world_context_replace_scene(run.world.native_handle(), "room", "room", nullptr));
    CHECK(run.world.scene_load_status().id > id);
    run.dispatch();
    run.complete();
    run.engine.tick(0);
    CHECK(run.world.scene_load_status().transition == SceneTransitionState::Succeeded);
    CHECK_FALSE(tc_scene_alive(old));
    CHECK(tc_scene_handle_eq(run.world.primary_scene(), run.seen));
    CHECK_EQ(tc_scene_time_scale(run.seen), 7.0);
    CHECK(run.engine.render_topology.is_attached(run.seen));
    CHECK_EQ(run.engine.render_topology.attached_scene_count(), 1u);
    CHECK_EQ(tc_scene_pool_count(), 2u);
}

TEST_CASE("Direct entry restart and rename retire only after activation and roll back a refused close") {
    for (bool same_key : {true, false}) {
        EngineCore engine;
        REQUIRE(engine.begin_session());
        tc_scene_handle loaded = TC_SCENE_HANDLE_INVALID;
        REQUIRE(engine.set_scene_load_provider([&](const SceneKey& key, tc_scene_handle h, std::stop_token) {
            loaded = h;
            tc_scene_set_source_path(h, key.identity.c_str());
        }, EngineCore::SceneLoadExecution::Inline));
        auto& manager = engine.scene_manager;
        const auto initial = engine.load_initial_scene(room.identity);
        const auto world = WorldContext::from_scene(initial);
        REQUIRE(world.transition_to(room.identity));
        engine.tick(0);
        tc_scene_set_mode(initial, TC_SCENE_MODE_STOP);
        tc_scene_set_time_scale(initial, 0.5);
        const SceneKey target{same_key ? "room" : "another", SceneRole::Runtime};
        int closes = 0;
        manager.set_on_before_scene_close([&](const SceneKey& key) {
            if (key != room || !tc_scene_handle_eq(manager.get_scene(key), initial)) return;
            CHECK(tc_scene_alive(initial));
            CHECK(tc_scene_handle_eq(world.primary_scene(), loaded));
            CHECK(tc_scene_get_mode(loaded) == TC_SCENE_MODE_STOP);
            CHECK(tc_scene_get_mode(initial) == TC_SCENE_MODE_INACTIVE);
            CHECK_FALSE(manager.unregister_scene(key));
            if (++closes == 1) throw std::runtime_error("controlled close failure");
        });
        REQUIRE(world.replace_scene(room.identity, target.identity));
        engine.tick(0);
        CHECK_EQ(closes, 1);
        CHECK(world.scene_load_status().state == SceneLoadState::Failed);
        CHECK(world.scene_load_status().transition == SceneTransitionState::Failed);
        CHECK_EQ(world.scene_load_status().error, std::string("controlled close failure"));
        CHECK(tc_scene_handle_eq(manager.get_scene(room), initial));
        CHECK(tc_scene_handle_eq(world.primary_scene(), initial));
        CHECK(tc_scene_get_mode(initial) == TC_SCENE_MODE_STOP);
        CHECK_EQ(tc_scene_time_scale(initial), 0.5);
        CHECK(engine.render_topology.is_attached(initial));
        CHECK_FALSE(tc_scene_alive(loaded));
        CHECK(world.scene_identities() == std::vector<std::string>{"room"});
        CHECK_EQ(engine.runtime_scenes().size(), 1u);

        REQUIRE(world.replace_scene(room.identity, target.identity));
        engine.tick(0);
        CHECK_EQ(closes, 2);
        manager.set_on_before_scene_close({});
        CHECK(world.scene_load_status().transition == SceneTransitionState::Succeeded);
        CHECK_FALSE(tc_scene_alive(initial));
        CHECK(tc_scene_handle_eq(world.primary_scene(), loaded));
        CHECK(tc_scene_handle_eq(manager.get_scene(target), loaded));
        CHECK(world.scene_identities() == std::vector<std::string>{target.identity});
        CHECK_EQ(manager.get_scene_path(target), target.identity);
        CHECK_EQ(engine.runtime_scenes().size(), 1u);
        CHECK_EQ(tc_scene_pool_count(), 1u);
        REQUIRE(engine.end_session());
        CHECK_FALSE(tc_scene_alive(loaded));
    }
}

TEST_CASE("An activation hook that rejects the new mode restores the old binding and presentation") {
    struct Probe {
        EngineCore* engine;
        tc_scene_handle previous;
        bool observed = false;
    };
    tc_component_vtable vtable{};
    vtable.on_scene_active = [](tc_component* component) {
        auto& probe = *static_cast<Probe*>(component->body);
        const auto candidate = component->lifecycle_scene;
        const auto world = WorldContext::from_scene(candidate);
        probe.observed = tc_scene_handle_eq(world.primary_scene(), candidate) &&
                         tc_scene_handle_eq(probe.engine->scene_manager.get_scene(room), candidate) &&
                         tc_scene_alive(probe.previous) && probe.engine->render_topology.is_attached(probe.previous);
        tc_scene_set_mode(candidate, TC_SCENE_MODE_STOP);
    };
    tc_component component{};
    tc_component_init(&component, &vtable);
    EngineCore engine;
    REQUIRE(engine.begin_session());
    const auto entry = engine.load_initial_scene(room.identity, [](const SceneKey&, tc_scene_handle, std::stop_token) {});
    Probe probe{&engine, entry};
    component.body = &probe;
    const auto world = WorldContext::from_scene(entry);
    REQUIRE(world.transition_to(room.identity));
    engine.tick(0);
    tc_scene_handle rejected = TC_SCENE_HANDLE_INVALID;
    REQUIRE(engine.set_scene_load_provider([&](const SceneKey&, tc_scene_handle h, std::stop_token) {
        rejected = h;
        tc_scene_register_component(h, &component);
    }, EngineCore::SceneLoadExecution::Inline));
    REQUIRE(world.replace_scene(room.identity, room.identity));
    engine.tick(0);
    CHECK(probe.observed);
    CHECK(world.scene_load_status().transition == SceneTransitionState::Failed);
    CHECK_FALSE(tc_scene_alive(rejected));
    CHECK(tc_scene_handle_eq(world.primary_scene(), entry));
    CHECK(tc_scene_handle_eq(engine.scene_manager.get_scene(room), entry));
    CHECK(tc_scene_get_mode(entry) == TC_SCENE_MODE_PLAY);
    CHECK(engine.render_topology.is_attached(entry));
    CHECK_EQ(engine.render_topology.attached_scene_count(), 1u);
}

TEST_CASE("Failed render preparation leaves the active instance under its original key") {
    tc_scene_render_mount_extension_init();
    EngineCore engine;
    REQUIRE(engine.begin_session());
    tc_scene_handle broken = TC_SCENE_HANDLE_INVALID;
    REQUIRE(engine.set_scene_load_provider([&](const SceneKey&, tc_scene_handle h, std::stop_token) {
        broken = h;
        tc_viewport_config viewport;
        tc_viewport_config_init(&viewport);
        viewport.name = "Broken";
        viewport.display_name = "Unavailable";
        viewport.enabled = true;
        tc_scene_add_viewport_config(h, &viewport);
    }, EngineCore::SceneLoadExecution::Inline));
    engine.rendering_manager.set_display_factory([](const std::string&) { return TC_DISPLAY_HANDLE_INVALID; });
    const auto entry = engine.load_initial_scene(room.identity, [](const SceneKey&, tc_scene_handle, std::stop_token) {});
    const auto world = WorldContext::from_scene(entry);
    REQUIRE(world.transition_to(room.identity));
    engine.tick(0);
    REQUIRE(world.replace_scene(room.identity, room.identity));
    engine.tick(0);
    CHECK(world.scene_load_status().state == SceneLoadState::Failed);
    CHECK(world.scene_load_status().transition == SceneTransitionState::Failed);
    CHECK_FALSE(tc_scene_alive(broken));
    CHECK(tc_scene_handle_eq(engine.scene_manager.get_scene(room), entry));
    CHECK(tc_scene_handle_eq(world.primary_scene(), entry));
    CHECK(tc_scene_get_mode(entry) == TC_SCENE_MODE_PLAY);
    CHECK(engine.render_topology.is_attached(entry));
    CHECK_EQ(engine.runtime_scenes().size(), 1u);
}

TEST_CASE("Replacing a retained room prepares a fresh instance before releasing the old one") {
    Run run;
    run.start();
    run.observe_completion();
    REQUIRE(run.world.transition_to(room.identity));
    run.dispatch();
    run.complete();
    run.engine.tick(0);
    const auto old = run.world.primary_scene();
    REQUIRE(tc_scene_handle_eq(old, run.seen));
    tc_scene_set_time_scale(old, 3.0);
    REQUIRE(run.world.transition_to(menu.identity));
    run.engine.tick(0);

    run.throw_on_load = true;
    REQUIRE(run.world.replace_scene(room.identity, room.identity));
    run.dispatch();
    CHECK(tc_scene_alive(old));
    run.complete();
    run.engine.tick(0);
    CHECK(run.world.scene_load_status().transition == SceneTransitionState::Failed);
    CHECK(tc_scene_handle_eq(run.world.primary_scene(), run.first));
    REQUIRE(run.world.transition_to(room.identity));
    run.engine.tick(0);
    REQUIRE(tc_scene_handle_eq(run.world.primary_scene(), old));
    CHECK_EQ(tc_scene_time_scale(old), 3.0);
    // The test menu was bound externally. The session may not dispose of it.
    REQUIRE(run.world.replace_scene(menu.identity, menu.identity));
    run.engine.tick(0);
    CHECK(run.world.scene_load_status().transition == SceneTransitionState::Failed);
    CHECK(tc_scene_alive(run.first));
    REQUIRE(run.world.transition_to(menu.identity));
    run.engine.tick(0);

    run.throw_on_load = false;
    REQUIRE(tc_world_context_replace_scene(run.world.native_handle(), "room", "room", nullptr));
    CHECK(run.world.replace_scene(room.identity, room.identity));
    CHECK_FALSE(run.world.transition_to(room.identity));
    CHECK_FALSE(run.world.preload_scene(room.identity));
    run.dispatch();
    run.complete();
    run.engine.tick(0);
    CHECK(run.world.scene_load_status().transition == SceneTransitionState::Succeeded);
    CHECK_FALSE(tc_scene_alive(old));
    CHECK(tc_scene_handle_eq(run.world.primary_scene(), run.seen));
    CHECK_EQ(tc_scene_time_scale(run.seen), 7.0);
    CHECK_EQ(run.calls.load(), 3);
    CHECK_EQ(tc_scene_pool_count(), 2u);
}

TEST_CASE("Replacement with another identity retires only the named scene") {
    EngineCore engine;
    REQUIRE(engine.begin_session());
    REQUIRE(engine.set_scene_load_provider([](const SceneKey&, tc_scene_handle, std::stop_token) {},
                                           EngineCore::SceneLoadExecution::Inline));
    const auto first = engine.load_initial_scene(menu.identity);
    const auto world = WorldContext::from_scene(first);
    REQUIRE(world.transition_to(menu.identity));
    engine.tick(0);
    REQUIRE(world.preload_scene(room.identity));
    engine.tick(0);
    const auto old = engine.scene_manager.get_scene(room);
    REQUIRE(tc_scene_alive(old));
    CHECK_FALSE(world.replace_scene(room.identity, menu.identity));
    REQUIRE(world.replace_scene(room.identity, "other"));
    engine.tick(0);
    CHECK(world.scene_load_status().transition == SceneTransitionState::Succeeded);
    CHECK_FALSE(tc_scene_alive(old));
    CHECK(tc_scene_alive(first));
    CHECK_FALSE(engine.scene_manager.has_scene(room));
    CHECK(tc_scene_handle_eq(world.primary_scene(), engine.scene_manager.get_scene(SceneKey{"other", SceneRole::Runtime})));
}

TEST_CASE("Provider failure releases just the candidate and a cold transition can retry") {
    Run run;
    run.start();
    run.observe_completion();
    run.throw_on_load = true;
    REQUIRE(run.world.transition_to(room.identity));
    run.dispatch();
    run.complete();
    run.engine.tick(0);
    const auto failed = run.world.scene_load_status();
    CHECK(failed.state == SceneLoadState::Failed);
    CHECK(failed.transition == SceneTransitionState::Failed);
    CHECK_EQ(failed.error, std::string("controlled provider failure"));
    CHECK_FALSE(tc_scene_alive(run.seen));
    CHECK_EQ(tc_scene_pool_count(), 1u);
    CHECK(tc_scene_handle_eq(run.world.primary_scene(), run.first));
    run.throw_on_load = false;
    REQUIRE(run.world.transition_to(room.identity));
    CHECK(run.world.scene_load_status().id > failed.id);
    run.dispatch();
    run.complete();
    run.engine.tick(0);
    CHECK(run.world.scene_load_status().transition == SceneTransitionState::Succeeded);
    CHECK(tc_scene_handle_eq(run.world.primary_scene(), run.seen));
    CHECK_EQ(run.calls.load(), 2);
}

TEST_CASE("A competing registration survives return of a stale load") {
    Run run;
    run.start();
    run.observe_completion();
    REQUIRE(run.world.transition_to(room.identity));
    run.dispatch();
    auto other = run.engine.scene_manager.create_scene(room);
    REQUIRE(run.engine.bind_runtime_scene(other));
    run.complete();
    run.engine.tick(0);
    CHECK_FALSE(tc_scene_alive(run.seen));
    CHECK(tc_scene_handle_eq(run.engine.scene_manager.get_scene(room), other));
    CHECK(WorldContext::from_scene(other) == run.world);
    CHECK(tc_scene_handle_eq(run.world.primary_scene(), run.first));
    CHECK(run.world.scene_load_status().state == SceneLoadState::Failed);
    CHECK_EQ(tc_scene_pool_count(), 2u);
}

TEST_CASE("A world binding conflict rolls back registration without a manager wake") {
    Run run;
    run.start();
    run.observe_completion();
    REQUIRE(run.world.transition_to(room.identity));
    run.dispatch();
    auto& manager = run.engine.scene_manager;
    const auto competing = manager.create_scene(room);
    REQUIRE(run.engine.bind_runtime_scene(competing));
    REQUIRE(manager.unregister_scene(room));
    run.complete();
    int wakes = 0;
    manager.set_work_callback([&] { ++wakes; });
    run.engine.tick(0);
    manager.set_work_callback({});
    CHECK_EQ(wakes, 0);
    CHECK_FALSE(manager.has_scene(room));
    CHECK_FALSE(tc_scene_alive(run.seen));
    CHECK(WorldContext::from_scene(competing) == run.world);
    CHECK(tc_scene_handle_eq(run.world.primary_scene(), run.first));
    CHECK(run.world.scene_load_status().state == SceneLoadState::Failed);
    REQUIRE(run.engine.unbind_runtime_scene(competing));
    tc_scene_free(competing);
}

TEST_CASE("Render preparation failure retains explicit preloads and removes only transition-owned rooms") {
    for (bool preload : {false, true}) {
        Run run;
        run.start();
        run.observe_completion();
        if (preload) REQUIRE(run.world.preload_scene(room.identity));
        REQUIRE(run.world.transition_to(room.identity));
        run.dispatch();
        run.complete();
        auto& manager = run.engine.scene_manager;
        run.engine.rendering_manager.set_display_factory(
            [](const std::string&) { return TC_DISPLAY_HANDLE_INVALID; });
        // Configure a failing output on the consuming side, after the world
        // binding and before activation. No rendering calls from the provider.
        manager.set_work_callback([&] {
            manager.set_work_callback({});
            tc_viewport_config viewport;
            tc_viewport_config_init(&viewport);
            viewport.name = "Broken";
            viewport.display_name = "Unavailable";
            viewport.enabled = true;
            tc_scene_add_viewport_config(manager.get_scene(room), &viewport);
        });
        run.engine.tick(0);
        const auto status = run.world.scene_load_status();
        CHECK(status.transition == SceneTransitionState::Failed);
        CHECK_FALSE(status.error.empty());
        CHECK(tc_scene_handle_eq(run.world.primary_scene(), run.first));
        CHECK(tc_scene_get_mode(run.first) == TC_SCENE_MODE_PLAY);
        CHECK_EQ(manager.has_scene(room), preload);
        CHECK_EQ(tc_scene_alive(run.seen), preload);
        if (preload) {
            REQUIRE(status.state == SceneLoadState::Ready);
            CHECK(tc_scene_get_mode(run.seen) == TC_SCENE_MODE_INACTIVE);
            tc_scene_clear_viewport_configs(run.seen);
            REQUIRE(run.world.transition_to(room.identity));
            run.engine.tick(0);
            CHECK(tc_scene_handle_eq(run.world.primary_scene(), run.seen));
            CHECK_EQ(run.calls.load(), 1);
        } else {
            CHECK(status.state == SceneLoadState::Failed);
            CHECK_EQ(tc_scene_pool_count(), 1u);
        }
    }
}

TEST_CASE("Session end cancels a queued, running or already posted job before unbinding") {
    for (int phase = 0; phase < 3; ++phase) {
        Run run;
        run.start();
        run.observe_completion();
        REQUIRE(run.world.transition_to(room.identity));
        if (phase > 0) run.dispatch();
        if (phase > 1) run.complete();
        REQUIRE(run.engine.end_session());
        CHECK_EQ(run.calls.load(), phase == 0 ? 0 : 1);
        CHECK_EQ(run.cancelled.load(), phase == 1);
        CHECK_FALSE(run.world.valid());
        CHECK(run.world.scene_load_status().state == SceneLoadState::Cancelled);
        CHECK(run.world.scene_load_status().transition == SceneTransitionState::Cancelled);
        CHECK_FALSE(tc_scene_alive(run.seen));
        CHECK_EQ(tc_scene_pool_count(), 1u);
        REQUIRE(run.engine.begin_session());
        REQUIRE(run.engine.bind_runtime_scene(run.first));
        run.engine.tick(0);
        CHECK_FALSE(run.engine.scene_manager.has_scene(room));
        CHECK_FALSE(tc_scene_handle_valid(WorldContext::from_scene(run.first).primary_scene()));
    }
}

TEST_CASE("An idle planned loop waits during loading and consumes a completion signalled before sleep") {
    Run run;
    run.start(false);
    int waits = 0, frames = 0, polls = 0;
    bool timed_out = false;
    std::binary_semaphore notified{0};
    std::binary_semaphore wake_sent{0};
    std::binary_semaphore accepted{0};
    std::atomic<bool> blocked_tick{false};
    auto connection = run.engine.attach_loop_client(EngineLoopClient{
        .poll_events = [&] { if (++polls > 6) run.engine.stop(); },
        .should_continue = [] { return true; }, .on_shutdown = [] {},
        .plan_work = [](double) { return EngineLoopPlan{}; },
        .wait_until = [&](std::optional<double> deadline) {
            ++waits;
            CHECK_FALSE(deadline.has_value());
            if (waits != 1 || !run.entered.try_acquire_for(5s)) {
                timed_out = true;
                run.engine.stop();
                return;
            }
            run.resume.release();
            // The producer has posted the wake between planning and sleeping.
            if (!wake_sent.try_acquire_for(5s) || !notified.try_acquire_for(5s)) {
                timed_out = true;
                run.engine.stop();
            }
        },
        .wake = [&] {
            if (run.signal_completion.exchange(false)) {
                notified.release();
                wake_sent.release();
                // The consumer must be able to take the result while the
                // producer is still inside wake(), without joining the worker.
                if (!accepted.try_acquire_for(5s)) blocked_tick = true;
            }
        },
        .after_frame = [&] {
            ++frames;
            if (run.world.scene_load_status().state == SceneLoadState::Ready) {
                accepted.release();
                run.engine.stop();
            }
        },
    });
    REQUIRE(run.world.preload_scene(room.identity));
    run.engine.run();
    CHECK_FALSE(timed_out);
    CHECK_EQ(waits, 1);
    CHECK_EQ(frames, 2);
    CHECK_EQ(run.calls.load(), 1);
    CHECK(tc_scene_alive(run.engine.scene_manager.get_scene(room)));
    CHECK_FALSE(tc_scene_handle_valid(run.world.primary_scene()));
    REQUIRE(run.engine.end_session());
    CHECK_FALSE(blocked_tick.load());
}

TEST_CASE("Initial scene is private but can reach its world and survives a rejected duplicate") {
    EngineCore engine;
    REQUIRE(engine.begin_session());
    int fills = 0;
    tc_scene_handle partial = TC_SCENE_HANDLE_INVALID;
    auto fill = [&](const SceneKey& key, tc_scene_handle scene, std::stop_token) {
        ++fills;
        CHECK(key == menu);
        CHECK_FALSE(tc_scene_can_attach(scene));
        CHECK_FALSE(engine.scene_manager.has_scene(key));
        CHECK(engine.runtime_scenes().empty());
        auto world = WorldContext::from_scene(scene);
        CHECK(world.valid());
        CHECK(world.scene_identities().empty());
        CHECK_FALSE(engine.end_session());
        CHECK_FALSE(tc_scene_handle_valid(engine.load_initial_scene("recursive")));
        if (fills == 1) {
            partial = scene;
            throw std::runtime_error("controlled startup failure");
        }
    };
    REQUIRE(engine.set_scene_load_provider(fill, EngineCore::SceneLoadExecution::Inline));
    CHECK_FALSE(tc_scene_handle_valid(engine.load_initial_scene(menu.identity)));
    CHECK_FALSE(tc_scene_alive(partial));
    CHECK_FALSE(engine.scene_manager.has_scene(menu));
    auto initial = engine.load_initial_scene(menu.identity);
    REQUIRE(tc_scene_alive(initial));
    CHECK_FALSE(tc_scene_handle_valid(engine.load_initial_scene(menu.identity)));
    CHECK_EQ(fills, 2);
    CHECK(tc_scene_handle_eq(engine.scene_manager.get_scene(menu), initial));
    CHECK_FALSE(engine.unbind_runtime_scene(initial));
    REQUIRE(engine.end_session());
    CHECK_FALSE(tc_scene_alive(initial));
    REQUIRE(engine.begin_session());
    CHECK_FALSE(tc_scene_handle_valid(engine.load_initial_scene(menu.identity)));
    CHECK_EQ(fills, 2);
    CHECK(engine.end_session());
}

TEST_CASE("Session close cannot claim a new registration made by an observer") {
    EngineCore engine;
    auto& manager = engine.scene_manager;
    REQUIRE(engine.begin_session());
    REQUIRE(engine.set_scene_load_provider([](const SceneKey&, tc_scene_handle, std::stop_token) {},
                                           EngineCore::SceneLoadExecution::Inline));
    auto initial = engine.load_initial_scene(menu.identity);
    REQUIRE(tc_scene_alive(initial));
    auto world = WorldContext::from_scene(initial);
    REQUIRE(world.preload_scene(room.identity));
    engine.tick(0);
    const auto loaded = manager.get_scene(room);
    REQUIRE(tc_scene_alive(loaded));
    manager.set_on_before_scene_close([&](const SceneKey& key) {
        if (key == room) {
            CHECK(manager.unregister_scene(menu));
            CHECK(manager.register_scene(menu, initial));
        }
    });
    REQUIRE(engine.end_session());
    manager.set_on_before_scene_close({});
    CHECK_FALSE(tc_scene_alive(loaded));
    CHECK(tc_scene_alive(initial));
    CHECK(tc_scene_handle_eq(manager.get_scene(menu), initial));
    CHECK_FALSE(WorldContext::from_scene(initial).valid());
    CHECK(engine.shutdown());
}

TEST_CASE("A custom C policy survives its handle and releases project state outside the world lock") {
    Run run;
    run.start();
    run.observe_completion();
    struct State {
        tc_world_context* context;
        int visits = 0;
        int releases = 0;
        bool private_scene = false;
        bool terminal = false;
    } state{run.world.native_handle()};
    auto* choice = tc_scene_resource_policy_custom(
        [](tc_scene_handle scene, void* data) {
            auto& state = *static_cast<State*>(data);
            ++state.visits;
            state.private_scene = !tc_scene_can_attach(scene) && tc_scene_get_mode(scene) == TC_SCENE_MODE_INACTIVE;
            return tc_scene_collect_resources(scene);
        }, &state, [](void* data) {
            auto& state = *static_cast<State*>(data);
            ++state.releases;
            const auto* snapshot = tc_world_context_scene_load_status(state.context);
            state.terminal = snapshot && !snapshot->pending;
            tc_scene_load_status_release(snapshot);
        });
    REQUIRE(choice);
    REQUIRE(tc_world_context_preload_scene_with_policy(state.context, "room", choice));
    run.dispatch();
    CHECK_FALSE(tc_world_context_transition_to(state.context, "room"));
    CHECK(tc_world_context_transition_to_with_policy(state.context, "room", choice));
    tc_scene_resource_policy_free(choice);
    CHECK_EQ(state.releases, 0);
    run.complete();
    run.engine.tick(0);
    CHECK(state.private_scene);
    CHECK(state.terminal);
    CHECK_EQ(state.visits, 1);
    CHECK_EQ(state.releases, 1);
    CHECK(tc_scene_handle_eq(run.world.primary_scene(), run.seen));
    auto* skip = tc_scene_resource_policy_skip();
    REQUIRE(skip);
    REQUIRE(tc_world_context_transition_to_with_policy(state.context, "menu", skip));
    run.engine.tick(0);
    REQUIRE(tc_world_context_preload_scene_with_policy(state.context, "room", skip));
    CHECK(run.world.scene_load_status().state == SceneLoadState::Ready);
    tc_scene_resource_policy_free(skip);
}

TEST_CASE("Scene resource work keeps a private candidate, supports cancellation and wakes the loop on retry") {
    Run run;
    run.start();
    run.observe_completion();
    tc_material_init();
    struct Queue {
        tc_resource_load_job* job = nullptr;
        ~Queue() {
            if (job) tc_resource_load_cancel(job);
            tc_material_shutdown();
        }
    } queue;
    tc_resource_load_provider provider{};
    provider.user = &queue;
    provider.submit = [](tc_resource_load_job* job, void* user) {
        static_cast<Queue*>(user)->job = job;
        return true;
    };
    provider.prepare = [](const tc_resource_load_context* context, void*) -> void* {
        return tc_material_edit_empty(context->handle, context->expected_version);
    };
    provider.commit = [](const tc_resource_load_context*, void* edit, void*) {
        return tc_material_edit_commit(static_cast<tc_material*>(edit));
    };
    provider.discard = [](void* edit, void*) { tc_material_edit_discard(static_cast<tc_material*>(edit)); };
    REQUIRE(tc_material_register_loader(provider));
    auto material = TcMaterial::adopt(tc_material_declare("request-resource", "room"));
    int visits = 0;
    auto policy = SceneResourcePolicy::custom([&](tc_scene_handle scene) {
        ++visits;
        auto roots = collect_scene_resources(scene);
        if (!roots.add(material)) throw std::runtime_error("missing material");
        return roots;
    });

    for (bool cancel : {true, false}) {
        REQUIRE(run.world.preload_scene(room.identity, policy));
        run.dispatch();
        run.complete();
        run.engine.tick(0);
        REQUIRE(queue.job);
        const auto id = run.world.scene_load_status().id;
        CHECK_FALSE(run.world.transition_to(room.identity, SceneResourcePolicy::skip()));
        CHECK_FALSE(run.world.transition_to(room.identity));
        CHECK(run.world.scene_load_status().transition == SceneTransitionState::None);
        auto copy = policy;
        CHECK(run.world.transition_to(room.identity, copy));
        int updates = run.updates;
        for (int i = 0; i < 3; ++i) {
            run.engine.tick(0.01);
            CHECK(tc_scene_handle_eq(run.world.primary_scene(), run.first));
            CHECK_FALSE(run.engine.scene_manager.has_scene(room));
            CHECK(run.world.scene_load_status().state == SceneLoadState::Loading);
        }
        CHECK_EQ(run.updates, updates + 3);
        run.signal_completion = true;
        std::thread worker(cancel ? tc_resource_load_cancel : tc_resource_load_run,
                           std::exchange(queue.job, nullptr));
        worker.join();
        REQUIRE(run.posted.try_acquire_for(5s));
        CHECK_FALSE(run.engine.scene_manager.has_scene(room));
        run.engine.tick(0);
        const auto status = run.world.scene_load_status();
        CHECK_EQ(status.id, id);
        CHECK_FALSE(status.pending());
        if (cancel) {
            CHECK(status.state == SceneLoadState::Cancelled);
            CHECK(status.transition == SceneTransitionState::Cancelled);
            CHECK_FALSE(tc_scene_alive(run.seen));
            CHECK(tc_scene_handle_eq(run.world.primary_scene(), run.first));
        } else {
            CHECK(status.state == SceneLoadState::Ready);
            CHECK(status.transition == SceneTransitionState::Succeeded);
            CHECK(tc_scene_handle_eq(run.world.primary_scene(), run.seen));
        }
    }
    CHECK_EQ(visits, 2);
    REQUIRE(run.world.transition_to(menu.identity));
    run.engine.tick(0);
    material = TcMaterial::adopt(tc_material_declare("another-resource", "next"));
    REQUIRE(run.world.transition_to(room.identity, policy));
    run.engine.tick(0);
    REQUIRE(queue.job);
    CHECK_EQ(visits, 3);
    CHECK_EQ(run.calls.load(), 2);
    REQUIRE(run.engine.end_session());
    CHECK(run.world.scene_load_status().state == SceneLoadState::Cancelled);
    CHECK_FALSE(tc_scene_alive(run.seen));
    tc_resource_load_run(std::exchange(queue.job, nullptr));
    CHECK(run.world.scene_load_status().transition == SceneTransitionState::Cancelled);
}
