#pragma once

#include "yoga_skia_ui.h"

#include <windows.h>

#include <cstdint>
#include <string>
#include <vector>

namespace island::skia_widgets {

inline constexpr int kMissing = -1000;

struct TodoEntry {
    std::string id;
    std::string title;
    std::string timeText;
    bool done = false;
};

struct QuotaEntry {
    std::string name;
    std::string detail;
    float remainingPct = 0.f; // 0..100
};

struct DeviceBatteryEntry {
    std::string name;
    int percent = -1; // 0..100
    bool charging = false;
};

struct HourlyForecast {
    std::string label;
    int temp = 0;
    int code = 0;
    bool day = true;
};

struct DailyForecast {
    std::string label;
    int low = 0;
    int high = 0;
    int code = 0;
};

/// 小组件渲染所需的数据快照，不依赖 WinRT 与 D2D
struct WidgetSnapshot {
    std::wstring kind;
    std::wstring size;
    std::wstring material = L"solidDark";
    float opacity = 1.f;
    bool systemDark = false;
    desktop_glass::GlassParams glassParams{};
    desktop_glass::MonetPalette monet{};
    const desktop_glass::BgraImage* backdrop = nullptr;
    SYSTEMTIME now{};

    // 待办
    std::vector<TodoEntry> todos;

    // 时钟表盘：classic / minimal / square / digitalRim
    std::string clockFace = "classic";

    // 专注计时
    bool focusActive = false;
    bool focusRunning = false;
    float focusProgress = 0.f;
    int focusMinutes = 25;
    std::string focusClock;
    std::string focusPhase;

    // 天气；数值缺失时 hasWeather 为 false，湿度与体感缺失为 -1000
    bool hasWeather = false;
    std::string weatherCity;
    int weatherTemp = 0;
    bool hasWeatherRange = false;
    int weatherHigh = 0;
    int weatherLow = 0;
    int weatherFeels = kMissing;
    int weatherHumidity = kMissing;
    int weatherCode = 0;
    bool weatherIsDay = true;
    std::vector<HourlyForecast> weatherHourly;
    std::vector<DailyForecast> weatherDaily;

    // 音乐与黑胶
    bool hasMusic = false;
    bool musicPlaying = false;
    std::string musicTitle;
    std::string musicArtist;
    double musicPosition = 0.0;
    double musicDuration = 0.0;
    const desktop_glass::BgraImage* albumArt = nullptr;

    // 桌面相框
    const desktop_glass::BgraImage* photoImage = nullptr;
    std::string photoCaption;

    // 杂志日签
    std::string quoteText;
    std::string quoteAuthor;

    // 系统状态，-1 表示暂无读数
    float cpuPct = -1.f;
    float memPct = -1.f;
    float gpuPct = -1.f;
    float diskPct = -1.f;
    std::vector<float> cpuHistory;

    // AI 额度
    std::vector<QuotaEntry> quotas;

    // 无线设备电量
    std::vector<DeviceBatteryEntry> devices;

    // 实时网速（KiB/s），-1 表示暂无读数
    float netDownKbps = -1.f;
    float netUpKbps = -1.f;
    std::vector<float> netDownHistory;
    std::vector<float> netUpHistory;

    // 快捷开关：wifi / bluetooth / mute / focus / display / power
    std::string toggleKind = "wifi";
};

/// 判断该 kind 是否由 Skia + Yoga 渲染
bool isSkiaWidgetKind(std::wstring_view kind) noexcept;

/// 渲染指定小组件至预乘 BGRA 缓冲
bool renderSkiaWidget(
    float dipW,
    float dipH,
    float dpiScale,
    const WidgetSnapshot& snap,
    std::vector<uint8_t>& outBgra,
    uint32_t& outPxW,
    uint32_t& outPxH,
    std::vector<skia_ui::HitBox>* outHits = nullptr);

} // namespace island::skia_widgets
