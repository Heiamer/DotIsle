#pragma once

#include <algorithm>
#include <cstdint>
#include <cwctype>
#include <optional>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

namespace island::media_session {

enum class RepeatMode : uint8_t {
    None = 0,
    Track = 1,
    List = 2,
};

inline constexpr RepeatMode nextRepeatMode(RepeatMode current) noexcept {
    switch (current) {
    case RepeatMode::None: return RepeatMode::Track;
    case RepeatMode::Track: return RepeatMode::List;
    case RepeatMode::List: return RepeatMode::None;
    }
    return RepeatMode::None;
}

inline std::string_view repeatModeToString(RepeatMode mode) noexcept {
    switch (mode) {
    case RepeatMode::None: return "none";
    case RepeatMode::Track: return "track";
    case RepeatMode::List: return "list";
    }
    return "none";
}

inline std::wstring_view repeatModeToWideString(RepeatMode mode) noexcept {
    switch (mode) {
    case RepeatMode::None: return L"none";
    case RepeatMode::Track: return L"track";
    case RepeatMode::List: return L"list";
    }
    return L"none";
}

inline std::optional<RepeatMode> parseRepeatMode(std::string_view raw) noexcept {
    std::string lower;
    lower.reserve(raw.size());
    for (unsigned char c : raw) {
        if (c == ' ' || c == '\t' || c == '\r' || c == '\n') continue;
        lower.push_back(static_cast<char>(c >= 'A' && c <= 'Z' ? (c - 'A' + 'a') : c));
    }
    if (lower == "none" || lower == "off") return RepeatMode::None;
    if (lower == "track" || lower == "one" || lower == "single") return RepeatMode::Track;
    if (lower == "list" || lower == "all" || lower == "playlist") return RepeatMode::List;
    return std::nullopt;
}

inline std::wstring canonicalizeAppId(std::wstring_view raw) {
    std::wstring out;
    out.reserve(raw.size());
    for (wchar_t ch : raw) {
        if (ch == L'\r' || ch == L'\n') continue;
        out.push_back(static_cast<wchar_t>(std::towlower(ch)));
    }
    while (!out.empty() && (out.front() == L' ' || out.front() == L'\t')) out.erase(out.begin());
    while (!out.empty() && (out.back() == L' ' || out.back() == L'\t')) out.pop_back();
    return out;
}

struct SessionDescriptor {
    std::wstring sourceAppId{};
    std::wstring stableKey{};
    bool playing = false;
    bool isCurrent = false;
    bool isActive = false;
};

// 为枚举到的会话列表分配确定性的稳定会话身份键（基于 SourceAppUserModelId，重名时追加 #2/#3 消歧）。
inline void assignStableSessionKeys(std::vector<SessionDescriptor>& sessions) {
    std::unordered_map<std::wstring, unsigned> seenCounts;
    seenCounts.reserve(sessions.size());
    for (auto& sess : sessions) {
        std::wstring base = canonicalizeAppId(sess.sourceAppId);
        if (base.empty()) {
            base = L"unknown";
        }
        const unsigned ordinal = ++seenCounts[base];
        if (ordinal == 1u) {
            sess.stableKey = std::move(base);
        } else {
            sess.stableKey = base + L"#" + std::to_wstring(ordinal);
        }
    }
}

struct SessionSelectionResult {
    int selectedIndex = -1;
    std::wstring lockedKey;
    bool lockCleared = false;
    std::vector<int> indicesToAutoPause;
};

inline int selectByPriority(const std::vector<SessionDescriptor>& sessions) noexcept {
    int bestIndex = -1;
    int bestRank = 5;
    for (size_t i = 0; i < sessions.size(); ++i) {
        const auto& s = sessions[i];
        const int rank = s.playing
            ? (s.isCurrent ? 0 : 1)
            : (s.isActive ? 2 : (s.isCurrent ? 3 : 4));
        if (rank < bestRank) {
            bestRank = rank;
            bestIndex = static_cast<int>(i);
        }
    }
    return bestIndex;
}

inline int findSessionIndexByKey(const std::vector<SessionDescriptor>& sessions,
                                 std::wstring_view stableKey) noexcept {
    if (stableKey.empty()) return -1;
    for (size_t i = 0; i < sessions.size(); ++i) {
        if (sessions[i].stableKey == stableKey) {
            return static_cast<int>(i);
        }
    }
    return -1;
}

inline std::vector<int> collectOtherPlayingIndices(const std::vector<SessionDescriptor>& sessions,
                                                   int targetIndex) {
    std::vector<int> out;
    for (size_t i = 0; i < sessions.size(); ++i) {
        const int idx = static_cast<int>(i);
        if (idx != targetIndex && sessions[i].playing) {
            out.push_back(idx);
        }
    }
    return out;
}

// 按稳定会话身份键选择会话；严禁使用整数槽位取模，防止后台播放器增删或系统重排时锁定漂移。
inline SessionSelectionResult selectSession(const std::vector<SessionDescriptor>& sessions,
                                            std::wstring_view currentLockedKey) {
    SessionSelectionResult res{};
    if (sessions.empty()) {
        res.lockCleared = !currentLockedKey.empty();
        return res;
    }
    if (sessions.size() == 1u) {
        res.selectedIndex = 0;
        res.lockCleared = !currentLockedKey.empty();
        return res;
    }

    if (!currentLockedKey.empty()) {
        const int found = findSessionIndexByKey(sessions, currentLockedKey);
        if (found >= 0) {
            res.selectedIndex = found;
            res.lockedKey = sessions[static_cast<size_t>(found)].stableKey;
            return res;
        }
        // 已锁定的播放器退出后自动解除锁定，回落优先级选择
        res.lockCleared = true;
    }

    res.selectedIndex = selectByPriority(sessions);
    return res;
}

// 切源并锁定到下一个稳定会话，同时返回需要自动暂停的其他正在播放会话索引。
inline SessionSelectionResult cycleLockedSession(const std::vector<SessionDescriptor>& sessions,
                                                 std::wstring_view currentLockedKey) {
    SessionSelectionResult res{};
    if (sessions.empty()) {
        res.lockCleared = !currentLockedKey.empty();
        return res;
    }
    if (sessions.size() == 1u) {
        res.selectedIndex = 0;
        res.lockCleared = !currentLockedKey.empty();
        return res;
    }

    int curIndex = findSessionIndexByKey(sessions, currentLockedKey);
    if (curIndex < 0) {
        for (size_t i = 0; i < sessions.size(); ++i) {
            if (sessions[i].isActive) {
                curIndex = static_cast<int>(i);
                break;
            }
        }
    }
    if (curIndex < 0) {
        curIndex = selectByPriority(sessions);
    }
    if (curIndex < 0) curIndex = 0;

    const int nextIndex = (curIndex + 1) % static_cast<int>(sessions.size());
    res.selectedIndex = nextIndex;
    res.lockedKey = sessions[static_cast<size_t>(nextIndex)].stableKey;
    res.indicesToAutoPause = collectOtherPlayingIndices(sessions, nextIndex);
    return res;
}

// 显式切换到指定稳定会话键，并自动暂停其他正在播放的会话。
inline SessionSelectionResult selectSessionByKey(const std::vector<SessionDescriptor>& sessions,
                                                 std::wstring_view targetKey) {
    SessionSelectionResult res{};
    const int found = findSessionIndexByKey(sessions, targetKey);
    if (found < 0) {
        return selectSession(sessions, {});
    }
    res.selectedIndex = found;
    res.lockedKey = sessions[static_cast<size_t>(found)].stableKey;
    res.indicesToAutoPause = collectOtherPlayingIndices(sessions, found);
    return res;
}

// 切换当前活跃会话的锁定状态：已锁定时解除锁定；未锁定时锁定到当前活跃（或高优先级）会话的稳定键。
inline SessionSelectionResult toggleSessionLock(const std::vector<SessionDescriptor>& sessions,
                                                std::wstring_view activeKey,
                                                std::wstring_view currentLockedKey) {
    SessionSelectionResult res{};
    if (sessions.empty()) {
        res.lockCleared = !currentLockedKey.empty();
        return res;
    }
    if (!currentLockedKey.empty()) {
        res.lockCleared = true;
        int idx = findSessionIndexByKey(sessions, activeKey);
        if (idx < 0) idx = selectByPriority(sessions);
        res.selectedIndex = idx;
        return res;
    }
    int idx = findSessionIndexByKey(sessions, activeKey);
    if (idx < 0) {
        for (size_t i = 0; i < sessions.size(); ++i) {
            if (sessions[i].isActive) {
                idx = static_cast<int>(i);
                break;
            }
        }
    }
    if (idx < 0) idx = selectByPriority(sessions);
    if (idx >= 0 && static_cast<size_t>(idx) < sessions.size()) {
        res.selectedIndex = idx;
        res.lockedKey = sessions[static_cast<size_t>(idx)].stableKey;
    }
    return res;
}

// 显式解除会话锁定并回落到优先级选择。
inline SessionSelectionResult clearSessionLock(const std::vector<SessionDescriptor>& sessions) {
    SessionSelectionResult res{};
    res.lockCleared = true;
    res.selectedIndex = selectByPriority(sessions);
    return res;
}

struct SeekCapabilityInput {
    bool hasGsmtcTimeline = false;
    bool smtcPlaybackPositionEnabled = false;
    bool hasSeekBounds = false;
    bool usedNeteaseNative = false;
    bool neteaseNativeHasWindow = false;
    bool usedNeteaseCdp = false;
    bool neteaseCdpControlReady = false;
    double durationSeconds = 0.0;
};

// 严格判定真实 Seek 能力：严禁在无底层 Seek 能力或仅有本地合成时钟时伪造 canSeek=true。
inline constexpr bool resolveSeekCapability(const SeekCapabilityInput& in) noexcept {
    if (in.durationSeconds <= 0.0) return false;
    if (in.usedNeteaseNative) {
        return in.neteaseNativeHasWindow;
    }
    if (in.usedNeteaseCdp) {
        return in.neteaseCdpControlReady;
    }
    if (in.hasGsmtcTimeline) {
        return in.smtcPlaybackPositionEnabled && in.hasSeekBounds;
    }
    return false;
}

// 按播放器真实静默进度能力生成 seekStatus 说明；可拖动或无实时会话时返回空串，绝不伪造可拖动状态。
inline std::wstring resolveSeekStatus(bool hasLive, bool canSeek, std::wstring_view sourceId) {
    if (!hasLive || canSeek) {
        return {};
    }
    auto lowerEq = [](std::wstring_view a, std::wstring_view b) noexcept {
        if (a.size() != b.size()) return false;
        for (size_t i = 0; i < a.size(); ++i) {
            wchar_t ca = a[i];
            wchar_t cb = b[i];
            if (ca >= L'A' && ca <= L'Z') ca = static_cast<wchar_t>(ca + (L'a' - L'A'));
            if (cb >= L'A' && cb <= L'Z') cb = static_cast<wchar_t>(cb + (L'a' - L'A'));
            if (ca != cb) return false;
        }
        return true;
    };
    if (lowerEq(sourceId, L"cloudmusic.exe")) {
        return L"播放器尚未提供静默进度通道";
    }
    return L"当前播放器不支持进度定位";
}

} // namespace island::media_session
