# -*- coding: utf-8 -*-
"""Compare the popup-center probe reports before/after the 5.5.5 centering fix.

Text extents use the probe's measured advance width (not the layout box), so a
left-aligned short line is measured by its real ink width. Icon boxes come from
the square icon-container fills; right-side controls (pills/buttons/close) are
excluded from the copy block and reserve the content area.
"""
import json
import sys
from pathlib import Path

sys.stdout.reconfigure(encoding="utf-8")
ROOT = Path(__file__).resolve().parent

# (text, size) pairs that are right-side controls, not part of the copy block.
CONTROL_TEXTS = {
    ("16°C", 12.0), ("-3°C", 12.0),
    ("92%", 13.0), ("12%", 13.0),
    ("知道了", 12.5), ("+250 mL", 12.5),
    ("复制", 13.0), ("已复制", 13.0), ("重试", 13.0),
}
CONTROL_SHAPES = {
    (74.0, 30.0), (68.0, 34.0), (88.0, 34.0), (64.0, 34.0),
    (36.0, 36.0), (76.0, 32.0), (32.0, 32.0),
}
ICON_SIZES = {26.0, 30.0, 40.0, 46.0}


def load(side):
    data = json.loads((ROOT / side / "report.json").read_text(encoding="utf-8"))
    return {e["name"]: e for e in data["entries"]}


def reconstructed_draws(e):
    """Pre-fix icon/control boxes for the first capture (it predates draw probes).

    These are the 5.5.5 painter constants before this change: alert tiles at
    x+18 (quota/balance at y+18), notification 46 at x+18, verification 40 at
    x+16, OSD badge 26 / icon 30 at x+12, right controls flush to the 18 pad.
    """
    x, y, w, h = e["card"]
    name = e["name"]
    out = []
    if "verification" in name:
        out.append({"kind": "fill", "rect": [x + 16.0, y + (h - 40.0) / 2.0, 40.0, 40.0]})
        out.append({"kind": "fill", "rect": [x + w - 16.0 - 76.0, y + (h - 32.0) / 2.0, 76.0, 32.0]})
    elif "osd" in name:
        size = 26.0 if "greeting" in name else 30.0
        out.append({"kind": "fill", "rect": [x + 12.0, y + (h - size) / 2.0, size, size]})
    elif "notice" in name:
        out.append({"kind": "fill", "rect": [x + 18.0, y + (h - 46.0) / 2.0, 46.0, 46.0]})
        out.append({"kind": "fill", "rect": [x + w - 18.0 - 36.0, y + (h - 36.0) / 2.0, 36.0, 36.0]})
    else:
        if "quota" in name or "relay" in name:
            out.append({"kind": "fill", "rect": [x + 18.0, y + 18.0, 46.0, 46.0]})
            if "quota" in name:
                out.append({"kind": "fill", "rect": [x + 78.0, y + h - 18.0 - 56.0, w - 78.0 - 18.0, 56.0]})
        else:
            out.append({"kind": "fill", "rect": [x + 18.0, y + (h - 46.0) / 2.0, 46.0, 46.0]})
        if "weather" in name:
            out.append({"kind": "fill", "rect": [x + w - 18.0 - 74.0, y + (h - 30.0) / 2.0, 74.0, 30.0]})
        if "device" in name:
            out.append({"kind": "fill", "rect": [x + w - 18.0 - 68.0, y + (h - 34.0) / 2.0, 68.0, 34.0]})
        if "wellness" in name:
            bw = 88.0 if "hydration" in name else 64.0
            out.append({"kind": "fill", "rect": [x + w - 18.0 - bw, y + (h - 34.0) / 2.0, bw, 34.0]})
    return out


def draws_of(e):
    return e["draws"] if "draws" in e else reconstructed_draws(e)


def text_extent(t):
    x, y, w, h = t["rect"]
    tw = min(t["width"], w)
    a = t["align"]
    if a >= 0.999:
        x = x + w - tw
    elif a > 0.001:
        x = x + (w - tw) / 2.0
    return (x, y, x + tw, y + h)


def union(boxes):
    boxes = [b for b in boxes if b]
    if not boxes:
        return None
    return (
        min(b[0] for b in boxes), min(b[1] for b in boxes),
        max(b[2] for b in boxes), max(b[3] for b in boxes),
    )


def center(b):
    return ((b[0] + b[2]) / 2.0, (b[1] + b[3]) / 2.0)


def analyze(e):
    card = e["card"]
    # Notice captures record the padded banner host (436x116); the visible shell
    # is the 404x92 card the painter used (icon at x+18, y+23).
    if "notice" in e["name"]:
        icon = next((d["rect"] for d in draws_of(e)
                     if d["kind"] == "fill" and abs(d["rect"][2] - 46.0) < 0.6
                     and abs(d["rect"][3] - 46.0) < 0.6), None)
        if icon:
            card = [icon[0] - 18.0, icon[1] - 23.0, 404.0, 92.0]
    card_box = (card[0], card[1], card[0] + card[2], card[1] + card[3])
    ccx, ccy = center(card_box)

    icon_box = None
    content_fills = []
    control_boxes = []
    for d in draws_of(e):
        x, y, w, h = d["rect"]
        key = (round(w, 1), round(h, 1))
        if d["kind"] == "fill" and key in CONTROL_SHAPES:
            control_boxes.append((x, y, x + w, y + h))
        elif d["kind"] == "fill" and abs(w - h) < 0.6 and round(w, 1) in ICON_SIZES and icon_box is None:
            icon_box = (x, y, x + w, y + h)
        elif d["kind"] == "fill" and w >= 150.0 and h >= 40.0:
            content_fills.append((x, y, x + w, y + h))

    def extent_inside(box, outer):
        cx, cy = center(box)
        return outer[0] - 1.0 <= cx <= outer[2] + 1.0 and outer[1] - 1.0 <= cy <= outer[3] + 1.0

    copy = [t for t in e["texts"] if (t["text"], t["size"]) not in CONTROL_TEXTS]
    copy_boxes = [text_extent(t) for t in copy]

    # Hydration paints its round tile on the canvas directly (no fill probe):
    # the copy column always starts 46+14 DIP right of the icon.
    if icon_box is None and copy_boxes:
        left = min(b[0] for b in copy_boxes)
        size = 46.0
        icon_box = (left - size - 14.0, card[1] + (card[3] - size) / 2.0,
                    left - 14.0, card[1] + (card[3] + size) / 2.0)

    # The fallback app letter drawn inside the icon tile is a glyph, not copy.
    if icon_box:
        copy = [t for t in copy if not extent_inside(text_extent(t), icon_box)]
        copy_boxes = [text_extent(t) for t in copy]
    text_box = union(copy_boxes)

    group = union([icon_box, text_box] + content_fills)
    is_osd = "osd" in e["name"]
    inset = 16.0 if "verification" in e["name"] else (12.0 if is_osd else 18.0)
    area_left = card[0] + inset
    if control_boxes:
        area_right = min(b[0] for b in control_boxes) - 12.0
    else:
        area_right = card[0] + card[2] - (12.0 if is_osd else 18.0)

    out = {
        "name": e["name"], "surface": e["surface"], "dpi": e["dpi"],
        "card": card_box, "card_center": (ccx, ccy),
        "text_box": text_box, "icon_box": icon_box, "group_box": group,
        "controls": control_boxes, "area": (area_left, area_right),
        "texts": [{"text": t["text"], "size": t["size"],
                   "box": text_extent(t),
                   "baseline": t["rect"][1] + t["rect"][3] / 2.0 + t["size"] * 0.34}
                  for t in copy],
    }
    if text_box:
        tx, ty = center(text_box)
        out["text_d"] = (tx - ccx, ty - ccy)
    if icon_box:
        ix, iy = center(icon_box)
        out["icon_d"] = (ix - ccx, iy - ccy)
    if group:
        gx, gy = center(group)
        out["group_d"] = (gx - ccx, gy - ccy)
        out["group_area_dx"] = gx - (area_left + area_right) / 2.0
    return out


def quota_pixels(side):
    """Ink-level audit of the 404x168 quota card (SmokedCrystal preview frame)."""
    import numpy as np
    from PIL import Image
    data = json.loads((ROOT / side / "report.json").read_text(encoding="utf-8"))
    e = next(x for x in data["entries"] if x["name"] == "top-quota-low")
    x0, y0, w, h = [int(round(v)) for v in e["card"]]
    im = np.asarray(Image.open(ROOT / side / "top-quota-low.png").convert("RGB")).astype(int)
    sub = im[y0:y0 + h, x0:x0 + w]
    amber = (sub[:, :, 0] > 25) & (sub[:, :, 0] > sub[:, :, 1] + 8) & (sub[:, :, 1] >= sub[:, :, 2])
    ys, xs = np.where(amber)
    m = ys < 80
    icon = (int(xs[m].min()), int(ys[m].min()), int(xs[m].max()), int(ys[m].max()))
    band = sub[20:52, 70:310]
    white = (band[:, :, 0] > 140) & (band[:, :, 1] > 140) & (band[:, :, 2] > 140)
    ys, xs = np.where(white)
    title = (int(xs.min()) + 70, int(ys.min()) + 20, int(xs.max()) + 70, int(ys.max()) + 20)
    d = np.abs(sub - np.array([28, 28, 29])).sum(2)
    g = d < 9
    import collections
    rows = collections.Counter(np.where(g)[0])
    cols = collections.Counter(np.where(g)[1])
    rr = sorted(y for y, c in rows.items() if c > 150)
    cc = sorted(x for x, c in cols.items() if c > 25)
    cx0, cy0, cx1, cy1 = cc[0], rr[0], cc[-1], rr[-1]
    cell = (cx0, cy0, cx1, cy1)
    c = sub[cy0:cy1 + 1, cx0:cx1 + 1]
    lab = c[:30, :120]
    lg = (np.abs(lab[:, :, 0] - lab[:, :, 2]) < 12) & (lab.sum(2) > 150) & (lab.sum(2) < 640)
    ys, xs = np.where(lg)
    label = (int(xs.min()), int(ys.min()), int(xs.max()), int(ys.max()))
    val = c[14:, :120]
    orange = (val[:, :, 0] > 90) & (val[:, :, 0] > val[:, :, 1] + 25)
    ys, xs = np.where(orange)
    value = (int(xs.min()), int(ys.min()) + 14, int(xs.max()), int(ys.max()) + 14)
    ring = c[:, 250:]
    tr = (np.abs(ring[:, :, 0] - ring[:, :, 2]) < 12) & (ring.sum(2) > 110) & (ring.sum(2) < 300)
    ys, xs = np.where(tr)
    ringbox = (int(xs.min()) + 250, int(ys.min()), int(xs.max()) + 250, int(ys.max()))
    cell_cy = (cell[1] + cell[3]) / 2.0
    text_cy = (label[1] + cy0 + value[3] + cy0) / 2.0
    return {
        "side": side,
        "title_center_dy": (title[1] + title[3]) / 2.0 - (icon[1] + icon[3]) / 2.0,
        "title_left_minus_cell_left": title[0] - cell[0],
        "cell_text_center_dy": text_cy - cell_cy,
        "pad_top": label[1],
        "pad_bottom": (cy1 - cy0) - value[3],
        "ring_center_dy": (ringbox[1] + ringbox[3]) / 2.0 - (cy1 - cy0) / 2.0,
        "ring_center_dx": (ringbox[0] + ringbox[2]) / 2.0 - (cx1 - cx0) / 2.0,
    }


def fmt(v):
    return f"{v:+.1f}"


def table(side, names, keyrows):
    rows = []
    for name in names:
        a = analyze(side[name])
        rows.append(a)
    return rows


def main():
    before = load("before")
    after = load("after")
    names = [n for n in after if n in before]
    # dpi-96 entries only in the printed table; JSON keeps both.
    base = [n for n in names if not n.endswith("@192")]
    result = {"entries": [], "quota": [], "osd": []}

    for name in names:
        b = analyze(before[name])
        a = analyze(after[name])
        result["entries"].append({"name": name, "before": b, "after": a})

    # Per-type before -> after table (DIP, dpi 96).
    lines = ["| 类型 | 文字块中心 dx | dy | 图标中心 dx | dy | 整体中心 dx | dy | 整体vs内容区 dx |",
             "|---|---|---|---|---|---|---|---|"]
    for name in base:
        b = analyze(before[name])
        a = analyze(after[name])

        def pair(key):
            bv = b.get(key, (float("nan"),) * 2)
            av = a.get(key, (float("nan"),) * 2)
            return bv, av

        bd, ad = pair("text_d")
        bi, ai = pair("icon_d")
        bg, ag = pair("group_d")
        ba = b.get("group_area_dx", float("nan"))
        aa = a.get("group_area_dx", float("nan"))
        lines.append(
            f"| {name} | {fmt(bd[0])}→{fmt(ad[0])} | {fmt(bd[1])}→{fmt(ad[1])} "
            f"| {fmt(bi[0])}→{fmt(ai[0])} | {fmt(bi[1])}→{fmt(ai[1])} "
            f"| {fmt(bg[0])}→{fmt(ag[0])} | {fmt(bg[1])}→{fmt(ag[1])} "
            f"| {fmt(ba)}→{fmt(aa)} |"
        )

    # Quota card internal alignment.
    qlines = ["| 额度卡 | 标题中心y−图标中心y | 标题左−内卡左 | 内卡文字盒中心y−内卡中心y | 圆环中心−内卡中心 |",
              "|---|---|---|---|---|"]
    for name in base:
        if "quota-low" not in name:
            continue
        for side, bucket in (("before", before), ("after", after)):
            e = bucket[name]
            a = analyze(e)
            icon = a["icon_box"]
            card = e["card"]
            cell = next((d["rect"] for d in draws_of(e)
                         if d["kind"] == "fill" and d["rect"][2] > 150 and 50 <= d["rect"][3] <= 60), None)
            title = next((t for t in a["texts"] if t["size"] == 15.0), None)
            cell_texts = [t for t in a["texts"] if t["size"] in (12.0, 20.0)]
            if not (icon and cell and title and cell_texts):
                continue
            icon_cy = (icon[1] + icon[3]) / 2.0
            title_cy = (title["box"][1] + title["box"][3]) / 2.0
            cell_cx = cell[0] + cell[2] / 2.0
            cell_cy = cell[1] + cell[3] / 2.0
            tb = union([t["box"] for t in cell_texts])
            tcy = (tb[1] + tb[3]) / 2.0
            ring = (cell[0] + cell[2] - 24.0, cell[1] + 28.0)
            qlines.append(
                f"| {name} ({side}) | {fmt(title_cy - icon_cy)} | {fmt(title['box'][0] - cell[0])} "
                f"| {fmt(tcy - cell_cy)} | ({fmt(ring[0] - cell_cx)}, {fmt(ring[1] - cell_cy)}) |"
            )

    # OSD same-row baseline alignment.
    olines = ["| OSD | 标题基线−正文基线 |", "|---|---|"]
    for name in base:
        if not name.startswith(("island-osd-", "top-osd-", "bottom-osd-")):
            continue
        for side, bucket in (("before", before), ("after", after)):
            a = analyze(bucket[name])
            if len(a["texts"]) >= 2:
                t0, t1 = a["texts"][0], a["texts"][1]
                olines.append(f"| {name} ({side}) | {fmt(t0['baseline'] - t1['baseline'])} |")

    md = ["# 5.5.5 弹窗文字/图标居中前后对比（DIP，dpi 96）", ""]
    md += ["说明：dx/dy 为相对卡片中心的偏差；「整体」= 图标 + 文案（额度卡含内卡）。"
           "「整体vs内容区」把右侧控件（药丸/按钮/关闭）先占位后再居中，0 表示在可用内容区正中。", ""]
    md += lines + [""]
    md += ["## 额度卡（Command Code 额度偏低，404×168）内部对齐", ""] + qlines + [""]
    try:
        pb, pa = quota_pixels("before"), quota_pixels("after")
        md += ["### 额度卡像素墨迹（同机渲染帧，DIP）", "",
               "| 指标 | before | after |", "|---|---|---|"]
        for key, label in [
            ("title_center_dy", "标题墨迹中心y − 图标中心y"),
            ("title_left_minus_cell_left", "标题墨迹左 − 内卡左缘"),
            ("cell_text_center_dy", "内卡文字墨迹中心y − 内卡中心y"),
            ("pad_top", "内卡上留白（标签墨迹顶）"),
            ("pad_bottom", "内卡下留白（数值墨迹底）"),
            ("ring_center_dy", "圆环中心y − 内卡中心y"),
            ("ring_center_dx", "圆环中心x − 内卡中心x"),
        ]:
            md.append(f"| {label} | {fmt(pb[key])} | {fmt(pa[key])} |")
        md.append("")
    except Exception as exc:  # pixel audit is optional; probe table already written
        md += [f"（像素墨迹测量不可用：{exc}）", ""]
    md += ["## OSD 同行基线", ""] + olines + [""]
    (ROOT / "measure.md").write_text("\n".join(md), encoding="utf-8")
    (ROOT / "measure.json").write_text(json.dumps(result, ensure_ascii=False, indent=1), encoding="utf-8")
    print("\n".join(md))


if __name__ == "__main__":
    main()
