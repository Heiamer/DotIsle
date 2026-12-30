#include "activation.h"
#include "handles.h"
#include "launch_target_security.h"
#include "utf8_util.h"
#include "im_aggregator.h"
#include "wechat4_logic.h"
#include "wechat4_uia.h"
#include <shobjidl.h>
#include <shellapi.h>
#include <wincodec.h>
#include <wincrypt.h>
#include <wintrust.h>
#include <softpub.h>
#include <wrl/client.h>
#include <algorithm>
#include <chrono>
#include <filesystem>
#include <thread>
#include <vector>

namespace island {
using Microsoft::WRL::ComPtr;
namespace fs = std::filesystem;

namespace {
struct WindowMatch {
    std::wstring needle;
    HWND found{};
};

std::wstring lowerCopy(std::wstring_view input) {
    std::wstring out(input);
    std::ranges::transform(out, out.begin(), [](wchar_t c) { return static_cast<wchar_t>(towlower(c)); });
    return out;
}

BOOL CALLBACK enumWindowsProc(HWND hwnd, LPARAM lp) {
    auto* match = reinterpret_cast<WindowMatch*>(lp);
    if (!IsWindowVisible(hwnd)) return TRUE;
    DWORD pid = 0;
    GetWindowThreadProcessId(hwnd, &pid);
    if (!pid || pid == GetCurrentProcessId()) return TRUE;
    UniqueHandle proc(OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid));
    if (!proc) return TRUE;
    wchar_t path[MAX_PATH * 2]{};
    DWORD len = ARRAYSIZE(path);
    bool ok = QueryFullProcessImageNameW(proc.get(), 0, path, &len) != FALSE;
    proc.reset();
    if (!ok) return TRUE;
    std::wstring stem = lowerCopy(fs::path(path).stem().wstring());
    std::wstring file = lowerCopy(fs::path(path).filename().wstring());
    if (stem == match->needle || file == match->needle || match->needle.find(stem) != std::wstring::npos) {
        match->found = hwnd;
        return FALSE;
    }
    return TRUE;
}

bool isWeChatAppId(std::wstring_view appId) {
    const std::wstring low = lowerCopy(appId);
    if (low.empty()) return false;
    // 排除企业微信（wxwork / wecom）
    if (low.find(L"wxwork") != std::wstring::npos || low.find(L"wecom") != std::wstring::npos ||
        low.find(L"企业微信") != std::wstring::npos) {
        return false;
    }
    return low.find(L"weixin") != std::wstring::npos || low.find(L"wechat") != std::wstring::npos ||
           low.find(L"微信") != std::wstring::npos;
}

bool isFeishuMainTitle(std::wstring_view title) {
    while (!title.empty() && iswspace(title.front())) title.remove_prefix(1);
    while (!title.empty() && iswspace(title.back())) title.remove_suffix(1);
    std::wstring low = lowerCopy(title);
    return low == L"飞书" || low == L"feishu" || low == L"lark";
}

bool activateOfficeImSafely(im::ImPlatform platform) {
    if (platform != im::ImPlatform::DingTalk &&
        platform != im::ImPlatform::Feishu &&
        platform != im::ImPlatform::WeCom) {
        return false;
    }
    struct Candidate {
        HWND hwnd{};
        DWORD pid{};
        std::wstring exePath;
        std::wstring cls;
        std::wstring title;
        bool visible = false;
        bool minimized = false;
    };
    struct ScanCtx {
        im::ImPlatform platform;
        std::vector<Candidate> list;
    } ctx{platform, {}};

    EnumWindows([](HWND hwnd, LPARAM lp) -> BOOL {
        auto* c = reinterpret_cast<ScanCtx*>(lp);
        if (GetWindow(hwnd, GW_OWNER) != nullptr) return TRUE;
        DWORD pid = 0;
        GetWindowThreadProcessId(hwnd, &pid);
        if (!pid || pid == GetCurrentProcessId()) return TRUE;
        UniqueHandle proc(OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid));
        if (!proc) return TRUE;
        wchar_t path[MAX_PATH * 2]{};
        DWORD len = ARRAYSIZE(path);
        bool ok = QueryFullProcessImageNameW(proc.get(), 0, path, &len) != FALSE;
        proc.reset();
        if (!ok || len == 0) return TRUE;
        std::wstring fullPath(path, len);
        if (im::identifyPlatform(fullPath) != c->platform) return TRUE;
        wchar_t clsBuf[128]{};
        int clsLen = GetClassNameW(hwnd, clsBuf, ARRAYSIZE(clsBuf));
        std::wstring cls(clsBuf, clsLen > 0 ? static_cast<size_t>(clsLen) : 0u);
        const uint32_t style = static_cast<uint32_t>(GetWindowLongW(hwnd, GWL_STYLE));
        const uint32_t exStyle = static_cast<uint32_t>(GetWindowLongW(hwnd, GWL_EXSTYLE));
        if (!im::isFlashMainFrameWindow(c->platform, cls, style, exStyle, false)) return TRUE;
        wchar_t titleBuf[256]{};
        int tLen = GetWindowTextW(hwnd, titleBuf, ARRAYSIZE(titleBuf));
        std::wstring title(titleBuf, tLen > 0 ? static_cast<size_t>(tLen) : 0u);
        c->list.push_back(Candidate{
            hwnd, pid, std::move(fullPath), std::move(cls), std::move(title),
            IsWindowVisible(hwnd) != FALSE, IsIconic(hwnd) != FALSE
        });
        return TRUE;
    }, reinterpret_cast<LPARAM>(&ctx));

    if (ctx.list.empty()) return false;
    if (platform == im::ImPlatform::DingTalk &&
        std::ranges::any_of(ctx.list, [](const Candidate& item) { return item.cls == L"StandardFrame_DingTalk"; })) {
        std::erase_if(ctx.list, [](const Candidate& item) { return item.cls != L"StandardFrame_DingTalk"; });
    } else if (platform == im::ImPlatform::Feishu &&
               std::ranges::any_of(ctx.list, [](const Candidate& item) { return isFeishuMainTitle(item.title); })) {
        std::erase_if(ctx.list, [](const Candidate& item) { return !isFeishuMainTitle(item.title); });
    }
    std::ranges::stable_sort(ctx.list, [](const Candidate& a, const Candidate& b) {
        if (a.visible != b.visible) return a.visible > b.visible;
        return a.minimized < b.minimized;
    });
    const Candidate& chosen = ctx.list.front();
    if (chosen.minimized) {
        ShowWindowAsync(chosen.hwnd, SW_RESTORE);
        SetForegroundWindow(chosen.hwnd);
        return true;
    }
    if (chosen.visible) {
        SetForegroundWindow(chosen.hwnd);
        return true;
    }
    // 飞书隐藏在系统托盘时，直接 ShowWindow 会导致 WebView 停留在加载骨架屏，需通过单实例拉起原程序唤回
    if (platform == im::ImPlatform::Feishu && !chosen.exePath.empty()) {
        STARTUPINFOW si{sizeof(si)};
        PROCESS_INFORMATION pi{};
        std::wstring cmd = L"\"" + chosen.exePath + L"\"";
        std::wstring dir = fs::path(chosen.exePath).parent_path().wstring();
        if (CreateProcessW(chosen.exePath.c_str(), cmd.data(), nullptr, nullptr, FALSE, 0,
                           nullptr, dir.empty() ? nullptr : dir.c_str(), &si, &pi)) {
            CloseHandle(pi.hThread);
            CloseHandle(pi.hProcess);
            const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(3);
            while (std::chrono::steady_clock::now() < deadline) {
                if (IsWindowVisible(chosen.hwnd)) {
                    SetForegroundWindow(chosen.hwnd);
                    return true;
                }
                std::this_thread::sleep_for(std::chrono::milliseconds(50));
            }
            return true;
        }
    }
    ShowWindowAsync(chosen.hwnd, SW_SHOW);
    SetForegroundWindow(chosen.hwnd);
    return true;
}

} // namespace

bool activateApplication(std::wstring_view appId) {
    if (appId.empty()) return false;
    std::wstring id(appId);

    // 微信 4.x 安全唤起路径：
    // 1) 若主窗口已可见，仅做恢复/置前，避免重复启动 Weixin.exe 弹出登录框；
    // 2) 若主窗口隐藏在托盘，绝不直接对隐藏 Qt 窗口调用 ShowWindow（会导致白屏），
    //    委托 activateWeChatWindowSafely 单次解析、只读锁定校验并直接 CreateProcessW 拉起已验对象（消除 TOCTOU）。
    if (isWeChatAppId(id)) {
        WindowMatch wxMatch{L"weixin", nullptr};
        EnumWindows(enumWindowsProc, reinterpret_cast<LPARAM>(&wxMatch));
        if (!wxMatch.found) {
            wxMatch.needle = L"wechat";
            EnumWindows(enumWindowsProc, reinterpret_cast<LPARAM>(&wxMatch));
        }
        return im::wechat4::activateWeChatWindowSafely(wxMatch.found);
    }

    // 办公 IM（钉钉 / 飞书 / 企业微信）优先走主窗口精准过滤与安全唤回路径
    const auto officePlat = im::identifyPlatform(id, id);
    if (officePlat == im::ImPlatform::DingTalk ||
        officePlat == im::ImPlatform::Feishu ||
        officePlat == im::ImPlatform::WeCom) {
        if (activateOfficeImSafely(officePlat)) {
            return true;
        }
    }

    // 1. 优先尝试通过 IApplicationActivationManager 激活 UWP/MSIX/AUMID
    ComPtr<IApplicationActivationManager> manager;
    if (SUCCEEDED(CoCreateInstance(CLSID_ApplicationActivationManager, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&manager)))) {
        DWORD pid = 0;
        if (SUCCEEDED(manager->ActivateApplication(id.c_str(), nullptr, AO_NONE, &pid))) {
            return true;
        }
    }

    // 2. 尝试通过进程名匹配现有可见窗口并置前
    WindowMatch match{lowerCopy(fs::path(id).stem().wstring()), nullptr};
    if (!match.needle.empty()) {
        EnumWindows(enumWindowsProc, reinterpret_cast<LPARAM>(&match));
        if (match.found) {
            if (IsIconic(match.found)) ShowWindow(match.found, SW_RESTORE);
            SetForegroundWindow(match.found);
            return true;
        }
    }

    // 3. 兜底使用 shell:AppsFolder 公共协议（调用 ShellExecuteW 前强制校验 AUMID 合法性）
    if (launch_security::isValidAumid(id)) {
        std::wstring target = L"shell:AppsFolder\\" + id;
        auto res = reinterpret_cast<INT_PTR>(ShellExecuteW(nullptr, L"open", target.c_str(), nullptr, nullptr, SW_SHOWNORMAL));
        if (res > 32) return true;
    }
    return false;
}

std::wstring extractAppIconPng(std::wstring_view appId, int size) {
    if (appId.empty() || size <= 0 || size > 256) return {};
    std::wstring parseName = L"shell:AppsFolder\\" + std::wstring(appId);
    ComPtr<IShellItemImageFactory> factory;
    if (FAILED(SHCreateItemFromParsingName(parseName.c_str(), nullptr, IID_PPV_ARGS(&factory)))) {
        return {};
    }
    HBITMAP hbmp{};
    SIZE sz{size, size};
    if (FAILED(factory->GetImage(sz, SIIGBF_ICONONLY | SIIGBF_BIGGERSIZEOK, &hbmp)) || !hbmp) {
        return {};
    }

    std::wstring result;
    ComPtr<IWICImagingFactory> wic;
    if (SUCCEEDED(CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&wic)))) {
        ComPtr<IWICBitmap> wicBmp;
        if (SUCCEEDED(wic->CreateBitmapFromHBITMAP(hbmp, nullptr, WICBitmapUseAlpha, &wicBmp))) {
            ComPtr<IStream> stream;
            ComPtr<IWICBitmapEncoder> encoder;
            ComPtr<IWICBitmapFrameEncode> frame;
            if (SUCCEEDED(CreateStreamOnHGlobal(nullptr, TRUE, &stream)) &&
                SUCCEEDED(wic->CreateEncoder(GUID_ContainerFormatPng, nullptr, &encoder)) &&
                SUCCEEDED(encoder->Initialize(stream.Get(), WICBitmapEncoderNoCache)) &&
                SUCCEEDED(encoder->CreateNewFrame(&frame, nullptr)) &&
                SUCCEEDED(frame->Initialize(nullptr)) &&
                SUCCEEDED(frame->WriteSource(wicBmp.Get(), nullptr)) &&
                SUCCEEDED(frame->Commit()) &&
                SUCCEEDED(encoder->Commit())) {
                STATSTG stat{};
                if (SUCCEEDED(stream->Stat(&stat, STATFLAG_NONAME)) && stat.cbSize.QuadPart > 0 && stat.cbSize.QuadPart <= 512 * 1024) {
                    std::vector<BYTE> bytes(static_cast<size_t>(stat.cbSize.QuadPart));
                    LARGE_INTEGER zero{};
                    ULONG read = 0;
                    if (SUCCEEDED(stream->Seek(zero, STREAM_SEEK_SET, nullptr)) &&
                        SUCCEEDED(stream->Read(bytes.data(), static_cast<ULONG>(bytes.size()), &read)) && read == bytes.size()) {
                        DWORD chars = 0;
                        constexpr DWORD flags = CRYPT_STRING_BASE64 | CRYPT_STRING_NOCRLF;
                        if (CryptBinaryToStringW(bytes.data(), read, flags, nullptr, &chars) && chars > 0) {
                            result.resize(chars);
                            if (CryptBinaryToStringW(bytes.data(), read, flags, result.data(), &chars)) {
                                while (!result.empty() && result.back() == L'\0') result.pop_back();
                            } else {
                                result.clear();
                            }
                        }
                    }
                }
            }
        }
    }
    DeleteObject(hbmp);
    return result;
}

autostart_sync::AutoStartRegistrySnapshot readAutoStartRegistrySnapshot() {
    autostart_sync::AutoStartRegistrySnapshot snapshot{};

    DWORD bytes = 0;
    LSTATUS st = RegGetValueW(
        HKEY_CURRENT_USER,
        L"Software\\Microsoft\\Windows\\CurrentVersion\\Run",
        L"DotIsle",
        RRF_RT_REG_SZ | RRF_RT_REG_EXPAND_SZ | RRF_NOEXPAND,
        nullptr,
        nullptr,
        &bytes);
    if (st == ERROR_SUCCESS && bytes >= sizeof(wchar_t)) {
        std::wstring buf(bytes / sizeof(wchar_t) + 1, L'\0');
        DWORD bufBytes = static_cast<DWORD>(buf.size() * sizeof(wchar_t));
        if (RegGetValueW(
                HKEY_CURRENT_USER,
                L"Software\\Microsoft\\Windows\\CurrentVersion\\Run",
                L"DotIsle",
                RRF_RT_REG_SZ | RRF_RT_REG_EXPAND_SZ | RRF_NOEXPAND,
                nullptr,
                buf.data(),
                &bufBytes) == ERROR_SUCCESS) {
            size_t chars = bufBytes / sizeof(wchar_t);
            while (chars > 0 && buf[chars - 1] == L'\0') --chars;
            buf.resize(chars);
            snapshot.hasRunValue = !buf.empty();
            snapshot.runCommand = utf8::wideToUtf8(buf);
        }
    }

    DWORD approvedBytes = 0;
    LSTATUS approvedStatus = RegGetValueW(
        HKEY_CURRENT_USER,
        L"Software\\Microsoft\\Windows\\CurrentVersion\\Explorer\\StartupApproved\\Run",
        L"DotIsle",
        RRF_RT_REG_BINARY,
        nullptr,
        nullptr,
        &approvedBytes);
    if (approvedStatus == ERROR_SUCCESS && approvedBytes > 0 && approvedBytes <= 256) {
        snapshot.startupApprovedBytes.resize(approvedBytes);
        DWORD readBytes = approvedBytes;
        if (RegGetValueW(
                HKEY_CURRENT_USER,
                L"Software\\Microsoft\\Windows\\CurrentVersion\\Explorer\\StartupApproved\\Run",
                L"DotIsle",
                RRF_RT_REG_BINARY,
                nullptr,
                snapshot.startupApprovedBytes.data(),
                &readBytes) == ERROR_SUCCESS && readBytes > 0) {
            snapshot.startupApprovedBytes.resize(readBytes);
            snapshot.hasStartupApproved = true;
        } else {
            snapshot.startupApprovedBytes.clear();
        }
    }

    return snapshot;
}

bool readAutoStart(const std::wstring& expectedExecutablePath) {
    const auto snapshot = readAutoStartRegistrySnapshot();
    const std::string expectedUtf8 = expectedExecutablePath.empty()
        ? std::string{}
        : utf8::wideToUtf8(expectedExecutablePath);
    return autostart_sync::reconcileAutoStartState(false, snapshot, expectedUtf8, true).effectiveEnabled;
}

bool writeAutoStart(bool enabled, const std::wstring& executablePath) {
    UniqueRegKey key;
    if (RegOpenKeyExW(HKEY_CURRENT_USER, L"Software\\Microsoft\\Windows\\CurrentVersion\\Run", 0, KEY_SET_VALUE, key.put()) != ERROR_SUCCESS) {
        return false;
    }
    LSTATUS status = ERROR_SUCCESS;
    if (enabled) {
        std::wstring cmd = L"\"" + executablePath + L"\"";
        status = RegSetValueExW(key.get(), L"DotIsle", 0, REG_SZ,
            reinterpret_cast<const BYTE*>(cmd.c_str()),
            static_cast<DWORD>((cmd.size() + 1) * sizeof(wchar_t)));
        if (status == ERROR_SUCCESS) {
            // 若用户此前在任务管理器中禁用了 DotIsle，重新开启时清除 StartupApproved 禁用覆盖项
            UniqueRegKey approvedKey;
            if (RegOpenKeyExW(
                    HKEY_CURRENT_USER,
                    L"Software\\Microsoft\\Windows\\CurrentVersion\\Explorer\\StartupApproved\\Run",
                    0,
                    KEY_SET_VALUE,
                    approvedKey.put()) == ERROR_SUCCESS) {
                RegDeleteValueW(approvedKey.get(), L"DotIsle");
            }
        }
    } else {
        status = RegDeleteValueW(key.get(), L"DotIsle");
        if (status == ERROR_FILE_NOT_FOUND) status = ERROR_SUCCESS;
    }
    return status == ERROR_SUCCESS;
}

FavoriteResult favoriteNeteaseTrack(std::wstring_view title, std::wstring_view sourceId, bool invoke) {
    auto lowerSource = lowerCopy(sourceId);
    bool isNetease = lowerSource.find(L"netease") != std::wstring::npos || lowerSource.find(L"cloudmusic") != std::wstring::npos;
    if (!isNetease) {
        return {false, L"当前播放器暂不支持喜欢操作"};
    }
    if (title.empty()) {
        return {false, L"当前没有正在播放的歌曲"};
    }
    struct Search {
        std::wstring needle;
        HWND found{};
    } search{lowerCopy(title), nullptr};

    auto enumProc = [](HWND hwnd, LPARAM lp) -> BOOL {
        auto* s = reinterpret_cast<Search*>(lp);
        if (!IsWindowVisible(hwnd)) return TRUE;
        wchar_t text[1024]{};
        int n = GetWindowTextW(hwnd, text, ARRAYSIZE(text));
        if (n <= 0) return TRUE;
        if (lowerCopy(std::wstring_view(text, n)).find(s->needle) == std::wstring::npos) return TRUE;
        DWORD pid = 0;
        GetWindowThreadProcessId(hwnd, &pid);
        UniqueHandle proc(OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid));
        if (proc) {
            wchar_t path[32768]{};
            DWORD len = ARRAYSIZE(path);
            bool ok = QueryFullProcessImageNameW(proc.get(), 0, path, &len) != FALSE;
            proc.reset();
            if (ok && _wcsicmp(fs::path(std::wstring_view(path, len)).filename().c_str(), L"cloudmusic.exe") == 0) {
                s->found = hwnd;
                return FALSE;
            }
        }
        return TRUE;
    };
    EnumWindows(enumProc, reinterpret_cast<LPARAM>(&search));
    if (!search.found) {
        return {false, L"没有找到网易云当前歌曲窗口，请打开网易云后重试"};
    }
    if (!invoke) {
        return {true, L"网易云当前歌曲可通过原生 Ctrl+L 喜欢命令调用"};
    }
    if ((GetAsyncKeyState(VK_SHIFT) & 0x8000) || (GetAsyncKeyState(VK_CONTROL) & 0x8000) || (GetAsyncKeyState(VK_MENU) & 0x8000)) {
        return {false, L"请松开 Ctrl、Alt、Shift 后重试喜欢操作"};
    }
    HWND previous = GetForegroundWindow();
    bool minimized = IsIconic(search.found) != FALSE;
    if (minimized) ShowWindow(search.found, SW_RESTORE);
    if (!SetForegroundWindow(search.found)) {
        if (minimized) ShowWindow(search.found, SW_MINIMIZE);
        return {false, L"无法连接网易云窗口，请打开后重试"};
    }
    Sleep(90);
    wchar_t verify[1024]{};
    int n = GetWindowTextW(search.found, verify, ARRAYSIZE(verify));
    bool matched = GetForegroundWindow() == search.found &&
        lowerCopy(std::wstring_view(verify, std::max(0, n))).find(search.needle) != std::wstring::npos;
    UINT sent = 0;
    if (matched) {
        auto makeKey = [](WORD vk, bool up) {
            INPUT in{};
            in.type = INPUT_KEYBOARD;
            in.ki.wVk = vk;
            in.ki.dwFlags = up ? KEYEVENTF_KEYUP : 0;
            return in;
        };
        INPUT seq[4]{makeKey(VK_CONTROL, false), makeKey('L', false), makeKey('L', true), makeKey(VK_CONTROL, true)};
        sent = SendInput(4, seq, sizeof(INPUT));
        if (sent > 0 && sent < 4) {
            INPUT release[2]{makeKey('L', true), makeKey(VK_CONTROL, true)};
            SendInput(2, release, sizeof(INPUT));
        }
        if (sent == 4) Sleep(140);
    }
    if (minimized) ShowWindow(search.found, SW_MINIMIZE);
    if (previous && previous != search.found) SetForegroundWindow(previous);
    return {sent == 4, sent == 4 ? L"已向网易云提交喜欢 / 取消喜欢操作" : L"歌曲或窗口已切换，未执行喜欢操作"};
}

} // namespace island
