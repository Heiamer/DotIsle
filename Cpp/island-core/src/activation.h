#pragma once
#include <windows.h>
#include <string>
#include <string_view>
#include "autostart_sync.h"

namespace island {

/// 使用 Windows 公共 API（IApplicationActivationManager / shell:AppsFolder / EnumWindows 置前）激活目标应用。
/// 返回是否成功触发激活（不依赖私有协议或键盘注入）。
bool activateApplication(std::wstring_view appId);

/// 通过公共 Shell API（IShellItemImageFactory + WIC）提取应用图标并编码为 Base64 PNG。
/// 提取失败返回空字符串。
std::wstring extractAppIconPng(std::wstring_view appId, int size = 32);

/// 安全读写当前用户的开机自启注册表项（HKCU\...\Run\DotIsle 与 Explorer\StartupApproved\Run\DotIsle）。
autostart_sync::AutoStartRegistrySnapshot readAutoStartRegistrySnapshot();
bool readAutoStart(const std::wstring& expectedExecutablePath = {});
bool writeAutoStart(bool enabled, const std::wstring& executablePath);

/// 对照原版 shell::favorite：查找网易云当前歌曲窗口并通过 Ctrl+L 触发喜欢/取消喜欢。
struct FavoriteResult {
    bool success = false;
    std::wstring message;
};
FavoriteResult favoriteNeteaseTrack(std::wstring_view title, std::wstring_view sourceId, bool invoke);

} // namespace island
