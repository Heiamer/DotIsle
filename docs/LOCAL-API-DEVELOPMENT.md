# DotIsle 本地 API 开发指南

本文面向使用 PowerShell、Python、Node.js 或其他本机程序集成 DotIsle 的开发者。API 由控制中心提供，运行在本机 IPv4 回环地址上；它既能读出灵动岛完整状态，也能把原生设置管道支持的功能命令开放给调用方。

> **重要：** API 命令可以更改设置、删除待办或历史、控制媒体、启动更新，甚至触发插件安装。连接令牌相当于控制当前 DotIsle 实例的本机凭据。只将它交给可信程序，不能把 API 代理到局域网、互联网或未经认证的服务。

## 1. 生命周期与自动发现

API 随控制中心启动，不由灵动岛原生进程单独托管。启动时执行以下步骤：

1. 删除上次运行遗留的 `api-endpoint.json`（如果存在）。
2. 绑定 `127.0.0.1` 的系统分配端口（端口 `0`），不占用固定端口。
3. 生成本次运行独有的 32 字节随机访问令牌。
4. 将地址、URL 和令牌原子写入当前数据目录下的 `api-endpoint.json`。
5. 控制中心正常退出时关闭 HTTP 服务并删除发现文件。

默认数据目录为 `%APPDATA%\DotIsle\V3`；便携版或通过 `--data-dir` 指定数据目录时，发现文件在对应数据目录中。不要把端口写死到脚本中，也不要依赖固定端口范围；每次启动都重新读取发现文件。异常终止可能留下旧文件，但旧端口/令牌对应的服务已不在运行，下次启动会先移除并重写该文件。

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

## 2. 身份验证和网络边界

每个路由（包括只读状态、能力和展示接口）都必须带一个且仅一个 `Authorization` 请求头：

将请求的 `Authorization` 头设置为 `Bearer` 认证方案、一个空格和发现文件中的 `token` 值。

服务只监听 IPv4 `127.0.0.1`，同时拒绝非回环 `Host` 和任何带 `Origin` 请求头的请求；不启用 CORS。它不提供 TLS，因为连接只在本机回环接口上。访问令牌由密码学随机源生成，并以常量时间方式校验。

这能限制非本机网络访问和普通网页跨域读取，但不是针对同一 Windows 用户下恶意程序的安全隔离：同一用户上下文的程序可能读取数据目录中的发现文件。不要将监听地址改成 `0.0.0.0` 或局域网地址；如需跨机器访问，应另行设计有身份认证、权限控制和加密传输的代理，不能直接转发此 API。

## 3. 公共端点

所有响应均为 JSON，并带 `Cache-Control: no-store`。请求方法和路径不匹配时返回 `405` 并设置 `Allow`；未知路径或未公开命令返回 `404`；缺失或错误令牌、非回环 Host、带 `Origin` 的请求返回 `403`。

| 方法 | 路径 | 用途 | 请求体 |
| --- | --- | --- | --- |
| `GET` | `/api/v1/capabilities` | API 版本、端点、公开命令、保留命令和展示字段限制 | 无 |
| `GET` | `/api/v1/state` | 原生完整状态快照 | 无 |
| `POST` | `/api/v1/commands/{command}` | 调用一个公开的原生功能命令 | `application/json`，直接作为该命令的 `value` |
| `POST` | `/api/v1/display` | 新建或更新一条灵动岛展示内容 | `application/json` 展示对象 |
| `DELETE` | `/api/v1/display/{id}` | 删除一条展示内容 | 无 |
| `GET` | `/api/v1/status` | 获取本地 API 管理的展示内容 | 无 |

### 能力查询

`GET /api/v1/capabilities` 是获取当前服务能力的权威方式。响应的 `commands` 数组对应下面“原生命令目录”中的所有可调用命令；新增版本可能调整它。`reservedCommands` 是底层管道的进程控制命令，不能通过 HTTP 命令路由调用。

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
    "GET /api/v1/capabilities"
  ],
  "commands": ["..."],
  "reservedCommands": ["exit", "prepareUpdateExit", "restart", "ping", "heartbeat"],
  "display": {
    "fields": ["id", "title", "detail"],
    "maxItems": 4,
    "limits": {
      "idCharacters": 64,
      "titleCharacters": 80,
      "detailCharacters": 160,
      "requestBytes": 8192
    }
  }
}
```

### 完整状态

`GET /api/v1/state` 返回原生 `state` 管道响应，包含 DotIsle 版本、进程和数据目录信息以及模型快照（设置、待办、计时器、活动组件、通知历史、插件、设备/媒体/组件等运行状态）。字段会随 DotIsle 版本、已启用功能和设备而变化，消费者应忽略未知字段，并在缺失字段时提供默认行为。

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

正常情况下返回原生命令响应 JSON。原生响应明确 `success: false` 时 HTTP 状态为 `422 Unprocessable Entity`；原生管道不可达或调用失败时为 `503 Service Unavailable`。无效 JSON 返回 `400`，缺少 `Content-Type: application/json` 返回 `415`，命令体超过 256 KiB 返回 `413`。业务校验失败的原生响应可能包含 `message` 或 `error`，应检查响应体中的 `success`，不能只看 HTTP 状态。

### 灵动岛展示条目

POST 相同 `id` 是更新；不同 `id` 创建新条目。每个字段如下：

| 字段 | 类型 | 规则 |
| --- | --- | --- |
| `id` | string | 必填；1–64 个 ASCII 字母、数字、`.`、`_` 或 `-` |
| `title` | string | 必填；去除首尾空白和控制字符后不能为空，最多 80 个 Unicode 字符 |
| `detail` | string | 可选，最多 160 个 Unicode 字符 |

请求体最多 8 KiB；最多同时保存 4 条。非法字段、未知字段、超限或格式错误为 `400`，超出条目数量为 `409 Conflict`。成功 POST 返回 `{"success":true,"item":{...}}`；成功 DELETE 返回 `{"success":true,"id":"..."}`；不存在的 ID 返回 `404`。状态响应为 `{"items":[...],"count":n,"maxItems":4}`。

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

这些条目显示为插件页内的 `Local HTTP API` 插件活动，不会调用任意脚本或 HTML。数据保存在数据目录的 `api-display.json`；最后一条删除后，托管插件从 DotIsle 插件列表中移除。

## 4. 原生命令目录

下列名称与 `commands` 能力数组一致。不同命令接受不同的 `value` 结构；以下分类帮助定位用途，不构成比原生验证逻辑更宽松的输入承诺。当前版本可以参照 `Cpp/island-core/src/model.cpp` 的 `Model::dispatch`、`settings.cpp` 的管道处理及 `tasks.cpp`、`focus.cpp`、`rules.cpp` 中的领域验证。

| 类别 | 命令 |
| --- | --- |
| 状态、列表、历史与诊断 | `state`, `todos`, `foregroundInfo`, `synchronize`, `collectLogs`, `notificationSourceIcon`, `historyOpen`, `historyClear` |
| 灵动岛选择、显示与预览 | `islandSelect`, `islandCycle`, `toggleVisibility`, `expand`, `islandPreview`, `playbackProgressPreview`, `musicLayoutPreview`, `osdPreview`, `notificationPreview`, `devicePreview`, `soundPreview`, `deviceSoundPreview` |
| 页面、提示与手势教程 | `settings`, `settingsFocus`, `pageSeen`, `pendingActionSeen`, `clearError`, `dismissNotice`, `gesturePractice`, `practiceClickExpand`, `practiceHoverExpand`, `practiceClickCollapse`, `practiceHoverCollapse` |
| 设置、外观、声音与自动启动 | `update`, `resetMotion`, `resetAppearance`, `resetSettingsColors`, `toggleNotifications`, `toggleAutoStart`, `soundSelect`, `resetBuiltinSounds`, `updatePersistent` |
| 待办与快速提醒 | `todoSave`, `todoRestore`, `todoComplete`, `todoDelete`, `todoSnooze`, `quickReminderPreview`, `quickReminderCommit` |
| 计时器、流程与前台规则 | `timerCreate`, `timerAction`, `timerWorkflowEdit`, `workflowTemplateSave`, `workflowTemplateDelete`, `focusResume`, `focusResumeDismiss`, `appRuleSave`, `appRuleAction`, `appRuleClearUsage` |
| 桌面与概览组件 | `widgetAdd`, `widgetUpdate`, `widgetRemove`, `widgetLaunch`, `widgetVolume`, `overviewWidgetSet`, `overviewWidgetRemove` |
| 扩展、提醒与 AI 额度 | `extensionSetEnabled`, `reminderPluginConfigure`, `hydrationRecord`, `aiQuotaConfigure`, `aiQuotaRefresh`, `aiQuotaSourceAdd`, `aiQuotaSourceRemove`, `aiQuotaSourceTrigger` |
| 插件管理 | `pluginInstall`, `pluginEnable`, `pluginRemove` |
| 媒体及应用集成 | `media`, `favorite`, `neteaseEnableSilent`, `toggleMicMute`, `wechatWarningConfirm`, `wechatWarningCancel`, `wechatWarningOpen`, `mailOtp` |
| 更新 | `updateChannel`, `updateSource`, `updateCheck`, `checkUpdate`, `updateDownload`, `updateCancel`, `updateInstall`, `updateApply`, `updateReview` |
| 天气 | `weatherSetCity`, `weatherLocate`, `weatherRefresh` |

几个常见值示例：

```json
{"title":"整理报告","content":"截止前完成","date":"2099-12-20","time":"17:30"}
```

上面可作为 `todoSave` 的对象值。计时器常用对象示例：

```json
{"mode":"pomodoro","duration":1500,"focus":1500,"rest":300,"rounds":1}
```

媒体命令对象示例：

```json
{"action":"toggle"}
```

媒体 `action` 支持 `toggle`、`previous`、`next`、`seek`；seek 还需非负的 `seconds`。原生 `media` 响应可能是 `pending` 并包含 `commandId`，这表示动作已排队，而不是播放状态已确认。

更新命令的别名 `checkUpdate` → `updateCheck`、`updateApply` → `updateInstall` 在原生侧映射。像 `islandSelect`、`islandCycle`、`workflowTemplateDelete` 这样的操作可能接受字符串或数字 JSON 值；不要一概将所有命令值都当作对象。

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

此外，所有不在 `commands` 数组中的名字都会被 HTTP 层拒绝；不能通过路径参数、JSON 字段或额外请求头绕过 allowlist。`media` 是可公开的用户功能命令，虽然原生管道有单独处理它，但它不等于上面的进程控制命令。

## 6. 编写客户端的建议

1. 每次启动控制中心后读取 `api-endpoint.json`，不要缓存旧的端口或令牌。
2. 从 `GET /api/v1/capabilities` 获取版本、路由和命令能力；对命令能力使用集合检查而不是假定永久不变。
3. `GET /api/v1/state` 是快照，不是推送订阅。按需轮询，采用合理间隔，并容忍服务退出或控制中心重启。
4. POST 命令体直接编码为 JSON 原生值；不要把 token 放入 URL、命令体或日志。
5. 处理 `403`（认证/来源边界）、`404`（路径/命令不支持）、`409`（展示数量上限）、`413`（请求过大）、`422`（原生业务失败）和 `503`（原生管道不可用），读取 JSON 错误消息供诊断。
6. 对会创建、删除、更新或触发系统动作的命令采用明确的用户操作触发；避免自动重试非幂等动作。原生管道只会在请求未完整送达时安全重试，HTTP 客户端不应在超时后盲目重复操作。
7. 绝不将这个 HTTP 服务转发或绑定到非回环网卡。

## 7. 接口实现位置

- HTTP 服务、路由、动态端口、发现文件、令牌校验和命令 allowlist：`Go/settings-center/api/service.go`
- 控制中心启动及正常关闭 API：`Go/settings-center/main.go`
- 原生命令转发的串行化 named-pipe 客户端：`Go/settings-center/island/island.go` 的 `Request`
- 原生命令业务验证和快照：`Cpp/island-core/src/model.cpp`、`Cpp/island-core/src/settings.cpp` 及各领域模块
- 数据驱动插件格式与安全边界：`docs/PLUGIN-DEVELOPMENT.md`
