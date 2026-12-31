"""DotIsle 本地 HTTP API 的 Python 客户端（覆盖全部公开功能）。

模块版本与 DotIsle 主程序版本保持一致（6.0.3）。只使用标准库，适用于本机脚本。
除了按功能分组的便捷方法外，``command(name, value)`` 可调用能力表列出的任意公开命令，
``COMMANDS`` 与 ``public_commands()`` 提供完整命令目录。

用法::

    from dotisle import DotIsleClient, builtin_icon

    client = DotIsleClient(data_dir=r"C:\\DotIsle\\Data")
    client.push("demo.build", "构建完成", detail="8 个任务通过",
                icon=builtin_icon("check"), progress=1.0,
                link=r"C:\\Projects\\demo", options=["打开目录", "知道了"])
    client.media_next()
    client.timer_create(mode="countdown", name="构建计时", duration=300, start_paused=True)
    client.update_setting("SettingsTheme", "Dark")
"""
from __future__ import annotations

import base64
import json
import os
import re
import time
from collections.abc import Callable, Iterable
from pathlib import Path
from typing import Any
from urllib.error import HTTPError, URLError
from urllib.parse import quote, urlsplit
from urllib.request import HTTPRedirectHandler, ProxyHandler, Request, build_opener

__version__ = "6.0.3"
API_VERSION = 1

# 与 Go/settings-center/localapi/commands.go 的 featureCommands 保持一致。
COMMANDS: dict[str, tuple[str, ...]] = {
    "island": ("toggleVisibility", "expand", "collapse", "islandSelect", "islandCycle", "dismissNotice",
               "islandPreview", "updatePersistent", "gesturePractice", "identifyMonitors"),
    "media": ("media", "favorite", "neteaseEnableSilent", "playbackProgressPreview"),
    "timers": ("timerCreate", "timerAction", "timerWorkflowEdit", "workflowTemplateSave",
               "workflowTemplateDelete", "focusResume", "focusResumeDismiss"),
    "todos": ("todos", "todoSave", "todoRestore", "todoComplete", "todoDelete", "todoSnooze",
              "quickReminderPreview", "quickReminderCommit"),
    "notifications": ("toggleNotifications", "notificationPreview", "notificationSourceIcon", "historyClear",
                      "historyOpen", "soundPreview", "deviceSoundPreview", "devicePreview", "osdPreview",
                      "soundSelect", "resetBuiltinSounds", "appRuleSave", "appRuleAction",
                      "appRuleClearUsage", "foregroundInfo", "imConfigure", "imRefresh", "imFocus", "imDismiss"),
    "system": ("toggleMicMute", "widgetVolume", "weatherSetCity", "weatherLocate", "weatherRefresh",
               "collectLogs", "synchronize", "clearError", "usbList", "usbEject", "usbOpen",
               "systemToggleStatus", "systemToggle", "audioOutputList", "audioOutputSwitch",
               "bluetoothDeviceList", "bluetoothDeviceControl"),
    "settings": ("settings", "settingsFocus", "update", "reloadSettings", "resetMotion", "resetAppearance",
                 "resetSettingsColors", "toggleAutoStart", "hotkeyStatus", "hotkeyUpdate", "hotkeyReset"),
    "extensions": ("extensionSetEnabled", "reminderPluginConfigure", "hydrationRecord", "aiQuotaConfigure",
                   "aiQuotaRefresh", "aiQuotaSourceAdd", "aiQuotaSourceRemove", "aiQuotaSourceTrigger",
                   "aiSessionConfigure", "aiSessionRefresh", "aiSessionRespond", "aiSessionFocus",
                   "aiSessionInstallHook",
                   "calendarConfigure", "calendarRefresh", "calendarSourceAdd", "calendarSourceRemove",
                   "calendarTestSource", "calendarOpenMeeting", "mailNotify",
                   "pluginCardsRefresh", "pluginInstall", "pluginEnable", "pluginRemove", "pluginActionInvoke"),
    "widgets": ("widgetAdd", "widgetUpdate", "widgetRemove", "widgetLaunch", "widgetPeekToggle",
                "overviewWidgetSet", "overviewWidgetRemove"),
    "productivity": ("shelfAdd", "shelfRemove", "shelfClear", "shelfOpen", "shelfReveal", "shelfDragOut",
                     "shelfCopyToClipboard", "shelfPruneMissing", "shelfPruneExpired", "shelfPin",
                     "clipboardCapture", "clipboardSearch", "clipboardCopy", "clipboardPaste",
                     "clipboardDragOut", "clipboardPin", "clipboardRemove", "clipboardClear",
                     "inboxMarkRead", "inboxMarkAllRead", "inboxRemove", "inboxClear", "inboxAction",
                     "inboxRefresh"),
    "updates": ("updateChannel", "updateSource", "updateCheck", "updateDownload", "updateCancel",
                "updateReview", "updateInstall", "updateSkip", "updateUnskip"),
    "modules": ("moduleRefresh", "moduleStage", "moduleApply", "moduleCancel", "moduleRollback"),
}

BUILTIN_ICONS = (
    "check", "success", "info", "warning", "error", "fail", "download", "upload",
    "music", "bell", "star", "heart", "folder", "file", "link", "play", "pause",
    "stop", "refresh", "sync", "loading", "settings", "weather", "battery",
    "calendar", "lock", "mail", "chat", "rocket", "code", "timer", "home",
)

_ID_RE = re.compile(r"^[a-z0-9][a-z0-9.-]{0,62}[a-z0-9]$|^[a-z0-9]$")
_LOOPBACK_BASE_URL_RE = re.compile(r"^http://127\.0\.0\.1:([1-9]\d{0,4})/?$")
_IMAGE_MIMES = {".png": "image/png", ".jpg": "image/jpeg", ".jpeg": "image/jpeg",
                ".bmp": "image/bmp", ".gif": "image/gif", ".ico": "image/x-icon"}


class DotIsleError(RuntimeError):
    """HTTP 或原生校验失败。status 为 HTTP 状态码，payload 为响应 JSON。"""

    def __init__(self, message: str, status: int | None = None, payload: Any = None):
        super().__init__(message)
        self.status = status
        self.payload = payload


class _NoRedirectHandler(HTTPRedirectHandler):
    """禁止任何 30x 自动重定向，防止本机 Bearer Token 经重定向泄露到外部主机。"""

    def redirect_request(self, req: Request, fp: Any, code: int, msg: str,
                         headers: Any, newurl: str) -> Request | None:
        if fp is not None:
            try:
                fp.close()
            except OSError:
                pass
        raise DotIsleError(
            f"点屿本地 API 禁止自动跟随 HTTP {code} 重定向（已阻断以保护本机凭证）",
            status=code,
        )


_OPENER = build_opener(ProxyHandler({}), _NoRedirectHandler())


def validate_loopback_base_url(base_url: Any) -> str:
    """严格校验 baseUrl 必须为 http://127.0.0.1:<1-65535>，拒绝外部域名/IP、非 http 协议与凭据注入。"""
    if not isinstance(base_url, str) or not base_url.strip():
        raise DotIsleError("无效的 baseUrl：必须为 http://127.0.0.1:<1-65535>")
    raw = base_url.strip()
    try:
        parsed = urlsplit(raw)
    except ValueError as exc:
        raise DotIsleError("无效的 baseUrl：地址格式错误") from exc
    if parsed.scheme != "http":
        raise DotIsleError(f"不安全的 baseUrl 协议 {parsed.scheme!r}：仅允许 http://127.0.0.1:<1-65535>")
    if parsed.username is not None or parsed.password is not None or "@" in parsed.netloc:
        raise DotIsleError("不安全的 baseUrl：禁止包含用户名或密码凭据")
    if parsed.hostname != "127.0.0.1":
        raise DotIsleError(f"不安全的 baseUrl 主机 {parsed.hostname!r}：仅允许 127.0.0.1 本机回环地址")
    if parsed.query or parsed.fragment or parsed.path not in ("", "/"):
        raise DotIsleError("无效的 baseUrl：禁止包含路径、查询参数或片段")
    match = _LOOPBACK_BASE_URL_RE.match(raw)
    if not match or not raw.isascii():
        raise DotIsleError("无效的 baseUrl：必须严格符合 http://127.0.0.1:<1-65535>")
    port = int(match.group(1))
    if not 1 <= port <= 65535:
        raise DotIsleError(f"无效的 baseUrl 端口 {port}：有效范围为 1..65535")
    return f"http://127.0.0.1:{port}"


def _compact(fields: dict[str, Any]) -> dict[str, Any]:
    return {key: value for key, value in fields.items() if value is not None}


def builtin_icon(name: str) -> str:
    """返回内置图标标识。可选值见 BUILTIN_ICONS。"""
    key = name.removeprefix("builtin:")
    if key not in BUILTIN_ICONS:
        raise ValueError(f"未知内置图标: {name!r}，可选: {', '.join(BUILTIN_ICONS)}")
    return f"builtin:{key}"


def icon_from_file(path: str | os.PathLike[str]) -> str:
    """把本地图片编码为 data:image/*;base64 字符串（原始字节不超过 24000）。"""
    file = Path(path)
    mime = _IMAGE_MIMES.get(file.suffix.lower())
    if not mime:
        raise ValueError(f"不支持的图片扩展名: {file.suffix!r}")
    raw = file.read_bytes()
    if len(raw) > 24000:
        raise ValueError("图标文件超过 24000 字节，请先压缩或缩小尺寸")
    return f"data:{mime};base64," + base64.b64encode(raw).decode("ascii")


def find_endpoint(data_dir: str | os.PathLike[str] | None = None,
                  endpoint_file: str | os.PathLike[str] | None = None,
                  *,
                  portable: bool = False) -> dict[str, Any]:
    """读取 api-endpoint.json。

    默认优先检查显式参数、DOTISLE_DATA 与 %APPDATA%\\DotIsle\\V3；
    仅当显式开启 portable=True 时才回退读取当前工作目录下的 ./Data/api-endpoint.json，
    防止不可信工作目录劫持本机发现文件。
    """
    candidates: list[Path] = []
    if endpoint_file:
        candidates.append(Path(endpoint_file))
    if data_dir:
        candidates.append(Path(data_dir) / "api-endpoint.json")
    env = os.environ.get("DOTISLE_DATA")
    if env:
        candidates.append(Path(env) / "api-endpoint.json")
    appdata = os.environ.get("APPDATA")
    if appdata:
        candidates.append(Path(appdata) / "DotIsle" / "V3" / "api-endpoint.json")
    if portable:
        candidates.append(Path.cwd() / "Data" / "api-endpoint.json")
    for candidate in candidates:
        if candidate.is_file():
            discovery = json.loads(candidate.read_text(encoding="utf-8"))
            if int(discovery.get("apiVersion", 0)) != API_VERSION:
                raise DotIsleError(f"不支持的 API 版本: {discovery.get('apiVersion')!r}")
            discovery["baseUrl"] = validate_loopback_base_url(discovery.get("baseUrl"))
            return discovery
    raise FileNotFoundError("未找到 api-endpoint.json；请确认点屿已启动并传入数据目录")


class DotIsleClient:
    """点屿本地 API 客户端。token 只保存在内存中，不会被记录到日志。"""

    def __init__(self, data_dir: str | os.PathLike[str] | None = None, *,
                 endpoint: dict[str, Any] | None = None, timeout: float = 20.0,
                 portable: bool = False):
        discovery = dict(endpoint) if endpoint is not None else find_endpoint(data_dir, portable=portable)
        discovery["baseUrl"] = validate_loopback_base_url(discovery.get("baseUrl"))
        self._discovery = discovery
        self._data_dir = data_dir
        self._portable = portable
        self._auto_discover = endpoint is None
        self._timeout = timeout

    @property
    def base_url(self) -> str:
        return validate_loopback_base_url(self._discovery.get("baseUrl"))

    @property
    def version(self) -> str:
        return __version__

    def _request(self, method: str, path: str, body: Any = ...) -> Any:
        data = None
        if body is not ...:
            data = json.dumps(body, ensure_ascii=False).encode("utf-8")

        for attempt in range(2):
            url = self.base_url + path
            headers = {"Authorization": "Bearer " + str(self._discovery["token"])}
            if data is not None:
                headers["Content-Type"] = "application/json"
            request = Request(url, data=data, headers=headers, method=method)
            try:
                with _OPENER.open(request, timeout=self._timeout) as response:
                    return json.load(response)
            except HTTPError as error:
                try:
                    payload: Any = None
                    try:
                        payload = json.loads(error.read().decode("utf-8"))
                    except (OSError, UnicodeDecodeError, ValueError):
                        payload = None
                    if error.code == 403 and attempt == 0 and self._auto_discover:
                        try:
                            refreshed = find_endpoint(self._data_dir, portable=self._portable)
                        except (FileNotFoundError, OSError, ValueError, DotIsleError):
                            refreshed = None
                        if refreshed is not None and (
                            refreshed.get("token") != self._discovery.get("token")
                            or refreshed.get("baseUrl") != self._discovery.get("baseUrl")
                        ):
                            self._discovery = refreshed
                            continue
                    message = ""
                    if isinstance(payload, dict):
                        message = str(payload.get("error") or payload.get("message") or "")
                    raise DotIsleError(message or f"HTTP {error.code}", error.code, payload) from None
                finally:
                    error.close()
            except URLError as error:
                raise DotIsleError(f"无法连接点屿本地服务: {error.reason}") from None
        raise DotIsleError("请求重试后仍然失败", 403)

    # ---- 只读端点与通用调用 ----
    def capabilities(self) -> dict[str, Any]:
        return self._request("GET", "/api/v1/capabilities")

    def status(self) -> dict[str, Any]:
        return self._request("GET", "/api/v1/status")

    def state(self) -> dict[str, Any]:
        return self._request("GET", "/api/v1/state")

    def command(self, name: str, value: Any = None) -> dict[str, Any]:
        """调用任意公开功能命令（完整列表见 COMMANDS 或 capabilities()["commands"]）。"""
        if not isinstance(name, str) or not name.strip():
            raise ValueError("命令名不能为空")
        return self._request("POST", "/api/v1/commands/" + quote(name, safe=""), value)

    def public_commands(self) -> dict[str, list[str]]:
        """从能力表读取按分组排列的公开命令；旧版原生未返回分组时回退到本地目录。"""
        commands = self.capabilities().get("commands")
        if isinstance(commands, dict) and commands:
            return {str(group): [str(name) for name in names] for group, names in commands.items()}
        return {group: list(names) for group, names in COMMANDS.items()}

    def wait_state(self, predicate: Callable[[dict[str, Any]], bool] | None = None, *,
                   timeout: float = 20.0, interval: float = 0.25) -> dict[str, Any] | None:
        """轮询 state()，直到 predicate(state) 为真；未提供 predicate 时返回首个状态。超时返回 None。"""
        deadline = time.monotonic() + timeout
        while True:
            snapshot = self.state()
            if predicate is None or predicate(snapshot):
                return snapshot
            if time.monotonic() >= deadline:
                return None
            time.sleep(interval)

    # ---- 展示条目 ----
    def push(self, id: str, title: str, detail: str = "", *, ttl_seconds: int = 15,
             icon: str | None = None, progress: float | None = None,
             indeterminate: bool = False, link: str | None = None,
             url: str | None = None, path: str | None = None,
             options: Iterable[str] | None = None, activate: bool = True) -> dict[str, Any]:
        """新增或更新展示条目。

        icon 支持内置图标名（builtin_icon）、本地图片路径或 icon_from_file 生成的 base64。
        progress 为 0..1；indeterminate=True 时显示流光不确定进度条。
        link/url/path 任意一个会让展开卡片可点击打开。
        options 为 1..4 个按钮文案，点击后从 state()["apiDisplayActions"] 返回序号与文案。
        """
        if not _ID_RE.match(id) or ".." in id:
            raise ValueError("id 需为 1-64 个小写字母、数字、点或连字符，且首尾不能是点")
        if not title or len(title) > 80:
            raise ValueError("title 必填且不超过 80 个字符")
        payload: dict[str, Any] = {"id": id, "title": title, "ttlSeconds": int(ttl_seconds), "activate": bool(activate)}
        if detail:
            payload["detail"] = detail
        if icon:
            payload["icon"] = icon
        if indeterminate:
            payload["indeterminate"] = True
        elif progress is not None:
            value = float(progress)
            if not 0.0 <= value <= 1.0:
                raise ValueError("progress 需要在 0 到 1 之间")
            payload["progress"] = value
        target = link or url or path
        if target:
            payload["link"] = target
        if options is not None:
            labels = [str(item).strip() for item in options]
            if not 1 <= len(labels) <= 4 or any(not item or len(item) > 24 for item in labels):
                raise ValueError("options 需要 1 到 4 个非空文案，每项不超过 24 个字符")
            payload["options"] = labels
        return self._request("POST", "/api/v1/display", payload)

    def push_message(self, title: str, detail: str = "", *, id: str = "sdk.python", **kwargs: Any) -> dict[str, Any]:
        """便捷方法：以默认 ID sdk.python 推送一条展示。"""
        return self.push(id, title, detail, **kwargs)

    def remove(self, id: str) -> dict[str, Any]:
        if not isinstance(id, str) or not id.strip():
            raise ValueError("展示条目 id 不能为空")
        return self._request("DELETE", "/api/v1/display/" + quote(id, safe=""))

    def wait_action(self, display_id: str | None = None, *, after_sequence: int = 0,
                    timeout: float = 20.0, interval: float = 0.25) -> dict[str, Any] | None:
        """等待用户在展开卡片上点击选项。返回 {sequence,id,index,option}，超时返回 None。"""
        deadline = time.monotonic() + timeout
        while True:
            actions = self.state().get("apiDisplayActions") or []
            for event in actions:
                if int(event.get("sequence", 0)) <= after_sequence:
                    continue
                if display_id is None or event.get("id") == display_id:
                    return event
            if time.monotonic() >= deadline:
                return None
            time.sleep(interval)

    # ---- 灵动岛 ----
    def expand(self) -> dict[str, Any]:
        return self.command("expand")

    def collapse(self) -> dict[str, Any]:
        return self.command("collapse")

    def toggle_visibility(self) -> dict[str, Any]:
        return self.command("toggleVisibility")

    def set_island_state(self, state: str) -> dict[str, Any]:
        """state 为 expanded / collapsed / toggle（visible、hidden 等价于 toggle）。"""
        actions = {"expanded": "expand", "expand": "expand", "collapsed": "collapse", "collapse": "collapse",
                   "toggle": "toggleVisibility", "visible": "toggleVisibility", "hidden": "toggleVisibility"}
        name = actions.get(state.lower())
        if not name:
            raise ValueError("state 需要 expanded、collapsed 或 toggle")
        return self.command(name)

    def select_component(self, component_id: str) -> dict[str, Any]:
        """选中活动组件，例如 "music"、"todos"、"api:example.build"。"""
        return self.command("islandSelect", component_id)

    def cycle_component(self, step: int = 1) -> dict[str, Any]:
        """向前（1）或向后（-1）切换活动组件。"""
        return self.command("islandCycle", -1 if step < 0 else 1)

    def dismiss_notice(self) -> dict[str, Any]:
        return self.command("dismissNotice")

    def preview_island(self, **options: Any) -> dict[str, Any]:
        """生成灵动岛预览图（返回 png 等字段）。options 对应原生 islandPreview 参数，如 mini、gap、mode、radius、dual。"""
        return self.command("islandPreview", _compact(options))

    def update_persistent(self, config: dict[str, Any]) -> dict[str, Any]:
        """保存常驻模式配置。config 为 persistent 对象，或已包含 persistent 键的完整请求。"""
        payload = config if "persistent" in config else {"persistent": config}
        return self.command("updatePersistent", payload)

    def gesture_practice(self, practice_id: str, action: str) -> dict[str, Any]:
        """手势教程会话。action 为 start / finish / skip / cancel。"""
        return self.command("gesturePractice", {"id": practice_id, "action": action})

    def identify_monitors(self) -> dict[str, Any]:
        """请求在各显示器上短暂显示屏幕编号。"""
        return self.command("identifyMonitors")

    # ---- 媒体 ----
    def media(self, action: str, seconds: float | None = None) -> dict[str, Any]:
        """媒体控制。action 为 toggle / next / previous / seek；seek 需提供 seconds（>=0）。"""
        payload: dict[str, Any] = {"action": action}
        if seconds is not None:
            payload["seconds"] = float(seconds)
        return self.command("media", payload)

    def media_toggle(self) -> dict[str, Any]:
        return self.media("toggle")

    def media_next(self) -> dict[str, Any]:
        return self.media("next")

    def media_previous(self) -> dict[str, Any]:
        return self.media("previous")

    def media_seek(self, seconds: float) -> dict[str, Any]:
        return self.media("seek", seconds)

    def favorite(self, invoke: bool = True) -> dict[str, Any]:
        """收藏当前播放的网易云音乐曲目；invoke=False 时只读取信息不调用客户端。"""
        return self.command("favorite", {"invoke": bool(invoke)})

    def netease_enable_silent(self) -> dict[str, Any]:
        return self.command("neteaseEnableSilent")

    def preview_playback_progress(self, **options: Any) -> dict[str, Any]:
        """生成播放进度条预览图。options 如 width、ink、rail、animate、bar、thumb、thumbOn、spin、glow。"""
        return self.command("playbackProgressPreview", _compact(options))

    # ---- 计时器 / 专注 / 流程 ----
    def timer_create(self, mode: str = "countdown", name: str = "", *,
                     duration: int | None = None, focus: int | None = None, rest: int | None = None,
                     rounds: int | None = None, start_paused: bool = False, todo_id: str | None = None,
                     stages: list[dict[str, Any]] | None = None, template_id: str | None = None,
                     count_up: bool | None = None) -> dict[str, Any]:
        """创建计时器。mode 为 countdown / pomodoro / stopwatch / workflow。

        workflow 需提供 stages（2–12 个 {"name":..., "seconds":...}）；pomodoro 可提供 focus/rest/rounds。
        """
        payload: dict[str, Any] = _compact({"mode": mode, "name": name or None, "duration": duration,
                                            "focus": focus, "rest": rest, "rounds": rounds,
                                            "todoId": todo_id, "stages": stages, "templateId": template_id,
                                            "countUp": count_up})
        if start_paused:
            payload["startPaused"] = True
        return self.command("timerCreate", payload)

    def timer_action(self, timer_id: str, action: str, *, revision: float | None = None,
                     count_up: bool | None = None, **fields: Any) -> dict[str, Any]:
        """操作计时器。action 为 resume / pause / toggle / reset / restart / delete / lap / skip / end /
        extend5 / next / direction（direction 需 count_up）。提供 revision 可防止并发修改。"""
        payload = _compact({"id": timer_id, "action": action, "revision": revision, "countUp": count_up, **fields})
        return self.command("timerAction", payload)

    def timer_workflow_edit(self, timer_id: str, stages: list[dict[str, Any]], *,
                            revision: float | None = None) -> dict[str, Any]:
        return self.command("timerWorkflowEdit", _compact({"id": timer_id, "stages": stages, "revision": revision}))

    def workflow_template_save(self, name: str, stages: list[dict[str, Any]], *,
                               template_id: str | None = None) -> dict[str, Any]:
        return self.command("workflowTemplateSave", _compact({"id": template_id, "name": name, "stages": stages}))

    def workflow_template_delete(self, template_id: str) -> dict[str, Any]:
        return self.command("workflowTemplateDelete", {"id": template_id})

    def focus_resume(self, generation: int | None = None, ids: Iterable[str] | None = None) -> dict[str, Any]:
        """恢复锁屏时暂停的专注计时。未提供参数时读取 state()["focusResume"]。"""
        if generation is None or ids is None:
            pending = self.state().get("focusResume")
            if not isinstance(pending, dict):
                raise ValueError("当前没有待恢复的专注计时")
            generation = pending.get("generation", 0) if generation is None else generation
            ids = pending.get("ids", []) if ids is None else ids
        return self.command("focusResume", {"generation": generation, "ids": list(ids)})

    def focus_resume_dismiss(self) -> dict[str, Any]:
        return self.command("focusResumeDismiss")

    # ---- 待办与快速提醒 ----
    def todos(self) -> dict[str, Any]:
        """返回 {"todos": [...], "today": "YYYY-MM-DD"}。"""
        return self.command("todos")

    def todo_save(self, title: str, *, todo_id: str | None = None, content: str | None = None,
                  date: str | None = None, time: str | None = None, daily: bool | None = None,
                  color: str | None = None) -> dict[str, Any]:
        """新增或更新待办（更新时传 todo_id）。date 为 YYYY-MM-DD，time 为 HH:MM。"""
        payload = _compact({"id": todo_id or "", "title": title, "content": content, "date": date,
                            "time": time, "daily": daily, "color": color})
        return self.command("todoSave", payload)

    def todo_restore(self, task: dict[str, Any]) -> dict[str, Any]:
        """恢复一条完整待办对象（需含 id、title 等字段）。"""
        return self.command("todoRestore", task)

    def todo_complete(self, todo_id: str, completed: bool = True) -> dict[str, Any]:
        return self.command("todoComplete", {"id": todo_id, "completed": bool(completed)})

    def todo_delete(self, todo_id: str) -> dict[str, Any]:
        return self.command("todoDelete", {"id": todo_id})

    def todo_snooze(self, todo_id: str, minutes: int = 10) -> dict[str, Any]:
        """推迟提醒，minutes 只支持 10 或 60。"""
        return self.command("todoSnooze", {"id": todo_id, "minutes": minutes})

    def quick_reminder_preview(self, text: str) -> dict[str, Any]:
        """解析快速提醒文本（如“10分钟后 喝水”、“今天18:30 开会”）。"""
        return self.command("quickReminderPreview", {"text": text})

    def quick_reminder_commit(self, preview_token: str, client_request_id: str | None = None) -> dict[str, Any]:
        """提交快速提醒预览。client_request_id 用于幂等去重，省略时使用 preview_token。"""
        return self.command("quickReminderCommit", {"previewToken": preview_token,
                                                    "clientRequestId": client_request_id or preview_token})

    # ---- 通知、提示与音效 ----
    def toggle_notifications(self) -> dict[str, Any]:
        return self.command("toggleNotifications")

    def notification_preview(self) -> dict[str, Any]:
        return self.command("notificationPreview")

    def notification_source_icon(self, app_id: str) -> dict[str, Any]:
        return self.command("notificationSourceIcon", {"appId": app_id})

    def history_clear(self, kind: str = "") -> dict[str, Any]:
        """清除通知历史；kind 为空清除全部，或传 notice/todo/device 等分类。"""
        return self.command("historyClear", {"kind": kind})

    def history_open(self, history_id: str | None = None, source_id: str | None = None) -> dict[str, Any]:
        return self.command("historyOpen", _compact({"id": history_id, "sourceId": source_id}) or {})

    def sound_preview(self, todo: bool = False) -> dict[str, Any]:
        return self.command("soundPreview", {"todo": bool(todo)})

    def device_sound_preview(self) -> dict[str, Any]:
        return self.command("deviceSoundPreview")

    def device_preview(self, kind: str = "", connected: bool = True) -> dict[str, Any]:
        return self.command("devicePreview", {"kind": kind, "connected": bool(connected)})

    def osd_preview(self, kind: str = "caps", on: bool = True) -> dict[str, Any]:
        """系统提示预览。kind 为 caps / num / mic / touchpad。"""
        return self.command("osdPreview", {"kind": kind, "on": bool(on)})

    def sound_select(self, category: str, kind: str | None = None, source: str = "Builtin") -> dict[str, Any]:
        """选择音效。category 为音效类别前缀，source 为 Builtin 或 Custom。"""
        return self.command("soundSelect", _compact({"category": category, "kind": kind, "source": source}))

    def reset_builtin_sounds(self) -> dict[str, Any]:
        return self.command("resetBuiltinSounds")

    def im_configure(self, **fields: Any) -> dict[str, Any]:
        """更新 IM 消息聚合与 Windows UIA 正文读取配置。"""
        return self.command("imConfigure", _compact(fields))

    def im_refresh(self) -> dict[str, Any]:
        """刷新 IM 聚合状态并按需触发未读会话的异步 UIA 正文读取。"""
        return self.command("imRefresh")

    def im_focus(self, conversation_id: str | None = None, platform: str | None = None) -> dict[str, Any]:
        """跳回对应 IM 聊天窗口并标记该会话已读。"""
        return self.command("imFocus", _compact({"id": conversation_id, "platform": platform}))

    def im_dismiss(self, conversation_id: str | None = None, *, all: bool = False) -> dict[str, Any]:
        """忽略/已读指定 IM 会话，或清空全部未读会话。"""
        payload: dict[str, Any] = {"all": bool(all)}
        if conversation_id:
            payload["id"] = conversation_id
        return self.command("imDismiss", payload)

    def app_rule_save(self, executable_path: str, *, name: str = "", message: str = "",
                      trigger: str = "enter", enabled: bool = True, cooldown_minutes: int = 30,
                      threshold_minutes: int = 60, rule_id: str | None = None,
                      revision: float | None = None) -> dict[str, Any]:
        """新增或更新应用提醒规则。trigger 为 enter / foregroundDaily。"""
        payload = _compact({"id": rule_id, "name": name, "message": message, "executablePath": executable_path,
                            "trigger": trigger, "enabled": bool(enabled), "cooldownMinutes": cooldown_minutes,
                            "thresholdMinutes": threshold_minutes, "revision": revision})
        return self.command("appRuleSave", payload)

    def app_rule_action(self, rule_id: str, action: str, *, revision: float | None = None) -> dict[str, Any]:
        """action 为 delete / enable / disable / disableToday / snoozeForeground10。"""
        return self.command("appRuleAction", _compact({"id": rule_id, "action": action, "revision": revision}))

    def app_rule_clear_usage(self) -> dict[str, Any]:
        return self.command("appRuleClearUsage")

    def foreground_info(self) -> dict[str, Any]:
        return self.command("foregroundInfo")

    # ---- 系统 ----
    def toggle_mic_mute(self) -> dict[str, Any]:
        return self.command("toggleMicMute")

    def widget_volume(self, step: int = 5, mute: bool = False) -> dict[str, Any]:
        """调节系统音量。step 为 0–10（5 表示不变）。"""
        return self.command("widgetVolume", {"step": step, "mute": bool(mute)})

    def weather_set_city(self, city: str) -> dict[str, Any]:
        return self.command("weatherSetCity", {"city": city})

    def weather_locate(self, city: str | None = None) -> dict[str, Any]:
        return self.command("weatherLocate", _compact({"city": city}) or {})

    def weather_refresh(self, city: str | None = None) -> dict[str, Any]:
        return self.command("weatherRefresh", _compact({"city": city}) or {})

    def collect_logs(self) -> dict[str, Any]:
        """收集诊断信息并返回 diagnostics 与保存路径。"""
        return self.command("collectLogs")

    def synchronize(self) -> dict[str, Any]:
        return self.command("synchronize")

    def clear_error(self) -> dict[str, Any]:
        return self.command("clearError")

    def usb_list(self) -> dict[str, Any]:
        """列出可安全弹出的可移动 USB 卷。"""
        return self.command("usbList")

    def usb_eject(self, drive: str) -> dict[str, Any]:
        """安全弹出指定可移动盘符，例如 "E:"。系统盘与受保护盘会被拒绝。"""
        return self.command("usbEject", {"drive": drive})

    def usb_open(self, drive: str) -> dict[str, Any]:
        """在资源管理器中打开指定可移动盘符。"""
        return self.command("usbOpen", {"drive": drive})

    def system_toggle_status(self, target: str | None = None) -> dict[str, Any]:
        """查询系统快捷开关状态。target 为 bluetooth / wifi / nightLight / micMute；省略则返回全部。"""
        return self.command("systemToggleStatus", _compact({"target": target}) or {})

    def system_toggle(self, target: str, action: str | None = None, enabled: bool | None = None) -> dict[str, Any]:
        """切换系统快捷开关。action 为 toggle / enable / disable；也可直接传 enabled。"""
        payload: dict[str, Any] = {"target": target}
        if action is not None:
            payload["action"] = action
        if enabled is not None:
            payload["enabled"] = bool(enabled)
        return self.command("systemToggle", payload)

    def audio_output_list(self) -> dict[str, Any]:
        """列出可用音频输出设备。"""
        return self.command("audioOutputList")

    def audio_output_switch(self, device_id: str) -> dict[str, Any]:
        """切换默认音频输出设备。"""
        return self.command("audioOutputSwitch", {"id": device_id})

    def bluetooth_device_list(self) -> dict[str, Any]:
        """列出蓝牙音频/外设设备。"""
        return self.command("bluetoothDeviceList")

    def bluetooth_device_control(self, device_id: str, action: str, **fields: Any) -> dict[str, Any]:
        """控制蓝牙设备（如 connect / disconnect）。"""
        return self.command("bluetoothDeviceControl", _compact({"id": device_id, "action": action, **fields}))

    # ---- 设置 ----
    def open_settings(self, page: str | None = None, action: str | None = None,
                      target_id: str | None = None) -> dict[str, Any]:
        """打开控制中心指定页面，例如 page="extensions"。action 支持 widgetConfigure、todoEdit。"""
        return self.command("settings", _compact({"page": page, "action": action, "id": target_id}) or {})

    def open_focus_settings(self) -> dict[str, Any]:
        return self.command("settingsFocus")

    def update_setting(self, key: str, value: Any) -> dict[str, Any]:
        """修改一项设置，键名与类型见 state()["settings"] 或原生默认设置。"""
        return self.command("update", {"key": key, "value": value})

    def reload_settings(self) -> dict[str, Any]:
        """强制核心重新从磁盘加载 settings.json。"""
        return self.command("reloadSettings")

    def reset_motion(self) -> dict[str, Any]:
        return self.command("resetMotion")

    def reset_appearance(self) -> dict[str, Any]:
        return self.command("resetAppearance")

    def reset_settings_colors(self) -> dict[str, Any]:
        return self.command("resetSettingsColors")

    def toggle_autostart(self) -> dict[str, Any]:
        return self.command("toggleAutoStart")

    def hotkey_status(self) -> dict[str, Any]:
        """读取灵动岛全局热键绑定与最近一次注册报告。"""
        return self.command("hotkeyStatus")

    def hotkey_update(self, action: str | None = None, hotkey: str | None = None, *,
                      bindings: dict[str, str] | None = None) -> dict[str, Any]:
        """更新全局热键。可传单个 action/hotkey，或完整 bindings 映射；空字符串表示禁用。"""
        if bindings is not None:
            return self.command("hotkeyUpdate", {"bindings": dict(bindings)})
        return self.command("hotkeyUpdate", _compact({"action": action, "hotkey": hotkey}))

    def hotkey_reset(self) -> dict[str, Any]:
        """将全局热键恢复为默认绑定。"""
        return self.command("hotkeyReset")

    # ---- 扩展与插件 ----
    def extension_set_enabled(self, extension_id: str, enabled: bool) -> dict[str, Any]:
        """开关内置扩展。extension_id 为 mail / widgets / quota / hydration / sedentary / calendar。"""
        return self.command("extensionSetEnabled", {"id": extension_id, "enabled": bool(enabled)})

    def reminder_plugin_configure(self, extension_id: str, *, enabled: bool | None = None,
                                  minutes: int | None = None, goal_ml: float | None = None,
                                  daily_goal_ml: float | None = None,
                                  serving_ml: float | None = None) -> dict[str, Any]:
        """配置提醒扩展（hydration / sedentary）。"""
        payload = _compact({"id": extension_id, "enabled": enabled, "minutes": minutes, "goalMl": goal_ml,
                            "dailyGoalMl": daily_goal_ml, "servingMl": serving_ml})
        return self.command("reminderPluginConfigure", payload)

    def hydration_record(self) -> dict[str, Any]:
        return self.command("hydrationRecord")

    def ai_quota_configure(self, config: dict[str, Any]) -> dict[str, Any]:
        """按字段合并写入 AiQuotaMonitor 配置。"""
        return self.command("aiQuotaConfigure", config)

    def ai_quota_refresh(self) -> dict[str, Any]:
        return self.command("aiQuotaRefresh")

    def ai_quota_source_add(self, profile: dict[str, Any]) -> dict[str, Any]:
        """新增或替换 AI 额度来源。profile 需含 id、provider、site、name，可选 agent。"""
        return self.command("aiQuotaSourceAdd", profile)

    def ai_quota_source_remove(self, source_id: str) -> dict[str, Any]:
        return self.command("aiQuotaSourceRemove", {"id": source_id})

    def ai_quota_source_trigger(self, source_id: str, agent: str | None = None) -> dict[str, Any]:
        return self.command("aiQuotaSourceTrigger", _compact({"id": source_id, "agent": agent}))

    def ai_session_configure(self, config: dict[str, Any]) -> dict[str, Any]:
        """更新 AI 会话监控配置。"""
        return self.command("aiSessionConfigure", config)

    def ai_session_refresh(self) -> dict[str, Any]:
        """刷新 AI 会话状态。"""
        return self.command("aiSessionRefresh")

    def ai_session_respond(self, session_id: str, action: str, **fields: Any) -> dict[str, Any]:
        """审批或拒绝 AI 会话请求。"""
        return self.command("aiSessionRespond", _compact({"id": session_id, "action": action, **fields}))

    def ai_session_focus(self, session_id: str) -> dict[str, Any]:
        """聚焦 AI 会话对应的终端/编辑器窗口。"""
        return self.command("aiSessionFocus", {"id": session_id})

    def ai_session_install_hook(self, agent: str | None = None, **fields: Any) -> dict[str, Any]:
        """安装或修复 AI 会话 Hook。"""
        return self.command("aiSessionInstallHook", _compact({"agent": agent, **fields}) or {})

    def calendar_configure(self, config: dict[str, Any]) -> dict[str, Any]:
        """更新日程提醒配置。"""
        return self.command("calendarConfigure", config)

    def calendar_refresh(self) -> dict[str, Any]:
        """立即刷新日程订阅。"""
        return self.command("calendarRefresh")

    def calendar_source_add(self, source: dict[str, Any]) -> dict[str, Any]:
        """新增或更新日程来源。"""
        return self.command("calendarSourceAdd", source)

    def calendar_source_remove(self, source_id: str) -> dict[str, Any]:
        """删除日程来源。"""
        return self.command("calendarSourceRemove", {"id": source_id})

    def calendar_test_source(self, source: dict[str, Any]) -> dict[str, Any]:
        """测试日程来源连通性。"""
        return self.command("calendarTestSource", source)

    def calendar_open_meeting(self, event_id: str | None = None, url: str | None = None) -> dict[str, Any]:
        """打开当前或指定会议链接。"""
        return self.command("calendarOpenMeeting", _compact({"id": event_id, "url": url}) or {})

    def mail_notify(self, **fields: Any) -> dict[str, Any]:
        """推送或触发邮件扩展通知。"""
        return self.command("mailNotify", _compact(fields) or {})

    def plugin_cards_refresh(self) -> dict[str, Any]:
        """刷新已安装的插件卡片。"""
        return self.command("pluginCardsRefresh")

    def plugin_install(self, path: str) -> dict[str, Any]:
        return self.command("pluginInstall", {"path": path})

    def plugin_enable(self, plugin_id: str, enabled: bool = True) -> dict[str, Any]:
        return self.command("pluginEnable", {"id": plugin_id, "enabled": bool(enabled)})

    def plugin_remove(self, plugin_id: str) -> dict[str, Any]:
        return self.command("pluginRemove", {"id": plugin_id})

    def plugin_action_invoke(self, plugin_id: str, action_id: str, surface: str = "island") -> dict[str, Any]:
        """调用插件按钮声明的动作。surface 为 island / overview / desktop。"""
        return self.command("pluginActionInvoke", {"pluginId": plugin_id, "surface": surface, "actionId": action_id})

    # ---- 桌面组件与概览组件 ----
    def widget_add(self, kind: str, *, size: str | None = None, config: dict[str, Any] | None = None,
                   widget_id: str | None = None, **fields: Any) -> dict[str, Any]:
        """添加桌面组件。fields 可传其他组件字段（如 pluginId、city 等）。"""
        payload = _compact({"kind": kind, "size": size, "config": config, "id": widget_id, **fields})
        return self.command("widgetAdd", payload)

    def widget_update(self, widget_id: str, *, patch: dict[str, Any] | None = None,
                      config_patch: dict[str, Any] | None = None, **fields: Any) -> dict[str, Any]:
        """更新桌面组件。config_patch 会合并进组件现有 config。"""
        payload: dict[str, Any] = {"id": widget_id}
        if patch:
            payload.update(patch)
        payload.update(fields)
        if config_patch is not None:
            payload["configPatch"] = config_patch
        return self.command("widgetUpdate", payload)

    def widget_remove(self, widget_id: str) -> dict[str, Any]:
        return self.command("widgetRemove", {"id": widget_id})

    def widget_launch(self, widget_id: str) -> dict[str, Any]:
        """启动 launcher 类型桌面组件。"""
        return self.command("widgetLaunch", {"id": widget_id})

    def widget_peek_toggle(self) -> dict[str, Any]:
        """切换桌面小组件置顶速览（Peek）状态。"""
        return self.command("widgetPeekToggle")

    def overview_widget_set(self, kind: str, *, config: dict[str, Any] | None = None,
                            widget_id: str | None = None) -> dict[str, Any]:
        payload = _compact({"kind": kind, "config": config or {}, "id": widget_id})
        return self.command("overviewWidgetSet", payload)

    def overview_widget_remove(self, widget_id: str | None = None, kind: str | None = None) -> dict[str, Any]:
        return self.command("overviewWidgetRemove", _compact({"id": widget_id, "kind": kind}))

    # ---- 效率与生产力（文件中转站 / 剪贴板 / 通知收件箱） ----
    def shelf_add(self, paths: Iterable[str]) -> dict[str, Any]:
        """向文件中转站添加本地路径。"""
        return self.command("shelfAdd", {"paths": list(paths)})

    def shelf_remove(self, item_id: str) -> dict[str, Any]:
        return self.command("shelfRemove", {"id": item_id})

    def shelf_clear(self) -> dict[str, Any]:
        return self.command("shelfClear")

    def shelf_open(self, item_id: str) -> dict[str, Any]:
        return self.command("shelfOpen", {"id": item_id})

    def shelf_reveal(self, item_id: str) -> dict[str, Any]:
        return self.command("shelfReveal", {"id": item_id})

    def shelf_drag_out(self, item_id: str) -> dict[str, Any]:
        return self.command("shelfDragOut", {"id": item_id})

    def shelf_copy_to_clipboard(self, item_id: str) -> dict[str, Any]:
        return self.command("shelfCopyToClipboard", {"id": item_id})

    def shelf_prune_missing(self) -> dict[str, Any]:
        return self.command("shelfPruneMissing")

    def shelf_prune_expired(self) -> dict[str, Any]:
        return self.command("shelfPruneExpired")

    def shelf_pin(self, item_id: str, pinned: bool = True) -> dict[str, Any]:
        return self.command("shelfPin", {"id": item_id, "pinned": bool(pinned)})

    def clipboard_capture(self) -> dict[str, Any]:
        return self.command("clipboardCapture")

    def clipboard_search(self, query: str = "", *, limit: int | None = None) -> dict[str, Any]:
        return self.command("clipboardSearch", _compact({"query": query, "limit": limit}))

    def clipboard_copy(self, item_id: str) -> dict[str, Any]:
        return self.command("clipboardCopy", {"id": item_id})

    def clipboard_paste(self, item_id: str) -> dict[str, Any]:
        return self.command("clipboardPaste", {"id": item_id})

    def clipboard_drag_out(self, item_id: str) -> dict[str, Any]:
        return self.command("clipboardDragOut", {"id": item_id})

    def clipboard_pin(self, item_id: str, pinned: bool = True) -> dict[str, Any]:
        return self.command("clipboardPin", {"id": item_id, "pinned": bool(pinned)})

    def clipboard_remove(self, item_id: str) -> dict[str, Any]:
        return self.command("clipboardRemove", {"id": item_id})

    def clipboard_clear(self) -> dict[str, Any]:
        return self.command("clipboardClear")

    def inbox_mark_read(self, item_id: str) -> dict[str, Any]:
        return self.command("inboxMarkRead", {"id": item_id})

    def inbox_mark_all_read(self) -> dict[str, Any]:
        return self.command("inboxMarkAllRead")

    def inbox_remove(self, item_id: str) -> dict[str, Any]:
        return self.command("inboxRemove", {"id": item_id})

    def inbox_clear(self) -> dict[str, Any]:
        return self.command("inboxClear")

    def inbox_action(self, item_id: str, action: str, **fields: Any) -> dict[str, Any]:
        return self.command("inboxAction", _compact({"id": item_id, "action": action, **fields}))

    def inbox_refresh(self) -> dict[str, Any]:
        return self.command("inboxRefresh")

    # ---- 更新 ----
    def update_channel(self, channel: str) -> dict[str, Any]:
        """切换更新渠道：stable 或 beta。"""
        return self.command("updateChannel", channel)

    def update_source(self, source: str) -> dict[str, Any]:
        """切换更新源：gitcode、gitee 或 github。"""
        return self.command("updateSource", source)

    def update_check(self) -> dict[str, Any]:
        return self.command("updateCheck")

    def update_download(self) -> dict[str, Any]:
        return self.command("updateDownload")

    def update_cancel(self) -> dict[str, Any]:
        return self.command("updateCancel")

    def update_review(self) -> dict[str, Any]:
        return self.command("updateReview")

    def update_install(self) -> dict[str, Any]:
        return self.command("updateInstall")

    def update_skip(self, version: str | None = None) -> dict[str, Any]:
        """跳过指定或当前发现的更新版本。"""
        return self.command("updateSkip", _compact({"version": version}) or {})

    def update_unskip(self, version: str | None = None) -> dict[str, Any]:
        """取消跳过指定更新版本。"""
        return self.command("updateUnskip", _compact({"version": version}) or {})

    # ---- 模块热更 ----
    def module_refresh(self) -> dict[str, Any]:
        return self.command("moduleRefresh")

    def module_stage(self, module_id: str, path: str, **options: Any) -> dict[str, Any]:
        """暂存扩展模块包（需提供 module_id 与本地安装包 path）。"""
        return self.command("moduleStage", _compact({"id": module_id, "path": path, **options}))

    def module_apply(self, module_id: str, **options: Any) -> dict[str, Any]:
        return self.command("moduleApply", _compact({"id": module_id, **options}))

    def module_cancel(self, module_id: str) -> dict[str, Any]:
        return self.command("moduleCancel", {"id": module_id})

    def module_rollback(self, module_id: str) -> dict[str, Any]:
        return self.command("moduleRollback", {"id": module_id})


def connect(data_dir: str | os.PathLike[str] | None = None, **kwargs: Any) -> DotIsleClient:
    """创建客户端的简写。"""
    return DotIsleClient(data_dir, **kwargs)
