# DotIsle Control Center Native Design System Contract

> `authority: current` · `owner: Go/settings-center/themes + Go/settings-center/ui`
>
> 本文档面向人类开发者与 AI 编码助手，是 DotIsle 原生 Go + `mygo` 控制中心的权威设计与组件规范。**新增或重构任何控制中心页面前必须先查阅本清单，严禁手搓散装样式或另起私自调色板。**

---

## 1. 权威边界（Canonical Owners）

| 维度 | 权威实现 (`current`) | 废弃/历史 (`legacy`，新代码禁止使用) |
| :--- | :--- | :--- |
| 颜色与语义令牌 | `Go/settings-center/themes/tokens.go` (`Palette60`, `Tokens60`, `HighContrastTokens60`, `StatusTone`) | 页面内手写 `#RRGGBB` / `0xRRGGBB` |
| 间距 / 圆角 / 字阶 / 动效 | `Go/settings-center/themes/tokens.go` (`Space*60`, `Radius*60`, `ControlH*60`, `Type*60`, `MotionTokens60`) | 魔术数字（如随意 `radius=15`, `fontSize=10`, `height=37`） |
| 外壳与基础原语 | `Go/settings-center/ui/shell60.go` (`tokens60`, `card60`, `Button60`, `toggle60`, `segmented60`, `chip60`, `rule60`, `modalSurface60`) | `Go/settings-center/ui/kit.go` 旧 5.x 原语（`Panel`, `Button`, `Switch`, `Chip`） |
| 高级业务原语 | `Go/settings-center/ui/design_primitives60.go` (`SectionHeader60`, `SettingRow60`, `StatusBanner60`, `EmptyState60`, `Badge60`) | 页面内重复拼装标题+描述+分割线/空态/横幅 |
| 模块扩展注册表 | `Go/settings-center/ui/modules_hub.go` (`hubModulesCatalog`) | 绕过扩展中心直接塞进左侧主导航 |

---

## 2. 三层 Design Token 速查表

### 2.1 中性表面与文字令牌（通过 `t *tokens60` 消费）

| Token | 用途 |
| :--- | :--- |
| `t.canvas` | 窗口底板画布 |
| `t.sidebar` | 左侧固定导航栏表面 |
| `t.surface` | 主卡片表面（`card60`） |
| `t.inset` | 卡片内嵌槽 / 次级信息块 / 图标底托 |
| `t.control` / `t.controlSelected` | 次按钮 / 分段控件底槽与选中项 |
| `t.text` / `t.secondary` / `t.muted` | 主标题与正文 / 辅助说明 / 禁用态或占位符 |
| `t.blue` / `t.onBlue` | 主交互强调色（Primary CTA、选中态、开关开启） |
| `t.border` / `t.hover` / `t.rowActive` | 描边与分割线 / 行悬停态 / 行激活态 |

### 2.2 语义状态令牌（`t.spec.StatusTone(tone)`）

统一使用 `themes.StatusTone60`，自动适配浅色、暗色与高对比度（WCAG 2.2 AA/AAA）：
- `themes.ToneNeutral`：中性标签、默认提示、未启用状态
- `themes.ToneAccent`：信息提示、进行中、推荐操作
- `themes.ToneSuccess`：已同步、健康、运行正常（`SemHealth`）
- `themes.ToneWarning`：配额偏低、即将到期、需注意（`SemWarning`）
- `themes.ToneCritical`：凭据失效、报错、危险操作警告（`SemCritical`）

### 2.3 几何、字阶与动效令牌

- **4pt 间距网格**：`SpaceXS60=4`、`SpaceSM60=8`、`SpaceMD60=12`、`SpaceLG60=16`、`SpaceXL60=24`、`CardPad60=16`、`CardGap60=14`、`PageX60=24`
- **圆角阶梯**：`RadiusCard60=10`、`RadiusInset60=8`、`RadiusControl60=6`、`RadiusSegment60=6`、`RadiusTag60=5`；徽章为全圆角胶囊
- **控件高度阶梯**：`ControlHSM60=30`（行内/横幅按钮）、`ControlHMD60=36`（标准按钮/输入框）、`ControlHLG60=40`（导航项/强调 CTA）
- **行高阶梯**：`RowHeight44=46`（单行设置项）、`RowHeight56=58`（标题+描述双行设置项）
- **字阶（严禁小于 12dp、中文字重不超过 600）**：
  - `TypePageTitle60` (20 / 600)
  - `TypeSectionTitle60` (15 / 600)
  - `TypeBody60` (13.5 / 400) / `TypeBodyStrong60` (13.5 / 500)
  - `TypeCaption60` (12 / 400) / `TypeBadge60` (12 / 500)
- **动效**：`themes.MotionTokens60(t.reducedMotion)`（`reducedMotion=true` 时全部归零）

---

## 3. 标准组件原语清单（AI 拼装手册）

| 组件 | 签名 / 调用入口 | 适用场景 |
| :--- | :--- | :--- |
| 卡片容器 | `card60(c, t, x, y, w, h, themes.RadiusCard60)` | 一级分组容器 |
| 卡片标题栏 | `cardHead60(t, icon, title, x, y, w)` | 图标 + 标题 + 发丝线，返回内容区顶部 |
| 图标底托 | `iconTile60(t, icon, x, y, size, color)` | 模块或入口的彩色图标 |
| 分组标题 | `SectionHeader60(c, t, title, subtitle, x, y, w)` | 卡片或区块顶部标题 + 可选副标题 |
| 标准设置行 | `SettingRow60(c, t, x, y, w, title, desc, divider, trailing)` | 左侧标题/说明 + 右侧开关/按钮/下拉槽位 |
| 标准按钮 | `Button60(c, t, label, x, y, w, h, text, icon, ButtonKind*, enabled, onClick)` | `ButtonKindPrimary(0)` 每个视图只留给一个主操作 / `Secondary(1)` / `Text(2)` / `Inset(3)` 未选中的选项 / `ChipOn(4)` 选中的选项 |
| 开关 | `toggle60(c, t, x, y, on, onClick)`（36×20，右对齐用 `x+w-pad-36`） | 布尔开关（严禁自绘开关轨道） |
| 分段选择 | `segmented60(c, t, labels, x, y, w, h, selected, onSelect)` | 2~4 项互斥枚举切换 |
| 语义徽章 | `Badge60(c, t, tone, text, x, y)` | 状态标签（已启用 / 待配置 / 异常） |
| 状态横幅 | `StatusBanner60(c, t, tone, icon, title, detail, x, y, w, action, onAction)` | 页内错误、警告、同步成功或权限引导 |
| 空态卡片 | `EmptyState60(c, t, icon, title, detail, x, y, w, h, action, onAction)` | 列表为空或模块未配置时的居中空态与主引导 |
| 模态弹窗 | `modalSurface60(panel, t)` + `modalMotion60(c, t, backdrop, panel)` | 二次确认、编辑浮层 |
| 进度/环形 | `progressBar60(...)` / `ring60(...)` | 额度、下载、专注进度 |

---

## 4. 页面布局

- **外壳**：左侧 220 宽的文字导航，窗口窄于 1000 或用户手动收起时折叠为 60 宽的图标栏；顶栏 58 高，依次放标题、页面操作、搜索和窗口按钮。
- **侧栏分组**：按用途分为常用、「效率」、「提醒与监控」三组，由 `sideNavGroups60` 定义；功能中心与通用设置固定在底部。窗口变矮时先压缩行距，再滚动。
- **顶栏按钮**：用 `pageActions60` 从右向左排，宽度由 `buttonW60` 按文字计算，不写固定宽度。
- **内容宽度**：表单与列表页由 `pageMaxW60` 限宽并居中（设置 920，其余 1200）；看板与画廊铺满。
- **标题只出现一次**：顶栏已有的页面名、标签已有的分区名，正文不再重复。
- **没有概览页**：每项内容只放在它所属的页面。播放器在「灵动岛 → 基础」，用机时长、系统状态、月历和插件卡片在「专注与待办」下方；旧的 `overview` 路由打开灵动岛页。
- **灵动岛**：一行 6 个标签（基础、模块、常驻显示、交互、外观、动效），由 `islandSections60` 定义。少用的参数收进「展开细节」；实时预览固定在右侧，内容区窄于 900 时移到设置上方。
- **桌面组件**：属性栏固定在右侧并独立滚动，内容区窄于 760 时改为上下排列。
- **通知**：通知记录与收件箱是同一页的两个标签；暂存页只放文件与剪贴板。
- **智能邮箱**：接入账户后由 `mailClient60` 占满页面，不走整页滚动。三栏为文件夹、邮件列表、阅读或写信；可用宽度不足时文件夹只留图标，再窄则列表与阅读切换显示。写信与搜索的输入框必须用 `namedStringSignal`，否则重建界面会丢失光标。
- **AI 额度**：三个标签依次为剩余额度、用量趋势、来源与接入。剩余额度按紧急程度排序；有会话等待审批时，会话卡排在最前。来源目录只列出能读取的来源，其余在末尾说明。
- **日程日历**：日程为主，日历和同步设置在旁；没有日历或点「添加日历」时才显示导入来源。
- **通知与 IM**：通知记录按日期分组，与收件箱使用同样的行高；只有确实收不到通知时才显示提示条。
- **功能开关**：只在功能中心启停，设置里的「插件管理」只管插件，也是唯一的插件页。
- **一个选项一个位置**：同一配置项不在两个页面重复出现，由 `TestLayoutEachOptionHasOneHome` 抽查。相关的滑块用 `islandRanges` 放进同一张卡片。
- **设置**：全部分类固定列在左侧，不使用「更多」折叠；内容过长时拆成同类下的标签。
- **表面**：实色底 + 1px 发丝边 + 一层轻投影。只有弹窗和浮层使用大投影。

---

## 5. 硬性不变式（Hard Invariants）

- **INV1（零硬编码色值）**：新增或重构的 UI 页面严禁手写 `#RRGGBB` / `0xRRGGBB` 颜色字面量，必须通过 `t *tokens60` 或 `t.spec.StatusTone(...)` 获取。
- **INV2（4pt 网格与受控圆角）**：所有间距、圆角与控件高度必须使用 `themes` 中定义的 `*60` 令牌，禁止随意造新圆角或高度。
- **INV3（可读性下限）**：字号严禁 `< themes.MinFontSize60`（12dp），CJK 字重严禁 `> themes.CJKMaxWeight60`（600）。
- **INV4（WCAG 2.2 对比度）**：浅色/暗色文本对比度须满足 WCAG AA，高对比度模式须满足 AAA（`>= 7.0:1`）且关闭半透明阴影（由 `themes/tokens_contrast_test.go` 与 `themes/design_system_test.go` 门禁守护）。
- **INV5（减少动态效果）**：所有过渡/弹层动效必须尊重 `t.reducedMotion || c.Preferences().ReduceMotion`。
- **INV6（危险操作保护）**：清空历史、重置默认、卸载扩展等破坏性操作必须提供二次确认弹窗或可撤销提示。
- **INV7（基座 + 全扩展架构）**：除核心基座（灵动岛、扩展中心、设置）外，所有独立功能模块必须在 `modules_hub.go` 注册为可插拔扩展，并遵循底部固定 `extensionFooter` 停用入口规范。
- **INV8（验证门禁）**：修改 `themes/` 或 `ui/` 后必须通过：
  ```bash
  cd Go/settings-center
  go test -count=1 ./themes/...
  ```
  以及 Windows CI 的 `Go 1.27.3 Settings Center Test & Build` 全量单测。
