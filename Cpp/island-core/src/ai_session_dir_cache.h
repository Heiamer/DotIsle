#pragma once

#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <unordered_map>
#include <utility>
#include <vector>

namespace island::ai_session {

inline constexpr std::int64_t kDefaultDirScanCooldownSec = 6;
inline constexpr std::size_t kMaxWatchedDirsPerAgent = 128u;

struct IncrementalDirScanStats {
    std::uint64_t fullScans = 0;
    std::uint64_t cacheHits = 0;
    std::uint64_t mtimeInvalidations = 0;
};

/// 纯 C++23 AI 会话目录增量扫描缓存：
/// - 首次冷启动、根目录切换、时钟回拨或超过冷却期（默认 6 秒）执行全量目录扫描并记录所有已访问子目录的 mtime；
/// - 冷却期内仅对已知目录执行 O(目录数) 浅层 last_write_time 校验（零递归遍历），目录未变化时直接复用候选文件列表；
/// - 若任意已知目录 mtime 发生变化或目录消失，立即触发全量重扫，确保新会话文件零延迟被发现。
class IncrementalDirScanner {
public:
    explicit IncrementalDirScanner(std::int64_t cooldownSec = kDefaultDirScanCooldownSec) noexcept
        : cooldownSec_(cooldownSec < 1 ? 1 : cooldownSec) {}

    struct WatchedDir {
        std::filesystem::path path;
        std::filesystem::file_time_type mtime{};
        bool existed = false;
    };

    template <typename FullScanFn>
    void collect(int agentKey,
                 const std::filesystem::path& root,
                 std::int64_t nowSec,
                 FullScanFn&& fullScanFn,
                 std::vector<std::filesystem::path>& outFiles) {
        outFiles.clear();
        if (root.empty()) {
            entries_.erase(agentKey);
            return;
        }

        auto& entry = entries_[agentKey];
        const bool rootChanged = (!entry.initialized || entry.root != root);
        const bool clockRewound = (entry.initialized && nowSec < entry.lastFullScanSec);
        const bool cooldownExpired =
            (!entry.initialized || (nowSec - entry.lastFullScanSec) >= cooldownSec_);

        bool needFullScan = rootChanged || clockRewound || cooldownExpired;
        if (!needFullScan) {
            if (anyWatchedDirChanged(entry.watchedDirs)) {
                needFullScan = true;
                ++stats_.mtimeInvalidations;
            }
        }

        if (!needFullScan) {
            ++stats_.cacheHits;
            outFiles = entry.cachedFiles;
            return;
        }

        std::vector<std::filesystem::path> scannedFiles;
        std::vector<WatchedDir> scannedDirs;
        fullScanFn(root, scannedFiles, scannedDirs);

        entry.initialized = true;
        entry.root = root;
        entry.lastFullScanSec = nowSec;
        entry.watchedDirs = std::move(scannedDirs);
        entry.cachedFiles = scannedFiles;
        ++stats_.fullScans;

        outFiles = std::move(scannedFiles);
    }

    void clear() noexcept {
        entries_.clear();
    }

    IncrementalDirScanStats stats() const noexcept {
        return stats_;
    }

    void resetStats() noexcept {
        stats_ = {};
    }

    /// 辅助方法：记录一个目录当前的 mtime 快照（供 fullScanFn 收集已监控目录）。
    static void recordWatchedDir(std::vector<WatchedDir>& dirs, const std::filesystem::path& dir) {
        if (dirs.size() >= kMaxWatchedDirsPerAgent) return;
        std::error_code ec;
        const bool isDir = std::filesystem::is_directory(dir, ec) && !ec;
        if (!isDir) {
            dirs.push_back(WatchedDir{dir, std::filesystem::file_time_type{}, false});
            return;
        }
        const auto wt = std::filesystem::last_write_time(dir, ec);
        dirs.push_back(WatchedDir{dir, ec ? std::filesystem::file_time_type{} : wt, !ec});
    }

private:
    struct AgentDirCache {
        bool initialized = false;
        std::filesystem::path root;
        std::int64_t lastFullScanSec = 0;
        std::vector<WatchedDir> watchedDirs;
        std::vector<std::filesystem::path> cachedFiles;
    };

    static bool anyWatchedDirChanged(const std::vector<WatchedDir>& dirs) noexcept {
        if (dirs.empty()) return true;
        for (const auto& wd : dirs) {
            std::error_code ec;
            const bool isDir = std::filesystem::is_directory(wd.path, ec) && !ec;
            if (isDir != wd.existed) return true;
            if (!isDir) continue;
            const auto wt = std::filesystem::last_write_time(wd.path, ec);
            if (ec || wt != wd.mtime) return true;
        }
        return false;
    }

    std::int64_t cooldownSec_;
    std::unordered_map<int, AgentDirCache> entries_;
    IncrementalDirScanStats stats_{};
};

} // namespace island::ai_session
