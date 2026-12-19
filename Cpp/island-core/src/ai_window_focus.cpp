#include "ai_window_focus.h"

#ifdef _WIN32

#include <windows.h>
#include <tlhelp32.h>

#include <filesystem>
#include <string>
#include <vector>

namespace island::ai_session {

namespace {

std::string wideToUtf8Local(std::wstring_view text) {
    if (text.empty()) return {};
    const int needed =
        WideCharToMultiByte(CP_UTF8, 0, text.data(), static_cast<int>(text.size()), nullptr, 0, nullptr, nullptr);
    if (needed <= 0) return {};
    std::string out(static_cast<size_t>(needed), '\0');
    WideCharToMultiByte(CP_UTF8, 0, text.data(), static_cast<int>(text.size()), out.data(), needed, nullptr, nullptr);
    return out;
}

std::string readWindowTitleUtf8(HWND hwnd) {
    const int len = GetWindowTextLengthW(hwnd);
    if (len <= 0) return {};
    std::wstring buf(static_cast<size_t>(len) + 1, L'\0');
    const int copied = GetWindowTextW(hwnd, buf.data(), len + 1);
    if (copied <= 0) return {};
    buf.resize(static_cast<size_t>(copied));
    return wideToUtf8Local(buf);
}

std::string readProcessStemUtf8(DWORD pid) {
    if (pid == 0) return {};
    HANDLE hProc = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid);
    if (!hProc) return {};
    wchar_t path[MAX_PATH * 2]{};
    DWORD len = ARRAYSIZE(path);
    const BOOL ok = QueryFullProcessImageNameW(hProc, 0, path, &len);
    CloseHandle(hProc);
    if (!ok || len == 0) return {};
    std::error_code ec;
    const auto stem = std::filesystem::path(std::wstring_view(path, len)).stem().wstring();
    return wideToUtf8Local(stem);
}

struct ThreadAttachGuard {
    DWORD fromTid = 0;
    DWORD toTid = 0;
    bool attached = false;

    ThreadAttachGuard(DWORD from, DWORD to) : fromTid(from), toTid(to) {
        if (fromTid != 0 && toTid != 0 && fromTid != toTid) {
            attached = AttachThreadInput(fromTid, toTid, TRUE) != FALSE;
        }
    }

    ~ThreadAttachGuard() {
        if (attached) {
            AttachThreadInput(fromTid, toTid, FALSE);
        }
    }

    ThreadAttachGuard(const ThreadAttachGuard&) = delete;
    ThreadAttachGuard& operator=(const ThreadAttachGuard&) = delete;
};

class Win32WindowProbe final : public IWindowSystemProbe {
public:
    std::optional<WindowCandidateInfo> inspectHwnd(uint64_t rawHwnd) const override {
        if (rawHwnd == 0) return std::nullopt;
        HWND hwnd = reinterpret_cast<HWND>(static_cast<uintptr_t>(rawHwnd));
        if (!IsWindow(hwnd)) return std::nullopt;
        const bool visible = IsWindowVisible(hwnd) != FALSE;
        const bool minimized = IsIconic(hwnd) != FALSE;
        if (!visible && !minimized) return std::nullopt;

        DWORD pid = 0;
        GetWindowThreadProcessId(hwnd, &pid);
        WindowCandidateInfo info{};
        info.hwnd = rawHwnd;
        info.pid = static_cast<uint32_t>(pid);
        info.visible = visible;
        info.minimized = minimized;
        info.title = readWindowTitleUtf8(hwnd);
        info.processName = readProcessStemUtf8(pid);
        return info;
    }

    std::vector<WindowCandidateInfo> enumerateTopLevelWindows() const override {
        struct EnumCtx {
            DWORD selfPid = 0;
            std::vector<WindowCandidateInfo> out;
        };
        EnumCtx ctx{GetCurrentProcessId(), {}};

        EnumWindows(
            [](HWND hwnd, LPARAM lp) -> BOOL {
                auto* c = reinterpret_cast<EnumCtx*>(lp);
                if (!IsWindow(hwnd)) return TRUE;
                const bool visible = IsWindowVisible(hwnd) != FALSE;
                const bool minimized = IsIconic(hwnd) != FALSE;
                if (!visible && !minimized) return TRUE;
                if (GetWindow(hwnd, GW_OWNER) != nullptr) return TRUE;

                DWORD pid = 0;
                GetWindowThreadProcessId(hwnd, &pid);
                if (pid == 0 || pid == c->selfPid) return TRUE;

                WindowCandidateInfo info{};
                info.hwnd = static_cast<uint64_t>(reinterpret_cast<uintptr_t>(hwnd));
                info.pid = static_cast<uint32_t>(pid);
                info.visible = visible;
                info.minimized = minimized;
                info.title = readWindowTitleUtf8(hwnd);
                info.processName = readProcessStemUtf8(pid);
                c->out.push_back(std::move(info));
                return TRUE;
            },
            reinterpret_cast<LPARAM>(&ctx));

        return ctx.out;
    }

    uint32_t queryParentPid(uint32_t pid) const override {
        if (pid == 0) return 0;
        HANDLE snap = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
        if (snap == INVALID_HANDLE_VALUE) return 0;

        PROCESSENTRY32W entry{};
        entry.dwSize = sizeof(entry);
        uint32_t parentPid = 0;
        if (Process32FirstW(snap, &entry)) {
            do {
                if (entry.th32ProcessID == pid) {
                    parentPid = static_cast<uint32_t>(entry.th32ParentProcessID);
                    break;
                }
            } while (Process32NextW(snap, &entry));
        }
        CloseHandle(snap);
        return parentPid;
    }

    bool activateWindow(uint64_t rawHwnd, bool restoreIfMinimized, std::string& outError) override {
        if (rawHwnd == 0) {
            outError = "无效的窗口句柄";
            return false;
        }
        HWND hwnd = reinterpret_cast<HWND>(static_cast<uintptr_t>(rawHwnd));
        if (!IsWindow(hwnd)) {
            outError = "目标窗口已关闭或失效";
            return false;
        }

        if (restoreIfMinimized || IsIconic(hwnd)) {
            ShowWindow(hwnd, SW_RESTORE);
        }

        AllowSetForegroundWindow(ASFW_ANY);
        if (SetForegroundWindow(hwnd)) {
            BringWindowToTop(hwnd);
            return true;
        }

        // 安全兜底：临时附着前台线程输入队列以突破 Windows 前台激活锁，离开作用域自动 detach
        HWND fg = GetForegroundWindow();
        const DWORD fgTid = fg ? GetWindowThreadProcessId(fg, nullptr) : 0;
        const DWORD targetTid = GetWindowThreadProcessId(hwnd, nullptr);
        const DWORD curTid = GetCurrentThreadId();
        {
            ThreadAttachGuard attachFg(curTid, fgTid);
            ThreadAttachGuard attachTarget(curTid, targetTid);
            if (IsIconic(hwnd)) {
                ShowWindow(hwnd, SW_RESTORE);
            }
            BringWindowToTop(hwnd);
            SetForegroundWindow(hwnd);
        }

        if (GetForegroundWindow() == hwnd) {
            return true;
        }
        outError = "系统阻止了前台窗口置前（窗口可能位于受限权限桌面）";
        return false;
    }
};

} // namespace

std::shared_ptr<IWindowFocusAdapter> createWin32WindowFocusAdapter() {
    return std::make_shared<CascadingWindowFocusAdapter>(std::make_shared<Win32WindowProbe>());
}

} // namespace island::ai_session

#else

namespace island::ai_session {

std::shared_ptr<IWindowFocusAdapter> createWin32WindowFocusAdapter() {
    return nullptr;
}

} // namespace island::ai_session

#endif
