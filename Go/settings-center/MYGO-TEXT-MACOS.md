# 控制中心文字渲染调向 macOS 观感（方案 A）

日期：2026-12-03　模块：`dotisle/settings`（Go 1.27.3）　工作区：`Go/settings-center/`
MyGo：`github.com/egoist/mygo v0.11.1`（私有补丁，`-modfile` 指向临时副本）

## 0. 一句话结论

不新开渲染路径。只通过 `cmd/mygo-patch` 的补丁表给 MyGo 的 `scene.TextParams` 加一个
`Boost` 字段，把所有计算 `boost` 的 5 个调用点改成读它，再在 `dwrite.settings()` 末尾注入
一份 macOS 倾向的预设（gamma 2.2 / 覆盖度增强 / 关闭 ClearType 子像素）。
灰度抗锯齿与 gamma 校正覆盖度**确实生效**，笔画加粗是**覆盖度近似**（不是轮廓级 embolden），
字体/字距/光学尺寸/亚像素定位**做不到**，文档里逐条写明。

## 1. 动机

DotIsle 控制中心的文字此前完全使用 DirectWrite 的系统渲染参数：

- ClearType 三通道子像素（`e.clearType == true` 时 MyGo 用 `IDWriteGlyphRunAnalysis` 的
  3×1 ClearType 纹理，`internal/text/dwrite_windows.go` 的 `subpixels()`）；
- 系统 gamma / grayscale enhanced contrast（`IDWriteRenderingParams` 读到的值）；
- 整数像素的 glyph 定位（`math.Round`）。

macOS 的文字观感差别主要来自四点：**灰度抗锯齿（无子像素彩边）**、**更重的笔画
（stem darkening）**、**gamma 校正后的覆盖度**、以及系统字体/字距/光学尺寸。
MyGo 内部已有完整的 `TextCoverage` gamma/contrast 管线（`internal/scene/scene.go`），
所以只需要把参数换成 macOS 倾向，并补一个"全局覆盖度增强"旋钮。

## 2. 四个 macOS 特征逐条对照

| macOS 特征 | 本方案怎么处理 | 能做到吗 |
|---|---|---|
| 灰度抗锯齿，无 ClearType 子像素彩边 | `e.clearType = false`，`positions()` 退回非子像素路径，`glyph()` 走 `e.alpha()` 而非 `e.subpixels()` | **能做到**。像素统计见 §5，`\|R−B\|>20` 的彩边像素占比从 5.4% 降到 3.6%（剩余部分是图标/封面图等非文字彩色内容）。 |
| gamma 校正后的覆盖度 | 复用 MyGo 自带 `scene.TextCoverage` / `scene.GammaRatios`，把 gamma 设为 2.2 | **能做到**。用的是上游同一套 Direct2D alpha 校正表，只是取 gamma=2.2 的档位。 |
| 笔画加粗（stem darkening） | `TextParams.Boost`，直接加到 `TextCoverage` 的 `boost` 参数（与颜色无关的平铺增强） | **近似做到**。这是覆盖度曲线增强，**不是轮廓级 embolden**，与 Rust 侧 `FontEmbolden`（真正的字形加粗）**不是一回事**。不会改变字形宽度/advance，只在边缘提高不透明度。 |
| 字体 / 字距 / optical size（SF Pro 光学尺寸、tracking） | 无 | **做不到**。MyGo 用系统字体（Segoe UI Variable / Segoe UI），没有 SF Pro 的光学尺寸轴，也不改 tracking。不声称。 |
| 真正的亚像素定位 | 无 | **做不到**。MyGo 的 glyph 定位是 `math.Round` 的整数像素，不引入分数像素相位。不声称。 |

## 3. 每个参数的作用

`scene.TextParams` 新增字段（DotIsle 补丁扩展，**不是上游 API**）：

```go
// Boost adds a flat amount of contrast to every mask glyph's coverage,
// whatever its color, on top of Contrast ... DotIsle's patch extension,
// not upstream MyGo API: it approximates macOS's stem darkening.
Boost float32
```

进入 `TextCoverage(a, c, contrast, boost, g)` 后：

```go
k := contrast*min(max(3-4*(0.30*c[0]+0.59*c[1]+0.11*c[2]), 0), 1) + boost
a  = a * (k + 1) / (a*k + 1)              // 对比度/覆盖度增强
```

- `Contrast`（`SubpixelContrast` 同理）：**与颜色相关**，越暗的字越强，是 DirectWrite 的
  grayscale enhanced contrast。
- `Boost`：**与颜色无关**的平铺增强，加在 `Contrast` 项之上。`0` 时完全等于原行为。
  Thin 字体（Courier 等）仍额外叠加 `scene.ThinBoost = 0.5`，保持上游语义。
- `GammaRatios`：Direct2D 的 alpha gamma 校正系数表，`GammaRatios(2.2)` 取最高档。

`Boost` 加字段是安全的：上游所有 `TextParams` 用法都是 keyed literal（`scene.TextParams{GammaRatios: …, Contrast: …}`），
已确认 `internal/scene/text_test.go`、`internal/gpu/gputest/*.go` 等均为 keyed，无需改。

## 4. 四个环境变量

在 `dwrite.settings()` 内读取一次（有 `settingsRead` 缓存，之后不再读环境）：

| 变量 | 默认 | 取值范围 | 说明 |
|---|---|---|---|
| `DOTISLE_TEXT_MACOS` | 开启 | `0` / `false` / `off` 关闭 | 关闭后**完全恢复系统原参数**，与未打补丁时逐像素一致（见 §5.4）。 |
| `DOTISLE_TEXT_GAMMA` | `2.2` | clamp 到 `1.0–2.2` | 传给 `scene.GammaRatios`。 |
| `DOTISLE_TEXT_CONTRAST` | 系统读到的 `gray` | clamp 到 `0–1` | 覆盖 grayscale enhanced contrast。 |
| `DOTISLE_TEXT_BOOST` | `0.25` | clamp 到 `0–0.5` | 覆盖 `TextParams.Boost`。 |
| `DOTISLE_TEXT_GRIDFIT` | `none` | `none` / `default` | `none` 关闭 DirectWrite 网格适配（hinting），按 macOS 方式绘制无 hinting 字形；`default` 恢复系统推荐值。 |

实现落在生成文件 `internal/text/dotisle_text_windows.go`（`dotisleMacOSText` /
`dotisleTextGamma` / `dotisleTextContrast` / `dotisleTextBoost` / `dotisleTextGridFit` /
`dotisleEnvFloat`）。
`dwrite_windows.go` 本身**没有** import `os`，所以没有改它的 import 块；环境变量读取全部
放在新的同包文件里，由它自己 import `os` / `strconv` / `strings`，互不影响。

## 5. 验证结果

环境：Windows 11 Pro 10.0.22631，Go 1.27.4，`build.cmd` 全绿。
所有截图都是 `ui.Tester` 的**离屏 MyGo 软件渲染**（生产 `App.View` + 标注 fixture），
**不是** 原生 HWND 截图，也不是硬件 D3D 截图。

### 5.1 `BUILD_AND_TESTS`

```
$ cmd //c "…\Go\settings-center\build.cmd"
=== gofmt check ===
=== Prepare native MyGo renderer ===
=== go vet ===
=== go build ===
=== go test all packages ===
?   	dotisle/settings	[no test files]
…
ok  	dotisle/settings/consent	0.046s
ok  	dotisle/settings/island	0.678s
ok  	dotisle/settings/lyrics	0.221s
ok  	dotisle/settings/mailbox	0.100s
ok  	dotisle/settings/prefs	0.057s
ok  	dotisle/settings/ui	31.350s
=== MyGo hardware-only regression ===
ok  	github.com/egoist/mygo/ui	0.101s
BUILD_AND_TESTS=PASS
```

### 5.2 A/B 截图矩阵

复用 `TestShell60Captures`（`DOTISLE_DESIGN_CAPTURE_60=<dir>`），每组 27 张（六个页面族 +
亮/暗主题 + 各边界状态：overview / focus / island / quota / mail / hydration / sedentary /
settings / widgets）。

| 分组 | 环境 | 张数 |
|---|---|---|
| `baseline` | `DOTISLE_TEXT_MACOS=0` | 27 |
| `macos-g22-b000` | 预设，`DOTISLE_TEXT_BOOST=0`（仅隔离 ClearType/gamma） | 27 |
| `macos-g22-b025` | 默认预设（gamma 2.2，boost 0.25） | 27 |
| `macos-g22-b050` | gamma 2.2，boost 0.5 | 27 |

目录（绝对路径）：
`C:\Users\miku\orca\workspaces\source\kokanee\Go\settings-center\text-macos-ab\`
文件名带分组前缀，四组同目录：`baseline__<name>.png`、`macos-g22-b000__<name>.png`、
`macos-g22-b025__<name>.png`、`macos-g22-b050__<name>.png`（同名 `.texts.json` 为文字清单）。

关键图片：
- `…\text-macos-ab\baseline__B-overview-light.png`
- `…\text-macos-ab\macos-g22-b025__B-overview-light.png`
- `…\text-macos-ab\macos-g22-b050__B-overview-light.png`
- `…\text-macos-ab\baseline__C-quota-dark.png` / `…\macos-g22-b025__C-quota-dark.png`

### 5.3 放大局部对比（3 倍 NEAREST，左→右 = baseline | b025 | b050）

| 场景 | 文件（绝对路径） |
|---|---|
| 14px 中文正文（周杰伦 · Spotify） | `…\text-macos-ab\zoom\compare__14px-body.png` |
| 15px 卡片标题（今日用机时长） | `…\text-macos-ab\zoom\compare__heading15px.png` |
| 20px+ 大数字（4h 28m） | `…\text-macos-ab\zoom\compare__big-number.png` |
| 12px 小字（00:00 至 23:00 活跃与专注分布） | `…\text-macos-ab\zoom\compare__12px-small.png` |
| boost 阶梯（0 / 0.25 / 0.5）竖排 | `…\text-macos-ab\zoom\boost-ladder__heading.png`、`…\zoom\boost-ladder__12px.png` |

肉眼看得出：baseline 有橙/蓝彩边，b025/b050 干净；b050 的笔画明显比 b025 更实。

### 5.4 逐像素统计（证明差异真实存在）

全图 `|R−B|>20` 的彩边像素占比（整组 27 张均值 / 最小 / 最大）：

| 分组 | 均值 | 最小 | 最大 |
|---|---|---|---|
| baseline | 5.375% | 2.063% | 13.694% |
| macos-g22-b000 | 3.586% | 0.796% | 12.102% |
| macos-g22-b025 | 3.587% | 0.796% | 12.101% |
| macos-g22-b050 | 3.588% | 0.796% | 12.120% |

> 彩边占比降了约 1/3，但没归零：剩余部分是封面图、图标、彩色徽标等非文字像素。只看文字
> 裁剪区（light overview）时，`mean|R−B|` 从 **9.029 → 0.603**（b025），baseline 的
> `max|R−B|=168`，预设后 `max=11`——子像素彩边基本消失。

与 baseline 的差异像素（`B-overview-light.png`）：

| 对比 | 差异像素 | 占比 | 平均通道差 |
|---|---|---|---|
| baseline → b000（仅关 ClearType + gamma） | 33 817 | 3.67% | 66.3 |
| b000 → b025（Boost 0→0.25） | 25 063 | 2.72% | 9.5 |
| b025 → b050（Boost 0.25→0.5） | 24 863 | 2.70% | 8.6 |

**证明环境变量真的生效**：`DOTISLE_TEXT_MACOS=false` 与 baseline 逐像素差 **0.0000%**；
`DOTISLE_TEXT_CONTRAST=0.5` 与默认预设差 **2.662%**。

**Boost 的加粗量**（light overview 文字裁剪区，inkMass = Σ(255−lum)）：

| 场景 | baseline | b000 | b025 | b050 |
|---|---|---|---|---|
| 14px 正文 | 0.00% | +2.35% | **+5.02%** | +7.60% |
| 15px 标题 | 0.00% | +1.24% | **+3.41%** | +5.44% |
| 12px 小字 | 0.00% | +8.73% | **+11.86%** | +15.13% |

暗色主题（浅字压深底，系统 contrast 对浅色几乎不起作用，正好体现 Boost 的"与颜色无关"）：

| 页面 | baseline | b000 | b025 | b050 |
|---|---|---|---|---|
| C-quota-dark inkMass | 0.00% | +3.97% | **+6.17%** | +7.89% |
| B-overview-dark | 0.00% | +3.33% | **+5.12%** | +6.52% |
| E-island-dark | 0.00% | +3.75% | **+5.58%** | +7.00% |

小字加粗最明显（+11.86%），这正符合 macOS 在小字号上"更重"的观感。

### 5.5 DPI 120 / 144 / 192

`ui.Tester.SetScale` 可用，所以**做了**。新增 gated 测试
`ui/capture_text_macos_test.go`（`DOTISLE_TEXT_MACOS_DPI=<dir>`、
`DOTISLE_TEXT_MACOS_DPI_GROUP=<name>`），在 overview 页以 scale 1.25 / 1.5 / 2 渲染：

| 档位 | 输出尺寸 | 彩边 base→macos | 与 baseline 差异像素 |
|---|---|---|---|
| dpi120（1.25） | 1520×948 | 5.27% → 3.41% | 3.17% |
| dpi144（1.5） | 1824×1137 | 5.05% → 3.39% | 2.81% |
| dpi192（2.0） | 2432×1516 | 4.62% → 3.36% | 2.13% |

目录：`…\text-macos-ab\dpi\`，文件名 `baseline__overview-dpi{120,144,192}.png`、
`macos-g22-b025__overview-dpi{120,144,192}.png`。

### 5.6 默认值最终推荐

**推荐 `boost = 0.25`（保持默认）。**

理由：
1. 在正文/标题上 b025 已带来 +3.4%～+5.0% 的墨量提升，肉眼与 baseline 的"变实"差异清晰，
   同时没有把 12px 小字推到 +15% 那种偏糊的"加粗感"（b050 在 12px 上是 +15.13%）。
2. 暗色主题 b025 是 +5%～+6%，b050 是 +6.5%～+7.9%；后者在细体小字上开始出现笔画粘连风险。
3. b050 相对 b025 的整体差异只有约 8.6/通道（约 2.7% 像素），观感增益递减，但过粗风险上升。
4. 0.25 保留了"想要更重可以调到 0.5"的空间，且与 macOS 的轻微 stem darkening 量级更接近。

不建议低于 0.15（几乎看不出），不建议默认 0.5（小字过重）。可用 `DOTISLE_TEXT_BOOST` 现场调。

### 5.7 网格适配（hinting）A/B：默认关 hinting

主人反馈控制中心文字仍有锯齿感。此前预设只关了 ClearType，DirectWrite 仍按推荐的
`DWRITE_GRID_FIT_MODE_DEFAULT` 做 full hinting，小字号笔画被吸附到整像素网格，横竖粗细不均。
本轮把 glyph 的 grid fit 默认改为 `DWRITE_GRID_FIT_MODE_NO_GRID_FIT`（macOS 就是无 hinting 渲染）。

A/B 目录：`…\text-macos-ab\gridfit\`
- `hinted/`（`DOTISLE_TEXT_GRIDFIT=default`，即上一版）
- `unhinted/`（默认）
- `cmp-12px-small.png` / `cmp-14px-body.png` / `cmp-15px-heading.png` / `cmp-nav-13px.png`：
  左 hinted / 右 unhinted，5× NEAREST 放大

墨量统计（light overview，ink = Σ(255−luma)/像素）：

| 区域 | hinted | unhinted | Δ |
|---|---|---|---|
| 14px 正文 | 14.73 | 14.76 | +0.18% |
| 15px 标题 | 16.12 | 16.12 | +0.01% |
| 12px 小字 | 18.10 | 18.34 | +1.32% |
| 导航 13px | 27.75 | 27.75 | +0.01% |

页面级差异像素（阈值 >12/通道）：0.55%（light）/ 0.53%（dark）/ 0.60%（quota-dark），
平均通道差 0.16–0.17。也就是说这次改动**几乎不改墨量**，只改边缘：笔画更均匀、边缘更软，
不是靠加粗掩盖锯齿。

代价：无 hinting 的小字在 100% 缩放下会略软（macOS 本身就是这个取向）。想要旧的锐利感时
`DOTISLE_TEXT_GRIDFIT=default` 一键回退。

### 5.8 2× 超采样字形（补上 DirectWrite 8-bit 位图的精度短板）

前面的改动只调覆盖度曲线和 hinting，不改 DirectWrite 交回来的位图本身：`CreateAlphaTexture`
给的是 8-bit 覆盖率，一个小字号的软边缘常常只有 3–4 个灰阶可用，曲线仍然会呈阶梯状。
Vello 那边是解析式 AA，边缘覆盖率是连续的浮点值——这是"渲染不如灵动岛优秀"的最后一段差距。

本轮在 `glyph()` 里加了超采样：**按 2 倍字号向 DirectWrite 要 alpha 位图，再按 2×2 箱式
降采样回目标尺寸**。等效覆盖率精度 ×4（2×2 平均后每个像素有 4 倍的信息量），边缘灰阶明显变多。

实现要点（`cmd/mygo-patch/main.go` 的 `glyph()` 替换）：
- 只在 `dotisleMacOSText()` 且**非 subpixel、非彩色字形**时启用；ClearType / emoji 走原路径。
- `fontEmSize`、`dx`、以及 `e.mode(f, scale*super)` 的 DPI 全部乘 `super`，所以 DirectWrite
  仍按"2 倍字号、2 倍 DPI"推荐渲染模式，几何完全对齐，不会变形。
- `dotisleDownsample2()` 按 1× 网格对齐的 2×2 块平均，`left/top` 折回 1× 像素坐标。
- 环境变量 `DOTISLE_TEXT_SUPERSAMPLE`：默认 `2`；设 `0`/`1`/`false`/`off` 回退到 1×（旧行为逐字节一致）。

A/B 目录：`…\text-super\`
- `ss1/`（`DOTISLE_TEXT_SUPERSAMPLE=1`，27 个视图 PNG + texts.json + coverage60.json）
- `ss2/`（默认 2×，同一套）
- `ab-nav-13px.png` / `ab-card-title-15px.png` / `ab-todo-row-13px.png` / `ab-bignum-32px.png` /
  `ab-meta-11px.png`：上 1× / 下 2×，NEAREST 放大，标注在图内。

逐像素统计（1× vs 2×）：

| 指标 | 1× | 2× |
|---|---|---|
| B-overview-light 平均通道差 / 最大差 | — | 0.433 / 199 |
| B-overview-light 变化像素（任一分量 >12） | — | 1.46% |
| B-overview-dark 平均差 / 变化像素 | — | 0.384 / 1.00% |
| D-focus-light 平均差 / 变化像素 | — | 0.296 / 1.00% |
| C-quota-light 平均差 / 变化像素 | — | 0.397 / 1.36% |
| E-island-dual 平均差 / 变化像素 | — | 0.427 / 1.44% |
| S-settings-general 平均差 / 变化像素 | — | 0.363 / 1.25% |
| 墨量（×1e6，B-overview-light） | 14.927 | 15.021 |
| 墨量（×1e6，B-overview-dark） | 10.510 | 10.598 |
| 墨量（×1e6，D-focus-light） | 9.490 | 9.531 |
| 墨量（×1e6，C-quota-light） | 9.500 | 9.578 |
| 墨量（×1e6，E-island-dual） | 30.970 | 31.025 |
| 墨量（×1e6，S-settings-general） | 8.616 | 8.672 |
| todo 文字块不同灰阶数 | 40 | 45 |
| clock 数字块不同灰阶数 | 32 | 37 |
| 导航块不同灰阶数 | 31 | 32 |
| 覆盖率熵（overview / todo / nav） | 2.0164 / 1.4100 / 1.2595 | 2.0287 / 1.4229 / 1.2701 |
| "4h 28m" 强边(>0.55) / 软边(0.15–0.55) / 墨量 | 448 / 771 / 926.5 | 447 / 698 / 955.1 |

读法：墨量只涨 0.5–0.8%，软边像素反而减少（说明边缘从"糊成一片"变成"更干净的过渡"），
灰阶数与熵一致上升。视觉上 CJK 笔画（整理季度复盘 PPT、取快递）的台阶感明显减轻，
大数字 "4h 28m" 的圆弧更顺。**不是靠加粗骗观感。**

代价：字形缓存内存约 ×4（每字形 4 倍像素），首屏排版略慢（多一次 2× 光栅化 + 降采样）。
实际观感是"更细腻"，不是"更锐利"——如果主人想要旧观感，`DOTISLE_TEXT_SUPERSAMPLE=1` 一键回退。

## 6. 做不到 / 不声称

1. **字体、字距、optical size**：MyGo 用系统字体，没有 SF Pro 的光学尺寸与 tracking。做不到。
2. **真正的亚像素定位**：MyGo glyph 定位是整数像素（`math.Round`）。做不到。
3. **轮廓级 embolden**：`Boost` 只改覆盖度曲线，不改轮廓、不改 advance。与 Rust 侧
   `FontEmbolden` 不是一回事，不要混称。
4. **硬件 D3D / 原生窗口截图**：本报告的 A/B 全部是离屏软件渲染。硬件路径（`internal/gpu`）
   的 boost 传参已同步改成读 `TextParams.Boost`（`gpu.go` 两处、`classes.hlsl`/`shader.hlsl`
   的 `textCoverage` 签名不变），但没有单独做硬件截图证据。若需要，需实机开窗截屏。
5. **系统级其它应用**：只影响 DotIsle 控制中心进程内 MyGo 的文字，不影响系统其他程序。

## 7. 改动清单

- `cmd/mygo-patch/main.go`（+286 / −52 行）：
  - `internal/scene/scene.go`：`TextParams` 增 `Boost float32`。
  - `internal/gpu/gpu.go` 两处、`internal/raster/effect.go`、`internal/raster/raster.go`、
    `internal/raster/transform.go`：`boost` 改为读 `TextParams.Boost`，Thin 保持 `+= ThinBoost`。
  - `internal/text/dwrite_windows.go`：`settings()` 末尾注入 macOS 预设 + `e.clearType=false`；
    `glyph()` 默认把 grid fit 改为 `DWRITE_GRID_FIT_MODE_NO_GRID_FIT`。
  - 新增生成文件 `internal/text/dotisle_text_windows.go`：五个环境变量解析。
- `ui/capture_text_macos_test.go`（新增，64 行）：DPI 120/144/192 截图测试，默认跳过。
- `text-macos-ab/`：A/B 截图与统计证据（16 MB）。
- 2× 超采样（§5.8）：`glyph()` 增 `super` 分支 + 生成文件里新增
  `dotisleTextSupersample()` / `dotisleDownsample2()` / `dotisleFloorDiv2()` / `dotisleCeilDiv2()`；
  证据在 `text-super/`（`ss1/`、`ss2/`、`ab-*.png`）。

未改动：`%GOPATH%/pkg/mod` 下任何文件、vendor、Rust 侧、其他工作树。
