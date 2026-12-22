#!/usr/bin/env pwsh
# Graphics C# ABI/render checks and the retained WPF example, via task test.
$ErrorActionPreference = "Stop"
$RepoRoot = Split-Path -Parent (Split-Path -Parent (Split-Path -Parent $MyInvocation.MyCommand.Path))
$SdkRoot = if ($env:SDK_PREFIX) { $env:SDK_PREFIX } else { Join-Path $RepoRoot "sdk-graphics" }
$shareRoot = Join-Path $SdkRoot "share\termin"
if (-not (Test-Path (Join-Path $SdkRoot "csharp\lib\netstandard2.1\Termin.Native.dll") -PathType Leaf)) {
    throw "Graphics C# SDK is missing. Run task build:graphics -- --no-sdl --no-vulkan --no-opengl first."
}
$env:TERMIN_CSHARP_SDK_SHARE_DIR = $shareRoot
$env:TERMIN_BUILTIN_SHADER_ROOT = Join-Path $shareRoot "builtin_shaders"
$bindingsProject = Join-Path $RepoRoot "termin-csharp\Termin.PlotBindings.Test\Termin.PlotBindings.Test.csproj"
& dotnet run --project $bindingsProject -c Release -p:TerminCsharpProfile=plot-d3d11
if ($LASTEXITCODE -ne 0) { throw "C# plot bindings tests failed with exit code $LASTEXITCODE" }

$graphBindings = Join-Path $RepoRoot "termin-csharp\Termin.NodeGraphBindings.Test\Termin.NodeGraphBindings.Test.csproj"
& dotnet run --project $graphBindings -c Release "-p:TerminSdkRoot=$SdkRoot"
if ($LASTEXITCODE -ne 0) { throw "C# native nodegraph bindings tests failed with exit code $LASTEXITCODE" }

$graphSample = Join-Path $SdkRoot "csharp\examples\NativeNodeGraphWpf\NativeNodeGraphWpf.csproj"
$graphBuildRoot = Join-Path $RepoRoot "build\nodegraph-wpf-installed"
$graphOutput = Join-Path $graphBuildRoot "bin\"
$graphIntermediate = Join-Path $graphBuildRoot "obj\"
& dotnet build $graphSample -c Release "-p:TerminSdkRoot=$SdkRoot" "-p:BaseOutputPath=$graphOutput" "-p:BaseIntermediateOutputPath=$graphIntermediate"
if ($LASTEXITCODE -ne 0) { throw "Installed native nodegraph WPF sample build failed with exit code $LASTEXITCODE" }
$graphLogRoot = Join-Path $RepoRoot "build\logs"
New-Item -ItemType Directory -Force -Path $graphLogRoot | Out-Null
$env:TERMIN_NODEGRAPH_SMOKE_CAPTURE = Join-Path $graphLogRoot "nodegraph-wpf-smoke.png"
$graphExecutable = Join-Path $graphOutput "Release\net8.0-windows\NativeNodeGraphWpf.exe"
$graphProcess = Start-Process -FilePath $graphExecutable -ArgumentList '--smoke' -WindowStyle Hidden -PassThru `
    -RedirectStandardOutput (Join-Path $graphLogRoot "nodegraph-wpf-smoke.stdout.log") `
    -RedirectStandardError (Join-Path $graphLogRoot "nodegraph-wpf-smoke.stderr.log")
$graphProcessHandle = $graphProcess.Handle
if (-not $graphProcess.WaitForExit(60000)) {
    Stop-Process -Id $graphProcess.Id -Force
    throw "Native nodegraph WPF smoke timed out. See build/logs/nodegraph-wpf-smoke.*.log"
}
$graphProcess.WaitForExit()
if ($graphProcess.ExitCode -ne 0) {
    throw "Native nodegraph WPF smoke failed with exit code $($graphProcess.ExitCode). See build/logs/nodegraph-wpf-smoke.*.log"
}

$exampleRoot = Join-Path $RepoRoot "termin-csharp\examples\RetainedChart3DWpfExample"
& dotnet build (Join-Path $exampleRoot "RetainedChart3DWpfExample.csproj") -c Release -p:TerminCsharpProfile=plot-d3d11
if ($LASTEXITCODE -ne 0) { throw "Retained Chart3D WPF example build failed with exit code $LASTEXITCODE" }
$executable = Join-Path $exampleRoot "bin\Release\net8.0-windows\RetainedChart3DWpfExample.exe"
$logRoot = Join-Path $RepoRoot "build\logs"
New-Item -ItemType Directory -Force -Path $logRoot | Out-Null
$failedSmokes = New-Object System.Collections.Generic.List[string]
foreach ($mode in @("cartesian", "spherical")) {
    $env:TERMIN_CHART3D_SMOKE_CAPTURE = Join-Path $logRoot "chart3d-$mode.png"
    $smokeArgs = @("--smoke")
    if ($mode -eq "spherical") { $smokeArgs += "--spherical" }
    $process = Start-Process -FilePath $executable -ArgumentList $smokeArgs -WindowStyle Hidden -PassThru `
        -RedirectStandardOutput (Join-Path $logRoot "chart3d-$mode-smoke.stdout.log") `
        -RedirectStandardError (Join-Path $logRoot "chart3d-$mode-smoke.stderr.log")
    # Retain the process handle before it exits so Windows PowerShell can
    # retrieve the exit code after WaitForExit (Start-Process does not retain it).
    $processHandle = $process.Handle
    if (-not $process.WaitForExit(60000)) {
        Stop-Process -Id $process.Id -Force
        $failedSmokes.Add("$mode timed out")
        Write-Warning "Retained Chart3D $mode WPF smoke timed out. See build/logs/chart3d-$mode-smoke.*.log"
        continue
    }
    $process.WaitForExit()
    if ($process.ExitCode -ne 0) {
        $failedSmokes.Add("$mode exit code $($process.ExitCode)")
        Write-Warning "Retained Chart3D $mode WPF smoke failed with exit code $($process.ExitCode). See build/logs/chart3d-$mode-smoke.*.log"
        continue
    }
    Write-Host "Retained Chart3D $mode WPF smoke passed."
}
if ($failedSmokes.Count -gt 0) {
    throw "Retained Chart3D WPF smoke failed: $($failedSmokes -join ', '). See build/logs/chart3d-*-smoke.*.log"
}

$demoRoot = Join-Path $RepoRoot "termin-csharp\examples\PlotDemoApp"
$demoOutput = Join-Path $RepoRoot "build\plot-demo-smoke\bin\"
# Keep test binaries separate from a demo the user may have open.
& dotnet build (Join-Path $demoRoot "PlotDemoApp.csproj") -c Release -p:TerminCsharpProfile=plot-d3d11 "-p:BaseOutputPath=$demoOutput"
if ($LASTEXITCODE -ne 0) { throw "PlotDemoApp build failed with exit code $LASTEXITCODE" }
$env:TERMIN_PLOT_DEMO_CAPTURE_DIR = $logRoot
$demoExecutable = Join-Path $demoOutput "Release\net8.0-windows\PlotDemoApp.exe"
foreach ($demoMode in @("axis-display", "color-presentation", "2d-hosts-1x1", "2d-hosts-2x2", "heatmap2d", "scientific", "native-chart-document")) {
    $demoProcess = Start-Process -FilePath $demoExecutable -ArgumentList "--smoke-$demoMode" -WindowStyle Hidden -PassThru `
        -RedirectStandardOutput (Join-Path $logRoot "plot-demo-$demoMode.stdout.log") `
        -RedirectStandardError (Join-Path $logRoot "plot-demo-$demoMode.stderr.log")
    $demoHandle = $demoProcess.Handle
    if (-not $demoProcess.WaitForExit(60000)) {
        Stop-Process -Id $demoProcess.Id -Force
        throw "PlotDemoApp $demoMode smoke timed out. See build/logs/plot-demo-$demoMode.*.log"
    }
    $demoProcess.WaitForExit()
    if ($demoProcess.ExitCode -ne 0) {
        throw "PlotDemoApp $demoMode smoke failed with exit code $($demoProcess.ExitCode). See build/logs/plot-demo-$demoMode.*.log"
    }
    if ($demoMode.StartsWith("2d-hosts") -and
        -not (Select-String -Path (Join-Path $logRoot "plot-demo-$demoMode.stdout.log") -Pattern "PLOT_2D_HOSTS_SMOKE_OK" -Quiet)) {
        throw "PlotDemoApp $demoMode smoke did not render all plots. See build/logs/plot-demo-$demoMode.*.log"
    }
    if ($demoMode -eq "heatmap2d" -and
        -not (Select-String -Path (Join-Path $logRoot "plot-demo-$demoMode.stdout.log") -Pattern "HEATMAP_SMOKE_OK" -Quiet)) {
        throw "PlotDemoApp heatmap smoke did not complete its pixel checks. See build/logs/plot-demo-heatmap2d.*.log"
    }
    if ($demoMode -eq "scientific" -and
        -not (Select-String -Path (Join-Path $logRoot "plot-demo-$demoMode.stdout.log") -Pattern "SCIENTIFIC_SMOKE_OK" -Quiet)) {
        throw "PlotDemoApp scientific smoke did not complete. See build/logs/plot-demo-scientific.*.log"
    }
    if ($demoMode -eq "native-chart-document" -and
        -not (Select-String -Path (Join-Path $logRoot "plot-demo-$demoMode.stdout.log") -Pattern "NATIVE_CHART_DOCUMENT_SMOKE_OK" -Quiet)) {
        throw "PlotDemoApp native chart document smoke did not complete. See build/logs/plot-demo-native-chart-document.*.log"
    }
    Write-Host "PlotDemoApp $demoMode WPF smoke passed."
}
