# AGENTS.md

Instructions for contributors and coding agents working in `Heiamer/DotIsle`.

## Repository Layout

- `Cpp/island-core/` — Windows C++23 native core (`src/`, `include/`, `tests/`, `shaders/`). Vendored code lives in `Cpp/island-core/third_party/` and must not be reformatted.
- `Go/settings-center/` — Go/MyGo hardware-only control center. Module package directories are `cmd`, `consent`, `desktop`, `docs`, `island`, `localapi`, `lyrics`, `mailbox`, `prefs`, `themes`, `ui` plus root `*.go` files. Untracked A/B render directories (`text-super`, `font-ab`, `text-macos-ab`) are excluded from formatting checks.
- `build/`, `e2e/`, `examples/plugins/`, `sdk/python/`, `tests/`, `tools/` — Python tooling, SDK (`requires-python = ">=3.9"`), E2E harnesses, and verification scripts.
- `.github/workflows/` — GitHub Actions CI and release workflows.

## Guardrails

- Do **not** disable or weaken MSVC `/W4` or `/permissive-` in `Cpp/island-core/CMakeLists.txt`.
- Do **not** weaken `go vet`, `go test ./...`, or `TestDotIsleHardwareOnly` checks.
- Do **not** reformat `Cpp/island-core/third_party/` or untracked Go A/B render directories (`text-super`, `font-ab`, `text-macos-ab`).
- Keep `Go/**/*.go` line endings as LF (enforced by `.gitattributes` and `.editorconfig`).

## Pre-commit Hooks

Install and run all configured hooks (YAML/JSON syntax, `ruff`, `clang-format`, package-scoped `gofmt`, and `go vet`):

```bash
pip install pre-commit
pre-commit install
pre-commit run --all-files
```

## Python (`ruff` and Unit Tests)

Root configuration lives in `ruff.toml` (`target-version = "py39"`).

Strict check commands (matching CI):

```bash
ruff check build e2e examples/plugins sdk/python tests tools
ruff format --check build e2e examples/plugins sdk/python tests tools
```

Auto-format locally:

```bash
ruff format build e2e examples/plugins sdk/python tests tools
```

Run Python unit tests:

```bash
PYTHONPATH=sdk/python python3 -m unittest discover -s sdk/python/tests -v
python3 -m unittest discover -s tests -p "test_*.py" -v
```

## C++23 (`clang-format` and CMake/CTest)

Root configuration lives in `.clang-format` (`Standard: Latest` for C++23, `SortIncludes: Never`). `Cpp/island-core/third_party/.clang-format` disables formatting for vendored code.

Strict format check on Linux/macOS (bash):

```bash
mapfile -t cpp_files < <(git ls-files 'Cpp/island-core/src' 'Cpp/island-core/include' 'Cpp/island-core/tests' | grep -E '\.(c|cc|cpp|cxx|h|hh|hpp|hxx)$')
clang-format --style=file --dry-run --Werror "${cpp_files[@]}"
```

Strict format check on Windows (PowerShell):

```powershell
$cppFiles = @(Get-ChildItem -Path 'Cpp/island-core/src','Cpp/island-core/include','Cpp/island-core/tests' -File -Include '*.c','*.cc','*.cpp','*.cxx','*.h','*.hh','*.hpp','*.hxx' | ForEach-Object FullName)
clang-format --style=file --dry-run --Werror @cppFiles
```

Auto-format locally (replace `--dry-run --Werror` with `-i`).

Build and run CTest on Windows (MSVC + Windows SDK):

```powershell
cmake -S Cpp/island-core -B build-cpp -A x64
cmake --build build-cpp --config Release --target LyricIsland DotIsle.Updater dotisle_core dotisle_desktop lyrics_test activity_test persistent_test idle_and_taskbar_test
ctest --test-dir build-cpp -C Release --output-on-failure
```

## Go (`Go/settings-center`)

On Windows, run the full local verification script (package-scoped `gofmt`, `mygo-patch`, `go vet`, `go build`, `go test ./...`, and `TestDotIsleHardwareOnly`):

```cmd
Go\settings-center\build.cmd
```

Cross-platform `gofmt` (module packages only) and `go vet` (used by `pre-commit` and CI):

```bash
python3 tools/pre_commit_go.py gofmt
python3 tools/pre_commit_go.py vet
```

Direct Go commands inside `Go/settings-center` (Windows PowerShell, matching `.github/workflows/windows-cpp-release.yml`):

```powershell
$fmtDirs = @('cmd','consent','desktop','docs','island','localapi','lyrics','mailbox','prefs','themes','ui')
$fmtRoot = @(Get-ChildItem -File -Filter '*.go' | ForEach-Object Name)
gofmt -l @fmtRoot @fmtDirs
go run ./cmd/mygo-patch -out "$env:TEMP\dotisle-center\center.mod"
go vet -modfile="$env:TEMP\dotisle-center\center.mod" -tags=dotisle_mygo_fontfile ./...
go test -modfile="$env:TEMP\dotisle-center\center.mod" -tags=dotisle_mygo_fontfile -count=1 -timeout=120s ./...
go test -modfile="$env:TEMP\dotisle-center\center.mod" -count=1 -timeout=30s github.com/egoist/mygo/ui -run TestDotIsleHardwareOnly
```
