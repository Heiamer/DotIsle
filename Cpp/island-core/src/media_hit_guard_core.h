#pragma once

#include "music.h"

#include <cstdint>
#include <string_view>

namespace island::media_guard {

namespace detail {
constexpr wchar_t toLowerAscii(wchar_t ch) noexcept {
    return (ch >= L'A' && ch <= L'Z') ? static_cast<wchar_t>(ch - L'A' + L'a') : ch;
}

constexpr bool containsAsciiIgnoreCase(std::wstring_view haystack, std::wstring_view needle) noexcept {
    if (needle.empty() || haystack.size() < needle.size()) return false;
    for (std::size_t i = 0; i + needle.size() <= haystack.size(); ++i) {
        bool match = true;
        for (std::size_t j = 0; j < needle.size(); ++j) {
            if (toLowerAscii(haystack[i + j]) != toLowerAscii(needle[j])) {
                match = false;
                break;
            }
        }
        if (match) return true;
    }
    return false;
}
} // namespace detail

/// 判断实时媒体来源是否为网易云音乐（忽略 ASCII 大小写匹配 netease 或 cloudmusic）。
constexpr bool isNeteaseMediaSource(std::wstring_view source) noexcept {
    return detail::containsAsciiIgnoreCase(source, L"netease") ||
           detail::containsAsciiIgnoreCase(source, L"cloudmusic");
}

/// 主岛、任务栏岛与侧边岛共享的实时媒体命中与动作分发上下文（纯 C++23，无 Win32 依赖）。
struct LiveMediaGuardContext {
    bool isMusicCard = false;
    bool hasLiveMediaController = false;
    bool hasLiveTrack = false;
    bool liveTrackKeyEmpty = true;
    std::wstring_view liveSource{};
    bool liveCanSeek = false;
    bool liveCanChangeRepeat = false;
    bool liveCanChangeShuffle = false;
    bool hasLiveSource = false;
    float durationSec = 0.f;
};

/// 是否存在有效的实时播放曲目（严格校验 live != nullptr && !key.empty()，零虚假兜底）。
constexpr bool hasValidLiveTrack(const LiveMediaGuardContext& ctx) noexcept {
    return ctx.hasLiveTrack && !ctx.liveTrackKeyEmpty;
}

/// 实时媒体模式下的进度拖拽许可（诚实守卫：严格要求底层 liveCanSeek == true，禁止 duration > 0 伪造可拖动）。
constexpr bool isLiveSeekAllowed(const LiveMediaGuardContext& ctx) noexcept {
    if (!ctx.hasLiveMediaController) return true;
    return hasValidLiveTrack(ctx) && ctx.liveCanSeek;
}

/// 实时媒体模式下的循环模式切换许可（严格绑定 SMTC IsRepeatEnabled）。
constexpr bool isLiveRepeatAllowed(const LiveMediaGuardContext& ctx) noexcept {
    if (!ctx.hasLiveMediaController) return true;
    return hasValidLiveTrack(ctx) && ctx.liveCanChangeRepeat;
}

/// 实时媒体模式下的随机播放切换许可（严格绑定 SMTC IsShuffleEnabled）。
constexpr bool isLiveShuffleAllowed(const LiveMediaGuardContext& ctx) noexcept {
    if (!ctx.hasLiveMediaController) return true;
    return hasValidLiveTrack(ctx) && ctx.liveCanChangeShuffle;
}

/// 实时媒体模式下的激活来源播放器许可（要求存在有效曲目及非空来源应用标识）。
constexpr bool isLiveActivateAppAllowed(const LiveMediaGuardContext& ctx) noexcept {
    if (!ctx.hasLiveMediaController) return false;
    return hasValidLiveTrack(ctx) && (ctx.hasLiveSource || !ctx.liveSource.empty());
}

/// 实时媒体模式下的红心收藏许可（仅放行有效曲目且来源为网易云音乐）。
constexpr bool isLiveLikeAllowed(const LiveMediaGuardContext& ctx) noexcept {
    if (!ctx.hasLiveMediaController) return true;
    return hasValidLiveTrack(ctx) && isNeteaseMediaSource(ctx.liveSource);
}

/// 统一三端（主岛 / 任务栏岛 / 侧边岛）音乐卡片指针命中过滤守卫。
constexpr Control filterLiveMediaControlHit(Control hit, const LiveMediaGuardContext& ctx) noexcept {
    if (!ctx.isMusicCard || !ctx.hasLiveMediaController) {
        return hit;
    }
    if (hit == Control::none ||
        hit == Control::surface ||
        hit == Control::cycle ||
        hit == Control::settings ||
        hit == Control::musicModeSwitch ||
        hit == Control::translation) {
        return hit;
    }
    if (!hasValidLiveTrack(ctx)) {
        return Control::none;
    }
    if (hit == Control::like && !isLiveLikeAllowed(ctx)) {
        return Control::none;
    }
    if (hit == Control::seek && !isLiveSeekAllowed(ctx)) {
        return Control::none;
    }
    if (hit == Control::repeatMode && !isLiveRepeatAllowed(ctx)) {
        return Control::none;
    }
    if (hit == Control::shuffle && !isLiveShuffleAllowed(ctx)) {
        return Control::none;
    }
    if (hit == Control::activateApp && !isLiveActivateAppAllowed(ctx)) {
        return Control::none;
    }
    return hit;
}

/// 鼠标释放（WM_LBUTTONUP）阶段媒体控件动作分发结果。
enum class MediaReleaseAction : std::uint8_t {
    None = 0,
    EnqueueSeek,
    EnqueueTransport,
    EnqueueRepeat,
    EnqueueShuffle,
    ActivateApp,
    ToggleSessionLock,
    SendFavoriteTrack,
    DemoActionLike,
    DemoActionTrackSwitch,
    DemoActionPlayToggle,
};

/// 统一三端（主岛 / 任务栏岛 / 侧边岛）鼠标释放时的媒体动作判定：
/// - 实时媒体模式下派发 seek / previous / next / play / repeat / shuffle 前再次校验 live != nullptr && !key.empty()，防止按下与释放间曲目消失引发空指针解引用；
/// - 实时媒体模式下 Control::like 统一发送 favoriteTrack，仅演示模式回退 action(7)。
constexpr MediaReleaseAction resolveMediaReleaseAction(
    Control downControl,
    Control hitControl,
    const LiveMediaGuardContext& ctx) noexcept {
    if (downControl == Control::seek) {
        if (!ctx.hasLiveMediaController) {
            return MediaReleaseAction::None;
        }
        return isLiveSeekAllowed(ctx) ? MediaReleaseAction::EnqueueSeek : MediaReleaseAction::None;
    }
    if (downControl != hitControl) {
        return MediaReleaseAction::None;
    }
    if (hitControl == Control::previous || hitControl == Control::next || hitControl == Control::play) {
        if (ctx.hasLiveMediaController) {
            return hasValidLiveTrack(ctx) ? MediaReleaseAction::EnqueueTransport : MediaReleaseAction::None;
        }
        return (hitControl == Control::play)
            ? MediaReleaseAction::DemoActionPlayToggle
            : MediaReleaseAction::DemoActionTrackSwitch;
    }
    if (hitControl == Control::repeatMode) {
        if (!ctx.hasLiveMediaController) return MediaReleaseAction::None;
        return isLiveRepeatAllowed(ctx) ? MediaReleaseAction::EnqueueRepeat : MediaReleaseAction::None;
    }
    if (hitControl == Control::shuffle) {
        if (!ctx.hasLiveMediaController) return MediaReleaseAction::None;
        return isLiveShuffleAllowed(ctx) ? MediaReleaseAction::EnqueueShuffle : MediaReleaseAction::None;
    }
    if (hitControl == Control::activateApp) {
        return isLiveActivateAppAllowed(ctx) ? MediaReleaseAction::ActivateApp : MediaReleaseAction::None;
    }
    if (hitControl == Control::sessionLock) {
        if (!ctx.hasLiveMediaController || !hasValidLiveTrack(ctx)) return MediaReleaseAction::None;
        return MediaReleaseAction::ToggleSessionLock;
    }
    if (hitControl == Control::like) {
        if (ctx.hasLiveMediaController) {
            return isLiveLikeAllowed(ctx) ? MediaReleaseAction::SendFavoriteTrack : MediaReleaseAction::None;
        }
        return MediaReleaseAction::DemoActionLike;
    }
    return MediaReleaseAction::None;
}

} // namespace island::media_guard
