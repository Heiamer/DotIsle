# -*- coding: utf-8 -*-
"""Stack the before/after frame of each popup class into one comparison sheet."""
import json
import sys
from pathlib import Path

from PIL import Image, ImageDraw, ImageFont

sys.stdout.reconfigure(encoding="utf-8")
ROOT = Path(__file__).resolve().parent
FONT = "C:/Windows/Fonts/arial.ttf"
NAMES = [
    "top-quota-low", "top-weather-rain", "top-greeting", "top-device-connected",
    "top-wellness-hydration", "top-notice-chat", "top-verification",
    "bottom-osd-caps", "bottom-osd-greeting",
]


def cards(side):
    data = json.loads((ROOT / side / "report.json").read_text(encoding="utf-8"))
    return {e["name"]: e["card"] for e in data["entries"]}


def crop(side, name, card):
    im = Image.open(ROOT / side / f"{name}.png").convert("RGB")
    x, y, w, h = card
    pad = 10
    box = (max(0, int(x - pad)), max(0, int(y - pad)),
           min(im.width, int(x + w + pad)), min(im.height, int(y + h + pad)))
    return im.crop(box)


def main():
    before, after = cards("before"), cards("after")
    font = ImageFont.truetype(FONT, 16)
    for name in NAMES:
        if name not in before or name not in after:
            continue
        pairs = []
        for side, table in (("before", before), ("after", after)):
            c = crop(side, name, table[name])
            c = c.resize((c.width * 2, c.height * 2), Image.NEAREST)
            pairs.append((side, c))
        width = max(c.width for _, c in pairs) + 16
        height = sum(c.height for _, c in pairs) + 16 + 22 * len(pairs)
        sheet = Image.new("RGB", (width, height), (0, 0, 0))
        draw = ImageDraw.Draw(sheet)
        y = 8
        for side, c in pairs:
            draw.text((8, y), side, fill=(180, 180, 180), font=font)
            y += 22
            sheet.paste(c, (8, y))
            y += c.height + 6
        sheet.save(ROOT / f"compare-{name}.png")
        print("wrote", f"compare-{name}.png", sheet.size)


if __name__ == "__main__":
    main()
