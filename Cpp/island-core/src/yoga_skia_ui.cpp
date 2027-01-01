#include "yoga_skia_ui.h"
#include "desktop_widget_interaction_core.h"
#include "render_lifecycle.h"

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

thread_local bool gGlassTextShadowEnabled = false;
thread_local std::wstring gFontFamily;

struct ScopedGlassTextShadow {
    bool prev = false;
    explicit ScopedGlassTextShadow(bool enable) noexcept : prev(gGlassTextShadowEnabled) {
        gGlassTextShadowEnabled = enable;
    }
    ~ScopedGlassTextShadow() noexcept {
        gGlassTextShadowEnabled = prev;
    }
};

void drawTextWithOptionalGlassShadow(
    SkCanvas& canvas,
    std::string_view text,
    float x,
    float y,
    const SkFont& font,
    uint32_t color) {
    if (gGlassTextShadowEnabled) {
        const float alpha = static_cast<float>((color >> 24) & 0xFFu) / 255.f;
        const float r = static_cast<float>((color >> 16) & 0xFFu) / 255.f;
        const float g = static_cast<float>((color >> 8) & 0xFFu) / 255.f;
        const float b = static_cast<float>(color & 0xFFu) / 255.f;
        const float luma = 0.2126f * r + 0.7152f * g + 0.0722f * b;
        if (alpha >= 0.40f && luma >= 0.65f) {
            SkPaint sp;
            sp.setAntiAlias(true);
            sp.setColor(argbF(alpha * 0.14f, 0x000000u));
            sp.setMaskFilter(SkMaskFilter::MakeBlur(kNormal_SkBlurStyle, 1.15f));
            canvas.drawSimpleText(text.data(), text.size(), SkTextEncoding::kUTF8, x, y + 0.55f, font, sp);
        }
    }
    SkPaint tp;
    tp.setAntiAlias(true);
    tp.setColor(color);
    canvas.drawSimpleText(text.data(), text.size(), SkTextEncoding::kUTF8, x, y, font, tp);
}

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

struct FontCache {
    std::mutex mu;
    sk_sp<SkFontMgr> mgr;
    std::unordered_map<int, sk_sp<SkTypeface>> latinFaces;
    std::unordered_map<int, sk_sp<SkTypeface>> cjkFaces;
    std::unordered_map<int, sk_sp<SkTypeface>> serifFaces;
    std::unordered_map<std::wstring, sk_sp<SkTypeface>> customFaces;
    bool initialized = false;

    static int normalizeWeight(int w) noexcept {
        if (w <= 350) return 300;
        if (w <= 450) return 400;
        if (w <= 550) return 500;
        if (w <= 650) return 600;
        if (w <= 750) return 700;
        return 800;
    }

    void ensureInitLocked() {
        if (initialized) return;
        initialized = true;
        mgr = SkFontMgr_New_DirectWrite();
        if (!mgr) return;

        // 优先加载点屿随包 GoogleSansFlex（数字与拉丁字形清晰锐利）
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
        // 随包 NotoSansSC 是可变字体，默认实例字重为 100，按六档精确字重派生（300 轻体略调至 350 贴合轻盈细体观感，另补 800 极粗）
        const auto notoSc = baseDir / L"Assets\\Fonts\\NotoSansSC.ttf";
        std::error_code ec;
        if (std::filesystem::is_regular_file(notoSc, ec)) {
            if (auto tf = mgr->makeFromFile(wideToUtf8(notoSc.wstring()).c_str())) {
                const std::pair<int, float> notoWeights[] = {
                    {300, 350.f}, {400, 420.f}, {500, 520.f}, {600, 620.f}, {700, 720.f}, {800, 820.f},
                };
                for (const auto& [wt, axisVal] : notoWeights) {
                    const SkFontArguments::VariationPosition::Coordinate axis{
                        SkSetFourByteTag('w', 'g', 'h', 't'), axisVal};
                    SkFontArguments args;
                    args.setVariationDesignPosition({&axis, 1});
                    if (auto face = tf->makeClone(args)) cjkFaces[wt] = std::move(face);
                }
                // 随包拉丁字体没有细体/极粗：300 借用 350 细体，800 优先复用 Bold
                if (auto light = cjkFaces.find(300); light != cjkFaces.end()) latinFaces[300] = light->second;
                if (auto bold = latinFaces.find(700); bold != latinFaces.end()) latinFaces[800] = bold->second;
            }
        }
    }

    sk_sp<SkTypeface> getFace(int weight, bool preferCjk, bool serif, std::wstring_view family = {}) {
        std::lock_guard lk(mu);
        ensureInitLocked();
        if (!mgr) return nullptr;
        const int w = normalizeWeight(weight);
        if (!family.empty() && !serif) {
            const std::wstring key = std::wstring(family) + L"|" + std::to_wstring(w);
            if (auto it = customFaces.find(key); it != customFaces.end()) return it->second;
            sk_sp<SkTypeface> tf;
            if (family == L"Google Sans Flex") {
                if (auto it = latinFaces.find(w); it != latinFaces.end()) tf = it->second;
            } else if (family == L"Noto Sans JP" || family == L"Space Mono" || family == L"Doto") {
                const wchar_t* file = family == L"Space Mono" ? L"SpaceMono-Regular.ttf" : family == L"Doto" ? L"Doto.ttf" : L"NotoSansJP.ttf";
                const auto fontPath = std::filesystem::path(moduleDirectory()) / L"Assets" / L"Fonts" / file;
                tf = mgr->makeFromFile(wideToUtf8(fontPath.wstring()).c_str());
                if (tf) {
                    const SkFontArguments::VariationPosition::Coordinate axis{SkSetFourByteTag('w', 'g', 'h', 't'), static_cast<float>(w)};
                    SkFontArguments args;
                    args.setVariationDesignPosition({&axis, 1});
                    if (auto weighted = tf->makeClone(args)) tf = std::move(weighted);
                }
            }
            if (!tf) {
                const SkFontStyle st(w, SkFontStyle::kNormal_Width, SkFontStyle::kUpright_Slant);
                tf = mgr->matchFamilyStyle(wideToUtf8(family).c_str(), st);
            }
            if (tf) {
                if (customFaces.size() >= 96u) customFaces.clear();
                customFaces.emplace(key, tf);
                return tf;
            }
        }
        if (serif) {
            if (auto it = serifFaces.find(w); it != serifFaces.end()) return it->second;
            SkFontStyle st(w, SkFontStyle::kNormal_Width, SkFontStyle::kUpright_Slant);
            auto tf = mgr->matchFamilyStyle(preferCjk ? "NSimSun" : "Georgia", st);
            if (!tf) tf = mgr->matchFamilyStyle("Microsoft YaHei UI", st);
            serifFaces[w] = tf;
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
    void reset() noexcept {
        std::lock_guard lk(mu);
        serifFaces.clear();
        customFaces.clear();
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

bool needsCjkFace(std::string_view s) noexcept {
    // 仅当包含真正需要 CJK 字体渲染的码点时才切到 NotoSansSC；
    // 常见拉丁排版符号（如度号 ° U+00B0、中点 · U+00B7、减号 − U+2212、短横 – U+2013、箭头 ↑↓ U+2191/2193）
    // 保留走 GoogleSansFlex，确保 "15°" 等温度大数字与纯数字时钟保持完全一致的几何字形与精确字重！
    size_t i = 0;
    while (i < s.size()) {
        const unsigned char c0 = static_cast<unsigned char>(s[i]);
        if (c0 < 0x80u) {
            ++i;
            continue;
        }
        // UTF-8 2-byte: U+00B0 (°) = C2 B0, U+00B7 (·) = C2 B7
        if (c0 == 0xC2u && i + 1 < s.size()) {
            const unsigned char c1 = static_cast<unsigned char>(s[i + 1]);
            if (c1 == 0xB0u || c1 == 0xB7u) {
                i += 2;
                continue;
            }
        }
        // UTF-8 3-byte: U+2013 (–) = E2 80 93, U+2212 (−) = E2 88 92
        if (c0 == 0xE2u && i + 2 < s.size()) {
            const unsigned char c1 = static_cast<unsigned char>(s[i + 1]);
            const unsigned char c2 = static_cast<unsigned char>(s[i + 2]);
            if ((c1 == 0x80u && c2 == 0x93u) || (c1 == 0x88u && c2 == 0x92u)) {
                i += 3;
                continue;
            }
        }
        return true;
    }
    return false;
}

SkFont makeFont(float size, int weight, std::string_view text, bool serif) {
    const bool cjk = needsCjkFace(text);
    sk_sp<SkTypeface> tf = fontCache().getFace(weight, cjk, serif, gFontFamily);
    SkFont font(tf, size);
    font.setSubpixel(true);
    font.setEdging(SkFont::Edging::kSubpixelAntiAlias);
    font.setHinting(SkFontHinting::kSlight);
    return font;
}

// 解码一个 UTF-8 码点，返回消费字节数
size_t nextUtf8Step(std::string_view s, size_t pos) noexcept {
    if (pos >= s.size()) return 0;
    const unsigned char c = static_cast<unsigned char>(s[pos]);
    if (c < 0x80u) return 1;
    if ((c & 0xE0u) == 0xC0u) return std::min<size_t>(2, s.size() - pos);
    if ((c & 0xF0u) == 0xE0u) return std::min<size_t>(3, s.size() - pos);
    if ((c & 0xF8u) == 0xF0u) return std::min<size_t>(4, s.size() - pos);
    return 1;
}

// 单行省略号截断（精确按字符边界截断，不产生乱码）
std::string ellipsizeLine(const SkFont& font, std::string_view text, float maxW) {
    if (text.empty() || maxW <= 2.f) return {};
    const float fullW = font.measureText(text.data(), text.size(), SkTextEncoding::kUTF8);
    if (fullW <= maxW + 0.5f) return std::string(text);
    constexpr std::string_view kEllipsis = "\xE2\x80\xA6"; // "…"
    const float ellW = font.measureText(kEllipsis.data(), kEllipsis.size(), SkTextEncoding::kUTF8);
    const float budget = std::max(0.f, maxW - ellW);
    size_t pos = 0;
    size_t lastOk = 0;
    while (pos < text.size()) {
        const size_t step = nextUtf8Step(text, pos);
        const float w = font.measureText(text.data(), pos + step, SkTextEncoding::kUTF8);
        if (w > budget) break;
        pos += step;
        lastOk = pos;
    }
    std::string out(text.substr(0, lastOk));
    out.append(kEllipsis);
    return out;
}

// 多行换行切分（兼容中英文与显式 '\n'）
std::vector<std::string> wrapLines(const SkFont& font, std::string_view text, float maxW, int maxLines) {
    std::vector<std::string> out;
    if (text.empty() || maxLines <= 0) return out;
    if (maxLines == 1) {
        out.push_back(ellipsizeLine(font, text, maxW));
        return out;
    }
    size_t pos = 0;
    while (pos < text.size() && static_cast<int>(out.size()) < maxLines) {
        const bool isLast = static_cast<int>(out.size()) == maxLines - 1;
        size_t nl = text.find('\n', pos);
        std::string_view seg = (nl == std::string_view::npos) ? text.substr(pos) : text.substr(pos, nl - pos);
        if (isLast) {
            // 最后一行把剩余内容合并（替换换行为空格）再做省略号截断
            std::string rest(text.substr(pos));
            for (char& ch : rest) {
                if (ch == '\n' || ch == '\r') ch = ' ';
            }
            out.push_back(ellipsizeLine(font, rest, maxW));
            break;
        }
        if (seg.empty()) {
            out.emplace_back();
            pos = nl + 1;
            continue;
        }
        if (font.measureText(seg.data(), seg.size(), SkTextEncoding::kUTF8) <= maxW + 0.5f) {
            out.emplace_back(seg);
            pos = (nl == std::string_view::npos) ? text.size() : nl + 1;
            continue;
        }
        size_t cur = 0;
        size_t bestBreak = 0;
        while (cur < seg.size()) {
            const size_t step = nextUtf8Step(seg, cur);
            const float w = font.measureText(seg.data(), cur + step, SkTextEncoding::kUTF8);
            if (w > maxW && cur > 0) break;
            cur += step;
            if (step > 1 || seg[cur - 1] == ' ' || seg[cur - 1] == '-' || seg[cur - 1] == '/') {
                bestBreak = cur;
            }
        }
        const size_t take = (bestBreak > 0 && cur < seg.size() && bestBreak >= cur / 2) ? bestBreak : std::max<size_t>(1, cur);
        std::string line(seg.substr(0, take));
        while (!line.empty() && line.back() == ' ') line.pop_back();
        out.push_back(std::move(line));
        pos += take;
        while (pos < text.size() && text[pos] == ' ') ++pos;
    }
    return out;
}

// 构造连续曲率超椭圆（Continuous Corner Squircle）路径
SkPath makeSquirclePath(float x, float y, float w, float h, float r) {
    const float maxR = std::min(w, h) * 0.5f;
    const float rad = std::clamp(r, 0.f, maxR);
    if (rad <= 0.5f) {
        return SkPath::Rect(SkRect::MakeXYWH(x, y, w, h));
    }
    // 连续曲率拉长角控点：平滑度显著高于普通四分之一圆弧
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
            // 控制中心预览画廊绝不强塞假花哨壁纸，双主题统一使用纯净中性无渐变画布
            fallback = desktop_glass::makeSyntheticPreviewBackdrop(pxW, pxH, shell.darkSurface);
            source = &fallback;
        }
        static thread_local desktop_glass::GlassSynthesisCache skiaGlassCache{24u};
        const auto& glass = skiaGlassCache.getOrSynthesize(
            *source, shell.material, shell.glassParams, shell.monet,
            shell.cornerRadius * static_cast<float>(source->width) / dipW, alpha,
            static_cast<float>(source->width) / dipW, shell.darkSurface,
            shell.cursorHighlight);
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

        // 彩色动态卡顶部柔和环境天光（对角极轻柔玻璃薄釉，赋予瓷感与深彩层次）
        if (shell.material == desktop_glass::WidgetMaterialKind::ColorCard) {
            SkColor4f sheenCols[2] = {
                SkColor4f::FromColor(argbF((shell.darkSurface ? 0.12f : 0.35f) * alpha, 0xFFFFFFu)),
                SkColor4f::FromColor(0x00FFFFFFu),
            };
            SkPoint pts[2] = {{0.f, 0.f}, {dipW * 0.45f, dipH * 0.62f}};
            SkPaint sheen;
            sheen.setAntiAlias(true);
            sheen.setShader(SkShaders::LinearGradient(pts, {{sheenCols, {}, SkTileMode::kClamp}, {}}));
            canvas.drawRect(SkRect::MakeWH(dipW, dipH), sheen);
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
    const SkFont font = makeFont(node->fontSize, node->fontWeight, node->text, node->serif);
    const float lineH = std::ceil(node->fontSize * node->lineHeightScale);
    if (node->text.empty()) return {0.f, lineH};

    const float availW = (widthMode == YGMeasureModeUndefined || width <= 0.f) ? 4096.f : width;
    if (node->maxLines == 1) {
        const float rawW = font.measureText(node->text.data(), node->text.size(), SkTextEncoding::kUTF8);
        const float finalW = (widthMode == YGMeasureModeExactly) ? width : std::min(rawW, availW);
        return {std::ceil(finalW), lineH};
    }
    const auto lines = wrapLines(font, node->text, availW, node->maxLines);
    float maxLineW = 0.f;
    for (const auto& l : lines) {
        maxLineW = std::max(maxLineW, font.measureText(l.data(), l.size(), SkTextEncoding::kUTF8));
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

void paintNodeRecursive(SkCanvas& canvas, YGNodeRef yg, UiNode& node, float parentX, float parentY, std::vector<HitBox>* outHits) {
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
            const auto lines = wrapLines(font, node.text, w, node.maxLines);
            const float baselineOffset = (lineH - (fm.fDescent - fm.fAscent)) * 0.5f - fm.fAscent;
            for (size_t i = 0; i < lines.size(); ++i) {
                const auto& line = lines[i];
                if (line.empty()) continue;
                const float tw = font.measureText(line.data(), line.size(), SkTextEncoding::kUTF8);
                float tx = x;
                if (node.textAlign == TextAlign::Center) tx = x + (w - tw) * 0.5f;
                else if (node.textAlign == TextAlign::Right) tx = x + w - tw;
                const float ty = y + static_cast<float>(i) * lineH + baselineOffset;
                drawTextWithOptionalGlassShadow(canvas, line, tx, ty, font, node.textArgb);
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
                const float tw = f.measureText(node.ringCenterText.data(), node.ringCenterText.size(), SkTextEncoding::kUTF8);
                SkPaint cp;
                cp.setAntiAlias(true);
                cp.setColor(node.ringCenterArgb);
                canvas.drawSimpleText(
                    node.ringCenterText.data(), node.ringCenterText.size(), SkTextEncoding::kUTF8,
                    cx - tw * 0.5f, cy - (fm.fAscent + fm.fDescent) * 0.5f, f, cp);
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
            paintNodeRecursive(canvas, YGNodeGetChild(yg, idx++), *ch, x, y, outHits);
        }
        if (node.clipChildren) {
            canvas.restore();
        }
    }
}

} // namespace

ScopedFontFamily::ScopedFontFamily(std::wstring_view family) {
    const auto trimmed = render_lifecycle::trimWideWhitespace(family);
    std::wstring next = render_lifecycle::isDefaultIslandFontFamily(trimmed) ? std::wstring{} : std::wstring(trimmed);
    previous_ = std::move(gFontFamily);
    gFontFamily = std::move(next);
}

ScopedFontFamily::~ScopedFontFamily() noexcept {
    gFontFamily = std::move(previous_);
}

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

float measureLabel(std::string_view text, float size, int weight, bool serif) {
    return makeFont(size, weight, text, serif).measureText(text.data(), text.size(), SkTextEncoding::kUTF8);
}

void drawLabel(SkCanvas& canvas, std::string_view text, float x, float centerY, float size, int weight, uint32_t color, TextAlign align, bool serif) {
    if (text.empty()) return;
    const SkFont font = makeFont(size, weight, text, serif);
    SkFontMetrics fm{};
    font.getMetrics(&fm);
    const float width = font.measureText(text.data(), text.size(), SkTextEncoding::kUTF8);
    const float left = align == TextAlign::Center ? x - width * 0.5f : align == TextAlign::Right ? x - width : x;
    const float capHeight = fm.fCapHeight > 0.f ? fm.fCapHeight : size * 0.7f;
    drawTextWithOptionalGlassShadow(canvas, text, left, centerY + capHeight * 0.5f, font, color);
}

void drawInflatedGlyphLabel(
    SkCanvas& canvas,
    std::string_view text,
    float x,
    float centerY,
    float size,
    int weight,
    float inflateRatio,
    uint32_t color,
    TextAlign align,
    bool serif) {
    if (text.empty()) return;
    const SkFont font = makeFont(size, weight, text, serif);
    SkFontMetrics fm{};
    font.getMetrics(&fm);
    const float width = font.measureText(text.data(), text.size(), SkTextEncoding::kUTF8);
    const float left = align == TextAlign::Center ? x - width * 0.5f : align == TextAlign::Right ? x - width : x;
    const float capHeight = fm.fCapHeight > 0.f ? fm.fCapHeight : size * 0.7f;
    const float baselineY = centerY + capHeight * 0.5f;

    SkPaint p;
    p.setAntiAlias(true);
    p.setColor(color);
    if (inflateRatio > 0.002f) {
        p.setStyle(SkPaint::kStrokeAndFill_Style);
        p.setStrokeWidth(size * inflateRatio);
        p.setStrokeCap(SkPaint::kRound_Cap);
        p.setStrokeJoin(SkPaint::kRound_Join);
    }
    canvas.drawSimpleText(text.data(), text.size(), SkTextEncoding::kUTF8, left, baselineY, font, p);
}

void drawLiquidGlassSculptedMask(
    SkCanvas& targetCanvas,
    float x,
    float y,
    float dipW,
    float dipH,
    const desktop_glass::BgraImage* backdrop,
    const desktop_glass::LiquidGlassGlyphParams& gp,
    const std::function<void(SkCanvas& maskCanvas)>& drawMaskFn) {
    if (dipW < 4.f || dipH < 4.f || !drawMaskFn) return;
    const float sc = std::clamp(std::abs(targetCanvas.getTotalMatrix().getScaleX()), 0.5f, 4.0f);
    const uint32_t pxW = std::max<uint32_t>(1u, static_cast<uint32_t>(std::lround(dipW * sc)));
    const uint32_t pxH = std::max<uint32_t>(1u, static_cast<uint32_t>(std::lround(dipH * sc)));

    // 1. 光栅化抗锯齿单通道 Alpha 掩码
    std::vector<uint8_t> alphaMask(static_cast<size_t>(pxW) * pxH, 0u);
    const SkImageInfo maskInfo = SkImageInfo::MakeA8(static_cast<int>(pxW), static_cast<int>(pxH));
    auto maskSurf = SkSurfaces::WrapPixels(maskInfo, alphaMask.data(), static_cast<size_t>(pxW));
    if (!maskSurf) return;
    SkCanvas& mc = *maskSurf->getCanvas();
    mc.clear(SK_ColorTRANSPARENT);
    mc.scale(sc, sc);
    drawMaskFn(mc);

    // 2. 准备与掩码严格同尺寸的壁纸切片（若宿主无壁纸切片则自动回退到高清风景/流光预览底图）
    desktop_glass::BgraImage alignedBg;
    if (backdrop && backdrop->valid()) {
        if (backdrop->width == pxW && backdrop->height == pxH) {
            alignedBg = *backdrop;
        } else {
            alignedBg.width = pxW;
            alignedBg.height = pxH;
            alignedBg.pixels.resize(static_cast<size_t>(pxW) * pxH * 4u, 255u);
            const float sxStep = static_cast<float>(backdrop->width) / static_cast<float>(pxW);
            const float syStep = static_cast<float>(backdrop->height) / static_cast<float>(pxH);
            for (uint32_t py = 0; py < pxH; ++py) {
                const float sy = (static_cast<float>(py) + 0.5f) * syStep - 0.5f;
                const size_t row = static_cast<size_t>(py) * pxW * 4u;
                for (uint32_t px = 0; px < pxW; ++px) {
                    const float sx = (static_cast<float>(px) + 0.5f) * sxStep - 0.5f;
                    float r = 0.f, g = 0.f, b = 0.f;
                    desktop_glass::detail::sampleBilinear(*backdrop, sx, sy, r, g, b);
                    const size_t idx = row + static_cast<size_t>(px) * 4u;
                    alignedBg.pixels[idx + 0] = desktop_glass::detail::toByte(b);
                    alignedBg.pixels[idx + 1] = desktop_glass::detail::toByte(g);
                    alignedBg.pixels[idx + 2] = desktop_glass::detail::toByte(r);
                    alignedBg.pixels[idx + 3] = 255u;
                }
            }
        }
    } else {
        alignedBg = desktop_glass::makeAlpinePreviewBackdrop(pxW, pxH);
    }

    // 3. 逐像素物理折射合成并绘回主画布
    const desktop_glass::BgraImage glass = desktop_glass::synthesizeLiquidGlassFromMask(alignedBg, alphaMask, gp, sc);
    if (auto img = makeImageFromBgra(glass)) {
        targetCanvas.drawImageRect(img, SkRect::MakeXYWH(x, y, dipW, dipH), SkSamplingOptions(SkFilterMode::kLinear));
    }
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
    {
        ScopedGlassTextShadow shadowGuard(shell.glassTextShadow);
        paintNodeRecursive(canvas, ygRoot, *root, 0.f, 0.f, outHits);
    }
    if (shell.stackSize >= 2) {
        const auto dots = desktop_widget::computeStackIndicatorDots(dipW, dipH, shell.stackSize, shell.stackIndex);
        if (!dots.empty()) {
            const float padY = 5.f;
            const float pillW = 7.f;
            const float pillLeft = dots.front().cx - pillW * 0.5f;
            const float pillTop = dots.front().cy - padY;
            const float pillH = (dots.back().cy - dots.front().cy) + padY * 2.f;
            SkPaint pillPaint;
            pillPaint.setAntiAlias(true);
            pillPaint.setColor(shell.darkSurface ? 0x52000000u : 0x38FFFFFFu);
            canvas.drawRoundRect(SkRect::MakeXYWH(pillLeft, pillTop, pillW, pillH), pillW * 0.5f, pillW * 0.5f, pillPaint);

            SkPaint dotPaint;
            dotPaint.setAntiAlias(true);
            for (const auto& dot : dots) {
                dotPaint.setColor(dot.active
                    ? (shell.darkSurface ? 0xF5FFFFFFu : 0xF0111827u)
                    : (shell.darkSurface ? 0x66FFFFFFu : 0x55111827u));
                canvas.drawCircle(dot.cx, dot.cy, dot.radius, dotPaint);
            }
        }
    }
    canvas.restore();
    return true;
}

void shutdownFontCache() noexcept {
    if (FontCache* ptr = fontCacheSlot().load(std::memory_order_acquire)) {
        ptr->reset();
    }
}

} // namespace island::skia_ui
