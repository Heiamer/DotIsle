# 点屿 · 常驻模式 2.0 设计与实施规格

> 适用基线：`main` @ V5.5.5（提交 `766f8d0` 之后）
> 文档用途：交给编码执行者直接实施。所有尺寸单位均为 DIP，坐标均相对**卡片 / 胶囊左上角**。
> 状态：待实施

---

## 0. 给执行者的硬性约束（先读）

1. **只改本文列出的范围**，不得顺手重构无关模块（尤其 `main.rs` 体量巨大，只做最小插入）。
2. **新增代码注释、提交说明一律使用简体中文**；不得在新增代码、注释、界面文案中出现任何手机或硬件厂商的品牌名。已有常量名（如 `COS17_*`）照旧引用，不改名。
3. **沿用现有视觉令牌与组件**：颜色只用 `a1_panels.rs` 顶部已定义的 `COS17_*` 常量；按钮只用现有 `a1_primary_pill` / `a1_neutral_pill`；动效沿用现有弹簧参数 `k=380 / c=28`、按压 `scale(0.89)`，并遵守“减少动态效果”设置。
4. **向后兼容**：旧配置键 `IslandResidentShowTime / IslandResidentShowSystem / IslandResidentShowDevices` 必须能被迁移（见 §11.2），升级后用户原有常驻内容不变。
5. **零空转**：常驻收起态不得引入任何持续动画；所有新增轮询只在“岛可见且处于常驻组件”时运行，岛隐藏 / 全屏隐藏 / 进入其他组件时立即停止。
6. **不使用未公开系统接口**（例如切换默认音频输出设备的私有接口），本期不做输出设备切换。
7. 每个阶段完成后必须通过 §15 的全部测试命令，再进入下一阶段。

---

## 1. 现状梳理（实施前必须读懂的代码）

| 文件 | 现状 |
| :--- | :--- |
| `Rust/crates/lyric-native/src/resident.rs` | 常驻轮播核心。`Page { Time, System, Device(usize) }`，`Choices { time, system, devices }`，轮播间隔写死 `DWELL = 6s`，`Rotation::update()` 每秒最多刷新一次视图；`View` 为渲染数据。 |
| `Rust/crates/lyric-native/src/a1_panels.rs` | `a1_resident_compact()`（收起胶囊绘制）与 `a1_resident_expanded()`（`404×168` 展开卡绘制）。 |
| `Rust/crates/lyric-native/src/layout.rs` | `a1_resident_buttons(w)`：展开卡底部 3 枚 34px 药丸；`a1_close(w)`：关闭钮 `(w-40, 12, 22, 22)`。 |
| `Rust/crates/lyric-native/src/main.rs` | 约 L849–L940：进入/离开常驻、组装 `Choices` 并调用 `resident.update()`；约 L3281：A1 外壳命中测试；约 L3808：`FOCUS / TODO / CENTER / COLLAPSE` 动作分发；约 L6319：`residentContent` 状态上报；约 L7555：常驻配置变更处理。 |
| `Rust/crates/lyric-native/src/config.rs` | 默认值（L8–10）、布尔键白名单（约 L732）、数值范围表（约 L365 / L549）、枚举校验写法（参考 `HiddenDisplay` 约 L630、`SystemStateHintPlacement` 约 L437 / L864）。 |
| `Rust/crates/lyric-core/src/island_layout.rs` | 尺寸常量：`PILL_WIDTH=250`、`PILL_SPLIT_WIDTH=288`、`PILL_HEIGHT=42`、`CARD_WIDTH=404`、`CARD_HEIGHT=168`、`CARD_RADIUS=30`。 |
| `Rust/crates/dotisle-domain/src/desktop_widgets.rs` | `Metrics`：已提供 `cpu_percent`、`memory_percent`、`gpu_percent`、`net_rx_kbps`、`net_tx_kbps`、`battery_percent`、`external_power`、`wireless_devices`。**本期数据大多已存在，无需新增采集。** |
| `Rust/crates/lyric-native/src/main.rs` 中 `shared_widget_data.value["island-weather"]` | 天气数据：`temperature`、`code`、`high`、`low`、`city`、`stale`；`weather_description(code)` 已存在。 |
| `Rust/crates/lyric-native/src/todos.rs` | 待办 `Store`，`Todo { title, date, time, completed, ... }`，`complete()` 可直接完成待办。 |
| `Rust/crates/lyric-native/src/screen_time.rs` | `snapshot()["todayMs"]` 今日用机，`duration(ms)` 已有中文格式化。 |
| `Rust/crates/dotisle-osd/src/engine.rs` | 已监听默认采集设备（麦克风）静音状态变化，用于系统状态提示。 |
| `Rust/crates/lyric-native/src/volume.rs` | 默认播放设备 `IAudioEndpointVolume` 用法范例，可照抄改为采集设备。 |
| `Rust/crates/lyric-native/src/resident_preview.rs` | 常驻渲染离屏预览，需扩展覆盖新形态。 |
| `Go/settings-center/ui/pages_island.go` | 约 L300–L314：“灵动岛常驻”开关与“常驻轮播内容”三项开关；辅助函数 `islandToggles / islandChoices / islandRange / islandHeading / islandBool`；写配置用 `a.pushNative(key, value)`。 |

---

## 2. 功能总览

| 编号 | 功能 | 优先级 | 一句话说明 |
| :--- | :--- | :--- | :--- |
| F1 | 常驻内容池扩充 | P0 | 由 3 项扩充到 9 项：时间、天气、系统占用、网速、本机电量、无线设备、待办、今日用机、倒数日。 |
| F2 | 自定义顺序与轮播间隔 | P0 | 用户决定显示哪些、按什么顺序；间隔支持“不轮播”或 3–120 秒自由调节。 |
| F3 | 滚轮切换、双击动作与页码点 | P0 | 悬停胶囊时滚轮切上一项 / 下一项；双击动作可自选；页码点可选“切页时 / 常显 / 关闭”。 |
| F4 | 双槽与自由拼接长条形态 | P0 | 收起态支持三选一：`Classic` 单槽轮播、`Dual` 双槽同显、**`Strip` 自由拼接长条**（横向自由拼装音乐歌词/播控、硬件环形指标、网速、磁盘、电量、麦克风、AI 额度环、时间天气与图钉，支持双行精致风与单行极简风）。 |
| F5 | 展开卡自由布局改版 | P0 | 顶栏天气可开关；指标卡 0–2 项自由组合；智能行可选自动/固定/隐藏；底部 0–4 枚快捷圆钮 + 1–3 枚药丸自适应排版。 |
| F6 | 快捷动作 | P0 | 麦克风静音、防息屏、隐私模式、勿扰、锁屏、控制中心，自由任选 0–4 项。 |
| F7 | 空闲低打扰行为 | P1 | 无操作 N 秒后可选“收缩微胶囊 / 仅降透明度 / 无”，微胶囊内容（时间/当前项/微点）与透明度均可自选。 |
| F8 | 最大化窗口避让 | P1 | 同屏前台窗口最大化时可选“收缩微胶囊 / 仅降透明度 / 临时隐藏 / 无”。 |
| F9 | 隐私模式 | P1 | 一键遮蔽验证码、通知正文、待办标题等敏感内容。 |
| F10 | 麦克风 / 摄像头使用指示点 | P1 | 任意程序正在使用麦克风或摄像头时，胶囊右侧亮起状态点。 |
| F11 | 倒数日 | P2 | 自定义标题与日期，显示“距离 xx 还有 n 天”。 |

> 分阶段交付见 §16。P0 全部完成且测试通过后才开始 P1。

---

## 3. 设计规范

### 3.1 尺寸

| 名称 | 尺寸 | 圆角 | 来源 |
| :--- | :--- | :--- | :--- |
| 单槽胶囊 Classic | `PILL_WIDTH × 当前胶囊高`（250×40/42） | 高度一半 | 现有 |
| 双槽胶囊 Dual | `PILL_SPLIT_WIDTH × 当前胶囊高`（288×40/42） | 高度一半 | 现有常量，新用途 |
| 拼接长条 Strip | 宽度动态自适应 `220..=min(工作区宽-64, MaxWidth)`；高：`stacked` 42 / `inline` 34 | 高度一半（21 / 17） | **新增**，`island_layout.rs` 新增 `PILL_STRIP_HEIGHT_STACKED=42.`、`PILL_STRIP_HEIGHT_INLINE=34.`、`PILL_STRIP_MAX_WIDTH=1120.` |
| 微胶囊 Micro | 文本模式 `132 × 28`（圆角 14）；纯微点模式 `56 × 20`（圆角 10） | 高度一半 | **新增**，在 `island_layout.rs` 增加 `PILL_MICRO_WIDTH=132.`、`PILL_MICRO_HEIGHT=28.`、`PILL_MICRO_DOT_WIDTH=56.`、`PILL_MICRO_DOT_HEIGHT=20.` |
| 展开卡 | `404 × 168`（Tier L） | 30 | 现有，**尺寸不变** |

### 3.2 颜色语义（只用现有常量）

| 语义 | 常量 |
| :--- | :--- |
| 主文本 / 数值 | `COS17_INK` |
| 正文 / 图标 | `COS17_BODY` |
| 次要说明 | `COS17_MUTED` |
| 时间戳 / 右侧读数 | `COS17_TIME` |
| 占位提示 | `COS17_EYEBROW` |
| 主操作 / 开启态 | `COS17_BLUE`（悬停 `COS17_BLUE_HOVER`，按下 `COS17_BLUE_PRESS`） |
| 中性按钮底 | `COS17_NEUTRAL`（悬停 / 按下对应 `_HOVER` / `_PRESS`） |
| 指标卡底 | `COS17_SUBTLE` |
| 进度底轨 | `COS17_TRACK` |
| 分隔线 | `COS17_DIVIDER` |
| 正常 / 充电 / 摄像头使用中 | `COS17_GREEN` |
| 警示 / 低电量 / 麦克风使用中 / 麦克风已静音 | `COS17_ORANGE` |

### 3.3 字号

| 用途 | 字号 / 字重 |
| :--- | :--- |
| 展开卡时钟 | 26 / 600（现有） |
| 胶囊主文本 | 13 / 500；时间页 14 / 600（现有） |
| 胶囊右侧读数 | 13 / 600，等宽数字 |
| 展开卡日期天气行 | 12.5 / 400 |
| 指标卡标签 / 数值 | 11.5 / 500，13 / 600 |
| 智能行正文 / 读数 | 12.5 / 500，12.5 / 600 |
| 药丸文字 | 12.5 / 600 |
| 微胶囊时间 | 13 / 600 |

### 3.4 动效

| 场景 | 规格 | 减少动态效果时 |
| :--- | :--- | :--- |
| 轮播换页 | 旧内容上移 6 + 淡出，新内容自下 6 上移 + 淡入，总 220ms，标准缓动 | 直接替换 |
| 形态切换（Classic ↔ Dual ↔ Micro） | 宽高走现有弹簧 `k=380 / c=28`；内容先淡出 100ms，尺寸到位后淡入 120ms | 直接替换 |
| 微胶囊透明度 | 线性 240ms | 直接替换 |
| 快捷圆钮开 / 关 | 底色交叉淡入 160ms，按压 `scale(0.89)` | 只改颜色 |
| 页码点 | 出现 120ms 淡入，停留 1.2s，240ms 淡出 | 停留后直接隐藏 |

---

## 4. 收起态：四种形态（三选一常驻 + 微胶囊覆盖）

主形态由配置 `IslandResidentForm`（`Classic` / `Dual` / `Strip`）决定；Micro 不是用户直接选择的形态，而是由“空闲收缩”或“最大化避让”临时触发的**覆盖态**（见 §9）。

> 适用范围：仅 `Anchor::Island`（屏幕顶部岛）。任务栏模式（`TaskbarModeEnabled`）与 `IslandSizeMode = Mini` 时**保持现有行为不变**，忽略 Dual、Strip 与 Micro。

### 4.1 单槽 Classic（默认）

```
┌──────────────────────────────────────────────┐  250 × 40
│ [ic]  文本主体（左对齐，超长省略）     读数  •• │
└──────────────────────────────────────────────┘
  14  36                               右14  状态区
```

- 图标：`Rect(c.x+14, cy-7, 14, 14)`，颜色 `COS17_BODY`。
- 主文本：`Rect(c.x+36, c.y, 可用宽, c.h)`，13/500 `COS17_INK`，使用现有 `elided_line()` 省略。
- 右侧读数（有则显示）：右对齐至 `c.x + c.w - 14 - 状态区宽`，13/600 `COS17_INK`。
- **时间页**保持现有样式：7×7 蓝色圆点 + 14/600 时间，整体水平居中。
- **状态区**（F9 / F10 / F6，见 §4.4）：有状态时从右侧预留，文本可用宽相应缩短。

### 4.2 双槽 Dual

```
┌────────────────────────────────────────────────────────┐  288 × 40
│ [ic] 左槽短文本            │            [ic] 右槽短文本 │
└────────────────────────────────────────────────────────┘
  14                     分隔线 1×16                   右14
```

- 槽宽：`slot_w = (c.w - 28 - 17) / 2`。
- 左槽：`Rect(c.x+14, c.y, slot_w, c.h)`，内容左对齐。
- 分隔线：`Rect(c.x + c.w/2 - 0.5, cy - 8, 1, 16)`，`COS17_DIVIDER`。
- 右槽：`Rect(c.x + c.w/2 + 8.5, c.y, slot_w, c.h)`，内容**右对齐**。
- 每槽：图标 12×12 + 4 间距 + 短文本 12.5/600；一律使用 §5 的**短格式**，超长省略。
- 规则：**左槽固定**显示 `IslandResidentDualLeft` 指定的内容；**右槽**由 `IslandResidentDualRight` 决定：
  - 为 `"rotate"`（默认）时，按 `IslandResidentPages` 顺序轮播并自动排除左槽那一项；若排除后无可用内容，右槽显示时间（若左槽已是时间则右槽留空，仅显示左槽且分隔线隐藏）。
  - 为具体页面标识时，右槽固定显示该项（若与左槽相同或数据不可用，则自动回退为 `"rotate"`）。
- 状态区在 Dual 中占用右槽最右侧。

### 4.3 自由拼接长条 Strip（重点形态）

将用户关心的多个模块一次性横向排布在同一条大圆角胶囊中，**无需等待轮播**，宽度随已选模块动态伸缩。支持两种风格（`IslandResidentStripStyle`），并自动适配现有深色烟熏水晶 / 浅色毛玻璃外观：

#### 风格 A：`stacked`（双行精致风，高 42，圆角 21）

```
┌──────────────────────────────────────────────────────────────────────────────────────────────────┐
│ [封面] 实时歌词文本        |||||  🎙  (96)  (C)23%   (G)73%   (M)58%   ↑ 3.8 KB/s  R   0 B/s  ◎◎◎ │
│                                              4.1GHz   3.4G     35.9G   ↓ 1.7 KB/s  W 236 KB/s    │
└──────────────────────────────────────────────────────────────────────────────────────────────────┘
  14     弹性宽 120..240     波形   麦  电量环 字母环+双行硬件指标        双行网速    双行磁盘   AI额度环 14
```

#### 风格 B：`inline`（单行极简风，高 34，圆角 17）

```
┌──────────────────────────────────────────────────────────────────────────────────────────────────┐
│ CPU ○ 10%  RAM ○ 38%  GPU ○ 33%   10:15  12月11日  [🔋] 100%  [封面] 歌名/歌词  ⏮ ⏸ ⏭  ||||  📌 │
└──────────────────────────────────────────────────────────────────────────────────────────────────┘
  12  单行标签+进度环+百分比         时间    日期     横置电池   弹性媒体区 + 三键直控 + 音浪   图钉 12
```

#### 可自由勾选与排序的模块清单（`IslandResidentStripModules`）

| 标识 | 名称 | `stacked`（高 42）画法与参考宽 | `inline`（高 34）画法与参考宽 | 交互与隐藏规则 |
| :--- | :--- | :--- | :--- | :--- |
| `media` | 音乐与歌词 | `26×26` 圆角封面(r=6) + 弹性歌词/歌名（13/500）+ 可选三键直控 + `18×14` 音频波形；宽 **120..240**（弹性） | `20×20` 圆角封面(r=5) + 弹性歌名/歌词（12.5/500）+ `⏮ ⏸ ⏭`（各 `18×18`）+ 音浪；宽 **140..260**（弹性） | 点封面/歌名展开音乐卡；点三键直接切歌/播放暂停。无播放且 `IslandResidentStripHideIdleMedia = true` 时自动折叠占宽 0。 |
| `mic` | 麦克风状态 | `16×16` 图标（使用中或已静音亮 `COS17_ORANGE`，否则低对比）；宽 **20** | 同左；宽 **18** | 点击直接切换默认采集设备静音（复用 `mic_control.rs`）。 |
| `battery` | 本机电量 | `22×22` 绿色进度环（≤20% 橙色，充电带微光），环心 `10/600` 居中数字（如 `96`）；宽 **26** | `20×11` 横置绿色电池图标 + `100%`（12/600）；宽 **56** | 无电池台式机自动隐藏占宽 0。 |
| `cpu` | CPU 监控 | `20×20` 青色进度环（环心字母 `C`）+ 4px + 右侧双行：上 `23%`（12.5/600），下 `4.1GHz`（10/400 次色）；宽 **66** | `CPU`（11/500 次色）+ `14×14` 进度环 + `10%`（12.5/600）；宽 **74** | 频率为空时第二行退化为 `CPU` 标签。 |
| `gpu` | GPU 监控 | `20×20` 蓝紫进度环（环心字母 `G`）+ 4px + 上 `73%` / 下 `3.4G`（已用显存）；宽 **66** | `GPU` + `14×14` 进度环 + `33%`；宽 **74** | 显存为空时第二行退化为 `GPU`；两者皆空自动隐藏。 |
| `memory` | 内存监控 | `20×20` 蓝色进度环（环心字母 `M`）+ 4px + 上 `58%` / 下 `35.9G`（`memory_used_gib`）；宽 **68** | `RAM` + `14×14` 进度环 + `38%`；宽 **76** | `memory_used_gib` 为空时第二行退化为 `内存`。 |
| `network` | 实时网速 | 双行等宽右对齐：上 `↑ 3.8 KB/s`，下 `↓ 1.7 KB/s`（均 10.5/500）；宽 **82** | 同双行紧凑或 `↓4.2M ↑120K`（11.5/500）；宽 **86** | 无数据时自动隐藏。 |
| `disk` | 磁盘读写 | 双行等宽右对齐：上 `R   0 B/s`，下 `W 236 KB/s`（均 10.5/500）；宽 **84** | `R 0B  W 236K`（11.5/500）；宽 **88** | **仅当用户启用 `disk` 模块时**才激活 PDH 磁盘采样。 |
| `ai_quota` | AI 额度环 | 每个已启用且可读的 AI 来源画一个 `24×24` 多彩圆环 + 中心来源徽标（最多 3 个，间距 6）；宽 **`24*n + 6*(n-1)`** | 每个 `20×20` 圆环（最多 3 个，间距 5）；宽 **`20*n + 5*(n-1)`** | 悬停显示来源名、剩余百分比与重置时间；点击展开 AI 额度卡。无已配置来源时占宽 0。 |
| `clock` | 时间与日期 | 上 `21:05`（13/600）+ 下 `12/11 周四`（10/400 次色）；宽 **56** | `21:05`（13/600）+ 6px + `12月11日`（11.5/400 次色）；宽 **98** | 点击展开常驻卡。 |
| `weather` | 天气 | 天气图标 `16×16` + `22°`（12.5/600）；宽 **48** | 同左；宽 **46** | 未设城市或数据过期时占宽 0。 |
| `devices` | 无线设备 | 耳机图标 `14×14` + 第一台已连接设备电量（如 `92%`）；宽 **48** | 同左；宽 **46** | 无已连接设备时占宽 0。 |
| `pin` | 置顶防缩图钉 | `22×22` 圆形热区 + `13×13` 图钉图标（钉住时高亮 `COS17_BLUE`）；宽 **24** | 同左；宽 **22** | 点击切换“钉住”运行时状态：钉住期间屏蔽空闲收缩与最大化避让。 |

#### 宽度计算、溢出与宿主预留规则

1. 模块顺序严格按 `IslandResidentStripModules` 从左到右排列；相邻可见模块间距固定 `gap = 10`（`inline` 为 `8`），左右内边距 `pad = 14`（`inline` 为 `12`）。
2. 最大允许宽度 `max_w = (monitor_work_w - 64.).min(IslandResidentStripMaxWidth)`（默认上限 `1120.`）。
3. 先计算所有固定宽模块总宽 `fixed_w`；若包含弹性模块 `media`，将其宽度设为 `(max_w - fixed_w).clamp(media_min_w, media_max_w)`。
4. 若全部可见模块总宽仍超过 `max_w`，从列表末尾依次隐藏超出上限的模块，确保不重叠、不裁切文字。
5. **宿主窗口宽度预留**：`main.rs` 中 `self.layout.reserve_compact(...)` 必须将 `Strip` 当前计算宽度（及平滑过渡目标宽）纳入最大值计算，避免视觉窗口或 swapchain 裁切超宽胶囊。
6. **主题配色自适应**：深色外观沿用 `COS17_*` 浅字深底；当控制中心/系统处于浅色毛玻璃外观时，`Strip` 自动切换为深灰主字（`#18181B`）、次字（`#52525B`）与浅透底轨（`rgba(0,0,0,0.10)`），保证浅色壁纸/毛玻璃下高对比可读。
7. **进度环色板**（`stacked` / `inline` 共用）：CPU 青色 `#22B8CF`、GPU 蓝紫 `#6366F1`、内存 蓝色 `#2563EB`、电量正常 `#30D158` / 低电 `#FF9F0A`、AI 额度按来源序号循环青/紫/蓝渐变弧。

### 4.4 微胶囊 Micro（覆盖态）

```
        ┌──────────────────┐  132 × 28（文本）或 56 × 20（纯微点）
        │   21:05   •      │  整体透明度 = IslandResidentIdleOpacity
        └──────────────────┘
```

- 与原胶囊**顶边对齐、水平居中**收缩，不改变岛的锚点。
- 显示内容由 `IslandResidentMicroContent` 自由选择：
  - `time`（默认）：13/600 时间居中；若有状态（§4.4），在时间右侧 8 处排列状态点。
  - `current`：显示当前轮播项的短格式（同 Dual 短格式，超长省略）；若有状态则居右侧。
  - `dot`：尺寸收窄为 `56 × 20`（圆角 10），居中显示 6×6 蓝色微点（若存在麦克风/摄像头使用状态点，则并排显示状态点）。
- **悬停唤醒热区**：使用原 Classic/Dual 胶囊的完整矩形（而不是微胶囊的小矩形），便于鼠标轻松唤醒。
- 微胶囊内不响应滚轮切换、不响应点击展开；鼠标进入热区先恢复为原形态（弹簧过渡），恢复后才按原交互处理。

### 4.5 状态区（叠加在 Classic / Dual / Micro 上，不占轮播页）

| 状态 | 表现 | 颜色 | 开关控制 |
| :--- | :--- | :--- | :--- |
| 麦克风正在被使用（F10） | 6×6 圆点 | `COS17_ORANGE` | `IslandResidentCapabilityDots` |
| 摄像头正在被使用（F10） | 6×6 圆点 | `COS17_GREEN` | `IslandResidentCapabilityDots` |
| 麦克风已静音（F6） | 10×10 麦克风斜线图标 | `COS17_ORANGE` | `IslandResidentStatusIcons` |
| 隐私模式开启（F9） | 10×10 闭眼图标 | `COS17_MUTED` | `IslandResidentStatusIcons` |
| 防息屏开启（F6） | 10×10 杯子图标 | `COS17_MUTED` | `IslandResidentStatusIcons` |

- 排列：从右往左，间距 4，垂直居中；最多显示 3 个，优先级按上表从上到下。
- 状态区宽度 = `Σ元素宽 + (n-1)×4 + 8`（左侧额外留 8 与文本隔开）；无状态时宽度为 0。

### 4.6 页码点（F3，仅 Classic / Dual）

- 显示策略由 `IslandResidentPageDots` 自由选择：
  - `wheel`（默认）：仅在**滚轮切换后**显示 1.2s，自动轮播时不显示。
  - `always`：有效页数 ≥ 2 且 ≤ 9 时常显。
  - `off`：永不显示。
- 位置：胶囊底部居中，`y = c.y + c.h - 6`；点 4×4，间距 4。
- 当前页 `COS17_INK` 90% 不透明，其余 30%；页数 > 9 时不显示。

---

## 5. 常驻内容池（F1）

页面标识（配置中使用的字符串）与显示规则：

| 标识 | 名称 | 数据源 | 长格式（Classic） | 短格式（Dual） | 跳过条件 | 图标 |
| :--- | :--- | :--- | :--- | :--- | :--- | :--- |
| `time` | 时间 | `GetLocalTime()` | 蓝点 + `21:05` | `21:05` | 永不跳过；**所有页都不可用时兜底显示** | 蓝点 |
| `weather` | 天气 | `island-weather` | `多云 22°` + 右侧 `18°–24°` | `多云 22°` | 无城市、`stale == true`、无 `temperature` | 按天气码映射：晴 / 多云 / 阴 / 雨 / 雪 / 雾 6 种 |
| `system` | 系统占用 | `Metrics.cpu_percent / memory_percent` | `CPU 32%  ·  内存 44%`（沿用现有） | `CPU 32%` | 两者均为 `None` | 芯片 |
| `network` | 网速 | `Metrics.net_rx_kbps / net_tx_kbps` | `↓ 4.2 MB/s` + 右侧 `↑ 120 KB/s` | `↓4.2M ↑120K` | 两者均为 `None` | 上下箭头 |
| `battery` | 本机电量 | `Metrics.battery_percent / external_power` | `电量 78%` + 右侧 `充电中`（接电源时） | `78%`（充电时后缀闪电图标） | `battery_percent` 为 `None`（台式机） | 电池（内部按电量填充；≤20% 且未接电源用 `COS17_ORANGE`） |
| `devices` | 无线设备 | `Metrics.wireless_devices`（`connected`） | 设备名 + 右侧电量（沿用现有，逐台轮播） | `设备名 64%` | 无已连接设备 | 耳机（沿用现有） |
| `todo` | 待办 | `todos::Store` | `待办 3 项` + 右侧 `下一项 14:00` | `待办 3` | 今日无未完成待办 | 圆圈勾 |
| `screen` | 今日用机 | `screen_time.snapshot()["todayMs"]` | `今日用机 3 小时 12 分` | `用机 3h12m` | `todayMs == 0` | 沙漏 |
| `countdown` | 倒数日（P2） | 配置 `IslandResidentCountdownTitle / Date` | `距离 期末考试 还有 12 天`；当天显示 `今天是 期末考试` | `期末考试 12天` | 标题为空、日期非法或已过去 | 日历 |

格式化规则（写成纯函数并单测）：

- **网速** `fmt_rate(kbps)`：`< 1` → `0 KB/s`；`< 1024` → `{:.0} KB/s`；否则 `{:.1} MB/s`。短格式去掉 `/s` 与空格，单位简写为 `K / M`。
- **百分比**：沿用现有 `percent()`，非有限值显示 `—`。
- **今日用机**长格式复用 `screen_time::duration()`；短格式 `{h}h{m}m`，不足 1 小时 `{m}m`。
- **待办“下一项”**：今日未完成且带时间的待办中最早的一条；若均无时间，右侧留空（条数已在主文本中显示，不重复）。
- **倒数日天数**：按本地日期差计算，不按 24 小时取整。

---

## 6. 轮播与手势（F2 / F3）

### 6.1 轮播规则

1. 有效页序列 = `IslandResidentPages` 中**按顺序**列出、且当前未触发跳过条件的页；`devices` 展开为每台已连接设备各一页（沿用现有 `Device(index)`）。
2. 间隔 = `IslandResidentDwell` 秒；为 `0` 时**不轮播**，固定显示序列第一项（滚轮仍可手动切换，切换后停留在所选页，不会自动回到第一项）。
3. 以下情况暂停轮播（沿用现有 `paused` 判定，并补充）：展开中、鼠标在胶囊内、有横幅 / OSD / 提醒正在显示或排队、处于微胶囊覆盖态。
4. 当前页变为不可用时，立即跳到下一可用页并重置计时。
5. 配置变更时回到序列第一项并重置计时（沿用现有 `choices_changed` 逻辑）。

### 6.2 滚轮切换与双击手势

- **滚轮切换**：
  - 条件：`IslandResidentWheelSwitch = true`、常驻组件处于收起态、非微胶囊、光标在胶囊矩形内。
  - 向下滚 = 下一项，向上滚 = 上一项，首尾循环。
  - 节流：两次切换至少间隔 180ms；累计滚轮 delta 达到一个刻度（120）才切换一次，触控板高精度滚动需累计。
  - 切换后：重置轮播计时、若 `IslandResidentPageDots == "wheel"` 则显示页码点 1.2s。
  - Dual 形态下滚轮仅在 `IslandResidentDualRight == "rotate"` 时切换右槽。
  - **冲突处理**：常驻组件不存在音乐音量滚轮逻辑，但须确认滚轮事件在常驻组件下不会落入其他组件处理分支；与“左右滑动切换组件”（`SwipeActivities`，拖动手势）互不影响。
- **双击胶囊动作**（由 `IslandResidentDoubleClick` 自由选择）：
  - `none`（默认）：不拦截双击，按原有单击逻辑处理。
  - `toggle_expand`：展开或收起常驻卡。
  - `hide`：触发与右键隐藏相同的临时隐藏。
  - `privacy`：切换 `IslandPrivacyMode`。
  - `mic`：切换默认采集设备静音。

---

## 7. 展开卡改版（F5）

尺寸保持 `404 × 168`、圆角 30、材质不变。整卡分为 4 个横带：

```
 0 ┌──────────────────────────────────────────────────────────────┐
   │ 21:05   12月11日 周四 · 多云 22°                         (×) │  顶栏  y 10–42
46 │ ┌──────────────────────────┐  ┌──────────────────────────┐   │
   │ │ CPU                  32% │  │ 内存                 44% │   │  指标带 y 46–86
   │ │ ▬▬▬▬▬▬▬───────────────── │  │ ▬▬▬▬▬▬▬▬▬▬────────────── │   │
86 │ └──────────────────────────┘  └──────────────────────────┘   │
94 │ (○) 14:00 需求评审                                  今天 14:00 │  智能行 y 94–116
124│ (🎙)(☕)(👁)(⚙)          ┌ 开始专注 ┐  ┌ 记待办  ┐            │  操作带 y 124–154
154│                         └─────────┘  └─────────┘            │
168└──────────────────────────────────────────────────────────────┘
```

### 7.1 顶栏（y 10–42）

| 元素 | 矩形 | 样式 |
| :--- | :--- | :--- |
| 时钟 | `Rect(18, 10, clock_w+8, 32)`（沿用现有） | 26/600 `COS17_INK` |
| 日期 + 天气 | `Rect(28+clock_w, 19, w-40-12-(28+clock_w), 18)` | 12.5/400 `COS17_MUTED`；当 `IslandResidentExpandedWeather = true` 且天气可用时显示 `12月11日 周四 · 多云 22°`，否则只显示日期；超长省略 |
| 关闭钮 | `a1_close(w)` = `Rect(w-40, 12, 22, 22)`（沿用） | 沿用 |

### 7.2 指标带（y 46–86）

- 由 `IslandResidentTiles`（**0～2 项**）决定：
  - **2 项（默认）**：`mw = (w - 36 - 10) / 2`（w=404 时为 179）；第 i 张 `Rect(18 + i×(mw+10), 46, mw, 40)`。
  - **1 项**：单卡占满 `Rect(18, 46, w - 36, 40)`。
  - **0 项（留空）**：隐藏指标带，智能行保持自然居中于 y 56–116 区域，不留突兀空洞。
- 圆角 12，底色 `COS17_SUBTLE`。
- 卡内：标签 `Rect(x+12, y+5, 60, 16)` 11.5/500 `COS17_MUTED`；数值 `Rect(x+mw-12-90, y+5, 90, 16)` 13/600 `COS17_INK` 右对齐；底轨 `Rect(x+12, y+27, mw-24, 3.5)` 圆角 1.75 `COS17_TRACK`，填充 `COS17_INK`。
- 可选指标项：

| 标识 | 标签 | 数值 | 底轨 |
| :--- | :--- | :--- | :--- |
| `cpu` | CPU | `32%` | 按百分比 |
| `memory` | 内存 | `44%` | 按百分比 |
| `gpu` | GPU | `18%` | 按百分比 |
| `network` | 网速 | `↓ 4.2 MB/s` | **不画底轨**，改为第二行 `Rect(x+12, y+22, mw-24, 14)` 11.5/500 `COS17_MUTED` 显示 `↑ 120 KB/s` |
| `battery` | 电量 | `78%`（充电时后缀 `· 充电中`） | 按百分比；≤20% 且未接电源时填充 `COS17_ORANGE` |

- 数据为 `None` 时数值显示 `—`、底轨不填充；`battery` 在台式机上显示 `—` 并在标签后附 `（无电池）`。

### 7.3 智能行（y 94–116）

显示策略由 `IslandResidentSmartRow` 自由选择：

- `auto`（默认）：按下方 5 级优先级自动选取第一个满足条件的内容（每秒随视图刷新重新评估）；
- `devices` / `todo` / `screen` / `countdown`：固定显示对应项（数据不可用时回退为兜底文案，不闪烁跳变）；
- `off`：隐藏智能行。

自动模式（`auto`）5 级优先级：

| 优先级 | 条件 | 图标 | 正文 | 右侧读数 | 交互 |
| :--- | :--- | :--- | :--- | :--- | :--- |
| 1 | 本机电量 ≤ 20% 且未接电源 | 电池（橙） | `电量偏低，请接通电源` | `18%`（`COS17_ORANGE`） | 无 |
| 2 | 有已连接无线设备 | 耳机 | 设备名；多台时 `设备名 等 N 台设备`（沿用现有） | 电量 | 无 |
| 3 | 今日有未完成待办 | 16×16 空心圆（可勾选） | 下一条待办标题（隐私模式下改为 `{n} 项待办`） | `今天 14:00` 或 `{n} 项` | 点圆圈 = 完成该待办；点正文 = 打开控制中心待办页 |
| 4 | 今日用机 > 0 | 沙漏 | `今日用机 3 小时 12 分` | — | 无 |
| 5 | 兜底 | — | `今天没有安排，享受当下` | — | 无，`COS17_EYEBROW` |

布局：

| 元素 | 矩形 |
| :--- | :--- |
| 图标 | `Rect(20, 98, 14, 14)`；待办圆圈为圆心 `(27, 105)`、半径 7、描边 1.6 `COS17_BLUE` |
| 正文 | `Rect(42, 94, w-42-18-80, 22)`，12.5/500 `COS17_INK`，省略 |
| 右侧读数 | `Rect(w-18-80, 94, 80, 22)`，12.5/600 `COS17_TIME`，右对齐 |
| 待办完成热区 | `Rect(14, 92, 28, 26)` → 命中 ID `RESIDENT_SMART_CHECK` |
| 正文热区 | `Rect(42, 92, w-60, 26)` → 命中 ID `RESIDENT_SMART_OPEN`（仅优先级 3 生效） |

完成待办后：圆圈填充 `COS17_BLUE` 并显示白色对勾 400ms，随后智能行重新评估。调用 `todos::Store::complete(id, true, now)`；失败时把错误写入现有 `self.error` 通道。

### 7.4 操作带（y 124–154）

**左侧：0～4 枚快捷圆钮**

- 数量 `k = IslandResidentQuickActions.len()`（`0..=4`）。
- 当 `k > 0`：第 i 枚 `Rect(18 + i×(30+8), 124, 30, 30)`，圆角 15；右边界 `quick_right = 18 + k×30 + (k-1)×8`（`k=4` 时为 162）。
- 图标 14×14 居中，描边 1.6。
- 关闭态：底色 `COS17_NEUTRAL`，图标 `COS17_BODY`；开启态：底色 `COS17_BLUE`，图标白色；**麦克风已静音**特例：底色 `COS17_ORANGE`，图标白色。
- 悬停显示现有样式的气泡提示（文案见 §8）。
- 不可用（如无麦克风设备）：整体 40% 不透明、不响应点击，提示 `未检测到麦克风`。

**右侧：1～3 枚药丸（自适应宽度）**

- 药丸起点 `px = if k > 0 { quick_right + 14. } else { 18. }`。
- 实际展示数量 `m`：`k > 0` 时最多取前 2 项，`k == 0` 时最多取前 3 项（至少 1 项）。
- 单枚宽 `pw = (w - 18. - px - 8. * (m - 1) as f64) / m as f64`（默认 `k=4, m=2, w=404` 时 `px=176, pw=101`）。
- 第 0 枚用 `a1_primary_pill`，其余用 `a1_neutral_pill`。圆角 15，文字 12.5/600。
- 内容由 `IslandResidentPills`（1～3 项）决定，可选：

| 标识 | 文案 | 动作 |
| :--- | :--- | :--- |
| `focus` | 开始专注 | 沿用现有 `resident::FOCUS` 逻辑（创建 25/5×4 番茄钟） |
| `todo` | 记待办 | 沿用现有 `resident::TODO` 逻辑 |
| `timer` | 倒计时 | 切换到计时组件并打开倒计时页（复用现有 `show_timer_mode(false)` 一类入口，执行者需确认实际函数） |
| `stopwatch` | 秒表 | 切换到计时组件并打开秒表页（复用 `show_timer_mode(true)`） |
| `center` | 控制中心 | 沿用现有 `resident::CENTER` 逻辑 |

> 布局单测须断言：在 `k ∈ 0..=4`、`m ∈ 1..=3` 的合法组合下，圆钮与药丸两两不相交、全部位于 `x ∈ [18, w-18]`、`y + h ≤ 168 - 14`，并对 `w ∈ {404, 440}` 均成立。

---

## 8. 快捷动作（F6）

| 标识 | 图标 | 提示文案（关 / 开） | 行为 | 实现要点 |
| :--- | :--- | :--- | :--- | :--- |
| `mic` | 麦克风 / 麦克风斜线 | `静音麦克风` / `取消静音` | 切换**默认采集设备**静音 | 新建 `mic_control.rs`：参照 `volume.rs`，`GetDefaultAudioEndpoint(eCapture, eCommunications)`，失败回退 `eConsole`；`IAudioEndpointVolume::GetMute / SetMute`。由圆钮触发的切换在 800ms 内**抑制**下一条麦克风系统状态提示，避免提示条覆盖展开卡。 |
| `awake` | 杯子 | `防止息屏` / `防息屏：剩余 29 分钟`、`防息屏：持续开启` | 每次点击循环：关 → 30 分钟 → 2 小时 → 持续 → 关 | 新建 `keep_awake.rs`：`SetThreadExecutionState(ES_CONTINUOUS \| ES_SYSTEM_REQUIRED \| ES_DISPLAY_REQUIRED)`；到期或关闭时 `SetThreadExecutionState(ES_CONTINUOUS)`；**仅运行时状态，不写配置**，程序退出时必须清除。定时档位在圆钮外圈画 1.5px 剩余进度弧（`COS17_INK`）。 |
| `privacy` | 睁眼 / 闭眼 | `开启隐私模式` / `关闭隐私模式` | 切换 `IslandPrivacyMode` | 见 §10。持久化。 |
| `dnd` | 铃铛 / 铃铛斜线 | `暂停提醒` / `恢复提醒` | 切换现有配置 `PauseNotifications` | 复用现有写配置路径，保证控制中心开关同步。 |
| `lock` | 锁 | `锁定电脑` | 立即锁屏 | `LockWorkStation()`，无开关状态。 |
| `center` | 齿轮 | `打开控制中心` | 同 `resident::CENTER` | 无开关状态。 |

默认 `IslandResidentQuickActions = "mic,awake,privacy,center"`。

---

## 9. 存在感控制（F7 / F8）

### 9.1 状态机

```mermaid
stateDiagram-v2
    [*] --> Full
    Full --> LowProfile: 空闲满 IdleDelay 秒（IdleAction != off）
    Full --> LowProfile: 同屏前台窗口最大化（MaximizedAction != off）
    LowProfile --> Full: 光标进入原胶囊热区
    LowProfile --> Full: 出现横幅/提醒/OSD/活动切换
    LowProfile --> Full: 最大化解除且空闲条件不满足
    Full --> Expanded: 点击或悬停展开（沿用现有）
    Expanded --> Full: 收起
```

- `Full` = Classic 或 Dual（由配置决定）。
- `LowProfile` 表现由触发源的配置决定（两者同时满足时取更强的隐蔽级别：`hide > micro > dim`）：
  - `dim`：保持原尺寸不变，仅将胶囊透明度平滑降至 `IslandResidentIdleOpacity`。
  - `micro`：收缩为微胶囊（§4.3）并将透明度降至 `IslandResidentIdleOpacity`。
  - `hide`（仅最大化避让可选）：临时隐藏胶囊，光标触碰屏幕顶边中央或退出最大化时恢复。
- “空闲”定义：光标不在胶囊热区内，且无展开、无横幅 / 提醒 / OSD、无排队通知，持续 `IslandResidentIdleDelay` 秒。光标离开热区时开始计时。
- 任何提醒类内容到来时必须先恢复 `Full` 再走原有弹出流程，**不得在低打扰状态下直接弹出**。
- Micro / Hide 状态下暂停轮播、不刷新非时间数据（降低重绘）。

### 9.2 最大化避让（F8）

新建 `presence.rs`，提供纯函数与轮询器：

- 轮询频率 500ms，**仅**在常驻组件可见、未展开、`IslandResidentMaximizedAction != "off"` 时运行。
- 判定 `true` 的条件同时满足：
  1. `GetForegroundWindow()` 非空且不是点屿自身窗口；
  2. 窗口类名不在排除表：`Progman`、`WorkerW`、`Shell_TrayWnd`、`Shell_SecondaryTrayWnd`；
  3. `IsZoomed(hwnd) == true`；
  4. `MonitorFromWindow(hwnd, MONITOR_DEFAULTTONEAREST)` 与岛所在显示器相同。
- 去抖：进入需连续满足 400ms；退出需连续不满足 200ms。
- 现有“全屏时自动隐藏”优先级更高：全屏时直接隐藏，不进入 Micro。
- 可复用 `foreground.rs` 的前台读取思路，但不要改动其现有 500ms 稳定逻辑与用途。

### 9.3 麦克风 / 摄像头使用指示（F10）

新建 `capability_usage.rs`：

- 读取注册表 `HKCU\Software\Microsoft\Windows\CurrentVersion\CapabilityAccessManager\ConsentStore\{microphone|webcam}` 下的应用子键，以及其 `NonPackaged` 子键下的各子键。
- 任一子键满足 `LastUsedTimeStart != 0 && LastUsedTimeStop == 0` 即视为“正在使用”；排除点屿自身可执行文件对应的子键。
- 轮询 2s，仅在岛可见时运行；读取失败静默视为“未使用”，不报错不弹窗。
- 结果写入常驻视图状态区（§4.4）；该功能受 `IslandResidentCapabilityDots`（默认 `true`）控制。

---

## 10. 隐私模式（F9）

开关：`IslandPrivacyMode`（持久化，默认 `false`），可由快捷圆钮或控制中心切换。

开启后的效果（仅影响岛上显示，不影响数据本身）：

| 场景 | 正常 | 隐私模式 |
| :--- | :--- | :--- |
| 验证码弹窗 | 显示验证码数字 | 数字替换为 `••••••`，标题 `验证码已就绪`；**复制按钮仍可用** |
| 通知横幅 | 显示正文 | 只显示来源应用名与 `收到一条新消息` |
| 常驻 `todo` 页 / 智能行 | 显示待办标题 | 显示 `{n} 项待办` |
| 状态区 | — | 显示闭眼图标 |

- 桌面小组件、控制中心本身不受影响。
- 实施时请在验证码与通知的**渲染出口**处做文本替换，不要改动数据采集与历史记录。

---

## 11. 配置项

### 11.1 新增键

| 键 | 类型 | 默认 | 校验 | 说明 |
| :--- | :--- | :--- | :--- | :--- |
| `IslandResidentPages` | 字符串（逗号分隔） | 由迁移生成，全新安装为 `"time"` | 每项 ∈ `time,weather,system,network,battery,devices,todo,screen,countdown`；去空格；不重复；最多 9 项；允许空串（兜底显示时间） | 常驻内容与顺序 |
| `IslandResidentDwell` | 数值（秒） | `6` | `0` 或 `3–120` 整数 | 0 = 不轮播，其余为自定义轮播秒数 |
| `IslandResidentWheelSwitch` | 布尔 | `true` | 布尔 | 滚轮切换 |
| `IslandResidentPageDots` | 字符串 | `"wheel"` | ∈ `wheel, always, off` | 页码点显示方式 |
| `IslandResidentDoubleClick` | 字符串 | `"none"` | ∈ `none, toggle_expand, hide, privacy, mic` | 双击胶囊动作 |
| `IslandResidentForm` | 字符串 | `"Classic"` | ∈ `Classic, Dual, Strip` | 收起形态（单槽 / 双槽 / 自由拼接长条） |
| `IslandResidentStripStyle` | 字符串 | `"stacked"` | ∈ `stacked, inline` | 拼接长条风格：双行精致风（高 42）/ 单行极简风（高 34） |
| `IslandResidentStripModules` | 字符串（逗号分隔） | `"media,mic,battery,cpu,gpu,memory,network,clock"` | 1–13 项，∈ `media,mic,battery,cpu,gpu,memory,network,disk,ai_quota,clock,weather,devices,pin`，不重复 | 拼接长条启用的模块与顺序 |
| `IslandResidentStripMaxWidth` | 数值（px） | `960` | 480–1600 | 拼接长条最大宽度上限（同时受当前显示器工作区宽 - 64 约束） |
| `IslandResidentStripMediaControls` | 布尔 | `false` | 布尔 | `stacked` 风格的 `media` 模块是否显示 `⏮ ⏸ ⏭` 播控三键（`inline` 默认显示） |
| `IslandResidentStripHideIdleMedia` | 布尔 | `true` | 布尔 | 无媒体播放时自动折叠 `media` 模块，节省长条宽度 |
| `IslandResidentDualLeft` | 字符串 | `"time"` | ∈ 页面标识集合；`devices` 表示第一台已连接设备；不可用时回退为时间 | 双槽左槽内容 |
| `IslandResidentDualRight` | 字符串 | `"rotate"` | `"rotate"` 或页面标识集合；与左槽相同时回退 `"rotate"` | 双槽右槽内容 |
| `IslandResidentStatusIcons` | 布尔 | `true` | 布尔 | 胶囊右侧显示静音 / 隐私 / 防息屏等状态图标 |
| `IslandResidentExpandedWeather` | 布尔 | `true` | 布尔 | 展开卡顶栏是否显示天气 |
| `IslandResidentTiles` | 字符串（逗号分隔） | `"cpu,memory"` | 0–2 项，∈ `cpu,memory,gpu,network,battery`，不重复；空串表示隐藏指标带 | 展开卡指标 |
| `IslandResidentSmartRow` | 字符串 | `"auto"` | ∈ `auto, devices, todo, screen, countdown, off` | 展开卡智能行模式 |
| `IslandResidentQuickActions` | 字符串（逗号分隔） | `"mic,awake,privacy,center"` | 0–4 项，∈ `mic,awake,privacy,dnd,lock,center`，不重复；空串表示隐藏圆钮区 | 快捷圆钮 |
| `IslandResidentPills` | 字符串（逗号分隔） | `"focus,todo"` | 1–3 项，∈ `focus,todo,timer,stopwatch,center`，不重复 | 底部药丸 |
| `IslandResidentIdleAction` | 字符串 | `"off"` | ∈ `off, micro, dim` | 空闲后低打扰行为（P1） |
| `IslandResidentIdleDelay` | 数值（秒） | `20` | 5–300 | 空闲判定时长（P1） |
| `IslandResidentIdleOpacity` | 数值（%） | `60` | 20–100 | 低打扰 / 微胶囊透明度（P1） |
| `IslandResidentMicroContent` | 字符串 | `"time"` | ∈ `time, current, dot` | 微胶囊显示内容（P1） |
| `IslandResidentMaximizedAction` | 字符串 | `"off"` | ∈ `off, micro, dim, hide` | 窗口最大化避让行为（P1） |
| `IslandResidentCapabilityDots` | 布尔 | `true` | 布尔 | 麦克风 / 摄像头使用指示点（P1） |
| `IslandPrivacyMode` | 布尔 | `false` | 布尔 | 隐私模式（P1；P0 阶段快捷圆钮可先只切换状态与图标） |
| `IslandResidentCountdownTitle` | 字符串 | `""` | 去首尾空格，最多 20 个字符 | 倒数日标题（P2） |
| `IslandResidentCountdownDate` | 字符串 | `""` | 空或 `YYYY-MM-DD` 合法日期 | 倒数日日期（P2） |

> 列表类配置统一使用**逗号分隔字符串**，以避免设置管道对数组类型支持不一致；Rust 与 Go 两侧各写一个解析函数并单测。

### 11.2 迁移

在 `config.rs` 加载流程中：

1. 若配置中**不存在** `IslandResidentPages`：按旧布尔键依次生成——`IslandResidentShowTime=true` → `time`，`IslandResidentShowSystem=true` → `system`，`IslandResidentShowDevices=true` → `devices`，顺序固定为 time、system、devices，以逗号连接写入。三者皆为 `false` 时写入空串（行为与旧版一致：兜底显示时间）。
2. 旧键保留在默认值与布尔白名单中（避免旧版本回退时报错），但界面不再展示，运行时不再读取。
3. 迁移须有单测：旧配置 `{time:false, system:true, devices:true}` → `"system,devices"`。

### 11.3 校验接入点

- 默认值：`config.rs` 顶部 `defaults` 区域。
- 布尔键：加入现有布尔白名单（约 L732 附近）。
- 数值范围：加入现有范围表（约 L365 与 L549 两处，二者须一致）。
- 枚举 / 列表：参照 `HiddenDisplay`、`SystemStateHintPlacement` 的写法，在 `validate_setting` 中新增分支；加载时的兜底修正参照约 L437 写法。
- `main.rs` 约 L7555 的常驻配置变更处理需加入所有新键，变更后令常驻轮播立即重算并重绘。

---

## 12. 控制中心设置页（Go）

位置：`pages_island.go` → `islandTabGestures`（“交互与系统提示”）中“出现与退场”分组，替换现有“常驻轮播内容”三项开关。只有 `IslandKeepVisibleEnabled = true` 时显示以下内容：

```
出现与退场
┌──────────────────────────────────────────────────────────┐
│ 灵动岛常驻                                       [ ●  ]  │  （现有开关，文案不改）
│ 空闲时循环显示你选择的内容。                              │
└──────────────────────────────────────────────────────────┘

常驻形态
┌──────────────────────────────────────────────────────────┐
│ 收起形态          [ 单槽轮播 | 双槽同显 | 自由拼接长条 ]  │
│ 左槽内容          [ 时间 ▾ ]            （仅双槽时显示） │
│ 右槽内容          [ 跟随轮播 ▾ ]        （仅双槽时显示） │
│ 拼接风格          [ 双行精致 | 单行极简 ]（仅长条时显示） │
│ 长条最大宽度      ━━━━━━●━━━━━  960 px  （仅长条时显示） │
│ 长条媒体显示播控按钮                     [   ]（仅长条）  │
│ 无播放时自动折叠媒体区                   [ ● ]（仅长条）  │
│ 胶囊右侧状态图标  （静音/隐私/防息屏）           [ ● ]    │
└──────────────────────────────────────────────────────────┘

拼接长条模块（仅“自由拼接长条”时显示；拖动排序，开关控制）
┌──────────────────────────────────────────────────────────┐
│ ⠿  音乐与歌词  封面、实时歌词与音频波形          [ ● ]    │
│ ⠿  麦克风      使用状态与一键静音                [ ● ]    │
│ ⠿  本机电量    电量进度环（无电池自动隐藏）       [ ● ]    │
│ ⠿  CPU 监控    占用率与实时频率                  [ ● ]    │
│ ⠿  GPU 监控    占用率与已用显存                  [ ● ]    │
│ ⠿  内存监控    占用率与已用容量                  [ ● ]    │
│ ⠿  实时网速    上传与下载速率                    [ ● ]    │
│ ⠿  磁盘读写    实时读写速率                      [   ]    │
│ ⠿  AI 额度环   多来源额度圆环（最多 3 个）        [   ]    │
│ ⠿  时间与日期  本地时钟与日期                    [ ● ]    │
│ ⠿  天气        当前天气与温度                    [   ]    │
│ ⠿  无线设备    已连接无线外设电量                [   ]    │
│ ⠿  置顶图钉    点击钉住长条不自动收缩            [   ]    │
└──────────────────────────────────────────────────────────┘

常驻内容（拖动排序，开关控制是否显示）
┌──────────────────────────────────────────────────────────┐
│ ⠿  时间        显示本地时间                     [ ● ]    │
│ ⠿  天气        需在天气设置中填写城市            [   ]    │
│ ⠿  系统占用    CPU 与内存占用                   [ ● ]    │
│ ⠿  网速        实时上传与下载速度               [   ]    │
│ ⠿  本机电量    无电池的电脑会自动跳过            [   ]    │
│ ⠿  无线设备    逐个显示已连接设备的电量          [   ]    │
│ ⠿  待办        今日未完成待办与下一项            [   ]    │
│ ⠿  今日用机    点屿运行期间的活跃时长            [   ]    │
│ ⠿  倒数日      [标题输入框] [日期输入框]          [   ]    │  （P2）
└──────────────────────────────────────────────────────────┘
│ 轮播间隔          [ 不轮播 | 6秒 | 10秒 | 15秒 | 30秒 ]  │
│ 自定义间隔        ━━●━━━━━━━━━  6 秒   （非不轮播时可调） │
│ 滚轮切换内容                                     [ ● ]    │
│ 页码点显示        [ 切页时 | 常显 | 关闭 ]                │
│ 双击胶囊动作      [ 无 ▾ ]                                │

展开卡片
│ 顶栏显示天气                                     [ ● ]    │
│ 指标 1            [ CPU ▾ ]   （可选“隐藏”）              │
│ 指标 2            [ 内存 ▾ ]  （可选“隐藏”）              │
│ 智能信息行        [ 智能自动 ▾ ]（自动/设备/待办/用机/倒数日/隐藏）│
│ 快捷按钮 1–4      [ 麦克风 ▾ ] [ 防息屏 ▾ ] [ 隐私 ▾ ] [ 控制中心 ▾ ]（均可选“无”）│
│ 底部按钮 1–3      [ 开始专注 ▾ ] [ 记待办 ▾ ] [ 无 ▾ ]（无快捷按钮时第 3 项生效）│

低打扰（P1）
│ 空闲时行为        [ 无 | 收缩微胶囊 | 仅降透明度 ]        │
│ 微胶囊内容        [ 时间 | 当前轮播项 | 仅微点 ]          │
│ 空闲等待时长      ━━━━●━━━━━━━  20 秒                     │
│ 低打扰透明度      ━━━━━━●━━━━━  60%                       │
│ 窗口最大化时      [ 无 | 收缩微胶囊 | 仅降透明度 | 临时隐藏 ] │
│ 麦克风与摄像头使用提示                           [ ● ]    │
│ 隐私模式                                         [   ]    │
└──────────────────────────────────────────────────────────┘
```

实现要求：

- 分组标题用 `islandHeading`；开关用 `islandToggles` 的同款行样式；单选用 `islandChoices`；滑杆用 `islandRange`。
- **排序列表**：优先复用灵动岛页面中现有的“活动模块拖拽排序”组件；若复用成本过高，退而使用每行右侧“上移 / 下移”两个小按钮。勾选与顺序最终合成一个逗号分隔字符串，通过 `a.pushNative("IslandResidentPages", csv)` 写入。
- **下拉 / 槽位选择**：同一组槽位内不得选出重复项；选择已被其他槽占用的项时，两槽互换。
- 天气未配置城市时，“天气”行说明文案改为 `尚未设置城市，前往天气设置`，可点击跳转到现有天气设置入口。
- 新增文案中不出现任何厂商品牌名；新加分组标题不再重复“灵动岛”前缀。

---

## 13. 代码改动清单（按文件）

| 文件 | 改动 |
| :--- | :--- |
| `lyric-core/src/island_layout.rs` | 新增 `PILL_MICRO_WIDTH`、`PILL_MICRO_HEIGHT`、`PILL_MICRO_DOT_WIDTH`、`PILL_MICRO_DOT_HEIGHT`、`PILL_STRIP_HEIGHT_STACKED`、`PILL_STRIP_HEIGHT_INLINE`、`PILL_STRIP_MAX_WIDTH`。 |
| `dotisle-domain/src/desktop_widgets.rs` | `Metrics` 增量补充可选字段：`cpu_freq_ghz`、`gpu_vram_used_gib`、`disk_read_kbps`、`disk_write_kbps`（均为 `Option<f64>`，`#[serde(default)]`）。 |
| `allegro/src/telemetry.rs` | 在现有 PDH 懒加载采集中按需补充 CPU 频率、GPU 专用显存已用量、物理磁盘读写速率（磁盘仅在 `Strip` 启用 `disk` 模块时采样）。 |
| `lyric-native/src/resident.rs` | 重写 `Page` / `Choices`；新增 `Inputs`、`Form::{Classic, Dual, Strip}`、`StripStyle`、`StripModule`、`Overlay` 等结构；实现 `Strip` 弹性宽度排版计算纯函数；`DWELL` 改为配置驱动；新增 `step(delta)`；新增全部格式化纯函数；扩展 `View`（短格式、长条模块快照、状态区、智能行、指标卡）；保留并更新现有单测。 |
| `lyric-native/src/a1_panels.rs` | 改写 `a1_resident_compact()`（Classic / Dual / Strip / Micro + 状态区 + 页码点；Strip 支持双行字母环与单行极简风及浅色/深色主题字色）与 `a1_resident_expanded()`（§7 四横带）；新增所需图标绘制。 |
| `lyric-native/src/layout.rs` | 新增 `a1_resident_tiles(w)`、`a1_resident_smart_row(w)`、`a1_resident_quick(w)`、`a1_resident_pills(w)`；`a1_resident_buttons` 标记为旧版保留或删除（若删除需同步修改调用点与单测）；新增布局单测。 |
| `lyric-native/src/main.rs` | ① 组装 `resident::Inputs`（天气、待办、用机、倒数日、状态区）；② 胶囊尺寸按形态 / 覆盖态计算；③ 滚轮事件分发到常驻；④ 命中测试接入新 ID；⑤ 动作分发；⑥ 空闲 / 最大化状态机驱动；⑦ `residentContent` 状态上报扩充 `form`、`overlay`、`quickActions` 开关状态；⑧ 配置变更处理加入新键。**只做插入式修改。** |
| `lyric-native/src/config.rs` | §11 全部默认值、校验、迁移与单测。 |
| `lyric-native/src/mic_control.rs`（新） | 采集设备静音读写。 |
| `lyric-native/src/keep_awake.rs`（新） | 防息屏状态与到期管理（纯逻辑可单测，系统调用薄封装）。 |
| `lyric-native/src/presence.rs`（新，P1） | 最大化判定纯函数 + 轮询器 + 去抖。 |
| `lyric-native/src/capability_usage.rs`（新，P1） | 麦克风 / 摄像头使用检测。 |
| `lyric-native/src/resident_preview.rs` | 扩展离屏预览：Classic 各页、Dual、Micro、展开卡五种智能行、圆钮开关态，输出 PNG 供人工比对。 |
| 验证码 / 通知渲染出口（执行者定位） | 隐私模式文本替换（P1）。 |
| `Go/settings-center/ui/pages_island.go` | §12 设置界面。 |
| `Go/settings-center/...`（解析函数所在包） | 逗号分隔列表的解析 / 合成函数与单测。 |
| `CHANGELOG.md`、`release-notes/` | 发版时补充，不在本期开发中提前写版本号。 |

---

## 14. 数据结构草案（Rust，供参考，可按实际调整）

```rust
/// 常驻内容页类型（配置中的字符串标识见 §5）。
#[derive(Clone, Copy, Debug, PartialEq, Eq)]
pub enum PageKind { Time, Weather, System, Network, Battery, Devices, Todo, Screen, Countdown }

/// 实际轮播页；无线设备按已连接设备逐台展开。
#[derive(Clone, Copy, Debug, Default, PartialEq, Eq)]
pub enum Page {
    #[default] Time,
    Weather, System, Network, Battery,
    Device(usize),
    Todo, Screen, Countdown,
}

/// 收起形态。
#[derive(Clone, Copy, Debug, Default, PartialEq, Eq)]
pub enum Form { #[default] Classic, Dual, Strip }

/// 拼接长条风格。
#[derive(Clone, Copy, Debug, Default, PartialEq, Eq)]
pub enum StripStyle { #[default] Stacked, Inline }

/// 拼接长条模块标识。
#[derive(Clone, Copy, Debug, PartialEq, Eq)]
pub enum StripModule {
    Media, Mic, Battery, Cpu, Gpu, Memory, Network, Disk, AiQuota, Clock, Weather, Devices, Pin,
}

/// 覆盖态：由空闲或最大化触发。
#[derive(Clone, Copy, Debug, Default, PartialEq, Eq)]
pub enum Overlay { #[default] None, Dim, Micro, Hidden }

/// 用户配置（由 main.rs 从 settings 解析后传入）。
#[derive(Clone, Debug, PartialEq)]
pub struct Choices {
    pub pages: Vec<PageKind>,
    pub dwell: Option<Duration>, // None = 不轮播
    pub form: Form,
    pub dual_left: PageKind,
    pub dual_right: Option<PageKind>, // None = 跟随轮播
}

/// 每次刷新传入的外部数据；resident.rs 保持纯逻辑、可单测。
pub struct Inputs<'a> {
    pub metrics: &'a Metrics,
    pub clock: (u16, u16),
    pub date: (u16, u16, u16),          // 月、日、星期（0 = 周日）
    pub weather: Option<WeatherBrief>,  // 不可用即 None
    pub todos: TodoBrief,               // 今日未完成数量与下一项
    pub screen_today_ms: u64,
    pub countdown: Option<CountdownBrief>,
    pub privacy: bool,
}

pub struct WeatherBrief { pub condition: String, pub temp: f64, pub high: Option<f64>, pub low: Option<f64>, pub code: u64 }
pub struct TodoBrief { pub pending: usize, pub next: Option<(String /*id*/, String /*title*/, String /*time*/)> }
pub struct CountdownBrief { pub title: String, pub days: i64 }

/// 展开卡智能行。
#[derive(Clone, Debug, Default, PartialEq, Eq)]
pub enum SmartRow {
    #[default] Idle,
    LowBattery { percent: u8 },
    Device { label: String, battery: String },
    Todo { id: String, title: String, detail: String },
    Screen { text: String },
}

impl Rotation {
    /// 滚轮切换：delta > 0 为下一项；返回是否发生变化。
    pub fn step(&mut self, now: Instant, delta: i32) -> bool { /* ... */ }
}
```

命中 ID 分配（实施前用全局搜索确认 `1300–1349` 未被占用；当前基线经检索未发现占用）：

| ID | 常量 | 含义 |
| :--- | :--- | :--- |
| 1300–1303 | `RESIDENT_QUICK_BASE + i` | 快捷圆钮槽位 0–3 |
| 1310–1312 | `RESIDENT_PILL_BASE + i` | 药丸槽位 0–2 |
| 1320 | `RESIDENT_SMART_CHECK` | 智能行待办完成 |
| 1321 | `RESIDENT_SMART_OPEN` | 智能行正文（打开待办页） |
| 1330 | `RESIDENT_STRIP_MEDIA_PREV` | 长条媒体上一首 |
| 1331 | `RESIDENT_STRIP_MEDIA_PLAY` | 长条媒体播放 / 暂停 |
| 1332 | `RESIDENT_STRIP_MEDIA_NEXT` | 长条媒体下一首 |
| 1333 | `RESIDENT_STRIP_MIC` | 长条麦克风静音切换 |
| 1334 | `RESIDENT_STRIP_AI_QUOTA` | 长条点击 AI 额度环展开额度卡 |
| 1335 | `RESIDENT_STRIP_PIN` | 长条置顶防缩图钉切换 |
| 57 | `resident::COLLAPSE` | 关闭（沿用） |

动作分发按“槽位 → 配置中的动作标识 → 具体行为”两级映射，现有 `FOCUS / TODO / CENTER` 常量保留为行为实现入口。

> 非 A1 旧外壳路径（`main.rs` 约 L3313 使用的 `resident::buttons` 与 `activity_close`）本期保持原样，不做改版。

---

## 15. 测试与验收

### 15.1 命令

```powershell
# Rust（仓库根目录）
& ./tools/li-cargo.ps1 test -p lyric-native --locked
& ./tools/li-cargo.ps1 test -p lyric-core --locked
# 全量回归（每个阶段收尾必跑）
& ./tools/li-cargo.ps1 test --workspace --locked

# Go
Set-Location Go/settings-center
go test ./...
go vet ./...
```

> 包名以各 crate 的 `Cargo.toml` 为准。

### 15.2 必须新增的单元测试

| 模块 | 用例 |
| :--- | :--- |
| `resident.rs` | 按配置顺序轮播；不可用页被跳过；全部不可用兜底时间；`dwell = None` 不自动换页；`step(±1)` 首尾循环并重置计时；Dual 右槽排除左槽；当前页失效立即跳页；配置变化回到首页。 |
| `resident.rs` 格式化 | `fmt_rate`：0、512、1023、1024、5120 KB/s；用机长 / 短格式；倒数日：今天、未来、过去；电量 ≤20% 判定；隐私模式待办文本。 |
| `resident.rs` 智能行 | 五级优先级各一例，以及多条件同时满足时取最高优先级。 |
| `config.rs` | 新键默认值；非法值拒绝（类型错误、越界、重复项、数量不符、未知标识）；迁移三例；保存后重新加载一致。 |
| `layout.rs` | 展开卡四横带互不重叠且在卡内；圆钮、药丸两两不相交；`w ∈ {404, 440}`；胶囊四形态尺寸常量与 `Strip` 弹性宽度/溢出截断计算正确。 |
| `keep_awake.rs` | 档位循环顺序；到期判定；关闭后状态归零。 |
| `presence.rs` | 类名排除表；去抖进入 400ms / 退出 200ms。 |
| Go | 逗号分隔列表解析 / 合成；槽位互换逻辑。 |

### 15.3 验收清单（人工 + 预览图）

- [ ] 升级前开启“时间 + 系统占用”的用户，升级后常驻内容与顺序不变。
- [ ] 9 种内容在 Classic 下显示正确，数据缺失时自动跳过，不出现空白胶囊。
- [ ] 轮播间隔 5 档生效；“不轮播”时固定显示且滚轮可切。
- [ ] 滚轮切换流畅，触控板不会一次跳多页，页码点 1.2s 后消失。
- [ ] Dual：左槽固定、右槽轮播或固定且不与左槽重复；超长文本省略不溢出分隔线。
- [ ] Strip（自由拼接长条）：`stacked`（双行字母进度环 + 双行网速/磁盘 + AI 额度环）与 `inline`（单行极简 + 三键播控 + 图钉）渲染整齐无重叠；增删/排序模块后胶囊宽度平滑自适应且不超出屏幕；无播放时可自动折叠媒体区；浅色毛玻璃与深色底色下文字均清晰可读；点击长条内的播控、麦克风、AI 额度环、图钉均正确响应。
- [ ] 展开卡：顶栏显示天气；指标卡可配置；智能行五种状态均可复现；勾选待办后数据同步到控制中心。
- [ ] 快捷圆钮：麦克风静音与系统实际状态一致（外部改变后 1s 内同步）；防息屏到期自动关闭、退出程序后系统可正常息屏；勿扰与控制中心开关双向同步；锁屏可用。
- [ ] 微胶囊：空闲到时收缩、靠近即恢复；有提醒到来先恢复再弹出；收缩态无持续重绘（帧统计为 0 或接近 0）。
- [ ] 最大化避让：同屏最大化收缩、另一显示器最大化不影响、桌面与任务栏获得焦点不触发。
- [ ] 隐私模式：验证码数字被遮蔽但复制可用；通知不显示正文；待办标题被替换。
- [ ] 任务栏模式、Mini 尺寸模式、全屏隐藏行为与升级前完全一致。
- [ ] 开启“减少动态效果”后所有新增过渡均降级为直接切换。
- [ ] 新增代码、注释、界面文案中没有任何厂商品牌名。

---

## 16. 分阶段交付

| 阶段 | 内容 | 完成标志 |
| :--- | :--- | :--- |
| **阶段一（P0-数据与轮播）** | F1 内容池（不含倒数日）、F2 顺序与间隔、F3 滚轮与页码点、§11 配置与迁移、Go 设置页对应部分 | §15 中 `resident.rs`、`config.rs` 测试全绿，预览图覆盖全部页面 |
| **阶段二（P0-双槽与展开卡）** | F4 双槽、F5 展开卡改版、F6 快捷动作（`privacy` 先只切状态） | 布局测试全绿；展开卡预览图五种智能行；快捷动作人工验收通过 |
| **阶段三（P0-自由拼接长条）** | F4 `Strip` 形态（`stacked` / `inline` 两种风格、13 种自由拼接模块、弹性宽度与 host 宽度预留、`Metrics` 增量字段与 PDH 按需采集、Go 模块排序设置页） | `Strip` 弹性宽度/溢出单测全绿；两种风格 + 深浅色离屏预览图验收通过；播控/麦克风/AI 额度环/图钉点击正常 |
| **阶段四（P1-低打扰与隐私）** | F7 空闲收缩/降透明、F8 最大化避让、F9 隐私模式完整效果、F10 使用指示点 | 状态机与去抖测试全绿；对应验收项通过 |
| **阶段五（P2）** | F11 倒数日 | 格式化测试与设置页输入校验通过 |

每阶段单独提交，提交说明使用中文，例如：`常驻模式：扩充内容池并支持自定义轮播顺序`。

---

## 17. 本期明确不做

- 不做默认音频输出设备切换（依赖未公开接口）。
- 不做前台游戏 FPS / 1% low 帧率监控（依赖图形钩子或 ETW 管理员权限，易触发游戏反作弊误报；后续若做单独作为可选高权扩展）。
- 不新增网络请求（天气沿用现有数据）。
- 不改任务栏模式、Mini 尺寸模式、桌面小组件与非 A1 旧外壳的常驻实现。
- 不改展开卡尺寸、材质与全局视觉令牌。
- 不新增常驻进程或后台服务。
