"""Drive the unified C++ island's gesture practice state machine on a private pipe."""

from __future__ import annotations

import argparse
import ctypes
import json
import uuid
from ctypes import wintypes as w
from pathlib import Path

from verify_pomodoro import Runtime
from verify_unified_center import WindowCallback, stop, user, wait

user.GetClassNameW.argtypes = [w.HWND, w.LPWSTR, ctypes.c_int]
user.PostMessageW.argtypes = [w.HWND, w.UINT, w.WPARAM, w.LPARAM]
user.PostMessageW.restype = w.BOOL

ISLAND_WINDOW_CLASS = "DotIsle.Core.Poc"


def input_window(pid: int) -> int | None:
    handles: list[int] = []

    @WindowCallback
    def visit(hwnd, _):
        owner = w.DWORD()
        user.GetWindowThreadProcessId(hwnd, ctypes.byref(owner))
        if owner.value == pid:
            name = ctypes.create_unicode_buffer(128)
            user.GetClassNameW(hwnd, name, len(name))
            if name.value == ISLAND_WINDOW_CLASS:
                handles.append(hwnd)
        return True

    user.EnumWindows(visit, 0)
    return handles[0] if handles else None


def run(runtime: Path, scratch: Path) -> dict:
    app = Runtime(runtime, scratch / ("data-" + uuid.uuid4().hex))
    app.data.mkdir(parents=True, exist_ok=True)
    app.write_settings()
    settings = app.data / "settings.json"
    settings.write_text(
        json.dumps(
            dict(
                json.loads(settings.read_text(encoding="utf-8")),
                Animation=False,
                IslandSizeMode="Classic",
                ClickAnywhereExpand=True,
                HoverExpand=False,
                SwipeActivities=True,
                AllowedSources=["DotIsle.VerifyPractice"],
            )
        ),
        encoding="utf-8",
    )
    owner = uuid.uuid4().hex

    def lesson(action: str, session_id: str = owner) -> dict:
        return app.request("gesturePractice", {"action": action, "id": session_id})

    def step(target: str) -> dict:
        return wait(
            lambda: state if (state := app.request("state")).get("gesturePractice", {}).get("step") == target else None,
            f"gesturePractice step={target}",
            8,
        )

    try:
        initial = app.launch()
        assert initial["settings"]["GestureTutorialSeen"] and not initial["settings"].get("GesturePracticeSeen", False)
        hwnd = wait(lambda: input_window(app.process.pid), f"isolated island window ({ISLAND_WINDOW_CLASS})", 10)
        assert hwnd, "island window handle missing"

        assert lesson("start")["success"]
        step("clickExpand")
        wait(lambda: app.request("state")["islandVisible"], "practice island visible", 8)
        s1 = app.request("state")
        assert s1["islandVisible"], s1
        assert s1["activeComponent"] == "practice:first", s1
        assert not lesson("finish")["success"], "finish must fail before completing all practice steps"

        assert app.request("practiceClickExpand")["success"]
        step("clickCollapse")
        assert app.request("practiceClickCollapse")["success"]
        step("swipe")
        assert app.request("islandCycle")["success"]
        s_hide = step("hide")
        assert s_hide["activeComponent"] == "practice:second", s_hide

        assert app.request("toggleVisibility")["success"]
        s_recover = step("recover")
        assert not s_recover["islandEnabled"], s_recover

        assert app.request("toggleVisibility")["success"]
        s_done = step("done")
        assert s_done["islandEnabled"], s_done

        # Cancel restores prior state without marking GesturePracticeSeen.
        assert lesson("cancel")["success"]
        restored = app.request("state")
        assert "gesturePractice" not in restored, restored
        assert not restored["settings"].get("GesturePracticeSeen", False)

        # Skip persists GesturePracticeSeen across a clean restart while keeping manual replay available.
        assert lesson("skip")["success"]
        app.request_exit()
        app.stop()

        restarted = app.launch()
        assert restarted["settings"]["GesturePracticeSeen"] is True
        assert lesson("start")["success"], "manual replay must remain available after skip"
        assert lesson("cancel")["success"]
        app.request_exit()

        return {
            "success": True,
            "windowClass": ISLAND_WINDOW_CLASS,
            "checks": [
                "window class DotIsle.Core.Poc present",
                "finish blocked before completion",
                "clickExpand -> clickCollapse -> swipe -> hide -> recover -> done",
                "cancel restores without marking seen",
                "skip survives clean restart",
                "manual replay available",
            ],
        }
    finally:
        stop(app)


if __name__ == "__main__":
    parser = argparse.ArgumentParser()
    parser.add_argument("--runtime", type=Path, required=True)
    parser.add_argument("--report", type=Path)
    parser.add_argument("--output", type=Path)
    args = parser.parse_args()
    if args.report is None and args.output is None:
        parser.error("either --report or --output is required")
    scratch_root = (args.output or args.report.parent).resolve()
    scratch_root.mkdir(parents=True, exist_ok=True)
    result = run(args.runtime.resolve(), scratch_root)
    target = args.report.resolve() if args.report is not None else (args.output.resolve() / "report.json")
    target.parent.mkdir(parents=True, exist_ok=True)
    target.write_text(json.dumps(result, ensure_ascii=False, indent=2), encoding="utf-8")
    print(json.dumps(result, ensure_ascii=False))
