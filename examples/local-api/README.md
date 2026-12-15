# 本地 API 示例

本目录提供不依赖第三方包的外部脚本，演示如何通过 DotIsle 控制中心提供的本地 HTTP/WebSocket API：

- 读取数据目录中的 `api-endpoint.json`（默认 `%APPDATA%\DotIsle\V3\api-endpoint.json`，便携版请用 `--data-dir` / `-DataDir` 指定实际目录）。
- 推送、更新、删除和查询灵动岛展示条目（`POST/DELETE /api/v1/display`、`GET /api/v1/status`）。
- 调用公开的原生功能命令（`POST /api/v1/commands/{command}`），例如切换显示、选择活动、创建待办、控制媒体、管理插件。
- 通过 WebSocket 订阅状态差异、播放变化、活动切换、计时器、待办、通知、插件、展示条目和命令结果事件（`GET /api/v1/ws`）。

完整协议、命令值格式、错误处理和安全约束见 [`docs/LOCAL-API-DEVELOPMENT.md`](../../docs/LOCAL-API-DEVELOPMENT.md)。API 命令可以修改设置或触发系统操作，请只在可信的本机环境中使用令牌。

## Python 示例（仅标准库）

需要 Python 3。脚本位于 `python/`：

```powershell
# 推送/更新一条展示内容
python examples/local-api/python/push_display.py --id build --title "构建中" --detail "正在编译 42%"

# 查看 API 管理的条目
python examples/local-api/python/push_display.py --status

# 删除该条目
python examples/local-api/python/push_display.py --id build --delete

# 调用命令：切换显示状态
python examples/local-api/python/call_command.py toggleVisibility "{}"

# 调用命令：选择活动组件（字符串值）
python examples/local-api/python/call_command.py islandSelect '"music"'

# 调用命令：创建待办
python examples/local-api/python/call_command.py todoSave '{"title":"整理报告","date":"2099-12-20","time":"17:30"}'

# 订阅事件（Ctrl+C 退出；--event 过滤，--count 限制条数）
python examples/local-api/python/watch_events.py --event playback
python examples/local-api/python/watch_events.py --count 5
```

如果数据目录不是默认位置，给任意脚本追加 `--data-dir C:\path\to\DotIsle\V3`。

`watch_events.py` 使用标准库 TCP 实现 WebSocket 握手，**不会发送 `Origin` 请求头**（服务端拒绝任何带 `Origin` 的请求，包括浏览器自动发送的 Origin）。握手成功后第一条消息是 `hello`，包含 `events` 列表和当前快照 `state`（若已取到）；后续消息示例：

```json
{"type":"event","event":"display","data":{"action":"upsert","item":{"id":"build","title":"构建中","detail":"正在编译 42%","updatedAt":"2026-01-01T00:00:00Z"},"items":[{"id":"build","title":"构建中","detail":"正在编译 42%","updatedAt":"2026-01-01T00:00:00Z"}]},"timestamp":"2026-01-01T00:00:00Z"}
```

```json
{"type":"event","event":"state","categories":["todos"],"changed":["todos"],"data":{"todos":[]},"timestamp":"2026-01-01T00:00:01Z"}
```

## PowerShell 示例

需要 Windows PowerShell 5.1 或 PowerShell 7。脚本位于 `powershell/`：

```powershell
# 推送/更新展示内容
.\examples\local-api\powershell\display.ps1 -Id build -Title "构建中" -Detail "正在编译 42%"

# 查看条目 / 删除条目
.\examples\local-api\powershell\display.ps1 -Status
.\examples\local-api\powershell\display.ps1 -Id build -Delete

# 调用命令（第二个参数是 JSON 值）
.\examples\local-api\powershell\command.ps1 toggleVisibility "{}"
.\examples\local-api\powershell\command.ps1 islandSelect '"music"'
.\examples\local-api\powershell\command.ps1 todoSave '{"title":"整理报告","date":"2099-12-20","time":"17:30"}'

# 订阅事件
.\examples\local-api\powershell\watch-events.ps1 -Event playback
.\examples\local-api\powershell\watch-events.ps1 -Count 5
```

非默认数据目录使用 `-DataDir C:\path\to\DotIsle\V3`。`watch-events.ps1` 使用 .NET `ClientWebSocket`，默认不发送 `Origin`，并通过 `Authorization: Bearer <token>` 完成认证。

## 插件 manifest 示例

`plugin-example/` 是一个最小插件目录，外部脚本把状态写入同目录的 `state.json`（建议先写临时文件再原子替换），点屿每秒最多刷新一次：

```json
{
  "apiVersion": 1,
  "id": "example.script-bridge",
  "name": "脚本桥",
  "version": "1.0.0",
  "description": "外部脚本写入 state.json 后显示在灵动岛与桌面。",
  "views": {
    "island": [
      {"kind": "text", "bind": "status"}
    ],
    "desktop": [
      {"kind": "text", "bind": "status"},
      {"kind": "progress", "bind": "progress", "label": "进度"}
    ]
  }
}
```

初始 `state.json`：

```json
{
  "status": "等待脚本写入",
  "progress": 0
}
```

安装方式：在控制中心插件页选择包含 `manifest.json` 的目录，或调用 API：

```powershell
.\examples\local-api\powershell\command.ps1 pluginInstall '{"path":"C:\\path\\to\\examples\\local-api\\plugin-example"}'
```

更完整的积木示例（灵动岛、概览、桌面三种位置）见 `examples/plugins/hello/` 和 [`docs/PLUGIN-DEVELOPMENT.md`](../../docs/PLUGIN-DEVELOPMENT.md)。也可以把外部脚本与本地 API 结合：脚本通过 `call_command` 操作灵动岛功能，同时写 `state.json` 展示自己的状态。
