#pragma once
#include <atomic>
#include <filesystem>
#include <memory>
#include <mutex>
#include <string>
#include <string_view>
#include <thread>

namespace island {

/// 原版 1:1 在线歌词解析引擎（复刻 dotisle-lyrics/src/worker.rs + taskbar.rs + taskbar_formats.rs + crypto.rs）。
/// 通过同目录 LyricIsland.Center.exe --lyrics-worker 执行原版多源顺序链与严格候选打分，
/// 并原生解码 YRC / KRC / QRC 逐字歌词与双语译文。
class OnlineLyrics {
public:
    struct Result {
        uint64_t generation = 0;
        uint64_t revision = 0;
        std::wstring key;
        std::string lrc;
        double durationSeconds = 0.0;
        bool ready = false;
    };

    OnlineLyrics() = default;
    ~OnlineLyrics();

    /// 请求异步获取指定曲目的在线歌词（支持传入精确 songId，网易云直取不串歌）。
    void request(uint64_t generation, const std::wstring& key, const std::wstring& source, const std::wstring& artist,
                 const std::wstring& title, const std::wstring& album, const std::wstring& songId,
                 double durationSeconds, const std::filesystem::path& cacheDir);

    /// 取消进行中的请求并回收后台线程（切歌、挂起、禁用时调用）。
    void cancel();

    /// 非阻塞拉取已完成的在线歌词结果（仅当 generation 匹配当前曲目时返回非空）。
    std::shared_ptr<const Result> poll(uint64_t expectedGeneration);

    /// URL 百分号编码（纯函数，供单测验证）。
    static std::wstring urlEncodeUtf8(std::wstring_view input);

    /// 合并原文 LRC 与翻译 TLYRIC 为标准同时间戳 LRC（供 Lyrics::parse 消费）。
    static std::string mergeTranslatedLrc(std::string_view original, std::string_view translation);

    /// 解析 YRC / KRC / QRC 逐字歌词并转为增强 LRC（供单测验证）。
    static std::string parseWordToEnhancedLrc(std::string_view raw, std::string_view format,
                                              std::string_view translation = {}, std::string_view fallback = {});

    /// 解密酷狗本地 .krc 原始字节（krc1 XOR + zlib）并转为增强 LRC（供 player_cache 使用）。
    static std::string decodeKrcToEnhancedLrc(std::string_view rawBytes);

private:
    std::mutex lock;
    std::atomic<uint64_t> activeGen{0};
    std::shared_ptr<const Result> completed;
    std::jthread worker;
};

} // namespace island
