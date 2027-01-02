#pragma once
#include <windows.h>
#include <cstdint>
#include <memory>
#include <optional>
#include <cstdio>
#include <source_location>
#include "music.h"
#include "activity.h"

namespace island {
constexpr float canvasWidth = 1240, canvasHeight = 360, top = 14;
constexpr float previewWidth = 560, layoutPadding = 20;
struct Satellite {
    static constexpr float gap = 8, radius = 21;
    static float center(float width) { return (canvasWidth+width)/2+gap+radius; }
    static bool contains(float width,float xpos,float ypos) {
        return std::hypot(xpos-width-gap-radius,ypos-radius)<=radius;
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
    float age = 0, rippleAge = 2, progress = 78.f/216;
    MusicCardMode musicCardMode = MusicCardMode::Split;
    MusicCardMode prevMusicCardMode = MusicCardMode::Split;
    float musicModeMix = 1.f;   // 音乐展开卡三模式平滑过渡进度 [0.0, 1.0]
    float lyricsHoverMix = 0.f; // 纯歌词模式鼠标悬停浮层渐显进度 [0.0, 1.0]
    std::array<float, 5> musicPulse{};
    float steadyTime = 0.f; // 单调递增时钟相位（秒），供循环扫光等持续动效使用，绝不随交互重置跳帧
    bool alternate = false, playing = true, dual = false;
    bool liked = false, muted = false, bottom = false, layoutPreview = false;
    bool hiddenStrip = false;
    bool workbenchOpen = false, workbenchPinned = false, workbenchEditing = false, workbenchPending = false;
    bool workbenchPreviewed = false;
    WorkbenchView workbenchView{};
    WorkbenchPage workbenchPreviousPage = WorkbenchPage::home;
    float workbenchPageMix = 1.f; // 宿主提供已缓动的 0 到 1 页签过渡进度。
    unsigned workbenchSelectionStart = 0, workbenchSelectionEnd = 0;
    bool workbenchCaretVisible = false;
    std::wstring workbenchDraft, workbenchMessage;
    std::wstring workbenchActionMessage;
    Box workbenchEntry{}; // 宿主提供独立启动按钮在当前帧画布中的矩形，为空时不绘制。
    bool morphActive = false;
    float stripMix = 0.f, miniMix = 0.f, cardMix = 0.f;
    float classicAlpha = 1.f, miniAlpha = 0.f, cardAlpha = 0.f;
    bool hasCursor = false;
    float cursorX = 0.f, cursorY = 0.f;
    float switchOffset = 0;
    int todoScroll = 0, todoHoverRow = -1;
    float shelfScrollX = 0.f;
    int shelfHoverItem = -1, shelfHoverDelete = -1;
    bool shelfDragHover = false;
    bool taskbar = false, taskbarLight = false, taskbarHovered = false, taskbarExpanded = false;
    bool taskbarShowControls = true;
    Box taskbarCapsule{}, taskbarCard{};
    // 侧边吸附方案一（36x168 / 36x120 / 36x88 极窄竖胶囊 + 横向内展标准卡片）
    bool sideDock = false;
    bool sideRight = false;
    bool sideExpanded = false;
    bool sideStackUp = false; // 下半屏展开时自动向上堆叠，防止越过任务栏
    bool sidePreview = false; // 拖动接近屏边 <24dp 时的半透明磁吸预览轮廓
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
    bool stripPinned = false;
    float stripOpacity = 1.f;
    float musicVisibility = 1.f;
    int pagerIndex = 0, pagerTotal = 0;
    float pagerDotsAlpha = 0.f;
    bool edgePeekHovered = false;
    Control hover = Control::none, pressed = Control::none;
    // 无障碍键盘焦点环（画布 DIP 坐标；默认 false，常态零绘制变动）
    bool hasFocusRect = false;
    Box focusRect{};
    float focusRectRadius = 10.f;
    // Windows 系统高对比度模式与系统颜色方案（默认 false，常态零视觉变动）
    bool highContrast = false;
    uint32_t hcWindowBg = 0x000000u;
    uint32_t hcWindowText = 0xFFFFFFu;
    uint32_t hcHighlight = 0x1AEBFFu;
    uint32_t hcHighlightText = 0x000000u;
    uint32_t hcButtonFace = 0x000000u;
    uint32_t hcButtonText = 0xFFFFFFu;
    uint32_t hcDisabledText = 0x3FF23Fu;

    float audioPulse(size_t bar = 2) const noexcept {
        return playing && activity && activity->animation && !activity->persistent.reducedMotion &&
            (!activity->idleState.stopMediaAnimation || (live && live->playing)) ? musicPulse[bar] : 0.f;
    }
};

struct OffscreenPixelBuffer {
    UINT width = 0;
    UINT height = 0;
    std::vector<uint8_t> bgra;
    bool usingWarp = false;
};

class Renderer {
public:
    static constexpr UINT asyncAssetReadyMessage = WM_APP + 58;
    Renderer();
    ~Renderer();
    void ResumeRenderer(HWND window, UINT dpi, const Renderer* sharedDevice = nullptr, float surfaceWidth = canvasWidth, float surfaceHeight = canvasHeight, bool bottomHint = false);
    void ResumeRendererWarp(HWND window, UINT dpi, float surfaceWidth = canvasWidth, float surfaceHeight = canvasHeight);
    void SuspendRenderer();
    void PauseRenderer();
    void ResetRenderer();
    static void notifySystemAccentChanged(unsigned rgb) noexcept;
    static void invalidateSystemAccent() noexcept;
    static void shutdownAsyncWorkers() noexcept;
    static void shutdownThreadDispatcherQueue() noexcept;
    bool draw(const Frame& frame);
    bool fadeLastFrame(float opacity) noexcept;
    bool lyricTransitionActive() const noexcept;
    bool lyricParticlesActive(const Frame& frame) const noexcept;
    bool glowFading() const noexcept;
    OffscreenPixelBuffer renderLyricTransitionWarp(const Frame& before, const Frame& after, float seconds, UINT dpi, float wordAt = -1.f);
    OffscreenPixelBuffer renderOffscreenWarp(const Frame& frame, UINT dpi = 96, float surfaceWidth = canvasWidth, float surfaceHeight = canvasHeight);
    float compactWidth(const Frame& frame);
    std::wstring preview(const Frame& frame,const std::optional<ProgressPreview>& progress);
    std::wstring motionPreview(Frame& sample, bool demo);
    void releaseMotionPreview();
    bool active() const { return resources != nullptr; }
    HRESULT deviceRemovedReason() const noexcept;
    bool usingWarp() const noexcept;
    bool shouldRetryHardwareRecovery(uint64_t nowMs) const noexcept;
    std::optional<uint64_t> nextHardwareRecoveryMs(uint64_t nowMs) const noexcept;
private:
    struct Resources;
    struct Device;
    struct HardwareRetry;
    std::unique_ptr<Device> retainedDevice;
    std::unique_ptr<Resources> resources, motionSnapshot;
    std::unique_ptr<HardwareRetry> hwRetry;
    bool paused = false;
    unsigned captured = 0;
};

inline void check(HRESULT result, std::source_location location = std::source_location::current()) {
    if (FAILED(result)) {
        std::fprintf(stderr,"%s:%u failed (0x%08lX)\n",location.file_name(),location.line(),static_cast<unsigned long>(result));
        throw result;
    }
}
}
