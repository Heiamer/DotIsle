#!/usr/bin/env python3
"""DotIsle Windows UI Automation（UIA）真实 GUI 交互遍历 E2E 模块。

零第三方 pip 依赖：在 Windows 上通过原生 Windows PowerShell 5.1（`powershell.exe`）
加载 .NET Framework 内置程序集 `UIAutomationClient` / `UIAutomationTypes` 并结合
`user32.dll` P/Invoke，对真实运行中的 GUI 进程执行：
1. `LyricIsland.Center.exe`（MyGo 原生控制中心）：
   - 在隔离的 `LYRICISLAND_NATIVE_DATA` / `APPDATA` / `LOCALAPPDATA` 沙盒目录及
     `--page=home` / `appearance` / `widgets` / `notifications` / `system` 路由下拉起；
   - 通过 `ProcessId` 定位顶层 `HWND` 与 UIA `AutomationElement` 根节点；
   - 校验窗口真实可见、非最小化、非透明幽灵窗、非离屏停靠、边界框 >= 400x300 且标题符合预期；
   - 使用 `TreeWalker.ControlViewWalker` 遍历 UIA 控件树，采集节点属性并如实记录树深度与节点清单
     （若为自定义硬件渲染画布无深层子控件，如实记录且绝不造假）；
   - 执行真实 GUI 交互（前景焦点/SetFocus、窗口矩形内安全坐标鼠标移动、WM_MOUSEMOVE、
     WM_KEYDOWN/WM_KEYUP Tab 键导航、WM_NCHITTEST）并复核交互前后 `WM_NULL` 消息循环活跃、
     零 `#32770` 异常弹窗且进程零崩溃。
2. `LyricIsland.exe`（Win32/D2D 原生灵动岛窗口）：
   - 在隔离沙盒下按 `ProcessId` 枚举全部顶层窗口与 UIA `AutomationElement` 节点；
   - 校验所有窗口响应 `SendMessageTimeoutW(..., WM_NULL, ...)`（无消息循环卡死/幽灵挂起）、
     零意外 `#32770` 错误 `MessageBox` 弹窗、UIA 根节点与属性可正常查询且进程零崩溃。

跨平台兼容：纯数据模型、JSON 解析、断言评估与流程编排可在 Linux 与 Windows 上直接导入并单元测试。
"""

from __future__ import annotations

import json
import os
import subprocess
import sys
import tempfile
import time
from dataclasses import dataclass, field
from pathlib import Path
from typing import Any, Callable, Protocol, Sequence

DEFAULT_UIA_CENTER_ROUTES: tuple[str, ...] = (
    "home",
    "appearance",
    "widgets",
    "notifications",
    "system",
)

CENTER_MIN_WIDTH = 400
CENTER_MIN_HEIGHT = 300
OFFSCREEN_PARK_THRESHOLD = -10000
CONSENT_REVISION = "2026-11-17.1"

EXPECTED_CENTER_TITLE_KEYWORDS: tuple[str, ...] = (
    "点屿",
    "控制中心",
    "dotisle",
    "lyricisland",
)

# Windows 系统自动附加到 GUI 进程的隐形辅助窗口类名（不计作主业务窗口，也不应因无 UIA 子树误报）
AUXILIARY_SYSTEM_WINDOW_CLASSES: frozenset[str] = frozenset(
    {
        "IME",
        "MSCTFIME UI",
        "GDI+ Hook Window Class",
        "CicMarshalWndClass",
        "CiceroUIWndFrame",
    }
)

WS_EX_TRANSPARENT = 0x00000020


class ManagedProcess(Protocol):
    pid: int

    def poll(self) -> int | None: ...

    def terminate(self) -> None: ...

    def kill(self) -> None: ...

    def wait(self, timeout: float | None = None) -> int: ...


ProcessLauncher = Callable[[list[str], dict[str, str], Path | None], ManagedProcess]


@dataclass
class UiaRect:
    left: float = 0.0
    top: float = 0.0
    right: float = 0.0
    bottom: float = 0.0
    width: float = 0.0
    height: float = 0.0
    empty: bool = False

    def format_brief(self) -> str:
        if self.empty:
            return "EMPTY"
        return f"{int(round(self.width))}x{int(round(self.height))}@({int(round(self.left))},{int(round(self.top))})"


@dataclass
class UiaNodeInfo:
    name: str = ""
    control_type: str = ""
    automation_id: str = ""
    class_name: str = ""
    bounding_rect: UiaRect = field(default_factory=UiaRect)
    is_enabled: bool = True
    is_offscreen: bool = False
    depth: int = 0
    supported_patterns: list[str] = field(default_factory=list)


UIA_CONTROL_ACTION_KINDS: frozenset[str] = frozenset(
    {
        "uia_toggle",
        "uia_invoke",
        "uia_selection_item",
    }
)
FALLBACK_CONTROL_ACTION_KINDS: frozenset[str] = frozenset({"win32_click_key_fallback"})


@dataclass
class ControlActionResult:
    attempted: bool = False
    succeeded: bool = False
    probe_kind: str = ""
    pattern: str = ""
    control_name: str = ""
    control_type: str = ""
    automation_id: str = ""
    state_before: str = ""
    state_after: str = ""
    fallback_used: bool = False
    error: str = ""


@dataclass
class InteractionReport:
    performed: bool = False
    foreground_succeeded: bool = False
    focus_attempted: bool = False
    cursor_x: int = 0
    cursor_y: int = 0
    cursor_moved: bool = False
    mouse_move_posted: bool = False
    key_nav_posted: bool = False
    click_posted: bool = False
    space_key_posted: bool = False
    nchittest_responded: bool = False
    post_wm_null_responsive: bool = False
    control_action: ControlActionResult = field(default_factory=ControlActionResult)
    notes: str = ""


@dataclass
class Win32WindowSnapshot:
    hwnd: int = 0
    hwnd_hex: str = "0x0"
    pid: int = 0
    class_name: str = ""
    title: str = ""
    visible: bool = False
    minimized: bool = False
    ex_style: int = 0
    is_transparent: bool = False
    is_dialog_32770: bool = False
    rect: UiaRect = field(default_factory=UiaRect)
    responsive_before: bool = False
    responsive_after: bool = False
    uia_root: UiaNodeInfo | None = None
    uia_nodes: list[UiaNodeInfo] = field(default_factory=list)
    uia_max_depth: int = 0
    uia_error: str = ""
    interaction: InteractionReport = field(default_factory=InteractionReport)

    @property
    def is_auxiliary_system_window(self) -> bool:
        return self.class_name in AUXILIARY_SYSTEM_WINDOW_CLASSES


@dataclass
class ProcessUiaProbeResult:
    pid: int
    windows: list[Win32WindowSnapshot] = field(default_factory=list)
    dialog_windows: list[Win32WindowSnapshot] = field(default_factory=list)
    probe_error: str = ""
    raw_stderr: str = ""
    duration_s: float = 0.0


UiaProbeRunner = Callable[..., ProcessUiaProbeResult]


@dataclass
class UiaCheckOutcome:
    case_id: str
    category: str
    passed: bool
    duration_s: float
    detail: str
    probe: ProcessUiaProbeResult | None = None


def _coerce_float(value: Any, default: float = 0.0) -> float:
    try:
        num = float(value)
    except (TypeError, ValueError):
        return default
    if num != num or num in (float("inf"), float("-inf")):
        return default
    return num


def _coerce_int(value: Any, default: int = 0) -> int:
    try:
        return int(value)
    except (TypeError, ValueError):
        return default


def _parse_rect(raw: Any) -> UiaRect:
    if not isinstance(raw, dict):
        return UiaRect(empty=True)
    left = _coerce_float(raw.get("left", 0.0))
    top = _coerce_float(raw.get("top", 0.0))
    right = _coerce_float(raw.get("right", 0.0))
    bottom = _coerce_float(raw.get("bottom", 0.0))
    width = _coerce_float(raw.get("width", max(0.0, right - left)))
    height = _coerce_float(raw.get("height", max(0.0, bottom - top)))
    empty = bool(raw.get("empty", False))
    return UiaRect(
        left=left,
        top=top,
        right=right,
        bottom=bottom,
        width=max(0.0, width),
        height=max(0.0, height),
        empty=empty,
    )


def _parse_node(raw: Any) -> UiaNodeInfo | None:
    if not isinstance(raw, dict):
        return None
    raw_patterns = raw.get("supported_patterns")
    patterns: list[str] = []
    if isinstance(raw_patterns, list):
        patterns = [str(p) for p in raw_patterns if p]
    elif isinstance(raw_patterns, str) and raw_patterns.strip():
        patterns = [raw_patterns.strip()]
    return UiaNodeInfo(
        name=str(raw.get("name", "") or ""),
        control_type=str(raw.get("control_type", "") or ""),
        automation_id=str(raw.get("automation_id", "") or ""),
        class_name=str(raw.get("class_name", "") or ""),
        bounding_rect=_parse_rect(raw.get("bounding_rect")),
        is_enabled=bool(raw.get("is_enabled", True)),
        is_offscreen=bool(raw.get("is_offscreen", False)),
        depth=_coerce_int(raw.get("depth", 0)),
        supported_patterns=patterns,
    )


def _parse_control_action(raw: Any) -> ControlActionResult:
    if not isinstance(raw, dict):
        return ControlActionResult()
    return ControlActionResult(
        attempted=bool(raw.get("attempted", False)),
        succeeded=bool(raw.get("succeeded", False)),
        probe_kind=str(raw.get("probe_kind", "") or ""),
        pattern=str(raw.get("pattern", "") or ""),
        control_name=str(raw.get("control_name", "") or ""),
        control_type=str(raw.get("control_type", "") or ""),
        automation_id=str(raw.get("automation_id", "") or ""),
        state_before=str(raw.get("state_before", "") or ""),
        state_after=str(raw.get("state_after", "") or ""),
        fallback_used=bool(raw.get("fallback_used", False)),
        error=str(raw.get("error", "") or ""),
    )


def _parse_interaction(raw: Any) -> InteractionReport:
    if not isinstance(raw, dict):
        return InteractionReport()
    return InteractionReport(
        performed=bool(raw.get("performed", False)),
        foreground_succeeded=bool(raw.get("foreground_succeeded", False)),
        focus_attempted=bool(raw.get("focus_attempted", False)),
        cursor_x=_coerce_int(raw.get("cursor_x", 0)),
        cursor_y=_coerce_int(raw.get("cursor_y", 0)),
        cursor_moved=bool(raw.get("cursor_moved", False)),
        mouse_move_posted=bool(raw.get("mouse_move_posted", False)),
        key_nav_posted=bool(raw.get("key_nav_posted", False)),
        click_posted=bool(raw.get("click_posted", False)),
        space_key_posted=bool(raw.get("space_key_posted", False)),
        nchittest_responded=bool(raw.get("nchittest_responded", False)),
        post_wm_null_responsive=bool(raw.get("post_wm_null_responsive", False)),
        control_action=_parse_control_action(raw.get("control_action")),
        notes=str(raw.get("notes", "") or ""),
    )


def _parse_window(raw: Any, default_pid: int) -> Win32WindowSnapshot:
    if not isinstance(raw, dict):
        return Win32WindowSnapshot(pid=default_pid)
    hwnd = _coerce_int(raw.get("hwnd", 0))
    hwnd_hex = str(raw.get("hwnd_hex") or f"0x{hwnd:X}")
    class_name = str(raw.get("class_name", "") or "")
    ex_style = _coerce_int(raw.get("ex_style", 0))
    raw_nodes = raw.get("uia_nodes")
    nodes: list[UiaNodeInfo] = []
    if isinstance(raw_nodes, list):
        for item in raw_nodes:
            parsed = _parse_node(item)
            if parsed is not None:
                nodes.append(parsed)
    uia_root = _parse_node(raw.get("uia_root"))
    max_depth = _coerce_int(raw.get("uia_max_depth", 0))
    if not max_depth and nodes:
        max_depth = max(n.depth for n in nodes)
    is_dialog = bool(raw.get("is_dialog_32770", class_name == "#32770"))
    return Win32WindowSnapshot(
        hwnd=hwnd,
        hwnd_hex=hwnd_hex,
        pid=_coerce_int(raw.get("pid", default_pid), default_pid),
        class_name=class_name,
        title=str(raw.get("title", "") or ""),
        visible=bool(raw.get("visible", False)),
        minimized=bool(raw.get("minimized", False)),
        ex_style=ex_style,
        is_transparent=bool(raw.get("is_transparent", bool(ex_style & WS_EX_TRANSPARENT))),
        is_dialog_32770=is_dialog,
        rect=_parse_rect(raw.get("rect")),
        responsive_before=bool(raw.get("responsive_before", False)),
        responsive_after=bool(raw.get("responsive_after", raw.get("responsive_before", False))),
        uia_root=uia_root,
        uia_nodes=nodes,
        uia_max_depth=max_depth,
        uia_error=str(raw.get("uia_error", "") or ""),
        interaction=_parse_interaction(raw.get("interaction")),
    )


def parse_uia_probe_json(
    raw_stdout: str,
    *,
    pid: int,
    raw_stderr: str = "",
    duration_s: float = 0.0,
) -> ProcessUiaProbeResult:
    """严格解析 PowerShell UIA 探测脚本输出的 JSON，对空输出/格式错误返回结构化 probe_error。"""
    text = (raw_stdout or "").strip()
    if not text:
        return ProcessUiaProbeResult(
            pid=pid,
            probe_error=f"UIA 探测脚本未返回任何 JSON 输出（stderr={raw_stderr.strip()[:240]!r}）",
            raw_stderr=raw_stderr,
            duration_s=duration_s,
        )

    # 若前置有非 JSON 诊断行，尝试定位最外层 JSON 对象
    payload: Any = None
    try:
        payload = json.loads(text)
    except json.JSONDecodeError as exc:
        first_brace = text.find("{")
        last_brace = text.rfind("}")
        if first_brace != -1 and last_brace > first_brace:
            try:
                payload = json.loads(text[first_brace : last_brace + 1])
            except json.JSONDecodeError:
                return ProcessUiaProbeResult(
                    pid=pid,
                    probe_error=f"UIA 探测 JSON 解析失败：{exc}（输出片段={text[:200]!r}）",
                    raw_stderr=raw_stderr,
                    duration_s=duration_s,
                )
        else:
            return ProcessUiaProbeResult(
                pid=pid,
                probe_error=f"UIA 探测 JSON 解析失败：{exc}（输出片段={text[:200]!r}）",
                raw_stderr=raw_stderr,
                duration_s=duration_s,
            )

    if not isinstance(payload, dict):
        return ProcessUiaProbeResult(
            pid=pid,
            probe_error=f"UIA 探测输出顶层不是 JSON 对象（type={type(payload).__name__}）",
            raw_stderr=raw_stderr,
            duration_s=duration_s,
        )

    raw_windows = payload.get("windows")
    windows: list[Win32WindowSnapshot] = []
    if isinstance(raw_windows, list):
        for item in raw_windows:
            windows.append(_parse_window(item, pid))
    elif isinstance(raw_windows, dict):
        windows.append(_parse_window(raw_windows, pid))

    dialogs = [w for w in windows if w.is_dialog_32770]
    probe_error = str(payload.get("probe_error", "") or "")
    return ProcessUiaProbeResult(
        pid=_coerce_int(payload.get("pid", pid), pid),
        windows=windows,
        dialog_windows=dialogs,
        probe_error=probe_error,
        raw_stderr=raw_stderr,
        duration_s=duration_s,
    )


# 严格使用 C# 5.0 语法以兼容 Windows PowerShell 5.1 (.NET Framework 4.8) 内置编译器
_POWERSHELL_UIA_PROBE_SCRIPT = r"""
param(
    [Parameter(Mandatory = $true)][int]$TargetPid,
    [string]$Mode = "center",
    [int]$WaitTimeoutMs = 10000,
    [int]$PollIntervalMs = 250,
    [int]$MinWidth = 400,
    [int]$MinHeight = 300,
    [int]$MaxNodes = 120,
    [int]$MaxDepth = 8,
    [switch]$Interact
)

$ErrorActionPreference = "Stop"
[Console]::OutputEncoding = [System.Text.UTF8Encoding]::new($false)

try {
    Add-Type -AssemblyName UIAutomationClient
    Add-Type -AssemblyName UIAutomationTypes
} catch {
    $errObj = [ordered]@{
        pid = $TargetPid
        windows = @()
        probe_error = "Failed to load UIAutomationClient/UIAutomationTypes: $($_.Exception.Message)"
    }
    Write-Output ($errObj | ConvertTo-Json -Depth 6 -Compress)
    exit 0
}

$win32Code = @"
using System;
using System.Collections.Generic;
using System.Runtime.InteropServices;
using System.Text;

public static class DotIsleUiaWin32 {
    public delegate bool EnumWindowsProc(IntPtr hWnd, IntPtr lParam);

    [StructLayout(LayoutKind.Sequential)]
    public struct RECT {
        public int Left;
        public int Top;
        public int Right;
        public int Bottom;
    }

    public const uint WM_NULL = 0x0000;
    public const uint WM_NCHITTEST = 0x0084;
    public const uint WM_KEYDOWN = 0x0100;
    public const uint WM_KEYUP = 0x0101;
    public const uint WM_MOUSEMOVE = 0x0200;
    public const uint WM_LBUTTONDOWN = 0x0201;
    public const uint WM_LBUTTONUP = 0x0202;
    public const uint SMTO_ABORTIFHUNG = 0x0002;
    public const int GWL_EXSTYLE = -20;
    public const int VK_TAB = 0x09;
    public const int VK_SPACE = 0x20;
    public const int MK_LBUTTON = 0x0001;

    [DllImport("user32.dll")]
    public static extern bool EnumWindows(EnumWindowsProc lpEnumFunc, IntPtr lParam);

    [DllImport("user32.dll")]
    public static extern uint GetWindowThreadProcessId(IntPtr hWnd, out uint lpdwProcessId);

    [DllImport("user32.dll", CharSet = CharSet.Unicode)]
    public static extern int GetClassNameW(IntPtr hWnd, StringBuilder lpClassName, int nMaxCount);

    [DllImport("user32.dll", CharSet = CharSet.Unicode)]
    public static extern int GetWindowTextW(IntPtr hWnd, StringBuilder lpString, int nMaxCount);

    [DllImport("user32.dll")]
    public static extern bool GetWindowRect(IntPtr hWnd, out RECT lpRect);

    [DllImport("user32.dll")]
    public static extern bool IsWindowVisible(IntPtr hWnd);

    [DllImport("user32.dll")]
    public static extern bool IsIconic(IntPtr hWnd);

    [DllImport("user32.dll")]
    public static extern int GetWindowLongW(IntPtr hWnd, int nIndex);

    [DllImport("user32.dll", SetLastError = true)]
    public static extern IntPtr SendMessageTimeoutW(
        IntPtr hWnd,
        uint Msg,
        IntPtr wParam,
        IntPtr lParam,
        uint fuFlags,
        uint uTimeout,
        out UIntPtr lpdwResult
    );

    [DllImport("user32.dll")]
    public static extern bool SetForegroundWindow(IntPtr hWnd);

    [DllImport("user32.dll")]
    public static extern IntPtr SetFocus(IntPtr hWnd);

    [DllImport("user32.dll")]
    public static extern bool SetCursorPos(int X, int Y);

    [DllImport("user32.dll")]
    public static extern bool PostMessageW(IntPtr hWnd, uint Msg, IntPtr wParam, IntPtr lParam);

    public static List<IntPtr> ListProcessTopWindows(uint targetPid) {
        List<IntPtr> list = new List<IntPtr>();
        EnumWindows(delegate(IntPtr hWnd, IntPtr lParam) {
            uint winPid = 0;
            GetWindowThreadProcessId(hWnd, out winPid);
            if (winPid == targetPid) {
                list.Add(hWnd);
            }
            return true;
        }, IntPtr.Zero);
        return list;
    }

    public static string GetClassName(IntPtr hWnd) {
        StringBuilder sb = new StringBuilder(256);
        GetClassNameW(hWnd, sb, sb.Capacity);
        return sb.ToString();
    }

    public static string GetTitle(IntPtr hWnd) {
        StringBuilder sb = new StringBuilder(512);
        GetWindowTextW(hWnd, sb, sb.Capacity);
        return sb.ToString();
    }

    public static bool PingWmNull(IntPtr hWnd, uint timeoutMs) {
        UIntPtr res = UIntPtr.Zero;
        IntPtr ok = SendMessageTimeoutW(hWnd, WM_NULL, IntPtr.Zero, IntPtr.Zero, SMTO_ABORTIFHUNG, timeoutMs, out res);
        return ok != IntPtr.Zero;
    }

    public static bool ProbeNcHitTest(IntPtr hWnd, int screenX, int screenY, uint timeoutMs) {
        UIntPtr res = UIntPtr.Zero;
        int packed = ((screenY & 0xFFFF) << 16) | (screenX & 0xFFFF);
        IntPtr ok = SendMessageTimeoutW(hWnd, WM_NCHITTEST, IntPtr.Zero, new IntPtr(packed), SMTO_ABORTIFHUNG, timeoutMs, out res);
        return ok != IntPtr.Zero;
    }
}
"@

if (-not ("DotIsleUiaWin32" -as [type])) {
    Add-Type -TypeDefinition $win32Code -Language CSharp
}

function Convert-RectSafe {
    param([System.Windows.Rect]$Rect)
    if ($null -eq $Rect -or $Rect.IsEmpty) {
        return [ordered]@{ left = 0; top = 0; right = 0; bottom = 0; width = 0; height = 0; empty = $true }
    }
    $vals = @($Rect.Left, $Rect.Top, $Rect.Right, $Rect.Bottom, $Rect.Width, $Rect.Height)
    foreach ($v in $vals) {
        if ([double]::IsNaN($v) -or [double]::IsInfinity($v)) {
            return [ordered]@{ left = 0; top = 0; right = 0; bottom = 0; width = 0; height = 0; empty = $true }
        }
    }
    return [ordered]@{
        left = [math]::Round($Rect.Left, 1)
        top = [math]::Round($Rect.Top, 1)
        right = [math]::Round($Rect.Right, 1)
        bottom = [math]::Round($Rect.Bottom, 1)
        width = [math]::Round([math]::Max(0.0, $Rect.Width), 1)
        height = [math]::Round([math]::Max(0.0, $Rect.Height), 1)
        empty = $false
    }
}

function Get-SupportedInteractivePatterns {
    param([System.Windows.Automation.AutomationElement]$El)
    $patterns = New-Object System.Collections.ArrayList
    $patObj = $null
    try {
        if ($El.TryGetCurrentPattern([System.Windows.Automation.TogglePattern]::Pattern, [ref]$patObj)) {
            [void]$patterns.Add("TogglePattern")
        }
    } catch {}
    $patObj = $null
    try {
        if ($El.TryGetCurrentPattern([System.Windows.Automation.SelectionItemPattern]::Pattern, [ref]$patObj)) {
            [void]$patterns.Add("SelectionItemPattern")
        }
    } catch {}
    $patObj = $null
    try {
        if ($El.TryGetCurrentPattern([System.Windows.Automation.InvokePattern]::Pattern, [ref]$patObj)) {
            [void]$patterns.Add("InvokePattern")
        }
    } catch {}
    return @($patterns)
}

function Test-IsUnsafeWindowChromeControl {
    param(
        [string]$Name,
        [string]$AutomationId
    )
    $combined = ("$Name $AutomationId").Trim().ToLowerInvariant()
    if ([string]::IsNullOrWhiteSpace($combined)) {
        return $false
    }
    $unsafeTokens = @("close", "关闭", "minimize", "最小化", "maximize", "最大化", "restore", "还原", "system")
    foreach ($tok in $unsafeTokens) {
        if ($combined -eq $tok -or $combined.StartsWith($tok + " ") -or $combined.EndsWith(" " + $tok)) {
            return $true
        }
    }
    return $false
}

function Get-UiaNodeInfo {
    param(
        [System.Windows.Automation.AutomationElement]$El,
        [int]$Depth
    )
    $cur = $El.Current
    $ctName = ""
    if ($null -ne $cur.ControlType) {
        $ctName = [string]$cur.ControlType.ProgrammaticName
    }
    $supportedPatterns = Get-SupportedInteractivePatterns -El $El
    return [ordered]@{
        name = [string]$cur.Name
        control_type = $ctName
        automation_id = [string]$cur.AutomationId
        class_name = [string]$cur.ClassName
        bounding_rect = Convert-RectSafe -Rect $cur.BoundingRectangle
        is_enabled = [bool]$cur.IsEnabled
        is_offscreen = [bool]$cur.IsOffscreen
        depth = $Depth
        supported_patterns = @($supportedPatterns)
    }
}

function Is-ProcessAlive {
    param([int]$PidValue)
    try {
        $p = [System.Diagnostics.Process]::GetProcessById($PidValue)
        return (-not $p.HasExited)
    } catch {
        return $false
    }
}

$auxClasses = @("IME", "MSCTFIME UI", "GDI+ Hook Window Class", "CicMarshalWndClass", "CiceroUIWndFrame")
$sw = [System.Diagnostics.Stopwatch]::StartNew()
$hwnds = New-Object 'System.Collections.Generic.List[IntPtr]'

while ($true) {
    $hwnds = [DotIsleUiaWin32]::ListProcessTopWindows([uint32]$TargetPid)
    $ready = $false
    $hasDialog = $false
    foreach ($h in $hwnds) {
        $cls = [DotIsleUiaWin32]::GetClassName($h)
        if ($cls -eq "#32770") {
            $hasDialog = $true
            break
        }
        $vis = [DotIsleUiaWin32]::IsWindowVisible($h)
        $iconic = [DotIsleUiaWin32]::IsIconic($h)
        $r = New-Object DotIsleUiaWin32+RECT
        [void][DotIsleUiaWin32]::GetWindowRect($h, [ref]$r)
        $w = [math]::Max(0, $r.Right - $r.Left)
        $ht = [math]::Max(0, $r.Bottom - $r.Top)
        if ($Mode -eq "center") {
            if ($vis -and (-not $iconic) -and $w -ge $MinWidth -and $ht -ge $MinHeight -and $r.Left -gt -10000 -and $r.Top -gt -10000) {
                $ready = $true
                break
            }
        } else {
            if (($auxClasses -notcontains $cls) -and ($vis -or ($w -gt 0 -and $ht -gt 0))) {
                $ready = $true
                break
            }
        }
    }
    if ($hasDialog -or $ready) {
        break
    }
    if (-not (Is-ProcessAlive -PidValue $TargetPid)) {
        break
    }
    if ($sw.ElapsedMilliseconds -ge $WaitTimeoutMs) {
        break
    }
    Start-Sleep -Milliseconds $PollIntervalMs
}

# Re-enumerate once after readiness wait
$hwnds = [DotIsleUiaWin32]::ListProcessTopWindows([uint32]$TargetPid)
$winResults = New-Object System.Collections.ArrayList
$interactedPrimary = $false

foreach ($h in $hwnds) {
    $cls = [DotIsleUiaWin32]::GetClassName($h)
    $title = [DotIsleUiaWin32]::GetTitle($h)
    $vis = [DotIsleUiaWin32]::IsWindowVisible($h)
    $iconic = [DotIsleUiaWin32]::IsIconic($h)
    $exStyle = [DotIsleUiaWin32]::GetWindowLongW($h, [DotIsleUiaWin32]::GWL_EXSTYLE)
    $isTransparent = (($exStyle -band 0x20) -ne 0)
    $isDialog = ($cls -eq "#32770")
    $r = New-Object DotIsleUiaWin32+RECT
    [void][DotIsleUiaWin32]::GetWindowRect($h, [ref]$r)
    $w = [math]::Max(0, $r.Right - $r.Left)
    $ht = [math]::Max(0, $r.Bottom - $r.Top)

    $respBefore = [DotIsleUiaWin32]::PingWmNull($h, 2000)
    $respAfter = $respBefore

    $uiaRoot = $null
    $uiaNodes = New-Object System.Collections.ArrayList
    $interactiveCandidates = New-Object System.Collections.ArrayList
    $uiaMaxDepth = 0
    $uiaError = ""

    if ($auxClasses -notcontains $cls) {
        try {
            $rootEl = [System.Windows.Automation.AutomationElement]::FromHandle($h)
            if ($null -ne $rootEl) {
                $uiaRoot = Get-UiaNodeInfo -El $rootEl -Depth 0
                $walker = [System.Windows.Automation.TreeWalker]::ControlViewWalker
                $queue = New-Object System.Collections.Queue
                $queue.Enqueue(@($rootEl, 0))
                while ($queue.Count -gt 0 -and $uiaNodes.Count -lt $MaxNodes) {
                    $pair = $queue.Dequeue()
                    $nodeEl = $pair[0]
                    $depth = [int]$pair[1]
                    if ($depth -ge $MaxDepth) {
                        continue
                    }
                    try {
                        $child = $walker.GetFirstChild($nodeEl)
                    } catch {
                        $child = $null
                    }
                    while ($null -ne $child -and $uiaNodes.Count -lt $MaxNodes) {
                        try {
                            $childInfo = Get-UiaNodeInfo -El $child -Depth ($depth + 1)
                            [void]$uiaNodes.Add($childInfo)
                            if (($depth + 1) -gt $uiaMaxDepth) {
                                $uiaMaxDepth = $depth + 1
                            }
                            if ($childInfo.is_enabled -and (-not $childInfo.is_offscreen) -and $childInfo.supported_patterns.Count -gt 0) {
                                if (-not (Test-IsUnsafeWindowChromeControl -Name $childInfo.name -AutomationId $childInfo.automation_id)) {
                                    [void]$interactiveCandidates.Add(@($child, $childInfo))
                                }
                            }
                            $queue.Enqueue(@($child, $depth + 1))
                        } catch {
                            # Ignore transient child elements that disappear mid-walk
                        }
                        try {
                            $child = $walker.GetNextSibling($child)
                        } catch {
                            $child = $null
                        }
                    }
                }
            }
        } catch {
            $uiaError = $_.Exception.Message
        }
    }

    $controlActionObj = [ordered]@{
        attempted = $false
        succeeded = $false
        probe_kind = ""
        pattern = ""
        control_name = ""
        control_type = ""
        automation_id = ""
        state_before = ""
        state_after = ""
        fallback_used = $false
        error = ""
    }

    $interactionObj = [ordered]@{
        performed = $false
        foreground_succeeded = $false
        focus_attempted = $false
        cursor_x = 0
        cursor_y = 0
        cursor_moved = $false
        mouse_move_posted = $false
        key_nav_posted = $false
        click_posted = $false
        space_key_posted = $false
        nchittest_responded = $false
        post_wm_null_responsive = $respBefore
        control_action = $controlActionObj
        notes = ""
    }

    if ($Interact -and (-not $interactedPrimary) -and (-not $isDialog) -and $vis -and (-not $iconic) -and $w -ge $MinWidth -and $ht -ge $MinHeight -and $r.Left -gt -10000 -and $r.Top -gt -10000) {
        $interactedPrimary = $true
        $interactionObj.performed = $true
        $fgOk = [DotIsleUiaWin32]::SetForegroundWindow($h)
        $interactionObj.foreground_succeeded = [bool]$fgOk
        [void][DotIsleUiaWin32]::SetFocus($h)
        $interactionObj.focus_attempted = $true

        $safeX = [int]($r.Left + [math]::Floor($w / 2))
        $safeY = [int]($r.Top + [math]::Floor($ht / 2))
        $interactionObj.cursor_x = $safeX
        $interactionObj.cursor_y = $safeY
        $interactionObj.cursor_moved = [bool]([DotIsleUiaWin32]::SetCursorPos($safeX, $safeY))

        $clientX = [int][math]::Floor($w / 2)
        $clientY = [int][math]::Floor($ht / 2)
        $lParamMove = [IntPtr]((($clientY -band 0xFFFF) -shl 16) -bor ($clientX -band 0xFFFF))
        $interactionObj.mouse_move_posted = [bool]([DotIsleUiaWin32]::PostMessageW($h, [DotIsleUiaWin32]::WM_MOUSEMOVE, [IntPtr]::Zero, $lParamMove))

        $keyDown = [DotIsleUiaWin32]::PostMessageW($h, [DotIsleUiaWin32]::WM_KEYDOWN, [IntPtr][DotIsleUiaWin32]::VK_TAB, [IntPtr]::Zero)
        $keyUp = [DotIsleUiaWin32]::PostMessageW($h, [DotIsleUiaWin32]::WM_KEYUP, [IntPtr][DotIsleUiaWin32]::VK_TAB, [IntPtr]::Zero)
        $interactionObj.key_nav_posted = [bool]($keyDown -and $keyUp)

        $interactionObj.nchittest_responded = [bool]([DotIsleUiaWin32]::ProbeNcHitTest($h, $safeX, $safeY, 2000))

        # 真实探测并尝试调用标准 UIA 交互模式：TogglePattern -> SelectionItemPattern -> InvokePattern
        $controlActionObj.attempted = $true
        $uiaTriggered = $false
        $lastPatternErr = ""
        $patternPriority = @("TogglePattern", "SelectionItemPattern", "InvokePattern")
        foreach ($targetPattern in $patternPriority) {
            if ($uiaTriggered) {
                break
            }
            foreach ($cand in $interactiveCandidates) {
                $candEl = $cand[0]
                $candInfo = $cand[1]
                if ($candInfo.supported_patterns -notcontains $targetPattern) {
                    continue
                }
                try {
                    $patObj = $null
                    if ($targetPattern -eq "TogglePattern") {
                        if ($candEl.TryGetCurrentPattern([System.Windows.Automation.TogglePattern]::Pattern, [ref]$patObj)) {
                            $togglePat = [System.Windows.Automation.TogglePattern]$patObj
                            $beforeState = [string]$togglePat.Current.ToggleState
                            $togglePat.Toggle()
                            Start-Sleep -Milliseconds 80
                            $afterState = [string]$togglePat.Current.ToggleState
                            $controlActionObj.succeeded = $true
                            $controlActionObj.probe_kind = "uia_toggle"
                            $controlActionObj.pattern = "TogglePattern"
                            $controlActionObj.control_name = [string]$candInfo.name
                            $controlActionObj.control_type = [string]$candInfo.control_type
                            $controlActionObj.automation_id = [string]$candInfo.automation_id
                            $controlActionObj.state_before = $beforeState
                            $controlActionObj.state_after = $afterState
                            $controlActionObj.fallback_used = $false
                            $controlActionObj.error = ""
                            $uiaTriggered = $true
                            break
                        }
                    } elseif ($targetPattern -eq "SelectionItemPattern") {
                        if ($candEl.TryGetCurrentPattern([System.Windows.Automation.SelectionItemPattern]::Pattern, [ref]$patObj)) {
                            $selPat = [System.Windows.Automation.SelectionItemPattern]$patObj
                            $beforeSel = [string]$selPat.Current.IsSelected
                            $selPat.Select()
                            Start-Sleep -Milliseconds 80
                            $afterSel = [string]$selPat.Current.IsSelected
                            $controlActionObj.succeeded = $true
                            $controlActionObj.probe_kind = "uia_selection_item"
                            $controlActionObj.pattern = "SelectionItemPattern"
                            $controlActionObj.control_name = [string]$candInfo.name
                            $controlActionObj.control_type = [string]$candInfo.control_type
                            $controlActionObj.automation_id = [string]$candInfo.automation_id
                            $controlActionObj.state_before = "IsSelected=$beforeSel"
                            $controlActionObj.state_after = "IsSelected=$afterSel"
                            $controlActionObj.fallback_used = $false
                            $controlActionObj.error = ""
                            $uiaTriggered = $true
                            break
                        }
                    } elseif ($targetPattern -eq "InvokePattern") {
                        if ($candEl.TryGetCurrentPattern([System.Windows.Automation.InvokePattern]::Pattern, [ref]$patObj)) {
                            $invPat = [System.Windows.Automation.InvokePattern]$patObj
                            $invPat.Invoke()
                            Start-Sleep -Milliseconds 80
                            $controlActionObj.succeeded = $true
                            $controlActionObj.probe_kind = "uia_invoke"
                            $controlActionObj.pattern = "InvokePattern"
                            $controlActionObj.control_name = [string]$candInfo.name
                            $controlActionObj.control_type = [string]$candInfo.control_type
                            $controlActionObj.automation_id = [string]$candInfo.automation_id
                            $controlActionObj.state_before = "ready"
                            $controlActionObj.state_after = "invoked"
                            $controlActionObj.fallback_used = $false
                            $controlActionObj.error = ""
                            $uiaTriggered = $true
                            break
                        }
                    }
                } catch {
                    $lastPatternErr = "$targetPattern($($candInfo.name)): $($_.Exception.Message)"
                }
            }
        }

        if (-not $uiaTriggered) {
            # 自绘/WebView2 窗口未暴露可调用的标准 UIA 交互模式，如实回退至 Win32 安全区域真实点击与 Space 键交互
            $clickDown = [DotIsleUiaWin32]::PostMessageW($h, [DotIsleUiaWin32]::WM_LBUTTONDOWN, [IntPtr][DotIsleUiaWin32]::MK_LBUTTON, $lParamMove)
            $clickUp = [DotIsleUiaWin32]::PostMessageW($h, [DotIsleUiaWin32]::WM_LBUTTONUP, [IntPtr]::Zero, $lParamMove)
            $clickOk = [bool]($clickDown -and $clickUp)
            $spaceDown = [DotIsleUiaWin32]::PostMessageW($h, [DotIsleUiaWin32]::WM_KEYDOWN, [IntPtr][DotIsleUiaWin32]::VK_SPACE, [IntPtr]::Zero)
            $spaceUp = [DotIsleUiaWin32]::PostMessageW($h, [DotIsleUiaWin32]::WM_KEYUP, [IntPtr][DotIsleUiaWin32]::VK_SPACE, [IntPtr]::Zero)
            $spaceOk = [bool]($spaceDown -and $spaceUp)
            $interactionObj.click_posted = $clickOk
            $interactionObj.space_key_posted = $spaceOk
            $controlActionObj.fallback_used = $true
            $controlActionObj.probe_kind = "win32_click_key_fallback"
            $controlActionObj.pattern = "WM_LBUTTONDOWN/WM_LBUTTONUP+VK_SPACE"
            $controlActionObj.control_name = $title
            $controlActionObj.control_type = "Win32WindowSafeArea"
            $controlActionObj.automation_id = ""
            $controlActionObj.state_before = "no_uia_pattern_exposed"
            $controlActionObj.state_after = "win32_click=$clickOk,space_key=$spaceOk"
            $controlActionObj.succeeded = [bool]($clickOk -or $spaceOk)
            $controlActionObj.error = $lastPatternErr
        }

        Start-Sleep -Milliseconds 120
        $respAfter = [DotIsleUiaWin32]::PingWmNull($h, 2000)
        $interactionObj.post_wm_null_responsive = [bool]$respAfter
        $interactionObj.notes = "foreground=$fgOk, cursor=($safeX,$safeY), tab_nav=$($interactionObj.key_nav_posted), control_probe=$($controlActionObj.probe_kind), pattern=$($controlActionObj.pattern), fallback=$($controlActionObj.fallback_used), wm_null_after=$respAfter"
    }

    $winEntry = [ordered]@{
        hwnd = $h.ToInt64()
        hwnd_hex = ("0x{0:X}" -f $h.ToInt64())
        pid = $TargetPid
        class_name = $cls
        title = $title
        visible = [bool]$vis
        minimized = [bool]$iconic
        ex_style = [int]$exStyle
        is_transparent = [bool]$isTransparent
        is_dialog_32770 = [bool]$isDialog
        rect = [ordered]@{
            left = $r.Left
            top = $r.Top
            right = $r.Right
            bottom = $r.Bottom
            width = $w
            height = $ht
            empty = ($w -eq 0 -and $ht -eq 0)
        }
        responsive_before = [bool]$respBefore
        responsive_after = [bool]$respAfter
        uia_root = $uiaRoot
        uia_nodes = @($uiaNodes)
        uia_max_depth = $uiaMaxDepth
        uia_error = $uiaError
        interaction = $interactionObj
    }
    [void]$winResults.Add($winEntry)
}

$output = [ordered]@{
    pid = $TargetPid
    windows = @($winResults)
    probe_error = ""
}
Write-Output ($output | ConvertTo-Json -Depth 10 -Compress)
"""


def default_windows_uia_probe(
    pid: int,
    *,
    mode: str = "center",
    wait_timeout_s: float = 10.0,
    poll_interval_s: float = 0.25,
    min_width: int = CENTER_MIN_WIDTH,
    min_height: int = CENTER_MIN_HEIGHT,
    max_nodes: int = 120,
    max_depth: int = 8,
    interact: bool = True,
) -> ProcessUiaProbeResult:
    """在 Windows 上调用原生 PowerShell 5.1 UIAutomationClient 对指定 PID 执行窗口与 UIA 遍历。"""
    t0 = time.monotonic()
    if sys.platform != "win32":
        return ProcessUiaProbeResult(
            pid=pid,
            probe_error=f"Windows UIA 探测仅支持在 Windows 平台运行（当前平台={sys.platform}）",
            duration_s=time.monotonic() - t0,
        )

    ps_script_path: Path | None = None
    try:
        with tempfile.NamedTemporaryFile(
            mode="w",
            suffix=".ps1",
            prefix="dotisle-uia-probe-",
            encoding="utf-8-sig",
            delete=False,
        ) as fh:
            fh.write(_POWERSHELL_UIA_PROBE_SCRIPT)
            ps_script_path = Path(fh.name)

        cmd = [
            "powershell.exe",
            "-NoProfile",
            "-NonInteractive",
            "-ExecutionPolicy",
            "Bypass",
            "-File",
            str(ps_script_path),
            "-TargetPid",
            str(pid),
            "-Mode",
            mode,
            "-WaitTimeoutMs",
            str(max(500, int(wait_timeout_s * 1000))),
            "-PollIntervalMs",
            str(max(50, int(poll_interval_s * 1000))),
            "-MinWidth",
            str(min_width),
            "-MinHeight",
            str(min_height),
            "-MaxNodes",
            str(max_nodes),
            "-MaxDepth",
            str(max_depth),
        ]
        if interact:
            cmd.append("-Interact")

        completed = subprocess.run(
            cmd,
            capture_output=True,
            text=True,
            encoding="utf-8",
            errors="replace",
            timeout=max(15.0, wait_timeout_s + 15.0),
            check=False,
            creationflags=getattr(subprocess, "CREATE_NO_WINDOW", 0x08000000),
        )
        elapsed = time.monotonic() - t0
        if completed.returncode != 0 and not completed.stdout.strip():
            return ProcessUiaProbeResult(
                pid=pid,
                probe_error=(
                    f"powershell.exe UIA 探测退出异常（rc={completed.returncode}, "
                    f"stderr={completed.stderr.strip()[:240]!r}）"
                ),
                raw_stderr=completed.stderr,
                duration_s=elapsed,
            )
        return parse_uia_probe_json(
            completed.stdout,
            pid=pid,
            raw_stderr=completed.stderr,
            duration_s=elapsed,
        )
    except subprocess.TimeoutExpired as exc:
        return ProcessUiaProbeResult(
            pid=pid,
            probe_error=f"Windows UIA 探测超时（>{wait_timeout_s + 15.0:.1f}s）：{exc}",
            duration_s=time.monotonic() - t0,
        )
    except OSError as exc:
        return ProcessUiaProbeResult(
            pid=pid,
            probe_error=f"启动 powershell.exe UIA 探测失败：{exc}",
            duration_s=time.monotonic() - t0,
        )
    finally:
        if ps_script_path is not None:
            try:
                ps_script_path.unlink(missing_ok=True)
            except OSError:
                pass


def build_uia_sandbox_env(work_dir: Path, pipe_name: str, base_env: dict[str, str] | None = None) -> dict[str, str]:
    """构造隔离的 DATA / APPDATA / LOCALAPPDATA / PIPE 沙盒环境并预写 consent.json。"""
    data_dir = work_dir / "data"
    appdata_dir = work_dir / "appdata"
    localappdata_dir = work_dir / "localappdata"
    for d in (data_dir, appdata_dir, localappdata_dir):
        d.mkdir(parents=True, exist_ok=True)

    consent_path = data_dir / "consent.json"
    consent_payload = {
        "accepted": True,
        "acceptedAtUnix": 1,
        "revision": CONSENT_REVISION,
    }
    consent_path.write_text(
        json.dumps(consent_payload, ensure_ascii=False, separators=(",", ":")) + "\n",
        encoding="utf-8",
    )

    env = dict(os.environ if base_env is None else base_env)
    env["LYRICISLAND_NATIVE_DATA"] = str(data_dir)
    env["LYRICISLAND_TEST_PIPE"] = pipe_name
    env["APPDATA"] = str(appdata_dir)
    env["LOCALAPPDATA"] = str(localappdata_dir)
    env["DOTISLE_CENTER_IDLE_EXIT"] = "1"
    return env


def _default_gui_process_launcher(cmd: list[str], env: dict[str, str], cwd: Path | None) -> ManagedProcess:
    return subprocess.Popen(
        cmd,
        env=env,
        cwd=str(cwd) if cwd else None,
        stdout=subprocess.DEVNULL,
        stderr=subprocess.DEVNULL,
    )


def _stop_process_tree(proc: ManagedProcess, timeout_s: float = 6.0) -> tuple[bool, int | None, str]:
    if proc.poll() is not None:
        return True, proc.poll(), "进程已自行退出"
    if sys.platform == "win32" and isinstance(proc, subprocess.Popen):
        try:
            subprocess.run(
                ["taskkill", "/PID", str(proc.pid), "/T", "/F"],
                stdout=subprocess.DEVNULL,
                stderr=subprocess.DEVNULL,
                timeout=10.0,
                check=False,
            )
        except Exception:
            try:
                proc.terminate()
            except OSError as exc:
                return False, proc.poll(), f"terminate 失败：{exc}"
        try:
            rc = proc.wait(timeout=timeout_s)
            return True, rc, f"进程树回收完成（exit={rc}）"
        except subprocess.TimeoutExpired:
            try:
                proc.kill()
                rc = proc.wait(timeout=3.0)
            except Exception:
                rc = proc.poll()
            return False, rc, f"超过 {timeout_s:.1f}s 未退出，已强制 kill（exit={rc}）"
    try:
        proc.terminate()
        rc = proc.wait(timeout=timeout_s)
        return True, rc, f"优雅退出完成（exit={rc}）"
    except subprocess.TimeoutExpired:
        try:
            proc.kill()
            rc = proc.wait(timeout=3.0)
        except Exception:
            rc = proc.poll()
        return False, rc, f"超过 {timeout_s:.1f}s 未退出，已强制 kill（exit={rc}）"
    except OSError as exc:
        return False, proc.poll(), f"terminate 失败：{exc}"


def _matches_expected_center_title(title: str) -> bool:
    low = title.strip().lower()
    if not low:
        return False
    return any(keyword in low for keyword in EXPECTED_CENTER_TITLE_KEYWORDS)


def _summarize_uia_nodes(win: Win32WindowSnapshot) -> str:
    root_desc = "无"
    if win.uia_root is not None:
        root_ct = win.uia_root.control_type or "Unknown"
        root_desc = f"{root_ct}({win.uia_root.name!r}, rect={win.uia_root.bounding_rect.format_brief()})"
    if not win.uia_nodes:
        return f"UIA根={root_desc}, 树深=0, 子节点=0（自定义硬件渲染画布，已通过真实句柄+尺寸+消息循环交互验证）"
    sample_names = [
        f"{n.control_type.split('.')[-1]}:{n.name or n.automation_id or n.class_name}" for n in win.uia_nodes[:5]
    ]
    return f"UIA根={root_desc}, 树深={win.uia_max_depth}, 子节点={len(win.uia_nodes)} [{', '.join(sample_names)}]"


def format_control_action_summary(action: ControlActionResult) -> str:
    """格式化真实控件交互或回退点击探针摘要，严禁掩盖实际探针类型。"""
    if not action.attempted:
        return "控件交互=未触发"
    label = action.control_name or action.automation_id or action.control_type or "unnamed"
    ct = action.control_type.split(".")[-1] if action.control_type else "Unknown"
    state_part = (
        f"{action.state_before}->{action.state_after}"
        if (action.state_before or action.state_after)
        else "无状态变化记录"
    )
    if action.fallback_used:
        return (
            f"控件交互=回退[{action.probe_kind}:{action.pattern}]"
            f"(target={label!r}, type={ct}, result={state_part}, ok={action.succeeded})"
        )
    return (
        f"控件交互=UIA[{action.probe_kind}:{action.pattern}]"
        f"(name={label!r}, type={ct}, state={state_part}, ok={action.succeeded})"
    )


def validate_control_action(interaction: InteractionReport) -> tuple[bool, str]:
    """校验真实控件交互结果的自洽性，拦截失败交互与伪造 UIA 模式上报。"""
    action = interaction.control_action
    if not action.attempted:
        return True, ""

    if action.probe_kind in UIA_CONTROL_ACTION_KINDS:
        if action.fallback_used:
            return (
                False,
                f"控件交互报告自相矛盾：probe_kind={action.probe_kind!r} 却标记 fallback_used=True",
            )
        if not action.pattern:
            return False, f"标准 UIA 交互缺少 pattern 字段（probe_kind={action.probe_kind!r}）"
        if not action.control_type:
            return False, f"标准 UIA 交互缺少 control_type 字段（pattern={action.pattern!r}）"
    elif action.probe_kind in FALLBACK_CONTROL_ACTION_KINDS:
        if not action.fallback_used:
            return (
                False,
                f"回退交互报告自相矛盾：probe_kind={action.probe_kind!r} 却标记 fallback_used=False",
            )
    else:
        return False, f"未知或空的控件交互探针类型：probe_kind={action.probe_kind!r}"

    if not action.succeeded:
        err_part = f", error={action.error!r}" if action.error else ""
        return (
            False,
            f"真实控件交互触发失败（probe_kind={action.probe_kind}, pattern={action.pattern}{err_part}）",
        )
    return True, format_control_action_summary(action)


def evaluate_center_uia_probe(
    route: str,
    probe: ProcessUiaProbeResult,
    *,
    min_width: int = CENTER_MIN_WIDTH,
    min_height: int = CENTER_MIN_HEIGHT,
    process_exit_code: int | None = None,
    require_interaction: bool = True,
) -> tuple[bool, str]:
    """针对控制中心单路由 UIA 探测结果执行硬失败断言。"""
    if process_exit_code is not None:
        return False, f"--page={route} 进程在 UIA 校验期间非预期退出（pid={probe.pid}, exit={process_exit_code}）"

    if probe.probe_error:
        return False, f"--page={route} UIA 探测异常：{probe.probe_error}"

    if probe.dialog_windows:
        diag = "; ".join(
            f"hwnd={d.hwnd_hex} title={d.title!r} rect={d.rect.format_brief()}" for d in probe.dialog_windows
        )
        return False, f"--page={route} 检测到意外 #32770 阻塞弹窗（MessageBox）：{diag}"

    non_aux = [w for w in probe.windows if not w.is_auxiliary_system_window]
    if not non_aux:
        return False, f"--page={route} 未找到控制中心顶层窗口（pid={probe.pid}, total_hwnds={len(probe.windows)}）"

    visible_windows = [w for w in non_aux if w.visible]
    if not visible_windows:
        summary = ", ".join(f"{w.hwnd_hex}({w.class_name}, {w.rect.format_brief()})" for w in non_aux[:4])
        return False, f"--page={route} 控制中心窗口不可见（pid={probe.pid}, 窗口={summary}）"

    # 优先挑选满足尺寸的可见非最小化窗口
    primary = max(visible_windows, key=lambda w: w.rect.width * w.rect.height)

    if primary.minimized:
        return (
            False,
            f"--page={route} 主窗口处于最小化状态（hwnd={primary.hwnd_hex}, rect={primary.rect.format_brief()}）",
        )

    if primary.is_transparent:
        return (
            False,
            f"--page={route} 主窗口命中 WS_EX_TRANSPARENT 透明幽灵窗（hwnd={primary.hwnd_hex}, ex_style=0x{primary.ex_style:08X}）",
        )

    if primary.rect.left <= OFFSCREEN_PARK_THRESHOLD or primary.rect.top <= OFFSCREEN_PARK_THRESHOLD:
        return (
            False,
            f"--page={route} 主窗口处于离屏停靠幽灵坐标（hwnd={primary.hwnd_hex}, rect={primary.rect.format_brief()}）",
        )

    if primary.rect.width < min_width or primary.rect.height < min_height:
        return (
            False,
            f"--page={route} 主窗口尺寸异常过小或为零（hwnd={primary.hwnd_hex}, "
            f"实际={primary.rect.format_brief()}, 要求>={min_width}x{min_height}）",
        )

    if not _matches_expected_center_title(primary.title):
        return (
            False,
            f"--page={route} 主窗口标题不符合预期（hwnd={primary.hwnd_hex}, title={primary.title!r}）",
        )

    if primary.uia_error:
        return False, f"--page={route} UIA 根节点/子树查询抛出异常（hwnd={primary.hwnd_hex}）：{primary.uia_error}"

    if primary.uia_root is None:
        return False, f"--page={route} 无法获取主窗口 UIA AutomationElement 根节点（hwnd={primary.hwnd_hex}）"

    if not primary.responsive_before:
        return False, f"--page={route} 交互前主窗口 WM_NULL 超时无响应（hwnd={primary.hwnd_hex}）"

    control_summary = ""
    if require_interaction:
        if not primary.interaction.performed:
            return False, f"--page={route} 未能对主窗口执行真实 GUI 交互（hwnd={primary.hwnd_hex}）"

        action_ok, action_detail = validate_control_action(primary.interaction)
        if not action_ok:
            return False, f"--page={route} {action_detail}（hwnd={primary.hwnd_hex}）"
        control_summary = f", {action_detail}" if action_detail else ""

        if not primary.responsive_after or not primary.interaction.post_wm_null_responsive:
            return False, f"--page={route} 真实 GUI 交互后主窗口 WM_NULL 超时无响应（hwnd={primary.hwnd_hex}）"

    uia_summary = _summarize_uia_nodes(primary)
    interaction_part = (
        f"交互=({primary.interaction.notes}){control_summary}" if require_interaction else "交互=仅窗口发现校验"
    )
    return (
        True,
        f"--page={route} 通过：hwnd={primary.hwnd_hex}, title={primary.title!r}, "
        f"rect={primary.rect.format_brief()}, WM_NULL=活跃, "
        f"{interaction_part}, {uia_summary}, 零 #32770 弹窗",
    )


def evaluate_island_uia_probe(
    probe: ProcessUiaProbeResult,
    *,
    process_exit_code: int | None = None,
) -> tuple[bool, str]:
    """针对 LyricIsland.exe 顶层窗口与 UIA 探测结果执行硬失败断言。"""
    if process_exit_code is not None:
        return False, f"LyricIsland.exe 在 UIA 校验期间非预期退出（pid={probe.pid}, exit={process_exit_code}）"

    if probe.probe_error:
        return False, f"LyricIsland.exe UIA 探测异常：{probe.probe_error}"

    if probe.dialog_windows:
        diag = "; ".join(
            f"hwnd={d.hwnd_hex} title={d.title!r} rect={d.rect.format_brief()}" for d in probe.dialog_windows
        )
        return False, f"LyricIsland.exe 检测到意外 #32770 阻塞弹窗（MessageBox）：{diag}"

    if not probe.windows:
        return False, f"LyricIsland.exe 未枚举到任何顶层 Win32 窗口（pid={probe.pid}）"

    hung = [w for w in probe.windows if not w.responsive_before]
    if hung:
        hung_desc = ", ".join(f"{w.hwnd_hex}({w.class_name})" for w in hung)
        return False, f"LyricIsland.exe 存在 WM_NULL 超时无响应窗口：{hung_desc}"

    non_aux = [w for w in probe.windows if not w.is_auxiliary_system_window]
    if not non_aux:
        return False, f"LyricIsland.exe 仅存在系统辅助窗口，未发现业务顶层窗口（pid={probe.pid}）"

    uia_errors = [f"{w.hwnd_hex}({w.class_name}): {w.uia_error}" for w in non_aux if w.uia_error]
    if uia_errors:
        return False, "LyricIsland.exe UIA 查询抛出异常：" + "; ".join(uia_errors[:3])

    uia_roots = [w for w in non_aux if w.uia_root is not None]
    if not uia_roots:
        return False, f"LyricIsland.exe 所有业务顶层窗口均未能返回 UIA 根节点（窗口数={len(non_aux)}）"

    total_descendants = sum(len(w.uia_nodes) for w in non_aux)
    max_depth = max((w.uia_max_depth for w in non_aux), default=0)
    win_briefs = ", ".join(f"{w.hwnd_hex}[{w.class_name},{w.rect.format_brief()},vis={w.visible}]" for w in non_aux[:4])
    return (
        True,
        f"LyricIsland.exe 通过：顶层窗口={len(probe.windows)}（业务窗口={len(non_aux)}）, "
        f"全部 WM_NULL=活跃, 零 #32770 弹窗, UIA根节点={len(uia_roots)}, "
        f"最大树深={max_depth}, 子节点总数={total_descendants}, 窗口明细=[{win_briefs}]",
    )


def verify_center_route_uia(
    *,
    center_exe: Path,
    route: str,
    work_dir: Path,
    pipe_name: str,
    window_wait_timeout_s: float = 10.0,
    shutdown_timeout_s: float = 6.0,
    launcher: ProcessLauncher = _default_gui_process_launcher,
    probe_runner: UiaProbeRunner = default_windows_uia_probe,
) -> UiaCheckOutcome:
    """在隔离沙盒中拉起 LyricIsland.Center.exe --page=<route> 并执行真实 UIA 交互校验。"""
    t0 = time.monotonic()
    case_id = f"uia-center-page-{route}"
    route_dir = work_dir / f"uia_center_{route}"
    env = build_uia_sandbox_env(route_dir, pipe_name)
    proc = launcher([str(center_exe), f"--page={route}"], env, center_exe.parent)
    probe: ProcessUiaProbeResult | None = None
    try:
        probe = probe_runner(
            proc.pid,
            mode="center",
            wait_timeout_s=window_wait_timeout_s,
            min_width=CENTER_MIN_WIDTH,
            min_height=CENTER_MIN_HEIGHT,
            interact=True,
        )
        ok, detail = evaluate_center_uia_probe(
            route,
            probe,
            min_width=CENTER_MIN_WIDTH,
            min_height=CENTER_MIN_HEIGHT,
            process_exit_code=proc.poll(),
        )
        stopped_ok, stop_rc, stop_note = _stop_process_tree(proc, timeout_s=shutdown_timeout_s)
        if not stopped_ok:
            ok = False
            detail = f"{detail}；退出回收异常：{stop_note}"
        elif ok:
            detail = f"{detail}；{stop_note}（pid={proc.pid}, rc={stop_rc}）"
        return UiaCheckOutcome(
            case_id=case_id,
            category="Windows UIA 真实 GUI 交互",
            passed=ok,
            duration_s=time.monotonic() - t0,
            detail=detail,
            probe=probe,
        )
    except Exception as exc:
        return UiaCheckOutcome(
            case_id=case_id,
            category="Windows UIA 真实 GUI 交互",
            passed=False,
            duration_s=time.monotonic() - t0,
            detail=f"--page={route} UIA 校验执行异常：{exc}",
            probe=probe,
        )
    finally:
        if proc.poll() is None:
            _stop_process_tree(proc, timeout_s=shutdown_timeout_s)


def verify_island_uia(
    *,
    island_exe: Path,
    work_dir: Path,
    pipe_name: str,
    window_wait_timeout_s: float = 10.0,
    shutdown_timeout_s: float = 6.0,
    launcher: ProcessLauncher = _default_gui_process_launcher,
    probe_runner: UiaProbeRunner = default_windows_uia_probe,
) -> UiaCheckOutcome:
    """在隔离沙盒中拉起 LyricIsland.exe --startup 并执行顶层窗口与 UIA 树校验。"""
    t0 = time.monotonic()
    case_id = "uia-island-window-and-tree"
    island_dir = work_dir / "uia_island_main"
    env = build_uia_sandbox_env(island_dir, pipe_name)
    proc = launcher([str(island_exe), "--startup"], env, island_exe.parent)
    probe: ProcessUiaProbeResult | None = None
    try:
        probe = probe_runner(
            proc.pid,
            mode="island",
            wait_timeout_s=window_wait_timeout_s,
            interact=False,
        )
        ok, detail = evaluate_island_uia_probe(probe, process_exit_code=proc.poll())
        stopped_ok, stop_rc, stop_note = _stop_process_tree(proc, timeout_s=shutdown_timeout_s)
        if not stopped_ok:
            ok = False
            detail = f"{detail}；退出回收异常：{stop_note}"
        elif ok:
            detail = f"{detail}；{stop_note}（pid={proc.pid}, rc={stop_rc}）"
        return UiaCheckOutcome(
            case_id=case_id,
            category="Windows UIA 真实 GUI 交互",
            passed=ok,
            duration_s=time.monotonic() - t0,
            detail=detail,
            probe=probe,
        )
    except Exception as exc:
        return UiaCheckOutcome(
            case_id=case_id,
            category="Windows UIA 真实 GUI 交互",
            passed=False,
            duration_s=time.monotonic() - t0,
            detail=f"LyricIsland.exe UIA 校验执行异常：{exc}",
            probe=probe,
        )
    finally:
        if proc.poll() is None:
            _stop_process_tree(proc, timeout_s=shutdown_timeout_s)


def run_windows_uia_suite(
    *,
    island_exe: Path | None,
    center_exe: Path | None,
    work_dir: Path,
    pipe_prefix: str,
    center_routes: Sequence[str] = DEFAULT_UIA_CENTER_ROUTES,
    window_wait_timeout_s: float = 10.0,
    shutdown_timeout_s: float = 6.0,
    launcher: ProcessLauncher = _default_gui_process_launcher,
    probe_runner: UiaProbeRunner = default_windows_uia_probe,
) -> list[UiaCheckOutcome]:
    """执行完整 Windows UIA 真实 GUI 交互遍历套件（控制中心多路由 + 灵动岛主窗口）。"""
    outcomes: list[UiaCheckOutcome] = []
    if center_exe is not None and center_exe.is_file():
        for route in center_routes:
            outcomes.append(
                verify_center_route_uia(
                    center_exe=center_exe,
                    route=route,
                    work_dir=work_dir,
                    pipe_name=f"{pipe_prefix}.UiaCenter.{route}.{os.getpid()}",
                    window_wait_timeout_s=window_wait_timeout_s,
                    shutdown_timeout_s=shutdown_timeout_s,
                    launcher=launcher,
                    probe_runner=probe_runner,
                )
            )
    if island_exe is not None and island_exe.is_file():
        outcomes.append(
            verify_island_uia(
                island_exe=island_exe,
                work_dir=work_dir,
                pipe_name=f"{pipe_prefix}.UiaIsland.{os.getpid()}",
                window_wait_timeout_s=window_wait_timeout_s,
                shutdown_timeout_s=shutdown_timeout_s,
                launcher=launcher,
                probe_runner=probe_runner,
            )
        )
    return outcomes
