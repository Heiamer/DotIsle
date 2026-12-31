#pragma once

// 纯 C++23 媒体在线歌词补全触发与来源优先级合并决策引擎（零 Win32 依赖）。
// 解决首帧因 enrichedDuration == 0 误清已加载本地/缓存歌词、以及延迟 songId 覆盖与封面代际冲突问题。

#include <cstdint>

namespace island::media_lyrics {

enum class LyricsSourceKind : std::uint8_t {
    None = 0,
    LocalOrCache,      // 用户本地 .lrc 目录或播放器本地缓存（Apple Music TTML / 网易云 / QQ / 酷狗）
    OnlineFuzzy,       // 通过标题/歌手模糊搜索获取的在线歌词
    OnlineExactSongId, // 通过精确原生 song_id 获取的在线歌词
};

struct OnlineLyricsTriggerInput {
    bool hasTitle = false;
    bool testMode = false;
    bool onlineLyricsEnabled = false;
    bool onlineAttempted = false;
    bool waitNativeId = false;
    bool hasLyrics = false;
    bool hasRealTimeline = false;
    bool songIdArrived = false;
    double sampleDuration = 0.0;
    double enrichedDuration = 0.0;
    LyricsSourceKind currentSource = LyricsSourceKind::None;
};

struct OnlineLyricsTriggerDecision {
    bool shouldRequest = false;
    bool clearExistingLyrics = false;
    bool advanceLyricsGen = false;
};

/// 决策是否发起在线歌词/元数据请求：
/// 1. 仅在本地与缓存歌词为空，或真实时间轴缺失且 sampleDuration <= 0 且 enrichedDuration <= 0 时才触发初始在线请求；
/// 2. 延迟到达的 songIdArrived 仅在当前尚无高优先级本地/缓存歌词（或仍需补齐缺失时长）时触发精确重查；
/// 3. 任何触发路径在请求发出瞬间均严禁清空已有歌词（clearExistingLyrics 恒为 false），杜绝离线/失败时歌词变空。
[[nodiscard]] constexpr OnlineLyricsTriggerDecision evaluateOnlineLyricsTrigger(
    const OnlineLyricsTriggerInput& in) noexcept {
    if (!in.hasTitle || in.testMode || !in.onlineLyricsEnabled) {
        return {};
    }

    const bool needDurationOnly =
        in.hasLyrics && !in.hasRealTimeline && in.sampleDuration <= 0.0 && in.enrichedDuration <= 0.0;
    const bool needInitial =
        !in.onlineAttempted && !in.waitNativeId && (!in.hasLyrics || needDurationOnly);
    const bool needSongIdUpgrade =
        in.songIdArrived &&
        (in.currentSource != LyricsSourceKind::LocalOrCache || needDurationOnly);

    if (needInitial || needSongIdUpgrade) {
        return OnlineLyricsTriggerDecision{
            .shouldRequest = true,
            .clearExistingLyrics = false,
            .advanceLyricsGen = true,
        };
    }
    return {};
}

struct OnlineLyricsMergeInput {
    LyricsSourceKind currentSource = LyricsSourceKind::None;
    bool hasCurrentLyrics = false;
    bool incomingHasLrc = false;
    bool incomingExactSongId = false;
    double incomingDurationSeconds = 0.0;
};

struct OnlineLyricsMergeDecision {
    bool shouldReplaceLyrics = false;
    LyricsSourceKind nextSource = LyricsSourceKind::None;
    bool shouldUpdateDuration = false;
};

/// 决策在线响应到达后的合并规则：
/// - 响应为空或失败时绝不清空现有歌词；
/// - 本地 .lrc / 播放器缓存歌词（LocalOrCache）优先级最高，不被在线歌词覆盖（仅吸收有效时长）；
/// - 无歌词时直接采纳非空在线结果；
/// - 若当前仅为模糊在线歌词（OnlineFuzzy），当精确 songId 在线结果非空到达时原子替换升级。
[[nodiscard]] constexpr OnlineLyricsMergeDecision evaluateOnlineLyricsMerge(
    const OnlineLyricsMergeInput& in) noexcept {
    OnlineLyricsMergeDecision out{};
    out.nextSource = in.currentSource;
    out.shouldUpdateDuration = (in.incomingDurationSeconds > 0.0);

    if (!in.incomingHasLrc) {
        return out;
    }

    const LyricsSourceKind incomingKind =
        in.incomingExactSongId ? LyricsSourceKind::OnlineExactSongId : LyricsSourceKind::OnlineFuzzy;

    if (!in.hasCurrentLyrics || in.currentSource == LyricsSourceKind::None) {
        out.shouldReplaceLyrics = true;
        out.nextSource = incomingKind;
        return out;
    }

    if (in.currentSource == LyricsSourceKind::OnlineFuzzy && in.incomingExactSongId) {
        out.shouldReplaceLyrics = true;
        out.nextSource = LyricsSourceKind::OnlineExactSongId;
        return out;
    }

    return out;
}

} // namespace island::media_lyrics
