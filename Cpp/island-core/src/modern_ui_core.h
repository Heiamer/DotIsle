#pragma once
// 纯 C++23 现代弹出菜单、输入浮层与启动器错误弹窗核心逻辑（零 Win32 句柄依赖，支持跨平台单测）。
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

namespace island::modern_ui {

struct RectF {
    float left = 0.f;
    float top = 0.f;
    float right = 0.f;
    float bottom = 0.f;

    constexpr float width() const noexcept { return right - left; }
    constexpr float height() const noexcept { return bottom - top; }
    constexpr bool contains(float x, float y) const noexcept {
        return x >= left && x <= right && y >= top && y <= bottom;
    }
};

struct PointI {
    int x = 0;
    int y = 0;
};

// -------------------- 自绘弹出菜单布局与命中核心 --------------------

struct MenuItemSpec {
    uint32_t id = 0;
    std::wstring label;
    bool checked = false;
    bool separator = false;
    bool enabled = true;
    bool destructive = false;

    static MenuItemSpec item(uint32_t itemId, std::wstring text, bool isChecked = false,
                             bool isEnabled = true, bool isDestructive = false) {
        MenuItemSpec spec;
        spec.id = itemId;
        spec.label = std::move(text);
        spec.checked = isChecked;
        spec.enabled = isEnabled;
        spec.destructive = isDestructive;
        return spec;
    }

    static MenuItemSpec divider() {
        MenuItemSpec spec;
        spec.separator = true;
        spec.enabled = false;
        return spec;
    }
};

struct MenuMetrics {
    float outerPaddingX = 6.f;
    float outerPaddingY = 6.f;
    float itemHeight = 32.f;
    float separatorHeight = 9.f;
    float checkColumnWidth = 24.f;
    float rightPadding = 16.f;
    float minWidth = 176.f;
    float maxWidth = 340.f;
    float cornerRadius = 10.f;
    float itemCornerRadius = 6.f;
    float maxVisibleHeight = 520.f;
};

struct MenuItemLayout {
    RectF rect{};
    uint32_t id = 0;
    bool separator = false;
    bool enabled = true;
    bool checked = false;
    bool destructive = false;
};

struct PopupMenuLayout {
    float width = 0.f;
    float height = 0.f;
    float contentHeight = 0.f;
    float maxScrollY = 0.f;
    bool scrollable = false;
    std::vector<MenuItemLayout> items;
};

inline PopupMenuLayout computeMenuLayout(const std::vector<MenuItemSpec>& specs,
                                         const std::vector<float>& measuredTextWidths,
                                         const MenuMetrics& metrics = {},
                                         float maxViewportHeight = 0.f) {
    PopupMenuLayout layout;
    float maxTextW = 0.f;
    for (size_t i = 0; i < specs.size(); ++i) {
        if (specs[i].separator) continue;
        float textW = 0.f;
        if (i < measuredTextWidths.size() && measuredTextWidths[i] > 0.f) {
            textW = measuredTextWidths[i];
        } else {
            textW = static_cast<float>(specs[i].label.size()) * 13.f;
        }
        maxTextW = std::max(maxTextW, textW);
    }

    const float desiredWidth = metrics.outerPaddingX * 2.f + metrics.checkColumnWidth + maxTextW + metrics.rightPadding + 10.f;
    layout.width = std::clamp(std::ceil(desiredWidth), metrics.minWidth, metrics.maxWidth);

    float y = metrics.outerPaddingY;
    layout.items.reserve(specs.size());
    for (const auto& spec : specs) {
        MenuItemLayout row;
        row.id = spec.id;
        row.separator = spec.separator;
        row.enabled = !spec.separator && spec.enabled;
        row.checked = spec.checked;
        row.destructive = spec.destructive;
        const float h = spec.separator ? metrics.separatorHeight : metrics.itemHeight;
        row.rect = RectF{
            metrics.outerPaddingX,
            y,
            layout.width - metrics.outerPaddingX,
            y + h,
        };
        layout.items.push_back(row);
        y += h;
    }

    layout.contentHeight = y + metrics.outerPaddingY;
    const float heightCap = (maxViewportHeight > 64.f)
        ? std::min(metrics.maxVisibleHeight, maxViewportHeight)
        : metrics.maxVisibleHeight;
    if (layout.contentHeight > heightCap) {
        layout.height = std::ceil(heightCap);
        layout.scrollable = true;
        layout.maxScrollY = std::max(0.f, layout.contentHeight - layout.height);
    } else {
        layout.height = std::ceil(std::max(layout.contentHeight, metrics.outerPaddingY * 2.f + metrics.itemHeight));
        layout.scrollable = false;
        layout.maxScrollY = 0.f;
    }
    return layout;
}

inline float clampScrollOffset(float scrollY, float maxScrollY) noexcept {
    if (maxScrollY <= 0.f) return 0.f;
    return std::clamp(scrollY, 0.f, maxScrollY);
}

inline int hitTestMenuItem(const PopupMenuLayout& layout, float scrollY, float localX, float localY) noexcept {
    if (localX < 0.f || localX > layout.width || localY < 0.f || localY > layout.height) {
        return -1;
    }
    const float contentY = localY + clampScrollOffset(scrollY, layout.maxScrollY);
    for (size_t i = 0; i < layout.items.size(); ++i) {
        const auto& row = layout.items[i];
        if (row.separator || !row.enabled) continue;
        if (row.rect.contains(localX, contentY)) {
            return static_cast<int>(i);
        }
    }
    return -1;
}

inline int navigateMenuSelection(const std::vector<MenuItemSpec>& specs, int currentIndex, int delta) noexcept {
    if (specs.empty() || delta == 0) return -1;
    const int n = static_cast<int>(specs.size());
    const int step = (delta > 0) ? 1 : -1;
    int idx = currentIndex;
    if (idx < 0 || idx >= n) {
        idx = (step > 0) ? -1 : n;
    }
    for (int tried = 0; tried < n; ++tried) {
        idx = (idx + step + n) % n;
        if (!specs[static_cast<size_t>(idx)].separator && specs[static_cast<size_t>(idx)].enabled) {
            return idx;
        }
    }
    return -1;
}

// 将弹出窗口锚点钳制在当前显示器工作区内；若右/下方空间不足则自动向反方向翻折。
inline PointI clampPopupToWorkArea(int anchorX, int anchorY, int popupW, int popupH,
                                   int workLeft, int workTop, int workRight, int workBottom) noexcept {
    const int safeW = std::max(1, popupW);
    const int safeH = std::max(1, popupH);
    int x = anchorX;
    int y = anchorY;
    if (x + safeW > workRight) {
        x = anchorX - safeW;
    }
    if (y + safeH > workBottom) {
        y = anchorY - safeH;
    }
    const int maxX = std::max(workLeft, workRight - safeW);
    const int maxY = std::max(workTop, workBottom - safeH);
    x = std::clamp(x, workLeft, maxX);
    y = std::clamp(y, workTop, maxY);
    return PointI{x, y};
}

// -------------------- 自绘输入浮层布局与状态机核心 --------------------

enum class InputPopupHit : int {
    None = 0,
    Close = 1,
    Cancel = 2,
    Primary = 3,
    Input = 4,
    HeaderDrag = 5,
};

struct InputPopupLayout {
    float width = 420.f;
    float height = 196.f;
    RectF headerRect{};
    RectF closeRect{};
    RectF promptRect{};
    RectF inputOuterRect{};
    RectF inputInnerRect{};
    RectF statusRect{};
    RectF cancelRect{};
    RectF primaryRect{};
};

inline InputPopupLayout computeInputPopupLayout(float width = 420.f, float height = 196.f) noexcept {
    InputPopupLayout layout;
    layout.width = std::max(320.f, width);
    layout.height = std::max(176.f, height);
    constexpr float pad = 20.f;
    constexpr float headerH = 44.f;
    constexpr float btnW = 92.f;
    constexpr float btnH = 32.f;
    constexpr float btnGap = 10.f;

    layout.headerRect = RectF{0.f, 0.f, layout.width, headerH};
    layout.closeRect = RectF{layout.width - 38.f, 10.f, layout.width - 12.f, 36.f};
    layout.promptRect = RectF{pad, headerH + 2.f, layout.width - pad, headerH + 24.f};
    layout.inputOuterRect = RectF{pad, headerH + 28.f, layout.width - pad, headerH + 64.f};
    layout.inputInnerRect = RectF{
        layout.inputOuterRect.left + 10.f,
        layout.inputOuterRect.top + 8.f,
        layout.inputOuterRect.right - 10.f,
        layout.inputOuterRect.bottom - 8.f,
    };
    const float btnTop = layout.height - pad - btnH;
    layout.statusRect = RectF{pad, layout.inputOuterRect.bottom + 8.f, layout.width - pad, btnTop - 8.f};
    layout.primaryRect = RectF{layout.width - pad - btnW, btnTop, layout.width - pad, btnTop + btnH};
    layout.cancelRect = RectF{
        layout.primaryRect.left - btnGap - btnW,
        btnTop,
        layout.primaryRect.left - btnGap,
        btnTop + btnH,
    };
    return layout;
}

inline InputPopupHit hitTestInputPopup(const InputPopupLayout& layout, float x, float y) noexcept {
    if (layout.closeRect.contains(x, y)) return InputPopupHit::Close;
    if (layout.primaryRect.contains(x, y)) return InputPopupHit::Primary;
    if (layout.cancelRect.contains(x, y)) return InputPopupHit::Cancel;
    if (layout.inputOuterRect.contains(x, y)) return InputPopupHit::Input;
    if (layout.headerRect.contains(x, y)) return InputPopupHit::HeaderDrag;
    return InputPopupHit::None;
}

// 一句话提醒两步提交流程纯状态机（解析时间 -> 确认创建）。
struct QuickReminderState {
    std::wstring token;
    std::wstring statusMessage;
    unsigned requestId = 0;
    bool busy = false;

    void onTextChanged() {
        token.clear();
        statusMessage.clear();
    }

    bool canSubmit() const noexcept {
        return !busy;
    }

    std::wstring primaryButtonLabel() const {
        return token.empty() ? L"解析时间" : L"确认创建";
    }

    std::wstring commandName() const {
        return token.empty() ? L"quickParse" : L"quickSave";
    }

    unsigned beginSubmit() noexcept {
        busy = true;
        return ++requestId;
    }

    void onSendFailed(std::wstring message) {
        busy = false;
        statusMessage = std::move(message);
    }

    // 返回 true 表示提醒已保存，应关闭窗口。
    bool onReply(unsigned replyRequestId, bool saved, std::wstring replyToken, std::wstring replyMessage) {
        if (replyRequestId != requestId) return false;
        busy = false;
        if (saved) {
            token.clear();
            statusMessage.clear();
            return true;
        }
        token = std::move(replyToken);
        statusMessage = std::move(replyMessage);
        return false;
    }

    void reset() {
        token.clear();
        statusMessage.clear();
        busy = false;
        ++requestId;
    }
};

// -------------------- 启动器 TaskDialogIndirect 文案与清单校验核心 --------------------

enum class LauncherErrorKind : int {
    LocateDirectoryFailed = 1,
    LoadCoreDllFailed = 2,
    CoreAbiMismatch = 3,
    CoreRunFailed = 4,
    GenericError = 5,
};

struct TaskDialogSpec {
    std::wstring windowTitle;
    std::wstring mainInstruction;
    std::wstring content;
    bool errorIcon = true;
};

inline bool isEnglishLocale(std::wstring_view locale) noexcept {
    return locale.size() >= 2 &&
        (locale[0] == L'e' || locale[0] == L'E') &&
        (locale[1] == L'n' || locale[1] == L'N');
}

inline TaskDialogSpec buildLauncherErrorSpec(LauncherErrorKind kind,
                                             std::wstring_view detail = {},
                                             std::wstring_view locale = L"zh-CN") {
    const bool en = isEnglishLocale(locale);
    TaskDialogSpec spec;
    spec.windowTitle = en ? L"DotIsle" : L"点屿 · DotIsle";
    spec.errorIcon = true;

    switch (kind) {
    case LauncherErrorKind::LocateDirectoryFailed:
        spec.mainInstruction = en ? L"Unable to locate application directory" : L"无法定位程序目录";
        spec.content = en
            ? L"DotIsle could not determine its installation directory. Please reinstall or extract the complete package to a standard local path."
            : L"点屿无法解析当前可执行文件所在目录，请将完整发行包解压至本地常规路径后重试。";
        break;
    case LauncherErrorKind::LoadCoreDllFailed:
        spec.mainInstruction = en ? L"Unable to load dotisle_core.dll" : L"无法加载同目录的 dotisle_core.dll";
        spec.content = en
            ? L"The core runtime library dotisle_core.dll could not be loaded. Make sure all DLL files and the Assets folder remain next to LyricIsland.exe."
            : L"未能加载程序同级目录下的 dotisle_core.dll，请确认所有核心 DLL 与 Assets 目录完整保留且未被安全软件隔离。";
        break;
    case LauncherErrorKind::CoreAbiMismatch:
        spec.mainInstruction = en ? L"Incompatible DotIsle core runtime" : L"灵动岛核心版本不兼容";
        spec.content = en
            ? L"dotisle_core.dll does not match this launcher version. Please extract and run a complete package from the same release."
            : L"灵动岛核心不兼容，请使用同一版本的完整目录。";
        break;
    case LauncherErrorKind::CoreRunFailed:
        spec.mainInstruction = en ? L"DotIsle failed to start normally" : L"灵动岛未能正常运行";
        spec.content = en
            ? L"Please check whether another DotIsle instance is already running or whether required runtime resource files are missing."
            : L"灵动岛未能正常运行，请检查是否已有点屿在运行或缺少资源文件。";
        break;
    case LauncherErrorKind::GenericError:
    default:
        spec.mainInstruction = en ? L"DotIsle startup error" : L"点屿启动异常";
        spec.content = en
            ? L"An unexpected error occurred during startup."
            : L"启动过程中发生异常，请查看运行日志。";
        break;
    }

    if (!detail.empty()) {
        spec.content += L"\n\n";
        spec.content += detail;
    }
    return spec;
}

// 校验可执行文件内嵌清单是否声明了 comctl32 v6 与 PerMonitorV2 DPI 适配。
inline bool validateComctlV6ManifestXml(std::string_view xml) noexcept {
    return xml.find("Microsoft.Windows.Common-Controls") != std::string_view::npos &&
           xml.find("6.0.0.0") != std::string_view::npos &&
           xml.find("6595b64144ccf1df") != std::string_view::npos &&
           xml.find("PerMonitorV2") != std::string_view::npos;
}

} // namespace island::modern_ui
