# Spider timestep sensitivity in QOpt (#3951)

For the updated servo law and measurements against these controls, see
[the follow-up on 1 and 5 ms steps](2026-12-13-spider-servo.md).

The early divergence comes from sampled velocity feedback. FEM evaluates the
PD servo once at the beginning of each fixed step. QOpt holds that torque
through both acceleration kicks, including the endpoint iteration for
velocity-dependent inertial terms. At 5 ms the fastest mode of the starting
articulation reverses sign and grows by **4.42× per step**. Its strongest
components are the two elbows. The hip command excites the mode through the
coupled mass matrix.

## Reproduction on master

Linux x86-64, Ryzen AI MAX+ 395, logical CPU 2. Release QOpt SDK at
`termin@8d362e58c` with QOpt backend `termin.qopt`, scene
`termin-spider-control@b2ccb29:Scenes/Main.scene`, and the target sequence
from `twister-capper@8a2c69f:scripts/spider/run.py`. The scene has a floating
base and 22 actuated joints. All 22 servos have position gain 120 and
velocity gain 18 in radian units. Integral feedback is disabled.

Each process starts from the saved scene. The change to the Middle Left Hip
Pitch target is ±1e-14 rad at the first fixed update. The usual targets
resume on the second update. Error is the maximum Euclidean distance
between corresponding foot centers in the perturbed and zero-offset
runs. Each row uses the worst of the two signs.

| Step | First 1 nm | First 1 µm | First 1 mm | Max foot difference over 4 s |
| ---: | ---: | ---: | ---: | ---: |
| 0.5 ms | — | — | — | 3.0e-14 m |
| 1 ms | — | — | — | 1.5e-14 m |
| 1.5 ms | — | — | — | 1.3e-14 m |
| 1.85 ms | — | — | — | 1.2e-14 m |
| 2 ms | — | — | — | 1.3e-14 m |
| 2.25 ms | — | — | — | 2.4e-12 m |
| 2.5 ms | 205 ms | — | — | 3.0e-8 m |
| 3 ms | 87 ms | 192 ms | — | 8.7e-5 m |
| 4 ms | 76 ms | 100 ms | 264 ms | 0.77 m |
| 5 ms | 75 ms | 100 ms | 140 ms | 1.82 m |

At 5 ms the first change in applied torque is 1.20e-12 N·m. The next
update already differs in applied torque by 1.24e-12 N·m, after the
command has returned to its original target. The foot difference reaches
13.6 µm by 105 ms. The first contact rows and normal impulse appear at
110 ms, and the unperturbed motors first saturate at 120 ms. All 800
updates complete in each stock 5 ms run. Final body height is 0.311 m
unperturbed and 0.307–0.319 m for the two offsets.

The historical spectral build `74b8210b2` first exceeded 1 mm at 135–140 ms
and reached 1.44 m over four seconds. Its 1 ms run stayed within 1.54e-14 m.
See the [original experiment](2026-11-27-spider.md#acceleration-solves-and-normal-contact-projection-3949-3950).

## Where the growth starts

- **Remove all colliders in memory.** Both 5 ms trajectories are identical
  to their stock counterparts through 105 ms. The offsets exceed 1 mm
  at 120 ms with zero contact rows throughout. This removes contact
  projection and its friction-dependent endpoint correction from the run.
- **Replay the applied control.** The input tape contains the zero-offset
  run's commanded efforts. Turn off the servo feedback, keep the same motor
  limits and replay the tape. Replaying all original commands reproduces
  every observed position, joint velocity and normal impulse bit for bit.
  Replacing the first effort row alone reproduces each perturbed state at the
  end of step 1 bit for bit. Both open-loop traces then stay within
  2.3e-15 m of the reference at 105 ms and below 2.4e-12 m over the first
  second. They exceed 1 mm only at 2.305–2.315 s, in the later motion driven
  by the recorded commands.
- **Change one gain at a time.** Reducing position gain to 30 while retaining
  velocity gain 18 gives precontact growth of 4.38× per step at 5 ms.
  The foot difference reaches 2.8 µm by 105 ms despite a four times
  smaller initial torque difference. Keeping position gain 120 and reducing
  velocity gain to 6.12 gives a four-second 5 ms sweep with no motor
  saturation and a maximum paired foot difference of 5.9e-15 m. The final
  body height is 1.328 m.

One exploratory four-second run at position gain 30 failed in the friction
solve at 2.85 s with `residual_too_large` and inequality residual
1.02249e-9. Six repeats completed. The reported gain comparison uses the
contact-free first 105 ms.

The initial 28×28 CRBA mass matrix gives the free joint response
`H = (M⁻¹)[6:, 6:]`, with the floating base unrestrained. Write
`a = -H(Kp δq + Kd δv)` for the perturbation acceleration under frozen
inertia, zero contact and unsaturated torque. The two kicks with a held
command reduce locally to

```text
δq_next = δq + h δv + (h²/2) a
δv_next = δv + h a
```

In the alternating mode at the stability boundary, the midpoint velocity
perturbation is zero, so the perturbation resides in velocity. The largest
eigenvalue of `H Kd` is 1073.02 s⁻¹. This gives
`h_critical = 2 / 1073.02 = 1.864 ms` at the initial pose. The position gain
affects the magnitude above the threshold and drops out at the -1 crossing.

| Step, stock gains | Predicted alternating multiplier | Measured precontact multiplier |
| ---: | ---: | ---: |
| 1.85 ms | -0.985 | -0.984 |
| 1.9 ms | -1.039 | -1.038 |
| 2 ms | -1.147 | -1.146 |
| 3 ms | -2.231 | -2.231 |
| 5 ms | -4.422 | -4.422 |

Measured multipliers use the median signed step-to-step ratio of the
velocity difference between the + and − runs, projected onto the fastest
initial damping mode, over steps 10–19. The 1.85 and 1.9 ms measurements use
the collider-free run. Landing interrupts the initial flight, which explains
how the stock 2 ms sweep can look repeatable despite a growing mode during
flight. At 2.25 ms the baseline already reaches motor saturation.

For this scene with the authored servo gains, **1 ms is the recommended step**
and **0.5–1.5 ms** is the tested range with margin to the initial free-flight
boundary. The bound is pose- and gain-dependent. The improved result at lower
velocity gain demonstrates the cause and changes the physical controller
response. A production 5 ms mode needs its own controller design and
validation over unloaded and loaded motion.

## Run the experiment

From the Termin checkout with an installed Release SDK and the spider
checkout described above, build the read-only benchmark extension.

```sh
out=build/benchmarks/spider-qopt-3951
cmake -S benchmarks/physics-small -B "$out" -DCMAKE_BUILD_TYPE=Release \
    -DTERMIN_BENCHMARK_SPIDER_SNAPSHOT=ON -DCMAKE_PREFIX_PATH="$PWD/sdk" \
    -DPython_EXECUTABLE="$PWD/build/python-runtime/build-env/bin/python"
cmake --build "$out" --target _spider_termin_snapshot

export OPENBLAS_NUM_THREADS=1
capture() {
    taskset -c 2 sdk/bin/termin_python benchmarks/physics-small/spider_qopt_sensitivity.py \
        --scene ../termin-spider-control/Scenes/Main.scene "$@"
}
for dt in .0005 .001 .0015 .0018 .00185 .001875 .0019 .002 .00225 .0025 .003 .004 .005; do
    for kick in 0 1e-14 -1e-14; do
        capture --dt "$dt" --kick "$kick" --output "$out/stock_${dt}_${kick}.npz"
    done
done
capture --dt .005 --output "$out/stock_.005_0.npz" --snapshot-extension "$out"

for dt in .00185 .0019 .002 .005; do
    for kick in 0 1e-14 -1e-14; do
        capture --dt "$dt" --kick "$kick" --duration .28 --without-collisions \
            --output "$out/collisionless_${dt}_${kick}.npz"
    done
done
for kick in 0 1e-14 -1e-14; do
    capture --dt .005 --kick "$kick" --damping-scale .34 --output "$out/damping_.005_${kick}.npz"
    capture --dt .005 --kick "$kick" --stiffness-scale .25 --duration .105 \
        --output "$out/stiffness_.005_${kick}.npz"
    capture --dt .005 --replay "$out/stock_.005_0.npz" \
        --first-effort "$out/stock_.005_${kick}.npz" --output "$out/replay_.005_${kick}.npz"
done
```

The arrays are indexed by the completed update. Index 0 is the initialized
state, and index 1 contains the effects of the modified first command. To
recompute the 5 ms prediction and observed gain from these files:

```python
from pathlib import Path

import numpy as np

out = Path("build/benchmarks/spider-qopt-3951")
with np.load(out / "stock_.005_0.npz") as reference:
    mass = reference["mass_initial"]
    inv_joint_mass = np.linalg.solve(mass, np.eye(len(mass)))[6:, 6:]
    stiffness = inv_joint_mass * reference["position_gain"]
    damping = inv_joint_mass * reference["velocity_gain"]
    # The scene has the same velocity gain on every joint.
    rates, modes = np.linalg.eigh(damping)
    h = reference["fixed_time"][1]
    identity = np.eye(len(damping))
    discrete = np.block([
        [identity - 0.5 * h**2 * stiffness, h * identity - 0.5 * h**2 * damping],
        [-h * stiffness, identity - h * damping],
    ])
    multiplier = np.linalg.eigvals(discrete)
    print(2 / rates[-1], multiplier[np.argmax(np.abs(multiplier))])
with np.load(out / "stock_.005_1e-14.npz") as plus, np.load(out / "stock_.005_-1e-14.npz") as minus:
    difference = (plus["v"] - minus["v"]) @ modes[:, -1]
    print(np.median(difference[10:20] / difference[9:19]))
```
