# `Go/settings-center` (`LyricIsland.Center.exe`)

`LyricIsland.Center.exe` 是点屿的控制中心与在线歌词工作进程模块（位于 `Go/settings-center`）：

1. **无头在线歌词工作进程（`--lyrics-worker`）**：由 `Cpp/island-core/src/online_lyrics.cpp` 通过标准输入/输出调用，保留既有在线歌词协议与多源匹配能力（含 LRCLIB 等逻辑及单元测试）。
2. **统一控制中心入口**：`Cpp/island-core` 直接拉起同目录下的 `LyricIsland.Center.exe`（透传 `--page=...`、`--warm` 等参数）。
