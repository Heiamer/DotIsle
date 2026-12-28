# AGENTS.md — DotIsle（点屿）v6.0 工程规范、渲染架构与本地 CI 对齐指南

本文档面向在 `Heiamer/DotIsle` 仓库中协作开发的工程师与自动化编码代理，提供仓库架构地图、绝对红线约束、Skia + Meta Yoga 渲染与布局规范、多语言格式化配置基线，以及与 `.github/workflows/ci.yml`、`.github/workflows/pr-gate.yml`、`.pre-commit-config.yaml` **1:1 对齐的本地复现命令**。

---

## 1. 技术栈与目录地图

DotIsle v6.0 为纯 Windows 原生架构，核心由 **C++23 内核 + Skia (m151) + Meta Yoga Flexbox + Go/MyGo D3D11 硬件控制中心 + 原生 Win32 更新器** 组成：

| 目录 / 文件 | 职责与构建测试说明 |
| :--- | :--- |
| `Cpp/island-core/CMakeLists.txt` | C++23 全量目标（`/W4 /WX`）、Skia + Yoga 静态库（`dotisle_yoga` / `dotisle_skia_ui`）、跨平台纯 C++23 测试与 Windows 全量 CTest 注册及 `cmake --install` 规则 |
| `Cpp/island-core/src/yoga_skia_ui.h/.cpp` | 声明式 `UiNode` 组件树（Yoga Flexbox 自动排版）、连续曲率圆角、材质外壳、DirectWrite 字体管理器 |
| `Cpp/island-core/src/skia_island_cards.h/.cpp` | 灵动岛 Skia + Yoga 视图层：`560×192` 音乐展开卡、6 类 `404×168` 展开活动卡（计时/待办/系统仪表盘/AI 额度/日程/Agent）、常驻自由拼接胶囊长条 |
| `Cpp/island-core/src/skia_widgets.h/.cpp` | 16 款全明星桌面小组件（`clock` / `calendar` / `todos` / `focus` / `weather` / `lunarCalendar` / `music` / `vinylRecord` / `moonPhase` / `photoFrame` / `quote` / `system` / `aiQuota` / `wireless` / `netSpeed` / `quickToggle`） |
| `Cpp/island-core/src/renderer.cpp` | 灵动岛 DirectComposition / D2D1 渲染器、帧签名缓存透明位图叠加层（`SkiaLayerSlot`）、逐字歌词卡拉 OK 与弹簧变形 |
| `Cpp/island-core/src/desktop_bridge.cpp` | 桌面小组件宿主、7 符号 C ABI 导出、单点接缝 `renderCardToBitmap`（桌面窗与画廊预览像素级一致）及非阻塞相片服务 `photoAsyncService()` |
| `Cpp/island-core/shaders/island_liquid_glass.hlsl` | 灵动岛纯净高斯磨砂玻璃像素着色器（零边缘折射扭曲 + 顶光漫反射 + 亚像素蚀刻颗粒 + 1px 玻璃细边） |
| `Cpp/island-core/shaders/crystal.hlsl` | **锁定着色器（严禁修改）** |
| `Cpp/island-core/src/ai_session.cpp` / `ai_session_hooks.h` | AI Agent 会话检测（JSONL 尾读、子代理过滤、工具活动翻译）与本地 `127.0.0.1:19876` HTTP Hook 服务 |
| `Cpp/island-core/third_party/yoga/` | 精简后的 Meta Yoga 纯 C++ 源码（仅保留 `yoga/`、`LICENSE`、`README.md`） |
| `Go/settings-center/` | Go 1.27.3 + MyGo Direct3D 11 硬件渲染统一控制中心；Windows 唯一合法构建入口为 `build.cmd`，跨平台子包可在 Linux 上运行 `go test -race` 与原生 `-fuzz` |
| `sdk/python/` | DotIsle 本地 HTTP API Python SDK（含 `sdk/python/pyproject.toml` 与 `sdk/python/tests/test_*.py`） |
| `tools/` | 工程门禁与治理脚本：`pr_gate.py`、`verification_contract.py`、`verification_contract.json`、`check_release_workflows.py`、`test_netease_control.mjs`、`ci-templates/` |
| `tests/` | Python 单元测试、Node.js 时间轴测试（`netease-timeline.test.cjs`）、统一门禁（`qa_unified_gate.py`）、三态实机 E2E（`qa_process_e2e.py`、`qa_full_e2e_gate.py`）与专项验证脚本 |
| `build/` | 安装器脚本（`installer_cpp.iss`）、发布 E2E 验收（`e2e_cpp_release.py`）与镜像发布脚本（`publish_release_channels.py`） |
| `docs/` | 架构设计、插件开发与验证门禁说明（权威验证手册见 `docs/VERIFICATION-GATE.md`） |
| `Assets/` | 随包字体、图标、音效与更新源配置（注意：`Assets/Fonts/HarmonyOS-Sans-LICENSE.txt` 与 `licenses/HarmonyOS-Sans-LICENSE.txt` 为二进制 NUL 填充文件，禁止改写换行符） |
| `.github/workflows/`、`tools/ci-templates/` | CI / PR 门禁 / 发布工作流及其镜像模板（两者须保持严格同步） |
| `validation/` | 本地与 CI 生成的 JSON 门禁报告与审图截图默认输出目录（切勿误提交临时产物） |

---

## 2. 绝对红线与强制工程约束（Hard Invariants）

1. **严禁修改受保护核心着色器**：
   - **严禁修改 `Cpp/island-core/shaders/crystal.hlsl`**。
   - 锁定 SHA-256：`2D0DC9B2387C940DF35F32347C308656CE0D9F73C07CB6891137B86D896C82F3`（记录于 `tools/verification_contract.json`）。
   - 修改前/提交前必须通过 `python3 tools/verification_contract.py verify-shader --repo .`（Windows 为 `python`）。
2. **C++23 零警告红线**：
   - 所有自研 C++23 代码必须在 MSVC `/W4 /WX`（Linux GCC/Clang `-Werror`）下零警告编过。
   - 仅第三方 `dotisle_yoga` 允许目标级 `/W0 /WX-`；包含 Skia 头文件时仅允许局部 `#pragma warning(push, 0)` / `#pragma warning(pop)`。
3. **控制中心必须经 `build.cmd` / `mygo-patch` 构建**：
   - `LyricIsland.Center.exe` 在 Windows 上必须使用 `Go/settings-center/build.cmd`（或按 `ci.yml` 先跑 `go run ./cmd/mygo-patch` 生成 `-modfile` 并附带 `-tags=dotisle_mygo_fontfile`），**严禁裸 `go build`**。
4. **桌面小组件 7 符号 C ABI 锁定**：
   - `dotisle_desktop.dll` 必须稳定导出全部 7 个符号：
     `dotisle_desktop_run`、`dotisle_desktop_snapshot`、`dotisle_desktop_stop`、`dotisle_desktop_layout`、`dotisle_desktop_verify`、`dotisle_desktop_abi`、`dotisle_desktop_preview`。
5. **交付产物纯净性**：
   - 顶层仅含 **5 个核心正式二进制**（`LyricIsland.exe`、`LyricIsland.Center.exe`、`DotIsle.Updater.exe`、`dotisle_core.dll`、`dotisle_desktop.dll`）与 13 个 C++ 服务模块 DLL（`dotisle_*.dll`）；禁止混入 `.pdb`、测试夹具 DLL（`focus-broken.dll` / `focus-probe.dll`）或临时构建产物。
6. **严禁擅自修改 CI 工作流与受保护治理文件**：
   - 未获明确授权时，严禁修改 `.github/workflows/` 与 `tools/ci-templates/` 下任何文件。
   - `.pre-commit-config.yaml`、`ruff.toml`、`tools/pr_gate.py`、`tools/check_release_workflows.py`、`tools/verification_contract.py`、`tools/verification_contract.json`、`.github/workflows/*`、`tools/ci-templates/*` 属于受保护治理文件：
     - 确有授权改动时，必须在 PR 正文「变更文件与模块」章节精确列出完整相对路径，并保持 `.github/workflows/{ci,pr-gate}.yml` 与 `tools/ci-templates/{ci,pr-gate}.yml` 严格同步，同时通过 `python3 tools/check_release_workflows.py --repo-root .`。
     - 严禁在 `pr-gate.yml` 等门禁工作流中使用 `continue-on-error: true`、`if: false`、`|| true` 或强行 `exit 0` 绕过门禁。
7. **严禁实现排除项与禁止功能**：
   - 禁止引入 Brightness HUD / 亮度浮窗。
   - 禁止引入 Per-App Volume Mixer / 单应用音量混音器。
   - 禁止引入隐私隐藏 / Privacy Hide / Boss Key。
   - 禁止引入摄像头/麦克风占用检测。
   - 严禁引入已删除旧架构的过时引用。
8. **文案、品牌、零偷懒与零伪降级纪律**：
   - 源码、注释、文件名、发布说明与 UI 中严禁出现任何外部参考项目名称或无关硬件厂商名称。
   - 代码注释与用户界面文案使用规范简体中文；标准技术缩写（`API`、`IPC`、`DPI`、`HLSL`、`JSON`、`SHA-256`、`URL`）与语言关键字保持英文原样。
   - 禁止在业务代码中引入 `fallbackNowSec`、假 `active` 兜底、假成功（`mockSuccess` / `fakePass` / `softPass`）。
   - 禁止在 `tests/`、`build/` 的验证或 E2E 脚本中使用 `ignore_errors=True`、盲目强杀进程（`taskkill /F`、`Stop-Process -Force`、`signal.SIGKILL`）、无条件静默吞掉异常（`except ...: pass`）或静默跳过校验（`pytest.skip`、`skipTest`、`@unittest.skip`）。
   - 非 Windows 平台或缺少实机产物时，实机 E2E 阶段必须显式返回 `FAIL`，严禁伪通过；交付报告必须如实区分通过 / 失败 / 未测试。
9. **严禁自动合并与全中文 PR 交付规范**：
   - 严禁配置或调用自动合并（禁止创建自动合并工作流、禁止执行自动合并命令）；所有 PR 必须等待人工审阅后手动合并。
   - PR 标题、PR 正文与测试报告必须 100% 使用中文，严格遵循 `.github/PULL_REQUEST_TEMPLATE.md` 结构，如实列出实际 `git diff` 覆盖的所有文件与模块（含根目录文件），不得填写 `TODO`/`TBD`/`待补充` 等占位符，并在触发 CI 后回填真实 GitHub Actions 运行链接。

---

## 3. v6.0 渲染与布局开发规范（Skia + Yoga + 磨砂玻璃）

- **头文件路径防碰撞铁律**：严禁将 `Cpp/island-core/src` 添加为 `dotisle_skia_ui` 或 `island_render` 的 include 搜索目录（否则 `src/activation.h` 会遮蔽 Windows SDK 的 `winrt/activation.h`，引发 `roapi.h` 编译失败）。同目录文件直接用相对引号 `#include "yoga_skia_ui.h"`。
- **灵动岛磨砂玻璃准则**：灵动岛（`island_liquid_glass.hlsl`）采用全表面均匀高斯磨砂透底，**禁止边缘透镜折射扭曲与未模糊边缘混合**，禁止偏绿/偏紫脏雾；保留克制 1px 玻璃细白边与柔和顶部漫反射微光。
- **桌面小组件玻璃准则**：Skia 与 D2D1 两条路径共用 `desktop_widget_glass_core.h` 的 `synthesizeGlassBackdrop`。流光玻璃中心清透、只在外缘折射；莫奈毛玻璃大半径磨砂、不折射。两者都按背景明暗自动补足面纱，前景可读性由 `desktop_widget_glass_test` 守护。
- **桌面小组件热区**：可点节点用 `setHitTag("action:<编号>")` 或 `setHitTag("todo:<id>")` 标注，宿主按布局回报的矩形命中，不要另写坐标。
- **小组件数据**：缺失的读数显示占位或空态，禁止填入示例数值。
- **灵动岛布局准则**：外边距统一 14，按钮与容器同外框圆角同心；页眉左侧放不带底框的图标，右侧放标题与说明；每张卡只突出一个主数字，次要操作用中性灰；字重不低于 500。常驻长条每格只放一行「图标 + 数值」。坐标只在 `include/music.h` 定义，改动后同步 Skia 与 D2D1 两条绘制路径及无障碍树，由 `accessibility_core_test` 检查不重叠、不出界。
- **热区像素级对齐**：`skia_island_cards.cpp` 的所有按钮、进度轨、关闭钮、待办行、胶囊瓦片必须与 `MusicLayout` / `ActivityLayout` / `frame.stripTiles` 的命中坐标完全一致。
- **帧签名缓存与设备重置安全**：灵动岛 Skia 透明前景层通过 `SkiaLayerSlot` 64-bit 哈希复用 `ID2D1Bitmap1`（静止帧零重绘），且必须在 `Renderer::PauseRenderer()` 中释放槽位。
- **高分屏物理像素绘制**：144/192 DPI 下直接操作物理像素级 D2D Effect/Bitmap 时，先临时 `dc->SetDpi(96.f, 96.f)`，绘制完成后立即恢复。
- **零阻塞磁盘 I/O**：桌面小组件渲染线程严禁同步扫盘或解码，统一复用 `photoAsyncService()` 与 `wic_decode_guard.h`。

---

## 4. 编辑器与多语言格式化规范

仓库根目录已落地统一工程规范配置文件，与 `.gitattributes` 及 `.pre-commit-config.yaml` 严格对齐：

- `.editorconfig`：统一 UTF-8 编码、跨平台源码 LF 换行符、Windows 脚本（`*.bat`/`*.cmd`/`*.ps1`/`*.psm1`/`*.psd1`）CRLF 换行符及各语言缩进规则。
- `.clang-format`：C++23 代码格式化基线（`Standard: Latest`、4 空格缩进、左对齐指针、Attach 花括号、120 列宽、`SortIncludes: Never` 以保护 Win32 头文件包含顺序）。
- `pyproject.toml` 与 `ruff.toml`：Python 3.12 Ruff 静态检查与格式化基线（`ci.yml` 与 pre-commit 固定使用 `ruff check --config ruff.toml .`，本地增量格式化检查可使用 `ruff format --check <变更文件>`）。
- `.pre-commit-config.yaml`：本地提交前自动执行 YAML/JSON/TOML 语法检查、换行符与行尾空白卫生检查、Ruff、着色器 SHA-256 锁校验、工作流安全校验及 `gofmt` 检查。

**增量格式化原则**：仅对本次 PR 新增或修改的代码块/文件执行格式化（例如 `clang-format -i`、`ruff format`、`gofmt -w`），严禁顺手对仓库中几百个无关历史源码文件做全仓批量重格式化，以免制造巨大 diff 与合并冲突。

---

## 5. 本地 CI 与 PR 门禁 1:1 复现命令

以下命令完整对齐 `.pre-commit-config.yaml`、`.github/workflows/ci.yml` 与 `.github/workflows/pr-gate.yml`（默认在仓库根目录执行；更详尽的参数与跨平台对照说明见 `docs/VERIFICATION-GATE.md`）。

### 5.1 预提交钩子（Pre-commit）

```powershell
# 安装并在全仓运行全部预提交钩子（check-yaml/json/toml、LF 换行、ruff 0.17.6、crystal.hlsl 锁、workflow 校验、gofmt）
pip install pre-commit ruff==0.17.6 pyyaml==6.0.2
pre-commit install
pre-commit run --all-files
```

### 5.2 着色器锁定、Lint、YAML、Python & Node.js 测试（对齐 `lint-and-python-tests`）

```powershell
# 1) 校验 crystal.hlsl 锁定哈希
python tools/verification_contract.py verify-shader --repo .

# 2) 校验 GitHub Actions 工作流安全性、模板同步与 CTest 覆盖
python tools/check_release_workflows.py --repo-root .

# 3) 全仓 Python 语法编译检查 + Ruff Lint（配置：ruff.toml，target py312，规则 E/F/W/UP，忽略 E402/E501/E741）
$pyFiles = @(git ls-files '*.py')
python -m py_compile @pyFiles
ruff check --config ruff.toml .
ruff format --check <修改的.py文件路径>

# 4) 校验 CI / 模板 / pre-commit YAML
python -c "import pathlib, yaml; files = list(pathlib.Path('.github/workflows').glob('*.yml')) + list(pathlib.Path('tools/ci-templates').glob('*.yml')) + [pathlib.Path('.pre-commit-config.yaml')]; [yaml.safe_load(p.read_text(encoding='utf-8')) for p in files]; print(f'YAML OK ({len(files)} files)')"

# 5) Python SDK 单元测试
$env:PYTHONPATH = 'sdk/python'
python -m unittest discover -s sdk/python/tests -p "test_*.py" -v

# 6) Node.js（Node 22+）网易云时间轴与控制单测
node --test tests/netease-timeline.test.cjs
node tools/test_netease_control.mjs

# 7) Python 非原生 E2E 单元测试
$nativeE2e = @('test_ai_session_hooks_e2e.py','test_config_migration_e2e.py','test_devices_hotplug_e2e.py','test_media_polling_e2e.py')
$unitFiles = @(Get-ChildItem tests -Filter 'test_*.py' | Where-Object { $nativeE2e -notcontains $_.Name } | Sort-Object Name | ForEach-Object { "tests/$($_.Name)" })
python -m unittest @unitFiles -v
```

### 5.3 Go 1.27.3 控制中心格式化、单测与硬件构建（对齐 `go-test-and-build`）

```powershell
# Windows：一键完整门禁（gofmt + mygo-patch + go vet + 全量 go test + MyGo 硬件回归 + 构建 LyricIsland.Center.exe）
Push-Location Go/settings-center
cmd /c build.cmd
Pop-Location
```

```bash
# Linux / 跨平台：格式化、竞态单元测试与短时 Fuzz 烟测
cd Go/settings-center
gofmt -l .
go test -race -count=1 ./lyrics ./mailbox ./prefs ./localapi ./consent ./themes ./cmd/mygo-patch
```

### 5.4 C++23 Release / ASan 构建与 CTest（Windows 与 Linux）

> **Skia 依赖说明**：CMake 默认探测 `C:/dotisle_deps/skia-m151-x64`（官方 `aseprite/skia` `m151` Release x64 `/MT` 预编译包），可用 `-DDOTISLE_SKIA_DIR=<路径>` 指定；若本机无 Skia 则自动降级编译原生 D2D1 路径。`ci.yml` 的 Release 任务与 `windows-cpp-release.yml` 会下载该包并校验 SHA-256，且以 `-DDOTISLE_REQUIRE_SKIA=ON` 禁止静默降级；升级 Skia 时须同步更新两处的地址、哈希与缓存键。ASan 任务固定走 D2D1 路径（`-DDOTISLE_SKIA_DIR=`），因为预编译包未启用 ASan 容器标注，混合链接会报 `LNK2038`。建议构建目录使用短路径（如 `C:\dotisle_build`）以规避 MSVC `MSB3491` 260 字符限制。

```bash
# Linux：构建跨平台纯 C++23 单元测试（启用 ASan + UBSan）并运行 CTest
cmake -S Cpp/island-core -B Cpp/island-core/build-linux-asan -G Ninja \
  -DDOTISLE_ENABLE_ASAN=ON -DDOTISLE_ENABLE_UBSAN=ON
cmake --build Cpp/island-core/build-linux-asan --parallel
ctest --test-dir Cpp/island-core/build-linux-asan --output-on-failure --timeout 90
```

```powershell
# Windows Release 构建与 CTest（对齐 cpp-release-build-and-test）
$bld = 'C:\dotisle_build\release'
cmake -S Cpp/island-core -B $bld -A x64 -DDOTISLE_SKIA_DIR=C:/dotisle_deps/skia-m151-x64 -DDOTISLE_REQUIRE_SKIA=ON
cmake --build $bld --config Release --parallel --target LyricIsland DotIsle.Updater dotisle_core dotisle_desktop lyrics_test activity_test persistent_test idle_and_taskbar_test media_fallback_test ai_session_test ai_quota_test calendar_sync_test im_aggregator_test multi_monitor_plugin_test config_backup_test file_shelf_test clipboard_history_test notification_inbox_test islandcn_cards_test desktop_widgets_42_test desktop_widget_glass_test p2_security_hardening_test render_lifecycle_test
ctest --test-dir $bld -C Release --output-on-failure --timeout 90

# WIN32 GUI 程序须通过 Start-Process -Wait -PassThru 获取退出码
$p = Start-Process -FilePath "$bld\Release\LyricIsland.exe" -ArgumentList '--module-check' -WorkingDirectory "$bld\Release" -Wait -PassThru
if ($p.ExitCode -ne 0) { throw "module-check failed: $($p.ExitCode)" }
```

```powershell
# Windows MSVC ASan 构建与 CTest（对齐 cpp-asan-build-and-test，需在 Visual Studio x64 Developer Shell 中执行）
$asanBld = 'C:\dotisle_build\asan'
cmake -S Cpp/island-core -B $asanBld -G "Ninja Multi-Config" -DCMAKE_C_COMPILER=cl -DCMAKE_CXX_COMPILER=cl -DDOTISLE_ENABLE_ASAN=ON -DDOTISLE_SKIA_DIR=
cmake --build $asanBld --config Release --parallel --target LyricIsland DotIsle.Updater dotisle_core dotisle_desktop lyrics_test activity_test persistent_test idle_and_taskbar_test media_fallback_test ai_session_test ai_quota_test calendar_sync_test im_aggregator_test multi_monitor_plugin_test config_backup_test file_shelf_test clipboard_history_test notification_inbox_test islandcn_cards_test desktop_widgets_42_test desktop_widget_glass_test p2_security_hardening_test render_lifecycle_test
ctest --test-dir $asanBld -C Release --output-on-failure --verbose --timeout 90
```

### 5.5 视觉实拍审图（修改 UI / 着色器 / 排版必跑）

```powershell
$env:DOTISLE_ISLAND_CAPTURE_PATH = "$PWD\validation\island_music_dual.png"
$env:DOTISLE_ISLAND_CAPTURE_DIR  = "$PWD\validation\island_cards"
New-Item -ItemType Directory -Force -Path $env:DOTISLE_ISLAND_CAPTURE_DIR | Out-Null
& "C:\dotisle_build\release\Release\warp_render_regression_test.exe"
```

### 5.6 跨语言原生 E2E、便携包组装与进程级门禁（对齐 `windows-full-e2e-gate`）

```powershell
# 1) 跨语言备份互通与原生特性 E2E（零跳过）
$env:DOTISLE_CPP_TEST_BIN_DIR = 'C:\dotisle_build\release\Release'
python -m unittest tests/test_ai_session_hooks_e2e.py tests/test_config_migration_e2e.py tests/test_devices_hotplug_e2e.py tests/test_media_polling_e2e.py -v

# 2) 组装纯净便携运行时 + 生成 RuntimeFiles.json + 打 Portable ZIP
$ver = '6.0.0'
$stage = "C:\dotisle_build\stage\LyricIsland-$ver"
$zip   = "C:\dotisle_build\dist\LyricIsland-$ver-Portable.zip"
cmake --install C:\dotisle_build\release --config Release --prefix $stage
Copy-Item Go/settings-center/LyricIsland.Center.exe "$stage\" -Force
python build/e2e_cpp_release.py --repo . --version $ver --runtime $stage --generate-inventory
New-Item -ItemType Directory -Force (Split-Path $zip) | Out-Null
Compress-Archive -Path $stage -DestinationPath $zip -Force

# 3) 运行完整进程级 E2E（全屏隐藏、IPC 异步缓存、真实 Updater 升级/回滚矩阵）
python tests/qa_full_e2e_gate.py --repo . --version $ver --package-zip $zip --runtime $stage --report validation/qa-full-e2e-report.json
python tests/verify_fullscreen_auto_hide.py --runtime $stage --report validation/verify-fullscreen-auto-hide-report.json
python tests/verify_ipc_snapshot_async_e2e.py --runtime $stage --report validation/verify-ipc-snapshot-async-report.json
python tests/verify_update_matrix.py --runtime $stage --package-zip $zip --version $ver --suite ci --scratch C:\dotisle_build\update-matrix --report validation/update-matrix-report.json
```

更多统一门禁脚本（`tests/qa_unified_gate.py`）与不可信输入 Fuzz 说明见 [docs/VERIFICATION-GATE.md](docs/VERIFICATION-GATE.md)。

### 5.7 统一门禁与 PR Gate 本地复现（对齐 `pr-gate.yml`）

PR 必须使用中文标题，完整填写 `.github/PULL_REQUEST_TEMPLATE.md` 的结构化章节（变更文件与模块精确列表、真实测试报告与日志），且严禁提交未声明的根目录文件或越界修改。提交 PR 前可在本地直接跑同款校验器：

```bash
# 跨平台统一门禁 unit 阶段（Python 单测 + SDK + Node + Go -race + Go Fuzz + 可选 CTest）
python3 tests/qa_unified_gate.py --stages unit

# 本地模拟运行 PR Gate（核对标题、正文、Diff 一致性与红线规则）
python3 tools/pr_gate.py \
  --pr-title "中文 PR 标题" \
  --pr-body-file /tmp/pr_body.md \
  --base-ref origin/main \
  --head-ref HEAD \
  --repo-root . \
  --json-out validation/pr-gate-report.json
```
