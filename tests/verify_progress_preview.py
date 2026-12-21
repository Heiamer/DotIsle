"""Exercise all progress styles over the isolated native settings pipe (stdlib only)."""

from __future__ import annotations

import argparse
import base64
import hashlib
import json
import struct
import tempfile
from pathlib import Path

from verify_pomodoro import Runtime

PNG_SIGNATURE = b"\x89PNG\r\n\x1a\n"
STYLES = ("Normal", "Wavy", "Rounded", "Thin", "Thick", "Gradient", "Segmented", "Dots")
THUMBS = (
    "Default",
    "Circle",
    "Square",
    "Pill",
    "Diamond",
    "Flower",
    "Heart",
    "Cookie",
    "Puffy",
    "Clover",
    "Clover8",
    "Gem",
    "Triangle",
    "Pentagon",
    "Cookie12",
    "Clam",
)


def parse_png_ihdr(blob: bytes) -> tuple[int, int, int, int]:
    """Validate PNG signature and IHDR chunk using pure stdlib."""
    assert len(blob) >= 33 and blob[:8] == PNG_SIGNATURE, "invalid PNG signature"
    length, chunk_type = struct.unpack(">I4s", blob[8:16])
    assert chunk_type == b"IHDR" and length == 13, (chunk_type, length)
    width, height, bit_depth, color_type = struct.unpack(">IIBB", blob[16:26])
    assert b"IDAT" in blob and b"IEND" in blob, "missing IDAT or IEND chunk"
    return width, height, bit_depth, color_type


def run(runtime: Path, scratch: Path, report_path: Path | None = None, output: Path | None = None) -> dict:
    scratch.mkdir(parents=True, exist_ok=True)
    if output is not None:
        output.mkdir(parents=True, exist_ok=True)
    with tempfile.TemporaryDirectory(dir=scratch, prefix="progress-") as data:
        app = Runtime(runtime, Path(data))
        try:
            app.write_settings()
            app.launch(args=["--demo"])

            def capture(**override):
                payload = {
                    "width": 444,
                    "ink": 0x2F486B,
                    "rail": 0xC5CFDD,
                    "animate": True,
                    "glow": False,
                    "thumbOn": False,
                    "spin": False,
                }
                payload.update(override)
                response = app.request("playbackProgressPreview", payload)
                assert response.get("success"), response
                blob = base64.b64decode(response["png"], validate=True)
                width, height, _bit_depth, color_type = parse_png_ihdr(blob)
                assert width > 0 and height > 0, (width, height)
                assert color_type in (2, 6), f"unexpected PNG color type: {color_type}"
                return hashlib.sha256(blob).hexdigest(), (width, height)

            styles = {style: capture(bar=style) for style in STYLES}
            assert len({digest for digest, _ in styles.values()}) == len(STYLES), (
                "two distinct bar styles draw identically"
            )
            thumbs = {style: capture(bar="Normal", thumbOn=True, thumb=style)[0] for style in THUMBS}
            # Validate each offered thumb actually differs from hidden; some designs can share a silhouette.
            assert all(digest != styles["Normal"][0] for digest in thumbs.values())
            assert capture(bar="Wavy", animate=False)[0] != styles["Wavy"][0]
            assert capture(bar="Normal", glow=True)[0] != styles["Normal"][0]
            assert capture(bar="Normal", thumbOn=True, thumb="Diamond", spin=True)[0] != thumbs["Diamond"]
            app.request_exit()
            report = {
                "success": True,
                "bars": list(styles),
                "thumbs": list(thumbs),
                "previewSize": list(styles["Normal"][1]),
                "animatedWave": True,
                "glow": True,
                "spin": True,
            }
            if report_path is not None:
                report_path.parent.mkdir(parents=True, exist_ok=True)
                report_path.write_text(json.dumps(report, indent=2), encoding="utf-8")
            if output is not None:
                (output / "progress-report.json").write_text(json.dumps(report, indent=2), encoding="utf-8")
            print(json.dumps(report))
            return report
        finally:
            app.stop()


if __name__ == "__main__":
    p = argparse.ArgumentParser()
    p.add_argument("--runtime", required=True, type=Path)
    p.add_argument("--scratch", required=True, type=Path)
    p.add_argument("--report", type=Path)
    p.add_argument("--output", type=Path)
    a = p.parse_args()
    if a.report is None and a.output is None:
        p.error("either --report or --output is required")
    run(a.runtime, a.scratch, report_path=a.report, output=a.output)
