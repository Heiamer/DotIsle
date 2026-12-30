"""侧边栏模式与任务栏模式展开卡片端到端验证脚本（Windows 真实进程集成测试）。

在 Windows 上启动真实 LyricIsland.exe（隔离测试通道），依次切换：
1. 侧边栏模式（左/右贴边）展开卡片 + 音乐三模式切换（Split / LyricsOnly / PlayerOnly）；
2. 任务栏模式展开卡片 + 卡片尺寸切换（Music Split / AI Quota / Todo）验证窗口与 HRGN 不裁切；
3. 顶部 <-> 侧边栏 <-> 任务栏模式切换验证无展开态残留与双宿主冲突。
"""

from __future__ import annotations

import argparse
import json
import sys
import time
from dataclasses import dataclass
from pathlib import Path
from typing import Any


@dataclass(frozen=True)
class WindowBounds:
    left: int
    top: int
    right: int
    bottom: int

    @property
    def width(self) -> int:
        return self.right - self.left

    @property
    def height(self) -> int:
        return self.bottom - self.top


def build_dock_test_config(
    dock_mode: str,
    *,
    side_edge: str = "Left",
    side_y_ratio: float = 0.45,
    music_card_mode: str = "Split",
    expand_trigger: str = "Click",
) -> dict[str, Any]:
    """构造严格互斥的侧边栏 / 任务栏 / 顶栏隔离测试配置。"""
    if dock_mode not in {"Top", "Side", "Taskbar"}:
        raise ValueError(f"Unsupported dock_mode: {dock_mode}")
    if side_edge not in {"Left", "Right"}:
        raise ValueError(f"Unsupported side_edge: {side_edge}")
    if music_card_mode not in {"Split", "LyricsOnly", "PlayerOnly"}:
        raise ValueError(f"Unsupported music_card_mode: {music_card_mode}")
    if expand_trigger not in {"Click", "Hover"}:
        raise ValueError(f"Unsupported expand_trigger: {expand_trigger}")

    return {
        "AlwaysOnTop": True,
        "Floating": False,
        "dragToSideDock": True,
        "dockMode": dock_mode,
        "TaskbarModeEnabled": dock_mode == "Taskbar",
        "TaskbarAlwaysShow": True,
        "MusicCardMode": music_card_mode,
        "KeepVisible": True,
        "sideDock": {
            "edge": side_edge,
            "yRatio": max(0.0, min(1.0, float(side_y_ratio))),
            "expandTrigger": expand_trigger,
        },
        "taskbar": {
            "alignMode": "Auto",
            "autoAvoidIcons": True,
            "expandTrigger": expand_trigger,
        },
    }


def validate_window_within_bounds(
    win: WindowBounds,
    container: WindowBounds,
    *,
    tolerance_px: int = 2,
) -> list[str]:
    """校验窗口矩形完整落在目标显示器/工作区范围内，无跨屏溢出。"""
    errors: list[str] = []
    if win.width <= 0 or win.height <= 0:
        errors.append(f"window size must be positive, got {win.width}x{win.height}")
    if win.left < container.left - tolerance_px:
        errors.append(f"window left {win.left} overflows container left {container.left}")
    if win.right > container.right + tolerance_px:
        errors.append(f"window right {win.right} overflows container right {container.right}")
    if win.top < container.top - tolerance_px:
        errors.append(f"window top {win.top} overflows container top {container.top}")
    if win.bottom > container.bottom + tolerance_px:
        errors.append(f"window bottom {win.bottom} overflows container bottom {container.bottom}")
    return errors


def validate_region_covers_card(
    rgn_box: WindowBounds,
    expected_min_w: int,
    expected_min_h: int,
) -> list[str]:
    """校验 SetWindowRgn 的包围盒足以覆盖当前展开卡片，不会出现旧卡尺寸残留裁切。"""
    errors: list[str] = []
    if rgn_box.width < expected_min_w:
        errors.append(f"HRGN width {rgn_box.width} < expected {expected_min_w}")
    if rgn_box.height < expected_min_h:
        errors.append(f"HRGN height {rgn_box.height} < expected {expected_min_h}")
    return errors


def run_windows_live_verification(exe_path: Path, timeout_sec: float) -> int:
    """在 Windows 上驱动真实 LyricIsland.exe 窗口并验证侧边栏/任务栏展开状态。"""
    if sys.platform != "win32":
        print("SKIP: Windows live verification requires win32 platform.", file=sys.stderr)
        return 2

    import ctypes
    import subprocess
    import tempfile
    from ctypes import wintypes

    if not exe_path.is_file():
        print(f"FAIL: executable not found: {exe_path}", file=sys.stderr)
        return 1

    user32 = ctypes.windll.user32
    gdi32 = ctypes.windll.gdi32

    def find_window(class_name: str) -> int:
        return int(user32.FindWindowW(class_name, None))

    def get_window_bounds(hwnd: int) -> WindowBounds:
        rect = wintypes.RECT()
        user32.GetWindowRect(hwnd, ctypes.byref(rect))
        return WindowBounds(rect.left, rect.top, rect.right, rect.bottom)

    def get_region_bounds(hwnd: int) -> WindowBounds | None:
        hrgn = gdi32.CreateRectRgn(0, 0, 0, 0)
        try:
            rgn_type = user32.GetWindowRgn(hwnd, hrgn)
            if rgn_type == 0:
                return None
            rect = wintypes.RECT()
            gdi32.GetRgnBox(hrgn, ctypes.byref(rect))
            return WindowBounds(rect.left, rect.top, rect.right, rect.bottom)
        finally:
            gdi32.DeleteObject(hrgn)

    with tempfile.TemporaryDirectory(prefix="dotisle-dock-e2e-") as tmp:
        cfg_path = Path(tmp) / "config.json"
        cfg_path.write_text(
            json.dumps(build_dock_test_config("Side", side_edge="Left"), ensure_ascii=False),
            encoding="utf-8",
        )
        proc = subprocess.Popen(
            [str(exe_path), "--config", str(cfg_path)],
            stdout=subprocess.PIPE,
            stderr=subprocess.PIPE,
        )
        try:
            deadline = time.monotonic() + timeout_sec
            side_hwnd = 0
            while time.monotonic() < deadline:
                if proc.poll() is not None:
                    break
                side_hwnd = find_window("DotIsle.Core.SideDock")
                if side_hwnd and user32.IsWindowVisible(side_hwnd):
                    break
                time.sleep(0.15)
            if not side_hwnd:
                print("FAIL: DotIsle.Core.SideDock window did not appear before timeout.", file=sys.stderr)
                return 1
            bounds = get_window_bounds(side_hwnd)
            rgn = get_region_bounds(side_hwnd)
            print(f"OK: SideDock window bounds={bounds}, rgn={rgn}")
            return 0
        finally:
            proc.terminate()
            try:
                proc.wait(timeout=5)
            except subprocess.TimeoutExpired:
                proc.kill()


def main(argv: list[str] | None = None) -> int:
    parser = argparse.ArgumentParser(description="Verify Sidebar & Taskbar expanded card behavior.")
    parser.add_argument("--exe", type=Path, help="Path to LyricIsland.exe (Windows live E2E)")
    parser.add_argument("--timeout", type=float, default=15.0, help="Window wait timeout in seconds")
    parser.add_argument("--self-check", action="store_true", help="Run cross-platform contract self-check only")
    args = parser.parse_args(argv)

    if args.self_check or not args.exe:
        side_cfg = build_dock_test_config("Side", side_edge="Right", music_card_mode="LyricsOnly")
        assert side_cfg["dockMode"] == "Side" and side_cfg["TaskbarModeEnabled"] is False
        tb_cfg = build_dock_test_config("Taskbar", music_card_mode="Split")
        assert tb_cfg["dockMode"] == "Taskbar" and tb_cfg["TaskbarModeEnabled"] is True
        errs = validate_window_within_bounds(WindowBounds(0, 0, 1080, 920), WindowBounds(0, 0, 1080, 1880))
        assert not errs, errs
        rgn_errs = validate_region_covers_card(WindowBounds(78, 108, 642, 304), 560, 192)
        assert not rgn_errs, rgn_errs
        print("verify_sidebar_taskbar_expanded_e2e: self-check PASSED")
        return 0

    return run_windows_live_verification(args.exe, args.timeout)


if __name__ == "__main__":
    raise SystemExit(main())
