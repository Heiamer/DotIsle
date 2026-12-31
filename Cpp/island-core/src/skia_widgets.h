#pragma once

#include "yoga_skia_ui.h"
#include "async_asset_cache.h"
#include "accessibility_contrast_core.h"
#include "macos_widget_telemetry_core.h"
#include "macos_widget_layout_core.h"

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

struct StorageDiskEntry {
    std::string drive;
    float usedGb = 0.f;
    float totalGb = 0.f;
    float usedPct = 0.f;
};

struct WorldCityEntry {
    std::string name;
    int hour = 0;
    int minute = 0;
    int diffHours = 0;
    bool isDay = true;
    bool valid = true;
};

struct AiAgentEntry {
    std::string id;
    std::string agentId;     // "claude" | "codex" | "gemini" | "antigravity" | "cursor"
    std::string displayName;
    std::string project;
    std::string status;      // "running" | "thinking" | "tool_use" | "waiting_approval" | "stale"
    std::string detail;      // 当前工具/审批说明
    bool waitingApproval = false;
};

/// 小组件渲染所需的数据快照，不依赖 WinRT 与 D2D（全量 Skia+Yoga 通用）
struct WidgetSnapshot {
    std::wstring kind;
    std::wstring size;
    std::wstring material = L"solidDark";
    std::wstring cardColor; ///< 彩色动态卡可选自定义颜色（留空为自动语义色，支持 #RRGGBB 或预设键）
    float opacity = 1.f;
    bool systemDark = false;
    bool systemHighContrast = false;
    island::accessibility::contrast::HighContrastPalette highContrastPalette{};
    desktop_glass::GlassParams glassParams{};
    desktop_glass::MonetPalette monet{};
    const desktop_glass::BgraImage* backdrop = nullptr;
    desktop_glass::CursorHighlight cursorHighlight{};
    int stackSize = 1;
    int stackIndex = 0;
    SYSTEMTIME now{};
    std::string widgetTitle;

    // 待办与效率统计
    std::vector<TodoEntry> todos;
    int todosDoneCount = 0;
    int todosTotalCount = 0;

    // 时钟表盘与世界时钟
    std::string clockFace = "classic";
    bool clockShowSeconds = false;
    bool clockHour12 = false;
    std::vector<WorldCityEntry> worldCities;

    // 专注计时与统计
    bool focusActive = false;
    bool focusRunning = false;
    float focusProgress = 0.f;
    int focusMinutes = 25;
    std::string focusClock;
    std::string focusPhase;
    int focusTodayMinutes = -1;
    int screenTimeTodayMinutes = -1;
    int focusGoalMinutes = 60;

    // 饮水打卡与每日习惯
    int hydrationDrankMl = -1;
    int hydrationGoalMl = 2000;
    int habitCount = 0;
    int habitGoal = 1;
    std::string habitTitle;

    // 白噪音
    bool whiteNoisePlaying = false;
    std::string whiteNoiseTitle;

    // 便签 / 纪念日 / 倒计时 / 日程
    std::string noteTitle;
    std::string noteText;
    std::string eventTitle;
    std::string eventDate;
    std::string eventLeftText;
    int eventDaysDelta = 0;
    bool hasEventDate = false;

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
    std::string weatherSunrise;
    std::string weatherSunset;
    int weatherSunriseMin = -1;
    int weatherSunsetMin = -1;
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
    const async_cache::DecodedBgraImage* photoImage = nullptr;
    std::string photoCaption;

    // 杂志日签
    std::string quoteText;
    std::string quoteAuthor;

    // 系统状态，-1 表示暂无读数
    float cpuPct = -1.f;
    float memPct = -1.f;
    float gpuPct = -1.f;
    float diskPct = -1.f;
    float cpuTempC = -1.f;
    float gpuTempC = -1.f;
    float diskReadKbps = -1.f;
    float diskWriteKbps = -1.f;
    float netPingMs = -1.f;
    uint64_t uptimeSec = 0;
    std::vector<float> cpuHistory;
    std::vector<float> memHistory;
    std::vector<float> gpuHistory;
    std::vector<float> diskHistory;
    std::vector<float> cpuTempHistory;

    // 本机电量与存储空间
    int hostBatteryPct = -1;
    bool hostBatteryCharging = false;
    std::vector<StorageDiskEntry> storageDisks;

    // AI 额度与 AI Agent 实时会话看板
    std::vector<QuotaEntry> quotas;
    std::vector<AiAgentEntry> aiAgents;

    // 无线设备电量
    std::vector<DeviceBatteryEntry> devices;

    // 实时网速（KiB/s），-1 表示暂无读数
    float netDownKbps = -1.f;
    float netUpKbps = -1.f;
    std::vector<float> netDownHistory;
    std::vector<float> netUpHistory;

    // 剪贴板 / 文件暂存 / 应用文件夹 / 快捷启动 / 音量亮度 / 快捷开关
    std::vector<std::string> clipboardItems;
    std::string clipboardKind;
    int shelfFileCount = 0;
    std::vector<std::string> appFolderItems;
    int appFolderGridSide = 2;
    std::string launcherTarget;
    std::string dropzoneFolder;
    int systemVolumePct = -1;
    bool systemMuted = false;
    int systemBrightnessPct = -1;
    std::string toggleKind = "wifi";

    // 声明式原生小组件描述 JSON、持久化运行态 JSON 与用户配置覆盖 JSON（供 kind == L"declarative" 或声明式插件使用）
    std::string declarativeSpecJson;
    std::string declarativeStateJson;
    std::string declarativeSettingsJson;
};

/// 该组件种类是否由 Skia + Yoga 渲染器负责
bool isSkiaWidgetKind(std::wstring_view kind) noexcept;

/// 渲染小组件到预乘 BGRA 缓冲；成功返回 true，同时返回以 DIP 计数的点击命中盒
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
