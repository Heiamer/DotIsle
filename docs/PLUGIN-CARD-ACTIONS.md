# 点屿交互插件开发规范 · API v1（DotIsle 6.0.0）

想先动手试一次，见 [第一次做点屿插件](PLUGIN-QUICKSTART.md)。

## 1. 能力与文件分工

用户能在灵动岛展开卡片、控制中心概览卡片或桌面组件上点击插件提供的按钮。按钮可以直接调用点屿内置功能，也可以把点击交给独立的插件程序处理。紧凑胶囊仍用于显示和展开。开发者可以按展示位置分别配置按钮。

| 文件或接口 | 职责 | 写入者 |
| --- | --- | --- |
| `manifest.json` | 插件 ID、展示位置、积木顺序、按钮名称及动作定义 | 插件开发者 |
| `state.json` | 每次渲染时读取的数据、按钮启用状态、运行时动作参数 | 插件生产者 |
| `api-endpoint.json` | 发现本机端口和当前访问令牌 | 点屿 |
| `GET /api/v1/state` 和 WebSocket 快照 | 点屿状态、插件列表、最近的按钮事件 | 点屿 |
| `POST /api/v1/commands/{name}` | 外部程序主动调用点屿功能 | 插件程序发起请求 |

源码示例放在 `examples/plugins`，预览包中放在 `Examples`。导入目录后，点屿会读取清单和数据文件。需要联网、长期运行或处理自定义动作时，自行启动生产者进程。导入目录不会启动其中的程序。

## 2. 最小可操作插件

创建文件夹 `hello-action`，其中放一个 UTF-8 的 `manifest.json`。这个例子无需其他文件，可直接点击「开始 2 分钟」。按钮位于卡片底部，宿主创建真实的倒计时并选中原生计时卡。

```json
{
  "apiVersion": 1,
  "id": "example.hello-action",
  "name": "我的第一个交互插件",
  "version": "1.0.0",
  "views": {
    "island": [
      {"kind": "text", "text": "点击下方按钮创建点屿倒计时"},
      {
        "kind": "button",
        "id": "start",
        "label": "开始 2 分钟",
        "action": {
          "type": "command",
          "command": "timerCreate",
          "value": {"mode": "countdown", "name": "交互插件计时", "duration": 120}
        }
      }
    ]
  }
}
```

1. 打开控制中心左侧 **「插件与 API」** 点击 **「添加本地插件」**（或在「通用设置 → 扩展管理」底部点「导入插件」），选择包含清单的文件夹。
2. 在灵动岛切换到该插件并展开，点击「开始 2 分钟」。测试时也可以用 `islandSelect` 选择 `"plugin:example.hello-action"`，然后用 `expand` 展开。
3. 预期出现名为「交互插件计时」的原生倒计时。也可在 `GET /api/v1/state` 的 `timers` 数组里核对名称、ID、`running` 和 `duration`。
4. 要在概览或桌面使用相同按钮，在对应 `views.overview` 或 `views.desktop` 定义该按钮，再于「插件与 API」页对应插件卡片下方点击「添加到概览」或「添加到桌面」（6.0 桌面小组件由 Skia 硬件渲染引擎原生承接，完全兼容 `kind: "plugin"` 及其按钮点击分发）。

## 3. 按钮字段规范

| 字段 | 类型 | 要求及行为 |
| --- | --- | --- |
| `kind` | 字符串 | 固定为 `"button"` |
| `id` | 字符串 | 同一视图内唯一。1–64 个小写 ASCII 字母、数字、点或连字符。点不能位于首尾，不能有连续两个点 |
| `label` | 字符串 | 必填。去除首尾空白后为 1–24 个字符。建议用清楚、简短的动作名称 |
| `enabled` | 布尔值 | 可选，默认 `true`。设为 `false` 后始终禁用 |
| `enabledBind` | 字符串 | 可选，从 `state.json` 读取布尔值。例如 `"timer.canToggle"`。只有读到布尔 `true` 且 `enabled` 为真时才能点击 |
| `action` | 对象 | 必填。动作类型为 `command` 或 `event` |
| `action.value` | 任意 JSON 值 | 可选，缺省为 `null`。`command` 时是参数，`event` 时是自定义数据 |
| `action.valueBind` | 字符串 | 可选，仅 `command` 可用。读取 `state.json` 中的**整个值**替换 `value`。缺字段、`null` 或超过 4096 个 UTF-16 码元时禁用按钮 |

每个视图最多两个按钮。按钮占积木数，每个视图仍最多 8 块，总标准高度最多 260 DIP。按钮集中在底部的一行，按清单里的出现顺序从左往右排列，一行按 43 DIP 计入清单额度。视图正文在底栏之上。尺寸极小的桌面组件留给摘要显示，示例默认使用大尺寸。动作对象最多 4096 个 UTF-16 码元。

`bind`、`enabledBind`、`valueBind` 只查找以点分隔的 JSON 对象字段。它们支持字母、数字、下划线以及分隔点，长度 1–128。它们无法执行表达式，也没有数组下标、字符串插值或对点屿状态的隐式读取。

### A. 在点击时直接调用点屿

`action.type` 为 `"command"`，`action.command` 为下表中的名称。点屿从当前已启用插件的清单和状态解析参数，在宿主中执行。按钮可独立工作。只有动态数据或绑定参数需要生产者持续更新。

| 命令 | 最小参数示例 | 效果 |
| --- | --- | --- |
| `timerCreate` | `{"mode":"countdown","name":"示例","duration":120,"startPaused":true}` | 创建真实计时器，时长单位秒。省略 `startPaused` 时立即开始 |
| `timerAction` | `{"id":"替换为实际计时器 ID","action":"toggle"}` | 对指定计时器暂停或恢复。也可显式传 `pause`、`resume`、`reset`、`restart`、`delete` |
| `todoSave` | `{"title":"整理插件示例"}` | 创建待办。需要修改既有条目时提供实际 ID 和完整的可编辑字段 |
| `todoComplete` | `{"id":"替换为实际待办 ID","completed":true}` | 完成指定待办，`false` 可取消完成 |
| `hydrationRecord` | `null` | 记录用户设置的一次饮水量 |
| `media` | `{"action":"toggle"}` | 切换播放。也可用 `previous`、`next`，或传 `{"action":"seek","seconds":45}` 跳转。需要可用的媒体会话 |
| `expand` / `collapse` | `null` | 展开或收起灵动岛 |
| `islandSelect` | `"plugin:example.hello-action"` | 切换至指定活动。有效 ID 来自 `state.components` |

按钮支持的内置命令使用上表。外部进程能以令牌调用更广的公开 API，命令清单从 `capabilities.commands` 获取。一个按钮若需要组合多个接口、运行插件自己的代码或更新网络服务，使用下节的 `event`。

**动态暂停按钮示例。** 清单提供绑定，生产者将目标 ID 写入状态。避免将例子中的 ID 写死在真实插件中。真实 ID 来自 `timerCreate` 返回的 `id` 或 `state.timers`。

```json
{
  "kind": "button",
  "id": "toggle",
  "label": "暂停／恢复",
  "enabledBind": "timer.canToggle",
  "action": {"type": "command", "command": "timerAction", "valueBind": "timer.toggleArgs"}
}
```

```json
{
  "timer": {
    "canToggle": true,
    "toggleArgs": {"id": "clock-替换为实际ID", "action": "toggle"}
  }
}
```

可以使用 `GET /api/v1/state` 检查 `timers[].running` 来确认变化。媒体操作可能异步完成，以原生状态回执为准。内置动作失败时宿主拒绝该请求，概览会显示错误提示，展开岛卡操作会短暂显示操作反馈。

### B. 点击后交给自己的插件程序

```json
{
  "kind": "button",
  "id": "refresh",
  "label": "刷新数据",
  "action": {"type": "event", "value": {"operation": "refresh"}}
}
```

点击后，点屿将事件追加到 `GET /api/v1/state` 的 `pluginActions` 数组。同一数组也会随 WebSocket 的 `snapshot.state` 下发。

```json
{
  "sequence": 42,
  "pluginId": "example.hello-action",
  "surface": "island",
  "actionId": "refresh",
  "value": {"operation": "refresh"}
}
```

生产者按以下顺序消费。

1. 读取当前 `api-endpoint.json`，校验版本。如果使用 WebSocket，设置 `Authorization: Bearer <token>` 并省略 `Origin`。
2. 获取一份初始快照。首次启动时可以记住当前最大 `sequence`，避免重放旧点击。需要恢复未处理的动作时，由生产者持久化处理进度并使用幂等处理。
3. 从后续快照筛选 `pluginId` 与自身 ID 一致、序号大于已处理序号的事件。按 `sequence` 升序处理。举例，`actionId == "refresh"` 时读取外部数据，再原子替换 `state.json`。
4. 一个快照可能包含多个事件，相同事件也会出现在多个快照里。先去重再触发业务动作。序号在宿主运行期间递增，重启后会重新开始。托管数组只保留最近 16 条，如果消费者长时间离线或接收太慢，早期事件可能丢失。需要监听的人为动作，持续连接或低频轮询即可。
5. 如果按钮处理还要调用点屿，可以从生产者用 HTTP 调用公开命令，再把结果写回插件卡片。例子是「刷新」事件触发插件抓取数据，随后调用点屿发布一条短时展示。

`POST /api/v1/commands/pluginActionInvoke` 可供测试工具调用同一动作分发器，请求体为 `{"pluginId":"example.hello-action","surface":"island","actionId":"start"}`。允许的 `surface` 为 `island`、`overview`、`desktop`。宿主按插件 ID、位置和按钮 ID 查找实际声明，检查插件与按钮是否启用。请求体无需传动作参数。如果只是验证 UI 是否能点，需要实际点击后再检查底层状态。

## 4. 试玩完整计时示例

在预览包根目录运行以下命令。源码布局相同，示例目录换成 `examples/plugins/focus-remote`。

```powershell
python .\Examples\focus-remote\focus_remote.py --data .\Data
```

导入 `Examples\focus-remote`。点屿运行时，脚本会将「插件示例计时」的剩余时间和状态写回插件卡。点击「开始 2 分钟」会创建原生计时器并切到计时活动。切回插件卡后点击「暂停／恢复」，可看到卡片状态更新。也可从概览或桌面上操作卡片。停止脚本前用 Ctrl+C，示例将卡片按钮灰掉。

## 5. 给代码模型的任务模板

> 为 Windows 点屿 API v1 写一个可导入插件。按本文件和《点屿插件开发指南》生成一个完整文件夹，包含 UTF-8 的 manifest.json、state.json，以及需要时才加入的独立生产者。给出每个文件的完整内容、运行方式和逐步验收步骤。插件目标是【填入用途】。需要的展示位置是【island / overview / desktop】。用户在卡片上应能点击【列出动作】。内置动作优先选择表中的 command，越出表的动作用 event 交给独立程序。使用标识清晰的按钮 ID，动态参数从 state.json 绑定。调用前读取 capabilities，错误显示给用户，动作结果用实际返回信息或状态回读确认。请勿造出明文令牌、固定端口、未定义的组件或回调字段。至少验证导入、首次显示、一次真实点击、禁用时点不了、出错后的恢复。

把三份文档和 `focus-remote` 目录一起给模型。静态示例用来确认清单可导入，动态示例用来确认 API 和点击回路。遇到 422 时先检查插件、展示位置、按钮 ID 与当前启用状态，再检查命令业务参数。
