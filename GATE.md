# DotIsle 严格实机测试门禁规范（GATE.md）

本文件是 DotIsle 仓库自动化质量门禁的**唯一规则来源（Single Source of Truth）**。所有向 `main` 分支合入的 Pull Request、本地发布前自检与 GitHub Actions CI 流水线均必须严格遵守本规范。

---

## 铁律（不可违背）

1. **退出码唯一裁判**：通过与否只由门禁脚本的进程退出码决定，**返回 `0` 才算通过**，任何非 `0` 退出码一律视为失败。
2. **失败即拦截（Fail Closed）**：超时、崩溃、依赖安装失败、运行器不可用、测试被跳过、仅执行子集、必需产物缺失或环境不完整——**全部算失败**。
3. **严禁削弱任何检查**：不得为了“让门禁变绿”而删除测试、添加 `skip` / `only` / `xfail`、放宽断言、修改 lint 配置、添加 `continue-on-error: true` 或调低门禁阈值。该禁令由 `tools/pr_gate.py` 的 `protected-files-and-no-weakening` 规则硬拦截。
4. **受保护文件必须人工审批**：凡修改 `.github/`、`GATE.md`、`tools/pr_gate.py`、`tools/gate.py`、`scripts/gate.ps1` 等受保护门禁与工作流文件的 PR，**严禁自动合入**（由 `.github/workflows/auto-merge-stitch.yml` 与 `.github/CODEOWNERS` 双重硬拦截），必须由仓库维护者（`@Heiamer`）人工审阅批准后合并。

---

## 9 项硬标准定义

| 编号 | 标准名称 | 核心要求 | 实机执行入口 / 命令 | 判定规则 |
| --- | --- | --- | --- | --- |
| 1 | **干净构建** | 从当前 `HEAD` 全新构建生产产物（C++23 Release `Cpp/island-core` + Go `LyricIsland.Center.exe` + 运行期目录完整性检查），支持 `--no-cache` 禁用 `sccache` 并隔离 Go 缓存，不使用 dev server。 | `python tools/gate.py --mode full --no-cache` / CI `cpp-build-test` + `go-center-test` | 编译、安装、5 个正式二进制与 `Assets/` 校验全部返回 `0`；缺任一产物直接判 `FAIL`。 |
| 2 | **真实启动** | 启动真实编译的 `LyricIsland.exe` 与 `LyricIsland.Center.exe`，等待真实 Named Pipe（`\\.\pipe\<isolated_pipe>`）健康应答与 Win32 窗口/进程就绪。 | `tests/qa_process_e2e.py` / `tests/qa_full_e2e_gate.py` / `tools/gate.py` | 真实进程稳定存活、Named Pipe 探活返回 `success=true`、Win32 顶层窗口与消息循环响应正常。 |
| 3 | **关键路径 E2E** | 覆盖三态启动（状态 A 全新零配置、状态 B 旧配置升级迁移、状态 C 损坏配置不覆写/自愈）、设置双向同步（真实 Named Pipe `state` / `update`）、MyGo 控制中心 GUI 驻留（`--expect-center-gui` 校验 `--page=general/appearance/lyrics` 与双进程联调）与 `--lyrics-worker` 无头协议、系统音效/状态查询、零残留产物与仓库源码校验；全部走真实进程 + 真实 Named Pipe + 真实本地存储，不用 mock。 | `python tools/gate.py --mode ci-e2e --runtime-dir <dir> --require-center --expect-center-gui --check-repo-zero-residue` | 全部三态启动、双进程联调、控制中心 GUI 驻留、产物完整性与零残留用例均为 `PASS`，零 `FAIL`、零非法 `SKIP`。 |
| 4 | **运行期异常归零** | `stdout` / `stderr` 异常、panic、fatal、error 日志归零；进程崩溃、非零退出码、异常重启归零；Win32 句柄泄漏归零（与 CTest `win32_handle_leak` 联动）。 | `ctest --test-dir <build> -C Release --output-on-failure` + `tools/gate.py` `soak-stability` + CI `cpp-asan-test` | CTest 全量通过（含 `win32_handle_leak` 与 MSVC ASan），实机运行无崩溃退出码且无错误/panic 日志。 |
| 5 | **稳定运行（Soak 检查）** | 启动真实 `LyricIsland.exe` 后持续稳定观测 `N` 秒（默认 `--soak-seconds 60`，CI 配置 `30`），期间每隔 `5` 秒通过真实 Named Pipe 探测 `state` 健康状态，确认进程持续存活、无崩溃重启、无错误日志、优雅退出无僵尸残留。 | `python tools/gate.py --mode ci-e2e --runtime-dir <dir> --soak-seconds 60` | 观测期内所有心跳探针均成功、零提前退出、零错误/panic 日志、退出时零残留进程。 |
| 6 | **全量回归** | 全量执行 CTest、`go test -count=1 ./...`、Python `unittest`（`tests/` + `sdk/python/tests/`）、语言包一致性校验（`tools/check_locales.py`）、静态检查（`ruff check`、`ruff format --check`、`clang-format`、`gofmt`、`go vet`），不得只跑改动子集。 | 见下方「标准执行命令」 | 全部回归套件均以退出码 `0` 通过，无跳过项。 |
| 7 | **新行为有新用例** | PR 的行为改动必须配套对应自动化测试，并在 PR 正文的「变更与 Diff 核对」「测试命令与用例矩阵」「实测结果与 CI 结论」中附根因与影响说明、复现步骤或旧代码失败证据。 | `python tools/pr_gate.py --base-ref origin/main --head-ref HEAD` | `PR Gate` 全部规则通过，严禁占位符与漏提交，严禁删减或跳过测试。 |
| 8 | **稳定性（防 Flaky）** | 支持 `--stability-runs N`（规范要求同一 `HEAD` 连续独立运行 3 轮全部通过）；CI `full-e2e-gate` 强制按 `--stability-runs 3` 连跑 3 轮，每轮使用全新隔离目录与独立管道名，**任意 1 轮失败立即终止并判红，禁止“重跑到绿”**。 | `python tools/gate.py --mode ci-e2e --runtime-dir <dir> --stability-runs 3 --soak-seconds 30 --require-center --expect-center-gui --check-repo-zero-residue` | 连续 3 轮 100% 全部 `PASS` 才算通过；第 1/2/3 轮任意失败立即中止并返回非 `0`。 |
| 9 | **证据归档** | 每次门禁运行自动在 `--evidence-dir` 归档完整逐项日志、结构化 `gate-report.json` 与 `gate-report.md`（含每项检查 `name`、`command`、`duration_sec`、`exit_code`、`status`、`evidence_path`、`error_summary`）及诊断输出，并由 GitHub Actions 上传为 Artifacts。 | `--evidence-dir <dir>`；CI 上传 `full-e2e-gate-evidence` 与 `cpp-asan-test-logs`（保留 7 天） | 无论成功或失败均完整归档证据并写入 `GITHUB_STEP_SUMMARY`。 |

---

## 统一入口与标准执行命令

### 1. 统一门禁入口（推荐）

- **Windows PowerShell 薄封装**（严格透传参数与 `$LASTEXITCODE`）：
  ```powershell
  pwsh -File scripts/gate.ps1 --mode full --no-cache --soak-seconds 60 --stability-runs 3 --evidence-dir validation/gate-evidence
  ```
- **直接调用 Python 统一编排器**：
  ```bash
  # 完整 9 项门禁（需在 Windows 实机环境执行）
  python tools/gate.py --mode full --no-cache --soak-seconds 60 --stability-runs 3 --evidence-dir validation/gate-evidence

  # 复用已构建干净产物的 CI 实机 E2E + Soak + 3 次连跑模式（含完整 MyGo 控制中心 GUI 驻留校验）
  python tools/gate.py --mode ci-e2e --runtime-dir <merged_runtime_dir> --soak-seconds 30 --stability-runs 3 --evidence-dir <evidence_dir> --require-center --expect-center-gui --check-repo-zero-residue

  # 仅在已有运行产物上执行实机 E2E + Process E2E + Soak
  python tools/gate.py --mode e2e-only --runtime-dir <merged_runtime_dir> --soak-seconds 60 --stability-runs 3 --evidence-dir <evidence_dir> --require-center --expect-center-gui
  ```
  > 注意：默认模式绝不跳过任何检查项。`--skip-windows-only` 仅用于 Linux 沙盒对 `tools/gate.py` 本身做脚本自测，绝不可用于正式实机门禁判定。

### 2. 分项全量回归命令

```bash
# Python 主仓库与 SDK 全量单测
python3 -m unittest discover -s tests -p "test_*.py" -v
PYTHONPATH=sdk/python python3 -m unittest discover -s sdk/python/tests -p "test_*.py" -v

# 语言包双向一致性校验
python3 tools/check_locales.py

# Python Lint 与格式检查
ruff check build e2e examples/plugins sdk/python tests tools
ruff format --check build e2e examples/plugins sdk/python tests tools

# C++ 格式检查
git ls-files 'Cpp/island-core/src' 'Cpp/island-core/include' 'Cpp/island-core/tests' \
  | grep -E '\.(c|cc|cpp|cxx|h|hh|hpp|hxx)$' \
  | xargs clang-format --style=file --dry-run --Werror

# PR 门控与防测试削弱自检
python3 tools/pr_gate.py --base-ref origin/main --head-ref HEAD
```

Windows C++ / Go 干净构建与全量测试命令（由 CI `cpp-build-test`、`cpp-asan-test`、`go-center-test` 与 `tools/gate.py --mode full` 执行）：

```powershell
# C++23 Release 干净构建与全量 CTest（含 win32_handle_leak）
cmake -S Cpp/island-core -B <build_dir> -G "Ninja Multi-Config" -DCMAKE_C_COMPILER=cl -DCMAKE_CXX_COMPILER=cl
cmake --build <build_dir> --config Release
ctest --test-dir <build_dir> -C Release --output-on-failure --verbose
cmake --install <build_dir> --config Release --prefix <runtime_dir>

# Go 控制中心与无头歌词工作进程构建与全量测试
cd Go/settings-center
go run ./cmd/mygo-patch -go go -out <temp_mod_file>
go vet -modfile=<temp_mod_file> -tags=dotisle_mygo_fontfile ./...
go build -modfile=<temp_mod_file> -tags=dotisle_mygo_fontfile -trimpath -ldflags "-s -w -H=windowsgui" -o <runtime_dir>/LyricIsland.Center.exe .
go test -modfile=<temp_mod_file> -tags=dotisle_mygo_fontfile -count=1 -timeout=120s ./...
```

---

## 隔离环境规范

每次实机 E2E 与 Soak 运行必须严格满足以下隔离约束：

1. **临时运行目录隔离**：使用 `tempfile.mkdtemp` 创建独立临时运行目录，并在 `finally` 中强制清理，严禁污染仓库工作树。
2. **数据与配置隔离**：通过 `LYRICISLAND_NATIVE_DATA` 指向本次运行专属临时目录，并在必要时预写合法 `consent.json`；严禁读写用户真实的 `%APPDATA%`、`%LOCALAPPDATA%`、真实凭据或生产配置。
3. **IPC 管道隔离**：通过 `LYRICISLAND_TEST_PIPE` 为每轮运行生成以 `LyricIsland.Settings.test.` 为前缀的全局唯一 Named Pipe 名称（包含轮次、PID 与随机后缀），避免与本机其他实例、全局互斥量或并发任务冲突。
4. **子进程树回收与句柄释放**：所有被测进程（`LyricIsland.exe`、`LyricIsland.Center.exe` 及其派生的 `--desktop-widget-host` / `--from-settings` 等子进程）在退出阶段必须在 Windows 上通过 `taskkill /PID <pid> /T /F` 完整终止整棵进程树并调用 `proc.wait()` 等待退出与内核句柄释放，严禁使用 `ignore_cleanup_errors=True` 掩盖进程残留；若超时未退则在 `finally` 中强制终止进程树并将本次检查判为 `FAIL`，确保零僵尸进程残留且临时目录可干净删除。
5. **证据独立留存**：临时运行目录可销毁，但 `--evidence-dir` 中的 `gate-report.json`、`gate-report.md` 及 `logs/*.log` 必须完整保留并归档。

---

## CI 门禁拓扑与合入守卫

- **`CI` (`.github/workflows/ci.yml`)**：
  - `python-tests` (`ubuntu-latest`)：全量 Python 主仓库与 SDK 单元测试。
  - `cpp-build-test` (`windows-latest`)：锁定着色器校验、C++23 Release 编译、全量 CTest、三态过程烟测与 `tests/qa_process_e2e.py`，并上传 `cpp-runtime-smoke`。
  - `go-center-test` (`windows-latest`)：`gofmt`、`mygo-patch`、`go vet`、编译 `LyricIsland.Center.exe`、全量 `go test` 与 `--lyrics-worker` 实进程校验，并上传 `go-center-out`。
  - `full-e2e-gate` (`windows-latest`, `needs: [cpp-build-test, go-center-test]`)：合并两份干净产物，调用 `python tools/gate.py --mode ci-e2e --runtime-dir <dir> --soak-seconds 30 --stability-runs 3 --evidence-dir <dir> --require-center --expect-center-gui --check-repo-zero-residue`（强制验证完整 MyGo 控制中心 GUI 驻留与双进程 Named Pipe 联调），并将完整证据上传为 `full-e2e-gate-evidence` Artifact（保留 7 天）且写入 `GITHUB_STEP_SUMMARY`。
  - `cpp-asan-test` (`windows-latest`)：以 MSVC `/fsanitize=address /Zi` + `/INCREMENTAL:NO /DEBUG` 干净编译 `Cpp/island-core` 并执行全量 CTest，始终上传 `cpp-asan-test-logs` Artifact（保留 7 天）。
- **`Lint and Format Checks` (`.github/workflows/lint.yml`)**：`ruff check`、`ruff format --check`、`clang-format`、`gofmt`、`go vet`。
- **`Locale Catalog Parity Check` (`.github/workflows/locale-check.yml`)**：`tools/check_locales.py`。
- **`PR Gate` (`.github/workflows/pr-gate.yml`)**：校验中文报告规范、防漏提交、红线合规、高危 C++ 模式以及 `protected-files-and-no-weakening`（测试削弱与删测试硬阻断 + 受保护文件 `PROTECTED_FILES_TOUCHED` 审查标记）。
- **`Auto-Merge Stitch PRs` (`.github/workflows/auto-merge-stitch.yml`)**：严格 fail-closed，仅认可 `conclusion === "success"`（`skipped` / `neutral` 均视为不通过）；凡触及 `.github/`、`GATE.md`、`tools/pr_gate.py`、`tools/gate.py`、`scripts/gate.ps1` 的 PR 一律拒绝自动合入，必须人工审批。

---

## 覆盖边界说明

- **Windows 实机依赖项**：C++23 MSVC 编译、ASan CTest、`LyricIsland.exe` / `LyricIsland.Center.exe` 真实进程启动、Win32 HWND 检查、Named Pipe IPC 与 Soak 稳态观测必须在 `windows-latest` 或本地 Windows 环境执行；Linux 沙盒仅可执行 Python 单测、Lint、Locale 校验、PR Gate 与 `tools/gate.py` 自身的单元测试。
- **无头 CI 硬件限制**：GitHub Actions `windows-latest` 无真实音频播放设备与交互式桌面会话，因此 GSMTC 媒体会话可能输出预期回退提示（切换到桌面播放器回退模式），Soak 日志校验对真实错误/崩溃/panic/fatal/ASan 保持零容忍，同时不将上述无头回退提示误判为崩溃。
- **正式二进制清单**：当前发布运行目录必须包含 `LyricIsland.exe`、`LyricIsland.Center.exe`、`DotIsle.Updater.exe`、`dotisle_core.dll`、`dotisle_desktop.dll` 与 `Assets/`，严禁残留已废弃的历史控制中心或旧布局库文件。
