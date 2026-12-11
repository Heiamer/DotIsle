# 点屿 · 常驻自由拼接长条（Strip）设计与实施规格

> 适用基线：`main` @ V5.5.5
> 文档用途：交给编码执行者直接实施。所有尺寸单位均为 DIP，坐标均相对**胶囊左上角**。
> 核心目标：将「灵动岛常驻」升级为**多模块横向自由拼接的常驻状态长条**（支持双行精致风与单行极简风），所有模块可自由开关与排序，宽度随内容自适应，深浅色外观自动适配。

---

## 0. 给执行者的硬性约束（先读）

1. **只改本文列出的范围**，不要顺手重构无关模块（尤其 `main.rs` 体量巨大，只做最小插入）。
2. **新增代码注释与提交说明一律使用简体中文**；不得在新增代码、注释、界面文案中出现任何手机或硬件厂商的品牌名。已有常量名（如 `COS17_*`）照旧引用，不改名。
3. **不改现有展开卡、任务栏模式与 Mini 尺寸模式**：本文只升级 `Anchor::Island` 下开启「灵动岛常驻」时的收起胶囊形态；展开后仍复用现有音乐卡 / AI 额度卡 / 常驻展开卡。
4. **向后兼容**：旧配置键 `IslandResidentShowTime / IslandResidentShowSystem / IslandResidentShowDevices` 必须自动迁移为 `IslandResidentStripModules`（见 §6.2），老用户升级不丢内容。
5. **零空转与按需采样**：
   - 仅在长条可见时刷新硬件指标（1s 一次，避免高频重绘）；岛隐藏 / 全屏隐藏时立即暂停。
   - **磁盘读写 PDH 采样仅在用户启用 `disk` 模块时开启**；未启用时不创建计数器。
   - 音频波形仅在有媒体播放且开启了动画时跳动；无播放或开启“减少动态效果”时静止。
6. **不做高风险项**：不做前台游戏 FPS / 1% low 帧率监控（避免图形钩子与反作弊误报），不做未公开音频切换接口。
7. 每个阶段完成后必须通过 §10 的全部测试命令，再进入下一阶段。

---

## 1. 现状与可复用代码（实施前必读）

| 文件 | 现状与复用方式 |
| :--- | :--- |
| `Rust/crates/lyric-native/src/resident.rs` | 现有常驻状态与视图模块。重构为长条模块布局计算与视图构建纯逻辑。 |
| `Rust/crates/lyric-native/src/a1_panels.rs` | `a1_resident_compact()`（约 L999）：替换为拼接长条渲染入口；颜色常量 `COS17_*` 在文件顶部。 |
| `Rust/crates/lyric-core/src/island_layout.rs` | 胶囊尺寸常量；需补充长条高度与最大宽度常量。 |
| `Rust/crates/lyric-native/src/main.rs` | 约 L849–940（常驻数据组装）、L1895–1910（`self.layout.reserve_compact(...)` 宿主窗口宽度预留）、L3281（命中测试）、L3808（动作分发）、L6319（状态上报）、L7555（配置变更刷新）。 |
| `Rust/crates/lyric-native/src/config.rs` | 默认值（L8–10）、布尔白名单（约 L732）、数值范围表（约 L365 / L549）、枚举校验（参考 `HiddenDisplay` 约 L630）。 |
| `Rust/crates/dotisle-domain/src/desktop_widgets.rs` | `Metrics` 已有 `cpu_percent`、`memory_percent`、`memory_used_gib`、`gpu_percent`、`net_rx_kbps`、`net_tx_kbps`、`battery_percent`、`external_power`、`wireless_devices`。**仅需增量补 4 个可选字段**（见 §5）。 |
| `Rust/crates/allegro/src/telemetry.rs` | 现有 PDH 懒加载硬件采集引擎，在此按需补充 CPU 频率、GPU 显存、磁盘读写。 |
| `Rust/crates/lyric-native/src/volume.rs` | 默认音频端点 `IAudioEndpointVolume` 范例，可照抄实现麦克风静音切换。 |
| `Rust/crates/lyric-native/src/ai_quota*.rs` | 现有 AI 额度数据，直接提取最多 3 个已启用来源的剩余百分比给 `ai_quota` 圆环。 |
| `Rust/crates/lyric-native/src/main.rs` 中 `shared_widget_data.value["island-weather"]` | 现有天气数据（`temperature`、`code`、`stale`）。 |
| `Go/settings-center/ui/pages_island.go` | 约 L300–314：“灵动岛常驻”设置区；辅助函数 `islandToggles / islandChoices / islandRange / islandHeading / islandBool`。 |

---

## 2. 视觉形态与两种风格

开启「灵动岛常驻」后，收起胶囊呈现为**自由拼接长条**，高度与圆角由风格决定，宽度由已启用模块自动计算，支持深色烟熏水晶与浅色毛玻璃双套外观自动适配。

### 2.1 风格 A：`stacked`（双行精致风 · 默认）

- **尺寸**：高 `42`，圆角 `21`，左右内边距 `14`，模块间距 `10`。
- **特点**：硬件指标采用 **20×20 彩色字母进度环 + 右侧上下双行主/副数值**；网速与磁盘采用上下双行等宽右对齐；最右侧可接多个多彩 AI 额度圆环。

```
┌──────────────────────────────────────────────────────────────────────────────────────────────────┐
│ [封面] 实时歌词文本        |||||  🎙  (96)  (C)23%   (G)73%   (M)58%   ↑ 3.8 KB/s  R   0 B/s  ◎◎◎ │
│                                              4.1GHz   3.4G     35.9G   ↓ 1.7 KB/s  W 236 KB/s    │
└──────────────────────────────────────────────────────────────────────────────────────────────────┘
  14     弹性宽 120..240     波形   麦  电量环 字母环+双行硬件指标        双行网速    双行磁盘   AI额度环 14
```

### 2.2 风格 B：`inline`（单行极简风）

- **尺寸**：高 `34`，圆角 `17`，左右内边距 `12`，模块间距 `8`。
- **特点**：全部模块单行横向紧排，左侧硬件标签 + 小进度环 + 百分比，中间时钟日期与横置电池，右侧迷你音乐封面 + 滚动歌名/歌词 + `⏮ ⏸ ⏭` 三键直控 + 音浪 + `📌` 置顶图钉。

```
┌──────────────────────────────────────────────────────────────────────────────────────────────────┐
│ CPU ○ 10%  RAM ○ 38%  GPU ○ 33%   10:15  12月11日  [🔋] 100%  [封面] 歌名/歌词  ⏮ ⏸ ⏭  ||||  📌 │
└──────────────────────────────────────────────────────────────────────────────────────────────────┘
  12  单行标签+进度环+百分比         时间    日期     横置电池   弹性媒体区 + 三键直控 + 音浪   图钉 12
```

### 2.3 深浅色配色规范

| 语义 | 深色外观（烟熏水晶） | 浅色外观（浅色毛玻璃） |
| :--- | :--- | :--- |
| 主文字 / 数值 | `COS17_INK` | `0xff18181b` |
| 副文字 / 单位 / 日期 | `COS17_MUTED` | `0xff52525b` |
| 图标默认色 | `COS17_BODY` | `0xff3f3f46` |
| 进度环底轨 | `COS17_TRACK` | `0x1a000000` |
| CPU 进度环 | `0xff22b8cf`（青） | `0xff0891b2` |
| GPU 进度环 | `0xff6366f1`（蓝紫） | `0xff4f46e5` |
| 内存 进度环 | `0xff3b82f6`（蓝） | `0xff2563eb` |
| 电量正常 / 充电 | `COS17_GREEN`（`0xff30d158`） | `0xff16a34a` |
| 电量低（≤20%）/ 麦克风激活或静音 | `COS17_ORANGE`（`0xffff9f0a`） | `0xffea580c` |
| AI 额度环（按序循环） | 青 `#22B8CF` / 紫 `#A855F7` / 蓝 `#38BDF8` | 同左（饱和度略深） |
| 图钉激活态 | `COS17_BLUE` | `COS17_BLUE` |

> 所有数值一律开启等宽数字（`tabular-nums`），避免网速、频率与百分比跳动导致整条抖动。

---

## 3. 可自由勾选与排序的 13 种模块

用户通过 `IslandResidentStripModules` 自由勾选并决定从左到右的排列顺序：

| 标识 | 名称 | `stacked`（高 42）画法与宽 | `inline`（高 34）画法与宽 | 交互与自动隐藏规则 |
| :--- | :--- | :--- | :--- | :--- |
| `media` | 音乐与歌词 | `26×26` 圆角封面(r=6) + 弹性歌词/歌名（13/500，超长平滑滚动或省略）+ 可选三键直控 + `18×14` 音频波形；宽 **120..240**（开启三键时 **176..296**） | `20×20` 圆角封面(r=5) + 弹性歌名/歌词（12.5/500）+ `⏮ ⏸ ⏭`（各 `18×18`）+ `14×12` 音浪；宽 **156..276** | 点封面/歌名展开音乐卡；点三键直接切歌/播放暂停。无媒体播放且 `IslandResidentStripHideIdleMedia = true` 时自动折叠（占宽 0）。 |
| `mic` | 麦克风状态 | `16×16` 麦克风图标（正在被占用或已静音时亮橙色，静音带斜线；空闲低对比）；宽 **20** | 同左；宽 **18** | 点击直接切换默认采集设备静音；悬停提示当前状态。 |
| `battery` | 本机电量 | `22×22` 圆形进度环（环宽 2.2），环心 `9.5/600` 居中数字（如 `96`）；宽 **26** | `20×11` 横置电池图标（内填电量）+ `100%`（12/600）；宽 **56** | 台式机（`battery_percent == None`）自动隐藏（占宽 0）。 |
| `cpu` | CPU 监控 | `20×20` 青色进度环（环心字母 `C` 9.5/700）+ 4px + 右侧双行：上 `23%`（12/600），下 `4.1GHz`（9.5/400 副色）；宽 **66** | `CPU`（11/500 副色）+ `14×14` 进度环 + `10%`（12/600）；宽 **74** | 频率为空时第二行显示 `CPU`。 |
| `gpu` | GPU 监控 | `20×20` 蓝紫进度环（环心字母 `G`）+ 4px + 上 `73%` / 下 `3.4G`（已用显存）；宽 **66** | `GPU` + `14×14` 进度环 + `33%`；宽 **74** | 显存为空时第二行显示 `GPU`；两者均空自动隐藏。 |
| `memory` | 内存监控 | `20×20` 蓝色进度环（环心字母 `M`）+ 4px + 上 `58%` / 下 `35.9G`（`memory_used_gib`）；宽 **68** | `RAM` + `14×14` 进度环 + `38%`；宽 **76** | `memory_used_gib` 为空时第二行显示 `内存`。 |
| `network` | 实时网速 | 上下双行右对齐（10.5/500）：上 `↑ 3.8 KB/s`，下 `↓ 1.7 KB/s`；宽 **82** | `↑3.8K ↓1.7K`（11.5/500）；宽 **86** | 两者均空自动隐藏。 |
| `disk` | 磁盘读写 | 上下双行右对齐（10.5/500）：上 `R   0 B/s`，下 `W 236 KB/s`；宽 **84** | `R 0B W 236K`（11.5/500）；宽 **88** | 仅启用此模块时采样；无数据自动隐藏。 |
| `ai_quota` | AI 额度环 | 每个已启用来源绘 `24×24` 彩色进度环（环宽 2.2）+ 中心来源简标，最多 3 个，间距 6；宽 **`24*n + 6*(n-1)`** | 每个 `20×20` 彩色进度环，最多 3 个，间距 5；宽 **`20*n + 5*(n-1)`** | 悬停提示来源名、剩余百分比与重置时间；点击展开 AI 额度卡。无已启用来源占宽 0。 |
| `clock` | 时间与日期 | 上 `21:05`（12.5/600）+ 下 `12/11 周四`（9.5/400 副色）；宽 **56** | `21:05`（13/600）+ 6px + `12月11日`（11.5/400 副色）；宽 **98** | 点击展开现有常驻卡。 |
| `weather` | 天气 | `16×16` 天气图标 + `22°`（12/600）；宽 **48** | 同左；宽 **46** | 未填城市或数据过期占宽 0。 |
| `devices` | 无线设备 | `14×14` 耳机图标 + 第一台已连接设备电量（如 `92%`）；宽 **48** | 同左；宽 **46** | 无已连接设备占宽 0。 |
| `pin` | 置顶防缩图钉 | `22×22` 圆形热区 + `13×13` 图钉图标；宽 **24** | 同左；宽 **22** | 点击切换“钉住”运行时状态：钉住后忽略空闲降透明与最大化避让。 |

### 格式化纯函数规范（必须单测）

- **速率 `fmt_bytes_rate(kbps)`**：`< 0.001` → `0 B/s`；`< 1.0` → `{:.0} B/s`（乘 1024）；`< 1024.0` → `{:.1} KB/s`（≥100 时取整 `{:.0} KB/s`）；否则 `{:.1} MB/s`。`inline` 短格式去空格与 `/s`，单位简写 `B / K / M`。
- **频率 `fmt_ghz(ghz)`**：`{:.1}GHz`。
- **容量 `fmt_gib(gib)`**：`< 10.0` → `{:.1}G`；`≥ 10.0` → `{:.1}G`（保留 1 位小数，如 `3.4G`、`35.9G`）。
- **百分比**：`{:.0}%`，非有限值显示 `—`。

---

## 4. 动态宽度、溢出裁剪与交互规则

### 4.1 宽度计算纯函数（`layout_strip`）

1. 读取已启用且当前可见的模块列表（跳过条件满足者不计入）。若全部不可见，兜底显示 `clock`。
2. 允许的最大宽度：`max_w = (monitor_work_w - 64.).min(IslandResidentStripMaxWidth).max(220.)`。
3. 设左右内边距 `pad = 14 / 12`（stacked / inline），模块间距 `gap = 10 / 8`。
4. 先汇总除 `media` 外所有可见模块的固定宽 `fixed_total`（含各自间距与两侧内边距）。
5. 若包含可见的 `media`：
   - 令 `avail = max_w - fixed_total - gap`；
   - `media_w = avail.clamp(media_min_w, media_max_w)`。
6. 若总宽仍 `> max_w`：从模块列表**末尾**依次剔除模块，直到总宽 `≤ max_w`（至少保留第 1 个模块并限制其宽 ≤ `max_w - 2*pad`）。
7. **宿主窗口宽度预留**：`main.rs` 的 `self.layout.reserve_compact(...)` 必须将 `Strip` 当前计算宽与 `IslandResidentStripMaxWidth`（上限受显示器宽约束）纳入最大值，保证 swapchain 与视觉窗口不裁切超宽胶囊。
8. 宽度变化（如歌曲开始播放展开 `media`、或增删模块）走现有 `compact::Resize` 平滑过渡；减少动态效果时直接生效。

### 4.2 点击与悬停交互

- 点击具体可交互子元素（`⏮ ⏸ ⏭`、`mic`、`ai_quota`、`pin`）只执行对应动作，**不触发**整体展开。
- 点击 `media` 封面或歌词文本 → 展开音乐卡。
- 点击其他空白或指标区域 → 按现有 `ClickAnywhereExpand` 展开常驻面板（或打开控制中心）。
- **低打扰支持（轻量可选）**：
  - 当开启 `IslandResidentAvoidMaximized` 且同屏前台窗口最大化（排除桌面 `Progman`/`WorkerW` 与任务栏，且未点击 `pin` 钉住）时，将长条透明度平滑降至 `IslandResidentIdleOpacity`（如 `50%`），鼠标移入即恢复 `100%`。

---

## 5. 硬件遥测与麦克风能力补充

### 5.1 `Metrics` 增量字段（`dotisle-domain/src/desktop_widgets.rs`）

全部使用 `#[serde(default)]` 与 `Option<f64>`，兼容旧序列化数据：

```rust
pub cpu_freq_ghz: Option<f64>,
pub gpu_vram_used_gib: Option<f64>,
pub disk_read_kbps: Option<f64>,
pub disk_write_kbps: Option<f64>,
```

### 5.2 采集实现（`allegro/src/telemetry.rs`）

- **CPU 频率**：读取 `CallNtPowerInformation(ProcessorInformation)` 的 `CurrentMhz / 1000.0`（或 PDH `\Processor Information(_Total)\% Processor Performance` × 基准频率），取有效均值；失败返回 `None`。
- **GPU 显存**：PDH `\GPU Adapter Memory(*)\Dedicated Usage` 汇总字节数转 GiB；失败返回 `None`。
- **磁盘读写**：PDH `\PhysicalDisk(_Total)\Disk Read Bytes/sec` 与 `\PhysicalDisk(_Total)\Disk Write Bytes/sec` 转 KB/s；**接受布尔参数 `collect_disk: bool`，仅 `true` 时采集**，默认关闭。

### 5.3 麦克风静音与使用状态

- **静音切换**（新建 `mic_control.rs`）：参照 `volume.rs`，通过 `GetDefaultAudioEndpoint(eCapture, eCommunications)`（失败回退 `eConsole`）获取 `IAudioEndpointVolume`，提供 `get_muted()` 与 `toggle_mute()`；触发后 800ms 内抑制重复的系统状态弹窗。
- **使用状态检测**（新建 `capability_usage.rs`）：每 2s 检查 `HKCU\Software\Microsoft\Windows\CurrentVersion\CapabilityAccessManager\ConsentStore\microphone`（含 `NonPackaged`）下是否存在 `LastUsedTimeStart != 0 && LastUsedTimeStop == 0`（排除点屿自身），读取失败静默返回 `false`。仅在长条启用 `mic` 模块且可见时轮询。

---

## 6. 配置项与迁移

### 6.1 新增配置键（共 7 个）

| 键 | 类型 | 默认值 | 校验规则 | 说明 |
| :--- | :--- | :--- | :--- | :--- |
| `IslandResidentStripStyle` | 字符串 | `"stacked"` | ∈ `stacked, inline` | 长条视觉风格 |
| `IslandResidentStripModules` | 字符串（逗号分隔） | 由迁移生成；全新安装 `"media,mic,battery,cpu,gpu,memory,network,clock"` | 1–13 项，每项 ∈ `media,mic,battery,cpu,gpu,memory,network,disk,ai_quota,clock,weather,devices,pin`，去空格、不重复 | 启用的模块与排列顺序 |
| `IslandResidentStripMaxWidth` | 数值（px） | `960` | `480–1600` | 长条最大宽度上限 |
| `IslandResidentStripMediaControls` | 布尔 | `false` | 布尔 | `stacked` 风格的媒体区是否显示 `⏮ ⏸ ⏭` 按钮（`inline` 始终显示） |
| `IslandResidentStripHideIdleMedia` | 布尔 | `true` | 布尔 | 无媒体播放时自动隐藏 `media` 模块 |
| `IslandResidentAvoidMaximized` | 布尔 | `false` | 布尔 | 同屏窗口最大化时自动降低透明度（被图钉钉住时跳过） |
| `IslandResidentIdleOpacity` | 数值（%） | `55` | `20–100` | 最大化避让时的透明度 |

### 6.2 旧配置迁移（`config.rs`）

加载配置时，若不存在 `IslandResidentStripModules`：
1. 若旧键 `IslandResidentShowTime` / `IslandResidentShowSystem` / `IslandResidentShowDevices` 有显式配置，则映射组装：`media`（默认带入） + `ShowSystem`→`cpu,memory` + `ShowDevices`→`devices` + `ShowTime`→`clock`；
2. 若全为默认值（全新安装），写入默认 `"media,mic,battery,cpu,gpu,memory,network,clock"`；
3. 旧键保留在默认值与布尔白名单中避免旧版回退报错，界面不再展示。

---

## 7. 控制中心设置页（`Go/settings-center/ui/pages_island.go`）

位于 `islandTabGestures` → “出现与退场”，仅当 `IslandKeepVisibleEnabled = true` 时展开显示：

```
出现与退场
┌──────────────────────────────────────────────────────────┐
│ 灵动岛常驻                                       [ ●  ]  │  （现有开关）
│ 空闲时在屏幕顶部常驻显示自定义模块长条。                  │
└──────────────────────────────────────────────────────────┘

常驻长条外观
┌──────────────────────────────────────────────────────────┐
│ 布局风格          [ 双行精致 | 单行极简 ]                 │
│ 最大宽度          ━━━━━━●━━━━━  960 px                   │
│ 显示媒体控制按钮  （双行风格下显示切歌与播放暂停） [   ]  │
│ 无播放时隐藏媒体区                                [ ● ]  │
│ 窗口最大化时降透明（被图钉钉住时保持高亮）        [   ]  │
│ 避让透明度        ━━━━━●━━━━━━  55%    （开启避让时显示） │
└──────────────────────────────────────────────────────────┘

显示模块与顺序（拖动或上移/下移排序，开关控制显隐）
┌──────────────────────────────────────────────────────────┐
│ ⠿  音乐与歌词  封面、实时歌词与音频波形          [ ● ]    │
│ ⠿  麦克风      使用状态与一键静音                [ ● ]    │
│ ⠿  本机电量    电量进度环（无电池自动隐藏）       [ ● ]    │
│ ⠿  CPU 监控    占用率与实时频率                  [ ● ]    │
│ ⠿  GPU 监控    占用率与已用显存                  [ ● ]    │
│ ⠿  内存监控    占用率与已用容量                  [ ● ]    │
│ ⠿  实时网速    上传与下载速率                    [ ● ]    │
│ ⠿  磁盘读写    实时读写速率                      [   ]    │
│ ⠿  AI 额度环   最多显示 3 个已启用来源           [   ]    │
│ ⠿  时间与日期  本地时钟与日期                    [ ● ]    │
│ ⠿  天气        当前天气与温度                    [   ]    │
│ ⠿  无线设备    已连接无线外设电量                [   ]    │
│ ⠿  置顶图钉    点击钉住长条不降透明              [   ]    │
└──────────────────────────────────────────────────────────┘
```

- 排序列表优先复用灵动岛页现有拖拽排序组件；若复用成本高，每行提供“上移 / 下移”小按钮。
- 至少保留 1 个开启模块（关闭最后一项时提示或自动保留 `clock`），最终合成逗号分隔字符串通过 `a.pushNative("IslandResidentStripModules", csv)` 写入。

---

## 8. 命中 ID 分配与数据结构

### 命中 ID（`1330–1339`，当前基线未占用）

| ID | 常量 | 动作 |
| :--- | :--- | :--- |
| 1330 | `RESIDENT_STRIP_MEDIA_OPEN` | 展开音乐卡 |
| 1331 | `RESIDENT_STRIP_MEDIA_PREV` | 上一首（复用现有音乐控制命令） |
| 1332 | `RESIDENT_STRIP_MEDIA_PLAY` | 播放 / 暂停 |
| 1333 | `RESIDENT_STRIP_MEDIA_NEXT` | 下一首 |
| 1334 | `RESIDENT_STRIP_MIC` | 切换默认麦克风静音 |
| 1335 | `RESIDENT_STRIP_AI_QUOTA` | 展开 AI 额度卡 |
| 1336 | `RESIDENT_STRIP_PIN` | 切换运行时 `pinned` 状态 |

### Rust 核心结构草案（`resident.rs`）

```rust
#[derive(Clone, Copy, Debug, Default, PartialEq, Eq)]
pub enum StripStyle { #[default] Stacked, Inline }

#[derive(Clone, Copy, Debug, PartialEq, Eq)]
pub enum StripModule {
    Media, Mic, Battery, Cpu, Gpu, Memory, Network, Disk, AiQuota, Clock, Weather, Devices, Pin,
}

/// 单个已排布模块的位置与类型，供渲染与命中测试共用同一份几何数据。
#[derive(Clone, Debug, PartialEq)]
pub struct StripSlot {
    pub module: StripModule,
    pub rect: Rect,
}

/// 纯函数：计算可见模块排布与总宽（渲染与命中测试严格共用此结果）。
pub fn layout_strip(
    modules: &[StripModule],
    style: StripStyle,
    media_controls: bool,
    ai_count: usize,
    max_width: f64,
) -> (f64, Vec<StripSlot>);
```

---

## 9. 代码改动清单

| 文件 | 改动内容 |
| :--- | :--- |
| `lyric-core/src/island_layout.rs` | 新增 `PILL_STRIP_HEIGHT_STACKED = 42.`、`PILL_STRIP_HEIGHT_INLINE = 34.`、`PILL_STRIP_MAX_WIDTH = 1600.`。 |
| `dotisle-domain/src/desktop_widgets.rs` | `Metrics` 增补 `cpu_freq_ghz`、`gpu_vram_used_gib`、`disk_read_kbps`、`disk_write_kbps`。 |
| `allegro/src/telemetry.rs` | 按需补充 CPU 频率、GPU 显存、磁盘读写 PDH 采样。 |
| `lyric-native/src/mic_control.rs`（新） | 默认采集设备静音读写。 |
| `lyric-native/src/capability_usage.rs`（新） | 麦克风使用状态注册表轮询（2s）。 |
| `lyric-native/src/resident.rs` | 实现 `StripStyle`、`StripModule`、`StripView`、`layout_strip()` 与全部格式化纯函数 + 单测。 |
| `lyric-native/src/a1_panels.rs` | 改写 `a1_resident_compact()` 绘制 `stacked` / `inline` 拼接长条及深浅色适配。 |
| `lyric-native/src/main.rs` | 组装长条数据（含媒体、AI 额度、天气、硬件、麦克风）、更新 `reserve_compact` 宽度预留、接入命中 ID `1330–1336` 与最大化降透明逻辑。 |
| `lyric-native/src/config.rs` | §6 的 7 个配置键默认值、校验、迁移与单测。 |
| `lyric-native/src/resident_preview.rs` | 新增离屏预览：`stacked`（浅色 & 深色）、`inline`（深色）、超宽溢出裁剪，输出 PNG 验收。 |
| `Go/settings-center/ui/pages_island.go` | §7 长条外观配置与 13 项模块开关排序 UI + 解析单测。 |

---

## 10. 测试命令与分阶段交付

### 10.1 测试命令

```powershell
# Rust
& ./tools/li-cargo.ps1 test -p lyric-native --locked
& ./tools/li-cargo.ps1 test -p lyric-core --locked
& ./tools/li-cargo.ps1 test --workspace --locked

# Go
Set-Location Go/settings-center
go test ./...
go vet ./...
```

### 10.2 分阶段推进（3 阶段）

| 阶段 | 内容 | 完成标准 |
| :--- | :--- | :--- |
| **阶段一：数据、配置与排版引擎** | `Metrics` 增补 + `telemetry.rs` 按需采样、`config.rs` 7 个键与迁移、`resident.rs` 的 `layout_strip()` 与格式化纯函数 | `resident.rs`（含弹性宽度、溢出截断、格式化）与 `config.rs` 单测全绿 |
| **阶段二：长条渲染与宿主宽度** | `a1_panels.rs` 实现 `stacked` 与 `inline` 双风格及深浅色配色、`main.rs` 宿主宽度预留与数据注入、`resident_preview.rs` 预览图 | 浅色 `stacked`、深色 `inline`、溢出裁剪离屏 PNG 渲染无重叠无裁切 |
| **阶段三：交互与控制中心设置页** | `mic_control.rs`、`capability_usage.rs`、命中测试 `1330–1336`（播控/静音/AI 额度/图钉）、最大化降透明、`pages_island.go` 设置 UI | 全量 `cargo test --workspace` 与 `go test ./...` 通过，人工点击各模块交互正常 |
