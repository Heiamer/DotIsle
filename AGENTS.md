# DotIsle（点屿）开发者与自动化代理工程规范（AGENTS.md）

本文档为 `Heiamer/DotIsle` 仓库的权威本地工程约束与代理协作指南。所有开发者与自动化编码代理在修改代码、运行验证或提交 Pull Request 前，必须严格遵守本规范。

---

## 1. 绝对红线与不可违背约束

1. **严禁修改受保护核心着色器**：
   - 严禁修改 `Cpp/island-core/shaders/crystal.hlsl`，其锁定 SHA-256 摘要记录在 `tools/verification_contract.json`（`2D0DC9B2387C940DF35F32347C308656CE0D9F73C07CB6891137B86D896C82F3`）。
   - 每次提交前可通过 `python3 tools/verification_contract.py verify-shader --repo .` 复核。
2. **严禁擅自修改 CI 工作流与治理门禁**：
   - 未获明确授权时，严禁修改 `.github/workflows/` 及 `tools/ci-templates/` 下任何文件。
   - 受保护治理文件包括 `.pre-commit-config.yaml`、`ruff.toml`、`tools/pr_gate.py`、`tools/check_release_workflows.py`、`tools/verification_contract.py`、`tools/verification_contract.json`；如确有授权改动，必须在 PR 正文「变更文件与模块」章节精确列出完整相对路径，并保持 `.github/workflows/{ci,pr-gate}.yml` 与 `tools/ci-templates/{ci,pr-gate}.yml` 严格同步。
   - 禁止在任何 PR 门禁工作流中设置 `continue-on-error: true`、`if: false` 或使用 `|| true` / `exit 0` 掩盖失败。
3. **严禁实现排除项与禁止功能**：
   - 禁止引入 Brightness HUD / 亮度浮窗。
   - 禁止引入 Per-App Volume Mixer / 单应用音量混音器。
   - 禁止引入隐私隐藏 / Privacy Hide / Boss Key。
   - 禁止引入摄像头/麦克风占用检测。
   - 严禁引入已删除旧架构的过时引用。
4. **零偷懒、零伪降级原则**：
   - 禁止在业务代码中引入 `fallbackNowSec`、假 `active` 兜底、假成功（`mockSuccess` / `fakePass` / `softPass`）。
   - 禁止在 `tests/`、`build/` 的验证或 E2E 脚本中使用 `ignore_errors=True`、盲目强杀进程（`taskkill /F`、`Stop-Process -Force`、`signal.SIGKILL`）、无条件静默吞掉异常（`except ...: pass`）或静默跳过校验（`pytest.skip`、`skipTest`、`@unittest.skip`）。
   - 非 Windows 平台或缺少实机产物时，实机 E2E 阶段必须显式返回 `FAIL`，严禁伪通过。
5. **严禁自动合并与全中文 PR 交付规范**：
   - 严禁配置或调用自动合并（禁止创建自动合并工作流、禁止执行自动合并命令）；所有 PR 必须等待人工审阅后手动合并。
   - PR 标题、PR 正文与测试报告必须 100% 使用中文，严格遵循 `.github/PULL_REQUEST_TEMPLATE.md` 结构，如实列出实际 `git diff` 覆盖的所有文件与模块（含根目录文件），不得填写 `TODO`/`TBD`/`待补充` 等占位符，并在触发 CI 后回填真实 GitHub Actions 运行链接。
6. **严禁在 `Go/settings-center` 使用裸 `go build`**：
   - Windows 上构建控制中心必须使用 `Go/settings-center/build.cmd`（或按 `ci.yml` 先执行 `go run ./cmd/mygo-patch` 生成 `-modfile` 并附带 `-tags=dotisle_mygo_fontfile`），确保启用原生 MyGo 硬件渲染补丁。

---

## 2. 仓库目录与构建测试结构

| 目录 / 文件 | 职责与构建测试说明 |
| :--- | :--- |
| `Cpp/island-core/` | 纯 C++23 灵动岛内核、渲染桥、原生更新器与 CTest 单元测试（`CMakeLists.txt` 定义跨平台纯 C++23 测试与 Windows 全量测试） |
| `Go/settings-center/` | Go 1.27.3 + MyGo Direct3D 11 硬件渲染统一控制中心；Windows 通过 `build.cmd` 构建与测试，跨平台子包可在 Linux 上运行 `go test -race` 与原生 `-fuzz` |
| `sdk/python/` | DotIsle 本地 HTTP API Python SDK（含 `sdk/python/pyproject.toml` 与 `sdk/python/tests/test_*.py`） |
| `tools/` | 工程门禁与治理脚本：`pr_gate.py`、`verification_contract.py`、`verification_contract.json`、`check_release_workflows.py`、`test_netease_control.mjs`、`ci-templates/` |
| `tests/` | Python 单元测试、Node.js 时间轴测试（`netease-timeline.test.cjs`）、统一门禁（`qa_unified_gate.py`）、三态实机 E2E（`qa_process_e2e.py`、`qa_full_e2e_gate.py`）与专项验证脚本 |
| `build/` | 发布与打包脚本：`e2e_cpp_release.py`（运行时清单与发布 E2E 验收）、`installer_cpp.iss`、`publish_release_channels.py` |
| `docs/` | 架构设计、插件开发与验证门禁说明（权威验证手册见 `docs/VERIFICATION-GATE.md`） |
| `Assets/` | 随包字体、图标、音效与更新源配置（注意：`Assets/Fonts/HarmonyOS-Sans-LICENSE.txt` 与 `licenses/HarmonyOS-Sans-LICENSE.txt` 为二进制 NUL 填充文件，禁止改写换行符） |
| `validation/` | 本地与 CI 生成的 JSON 门禁报告默认输出目录（切勿误提交临时产物） |

---

## 3. 编辑器与多语言格式化规范

仓库根目录已落地统一工程规范配置文件，与 `.gitattributes` 及 `.pre-commit-config.yaml` 严格对齐：

- `.editorconfig`：统一 UTF-8 编码、跨平台源码 LF 换行符、Windows 脚本（`*.bat`/`*.cmd`/`*.ps1`/`*.psm1`/`*.psd1`）CRLF 换行符及各语言缩进规则。
- `.clang-format`：C++23 代码格式化基线（4 空格缩进、左对齐指针、Attach 花括号、120 列宽、`SortIncludes: Never` 以保护 Win32 头文件包含顺序）。
- `pyproject.toml` 与 `ruff.toml`：Python 3.12 Ruff 静态检查与格式化基线（`ci.yml` 与 pre-commit 固定使用 `ruff check --config ruff.toml .`，本地格式化检查可使用 `ruff format --check <变更文件>`）。
- `.pre-commit-config.yaml`：本地提交前自动执行 YAML/JSON/TOML 语法检查、换行符与行尾空白卫生检查、Ruff、着色器 SHA-256 锁校验、工作流安全校验及 `gofmt` 检查。

**增量格式化原则**：仅对本次 PR 新增或修改的代码块/文件执行格式化（例如 `clang-format -i`、`ruff format`、`gofmt -w`），严禁顺手对仓库中几百个无关历史源码文件做全仓批量重格式化，以免制造巨大 diff 与合并冲突。

---

## 4. 本地复现 CI 与 PR Gate 的标准命令

所有命令均与 `.github/workflows/ci.yml`、`.github/workflows/pr-gate.yml` 及 `.pre-commit-config.yaml` 保持 100% 一致；更详尽的参数与平台说明见 `docs/VERIFICATION-GATE.md`。

### 4.1 预提交卫生钩子

```bash
# 安装本地 pre-commit 钩子
pre-commit install

# 仅校验当前暂存/变更文件，或按需执行全量钩子检查
pre-commit run --all-files
```

### 4.2 着色器锁、工作流安全与静态检查（跨平台）

```bash
# 1. 校验受保护 crystal.hlsl SHA-256 锁
python3 tools/verification_contract.py verify-shader --repo .

# 2. 校验 GitHub Actions 工作流安全性、Action SHA 固定与 CTest 目标全覆盖
python3 tools/check_release_workflows.py --repo-root .

# 3. Python 语法编译与 Ruff 静态检查（与 ci.yml 完全一致）
git ls-files '*.py' | xargs python3 -m py_compile
ruff check --config ruff.toml .

# 4. 增量 Python 格式化检查（仅针对本次修改的 .py 文件）
ruff format --check <修改的.py文件路径>

# 5. 校验工作流、模板与 pre-commit YAML 语法
python3 -c "import pathlib, yaml; files = list(pathlib.Path('.github/workflows').glob('*.yml')) + list(pathlib.Path('tools/ci-templates').glob('*.yml')) + [pathlib.Path('.pre-commit-config.yaml')]; [yaml.safe_load(p.read_text(encoding='utf-8')) for p in files]; print(f'YAML OK ({len(files)} files)')"
```

### 4.3 Python 与 Node.js 单元测试（跨平台）

```bash
# 1. Python SDK 单元测试
PYTHONPATH=sdk/python python3 -m unittest discover -s sdk/python/tests -p "test_*.py" -v

# 2. Node.js 网易云时间轴与播控测试
node --test tests/netease-timeline.test.cjs
node tools/test_netease_control.mjs

# 3. 非实机 Python 单元测试（排除需 Windows 实机构建产物的 4 个 *_e2e.py）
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

### 4.4 Go 检查、测试与构建

```bash
# Linux / 跨平台：格式化、静态检查、竞态单元测试与短时 Fuzz 烟测
cd Go/settings-center
gofmt -l .
go test -race -count=1 ./lyrics ./mailbox ./prefs ./localapi ./consent ./themes ./cmd/mygo-patch
```

```powershell
# Windows：通过 build.cmd 一键完成 gofmt、mygo-patch、go vet、构建、全量单测与 MyGo 硬件回归
cmd /c "cd /d Go\settings-center && build.cmd"
```

### 4.5 C++23 CMake 构建与 CTest

```bash
# Linux：构建跨平台纯 C++23 单元测试（启用 ASan + UBSan）并运行 CTest
cmake -S Cpp/island-core -B Cpp/island-core/build-linux-asan -G Ninja \
  -DDOTISLE_ENABLE_ASAN=ON -DDOTISLE_ENABLE_UBSAN=ON
cmake --build Cpp/island-core/build-linux-asan --parallel
ctest --test-dir Cpp/island-core/build-linux-asan --output-on-failure --timeout 90
```

```powershell
# Windows Release 构建与 CTest（与 ci.yml cpp-release-build-and-test 一致）
cmake -S Cpp/island-core -B Cpp/island-core/build-release -A x64
cmake --build Cpp/island-core/build-release --config Release --parallel --target LyricIsland DotIsle.Updater dotisle_core dotisle_desktop lyrics_test activity_test persistent_test idle_and_taskbar_test media_fallback_test ai_session_test ai_quota_test calendar_sync_test im_aggregator_test multi_monitor_plugin_test config_backup_test file_shelf_test clipboard_history_test notification_inbox_test islandcn_cards_test desktop_widgets_42_test p2_security_hardening_test render_lifecycle_test
ctest --test-dir Cpp/island-core/build-release -C Release --output-on-failure --timeout 90
```

> Windows MSVC ASan 构建（`-G "Ninja Multi-Config" -DCMAKE_C_COMPILER=cl -DCMAKE_CXX_COMPILER=cl -DDOTISLE_ENABLE_ASAN=ON`）与实机进程级 E2E 全套命令见 `docs/VERIFICATION-GATE.md`。

### 4.6 统一门禁与 PR Gate 本地复现

```bash
# 跨平台统一门禁 unit 阶段（Python 单测 + SDK + Node + Go -race + Go Fuzz + 可选 CTest）
python3 tests/qa_unified_gate.py --stages unit

# 本地模拟运行 PR Gate（提交 PR 前核对标题、正文、Diff 一致性与红线规则）
python3 tools/pr_gate.py \
  --pr-title "中文 PR 标题" \
  --pr-body-file /tmp/pr_body.md \
  --base-ref origin/main \
  --head-ref HEAD \
  --repo-root . \
  --json-out validation/pr-gate-report.json
```
