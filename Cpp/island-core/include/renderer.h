#pragma once
#include <windows.h>
#include <memory>
#include <cstdio>
#include <source_location>
#include "music.h"
#include "activity.h"

namespace island {
constexpr float canvasWidth = 840, canvasHeight = 260, top = 14;
constexpr float previewWidth = 560, layoutPadding = 20;
struct Satellite {
    static constexpr float gap = 8, radius = 21;
    static float center(float width) { return (canvasWidth + width) / 2 + gap + radius; }
    static bool contains(float width, float xpos, float ypos) {
        return std::hypot(xpos - width - gap - radius, ypos - radius) <= radius;
    }
};
struct Frame {
    std::shared_ptr<const Activity> activity;
    int volume = -1;
    std::shared_ptr<const Playback> live;
    float duration = 216;
    float width = 250, height = 42, radius = 21, posY = top;
    float previewGap = 0;
    float wordFraction = 0;
    std::wstring previousClock;
    float tickMix = 1.f;
    float age = 0, rippleAge = 2, progress = 78.f / 216;
    bool alternate = false, playing = true, dual = false;
    bool liked = false, muted = false, bottom = false, layoutPreview = false;
    bool hiddenStrip = false;
    bool morphActive = false;
    float stripMix = 0.f, miniMix = 0.f, cardMix = 0.f;
    float classicAlpha = 1.f, miniAlpha = 0.f, cardAlpha = 0.f;
    bool hasCursor = false;
    float cursorX = 0.f, cursorY = 0.f;
    float switchOffset = 0;
    int todoScroll = 0, todoHoverRow = -1;
    int inboxScroll = 0, inboxHoverRow = -1;
    bool inboxHoverDismiss = false;
    int aiSessionScroll = 0, aiSessionHoverRow = -1;
    ActivityLayout::AiSessionRowAction aiSessionHoverAction = ActivityLayout::AiSessionRowAction::none;
    int imScroll = 0, imHoverRow = -1;
    ActivityLayout::ImRowAction imHoverAction = ActivityLayout::ImRowAction::none;
    int clipboardScroll = 0, clipboardHoverRow = -1, clipboardSelectedRow = -1;
    bool clipboardSearchActive = false;
    std::wstring clipboardQuery;
    std::wstring clipboardComposition;
    size_t clipboardCaret = 0;
    bool clipboardSelectAll = false;
    Control clipboardHoverAction = Control::none;
    bool taskbar = false, taskbarLight = false, taskbarHovered = false, taskbarExpanded = false;
    bool taskbarShowControls = true;
    Box taskbarCapsule{}, taskbarCard{};
    // 侧边吸附方案一（36x168 / 36x120 / 36x88 极窄竖胶囊 + 横向内展标准卡片）
    bool sideDock = false;
    bool sideRight = false;
    bool sideExpanded = false;
    bool sideStackUp = false;     // 下半屏展开时自动向上堆叠，防止越过任务栏
    bool sidePreview = false;     // 拖动接近屏边 <24dp 时的半透明磁吸预览轮廓
    bool sideHiddenStrip = false; // 侧边右键隐藏：紧贴当前侧边边缘的竖向蓝色隐藏微条（6x72dp）
    bool topSnapPreview = false;  // 从侧边拖回屏幕顶部时在顶部显示的半透明蓝色预定位轮廓框
    float sideExpandMix = 0.f;    // 0 = 极窄贴边竖胶囊，1 = 横向 Tier M/L 标准卡片（弹簧 Morph）
    float sideHideMix = 0.f;      // 0 = 正常竖胶囊，1 = 侧边蓝色隐藏微条（弹簧隐藏/还原动画）
    Box sideMorphBox{};           // 四轴独立弹簧实时插值壳体矩形
    float sideMorphRadius = 18.f; // 弹簧实时圆角
    Box sideCapsule{}, sideCard{};
    persistent::Shape persistentShape = persistent::Shape::TierS_Single;
    std::vector<persistent::StripTile> stripTiles;
    int stripOverflowCount = 0;
    int stripHoverTile = -1;
    persistent::PillBarLayout pillBarLayout;
    int pillHoverGroup = -1;
    int pillHoverZone = -1;
    bool stripPinned = false;
    float stripOpacity = 1.f;
    int pagerIndex = 0, pagerTotal = 0;
    float pagerDotsAlpha = 0.f;
    bool edgePeekHovered = false;
    bool shelfDragHover = false;
    int shelfScroll = 0;
    int shelfHoverChip = -1;
    bool focusVisible = false;
    Box focusRect{};
    float focusRadius = 10.f;
    float textScale = 1.f;
    bool highContrast = false;
    uint32_t highContrastEpoch = 0;
    Control hover = Control::none, pressed = Control::none;
};

class Renderer {
public:
    Renderer();
    ~Renderer();
    void ResumeRenderer(HWND window, UINT dpi, const Renderer* anchor = nullptr, float surfaceWidth = canvasWidth,
                        float surfaceHeight = canvasHeight);
    void SuspendRenderer();
    void PauseRenderer();
    void ResetRenderer();
    bool draw(const Frame& frame);
    float compactWidth(const Frame& frame);
    float measureTextWidthDip(std::wstring_view text, float fontSize = 11.5f) const;
    std::wstring preview(const Frame& frame, const std::optional<ProgressPreview>& progress);
    bool active() const { return resources != nullptr; }
    bool hasActiveButtonSprings() const noexcept;

private:
    struct Resources;
    struct Device;
    std::unique_ptr<Device> retainedDevice;
    std::unique_ptr<Resources> resources;
    bool paused = false;
    unsigned captured = 0;
};

inline void check(HRESULT result, std::source_location location = std::source_location::current()) {
    if (FAILED(result)) {
        std::fprintf(stderr, "%s:%u failed (0x%08lX)\n", location.file_name(), location.line(),
                     static_cast<unsigned long>(result));
        throw result;
    }
}
} // namespace island
