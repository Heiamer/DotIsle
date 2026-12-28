#include "codex_pipe_state_machine.h"
#include "module_management.h"
#include "updater_core.h"

#include <array>
#include <atomic>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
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
    auto base = std::filesystem::temp_directory_path() /
                (std::string("dotisle_v6_b3_") + tag + "_" + std::to_string(++seq));
    std::error_code ec;
    std::filesystem::remove_all(base, ec);
    std::filesystem::create_directories(base, ec);
    CHECK(!ec);
    return base;
}

void writeLe16(std::vector<uint8_t>& buf, size_t off, uint16_t v) {
    buf[off + 0] = static_cast<uint8_t>(v & 0xFFu);
    buf[off + 1] = static_cast<uint8_t>((v >> 8u) & 0xFFu);
}

void writeLe32(std::vector<uint8_t>& buf, size_t off, uint32_t v) {
    buf[off + 0] = static_cast<uint8_t>(v & 0xFFu);
    buf[off + 1] = static_cast<uint8_t>((v >> 8u) & 0xFFu);
    buf[off + 2] = static_cast<uint8_t>((v >> 16u) & 0xFFu);
    buf[off + 3] = static_cast<uint8_t>((v >> 24u) & 0xFFu);
}

/// 构造带真实 .edata 导出目录的最小合法 PE32+ DLL 字节流，供零 DllMain 静态 PE 解析单测使用。
std::vector<uint8_t> buildSyntheticPeDllWithExports(bool is64Bit,
                                                    bool isDll,
                                                    const std::vector<std::string>& exportNames) {
    constexpr size_t kPeOff = 0x80u;
    const uint16_t optSize = is64Bit ? 240u : 224u;
    const size_t optOff = kPeOff + 24u;
    const size_t secOff = optOff + optSize;
    constexpr size_t kRawOff = 0x400u;
    constexpr uint32_t kSecRva = 0x1000u;

    // 布局 .edata 节内容：[0..40) IMAGE_EXPORT_DIRECTORY, [40..) AddressOfNames[], 随后紧跟以 '\0' 结尾的导出名
    const size_t namesTableOff = 40u;
    size_t strCursor = namesTableOff + exportNames.size() * 4u;
    std::vector<size_t> nameOffsets;
    nameOffsets.reserve(exportNames.size());
    for (const auto& name : exportNames) {
        nameOffsets.push_back(strCursor);
        strCursor += name.size() + 1u;
    }
    const size_t rawSize = std::max<size_t>(0x200u, (strCursor + 0x1Fu) & ~size_t(0x1Fu));
    std::vector<uint8_t> buf(kRawOff + rawSize, 0u);

    // DOS header
    buf[0] = 'M';
    buf[1] = 'Z';
    writeLe32(buf, 0x3Cu, static_cast<uint32_t>(kPeOff));

    // PE header
    buf[kPeOff + 0] = 'P';
    buf[kPeOff + 1] = 'E';
    writeLe16(buf, kPeOff + 4u, is64Bit ? 0x8664u : 0x014Cu);
    writeLe16(buf, kPeOff + 6u, 1u); // NumberOfSections
    writeLe16(buf, kPeOff + 20u, optSize);
    writeLe16(buf, kPeOff + 22u, isDll ? 0x2002u : 0x0002u);

    // Optional header
    writeLe16(buf, optOff, is64Bit ? 0x20Bu : 0x10Bu);
    const size_t numRvaOff = optOff + (is64Bit ? 108u : 92u);
    const size_t dataDirOff = optOff + (is64Bit ? 112u : 96u);
    writeLe32(buf, numRvaOff, 16u);
    if (!exportNames.empty()) {
        writeLe32(buf, dataDirOff, kSecRva);
        writeLe32(buf, dataDirOff + 4u, static_cast<uint32_t>(strCursor));
    }

    // Section header (.edata)
    std::memcpy(buf.data() + secOff, ".edata\0\0", 8u);
    writeLe32(buf, secOff + 8u, static_cast<uint32_t>(rawSize));  // VirtualSize
    writeLe32(buf, secOff + 12u, kSecRva);                        // VirtualAddress
    writeLe32(buf, secOff + 16u, static_cast<uint32_t>(rawSize)); // SizeOfRawData
    writeLe32(buf, secOff + 20u, static_cast<uint32_t>(kRawOff)); // PointerToRawData

    if (!exportNames.empty()) {
        writeLe32(buf, kRawOff + 24u, static_cast<uint32_t>(exportNames.size()));
        writeLe32(buf, kRawOff + 32u, kSecRva + static_cast<uint32_t>(namesTableOff));
        for (size_t i = 0; i < exportNames.size(); ++i) {
            writeLe32(buf, kRawOff + namesTableOff + i * 4u,
                      kSecRva + static_cast<uint32_t>(nameOffsets[i]));
            std::memcpy(buf.data() + kRawOff + nameOffsets[i],
                        exportNames[i].data(), exportNames[i].size());
            buf[kRawOff + nameOffsets[i] + exportNames[i].size()] = 0u;
        }
    }
    return buf;
}

void writeBytes(const std::filesystem::path& p, const std::vector<uint8_t>& bytes) {
    std::error_code ec;
    std::filesystem::create_directories(p.parent_path(), ec);
    std::ofstream out(p, std::ios::binary | std::ios::trunc);
    CHECK(out.good());
    out.write(reinterpret_cast<const char*>(bytes.data()), static_cast<std::streamsize>(bytes.size()));
    out.flush();
    CHECK(out.good());
}

void testModulePathValidationBlocksUncDeviceAdsAndTraversal() {
    using namespace island::module_mgmt;

    // 合法路径
    CHECK(isSafeModulePathString(R"(C:\Program Files\DotIsle\dotisle_focus.dll)", false));
    CHECK(isSafeModulePathString("C:/safe/dotisle_core.dll", false));
    CHECK(isSafeModulePathString("/tmp/dotisle_focus.dll", true));
    CHECK(!isSafeModulePathString("/tmp/dotisle_focus.dll", false)); // Windows 模式拒绝 POSIX 路径

    // 严格拒绝 UNC、设备路径、NT 命名空间、NTFS ADS、路径穿越、控制字符与非 .dll
    const char* badPaths[] = {
        "",
        R"(\\attacker\share\dotisle_focus.dll)",
        "//attacker/share/dotisle_focus.dll",
        R"(\/attacker\share\dotisle_focus.dll)",
        R"(/\attacker/share/dotisle_focus.dll)",
        R"(\\?\C:\Program Files\DotIsle\dotisle_focus.dll)",
        R"(\\?\UNC\attacker\share\dotisle_focus.dll)",
        R"(\\.\C:\Program Files\DotIsle\dotisle_focus.dll)",
        R"(\\.\pipe\dotisle_focus.dll)",
        R"(\??\C:\Program Files\DotIsle\dotisle_focus.dll)",
        R"(C:\safe\dotisle_focus.dll:evilstream)",
        R"(C:\safe\dotisle_focus.dll:$DATA)",
        R"(C:\safe\dir:ads\dotisle_focus.dll)",
        "/tmp/dotisle_focus.dll:ads",
        "C:dotisle_focus.dll",
        "dotisle_focus.dll",
        "../dotisle_focus.dll",
        R"(C:\safe\..\evil\dotisle_focus.dll)",
        R"(C:\safe\.\dotisle_focus.dll)",
        R"(C:\safe\dotisle_focus.exe)",
        R"(C:\safe\.dll)",
        R"(C:\safe\dotisle_focus.dll )",
        R"(C:\safe\dotisle_focus.dll.)",
        R"( C:\safe\dotisle_focus.dll)",
        R"(C:\safe\bad|name.dll)",
        R"(C:\safe\bad?name.dll)",
        R"(C:\safe\bad*name.dll)",
    };
    for (const char* p : badPaths) {
        std::string err;
        CHECK(!isSafeModulePathString(p, true, &err));
        CHECK(!err.empty());
    }

    // 包含控制字符与 NUL
    std::string ctrlPath = R"(C:\safe\dotisle_focus.dll)";
    ctrlPath.insert(ctrlPath.begin() + 5, '\x07');
    CHECK(!isSafeModulePathString(ctrlPath, true));
    std::string nulPath = R"(C:\safe\dotisle_focus.dll)";
    nulPath.push_back('\0');
    CHECK(!isSafeModulePathString(nulPath, true));
}

void testStaticPeExportParsingAndTrustGate() {
    using namespace island::module_mgmt;

    // 1. 纯 C++23 SHA-256 标准向量验证
    const std::vector<uint8_t> emptyBytes;
    CHECK(detail::sha256HexBytes(emptyBytes) ==
          "e3b0c44298fc1c149afbf4c8996fb92427ae41e4649b934ca495991b7852b855");
    const std::vector<uint8_t> abcBytes = {'a', 'b', 'c'};
    CHECK(detail::sha256HexBytes(abcBytes) ==
          "ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad");

    // 2. 静态 PE 导出表解析（零 LoadLibrary / 零 DllMain）
    const auto focusDll = buildSyntheticPeDllWithExports(
        true, true, {"dotisle_module_abi", "dotisle_service_call", "dotisle_service_free"});
    const auto focusRes = inspectPeExportsFromBytes(focusDll, "focus");
    CHECK(focusRes.valid);
    CHECK(focusRes.is64Bit);
    CHECK(focusRes.sha256Hex.size() == 64u);

    // 缺少 core 的 dotisle_module_kind 必须被静态拒绝
    const auto wrongCoreRes = inspectPeExportsFromBytes(focusDll, "core");
    CHECK(!wrongCoreRes.valid);
    CHECK(!wrongCoreRes.errorZh.empty());

    // 缺少 desktop 的 dotisle_desktop_abi 必须被静态拒绝
    const auto wrongDesktopRes = inspectPeExportsFromBytes(focusDll, "desktop");
    CHECK(!wrongDesktopRes.valid);

    // 合法 core 与 desktop 导出表
    const auto coreDll = buildSyntheticPeDllWithExports(
        true, true, {"dotisle_module_abi", "dotisle_module_kind", "dotisle_service_call", "dotisle_service_free"});
    CHECK(inspectPeExportsFromBytes(coreDll, "core").valid);
    const auto desktopDll = buildSyntheticPeDllWithExports(
        true, true, {"dotisle_desktop_abi", "dotisle_desktop_run"});
    CHECK(inspectPeExportsFromBytes(desktopDll, "desktop").valid);

    // 无导出目录或非 DLL 必须被拒绝
    const auto noExportsDll = buildSyntheticPeDllWithExports(true, true, {});
    CHECK(!inspectPeExportsFromBytes(noExportsDll, "focus").valid);
    const auto notDllPe = buildSyntheticPeDllWithExports(true, false, {"dotisle_module_abi"});
    CHECK(!inspectPeExportsFromBytes(notDllPe, "focus").valid);

    // 3. 信任门禁策略（Authenticode 或白名单 SHA-256 必须至少通过一项，默认 fail-closed）
    ModuleTrustPolicy strictPolicy{};
    std::string trustErr;
    CHECK(!evaluateModuleTrust(false, focusRes.sha256Hex, strictPolicy, trustErr));
    CHECK(!trustErr.empty());

    // Authenticode 通过 -> 放行
    CHECK(evaluateModuleTrust(true, focusRes.sha256Hex, strictPolicy, trustErr));

    // 白名单 SHA-256 通过（忽略大小写）-> 放行
    ModuleTrustPolicy whitelistPolicy{};
    whitelistPolicy.allowedSha256Hex.push_back(focusRes.sha256Hex);
    CHECK(evaluateModuleTrust(false, focusRes.sha256Hex, whitelistPolicy, trustErr));

    // 错误哈希 -> 拒绝
    std::string wrongHash = focusRes.sha256Hex;
    wrongHash[0] = (wrongHash[0] == 'a') ? 'b' : 'a';
    CHECK(!evaluateModuleTrust(false, wrongHash, whitelistPolicy, trustErr));

    // 4. 磁盘静态解析 + RuntimeFiles.json 白名单解析
    const auto tmp = makeUniqueTempDir("pe_trust");
    const auto appDir = tmp / "app";
    const auto dataDir = tmp / "data";
    const auto dllPath = appDir / "dotisle_focus.dll";
    writeBytes(dllPath, focusDll);

    const auto diskInspect = inspectPeModuleStatic(dllPath, "focus");
    CHECK(diskInspect.valid);
    CHECK(diskInspect.sha256Hex == focusRes.sha256Hex);

    const std::string invJson =
        "{\n"
        "  \"schemaVersion\": 1,\n"
        "  \"files\": {\n"
        "    \"dotisle_focus.dll\": \"" + diskInspect.sha256Hex + "\",\n"
        "    \"LyricIsland.exe\": \"0000000000000000000000000000000000000000000000000000000000000000\"\n"
        "  }\n"
        "}\n";
    writeBytes(appDir / "Assets" / "RuntimeFiles.json",
               std::vector<uint8_t>(invJson.begin(), invJson.end()));

    const auto loadedHashes = loadModuleSha256Whitelist(appDir, dataDir);
    CHECK(loadedHashes.size() == 1u);
    CHECK(isSha256InWhitelist(diskInspect.sha256Hex, loadedHashes));

    std::error_code ec;
    std::filesystem::remove_all(tmp, ec);
}

void testLauncherPendingApplySameOriginValidation() {
    using namespace island::module_mgmt;

    const std::filesystem::path dataDir = R"(C:\Users\Alice\AppData\Local\DotIsle)";
    const std::filesystem::path appDir = R"(C:\Program Files\DotIsle)";
    const std::filesystem::path selfExe = R"(C:\Program Files\DotIsle\LyricIsland.exe)";

    auto makeValidPending = [&]() {
        ModuleManager::PendingApply p{};
        p.id = "focus";
        p.fileName = "dotisle_focus.dll";
        p.staged = R"(C:\Users\Alice\AppData\Local\DotIsle\Cache\ModuleStage\focus\staged.dll)";
        p.live = R"(C:\Program Files\DotIsle\dotisle_focus.dll)";
        p.exe = R"(C:\Program Files\DotIsle\LyricIsland.exe)";
        p.args = R"("--pipe" "DotIsle-Test-1")";
        p.cwd = R"(C:\Program Files\DotIsle)";
        return p;
    };

    // 合法安装清单与合法回滚清单
    {
        auto p = makeValidPending();
        const auto res = validatePendingApplyManifest(p, dataDir, appDir, selfExe, false, true);
        CHECK(res.valid && res.moduleId == "focus" && res.fileName == "dotisle_focus.dll");
    }
    {
        auto p = makeValidPending();
        p.staged = R"(C:\Users\Alice\AppData\Local\DotIsle\Cache\ModuleBackups\focus\previous.dll)";
        p.cwd.clear();
        const auto res = validatePendingApplyManifest(p, dataDir, appDir, selfExe, false, true);
        CHECK(res.valid);
    }

    // 负向 1：staged 越界 / 穿越 / UNC / ADS / 非匹配模块
    {
        auto p = makeValidPending();
        p.staged = R"(C:\Temp\evil.dll)";
        CHECK(!validatePendingApplyManifest(p, dataDir, appDir, selfExe, false, true).valid);
    }
    {
        auto p = makeValidPending();
        p.staged = R"(\\attacker\share\staged.dll)";
        CHECK(!validatePendingApplyManifest(p, dataDir, appDir, selfExe, false, true).valid);
    }
    {
        auto p = makeValidPending();
        p.staged = R"(C:\Users\Alice\AppData\Local\DotIsle\Cache\ModuleStage\focus\staged.dll:ads)";
        CHECK(!validatePendingApplyManifest(p, dataDir, appDir, selfExe, false, true).valid);
    }
    {
        auto p = makeValidPending();
        p.staged = R"(C:\Users\Alice\AppData\Local\DotIsle\Cache\ModuleStage\focus\..\..\evil.dll)";
        CHECK(!validatePendingApplyManifest(p, dataDir, appDir, selfExe, false, true).valid);
    }

    // 负向 2：live 任意文件覆盖（跨目录 / 非白名单文件名 / 穿越）
    {
        auto p = makeValidPending();
        p.live = R"(C:\Windows\System32\version.dll)";
        CHECK(!validatePendingApplyManifest(p, dataDir, appDir, selfExe, false, true).valid);
    }
    {
        auto p = makeValidPending();
        p.live = R"(C:\Program Files\DotIsle\not_in_catalog.dll)";
        CHECK(!validatePendingApplyManifest(p, dataDir, appDir, selfExe, false, true).valid);
    }
    {
        auto p = makeValidPending();
        p.live = R"(C:\Program Files\DotIsle\..\other\dotisle_focus.dll)";
        CHECK(!validatePendingApplyManifest(p, dataDir, appDir, selfExe, false, true).valid);
    }

    // 负向 3：exe 任意进程执行（cmd.exe / powershell.exe / UNC）
    {
        auto p = makeValidPending();
        p.exe = R"(C:\Windows\System32\cmd.exe)";
        CHECK(!validatePendingApplyManifest(p, dataDir, appDir, selfExe, false, true).valid);
    }
    {
        auto p = makeValidPending();
        p.exe = R"(\\attacker\share\LyricIsland.exe)";
        CHECK(!validatePendingApplyManifest(p, dataDir, appDir, selfExe, false, true).valid);
    }

    // 负向 4：cwd 越界
    {
        auto p = makeValidPending();
        p.cwd = R"(C:\Temp)";
        CHECK(!validatePendingApplyManifest(p, dataDir, appDir, selfExe, false, true).valid);
    }

    // 负向 5：args 递归注入、控制字符或超长
    {
        auto p = makeValidPending();
        p.args = "--apply-module-update --wait-pid 123";
        CHECK(!validatePendingApplyManifest(p, dataDir, appDir, selfExe, false, true).valid);
    }
    {
        auto p = makeValidPending();
        p.args = "hello\nworld";
        CHECK(!validatePendingApplyManifest(p, dataDir, appDir, selfExe, false, true).valid);
    }
    {
        auto p = makeValidPending();
        p.args.assign(2049u, 'a');
        CHECK(!validatePendingApplyManifest(p, dataDir, appDir, selfExe, false, true).valid);
    }

    // 负向 6：id 与 live 文件名不一致
    {
        auto p = makeValidPending();
        p.id = "core";
        CHECK(!validatePendingApplyManifest(p, dataDir, appDir, selfExe, false, true).valid);
    }
}

void testUpdaterExitCodeNonZeroOnFailure() {
    using namespace island::updater_core;

    ApplyOutcome okOutcome{};
    okOutcome.ok = true;
    okOutcome.failureStage = ApplyFailureStage::None;
    CHECK(updaterExitCodeForOutcome(okOutcome) == 0);

    // 即使 failureStage 为 None，只要 ok==false 也必须返回非零退出码
    ApplyOutcome unknownFail{};
    unknownFail.ok = false;
    unknownFail.failureStage = ApplyFailureStage::None;
    CHECK(updaterExitCodeForOutcome(unknownFail) != 0);

    const ApplyFailureStage stages[] = {
        ApplyFailureStage::InvalidShaFormat,
        ApplyFailureStage::PackageShaMismatch,
        ApplyFailureStage::UnsafeStagePath,
        ApplyFailureStage::UnsafeBackupPath,
        ApplyFailureStage::ExtractFailed,
        ApplyFailureStage::PayloadValidationFailed,
        ApplyFailureStage::StopProcessesFailed,
        ApplyFailureStage::InstallFailed,
        ApplyFailureStage::LaunchNewFailed,
        ApplyFailureStage::Exception,
    };
    for (auto st : stages) {
        ApplyOutcome fail{};
        fail.ok = false;
        fail.failureStage = st;
        CHECK(updaterExitCodeForOutcome(fail) > 0);
    }

    // 真实走一遍 executeUpdaterApply 失败路径（无效 SHA 格式），确认返回非零退出码
    ApplyConfig cfg{};
    cfg.version = L"6.0.0";
    cfg.expectedSha256 = L"not-a-sha256";
    ApplyCallbacks cb{};
    const auto outcome = executeUpdaterApply(cfg, cb);
    CHECK(!outcome.ok);
    CHECK(outcome.failureStage == ApplyFailureStage::InvalidShaFormat);
    CHECK(updaterExitCodeForOutcome(outcome) != 0);
}

void testCodexNamedPipeHardening() {
    using namespace island::codex_pipe;

    std::array<std::uint8_t, 16> rnd1 = {
        0x01, 0x23, 0x45, 0x67, 0x89, 0xab, 0xcd, 0xef,
        0xfe, 0xdc, 0xba, 0x98, 0x76, 0x54, 0x32, 0x10,
    };
    std::array<std::uint8_t, 16> rnd2 = rnd1;
    rnd2[15] = 0x11;

    const auto name1 = formatRandomCodexPipeName(12345, rnd1);
    const auto name2 = formatRandomCodexPipeName(12345, rnd2);
    CHECK(name1 != name2);
    CHECK(isRandomCodexPipeName(name1));
    CHECK(isRandomCodexPipeName(name2));
    CHECK(name1 == L"\\\\.\\pipe\\DotIsle.CodexStdout.12345.0123456789abcdeffedcba9876543210");

    // 拒绝旧版可预测顺序管道名、非法前缀、大写十六进制、长度不足
    CHECK(!isRandomCodexPipeName(makeCodexPipeName(12345, 1)));
    CHECK(!isRandomCodexPipeName(L"\\\\.\\pipe\\Other.12345.0123456789abcdeffedcba9876543210"));
    CHECK(!isRandomCodexPipeName(L"\\\\.\\pipe\\DotIsle.CodexStdout.12345.0123456789ABCDEFfedcba9876543210"));
    CHECK(!isRandomCodexPipeName(L"\\\\.\\pipe\\DotIsle.CodexStdout.12345.0123456789abcdef"));
    CHECK(!isRandomCodexPipeName(L"\\\\.\\pipe\\DotIsle.CodexStdout.abc.0123456789abcdeffedcba9876543210"));

    // 客户端 PID 校验
    CHECK(isAuthorizedCodexPipeClientPid(4242, 4242));
    CHECK(!isAuthorizedCodexPipeClientPid(0, 4242));
    CHECK(!isAuthorizedCodexPipeClientPid(4242, 0));
    CHECK(!isAuthorizedCodexPipeClientPid(0, 0));
    CHECK(!isAuthorizedCodexPipeClientPid(4243, 4242));
}

} // namespace

int main() {
    testModulePathValidationBlocksUncDeviceAdsAndTraversal();
    testStaticPeExportParsingAndTrustGate();
    testLauncherPendingApplySameOriginValidation();
    testUpdaterExitCodeNonZeroOnFailure();
    testCodexNamedPipeHardening();
    std::printf("v6_batch3_security_contracts_test: ALL PASSED\n");
    return 0;
}
