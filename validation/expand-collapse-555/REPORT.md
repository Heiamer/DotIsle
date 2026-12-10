# 5.5.5 展开/收回过渡渲染修复 — 验证报告

- 日期：2026-12-10
- 分支：`Heiamer/5.5.5`（worktree `dotisle-5-5-5-release`）
- 基线 HEAD：`71329c8`（5.5.5 修复天气弹窗副行词中截断并补齐 AI 额度卡 demo 预览）
- 修复文件：`Rust/crates/lyric-native/src/main.rs`（工作区未提交改动，+91/−6）
- 性质：仅本地提交；未 push、未打 tag、未打包、未重启用户实例

## 1. 结论

1. 收回（card → capsule）时「整窗突然变透明」的缺陷已修复：收起 440 ms 过渡全程窗口 opacity 保持 1.0，卡片完整收缩到胶囊后才允许整窗淡出/隐藏，不再出现全透明帧。
2. 收回淡出过程中重开（点击/展开）不能取消淡出、窗口持续透明的缺陷已修复：`retarget(expanded=true)` 会取消待回退/淡出并把透明度目标恢复为 1；实测重开路径全程可见，最终 `expanded:true, islandVisible:true`。
3. `finish_transient()` 与 `tick()` 的 `hide_at` 到期路径也加了「过渡/morph 占用时不得清零 opacity」保护，消除同类潜在闪隐。
4. 隔离实例完整矩阵共 23 个序列、621 帧、23 张 contact sheet 全部通过：无整窗全透明帧、无重开全透明段、收起后无卡片残留、内容无裁切、圆角无跳变；结束帧 card 404×168 / capsule 284×40 或 260×40 与 GetWindowRgn 一致。
5. 全量验证通过：`cargo test --workspace --locked` 888 passed / 0 failed / 22 ignored；Go `BUILD_AND_TESTS=PASS`；Python 17 tests OK。

## 2. 缺陷清单

### 缺陷 1：收回时整窗突然变透明（card → capsule 中途消失）

- **触发路径**：展开卡点击右上角关闭（card 404×168 → capsule 284×40 或 260×40），`Animation=true`。
- **旧版实测帧号/现象**（`validation/expand-collapse-555/screen/fade-before3-*.png`，帧间隔约 55-65 ms）：
  - 帧 0-4（t≈0-275 ms）：暗像素占比 0.2949-0.2979，卡片完整可见；
  - 帧 5（t≈340 ms）：骤降到 0.0105，`fade-before3-005.png` 是半透明残影卡片；
  - 帧 6-21：0.0101，整窗完全透明；440 ms 收回过渡还没走完，胶囊也没出现。
  - 旧 diag `validation/fade-diag.jsonl` 同样记录：收回过渡进行中（reveal 仍约 0.81-0.86）opacity 已被压到 0（多段 min_op=0.0）。
- **根因**：`Rust/crates/lyric-native/src/main.rs` `App::retarget(false)`（约 2093 行）在 `expanded=false` 的早退分支里先执行 `hide_at=None; self.fade(0.)`，然后才启动 440 ms 的收回 `Transition`；整窗淡出只有约 170 ms，`draw()` 在 `opacity <= 0.001` 时执行 `ShowWindow(visual_hwnd, SW_HIDE)`，于是收缩到一半的卡片连同整个窗口一起消失。
- **修复方式**：
  - `retarget(false)` 且当前 `self.expanded` 时不再立即 `fade(0.)`，改为 `hide_at = now + collapse_duration + 40 ms`（`Animation` 关闭时为 0），等收回过渡结束由 `tick()` 处理；
  - `fade(target)` 在 `target <= 0.001 && (transition.is_some() || island_morph.active())` 时直接 return；
  - `tick()` 的 `hide_at` 到期处理追加 `transition.is_none() && !island_morph.active()` 前置条件。
- **修复后实测**（`validation/expand-collapse-555/screen/fade-after3-*.png`，修复构建、同一路径）：
  - 帧 5（t≈320 ms）暗像素仍 0.2543（卡片仍完整可见），帧 6 0.0828，帧 7 0.0243，随后胶囊 0.0194 稳定显示；只在 reveal 归零、过渡结束后才整窗淡出。
  - `validation/fixfade-diag2.jsonl`：opacity 保持 1.0，直到 reveal==0 后才 1→0。
  - 本轮新构建矩阵的 23 个序列全部复验，见第 5 节。

### 缺陷 2：收回淡出过程中重开，窗口持续全透明

- **触发路径 A**：约 300 ms 收（card→capsule），约 720 ms 再点击展开。
  - 旧版 `validation/expand-collapse-555/screen/reopen-during-fade-before4-*.png`：帧 5（t≈308 ms）暗像素 0.2894，帧 6（t≈365 ms）起 0.000 并一直保持；点击发生在整窗已透明后，最终 `expanded:false, islandVisible:false`。
- **触发路径 B**：收回淡出早期（约 80 ms）重开。
  - 旧版 `reopen-during-fade-before5-*.png`：帧 6-12（t≈358-718 ms）暗像素 0.000，约 360 ms 全透明段，帧 13（t≈783 ms）才恢复。
- **根因**：`App::retarget(expanded=true)` 旧逻辑不取消正在进行的 fade-out：`fade_to` 仍为 0，`display_wanted` 仍为 false，展开动画进行中 opacity 继续到 0，窗口保持隐藏。
- **修复方式**：`retarget(expanded=true)` 开头显式 `display_wanted=true; hide_at=None; missing_since=None; fade(1.)`，取消待回退/淡出；`fade(1.)` 总能打断正在进行的 fade-out。
- **修复后实测**：`reopen-during-fade-after4-*.png`（与 before4 相同 300 ms 收、720 ms 重开）：0.304→0.227→0.061→胶囊 0.022（t≈498-782 ms 一直可见）→0.085→0.210→0.282→0.304，最终 `expanded:true, islandVisible:true`；全程无 0.000 帧。
  - 本轮新矩阵 `final-int-close-*`（收回中展开）与 `final-int-open-*`（展开中收回）在音乐卡上复验同路径，见第 5 节。

### 缺陷 3（同类潜在路径）：`finish_transient()` / `tick()` 过渡中清零 opacity

- **触发路径**：临时卡（插件/更新/计时等 transient-only 场景）在收回过渡或 island morph 尚未结束时触发 `finish_transient()`，或 `tick()` 的 `hide_at` 到期。
- **旧逻辑现象**：`finish_transient()` 无条件 `fade(0.); self.opacity = 0.`，`tick()` 的 hide_at 分支无条件 `fade(0.)`；均可在过渡中途把整窗清零，产生与缺陷 1 相同的闪隐。
- **修复方式**：`finish_transient()` 在 `transition.is_some() || island_morph.active()` 时改为 `hide_at = now + 600 ms` 并跳过清零；`tick()` 的 hide_at 到期只在 `transition.is_none() && !island_morph.active()` 时执行 `fade(0.)`。
- **测试覆盖**：`manual_retirement_tests::transient_finish_does_not_zero_opacity_mid_transition`（定向单测，已通过）。

## 3. 修复改动摘要

全部在 `Rust/crates/lyric-native/src/main.rs`：

| 函数 | 行号（修复后） | 改动 |
|---|---|---|
| `App::retarget` | 2093 | 展开时取消待隐藏/淡出并 `fade(1.)`；收回时把整窗淡出延后到 collapse 过渡结束后（`hide_at = now + collapse_duration + 40 ms`），仅在无 transition/morph 时立即淡出 |
| `App::fade` | 2187 | `target <= 0.001` 且 transition/morph 活跃时直接 return，禁止过渡中淡到 0 |
| `App::finish_transient` | 3117 | 过渡/morph 活跃时改为 `hide_at = now + 600 ms`，不清零 opacity |
| `App::tick` | 5111（hide_at 块 5531） | `hide_at` 到期需 `transition.is_none() && !island_morph.active()` 才允许 `fade(0.)` |
| `manual_retirement_tests` | 13546 | 新增/更新 4 个定向测试 |

定向测试：
- `closing_a_tray_expansion_keeps_its_content_and_defers_retirement_until_settled`
- `fade_out_is_ignored_while_a_transition_owns_the_surface`
- `expanding_during_a_fade_out_restores_the_opacity_target`
- `transient_finish_does_not_zero_opacity_mid_transition`

## 4. 修复前后对照帧路径

| 场景 | 修复前 | 修复后 |
|---|---|---|
| 收回中途整窗透明（缺陷 1） | `validation/expand-collapse-555/screen/fade-before3-004.png`（卡片完整）→ `fade-before3-005.png`（半透明残影）→ `fade-before3-006.png`（全透明） | `validation/expand-collapse-555/screen/fade-after3-004.png`（卡片完整）→ `fade-after3-005.png`（卡片仍可见）→ `fade-after3-006.png`（收缩中）→ `fade-after3-007.png`（胶囊） |
| 收回中重开（缺陷 2-A） | `validation/expand-collapse-555/screen/reopen-during-fade-before4-005.png`（可见）→ `reopen-during-fade-before4-006.png`（全透明，后续保持） | `validation/expand-collapse-555/screen/reopen-during-fade-after4-005.png`/`008.png`（胶囊持续可见）→ `reopen-during-fade-after4-014.png`（重新展开） |
| 淡出早期重开（缺陷 2-B） | `validation/expand-collapse-555/screen/reopen-during-fade-before5-006.png` 至 `012.png`（约 360 ms 全透明段） | `validation/expand-collapse-555/screen/reopen-during-fade-after4-005.png` 至 `013.png`（全程可见） |
| 本轮新构建矩阵（全部卡片） | — | `validation/expand-collapse-555/frames/final-*-sheet.png`（23 个序列的 contact sheet） |

## 5. 完整矩阵验证（本轮新构建）

### 5.1 隔离实例

均为 `validation/fix-runtime/LyricIsland.exe`（release 构建，`dotisle_core.dll` 与 `target/release` 同 hash `f1e97b20...`），每个实例独立 `--data-dir` 与 `--test-pipe`。用户实例（PID 27732，`publish/test-builds/...LyricIsland.exe --startup`）未触碰；测试结束后三个隔离实例仍在运行以便复核。

| 实例 | 数据目录 | pipe | 预置 fixture | 物理窗口 |
|---|---|---|---|---|
| fixdemo | `validation/fix-demo-data` | `LyricIsland.Settings.test.fixdemo` | `--demo` + `testTodoSeed` + 2×`timerCreate`（countdown/stopwatch） | (758,-32)-(1802,424) |
| fixfade | `validation/fix-data` | `LyricIsland.Settings.test.fixfade` | running countdown timer + `plugin:regression.plugin`（`validation/plugin-fixture-555`）+ `updateTestPrepare` update 卡 | (1516,478)-(2560,934) |
| resident | `validation/resident-data`（本次新建） | `LyricIsland.Settings.test.resident` | `IslandKeepVisibleEnabled=true`、`Floating=true`、`CenterX=0.3`、`TopFraction=0.6864` | (246,972)-(1290,1428) |

屏幕：2560×1600 物理 / 1707×1067 DIP（150% 缩放）。

### 5.2 序列与结果

`python validation/matrix555.py demo|fade|resident`，约 40-55 ms 抓屏；共 23 个序列、621 帧、23 张 sheet（`validation/sheet.py`）。全部 run `errors: []`。所有结束帧 `islandVisible: true`。

| 组 | 序列 | 结束 expanded | 结束 endShape（DIP） |
|---|---|---|---|
| demo | final-music-open / close | true / false | 404×168 card / 284×40 capsule |
| demo | final-todos-open / close | true / false | 404×168 / 260×40 |
| demo | final-timer-countdown-open / close | true / false | 404×168 / 260×40 |
| demo | final-timer-stopwatch-open / close | true / false | 404×168 / 260×40 |
| demo | final-swipe-left | true | 404×168 |
| demo | final-int-open（展开中收回） | false | 284×40 |
| demo | final-int-close（收回中展开） | true | 404×168 |
| demo | final-liquid-expand / close | true / false | 404×168 / 284×40 |
| demo | final-hidden-strip-open | true | 404×168 |
| demo | final-collapse-mid-swipe | false | 284×40 |
| fade | final-plugin-open / close | true / false | 404×168 / 260×40 |
| fade | final-update-open / close | true / false | 404×168 / 260×40 |
| fade | final-timer-fade-open / close | true / false | 404×168 / 260×40 |
| resident | final-resident-open / close | true / false | 404×168 / 260×40 |

注：`matrix555.py` 的 fade 组初版把 `demo_comp_runs` 的实例硬编码为 demo，导致首轮误采到 fixdemo；已修正为显式传入 `fade` 实例并重跑，本节 fade 数据全部来自 fixfade。

### 5.3 逐帧检查结果

对每帧取「最大暗色连通域」（luminance < 60，8 连通）作为岛体存在性判据：胶囊约 18k-21k px（bbox 约 425×58 / 389×58 / 398×68），卡片约 115k-146k px（bbox 约 606×252，fixfade 材质阴影 621×257）。

- **收回无整窗全透明帧**：除 `final-hidden-strip-open` 的前 6 帧为测试前置的「隐藏边缘条」状态（面积 95 px，按设计本就无岛）外，621 帧中没有任何一帧岛体面积 < 4000 px；收起序列从卡片平滑缩小到胶囊并保持，无掉 0 段。
- **重开无全透明段**：`final-int-open`、`final-int-close`、`final-liquid-*`、`final-hidden-strip-open` 全程岛体面积连续变化（18k→129k / 129k→18k→129k），无中间归零。
- **收起后无卡片残留**：所有 close 序列结束帧最大暗色连通域均为胶囊尺寸（约 18k-21k px），无 card 尺寸残留。
- **内容无裁切**：23 张 contact sheet 逐帧目检，卡片收缩/展开过程中标题、数值、按钮均随卡片内容通道缩放，无被窗口边缘切掉的文字或控件；最终帧与 `debugSnapshot` 布局一致。
- **圆角无跳变**：diag 全量采样（`validation/fixdemo-diag-final.jsonl` / `fixfade-diag-final.jsonl` / `resident-diag-final.jsonl`）中，每个过渡段 shape.radius 均为 20.0 ↔ 30.0 DIP 平滑插值，相邻 tick 最大跳变 4.2 DIP（多数 < 2），无 0/方角帧。

### 5.4 opacity 时间线（diag）

三份 diag 共提取 62 段「transition 或 island morph 活跃」的连续采样（fixdemo 46、fixfade 13、resident 3）：

- 所有段 `opacity` 最小值 = 最大值 = **1.0**（过渡期间整窗从不淡出）；
- 修复前 `validation/fade-diag.jsonl` 的同类段存在 `min_op=0.0`，且 reveal 仍 0.81-0.86 —— 与本轮修复后的 1.0 形成直接对照。

### 5.5 GetWindowRgn 与 shape 一致性

`validation/regioncheck.py`（DirectComposition 窗口）：

| 实例 | 状态 | regionKind | regionBox（px） | 对应 shape |
|---|---|---|---|---|
| fixdemo | 收起 | 3（COMPLEXREGION） | (309,36)-(806,95)，高 59 | capsule 284×40 DIP + 右侧 47 DIP 卫星（music） |
| fixfade | 收起 | 3 | (327,36)-(788,95)，高 59 | capsule 260×40 DIP + 47 DIP 卫星 |
| resident | 收起 | 3 | (327,36)-(716,95)，高 59 | capsule 260×40 DIP（无卫星） |
| 三个实例 | 展开 | 3 | 均为 (219,36)-(824,287)，605×251 px | card 404×168 DIP = 606×252 px（1 px 取整） |

收起态 region 高度 59-60 px = 40 DIP，左缘与 shape.x×1.5 一致；展开态三实例完全一致，与 `testHit.shape`/`islandGeometry.card` 一致。

## 6. 测试结果

| 项目 | 命令 | 结果 |
|---|---|---|
| 定向测试 | `cargo test -p lyric-native manual_retirement_tests --locked` | 5 passed / 0 failed（4 个新测试 + 1 个既有测试） |
| Rust 全量 | `cargo test --workspace --locked` | 888 passed / 0 failed / 22 ignored（47 个 test target 全 ok） |
| Rust release 构建 | `cargo build --release --locked -p lyric-native` | Finished（0.62 s，增量确认已是最新） |
| Go settings-center | `Go/settings-center/build.cmd` | `BUILD_AND_TESTS=PASS`（gofmt/vet/build/go test 全通过，含 MyGo hardware-only regression） |
| Python | `python -m unittest discover -s tests` | 17 tests OK |

日志：`validation/rust-workspace-test-555-final.log`、`validation/build-go-555-final.log`、`validation/python-tests-555-final.log`。

## 7. 未覆盖限制

1. **Agent / AI 额度卡**：运行时无 agent bridge/fixture，无法在隔离实例中注入真实 agent 数据与额度事件；**静态卡面已覆盖**（`validation/expanded-cards-555-injected/agent.png`，Tier L 404×168 离线渲染），**运行时展开/收回过渡受 fixture 限制未覆盖**。其过渡走同一 `retarget`/`Transition`/`island_morph` 路径，风险由通用代码路径与定向单测覆盖。
2. 本矩阵未覆盖真实鼠标物理拖拽的极端速度/斜向组合，液体拖拽/滑动使用 PostMessage 合成事件（`matrix555.py` 的既有方案）；真实拖拽的 5.5.5 既有回归另有历史证据。
3. 仅在当前 Windows 11（10.0.22631）、150% 缩放、单显示器环境验证；多显示器、其他 DPI 未在本轮矩阵覆盖。
4. 旧版对照帧（`fade-before3` / `reopen-during-fade-before4/5`）来自修复前构建的既有实拍；本轮未重新构建旧版二进制，对照数值取自既有帧与 `validation/fade-diag.jsonl`。

## 8. 证据索引

- 本轮矩阵帧与 sheet：`validation/expand-collapse-555/frames/final-*-###.png`、`final-*-sheet.png`
- 缺陷 1 前后：`validation/expand-collapse-555/screen/fade-before3-*` / `fade-after3-*`
- 缺陷 2 前后：`validation/expand-collapse-555/screen/reopen-during-fade-before4-*` / `before5-*` / `after4-*`
- 本轮 diag：`validation/fixdemo-diag-final.jsonl`、`validation/fixfade-diag-final.jsonl`、`validation/resident-diag-final.jsonl`
- 旧版 diag：`validation/fade-diag.jsonl`
- 修复构建：`validation/fix-runtime/`（与 `target/release` 同 hash）
