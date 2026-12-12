$ErrorActionPreference = "Stop"

$ScriptDir = Split-Path -Parent $MyInvocation.MyCommand.Path
$PythonCommand = if ($env:PYTHON_BIN) { $env:PYTHON_BIN } else { "python" }

& $PythonCommand (Join-Path $ScriptDir "smoke-relocated-sdk.py") @args
if ($LASTEXITCODE -ne 0) {
    throw "Relocated SDK smoke failed with exit code $LASTEXITCODE"
}
