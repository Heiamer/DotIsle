#Requires -Version 5.1
Set-StrictMode -Version Latest
$ErrorActionPreference = 'Stop'

$env:PYTHONUTF8 = '1'
$env:PYTHONIOENCODING = 'utf-8'

$repoRoot = Split-Path -Parent $PSScriptRoot
$gateScript = Join-Path $repoRoot 'tools/gate.py'

if (-not (Test-Path -LiteralPath $gateScript)) {
    Write-Error "Unified gate script not found: $gateScript"
    exit 1
}

$pythonCmd = Get-Command python -ErrorAction SilentlyContinue
if (-not $pythonCmd) {
    $pythonCmd = Get-Command python3 -ErrorAction SilentlyContinue
}
if (-not $pythonCmd) {
    Write-Error 'Python interpreter (python/python3) not found in PATH.'
    exit 1
}

& $pythonCmd.Source $gateScript @args
exit $LASTEXITCODE
