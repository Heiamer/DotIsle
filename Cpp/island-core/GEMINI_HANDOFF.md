# DotIsle v5.5.6 原生岛迁移交接 · 给 Gemini

> **从现有 C++23 多活动预览版继续，把 v5.5.6 灵动岛本体迁完。** 先跑基线，优先修复普通卡片多出中档展开的问题，再做任务栏模式。不要重建项目，不要把预览版当成已完成的替换包。保留用户确认的烟熏晶透材质和自动游走的边光。

## 1. 先确认拿到了正确的源码

- Rust / Go 对照基线：`v5.5.6`，提交 `33d8858b53639906c36a685023d9076224c801a3`。这是**原版**的提交号，不是 C++ 预览版的提交号。
- 迁移分支是 `Heiamer/cpp-island-core`，后续开发在该分支继续，不改 `main`。原版标签不含 `Cpp/island-core/`。请使用迁移分支的完整工作区，或在同一基线上叠加整个 `Cpp/island-core/`（含隐藏文件、脚本、测试、着色器，排除 `build*/`）。保留仓库根下的 `Assets/`、`Rust/`、`Go/`。
- 如果看不到 `src/model.cpp`、`shaders/crystal.hlsl`、`tests/activities.go`、`package-preview.ps1`，先找回源文件，**不要猜着重写**。不要 `git clean`、重置工作树、覆盖用户修改或把旧构建目录当作源码。
- 以下命令都在仓库根目录的 Windows PowerShell 运行。文中 `src/`、`include/`、`tests/`、`shaders/` 均相对于 `Cpp/island-core/`。

```powershell
git branch --show-current
git merge-base v5.5.6 HEAD
git status --short -uall
Get-Content -Encoding utf8 Cpp/island-core/README.md
Get-FileHash Cpp/island-core/shaders/crystal.hlsl -Algorithm SHA256
```

**交接时本机可运行样本**（可选，不是源码）：`Cpp/island-core/build-native/package-c7ce103c/DotIsle-Native-Activities-x64-preview.zip`，SHA256 `720E53CFE1B9E82F34BCC64556CFCD19800751CC6DD0B9241CD4921CF4EB62DF`。新打包会生成不同目录和哈希。不要用旧预览覆盖正式安装。

## 2. 什么叫“纯 C++ 迁完”

| 范围 | 交付标准 |
| --- | --- |
| 岛本体 | `dotisle_core.dll` 自己实现宿主、布局、交互、渲染和岛内业务。不能通过加载旧 Rust DLL、启动 Rust 子进程、转发给旧岛等方式补功能。 |
| 启动 | 新 `LyricIsland.exe` 是独立 C++ 启动器；`island_poc.exe` 保留为示例和诊断入口。原 Rust 启动器不改，仍须能按原 ABI 加载新 DLL。 |
| 参照与边界 | 只修改 `Cpp/island-core/`。`Rust/` 只读对照；原版 `Go/settings-center/` 单独构建，禁止改协议消费端来迁就 C++。不修改、不引入对 `dotisle_desktop.dll` 或 `Go/settings-center/desktop/bridge_windows.go` 的耦合。 |
| 独立业务 | `ai_quota*`、邮箱验证等复杂联网业务留在 Go 或独立模块。确认真实可用的接口后再接；没有提供方就明确标为外部阻塞。桌面小组件和更新安装链不是本 DLL 的重写任务。 |
| 兼容性 | 按原版的可见行为、设置语义、数据恢复、反馈和资源生命周期验收，不要求逐行翻译。能存 JSON 不等于功能启用，不能返回假成功。未支持命令返回 `success:false`。 |

**原理对齐的是行为，不是 GPU 后端。** 媒体系统分支仍用 Windows GSMTC；渲染由 `vello_hybrid + wgpu-hal/DX12` 换成 Direct2D / DirectComposition。不要为复刻旧实现把 Rust、Skia、WebView2 或托管运行时带回来。

## 3. 源码导航与已完成范围

先读 [README.md](README.md) 看功能细节及限制，再读 `CMakeLists.txt`、`package-preview.ps1`、`smoke.ps1` 和 `tests/activities.go`。不要把已经实现的功能再做一套。

| 入口 | 现有职责 | 扩展时注意 |
| --- | --- | --- |
| `src/launcher.cpp`、`src/module.cpp`、`src/poc.cpp`、`src/consent.cpp` | 启动、DLL 导出、示例、使用声明 | 首启不得代用户同意。保留 `--module-check`、`--demo`、`--data-dir`。 |
| `src/host.cpp`、`src/displays.cpp` | 窗口、托盘、输入、全屏、帧调度、底部提示、多屏选择、悬浮拖动、横滑 | 屏幕断开回退主屏，不覆盖原偏好。非悬浮横滑与悬浮拖动要区分。 |
| `include/activity.h`、`include/music.h`、`include/renderer.h` | 活动与媒体快照、弹簧、几何和命中接口 | 同一份几何用于绘制、点击和预览。不要在帧循环里跑业务或磁盘 I/O。 |
| `src/renderer.cpp`、`src/crystal.cpp`、`src/progress.cpp`、`src/transport.cpp`、`src/layout.cpp` | 合成管线、材质、进度条、主题按钮、音乐自定义布局及 PNG 预览 | 已有分离卫星、8 种进度条、16 种滑块、8 套按钮主题；这不等于全部活动卡片已迁完。 |
| `src/settings.cpp`、`src/model.cpp`、`src/store.cpp` | 管道线程串行业务、命令和状态、窗口操作队列、提交回执、持久化 | 媒体线程发不可变快照。真实提示首次提交后再处理送达、声音与历史，预览不得产生业务副作用。原子写入、保留未知字段、损坏文件禁止覆盖。 |
| `src/media.cpp`、`src/sources.cpp`、`src/lyrics.cpp` | GSMTC 会话与控制、WIC 封面、播放器筛选、增强 LRC、本地翻译、逐字高亮 | 已支持来源筛选与歌词目录热更新；不是 QQ 音乐、网易云等专用适配器。 |
| `src/focus.cpp`、`src/tasks.cpp`、`src/quick.cpp` | 四类计时、工作流、待办、快捷提醒解析、原生非阻塞对话框 | 最多 8 个计时器，重启后暂停。保留版本校验和幂等提交。 |
| `src/tracking.cpp`、`src/rules.cpp` | 用机与专注统计、应用进入和累计时长提醒 | 检查禁用、跨日、冷却和推迟，不要重复订阅。 |
| `src/notifications.cpp`、`src/devices.cpp`、`src/system.cpp`、`src/sound.cpp` | 已授权通知来源、名单与历史，音频端点、HID、WPD、磁盘、系统状态、顶部与底部 OSD，三类提示音 | 已有 12 种内置 WAV、自定义音色与独立音量。关闭历史仍要播放允许的提示音。测试管道只静音解码。 |

### 原版参照路径（仓库根相对路径）

- `Rust/crates/lyric-native/src/`：`main.rs` 查活动调度、交互与命令，`config.rs` 查默认值和迁移，`launcher.rs` 查 ABI，`renderer.rs` 查每个绘制分支，`compact.rs` 查收起语义，`taskbar.rs` 查任务栏定位与测试。
- `Rust/crates/lyric-core/src/island_layout.rs` 和 `Rust/crates/dotisle-render/src/` 下的 `tokens.rs`、`text_quality.rs`、`progress.rs`：查尺寸、文本和进度几何。
- `Rust/crates/dotisle-music/src/media.rs`、`Rust/crates/dotisle-sound/src/engine.rs`：查媒体和提示音行为。
- `Go/settings-center/island/island.go`：实际客户端。`Go/settings-center/ui/` 下的 `root.go`、`pages_island.go`、`pages_leaves.go`、`island60.go`、`layout_editor.go`：查可见设置、取值、动作与预览消费。**Go 的读取方式也要对照，不只看 Rust 字段名。**

## 4. 必须保留的契约

### ABI、管道和数据

```cpp
extern "C" __declspec(dllexport) uint32_t dotisle_module_abi();   // 1
extern "C" __declspec(dllexport) uint32_t dotisle_module_kind();  // 1
extern "C" __declspec(dllexport) int32_t dotisle_module_run();    // 阻塞至主循环退出
```

- 保留 `dotisle_service_call` / `dotisle_service_free` 及现有 `describe`、`health` 验证。原启动器入口为 `launch("dotisle_core.dll", 1)`。
- 正式管道 `\\.\pipe\LyricIsland.Native.Settings.v1`。`LYRICISLAND_TEST_PIPE` 覆盖的是**短名称**，事件是 `Local\DotIsle.SettingsWake.<pipeName>`。UTF-8 单行 JSON，一条请求一条响应，末尾换行，现客户端每次请求新建连接。
- 示例：`{"version":1,"command":"state","value":null}`。请求 `version` 是协议数字 `1`，状态中的 `version` 是产品字符串 `"5.5.6"`。保留 `processId`、`dataDirectory` 和当前 `renderer:"Direct2D 1.1 POC"`，Go 会核对进程和数据目录，`tests/pipe.go` 会断言这些值。覆盖 `ping`、`heartbeat`、`state`、`update`、未知命令及 `exit` / `prepareUpdateExit`，退出要先落盘、回包，再退出。
- `SelectedSources` 在存盘与 `update` 中是数组，在 `state.settings` 中是 Go 读取的分号文本。不要擅自统一。`ChineseTwoLine` 无译文时不拿下一句代替，`CompactTranslation` 与展开译文独立。
- `QuickReminderHotkey` 用原生非阻塞输入框，因为原 Go 未消费 `pendingAction=quickReminder`。`islandPreview`、`musicLayoutPreview`、`playbackProgressPreview` 返回离屏透明 PNG。Go 编辑器另用 `desktop.Layout`，预览管道通过不能当作整套 GUI 通过。

### 视觉、性能与资源

1. **锁定「烟熏晶透 · Energy v1」**：`shaders/crystal.hlsl` SHA256 `2D0DC9B2387C940DF35F32347C308656CE0D9F73C07CB6891137B86D896C82F3`。不要改文件、行尾或放宽打包哈希校验。新材质另建变体。保持中性烟熏、模糊封面而非抓桌面，不加人工蓝紫染色。两束边光无人操作也反向游走，交汇叠色、柔和压高光、文字区压暗，7.1 秒开始淡出、8 秒回落静态细边。切歌保留封面向外双层柔光涟漪。进度和歌词时钟不能不停重启光效。
2. **边缘不要再出锯齿**：S 单活动 250×42、双活动主体 288×42、R21；M 404×92、L 404×168、R30；Mini 高 14；单位 DIP。堆叠间距 10，分离卫星间隙 8、直径 42，两者不同。实播自适应宽度看 README。保留 1 **物理像素**内高光和区域外扩 2 物理像素保护，透明间隙不抢点击。白色彗星进度和计时主按钮 OPPO 蓝不随意替色。
3. **固定画布**：Per-Monitor DPI v2，主画布 480×260 DIP。`D3D11 → IDXGIFactory2::CreateSwapChainForComposition → Direct2D 1.1 / DirectWrite → DirectComposition`。BGRA8、`FLIP_SEQUENTIAL`、`PREMULTIPLIED`。保留 `ID2D1DeviceContext`、`ID2D1EffectImpl` 和 FXC 编译期 HLSL、私有字体集合 Google Sans Flex / Noto Sans SC / JP。禁止动画中 `ResizeBuffers`、`UpdateLayeredWindow` 或 GDI 混合。
4. **窗口与调度**：`WS_EX_NOREDIRECTIONBITMAP | WS_EX_TOPMOST | WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE`，按需鼠标穿透。高精度 WaitableTimer 驱动约 120 fps，静止停帧，按歌词/秒钟实际需要唤醒。设备移除与目标失效统一重建。`SuspendRenderer()` / `ResumeRenderer()` 必须真释放、恢复交换链和 DComp 视觉树；全屏、锁屏、手动挂起互不误解除。顶部提示、底部 OSD 和提示音不得在保护期间冒出。
5. **生命周期**：用 `Microsoft::WRL::ComPtr`、RAII 和标准容器，不裸 `new/delete`，不手动 `Release()`。禁用功能要撤销所属订阅、线程、定时器、缓存及排队事件，排查旁路唤醒。不要仅隐藏 UI，也不要停掉其他功能仍需的共享资源。保持 `/W4`、Debug `/fsanitize=address`。

## 5. 剩余工作：先修展开，再按差异表推进

已知还剩 **1 个优先交互修复 + 5 批迁移工作**（任务栏、卡片与手势、通知与设备、音乐适配、扩展与数据兼容），另有第 7 节的实机验收。不是只差收尾。原版 `lyric-native/src` 有 42,491 行 Rust，整个 `Rust/crates` 有 83,862 行 Rust，交接提交 `4011289` 中 C++、头文件和 HLSL 共 6,911 行。范围不同，不能按行数推算完成率或剩余工期。

### P0：去掉普通卡片的中档停留（已定位，尚未修复）

- **复现与原因**：实播或示例点击胶囊会先停在 404×92，再点一次才到 404×168。`src/host.cpp` 的 `action(1)` 沿用了早期演示的 `(settings.tier+1)%3`，点击与 F7 共用三档循环；悬停和管道 `expand` 却直接到大卡。`src/settings.cpp` 仅在 `tier==2` 时报告 `expanded=true`，导致中档与状态不一致。
- **以 v5.5.6 实际行为为准**：看 `Rust/crates/lyric-native/src/main.rs:1828` 的 `card_height()`、`:3877` 附近的点击处理和 `:13161` 的 `every_activity_uses_the_music_frame_in_both_size_modes` 测试。普通活动只有收起和展开两个目标，Classic、Mini 的音乐、计时、待办等都直接展开到 **404×168 DIP**。不要把尺寸令牌或旧注释解读为必须经过三次点击。
- **修复要求**：有效单击直接展开，再点空白处收起；保留 `ClickAnywhereExpand`、封面点击、Mini、悬停、卫星切换和控件各自的语义。示例、实播和 F7 都不要额外停一档。保留弹簧连续过渡，允许动画经过 92 DIP，但不能停在那里等第二次点击。通知等临时提示仍可独立使用 404×92，不要删除其几何或修改 Energy 材质。
- **回归要求**：更新 `smoke.ps1` 里两次 F7 才展开的假设。分别验证单击展开、再次收起、禁用任意点击时点主体不展开而点封面一次即展开、控件点击不收起、隔离实播与恢复后的状态。用 `notificationPreview` 实际触发 92 DIP 提示做边缘检测，保留原四种几何的裁切检查。同步修正 README 的三档循环说明。

先用原版 Rust 分支、Go 调用点、现有 C++ 和测试建立一张差异表：**原版行为 / 用户入口或命令 / C++ 落点 / 已实现、部分、缺失或外部依赖 / 复现与验收**。尤其要找“能存但没生效”和“有绘制但点不了”的项目。下面是已知缺口，不是完整清单。做完一批更新差异表并继续，不要只交调研。

### 第一批：任务栏模式

1. 对照 `taskbar.rs` 的 `probe_for_monitor`、`top_dock`、`should_suppress` 和单测，查 `main.rs`、`renderer.rs` 如何消费结果。先把定位和抑制判断拆成可测试的纯几何逻辑，再接窗口。Go 设置入口见 `pages_island.go` 的 `TaskbarModeEnabled`。
2. 接通六项：`TaskbarModeEnabled=false`、`TaskbarAlwaysShow=true`、`TaskbarStyle=Transparent`、`TaskbarDockAlign=Free`、`TaskbarPosition=18`（0–100%）、`TaskbarWidth=340`（220–640）。选项枚举、裁剪和回退按原版，不凭名称猜。逐项验证 `update → state → 屏幕变化 → 重启恢复`。
3. **先解决宽度冲突**：任务栏最大宽 640，主岛画布仅 480。建议独立固定上限的任务栏画布，按显示器 DPI 创建，只在启用时持有。不得将 640 静默截成 480，不拖大普通岛常驻开销，不在每一帧重建。绘制和命中共用转换；展开卡不倒置，顶部通知仍独立出现。
4. 验收：左右/居中布局、自由停靠两端、上下任务栏、自动隐藏仅剩窄条、显示器变化、Explorer 重建、浅深主题、无歌/暂停常驻、逐字歌词、微控制、展开方向、点击穿透。切回普通岛和全屏挂起后确认任务栏窗口、动画和资源退出。真实任务栏场景与模拟几何测试分开报告。

### 后续批次

| 顺序 | 补齐内容 | 验收证据 |
| --- | --- | --- |
| 2 | 对照原版收起、贴边隐藏/唤回、手势、停留和活动优先级，补齐各卡收起与展开、堆叠、顶部弹窗和底部 OSD 差异。 | 每类活动给出触发、切换、抢占、过期、恢复与关闭用例。验证热区和绘制一致、双岛间隙不误点、全屏恢复不重放过期消息。 |
| 3 | 通知点击激活、历史图标、设备分类和电量等。先核对授权与 Windows 公共接口能提供什么。 | 未授权不采集，禁用无残留；启动/恢复无误报，重复插拔去重，未知电量不伪造。模拟结果与真实授权、真实设备分列。 |
| 4 | 盘点音乐专用通道、收藏、联网歌词等与 GSMTC 的差异。确认允许使用的公开接口或独立模块，保留无提供方时的本地降级。 | 验证切歌时旧异步结果不串歌、来源过滤、超时、取消和禁用释放。测试会话通过不代表第三方播放器通过。外部接口缺失明确标注，不能用假数据顶替。 |
| 5 | 逐项查扩展启停、设置热更新、旧数据兼容、错误回执和退出。补齐差异表中的其他岛内功能。 | 连续启停、挂起恢复、跨日、重启、损坏数据回归；核对线程、句柄、订阅、缓存和内存是否回落。外部模块单列，不改 Go 或桌面 DLL。 |

## 6. 构建和验证

环境：Windows x64、VS 2022 C++ 工具、CMake 3.25+、Windows SDK（含 FXC、C++/WinRT、DirectWrite 3）、与 Go 中心匹配的 Go 工具链。当前工程是 **C++23**，不要退回 C++20。Clang-cl 另用构建目录和 `-T ClangCL`。在有交互桌面的会话测试，分步执行，任何一步退出码非零先排查。

```powershell
cmake -S Cpp/island-core -B Cpp/island-core/build-native -G 'Visual Studio 17 2022' -A x64
cmake --build Cpp/island-core/build-native --config Release --parallel 4
ctest --test-dir Cpp/island-core/build-native -C Release --output-on-failure

$root = (Resolve-Path Cpp/island-core).Path
$env:DOTISLE_TEST_IMAGES = "$root\build-native"
go -C Go/settings-center run -mod=readonly "$root\tests\activities.go" "$root\build-native\Release\LyricIsland.exe"

powershell -NoProfile -ExecutionPolicy Bypass -File Cpp/island-core/smoke.ps1 -Launcher -Idle -Edges -GoClient
powershell -NoProfile -ExecutionPolicy Bypass -File Cpp/island-core/smoke.ps1 -Launcher -Media -GoClient
```

两组 smoke **串行**运行，测试时不要操作示例窗口。最后做一次完整包级回归：

```powershell
powershell -NoProfile -ExecutionPolicy Bypass -File Cpp/island-core/package-preview.ps1
```

脚本包括 Release 构建、CTest、原 Go 中心 vet / 测试与构建、打包与解压校验、活动协议和两组 smoke。只运行 `cmake --install` 不会带上 Go 中心。保留失败日志，不要降低阈值、删除断言或绕过哈希检查来制造通过。

**隔离规则**：优先用现有脚本。自建测试也必须用唯一的 `LYRICISLAND_TEST_PIPE=LyricIsland.Settings.test.cpp.<PID>` 和临时 `--data-dir`，媒体测试限定 `DOTISLE_POC_SOURCE=island_media_fixture`。不要向正式管道发命令、结束用户进程、控制真实播放器、更改系统音量、播放真实提示音、读取私密通知正文或账号秘密。真实设备、音响、全屏游戏等需用户配合的项目单列人工验收。不要覆盖正式版、提交、打标签或发布。

手动示例快捷键：`Ctrl+Alt+F7` 切尺寸，`F8` 示例切歌，`F9` 挂起/恢复，`F10` 示例双活动或实播切活动，`F11` 退出（均带 `Ctrl+Alt`）。

## 7. 交接时的证据与最终交付

以下是**上次预览包记录**，仅供比较，不是你修改后的测试结果：

- Release 构建、CTest 3/3、Go vet 与测试、MyGo 硬件路径、包解压校验、Go 联调与重启、隔离 SMTC 和本地歌词验证通过。150% DPI 四档边缘检查未发现非零 Alpha 被窗口区域裁掉；这不等同所有 DPI 的肉眼抗锯齿验收。
- 当时动画约 120.1 提交帧/秒、含 Present 绘制约 0.58 ms、私有工作集约 45–48 MiB、挂起约 26.76 MiB、静态 2 秒零提交。提交频率不等于屏幕刷新率，也不是跨机器保证。截图和性能采样分开做。
- **仍未证明**：Debug ASan（交接机器缺 x64 ASan 库，补装后再跑，不能禁用）、真实多屏跨 DPI、独占游戏 Independent Flip、授权通知、真实设备插拔与扬声器、第三方播放器专用通道、完整 Go 布局编辑器 GUI，以及与原版同机同场景的内存优劣。

最终交付请给出：本次修改文件与工作区原有改动的区别、更新后的差异表、实际运行命令和结果、失败/未验/外部依赖、预览 ZIP 路径和 SHA256。对比原版时保持同机、同 DPI、同活动与采样时长，分别记录动画、静止、挂起和恢复时的帧间隔、绘制耗时、私有工作集与私有提交量。**只有岛内差异有逐项证据、原启动器与原 Go 客户端兼容、无 Rust 运行依赖，才可称为完整替换；否则继续标注为预览版。**
