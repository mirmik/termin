#include <nanobind/nanobind.h>
#include <nanobind/stl/vector.h>

#include <stdexcept>

#include <termin/bindings/entity_helpers.hpp>
#include <termin/physics_fem/components.hpp>
#include <termin/robotics/articulation3d.hpp>
#include <termin/robotics/inverse_dynamics_control.hpp>

namespace nb = nanobind;
using namespace termin;

NB_MODULE(_components_physics_fem_native, m) {
    m.doc() = "Native FEM articulation scene bindings";

    nb::module_::import_("termin.scene._scene_native");
    nb::module_::import_("termin.robotics._robotics_native");

    nb::class_<FEMArticulationComponent, CxxComponent>(m, "FEMArticulationComponent")
        .def("__init__", [](nb::handle self) { cxx_component_init<FEMArticulationComponent>(self); })
        .def_prop_ro("initialized", &FEMArticulationComponent::initialized)
        .def_prop_ro("unit_count", &FEMArticulationComponent::unit_count)
        .def_prop_ro("actuator_dof_indices", &FEMArticulationComponent::actuator_dof_indices)
        .def_prop_ro("actuator_effort_limits", &FEMArticulationComponent::actuator_effort_limits)
        .def_prop_ro("gravity_world",
                     [](const FEMArticulationComponent& component) {
                         const Vec3 value = component.gravity_world();
                         return nb::make_tuple(value.x, value.y, value.z);
                     })
        .def_prop_ro(
            "articulation",
            [](FEMArticulationComponent& component) -> robotics::Articulation3D& {
                robotics::Articulation3D* articulation = component.articulation();
                if (articulation == nullptr) {
                    throw std::runtime_error("FEMArticulationComponent is not initialized");
                }
                return *articulation;
            },
            nb::rv_policy::reference_internal)
        .def("apply_inverse_dynamics_control",
             &FEMArticulationComponent::apply_inverse_dynamics_control,
             nb::arg("control"));

    nb::class_<FEMArticulationMotorComponent, CxxComponent>(m, "FEMArticulationMotorComponent")
        .def("__init__", [](nb::handle self) { cxx_component_init<FEMArticulationMotorComponent>(self); })
        .def_rw("commanded_effort", &FEMArticulationMotorComponent::commanded_effort)
        .def_rw("maximum_effort", &FEMArticulationMotorComponent::maximum_effort)
        .def_prop_ro("initialized", &FEMArticulationMotorComponent::initialized)
        .def_prop_ro("applied_effort", &FEMArticulationMotorComponent::applied_effort)
        .def_prop_ro("saturated", &FEMArticulationMotorComponent::saturated);

    nb::class_<FEMPhysicsTelemetry>(m, "FEMPhysicsTelemetry")
        .def_ro("initialized", &FEMPhysicsTelemetry::initialized)
        .def_ro("simulated_time", &FEMPhysicsTelemetry::simulated_time)
        .def_ro("successful_steps", &FEMPhysicsTelemetry::successful_steps)
        .def_ro("body_count", &FEMPhysicsTelemetry::body_count)
        .def_ro("joint_count", &FEMPhysicsTelemetry::joint_count)
        .def_ro("articulation_count", &FEMPhysicsTelemetry::articulation_count)
        .def_ro("reduced_dof_count", &FEMPhysicsTelemetry::reduced_dof_count)
        .def_ro("motor_count", &FEMPhysicsTelemetry::motor_count)
        .def_ro("saturated_motor_count", &FEMPhysicsTelemetry::saturated_motor_count)
        .def_ro("contact_count", &FEMPhysicsTelemetry::contact_count)
        .def_ro("active_contact_count", &FEMPhysicsTelemetry::active_contact_count)
        .def_ro("sliding_contact_count", &FEMPhysicsTelemetry::sliding_contact_count)
        .def_ro("cached_contact_count", &FEMPhysicsTelemetry::cached_contact_count)
        .def_ro("warm_started_contact_count", &FEMPhysicsTelemetry::warm_started_contact_count)
        .def_ro("minimum_contact_gap", &FEMPhysicsTelemetry::minimum_contact_gap)
        .def_ro("normal_impulse_sum", &FEMPhysicsTelemetry::normal_impulse_sum)
        .def_ro("normal_reaction_sum", &FEMPhysicsTelemetry::normal_reaction_sum)
        .def_ro("normal_reaction_linf", &FEMPhysicsTelemetry::normal_reaction_linf)
        .def_ro("tangent_impulse_sum", &FEMPhysicsTelemetry::tangent_impulse_sum)
        .def_ro("tangent_speed_linf", &FEMPhysicsTelemetry::tangent_speed_linf)
        .def_ro("friction_capacity_sum", &FEMPhysicsTelemetry::friction_capacity_sum)
        .def_ro("friction_work", &FEMPhysicsTelemetry::friction_work)
        .def_ro("motor_effort_linf", &FEMPhysicsTelemetry::motor_effort_linf)
        .def_ro("motor_power", &FEMPhysicsTelemetry::motor_power)
        .def_ro("motor_work", &FEMPhysicsTelemetry::motor_work)
        .def_ro("initial_total_energy", &FEMPhysicsTelemetry::initial_total_energy)
        .def_ro("total_energy", &FEMPhysicsTelemetry::total_energy);

    nb::class_<FEMPhysicsWorldComponent, CxxComponent>(m, "FEMPhysicsWorldComponent")
        .def("__init__", [](nb::handle self) { cxx_component_init<FEMPhysicsWorldComponent>(self); })
        .def_prop_ro("telemetry", &FEMPhysicsWorldComponent::telemetry);

    nb::class_<FEMRigidBodyComponent, CxxComponent>(m, "FEMRigidBodyComponent")
        .def("__init__", [](nb::handle self) { cxx_component_init<FEMRigidBodyComponent>(self); })
        .def_prop_ro("initialized", &FEMRigidBodyComponent::initialized)
        .def_prop_ro("velocity_local", &FEMRigidBodyComponent::velocity_local)
        .def("set_velocity_local", &FEMRigidBodyComponent::set_velocity_local, nb::arg("velocity"));
}
