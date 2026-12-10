# 灵动岛收起态胶囊歌词滚动（issue #20，5.5.5 移植）

本目录由 `LyricIsland.exe --lyric-marquee-preview <dir>` 使用生产渲染器离线生成，
证明超长实时歌词只在收起态经典胶囊的歌词区域内横向滚动；展开卡片、mini 胶囊、
任务栏分栏胶囊与双语翻译行均不进入这条滚动路径。

## 参数

- 胶囊宽度：按生产的 `AutoCompactWidth` 规则（歌词宽度 + 两侧 inset + 4 DIP，上限 420 DIP）；
  长歌词取上限 420，短句胶囊收缩到约 150（Acrylic）/ 194（LightField）DIP
- 起始停留：1.2 s
- 滚动速度：42 DIP/s（滚动时长 = 超出宽度 / 42）
- 尾部停留：1.2 s
- 循环：到尾部停留结束后瞬间回到行首
- 短句：始终静止；`Animation=false`：回退为尾部省略号

## 文件

- `capsule-long-<material>-start.png`：起始停留，行首可见，尾部无省略号
- `capsule-long-<material>-middle.png`：滚动中段，左右均裁剪在歌词区域内
- `capsule-long-<material>-end.png`：尾部停留，行尾完整可见
- `capsule-short-<material>.png`：短句对照（“晚风轻轻”），静止居中
- `capsule-long-<material>-animation-off.png`：关闭动画后的省略号回退
- `report-<material>.json`：捕获时的滚动偏移、时间与溢出量

材质为 Acrylic（`acrylic`）和 Glass / LightField（`lightfield`）；
捕获时播放均处于暂停状态，以证明滚动由歌词自身时钟驱动而非播放进度。

## 与 5.5.2 证据的差异

5.5.5 的胶囊歌词绘制已重构，`music_lyric` 没有独立的 LyricHalo 光晕绘制，
因此本目录只覆盖文本与卡拉 OK 分界在 lane 内的裁剪；展开卡的词典行、
mini 胶囊与任务栏分栏胶囊保持 5.5.5 原有代码路径不变。