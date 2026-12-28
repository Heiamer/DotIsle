# DotIsle 统一验证门禁与全栈本地校验手册

本文档权威说明 DotIsle 的预提交卫生钩子、着色器锁与工作流安全检查、多语言（Python / Node.js / Go / C++23）静态检查与单元测试、PR 门禁（`tools/pr_gate.py`）、统一验证门禁（`tests/qa_unified_gate.py`）、不可信输入解析器 Fuzz 测试以及 Windows 实机 E2E / Soak / 跨进程 IPC 联调的完整对齐命令。

> 本文档所有命令均与 `.github/workflows/ci.yml`、`.github/workflows/pr-gate.yml`、`.pre-commit-config.yaml`、`Cpp/island-core/CMakeLists.txt` 及 `Go/settings-center/build.cmd` 严格一致。开发红线与目录地图另见仓库根目录 `AGENTS.md`。

---

## 1. 预提交卫生钩子与格式化检查

仓库根目录已提供 `.pre-commit-config.yaml`、`.editorconfig`、`.clang-format`、`pyproject.toml` 与 `ruff.toml`。

### 1.1 安装与运行 pre-commit

```bash
# 首次克隆后安装本地 Git pre-commit 钩子
pre-commit install

# 对全部已追踪文件运行完整预提交检查
pre-commit run --all-files
```

`.pre-commit-config.yaml` 内置钩子覆盖：
- **通用文件卫生**（`pre-commit-hooks v5.0.0`）：`check-yaml`、`check-json`、`check-toml`、`check-merge-conflict`、`end-of-file-fixer`、`trailing-whitespace`、`mixed-line-ending --fix=lf`（自动排除 Windows 脚本 `*.bat`/`*.cmd`/`*.ps1`/`*.psm1`/`*.psd1` 与 NUL 填充二进制许可文件 `Assets/Fonts/HarmonyOS-Sans-LICENSE.txt`、`licenses/HarmonyOS-Sans-LICENSE.txt`）。
- **Python 静态检查**（`ruff-pre-commit v0.17.6`）：`ruff --config=ruff.toml`。
- **本地仓库门禁钩子**：
  - `verify-crystal-shader-lock`：校验 `Cpp/island-core/shaders/crystal.hlsl` SHA-256 锁；
  - `check-release-workflows`：校验 `.github/workflows/*.yml` 安全性、Action SHA 固定与 CTest 覆盖率；
  - `gofmt-settings-center`：检查 `Go/settings-center/**/*.go` 格式化一致性。

### 1.2 增量多语言格式化检查（严禁全仓批量重排无关历史源码）

```bash
# Python 增量格式化检查（基于根目录 pyproject.toml）
ruff format --check <本次变更的.py文件>

# C++23 增量格式化检查（基于根目录 .clang-format）
clang-format --dry-run --Werror <本次变更的.cpp或.h文件>

# Go 格式化检查（在 Go/settings-center 目录内）
cd Go/settings-center && gofmt -l .
```

---

## 2. 着色器锁、工作流安全、Python 与 Node.js 门禁

对应 `.github/workflows/ci.yml` 中的 `lint-and-python-tests` 作业（Python 3.12 + Node.js 22 + `ruff==0.17.6` + `pyyaml==6.0.2`）。

### 2.1 着色器 SHA-256 锁定校验与工作流安全门禁

```bash
# 1. 校验受保护着色器 Cpp/island-core/shaders/crystal.hlsl 的 SHA-256 锁
python3 tools/verification_contract.py verify-shader --repo .

# 2. 校验工作流安全（无 run 内联插值、Action 40 位 SHA 固定、CTest 目标 100% 覆盖）
python3 tools/check_release_workflows.py --repo-root .

# 3. 校验所有工作流、模板与 pre-commit YAML 语法
python3 -c "import pathlib, yaml; files = list(pathlib.Path('.github/workflows').glob('*.yml')) + list(pathlib.Path('tools/ci-templates').glob('*.yml')) + [pathlib.Path('.pre-commit-config.yaml')]; [yaml.safe_load(p.read_text(encoding='utf-8')) for p in files]; print(f'YAML OK ({len(files)} files)')"
```

### 2.2 Python 语法、Ruff 静态检查、SDK 与单元测试

```bash
# 1. 全仓库 Python 语法编译与 Ruff 检查
git ls-files '*.py' | xargs python3 -m py_compile
ruff check --config ruff.toml .

# 2. Python SDK 契约与单元测试
PYTHONPATH=sdk/python python3 -m unittest discover -s sdk/python/tests -p "test_*.py" -v

# 3. Node.js 网易云时间轴与播控测试
node --test tests/netease-timeline.test.cjs
node tools/test_netease_control.mjs

# 4. 非实机 Python 单元测试（跨平台，排除依赖 Windows 实机构建产物的 4 个 *_e2e.py）
python3 -c "
import pathlib, subprocess, sys
native = {
    'test_ai_session_hooks_e2e.py',
    'test_config_migration_e2e.py',
    'test_devices_hotplug_e2e.py',
    'test_media_polling_e2e.py',
}
files = sorted(str(p) for p in pathlib.Path('tests').glob('test_*.py') if p.name not in native)
raise SystemExit(subprocess.call([sys.executable, '-m', 'unittest', *files, '-v']))
"
```

在 Windows 上完成 C++ Release 构建并导出 `DOTISLE_CPP_TEST_BIN_DIR` 后，运行 4 项跨语言与实机原生特性 E2E 单测（对应 `ci.yml` 的 `windows-full-e2e-gate`）：

```powershell
$env:DOTISLE_CPP_TEST_BIN_DIR = 'Cpp/island-core/build-release/Release'
python -m unittest `
  tests/test_ai_session_hooks_e2e.py `
  tests/test_config_migration_e2e.py `
  tests/test_devices_hotplug_e2e.py `
  tests/test_media_polling_e2e.py `
  -v
```

---

## 3. Go 检查、测试与控制中心构建（`Go/settings-center`）

`Go/settings-center/go.mod` 指定 Go 工具链版本为 `1.27.3`。

### 3.1 Windows 一键构建与测试（推荐）

Windows 上**严禁**裸跑 `go build`，必须通过 `build.cmd` 或先运行 `cmd/mygo-patch` 生成带硬件渲染补丁的 `-modfile`：

```powershell
# 推荐：执行官方 build.cmd（自动依次执行 gofmt -l、mygo-patch、go vet、go build、go test 与 TestDotIsleHardwareOnly）
cmd /c "cd /d Go\settings-center && build.cmd"
```

如需手动分步复现 `ci.yml` 中的 `go-test-and-build` 作业：

```powershell
cd Go/settings-center
gofmt -l .
$modFile = Join-Path $env:TEMP 'dotisle-center/center.mod'
go run ./cmd/mygo-patch -out $modFile
go vet -modfile="$modFile" -tags=dotisle_mygo_fontfile ./...
go test -modfile="$modFile" -tags=dotisle_mygo_fontfile -count=1 -timeout=120s ./...
go build -modfile="$modFile" -tags=dotisle_mygo_fontfile -trimpath -ldflags "-s -w -H=windowsgui" -o LyricIsland.Center.exe .
```

### 3.2 Linux 跨平台 `gofmt` / `go vet` / `go test -race` / Fuzz

```bash
cd Go/settings-center
gofmt -l .
go vet ./lyrics ./mailbox ./prefs ./localapi ./consent ./themes ./cmd/mygo-patch
go test -race -count=1 -timeout=120s ./lyrics ./mailbox ./prefs ./localapi ./consent ./themes ./cmd/mygo-patch

# 原生 Fuzz 短时烟测示例（全部 7 个 Fuzz 目标见第 7 节）
go test -run=^$ -fuzz=^FuzzTbLyricsfile$ -fuzztime=2s ./lyrics
```

---

## 4. C++23 CMake 构建与 CTest（`Cpp/island-core`）

`Cpp/island-core/CMakeLists.txt` 强制启用 C++23 与警告即错误（`DOTISLE_WARNINGS_AS_ERRORS=ON`，对应 MSVC `/WX` 或 GCC/Clang `-Werror`）。

### 4.1 Linux 跨平台核心单测（启用 ASan + UBSan）

```bash
cmake -S Cpp/island-core -B Cpp/island-core/build-linux-asan -G Ninja \
  -DDOTISLE_ENABLE_ASAN=ON \
  -DDOTISLE_ENABLE_UBSAN=ON
cmake --build Cpp/island-core/build-linux-asan --parallel
ctest --test-dir Cpp/island-core/build-linux-asan --output-on-failure --timeout 90
```

### 4.2 Windows MSVC Release 构建、CTest 与运行时安装

对应 `ci.yml` 的 `cpp-release-build-and-test` 作业（启用 Skia m151 渲染依赖并禁止静默降级）：

```powershell
cmake -S Cpp/island-core -B Cpp/island-core/build-release -A x64 `
  -DDOTISLE_SKIA_DIR=C:/dotisle_deps/skia-m151-x64 `
  -DDOTISLE_REQUIRE_SKIA=ON
cmake --build Cpp/island-core/build-release --config Release --parallel --target LyricIsland DotIsle.Updater dotisle_core dotisle_desktop lyrics_test activity_test persistent_test idle_and_taskbar_test media_fallback_test ai_session_test ai_quota_test calendar_sync_test im_aggregator_test multi_monitor_plugin_test config_backup_test file_shelf_test clipboard_history_test notification_inbox_test islandcn_cards_test desktop_widgets_42_test desktop_widget_glass_test p2_security_hardening_test render_lifecycle_test
ctest --test-dir Cpp/island-core/build-release -C Release --output-on-failure --timeout 90
cmake --install Cpp/island-core/build-release --config Release --prefix publish/DotIsle-6.0.0
```

### 4.3 Windows MSVC ASan 构建与 CTest

对应 `ci.yml` 的 `cpp-asan-build-and-test` 作业（需在 Visual Studio x64 Developer PowerShell / `Enter-VsDevShell -Arch amd64` 环境中执行，且确保 `clang_rt.asan_dynamic-x86_64.dll` 位于 `PATH`；ASan 任务固定传 `-DDOTISLE_SKIA_DIR=` 走原生 D2D1 路径）：

```powershell
cmake -S Cpp/island-core -B Cpp/island-core/build-asan -G "Ninja Multi-Config" `
  -DCMAKE_C_COMPILER=cl `
  -DCMAKE_CXX_COMPILER=cl `
  -DDOTISLE_ENABLE_ASAN=ON `
  -DDOTISLE_SKIA_DIR=
cmake --build Cpp/island-core/build-asan --config Release --parallel --target LyricIsland DotIsle.Updater dotisle_core dotisle_desktop lyrics_test activity_test persistent_test idle_and_taskbar_test media_fallback_test ai_session_test ai_quota_test calendar_sync_test im_aggregator_test multi_monitor_plugin_test config_backup_test file_shelf_test clipboard_history_test notification_inbox_test islandcn_cards_test desktop_widgets_42_test desktop_widget_glass_test p2_security_hardening_test render_lifecycle_test
ctest --test-dir Cpp/island-core/build-asan -C Release --output-on-failure --verbose --timeout 90
```

---

## 5. PR 门禁本地校验（`tools/pr_gate.py`）

对应 `.github/workflows/pr-gate.yml`。提交或更新 PR 前，可在本地验证中文标题、结构化测试报告、Diff 与 PR 描述一致性、零偷懒扫描、着色器锁及红线约束：

```bash
# 本地使用当前分支相对 origin/main 的真实 git diff 校验
python3 tools/pr_gate.py \
  --pr-title "补齐 P2 本地工程规范与多语言格式化配置" \
  --pr-body-file /tmp/pr_body.md \
  --base-ref origin/main \
  --head-ref HEAD \
  --repo-root . \
  --json-out validation/pr-gate-report.json
```

CI 环境则传入 `--event-path "$env:GITHUB_EVENT_PATH"` 读取 PR 元数据。本地离线调试也可使用 `--diff-file` 与 `--changed-files` 参数。

---

## 6. 一键统一验证门禁（`tests/qa_unified_gate.py`）

入口脚本：`tests/qa_unified_gate.py`

支持四个可组合阶段（`--stages`）：

| 阶段 | 作用 | 运行平台 |
|---|---|---|
| `unit` | Python 单元测试 + Python SDK 单元测试 + Node.js 时间轴单测 + Go `-race` 单元测试 + Go 短时 Fuzz 烟测（可用 `--skip-fuzz` 关闭）+ 可选 CMake CTest（提供 `--build-dir` 时执行） | Linux / Windows |
| `e2e` | 调用 `tests/qa_process_e2e.py` 运行 `clean_install` / `upgrade` / `corrupted` 三态实机验证 | Windows（非 Windows 显式 FAIL） |
| `soak` | 多轮重复 IPC 压测，采样 `LyricIsland.exe` 句柄数与 WorkingSet 内存增长并校验阈值 | Windows（非 Windows 显式 FAIL） |
| `cross_ipc` | 验证 `LyricIsland.exe` 与独立 Go 进程（`pipeprobe` / `settings-center`）通过隔离命名管道的双向状态同步 | Windows（非 Windows 显式 FAIL） |

### 常用命令

```bash
# 跨平台纯单元测试 + Go 短时 Fuzz 烟测
python3 tests/qa_unified_gate.py --stages unit

# 跨平台纯单元测试 + 串联本地已构建的 CMake CTest 目录
python3 tests/qa_unified_gate.py \
  --stages unit \
  --build-dir Cpp/island-core/build-linux-asan \
  --report validation/unified-gate-unit.json
```

```powershell
# Windows 实机全量门禁（单测 + 三态 E2E + Soak + 跨进程 IPC）
python tests/qa_unified_gate.py `
  --stages unit e2e soak cross_ipc `
  --runtime publish/DotIsle-6.0.0 `
  --build-dir Cpp/island-core/build-release `
  --soak-rounds 5 `
  --soak-ops-per-round 10 `
  --max-handle-delta 64 `
  --max-memory-mb-delta 32.0 `
  --report validation/unified-gate-report.json
```

### Windows Portable ZIP 实机全链路门禁（对应 `ci.yml` `windows-full-e2e-gate`）

```powershell
# 1. 生成 RuntimeFiles.json 并校验运行时布局与核心契约
python build/e2e_cpp_release.py --repo . --version 6.0.0 --runtime publish/DotIsle-6.0.0 --generate-inventory

# 2. 解压后的 Portable ZIP 全链路进程级 E2E 门禁
python tests/qa_full_e2e_gate.py `
  --repo . `
  --version 6.0.0 `
  --package-zip dist/LyricIsland-6.0.0-Portable.zip `
  --runtime publish/DotIsle-6.0.0 `
  --report validation/qa-full-e2e-report.json

# 3. 全屏自动隐藏与触发内存回归 E2E
python tests/verify_fullscreen_auto_hide.py `
  --runtime publish/DotIsle-6.0.0 `
  --report validation/verify-fullscreen-auto-hide-report.json

# 4. IPC 快照缓存与异步遥测进程级 E2E
python tests/verify_ipc_snapshot_async_e2e.py `
  --runtime publish/DotIsle-6.0.0 `
  --report validation/verify-ipc-snapshot-async-report.json

# 5. 真实 DotIsle.Updater.exe 应用更新与失败回滚矩阵 E2E
python tests/verify_update_matrix.py `
  --runtime publish/DotIsle-6.0.0 `
  --package-zip dist/LyricIsland-6.0.0-Portable.zip `
  --version 6.0.0 `
  --suite ci `
  --scratch "$env:TEMP/update-matrix-runs" `
  --report validation/update-matrix-report.json
```

---

## 7. 不可信输入解析器单测与 Fuzz 覆盖

### C++ (`Cpp/island-core`)

- 独立测试目标 `untrusted_parsers_fuzz_test`（已在 `Cpp/island-core/CMakeLists.txt` 注册为 CTest 并随 `lyrics_test` 依赖自动构建运行），覆盖：
  - **Zlib / KRC / QRC 解压解密**：空/截断缓冲、非法头、超限解压（防 Zip-Bomb `maxOutputBytes`）、非法 Huffman 码表、固定种子确定性 Fuzz；
  - **TTML / LRC / QRC / KRC / YRC 歌词解析**：畸形标签、超长行、错位时间戳、空输入、混合字节；
  - **ICS 日历解析**：畸形 `DTSTART`/`RRULE`、折行、极端时区与非法字节；
  - **AI Quota 响应解析**（`ai_quota_parse.h`）：Codex / DeepSeek / OpenRouter / Kimi / NewAPI / Sub2API 严格 JSON 边界与时间戳边界；
  - **Updater 清单解析**（`updater_manifest_parse.h`）：SHA-256 严格 64 位十六进制、UTF-8 BOM、`*filename`、路径穿越拒绝、SemVer 与 URL 白名单校验；
  - **严格 JSON / UTF-8 边界**：嵌套深度、非有限数值、截断 UTF-8、控制字符。

### Go (`Go/settings-center`)

- 跨平台解耦：`lyrics/taskbar_match.go` 的 Win32 调用已拆分为 `taskbar_match_windows.go`（`//go:build windows`）与 `taskbar_match_other.go`（`//go:build !windows`），使 Linux 上可直接执行 `go test -race` 与原生 `-fuzz`。
- 原生 `Fuzz*` 目标与边界测试：
  - `lyrics/fuzz_test.go`：`FuzzTbLyricsfile`、`FuzzParseJSON`、`FuzzTbScoreAndVariants`、`TestWorkerServeProtocolBoundaries`
  - `mailbox/fuzz_test.go`：`FuzzPreviewAndPlainHTML`、`FuzzValidateAccount`、`TestPreviewAndPlainHTMLMaliciousCases`
  - `prefs/fuzz_test.go`：`FuzzParseJSONStrictAndBackupValidation`、`TestNormalizeIslandSettingsInvalidDisplayFields`
  - `localapi/fuzz_test.go`：`FuzzLocalAPICommandPayload`
  - `cmd/mygo-patch/main_test.go`、`cmd/pipeprobe/main_test.go`

---

## 8. E2E / Soak 稳定性与零偷懒原则

- `tests/qa_process_e2e.py` 的 `ManagedIslandProcess` 已确保：
  - 当 `exit` 指令返回失败或启动超时时，立即回收子进程并记录失败，绝不泄漏孤儿进程；
  - 启动后台有界排水线程持续读取子进程 `stdout`/`stderr`，避免大量输出写满 OS 管道缓冲区导致死锁；
  - `upgrade` 场景完整校验显示配置越界迁移（`HiddenDisplay`、`TaskbarDockAlign`、`IslandOpacity`、`TopFraction`、`CenterX`）。
- 所有实机阶段（`e2e` / `soak` / `cross_ipc`）在非 Windows 平台或缺少二进制产物时显式返回 `FAIL`，绝不伪通过。
