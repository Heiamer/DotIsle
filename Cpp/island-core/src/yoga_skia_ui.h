#pragma once

#include "desktop_widget_glass_core.h"

#include <cstdint>
#include <functional>
#include <memory>
#include <string>
#include <string_view>
#include <vector>

class SkCanvas;

namespace island::skia_ui {

/// 节点布局方向与对齐方式（直接映射 Yoga Flexbox 属性）
enum class Justify : uint8_t { Start, Center, End, SpaceBetween, SpaceAround, SpaceEvenly };
enum class Align : uint8_t { Stretch, Start, Center, End };
enum class TextAlign : uint8_t { Left, Center, Right };

/// 声明式 Yoga + Skia 节点（支持链式构建，彻底告别手算像素坐标）
struct UiNode : public std::enable_shared_from_this<UiNode> {
    enum class Kind : uint8_t {
        Column,
        Row,
        Box,
        Spacer,
        Divider,
        Text,
        Ring,
        ProgressBar,
        Sparkline,
        Custom,
    };

    using CustomDrawFn = std::function<void(SkCanvas& canvas, float x, float y, float w, float h)>;

    Kind kind = Kind::Box;
    std::vector<std::shared_ptr<UiNode>> children;

    // 布局属性
    float width = -1.f;          // < 0 表示 auto
    float height = -1.f;         // < 0 表示 auto
    float widthPct = -1.f;       // > 0 表示百分比宽度
    float heightPct = -1.f;      // > 0 表示百分比高度
    float minWidth = -1.f;
    float minHeight = -1.f;
    float flexGrow = 0.f;
    float flexShrink = 1.f;
    float padL = 0.f, padT = 0.f, padR = 0.f, padB = 0.f;
    float marginL = 0.f, marginT = 0.f, marginR = 0.f, marginB = 0.f;
    float gap = 0.f;
    Justify justify = Justify::Start;
    Align align = Align::Stretch;
    Align alignSelf = Align::Stretch;
    bool hasAlignSelf = false;
    bool clipChildren = false;

    // 视觉底板属性
    uint32_t bgArgb = 0u;
    uint32_t bgGradEndArgb = 0u; // 非 0 时自动绘制垂直/对角渐变
    uint32_t borderArgb = 0u;
    float borderWidth = 0.f;
    float radius = 0.f;

    // 文本属性（UTF-8）
    std::string text;
    float fontSize = 13.f;
    int fontWeight = 400;        // 300/400/500/600/700/800
    bool tabularNums = false;
    bool serif = false;
    uint32_t textArgb = 0xFFFFFFFFu;
    TextAlign textAlign = TextAlign::Left;
    int maxLines = 1;
    float lineHeightScale = 1.22f;

    // 环形进度属性
    float ringStroke = 5.f;
    float progress = 0.f;
    uint32_t fgArgb = 0xFF0A84FFu;
    uint32_t trackArgb = 0x24FFFFFFu;
    std::string ringCenterText;
    float ringCenterFontSize = 12.f;
    uint32_t ringCenterArgb = 0xFFFFFFFFu;

    // 折线图属性
    std::vector<float> series;
    std::vector<float> series2;
    uint32_t fgArgb2 = 0xFFFF9F0Au;

    // 自定义矢量/位图绘制回调
    CustomDrawFn customDraw;

    // 交互命中标注（Yoga 计算完布局后自动回填实际坐标）
    std::string hitTag;
    float layoutX = 0.f, layoutY = 0.f, layoutW = 0.f, layoutH = 0.f;

    // 工厂方法
    static std::shared_ptr<UiNode> col();
    static std::shared_ptr<UiNode> row();
    static std::shared_ptr<UiNode> box();
    static std::shared_ptr<UiNode> spacer(float grow = 1.f);
    static std::shared_ptr<UiNode> divider(uint32_t argb, bool vertical = false);
    static std::shared_ptr<UiNode> label(std::string utf8, float size, int weight, uint32_t argb,
                                         TextAlign align = TextAlign::Left, int maxLines = 1, bool tabular = false);
    static std::shared_ptr<UiNode> ring(float diameter, float stroke, float frac, uint32_t fg, uint32_t track,
                                        std::string centerText = {}, float centerFont = 12.f, uint32_t centerColor = 0xFFFFFFFFu);
    static std::shared_ptr<UiNode> progressBar(float h, float frac, uint32_t fg, uint32_t track);
    static std::shared_ptr<UiNode> sparkline(std::vector<float> values, uint32_t fg,
                                             std::vector<float> values2 = {}, uint32_t fg2 = 0u);
    static std::shared_ptr<UiNode> custom(float w, float h, CustomDrawFn fn);

    // 链式样式配置
    std::shared_ptr<UiNode> add(std::shared_ptr<UiNode> child);
    std::shared_ptr<UiNode> setWidth(float w);
    std::shared_ptr<UiNode> setHeight(float h);
    std::shared_ptr<UiNode> setSize(float w, float h);
    std::shared_ptr<UiNode> setWidthPct(float pct);
    std::shared_ptr<UiNode> setHeightPct(float pct);
    std::shared_ptr<UiNode> setGrow(float g);
    std::shared_ptr<UiNode> setShrink(float s);
    std::shared_ptr<UiNode> setPad(float all);
    std::shared_ptr<UiNode> setPadXY(float x, float y);
    std::shared_ptr<UiNode> setPadLTRB(float l, float t, float r, float b);
    std::shared_ptr<UiNode> setMargin(float l, float t, float r, float b);
    std::shared_ptr<UiNode> setGap(float g);
    std::shared_ptr<UiNode> setJustify(Justify j);
    std::shared_ptr<UiNode> setAlign(Align a);
    std::shared_ptr<UiNode> setAlignSelf(Align a);
    std::shared_ptr<UiNode> setBg(uint32_t argb, float r = 0.f);
    std::shared_ptr<UiNode> setBgGradient(uint32_t topArgb, uint32_t botArgb, float r = 0.f);
    std::shared_ptr<UiNode> setBorder(uint32_t argb, float w = 1.f);
    std::shared_ptr<UiNode> setRadius(float r);
    std::shared_ptr<UiNode> setClip(bool c = true);
    std::shared_ptr<UiNode> setHitTag(std::string tag);
    std::shared_ptr<UiNode> setSerif(bool v = true);
    std::shared_ptr<UiNode> setLineHeight(float scale);
};

/// 颜色构造辅助
inline constexpr uint32_t argb(uint8_t a, uint32_t rgb) noexcept {
    return (static_cast<uint32_t>(a) << 24) | (rgb & 0x00FFFFFFu);
}

inline constexpr uint32_t argbF(float alpha, uint32_t rgb) noexcept {
    const float clamped = alpha < 0.f ? 0.f : (alpha > 1.f ? 1.f : alpha);
    const auto a = static_cast<uint8_t>(clamped * 255.f + 0.5f);
    return (static_cast<uint32_t>(a) << 24) | (rgb & 0x00FFFFFFu);
}

/// 命中矩形记录（由 Yoga 布局引擎自动输出）
struct HitBox {
    std::string tag;
    float x = 0.f, y = 0.f, w = 0.f, h = 0.f;
};

/// Skia 外壳光学材质参数
struct ShellStyle {
    desktop_glass::WidgetMaterialKind material = desktop_glass::WidgetMaterialKind::SolidDark;
    desktop_glass::GlassParams glassParams{};
    desktop_glass::MonetPalette monet{};
    const desktop_glass::BgraImage* backdrop = nullptr;
    float cornerRadius = 28.f;
    float opacity = 1.f;
    bool darkSurface = true;
    uint32_t solidBgTop = 0xFF1C1C1Eu;
    uint32_t solidBgBot = 0xFF1C1C1Eu;
    bool frameless = false;
    bool glassTextShadow = false; ///< 液态玻璃浅色前景文字的极微弱光学可读性投影
    desktop_glass::CursorHighlight cursorHighlight{};
    int stackSize = 1;
    int stackIndex = 0;
};

/// 将 Yoga 声明式组件树 + 材质外壳渲染为预乘 BGRA 像素缓冲（支持任意 DPI 缩放）
bool renderWidgetTreeToBgra(
    float dipW,
    float dipH,
    float dpiScale,
    const ShellStyle& shell,
    const std::shared_ptr<UiNode>& root,
    std::vector<uint8_t>& outBgra,
    uint32_t& outPxW,
    uint32_t& outPxH,
    std::vector<HitBox>* outHits = nullptr);

/// 宽字符串转 UTF-8（供小组件渲染数据转换使用）
std::string wideToUtf8(std::wstring_view ws);

/// 仅为当前线程的灵动岛绘制和测量应用字体，离开作用域后恢复，避免影响桌面小组件。
class ScopedFontFamily final {
public:
    explicit ScopedFontFamily(std::wstring_view family);
    ~ScopedFontFamily() noexcept;
    ScopedFontFamily(const ScopedFontFamily&) = delete;
    ScopedFontFamily& operator=(const ScopedFontFamily&) = delete;
private:
    std::wstring previous_;
};

/// 测量单行文字宽度
float measureLabel(std::string_view text, float size, int weight, bool serif = false);

/// 在自绘回调中写单行文字；centerY 对齐大写字母与数字的视觉中线
void drawLabel(SkCanvas& canvas, std::string_view text, float x, float centerY, float size, int weight, uint32_t color, TextAlign align = TextAlign::Left, bool serif = false);

/// 在掩码或画布上绘制圆润饱满的胖圆头数字/文字（通过圆角扩张描边呈现圆润饱满重字重体积感）
void drawInflatedGlyphLabel(SkCanvas& canvas, std::string_view text, float x, float centerY, float size, int weight, float inflateRatio, uint32_t color, TextAlign align = TextAlign::Center, bool serif = false);

/// 将任意 Skia 矢量/文字掩码合成为 3D 液态玻璃物理折射雕塑并绘制到目标画布（自动适配当前 DPI 与壁纸切片）
void drawLiquidGlassSculptedMask(
    SkCanvas& targetCanvas,
    float x,
    float y,
    float dipW,
    float dipH,
    const desktop_glass::BgraImage* backdrop,
    const desktop_glass::LiquidGlassGlyphParams& gp,
    const std::function<void(SkCanvas& maskCanvas)>& drawMaskFn);

/// 使用 Skia 绘制连续曲率圆角超椭圆路径
void drawRoundedRectPath(SkCanvas& canvas, float x, float y, float w, float h, float r, uint32_t fillArgb, uint32_t strokeArgb = 0u, float strokeW = 0.f);

/// 在 COM 反初始化（CoUninitialize / OleUninitialize）之前主动释放静态 DirectWrite 字体缓存
void shutdownFontCache() noexcept;

} // namespace island::skia_ui
