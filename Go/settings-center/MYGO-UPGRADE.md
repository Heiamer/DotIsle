# MyGo 升级报告：v0.9.0 → v0.11.1

日期：2026-12-03　模块：`dotisle/settings`（Go 1.27.3/1.27.4）　工作区：`Go/settings-center/`（未提交）

## 0. 结论摘要

- 依赖已升到 `github.com/egoist/mygo v0.11.1`（tag `a6b1443931c10e6308c5fec726ec9544ee54bba5`）。
- 仓库源码**零改动**：`ui/`、`island/`、`desktop/`、`themes/`、`mailbox/`、`main.go`、`center_window.go` 全部未动。改动只有 3 个文件：`go.mod`、`go.sum`、`cmd/mygo-patch/main.go`。
- 所有适配都落在既有的私有补丁机制（`cmd/mygo-patch`）里，该工具按精确锚点把 MyGo 源码复制到临时目录再改，构建时用 `-modfile` 指向该副本。
- `go build ./...`、`go vet`、`go test -count=1 -timeout=180s ./...` 全绿；`TestDotIsleHardwareOnly` 三个子测试全过。
- 实机冒烟：窗口类名仍为 `MyGoWindow`，六条路由可切，退出码 0；与 v0.9.0 同机同 DPI 的测量结果逐项一致。
- 一处必须说明的取舍：v0.11 新增的**可变字体 weight 轴实例化**会改变控制中心现有字重输出，已在本仓库的补丁里**显式关闭**（见 §5.7），以保住“主题/字重现行输出”这条硬约束。这是本次升级唯一“行为回退”性质的补丁。

## 1. 版本差异清单（按上游 release notes）

| 版本 | 与本仓库相关的变化 |
|---|---|
| v0.9.1 | 仅构建/CLI 规则变化（更新 URL 校验、mimeType 校验、代码编辑器 Cmd+hover）。Go API 无破坏。 |
| v0.9.2 | `RequestSingleInstanceLock` 持有到进程退出；`Element.PopoverMenu` 新增 `PopoverMenuOptions`；`ListState.MoveAnimation`；`Element.Touches`。Go API 无破坏。 |
| v0.10.0 | 三击选段；附着的弹出层被限制在窗口内（`SelectBase`/`ComboboxBase`/`PopoverBase` 的长列表改为在弹层内滚动）；Windows 触屏单指滚动；托盘图标 ID 稳定化；DOM 缓存恢复。Go API 无破坏。 |
| v0.11.0 | **主要跃迁**。Element 身份重构（node/incarnation/overlay 归属）；`AutoFocus` 接受可选 `FocusOptions`；未聚焦的 List/Table/Outline 选中行变灰；`Element.Key` 在读取状态之后再调用会被报告（`ui.Tester` 直接 panic）；Windows 页面不再随 Ctrl+滚轮缩放；`Clipboard.ReadText` 返回 LF；`App.Run` 把致命 panic 写入 `crash.log`；**可变字体按 weight 轴实例化**（#2137）；**变换下的文本/图层按显示尺寸栅格化**（#1846，锐利文本）；多核渲染插件等。 |
| v0.11.1 | 补丁版：Markdown 表格、richtext 空列表表格、`DetectIndent` 注释、`FlyoutOptions.BackgroundColor`。无 Go API 变化。 |

### v0.11.0 官方 breaking change 逐条判定

| 上游 breaking change | 本仓库是否受影响 | 依据 |
|---|---|---|
| `Element.AutoFocus` 改为可变参数 `FocusOptions` | 否 | 全仓唯一调用 `ui/palette.go:59` 的 `.AutoFocus()` 无参调用，编译不变；没有把方法值赋给 `func() ui.Element`。 |
| `camera.Camera/Options` 不再可比较 | 否 | 未使用 camera 包。 |
| markdown `ExtTagFilter` | 否 | 未使用 markdown 解析器。 |
| 未聚焦 List/Table/Outline 选中行变灰 | 否 | 全仓无 `ui.List`/`ui.Table`/`ui.Outline`/`ListState`/`TableState`/`OutlineState` 使用。 |
| `Element.Key` 在状态读取后调用会被报告/panic | 否 | 56 处 `.Key(` 全部紧跟在构造调用之后（另有 1 处 `c.Key("wl-search")`，位置正确）；无 `Clicked()/Hovered()/Local()/FocusBind()/ContextMenu()` 之后再 `.Key(` 的写法。全套 `ui.Tester` 测试无 panic 可作反证。 |
| Windows 页面 Ctrl+滚轮缩放 | 否 | 纯原生 UI，无 WebView/Page。 |
| `Clipboard.ReadText` 返回 LF | 否 | 全仓未调用 `Clipboard`。 |
| `Page.Eval` 语义、`crash.log` | 否 | 无 Page/Eval；`crash.log` 属于新增诊断，不影响行为。 |
| 可变字体 weight 轴实例化 | **是（视觉）** | 见 §5.7：已通过补丁恢复 v0.9 的“按命名实例匹配”行为。 |
| 变换下的文本按显示尺寸栅格化 | **是（视觉，变好）** | 见 §6.5：55 张 6.0 截图中仅 1 张有差异，且是文字更锐利。 |
| `device.Acquire` 共享设备池新增 WARP 回退 | **是（安全）** | 会绕过“仅硬件渲染”策略，已补丁，见 §5.3。 |

## 2. API 变化 → 调用点对照表

仓库只用到 MyGo 的一小部分 API。下表列出“上游变化 → 实际调用点”的完整映射（未列出的 API 本仓库未使用）。

| 上游变化 | 受影响调用点 | 处理 |
|---|---|---|
| `ui.Content` 结构新增字段（本仓库补丁引入 `gpuFailure/gpuPresent`） | `center_window.go:48` `ui.HardwareContent(...)` → `ui/hardware_content.go` → `ui/hardwareAPI` | 补丁锚点按 v0.11.1 源码重写，行为不变 |
| `windowHost` 新增 `gpuErr/gpuFailed`、帧路径重排 | `ui/window.go`（补丁目标） | 锚点重写；`attachParked` 为 v0.11.1 新增，补丁改为先取停泊渲染器 |
| `mygo.WindowOptions` | `center_window.go:58`、`cmd/design-preview/main.go:55`、`cmd/overview-profile/main_windows.go:163` | 字段未删未改，编译通过 |
| `mygo.NewWindow` / `App.WhenReady` / `RunOnMain` / `Quit` / `Run` | `center_window.go:77,102,143`；`main.go:95,100,127,134,143,149,171`；两个 cmd | 签名不变 |
| `ui.NewTester` | `ui/verification.go:117`、`ui/verification_design.go:44,56,83,112` 及各 `*_test.go` | 签名不变；但 v0.11 起 Tester 使用独立 `text.System`，见 §5.6 |
| `ui.RegisterFont`（内存字体） | `ui/font_file_windows.go:44`（回退路径）、`ui/font_file_other.go:15` | 签名不变 |
| 新增 `text.System.RegisterFontFile`（本仓库补丁提供） | `ui/font_file_directwrite_windows.go:25` | 补丁实现随 v0.11.1 的 app-font 机制重写，见 §5.6 |
| `Element.AutoFocus` | `ui/palette.go:59` | 无参调用，不变 |
| 变换下文本栅格化 | `ui/desktop_apple.go:156` `.Scale(scale, scale)` 的组件预览 | 不改；输出更锐利，见 §6.5 |
| `device.New` / 新增 `device.Acquire` | `internal/windows/compositor.go:112`（上游）、`ui/window.go`（补丁） | 两处都补上“硬件-only 时禁止 WARP”，见 §5.2/§5.3 |

## 3. 改动文件（3 个）

| 文件 | 改动 |
|---|---|
| `go.mod` | `github.com/egoist/mygo v0.9.0` → `v0.11.1`（唯一一行） |
| `go.sum` | 仅两条 mygo 校验和替换 |
| `cmd/mygo-patch/main.go` | `moduleVersion` → `v0.11.1`；按 v0.11.1 源码重写全部补丁锚点；新增 3 处补丁（shared.go、字体文件 app-font 重放、weight 轴钉住）；删除已过时的 layout.go `fontsChanged` 补丁 |

新增文档：本文件 `Go/settings-center/MYGO-UPGRADE.md`。

## 4. 补丁机制说明（为什么改这里而不是改业务代码）

`cmd/mygo-patch` 把 module cache 里的 MyGo 源码复制到临时目录，用**精确字符串锚点**逐条替换，每处锚点必须唯一命中，否则工具报错退出；随后生成带 `replace` 的备用 `.mod/.sum`。CI（`.github/workflows/windows-release.yml`）和 `build.cmd` 都用 `-modfile` + `-tags=dotisle_mygo_fontfile` 构建。

好处：仓库业务代码对上游 API 的依赖保持“标准用法”，MyGo 的内部改动（硬件-only、字体文件、空闲纹理回收）继续以补丁形式隔离，升级时只需维护补丁锚点。本次升级因此**没有改一行业务代码**。

## 5. 每个补丁的改动与理由

### 5.1 `internal/gpu/d3d11/device/device.go`（保留，锚点重写）

v0.9.0 起就有的 `hardwareOnly atomic.Bool` + `RequireHardware()`：`New()` 在硬件-only 模式下只请求 hardware 驱动类型，不把 WARP 作为回退。v0.11.1 的 `New()` 文本未变，仅把补丁里的缩进从空格改为制表符（`go/format` 会统一，但锚点按原文匹配）。

### 5.2 `internal/gpu/d3d11/device/shared.go`（v0.11.1 新增文件，新补丁）

v0.11.1 引入共享设备池：

```go
func Acquire() (*Lease, error) {
	if d, err := AcquireOnGPU(); err == nil { return d, nil }
	return AcquireWARP()
}
```

`internal/windows/compositor.go:112`（原生标题栏/亚克力合成）走这条路径。若不补丁，GPU 不可用时合成器会**静默改用 WARP**，破坏“绝不 CPU 渲染”的既有策略。补丁：

```go
} else if hardwareOnly.Load() {
	return nil, err
}
```

即硬件-only 时把 GPU 失败原样上抛，由既有 `hardwareFailure` 弹窗关闭控制中心。

### 5.3 `ui/window.go`（保留，锚点按 v0.11.1 重排）

与 v0.9.0 相同的语义：`Content` 增加 `gpuFailure/gpuPresent`；`windowHost` 记录 `gpuErr/gpuFailed`；GPU 失败后不再出帧、不再软件光栅化、不再重试；`RequireHardwareRendering` 同时关闭 `MYGO_GPU=0` 旁路并拒绝 software 渲染器；present 观察者用于帧率。

v0.11.1 的差异：窗口新增“停泊渲染器”（`attachParked`）复用一个已释放的 GPU 渲染器。补丁相应改为：

```go
r := h.attachParked(n)
if r == nil { r, err = newGPU(n) }
```

这样保留上游复用逻辑，同时仍对 software 渲染器做拒绝。

### 5.4 `internal/gpu/transform.go`（保留）

`idleMaskBytes` 32 MiB → 2 MiB，限制旧裁剪蒙版的常驻内存。

### 5.5 `internal/gpu/d3d11/d3d11.go`（保留，锚点按 v0.11.1 重排）

`SetPresentObserver` + `trimIdleTextures()`（6 MiB 上限，只清上一帧之前的纹理/画布，不动当前场景、DXGI 缓冲、图集与共享视频帧）。v0.11.1 的 `present` 路径文本有变，锚点已按新源码定位到 `sweepEvery` 判断之前。

### 5.6 `internal/text/dwrite_windows.go` + `internal/text/layout.go`（重写，含一处新补丁）

**背景（v0.11 的真实回归）**：v0.11 起 `ui.Tester` 用独立的 `text.System`（`text.New()`），只接收通过 `RegisterAppFont`（内存数据）注册的字体；`RegisterFontFile`（文件路径）只写进 `Shared()`。于是 `TestShell60ResolvedFontWeightsDistinct` 在 v0.11.1 上失败：

```
Noto Sans SC weight 500 ink 1863 is not heavier than 400 ink 1863: [1863 1863 3555 3555]
```

诊断对照（同一 Noto Sans SC 文件）：

```
内存注册 -> [462 770 928 1686 2193 2484 2883 3170 3475]
文件注册 -> [1148 1148 1148 1863 1863 3555 3555 3555 3555]   ← 字重塌缩
```

**修复**：把文件路径注册纳入 app-font 机制。

- `System.RegisterFontFile`：登记到 `appFonts`（新增 `appFontData.path` 字段），并调用 `fontsChanged()`。
- 新增 `(e *dwrite) registerFileAt(path, family)`：每个引擎各自 `CreateFontFileReference` 打开文件引用（仍然**不复制字体数据**，保持“文件常驻、按路径引用”的初衷）。
- `takeAppFonts()`：遇到 `path != ""` 的条目走 `registerFileAt`，让每个新建的 `text.System`（包括 Tester）都能看到该字体。
- 原 `register` 的主体抽成 `registerFile`，内存路径行为不变。

修复后两种注册方式输出完全一致，且与 v0.9.0 逐值相同（见 §6.6）。

同时删除了 v0.9.0 时代的 `internal/text/layout.go` `fontsChanged` 补丁——v0.11.1 已内置该方法，旧锚点会命中两次导致工具报错。

### 5.7 `internal/text/dwrite_windows.go`：钉住 weight 轴实例化（**本次唯一的行为取舍**）

v0.11.0 的 #2137 让 `face()` 在“命名实例里没有该字重、但 weight 轴覆盖该值”时，用 `IDWriteFontResource::CreateFontFace` 生成一个可变字体实例，再由 `weightAxes()` 给对应 rune 设置轴值。

对控制中心而言这**改变了现有视觉输出**：55 张 6.0 截图中 26 张出现差异（例如 `C-quota-long-names` 有 4722 个像素不同，其中 1295 个通道差 >120；`B-overview-light` 等全部文本行都有亚像素级变化）。

本任务硬约束是“各主题现行输出不变”。因此补丁把 `face()` 恢复为 v0.9 的行为：

```go
f.face = e.matchFace(e.collection(custom), family, weight, italic)
// DotIsle: 按命名实例匹配字重，不实例化可变字体的 weight 轴（#2137）。
```

`weightAxes()` 因为拿不到 `dwFace.axis == true` 的面，自然不会给任何 rune 设轴值，布局 run 保持原样。验证结果：55 张截图只剩 1 张差异，且该差异来自 §5.8 的“锐利文本”，不是字重（见 §6.5）。

**代价与风险**（已如实列出）：

- 可变字体上不在命名实例中的字重（如 Segoe UI Variable 的 350/650）会回落到最接近的命名实例，而不是精确轴值。这与 v0.9.0 完全一致，是“保持现状”的必然结果。
- 未来若要启用该能力，只需删掉这一条补丁；但必须先重新验收全部主题截图与 `shell60_typography_test.go`。

### 5.8 未改但会带来视觉改善的上游变化：变换下的文本按显示尺寸栅格化

#1846 让 `Scale()/AnimatePose()/Transition` 下的文本按屏幕显示尺寸重新栅格化。组件预览 `ui/desktop_apple.go:156` 用 `.Scale(scale, scale)`，因此 6.0 截图 `W-widgets-appfolder.png` 的“应用文件夹”标签像素有 572 个不同（bbox 403,416–461,429，最大通道差 122）。放大对照可见 v0.11.1 的笔画更锐利、边缘更干净，不是颜色/调色板变化（该图前 8 种主色完全一致）。

这是上游的明确改进，且只影响“被缩放的预览”，不影响实机桌面组件（实机组件不经过这个缩放容器）。因此**不关闭**，仅记录。

## 6. 验证结果（真实输出）

环境：Windows 11 22631，Go 1.27.4，`-modfile` 指向 v0.11.1 补丁副本，`-tags=dotisle_mygo_fontfile`。

### 6.1 构建与静态检查

```
$ go build ./...
（无输出，退出 0）

$ go vet -modfile=... -tags=dotisle_mygo_fontfile ./...
VET_OK

$ go build -modfile=... -tags=dotisle_mygo_fontfile ./...
BUILD_OK

$ gofmt -l .
（无输出）
```

`build.cmd` 的 `-H=windowsgui -trimpath -ldflags "-s -w"` 生产构建同样成功（见 §6.3 的二进制）。

### 6.2 全量测试

```
$ go test -modfile=... -tags=dotisle_mygo_fontfile -count=1 -timeout=180s ./...
ok  	dotisle/settings/consent	0.046s
ok  	dotisle/settings/island	0.680s
ok  	dotisle/settings/lyrics	0.208s
ok  	dotisle/settings/mailbox	0.102s
ok  	dotisle/settings/prefs	0.063s
ok  	dotisle/settings/ui	27.208s
（其余包 no test files）
```

```
$ go test -modfile=... -count=1 -timeout=60s github.com/egoist/mygo/ui -run TestDotIsleHardwareOnly
ok  	github.com/egoist/mygo/ui	5.736s
```

字重专项：

```
--- PASS: TestShell60ResolvedFontWeightsDistinct (0.05s)
--- PASS: TestShell60SegoeUIVariableAndClamps (0.02s)
```

### 6.3 控制中心实机冒烟（真实窗口 + 真实命名管道）

做法：用一个 Python 假岛进程实现 `\\.\pipe\LyricIsland.Settings.test.smoke.<pid>`（与 Rust 同一 newline-JSON 协议），依次下发 `pendingPage`，用 Win32 枚举真实窗口，最后让假岛报告的进程退出，使泵发出 `Exited`，应用以 0 退出。

v0.11.1（本次产物）：

```json
{"window": {"class": "MyGoWindow", "width": 1824, "height": 1137, "dpi": 144}, "exitCode": 0}
pages [1, 7, 8, 9, 11, 12]
```

v0.9.0（升级前基线，同一脚本、同一机器）：

```json
{"window": {"class": "MyGoWindow", "width": 1824, "height": 1137, "dpi": 144}, "exitCode": 0}
pages [1, 7, 8, 9, 11, 12]
```

页面号：7=概览、8=灵动岛、9=专注与待办、1=桌面组件（`pendingPage=widgets` 路由到旧 PageWidgets）、11=邮箱验证、12=喝水提醒。`ui-trace.txt` 里每条路由都有 `frame w=1216 h=758 page=...`，说明六页都真实构建并出帧。

**关于 2192×1332 基线**：本机 dpi 144 下，v0.9.0 与 v0.11.1 的 `GetWindowRect` 都是 **1824×1137**（= 1216×758 DIP × 1.5）。spec 里的字面值 2192×1332 在本机无法复现，且 v0.9.0 也复现不出来，因此我按“同版本对照”给出结论：**窗口类名与几何在升级前后完全一致，未发生静默变化**。若 2192×1332 来自另一台机器/另一缩放比例，需要在那台机器上复核。

另外 `--check-renderer-build` 输出 `DOTISLE_HARDWARE_RENDERER=1`，说明生产硬件渲染补丁已生效。

### 6.4 打包态路由验收（114 条）

用真实产物跑 `LyricIsland.Center.exe --verify <dir>`：

```
$ ./LyricIsland.Center.exe --verify .../verify-out
EXIT=0
{"desktop": "C ABI 1", "frontend": "go", "success": true}
```

v0.9.0 与 v0.11.1 各产出 114 张路由截图（含全部页面 × 明暗、全部设置标签、6.0 四条路由、动效曲线编辑器）。逐像素比对：

```
routes 114 differing 0
```

即打包态所有路由的画面**逐像素一致**。

### 6.5 6.0 设计截图（55 张）

```
total 55  differing 1
W-widgets-appfolder.png 572
```

54 张逐像素一致；唯一差异是 §5.8 的“缩放文本更锐利”。主色统计（前 8 色）在差异图中完全一致，排除调色板变化。两次独立运行之间截图 0 差异，排除随机性。

### 6.6 字重输出（Noto Sans SC，48px，9 档）

| 字重 | v0.9.0 墨量 | v0.11.1（本次） |
|---|---|---|
| 100 | 462 | 462 |
| 200 | 770 | 770 |
| 300 | 928 | 928 |
| 400 | 1686 | 1686 |
| 500 | 2193 | 2193 |
| 600 | 2484 | 2484 |
| 700 | 2883 | 2883 |
| 800 | 3170 | 3170 |
| 900 | 3475 | 3475 |

内存注册与文件注册两条路径现在输出完全相同（修复前文件注册为 `[1148 1148 1148 1863 1863 3555 3555 3555 3555]`）。

### 6.7 硬约束逐条核对

| 约束 | 结论 | 证据 |
|---|---|---|
| 六个页面与全部现有交互（含设置写后重读） | 保持 | 六页冒烟出帧；`ui` 包 27.2s 全绿，含 `TestIslandApply60*`（写入后回读、原生快照优先、失败回滚）、`TestSettingsRoutesAreUniqueAndReachable`、`TestRepeatedPendingPageAfterAcknowledgement` |
| MIN_FONT_SIZE=12 / CJK_MAX_WEIGHT=600 | 保持 | `themes/tokens.go:65-66` 未动；`ui/shell60.go:482-495` 未动；`TestShell60SegoeUIVariableAndClamps` 通过 |
| 中性/pastel/明暗/高对比/LightField/Lumen 现行输出 | 保持 | 114 条路由逐像素一致；55 张 6.0 截图 54 张一致，1 张为锐利文本（非配色）；`TestPastelIsOptInAndKeepsReadablePairs`、`TestLightFieldRendersHorizonAurora`、`TestDefaultPaletteIsIndependent` 通过 |
| 四条跨语言边界一字不动 | 保持 | `git diff HEAD -- Go/settings-center/{island,desktop,themes,mailbox}` 输出为空 |
| MyGoWindow 类名与冒烟基线 | 保持 | 两版本冒烟均为 `MyGoWindow`、1824×1137@144、六页、退出 0 |
| 不碰 `build-out.log` | 满足 | 该文件在本工作区不存在，`git status` 无此项 |

## 7. 未验证项与风险

**未验（实机/需要人工或专用环境）**：

- DWM Mica 亚克力模糊的实际观感（只确认窗口能起、硬件渲染未回退）。
- 物理拖拽、窗口动画、系统任务栏交互。
- 系统 DPI 切换、音量、剪贴板。
- 真机 GPU 设备丢失后的弹窗流程（`TestDotIsleHardwareOnly` 只覆盖逻辑分支）。
- 2192×1332 字面基线（见 §6.3，本机两版本都是 1824×1137）。

**风险项**：

1. **weight 轴钉住（§5.7）**：这是唯一主动关闭上游新能力的地方。若上游后续修复了它与文件路径注册的交互，仍建议保持关闭，直到主题截图重新验收。若将来要启用，必须重跑 §6.5 与 `shell60_typography_test.go`。
2. **`device.Acquire` 补丁（§5.2）**：v0.11.1 新增的共享设备池被原生合成器使用；补丁只影响“硬件-only 已启用且 GPU 获取失败”的分支，其余路径不受影响。若上游重构该函数，补丁会因锚点不唯一而让构建失败（这是有意的失败，不会静默降级）。
3. **`attachParked` 组合（§5.3）**：v0.11.1 的渲染器复用与硬件-only 拒绝软件渲染器的组合只在 `TestDotIsleHardwareOnly` 里覆盖（含“设备丢失后不得回落 WARP”子测试），实机设备丢失未验。
4. **`ui.Tester` 字体机制变化（§5.6）**：这是 v0.11 的真实行为变化，任何未来新增的“按路径注册字体”都必须走 app-font 重放，否则测试窗口看不到字体。

## 8. 回滚

三个文件均可独立回滚：`go.mod`/`go.sum` 退回 v0.9.0，`cmd/mygo-patch/main.go` 退回 HEAD 版本即可恢复 v0.9.0 构建。补丁工具会在版本不匹配时直接报错（`MyGo patch requires ... v0.11.1, got v0.9.0`），不会产生“半升级”的构建产物。
