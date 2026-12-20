"""Exercise reminderPlugins configuration, validation, hydration logging, and clean restart persistence."""

from __future__ import annotations

import argparse
import json
import uuid
from pathlib import Path

from verify_pomodoro import Runtime


def verify(runtime: Path, report: Path) -> dict:
    report.parent.mkdir(parents=True, exist_ok=True)
    app = Runtime(runtime.resolve(), report.parent / ("reminders-" + uuid.uuid4().hex))
    checks: list[str] = []

    def configure(plugin_id: str, **value) -> dict:
        return app.request("reminderPluginConfigure", dict(id=plugin_id, **value))

    def expect(result: dict) -> dict:
        assert result.get("success"), result
        return result

    try:
        app.data.mkdir(parents=True, exist_ok=True)
        app.write_settings()
        path = app.data / "settings.json"
        settings = json.loads(path.read_text(encoding="utf-8"))
        settings.update(
            StartupSignatureEnabled=False,
            StartupGreetingEnabled=False,
            WeatherAlertsEnabled=False,
            Animation=False,
            AllowedSources=["LyricIsland.Verify13"],
        )
        path.write_text(json.dumps(settings), encoding="utf-8")

        app.start(preserve_settings=True)
        assert not configure("unknown-plugin", enabled=True)["success"], "unknown reminder plugin must be rejected"

        for plugin_id in ("sedentary", "hydration"):
            for bad in (0, 1441):
                assert not configure(plugin_id, minutes=bad)["success"], (plugin_id, bad)
            expect(configure(plugin_id, minutes=1, enabled=True))
        checks.append("Unknown plugin and out-of-range intervals rejected; valid 1-minute config applied")

        expect(configure("hydration", goalMl=1600, servingMl=175))
        first_record = expect(app.request("hydrationRecord"))
        assert first_record["hydrationToday"]["drankMl"] == 175, first_record
        second_record = expect(app.request("hydrationRecord"))
        assert second_record["hydrationToday"]["drankMl"] == 350, second_record
        checks.append("Hydration goal/serving configured and explicit servings accumulated (175 -> 350 mL)")

        app.request_exit()
        app.stop()

        restarted = app.start(preserve_settings=True)
        for plugin_id in ("sedentary", "hydration"):
            item = restarted["reminderPlugins"][plugin_id]
            assert item["enabled"] is True and item["minutes"] == 1, item
        assert restarted["reminderPlugins"]["hydration"]["goalMl"] == 1600, restarted["reminderPlugins"]["hydration"]
        assert restarted["reminderPlugins"]["hydration"]["servingMl"] == 175, restarted["reminderPlugins"]["hydration"]
        assert restarted["hydrationToday"]["drankMl"] == 350, restarted["hydrationToday"]
        checks.append("Reminder plugin settings and daily hydration total survived clean restart")

        for plugin_id in ("sedentary", "hydration"):
            expect(configure(plugin_id, enabled=False))
        final_state = app.request("state")
        assert all(not final_state["reminderPlugins"][k]["enabled"] for k in ("sedentary", "hydration"))
        checks.append("Both reminder plugins disabled cleanly")

        app.request_exit()
        payload = {"success": True, "checks": checks, "hydrationDrankMl": 350}
        report.write_text(json.dumps(payload, indent=2, ensure_ascii=False), encoding="utf-8")
        print(json.dumps(payload, ensure_ascii=False))
        return payload
    finally:
        app.stop()


if __name__ == "__main__":
    parser = argparse.ArgumentParser()
    parser.add_argument("--runtime", type=Path, required=True)
    parser.add_argument("--report", type=Path, required=True)
    options = parser.parse_args()
    verify(options.runtime, options.report.resolve())
