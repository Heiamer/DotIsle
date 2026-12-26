// 纯 C++23 更新器清单前置检查与失败自动恢复主程序单元测试（支持 Linux ASan/UBSan 与 Windows MSVC CTest）。
// 覆盖：清单 URL 缺失、清单下载失败、清单格式损坏/缺少目标资产、用户取消、下载后摘要不匹配、
// 预检顺序（关闭进程前完成校验/解压/包验证）、校验/解压/验证/部分替换/启动失败后的回滚与自动重启主程序、
// 自动重启失败记录日志、无运行主程序（pid=0 & stopped=0）时不误拉起主程序、以及完整成功路径。

#include "updater_core.h"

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

void testPeriodicUpdateSchedulerAndTrayNotice() {
    using namespace island::updater_core;

    // 1. 默认配置契约：45 秒启动延迟、24 小时周期、30 分钟初始失败退避、12 小时上限
    {
        PeriodicUpdateScheduler sched;
        CHECK(sched.config().startupDelayMs == 45'000ULL, "default startup delay is 45s");
        CHECK(sched.config().checkIntervalMs == 86'400'000ULL, "default check interval is 24h");
        CHECK(sched.config().initialFailureBackoffMs == 1'800'000ULL, "default failure backoff is 30m");
        CHECK(sched.config().maxFailureBackoffMs == 43'200'000ULL, "default max failure backoff is 12h");

        // 首次评估进入启动延迟等待
        const auto d0 = sched.evaluate(1'000ULL, true, true, L"idle");
        CHECK(!d0.shouldCheck && d0.reason == PeriodicCheckSkipReason::StartupDelayPending,
              "first tick defers by startup delay");
        CHECK(d0.remainingMs == 45'000ULL, "startup delay remaining is 45s");

        // 非生产环境（测试管道或无媒体宿主）拒绝后台自动检查
        const auto dNonProd = sched.evaluate(50'000ULL, true, false, L"idle");
        CHECK(!dNonProd.shouldCheck && dNonProd.reason == PeriodicCheckSkipReason::NotProduction,
              "non-production skips periodic check");

        // 启动延迟到期后允许触发检查
        const auto dDue = sched.evaluate(46'000ULL, true, true, L"idle");
        CHECK(dDue.shouldCheck && dDue.reason == PeriodicCheckSkipReason::None,
              "startup delay elapsed triggers periodic check");

        // 标记开始后，进行中状态禁止重入
        sched.markCheckStarted(46'000ULL);
        const auto dInFlight = sched.evaluate(47'000ULL, true, true, L"checking");
        CHECK(!dInFlight.shouldCheck && dInFlight.reason == PeriodicCheckSkipReason::InFlight,
              "in-flight check blocks re-entry");

        // 检查成功后，下一次检查顺延 24 小时
        sched.markCheckCompleted(48'000ULL, true);
        CHECK(sched.consecutiveFailures() == 0u, "success resets consecutive failures");
        const auto dWait = sched.evaluate(48'000ULL + 1'000ULL, true, true, L"upToDate");
        CHECK(!dWait.shouldCheck && dWait.reason == PeriodicCheckSkipReason::IntervalNotElapsed,
              "24h interval enforced after success");
        CHECK(dWait.remainingMs == 86'400'000ULL - 1'000ULL, "remaining ms matches 24h interval");

        // 24 小时到期后再次触发
        const uint64_t nextDay = 48'000ULL + 86'400'000ULL;
        const auto dNextDay = sched.evaluate(nextDay, true, true, L"upToDate");
        CHECK(dNextDay.shouldCheck, "triggers again after 24h elapsed");

        // 已就绪待安装或正在应用更新时，不覆盖 ready 状态
        const auto dReady = sched.evaluate(nextDay + 1'000ULL, true, true, L"ready");
        CHECK(!dReady.shouldCheck && dReady.reason == PeriodicCheckSkipReason::UpdateReadyOrApplying,
              "ready phase blocks periodic re-check");
        const auto dApplying = sched.evaluate(nextDay + 1'000ULL, true, true, L"applying");
        CHECK(!dApplying.shouldCheck && dApplying.reason == PeriodicCheckSkipReason::UpdateReadyOrApplying,
              "applying phase blocks periodic re-check");
    }

    // 2. 失败指数退避与上限，以及成功后恢复 24 小时周期
    {
        PeriodicCheckConfig cfg;
        cfg.startupDelayMs = 1'000ULL;
        cfg.checkIntervalMs = 24ULL * 60ULL * 60ULL * 1000ULL;
        cfg.initialFailureBackoffMs = 30ULL * 60ULL * 1000ULL;
        cfg.maxFailureBackoffMs = 12ULL * 60ULL * 60ULL * 1000ULL;
        PeriodicUpdateScheduler sched(cfg);

        uint64_t t = 10'000ULL;
        CHECK(!sched.evaluate(t, true, true, L"idle").shouldCheck, "startup delay before first check");
        t += 1'000ULL;
        CHECK(sched.evaluate(t, true, true, L"idle").shouldCheck, "first check due");

        // 第 1 次失败 -> 退避 30 分钟
        sched.markCheckStarted(t);
        sched.markCheckCompleted(t + 500ULL, false);
        CHECK(sched.consecutiveFailures() == 1u, "failure count = 1");
        const auto b1 = sched.evaluate(t + 500ULL + 1'000ULL, true, true, L"failed");
        CHECK(!b1.shouldCheck && b1.reason == PeriodicCheckSkipReason::BackoffActive, "backoff active after failure 1");
        CHECK(b1.remainingMs == cfg.initialFailureBackoffMs - 1'000ULL, "failure 1 backoff is 30m");

        // 第 2 次失败 -> 退避 60 分钟
        t = sched.nextDueMs();
        CHECK(sched.evaluate(t, true, true, L"failed").shouldCheck, "retry due after failure 1 backoff");
        sched.markCheckStarted(t);
        sched.markCheckCompleted(t, false);
        CHECK(sched.consecutiveFailures() == 2u, "failure count = 2");
        CHECK(sched.remainingMs(t) == 60ULL * 60ULL * 1000ULL, "failure 2 backoff is 60m");

        // 连续多次失败后封顶于 12 小时
        for (int i = 0; i < 10; ++i) {
            t = sched.nextDueMs();
            sched.markCheckStarted(t);
            sched.markCheckCompleted(t, false);
        }
        CHECK(sched.remainingMs(t) == cfg.maxFailureBackoffMs, "exponential backoff caps at 12h");

        // 恢复成功后立即重置退避为 24 小时
        t = sched.nextDueMs();
        sched.markCheckStarted(t);
        sched.markCheckCompleted(t, true);
        CHECK(sched.consecutiveFailures() == 0u, "success resets failure counter");
        CHECK(sched.remainingMs(t) == cfg.checkIntervalMs, "success restores 24h interval");
    }

    // 3. 关闭开关即时停用与重新开启恢复调度
    {
        PeriodicUpdateScheduler sched;
        CHECK(!sched.evaluate(1'000ULL, true, true, L"idle").shouldCheck, "init enabled");
        sched.onEnabledChanged(false, 2'000ULL);
        CHECK(!sched.isEnabled(), "scheduler disabled immediately");
        CHECK(sched.remainingMs(2'000ULL) == 0ULL, "remainingMs is 0 when disabled");
        const auto dOff = sched.evaluate(100'000ULL, false, true, L"idle");
        CHECK(!dOff.shouldCheck && dOff.reason == PeriodicCheckSkipReason::Disabled,
              "disabled switch immediately blocks check");

        // 重新开启后按启动延迟安全调度，不产生负数/溢出
        const auto dReEnable = sched.evaluate(100'000ULL, true, true, L"idle");
        CHECK(!dReEnable.shouldCheck && dReEnable.reason == PeriodicCheckSkipReason::StartupDelayPending,
              "re-enable before any completed check schedules startup delay");
        CHECK(sched.evaluate(145'000ULL, true, true, L"idle").shouldCheck,
              "re-enabled scheduler triggers after delay");
    }

    // 4. 取消检查不会导致调度器卡死
    {
        PeriodicUpdateScheduler sched;
        (void)sched.evaluate(1'000ULL, true, true, L"idle");
        sched.markCheckStarted(46'000ULL);
        sched.markCancelled(47'000ULL);
        CHECK(!sched.isInFlight(), "cancelled clears in-flight flag");
        CHECK(sched.remainingMs(47'000ULL) == sched.config().checkIntervalMs,
              "cancelled reschedules next interval");
    }

    // 4b. 首次即调用 onEnabledChanged(false) 必须置 initialized_ = true；
    //     首次检查被取消（无已完成记录）后，开机超过 24h 的机器重开开关不得立即重检，须按 startupDelayMs 调度
    {
        PeriodicUpdateScheduler freshDisabled;
        CHECK(!freshDisabled.isInitialized(), "fresh scheduler starts uninitialized");
        freshDisabled.onEnabledChanged(false, 5'000ULL);
        CHECK(freshDisabled.isInitialized(), "onEnabledChanged(false) marks scheduler initialized");
        CHECK(!freshDisabled.isEnabled(), "onEnabledChanged(false) disables scheduler");
        CHECK(freshDisabled.remainingMs(5'000ULL) == 0ULL, "disabled scheduler has 0 remainingMs");

        PeriodicUpdateScheduler uptimeSched;
        constexpr uint64_t kUptimeOver24h = 100'000'000ULL; // > 86,400,000ms (24h)
        CHECK(!uptimeSched.evaluate(kUptimeOver24h, true, true, L"idle").shouldCheck,
              "initial evaluate on >24h uptime defers by startup delay");
        uptimeSched.markCheckStarted(kUptimeOver24h + 45'000ULL);
        uptimeSched.markCancelled(kUptimeOver24h + 46'000ULL);
        // 关闭开关再重新开启（此时 lastCompletedMs_ 仍为 0，开机时长 > 24h）
        uptimeSched.onEnabledChanged(false, kUptimeOver24h + 47'000ULL);
        CHECK(uptimeSched.isInitialized() && !uptimeSched.isEnabled(), "disabled after first cancel");
        const uint64_t reEnableAt = kUptimeOver24h + 48'000ULL;
        const auto dReEnable = uptimeSched.evaluate(reEnableAt, true, true, L"idle");
        CHECK(!dReEnable.shouldCheck && dReEnable.reason == PeriodicCheckSkipReason::StartupDelayPending,
              "re-enabling after cancelled first check on >24h uptime must NOT immediately re-check");
        CHECK(dReEnable.remainingMs == uptimeSched.config().startupDelayMs,
              "re-enabling after cancelled first check schedules full startupDelayMs");
        CHECK(uptimeSched.evaluate(reEnableAt + uptimeSched.config().startupDelayMs, true, true, L"idle").shouldCheck,
              "re-enabled scheduler triggers once startupDelayMs elapses");
    }

    // 4c. remainingMsToMinuteBucketSeconds 边界与防 uint64_t 溢出测试
    {
        CHECK(remainingMsToMinuteBucketSeconds(0ULL) == 0ULL, "0ms -> 0s");
        CHECK(remainingMsToMinuteBucketSeconds(1ULL) == 60ULL, "1ms -> 60s");
        CHECK(remainingMsToMinuteBucketSeconds(59'999ULL) == 60ULL, "59999ms -> 60s");
        CHECK(remainingMsToMinuteBucketSeconds(60'000ULL) == 60ULL, "60000ms -> 60s");
        CHECK(remainingMsToMinuteBucketSeconds(60'001ULL) == 120ULL, "60001ms -> 120s");
        CHECK(remainingMsToMinuteBucketSeconds(86'400'000ULL) == 86'400ULL, "24h -> 86400s");

        constexpr uint64_t kMaxU64 = ~uint64_t{0};
        // 旧写法 (remMs + 59999) / 60000 * 60 在此边界会发生 uint64_t 溢出回绕为 0
        const uint64_t nearMax = kMaxU64 - 59'998ULL;
        const uint64_t bucketNearMax = remainingMsToMinuteBucketSeconds(nearMax);
        const uint64_t bucketMax = remainingMsToMinuteBucketSeconds(kMaxU64);
        CHECK(bucketNearMax > 0ULL, "near UINT64_MAX must not wrap to 0");
        CHECK(bucketMax >= bucketNearMax, "UINT64_MAX bucket must be monotonic and non-overflowing");
        CHECK(bucketMax % 60ULL == 0ULL, "bucket is always a multiple of 60s");
    }

    // 5. 托盘更新提示与跳过版本尊重（computeTrayUpdateNotice）
    {
        const auto avail = computeTrayUpdateNotice(L"available", L"v5.7.0", L"");
        CHECK(avail.available && !avail.readyToInstall && avail.version == L"5.7.0",
              "available notice exposes normalized version");
        CHECK(avail.menuLabel == L"发现新版本 v5.7.0（立即更新）",
              "available notice menu label matches");

        // 跳过版本必须严格抑制托盘提示
        const auto skippedMatch = computeTrayUpdateNotice(L"available", L"5.7.0", L"v5.7.0");
        CHECK(!skippedMatch.available && skippedMatch.menuLabel.empty(),
              "available version matching skippedVersion is suppressed");

        const auto skippedPhase = computeTrayUpdateNotice(L"skipped", L"5.7.0", L"5.7.0");
        CHECK(!skippedPhase.available, "skipped phase does not surface tray update item");

        // 新版本高于已跳过版本时正常提示
        const auto newerThanSkipped = computeTrayUpdateNotice(L"available", L"5.7.1", L"5.7.0");
        CHECK(newerThanSkipped.available && newerThanSkipped.version == L"5.7.1",
              "newer version than skippedVersion surfaces tray update item");

        // 已下载并校验就绪时显示“立即安装更新”
        const auto ready = computeTrayUpdateNotice(L"ready", L"5.7.0", L"");
        CHECK(ready.available && ready.readyToInstall && ready.menuLabel == L"立即安装更新 v5.7.0",
              "ready notice marks readyToInstall and install label");

        // 非法版本号与无关阶段不提示
        CHECK(!computeTrayUpdateNotice(L"available", L"../5.7.0", L"").available,
              "invalid semver rejected in tray notice");
        CHECK(!computeTrayUpdateNotice(L"upToDate", L"5.6.4", L"").available,
              "upToDate phase does not surface tray notice");
        CHECK(!computeTrayUpdateNotice(L"idle", L"5.6.4", L"").available,
              "idle phase does not surface tray notice");
    }
}

} // namespace

int main() {
    testDownloadPreflightManifestChecks();
    testPreflightOrderingBeforeStopAndRecoveryOnParentExit();
    testPartialInstallFailureRollbackAndAutoRecovery();
    testPersistedSkippedVersionThreeStatesAndCorruptionProtection();
    testPeriodicUpdateSchedulerAndTrayNotice();

    if (g_failures != 0) {
        std::fprintf(stderr, "updater_core_test: FAILED (%d failures, %d passed)\n", g_failures, g_passed);
        return 1;
    }
    std::printf("updater_core_test: ALL %d CHECKS PASSED\n", g_passed);
    return 0;
}
