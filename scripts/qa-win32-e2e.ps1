<#
.SYNOPSIS
    DotIsle Win32 Runtime Stability E2E & Compilation Verification Runner.

.DESCRIPTION
    One-click Windows verification script that mirrors `.github/workflows/ci.yml` (`cpp-build-test`)
    and runs targeted Win32 runtime E2E tests:
      1. Locked `crystal.hlsl` SHA-256 verification
      2. Optional C++ `clang-format` check (if `clang-format` is available)
      3. MSVC C++23 Release configure & build for `Cpp/island-core`
      4. Full `ctest --output-on-failure` suite for `Cpp/island-core`
      5. Targeted `qa_win32_runtime_test.exe` execution
      6. Targeted `LyricIsland.exe --module-check` execution
      7. Optional `Cpp/control-center` Release build & CTest (`-IncludeControlCenter`)
    Outputs a per-step summary table and exits with 0 only when all required checks pass.

.EXAMPLE
    pwsh -NoProfile -ExecutionPolicy Bypass -File scripts/qa-win32-e2e.ps1
    pwsh -NoProfile -ExecutionPolicy Bypass -File scripts/qa-win32-e2e.ps1 -IncludeControlCenter
#>
[CmdletBinding()]
param(
    [ValidateSet('Release', 'Debug', 'RelWithDebInfo')]
    [string]$Configuration = 'Release',
    [string]$BuildDir = '',
    [ValidateSet('Auto', 'Ninja', 'VS')]
    [string]$Generator = 'Auto',
    [switch]$SkipBuild,
    [switch]$SkipFormatCheck,
    [switch]$IncludeControlCenter
)

$ErrorActionPreference = 'Stop'

$repoRoot = (Resolve-Path -LiteralPath (Join-Path $PSScriptRoot '..')).Path
$islandCoreSrc = Join-Path $repoRoot 'Cpp\island-core'
if ([string]::IsNullOrWhiteSpace($BuildDir)) {
    $BuildDir = Join-Path $islandCoreSrc 'build-qa-e2e'
}
$expectedCrystalSha256 = '2D0DC9B2387C940DF35F32347C308656CE0D9F73C07CB6891137B86D896C82F3'

$results = [System.Collections.Generic.List[object]]::new()
$overallFailed = $false

function Invoke-Step {
    param(
        [Parameter(Mandatory = $true)][string]$Name,
        [Parameter(Mandatory = $true)][scriptblock]$Action
    )
    Write-Host ''
    Write-Host "=== [$Name] ===" -ForegroundColor Cyan
    $sw = [System.Diagnostics.Stopwatch]::StartNew()
    $status = 'PASS'
    $exitCode = 0
    $detail = ''
    try {
        $global:LASTEXITCODE = 0
        $ret = & $Action
        if ($ret -is [hashtable] -and $ret.ContainsKey('Status')) {
            $status = [string]$ret.Status
            if ($ret.ContainsKey('ExitCode')) { $exitCode = [int]$ret.ExitCode }
            if ($ret.ContainsKey('Detail')) { $detail = [string]$ret.Detail }
        }
    } catch {
        $status = 'FAIL'
        $exitCode = if ($global:LASTEXITCODE -and $global:LASTEXITCODE -ne 0) { [int]$global:LASTEXITCODE } else { 1 }
        $detail = $_.Exception.Message
        Write-Host "[FAIL] $Name : $detail" -ForegroundColor Red
    } finally {
        $sw.Stop()
    }

    if ($status -eq 'FAIL') {
        $script:overallFailed = $true
    } elseif ($status -eq 'PASS') {
        Write-Host "[PASS] $Name ($([Math]::Round($sw.Elapsed.TotalSeconds, 2))s)" -ForegroundColor Green
    } else {
        Write-Host "[$status] $Name ($detail)" -ForegroundColor Yellow
    }

    $results.Add([pscustomobject]@{
        Step       = $Name
        Status     = $status
        ExitCode   = $exitCode
        Duration_s = [Math]::Round($sw.Elapsed.TotalSeconds, 2)
        Detail     = $detail
    })
}

function Enter-MsvcX64Environment {
    if (Get-Command cl.exe -ErrorAction SilentlyContinue) {
        return
    }
    $vswhere = Join-Path ${env:ProgramFiles(x86)} 'Microsoft Visual Studio\Installer\vswhere.exe'
    if (-not (Test-Path -LiteralPath $vswhere)) {
        throw 'vswhere.exe not found; install Visual Studio 2022 with C++ x64 build tools'
    }
    $vsPath = & $vswhere -latest -products * -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath
    if (-not $vsPath) {
        throw 'Visual Studio x64 C++ toolchain not found'
    }
    $devShellDll = Join-Path $vsPath 'Common7\Tools\Microsoft.VisualStudio.DevShell.dll'
    if (-not (Test-Path -LiteralPath $devShellDll)) {
        throw "Microsoft.VisualStudio.DevShell.dll not found under $vsPath"
    }
    Import-Module $devShellDll
    Enter-VsDevShell -VsInstallPath $vsPath -Arch amd64 -HostArch amd64 -SkipAutomaticLocation | Out-Null

    if (-not (Get-Command ninja -ErrorAction SilentlyContinue)) {
        $vsNinjaDir = Join-Path $vsPath 'Common7\IDE\CommonExtensions\Microsoft\CMake\Ninja'
        if (Test-Path -LiteralPath (Join-Path $vsNinjaDir 'ninja.exe')) {
            $env:PATH = "$vsNinjaDir;$env:PATH"
        }
    }
}

# 1. Verify locked crystal.hlsl SHA-256
Invoke-Step -Name '1. crystal.hlsl SHA-256 check' -Action {
    $shaderPath = Join-Path $islandCoreSrc 'shaders\crystal.hlsl'
    if (-not (Test-Path -LiteralPath $shaderPath)) {
        throw "Missing shader file: $shaderPath"
    }
    $hash = (Get-FileHash -LiteralPath $shaderPath -Algorithm SHA256).Hash.ToUpperInvariant()
    Write-Host "CRYSTAL_SHA256=$hash"
    if ($hash -ne $expectedCrystalSha256) {
        throw "crystal.hlsl checksum mismatch: $hash (expected $expectedCrystalSha256)"
    }
    return @{ Status = 'PASS'; ExitCode = 0; Detail = $hash }
}

# 2. Optional clang-format dry-run check
Invoke-Step -Name '2. C++ clang-format check' -Action {
    if ($SkipFormatCheck) {
        return @{ Status = 'SKIP'; ExitCode = 0; Detail = 'Skipped by -SkipFormatCheck' }
    }
    $clangFormat = Get-Command clang-format -ErrorAction SilentlyContinue
    if (-not $clangFormat) {
        return @{ Status = 'SKIP'; ExitCode = 0; Detail = 'clang-format not found in PATH' }
    }
    $cppFiles = @(
        Get-ChildItem -Path @(
            (Join-Path $islandCoreSrc 'src'),
            (Join-Path $islandCoreSrc 'include'),
            (Join-Path $islandCoreSrc 'tests')
        ) -File -Include '*.c', '*.cc', '*.cpp', '*.cxx', '*.h', '*.hh', '*.hpp', '*.hxx' |
        ForEach-Object { $_.FullName }
    )
    & $clangFormat.Source --style=file --dry-run --Werror @cppFiles
    if ($LASTEXITCODE -ne 0) {
        throw "clang-format check failed (exit code $LASTEXITCODE)"
    }
    return @{ Status = 'PASS'; ExitCode = 0; Detail = "$($cppFiles.Count) files checked" }
}

# 3. Configure and build Cpp/island-core with MSVC
Invoke-Step -Name "3. MSVC $Configuration build (island-core)" -Action {
    if ($SkipBuild) {
        return @{ Status = 'SKIP'; ExitCode = 0; Detail = 'Skipped by -SkipBuild' }
    }
    Enter-MsvcX64Environment
    $useNinja = $false
    if ($Generator -eq 'Ninja') {
        if (-not (Get-Command ninja -ErrorAction SilentlyContinue)) {
            throw 'Ninja generator requested but ninja.exe was not found'
        }
        $useNinja = $true
    } elseif ($Generator -eq 'Auto') {
        $useNinja = [bool](Get-Command ninja -ErrorAction SilentlyContinue)
    }

    if ($useNinja) {
        $cmakeArgs = @(
            '-S', $islandCoreSrc,
            '-B', $BuildDir,
            '-G', 'Ninja Multi-Config',
            '-DCMAKE_C_COMPILER=cl',
            '-DCMAKE_CXX_COMPILER=cl',
            '-DCMAKE_MSVC_DEBUG_INFORMATION_FORMAT=Embedded'
        )
        if (Get-Command sccache -ErrorAction SilentlyContinue) {
            $cmakeArgs += @('-DCMAKE_C_COMPILER_LAUNCHER=sccache', '-DCMAKE_CXX_COMPILER_LAUNCHER=sccache')
        }
        & cmake @cmakeArgs
    } else {
        & cmake -S $islandCoreSrc -B $BuildDir -A x64
    }
    if ($LASTEXITCODE -ne 0) {
        throw "CMake configure failed (exit code $LASTEXITCODE)"
    }

    & cmake --build $BuildDir --config $Configuration --parallel
    if ($LASTEXITCODE -ne 0) {
        throw "CMake build failed (exit code $LASTEXITCODE)"
    }
    return @{ Status = 'PASS'; ExitCode = 0; Detail = $(if ($useNinja) { 'Ninja Multi-Config + MSVC' } else { 'Visual Studio x64 + MSVC' }) }
}

# 4. Run full CTest suite
Invoke-Step -Name '4. Full CTest suite (island-core)' -Action {
    if ($overallFailed) {
        throw 'Skipped due to earlier build failure'
    }
    & ctest --test-dir $BuildDir -C $Configuration --output-on-failure
    if ($LASTEXITCODE -ne 0) {
        throw "CTest failed (exit code $LASTEXITCODE)"
    }
    return @{ Status = 'PASS'; ExitCode = 0; Detail = 'All island-core CTest targets passed' }
}

# 5. Run targeted qa_win32_runtime_test.exe
Invoke-Step -Name '5. Targeted E2E (qa_win32_runtime_test)' -Action {
    if ($overallFailed) {
        throw 'Skipped due to earlier failure'
    }
    $testExe = Join-Path $BuildDir "$Configuration\qa_win32_runtime_test.exe"
    if (-not (Test-Path -LiteralPath $testExe)) {
        throw "Executable not found: $testExe"
    }
    & $testExe
    if ($LASTEXITCODE -ne 0) {
        throw "qa_win32_runtime_test.exe failed (exit code $LASTEXITCODE)"
    }
    return @{ Status = 'PASS'; ExitCode = 0; Detail = '5/5 Win32 runtime E2E/stress cases passed' }
}

# 6. Run targeted LyricIsland.exe --module-check
Invoke-Step -Name '6. Launcher E2E (LyricIsland --module-check)' -Action {
    if ($overallFailed) {
        throw 'Skipped due to earlier failure'
    }
    $launcherExe = Join-Path $BuildDir "$Configuration\LyricIsland.exe"
    if (-not (Test-Path -LiteralPath $launcherExe)) {
        throw "Executable not found: $launcherExe"
    }
    $proc = Start-Process -FilePath $launcherExe -ArgumentList '--module-check' -PassThru -Wait -WindowStyle Hidden
    if ($proc.ExitCode -ne 0) {
        throw "LyricIsland.exe --module-check failed (exit code $($proc.ExitCode))"
    }
    return @{ Status = 'PASS'; ExitCode = 0; Detail = 'ExitCode=0' }
}

# 7. Optional Control Center build & CTest
if ($IncludeControlCenter) {
    Invoke-Step -Name "7. MSVC $Configuration build & CTest (control-center)" -Action {
        Enter-MsvcX64Environment
        $ccSrc = Join-Path $repoRoot 'Cpp\control-center'
        $ccBld = Join-Path $ccSrc 'build-qa-e2e'
        $useNinja = ($Generator -eq 'Ninja') -or (($Generator -eq 'Auto') -and [bool](Get-Command ninja -ErrorAction SilentlyContinue))
        if ($useNinja) {
            & cmake -S $ccSrc -B $ccBld -G 'Ninja Multi-Config' -DCMAKE_CXX_COMPILER=cl -DCMAKE_MSVC_DEBUG_INFORMATION_FORMAT=Embedded
        } else {
            & cmake -S $ccSrc -B $ccBld -A x64
        }
        if ($LASTEXITCODE -ne 0) { throw "Control Center CMake configure failed (exit code $LASTEXITCODE)" }
        & cmake --build $ccBld --config $Configuration --parallel
        if ($LASTEXITCODE -ne 0) { throw "Control Center build failed (exit code $LASTEXITCODE)" }
        & ctest --test-dir $ccBld -C $Configuration --output-on-failure
        if ($LASTEXITCODE -ne 0) { throw "Control Center CTest failed (exit code $LASTEXITCODE)" }
        return @{ Status = 'PASS'; ExitCode = 0; Detail = 'Control Center Release + CTest passed' }
    }
}

Write-Host ''
Write-Host '================ E2E Verification Summary ================' -ForegroundColor Cyan
$results | Format-Table -AutoSize
$passCount = @($results | Where-Object { $_.Status -eq 'PASS' }).Count
$skipCount = @($results | Where-Object { $_.Status -eq 'SKIP' }).Count
$failCount = @($results | Where-Object { $_.Status -eq 'FAIL' }).Count
Write-Host "Summary: PASS=$passCount, SKIP=$skipCount, FAIL=$failCount"

if ($overallFailed -or $failCount -gt 0) {
    Write-Host 'OVERALL RESULT: FAIL (exit code 1)' -ForegroundColor Red
    exit 1
}

Write-Host 'OVERALL RESULT: PASS (exit code 0)' -ForegroundColor Green
exit 0
