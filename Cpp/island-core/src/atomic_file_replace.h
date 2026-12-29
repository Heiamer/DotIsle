#pragma once

// 跨平台同目录临时文件刷盘 + 原子替换公共组件（纯 C++23 + 薄 Win32/POSIX 壳）。
// 严禁原地截断覆写或先删目标再重命名；失败时清理临时文件并逐字节保留原目标文件。

#include <algorithm>
#include <array>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <random>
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
#include <cerrno>
#include <fcntl.h>
#include <unistd.h>
#endif

namespace island::atomic_file {

namespace detail {

inline std::string randomHex(std::size_t bytes) {
    static constexpr char kHex[] = "0123456789abcdef";
    std::random_device rd;
    std::mt19937_64 gen((static_cast<uint64_t>(rd()) << 32u) ^ static_cast<uint64_t>(rd()));
    std::string out;
    out.reserve(bytes * 2u);
    for (std::size_t i = 0; i < bytes; ++i) {
        const uint8_t b = static_cast<uint8_t>(gen() & 0xFFu);
        out.push_back(kHex[(b >> 4u) & 0x0Fu]);
        out.push_back(kHex[b & 0x0Fu]);
    }
    return out;
}

inline void removeFileNoThrow(const std::filesystem::path& p) noexcept {
#ifdef _WIN32
    DeleteFileW(p.c_str());
#else
    (void)::unlink(p.c_str());
#endif
}

inline void sleepMs(unsigned ms) noexcept {
#ifdef _WIN32
    Sleep(ms);
#else
    (void)ms;
#endif
}

} // namespace detail

inline bool isSymlinkOrReparsePoint(const std::filesystem::path& p) noexcept {
    if (p.empty()) return false;
#ifdef _WIN32
    const DWORD attrs = GetFileAttributesW(p.c_str());
    return attrs != INVALID_FILE_ATTRIBUTES && (attrs & FILE_ATTRIBUTE_REPARSE_POINT) != 0;
#else
    std::error_code ec;
    const auto st = std::filesystem::symlink_status(p, ec);
    return !ec && std::filesystem::is_symlink(st);
#endif
}

// 将源文件 src 的完整内容写入 dst 同目录随机 .tmp 文件，调用 FlushFileBuffers/fsync 刷盘后，
// 通过 MoveFileExW(MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH) / rename 原子替换 dst。
// 任何阶段失败均清理 .tmp 残留，且绝不删除或截断 dst。
inline bool atomicReplaceFileFromSource(const std::filesystem::path& src,
                                        const std::filesystem::path& dst,
                                        std::string& errorZh,
                                        int maxAttempts = 1) {
    if (src.empty() || dst.empty()) {
        errorZh = "源文件或目标路径为空";
        return false;
    }
    if (isSymlinkOrReparsePoint(src)) {
        errorZh = "源文件为符号链接或重解析点，拒绝替换";
        return false;
    }
    std::error_code ec;
    if (!std::filesystem::is_regular_file(src, ec) || ec) {
        errorZh = "待替换的源文件不存在或不是常规文件";
        return false;
    }
    const auto parent = dst.parent_path();
    if (!parent.empty()) {
        if (std::filesystem::exists(parent, ec) && !ec && isSymlinkOrReparsePoint(parent)) {
            errorZh = "目标父目录为符号链接或重解析点，拒绝替换";
            return false;
        }
        ec.clear();
        std::filesystem::create_directories(parent, ec);
        if (ec) {
            errorZh = "无法创建目标文件目录";
            return false;
        }
        if (isSymlinkOrReparsePoint(parent)) {
            errorZh = "目标父目录为符号链接或重解析点，拒绝替换";
            return false;
        }
    }
    if (isSymlinkOrReparsePoint(dst)) {
        errorZh = "目标文件为符号链接或重解析点，拒绝覆盖";
        return false;
    }

    std::ifstream in(src, std::ios::binary);
    if (!in) {
        errorZh = "无法读取待替换源文件";
        return false;
    }

    const auto tempName = ".dotisle-replace-" + detail::randomHex(8) + ".tmp";
    const auto tempPath = parent.empty() ? std::filesystem::path(tempName) : (parent / tempName);
    std::array<char, 65536> buf{};

#ifdef _WIN32
    HANDLE h = CreateFileW(tempPath.c_str(), GENERIC_WRITE, 0, nullptr,
                           CREATE_NEW,
                           FILE_ATTRIBUTE_NORMAL | FILE_FLAG_OPEN_REPARSE_POINT,
                           nullptr);
    if (h == INVALID_HANDLE_VALUE) {
        errorZh = "无法在目标目录创建临时文件";
        return false;
    }
    bool writeOk = true;
    while (in) {
        in.read(buf.data(), static_cast<std::streamsize>(buf.size()));
        const auto got = in.gcount();
        if (got > 0) {
            std::size_t off = 0;
            const std::size_t total = static_cast<std::size_t>(got);
            while (off < total) {
                DWORD written = 0;
                const DWORD chunk = static_cast<DWORD>(total - off);
                if (!WriteFile(h, buf.data() + off, chunk, &written, nullptr) || written == 0) {
                    writeOk = false;
                    break;
                }
                off += written;
            }
            if (!writeOk) break;
        }
    }
    if (in.bad()) {
        writeOk = false;
    }
    if (writeOk && !FlushFileBuffers(h)) {
        writeOk = false;
    }
    CloseHandle(h);
    if (!writeOk) {
        detail::removeFileNoThrow(tempPath);
        errorZh = "写入或刷盘临时文件失败，原目标文件已保留";
        return false;
    }
    const int attempts = std::max(1, maxAttempts);
    for (int attempt = 0; attempt < attempts; ++attempt) {
        if (MoveFileExW(tempPath.c_str(), dst.c_str(),
                        MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH)) {
            return true;
        }
        if (attempt + 1 < attempts) {
            detail::sleepMs(50);
        }
    }
    detail::removeFileNoThrow(tempPath);
    errorZh = "原子替换目标文件失败，原目标文件已保留";
    return false;
#else
    const int fd = ::open(tempPath.c_str(), O_WRONLY | O_CREAT | O_EXCL | O_NOFOLLOW, 0644);
    if (fd < 0) {
        errorZh = "无法在目标目录创建临时文件";
        return false;
    }
    bool writeOk = true;
    while (in) {
        in.read(buf.data(), static_cast<std::streamsize>(buf.size()));
        const auto got = in.gcount();
        if (got > 0) {
            std::size_t off = 0;
            const std::size_t total = static_cast<std::size_t>(got);
            while (off < total) {
                const ssize_t n = ::write(fd, buf.data() + off, total - off);
                if (n <= 0) {
                    if (n < 0 && errno == EINTR) continue;
                    writeOk = false;
                    break;
                }
                off += static_cast<std::size_t>(n);
            }
            if (!writeOk) break;
        }
    }
    if (in.bad()) {
        writeOk = false;
    }
    if (writeOk && ::fsync(fd) != 0) {
        writeOk = false;
    }
    if (::close(fd) != 0) {
        writeOk = false;
    }
    if (!writeOk) {
        detail::removeFileNoThrow(tempPath);
        errorZh = "写入或刷盘临时文件失败，原目标文件已保留";
        return false;
    }
    const int attempts = std::max(1, maxAttempts);
    for (int attempt = 0; attempt < attempts; ++attempt) {
        if (::rename(tempPath.c_str(), dst.c_str()) == 0) {
            return true;
        }
    }
    detail::removeFileNoThrow(tempPath);
    errorZh = "原子替换目标文件失败，原目标文件已保留";
    return false;
#endif
}

} // namespace island::atomic_file
