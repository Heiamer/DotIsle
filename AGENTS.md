# AGENTS.md

Instructions for contributors and coding agents working in `Heiamer/DotIsle`. This file documents the repository layout, guardrails, pre-commit hooks, and local verification commands that mirror `.github/workflows/ci.yml`, `.github/workflows/lint.yml`, and `.github/workflows/windows-cpp-release.yml`. Run the relevant suite(s) before pushing changes or opening a pull request targeting `main`.

## CI Overview

- `.github/workflows/ci.yml` runs three parallel jobs on every `pull_request` to `main`, `push` to `main`, and `workflow_dispatch`:
  - `python-tests` (`ubuntu-latest`)
  - `cpp-build-test` (`windows-latest`)
  - `go-center-test` (`windows-latest`)
  - Keep these job names stable so they can be enforced as required branch-protection checks.
- `.github/workflows/lint.yml` runs strict Python (`ruff`), C++ (`clang-format`), and Go (package-scoped `gofmt` and `go vet`) lint/format checks on every `pull_request` and `push` to `main`.

## Repository Layout

- `Cpp/island-core/` — Windows C++23 native core (`src/`, `include/`, `tests/`, `shaders/`). Vendored code lives in `Cpp/island-core/third_party/` and must not be reformatted.
- `Go/settings-center/` — Go control center & headless `--lyrics-worker` (`LyricIsland.Center.exe`). Module package directories are `applog`, `cmd`, `consent`, `couimotion`, `desktop`, `diagnostics`, `docs`, `i18n`, `island`, `localapi`, `lyrics`, `mailbox`, `prefs`, `themes`, `ui` plus root `*.go` files. Untracked A/B render directories (`text-super`, `font-ab`, `text-macos-ab`) are excluded from formatting checks.
- `build/`, `e2e/`, `examples/plugins/`, `sdk/python/`, `tests/`, `tools/` — Python tooling, SDK (`requires-python = ">=3.9"`), E2E harnesses, and verification scripts.
- `.github/workflows/` — GitHub Actions CI and release workflows.

## Guardrails

- Do **not** disable or weaken MSVC `/W4` or `/permissive-` in `Cpp/island-core/CMakeLists.txt`.
- Do **not** weaken `go vet`, `go test ./...`, or `TestDotIsleHardwareOnly` checks.
- Do **not** reformat `Cpp/island-core/third_party/` or untracked Go A/B render directories (`text-super`, `font-ab`, `text-macos-ab`).
- Keep `Go/**/*.go` line endings as LF (enforced by `.gitattributes` and `.editorconfig`).

## 高危代码模式门禁与防回归规范

`tools/pr_gate.py` 中的 `high-risk-code-patterns` 规则会对本次 PR Diff 中 `Cpp/` 目录下**非测试文件**的新增代码行（自动跳过 `Cpp/*/tests/`、`*test*.cpp`、`*test*.h`、删除行 `-` 与单行 `//` 注释）执行静态扫描，防止高危 C++ 模式回归：

- **阻断级红线（`FAIL`，硬拦截合入）**：
  - `CreateProcessW` / `CreateProcessA` 调用中显式传入 `bInheritHandles = TRUE`（存在跨进程句柄继承泄漏风险）。
    - **推荐替代写法**：显式传入 `/*bInheritHandles=*/FALSE`；仅在确需定向继承且配合 `PROC_THREAD_ATTRIBUTE_HANDLE_LIST` 白名单时单独评审。
  - 无边界不安全 C 字符串函数：`gets(`、`sprintf(`、`strcpy(`、`strcat(`（含 `std::` 前缀，不含 `snprintf`/`strncpy`/`strncat`）。
    - **推荐替代写法**：优先使用 `std::format`、`std::string` / `std::wstring`，或带显式缓冲区长度校验的安全封装。
- **告警级提醒（`WARN`，在 `GITHUB_STEP_SUMMARY` 与 PR 评论中高亮提示但不阻塞合入；传入 `--strict-high-risk-patterns` 时升级为 `FAIL`）**：
  - 新增 `std::snprintf(` / `snprintf(` 调用。
    - **推荐替代写法**：优先使用 `std::format` 或安全字符串封装；若必须使用 `snprintf`，务必校验返回值（`ret < 0 || ret >= buf_size`）以防静默截断。
  - 新增裸 `std::thread` 构造且邻近上下文未见 `try` 异常保护（后台线程未捕获异常会直接触发 `std::terminate` 进程崩溃）。
    - **推荐替代写法**：在线程入口 Lambda / 函数最外层使用 `try { ... } catch (const std::exception& e) { ... } catch (...) { ... }` 兜底记录日志，避免异常逃逸。

---

## Pre-commit Hooks

Install and run all configured hooks (YAML/JSON syntax, `ruff`, `clang-format`, package-scoped `gofmt`, and `go vet`):

```bash
pip install pre-commit
pre-commit install
pre-commit run --all-files
```

---

## 1. Python (`ruff` and `python-tests`)

Root lint/format configuration lives in `ruff.toml` (`target-version = "py39"`).

### Lint and format checks (matching CI)

```bash
ruff check build e2e examples/plugins sdk/python tests tools
ruff format --check build e2e examples/plugins sdk/python tests tools
```

Auto-format locally:

```bash
ruff format build e2e examples/plugins sdk/python tests tools
```

### Unit tests (`python-tests`)

Requires Python 3.12 and `bsdtar` (on Debian/Ubuntu: `sudo apt-get update && sudo apt-get install -y --no-install-recommends libarchive-tools`; on Windows, `C:\Windows\System32\tar.exe` is used automatically).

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

### Localization catalog check (`locale-check`)

Validate bidirectional key and placeholder parity across `Assets/Locales/*.json`:

```bash
python3 tools/check_locales.py
```

### Release manifest signature and E2E gate verification

Cross-verify a detached `.sig` against active `kPinnedManifestKeys` in `Cpp/island-core/src/updater_security.h`:

```bash
python3 build/sign_manifest.py verify \
  --manifest publish/public-release/LyricIsland-<version>-SHA256.txt \
  --signature publish/public-release/LyricIsland-<version>-SHA256.txt.sig \
  --pinned-header Cpp/island-core/src/updater_security.h
```

Run the release E2E gate locally (strict mode rejects `dotisle-ota-ephemeral`; pass `--allow-ephemeral-sig` only for non-strict verify-only draft runs without `OTA_MANIFEST_SIGNING_KEY_PEM`):

```bash
python3 build/e2e_cpp_release.py \
  --repo . \
  --version <version> \
  --assets publish/public-release

# Anonymous three-mirror verification (always strict against kPinnedManifestKeys)
python3 build/e2e_cpp_release.py \
  --repo . \
  --version <version> \
  --assets publish/public-release \
  --public github gitcode gitee
```

---

## 2. C++23 Native Core (`clang-format` and `cpp-build-test`)

Root formatting configuration lives in `.clang-format` (`Standard: Latest` for C++23, `SortIncludes: Never`). `Cpp/island-core/third_party/.clang-format` disables formatting for vendored code.

### Format checks (matching CI)

On Linux/macOS (bash):

```bash
mapfile -t cpp_files < <(git ls-files 'Cpp/island-core/src' 'Cpp/island-core/include' 'Cpp/island-core/tests' | grep -E '\.(c|cc|cpp|cxx|h|hh|hpp|hxx)$')
clang-format --style=file --dry-run --Werror "${cpp_files[@]}"
```

On Windows (PowerShell):

```powershell
$cppFiles = @(Get-ChildItem -Path 'Cpp/island-core/src','Cpp/island-core/include','Cpp/island-core/tests' -File -Include '*.c','*.cc','*.cpp','*.cxx','*.h','*.hh','*.hpp','*.hxx' | ForEach-Object FullName)
clang-format --style=file --dry-run --Werror @cppFiles
```

Auto-format locally (replace `--dry-run --Werror` with `-i`).

### Build and CTest (`cpp-build-test`)

Requires Windows x64, MSVC (Visual Studio 2022), CMake >= 3.25, and the Windows 10/11 SDK (`fxc.exe`).

Run from the repository root in PowerShell:

```powershell
# 1. Verify locked crystal.hlsl shader SHA-256
$hash = (Get-FileHash 'Cpp/island-core/shaders/crystal.hlsl' -Algorithm SHA256).Hash
if ($hash -ne '2D0DC9B2387C940DF35F32347C308656CE0D9F73C07CB6891137B86D896C82F3') {
  throw "crystal.hlsl checksum mismatch: $hash"
}

# 2. Configure and run a full Release CMake build + CTest for Cpp/island-core
cmake -S Cpp/island-core -B Cpp/island-core/build-native -A x64
cmake --build Cpp/island-core/build-native --config Release --parallel
ctest --test-dir Cpp/island-core/build-native -C Release --output-on-failure
```

For faster local incremental rebuilds from a Visual Studio Developer PowerShell (`x64`), you can use `Ninja Multi-Config` together with `sccache`:

```powershell
cmake -S Cpp/island-core -B Cpp/island-core/build-ninja -G "Ninja Multi-Config" `
  -DCMAKE_C_COMPILER_LAUNCHER=sccache -DCMAKE_CXX_COMPILER_LAUNCHER=sccache
cmake --build Cpp/island-core/build-ninja --config Release --parallel
ctest --test-dir Cpp/island-core/build-ninja -C Release --output-on-failure
```

CTest runs all configured `island-core` suites (including `lyrics`, `module`, `activities`, `persistent`, `idle_and_taskbar`, `consent`, `i18n`, `updater_security`, `center_launch`, etc.).

---

## 3. Go Control Center & Lyrics Worker (`go-center-test`)

Requires Windows x64 and Go `1.27.3` for full builds/tests. `LyricIsland.Center.exe` serves `--lyrics-worker` for `island-core` and acts as the unified control center entry point.

### Recommended wrapper script (Windows)

```cmd
cmd /c "cd /d Go\settings-center && build.cmd"
```

### Cross-platform `gofmt` (module packages only) and `go vet` (used by `pre-commit` and CI)

```bash
python3 tools/pre_commit_go.py gofmt
python3 tools/pre_commit_go.py vet
```

### Equivalent step-by-step commands (PowerShell, from `Go/settings-center`)

```powershell
# 1. Check formatting (scoped to module packages, matching build.cmd and windows-cpp-release.yml)
$fmtDirs = @('applog','cmd','consent','couimotion','desktop','diagnostics','docs','i18n','island','localapi','lyrics','mailbox','prefs','themes','ui')
$fmtRoot = @(Get-ChildItem -File -Filter '*.go' | ForEach-Object Name)
$unformatted = @(gofmt -l @fmtRoot @fmtDirs)
if ($unformatted.Count -ne 0) { throw "gofmt would rewrite: $($unformatted -join ', ')" }

# 2. Vet, build, and run package tests
go vet ./...
go build -trimpath -ldflags "-s -w -H=windowsgui" -o LyricIsland.Center.exe .
go test -count=1 -timeout=120s ./...
```
