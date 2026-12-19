#include "cc/widget_catalog.h"

#include <algorithm>
#include <cmath>

namespace dotisle::cc {

namespace {

bool equalsIgnoreCase(std::string_view a, std::string_view b) noexcept {
    if (a.size() != b.size()) return false;
    for (std::size_t i = 0; i < a.size(); ++i) {
        const char ca = (a[i] >= 'A' && a[i] <= 'Z') ? static_cast<char>(a[i] + 32) : a[i];
        const char cb = (b[i] >= 'A' && b[i] <= 'Z') ? static_cast<char>(b[i] + 32) : b[i];
        if (ca != cb) return false;
    }
    return true;
}

} // namespace

void DesktopWidgetItem::clamp() {
    size = resolveWidgetSizeForKind(kind, size);
    material = normalizeWidgetMaterial(material, true);
    opacity = std::clamp(opacity, 0.05, 1.0);
    scale = std::clamp(scale, 0.75, 2.0);
    x = std::clamp(x, -3840, 7680);
    y = std::clamp(y, -2160, 4320);
}

JsonValue DesktopWidgetItem::toJson() const {
    JsonValue obj = raw.isObject() ? raw : JsonValue::object();
    obj.set("id", id);
    obj.set("kind", kind);
    obj.set("size", resolveWidgetSizeForKind(kind, size));
    obj.set("material", normalizeWidgetMaterial(material, true));
    obj.set("opacity", std::clamp(opacity, 0.05, 1.0));
    obj.set("scale", std::clamp(scale, 0.75, 2.0));
    obj.set("x", x);
    obj.set("y", y);
    obj.set("hidden", hidden);
    obj.set("locked", locked);

    if (!displayId.empty()) {
        JsonValue pos = JsonValue::object();
        if (const auto* existing = obj.find("displayPosition"); existing && existing->isObject()) {
            pos = *existing;
        }
        pos.set("display", displayId);
        obj.set("displayPosition", std::move(pos));
    } else if (auto* existing = obj.findMut("displayPosition"); existing && existing->isObject()) {
        existing->set("display", "");
    }

    if (!stackId.empty()) {
        obj.set("stackId", stackId);
        obj.set("stackOrder", stackOrder);
    }
    return obj;
}

DesktopWidgetItem DesktopWidgetItem::fromJson(const JsonValue& obj, bool darkDefault) {
    DesktopWidgetItem item{};
    if (!obj.isObject()) return item;
    item.raw = obj;

    if (const auto* v = obj.find("id"); v && v->isString()) item.id = v->asString();
    if (const auto* v = obj.find("kind"); v && v->isString() && !v->asString().empty()) {
        item.kind = v->asString();
    }
    if (const auto* v = obj.find("size"); v && v->isString()) {
        item.size = normalizeWidgetSize(v->asString());
    } else if (const auto* entry = findWidgetCatalogEntry(item.kind)) {
        item.size = std::string(entry->defaultSize);
    }
    if (const auto* v = obj.find("material"); v && v->isString()) {
        item.material = normalizeWidgetMaterial(v->asString(), darkDefault);
    } else {
        item.material = darkDefault ? "solidDark" : "solidLight";
    }
    const bool hasScale = (obj.find("scale") != nullptr && obj.find("scale")->isNumber());
    if (const auto* v = obj.find("opacity"); v && v->isNumber()) {
        double op = v->asNumber();
        // Legacy migration rule matching Go pages_widgets.go & desktop_bridge.cpp
        if (!hasScale && std::abs(op - 0.88) < 0.001) {
            op = 1.0;
        }
        item.opacity = op;
    }
    if (hasScale) {
        item.scale = obj.find("scale")->asNumber();
    }
    if (const auto* v = obj.find("x"); v && v->isNumber()) {
        item.x = static_cast<int>(std::lround(v->asNumber()));
    }
    if (const auto* v = obj.find("y"); v && v->isNumber()) {
        item.y = static_cast<int>(std::lround(v->asNumber()));
    }
    if (const auto* dp = obj.find("displayPosition"); dp && dp->isObject()) {
        if (const auto* d = dp->find("display"); d && d->isString()) {
            item.displayId = d->asString();
        }
    }
    if (const auto* v = obj.find("hidden"); v && v->isBool()) item.hidden = v->asBool();
    if (const auto* v = obj.find("locked"); v && v->isBool()) item.locked = v->asBool();
    if (const auto* v = obj.find("stackId"); v && v->isString()) item.stackId = v->asString();
    if (const auto* v = obj.find("stackOrder"); v && v->isNumber()) {
        item.stackOrder = static_cast<int>(std::lround(v->asNumber()));
    }
    item.clamp();
    return item;
}

const std::vector<WidgetCatalogEntry>& widgetCatalog() {
    static const std::vector<WidgetCatalogEntry> kCatalog = {
        // 1. Clock & Calendar / Schedule / Productivity (17)
        {"clock", "时钟", "等宽数字主时分与秒针刻度周长表盘", WidgetCategory::ClockCalendar, "small", IconId::Clock,
         WidgetPreviewArchetype::ClockDial, true},
        {"analogClock", "模拟表盘", "经典极简指针表盘与圆润超椭圆刻度", WidgetCategory::ClockCalendar, "small",
         IconId::Clock, WidgetPreviewArchetype::ClockDial, false},
        {"worldClock", "世界时钟", "多城市昼夜双色迷你表盘同步对照", WidgetCategory::ClockCalendar, "medium",
         IconId::Clock, WidgetPreviewArchetype::ClockDial, true},
        {"calendar", "日历", "今日日期大字强调与本月日历速览", WidgetCategory::ClockCalendar, "small", IconId::Calendar,
         WidgetPreviewArchetype::CalendarGrid, true},
        {"miniCalendar", "极简周历", "紧凑一周日期条与当前日期高亮胶囊", WidgetCategory::ClockCalendar, "medium",
         IconId::Calendar, WidgetPreviewArchetype::CalendarGrid, false},
        {"today", "今日概览", "聚合今日日期、待办数量与专注计时状态", WidgetCategory::ClockCalendar, "medium",
         IconId::Calendar, WidgetPreviewArchetype::CalendarGrid, false},
        {"schedule", "日程倒计时", "追踪下一个关键截止时间与剩余倒数", WidgetCategory::ClockCalendar, "medium",
         IconId::Calendar, WidgetPreviewArchetype::CalendarGrid, false},
        {"todos", "待办", "桌面轻量待办清单，一目了然掌握进度", WidgetCategory::ClockCalendar, "medium", IconId::Check,
         WidgetPreviewArchetype::CalendarGrid, true},
        {"focus", "专注计时", "实时同步灵动岛专注计时与剩余进度环", WidgetCategory::ClockCalendar, "medium",
         IconId::Clock, WidgetPreviewArchetype::ClockDial, false},
        {"pomodoro", "极简番茄钟", "一键启动 25 分钟沉浸番茄工作周期", WidgetCategory::ClockCalendar, "medium",
         IconId::Clock, WidgetPreviewArchetype::ClockDial, false},
        {"focusStats", "专注统计", "统计今日与本周专注时长与目标完成度", WidgetCategory::ClockCalendar, "medium",
         IconId::Sparkles, WidgetPreviewArchetype::SystemRings, false},
        {"screenTime", "用机时长", "温和记录每日电脑使用时长与节奏分布", WidgetCategory::ClockCalendar, "medium",
         IconId::Monitor, WidgetPreviewArchetype::SystemRings, false},
        {"anniversary", "纪念日倒数", "记录重要纪念日的天数累计与临近提醒", WidgetCategory::ClockCalendar, "medium",
         IconId::Calendar, WidgetPreviewArchetype::CalendarGrid, false},
        {"countdown", "事件倒计时", "为发布日、考试或旅行保留清晰倒数天数", WidgetCategory::ClockCalendar, "medium",
         IconId::Clock, WidgetPreviewArchetype::CalendarGrid, false},
        {"yearProgress", "年度进度", "以极简比例条呈现本年已度过的时光", WidgetCategory::ClockCalendar, "medium",
         IconId::Calendar, WidgetPreviewArchetype::CalendarGrid, false},
        {"habitTracker", "每日习惯打卡", "记录每日微习惯连续打卡与达成进度", WidgetCategory::ClockCalendar, "medium",
         IconId::Check, WidgetPreviewArchetype::CalendarGrid, false},
        {"waterGoal", "饮水打卡", "直观追踪每日饮水毫升数与快捷加一杯", WidgetCategory::ClockCalendar, "medium",
         IconId::Opacity, WidgetPreviewArchetype::SystemRings, false},

        // 2. Music & Desktop Aesthetics (8)
        {"music", "音乐", "封面光影、实时歌名与桌面播放控制条", WidgetCategory::MusicDesktop, "medium", IconId::Music,
         WidgetPreviewArchetype::MusicWave, true},
        {"whiteNoise", "白噪音氛围", "桌面一键开关雨声、海浪与咖啡馆环境音", WidgetCategory::MusicDesktop, "medium",
         IconId::Music, WidgetPreviewArchetype::MusicWave, false},
        {"volumeSlider", "音量与亮度", "粗轨胶囊直调系统主音量与屏幕亮度", WidgetCategory::MusicDesktop, "small",
         IconId::System, WidgetPreviewArchetype::MusicWave, false},
        {"photoFrame", "桌面相框", "本地相册轮播，采用纯白/曜石超椭圆画框", WidgetCategory::MusicDesktop, "small",
         IconId::Palette, WidgetPreviewArchetype::MusicWave, true},
        {"quote", "杂志日签", "每日精选短句或自定义桌搭语录排版卡片", WidgetCategory::MusicDesktop, "medium",
         IconId::Sparkles, WidgetPreviewArchetype::CalendarGrid, false},
        {"note", "便签", "随手记下灵感、备忘与临时片段常驻桌面", WidgetCategory::MusicDesktop, "medium",
         IconId::Widgets, WidgetPreviewArchetype::CalendarGrid, true},
        {"appFolder", "应用文件夹", "2×2 或 3×3 网格收纳常用软件快捷入口", WidgetCategory::MusicDesktop, "small",
         IconId::Widgets, WidgetPreviewArchetype::QuickMatrix, true},
        {"launcher", "快捷启动", "一键直达指定程序、项目目录或高频网页", WidgetCategory::MusicDesktop, "medium",
         IconId::Expand, WidgetPreviewArchetype::QuickMatrix, false},

        // 3. System Monitoring & Hardware (11)
        {"system", "系统状态", "CPU 与内存负载进度环及实时占用率", WidgetCategory::SystemMonitor, "medium", IconId::Cpu,
         WidgetPreviewArchetype::SystemRings, true},
        {"systemPro", "性能探针 Pro", "CPU、GPU 与内存多通道实时曲线微可视化", WidgetCategory::SystemMonitor, "medium",
         IconId::Cpu, WidgetPreviewArchetype::SystemRings, true},
        {"cpuTemp", "硬件温度", "开放式热力弧形仪表监测核心温度状态", WidgetCategory::SystemMonitor, "medium",
         IconId::Cpu, WidgetPreviewArchetype::SystemRings, false},
        {"diskSpeed", "磁盘读写", "实时展示当前磁盘吞吐速率与读写峰值", WidgetCategory::SystemMonitor, "medium",
         IconId::Cpu, WidgetPreviewArchetype::SystemRings, false},
        {"netSpeed", "实时网速", "上下行网络带宽速率与微型流量折线图", WidgetCategory::SystemMonitor, "medium",
         IconId::Cpu, WidgetPreviewArchetype::SystemRings, false},
        {"battery", "电量", "本机电池剩余电量、充电状态与续航估算", WidgetCategory::SystemMonitor, "medium",
         IconId::Cpu, WidgetPreviewArchetype::SystemRings, false},
        {"wireless", "无线设备电量", "同步蓝牙耳机、鼠标与键盘的剩余电量环", WidgetCategory::SystemMonitor, "medium",
         IconId::Integrations, WidgetPreviewArchetype::SystemRings, false},
        {"storage", "存储空间", "监测指定磁盘分区可用容量与占用比例", WidgetCategory::SystemMonitor, "medium",
         IconId::Cpu, WidgetPreviewArchetype::SystemRings, false},
        {"uptime", "系统运行时长", "记录本机自上次开机以来的连续运行时间", WidgetCategory::SystemMonitor, "medium",
         IconId::Clock, WidgetPreviewArchetype::SystemRings, false},
        {"activityRings", "效率三环", "三层同心缺口进度环呈现每日综合完成度", WidgetCategory::SystemMonitor, "small",
         IconId::Sparkles, WidgetPreviewArchetype::SystemRings, false},
        {"aiQuota", "AI 额度监控", "集中追踪多平台模型额度余量与重置倒计时", WidgetCategory::SystemMonitor, "medium",
         IconId::Sparkles, WidgetPreviewArchetype::SystemRings, true},

        // 4. Weather & Quick Tools (6)
        {"weather", "天气", "实时气温、天气图标与今日高低温范围条", WidgetCategory::WeatherTools, "medium",
         IconId::CloudSun, WidgetPreviewArchetype::WeatherSun, true},
        {"daylight", "昼夜日照", "地平线正弦波呈现日出日落与太阳当前轨迹", WidgetCategory::WeatherTools, "medium",
         IconId::CloudSun, WidgetPreviewArchetype::WeatherSun, false},
        {"quickDock", "控制矩阵", "Wi-Fi、蓝牙、静音与锁屏等高频快捷磁贴", WidgetCategory::WeatherTools, "medium",
         IconId::Widgets, WidgetPreviewArchetype::QuickMatrix, false},
        {"dropzone", "文件暂存台", "拖拽暂存常用文件，随时跨窗口取用与整理", WidgetCategory::WeatherTools, "medium",
         IconId::Expand, WidgetPreviewArchetype::QuickMatrix, false},
        {"shortcuts", "系统快捷", "一键截图、休眠、锁屏与桌面清理快捷入口", WidgetCategory::WeatherTools, "medium",
         IconId::System, WidgetPreviewArchetype::QuickMatrix, false},
        {"clipboard", "剪贴板速览", "浏览近期复制记录与固定常用文本片段", WidgetCategory::WeatherTools, "medium",
         IconId::Widgets, WidgetPreviewArchetype::QuickMatrix, false},
    };
    return kCatalog;
}

const WidgetCatalogEntry* findWidgetCatalogEntry(std::string_view kind) noexcept {
    for (const auto& entry : widgetCatalog()) {
        if (entry.kind == kind) return &entry;
    }
    return nullptr;
}

std::vector<const WidgetCatalogEntry*> filterWidgetCatalog(WidgetCategory category) {
    std::vector<const WidgetCatalogEntry*> out;
    const auto& all = widgetCatalog();
    out.reserve(all.size());
    for (const auto& entry : all) {
        if (category == WidgetCategory::All || entry.category == category) {
            out.push_back(&entry);
        }
    }
    return out;
}

std::size_t widgetCategoryCount(WidgetCategory category) noexcept {
    const auto& all = widgetCatalog();
    if (category == WidgetCategory::All) return all.size();
    std::size_t count = 0;
    for (const auto& entry : all) {
        if (entry.category == category) ++count;
    }
    return count;
}

std::string_view widgetCategoryLabel(WidgetCategory category) noexcept {
    switch (category) {
    case WidgetCategory::All:
        return "全部";
    case WidgetCategory::ClockCalendar:
        return "时钟与日程";
    case WidgetCategory::MusicDesktop:
        return "音乐与桌搭";
    case WidgetCategory::SystemMonitor:
        return "系统监控";
    case WidgetCategory::WeatherTools:
        return "天气与工具";
    }
    return "全部";
}

std::string widgetKindDisplayName(std::string_view kind) {
    if (const auto* entry = findWidgetCatalogEntry(kind)) {
        return std::string(entry->title);
    }
    if (kind == "hydration") return "饮水打卡";
    if (kind == "plugin") return "扩展插件组件";
    return std::string(kind);
}

std::string normalizeWidgetSize(std::string_view size) {
    if (size == "small" || size == "Small" || size == "2x2") return "small";
    if (size == "large" || size == "Large" || size == "4x4") return "large";
    return "medium";
}

bool widgetSupportsLargeSize(std::string_view kind) noexcept {
    if (kind == "plugin") return true;
    if (const auto* entry = findWidgetCatalogEntry(kind)) {
        return entry->supportsLarge;
    }
    return false;
}

int widgetSizeOptionCount(std::string_view kind) noexcept {
    return widgetSupportsLargeSize(kind) ? 3 : 2;
}

std::string resolveWidgetSizeForKind(std::string_view kind, std::string_view size) {
    std::string normalized = normalizeWidgetSize(size);
    if (normalized == "large" && !widgetSupportsLargeSize(kind)) {
        return "medium";
    }
    return normalized;
}

std::string_view widgetSizeGridLabel(std::string_view size) noexcept {
    if (size == "small" || size == "Small" || size == "2x2") return "2×2";
    if (size == "large" || size == "Large" || size == "4x4") return "4×4";
    return "4×2";
}

std::string_view widgetSizeShortLabel(std::string_view size) noexcept {
    if (size == "small" || size == "Small" || size == "2x2") return "小";
    if (size == "large" || size == "Large" || size == "4x4") return "特大";
    return "大";
}

std::pair<int, int> widgetSizeDimensions(std::string_view size) noexcept {
    // Matches island::surface_layout (pitch = 88, gap = 12, extent(n) = n * 88 - 12).
    if (size == "1x1") return {76, 76};
    if (size == "2x1") return {164, 76};
    if (size == "1x2") return {76, 164};
    if (size == "4x1") return {340, 76};
    if (size == "small" || size == "Small" || size == "2x2") return {164, 164};
    if (size == "large" || size == "Large" || size == "4x4") return {340, 340};
    return {340, 164};
}

std::string normalizeWidgetMaterial(std::string_view material, bool darkDefault) {
    if (material == "solidDark" || material == "solidLight") {
        return std::string(material);
    }
    if (material == "couiLight" || material == "m3eLight") {
        return "couiLight";
    }
    if (material == "couiDark" || material == "m3eDark") {
        return "couiDark";
    }
    return darkDefault ? "solidDark" : "solidLight";
}

bool isCouiWidgetMaterial(std::string_view material) noexcept {
    return material == "couiLight" || material == "couiDark";
}

int widgetMaterialIndex(std::string_view material) noexcept {
    if (material == "solidLight") return 1;
    if (material == "couiLight" || material == "m3eLight") return 2;
    if (material == "couiDark" || material == "m3eDark") return 3;
    return 0;
}

std::string_view widgetMaterialFromIndex(int index) noexcept {
    switch (index) {
    case 1:
        return "solidLight";
    case 2:
        return "couiLight";
    case 3:
        return "couiDark";
    default:
        return "solidDark";
    }
}

std::string_view widgetMaterialDisplayLabel(std::string_view material) noexcept {
    if (material == "solidLight") return "纯白极简";
    if (material == "couiLight" || material == "m3eLight") return "ColorOS 17 浅色";
    if (material == "couiDark" || material == "m3eDark") return "ColorOS 17 深色";
    return "纯黑曜石";
}

std::string resolveWidgetDisplayLabel(const std::vector<DisplayInfo>& displays, std::string_view savedDisplayId) {
    if (savedDisplayId.empty()) {
        for (const auto& d : displays) {
            if (d.primary && !d.label.empty()) return d.label;
        }
        return "主显示器";
    }
    for (const auto& d : displays) {
        if (equalsIgnoreCase(savedDisplayId, d.id) || equalsIgnoreCase(savedDisplayId, d.device)) {
            return d.label.empty() ? d.id : d.label;
        }
    }
    return "主显示器（回退）";
}

std::pair<int, int> computeSnapPosition(int cornerIndex, std::string_view size, double scale, int screenW,
                                        int screenH) noexcept {
    constexpr int kMargin = 28;
    constexpr int kTaskbar = 56;
    const auto [bw, bh] = widgetSizeDimensions(size);
    const double s = std::clamp(scale, 0.75, 2.0);
    const int w = static_cast<int>(std::lround(static_cast<double>(bw) * s));
    const int h = static_cast<int>(std::lround(static_cast<double>(bh) * s));
    const int rightX = std::max(kMargin, screenW - w - kMargin);
    const int bottomY = std::max(kMargin, screenH - h - kMargin - kTaskbar);

    switch (cornerIndex) {
    case 1:
        return {rightX, kMargin}; // Top-Right
    case 2:
        return {kMargin, bottomY}; // Bottom-Left
    case 3:
        return {rightX, bottomY}; // Bottom-Right
    default:
        return {kMargin, kMargin}; // Top-Left
    }
}

} // namespace dotisle::cc
