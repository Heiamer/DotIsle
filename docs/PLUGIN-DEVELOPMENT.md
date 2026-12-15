# 点屿插件 API v1 · RC1

点屿是一个可扩展的本机基座：灵动岛、概览卡片和桌面组件负责展示，插件负责提供内容与交互数据；更复杂的功能可以由独立脚本或程序通过本地 HTTP/WebSocket API 操作点屿的全部公开功能。插件不需要重新编译点屿，也不需要编写 DLL。

「插件 → 内置插件」中的久坐提醒和喝水提醒由点屿在本机调度，不使用下文的开放插件 API。两者默认关闭，须分别输入并保存 1–1440 分钟后启用。久坐提醒估算连续用机时间，锁屏或离席约 5 分钟后重新计时，不检测实际坐姿；喝水提醒累计活跃用机时间，离席时暂停。系统休眠不计时，暂停通知或手动隐藏灵动岛时不补发。重启保留设置，并开始新的计时周期。

概览的「滚动视图」同样以内置插件形式提供，默认关闭；在插件页启用后，概览顶部才会出现「卡片视图 / 滚动视图」切换。

## 插件即基座

开放插件采用数据驱动模型：插件目录包含一份 `manifest.json` 和可选的 `state.json`，用积木清单声明灵动岛、概览、桌面三个展示位置，用实时 JSON 数据填充内容。同一插件可以同时上灵动岛、概览卡片、桌面组件，不需要重编译点屿，也不用编写 DLL。Python、Node、Go、Rust 等程序均可作为独立数据生产者。点屿不会自动运行插件文件夹内的代码。

如果内置功能不够用，可以组合两种扩展方式：

1. **展示扩展（本页插件）**：外部程序写 `state.json`，通过 `manifest.json` 的积木把数据放到灵动岛、概览和桌面。适合仪表盘、状态卡、监控、倒计时信息等。
2. **功能扩展（本地 API）**：独立脚本或程序读取数据目录中的 `api-endpoint.json`，调用本地 HTTP 命令操作灵动岛的全部公开功能（显示/展开、活动切换、媒体、计时器、待办、通知、设置、主题、组件、插件、更新等），并通过 WebSocket 订阅状态变化。完整接口、命令值和错误处理见[本地 API 开发指南](LOCAL-API-DEVELOPMENT.md)，可运行脚本见 `examples/local-api/`。

本地 API 的“Local HTTP API”插件本身也使用本页的插件格式：HTTP 展示条目会写成一个普通插件（ID `dotisle.local-api-display`），因此展示扩展和功能扩展共享同一套基座。

## 两分钟运行示例

1. 将 `examples/plugins/hello` 复制到自己的固定目录。
2. 控制中心 → 插件 → 添加本地插件，选择包含 `manifest.json` 的目录。
3. 灵动岛会出现该插件活动；通过横向切换活动选择它，悬停展开。经典和 Mini 共用展开内容。
4. 在插件页点击“添加到概览”或“添加到桌面”。概览卡可照常长按排序和拖角缩放；滚动视图及信息组件的自定义目录也包含插件。
5. 在示例目录执行 `python producer.py`。示例计数与进度每秒变化；关闭生产者会停留在最后的数据。
6. 修改清单或数据后，约一秒自动刷新。停用与移除不会删除用户插件目录；移除后已有卡片显示不可用，重新安装相同 ID 可恢复。

该示例已由原生插件测试覆盖：安装后可在灵动岛选择 `plugin:example.hello` 活动，概览与桌面视图解析出对应积木，桌面组件可正常添加。

安装信息保存在用户数据目录的 `plugins.json`（默认 `%APPDATA%\DotIsle\V3\plugins.json`），由点屿主进程写入。插件文件夹保持在用户选择的原位置，移动后需要移除再添加。也可以通过本地 API 的 `pluginInstall`、`pluginEnable`、`pluginRemove` 命令管理插件。

## 清单

`manifest.json` 必须是 UTF-8 JSON 对象，最多 64 KiB。完整示例（`examples/plugins/hello/manifest.json`）：

```json
{
  "apiVersion": 1,
  "id": "example.hello",
  "name": "你好，积木",
  "version": "1.0.0",
  "description": "一份数据连接灵动岛、概览与桌面；运行 producer.py 查看实时变化。",
  "views": {
    "island": [
      {"kind": "metric", "bind": "counter", "label": "已运行秒数"},
      {"kind": "progress", "bind": "progress", "label": "这一分钟"}
    ],
    "overview": [
      {"kind": "text", "text": "让自己的想法，成为一块积木。"},
      {"kind": "metric", "bind": "counter", "label": "已运行秒数"},
      {"kind": "divider"},
      {"kind": "progress", "bind": "progress", "label": "这一分钟"}
    ],
    "desktop": [
      {"kind": "text", "text": "你好，点屿"},
      {"kind": "metric", "bind": "counter", "label": "已运行秒数"},
      {"kind": "progress", "bind": "progress", "label": "这一分钟"}
    ]
  }
}
```

配套的 `state.json` 示例：

```json
{
  "counter": 0,
  "progress": 0
}
```

清单字段规则：

- `apiVersion` 必须为数字 `1`；`views` 必须是对象，只允许 `island`、`overview`、`desktop` 三个键，值必须是数组。至少一个展示位置包含积木；未声明或为空的展示位置不会出现对应添加按钮。
- `id` 只允许小写 ASCII 字母、数字、`.`、`-`，1–64 字节，不能以点开头或结尾，也不能含 `..`。相同 ID 不允许重复安装。
- `name` 必填，去除首尾空白后 1–40 字符；`version` 必填，最多 32 字节；`description` 可选，最多 180 字符。
- 清单中的字符串不能包含控制字符；未知展示位置、未知积木类型、缺少必填字段或超限都会使安装/加载失败。

## 积木

积木按数组顺序纵向排列，使用宿主字体、材质、配色和连续曲线卡片。内容不包含 HTML、CSS、脚本或任意绘制指令。

| kind | 用途 | 字段 | 标准高度 |
| --- | --- | --- | --- |
| `text` | 一行说明 | `text` 或 `bind` | 28 DIP |
| `metric` | 主数字与下方说明 | `text` 或 `bind`，`label` | 56 DIP |
| `progress` | 说明及进度条 | `value` 或 `bind`，`label` | 40 DIP |
| `divider` | 分隔线 | 无 | 12 DIP |

每个展示位置最多 8 块，总高度不超过 260 DIP（按上表累加）。桌面默认添加大尺寸；改成较小尺寸时按可用高度缩放内容。建议小组件正文总高度保持在 100 DIP 内。文字为单行裁切，最多 160 字符；`label` 最多 40 字符。

`bind` 是插件自己的 `state.json` 中的字段路径，例如 `weather.temperature`；路径只允许字母、数字、下划线和分隔点，1–128 字符，不能以点开头/结尾或出现连续点，不支持数组、表达式或调用。绑定值可为字符串、数字或布尔值。字段缺失或类型不支持时显示 `—`。进度绑定先读取数字或可完整解析为数字的字符串，限制在 0–1；无有效数字时使用清单的 `value`（缺省为 0）。绑定文本中的控制字符会移除。

## 实时数据

`state.json` 可选，初始缺省为 `{}`。它必须是 JSON 对象，最多 128 KiB。清单最多 64 KiB。请用临时文件加原子替换写入，避免读到半份 JSON；示例生产者已演示这种写法（`state.pending.json` 后 `os.replace` 为 `state.json`）。

刷新频率最高每秒一次。插件停止更新时保留最后的文件值，宿主不会编造数据或将静态值宣称为实时读数。需要时效提示时，可以自行提供 `updatedAt`、`status` 等字段并绑定成 text。

插件不获得点屿通知、音乐、账号或文件的隐式访问权限。生产者获取自己所需的数据并写入 state。RC1 不提供宿主命令执行、自动启动生产者、网络下载插件、通知推送动作或 DLL 扩展权限。需要操作点屿功能时，请让外部程序通过本地 HTTP API 调用公开命令，而不是期待插件清单执行代码。

## 本地 HTTP API 与 WebSocket

控制中心的本地 HTTP API 会自动选择空闲端口，并在 `api-endpoint.json` 发布本次运行的地址和访问令牌。它支持完整原生状态查询、allowlist 内的全部公开功能命令、由「Local HTTP API」插件显示的自定义内容，以及 WebSocket 事件流（状态、活动切换、播放、计时器、待办、通知、插件更新、展示条目和命令结果等）。

完整接口说明、命令目录、输入格式、WebSocket 事件结构、错误处理和安全约束请见[本地 API 开发指南](LOCAL-API-DEVELOPMENT.md)。外部脚本示例位于 `examples/local-api/`（PowerShell 与 Python：推送展示、调用命令、订阅事件）。该 API 可以更改设置或触发系统操作；请妥善保护发现文件中的访问令牌。

## 安装、持久化与故障处理

- 最多安装 32 个插件，桌面组件仍遵守最多 16 个实例的限制。`plugins.json` 只保存 `id`、`path`、`enabled`；删除 `plugins.json` 会清空已安装列表（不会删除插件目录）。
- 无效 API 版本、未知积木、过大文件和无效内容会拒绝安装。安装路径必须是包含 `manifest.json` 的绝对目录；安装时只校验并记录路径，不复制或修改用户目录。
- 运行中清单或 `state.json` 损坏（包括超过 64 KiB / 128 KiB、不是有效 JSON 对象、绑定/积木校验失败等）会显示插件错误（`error` 字段非空），并暂停该插件的活动与渲染，不影响其他插件；修复文件后下一次约一秒刷新时自动恢复。
- 插件页可独立启停和移除；移除不会删除用户插件目录，已有概览或桌面卡片会显示不可用，重新安装相同 ID 可恢复。禁用插件保留解析后的视图数据，但不参与灵动岛、概览或桌面渲染。
- 通过本地 HTTP API 创建展示条目时，API 会在数据目录下生成 `api-display-plugin/` 目录并把它作为普通插件安装；最后一条展示条目删除后该插件会被移除。

内部管道协议版本仍为 1：`pluginInstall` 的 value 为 `{ "path": "绝对目录" }`，`pluginEnable` 为 `{ "id": "插件ID", "enabled": true }`，`pluginRemove` 为 `{ "id": "插件ID" }`。返回 `success` 和 `message`；成功返回最新 `plugins`。`state.plugins` 包含每项的 `id`、`name`、`version`、`description`、`enabled`、`error`，以及 `views.island`、`views.overview`、`views.desktop` 中已解析的 blocks：

```json
{
  "id": "example.hello",
  "name": "你好，积木",
  "version": "1.0.0",
  "description": "一份数据连接灵动岛、概览与桌面；运行 producer.py 查看实时变化。",
  "enabled": true,
  "error": "",
  "views": {
    "island": [
      {"kind": "metric", "text": "0", "label": "已运行秒数"},
      {"kind": "progress", "label": "这一分钟", "value": 0}
    ],
    "overview": [
      {"kind": "text", "text": "让自己的想法，成为一块积木。"},
      {"kind": "metric", "text": "0", "label": "已运行秒数"},
      {"kind": "divider"},
      {"kind": "progress", "label": "这一分钟", "value": 0}
    ],
    "desktop": [
      {"kind": "text", "text": "你好，点屿"},
      {"kind": "metric", "text": "0", "label": "已运行秒数"},
      {"kind": "progress", "label": "这一分钟", "value": 0}
    ]
  }
}
```

`text` 积木解析为 `{"kind":"text","text":"..."}`；`metric` 为 `{"kind":"metric","text":"...","label":"..."}`；`progress` 为 `{"kind":"progress","label":"...","value":0.5}`；`divider` 为 `{"kind":"divider"}`。出错插件仍保留在列表中，`error` 为非空消息，`views` 为空数组。生产者通常无需调用管道。

这些开放插件与用于点屿自身升级的内部业务 DLL 是两种契约，请勿将 DLL 当成插件目录安装。
