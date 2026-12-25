#include "guard_main.h"

#include <atomic>
#include <chrono>
#include <cstring>
#include <thread>
#include <tgfx/tgfx_material_handle.hpp>
#include <tgfx/tgfx_mesh_handle.hpp>
#include <tgfx/tgfx_texture_handle.hpp>
#include <stdexcept>
#include <utility>
#include <cmath>
#include <vector>

#include <termin/engine/engine_core.hpp>

extern "C" {
#include <tc_profiler.h>
#include <core/tc_component.h>
}

namespace {

    termin::EngineLoopClient make_client(int& polls, int& continuation_checks, int& shutdowns) {
        return termin::EngineLoopClient{
            [&polls]() { ++polls; },
            [&continuation_checks]() {
                ++continuation_checks;
                return false;
            },
            [&shutdowns]() { ++shutdowns; },
        };
    }

    template <typename Exception, typename Callable> bool throws_as(Callable&& callable) {
        try {
            std::forward<Callable>(callable)();
        } catch (const Exception&) {
            return true;
        } catch (...) {
            return false;
        }
        return false;
    }

} // namespace

TEST_CASE("EngineCore atomically attaches and runs one complete loop client") {
    termin::EngineCore engine;
    engine.set_target_fps(0.0);
    int polls = 0;
    int continuation_checks = 0;
    int shutdowns = 0;

    auto connection = engine.attach_loop_client(make_client(polls, continuation_checks, shutdowns));
    REQUIRE(connection.connected());

    engine.run();

    CHECK_EQ(polls, 1);
    CHECK_EQ(continuation_checks, 1);
    CHECK_EQ(shutdowns, 1);
    CHECK_FALSE(engine.is_running());
    CHECK(connection.connected());
}

TEST_CASE("Stopping during poll cancels the frame and reserves run until shutdown returns") {
    termin::EngineCore engine;
    int polls = 0, checks = 0, frames = 0, completions = 0, shutdowns = 0;
    auto connection = engine.attach_loop_client(termin::EngineLoopClient{
        .poll_events = [&] {
            if (++polls != 1) return;
            engine.stop();
            CHECK_FALSE(engine.is_running());
            CHECK(throws_as<std::logic_error>([&] { engine.run(); }));
            CHECK_FALSE(engine.shutdown());
        },
        .should_continue = [&] { ++checks; return polls == 1; },
        .on_shutdown = [&] {
            if (++shutdowns == 1)
                CHECK(throws_as<std::logic_error>([&] { engine.run(); }));
        },
        .before_frame = [&](double) { ++frames; },
        .after_frame = [&] { ++frames; },
    });
    auto completion = engine.attach_frame_completion_callback([&] { ++completions; });
    engine.run();
    CHECK_EQ(polls, 1);
    CHECK_EQ(checks, 0);
    CHECK_EQ(frames, 0);
    CHECK_EQ(completions, 0);
    CHECK_EQ(shutdowns, 1);
    engine.run();
    CHECK_EQ(polls, 2);
    CHECK_EQ(checks, 1);
    CHECK_EQ(shutdowns, 2);
}

TEST_CASE("Stopping or detaching wakes the frame limiter from another thread") {
    using namespace std::chrono_literals;
    for (bool detach : {false, true}) {
        termin::EngineCore engine;
        engine.set_target_fps(0.5);
        std::jthread producer;
        int frames = 0, completions = 0, shutdowns = 0;
        termin::EngineLoopClientConnection connection;
        connection = engine.attach_loop_client(termin::EngineLoopClient{
            .poll_events = [] {},
            .should_continue = [&] { return frames == 0; },
            .on_shutdown = [&] { ++shutdowns; },
            .after_frame = [&] { ++frames; },
            .wait_for_presentation = [&] {
                producer = std::jthread([&] {
                    // Interrupt a two-second frame interval after the host
                    // has returned from presentation, well before its deadline.
                    std::this_thread::sleep_for(30ms);
                    if (detach) connection.detach();
                    else engine.stop();
                });
                return termin::EngineFrameFeedback{};
            },
        });
        auto completion = engine.attach_frame_completion_callback([&] { ++completions; });
        const auto start = std::chrono::steady_clock::now();
        engine.run();
        REQUIRE(producer.joinable());
        producer.join();
        CHECK(std::chrono::steady_clock::now() - start < 1s);
        CHECK_EQ(connection.connected(), !detach);
        CHECK_EQ(frames, 1);
        CHECK_EQ(completions, 1);
        CHECK_EQ(shutdowns, 1);
    }
}

TEST_CASE("Frame-driven loop reports dt and releases a failed client for reuse") {
    termin::EngineCore engine;
    int shutdowns = 0;
    int frames = 0;
    auto connection = engine.attach_loop_client(termin::EngineLoopClient{
        .poll_events = [] {},
        .should_continue = [&] { return frames == 0; },
        .on_shutdown = [&] { ++shutdowns; },
        .before_frame = [&](double dt) {
            CHECK(dt >= 0.0);
            ++frames;
            throw std::runtime_error("test frame failure");
        },
    });
    CHECK(throws_as<std::runtime_error>([&] { engine.run(); }));
    CHECK_FALSE(engine.is_running());
    CHECK_EQ(shutdowns, 1);
    engine.run();
    CHECK_EQ(shutdowns, 2);
    CHECK_EQ(frames, 1);
}

TEST_CASE("Frame-driven presentation observes the tick result and preserves scene callbacks") {
    termin::EngineCore engine;
    engine.set_target_fps(0);
    int renders = 0, presentations = 0, frames = 0;
    engine.scene_manager.set_on_after_render([&] { ++renders; });
    auto connection = engine.attach_loop_client(termin::EngineLoopClient{
        .poll_events = [] {},
        .should_continue = [&] { return frames < 2; },
        .on_shutdown = [] {},
        .before_frame = [&](double) { if (++frames == 1) engine.scene_manager.request_render(); },
        .after_frame = [&] {
            if (engine.last_frame_rendered()) ++presentations;
            CHECK_EQ(presentations, renders);
        },
    });
    engine.run();
    CHECK_EQ(presentations, 1);
    CHECK_EQ(frames, 2);
}

TEST_CASE("Frame-driven presentation waits between frames and discards time spent suspended") {
    termin::EngineCore engine;
    engine.set_target_fps(0);
    int frames = 0, waits = 0;
    auto connection = engine.attach_loop_client(termin::EngineLoopClient{
        .poll_events = [] {},
        .should_continue = [&] { return frames < 2; },
        .on_shutdown = [] {},
        .before_frame = [&](double dt) {
            CHECK_EQ(dt, 0.0);
            CHECK_EQ(frames, waits);
        },
        .after_frame = [&] { ++frames; },
        .wait_for_presentation = [&] {
            ++waits;
            CHECK_EQ(frames, waits);
            return termin::EngineFrameFeedback{.resumed = true};
        },
    });
    engine.run();
    CHECK_EQ(waits, 2);
}

TEST_CASE("EngineCore rejects incomplete loop clients without changing its connection") {
    termin::EngineCore engine;
    int polls = 0;
    int continuation_checks = 0;
    int shutdowns = 0;
    auto connection = engine.attach_loop_client(make_client(polls, continuation_checks, shutdowns));

    termin::EngineLoopClient incomplete;
    incomplete.poll_events = []() {
    };
    incomplete.should_continue = []() {
        return false;
    };
    CHECK(throws_as<std::invalid_argument>([&]() {
        auto rejected = engine.attach_loop_client(std::move(incomplete));
        (void)rejected;
    }));
    CHECK(connection.connected());
}

TEST_CASE("EngineCore refuses to run without an attached loop client") {
    termin::EngineCore engine;

    CHECK(throws_as<std::logic_error>([&]() { engine.run(); }));
    CHECK_FALSE(engine.is_running());
}

TEST_CASE("EngineCore refuses a second client without replacing the first") {
    termin::EngineCore engine;
    int first_polls = 0;
    int first_checks = 0;
    int first_shutdowns = 0;
    int second_polls = 0;
    int second_checks = 0;
    int second_shutdowns = 0;
    auto first = engine.attach_loop_client(make_client(first_polls, first_checks, first_shutdowns));

    CHECK(throws_as<std::logic_error>([&]() {
        auto rejected = engine.attach_loop_client(make_client(second_polls, second_checks, second_shutdowns));
        (void)rejected;
    }));
    REQUIRE(first.connected());

    engine.set_target_fps(0.0);
    engine.run();
    CHECK_EQ(first_polls, 1);
    CHECK_EQ(first_shutdowns, 1);
    CHECK_EQ(second_polls, 0);
    CHECK_EQ(second_shutdowns, 0);
}

TEST_CASE("Detaching a connection removes the whole client and permits replacement") {
    termin::EngineCore engine;
    int polls = 0;
    int checks = 0;
    int shutdowns = 0;
    auto first = engine.attach_loop_client(make_client(polls, checks, shutdowns));

    first.detach();
    CHECK_FALSE(first.connected());

    auto replacement = engine.attach_loop_client(make_client(polls, checks, shutdowns));
    CHECK(replacement.connected());
}

TEST_CASE("A connection is harmless after its EngineCore has been destroyed") {
    termin::EngineLoopClientConnection connection;
    int polls = 0;
    int checks = 0;
    int shutdowns = 0;
    {
        termin::EngineCore engine;
        connection = engine.attach_loop_client(make_client(polls, checks, shutdowns));
        REQUIRE(connection.connected());
    }

    CHECK_FALSE(connection.connected());
    connection.detach();
    CHECK_FALSE(connection.connected());
}

TEST_CASE("EngineCore invokes frame completion callbacks after profiler frames close") {
    termin::EngineCore engine;
    engine.set_target_fps(0.0);
    int polls = 0;
    int checks = 0;
    int shutdowns = 0;
    int completions = 0;
    bool callback_saw_open_frame = false;

    auto loop = engine.attach_loop_client(termin::EngineLoopClient{
        [&polls]() { ++polls; },
        [&checks]() { return ++checks < 3; },
        [&shutdowns]() { ++shutdowns; },
    });
    auto completion = engine.attach_frame_completion_callback([&]() {
        ++completions;
        callback_saw_open_frame = callback_saw_open_frame || tc_profiler_current_frame() != nullptr;
    });

    engine.run();

    CHECK_EQ(polls, 3);
    CHECK_EQ(completions, 2);
    CHECK_FALSE(callback_saw_open_frame);
    CHECK_EQ(shutdowns, 1);
    CHECK(loop.connected());
    CHECK(completion.connected());
}

TEST_CASE("EngineCore owns only one detachable frame completion callback") {
    termin::EngineCore engine;
    auto first = engine.attach_frame_completion_callback([]() {});
    CHECK(first.connected());
    CHECK(throws_as<std::logic_error>([&]() {
        auto rejected = engine.attach_frame_completion_callback([]() {});
        (void)rejected;
    }));

    first.detach();
    CHECK_FALSE(first.connected());
    auto replacement = engine.attach_frame_completion_callback([]() {});
    CHECK(replacement.connected());
}

TEST_CASE("Planned loop sleeps indefinitely when idle and services wakes without frames") {
    termin::EngineCore engine;
    engine.set_target_fps(0);
    double now = 0;
    int polls = 0, waits = 0, frames = 0, shutdowns = 0;
    bool request_frame = false;
    bool service_has_frame = false;
    auto connection = engine.attach_loop_client(termin::EngineLoopClient{
        .poll_events = [&]() { ++polls; service_has_frame |= tc_profiler_current_frame() != nullptr; },
        .should_continue = []() { return true; },
        .on_shutdown = [&]() { ++shutdowns; },
        .plan_work = [&](double) { return termin::EngineLoopPlan{.frame_requested = request_frame}; },
        .wait_until = [&](std::optional<double> deadline) {
            CHECK_FALSE(deadline.has_value());
            ++waits;
            if (waits == 1) { now = 60; request_frame = true; }
            else engine.stop();
        },
        .wake = []() {},
        .before_frame = [&](double dt) { CHECK_EQ(dt, 0.0); ++frames; },
        .after_frame = [&]() { CHECK_FALSE(engine.last_frame_rendered()); request_frame = false; },
        .monotonic_time = [&]() { return now; },
    });
    engine.run();
    CHECK_EQ(waits, 2);
    CHECK_EQ(frames, 1);
    CHECK_EQ(polls, 3);
    CHECK_EQ(shutdowns, 1);
    CHECK_FALSE(service_has_frame);
}

TEST_CASE("Service wakes do not bypass the requested frame cap") {
    termin::EngineCore engine;
    engine.set_target_fps(10);
    double now = 0;
    int waits = 0, frames = 0;
    auto connection = engine.attach_loop_client(termin::EngineLoopClient{
        .poll_events = []() {}, .should_continue = []() { return true; }, .on_shutdown = []() {},
        .plan_work = [](double) { return termin::EngineLoopPlan{.continuous_update = true}; },
        .wait_until = [&](std::optional<double> deadline) {
            REQUIRE(deadline.has_value());
            CHECK_EQ(*deadline, 0.1);
            now = ++waits == 1 ? 0.04 : *deadline;
        },
        .wake = []() {},
        .before_frame = [&](double dt) {
            if (++frames == 1) CHECK_EQ(dt, 0.0);
            else { CHECK_EQ(dt, 0.1); engine.stop(); }
        },
        .monotonic_time = [&]() { return now; },
    });
    engine.run();
    CHECK_EQ(waits, 2);
    CHECK_EQ(frames, 2);
}

TEST_CASE("Bounded service backlog is drained without manufacturing frames") {
    termin::EngineCore engine;
    int polls = 0, frames = 0, waits = 0;
    auto connection = engine.attach_loop_client(termin::EngineLoopClient{
        .poll_events = [&]() { ++polls; }, .should_continue = []() { return true; }, .on_shutdown = []() {},
        .plan_work = [&](double) { return termin::EngineLoopPlan{.immediate_work = polls < 3}; },
        .wait_until = [&](std::optional<double> deadline) { CHECK_FALSE(deadline); ++waits; engine.stop(); },
        .wake = []() {}, .before_frame = [&](double) { ++frames; },
    });
    engine.run();
    CHECK_EQ(polls, 3);
    CHECK_EQ(waits, 1);
    CHECK_EQ(frames, 0);
}

TEST_CASE("Planned loop uses earliest service deadline and stop wakes its host") {
    termin::EngineCore engine;
    double now = 0;
    int waits = 0, wakes = 0;
    auto connection = engine.attach_loop_client(termin::EngineLoopClient{
        .poll_events = []() {}, .should_continue = []() { return true; }, .on_shutdown = []() {},
        .plan_work = [](double) { return termin::EngineLoopPlan{.next_deadline = 12.0}; },
        .wait_until = [&](std::optional<double> deadline) {
            REQUIRE(deadline.has_value()); CHECK_EQ(*deadline, 12.0); ++waits; engine.stop();
        },
        .wake = [&]() { ++wakes; }, .monotonic_time = [&]() { return now; },
    });
    engine.run();
    CHECK_EQ(waits, 1);
    CHECK_EQ(wakes, 1);
    CHECK_FALSE(engine.is_running());
}

TEST_CASE("Partial planning contract is rejected") {
    termin::EngineCore engine;
    termin::EngineLoopClient client{[]() {}, []() { return true; }, []() {}};
    client.plan_work = [](double) { return termin::EngineLoopPlan{}; };
    CHECK(throws_as<std::invalid_argument>([&]() { auto connection = engine.attach_loop_client(client); }));
}

TEST_CASE("Scene simulation excludes idle time but preserves active elapsed time") {
    termin::EngineCore engine;
    engine.set_target_fps(10);
    const auto scene = engine.scene_manager.create_scene(termin::SceneKey("clock", termin::SceneRole::Authoring));
    tc_scene_set_mode(scene, TC_SCENE_MODE_STOP);
    tc_scene_set_fixed_timestep(scene, 0.05);
    struct Counters { std::vector<float> deltas; int fixed = 0; } counters;
    tc_component_vtable vtable{};
    vtable.update = [](tc_component* component, float dt) {
        static_cast<Counters*>(component->body)->deltas.push_back(dt);
    };
    vtable.fixed_update = [](tc_component* component, float) { ++static_cast<Counters*>(component->body)->fixed; };
    tc_component component;
    tc_component_init(&component, &vtable);
    component.body = &counters;
    component._started = true;
    tc_scene_register_component(scene, &component);
    double now = 0;
    int sleeps = 0, polls = 0;
    auto connection = engine.attach_loop_client(termin::EngineLoopClient{
        .poll_events = [&]() { if (++polls > 20) engine.stop(); },
        .should_continue = []() { return true; }, .on_shutdown = []() {},
        .plan_work = [](double) { return termin::EngineLoopPlan{}; },
        .wait_until = [&](std::optional<double> deadline) {
            if (deadline) now = *deadline;
            else {
                now = ++sleeps == 1 ? 60 : 180;
                tc_component_set_active_in_editor(&component, true);
            }
        },
        .wake = []() {},
        .after_frame = [&]() {
            if (counters.deltas.size() == 2) tc_component_set_active_in_editor(&component, false);
            if (counters.deltas.size() == 3) engine.stop();
        },
        .monotonic_time = [&]() { return now; },
    });
    engine.run();
    REQUIRE_EQ(counters.deltas.size(), 3u);
    CHECK_EQ(counters.deltas[0], 0.0f);
    CHECK(std::abs(counters.deltas[1] - 0.1f) < 0.00001f);
    CHECK_EQ(counters.deltas[2], 0.0f);
    CHECK(counters.fixed <= 2);
    CHECK_EQ(sleeps, 2);
    tc_scene_unregister_component(scene, &component);
}

TEST_CASE("A scene invalidated by before_frame is processed in that frame") {
    termin::EngineCore engine;
    engine.set_target_fps(0);
    int rendered = 0, frames = 0;
    engine.scene_manager.set_on_after_render([&]() { ++rendered; });
    auto connection = engine.attach_loop_client(termin::EngineLoopClient{
        .poll_events = []() {}, .should_continue = []() { return true; }, .on_shutdown = []() {},
        .plan_work = [](double) { return termin::EngineLoopPlan{.frame_requested = true}; },
        .wait_until = [&](std::optional<double>) { engine.stop(); }, .wake = []() {},
        .before_frame = [&](double) { ++frames; engine.scene_manager.request_render(); },
        .after_frame = [&]() { CHECK(engine.last_frame_rendered()); engine.stop(); },
    });
    engine.run();
    CHECK_EQ(frames, 1);
    CHECK_EQ(rendered, 1);
}

TEST_CASE("A service timer preempts frame waiting without creating an early frame") {
    termin::EngineCore engine;
    engine.set_target_fps(10);
    double now = 0;
    int frames = 0, waits = 0;
    bool timer_pending = true;
    auto connection = engine.attach_loop_client(termin::EngineLoopClient{
        .poll_events = [&]() { if (now >= 0.04) timer_pending = false; },
        .should_continue = []() { return true; }, .on_shutdown = []() {},
        .plan_work = [&](double) {
            return termin::EngineLoopPlan{.continuous_update = true,
                .next_deadline = timer_pending ? std::optional<double>(0.04) : std::nullopt};
        },
        .wait_until = [&](std::optional<double> deadline) {
            REQUIRE(deadline.has_value());
            CHECK_EQ(*deadline, ++waits == 1 ? 0.04 : 0.1);
            now = *deadline;
        }, .wake = []() {},
        .before_frame = [&](double) { if (++frames == 2) engine.stop(); },
        .monotonic_time = [&]() { return now; },
    });
    engine.run();
    CHECK_EQ(frames, 2);
    CHECK_EQ(waits, 2);
}

namespace {
    enum class Cold { Mesh, Material, Texture, SharedTexture };

    // Hold the submitted job until the host actually goes to sleep. Warm
    // dependencies use the same providers through a synchronous ensure.
    struct FrameResources {
        tc_resource_load_job* queued = nullptr;
        int submissions = 0;
        bool fail = false;
        tc_mesh_handle mesh;
        tc_texture_handle texture;
        tc_material_handle first, second;
        uint64_t mesh_token, material_token, texture_token;

        static bool submit(tc_resource_load_job* job, void* user) {
            auto& self = *static_cast<FrameResources*>(user);
            ++self.submissions;
            if (self.queued) return false;
            self.queued = job;
            return true;
        }

        FrameResources() {
            tc_mesh_init();
            tc_shader_init();
            tc_texture_init();
            tc_material_init();
            mesh = tc_mesh_declare("frame-mesh", "triangle");
            texture = tc_texture_declare("frame-tex", "albedo");
            first = tc_material_declare("frame-first", nullptr);
            second = tc_material_declare("frame-second", nullptr);
            mesh_token = tc_mesh_register_loader({
                [](const tc_resource_load_context*, tc_mesh_data_builder* builder, void* user) {
                    const auto layout = tc_vertex_layout_pos();
                    if (static_cast<FrameResources*>(user)->fail ||
                        !tc_mesh_data_builder_allocate(builder, 3, &layout, 3, 0))
                        return false;
                    const float triangle[] = {0, 0, 0, 1, 0, 0, 0, 1, 0};
                    std::memcpy(builder->vertices, triangle, sizeof(triangle));
                    builder->indices[0] = 0;
                    builder->indices[1] = 1;
                    builder->indices[2] = 2;
                    return true;
                }, submit, nullptr, this});
            tc_resource_load_provider material{};
            material.user = this;
            material.submit = submit;
            material.prepare = [](const tc_resource_load_context* context, void* user) -> void* {
                auto* draft = tc_material_edit_empty(context->handle, 0);
                if (!draft) return nullptr;
                if (!tc_material_add_phase(draft, tc_shader_handle_invalid(), "opaque", 0) ||
                    !tc_material_set_texture(draft, "albedo", static_cast<FrameResources*>(user)->texture)) {
                    tc_material_edit_discard(draft);
                    return nullptr;
                }
                return draft;
            };
            material.discard = [](void* draft, void*) { tc_material_edit_discard(static_cast<tc_material*>(draft)); };
            material.commit = [](const tc_resource_load_context*, void* draft, void*) {
                return tc_material_edit_commit(static_cast<tc_material*>(draft));
            };
            material_token = tc_material_register_loader(material);
            tc_resource_load_provider pixels{};
            pixels.user = this;
            pixels.submit = submit;
            pixels.prepare = [](const tc_resource_load_context*, void*) -> void* {
                return new uint8_t[3]{7, 8, 9};
            };
            pixels.discard = [](void* data, void*) { delete[] static_cast<uint8_t*>(data); };
            pixels.commit = [](const tc_resource_load_context* context, void* data, void*) {
                tc_texture_desc desc{};
                desc.pixels = {data, 3, 1, 1, 3};
                desc.sampler = tc_sampler_desc_default();
                if (!tc_texture_publish(context->handle, 0, &desc)) return false;
                delete[] static_cast<uint8_t*>(data);
                return true;
            };
            texture_token = tc_texture_register_loader(pixels);
        }

        ~FrameResources() {
            if (queued) tc_resource_load_cancel(queued);
            tc_material_release(first);
            tc_material_release(second);
            tc_texture_release_handle(texture);
            tc_mesh_release(mesh);
            tc_material_shutdown();
            tc_texture_shutdown();
            tc_shader_shutdown();
            tc_mesh_shutdown();
        }

        bool ready(tc_material_handle handle) const {
            auto geometry = termin::TcMeshRead::for_frame(mesh);
            if (!geometry || geometry->index_count != 3) return false;
            auto material = termin::TcMaterialRead::read_for_frame(handle);
            if (!material || material->phase_count != 1) return false;
            const auto* binding = tc_material_phase_find_texture(material.get_phase(0), "albedo");
            if (!binding || !tc_texture_handle_eq(binding->texture, texture)) return false;
            auto image = termin::TcTextureRead::read_for_frame(binding->texture);
            return image && image->data && static_cast<const uint8_t*>(image->data)[0] == 7;
        }
    };
} // namespace

TEST_CASE("A cold frame dependency wakes the sleeping owner once and invalidates all outputs") {
    for (Cold cold : {Cold::Mesh, Cold::Material, Cold::Texture, Cold::SharedTexture}) {
        FrameResources resources;
        REQUIRE(resources.mesh_token && resources.material_token && resources.texture_token);
        if (cold != Cold::Mesh) REQUIRE(tc_mesh_ensure_loaded(resources.mesh));
        if (cold != Cold::Material) REQUIRE(tc_material_ensure_loaded(resources.first));
        if (cold == Cold::SharedTexture) REQUIRE(tc_material_ensure_loaded(resources.second));
        if (cold == Cold::Mesh || cold == Cold::Material) REQUIRE(tc_texture_ensure_loaded(resources.texture));
        termin::EngineCore engine;
        engine.set_target_fps(0);
        int renders = 0, waits = 0, polls = 0;
        std::atomic<int> wakes{0};
        engine.scene_manager.set_on_after_render([&] {
            ++renders;
            CHECK_EQ(engine.scene_manager.render_all_requested_this_tick(), renders == 2);
            CHECK_EQ(resources.ready(resources.first), renders == 2);
            const auto other = cold == Cold::SharedTexture ? resources.second : resources.first;
            CHECK_EQ(resources.ready(other), renders == 2);
        });
        engine.scene_manager.request_frame();
        auto connection = engine.attach_loop_client(termin::EngineLoopClient{
            .poll_events = [&] { if (++polls > 6) engine.stop(); },
            .should_continue = [] { return true; }, .on_shutdown = [] {},
            .plan_work = [](double) { return termin::EngineLoopPlan{}; },
            .wait_until = [&](std::optional<double> deadline) {
                CHECK_FALSE(deadline.has_value());
                if (++waits > 1) {
                    engine.stop();
                    return;
                }
                REQUIRE(renders == 1);
                REQUIRE(resources.queued);
                wakes = 0;
                std::thread(tc_resource_load_run, std::exchange(resources.queued, nullptr)).join();
                CHECK_EQ(wakes.load(), 1);
            },
            .wake = [&] { ++wakes; },
        });
        engine.run();
        CHECK_EQ(resources.submissions, 1);
        CHECK_EQ(renders, 2);
        CHECK_EQ(waits, 2);
    }
}

TEST_CASE("A frame does not subscribe to another thread's demand reads") {
    FrameResources resources;
    termin::EngineCore engine;
    engine.scene_manager.set_on_after_render([&] {
        std::thread([&] { tc_mesh_read_release(tc_mesh_read_for_frame(resources.mesh)); }).join();
    });
    engine.scene_manager.request_frame();
    REQUIRE(engine.tick_and_render(0));
    REQUIRE(resources.queued);
    tc_resource_load_run(std::exchange(resources.queued, nullptr));
    CHECK_FALSE(engine.tick_and_render(0));
}

TEST_CASE("Failed and cancelled frame loads leave the owner idle and late publication is safe") {
    enum class Result { Failed, Cancelled, AfterSession, AfterDestruction };
    for (Result result : {Result::Failed, Result::Cancelled, Result::AfterSession, Result::AfterDestruction}) {
        FrameResources resources;
        resources.fail = result == Result::Failed;
        std::atomic<int> wakes{0};
        {
            termin::EngineCore engine;
            int polls = 0, checks = 0, shutdowns = 0;
            auto client = make_client(polls, checks, shutdowns);
            client.plan_work = [](double) { return termin::EngineLoopPlan{}; };
            client.wait_until = [](std::optional<double>) {};
            client.wake = [&] { ++wakes; };
            auto connection = engine.attach_loop_client(std::move(client));
            if (result == Result::AfterSession) REQUIRE(engine.begin_session());
            engine.scene_manager.set_on_after_render([&] { CHECK_FALSE(resources.ready(resources.first)); });
            engine.scene_manager.request_frame();
            REQUIRE(engine.tick_and_render(0));
            REQUIRE(resources.queued);
            if (result != Result::AfterDestruction) {
                if (result == Result::AfterSession) {
                    REQUIRE(engine.end_session());
                    REQUIRE(engine.begin_session());
                }
                wakes = 0;
                auto* job = std::exchange(resources.queued, nullptr);
                if (result == Result::Cancelled) tc_resource_load_cancel(job);
                else tc_resource_load_run(job);
                CHECK_EQ(wakes.load(), 0);
                CHECK_FALSE(engine.tick_and_render(0));
            }
        }
        if (result == Result::AfterDestruction) {
            wakes = 0;
            std::thread(tc_resource_load_run, std::exchange(resources.queued, nullptr)).join();
            CHECK_EQ(wakes.load(), 0);
        }
    }
}

GUARD_TEST_MAIN();
