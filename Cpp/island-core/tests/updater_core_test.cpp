// 纯 C++23 更新器清单前置检查与失败自动恢复主程序单元测试（支持 Linux ASan/UBSan 与 Windows MSVC CTest）。
// 覆盖：清单 URL 缺失、清单下载失败、清单格式损坏/缺少目标资产、用户取消、下载后摘要不匹配、
// 预检顺序（关闭进程前完成校验/解压/包验证）、校验/解压/验证/部分替换/启动失败后的回滚与自动重启主程序、
// 自动重启失败记录日志、无运行主程序（pid=0 & stopped=0）时不误拉起主程序、以及完整成功路径。

#include "updater_core.h"

#include <array>
#include <cstdio>
#include <stdexcept>
#include <string>
#include <vector>

namespace {

int g_failures = 0;
int g_passed = 0;

#define CHECK(cond, msg)                                                      \
    do {                                                                      \
        if (!(cond)) {                                                        \
            std::fprintf(stderr, "[FAIL] Line %d: %s\n", __LINE__, (msg));    \
            ++g_failures;                                                     \
        } else {                                                              \
            ++g_passed;                                                       \
        }                                                                     \
    } while (0)

using namespace island::updater_core;

const std::wstring kValidShaLower = L"0123456789abcdef0123456789abcdef0123456789abcdef0123456789abcdef";
const std::wstring kValidShaUpper = L"0123456789ABCDEF0123456789ABCDEF0123456789ABCDEF0123456789ABCDEF";
const std::wstring kOtherSha = L"fedcba9876543210fedcba9876543210fedcba9876543210fedcba9876543210";

bool containsLog(const std::vector<std::wstring>& logs, std::wstring_view needle) {
    for (const auto& line : logs) {
        if (line.find(needle) != std::wstring::npos) return true;
    }
    return false;
}

void testDownloadPreflightManifestChecks() {
    // 1. 清单 URL 缺失 -> 立即中止，绝不调用 fetchManifest，且错误信息不误报 checksum mismatch
    {
        int fetchCalls = 0;
        DownloadPreflightInput in{
            L"5.6.5",
            L"https://github.com/Heiamer/DotIsle/releases/download/v5.6.5/LyricIsland-5.6.5-Portable.zip",
            L"",
            L"LyricIsland-5.6.5-Portable.zip",
            false,
        };
        const auto res = runDownloadPreflight(in, [&](const std::wstring&, std::string&, std::wstring&) {
            ++fetchCalls;
            return true;
        });
        CHECK(res.status == DownloadPreflightStatus::MissingManifestUrl, "missing shaUrl must return MissingManifestUrl");
        CHECK(fetchCalls == 0, "fetchManifest must not be called when shaUrl is empty");
        CHECK(res.userMessage.find(L"清单") != std::wstring::npos, "error must mention manifest");
        CHECK(res.userMessage.find(L"校验失败") == std::wstring::npos, "error must not mislead as checksum mismatch");
    }

    // 2. 清单网络下载失败 -> 立即中止并返回明确清单下载错误
    {
        int fetchCalls = 0;
        DownloadPreflightInput in{
            L"5.6.5",
            L"https://github.com/Heiamer/DotIsle/releases/download/v5.6.5/LyricIsland-5.6.5-Portable.zip",
            L"https://github.com/Heiamer/DotIsle/releases/download/v5.6.5/LyricIsland-5.6.5-SHA256.txt",
            L"LyricIsland-5.6.5-Portable.zip",
            false,
        };
        const auto res = runDownloadPreflight(in, [&](const std::wstring&, std::string&, std::wstring& err) {
            ++fetchCalls;
            err = L"HTTP 404";
            return false;
        });
        CHECK(res.status == DownloadPreflightStatus::ManifestFetchFailed, "HTTP error must return ManifestFetchFailed");
        CHECK(fetchCalls == 1, "fetchManifest called once");
        CHECK(res.userMessage.find(L"HTTP 404") != std::wstring::npos, "error must propagate fetch error");
        CHECK(res.userMessage.find(L"校验清单") != std::wstring::npos, "error must clarify manifest fetch failure");
    }

    // 3. 清单内容格式损坏 / 缺少目标资产 / 哈希长度不对 -> ManifestInvalidOrMissingAsset
    {
        const std::vector<std::string> badManifests = {
            "",
            "not-a-valid-manifest",
            "12345  LyricIsland-5.6.5-Portable.zip\n",
            "zzzzzzzzzzzzzzzzzzzzzzzzzzzzzzzzzzzzzzzzzzzzzzzzzzzzzzzzzzzzzzzz  LyricIsland-5.6.5-Portable.zip\n",
            "0123456789abcdef0123456789abcdef0123456789abcdef0123456789abcdef  OtherFile.zip\n",
        };
        for (const auto& body : badManifests) {
            DownloadPreflightInput in{
                L"5.6.5",
                L"https://github.com/Heiamer/DotIsle/releases/download/v5.6.5/LyricIsland-5.6.5-Portable.zip",
                L"https://github.com/Heiamer/DotIsle/releases/download/v5.6.5/LyricIsland-5.6.5-SHA256.txt",
                L"LyricIsland-5.6.5-Portable.zip",
                false,
            };
            const auto res = runDownloadPreflight(in, [&](const std::wstring&, std::string& outBody, std::wstring&) {
                outBody = body;
                return true;
            });
            CHECK(res.status == DownloadPreflightStatus::ManifestInvalidOrMissingAsset,
                  "corrupt or missing-asset manifest must return ManifestInvalidOrMissingAsset");
            CHECK(res.expectedSha256.empty(), "expectedSha256 must be empty on invalid manifest");
            CHECK(res.userMessage.find(L"格式无效") != std::wstring::npos, "error must mention invalid manifest format");
        }
    }

    // 4. 用户取消 -> Cancelled
    {
        DownloadPreflightInput in{
            L"5.6.5",
            L"https://github.com/Heiamer/DotIsle/releases/download/v5.6.5/LyricIsland-5.6.5-Portable.zip",
            L"https://github.com/Heiamer/DotIsle/releases/download/v5.6.5/LyricIsland-5.6.5-SHA256.txt",
            L"LyricIsland-5.6.5-Portable.zip",
            false,
        };
        const auto res = runDownloadPreflight(
            in,
            [](const std::wstring&, std::string&, std::wstring&) { return false; },
            []() { return true; });
        CHECK(res.status == DownloadPreflightStatus::Cancelled, "cancelled preflight must return Cancelled");
    }

    // 5. 合法清单（含 UTF-8 BOM 与 * 前缀和大写十六进制）-> Ok 且规范化为小写，随后校验下载包摘要
    {
        DownloadPreflightInput in{
            L"v5.6.5",
            L"https://github.com/Heiamer/DotIsle/releases/download/v5.6.5/LyricIsland-5.6.5-Portable.zip",
            L"https://github.com/Heiamer/DotIsle/releases/download/v5.6.5/LyricIsland-5.6.5-SHA256.txt",
            L"LyricIsland-5.6.5-Portable.zip",
            false,
        };
        const auto res = runDownloadPreflight(in, [](const std::wstring&, std::string& outBody, std::wstring&) {
            outBody = "\xEF\xBB\xBF" "0123456789ABCDEF0123456789ABCDEF0123456789ABCDEF0123456789ABCDEF *LyricIsland-5.6.5-Portable.zip\r\n";
            return true;
        });
        CHECK(res.status == DownloadPreflightStatus::Ok, "valid BOM manifest must succeed");
        CHECK(res.safeVersion == L"5.6.5", "version normalized");
        CHECK(res.expectedSha256 == kValidShaLower, "expectedSha256 normalized to lowercase");

        std::wstring msg;
        CHECK(verifyDownloadedDigest(res.expectedSha256, kValidShaUpper, msg), "case-insensitive digest match must pass");
        CHECK(!verifyDownloadedDigest(res.expectedSha256, kOtherSha, msg), "mismatched digest must fail");
        CHECK(msg.find(L"SHA-256 校验失败") != std::wstring::npos, "genuine mismatch must report SHA-256 checksum failure");
    }
}

void testPreflightOrderingBeforeStopAndRecoveryOnParentExit() {
    // 1. 预检（SHA-256、解压、包验证）必须在 stopDirectoryProcesses 之前执行
    {
        std::vector<std::string> events;
        std::vector<std::wstring> logs;
        ApplyConfig cfg{L"5.6.5", kValidShaLower, /*hasParentProcess=*/true, true, true};
        ApplyCallbacks cb;
        cb.log = [&](const std::wstring& l) { logs.push_back(l); };
        cb.computePackageSha256 = [&]() {
            events.push_back("sha");
            return kValidShaUpper;
        };
        cb.extractPackage = [&](std::wstring&) {
            events.push_back("extract");
            return true;
        };
        cb.validatePayload = [&](std::wstring&, size_t& count) {
            events.push_back("validate");
            count = 12;
            return true;
        };
        cb.waitForParentExit = [&]() { events.push_back("wait_parent"); };
        cb.stopDirectoryProcesses = [&]() {
            events.push_back("stop");
            return StopProcessesResult{true, 1, L""};
        };
        cb.installFiles = [&](std::wstring&) {
            events.push_back("install");
            return true;
        };
        cb.launchMainApp = [&](bool confirm, std::wstring&) {
            events.push_back(confirm ? "launch_new" : "launch_recover");
            return true;
        };
        cb.cleanupObsoleteFiles = [&]() { events.push_back("cleanup_obsolete"); };
        cb.cleanupStageDir = [&]() { events.push_back("cleanup_stage"); };
        cb.cleanupBackupDir = [&]() { events.push_back("cleanup_backup"); };

        const auto out = executeUpdaterApply(cfg, cb);
        CHECK(out.ok, "happy path apply must succeed");
        CHECK(!out.attemptedRecovery, "no recovery on success");
        const std::vector<std::string> expected = {
            "sha", "extract", "validate", "wait_parent", "stop",
            "install", "launch_new", "cleanup_obsolete", "cleanup_stage", "cleanup_backup",
        };
        CHECK(events == expected, "preflight (sha/extract/validate) must execute before stopDirectoryProcesses");
    }

    // 2. 父进程已交接退出（hasParentProcess=true）但 SHA-256 校验失败 -> 不调用 stop/extract，自动重启原主程序
    {
        std::vector<std::wstring> logs;
        int stopCalls = 0, extractCalls = 0, recoverCalls = 0;
        ApplyConfig cfg{L"5.6.5", kValidShaLower, /*hasParentProcess=*/true, true, true};
        ApplyCallbacks cb;
        cb.log = [&](const std::wstring& l) { logs.push_back(l); };
        cb.computePackageSha256 = [&]() { return kOtherSha; };
        cb.extractPackage = [&](std::wstring&) { ++extractCalls; return true; };
        cb.stopDirectoryProcesses = [&]() { ++stopCalls; return StopProcessesResult{true, 0, L""}; };
        cb.isMainAppRunning = [&]() { return false; };
        cb.launchMainApp = [&](bool confirm, std::wstring&) {
            if (!confirm) ++recoverCalls;
            return true;
        };

        const auto out = executeUpdaterApply(cfg, cb);
        CHECK(!out.ok && out.failureStage == ApplyFailureStage::PackageShaMismatch, "SHA mismatch must fail at PackageShaMismatch");
        CHECK(extractCalls == 0 && stopCalls == 0, "extract and stop must not run after SHA mismatch");
        CHECK(out.attemptedRecovery && out.recoveredPreviousApp && recoverCalls == 1,
              "must auto-relaunch preserved old DotIsle when parent process exited");
        CHECK(containsLog(logs, L"已自动恢复启动原版本点屿主程序"), "recovery success must be logged");
    }

    // 3. 解压失败（hasParentProcess=true）-> 清理 stageDir 并自动重启原主程序
    {
        std::vector<std::wstring> logs;
        int cleanupStage = 0, stopCalls = 0, recoverCalls = 0;
        ApplyConfig cfg{L"5.6.5", kValidShaLower, /*hasParentProcess=*/true, true, true};
        ApplyCallbacks cb;
        cb.log = [&](const std::wstring& l) { logs.push_back(l); };
        cb.computePackageSha256 = [&]() { return kValidShaLower; };
        cb.extractPackage = [&](std::wstring& err) { err = L"解压更新包失败"; return false; };
        cb.cleanupStageDir = [&]() { ++cleanupStage; };
        cb.stopDirectoryProcesses = [&]() { ++stopCalls; return StopProcessesResult{true, 0, L""}; };
        cb.isMainAppRunning = [&]() { return false; };
        cb.launchMainApp = [&](bool confirm, std::wstring&) {
            if (!confirm) ++recoverCalls;
            return true;
        };

        const auto out = executeUpdaterApply(cfg, cb);
        CHECK(!out.ok && out.failureStage == ApplyFailureStage::ExtractFailed, "extract failure recorded");
        CHECK(cleanupStage == 1 && stopCalls == 0, "stageDir cleaned and stop not called");
        CHECK(out.attemptedRecovery && out.recoveredPreviousApp && recoverCalls == 1,
              "extract failure after parent handoff must relaunch preserved DotIsle");
    }

    // 4. 包内容校验失败（hasParentProcess=true）-> 清理 stageDir 并自动重启原主程序
    {
        std::vector<std::wstring> logs;
        int cleanupStage = 0, stopCalls = 0, recoverCalls = 0;
        ApplyConfig cfg{L"5.6.5", kValidShaLower, /*hasParentProcess=*/true, true, true};
        ApplyCallbacks cb;
        cb.log = [&](const std::wstring& l) { logs.push_back(l); };
        cb.computePackageSha256 = [&]() { return kValidShaLower; };
        cb.extractPackage = [&](std::wstring&) { return true; };
        cb.validatePayload = [&](std::wstring& err, size_t&) { err = L"更新文件摘要不符：README.md"; return false; };
        cb.cleanupStageDir = [&]() { ++cleanupStage; };
        cb.stopDirectoryProcesses = [&]() { ++stopCalls; return StopProcessesResult{true, 0, L""}; };
        cb.isMainAppRunning = [&]() { return false; };
        cb.launchMainApp = [&](bool confirm, std::wstring&) {
            if (!confirm) ++recoverCalls;
            return true;
        };

        const auto out = executeUpdaterApply(cfg, cb);
        CHECK(!out.ok && out.failureStage == ApplyFailureStage::PayloadValidationFailed, "validation failure recorded");
        CHECK(cleanupStage == 1 && stopCalls == 0, "stageDir cleaned and stop not called");
        CHECK(out.attemptedRecovery && out.recoveredPreviousApp && recoverCalls == 1,
              "payload validation failure after parent handoff must relaunch preserved DotIsle");
    }
}

void testPartialInstallFailureRollbackAndAutoRecovery() {
    // 1. 关闭了同目录 DotIsle（stoppedCount=1, hasParentProcess=false）后发生部分文件替换失败 -> 必须回滚并自动重启原主程序
    {
        std::vector<std::wstring> logs;
        int rollbackCalls = 0, cleanupStage = 0, recoverCalls = 0;
        ApplyConfig cfg{L"5.6.5", kValidShaLower, /*hasParentProcess=*/false, true, true};
        ApplyCallbacks cb;
        cb.log = [&](const std::wstring& l) { logs.push_back(l); };
        cb.computePackageSha256 = [&]() { return kValidShaLower; };
        cb.extractPackage = [&](std::wstring&) { return true; };
        cb.validatePayload = [&](std::wstring&, size_t& count) { count = 5; return true; };
        cb.stopDirectoryProcesses = [&]() { return StopProcessesResult{true, 1, L""}; };
        cb.installFiles = [&](std::wstring& err) { err = L"无法替换文件：dotisle_core.dll"; return false; };
        cb.rollbackFiles = [&]() { ++rollbackCalls; };
        cb.cleanupStageDir = [&]() { ++cleanupStage; };
        cb.isMainAppRunning = [&]() { return false; };
        cb.launchMainApp = [&](bool confirm, std::wstring&) {
            if (!confirm) ++recoverCalls;
            return true;
        };

        const auto out = executeUpdaterApply(cfg, cb);
        CHECK(!out.ok && out.failureStage == ApplyFailureStage::InstallFailed, "install failure recorded");
        CHECK(out.stoppedProcesses && out.rolledBack && rollbackCalls == 1, "partial install must rollback");
        CHECK(cleanupStage == 1, "stageDir cleaned after rollback");
        CHECK(out.attemptedRecovery && out.recoveredPreviousApp && recoverCalls == 1,
              "partial install failure after stopping DotIsle must auto-relaunch preserved DotIsle");
        CHECK(containsLog(logs, L"文件替换失败：无法替换文件：dotisle_core.dll"), "copy error logged");
        CHECK(containsLog(logs, L"已自动恢复启动原版本点屿主程序"), "recovery logged");
    }

    // 2. 离线 CLI 模式（hasParentProcess=false 且 stoppedCount=0）失败 -> 不应误拉起主程序（兼容 verify_update_matrix）
    {
        int rollbackCalls = 0, recoverCalls = 0;
        ApplyConfig cfg{L"5.6.5", kValidShaLower, /*hasParentProcess=*/false, true, true};
        ApplyCallbacks cb;
        cb.computePackageSha256 = [&]() { return kValidShaLower; };
        cb.extractPackage = [&](std::wstring&) { return true; };
        cb.validatePayload = [&](std::wstring&, size_t& count) { count = 5; return true; };
        cb.stopDirectoryProcesses = [&]() { return StopProcessesResult{true, 0, L""}; };
        cb.installFiles = [&](std::wstring& err) { err = L"无法替换文件：README.md"; return false; };
        cb.rollbackFiles = [&]() { ++rollbackCalls; };
        cb.launchMainApp = [&](bool confirm, std::wstring&) {
            if (!confirm) ++recoverCalls;
            return true;
        };

        const auto out = executeUpdaterApply(cfg, cb);
        CHECK(!out.ok && out.failureStage == ApplyFailureStage::InstallFailed, "offline install failure recorded");
        CHECK(rollbackCalls == 1, "offline partial install still rolls back");
        CHECK(!out.attemptedRecovery && recoverCalls == 0, "must not launch app when no app was running or stopped");
    }

    // 3. 新版启动失败 -> 回滚并自动重启旧版；若自动重启本身也失败则清晰记录错误日志且不崩溃
    {
        std::vector<std::wstring> logs;
        int rollbackCalls = 0;
        ApplyConfig cfg{L"5.6.5", kValidShaLower, /*hasParentProcess=*/true, true, true};
        ApplyCallbacks cb;
        cb.log = [&](const std::wstring& l) { logs.push_back(l); };
        cb.computePackageSha256 = [&]() { return kValidShaLower; };
        cb.extractPackage = [&](std::wstring&) { return true; };
        cb.validatePayload = [&](std::wstring&, size_t& count) { count = 5; return true; };
        cb.stopDirectoryProcesses = [&]() { return StopProcessesResult{true, 0, L""}; };
        cb.installFiles = [&](std::wstring&) { return true; };
        cb.rollbackFiles = [&]() { ++rollbackCalls; };
        cb.isMainAppRunning = [&]() { return false; };
        cb.launchMainApp = [&](bool confirm, std::wstring& err) {
            err = confirm ? L"新版启动后未能保持运行" : L"无法启动程序：5";
            return false;
        };

        const auto out = executeUpdaterApply(cfg, cb);
        CHECK(!out.ok && out.failureStage == ApplyFailureStage::LaunchNewFailed, "launch failure recorded");
        CHECK(rollbackCalls == 1 && out.rolledBack, "launch failure triggers rollback");
        CHECK(out.attemptedRecovery && !out.recoveredPreviousApp, "failed recovery recorded honestly");
        CHECK(out.recoveryError == L"无法启动程序：5", "recovery error preserved");
        CHECK(containsLog(logs, L"自动重启原版本点屿主程序失败：无法启动程序：5"), "recovery failure logged");
    }

    // 4. 抛出未预期异常时（且已关闭主程序）仍自动尝试恢复主程序
    {
        std::vector<std::wstring> logs;
        int recoverCalls = 0;
        ApplyConfig cfg{L"5.6.5", kValidShaLower, /*hasParentProcess=*/true, true, true};
        ApplyCallbacks cb;
        cb.log = [&](const std::wstring& l) { logs.push_back(l); };
        cb.computePackageSha256 = [&]() -> std::wstring { throw std::runtime_error("disk I/O error"); };
        cb.isMainAppRunning = [&]() { return false; };
        cb.launchMainApp = [&](bool confirm, std::wstring&) {
            if (!confirm) ++recoverCalls;
            return true;
        };

        const auto out = executeUpdaterApply(cfg, cb);
        CHECK(!out.ok && out.failureStage == ApplyFailureStage::Exception, "exception captured cleanly");
        CHECK(out.attemptedRecovery && out.recoveredPreviousApp && recoverCalls == 1,
              "exception path must still auto-recover preserved DotIsle");
        CHECK(containsLog(logs, L"更新异常：disk I/O error"), "exception message logged");
    }
}

void testPersistedSkippedVersionThreeStatesAndCorruptionProtection() {
    const auto stamp = std::chrono::steady_clock::now().time_since_epoch().count();
    const auto root = std::filesystem::temp_directory_path() /
                      ("dotisle_updater_state_test_" + std::to_string(stamp));
    std::error_code ec;
    std::filesystem::remove_all(root, ec);

    auto readAllBytes = [](const std::filesystem::path& p) -> std::string {
        std::ifstream ifs(p, std::ios::binary);
        return std::string((std::istreambuf_iterator<char>(ifs)), std::istreambuf_iterator<char>());
    };
    auto writeAllBytes = [](const std::filesystem::path& p, std::string_view data) {
        std::filesystem::create_directories(p.parent_path());
        std::ofstream ofs(p, std::ios::binary | std::ios::trunc);
        ofs.write(data.data(), static_cast<std::streamsize>(data.size()));
    };

    // 1. Clean install: missing updater_state.json -> Missing, empty skippedVersion
    {
        const auto cleanDir = root / "clean";
        const auto loaded = loadPersistedUpdaterState(cleanDir);
        CHECK(loaded.status == PersistedStateStatus::Missing, "clean install returns Missing");
        CHECK(loaded.skippedVersion.empty(), "clean install has empty skippedVersion");

        std::wstring err;
        CHECK(savePersistedUpdaterState(cleanDir, L"5.6.5", err), "save valid skippedVersion succeeds");
        CHECK(err.empty(), "no error on valid save");

        const auto reloaded = loadPersistedUpdaterState(cleanDir);
        CHECK(reloaded.status == PersistedStateStatus::Valid, "reloaded state is Valid");
        CHECK(reloaded.skippedVersion == L"5.6.5", "reloaded skippedVersion matches 5.6.5");

        // Save with leading 'v' and prerelease normalizes cleanly
        CHECK(savePersistedUpdaterState(cleanDir, L"v5.6.6-beta.1", err), "save prerelease with v prefix succeeds");
        const auto reloadedPre = loadPersistedUpdaterState(cleanDir);
        CHECK(reloadedPre.status == PersistedStateStatus::Valid && reloadedPre.skippedVersion == L"5.6.6-beta.1",
              "prerelease skippedVersion normalized and persisted");

        // Reject invalid SemVer without clobbering valid persisted state
        const std::string beforeBadWrite = readAllBytes(updaterStatePath(cleanDir));
        CHECK(!savePersistedUpdaterState(cleanDir, L"../5.6.7", err), "reject path traversal version");
        CHECK(!savePersistedUpdaterState(cleanDir, L"not-a-semver", err), "reject non-semver version");
        CHECK(!savePersistedUpdaterState(cleanDir, L"5.6.7\n", err), "reject control char in version");
        CHECK(readAllBytes(updaterStatePath(cleanDir)) == beforeBadWrite,
              "rejected invalid writes preserve existing valid updater_state.json");

        // Unskip (empty string) persists cleanly
        CHECK(savePersistedUpdaterState(cleanDir, L"", err), "unskip persists empty skippedVersion");
        const auto reloadedUnskip = loadPersistedUpdaterState(cleanDir);
        CHECK(reloadedUnskip.status == PersistedStateStatus::Valid && reloadedUnskip.skippedVersion.empty(),
              "reloaded unskip state is Valid with empty skippedVersion");
    }

    // 2. Upgrade migration: legacy JSON without schemaVersion, with UTF-8 BOM, extra fields, and 'v' prefix
    {
        const auto upgradeDir = root / "upgrade";
        writeAllBytes(updaterStatePath(upgradeDir),
                      "\xEF\xBB\xBF{\"skippedVersion\": \"v5.6.7\", \"legacyFlag\": true, \"nested\": [1, 2, {\"k\": \"v\"}]}");
        const auto loaded = loadPersistedUpdaterState(upgradeDir);
        CHECK(loaded.status == PersistedStateStatus::Valid, "legacy BOM JSON loads as Valid");
        CHECK(loaded.skippedVersion == L"5.6.7", "legacy skippedVersion strips v prefix");

        std::wstring err;
        CHECK(savePersistedUpdaterState(upgradeDir, L"5.6.8", err), "upgraded state can be updated");
        const auto reloaded = loadPersistedUpdaterState(upgradeDir);
        CHECK(reloaded.status == PersistedStateStatus::Valid && reloaded.skippedVersion == L"5.6.8",
              "upgraded state persists new skippedVersion");
    }

    // 3. Corrupted updater_state.json: must report Corrupted AND refuse overwrite (byte-for-byte preserved)
    {
        const std::vector<std::string> corruptSamples = {
            R"({"schemaVersion":2,"skippedVersion":"5.6.5"})",
            R"({"schemaVersion":1,"schemaVersion":1})",
            R"({"skippedVersion":"5.6.5","skippedVersion":null})",
            "{ \"skippedVersion\": \"5.6.5\", BROKEN",
            "[]",
            "{\"schemaVersion\": \"bad\", \"skippedVersion\": \"5.6.5\"}",
            "{\"schemaVersion\": 1, \"skippedVersion\": 12345}",
            "{\"schemaVersion\": 1, \"skippedVersion\": \"../evil\"}",
            "{\"schemaVersion\": 1, \"skippedVersion\": \"5.6.5\"} trailing",
        };
        for (size_t i = 0; i < corruptSamples.size(); ++i) {
            const auto corruptDir = root / ("corrupt_" + std::to_string(i));
            const auto stateFile = updaterStatePath(corruptDir);
            writeAllBytes(stateFile, corruptSamples[i]);

            const auto loaded = loadPersistedUpdaterState(corruptDir);
            CHECK(loaded.status == PersistedStateStatus::Corrupted, "corrupt updater_state.json detected");
            CHECK(loaded.skippedVersion.empty(), "corrupt state does not fabricate skippedVersion");
            CHECK(!loaded.errorMessage.empty(), "corrupt state provides diagnostic errorMessage");

            std::wstring err;
            CHECK(!savePersistedUpdaterState(corruptDir, L"5.6.9", err),
                  "savePersistedUpdaterState refuses to overwrite corrupted file on skip");
            CHECK(!savePersistedUpdaterState(corruptDir, L"", err),
                  "savePersistedUpdaterState refuses to overwrite corrupted file on unskip");
            CHECK(readAllBytes(stateFile) == corruptSamples[i],
                  "corrupted updater_state.json preserved byte-for-byte");
        }
    }

    std::filesystem::remove_all(root, ec);
}

void testExitCodeForApplyOutcomeAllStages() {
    ApplyOutcome okOut;
    okOut.ok = true;
    okOut.failureStage = ApplyFailureStage::None;
    CHECK(exitCodeForApplyOutcome(okOut) == 0, "successful apply outcome must return exit code 0");

    // 即使 failureStage 为 None，只要 ok==false 也必须返回非零退出码（兜底 1）
    ApplyOutcome unknownFail;
    unknownFail.ok = false;
    unknownFail.failureStage = ApplyFailureStage::None;
    CHECK(exitCodeForApplyOutcome(unknownFail) != 0, "failed outcome with None stage must still return non-zero");

    const std::array<ApplyFailureStage, 10> failureStages = {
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
    for (const auto stage : failureStages) {
        ApplyOutcome failOut;
        failOut.ok = false;
        failOut.failureStage = stage;
        CHECK(exitCodeForApplyOutcome(failOut) > 0, "every failure stage must map to a positive non-zero exit code");
    }
}

struct SyntheticZipEntry {
    std::string name;
    std::string payload;
    uint16_t versionMadeBy = 0x0014; // MS-DOS, ZIP 2.0
    uint32_t externalAttr = 0;
};

std::vector<uint8_t> buildSyntheticZip(const std::vector<SyntheticZipEntry>& entries) {
    auto push16 = [](std::vector<uint8_t>& buf, uint16_t v) {
        buf.push_back(static_cast<uint8_t>(v & 0xFFu));
        buf.push_back(static_cast<uint8_t>((v >> 8) & 0xFFu));
    };
    auto push32 = [](std::vector<uint8_t>& buf, uint32_t v) {
        buf.push_back(static_cast<uint8_t>(v & 0xFFu));
        buf.push_back(static_cast<uint8_t>((v >> 8) & 0xFFu));
        buf.push_back(static_cast<uint8_t>((v >> 16) & 0xFFu));
        buf.push_back(static_cast<uint8_t>((v >> 24) & 0xFFu));
    };

    std::vector<uint8_t> out;
    std::vector<uint32_t> localOffsets;
    localOffsets.reserve(entries.size());

    for (const auto& e : entries) {
        localOffsets.push_back(static_cast<uint32_t>(out.size()));
        push32(out, 0x04034b50u); // Local file header
        push16(out, 20);
        push16(out, 0);
        push16(out, 0); // store
        push16(out, 0);
        push16(out, 0);
        push32(out, 0); // crc32 (预检不依赖 crc)
        push32(out, static_cast<uint32_t>(e.payload.size()));
        push32(out, static_cast<uint32_t>(e.payload.size()));
        push16(out, static_cast<uint16_t>(e.name.size()));
        push16(out, 0);
        out.insert(out.end(), e.name.begin(), e.name.end());
        out.insert(out.end(), e.payload.begin(), e.payload.end());
    }

    const uint32_t cdOffset = static_cast<uint32_t>(out.size());
    for (size_t i = 0; i < entries.size(); ++i) {
        const auto& e = entries[i];
        push32(out, 0x02014b50u); // Central directory header
        push16(out, e.versionMadeBy);
        push16(out, 20);
        push16(out, 0);
        push16(out, 0);
        push16(out, 0);
        push16(out, 0);
        push32(out, 0);
        push32(out, static_cast<uint32_t>(e.payload.size()));
        push32(out, static_cast<uint32_t>(e.payload.size()));
        push16(out, static_cast<uint16_t>(e.name.size()));
        push16(out, 0);
        push16(out, 0);
        push16(out, 0);
        push16(out, 0);
        push32(out, e.externalAttr);
        push32(out, localOffsets[i]);
        out.insert(out.end(), e.name.begin(), e.name.end());
    }
    const uint32_t cdSize = static_cast<uint32_t>(out.size()) - cdOffset;

    push32(out, 0x06054b50u); // EOCD
    push16(out, 0);
    push16(out, 0);
    push16(out, static_cast<uint16_t>(entries.size()));
    push16(out, static_cast<uint16_t>(entries.size()));
    push32(out, cdSize);
    push32(out, cdOffset);
    push16(out, 0);
    return out;
}

void testZipArchivePreflightBlocksZipSlipAndSymlinks() {
    // 1. 合法归档必须放行
    {
        const auto okZip = buildSyntheticZip({
            {"LyricIsland-6.0.2/LyricIsland.exe", "MZ"},
            {"LyricIsland-6.0.2/Assets/Sounds/notification-soft.wav", "RIFF"},
            {"LyricIsland-6.0.2/RuntimeFiles.json", "{}"},
        });
        std::wstring err;
        CHECK(validateZipArchiveBytes(okZip, err), "valid portable ZIP must pass preflight");
        CHECK(err.empty(), "valid ZIP must leave err empty");
    }

    // 本地文件头和中央目录必须同名，条目计数应覆盖整个目录。
    {
        auto zip = buildSyntheticZip({{"first.txt", "a"}, {"second.txt", "b"}});
        std::wstring err;
        zip[30] = 'F';
        CHECK(!validateZipArchiveBytes(zip, err), "mismatched local name must be rejected");
        zip[30] = 'f';
        zip[zip.size() - 22 + 8] = 1;
        zip[zip.size() - 22 + 10] = 1;
        CHECK(!validateZipArchiveBytes(zip, err), "unaccounted directory entries must be rejected");
    }

    // 2. Zip Slip / 绝对路径 / 盘符 / 反斜杠越界 / 空字节必须 100% 拦截
    std::string nulName = "good";
    nulName.push_back('\0');
    nulName.append("evil.txt");
    const std::vector<std::string> badNames = {
        "../evil.txt",
        "LyricIsland-6.0.2/../../evil.txt",
        "..\\evil.txt",
        "sub\\..\\..\\evil.txt",
        "/etc/passwd",
        "\\Windows\\win.ini",
        "C:\\Windows\\evil.dll",
        "D:/evil.exe",
        "file.txt:ads",
        nulName,
    };
    for (const auto& bad : badNames) {
        const auto maliciousZip = buildSyntheticZip({
            {"LyricIsland-6.0.2/LyricIsland.exe", "MZ"},
            {bad, "pwned"},
        });
        std::wstring err;
        CHECK(!validateZipArchiveBytes(maliciousZip, err), "malicious ZIP entry must be blocked");
        CHECK(!err.empty(), "blocked ZIP entry must return Chinese diagnostic error");
    }

    // 3. Unix 符号链接属性（0120000）必须 100% 拦截
    {
        SyntheticZipEntry symlinkEntry;
        symlinkEntry.name = "LyricIsland-6.0.2/escape-link";
        symlinkEntry.payload = "/etc/passwd";
        symlinkEntry.versionMadeBy = (3u << 8) | 20u;           // Unix
        symlinkEntry.externalAttr = (0120777u << 16);           // S_IFLNK | 0777
        const auto symlinkZip = buildSyntheticZip({
            {"LyricIsland-6.0.2/LyricIsland.exe", "MZ"},
            symlinkEntry,
        });
        std::wstring err;
        CHECK(!validateZipArchiveBytes(symlinkZip, err), "Unix symlink entry must be blocked");
        CHECK(err.find(L"符号链接") != std::wstring::npos, "symlink rejection error must mention 符号链接");
    }

    // 4. 磁盘端到端预检验证：恶意 ZIP 文件被拦截且不会在目标目录之外创建任何文件
    {
        const auto root = std::filesystem::temp_directory_path() / "dotisle_zip_preflight_test";
        std::error_code ec;
        std::filesystem::remove_all(root, ec);
        const auto stageDir = root / "stage";
        std::filesystem::create_directories(stageDir, ec);
        const auto zipFile = root / "evil.zip";
        const auto evilZip = buildSyntheticZip({{"../escaped.txt", "evil"}});
        {
            std::ofstream out(zipFile, std::ios::binary | std::ios::trunc);
            out.write(reinterpret_cast<const char*>(evilZip.data()), static_cast<std::streamsize>(evilZip.size()));
        }
        std::wstring err;
        CHECK(!validateZipArchiveForExtract(zipFile, err), "disk preflight must reject Zip Slip archive");
        CHECK(!std::filesystem::exists(root / "escaped.txt", ec), "no file may be created outside stageDir");
        std::filesystem::remove_all(root, ec);
    }
}

void testPostUpdateFlagAndBadgeProjection() {
    const std::array<std::wstring_view, 2> argsWithFlag = {L"--demo", L"--post-update"};
    const std::array<std::wstring_view, 2> argsWithoutFlag = {L"--demo", L"--wait-pid"};
    CHECK(parsePostUpdateLaunchFlag(argsWithFlag), "--post-update flag must be detected");
    CHECK(!parsePostUpdateLaunchFlag(argsWithoutFlag), "absent --post-update must return false");
    CHECK(!parsePostUpdateLaunchFlag({}), "empty args must return false");

    const auto visible = projectUpdateBadgeState(true, true, L"6.0.4");
    CHECK(visible.visible && visible.version == L"6.0.4" &&
          visible.trayLabel == L"发现新版本 v6.0.4" && visible.targetPage == L"about",
          "active unskipped update projects visible badge with about route");

    const auto skipped = projectUpdateBadgeState(true, false, L"6.0.4");
    CHECK(!skipped.visible && skipped.trayLabel.empty(),
          "skipped update must suppress badge projection");

    const auto none = projectUpdateBadgeState(false, false, L"");
    CHECK(!none.visible, "no update available must keep badge hidden");
}

} // namespace

int main() {
    testDownloadPreflightManifestChecks();
    testPreflightOrderingBeforeStopAndRecoveryOnParentExit();
    testPartialInstallFailureRollbackAndAutoRecovery();
    testPersistedSkippedVersionThreeStatesAndCorruptionProtection();
    testExitCodeForApplyOutcomeAllStages();
    testZipArchivePreflightBlocksZipSlipAndSymlinks();
    testPostUpdateFlagAndBadgeProjection();

    if (g_failures != 0) {
        std::fprintf(stderr, "updater_core_test: FAILED (%d failures, %d passed)\n", g_failures, g_passed);
        return 1;
    }
    std::printf("updater_core_test: ALL %d CHECKS PASSED\n", g_passed);
    return 0;
}
