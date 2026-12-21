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

`NativeNodeGraph` wraps the native authoring graph. `NativeNodeGraphView` embeds
its typed parameter widgets in `NativeUiDocument`; WPF uses the reusable
`NativeDocumentHost` with the same D3D11 `GpuHost` as charts. Graph execution and
application domain rules remain the application's responsibility.

## Document rendering in 0.5.9

`NativeDocumentRenderer` and the WPF `NativeDocumentHost` expose
`MsaaSamples`, `FontScale` and `ClearColor`. For example, configure the
host before calling `Attach` or change the same settings on a live renderer.

```csharp
host.MsaaSamples = 4;
host.FontScale = 1.125f;
host.ClearColor = new VisualSrgbColor(0.1f, 0.15f, 0.2f);
```

Documents default to one sample per pixel, a font scale of 1 and the native
background. Setting `ClearColor` to `null` restores that background. The
device must support the requested sample count. The resolved texture passed
to the compositor remains single-sampled.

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
