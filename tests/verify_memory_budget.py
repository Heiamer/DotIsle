"""Measure packaged island and Go Control Center memory/CPU in one isolated Windows session."""

from __future__ import annotations

import argparse
import ctypes as c
import json
import statistics
import time
import uuid
from ctypes import wintypes as w
from pathlib import Path
from types import SimpleNamespace

from _harness import read_runtime_version
from benchmark_center import center_window
from benchmark_idle_reminders import sample
from verify_pomodoro import Runtime
from verify_unified_center import children, stop, user, wait

MIB = 1024**2
DEFAULT_PAGES = ("overview", "plugins", "island", "about", "widgets", "timers")
kernel = c.WinDLL("kernel32", use_last_error=True)
kernel.OpenProcess.restype = w.HANDLE
kernel.CloseHandle.argtypes = [w.HANDLE]
user.PostMessageW.argtypes = [w.HWND, w.UINT, w.WPARAM, w.LPARAM]


def measure(process, seconds: float) -> dict:
    start = time.monotonic()
    cpu, _, _ = sample(process)
    rows = []
    while time.monotonic() - start < seconds or not rows:
        rows.append(sample(process))
        time.sleep(0.1)
    elapsed = max(0.05, time.monotonic() - start)
    return {
        "workingMiB": round(statistics.median(r[2] for r in rows) / MIB, 2),
        "privateMiB": round(statistics.median(r[1] for r in rows) / MIB, 2),
        "maxSampleWorkingMiB": round(max(r[2] for r in rows) / MIB, 2),
        "maxSamplePrivateMiB": round(max(r[1] for r in rows) / MIB, 2),
        "cpuMsPerSecond": round((rows[-1][0] - cpu) / elapsed, 2),
    }


def verify(
    runtime: Path, scratch: Path, *, sample_seconds: float = 1.5, pages: tuple[str, ...] = DEFAULT_PAGES
) -> dict:
    app = Runtime(runtime, scratch / uuid.uuid4().hex)
    handle = None
    results: dict = {"center": {}}
    try:
        app.data.mkdir(parents=True, exist_ok=True)
        app.write_settings()
        config = app.data / "settings.json"
        settings = json.loads(config.read_text(encoding="utf-8"))
        settings.update(
            StartupSignatureEnabled=False,
            StartupGreetingEnabled=False,
            IslandKeepVisibleEnabled=False,
            HiddenDisplay="None",
            WeatherAlertsEnabled=False,
            AllowedSources=["LyricIsland.Verify13"],
        )
        config.write_text(json.dumps(settings), encoding="utf-8")
        version = read_runtime_version(app.runtime)
        (app.data / "center-release-notes.json").write_text(json.dumps({"version": version}), encoding="utf-8")
        app.launch(env={"DOTISLE_CENTER_IDLE_EXIT": "1"})
        results["hidden"] = measure(app.process, sample_seconds)

        def update(key: str, value) -> None:
            assert app.request("update", {"key": key, "value": value})["success"]

        update("IslandResidentShowTime", True)
        update("IslandKeepVisibleEnabled", True)
        wait(lambda: app.request("state")["islandVisible"], "resident island visible", seconds=10)
        results["resident"] = measure(app.process, sample_seconds)

        update("IslandKeepVisibleEnabled", False)
        wait(lambda: not app.request("state")["islandVisible"], "resident island auto-hidden", seconds=10)
        results["hiddenAfterResident"] = measure(app.process, sample_seconds)

        update("IslandKeepVisibleEnabled", True)
        assert app.request("expand")["success"]
        wait(lambda: app.request("state")["expanded"], "expanded island", seconds=10)
        results["expanded"] = measure(app.process, sample_seconds)

        assert app.request("collapse")["success"]
        wait(lambda: not app.request("state")["expanded"], "island collapsed", seconds=10)
        assert app.request("toggleVisibility")["success"]
        wait(lambda: not app.request("state")["islandVisible"], "hidden island after collapse", seconds=10)
        results["hiddenAfterCollapse"] = measure(app.process, sample_seconds)

        def center_child():
            return next((p["pid"] for p in children(app) if p["name"] == "LyricIsland.Center.exe"), None)

        hwnd = None
        pid = None
        for i, page in enumerate(pages):
            assert app.request("settings", {"page": page})["success"]
            pid = wait(center_child, "center child", seconds=30)
            hwnd = wait(lambda: center_window(pid), "center window", seconds=30)
            wait(lambda: not app.request("state")["pendingPage"], f"{page} acknowledged", seconds=30)
            if handle is None:
                handle = kernel.OpenProcess(0x410, False, pid)
                assert handle, c.WinError(c.get_last_error())
            results["center"][f"{i}-{page}"] = measure(SimpleNamespace(_handle=handle), sample_seconds)

        assert hwnd is not None and pid is not None
        results["dpi"] = user.GetDpiForWindow(w.HWND(hwnd))
        assert user.PostMessageW(w.HWND(hwnd), 0x10, 0, 0), c.WinError(c.get_last_error())
        wait(lambda: not center_window(pid), "center hidden", seconds=15)
        # Go/settings-center/main.go disables allowIdleExit once localapi starts,
        # keeping the center resident in tray while still destroying the native HWND after centerWindowGrace (3s).
        wait(
            lambda: not center_child() or (not center_window(pid) and not user.IsWindow(w.HWND(hwnd))),
            "center window unloaded cleanly",
            seconds=20,
        )
        results["closedCenterExited"] = True
        app.request_exit()
        return results
    finally:
        if handle:
            kernel.CloseHandle(handle)
        stop(app)


if __name__ == "__main__":
    parser = argparse.ArgumentParser()
    parser.add_argument("--runtime", type=Path, required=True)
    parser.add_argument("--report", type=Path, required=True)
    parser.add_argument("--sample-seconds", type=float, default=1.5)
    parser.add_argument("--pages", nargs="+", default=list(DEFAULT_PAGES))
    parser.add_argument("--max-island-mib", type=float, default=220.0)
    parser.add_argument("--max-center-mib", type=float, default=320.0)
    parser.add_argument(
        "--enforce",
        action="store_true",
        help="fail if island or center memory exceeds configured budgets",
    )
    args = parser.parse_args()
    args.report.parent.mkdir(parents=True, exist_ok=True)
    report = verify(
        args.runtime.resolve(),
        args.report.resolve().parent / "budget-data",
        sample_seconds=max(0.5, args.sample_seconds),
        pages=tuple(args.pages),
    )
    island_phases = [report[p] for p in ("resident", "expanded")]
    report["meetsBudget"] = (
        max(p["workingMiB"] for p in island_phases) <= args.max_island_mib
        and max(p["maxSamplePrivateMiB"] for p in report["center"].values()) <= args.max_center_mib
        and report["closedCenterExited"]
    )
    args.report.write_text(json.dumps(report, ensure_ascii=False, indent=2) + "\n", encoding="utf-8")
    print(json.dumps(report, ensure_ascii=False), flush=True)
    if args.enforce and not report["meetsBudget"]:
        raise SystemExit("Memory budget exceeded or center did not exit cleanly")
