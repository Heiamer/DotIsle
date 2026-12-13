#pragma once
#include <windows.h>
#include <memory>
#include <cstdio>
#include <source_location>
#include "music.h"
#include "activity.h"

namespace island {
constexpr float canvasWidth = 840, canvasHeight = 260, top = 14;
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
    float age = 0, rippleAge = 2, progress = 78.f/216;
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
    bool taskbar = false, taskbarLight = false, taskbarHovered = false, taskbarExpanded = false;
    Box taskbarCapsule{}, taskbarCard{};
    persistent::Shape persistentShape = persistent::Shape::TierS_Single;
    std::vector<persistent::StripTile> stripTiles;
    int stripOverflowCount = 0;
    int stripHoverTile = -1;
    bool stripPinned = false;
    float stripOpacity = 1.f;
    int pagerIndex = 0, pagerTotal = 0;
    float pagerDotsAlpha = 0.f;
    bool edgePeekHovered = false;
    Control hover = Control::none, pressed = Control::none;
};

class Renderer {
public:
    Renderer();
    ~Renderer();
    void ResumeRenderer(HWND window, UINT dpi, const Renderer* anchor = nullptr, float surfaceWidth = canvasWidth, float surfaceHeight = canvasHeight);
    void SuspendRenderer();
    void TrimMemory();
    void draw(const Frame& frame);
    float compactWidth(const Frame& frame);
    std::wstring preview(const Frame& frame,const std::optional<ProgressPreview>& progress);
    bool active() const { return resources != nullptr; }
private:
    struct Resources;
    std::unique_ptr<Resources> resources;
    unsigned captured = 0;
};

inline void check(HRESULT result, std::source_location location = std::source_location::current()) {
    if (FAILED(result)) {
        std::fprintf(stderr,"%s:%u failed (0x%08lX)\n",location.file_name(),location.line(),static_cast<unsigned long>(result));
        throw result;
    }
}
}
