#include <nanobind/nanobind.h>
#include <nanobind/stl/pair.h>
#include <nanobind/stl/string.h>
#include <nanobind/stl/tuple.h>
#include <nanobind/stl/vector.h>

#include <tcbase/tc_log.hpp>

#include "termin/collision/collision.hpp"

extern "C" {
#include "core/tc_scene.h"
}

namespace nb = nanobind;
using namespace termin;
using namespace termin::collision;
using namespace termin::colliders;

static tc_scene_handle extract_scene_handle(nb::handle scene_obj) {
    if (scene_obj.is_none())
        return TC_SCENE_HANDLE_INVALID;
    return nb::cast<tc_scene_handle>(scene_obj.attr("scene_handle")());
}

NB_MODULE(_collision_native, m) {
    m.doc() = "Native C++ collision detection module for termin";

    // Import dependencies
    nb::module_::import_("termin.scene._scene_native");
    nb::module_::import_("termin.base._geom_native");
    nb::module_::import_("termin.colliders._colliders_native");

    // ==================== Contact geometry ====================

    nb::class_<ContactFeaturePair>(m, "ContactFeaturePair")
        .def(nb::init<>())
        .def_rw("feature_a", &ContactFeaturePair::feature_a)
        .def_rw("feature_b", &ContactFeaturePair::feature_b);

    nb::class_<ContactCandidate>(m, "ContactCandidate")
        .def(nb::init<>())
        .def_rw("point_on_a_world", &ContactCandidate::point_on_a_world)
        .def_rw("point_on_b_world", &ContactCandidate::point_on_b_world)
        .def_rw("signed_gap", &ContactCandidate::signed_gap)
        .def_rw("features", &ContactCandidate::features)
        .def("representative_point_world", &ContactCandidate::representative_point_world);

    nb::class_<ContactPatch>(m, "ContactPatch")
        .def(nb::init<>())
        .def_rw("collider_a", &ContactPatch::collider_a)
        .def_rw("collider_b", &ContactPatch::collider_b)
        .def_rw("normal_world", &ContactPatch::normal_world)
        .def_rw("points", &ContactPatch::points)
        .def("same_pair", &ContactPatch::same_pair, nb::arg("other"))
        .def("pair_key", &ContactPatch::pair_key);

    // ==================== RayHit (collision namespace version)
    // ====================

    nb::class_<collision::RayHit>(m, "RayHit")
        .def(nb::init<>())
        .def_rw("collider", &collision::RayHit::collider)
        .def_rw("point", &collision::RayHit::point)
        .def_rw("normal", &collision::RayHit::normal)
        .def_rw("distance", &collision::RayHit::distance)
        .def("hit", &collision::RayHit::hit);

    // ==================== ColliderPair ====================

    nb::class_<ColliderPair>(m, "ColliderPair")
        .def(nb::init<>())
        .def_rw("a", &ColliderPair::a)
        .def_rw("b", &ColliderPair::b)
        .def("__eq__", &ColliderPair::operator==);

    // ==================== BroadPhaseMode ====================

    nb::enum_<BroadPhaseMode>(m, "BroadPhaseMode")
        .value("BVH", BroadPhaseMode::BVH)
        .value("Naive", BroadPhaseMode::Naive)
        .export_values();

    nb::enum_<CollisionDiagnosticCode>(m, "CollisionDiagnosticCode")
        .value("InvalidContactNormal", CollisionDiagnosticCode::InvalidContactNormal);

    nb::class_<CollisionDiagnostic>(m, "CollisionDiagnostic")
        .def_ro("code", &CollisionDiagnostic::code)
        .def_ro("collider_a", &CollisionDiagnostic::collider_a)
        .def_ro("collider_b", &CollisionDiagnostic::collider_b)
        .def_ro("normal_world", &CollisionDiagnostic::normal_world);

    // ==================== BVH ====================

    // The tree and world borrow colliders. Propagate reference through the
    // list/tuple casters, including for scene shapes with no Python wrapper yet.
    nb::class_<BVH>(m, "BVH")
        .def(nb::init<>())
        .def("insert", &BVH::insert, nb::arg("collider"), nb::arg("aabb"))
        .def("remove", &BVH::remove, nb::arg("collider"))
        .def("update", &BVH::update, nb::arg("collider"), nb::arg("new_aabb"))
        .def(
            "query_aabb",
            [](const BVH& bvh, const AABB& aabb) {
                std::vector<Collider*> result;
                bvh.query_aabb(aabb, [&](Collider* c) { result.push_back(c); });
                return result;
            },
            nb::arg("aabb"),
            nb::rv_policy::reference)
        .def(
            "query_ray",
            [](const BVH& bvh, const Ray3& ray) {
                std::vector<std::tuple<Collider*, double, double>> result;
                bvh.query_ray(ray,
                              [&](Collider* c, double t_min, double t_max) { result.push_back({c, t_min, t_max}); });
                return result;
            },
            nb::arg("ray"),
            nb::rv_policy::reference)
        .def("query_all_pairs",
             [](const BVH& bvh) {
                 std::vector<std::pair<Collider*, Collider*>> result;
                 bvh.query_all_pairs([&](Collider* a, Collider* b) { result.push_back({a, b}); });
                 return result;
             },
             nb::rv_policy::reference)
        .def("root", &BVH::root)
        .def("node_count", [](const BVH& b) { return b.node_count(); })
        .def("empty", &BVH::empty)
        .def("compute_height", [](const BVH& b) { return b.compute_height(); })
        .def("validate", &BVH::validate);

    // ==================== CollisionWorld ====================

    nb::class_<CollisionWorld>(m, "CollisionWorld")
        .def(nb::init<>())
        .def_static(
            "from_scene",
            [](nb::handle scene_obj) -> CollisionWorld* {
                tc_scene_handle scene = extract_scene_handle(scene_obj);
                if (!tc_scene_handle_valid(scene))
                    return nullptr;
                return CollisionWorld::from_scene(scene);
            },
            nb::arg("scene"),
            nb::rv_policy::reference,
            "Get scene collision world extension")
        .def("add",
             &CollisionWorld::add,
             nb::arg("collider"),
             nb::keep_alive<1, 2>()) // Keep collider alive while in world
        .def("remove", &CollisionWorld::remove, nb::arg("collider"))
        .def("update_pose", &CollisionWorld::update_pose, nb::arg("collider"))
        .def("update_all", &CollisionWorld::update_all)
        .def("contains", &CollisionWorld::contains, nb::arg("collider"))
        .def("size", &CollisionWorld::size)
        .def("set_broad_phase_mode", &CollisionWorld::set_broad_phase_mode, nb::arg("mode"))
        .def("broad_phase_mode", &CollisionWorld::broad_phase_mode)
        .def("detect_contacts", &CollisionWorld::detect_contacts)
        .def_prop_ro("diagnostics", &CollisionWorld::diagnostics)
        .def("query_aabb", &CollisionWorld::query_aabb, nb::arg("aabb"), nb::rv_policy::reference)
        .def(
            "raycast", [](const CollisionWorld& world, const Ray3& ray) { return world.raycast(ray); }, nb::arg("ray"))
        .def(
            "raycast_closest",
            [](const CollisionWorld& world, const Ray3& ray) { return world.raycast_closest(ray); },
            nb::arg("ray"))
        .def_prop_ro(
            "bvh", [](const CollisionWorld& w) -> const BVH& { return w.bvh(); }, nb::rv_policy::reference_internal);

    // ==================== AABB (if not already exposed) ====================

    // Check if AABB is already exposed in geombase, if not expose it here
    try {
        nb::module_::import_("termin.base._geom_native").attr("AABB");
    } catch (...) {
        tc::Log::debug("[collision_bindings] AABB not found in "
                       "termin.base._geom_native, exposing local fallback");
        nb::class_<AABB>(m, "AABB")
            .def(nb::init<>())
            .def(nb::init<const Vec3&, const Vec3&>(), nb::arg("min_point"), nb::arg("max_point"))
            .def_rw("min_point", &AABB::min_point)
            .def_rw("max_point", &AABB::max_point)
            .def("extend", &AABB::extend, nb::arg("point"))
            .def("intersects", &AABB::intersects, nb::arg("other"))
            .def("contains", &AABB::contains, nb::arg("point"))
            .def("merge", &AABB::merge, nb::arg("other"))
            .def("center", &AABB::center)
            .def("size", &AABB::size)
            .def("half_size", &AABB::half_size)
            .def("surface_area", &AABB::surface_area)
            .def("volume", &AABB::volume);
    }
}
