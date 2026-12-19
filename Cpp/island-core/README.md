# DotIsle C++23 原生岛 · 多活动预览版

基线：`v5.5.6`（`33d8858`）。解压整个目录，双击 `LyricIsland.exe` 接入系统播放器，或双击 `island_poc.exe` 看示例动画。单击岛面展开或收起，`Ctrl+Alt+F11` 退出。不要覆盖生产安装。正式版已启动时请先退出正式版或使用独立测试管道。

启动器、宿主、媒体、计时、待办和绘制均为 C++。便携预览包另含原版 Go 设置中心，不依赖 Rust 程序或运行库。**不是完整的 v5.5.6，也不要对正式安装目录做覆盖升级。** 任务栏模式、全部卡片/交互、联网歌词、专用播放器、桌面组件、更新安装链与扩展服务尚未齐备。未实现的命令返回 `success:false`，不模拟成功。AI 配额、邮箱验证等网络业务不在本 DLL 内；保存设置不代表服务已接入。

实播启动先读取本地使用声明记录，未同意时显示原文。通过托盘打开控制中心、切换活动、启动番茄钟/秒表/倒计时或退出。滚轮切换活动；无活动时收起的实播岛会隐藏。展开的计时卡可暂停、恢复、重置、计次或延长阶段；待办卡可完成或推迟 10 分钟。示例和实播数据隔离。烟熏玻璃使用模糊封面，不捕获桌面。

## 保留材质：烟熏晶透 · Energy v1

阶段一确认保留的默认外观为 `shaders/crystal.hlsl` 的动态光场版本。保留中性四段烟熏遮罩、封面取色、两束以不同角速度自动反向游走并在交汇处叠色的边光、文字区域压暗、1 物理像素内高光，以及切歌时从封面扩散的双层柔光。无需鼠标移动即可看到流光；第 7.1 秒开始淡出，第 8 秒回落到静态细边框。后续卡片布局和业务接入沿用这套材质，不用静态渐变替代。新材质应单独实现，保留本版可选。

## 构建与运行

需要 VS 2022 C++ 工具、Windows SDK（含 FXC、C++/WinRT 和 DirectWrite 3）及 CMake 3.25+。在仓库根目录运行：

```powershell
cmake -S Cpp/island-core -B Cpp/island-core/build-native -G 'Visual Studio 17 2022' -A x64
cmake --build Cpp/island-core/build-native --config Release --parallel
ctest --test-dir Cpp/island-core/build-native -C Release --output-on-failure
cmake --install Cpp/island-core/build-native --config Release --prefix Cpp/island-core/build-native/preview
powershell -NoProfile -ExecutionPolicy Bypass -File Cpp/island-core/package-preview.ps1
```

使用 C++23（VS 2022 下 CMake 可能映射为 `/std:c++latest`）。使用 Clang-cl 时在独立构建目录配置 `-T ClangCL`。Debug 强制使用 AddressSanitizer，需安装对应架构的 ASan 运行库。运行时保持生成的 `Assets` 目录与可执行文件同级。

只执行 CMake 安装不含控制中心。`package-preview.ps1` 会从源码另编译 Go 中心，运行原有测试、核验包内二进制及哈希，在解压目录验证 v1 管道和隔离媒体会话。该脚本不是正式版发布流程。

单击空白处切换收起与展开（404×168 DIP）。全局快捷键为 `Ctrl+Alt` 加以下功能键：F7 切换展开/收起、F8 示例切歌、F9 手动挂起/恢复、F10 实播切换活动或示例切换双活动、F11 退出。检测到所在显示器前台全屏时默认自动挂起，此时手动恢复不会覆盖全屏保护。

经典胶囊有两个以上活动时，`IslandDualSatellite` 在主体右侧留出 8 DIP 透明间隙，再绘制直径 42 DIP 的独立圆岛。它与主体共用一张预乘画布和原版 Energy 着色器，静止时窗口区域为两块的并集。图标按活动顺序显示下一项，点击切换；Mini 与展开态无卫星。关闭 `ClickAnywhereExpand` 后仍可点封面展开。

`src/displays.cpp` 使用与基线相同的屏幕接口路径或设备名和几何信息匹配显示器，断开时回退主屏，不改已保存的显示器偏好。非悬浮模式可在空白处横滑切换活动；开启 `Floating` 时拖动优先，释放后按工作区保存 `CenterX`、`TopFraction` 和 `Display`。跨 DPI 的实际多屏热插拔仍需实机验证。

控制台与调试器每秒报告提交帧率、含 Present 的绘制耗时、帧间隔、私有工作集与私有提交量。提交频率不等同显示器实际刷新率，打开截图时不要做性能基准比较。

## 实播模式

`LyricIsland.exe` 默认实播，`--demo` 切换示例；也可用 `DOTISLE_POC_MEDIA=1` 或 `0` 选择实播或示例。`src/media.cpp` 在工作线程优先通过 Windows GSMTC 枚举系统媒体会话、读取媒体属性和时间轴，优先使用正在播放的当前会话，默认排除浏览器；`DOTISLE_POC_SOURCE` 可限定媒体来源。

当系统缺失 `Windows.Media.Control.dll`（如部分精简版 Windows 镜像中 `GlobalSystemMediaTransportControlsSessionManager.RequestAsync()` 返回 `REGDB_E_CLASSNOTREG` / `0x80040154`）或 GSMTC 不可用时，内核不再锁死在 `mediaMode = "unavailable"`，而是自动切换到**桌面播放器降级采集通道**（对应 `capabilities.exclusiveAdapters = true`，不以 GSMTC 可用为前置条件），并在 `/api/v1/state` 的 `mediaBackend` 中标明当前后端（如 `Windows GSMTC`、`Desktop Fallback (Netease CDP)`、`Desktop Fallback (Netease Native)`、`Desktop Fallback (QQ Transport)`、`Desktop Fallback (Window/UIA)`）：

- **网易云音乐（`cloudmusic.exe`）**：
  - **免参数默认路径**：未带调试参数启动时，自动组合 `cloudmusic.dll` 只读原生时间轴（`NeteaseNative`）与窗口标题/UI Automation（`NeteaseWindow`）采集曲目、歌手、播放状态、精确进度与无焦点拖动/控制，并无缝接入本地/在线歌词管线及喜欢（`Ctrl+L`）操作；
  - **可选 CDP 静默路径（`--remote-debugging-port=9223`，端口由 `NeteaseCdpPort` 配置）**：不仅提供精确进度同步与跳转，在 SMTC 缺失的降级模式下还可直接读取 `songId`、曲目名、歌手、专辑、封面 URL、播放状态，并支持通过 CDP 触发播放/暂停/切歌控制；当 9223 端口未监听时自动无感回退至窗口标题 + 原生/UIA，无需用户强制配置。
- **QQ 音乐（`QQMusic.exe`）**：通过只读本地传输管道（`QQMusicTransportServer`）采集曲目、歌手、专辑、精确进度与实时歌词，管道未连接时回退到窗口标题解析。
- **常见桌面播放器**：兼容酷狗（`KuGou.exe`）、酷我（`kwmusic.exe`）、Spotify（`Spotify.exe`）、foobar2000（`foobar2000.exe`）、汽水音乐、MusicBee、AIMP、YesPlayMusic、LX Music、PotPlayer 等常见 `曲目 - 歌手` / `歌手 - 曲目` 窗口标题格式，接入本地/在线歌词与媒体键（`VK_MEDIA_*`）控制回退。
- 仅当 GSMTC 不可用且无任何可用降级通道（例如来源过滤排除了全部受支持桌面播放器或处于隔离测试模式）时，才回退为 `mediaMode = "unavailable"`。

`src/sources.cpp` 支持全部/指定播放器、独立浏览器开关、排除列表与旧版 `AllowedSources` 迁移。`SelectedSources` 按基线以数组写入文件，管道 `update` 接收数组，`state.settings` 适配 Go 的分号文本读取方式。切换来源规则后重新选择会话。`LocalFolders` 按设置顺序在本地目录内直接匹配 LRC，最后回退至 `Data/Lyrics`。增删目录不必切歌；不递归扫描、不索引曲库。

标准示例为 250×42 / 288×42 DIP。实播音乐开启 `AutoCompactWidth` 后根据 DirectWrite 字宽及 `AutoCompactMaxWidth` 调整，放大与缩小分别等待 80 与 300 ms，固定宽度使用 `CompactWidth`。为保证抗锯齿边缘和卫星不超出固定画布，实际宽度上限为单岛 476、双岛主体 376 DIP。`CompactTranslation` 与展开译文独立；按 v5.5.6 的 `compact_second_line_requires_a_translation_and_ignores_next_line` 规则，收起时无译文不拿下一句代替，Mini 只显示一行。

`src/lyrics.cpp` 读取便携包 `Data/Lyrics/歌手 - 歌名.lrc` 或 `Data/Lyrics/歌名.lrc`，支持 UTF-8、多个时间标签、毫秒 offset、同戳翻译和增强 LRC 逐字时间标签。切歌时加载，`WordHighlight` 结合 DirectWrite 命中位置做高亮，支持 `Translation`、`LyricProgressColor` 和 `FontSize`。可通过 `--data-dir` 指定数据目录；`DOTISLE_POC_MEDIA_DIR` 只覆盖歌词根目录。WIC 在后台解码 192² 预乘封面。渲染器与管道使用同一份快照。歌词和进度更新不重置 Energy；流光结束后，M/L 档仍按秒更新播放时间，有逐字歌词时按需更新高亮。

实播右击打开菜单。展开卡的播放、上/下一首、可寻址进度条和管道 `media` 指令会控制实际会话（降级模式下自动复用网易云 CDP / UIA 或系统媒体键 `VK_MEDIA_*` 回退）。音频按钮点击切换默认播放设备静音，悬停滚轮每格调整 2%；测试管道禁止写入系统音量。网易云实播支持通过喜欢按钮或 `favorite` 命令触发 `Ctrl+L` 收藏。`state.mediaMode` 区分 `demo`、`starting`、`live` 和 `unavailable`。

## 数据与接口

`src/model.cpp` 在管道线程串行处理业务，窗口通过队列发送操作，渲染线程只读不可变活动快照。原生版保留 `settings.json` 未识别字段；计时、流程、待办分存 `timers.json`、`workflows.json` 和 `todos.json`，写入使用同目录临时文件、刷新和原子替换。计时器重启后为暂停状态。`--demo` 不写正式文件。损坏文件会报告错误并阻止覆盖。

- `src/focus.cpp`：最多 8 个独立计时器、4 种计时模式、计次、版本校验、工作流编辑与模板。延迟唤醒不消耗未展示的下一阶段。
- `src/tasks.cpp`：待办保存、完成、删除、恢复、每日重置、跨日推迟、快捷提醒解析和幂等提交。
- `src/quick.cpp`：托盘「一句话提醒」或 `QuickReminderHotkey` 打开非阻塞原生输入框，先解析时间再确认创建。原 Go 中心未消费 `pendingAction=quickReminder`，因此快捷键直接使用宿主输入框，不改 Go。热键要求修饰键 + 字母、数字或 F1–F24，留空注销；仅正式实播注册，测试管道和示例只校验格式。`state.quickHotkeyActive` 表示注册状态。C++ 测试临时注册组合键、验证释放，通过隐藏窗口验证预览和确认，不发送键盘输入。
- `src/rules.cpp`、`src/tracking.cpp`：应用进入和累计前台时长规则、冷却、推迟、跨日处理、35 天用机记录与 7 日专注统计。规则默认关闭。保存至 `rules.json`、`usage.json`、`screen-time.json`、`focus-stats.json`。
- `src/notifications.cpp`、`src/activation.cpp`：只在实播且 Windows 已授权时监听通知来源，不主动申请权限；已授权时安全读取 Toast 文本摘要并在开启 `VerificationCodeEnabled` 时提取 4–8 位验证码；支持名单、暂停、历史清除、1–30 天保留期、通知点击/历史记录公共 Shell API 激活应用（`historyOpen`）与 `IShellItemImageFactory` 32×32 PNG 图标提取（`notificationSourceIcon`）。`history.json` 最多 200 条。
- `src/taskbar.cpp`：支持任务栏模式（`TaskbarModeEnabled`、`TaskbarAlwaysShow`、`TaskbarStyle`、`TaskbarDockAlign`、`TaskbarPosition`、`TaskbarWidth` 220–640 DIP）。启用时独立持有 720×260 DIP 画布与窗口，关闭或全屏/自动隐藏抑制时释放资源；支持顶部/底部任务栏方向自动适配（底部向上展开、顶部向下展开）、浅深主题、逐字歌词、悬停三枚微控制按钮、无歌常驻与 Z-Order 保活；顶部通知仍独立弹出。
- `src/battery.cpp`：通过 Windows 公共 PnP 属性 `DEVPKEY_Bluetooth_Battery` 枚举无线设备真实电量（未知不伪造），同步到 `deviceBatteries` 及常驻轮播（支持时间、系统 CPU/内存占用、无线设备电量）。
- `src/sound.cpp`：通知、待办与计时、设备三类独立开关和音量。支持 `soundSelect`、`soundPreview`、`deviceSoundPreview`、`resetBuiltinSounds`、12 种内置 WAV 与自定义音色（本地非重解析路径，≤8 MiB、≤10 秒、16 位单/双声道 PCM、8–48 kHz）。提示在首帧提交后播放，不依赖历史开关。使用系统 XAudio2，调整 PCM 不改系统音量，播放完成或暂停、挂起、全屏、锁屏时回收引擎、声部与采样。`LyricIsland.Settings.test.*` 管道只解码不打开音频设备，试听回传 `mutedForTest:true`，不代表真实扬声器已验证。
- `src/system.cpp`、`src/host.cpp`：麦克风和精确式触控板状态采样、默认播放端点音量、Caps/Num 锁定位采样（无输入钩子，不保证捕获所有切换）。系统状态支持顶部岛内与独立底部 `Bottom` 提示，关闭或挂起时销毁底部窗口和绘制资源。
- `src/devices.cpp`：Core Audio 端点和系统设备变更触发快照，按可用的容器标识合并，启动/恢复静默，暂停或禁用时注销监听并清空队列。支持耳机、音响、HID 手柄、鼠标、键盘、WPD 便携设备和可移动磁盘。只读取设备元数据，不读取输入内容。未覆盖通用 USB 枚举、电量、所有驱动分类和共享接收器后的独立设备；USB 图标可模拟预览。
- `src/layout.cpp`：六模块自定义音乐卡、移动元素、调整文字和轨道宽度。采用 400 DIP 存储坐标，展开为 404×168 DIP，缩放后共用绘制与命中几何。默认未改动的草稿保留五键布局，模块重排后可使用翻译和设置按钮。`src/transport.cpp` 按八套主题加载仓库 SVG，`Ripple`、`Glaze` 分别兼容为 `Reef`、`Mist`，没有 Direct2D SVG 接口时回退到基础矢量按钮。
- `islandPreview`、`musicLayoutPreview`、`playbackProgressPreview` 返回离屏透明 PNG，不额外创建窗口。支持 14 DIP Mini、间距、双活动、展开、20 DIP 布局边距、8 种进度条与 16 种滑块。支持四坐标 `MotionCurve`，清空后使用弹簧。**Go 布局编辑器另有 `desktop.Layout` 调用，本包不包含 `dotisle_desktop.dll`；管道预览通过不代表整套编辑器 GUI 已可用。**

## 隔离验证

```powershell
powershell -NoProfile -File Cpp/island-core/smoke.ps1 -Edges -Idle
powershell -NoProfile -File Cpp/island-core/smoke.ps1 -Launcher -GoClient -Idle
powershell -NoProfile -File Cpp/island-core/smoke.ps1 -Media -Launcher -GoClient
```

`-Edges` 用 WIC 读回同目录 `tier0.png` 至 `tier3.png`，将每个非零 Alpha 像素与真实窗口区域比较。`-Idle` 在同一代可见渲染器上检查停止提交。测试期间请勿操作示例窗口。`-Launcher` 使用 C++ 启动器，验证 `--module-check` 和 DLL 入口。`-GoClient` 用 Go 设置中心现有的 `island.Request` 验证状态、心跳、未支持命令和退出，仅此选项需要 Go。

`-Media` 限定 C++ 测试会话 `island_media_fixture`，验证非零起始时间轴、两首测试曲、本地歌词、封面、暂停恢复、全屏手动挂起和降频。不向用户播放器发送指令，也不验证具体播放器的控制能力。与 `-Edges`、`-Idle` 分开运行。可传 `-Runtime` 指向已解压的包目录。

独立示例 EXE 默认使用 `LyricIsland.Settings.test.cpp.<PID>`，DLL 默认使用正式管道。并排运行时请使用 `LYRICISLAND_TEST_PIPE=LyricIsland.Settings.test.<唯一后缀>`，另传独立的 `--data-dir`。`tests/activities.go` 通过原版 Go `island.Request` 校验活动与预览协议、设置、跨进程恢复、PNG 边缘和损坏文件保护；`tests/activity.cpp` 额外覆盖睡眠间隔、闰日、旧版本操作拒绝、显示器回退、设备基线启停、重复事件与 DLL 服务 ABI。模拟设备、锁屏和通知不能替代实际插拔、系统权限及全屏游戏的人工验收。
