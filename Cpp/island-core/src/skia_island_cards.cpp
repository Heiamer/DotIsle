#include "skia_island_cards.h"

#include "accessibility_contrast_core.h"
#include "i18n_catalog.h"
#include "i18n_layout_core.h"
#include "skia_widget_glyphs.h"
#include "yoga_skia_ui.h"

#ifdef _MSC_VER
#pragma warning(push, 0)
#endif
#include <include/core/SkBlendMode.h>
#include <include/core/SkCanvas.h>
#include <include/core/SkColor.h>
#include <include/core/SkData.h>
#include <include/core/SkImage.h>
#include <include/core/SkPaint.h>
#include <include/core/SkRRect.h>
#include <include/core/SkShader.h>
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
namespace glyphs = island::skia_widgets::glyphs;
using glyphs::Icon;

constexpr uint32_t kBlue = 0xFF0A84FFu;
constexpr uint32_t kCyan = 0xFF64D2FFu;
constexpr uint32_t kGreen = 0xFF30D158u;
constexpr uint32_t kOrange = 0xFFFF9F0Au;
constexpr uint32_t kPurple = 0xFFBF5AF2u;
constexpr uint32_t kRed = 0xFFFF453Au;
constexpr uint32_t kPink = 0xFFFF375Fu;
constexpr uint32_t kTextPri = island::accessibility::contrast::tokens::kIslandTextPri;
constexpr uint32_t kTextSec = island::accessibility::contrast::tokens::kIslandTextSec;
constexpr uint32_t kTextMut = island::accessibility::contrast::tokens::kIslandTextMut;

inline uint32_t rgbToArgb(unsigned rgb) noexcept {
    return 0xFF000000u | (static_cast<uint32_t>(rgb) & 0x00FFFFFFu);
}

// FNV-1a 签名：内容不变时复用上一帧位图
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

sk_sp<SkImage> makeArtworkImage(const std::shared_ptr<const Artwork>& art) {
    if (!art) return nullptr;
    const auto info = SkImageInfo::Make(static_cast<int>(Artwork::side), static_cast<int>(Artwork::side),
                                        kBGRA_8888_SkColorType, kPremul_SkAlphaType);
    return SkImages::RasterFromData(info, SkData::MakeWithCopy(art->pixels.data(), art->pixels.size()),
                                    static_cast<size_t>(Artwork::side) * 4u);
}

// 把一棵 Yoga 子树画进指定矩形
void paintSubtreeAt(SkCanvas& canvas, float x, float y, float w, float h, float dpiScale, const std::shared_ptr<UiNode>& node) {
    if (!node || w < 2.f || h < 2.f) return;
    std::vector<uint8_t> pixels;
    uint32_t pxW = 0, pxH = 0;
    ShellStyle frameless;
    frameless.frameless = true;
    if (!renderWidgetTreeToBgra(w, h, dpiScale, frameless, node, pixels, pxW, pxH, nullptr)) return;
    const auto info = SkImageInfo::Make(static_cast<int>(pxW), static_cast<int>(pxH), kBGRA_8888_SkColorType, kPremul_SkAlphaType);
    if (auto img = SkImages::RasterFromData(info, SkData::MakeWithCopy(pixels.data(), pixels.size()), static_cast<size_t>(pxW) * 4u)) {
        canvas.drawImageRect(img, SkRect::MakeXYWH(x, y, w, h), SkSamplingOptions(SkFilterMode::kLinear));
    }
}

// 垂直居中的文字，超宽时省略
void drawTextInBox(SkCanvas& canvas, float x, float y, float w, float h, float dpiScale,
                   const std::string& utf8, float size, int weight, uint32_t color,
                   TextAlign align = TextAlign::Left, int maxLines = 1) {
    if (utf8.empty() || w < 4.f || h < 4.f) return;
    auto box = UiNode::col()->setJustify(Justify::Center);
    box->add(UiNode::label(utf8, size, weight, color, align, maxLines)->setWidthPct(100.f));
    paintSubtreeAt(canvas, x, y, w, h, dpiScale, box);
}

SkPaint fillOf(uint32_t color) {
    SkPaint p;
    p.setAntiAlias(true);
    p.setColor(color);
    return p;
}

void fillRound(SkCanvas& c, const Box& b, float radius, uint32_t color) {
    c.drawRRect(SkRRect::MakeRectXY(SkRect::MakeXYWH(b.left, b.top, b.width, b.height), radius, radius), fillOf(color));
}

void drawRing(SkCanvas& c, float cx, float cy, float diameter, float stroke, float pct, uint32_t color) {
    SkPaint p = fillOf(island::accessibility::contrast::tokens::kIslandRingTrack);
    p.setStyle(SkPaint::kStroke_Style);
    p.setStrokeWidth(stroke);
    p.setStrokeCap(SkPaint::kRound_Cap);
    const float r = (diameter - stroke) * 0.5f;
    c.drawCircle(cx, cy, r, p);
    const float frac = std::clamp(pct / 100.f, 0.f, 1.f);
    if (frac <= 0.005f) return;
    p.setColor(color);
    c.drawArc(SkRect::MakeLTRB(cx - r, cy - r, cx + r, cy + r), -90.f, frac * 360.f, false, p);
}

void drawBar(SkCanvas& c, float x, float cy, float w, float thickness, float frac, uint32_t color) {
    const Box track{x, cy - thickness * 0.5f, w, thickness};
    fillRound(c, track, thickness * 0.5f, island::accessibility::contrast::tokens::kIslandBarTrack);
    frac = std::clamp(frac, 0.f, 1.f);
    if (frac > 0.f) fillRound(c, {x, track.top, std::max(thickness, w * frac), thickness}, thickness * 0.5f, color);
}

void drawBattery(SkCanvas& c, float x, float cy, int pct, bool charging) {
    constexpr float w = 23.f, h = 12.f;
    fillRound(c, {x, cy - h * 0.5f, w, h}, 3.8f, 0x4DFFFFFFu);
    fillRound(c, {x + w + 1.2f, cy - 2.2f, 1.6f, 4.4f}, 0.8f, 0x4DFFFFFFu);
    if (pct < 0) return;
    const uint32_t tone = charging ? kGreen : pct <= 20 ? kRed : 0xFFFFFFFFu;
    c.save();
    c.clipRRect(SkRRect::MakeRectXY(SkRect::MakeXYWH(x, cy - h * 0.5f, w, h), 3.8f, 3.8f), true);
    c.drawRect(SkRect::MakeXYWH(x, cy - h * 0.5f, w * std::clamp(static_cast<float>(pct) / 100.f, 0.08f, 1.f), h), fillOf(tone));
    c.restore();
}

// 圆形图标按钮；tone 为 0 时用中性灰
void drawCircleButton(SkCanvas& c, const Box& b, Icon icon, uint32_t tone, bool hot, bool pressed) {
    const float cx = b.left + b.width * 0.5f, cy = b.top + b.height * 0.5f;
    const float alpha = tone ? (pressed ? 0.46f : hot ? 0.38f : 0.28f) : (pressed ? 0.30f : hot ? 0.23f : 0.15f);
    c.drawCircle(cx, cy, b.width * 0.5f, fillOf(argbF(alpha, tone ? tone : 0xFFFFFFFFu)));
    glyphs::drawIcon(c, icon, cx, cy, b.width * (b.width > 40.f ? 0.46f : 0.56f), tone ? tone : kTextPri, 2.2f);
}

// 胶囊文字按钮；主操作用语义色浅底，其余中性灰
void drawPill(SkCanvas& c, float sc, const Box& b, const std::string& text, uint32_t tone, bool hot, bool pressed, bool enabled = true) {
    const float alpha = tone ? (pressed ? 0.46f : hot ? 0.38f : 0.28f) : (pressed ? 0.30f : hot ? 0.23f : 0.15f);
    fillRound(c, b, b.height * 0.5f, argbF(enabled ? alpha : 0.08f, tone ? tone : 0xFFFFFFFFu));
    const uint32_t textTone = (tone == kBlue) ? island::accessibility::contrast::tokens::kIslandPillBlueText : tone;
    drawTextInBox(c, b.left + 8.f, b.top, b.width - 16.f, b.height, sc, text, 14.f, 600,
                  !enabled ? kTextMut : textTone ? textTone : kTextPri, TextAlign::Center);
}

// 展开卡统一页眉：左侧图标，右侧两行文字
void drawHeader(SkCanvas& c, float sc, Icon icon, uint32_t tone, const std::string& title, const std::string& sub, float right) {
    glyphs::drawIcon(c, icon, 34.f, 34.f, 32.f, tone, 1.9f);
    const float w = right - 62.f;
    if (sub.empty()) {
        drawTextInBox(c, 62.f, 14.f, w, 40.f, sc, title, 17.f, 600, kTextPri);
        return;
    }
    drawTextInBox(c, 62.f, 13.f, w, 22.f, sc, title, 16.f, 600, kTextPri);
    drawTextInBox(c, 62.f, 35.f, w, 19.f, sc, sub, 13.f, 500, kTextSec);
}

uint32_t quotaColor(float pct) {
    if (pct < 0.f) return 0xFF98989Du;
    return pct <= 10.f ? kRed : pct <= 30.f ? kOrange : kGreen;
}

uint32_t loadColor(int pct, uint32_t normal) {
    return pct >= 92 ? kRed : pct >= 80 ? kOrange : normal;
}

struct Target {
    sk_sp<SkSurface> surface;
    SkCanvas* canvas = nullptr;
};

Target openLayer(RenderedLayer& out, float w, float h, float sc) {
    out.widthPx = std::max<uint32_t>(1u, static_cast<uint32_t>(std::lround(w * sc)));
    out.heightPx = std::max<uint32_t>(1u, static_cast<uint32_t>(std::lround(h * sc)));
    const size_t rowBytes = static_cast<size_t>(out.widthPx) * 4u;
    out.bgra.assign(rowBytes * out.heightPx, 0u);
    Target t;
    t.surface = SkSurfaces::WrapPixels(
        SkImageInfo::Make(static_cast<int>(out.widthPx), static_cast<int>(out.heightPx), kBGRA_8888_SkColorType, kPremul_SkAlphaType),
        out.bgra.data(), rowBytes);
    if (t.surface) {
        t.canvas = t.surface->getCanvas();
        t.canvas->scale(sc, sc);
    }
    return t;
}

// ---------------- 音乐 ----------------

void drawCoverArt(SkCanvas& c, const Frame& frame) {
    const Box b = MusicLayout::coverBox;
    const SkRect rc = SkRect::MakeXYWH(b.left, b.top, b.width, b.height);
    c.save();
    c.clipRRect(SkRRect::MakeRectXY(rc, 16.f, 16.f), true);
    if (auto art = makeArtworkImage(frame.live ? frame.live->artwork : nullptr)) {
        c.drawImageRect(art, rc, SkSamplingOptions(SkFilterMode::kLinear, SkMipmapMode::kLinear));
    } else {
        c.drawRect(rc, fillOf(0xFF2C2C2Eu));
        glyphs::drawIcon(c, Icon::Note, b.left + b.width * 0.5f, b.top + b.height * 0.5f, 34.f, 0x99FFFFFFu);
    }
    if (frame.hover == Control::sessionSwitch) c.drawRect(rc, fillOf(0x33000000u));
    c.restore();
}

void drawSpectrum(SkCanvas& c, const Frame& frame, float x, float cy, uint32_t color) {
    static constexpr float kHeights[5] = {8.f, 14.f, 18.f, 12.f, 7.f};
    static constexpr float kPeriods[5] = {175.f, 142.f, 128.f, 156.f, 188.f};
    for (int i = 0; i < 5; ++i) {
        const float phase = static_cast<float>(i) * 1.2f;
        const float wave = 0.65f + 0.35f * std::sin(frame.age * 1000.f / kPeriods[i] + phase);
        const float h = frame.playing ? std::max(3.f, kHeights[i] * wave) : 3.f;
        fillRound(c, {x + static_cast<float>(i) * 4.6f, cy - h * 0.5f, 2.8f, h}, 1.4f, color);
    }
}

// 为超长滚动歌词区域施加左右边缘柔和羽化渐隐遮罩，彻底消除边缘硬切半字
void applyHorizontalEdgeFade(SkCanvas& c, float x, float y, float w, float h, bool fadeLeft, bool fadeRight) {
    if ((!fadeLeft && !fadeRight) || w <= 24.f) return;
    const float fadeL = fadeLeft ? std::min(18.f, w * 0.14f) / w : 0.f;
    const float fadeR = fadeRight ? std::min(22.f, w * 0.16f) / w : 0.f;
    const SkPoint pts[2] = {{x, y}, {x + w, y}};
    const SkColor4f clear{1.f, 1.f, 1.f, 0.f};
    const SkColor4f solid{1.f, 1.f, 1.f, 1.f};
    SkColor4f colors[4] = {fadeLeft ? clear : solid, solid, solid, fadeRight ? clear : solid};
    float pos[4] = {0.f, fadeL, 1.f - fadeR, 1.f};
    SkPaint mask;
    mask.setBlendMode(SkBlendMode::kDstIn);
    mask.setShader(SkShaders::LinearGradient(pts, SkGradient(SkGradient::Colors(colors, pos, SkTileMode::kClamp), {})));
    c.drawRect(SkRect::MakeXYWH(x, y, w, h), mask);
}

// 逐字歌词：按真实字宽丝滑扫光点亮；超长时平滑跟随演唱位置横移并施加左右羽化渐隐
void drawKaraokeLine(SkCanvas& c, const Frame& frame, const std::wstring& line, float x, float y, float w, float h, float size, uint32_t sung, float alphaMul) {
    const std::string text = wideToUtf8(line);
    const size_t from = std::min<size_t>(frame.live->wordStart, line.size());
    const size_t to = std::clamp<size_t>(frame.live->wordEnd, from, line.size());
    const float before = measureLabel(wideToUtf8(std::wstring_view(line).substr(0, from)), size, 700);
    const float after = measureLabel(wideToUtf8(std::wstring_view(line).substr(0, to)), size, 700);
    const float wf = std::clamp(frame.wordFraction, 0.f, 1.f);
    // 柔顺平滑插值让卡拉 OK 扫光如丝般顺滑
    const float smoothWf = wf * wf * (3.f - 2.f * wf);
    const float edge = std::lerp(before, after, smoothWf);
    const float totalW = measureLabel(text, size, 700);
    const float maxShift = std::max(0.f, totalW - w);
    const float shift = std::clamp(edge - w * 0.56f, 0.f, maxShift);
    const bool fadeLeft = shift > 2.f;
    const bool fadeRight = (totalW - shift) > (w + 2.f);

    const SkRect bounds = SkRect::MakeXYWH(x, y - 2.f, w, h + 4.f);
    c.saveLayer(&bounds, nullptr);
    c.clipRect(bounds, true);
    const uint32_t unsungCol = argbF(island::accessibility::contrast::tokens::kIslandLyricUnsungAlpha * alphaMul, 0xFFFFFFFFu);
    const uint32_t sungCol = argbF(alphaMul, sung);
    drawLabel(c, text, x - shift, y + h * 0.5f, size, 700, unsungCol);
    // 已唱部分 + 右沿 10dp 柔和扫光羽化过渡
    const float sungEnd = x - shift + edge;
    if (sungEnd > x) {
        const SkRect sungBounds = SkRect::MakeXYWH(x, y - 2.f, std::min(w, sungEnd - x + 10.f), h + 4.f);
        c.saveLayer(&sungBounds, nullptr);
        c.clipRect(sungBounds, true);
        drawLabel(c, text, x - shift, y + h * 0.5f, size, 700, sungCol);
        const float softW = 10.f;
        const float g0 = std::max(x, sungEnd - softW * 0.35f);
        const float g1 = sungEnd + softW * 0.65f;
        const SkPoint gPts[2] = {{g0, y}, {g1, y}};
        const SkColor4f gCols[2] = {{1.f, 1.f, 1.f, 1.f}, {1.f, 1.f, 1.f, 0.f}};
        SkPaint feather;
        feather.setBlendMode(SkBlendMode::kDstIn);
        feather.setShader(SkShaders::LinearGradient(gPts, SkGradient(SkGradient::Colors(gCols, SkTileMode::kClamp), {})));
        c.drawRect(sungBounds, feather);
        c.restore();
    }
    applyHorizontalEdgeFade(c, x, y - 2.f, w, h + 4.f, fadeLeft, fadeRight);
    c.restore();
}

void drawLyrics(SkCanvas& c, const Frame& frame, float sc, unsigned accentRgb, LyricPass& lyrics) {
    const Box box = MusicLayout::lyricBox(frame.width);
    const float x = box.left, w = box.width;
    const std::wstring empty;
    const auto& prev = frame.live ? frame.live->prevLine : empty;
    const auto& next = frame.live ? frame.live->nextLine : empty;
    const auto& now = frame.live && !frame.live->line.empty() ? frame.live->line : next;
    if (now.empty()) {
        drawTextInBox(c, x, 78.f, w, 24.f, sc, island::i18n::trCStr(island::i18n::TextKey::IslandMusicNoLyrics), 16.f, 600, kTextSec);
        drawTextInBox(c, x, 102.f, w, 20.f, sc, island::i18n::trCStr(island::i18n::TextKey::IslandMusicLyricsAutoHint), 13.f, 500, kTextMut);
        return;
    }
    // 切句弹簧滚滚动效（0.42s easeOutQuart 上推 + 焦点渐亮）
    const float rawT = lyrics.progress;
    const float inv = 1.f - rawT;
    const float eased = 1.f - inv * inv * inv * inv;
    const float slideY = (1.f - eased) * 18.f;
    const float focusAlpha = std::lerp(0.62f, 1.f, eased);
    const float prevAlpha = std::lerp(0.85f, 0.50f, eased);
    const float nextAlpha = std::lerp(0.18f, 0.50f, eased);

    const bool translated = frame.activity && frame.activity->translation && !frame.live->translation.empty() && frame.live->translation != now;
    const bool karaoke = frame.activity && frame.activity->wordHighlight && frame.live->wordDuration > 0.0 &&
        frame.live->wordEnd > frame.live->wordStart && frame.live->wordEnd <= now.size();
    constexpr float size = 18.f;
    const float nowTotalW = measureLabel(wideToUtf8(now), size, 700);
    const bool wrap = !lyrics.overlay && !karaoke && !translated && nowTotalW > w;
    const float nowH = wrap ? 46.f : 26.f;
    const bool hasNext = !next.empty() && next != now;
    const float total = (prev.empty() ? 0.f : 26.f) + nowH + (translated ? 21.f : 0.f) + (hasNext ? 26.f : 0.f);
    const float clipTop = 50.f;
    const float clipBottom = box.top + box.height - 4.f;
    float y = clipTop + (clipBottom - clipTop - total) * 0.5f + slideY;

    c.save();
    c.clipRect(SkRect::MakeXYWH(x - 2.f, clipTop - 2.f, w + 4.f, clipBottom - clipTop + 4.f), true);
    if (!prev.empty()) {
        drawTextInBox(c, x, y, w, 20.f, sc, wideToUtf8(prev), 13.f, 500, argbF(prevAlpha, 0xFFFFFFFFu));
        y += 26.f;
    }
    if (lyrics.overlay) {
        lyrics.center = y + nowH * .5f - slideY;
    } else if (karaoke) {
        // 默认纯净 Apple Music 高光白；仅在用户主动开启「封面取色」或显式自定义颜色时着色
        unsigned rgb = 0xFFFFFFu;
        if (frame.activity->lyricColorFromCover && accentRgb) {
            rgb = accentRgb;
        } else if (frame.activity->lyricColor && frame.activity->lyricColor != 0xddf6ffu && frame.activity->lyricColor != 0xa9e6cdu) {
            rgb = frame.activity->lyricColor;
        }
        drawKaraokeLine(c, frame, now, x, y, w, nowH, size, rgbToArgb(rgb), focusAlpha);
    } else if (!wrap && nowTotalW > w + 2.f) {
        // 非逐字模式但单行超长：按歌词进度缓慢平滑滚动 + 边缘羽化渐隐
        const float scrollPhase = std::clamp(frame.wordFraction, 0.f, 1.f);
        const float maxShift = std::max(0.f, nowTotalW - w);
        const float shift = maxShift * scrollPhase;
        const SkRect lb = SkRect::MakeXYWH(x, y - 2.f, w, nowH + 4.f);
        c.saveLayer(&lb, nullptr);
        c.clipRect(lb, true);
        drawLabel(c, wideToUtf8(now), x - shift, y + nowH * 0.5f, size, 700, argbF(focusAlpha, 0xFFFFFFFFu));
        applyHorizontalEdgeFade(c, x, y - 2.f, w, nowH + 4.f, shift > 2.f, (nowTotalW - shift) > (w + 2.f));
        c.restore();
    } else {
        drawTextInBox(c, x, y, w, nowH, sc, wideToUtf8(now), size, 700, argbF(focusAlpha, 0xFFFFFFFFu), TextAlign::Left, wrap ? 2 : 1);
    }
    y += nowH;
    if (translated) {
        drawTextInBox(c, x, y, w, 21.f, sc, wideToUtf8(frame.live->translation), 13.f, 500, argbF(0.68f * focusAlpha, 0xFFFFFFFFu));
        y += 21.f;
    }
    if (hasNext) drawTextInBox(c, x, y + 6.f, w, 20.f, sc, wideToUtf8(next), 13.f, 500, argbF(nextAlpha, 0xFFFFFFFFu));
    c.restore();
}

} // namespace

uint64_t hashMusicDualCard(const Frame& frame, unsigned accentRgb, float dpiScale, const LyricPass& lyrics) noexcept {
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
    h.i32(static_cast<int32_t>(std::lround(frame.pagerDotsAlpha * 20.f)));
    h.i32(static_cast<int32_t>(std::lround(frame.progress * 1000.f)));
    h.i32(static_cast<int32_t>(std::lround(frame.duration)));
    // 动态频谱按 30Hz 量化节拍，兼顾流畅波形与缓存复用；歌词切句滚动 0.42s 内按 60Hz 丝滑过渡
    h.i32(frame.playing ? static_cast<int32_t>(frame.age * 30.f) : 0);
    h.i32(static_cast<int32_t>(std::lround(frame.wordFraction * 100.f)));
    h.i32(static_cast<int32_t>(std::lround(lyrics.progress * 60.f)));
    h.i32(lyrics.overlay ? 1 : 0);
    h.i32(frame.highContrast ? 1 : 0);
    h.u64(frame.hcWindowBg);
    h.u64(frame.hcWindowText);
    if (frame.activity) {
        h.i32(frame.activity->translation ? 1 : 0);
        h.i32(frame.activity->wordHighlight ? 1 : 0);
        h.i32(frame.activity->lyricColorFromCover ? 1 : 0);
        h.u64(frame.activity->lyricColor);
    }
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
        h.u64(frame.live->sessionCount);
        h.u64(frame.live->sessionIndex);
        h.u64(frame.live->wordStart);
        h.u64(frame.live->wordEnd);
        h.i32(static_cast<int32_t>(frame.live->position));
        h.f32(static_cast<float>(frame.live->wordDuration));
    } else if (frame.activity) {
        h.wstr(frame.activity->title);
        h.wstr(frame.activity->detail);
    }
    return h.h;
}

void adaptBgraForLightShell(RenderedLayer& out) noexcept;

bool renderMusicDualCard(const Frame& frame, unsigned accentRgb, float dpiScale, RenderedLayer& out, LyricPass& lyrics) {
    const float w = frame.width, h = frame.height;
    if (w < 460.f || h < 140.f) return false;
    const float sc = std::clamp(dpiScale, 0.5f, 4.f);
    const Target target = openLayer(out, w, h, sc);
    if (!target.canvas) return false;
    SkCanvas& c = *target.canvas;

    const MusicLayout layout(w, sc);
    const uint32_t accent = rgbToArgb(accentRgb ? accentRgb : 0xFFFFFFu);

    drawCoverArt(c, frame);
    const std::wstring title = frame.live && !frame.live->title.empty() ? frame.live->title
        : frame.activity && !frame.activity->title.empty() ? frame.activity->title : island::i18n::trWCStr(island::i18n::TextKey::CommonMusicNotPlaying);
    const std::wstring artist = frame.live && !frame.live->artist.empty() ? frame.live->artist
        : frame.activity ? frame.activity->detail : std::wstring{};
    auto names = UiNode::col()->setJustify(Justify::Center)->setGap(2.f);
    names->add(UiNode::label(wideToUtf8(title), 17.f, 600, kTextPri, TextAlign::Left, 2)->setLineHeight(1.2f));
    if (!artist.empty()) names->add(UiNode::label(wideToUtf8(artist), 14.f, 500, kTextSec));
    paintSubtreeAt(c, 98.f, 18.f, layout.splitX - 114.f, 68.f, sc, names);

    // 进度：时间在两端严格对齐封面左缘与中轴留白，进度条垂直居中
    const int duration = static_cast<int>(std::max(0.f, frame.duration));
    const bool seeking = frame.pressed == Control::seek;
    const float seconds = frame.live && !seeking ? static_cast<float>(frame.live->position) : frame.progress * frame.duration;
    const int position = std::clamp(static_cast<int>(seconds), 0, duration);
    const bool hotRail = seeking || frame.hover == Control::seek;
    drawBar(c, layout.railLeft, layout.railY, layout.railWidth, hotRail ? 9.f : 6.f, frame.progress, kTextPri);
    drawTextInBox(c, 18.f, layout.railY - 9.f, 38.f, 18.f, sc, duration > 0 ? formatClockSec(position, false) : "—", 12.f, 500, kTextSec);
    if (duration > 0) {
        drawTextInBox(c, layout.splitX - 58.f, layout.railY - 9.f, 42.f, 18.f, sc, formatClockSec(duration - position, true), 12.f, 500, kTextSec, TextAlign::Right);
    }

    for (const auto& btn : layout.buttons) {
        const bool hot = frame.hover == btn.control, pressed = frame.pressed == btn.control;
        if (hot || pressed) c.drawCircle(btn.center, layout.row, btn.size * 0.5f, fillOf(argbF(pressed ? 0.24f : 0.14f, 0xFFFFFFFFu)));
        Icon icon = Icon::Play;
        float size = 30.f;
        uint32_t color = kTextPri;
        switch (btn.control) {
        case Control::like: icon = frame.liked ? Icon::HeartFilled : Icon::Heart; size = 21.f; color = frame.liked ? kPink : kTextSec; break;
        case Control::previous: icon = Icon::Rewind; break;
        case Control::next: icon = Icon::Forward; break;
        case Control::audio: icon = frame.muted ? Icon::Mute : Icon::Speaker; size = 21.f; color = kTextSec; break;
        default: icon = frame.playing ? Icon::Pause : Icon::Play; size = 36.f; break;
        }
        glyphs::drawIcon(c, icon, btn.center, layout.row, size, color, 1.9f);
    }
    if (frame.hover == Control::audio && frame.volume >= 0) {
        drawBar(c, layout.buttons[4].center - 20.f, h - 13.f, 40.f, 4.f, static_cast<float>(frame.volume) / 100.f, kTextPri);
    }

    // 右侧歌词区与整张玻璃卡片浑然一体，以严格居中的竖向发丝分隔线对称划分左右两栏（左右均留 16dp 呼吸间距）
    const Box lyric = MusicLayout::lyricBox(w);
    fillRound(c, {layout.splitX, 22.f, 1.f, h - 44.f}, 0.5f, 0x1AFFFFFFu);
    drawSpectrum(c, frame, lyric.left, 34.f, accent);
    if (frame.live && frame.live->sessionCount > 1) {
        drawTextInBox(c, lyric.left + 34.f, 24.f, 120.f, 20.f, sc,
                      island::i18n::trStr(island::i18n::TextKey::IslandMusicSourcePrefix) + std::to_string(frame.live->sessionIndex + 1) + "/" + std::to_string(frame.live->sessionCount), 13.f, 500, kTextSec);
    }
    const Box gear = MusicLayout::settingsBox(w);
    const bool gearHot = frame.hover == Control::settings || frame.pressed == Control::settings;
    if (gearHot) c.drawCircle(gear.left + gear.width * 0.5f, gear.top + gear.height * 0.5f, gear.width * 0.5f, fillOf(0x33FFFFFFu));
    glyphs::drawIcon(c, Icon::Settings, gear.left + gear.width * 0.5f, gear.top + gear.height * 0.5f, 19.f, gearHot ? kTextPri : kTextSec);
    drawLyrics(c, frame, sc, accentRgb, lyrics);

    // 仅在用户主动滚轮切卡（pagerDotsAlpha > 0.02f）期间临时显示页码指示点，静止时彻底隐藏
    if (frame.pagerTotal > 1 && frame.pagerDotsAlpha > 0.02f) {
        const float total = static_cast<float>(frame.pagerTotal) * 9.f - 5.f;
        const float dotAlpha = std::clamp(frame.pagerDotsAlpha, 0.f, 1.f);
        for (int i = 0; i < frame.pagerTotal; ++i) {
            c.drawCircle((w - total) * 0.5f + static_cast<float>(i) * 9.f + 2.f, h - 6.5f, 2.f,
                         fillOf(argbF((i == frame.pagerIndex ? 0.90f : 0.30f) * dotAlpha, 0xFFFFFFu)));
        }
    }
    const bool lightHc = frame.highContrast && island::accessibility::contrast::relativeLuminance(frame.hcWindowBg) >= 0.5;
    if (lightHc) {
        adaptBgraForLightShell(out);
    }
    return true;
}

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

namespace {

constexpr float kCardW = ActivityLayout::width, kCardH = ActivityLayout::height;
constexpr float kTextInset = 20.f;

struct CardPainter {
    SkCanvas& c;
    const Frame& frame;
    const Activity& card;
    float sc;
    uint32_t tone;

    bool hot(Control control) const { return frame.hover == control; }
    bool down(Control control) const { return frame.pressed == control; }
    void pill(const Box& box, const std::string& text, uint32_t color, Control control, bool enabled = true) const {
        drawPill(c, sc, box, text, color, enabled && hot(control), enabled && down(control), enabled);
    }

    void timer() const {
        const bool finished = card.primary == L"restart";
        const bool paused = !card.running && !finished;
        drawHeader(c, sc, Icon::Timer, tone, wideToUtf8(card.title), finished ? island::i18n::trCStr(island::i18n::TextKey::CommonStatusCompleted) : wideToUtf8(card.detail), kCardW - 50.f);
        if (!card.timerIndefinite) drawBar(c, kTextInset, 78.f, kCardW - 2.f * kTextInset, 6.f, card.progress, paused ? kTextSec : tone);

        float left = kTextInset;
        if (!card.primary.empty()) {
            const auto buttons = ActivityLayout::timerButtons(kCardH);
            const Icon main = card.primary == L"pause" ? Icon::Pause : card.primary == L"next" ? Icon::Skip : Icon::Play;
            drawCircleButton(c, buttons[0].second, main, tone, hot(Control::primary), down(Control::primary));
            const Box& second = buttons[1].second;
            if (card.auxiliary == L"extend5") {
                c.drawCircle(second.left + second.width * 0.5f, second.top + second.height * 0.5f, second.width * 0.5f,
                             fillOf(argbF(down(Control::auxiliary) ? 0.30f : hot(Control::auxiliary) ? 0.23f : 0.15f, 0xFFFFFFFFu)));
                drawTextInBox(c, second.left, second.top, second.width, second.height, sc, island::i18n::trCStr(island::i18n::TextKey::IslandTimerPlus5), 14.f, 600, kTextPri, TextAlign::Center);
            } else {
                drawCircleButton(c, second, card.auxiliary == L"lap" ? Icon::Lap : Icon::Reset, 0u, hot(Control::auxiliary), down(Control::auxiliary));
            }
            drawCircleButton(c, buttons[2].second, Icon::Settings, 0u, hot(Control::settings), down(Control::settings));
            left = buttons[2].second.left + buttons[2].second.width + 14.f;
        }
        const std::string value = wideToUtf8(card.value);
        const float size = std::min(56.f, (kCardW - kTextInset - left) / std::max(1.f, measureLabel(value, 1.f, 600)));
        drawLabel(c, value, kCardW - kTextInset, kCardH - 41.f, size, 600, paused ? kTextSec : tone, TextAlign::Right);
    }

    void todo() const {
        const auto loc = island::i18n::parseLocaleWide(card.language);
        const auto total = static_cast<int>(card.todoRows.size());
        glyphs::drawIcon(c, Icon::Check, 31.f, 28.f, 26.f, tone, 2.6f);
        const std::string todoTitle(island::i18n::textUtf8(loc, island::i18n::TextKey::CommonTodoTitle));
        const std::string todoSummary = island::i18n::formatUtf8(
            loc,
            island::i18n::TextKey::IslandTodoSummaryFmt,
            {{"remaining", std::to_string(total)}, {"done", std::to_string(card.todoDoneCount)}});
        const float rightLimit = ActivityLayout::todoManageBox(kCardW).left - 10.f;
        const auto headSlots = island::i18n_layout::computeInlineTitleDetailSlots(
            52.f, rightLimit, measureLabel(todoTitle, 17.f, 600), 10.f, 28.f, 48.f);
        drawTextInBox(c, headSlots.titleX, 14.f, headSlots.titleW, 28.f, sc, todoTitle, 17.f, 600, kTextPri);
        if (headSlots.detailVisible) {
            drawTextInBox(c, headSlots.detailX, 14.f, headSlots.detailW, 28.f, sc, todoSummary, 13.f, 500, kTextSec);
        }
        drawCircleButton(c, ActivityLayout::todoManageBox(kCardW), Icon::List, 0u, hot(Control::todoManage), down(Control::todoManage));
        drawCircleButton(c, ActivityLayout::todoNewBox(kCardW), Icon::Plus, tone, hot(Control::todoNew), down(Control::todoNew));
        if (total == 0) {
            drawTextInBox(c, kTextInset, 60.f, kCardW - 2.f * kTextInset, 80.f, sc,
                          std::string(island::i18n::textUtf8(loc, island::i18n::TextKey::IslandTodoNoneToday)),
                          16.f, 500, kTextSec, TextAlign::Center);
            return;
        }
        constexpr int kRows = static_cast<int>(ActivityLayout::todoVisibleRows);
        const int maxScroll = std::max(0, total - kRows);
        const int start = std::clamp(frame.todoScroll, 0, maxScroll);
        const std::string snoozeLabel(island::i18n::textUtf8(loc, island::i18n::TextKey::IslandTodoSnooze));
        for (int row = 0; row < std::min(kRows, total - start); ++row) {
            const auto& item = card.todoRows[static_cast<size_t>(start + row)];
            const Box box = ActivityLayout::todoRowBox(kCardW, static_cast<unsigned>(row));
            const float cy = box.top + box.height * 0.5f;
            const bool over = frame.todoHoverRow == row;
            if (over) fillRound(c, {box.left, box.top + 1.f, box.width, box.height - 2.f}, 12.f, 0x24FFFFFFu);
            SkPaint ring = fillOf(over ? tone : 0x80FFFFFFu);
            ring.setStyle(SkPaint::kStroke_Style);
            ring.setStrokeWidth(1.7f);
            c.drawCircle(box.left + 17.f, cy, 8.5f, ring);
            if (over) glyphs::drawIcon(c, Icon::Check, box.left + 17.f, cy, 13.f, tone, 3.2f);
            const std::string trailing = over ? snoozeLabel : wideToUtf8(item.clock);
            const auto rowSlots = island::i18n_layout::computeTrailingActionSlots(
                box.left, box.width, 38.f, 12.f, 10.f, measureLabel(trailing, 13.f, 500), 48.f, 120.f, 80.f);
            drawTextInBox(c, rowSlots.mainX, box.top, rowSlots.mainW, box.height, sc, wideToUtf8(item.title), 15.f, 500, kTextPri);
            // 行尾是「稍后提醒」热区，悬停时按实测文本宽度动态分配槽位避免英文截断
            drawTextInBox(c, rowSlots.actionX, box.top, rowSlots.actionW, box.height, sc, trailing,
                          13.f, 500, over ? tone : kTextSec, TextAlign::Right);
        }
        if (maxScroll > 0) {
            const float track = 97.f, thumb = std::max(18.f, track * static_cast<float>(kRows) / static_cast<float>(total));
            fillRound(c, {kCardW - 9.f, 52.f + (track - thumb) * static_cast<float>(start) / static_cast<float>(maxScroll), 3.f, thumb}, 1.5f, 0x59FFFFFFu);
        }
    }

    void resident() const {
        // 新手手势实操教程专属卡片（practice:first / practice:second），避免落入空白硬件环渲染
        if (card.id.starts_with(L"practice:")) {
            const bool isSecond = (card.id == L"practice:second");
            const uint32_t badgeCol = isSecond ? kCyan : kOrange;
            fillRound(c, {kTextInset, 18.f, 38.f, 38.f}, 12.f, argbF(0.20f, badgeCol));
            glyphs::drawIcon(c, Icon::Spark, kTextInset + 19.f, 37.f, 20.f, badgeCol, 2.f);
            drawTextInBox(c, kTextInset + 48.f, 16.f, 180.f, 22.f, sc,
                          card.title.empty() ? island::i18n::trCStr(island::i18n::TextKey::IslandPracticeTitle) : wideToUtf8(card.title), 16.5f, 700, kTextPri);
            drawTextInBox(c, kTextInset + 48.f, 39.f, 180.f, 18.f, sc,
                          card.value.empty() ? island::i18n::trCStr(island::i18n::TextKey::IslandPracticeSubtitle) : wideToUtf8(card.value), 12.5f, 500, badgeCol);

            // 中央醒目教学指引语
            fillRound(c, {kTextInset, 72.f, kCardW - 2.f * kTextInset, 46.f}, 14.f, 0x16FFFFFFu);
            drawTextInBox(c, kTextInset + 14.f, 72.f, kCardW - 2.f * kTextInset - 28.f, 46.f, sc,
                          card.detail.empty() ? island::i18n::trCStr(island::i18n::TextKey::IslandPracticeGuide) : wideToUtf8(card.detail),
                          14.5f, 600, kTextPri, TextAlign::Center, 2);

            drawTextInBox(c, kTextInset, 130.f, kCardW - 2.f * kTextInset, 22.f, sc,
                          isSecond ? island::i18n::trCStr(island::i18n::TextKey::IslandPracticeAtB) : island::i18n::trCStr(island::i18n::TextKey::IslandPracticeAtA),
                          12.f, 500, kTextSec, TextAlign::Center);
            return;
        }

        const std::string clock = wideToUtf8(card.residentClock);
        drawLabel(c, clock, kTextInset, 34.f, 36.f, 600, kTextPri);
        drawTextInBox(c, kTextInset + measureLabel(clock, 36.f, 600) + 12.f, 22.f, 170.f, 26.f, sc, wideToUtf8(card.residentDate), 14.f, 500, kTextSec);

        struct Metric { std::string name; int pct; uint32_t color; };
        std::vector<Metric> metrics{{island::i18n::trCStr(island::i18n::TextKey::CommonSysCpu), card.residentCpu, loadColor(card.residentCpu, kBlue)},
                                    {island::i18n::trCStr(island::i18n::TextKey::CommonSysMemory), card.residentMem, loadColor(card.residentMem, kPurple)}};
        if (card.residentGpu >= 0) metrics.push_back({island::i18n::trCStr(island::i18n::TextKey::CommonSysGpu), card.residentGpu, loadColor(card.residentGpu, kCyan)});
        const bool wireless = card.residentDeviceBattery >= 0 && !card.residentDeviceName.empty();
        const int battery = wireless ? card.residentDeviceBattery : card.residentHostBattery;
        const bool charging = wireless ? card.residentBatteryCharging : card.residentHostCharging;
        if (battery >= 0) {
            metrics.push_back({wireless ? wideToUtf8(card.residentDeviceName) : charging ? island::i18n::trCStr(island::i18n::TextKey::IslandResidentCharging) : island::i18n::trCStr(island::i18n::TextKey::CommonSysBattery), battery,
                               battery <= 20 && !charging ? kRed : kGreen});
        }
        const bool network = battery < 0 && card.residentNetRxKbps >= 0 && card.residentNetTxKbps >= 0;
        const float cell = (kCardW - 2.f * kTextInset) / static_cast<float>(metrics.size() + (network ? 1u : 0u));
        float x = kTextInset;
        for (const auto& m : metrics) {
            drawRing(c, x + 17.f, 87.f, 34.f, 4.f, static_cast<float>(m.pct), m.color);
            drawTextInBox(c, x + 41.f, 68.f, cell - 43.f, 20.f, sc, formatPct(static_cast<float>(m.pct)), 15.f, 600, kTextPri);
            drawTextInBox(c, x + 41.f, 87.f, cell - 43.f, 18.f, sc, m.name, 12.f, 500, kTextSec);
            x += cell;
        }
        if (network) {
            drawTextInBox(c, x, 68.f, cell, 20.f, sc, "↓ " + wideToUtf8(persistent::fmtBytesRate(card.residentNetRxKbps, false)), 13.f, 600, kTextPri);
            drawTextInBox(c, x, 87.f, cell, 18.f, sc, "↑ " + wideToUtf8(persistent::fmtBytesRate(card.residentNetTxKbps, false)), 12.f, 500, kTextSec);
        }

        const auto buttons = ActivityLayout::residentButtons(kCardW, kCardH);
        pill(buttons[0].second, island::i18n::trCStr(island::i18n::TextKey::CommonActionStartFocus), kOrange, buttons[0].first);
        pill(buttons[1].second, island::i18n::trCStr(island::i18n::TextKey::IslandActionAddTodo), 0u, buttons[1].first);
        pill(buttons[2].second, island::i18n::trCStr(island::i18n::TextKey::CommonAppSettingsCenter), 0u, buttons[2].first);
    }

    void quota() const {
        const float qw = ActivityLayout::quotaWidth;
        const float qh = ActivityLayout::quotaHeight;
        glyphs::drawIcon(c, Icon::Spark, 30.f, 28.f, 22.f, kPurple);
        std::string headTitle = island::i18n::trCStr(island::i18n::TextKey::IslandQuotaTitle);
        std::string planBadge;
        if (card.quotaRows.size() == 1) {
            headTitle = wideToUtf8(card.quotaRows[0].name) + island::i18n::trCStr(island::i18n::TextKey::IslandQuotaRemainingSuffix);
            planBadge = wideToUtf8(card.quotaRows[0].plan);
        } else if (card.quotaRows.size() > 1) {
            headTitle = island::i18n::trStr(island::i18n::TextKey::IslandQuotaTitlePrefix) + std::to_string(card.quotaRows.size()) + island::i18n::trCStr(island::i18n::TextKey::IslandQuotaRunningSuffix);
        }
        const float badgeRight = qw - 54.f;
        if (!planBadge.empty()) {
            const float bw = std::clamp(measureLabel(planBadge, 11.f, 600) + 16.f, 48.f, 118.f);
            fillRound(c, {badgeRight - bw, 17.f, bw, 22.f}, 11.f, argbF(0.20f, kPurple));
            drawTextInBox(c, badgeRight - bw + 6.f, 17.f, bw - 12.f, 22.f, sc, planBadge, 11.f, 600, kTextPri, TextAlign::Center);
            drawTextInBox(c, 48.f, 14.f, badgeRight - bw - 56.f, 28.f, sc, headTitle, 16.f, 600, kTextPri);
        } else {
            drawTextInBox(c, 48.f, 14.f, badgeRight - 52.f, 28.f, sc, headTitle, 16.f, 600, kTextPri);
        }

        // 展平需要呈现的精细额度轨道（最多 4 条），携带完整名称、精确百分比与重置时刻/倒计时
        struct TrackItem {
            std::string title;
            std::string reset;
            float pct = -1.f;
            std::string fallbackValue;
        };
        std::vector<TrackItem> tracks;
        const bool multiProvider = card.quotaRows.size() > 1;
        const size_t perProviderMax = multiProvider ? 2u : 4u;
        for (const auto& row : card.quotaRows) {
            if (tracks.size() >= 4u) break;
            if (!row.metrics.empty()) {
                size_t added = 0;
                for (const auto& m : row.metrics) {
                    if (tracks.size() >= 4u || added >= perProviderMax) break;
                    std::string label = wideToUtf8(m.label.empty() ? row.name : m.label);
                    if (multiProvider && !row.name.empty()) {
                        label = wideToUtf8(row.name) + " · " + label;
                    }
                    tracks.push_back({label, wideToUtf8(m.resetText), m.remaining, wideToUtf8(m.value)});
                    ++added;
                }
            } else {
                const float pct = row.hourPct >= 0.f ? row.hourPct : (row.weekPct >= 0.f ? row.weekPct : row.percent);
                std::string sub;
                if (row.hourPct >= 0.f && row.weekPct >= 0.f) {
                    sub = island::i18n::trStr(island::i18n::TextKey::IslandQuotaWeekRemPrefix) + formatPct(row.weekPct);
                } else {
                    sub = wideToUtf8(row.status);
                }
                tracks.push_back({wideToUtf8(row.name), sub, pct, wideToUtf8(row.detail.empty() ? row.status : row.detail)});
            }
        }

        const float bodyX = 20.f;
        const float bodyW = qw - 40.f;
        const float bodyTop = 50.f;
        const float bodyBottom = qh - 58.f;
        if (tracks.empty()) {
            drawTextInBox(c, bodyX, bodyTop + 34.f, bodyW, 56.f, sc,
                          card.value.empty() ? island::i18n::trCStr(island::i18n::TextKey::IslandQuotaNoneRunning) : wideToUtf8(card.value), 14.5f, 500, kTextSec, TextAlign::Center, 2);
        } else {
            const size_t n = tracks.size();
            const float availH = bodyBottom - bodyTop;
            const float rowH = std::min(36.f, availH / static_cast<float>(n));
            const float startY = bodyTop + (availH - rowH * static_cast<float>(n)) * 0.5f;
            for (size_t i = 0; i < n; ++i) {
                const auto& tr = tracks[i];
                const float ry = startY + static_cast<float>(i) * rowH;
                const uint32_t col = quotaColor(tr.pct);
                // 右侧百分比读数（例如 93.1% / 49.0%）
                std::string pctText = tr.fallbackValue;
                if (tr.pct >= 0.f) {
                    char pbuf[24]{};
                    std::snprintf(pbuf, sizeof(pbuf), "%.1f%%", std::clamp(tr.pct, 0.f, 100.f));
                    pctText = pbuf;
                }
                constexpr float pctW = 54.f;
                drawTextInBox(c, bodyX + bodyW - pctW, ry, pctW, 18.f, sc, pctText, 13.f, 700, col, TextAlign::Right);
                // 重置时间文字（居中靠右贴近百分比，清晰展示重置时刻与倒计时）
                float titleMaxW = bodyW - pctW - 8.f;
                if (!tr.reset.empty()) {
                    const float resetW = std::min(188.f, measureLabel(tr.reset, 11.f, 500) + 6.f);
                    drawTextInBox(c, bodyX + bodyW - pctW - resetW - 6.f, ry + 1.f, resetW, 17.f, sc, tr.reset, 11.f, 500, kTextSec, TextAlign::Right);
                    titleMaxW = std::max(80.f, bodyW - pctW - resetW - 14.f);
                }
                drawTextInBox(c, bodyX, ry, titleMaxW, 18.f, sc, tr.title, 13.f, 600, kTextPri);
                // 下方 5dp 语义色细进度条
                const float barY = ry + 23.f;
                drawBar(c, bodyX, barY, bodyW, 5.f, tr.pct >= 0.f ? (tr.pct / 100.f) : 0.f, col);
            }
        }
        const auto buttons = ActivityLayout::quotaButtons(qw, qh);
        pill(buttons[0], island::i18n::trCStr(island::i18n::TextKey::IslandQuotaRefresh), kPurple, Control::primary);
        pill(buttons[1], island::i18n::trCStr(island::i18n::TextKey::IslandActionOpenCenter), 0u, Control::auxiliary);
    }

    void calendar() const {
        const std::string state = card.calendarOngoing ? island::i18n::trCStr(island::i18n::TextKey::IslandCalOngoing) : island::i18n::trCStr(island::i18n::TextKey::CommonCalStartingSoon);
        drawHeader(c, sc, Icon::Calendar, tone, card.title.empty() ? island::i18n::trCStr(island::i18n::TextKey::IslandCalUntitled) : wideToUtf8(card.title),
                   wideToUtf8(card.detail.empty() ? card.calendarRange : card.detail), kCardW - 50.f);
        const std::string value = card.value.empty() ? state : wideToUtf8(card.value);
        drawTextInBox(c, kTextInset, 64.f, 250.f, 46.f, sc, value, 30.f, 600, tone);
        if (!card.value.empty()) drawTextInBox(c, kCardW - 120.f, 70.f, 100.f, 34.f, sc, state, 14.f, 500, kTextSec, TextAlign::Right);
        const auto buttons = ActivityLayout::quotaButtons(kCardW, kCardH);
        pill(buttons[0], card.displayLink.empty() ? island::i18n::trCStr(island::i18n::TextKey::IslandCalSyncNow) : island::i18n::trCStr(island::i18n::TextKey::IslandCalJoinMeeting), tone, Control::primary);
        pill(buttons[1], island::i18n::trCStr(island::i18n::TextKey::IslandCalSettings), 0u, Control::auxiliary);
    }

    void extension() const {
        const auto loc = island::i18n::parseLocaleWide(card.language);
        const bool progress = card.displayProgress >= 0.f || card.displayIndeterminate;
        const std::string percent = card.displayIndeterminate
            ? std::string(island::i18n::textUtf8(loc, island::i18n::TextKey::CommonStatusProcessing))
            : formatPct(card.displayProgress * 100.f);
        const bool detailInHeader = card.value.empty() || (card.blocks.empty() && progress);
        const bool link = !card.displayLink.empty();
        const std::string openLabel(island::i18n::textUtf8(loc, island::i18n::TextKey::CommonActionOpen));
        const float openSlotW = link ? std::clamp(std::ceil(measureLabel(openLabel, 14.f, 600) + 8.f), 48.f, 96.f) : 0.f;
        drawHeader(c, sc, Icon::Spark, tone, wideToUtf8(card.title), wideToUtf8(detailInHeader ? card.detail : card.value),
                   kCardW - (link ? (openSlotW + 54.f) : 50.f));
        if (link) {
            drawTextInBox(c, kCardW - 50.f - openSlotW, 14.f, openSlotW, 28.f, sc, openLabel, 14.f, 600, tone, TextAlign::Right);
        }

        const float contentW = kCardW - 2.f * kTextInset;
        float bottom = card.buttons.empty() ? kCardH - 18.f : kCardH - 54.f;
        if (progress) {
            const float cy = bottom - 5.f;
            if (card.displayIndeterminate) {
                // 单向无缝循环扫光进度条（周期 1.5s，基于永不重置的 steadyTime，杜绝跳帧与生硬撞墙反弹）
                const float phaseSec = frame.steadyTime > 0.f ? frame.steadyTime : frame.age;
                const float t = std::fmod(std::max(0.f, phaseSec), 1.5f) / 1.5f;
                // 缓入缓出拉伸曲线：左端舒展滑入 -> 中段加速掠过 -> 右端自然收束无缝循环
                const float head = std::clamp(std::pow(t, 0.72f) * 1.38f, 0.f, 1.38f);
                const float tail = std::clamp(std::pow(std::max(0.f, t - 0.18f) / 0.82f, 1.25f) * 1.38f, 0.f, 1.38f);
                const float x0 = kTextInset + std::clamp(tail, 0.f, 1.f) * contentW;
                const float x1 = kTextInset + std::clamp(head, 0.f, 1.f) * contentW;
                const SkRect trackRect = SkRect::MakeXYWH(kTextInset, cy - 3.f, contentW, 6.f);
                fillRound(c, {kTextInset, cy - 3.f, contentW, 6.f}, 3.f, 0x33FFFFFFu);
                if (x1 > x0 + 1.f) {
                    c.save();
                    c.clipRRect(SkRRect::MakeRectXY(trackRect, 3.f, 3.f), true);
                    fillRound(c, {x0, cy - 3.f, x1 - x0, 6.f}, 3.f, tone);
                    c.restore();
                }
            } else {
                drawBar(c, kTextInset, cy, contentW, 6.f, card.displayProgress, tone);
            }
            bottom -= 14.f;
        }
        if (!card.extensionFeedback.empty()) {
            drawTextInBox(c, kTextInset, bottom - 18.f, contentW, 18.f, sc, wideToUtf8(card.extensionFeedback), 13.f, 600, tone);
            bottom -= 20.f;
        }

        const float bodyTop = 60.f, room = bottom - bodyTop;
        if (card.blocks.empty()) {
            if (progress && room >= 40.f) {
                drawTextInBox(c, kTextInset, bodyTop, contentW, room, sc, percent, 36.f, 600, tone);
            } else if (!detailInHeader && !card.detail.empty()) {
                drawTextInBox(c, kTextInset, bodyTop, contentW, room, sc, wideToUtf8(card.detail), 14.f, 500, kTextSec, TextAlign::Left, std::max(1, static_cast<int>(room / 20.f)));
            }
        } else {
            auto body = UiNode::col()->setGap(3.f)->setJustify(Justify::Center);
            const auto rows = std::min(card.blocks.size(), static_cast<size_t>(std::max(1.f, (room + 3.f) / 22.f)));
            for (size_t i = 0; i < rows; ++i) {
                const auto& block = card.blocks[i];
                if (block.kind == L"divider") {
                    body->add(UiNode::divider(0x33FFFFFFu));
                    continue;
                }
                auto row = UiNode::row()->setAlign(Align::Center)->setGap(12.f);
                const std::string label = wideToUtf8(block.label), text = wideToUtf8(block.text);
                if (block.kind == L"progress") {
                    row->add(UiNode::label(label, 13.f, 500, kTextSec));
                    row->add(UiNode::progressBar(6.f, std::clamp(block.value, 0.f, 1.f), tone, 0x33FFFFFFu)->setGrow(1.f));
                } else if (!label.empty() && !text.empty()) {
                    row->add(UiNode::label(label, 13.f, 500, kTextSec)->setShrink(0.f));
                    row->add(UiNode::label(text, 13.f, 600, kTextPri, TextAlign::Right)->setGrow(1.f));
                } else {
                    row->add(UiNode::label(label.empty() ? text : label, 13.f, 500, kTextPri)->setGrow(1.f));
                }
                body->add(row);
            }
            paintSubtreeAt(c, kTextInset, bodyTop, contentW, room, sc, body);
        }

        const auto count = static_cast<unsigned>(card.buttons.size());
        for (unsigned i = 0; i < count; ++i) {
            const Box box = extensionButtonBox(kCardW, kCardH, i, count);
            if (box.width > 0.f) pill(box, wideToUtf8(card.buttons[i].label), i == 0 ? tone : 0u, extensionButtonControl(i), card.buttons[i].enabled);
        }
    }
};

} // namespace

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
    h.i32(card.timerIndefinite ? 1 : 0);
    h.i32(static_cast<int32_t>(std::lround(card.progress * 1000.f)));
    h.i32(static_cast<int32_t>(std::lround(card.displayProgress * 1000.f)));
    const float indPhase = frame.steadyTime > 0.f ? frame.steadyTime : frame.age;
    h.i32(card.displayIndeterminate ? static_cast<int32_t>(std::floor(indPhase * 60.f)) : 0);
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
    h.wstr(card.islandMaterial);
    h.i32(frame.highContrast ? 1 : 0);
    h.u64(frame.hcWindowBg);
    h.u64(frame.hcWindowText);
    for (const auto& t : card.todoRows) { h.wstr(t.id); h.wstr(t.title); h.wstr(t.clock); }
    for (const auto& q : card.quotaRows) {
        h.wstr(q.name); h.wstr(q.plan); h.wstr(q.status); h.wstr(q.detail);
        h.f32(q.percent); h.f32(q.hourPct); h.f32(q.weekPct);
        for (const auto& m : q.metrics) {
            h.wstr(m.label); h.wstr(m.value); h.wstr(m.resetText); h.f32(m.remaining);
        }
    }
    for (const auto& b : card.blocks) { h.wstr(b.kind); h.wstr(b.label); h.wstr(b.text); h.f32(b.value); }
    for (const auto& bt : card.buttons) { h.wstr(bt.label); h.i32(bt.enabled ? 1 : 0); }
    return h.h;
}

/// 纯白极简材质（SolidLight）下将中性高亮白字/浅灰图标智能翻转为深炭黑，保留彩色封面与语义强调色原色不变。
void adaptBgraForLightShell(RenderedLayer& out) noexcept {
    if (out.bgra.empty()) return;
    for (size_t i = 0; i + 3 < out.bgra.size(); i += 4) {
        const uint8_t a = out.bgra[i + 3];
        if (a == 0) continue;
        // 反预乘还原 sRGB 通道
        const int b = std::min(255, (static_cast<int>(out.bgra[i + 0]) * 255) / a);
        const int g = std::min(255, (static_cast<int>(out.bgra[i + 1]) * 255) / a);
        const int r = std::min(255, (static_cast<int>(out.bgra[i + 2]) * 255) / a);
        const int mx = std::max({r, g, b});
        const int mn = std::min({r, g, b});
        // 仅转换中性亮白/浅灰像素（色差 <= 22 且亮度 >= 120），绝不损伤彩色封面与蓝/绿/橙语义色
        if (mx - mn <= 22 && mx >= 120) {
            const int inv = std::clamp(255 - mx + 18, 18, 130);
            const uint8_t p = static_cast<uint8_t>((inv * a + 127) / 255);
            out.bgra[i + 0] = p;
            out.bgra[i + 1] = p;
            out.bgra[i + 2] = p;
        }
    }
}

bool renderExpandedActivity(const Frame& frame, unsigned tintRgb, float dpiScale, RenderedLayer& out) {
    if (!frame.activity || !supportsExpandedActivity(*frame.activity)) return false;
    const float sc = std::clamp(dpiScale, 0.5f, 4.f);
    const float cw = ActivityLayout::widthFor(frame.activity->card);
    const float ch = ActivityLayout::heightFor(frame.activity->card);
    const Target target = openLayer(out, cw, ch, sc);
    if (!target.canvas) return false;
    const CardPainter painter{*target.canvas, frame, *frame.activity, sc, rgbToArgb(tintRgb ? tintRgb : 0x0A84FFu)};
    drawCircleButton(painter.c, ActivityLayout::closeBox(cw), Icon::Close, 0u, painter.hot(Control::close), painter.down(Control::close));
    switch (frame.activity->card) {
    case Card::timer: painter.timer(); break;
    case Card::todo: painter.todo(); break;
    case Card::clock: painter.resident(); break;
    case Card::quota: painter.quota(); break;
    case Card::calendar: painter.calendar(); break;
    default: painter.extension(); break;
    }
    const bool lightHc = frame.highContrast && island::accessibility::contrast::relativeLuminance(frame.hcWindowBg) >= 0.5;
    if (frame.activity->islandMaterial == L"SolidLight" || lightHc) {
        adaptBgraForLightShell(out);
    }
    return true;
}

uint64_t hashInlineStrip(const Frame& frame, float dpiScale) noexcept {
    Hasher h;
    if (!frame.activity || frame.stripTiles.empty()) return 0;
    const auto& card = *frame.activity;
    h.f32(dpiScale);
    h.wstr(card.classicMaterial);
    h.i32(static_cast<int32_t>(card.persistent.stripStyle));
    h.i32(frame.stripHoverTile);
    h.i32(card.residentCpu);
    h.i32(card.residentMem);
    h.i32(card.residentGpu);
    h.i32(card.residentHostBattery);
    h.i32(card.residentHostCharging ? 1 : 0);
    h.i32(card.residentWeatherTemp);
    h.i32(card.residentWeatherCode);
    h.i32(card.residentDeviceBattery);
    h.i32(card.residentBatteryCharging ? 1 : 0);
    h.u64(card.todoRows.size());
    h.i32(card.residentQuotaPct);
    h.i32(static_cast<int32_t>(card.residentNetRxKbps));
    h.i32(static_cast<int32_t>(card.residentNetTxKbps));
    h.i32(static_cast<int32_t>(card.residentDiskReadKbps));
    h.i32(static_cast<int32_t>(card.residentDiskWriteKbps));
    h.wstr(card.residentClock);
    h.wstr(card.residentDate);
    for (const auto& t : frame.stripTiles) {
        h.wstr(t.id);
        h.i32(t.isOverflow ? 1 : 0);
        h.f32(t.x);
        h.f32(t.width);
    }
    h.i32(frame.stripOverflowCount);
    h.i32(frame.highContrast ? 1 : 0);
    h.u64(frame.hcWindowBg);
    h.u64(frame.hcWindowText);
    SYSTEMTIME st{};
    GetLocalTime(&st);
    h.i32(st.wHour * 60 + st.wMinute);
    h.i32(static_cast<int32_t>(card.persistent.idleClockFormat));
    if (card.persistent.idleClockFormat == persistent::ClockFormat::Hms24) h.i32(st.wSecond);
    return h.h;
}

bool renderInlineStrip(const Frame& frame, float dpiScale, float& outDipW, float& outDipH, RenderedLayer& out) {
    if (!frame.activity || frame.stripTiles.empty()) return false;
    const auto& card = *frame.activity;
    const bool thin = card.persistent.stripStyle == persistent::StripStyle::Inline;
    outDipH = thin ? 34.f : 42.f;
    outDipW = frame.stripTiles.back().x + frame.stripTiles.back().width + frame.stripTiles.front().x;
    if (outDipW < 16.f) return false;
    const float sc = std::clamp(dpiScale, 0.5f, 4.f);
    const Target target = openLayer(out, outDipW, outDipH, sc);
    if (!target.canvas) return false;
    SkCanvas& c = *target.canvas;

    const float cy = outDipH * 0.5f;
    const float font = thin ? 13.f : 15.f;
    const float glyph = thin ? 15.f : 17.f;
    constexpr float iconGap = 5.f;
    SYSTEMTIME now{};
    GetLocalTime(&now);

    // 起点按参考字样固定，数值变化时图标不会左右晃动
    const auto reading = [&](const persistent::StripTile& tile, float iconW, const char* sample, const std::string& text, uint32_t color) {
        const float x = tile.x + std::max(0.f, (tile.width - iconW - iconGap - measureLabel(sample, font, 600)) * 0.5f);
        drawLabel(c, text, x + iconW + iconGap, cy, font, 600, color);
        return x;
    };
    const auto percent = [&](const persistent::StripTile& tile, Icon icon, int pct, uint32_t tone, uint32_t ink) {
        const float x = reading(tile, glyph, "88%", formatPct(static_cast<float>(pct)), ink);
        glyphs::drawIcon(c, icon, x + glyph * 0.5f, cy, glyph, tone, 2.f);
    };
    const auto load = [&](const persistent::StripTile& tile, Icon icon, int pct, uint32_t tone) {
        const uint32_t color = loadColor(pct, tone);
        percent(tile, icon, pct, color, color == tone ? kTextPri : color);
    };
    const auto rates = [&](const persistent::StripTile& tile, const char* first, double a, uint32_t aColor, const char* second, double b, uint32_t bColor) {
        const float half = tile.width * 0.5f;
        drawLabel(c, first, tile.x, cy, font, 600, aColor);
        drawLabel(c, wideToUtf8(persistent::fmtBytesRate(a, true)), tile.x + font + 1.f, cy, font, 600, kTextPri);
        drawLabel(c, second, tile.x + half + 2.f, cy, font, 600, bColor);
        drawLabel(c, wideToUtf8(persistent::fmtBytesRate(b, true)), tile.x + half + font + 3.f, cy, font, 600, kTextPri);
    };

    for (size_t i = 0; i < frame.stripTiles.size(); ++i) {
        const auto& tile = frame.stripTiles[i];
        if (frame.stripHoverTile == static_cast<int>(i)) {
            fillRound(c, {tile.x - 7.f, 4.f, tile.width + 14.f, outDipH - 8.f}, (outDipH - 8.f) * 0.5f, 0x29FFFFFFu);
        }
        const float mid = tile.x + tile.width * 0.5f;
        if (tile.isOverflow) {
            drawLabel(c, "+" + std::to_string(std::max(1, frame.stripOverflowCount)), mid, cy, font, 600, kTextSec, TextAlign::Center);
        } else if (tile.id == L"clock") {
            const const char* kWeekdays[7] = {island::i18n::trCStr(island::i18n::TextKey::CommonWeekdaySun), island::i18n::trCStr(island::i18n::TextKey::CommonWeekdayMon), island::i18n::trCStr(island::i18n::TextKey::CommonWeekdayTue), island::i18n::trCStr(island::i18n::TextKey::CommonWeekdayWed), island::i18n::trCStr(island::i18n::TextKey::CommonWeekdayThu), island::i18n::trCStr(island::i18n::TextKey::CommonWeekdayFri), island::i18n::trCStr(island::i18n::TextKey::CommonWeekdaySat)};
            char text[24]{};
            if (card.persistent.idleClockFormat == persistent::ClockFormat::Hms24) std::snprintf(text, sizeof(text), "%u:%02u:%02u", now.wHour, now.wMinute, now.wSecond);
            else std::snprintf(text, sizeof(text), "%u:%02u", now.wHour, now.wMinute);
            if (card.persistent.idleClockFormat == persistent::ClockFormat::DateHm) {
                const std::string day = kWeekdays[now.wDayOfWeek % 7];
                const float dayW = measureLabel(day, font, 500);
                const float x = mid - (dayW + iconGap + measureLabel(text, font, 600)) * 0.5f;
                drawLabel(c, day, x, cy, font, 500, kTextSec);
                drawLabel(c, text, x + dayW + iconGap, cy, font, 600, kTextPri);
            } else {
                drawLabel(c, text, mid, cy, font, 600, kTextPri, TextAlign::Center);
            }
        } else if (tile.id == L"cpu" || tile.id == L"system_load") {
            load(tile, Icon::Cpu, card.residentCpu, kBlue);
        } else if (tile.id == L"memory") {
            load(tile, Icon::Memory, card.residentMem, kPurple);
        } else if (tile.id == L"gpu") {
            load(tile, Icon::Gpu, card.residentGpu, kCyan);
        } else if (tile.id == L"ai_quota") {
            percent(tile, Icon::Spark, card.residentQuotaPct, quotaColor(static_cast<float>(card.residentQuotaPct)), kTextPri);
        } else if (tile.id == L"devices") {
            const bool low = card.residentDeviceBattery >= 0 && card.residentDeviceBattery <= 20 && !card.residentBatteryCharging;
            percent(tile, Icon::Headphones, card.residentDeviceBattery, low ? kRed : kGreen, kTextPri);
        } else if (tile.id == L"battery") {
            const float x = reading(tile, 26.f, "88%", formatPct(static_cast<float>(card.residentHostBattery)), kTextPri);
            drawBattery(c, x, cy, card.residentHostBattery, card.residentHostCharging);
        } else if (tile.id == L"network") {
            rates(tile, "↓", card.residentNetRxKbps, kBlue, "↑", card.residentNetTxKbps, kGreen);
        } else if (tile.id == L"disk") {
            rates(tile, island::i18n::trCStr(island::i18n::TextKey::IslandDiskReadShort), card.residentDiskReadKbps, kTextSec, island::i18n::trCStr(island::i18n::TextKey::IslandDiskWriteShort), card.residentDiskWriteKbps, kTextSec);
        } else if (tile.id == L"weather") {
            const std::string temp = card.residentWeatherTemp > -900 ? std::to_string(card.residentWeatherTemp) + "°" : "—";
            const float x = reading(tile, glyph + 3.f, "28°", temp, kTextPri);
            glyphs::drawWeather(c, card.residentWeatherCode, now.wHour >= 6 && now.wHour < 19, x + (glyph + 3.f) * 0.5f, cy, glyph + 3.f, {});
        } else if (tile.id == L"todo") {
            const float x = reading(tile, glyph, "8", std::to_string(card.todoRows.size()), kTextPri);
            glyphs::drawIcon(c, Icon::Check, x + glyph * 0.5f, cy, glyph, kOrange, 2.8f);
        } else {
            drawTextInBox(c, tile.x, 0.f, tile.width, outDipH, sc, wideToUtf8(tile.id), font, 600, kTextSec, TextAlign::Center);
        }
    }
    const bool lightHc = frame.highContrast && island::accessibility::contrast::relativeLuminance(frame.hcWindowBg) >= 0.5;
    if (card.classicMaterial == L"SolidLight" || card.islandMaterial == L"SolidLight" || lightHc) {
        adaptBgraForLightShell(out);
    }
    return true;
}

} // namespace island::skia_island
