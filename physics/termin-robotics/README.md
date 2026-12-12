# termin-robotics

`termin-robotics` owns solver-neutral models and task semantics used by robot
control. The first implemented layer is `Articulation3D`: one fixed- or
floating-base tree of one-DOF kinematic units.

По-русски — [модель механизма](https://mirmik.github.io/termin/models/articulation/),
[приоритеты на одном шарнире](https://mirmik.github.io/termin/models/priority/)
и [разбор двух проектов слежения за точкой](https://mirmik.github.io/termin/models/tracking/).

## Current articulation layer

`Articulation3D` owns topology, configuration, velocity and kinematic caches.
Each `ArticulationUnit3D` stores its parent unit, zero-coordinate transform,
one-DOF motion twist, limits and spatial inertia. Its moving output frame is
also the frame in which the twist and inertia are expressed; there is no
separate joint/link topology or constant joint-to-link transform. The floating
root is an explicit six-DOF base frame, not a fictitious unit.

The current API provides:

- forward kinematics for branching trees;
- unit-local output-frame velocities;
- unit-frame world twists and spatial generalized Jacobians in `vw` order;
- material-point world positions, velocities and linear generalized Jacobians;
- exact frame/point bias acceleration `Jdot(q,qdot) qdot` in world coordinates;
- recursive Newton–Euler inverse dynamics (RNEA);
- dense reduced mass matrix construction with the composite rigid-body algorithm (CRBA);
- mechanical energy evaluation.

The tree has no solver handles, contacts, motor commands, time-integration
policy or scene ownership. `termin-physics-qopt` borrows it through
`Articulation3DDynamicsContribution`.

RNEA and CRBA have overloads accepting a caller-owned `Articulation3DWorkspace`
as the final argument. `workspace.reserve(model.unit_count())` prepares both
algorithms' scratch buffers; outputs remain caller-owned and need their own
capacity. Without explicit reserve, each algorithm grows its buffers as needed.
Workspace storage can be reused sequentially across states and different trees;
all active entries are overwritten on each call. Concurrent callers use separate
workspaces. The convenience overloads delegate to the same algorithms with a
local workspace. The dynamics adapter owns and reserves its workspace once,
reusing it for mass and velocity/gravity bias assembly without putting mutable
scratch in the model.

The dynamics adapter updates velocity kinematics from the current configuration
caches during endpoint iterations and velocity projections. Joint-coordinate or
floating-base pose changes, and rollback, rebuild configuration and velocity
kinematics together. This distinction stays behind the internal mutable-access
bridge; public state setters always perform a full update.

Mass-matrix regression tests use the independent inverse-dynamics path and
kinetic energy as numerical oracles, including branching and floating-base
models. The [native small-system benchmark](../../benchmarks/physics-small/README.md)
measures mass/bias kernels and complete dynamics steps through
`task benchmark:physics-small`.

## Bounded servo feedback

`predict_servo_efforts` in [servo_control.hpp](include/termin/robotics/servo_control.hpp)
computes a command for each motor channel. A caller supplies the instantaneous
PID effort `u`, the velocity gain `Kd`, an effort limit `L` and the generalized
DOF index. A directly commanded motor has zero gain. The caller also supplies
the preceding step's applied efforts and measured mean joint accelerations
in the same channel order, or an empty observation span on the first step.

For a fixed step of length `h`, define `D = h Kd / 2` and let `H` denote
the motor rows and columns of the inverse CRBA mass matrix. The controller
solves the coupled midpoint equations

```text
a       = a_previous + H (t - t_previous)
command = u - D a
t       = clamp(command, -L, L)
```

The measured acceleration includes contact reactions and joint constraints.
A joint supporting a steady load has zero acceleration, so the estimate
preserves the balancing torque. On the first step the controller estimates
acceleration from free dynamics with the current RNEA bias. An impact or
release within a step first appears in the next observation. This
approximation does not predict the active contact set.

The common unsaturated case takes one solve with `M + D` in generalized
coordinates. This keeps the floating base and undriven joints free. If a
motor reaches its limit, the controller solves a box-constrained quadratic
program on the driven axes with positive damping. For fixed drive loads
incorporated in `a_fixed`, its gradient is
`H t + a_fixed + D⁻¹(t - u)`. The optimality conditions give the same
clamping equation on both free and saturated axes. The caller receives the
pre-limit commands so a physical motor can report the actual saturation.

## Point kinematics in Python

```python
position_world, J = articulation.point_kinematics(unit_index, point_local, coordinates=q)
```

Pass a point in the unit's output frame and one scalar coordinate per unit, in
unit-index order. Omitting `coordinates` uses the live joint coordinates. Both
forms use the current base pose. A trial query evaluates only the path to the
point and leaves the simulation state and its kinematic caches intact.

The position is an XYZ tuple. The Jacobian is an independent NumPy `float64`
array of shape `(3, articulation.dof_count)`. Its rows are world X, Y, Z, so
`J @ generalized_velocity` gives the point velocity in world axes. With a fixed
base, column `i` belongs to unit `i`. With a floating base, the first six
columns correspond to local linear X, Y, Z and angular X, Y, Z velocities at
the base origin, followed by one column per unit. For joint-only IK on a
floating base use `J[:, 6:]`. Units outside the ancestor path have zero columns.

## Task contracts

`TaskLinearization3D` is the common owned boundary between semantic robot
tasks and a control formulation. It contains a row-major matrix, right-hand
side, optional objective weight, priority, activation state and the derivative
order of its decision vector. It has no solver, physics-world or scene handles.

Relations have one canonical meaning:

- objective: minimize `||A x - b||²_W`;
- equality: `A x = b`;
- inequality: `A x <= b`.

`TaskLinearizationContext3D` selects generalized velocity or acceleration.
Tasks reject an unsupported order explicitly instead of silently applying a
velocity equation to accelerations. Joint velocity tracking and predictive
joint limits support both orders. `JointPostureTask3D` provides an explicit
acceleration-level joint PD law with optional acceleration feed-forward.
`PointAccelerationTask3D` and `PoseAccelerationTask3D` apply Cartesian PD plus
feed-forward acceleration and subtract the exact kinematic bias.
Signed-distance avoidance remains a velocity-level task.

The standard task layer currently provides:

- `PoseTrackingTask3D`, using an SE(3) logarithmic pose error expressed in the
  world frame;
- `PointVelocityTask3D`;
- `PointAccelerationTask3D`, with world position/velocity feedback and
  acceleration feed-forward;
- `PoseAccelerationTask3D`, with world-frame SE(3) feedback and spatial
  acceleration feed-forward;
- `JointPositionTask3D` with optional velocity feed-forward;
- `JointVelocityTask3D`;
- `JointPostureTask3D`, with position/velocity feedback and acceleration
  feed-forward;
- `JointLimitConstraint3D`, using one-step position prediction;
- `JointVelocityLimitConstraint3D`, usable as velocity bounds or as one-step
  acceleration bounds;
- `PointAvoidanceConstraint3D`, consuming a signed-distance sample and its
  outward world normal without depending on a collision world.

An empty joint selection means all reduced joints. Floating-base variables
remain the first six `vw` entries, followed by scalar joint variables. Task
weights are diagonal in the standard convenience classes; custom task types
may return any symmetric positive-semidefinite full weight through the common
linearization contract.

## Control layers

```text
articulation
├── kinematics and Jacobians
└── inertial model

tasks (implemented)
├── pose tracking
├── point velocity
├── joint posture and limits
└── collision avoidance

velocity_control (implemented)
├── kinematic HQP formulation
└── explicit articulation-state integration boundary

inverse_dynamics_control (implemented foundation)
├── acceleration-level HQP formulation
├── floating-base underactuation equations
├── actuator effort bounds and inverse-dynamics output
└── generic environmental-force decision blocks
```

Velocity and inverse-dynamics formulations share the task linearization
contract but produce different equations and decision-variable layouts.
Neither formulation integrates the physical scene directly.

`VelocityHqpController3D` relinearizes the supplied task list on every call,
groups active objectives and constraints by ascending integer priority, and
builds a `termin-qopt` hierarchical QP over generalized velocity. It supports
fixed and floating bases and exposes solver, task and per-level diagnostics.
The previous optimal generalized velocity is retained as an optional primal
warm start. The current `termin-qopt` HQP API does not retain an active set
between calls.

`InverseDynamicsHqpController3D` solves over generalized acceleration. It
constructs the reduced mass matrix and velocity/gravity bias from the
articulation, enforces zero required effort on unactuated DOFs, applies optional
per-actuator effort bounds inside the HQP, and returns both generalized
acceleration and the corresponding inverse-dynamics effort. By default every
scalar joint is actuated and the six floating-base DOFs are not. Known external
generalized loads may be supplied explicitly. Unknown environmental forces are
declared as solver-neutral `InverseDynamicsForceVariableBlock3D` objects with a
generalized-force basis and optional linear inequalities. The physics adapter
uses this contract for unilateral point-contact normal/tangent variables while
keeping contact ownership out of `termin-robotics`.

The controller does not mutate or integrate the plant. `termin-physics-qopt`
provides `inverse_dynamics_actuators_from_motor()` and
`apply_inverse_dynamics_motor_commands()` to preserve motor-channel DOF identity
and effort limits without introducing physical handles into this module.

The Python API exposes the same solver-neutral composition boundary. Create
`PointVelocityTask3D` or `PointAccelerationTask3D` objectives with explicit
integer priorities and diagonal weights, add `JointLimitConstraint3D` and
`JointVelocityLimitConstraint3D` hard constraints, then pass the task list to
`VelocityHqpController3D.solve()` or
`InverseDynamicsHqpController3D.solve()`. Lower integer values have higher
lexicographic priority. The older `solve_point_velocity()` and
`solve_point_acceleration()` convenience methods remain available for simple
single-objective callers, but examples intended to teach HQP should use the
explicit task API.

The Python controllers retain the exact `Articulation3D` passed to their
constructor. Models obtained from either `ArticulationComponent.articulation`
or `FEMArticulationComponent.articulation` survive scene destruction and
successful or failed rebuilds. They contain numerical state only. After a
topology change, obtain the newly compiled model and construct new controllers
before sending commands to the scene.

Solving does not mutate the articulation. A caller that wants to advance the
model must explicitly call `integrate_articulation_velocity()`. Scalar joints
use explicit Euler integration. A floating root uses the right-trivialized
local base twist and a right SE(3) exponential update. The integrator does not
silently clamp coordinates; joint and velocity limits belong in the task set.

Closed chains are expected to be represented above `Articulation3D` as one or
more spanning trees plus explicit frame-to-frame closure constraints. The tree
itself intentionally remains acyclic so its recursive algorithms stay simple.

## Executable example

`examples/kinematic_point_control.cpp` is a complete public-API loop for a
two-unit arm. It relinearizes a point-velocity objective, solves bounded
kinematic HQP, and explicitly integrates the returned generalized velocity.
When native tests are enabled it is built and run as
`termin_robotics_kinematic_point_control_example`.
