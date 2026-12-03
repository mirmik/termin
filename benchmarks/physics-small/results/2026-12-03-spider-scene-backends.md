# The saved spider scene on QOpt and MuJoCo

Both backends ran the same saved Termin scene at a 1 ms fixed step. The headless
run keeps the authored articulation, colliders and FEM servos. MuJoCo 3.15.0
takes its full step with the default adapter settings, including a 20 ms
contact time constant, damping ratio 1 and zero NoSlip iterations. QOpt uses
its corrected-endpoint scheme. Each run verifies that editor updates after
Stop leave the step count unchanged.

Separate QOpt regression runs with both contact schemes reproduced all
18 recorded fields byte for byte against the SDK before the MuJoCo adapter.

On Linux, Ryzen AI MAX+ 395, logical CPU 2, the median scene update for the
hip sweep was 169.0 µs with QOpt and 16.3 µs with MuJoCo. These are medians
of three runs, each sampled over the last 3,000 of 4,000 steps. The timer
includes the Termin scene tick, FEM control, backend step and scene readback.
It excludes capture of telemetry and output. The [hybrid benchmark](2026-11-27-spider-mujoco-transfer.md)
measures a native loop with a separate scope.

| Scenario | Normal impulse QOpt (N·s) | Normal impulse MuJoCo (N·s) | Max base difference (mm) | Max foot difference (mm) | Max joint difference (°) |
| --- | ---: | ---: | ---: | ---: | ---: |
| Hold | 601.206 | 601.142 | 6.38 | 16.88 | 0.57 |
| Sweep | 601.208 | 601.142 | 6.38 | 17.69 | 0.60 |
| Slide | 601.175 | 601.136 | 4.87 | 16.60 | 0.55 |
| Liftoff | 578.222 | 578.141 | 8.50 | 13.07 | 0.77 |

Both backends registered the initial landing at 102 ms. In the loaded sweep,
horizontal base displacement from 1 to 4 s was 0.006 mm with QOpt and
0.414 mm with MuJoCo. The 0.45 m/s slide with friction 0.15 ended 66.93 mm
and 65.11 mm from the starting base position, respectively. With 1.5 m/s
upwards velocity, QOpt spent 296 ms without active contact and reached an
additional 117.0 mm of height. MuJoCo spent 294 ms without active contact
and gained 116.5 mm. The integrated normal impulse differs by less than
0.015% in these runs, with millimetre-scale differences in the trajectory.

The script writes sampled base poses, foot positions, joint angles, applied
efforts, contact statistics and scene-update times to NPZ. Build the SDK with
`task build`, then build the MuJoCo package with `task package:physics:mujoco`
and `TERMIN_MUJOCO_ROOT` pointing to the MuJoCo installation. The runner
loads the module from `build/packages/mujoco`. Use `--mujoco-package DIR`
for a package installed elsewhere. Both backends accept the same scene file.

```bash
taskset -c 2 sdk/bin/termin_python benchmarks/physics-small/spider_scene_backends.py \
    --scene ../termin-spider-control/Scenes/Main.scene --backend mujoco \
    --case sweep --output build/mujoco-sweep.npz
```
