#pragma once

// DotIsle 崩溃转储（Minidump）策略与持续运行日志落盘核心（纯 C++23 跨平台头文件）
// 职责：
// 1. 将关键运行日志持续追加落盘至 <dataDir>/Logs/runtime.log，内置敏感信息脱敏、单文件大小上限、
//    有序轮转（runtime.log -> .1 -> .2 -> ...）与符号链接拒绝；
// 2. 生成规范 Minidump（.dmp）文件名、按数量上限自动裁剪旧转储并记录脱敏崩溃元数据；
// 3. 零 Win32 依赖，供 Linux ASan/UBSan 单测与 Windows launcher.cpp / model.cpp 共同复用。

#include "diagnostics_core.h"

#include <algorithm>
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <ctime>
#include <filesystem>
#include <fstream>
#include <mutex>
#include <sstream>
#include <string>
#include <string_view>
#include <vector>

namespace island::crash_diag {

struct RuntimeLogConfig {
    std::size_t maxFileBytes = 512 * 1024; // 单文件上限 512 KiB
    std::size_t maxBackups = 3;            // 最多保留 3 份轮转历史 (.1 .. .3)
    std::size_t maxMessageBytes = 1024;    // 单行消息上限
};

inline std::string formatUtcIso8601(std::int64_t epochSec) {
    if (epochSec <= 0) {
        epochSec = std::chrono::duration_cast<std::chrono::seconds>(
            std::chrono::system_clock::now().time_since_epoch()).count();
    }
    std::time_t tt = static_cast<std::time_t>(epochSec);
    std::tm utc{};
#ifdef _WIN32
    gmtime_s(&utc, &tt);
#else
    gmtime_r(&tt, &utc);
#endif
    char buf[96]{};
    std::snprintf(buf, sizeof(buf), "%04d-%02d-%02dT%02d:%02d:%02dZ",
                  utc.tm_year + 1900, utc.tm_mon + 1, utc.tm_mday,
                  utc.tm_hour, utc.tm_min, utc.tm_sec);
    return std::string(buf);
}

inline std::string formatUtcCompact(std::int64_t epochSec) {
    if (epochSec <= 0) {
        epochSec = std::chrono::duration_cast<std::chrono::seconds>(
            std::chrono::system_clock::now().time_since_epoch()).count();
    }
    std::time_t tt = static_cast<std::time_t>(epochSec);
    std::tm utc{};
#ifdef _WIN32
    gmtime_s(&utc, &tt);
#else
    gmtime_r(&tt, &utc);
#endif
    char buf[96]{};
    std::snprintf(buf, sizeof(buf), "%04d%02d%02d-%02d%02d%02d",
                  utc.tm_year + 1900, utc.tm_mon + 1, utc.tm_mday,
                  utc.tm_hour, utc.tm_min, utc.tm_sec);
    return std::string(buf);
}

inline std::string sanitizeSingleLine(std::string_view raw, std::size_t maxBytes) {
    std::string redacted = island::diagnostics::redactSensitiveText(raw, maxBytes);
    for (char& ch : redacted) {
        if (ch == '\r' || ch == '\n' || ch == '\0') {
            ch = ' ';
        }
    }
    return redacted;
}

class RollingFileLogger {
public:
    RollingFileLogger() = default;

    explicit RollingFileLogger(std::filesystem::path logPath, RuntimeLogConfig cfg = {})
        : logPath_(std::move(logPath)), cfg_(normalizeConfig(cfg)) {}

    void configure(std::filesystem::path logPath, RuntimeLogConfig cfg = {}) {
        std::lock_guard lk(mu_);
        logPath_ = std::move(logPath);
        cfg_ = normalizeConfig(cfg);
    }

    std::filesystem::path path() const {
        std::lock_guard lk(mu_);
        return logPath_;
    }

    bool append(std::string_view level,
                std::string_view tag,
                std::string_view message,
                std::int64_t epochSec = 0) {
        std::lock_guard lk(mu_);
        if (logPath_.empty()) return false;

        std::error_code ec;
        const std::filesystem::path parent = logPath_.parent_path();
        if (!parent.empty()) {
            if (std::filesystem::is_symlink(parent, ec)) return false;
            std::filesystem::create_directories(parent, ec);
            if (ec) return false;
        }
        if (std::filesystem::is_symlink(logPath_, ec)) return false;

        const std::string cleanLevel = sanitizeSingleLine(level.empty() ? std::string_view("INFO") : level, 16);
        const std::string cleanTag = sanitizeSingleLine(tag.empty() ? std::string_view("runtime") : tag, 48);
        const std::string cleanMsg = sanitizeSingleLine(message, cfg_.maxMessageBytes);
        const std::string line = "[" + formatUtcIso8601(epochSec) + "] [" + cleanLevel + "] [" + cleanTag + "] " + cleanMsg + "\n";

        std::uintmax_t currentSize = 0;
        if (std::filesystem::is_regular_file(logPath_, ec) && !ec) {
            currentSize = std::filesystem::file_size(logPath_, ec);
            if (ec) currentSize = 0;
        }
        if (currentSize > 0 && currentSize + line.size() > cfg_.maxFileBytes) {
            rotateLocked();
        }

        std::ofstream out(logPath_, std::ios::binary | std::ios::app);
        if (!out) return false;
        out.write(line.data(), static_cast<std::streamsize>(line.size()));
        out.flush();
        return static_cast<bool>(out);
    }

private:
    static RuntimeLogConfig normalizeConfig(RuntimeLogConfig cfg) noexcept {
        cfg.maxFileBytes = std::clamp<std::size_t>(cfg.maxFileBytes, 4 * 1024, 16 * 1024 * 1024);
        cfg.maxBackups = std::clamp<std::size_t>(cfg.maxBackups, 1, 10);
        cfg.maxMessageBytes = std::clamp<std::size_t>(cfg.maxMessageBytes, 64, 4096);
        return cfg;
    }

    static std::filesystem::path backupPathFor(const std::filesystem::path& base, std::size_t index) {
        std::filesystem::path p = base;
        p += "." + std::to_string(index);
        return p;
    }

    void rotateLocked() {
        std::error_code ec;
        const std::filesystem::path oldest = backupPathFor(logPath_, cfg_.maxBackups);
        if (!std::filesystem::is_symlink(oldest, ec)) {
            std::filesystem::remove(oldest, ec);
        }
        for (std::size_t i = cfg_.maxBackups; i > 1; --i) {
            const std::filesystem::path src = backupPathFor(logPath_, i - 1);
            const std::filesystem::path dst = backupPathFor(logPath_, i);
            ec.clear();
            if (std::filesystem::is_regular_file(src, ec) && !std::filesystem::is_symlink(src, ec)) {
                std::filesystem::remove(dst, ec);
                ec.clear();
                std::filesystem::rename(src, dst, ec);
            }
        }
        const std::filesystem::path firstBackup = backupPathFor(logPath_, 1);
        ec.clear();
        if (std::filesystem::is_regular_file(logPath_, ec) && !std::filesystem::is_symlink(logPath_, ec)) {
            std::filesystem::remove(firstBackup, ec);
            ec.clear();
            std::filesystem::rename(logPath_, firstBackup, ec);
        }
    }

    mutable std::mutex mu_;
    std::filesystem::path logPath_;
    RuntimeLogConfig cfg_{};
};

/// 构造规范的 Minidump 文件名：dotisle-crash-YYYYMMDD-HHMMSS-pid<pid>-0x<hex>.dmp
inline std::string buildCrashDumpFileName(std::uint32_t pid,
                                          std::uint32_t exceptionCode,
                                          std::int64_t epochSec = 0) {
    char codeBuf[16]{};
    std::snprintf(codeBuf, sizeof(codeBuf), "0x%08X", exceptionCode);
    return "dotisle-crash-" + formatUtcCompact(epochSec) + "-pid" + std::to_string(pid) + "-" + codeBuf + ".dmp";
}

/// 裁剪 CrashDumps 目录中的旧 .dmp 文件，仅保留最新的 maxKeep 个（拒绝符号链接，不触碰其他文件）。
inline std::size_t pruneOldCrashDumps(const std::filesystem::path& crashDir, std::size_t maxKeep = 5) {
    std::error_code ec;
    if (crashDir.empty() || !std::filesystem::is_directory(crashDir, ec) || std::filesystem::is_symlink(crashDir, ec)) {
        return 0;
    }
    const std::size_t keep = std::clamp<std::size_t>(maxKeep, 1, 32);
    struct DumpEntry {
        std::filesystem::path path;
        std::string name;
        std::filesystem::file_time_type mtime{};
    };
    std::vector<DumpEntry> dumps;
    for (const auto& entry : std::filesystem::directory_iterator(crashDir, ec)) {
        if (ec) break;
        std::error_code e2;
        if (entry.is_symlink(e2) || !entry.is_regular_file(e2)) continue;
        const std::string ext = island::diagnostics::toLowerAscii(entry.path().extension().string());
        if (ext != ".dmp") continue;
        auto mt = entry.last_write_time(e2);
        dumps.push_back({entry.path(), entry.path().filename().string(), mt});
    }
    if (dumps.size() <= keep) return 0;

    std::sort(dumps.begin(), dumps.end(), [](const DumpEntry& a, const DumpEntry& b) {
        if (a.mtime != b.mtime) return a.mtime > b.mtime;
        return a.name > b.name;
    });

    std::size_t removed = 0;
    for (std::size_t i = keep; i < dumps.size(); ++i) {
        std::error_code rec;
        if (std::filesystem::remove(dumps[i].path, rec) && !rec) {
            ++removed;
        }
    }
    return removed;
}

/// 生成脱敏崩溃摘要日志行（写入 runtime.log）。
inline std::string formatCrashSummaryLine(std::uint32_t pid,
                                          std::uint32_t exceptionCode,
                                          std::uintptr_t exceptionAddress,
                                          std::string_view dumpPath,
                                          bool dumpWritten,
                                          std::uint32_t dumpError) {
    char buf[160]{};
    std::snprintf(buf, sizeof(buf),
                  "UNHANDLED_EXCEPTION pid=%u code=0x%08X addr=0x%llX dumpWritten=%s dumpErr=%u dump=",
                  pid, exceptionCode, static_cast<unsigned long long>(exceptionAddress),
                  dumpWritten ? "true" : "false", dumpError);
    return std::string(buf) + island::diagnostics::redactSensitiveText(dumpPath, 384);
}

struct UtcTimestampParts {
    std::uint16_t year = 1970;
    std::uint16_t month = 1;
    std::uint16_t day = 1;
    std::uint16_t hour = 0;
    std::uint16_t minute = 0;
    std::uint16_t second = 0;
};

/// 零堆分配、无锁构造 Minidump 文件名（供未处理异常过滤器安全调用）。
inline std::size_t formatCrashDumpFileNameNoAlloc(char* out,
                                                  std::size_t cap,
                                                  const UtcTimestampParts& utc,
                                                  std::uint32_t pid,
                                                  std::uint32_t exceptionCode) noexcept {
    if (!out || cap == 0) return 0;
    const int n = std::snprintf(
        out, cap,
        "dotisle-crash-%04u%02u%02u-%02u%02u%02u-pid%u-0x%08X.dmp",
        static_cast<unsigned>(utc.year),
        static_cast<unsigned>(utc.month),
        static_cast<unsigned>(utc.day),
        static_cast<unsigned>(utc.hour),
        static_cast<unsigned>(utc.minute),
        static_cast<unsigned>(utc.second),
        static_cast<unsigned>(pid),
        static_cast<unsigned>(exceptionCode));
    if (n <= 0) {
        out[0] = '\0';
        return 0;
    }
    const std::size_t written = static_cast<std::size_t>(n);
    return written < cap ? written : (cap - 1);
}

/// 零堆分配、无锁拼接宽字符转储目录与 ASCII 文件名（供未处理异常过滤器安全调用）。
inline std::size_t formatWideCrashDumpPathNoAlloc(wchar_t* out,
                                                  std::size_t cap,
                                                  const wchar_t* crashDir,
                                                  const char* asciiFileName) noexcept {
    if (!out || cap == 0) return 0;
    out[0] = L'\0';
    if (!crashDir || crashDir[0] == L'\0' || !asciiFileName || asciiFileName[0] == '\0') {
        return 0;
    }
    std::size_t pos = 0;
    for (std::size_t i = 0; crashDir[i] != L'\0'; ++i) {
        if (pos + 1 >= cap) {
            out[0] = L'\0';
            return 0;
        }
        out[pos++] = crashDir[i];
    }
    if (pos > 0 && out[pos - 1] != L'\\' && out[pos - 1] != L'/') {
        if (pos + 1 >= cap) {
            out[0] = L'\0';
            return 0;
        }
        out[pos++] = L'\\';
    }
    for (std::size_t i = 0; asciiFileName[i] != '\0'; ++i) {
        if (pos + 1 >= cap) {
            out[0] = L'\0';
            return 0;
        }
        const unsigned char ch = static_cast<unsigned char>(asciiFileName[i]);
        if (ch < 0x20u || ch >= 0x7Fu || ch == '/' || ch == '\\') {
            out[0] = L'\0';
            return 0;
        }
        out[pos++] = static_cast<wchar_t>(ch);
    }
    out[pos] = L'\0';
    return pos;
}

/// 零堆分配、无锁构造崩溃摘要日志行（含时间戳、级别与换行符，直接通过原生文件句柄追加写入）。
inline std::size_t formatCrashSummaryLineNoAlloc(char* out,
                                                 std::size_t cap,
                                                 const UtcTimestampParts& utc,
                                                 std::uint32_t pid,
                                                 std::uint32_t exceptionCode,
                                                 std::uintptr_t exceptionAddress,
                                                 const char* dumpFileName,
                                                 bool dumpWritten,
                                                 std::uint32_t dumpError) noexcept {
    if (!out || cap == 0) return 0;
    const char* safeName = (dumpFileName && dumpFileName[0] != '\0') ? dumpFileName : "unavailable";
    const int n = std::snprintf(
        out, cap,
        "[%04u-%02u-%02uT%02u:%02u:%02uZ] [FATAL] [crash] "
        "UNHANDLED_EXCEPTION pid=%u code=0x%08X addr=0x%llX dumpWritten=%s dumpErr=%u dump=%s\n",
        static_cast<unsigned>(utc.year),
        static_cast<unsigned>(utc.month),
        static_cast<unsigned>(utc.day),
        static_cast<unsigned>(utc.hour),
        static_cast<unsigned>(utc.minute),
        static_cast<unsigned>(utc.second),
        static_cast<unsigned>(pid),
        static_cast<unsigned>(exceptionCode),
        static_cast<unsigned long long>(exceptionAddress),
        dumpWritten ? "true" : "false",
        static_cast<unsigned>(dumpError),
        safeName);
    if (n <= 0) {
        out[0] = '\0';
        return 0;
    }
    const std::size_t written = static_cast<std::size_t>(n);
    return written < cap ? written : (cap - 1);
}

} // namespace island::crash_diag
