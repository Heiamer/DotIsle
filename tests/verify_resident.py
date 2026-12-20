"""Exercise real idle/task residency, Classic/Mini modes, and clean restart handoffs."""

from __future__ import annotations

import argparse
import ctypes
import json
import time
import traceback
import uuid
from pathlib import Path

from verify_pomodoro import Runtime


def run(runtime: Path, report_path: Path) -> dict:
    # Park the real pointer away from the island so hover does not interfere.
    ctypes.windll.user32.SetCursorPos(0, 0)
    report: dict = {"success": False, "checks": [], "snapshots": {}}
    report_path.parent.mkdir(parents=True, exist_ok=True)
    app = Runtime(runtime, report_path.parent / ("resident-data-" + uuid.uuid4().hex))

    def state_when(predicate, timeout: float = 10.0) -> dict:
        end = time.monotonic() + timeout
        state: dict = {}
        while time.monotonic() < end:
            state = app.request("state")
            if predicate(state):
                return state
            time.sleep(0.1)
        raise AssertionError(state)

    def setting(key: str, value) -> None:
        reply = app.request("update", {"key": key, "value": value})
        assert reply.get("success"), reply

    try:
        app.data.mkdir(parents=True, exist_ok=True)
        app.write_settings()
        path = app.data / "settings.json"
        settings = json.loads(path.read_text(encoding="utf-8"))
        settings.update(
            NotificationsEnabled=True,
            PauseNotifications=False,
            StartupSignatureEnabled=False,
            StartupGreetingEnabled=False,
            WeatherAlertsEnabled=False,
            Animation=False,
            IslandKeepVisibleEnabled=False,
            AllowedSources=["LyricIsland.Verify13"],
        )
        path.write_text(json.dumps(settings), encoding="utf-8")

        state = app.start(preserve_settings=True)
        assert not state["settings"]["IslandKeepVisibleEnabled"]
        assert isinstance(state.get("persistent"), dict), state
        assert isinstance(state.get("idleFallbackStatus"), dict), state
        state_when(lambda s: not s["islandVisible"])
        report["checks"].append("Default off: idle island stays hidden")

        setting("IslandSizeMode", "Classic")
        setting("IslandKeepVisibleEnabled", True)
        visible = state_when(lambda s: s["islandVisible"] and s["compactHeight"] == 42)
        report["snapshots"]["Classic:resident"] = {
            "islandVisible": visible["islandVisible"],
            "islandEnabled": visible["islandEnabled"],
            "compactHeight": visible["compactHeight"],
        }

        assert app.request("expand")["success"]
        state_when(lambda s: s["expanded"] and s["islandVisible"])
        assert app.request("collapse")["success"]
        state_when(lambda s: not s["expanded"])

        timer = app.create({"mode": "pomodoro", "focus": 60, "rest": 60, "rounds": 1})
        state_when(lambda s: s["islandVisible"] and any(t["id"] == timer for t in s["timers"]))

        # Clean restart retains the timer and resident setting.
        app.request_exit()
        app.stop()
        app.start(preserve_settings=True)
        assert app.act(timer, "resume")["success"]
        state_when(lambda s: s["islandVisible"] and any(t["id"] == timer and t["running"] for t in s["timers"]))
        assert app.act(timer, "delete")["success"]
        state_when(lambda s: all(t["id"] != timer for t in s["timers"]))

        setting("PauseNotifications", False)
        assert app.request("notificationPreview")["success"]
        state_when(lambda s: s["notificationVisible"])

        assert app.request("toggleVisibility")["success"]
        state_when(lambda s: not s["islandEnabled"])
        assert app.request("toggleVisibility")["success"]
        state_when(lambda s: s["islandEnabled"] and s["islandVisible"])
        report["checks"].append("Classic: resident height=42, expand/collapse, timer restart handoff, preview & toggle")

        # Retired Mini size mode must converge cleanly to Classic (compactHeight=42) for legacy configs.
        setting("IslandSizeMode", "Mini")
        converged = state_when(
            lambda s: s["islandVisible"] and s["settings"]["IslandSizeMode"] == "Classic" and s["compactHeight"] == 42
        )
        report["snapshots"]["Mini->Classic:converged"] = {
            "islandSizeMode": converged["settings"]["IslandSizeMode"],
            "compactHeight": converged["compactHeight"],
        }
        report["checks"].append("Legacy Mini IslandSizeMode converges to Classic (height=42)")

        app.request_exit()
        app.stop()
        restarted = app.start(preserve_settings=True)
        assert restarted["settings"]["IslandKeepVisibleEnabled"] is True
        state_when(lambda s: s["islandVisible"])
        setting("IslandKeepVisibleEnabled", False)
        state_when(lambda s: not s["islandVisible"])
        report["checks"].append("Resident preference survives restart; disabling restores auto-hide")
        app.request_exit()
        report["success"] = True
    except Exception:
        report["error"] = traceback.format_exc()
        raise
    finally:
        app.stop()
        report_path.write_text(json.dumps(report, ensure_ascii=False, indent=2), encoding="utf-8")
    return report


if __name__ == "__main__":
    parser = argparse.ArgumentParser()
    parser.add_argument("--runtime", type=Path)
    parser.add_argument("--binary-dir", type=Path)
    parser.add_argument("--report", type=Path, required=True)
    args = parser.parse_args()
    runtime_dir = args.runtime or args.binary_dir
    if runtime_dir is None:
        parser.error("either --runtime or --binary-dir is required")
    print(json.dumps(run(runtime_dir.resolve(), args.report.resolve()), ensure_ascii=False))
