#include "guard_main.h"
#include "scene_upload_test_device.hpp"

#include <termin/engine/engine_core.hpp>
#include <termin/engine/scene_resources.hpp>
#include <termin/render/render_engine.hpp>
#include <tgfx2/graphics_host.hpp>

namespace {
    using namespace termin;
    const SceneKey menu{"menu", SceneRole::Runtime};
    const SceneKey room{"room", SceneRole::Runtime};

    struct Transition {
        UploadRegistries registry;
        TcTexture image = TcTexture::adopt(tc_texture_create(nullptr));
        TcMesh mesh;
        std::vector<TcTexture> extra_images;
        std::unique_ptr<tgfx::GraphicsHost> host = tgfx::GraphicsHost::adopt_isolated_device(
            std::make_unique<DelayedUploadDevice>());
        DelayedUploadDevice& device = static_cast<DelayedUploadDevice&>(host->device());
        RenderEngine renderer;
        EngineCore engine;
        WorldContext world;
        tc_scene_handle first = TC_SCENE_HANDLE_INVALID;

        void start(bool active = true) {
            uint8_t pixel = 1;
            REQUIRE(image.set_data({&pixel, 1, 1, 1, 1}));
            renderer.set_graphics_host(*host);
            engine.rendering_manager.set_render_engine(&renderer);
            REQUIRE(engine.begin_session());
            first = engine.scene_manager.create_scene(menu);
            REQUIRE(engine.bind_runtime_scene(first));
            world = WorldContext::from_scene(first);
            REQUIRE(engine.set_scene_load_provider([](const SceneKey&, tc_scene_handle, std::stop_token) {},
                EngineCore::SceneLoadExecution::Inline, {}, nullptr,
                [&](tc_scene_handle scene, ResourceSet& roots) -> EngineCore::SceneResourceWork {
                    if (!tc_scene_handle_eq(scene, first)) {
                        roots.add(image);
                        if (!tc_mesh_handle_is_invalid(mesh.handle)) roots.add(mesh);
                        for (const auto& extra : extra_images) roots.add(extra);
                    }
                    return {};
                }));
            if (active) {
                REQUIRE(world.transition_to(menu.identity));
                engine.tick(0);
                REQUIRE(tc_scene_handle_eq(first, world.primary_scene()));
            }
        }

        void submitted() {
            for (int i = 0; i < 5 && !device.counters.in_flight; ++i) engine.tick(0);
            REQUIRE_EQ(device.counters.in_flight, 1u);
            CHECK(world.scene_load_status().state == SceneLoadState::Loading);
            CHECK_FALSE(engine.scene_manager.has_scene(room));
            CHECK(tc_scene_handle_eq(first, world.primary_scene()));
        }
    };
}

TEST_CASE("Two texture packets share one tick's operation count and deadline without presenting") {
    Transition run;
    run.start();
    uint8_t pixels[4 * 32]{};
    REQUIRE(run.image.set_data({pixels, sizeof(pixels), 4, 32, 1}));
    REQUIRE(run.world.transition_to(room.identity));
    run.engine.tick(0);
    auto& device = run.device;
    REQUIRE_EQ(device.counters.in_flight, 2u);
    REQUIRE_EQ(device.limits.size(), 2u);
    CHECK_EQ(device.limits[0], 31u); // One allocation, then 16 + 15 strips.
    CHECK_EQ(device.limits[1], 15u);
    CHECK_EQ(device.counters.copies, 31u);
    CHECK(device.deadlines[0] == device.deadlines[1]);
    run.engine.tick(0);
    CHECK_EQ(device.counters.submissions, 2u);
    CHECK_EQ(device.publications, 0);
    device.signal = true;
    run.engine.tick(0);
    CHECK_EQ(device.counters.copies, 32u);
    CHECK_EQ(device.publications, 0);
    CHECK(tc_scene_handle_eq(run.first, run.world.primary_scene()));
    run.engine.tick(0);
    CHECK_EQ(device.publications, 1);
    CHECK_EQ(device.waits, 0);
    CHECK_EQ(device.presents, 0);
    CHECK(run.world.scene_load_status().state == SceneLoadState::Ready);
}

TEST_CASE("Remaining texture strips get the tick budget before the next allocation") {
    Transition run;
    run.start();
    uint8_t pixels[4 * 2]{};
    REQUIRE(run.image.set_data({pixels, sizeof(pixels), 4, 2, 1}));
    for (unsigned i = 0; i < 32; ++i) {
        auto image = TcTexture::adopt(tc_texture_create(nullptr));
        REQUIRE(image.set_data({pixels, sizeof(pixels), 4, 2, 1}));
        run.extra_images.push_back(std::move(image));
    }
    REQUIRE(run.world.transition_to(room.identity));
    auto& device = run.device;
    device.signal = true;
    run.engine.tick(0); // 32 allocations, each image takes two strips.
    REQUIRE_EQ(device.created_descriptions.size(), 32u);
    CHECK_EQ(device.counters.copies, 0u);
    run.engine.tick(0);
    REQUIRE_EQ(device.counters.copies, 32u);
    run.engine.tick(0); // Space for image 33, but 32 strips are ready.
    CHECK_EQ(device.publications, 16);
    CHECK_EQ(device.created_descriptions.size(), 32u);
    CHECK_EQ(device.counters.copies, 64u);
    run.engine.tick(0);
    CHECK_EQ(device.created_descriptions.size(), 33u);
    CHECK_EQ(device.counters.copies, 66u);
    run.engine.tick(0);
    CHECK_EQ(device.publications, 33);
    CHECK(run.world.scene_load_status().state == SceneLoadState::Ready);
}

TEST_CASE("A transition can join a pending image upload and must await a replacement version") {
    Transition run;
    run.start();
    REQUIRE(run.world.preload_scene(room.identity));
    run.submitted();
    REQUIRE(run.world.transition_to(room.identity));
    run.engine.tick(0);
    CHECK_EQ(run.device.publications, 0);
    CHECK(tc_scene_handle_eq(run.first, run.world.primary_scene()));
    uint8_t replacement = 2;
    REQUIRE(run.image.set_data({&replacement, 1, 1, 1, 1}));
    run.device.signal = true;
    run.engine.tick(0);
    CHECK_FALSE(run.engine.scene_manager.has_scene(room));
    run.device.signal = false;
    run.submitted();
    CHECK_EQ(run.device.counters.submissions, 2u);
    run.device.signal = true;
    run.engine.tick(0);
    CHECK(run.world.scene_load_status().state == SceneLoadState::Ready);
    CHECK(tc_scene_handle_eq(run.world.primary_scene(), run.engine.scene_manager.get_scene(room)));
    CHECK_EQ(run.device.publications, 2);
    CHECK_EQ(run.device.presents, 0);
    CHECK_EQ(run.device.waits, 0);
}

TEST_CASE("A completed preload remains inactive and is reused on the next tick") {
    Transition run;
    run.start();
    REQUIRE(run.world.preload_scene(room.identity));
    run.submitted();
    run.device.signal = true;
    run.engine.tick(0);
    auto loaded = run.engine.scene_manager.get_scene(room);
    REQUIRE(tc_scene_alive(loaded));
    CHECK(tc_scene_get_mode(loaded) == TC_SCENE_MODE_INACTIVE);
    CHECK(tc_scene_handle_eq(run.world.primary_scene(), run.first));
    REQUIRE(run.world.transition_to(room.identity));
    run.engine.tick(0);
    CHECK(tc_scene_handle_eq(run.world.primary_scene(), loaded));
    CHECK_EQ(run.device.counters.submissions, 1u);
    CHECK_EQ(run.device.created_descriptions.size(), 1u);
}

TEST_CASE("A mesh preload shares the texture budget, stays inactive and reuses section-only edits") {
    Transition run;
    run.start();
    publish_test_mesh(run.mesh);
    auto& device = run.device;
    REQUIRE(run.world.preload_scene(room.identity));
    run.engine.tick(0);
    REQUIRE_EQ(device.counters.in_flight, 2u);
    REQUIRE_EQ(device.limits.size(), 2u);
    CHECK_EQ(device.limits[0], 29u); // One image and two buffer allocations.
    CHECK_EQ(device.limits[1], 24u); // One strip and four ranges in the first slot.
    CHECK(device.deadlines[0] == device.deadlines[1]);
    CHECK_EQ(device.buffers, 2u);
    CHECK_EQ(device.mesh_publications, 0u);
    CHECK_FALSE(run.engine.scene_manager.has_scene(room));
    auto read = run.mesh.read();
    auto section = read->submeshes[0];
    section.material_slot = 3;
    REQUIRE(run.mesh.set_submeshes({section}));
    auto edited = run.mesh.read();
    REQUIRE(tc_mesh_prepare_bounds(edited.get(), nullptr, nullptr));
    device.signal = true;
    run.engine.tick(0);
    CHECK_EQ(device.publications, 1);
    CHECK_EQ(device.mesh_publications, 0u);
    CHECK_EQ(device.counters.mesh_bytes, test_mesh_bytes);
    run.engine.tick(0);
    REQUIRE(run.world.scene_load_status().state == SceneLoadState::Ready);
    CHECK_EQ(device.mesh_publications, 1u);
    auto loaded = run.engine.scene_manager.get_scene(room);
    CHECK(tc_scene_get_mode(loaded) == TC_SCENE_MODE_INACTIVE);
    CHECK(tc_scene_handle_eq(run.world.primary_scene(), run.first));
    REQUIRE(run.world.transition_to(room.identity));
    run.engine.tick(0);
    CHECK(tc_scene_handle_eq(run.world.primary_scene(), loaded));
    CHECK_EQ(device.counters.submissions, 3u);
    CHECK_EQ(device.counters.mesh_bytes, test_mesh_bytes);
    CHECK_EQ(device.buffers, 2u);
    CHECK_EQ(device.presents, 0);
    CHECK_EQ(device.waits, 0);
}

TEST_CASE("A transition joining a preload waits for a new buffer version without resending the image") {
    Transition run;
    run.start();
    publish_test_mesh(run.mesh);
    auto& device = run.device;
    REQUIRE(run.world.preload_scene(room.identity));
    run.engine.tick(0);
    REQUIRE_EQ(device.counters.in_flight, 2u);
    REQUIRE(run.world.transition_to(room.identity));
    publish_test_mesh(run.mesh);
    device.signal = true;
    run.engine.tick(0);
    run.engine.tick(0);
    REQUIRE_EQ(device.mesh_publications, 1u);
    CHECK(tc_scene_handle_eq(run.world.primary_scene(), run.first));
    CHECK_FALSE(run.engine.scene_manager.has_scene(room));
    for (int i = 0; i < 4 && run.world.scene_load_status().pending(); ++i)
        run.engine.tick(0);
    CHECK(run.world.scene_load_status().state == SceneLoadState::Ready);
    CHECK_EQ(device.mesh_publications, 2u);
    CHECK_EQ(device.buffers, 4u);
    CHECK_EQ(device.counters.mesh_bytes, 2 * test_mesh_bytes);
    CHECK_EQ(device.created_descriptions.size(), 1u);
    CHECK_EQ(device.publications, 1);
}

TEST_CASE("A direct switch with no background work leaves unstarted geometry for the first draw") {
    Transition run;
    run.start();
    publish_test_mesh(run.mesh);
    REQUIRE(run.world.transition_to(room.identity));
    run.submitted();
    run.device.signal = true;
    run.engine.tick(0);
    CHECK(run.world.scene_load_status().state == SceneLoadState::Ready);
    CHECK_EQ(run.device.buffers, 0u);
    CHECK_EQ(run.device.counters.mesh_bytes, 0u);
}

TEST_CASE("A failed mesh publication can be retried without retaining the rejected pair") {
    Transition run;
    run.start();
    publish_test_mesh(run.mesh);
    auto& device = run.device;
    device.reject_mesh = true;
    device.signal = true;
    REQUIRE(run.world.preload_scene(room.identity));
    for (int i = 0; i < 5 && run.world.scene_load_status().pending(); ++i)
        run.engine.tick(0);
    REQUIRE(run.world.scene_load_status().state == SceneLoadState::Failed);
    CHECK(tc_scene_handle_eq(run.world.primary_scene(), run.first));
    CHECK_FALSE(run.engine.scene_manager.has_scene(room));
    CHECK_EQ(device.discarded, 2u);
    CHECK_EQ(device.mesh_publications, 0u);
    device.reject_mesh = false;
    REQUIRE(run.world.preload_scene(room.identity));
    for (int i = 0; i < 5 && run.world.scene_load_status().pending(); ++i)
        run.engine.tick(0);
    CHECK(run.world.scene_load_status().state == SceneLoadState::Ready);
    CHECK_EQ(device.mesh_publications, 1u);
    CHECK_EQ(device.buffers, 4u);
    CHECK_EQ(device.created_descriptions.size(), 1u);
}

TEST_CASE("Cancellation keeps polling a mesh allocation before the first submission") {
    Transition run;
    run.start();
    publish_test_mesh(run.mesh);
    auto& device = run.device;
    device.counters.allocating = true;
    REQUIRE(run.world.preload_scene(room.identity));
    run.engine.tick(0);
    REQUIRE_EQ(device.buffers, 2u);
    REQUIRE_EQ(device.counters.in_flight, 0u);
    REQUIRE(run.engine.end_session());
    CHECK_EQ(device.discarded, 2u);
    const int before = device.polls;
    run.engine.tick(0);
    run.engine.tick(0);
    CHECK_EQ(device.polls, before + 2);
    device.signal = true;
    run.engine.tick(0);
    CHECK_FALSE(device.counters.allocating);
    run.engine.tick(0);
    CHECK_EQ(device.polls, before + 3);
    CHECK_EQ(device.counters.submissions, 0u);
    CHECK_EQ(device.mesh_publications, 0u);
    CHECK_EQ(device.waits, 0);
    CHECK_EQ(device.presents, 0);
}

TEST_CASE("Cancellation and device replacement drain mixed packets without a frame") {
    for (bool replace : {false, true}) {
        Transition run;
        run.start();
        publish_test_mesh(run.mesh);
        REQUIRE(run.world.preload_scene(room.identity));
        run.engine.tick(0);
        auto& device = run.device;
        REQUIRE_EQ(device.counters.in_flight, 2u);
        if (replace) {
            run.engine.rendering_manager.set_render_engine(nullptr);
            run.engine.tick(0);
            CHECK(run.world.scene_load_status().state == SceneLoadState::Failed);
            CHECK(tc_scene_handle_eq(run.world.primary_scene(), run.first));
        } else {
            REQUIRE(run.engine.end_session());
        }
        CHECK_EQ(device.discarded, 0u);
        device.signal = true;
        run.engine.tick(0);
        CHECK_EQ(device.discarded, 2u);
        CHECK_EQ(device.mesh_publications, 0u);
        CHECK_EQ(device.counters.in_flight, 0u);
        CHECK_EQ(device.waits, 0);
        CHECK_EQ(device.presents, 0);
    }
}

TEST_CASE("Skip, custom selection and a backend without a queue do not schedule automatic GPU work") {
    for (int mode = 0; mode < 3; ++mode) {
        Transition run;
        run.start();
        publish_test_mesh(run.mesh);
        run.device.enabled = mode != 2;
        auto policy = mode == 0 ? SceneResourcePolicy::skip() : mode == 1 ?
            SceneResourcePolicy::custom([&](tc_scene_handle) {
                ResourceSet roots;
                roots.add(run.image);
                roots.add(run.mesh);
                return roots;
            }) : SceneResourcePolicy{};
        REQUIRE(run.world.transition_to(room.identity, policy));
        run.engine.tick(0);
        CHECK(run.world.scene_load_status().state == SceneLoadState::Ready);
        CHECK(run.device.created_descriptions.empty());
        CHECK_EQ(run.device.buffers, 0u);
    }
}

TEST_CASE("Ending the session drains submitted batches without publishing or presenting") {
    Transition run;
    run.start();
    uint8_t pixels[4 * 30]{};
    REQUIRE(run.image.set_data({pixels, sizeof(pixels), 4, 30, 1}));
    REQUIRE(run.world.transition_to(room.identity));
    run.engine.tick(0);
    REQUIRE_EQ(run.device.counters.in_flight, 2u);
    REQUIRE(run.engine.end_session());
    CHECK(run.device.destroyed_textures.empty());
    run.device.signal = true;
    run.engine.tick(0);
    CHECK_EQ(run.device.counters.in_flight, 0u);
    CHECK_EQ(run.device.publications, 0);
    CHECK_EQ(run.device.destroyed_textures.size(), 1u);
    CHECK_EQ(run.device.waits, 0);
    CHECK_EQ(run.device.presents, 0);
}

TEST_CASE("Submission, poll and device replacement failures preserve the previous primary") {
    for (int mode = 0; mode < 3; ++mode) {
        Transition run;
        run.start();
        REQUIRE(run.world.transition_to(room.identity));
        if (mode == 0) {
            run.device.reject = true;
        } else {
            run.submitted();
            if (mode == 1) run.device.lost = true;
            else run.engine.rendering_manager.set_render_engine(nullptr);
        }
        run.engine.tick(0);
        CHECK(run.world.scene_load_status().state == SceneLoadState::Failed);
        CHECK(tc_scene_handle_eq(run.world.primary_scene(), run.first));
        CHECK_FALSE(run.engine.scene_manager.has_scene(room));
        CHECK_EQ(run.device.publications, 0);
    }
}

TEST_CASE("Idle uncapped loop schedules finite upload deadlines without a Present") {
    Transition run;
    run.start(false);
    run.engine.set_target_fps(0);
    int waits = 0, polls = 0;
    double now = 0;
    auto connection = run.engine.attach_loop_client(EngineLoopClient{
        .poll_events = [&] { if (++polls > 12) run.engine.stop(); },
        .should_continue = [] { return true; }, .on_shutdown = [] {},
        .plan_work = [](double) { return EngineLoopPlan{}; },
        .wait_until = [&](std::optional<double> deadline) {
            CHECK(deadline && *deadline > now && *deadline < now + 0.1);
            now = deadline.value_or(now);
            if (++waits == 2) run.device.signal = true;
        },
        .wake = [] {},
        .after_frame = [&] {
            if (run.world.scene_load_status().state == SceneLoadState::Ready) run.engine.stop();
        },
        .monotonic_time = [&] { return now; },
    });
    REQUIRE(run.world.preload_scene(room.identity));
    run.engine.run();
    CHECK(run.world.scene_load_status().state == SceneLoadState::Ready);
    CHECK_EQ(waits, 2);
    CHECK_EQ(run.device.presents, 0);
}
