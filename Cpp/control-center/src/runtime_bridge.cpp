#include "cc/runtime_bridge.h"
#include "cc/async_bridge_worker.h"
#include "cc/config_backup.h"
#include "cc/i18n.h"
#include "cc/string_util.h"
#include "cc/system_model.h"

#include <algorithm>
#include <cctype>
#include <chrono>
#include <fstream>
#include <memory>

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>

#include <objbase.h>
#include <shellapi.h>
#include <shobjidl.h>
#include <wrl/client.h>
#include "utf8_util.h"
#endif

namespace dotisle::cc {

namespace {

std::string sanitizeApprovalFilename(std::string_view raw) {
    std::string out;
    out.reserve(std::min<std::size_t>(raw.size(), 96));
    for (unsigned char ch : raw) {
        if (out.size() >= 96) break;
        if (std::isalnum(ch) || ch == '-' || ch == '_') {
            out.push_back(static_cast<char>(ch));
        } else if (ch == '.' && !out.empty() && out.back() != '.') {
            out.push_back('.');
        } else if (out.empty() || out.back() != '_') {
            out.push_back('_');
        }
    }
    while (!out.empty() && (out.back() == '.' || out.back() == '_'))
        out.pop_back();
    while (!out.empty() && (out.front() == '.' || out.front() == '_'))
        out.erase(out.begin());
    return out.empty() ? "approval" : out;
}

bool isHotkeySettingKey(std::string_view key) noexcept {
    return key == "QuickReminderHotkey" || key == "IslandExpandHotkey" || key == "IslandToggleVisibleHotkey" ||
           key == "IslandCycleHotkey" || key == "ClipboardHotkey";
}

constexpr bool isAsciiAlpha(char ch) noexcept {
    return (ch >= 'A' && ch <= 'Z') || (ch >= 'a' && ch <= 'z');
}

bool hasControlCharsOrTooLong(std::string_view raw) noexcept {
    if (raw.empty() || raw.size() > 4096) return true;
    for (char ch : raw) {
        const auto uc = static_cast<unsigned char>(ch);
        if (uc < 0x20 || uc == 0x7f) return true;
    }
    return false;
}

bool hasDotDotSegment(std::string_view raw, std::size_t startPos) noexcept {
    std::size_t pos = startPos;
    while (pos <= raw.size()) {
        const std::size_t sep = raw.find_first_of("\\/", pos);
        const std::string_view seg = (sep == std::string_view::npos) ? raw.substr(pos) : raw.substr(pos, sep - pos);
        if (seg == "..") return true;
        if (sep == std::string_view::npos) break;
        pos = sep + 1;
    }
    return false;
}

std::optional<std::string> readTextFileBounded(const std::filesystem::path& path, std::size_t maxBytes) {
    std::error_code ec;
    if (!std::filesystem::is_regular_file(path, ec) || ec) return std::nullopt;
    const auto sz = std::filesystem::file_size(path, ec);
    if (ec || sz > maxBytes) return std::nullopt;

    std::ifstream ifs(path, std::ios::binary);
    if (!ifs) return std::nullopt;

    std::string content;
    content.reserve(static_cast<std::size_t>(std::min<std::uintmax_t>(sz, maxBytes)));
    char buf[8192];
    while (ifs) {
        ifs.read(buf, sizeof(buf));
        const auto got = static_cast<std::size_t>(ifs.gcount());
        if (got == 0) break;
        if (content.size() + got > maxBytes) return std::nullopt;
        content.append(buf, got);
    }
    if (ifs.bad()) return std::nullopt;
    return content;
}

bool saveJsonAtomically(const std::filesystem::path& path, const JsonValue& doc) {
    std::error_code ec;
    if (path.has_parent_path()) {
        std::filesystem::create_directories(path.parent_path(), ec);
        if (ec) return false;
    }
    const std::string payload = stringifyJson(doc, true) + "\n";
    auto tmpPath = path;
    tmpPath += ".tmp";
    {
        std::ofstream ofs(tmpPath, std::ios::binary | std::ios::trunc);
        if (!ofs) return false;
        ofs.write(payload.data(), static_cast<std::streamsize>(payload.size()));
        ofs.flush();
        if (!ofs.good()) return false;
    }
#ifdef _WIN32
    if (!MoveFileExW(tmpPath.c_str(), path.c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH)) {
        std::filesystem::remove(tmpPath, ec);
        return false;
    }
#else
    std::filesystem::rename(tmpPath, path, ec);
    if (ec) {
        std::filesystem::remove(tmpPath, ec);
        return false;
    }
#endif
    return true;
}

#ifdef _WIN32
using island::utf8ToWide;
using island::wideToUtf8;

bool readWindowsAutoStartImpl() {
    wchar_t buf[512]{};
    DWORD size = sizeof(buf);
    return RegGetValueW(HKEY_CURRENT_USER, L"Software\\Microsoft\\Windows\\CurrentVersion\\Run", L"DotIsle",
                        RRF_RT_REG_SZ, nullptr, buf, &size) == ERROR_SUCCESS &&
           buf[0] != 0;
}

bool writeWindowsAutoStartImpl(bool enabled, const std::filesystem::path& exeDir) {
    HKEY key = nullptr;
    if (RegOpenKeyExW(HKEY_CURRENT_USER, L"Software\\Microsoft\\Windows\\CurrentVersion\\Run", 0, KEY_SET_VALUE,
                      &key) != ERROR_SUCCESS) {
        return false;
    }
    LSTATUS status = ERROR_SUCCESS;
    if (enabled) {
        std::filesystem::path target = exeDir / L"LyricIsland.exe";
        std::error_code ec;
        if (!std::filesystem::is_regular_file(target, ec) || ec) {
            wchar_t selfPath[32768]{};
            GetModuleFileNameW(nullptr, selfPath, ARRAYSIZE(selfPath));
            target = std::filesystem::path(selfPath);
        }
        const std::wstring cmd = L"\"" + target.wstring() + L"\"";
        status = RegSetValueExW(key, L"DotIsle", 0, REG_SZ, reinterpret_cast<const BYTE*>(cmd.c_str()),
                                static_cast<DWORD>((cmd.size() + 1) * sizeof(wchar_t)));
    } else {
        status = RegDeleteValueW(key, L"DotIsle");
        if (status == ERROR_FILE_NOT_FOUND) status = ERROR_SUCCESS;
    }
    RegCloseKey(key);
    return status == ERROR_SUCCESS;
}

bool isSafeCanonicalWindowsDirectoryPath(std::wstring_view resolved) noexcept {
    if (resolved.empty() || resolved.size() > 4096) return false;
    for (wchar_t ch : resolved) {
        if (ch < 0x20 || ch == 0x7f) return false;
    }
    auto isAlphaW = [](wchar_t ch) noexcept { return (ch >= L'A' && ch <= L'Z') || (ch >= L'a' && ch <= L'z'); };
    if (resolved.starts_with(L"\\\\?\\")) {
        // Reject \\?\UNC\... remote shares; only allow \\?\X:\...
        if (resolved.size() < 7 || !isAlphaW(resolved[4]) || resolved[5] != L':' || resolved[6] != L'\\') {
            return false;
        }
        return !resolved.substr(6).contains(L':');
    }
    if (resolved.starts_with(L"\\\\") || resolved.starts_with(L"//")) return false;
    if (resolved.size() < 3 || !isAlphaW(resolved[0]) || resolved[1] != L':' ||
        (resolved[2] != L'\\' && resolved[2] != L'/')) {
        return false;
    }
    return !resolved.substr(2).contains(L':');
}

bool openDirectoryInExplorerImpl(const std::filesystem::path& dir, HWND hwnd) {
    const std::string rawUtf8 = wideToUtf8(dir.wstring());
    if (!isSafeLocalDataDirectoryPath(rawUtf8)) return false;

    std::error_code ec;
    std::filesystem::create_directories(dir, ec);
    if (ec) return false;

    if (!std::filesystem::is_directory(dir, ec) || ec) return false;

    const auto canonicalDir = std::filesystem::canonical(dir, ec);
    if (ec) return false;

    if (!std::filesystem::is_directory(canonicalDir, ec) || ec) return false;

    std::wstring target = canonicalDir.wstring();
    if (!isSafeCanonicalWindowsDirectoryPath(target)) return false;
    if (target.starts_with(L"\\\\?\\") && target.size() >= 7) {
        target.erase(0, 4);
    }

    const INT_PTR res =
        reinterpret_cast<INT_PTR>(ShellExecuteW(hwnd, L"explore", target.c_str(), nullptr, nullptr, SW_SHOWNORMAL));
    return res > 32;
}

bool openUrlInShellImpl(std::string_view url, HWND hwnd) {
    if (!isAllowedExternalUrl(url)) return false;
    const std::wstring wUrl = utf8ToWide(url);
    if (wUrl.empty()) return false;
    const INT_PTR res =
        reinterpret_cast<INT_PTR>(ShellExecuteW(hwnd, L"open", wUrl.c_str(), nullptr, nullptr, SW_SHOWNORMAL));
    return res > 32;
}

bool launchStandaloneUpdaterImpl(const std::filesystem::path& exeDir, std::string& outMessage) {
    const std::filesystem::path updaterExe = exeDir / L"DotIsle.Updater.exe";
    std::error_code ec;
    if (!std::filesystem::is_regular_file(updaterExe, ec) || ec) {
        outMessage = i18n::tr("cc.runtime.updater_not_found", "未找到同目录更新程序 DotIsle.Updater.exe");
        return false;
    }
    STARTUPINFOW si{sizeof(si)};
    PROCESS_INFORMATION pi{};
    std::wstring cmd = L"\"" + updaterExe.wstring() + L"\"";
    if (!CreateProcessW(updaterExe.c_str(), cmd.data(), nullptr, nullptr, FALSE, DETACHED_PROCESS, nullptr,
                        exeDir.c_str(), &si, &pi)) {
        outMessage = i18n::tr("cc.runtime.updater_launch_failed", "无法启动 DotIsle.Updater.exe");
        return false;
    }
    CloseHandle(pi.hThread);
    CloseHandle(pi.hProcess);
    outMessage = i18n::tr("cc.runtime.updater_launched_offline", "已离线启动更新程序 DotIsle.Updater.exe");
    return true;
}

bool launchIslandCoreImpl(const std::filesystem::path& exeDir, std::string& outMessage) {
    const std::filesystem::path islandExe = exeDir / L"LyricIsland.exe";
    std::error_code ec;
    if (!std::filesystem::is_regular_file(islandExe, ec) || ec) {
        outMessage = i18n::tr("cc.runtime.island_not_found", "未找到同目录主程序 LyricIsland.exe");
        return false;
    }
    STARTUPINFOW si{sizeof(si)};
    PROCESS_INFORMATION pi{};
    std::wstring cmd = L"\"" + islandExe.wstring() + L"\"";
    if (!CreateProcessW(islandExe.c_str(), cmd.data(), nullptr, nullptr, FALSE, DETACHED_PROCESS, nullptr,
                        exeDir.c_str(), &si, &pi)) {
        outMessage = i18n::tr("cc.runtime.island_launch_failed", "无法启动灵动岛主程序 LyricIsland.exe");
        return false;
    }
    CloseHandle(pi.hThread);
    CloseHandle(pi.hProcess);
    outMessage = i18n::tr("cc.runtime.island_launching", "正在启动灵动岛主程序 LyricIsland.exe…");
    return true;
}

struct ScopedComSta {
    bool shouldUninit = false;
    bool ok = false;

    ScopedComSta() {
        const HRESULT hr = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED | COINIT_DISABLE_OLE1DDE);
        if (SUCCEEDED(hr)) {
            shouldUninit = true;
            ok = true;
        } else if (hr == RPC_E_CHANGED_MODE) {
            ok = true;
        }
    }

    ~ScopedComSta() {
        if (shouldUninit) {
            CoUninitialize();
        }
    }
};

std::optional<std::filesystem::path> pickBackupSavePathImpl(const std::filesystem::path& defaultDir,
                                                            const std::string& suggestedFilename, HWND hwnd) {
    std::error_code ec;
    if (!defaultDir.empty()) {
        std::filesystem::create_directories(defaultDir, ec);
    }
    ScopedComSta com;
    if (!com.ok) {
        return std::nullopt;
    }

    Microsoft::WRL::ComPtr<IFileSaveDialog> dialog;
    if (FAILED(CoCreateInstance(CLSID_FileSaveDialog, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&dialog))) ||
        !dialog) {
        return std::nullopt;
    }

    DWORD options = 0;
    if (SUCCEEDED(dialog->GetOptions(&options))) {
        dialog->SetOptions(options | FOS_FORCEFILESYSTEM | FOS_NOCHANGEDIR | FOS_OVERWRITEPROMPT | FOS_PATHMUSTEXIST);
    }

    const std::wstring wFilterJson = utf8ToWide(i18n::tr("cc.dialog.filter_backup_json", "DotIsle 配置备份 (*.json)"));
    const std::wstring wFilterAll = utf8ToWide(i18n::tr("cc.dialog.filter_all_files", "所有文件 (*.*)"));
    const COMDLG_FILTERSPEC filters[2] = {
        {wFilterJson.c_str(), L"*.json"},
        {wFilterAll.c_str(), L"*.*"},
    };
    dialog->SetFileTypes(2, filters);
    dialog->SetFileTypeIndex(1);
    dialog->SetDefaultExtension(L"json");

    const std::wstring wTitle = utf8ToWide(i18n::tr("cc.dialog.backup_save_title", "导出 DotIsle 配置备份"));
    if (!wTitle.empty()) {
        dialog->SetTitle(wTitle.c_str());
    }

    const std::wstring initialName = utf8ToWide(suggestedFilename);
    if (!initialName.empty()) {
        dialog->SetFileName(initialName.c_str());
    }

    if (!defaultDir.empty()) {
        Microsoft::WRL::ComPtr<IShellItem> folder;
        if (SUCCEEDED(SHCreateItemFromParsingName(defaultDir.c_str(), nullptr, IID_PPV_ARGS(&folder))) && folder) {
            dialog->SetFolder(folder.Get());
        }
    }

    if (FAILED(dialog->Show(hwnd))) {
        return std::nullopt;
    }

    Microsoft::WRL::ComPtr<IShellItem> item;
    if (FAILED(dialog->GetResult(&item)) || !item) {
        return std::nullopt;
    }

    PWSTR pszPath = nullptr;
    if (FAILED(item->GetDisplayName(SIGDN_FILESYSPATH, &pszPath)) || !pszPath) {
        return std::nullopt;
    }
    std::filesystem::path result(pszPath);
    CoTaskMemFree(pszPath);
    return result;
}

std::optional<std::filesystem::path> pickBackupOpenPathImpl(const std::filesystem::path& defaultDir, HWND hwnd) {
    ScopedComSta com;
    if (!com.ok) {
        return std::nullopt;
    }

    Microsoft::WRL::ComPtr<IFileOpenDialog> dialog;
    if (FAILED(CoCreateInstance(CLSID_FileOpenDialog, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&dialog))) ||
        !dialog) {
        return std::nullopt;
    }

    DWORD options = 0;
    if (SUCCEEDED(dialog->GetOptions(&options))) {
        dialog->SetOptions(options | FOS_FORCEFILESYSTEM | FOS_NOCHANGEDIR | FOS_FILEMUSTEXIST | FOS_PATHMUSTEXIST);
    }

    const std::wstring wFilterJson = utf8ToWide(i18n::tr("cc.dialog.filter_backup_json", "DotIsle 配置备份 (*.json)"));
    const std::wstring wFilterAll = utf8ToWide(i18n::tr("cc.dialog.filter_all_files", "所有文件 (*.*)"));
    const COMDLG_FILTERSPEC filters[2] = {
        {wFilterJson.c_str(), L"*.json"},
        {wFilterAll.c_str(), L"*.*"},
    };
    dialog->SetFileTypes(2, filters);
    dialog->SetFileTypeIndex(1);

    const std::wstring wTitle =
        utf8ToWide(i18n::tr("cc.dialog.backup_open_title", "导入 DotIsle 配置备份或 settings.json"));
    if (!wTitle.empty()) {
        dialog->SetTitle(wTitle.c_str());
    }

    if (!defaultDir.empty()) {
        Microsoft::WRL::ComPtr<IShellItem> folder;
        if (SUCCEEDED(SHCreateItemFromParsingName(defaultDir.c_str(), nullptr, IID_PPV_ARGS(&folder))) && folder) {
            dialog->SetFolder(folder.Get());
        }
    }

    if (FAILED(dialog->Show(hwnd))) {
        return std::nullopt;
    }

    Microsoft::WRL::ComPtr<IShellItem> item;
    if (FAILED(dialog->GetResult(&item)) || !item) {
        return std::nullopt;
    }

    PWSTR pszPath = nullptr;
    if (FAILED(item->GetDisplayName(SIGDN_FILESYSPATH, &pszPath)) || !pszPath) {
        return std::nullopt;
    }
    std::filesystem::path result(pszPath);
    CoTaskMemFree(pszPath);
    return result;
}
#endif

} // namespace

bool isSafeWindowsLocalDrivePath(std::string_view raw) noexcept {
    if (hasControlCharsOrTooLong(raw)) return false;
    if (raw.starts_with("\\\\") || raw.starts_with("//") || raw.starts_with("\\?") || raw.starts_with("/?") ||
        raw.starts_with("\\.") || raw.starts_with("/.")) {
        return false;
    }
    if (raw.size() < 3 || !isAsciiAlpha(raw[0]) || raw[1] != ':' || (raw[2] != '\\' && raw[2] != '/')) {
        return false;
    }
    if (raw.substr(2).contains(':')) return false;
    if (hasDotDotSegment(raw, 3)) return false;
    return true;
}

bool isSafeLocalDataDirectoryPath(std::string_view raw) noexcept {
    if (isSafeWindowsLocalDrivePath(raw)) return true;
#ifdef _WIN32
    return false;
#else
    if (hasControlCharsOrTooLong(raw)) return false;
    if (raw.starts_with("//") || raw.starts_with("\\\\")) return false;
    if (raw.front() != '/') return false;
    if (raw.contains(':')) return false;
    if (raw.contains('\\')) return false;
    if (hasDotDotSegment(raw, 1)) return false;
    return true;
#endif
}

bool isAllowedExternalUrl(std::string_view url) noexcept {
    if (url.empty() || url.size() > 512u) return false;
    for (unsigned char c : url) {
        if (c <= 0x20u || c >= 0x7Fu || c == '"' || c == '<' || c == '>' || c == '\\' || c == '`') {
            return false;
        }
    }
    const std::string lower = toLowerAscii(url);
    // Explicitly allowlisted Windows Settings deep links only.
    if (lower == "ms-settings:privacy-notifications" || lower == "ms-settings:notifications") {
        return true;
    }
    constexpr std::string_view kHttpsPrefix = "https://";
    if (!lower.starts_with(kHttpsPrefix)) {
        return false;
    }
    const std::string_view rest = url.substr(kHttpsPrefix.size());
    const std::size_t slashPos = rest.find('/');
    const std::string_view authority = (slashPos == std::string_view::npos) ? rest : rest.substr(0, slashPos);
    if (authority.empty() || authority.contains('@') || !authority.contains('.') || authority.front() == '.' ||
        authority.back() == '.') {
        return false;
    }
    return true;
}

std::filesystem::path resolveDataDirectory(const std::filesystem::path& exeDir, const std::filesystem::path& cliDataDir,
                                           const std::filesystem::path& envDataDir,
                                           const std::filesystem::path& appDataDir) {
    if (!cliDataDir.empty()) return cliDataDir;
    if (!envDataDir.empty()) return envDataDir;

    std::error_code ec;
    if (!exeDir.empty() && std::filesystem::exists(exeDir / "Portable.json", ec) && !ec) {
        return exeDir / "Data";
    }
    if (!exeDir.empty()) {
        const auto installedPath = exeDir / "Installed.json";
        if (auto content = readTextFileBounded(installedPath, kMaxInstalledJsonFileBytes)) {
            if (auto parsed = parseJson(*content); parsed && parsed->isObject()) {
                if (const auto* d = parsed->find("dataDirectory");
                    d && d->isString() && isSafeLocalDataDirectoryPath(d->asString())) {
                    return std::filesystem::path(d->asString());
                }
            }
        }
    }
    if (!appDataDir.empty()) {
        return appDataDir / "DotIsle" / "V3";
    }
    if (!exeDir.empty()) {
        return exeDir / "Data";
    }
    return std::filesystem::path("Data");
}

ControlCenterLaunchOptions parseControlCenterArgs(const std::vector<std::string>& args) {
    ControlCenterLaunchOptions opts{};
    for (std::size_t i = 0; i < args.size(); ++i) {
        const std::string_view arg = args[i];
        if (arg == "--warm") {
            opts.warm = true;
        } else if (arg == "--data-dir" && i + 1 < args.size()) {
            opts.dataDir = std::filesystem::path(args[++i]);
        } else if (arg.starts_with("--data-dir=")) {
            opts.dataDir = std::filesystem::path(arg.substr(11));
        } else if (arg == "--page" && i + 1 < args.size()) {
            opts.initialPage = args[++i];
        } else if (arg.starts_with("--page=")) {
            opts.initialPage = std::string(arg.substr(7));
        }
    }
    return opts;
}

InitialWindowSizePx computeInitialWindowClientSizePx(float dpi, int workAreaWidthPx, int workAreaHeightPx) noexcept {
    constexpr float kDefaultDipW = 1200.0f;
    constexpr float kDefaultDipH = 780.0f;
    constexpr float kMinDipW = 680.0f;
    constexpr float kMinDipH = 500.0f;

    const float scale = std::max(96.0f, dpi) / 96.0f;
    int width = static_cast<int>(std::lround(kDefaultDipW * scale));
    int height = static_cast<int>(std::lround(kDefaultDipH * scale));
    const int minW = static_cast<int>(std::lround(kMinDipW * scale));
    const int minH = static_cast<int>(std::lround(kMinDipH * scale));

    if (workAreaWidthPx > 0) {
        const int maxW = std::max(1, workAreaWidthPx - static_cast<int>(std::lround(48.0f * scale)));
        width = std::min(width, maxW);
        if (maxW >= minW) width = std::max(width, minW);
    }
    if (workAreaHeightPx > 0) {
        const int maxH = std::max(1, workAreaHeightPx - static_cast<int>(std::lround(64.0f * scale)));
        height = std::min(height, maxH);
        if (maxH >= minH) height = std::max(height, minH);
    }
    return InitialWindowSizePx{std::max(1, width), std::max(1, height)};
}

PendingPageRoute resolvePendingPageRoute(std::string_view pendingPage) noexcept {
    const std::string lower = toLowerAscii(pendingPage);
    if (lower == "overview" || lower == "island" || lower == "island_core" || lower == "appearance" ||
        lower == "plugins" || lower == "multimonitor") {
        return {PageId::Island, std::nullopt};
    }
    if (lower == "todos") {
        return {PageId::FocusClipboard, InboxFilter::Todo};
    }
    if (lower == "focus" || lower == "timers" || lower == "pomodoro") {
        return {PageId::FocusClipboard, InboxFilter::Timer};
    }
    if (lower == "clipboard" || lower == "shelf" || lower == "calendar" || lower == "focus_clipboard") {
        return {PageId::FocusClipboard, std::nullopt};
    }
    if (lower == "widgets") {
        return {PageId::Widgets, std::nullopt};
    }
    if (lower == "music" || lower == "lyrics" || lower == "music_lyrics") {
        return {PageId::MusicLyrics, std::nullopt};
    }
    if (lower == "notifications") {
        return {PageId::NotificationsDevices, InboxFilter::Notice};
    }
    if (lower == "devices" || lower == "inbox" || lower == "im" || lower == "integrations" ||
        lower == "notifications_devices") {
        return {PageId::NotificationsDevices, InboxFilter::All};
    }
    if (lower == "ai" || lower == "quota" || lower == "ai_quota" || lower == "ai_sessions") {
        return {PageId::AiQuota, std::nullopt};
    }
    if (lower == "mail" || lower == "mailbox" || lower == "mail_verify" || lower == "otp") {
        return {PageId::MailVerify, std::nullopt};
    }
    if (lower == "health" || lower == "reminders" || lower == "hydration" || lower == "sedentary" ||
        lower == "health_reminders") {
        return {PageId::HealthReminders, std::nullopt};
    }
    if (lower == "settings" || lower == "system" || lower == "updates" || lower == "hotkeys") {
        return {PageId::System, std::nullopt};
    }
    return {PageId::Island, std::nullopt};
}

PageId resolveStartPageId(std::string_view startPage) noexcept {
    return resolvePendingPageRoute(startPage).page;
}

std::optional<std::string> formatWin32HotkeyCombo(std::uint32_t vkCode, bool ctrl, bool alt, bool shift, bool win) {
    if (!ctrl && !alt && !shift && !win) return std::nullopt;
    // Ignore standalone modifier keys (VK_SHIFT=0x10, VK_CONTROL=0x11, VK_MENU=0x12, VK_LWIN=0x5B, VK_RWIN=0x5C)
    if (vkCode == 0x10u || vkCode == 0x11u || vkCode == 0x12u || vkCode == 0x5Bu || vkCode == 0x5Cu ||
        vkCode == 0xA0u || vkCode == 0xA1u || vkCode == 0xA2u || vkCode == 0xA3u || vkCode == 0xA4u ||
        vkCode == 0xA5u) {
        return std::nullopt;
    }

    std::string mainKey;
    if (vkCode >= static_cast<std::uint32_t>('A') && vkCode <= static_cast<std::uint32_t>('Z')) {
        mainKey.push_back(static_cast<char>(vkCode));
    } else if (vkCode >= static_cast<std::uint32_t>('0') && vkCode <= static_cast<std::uint32_t>('9')) {
        mainKey.push_back(static_cast<char>(vkCode));
    } else if (vkCode >= 0x70u && vkCode <= 0x87u) { // VK_F1 (0x70) .. VK_F24 (0x87)
        mainKey = "F" + std::to_string(static_cast<int>(vkCode - 0x70u + 1u));
    } else {
        return std::nullopt;
    }

    std::string combo;
    auto append = [&](std::string_view seg) {
        if (!combo.empty()) combo.push_back('+');
        combo.append(seg);
    };
    if (ctrl) append("Ctrl");
    if (alt) append("Alt");
    if (shift) append("Shift");
    if (win) append("Win");
    append(mainKey);
    return normalizeHotkeyCombo(combo);
}

std::optional<std::filesystem::path> writeOfflineDiagnosticsFile(const ControlCenterState& state,
                                                                 const std::filesystem::path& dataDir) {
    if (dataDir.empty()) return std::nullopt;
    const auto outPath = dataDir / "dotisle-diagnostics.json";
    const auto& s = state.store.settings();

    JsonValue diag = JsonValue::object();
    diag.set("version", state.live.version.empty() ? std::string(DOTISLE_VERSION_STR) : state.live.version);
    diag.set("offline", !state.live.connected);
    diag.set("dataDirectory", dataDir.string());
    diag.set("settingsPath", (dataDir / "settings.json").string());
    diag.set("dockMode", s.dockMode);
    diag.set("islandMaterial", s.islandMaterial);
    diag.set("autoStart", s.autoStart);
    diag.set("updateChannel", s.updateChannel);
    diag.set("updateSource", s.updateSource);
    diag.set("widgetCount", static_cast<int>(s.desktopWidgets.size()));

    JsonValue hotkeys = JsonValue::object();
    hotkeys.set("QuickReminderHotkey", s.hotkeys.quickReminder);
    hotkeys.set("IslandExpandHotkey", s.hotkeys.islandExpand);
    hotkeys.set("IslandToggleVisibleHotkey", s.hotkeys.islandToggleVisible);
    hotkeys.set("IslandCycleHotkey", s.hotkeys.islandCycle);
    hotkeys.set("ClipboardHotkey", s.hotkeys.clipboard);
    diag.set("hotkeys", std::move(hotkeys));

    if (!saveJsonAtomically(outPath, diag)) {
        return std::nullopt;
    }
    return outPath;
}

std::optional<std::filesystem::path> writeOfflineAiApprovalDecisionFile(const JsonValue& payload,
                                                                        const std::filesystem::path& baseDir) {
    if (baseDir.empty()) return std::nullopt;
    std::string sid;
    std::string apprId;
    std::string decision = "approve";
    std::string reason;
    if (payload.isObject()) {
        if (const auto* v = payload.find("sessionId"); v && v->isString()) sid = v->asString();
        if (const auto* v = payload.find("approvalId"); v && v->isString()) apprId = v->asString();
        if (const auto* v = payload.find("decision"); v && v->isString()) decision = v->asString();
        if (const auto* v = payload.find("reason"); v && v->isString()) reason = v->asString();
    }
    const std::string effectiveId = !apprId.empty() ? apprId : sid;
    const auto nowMs =
        std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::system_clock::now().time_since_epoch())
            .count();
    JsonValue doc = JsonValue::object();
    doc.set("sessionId", sid);
    doc.set("approvalId", effectiveId);
    doc.set("decision", decision);
    doc.set("reason", reason);
    doc.set("decidedAtMs", static_cast<double>(nowMs));

    const std::filesystem::path outPath = baseDir / "decisions" / (sanitizeApprovalFilename(effectiveId) + ".json");
    if (!saveJsonAtomically(outPath, doc)) {
        return std::nullopt;
    }
    return outPath;
}

PlatformOps makeNativePlatformOps(const std::filesystem::path& exeDir, void* windowHandle) {
    PlatformOps ops{};
#ifdef _WIN32
    HWND hwnd = reinterpret_cast<HWND>(windowHandle);
    ops.openDirectory = [hwnd](const std::filesystem::path& dir) { return openDirectoryInExplorerImpl(dir, hwnd); };
    ops.openUrl = [hwnd](std::string_view url) { return openUrlInShellImpl(url, hwnd); };
    ops.writeAutoStart = [exeDir](bool enabled) { return writeWindowsAutoStartImpl(enabled, exeDir); };
    ops.readAutoStart = []() -> std::optional<bool> { return readWindowsAutoStartImpl(); };
    ops.launchUpdater = [exeDir](std::string& outMessage) { return launchStandaloneUpdaterImpl(exeDir, outMessage); };
    ops.launchIsland = [exeDir](std::string& outMessage) { return launchIslandCoreImpl(exeDir, outMessage); };
    ops.pickBackupSavePath = [hwnd](const std::filesystem::path& defaultDir, const std::string& suggestedFilename) {
        return pickBackupSavePathImpl(defaultDir, suggestedFilename, hwnd);
    };
    ops.pickBackupOpenPath = [hwnd](const std::filesystem::path& defaultDir) {
        return pickBackupOpenPathImpl(defaultDir, hwnd);
    };
#else
    (void)exeDir;
    (void)windowHandle;
    ops.openDirectory = [](const std::filesystem::path&) { return false; };
    ops.openUrl = [](std::string_view) { return false; };
    ops.writeAutoStart = [](bool) { return false; };
    ops.readAutoStart = []() -> std::optional<bool> { return std::nullopt; };
    ops.launchUpdater = [](std::string& outMessage) {
        outMessage = i18n::tr("cc.runtime.updater_unsupported_platform", "当前平台不支持启动 DotIsle.Updater.exe");
        return false;
    };
    ops.launchIsland = [](std::string& outMessage) {
        outMessage = i18n::tr("cc.runtime.island_unsupported_platform", "当前平台不支持启动 LyricIsland.exe");
        return false;
    };
    ops.pickBackupSavePath = [](const std::filesystem::path&,
                                const std::string&) -> std::optional<std::filesystem::path> { return std::nullopt; };
    ops.pickBackupOpenPath = [](const std::filesystem::path&) -> std::optional<std::filesystem::path> {
        return std::nullopt;
    };
#endif
    return ops;
}

RuntimeBridge::RuntimeBridge(ControlCenterState& state, IpcSendFn ipcSend, std::filesystem::path dataDir,
                             PlatformOps ops)
    : state_(state), ipcSend_(std::move(ipcSend)), dataDir_(std::move(dataDir)), ops_(std::move(ops)) {}

std::filesystem::path RuntimeBridge::activeDataDir() const {
    if (!state_.live.dataDirectory.empty() && isSafeLocalDataDirectoryPath(state_.live.dataDirectory)) {
        return std::filesystem::path(state_.live.dataDirectory);
    }
    return dataDir_;
}

std::filesystem::path RuntimeBridge::settingsFilePath() const {
    return activeDataDir() / "settings.json";
}

void RuntimeBridge::applyThemeFromSettings(bool notifyPlatform) {
    const auto& themeName = state_.store.settings().settingsTheme;
    ThemeMode next = state_.themeMode;
    if (themeName == "Dark") {
        next = ThemeMode::Dark;
    } else if (themeName == "Light") {
        next = ThemeMode::Light;
    } else if (themeName == "System" && state_.live.settingsDarkKnown) {
        next = state_.live.settingsDark ? ThemeMode::Dark : ThemeMode::Light;
    }
    const bool changed = (state_.themeMode != next);
    state_.themeMode = next;
    if (notifyPlatform && changed && ops_.onThemeChanged) {
        ops_.onThemeChanged();
    }
}

void RuntimeBridge::applyLanguageFromSettings(bool notifyPlatform) {
    const std::string prevLocale = i18n::currentLocale();
    const std::string norm = i18n::normalizeLanguageSetting(state_.store.settings().language);
    state_.store.settings().language = norm;
    i18n::setLanguage(norm);
    const bool changed = (prevLocale != i18n::currentLocale());
    if (notifyPlatform && changed && ops_.onLanguageChanged) {
        ops_.onLanguageChanged();
    }
}

void RuntimeBridge::refreshBackupSummary() {
    const auto dir = activeDataDir();
    if (dir.empty()) {
        state_.autoBackupCount = 0;
        state_.latestBackupTime.clear();
        state_.latestBackupName.clear();
        return;
    }
    const auto entries = listBackups(dir);
    int validCount = 0;
    const BackupEntryInfo* latest = nullptr;
    for (const auto& entry : entries) {
        if (!entry.valid) continue;
        ++validCount;
        if (latest == nullptr) {
            latest = &entry;
        }
    }
    state_.autoBackupCount = validCount;
    if (latest != nullptr) {
        state_.latestBackupName = latest->filename;
        state_.latestBackupTime = latest->exportedAt.empty() ? latest->filename : latest->exportedAt;
    } else {
        state_.latestBackupName.clear();
        state_.latestBackupTime.clear();
    }
}

void RuntimeBridge::notifyCoreSettingsReloaded(std::string_view onlineMessage, std::string_view offlineMessage) {
    if (asyncWorker_) {
        AsyncCommandRequest req{};
        req.category = AsyncCommandCategory::ReloadSettings;
        req.command = "reloadSettings";
        req.payload = JsonValue(nullptr);
        req.onlineMessage = std::string(onlineMessage);
        req.offlineMessage = std::string(offlineMessage);
        asyncWorker_->enqueueCommand(std::move(req));
        return;
    }
    const IpcResponse resp = ipcSend_ ? ipcSend_("reloadSettings", JsonValue(nullptr))
                                      : IpcResponse{false, "IPC unavailable", JsonValue::object(), true};
    AsyncCommandResult res{};
    res.category = AsyncCommandCategory::ReloadSettings;
    res.command = "reloadSettings";
    res.onlineMessage = std::string(onlineMessage);
    res.offlineMessage = std::string(offlineMessage);
    res.response = resp;
    (void)applyCommandResult(res);
}

void RuntimeBridge::persistOffline(std::string_view contextNotice, StatusBannerSeverity severity) {
    const auto target = settingsFilePath();
    if (state_.store.saveToFile(target)) {
        if (!contextNotice.empty()) {
            state_.setStatusBanner(std::string(contextNotice), severity);
        }
    } else {
        state_.setStatusBanner(
            trState(state_, "cc.banner.offline_save_failed", "离线保存 settings.json 失败，请检查目录写入权限"),
            StatusBannerSeverity::Error);
    }
}

bool RuntimeBridge::applyPolledResponse(const IpcResponse& resp, bool* outChanged) {
    const bool prevConnected = state_.live.connected;
    const ThemeMode prevTheme = state_.themeMode;
    if (resp.success) {
        const std::string dump = stringifyJson(resp.payload);
        bool changed = (!prevConnected || dump != lastPolledPayloadDump_);
        applyStateSnapshot(resp.payload, state_.live, state_.store);
        applyThemeFromSettings(true);
        applyLanguageFromSettings(true);
        if (prevTheme != state_.themeMode) {
            changed = true;
        }
        const std::uint64_t reqId = state_.live.pendingRequestId;
        const bool hasNewPendingId = (reqId != 0 && reqId != lastConsumedPendingRequestId_);
        if (state_.live.pendingPage.empty() && !hasNewPendingId) {
            lastConsumedPendingPage_.clear();
        } else {
            const bool isNewPending =
                (reqId != 0) ? hasNewPendingId : (state_.live.pendingPage != lastConsumedPendingPage_);
            if (isNewPending) {
                if (!state_.live.pendingPage.empty()) {
                    const auto route = resolvePendingPageRoute(state_.live.pendingPage);
                    state_.activePage = route.page;
                    state_.scrollOffsetY = 0.0f;
                    if (route.inboxFilter.has_value()) {
                        state_.inboxFilter = *route.inboxFilter;
                    }
                }
                lastConsumedPendingRequestId_ = reqId;
                lastConsumedPendingPage_ = state_.live.pendingPage;
                state_.live.pendingPage.clear();
                JsonValue ack = JsonValue::object();
                ack.set("requestId", static_cast<double>(reqId));
                if (asyncWorker_) {
                    AsyncCommandRequest ackReq{};
                    ackReq.category = AsyncCommandCategory::PageSeen;
                    ackReq.command = "pageSeen";
                    ackReq.payload = std::move(ack);
                    asyncWorker_->enqueueCommand(std::move(ackReq));
                } else if (ipcSend_) {
                    (void)ipcSend_("pageSeen", ack);
                }
                if (ops_.showWindow) {
                    ops_.showWindow();
                }
                changed = true;
            }
        }
        lastPolledPayloadDump_ = dump;
        if (outChanged) {
            *outChanged = changed;
        }
        return true;
    }
    if (resp.offline) {
        state_.live.connected = false;
        if (prevConnected) {
            state_.live.isPlaying = false;
            state_.live.islandVisible = false;
            state_.live.title.clear();
            state_.live.artist.clear();
            state_.live.currentLine.clear();
            state_.live.notificationAccess = "unknown";
            state_.live.notificationListening = false;
            state_.live.notificationStatusMessage.clear();
            state_.live.renderHealth = RenderHealthState{};
        }
    }
    if (outChanged) {
        *outChanged = (prevConnected != state_.live.connected);
    }
    return false;
}

bool RuntimeBridge::refreshFromServer() {
    if (!ipcSend_) {
        state_.live.connected = false;
        return false;
    }
    return applyPolledResponse(ipcSend_("state", JsonValue(nullptr)));
}

void RuntimeBridge::bootstrap(bool queryServerSync, std::string_view initialPageOverride) {
    // 1. Load local Data/settings.json first so offline startup has real persisted state.
    if (!dataDir_.empty()) {
        const auto localFile = dataDir_ / "settings.json";
        if (state_.store.loadFromFile(localFile)) {
            if (state_.live.dataDirectory.empty()) {
                state_.live.dataDirectory = dataDir_.string();
            }
        } else if (state_.live.dataDirectory.empty()) {
            state_.live.dataDirectory = dataDir_.string();
        }
    }

    // 2. Optionally query live island-core snapshot over Named Pipe.
    const bool online = queryServerSync ? refreshFromServer() : false;

    // 3. When offline, reconcile real Windows Run registry state and local plugins directory if available.
    if (!online) {
        if (ops_.readAutoStart) {
            if (const auto regAutoStart = ops_.readAutoStart(); regAutoStart.has_value()) {
                state_.store.settings().autoStart = *regAutoStart;
                state_.store.syncToRaw();
            }
        }
        const auto dir = activeDataDir();
        if (!dir.empty()) {
            state_.live.pluginsDirectory = (dir / "plugins").string();
            state_.live.pluginManifests = discoverLocalPlugins(dir, state_.store.settings().plugins);
        }
    }

    // 4. Apply initial theme, language, backup summary, and configured start page.
    i18n::init({}, state_.store.settings().language);
    applyThemeFromSettings(true);
    applyLanguageFromSettings(true);
    if (state_.imapServerInput.value.empty() && !state_.store.settings().imapAccount.server.empty()) {
        state_.imapServerInput.setText(state_.store.settings().imapAccount.server);
    }
    if (state_.imapAddressInput.value.empty() && !state_.store.settings().imapAccount.address.empty()) {
        state_.imapAddressInput.setText(state_.store.settings().imapAccount.address);
    }
    refreshBackupSummary();
    const std::string_view startPage = !initialPageOverride.empty()
                                           ? initialPageOverride
                                           : std::string_view(state_.store.settings().controlCenterStartPage);
    const auto startRoute = resolvePendingPageRoute(startPage);
    state_.activePage = startRoute.page;
    if (startRoute.inboxFilter.has_value()) {
        state_.inboxFilter = *startRoute.inboxFilter;
    }
}

bool RuntimeBridge::pollState() {
    return refreshFromServer();
}

void RuntimeBridge::handleSettingChanged(std::string_view key, const JsonValue& value) {
    if (key == "SettingsTheme") {
        applyThemeFromSettings(true);
    } else if (key == "Language") {
        applyLanguageFromSettings(true);
    }

    if (asyncWorker_) {
        const bool isOrdered = (key == "AutoStart" || isHotkeySettingKey(key));
        if (!isOrdered) {
            JsonValue payload = JsonValue::object();
            payload.set("key", std::string(key));
            payload.set("value", value);
            asyncWorker_->enqueueMutation("setting:" + std::string(key), "update", std::move(payload), state_.store,
                                          settingsFilePath());
            return;
        }
        AsyncCommandRequest req{};
        req.category = AsyncCommandCategory::Setting;
        req.command = "update";
        req.settingKey = std::string(key);
        req.payload = value;
        req.offlineSnapshot = state_.store;
        req.offlinePath = settingsFilePath();
        req.needsOfflinePersist = true;
        req.refreshStateOnSuccess = isHotkeySettingKey(key);
        req.refreshStateOnError = true;
        asyncWorker_->enqueueCommand(std::move(req));
        return;
    }

    JsonValue payload = JsonValue::object();
    payload.set("key", std::string(key));
    payload.set("value", value);

    const IpcResponse resp =
        ipcSend_ ? ipcSend_("update", payload) : IpcResponse{false, "IPC unavailable", JsonValue::object(), true};

    if (resp.success) {
        state_.live.connected = true;
        if (isHotkeySettingKey(key)) {
            refreshFromServer();
        }
        return;
    }

    if (resp.offline) {
        state_.live.connected = false;
        if (key == "AutoStart" && value.isBool() && ops_.writeAutoStart) {
            const bool ok = ops_.writeAutoStart(value.asBool());
            persistOffline(ok ? (value.asBool() ? trState(state_, "cc.runtime.offline_autostart_enabled",
                                                          "离线模式：已写入开机自启注册表并保存设置")
                                                : trState(state_, "cc.runtime.offline_autostart_disabled",
                                                          "离线模式：已取消开机自启并保存设置"))
                              : trState(state_, "cc.runtime.offline_autostart_reg_failed",
                                        "离线模式：开机自启注册表写入失败，仅保存配置文件"),
                           ok ? StatusBannerSeverity::Info : StatusBannerSeverity::Error);
            return;
        }
        persistOffline(trState(state_, "cc.banner.offline_saved", "离线模式：设置已原子保存至 settings.json"),
                       StatusBannerSeverity::Info);
        return;
    }

    // Online server rejected the mutation (e.g., hotkey conflict or validation failure).
    if (!resp.error.empty()) {
        state_.setStatusBanner(resp.error, StatusBannerSeverity::Error);
        if (isHotkeySettingKey(key)) {
            state_.hotkeyConflictMessage = resp.error;
        }
    }
    refreshFromServer();
}

void RuntimeBridge::handleActionCommand(std::string_view command) {
    if (command == "openDataDir") {
        const auto dir = activeDataDir();
        const bool ok = ops_.openDirectory ? ops_.openDirectory(dir) : false;
        state_.setStatusBanner(
            ok ? formatPlaceholder(trState(state_, "cc.runtime.open_data_dir_ok", "已打开数据目录：{path}"), "{path}",
                                   dir.string())
               : formatPlaceholder(trState(state_, "cc.runtime.open_data_dir_failed", "无法打开数据目录：{path}"),
                                   "{path}", dir.string()),
            ok ? StatusBannerSeverity::Info : StatusBannerSeverity::Error);
        return;
    }

    if (asyncWorker_) {
        if (command == "reconnect") {
            state_.reconnecting = true;
        }
        AsyncCommandRequest req{};
        req.category = AsyncCommandCategory::Action;
        req.command = std::string(command);
        req.payload = JsonValue(nullptr);
        req.offlineSnapshot = state_.store;
        req.offlinePath = settingsFilePath();
        req.needsOfflinePersist = (command == "resetSettingsColors");
        req.refreshStateOnSuccess = (command == "resetSettingsColors");
        asyncWorker_->enqueueCommand(std::move(req));
        return;
    }

    if (command == "reconnect") {
        state_.reconnecting = true;
        const bool ok = refreshFromServer();
        state_.reconnecting = false;
        if (ok) {
            state_.setStatusBanner(trState(state_, "cc.banner.reconnected", "已重新连接到灵动岛核心服务"),
                                   StatusBannerSeverity::Info);
        } else {
            state_.live.connected = false;
            state_.setStatusBanner(
                trState(state_, "cc.banner.connect_failed", "未能连接到灵动岛主程序，请确认 LyricIsland.exe 已运行"),
                StatusBannerSeverity::Error);
        }
        return;
    }
    if (command == "reloadWidgets" || command == "reloadState") {
        if (!refreshFromServer() && !dataDir_.empty()) {
            state_.store.loadFromFile(settingsFilePath());
            applyThemeFromSettings(true);
            state_.setStatusBanner(
                trState(state_, "cc.banner.offline_reloaded", "离线模式：已从本地 settings.json 重新加载配置"),
                StatusBannerSeverity::Info);
        }
        return;
    }

    const IpcResponse resp = ipcSend_ ? ipcSend_(command, JsonValue(nullptr))
                                      : IpcResponse{false, "IPC unavailable", JsonValue::object(), true};
    if (resp.success) {
        state_.live.connected = true;
        if (command == "historyMarkAllRead" || command == "hydrationRecord" || command == "notificationRecheck" ||
            command == "aiQuotaRefresh" || command == "aiSessionRefresh") {
            applyStateSnapshot(resp.payload, state_.live, state_.store);
        } else if (command == "resetSettingsColors") {
            refreshFromServer();
        }
        return;
    }

    if (resp.offline) {
        state_.live.connected = false;
        if (command == "resetSettingsColors") {
            persistOffline(
                trState(state_, "cc.banner.offline_theme_restored", "离线模式：已恢复默认配色并写入 settings.json"),
                StatusBannerSeverity::Info);
        } else {
            state_.setStatusBanner(trState(state_, "cc.banner.island_not_running_deferred",
                                           "灵动岛未运行，该实时操作将在灵动岛启动后生效"),
                                   StatusBannerSeverity::Warning);
        }
        return;
    }

    if (!resp.error.empty()) {
        state_.setStatusBanner(resp.error, StatusBannerSeverity::Error);
    }
}

void RuntimeBridge::handleWidgetCommand(std::string_view command, const JsonValue& payload) {
    if (asyncWorker_) {
        if (command == "widgetUpdate") {
            asyncWorker_->enqueueMutation("widget:update", std::string(command), payload, state_.store,
                                          settingsFilePath());
            return;
        }
        AsyncCommandRequest req{};
        req.category = AsyncCommandCategory::Widget;
        req.command = std::string(command);
        req.payload = payload;
        req.offlineSnapshot = state_.store;
        req.offlinePath = settingsFilePath();
        req.needsOfflinePersist = true;
        req.refreshStateOnError = true;
        asyncWorker_->enqueueCommand(std::move(req));
        return;
    }

    const IpcResponse resp =
        ipcSend_ ? ipcSend_(command, payload) : IpcResponse{false, "IPC unavailable", JsonValue::object(), true};
    if (resp.success) {
        state_.live.connected = true;
        if (const auto* widgets = resp.payload.find("desktopWidgets"); widgets && widgets->isArray()) {
            applyStateSnapshot(resp.payload, state_.live, state_.store);
        }
        return;
    }

    if (resp.offline) {
        state_.live.connected = false;
        persistOffline(
            trState(state_, "cc.banner.offline_widgets_saved", "离线模式：桌面小组件更改已写入 settings.json"),
            StatusBannerSeverity::Info);
        return;
    }

    if (!resp.error.empty()) {
        state_.setStatusBanner(resp.error, StatusBannerSeverity::Error);
    }
    refreshFromServer();
}

void RuntimeBridge::handleExtensionCommand(std::string_view command, const JsonValue& payload) {
    if (asyncWorker_) {
        const bool isCoalescedConfig =
            (command == "aiQuotaConfigure" || command == "aiSessionConfigure" || command == "imAggregatorConfigure" ||
             command == "setClipboardConfig" || command == "reminderPluginConfigure" || command == "setShelfConfig" ||
             command == "setUnreadInboxConfig" || command == "setCalendarConfig" || command == "updatePersistent" ||
             command == "extensionSetEnabled");
        if (isCoalescedConfig) {
            asyncWorker_->enqueueMutation("ext:" + std::string(command), std::string(command), payload, state_.store,
                                          settingsFilePath());
            return;
        }

        AsyncCommandRequest req{};
        req.category = AsyncCommandCategory::Extension;
        req.command = std::string(command);
        req.payload = payload;
        req.offlineSnapshot = state_.store;
        req.offlinePath = settingsFilePath();
        req.dataDir = activeDataDir();
        req.needsOfflinePersist =
            (command == "aiQuotaSourceAdd" || command == "aiQuotaSourceRemove" || command == "mailImapConfigure" ||
             command == "addCalendarSource" || command == "removeCalendarSource" ||
             command == "setCalendarSourceEnabled" || command == "setPluginEnabled");
        req.scanLocalPluginsOnOffline = (command == "setPluginEnabled" || command == "reloadPlugins");
        req.writeAiDecisionOnOffline = (command == "aiSessionApprovalDecision");
        req.aiWatchPath = state_.store.settings().aiSessionMonitor.watchPath;
        asyncWorker_->enqueueCommand(std::move(req));
        return;
    }

    const IpcResponse resp =
        ipcSend_ ? ipcSend_(command, payload) : IpcResponse{false, "IPC unavailable", JsonValue::object(), true};
    AsyncCommandResult res{};
    res.category = AsyncCommandCategory::Extension;
    res.command = std::string(command);
    res.payload = payload;
    res.response = resp;
    if (resp.offline) {
        const bool needsPersist =
            (command == "aiQuotaConfigure" || command == "aiQuotaSourceAdd" || command == "aiQuotaSourceRemove" ||
             command == "aiSessionConfigure" || command == "reminderPluginConfigure" ||
             command == "extensionSetEnabled" || command == "mailImapConfigure" || command == "setClipboardConfig" ||
             command == "setShelfConfig" || command == "setUnreadInboxConfig" || command == "setCalendarConfig" ||
             command == "addCalendarSource" || command == "removeCalendarSource" ||
             command == "setCalendarSourceEnabled" || command == "updatePersistent" ||
             command == "imAggregatorConfigure" || command == "setPluginEnabled");
        if (needsPersist) {
            if (state_.store.saveToFile(settingsFilePath())) {
                res.persistedOffline = true;
            } else {
                res.persistFailed = true;
            }
        }
        if (command == "setPluginEnabled" || command == "reloadPlugins") {
            const auto dir = activeDataDir();
            if (!dir.empty()) {
                res.offlinePluginsScanned = true;
                res.pluginsDirectory = (dir / "plugins").string();
                res.pluginManifests = discoverLocalPlugins(dir, state_.store.settings().plugins);
            }
        }
        if (command == "aiSessionApprovalDecision") {
            res.offlineAiDecisionAttempted = true;
            const auto& configuredWatch = state_.store.settings().aiSessionMonitor.watchPath;
            const std::filesystem::path baseDir =
                !configuredWatch.empty() ? std::filesystem::path(configuredWatch) : (activeDataDir() / "ai-sessions");
            if (const auto outPath = writeOfflineAiApprovalDecisionFile(payload, baseDir)) {
                res.offlineAiDecisionWritten = true;
                res.offlineAiDecisionFile = outPath->filename().string();
            }
        }
    }
    (void)applyCommandResult(res);
}

void RuntimeBridge::handleSystemCommand(std::string_view command, const JsonValue& payload) {
    if (command == "openUrl") {
        std::string url;
        if (payload.isString()) {
            url = payload.asString();
        } else if (payload.isObject()) {
            if (const auto* u = payload.find("url"); u && u->isString()) {
                url = u->asString();
            }
        }
        if (!isAllowedExternalUrl(url)) {
            state_.setStatusBanner(trState(state_, "cc.runtime.open_url_blocked", "已拦截不受支持的外部链接"),
                                   StatusBannerSeverity::Error);
            return;
        }
        const bool ok = ops_.openUrl ? ops_.openUrl(url) : false;
        state_.setStatusBanner(
            ok ? formatPlaceholder(trState(state_, "cc.runtime.open_url_ok", "已打开链接：{url}"), "{url}", url)
               : formatPlaceholder(trState(state_, "cc.runtime.open_url_failed", "无法打开链接：{url}"), "{url}", url),
            ok ? StatusBannerSeverity::Info : StatusBannerSeverity::Error);
        return;
    }
    if (command == "launchIsland") {
        std::string msg;
        if (ops_.launchIsland && ops_.launchIsland(msg)) {
            state_.setStatusBanner(
                msg.empty() ? trState(state_, "cc.runtime.island_launching_short", "正在启动灵动岛主程序…") : msg,
                StatusBannerSeverity::Info);
        } else {
            state_.setStatusBanner(
                msg.empty() ? trState(state_, "cc.runtime.island_launch_failed", "无法启动灵动岛主程序 LyricIsland.exe")
                            : msg,
                StatusBannerSeverity::Error);
        }
        return;
    }
    if (command == "backupExport") {
        const auto dir = activeDataDir();
        std::optional<std::filesystem::path> targetPath;
        if (payload.isObject()) {
            if (const auto* p = payload.find("path"); p && p->isString() && !p->asString().empty()) {
                targetPath = std::filesystem::path(p->asString());
            }
        }
        if (!targetPath.has_value() && ops_.pickBackupSavePath) {
            targetPath = ops_.pickBackupSavePath(backupDirectoryFor(dir), suggestBackupFilename());
        }
        if (!targetPath.has_value() || targetPath->empty()) {
            state_.backupStatusMessage = trState(state_, "cc.runtime.backup_export_cancelled", "已取消导出配置备份");
            state_.setStatusBanner(state_.backupStatusMessage, StatusBannerSeverity::Info);
            return;
        }
        const auto res = exportConfigBackup(dir, *targetPath, &state_.store, "manual");
        refreshBackupSummary();
        if (res.success) {
            state_.backupStatusMessage =
                formatPlaceholder(trState(state_, "cc.runtime.backup_export_ok", "配置备份已导出至 {file}"), "{file}",
                                  targetPath->filename().string());
            state_.setStatusBanner(state_.backupStatusMessage, StatusBannerSeverity::Info);
        } else {
            state_.backupStatusMessage = formatPlaceholder(
                trState(state_, "cc.runtime.backup_export_failed", "导出失败：{error}"), "{error}", res.error);
            state_.setStatusBanner(state_.backupStatusMessage, StatusBannerSeverity::Error);
        }
        return;
    }
    if (command == "backupImport") {
        const auto dir = activeDataDir();
        std::optional<std::filesystem::path> sourcePath;
        if (payload.isObject()) {
            if (const auto* p = payload.find("path"); p && p->isString() && !p->asString().empty()) {
                sourcePath = std::filesystem::path(p->asString());
            }
        }
        if (!sourcePath.has_value() && ops_.pickBackupOpenPath) {
            sourcePath = ops_.pickBackupOpenPath(backupDirectoryFor(dir));
        }
        if (!sourcePath.has_value() || sourcePath->empty()) {
            state_.backupStatusMessage = trState(state_, "cc.runtime.backup_import_cancelled", "已取消导入配置");
            state_.setStatusBanner(state_.backupStatusMessage, StatusBannerSeverity::Info);
            return;
        }
        const auto res = importConfigBackup(dir, *sourcePath, state_.store);
        refreshBackupSummary();
        if (!res.success) {
            state_.backupStatusMessage = formatPlaceholder(
                trState(state_, "cc.runtime.backup_import_failed", "导入失败：{error}"), "{error}", res.error);
            state_.setStatusBanner(state_.backupStatusMessage, StatusBannerSeverity::Error);
            return;
        }
        applyThemeFromSettings(true);
        applyLanguageFromSettings(true);
        const std::string backupHint = res.backupPath.filename().string();
        notifyCoreSettingsReloaded(formatPlaceholder(trState(state_, "cc.runtime.backup_import_ok_online",
                                                             "已导入配置并通知灵动岛热重载生效（回滚备份：{file}）"),
                                                     "{file}", backupHint),
                                   formatPlaceholder(trState(state_, "cc.runtime.backup_import_ok_offline",
                                                             "离线模式：已导入配置并原子落盘（回滚备份：{file}）"),
                                                     "{file}", backupHint));
        return;
    }
    if (command == "backupResetDefaults") {
        const auto dir = activeDataDir();
        const auto res = resetConfigToDefaults(dir, state_.store);
        refreshBackupSummary();
        if (!res.success) {
            state_.backupStatusMessage = formatPlaceholder(
                trState(state_, "cc.runtime.backup_reset_failed", "恢复默认失败：{error}"), "{error}", res.error);
            state_.setStatusBanner(state_.backupStatusMessage, StatusBannerSeverity::Error);
            return;
        }
        applyThemeFromSettings(true);
        applyLanguageFromSettings(true);
        const std::string backupHint = res.backupPath.filename().string();
        notifyCoreSettingsReloaded(
            formatPlaceholder(trState(state_, "cc.runtime.backup_reset_ok_online",
                                      "已恢复出厂默认并通知灵动岛热重载生效（保护备份：{file}）"),
                              "{file}", backupHint),
            formatPlaceholder(trState(state_, "cc.runtime.backup_reset_ok_offline",
                                      "离线模式：已恢复出厂默认并原子落盘（保护备份：{file}）"),
                              "{file}", backupHint));
        return;
    }
    if (command == "backupRestoreLatest") {
        const auto dir = activeDataDir();
        const auto res = restoreLatestBackup(dir, state_.store);
        refreshBackupSummary();
        if (!res.success) {
            state_.backupStatusMessage = formatPlaceholder(
                trState(state_, "cc.runtime.backup_restore_failed", "恢复最近备份失败：{error}"), "{error}", res.error);
            state_.setStatusBanner(state_.backupStatusMessage, StatusBannerSeverity::Error);
            return;
        }
        applyThemeFromSettings(true);
        applyLanguageFromSettings(true);
        const std::string restoredName = res.restoredFromPath.filename().string();
        notifyCoreSettingsReloaded(formatPlaceholder(trState(state_, "cc.runtime.backup_restore_ok_online",
                                                             "已恢复最近备份 {file} 并热重载生效"),
                                                     "{file}", restoredName),
                                   formatPlaceholder(trState(state_, "cc.runtime.backup_restore_ok_offline",
                                                             "离线模式：已恢复最近备份 {file} 并原子落盘"),
                                                     "{file}", restoredName));
        return;
    }

    if (asyncWorker_) {
        const bool isCoalescedSys = (command == "updateChannel" || command == "updateSource" ||
                                     command == "setMultiMonitorConfig" || command == "setMonitorPolicy");
        if (isCoalescedSys) {
            asyncWorker_->enqueueMutation("sys:" + std::string(command), std::string(command), payload, state_.store,
                                          settingsFilePath());
            return;
        }
        AsyncCommandRequest req{};
        req.category = AsyncCommandCategory::System;
        req.command = std::string(command);
        req.payload = (command == "renderRetry") ? JsonValue(nullptr) : payload;
        req.offlineSnapshot = state_.store;
        req.offlinePath = settingsFilePath();
        req.dataDir = activeDataDir();
        req.needsOfflinePersist =
            (command == "resetAppearance" || command == "resetSettingsColors" ||
             (command == "gesturePractice" && payload.isObject() && payload.find("action") != nullptr &&
              payload.find("action")->isString() &&
              (payload.find("action")->asString() == "skip" || payload.find("action")->asString() == "finish")));
        req.refreshStateOnSuccess =
            (command == "renderRetry" || command == "resetAppearance" || command == "resetSettingsColors");
        if (command == "collectLogs") {
            req.writeOfflineDiagnostics = true;
            req.diagnosticsSnapshot = std::make_shared<ControlCenterState>(state_);
        }
        asyncWorker_->enqueueCommand(std::move(req));
        return;
    }

    const IpcResponse resp = ipcSend_ ? ipcSend_(command, (command == "renderRetry") ? JsonValue(nullptr) : payload)
                                      : IpcResponse{false, "IPC unavailable", JsonValue::object(), true};
    AsyncCommandResult res{};
    res.category = AsyncCommandCategory::System;
    res.command = std::string(command);
    res.payload = payload;
    res.response = resp;
    if (resp.success &&
        (command == "renderRetry" || command == "resetAppearance" || command == "resetSettingsColors") && ipcSend_) {
        res.followUpStateResponse = ipcSend_("state", JsonValue(nullptr));
    }
    if (resp.offline) {
        if (command == "updateChannel" || command == "updateSource" || command == "resetAppearance" ||
            command == "resetSettingsColors" || command == "setMultiMonitorConfig" || command == "setMonitorPolicy" ||
            (command == "gesturePractice" && payload.isObject() && payload.find("action") != nullptr &&
             payload.find("action")->isString() &&
             (payload.find("action")->asString() == "skip" || payload.find("action")->asString() == "finish"))) {
            if (state_.store.saveToFile(settingsFilePath())) {
                res.persistedOffline = true;
            } else {
                res.persistFailed = true;
            }
        } else if (command == "collectLogs") {
            res.offlineDiagnosticsAttempted = true;
            res.offlineDiagnosticsPath = writeOfflineDiagnosticsFile(state_, activeDataDir());
        }
    }
    (void)applyCommandResult(res);
}

bool RuntimeBridge::applyCommandResult(const AsyncCommandResult& result) {
    const auto& resp = result.response;
    const std::string_view command = result.command;

    auto setOfflinePersistBanner = [&](std::string_view okNotice,
                                       StatusBannerSeverity okSeverity = StatusBannerSeverity::Info) {
        if (result.persistFailed) {
            state_.setStatusBanner(
                trState(state_, "cc.banner.offline_save_failed", "离线保存 settings.json 失败，请检查目录写入权限"),
                StatusBannerSeverity::Error);
        } else if (!okNotice.empty()) {
            state_.setStatusBanner(std::string(okNotice), okSeverity);
        }
    };

    switch (result.category) {
    case AsyncCommandCategory::PageSeen:
        return false;

    case AsyncCommandCategory::ReloadSettings: {
        if (resp.success) {
            state_.live.connected = true;
            if (resp.payload.isObject() && resp.payload.find("settings") != nullptr) {
                applyStateSnapshot(resp.payload, state_.live, state_.store);
                applyThemeFromSettings(true);
                applyLanguageFromSettings(true);
            }
            state_.backupStatusMessage = result.onlineMessage;
            state_.setStatusBanner(state_.backupStatusMessage, StatusBannerSeverity::Info);
            return true;
        }
        if (resp.offline) {
            state_.live.connected = false;
            state_.backupStatusMessage = result.offlineMessage;
            state_.setStatusBanner(state_.backupStatusMessage, StatusBannerSeverity::Warning);
            return true;
        }
        const std::string err = resp.error.empty()
                                    ? trState(state_, "cc.runtime.reload_failed", "通知灵动岛重载配置失败")
                                    : formatPlaceholder(trState(state_, "cc.runtime.reload_failed_detail",
                                                                "配置已落盘，但热重载失败：{error}"),
                                                        "{error}", resp.error);
        state_.backupStatusMessage = err;
        state_.setStatusBanner(err, StatusBannerSeverity::Error);
        return true;
    }

    case AsyncCommandCategory::Setting: {
        const std::string_view key = result.settingKey;
        if (resp.success) {
            state_.live.connected = true;
            if (result.followUpStateResponse.has_value()) {
                applyPolledResponse(*result.followUpStateResponse);
            }
            return true;
        }
        if (resp.offline) {
            state_.live.connected = false;
            if (key == "AutoStart" && result.payload.isBool() && ops_.writeAutoStart) {
                const bool ok = ops_.writeAutoStart(result.payload.asBool());
                setOfflinePersistBanner(ok ? (result.payload.asBool()
                                                  ? trState(state_, "cc.runtime.offline_autostart_enabled",
                                                            "离线模式：已写入开机自启注册表并保存设置")
                                                  : trState(state_, "cc.runtime.offline_autostart_disabled",
                                                            "离线模式：已取消开机自启并保存设置"))
                                           : trState(state_, "cc.runtime.offline_autostart_reg_failed",
                                                     "离线模式：开机自启注册表写入失败，仅保存配置文件"),
                                        ok ? StatusBannerSeverity::Info : StatusBannerSeverity::Error);
                return true;
            }
            setOfflinePersistBanner(
                trState(state_, "cc.banner.offline_saved", "离线模式：设置已原子保存至 settings.json"));
            return true;
        }
        if (!resp.error.empty()) {
            state_.setStatusBanner(resp.error, StatusBannerSeverity::Error);
            if (isHotkeySettingKey(key)) {
                state_.hotkeyConflictMessage = resp.error;
            }
        }
        if (result.followUpStateResponse.has_value()) {
            applyPolledResponse(*result.followUpStateResponse);
        }
        return true;
    }

    case AsyncCommandCategory::Action: {
        if (command == "reconnect") {
            state_.reconnecting = false;
            if (applyPolledResponse(resp)) {
                state_.setStatusBanner(trState(state_, "cc.banner.reconnected", "已重新连接到灵动岛核心服务"),
                                       StatusBannerSeverity::Info);
            } else {
                state_.live.connected = false;
                state_.setStatusBanner(trState(state_, "cc.banner.connect_failed",
                                               "未能连接到灵动岛主程序，请确认 LyricIsland.exe 已运行"),
                                       StatusBannerSeverity::Error);
            }
            return true;
        }
        if (command == "reloadWidgets" || command == "reloadState") {
            if (!applyPolledResponse(resp) && !dataDir_.empty()) {
                state_.store.loadFromFile(settingsFilePath());
                applyThemeFromSettings(true);
                state_.setStatusBanner(
                    trState(state_, "cc.banner.offline_reloaded", "离线模式：已从本地 settings.json 重新加载配置"),
                    StatusBannerSeverity::Info);
            }
            return true;
        }
        if (resp.success) {
            state_.live.connected = true;
            if (command == "historyMarkAllRead" || command == "hydrationRecord" || command == "notificationRecheck" ||
                command == "aiQuotaRefresh" || command == "aiSessionRefresh") {
                applyStateSnapshot(resp.payload, state_.live, state_.store);
            } else if (result.followUpStateResponse.has_value()) {
                applyPolledResponse(*result.followUpStateResponse);
            }
            return true;
        }
        if (resp.offline) {
            state_.live.connected = false;
            if (command == "resetSettingsColors") {
                setOfflinePersistBanner(trState(state_, "cc.banner.offline_theme_restored",
                                                "离线模式：已恢复默认配色并写入 settings.json"));
            } else {
                state_.setStatusBanner(trState(state_, "cc.banner.island_not_running_deferred",
                                               "灵动岛未运行，该实时操作将在灵动岛启动后生效"),
                                       StatusBannerSeverity::Warning);
            }
            return true;
        }
        if (!resp.error.empty()) {
            state_.setStatusBanner(resp.error, StatusBannerSeverity::Error);
        }
        return true;
    }

    case AsyncCommandCategory::Widget: {
        if (resp.success) {
            state_.live.connected = true;
            if (const auto* widgets = resp.payload.find("desktopWidgets"); widgets && widgets->isArray()) {
                applyStateSnapshot(resp.payload, state_.live, state_.store);
            }
            return true;
        }
        if (resp.offline) {
            state_.live.connected = false;
            setOfflinePersistBanner(
                trState(state_, "cc.banner.offline_widgets_saved", "离线模式：桌面小组件更改已写入 settings.json"));
            return true;
        }
        if (!resp.error.empty()) {
            state_.setStatusBanner(resp.error, StatusBannerSeverity::Error);
        }
        if (result.followUpStateResponse.has_value()) {
            applyPolledResponse(*result.followUpStateResponse);
        }
        return true;
    }

    case AsyncCommandCategory::Extension: {
        if (resp.success) {
            state_.live.connected = true;
            applyStateSnapshot(resp.payload, state_.live, state_.store);
            if (command == "aiSessionApprovalDecision" || command == "aiSessionFocusWindow") {
                std::string msg;
                if (const auto* m = resp.payload.find("message"); m && m->isString() && !m->asString().empty()) {
                    msg = m->asString();
                } else if (command == "aiSessionFocusWindow") {
                    msg = trState(state_, "cc.banner.ai_jumped", "已回跳至目标终端/IDE 窗口");
                } else {
                    msg = trState(state_, "cc.banner.ai_decision_submitted", "审批决策已提交");
                }
                if (command == "aiSessionFocusWindow") {
                    if (const auto* mb = resp.payload.find("matchedBy");
                        mb && mb->isString() && !mb->asString().empty() && mb->asString() != "none" &&
                        !msg.contains(mb->asString())) {
                        msg += " (" + mb->asString() + ")";
                    }
                }
                state_.live.aiSessionFeedback = msg;
                state_.setStatusBanner(msg, StatusBannerSeverity::Info);
            } else if (command == "imAggregatorConfigure" || command == "imAggregatorMarkRead" ||
                       command == "imAggregatorMarkAllRead" || command == "imAggregatorClearRead" ||
                       command == "imAggregatorFocusWindow") {
                std::string msg;
                if (const auto* m = resp.payload.find("message"); m && m->isString() && !m->asString().empty()) {
                    msg = m->asString();
                } else if (command == "imAggregatorFocusWindow") {
                    msg = trState(state_, "cc.banner.im_jumped", "已回跳至目标 IM 窗口");
                } else if (command == "imAggregatorConfigure") {
                    msg = trState(state_, "cc.banner.im_synced", "IM 消息聚合设置已同步");
                } else {
                    msg = trState(state_, "cc.banner.im_updated", "IM 会话状态已更新");
                }
                state_.live.imFeedback = msg;
                state_.setStatusBanner(msg, StatusBannerSeverity::Info);
            } else if (command == "setClipboardConfig" || command == "clearClipboardHistory" ||
                       command == "pinClipboardItem" || command == "deleteClipboardItem" ||
                       command == "pasteClipboardItem") {
                if (command == "setClipboardConfig") {
                    state_.setStatusBanner(trState(state_, "cc.banner.cb_synced", "剪贴板历史设置已同步至灵动岛"),
                                           StatusBannerSeverity::Info);
                } else if (command == "clearClipboardHistory") {
                    state_.setStatusBanner(trState(state_, "cc.banner.cb_cleared", "已清空剪贴板历史记录"),
                                           StatusBannerSeverity::Info);
                } else if (command == "pinClipboardItem") {
                    state_.setStatusBanner(trState(state_, "cc.banner.cb_pinned", "已更新剪贴板置顶状态"),
                                           StatusBannerSeverity::Info);
                } else if (command == "deleteClipboardItem") {
                    state_.setStatusBanner(trState(state_, "cc.banner.cb_deleted", "已删除剪贴板历史条目"),
                                           StatusBannerSeverity::Info);
                } else {
                    state_.setStatusBanner(trState(state_, "cc.banner.cb_copied", "已复制剪贴板条目到系统剪贴板"),
                                           StatusBannerSeverity::Info);
                }
            } else if (command == "setShelfConfig" || command == "shelfClear" || command == "shelfRemove" ||
                       command == "shelfOpenFolder" || command == "shelfCopyPaths") {
                if (command == "setShelfConfig") {
                    state_.setStatusBanner(
                        trState(state_, "cc.banner.shelf_synced", "拖放文件中转架设置已同步至灵动岛"),
                        StatusBannerSeverity::Info);
                } else if (command == "shelfClear") {
                    state_.setStatusBanner(trState(state_, "cc.banner.shelf_cleared", "已清空中转架暂存文件"),
                                           StatusBannerSeverity::Info);
                } else if (command == "shelfRemove") {
                    state_.setStatusBanner(trState(state_, "cc.banner.shelf_removed", "已从中转架移除文件"),
                                           StatusBannerSeverity::Info);
                } else if (command == "shelfOpenFolder") {
                    state_.setStatusBanner(trState(state_, "cc.banner.shelf_opened", "已定位并打开文件所在目录"),
                                           StatusBannerSeverity::Info);
                } else {
                    state_.setStatusBanner(trState(state_, "cc.banner.shelf_copied", "已复制中转架文件路径"),
                                           StatusBannerSeverity::Info);
                }
            } else if (command == "setUnreadInboxConfig" || command == "inboxMarkRead" ||
                       command == "inboxMarkSourceRead" || command == "inboxMarkAllRead" ||
                       command == "inboxClearRead" || command == "inboxClearAll") {
                if (command == "setUnreadInboxConfig") {
                    state_.setStatusBanner(
                        trState(state_, "cc.runtime.inbox_synced", "统一未读收件箱设置已同步至灵动岛"),
                        StatusBannerSeverity::Info);
                } else if (command == "inboxMarkAllRead") {
                    state_.setStatusBanner(
                        trState(state_, "cc.runtime.inbox_all_read", "已将统一未读收件箱全部标为已读"),
                        StatusBannerSeverity::Info);
                } else if (command == "inboxClearRead" || command == "inboxClearAll") {
                    state_.setStatusBanner(trState(state_, "cc.runtime.inbox_cleared", "已清理未读收件箱条目"),
                                           StatusBannerSeverity::Info);
                } else {
                    state_.setStatusBanner(trState(state_, "cc.runtime.inbox_updated", "未读收件箱状态已更新"),
                                           StatusBannerSeverity::Info);
                }
            } else if (command == "setCalendarConfig" || command == "addCalendarSource" ||
                       command == "removeCalendarSource" || command == "setCalendarSourceEnabled" ||
                       command == "syncCalendarNow" || command == "dismissCalendarReminder" ||
                       command == "joinCalendarMeeting" || command == "getCalendarState") {
                if (const auto* cal = resp.payload.find("calendarSync"); cal && cal->isObject()) {
                    state_.live.calendarSync = CalendarSyncLiveState::fromJson(*cal);
                    state_.store.settings().calendarSync =
                        CalendarSyncSettings::fromJson(*cal, state_.store.settings().calendarSync);
                    state_.store.syncToRaw();
                }
                if (command == "setCalendarConfig") {
                    state_.setStatusBanner(
                        trState(state_, "cc.runtime.calendar_synced", "日历与待办同步配置已同步至灵动岛"),
                        StatusBannerSeverity::Info);
                } else if (command == "addCalendarSource") {
                    state_.setStatusBanner(
                        trState(state_, "cc.runtime.calendar_source_added", "已添加日历订阅源并触发同步"),
                        StatusBannerSeverity::Info);
                } else if (command == "removeCalendarSource") {
                    state_.setStatusBanner(trState(state_, "cc.runtime.calendar_source_removed", "已移除日历订阅源"),
                                           StatusBannerSeverity::Info);
                } else if (command == "setCalendarSourceEnabled") {
                    state_.setStatusBanner(
                        trState(state_, "cc.runtime.calendar_source_toggled", "已更新日历订阅源启用状态"),
                        StatusBannerSeverity::Info);
                } else if (command == "syncCalendarNow") {
                    state_.setStatusBanner(
                        trState(state_, "cc.runtime.calendar_sync_triggered", "已触发外部日历立即同步"),
                        StatusBannerSeverity::Info);
                } else if (command == "dismissCalendarReminder") {
                    state_.setStatusBanner(
                        trState(state_, "cc.runtime.calendar_reminder_dismissed", "已忽略当前会前提醒"),
                        StatusBannerSeverity::Info);
                } else if (command == "joinCalendarMeeting") {
                    state_.setStatusBanner(trState(state_, "cc.runtime.calendar_joining", "正在打开会议入会链接"),
                                           StatusBannerSeverity::Info);
                }
            } else if (command == "updatePersistent") {
                if (const auto* m = resp.payload.find("message"); m && m->isString() && !m->asString().empty()) {
                    state_.setStatusBanner(m->asString(), StatusBannerSeverity::Info);
                } else {
                    state_.setStatusBanner(
                        trState(state_, "cc.runtime.persistent_synced", "常驻药丸胶囊长条配置已同步至灵动岛"),
                        StatusBannerSeverity::Info);
                }
            }
            return true;
        }

        if (resp.offline) {
            state_.live.connected = false;
            if (command == "aiQuotaConfigure" || command == "aiQuotaSourceAdd" || command == "aiQuotaSourceRemove" ||
                command == "aiSessionConfigure" || command == "reminderPluginConfigure" ||
                command == "extensionSetEnabled" || command == "mailImapConfigure") {
                setOfflinePersistBanner(
                    trState(state_, "cc.runtime.offline_ext_saved", "离线模式：扩展与提醒设置已写入 settings.json"));
            } else if (command == "setClipboardConfig") {
                setOfflinePersistBanner(trState(state_, "cc.runtime.offline_cb_saved",
                                                "离线模式：剪贴板历史设置已原子保存至 settings.json"));
            } else if (command == "clearClipboardHistory") {
                const bool includePinned = result.payload.isObject() && result.payload.find("includePinned") &&
                                           result.payload.find("includePinned")->asBool(false);
                if (includePinned) {
                    state_.live.clipboard.recentItems.clear();
                    state_.live.clipboard.totalCount = 0;
                    state_.live.clipboard.pinnedCount = 0;
                    state_.live.clipboard.unpinnedCount = 0;
                } else {
                    std::erase_if(state_.live.clipboard.recentItems,
                                  [](const ClipboardEntrySummary& item) { return !item.pinned; });
                    state_.live.clipboard.unpinnedCount = 0;
                    state_.live.clipboard.totalCount = state_.live.clipboard.pinnedCount;
                }
                state_.setStatusBanner(
                    trState(state_, "cc.runtime.offline_cb_cleared", "离线模式：已清空本地剪贴板历史列表"),
                    StatusBannerSeverity::Info);
            } else if (command == "pinClipboardItem" || command == "deleteClipboardItem" ||
                       command == "pasteClipboardItem") {
                state_.setStatusBanner(
                    trState(state_, "cc.runtime.offline_cb_deferred", "离线模式：剪贴板实时操作将在灵动岛启动后同步"),
                    StatusBannerSeverity::Warning);
            } else if (command == "setShelfConfig") {
                setOfflinePersistBanner(trState(state_, "cc.runtime.offline_shelf_saved",
                                                "离线模式：拖放文件中转架设置已原子保存至 settings.json"));
            } else if (command == "shelfClear") {
                state_.live.fileShelf.items.clear();
                state_.live.fileShelf.count = 0;
                state_.live.fileShelf.totalSizeBytes = 0;
                state_.live.fileShelf.totalSizeText = "0 B";
                state_.live.fileShelf.oversizedWarning = false;
                state_.setStatusBanner(
                    trState(state_, "cc.runtime.offline_shelf_cleared", "离线模式：已清空本地中转架列表"),
                    StatusBannerSeverity::Info);
            } else if (command == "shelfRemove") {
                if (result.payload.isObject()) {
                    if (const auto* idVal = result.payload.find("id"); idVal && idVal->isString()) {
                        const std::string targetId = idVal->asString();
                        std::erase_if(state_.live.fileShelf.items,
                                      [&](const ShelfFileSummary& item) { return item.id == targetId; });
                        std::uint64_t total = 0;
                        for (const auto& item : state_.live.fileShelf.items)
                            total += item.sizeBytes;
                        state_.live.fileShelf.count = static_cast<int>(state_.live.fileShelf.items.size());
                        state_.live.fileShelf.totalSizeBytes = total;
                        state_.live.fileShelf.totalSizeText = formatByteSizeUtf8(total);
                    }
                }
                state_.setStatusBanner(
                    trState(state_, "cc.runtime.offline_shelf_updated", "离线模式：已更新本地中转架列表"),
                    StatusBannerSeverity::Info);
            } else if (command == "shelfOpenFolder" || command == "shelfCopyPaths") {
                state_.setStatusBanner(trState(state_, "cc.runtime.offline_shelf_requires_core",
                                               "离线模式：灵动岛未运行，请启动灵动岛后执行中转架文件操作"),
                                       StatusBannerSeverity::Warning);
            } else if (command == "setUnreadInboxConfig") {
                setOfflinePersistBanner(trState(state_, "cc.runtime.offline_inbox_saved",
                                                "离线模式：统一未读收件箱设置已原子保存至 settings.json"));
            } else if (command == "setCalendarConfig" || command == "addCalendarSource" ||
                       command == "removeCalendarSource" || command == "setCalendarSourceEnabled") {
                setOfflinePersistBanner(trState(state_, "cc.runtime.offline_calendar_saved",
                                                "离线模式：日历与待办同步设置已原子保存至 settings.json"));
            } else if (command == "updatePersistent") {
                setOfflinePersistBanner(trState(state_, "cc.runtime.offline_persistent_saved",
                                                "离线模式：常驻药丸胶囊长条配置已原子保存至 settings.json"));
            } else if (command == "syncCalendarNow") {
                state_.setStatusBanner(trState(state_, "cc.runtime.offline_calendar_sync_deferred",
                                               "离线模式：灵动岛未运行，启动后将自动拉取外部日历订阅"),
                                       StatusBannerSeverity::Warning);
            } else if (command == "dismissCalendarReminder") {
                state_.live.calendarSync.activeReminder.reset();
                state_.setStatusBanner(
                    trState(state_, "cc.runtime.offline_calendar_reminder_hidden", "离线模式：已隐藏当前会前提醒"),
                    StatusBannerSeverity::Info);
            } else if (command == "joinCalendarMeeting") {
                state_.setStatusBanner(trState(state_, "cc.runtime.offline_calendar_join_requires_core",
                                               "离线模式：请启动灵动岛后通过安全链接一键入会"),
                                       StatusBannerSeverity::Warning);
            } else if (command == "inboxMarkRead" || command == "inboxMarkSourceRead" ||
                       command == "inboxMarkAllRead" || command == "inboxClearRead" || command == "inboxClearAll") {
                state_.setStatusBanner(trState(state_, "cc.runtime.offline_inbox_updated",
                                               "离线模式：已更新本地未读收件箱状态，灵动岛启动后将自动同步"),
                                       StatusBannerSeverity::Warning);
            } else if (command == "imAggregatorConfigure") {
                const std::string note =
                    trState(state_, "cc.runtime.offline_im_saved", "离线模式：IM 消息聚合设置已写入 settings.json");
                setOfflinePersistBanner(note);
                state_.live.imFeedback = note;
            } else if (command == "imAggregatorFocusWindow") {
                const std::string note = trState(state_, "cc.runtime.offline_im_focus_unavailable",
                                                 "离线模式：灵动岛未运行，无法回跳 IM 窗口");
                state_.live.imFeedback = note;
                state_.setStatusBanner(note, StatusBannerSeverity::Warning);
            } else if (command == "imAggregatorMarkRead" || command == "imAggregatorMarkAllRead" ||
                       command == "imAggregatorClearRead") {
                const std::string note = trState(state_, "cc.runtime.offline_im_updated",
                                                 "离线模式：已更新本地 IM 会话状态，灵动岛启动后将自动同步");
                state_.live.imFeedback = note;
                state_.setStatusBanner(note, StatusBannerSeverity::Warning);
            } else if (command == "aiSessionApprovalDecision") {
                if (result.offlineAiDecisionWritten) {
                    const std::string note = formatPlaceholder(trState(state_, "cc.runtime.offline_ai_decision_written",
                                                                       "离线模式：审批决策已原子写入 {file}"),
                                                               "{file}", result.offlineAiDecisionFile);
                    state_.live.aiSessionFeedback = note;
                    state_.setStatusBanner(note, StatusBannerSeverity::Info);
                } else {
                    const std::string err =
                        trState(state_, "cc.runtime.offline_ai_decision_failed", "离线模式：审批决策文件写入失败");
                    state_.live.aiSessionFeedback = err;
                    state_.setStatusBanner(err, StatusBannerSeverity::Error);
                }
            } else if (command == "aiSessionFocusWindow") {
                const std::string note = trState(state_, "cc.runtime.offline_ai_focus_unavailable",
                                                 "离线模式：灵动岛未运行，无法执行窗口回跳");
                state_.live.aiSessionFeedback = note;
                state_.setStatusBanner(note, StatusBannerSeverity::Warning);
            } else if (command == "setPluginEnabled") {
                setOfflinePersistBanner(trState(state_, "cc.runtime.offline_plugins_saved",
                                                "离线模式：插件启停状态已原子保存至 settings.json"));
                if (result.offlinePluginsScanned) {
                    state_.live.pluginsDirectory = result.pluginsDirectory;
                    state_.live.pluginManifests = result.pluginManifests;
                }
            } else if (command == "reloadPlugins") {
                if (result.offlinePluginsScanned) {
                    state_.live.pluginsDirectory = result.pluginsDirectory;
                    state_.live.pluginManifests = result.pluginManifests;
                }
                state_.setStatusBanner(
                    formatPlaceholder(trState(state_, "cc.runtime.offline_plugins_rescanned",
                                              "离线模式：已重新扫描本地插件目录（发现 {count} 个插件）"),
                                      "{count}", std::to_string(state_.live.pluginManifests.size())),
                    StatusBannerSeverity::Info);
            } else {
                state_.setStatusBanner(trState(state_, "cc.runtime.offline_inbox_deferred",
                                               "灵动岛未运行，本地收件箱操作将在灵动岛启动后同步"),
                                       StatusBannerSeverity::Warning);
            }
            return true;
        }

        if (!resp.error.empty()) {
            if (command == "aiSessionApprovalDecision" || command == "aiSessionFocusWindow") {
                state_.live.aiSessionFeedback = resp.error;
            } else if (command == "imAggregatorConfigure" || command == "imAggregatorMarkRead" ||
                       command == "imAggregatorMarkAllRead" || command == "imAggregatorClearRead" ||
                       command == "imAggregatorFocusWindow") {
                state_.live.imFeedback = resp.error;
            }
            state_.setStatusBanner(resp.error, StatusBannerSeverity::Error);
        }
        return true;
    }

    case AsyncCommandCategory::System: {
        if (command == "renderRetry") {
            if (resp.success) {
                state_.live.connected = true;
                state_.live.renderHealth.tripped = false;
                state_.live.renderHealth.failures = 0;
                state_.live.renderHealth.lastError.clear();
                state_.setStatusBanner(trState(state_, "cc.runtime.render_retry_sent", "已向灵动岛发送渲染恢复请求"),
                                       StatusBannerSeverity::Info);
                if (result.followUpStateResponse.has_value()) {
                    applyPolledResponse(*result.followUpStateResponse);
                }
                return true;
            }
            if (resp.offline) {
                state_.live.connected = false;
                state_.setStatusBanner(
                    trState(state_, "cc.runtime.render_retry_offline", "灵动岛未运行，请先启动灵动岛后再重试渲染"),
                    StatusBannerSeverity::Warning);
                return true;
            }
            state_.setStatusBanner(
                resp.error.empty() ? trState(state_, "cc.runtime.render_retry_failed", "渲染恢复重试失败") : resp.error,
                StatusBannerSeverity::Error);
            return true;
        }

        if (resp.success) {
            state_.live.connected = true;
            applyStateSnapshot(resp.payload, state_.live, state_.store);
            if (command == "updateReview") {
                state_.releaseNotesExpanded = true;
            } else if (command == "gesturePractice") {
                std::string act;
                if (result.payload.isObject()) {
                    if (const auto* a = result.payload.find("action"); a && a->isString()) {
                        act = a->asString();
                    }
                }
                if (act == "skip" || act == "finish") {
                    state_.store.settings().gestureTutorialSeen = true;
                    state_.store.settings().gesturePracticeSeen = true;
                    state_.store.syncToRaw();
                    state_.live.gesturePractice = GesturePracticeLiveState{};
                    state_.setStatusBanner(trState(state_, "cc.onboarding.completed_banner", "已完成首次使用引导清单"),
                                           StatusBannerSeverity::Info);
                } else if (act == "cancel") {
                    state_.live.gesturePractice = GesturePracticeLiveState{};
                }
            }
            if (command == "collectLogs" && !state_.live.lastDiagnosticsPath.empty()) {
                state_.setStatusBanner(
                    formatPlaceholder(trState(state_, "cc.runtime.diag_exported", "诊断快照已导出：{path}"), "{path}",
                                      state_.live.lastDiagnosticsPath),
                    StatusBannerSeverity::Info);
            } else if (result.followUpStateResponse.has_value()) {
                applyPolledResponse(*result.followUpStateResponse);
            }
            return true;
        }

        if (resp.offline) {
            state_.live.connected = false;
            if (command == "updateChannel" || command == "updateSource" || command == "resetAppearance" ||
                command == "resetSettingsColors" || command == "setMultiMonitorConfig" ||
                command == "setMonitorPolicy") {
                setOfflinePersistBanner(
                    trState(state_, "cc.runtime.offline_system_saved", "离线模式：系统设置已原子保存至 settings.json"));
                return true;
            }
            if (command == "toggleAutoStart") {
                const bool next = !state_.store.settings().autoStart;
                state_.store.settings().autoStart = next;
                state_.store.syncToRaw();
                const bool ok = ops_.writeAutoStart ? ops_.writeAutoStart(next) : false;
                if (asyncWorker_) {
                    JsonValue payload = JsonValue::object();
                    payload.set("key", "AutoStart");
                    payload.set("value", next);
                    asyncWorker_->enqueueMutation("setting:AutoStart", "update", std::move(payload), state_.store,
                                                  settingsFilePath());
                    state_.setStatusBanner(
                        ok ? trState(state_, "cc.runtime.offline_autostart_updated",
                                     "离线模式：已更新开机自启并保存设置")
                           : trState(state_, "cc.runtime.offline_autostart_write_failed", "离线模式：开机自启写入失败"),
                        ok ? StatusBannerSeverity::Info : StatusBannerSeverity::Error);
                } else {
                    persistOffline(
                        ok ? trState(state_, "cc.runtime.offline_autostart_updated",
                                     "离线模式：已更新开机自启并保存设置")
                           : trState(state_, "cc.runtime.offline_autostart_write_failed", "离线模式：开机自启写入失败"),
                        ok ? StatusBannerSeverity::Info : StatusBannerSeverity::Error);
                }
                return true;
            }
            if (command == "collectLogs") {
                if (result.offlineDiagnosticsPath.has_value()) {
                    state_.live.lastDiagnosticsPath = result.offlineDiagnosticsPath->string();
                    state_.setStatusBanner(formatPlaceholder(trState(state_, "cc.runtime.offline_diag_exported",
                                                                     "离线诊断快照已导出：{path}"),
                                                             "{path}", result.offlineDiagnosticsPath->string()),
                                           StatusBannerSeverity::Info);
                } else {
                    state_.setStatusBanner(trState(state_, "cc.runtime.offline_diag_failed", "导出离线诊断快照失败"),
                                           StatusBannerSeverity::Error);
                }
                return true;
            }
            if (command == "updateCheck" || command == "updateInstall") {
                std::string msg;
                if (ops_.launchUpdater && ops_.launchUpdater(msg)) {
                    state_.live.softwareUpdate.phase = "applying";
                    state_.live.softwareUpdate.message = msg;
                    state_.setStatusBanner(msg, StatusBannerSeverity::Info);
                } else {
                    state_.live.softwareUpdate.phase = "failed";
                    state_.live.softwareUpdate.message =
                        msg.empty()
                            ? trState(state_, "cc.runtime.offline_updater_missing", "灵动岛未运行且未找到更新程序")
                            : msg;
                    state_.setStatusBanner(state_.live.softwareUpdate.message, StatusBannerSeverity::Error);
                }
                return true;
            }
            if (command == "gesturePractice") {
                std::string act;
                if (result.payload.isObject()) {
                    if (const auto* a = result.payload.find("action"); a && a->isString()) {
                        act = a->asString();
                    }
                }
                if (act == "skip" || act == "finish") {
                    state_.store.settings().gestureTutorialSeen = true;
                    state_.store.settings().gesturePracticeSeen = true;
                    state_.store.syncToRaw();
                    state_.live.gesturePractice = GesturePracticeLiveState{};
                    setOfflinePersistBanner(trState(state_, "cc.onboarding.offline_dismissed",
                                                    "离线模式：已收起首次使用引导清单并保存至 settings.json"));
                    return true;
                }
                state_.setStatusBanner(trState(state_, "cc.onboarding.gesture_offline_hint",
                                               "灵动岛未运行，启动灵动岛后即可进行手势实操练习"),
                                       StatusBannerSeverity::Warning);
                return true;
            }
            if (command == "updateReview") {
                state_.setStatusBanner(
                    trState(state_, "cc.system.changelog_offline_hint", "离线模式：灵动岛未运行，无法拉取最新更新日志"),
                    StatusBannerSeverity::Warning);
                return true;
            }
            state_.setStatusBanner(
                trState(state_, "cc.runtime.offline_requires_core", "灵动岛未运行，请先启动灵动岛后再执行此操作"),
                StatusBannerSeverity::Warning);
            return true;
        }

        if (!resp.error.empty()) {
            state_.setStatusBanner(resp.error, StatusBannerSeverity::Error);
        }
        return true;
    }
    }
    return false;
}

ControllerCallbacks RuntimeBridge::makeCallbacks() {
    return ControllerCallbacks{
        .onSettingChanged = [this](std::string_view key, const JsonValue& value) { handleSettingChanged(key, value); },
        .onActionCommand = [this](std::string_view command) { handleActionCommand(command); },
        .onWidgetCommand = [this](std::string_view command,
                                  const JsonValue& payload) { handleWidgetCommand(command, payload); },
        .onExtensionCommand = [this](std::string_view command,
                                     const JsonValue& payload) { handleExtensionCommand(command, payload); },
        .onSystemCommand = [this](std::string_view command,
                                  const JsonValue& payload) { handleSystemCommand(command, payload); },
    };
}

} // namespace dotisle::cc
