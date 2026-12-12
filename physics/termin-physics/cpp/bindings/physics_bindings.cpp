#include <nanobind/nanobind.h>
#include <nanobind/ndarray.h>
#include <nanobind/stl/optional.h>
#include <nanobind/stl/string.h>
#include <nanobind/stl/vector.h>
#include <stdexcept>

#include <termin/collision/collision_world.hpp>
#include <termin/geom/geom.hpp>
#include <termin/physics/physics.hpp>

namespace nb = nanobind;
using namespace termin;
using namespace termin::physics;

namespace {
    void require_standalone(const PhysicsWorld& world) {
        if (world.ownership() == PhysicsWorld::Ownership::Scene)
            throw std::runtime_error("PhysicsWorldComponent manages this world. Change the scene components instead.");
    }

    template <typename R, typename... Args> auto standalone(R (PhysicsWorld::*method)(Args...)) {
        return [method](PhysicsWorld& world, Args... args) {
            require_standalone(world);
            return (world.*method)(args...);
        };
    }

    template <typename R, typename... Args> auto checked_method(R (RigidBody::*method)(Args...)) {
        return [method](RigidBodyHandle& ref, Args... args) {
            return (ref.get().*method)(args...);
        };
    }
    template <typename R, typename... Args> auto checked_method(R (RigidBody::*method)(Args...) const) {
        return [method](const RigidBodyHandle& ref, Args... args) {
            return (ref.get().*method)(args...);
        };
    }
} // namespace

NB_MODULE(_physics_native, m) {
    m.doc() = "Native C++ physics module for termin";

    nb::module_::import_("termin.base._geom_native");
    nb::module_::import_("termin.collision._collision_native");

    m.def(
        "compute_mass_properties",
        [](const colliders::ColliderPrimitive& collider, const Vec3& entity_scale, double mass) {
            SpatialInertia3 properties;
            std::string diagnostic;
            if (!try_compute_mass_properties(collider, entity_scale, mass, properties, diagnostic)) {
                throw std::invalid_argument(diagnostic);
            }
            return properties;
        },
        nb::arg("collider"),
        nb::arg("entity_scale"),
        nb::arg("mass"));

    nb::class_<RigidBodyHandle> body(m, "RigidBody");
    body.def(nb::init<>());
    auto field = [&body]<typename T>(const char* name, T RigidBody::*member) {
        body.def_prop_rw(
            name,
            [member](const RigidBodyHandle& ref) -> T& { return ref.get().*member; },
            [member](RigidBodyHandle& ref, const T& value) { ref.get().*member = value; },
            nb::rv_policy::reference_internal);
    };
    field("pose", &RigidBody::pose);
    field("linear_velocity", &RigidBody::linear_velocity);
    field("angular_velocity", &RigidBody::angular_velocity);
    field("mass", &RigidBody::mass);
    field("inertia", &RigidBody::inertia);
    field("inertia_frame_local", &RigidBody::inertia_frame_local);
    field("force", &RigidBody::force);
    field("torque", &RigidBody::torque);
    field("is_static", &RigidBody::is_static);
    field("is_kinematic", &RigidBody::is_kinematic);
    field("linear_damping", &RigidBody::linear_damping);
    field("angular_damping", &RigidBody::angular_damping);
    body.def("inv_mass", checked_method(&RigidBody::inv_mass))
        .def("inv_inertia", checked_method(&RigidBody::inv_inertia))
        .def("position", checked_method(&RigidBody::position))
        .def("shape_pose", checked_method(&RigidBody::shape_pose))
        .def("set_shape_pose", checked_method(&RigidBody::set_shape_pose))
        .def("point_velocity", checked_method(&RigidBody::point_velocity))
        .def("add_force", checked_method(&RigidBody::add_force))
        .def("add_torque", checked_method(&RigidBody::add_torque))
        .def("add_force_at_point", checked_method(&RigidBody::add_force_at_point))
        .def("apply_impulse", checked_method(&RigidBody::apply_impulse))
        .def("apply_angular_impulse", checked_method(&RigidBody::apply_angular_impulse))
        .def("apply_impulse_at_point", checked_method(&RigidBody::apply_impulse_at_point))
        .def("integrate_forces", checked_method(&RigidBody::integrate_forces))
        .def("integrate_positions", checked_method(&RigidBody::integrate_positions))
        .def_static(
            "create_box",
            [](double sx, double sy, double sz, double mass, std::optional<Pose3> pose, bool is_static) {
                return RigidBodyHandle(RigidBody::create_box({sx, sy, sz}, mass, pose.value_or(Pose3{}), is_static));
            },
            nb::arg("sx"),
            nb::arg("sy"),
            nb::arg("sz"),
            nb::arg("mass"),
            nb::arg("pose").none() = nb::none(),
            nb::arg("is_static") = false)
        .def_static(
            "create_sphere",
            [](double radius, double mass, std::optional<Pose3> pose, bool is_static) {
                return RigidBodyHandle(RigidBody::create_sphere(radius, mass, pose.value_or(Pose3{}), is_static));
            },
            nb::arg("radius"),
            nb::arg("mass"),
            nb::arg("pose").none() = nb::none(),
            nb::arg("is_static") = false)
        .def_static(
            "create_with_mass_properties",
            [](const SpatialInertia3& properties, std::optional<Pose3> shape_pose, bool is_static) {
                return RigidBodyHandle(
                    RigidBody::create_with_mass_properties(properties, shape_pose.value_or(Pose3{}), is_static));
            },
            nb::arg("properties"),
            nb::arg("shape_pose").none() = nb::none(),
            nb::arg("is_static") = false);

    nb::class_<Contact>(m, "Contact")
        .def(nb::init<>())
        .def_ro("point", &Contact::point)
        .def_ro("normal", &Contact::normal)
        .def_ro("penetration", &Contact::penetration)
        .def_ro("accumulated_normal", &Contact::accumulated_normal)
        .def_ro("accumulated_tangent1", &Contact::accumulated_tangent1)
        .def_ro("accumulated_tangent2", &Contact::accumulated_tangent2);

    nb::class_<PhysicsWorld>(m, "PhysicsWorld")
        .def(nb::init<>())
        .def_rw("gravity", &PhysicsWorld::gravity)
        .def_rw("solver_iterations", &PhysicsWorld::solver_iterations)
        .def_rw("restitution", &PhysicsWorld::restitution)
        .def_rw("friction", &PhysicsWorld::friction)
        .def("set_collision_world",
             standalone(&PhysicsWorld::set_collision_world),
             nb::arg("collision_world"),
             nb::keep_alive<1, 2>())
        .def("collision_world", &PhysicsWorld::collision_world, nb::rv_policy::reference_internal)
        .def("add_body",
             [](PhysicsWorld& world, const RigidBodyHandle& ref) {
                 require_standalone(world);
                 return world.add_body(ref.get());
             })
        .def("remove_body", standalone(&PhysicsWorld::remove_body), nb::arg("index"))
        .def("register_collider",
             standalone(&PhysicsWorld::register_collider),
             nb::arg("body_idx"),
             nb::arg("collider"),
             nb::keep_alive<1, 3>())
        .def("get_body", &PhysicsWorld::body_handle)
        .def("body_count", &PhysicsWorld::body_count)
        .def("clear", standalone(&PhysicsWorld::clear))
        .def(
            "add_box",
            [](PhysicsWorld& world, double sx, double sy, double sz, double mass, const Pose3& pose, bool is_static) {
                require_standalone(world);
                return world.add_box({sx, sy, sz}, mass, pose, is_static);
            },
            nb::arg("sx"),
            nb::arg("sy"),
            nb::arg("sz"),
            nb::arg("mass"),
            nb::arg("pose"),
            nb::arg("is_static") = false)
        .def("add_sphere",
             standalone(&PhysicsWorld::add_sphere),
             nb::arg("radius"),
             nb::arg("mass"),
             nb::arg("pose"),
             nb::arg("is_static") = false)
        .def("step", standalone(&PhysicsWorld::step))
        .def("get_positions",
             [](const PhysicsWorld& world) {
                 size_t n = world.body_count();
                 double* data = new double[n * 3];
                 for (size_t i = 0; i < n; ++i) {
                     const auto& pos = world.get_body(i).pose.lin;
                     data[i * 3 + 0] = pos.x;
                     data[i * 3 + 1] = pos.y;
                     data[i * 3 + 2] = pos.z;
                 }
                 nb::capsule owner(data, [](void* p) noexcept { delete[] static_cast<double*>(p); });
                 size_t shape[2] = {n, 3};
                 return nb::ndarray<nb::numpy, double>(data, 2, shape, owner);
             })
        .def("get_rotations",
             [](const PhysicsWorld& world) {
                 size_t n = world.body_count();
                 double* data = new double[n * 4];
                 for (size_t i = 0; i < n; ++i) {
                     const auto& q = world.get_body(i).pose.ang;
                     data[i * 4 + 0] = q.x;
                     data[i * 4 + 1] = q.y;
                     data[i * 4 + 2] = q.z;
                     data[i * 4 + 3] = q.w;
                 }
                 nb::capsule owner(data, [](void* p) noexcept { delete[] static_cast<double*>(p); });
                 size_t shape[2] = {n, 4};
                 return nb::ndarray<nb::numpy, double>(data, 2, shape, owner);
             })
        .def("get_velocities",
             [](const PhysicsWorld& world) {
                 size_t n = world.body_count();
                 double* data = new double[n * 3];
                 for (size_t i = 0; i < n; ++i) {
                     const auto& v = world.get_body(i).linear_velocity;
                     data[i * 3 + 0] = v.x;
                     data[i * 3 + 1] = v.y;
                     data[i * 3 + 2] = v.z;
                 }
                 nb::capsule owner(data, [](void* p) noexcept { delete[] static_cast<double*>(p); });
                 size_t shape[2] = {n, 3};
                 return nb::ndarray<nb::numpy, double>(data, 2, shape, owner);
             })
        .def("contact_count", [](const PhysicsWorld& world) { return world.contacts().size(); })
        .def("contacts", [](const PhysicsWorld& world) { return world.contacts(); })
        .def("get_contact_points", [](const PhysicsWorld& world) {
            const auto& contacts = world.contacts();
            size_t n = contacts.size();
            double* data = new double[n * 3];
            for (size_t i = 0; i < n; ++i) {
                data[i * 3 + 0] = contacts[i].point.x;
                data[i * 3 + 1] = contacts[i].point.y;
                data[i * 3 + 2] = contacts[i].point.z;
            }
            nb::capsule owner(data, [](void* p) noexcept { delete[] static_cast<double*>(p); });
            size_t shape[2] = {n, 3};
            return nb::ndarray<nb::numpy, double>(data, 2, shape, owner);
        });
}
