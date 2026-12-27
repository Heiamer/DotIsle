#include "skia_island_cards.h"

#include "yoga_skia_ui.h"

#ifdef _MSC_VER
#pragma warning(push, 0)
#endif
#include <include/core/SkCanvas.h>
#include <include/core/SkColor.h>
#include <include/core/SkData.h>
#include <include/core/SkFont.h>
#include <include/core/SkFontMetrics.h>
#include <include/core/SkImage.h>
#include <include/core/SkMaskFilter.h>
#include <include/core/SkPaint.h>
#include <include/core/SkPath.h>
#include <include/core/SkPathBuilder.h>
#include <include/core/SkRRect.h>
#include <include/core/SkSurface.h>
#include <include/effects/SkGradient.h>
#ifdef _MSC_VER
#pragma warning(pop)
#endif

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <string>

namespace island::skia_island {
namespace {

using namespace island::skia_ui;

constexpr uint32_t kIcnBlue = 0xFF0A84FFu;
constexpr uint32_t kIcnSky = 0xFF64D2FFu;
constexpr uint32_t kIcnGreen = 0xFF30D158u;
constexpr uint32_t kIcnOrange = 0xFFFF9F0Au;
constexpr uint32_t kIcnPurple = 0xFFBF5AF2u;
constexpr uint32_t kIcnRed = 0xFFFF453Au;
constexpr uint32_t kIcnPink = 0xFFFF375Fu;
constexpr uint32_t kIcnLagoon = 0xFF38BDF8u;
constexpr uint32_t kTextPri = 0xFAFFFFFFu;
constexpr uint32_t kTextSec = 0xB8FFFFFFu;
constexpr uint32_t kTextMut = 0x78FFFFFFu;

inline uint32_t rgbToArgb(unsigned rgb, float alpha = 1.f) noexcept {
    const uint32_t a = static_cast<uint32_t>(std::clamp(std::lround(alpha * 255.f), 0L, 255L));
    return (a << 24) | (static_cast<uint32_t>(rgb) & 0x00FFFFFFu);
}

// 轻量 FNV-1a 64-bit 哈希，用于判断灵动岛帧内容是否变更（静止帧零重绘）
struct Hasher {
    uint64_t h = 14695981039346656037ULL;
    void u64(uint64_t v) noexcept {
        h ^= v;
        h *= 1099511628211ULL;
    }
    void f32(float v) noexcept {
        uint32_t bits = 0;
        std::memcpy(&bits, &v, sizeof(bits));
        u64(bits);
    }
    void i32(int32_t v) noexcept { u64(static_cast<uint32_t>(v)); }
    void wstr(std::wstring_view s) noexcept {
        u64(s.size());
        for (wchar_t c : s) u64(static_cast<uint16_t>(c));
    }
};

std::string formatClockSec(int sec, bool minus) {
    sec = std::clamp(sec, 0, 359999);
    char buf[32]{};
    if (sec >= 3600) {
        std::snprintf(buf, sizeof(buf), "%s%d:%02d:%02d", minus ? "-" : "", sec / 3600, (sec / 60) % 60, sec % 60);
    } else {
        std::snprintf(buf, sizeof(buf), "%s%d:%02d", minus ? "-" : "", sec / 60, sec % 60);
    }
    return buf;
}

std::string formatPct(float pct) {
    if (pct < 0.f) return "—";
    return std::to_string(static_cast<int>(std::lround(std::clamp(pct, 0.f, 100.f)))) + "%";
}

// 绘制精确圆头圆弧进度环（带柔和底轨）
void drawProgressArc(SkCanvas& c, float cx, float cy, float r, float stroke, float pct, uint32_t color, float trackAlpha = 0.16f) {
    SkPaint tr;
    tr.setAntiAlias(true);
    tr.setStyle(SkPaint::kStroke_Style);
    tr.setStrokeWidth(stroke);
    tr.setColor(argbF(trackAlpha, color));
    c.drawCircle(cx, cy, r, tr);

    const float frac = std::clamp(pct / 100.f, 0.f, 1.f);
    if (frac > 0.005f) {
        SkPaint fg;
        fg.setAntiAlias(true);
        fg.setStyle(SkPaint::kStroke_Style);
        fg.setStrokeWidth(stroke);
        fg.setStrokeCap(SkPaint::kRound_Cap);
        fg.setColor(color);
        c.drawArc(SkRect::MakeXYWH(cx - r, cy - r, r * 2.f, r * 2.f), -90.f, frac * 360.f, false, fg);
    }
}

// 绘制精准抗锯齿圆形关闭按钮（严格居中于 box）
void drawCloseBtn(SkCanvas& c, const Box& box, bool hot, bool pressed) {
    const float cx = box.left + box.width * 0.5f;
    const float cy = box.top + box.height * 0.5f;
    const float r = std::min(box.width, box.height) * 0.5f;

    SkPaint bg;
    bg.setAntiAlias(true);
    bg.setColor(argbF(pressed ? 0.26f : (hot ? 0.18f : 0.09f), 0xFFFFFFFFu));
    c.drawCircle(cx, cy, r, bg);

    SkPaint bd;
    bd.setAntiAlias(true);
    bd.setStyle(SkPaint::kStroke_Style);
    bd.setStrokeWidth(0.9f);
    bd.setColor(argbF(hot ? 0.28f : 0.14f, 0xFFFFFFFFu));
    c.drawCircle(cx, cy, r - 0.5f, bd);

    SkPaint xP;
    xP.setAntiAlias(true);
    xP.setStyle(SkPaint::kStroke_Style);
    xP.setStrokeWidth(1.55f);
    xP.setStrokeCap(SkPaint::kRound_Cap);
    xP.setColor(argbF(hot ? 0.96f : 0.72f, 0xFFFFFFFFu));
    const float arm = 3.6f;
    c.drawLine(cx - arm, cy - arm, cx + arm, cy + arm, xP);
    c.drawLine(cx + arm, cy - arm, cx - arm, cy + arm, xP);
}

// 绘制精致玻璃/语义胶囊按钮背景（文字由 Yoga Label 层叠加绘制，确保字形统一锐利）
void drawPillBtnBg(SkCanvas& c, const Box& b, uint32_t tone, bool primary, bool solid, bool hot, bool pressed, bool enabled = true) {
    const float rr = std::min(b.width, b.height) * 0.5f;
    const SkRect rc = SkRect::MakeXYWH(b.left, b.top, b.width, b.height);
    const float op = enabled ? 1.f : 0.40f;

    SkPaint fill;
    fill.setAntiAlias(true);
    if (primary && solid) {
        const float boost = pressed ? 0.84f : (hot ? 1.0f : 0.92f);
        SkColor4f cols[2] = {
            SkColor4f::FromColor(argbF(boost * op, tone)),
            SkColor4f::FromColor(argbF(boost * 0.80f * op, tone)),
        };
        SkPoint pts[2] = {{b.left, b.top}, {b.left, b.top + b.height}};
        fill.setShader(SkShaders::LinearGradient(pts, {{cols, {}, SkTileMode::kClamp}, {}}));
    } else if (primary) {
        const float a = (pressed ? 0.34f : (hot ? 0.28f : 0.21f)) * op;
        fill.setColor(argbF(a, tone));
    } else {
        const float a = (pressed ? 0.22f : (hot ? 0.16f : 0.10f)) * op;
        fill.setColor(argbF(a, 0xFFFFFFFFu));
    }
    c.drawRRect(SkRRect::MakeRectXY(rc, rr, rr), fill);

    SkPaint stroke;
    stroke.setAntiAlias(true);
    stroke.setStyle(SkPaint::kStroke_Style);
    stroke.setStrokeWidth(1.f);
    if (primary) {
        stroke.setColor(argbF((solid ? 0.36f : 0.45f) * op, solid ? 0xFFFFFFFFu : tone));
    } else {
        stroke.setColor(argbF((hot ? 0.24f : 0.14f) * op, 0xFFFFFFFFu));
    }
    c.drawRRect(SkRRect::MakeRectXY(rc.makeInset(0.5f, 0.5f), std::max(0.f, rr - 0.5f), std::max(0.f, rr - 0.5f)), stroke);
}

// 绘制语义圆角图标块底托
void drawIconTile(SkCanvas& c, float x, float y, float side, float rad, uint32_t tone) {
    const SkRect rc = SkRect::MakeXYWH(x, y, side, side);
    SkColor4f cols[2] = {
        SkColor4f::FromColor(argbF(0.28f, tone)),
        SkColor4f::FromColor(argbF(0.14f, tone)),
    };
    SkPoint pts[2] = {{x, y}, {x + side, y + side}};
    SkPaint p;
    p.setAntiAlias(true);
    p.setShader(SkShaders::LinearGradient(pts, {{cols, {}, SkTileMode::kClamp}, {}}));
    c.drawRRect(SkRRect::MakeRectXY(rc, rad, rad), p);

    SkPaint bd;
    bd.setAntiAlias(true);
    bd.setStyle(SkPaint::kStroke_Style);
    bd.setStrokeWidth(1.f);
    bd.setColor(argbF(0.36f, tone));
    c.drawRRect(SkRRect::MakeRectXY(rc.makeInset(0.5f, 0.5f), std::max(0.f, rad - 0.5f), std::max(0.f, rad - 0.5f)), bd);
}

// 绘制矢量电池图标
void drawBatteryIcon(SkCanvas& c, float x, float y, float w, int pct, bool charging) {
    const float h = 13.f;
    const float bodyW = w - 3.5f;
    const uint32_t tone = charging ? kIcnGreen : (pct <= 20 ? kIcnRed : (pct <= 40 ? kIcnOrange : kIcnGreen));

    SkPaint outline;
    outline.setAntiAlias(true);
    outline.setStyle(SkPaint::kStroke_Style);
    outline.setStrokeWidth(1.25f);
    outline.setColor(0x90FFFFFFu);
    c.drawRRect(SkRRect::MakeRectXY(SkRect::MakeXYWH(x, y, bodyW, h), 3.2f, 3.2f), outline);

    SkPaint tip;
    tip.setAntiAlias(true);
    tip.setColor(0x88FFFFFFu);
    c.drawRRect(SkRRect::MakeRectXY(SkRect::MakeXYWH(x + bodyW + 1.2f, y + 3.8f, 2.2f, h - 7.6f), 1.f, 1.f), tip);

    const float frac = std::clamp(static_cast<float>(pct) / 100.f, 0.f, 1.f);
    const float innerW = std::max(2.f, (bodyW - 4.f) * frac);
    SkPaint fill;
    fill.setAntiAlias(true);
    fill.setColor(tone);
    c.drawRRect(SkRRect::MakeRectXY(SkRect::MakeXYWH(x + 2.f, y + 2.f, innerW, h - 4.f), 1.8f, 1.8f), fill);
}

sk_sp<SkImage> makeArtworkImage(const std::shared_ptr<const Artwork>& art) {
    if (!art) return nullptr;
    SkImageInfo info = SkImageInfo::Make(
        static_cast<int>(Artwork::side),
        static_cast<int>(Artwork::side),
        kBGRA_8888_SkColorType,
        kPremul_SkAlphaType);
    auto data = SkData::MakeWithCopy(art->pixels.data(), art->pixels.size());
    return SkImages::RasterFromData(info, std::move(data), static_cast<size_t>(Artwork::side) * 4u);
}

// 绘制灵动岛绝对定位按钮标签容器（把 Yoga 节点贴到精确 Box，保证视觉与命中 100% 同步）
void addExactBoxOverlay(const std::shared_ptr<UiNode>& layer, const Box& b, const std::string& text,
                        float fontSize, int weight, uint32_t color, TextAlign align = TextAlign::Center, bool tabular = false) {
    // 使用自定义容器通过绝对偏移？当前 UiNode 为流式布局，故通过外层包装或精确尺寸配合：
    // 对于固定绝对坐标文字（如精确按钮与右上徽标），采用直接 Yoga Row/Col 或独立渲染辅助。
    (void)layer; (void)b; (void)text; (void)fontSize; (void)weight; (void)color; (void)align; (void)tabular;
}

// 统一渲染一个小型 Yoga 子树到主 Canvas 的指定矩形区域（让精确命中热区与 Yoga 内部排布两全其美！）
void paintSubtreeAt(SkCanvas& canvas, float x, float y, float w, float h, float dpiScale, const std::shared_ptr<UiNode>& node) {
    if (!node || w < 2.f || h < 2.f) return;
    std::vector<uint8_t> subBgra;
    uint32_t pxW = 0, pxH = 0;
    ShellStyle frameless;
    frameless.frameless = true;
    if (!renderWidgetTreeToBgra(w, h, dpiScale, frameless, node, subBgra, pxW, pxH, nullptr)) return;
    SkImageInfo info = SkImageInfo::Make(static_cast<int>(pxW), static_cast<int>(pxH), kBGRA_8888_SkColorType, kPremul_SkAlphaType);
    auto img = SkImages::RasterFromData(info, SkData::MakeWithCopy(subBgra.data(), subBgra.size()), static_cast<size_t>(pxW) * 4u);
    if (!img) return;
    SkPaint p;
    canvas.drawImageRect(img, SkRect::MakeXYWH(x, y, w, h), SkSamplingOptions(SkFilterMode::kLinear), &p);
}

// 统一把文本标签通过 Yoga 渲染到精准矩形内（自动共享 DirectWrite GoogleSansFlex/NotoSansSC 与省略号截断）
void drawTextInBox(SkCanvas& canvas, float x, float y, float w, float h, float dpiScale,
                   const std::string& utf8, float size, int weight, uint32_t color,
                   TextAlign align = TextAlign::Left, int maxLines = 1, bool tabular = false) {
    if (utf8.empty() || w < 4.f || h < 4.f) return;
    auto box = UiNode::col()->setJustify(Justify::Center);
    if (align == TextAlign::Center) box->setAlign(Align::Center);
    else if (align == TextAlign::Right) box->setAlign(Align::End);
    box->add(UiNode::label(utf8, size, weight, color, align, maxLines, tabular)->setWidthPct(100.f));
    paintSubtreeAt(canvas, x, y, w, h, dpiScale, box);
}

// 绘制灵动岛双栏音乐卡的 5 枚高精度矢量播控按钮（严格居中于 MusicLayout::buttons）
void drawMusicTransportButton(SkCanvas& c, Control ctrl, float cx, float cy, float size,
                              bool playing, bool liked, bool muted, bool hot, bool pressed, uint32_t accent) {
    const float r = size * 0.5f;
    if (ctrl == Control::play) {
        // 主播放/暂停圆胶囊：柔和亮白高光底 + 鲜明深色或纯白矢量图标
        SkPaint bg;
        bg.setAntiAlias(true);
        bg.setColor(argbF(pressed ? 0.34f : (hot ? 0.26f : 0.16f), 0xFFFFFFFFu));
        c.drawCircle(cx, cy, r - 1.f, bg);

        SkPaint ring;
        ring.setAntiAlias(true);
        ring.setStyle(SkPaint::kStroke_Style);
        ring.setStrokeWidth(1.f);
        ring.setColor(argbF(hot ? 0.42f : 0.22f, 0xFFFFFFFFu));
        c.drawCircle(cx, cy, r - 1.5f, ring);

        SkPaint fg;
        fg.setAntiAlias(true);
        fg.setColor(0xFAFFFFFFu);
        if (playing) {
            c.drawRRect(SkRRect::MakeRectXY(SkRect::MakeXYWH(cx - 5.5f, cy - 7.5f, 3.8f, 15.f), 1.7f, 1.7f), fg);
            c.drawRRect(SkRRect::MakeRectXY(SkRect::MakeXYWH(cx + 1.7f, cy - 7.5f, 3.8f, 15.f), 1.7f, 1.7f), fg);
        } else {
            SkPathBuilder pb;
            pb.moveTo(cx - 4.2f, cy - 7.8f);
            pb.lineTo(cx + 7.8f, cy);
            pb.lineTo(cx - 4.2f, cy + 7.8f);
            pb.close();
            c.drawPath(pb.detach(), fg);
        }
        return;
    }

    if (hot || pressed) {
        SkPaint bg;
        bg.setAntiAlias(true);
        bg.setColor(argbF(pressed ? 0.22f : 0.13f, ctrl == Control::like && liked ? kIcnPink : 0xFFFFFFFFu));
        c.drawCircle(cx, cy, r - 1.f, bg);
    }

    SkPaint fg;
    fg.setAntiAlias(true);
    fg.setColor(argbF(hot ? 0.98f : 0.84f, 0xFFFFFFFFu));

    if (ctrl == Control::like) {
        SkPathBuilder pb;
        pb.moveTo(cx, cy + 6.4f);
        pb.cubicTo(cx - 8.5f, cy + 1.2f, cx - 8.5f, cy - 5.8f, cx - 4.0f, cy - 6.2f);
        pb.cubicTo(cx - 1.5f, cy - 6.4f, cx, cy - 4.2f, cx, cy - 3.0f);
        pb.cubicTo(cx, cy - 4.2f, cx + 1.5f, cy - 6.4f, cx + 4.0f, cy - 6.2f);
        pb.cubicTo(cx + 8.5f, cy - 5.8f, cx + 8.5f, cy + 1.2f, cx, cy + 6.4f);
        pb.close();
        if (liked) {
            fg.setColor(kIcnPink);
            c.drawPath(pb.detach(), fg);
        } else {
            fg.setStyle(SkPaint::kStroke_Style);
            fg.setStrokeWidth(1.65f);
            fg.setStrokeJoin(SkPaint::kRound_Join);
            c.drawPath(pb.detach(), fg);
        }
    } else if (ctrl == Control::previous) {
        c.drawRRect(SkRRect::MakeRectXY(SkRect::MakeXYWH(cx - 6.8f, cy - 5.8f, 2.2f, 11.6f), 1.f, 1.f), fg);
        SkPathBuilder pb;
        pb.moveTo(cx + 5.8f, cy - 5.8f);
        pb.lineTo(cx - 3.6f, cy);
        pb.lineTo(cx + 5.8f, cy + 5.8f);
        pb.close();
        c.drawPath(pb.detach(), fg);
    } else if (ctrl == Control::next) {
        SkPathBuilder pb;
        pb.moveTo(cx - 5.8f, cy - 5.8f);
        pb.lineTo(cx + 3.6f, cy);
        pb.lineTo(cx - 5.8f, cy + 5.8f);
        pb.close();
        c.drawPath(pb.detach(), fg);
        c.drawRRect(SkRRect::MakeRectXY(SkRect::MakeXYWH(cx + 4.6f, cy - 5.8f, 2.2f, 11.6f), 1.f, 1.f), fg);
    } else if (ctrl == Control::audio) {
        SkPaint st;
        st.setAntiAlias(true);
        st.setStyle(SkPaint::kStroke_Style);
        st.setStrokeWidth(1.65f);
        st.setStrokeCap(SkPaint::kRound_Cap);
        st.setStrokeJoin(SkPaint::kRound_Join);
        st.setColor(muted ? argbF(0.60f, 0xFFFFFFFFu) : (hot ? accent : argbF(0.84f, 0xFFFFFFFFu)));
        SkPathBuilder pb;
        pb.moveTo(cx - 6.8f, cy - 2.6f);
        pb.lineTo(cx - 3.4f, cy - 2.6f);
        pb.lineTo(cx + 0.8f, cy - 6.2f);
        pb.lineTo(cx + 0.8f, cy + 6.2f);
        pb.lineTo(cx - 3.4f, cy + 2.6f);
        pb.lineTo(cx - 6.8f, cy + 2.6f);
        pb.close();
        c.drawPath(pb.detach(), st);
        if (muted) {
            c.drawLine(cx + 3.4f, cy - 2.8f, cx + 7.6f, cy + 2.8f, st);
            c.drawLine(cx + 7.6f, cy - 2.8f, cx + 3.4f, cy + 2.8f, st);
        } else {
            c.drawArc(SkRect::MakeXYWH(cx + 0.2f, cy - 3.6f, 5.4f, 7.2f), -48.f, 96.f, false, st);
            c.drawArc(SkRect::MakeXYWH(cx + 1.0f, cy - 6.0f, 8.2f, 12.0f), -46.f, 92.f, false, st);
        }
    }
}

std::string timerStateText(const Activity& card) {
    if (card.primary == L"restart") return "已完成";
    if (!card.running) return "已暂停";
    return "专注中";
}

std::string quotaSummaryUtf8(const QuotaRow& row) {
    if (!row.detail.empty()) return wideToUtf8(row.detail);
    if (row.hourPct >= 0.f && row.weekPct >= 0.f) {
        return "5h " + formatPct(row.hourPct) + " · 周 " + formatPct(row.weekPct);
    }
    if (row.percent >= 0.f) return "剩余 " + formatPct(row.percent);
    return row.status.empty() ? "正常" : wideToUtf8(row.status);
}

uint32_t quotaColorForPct(float pct) {
    if (pct < 0.f) return 0xFF94A3B8u;
    if (pct <= 15.f) return kIcnRed;
    if (pct <= 35.f) return kIcnOrange;
    return kIcnPurple;
}

} // namespace

// =========================================================================
// 1. 灵动岛双栏音乐展开大卡（560 × 192，Skia + Meta Yoga Flexbox）
// =========================================================================

uint64_t hashMusicDualCard(const Frame& frame, unsigned accentRgb, float dpiScale) noexcept {
    Hasher h;
    h.f32(std::round(frame.width));
    h.f32(std::round(frame.height));
    h.f32(dpiScale);
    h.u64(accentRgb);
    h.i32(static_cast<int32_t>(frame.hover));
    h.i32(static_cast<int32_t>(frame.pressed));
    h.i32(frame.playing ? 1 : 0);
    h.i32(frame.liked ? 1 : 0);
    h.i32(frame.muted ? 1 : 0);
    h.i32(frame.volume);
    h.i32(frame.pagerIndex);
    h.i32(frame.pagerTotal);
    h.i32(static_cast<int32_t>(std::lround(frame.progress * 1000.f)));
    h.i32(static_cast<int32_t>(std::lround(frame.duration)));
    // 动态频谱按 30Hz 量化节拍，兼顾流畅波形与缓存复用
    h.i32(frame.playing ? static_cast<int32_t>(frame.age * 30.f) : 0);
    h.i32(static_cast<int32_t>(std::lround(frame.wordFraction * 100.f)));
    SYSTEMTIME st{};
    GetLocalTime(&st);
    h.i32(st.wHour * 60 + st.wMinute);
    if (frame.live) {
        h.wstr(frame.live->title);
        h.wstr(frame.live->artist);
        h.wstr(frame.live->line);
        h.wstr(frame.live->translation);
        h.wstr(frame.live->prevLine);
        h.wstr(frame.live->prevTranslation);
        h.wstr(frame.live->nextLine);
        h.wstr(frame.live->nextTranslation);
        h.u64(static_cast<uint64_t>(frame.live->coverVersion));
        h.u64(frame.live->wordStart);
        h.u64(frame.live->wordEnd);
        h.i32(static_cast<int32_t>(frame.live->position));
    } else if (frame.activity) {
        h.wstr(frame.activity->title);
        h.wstr(frame.activity->detail);
    }
    return h.h;
}

bool renderMusicDualCard(const Frame& frame, unsigned accentRgb, float dpiScale, RenderedLayer& out) {
    const float w = frame.width;
    const float h = frame.height;
    if (w < 460.f || h < 140.f) return false;

    const float sc = std::clamp(dpiScale, 0.5f, 4.f);
    out.widthPx = std::max<uint32_t>(1u, static_cast<uint32_t>(std::lround(w * sc)));
    out.heightPx = std::max<uint32_t>(1u, static_cast<uint32_t>(std::lround(h * sc)));
    const size_t rowBytes = static_cast<size_t>(out.widthPx) * 4u;
    out.bgra.assign(rowBytes * out.heightPx, 0u);

    auto surface = SkSurfaces::WrapPixels(
        SkImageInfo::Make(static_cast<int>(out.widthPx), static_cast<int>(out.heightPx), kBGRA_8888_SkColorType, kPremul_SkAlphaType),
        out.bgra.data(), rowBytes);
    if (!surface) return false;

    SkCanvas& c = *surface->getCanvas();
    c.clear(SK_ColorTRANSPARENT);
    c.scale(sc, sc);

    const MusicLayout layout(w, sc);
    const float splitX = layout.splitX;
    const uint32_t themeCol = rgbToArgb(accentRgb ? accentRgb : 0xE5B869u, 1.f);

    // 1) 顶部 36dp 精密状态头：左时间/日期 + 居中胶囊页码点 + 右动态频谱/来源/齿轮
    SYSTEMTIME st{};
    GetLocalTime(&st);
    static constexpr const char* kWeekdays[7] = {"周日", "周一", "周二", "周三", "周四", "周五", "周六"};
    char timeBuf[16]{}, dateBuf[48]{};
    std::snprintf(timeBuf, sizeof(timeBuf), "%02u:%02u", st.wHour, st.wMinute);
    std::snprintf(dateBuf, sizeof(dateBuf), "%u月%u日 %s", st.wMonth, st.wDay, kWeekdays[st.wDayOfWeek % 7]);

    auto topLeft = UiNode::row()->setAlign(Align::Center)->setGap(8.f);
    topLeft->add(UiNode::label(timeBuf, 14.f, 600, 0xF2FFFFFFu, TextAlign::Left, 1, true));
    topLeft->add(UiNode::label(dateBuf, 11.5f, 500, 0x8CFFFFFFu, TextAlign::Left, 1, false));
    paintSubtreeAt(c, 22.f, 10.f, 178.f, 24.f, sc, topLeft);

    // 居中页码胶囊点
    {
        const int dotTotal = std::clamp(frame.pagerTotal > 1 ? frame.pagerTotal : 5, 3, 7);
        const int dotCur = std::clamp(frame.pagerTotal > 1 ? frame.pagerIndex : 0, 0, dotTotal - 1);
        constexpr float activeW = 14.f, idleW = 4.f, dotH = 4.f, dotGap = 7.f;
        const float totalW = activeW + static_cast<float>(dotTotal - 1) * (idleW + dotGap);
        float dx = (w - totalW) * 0.5f;
        SkPaint dp;
        dp.setAntiAlias(true);
        for (int i = 0; i < dotTotal; ++i) {
            const bool cur = (i == dotCur);
            const float dw = cur ? activeW : idleW;
            dp.setColor(argbF(cur ? 0.92f : 0.28f, 0xFFFFFFFFu));
            c.drawRRect(SkRRect::MakeRectXY(SkRect::MakeXYWH(dx, 20.f, dw, dotH), 2.f, 2.f), dp);
            dx += dw + dotGap;
        }
    }

    // 右上 5 柱流光频谱 + 来源徽标 + 精密矢量设置齿轮
    {
        static constexpr float kH[5] = {6.f, 13.f, 17.f, 11.f, 5.5f};
        static constexpr float kF[5] = {175.f, 142.f, 128.f, 156.f, 188.f};
        static constexpr float kP[5] = {0.f, 1.15f, 2.35f, 3.6f, 4.8f};
        const float eqLeft = w - 108.f;
        SkPaint ep;
        ep.setAntiAlias(true);
        ep.setColor(themeCol);
        for (int i = 0; i < 5; ++i) {
            const float wave = 0.65f + 0.35f * std::sin(frame.age * 1000.f / kF[i] + kP[i]);
            const float bh = std::max(3.f, kH[i] * (frame.playing ? (0.30f + 0.70f * wave) : 0.32f));
            c.drawRRect(SkRRect::MakeRectXY(SkRect::MakeXYWH(eqLeft + i * 4.3f, 22.f - bh * 0.5f, 2.3f, bh), 1.15f, 1.15f), ep);
        }

        // 播放来源微标（18×18）
        const float srcX = w - 72.f, srcY = 13.f;
        drawIconTile(c, srcX, srcY, 18.f, 5.5f, themeCol);
        SkPaint np;
        np.setAntiAlias(true);
        np.setColor(0xEEFFFFFFu);
        c.drawCircle(srcX + 7.2f, srcY + 12.f, 2.2f, np);
        np.setStyle(SkPaint::kStroke_Style);
        np.setStrokeWidth(1.5f);
        np.setStrokeCap(SkPaint::kRound_Cap);
        c.drawLine(srcX + 9.0f, srcY + 11.5f, srcX + 9.0f, srcY + 5.2f, np);
        c.drawLine(srcX + 9.0f, srcY + 5.2f, srcX + 13.2f, srcY + 6.6f, np);

        // 右上设置齿轮（严格居中于 MusicLayout::settingsBox(w)）
        const Box gb = MusicLayout::settingsBox(w);
        const float gcx = gb.left + gb.width * 0.5f;
        const float gcy = gb.top + gb.height * 0.5f;
        const bool hot = frame.hover == Control::settings || frame.pressed == Control::settings;
        if (hot) {
            SkPaint hb;
            hb.setAntiAlias(true);
            hb.setColor(argbF(frame.pressed == Control::settings ? 0.24f : 0.14f, 0xFFFFFFFFu));
            c.drawCircle(gcx, gcy, 11.f, hb);
        }
        SkPaint gp;
        gp.setAntiAlias(true);
        gp.setColor(argbF(hot ? 0.96f : 0.62f, 0xFFFFFFFFu));
        gp.setStyle(SkPaint::kStroke_Style);
        gp.setStrokeWidth(1.4f);
        gp.setStrokeCap(SkPaint::kRound_Cap);
        c.drawCircle(gcx, gcy, 4.4f, gp);
        for (int t = 0; t < 8; ++t) {
            const float ang = static_cast<float>(t) * 0.78539816f;
            const float ca = std::cos(ang), sa = std::sin(ang);
            c.drawLine(gcx + ca * 4.8f, gcy + sa * 4.8f, gcx + ca * 6.9f, gcy + sa * 6.9f, gp);
        }
        gp.setStyle(SkPaint::kFill_Style);
        c.drawCircle(gcx, gcy, 1.5f, gp);
    }

    // 2) 中轴 1px 玻璃柔和渐隐分割竖线（上下端平滑羽化为透明）
    {
        SkColor4f dCols[3] = {
            SkColor4f::FromColor(0x00FFFFFFu),
            SkColor4f::FromColor(0x2EFFFFFFu),
            SkColor4f::FromColor(0x00FFFFFFu),
        };
        float pos[3] = {0.f, 0.5f, 1.f};
        SkPoint pts[2] = {{splitX, 44.f}, {splitX, h - 16.f}};
        SkPaint dp;
        dp.setShader(SkShaders::LinearGradient(pts, {{dCols, pos, SkTileMode::kClamp}, {}}));
        c.drawRect(SkRect::MakeXYWH(splitX, 44.f, 1.f, h - 60.f), dp);
    }

    // 3) 左栏：苹果级连续曲率圆角专辑封面 + 歌名歌手 + 流光彗星进度轨 + 双时间 + 5 枚播控
    {
        const float coverX = 22.f, coverY = 46.f, coverSide = 54.f;
        const SkRRect crr = SkRRect::MakeRectXY(SkRect::MakeXYWH(coverX, coverY, coverSide, coverSide), 12.f, 12.f);
        c.save();
        c.clipRRect(crr, true);
        if (auto artImg = makeArtworkImage(frame.live ? frame.live->artwork : nullptr)) {
            SkPaint ip;
            c.drawImageRect(artImg, SkRect::MakeXYWH(coverX, coverY, coverSide, coverSide),
                            SkSamplingOptions(SkFilterMode::kLinear, SkMipmapMode::kLinear), &ip);
        } else {
            // 深空绯红极光默认封面
            SkColor4f aCols[3] = {
                SkColor4f::FromColor(0xFF28345Eu),
                SkColor4f::FromColor(0xFF1A1E34u),
                SkColor4f::FromColor(0xFF3A1F3Du),
            };
            SkPoint pts[2] = {{coverX, coverY}, {coverX + coverSide, coverY + coverSide}};
            SkPaint gp;
            gp.setShader(SkShaders::LinearGradient(pts, {{aCols, {}, SkTileMode::kClamp}, {}}));
            c.drawRect(SkRect::MakeXYWH(coverX, coverY, coverSide, coverSide), gp);
            SkPaint np;
            np.setAntiAlias(true);
            np.setColor(0xD8FFFFFFu);
            c.drawCircle(coverX + 23.f, coverY + 33.f, 4.8f, np);
            np.setStyle(SkPaint::kStroke_Style);
            np.setStrokeWidth(2.2f);
            np.setStrokeCap(SkPaint::kRound_Cap);
            c.drawLine(coverX + 27.f, coverY + 32.f, coverX + 27.f, coverY + 17.f, np);
            c.drawLine(coverX + 27.f, coverY + 17.f, coverX + 35.f, coverY + 20.f, np);
        }
        c.restore();
        SkPaint cbd;
        cbd.setAntiAlias(true);
        cbd.setStyle(SkPaint::kStroke_Style);
        cbd.setStrokeWidth(1.f);
        cbd.setColor(0x36FFFFFFu);
        c.drawRRect(crr, cbd);

        // 歌名 + 歌手（Yoga 垂直居中列）
        const float metaX = coverX + coverSide + 13.f;
        const float metaW = std::max(60.f, splitX - 16.f - metaX);
        const std::string title = wideToUtf8(frame.live && !frame.live->title.empty() ? frame.live->title
            : (frame.activity && !frame.activity->title.empty() ? frame.activity->title : L"点屿音乐"));
        const std::string artist = wideToUtf8(frame.live && !frame.live->artist.empty() ? frame.live->artist
            : (frame.activity && !frame.activity->detail.empty() ? frame.activity->detail : L"等待播放器同步"));
        auto metaCol = UiNode::col()->setJustify(Justify::Center)->setGap(3.f);
        metaCol->add(UiNode::label(title, 15.f, 700, kTextPri, TextAlign::Left, 1));
        metaCol->add(UiNode::label(artist, 12.f, 500, 0xA8FFFFFFu, TextAlign::Left, 1));
        paintSubtreeAt(c, metaX, 46.f, metaW, 54.f, sc, metaCol);

        // 进度轨 + 彗星流光高光头（严格对齐 MusicLayout::railLeft / railY / railWidth）
        const float start = layout.railLeft;
        const float railY = layout.railY;
        const float len = layout.railWidth;
        const float prog = std::clamp(frame.progress, 0.f, 1.f);
        const float comet = len * prog;
        const bool seeking = frame.pressed == Control::seek;
        const bool hotSeek = frame.hover == Control::seek || seeking;
        const float th = hotSeek ? 6.0f : 4.4f;
        const float tr = th * 0.5f;

        SkPaint trackP;
        trackP.setAntiAlias(true);
        trackP.setColor(argbF(hotSeek ? 0.24f : 0.16f, 0xFFFFFFFFu));
        c.drawRRect(SkRRect::MakeRectXY(SkRect::MakeXYWH(start, railY - tr, len, th), tr, tr), trackP);

        if (comet > 1.f) {
            SkPaint fillP;
            fillP.setAntiAlias(true);
            fillP.setColor(argbF(0.92f, themeCol));
            c.drawRRect(SkRRect::MakeRectXY(SkRect::MakeXYWH(start, railY - tr, comet, th), tr, tr), fillP);

            // 末端纯白彗星渐亮段 + 柔光高光芯
            const float hiW = std::min(comet, len * (seeking ? 0.14f : 0.24f));
            if (hiW > 2.f) {
                SkColor4f hCols[2] = {
                    SkColor4f::FromColor(0x00FFFFFFu),
                    SkColor4f::FromColor(argbF(frame.playing || seeking ? 0.96f : 0.45f, 0xFFFFFFFFu)),
                };
                SkPoint hPts[2] = {{start + comet - hiW, railY}, {start + comet, railY}};
                SkPaint hp;
                hp.setAntiAlias(true);
                hp.setShader(SkShaders::LinearGradient(hPts, {{hCols, {}, SkTileMode::kClamp}, {}}));
                c.drawRRect(SkRRect::MakeRectXY(SkRect::MakeXYWH(start, railY - tr, comet, th), tr, tr), hp);
            }
            if (frame.playing || seeking) {
                SkPaint glow;
                glow.setAntiAlias(true);
                SkColor4f gCols[2] = {SkColor4f::FromColor(argbF(0.55f, themeCol)), SkColor4f::FromColor(0x00FFFFFFu)};
                glow.setShader(SkShaders::RadialGradient({start + comet, railY}, hotSeek ? 13.f : 9.5f, {{gCols, {}, SkTileMode::kClamp}, {}}));
                c.drawCircle(start + comet, railY, hotSeek ? 13.f : 9.5f, glow);
            }
            SkPaint dot;
            dot.setAntiAlias(true);
            dot.setColor(0xF5FFFFFFu);
            c.drawCircle(start + comet, railY, hotSeek ? 4.2f : 2.8f, dot);
        }

        // 左右等宽时间戳（已播 / -剩余）
        const int durSec = static_cast<int>(std::max(0.f, frame.duration));
        const int curSec = frame.duration > 0.f
            ? std::clamp(static_cast<int>(frame.live && frame.pressed != Control::seek ? frame.live->position : frame.progress * frame.duration), 0, durSec)
            : 0;
        const int remSec = std::max(0, durSec - curSec);
        auto timeRow = UiNode::row()->setJustify(Justify::SpaceBetween)->setAlign(Align::Center);
        timeRow->add(UiNode::label(formatClockSec(curSec, false), 11.f, 500, 0x90FFFFFFu, TextAlign::Left, 1, true));
        if (durSec > 0) {
            timeRow->add(UiNode::label(formatClockSec(remSec, true), 11.f, 500, 0x90FFFFFFu, TextAlign::Right, 1, true));
        }
        paintSubtreeAt(c, start, railY + 6.f, len, 17.f, sc, timeRow);

        // 左栏底部 5 枚播控键（严格对齐 MusicLayout::buttons）
        for (const auto& btn : layout.buttons) {
            drawMusicTransportButton(
                c, btn.control, btn.center, layout.row, btn.size,
                frame.playing, frame.liked, frame.muted,
                frame.hover == btn.control, frame.pressed == btn.control, themeCol);
        }
        if (frame.hover == Control::audio && frame.volume >= 0) {
            const float vx = std::clamp(layout.buttons[4].center - 21.f, layout.railLeft, splitX - 60.f);
            SkPaint vp;
            vp.setAntiAlias(true);
            vp.setColor(0x38FFFFFFu);
            c.drawRRect(SkRRect::MakeRectXY(SkRect::MakeXYWH(vx, h - 13.f, 42.f, 3.f), 1.5f, 1.5f), vp);
            if (frame.volume > 0) {
                vp.setColor(0xF5FFFFFFu);
                c.drawRRect(SkRRect::MakeRectXY(SkRect::MakeXYWH(vx, h - 13.f, 42.f * frame.volume / 100.f, 3.f), 1.5f, 1.5f), vp);
            }
        }
    }

    // 4) 右栏：电影级三层双语歌词舞台（上一句柔灰 + 当前句高亮/卡拉OK逐字进度 + 中文译文 + 下一句预告）
    {
        const float lx = splitX + 20.f;
        const float lw = std::max(80.f, w - 24.f - lx);
        const std::wstring curW = frame.live ? frame.live->line : std::wstring{};
        const std::wstring curTrW = (frame.live && frame.activity && frame.activity->translation) ? frame.live->translation : std::wstring{};
        const std::wstring prevW = frame.live ? frame.live->prevLine : std::wstring{};
        const std::wstring prevTrW = (frame.live && frame.activity && frame.activity->translation) ? frame.live->prevTranslation : std::wstring{};
        const std::wstring nextW = frame.live ? frame.live->nextLine : std::wstring{};
        const std::wstring nextTrW = (frame.live && frame.activity && frame.activity->translation) ? frame.live->nextTranslation : std::wstring{};

        const bool hasAny = !curW.empty() || !prevW.empty() || !nextW.empty();
        if (!hasAny) {
            auto emptyCol = UiNode::col()->setJustify(Justify::Center)->setGap(5.f);
            emptyCol->add(UiNode::label("♪  等待同步歌词", 14.5f, 600, 0xB8FFFFFFu));
            emptyCol->add(UiNode::label("支持本地 LRC 与在线逐字双语歌词", 11.5f, 500, 0x6BFFFFFFu));
            paintSubtreeAt(c, lx, 44.f, lw, h - 62.f, sc, emptyCol);
        } else {
            auto stage = UiNode::col()->setJustify(Justify::Center)->setGap(9.f);

            // 上一句层
            if (!prevW.empty()) {
                auto prevBlk = UiNode::col()->setGap(2.f);
                prevBlk->add(UiNode::label(wideToUtf8(prevW), 12.f, 500, 0x6EFFFFFFu, TextAlign::Left, 1));
                if (!prevTrW.empty() && prevTrW != prevW) {
                    prevBlk->add(UiNode::label(wideToUtf8(prevTrW), 10.5f, 400, 0x48FFFFFFu, TextAlign::Left, 1));
                }
                stage->add(prevBlk);
            }

            // 当前主句层（支持卡拉 OK 逐字平滑点亮裁剪）
            const std::wstring& activeW = !curW.empty() ? curW : nextW;
            const std::string activeUtf8 = wideToUtf8(activeW);
            auto curBlk = UiNode::col()->setGap(3.f);
            const bool showKaraoke = frame.live && frame.activity && frame.activity->wordHighlight &&
                frame.live->wordDuration > 0.0 && frame.live->wordEnd > frame.live->wordStart && !activeW.empty();
            if (showKaraoke) {
                const float ratio = std::clamp(
                    (static_cast<float>(frame.live->wordStart) + frame.wordFraction * static_cast<float>(frame.live->wordEnd - frame.live->wordStart)) /
                    static_cast<float>(std::max<size_t>(1u, activeW.size())),
                    0.f, 1.f);
                const uint32_t sungCol = rgbToArgb(frame.activity->lyricColor ? frame.activity->lyricColor : 0xFFFFFFu, 1.f);
                curBlk->add(UiNode::custom(lw, 24.f, [activeUtf8, ratio, sungCol, sc](SkCanvas& kc, float kx, float ky, float kw, float kh) {
                    // 未唱基底（54% 白）
                    drawTextInBox(kc, kx, ky, kw, kh, sc, activeUtf8, 15.5f, 700, 0x8AFFFFFFu, TextAlign::Left, 1);
                    // 已唱高亮裁剪
                    if (ratio > 0.01f) {
                        kc.save();
                        kc.clipRect(SkRect::MakeXYWH(kx, ky, kw * ratio, kh), true);
                        drawTextInBox(kc, kx, ky, kw, kh, sc, activeUtf8, 15.5f, 700, sungCol, TextAlign::Left, 1);
                        kc.restore();
                    }
                })->setWidthPct(100.f));
            } else {
                curBlk->add(UiNode::label(activeUtf8, 15.5f, 700, 0xFCFFFFFFu, TextAlign::Left, 1));
            }
            if (!curTrW.empty() && curTrW != activeW) {
                curBlk->add(UiNode::label(wideToUtf8(curTrW), 12.f, 500, 0xBDFFFFFFu, TextAlign::Left, 1));
            }
            stage->add(curBlk);

            // 下一句预告层
            if (!nextW.empty() && nextW != activeW) {
                auto nextBlk = UiNode::col()->setGap(2.f);
                nextBlk->add(UiNode::label(wideToUtf8(nextW), 12.f, 500, 0x66FFFFFFu, TextAlign::Left, 1));
                if (!nextTrW.empty() && nextTrW != nextW) {
                    nextBlk->add(UiNode::label(wideToUtf8(nextTrW), 10.5f, 400, 0x3DFFFFFFu, TextAlign::Left, 1));
                }
                stage->add(nextBlk);
            }

            paintSubtreeAt(c, lx, 42.f, lw, h - 56.f, sc, stage);
        }
    }

    return true;
}

// =========================================================================
// 2. 灵动岛 6 类核心展开活动卡片（404 × 168，Skia + Meta Yoga Flexbox）
// =========================================================================

bool supportsExpandedActivity(const Activity& card) noexcept {
    if (card.card == Card::extension && card.id == L"shelf:main") return false;
    switch (card.card) {
    case Card::timer:
    case Card::todo:
    case Card::clock:
    case Card::quota:
    case Card::calendar:
    case Card::extension:
        return true;
    default:
        return false;
    }
}

uint64_t hashExpandedActivity(const Frame& frame, unsigned tintRgb, float dpiScale) noexcept {
    Hasher h;
    if (!frame.activity) return 0;
    const auto& card = *frame.activity;
    h.i32(static_cast<int32_t>(card.card));
    h.u64(tintRgb);
    h.f32(dpiScale);
    h.i32(static_cast<int32_t>(frame.hover));
    h.i32(static_cast<int32_t>(frame.pressed));
    h.i32(frame.todoScroll);
    h.i32(frame.todoHoverRow);
    h.wstr(card.id);
    h.wstr(card.title);
    h.wstr(card.detail);
    h.wstr(card.value);
    h.wstr(card.primary);
    h.wstr(card.auxiliary);
    h.i32(card.running ? 1 : 0);
    h.i32(static_cast<int32_t>(std::lround(card.progress * 1000.f)));
    h.i32(static_cast<int32_t>(std::lround(card.displayProgress * 1000.f)));
    h.i32(card.displayIndeterminate ? static_cast<int32_t>(frame.age * 24.f) : 0);
    h.wstr(card.displayLink);
    h.wstr(card.extensionFeedback);
    h.wstr(card.calendarRange);
    h.i32(card.calendarOngoing ? 1 : 0);
    h.wstr(card.residentClock);
    h.wstr(card.residentDate);
    h.i32(card.residentCpu);
    h.i32(card.residentMem);
    h.i32(card.residentGpu);
    h.i32(card.residentHostBattery);
    h.i32(card.residentHostCharging ? 1 : 0);
    h.i32(card.residentDeviceBattery);
    h.i32(card.residentBatteryCharging ? 1 : 0);
    h.wstr(card.residentDeviceName);
    h.i32(static_cast<int32_t>(card.residentNetRxKbps));
    h.i32(static_cast<int32_t>(card.residentNetTxKbps));
    h.u64(card.todoDoneCount);
    h.u64(card.todoTotalCount);
    for (const auto& t : card.todoRows) { h.wstr(t.id); h.wstr(t.title); h.wstr(t.clock); }
    for (const auto& q : card.quotaRows) { h.wstr(q.name); h.wstr(q.detail); h.f32(q.percent); h.f32(q.hourPct); h.f32(q.weekPct); }
    for (const auto& b : card.blocks) { h.wstr(b.kind); h.wstr(b.label); h.wstr(b.text); h.f32(b.value); }
    for (const auto& bt : card.buttons) { h.wstr(bt.label); h.i32(bt.enabled ? 1 : 0); }
    return h.h;
}

bool renderExpandedActivity(const Frame& frame, unsigned tintRgb, float dpiScale, RenderedLayer& out) {
    if (!frame.activity || !supportsExpandedActivity(*frame.activity)) return false;
    const auto& card = *frame.activity;
    constexpr float w = ActivityLayout::width;
    constexpr float h = ActivityLayout::height;
    const float sc = std::clamp(dpiScale, 0.5f, 4.f);

    out.widthPx = std::max<uint32_t>(1u, static_cast<uint32_t>(std::lround(w * sc)));
    out.heightPx = std::max<uint32_t>(1u, static_cast<uint32_t>(std::lround(h * sc)));
    const size_t rowBytes = static_cast<size_t>(out.widthPx) * 4u;
    out.bgra.assign(rowBytes * out.heightPx, 0u);

    auto surface = SkSurfaces::WrapPixels(
        SkImageInfo::Make(static_cast<int>(out.widthPx), static_cast<int>(out.heightPx), kBGRA_8888_SkColorType, kPremul_SkAlphaType),
        out.bgra.data(), rowBytes);
    if (!surface) return false;

    SkCanvas& c = *surface->getCanvas();
    c.clear(SK_ColorTRANSPARENT);
    c.scale(sc, sc);

    const uint32_t tone = rgbToArgb(tintRgb ? tintRgb : 0x0A84FFu, 1.f);
    drawCloseBtn(c, ActivityLayout::closeBox(w), frame.hover == Control::close, frame.pressed == Control::close);

    // 1) 专注计时展开卡 (Card::timer)
    if (card.card == Card::timer) {
        const bool paused = !card.running && card.primary != L"restart";
        const uint32_t numCol = paused ? kTextSec : tone;
        const float pct = std::clamp(card.progress * 100.f, 0.f, 100.f);

        // 顶部图标块 + 标题 + 胶囊状态徽标
        drawIconTile(c, 18.f, 10.f, 26.f, 8.5f, tone);
        drawProgressArc(c, 31.f, 23.f, 6.8f, 1.8f, 100.f, tone, 0.25f);
        SkPaint hand;
        hand.setAntiAlias(true);
        hand.setStyle(SkPaint::kStroke_Style);
        hand.setStrokeWidth(1.6f);
        hand.setStrokeCap(SkPaint::kRound_Cap);
        hand.setColor(tone);
        c.drawLine(31.f, 23.f, 31.f, 19.f, hand);
        c.drawLine(31.f, 23.f, 34.f, 24.8f, hand);

        drawTextInBox(c, 52.f, 10.f, 196.f, 26.f, sc, wideToUtf8(card.title), 15.5f, 700, kTextPri);
        auto badge = UiNode::box()->setBg(argbF(0.20f, paused ? kTextSec : tone), 11.f)
            ->setBorder(argbF(0.36f, paused ? kTextSec : tone), 0.9f)
            ->setJustify(Justify::Center)->setAlign(Align::Center);
        badge->add(UiNode::label(timerStateText(card), 11.f, 600, paused ? kTextSec : tone, TextAlign::Center));
        paintSubtreeAt(c, w - 118.f, 12.f, 68.f, 22.f, sc, badge);

        // 中部超大等宽数字 + 副标 + 右侧 62px 渐变圆环
        const bool longTime = card.value.size() > 5;
        drawTextInBox(c, 18.f, 38.f, 250.f, 52.f, sc, wideToUtf8(card.value), longTime ? 36.f : 44.f, 700, numCol, TextAlign::Left, 1, true);
        if (card.primary != L"restart" && !card.detail.empty()) {
            drawTextInBox(c, 20.f, 89.f, 254.f, 20.f, sc, wideToUtf8(card.detail), 12.5f, 500, kTextMut);
        }

        drawProgressArc(c, w - 57.f, 74.f, 31.f, 5.5f, pct, tone, 0.18f);
        const std::string ringLbl = card.timerIndefinite
            ? wideToUtf8(card.value.substr(card.value.size() > 2 ? card.value.size() - 2 : 0))
            : formatPct(pct);
        drawTextInBox(c, w - 85.f, 61.f, 56.f, 26.f, sc, ringLbl, 14.f, 700, numCol, TextAlign::Center, 1, true);

        // 底部三枚精准胶囊按钮
        if (!card.primary.empty()) {
            const auto btns = ActivityLayout::timerButtons(w, h);
            const std::string pLbl = card.primary == L"pause" ? "暂停" : (card.primary == L"next" ? "下一阶段" : (card.primary == L"restart" ? "重新开始" : "继续"));
            const std::string aLbl = card.auxiliary == L"lap" ? "计次" : (card.auxiliary == L"extend5" ? "+5分" : "重置");
            const bool solidP = (card.primary != L"pause");
            drawPillBtnBg(c, btns[0].second, tone, true, solidP, frame.hover == Control::primary, frame.pressed == Control::primary);
            drawTextInBox(c, btns[0].second.left, btns[0].second.top, btns[0].second.width, btns[0].second.height, sc,
                          pLbl, 13.5f, 600, solidP ? 0xFFFFFFFFu : tone, TextAlign::Center);

            drawPillBtnBg(c, btns[1].second, tone, false, false, frame.hover == Control::auxiliary, frame.pressed == Control::auxiliary);
            drawTextInBox(c, btns[1].second.left, btns[1].second.top, btns[1].second.width, btns[1].second.height, sc,
                          aLbl, 12.5f, 600, kTextPri, TextAlign::Center);

            drawPillBtnBg(c, btns[2].second, tone, false, false, frame.hover == Control::settings, frame.pressed == Control::settings);
            drawTextInBox(c, btns[2].second.left, btns[2].second.top, btns[2].second.width, btns[2].second.height, sc,
                          "设置", 12.5f, 600, kTextPri, TextAlign::Center);
        }
        return true;
    }

    // 2) 今日待办展开卡 (Card::todo)
    if (card.card == Card::todo) {
        const float todoPct = card.todoTotalCount > 0 ? (static_cast<float>(card.todoDoneCount) * 100.f / static_cast<float>(card.todoTotalCount)) : 100.f;
        drawProgressArc(c, 26.f, 23.f, 9.f, 2.6f, todoPct, kIcnBlue, 0.22f);
        drawTextInBox(c, 44.f, 10.f, 128.f, 26.f, sc, "今日待办  " + std::to_string(card.todoRows.size()), 15.5f, 700, kTextPri, TextAlign::Left, 1, true);

        auto doneBadge = UiNode::box()->setBg(argbF(0.18f, kIcnBlue), 11.f)->setJustify(Justify::Center)->setAlign(Align::Center);
        doneBadge->add(UiNode::label("已完成 " + std::to_string(card.todoDoneCount) + " 项", 10.5f, 600, kIcnSky, TextAlign::Center, 1, true));
        paintSubtreeAt(c, 178.f, 12.f, 114.f, 22.f, sc, doneBadge);

        const Box newBox = ActivityLayout::todoNewBox(w);
        drawPillBtnBg(c, newBox, kIcnBlue, true, true, frame.hover == Control::todoNew, frame.pressed == Control::todoNew);
        drawTextInBox(c, newBox.left, newBox.top, newBox.width, newBox.height, sc, "+ 新建", 11.f, 700, 0xFFFFFFFFu, TextAlign::Center);

        const int total = static_cast<int>(card.todoRows.size());
        const int maxScroll = std::max(0, total - 3);
        const int start = std::clamp(frame.todoScroll, 0, maxScroll);
        const int visible = std::min(3, total - start);
        for (int row = 0; row < visible; ++row) {
            const auto& item = card.todoRows[static_cast<size_t>(start + row)];
            const float ry = 41.f + static_cast<float>(row) * 32.f;
            const bool hot = frame.todoHoverRow == row;
            SkPaint rp;
            rp.setAntiAlias(true);
            rp.setColor(argbF(hot ? 0.22f : (row == 0 ? 0.085f : 0.045f), hot ? kIcnBlue : 0xFFFFFFFFu));
            c.drawRRect(SkRRect::MakeRectXY(SkRect::MakeXYWH(14.f, ry + 1.f, w - 28.f, 29.f), 12.f, 12.f), rp);

            const float ccx = 29.f, ccy = ry + 15.5f;
            if (hot) {
                SkPaint fillC;
                fillC.setAntiAlias(true);
                fillC.setColor(kIcnBlue);
                c.drawCircle(ccx, ccy, 8.f, fillC);
                SkPaint ck;
                ck.setAntiAlias(true);
                ck.setStyle(SkPaint::kStroke_Style);
                ck.setStrokeWidth(1.8f);
                ck.setStrokeCap(SkPaint::kRound_Cap);
                ck.setStrokeJoin(SkPaint::kRound_Join);
                ck.setColor(0xFFFFFFFFu);
                SkPathBuilder pb;
                pb.moveTo(ccx - 3.4f, ccy);
                pb.lineTo(ccx - 0.8f, ccy + 2.7f);
                pb.lineTo(ccx + 3.6f, ccy - 2.6f);
                c.drawPath(pb.detach(), ck);
            } else {
                SkPaint ring;
                ring.setAntiAlias(true);
                ring.setStyle(SkPaint::kStroke_Style);
                ring.setStrokeWidth(1.6f);
                ring.setColor(argbF(row == 0 ? 0.86f : 0.42f, row == 0 ? kIcnBlue : 0xFFFFFFFFu));
                c.drawCircle(ccx, ccy, 7.4f, ring);
            }
            drawTextInBox(c, 46.f, ry, std::max(60.f, w - 148.f), 31.f, sc, wideToUtf8(item.title), 13.5f, 600, kTextPri);
            drawTextInBox(c, w - 98.f, ry, 76.f, 31.f, sc, wideToUtf8(item.clock), 12.f, 500, row == 0 ? kIcnSky : kTextMut, TextAlign::Right, 1, true);
        }

        if (maxScroll > 0) {
            const float trackH = 88.f;
            const float thumbH = std::max(16.f, trackH * 3.f / static_cast<float>(total));
            const float thumbY = 44.f + (trackH - thumbH) * (static_cast<float>(start) / static_cast<float>(maxScroll));
            SkPaint sp;
            sp.setAntiAlias(true);
            sp.setColor(0x48FFFFFFu);
            c.drawRRect(SkRRect::MakeRectXY(SkRect::MakeXYWH(w - 8.f, thumbY, 2.5f, thumbH), 1.25f, 1.25f), sp);
            drawTextInBox(c, 18.f, h - 28.f, 160.f, 20.f, sc,
                          std::to_string(start + 1) + "–" + std::to_string(start + visible) + " / " + std::to_string(total),
                          11.f, 500, kTextMut, TextAlign::Left, 1, true);
        }
        const Box foot = ActivityLayout::todoFooterBox(w, h);
        const bool footHot = frame.hover == Control::todoManage || frame.pressed == Control::todoManage;
        if (footHot) {
            SkPaint fp;
            fp.setAntiAlias(true);
            fp.setColor(0x24FFFFFFu);
            c.drawRRect(SkRRect::MakeRectXY(SkRect::MakeXYWH(foot.left, foot.top, foot.width, foot.height), 10.f, 10.f), fp);
        }
        drawTextInBox(c, foot.left, foot.top, foot.width, foot.height, sc, "管理清单 ›", 11.5f, 600, footHot ? kTextPri : kTextSec, TextAlign::Right);
        return true;
    }

    // 3) 常驻系统仪表盘展开卡 (Card::clock)
    if (card.card == Card::clock) {
        drawTextInBox(c, 18.f, 6.f, 108.f, 36.f, sc, wideToUtf8(card.residentClock), 29.f, 700, kTextPri, TextAlign::Left, 1, true);
        drawTextInBox(c, 126.f, 13.f, w - 176.f, 22.f, sc, wideToUtf8(card.residentDate), 13.f, 500, kTextSec);

        const int count = card.residentGpu >= 0 ? 3 : 2;
        const float gap = 8.f;
        const float tileW = (w - 36.f - gap * static_cast<float>(count - 1)) / static_cast<float>(count);
        const int metrics[3] = {card.residentCpu, card.residentMem, card.residentGpu};
        const uint32_t colors[3] = {kIcnSky, kIcnPurple, kIcnOrange};
        const char* names[3] = {"CPU", "内存", "GPU"};
        for (int i = 0; i < count; ++i) {
            const float tx = 18.f + static_cast<float>(i) * (tileW + gap);
            const SkRect trc = SkRect::MakeXYWH(tx, 45.f, tileW, 42.f);
            SkPaint bg;
            bg.setAntiAlias(true);
            bg.setColor(0x12FFFFFFu);
            c.drawRRect(SkRRect::MakeRectXY(trc, 13.f, 13.f), bg);
            SkPaint bd;
            bd.setAntiAlias(true);
            bd.setStyle(SkPaint::kStroke_Style);
            bd.setStrokeWidth(0.9f);
            bd.setColor(0x18FFFFFFu);
            c.drawRRect(SkRRect::MakeRectXY(trc.makeInset(0.45f, 0.45f), 12.5f, 12.5f), bd);

            drawProgressArc(c, tx + 22.f, 66.f, 12.8f, 3.2f, static_cast<float>(metrics[i]), colors[i], 0.20f);
            drawTextInBox(c, tx + 42.f, 48.f, tileW - 46.f, 16.f, sc, names[i], 10.5f, 700, colors[i]);
            drawTextInBox(c, tx + 42.f, 62.f, tileW - 46.f, 21.f, sc, formatPct(static_cast<float>(metrics[i])), 15.5f, 700, kTextPri, TextAlign::Left, 1, true);
        }

        const bool wireless = card.residentDeviceBattery >= 0 && !card.residentDeviceName.empty();
        const int battery = wireless ? card.residentDeviceBattery : card.residentHostBattery;
        const bool charging = wireless ? card.residentBatteryCharging : card.residentHostCharging;
        if (battery >= 0) {
            const std::string name = wireless ? wideToUtf8(card.residentDeviceName) : (charging ? "电源已连接 · 充电中" : "本机电量");
            const uint32_t bTone = charging ? kIcnGreen : (battery <= 20 ? kIcnRed : kIcnGreen);
            drawTextInBox(c, 20.f, 92.f, w - 134.f, 22.f, sc, name, 12.5f, 500, kTextSec);
            drawTextInBox(c, w - 104.f, 92.f, 46.f, 22.f, sc, formatPct(static_cast<float>(battery)), 13.f, 700, bTone, TextAlign::Right, 1, true);
            drawBatteryIcon(c, w - 50.f, 96.5f, 31.f, battery, charging);
        } else if (card.residentNetRxKbps >= 0 && card.residentNetTxKbps >= 0) {
            const std::string net = "↓ " + wideToUtf8(persistent::fmtBytesRate(card.residentNetRxKbps, false)) +
                "     ↑ " + wideToUtf8(persistent::fmtBytesRate(card.residentNetTxKbps, false));
            drawTextInBox(c, 20.f, 92.f, w - 40.f, 22.f, sc, net, 12.5f, 600, kIcnSky, TextAlign::Left, 1, true);
        }

        const auto btns = ActivityLayout::residentButtons(w, h);
        drawPillBtnBg(c, btns[0].second, kIcnLagoon, true, true, frame.hover == Control::residentFocus, frame.pressed == Control::residentFocus);
        drawTextInBox(c, btns[0].second.left, btns[0].second.top, btns[0].second.width, btns[0].second.height, sc, "开始专注", 13.f, 600, 0xFFFFFFFFu, TextAlign::Center);

        drawPillBtnBg(c, btns[1].second, kIcnBlue, false, false, frame.hover == Control::residentTodo, frame.pressed == Control::residentTodo);
        drawTextInBox(c, btns[1].second.left, btns[1].second.top, btns[1].second.width, btns[1].second.height, sc, "记待办", 13.f, 600, kTextPri, TextAlign::Center);

        drawPillBtnBg(c, btns[2].second, kIcnBlue, false, false, frame.hover == Control::residentCenter, frame.pressed == Control::residentCenter);
        drawTextInBox(c, btns[2].second.left, btns[2].second.top, btns[2].second.width, btns[2].second.height, sc, "控制中心", 13.f, 600, kTextPri, TextAlign::Center);
        return true;
    }

    // 4) AI 剩余额度监控展开卡 (Card::quota)
    if (card.card == Card::quota) {
        drawIconTile(c, 18.f, 10.f, 24.f, 7.5f, kIcnPurple);
        // 精准闪电矢量图标
        {
            SkPaint bp;
            bp.setAntiAlias(true);
            bp.setColor(kIcnPurple);
            SkPathBuilder pb;
            pb.moveTo(31.5f, 15.f);
            pb.lineTo(26.2f, 22.8f);
            pb.lineTo(30.0f, 22.8f);
            pb.lineTo(28.5f, 29.0f);
            pb.lineTo(33.8f, 21.2f);
            pb.lineTo(30.0f, 21.2f);
            pb.close();
            c.drawPath(pb.detach(), bp);
        }
        drawTextInBox(c, 50.f, 10.f, 160.f, 24.f, sc, "AI 剩余额度", 15.5f, 700, kTextPri);

        const size_t n = std::min<size_t>(4u, card.quotaRows.size());
        if (n > 0) {
            auto srcBadge = UiNode::box()->setBg(argbF(0.20f, kIcnPurple), 11.f)->setJustify(Justify::Center)->setAlign(Align::Center);
            srcBadge->add(UiNode::label(std::to_string(card.quotaRows.size()) + " 个来源", 10.5f, 600, kIcnPurple, TextAlign::Center, 1, true));
            paintSubtreeAt(c, w - 118.f, 12.f, 68.f, 22.f, sc, srcBadge);
        } else {
            drawTextInBox(c, 20.f, 48.f, w - 40.f, 52.f, sc, wideToUtf8(card.value.empty() ? L"暂无已配置 AI 额度来源" : card.value), 14.f, 500, kTextSec, TextAlign::Center);
        }

        const float gapX = 8.f, gapY = 6.f;
        const float tileW = n <= 1 ? (w - 36.f) : (w - 36.f - gapX) * 0.5f;
        const float tileH = n > 2 ? 35.f : 72.f;
        for (size_t i = 0; i < n; ++i) {
            const auto& row = card.quotaRows[i];
            const float tx = 18.f + static_cast<float>(i % 2) * (tileW + gapX);
            const float ty = 41.f + static_cast<float>(i / 2) * (tileH + gapY);
            const float cy = ty + tileH * 0.5f;
            const float r = n > 2 ? 12.5f : 21.f;

            const SkRect trc = SkRect::MakeXYWH(tx, ty, tileW, tileH);
            SkPaint bg;
            bg.setAntiAlias(true);
            bg.setColor(0x12FFFFFFu);
            c.drawRRect(SkRRect::MakeRectXY(trc, 12.f, 12.f), bg);

            const float pct = row.hourPct >= 0.f ? row.hourPct : row.percent;
            const uint32_t qCol = quotaColorForPct(pct);
            drawProgressArc(c, tx + r + 9.f, cy, r, n > 2 ? 2.8f : 4.0f, pct, qCol, 0.22f);
            if (n <= 2) {
                drawTextInBox(c, tx + 9.f, cy - 10.f, r * 2.f, 20.f, sc, formatPct(pct), 11.f, 700, kTextPri, TextAlign::Center, 1, true);
            }
            const float lx = tx + r * 2.f + 17.f;
            const float lw = std::max(36.f, tx + tileW - lx - 8.f);
            drawTextInBox(c, lx, cy - (n > 2 ? 15.f : 18.f), lw, n > 2 ? 16.f : 20.f, sc, wideToUtf8(row.name), n > 2 ? 12.f : 14.f, 700, kTextPri);
            drawTextInBox(c, lx, cy + 1.f, lw, n > 2 ? 14.f : 17.f, sc, quotaSummaryUtf8(row), n > 2 ? 10.f : 11.5f, 500, kTextSec, TextAlign::Left, 1, true);
        }

        const auto btns = ActivityLayout::quotaButtons(w, h);
        drawPillBtnBg(c, btns[0], kIcnPurple, true, false, frame.hover == Control::primary, frame.pressed == Control::primary);
        drawTextInBox(c, btns[0].left, btns[0].top, btns[0].width, btns[0].height, sc, "刷新额度", 13.f, 600, kIcnPurple, TextAlign::Center);

        drawPillBtnBg(c, btns[1], kIcnPurple, false, false, frame.hover == Control::auxiliary, frame.pressed == Control::auxiliary);
        drawTextInBox(c, btns[1].left, btns[1].top, btns[1].width, btns[1].height, sc, "控制中心", 13.f, 600, kTextPri, TextAlign::Center);
        return true;
    }

    // 5) 日程提醒展开卡 (Card::calendar)
    if (card.card == Card::calendar) {
        const uint32_t cTone = card.calendarOngoing ? kIcnGreen : kIcnBlue;
        drawIconTile(c, 18.f, 12.f, 38.f, 11.f, cTone);
        // 矢量日历框图标
        {
            SkPaint cp;
            cp.setAntiAlias(true);
            cp.setStyle(SkPaint::kStroke_Style);
            cp.setStrokeWidth(1.6f);
            cp.setColor(cTone);
            c.drawRRect(SkRRect::MakeRectXY(SkRect::MakeXYWH(28.5f, 23.f, 17.f, 15.f), 3.f, 3.f), cp);
            c.drawLine(28.5f, 28.f, 45.5f, 28.f, cp);
            c.drawLine(33.f, 20.5f, 33.f, 24.5f, cp);
            c.drawLine(41.f, 20.5f, 41.f, 24.5f, cp);
        }

        auto stateBadge = UiNode::box()->setBg(argbF(0.20f, cTone), 11.f)->setJustify(Justify::Center)->setAlign(Align::Center);
        stateBadge->add(UiNode::label(card.calendarOngoing ? "● 正在进行" : "即将开始", 11.f, 600, cTone, TextAlign::Center));
        paintSubtreeAt(c, 64.f, 12.f, 92.f, 22.f, sc, stateBadge);

        drawTextInBox(c, w - 156.f, 10.f, 108.f, 26.f, sc, wideToUtf8(card.value), 15.5f, 700, cTone, TextAlign::Right, 1, true);
        drawTextInBox(c, 64.f, 38.f, w - 84.f, 26.f, sc, wideToUtf8(card.title.empty() ? L"未命名日程" : card.title), 17.f, 700, kTextPri);
        const std::wstring sub = card.detail.empty() ? card.calendarRange : card.detail;
        if (!sub.empty()) {
            drawTextInBox(c, 18.f, 70.f, w - 36.f, 20.f, sc, wideToUtf8(sub), 12.5f, 500, kTextSec);
        }
        if (!card.displayLink.empty()) {
            std::wstring linkPreview = card.displayLink;
            if (auto pos = linkPreview.find(L"://"); pos != std::wstring::npos) linkPreview = linkPreview.substr(pos + 3);
            if (auto slash = linkPreview.find(L'/'); slash != std::wstring::npos && slash + 1 < linkPreview.size()) {
                linkPreview = linkPreview.substr(0, std::min<size_t>(linkPreview.size(), slash + 18));
            }
            drawTextInBox(c, 18.f, 93.f, w - 36.f, 18.f, sc, "↗ " + wideToUtf8(linkPreview), 11.5f, 600, kIcnSky);
        }

        const auto btns = ActivityLayout::quotaButtons(w, h);
        drawPillBtnBg(c, btns[0], cTone, true, false, frame.hover == Control::primary, frame.pressed == Control::primary);
        drawTextInBox(c, btns[0].left, btns[0].top, btns[0].width, btns[0].height, sc, card.displayLink.empty() ? "立即同步" : "一键入会", 13.f, 600, cTone, TextAlign::Center);

        drawPillBtnBg(c, btns[1], cTone, false, false, frame.hover == Control::auxiliary, frame.pressed == Control::auxiliary);
        drawTextInBox(c, btns[1].left, btns[1].top, btns[1].width, btns[1].height, sc, "日历设置", 13.f, 600, kTextPri, TextAlign::Center);
        return true;
    }

    // 6) AI Agent / 扩展插件展开卡 (Card::extension，排除 shelf:main)
    {
        const bool hasLink = !card.displayLink.empty();
        const bool hasProgress = card.displayProgress >= 0.f || card.displayIndeterminate;
        const bool hasBadge = !hasLink && !card.value.empty() && card.value.size() <= 12;

        drawIconTile(c, 18.f, 10.f, 26.f, 8.5f, tone);
        // 精致四芒星矢量徽章（AI Agent / 插件通用语义符号）
        {
            SkPaint sp;
            sp.setAntiAlias(true);
            sp.setColor(tone);
            SkPathBuilder pb;
            pb.moveTo(31.f, 16.f);
            pb.quadTo(31.f, 23.f, 38.f, 23.f);
            pb.quadTo(31.f, 23.f, 31.f, 30.f);
            pb.quadTo(31.f, 23.f, 24.f, 23.f);
            pb.quadTo(31.f, 23.f, 31.f, 16.f);
            pb.close();
            c.drawPath(pb.detach(), sp);
        }

        const float rightReserve = hasLink ? 108.f : (hasBadge ? 116.f : 50.f);
        drawTextInBox(c, 52.f, 10.f, w - 52.f - rightReserve, 26.f, sc, wideToUtf8(card.title), 16.f, 700, kTextPri);
        if (hasLink || hasBadge) {
            auto bdg = UiNode::box()->setBg(argbF(0.20f, tone), 11.f)->setJustify(Justify::Center)->setAlign(Align::Center);
            bdg->add(UiNode::label(hasLink ? "打开 ↗" : wideToUtf8(card.value), 11.f, 600, tone, TextAlign::Center));
            paintSubtreeAt(c, hasLink ? (w - 104.f) : (w - 114.f), 12.f, hasLink ? 56.f : 66.f, 22.f, sc, bdg);
        }

        const float contentW = w - 36.f;
        const float buttonsTop = card.buttons.empty() ? (h - 14.f) : (h - 52.f);
        const float bottom = buttonsTop - (hasProgress ? 22.f : 0.f);
        if (hasProgress) {
            const float py = bottom + 8.f;
            const float barW = contentW - 64.f;
            SkPaint tr;
            tr.setAntiAlias(true);
            tr.setColor(0x26FFFFFFu);
            c.drawRRect(SkRRect::MakeRectXY(SkRect::MakeXYWH(18.f, py, barW, 6.f), 3.f, 3.f), tr);
            SkPaint fg;
            fg.setAntiAlias(true);
            fg.setColor(tone);
            if (card.displayIndeterminate) {
                const float phase = std::fmod(frame.age * 0.75f, 1.f);
                const float segW = barW * 0.34f;
                const float sx = 18.f + (barW - segW) * (0.5f - 0.5f * std::cos(phase * 6.2831853f));
                c.drawRRect(SkRRect::MakeRectXY(SkRect::MakeXYWH(sx, py, segW, 6.f), 3.f, 3.f), fg);
                drawTextInBox(c, w - 80.f, bottom, 62.f, 22.f, sc, "处理中", 12.f, 600, tone, TextAlign::Right);
            } else {
                const float fw = std::max(6.f, barW * std::clamp(card.displayProgress, 0.f, 1.f));
                c.drawRRect(SkRRect::MakeRectXY(SkRect::MakeXYWH(18.f, py, fw, 6.f), 3.f, 3.f), fg);
                drawTextInBox(c, w - 80.f, bottom, 62.f, 22.f, sc, formatPct(card.displayProgress * 100.f), 12.5f, 700, tone, TextAlign::Right, 1, true);
            }
        }

        const float fbSpace = card.extensionFeedback.empty() ? 0.f : 16.f;
        const float bodyH = std::max(18.f, bottom - 44.f - fbSpace);
        if (card.blocks.empty()) {
            drawTextInBox(c, 18.f, 44.f, contentW, bodyH, sc,
                          wideToUtf8(card.detail.empty() ? card.value : card.detail), 13.5f, 500, kTextSec, TextAlign::Left, 3);
        } else {
            auto blkCol = UiNode::col()->setGap(5.f)->setJustify(Justify::Center);
            const size_t maxRows = std::min<size_t>(card.blocks.size(), 3u);
            for (size_t i = 0; i < maxRows; ++i) {
                const auto& blk = card.blocks[i];
                if (blk.kind == L"divider") {
                    blkCol->add(UiNode::divider(0x22FFFFFFu));
                } else if (blk.kind == L"progress") {
                    auto prow = UiNode::col()->setGap(3.f);
                    prow->add(UiNode::label(wideToUtf8(blk.label), 11.5f, 600, kTextPri));
                    prow->add(UiNode::progressBar(4.5f, std::clamp(blk.value, 0.f, 1.f), tone, 0x26FFFFFFu));
                    blkCol->add(prow);
                } else if (!blk.label.empty() && !blk.text.empty()) {
                    auto kv = UiNode::row()->setJustify(Justify::SpaceBetween)->setAlign(Align::Center)->setGap(8.f);
                    kv->add(UiNode::label(wideToUtf8(blk.label), 12.f, 500, kTextMut));
                    kv->add(UiNode::label(wideToUtf8(blk.text), 12.5f, 600, kTextPri, TextAlign::Right)->setGrow(1.f));
                    blkCol->add(kv);
                } else {
                    blkCol->add(UiNode::label(wideToUtf8(blk.label.empty() ? blk.text : blk.label), 12.5f, 500, kTextPri));
                }
            }
            paintSubtreeAt(c, 18.f, 44.f, contentW, bodyH, sc, blkCol);
        }

        if (!card.extensionFeedback.empty() && bottom > 57.f) {
            drawTextInBox(c, 18.f, bottom - 15.f, contentW, 15.f, sc, wideToUtf8(card.extensionFeedback), 11.f, 600, tone);
        }
        for (unsigned i = 0; i < card.buttons.size(); ++i) {
            const auto& bt = card.buttons[i];
            const auto ctrl = extensionButtonControl(i);
            const Box box = extensionButtonBox(w, h, i, static_cast<unsigned>(card.buttons.size()));
            if (box.width > 0.f) {
                const bool primary = bt.enabled && (i == 0);
                drawPillBtnBg(c, box, tone, primary, primary, bt.enabled && frame.hover == ctrl, bt.enabled && frame.pressed == ctrl, bt.enabled);
                drawTextInBox(c, box.left, box.top, box.width, box.height, sc, wideToUtf8(bt.label), 12.5f, 600,
                              primary ? 0xFFFFFFFFu : (bt.enabled ? kTextPri : kTextMut), TextAlign::Center);
            }
        }
        return true;
    }
}

// =========================================================================
// 3. 常驻自由拼接胶囊长条（TierS_Strip Inline 34dp / Classic 42dp）
// =========================================================================

uint64_t hashInlineStrip(const Frame& frame, float dpiScale) noexcept {
    Hasher h;
    if (!frame.activity || frame.stripTiles.empty()) return 0;
    const auto& card = *frame.activity;
    h.f32(dpiScale);
    h.i32(static_cast<int32_t>(card.persistent.stripStyle));
    h.i32(frame.stripHoverTile);
    h.i32(card.residentCpu);
    h.i32(card.residentMem);
    h.i32(card.residentGpu);
    h.i32(card.residentHostBattery);
    h.i32(card.residentHostCharging ? 1 : 0);
    h.i32(card.residentWeatherTemp);
    h.i32(card.residentQuotaPct);
    h.i32(static_cast<int32_t>(card.residentNetRxKbps));
    h.i32(static_cast<int32_t>(card.residentNetTxKbps));
    h.wstr(card.residentClock);
    h.wstr(card.residentDate);
    for (const auto& t : frame.stripTiles) {
        h.wstr(t.id);
        h.i32(t.isOverflow ? 1 : 0);
        h.f32(t.x);
        h.f32(t.width);
    }
    h.i32(frame.stripOverflowCount);
    SYSTEMTIME st{};
    GetLocalTime(&st);
    h.i32(st.wHour * 60 + st.wMinute);
    return h.h;
}

bool renderInlineStrip(const Frame& frame, float dpiScale, float& outDipW, float& outDipH, RenderedLayer& out) {
    if (!frame.activity || frame.stripTiles.empty()) return false;
    const auto& card = *frame.activity;
    const bool inl = (card.persistent.stripStyle == persistent::StripStyle::Inline);
    outDipH = inl ? 34.f : 42.f;
    outDipW = frame.stripTiles.back().x + frame.stripTiles.back().width + frame.stripTiles.front().x;
    if (outDipW < 16.f) return false;

    const float sc = std::clamp(dpiScale, 0.5f, 4.f);
    out.widthPx = std::max<uint32_t>(1u, static_cast<uint32_t>(std::lround(outDipW * sc)));
    out.heightPx = std::max<uint32_t>(1u, static_cast<uint32_t>(std::lround(outDipH * sc)));
    const size_t rowBytes = static_cast<size_t>(out.widthPx) * 4u;
    out.bgra.assign(rowBytes * out.heightPx, 0u);

    auto surface = SkSurfaces::WrapPixels(
        SkImageInfo::Make(static_cast<int>(out.widthPx), static_cast<int>(out.heightPx), kBGRA_8888_SkColorType, kPremul_SkAlphaType),
        out.bgra.data(), rowBytes);
    if (!surface) return false;

    SkCanvas& c = *surface->getCanvas();
    c.clear(SK_ColorTRANSPARENT);
    c.scale(sc, sc);

    const float cy = outDipH * 0.5f;

    // 顶部 1px 玻璃切面柔和丝线
    const float hilitePad = outDipH * 0.5f;
    if (outDipW > hilitePad * 2.f + 16.f) {
        SkPaint hp;
        hp.setAntiAlias(true);
        hp.setColor(0x18FFFFFFu);
        c.drawRRect(SkRRect::MakeRectXY(SkRect::MakeXYWH(hilitePad, 1.f, outDipW - hilitePad * 2.f, 1.f), 0.5f, 0.5f), hp);
    }

    auto drawMetricTile = [&](float tx, float tw, const char* letter, const char* inlLbl, int pct, const std::string& sub, uint32_t baseCol) {
        const bool valid = pct >= 0;
        const uint32_t col = !valid ? 0xFF94A3B8u : (pct >= 92 ? kIcnRed : (pct >= 80 ? kIcnOrange : baseCol));
        const std::string pctStr = valid ? (std::to_string(pct) + "%") : "—";
        const float r = inl ? 6.5f : 10.5f;
        const float rcx = tx + r + 2.f;
        drawProgressArc(c, rcx, cy, r, inl ? 2.1f : 2.5f, valid ? static_cast<float>(pct) : 0.f, col, 0.22f);
        const float lx = tx + 2.f * r + 7.5f;
        if (inl) {
            drawTextInBox(c, lx, 0.f, 24.f, outDipH, sc, inlLbl, 10.f, 700, col);
            drawTextInBox(c, lx + 23.f, 0.f, std::max(24.f, tw - 42.f), outDipH, sc, pctStr, 11.f, 700, kTextPri, TextAlign::Center, 1, true);
        } else {
            drawTextInBox(c, rcx - 9.f, cy - 8.5f, 18.f, 17.f, sc, letter, 9.5f, 700, col, TextAlign::Center);
            drawTextInBox(c, lx, 3.5f, std::max(28.f, tw - 30.f), 19.f, sc, pctStr, 13.f, 700, kTextPri, TextAlign::Left, 1, true);
            drawTextInBox(c, lx, 22.f, std::max(28.f, tw - 30.f), 15.f, sc, sub, 9.5f, 500, kTextMut);
        }
    };

    SYSTEMTIME st{};
    GetLocalTime(&st);
    static constexpr const char* kWeekdays[7] = {"周日", "周一", "周二", "周三", "周四", "周五", "周六"};

    for (size_t i = 0; i < frame.stripTiles.size(); ++i) {
        const auto& tile = frame.stripTiles[i];
        if (i > 0) {
            const float divX = tile.x - 5.f;
            SkColor4f dCols[3] = {
                SkColor4f::FromColor(0x00FFFFFFu),
                SkColor4f::FromColor(0x28FFFFFFu),
                SkColor4f::FromColor(0x00FFFFFFu),
            };
            float pos[3] = {0.f, 0.5f, 1.f};
            SkPoint pts[2] = {{divX, 7.f}, {divX, outDipH - 7.f}};
            SkPaint dp;
            dp.setShader(SkShaders::LinearGradient(pts, {{dCols, pos, SkTileMode::kClamp}, {}}));
            c.drawRect(SkRect::MakeXYWH(divX, 7.f, 1.f, outDipH - 14.f), dp);
        }
        if (frame.stripHoverTile == static_cast<int>(i)) {
            SkPaint hv;
            hv.setAntiAlias(true);
            hv.setColor(0x1CFFFFFFu);
            c.drawRRect(SkRRect::MakeRectXY(SkRect::MakeXYWH(tile.x - 3.f, 3.f, tile.width + 6.f, outDipH - 6.f), 12.f, 12.f), hv);
        }

        if (tile.isOverflow) {
            drawTextInBox(c, tile.x, 0.f, tile.width, outDipH, sc, "+" + std::to_string(std::max(1, frame.stripOverflowCount)), 11.5f, 700, kTextSec, TextAlign::Center, 1, true);
        } else if (tile.id == L"clock") {
            char tBuf[16]{}, dBuf[32]{};
            std::snprintf(tBuf, sizeof(tBuf), "%02u:%02u", st.wHour, st.wMinute);
            std::snprintf(dBuf, sizeof(dBuf), "%u/%u %s", st.wMonth, st.wDay, kWeekdays[st.wDayOfWeek % 7]);
            if (inl) {
                drawTextInBox(c, tile.x, 0.f, tile.width, outDipH, sc, tBuf, 13.f, 700, kTextPri, TextAlign::Center, 1, true);
            } else {
                drawTextInBox(c, tile.x, 3.f, tile.width, 20.f, sc, tBuf, 14.f, 700, kTextPri, TextAlign::Center, 1, true);
                drawTextInBox(c, tile.x, 22.f, tile.width, 15.f, sc, dBuf, 9.5f, 500, kTextMut, TextAlign::Center);
            }
        } else if (tile.id == L"cpu" || tile.id == L"system_load") {
            char sub[24]{};
            if (card.residentCpuFreqGhz > 0.0) std::snprintf(sub, sizeof(sub), "%.1f GHz", card.residentCpuFreqGhz);
            else std::snprintf(sub, sizeof(sub), "CPU");
            drawMetricTile(tile.x, tile.width, "C", "CPU", card.residentCpu, sub, kIcnSky);
        } else if (tile.id == L"memory") {
            char sub[24]{};
            if (card.residentMemUsedGib > 0.0) std::snprintf(sub, sizeof(sub), "%.1f GB", card.residentMemUsedGib);
            else std::snprintf(sub, sizeof(sub), "内存");
            drawMetricTile(tile.x, tile.width, "M", "RAM", card.residentMem, sub, kIcnPurple);
        } else if (tile.id == L"gpu") {
            char sub[24]{};
            if (card.residentGpuVramGib > 0.0) std::snprintf(sub, sizeof(sub), "%.1f GB", card.residentGpuVramGib);
            else std::snprintf(sub, sizeof(sub), "GPU");
            drawMetricTile(tile.x, tile.width, "G", "GPU", card.residentGpu, sub, kIcnOrange);
        } else if (tile.id == L"battery") {
            const int pct = card.residentHostBattery;
            const bool chg = card.residentHostCharging;
            const uint32_t col = chg ? kIcnGreen : (pct <= 20 ? kIcnRed : kIcnGreen);
            drawBatteryIcon(c, tile.x + 2.f, cy - 6.5f, 24.f, pct >= 0 ? pct : 0, chg);
            drawTextInBox(c, tile.x + 30.5f, 0.f, std::max(26.f, tile.width - 30.5f), outDipH, sc,
                          pct >= 0 ? (std::to_string(pct) + "%") : "—", 12.f, 700, col, TextAlign::Left, 1, true);
        } else if (tile.id == L"network") {
            const std::string rx = "↓ " + wideToUtf8(persistent::fmtBytesRate(std::max(0.0, card.residentNetRxKbps), false));
            const std::string tx = "↑ " + wideToUtf8(persistent::fmtBytesRate(std::max(0.0, card.residentNetTxKbps), false));
            if (inl) {
                drawTextInBox(c, tile.x, 0.f, tile.width, outDipH, sc, rx, 11.f, 600, kIcnSky, TextAlign::Center, 1, true);
            } else {
                drawTextInBox(c, tile.x, 4.f, tile.width, 17.f, sc, rx, 11.f, 600, kIcnSky, TextAlign::Center, 1, true);
                drawTextInBox(c, tile.x, 21.f, tile.width, 16.f, sc, tx, 10.5f, 500, kIcnOrange, TextAlign::Center, 1, true);
            }
        } else if (tile.id == L"weather") {
            const std::string tStr = card.residentWeatherTemp > -900 ? (std::to_string(card.residentWeatherTemp) + "°") : "--°";
            drawTextInBox(c, tile.x, 0.f, tile.width, outDipH, sc, "☀ " + tStr, 12.5f, 600, kTextPri, TextAlign::Center, 1, true);
        } else if (tile.id == L"ai_quota") {
            drawMetricTile(tile.x, tile.width, "A", "AI", card.residentQuotaPct, "AI 额度", kIcnPurple);
        } else if (tile.id == L"todo") {
            drawTextInBox(c, tile.x, 0.f, tile.width, outDipH, sc, "✓ " + std::to_string(card.todoRows.size()), 12.f, 700, kIcnBlue, TextAlign::Center, 1, true);
        } else {
            drawTextInBox(c, tile.x, 0.f, tile.width, outDipH, sc, wideToUtf8(tile.id), 11.f, 600, kTextSec, TextAlign::Center);
        }
    }
    return true;
}

} // namespace island::skia_island
