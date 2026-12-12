# Spider servo feedback at 1 and 5 ms (#3983)

**The 5 ms step is usable for this spider's loaded hip sweep with the
authored gains. Use 1 ms when landing or lift-off timing matters.**
With the updated velocity feedback, the fastest free-flight perturbation
decays to 2.28% of its first-step amplitude by 80–100 ms. All six feet
stay loaded throughout the sweep. After the lift the 5 ms run briefly
unloads the middle and rear feet and reaches sustained six-foot support
24 ms later than the 1 ms reference.

## Free flight, effort limits and cost

These are the same controls used in [#3951](2026-12-03-spider-qopt-sensitivity.md),
repeated on the pre-change SDK. The first three rows use the original
servo law. The last two use a midpoint velocity prediction with the
previous step's measured acceleration and applied torque.

| Controller | Step (ms) | Kd | Mode step 2 / step 1 | Late envelope / step 1 | Max paired foot error (m) | Update (µs) | Wall ms / simulated s |
| --- | ---: | ---: | ---: | ---: | ---: | ---: | ---: |
| Reference | 1 | 18 | −0.073 | 0.00269 | 1.68e−14 | 169.6 | 169.6 |
| Stock | 5 | 18 | −4.429 | 1.84e12 | 1.95 | 384.5 | 76.9 |
| Reduced | 5 | 6.12 | −0.891 | 0.0955 | 6.56e−15 | 182.5 | 36.5 |
| Updated | 1 | 18 | +0.305 | 0.00415 | 1.33e−14 | 178.1 | 178.1 |
| Updated | 5 | 18 | −0.476 | 0.0228 | 8.38e−15 | 194.2 | 38.8 |

The full 22-axis velocity difference also decayed at 5 ms. Its norm fell
from 6.49e−14 rad/s after the first update to at most 2.51e−15 rad/s over
80–100 ms. The original controller reached 0.0326 rad/s in that window.

The original 5 ms sweep saturated 8,921 motor samples and ended with the
body at 0.312 m. None of the other sweeps saturated. The updated 5 ms
run ended at 1.3273 m against 1.3289 m for the reference. Under a deliberate
2 rad target pulse, the first command reached 223.70 N·m at 5 ms and
235.64 N·m at 1 ms. The motor applied 80 N·m in both runs. Replaying
the commands with the feedback disabled reproduced the motion and impulses
exactly in the pulse trial and the four-second sweep.

A preliminary midpoint prediction using free dynamics alone left a
28.35 mm height deficit after one second at 5 ms. Estimating the load
from the preceding step reduced this deficit to 1.62 mm. The updated
5 ms controller costs 6.4% more per update than reducing Kd to 6.12.
At 1 ms the measured cost rose 5.1% over the reference.
The original unstable run spends much of the sweep tumbling, so its
timing includes a different contact workload.

## Loaded motion against the 1 ms reference

Peak position errors are in mm. Effort is the RMS error in applied
torque in N·m. The last column gives the signed difference in total
normal impulse in N·s. Both candidates here use a 5 ms step.

| Phase | Controller | Body | Feet | Effort | Normal impulse difference |
| --- | --- | ---: | ---: | ---: | ---: |
| Landing | Reduced | 25.58 | 4.17 | 3.474 | +0.185 |
| Landing | Updated | 16.81 | 5.23 | 4.165 | +0.389 |
| Stance | Reduced | 1.67 | 3.82 | 0.161 | +1.108 |
| Stance | Updated | 2.67 | 5.09 | 0.214 | +0.950 |
| Sweep | Reduced | 2.01 | 3.83 | 0.162 | +0.953 |
| Sweep | Updated | 1.63 | 5.11 | 0.214 | +0.942 |
| Lift | Reduced | 30.84 | 11.11 | 1.877 | +1.013 |
| Lift | Updated | 18.91 | 21.38 | 2.091 | +1.083 |

At 1 ms the updated controller matched every reference support transition.
Peak body and foot differences across all four phases stayed below 0.078
and 0.060 mm, respectively. The largest phase impulse difference was
0.00054 N·s. The peak applied torque on landing rose from 44.73 to
47.67 N·m.

The reference landed at 102 ms and kept all six supports. Both stable
5 ms runs landed at 110 ms, unloaded all feet at 115 ms and restored
all supports at 120 ms. During the sweep the updated 5 ms run accumulated
451.85 N·s normal and 111.47 N·s tangential impulse, compared with
450.91 and 114.33 N·s at reference resolution.

On return from the lift, the reference loaded the front, middle and rear
pairs at 1.297, 1.299 and 1.301 s. At 5 ms with reduced Kd the masks
were 3, 60, 3, 63 on consecutive steps from 1.300 s. With the updated
controller they were 3, 63, 3, 63, 15, 63 from 1.300 through 1.325 s.
The smaller body excursion at impact comes with a larger peak deviation
of individual feet. These results concern this spider, target sequence
and contact solver.

## What the measurements cover

The [capture driver](../spider_qopt_servo.py) launches the
[#3951 recorder](../spider_qopt_sensitivity.py) in a fresh Play process for
each trace. The authored spider has 22 actuators, Kp = 120, Kd = 18, no
integral term, and limits of 80 or 24 N·m. The reduced-gain control scales
only Kd by 0.34. All trials use the same poses, targets and collision shapes.

* **Flight.** Offset the first Middle Left Hip Pitch target by ±1e−14 rad.
  The reported velocity is the difference of the two runs projected onto
  the fastest initial damping eigenvector from the [CRBA calculation](2026-12-03-spider-qopt-sensitivity.md#where-the-growth-starts).
  The late envelope is the maximum absolute projection over 80–100 ms
  divided by its magnitude after step 1. This avoids ratios of tiny residuals
  once the mode has decayed. Both signs also run without colliders for
  200 ms. Joint velocities, applied torques and foot centers must match
  their colliding counterparts exactly up to the last pre-impact step.
  The four-second foot error compares each sign with the zero-offset sweep.
* **Motion.** Hold the saved targets to measure landing (0–0.5 s) and
  stance (0.5–4 s). Sweep the hip smoothly from 0 to +5 degrees and back
  over seconds 1–3, then hold for a second. In a separate lift trial set
  local base velocity to +1.5 m/s along Z with zero angular velocity at 1 s.
  Both moving trials are scored over (1, 4] s. Compare the body and six
  foot centers at common step endpoints. For torque RMS, average the
  reference's held efforts over each candidate interval before taking
  differences over time and all 22 axes. Sum the impulses of every step.
* **Support.** The [probe](../spider_contact_probe.py) assigns committed
  ground impulses to the nearest 25 mm foot sphere within 30 mm of its
  center. Other ground impulses have a separate bucket. Their sum with the
  six foot impulses must match world telemetry within 1e−10 N·s per step.
  The mask uses front left, front right, middle left, middle right, rear
  left, rear right in bits 0–5, with normal impulse / step > 1e−5 N.
  A change counts once per step even if several feet switch. Disagreement
  counts unequal masks at common endpoints times the candidate step.
* **Limits and replay.** For the first 100 ms of a separate trial, use a
  +2 rad kick on step 1 to force saturation. Check the applied efforts
  against clipped commands and count clipped channels on every update of
  this trial and the ordinary sweep. Disable the servos and replay each
  command tape with the original limits. The driver requires exact equality
  of observed motion, commands, applied torques, saturation and impulses.
* **Cost.** Time the complete `scene.update(dt)` with one successful fixed
  update per call, collision detection, controller, integration and scene
  synchronization included. Target writes, telemetry sampling and file I/O
  are outside the timer. The three timed sweeps run without the contact
  probe and must exactly reproduce the observed trajectory. Report the
  median of three per-run means over (1, 4] s. Host load affects wall time.

## Reproduction

Linux x86-64, Ryzen 9 9900X, logical CPU 2. Use two Release SDKs built with
`task build`, one from Termin `5ac28d695` (before the servo change) and one
with this change. Run the following in the updated checkout. Set `OLD_SDK`
to the absolute directory containing the old `bin/termin_python`. The scene
revision matters because the current spider checkout has changed since
the original sensitivity experiment.

```bash
set -eu
out="$PWD/build/benchmarks/spider-qopt-3983"
src="$PWD/benchmarks/physics-small"
mkdir -p "$out"
git -C ../termin-spider-control show b2ccb29:Scenes/Main.scene > "$out/Main.scene"
export OPENBLAS_NUM_THREADS=1
prepare_spider_probes() {
    local sdk="$1" dir="$2"
    cmake -S "$src" -B "$dir" -DCMAKE_BUILD_TYPE=Release \
        -DTERMIN_BENCHMARK_SPIDER_SNAPSHOT=ON -DCMAKE_PREFIX_PATH="$sdk" \
        -DPython_EXECUTABLE="$PWD/build/python-runtime/build-env/bin/python"
    cmake --build "$dir" --target _spider_termin_snapshot
    g++ -std=c++20 -O2 -fPIC -shared -I"$sdk/include" "$src/spider_contact_observer.cpp" \
        -L"$sdk/lib" -ltermin_physics_qopt -ldl -o "$dir/observe.so"
}
capture_spider_servo() {
    local sdk="$1" dir="$2" name="$3" dt="$4" scale="$5"
    taskset -c 2 "$sdk/bin/termin_python" "$src/spider_qopt_servo.py" capture \
        --sdk "$sdk" --snapshot-extension "$dir" --observer "$dir/observe.so" \
        --scene "$out/Main.scene" --output "$out/$name" --dt "$dt" --damping-scale "$scale"
}
prepare_spider_probes "$OLD_SDK" "$out/before"
prepare_spider_probes "$PWD/sdk" "$out/after"
capture_spider_servo "$OLD_SDK" "$out/before" reference .001 1
capture_spider_servo "$OLD_SDK" "$out/before" stock .005 1
capture_spider_servo "$OLD_SDK" "$out/before" reduced .005 .34
capture_spider_servo "$PWD/sdk" "$out/after" updated1 .001 1
capture_spider_servo "$PWD/sdk" "$out/after" updated5 .005 1
sdk/bin/termin_python "$src/spider_qopt_servo.py" compare --output "$out/results" \
    "$out/reference" "$out/stock" "$out/reduced" "$out/updated1" "$out/updated5"
```

The NPZ files contain the full traces, including commanded and applied
torques on each axis. `compare` writes [checks and timings](2026-12-13-spider-servo/checks.csv),
[phase metrics](2026-12-13-spider-servo/phases.csv) and
[control samples](2026-12-13-spider-servo/checkpoints.csv). The samples
include fixed times and the first twelve support transitions per case.
