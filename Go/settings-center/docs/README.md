# `Go/settings-center` (`LyricIsland.Center.exe`)

MyGo GUI 已从 `Go/settings-center` 全面移除，控制中心已切换为纯 C++23 原生程序 `DotIsle.Center.Native.exe`（位于 `Cpp/control-center`）。

当前 `LyricIsland.Center.exe` 仅承担两项轻量级职责：

1. **无头在线歌词工作进程（`--lyrics-worker`）**：由 `Cpp/island-core/src/online_lyrics.cpp` 通过标准输入/输出调用，保留既有在线歌词协议与多源匹配能力（含 LRCLIB 等逻辑及单元测试）。
2. **原生控制中心转发垫片（默认模式）**：不带 `--lyrics-worker` 启动时，自动定位并拉起同目录下的 `DotIsle.Center.Native.exe`，透传启动参数（如 `--page=...`、`--warm`、`--data-dir` 等），并内置防递归拉起保护；若目标缺失则向 `stderr` 输出诊断信息并返回非零退出码。
