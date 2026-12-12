#include <nanobind/nanobind.h>
#include <nanobind/stl/string.h>
#include <nanobind/stl/unordered_map.h>
#include <nanobind/stl/vector.h>
#include <utility>

#include <termin/animation/animation_player.hpp>
#include <termin/animation/tc_animation_handle.hpp>
#include <termin/bindings/entity_helpers.hpp>
#include <termin/render/skeleton_controller.hpp>

namespace nb = nanobind;
using namespace termin;
using namespace termin::animation;

namespace {

    void bind_animation_player(nb::module_& m) {
        nb::class_<AnimationPlayer, Component>(m, "AnimationPlayer")
            .def("__init__", [](nb::handle self) { termin::cxx_component_init<AnimationPlayer>(self); })
            .def_prop_rw("clips",
                         [](const AnimationPlayer& self) { return self.clips; },
                         &AnimationPlayer::set_clips)
            .def_prop_rw(
                "node_targets",
                [](const AnimationPlayer& self) {
                    nb::list result;
                    for (const Entity& target : self.node_targets) {
                        if (target.valid()) {
                            result.append(nb::cast(target));
                        } else {
                            result.append(nb::none());
                        }
                    }
                    return result;
                },
                [](AnimationPlayer& self, nb::list targets) {
                    std::vector<Entity> resolved;
                    resolved.reserve(nb::len(targets));
                    for (auto item : targets) {
                        if (!item.is_none()) {
                            resolved.push_back(nb::cast<Entity>(item));
                        } else {
                            // Preserve positional identity: bulk animation
                            // tracks address this array by glTF node index.
                            resolved.emplace_back();
                        }
                    }
                    self.set_node_targets(std::move(resolved));
                })
            .def_prop_rw("_current_clip_name",
                         [](const AnimationPlayer& self) { return self._current_clip_name; },
                         &AnimationPlayer::set_current)
            .def_rw("time", &AnimationPlayer::time)
            .def_rw("playing", &AnimationPlayer::playing)
            // A pointer into clips can be invalidated by the next playlist edit.
            .def_prop_ro("current", [](AnimationPlayer& self) { return self.current(); }, nb::rv_policy::copy)
            .def_prop_ro("clips_map",
                         [](AnimationPlayer& self) {
                             nb::dict d;
                             for (const auto& [name, idx] : self.clips_map()) {
                                 d[nb::str(name.c_str())] = idx;
                             }
                             return d;
                         })
            .def("set_current", &AnimationPlayer::set_current)
            .def("play", &AnimationPlayer::play, nb::arg("name"), nb::arg("restart") = true)
            .def("stop", &AnimationPlayer::stop)
            .def("update_bones_at_time", &AnimationPlayer::update_bones_at_time)
            .def_prop_ro("target_skeleton", &AnimationPlayer::target_skeleton, nb::rv_policy::reference)
            .def_prop_rw("target_skeleton_controller",
                         &AnimationPlayer::target_skeleton_controller,
                         &AnimationPlayer::set_target_skeleton_controller,
                         nb::rv_policy::reference)
            .def("add_clip", &AnimationPlayer::add_clip, nb::arg("clip"));
    }

} // namespace

NB_MODULE(_components_animation_native, m) {
    m.doc() = "Native C++ animation component module (AnimationPlayer)";

    nb::module_::import_("termin.scene._scene_native");
    nb::module_::import_("termin.skeleton._skeleton_native");
    nb::module_::import_("termin.skeleton_components._components_skeleton_native");
    nb::module_::import_("termin.animation._animation_native");

    bind_animation_player(m);
}
