#pragma once

#include "ai_session.h"

#include <memory>

namespace island::ai_session {

/// 创建基于 Win32 API 的多级窗口回跳适配器（hwnd -> pid -> parent_pid 链 -> workingDir/title）。
[[nodiscard]] std::shared_ptr<IWindowFocusAdapter> createWin32WindowFocusAdapter();

} // namespace island::ai_session
