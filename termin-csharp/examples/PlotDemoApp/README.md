# PlotDemoApp

This sample uses the Windows x64 Termin SDK, D3D11 and WPF. Build with the .NET
8 SDK on Windows. The application opens a menu of examples when run without
arguments.

## Installed SDK

Run from the root of the installed SDK. The sample references the managed
assemblies in `csharp/lib` and copies the native runtime and shaders to the
application output.

```powershell
$sdk = (Get-Location).Path
dotnet run --project csharp/examples/PlotDemoApp -c Release "-p:TerminSdkRoot=$sdk" -- --scientific
```

## Source checkout

After building the native SDK and the C# bindings, run from the repository root.

```powershell
dotnet run --project termin-csharp/examples/PlotDemoApp -c Release -- --scientific
```

## Scientific plots

Use the first list to select Polar, Histogram, Stem, Error bars, Waterfall,
Overlaid cross-sections, Contour or Mesh. The second list changes data, profile
selection or style while keeping the chart alive. Hover to inspect 2D values.
Drag to orbit in 3D. **Reset view** restores the original scale or camera.

[ScientificPlots.cs](ScientificPlots.cs) contains the sample data and calls to
`Termin.Native`. [ScientificPlotsWindow.cs](ScientificPlotsWindow.cs) shows WPF
hosting, frame requests, resizing and pointer queries.

Replace `--scientific` with `--smoke-scientific` to verify all 22 variants
and a resize. Set `TERMIN_PLOT_DEMO_CAPTURE_DIR` to save a PNG per frame
and `measurements.json` in the `scientific` subdirectory. File names, histogram
bins, profile coordinates and contour levels match the Python gallery format.
The test logs `SCIENTIFIC_SMOKE_OK` and exits with code zero on success.
