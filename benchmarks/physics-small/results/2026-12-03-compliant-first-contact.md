# Compliant contact over the remainder of an impact step

Splitting the step recovered the force peak of the fine-step material for all
three spider drops and the sphere. Force history, overlap and rebound still
showed substantial errors. The rotating box had essentially the correct peak
and approximately three times the reference impulse. Keep the
method opt-in for experiments. It is unsuitable as a general compliant or stiff
contact step at 1 ms with a single solve over the remainder.

## Method

The [previous experiment](2026-11-27-predict-first-contact.md) inserts a
normal-only velocity constraint when a pair first crosses within the step.
This comparison uses the same sweep to select the earliest crossing, advances
with the ordinary integrator to that boundary, and recomputes collision and
Newton/NoSlip 10 dynamics there. The remainder uses the model's ordinary
material and friction parameters. Already-active contacts participate in the
prefix solve. For the spider both assembly and sphere/box discrete collision
still use Termin. The comparison includes the ordinary unsplit step, the
previous rigid forecast rows, the split with the ordinary material, and
unsplit reference steps of 12.5 and 6.25 µs.

The sweep holds the free end velocity fixed. Shortening a semi-implicit step
changes its free velocity, so an accepted prefix can still end slightly short
of touch. The sweep repeats from the accepted state. At most four prefixes are
accepted, followed by one ordinary step for the remaining time. To activate
zero-margin contacts, an event boundary advances up to 0.1 µs past the forecast
and groups arrivals within that interval. Subdivisions that close to the end
are left to ordinary integration. If existing constraints need rebuilding for
the shortened prefix, the solver rebuilds them at that duration. The model's
outer timestep is restored on return. The benchmark drives each model serially.
The sweep retains its existing bound of 1024 distance queries per candidate
pair and reports an error if that bound is exhausted. MuJoCo's `refsafe` rule
can otherwise change the effective positive-format `solref` with the timestep.
The soft comparisons set the time constant to 2 ms throughout. The separate
stiff sphere uses direct-format `solref = (-4e6, -4e3)` at every timestep.
[MuJoCo solver parameters](https://mujoco.readthedocs.io/en/stable/modeling.html#solver-parameters)

The force series holds each solve's force over the duration for which it was
applied. Each impulse uses that duration. The spider NPZ files also contain
the per-foot force averaged over each outer step, for use by the existing
trajectory metrics. The reported peak comes from the force series before this
averaging. The integral of absolute force error is measured both in release
time and after shifting the onset of load to zero. This distinguishes an
arrival-time error from an error in the shape of the force curve.

## Sphere and rotating box

For the soft 1 kg sphere, the three heights put first touch at 10%, 45%
and 90% of the coarse free step. In each case the split peak was within 1% of
the 6.25 µs reference. Fine-step upward speeds after first touch were
0.135–0.136 m/s. The split produced 0.024–0.051 m/s, while the rigid forecast
produced 0.0004–0.0085 m/s. Fine-step peak overlap was 0.749–0.755 mm and
split overlap was 0.116–0.260 mm. Over 250 ms all soft variants transferred
2.4525 N·s upwards, so the long impulse alone would hide these differences.

| Soft sphere at 45% | Discrete | Rigid forecast | Material split | 12.5 µs | 6.25 µs |
| --- | ---: | ---: | ---: | ---: | ---: |
| First load, ms | 101.000 | 100.000 | 100.453 | 100.950 | 100.950 |
| Peak force, N | 1108.7 | 544.9 | 942.4 | 948.4 | 947.7 |
| Peak overlap, mm | 0.545 | 0.024 | 0.260 | 0.749 | 0.751 |
| Peak upward speed, m/s | 0.108 | 0.004 | 0.051 | 0.135 | 0.136 |
| Impulse in first 2 ms of load, N·s | 1.115 | 0.976 | 1.049 | 1.006 | 1.005 |
| Onset-aligned force error through 40 ms, N·s | 1.153 | 0.715 | 0.733 | 0.016 | 0 |

The stiffer material produced 0.133 m/s rebound at 6.25 µs. The 1 ms
discrete, rigid-forecast, and split runs produced 4.971, 1.243, and
1.059 m/s, respectively. Splitting brought the force peak from 5972 to
3743 N near the reference 3773 N, while the residual interval still delivered
2.049 N·s in a single solve and launched the sphere. Applying a near-correct
peak for too long can overcorrect a stiff response.

| Rotating box hits ledge | Discrete | Rigid forecast | Material split | 12.5 µs | 6.25 µs |
| --- | ---: | ---: | ---: | ---: | ---: |
| First load, ms | none | 0.000 | 0.353 | 0.363 | 0.356 |
| Peak resultant force, kN | 0 | 2.027 | 4.771 | 4.772 | 4.771 |
| Integral of force magnitude, N·s | 0 | 2.027 | 3.089 | 0.979 | 1.000 |
| Signed vertical impulse, N·s | 0 | 0.350 | 2.182 | 0.577 | 0.589 |
| Maximum overlap along accepted motion, mm | 0.100 | 0 | 0.00031 | 0.0843 | 0.0836 |
| Final outward speed, m/s | 0 | 1.996 | 2.186 | 0.788 | 0.806 |

Overlap above comes from independent planar SAT sampled within each accepted
integration phase. The split held the first load for 647 µs. The fine solve
showed load for about 231 µs, with force changing during that interval. The
positive-clearance near miss recorded zero load and zero split events at both
fine rates and at 1 ms. The two-sphere simultaneous test loaded both spheres
at 0.2501 ms using one boundary. With releases offset in height it loaded
them separately at 0.2501 and 0.6501 ms. A deliberate six-arrival test reached
the four-split cap and ended the outer step at exactly 1 ms. The final two
arrivals did not generate load inside that step.

## Spider landings and loaded motion

The three landings start at 49.6, 50.0 and 50.4 mm of foot clearance. Each
split groups all six feet in the first forecast. The peak and signed vertical
impulse use the first 150 ms. Overlap uses accepted outer poses.

| Clearance, mm | Peak kN, discrete / rigid / split / 12.5 µs / 6.25 µs | Overlap mm, discrete / rigid / split / 6.25 µs | Vertical impulse N·s, rigid / split / 6.25 µs |
| ---: | --- | --- | --- |
| 49.6 | 4.865 / 3.570 / 3.675 / 3.702 / 3.693 | 0.931 / 0.085 / 0.123 / 0.765 | 21.877 / 21.873 / 21.852 |
| 50.0 | 4.342 / 2.350 / 3.690 / 3.712 / 3.710 | 0.531 / 0.091 / 0.265 / 0.769 | 21.868 / 21.861 / 21.843 |
| 50.4 | 3.833 / 3.373 / 3.705 / 3.724 / 3.727 | 0.169 / 0.097 / 0.151 / 0.774 | 21.859 / 21.856 / 21.835 |

At nominal height the force error after aligning onset was 3.43 N·s
for discrete, 2.89 for rigid, and 2.05 for split. On the original release
clock the errors were 3.58, 4.83, and 4.35 N·s. The split loaded at
100.466 ms and the reference at 100.963 ms. The roughly 0.5 ms lead at all
three heights is consistent with the earlier coarse free Euler arrival in the
sphere oracle. The fine-step pair
differed by up to 0.056 N·s on the release clock. All three nominal-friction
holds stayed supported after touchdown in all five modes.

The following comparisons use four-second runs at 1 ms. Travel is measured
from 1 s to 4 s by maximum horizontal foot-centre displacement. Liftoff times
denote first clearance above 10 µm. They are sensitive to small gap changes.

| Motion | Discrete | Rigid forecast | Material split |
| --- | ---: | ---: | ---: |
| 5° hip sweep, travel mm | 0.14136 | 0.14132 | 0.14137 |
| Low friction (μ = 0.15), travel mm | 56.30 | 35.04 | 57.16 |
| Low friction, touchdown to 1 s travel mm | 74.79 | 92.80 | 74.22 |
| Positive ramp, middle left liftoff s | 1.078 | 1.075 | 1.076 |
| Negative ramp, rear left liftoff s | 1.131 | 1.130 | 1.135 |
| Negative ramp, rear right liftoff s | 1.566 | 1.511 | 1.544 |
| Negative ramp, travel mm | 134.73 | 155.97 | 135.04 |

Low friction generated 1,794 split prefixes and 432 capped outer steps.
The positive and negative ramps generated 10 and 493 prefixes and reached
the cap 2 and 97 times. The stationary hold and 5° sweep needed only two
prefixes at landing. The free drift of additional pairs can repeatedly
forecast crossings while the current material constraints deflect the
accepted motion. The event cap bounds that work and permits the unresolved
arrivals to proceed under discrete integration.

## Cost and decision

Timing ran on CPU 6 of the Ryzen AI MAX+ 395. The seven alternating native
spider trials include target updates and end-pose FK. The impact figures are
per-step medians over four-step windows from 99 to 103 ms with 31 fresh
landings per trial. Loaded timing covers 1–4 s. Force recording is off.

| Phase | Discrete µs/step | Rigid forecast µs/step | Material split µs/step |
| --- | ---: | ---: | ---: |
| First landing, nominal sweep | 21.85 | 103.52 | 100.96 |
| Loaded nominal sweep | 20.70 | 21.08 | 21.00 |
| Loaded low-friction sweep | 29.77 | 35.33 | 71.55 |
| Loaded negative ramp | 20.08 | 28.43 | 31.33 |

Primitive timing includes the Python call per step. A 250-step soft-sphere
sequence is about 1.8–2.0 / 2.2 / 2.2 µs per step for discrete / rigid / split.
The eight-step ledge hit averages about 1.5 / 6.8 / 7.1 µs, and its near miss
about 1.5 / 4.9 / 4.8 µs, respectively. These sub-microsecond differences
between predictor variants are sensitive to call overhead and shared load.

For soft landings, the material split is useful for isolating the error from
contact activation and matching the peak. Preserving compliant motion also
requires resolving the force decay and contact release during the remainder.
For stiff support, the rigid forecast remains a geometric experiment with
small overlap, while the stiff-sphere rebound and ledge impulse rule out either
1 ms variant as a faithful impact response. Both variants are available through
the optional benchmark.

## Reproduction

Use the Release Termin SDK and MuJoCo 3.15.0 from the sibling `twister-capper`
environment. The measured spider is `assets/spider/spider.xml` from
`twister-capper` checkout `8a2c69f`. Its SHA-256 begins `db21f2d93ee0` and
the Termin SDK native build ID was `130ce5c8ca0cc098b1ca`. The rig and solver
setup are described in the [hybrid experiment](2026-11-27-spider-mujoco-transfer.md).

```sh
py=../twister-capper/.venv/bin/python
mjpkg=$("$py" -c 'import mujoco; print(mujoco.__path__[0])')
out=build/benchmarks/predict-contacts
cmake -S benchmarks/physics-small -B "$out" -DCMAKE_BUILD_TYPE=Release \
    -DCMAKE_PREFIX_PATH="$PWD/sdk" -DTERMIN_BENCHMARK_MUJOCO_DIR="$mjpkg"
cmake --build "$out" --target predict_contact predict_geometry -j 4
export LD_LIBRARY_PATH="$PWD/sdk/lib"
for study in primitives spider time; do
    taskset -c 6 "$py" benchmarks/physics-small/predict_contact_compliant.py \
        --library "$out/libpredict_contact.so" --geometry "$out/libpredict_geometry.so" \
        --output "$out/compliant" "$study"
done
"$py" benchmarks/physics-small/predict_contact_cases.py \
    --library "$out/libpredict_contact.so" --output "$out/compliant/old-oracle.json"
```

`primitives.json`, `spider.json` and `time.json` contain the metrics. The NPZ
files retain the force history for each case as `(start_s, duration_s, force_N)`
and, for the primitive cases, the three world force components. The old oracle
produced byte-identical JSON against `fa555306c` and this workspace on the
same SDK. The nominal four-second spider control and rigid-forecast arrays
also matched exactly. All 273 selected C++ tests passed through
`task test -- --no-python` with loopback available.
