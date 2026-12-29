#pragma once

// Windows 系统 DLL 安全动态加载与进程默认 DLL 搜索路径收紧公共辅助。
// 强制策略：
// 1. 系统 DLL 仅允许使用 LOAD_LIBRARY_SEARCH_SYSTEM32 加载，严禁回退到无标志 LoadLibraryW；
// 2. 进程入口 wWinMain 最早期调用 SetDefaultDllDirectories 收紧默认搜索目录，彻底移除 CWD 与 PATH 隐式搜索。

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>

namespace island::system_loader {

/// 仅从 System32 安全加载 Windows 原生系统 DLL（绝不回退裸 LoadLibraryW）。
inline HMODULE loadSystemLibraryW(const wchar_t* dllName) noexcept {
    if (!dllName || dllName[0] == L'\0') {
        return nullptr;
    }
    return LoadLibraryExW(dllName, nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32);
}

/// 在进程入口最早期收紧默认 DLL 搜索目录为应用目录与 System32，移除 CWD 与 PATH 搜索。
inline BOOL hardenProcessDllSearchDirectories() noexcept {
    return SetDefaultDllDirectories(LOAD_LIBRARY_SEARCH_APPLICATION_DIR | LOAD_LIBRARY_SEARCH_SYSTEM32);
}

} // namespace island::system_loader
#endif // _WIN32
