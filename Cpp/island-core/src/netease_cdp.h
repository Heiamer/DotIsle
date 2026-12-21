#pragma once
#include <windows.h>
#include <optional>
#include <string>
#include <string_view>

namespace island {

/// 网易云音乐本地静默通道（对照原版 netease_cdp.rs，仅限 IPv4 127.0.0.1:9223 且严格校验 cloudmusic.exe 进程身份）。
class NeteaseCdp {
public:
    static constexpr uint16_t kDefaultPort = 9223;

    struct Timeline {
        std::wstring songId, title, artist, album, coverUrl;
        double position = 0.0;
        double duration = 0.0;
        bool playing = false;
        bool hasTimeline = false;
        bool controlReady = false;
        ULONGLONG capturedMs = 0;
    };

    /// 查找正在运行且监听 127.0.0.1:port 的 cloudmusic.exe 进程 PID（无 IPv6 监听暴露）。
    static std::optional<DWORD> findListenerPid(uint16_t port = kDefaultPort);

    /// 读取网易云播放页的实时进度与曲目信息（纯只读 evaluate）。
    static std::optional<Timeline> readTimeline(DWORD pid, uint16_t port = kDefaultPort);

    /// 通过本机静默通道跳转网易云播放进度（对照原版 netease_seek.js）。
    static bool seek(DWORD pid, uint16_t port, std::wstring_view songId, double seconds);

    /// 通过本机静默通道执行播放/暂停/切歌控制（action: "play" / "previous" / "next"）。
    static bool control(DWORD pid, uint16_t port, std::string_view action);

    /// 纯校验函数（供单测验证）：校验 websocket 路径、歌曲 ID 与受信任封面 URL。
    static bool validWebSocketPath(std::string_view url, uint16_t port, std::string& outPath);
    static bool validSongId(std::wstring_view songId);
    static bool isTrustedCoverUrl(std::wstring_view url);
};

} // namespace island
