#include "crash_dump_and_log_core.h"

#include <atomic>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <string>
#include <thread>
#include <vector>

using namespace island::crash_diag;

namespace {

int g_passed = 0;
int g_failures = 0;

void check(bool cond, const char* msg) {
    if (cond) {
        ++g_passed;
    } else {
        ++g_failures;
        std::fprintf(stderr, "[FAIL] %s\n", msg);
    }
}

void testRollingFileLoggerRedactionAndRotation() {
    const auto dir = std::filesystem::temp_directory_path() / "dotisle_crash_log_test";
    std::error_code ec;
    std::filesystem::remove_all(dir, ec);

    const auto logPath = dir / "Logs" / "runtime.log";
    RuntimeLogConfig cfg{};
    cfg.maxFileBytes = 4096; // 最小轮转阈值 4 KiB
    cfg.maxBackups = 2;
    RollingFileLogger logger(logPath, cfg);

    // 1. 写入包含敏感凭证与用户路径的日志，验证强制脱敏
    check(logger.append("ERROR", "ipc",
                        "pipe failed token=super_secret_xyz123 path=C:\\Users\\AlicePrivate\\DotIsle\\settings.json\nline2",
                        1760000000LL),
          "append must succeed");
    {
        std::ifstream in(logPath, std::ios::binary);
        std::string content((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
        check(content.find("super_secret_xyz123") == std::string::npos, "log file must redact token");
        check(content.find("AlicePrivate") == std::string::npos, "log file must redact Windows username");
        check(content.find("[ERROR] [ipc]") != std::string::npos, "log file must contain level and tag");
        check(content.find("line2") != std::string::npos, "multiline payload flattened onto single line");
    }

    // 2. 持续写入超过 3 倍上限，验证自动轮转且保留不超过 maxBackups=2 份历史
    const std::string chunk(300, 'X');
    for (int i = 0; i < 45; ++i) {
        check(logger.append("INFO", "runtime", "entry-" + std::to_string(i) + "-" + chunk, 1760000001LL + i),
              "rolling append must succeed");
    }
    auto p1 = logPath;
    p1 += ".1";
    auto p2 = logPath;
    p2 += ".2";
    auto p3 = logPath;
    p3 += ".3";
    check(std::filesystem::is_regular_file(logPath, ec), "active runtime.log exists after rotation");
    check(std::filesystem::is_regular_file(p1, ec), "runtime.log.1 exists after rotation");
    check(std::filesystem::is_regular_file(p2, ec), "runtime.log.2 exists after rotation");
    check(!std::filesystem::exists(p3, ec), "runtime.log.3 must not exceed maxBackups=2");
    check(std::filesystem::file_size(logPath, ec) <= 4096, "active runtime.log stays within maxFileBytes");

    std::filesystem::remove_all(dir, ec);
}

void testCrashDumpNamingAndPruning() {
    const std::string name = buildCrashDumpFileName(4242u, 0xC0000005u, 1760000000LL);
    check(name == "dotisle-crash-20251009-085320-pid4242-0xC0000005.dmp",
          "crash dump filename format matches UTC + PID + hex exception code");

    const std::string summary = formatCrashSummaryLine(
        4242u, 0xC0000005u, 0x7FF612340000ULL,
        "C:\\Users\\BobPrivate\\AppData\\Roaming\\DotIsle\\CrashDumps\\test.dmp", true, 0u);
    check(summary.find("BobPrivate") == std::string::npos, "crash summary must redact user profile path");
    check(summary.find("code=0xC0000005") != std::string::npos, "crash summary must include exception code");
    check(summary.find("dumpWritten=true") != std::string::npos, "crash summary must include dumpWritten=true");

    const auto dir = std::filesystem::temp_directory_path() / "dotisle_crash_prune_test";
    std::error_code ec;
    std::filesystem::remove_all(dir, ec);
    std::filesystem::create_directories(dir, ec);

    // 写入 5 个 .dmp 与 1 个非 .dmp 文件
    for (int i = 1; i <= 5; ++i) {
        std::ofstream f(dir / ("dotisle-crash-20251009-00000" + std::to_string(i) + ".dmp"), std::ios::binary);
        f << "MDMP";
    }
    {
        std::ofstream keepNote(dir / "keep.txt", std::ios::binary);
        keepNote << "hello";
    }
    const std::size_t removed = pruneOldCrashDumps(dir, 3);
    check(removed == 2, "pruneOldCrashDumps must remove 2 oldest .dmp files when maxKeep=3");
    check(std::filesystem::exists(dir / "keep.txt", ec), "non-.dmp files must not be deleted");

    std::size_t remainingDumps = 0;
    for (const auto& entry : std::filesystem::directory_iterator(dir, ec)) {
        if (entry.path().extension() == ".dmp") ++remainingDumps;
    }
    check(remainingDumps == 3, "exactly 3 .dmp files must remain after pruning");

    std::filesystem::remove_all(dir, ec);
}

void testSymlinkRejectionAndSafety() {
    const auto dir = std::filesystem::temp_directory_path() / "dotisle_crash_symlink_test";
    std::error_code ec;
    std::filesystem::remove_all(dir, ec);
    std::filesystem::create_directories(dir / "real_target_dir", ec);
    {
        std::ofstream targetFile(dir / "real_secret.txt", std::ios::binary);
        targetFile << "ORIGINAL_PROTECTED_CONTENT";
    }

    // 1. 日志父目录为符号链接 -> 必须拒绝写入
    const auto symLogsDir = dir / "sym_logs";
    std::filesystem::create_directory_symlink(dir / "real_target_dir", symLogsDir, ec);
    const bool canCreateSymlinks = !ec;
#ifndef _WIN32
    check(canCreateSymlinks, "Linux environment must support creating symlinks for security tests");
#endif
    if (canCreateSymlinks) {
        RollingFileLogger dirSymLogger(symLogsDir / "runtime.log");
        check(!dirSymLogger.append("INFO", "sec", "should be rejected", 1760000010LL),
              "append must reject symlink parent directory");

        // 2. 目标 runtime.log 为符号链接 -> 必须拒绝写入且目标文件内容不变
        const auto normalLogsDir = dir / "Logs";
        std::filesystem::create_directories(normalLogsDir, ec);
        const auto symLogFile = normalLogsDir / "runtime.log";
        std::filesystem::create_symlink(dir / "real_secret.txt", symLogFile, ec);
        check(!ec, "create_symlink for runtime.log must succeed");
        RollingFileLogger fileSymLogger(symLogFile);
        check(!fileSymLogger.append("ERROR", "sec", "must not overwrite symlink target", 1760000011LL),
              "append must reject symlink runtime.log");
        {
            std::ifstream in(dir / "real_secret.txt", std::ios::binary);
            std::string body((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
            check(body == "ORIGINAL_PROTECTED_CONTENT", "symlink target file must remain untouched");
        }

        // 3. CrashDumps 目录为符号链接 -> pruneOldCrashDumps 拒绝操作且不删文件
        const auto realDumpsDir = dir / "real_dumps";
        std::filesystem::create_directories(realDumpsDir, ec);
        for (int i = 1; i <= 4; ++i) {
            std::ofstream f(realDumpsDir / ("d" + std::to_string(i) + ".dmp"), std::ios::binary);
            f << "MDMP";
        }
        const auto symCrashDir = dir / "CrashDumpsSym";
        std::filesystem::create_directory_symlink(realDumpsDir, symCrashDir, ec);
        check(!ec, "create_directory_symlink for CrashDumps must succeed");
        check(pruneOldCrashDumps(symCrashDir, 1) == 0, "pruneOldCrashDumps must reject symlink directory");
        std::size_t stillPresent = 0;
        for (const auto& entry : std::filesystem::directory_iterator(realDumpsDir, ec)) {
            if (entry.path().extension() == ".dmp") ++stillPresent;
        }
        check(stillPresent == 4, "files behind symlink CrashDumps dir must remain untouched");

        // 4. CrashDumps 中单个 .dmp 为符号链接 -> 跳过不删除
        const auto mixedDir = dir / "MixedDumps";
        std::filesystem::create_directories(mixedDir, ec);
        for (int i = 1; i <= 3; ++i) {
            std::ofstream f(mixedDir / ("real-" + std::to_string(i) + ".dmp"), std::ios::binary);
            f << "MDMP";
        }
        const auto symDump = mixedDir / "zz-symlink.dmp";
        std::filesystem::create_symlink(dir / "real_secret.txt", symDump, ec);
        check(!ec, "create_symlink for .dmp file must succeed");
        const std::size_t pruned = pruneOldCrashDumps(mixedDir, 1);
        check(pruned == 2, "pruneOldCrashDumps must only prune regular .dmp files");
        check(std::filesystem::is_symlink(symDump, ec), "symlink .dmp entry must not be deleted");
        check(std::filesystem::exists(dir / "real_secret.txt", ec), "target of symlink .dmp must remain intact");
    }

    std::filesystem::remove_all(dir, ec);
}

void testConcurrentAppendAndBoundaryClamping() {
    const auto dir = std::filesystem::temp_directory_path() / "dotisle_crash_concurrent_test";
    std::error_code ec;
    std::filesystem::remove_all(dir, ec);

    // 1. 边界钳位：maxFileBytes < 4096 钳位至 4096，maxBackups = 0 钳位至 1，maxMessageBytes < 64 钳位至 64
    RuntimeLogConfig tinyCfg{};
    tinyCfg.maxFileBytes = 128;
    tinyCfg.maxBackups = 0;
    tinyCfg.maxMessageBytes = 16;
    const auto logPath = dir / "Logs" / "runtime.log";
    RollingFileLogger logger(logPath, tinyCfg);

    std::atomic<int> failures{0};
    std::vector<std::thread> threads;
    for (int t = 0; t < 4; ++t) {
        threads.emplace_back([&, t]() {
            const std::string payload(200, static_cast<char>('A' + t));
            for (int i = 0; i < 30; ++i) {
                if (!logger.append("INFO", "worker-" + std::to_string(t),
                                   "msg-" + std::to_string(i) + "-" + payload,
                                   1760000100LL + i)) {
                    failures.fetch_add(1, std::memory_order_relaxed);
                }
            }
        });
    }
    for (auto& th : threads) th.join();

    check(failures.load() == 0, "concurrent RollingFileLogger::append must all succeed");
    check(std::filesystem::is_regular_file(logPath, ec), "active runtime.log exists after concurrent writes");
    check(std::filesystem::file_size(logPath, ec) <= 4096, "active runtime.log respects clamped 4096-byte maxFileBytes");
    auto p1 = logPath;
    p1 += ".1";
    auto p2 = logPath;
    p2 += ".2";
    check(std::filesystem::is_regular_file(p1, ec), "runtime.log.1 exists with maxBackups clamped to 1");
    check(!std::filesystem::exists(p2, ec), "runtime.log.2 must not exist when maxBackups clamped to 1");

    // 2. epochSec <= 0（0 与负数）返回当前 UTC 合法时间戳
    const std::string isoZero = formatUtcIso8601(0);
    const std::string isoNeg = formatUtcIso8601(-42);
    const std::string compactZero = formatUtcCompact(0);
    const std::string compactNeg = formatUtcCompact(-42);
    check(isoZero.size() == 20 && isoZero.back() == 'Z', "formatUtcIso8601(0) returns valid UTC ISO8601");
    check(isoNeg.size() == 20 && isoNeg.back() == 'Z', "formatUtcIso8601(-42) returns valid UTC ISO8601");
    check(compactZero.size() == 15 && compactZero[8] == '-', "formatUtcCompact(0) returns valid compact UTC");
    check(compactNeg.size() == 15 && compactNeg[8] == '-', "formatUtcCompact(-42) returns valid compact UTC");

    // 3. pruneOldCrashDumps maxKeep=0 钳位为 1，maxKeep=64 钳位为 32
    const auto pruneDir = dir / "PruneBounds";
    std::filesystem::create_directories(pruneDir, ec);
    for (int i = 1; i <= 35; ++i) {
        char fname[64]{};
        std::snprintf(fname, sizeof(fname), "dotisle-crash-20251009-%06d.dmp", i);
        std::ofstream f(pruneDir / fname, std::ios::binary);
        f << "MDMP";
    }
    check(pruneOldCrashDumps(pruneDir, 64) == 3, "maxKeep > 32 clamps to 32 (removes 3 of 35)");
    check(pruneOldCrashDumps(pruneDir, 0) == 31, "maxKeep == 0 clamps to 1 (leaves 1 of 32)");

    // 4. 零堆分配无锁崩溃路径与摘要格式化核心
    const UtcTimestampParts utc{2026, 4, 10, 12, 34, 56};
    char dumpName[128]{};
    const std::size_t nameLen = formatCrashDumpFileNameNoAlloc(dumpName, sizeof(dumpName), utc, 8888u, 0xC00000FDu);
    check(nameLen > 0 && std::string_view(dumpName) == "dotisle-crash-20260410-123456-pid8888-0xC00000FD.dmp",
          "formatCrashDumpFileNameNoAlloc matches expected format");

    wchar_t widePath[256]{};
    const std::size_t wLen = formatWideCrashDumpPathNoAlloc(widePath, 256, L"C:\\DotIsle\\CrashDumps", dumpName);
    check(wLen > 0 && std::wstring_view(widePath) == L"C:\\DotIsle\\CrashDumps\\dotisle-crash-20260410-123456-pid8888-0xC00000FD.dmp",
          "formatWideCrashDumpPathNoAlloc joins dir and filename cleanly");
    check(formatWideCrashDumpPathNoAlloc(widePath, 16, L"C:\\DotIsle\\CrashDumps", dumpName) == 0,
          "formatWideCrashDumpPathNoAlloc rejects undersized buffer");
    check(formatWideCrashDumpPathNoAlloc(widePath, 256, L"C:\\DotIsle\\CrashDumps", "../evil.dmp") == 0,
          "formatWideCrashDumpPathNoAlloc rejects path traversal separators");

    char summaryBuf[512]{};
    const std::size_t sumLen = formatCrashSummaryLineNoAlloc(
        summaryBuf, sizeof(summaryBuf), utc, 8888u, 0xC00000FDu, 0x7FF600001234ULL, dumpName, true, 0u);
    const std::string_view sumSv(summaryBuf, sumLen);
    check(sumSv.find("[2026-04-10T12:34:56Z] [FATAL] [crash]") == 0 &&
              sumSv.find("code=0xC00000FD") != std::string_view::npos &&
              sumSv.find("dumpWritten=true") != std::string_view::npos &&
              sumSv.back() == '\n',
          "formatCrashSummaryLineNoAlloc produces complete lock-free log line");

    std::filesystem::remove_all(dir, ec);
}

} // namespace

int main() {
    testRollingFileLoggerRedactionAndRotation();
    testCrashDumpNamingAndPruning();
    testSymlinkRejectionAndSafety();
    testConcurrentAppendAndBoundaryClamping();
    if (g_failures != 0) {
        std::fprintf(stderr, "crash_dump_and_log_test: FAILED (%d failures, %d passed)\n", g_failures, g_passed);
        return 1;
    }
    std::printf("crash_dump_and_log_test: ALL %d CHECKS PASSED\n", g_passed);
    return 0;
}
