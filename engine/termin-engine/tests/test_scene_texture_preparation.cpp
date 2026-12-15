#include "guard_main.h"
#include "texture_test_device.hpp"

#include <termin/engine/engine_core.hpp>
#include <termin/engine/scene_resources.hpp>
#include <termin/render/render_engine.hpp>
#include <tgfx2/graphics_host.hpp>
#include <tgfx2/tc_dependency_retirements.hpp>
#include <tgfx2/tc_upload_queue.hpp>

namespace {
    using namespace termin;
    const SceneKey menu{"menu", SceneRole::Runtime};
    const SceneKey room{"room", SceneRole::Runtime};

    struct DelayedDevice final : TextureTestDevice, tgfx::ITcUploadQueue {
        tgfx::TcTextureCache cache;
        tgfx::TcDependencyRetirements retirements;
        // Tiny slots let a small test image exercise multiple packets.
        tgfx::TcTextureUploadBatch first{*this, 64, 4, 4}, second{*this, 64, 4, 4};
        tgfx::TcUploadStats counters;
        std::vector<size_t> limits;
        std::vector<Clock::time_point> deadlines;
        bool enabled = true, signal = false, reject = false, lost = false;
        int publications = 0, polls = 0, presents = 0, waits = 0;

        ~DelayedDevice() override { cache.clear(*this); }
        ITcUploadQueue* upload_queue() override { return enabled ? this : nullptr; }
        void wait_idle() override { ++waits; }
        void present() override { ++presents; }

        tgfx::TcTextureTransfer begin(const tc_texture* source) override {
            return cache.begin_upload(*this, source);
        }
        tgfx::TcMeshTransfer begin(const tc_mesh*) override {
            throw std::logic_error("unexpected mesh in texture preparation");
        }
        tgfx::TcMeshBufferCache::Buffers publish(tgfx::TcMeshTransfer&) override {
            throw std::logic_error("unexpected mesh publication");
        }
        Result submit(std::span<tgfx::TcTextureTransfer> transfers, std::span<tgfx::TcMeshTransfer> meshes,
                      size_t limit, Clock::time_point deadline) override {
            CHECK(meshes.empty());
            CHECK(deadline != Clock::time_point::max());
            CHECK(limit <= 32);
            if (reject) return Result::Failed;
            if (counters.in_flight == 2) return Result::Busy;
            limits.push_back(limit);
            deadlines.push_back(deadline);
            auto& batch = counters.in_flight ? second : first;
            for (auto& transfer : transfers) {
                while (transfer.status() == tgfx::TcTextureTransferStatus::Recording && batch.count() < limit) {
                    const auto result = batch.append(transfer);
                    if (result == tgfx::TcTextureUploadBatch::Result::Failed) return Result::Failed;
                    if (result == tgfx::TcTextureUploadBatch::Result::Full) break;
                }
                if (transfer.status() == tgfx::TcTextureTransferStatus::Recording) break;
            }
            if (!batch.count()) return Result::Idle;
            ++counters.submissions;
            ++counters.in_flight;
            counters.copies += batch.count();
            return Result::Submitted;
        }
        void poll() override {
            ++polls;
            if (lost) throw std::runtime_error("controlled device failure");
            if (signal && counters.in_flight) {
                first.finish(true);
                second.finish(true);
                counters.in_flight = 0;
            }
        }
        tgfx::TextureHandle publish(tgfx::TcTextureTransfer& transfer) override {
            ++publications;
            return cache.publish(retirements, transfer);
        }
        tgfx::TcUploadStats stats() const override { return counters; }
    };

    struct TextureRegistry {
        TextureRegistry() { tc_texture_init(); }
        ~TextureRegistry() { tc_texture_shutdown(); }
    };

    struct Transition {
        TextureRegistry registry;
        TcTexture image = TcTexture::adopt(tc_texture_create(nullptr));
        std::vector<TcTexture> extra_images;
        std::unique_ptr<tgfx::GraphicsHost> host = tgfx::GraphicsHost::adopt_isolated_device(
            std::make_unique<DelayedDevice>());
        DelayedDevice& device = static_cast<DelayedDevice&>(host->device());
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

TEST_CASE("Skip, custom selection and a backend without a queue do not schedule automatic GPU work") {
    for (int mode = 0; mode < 3; ++mode) {
        Transition run;
        run.start();
        run.device.enabled = mode != 2;
        auto policy = mode == 0 ? SceneResourcePolicy::skip() : mode == 1 ?
            SceneResourcePolicy::custom([&](tc_scene_handle) {
                ResourceSet roots;
                roots.add(run.image);
                return roots;
            }) : SceneResourcePolicy{};
        REQUIRE(run.world.transition_to(room.identity, policy));
        run.engine.tick(0);
        CHECK(run.world.scene_load_status().state == SceneLoadState::Ready);
        CHECK(run.device.created_descriptions.empty());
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
