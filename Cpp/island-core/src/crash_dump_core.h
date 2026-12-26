#pragma once

// 纯 C++23 崩溃 Minidump 命名、异常摘要、安全校验、轮转清理与目录扫描核心
// （零 Win32/WinRT 依赖，支持 Linux ASan/UBSan 与 Windows MSVC 双端测试）。

#include "diagnostics_core.h"

#include <algorithm>
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <ctime>
#include <filesystem>
#include <sstream>
#include <string>
#include <string_view>
#include <unordered_set>
#include <vector>

namespace island::crash_dump_core {

inline constexpr std::size_t kDefaultMaxCrashFiles = 5u;
inline constexpr std::uint64_t kDefaultMaxTotalCrashBytes = 64ULL * 1024ULL * 1024ULL; // 64 MiB
inline constexpr std::uint64_t kMaxSingleDumpBytes = 32ULL * 1024ULL * 1024ULL;       // 32 MiB
inline constexpr std::size_t kMaxCrashFileNameLength = 128u;

struct RotationPolicy {
    std::size_t maxDumpFiles = kDefaultMaxCrashFiles;
    std::uint64_t maxTotalBytes = kDefaultMaxTotalCrashBytes;
};

struct CrashFileEntry {
    std::string fileName;
    std::uint64_t sizeBytes = 0;
    std::int64_t modifiedEpoch = 0;
    bool isDump = false;
    bool isSummary = false;
};

struct CrashContext {
    std::string appVersion = "5.6.4";
    std::int64_t timestampEpoch = 0;
    std::uint32_t processId = 0;
    std::uint32_t threadId = 0;
    std::uint32_t exceptionCode = 0;
    std::uint64_t exceptionAddress = 0;
    std::string dumpFileName;
    std::uint64_t dumpBytes = 0;
    bool dumpWritten = false;
    std::string note;
};

struct CrashDirectorySummary {
    std::size_t count = 0;
    std::uint64_t totalBytes = 0;
    std::int64_t latestCrashEpoch = 0;
    std::string latestDumpFile;
    std::string latestSummaryFile;
};

inline bool toUtcTm(std::int64_t epochSeconds, std::tm& outTm) noexcept {
    if (epochSeconds < 0) return false;
    const std::time_t raw = static_cast<std::time_t>(epochSeconds);
#ifdef _WIN32
    return gmtime_s(&outTm, &raw) == 0;
#else
    return gmtime_r(&raw, &outTm) != nullptr;
#endif
}

inline std::string formatUtcIso8601(std::int64_t epochSeconds) {
    std::tm tmUtc{};
    if (!toUtcTm(epochSeconds, tmUtc)) {
        return {};
    }
    char buf[32]{};
    const int n = std::snprintf(
        buf, sizeof(buf), "%04d-%02d-%02dT%02d:%02d:%02dZ",
        tmUtc.tm_year + 1900, tmUtc.tm_mon + 1, tmUtc.tm_mday,
        tmUtc.tm_hour, tmUtc.tm_min, tmUtc.tm_sec);
    if (n <= 0) return {};
    return std::string(buf, static_cast<std::size_t>(n));
}

inline std::string formatCrashBaseName(std::int64_t epochSeconds, std::uint32_t pid) {
    std::tm tmUtc{};
    char buf[64]{};
    if (toUtcTm(epochSeconds, tmUtc)) {
        std::snprintf(
            buf, sizeof(buf), "dotisle-crash-%04d%02d%02d-%02d%02d%02d-pid%u",
            tmUtc.tm_year + 1900, tmUtc.tm_mon + 1, tmUtc.tm_mday,
            tmUtc.tm_hour, tmUtc.tm_min, tmUtc.tm_sec,
            static_cast<unsigned>(pid));
    } else {
        std::snprintf(buf, sizeof(buf), "dotisle-crash-00000000-000000-pid%u", static_cast<unsigned>(pid));
    }
    return std::string(buf);
}

inline std::string_view exceptionCodeName(std::uint32_t code) noexcept {
    switch (code) {
    case 0xC0000005u: return "EXCEPTION_ACCESS_VIOLATION";
    case 0xC000001Du: return "EXCEPTION_ILLEGAL_INSTRUCTION";
    case 0xC000008Cu: return "EXCEPTION_ARRAY_BOUNDS_EXCEEDED";
    case 0xC000008Du: return "EXCEPTION_FLT_DENORMAL_OPERAND";
    case 0xC000008Eu: return "EXCEPTION_FLT_DIVIDE_BY_ZERO";
    case 0xC0000090u: return "EXCEPTION_FLT_INVALID_OPERATION";
    case 0xC0000094u: return "EXCEPTION_INT_DIVIDE_BY_ZERO";
    case 0xC0000096u: return "EXCEPTION_PRIV_INSTRUCTION";
    case 0xC00000FDu: return "EXCEPTION_STACK_OVERFLOW";
    case 0xC0000409u: return "STATUS_STACK_BUFFER_OVERRUN";
    case 0xE06D7363u: return "CPP_UNHANDLED_EXCEPTION";
    default:          return "UNKNOWN_EXCEPTION";
    }
}

inline bool isSafeCrashFileName(std::string_view name) noexcept {
    if (name.empty() || name.size() > kMaxCrashFileNameLength) return false;
    if (name == "." || name == "..") return false;
    if (name.front() == '.' || name.back() == '.' || name.back() == ' ') return false;
    if (name.find("..") != std::string_view::npos) return false;
    for (char ch : name) {
        const auto uch = static_cast<unsigned char>(ch);
        const bool ok = (uch >= 'a' && uch <= 'z') ||
                        (uch >= 'A' && uch <= 'Z') ||
                        (uch >= '0' && uch <= '9') ||
                        ch == '.' || ch == '_' || ch == '-';
        if (!ok) return false;
    }
    const std::string lower = diagnostics::toLowerAscii(name);
    return lower.ends_with(".dmp") || lower.ends_with(".json");
}

inline bool isDumpFileName(std::string_view name) noexcept {
    return isSafeCrashFileName(name) && diagnostics::toLowerAscii(name).ends_with(".dmp");
}

inline bool isSummaryFileName(std::string_view name) noexcept {
    return isSafeCrashFileName(name) && diagnostics::toLowerAscii(name).ends_with(".json");
}

inline std::string stemOfCrashFile(std::string_view name) {
    const std::size_t dot = name.rfind('.');
    if (dot == std::string_view::npos) return std::string(name);
    return std::string(name.substr(0, dot));
}

inline std::string buildCrashSummaryJson(const CrashContext& ctx) {
    char codeHex[16]{};
    std::snprintf(codeHex, sizeof(codeHex), "0x%08X", static_cast<unsigned>(ctx.exceptionCode));
    char addrHex[24]{};
    std::snprintf(addrHex, sizeof(addrHex), "0x%016llX", static_cast<unsigned long long>(ctx.exceptionAddress));

    const std::string safeDumpName = isDumpFileName(ctx.dumpFileName) ? ctx.dumpFileName : std::string{};
    const std::string safeNote = diagnostics::redactSensitiveText(ctx.note, 256);
    const std::string utc = formatUtcIso8601(ctx.timestampEpoch);

    std::ostringstream os;
    os << "{\"schemaVersion\":1"
       << ",\"appVersion\":\"" << diagnostics::escapeJsonString(ctx.appVersion.empty() ? std::string_view("5.6.4") : std::string_view(ctx.appVersion)) << "\""
       << ",\"timestampEpoch\":" << ctx.timestampEpoch
       << ",\"timestampUtc\":\"" << diagnostics::escapeJsonString(utc) << "\""
       << ",\"processId\":" << ctx.processId
       << ",\"threadId\":" << ctx.threadId
       << ",\"exceptionCode\":\"" << codeHex << "\""
       << ",\"exceptionName\":\"" << exceptionCodeName(ctx.exceptionCode) << "\""
       << ",\"exceptionAddress\":\"" << addrHex << "\""
       << ",\"dumpFile\":";
    if (safeDumpName.empty()) {
        os << "null";
    } else {
        os << "\"" << diagnostics::escapeJsonString(safeDumpName) << "\"";
    }
    os << ",\"dumpBytes\":" << ctx.dumpBytes
       << ",\"dumpWritten\":" << (ctx.dumpWritten ? "true" : "false");
    if (!safeNote.empty()) {
        os << ",\"note\":\"" << diagnostics::escapeJsonString(safeNote) << "\"";
    }
    os << "}\n";
    return os.str();
}

// Pure C++23 rotation planner:
// - Keeps newest .dmp files up to policy.maxDumpFiles and within policy.maxTotalBytes.
// - Keeps paired .json summaries whose .dmp is kept (and bounded standalone summaries).
// - Returns list of filenames to delete so crashes/ never exhausts disk space.
inline std::vector<std::string> planCrashRotation(
    const std::vector<CrashFileEntry>& entries,
    RotationPolicy policy = {}) {
    std::vector<CrashFileEntry> dumps;
    std::vector<CrashFileEntry> summaries;
    for (const auto& e : entries) {
        if (!isSafeCrashFileName(e.fileName)) continue;
        if (e.isDump || isDumpFileName(e.fileName)) {
            dumps.push_back(e);
        } else if (e.isSummary || isSummaryFileName(e.fileName)) {
            summaries.push_back(e);
        }
    }

    auto newestFirst = [](const CrashFileEntry& a, const CrashFileEntry& b) {
        if (a.modifiedEpoch != b.modifiedEpoch) return a.modifiedEpoch > b.modifiedEpoch;
        return a.fileName > b.fileName;
    };
    std::sort(dumps.begin(), dumps.end(), newestFirst);
    std::sort(summaries.begin(), summaries.end(), newestFirst);

    std::unordered_set<std::string> keptDumpStems;
    std::vector<std::string> toDelete;
    std::size_t keptDumps = 0;
    std::uint64_t totalBytes = 0;

    for (const auto& d : dumps) {
        const bool withinCount = keptDumps < policy.maxDumpFiles;
        const bool withinBytes = (policy.maxTotalBytes == 0)
            ? false
            : (d.sizeBytes <= policy.maxTotalBytes && totalBytes <= (policy.maxTotalBytes - d.sizeBytes));
        if (withinCount && withinBytes) {
            ++keptDumps;
            totalBytes += d.sizeBytes;
            keptDumpStems.insert(diagnostics::toLowerAscii(stemOfCrashFile(d.fileName)));
        } else {
            toDelete.push_back(d.fileName);
        }
    }

    std::size_t keptStandaloneSummaries = 0;
    for (const auto& s : summaries) {
        const std::string stemLower = diagnostics::toLowerAscii(stemOfCrashFile(s.fileName));
        const bool paired = keptDumpStems.contains(stemLower);
        const bool withinBytes = (policy.maxTotalBytes == 0)
            ? false
            : (s.sizeBytes <= policy.maxTotalBytes && totalBytes <= (policy.maxTotalBytes - s.sizeBytes));
        if (paired && withinBytes) {
            totalBytes += s.sizeBytes;
        } else if (!paired && keptStandaloneSummaries < policy.maxDumpFiles && withinBytes) {
            ++keptStandaloneSummaries;
            totalBytes += s.sizeBytes;
        } else {
            toDelete.push_back(s.fileName);
        }
    }

    return toDelete;
}

inline std::int64_t fileTimeToEpochSeconds(std::filesystem::file_time_type ft) noexcept {
    try {
        const auto sysNow = std::chrono::system_clock::now();
        const auto fileNow = std::filesystem::file_time_type::clock::now();
        const auto sysTime = std::chrono::time_point_cast<std::chrono::seconds>(sysNow + (ft - fileNow));
        const auto secs = sysTime.time_since_epoch().count();
        return secs > 0 ? static_cast<std::int64_t>(secs) : 0;
    } catch (...) {
        return 0;
    }
}

inline std::vector<CrashFileEntry> listCrashDirectoryEntries(const std::filesystem::path& crashesDir) {
    std::vector<CrashFileEntry> out;
    if (crashesDir.empty()) return out;
    std::error_code ec;
    if (!std::filesystem::exists(crashesDir, ec) || ec || !std::filesystem::is_directory(crashesDir, ec) || ec) {
        return out;
    }
    for (const auto& entry : std::filesystem::directory_iterator(crashesDir, ec)) {
        if (ec) break;
        std::error_code itemEc;
        if (entry.is_symlink(itemEc) || itemEc) continue;
        if (!entry.is_regular_file(itemEc) || itemEc) continue;
        const std::string name = entry.path().filename().string();
        if (!isSafeCrashFileName(name)) continue;
        const auto sz = entry.file_size(itemEc);
        if (itemEc) continue;
        const auto mtime = entry.last_write_time(itemEc);
        const std::int64_t epoch = itemEc ? 0 : fileTimeToEpochSeconds(mtime);

        CrashFileEntry rec{};
        rec.fileName = name;
        rec.sizeBytes = static_cast<std::uint64_t>(sz);
        rec.modifiedEpoch = epoch;
        rec.isDump = isDumpFileName(name);
        rec.isSummary = isSummaryFileName(name);
        out.push_back(std::move(rec));
    }
    return out;
}

inline std::size_t rotateCrashDirectory(
    const std::filesystem::path& crashesDir,
    RotationPolicy policy = {}) {
    if (crashesDir.empty()) return 0;
    const auto entries = listCrashDirectoryEntries(crashesDir);
    const auto doomed = planCrashRotation(entries, policy);
    std::size_t deleted = 0;
    for (const auto& name : doomed) {
        if (!isSafeCrashFileName(name)) continue;
        std::error_code ec;
        if (std::filesystem::remove(crashesDir / name, ec) && !ec) {
            ++deleted;
        }
    }
    return deleted;
}

// Scans crashes/ honestly: returns count=0 and latestCrashEpoch=0 when no valid
// non-empty .dmp files exist (never fabricates crashes).
inline CrashDirectorySummary scanCrashDirectory(const std::filesystem::path& crashesDir) {
    CrashDirectorySummary summary{};
    const auto entries = listCrashDirectoryEntries(crashesDir);
    std::unordered_set<std::string> summaryFilesByLowerStem;
    std::vector<CrashFileEntry> dumps;

    for (const auto& e : entries) {
        if (e.isSummary && e.sizeBytes > 0) {
            summaryFilesByLowerStem.insert(diagnostics::toLowerAscii(stemOfCrashFile(e.fileName)));
        } else if (e.isDump && e.sizeBytes > 0) {
            dumps.push_back(e);
            ++summary.count;
            summary.totalBytes += e.sizeBytes;
        }
    }
    if (dumps.empty()) {
        return summary;
    }

    auto newest = std::max_element(dumps.begin(), dumps.end(), [](const CrashFileEntry& a, const CrashFileEntry& b) {
        if (a.modifiedEpoch != b.modifiedEpoch) return a.modifiedEpoch < b.modifiedEpoch;
        return a.fileName < b.fileName;
    });
    if (newest != dumps.end()) {
        summary.latestCrashEpoch = newest->modifiedEpoch;
        summary.latestDumpFile = newest->fileName;
        const std::string stem = stemOfCrashFile(newest->fileName);
        if (summaryFilesByLowerStem.contains(diagnostics::toLowerAscii(stem))) {
            summary.latestSummaryFile = stem + ".json";
        }
    }
    return summary;
}

} // namespace island::crash_dump_core
