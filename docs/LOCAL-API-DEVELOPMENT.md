# 点屿本地 API 开发指南 · v1（DotIsle 6.0.0）

点屿的 HTTP API 可供本机脚本或客户端读取状态、显示自定义内容和调用原生功能。WebSocket 提供实时快照。需要可持久安装、带概览或桌面视图的插件时，搭配 [插件开发指南](PLUGIN-DEVELOPMENT.md) 使用。

## 连接

点屿启动后，控制中心在后台以动态端口监听 IPv4 回环地址。读取当前数据目录下的 `api-endpoint.json` 以获得 `apiVersion`、`baseUrl`、`wsUrl` 和 `token`。便携版使用程序目录内的 `Data`，安装版通常为 `%APPDATA%\DotIsle\V3`，自定义数据目录以运行时配置为准。初次同意协议后即可启动服务。关闭控制中心窗口后服务继续运行，退出点屿会结束服务。进程被强制终止时可能残留发现文件。连接失败或认证失败时重新读取该文件并退避重试。

HTTP 和 WebSocket 握手均使用 `Authorization: Bearer <token>`。直接使用发现文件中的 URL，保留其原始 Host。服务拒绝带 `Origin` 的请求，适用于本机脚本、命令行和桌面应用。每次服务启动都会更新凭据。令牌能读写当前用户的点屿状态，仅交给信任的本机进程。避免把发现文件、通知历史或完整状态写入日志和版本库。

## HTTP 端点

| 方法 | 路径 | 返回 |
| --- | --- | --- |
| GET | `/api/v1/capabilities` | API 版本、分组命令、端点、展示限制和事件类型 |
| GET | `/api/v1/state` | 原生状态快照，包含设置、活动、媒体、计时器、待办、通知、扩展、组件等 |
| GET | `/api/v1/status` | 当前展示条目 `items`、选中组件 `selectedComponent` 和 `islandVisible` |
| POST | `/api/v1/display` | 按 ID 新增或更新展示条目，返回当前列表 |
| DELETE | `/api/v1/display/{id}` | 移除条目并返回当前列表，合法 ID 不存在时也成功 |
| POST | `/api/v1/commands/{name}` | 调用一个公开功能命令，返回原生结果 |
| GET | `/api/v1/ws` | WebSocket 订阅 |

POST 请求使用 `Content-Type: application/json`，最多 48 KiB。命令请求体是请求值本身，可传对象、字符串、数字或 `null`，具体形状由命令决定。成功响应包含 `success: true`。失败返回 `{"success":false,"error":"..."}`。

| 状态码 | 处理 |
| --- | --- |
| 400 / 413 / 415 | 检查 JSON、长度与媒体类型 |
| 403 | 重新发现服务并检查请求头和 Host |
| 404 / 405 | 检查能力表、路径和方法 |
| 422 | 阅读原生校验结果，修正参数或先启用所需功能 |
| 429 | 当前桥接请求繁忙或订阅过多，短暂退避 |
| 503 | 原生连接不可用或响应丢失，对修改类请求先读回状态，再决定是否重试 |

### 展示数据

```json
{"id":"example.build","title":"构建完成","detail":"8 个任务通过","ttlSeconds":15,"activate":true,
 "icon":"builtin:check","progress":1.0,"link":"C:\\Projects\\demo","options":["打开目录","知道了"]}
```

- `id` 为 1–64 个小写 ASCII 字母、数字、点或连字符。首尾不能是点，内部不能有连续两个点。建议使用反向域名或项目前缀，避免多个本机客户端重名。
- `title` 必填，最多 80 个字符。可选 `detail` 最多 160 个字符，展开时可见。
- `ttlSeconds` 为 1–3600 的整数，默认 15。每次更新重新计时，同时最多 16 条。展示条目由原生进程保存在内存，和导入插件各自管理。
- `activate` 默认 `true`，选中新条目或被更新的条目。`false` 将条目加入切换列表。选中条目过期或移除后，点屿选择另一个可用活动。
- `componentId` 为 `api:<id>`。可通过 `islandSelect` 选中。隐藏、全屏抑制和锁屏等逻辑仍由宿主处理。请求成功表示条目已登记，实际可见性可以随后查询。
- `icon` 可选，显示在收起胶囊与展开卡片的图标位。支持三种写法：内置图标名 `builtin:<name>`（也可直接写名称，完整列表见 `capabilities.display.icon.builtin`）；本地图片绝对路径（`.png`、`.jpg`、`.jpeg`、`.bmp`、`.gif`、`.ico`，渲染时缩放到 96×96）；`data:image/<png|jpeg|jpg|bmp|gif|ico|x-icon>;base64,<数据>`，base64 部分最多 40000 字符。无法识别或读取失败时返回 422。
- `progress` 可选，0–1 的小数，展开卡片底部显示进度条与百分比。`indeterminate: true` 时显示流光不确定进度条并忽略 `progress`。
- `link` 可选（也可写 `url` 或 `path`），最多 2048 字符：`http://`、`https://`、`mailto:` 链接，或本地文件、文件夹绝对路径（盘符开头，不含控制字符）。设置后展开卡片显示“点击打开 ›”，点击卡片主体由宿主用系统默认程序打开。
- `options` 可选（也可写 `buttons`），1–4 个非空文案，每项最多 24 个字符。展开卡片底部显示对应按钮；点击后原生记录选择并写入 `state.apiDisplayActions`（保留最近 16 条），事件形状为 `{"sequence":3,"id":"example.build","index":1,"option":"知道了"}`，`index` 从 0 开始。点击后该条目的选项按钮会清空，重新提交带 `options` 的更新即可再次显示。可用 `GET /api/v1/state` 轮询或订阅 WebSocket 快照读取，SDK 提供 `wait_action` / `DotIsle-WaitAction` 等待。

`capabilities.display` 公布上述字段、图标格式与内置图标列表、进度范围、链接长度上限及选项数量上限。新增字段均为可选，旧客户端提交的请求保持兼容。

### 功能命令

启动时读取 `capabilities.commands`。原生命令采用区分大小写的名称。常用请求值如下。

| 功能 | 命令 | JSON 请求值 |
| --- | --- | --- |
| 展开和收起 | `expand` / `collapse` | `null` |
| 显示与隐藏切换 | `toggleVisibility` | `null` |
| 活动选择 | `islandSelect` | `"api:example.build"` 或快照中 `components` 列出的其他 ID |
| 活动切换 | `islandCycle` | `-1` 向前或 `1` 向后 |
| 打开插件管理 | `settings` | `{"page":"extensions"}` |
| 切换媒体播放 | `media` | `{"action":"toggle"}`，另有 `next`、`previous`、`seek`。跳转加 `seconds` |
| 创建倒计时 | `timerCreate` | `{"mode":"countdown","name":"构建计时","duration":300,"startPaused":true}` |
| 操作计时器 | `timerAction` | `{"id":"创建时返回的 ID","action":"resume"}`。常用操作还有 `pause`、`reset`、`restart` 和 `delete` |
| 保存待办 | `todoSave` | `{"title":"同步构建结果"}` |
| 删除待办 | `todoDelete` | `{"id":"从返回或快照读取"}` |
| 修改设置 | `update` | `{"key":"IslandMaterial","value":"MonetFrost"}`（6.0 灵动岛四档原生材质：`LiquidGlass` 曜光流体、`MonetFrost` 冰雾毛玻璃、`ColorCard` 流彩渐变、`SolidDark` 曜黑哑光） |
| 切换内置扩展 | `extensionSetEnabled` | `{"id":"hydration","enabled":true}` |
| 导入插件 | `pluginInstall` | `{"path":"C:\\Plugins\\hello"}` |
| 切换插件 | `pluginEnable` | `{"id":"example.hello","enabled":false}` |
| 移除插件 | `pluginRemove` | `{"id":"example.hello"}` |
| 添加桌面插件组件 | `widgetAdd` | `{"kind":"plugin","size":"large","config":{"pluginId":"example.hello"}}` |
| 设置天气城市 | `weatherSetCity` | `{"city":"上海"}` |
| 检查点屿更新 | `updateCheck` | `null` |

媒体和更新等异步任务以状态查询为准。媒体请求的 `commandId` 可与状态中的 `mediaCommand.id` 对照。插件变更成功时可直接读取返回的 `plugins`，随后快照会同步。其余命令参数以原生功能验证为准，见源码 `Cpp/island-core/src/model.cpp`、`focus.cpp`、`tasks.cpp` 和 `settings.cpp`。控制中心本地私有偏好、界面确认信号、邮件凭据与进程控制属于宿主内部接口。公开命令可从能力表确定，而非推断底层命令名。

`capabilities.pluginCards` 公布按钮数量、动作类型和事件缓存上限。按钮可通过 `POST /api/v1/commands/pluginActionInvoke` 调用其声明的动作，独立程序可从 `state.pluginActions` 读取自定义点击事件。详细字段、回执和去重方式见 [交互插件开发规范](PLUGIN-CARD-ACTIONS.md)。

## WebSocket

连接 `wsUrl`，握手附加同一访问令牌。服务发送 UTF-8 JSON 文本，每个连接最多保留最新快照。首个 `snapshot` 为当前状态，后续 `snapshot` 替换前一份状态。`sequence` 在一次服务生命周期内递增，可能跳号。没有新快照时可收到 `heartbeat`，带最近的序列号。

```json
{"type":"snapshot","sequence":12,"state":{"activeComponent":"api:example.build"}}
```

连接上限为 8。客户端通过 HTTP 发命令。重连时重新读取发现文件，以第一次快照作为新基线。客户端应忽略未知字段，容忍缺字段和新增事件类型。命令结果以 HTTP 响应为准，WebSocket 表示最新观察到的状态。

## 快速运行

在便携版目录下运行 PowerShell。安装版可把发现文件路径替换为自己的数据目录。

```powershell
$endpoint = Get-Content .\Data\api-endpoint.json -Raw | ConvertFrom-Json
$headers = @{ Authorization = "Bearer $($endpoint.token)" }
$body = @{ id = 'example.build'; title = '构建完成'; ttlSeconds = 15 } | ConvertTo-Json -Compress
Invoke-RestMethod "$($endpoint.baseUrl)/api/v1/display" -Method Post -Headers $headers -ContentType 'application/json' -Body ([Text.Encoding]::UTF8.GetBytes($body))
Invoke-RestMethod "$($endpoint.baseUrl)/api/v1/status" -Headers $headers
Invoke-RestMethod "$($endpoint.baseUrl)/api/v1/display/example.build" -Method Delete -Headers $headers
```

Python 示例位于 `examples/plugins/publish.py`，使用标准库提交展示条目。包含三个展示位置的示例在 `examples/plugins/hello`，导入该目录后执行其中的生产者脚本即可观察实时数据。

## SDK

`sdk` 目录随发行包一同提供，版本号与 DotIsle 主程序保持一致（6.0.0），均只依赖系统自带运行时，并完全向后兼容 5.x 客户端；覆盖 `capabilities.commands` 中全部公开功能（灵动岛、媒体、计时/专注、待办/快速提醒、通知/提示/音效、系统、设置、扩展/插件、桌面与概览组件、更新）以及展示条目、状态查询和等待助手。新增公开命令时优先用通用调用 `command(name, value)` / `DotIsle-InvokeCommand`。

- **Agent Hook**（`sdk/agent-hook`，标准库，Python 3.9+）：通过命名管道 `\\.\pipe\DotIsle.AgentHook` 将 Claude Code、Gemini CLI、Google Antigravity、Cursor、Codex 等 AI Agent 的思考、工具执行、提问与审批状态实时推送到灵动岛，支持岛上直接「允许 / 拒绝」审批与一键跳回窗口；亦可在控制中心「AI 额度 → 来源配置」中一键自动配置 Hook，详见 `sdk/agent-hook/README.md`。

- **Python**（`sdk/python`，标准库，Python 3.9+）：`dotisle.DotIsleClient` 为每个公开命令提供对应方法（如 `expand()`、`media_next()`、`timer_create()`、`todo_save()`、`update_setting()`、`plugin_install()`、`widget_add()`、`update_channel()`），并提供 `capabilities()`、`status()`、`state()`、`command(name, value)`、`public_commands()`、`wait_state(predicate, timeout)`、`push(...)`、`push_message(...)`、`remove(id)`、`wait_action(display_id, after_sequence, timeout)`，以及 `COMMANDS` 目录与 `builtin_icon(name)`、`icon_from_file(path)` 辅助函数。完整方法表见 `sdk/python/README.md`。省略数据目录时依次查找 `DOTISLE_DATA`、`./Data` 与 `%APPDATA%\DotIsle\V3`。
- **PowerShell**（`sdk/powershell/DotIsle`，兼容 5.1 与 7+）：导入 `DotIsle.psd1` 后按功能使用 `DotIsle-PushMsg`、`DotIsle-WaitAction`、`DotIsle-SetIslandState`、`DotIsle-InvokeMediaAction`、`DotIsle-NewTimer`、`DotIsle-SaveTodo`、`DotIsle-UpdateSetting`、`DotIsle-EnableExtension`、`DotIsle-AddWidget`、`DotIsle-SetUpdateChannel` 等 92 个函数，另有 `DotIsle-GetCommands`、`DotIsle-InvokeCommand`、`DotIsle-WaitState`。完整函数表见 `sdk/powershell/README.md`；`DotIsle-` 前缀会触发 PowerShell 的未批准动词提示，导入时加 `-DisableNameChecking` 即可。`DotIsle-PushMsg` 的 `-Icon`、`-Progress`、`-Indeterminate`、`-Link`、`-Options` 与 HTTP 字段一一对应。

```powershell
Import-Module .\sdk\powershell\DotIsle\DotIsle.psd1 -Force
DotIsle-PushMsg -Title '构建完成' -Id 'demo.build' -Icon check -Progress 1 -Link 'C:\Projects\demo' -Options '打开目录','知道了'
$action = DotIsle-WaitAction -Id 'demo.build' -TimeoutSeconds 60
```

```python
from dotisle import DotIsleClient, builtin_icon

client = DotIsleClient(data_dir=r"C:\DotIsle\Data")
client.push("demo.build", "构建完成", icon=builtin_icon("check"), progress=1.0,
            link=r"C:\Projects\demo", options=["打开目录", "知道了"])
print(client.wait_action("demo.build", timeout=60))
```
