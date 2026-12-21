"""Visual & layout regressions: no-jump custom layout preview, thumb key allowlist, glow persistence."""

from __future__ import annotations

import argparse
import base64
import json
import struct
import uuid
import zlib
from pathlib import Path

PNG_SIGNATURE = b"\x89PNG\r\n\x1a\n"


def parse_png_ihdr(blob: bytes) -> tuple[int, int, int, int]:
    """Validate PNG signature and IHDR chunk using pure stdlib."""
    assert len(blob) >= 33 and blob[:8] == PNG_SIGNATURE, "invalid PNG signature"
    length, chunk_type = struct.unpack(">I4s", blob[8:16])
    assert chunk_type == b"IHDR" and length == 13, (chunk_type, length)
    width, height, bit_depth, color_type = struct.unpack(">IIBB", blob[16:26])
    assert b"IDAT" in blob and b"IEND" in blob, "missing IDAT or IEND chunk"
    return width, height, bit_depth, color_type


def _paeth_predictor(a: int, b: int, c: int) -> int:
    p = a + b - c
    pa = abs(p - a)
    pb = abs(p - b)
    pc = abs(p - c)
    if pa <= pb and pa <= pc:
        return a
    if pb <= pc:
        return b
    return c


def decode_png_pixels(blob: bytes) -> tuple[int, int, int, bytes]:
    """Decode an 8-bit non-interlaced RGB/RGBA PNG into raw pixel bytes using pure stdlib."""
    width, height, bit_depth, color_type = parse_png_ihdr(blob)
    compression, filter_method, interlace = struct.unpack(">BBB", blob[26:29])
    assert bit_depth == 8 and color_type in (2, 6), (bit_depth, color_type)
    assert (compression, filter_method, interlace) == (0, 0, 0), (compression, filter_method, interlace)

    channels = 4 if color_type == 6 else 3
    row_bytes = width * channels
    stride = 1 + row_bytes

    idat_parts: list[bytes] = []
    offset = 8
    while offset + 8 <= len(blob):
        length, chunk_type = struct.unpack(">I4s", blob[offset : offset + 8])
        data_start = offset + 8
        data_end = data_start + length
        if chunk_type == b"IDAT":
            idat_parts.append(blob[data_start:data_end])
        elif chunk_type == b"IEND":
            break
        offset = data_end + 4

    raw = zlib.decompress(b"".join(idat_parts))
    assert len(raw) >= stride * height, (len(raw), stride * height)

    pixels = bytearray(height * row_bytes)
    prev = bytearray(row_bytes)
    for y in range(height):
        row_start = y * stride
        filter_type = raw[row_start]
        scanline = raw[row_start + 1 : row_start + stride]
        recon = bytearray(row_bytes)
        if filter_type == 0:
            recon[:] = scanline
        elif filter_type == 1:
            for i in range(row_bytes):
                left = recon[i - channels] if i >= channels else 0
                recon[i] = (scanline[i] + left) & 0xFF
        elif filter_type == 2:
            for i in range(row_bytes):
                recon[i] = (scanline[i] + prev[i]) & 0xFF
        elif filter_type == 3:
            for i in range(row_bytes):
                left = recon[i - channels] if i >= channels else 0
                up = prev[i]
                recon[i] = (scanline[i] + ((left + up) >> 1)) & 0xFF
        elif filter_type == 4:
            for i in range(row_bytes):
                left = recon[i - channels] if i >= channels else 0
                up = prev[i]
                up_left = prev[i - channels] if i >= channels else 0
                recon[i] = (scanline[i] + _paeth_predictor(left, up, up_left)) & 0xFF
        else:
            raise ValueError(f"unsupported PNG filter type: {filter_type}")
        dst = y * row_bytes
        pixels[dst : dst + row_bytes] = recon
        prev = recon

    return width, height, channels, bytes(pixels)


def compare_png_top_region(
    left_png: bytes,
    right_png: bytes,
    ratio: float = 0.6,
) -> tuple[int, tuple[int, int] | None]:
    """Compare decoded RGB/RGBA pixels in the top `ratio` region of two PNGs.

    Returns `(diff_pixel_count, first_diff_xy)` where `first_diff_xy` is `(x, y)` or `None`.
    """
    lw, lh, lch, left_pixels = decode_png_pixels(left_png)
    rw, rh, rch, right_pixels = decode_png_pixels(right_png)
    assert (lw, lh, lch) == (rw, rh, rch), ((lw, lh, lch), (rw, rh, rch))

    top_rows = max(1, int(lh * ratio))
    row_bytes = lw * lch
    top_len = top_rows * row_bytes
    if left_pixels[:top_len] == right_pixels[:top_len]:
        return 0, None

    diff_pixels = 0
    first_diff: tuple[int, int] | None = None
    for y in range(top_rows):
        row_offset = y * row_bytes
        if left_pixels[row_offset : row_offset + row_bytes] == right_pixels[row_offset : row_offset + row_bytes]:
            continue
        for x in range(lw):
            px = row_offset + x * lch
            if left_pixels[px : px + lch] != right_pixels[px : px + lch]:
                if first_diff is None:
                    first_diff = (x, y)
                diff_pixels += 1
    return diff_pixels, first_diff


def run(runtime: Path, scratch: Path) -> dict:
    from _harness import poll_until
    from verify_pomodoro import Runtime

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
        IslandKeepVisibleEnabled=True,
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
        state = app.launch()
        # Wait for the live renderer to become active and stay resident so consecutive
        # musicLayoutPreview calls use the same window DPI instead of racing the 144-DPI offscreen fallback.
        poll_until(
            lambda: app.request("state").get("islandVisible"),
            timeout=10.0,
            on_timeout=lambda _: AssertionError("resident island did not become visible before preview"),
        )

        # 1. Enabling the untouched custom layout must keep geometry & top 60% decoded pixels 100% identical
        # (bottom 40% may vary across frames due to progress bar/animation or WIC filter choices).
        draft = state["settings"]["MusicCustomLayout"]
        off, off_png = preview(dict(draft, enabled=False))
        on, on_png = preview(dict(draft, enabled=True))
        assert on["elements"] == off["elements"], "custom layout reflowed its elements"
        assert (on["width"], on["height"]) == (off["width"], off["height"])
        diff_pixels, first_diff = compare_png_top_region(off_png, on_png, 0.6)
        assert diff_pixels == 0, (
            f"untouched custom layout changed top 60% rendered pixels: "
            f"diff_pixels={diff_pixels}, first_diff={first_diff}"
        )

        # 2. Custom layout parameters inside musicLayoutPreview produce valid PNG & updated element coordinates.
        custom_draft = dict(
            draft,
            enabled=True,
            alignment=1,
            gap=12,
            coverSize=64,
        )
        custom_meta, custom_png = preview(custom_draft)
        assert (custom_meta["width"], custom_meta["height"]) == (off["width"], off["height"])
        assert custom_meta["elements"] != off["elements"], "custom layout parameters did not update elements"
        assert custom_png != off_png, "custom layout parameters did not update rendered preview"

        # 3. Every valid thumb key must be accepted and retired 'Dot' key rejected.
        assert app.request("update", {"key": "ProgressBarThumbEnabled", "value": True})["success"]
        thumb_keys = ("Pill", "Circle", "Square", "Diamond", "Heart", "Flower", "Clam", "Puffy")
        for key in thumb_keys:
            reply = app.request("update", {"key": "ProgressBarThumb", "value": key})
            assert reply["success"], (key, reply)
        legacy = app.request("update", {"key": "ProgressBarThumb", "value": "Dot"})
        assert legacy["success"] is False, "the retired Dot key must be rejected"
        assert app.request("update", {"key": "ProgressBarThumb", "value": "Pill"})["success"]

        # 4. Persistence: glow flags survive clean restart.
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
