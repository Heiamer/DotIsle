#pragma once

// 纯 C++23 桌面布局包（Widget Deck）原子事务校验与光学玻璃字段归一化（零 Win32 依赖）。

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>

namespace island::widget_deck {

inline constexpr std::size_t kMaxDesktopWidgets = 48u;

enum class DeckApplyMode : std::uint8_t {
    Replace = 0,
    Append,
};

struct DeckApplyValidationResult {
    bool ok = false;
    std::size_t finalCount = 0;
    std::wstring errorMessage;
};

struct DeckApplyModeResolveResult {
    bool ok = false;
    DeckApplyMode mode = DeckApplyMode::Replace;
    std::wstring errorMessage;
};

[[nodiscard]] inline bool parseDeckApplyMode(std::wstring_view raw, DeckApplyMode& outMode) noexcept {
    if (raw.empty() || raw == L"replace") {
        outMode = DeckApplyMode::Replace;
        return true;
    }
    if (raw == L"append") {
        outMode = DeckApplyMode::Append;
        return true;
    }
    return false;
}

/// 解析 widgetDeckApply 的应用模式（以 "mode": "replace" | "append" 为权威字段）：
/// - 若 "mode" 显式存在且非空，仅接受 "replace" / "append"，非法字符串或非字符串类型明确报错；
/// - 若 "mode" 缺失或为空，防呆兼容读取布尔字段 "replace"（false -> Append, true -> Replace），
///   绝不允许 "replace": false 静默回落成替换；
/// - 若 "mode" 与 "replace" 同时显式存在且语义冲突，或 "replace" 非布尔值，均明确报错防止误删。
[[nodiscard]] inline DeckApplyModeResolveResult resolveDeckApplyMode(
    bool hasMode,
    bool modeIsString,
    std::wstring_view rawMode,
    bool hasReplace,
    bool replaceIsBool,
    bool replaceValue) {
    DeckApplyModeResolveResult res{};
    if (hasMode && !modeIsString) {
        res.errorMessage = L"布局包应用模式无效";
        return res;
    }
    const bool modeExplicit = hasMode && !rawMode.empty();
    if (modeExplicit) {
        DeckApplyMode parsed = DeckApplyMode::Replace;
        if (!parseDeckApplyMode(rawMode, parsed)) {
            res.errorMessage = L"布局包应用模式无效";
            return res;
        }
        if (hasReplace) {
            if (!replaceIsBool) {
                res.errorMessage = L"布局包替换标志无效";
                return res;
            }
            const DeckApplyMode replaceMode = replaceValue ? DeckApplyMode::Replace : DeckApplyMode::Append;
            if (replaceMode != parsed) {
                res.errorMessage = L"布局包应用模式参数冲突";
                return res;
            }
        }
        res.ok = true;
        res.mode = parsed;
        return res;
    }
    if (hasReplace) {
        if (!replaceIsBool) {
            res.errorMessage = L"布局包替换标志无效";
            return res;
        }
        res.ok = true;
        res.mode = replaceValue ? DeckApplyMode::Replace : DeckApplyMode::Append;
        return res;
    }
    res.ok = true;
    res.mode = DeckApplyMode::Replace;
    return res;
}

/// 校验整包替换/追加落盘前的组件总数上限（<= 48），避免中途失败造成桌面半损坏。
[[nodiscard]] inline DeckApplyValidationResult validateDeckApplyBatch(
    std::size_t existingCount,
    std::size_t incomingCount,
    DeckApplyMode mode,
    bool invalidSettings = false) {
    DeckApplyValidationResult res{};
    if (invalidSettings) {
        res.errorMessage = L"设置文件异常，原文件已保留";
        return res;
    }
    const std::size_t baseCount = (mode == DeckApplyMode::Replace) ? 0u : existingCount;
    const std::size_t totalCount = baseCount + incomingCount;
    res.finalCount = totalCount;
    if (totalCount > kMaxDesktopWidgets) {
        res.errorMessage = L"最多添加 48 个桌面组件";
        return res;
    }
    res.ok = true;
    return res;
}

[[nodiscard]] constexpr bool isValidBackdropMode(std::wstring_view m) noexcept {
    return m == L"wallpaper" || m == L"live";
}

[[nodiscard]] constexpr bool isValidCornerPreset(std::wstring_view p) noexcept {
    return p == L"small" || p == L"medium" || p == L"large";
}

[[nodiscard]] constexpr bool isValidWidgetTheme(std::wstring_view t) noexcept {
    return t == L"default" || t == L"macos";
}

[[nodiscard]] inline double clampUnit(double v) noexcept {
    return std::clamp(v, 0.0, 1.0);
}

[[nodiscard]] inline double clampSaturation(double v) noexcept {
    return std::clamp(v, 0.0, 2.0);
}

[[nodiscard]] inline double clampSpecularAngle(double v) noexcept {
    return std::clamp(v, 0.0, 360.0);
}

[[nodiscard]] inline double clampLiveCaptureFps(double v) noexcept {
    return std::clamp(std::round(v), 15.0, 60.0);
}

[[nodiscard]] inline double clampDesktopMargin(double v) noexcept {
    return std::clamp(std::round(v), 0.0, 160.0);
}

} // namespace island::widget_deck
