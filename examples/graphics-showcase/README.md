# Graphics profile showcase

This is the cross-package acceptance example for the Termin `graphics` SDK
profile. It deliberately uses the installed SDK as a product: run it with the
bundled isolated Python and do not add the repository to `PYTHONPATH`.

```bash
task build:graphics -- --sdl
sdk-graphics/bin/termin_python -I examples/graphics-showcase/main.py \
  --headless \
  --output /tmp/termin-graphics-showcase.png \
  --report /tmp/termin-graphics-showcase.json
```

On Linux the installed Graphics check builds an external C++ consumer, then
runs the example from a copy with isolated Python paths. It checks the profile
boundary, the thirteen sections and the PNG. The C++ consumer requires `slangc`
on `PATH` or `TERMIN_SLANGC`. Supply a new directory to keep the artifacts.

```bash
task smoke:installed:graphics -- --work-root /tmp/termin-graphics-check
```

The Python tests can also run against either Graphics or Full. For Graphics:

```bash
task test:python:setup -- --profile=graphics
task test:python -- --profile=graphics examples/graphics-showcase/tests
```

The example's `pyproject.toml` lists individual SDK distributions. In that
environment `termin.graphics` comes from `termin-graphics-core`. The public
`termin-graphics` wheel below supplies the whole profile in one file.
Install it in its own environment to avoid overwriting the same modules.

An initial pip-installable Linux product can be built independently of the SDK:

```bash
task package:graphics:python
# In a fresh virtual environment for CPython 3.14 or 3.14t:
python -m pip install --find-links dist/graphics-python termin-graphics
```

The public wheel contains the complete matching module set, precompiled
Vulkan/OpenGL shaders, the UI font, and `termin_shaderc`. It does not contain
`slangc` or the Slang libraries. Importing `termin.graphics` remains side-effect
free; `termin.graphics.configure_default_shader_runtime()` activates the wheel
artifacts with developer compilation disabled. Applications that intentionally
compile shader sources must provide an external `slangc`, set
`TERMIN_SHADER_DEV_COMPILE=1`, and call that helper. Generated application
artifacts then live in the platform user cache while precompiled engine
artifacts remain in the immutable wheel. The local product targets both pinned
CPython 3.14 ABIs on host Linux x86_64; the separate
`task package:graphics:python:manylinux` gate creates the repaired release
candidate.

The product includes `termin-window`, the GUI window adapter, and Termin's
pinned bundled SDL2. Headless execution remains a required contract: it does
not create a window or initialize an application display host, and it still
uses `termin.gui_native.OffscreenGuiComposition`. `termin-display`, engine
runtime, editor, and PySDL2 remain outside the product. Failure of any section
is logged with its name and makes the process fail.

## Feature matrix

| Section | Product surface |
|---|---|
| `native_ui` | Retained controls, collections, text, models and layout |
| `tcplot_sine` | Sine, cosine and damped-sine line families |
| `tcplot_scatter` | Three clustered scatter series and a trend line |
| `tcplot_multi` | Polynomial and damped-oscillation plots side by side |
| `tcplot_marker` | Draggable retained marker with nearest-sample snapping |
| `tcplot_helix` | Double helix and deterministic 3D scatter |
| `tcplot_surface` | Sinc surface, Viridis colorbar, wireframe and z scaling |
| `tcplot_scientific` | Polar, histogram, stem, error bars, waterfall, overlaid cross-sections, contour and mesh |
| `visual_scene_gallery` | Retained shapes, hierarchy, transforms, opacity, z-order and hit regions |
| `animated_skinned_glb` | Loaded GLB mesh, two-joint skeleton and sampled animation pose |
| `visual_scene_nodegraph` | Visual-scene primitives, nodegraph model and projection |
| `visual_scene3d_widget` | Retained 3D items, camera provider, orbit fallback and item actions in `SceneView3D` |
| `plot_nodegraph_composition` | Plot2D and Plot3D embedded as node-body widgets |

The remaining profile packages are exercised as supporting parts of those
pages rather than represented by artificial empty tabs: `termin-image` writes
the acceptance PNG, and `termin-base`, `termin-dispatch`,
`termin-inspect`, `termin-tween` and the nanobind runtime support package are
verified by the isolated import boundary. Build tooling is deliberately not a
runtime dependency. `termin-window` is the canonical interactive host described
below.

The JSON report records the exact imported graphics-profile packages, every
declared section, framebuffer coverage metrics and the final artifact path.
The requested PNG is produced by the composition section rather than copied
from a golden image.

The same installed product also has an interactive frontend for the integration
section:

```bash
task build:graphics -- --sdl
sdk-graphics/bin/termin_python -I examples/graphics-showcase/main.py
```

Windowed mode is the default; `--windowed` remains available as an explicit
selection. The frontend opens on an overview and exposes every registry section
as a tab; it uses `termin.window`, while engine-level `termin.display` remains
outside this profile. For automated checks, `--frames N` and `--seconds N`
bound the window lifetime.

Open **Scientific** and choose a plot tab. Use the selector to update the same
series and **Reset view** to restore its axes or camera. The four field plots
share a two-peak surface. Three colored rows in the waterfall match the
overlaid cross-sections. The independent example also captures all 22 variants
and records the histogram edges, profile coordinates and contour levels.

```bash
sdk-graphics/bin/termin_python -I graphics/tcplot/examples/demo_scientific.py --plot mesh --seconds 5
sdk-graphics/bin/termin_python -I graphics/tcplot/examples/demo_scientific.py --capture /tmp/termin-scientific
```

The initial standalone Python product is Linux-only. A future Windows wheel
must keep SDL enabled and use the bundled SDL2 DLL; the following no-SDL recipe
is only an SDK headless diagnostic, not the public product contract:

```powershell
task build:graphics -- --no-sdl --no-vulkan --no-opengl
.\sdk-graphics\bin\termin_python.exe -I .\examples\graphics-showcase\main.py `
  --headless --output $env:TEMP\termin-graphics-showcase.png `
  --report $env:TEMP\termin-graphics-showcase.json
```
