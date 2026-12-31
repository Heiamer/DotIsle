"""DotIsle 控制中心 11 个主页面与 19 条路由真实进程非死窗 E2E 门禁。

针对真实编译出的 LyricIsland.exe 与 LyricIsland.Center.exe，通过本机 LocalAPI
依次触发全部 19 条 PendingPage 路由（覆盖 Pages60 全部 11 个主页面），逐一校验：
1. LocalAPI settings 命令返回成功，控制中心确认本次路由请求；
2. LyricIsland.Center.exe 进程存活且无退出码异常；
3. 控制中心主窗口 HWND 非空、可见且尺寸有效；
4. 客户区渲染帧非纯黑、非全透明、非单一纯色死窗；
5. 运行日志中无 Go panic / fatal error / 运行时崩溃堆栈。
"""

from __future__ import annotations

import argparse
import ctypes
import ctypes.wintypes as wintypes
import json
import sys
import tempfile
import time
from pathlib import Path
from typing import Any

ROOT_DIR = Path(__file__).resolve().parents[1]
TESTS_DIR = Path(__file__).resolve().parent
PY_SDK_DIR = ROOT_DIR / "sdk" / "python"

for _p in (str(TESTS_DIR), str(PY_SDK_DIR)):
    if _p not in sys.path:
        sys.path.insert(0, _p)

from dotisle import DotIsleClient  # noqa: E402
from e2e_harness import (  # noqa: E402
    Runtime,
    center_children,
    configure_utf8_io,
    detect_runtime_version,
    real_center_window,
    stop,
    strict_rmtree,
)

configure_utf8_io()

# 与 Go/settings-center/ui/root.go 中的 Pages60（11 个主页面）严格对齐
PAGES60_MAIN_PAGES: tuple[str, ...] = (
    "概览",
    "灵动岛",
    "专注待办",
    "桌面组件",
    "通用设置",
    "AI 额度",
    "智能邮箱",
    "喝水提醒",
    "久坐提醒",
    "日历同步",
    "扩展模块",
)

# 与 Go/settings-center/localapi/pending_page.go 中的 19 条规范路由 + timers 别名（共 20 条）严格对齐
PENDING_PAGE_ROUTES: tuple[str, ...] = (
    "focus",
    "timers",
    "todos",
    "overview",
    "gestureTutorial",
    "plugins",
    "extensions",
    "quota",
    "mail",
    "calendar",
    "hydration",
    "sedentary",
    "widgets",
    "widgetDecks",
    "notifications",
    "island",
    "layout",
    "music",
    "about",
    "settings",
)

# 11 个主页面到对应路由标识的映射关系
MAIN_PAGE_TO_ROUTE: dict[str, str] = {
    "概览": "overview",
    "灵动岛": "island",
    "专注待办": "focus",
    "桌面组件": "widgets",
    "通用设置": "settings",
    "AI 额度": "quota",
    "智能邮箱": "mail",
    "喝水提醒": "hydration",
    "久坐提醒": "sedentary",
    "日历同步": "calendar",
    "扩展模块": "extensions",
}

_PANIC_MARKERS: tuple[str, ...] = (
    "panic:",
    "fatal error:",
    "runtime error:",
    "sigsegv",
    "status_access_violation",
    "unexpected fault address",
)


def build_route_plan() -> list[dict[str, Any]]:
    """生成覆盖 11 个主页面与 19 条路由的验证清单。"""
    route_to_pages: dict[str, list[str]] = {}
    for page_name, route_token in MAIN_PAGE_TO_ROUTE.items():
        route_to_pages.setdefault(route_token, []).append(page_name)
    plan: list[dict[str, Any]] = []
    for route in PENDING_PAGE_ROUTES:
        plan.append(
            {
                "route": route,
                "main_pages": route_to_pages.get(route, []),
            }
        )
    return plan


def analyze_bgra_frame(
    pixels: bytes,
    width: int,
    height: int,
    *,
    min_non_black_ratio: float = 0.05,
    min_distinct_buckets: int = 2,
) -> dict[str, Any]:
    """校验 32-bit BGRA 窗口客户区像素帧，排除全黑、全透明与纯色死窗。"""
    if width <= 0 or height <= 0:
        return {
            "passed": False,
            "reason": f"窗口客户区尺寸无效: {width}x{height}",
            "width": width,
            "height": height,
        }
    expected_len = width * height * 4
    if len(pixels) < expected_len:
        return {
            "passed": False,
            "reason": f"像素缓冲区不足: got={len(pixels)}, expected={expected_len}",
            "width": width,
            "height": height,
        }

    # 均匀网格采样（最多约 10000 像素），兼顾速度与覆盖率
    stride_x = max(1, width // 100)
    stride_y = max(1, height // 100)
    sampled = 0
    non_black = 0
    opaque = 0
    buckets: set[tuple[int, int, int]] = set()
    mv = memoryview(pixels)

    for y in range(0, height, stride_y):
        row_offset = y * width * 4
        for x in range(0, width, stride_x):
            off = row_offset + x * 4
            b = mv[off]
            g = mv[off + 1]
            r = mv[off + 2]
            a = mv[off + 3]
            sampled += 1
            if r > 8 or g > 8 or b > 8:
                non_black += 1
            if a > 0:
                opaque += 1
            buckets.add((r >> 4, g >> 4, b >> 4))

    non_black_ratio = (non_black / sampled) if sampled else 0.0
    opaque_ratio = (opaque / sampled) if sampled else 0.0
    distinct_buckets = len(buckets)

    if sampled == 0:
        return {"passed": False, "reason": "采样像素数为 0"}
    if non_black_ratio < min_non_black_ratio:
        return {
            "passed": False,
            "reason": f"疑似黑屏/空白死窗（非黑像素占比 {non_black_ratio:.3f} < {min_non_black_ratio:.3f}）",
            "non_black_ratio": round(non_black_ratio, 4),
            "opaque_ratio": round(opaque_ratio, 4),
            "distinct_color_buckets": distinct_buckets,
        }
    if distinct_buckets < min_distinct_buckets:
        return {
            "passed": False,
            "reason": f"疑似纯色假渲染死窗（颜色桶数量 {distinct_buckets} < {min_distinct_buckets}）",
            "non_black_ratio": round(non_black_ratio, 4),
            "opaque_ratio": round(opaque_ratio, 4),
            "distinct_color_buckets": distinct_buckets,
        }

    return {
        "passed": True,
        "reason": "ok",
        "width": width,
        "height": height,
        "sampled_pixels": sampled,
        "non_black_ratio": round(non_black_ratio, 4),
        "opaque_ratio": round(opaque_ratio, 4),
        "distinct_color_buckets": distinct_buckets,
    }


def scan_logs_for_panic(log_paths: list[Path], stderr_text: str = "") -> list[str]:
    """扫描日志与标准错误输出中的 Go panic 或运行时崩溃特征。"""
    hits: list[str] = []
    sources: list[tuple[str, str]] = []
    if stderr_text:
        sources.append(("stderr", stderr_text))
    for path in log_paths:
        if path.is_file():
            try:
                content = path.read_text(encoding="utf-8", errors="replace")
            except OSError as exc:
                print(
                    f"[center-routes-e2e] 警告: 无法读取日志文件 {path}: {exc}",
                    file=sys.stderr,
                )
                continue
            sources.append((path.name, content))

    for source_name, text in sources:
        for idx, line in enumerate(text.splitlines(), start=1):
            lower = line.lower()
            if any(marker in lower for marker in _PANIC_MARKERS):
                hits.append(f"{source_name}:{idx}: {line.strip()[:200]}")
    return hits


def _find_center_window_win32(
    center_exe_name: str = "LyricIsland.Center.exe",
    *,
    target_pid: int = 0,
) -> tuple[int, int, int, int]:
    """在 Windows 上定位可见的 LyricIsland.Center.exe 主窗口，返回 (pid, hwnd, width, height)。"""
    user32 = ctypes.windll.user32
    kernel32 = ctypes.windll.kernel32
    psapi = ctypes.windll.psapi

    PROCESS_QUERY_LIMITED_INFORMATION = 0x1000
    found: list[tuple[int, int, int, int]] = []

    enum_proc_type = ctypes.WINFUNCTYPE(wintypes.BOOL, wintypes.HWND, wintypes.LPARAM)

    def _callback(hwnd: int, _lparam: int) -> bool:
        if not user32.IsWindowVisible(hwnd):
            return True
        cls_buf = ctypes.create_unicode_buffer(128)
        user32.GetClassNameW(hwnd, cls_buf, len(cls_buf))
        if cls_buf.value == "#32770":
            return True
        rect = wintypes.RECT()
        if not user32.GetClientRect(hwnd, ctypes.byref(rect)):
            return True
        width = rect.right - rect.left
        height = rect.bottom - rect.top
        if width < 320 or height < 240:
            return True
        pid = wintypes.DWORD(0)
        user32.GetWindowThreadProcessId(hwnd, ctypes.byref(pid))
        if pid.value == 0:
            return True
        if target_pid > 0:
            if int(pid.value) == target_pid:
                found.append((int(pid.value), int(hwnd), int(width), int(height)))
                return False
            return True
        handle = kernel32.OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, False, pid.value)
        if not handle:
            return True
        try:
            buf = ctypes.create_unicode_buffer(512)
            size = wintypes.DWORD(len(buf))
            ok = kernel32.QueryFullProcessImageNameW(handle, 0, buf, ctypes.byref(size))
            if not ok:
                psapi.GetModuleFileNameExW(handle, None, buf, len(buf))
            exe_path = buf.value
            if Path(exe_path).name.lower() == center_exe_name.lower():
                found.append((int(pid.value), int(hwnd), int(width), int(height)))
                return False
        finally:
            kernel32.CloseHandle(handle)
        return True

    user32.EnumWindows(enum_proc_type(_callback), 0)
    if not found:
        return (0, 0, 0, 0)
    return found[0]


def _capture_window_bgra_win32(hwnd: int, width: int, height: int) -> bytes:
    """使用 PrintWindow(PW_RENDERFULLCONTENT) 捕获控制中心窗口客户区 32-bit BGRA 像素。"""
    user32 = ctypes.windll.user32
    gdi32 = ctypes.windll.gdi32

    class BITMAPINFOHEADER(ctypes.Structure):
        _fields_ = [
            ("biSize", wintypes.DWORD),
            ("biWidth", wintypes.LONG),
            ("biHeight", wintypes.LONG),
            ("biPlanes", wintypes.WORD),
            ("biBitCount", wintypes.WORD),
            ("biCompression", wintypes.DWORD),
            ("biSizeImage", wintypes.DWORD),
            ("biXPelsPerMeter", wintypes.LONG),
            ("biYPelsPerMeter", wintypes.LONG),
            ("biClrUsed", wintypes.DWORD),
            ("biClrImportant", wintypes.DWORD),
        ]

    class BITMAPINFO(ctypes.Structure):
        _fields_ = [("bmiHeader", BITMAPINFOHEADER), ("bmiColors", wintypes.DWORD * 3)]

    hdc_win = user32.GetDC(hwnd)
    if not hdc_win:
        return b""
    hdc_mem = gdi32.CreateCompatibleDC(hdc_win)
    hbmp = gdi32.CreateCompatibleBitmap(hdc_win, width, height)
    old_obj = gdi32.SelectObject(hdc_mem, hbmp)
    try:
        PW_CLIENTONLY = 0x00000001
        PW_RENDERFULLCONTENT = 0x00000002
        ok = user32.PrintWindow(hwnd, hdc_mem, PW_CLIENTONLY | PW_RENDERFULLCONTENT)
        if not ok:
            SRCCOPY = 0x00CC0020
            gdi32.BitBlt(hdc_mem, 0, 0, width, height, hdc_win, 0, 0, SRCCOPY)

        bmi = BITMAPINFO()
        bmi.bmiHeader.biSize = ctypes.sizeof(BITMAPINFOHEADER)
        bmi.bmiHeader.biWidth = width
        bmi.bmiHeader.biHeight = -height  # top-down DIB
        bmi.bmiHeader.biPlanes = 1
        bmi.bmiHeader.biBitCount = 32
        bmi.bmiHeader.biCompression = 0  # BI_RGB

        buf = ctypes.create_string_buffer(width * height * 4)
        rows = gdi32.GetDIBits(hdc_mem, hbmp, 0, height, buf, ctypes.byref(bmi), 0)
        if rows == 0:
            return b""
        return buf.raw
    finally:
        gdi32.SelectObject(hdc_mem, old_obj)
        gdi32.DeleteObject(hbmp)
        gdi32.DeleteDC(hdc_mem)
        user32.ReleaseDC(hwnd, hdc_win)


def _close_center_process_win32(pid: int, hwnd: int = 0) -> None:
    """优雅关闭控制中心窗口并等待进程退出，仅在超时后通过 Win32 TerminateProcess 回收。"""
    if pid <= 0 or sys.platform != "win32":
        return
    user32 = ctypes.windll.user32
    kernel32 = ctypes.windll.kernel32
    WM_CLOSE = 0x0010
    SYNCHRONIZE = 0x00100000
    PROCESS_TERMINATE = 0x0001
    WAIT_TIMEOUT = 0x00000102

    if hwnd > 0 and user32.IsWindow(hwnd):
        user32.PostMessageW(hwnd, WM_CLOSE, 0, 0)

    handle = kernel32.OpenProcess(SYNCHRONIZE | PROCESS_TERMINATE, False, pid)
    if not handle:
        return
    try:
        wait_res = kernel32.WaitForSingleObject(handle, 5000)
        if wait_res == WAIT_TIMEOUT:
            print(
                f"[center-routes-e2e] 警告: 控制中心进程 pid={pid} 未在 5 秒内响应 WM_CLOSE，执行句柄回收",
                file=sys.stderr,
            )
            kernel32.TerminateProcess(handle, 1)
            kernel32.WaitForSingleObject(handle, 3000)
    finally:
        kernel32.CloseHandle(handle)


def wait_for_center_and_localapi(
    app: Runtime,
    *,
    trace_path: Path,
    timeout_s: float = 35.0,
    poll_interval_s: float = 0.2,
    children_fn: Any = None,
    window_ready_fn: Any = None,
) -> int:
    """等待 LyricIsland.Center.exe 进程、api-endpoint.json 与首帧可见主窗口全部就绪。"""
    get_children = center_children if children_fn is None else children_fn
    is_window_ready = real_center_window if window_ready_fn is None else window_ready_fn
    endpoint_file = app.data / "api-endpoint.json"
    deadline = time.monotonic() + timeout_s

    center_pid = 0
    endpoint_ready = False
    first_frame_ready = False
    window_ready = False
    last_error = ""

    while time.monotonic() < deadline:
        if app.process is not None and app.process.poll() is not None:
            raise RuntimeError(
                f"LyricIsland.exe 提前退出，退出码={app.process.returncode}"
            )

        centers = get_children(app)
        if centers:
            center_pid = int(centers[0]["pid"])

        if endpoint_file.is_file():
            try:
                discovery = json.loads(endpoint_file.read_text(encoding="utf-8"))
                endpoint_ready = bool(
                    isinstance(discovery, dict)
                    and discovery.get("baseUrl")
                    and discovery.get("token")
                )
            except (OSError, ValueError) as exc:
                endpoint_ready = False
                last_error = f"读取 api-endpoint.json 失败: {exc}"

        if trace_path.is_file():
            try:
                trace_data = json.loads(trace_path.read_text(encoding="utf-8"))
                first_frame_ready = "first-frame" in trace_data
            except (OSError, ValueError) as exc:
                first_frame_ready = False
                last_error = f"读取启动追踪 {trace_path.name} 失败: {exc}"

        window_ready = bool(center_pid > 0 and is_window_ready(center_pid))

        if center_pid > 0 and endpoint_ready and first_frame_ready and window_ready:
            return center_pid

        time.sleep(poll_interval_s)

    detail = f"（最近一次读取异常: {last_error}）" if last_error else ""
    raise TimeoutError(
        "等待 LyricIsland.Center.exe 就绪并写出 api-endpoint.json 超时: "
        f"center_pid={center_pid}, endpoint_ready={endpoint_ready}, "
        f"first_frame_ready={first_frame_ready}, window_ready={window_ready}{detail}"
    )


def run_verification(runtime_dir: Path) -> dict[str, Any]:
    if sys.platform != "win32":
        raise RuntimeError(
            "verify_center_routes_e2e.py 必须在 Windows 上针对真实 LyricIsland.Center.exe 运行"
        )

    island_exe = runtime_dir / "LyricIsland.exe"
    center_exe = runtime_dir / "LyricIsland.Center.exe"
    if not island_exe.is_file() or not center_exe.is_file():
        raise FileNotFoundError(
            f"运行时目录缺少 LyricIsland.exe 或 LyricIsland.Center.exe: {runtime_dir}"
        )

    route_results: list[dict[str, Any]] = []
    center_pid = 0
    center_hwnd = 0
    tmp_dir = Path(tempfile.mkdtemp(prefix="dotisle-center-routes-e2e-"))
    data_dir = tmp_dir / "Data"
    app = Runtime(
        runtime_dir,
        data_dir,
        pipe_prefix="LyricIsland.Settings.test.center_routes.",
    )

    try:
        app.data.mkdir(parents=True, exist_ok=True)
        app.write_settings(
            StartupSignatureEnabled=False,
            StartupGreetingEnabled=False,
            WeatherAlertsEnabled=False,
        )
        version = detect_runtime_version(app.runtime)
        (app.data / "center-release-notes.json").write_text(
            json.dumps({"version": version}, ensure_ascii=False),
            encoding="utf-8",
        )

        trace_path = app.data / "center-startup.json"
        state = app.launch(env={"DOTISLE_STARTUP_TRACE": str(trace_path)})
        if state.get("centerFrontend") != "go":
            raise RuntimeError(
                f"期望 centerFrontend='go'，实际返回: {state.get('centerFrontend')!r}"
            )

        # 通过主进程命名管道真实拉起 LyricIsland.Center.exe（由 Go 控制中心写出 api-endpoint.json）
        open_reply = app.request("settings", {"page": "overview"})
        if not open_reply.get("success"):
            raise RuntimeError(f"通过命名管道触发控制中心启动失败: {open_reply}")

        center_pid = wait_for_center_and_localapi(app, trace_path=trace_path, timeout_s=35.0)
        client = DotIsleClient(data_dir=app.data, timeout=10.0)

        for entry in build_route_plan():
            route = entry["route"]
            if app.process is not None and app.process.poll() is not None:
                raise RuntimeError(
                    f"遍历路由 {route} 时 LyricIsland.exe 提前退出，退出码={app.process.returncode}"
                )
            previous_id = app.request("state")["pendingRequestId"]
            resp = client.open_settings(page=route)
            if not resp.get("success"):
                route_results.append(
                    {
                        "route": route,
                        "main_pages": entry["main_pages"],
                        "passed": False,
                        "detail": f"LocalAPI settings(page={route}) 返回失败: {resp}",
                    }
                )
                continue

            ack_deadline = time.monotonic() + 10.0
            pending_cleared = False
            last_state_error = ""
            while time.monotonic() < ack_deadline:
                if app.process is not None and app.process.poll() is not None:
                    raise RuntimeError(
                        f"等待路由 {route} 确认时 LyricIsland.exe 提前退出，退出码={app.process.returncode}"
                    )
                try:
                    cur_state = app.request("state")
                    if (
                        cur_state.get("success") is True
                        and cur_state.get("pendingRequestId") == previous_id + 1
                        and "pendingPage" in cur_state
                        and cur_state["pendingPage"] is None
                    ):
                        pending_cleared = True
                        break
                except (OSError, TimeoutError, RuntimeError) as exc:
                    last_state_error = str(exc)
                time.sleep(0.15)
            if not pending_cleared:
                detail = f"（{last_state_error}）" if last_state_error else ""
                route_results.append(
                    {
                        "route": route,
                        "main_pages": entry["main_pages"],
                        "passed": False,
                        "detail": f"路由请求 {previous_id + 1} 在 10 秒内未获得控制中心确认{detail}",
                    }
                )
                continue

            win_deadline = time.monotonic() + 15.0
            pid, hwnd, width, height = (0, 0, 0, 0)
            while time.monotonic() < win_deadline:
                centers = center_children(app)
                if centers:
                    center_pid = int(centers[0]["pid"])
                pid, hwnd, width, height = _find_center_window_win32(target_pid=center_pid)
                if pid > 0 and hwnd > 0:
                    center_pid = pid
                    center_hwnd = hwnd
                    break
                time.sleep(0.2)

            if pid <= 0 or hwnd <= 0:
                route_results.append(
                    {
                        "route": route,
                        "main_pages": entry["main_pages"],
                        "passed": False,
                        "detail": "未检测到可见且非零尺寸的 LyricIsland.Center.exe 主窗口",
                    }
                )
                continue

            # 等待界面帧完成渲染
            time.sleep(0.45)
            pixels = _capture_window_bgra_win32(hwnd, width, height)
            frame = analyze_bgra_frame(pixels, width, height)
            log_files = list(app.data.rglob("*.log"))
            panic_hits = scan_logs_for_panic(log_files)
            peek_check: dict[str, Any] | None = None
            peek_ok = True
            if route == "widgetDecks":
                before_pulse = int(app.request("state").get("widgetPeekPulse", 0) or 0)
                peek_resp = client.command("widgetPeekToggle", {})
                after_pulse = int(peek_resp.get("widgetPeekPulse", 0) or 0)
                peek_ok = bool(peek_resp.get("success")) and after_pulse > before_pulse
                peek_check = {
                    "success": bool(peek_resp.get("success")),
                    "before_pulse": before_pulse,
                    "after_pulse": after_pulse,
                    "passed": peek_ok,
                }
            ok = bool(frame.get("passed")) and not panic_hits and peek_ok
            route_entry: dict[str, Any] = {
                "route": route,
                "main_pages": entry["main_pages"],
                "passed": ok,
                "pid": pid,
                "hwnd": hex(hwnd),
                "frame": frame,
                "panic_hits": panic_hits,
            }
            if peek_check is not None:
                route_entry["widget_peek_toggle"] = peek_check
            route_results.append(route_entry)
    finally:
        if center_pid > 0:
            _close_center_process_win32(center_pid, center_hwnd)
        try:
            stop(app)
        except (OSError, TimeoutError, RuntimeError, AssertionError) as exc:
            print(
                f"[center-routes-e2e] 警告: 优雅关闭 LyricIsland.exe 失败，已回退清理: {exc}",
                file=sys.stderr,
            )
            app.stop()
        strict_rmtree(tmp_dir, timeout_s=8.0, preserve_primary_exception=True)

    passed_count = sum(1 for item in route_results if item["passed"])
    all_passed = (
        len(route_results) == len(PENDING_PAGE_ROUTES)
        and passed_count == len(PENDING_PAGE_ROUTES)
    )
    return {
        "passed": all_passed,
        "main_pages_count": len(PAGES60_MAIN_PAGES),
        "routes_total": len(PENDING_PAGE_ROUTES),
        "routes_passed": passed_count,
        "results": route_results,
    }


def main(argv: list[str] | None = None) -> int:
    parser = argparse.ArgumentParser(
        description="DotIsle 控制中心 11 个主页面与 19 条路由真实进程非死窗 E2E 门禁"
    )
    parser.add_argument("--runtime", required=True, help="已解压的便携版运行时目录")
    parser.add_argument("--report", required=True, help="输出 JSON 报告路径")
    args = parser.parse_args(argv)

    report = run_verification(Path(args.runtime))
    report_path = Path(args.report)
    report_path.parent.mkdir(parents=True, exist_ok=True)
    report_path.write_text(
        json.dumps(report, ensure_ascii=False, indent=2) + "\n",
        encoding="utf-8",
    )
    print(
        f"[center-routes-e2e] passed={report['passed']} "
        f"({report['routes_passed']}/{report['routes_total']} routes, "
        f"{report['main_pages_count']} main pages)"
    )
    return 0 if report["passed"] else 1


if __name__ == "__main__":
    raise SystemExit(main())
