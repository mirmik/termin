# Termin Az/Z positioner in Avalonia

This .NET 8 / Avalonia 11.3.9 sample models the AntennaBench positioning preview.
An amber platform rotates about world +Z and a blue carriage moves along its
parent's local +Z. The carriage keeps its horizontal offset from the turntable
axis, so it also inherits the turn. The sliders set azimuth in degrees and lift
in meters. Drag the background to orbit, scroll to zoom, or start the 33 ms scan.

Select **Floor base** under **Place object**. Drag the XY square or an arrow to
translate in the floor plane at the original height. Drag the Z ring to rotate
the entire instrument. The azimuth, lift and probe roll stay in the local
hierarchy. Select **Reference probe** and drag the blue arrow to change its
height. Press Esc during a drag to restore the pose at the start of the gesture.

The viewport draws the **P1** ring and the **P1**, **REF** and **Источник**
labels with `AnnotationPass`. P1 is anchored to the instrument probe, so
the ring and label follow its placement, drive motion and camera orbit.

## Run against the installed SDK

Use an SDK from this checkout with the full C# profile and built-in shader
artifacts. Use Windows x64 with D3D11 or Linux x64 with Vulkan. The sample build
also needs .NET 8 and Python 3.10+.

| Platform | SDK build |
| --- | --- |
| Windows | `task build -- --no-sdl --no-vulkan --no-opengl` |
| Linux | `task build -- --vulkan --no-opengl` |

Run from the repository root in a desktop session.

```sh
task smoke:avalonia-positioner -- --interactive
task smoke:avalonia-positioner
```

For unattended Linux runs use
`xvfb-run -a task smoke:avalonia-positioner`. Pass
`--capture-dir <directory>` after `--` to save the pixel checkpoints.
Use `--sdk-root <directory>` to select another full SDK installation.
On Windows the smoke can be built under SSH with `--build-only` and started in
the interactive desktop with `--run-only`.

## Run against a Termin.Engine package

Pass the exact version of a package built from this checkout. Add its local feed
to the NuGet sources if using a preview build.

```powershell
$version = '0.5.8-preview.1'
dotnet run --project termin-csharp/examples/AvaloniaPositioner -r win-x64 "-p:TerminEngineVersion=$version"
```

Add `-- --smoke` to exercise rendering, XY placement, rotation around a
supplied pivot, vertical placement and cancellation through the package API.
The smoke also reads the rendered pixels to check the three labels and verifies
P1 at 12 DIP with an offset of 8 DIP right and 17 DIP up at both 1× and 2× density.

## Embedding contract

- Build the mesh and material once and attach them through `MeshComponent` and
  `MeshRenderer` on a Termin `Scene`. Parent the carriage under azimuth with
  `Entity.SetParent`. Apply scan samples as a local Z-axis quaternion on the
  turntable and a local Z translation on the carriage. Update world transforms
  before rendering. Keep the orbit camera separate from the scan hierarchy.
- The scene renders through a viewport and a pipeline with an explicit
  `DisplayLinear` color export. The pipeline uses the target's RGBA16F format
  through `ResourceSpec.set_format("render_target")`. D3D11 requires matching
  formats for this copy.
- Attach `AnnotationPass` after the gizmo pass and export the annotation pass
  output. Bind the scene and font through `VisualAnnotationScene.Bind`, then
  submit the probe ring and its label together. Use the same anchor for both
  and rebind the framebuffer density when it changes.
- Attach `TransformGizmo` after the scene color pass, then export its output.
  Bind a selected world pose and optional world-space pivot with `SetTarget`.
  Feed the gizmo normalized top-left viewport coordinates. Capture the pointer
  when `BeginDrag` succeeds and apply `PreviewPose` to the scene during moves.
  Write one document edit from `EndDrag` when `HasChanged` is true. Apply the
  pose returned by `CancelDrag` on Esc or capture loss. End or cancel the
  gesture before switching the selected object. Dispose the gizmo before
  releasing the render pipeline and graphics device.
- `Termin.Native.OffscreenDisplay` creates a display on the active device.
  `ReadBgra` submits the display composite before readback on Vulkan,
  converts linear RGB to sRGB, and writes opaque BGRA8888 into the caller's
  buffer in top-to-bottom row order. The Avalonia host locks a
  `WriteableBitmap`, supplies its native pointer, row stride and buffer size,
  unlocks it and invalidates the `Image`.
- Render and resize on the UI thread in this sample. Size both the output and
  bitmap in physical pixels. Unregister the display and free its viewport,
  target and pipeline before releasing the graphics host. The sample owns the
  full process runtime and shuts it down when closing the viewport. An app
  sharing the runtime should own its initialization and shutdown at app scope.

The development runner loads the managed binding, native libraries and shader
resources from an installed SDK. The package uses the same public APIs and
provides its own native libraries, shader resources and font.

## Smoke evidence

The smoke checks the carriage's world position and the pixels rendered by
Avalonia after a 90° parent turn, a 1 m lift and a camera orbit. It also checks
resize and closing and reopening the window. The scan measures the UI-thread
time to render, copy and update the bitmap for 32 frames with a 33 ms scheduling
interval at 686 × 556 pixels. The initial two-platform smoke measured these
baselines before readback moved into the SDK.

| Environment | p50 | p95 |
| --- | ---: | ---: |
| Linux x64, Vulkan llvmpipe, Xvfb | 3.60 ms | 3.92 ms |
| Windows x64, D3D11, VirtIO VM | 6.81 ms | 7.71 ms |

These measurements cover the sample geometry and viewport size. Avalonia
compositor latency and performance on the deployment hardware require separate
measurements with the actual AntennaBench scene.
