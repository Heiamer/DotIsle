#pragma once

#include <cstdint>
#include <optional>
#include <string>
#include <string_view>

namespace island::desktop_widget {

/// 桌面小组件强类型按钮动作枚举（消除魔法数字错配，纯 C++23 无平台依赖）。
enum class WidgetActionId : int {
    None = 0,
    HydrationRecord = 3,    ///< 饮水打卡 +1（发送 hydrationRecord 命令）
    FocusToggle = 6,        ///< 专注/番茄钟开始或暂停切换
    WhiteNoiseToggle = 10,  ///< 白噪音播放/暂停切换
    VolumeMuteToggle = 13,  ///< 系统音量静音切换
    SettingsDisplay = 14,   ///< 打开显示设置（ms-settings:display）
    SettingsSystem = 15,    ///< 打开系统设置主页（ms-settings:）
    SettingsNetwork = 16,   ///< 打开网络设置（ms-settings:network）
    SettingsBluetooth = 17, ///< 打开蓝牙设置（ms-settings:bluetooth）
    MediaPrevious = 18,     ///< 媒体上一首
    MediaToggle = 19,       ///< 媒体播放/暂停切换
    MediaNext = 20,         ///< 媒体下一首
    SettingsClipboard = 21, ///< 打开剪贴板设置（ms-settings:clipboard）
    SettingsPowerSleep = 22,///< 打开电源与睡眠设置（ms-settings:powersleep）
    OpenTaskManager = 23,   ///< 打开 Windows 任务管理器（Taskmgr.exe）
    FocusReset = 25,        ///< 专注/番茄钟重置
};

/// 判定整数编号是否为合法且已注册的桌面小组件动作（严格拒绝未知或 None 编号）。
constexpr bool isValidWidgetActionId(int raw) noexcept {
    switch (raw) {
    case static_cast<int>(WidgetActionId::HydrationRecord):
    case static_cast<int>(WidgetActionId::FocusToggle):
    case static_cast<int>(WidgetActionId::WhiteNoiseToggle):
    case static_cast<int>(WidgetActionId::VolumeMuteToggle):
    case static_cast<int>(WidgetActionId::SettingsDisplay):
    case static_cast<int>(WidgetActionId::SettingsSystem):
    case static_cast<int>(WidgetActionId::SettingsNetwork):
    case static_cast<int>(WidgetActionId::SettingsBluetooth):
    case static_cast<int>(WidgetActionId::MediaPrevious):
    case static_cast<int>(WidgetActionId::MediaToggle):
    case static_cast<int>(WidgetActionId::MediaNext):
    case static_cast<int>(WidgetActionId::SettingsClipboard):
    case static_cast<int>(WidgetActionId::SettingsPowerSleep):
    case static_cast<int>(WidgetActionId::OpenTaskManager):
    case static_cast<int>(WidgetActionId::FocusReset):
        return true;
    default:
        return false;
    }
}

/// 将整数安全转换为强类型动作枚举；未知或非法编号严格返回 std::nullopt，严禁静默回退。
constexpr std::optional<WidgetActionId> widgetActionFromInt(int raw) noexcept {
    if (!isValidWidgetActionId(raw)) {
        return std::nullopt;
    }
    return static_cast<WidgetActionId>(raw);
}

/// 将强类型动作枚举转为整型编号。
constexpr int toWidgetActionInt(WidgetActionId id) noexcept {
    return static_cast<int>(id);
}

/// 构造声明式 UI 节点使用的动作命中标签（如 "action:10"）；非法或 None 返回空串。
inline std::string makeWidgetActionHitTag(WidgetActionId id) {
    const int raw = toWidgetActionInt(id);
    if (!isValidWidgetActionId(raw)) {
        return {};
    }
    return "action:" + std::to_string(raw);
}

/// 严格解析 "action:<id>" 命中标签为强类型动作枚举。
/// 拒绝前缀不匹配、空编号、非纯十进制数字、溢出或未注册动作编号。
constexpr std::optional<WidgetActionId> parseWidgetActionHitTag(std::string_view tag) noexcept {
    constexpr std::string_view kPrefix = "action:";
    if (tag.size() <= kPrefix.size() || tag.substr(0, kPrefix.size()) != kPrefix) {
        return std::nullopt;
    }
    const std::string_view digits = tag.substr(kPrefix.size());
    if (digits.empty() || digits.size() > 9) {
        return std::nullopt;
    }
    std::int64_t acc = 0;
    for (char ch : digits) {
        if (ch < '0' || ch > '9') {
            return std::nullopt;
        }
        acc = acc * 10 + static_cast<std::int64_t>(ch - '0');
        if (acc > 1000000) {
            return std::nullopt;
        }
    }
    return widgetActionFromInt(static_cast<int>(acc));
}

} // namespace island::desktop_widget
