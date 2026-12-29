#include "yoga_skia_ui.h"
#include "skia_text_fallback_core.h"

#include <yoga/Yoga.h>

#pragma warning(push, 0)
#include "include/core/SkBitmap.h"
#include "include/core/SkBlurTypes.h"
#include "include/core/SkCanvas.h"
#include "include/core/SkColor.h"
#include "include/core/SkColorFilter.h"
#include "include/core/SkData.h"
#include "include/core/SkFont.h"
#include "include/core/SkFontMetrics.h"
#include "include/core/SkFontArguments.h"
#include "include/core/SkFontMgr.h"
#include "include/core/SkFontStyle.h"
#include "include/core/SkImage.h"
#include "include/core/SkImageInfo.h"
#include "include/core/SkMaskFilter.h"
#include "include/core/SkPaint.h"
#include "include/core/SkPath.h"
#include "include/core/SkPathBuilder.h"
#include "include/core/SkRRect.h"
#include "include/core/SkRect.h"
#include "include/core/SkShader.h"
#include "include/core/SkSurface.h"
#include "include/core/SkTextBlob.h"
#include "include/core/SkTypeface.h"
#include "include/effects/SkGradient.h"
#include "include/ports/SkTypeface_win.h"
#pragma warning(pop)

#include <windows.h>

#include <algorithm>
#include <array>
#include <atomic>
#include <cmath>
#include <cstring>
#include <filesystem>
#include <mutex>
#include <unordered_map>

namespace island::skia_ui {
namespace {

constexpr float kPi = 3.14159265358979323846f;

std::wstring moduleDirectory() {
    wchar_t path[MAX_PATH]{};
    HMODULE hm = nullptr;
    if (GetModuleHandleExW(
            GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
            reinterpret_cast<LPCWSTR>(&moduleDirectory), &hm) && hm) {
        if (GetModuleFileNameW(hm, path, MAX_PATH) > 0) {
            std::filesystem::path p(path);
            return p.parent_path().wstring();
        }
    }
    if (GetModuleFileNameW(nullptr, path, MAX_PATH) > 0) {
        std::filesystem::path p(path);
        return p.parent_path().wstring();
    }
    return {};
}

struct FallbackCacheKey {
    int weight = 400;
    bool preferCjk = false;
    bool serif = false;
    SkUnichar cp = 0;

    bool operator==(const FallbackCacheKey&) const noexcept = default;
};

struct FallbackCacheKeyHash {
    std::size_t operator()(const FallbackCacheKey& k) const noexcept {
        std::size_t h = skia_text::FontFaceCacheKeyHash{}(skia_text::FontFaceCacheKey{k.weight, k.preferCjk, k.serif});
        h ^= static_cast<std::size_t>(k.cp) + 0x9e3779b9u + (h << 6) + (h >> 2);
        return h;
    }
};

struct FontCache {
    std::mutex mu;
    sk_sp<SkFontMgr> mgr;
    std::unordered_map<int, sk_sp<SkTypeface>> latinFaces;
    std::unordered_map<int, sk_sp<SkTypeface>> cjkFaces;
    std::unordered_map<skia_text::FontFaceCacheKey, sk_sp<SkTypeface>, skia_text::FontFaceCacheKeyHash> serifFaces;
    std::unordered_map<FallbackCacheKey, sk_sp<SkTypeface>, FallbackCacheKeyHash> fallbackFaces;
    bool initialized = false;

    static int normalizeWeight(int w) noexcept {
        return skia_text::normalizeFontWeight(w);
    }

    void ensureInitLocked() {
        if (initialized) return;
        initialized = true;
        mgr = SkFontMgr_New_DirectWrite();
        if (!mgr) return;

        // 优先加载点屿随包 GoogleSansFlex（数字与拉丁字形媲美 SF Pro）
        const std::filesystem::path baseDir = moduleDirectory();
        const std::pair<int, const wchar_t*> bundledLatin[] = {
            {400, L"Assets\\Fonts\\GoogleSansFlex-Regular.ttf"},
            {500, L"Assets\\Fonts\\GoogleSansFlex-Medium.ttf"},
            {600, L"Assets\\Fonts\\GoogleSansFlex-SemiBold.ttf"},
            {700, L"Assets\\Fonts\\GoogleSansFlex-Bold.ttf"},
        };
        for (const auto& [wt, rel] : bundledLatin) {
            const auto full = baseDir / rel;
            std::error_code ec;
            if (std::filesystem::is_regular_file(full, ec)) {
                const std::string utf8Path = wideToUtf8(full.wstring());
                if (auto tf = mgr->makeFromFile(utf8Path.c_str())) {
                    latinFaces[wt] = std::move(tf);
                }
            }
        }
        // 随包 NotoSansSC 是可变字体，默认实例字重为 100，必须按字重逐一派生
        const auto notoSc = baseDir / L"Assets\\Fonts\\NotoSansSC.ttf";
        std::error_code ec;
        if (std::filesystem::is_regular_file(notoSc, ec)) {
            if (auto tf = mgr->makeFromFile(wideToUtf8(notoSc.wstring()).c_str())) {
                for (const int wt : {300, 400, 500, 600, 700}) {
                    const SkFontArguments::VariationPosition::Coordinate axis{
                        SkSetFourByteTag('w', 'g', 'h', 't'), static_cast<float>(wt)};
                    SkFontArguments args;
                    args.setVariationDesignPosition({&axis, 1});
                    if (auto face = tf->makeClone(args)) cjkFaces[wt] = std::move(face);
                }
                // 随包拉丁字体没有细体，大号温度数字借用同一字体的细体
                if (auto light = cjkFaces.find(300); light != cjkFaces.end()) latinFaces[300] = light->second;
            }
        }
    }

    sk_sp<SkTypeface> getFaceLocked(int weight, bool preferCjk, bool serif) {
        ensureInitLocked();
        if (!mgr) return nullptr;
        const int w = normalizeWeight(weight);
        if (serif) {
            const skia_text::FontFaceCacheKey key{w, preferCjk, true};
            if (auto it = serifFaces.find(key); it != serifFaces.end()) return it->second;
            SkFontStyle st(w, SkFontStyle::kNormal_Width, SkFontStyle::kUpright_Slant);
            auto tf = mgr->matchFamilyStyle(preferCjk ? "NSimSun" : "Georgia", st);
            if (!tf) tf = mgr->matchFamilyStyle("Microsoft YaHei UI", st);
            serifFaces[key] = tf;
            return tf;
        }
        if (preferCjk) {
            if (auto it = cjkFaces.find(w); it != cjkFaces.end()) return it->second;
            SkFontStyle st(w, SkFontStyle::kNormal_Width, SkFontStyle::kUpright_Slant);
            auto tf = mgr->matchFamilyStyle("Microsoft YaHei UI", st);
            if (!tf) tf = mgr->matchFamilyStyle("Segoe UI", st);
            cjkFaces[w] = tf;
            return tf;
        }
        if (auto it = latinFaces.find(w); it != latinFaces.end()) return it->second;
        SkFontStyle st(w, SkFontStyle::kNormal_Width, SkFontStyle::kUpright_Slant);
        auto tf = mgr->matchFamilyStyle("Segoe UI Variable Display", st);
        if (!tf) tf = mgr->matchFamilyStyle("Segoe UI", st);
        if (!tf) tf = mgr->matchFamilyStyle("Microsoft YaHei UI", st);
        latinFaces[w] = tf;
        return tf;
    }

    sk_sp<SkTypeface> getFace(int weight, bool preferCjk, bool serif) {
        std::lock_guard lk(mu);
        return getFaceLocked(weight, preferCjk, serif);
    }

    /// 当主字体缺失指定码点字形（unicharToGlyph == 0）时，按随包次字体 -> 系统 DirectWrite 回退链解析并缓存。
    sk_sp<SkTypeface> resolveFallbackFace(int weight, bool preferCjk, bool serif, SkUnichar cp) {
        std::lock_guard lk(mu);
        ensureInitLocked();
        if (!mgr) return nullptr;
        const int w = normalizeWeight(weight);
        sk_sp<SkTypeface> primary = getFaceLocked(w, preferCjk, serif);
        if (primary && primary->unicharToGlyph(cp) != 0) {
            return primary;
        }
        // 先尝试另一随包字体（GoogleSansFlex <-> NotoSansSC），避免不必要的系统字体查询
        if (auto secondary = getFaceLocked(w, !preferCjk, serif); secondary && secondary->unicharToGlyph(cp) != 0) {
            return secondary;
        }
        const FallbackCacheKey key{w, preferCjk, serif, cp};
        if (auto it = fallbackFaces.find(key); it != fallbackFaces.end()) {
            return it->second ? it->second : primary;
        }
        SkFontStyle st(w, SkFontStyle::kNormal_Width, SkFontStyle::kUpright_Slant);
        sk_sp<SkTypeface> matched = mgr->matchFamilyStyleCharacter(nullptr, st, nullptr, 0, cp);
        if (!matched) {
            matched = primary;
        }
        if (fallbackFaces.size() >= 4096u) {
            fallbackFaces.clear();
        }
        fallbackFaces.emplace(key, matched);
        return matched;
    }

    void reset() noexcept {
        std::lock_guard lk(mu);
        fallbackFaces.clear();
        serifFaces.clear();
        cjkFaces.clear();
        latinFaces.clear();
        mgr.reset();
        initialized = false;
    }
};

// 使用不朽堆单例避免进程退出期 atexit / DllMain(DLL_PROCESS_DETACH) 在 COM 反初始化后析构 DirectWrite COM 对象；
// 正常退出时由宿主在 OleUninitialize() 之前通过 shutdownFontCache() 主动释放。
std::atomic<FontCache*>& fontCacheSlot() noexcept {
    static std::atomic<FontCache*> slot{nullptr};
    return slot;
}

FontCache& fontCache() {
    auto& slot = fontCacheSlot();
    FontCache* ptr = slot.load(std::memory_order_acquire);
    if (!ptr) {
        static std::mutex initMu;
        std::lock_guard lk(initMu);
        ptr = slot.load(std::memory_order_relaxed);
        if (!ptr) {
            ptr = new FontCache();
            slot.store(ptr, std::memory_order_release);
        }
    }
    return *ptr;
}

SkFont configureFont(sk_sp<SkTypeface> tf, float size) {
    SkFont font(std::move(tf), size);
    font.setSubpixel(true);
    font.setEdging(SkFont::Edging::kSubpixelAntiAlias);
    font.setHinting(SkFontHinting::kSlight);
    return font;
}

SkFont makeFont(float size, int weight, std::string_view text, bool serif) {
    const bool cjk = skia_text::hasNonAscii(text);
    return configureFont(fontCache().getFace(weight, cjk, serif), size);
}

skia_text::TabularMetrics computeTabularMetricsForFont(const SkFont& font) {
    std::array<float, 10> widths{};
    for (int d = 0; d < 10; ++d) {
        const char ch = static_cast<char>('0' + d);
        widths[static_cast<std::size_t>(d)] = font.measureText(&ch, 1, SkTextEncoding::kUTF8);
    }
    return skia_text::computeTabularMetrics(widths);
}

/// 使用多字体字形回退与可选等宽数字（tabularNums）精确测量单行 UTF-8 文本宽度。
float measureRichText(std::string_view text, float size, int weight, bool serif, bool tabularNums) {
    if (text.empty()) return 0.f;
    const std::string clean = skia_text::sanitizeUtf8(text);
    const bool preferCjk = skia_text::hasNonAscii(clean);
    const SkFont primary = configureFont(fontCache().getFace(weight, preferCjk, serif), size);
    const skia_text::TabularMetrics tabMetrics = tabularNums ? computeTabularMetricsForFont(primary) : skia_text::TabularMetrics{};

    return skia_text::measureUtf8Width(
        clean, tabularNums, tabMetrics,
        [&](char32_t cp, std::string_view cpBytes) -> float {
            const auto uni = static_cast<SkUnichar>(cp);
            if (primary.unicharToGlyph(uni) != 0) {
                return primary.measureText(cpBytes.data(), cpBytes.size(), SkTextEncoding::kUTF8);
            }
            const SkFont fb = configureFont(fontCache().resolveFallbackFace(weight, preferCjk, serif, uni), size);
            return fb.measureText(cpBytes.data(), cpBytes.size(), SkTextEncoding::kUTF8);
        });
}

/// 使用多字体字形回退、SkTextBlobBuilder 与 tabularNums 等宽数字定位绘制单行 UTF-8 文本。
void drawRichText(
    SkCanvas& canvas,
    std::string_view text,
    float x,
    float baselineY,
    float size,
    int weight,
    bool serif,
    bool tabularNums,
    const SkPaint& paint) {
    if (text.empty()) return;
    const std::string clean = skia_text::sanitizeUtf8(text);
    const bool preferCjk = skia_text::hasNonAscii(clean);
    sk_sp<SkTypeface> primaryTf = fontCache().getFace(weight, preferCjk, serif);
    const SkFont primaryFont = configureFont(primaryTf, size);
    const skia_text::TabularMetrics tabMetrics = tabularNums ? computeTabularMetricsForFont(primaryFont) : skia_text::TabularMetrics{};

    // 字体槽位表：0 固定为主字体，后续为按需命中的系统/次字体回退槽位
    std::vector<SkFont> slotFonts;
    slotFonts.push_back(primaryFont);

    auto resolveSlot = [&](char32_t cp) -> std::uint32_t {
        const auto uni = static_cast<SkUnichar>(cp);
        if (primaryFont.unicharToGlyph(uni) != 0) {
            return 0u;
        }
        sk_sp<SkTypeface> fbTf = fontCache().resolveFallbackFace(weight, preferCjk, serif, uni);
        if (!fbTf || (primaryTf && fbTf->uniqueID() == primaryTf->uniqueID())) {
            return 0u;
        }
        for (std::size_t i = 1; i < slotFonts.size(); ++i) {
            if (slotFonts[i].getTypeface() && slotFonts[i].getTypeface()->uniqueID() == fbTf->uniqueID()) {
                return static_cast<std::uint32_t>(i);
            }
        }
        slotFonts.push_back(configureFont(std::move(fbTf), size));
        return static_cast<std::uint32_t>(slotFonts.size() - 1u);
    };

    const auto runs = skia_text::segmentTextRuns(clean, resolveSlot);
    if (runs.empty()) return;

    SkTextBlobBuilder builder;
    float cursorX = 0.f;
    std::vector<SkGlyphID> glyphs;
    std::vector<SkScalar> positions;

    for (const auto& run : runs) {
        const SkFont& runFont = slotFonts[run.fontSlot];
        glyphs.clear();
        positions.clear();

        std::size_t pos = run.byteOffset;
        const std::size_t end = run.byteOffset + run.byteLength;
        while (pos < end) {
            const auto dec = skia_text::decodeUtf8At(clean, pos);
            if (dec.byteLength == 0u) break;
            const std::size_t step = std::min(dec.byteLength, end - pos);
            const SkGlyphID gid = runFont.unicharToGlyph(static_cast<SkUnichar>(dec.codepoint));
            if (tabularNums && skia_text::isAsciiDigit(dec.codepoint) && tabMetrics.digitSlotWidth > 0.f) {
                const int d = static_cast<int>(dec.codepoint - U'0');
                glyphs.push_back(gid);
                positions.push_back(cursorX + skia_text::tabularDigitOffsetX(tabMetrics, d));
                cursorX += tabMetrics.digitSlotWidth;
            } else {
                const float adv = runFont.measureText(clean.data() + pos, step, SkTextEncoding::kUTF8);
                glyphs.push_back(gid);
                positions.push_back(cursorX);
                cursorX += adv;
            }
            pos += step;
        }

        if (!glyphs.empty()) {
            const auto& buf = builder.allocRunPosH(runFont, static_cast<int>(glyphs.size()), 0.f);
            std::memcpy(buf.glyphs, glyphs.data(), glyphs.size() * sizeof(SkGlyphID));
            std::memcpy(buf.pos, positions.data(), positions.size() * sizeof(SkScalar));
        }
    }

    if (auto blob = builder.make()) {
        canvas.drawTextBlob(blob, x, baselineY, paint);
    }
}

// 多行换行切分（基于多字体回退宽度测量，兼容中英文、Emoji 与显式 '\n'）
std::vector<std::string> wrapLines(std::string_view text, float maxW, int maxLines, float size, int weight, bool serif, bool tabularNums) {
    return skia_text::wrapUtf8Lines(text, maxW, maxLines, [&](std::string_view sv) {
        return measureRichText(sv, size, weight, serif, tabularNums);
    });
}

// 构造苹果连续曲率超椭圆（Continuous Corner Squircle）路径
SkPath makeSquirclePath(float x, float y, float w, float h, float r) {
    const float maxR = std::min(w, h) * 0.5f;
    const float rad = std::clamp(r, 0.f, maxR);
    if (rad <= 0.5f) {
        return SkPath::Rect(SkRect::MakeXYWH(x, y, w, h));
    }
    // 苹果连续曲率拉长角控点：平滑度显著高于普通四分之一圆弧
    const float k = std::min(rad * 1.28f, maxR);
    const float c = rad * 0.44f;
    SkPathBuilder pb;
    pb.moveTo(x + k, y);
    pb.lineTo(x + w - k, y);
    pb.cubicTo(x + w - c, y, x + w, y + c, x + w, y + k);
    pb.lineTo(x + w, y + h - k);
    pb.cubicTo(x + w, y + h - c, x + w - c, y + h, x + w - k, y + h);
    pb.lineTo(x + k, y + h);
    pb.cubicTo(x + c, y + h, x, y + h - c, x, y + h - k);
    pb.lineTo(x, y + k);
    pb.cubicTo(x, y + c, x + c, y, x + k, y);
    pb.close();
    return pb.detach();
}

sk_sp<SkImage> makeImageFromBgra(const desktop_glass::BgraImage& img) {
    if (!img.valid()) return nullptr;
    SkImageInfo info = SkImageInfo::Make(
        static_cast<int>(img.width),
        static_cast<int>(img.height),
        kBGRA_8888_SkColorType,
        kPremul_SkAlphaType);
    auto data = SkData::MakeWithCopy(img.pixels.data(), img.pixels.size());
    return SkImages::RasterFromData(info, std::move(data), static_cast<size_t>(img.width) * 4u);
}

void paintShell(SkCanvas& canvas, float dipW, float dipH, float dpiScale, const ShellStyle& shell) {
    if (shell.frameless) return;
    const float alpha = std::clamp(shell.opacity, 0.08f, 1.0f);
    if (desktop_glass::materialNeedsBackdrop(shell.material)) {
        const auto pxW = static_cast<uint32_t>(std::max(1L, std::lround(dipW * dpiScale)));
        const auto pxH = static_cast<uint32_t>(std::max(1L, std::lround(dipH * dpiScale)));
        desktop_glass::BgraImage fallback;
        const desktop_glass::BgraImage* source = shell.backdrop;
        if (!source || !source->valid()) {
            fallback = desktop_glass::makeSyntheticPreviewBackdrop(pxW, pxH, shell.darkSurface);
            source = &fallback;
        }
        const auto glass = desktop_glass::synthesizeGlassBackdrop(
            *source, shell.material, shell.glassParams, shell.monet,
            shell.cornerRadius * static_cast<float>(source->width) / dipW, alpha,
            static_cast<float>(source->width) / dipW, shell.darkSurface);
        if (auto image = makeImageFromBgra(glass.image)) {
            canvas.drawImageRect(image, SkRect::MakeWH(dipW, dipH), SkSamplingOptions(SkFilterMode::kLinear));
        }
        return;
    }

    const SkPath squircle = makeSquirclePath(1.f, 1.f, dipW - 2.f, dipH - 2.f, shell.cornerRadius);
    canvas.save();
    canvas.clipPath(squircle, true);
    {
        // 彩色动态卡 / 纯黑曜石 / 纯白极简
        SkPaint bgPaint;
        bgPaint.setAntiAlias(true);
        if (shell.solidBgTop != shell.solidBgBot) {
            SkColor4f cols[2] = {
                SkColor4f::FromColor(argbF(alpha, shell.solidBgTop)),
                SkColor4f::FromColor(argbF(alpha, shell.solidBgBot)),
            };
            SkPoint pts[2] = {{0.f, 0.f}, {dipW * 0.35f, dipH}};
            bgPaint.setShader(SkShaders::LinearGradient(pts, {{cols, {}, SkTileMode::kClamp}, {}}));
        } else {
            bgPaint.setColor(argbF(alpha, shell.solidBgTop));
        }
        canvas.drawPath(squircle, bgPaint);

        // 彩色动态卡顶部柔和环境天光
        if (shell.material == desktop_glass::WidgetMaterialKind::ColorCard) {
            SkColor4f sheenCols[2] = {
                SkColor4f::FromColor(argbF(0.14f * alpha, 0xFFFFFFu)),
                SkColor4f::FromColor(0x00FFFFFFu),
            };
            SkPoint pts[2] = {{0.f, 0.f}, {0.f, dipH * 0.55f}};
            SkPaint sheen;
            sheen.setAntiAlias(true);
            sheen.setShader(SkShaders::LinearGradient(pts, {{sheenCols, {}, SkTileMode::kClamp}, {}}));
            canvas.drawRect(SkRect::MakeWH(dipW, dipH * 0.55f), sheen);
        }
    }

    canvas.restore();

    // 实色材质的 1px 发丝边
    if (shell.glassParams.borderEnabled) {
        SkPaint rim;
        rim.setAntiAlias(true);
        rim.setStyle(SkPaint::kStroke_Style);
        rim.setStrokeWidth(1.0f);
        SkColor4f rimCols[2] = {
            SkColor4f::FromColor(shell.darkSurface ? argbF(0.18f * alpha, 0xFFFFFFu) : argbF(0.12f * alpha, 0x000000u)),
            SkColor4f::FromColor(shell.darkSurface ? argbF(0.06f * alpha, 0xFFFFFFu) : argbF(0.06f * alpha, 0x000000u)),
        };
        SkPoint pts[2] = {{0.f, 0.f}, {0.f, dipH}};
        rim.setShader(SkShaders::LinearGradient(pts, {{rimCols, {}, SkTileMode::kClamp}, {}}));
        canvas.drawPath(squircle, rim);
    }
}

YGJustify toYgJustify(Justify j) noexcept {
    switch (j) {
    case Justify::Start: return YGJustifyFlexStart;
    case Justify::Center: return YGJustifyCenter;
    case Justify::End: return YGJustifyFlexEnd;
    case Justify::SpaceBetween: return YGJustifySpaceBetween;
    case Justify::SpaceAround: return YGJustifySpaceAround;
    case Justify::SpaceEvenly: return YGJustifySpaceEvenly;
    }
    return YGJustifyFlexStart;
}

YGAlign toYgAlign(Align a) noexcept {
    switch (a) {
    case Align::Stretch: return YGAlignStretch;
    case Align::Start: return YGAlignFlexStart;
    case Align::Center: return YGAlignCenter;
    case Align::End: return YGAlignFlexEnd;
    }
    return YGAlignStretch;
}

YGSize measureTextNode(YGNodeConstRef ygNode, float width, YGMeasureMode widthMode,
                       float /*height*/, YGMeasureMode /*heightMode*/) {
    const auto* node = static_cast<const UiNode*>(YGNodeGetContext(ygNode));
    if (!node) return {0.f, 0.f};
    const float lineH = std::ceil(node->fontSize * node->lineHeightScale);
    if (node->text.empty()) return {0.f, lineH};

    const float availW = (widthMode == YGMeasureModeUndefined || width <= 0.f) ? 4096.f : width;
    if (node->maxLines == 1) {
        const float rawW = measureRichText(node->text, node->fontSize, node->fontWeight, node->serif, node->tabularNums);
        const float finalW = (widthMode == YGMeasureModeExactly) ? width : std::min(rawW, availW);
        return {std::ceil(finalW), lineH};
    }
    const auto lines = wrapLines(node->text, availW, node->maxLines, node->fontSize, node->fontWeight, node->serif, node->tabularNums);
    float maxLineW = 0.f;
    for (const auto& l : lines) {
        maxLineW = std::max(maxLineW, measureRichText(l, node->fontSize, node->fontWeight, node->serif, node->tabularNums));
    }
    const float finalW = (widthMode == YGMeasureModeExactly) ? width : std::min(maxLineW, availW);
    const float totalH = std::max(lineH, static_cast<float>(lines.size()) * lineH);
    return {std::ceil(finalW), std::ceil(totalH)};
}

struct YgTreeHolder {
    std::vector<YGNodeRef> allNodes;
    ~YgTreeHolder() {
        for (YGNodeRef n : allNodes) YGNodeFree(n);
    }

    YGNodeRef build(UiNode& node) {
        YGNodeRef yg = YGNodeNew();
        allNodes.push_back(yg);
        YGNodeSetContext(yg, &node);

        switch (node.kind) {
        case UiNode::Kind::Column: YGNodeStyleSetFlexDirection(yg, YGFlexDirectionColumn); break;
        case UiNode::Kind::Row: YGNodeStyleSetFlexDirection(yg, YGFlexDirectionRow); break;
        default: YGNodeStyleSetFlexDirection(yg, YGFlexDirectionColumn); break;
        }
        if (node.width >= 0.f) YGNodeStyleSetWidth(yg, node.width);
        else if (node.widthPct > 0.f) YGNodeStyleSetWidthPercent(yg, node.widthPct);
        if (node.height >= 0.f) YGNodeStyleSetHeight(yg, node.height);
        else if (node.heightPct > 0.f) YGNodeStyleSetHeightPercent(yg, node.heightPct);
        if (node.minWidth >= 0.f) YGNodeStyleSetMinWidth(yg, node.minWidth);
        if (node.minHeight >= 0.f) YGNodeStyleSetMinHeight(yg, node.minHeight);
        if (node.flexGrow != 0.f) YGNodeStyleSetFlexGrow(yg, node.flexGrow);
        YGNodeStyleSetFlexShrink(yg, node.flexShrink);

        if (node.padL != 0.f) YGNodeStyleSetPadding(yg, YGEdgeLeft, node.padL);
        if (node.padT != 0.f) YGNodeStyleSetPadding(yg, YGEdgeTop, node.padT);
        if (node.padR != 0.f) YGNodeStyleSetPadding(yg, YGEdgeRight, node.padR);
        if (node.padB != 0.f) YGNodeStyleSetPadding(yg, YGEdgeBottom, node.padB);
        if (node.marginL != 0.f) YGNodeStyleSetMargin(yg, YGEdgeLeft, node.marginL);
        if (node.marginT != 0.f) YGNodeStyleSetMargin(yg, YGEdgeTop, node.marginT);
        if (node.marginR != 0.f) YGNodeStyleSetMargin(yg, YGEdgeRight, node.marginR);
        if (node.marginB != 0.f) YGNodeStyleSetMargin(yg, YGEdgeBottom, node.marginB);
        if (node.gap != 0.f) YGNodeStyleSetGap(yg, YGGutterAll, node.gap);

        YGNodeStyleSetJustifyContent(yg, toYgJustify(node.justify));
        YGNodeStyleSetAlignItems(yg, toYgAlign(node.align));
        if (node.hasAlignSelf) YGNodeStyleSetAlignSelf(yg, toYgAlign(node.alignSelf));

        if (node.kind == UiNode::Kind::Text) {
            YGNodeSetMeasureFunc(yg, &measureTextNode);
        }
        size_t insertIdx = 0;
        for (size_t i = 0; i < node.children.size(); ++i) {
            if (!node.children[i]) continue;
            YGNodeRef childYg = build(*node.children[i]);
            YGNodeInsertChild(yg, childYg, insertIdx++);
        }
        return yg;
    }
};

void paintNodeRecursive(SkCanvas& canvas, YGNodeRef yg, UiNode& node, float parentX, float parentY, const ShellStyle& shell, std::vector<HitBox>* outHits) {
    const float x = parentX + YGNodeLayoutGetLeft(yg);
    const float y = parentY + YGNodeLayoutGetTop(yg);
    const float w = YGNodeLayoutGetWidth(yg);
    const float h = YGNodeLayoutGetHeight(yg);
    node.layoutX = x;
    node.layoutY = y;
    node.layoutW = w;
    node.layoutH = h;

    if (!node.hitTag.empty() && outHits && w > 0.f && h > 0.f) {
        outHits->push_back(HitBox{node.hitTag, x, y, w, h});
    }

    const SkRect rect = SkRect::MakeXYWH(x, y, w, h);
    const float rr = std::min(node.radius, std::min(w, h) * 0.5f);

    if (node.bgArgb != 0u || node.bgGradEndArgb != 0u) {
        SkPaint p;
        p.setAntiAlias(true);
        if (node.bgGradEndArgb != 0u) {
            SkColor4f cols[2] = {SkColor4f::FromColor(node.bgArgb), SkColor4f::FromColor(node.bgGradEndArgb)};
            SkPoint pts[2] = {{x, y}, {x, y + h}};
            p.setShader(SkShaders::LinearGradient(pts, {{cols, {}, SkTileMode::kClamp}, {}}));
        } else {
            p.setColor(node.bgArgb);
        }
        if (rr > 0.5f) {
            canvas.drawRRect(SkRRect::MakeRectXY(rect, rr, rr), p);
        } else {
            canvas.drawRect(rect, p);
        }
    }

    if (node.borderArgb != 0u && node.borderWidth > 0.f) {
        SkPaint bp;
        bp.setAntiAlias(true);
        bp.setStyle(SkPaint::kStroke_Style);
        bp.setStrokeWidth(node.borderWidth);
        bp.setColor(node.borderArgb);
        const SkRect inset = rect.makeInset(node.borderWidth * 0.5f, node.borderWidth * 0.5f);
        if (rr > 0.5f) {
            canvas.drawRRect(SkRRect::MakeRectXY(inset, std::max(0.f, rr - node.borderWidth * 0.5f), std::max(0.f, rr - node.borderWidth * 0.5f)), bp);
        } else {
            canvas.drawRect(inset, bp);
        }
    }

    switch (node.kind) {
    case UiNode::Kind::Divider: {
        SkPaint dp;
        dp.setAntiAlias(true);
        dp.setColor(node.bgArgb ? node.bgArgb : 0x1AFFFFFFu);
        canvas.drawRect(rect, dp);
        break;
    }
    case UiNode::Kind::Text: {
        if (!node.text.empty() && w > 1.f && h > 1.f) {
            const SkFont font = makeFont(node.fontSize, node.fontWeight, node.text, node.serif);
            SkFontMetrics fm{};
            font.getMetrics(&fm);
            const float lineH = std::ceil(node.fontSize * node.lineHeightScale);
            const auto lines = wrapLines(node.text, w, node.maxLines, node.fontSize, node.fontWeight, node.serif, node.tabularNums);
            SkPaint tp;
            tp.setAntiAlias(true);
            tp.setColor(node.textArgb);
            const float baselineOffset = (lineH - (fm.fDescent - fm.fAscent)) * 0.5f - fm.fAscent;
            for (size_t i = 0; i < lines.size(); ++i) {
                const auto& line = lines[i];
                if (line.empty()) continue;
                const float tw = measureRichText(line, node.fontSize, node.fontWeight, node.serif, node.tabularNums);
                float tx = x;
                if (node.textAlign == TextAlign::Center) tx = x + (w - tw) * 0.5f;
                else if (node.textAlign == TextAlign::Right) tx = x + w - tw;
                const float ty = y + static_cast<float>(i) * lineH + baselineOffset;
                drawRichText(canvas, line, tx, ty, node.fontSize, node.fontWeight, node.serif, node.tabularNums, tp);
            }
        }
        break;
    }
    case UiNode::Kind::Ring: {
        const float dia = std::min(w, h);
        if (dia > 4.f) {
            const float cx = x + w * 0.5f;
            const float cy = y + h * 0.5f;
            const float rad = std::max(2.f, (dia - node.ringStroke) * 0.5f);
            SkPaint trackP;
            trackP.setAntiAlias(true);
            trackP.setStyle(SkPaint::kStroke_Style);
            trackP.setStrokeWidth(node.ringStroke);
            trackP.setColor(node.trackArgb);
            canvas.drawCircle(cx, cy, rad, trackP);

            const float frac = std::clamp(node.progress, 0.f, 1.f);
            if (frac > 0.002f) {
                SkPaint fgP;
                fgP.setAntiAlias(true);
                fgP.setStyle(SkPaint::kStroke_Style);
                fgP.setStrokeCap(SkPaint::kRound_Cap);
                fgP.setStrokeWidth(node.ringStroke);
                fgP.setColor(node.fgArgb);
                const SkRect arcRect = SkRect::MakeXYWH(cx - rad, cy - rad, rad * 2.f, rad * 2.f);
                canvas.drawArc(arcRect, -90.f, 360.f * frac, false, fgP);
            }
            if (!node.ringCenterText.empty()) {
                const SkFont f = makeFont(node.ringCenterFontSize, 700, node.ringCenterText, false);
                SkFontMetrics fm{};
                f.getMetrics(&fm);
                const float tw = measureRichText(node.ringCenterText, node.ringCenterFontSize, 700, false, node.tabularNums);
                SkPaint cp;
                cp.setAntiAlias(true);
                cp.setColor(node.ringCenterArgb);
                drawRichText(
                    canvas, node.ringCenterText,
                    cx - tw * 0.5f, cy - (fm.fAscent + fm.fDescent) * 0.5f,
                    node.ringCenterFontSize, 700, false, node.tabularNums, cp);
            }
        }
        break;
    }
    case UiNode::Kind::ProgressBar: {
        const float barR = h * 0.5f;
        SkPaint tp;
        tp.setAntiAlias(true);
        tp.setColor(node.trackArgb);
        canvas.drawRRect(SkRRect::MakeRectXY(rect, barR, barR), tp);
        const float frac = std::clamp(node.progress, 0.f, 1.f);
        if (frac > 0.002f) {
            const float fw = std::max(h, w * frac);
            SkPaint fp;
            fp.setAntiAlias(true);
            fp.setColor(node.fgArgb);
            canvas.drawRRect(SkRRect::MakeRectXY(SkRect::MakeXYWH(x, y, std::min(w, fw), h), barR, barR), fp);
        }
        break;
    }
    case UiNode::Kind::Sparkline: {
        // 双曲线共用同一纵轴量程，确保上下行速率比例真实分层、不重叠粘连
        float sharedMaxV = 0.01f;
        for (float v : node.series) sharedMaxV = std::max(sharedMaxV, v);
        for (float v : node.series2) sharedMaxV = std::max(sharedMaxV, v);

        auto drawSeries = [&](const std::vector<float>& vals, uint32_t col, float fillAlpha, float strokeW) {
            if (vals.size() < 2 || w < 8.f || h < 8.f) return;
            SkPathBuilder linePb;
            SkPathBuilder areaPb;
            const float stepX = w / static_cast<float>(vals.size() - 1);
            for (size_t i = 0; i < vals.size(); ++i) {
                const float px = x + static_cast<float>(i) * stepX;
                const float py = y + h - 2.f - std::clamp(vals[i] / sharedMaxV, 0.f, 1.f) * (h - 6.f);
                if (i == 0) {
                    linePb.moveTo(px, py);
                    areaPb.moveTo(px, y + h);
                    areaPb.lineTo(px, py);
                } else {
                    const float prevX = x + static_cast<float>(i - 1) * stepX;
                    const float prevY = y + h - 2.f - std::clamp(vals[i - 1] / sharedMaxV, 0.f, 1.f) * (h - 6.f);
                    const float midX = (prevX + px) * 0.5f;
                    linePb.cubicTo(midX, prevY, midX, py, px, py);
                    areaPb.cubicTo(midX, prevY, midX, py, px, py);
                }
            }
            if (fillAlpha > 0.005f) {
                areaPb.lineTo(x + w, y + h);
                areaPb.close();
                SkColor4f gCols[2] = {
                    SkColor4f::FromColor(argbF(fillAlpha, col)),
                    SkColor4f::FromColor(argbF(0.00f, col)),
                };
                SkPoint pts[2] = {{x, y}, {x, y + h}};
                SkPaint ap;
                ap.setAntiAlias(true);
                ap.setShader(SkShaders::LinearGradient(pts, {{gCols, {}, SkTileMode::kClamp}, {}}));
                canvas.drawPath(areaPb.detach(), ap);
            }
            SkPaint lp;
            lp.setAntiAlias(true);
            lp.setStyle(SkPaint::kStroke_Style);
            lp.setStrokeWidth(strokeW);
            lp.setStrokeCap(SkPaint::kRound_Cap);
            lp.setStrokeJoin(SkPaint::kRound_Join);
            lp.setColor(col);
            canvas.drawPath(linePb.detach(), lp);
        };
        drawSeries(node.series, node.fgArgb, 0.28f, 2.0f);
        if (!node.series2.empty()) drawSeries(node.series2, node.fgArgb2, 0.14f, 1.6f);
        break;
    }
    case UiNode::Kind::Custom: {
        if (node.customDraw) {
            canvas.save();
            if (node.clipChildren) {
                if (rr > 0.5f) canvas.clipRRect(SkRRect::MakeRectXY(rect, rr, rr), true);
                else canvas.clipRect(rect, true);
            }
            node.customDraw(canvas, x, y, w, h);
            canvas.restore();
        }
        break;
    }
    default:
        break;
    }

    if (!node.children.empty()) {
        if (node.clipChildren) {
            canvas.save();
            if (rr > 0.5f) canvas.clipRRect(SkRRect::MakeRectXY(rect, rr, rr), true);
            else canvas.clipRect(rect, true);
        }
        const size_t childCount = YGNodeGetChildCount(yg);
        size_t idx = 0;
        for (const auto& ch : node.children) {
            if (!ch || idx >= childCount) continue;
            paintNodeRecursive(canvas, YGNodeGetChild(yg, idx++), *ch, x, y, shell, outHits);
        }
        if (node.clipChildren) {
            canvas.restore();
        }
    }

    // 交互态轻量悬停/按压视觉覆盖（仅在命中当前交互目标时绘制，静态默认为空，不影响既有像素基线）
    if (!node.hitTag.empty() && w > 0.f && h > 0.f) {
        const bool isPressed = !shell.pressedHitTag.empty() && node.hitTag == shell.pressedHitTag;
        const bool isHovered = !isPressed && !shell.hoveredHitTag.empty() && node.hitTag == shell.hoveredHitTag;
        if (isPressed || isHovered) {
            const uint32_t overlayColor = isPressed
                ? (shell.darkSurface ? argbF(0.16f, 0x000000u) : argbF(0.14f, 0x000000u))
                : (shell.darkSurface ? argbF(0.10f, 0xFFFFFFu) : argbF(0.06f, 0x000000u));
            const float feedbackR = rr > 0.5f ? rr : std::min(12.f, std::min(w, h) * 0.5f);
            SkPaint fp;
            fp.setAntiAlias(true);
            fp.setColor(overlayColor);
            if (feedbackR > 0.5f) {
                canvas.drawRRect(SkRRect::MakeRectXY(rect, feedbackR, feedbackR), fp);
            } else {
                canvas.drawRect(rect, fp);
            }
        }
    }
}

} // namespace

// ---------------- UiNode 工厂与链式配置 ----------------

std::shared_ptr<UiNode> UiNode::col() {
    auto n = std::make_shared<UiNode>();
    n->kind = Kind::Column;
    return n;
}
std::shared_ptr<UiNode> UiNode::row() {
    auto n = std::make_shared<UiNode>();
    n->kind = Kind::Row;
    return n;
}
std::shared_ptr<UiNode> UiNode::box() {
    auto n = std::make_shared<UiNode>();
    n->kind = Kind::Box;
    return n;
}
std::shared_ptr<UiNode> UiNode::spacer(float grow) {
    auto n = std::make_shared<UiNode>();
    n->kind = Kind::Spacer;
    n->flexGrow = grow;
    return n;
}
std::shared_ptr<UiNode> UiNode::divider(uint32_t color, bool vertical) {
    auto n = std::make_shared<UiNode>();
    n->kind = Kind::Divider;
    n->bgArgb = color;
    if (vertical) {
        n->width = 1.f;
        n->heightPct = 100.f;
    } else {
        n->height = 1.f;
        n->widthPct = 100.f;
    }
    return n;
}
std::shared_ptr<UiNode> UiNode::label(std::string utf8, float size, int weight, uint32_t color,
                                      TextAlign align, int maxLines, bool tabular) {
    auto n = std::make_shared<UiNode>();
    n->kind = Kind::Text;
    n->text = std::move(utf8);
    n->fontSize = size;
    n->fontWeight = weight;
    n->textArgb = color;
    n->textAlign = align;
    n->maxLines = maxLines;
    n->tabularNums = tabular;
    return n;
}
std::shared_ptr<UiNode> UiNode::ring(float diameter, float stroke, float frac, uint32_t fg, uint32_t track,
                                     std::string centerText, float centerFont, uint32_t centerColor) {
    auto n = std::make_shared<UiNode>();
    n->kind = Kind::Ring;
    n->width = diameter;
    n->height = diameter;
    n->flexShrink = 0.f;
    n->ringStroke = stroke;
    n->progress = frac;
    n->fgArgb = fg;
    n->trackArgb = track;
    n->ringCenterText = std::move(centerText);
    n->ringCenterFontSize = centerFont;
    n->ringCenterArgb = centerColor;
    return n;
}
std::shared_ptr<UiNode> UiNode::progressBar(float h, float frac, uint32_t fg, uint32_t track) {
    auto n = std::make_shared<UiNode>();
    n->kind = Kind::ProgressBar;
    n->height = h;
    n->widthPct = 100.f;
    n->progress = frac;
    n->fgArgb = fg;
    n->trackArgb = track;
    return n;
}
std::shared_ptr<UiNode> UiNode::sparkline(std::vector<float> values, uint32_t fg,
                                          std::vector<float> values2, uint32_t fg2) {
    auto n = std::make_shared<UiNode>();
    n->kind = Kind::Sparkline;
    n->series = std::move(values);
    n->fgArgb = fg;
    n->series2 = std::move(values2);
    n->fgArgb2 = fg2;
    n->flexGrow = 1.f;
    return n;
}
std::shared_ptr<UiNode> UiNode::custom(float w, float h, CustomDrawFn fn) {
    auto n = std::make_shared<UiNode>();
    n->kind = Kind::Custom;
    n->width = w;
    n->height = h;
    n->flexShrink = 0.f;
    n->customDraw = std::move(fn);
    return n;
}

std::shared_ptr<UiNode> UiNode::add(std::shared_ptr<UiNode> child) {
    if (child) children.push_back(std::move(child));
    return shared_from_this();
}
std::shared_ptr<UiNode> UiNode::setWidth(float w) { width = w; widthPct = -1.f; return shared_from_this(); }
std::shared_ptr<UiNode> UiNode::setHeight(float h) { height = h; heightPct = -1.f; return shared_from_this(); }
std::shared_ptr<UiNode> UiNode::setSize(float w, float h) { width = w; height = h; widthPct = -1.f; heightPct = -1.f; flexShrink = 0.f; return shared_from_this(); }
std::shared_ptr<UiNode> UiNode::setWidthPct(float pct) { widthPct = pct; width = -1.f; return shared_from_this(); }
std::shared_ptr<UiNode> UiNode::setHeightPct(float pct) { heightPct = pct; height = -1.f; return shared_from_this(); }
std::shared_ptr<UiNode> UiNode::setGrow(float g) { flexGrow = g; return shared_from_this(); }
std::shared_ptr<UiNode> UiNode::setShrink(float s) { flexShrink = s; return shared_from_this(); }
std::shared_ptr<UiNode> UiNode::setPad(float all) { padL = padT = padR = padB = all; return shared_from_this(); }
std::shared_ptr<UiNode> UiNode::setPadXY(float x, float y) { padL = padR = x; padT = padB = y; return shared_from_this(); }
std::shared_ptr<UiNode> UiNode::setPadLTRB(float l, float t, float r, float b) { padL = l; padT = t; padR = r; padB = b; return shared_from_this(); }
std::shared_ptr<UiNode> UiNode::setMargin(float l, float t, float r, float b) { marginL = l; marginT = t; marginR = r; marginB = b; return shared_from_this(); }
std::shared_ptr<UiNode> UiNode::setGap(float g) { gap = g; return shared_from_this(); }
std::shared_ptr<UiNode> UiNode::setJustify(Justify j) { justify = j; return shared_from_this(); }
std::shared_ptr<UiNode> UiNode::setAlign(Align a) { align = a; return shared_from_this(); }
std::shared_ptr<UiNode> UiNode::setAlignSelf(Align a) { alignSelf = a; hasAlignSelf = true; return shared_from_this(); }
std::shared_ptr<UiNode> UiNode::setBg(uint32_t color, float r) { bgArgb = color; if (r > 0.f) radius = r; return shared_from_this(); }
std::shared_ptr<UiNode> UiNode::setBgGradient(uint32_t topC, uint32_t botC, float r) { bgArgb = topC; bgGradEndArgb = botC; if (r > 0.f) radius = r; return shared_from_this(); }
std::shared_ptr<UiNode> UiNode::setBorder(uint32_t color, float w) { borderArgb = color; borderWidth = w; return shared_from_this(); }
std::shared_ptr<UiNode> UiNode::setRadius(float r) { radius = r; return shared_from_this(); }
std::shared_ptr<UiNode> UiNode::setClip(bool c) { clipChildren = c; return shared_from_this(); }
std::shared_ptr<UiNode> UiNode::setHitTag(std::string tag) { hitTag = std::move(tag); return shared_from_this(); }
std::shared_ptr<UiNode> UiNode::setSerif(bool v) { serif = v; return shared_from_this(); }
std::shared_ptr<UiNode> UiNode::setLineHeight(float sc) { lineHeightScale = sc; return shared_from_this(); }

std::string wideToUtf8(std::wstring_view ws) {
    if (ws.empty()) return {};
    const int needed = WideCharToMultiByte(CP_UTF8, 0, ws.data(), static_cast<int>(ws.size()), nullptr, 0, nullptr, nullptr);
    if (needed <= 0) return {};
    std::string out(static_cast<size_t>(needed), '\0');
    WideCharToMultiByte(CP_UTF8, 0, ws.data(), static_cast<int>(ws.size()), out.data(), needed, nullptr, nullptr);
    return out;
}

void drawRoundedRectPath(SkCanvas& canvas, float x, float y, float w, float h, float r, uint32_t fillArgb, uint32_t strokeArgb, float strokeW) {
    const SkPath path = makeSquirclePath(x, y, w, h, r);
    if (fillArgb != 0u) {
        SkPaint p;
        p.setAntiAlias(true);
        p.setColor(fillArgb);
        canvas.drawPath(path, p);
    }
    if (strokeArgb != 0u && strokeW > 0.f) {
        SkPaint sp;
        sp.setAntiAlias(true);
        sp.setStyle(SkPaint::kStroke_Style);
        sp.setStrokeWidth(strokeW);
        sp.setColor(strokeArgb);
        canvas.drawPath(path, sp);
    }
}

float measureLabel(std::string_view text, float size, int weight) {
    return measureRichText(text, size, weight, false, false);
}

void drawLabel(SkCanvas& canvas, std::string_view text, float x, float centerY, float size, int weight, uint32_t color, TextAlign align) {
    if (text.empty()) return;
    const SkFont font = makeFont(size, weight, text, false);
    SkFontMetrics fm{};
    font.getMetrics(&fm);
    const float width = measureRichText(text, size, weight, false, false);
    const float left = align == TextAlign::Center ? x - width * 0.5f : align == TextAlign::Right ? x - width : x;
    const float capHeight = fm.fCapHeight > 0.f ? fm.fCapHeight : size * 0.7f;
    SkPaint paint;
    paint.setAntiAlias(true);
    paint.setColor(color);
    drawRichText(canvas, text, left, centerY + capHeight * 0.5f, size, weight, false, false, paint);
}

bool renderWidgetTreeToBgra(
    float dipW,
    float dipH,
    float dpiScale,
    const ShellStyle& shell,
    const std::shared_ptr<UiNode>& root,
    std::vector<uint8_t>& outBgra,
    uint32_t& outPxW,
    uint32_t& outPxH,
    std::vector<HitBox>* outHits) {
    if (!root || dipW < 4.f || dipH < 4.f) return false;
    const float sc = std::clamp(dpiScale, 0.5f, 4.f);
    outPxW = std::max<uint32_t>(1u, static_cast<uint32_t>(std::lround(dipW * sc)));
    outPxH = std::max<uint32_t>(1u, static_cast<uint32_t>(std::lround(dipH * sc)));
    const size_t rowBytes = static_cast<size_t>(outPxW) * 4u;
    outBgra.assign(rowBytes * outPxH, 0u);

    const SkImageInfo info = SkImageInfo::Make(
        static_cast<int>(outPxW), static_cast<int>(outPxH),
        kBGRA_8888_SkColorType, kPremul_SkAlphaType);
    auto surface = SkSurfaces::WrapPixels(info, outBgra.data(), rowBytes);
    if (!surface) return false;

    SkCanvas& canvas = *surface->getCanvas();
    canvas.clear(SK_ColorTRANSPARENT);
    canvas.scale(sc, sc);

    // 1) 绘制材质外壳
    paintShell(canvas, dipW, dipH, sc, shell);

    // 2) 使用 Yoga 精确计算全部 Flexbox 子树坐标
    YgTreeHolder holder;
    root->width = dipW;
    root->height = dipH;
    YGNodeRef ygRoot = holder.build(*root);
    YGNodeCalculateLayout(ygRoot, dipW, dipH, YGDirectionLTR);

    // 3) 在超椭圆裁剪层内递归绘制所有节点
    const SkPath clipSquircle = makeSquirclePath(1.f, 1.f, dipW - 2.f, dipH - 2.f, shell.cornerRadius);
    canvas.save();
    if (!shell.frameless) {
        canvas.clipPath(clipSquircle, true);
    }
    if (outHits) outHits->clear();
    paintNodeRecursive(canvas, ygRoot, *root, 0.f, 0.f, shell, outHits);
    canvas.restore();
    return true;
}

void shutdownFontCache() noexcept {
    if (FontCache* ptr = fontCacheSlot().load(std::memory_order_acquire)) {
        ptr->reset();
    }
}

} // namespace island::skia_ui
