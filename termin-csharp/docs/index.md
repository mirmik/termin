# termin-csharp

`termin-csharp` contains C# bindings/runtime packaging for Termin native
libraries.

Related documents:

- [Examples README](../examples/README.md)
- [Build system](../../docs/build-system.md)
- [Profiles and NuGet](../../docs/embedding/nuget.md)
- [MSAA, backgrounds and text in Avalonia and WPF](../NUGET_README.md#msaa-backgrounds-and-text)
- [Scenes](../../docs/embedding/csharp.md) and [managed components](../../docs/embedding/managed.md)
- [Presentation in WPF](../../docs/embedding/wpf.md), [chart and document hosts](../../docs/embedding/wpf-charts.md)
- [Node graph snapshots](../../docs/embedding/recorder.md)
- [2D plot customization](tcplot-customization.md)
- [3D plot customization](tcplot-3d-customization.md)
- [Scientific plots and the WPF gallery](scientific-plots.md)
- [Native nodegraph and document hosting](native-nodegraph.md)

## Main Areas

- Native bridge project in `Termin.Native/`.
- Test project in `Termin.Test/`.
- CMake build integration in `CMakeLists.txt`.
- Examples in `examples/`.

## Public API

C# project: `Termin.Native`.

`Termin.Native` exposes `TcVisualScene2D`, common non-owning
`GraphicItemRef2D` references and typed factories for `GroupItemRef2D`,
`RectItemRef2D`, `PathItemRef2D`, `TextItemRef2D`, `ImageItemRef2D` and
`HitRegionItemRef2D`. Each factory creates an existing native item body,
adopts it into the scene and returns a full generation-handle wrapper.

Low-level consumers may own topology, transforms and presentation policy.
Standard chart topology and layout belong to the native tcplot composer. Item
bodies, paint execution and backend resources remain native. Disposing a scene
makes all wrappers stale; wrong-type casts and stale operations fail explicitly.
User-defined C#/Python item bodies and managed paint callbacks are not part of
this surface.

Retained chart bindings build on the same base references:

- `PlotProjectionRef2D` owns an explicit generation-checked native projection;
- `PlotGridItemRef2D`, `PlotLineSeriesItemRef2D` and
  `PlotScatterSeriesItemRef2D` are non-owning typed views of scene-owned native
  items;
- large data replacement/append, nearest-point queries and GPU resources stay
  native;
- `RetainedPlotLayout2D` exposes native fit/tick/UTF-8 formatting and text
  measurement through the active `GpuHost` font.

These types are the public bodies used by tcplot's native open chart composer;
they do not introduce another renderer or an inaccessible layout tree.

`Chart2D` is a thin managed projection of native `RetainedChart2D`. The native
composer assembles a single panel into one public `TcVisualScene2D`, owns the
projection and standard layout policy, and exposes root, plot-area, series,
annotation, chrome, axis, legend, overlay and tick-label groups. Backgrounds,
grid, axes, title and axis labels are typed `ChartPart2D<T>` slots:
applications can mutate the current native item, replace it with another item
from the same scene, or remove it. Line and scatter items keep their native
handles and data across `Resize`, `PanBy`, `ZoomAt`, range and theme updates.

`AddLineSeries` and `AddScatterSeries` return generation-checked semantic
series objects. They keep name, visibility, legend participation, native data
bounds and the public scene item coherent without copying point arrays into
C#. Their style setters also refresh the chart-owned retained legend. The
lower-level `AddLine` / `AddScatter` item APIs remain available when an
application intentionally wants only raw scene-item composition.

Text measurement, tick generation, pooling, clipping and projection updates
remain native. `Chart2D` borrows its `GpuHost`, exposes its chart-owned scene
and projection through non-owning wrappers, and must be disposed before the
host. `Annotations` and `Overlay` are ordinary public groups into which callers
can insert built-in retained items. `Fit()`, `FitX()` and `FitY()` scan the
effective-visible native series without copying their data into the composer or
C#. `ChartInteraction2D` owns frontend-neutral middle-drag pan and
cursor-anchored wheel zoom state. `Chart2DWpfInteraction` only adapts WPF
framebuffer events; Ctrl+wheel selects X-only zoom and real WPF portals retain
input priority over the rendered scene. See
`examples/RetainedChartComposition` for replacement of a standard plot
background without extending the native ABI.

`MultiChart2D` is the native multi-panel coordinator over the same composer.
It owns one public scene, stable generation-checked panel handles, shared X,
independent panel Y ranges, safe dynamic panel count, fixed or distributed
panel height, virtual extent and scroll offset. Hidden panel roots do not
render or rebuild layout during shared-X updates; a panel entering the viewport
receives its deferred X range and new viewport in one native frame mutation.
For an already visible panel, shared-X uses the composer's X-only invalidation
path: projection, grid and X-axis chrome update without remeasuring text or
rebuilding Y-axis/layout geometry.
Each panel is exposed as a borrowed `Chart2D`, so customization and semantic
series APIs stay identical. `InsertPanel(index)`, `RemovePanel(index)` and
`MovePanel(fromIndex, toIndex)` use layout positions. Movement preserves the
panel, chart and series objects, with `toIndex` denoting the final position.
`MultiChartPanel2D.Index` follows the panel's position and is -1 after removal.
`MultiChart2DWpfInteraction` maps middle drag,
wheel scrolling and Ctrl+wheel shared-X zoom without moving chart layout into
WPF. A non-owning `MultiChart2DGroup` coordinates shared X, panel count/layout,
theme and clamped scroll across separate time/frequency chart columns.
`examples/AllianceStreamingChartsExample` exercises that contract with two
15-panel columns, 60 streaming native series, synchronized navigation and a
shared external scrollbar. `RetainedChartComposition` additionally renders
the top and bottom of both 15-panel scenes through the installed-SDK D3D11
offscreen path, so the multi-chart acceptance reaches GPU execution rather
than stopping at scene construction.

`RetainedChart3D` exposes a plot-specific retained scene with generation-
checked surface, scatter and grid references. Surface/scatter `SetData`
preserves item identity, style and unrelated GPU caches. `Camera.Fit()` frames
axis-scaled data without changing orbit orientation; `Camera.Reset()` also
restores the canonical orientation. `MsaaSamples` owns render-target sampling,
and `RetainedChart3DHost` renders on demand by default. Attach, resize, DPI,
visibility and camera input schedule frames automatically; consumers call
`RequestRender()` after direct data, style, camera or chrome mutations.
Animated consumers can opt into `ContinuousRendering = true`. The host also
suspends rendering while effectively invisible. See
`examples/RetainedChart3DWpfExample` for the complete D3D11 vertical slice.
The generic `RetainedScene2DHost` exposes the same MSAA policy and visibility
suspension for composed 2D scenes. It renders continuously by default for
backward compatibility. Consumers with explicitly scheduled scene mutations
can set `ContinuousRendering = false` and call `RequestRender()` after each
mutation; resize, DPI and visibility changes still invalidate automatically.
`RetainedScene2DHost.FrameRendered` reports native paint, freeze and CPU
submission timings, along with separate D3DImage presentation and portal
updates. CPU submission time does not measure GPU execution. Presentation can
wait for a DXGI event for up to 250 ms.
The native host reuses draw-command storage across frames. Visual-scene order
is cached independently from mutable item content, and retained plot series
reuse their batch objects instead of allocating one during every paint.
The WPF interaction adapters request a frame after navigation. The Alliance
streaming example uses this mode for both coordinated scenes and 2x MSAA.

For WPF plot consumers such as Alliance, build the Graphics SDK on Windows.
This selects the `plot-d3d11` C# profile.

```powershell
task build:graphics -- --no-sdl --no-vulkan --no-opengl
```

The resulting bindings include plots, native UI and node graphs. For the
Windows NuGet distribution see [the package manifest](../../build-system/graphics-nuget-lock.json).
The `full` profile also includes engine scenes and components.
Generated bindings carry an explicit profile marker. Direct `dotnet build`
uses that marker when no profile is specified and rejects an explicitly
requested profile that does not match the generated SWIG files. Switch
profiles by rebuilding the corresponding SDK first. To regenerate just the
bindings against an installed SDK, set `SDK_PREFIX` and run
`task build:csharp -- --profile=plot-d3d11` or
`task build:csharp -- --profile=full --no-opengl` for a D3D11-only SDK.

On Linux the generated bindings use the installed graphics library's ELF
SONAME for direct graphics calls. This lets a project reference or published
application share the graphics domain loaded by the SWIG bridge even when
MSBuild copies the native library aliases into separate files.

Both `full` and `plot-d3d11` expose `Chart2D`, `MultiChart2D`, and
`RetainedChart3D`. For 2D annotations, attach graphic items to
`Chart2D.Annotations` and use the chart's projection and scene pointer events.
See [2D chart customization](tcplot-customization.md) and
[3D chart customization](tcplot-3d-customization.md).

To place native buttons, labels and a chart in one WPF document, use
`NativeBoxLayout`, `NativeButton`, `NativeLabel` and `NativeSceneView` with
`NativeDocumentHost`. The [native chart document example](tcplot-customization.md#график-и-виджеты-в-одном-native-документе)
shows how to share layout, input and rendering across the widgets.

`Termin.Wpf` is Windows-only and multitargets `netcoreapp3.1` plus `net8.0-windows` through the WindowsDesktop SDK. The Windows SDK drop writes framework-specific managed assemblies under `sdk/csharp/lib/<tfm>/`; flat `sdk/csharp/lib/*.dll` copies are kept for legacy consumers and use the `netcoreapp3.1` WPF assembly. The Linux `task build:csharp` stage builds and packages `Termin.Native` plus Linux native `.so` runtime artifacts, but intentionally does not build `Termin.Wpf`.

WPF scene hosts use the full D3D11-only SDK:

```powershell
task build:cpp -- --no-sdl --no-vulkan --no-opengl
task build:csharp -- --profile=full --no-opengl
task smoke:wpf-scene
```

Create a `D3D11OffscreenDisplay` after acquiring `Tgfx2Host`, bind its
non-owning generation handle to `Tgfx2D3D11ImageHost`, render the display
through `RenderingManager`, then call `PresentDisplay()`. The image host
validates the display graphics-domain key before presentation and routes
DPI-scaled pointer, wheel, key, and text input through typed display calls.
Shutdown order is image host, owning display, then `Tgfx2Host`; C# finalizers
do not own native display or surface lifetime. `examples/SceneApp` is the
canonical executable reference and supports `--smoke`.

Plot customization docs are source-of-truth here and are copied into consumer
SDK drops by `VdegNexus/TerminSdk/update-sdk.ps1`.

## SWIG component and pass lifetime in the Full profile

A C# proxy created with `new` owns the native object. It can be disposed
before attachment, including on an error path. Repeated `Dispose()` is safe.
Keep the proxy in a field or a `using` scope if you want deterministic
cleanup. Never change `swigCMemOwn` in a subclass.

- Use the typed `Entity.AddComponent(component)` overload. The entity and any
  temporary native lifecycle references keep the wrapper alive. Removing a
  component ends the entity's hold. A live, undisposed wrapper can be added
  again.
- Use `pipeline.add_pass(pass.tc_pass_ptr())` or `insert_pass_before`.
  Successful adoption retains the proxy until removal or pipeline teardown.
  Call `pipeline.destroy()` to release the pipeline slots before disposing
  the pipeline wrapper.
- Disposing a proxy while held leaves the native object available to its
  owner until the last release. Stop using the proxy and its pointers as soon
  as you dispose it. Prefer to destroy the pipeline and scene first, then
  dispose their wrappers and proxies before shutting down the runtime.
- A raw `tc_component_ptr()` is borrowed. Keep the source proxy alive through
  the native call with `GC.KeepAlive(proxy)` when bypassing typed overloads.
  A `ComponentRef` from entity lookup is valid only while the same component
  remains attached. Pointers from `get_pass` and `get_pass_at` are borrowed
  until the next pipeline mutation or teardown. Reacquire them after changes.

Perform attachment, removal and disposal on the owning scene or pipeline
thread. Rebuild the managed assembly and native SWIG bridge together when
upgrading this profile.
