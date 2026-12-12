#!/usr/bin/env pwsh
# Cross-platform clean inventory is owned by clean_inventory.py.

$ErrorActionPreference = "Stop"
# Validate the complete argument list. A basic param block leaves unknown
# switches (including --dry-run) in $args and would run a real clean.
$DryRun = $false
$IncludeSdk = $false
$Help = $false
foreach ($argument in $args) {
    switch ($argument) {
        "-DryRun"      { $DryRun = $true }
        "--dry-run"    { $DryRun = $true }
        "-IncludeSdk"  { $IncludeSdk = $true }
        "--include-sdk" { $IncludeSdk = $true }
        "-h"           { $Help = $true }
        "-Help"        { $Help = $true }
        "--help"       { $Help = $true }
        default        { throw "Unknown argument for task clean: $argument" }
    }
}

if ($Help) {
    Write-Host "Usage: task clean -- [--dry-run] [--include-sdk]"
    Write-Host "       task clean -- [-DryRun] [-IncludeSdk]"
    Write-Host ""
    Write-Host "  --dry-run      Show what would be removed without deleting"
    Write-Host "  --include-sdk  Also remove repository and per-user SDK directories"
    exit 0
}

$Root = Split-Path -Parent (Split-Path -Parent (Split-Path -Parent $MyInvocation.MyCommand.Path))
$Inventory = Join-Path $Root "scripts\maintenance\clean_inventory.py"
$InventoryArguments = @()
if ($DryRun) {
    $InventoryArguments += "--dry-run"
}
if ($IncludeSdk) {
    $InventoryArguments += "--include-sdk"
}
$PythonCommand = $null
$PythonArguments = @()
if ($env:PYTHON_BIN -and -not $IncludeSdk) {
    $PythonCommand = Get-Command $env:PYTHON_BIN -ErrorAction SilentlyContinue | Select-Object -First 1
}
if (-not $PythonCommand) {
    $PythonCommand = Get-Command py -CommandType Application -ErrorAction SilentlyContinue | Select-Object -First 1
    if ($PythonCommand) {
        $PythonArguments += "-3"
    }
}
if (-not $PythonCommand) {
    $PythonCommand = Get-Command python -CommandType Application -ErrorAction SilentlyContinue | Select-Object -First 1
}
if (-not $PythonCommand -and -not $IncludeSdk) {
    $BundledPython = Join-Path $Root "sdk\bin\termin_python.exe"
    if (Test-Path -LiteralPath $BundledPython -PathType Leaf) {
        $PythonCommand = Get-Command $BundledPython -ErrorAction SilentlyContinue | Select-Object -First 1
    }
}
if (-not $PythonCommand) {
    Write-Error "Python 3 is required to compute the clean inventory."
    exit 1
}

$PythonExecutable = $PythonCommand.Source
& $PythonExecutable @PythonArguments $Inventory @InventoryArguments
exit $LASTEXITCODE
