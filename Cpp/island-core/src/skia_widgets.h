#pragma once

#include "yoga_skia_ui.h"

#include <windows.h>

#include <cstdint>
#include <string>
#include <vector>

namespace island::skia_widgets {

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
    uint32_t colorRgb = 0x0A84FFu;
};

struct DeviceBatteryEntry {
    std::string name;
    int percent = -1; // 0..100
    bool charging = false;
};

struct QuickToggleEntry {
    std::string label;
    std::string iconKind; // "mute", "theme", "pin", "focus"
    bool active = false;
    uint32_t accentRgb = 0x0A84FFu;
};

/// 跨界纯 C++ 小组件快照数据（从 desktop_bridge.cpp 提取，彻底与 WinRT/D2D 解耦）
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
    int todosDoneCount = 0;

    // 专注计时
    bool focusRunning = false;
    int focusRemainingSec = 25 * 60;
    int focusTotalSec = 25 * 60;
    std::string focusPhase = "25 分钟专注 · 5 分钟休息";

    // 天气
    std::string weatherCity = "北京";
    int weatherTemp = 22;
    int weatherHigh = 26;
    int weatherLow = 15;
    int weatherFeels = 21;
    int weatherHumidity = 48;
    int weatherCode = 0;
    bool weatherIsDay = true;
    std::string weatherDesc = "晴朗";

    // 音乐 & 黑胶
    bool hasMusic = false;
    bool musicPlaying = false;
    std::string musicTitle;
    std::string musicArtist;
    std::string musicLyric;
    float musicProgress = 0.38f;
    const desktop_glass::BgraImage* albumArt = nullptr;

    // 桌面相框
    const desktop_glass::BgraImage* photoImage = nullptr;
    std::string photoCaption;

    // 杂志日签
    std::string quoteText;
    std::string quoteAuthor;

    // 系统状态
    float cpuPct = 24.f;
    float memPct = 52.f;
    float gpuPct = 18.f;
    float diskPct = 61.f;
    std::vector<float> cpuHistory;

    // AI 额度
    std::vector<QuotaEntry> quotas;

    // 无线设备电量
    std::vector<DeviceBatteryEntry> devices;

    // 实时网速（KB/s）
    float netDownKbps = 0.f;
    float netUpKbps = 0.f;
    std::vector<float> netDownHistory;
    std::vector<float> netUpHistory;

    // 极简微件开关
    std::vector<QuickToggleEntry> toggles;
};

/// 判断该 kind 是否由全新的 Skia + Yoga 声明式引擎渲染（全部 16 款全明星精品小组件）
bool isSkiaWidgetKind(std::wstring_view kind) noexcept;

/// 使用 Skia + SkSL + Yoga Flexbox 渲染指定小组件至预乘 BGRA 缓冲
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
