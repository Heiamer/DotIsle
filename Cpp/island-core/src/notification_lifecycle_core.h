#pragma once

// DotIsle 通知体验闭环核心（纯 C++23 跨平台头文件）
// 职责：
// 1. 通知出队时保护已提取的短信/登录验证码字段，绝不被当前时间字符串覆写；
// 2. 按来源应用一键静音（幂等写入黑名单并自动开启黑名单拦截，大小写无关去重）；
// 3. 权限被拒/未授予时的退避计时与手动刷新重置逻辑。

#include <algorithm>
#include <cstdint>
#include <filesystem>
#include <string>
#include <string_view>
#include <system_error>
#include <vector>

namespace island::notification_lifecycle {

inline bool isAsciiDigitWide(wchar_t ch) noexcept {
    return ch >= L'0' && ch <= L'9';
}

/// 判断字段值是否为 4~8 位纯数字验证码。
inline bool isVerificationCodeValue(std::wstring_view value) noexcept {
    if (value.size() < 4 || value.size() > 8) return false;
    for (wchar_t ch : value) {
        if (!isAsciiDigitWide(ch)) return false;
    }
    return true;
}

/// 通知出队时决定卡片右侧 value 字段：
/// 若已提取到验证码（或非空语义值）则原样保留，仅在为空时回填当前时间字符串。
inline std::wstring prepareDequeuedNoticeValue(std::wstring_view existingValue,
                                               std::wstring_view currentClock) {
    if (!existingValue.empty()) {
        return std::wstring(existingValue);
    }
    return std::wstring(currentClock);
}

/// 验证码通知在岛上的停留时间（毫秒）：含验证码的通知给予更充裕的复制窗口（8000ms），普通通知 5000ms。
inline uint64_t noticeDisplayDurationMs(std::wstring_view noticeValue) noexcept {
    return isVerificationCodeValue(noticeValue) ? 8000ULL : 5000ULL;
}

inline std::wstring asciiLowerWide(std::wstring_view sv) {
    std::wstring out;
    out.reserve(sv.size());
    for (wchar_t ch : sv) {
        if (ch >= L'A' && ch <= L'Z') {
            out.push_back(static_cast<wchar_t>(ch - L'A' + L'a'));
        } else {
            out.push_back(ch);
        }
    }
    return out;
}

struct AppMuteResult {
    bool applied = false;
    bool alreadyMuted = false;
    std::wstring mutedToken;
};

/// 将通知来源应用幂等加入黑名单并开启 NotificationBlacklistEnabled。
/// 优先使用 appId（AUMID），若为空则回退到 appName；若两者皆空则拒绝操作。
inline AppMuteResult applyAppMuteToBlocklist(std::vector<std::wstring>& blockedApps,
                                             bool& blacklistEnabled,
                                             std::wstring_view appId,
                                             std::wstring_view appName) {
    AppMuteResult res{};
    auto trim = [](std::wstring_view s) {
        while (!s.empty() && (s.front() == L' ' || s.front() == L'\t' || s.front() == L'\r' || s.front() == L'\n')) {
            s.remove_prefix(1);
        }
        while (!s.empty() && (s.back() == L' ' || s.back() == L'\t' || s.back() == L'\r' || s.back() == L'\n')) {
            s.remove_suffix(1);
        }
        return s;
    };
    const std::wstring_view primary = trim(appId);
    const std::wstring_view fallback = trim(appName);
    const std::wstring_view chosen = !primary.empty() ? primary : fallback;
    if (chosen.empty()) {
        return res;
    }

    const std::wstring chosenLower = asciiLowerWide(chosen);
    for (const auto& existing : blockedApps) {
        if (asciiLowerWide(trim(existing)) == chosenLower) {
            blacklistEnabled = true;
            res.applied = true;
            res.alreadyMuted = true;
            res.mutedToken = existing;
            return res;
        }
    }

    blockedApps.emplace_back(chosen);
    blacklistEnabled = true;
    res.applied = true;
    res.alreadyMuted = false;
    res.mutedToken = std::wstring(chosen);
    return res;
}

/// 通知权限退避与手动刷新状态机（纯 C++23 可测核心）。
struct PermissionBackoffState {
    uint64_t retryAtMs = 0;
    bool accessRequested = false;

    bool shouldSkipPoll(uint64_t nowMs, bool wnfWoken) const noexcept {
        return !wnfWoken && nowMs < retryAtMs;
    }

    void scheduleDeniedBackoff(uint64_t nowMs, uint64_t backoffMs = 15000ULL) noexcept {
        retryAtMs = nowMs + backoffMs;
    }

    /// 手动刷新时立即清空退避计时与单次请求门闩，允许下一次轮询立刻重测系统权限。
    void resetForManualRefresh() noexcept {
        retryAtMs = 0;
        accessRequested = false;
    }
};

struct WpnTempSnapshotPaths {
    std::filesystem::path mainDb;
    std::filesystem::path walFile;
    std::filesystem::path shmFile;
};

/// 生成按当前进程 PID 隔离的便携模式临时通知数据库快照路径（主库 + -wal + -shm）。
[[nodiscard]] inline WpnTempSnapshotPaths makeWpnTempSnapshotPaths(
    const std::filesystem::path& tempDir,
    std::uint32_t processId) {
    const std::string stem = "dotisle_wpn_ro_" + std::to_string(processId) + ".db";
    WpnTempSnapshotPaths paths{};
    paths.mainDb = tempDir / stem;
    paths.walFile = tempDir / (stem + "-wal");
    paths.shmFile = tempDir / (stem + "-shm");
    return paths;
}

/// 清理便携模式临时通知数据库及其 -wal/-shm 副文件（不抛异常，返回全部文件均已清理或本不存在）。
inline bool cleanupWpnTempSnapshotFiles(const WpnTempSnapshotPaths& paths) noexcept {
    bool allClean = true;
    const std::filesystem::path* files[3] = {&paths.mainDb, &paths.walFile, &paths.shmFile};
    for (const auto* p : files) {
        if (!p || p->empty()) continue;
        std::error_code ec;
        std::filesystem::remove(*p, ec);
        if (ec && ec != std::errc::no_such_file_or_directory) {
            allClean = false;
        }
    }
    return allClean;
}

/// 灵动岛收件箱多条目选择状态机：按选中 ID 定位可见条目索引，条目被删后自动回落到首条。
inline int resolveInboxSelectedIndex(const std::vector<std::wstring>& visibleIds,
                                     std::wstring_view selectedId) noexcept {
    if (visibleIds.empty()) return -1;
    if (!selectedId.empty()) {
        for (std::size_t i = 0; i < visibleIds.size(); ++i) {
            if (visibleIds[i] == selectedId) {
                return static_cast<int>(i);
            }
        }
    }
    return 0;
}

/// 灵动岛收件箱多条目循环切换索引。
constexpr std::size_t nextInboxSelectionIndex(std::size_t currentIndex, std::size_t shownCount) noexcept {
    if (shownCount <= 1u) return 0u;
    return (currentIndex + 1u) % shownCount;
}

struct NoticePopupRect {
    float left = 0.f;
    float top = 0.f;
    float width = 0.f;
    float height = 0.f;

    constexpr bool contains(float x, float y) const noexcept {
        return width > 0.f && height > 0.f &&
               x >= left && x <= left + width &&
               y >= top && y <= top + height;
    }
};

enum class NoticePopupHit : std::uint8_t {
    Body = 0,
    MuteApp = 1,
    Close = 2,
};

/// 仅对标准应用通知弹窗（非设备胶囊、非验证码弹窗、且有真实来源标识）展示单应用静音钮。
constexpr bool canShowNoticePopupMuteButton(bool isDevice, bool isOtp, bool hasSourceId) noexcept {
    return !isDevice && !isOtp && hasSourceId;
}

/// 标准应用通知弹窗右侧关闭按钮矩形（与 renderer.cpp / host.cpp 100% 共享坐标）。
constexpr NoticePopupRect computeNoticePopupCloseButtonBox(float w, float h) noexcept {
    return NoticePopupRect{w - 50.f, h * 0.5f - 16.f, 32.f, 32.f};
}

/// 标准应用通知弹窗关闭按钮左侧的紧凑「静音该应用」按钮矩形（与关闭按钮间隔 6dp，零重叠）。
constexpr NoticePopupRect computeNoticePopupMuteButtonBox(float w, float h) noexcept {
    return NoticePopupRect{w - 88.f, h * 0.5f - 16.f, 32.f, 32.f};
}

/// 标准应用通知弹窗点击分区判定：优先命中关闭钮与静音钮，其余区域保持正文行为。
constexpr NoticePopupHit hitTestNoticePopupAction(float w, float h, float x, float y, bool showMute) noexcept {
    if (computeNoticePopupCloseButtonBox(w, h).contains(x, y)) {
        return NoticePopupHit::Close;
    }
    if (showMute && computeNoticePopupMuteButtonBox(w, h).contains(x, y)) {
        return NoticePopupHit::MuteApp;
    }
    return NoticePopupHit::Body;
}

} // namespace island::notification_lifecycle
