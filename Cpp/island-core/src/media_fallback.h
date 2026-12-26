#pragma once
#include "sources.h"
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>

namespace island {

/// 永久性 COM / WinRT 缺失错误码（如精简版 Windows 镜像缺失 Windows.Media.Control.dll）。
inline constexpr int32_t kHrRegdbClassNotReg = static_cast<int32_t>(0x80040154u);
inline constexpr int32_t kHrClassNotAvailable = static_cast<int32_t>(0x80040111u);
inline constexpr int32_t kHrCoClassString = static_cast<int32_t>(0x800401F3u);
inline constexpr int32_t kHrNoInterface = static_cast<int32_t>(0x80004002u);

/// 跟踪 Windows GSMTC 健康状态与桌面播放器降级通道切换。
class GsmtcFallbackTracker {
public:
    static constexpr unsigned kDefaultTransientThreshold = 3;
    static constexpr uint64_t kDefaultReprobeIntervalMs = 30000;

    explicit GsmtcFallbackTracker(unsigned transientThreshold = kDefaultTransientThreshold,
                                  uint64_t reprobeIntervalMs = kDefaultReprobeIntervalMs) noexcept;

    /// 判断 HRESULT 是否属于永久性 COM/WinRT 组件缺失错误。
    static bool isPermanentError(int32_t hr) noexcept;

    /// 记录一次 GSMTC 调用失败；永久错误立即进入降级，瞬态错误连续达到阈值后进入降级。
    void onFailure(int32_t hr, uint64_t nowMs) noexcept;

    /// 记录一次 GSMTC 调用成功，恢复正常 GSMTC 模式。
    void onSuccess() noexcept;

    /// 当前时刻是否应当尝试探测 GSMTC（正常模式恒为 true，降级模式下按低频间隔重探）。
    bool shouldProbeGsmtc(uint64_t nowMs) const noexcept;

    bool gsmtcAvailable() const noexcept { return !fallbackActive_; }
    bool fallbackActive() const noexcept { return fallbackActive_; }
    bool permanentFailure() const noexcept { return permanentFailure_; }
    unsigned consecutiveFailures() const noexcept { return consecutiveFailures_; }
    int32_t lastError() const noexcept { return lastError_; }
    uint64_t nextProbeAtMs() const noexcept { return nextProbeAtMs_; }

private:
    unsigned transientThreshold_ = kDefaultTransientThreshold;
    uint64_t reprobeIntervalMs_ = kDefaultReprobeIntervalMs;
    unsigned consecutiveFailures_ = 0;
    int32_t lastError_ = 0;
    uint64_t nextProbeAtMs_ = 0;
    bool fallbackActive_ = false;
    bool permanentFailure_ = false;
};

/// 支持的桌面播放器降级适配器种类。
enum class DesktopPlayerKind {
    netease,
    qqmusic,
    kugou,
    kuwo,
    sodamusic,
    migu,
    spotify,
    applemusic,
    youtubemusic,
    potplayer,
    foobar2000,
    musicbee,
    aimp,
    saltplayer,
    lxmusic,
    musicfree,
    yesplaymusic,
    cider,
};

struct DesktopPlayerMatch {
    DesktopPlayerKind kind;
    std::wstring_view canonicalSource;
};

/// 将可执行文件名或路径匹配到已知桌面播放器种类。
std::optional<DesktopPlayerMatch> matchDesktopPlayer(std::wstring_view exeOrPath);

/// 按 MediaPolicy 动态判定桌面降级适配器是否可用（不依赖 GSMTC 可用性）。
bool hasExclusiveFallbackAdapters(const MediaPolicy* policy, std::wstring_view pinned = {});

/// 严格过滤空闲、广告、桌面歌词、迷你模式、登录/设置等非曲目窗口标题。
bool isIdleWindowTitle(std::wstring_view rawTitle);

struct ParsedWindowTrack {
    std::wstring title;
    std::wstring artist;
};

/// 解析桌面播放器主窗口标题为曲目名与歌手；若为空闲/非曲目标题返回 std::nullopt。
std::optional<ParsedWindowTrack> parseDesktopWindowTitle(DesktopPlayerKind kind, std::wstring_view rawTitle);

/// 严格校验网易云封面 URL：仅允许 http/https 且主机为 music.126.net 或 *.music.126.net。
bool isTrustedNeteaseCoverUrl(std::wstring_view url);

/// 校验并将受信任的网易云封面 URL 强制安全升级为 https://（拒绝非受信任域名、明文回退与非标准端口）。
std::optional<std::wstring> normalizeTrustedNeteaseCoverUrl(std::wstring_view url);

/// 网易云 CDP 纯解析结果（便于无 socket 单元测试）。
struct NeteaseCdpParsed {
    std::wstring songId;
    std::wstring title;
    std::wstring artist;
    std::wstring album;
    std::wstring coverUrl;
    double position = 0.0;
    double duration = 0.0;
    bool playing = false;
    bool hasTimeline = false;
    bool controlReady = false;
    uint64_t capturedMs = 0;
};

/// 解析网易云 CDP Runtime.evaluate 返回的 value JSON 对象（包含严格边界值与封面域校验）。
std::optional<NeteaseCdpParsed> parseNeteaseCdpTimelineJson(std::string_view json, uint64_t nowMs);

/// 降级模式播放状态与跳转能力裁决（严禁伪造 playing=true、严禁无时间轴伪造进度、严禁伪造 canSeek=true）。
enum class FallbackChannel {
    none,
    neteaseCdp,
    neteaseNative,
    qqTransport,
    windowTitle,
};

struct FallbackPlaybackInput {
    FallbackChannel channel = FallbackChannel::none;
    bool reportedPlaying = false;
    bool wasapiAudioActive = false;
    bool hasRealTimeline = false;
    double position = 0.0;
    double duration = 0.0;
    bool cdpControlReady = false;
    bool neteaseUiaAvailable = false;
};

struct FallbackPlaybackResolved {
    bool playing = false;
    double position = 0.0;
    double duration = 0.0;
    bool canSeek = false;
    bool hasTimeline = false;
};

FallbackPlaybackResolved resolveFallbackPlayback(const FallbackPlaybackInput& input) noexcept;

} // namespace island
