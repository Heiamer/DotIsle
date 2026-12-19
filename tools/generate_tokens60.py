#!/usr/bin/env python3
"""Generate Cpp/island-core/include/tokens60.h from Go/settings-center/themes/tokens60.json."""

from __future__ import annotations

import argparse
import json
import sys
from pathlib import Path

REPO_ROOT = Path(__file__).resolve().parents[1]
JSON_PATH = REPO_ROOT / "Go" / "settings-center" / "themes" / "tokens60.json"
HEADER_PATH = REPO_ROOT / "Cpp" / "island-core" / "include" / "tokens60.h"


def parse_hex_rgb(value: str) -> str:
    s = value.strip()
    if s.startswith("#"):
        s = s[1:]
    if len(s) != 6:
        raise ValueError(f"Expected 6-digit hex color, got {value!r}")
    int(s, 16)
    return f"0x{s.upper()}u"


def fmt_float(value: float | int) -> str:
    text = f"{float(value):.4f}".rstrip("0").rstrip(".")
    if "." not in text:
        text += ".0"
    return f"{text}f"


def fmt_alpha_color(obj: dict) -> str:
    return f"AlphaColor{{{parse_hex_rgb(obj['rgb'])}, {fmt_float(obj['alpha'])}}}"


def render_palette(name: str, dark: bool, data: dict) -> str:
    lines = [
        f"inline constexpr Palette {name} = {{",
        f"    .dark = {'true' if dark else 'false'},",
        f"    .bgSidebar = {parse_hex_rgb(data['bgSidebar'])},",
        f"    .bgCanvas = {parse_hex_rgb(data['bgCanvas'])},",
        f"    .bgSurface = {parse_hex_rgb(data['bgSurface'])},",
        f"    .borderSurface = {fmt_alpha_color(data['borderSurface'])},",
        f"    .shadowSurface = {fmt_alpha_color(data['shadowSurface'])},",
        f"    .hasSurfaceShadow = {'true' if data['hasSurfaceShadow'] else 'false'},",
        f"    .bgInset = {parse_hex_rgb(data['bgInset'])},",
        f"    .bgControl = {parse_hex_rgb(data['bgControl'])},",
        f"    .bgControlSelected = {parse_hex_rgb(data['bgControlSelected'])},",
        f"    .shadowSelected = {fmt_alpha_color(data['shadowSelected'])},",
        f"    .hasSelectedShadow = {'true' if data['hasSelectedShadow'] else 'false'},",
        f"    .bgRowHover = {fmt_alpha_color(data['bgRowHover'])},",
        f"    .bgRowActive = {fmt_alpha_color(data['bgRowActive'])},",
        f"    .divider = {fmt_alpha_color(data['divider'])},",
        f"    .switchTrackOff = {parse_hex_rgb(data['switchTrackOff'])},",
        f"    .textPrimary = {parse_hex_rgb(data['textPrimary'])},",
        f"    .textSecondary = {parse_hex_rgb(data['textSecondary'])},",
        f"    .textTertiary = {parse_hex_rgb(data['textTertiary'])},",
        f"    .accent = {parse_hex_rgb(data['accent'])},",
        f"    .accentTextOn = {parse_hex_rgb(data['accentTextOn'])},",
        f"    .semFocus = {parse_hex_rgb(data['semFocus'])},",
        f"    .semWater = {parse_hex_rgb(data['semWater'])},",
        f"    .semHealth = {parse_hex_rgb(data['semHealth'])},",
        f"    .semWarning = {parse_hex_rgb(data['semWarning'])},",
        f"    .semCritical = {parse_hex_rgb(data['semCritical'])},",
        f"    .semMusic = {parse_hex_rgb(data['semMusic'])},",
        "};",
    ]
    return "\n".join(lines)


def render_header(spec: dict) -> str:
    layout = spec["layout"]
    fonts = spec["fonts"]["uiStack"]
    font_entries = "\n".join(f'    L"{f}",' for f in fonts)
    return f"""// Auto-generated from Go/settings-center/themes/tokens60.json.
// Do not edit manually; regenerate with: python3 tools/generate_tokens60.py
#pragma once

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>

namespace dotisle::tokens60 {{

struct AlphaColor {{
    uint32_t rgb;
    float alpha;
}};

struct Palette {{
    bool dark;
    uint32_t bgSidebar;
    uint32_t bgCanvas;
    uint32_t bgSurface;
    AlphaColor borderSurface;
    AlphaColor shadowSurface;
    bool hasSurfaceShadow;
    uint32_t bgInset;
    uint32_t bgControl;
    uint32_t bgControlSelected;
    AlphaColor shadowSelected;
    bool hasSelectedShadow;
    AlphaColor bgRowHover;
    AlphaColor bgRowActive;
    AlphaColor divider;
    uint32_t switchTrackOff;
    uint32_t textPrimary;
    uint32_t textSecondary;
    uint32_t textTertiary;
    uint32_t accent;
    uint32_t accentTextOn;
    uint32_t semFocus;
    uint32_t semWater;
    uint32_t semHealth;
    uint32_t semWarning;
    uint32_t semCritical;
    uint32_t semMusic;
}};

inline constexpr float kMinFontSize = {fmt_float(spec['minFontSize60'])};
inline constexpr uint32_t kCjkMaxWeight = {int(spec['cjkMaxWeight60'])}u;

inline constexpr float kGrid = {fmt_float(layout['grid60'])};
inline constexpr float kCardPad = {fmt_float(layout['cardPad60'])};
inline constexpr float kCardGap = {fmt_float(layout['cardGap60'])};
inline constexpr float kRadiusCard = {fmt_float(layout['radiusCard60'])};
inline constexpr float kRadiusControl = {fmt_float(layout['radiusControl60'])};
inline constexpr float kRadiusSegment = {fmt_float(layout['radiusSegment60'])};
inline constexpr float kRadiusTag = {fmt_float(layout['radiusTag60'])};

inline constexpr std::array<const wchar_t*, {len(fonts)}> kFontFallbacks = {{
{font_entries}
}};

{render_palette("kLight", False, spec["light"])}

{render_palette("kDark", True, spec["dark"])}

inline constexpr const Palette& palette(bool dark) {{
    return dark ? kDark : kLight;
}}

inline constexpr float clampFontSize(float size) {{
    return size < kMinFontSize ? kMinFontSize : size;
}}

inline uint32_t mixRgb(uint32_t a, uint32_t b, float t) {{
    const float u = std::clamp(t, 0.0f, 1.0f);
    auto mixChannel = [u](uint32_t ca, uint32_t cb) -> uint32_t {{
        const float v = static_cast<float>(ca) + (static_cast<float>(cb) - static_cast<float>(ca)) * u;
        return static_cast<uint32_t>(std::lround(std::clamp(v, 0.0f, 255.0f)));
    }};
    const uint32_t r = mixChannel((a >> 16) & 0xFFu, (b >> 16) & 0xFFu);
    const uint32_t g = mixChannel((a >> 8) & 0xFFu, (b >> 8) & 0xFFu);
    const uint32_t bl = mixChannel(a & 0xFFu, b & 0xFFu);
    return (r << 16) | (g << 8) | bl;
}}

inline uint32_t compositeOver(uint32_t base, AlphaColor overlay) {{
    return mixRgb(base, overlay.rgb, overlay.alpha);
}}

#if defined(__dwrite_h__) || defined(DWRITE_EXPORT)
inline const wchar_t* resolveFontFamily(IDWriteFactory* dw) {{
    if (dw) {{
        IDWriteFontCollection* collection = nullptr;
        if (SUCCEEDED(dw->GetSystemFontCollection(&collection)) && collection) {{
            const wchar_t* chosen = nullptr;
            for (const wchar_t* family : kFontFallbacks) {{
                UINT32 index = 0;
                BOOL exists = FALSE;
                if (SUCCEEDED(collection->FindFamilyName(family, &index, &exists)) && exists) {{
                    chosen = family;
                    break;
                }}
            }}
            collection->Release();
            if (chosen) {{
                return chosen;
            }}
        }}
    }}
    return kFontFallbacks[0];
}}
#endif

}} // namespace dotisle::tokens60
"""


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--check", action="store_true", help="Verify header matches JSON without writing.")
    args = parser.parse_args()

    spec = json.loads(JSON_PATH.read_text(encoding="utf-8"))
    generated = render_header(spec)

    if args.check:
        if not HEADER_PATH.is_file():
            print(f"Missing generated header: {HEADER_PATH}", file=sys.stderr)
            return 1
        actual = HEADER_PATH.read_text(encoding="utf-8")
        if actual != generated:
            print(f"{HEADER_PATH} is out of date with {JSON_PATH}; run tools/generate_tokens60.py", file=sys.stderr)
            return 1
        return 0

    HEADER_PATH.parent.mkdir(parents=True, exist_ok=True)
    HEADER_PATH.write_text(generated, encoding="utf-8", newline="\n")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
