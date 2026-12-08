# 灵动岛收起态胶囊歌词滚动（issue #20）

本目录由 `LyricIsland.exe --lyric-marquee-preview <dir>` 使用生产渲染器离线生成，
证明超长实时歌词只在收起态胶囊的歌词区域内横向滚动；展开卡片歌词路径未改动。

## 参数

- 起始停留：1.2 s
- 滚动速度：42 DIP/s（滚动时长 = 超出宽度 / 42）
- 尾部停留：1.2 s
- 循环：到尾部停留结束后瞬间回到行首
- 短句：始终静止；`Animation=false`：回退为尾部省略号

## 文件

- `capsule-long-<material>-start.png`：起始停留，行首可见，尾部无省略号
- `capsule-long-<material>-middle.png`：滚动中段，左右均裁剪在歌词区域内
- `capsule-long-<material>-end.png`：尾部停留，行尾完整可见
- `capsule-short-<material>.png`：短句对照，静止居中
- `capsule-long-<material>-animation-off.png`：关闭动画后的省略号回退
- `report-<material>.json`：捕获时的滚动偏移、时间与溢出量

材质为 Acrylic（`acrylic`）和 Glass / LightField（`lightfield`）；
捕获时播放均处于暂停状态，以证明滚动由歌词自身时钟驱动而非播放进度。