#include "crash_dump_and_log_core.h"

#include <cstdio>
#include <filesystem>
#include <fstream>
#include <string>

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

} // namespace

int main() {
    testRollingFileLoggerRedactionAndRotation();
    testCrashDumpNamingAndPruning();
    if (g_failures != 0) {
        std::fprintf(stderr, "crash_dump_and_log_test: FAILED (%d failures, %d passed)\n", g_failures, g_passed);
        return 1;
    }
    std::printf("crash_dump_and_log_test: ALL %d CHECKS PASSED\n", g_passed);
    return 0;
}
