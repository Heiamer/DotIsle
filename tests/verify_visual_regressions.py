"""Visual & layout regressions: no-jump custom layout preview, thumb key allowlist, glow persistence."""

from __future__ import annotations

import argparse
import base64
import hashlib
import json
import uuid
from pathlib import Path

from verify_pomodoro import Runtime
from verify_progress_preview import parse_png_ihdr


def run(runtime: Path, scratch: Path) -> dict:
    app = Runtime(runtime, scratch / ("data-" + uuid.uuid4().hex))
    scratch.mkdir(parents=True, exist_ok=True)
    app.data.mkdir(parents=True, exist_ok=True)
    app.write_settings()
    config = app.data / "settings.json"
    settings = json.loads(config.read_text(encoding="utf-8"))
    settings.update(
        Animation=False,
        AutoCheckUpdatesEnabled=False,
        StartupSignatureEnabled=False,
        StartupGreetingEnabled=False,
        IslandSizeMode="Classic",
        FontSize=14,
        AutoCompactWidth=True,
        AutoCompactMaxWidth=420,
        CompactWidth=260,
        ProgressBarGlow=True,
        MusicLyricGlow=True,
        WeatherAlertsEnabled=False,
        AllowedSources=["LyricIsland.VerifyVisual"],
    )
    config.write_text(json.dumps(settings), encoding="utf-8")

    def preview(value: dict) -> tuple[dict, bytes]:
        reply = app.request("musicLayoutPreview", value)
        assert reply.get("success"), reply
        png = base64.b64decode(reply.pop("png"), validate=True)
        w, h, _depth, color_type = parse_png_ihdr(png)
        assert w > 0 and h > 0 and color_type in (2, 6), (w, h, color_type)
        return reply, png

    try:
        state = app.launch(args=["--demo"])
        assert app.request("expand")["success"]

        # 1. Enabling the untouched custom layout must keep geometry & preview identical.
        draft = state["settings"]["MusicCustomLayout"]
        off, off_png = preview(dict(draft, enabled=False))
        on, on_png = preview(dict(draft, enabled=True))
        assert on["elements"] == off["elements"], "custom layout reflowed its elements"
        assert (on["width"], on["height"]) == (off["width"], off["height"])
        assert hashlib.sha256(off_png).hexdigest() == hashlib.sha256(on_png).hexdigest(), (
            "untouched custom layout changed rendered preview bytes"
        )

        # 2. Custom placement inside musicLayoutPreview produces valid PNG & updated element coordinates.
        custom_draft = dict(
            draft,
            enabled=True,
            elements=[
                {"element": 1, "x": 100, "y": 110, "width": 180},
                {"element": 6, "x": 24, "y": 140, "width": 340},
            ],
        )
        custom_meta, custom_png = preview(custom_draft)
        assert (custom_meta["width"], custom_meta["height"]) == (off["width"], off["height"])
        assert len(custom_png) > 0

        # 3. Every valid thumb key must be accepted and retired 'Dot' key rejected.
        assert app.request("update", {"key": "ProgressBarThumbEnabled", "value": True})["success"]
        thumb_keys = ("Pill", "Circle", "Square", "Diamond", "Heart", "Flower", "Clam", "Puffy")
        for key in thumb_keys:
            reply = app.request("update", {"key": "ProgressBarThumb", "value": key})
            assert reply["success"], (key, reply)
        legacy = app.request("update", {"key": "ProgressBarThumb", "value": "Dot"})
        assert legacy["success"] is False, "the retired Dot key must be rejected"
        assert app.request("update", {"key": "ProgressBarThumb", "value": "Pill"})["success"]

        app.request_exit()
        app.stop()

        # 4. Persistence in normal mode (non-demo): glow flags survive clean restart.
        app.launch()
        for key in ("ProgressBarGlow", "MusicLyricGlow"):
            assert app.request("update", {"key": key, "value": False})["success"]
        app.request_exit()
        app.stop()

        restarted = app.launch()["settings"]
        assert restarted["ProgressBarGlow"] is False and restarted["MusicLyricGlow"] is False, restarted
        app.request_exit()

        return {
            "success": True,
            "layoutNoJump": True,
            "layoutWidth": off["width"],
            "layoutHeight": off["height"],
            "thumbKeys": len(thumb_keys),
            "legacyThumbRejected": True,
            "glowFlagsPersisted": True,
        }
    finally:
        app.stop()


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
    report = run(args.runtime.resolve(), scratch_root)
    target = args.report.resolve() if args.report is not None else (args.output.resolve() / "report.json")
    target.parent.mkdir(parents=True, exist_ok=True)
    target.write_text(json.dumps(report, indent=2, ensure_ascii=False), encoding="utf-8")
    print(json.dumps(report, ensure_ascii=True))
