#include "player_session.hpp"

#include <csignal>
#include <nanobind/nanobind.h>
#include <nanobind/stl/string.h>
#include <termin/tc_scene.hpp>

namespace nb = nanobind;
using namespace termin;
using termin::player::PlayerSession;

namespace {
    volatile std::sig_atomic_t interrupted = 0;

    // Python's default SIGINT handler waits for the next bytecode evaluation.
    // In a native-only scene that might never happen. Preserve custom handlers.
    class InterruptScope {
        using Handler = void (*)(int);
        Handler previous = SIG_ERR;

    public:
        explicit InterruptScope(bool enabled) {
            if (enabled) {
                interrupted = 0;
                previous = std::signal(SIGINT, [](int) { interrupted = 1; });
                if (previous == SIG_ERR) {
                    throw std::runtime_error("failed to install player interrupt handler");
                }
            }
        }
        ~InterruptScope() {
            if (previous != SIG_ERR) {
                std::signal(SIGINT, previous);
            }
        }
        bool requested() const { return previous != SIG_ERR && interrupted != 0; }
    };
}

NB_MODULE(_player_native, m) {
    nb::class_<PlayerSession>(m, "PlayerSession")
        .def(nb::init<EngineCore&>(), nb::keep_alive<1, 2>())
        .def("start", [](PlayerSession& self, nb::callable load, nb::callable create) {
            self.start([&] { load(); }, [&]() -> PlayerSession::Controller {
                nb::object controller = create();
                if (controller.is_none()) {
                    return std::nullopt;
                }
                return std::move(nb::cast<WorldControllerInstance&>(controller));
            });
        })
        .def("activate", [](PlayerSession& self, const std::string& identity,
                            const TcSceneRef& scene, BackendWindow& window, const TcDisplay& display) {
            self.activate(identity, scene.handle(), window, display);
        }, nb::keep_alive<1, 4>(), nb::keep_alive<1, 5>())
        .def("scene_handle", [](const PlayerSession& self) -> nb::object {
            const auto scene = self.primary().scene;
            if (!tc_scene_handle_valid(scene)) return nb::none();
            return nb::make_tuple(scene.index, scene.generation);
        })
        .def("viewport_handle", [](const PlayerSession& self) -> nb::object {
            const auto viewport = self.primary().viewport;
            if (!tc_viewport_handle_valid(viewport)) return nb::none();
            return nb::make_tuple(viewport.index, viewport.generation);
        })
        .def("scene_name", [](const PlayerSession& self) { return self.primary().identity; })
        .def("delta_time", &PlayerSession::delta_time)
        .def("notify_automation", &PlayerSession::notify_automation)
        .def("step", [](PlayerSession& self, double dt, bool render, nb::callable drain) {
            nb::gil_scoped_release release;
            return self.step(dt, render, [&] {
                nb::gil_scoped_acquire acquire;
                drain();
            });
        })
        .def("render", &PlayerSession::render, nb::call_guard<nb::gil_scoped_release>())
        .def("require_current_scene", &PlayerSession::require_current_scene)
        .def("run", [](PlayerSession& self, nb::callable drain, bool handle_interrupt) {
            InterruptScope interrupt(handle_interrupt);
            nb::gil_scoped_release release;
            self.run([&] {
                nb::gil_scoped_acquire acquire;
                drain();
            }, [&] { return interrupt.requested(); });
        })
        .def("end", &PlayerSession::end);
}
