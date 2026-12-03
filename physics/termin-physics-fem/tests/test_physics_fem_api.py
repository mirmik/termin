import termin.physics_fem as physics_fem
from termin.physics_fem import (
    _components_physics_fem_native as native_fem,
    fem_fixed_joint_component,
    fem_physics_world_component,
    fem_revolute_joint_component,
    fem_rigid_body_component,
)


def test_python_package_exports_native_and_reference_fem_api() -> None:
    assert physics_fem.FEMArticulationComponent is native_fem.FEMArticulationComponent
    assert physics_fem.FEMArticulationMotorComponent is native_fem.FEMArticulationMotorComponent
    assert physics_fem.FEMPhysicsTelemetry is native_fem.FEMPhysicsTelemetry
    assert physics_fem.FEMPhysicsWorldComponent is native_fem.FEMPhysicsWorldComponent
    assert physics_fem.FEMRigidBodyComponent is native_fem.FEMRigidBodyComponent

    assert physics_fem.ReferenceFEMFixedJointComponent is fem_fixed_joint_component.FEMFixedJointComponent
    assert physics_fem.ReferenceFEMPhysicsWorldComponent is fem_physics_world_component.FEMPhysicsWorldComponent
    assert physics_fem.ReferenceFEMRevoluteJointComponent is fem_revolute_joint_component.FEMRevoluteJointComponent
    assert physics_fem.ReferenceFEMRigidBodyComponent is fem_rigid_body_component.FEMRigidBodyComponent
