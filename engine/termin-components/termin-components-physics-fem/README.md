# Native FEM physics components

The scene adapter gathers bodies, articulations and joints in the configured
world scope and passes them to a registered `WorldBackend`. The built-in
`termin.qopt` implementation uses `termin-physics-qopt` and the common
`DynamicsSystem`. The optional `mujoco` project module builds its own model.

[Области мира и компиляция](../../../docs/models/world.md) ·
[Приводы](../../../docs/models/motor.md) ·
[Контакты сцены](../../../docs/models/patches.md) ·
[Модуль MuJoCo](../../../docs/models/mujoco.md)

The module registers the serialized names `FEMPhysicsWorldComponent`,
`FEMArticulationComponent`, `FEMRigidBodyComponent`,
`FEMArticulationMotorComponent`, `FEMJointLimitComponent`,
`FEMJointServoComponent`,
`FEMFixedJointComponent`, and
`FEMRevoluteJointComponent` during core bootstrap. Projects using these types
do not need a Python module or NumPy at runtime.

The current native slice supports rigid transforms, diagonal body-local
inertia, world-anchored and body-to-body hinges, damping wrenches,
fixed-step scheduling, constraint projection, and solver-to-scene pose
synchronization. It intentionally remains separate from the gameplay physics
world in `termin-physics`.

## Fixed-step scheduling

`FEMPhysicsWorldComponent` participates in the scene's `fixed_update` scheduler
at `FIXED_UPDATE_PRIORITY_PHYSICS`. The serialized scene `fixed_timestep`
defines the control period; the scene owns the only elapsed-time accumulator.

```text
controller fixed_update (EARLY)
    -> FEM fixed_update (DEFAULT)
        -> system.step(fixed_dt)
```

The FEM world neither discovers nor invokes a controller and does not configure
the scene scheduler.

## Reduced articulation hierarchy

The native path places `ArticulationComponent` and
`FEMArticulationComponent` on the same root. `ArticulationComponent` compiles the
solver-neutral `Articulation3D`. The FEM marker shares that exact model and
contributes dynamics and bounded motor channels:

```text
root (ArticulationComponent, FEMArticulationComponent)
└── KinematicUnit + optional FEMArticulationMotorComponent
    ├── optional FEMRigidBodyComponent body anchor
    └── KinematicUnit + optional FEMArticulationMotorComponent
        └── ...
```

Mass, centre of mass and inertia are authored on each unit. Visual children
are presentation and do not become runtime links. The alternating hierarchy
below remains a transitional compiler input for existing FEM scenes; new
scenes should use the shared model path.

An immediate non-kinematic child with one enabled `FEMRigidBodyComponent` may
remain as a migration-time body/collider anchor. It is bound to the owning
unit and is not registered as a second maximal rigid body; the unit remains
the sole source of mass and inertia.

The shared-model compiler currently supports a fixed base. Floating-base
authoring remains available only through the transitional body hierarchy until
its ownership contract is migrated too.

`FEMArticulationComponent` marks an articulation root and exposes an explicit
`Base Mode` choice. In `Fixed` mode the root entity is only an inertial-world
frame. In `Floating` mode that same entity must also own one enabled
`FEMRigidBodyComponent`; it becomes the physical six-DOF base body. No extra
attachment entity is required. Both modes use the same strict hierarchy below
the root:

```text
articulation root (plus FEMRigidBodyComponent in Floating mode)
└── RotatorComponent or ActuatorComponent entity
    └── FEMRigidBodyComponent entity
        └── next joint entity
            └── next body entity
```

The joint entity is the explicit attachment frame. Its kinematic origin pose is
the fixed parent-to-joint transform. For a fixed root, the root world pose is
folded into each top-level joint transform; for a floating root, top-level
joint transforms remain base-local. The axis is always a unit direction; the
separate `coordinate_scale` converts authored units to radians or metres before
the coordinate becomes reduced state. The compiler folds the body child's
local rigid pose into the same articulation unit: it composes the offset into
`parent_to_unit_zero` and transports the motion twist to the unit output frame.
Branching is represented by placing several joint children under the root or
one authored body.

An optional `FEMJointLimitComponent` on a joint entity gives that reduced DOF
a minimum, a maximum, or both. Bounds use the neighboring kinematic
component's authored units and pass through the same `coordinate_scale` as its
coordinate. The articulation activates transient velocity inequalities only
when a bound is reached or the current velocity predicts a crossing. It
reports separate non-negative minimum/maximum reactions and active flags; the
signed generalized effort is `minimum_reaction - maximum_reaction`. Limits do
not clamp the authored transform after integration.

`compile_fem_articulation_scene()` exposes this translation as a separate,
testable pass. It produces public `ArticulationUnit3D` values and bindings.
For both scene layouts, `FEMArticulationComponent.articulation` retains the
model in Python. Its state follows the FEM world while attached. After world
rebuild or teardown, existing references and HQP controllers still operate on
their original model. After changing the unit tree, rebuild the kinematic
owner if present, restart the FEM world, and construct controllers from the
current model. A failed world rebuild leaves the FEM property unavailable
and reading it raises `RuntimeError`.

The physics world inserts a borrowing
`Articulation3DDynamicsContribution` into
the generic system, copies solved SI coordinates back to the authored units,
and writes a floating base pose back to the root entity. Floating generalized coordinates
are ordered as `[base local twist vw (6), joints (N)]`; joint motor channels
are offset past the base block. Scaled joint/body frames, missing,
contradictory or ambiguous bodies, nested roots, and unsupported damping are
rejected instead of being approximated silently.

An optional `FEMArticulationMotorComponent` may be placed beside the kinematic
unit on the joint entity. Scene compilation binds its bounded physical effort
channel to the inferred reduced DOF. A separate, co-located
`FEMJointServoComponent` computes

```text
effort = kp (target_position - position)
       + ki integral(target_position - position) dt
       + kd (target_velocity - predicted_midpoint_velocity)
       + feed_forward_effort
```

The [velocity predictor](../../../physics/termin-robotics/README.md#bounded-servo-feedback)
uses the coupled inertia of the complete articulation and the previous
step's measured acceleration and applied motor effort. The measurement
covers the backend step only, excluding velocity edits between updates.
The first step uses free dynamics with gravity. Each fixed update produces
one command per motor with the authored gains. Servo feedback is evaluated
in FEM before the selected backend advances its state.

In the [spider comparison](../../../benchmarks/physics-small/results/2026-12-13-spider-servo.md),
the 5 ms step damps the free-flight perturbation and preserves six-foot
support through the hip sweep. Use 1 ms for accurate impact and lift-off
timing on that scene. Abrupt load changes affect the next prediction.

The `position_control_enabled` switch controls the complete position loop:
disabling it removes both the proportional and integral terms and resets the
accumulated integral effort. Within the enabled position loop, the integral
term can be disabled independently. It accumulates the same SI position error,
is bounded by `maximum_integral_effort`, and uses conditional integration
against the physical motor limit to prevent further windup during saturation.
Disable the position loop to operate as a pure velocity regulator with optional
direct effort feed-forward.

The servo writes its pre-limit result to the motor's `commanded_effort`
field. The predictor accounts for saturation across all coupled axes,
including direct drives. If an integral increment would push a command
further into saturation, FEM freezes that increment and repeats the coupled
prediction. `ArticulationMotorContribution` adds the final command, clamped
by the motor's `maximum_effort`, to the articulation load vector. Targets use the kinematic
component's authored coordinate unit; gains and effort limits are physical SI
quantities. Motors own no DOFs and are bound to the articulation block in the
topology-binding pass after every contribution has registered its blocks. A
motor without a servo can be commanded directly; a servo without a motor is a
model error.

The world also exposes a UI-neutral `FEMPhysicsTelemetry` snapshot containing
simulation time, successful step count, topology size, initial/current
mechanical energy, motor effort, power, accumulated work, saturation, contact
count, cached and warm-started contact count, active normal rows, minimum gap,
normal impulse sum, normal reaction sum, and maximum normal reaction.
With contact friction enabled it also reports sliding-contact count, tangent
speed, tangent impulse, available friction capacity, and friction work. A loaded
friction contact counts as sliding when its post-solve tangential speed exceeds
1e-8 m/s and the impulse reaches a face of the configured friction polygon
(within a relative tolerance of 1e-8).
The friction solve receives the velocity projection tolerances assembled
in [DynamicsSystem::step](../../../physics/termin-physics-qopt/src/dynamics.cpp).

`test-projects/fem-standing-robot` combines the floating-base scene compiler,
eight reduced servo/motor channels, four frictional feet, and native HUD
telemetry into a vertical robot acceptance. Its headless counterpart verifies
a bounded five-second stance, a fifty-second asymmetric high landing, and
collapse after runtime servo disable.
Motor work is a per-step diagnostic integral, not an additional conserved
state. Optional presentation belongs to the separate
`termin-components-physics-fem-ui` adapter module.

## Dynamic controller bridge

`FEMArticulationComponent` exposes ordered actuator DOF indices, physical
effort limits, solver gravity and a validated
`apply_inverse_dynamics_control()` command sink. The same surface is available
to Python together with `InverseDynamicsHqpController3D`, explicit
solver-neutral acceleration tasks, priorities and hard constraints.

The controller calculates and submits efforts at the fixed control priority;
the FEM world applies them and integrates once at the later physics priority.
`test-projects/dynamic-hqp-point-tracking` demonstrates this boundary with a
three-dimensional azimuth/shoulder/elbow manipulator and a two-level Cartesian
task hierarchy assembled visibly in Python.

## Scene contacts in the QOpt backend

The FEM scene adapter consumes solver-neutral `ContactPatch` values from the
scene's single `CollisionWorld`; it never creates a gameplay `PhysicsWorld`.
At every fixed step it refreshes broad-phase poses and maps each enabled
`ColliderComponent` through both supported authoring paths: the nearest
`FEMRigidBodyComponent` on its own entity or an ancestor, and the nearest
`KinematicUnit` bound to an active shared articulation. This lets direct units
and end-effector descendants own collision geometry without a body anchor. A
collider with neither owner belongs to the static world. When both paths are
present they must resolve to the same dynamic endpoint; conflicting or foreign
articulation ownership is logged and ignored instead of being treated as
static. The resolved owner becomes either a maximal body, a floating
articulation base, or an articulation unit. Collider rebuild, disable, removal,
and scene teardown are therefore observed before a patch is converted to
`ContactEndpoint3D` values, without retaining collider pointers in
`termin-physics-qopt` across fixed steps.

The adapter derives deterministic contact keys from the ordered pair of
collider entity runtime IDs and collision feature IDs. A fresh patch replaces
the pair's previous feature set. When a loaded support point has no fresh
patch, `ContactSet3DContribution` can query the pair synchronously during
`set_contacts`. The first query builds a reverse index of the current
endpoints. Each query applies the same filters as a fresh patch, so removal,
disable, scope changes and layer masks take effect on the next step. QOpt
checks the distance between cached material points before retaining a row.

### Sparse-scene measurements

A Release run on a Ryzen 9 9900X with GCC 13.3 measured the full
`fixed_update(0.002F)` with zero gravity and four rigid bodies. Each entity
had one unit box. The static boxes followed by the four bodies occupied a
64-column grid at 4 m spacing. Each case had five warmup steps and 31 timed
steps, all with zero contacts. Times are medians, in microseconds.

| Static boxes | Before | After | Pair checks before | Group keys before | Key bytes before |
| ---: | ---: | ---: | ---: | ---: | ---: |
| 1,000 | 591 | 302 | 503,506 | 4,006 | 32,048 |
| 2,000 | 1,727 | 616 | 2,007,006 | 8,006 | 64,048 |
| 4,000 | 5,088 | 1,266 | 8,014,006 | 16,006 | 128,048 |

Separate instrumented runs counted candidate pairs and the group payload at
the backend boundary, excluding vector capacity. In all three cases the new
path made zero membership queries and sent zero group keys. A fresh contact
now carries two 64-bit IDs instead of one 64-bit hash. The scene still visits
each collider to resolve its endpoint.

`contact_friction_coefficient` assigns one already-combined Coulomb coefficient
to contacts generated by this FEM world. Its default is zero, preserving the
frictionless scene path exactly. Material-specific collider coefficients and a
mixing rule are deliberately future scene-policy work; the physics-qopt contact
model
already accepts a coefficient per contact.

`contact_friction_cone_facets` selects the even-sided polygon used to
approximate the Coulomb friction disk. It must be even and at least 4. The
default is 6, which keeps the realtime contact QP compact; 8 or more facets can
be selected when finer directional accuracy justifies the additional
inequality rows. The value is a geometric accuracy/performance setting, not a
power-of-two allocation size.

`experimental_single_pass_contacts` selects the predicted-endpoint contact
scheme for this world. The solver projects the predicted pose to satisfy the
position constraints and computes normal and friction impulses there. It
commits that pose with the resulting velocity. With the default setting of
`false`, the solver applies the friction correction to the pose and evaluates
contact on the corrected configuration. The editor exposes this setting as
**Single-Pass Contacts (Experimental)**. With this setting, a loaded foot can
drift tangentially during stance even when its reported slip velocity is zero.
See the [spider comparison](../../../benchmarks/physics-small/results/2026-11-27-spider-contact-schemes.md).

`collision_layer_mask` selects entity layers accepted by the FEM world.
Same-body contacts are always discarded. Contacts between directly connected
maximal bodies and adjacent links of one articulation are discarded by
default; `adjacent_unit_collision_enabled` opts those pairs back in. A dynamic
collider whose enabled `FEMRigidBodyComponent` is not registered by this FEM
world is an error rather than an implicit static obstacle.

Body velocities cross the model boundary as complete `termin::Screw3` values
expressed in each body-local frame at that body's origin. The API names both
the frame and point explicitly. The component layer does not rotate
linear/angular halves independently; frame and origin changes belong to the
multibody adjoint/coadjoint contract.
