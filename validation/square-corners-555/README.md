# 5.5.5 灵动岛「方角」回归（square corners）

本目录由 `LyricIsland.exe --square-corners-preview <dir>` 使用**生产渲染器**
（与实机、设置中心「灵动岛实时预览」同一条 `App::scene` /
`Renderer::paint_scene` 管线）离线捕获。

- `before/`：修复前的 5.5.5 构建产物（在临时 worktree `93971c2` 上只加入本
  harness 与命令分发，不带任何修复）运行同一场景脚本。
- `after/`：本提交的修复构建运行同一场景脚本。
- 捕获分辨率：96 DPI（1x）；材质：亚克力（`AcrylicClassic`）与耀光玻璃
  （`LightField`）；竖直位置：悬浮岛（`IslandTopGap = 16`）。
- 判定：从形状顶边向下 0.5–1.5 DIP 扫描第一个 alpha ≥ 200 的像素；直角壳
  体会在该形状自身左上角（inset ≈ 0）就有实心像素，任何有效圆角壳体的首个
  实心像素至少内缩 3 DIP。逐帧数据见 `report.json` 的
  `cornerInset` / `square` 字段。

## 触发条件（实机）

- 旧版设置中心「动效」页的「胶囊圆角」滑杆把自动值（JSON `null`）显示成
  `0`，并在指针抬起时提交，持久化 `CapsuleCornerRadius = 0`。
- 5.5.5 的原生读取点全部原样信任这个 0：收起态经典胶囊、mini 胶囊、
  `shape()` 的 closed radius、`App::scene()` 的 GPU 场景（实机与设置中心
  实时预览共用）以及所有 morph 过渡帧都按 0 半径绘制成直角矩形。
- 同源的 `Motion.Radius = 0` 会让展开卡、音乐卡、堆叠展开的每张卡片以及
  设置页「展开圆角」预览也变直角。
- DPI 无关：半径按 DIP 计算后再乘 DPI 缩放，0 在任何 DPI 都是 0。

## 根因

旧版设置中心「动效」页的「胶囊圆角」滑杆：
`Go/settings-center/ui/pages_island.go` 的 `islandSetting()` 对非
`Motion`/`Spring` 前缀键直接返回存储值，包括 JSON `null`；`islandFloat()`
把 `null` 读成 `0` 并显示在滑杆上；`sliderControl` 在指针抬起时提交当前
值，于是一次普通点击就会把 `0` 写回 `CapsuleCornerRadius`。

原生侧 5.5.5 的读取点（与 5.5.2 结构不同）：

1. `main.rs::capsule_corner_radius()`（隐藏边缘/形变目标，含 mini 目标半径）
2. `main.rs::shape()`（收起态 `morph_shape_with_radii` 的 closed radius）
3. `main.rs::scene().capsule_radius`（GPU 场景，实机与设置中心预览共用）
4. `main.rs::options().radius`（展开卡、音乐卡、堆叠每卡的 `Motion.Radius`）
5. `renderer::paint_scene`（阴影、光晕、材质壳、裁剪、描边的最终半径）

`morph_shape_with_radii` 的 `closed_radius.clamp(0., h/2)` 只防上溢，不防 0；
`renderer::paint_scene` 又无条件信任传入半径，于是整窗都是直角。

## 修复

- `Rust/crates/lyric-core/src/island_layout.rs`：新增唯一半径规则
  `capsule_shell_radius(configured, height)`——`None`/NaN/∞/≤0 一律回到
  `height/2`，显式正值上限 `height/2`。
- `Rust/crates/lyric-native/src/main.rs`：上述三个胶囊读取点全部改走该函数；
  `options()` 用 `motion::sanitize_radius()` 把 `Motion.Radius` 收敛到
  `8..48`（非有限值回到默认 30）。
- `Rust/crates/lyric-native/src/renderer.rs::paint_scene`：纵深防御——任何
  调用方传入 `< 0.5` 或 NaN 的半径时按 `min(w,h)/2` 补圆；堆叠每张卡片也
  统一走 `sanitize_radius`；隐藏边缘条（2.5 DIP）在更早的提前返回中绘制，
  不受影响。
- `Rust/crates/lyric-native/src/config.rs`：`load()` 把已存数字 `0`/NaN 的
  `CapsuleCornerRadius` 治愈为 `null`（自动）；`validate_setting` 的新写入
  范围收紧为 `8..48`，未来提交不可能再存 0。
- `Go/settings-center/ui/pages_island.go`：`islandSetting()` 对非前缀键的
  JSON `null` 也回退到默认值（与 Motion/Spring 一致），旧滑杆显示自动值
  20 而非 0；滑杆范围 0–48 改为 8–48。

## 前后对比

`before/`（修复前，21 个捕获中 **9 个直角**）：

| 场景 | shapeRadius | inset | 结果 |
| --- | --- | --- | --- |
| 胶囊自动（亚克力/耀光） | 20 | 13–14 | 圆 |
| 胶囊旧值 0（两种材质） | 0 | 0 | **直角** |
| 胶囊显式 8 | 8 | 4 | 圆 |
| mini 自动 | 7 | 3 | 圆 |
| mini 旧值 0 | 0 | 0 | **直角** |
| 展开卡自动 / 显式 24 | 24 | 14 | 圆 |
| 展开卡旧值 `Motion.Radius=0` | 0 | 0 | **直角** |
| 音乐卡自动 | 24 | 14 | 圆 |
| 音乐卡旧值 0 | 0 | 0 | **直角** |
| 过渡近收起自动 | 20 | 13 | 圆 |
| 过渡近收起旧值 0 | 0 | 0 | **直角** |
| 过渡中段自动 | 21.18 | 14 | 圆 |
| 过渡中段旧值 0 | 0 | 0 | **直角** |
| 堆叠展开自动 | 24 | 17 | 圆 |
| 堆叠展开旧值 0 | 0 | 0 | **直角** |
| 设置中心实时预览自动 | 20 | 14.67 | 圆 |
| 设置中心实时预览旧值 0 | 0 | 0 | **直角** |

`after/`（修复后，21 个捕获 **全部圆角，squareCount = 0**）：

- 胶囊旧值 0 的 `shapeRadius` 从 0 变为 20；mini 从 0 变为 7；
- 展开卡/音乐卡/堆叠的旧值 0 收敛到 8 DIP 下限；
- 过渡帧继承修复后的 closed radius（近收起 20、中段 16.47）；
- 设置中心实时预览旧值 0 也变为 20，证明 `App::scene` 是实机与预览的共同修复点。

## 与 5.5.2 版本的差异

- 5.5.5 新增了 `a1_panels.rs`、堆叠展开（`Scene::stack` 每卡独立外壳）、
  `morph_transition` 四向形变与 Go E 页（`island60.go`）预览。本移植在
  `paint_scene` 的堆叠分支额外调用 `sanitize_radius`，覆盖每张卡片；
  5.5.2 没有堆叠路径。
- 5.5.5 的设置中心实时预览走 `App::island_preview()` 管道，本目录直接调用
  该生产函数截图，而不是像 5.5.2 那样只重画一个等价 Scene。
- 5.5.5 材质键为 `SmokedCrystal` / `LightField` / `AcrylicClassic`；截图
  使用后两者（与 5.5.2 的 Acrylic/LightField 对应）。
- 其余规则（`capsule_shell_radius`、`sanitize_radius`、`paint_scene`
  兜底、config 治愈、Go null 回退与 8 下限）与 5.5.2 一致。

## 测试

- Rust：`cargo test --workspace --locked --no-fail-fast` →
  **884 passed / 0 failed / 22 ignored（47 suites）**，日志 `rust-test.log`。
  新增 4 条纯函数/config 单测。
- Go：`Go/settings-center/build.cmd` → **BUILD_AND_TESTS=PASS**，日志
  `go-build.log`；新增 `ui/island_radius_test.go` 覆盖 JSON null 回退与显式
  8 覆盖。
- Python：`python -m unittest discover -s tests` → **17 tests OK**，日志
  `python-test.log`。

## 已知边界

- `before/` 由临时 worktree（`93971c2` + 仅本 harness）构建；修复后的
  `target/debug` 已重新构建回本分支代码。
- 不覆盖任务栏（A1/A3）形态与全屏隐藏条：它们使用独立设计半径
  （6/8/10/2.5 DIP），不读取 `CapsuleCornerRadius`。
- 未重启用户正在运行的 5.5.5 实例，未构建发布包、未 push；实机效果需在
  下次发布构建后确认。
