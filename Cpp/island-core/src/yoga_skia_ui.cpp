#include "yoga_skia_ui.h"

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
#include "include/core/SkFontMgr.h"
#include "include/core/SkFontStyle.h"
#include "include/core/SkImage.h"
#include "include/core/SkImageFilter.h"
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
#include "include/effects/SkImageFilters.h"
#include "include/effects/SkRuntimeEffect.h"
#include "include/ports/SkTypeface_win.h"
#pragma warning(pop)

#include <windows.h>

#include <algorithm>
#include <array>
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

struct FontCache {
    std::mutex mu;
    sk_sp<SkFontMgr> mgr;
    std::unordered_map<int, sk_sp<SkTypeface>> latinFaces;
    std::unordered_map<int, sk_sp<SkTypeface>> cjkFaces;
    std::unordered_map<int, sk_sp<SkTypeface>> serifFaces;
    bool initialized = false;

    static int normalizeWeight(int w) noexcept {
        if (w <= 350) return 300;
        if (w <= 450) return 400;
        if (w <= 550) return 500;
        if (w <= 650) return 600;
        return 700;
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
        // 中文字体优先尝试随包 NotoSansSC，缺失时回落系统 Microsoft YaHei UI
        const auto notoSc = baseDir / L"Assets\\Fonts\\NotoSansSC.ttf";
        std::error_code ec;
        if (std::filesystem::is_regular_file(notoSc, ec)) {
            if (auto tf = mgr->makeFromFile(wideToUtf8(notoSc.wstring()).c_str())) {
                cjkFaces[400] = tf;
            }
        }
    }

    sk_sp<SkTypeface> getFace(int weight, bool preferCjk, bool serif) {
        std::lock_guard lk(mu);
        ensureInitLocked();
        if (!mgr) return nullptr;
        const int w = normalizeWeight(weight);
        if (serif) {
            if (auto it = serifFaces.find(w); it != serifFaces.end()) return it->second;
            SkFontStyle st(w, SkFontStyle::kNormal_Width, SkFontStyle::kUpright_Slant);
            auto tf = mgr->matchFamilyStyle(preferCjk ? "NSimSun" : "Georgia", st);
            if (!tf) tf = mgr->matchFamilyStyle("Microsoft YaHei UI", st);
            serifFaces[w] = tf;
            return tf;
        }
        if (preferCjk) {
            if (auto it = cjkFaces.find(w); it != cjkFaces.end() && w == 400) return it->second;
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
};

FontCache& fontCache() {
    static FontCache cache;
    return cache;
}

bool hasNonAscii(std::string_view s) noexcept {
    for (unsigned char ch : s) {
        if (ch >= 0x80u) return true;
    }
    return false;
}

SkFont makeFont(float size, int weight, std::string_view text, bool serif) {
    const bool cjk = hasNonAscii(text);
    sk_sp<SkTypeface> tf = fontCache().getFace(weight, cjk, serif);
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

// SkSL 苹果级光学玻璃着色器：克制 <= 5.5px 边沿微折射 + 均匀磨砂融合 + 1.4px 锋利双对角菲涅尔边光 + 1px 发丝外框
sk_sp<SkRuntimeEffect> getGlassRuntimeEffect() {
    static std::mutex mu;
    static sk_sp<SkRuntimeEffect> effect;
    static bool attempted = false;
    std::lock_guard lk(mu);
    if (attempted) return effect;
    attempted = true;

    constexpr char kSksl[] = R"SKSL(
        uniform shader uClear;
        uniform shader uBlur;
        uniform float4 uRect;      // x, y, w, h (px)
        uniform float4 uGeom;      // radius, rimWidth, maxShift, saturation
        uniform float4 uTint;      // rgb, centerAlpha
        uniform float4 uLighting;  // edgeAlpha, specStrength, shadowStrength, hairAlpha

        float sdRoundBox(float2 p, float2 b, float r) {
            float rr = min(r, min(b.x, b.y));
            float2 q = abs(p) - b + rr;
            return length(max(q, 0.0)) + min(max(q.x, q.y), 0.0) - rr;
        }

        float2 boxNormal(float2 p, float2 b, float r) {
            float rr = min(r, min(b.x, b.y));
            float2 q = abs(p) - b + rr;
            float2 s = float2(p.x >= 0.0 ? 1.0 : -1.0, p.y >= 0.0 ? 1.0 : -1.0);
            float2 g = (q.x > 0.0 || q.y > 0.0)
                ? normalize(max(q, 0.0) + float2(1e-5))
                : (q.x > q.y ? float2(1.0, 0.0) : float2(0.0, 1.0));
            return g * s;
        }

        half4 main(float2 coord) {
            float2 halfSz = uRect.zw * 0.5;
            float2 local = coord - uRect.xy;
            float2 p = local - halfSz;
            float d = sdRoundBox(p, halfSz, uGeom.x);
            float inward = max(-d, 0.0);
            float2 n = boxNormal(p, halfSz, uGeom.x);

            // 纯净均匀高斯磨砂透底（零边缘折射扭曲，彻底告别果冻折边）
            float3 bg = float3(uBlur.eval(coord).rgb);

            // 磨砂玻璃色彩提纯
            float luma = dot(bg, float3(0.2126, 0.7152, 0.0722));
            float3 col = clamp(mix(float3(luma), bg, uGeom.w), 0.0, 1.0);

            // 均匀丝绒磨砂面纱
            col = mix(col, uTint.rgb, uTint.a);

            // 极轻微顶部平面漫反射柔光 + 亚像素细微蚀刻颗粒
            float topGrad = clamp(1.0 - (local.y / max(uRect.w, 1.0)), 0.0, 1.0);
            float topSheen = pow(topGrad, 2.6) * 0.045 * uLighting.y;
            float2 cell = floor(coord);
            float grain = fract(sin(dot(cell, float2(12.9898, 78.233))) * 43758.5453) - 0.5;
            col += float3(grain * 0.012);

            // 精致 1px 磨砂玻璃外轮廓 + 柔和左上顶边受光
            float2 lightDir = normalize(float2(-0.6, -0.8));
            float rimMask = 1.0 - smoothstep(0.0, 1.4, inward);
            float topBias = 0.62 + 0.38 * clamp(dot(n, lightDir) * 0.5 + 0.5, 0.0, 1.0);
            float hair = rimMask * uLighting.w * topBias;

            float3 finalRgb = clamp(col + float3(topSheen + hair), 0.0, 1.0);
            return half4(half3(finalRgb), 1.0);
        }
    )SKSL";

    auto [compiled, err] = SkRuntimeEffect::MakeForShader(SkString(kSksl));
    if (compiled) {
        effect = std::move(compiled);
    }
    return effect;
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
    const SkPath squircle = makeSquirclePath(1.f, 1.f, dipW - 2.f, dipH - 2.f, shell.cornerRadius);
    const float alpha = std::clamp(shell.opacity, 0.08f, 1.0f);

    canvas.save();
    canvas.clipPath(squircle, true);

    const bool useGlass = desktop_glass::materialNeedsBackdrop(shell.material);
    if (useGlass) {
        // 将背景图缩放至卡片尺寸并生成高斯模糊层
        const int bgW = std::max(1, static_cast<int>(std::lround(dipW * dpiScale)));
        const int bgH = std::max(1, static_cast<int>(std::lround(dipH * dpiScale)));
        sk_sp<SkImage> clearImg;
        if (shell.backdrop && shell.backdrop->valid()) {
            if (auto src = makeImageFromBgra(*shell.backdrop)) {
                auto tmpSurf = SkSurfaces::Raster(SkImageInfo::MakeN32Premul(bgW, bgH));
                if (tmpSurf) {
                    SkPaint p;
                    tmpSurf->getCanvas()->drawImageRect(
                        src,
                        SkRect::MakeWH(static_cast<float>(bgW), static_cast<float>(bgH)),
                        SkSamplingOptions(SkFilterMode::kLinear, SkMipmapMode::kLinear),
                        &p);
                    clearImg = tmpSurf->makeImageSnapshot();
                }
            }
        }
        if (!clearImg) {
            // 无壁纸兜底：深空优雅静谧渐变底
            auto tmpSurf = SkSurfaces::Raster(SkImageInfo::MakeN32Premul(bgW, bgH));
            if (tmpSurf) {
                SkColor4f cols[2] = {
                    SkColor4f::FromColor(shell.darkSurface ? 0xFF192030u : 0xFFE6EAF2u),
                    SkColor4f::FromColor(shell.darkSurface ? 0xFF11141Eu : 0xFFD8DEE9u),
                };
                SkPoint pts[2] = {{0.f, 0.f}, {static_cast<float>(bgW), static_cast<float>(bgH)}};
                SkPaint gp;
                gp.setShader(SkShaders::LinearGradient(pts, {{cols, {}, SkTileMode::kClamp}, {}}));
                tmpSurf->getCanvas()->drawRect(SkRect::MakeWH(static_cast<float>(bgW), static_cast<float>(bgH)), gp);
                clearImg = tmpSurf->makeImageSnapshot();
            }
        }

        const bool isLiquid = (shell.material == desktop_glass::WidgetMaterialKind::LiquidGlass);
        const float blurSigma = (isLiquid ? 14.f : 22.f) * dpiScale * std::clamp(0.45f + shell.glassParams.blur * 0.85f, 0.5f, 1.6f);
        sk_sp<SkImage> blurImg = clearImg;
        if (clearImg) {
            auto blurSurf = SkSurfaces::Raster(SkImageInfo::MakeN32Premul(bgW, bgH));
            if (blurSurf) {
                SkPaint bp;
                bp.setImageFilter(SkImageFilters::Blur(blurSigma, blurSigma, SkTileMode::kClamp, nullptr));
                blurSurf->getCanvas()->drawImage(clearImg, 0, 0, SkSamplingOptions(SkFilterMode::kLinear), &bp);
                blurImg = blurSurf->makeImageSnapshot();
            }
        }

        if (auto rtEffect = getGlassRuntimeEffect(); rtEffect && clearImg && blurImg) {
            // 在 1:1 物理像素空间执行 SkSL 玻璃着色器
            SkRuntimeShaderBuilder builder(rtEffect);
            builder.child("uClear") = clearImg->makeShader(SkTileMode::kClamp, SkTileMode::kClamp, SkSamplingOptions(SkFilterMode::kLinear));
            builder.child("uBlur") = blurImg->makeShader(SkTileMode::kClamp, SkTileMode::kClamp, SkSamplingOptions(SkFilterMode::kLinear));
            builder.uniform("uRect") = SkV4{1.f * dpiScale, 1.f * dpiScale, (dipW - 2.f) * dpiScale, (dipH - 2.f) * dpiScale};
            builder.uniform("uGeom") = SkV4{
                shell.cornerRadius * dpiScale,
                (isLiquid ? 14.f : 10.f) * dpiScale,
                (isLiquid ? 5.2f : 1.5f) * dpiScale,
                std::clamp(shell.glassParams.saturation, 1.05f, 1.32f),
            };
            // 绝不发绿发紫：中性深空冷蓝灰或纯白磨砂，仅在莫奈模式混入极克制 12% 莫奈色
            float tr = shell.darkSurface ? 0.068f : 0.965f;
            float tg = shell.darkSurface ? 0.076f : 0.970f;
            float tb = shell.darkSurface ? 0.098f : 0.980f;
            if (!isLiquid && shell.backdrop && shell.backdrop->valid()) {
                const uint32_t mRgb = shell.darkSurface ? shell.monet.darkTintRgb : shell.monet.lightTintRgb;
                const float mr = static_cast<float>((mRgb >> 16) & 0xFFu) / 255.f;
                const float mg = static_cast<float>((mRgb >> 8) & 0xFFu) / 255.f;
                const float mb = static_cast<float>(mRgb & 0xFFu) / 255.f;
                tr = tr * 0.88f + mr * 0.12f;
                tg = tg * 0.88f + mg * 0.12f;
                tb = tb * 0.88f + mb * 0.12f;
            }
            const float centerVeil = shell.darkSurface
                ? (isLiquid ? 0.62f : 0.70f)
                : (isLiquid ? 0.68f : 0.76f);
            const float edgeVeil = shell.darkSurface
                ? (isLiquid ? 0.50f : 0.64f)
                : (isLiquid ? 0.56f : 0.70f);
            builder.uniform("uTint") = SkV4{tr, tg, tb, std::clamp(centerVeil * alpha + (1.f - alpha) * 0.18f, 0.22f, 0.92f)};
            builder.uniform("uLighting") = SkV4{
                std::clamp(edgeVeil * alpha, 0.18f, 0.88f),
                isLiquid ? 1.0f : 0.62f,
                shell.darkSurface ? 0.16f : 0.04f,
                shell.darkSurface ? 0.20f : 0.36f,
            };
            if (auto shader = builder.makeShader()) {
                canvas.save();
                canvas.scale(1.f / dpiScale, 1.f / dpiScale);
                SkPaint sp;
                sp.setAntiAlias(true);
                sp.setAlphaf(alpha);
                sp.setShader(std::move(shader));
                canvas.drawRect(SkRect::MakeWH(static_cast<float>(bgW), static_cast<float>(bgH)), sp);
                canvas.restore();
            }
        }
    } else {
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

    // 外圈 1px 细腻玻璃发丝描边（非玻璃材质使用极克制苹果高光边）
    if (!useGlass && shell.glassParams.borderEnabled) {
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
        for (size_t i = 0; i < node.children.size(); ++i) {
            if (!node.children[i]) continue;
            YGNodeRef childYg = build(*node.children[i]);
            YGNodeInsertChild(yg, childYg, i);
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
            SkPaint tp;
            tp.setAntiAlias(true);
            tp.setColor(node.textArgb);
            const float baselineOffset = (lineH - (fm.fDescent - fm.fAscent)) * 0.5f - fm.fAscent;
            for (size_t i = 0; i < lines.size(); ++i) {
                const auto& line = lines[i];
                if (line.empty()) continue;
                const float tw = font.measureText(line.data(), line.size(), SkTextEncoding::kUTF8);
                float tx = x;
                if (node.textAlign == TextAlign::Center) tx = x + (w - tw) * 0.5f;
                else if (node.textAlign == TextAlign::Right) tx = x + w - tw;
                const float ty = y + static_cast<float>(i) * lineH + baselineOffset;
                canvas.drawSimpleText(line.data(), line.size(), SkTextEncoding::kUTF8, tx, ty, font, tp);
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

    // 1) 绘制 SkSL 苹果级超椭圆与 5 档光学材质外壳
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
    paintNodeRecursive(canvas, ygRoot, *root, 0.f, 0.f, outHits);
    canvas.restore();
    return true;
}

} // namespace island::skia_ui
