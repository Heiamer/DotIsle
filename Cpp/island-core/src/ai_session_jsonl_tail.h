#pragma once

// DotIsle AI 会话 JSONL 增量尾部解析核心（纯 C++23 跨平台头文件）。
// 职责：
// 1. 维护每个 .jsonl 文件的 byte offset + 跨平台文件身份（POSIX dev/ino，Windows volumeSerial/fileIndex/creationTime）；
// 2. 文件追加时仅 seek 到 committedOffset 读取增量尾部字节，避免每次追加重读 2MB 并全量重解析；
// 3. 正确处理半行写入（不完整 JSON 行回退至行首待下次补齐）、文件截断/重建/轮转/同大小覆写（自动重置重读）；
// 4. 严格遵循零假时间戳原则：损坏 JSON 行、空文件、缺失/陈旧时间戳一律拒绝，绝不伪造活跃状态。

#include <algorithm>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <functional>
#include <optional>
#include <string>
#include <string_view>

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#else
#include <sys/stat.h>
#endif

namespace island::ai_session {

inline constexpr uint64_t kMaxIncrementalTailWindowBytes = 2ULL * 1024ULL * 1024ULL;
inline constexpr size_t kMaxPendingPartialLineBytes = 512ULL * 1024ULL;

/// 跨平台文件身份标识（用于检测文件删除重建、日志轮转与截断）。
struct FileIdentity {
    bool valid = false;
    uint64_t volumeOrDev = 0;
    uint64_t indexHigh = 0;
    uint64_t indexLow = 0;
    uint64_t creationTimeTicks = 0; // Windows ftCreationTime；POSIX 置 0（inode + dev 已唯一标识）
    uint64_t fileSize = 0;
    int64_t lastWriteTicks = 0;

    bool sameFileObject(const FileIdentity& other) const noexcept {
        return valid && other.valid &&
               volumeOrDev == other.volumeOrDev &&
               indexHigh == other.indexHigh &&
               indexLow == other.indexLow &&
               creationTimeTicks == other.creationTimeTicks;
    }
};

/// 查询文件身份与大小/修改时间（Windows 使用共享读/写/删模式打开，避免阻塞正在写日志的 Agent 进程）。
inline FileIdentity queryFileIdentity(const std::filesystem::path& path) noexcept {
    FileIdentity id{};
#ifdef _WIN32
    HANDLE h = CreateFileW(
        path.c_str(),
        FILE_READ_ATTRIBUTES,
        FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
        nullptr,
        OPEN_EXISTING,
        FILE_ATTRIBUTE_NORMAL,
        nullptr);
    if (h == INVALID_HANDLE_VALUE) {
        return id;
    }
    BY_HANDLE_FILE_INFORMATION info{};
    if (GetFileInformationByHandle(h, &info)) {
        id.valid = true;
        id.volumeOrDev = static_cast<uint64_t>(info.dwVolumeSerialNumber);
        id.indexHigh = static_cast<uint64_t>(info.nFileIndexHigh);
        id.indexLow = static_cast<uint64_t>(info.nFileIndexLow);
        id.creationTimeTicks = (static_cast<uint64_t>(info.ftCreationTime.dwHighDateTime) << 32) |
                               static_cast<uint64_t>(info.ftCreationTime.dwLowDateTime);
        id.fileSize = (static_cast<uint64_t>(info.nFileSizeHigh) << 32) |
                      static_cast<uint64_t>(info.nFileSizeLow);
        id.lastWriteTicks = static_cast<int64_t>(
            (static_cast<uint64_t>(info.ftLastWriteTime.dwHighDateTime) << 32) |
            static_cast<uint64_t>(info.ftLastWriteTime.dwLowDateTime));
    }
    CloseHandle(h);
#else
    struct stat st{};
    if (::stat(path.c_str(), &st) == 0 && S_ISREG(st.st_mode)) {
        id.valid = true;
        id.volumeOrDev = static_cast<uint64_t>(st.st_dev);
        id.indexHigh = 0;
        id.indexLow = static_cast<uint64_t>(st.st_ino);
        id.creationTimeTicks = 0;
        id.fileSize = static_cast<uint64_t>(st.st_size >= 0 ? st.st_size : 0);
#if defined(__APPLE__)
        id.lastWriteTicks = static_cast<int64_t>(st.st_mtimespec.tv_sec) * 1000000000LL +
                            static_cast<int64_t>(st.st_mtimespec.tv_nsec);
#else
        id.lastWriteTicks = static_cast<int64_t>(st.st_mtim.tv_sec) * 1000000000LL +
                            static_cast<int64_t>(st.st_mtim.tv_nsec);
#endif
    }
#endif
    return id;
}

/// JSONL 增量尾部解析单文件状态游标（模板参数 StateT 为解析结果结构体，需包含 int64_t timestampSec）。
template <typename StateT>
struct JsonlTailCursor {
    FileIdentity identity{};
    uint64_t committedOffset = 0;   // 已提交完整行结束位置（总是指向 '\n' 之后或 0）
    uint64_t lastObservedSize = 0;  // 上次观测到的文件大小（含可能存在的未换行尾行）
    std::string inheritedSessionId;
    std::string inheritedProject;
    std::optional<StateT> committedLatest;
    std::optional<StateT> effectiveLatest;

    // 观测计数器（供单测与微基准核验增量读取行为）
    uint64_t fullResetCount = 0;
    uint64_t incrementalReadCount = 0;
    uint64_t cacheHitCount = 0;
    uint64_t lastBytesRead = 0;

    void resetState() {
        committedOffset = 0;
        lastObservedSize = 0;
        inheritedSessionId.clear();
        inheritedProject.clear();
        committedLatest.reset();
        effectiveLatest.reset();
    }
};

/// 通用 JSONL 增量尾部读取与解析器：
/// lineConsumer 签名：
///   void(std::string_view rawLine,
///        std::string& inheritedSessionId,
///        std::string& inheritedProject,
///        std::optional<StateT>& latest)
/// 返回当前文件的有效解析结果（语义与全量解析最后 2MB 完全等价）。
template <typename StateT, typename LineConsumer>
std::optional<StateT> updateJsonlTailCursor(
    const std::filesystem::path& path,
    JsonlTailCursor<StateT>& cursor,
    LineConsumer&& lineConsumer,
    uint64_t maxWindowBytes = kMaxIncrementalTailWindowBytes) {
    const FileIdentity curId = queryFileIdentity(path);
    if (!curId.valid) {
        cursor.identity = {};
        cursor.resetState();
        cursor.lastBytesRead = 0;
        return std::nullopt;
    }

    // 1. 快速缓存命中：同一文件对象、大小未变且修改时间未变 -> O(1) 零磁盘 IO
    if (cursor.identity.sameFileObject(curId) &&
        curId.fileSize == cursor.lastObservedSize &&
        curId.lastWriteTicks == cursor.identity.lastWriteTicks) {
        ++cursor.cacheHitCount;
        cursor.lastBytesRead = 0;
        return cursor.effectiveLatest;
    }

    // 2. 空文件：重置状态并返回 nullopt
    if (curId.fileSize == 0) {
        cursor.identity = curId;
        cursor.resetState();
        ++cursor.fullResetCount;
        cursor.lastBytesRead = 0;
        return std::nullopt;
    }

    // 3. 检测是否需要冷重置：
    //    - 首次读取或文件身份变化（轮转/重建）
    //    - 文件被截断（curSize < committedOffset 或 curSize < lastObservedSize）
    //    - 同大小但 mtime 变化（原地覆写）
    //    - 单次追加增量超过最大窗口（> 2MB）
    bool needReset = false;
    if (!cursor.identity.sameFileObject(curId)) {
        needReset = true;
    } else if (curId.fileSize < cursor.committedOffset || curId.fileSize < cursor.lastObservedSize) {
        needReset = true;
    } else if (curId.fileSize == cursor.lastObservedSize && curId.lastWriteTicks != cursor.identity.lastWriteTicks) {
        needReset = true;
    } else if (curId.fileSize - cursor.committedOffset > maxWindowBytes) {
        needReset = true;
    }

    uint64_t readStart = 0;
    bool skipFirstPartialLine = false;
    if (needReset) {
        cursor.resetState();
        ++cursor.fullResetCount;
        if (curId.fileSize > maxWindowBytes) {
            readStart = curId.fileSize - maxWindowBytes;
            skipFirstPartialLine = true;
        } else {
            readStart = 0;
        }
    } else {
        readStart = cursor.committedOffset;
        ++cursor.incrementalReadCount;
    }

    const uint64_t bytesToRead = (curId.fileSize > readStart) ? (curId.fileSize - readStart) : 0;
    if (bytesToRead == 0) {
        cursor.identity = curId;
        cursor.lastObservedSize = curId.fileSize;
        cursor.lastBytesRead = 0;
        return cursor.effectiveLatest;
    }

    std::ifstream f(path, std::ios::binary);
    if (!f) {
        return cursor.effectiveLatest;
    }
    f.seekg(static_cast<std::streamoff>(readStart), std::ios::beg);
    if (!f) {
        return cursor.effectiveLatest;
    }

    std::string buf(static_cast<size_t>(bytesToRead), '\0');
    f.read(buf.data(), static_cast<std::streamsize>(bytesToRead));
    const std::streamsize got = f.gcount();
    if (got <= 0) {
        cursor.identity = curId;
        cursor.lastObservedSize = curId.fileSize;
        cursor.lastBytesRead = 0;
        return cursor.effectiveLatest;
    }
    buf.resize(static_cast<size_t>(got));
    cursor.lastBytesRead = static_cast<uint64_t>(got);

    size_t pos = 0;
    if (skipFirstPartialLine) {
        const size_t firstNl = buf.find('\n');
        if (firstNl == std::string::npos) {
            // 整个 2MB 窗口不含换行符：按非完整行处理
            cursor.identity = curId;
            cursor.committedOffset = readStart + static_cast<uint64_t>(buf.size());
            cursor.lastObservedSize = readStart + static_cast<uint64_t>(buf.size());
            cursor.effectiveLatest = cursor.committedLatest;
            return cursor.effectiveLatest;
        }
        pos = firstNl + 1;
    }

    // 逐行处理所有以 '\n' 结尾的完整行，推进 committedOffset
    uint64_t newCommittedOffset = readStart + static_cast<uint64_t>(pos);
    while (pos < buf.size()) {
        const size_t nl = buf.find('\n', pos);
        if (nl == std::string::npos) {
            break;
        }
        std::string_view line(buf.data() + pos, nl - pos);
        lineConsumer(line, cursor.inheritedSessionId, cursor.inheritedProject, cursor.committedLatest);
        pos = nl + 1;
        newCommittedOffset = readStart + static_cast<uint64_t>(pos);
    }

    cursor.committedOffset = newCommittedOffset;
    cursor.effectiveLatest = cursor.committedLatest;

    // 处理末尾不含 '\n' 的残片（半行写入 或 单行无换行文件）：
    // - 不推进 committedOffset，确保下次追加补齐 '\n' 时从行首重新完整解析；
    // - 若该残片本身已经是合法完整 JSON，在临时副本上评估 effectiveLatest（绝不污染 committed 状态）；
    // - 若单行残片超过 kMaxPendingPartialLineBytes（512KB）仍无换行，推进 committedOffset 防止异常垃圾反复重读。
    if (pos < buf.size()) {
        const size_t tailLen = buf.size() - pos;
        if (tailLen > kMaxPendingPartialLineBytes) {
            cursor.committedOffset = readStart + static_cast<uint64_t>(buf.size());
        } else {
            std::string_view tailLine(buf.data() + pos, tailLen);
            std::string tmpSid = cursor.inheritedSessionId;
            std::string tmpProj = cursor.inheritedProject;
            std::optional<StateT> tmpLatest = cursor.committedLatest;
            lineConsumer(tailLine, tmpSid, tmpProj, tmpLatest);
            cursor.effectiveLatest = std::move(tmpLatest);
        }
    }

    cursor.identity = curId;
    cursor.lastObservedSize = readStart + static_cast<uint64_t>(buf.size());
    return cursor.effectiveLatest;
}

} // namespace island::ai_session
