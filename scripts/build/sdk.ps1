#!/usr/bin/env pwsh
# Build the SDK through the shared Python orchestrator.

$ErrorActionPreference = "Stop"

$ScriptDir = Split-Path -Parent (Split-Path -Parent (Split-Path -Parent $MyInvocation.MyCommand.Path))
. (Join-Path $ScriptDir "scripts\Normalize-WindowsSdkPermissions.ps1")

$pythonCommand = $null
if ($env:PYTHON_BIN) {
    $pythonCommand = Get-Command $env:PYTHON_BIN -ErrorAction SilentlyContinue
}
if (-not $pythonCommand -and $env:PYTHON_EXECUTABLE) {
    $pythonCommand = Get-Command $env:PYTHON_EXECUTABLE -ErrorAction SilentlyContinue
}
if (-not $pythonCommand) {
    $pythonCommand = Get-Command python -ErrorAction SilentlyContinue
}
if (-not $pythonCommand) {
    $pythonCommand = Get-Command python3 -ErrorAction SilentlyContinue
}
if (-not $pythonCommand) {
    throw "Python executable not found in PATH"
}

$orchestratorArgs = @($args)
$dryRun = $orchestratorArgs -contains "--dry-run"
$sdkProfile = "full"
for ($index = 0; $index -lt $orchestratorArgs.Count; $index++) {
    $arg = $orchestratorArgs[$index]
    if ($arg -like "--profile=*") {
        $sdkProfile = $arg.Substring("--profile=".Length)
    } elseif ($arg -eq "--profile" -and $index + 1 -lt $orchestratorArgs.Count) {
        $sdkProfile = $orchestratorArgs[$index + 1]
        $index++
    }
}
$oldPythonPath = $env:PYTHONPATH
$env:PYTHONPATH = (Join-Path $ScriptDir "core/termin-build-tools")
if ($oldPythonPath) {
    $env:PYTHONPATH = "$env:PYTHONPATH$([IO.Path]::PathSeparator)$oldPythonPath"
}

& $pythonCommand.Source -m termin_build.sdk --repo-root $ScriptDir build @orchestratorArgs
if ($LASTEXITCODE -ne 0) {
    exit $LASTEXITCODE
}
if ($dryRun -or $orchestratorArgs -contains "--help" -or $orchestratorArgs -contains "-h") {
    exit 0
}

$sdkPrefix = if ($env:SDK_PREFIX) {
    $env:SDK_PREFIX
} else {
    $profilesPath = Join-Path $ScriptDir "build-system\sdk-profiles.json"
    $profiles = Get-Content -LiteralPath $profilesPath -Raw | ConvertFrom-Json
    $profile = $profiles.profiles |
        Where-Object { $_.id -eq $sdkProfile } |
        Select-Object -First 1
    if (-not $profile) {
        throw "SDK profile is missing from ${profilesPath}: $sdkProfile"
    }
    if ([string]::IsNullOrWhiteSpace($profile.sdk_prefix)) {
        throw "SDK profile has no sdk_prefix in ${profilesPath}: $sdkProfile"
    }
    Join-Path $ScriptDir $profile.sdk_prefix
}
Enable-TerminSdkInheritedPermissions -SdkPrefix $sdkPrefix

if ($sdkProfile -eq "full") {
    $launcherPath = Join-Path $sdkPrefix "bin\termin_launcher.exe"
    if (-not (Test-Path $launcherPath -PathType Leaf)) {
        throw "SDK launcher is missing after build: $launcherPath"
    }
    Write-Host "+ verify launcher bundled Python layout"
    & $launcherPath --termin-python-layout-smoke
    if ($LASTEXITCODE -ne 0) {
        throw "SDK launcher bundled Python layout smoke failed with exit code $LASTEXITCODE"
    }
}
