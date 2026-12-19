# AGENTS.md

This file documents the local verification commands that mirror `.github/workflows/ci.yml`. Run the relevant suite(s) before pushing changes or opening a pull request targeting `main`.

## CI Overview

`.github/workflows/ci.yml` runs three parallel jobs on every `pull_request` to `main`, `push` to `main`, and `workflow_dispatch`:

- `python-tests` (`ubuntu-latest`)
- `cpp-build-test` (`windows-latest`)
- `go-center-test` (`windows-latest`)

Keep these job names stable so they can be enforced as required branch-protection checks.

---

## 1. Python Unit Tests (`python-tests`)

Requires Python 3.12 and `bsdtar` (on Debian/Ubuntu: `sudo apt-get update && sudo apt-get install -y --no-install-recommends libarchive-tools`; on Windows, `C:\Windows\System32\tar.exe` is used automatically). Without `bsdtar`, 7 tests in `tests/test_prebuilt_release.py` will skip.

Run both suites from the repository root:

```bash
python -m unittest discover -s tests -p "test_*.py" -v
PYTHONPATH=sdk/python python -m unittest discover -s sdk/python/tests -p "test_*.py" -v
```

On Windows PowerShell:

```powershell
python -m unittest discover -s tests -p "test_*.py" -v
$env:PYTHONPATH = "sdk/python"
python -m unittest discover -s sdk/python/tests -p "test_*.py" -v
```

---

## 2. C++23 Native Core Build & CTest (`cpp-build-test`)

Requires Windows x64, MSVC (Visual Studio 2022), CMake >= 3.25, and the Windows 10/11 SDK (`fxc.exe`).

Run from the repository root in PowerShell:

```powershell
# 1. Verify locked crystal.hlsl shader SHA-256
$hash = (Get-FileHash 'Cpp/island-core/shaders/crystal.hlsl' -Algorithm SHA256).Hash
if ($hash -ne '2D0DC9B2387C940DF35F32347C308656CE0D9F73C07CB6891137B86D896C82F3') {
  throw "crystal.hlsl checksum mismatch: $hash"
}

# 2. Configure, build all Release and CTest targets, and run CTest (5 suites)
cmake -S Cpp/island-core -B Cpp/island-core/build-native -A x64
cmake --build Cpp/island-core/build-native --config Release --target LyricIsland DotIsle.Updater dotisle_core dotisle_desktop lyrics_test activity_test persistent_test idle_and_taskbar_test
ctest --test-dir Cpp/island-core/build-native -C Release --output-on-failure
```

CTest runs all 5 suites: `lyrics`, `module`, `activities`, `persistent`, and `idle_and_taskbar`.

---

## 3. Go/MyGo Control Center Checks (`go-center-test`)

Requires Windows x64 and Go `1.27.3`. Never run a bare `go build` in `Go/settings-center` without first generating the patched MyGo `.mod` file via `cmd/mygo-patch` and passing `-tags=dotisle_mygo_fontfile`.

### Recommended wrapper script

```cmd
cmd /c "cd /d Go\settings-center && build.cmd"
```

### Equivalent step-by-step commands (PowerShell, from `Go/settings-center`)

```powershell
# 1. Check formatting
$unformatted = @(gofmt -l .)
if ($unformatted.Count -ne 0) { throw "gofmt would rewrite: $($unformatted -join ', ')" }

# 2. Generate patched MyGo modfile
$modFile = Join-Path $env:TEMP 'dotisle-center/center.mod'
go run ./cmd/mygo-patch -out $modFile

# 3. Vet, build, and run package + hardware-only regression tests
$buildFlags = @("-modfile=$modFile", '-tags=dotisle_mygo_fontfile')
go vet @buildFlags ./...
go build @buildFlags -trimpath -ldflags "-s -w -H=windowsgui" -o LyricIsland.Center.exe .
go test @buildFlags -count=1 -timeout=120s ./...
go test "-modfile=$modFile" -count=1 -timeout=30s github.com/egoist/mygo/ui -run TestDotIsleHardwareOnly
```
