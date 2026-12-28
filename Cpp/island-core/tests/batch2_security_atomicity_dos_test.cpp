#include "ai_hook_install.h"
#include "calendar_sync.h"
#include "module_inspect.h"
#include "pe_and_int_guard.h"
#include "pending_apply_security.h"
#include "wic_decode_guard.h"

#include <atomic>
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <limits>
#include <string>
#include <vector>

#define CHECK(cond)                                                                                \
    do {                                                                                           \
        if (!(cond)) {                                                                             \
            std::fprintf(stderr, "CHECK FAILED at %s:%d: %s\n", __FILE__, __LINE__, #cond);        \
            std::exit(1);                                                                          \
        }                                                                                          \
    } while (0)

namespace {

std::filesystem::path makeUniqueTempDir(const char* tag) {
    static std::atomic<int> seq{0};
    const auto base = std::filesystem::temp_directory_path() /
                      (std::string("dotisle_batch2_") + tag + "_" + std::to_string(++seq));
    std::error_code ec;
    std::filesystem::remove_all(base, ec);
    std::filesystem::create_directories(base, ec);
    CHECK(!ec);
    return base;
}

void writeBytes(const std::filesystem::path& p, const std::string& content) {
    std::error_code ec;
    std::filesystem::create_directories(p.parent_path(), ec);
    std::ofstream ofs(p, std::ios::binary | std::ios::trunc);
    CHECK(ofs.good());
    ofs.write(content.data(), static_cast<std::streamsize>(content.size()));
    ofs.flush();
    CHECK(ofs.good());
}

std::string readBytes(const std::filesystem::path& p) {
    std::ifstream ifs(p, std::ios::binary);
    CHECK(ifs.good());
    return std::string((std::istreambuf_iterator<char>(ifs)), std::istreambuf_iterator<char>());
}

size_t countFilesInDir(const std::filesystem::path& dir) {
    size_t n = 0;
    std::error_code ec;
    for (const auto& entry : std::filesystem::directory_iterator(dir, ec)) {
        (void)entry;
        ++n;
    }
    return n;
}

void testAiHookCorruptedJsonRejectedAndAtomicReplace() {
    using namespace island::ai_hook_install;
    const auto dir = makeUniqueTempDir("hook");

    // 1. 损坏 JSON 必须严格拒写并逐字节保留原文件
    const auto corruptedPath = dir / "corrupted.json";
    const std::string corruptedBytes = "{\"theme\": \"dark\", \"broken\": ";
    writeBytes(corruptedPath, corruptedBytes);
    const auto corruptedRes = installAgentHookConfig(corruptedPath, {"PreToolUse", "PermissionRequest"});
    CHECK(!corruptedRes.ok);
    CHECK(!corruptedRes.errorZh.empty());
    CHECK(readBytes(corruptedPath) == corruptedBytes);
    CHECK(countFilesInDir(dir) == 1u);

    // 2. 顶层非 JSON Object（数组）必须拒写并保留原文件
    const auto arrayPath = dir / "array.json";
    const std::string arrayBytes = "[1, 2, 3]";
    writeBytes(arrayPath, arrayBytes);
    const auto arrayRes = installAgentHookConfig(arrayPath, {"PreToolUse"});
    CHECK(!arrayRes.ok);
    CHECK(readBytes(arrayPath) == arrayBytes);

    // 3. 已有 hooks 字段类型冲突（字符串而非 Object）必须拒写并保留原文件
    const auto badHooksPath = dir / "bad_hooks.json";
    const std::string badHooksBytes = "{\"hooks\": \"invalid\"}";
    writeBytes(badHooksPath, badHooksBytes);
    const auto badHooksRes = installAgentHookConfig(badHooksPath, {"PreToolUse"});
    CHECK(!badHooksRes.ok);
    CHECK(readBytes(badHooksPath) == badHooksBytes);

    // 4. 已有有效配置 + 旧版 `-m 5` 条目：保留其他配置，自动升级为 `--connect-timeout 5 -m 310`，且无残留临时文件
    const auto validDir = dir / "valid";
    const auto validPath = validDir / "settings.json";
    const std::string existingJson = R"({
  "theme": "dark",
  "customFlag": true,
  "hooks": {
    "PreToolUse": [
      {
        "matcher": "*",
        "hooks": [
          {
            "type": "command",
            "command": "curl -sS -m 5 -X POST -H \"Content-Type: application/json\" --data-binary @- http://127.0.0.1:19876/hook"
          }
        ]
      },
      {
        "matcher": "Bash",
        "hooks": [
          {
            "type": "command",
            "command": "echo user-hook"
          }
        ]
      }
    ]
  }
})";
    writeBytes(validPath, existingJson);
    const auto okRes = installAgentHookConfig(validPath, {"PreToolUse", "PermissionRequest", "Stop"});
    CHECK(okRes.ok);
    CHECK(okRes.modified);
    CHECK(countFilesInDir(validDir) == 1u); // 无残留 .tmp 临时文件

    const std::string updated = readBytes(validPath);
    CHECK(updated.find(" -m 5 ") == std::string::npos);
    CHECK(updated.find("--connect-timeout 5 -m 310") != std::string::npos);
    CHECK(updated.find("\"theme\": \"dark\"") != std::string::npos);
    CHECK(updated.find("echo user-hook") != std::string::npos);
    CHECK(updated.find("PermissionRequest") != std::string::npos);
    CHECK(updated.find("Stop") != std::string::npos);

    // 5. 二次调用幂等
    const auto idempotentRes = installAgentHookConfig(validPath, {"PreToolUse", "PermissionRequest", "Stop"});
    CHECK(idempotentRes.ok);
    CHECK(!idempotentRes.modified);
    CHECK(countFilesInDir(validDir) == 1u);

    std::error_code ec;
    std::filesystem::remove_all(dir, ec);
}

void testModuleInspectPathAndTrustBoundary() {
    using namespace island::module_mgmt;
    const std::vector<std::string> roots = {
        R"(C:\Program Files\DotIsle)",
        R"(C:\Users\Alice\AppData\Local\DotIsle\Cache\ModuleStage)",
    };

    // 阻断 UNC / 设备前缀 / NT 命名空间 / ADS / 目录穿越 / 尾随点空格 / 非 DLL
    for (const char* badPath : {
             "",
             R"(\\attacker\share\dotisle_focus.dll)",
             "//attacker/share/dotisle_focus.dll",
             R"(\/attacker\share\dotisle_focus.dll)",
             R"(/\attacker/share/dotisle_focus.dll)",
             R"(\\?\UNC\attacker\share\dotisle_focus.dll)",
             R"(\\?\C:\Program Files\DotIsle\dotisle_focus.dll)",
             R"(\\.\C:\Program Files\DotIsle\dotisle_focus.dll)",
             R"(\??\C:\Program Files\DotIsle\dotisle_focus.dll)",
             R"(C:\Program Files\DotIsle\dotisle_focus.dll:ads)",
             R"(C:\Program Files\DotIsle\dotisle_focus.dll:$DATA)",
             R"(C:dotisle_focus.dll)",
             R"(C:\Program Files\DotIsle\..\evil.dll)",
             R"(C:\Program Files\DotIsle\dotisle_focus.dll.)",
             R"(C:\Program Files\DotIsle\dotisle_focus.dll )",
             R"(C:\Program Files\DotIsle\dotisle_focus.exe)",
         }) {
        std::string err;
        CHECK(!validateModuleDllPathString(badPath, &err));
        CHECK(!err.empty());
        // 即便声称已签名也必须无条件拒绝非法路径
        CHECK(!evaluateModuleLoadPolicy(badPath, true, roots, true, &err));
    }

    // 未验签且不在受控目录白名单内的 DLL 必须拒绝
    {
        std::string err;
        CHECK(!evaluateModuleLoadPolicy(R"(C:\Users\Alice\Downloads\untrusted.dll)", false, roots, true, &err));
        CHECK(!err.empty());
    }

    // 未验签但严格位于受控目录白名单内：allowUnsignedInControlledRoots=true 时放行，false 时拒绝
    {
        std::string err;
        CHECK(evaluateModuleLoadPolicy(R"(C:\Program Files\DotIsle\dotisle_focus.dll)", false, roots, true, &err));
        CHECK(!evaluateModuleLoadPolicy(R"(C:\Program Files\DotIsle\dotisle_focus.dll)", false, roots, false, &err));
    }

    // 已通过 Authenticode 验签且路径合法的本地 DLL 放行
    {
        std::string err;
        CHECK(evaluateModuleLoadPolicy(R"(D:\SignedModules\dotisle_focus.dll)", true, roots, true, &err));
    }
}

void testWicWallpaperDecodeBoundsAndOverflow() {
    using namespace island::wic_guard;

    // 畸形超大 / 零尺寸 / 溢出尺寸全部拒绝
    CHECK(!computeCheckedBgraBufferLayout(0u, 1080u).has_value());
    CHECK(!computeCheckedBgraBufferLayout(1920u, 0u).has_value());
    CHECK(!computeCheckedBgraBufferLayout(65535u, 65535u).has_value());
    CHECK(!computeCheckedBgraBufferLayout(kMaxWallpaperDimension + 1u, 1u).has_value());
    CHECK(!computeCheckedBgraBufferLayout(1u, kMaxWallpaperDimension + 1u).has_value());
    CHECK(!computeCheckedBgraBufferLayout(8193u, 8193u).has_value()); // > 67,108,864 pixels

    // 即使放开 maxDimension，stride = width * 4 的 32 位回绕与 INT32_MAX 越界也必须被拦截
    CHECK(!computeCheckedBgraBufferLayout(0x40000001u, 1u, UINT64_MAX, 0u, UINT64_MAX).has_value());
    CHECK(!computeCheckedBgraBufferLayout(0x80000000u, 1u, UINT64_MAX, 0u, UINT64_MAX).has_value());
    // stride * height 超过 UINT32_MAX（CopyPixels cbBufferSize 为 32 位 UINT）必须拦截
    CHECK(!computeCheckedBgraBufferLayout(32768u, 32768u, UINT64_MAX, 0u, UINT64_MAX).has_value());

    // 正常 1080p / 4K / 8K 壁纸尺寸放行且字节数精确
    const auto fhd = computeCheckedBgraBufferLayout(1920u, 1080u);
    CHECK(fhd.has_value());
    CHECK(fhd->stride == 1920u * 4u);
    CHECK(fhd->bufferBytes == 1920u * 1080u * 4u);

    const auto uhd8k = computeCheckedBgraBufferLayout(8192u, 8192u);
    CHECK(uhd8k.has_value());
    CHECK(uhd8k->stride == 8192u * 4u);
    CHECK(uhd8k->bufferBytes == 8192u * 8192u * 4u);
}

void testPeUint32WraparoundAndSigned64Overflow() {
    using namespace island::pe_int_guard;

    // PE e_lfanew uint32_t 加法回绕（0xFFFFFFF0u + 26u 在 32 位下回绕为 10u <= 4096）
    CHECK(!isValidPeHeaderOffset(0xFFFFFFF0u, 4096u));
    CHECK(!isValidPeHeaderOffset(0xFFFFFFFFu, 4096u));
    CHECK(!isValidPeHeaderOffset(0x20u, 4096u));
    CHECK(!isValidPeHeaderOffset(4080u, 4096u));
    CHECK(isValidPeHeaderOffset(0x80u, 4096u));

    // PE 节表项偏移回绕
    CHECK(!checkedPeSectionEntryOffset(0xFFFFFFF0u, 240u, 0u, 4096u).has_value());
    CHECK(!checkedPeSectionEntryOffset(0x80u, 0xFFFFu, 100u, 4096u).has_value());
    const auto sec0 = checkedPeSectionEntryOffset(0x80u, 240u, 0u, 4096u);
    CHECK(sec0.has_value() && *sec0 == 0x80u + 24u + 240u);

    // PE 节区间 32/64 位回绕（s.rva + s.virtualSize 与 s.raw + s.rawSize，直接传入 size_t/uint64_t 零缩窄）
    CHECK(!isValidPeSectionBounds(0xFFFFF000u, 0x2000u, 0x200u, 0x200u, 0x100000u, 0x100000u));
    CHECK(!isValidPeSectionBounds(0x1000u, 0x1000u, 0xFFFFF000u, 0x2000u, 0x100000u, 0x100000u));
    CHECK(!isValidPeSectionBounds(std::numeric_limits<uint64_t>::max() - 0x10u, 0x20u, 0x200u, 0x200u, 0x100000u, 0x100000u));
    CHECK(!isValidPeSectionBounds(0x1000u, 0x1000u, std::numeric_limits<uint64_t>::max() - 0x10u, 0x20u, 0x100000u, 0x100000u));
    CHECK(isValidPeSectionBounds(size_t{0x1000u}, size_t{0x2000u}, size_t{0x400u}, size_t{0x1000u}, size_t{0x10000u}, size_t{0x10000u}));

    // PE 节重叠判断防 32/64 位回绕
    CHECK(peSectionsOverlap(0xFFFFF000u, 0x2000u, 0xFFFFF800u, 0x1000u));
    CHECK(peSectionsOverlap(std::numeric_limits<uint64_t>::max() - 0x10u, 0x20u, std::numeric_limits<uint64_t>::max() - 0x8u, 0x20u));
    CHECK(!peSectionsOverlap(size_t{0x1000u}, size_t{0x1000u}, size_t{0x2000u}, size_t{0x1000u}));

    // 有符号 64 位算术溢出边界（在 UBSan 下零未定义行为）
    constexpr int64_t kMaxI64 = std::numeric_limits<int64_t>::max();
    constexpr int64_t kMinI64 = std::numeric_limits<int64_t>::min();
    CHECK(!checkedAddI64(kMaxI64, 1).has_value());
    CHECK(!checkedAddI64(kMaxI64, 8).has_value());
    CHECK(!checkedAddI64(kMinI64, -1).has_value());
    CHECK(!checkedSubI64(kMinI64, 8).has_value());
    CHECK(!checkedSubI64(0, kMinI64).has_value()); // 避免 -INT64_MIN 溢出 UB
    CHECK(checkedSubI64(-1, kMinI64).value() == kMaxI64);
    CHECK(checkedSubI64(kMinI64, kMinI64).value() == 0);
    CHECK(checkedAddI64(100, -40).value() == 60);

    // addU64SignedOffset 无符号补码模 2^64 语义，极值边界无 UB
    CHECK(addU64SignedOffset(std::numeric_limits<uint64_t>::max(), 1) == 0ULL);
    CHECK(addU64SignedOffset(0x7FFFFFFFFFFFFFFFULL, 16) == 0x800000000000000FULL);
    CHECK(addU64SignedOffset(0x1000ULL, -32) == 0xFE0ULL);
}

void testMaliciousRruleDosProtection() {
    using namespace island::calendar;

    // 构造恶意超长重复 BYDAY + 12 个月 + 跨越百年窗口的 YEARLY RRULE
    std::string hugeByDay;
    for (int i = 0; i < 300; ++i) {
        if (i > 0) hugeByDay.push_back(',');
        hugeByDay += "MO,TU,WE,TH,FR,SA,SU";
    }
    const std::string dosIcs =
        "BEGIN:VCALENDAR\r\n"
        "VERSION:2.0\r\n"
        "BEGIN:VEVENT\r\n"
        "UID:dos-yearly-1\r\n"
        "DTSTART:19750101T090000Z\r\n"
        "DTEND:19750101T100000Z\r\n"
        "SUMMARY:Malicious Yearly\r\n"
        "RRULE:FREQ=YEARLY;BYMONTH=1,2,3,4,5,6,7,8,9,10,11,12;BYDAY=" + hugeByDay + "\r\n"
        "END:VEVENT\r\n"
        "BEGIN:VEVENT\r\n"
        "UID:dos-impossible-feb31\r\n"
        "DTSTART:19800131T090000Z\r\n"
        "DTEND:19800131T100000Z\r\n"
        "SUMMARY:Impossible Feb 31\r\n"
        "RRULE:FREQ=MONTHLY;BYMONTH=2;BYMONTHDAY=31\r\n"
        "END:VEVENT\r\n"
        "END:VCALENDAR\r\n";

    const int64_t winStart = 1700000000LL;          // 2023-11-14
    const int64_t winEnd = winStart + 365LL * 86400 * 50; // 50 年超大窗口
    const auto t0 = std::chrono::steady_clock::now();
    const auto events = parseIcsEvents(dosIcs, "dos-src", "DoS Test", winStart, winEnd);
    const auto elapsedMs = std::chrono::duration_cast<std::chrono::milliseconds>(
                               std::chrono::steady_clock::now() - t0)
                               .count();
    (void)events;
    // 在 ASan+UBSan 下也必须在极短时间内受预算保护安全退出（< 2000ms）
    CHECK(elapsedMs < 2000);

    // 正向回归：正常 MONTHLY 规则仍按预期展开
    const std::string normalIcs =
        "BEGIN:VCALENDAR\r\n"
        "VERSION:2.0\r\n"
        "BEGIN:VEVENT\r\n"
        "UID:normal-monthly-1\r\n"
        "DTSTART:20260115T100000Z\r\n"
        "DTEND:20260115T110000Z\r\n"
        "SUMMARY:Monthly Sync\r\n"
        "RRULE:FREQ=MONTHLY;COUNT=3\r\n"
        "END:VEVENT\r\n"
        "END:VCALENDAR\r\n";
    const auto normalEvents = parseIcsEvents(normalIcs, "ok-src", "Normal", 1767225600LL, 1798761600LL);
    CHECK(normalEvents.size() == 3u);
}

void testPendingApplyPathTraversalBlocked() {
    using namespace island::pending_apply_security;
    const std::string dataDir = R"(C:\Users\Alice\AppData\Local\DotIsle)";
    const std::string appDir = R"(C:\Program Files\DotIsle)";

    // 合法升级路径放行
    CHECK(validatePendingApplyPaths(
              dataDir,
              appDir,
              R"(C:\Users\Alice\AppData\Local\DotIsle\Cache\ModuleStage\focus\dotisle_focus.dll)",
              R"(C:\Program Files\DotIsle\dotisle_focus.dll)",
              R"(C:\Program Files\DotIsle\LyricIsland.exe)",
              appDir)
              .ok);

    // 合法回滚路径放行
    CHECK(validatePendingApplyPaths(
              dataDir,
              appDir,
              R"(C:\Users\Alice\AppData\Local\DotIsle\Cache\ModuleBackups\focus\previous.dll)",
              R"(C:\Program Files\DotIsle\dotisle_focus.dll)",
              R"(C:\Program Files\DotIsle\LyricIsland.exe)",
              "")
              .ok);

    // 绝对路径逃逸到系统目录 -> 拦截
    CHECK(!validatePendingApplyPaths(
               dataDir,
               appDir,
               R"(C:\Users\Alice\AppData\Local\DotIsle\Cache\ModuleStage\focus\dotisle_focus.dll)",
               R"(C:\Windows\System32\evil.dll)",
               R"(C:\Program Files\DotIsle\LyricIsland.exe)",
               appDir)
               .ok);

    // 目录穿越 `..` -> 拦截
    CHECK(!validatePendingApplyPaths(
               dataDir,
               appDir,
               R"(C:\Users\Alice\AppData\Local\DotIsle\Cache\ModuleStage\..\..\evil.dll)",
               R"(C:\Program Files\DotIsle\dotisle_focus.dll)",
               R"(C:\Program Files\DotIsle\LyricIsland.exe)",
               appDir)
               .ok);
    CHECK(!validatePendingApplyPaths(
               dataDir,
               appDir,
               R"(C:\Users\Alice\AppData\Local\DotIsle\Cache\ModuleStage\focus\dotisle_focus.dll)",
               R"(C:\Program Files\DotIsle\..\Windows\evil.dll)",
               R"(C:\Program Files\DotIsle\LyricIsland.exe)",
               appDir)
               .ok);

    // UNC 路径 -> 拦截
    CHECK(!validatePendingApplyPaths(
               dataDir,
               appDir,
               R"(\\attacker\share\evil.dll)",
               R"(C:\Program Files\DotIsle\dotisle_focus.dll)",
               R"(C:\Program Files\DotIsle\LyricIsland.exe)",
               appDir)
               .ok);

    // NTFS ADS -> 拦截
    CHECK(!validatePendingApplyPaths(
               dataDir,
               appDir,
               R"(C:\Users\Alice\AppData\Local\DotIsle\Cache\ModuleStage\focus\dotisle_focus.dll)",
               R"(C:\Program Files\DotIsle\dotisle_focus.dll:ads)",
               R"(C:\Program Files\DotIsle\LyricIsland.exe)",
               appDir)
               .ok);

    // exe 劫持至系统二进制或越出 appDir -> 拦截
    CHECK(!validatePendingApplyPaths(
               dataDir,
               appDir,
               R"(C:\Users\Alice\AppData\Local\DotIsle\Cache\ModuleStage\focus\dotisle_focus.dll)",
               R"(C:\Program Files\DotIsle\dotisle_focus.dll)",
               R"(C:\Windows\System32\cmd.exe)",
               appDir)
               .ok);

    // cwd 越出受控目录 -> 拦截
    CHECK(!validatePendingApplyPaths(
               dataDir,
               appDir,
               R"(C:\Users\Alice\AppData\Local\DotIsle\Cache\ModuleStage\focus\dotisle_focus.dll)",
               R"(C:\Program Files\DotIsle\dotisle_focus.dll)",
               R"(C:\Program Files\DotIsle\LyricIsland.exe)",
               R"(C:\Windows\System32)")
               .ok);
}

} // namespace

int main() {
    testAiHookCorruptedJsonRejectedAndAtomicReplace();
    testModuleInspectPathAndTrustBoundary();
    testWicWallpaperDecodeBoundsAndOverflow();
    testPeUint32WraparoundAndSigned64Overflow();
    testMaliciousRruleDosProtection();
    testPendingApplyPathTraversalBlocked();
    std::printf("batch2_security_atomicity_dos_test: ALL PASSED\n");
    return 0;
}
