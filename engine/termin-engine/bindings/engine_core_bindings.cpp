// engine_core_bindings.cpp - Python bindings for EngineCore
#include <nanobind/nanobind.h>
#include <nanobind/stl/function.h>
#include <nanobind/stl/optional.h>
#include <nanobind/stl/string.h>
#include <nanobind/stl/vector.h>

#include <stdexcept>

#include <utility>

#include "termin/engine/engine_core.hpp"
#include <termin/tc_scene.hpp>
#include <termin/engine/scene_resources.hpp>

namespace nb = nanobind;

namespace termin {

    namespace {
        using Populate = std::function<void(std::string, TcSceneRef, std::function<bool()>)>;

        void join_scene_worker(std::jthread& worker) {
            // The provider may still need Python to return. Scene destruction,
            // callbacks and disposal of the provider all require the caller's
            // interpreter state again after this wait.
            if (PyThreadState_GetUnchecked()) {
                nb::gil_scoped_release release;
                worker.join();
            } else {
                worker.join();
            }
        }

        // Each callable crossing the worker boundary owns one reference.
        // Translate Python errors while still attached to that interpreter.
        using Callback = std::shared_ptr<nb::callable>;
        Callback retain_callback(nb::handle value) {
            if (!PyCallable_Check(value.ptr())) throw std::invalid_argument("Expected a callable");
            return Callback(new nb::callable(nb::borrow<nb::callable>(value)), [](nb::callable* item) {
                nb::gil_scoped_acquire gil;
                delete item;
            });
        }

        template<class F>
        auto with_python(F&& call) {
            nb::gil_scoped_acquire gil;
            try {
                return call();
            } catch (const nb::python_error& error) {
                // Destroy Python exception state on the calling interpreter thread.
                throw std::runtime_error(error.what());
            }
        }

        EngineCore::SceneResourceWork scene_work(nb::handle work) {
            if (work.is_none()) return {};
            return [prepare = retain_callback(work)](std::stop_token stop) {
                return with_python([&]() -> EngineCore::ScenePublication {
                    auto result = (*prepare)(std::function<bool()>([stop] { return stop.stop_requested(); }));
                    if (stop.stop_requested()) return {};
                    return [publish = retain_callback(result)] {
                        with_python([&] { (*publish)(); });
                    };
                });
            };
        }

        EngineCore::SceneResourcePlanner scene_planner(nb::handle planner) {
            if (planner.is_none()) return {};
            return [plan = retain_callback(planner)](tc_scene_handle scene, ResourceSet& roots) {
                return with_python([&] {
                    // The callback owns its additions. Never expose a view of
                    // the caller's stack-based ResourceSet to Python.
                    auto additions = nb::cast(ResourceSet{});
                    auto work = (*plan)(TcSceneRef(scene), additions);
                    const auto& set = nb::cast<const ResourceSet&>(additions);
                    for (size_t i = 0; i < set.size(); ++i)
                        if (!tc_resource_set_add(roots.get(), set.at(i)))
                            throw std::runtime_error("Cannot retain project resource");
                    return scene_work(work);
                });
            };
        }

        EngineCore::SceneLoadProvider scene_provider(Populate callback) {
            if (!callback) return {};
            return [callback = std::move(callback)](const SceneKey& key, tc_scene_handle scene, std::stop_token stop) {
                with_python([&] {
                    callback(key.identity, TcSceneRef(scene), [stop] { return stop.stop_requested(); });
                });
            };
        }
    }

    void bind_engine_core(nb::module_& m) {
        m.def(
            "_borrow_engine_core",
            [](nb::handle capsule) -> EngineCore* {
                constexpr const char* capsule_name = "termin.EngineCore.borrowed";
                if (!PyCapsule_IsValid(capsule.ptr(), capsule_name)) {
                    throw nb::type_error("expected a borrowed EngineCore host capsule");
                }
                return static_cast<EngineCore*>(PyCapsule_GetPointer(capsule.ptr(), capsule_name));
            },
            nb::arg("capsule"),
            nb::rv_policy::reference,
            "Convert an explicit C++ host capsule into a borrowed EngineCore reference.");

        nb::class_<EngineLoopPlan>(m, "EngineLoopPlan")
            .def(nb::init<bool, bool, bool, std::optional<double>>(),
                 nb::arg("immediate_work") = false,
                 nb::arg("frame_requested") = false,
                 nb::arg("continuous_update") = false,
                 nb::arg("next_deadline") = nb::none())
            .def_rw("immediate_work", &EngineLoopPlan::immediate_work)
            .def_rw("frame_requested", &EngineLoopPlan::frame_requested)
            .def_rw("continuous_update", &EngineLoopPlan::continuous_update)
            .def_rw("next_deadline", &EngineLoopPlan::next_deadline);

        nb::class_<EngineLoopClient>(m, "EngineLoopClient")
            .def(nb::init<>(), "Create an incomplete loop client for explicit population.")
            .def(nb::init<std::function<void()>, std::function<bool()>, std::function<void()>,
                          std::function<EngineLoopPlan(double)>, std::function<void(std::optional<double>)>,
                          std::function<void()>, std::function<void(double)>, std::function<void()>,
                          std::function<double()>>(),
                 nb::arg("poll_events"),
                 nb::arg("should_continue"),
                 nb::arg("on_shutdown"),
                 nb::arg("plan_work") = nb::none(),
                 nb::arg("wait_until") = nb::none(),
                 nb::arg("wake") = nb::none(),
                 nb::arg("before_frame") = nb::none(),
                 nb::arg("after_frame") = nb::none(),
                 nb::arg("monotonic_time") = nb::none(),
                 "Create one complete external main-loop integration.")
            .def_rw("poll_events", &EngineLoopClient::poll_events)
            .def_rw("should_continue", &EngineLoopClient::should_continue)
            .def_rw("on_shutdown", &EngineLoopClient::on_shutdown)
            .def_rw("plan_work", &EngineLoopClient::plan_work)
            .def_rw("wait_until", &EngineLoopClient::wait_until)
            .def_rw("wake", &EngineLoopClient::wake)
            .def_rw("before_frame", &EngineLoopClient::before_frame)
            .def_rw("after_frame", &EngineLoopClient::after_frame)
            .def_rw("monotonic_time", &EngineLoopClient::monotonic_time);

        nb::class_<EngineLoopClientConnection>(m, "EngineLoopClientConnection")
            .def("detach",
                 &EngineLoopClientConnection::detach,
                 "Detach the complete loop client. Repeated calls are harmless.")
            .def("connected",
                 &EngineLoopClientConnection::connected,
                 "Return whether this handle still owns the engine connection.")
            .def("__bool__", &EngineLoopClientConnection::connected);

        nb::class_<EngineCore>(m, "EngineCore")
            .def(nb::init<>(),
                 "Create EngineCore. Python player uses this when it is not "
                 "started through a C++ entry point.")

            // Access to managers
            .def_prop_ro(
                "scene_manager",
                [](EngineCore& self) -> SceneManager& { return self.scene_manager; },
                nb::rv_policy::reference_internal,
                "Access to SceneManager owned by this EngineCore")

            .def_prop_ro(
                "rendering_manager",
                [](EngineCore& self) -> RenderingManager& { return self.rendering_manager; },
                nb::rv_policy::reference_internal,
                "Access to RenderingManager owned by this EngineCore")

            .def_prop_ro(
                "render_topology",
                [](EngineCore& self) -> RenderTopology& { return self.render_topology; },
                nb::rv_policy::reference_internal,
                "Access to live render topology owned by this EngineCore")

            // Configuration
            .def_prop_rw("target_fps",
                         &EngineCore::target_fps,
                         &EngineCore::set_target_fps,
                         "Software frame-rate limit for the main loop; zero means unlimited")

            .def_prop_rw("profile_ui",
                         &EngineCore::profile_ui,
                         &EngineCore::set_profile_ui,
                         "Include frontend callbacks in the UI profiler subtree: poll_events for frame-driven "
                         "clients, before_frame and after_frame for planned clients. Frame timing is unchanged.")

            .def(
                "attach_loop_client",
                [](EngineCore& self, EngineLoopClient& client) { return self.attach_loop_client(std::move(client)); },
                nb::arg("client"),
                "Atomically attach and consume one complete loop client. "
                "The returned connection controls its lifetime.")

            // Main loop
            .def("tick",
                 &EngineCore::tick,
                 nb::arg("dt"),
                 "Advance RuntimeSession and scene simulation without rendering.")

            .def("tick_and_render",
                 &EngineCore::tick_and_render,
                 nb::arg("dt"),
                 "Run one frame: tick scenes, prepare render, render, invoke after-render callback.")
            .def_prop_ro("last_frame_rendered", &EngineCore::last_frame_rendered,
                         "Whether the last planned frame rendered scene content (not only host UI).")

            .def("run",
                 &EngineCore::run,
                 "Run the attached loop client until should_continue returns False or stop() is called.")

            .def("stop", &EngineCore::stop, "Stop the run() loop")

            .def("is_running", &EngineCore::is_running, "Check if main loop is running")

            .def(
                "begin_session",
                [](EngineCore& self, nb::object controller, bool render) {
                    const auto mode = render ? EngineCore::SessionMode::Rendered : EngineCore::SessionMode::SimulationOnly;
                    if (controller.is_none()) {
                        return self.begin_session(mode);
                    }
                    if (!nb::isinstance<WorldControllerInstance>(controller)) {
                        throw nb::type_error(
                            "controller must be a WorldControllerInstance or None");
                    }
                    auto& owner = nb::cast<WorldControllerInstance&>(controller);
                    return self.begin_session(std::move(owner), mode);
                },
                nb::arg("controller") = nb::none(), nb::kw_only(), nb::arg("render") = true,
                "Begin a world run. With render=False, simulate without attaching primary scenes to rendering.")

            .def("end_session", &EngineCore::end_session,
                 "Cancel outstanding work and release this session's scenes and provider.")

            .def("set_scene_load_provider",
                 [](EngineCore& self, Populate provider, std::vector<tc_scene_ext_type_id> extensions,
                    bool background, nb::object plan_resources) {
                     using Execution = EngineCore::SceneLoadExecution;
                     return self.set_scene_load_provider(scene_provider(std::move(provider)),
                                                         background ? Execution::Background : Execution::Inline,
                                                         std::move(extensions), join_scene_worker,
                                                         scene_planner(plan_resources));
                 },
                 nb::arg("provider"), nb::arg("extensions") = std::vector<tc_scene_ext_type_id>{},
                 nb::kw_only(), nb::arg("background") = false, nb::arg("plan_resources") = nb::none(),
                 "Install populate and optional automatic plan_resources(scene, additions) for this session.")

            .def("load_initial_scene",
                 [](EngineCore& self, const std::string& identity, Populate populate) -> nb::object {
                     auto scene = self.load_initial_scene(identity, scene_provider(std::move(populate)));
                     return tc_scene_alive(scene) ? nb::cast(TcSceneRef(scene)) : nb::none();
                 },
                 nb::arg("identity"), nb::arg("populate").none() = nb::none(),
                 "Fill and bind the initial scene synchronously. An optional provider is used only once.")

            .def("runtime_scenes", [](const EngineCore& self) {
                nb::list scenes;
                for (auto scene : self.runtime_scenes()) scenes.append(TcSceneRef(scene));
                return scenes;
            }, "Scenes loaded and owned by this session, excluding external bindings.")

            .def(
                "bind_runtime_scene",
                [](EngineCore& self, const TcSceneRef& scene) {
                    return self.bind_runtime_scene(scene.handle());
                },
                nb::arg("scene"),
                "Bind an already registered runtime scene to the active WorldContext.")

            .def(
                "unbind_runtime_scene",
                [](EngineCore& self, const TcSceneRef& scene) {
                    return self.unbind_runtime_scene(scene.handle());
                },
                nb::arg("scene"),
                "Remove this session's transient WorldContext association from a scene.")

            .def_prop_ro("has_runtime_session",
                         &EngineCore::has_runtime_session,
                         "Whether this EngineCore owns an active RuntimeSession.")

            .def("shutdown",
                 &EngineCore::shutdown,
                 "Finalize engine-owned scenes and rendering resources. Repeated calls are harmless.");
    }

} // namespace termin
