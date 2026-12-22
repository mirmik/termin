#!/usr/bin/env pwsh
# Build C# bindings and install artifacts to SDK.
# Requires native SDK libraries installed by task build:cpp or task build.

$ErrorActionPreference = "Stop"

$ScriptDir = Split-Path -Parent (Split-Path -Parent (Split-Path -Parent $MyInvocation.MyCommand.Path))
. (Join-Path $ScriptDir "scripts\Normalize-WindowsBuildEnvironment.ps1")
. (Join-Path $ScriptDir "scripts\Invoke-CMakeBuild.ps1")
Normalize-WindowsBuildEnvironment

$SdkPrefix = if ($env:SDK_PREFIX) { $env:SDK_PREFIX } else { Join-Path $ScriptDir "sdk" }

$BuildType = "Release"
$Clean = $false
$NoParallel = $false
$BuildJobs = if ($env:BUILD_JOBS) { [int]$env:BUILD_JOBS } else { [Environment]::ProcessorCount }
$TerminCsharpEnableOpenGl = $null
$Profile = "full"

foreach ($arg in $args) {
    if ($arg -like "--profile=*") {
        $Profile = $arg.Substring("--profile=".Length)
        continue
    }

    switch ($arg) {
        "--debug"  { $BuildType = "Debug" }
        "-d"       { $BuildType = "Debug" }
        "--clean"  { $Clean = $true }
        "-c"       { $Clean = $true }
        "--no-parallel" { $NoParallel = $true }
        "--ccache"      { }
        "--no-ccache"   { }
        "--ninja"       { }
        "--unity"       { }
        "--no-unity"    { }
        "--pch"         { }
        "--no-pch"      { }
        "--no-vulkan"   { }
        "--vulkan"      { }
        "--no-sdl"      { }
        "--sdl"         { }
        "--no-opengl"   { $TerminCsharpEnableOpenGl = "OFF" }
        "--opengl"      { $TerminCsharpEnableOpenGl = "ON" }
        "--plot-d3d11"  { $Profile = "plot-d3d11" }
        "--help"   { Write-Host "Usage: task build:csharp -- [--debug] [--clean] [--no-parallel] [--ccache|--no-ccache] [--ninja] [--unity|--no-unity] [--pch|--no-pch] [--no-vulkan|--vulkan] [--no-sdl|--sdl] [--no-opengl|--opengl] [--profile=full|plot-d3d11|--plot-d3d11]"; exit 0 }
        "-h"       { Write-Host "Usage: task build:csharp -- [--debug] [--clean] [--no-parallel] [--ccache|--no-ccache] [--ninja] [--unity|--no-unity] [--pch|--no-pch] [--no-vulkan|--vulkan] [--no-sdl|--sdl] [--no-opengl|--opengl] [--profile=full|plot-d3d11|--plot-d3d11]"; exit 0 }
        default    { Write-Error "Unknown option: $arg"; exit 1 }
    }
}

if ($Profile -notin @("full", "plot-d3d11")) {
    throw "Unsupported C# SDK profile: $Profile. Expected 'full' or 'plot-d3d11'."
}
if ($Profile -eq "plot-d3d11" -and $null -eq $TerminCsharpEnableOpenGl) {
    $TerminCsharpEnableOpenGl = "OFF"
}
if ($NoParallel) {
    $BuildJobs = 1
}

function Copy-PlotD3D11ShaderPack {
    param(
        [string]$SourceRoot,
        [string]$DestinationRoot
    )

    $requiredShaderIds = @(
        "termin-engine-present-blit",
        "termin-engine-immediate",
        "termin-engine-tcplot-3d",
        "termin-engine-tcplot-2d-line",
        "termin-engine-tcplot-2d-segments",
        "termin-engine-tcplot-2d-styled-line",
        "termin-engine-tcplot-2d-scatter",
        "termin-engine-tcplot-2d-heatmap",
        "termin-engine-canvas2d-solid",
        "termin-engine-canvas2d-texture",
        "termin-engine-text2d",
        "termin-engine-text2d-sdf",
        "termin-engine-text3d"
    )

    $catalogPath = Join-Path (Join-Path $SourceRoot "builtin_shaders") "engine-shader-catalog.json"
    if (-not (Test-Path $catalogPath)) {
        throw "SDK shader catalog missing: $catalogPath"
    }

    $catalog = Get-Content $catalogPath -Raw | ConvertFrom-Json
    $filteredShaders = @($catalog.shaders | Where-Object { $requiredShaderIds -contains $_.uuid })
    $foundIds = @($filteredShaders | ForEach-Object { $_.uuid })
    $missing = @($requiredShaderIds | Where-Object { $foundIds -notcontains $_ })
    if ($missing.Count -gt 0) {
        throw "SDK shader catalog does not contain required plot shaders: $($missing -join ', ')"
    }

    if (Test-Path $DestinationRoot) {
        Remove-Item -Recurse -Force $DestinationRoot
    }
    $destBuiltin = Join-Path $DestinationRoot "builtin_shaders"
    $destD3D11 = Join-Path (Join-Path $DestinationRoot "shaders") "d3d11"
    New-Item -ItemType Directory -Path $destBuiltin -Force | Out-Null
    New-Item -ItemType Directory -Path $destD3D11 -Force | Out-Null

    $outCatalog = [ordered]@{
        version = $catalog.version
        shaders = $filteredShaders
    }
    # Windows PowerShell 5's UTF8 writer emits a BOM, which the native catalog
    # parser rejects. Keep the installed/relocated runtime catalog plain UTF-8.
    $catalogJson = $outCatalog | ConvertTo-Json -Depth 32
    [IO.File]::WriteAllText((Join-Path $destBuiltin "engine-shader-catalog.json"), $catalogJson, [Text.UTF8Encoding]::new($false))

    $sourceD3D11 = Join-Path (Join-Path $SourceRoot "shaders") "d3d11"
    foreach ($shaderId in $requiredShaderIds) {
        $files = @(
            "$shaderId.vs.cso",
            "$shaderId.vs.cso.layout.json",
            "$shaderId.ps.cso",
            "$shaderId.ps.cso.layout.json"
        )
        foreach ($fileName in $files) {
            $sourceFile = Join-Path $sourceD3D11 $fileName
            if (-not (Test-Path $sourceFile)) {
                throw "Required D3D11 shader artifact missing: $sourceFile"
            }
            Copy-Item -Force $sourceFile $destD3D11
        }
    }
    $fontSource = Join-Path $SourceRoot "fonts\DroidSans.ttf"
    if (-not (Test-Path -LiteralPath $fontSource -PathType Leaf)) {
        throw "Native UI font missing: $fontSource"
    }
    $fontDestination = Join-Path $DestinationRoot "fonts"
    New-Item -ItemType Directory -Force -Path $fontDestination | Out-Null
    Copy-Item -LiteralPath $fontSource -Destination $fontDestination -Force
}

if (-not (Get-Command swig -ErrorAction SilentlyContinue)) {
    throw "swig not found in PATH"
}
if (-not (Get-Command dotnet -ErrorAction SilentlyContinue)) {
    throw "dotnet not found in PATH"
}

Write-Host ""
Write-Host "========================================"
Write-Host "  Building termin-csharp ($BuildType, profile=$Profile)"
Write-Host "========================================"
Write-Host ""

Push-Location (Join-Path $ScriptDir "termin-csharp")
try {
    $buildDir = Join-Path "build" $BuildType

    if ($Clean -and (Test-Path $buildDir)) {
        Remove-Item -Recurse -Force $buildDir
    }

    $runtimeSourceDir = Join-Path (Join-Path (Join-Path (Join-Path $PWD "Termin.Native") "runtimes") "win-x64") "native"
    if (Test-Path $runtimeSourceDir) {
        Get-ChildItem -Path $runtimeSourceDir -File -ErrorAction SilentlyContinue | Remove-Item -Force
    }

    if (-not (Test-Path $buildDir)) {
        New-Item -ItemType Directory -Path $buildDir | Out-Null
    }

    $buildTests = if ($Profile -eq "plot-d3d11") { "OFF" } else { "ON" }
    # The build directory is shared across SDK prefixes/profiles. Cached package
    # *_DIR entries override CMAKE_PREFIX_PATH, so resolve packages again against
    # the SDK just built instead of mixing its wrappers with another SDK's ABI.
    $cmakeArgs = @(
        "-S", ".",
        "-B", $buildDir,
        "-U", "*_DIR",
        "-DCMAKE_BUILD_TYPE=$BuildType",
        "-DCMAKE_PREFIX_PATH=$SdkPrefix",
        "-DTERMIN_CSHARP_BUILD_NATIVE=ON",
        "-DTERMIN_CSHARP_BUILD_MANAGED=ON",
        "-DTERMIN_CSHARP_BUILD_WPF=ON",
        "-DTERMIN_CSHARP_BUILD_TESTS=$buildTests",
        "-DTERMIN_CSHARP_SDK_SHARE_DIR=$SdkPrefix/share/termin",
        "-DTERMIN_CSHARP_PROFILE=$Profile"
    )
    if ($null -ne $TerminCsharpEnableOpenGl) {
        $cmakeArgs += "-DTERMIN_CSHARP_ENABLE_OPENGL=$TerminCsharpEnableOpenGl"
    }
    & cmake @cmakeArgs
    if ($LASTEXITCODE -ne 0) { throw "cmake configure failed" }

    Invoke-TerminCMakeBuild -BuildDir $buildDir -BuildType $BuildType -BuildJobs $BuildJobs
}
finally { Pop-Location }

# Install C# artifacts to SDK
$CsharpSdk = Join-Path $SdkPrefix "csharp"
Write-Host "Installing C# artifacts to $CsharpSdk..."

$runtimeDir = Join-Path (Join-Path (Join-Path $CsharpSdk "runtimes") "win-x64") "native"
$libDir = Join-Path $CsharpSdk "lib"
$sdkShareSource = Join-Path (Join-Path $SdkPrefix "share") "termin"
$csharpShareDest = Join-Path (Join-Path $CsharpSdk "share") "termin"
New-Item -ItemType Directory -Path $runtimeDir -Force | Out-Null
New-Item -ItemType Directory -Path $libDir -Force | Out-Null

# Native bridge and runtime dependencies
$nativeSource = Join-Path (Join-Path (Join-Path (Join-Path (Join-Path $ScriptDir "termin-csharp") "Termin.Native") "runtimes") "win-x64") "native"
if (Test-Path $runtimeDir) {
    Get-ChildItem -Path $runtimeDir -File -ErrorAction SilentlyContinue | Remove-Item -Force
}
if (Test-Path $nativeSource) {
    Copy-Item -Force "$nativeSource\*" $runtimeDir
}

# Managed assemblies
function Copy-ManagedAssembly {
    param(
        [string]$ProjectName,
        [string]$TargetFramework,
        [switch]$LegacyFlatCopy
    )

    $sourcePath = Join-Path (Join-Path (Join-Path (Join-Path (Join-Path $ScriptDir "termin-csharp") $ProjectName) "bin") $BuildType) $TargetFramework
    $assemblyPath = Join-Path $sourcePath "$ProjectName.dll"
    if (-not (Test-Path $assemblyPath)) {
        throw "$ProjectName.dll ($BuildType, $TargetFramework) not found at $assemblyPath. Build termin-csharp first."
    }

    $frameworkLibDir = Join-Path $libDir $TargetFramework
    New-Item -ItemType Directory -Path $frameworkLibDir -Force | Out-Null
    Copy-Item -Force $assemblyPath $frameworkLibDir
    Write-Host "  Copied $ProjectName.dll ($TargetFramework) to $frameworkLibDir"

    if ($LegacyFlatCopy) {
        Copy-Item -Force $assemblyPath $libDir
        Write-Host "  Copied $ProjectName.dll ($TargetFramework) to $libDir"
    }
}

Copy-ManagedAssembly -ProjectName "Termin.Native" -TargetFramework "netstandard2.1" -LegacyFlatCopy
Copy-ManagedAssembly -ProjectName "Termin.Wpf" -TargetFramework "netcoreapp3.1" -LegacyFlatCopy
Copy-ManagedAssembly -ProjectName "Termin.Wpf" -TargetFramework "net8.0-windows"

# Ship the binding sample and its neutral fixture as a relocatable SDK consumer.
$sampleDestination = Join-Path $CsharpSdk "examples\NativeNodeGraphWpf"
New-Item -ItemType Directory -Force -Path $sampleDestination | Out-Null
foreach ($sampleFile in @("NativeNodeGraphWpf.csproj", "Program.cs", "README.md")) {
    Copy-Item -LiteralPath (Join-Path $ScriptDir "termin-csharp\examples\NativeNodeGraphWpf\$sampleFile") -Destination $sampleDestination -Force
}
$fixtureDestination = Join-Path $CsharpSdk "fixtures"
New-Item -ItemType Directory -Force -Path $fixtureDestination | Out-Null
Copy-Item -LiteralPath (Join-Path $ScriptDir "termin-csharp\fixtures\pws.json") -Destination $fixtureDestination -Force

# Copy the source files only. The installed sample resolves the packaged DLLs
# and native resources via -p:TerminSdkRoot without requiring a source checkout.
$plotDemoDestination = Join-Path $CsharpSdk "examples\PlotDemoApp"
New-Item -ItemType Directory -Force -Path $plotDemoDestination | Out-Null
Get-ChildItem -LiteralPath (Join-Path $ScriptDir "termin-csharp\examples\PlotDemoApp") -File |
    Where-Object { $_.Name -eq "PlotDemoApp.csproj" -or $_.Extension -in @(".cs", ".xaml", ".md") } |
    Copy-Item -Destination $plotDemoDestination -Force

# Shader sources and backend artifacts used by tgfx2 renderers and tcplot.
$requiredShareFiles = @(
    (Join-Path (Join-Path $sdkShareSource "builtin_shaders") "engine-shader-catalog.json"),
    (Join-Path (Join-Path (Join-Path $sdkShareSource "shaders") "d3d11") "termin-engine-tcplot-3d.vs.cso"),
    (Join-Path (Join-Path (Join-Path $sdkShareSource "shaders") "d3d11") "termin-engine-text3d.vs.cso")
)
foreach ($required in $requiredShareFiles) {
    if (-not (Test-Path $required)) {
        throw "SDK shader resource missing: $required. Run task build:cpp with D3D11 shader artifacts before task build:csharp."
    }
}
if ($Profile -eq "plot-d3d11") {
    Copy-PlotD3D11ShaderPack -SourceRoot $sdkShareSource -DestinationRoot $csharpShareDest
    Write-Host "  Copied plot-only D3D11 shader resources to $csharpShareDest"
} else {
    if (Test-Path $csharpShareDest) {
        Remove-Item -Recurse -Force $csharpShareDest
    }
    New-Item -ItemType Directory -Path $csharpShareDest -Force | Out-Null
    Copy-Item -Recurse -Force (Join-Path $sdkShareSource "*") $csharpShareDest
    Write-Host "  Copied Termin shader resources to $csharpShareDest"
}

Write-Host ""
Write-Host "========================================"
Write-Host "  termin-csharp build complete"
Write-Host "========================================"
