# 灵动岛「方角」缺陷回归（square corners）

本目录由 `LyricIsland.exe --square-corners-preview <dir>` 使用**生产渲染器**
（与实机、设置中心「灵动岛实时预览」同一条 `App::scene` / `Renderer::paint_scene`
管线）离线捕获。`before/` 是修复前的构建产物，`after/` 是修复后的构建产物，
两次运行使用完全相同的场景脚本。

- 捕获分辨率：96 DPI（1x）与 192 DPI（2x）
- 材质：Acrylic、LightField（曜光玻璃）
- 竖直位置：悬浮岛（`IslandTopGap = 16`）
- 圆角设置：自动（`CapsuleCornerRadius = null`）、旧版滑块遗留 `0`、
  显式 `8`、展开卡 `Motion.Radius = 24`
- 判定：从形状顶边向下 0.5–1.5 DIP 扫描第一个 alpha ≥ 200 的像素；
  直角壳体会在该形状自身左上角（inset ≈ 0）就有实心像素，
  任何有效圆角壳体的首个实心像素至少内缩 3.4 DIP。逐帧数据见
  `report.json` 的 `cornerInset` / `square` 字段。

## 触发条件（实机）

- 任意尺寸（Classic 胶囊 40 DIP、Mini 14 DIP）、任意材质；
- **收起态胶囊**在 `settings.json` 的 `CapsuleCornerRadius` 为数字 `0`
  时变成直角矩形；展开卡不受该键影响，但同源的 `Motion.Radius = 0`
  会让展开卡和过渡帧也变直角；
- 设置中心「灵动岛实时预览」与实机同时出现，因为二者都调用 `App::scene()`
  读取同一个键；
- DPI 无关：半径按 DIP 计算后再乘 DPI 缩放，0 在任何 DPI 都是 0；
- 多显示器无关：所有显示器共用同一套设置与渲染路径。

实机截图量测：顶部悬空 16 DIP、胶囊高 40 DIP 时，实机贝壳的顶边在
y = 15 处对所有 x 都是平的、左边在 x ≈ 530 处对所有 y 都是平的，
圆角视觉半径 ≈ 0–2 DIP，而自动值应为 20 DIP。下方白色圆角元素是
分离卫星岛（固定 `h/2`），因此它仍是圆的——与「只有胶囊键被写成 0」
的判断一致。

## 根因

旧版设置中心「动效」页的「胶囊圆角」滑杆：
`Go/settings-center/ui/pages_island.go` 的 `islandSetting()` 对非
`Motion`/`Spring` 前缀键直接返回存储值，包括 JSON `null`；`islandFloat()`
把 `null` 读成 `0` 并显示在滑杆上；`sliderControl` 在指针抬起时提交当前
值，于是一次普通点击就会把 `0` 写回 `CapsuleCornerRadius`。

原生侧三个读取点全部原样接受 `0`，没有任何下限：

1. `main.rs::capsule_corner_radius()`（隐藏边缘/形变目标）
2. `main.rs::shape()`（收起态 `morph_shape_with_radii` 的 closed radius）
3. `main.rs::scene().capsule_radius`（GPU 场景，实机与预览共用）

`morph_shape_with_radii` 的 `closed_radius.clamp(0., h/2)` 只防上溢，
不防 0；`renderer::paint_scene` 又无条件信任传入半径，于是阴影、光晕、
材质壳、裁剪、描边全部按 0 半径绘制——整窗都是直角。窗口区域（`SetWindowRgn`）
只用于输入命中窗口，视觉窗口靠 DComp 预乘 alpha 透明，所以问题不是
窗口区域裁剪，而是绘制半径本身。

`Motion.Radius = 0` 同理会让展开卡方角（`options()` 反序列化后原样使用）。

## 修复

- `Rust/crates/lyric-core/src/island_layout.rs`：新增唯一半径规则
  `capsule_shell_radius(configured, height)`——`None`/NaN/∞/≤0 一律回到
  `height/2`，显式正值上限 `height/2`。
- `Rust/crates/lyric-native/src/main.rs`：上述三个读取点全部改走该函数；
  `options()` 用 `motion::sanitize_radius()` 把 `Motion.Radius` 收敛到
  `8..48`（非有限值回到默认 30）。
- `Rust/crates/lyric-native/src/renderer.rs::paint_scene`：纵深防御——
  任何调用方传入 `< 0.5` 或 NaN 的半径时，按 `min(w,h)/2` 补圆；
  隐藏边缘条（2.5 DIP）在更早的提前返回中绘制，不受影响。
- `Rust/crates/lyric-native/src/config.rs`：`load()` 把已存数字 `0`/NaN
  `CapsuleCornerRadius` 治愈为 `null`（自动）；`validate_setting` 的新写入
  范围收紧为 `8..48`，未来提交不可能再存 0。
- `Go/settings-center/ui/pages_island.go`：`islandSetting()` 对非前缀键的
  JSON `null` 也回退到默认值（与 Motion/Spring 一致），旧滑杆显示自动值
  20 而非 0；滑杆范围 0–48 改为 8–48。

## 前后对比

`before/`（修复前，8 个直角捕获）：

| 场景 | 半径 | inset | 结果 |
| --- | --- | --- | --- |
| 收起态自动（Acrylic/LightField） | 20 | 14.00 | 圆 |
| 收起态旧值 raw/repaired 0（两种材质） | 0 | 0.00 | **直角** |
| mini 自动 | 7 | 4.00 | 圆 |
| mini 旧值 0 | 0 | 0.00 | **直角** |
| 2x DPI 旧值 0 | 0 | 0.00 | **直角** |
| 2x DPI 自动 | 20 | 15.50 | 圆 |
| 展开卡 24（两种材质） | 24 | 14.00 | 圆 |
| 过渡近收起（旧的 0） | 0 | 0.00 | **直角** |
| 过渡中段（旧的 0） | 7.1 | 3.00 | 圆 |
| 通知 24 | 24 | 17.00 | 圆 |
| 双活卫星（胶囊旧值 0） | 0 | 0.00 | **直角** |

`after/`（修复后，18 个捕获全部圆角）：自动、旧值 raw/repaired 0、显式 8、
mini、2x DPI、展开卡、过渡帧、通知、双活胶囊的 `square` 均为 false；
`collapsed-legacy-zero-repaired` 的 `shapeRadius` 从 0 变为 20（场景层），
`collapsed-legacy-zero-raw` 仍向绘制器传 0 但 `cornerInset` 为 14
（绘制器纵深防御），证明两层保护都生效。

## 已知边界

- 未能读取到主人正在运行实例的真实数据目录（可能在禁止进入的 5.5.5
  发布工作区）。实机截图只能量测出「圆角 ≈ 0」，无法直接导出
  `settings.json` 的数值 0；上述 0 值路径由代码检索与离线复现确证。
- 本目录不覆盖任务栏（A1/A3）形态与全屏隐藏条，它们使用独立的设计半径
  （6/8/10/2.5 DIP），不读取 `CapsuleCornerRadius`。
- 通知/OSD/提醒的半径来自各自高度的一半（24/28 上限），本次仅验证
  它们不受胶囊键污染；cell 级逐项截图见 `notification-acrylic.png`。