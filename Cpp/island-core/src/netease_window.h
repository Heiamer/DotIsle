#pragma once
#include "netease_native.h"
#include <optional>
#include <string>
#include <utility>

namespace island {

/// 网易云免参数后台窗口控制（对应原版 netease_window.rs + accessibility.rs + netease_attention.rs）。
/// 无需 --remote-debugging-port，通过 UI Automation 定位底栏进度条并向 CEF renderer 投递无焦点拖动消息。
class NeteaseWindow {
public:
    /// 读取网易云主窗口标题中的「歌名 - 歌手」元数据（若可用）。
    static std::optional<std::pair<std::wstring, std::wstring>> metadata(const NeteaseTarget& target);

    /// 返回网易云主窗口 HWND（若存在且具备有效 CEF 宿主窗口树），可用于降级播控与 UIA 可用性判定。
    static HWND findMainWindow(const NeteaseTarget& target);

    /// 后台无焦点拖动网易云播放进度条至 seconds（总时长 duration）。
    /// 自动处理 WS_EX_NOACTIVATE 焦点保护、最小化 0x0 宿主临时恢复、以及 HSHELL_FLASH 任务栏闪烁抑制。
    static bool seek(const NeteaseTarget& target, double seconds, double duration, std::string* errorOut = nullptr);

    /// 停止并回收任务栏闪烁抑制钩子线程与隐藏消息窗口（退出时调用，幂等安全）。
    static void shutdownAttentionGuard() noexcept;
};

} // namespace island
