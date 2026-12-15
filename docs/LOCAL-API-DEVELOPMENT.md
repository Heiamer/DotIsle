# DotIsle 本地 API 开发指南（HTTP 与 WebSocket）

本文面向使用 PowerShell、Python、Node.js 或其他本机程序集成 DotIsle 的开发者。API 由控制中心提供，运行在本机 IPv4 回环地址上；它既能读出灵动岛完整状态、调用原生功能命令、推送灵动岛展示内容，也能通过 WebSocket 订阅状态变化事件。

> **重要：** API 命令可以更改设置、删除待办或历史、控制媒体、启动更新，甚至触发插件安装。连接令牌相当于控制当前 DotIsle 实例的本机凭据。只将它交给可信程序，不能把 API 代理到局域网、互联网或未经认证的服务。

## 1. 生命周期、发现文件与退出清理

API 随控制中心启动，不由灵动岛原生进程单独托管。启动时执行以下步骤：

1. 删除上次运行遗留的 `api-endpoint.json`（如果存在）。
2. 绑定 `127.0.0.1` 的系统分配端口（端口 `0`），不占用固定端口。
3. 生成本次运行独有的 32 字节随机访问令牌。
4. 将地址、URL 和令牌原子写入当前数据目录下的 `api-endpoint.json`。
5. 加载并校验数据目录中的展示数据 `api-display.json`（见下文“启动加载与自愈”）。
6. 启动状态轮询器和 WebSocket 事件中心；`Serve` 返回的非正常关闭错误会写入控制中心日志。

控制中心退出时统一执行清理：取消服务上下文、关闭事件流和 HTTP 服务、删除 `api-endpoint.json`。正常退出、所有者退出、空闲退出、原生进程提前退出以及启动失败等 `main.go` 中的退出路径都会经过该清理函数。清理只删除属于当前运行令牌的发现文件，避免误删其他实例的文件。

默认数据目录为 `%APPDATA%\DotIsle\V3`；便携版或通过 `--data-dir` 指定数据目录时，发现文件在对应数据目录中。不要把端口写死到脚本中，也不要依赖固定端口范围；每次启动都重新读取发现文件。异常终止（如进程被强制结束）可能留下旧文件，但旧端口/令牌对应的服务已不在运行，下次启动会先移除并重写该文件。

发现文件示例：

```json
{
  "apiVersion": 1,
  "address": "127.0.0.1:53142",
  "baseUrl": "http://127.0.0.1:53142",
  "token": "runtime-generated-token"
}
```

`token` 仅用于示例说明，实际值由运行时生成。文件可能包含访问凭据；不要将其写进源码、日志、截图、工单或版本库，也不要把文件内容发送给其他机器。

### 启动加载与自愈

`api-display.json` 保存 HTTP 展示条目。启动时先检查文件大小（上限 8 KiB），再解析和校验：

- 文件不存在：按空列表启动。
- 文件不可读、超过 8 KiB、不是 JSON 数组、JSON 无效、条目超过 4 条、条目字段无效、ID 重复或包含非法字符：记录日志，将原文件重命名为 `api-display.json.invalid`（若重命名失败则删除），写入 `[]`，并清理托管插件目录中的清单和数据文件。原文件可能包含个人内容，排查后可自行删除。
- 文件有效：规范化条目（去除 ID 首尾空白、清理标题/详情控制字符和首尾空白、补全缺失的 `updatedAt`），并在内容变化时写回紧凑 JSON。

展示数据损坏不会导致整个 API 不可用：其他端点仍可正常访问，托管插件会在下一次成功 POST 展示内容时重新创建。

## 2. 身份验证和网络边界

每个路由（包括只读状态、能力、展示接口和 WebSocket）都必须带一个且仅一个 `Authorization` 请求头：

- 认证方案不区分大小写：`Bearer`、`bearer`、`BeArEr` 均可。
- 格式为认证方案、一个空格和发现文件中的 `token` 值。
- 出现多个 `Authorization` 请求头、缺少空格、方案不符或令牌为空/错误时拒绝。
- 访问令牌由密码学随机源生成，并以常量时间方式比较。

服务只监听 IPv4 `127.0.0.1`，同时拒绝非回环 `Host` 和任何带 `Origin` 请求头的请求；不启用 CORS。回环 `Host` 包括 `127.0.0.1`、`localhost` 和其他回环 IP 字面量。它不提供 TLS，因为连接只在本机回环接口上。

校验顺序如下：先检查 `Host`、`Origin` 和 `Authorization`，失败返回 `403`；通过后再匹配路由和方法（方法不匹配返回 `405` 并设置 `Allow`，未知路径返回 `404`）；对命令路由，未公开的命令名在读取请求体之前返回 `404`。因此未认证请求访问未知路径得到的是 `403`，而不是 `404`。

这能限制非本机网络访问和普通网页跨域读取，但不是针对同一 Windows 用户下恶意程序的安全隔离：同一用户上下文的程序可能读取数据目录中的发现文件。不要将监听地址改成 `0.0.0.0` 或局域网地址；如需跨机器访问，应另行设计有身份认证、权限控制和加密传输的代理，不能直接转发此 API。

## 3. 公共端点

所有响应均为 JSON，并带 `Cache-Control: no-store` 和 `X-Content-Type-Options: nosniff`。错误响应体形如 `{"error":"..."}`。请求方法和路径不匹配时返回 `405` 并设置 `Allow`；未知路径或未公开命令返回 `404`；缺失或错误令牌、重复 `Authorization`、非回环 `Host`、带 `Origin` 的请求返回 `403`。

| 方法 | 路径 | 用途 | 请求体 |
| --- | --- | --- | --- |
| `GET` | `/api/v1/capabilities` | API 版本、端点、公开命令、保留命令、展示限制和事件列表 | 无 |
| `GET` | `/api/v1/state` | 原生完整状态快照 | 无 |
| `POST` | `/api/v1/commands/{command}` | 调用一个公开的原生功能命令 | `application/json`，直接作为该命令的 `value` |
| `POST` | `/api/v1/display` | 新建或更新一条灵动岛展示内容 | `application/json` 展示对象 |
| `DELETE` | `/api/v1/display/{id}` | 删除一条展示内容 | 无 |
| `GET` | `/api/v1/status` | 获取本地 API 管理的展示内容 | 无 |
| `GET` | `/api/v1/ws` | 升级为 WebSocket，订阅状态和操作事件 | 无（标准 WebSocket 升级请求） |

### 能力查询

`GET /api/v1/capabilities` 是获取当前服务能力的权威方式。响应的 `commands` 数组对应下面“原生命令目录”中的所有可调用命令；新增版本可能调整它。`reservedCommands` 是底层管道的进程控制命令，不能通过 HTTP 命令路由调用。`websocket.events` 列出事件流可能推送的事件名。

响应结构示意：

```json
{
  "apiVersion": 1,
  "endpoints": [
    "GET /api/v1/state",
    "POST /api/v1/commands/{command}",
    "POST /api/v1/display",
    "DELETE /api/v1/display/{id}",
    "GET /api/v1/status",
    "GET /api/v1/capabilities",
    "GET /api/v1/ws"
  ],
  "commands": ["..."],
  "reservedCommands": ["exit", "prepareUpdateExit", "restart", "ping", "heartbeat"],
  "display": {
    "fields": ["id", "title", "detail", "updatedAt"],
    "requestFields": ["id", "title", "detail"],
    "responseFields": ["id", "title", "detail", "updatedAt"],
    "maxItems": 4,
    "limits": {
      "idCharacters": 64,
      "titleCharacters": 80,
      "detailCharacters": 160,
      "requestBytes": 8192
    }
  },
  "websocket": {
    "path": "/api/v1/ws",
    "events": ["activity", "playback", "timers", "todos", "notifications", "plugins", "settings", "update", "widgets", "state", "display", "command"],
    "hello": "sent immediately after the authenticated WebSocket upgrade"
  }
}
```

### 完整状态

`GET /api/v1/state` 返回原生 `state` 管道响应，包含 DotIsle 版本、进程和数据目录信息以及模型快照（设置、待办、计时器、活动组件、通知历史、插件、设备/媒体/组件等运行状态）。字段会随 DotIsle 版本、已启用功能和设备而变化，消费者应忽略未知字段，并在缺失字段时提供默认行为。

`state.plugins` 是当前已安装插件（含禁用和出错插件）的数组，每项包含：

| 字段 | 说明 |
| --- | --- |
| `id`、`name`、`version`、`description` | 插件清单元数据；读取失败时 `name` 回退为 `id` |
| `enabled` | 是否启用；禁用插件仍保留解析后的 `views`，但不会出现在灵动岛组件、概览或桌面渲染中 |
| `error` | 空字符串表示正常；非空表示清单、state 或安装路径错误，该插件暂停活动与渲染，修复文件后约一秒内自动恢复 |
| `views` | `{"island":[...],"overview":[...],"desktop":[...]}`，各展示位置已解析的积木数组；未声明的位置为空数组 |

积木解析结果：`text` 为 `{"kind":"text","text":"..."}`；`metric` 为 `{"kind":"metric","text":"...","label":"..."}`；`progress` 为 `{"kind":"progress","label":"...","value":0.5}`；`divider` 为 `{"kind":"divider"}`。缺失的绑定值显示 `—`，进度值限制在 0–1。`pluginError` 是最近一次插件管理命令或 `plugins.json` 加载失败的消息（正常时为 `null`）。

完整状态可能包含个人内容和本机路径。只在有需要时轮询，不要无意中保存或上传响应。此端点读的是原生快照，不是 HTTP 管理的展示条目；后者由 `/api/v1/status` 提供。

### 原生命令调用

命令名放在路径中；JSON 请求体**就是**原生设置管道的 `value`，不需要额外包一层 `{"value": ...}`。对象、字符串、数字、布尔值及 `null` 都是有效 JSON；每条请求只能包含一个 JSON 值。对象字段、必填参数、范围与业务约束由对应的原生命令验证，详见下方目录和 `GET /api/v1/capabilities`。

例如切换显示状态：

```http
POST /api/v1/commands/toggleVisibility
Content-Type: application/json

{}
```

又如选择一个活动组件（该命令的原生值是字符串，而不是对象）：

```http
POST /api/v1/commands/islandSelect
Content-Type: application/json

"music"
```

请求处理顺序与错误映射：

| 状态 | 条件 |
| --- | --- |
| `403` | `Host` 非回环、带 `Origin`、缺失/重复/错误 `Authorization` |
| `405` | 路径存在但方法不匹配，响应带 `Allow` |
| `404` | 未知路径，或命令名不在 `commands` allowlist 中（在读取请求体前判断） |
| `415` | 缺少 `Content-Type: application/json`（允许带 `charset` 等参数） |
| `413` | 命令体超过 256 KiB |
| `400` | 请求体不是有效 JSON，或包含多个 JSON 值 |
| `503` | 原生管道不可达、调用失败或超过约 3 秒的桥接超时 |
| `422` | 原生响应明确 `success: false`，响应体保留原生 `message`/`error` |
| `200` | 原生命令成功（`success` 不为 `false`） |

原生管道调用在 HTTP 服务内串行执行；等待桥接调用期间不持有展示条目锁，因此慢命令不会阻塞 `/api/v1/status`、`/api/v1/display` 或并发请求。每个桥接调用受约 3 秒超时控制（插件同步步骤另有约 5 秒预算），超时后返回 `503`。业务校验失败的原生响应可能包含 `message` 或 `error`，应检查响应体中的 `success`，不能只看 HTTP 状态。

### 灵动岛展示条目

POST 相同 `id` 是更新（替换该条目的 `title`/`detail` 并刷新 `updatedAt`）；不同 `id` 创建新条目。每个字段如下：

| 字段 | 类型 | 规则 |
| --- | --- | --- |
| `id` | string | 必填；1–64 个 ASCII 字母、数字、`.`、`_` 或 `-`；不能是 `.` 或 `..` |
| `title` | string | 必填；去除首尾空白和控制字符后不能为空，最多 80 个 Unicode 字符 |
| `detail` | string | 可选，最多 160 个 Unicode 字符 |
| `updatedAt` | string | 响应和持久化字段；由服务端在每次成功 POST 时设为当前 UTC 时间（RFC 3339），请求中不接受该字段 |

请求体最多 8 KiB（在读取前检查 `Content-Length`，读取时也使用硬上限），最多同时保存 4 条。请求必须是单个 JSON 对象且不接受未知字段；字段非法、超限或格式错误返回 `400`，超出条目数量返回 `409 Conflict`。成功 POST 返回 `{"success":true,"item":{...}}`；成功 DELETE 返回 `{"success":true,"id":"..."}`；无效 ID 返回 `400`，不存在的 ID 返回 `404`。状态响应为 `{"items":[...],"count":n,"maxItems":4}`，条目包含 `updatedAt`。

展示条目写入与原生插件同步是一个带回滚的事务：

1. 在内存副本上计算新列表，不先修改已提交状态。
2. 备份 `api-display.json` 和托管插件目录中的 `manifest.json`/`state.json`。
3. 写入候选 `api-display.json` 和托管插件文件（`dotisle.local-api-display`，最多 4 条 × 2 块文本积木）。
4. 调用原生 `state` 并安装/启用插件；删除最后一条时调用 `pluginRemove` 移除托管插件。
5. 只有以上全部成功后才提交内存列表并广播事件。

任何一步失败都会恢复备份文件，不提交内存，也不留下条目占位或插件残余：磁盘写入失败返回 `500`，原生同步失败或超时返回 `503`。失败后可用相同请求安全重试；DELETE 在同步失败时条目和插件仍保持原状，因此重试同一个 DELETE 会再次执行删除。删除成功后再次 DELETE 同一 ID 因条目已不存在返回 `404`（客户端可将其视为已删除）。

```powershell
$api = Get-Content "$env:APPDATA\DotIsle\V3\api-endpoint.json" -Raw | ConvertFrom-Json
$headers = @{ Authorization = ("Bearer " + $api.token) }
$root = $api.baseUrl

# 查询 API 管理的条目
Invoke-RestMethod "$root/api/v1/status" -Headers $headers

# 新建/更新一条内容
$item = @{ id = "build"; title = "构建中"; detail = "正在编译 42%" } | ConvertTo-Json
Invoke-RestMethod "$root/api/v1/display" -Method Post -Headers $headers `
  -ContentType "application/json" -Body $item

# 删除该条目
Invoke-RestMethod "$root/api/v1/display/build" -Method Delete -Headers $headers
```

这些条目显示为插件页内的 `Local HTTP API` 插件活动，不会调用任意脚本或 HTML。数据保存在数据目录的 `api-display.json`；最后一条删除后，托管插件从 DotIsle 插件列表中移除。完整可运行示例见 `examples/local-api/`。

### WebSocket 事件流

`GET /api/v1/ws` 使用标准 WebSocket（RFC 6455）升级，地址为 `ws://127.0.0.1:<端口>/api/v1/ws`。握手请求必须带 `Authorization`（规则与 HTTP 完全相同）、回环 `Host`，并且**不能带 `Origin` 请求头**；带 `Origin` 的握手在 HTTP 层返回 `403`。浏览器和部分 WebSocket 客户端会自动发送 `Origin`，这类客户端会被拒绝；请使用不发送 `Origin` 的本机客户端（示例脚本演示了直接基于 TCP 的握手）。

升级成功后服务端立即发送一条文本 JSON 帧 `hello`：

```json
{
  "type": "hello",
  "apiVersion": 1,
  "events": ["activity", "playback", "timers", "todos", "notifications", "plugins", "settings", "update", "widgets", "state", "display", "command"],
  "timestamp": "2026-01-01T00:00:00Z",
  "state": {"version": "5.6.0", "processId": 1234}
}
```

`state` 是连接建立时最近一次观测到的完整快照；如果服务刚启动、尚未取到快照，该字段可能省略。客户端也可以随时调用 `GET /api/v1/state` 获取最新快照。

后续事件均为文本 JSON，通用结构为 `{"type":"event","event":"<事件名>","data":{...},"timestamp":"<UTC RFC3339>"}`。主要事件：

**状态差异事件**：`event` 为 `"state"`，`categories` 是受影响的分类，`changed` 是变化的顶层状态键，`data` 只包含这些键的新值：

```json
{
  "type": "event",
  "event": "state",
  "categories": ["playback"],
  "changed": ["media"],
  "data": {"media": {"title": "New Song", "artist": "Artist", "playing": true, "duration": 200}},
  "timestamp": "2026-01-01T00:00:01Z"
}
```

同一变化还会按分类发送一条或多条分类事件（`state` 分类除外），例如：

```json
{
  "type": "event",
  "event": "playback",
  "changed": ["media"],
  "data": {"media": {"title": "New Song", "artist": "Artist", "playing": true, "duration": 200}},
  "timestamp": "2026-01-01T00:00:01Z"
}
```

分类与状态键的对应关系：

| 分类 | 状态键 |
| --- | --- |
| `activity` | `activeComponent`, `components`, `dockMode`, `islandGeometry`, `compactTargetWidth`, `compactWidth`, `compactSecondary`, `compactHeight`, `taskbarMode`, `taskbarVisible`, `taskbarSuppressed`, `taskbarTopDock`, `taskbarTransparent`, `bottomOsdVisible`, `persistent`, `pendingPage`, `pendingRequestId`, `pendingCenterAction`, `gesturePractice`, `idleFallbackStatus` |
| `playback` | `media`, `musicPreview` |
| `timers` | `timers`, `timerError`, `templates`, `focusResume`, `workflowTemplateError` |
| `todos` | `todos`, `today`, `now`, `todoError` |
| `notifications` | `notificationState`, `notificationHistory`, `historyError`, `notificationVisible`, `deviceMonitoring`, `deviceVisible`, `osdVisible`, `capsuleAlertVisible`, `deviceBatteries`, `systemMetrics`, `reminderPlugins`, `hydrationToday` |
| `plugins` | `plugins`, `pluginError` |
| `update` | `softwareUpdate`, `updateChannel`, `updateSource` |
| `widgets` | `weather`, `widgetData`, `desktopWidgets`, `overviewWidgets` |
| `settings` | `settings`, `settingsDark`, `capabilities` |
| `state` | 其他未归类的状态键（只出现在 `state` 差异事件中） |

状态来源有两个：控制中心主循环把原生状态快照推给 API，API 另有约 700 毫秒一次的轮询兜底。为避免高频噪声，比较差异时忽略 `renderFrames`、计时器的 `elapsedMs`/`clock`/`progress`/`remainingMs`/`subtitle` 以及媒体 `position`。首次观测到的快照只作为基线，不产生差异事件。

**操作事件**：

- `display`：HTTP 展示条目变更，`data` 为 `{"action":"upsert","item":{...},"items":[...]}` 或 `{"action":"delete","id":"build","items":[...]}`。
- `command`：HTTP 命令调用完成（成功或失败），`data` 为 `{"command":"toggleVisibility","success":true,"reply":{...}}`；桥接失败时为 `{"command":"...","success":false,"error":"native command failed"}`。
- `plugins`：托管展示插件同步，`data` 为 `{"action":"sync","pluginId":"dotisle.local-api-display","itemCount":1}`；原生插件变化也会通过 `state` 分类事件推送。

每个连接都会收到所有事件，没有服务端过滤参数；客户端可按 `event` 字段自行筛选。每个订阅者有 64 条消息的缓冲，处理过慢时丢弃最旧消息以保留最新状态，不阻塞命令或展示请求。服务关闭时会关闭连接和事件中心；客户端应重新读取发现文件并重连。

Python 和 PowerShell 的完整订阅示例见 `examples/local-api/`。

## 4. 原生命令目录

下列名称与 `capabilities.commands` 一致。`value` 列给出 JSON 请求体格式；未列出的字段会被原生逻辑忽略或按校验拒绝。`{}` 表示不需要字段的对象（也可传 `null`，原生会按空对象处理）；`无` 表示值被忽略。所有字段最终由原生代码验证，出错时通常返回 `422` 与 `message`。实现可参照 `Cpp/island-core/src/model.cpp` 的 `Model::dispatch`、`settings.cpp` 的管道处理及 `tasks.cpp`、`focus.cpp`、`rules.cpp` 中的领域验证。

### 状态、列表、历史与诊断

| 命令 | value | 说明 |
| --- | --- | --- |
| `state` | 无 | 返回完整原生状态（与 `GET /api/v1/state` 相同的 `state` 响应） |
| `todos` | 无 | 返回 `todos` 列表和 `today` |
| `foregroundInfo` | 无 | 返回当前前台应用/窗口信息 |
| `synchronize` | 无 | 刷新显示器、系统指标采样，返回 `synchronized: true` |
| `collectLogs` | 无 | 生成诊断摘要，数据目录可写时写入 `dotisle-diagnostics.json` 并返回 `path`/`diagnostics` |
| `notificationSourceIcon` | `{"appId":"..."}`（或 `sourceId`） | 返回应用图标 `png`（测试管道为空）和 `available` |
| `historyOpen` | `{"id":"历史条目ID"}` 或 `{"sourceId":"应用标识"}` | 打开通知历史来源应用，返回 `activated` |
| `historyClear` | `{}` 或 `{"kind":"timer"\|"todo"\|"automation"\|"notice"\|"device"}` | 清空全部或指定分类通知历史，返回 `history` |

### 灵动岛显示、活动选择与预览

| 命令 | value | 说明 |
| --- | --- | --- |
| `toggleVisibility` | `{}` | 切换灵动岛显示/隐藏，返回 `enabled` |
| `expand` | `{}` | 显示并展开灵动岛，返回 `expanded: true` |
| `collapse` | `{}` | 收起灵动岛，返回 `expanded: false` |
| `islandSelect` | `"组件ID"`（字符串） | 选择活动组件，例如 `"music"`、`"focus"` 或 `"plugin:<插件ID>"`；组件不存在返回 `422` |
| `islandCycle` | `1`、`-1` 或 `{}`/`null` | 切换到下一个（默认/`1`）或上一个（`-1`）组件 |
| `islandPreview` | `{}` 或 `{"mini":false,"gap":0,"mode":0,"radius":21,"dual":false}` | 渲染当前灵动岛预览 PNG；需要灵动岛可见且未被锁定/全屏遮挡 |
| `playbackProgressPreview` | `{"width":360,"ink":0,"rail":0,"animate":true,"bar":"Normal","thumb":"Pill","thumbOn":false,"spin":false,"glow":false,"mini":false,"gap":0,"mode":0,"radius":21,"dual":false}` | 渲染播放进度条预览 PNG；样式名由原生校验 |
| `musicLayoutPreview` | `{"enabled":true,"transportTheme":"...","barStyle":"...","thumbStyle":"...","thumbEnabled":true,"thumbSpin":false}` | 渲染音乐展开布局预览，返回 `png`、`width`、`height`、`padding`、`elements`、`hasTrack` |
| `osdPreview` | `{"kind":"caps"\|"num"\|"mic"\|"touchpad","on":true}` | 显示系统状态提示预览（需开启系统提示且灵动岛可用） |
| `notificationPreview` | `{}` | 显示通知预览（需开启通知且未暂停） |
| `devicePreview` | `{"kind":"headphones"\|"speaker"\|"gamepad"\|"mouse"\|"keyboard"\|"phone"\|"volume"\|"usb","connected":true}` | 显示设备连接提醒预览（需开启设备提醒且未暂停） |
| `soundPreview` | `{"todo":false,"kind":"Soft"}` | 播放通知/待办提示音预览；`todo: true` 选择待办音效，`kind` 可选内置音效名（`Soft`、`Glass`、`Bell`、`Connect`、`Bubble`、`Bloom`、`Ripple`、`Breeze`、`Wood`、`Rise`、`Drop`、`Finish`） |
| `deviceSoundPreview` | `{"kind":"Connect"}` | 播放设备提示音预览 |

### 设置、外观、声音与自动启动

| 命令 | value | 说明 |
| --- | --- | --- |
| `update` | `{"key":"设置键","value":<新值>}` | 更新一个设置项并写入 `settings.json`；键必须在默认设置中存在且类型匹配（部分键有专门校验和联动，如 `SettingsTheme` 为 `Light`/`Dark`/`System`、`MotionDuration` 250–1200、`IslandOpacity` 25–100、`FontSize` 11–20、`CompactWidth` 140–480、`IslandModuleOrder` 数组等）；`QuickReminderHotkey` 更新全局快捷键 |
| `resetAppearance` | `{}` | 恢复 `Floating`、`FontSize`、`CompactWidth` 默认值 |
| `resetSettingsColors` | `{}` | 恢复控制中心配色默认值 |
| `resetMotion` | `{}` | 恢复动画/弹簧参数默认值 |
| `toggleNotifications` | `{}` | 开启通知或切换 `PauseNotifications` |
| `toggleAutoStart` | `{}` | 切换开机自启（非测试环境会写入注册表/启动项） |
| `soundSelect` | `{"category":"Notification"\|"Todo"\|"Device","source":"Builtin"\|"Custom","kind":"Soft"}` | 选择音效类别来源；`source: "Builtin"` 时用 `kind` 指定内置音效，`Custom` 时使用已保存的自定义 WAV |
| `resetBuiltinSounds` | `{}` | 恢复内置音效默认值 |
| `updatePersistent` | 常驻配置对象，或 `{"persistent":{...}}` | 保存常驻模式配置；`mode` 不是 `active_only` 时同时开启 `IslandKeepVisibleEnabled` |

`update` 的可用键和当前值可从 `state.settings` 读取。常见键包括 `SettingsTheme`、`IslandOpacity`、`IslandFontFamily`、`IslandSizeMode`、`IslandModuleOrder`、`MotionDuration`、`MotionCollapseDuration`、`SpringStiffness`、`ProgressBarStyle`、`TransportTheme`、`MusicExpandedLayout`、`dockMode`、`TaskbarModeEnabled`、`Floating`、`WidgetSystemEnabled`、`NotificationsEnabled`、`PauseNotifications`、`DeviceRemindersEnabled`、`TodoRemindersEnabled`、`AutoStart` 等。

### 待办与快速提醒

| 命令 | value | 说明 |
| --- | --- | --- |
| `todoSave` | `{"id":"可选ID","title":"标题","content":"备注","date":"YYYY-MM-DD","time":"HH:MM","daily":false,"color":"#F3D79B"}` | 创建或更新待办；`id` 为空时生成新 ID，已有 ID 则更新；`title` 必填 ≤120，`content` ≤2048，最多 256 条；返回 `id` 和 `todos` |
| `todoRestore` | 待办完整对象（含 `id` 及标题、日期等） | 恢复已删除待办；ID 必须不存在 |
| `todoComplete` | `{"id":"待办ID","completed":true}` | 标记完成/未完成，返回 `todos` |
| `todoDelete` | `{"id":"待办ID"}` | 删除待办，返回 `todos` |
| `todoSnooze` | `{"id":"待办ID","minutes":10\|60}` | 推迟未完成待办 10 或 60 分钟 |
| `quickReminderPreview` | `{"text":"30分钟后 喝水"}` | 解析一句话提醒，支持 `N分钟后`/`N小时后`/`今天H:mm`/`明天H:mm`/`YYYY-MM-DD H:mm`，返回 `title`、`date`、`time`、`previewToken`、`expiresAt` 等 |
| `quickReminderCommit` | `{"previewToken":"...","clientRequestId":"..."}` | 用预览令牌创建待办；相同 `clientRequestId` 幂等返回已有 `id` |

待办 ID 只允许 ASCII 字母、数字和 `-`，最多 80 字符。快速提醒预览 2 分钟内有效。

### 计时器、流程与前台规则

| 命令 | value | 说明 |
| --- | --- | --- |
| `timerCreate` | `{"mode":"countdown"\|"pomodoro"\|"stopwatch"\|"workflow","name":"名称","duration":300,"focus":1500,"rest":300,"rounds":4,"countUp":false,"startPaused":false,"todoId":"可选待办ID","stages":[{"name":"阶段","seconds":60}],"templateId":"可选模板ID"}` | 创建计时器（最多 8 个），返回 `id` 和 `timers`。`countdown` 用 `duration`（1–86400 秒）；`pomodoro` 用 `focus`（1–14400）、`rest`（1–3600）、`rounds`（1–16）；`stopwatch` 无需时长；`workflow` 用 `stages`（2–12 个阶段，每个 60–14400 秒，总计 ≤86400） |
| `timerAction` | `{"id":"计时器ID","action":"...","revision":1}` | 执行计时操作。`action` 支持 `toggle`、`pause`、`resume`、`reset`、`restart`、`lap`、`delete`、`direction`（需 `countUp` 布尔值）；流程还支持 `skip`、`end`、`extend5`、`next`、`edit`。`revision` 可选，传入时必须与当前一致 |
| `timerWorkflowEdit` | `{"id":"计时器ID","revision":1,"stages":[...]}` | 编辑运行中的流程阶段（必须保留已完成阶段和当前阶段约束），返回 `timers` |
| `workflowTemplateSave` | `{"id":"可选模板ID","name":"流程名称","stages":[{"name":"阶段","seconds":60}]}` | 保存流程模板（最多 16 个），返回 `id` 和 `templates` |
| `workflowTemplateDelete` | `"模板ID"`（字符串）或 `{"id":"模板ID"}` | 删除流程模板，返回 `templates` |
| `focusResume` | `{"generation":1,"ids":["计时器ID"]}` | 恢复锁屏时暂停的专注计时器；需开启 `FocusPauseOnLock` 且 `generation` 匹配 |
| `focusResumeDismiss` | `{}` | 关闭锁屏专注恢复提示 |
| `appRuleSave` | `{"id":"可选规则ID","name":"规则名","message":"提醒内容","executablePath":"C:\\path\\app.exe","trigger":"enter"\|"foregroundDaily","enabled":true,"cooldownMinutes":30,"thresholdMinutes":60,"revision":0}` | 创建/更新应用提醒规则（最多 32 条）；`executablePath` 必须是绝对 `.exe` 路径；`cooldownMinutes` 只能是 5/15/30/60，`thresholdMinutes` 10–240；返回 `id` 和 `rules` |
| `appRuleAction` | `{"id":"规则ID","action":"delete"\|"enable"\|"disable"\|"disableToday"\|"snoozeForeground10","revision":1}` | 操作应用提醒规则；返回 `rules` |
| `appRuleClearUsage` | `{}` | 清空应用使用时长统计，返回 `rules` |

### 桌面与概览组件

| 命令 | value | 说明 |
| --- | --- | --- |
| `widgetAdd` | `{"id":"可选","kind":"clock\|calendar\|todos\|focus\|music\|system\|...\|plugin","size":"small\|medium\|large","style":"...","config":{...},"hidden":false}` | 添加桌面组件（最多 16 个）；需要 `WidgetSystemEnabled`。`kind: "plugin"` 时 `config.pluginId` 必须是已启用、无错误且声明了桌面视图的插件；返回 `id` 和 `desktopWidgets` |
| `widgetUpdate` | `{"id":"组件ID","size":"medium","config":{...},"configPatch":{...},...}` | 更新桌面组件字段；`configPatch` 会合并进现有 `config`；`revision` 自增；返回 `desktopWidgets` |
| `widgetRemove` | `{"id":"组件ID"}` 或 `"组件ID"` | 移除桌面组件，返回 `desktopWidgets` |
| `widgetLaunch` | `{"id":"概览或桌面组件ID"}` | 打开概览/桌面 `launcher` 组件配置的 `target`（`https://`/`http://` 网页或绝对路径）；测试管道返回 `launched:false, skippedForTest:true`，正常返回 `launched:true` |
| `widgetVolume` | `{"step":0-10,"mute":false}` | 调整系统音量：`step` 以 5 为基准（0 减小、10 增大），`mute` 切换静音 |
| `overviewWidgetSet` | `{"kind":"weather"\|"note"\|"anniversary"\|"schedule"\|"worldClock"\|"storage"\|"launcher","config":{...}}` | 新增或更新概览组件（最多 32 个）；`weather` 的 `config.city` 必填，仅同步天气城市，快照会自动暴露 `overview-weather` 概览项；其他配置字段 `title` ≤60、`text` ≤500、`date` ≤10、`deadline` ≤16、`city` ≤100、`drive` ≤3、`target` ≤2048；返回 `overviewWidgets` 和 `message` |
| `overviewWidgetRemove` | `{"kind":"weather"\|"note"\|"anniversary"\|"schedule"\|"worldClock"\|"storage"\|"launcher"}` | 移除该类型的概览组件（`weather` 同时清空天气城市），返回 `overviewWidgets` 和 `message` |

### 扩展、提醒与 AI 额度

| 命令 | value | 说明 |
| --- | --- | --- |
| `extensionSetEnabled` | `{"id":"mail"\|"widgets"\|"quota"\|"hydration"\|"sedentary","enabled":true}` | 启用/停用扩展；`widgets` 控制 `WidgetSystemEnabled`（停用后快照不暴露桌面组件且拒绝 `widgetAdd`），`quota` 控制 AI 额度监控，`hydration`/`sedentary` 更新提醒插件配置 |
| `reminderPluginConfigure` | `{"id":"hydration"\|"sedentary","enabled":true,"minutes":60,"goalMl":2000,"dailyGoalMl":2000,"servingMl":250}` | 配置喝水/久坐提醒；`minutes` 1–1440，`goalMl`/`dailyGoalMl` 200–10000，`servingMl` 50–2000；返回 `reminderPlugins` |
| `hydrationRecord` | `{}` | 记录一次喝水（按 `servingMl` 累计），返回 `hydrationToday` 和 `message` |
| `aiQuotaConfigure` | 要合并进 `AiQuotaMonitor` 的对象，例如 `{"enabled":true,"codex":true,"claude":true}` | 逐键合并 AI 额度监控配置 |
| `aiQuotaRefresh` | `{}` | 触发 AI 额度刷新，返回 `aiQuota` |
| `aiQuotaSourceAdd` | `{"id":"来源ID","provider":"...","site":"...","name":"...","agent":"可选"}` | 新增或替换额度来源（按 `id` 覆盖），返回 `aiQuota` |
| `aiQuotaSourceRemove` | `{"id":"来源ID"}` | 移除额度来源，返回 `aiQuota` |
| `aiQuotaSourceTrigger` | `{"id":"来源ID","agent":"..."}` | 设置来源的余额检测方式；`agent` 为空时清除，返回 `aiQuota` |
| `mailOtp` | `{"code":"123456","from":"发件人"}` | 在开启邮箱扩展和验证码提示时显示临时验证码提示 |

### 插件管理

| 命令 | value | 说明 |
| --- | --- | --- |
| `pluginInstall` | `{"path":"C:\\absolute\\plugin\\dir"}` | 安装本地插件目录（必须包含 `manifest.json` 的绝对路径，最多 32 个，相同 ID 不可重复安装）；成功返回 `message` 和最新 `plugins`；不复制或修改用户目录 |
| `pluginEnable` | `{"id":"插件ID","enabled":true}` | 启用或停用已安装插件；成功返回 `message` 和 `plugins` |
| `pluginRemove` | `{"id":"插件ID"}` | 从 `plugins.json` 移除插件（不删除用户插件目录）；不存在时仍返回成功和提示；返回 `message` 和 `plugins` |

插件格式、校验规则和渲染行为见 `docs/PLUGIN-DEVELOPMENT.md`。

### 媒体及应用集成

| 命令 | value | 说明 |
| --- | --- | --- |
| `media` | `{"action":"toggle"\|"previous"\|"next"\|"seek","seconds":30}` | 控制当前媒体；`seek` 需要非负 `seconds`；成功响应可能为 `pending:true` 并包含 `commandId`，表示动作已排队 |
| `favorite` | `{"invoke":true}` 或 `{}` | 收藏当前网易云音乐曲目（`invoke:false` 可只执行不打开界面），返回 `success` 和 `message` |
| `neteaseEnableSilent` | `{}` | 返回启用精确进度同步的提示信息 |
| `toggleMicMute` | `{}` | 切换麦克风静音，返回 `micMuted` |
| `wechatWarningConfirm` | `{}` | 确认并开启微信任务栏消息提示 |
| `wechatWarningCancel` | `{}` | 取消微信提示设置 |
| `wechatWarningOpen` | `{}` | 打开相关设置/应用入口 |

### 更新与天气

| 命令 | value | 说明 |
| --- | --- | --- |
| `updateChannel` | `"stable"`/`"beta"` 或 `{"channel":"stable"}` | 切换更新渠道，返回 `updateChannel` 和 `message` |
| `updateSource` | `"gitcode"`/`"gitee"`/`"github"` 或 `{"source":"gitcode"}` | 切换更新源，返回 `updateSource` 和 `message` |
| `updateCheck` / `checkUpdate` | `{}` | 异步检查更新，返回 `softwareUpdate` 和 `message` |
| `updateDownload` | `{}` | 开始下载更新，返回 `softwareUpdate` |
| `updateCancel` | `{}` | 取消下载，返回 `softwareUpdate` |
| `updateInstall` / `updateApply` | `{}` | 启动安装流程；成功启动时控制中心会关闭窗口，返回 `softwareUpdate` 和 `message` |
| `updateReview` | `{}` | 返回 `version`、`channel`、`source`、`releaseNotes` |
| `weatherSetCity` | `{"city":"上海"}` | 设置天气城市（1–32 字符，不能含数字，需包含中文或字母），返回 `city` |
| `weatherLocate` | `{"city":"可选"}` | 定位/刷新天气；可同时更新城市 |
| `weatherRefresh` | `{"city":"可选"}` | 刷新天气；可同时更新城市 |

`checkUpdate` → `updateCheck`、`updateApply` → `updateInstall` 在原生侧映射为同一命令。

### 页面、提示与手势教程

| 命令 | value | 说明 |
| --- | --- | --- |
| `settings` | `{"page":"可选页面","action":"可选动作","id":"可选目标ID"}` | 打开控制中心并定位页面；`action` 支持 `todoEdit`（可带待办 `id`）和 `widgetConfigure`（需组件 `id`） |
| `settingsFocus` | `{}` | 打开控制中心的专注页面 |
| `pageSeen` | `{"requestId":1}` | 告知指定页面请求已处理，清除待处理页面动作 |
| `pendingActionSeen` | `{}` | 清除待处理动作 |
| `clearError` | `{}` | 清除灵动岛错误提示 |
| `dismissNotice` | `{}` | 关闭当前临时提示 |
| `gesturePractice` | `{"id":"会话ID","action":"start"\|"finish"\|"skip"\|"cancel"}` | 开始/结束/跳过/取消手势教程会话 |
| `practiceClickExpand` | `{}` | 完成教程的点击展开步骤 |
| `practiceHoverExpand` | `{}` | 完成教程的悬停展开步骤 |
| `practiceClickCollapse` | `{}` | 完成教程的点击收起步骤 |
| `practiceHoverCollapse` | `{}` | 完成教程的悬停收起步骤 |

### 几个常见值示例

创建待办：

```json
{"title":"整理报告","content":"截止前完成","date":"2099-12-20","time":"17:30","daily":false,"color":"#F3D79B"}
```

创建番茄钟：

```json
{"mode":"pomodoro","duration":1500,"focus":1500,"rest":300,"rounds":1}
```

控制媒体：

```json
{"action":"toggle"}
```

创建流程模板并删除（两种删除格式都支持）：

```json
{"name":"深度工作","stages":[{"name":"专注","seconds":1500},{"name":"休息","seconds":300}]}
```

```json
{"id":"flow-模板ID"}
```

添加插件桌面组件：

```json
{"kind":"plugin","size":"large","config":{"pluginId":"example.hello","title":"你好，积木"}}
```

### 高影响命令提醒

开放命令刻意覆盖 UI 功能，因此并非“只读 API”。尤其注意：

- `todoDelete`、`historyClear`、`pluginRemove` 可能删除用户数据或配置；`historyClear` 可按分类清除历史。
- `updateInstall` 和别名 `updateApply` 会启动安装流程并关闭控制中心。
- `collectLogs` 会生成包含诊断信息和数据目录位置的文件/响应。
- `historyOpen`、`widgetLaunch`、`favorite`、`wechatWarningOpen` 等可激活其他应用或触发系统动作。
- `media`、`widgetVolume`、`toggleMicMute` 会控制媒体、音量或麦克风状态。
- `pluginInstall` 会让 DotIsle 加载指定本地目录中的插件清单和数据；仍受 DotIsle 插件校验规则限制。只传入可信路径。
- `mailOtp` 可将调用者提供的验证码内容显示为临时提示；不要将验证码或其他敏感值写进命令行历史和日志。

这些命令由持有令牌的一方调用。服务不提供逐命令用户确认、权限分级或撤销机制；如不需要某类能力，请勿让不可信程序获得 token。

## 5. 不对外开放的底层命令

能力响应的 `reservedCommands` 包含：

| 命令 | 不开放原因 |
| --- | --- |
| `exit`、`prepareUpdateExit` | 直接终止原生灵动岛进程 |
| `restart` | 直接创建新进程并退出当前进程 |
| `ping`、`heartbeat` | 管道保活/内部探测，不是用户功能 |

此外，所有不在 `commands` 数组中的名字都会被 HTTP 层拒绝；不能通过路径参数、JSON 字段或额外请求头绕过 allowlist。原生界面事件（如 `activateApp`、`caps`、`closeTodoIsland`、`delivered`、`devicesChanged`、`devicesReset`、`displays`、`favoriteTrack`、`idleWheelNext`/`idleWheelPrev`、`lock`/`unlock`、`num`、`placement`、`quickParse`/`quickSave`、`refresh`、`sideDock*`、`topEdgeMoveX`、`translation`）只用于窗口/UI 内部通信，不通过 HTTP 暴露；其中 `favorite`、`settings`/`update` 等公开命令提供了对应的用户功能入口。`media` 是可公开的用户功能命令，虽然原生管道有单独处理它，但它不等于上面的进程控制命令。

## 6. 编写客户端的建议

1. 每次启动控制中心后读取 `api-endpoint.json`，不要缓存旧的端口或令牌。
2. 从 `GET /api/v1/capabilities` 获取版本、路由、命令和事件能力；对命令能力使用集合检查而不是假定永久不变。
3. 需要实时更新时连接 `GET /api/v1/ws` 并按 `event` 过滤；把 `hello.state` 作为初始快照。仅需当前值时可轮询 `GET /api/v1/state`，采用合理间隔，并容忍服务退出或控制中心重启。
4. POST 命令体直接编码为 JSON 原生值；不要把 token 放入 URL、命令体或日志。WebSocket 握手同样不要把 token 放到查询参数。
5. 处理 `403`（认证/来源边界）、`404`（路径/命令不支持）、`405`（方法不匹配）、`409`（展示数量上限）、`413`（请求过大）、`415`（媒体类型不符）、`422`（原生业务失败）和 `503`（原生管道不可用或超时），读取 JSON 错误消息供诊断。
6. 对会创建、删除、更新或触发系统动作的命令采用明确的用户操作触发；避免自动重试非幂等动作。展示条目 POST/DELETE 失败时会回滚，可安全重试；HTTP 命令超时（约 3 秒）后不要盲目重复执行。
7. 绝不将这个 HTTP 服务转发或绑定到非回环网卡。

## 7. 示例与实现位置

- 外部脚本示例（PowerShell / Python：读取发现文件、推送和删除展示内容、调用命令、订阅 WebSocket 事件）：`examples/local-api/`
- 插件格式、插件即基座说明和示例插件：`docs/PLUGIN-DEVELOPMENT.md`、`examples/plugins/hello/`
- HTTP 服务、路由、动态端口、发现文件、令牌校验、展示事务与命令 allowlist：`Go/settings-center/api/service.go`
- WebSocket 事件中心、状态差异与事件分类：`Go/settings-center/api/events.go`
- 控制中心启动、快照转发及统一退出清理：`Go/settings-center/main.go`
- 原生命令转发的串行化 named-pipe 客户端（支持上下文取消）：`Go/settings-center/island/island.go` 的 `Request` / `RequestContext`
- 原生命令业务验证和快照：`Cpp/island-core/src/model.cpp`、`Cpp/island-core/src/settings.cpp` 及各领域模块
- 原生插件后端：`Cpp/island-core/src/plugins.cpp`、`Cpp/island-core/src/plugins.h`
