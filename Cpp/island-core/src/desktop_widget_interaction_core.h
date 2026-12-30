#pragma once

// 纯 C++23 桌面小组件微交互核心：连续滑块拖动、文件/应用拖放分类安全校验、叠放页码几何与弹簧过渡（零 Win32 依赖）。

#include <algorithm>
#include <array>
#include <cctype>
#include <cmath>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace island::desktop_widget {

/// 桌面小组件强类型左键/右键动作契约（编译期唯一真相源，消除分散魔法数字漂移）。
enum class WidgetActionId : int {
    None = 0,
    Configure = 1,
    WeatherRefresh = 2,
    HydrationRecord = 3,
    HabitIncrement = 4,
    HabitDecrement = 5,
    FocusToggle = 6,
    OpenTimers = 7,
    TodoNew = 8,
    OpenTodos = 9,
    ToggleWhiteNoise = 10,
    VolumeUp = 11,
    VolumeDown = 12,
    VolumeMute = 13,
    OpenDisplaySettings = 14,
    OpenSystemSettings = 15,
    OpenNetworkSettings = 16,
    OpenBluetoothSettings = 17,
    MediaPrevious = 18,
    MediaToggle = 19,
    MediaNext = 20,
    OpenClipboard = 21,
    OpenPowerSettings = 22,
    OpenTaskManager = 23,
    LaunchPrimaryTarget = 24,
    FocusReset = 25,
    AppFolderBase = 100,
};

inline constexpr std::size_t kMaxAppFolderActionSlots = 9u;

[[nodiscard]] constexpr int widgetActionCode(WidgetActionId action) noexcept {
    return static_cast<int>(action);
}

[[nodiscard]] constexpr bool isAppFolderActionCode(int code) noexcept {
    return code >= widgetActionCode(WidgetActionId::AppFolderBase) &&
           code < widgetActionCode(WidgetActionId::AppFolderBase) + static_cast<int>(kMaxAppFolderActionSlots);
}

[[nodiscard]] constexpr std::optional<std::size_t> appFolderIndexFromActionCode(int code) noexcept {
    if (!isAppFolderActionCode(code)) return std::nullopt;
    return static_cast<std::size_t>(code - widgetActionCode(WidgetActionId::AppFolderBase));
}

[[nodiscard]] inline std::string makeActionHitTag(WidgetActionId action) {
    if (action == WidgetActionId::None) return {};
    return "action:" + std::to_string(widgetActionCode(action));
}

[[nodiscard]] inline std::string makeAppFolderActionHitTag(std::size_t index) {
    if (index >= kMaxAppFolderActionSlots) return makeActionHitTag(WidgetActionId::Configure);
    return "action:" + std::to_string(widgetActionCode(WidgetActionId::AppFolderBase) + static_cast<int>(index));
}

/// 解析小组件动作命中标签（如 "action:10" / "action:102"），拦截非数字、负数、零或越界标签。
[[nodiscard]] inline std::optional<int> parseActionHitTag(std::string_view tag) noexcept {
    if (!tag.starts_with("action:")) return std::nullopt;
    const std::string_view numPart = tag.substr(7);
    if (numPart.empty() || numPart.size() > 6) return std::nullopt;
    int value = 0;
    for (char ch : numPart) {
        if (ch < '0' || ch > '9') return std::nullopt;
        value = value * 10 + (ch - '0');
    }
    if (value <= 0) return std::nullopt;
    if (isAppFolderActionCode(value)) return value;
    switch (static_cast<WidgetActionId>(value)) {
    case WidgetActionId::Configure:
    case WidgetActionId::WeatherRefresh:
    case WidgetActionId::HydrationRecord:
    case WidgetActionId::HabitIncrement:
    case WidgetActionId::HabitDecrement:
    case WidgetActionId::FocusToggle:
    case WidgetActionId::OpenTimers:
    case WidgetActionId::TodoNew:
    case WidgetActionId::OpenTodos:
    case WidgetActionId::ToggleWhiteNoise:
    case WidgetActionId::VolumeUp:
    case WidgetActionId::VolumeDown:
    case WidgetActionId::VolumeMute:
    case WidgetActionId::OpenDisplaySettings:
    case WidgetActionId::OpenSystemSettings:
    case WidgetActionId::OpenNetworkSettings:
    case WidgetActionId::OpenBluetoothSettings:
    case WidgetActionId::MediaPrevious:
    case WidgetActionId::MediaToggle:
    case WidgetActionId::MediaNext:
    case WidgetActionId::OpenClipboard:
    case WidgetActionId::OpenPowerSettings:
    case WidgetActionId::OpenTaskManager:
    case WidgetActionId::LaunchPrimaryTarget:
    case WidgetActionId::FocusReset:
        return value;
    default:
        return std::nullopt;
    }
}

/// 滑块方向。
enum class SliderOrientation : std::uint8_t {
    Horizontal = 0,
    Vertical,
};

/// 连续滑块目标类型。
enum class SliderKind : std::uint8_t {
    None = 0,
    Volume,
    Brightness,
    MusicProgress,
};

struct SliderHitSpec {
    SliderKind kind = SliderKind::None;
    SliderOrientation orientation = SliderOrientation::Horizontal;
    float x = 0.0f;
    float y = 0.0f;
    float w = 0.0f;
    float h = 0.0f;
};

/// 解析命中标签（如 "slider:volume:v" / "slider:brightness:v" / "slider:music:h"）。
[[nodiscard]] inline std::optional<SliderHitSpec> parseSliderHitTag(
    std::string_view tag,
    float x,
    float y,
    float w,
    float h) noexcept {
    if (!tag.starts_with("slider:") || w <= 0.0f || h <= 0.0f) return std::nullopt;
    const std::string_view rest = tag.substr(7);
    SliderHitSpec spec{};
    spec.x = x;
    spec.y = y;
    spec.w = w;
    spec.h = h;
    if (rest == "volume" || rest == "volume:h") {
        spec.kind = SliderKind::Volume;
        spec.orientation = SliderOrientation::Horizontal;
    } else if (rest == "volume:v") {
        spec.kind = SliderKind::Volume;
        spec.orientation = SliderOrientation::Vertical;
    } else if (rest == "brightness" || rest == "brightness:h") {
        spec.kind = SliderKind::Brightness;
        spec.orientation = SliderOrientation::Horizontal;
    } else if (rest == "brightness:v") {
        spec.kind = SliderKind::Brightness;
        spec.orientation = SliderOrientation::Vertical;
    } else if (rest == "music" || rest == "music:h") {
        spec.kind = SliderKind::MusicProgress;
        spec.orientation = SliderOrientation::Horizontal;
    } else {
        return std::nullopt;
    }
    return spec;
}

/// 将 DIP 指针坐标映射为 [0.0, 1.0] 滑块进度比例。
/// 竖向滑块底部为 0.0、顶部为 1.0；横向滑块左侧为 0.0、右侧为 1.0。
[[nodiscard]] constexpr float computeSliderFraction(
    const SliderHitSpec& spec,
    float dipX,
    float dipY) noexcept {
    if (spec.orientation == SliderOrientation::Vertical) {
        if (spec.h <= 1e-3f) return 0.0f;
        const float rel = (spec.y + spec.h - dipY) / spec.h;
        return std::clamp(rel, 0.0f, 1.0f);
    }
    if (spec.w <= 1e-3f) return 0.0f;
    const float rel = (dipX - spec.x) / spec.w;
    return std::clamp(rel, 0.0f, 1.0f);
}

[[nodiscard]] inline int sliderFractionToPercent(float frac) noexcept {
    return std::clamp(static_cast<int>(std::lround(std::clamp(frac, 0.0f, 1.0f) * 100.0f)), 0, 100);
}

/// 将音乐进度条拖动比例安全换算为目标秒数；无有效媒体、不支持定位或时长非法时返回 std::nullopt，杜绝伪造跳转。
[[nodiscard]] inline std::optional<double> computeMusicSeekSeconds(
    float fraction,
    double durationSec,
    bool hasMedia,
    bool canSeek) noexcept {
    if (!hasMedia || !canSeek) return std::nullopt;
    if (!std::isfinite(durationSec) || durationSec <= 0.0) return std::nullopt;
    if (!std::isfinite(fraction)) return std::nullopt;
    const double clamped = std::clamp(static_cast<double>(fraction), 0.0, 1.0);
    return clamped * durationSec;
}

/// 连续滑块拖动节流器（避免 120Hz 鼠标移动轰炸 IPC，同时确保松手最终值必达）。
class SliderDragThrottle {
public:
    static constexpr std::uint64_t kIntervalMs = 33ULL;

    bool shouldEmit(int nextPercent, std::uint64_t nowMs, bool forceFinal = false) noexcept {
        const int clamped = std::clamp(nextPercent, 0, 100);
        if (forceFinal) {
            lastPercent_ = clamped;
            lastEmitMs_ = nowMs;
            return true;
        }
        if (clamped == lastPercent_) return false;
        if (lastEmitMs_ > 0ULL && nowMs >= lastEmitMs_ && (nowMs - lastEmitMs_) < kIntervalMs) {
            return false;
        }
        lastPercent_ = clamped;
        lastEmitMs_ = nowMs;
        return true;
    }

    void reset() noexcept {
        lastPercent_ = -1;
        lastEmitMs_ = 0ULL;
    }

private:
    int lastPercent_ = -1;
    std::uint64_t lastEmitMs_ = 0ULL;
};

/// 桌面组件拖放文件结果分类。
enum class WidgetDropAction : std::uint8_t {
    Rejected = 0,
    SetPhotoSource,
    AppendAppItems,
    SetLauncherTarget,
    AddToFileShelf,
};

struct WidgetDropDecision {
    WidgetDropAction action = WidgetDropAction::Rejected;
    std::vector<std::string> acceptedPaths;
    std::string rejectReason;
};

namespace detail {

inline std::string lowerExtensionUtf8(std::string_view path) {
    const std::size_t slash = path.find_last_of("/\\");
    const std::string_view base = (slash == std::string_view::npos) ? path : path.substr(slash + 1);
    const std::size_t dot = base.find_last_of('.');
    if (dot == std::string_view::npos || dot + 1 >= base.size()) return {};
    std::string ext;
    ext.reserve(base.size() - dot);
    for (std::size_t i = dot; i < base.size(); ++i) {
        ext.push_back(static_cast<char>(std::tolower(static_cast<unsigned char>(base[i]))));
    }
    return ext;
}

inline bool isImageExtensionUtf8(std::string_view ext) noexcept {
    return ext == ".png" || ext == ".jpg" || ext == ".jpeg" ||
           ext == ".webp" || ext == ".bmp" || ext == ".gif";
}

inline bool isDangerousScriptExtensionUtf8(std::string_view ext) noexcept {
    return ext == ".bat" || ext == ".cmd" || ext == ".ps1" ||
           ext == ".vbs" || ext == ".vbe" || ext == ".js" ||
           ext == ".jse" || ext == ".wsf" || ext == ".wsh" ||
           ext == ".scr" || ext == ".pif" || ext == ".hta" ||
           ext == ".reg" || ext == ".msi";
}

inline bool isSafeAppOrLinkExtensionUtf8(std::string_view ext) noexcept {
    return ext == ".exe" || ext == ".lnk" || ext == ".url";
}

} // namespace detail

/// 根据目标小组件种类对拖入的本地路径进行严格安全分类（拦截 UNC 与危险脚本）。
[[nodiscard]] inline WidgetDropDecision classifyWidgetDrop(
    std::string_view widgetKind,
    const std::vector<std::string>& rawPaths,
    const std::vector<bool>& isDirectoryFlags = {}) {
    WidgetDropDecision out{};
    if (rawPaths.empty()) {
        out.rejectReason = "未检测到拖入文件";
        return out;
    }

    auto isSafeLocal = [](std::string_view p) noexcept {
        if (p.size() < 3) return false;
        // 拒绝 UNC 网络路径与设备前缀
        if (p.starts_with("\\\\") || p.starts_with("//")) return false;
        return std::isalpha(static_cast<unsigned char>(p[0])) != 0 && p[1] == ':' && (p[2] == '\\' || p[2] == '/');
    };

    const bool isPhoto = (widgetKind == "photoFrame" || widgetKind == "polaroidMemories");
    const bool isAppFolder = (widgetKind == "appFolder");
    const bool isLauncher = (widgetKind == "launcher");
    const bool isDropzone = (widgetKind == "dropzone");
    if (!isPhoto && !isAppFolder && !isLauncher && !isDropzone) {
        out.rejectReason = "该组件不支持文件拖放";
        return out;
    }

    for (std::size_t i = 0; i < rawPaths.size(); ++i) {
        const std::string& p = rawPaths[i];
        if (!isSafeLocal(p)) continue;
        const bool isDir = (i < isDirectoryFlags.size()) ? isDirectoryFlags[i] : false;
        const std::string ext = isDir ? std::string{} : detail::lowerExtensionUtf8(p);

        if (isPhoto) {
            if (isDir || detail::isImageExtensionUtf8(ext)) {
                out.acceptedPaths.push_back(p);
                break; // 相框取首个有效图片或相册文件夹
            }
        } else if (isAppFolder) {
            if (!isDir && detail::isDangerousScriptExtensionUtf8(ext)) continue;
            if (isDir || detail::isSafeAppOrLinkExtensionUtf8(ext)) {
                out.acceptedPaths.push_back(p);
                if (out.acceptedPaths.size() >= 9u) break;
            }
        } else if (isLauncher) {
            if (!isDir && detail::isDangerousScriptExtensionUtf8(ext)) continue;
            if (isDir || detail::isSafeAppOrLinkExtensionUtf8(ext)) {
                out.acceptedPaths.push_back(p);
                break;
            }
        } else if (isDropzone) {
            if (!isDir && detail::isDangerousScriptExtensionUtf8(ext)) continue;
            out.acceptedPaths.push_back(p);
            if (out.acceptedPaths.size() >= 12u) break;
        }
    }

    if (out.acceptedPaths.empty()) {
        out.rejectReason = "拖入项不满足该组件的类型或安全要求";
        return out;
    }
    if (isPhoto) out.action = WidgetDropAction::SetPhotoSource;
    else if (isAppFolder) out.action = WidgetDropAction::AppendAppItems;
    else if (isLauncher) out.action = WidgetDropAction::SetLauncherTarget;
    else if (isDropzone) out.action = WidgetDropAction::AddToFileShelf;
    return out;
}

/// 智能叠放右侧极简页码圆点几何。
struct StackIndicatorDot {
    float cx = 0.0f;
    float cy = 0.0f;
    float radius = 2.0f;
    bool active = false;
};

[[nodiscard]] inline std::vector<StackIndicatorDot> computeStackIndicatorDots(
    float cardDipW,
    float cardDipH,
    int stackSize,
    int activeIndex) {
    std::vector<StackIndicatorDot> dots;
    if (stackSize < 2 || cardDipW < 80.0f || cardDipH < 80.0f) return dots;
    const int count = std::min(stackSize, 6);
    const int clampedActive = std::clamp(activeIndex, 0, count - 1);
    constexpr float spacing = 8.0f;
    const float totalH = static_cast<float>(count - 1) * spacing;
    const float startY = cardDipH * 0.5f - totalH * 0.5f;
    const float cx = cardDipW - 7.5f;
    dots.reserve(static_cast<std::size_t>(count));
    for (int i = 0; i < count; ++i) {
        const bool isActive = (i == clampedActive);
        dots.push_back(StackIndicatorDot{
            cx,
            startY + static_cast<float>(i) * spacing,
            isActive ? 2.6f : 1.8f,
            isActive,
        });
    }
    return dots;
}

/// 临界阻尼弹簧单步积分（供组件数据过渡动画使用，零超调且数值稳定）。
struct SpringScalar {
    float value = 0.0f;
    float velocity = 0.0f;

    bool step(float target, float dtSec, float stiffness = 240.0f, float damping = 26.0f) noexcept {
        const float dt = std::clamp(dtSec, 0.001f, 0.05f);
        const float force = (target - value) * stiffness - velocity * damping;
        velocity += force * dt;
        value += velocity * dt;
        if (std::abs(target - value) < 0.0015f && std::abs(velocity) < 0.005f) {
            value = target;
            velocity = 0.0f;
            return false;
        }
        return true;
    }
};

} // namespace island::desktop_widget
