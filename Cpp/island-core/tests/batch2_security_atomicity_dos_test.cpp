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
    const std::string kOfficialThumb =
        "0123456789abcdef0123456789abcdef0123456789abcdef0123456789abcdef";
    const std::string kThirdPartyThumb =
        "fedcba9876543210fedcba9876543210fedcba9876543210fedcba9876543210";
    const std::string kRootThumb =
        "aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa";

    ModuleTrustPolicy basePolicy{};
    basePolicy.controlledRoots = {
        R"(C:\Program Files\DotIsle)",
        R"(C:\Users\Alice\AppData\Local\DotIsle\Cache\ModuleStage)",
    };
    basePolicy.allowedThumbprints = {kOfficialThumb};
    basePolicy.allowUnsignedInControlledRoots = true;

    ModuleAuthenticodeInfo officialSig{};
    officialSig.signatureValid = true;
    officialSig.revocationChecked = true;
    officialSig.hasCodeSigningEku = true;
    officialSig.leafSha256 = kOfficialThumb;
    officialSig.chainSha256 = {kOfficialThumb, kRootThumb};
    officialSig.subjectName = "DotIsle Official";
    officialSig.organizationName = "DotIsle";

    ModuleAuthenticodeInfo unsignedSig{};

    // 1. 阻断 UNC / 设备前缀 / NT 命名空间 / ADS / 目录穿越 / 尾随点空格 / 非 DLL（即便声称官方签名也必须无条件拒绝）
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
        CHECK(!evaluateModuleLoadPolicy(badPath, officialSig, basePolicy, &err));
    }

    // 2. 未验签且不在受控目录白名单内的 DLL 必须拒绝
    {
        std::string err;
        CHECK(!evaluateModuleLoadPolicy(R"(C:\Users\Alice\Downloads\untrusted.dll)", unsignedSig, basePolicy, &err));
        CHECK(!err.empty());
    }

    // 3. 第三方有效签名（完整链 + EKU + 吊销通过，但指纹不在官方白名单内）-> 必须拒绝！
    {
        ModuleAuthenticodeInfo thirdPartySig = officialSig;
        thirdPartySig.leafSha256 = kThirdPartyThumb;
        thirdPartySig.chainSha256 = {kThirdPartyThumb, kRootThumb};
        thirdPartySig.subjectName = "Microsoft Windows";
        thirdPartySig.organizationName = "Microsoft Corporation";
        std::string err;
        CHECK(!evaluateModuleLoadPolicy(R"(D:\External\third_party_signed.dll)", thirdPartySig, basePolicy, &err));
        CHECK(!err.empty());
    }

    // 4. 缺失 Code Signing EKU -> 必须拒绝
    {
        ModuleAuthenticodeInfo noEku = officialSig;
        noEku.hasCodeSigningEku = false;
        std::string err;
        CHECK(!evaluateModuleLoadPolicy(R"(D:\External\no_eku.dll)", noEku, basePolicy, &err));
        CHECK(!err.empty());
    }

    // 5. 吊销状态检查未通过 -> 必须拒绝
    {
        ModuleAuthenticodeInfo badRevoke = officialSig;
        badRevoke.revocationChecked = false;
        std::string err;
        CHECK(!evaluateModuleLoadPolicy(R"(D:\External\revoked.dll)", badRevoke, basePolicy, &err));
        CHECK(!err.empty());
    }

    // 6. 无官方白名单且宿主未签名时，对外部已签名 DLL 必须 fail-closed 拒绝
    {
        ModuleTrustPolicy noWhitelistPolicy{};
        noWhitelistPolicy.controlledRoots = basePolicy.controlledRoots;
        noWhitelistPolicy.allowUnsignedInControlledRoots = true;
        std::string err;
        CHECK(!evaluateModuleLoadPolicy(R"(D:\External\signed_without_whitelist.dll)", officialSig, noWhitelistPolicy, &err));
        CHECK(!err.empty());
    }

    // 7. 匹配主进程自身签名者指纹时，合法外部官方 DLL 放行
    {
        ModuleTrustPolicy hostMatchPolicy{};
        hostMatchPolicy.controlledRoots = basePolicy.controlledRoots;
        hostMatchPolicy.hostProcessThumbprint = kOfficialThumb;
        std::string err;
        CHECK(evaluateModuleLoadPolicy(R"(D:\SignedModules\dotisle_focus.dll)", officialSig, hostMatchPolicy, &err));
    }

    // 8. 同时配置指纹与发布者主体白名单时，主体不匹配也必须拒绝
    {
        ModuleTrustPolicy strictSubPolicy = basePolicy;
        strictSubPolicy.allowedSubjects = {"DotIsle Official"};
        ModuleAuthenticodeInfo wrongSub = officialSig;
        wrongSub.subjectName = "Evil Publisher";
        wrongSub.organizationName = "Evil Corp";
        std::string err;
        CHECK(!evaluateModuleLoadPolicy(R"(D:\SignedModules\dotisle_focus.dll)", wrongSub, strictSubPolicy, &err));
        CHECK(evaluateModuleLoadPolicy(R"(D:\SignedModules\dotisle_focus.dll)", officialSig, strictSubPolicy, &err));
    }

    // 9. 未验签但严格位于受控目录白名单内：allowUnsignedInControlledRoots=true 放行，false 拒绝
    {
        std::string err;
        CHECK(evaluateModuleLoadPolicy(R"(C:\Program Files\DotIsle\dotisle_focus.dll)", unsignedSig, basePolicy, &err));
        ModuleTrustPolicy disallowUnsigned = basePolicy;
        disallowUnsigned.allowUnsignedInControlledRoots = false;
        CHECK(!evaluateModuleLoadPolicy(R"(C:\Program Files\DotIsle\dotisle_focus.dll)", unsignedSig, disallowUnsigned, &err));
    }

    // 10. 合法官方指纹的外部 DLL 放行（含大小写不敏感匹配）
    {
        ModuleAuthenticodeInfo upperThumb = officialSig;
        for (char& ch : upperThumb.leafSha256) {
            if (ch >= 'a' && ch <= 'f') ch = static_cast<char>(ch - 'a' + 'A');
        }
        std::string err;
        CHECK(evaluateModuleLoadPolicy(R"(D:\SignedModules\dotisle_focus.dll)", upperThumb, basePolicy, &err));
    }

#ifdef _WIN32
    // Windows 实机校验：
    // A. 将合法第三方已签名的系统 DLL（System32\version.dll）复制到非受控目录后，verifyModuleBeforeExecutableLoad 必须拒绝
    {
        const auto extDir = makeUniqueTempDir("ext_signed_dll");
        wchar_t sysDir[MAX_PATH]{};
        const UINT sysLen = GetSystemDirectoryW(sysDir, MAX_PATH);
        CHECK(sysLen > 0 && sysLen < MAX_PATH);
        const std::filesystem::path srcSysDll = std::filesystem::path(sysDir) / L"version.dll";
        const std::filesystem::path copiedDll = extDir / L"third_party_version.dll";
        std::error_code ec;
        if (std::filesystem::is_regular_file(srcSysDll, ec)) {
            std::filesystem::copy_file(srcSysDll, copiedDll, std::filesystem::copy_options::overwrite_existing, ec);
            CHECK(!ec);
            std::string errZh;
            const auto locked = verifyModuleBeforeExecutableLoad(copiedDll, {}, errZh);
            CHECK(!locked.has_value());
            CHECK(!errZh.empty());
        }
        std::filesystem::remove_all(extDir, ec);
    }

    // B. 受控目录内只读锁定会话存活期间：外部写/重命名/删除因 FILE_SHARE_READ 独占写锁被拒绝，且锁定写入的 staged.dll SHA-256 一致
    {
        const auto ctrlDir = makeUniqueTempDir("ctrl_lock_dll");
        wchar_t sysDir[MAX_PATH]{};
        const UINT sysLen = GetSystemDirectoryW(sysDir, MAX_PATH);
        CHECK(sysLen > 0 && sysLen < MAX_PATH);
        const std::filesystem::path srcSysDll = std::filesystem::path(sysDir) / L"version.dll";
        const std::filesystem::path ctrlDll = ctrlDir / L"dotisle_focus.dll";
        std::error_code ec;
        if (std::filesystem::is_regular_file(srcSysDll, ec)) {
            std::filesystem::copy_file(srcSysDll, ctrlDll, std::filesystem::copy_options::overwrite_existing, ec);
            CHECK(!ec);
            std::string errZh;
            const auto locked = verifyModuleBeforeExecutableLoad(ctrlDll, {ctrlDir}, errZh);
            CHECK(locked.has_value() && static_cast<bool>(*locked));
            CHECK(isValidSha256Hex(locked->sha256Hex()));

            // 锁定期间尝试以写模式打开、重命名、删除均必须失败
            HANDLE hWrite = CreateFileW(ctrlDll.c_str(), GENERIC_WRITE, FILE_SHARE_READ, nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
            CHECK(hWrite == INVALID_HANDLE_VALUE);
            CHECK(DeleteFileW(ctrlDll.c_str()) == FALSE);
            const auto renamedPath = ctrlDir / L"renamed.dll";
            CHECK(MoveFileW(ctrlDll.c_str(), renamedPath.c_str()) == FALSE);

            // 直接通过锁定句柄原子写出 staged.dll 并验证 SHA-256 完全一致
            const auto stagedDll = ctrlDir / L"stage" / L"staged.dll";
            std::string stageErr;
            CHECK(writeLockedSessionToStagedAtomically(*locked, stagedDll, stageErr));
            CHECK(island::backup::sha256Hex(readBytes(stagedDll)) == locked->sha256Hex());
        }
        std::filesystem::remove_all(ctrlDir, ec);
    }
#endif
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

    // exe 劫持至同目录非 LyricIsland.exe（DotIsle.Updater.exe / LyricIsland.Center.exe）或系统二进制 -> 拦截
    for (const char* badExe : {
             R"(C:\Program Files\DotIsle\DotIsle.Updater.exe)",
             R"(C:\Program Files\DotIsle\LyricIsland.Center.exe)",
             R"(C:\Program Files\DotIsle\other.exe)",
             R"(C:\Windows\System32\cmd.exe)",
         }) {
        CHECK(!validatePendingApplyPaths(
                   dataDir,
                   appDir,
                   R"(C:\Users\Alice\AppData\Local\DotIsle\Cache\ModuleStage\focus\dotisle_focus.dll)",
                   R"(C:\Program Files\DotIsle\dotisle_focus.dll)",
                   badExe,
                   appDir)
                   .ok);
    }

    // 大小写不敏感的 LyricIsland.exe 放行
    CHECK(validatePendingApplyPaths(
              dataDir,
              appDir,
              R"(C:\Users\Alice\AppData\Local\DotIsle\Cache\ModuleStage\focus\dotisle_focus.dll)",
              R"(C:\Program Files\DotIsle\dotisle_focus.dll)",
              R"(C:\Program Files\DotIsle\lyricisland.EXE)",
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

    // 启动参数白名单校验与安全重序列化
    {
        const std::string cnDataDir = "C:\\Users\\Alice Smith\\\xE6\xB5\x8B\xE8\xAF\x95\xE6\x95\xB0\xE6\x8D\xAE\\DotIsle";
        // 空参数放行
        const auto emptyRes = validateAndRebuildPendingApplyArgs("", cnDataDir);
        CHECK(emptyRes.ok && emptyRes.rebuiltArgs.empty());

        // 合法 --demo 与含空格+中文路径的 --data-dir 放行并正确安全转义
        const auto validRes = validateAndRebuildPendingApplyArgs(
            "--demo --data-dir \"" + cnDataDir + "\"", cnDataDir);
        CHECK(validRes.ok);
        CHECK(validRes.rebuiltArgs == "--demo --data-dir \"" + cnDataDir + "\"");
        // 验证安全重序列化结果再次解析后完全一致
        std::vector<std::string> reparsed;
        CHECK(parseWindowsCommandLineArgs(validRes.rebuiltArgs, reparsed));
        CHECK(reparsed.size() == 3u && reparsed[0] == "--demo" && reparsed[1] == "--data-dir" && reparsed[2] == cnDataDir);

        // 拒绝各类注入参数、内部调度开关、越界 --data-dir、控制字符与未闭合引号
        for (const char* badArgs : {
                 "--apply --target C:\\Program Files\\DotIsle --package C:\\Temp\\evil.zip --sha256 00",
                 "--apply-module-update --data-dir C:\\Users\\Alice\\AppData\\Local\\DotIsle",
                 "--wait-pid 1234",
                 "--wait-settings-pid 5678",
                 "--module-check",
                 "--data-dir C:\\Temp\\evil",
                 "--data-dir",
                 "--data-dir \"C:\\Users\\Alice\\AppData\\Local\\DotIsle\\..\\evil\"",
                 "--demo --unknown-flag",
                 "--demo\r\n--apply",
                 "--demo \"unclosed quote",
             }) {
            const auto badRes = validateAndRebuildPendingApplyArgs(badArgs, dataDir);
            CHECK(!badRes.ok);
            CHECK(!badRes.errorZh.empty());
        }

        // sanitizeForwardedArgsForPendingApply 过滤非法参数并仅保留白名单参数
        const std::vector<std::string> rawForwarded = {
            "--apply-module-update", "--wait-pid", "999", "--demo",
            "--data-dir", cnDataDir, "--evil", "1"
        };
        const std::string sanitized = sanitizeForwardedArgsForPendingApply(rawForwarded, cnDataDir);
        CHECK(sanitized == "--demo --data-dir \"" + cnDataDir + "\"");
    }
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
