# Termin Graphics for .NET

Termin Graphics provides the focused C# bindings and native runtime used by
Termin's retained 2D/3D charts, native nodegraph and UI documents on Windows.

The native runtime uses D3D11 on Windows x64. The `Termin.Graphics` package
includes `netstandard2.1` bindings and WPF assemblies for `netcoreapp3.1`
and `net8.0-windows7.0`.

The native binaries use the dynamic Microsoft C++ runtime. Install the latest
[Microsoft Visual C++ v14 Redistributable for x64](https://learn.microsoft.com/en-us/cpp/windows/latest-supported-vc-redist?view=msvc-170)
on the target machine. For a framework-dependent WPF application, install the
x64 Windows Desktop Runtime for the application's target framework.

Use the same package reference in WPF and non-WPF projects.

```xml
<PackageReference Include="Termin.Graphics" Version="{{TERMIN_VERSION}}" />
```

When the project sets `<UseWPF>true</UseWPF>`, the package selects the WPF
assembly for the target framework. When upgrading from `Termin.Graphics.Wpf`
0.5.5, replace the old reference with `Termin.Graphics`.

The package supplies the managed assemblies, the `win-x64` native dependency
closure, and the precompiled D3D11 shader resources. Applications do not need a
Termin SDK checkout at runtime.

## Scientific plots

`Chart2D` provides polar curves, histograms, stems, error bars, overlaid
cross-sections and contours. Use `PlotGridData` to share a rectangular field
between cross-sections, contours, `RetainedChart3D.Scene.AddWaterfall` and
`RetainedChart3D.Scene.AddMesh`. Each series supports retained data and style
updates. Mesh draws the original rows and columns. Select `PlotSurfaceMode3D.Wireframe`
to display triangle diagonals as well.

## Node graphs

`NativeNodeGraph` wraps the native authoring graph. `NativeNodeGraphView` embeds
its typed parameter widgets in `NativeUiDocument`; WPF uses the reusable
`NativeDocumentHost` with the same D3D11 `GpuHost` as charts. Graph execution and
application domain rules remain the application's responsibility.

## MSAA, backgrounds and text

Find the object that calls `RenderToTextureHandleId`. In an Avalonia or
other custom host, configure that object directly using `Termin.Native`.

| What you render | Where to set `MsaaSamples` | Default | Appearance |
| --- | --- | --- | --- |
| [Standalone 2D chart or heatmap](https://github.com/mirmik/termin/blob/master/termin-csharp/docs/tcplot-customization.md) | `RetainedSceneRenderer2D` | 4 | `Chart2DTheme` for the plot, axes, grid and text. `SetClearColor` for uncovered pixels. |
| [3D chart](https://github.com/mirmik/termin/blob/master/termin-csharp/docs/tcplot-3d-customization.md) | `RetainedChart3D` | 4 | `BackgroundColor`, `Parts.Grid` and individual series styles. |
| [Node graph](https://github.com/mirmik/termin/blob/master/termin-csharp/docs/native-nodegraph.md) or any UI document | `NativeDocumentRenderer` | 4 | `ClearColor` and `FontScale` apply to the document. |

Starting with 0.5.10, all UI documents use 4× MSAA by default. In 0.5.9,
set `MsaaSamples = 4` explicitly to get the same result.
Standalone 2D and 3D charts already supported MSAA in 0.5.8.
For 2D text, set `FontSizeLogicalPx`
and `TitleFontSizeLogicalPx` on the theme and call `chart.ApplyTheme(theme)`.

`1` disables MSAA. Hardware support for `2`, `4`, `8` and `16` varies.
Check the first render after changing the value. An unsupported sample
count can fail when the renderer creates its target.

### Node graph in a custom host

Given a live D3D11 `GpuHost gpu`, a `NativeNodeGraph graph` and a font
path, create these objects once on the UI thread. Keep them alive across
frames. An existing host can set the properties on its current renderer.

```csharp
using var document = new NativeUiDocument();
using var view = new NativeNodeGraphView(document, graph);
document.AddRoot(view.RootWidget);
using var renderer = new NativeDocumentRenderer(gpu, document, fontPath);
renderer.MsaaSamples = 4;
renderer.FontScale = 1.125f;
renderer.ClearColor = new VisualSrgbColor(0.1f, 0.15f, 0.2f);

// Each frame, pass framebuffer dimensions in pixels and the display scale.
uint texture = renderer.RenderToTextureHandleId(width, height, densityScale);
```

Changing a setting marks `renderer.RepaintRequested`. Schedule a frame in
your host after a live change. Document MSAA covers graph geometry and
resolves to a single-sample texture before presentation.

- `FontScale` defaults to 1. Use a finite positive factor independent of
  DPI. Changing it triggers layout and cancels an active drag.
- `ClearColor` fills the area **behind** widgets. Use sRGB components and
  linear alpha in [0, 1], or `null` for the native default. The graph paints
  an opaque canvas. Its background, grid and node colors stay unchanged.

In [WPF](https://github.com/mirmik/termin/blob/master/docs/embedding/wpf-charts.md),
set the same three properties on `NativeDocumentHost` before `Attach` or
while attached. For standalone 2D charts use `RetainedScene2DHost.MsaaSamples`.

## Shared D3D11 presentation

`Termin.Native.D3D11SharedTexture` exposes rendered frames to a compositor
that imports DXGI NT handles, including Avalonia. Use an active D3D11
`GpuHost` and create the target on its render thread. Import `NtHandle` as a
BGRA8 UNORM texture using `Width`, `Height`, `Format` and `AdapterLuid`.
The RGB bytes are already sRGB-encoded, and alpha is preserved. The
target owns the handle until disposal. Duplicate it for an importer that
takes ownership.

Pass the same-size color texture ID returned by a Termin renderer to
`TryPublish`. When it returns `true`, consume the image by acquiring keyed
mutex key `1` and releasing key `0`. Avalonia's
`UpdateWithKeyedMutexAsync(importedImage, 1, 0)` performs this handoff. A
`false` result means the producer could not acquire key `0` before the
timeout. By default the method polls without waiting. After a successful
publish, complete the handoff even if the frame will not be displayed.
For a size change, create and import a new target, then dispose the old
one after its consumer finishes.

The managed API currently keeps the established `Termin.Native` namespace and
assembly name. Package naming describes the public product and does not imply
an assembly or namespace rename.
