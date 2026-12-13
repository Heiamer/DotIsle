#pragma once
#include <windows.h>
#include <optional>
#include <string>
#include <string_view>

namespace island {

/// QQ 音乐只读本地传输通道（对照原版 qq_capture.rs，仅订阅歌名/状态/进度/实时歌词，零注入零控播）。
class QqTransport {
public:
    struct Sample {
        std::wstring title, artist, album, songId, lyric;
        bool playing = false;
        double position = 0.0;
        double duration = 0.0;
        bool hasProgress = false;
        ULONGLONG updatedMs = 0;
    };

    QqTransport() = default;
    ~QqTransport();

    /// 纯协议解析入口（可独立单元测试，无需真实管道）。
    bool acceptMessage(std::string_view jsonLine, ULONGLONG nowMs);

    /// 返回当前有效的曲目快照（未就绪或已停止时返回空）。
    std::optional<Sample> current() const;

    /// 在允许时尝试连接并按非阻塞方式读取已排队帧；禁止或断开时清理句柄。
    std::optional<Sample> poll(bool allowed, ULONGLONG nowMs);

    /// 主动断开连接并重置状态。
    void disconnect();

private:
    HANDLE pipe = INVALID_HANDLE_VALUE;
    std::string pending;
    ULONGLONG openedMs = 0;
    ULONGLONG retryAtMs = 0;
    bool ready = false;
    enum class Status { unknown, stopped, playing, paused } status = Status::unknown;
    Sample song;

    bool connect(ULONGLONG nowMs);
    bool drain(ULONGLONG nowMs);
};

} // namespace island
