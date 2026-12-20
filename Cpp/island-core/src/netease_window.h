#pragma once
#include "netease_native.h"
#include <optional>
#include <string>
#include <string_view>
#include <utility>

namespace island {

/// 网易云免参数后台窗口控制（对应原版 netease_window.rs + accessibility.rs + netease_attention.rs）。
/// 无需 --remote-debugging-port，通过 UI Automation 定位底栏进度条并向 CEF renderer 投递无焦点拖动消息。
class NeteaseWindow {
public:
    /// 读取网易云主窗口标题中的「歌名 - 歌手」元数据（若可用）。
    static std::optional<std::pair<std::wstring, std::wstring>> metadata(const NeteaseTarget& target);

    /// 后台无焦点拖动网易云播放进度条至 seconds（总时长 duration）。
    /// 自动处理 WS_EX_NOACTIVATE 焦点保护、最小化 0x0 宿主临时恢复、以及 HSHELL_FLASH 任务栏闪烁抑制。
    static bool seek(const NeteaseTarget& target, double seconds, double duration, std::string* errorOut = nullptr);

    /// 通过 UI Automation InvokePattern 触发网易云底栏播放控制（play / previous / next）。
    static bool invokeControl(const NeteaseTarget& target, std::wstring_view action);

    /// 显式关闭并确定性回收任务栏闪烁抑制器后台线程（供 Model::~Model 调用）。
    static void shutdownAttentionGuard();

    /// 仅测试用：按指定持续时长激活任务栏闪烁抑制器并查询其后台线程运行状态。
    static void armAttentionGuardForTest(HWND root, DWORD pid, ULONGLONG durationMs = 600);
    static bool isAttentionGuardRunningForTest();
};

} // namespace island
