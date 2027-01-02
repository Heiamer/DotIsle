#include "skia_island_cards.h"

#include "accessibility_contrast_core.h"
#include "quota_logos.h"
#include "skia_widget_glyphs.h"
#include "yoga_skia_ui.h"
#include "workbench_painter.h"

#ifdef _MSC_VER
#pragma warning(push, 0)
#endif
#include <include/core/SkBlendMode.h>
#include <include/core/SkCanvas.h>
#include <include/core/SkColor.h>
#include <include/core/SkData.h>
#include <include/core/SkImage.h>
#include <include/core/SkPaint.h>
#include <include/core/SkPathBuilder.h>
#include <include/core/SkPixmap.h>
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
#include <mutex>
#include <string>
#include <unordered_map>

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

// 按品牌 ID 缓存并绘制 Agent/额度专属高清图标（与 D2D1 QuotaLogos 共用同一嵌入式高清品牌图集）
bool drawBrandLogoSkia(SkCanvas& c, std::wstring_view provider, float cx, float cy, float size) {
    if (provider.empty() || size <= 0.f) return false;
    static std::mutex cacheMtx;
    static std::unordered_map<std::wstring, sk_sp<SkImage>> imageCache;
    sk_sp<SkImage> img;
    {
        std::lock_guard lk(cacheMtx);
        if (auto it = imageCache.find(std::wstring(provider)); it != imageCache.end()) {
            img = it->second;
        }
    }
    if (!img) {
        QuotaLogoPixels px{};
        if (!QuotaLogos::lookupPixels(provider, true, px) || !px.data || px.cell == 0) return false;
        const SkImageInfo info = SkImageInfo::Make(
            static_cast<int>(px.cell), static_cast<int>(px.cell), kBGRA_8888_SkColorType, kPremul_SkAlphaType);
        SkPixmap pixmap(info, px.data, px.stride);
        img = SkImages::RasterFromPixmapCopy(pixmap);
        if (!img) return false;
        std::lock_guard lk(cacheMtx);
        imageCache.emplace(std::wstring(provider), img);
    }
    const float half = size * 0.5f;
    const SkRect dst = SkRect::MakeLTRB(cx - half, cy - half, cx + half, cy + half);
    c.drawImageRect(img, dst, SkSamplingOptions(SkCubicResampler::Mitchell()));
    return true;
}

// 展开卡统一页眉：左侧图标（支持品牌专属图标或通用矢量图标），右侧两行文字
void drawHeader(SkCanvas& c, float sc, Icon icon, uint32_t tone, const std::string& title, const std::string& sub,
                float right, std::wstring_view brandProvider = {}) {
    if (brandProvider.empty() || !drawBrandLogoSkia(c, brandProvider, 34.f, 34.f, 30.f)) {
        glyphs::drawIcon(c, icon, 34.f, 34.f, 32.f, tone, 1.9f);
    }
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

void drawCoverArt(SkCanvas& c, const Frame& frame, const Box& b, float radius) {
    const SkRect rc = SkRect::MakeXYWH(b.left, b.top, b.width, b.height);
    c.save();
    c.clipRRect(SkRRect::MakeRectXY(rc, radius, radius), true);
    if (auto art = makeArtworkImage(frame.live ? frame.live->artwork : nullptr)) {
        c.drawImageRect(art, rc, SkSamplingOptions(SkFilterMode::kLinear, SkMipmapMode::kLinear));
    } else {
        c.drawRect(rc, fillOf(0xFF2C2C2Eu));
        glyphs::drawIcon(c, Icon::Note, b.left + b.width * 0.5f, b.top + b.height * 0.5f, b.width * 0.50f, 0x99FFFFFFu);
    }
    if (frame.hover == Control::sessionSwitch) c.drawRect(rc, fillOf(0x33000000u));
    c.restore();
}

// 右上角唯一按钮：直接替换原设置钮，用于循环切换三种音乐卡片样式（并列 / 纯歌词 / 纯播放器）
void drawMusicTopActions(SkCanvas& c, const Frame& frame, float w, float alphaMul = 1.f) {
    if (alphaMul <= 0.01f || frame.workbenchOpen) return;
    const Box sw = MusicLayout::modeSwitchBox(w);
    const bool swHot = frame.hover == Control::musicModeSwitch || frame.pressed == Control::musicModeSwitch;
    const bool swPressed = frame.pressed == Control::musicModeSwitch;
    const float bgAlpha = (swPressed ? 0.34f : swHot ? 0.24f : (alphaMul > 0.5f ? 0.11f : 0.0f)) * alphaMul;
    if (bgAlpha > 0.005f) {
        c.drawCircle(sw.left + sw.width * 0.5f, sw.top + sw.height * 0.5f, sw.width * 0.5f,
                     fillOf(argbF(bgAlpha, 0xFFFFFFFFu)));
    }
    Icon modeIcon = Icon::LayoutSplit;
    if (frame.musicCardMode == MusicCardMode::LyricsOnly) modeIcon = Icon::LayoutLyrics;
    else if (frame.musicCardMode == MusicCardMode::PlayerOnly) modeIcon = Icon::LayoutPlayer;
    glyphs::drawIcon(c, modeIcon, sw.left + sw.width * 0.5f, sw.top + sw.height * 0.5f, 18.f,
                     argbF((swHot ? 0.98f : 0.86f) * alphaMul, 0xFFFFFFFFu), 1.85f);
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

// 逐字歌词：按真实字宽丝滑扫光点亮；超长时平滑跟随演唱位置横移并施加左右羽化渐隐；支持居中模式
void drawKaraokeLine(SkCanvas& c, const Frame& frame, const std::wstring& line, float x, float y, float w, float h, float size, uint32_t sung, float alphaMul, bool centered = false) {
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
    const float baseX = (centered && totalW < w) ? (x + (w - totalW) * 0.5f) : (x - shift);
    const bool fadeLeft = maxShift > 0.f && shift > 2.f;
    const bool fadeRight = maxShift > 0.f && (totalW - shift) > (w + 2.f);

    const SkRect bounds = SkRect::MakeXYWH(x, y - 2.f, w, h + 4.f);
    c.saveLayer(&bounds, nullptr);
    c.clipRect(bounds, true);
    const uint32_t unsungCol = argbF(island::accessibility::contrast::tokens::kIslandLyricUnsungAlpha * alphaMul, 0xFFFFFFFFu);
    const uint32_t sungCol = argbF(alphaMul, sung);
    drawLabel(c, text, baseX, y + h * 0.5f, size, 700, unsungCol);
    // 已唱部分 + 右沿 10dp 柔和扫光羽化过渡
    const float sungEnd = baseX + edge;
    if (sungEnd > x) {
        const SkRect sungBounds = SkRect::MakeXYWH(x, y - 2.f, std::min(w, sungEnd - x + 10.f), h + 4.f);
        c.saveLayer(&sungBounds, nullptr);
        c.clipRect(sungBounds, true);
        drawLabel(c, text, baseX, y + h * 0.5f, size, 700, sungCol);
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

// 计算超长单行歌词平滑横向跑马灯位移（0.9s 起跑停顿 -> 38 DIP/s 匀速平滑滚完 -> 1.2s 尾部停留 -> 循环）
float computeMarqueeShift(float totalW, float viewW, float ageSec, bool animate) noexcept {
    if (!animate || totalW <= viewW + 2.f) return 0.f;
    const float overflow = totalW - viewW + 8.f;
    constexpr float kLeadHold = 0.90f;
    constexpr float kSpeed = 38.f;
    constexpr float kTailHold = 1.20f;
    const float scrollDur = std::max(0.6f, overflow / kSpeed);
    const float cycle = kLeadHold + scrollDur + kTailHold;
    const float t = (ageSec > 0.f) ? std::fmod(ageSec, cycle) : 0.f;
    if (t <= kLeadHold) return 0.f;
    if (t >= kLeadHold + scrollDur) return overflow;
    const float u = (t - kLeadHold) / scrollDur;
    return overflow * u;
}

void drawMarqueeLine(SkCanvas& c, float sc, const std::string& text, float x, float y, float w, float h,
                     float size, int weight, uint32_t color, TextAlign align, float ageSec, bool animate) {
    const float totalW = measureLabel(text, size, weight);
    if (totalW <= w + 2.f) {
        drawTextInBox(c, x, y, w, h, sc, text, size, weight, color, align, 1);
        return;
    }
    const float shift = computeMarqueeShift(totalW, w, ageSec, animate);
    const bool fadeLeft = shift > 2.f;
    const bool fadeRight = (totalW - shift) > (w + 2.f);
    const SkRect lb = SkRect::MakeXYWH(x, y - 2.f, w, h + 4.f);
    c.saveLayer(&lb, nullptr);
    c.clipRect(lb, true);
    drawLabel(c, text, x - shift, y + h * 0.5f, size, weight, color);
    applyHorizontalEdgeFade(c, x, y - 2.f, w, h + 4.f, fadeLeft, fadeRight);
    c.restore();
}

void drawLyrics(SkCanvas& c, const Frame& frame, float sc, unsigned accentRgb, LyricPass& lyrics, float opacityMul = 1.f) {
    if (opacityMul <= 0.01f) return;
    const bool solo = (frame.musicCardMode == MusicCardMode::LyricsOnly);
    const Box box = MusicLayout::lyricBox(frame.width, frame.musicCardMode);
    const float x = box.left, w = box.width;
    const TextAlign align = solo ? TextAlign::Center : TextAlign::Left;
    const std::wstring empty;
    const auto& prev = frame.live ? frame.live->prevLine : empty;
    const auto& next = frame.live ? frame.live->nextLine : empty;
    const auto& now = frame.live && !frame.live->line.empty() ? frame.live->line : next;
    const float clipTop = solo ? 18.f : 50.f;
    const float clipBottom = box.top + box.height - 4.f;
    if (now.empty()) {
        const float midY = clipTop + (clipBottom - clipTop) * 0.5f;
        drawTextInBox(c, x, midY - 22.f, w, 24.f, sc, "暂无歌词", solo ? 18.f : 16.f, 600, argbF(0.72f * opacityMul, 0xFFFFFFFFu), align);
        drawTextInBox(c, x, midY + 4.f, w, 20.f, sc, "找到歌词后会自动显示", 13.f, 500, argbF(0.46f * opacityMul, 0xFFFFFFFFu), align);
        return;
    }
    // 切句弹簧滚滚动效（0.42s easeOutQuart 上推 + 焦点渐亮）
    const float rawT = lyrics.progress;
    const float inv = 1.f - rawT;
    const float eased = 1.f - inv * inv * inv * inv;
    const float slideY = (1.f - eased) * 18.f;
    const float focusAlpha = std::lerp(0.62f, 1.f, eased) * opacityMul;
    const float prevAlpha = std::lerp(0.85f, solo ? 0.52f : 0.50f, eased) * opacityMul;
    const float nextAlpha = std::lerp(0.18f, solo ? 0.52f : 0.50f, eased) * opacityMul;

    const bool translated = frame.activity && frame.activity->translation && !frame.live->translation.empty() && frame.live->translation != now;
    const bool karaoke = frame.activity && frame.activity->wordHighlight && frame.live->wordDuration > 0.0 &&
        frame.live->wordEnd > frame.live->wordStart && frame.live->wordEnd <= now.size();
    const bool allowMarquee = frame.playing && (!frame.activity || (frame.activity->animation && !frame.activity->persistent.reducedMotion));
    const float size = solo ? 22.f : 18.f;
    const float subSize = solo ? 14.f : 13.f;
    const float rowStep = solo ? 30.f : 26.f;
    const float nowH = solo ? 32.f : 26.f;
    const bool hasNext = !next.empty() && next != now;
    const float total = (prev.empty() ? 0.f : rowStep) + nowH + (translated ? 24.f : 0.f) + (hasNext ? rowStep : 0.f);
    float y = clipTop + (clipBottom - clipTop - total) * 0.5f + slideY;

    c.save();
    c.clipRect(SkRect::MakeXYWH(x - 2.f, clipTop - 2.f, w + 4.f, clipBottom - clipTop + 4.f), true);
    if (!prev.empty()) {
        drawTextInBox(c, x, y, w, 21.f, sc, wideToUtf8(prev), subSize, 500, argbF(prevAlpha, 0xFFFFFFFFu), align);
        y += rowStep;
    }
    if (lyrics.overlay) {
        lyrics.center = y + nowH * .5f - slideY;
    } else if (karaoke) {
        // 默认纯净高光白；仅在用户主动开启「封面取色」或显式自定义颜色时着色
        unsigned rgb = 0xFFFFFFu;
        if (frame.activity->lyricColorFromCover && accentRgb) {
            rgb = accentRgb;
        } else if (frame.activity->lyricColor && frame.activity->lyricColor != 0xddf6ffu && frame.activity->lyricColor != 0xa9e6cdu) {
            rgb = frame.activity->lyricColor;
        }
        drawKaraokeLine(c, frame, now, x, y, w, nowH, size, rgbToArgb(rgb), focusAlpha, solo);
    } else {
        drawMarqueeLine(c, sc, wideToUtf8(now), x, y, w, nowH, size, 700,
                        argbF(focusAlpha, 0xFFFFFFFFu), align, lyrics.lineAge, allowMarquee);
    }
    y += nowH;
    if (translated) {
        drawMarqueeLine(c, sc, wideToUtf8(frame.live->translation), x, y, w, 22.f, subSize, 500,
                        argbF(0.72f * focusAlpha, 0xFFFFFFFFu), align, lyrics.lineAge, allowMarquee);
        y += 22.f;
    }
    if (hasNext) drawTextInBox(c, x, y + 6.f, w, 21.f, sc, wideToUtf8(next), subSize, 500, argbF(nextAlpha, 0xFFFFFFFFu), align);
    c.restore();
}

} // namespace

uint64_t hashMusicDualCard(const Frame& frame, unsigned accentRgb, float dpiScale, const LyricPass& lyrics) noexcept {
    const ScopedFontFamily fontFamily(frame.activity ? std::wstring_view(frame.activity->fontFamily) : std::wstring_view{});
    Hasher h;
    h.i32(static_cast<int32_t>(frame.musicCardMode));
    h.i32(static_cast<int32_t>(std::lround(std::clamp(frame.lyricsHoverMix, 0.f, 1.f) * 60.f)));
    h.f32(std::round(frame.width));
    h.f32(std::round(frame.height));
    h.f32(std::round(frame.radius));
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
    const bool standardRail = !frame.activity || frame.activity->style.standardRail();
    h.i32(standardRail);
    if (standardRail || frame.pressed == Control::seek || !frame.live)
        h.i32(static_cast<int32_t>(std::lround(frame.progress * 1000.f)));
    h.i32(static_cast<int32_t>(std::lround(frame.duration)));
    h.i32(static_cast<int32_t>(std::lround(frame.wordFraction * 100.f)));
    h.i32(static_cast<int32_t>(std::lround(lyrics.progress * 60.f)));
    h.i32(lyrics.overlay ? 1 : 0);
    // 超长歌词/译文自动横向跑马灯滚动位姿入签（短歌词位移恒为 0，保持零多余重绘）
    if (frame.musicCardMode != MusicCardMode::PlayerOnly && frame.live && !lyrics.overlay) {
        const bool solo = (frame.musicCardMode == MusicCardMode::LyricsOnly);
        const bool allowMarquee = frame.playing && (!frame.activity || (frame.activity->animation && !frame.activity->persistent.reducedMotion));
        const Box lbox = MusicLayout::lyricBox(frame.width, frame.musicCardMode);
        const std::wstring& nowRef = !frame.live->line.empty() ? frame.live->line : frame.live->nextLine;
        const bool karaoke = frame.activity && frame.activity->wordHighlight && frame.live->wordDuration > 0.0 &&
            frame.live->wordEnd > frame.live->wordStart && frame.live->wordEnd <= nowRef.size();
        if (!karaoke && !nowRef.empty()) {
            const float totalW = measureLabel(wideToUtf8(nowRef), solo ? 22.f : 18.f, 700);
            const float sh = computeMarqueeShift(totalW, lbox.width, lyrics.lineAge, allowMarquee);
            h.i32(static_cast<int32_t>(std::lround(sh * 2.f)));
        }
        if (frame.activity && frame.activity->translation && !frame.live->translation.empty() && frame.live->translation != nowRef) {
            const float subW = measureLabel(wideToUtf8(frame.live->translation), solo ? 14.f : 13.f, 500);
            const float subSh = computeMarqueeShift(subW, lbox.width, lyrics.lineAge, allowMarquee);
            h.i32(static_cast<int32_t>(std::lround(subSh * 2.f)));
        }
    }
    h.i32(frame.highContrast ? 1 : 0);
    h.u64(frame.hcWindowBg);
    h.u64(frame.hcWindowText);
    if (frame.activity) {
        h.wstr(frame.activity->fontFamily);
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

uint64_t hashWorkbench(const Frame &frame, float dpiScale) noexcept {
    if (!frame.activity || !frame.activity->workbench)
        return 0;
    Hasher h;
    const auto &s = *frame.activity->workbench;
    const auto &view = frame.workbenchView;
    h.f32(dpiScale);
    h.wstr(frame.activity->fontFamily);
    h.wstr(frame.activity->islandMaterial);
    h.i32(static_cast<int32_t>(view.page));
    h.i32(static_cast<int32_t>(view.lead));
    h.i32(view.reversed);
    h.u64(view.todoOffset);
    h.u64(view.quotaIndex);
    h.i32(view.rest);
    h.i32(view.focusMinutes);
    h.i32(view.restMinutes);
    h.i32(static_cast<int32_t>(frame.workbenchPreviousPage));
    h.f32(frame.workbenchPageMix);
    h.i32(frame.workbenchPinned);
    h.i32(frame.highContrast);
    h.u64(frame.hcWindowBg);
    h.u64(frame.hcWindowText);
    h.u64(frame.hcHighlight);
    const bool home = view.page == WorkbenchPage::home;
    if (home || view.page == WorkbenchPage::focus) {
        h.i32(frame.muted);
        h.wstr(s.timerId);
        h.wstr(s.timerValue);
        h.wstr(s.timerTitle);
        h.wstr(s.timerAction);
        h.i32(s.timerRunning);
        h.f32(s.timerProgress);
    }
    if (home || view.page == WorkbenchPage::calendar) {
        h.wstr(s.dateLabel);
        h.i32(s.dayOfMonth);
        h.i32(s.daysInMonth);
        h.i32(s.firstWeekday);
        h.i32(s.daysInPreviousMonth);
        h.wstr(s.meetingId);
        h.wstr(s.meetingTitle);
        h.wstr(s.meetingTime);
        h.i32(s.canJoin);
    }
    if (view.page == WorkbenchPage::todos || (home && view.lead == WorkbenchLead::todos)) {
        h.u64(s.todos.size());
        h.i32(s.todosEnabled);
        const size_t offset =
            home ? 0u
                 : std::min<size_t>(view.todoOffset, s.todos.size() > WorkbenchLayout::visibleRows
                                                         ? s.todos.size() - WorkbenchLayout::visibleRows
                                                         : 0u);
        for (size_t i = offset; i < std::min(s.todos.size(), offset + WorkbenchLayout::visibleRows); ++i) {
            h.wstr(s.todos[i].id);
            h.wstr(s.todos[i].title);
            h.wstr(s.todos[i].clock);
        }
    }
    if (home) {
        h.wstr(frame.workbenchActionMessage);
        h.i32(s.cpuPercent);
        h.i32(s.memPercent);
        for (int value : s.cpuHistory)
            h.i32(value);
        for (int value : s.memHistory)
            h.i32(value);
        for (const auto &row : s.audioRows) {
            h.wstr(row.id);
            h.wstr(row.name);
            h.i32(row.level);
            h.i32(row.muted);
        }
    }
    if (view.page == WorkbenchPage::music ||
        (home && WorkbenchLayout::lead(view, frame.live.get()) != WorkbenchLead::todos)) {
        h.i32(workbench_ui::musicAvailable(frame.live.get()));
        h.i32(frame.muted);
        if (workbench_ui::musicAvailable(frame.live.get())) {
            h.wstr(frame.live->title);
            h.wstr(frame.live->artist);
            h.wstr(frame.live->prevLine);
            h.wstr(frame.live->line);
            h.wstr(frame.live->translation);
            h.wstr(frame.live->nextLine);
            h.i32(frame.live->playing);
            h.f32(workbench_ui::musicProgress(frame));
            if (home || view.page == WorkbenchPage::music) {
                const auto wholeSeconds = [](double value) noexcept {
                    return static_cast<int32_t>(std::clamp(std::isfinite(value) ? value : 0., 0., 359999.));
                };
                h.i32(wholeSeconds(frame.live->position));
                h.i32(wholeSeconds(frame.live->duration));
                h.i32(wholeSeconds(std::max(0., frame.live->duration - frame.live->position)));
            }
            h.u64(reinterpret_cast<uintptr_t>(frame.live->artwork.get()));
            h.i32(frame.live->canSeek);
            h.i32(std::isfinite(frame.live->duration) && frame.live->duration > 0.);
            h.i32(frame.live->canChangeShuffle);
            h.i32(frame.live->shuffleActive);
        }
    }
    if (view.page == WorkbenchPage::quota) {
        h.i32(s.quotaEnabled);
        h.i32(s.quotaPending);
        h.u64(s.quotaRows.size());
        for (const auto &q : s.quotaRows) {
            h.wstr(q.provider);
            h.wstr(q.name);
            h.wstr(q.plan);
            h.wstr(q.status);
            h.wstr(q.detail);
            h.f32(q.hourPct);
            h.f32(q.weekPct);
            h.f32(q.percent);
            for (const auto &m : q.metrics) {
                h.wstr(m.label);
                h.wstr(m.value);
                h.wstr(m.resetText);
                h.f32(m.remaining);
            }
        }
    }
    return h.h;
}

bool renderMusicDualCard(const Frame &frame, unsigned accentRgb, float dpiScale, RenderedLayer &out,
                         LyricPass &lyrics) {
    const ScopedFontFamily fontFamily(frame.activity ? std::wstring_view(frame.activity->fontFamily)
                                                     : std::wstring_view{});
    const float w = frame.width, h = frame.height;
    if (w < 300.f || h < 140.f)
        return false;
    const float sc = std::clamp(dpiScale, 0.5f, 4.f);
    const Target target = openLayer(out, w, h, sc);
    if (!target.canvas) return false;
    SkCanvas& c = *target.canvas;

    const MusicCardMode mode = frame.musicCardMode;
    const MusicLayout layout(w, sc, mode);
    const std::wstring title = frame.live && !frame.live->title.empty() ? frame.live->title
        : frame.activity && !frame.activity->title.empty() ? frame.activity->title : L"未在播放";
    const std::wstring artist = frame.live && !frame.live->artist.empty() ? frame.live->artist
        : frame.activity ? frame.activity->detail : std::wstring{};

    const int duration = static_cast<int>(std::max(0.f, frame.duration));
    const bool seeking = frame.pressed == Control::seek;
    const float seconds = frame.live && !seeking ? static_cast<float>(frame.live->position) : frame.progress * frame.duration;
    const int position = std::clamp(static_cast<int>(seconds), 0, duration);
    const bool hotRail = seeking || frame.hover == Control::seek;

    if (mode == MusicCardMode::LyricsOnly) {
        // ---- 模式 2：纯歌词极致纯净模式（464×192） ----
        // 默认静止态：仅显示居中大视野多行歌词，零封面、零歌名、零进度条、零多余元素；
        // 鼠标放上去（lyricsHoverMix > 0）：柔暗歌词并丝滑浮现「歌名/歌手 + 三大金刚播放键 + 右上切换钮」（绝无进度条）
        const float rawHover = std::clamp(frame.lyricsHoverMix, 0.f, 1.f);
        const float hoverMix = rawHover * rawHover * (3.f - 2.f * rawHover);
        const float lyricDim = std::lerp(1.f, 0.14f, hoverMix);
        drawLyrics(c, frame, sc, accentRgb, lyrics, lyricDim);

        if (hoverMix > 0.01f) {
            // 严格沿胶囊内缩圆角绘制柔和压暗幕布，确保四角 0px 溢出外壳
            const float maskR = std::clamp(frame.radius - 0.5f, 0.f, std::min(w, h) * 0.5f);
            fillRound(c, {0.5f, 0.5f, w - 1.f, h - 1.f}, maskR, argbF(0.38f * hoverMix, 0xFF0A0A0Du));
            const float hoverScale = std::lerp(0.95f, 1.f, hoverMix);
            c.save();
            c.translate(w * 0.5f, h * 0.5f);
            c.scale(hoverScale, hoverScale);
            c.translate(-w * 0.5f, -h * 0.5f);

            // 顶部居中清爽歌名 + 歌手（左右各预留 56dp 避开右上角模式切换钮）
            const float titleW = std::max(100.f, w - 116.f);
            drawTextInBox(c, 58.f, 22.f, titleW, 25.f, sc, wideToUtf8(title), 17.f, 600,
                          argbF(0.98f * hoverMix, 0xFFFFFFFFu), TextAlign::Center);
            if (!artist.empty()) {
                drawTextInBox(c, 58.f, 48.f, titleW, 20.f, sc, wideToUtf8(artist), 13.5f, 500,
                              argbF(0.68f * hoverMix, 0xFFFFFFFFu), TextAlign::Center);
            }

            // 正中央三大金刚播放键（上一首 / 播放暂停 / 下一首），宽敞大气、无进度条
            for (size_t i = 0; i < layout.buttonCount && i < layout.buttons.size(); ++i) {
                const auto& btn = layout.buttons[i];
                const bool hot = frame.hover == btn.control;
                const bool pressed = frame.pressed == btn.control;
                const bool isPlay = btn.control == Control::play;
                const float circleAlpha = isPlay
                    ? (pressed ? 0.34f : hot ? 0.26f : 0.14f)
                    : (pressed ? 0.24f : hot ? 0.16f : 0.0f);
                if (circleAlpha > 0.005f) {
                    c.drawCircle(btn.center, layout.row, btn.size * 0.5f,
                                 fillOf(argbF(circleAlpha * hoverMix, 0xFFFFFFFFu)));
                }
                Icon icon = Icon::Play;
                float iconSize = 32.f;
                switch (btn.control) {
                case Control::previous: icon = Icon::Rewind; iconSize = 32.f; break;
                case Control::next: icon = Icon::Forward; iconSize = 32.f; break;
                default: icon = frame.playing ? Icon::Pause : Icon::Play; iconSize = 40.f; break;
                }
                glyphs::drawIcon(c, icon, btn.center, layout.row, iconSize,
                                 argbF(0.98f * hoverMix, 0xFFFFFFFFu), 2.0f);
            }
            c.restore();
        }
        // 右上角唯一模式切换钮：静止态完全隐藏，鼠标移入后随浮层同步丝滑浮现
        drawMusicTopActions(c, frame, w, hoverMix);
    } else if (mode == MusicCardMode::PlayerOnly) {
        // ---- 模式 3：纯播放器紧凑经典卡（356×184） ----
        drawCoverArt(c, frame, MusicLayout::coverBox, 16.f);
        auto names = UiNode::col()->setJustify(Justify::Center)->setGap(2.f);
        names->add(UiNode::label(wideToUtf8(title), 17.f, 600, kTextPri, TextAlign::Left, 2)->setLineHeight(1.18f));
        if (!artist.empty()) names->add(UiNode::label(wideToUtf8(artist), 13.5f, 500, kTextSec));
        // 右上仅留单颗模式切换钮，标题区宽度充裕（w - 152）
        paintSubtreeAt(c, 98.f, 18.f, std::max(80.f, w - 152.f), 68.f, sc, names);
        drawMusicTopActions(c, frame, w, 1.f);

        if (!frame.activity || frame.activity->style.standardRail()) {
            drawBar(c, layout.railLeft, layout.railY, layout.railWidth, hotRail ? 9.f : 6.f, frame.progress, kTextPri);
        }
        drawTextInBox(c, 18.f, layout.railY - 9.f, 36.f, 18.f, sc, duration > 0 ? formatClockSec(position, false) : "—", 12.f, 500, kTextSec);
        if (duration > 0) {
            drawTextInBox(c, w - 56.f, layout.railY - 9.f, 40.f, 18.f, sc, formatClockSec(duration - position, true), 12.f, 500, kTextSec, TextAlign::Right);
        }
        for (size_t i = 0; i < layout.buttonCount && i < layout.buttons.size(); ++i) {
            const auto& btn = layout.buttons[i];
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
            drawBar(c, layout.buttons[4].center - 20.f, h - 11.f, 40.f, 4.f, static_cast<float>(frame.volume) / 100.f, kTextPri);
        }
    } else {
        // ---- 模式 1：经典双栏并列模式（560×192） ----
        drawCoverArt(c, frame, MusicLayout::coverBox, 16.f);
        auto names = UiNode::col()->setJustify(Justify::Center)->setGap(2.f);
        names->add(UiNode::label(wideToUtf8(title), 17.f, 600, kTextPri, TextAlign::Left, 2)->setLineHeight(1.2f));
        if (!artist.empty()) names->add(UiNode::label(wideToUtf8(artist), 14.f, 500, kTextSec));
        paintSubtreeAt(c, 98.f, 18.f, layout.splitX - 114.f, 68.f, sc, names);

        if (!frame.activity || frame.activity->style.standardRail()) {
            drawBar(c, layout.railLeft, layout.railY, layout.railWidth, hotRail ? 9.f : 6.f, frame.progress, kTextPri);
        }
        drawTextInBox(c, 18.f, layout.railY - 9.f, 38.f, 18.f, sc, duration > 0 ? formatClockSec(position, false) : "—", 12.f, 500, kTextSec);
        if (duration > 0) {
            drawTextInBox(c, layout.splitX - 58.f, layout.railY - 9.f, 42.f, 18.f, sc, formatClockSec(duration - position, true), 12.f, 500, kTextSec, TextAlign::Right);
        }

        for (size_t i = 0; i < layout.buttonCount && i < layout.buttons.size(); ++i) {
            const auto& btn = layout.buttons[i];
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

        const Box lyric = MusicLayout::lyricBox(w, mode);
        fillRound(c, {layout.splitX, 22.f, 1.f, h - 44.f}, 0.5f, 0x1AFFFFFFu);
        if (frame.live && frame.live->sessionCount > 1) {
            drawTextInBox(c, lyric.left + 34.f, 24.f, 108.f, 20.f, sc,
                          "播放源 " + std::to_string(frame.live->sessionIndex + 1) + "/" + std::to_string(frame.live->sessionCount), 13.f, 500, kTextSec);
        }
        drawMusicTopActions(c, frame, w, 1.f);
        drawLyrics(c, frame, sc, accentRgb, lyrics, 1.f);
    }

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
        drawHeader(c, sc, Icon::Timer, tone, wideToUtf8(card.title), finished ? "已完成" : wideToUtf8(card.detail), kCardW - 50.f);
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
                drawTextInBox(c, second.left, second.top, second.width, second.height, sc, "+5 分", 14.f, 600, kTextPri, TextAlign::Center);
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
        const auto total = static_cast<int>(card.todoRows.size());
        glyphs::drawIcon(c, Icon::Check, 31.f, 28.f, 26.f, tone, 2.6f);
        drawTextInBox(c, 52.f, 14.f, kCardW - 176.f, 28.f, sc, "待办", 17.f, 600, kTextPri);
        drawTextInBox(c, 96.f, 14.f, kCardW - 220.f, 28.f, sc,
                      "剩 " + std::to_string(total) + " 项，已完成 " + std::to_string(card.todoDoneCount), 13.f, 500, kTextSec);
        drawCircleButton(c, ActivityLayout::todoManageBox(kCardW), Icon::List, 0u, hot(Control::todoManage), down(Control::todoManage));
        drawCircleButton(c, ActivityLayout::todoNewBox(kCardW), Icon::Plus, tone, hot(Control::todoNew), down(Control::todoNew));
        if (total == 0) {
            drawTextInBox(c, kTextInset, 60.f, kCardW - 2.f * kTextInset, 80.f, sc, "今天没有待办", 16.f, 500, kTextSec, TextAlign::Center);
            return;
        }
        constexpr int kRows = static_cast<int>(ActivityLayout::todoVisibleRows);
        const int maxScroll = std::max(0, total - kRows);
        const int start = std::clamp(frame.todoScroll, 0, maxScroll);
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
            drawTextInBox(c, box.left + 38.f, box.top, box.width - 128.f, box.height, sc, wideToUtf8(item.title), 15.f, 500, kTextPri);
            // 行尾是「稍后提醒」热区，悬停时直接写明
            drawTextInBox(c, box.left + box.width - 84.f, box.top, 72.f, box.height, sc, over ? "稍后提醒" : wideToUtf8(item.clock),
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
                          card.title.empty() ? "练习卡片" : wideToUtf8(card.title), 16.5f, 700, kTextPri);
            drawTextInBox(c, kTextInset + 48.f, 39.f, 180.f, 18.f, sc,
                          card.value.empty() ? "手势实操" : wideToUtf8(card.value), 12.5f, 500, badgeCol);

            // 中央醒目教学指引语
            fillRound(c, {kTextInset, 72.f, kCardW - 2.f * kTextInset, 46.f}, 14.f, 0x16FFFFFFu);
            drawTextInBox(c, kTextInset + 14.f, 72.f, kCardW - 2.f * kTextInset - 28.f, 46.f, sc,
                          card.detail.empty() ? "跟随提示完成点击、滚轮切卡与右键隐藏" : wideToUtf8(card.detail),
                          14.5f, 600, kTextPri, TextAlign::Center, 2);

            drawTextInBox(c, kTextInset, 130.f, kCardW - 2.f * kTextInset, 22.f, sc,
                          isSecond ? "当前：卡片 B · 滚轮可切回卡片 A" : "当前：卡片 A · 滚轮可切换至卡片 B",
                          12.f, 500, kTextSec, TextAlign::Center);
            return;
        }

        const std::string clock = wideToUtf8(card.residentClock);
        drawLabel(c, clock, kTextInset, 34.f, 36.f, 600, kTextPri);
        drawTextInBox(c, kTextInset + measureLabel(clock, 36.f, 600) + 12.f, 22.f, 170.f, 26.f, sc, wideToUtf8(card.residentDate), 14.f, 500, kTextSec);

        struct Metric { std::string name; int pct; uint32_t color; };
        std::vector<Metric> metrics{{"处理器", card.residentCpu, loadColor(card.residentCpu, kBlue)},
                                    {"内存", card.residentMem, loadColor(card.residentMem, kPurple)}};
        if (card.residentGpu >= 0) metrics.push_back({"显卡", card.residentGpu, loadColor(card.residentGpu, kCyan)});
        const bool wireless = card.residentDeviceBattery >= 0 && !card.residentDeviceName.empty();
        const int battery = wireless ? card.residentDeviceBattery : card.residentHostBattery;
        const bool charging = wireless ? card.residentBatteryCharging : card.residentHostCharging;
        if (battery >= 0) {
            metrics.push_back({wireless ? wideToUtf8(card.residentDeviceName) : charging ? "充电中" : "电量", battery,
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
        pill(buttons[0].second, "开始专注", kOrange, buttons[0].first);
        pill(buttons[1].second, "记待办", 0u, buttons[1].first);
        pill(buttons[2].second, "控制中心", 0u, buttons[2].first);
    }

    void quota() const {
        // 与常驻工作台 AI 额度页完全同源的双栏现代卡片（560×160）：
        // 顶栏（Spark + AI 额度 + 套餐/来源徽标 + 刷新/控制中心/关闭）+ 左栏大号余量摘要 + 右栏 3 条细腻胶囊轨道
        const float qw = ActivityLayout::quotaWidth;
        const float qh = ActivityLayout::quotaHeight;
        glyphs::drawIcon(c, Icon::Spark, 32.f, 27.f, 18.f, kPurple, 2.f);
        drawTextInBox(c, 46.f, 14.f, 76.f, 26.f, sc, "AI 额度", 15.f, 600, kTextPri);

        const size_t rowCount = card.quotaRows.size();
        const size_t activeIdx = rowCount > 0u ? std::min(card.quotaFocus, rowCount - 1u) : 0u;
        if (rowCount == 1u && !card.quotaRows[0].plan.empty()) {
            const std::string plan = wideToUtf8(card.quotaRows[0].plan);
            const float bw = std::clamp(measureLabel(plan, 10.5f, 600) + 18.f, 48.f, 118.f);
            fillRound(c, {118.f, 16.f, bw, 22.f}, 11.f, argbF(0.20f, kPurple));
            drawTextInBox(c, 124.f, 16.f, bw - 12.f, 22.f, sc, plan, 10.5f, 600, kPurple, TextAlign::Center);
        } else if (rowCount > 1u) {
            const std::string countTag = std::to_string(rowCount) + " 个来源";
            const float bw = std::clamp(measureLabel(countTag, 10.5f, 600) + 18.f, 62.f, 96.f);
            fillRound(c, {118.f, 16.f, bw, 22.f}, 11.f, argbF(0.18f, kPurple));
            drawTextInBox(c, 124.f, 16.f, bw - 12.f, 22.f, sc, countTag, 10.5f, 600, kPurple, TextAlign::Center);
        }

        const auto btns = ActivityLayout::quotaHeaderButtons(qw);
        const auto topPill = [&](const Box& b, const std::string& label, uint32_t color, Control ctrl) {
            const bool h = hot(ctrl), d = down(ctrl);
            const float a = color ? (d ? 0.36f : h ? 0.28f : 0.20f) : (d ? 0.26f : h ? 0.18f : 0.11f);
            fillRound(c, b, b.height * 0.5f, argbF(a, color ? color : 0xFFFFFFFFu));
            drawTextInBox(c, b.left + 4.f, b.top, b.width - 8.f, b.height, sc, label, 11.f, 600,
                          color ? color : kTextPri, TextAlign::Center);
        };
        topPill(btns[0], "刷新", kPurple, Control::primary);
        topPill(btns[1], "控制中心", 0u, Control::auxiliary);

        if (rowCount == 0u) {
            fillRound(c, {qw * 0.5f - 16.f, 54.f, 32.f, 32.f}, 16.f, argbF(0.15f, kPurple));
            glyphs::drawIcon(c, Icon::Spark, qw * 0.5f, 70.f, 18.f, kPurple, 2.f);
            drawTextInBox(c, 24.f, 92.f, qw - 48.f, 22.f, sc,
                          card.value.empty() ? "暂未检测到运行中的 AI 额度来源" : wideToUtf8(card.value),
                          13.5f, 600, kTextPri, TextAlign::Center);
            drawTextInBox(c, 24.f, 116.f, qw - 48.f, 18.f, sc,
                          "在控制中心启用或添加来源后，点右上角刷新即可实时查看",
                          11.f, 500, kTextSec, TextAlign::Center);
            return;
        }

        const auto& active = card.quotaRows[activeIdx];
        const float heroPct = active.hourPct >= 0.f ? active.hourPct
                            : active.weekPct >= 0.f ? active.weekPct
                                                    : active.percent;
        const uint32_t heroCol = quotaColor(heroPct);

        // 左栏主摘要：品牌 Logo + 名称/套餐 + 大号百分比 + 副标题
        if (!drawBrandLogoSkia(c, active.provider, 38.f, 64.f, 26.f)) {
            fillRound(c, {25.f, 51.f, 26.f, 26.f}, 8.f, argbF(0.18f, kPurple));
            glyphs::drawIcon(c, Icon::Spark, 38.f, 64.f, 16.f, kPurple, 2.f);
        }
        drawTextInBox(c, 58.f, 50.f, 130.f, 18.f, sc, wideToUtf8(active.name.empty() ? active.provider : active.name),
                      13.f, 600, kTextPri);
        drawTextInBox(c, 58.f, 67.f, 130.f, 14.f, sc,
                      wideToUtf8(!active.plan.empty() ? active.plan : (!active.status.empty() ? active.status : std::wstring(L"剩余可用"))),
                      10.5f, 500, kTextSec);

        const std::string heroText = heroPct >= 0.f ? formatPct(heroPct)
                                                    : wideToUtf8(!active.detail.empty() ? active.detail : std::wstring(L"—"));
        drawTextInBox(c, 26.f, 84.f, 162.f, 40.f, sc, heroText, heroText.size() > 5u ? 22.f : 34.f, 700, heroCol);
        drawTextInBox(c, 26.f, 126.f, 162.f, 16.f, sc, heroPct >= 0.f ? "当前窗口剩余额度" : "状态摘要",
                      10.f, 500, kTextMut);

        fillRound(c, {194.f, 50.f, 1.f, qh - 68.f}, 0.5f, 0x1AFFFFFFu);

        // 右栏细粒度额度轨道（最多 3 条，柔和圆角底托 + 精简轨道名 + 重置倒计时 + 精确百分比 + 进度条）
        struct TrackItem {
            std::string title;
            std::string reset;
            float pct = -1.f;
            std::string fallback;
        };
        std::vector<TrackItem> tracks;
        for (const auto& m : active.metrics) {
            if (tracks.size() >= 3u) break;
            tracks.push_back({wideToUtf8(island::workbench_ui::shortenQuotaLabel(m.label.empty() ? active.name : m.label)),
                              wideToUtf8(m.resetText), m.remaining, wideToUtf8(m.value)});
        }
        if (tracks.empty()) {
            if (active.hourPct >= 0.f) tracks.push_back({"5 小时窗口", wideToUtf8(active.status), active.hourPct, {}});
            if (active.weekPct >= 0.f) tracks.push_back({"每周额度", {}, active.weekPct, {}});
            if (tracks.empty()) {
                tracks.push_back({wideToUtf8(active.name.empty() ? std::wstring(L"额度状态") : active.name),
                                  wideToUtf8(active.status), active.percent, wideToUtf8(active.detail)});
            }
        }
        const size_t n = tracks.size();
        const float areaTop = 48.f, areaH = qh - 62.f;
        const float rowStep = n == 1u ? 56.f : n == 2u ? 45.f : 31.f;
        const float rowH = n == 1u ? 48.f : n == 2u ? 39.f : 28.f;
        const float startY = areaTop + (areaH - (rowStep * static_cast<float>(n - 1u) + rowH)) * 0.5f;
        const float stripX = 206.f, stripW = qw - 224.f;
        for (size_t i = 0; i < n; ++i) {
            const auto& tr = tracks[i];
            const float ry = startY + static_cast<float>(i) * rowStep;
            fillRound(c, {stripX, ry, stripW, rowH}, 8.f, 0x0EFFFFFFu);
            const uint32_t col = quotaColor(tr.pct);
            std::string pctText = tr.fallback.empty() ? "—" : tr.fallback;
            if (tr.pct >= 0.f) {
                char pbuf[24]{};
                std::snprintf(pbuf, sizeof(pbuf), "%.1f%%", std::clamp(tr.pct, 0.f, 100.f));
                pctText = pbuf;
            }
            const float textY = ry + (n == 3u ? 2.f : 5.f);
            drawTextInBox(c, stripX + 10.f, textY, 134.f, 16.f, sc, tr.title, 11.5f, 600, kTextPri);
            if (!tr.reset.empty()) {
                drawTextInBox(c, stripX + 138.f, textY + 1.f, stripW - 196.f, 14.f, sc, tr.reset, 9.5f, 500, kTextSec, TextAlign::Right);
            }
            drawTextInBox(c, stripX + stripW - 56.f, textY, 46.f, 16.f, sc, pctText, 11.5f, 600, col, TextAlign::Right);
            const float barY = ry + rowH - (n == 3u ? 6.5f : 10.f);
            drawBar(c, stripX + 10.f, barY, stripW - 20.f, 4.4f, tr.pct >= 0.f ? (tr.pct / 100.f) : 0.f, col);
        }
    }

    void calendar() const {
        const std::string state = card.calendarOngoing ? "正在进行" : "即将开始";
        drawHeader(c, sc, Icon::Calendar, tone, card.title.empty() ? "未命名日程" : wideToUtf8(card.title),
                   wideToUtf8(card.detail.empty() ? card.calendarRange : card.detail), kCardW - 50.f);
        const std::string value = card.value.empty() ? state : wideToUtf8(card.value);
        drawTextInBox(c, kTextInset, 64.f, 250.f, 46.f, sc, value, 30.f, 600, tone);
        if (!card.value.empty()) drawTextInBox(c, kCardW - 120.f, 70.f, 100.f, 34.f, sc, state, 14.f, 500, kTextSec, TextAlign::Right);
        const auto buttons = ActivityLayout::quotaButtons(kCardW, kCardH);
        pill(buttons[0], card.displayLink.empty() ? "立即同步" : "加入会议", tone, Control::primary);
        pill(buttons[1], "日历设置", 0u, Control::auxiliary);
    }

    void extension() const {
        const bool progress = card.displayProgress >= 0.f || card.displayIndeterminate;
        const std::string percent = card.displayIndeterminate ? "处理中" : formatPct(card.displayProgress * 100.f);
        const bool detailInHeader = card.value.empty() || (card.blocks.empty() && progress);
        const bool link = !card.displayLink.empty();
        const auto agentBrand = card.id.starts_with(L"ai_session:")
            ? QuotaLogos::inferAgentProvider(card.id, card.title)
            : std::wstring_view{};
        drawHeader(c, sc, Icon::Spark, tone, wideToUtf8(card.title), wideToUtf8(detailInHeader ? card.detail : card.value),
                   kCardW - (link ? 110.f : 50.f), agentBrand);
        if (link) drawTextInBox(c, kCardW - 106.f, 14.f, 56.f, 28.f, sc, "打开", 14.f, 600, tone, TextAlign::Right);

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
                    row->add(UiNode::progressBar(6.f, std::clamp(block.value, 0.f, 1.f), tone, 0x33FFFFFFu)
                                 ->setGrow(1.f));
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
            if (box.width > 0.f)
                pill(box, wideToUtf8(card.buttons[i].label), i == 0 ? tone : 0u, extensionButtonControl(i),
                     card.buttons[i].enabled);
        }
    }
};

} // namespace

void adaptBgraForLightShell(RenderedLayer &out) noexcept;

bool renderWorkbench(const Frame &frame, float dpiScale, RenderedLayer &out) {
    if (!workbench_ui::active(frame))
        return false;
    const ScopedFontFamily fontFamily(frame.activity->fontFamily);
    const float sc = std::clamp(dpiScale, .5f, 4.f);
    const auto target = openLayer(out, WorkbenchLayout::widthFor(frame.workbenchView.page),
                                  WorkbenchLayout::heightFor(frame.workbenchView.page), sc);
    if (!target.canvas)
        return false;
    struct Painter {
        SkCanvas &c;
        float sc;
        void round(Box b, float radius, unsigned rgb, float alpha) {
            fillRound(c, b, radius, argbF(alpha, rgbToArgb(rgb)));
        }
        void strokeRound(Box b, float radius, unsigned rgb, float alpha, float stroke = 1.f) {
            const float half = stroke * .5f;
            auto p = fillOf(argbF(alpha, rgbToArgb(rgb)));
            p.setStyle(SkPaint::kStroke_Style);
            p.setStrokeWidth(stroke);
            c.drawRRect(SkRRect::MakeRectXY(
                            SkRect::MakeXYWH(b.left + half, b.top + half, std::max(0.f, b.width - stroke),
                                             std::max(0.f, b.height - stroke)),
                            std::max(0.f, radius - half), std::max(0.f, radius - half)),
                        p);
        }
        void line(float x1, float y1, float x2, float y2, unsigned rgb, float alpha, float stroke) {
            auto p = fillOf(argbF(alpha, rgbToArgb(rgb)));
            p.setStrokeWidth(stroke);
            p.setStrokeCap(SkPaint::kRound_Cap);
            c.drawLine(x1, y1, x2, y2, p);
        }
        void circle(float x, float y, float radius, unsigned rgb, float alpha, float stroke) {
            auto p = fillOf(argbF(alpha, rgbToArgb(rgb)));
            p.setStyle(SkPaint::kStroke_Style);
            p.setStrokeWidth(stroke);
            c.drawCircle(x, y, radius, p);
        }
        bool brandLogo(Box b, std::wstring_view provider) {
            return drawBrandLogoSkia(c, provider, b.left + b.width * .5f, b.top + b.height * .5f,
                                     std::min(b.width, b.height));
        }
        void artwork(Box b, float radius, const std::shared_ptr<const Artwork> &art) {
            c.save();
            c.clipRRect(SkRRect::MakeRectXY(SkRect::MakeXYWH(b.left, b.top, b.width, b.height), radius, radius),
                        true);
            if (auto img = makeArtworkImage(art))
                c.drawImageRect(img, SkRect::MakeXYWH(b.left, b.top, b.width, b.height),
                                SkSamplingOptions(SkFilterMode::kLinear));
            else {
                round(b, radius, 0x25262bu, 1.f);
                workbench_ui::glyph(*this, workbench_ui::Glyph::note, b, 0xb5bbc5u);
            }
            c.restore();
        }
        void triangle(float x1, float y1, float x2, float y2, float x3, float y3, unsigned rgb, float alpha) {
            SkPathBuilder path;
            path.moveTo(x1, y1);
            path.lineTo(x2, y2);
            path.lineTo(x3, y3);
            path.close();
            c.drawPath(path.detach(), fillOf(argbF(alpha, rgbToArgb(rgb))));
        }
        void arc(float x, float y, float radius, float start, float end, unsigned rgb, float alpha,
                 float stroke) {
            constexpr unsigned segments = 12u;
            for (unsigned i = 0; i < segments; ++i) {
                const float a = start + (end - start) * static_cast<float>(i) / static_cast<float>(segments);
                const float b =
                    start + (end - start) * static_cast<float>(i + 1u) / static_cast<float>(segments);
                line(x + radius * std::cos(a), y + radius * std::sin(a), x + radius * std::cos(b),
                     y + radius * std::sin(b), rgb, alpha, stroke);
            }
        }
        void text(Box b, std::wstring_view value, float size, int weight, unsigned rgb, float alpha,
                  bool centered, bool trailing = false) {
            c.save();
            c.clipRect(SkRect::MakeXYWH(b.left, b.top, b.width, b.height));
            const auto align = centered   ? TextAlign::Center
                               : trailing ? TextAlign::Right
                                          : TextAlign::Left;
            drawTextInBox(c, b.left, b.top, b.width, b.height, sc, wideToUtf8(value), size, weight,
                          argbF(alpha, rgbToArgb(rgb)), align);
            c.restore();
        }
        void editText(Box b, std::wstring_view value, unsigned first, unsigned last, bool caret, unsigned rgb,
                      unsigned accent) {
            const size_t start = std::min<size_t>(first, value.size()),
                         end = std::min<size_t>(last, value.size());
            const auto measure = [&](size_t offset) {
                return measureLabel(wideToUtf8(value.substr(0, offset)), 12.f, 500);
            };
            const float x1 = measure(start), x2 = measure(end), total = measure(value.size());
            const float scroll =
                std::clamp(x2 - b.width + WorkbenchLayout::editorScrollInset, 0.f,
                           std::max(0.f, total - b.width + WorkbenchLayout::editorScrollInset));
            c.save();
            c.clipRect(SkRect::MakeXYWH(b.left, b.top, b.width, b.height));
            if (start != end)
                round({b.left + std::min(x1, x2) - scroll,
                       b.top + (b.height - WorkbenchLayout::editorCaretHeight) * .5f, std::abs(x2 - x1),
                       WorkbenchLayout::editorCaretHeight},
                      2.f, accent, .3f);
            drawTextInBox(c, b.left - scroll, b.top, std::max(4096.f, total + 20.f), b.height, sc,
                          wideToUtf8(value), 12.f, 500, rgbToArgb(rgb));
            if (caret && start == end)
                round({b.left + x2 - scroll, b.top + (b.height - WorkbenchLayout::editorCaretHeight) * .5f,
                       WorkbenchLayout::editorCaretWidth, WorkbenchLayout::editorCaretHeight},
                      .5f, accent, 1.f);
            c.restore();
        }
    } painter{*target.canvas, sc};
    workbench_ui::paint(frame, painter);
    return true;
}

uint64_t hashExpandedActivity(const Frame &frame, unsigned tintRgb, float dpiScale) noexcept {
    Hasher h;
    if (!frame.activity)
        return 0;
    const auto &card = *frame.activity;
    h.i32(static_cast<int32_t>(card.card));
    h.u64(tintRgb);
    h.f32(dpiScale);
    h.i32(static_cast<int32_t>(frame.hover));
    h.i32(static_cast<int32_t>(frame.pressed));
    h.i32(frame.todoScroll);
    h.i32(frame.todoHoverRow);
    h.wstr(card.id);
    h.wstr(card.fontFamily);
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
    h.u64(card.quotaFocus);
    for (const auto& q : card.quotaRows) {
        h.wstr(q.provider); h.wstr(q.name); h.wstr(q.plan); h.wstr(q.status); h.wstr(q.detail);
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
    const ScopedFontFamily fontFamily(frame.activity->fontFamily);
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
    h.wstr(card.fontFamily);
    h.f32(dpiScale);
    h.i32(frame.workbenchEntry.width > 0.f && frame.workbenchEntry.height > 0.f);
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
    const ScopedFontFamily fontFamily(card.fontFamily);
    const bool thin = card.persistent.stripStyle == persistent::StripStyle::Inline;
    outDipH = thin ? 34.f : 42.f;
    outDipW = WorkbenchLayout::stripWidth(frame.stripTiles,frame.workbenchEntry.width > 0.f && frame.workbenchEntry.height > 0.f);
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
            static constexpr const char* kWeekdays[7] = {"周日", "周一", "周二", "周三", "周四", "周五", "周六"};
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
            rates(tile, "读", card.residentDiskReadKbps, kTextSec, "写", card.residentDiskWriteKbps, kTextSec);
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
