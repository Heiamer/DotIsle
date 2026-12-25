#pragma once

// 纯 C++23 更新器预检、状态机与失败自动恢复核心模块（零 Win32/WinRT 依赖，支持 Linux ASan/UBSan 与 Windows MSVC 双端测试）。
// 职责：
// 1. 下载安装包前强制先拉取并校验 SHA-256 清单，清单缺失/拉取失败/格式无效时立即以明确错误中止，绝不误报“校验和不匹配”；
// 2. 在关闭运行中 DotIsle 之前尽量完成全部预检（摘要格式、安装包 SHA-256、目录安全、解压与清单完整性校验）；
// 3. 若关闭 DotIsle 后（或父进程已退出交接后）任意阶段失败，自动检测并尝试重新拉起保留的旧版本 DotIsle 主程序并记录清晰日志。

#include "updater_security.h"

#include <algorithm>
#include <cctype>
#include <cstddef>
#include <exception>
#include <filesystem>
#include <fstream>
#include <functional>
#include <sstream>
#include <string>
#include <string_view>

namespace island::updater_core {

inline constexpr size_t kMaxShaManifestBytes = 256 * 1024;

inline bool isAsciiHexChar(char ch) noexcept {
    return (ch >= '0' && ch <= '9') ||
           (ch >= 'a' && ch <= 'f') ||
           (ch >= 'A' && ch <= 'F');
}

inline bool isWideHexChar(wchar_t ch) noexcept {
    return (ch >= L'0' && ch <= L'9') ||
           (ch >= L'a' && ch <= L'f') ||
           (ch >= L'A' && ch <= L'F');
}

inline bool isValidSha256Hex(std::wstring_view hash) noexcept {
    if (hash.size() != 64) return false;
    for (wchar_t ch : hash) {
        if (!isWideHexChar(ch)) return false;
    }
    return true;
}

inline std::wstring normalizeSha256HexLower(std::wstring_view hash) {
    if (!isValidSha256Hex(hash)) return {};
    std::wstring out;
    out.reserve(64);
    for (wchar_t ch : hash) {
        out.push_back(toAsciiLower(ch));
    }
    return out;
}

inline std::string_view stripUtf8BomInline(std::string_view sv) noexcept {
    if (sv.size() >= 3 &&
        static_cast<unsigned char>(sv[0]) == 0xEF &&
        static_cast<unsigned char>(sv[1]) == 0xBB &&
        static_cast<unsigned char>(sv[2]) == 0xBF) {
        sv.remove_prefix(3);
    }
    return sv;
}

inline std::string wideAsciiToStringSafe(std::wstring_view ws) {
    std::string out;
    out.reserve(ws.size());
    for (wchar_t ch : ws) {
        const auto code = static_cast<unsigned long>(ch);
        if (code < 0x20UL || code >= 0x7FUL) return {};
        out.push_back(static_cast<char>(code));
    }
    return out;
}

inline std::wstring asciiToWideSafe(std::string_view s) {
    std::wstring out;
    out.reserve(s.size());
    for (unsigned char ch : s) {
        if (ch < 0x20 || ch >= 0x7F) return {};
        out.push_back(static_cast<wchar_t>(ch));
    }
    return out;
}

/// 头部内联纯 C++23 SHA-256 清单解析器（不依赖 config_backup.cpp，方便 DotIsle.Updater 独立链接）。
inline std::wstring extractSha256FromManifest(std::string_view manifest, std::wstring_view assetName) {
    if (manifest.empty() || manifest.size() > kMaxShaManifestBytes) return {};
    const std::string assetAscii = wideAsciiToStringSafe(assetName);
    if (assetAscii.empty() || assetAscii.size() > 256) return {};
    for (char ch : assetAscii) {
        if (ch == '/' || ch == '\\') return {};
    }

    manifest = stripUtf8BomInline(manifest);
    size_t pos = 0;
    while (pos < manifest.size()) {
        const size_t nl = manifest.find('\n', pos);
        std::string_view line = (nl == std::string_view::npos)
                                    ? manifest.substr(pos)
                                    : manifest.substr(pos, nl - pos);
        pos = (nl == std::string_view::npos) ? manifest.size() : nl + 1;
        if (!line.empty() && line.back() == '\r') line.remove_suffix(1);
        line = stripUtf8BomInline(line);

        std::istringstream ls{std::string(line)};
        std::string hash;
        std::string name;
        if (!(ls >> hash >> name)) continue;
        if (!name.empty() && name.front() == '*') name.erase(0, 1);
        if (name != assetAscii || hash.size() != 64) continue;

        bool validHex = true;
        for (char& ch : hash) {
            if (!isAsciiHexChar(ch)) {
                validHex = false;
                break;
            }
            ch = static_cast<char>(std::tolower(static_cast<unsigned char>(ch)));
        }
        if (validHex) return asciiToWideSafe(hash);
    }
    return {};
}

// ---------------------------------------------------------------------------
// 1. 下载前 SHA-256 清单前置预检状态机（供 updater.cpp 使用）
// ---------------------------------------------------------------------------

enum class DownloadPreflightStatus {
    Ok,
    InvalidVersionOrUrl,
    MissingManifestUrl,
    Cancelled,
    ManifestFetchFailed,
    ManifestInvalidOrMissingAsset,
};

struct DownloadPreflightInput {
    std::wstring version;
    std::wstring packageUrl;
    std::wstring shaUrl;
    std::wstring packageName;
    bool allowLoopback = false;
};

struct DownloadPreflightResult {
    DownloadPreflightStatus status = DownloadPreflightStatus::InvalidVersionOrUrl;
    std::wstring safeVersion;
    std::wstring expectedSha256;
    std::wstring userMessage;
};

using FetchManifestFn = std::function<bool(const std::wstring& shaUrl, std::string& outBody, std::wstring& outErr)>;
using IsCancelledFn = std::function<bool()>;

/// 下载安装包前执行前置安全校验与 SHA-256 清单预检：
/// 仅当清单成功下载且包含目标安装包的有效 64 位十六进制 SHA-256 摘要时返回 Ok。
inline DownloadPreflightResult runDownloadPreflight(const DownloadPreflightInput& input,
                                                    const FetchManifestFn& fetchManifest,
                                                    const IsCancelledFn& isCancelled = {}) {
    DownloadPreflightResult res;
    res.safeVersion = sanitizeSemverVersion(input.version);
    if (res.safeVersion.empty() || !isAllowedUpdaterUrl(input.packageUrl, input.allowLoopback)) {
        res.status = DownloadPreflightStatus::InvalidVersionOrUrl;
        res.userMessage = L"更新版本或下载地址未通过安全校验，原程序保持不变";
        return res;
    }

    if (input.shaUrl.empty()) {
        res.status = DownloadPreflightStatus::MissingManifestUrl;
        res.userMessage = L"缺少 SHA-256 校验清单地址，已中止下载，原程序保持不变";
        return res;
    }

    if (!isAllowedUpdaterUrl(input.shaUrl, input.allowLoopback)) {
        res.status = DownloadPreflightStatus::InvalidVersionOrUrl;
        res.userMessage = L"更新版本或下载地址未通过安全校验，原程序保持不变";
        return res;
    }

    if (isCancelled && isCancelled()) {
        res.status = DownloadPreflightStatus::Cancelled;
        res.userMessage = L"更新已取消，原程序保持不变";
        return res;
    }

    std::string manifestBody;
    std::wstring fetchErr;
    if (!fetchManifest || !fetchManifest(input.shaUrl, manifestBody, fetchErr)) {
        if (isCancelled && isCancelled()) {
            res.status = DownloadPreflightStatus::Cancelled;
            res.userMessage = L"更新已取消，原程序保持不变";
            return res;
        }
        res.status = DownloadPreflightStatus::ManifestFetchFailed;
        res.userMessage = L"无法下载 SHA-256 校验清单：" +
                          (fetchErr.empty() ? L"网络请求失败" : fetchErr) +
                          L"，已中止下载，原程序保持不变";
        return res;
    }

    const std::wstring expectedHash = extractSha256FromManifest(manifestBody, input.packageName);
    if (!isValidSha256Hex(expectedHash)) {
        res.status = DownloadPreflightStatus::ManifestInvalidOrMissingAsset;
        res.userMessage = L"SHA-256 校验清单格式无效或缺少目标安装包摘要，已中止下载，原程序保持不变";
        return res;
    }

    res.status = DownloadPreflightStatus::Ok;
    res.expectedSha256 = expectedHash;
    return res;
}

/// 下载完成后的真实文件摘要比对（仅在前置清单通过后调用，避免将清单缺失误报为校验和不匹配）。
inline bool verifyDownloadedDigest(std::wstring_view expectedSha256,
                                   std::wstring_view actualSha256,
                                   std::wstring& outMessage) {
    const std::wstring expectedNorm = normalizeSha256HexLower(expectedSha256);
    const std::wstring actualNorm = normalizeSha256HexLower(actualSha256);
    if (expectedNorm.empty() || actualNorm.empty() || expectedNorm != actualNorm) {
        outMessage = L"更新包 SHA-256 校验失败，原程序保持不变";
        return false;
    }
    return true;
}

// ---------------------------------------------------------------------------
// 2. 独立更新器预检、安装、回滚与主程序自动恢复状态机（供 updater_app.cpp 使用）
// ---------------------------------------------------------------------------

enum class ApplyFailureStage {
    None,
    InvalidShaFormat,
    PackageShaMismatch,
    UnsafeStagePath,
    UnsafeBackupPath,
    ExtractFailed,
    PayloadValidationFailed,
    StopProcessesFailed,
    InstallFailed,
    LaunchNewFailed,
    Exception,
};

struct ApplyConfig {
    std::wstring version;
    std::wstring expectedSha256;
    bool hasParentProcess = false;
    bool stagePathSafe = true;
    bool backupPathSafe = true;
};

struct StopProcessesResult {
    bool ok = true;
    size_t stoppedCount = 0;
    std::wstring error;
};

struct ApplyCallbacks {
    std::function<void(std::wstring title, std::wstring subtitle, std::wstring value, float progress, bool failed)> setUi;
    std::function<void(const std::wstring& line)> log;
    std::function<std::wstring()> computePackageSha256;
    std::function<bool(std::wstring& err)> extractPackage;
    std::function<bool(std::wstring& err, size_t& fileCount)> validatePayload;
    std::function<void()> cleanupStageDir;
    std::function<void()> cleanupBackupDir;
    std::function<void()> waitForParentExit;
    std::function<StopProcessesResult()> stopDirectoryProcesses;
    std::function<bool(std::wstring& err)> installFiles;
    std::function<void()> rollbackFiles;
    std::function<bool(bool confirm, std::wstring& err)> launchMainApp;
    std::function<bool()> isMainAppRunning;
    std::function<void()> cleanupObsoleteFiles;
};

struct ApplyOutcome {
    bool ok = false;
    ApplyFailureStage failureStage = ApplyFailureStage::None;
    bool stoppedProcesses = false;
    bool rolledBack = false;
    bool attemptedRecovery = false;
    bool recoveredPreviousApp = false;
    std::wstring uiTitle;
    std::wstring uiSubtitle;
    std::wstring logMessage;
    std::wstring recoveryError;
    int uiHoldMs = 1400;
};

inline ApplyOutcome executeUpdaterApply(const ApplyConfig& cfg, const ApplyCallbacks& cb) {
    ApplyOutcome outcome;
    bool stageDirty = false;
    bool appNeedsRecovery = cfg.hasParentProcess;

    auto emitLog = [&](const std::wstring& msg) {
        if (cb.log && !msg.empty()) cb.log(msg);
    };
    auto emitUi = [&](std::wstring title, std::wstring sub, std::wstring val, float prog, bool failed = false) {
        if (cb.setUi) cb.setUi(std::move(title), std::move(sub), std::move(val), prog, failed);
    };

    auto finishFailure = [&](ApplyFailureStage stage,
                             std::wstring title,
                             std::wstring detail,
                             std::wstring logMsg,
                             int waitMs) -> ApplyOutcome {
        outcome.ok = false;
        outcome.failureStage = stage;
        outcome.uiTitle = title;
        outcome.uiSubtitle = detail;
        outcome.logMessage = logMsg;
        outcome.uiHoldMs = waitMs;

        if (stageDirty && cb.cleanupStageDir) {
            cb.cleanupStageDir();
            stageDirty = false;
        }
        emitLog(logMsg);

        if (appNeedsRecovery) {
            if (cfg.hasParentProcess && !outcome.stoppedProcesses && cb.waitForParentExit) {
                cb.waitForParentExit();
            }
            const bool alreadyRunning = cb.isMainAppRunning ? cb.isMainAppRunning() : false;
            if (alreadyRunning) {
                emitLog(L"原版本点屿主程序仍在运行，无需重新拉起");
            } else {
                outcome.attemptedRecovery = true;
                emitLog(L"更新失败，正在自动重新启动保留的原版本点屿主程序");
                std::wstring recErr;
                if (cb.launchMainApp && cb.launchMainApp(false, recErr)) {
                    outcome.recoveredPreviousApp = true;
                    emitLog(L"已自动恢复启动原版本点屿主程序");
                } else {
                    outcome.recoveryError = recErr.empty() ? L"无法启动原版本主程序" : recErr;
                    emitLog(L"自动重启原版本点屿主程序失败：" + outcome.recoveryError);
                }
            }
        }

        emitUi(std::move(title), std::move(detail), L"", 0.f, true);
        return outcome;
    };

    try {
        // 1. 前置预检：在关闭运行中的 DotIsle 进程之前，先完成摘要格式、安装包 SHA-256、目录安全、解压与包完整性校验
        emitUi(L"正在校验更新包 v" + cfg.version, L"校验下载文件完整性，确保安全替换", L"20%", 0.20f);
        const std::wstring expectedNorm = normalizeSha256HexLower(cfg.expectedSha256);
        if (expectedNorm.empty()) {
            return finishFailure(ApplyFailureStage::InvalidShaFormat,
                                 L"校验失败",
                                 L"缺少有效的更新包摘要，原程序保持不变",
                                 L"更新包摘要格式无效",
                                 3000);
        }

        const std::wstring actualSha = cb.computePackageSha256 ? cb.computePackageSha256() : std::wstring{};
        const std::wstring actualNorm = normalizeSha256HexLower(actualSha);
        if (actualNorm.empty() || actualNorm != expectedNorm) {
            return finishFailure(ApplyFailureStage::PackageShaMismatch,
                                 L"校验失败",
                                 L"更新包摘要不匹配，原程序保持不变",
                                 L"更新包 SHA-256 校验失败",
                                 3000);
        }
        emitLog(L"更新包 SHA-256 校验通过");

        if (!cfg.stagePathSafe) {
            return finishFailure(ApplyFailureStage::UnsafeStagePath,
                                 L"路径校验失败",
                                 L"更新暂存目录未通过安全校验，原程序保持不变",
                                 L"stageDir 越界，已拒绝删除与解压",
                                 3500);
        }
        if (!cfg.backupPathSafe) {
            return finishFailure(ApplyFailureStage::UnsafeBackupPath,
                                 L"路径校验失败",
                                 L"更新备份目录未通过安全校验，原程序保持不变",
                                 L"backupDir 越界，已拒绝删除与备份",
                                 3500);
        }

        // 2. 解压并校验更新包内容（仍未触碰目标目录，也未关闭同目录进程）
        emitUi(L"正在解压更新 v" + cfg.version, L"正在展开并预检新版运行文件…", L"48%", 0.48f);
        stageDirty = true;
        std::wstring extractErr;
        if (!cb.extractPackage || !cb.extractPackage(extractErr)) {
            return finishFailure(ApplyFailureStage::ExtractFailed,
                                 L"解压更新包失败",
                                 L"无法展开更新归档，原程序保持不变",
                                 extractErr.empty() ? L"解压更新包失败" : extractErr,
                                 3500);
        }

        std::wstring validateErr;
        size_t fileCount = 0;
        if (!cb.validatePayload || !cb.validatePayload(validateErr, fileCount)) {
            return finishFailure(ApplyFailureStage::PayloadValidationFailed,
                                 L"更新包校验失败",
                                 L"更新包内容不完整或与版本不符，原程序保持不变",
                                 validateErr.empty() ? L"更新包内容校验失败" : validateErr,
                                 3500);
        }
        emitLog(L"更新包内容校验通过，共 " + std::to_wstring(fileCount) + L" 个文件");

        // 3. 预检全部通过后，再等待父进程退出并关闭同安装目录下的点屿进程
        emitUi(L"正在准备安装 v" + cfg.version, L"等待点屿主程序保存数据并退出…", L"", -1.f);
        if (cfg.hasParentProcess && cb.waitForParentExit) {
            cb.waitForParentExit();
        }

        emitUi(L"正在准备安装 v" + cfg.version, L"正在关闭同目录的点屿进程…", L"", -1.f);
        if (cb.stopDirectoryProcesses) {
            const StopProcessesResult stopRes = cb.stopDirectoryProcesses();
            if (stopRes.stoppedCount > 0) {
                outcome.stoppedProcesses = true;
                appNeedsRecovery = true;
            }
            if (!stopRes.ok) {
                return finishFailure(ApplyFailureStage::StopProcessesFailed,
                                     L"无法关闭占用程序",
                                     L"请手动退出点屿后重试，原程序保持不变",
                                     stopRes.error.empty() ? L"无法关闭同目录的点屿进程，请手动退出后重试" : stopRes.error,
                                     3500);
            }
        }

        // 4. 备份并替换文件（保留用户 Data/ 目录），失败自动回滚并恢复旧版主程序
        emitUi(L"正在安装更新 v" + cfg.version, L"正在替换程序文件，请勿断电或关闭…", L"78%", 0.78f);
        std::wstring copyErr;
        if (!cb.installFiles || !cb.installFiles(copyErr)) {
            const std::wstring errText = copyErr.empty() ? L"文件替换失败" : copyErr;
            emitLog(L"文件替换失败：" + errText);
            if (cb.rollbackFiles) {
                cb.rollbackFiles();
                outcome.rolledBack = true;
            }
            return finishFailure(ApplyFailureStage::InstallFailed,
                                 L"文件替换失败",
                                 L"已恢复到原版本，诊断日志已保留",
                                 errText,
                                 3500);
        }

        // 5. 启动并确认新版，失败则回滚并自动重新拉起保留的旧版本主程序
        emitUi(L"正在启动新版点屿 v" + cfg.version, L"正在启动并确认新版运行…", L"88%", 0.88f);
        std::wstring launchErr;
        if (!cb.launchMainApp || !cb.launchMainApp(true, launchErr)) {
            if (cb.rollbackFiles) {
                cb.rollbackFiles();
                outcome.rolledBack = true;
            }
            appNeedsRecovery = true;
            return finishFailure(ApplyFailureStage::LaunchNewFailed,
                                 L"新版启动失败",
                                 L"已恢复到原版本，诊断日志已保留",
                                 L"新版启动失败：" + (launchErr.empty() ? L"新版启动后未能保持运行" : launchErr),
                                 3500);
        }

        // 6. 清理旧版本遗留未修改文件及临时目录
        if (cb.cleanupObsoleteFiles) cb.cleanupObsoleteFiles();
        if (cb.cleanupStageDir) {
            cb.cleanupStageDir();
            stageDirty = false;
        }
        if (cb.cleanupBackupDir) cb.cleanupBackupDir();

        emitLog(L"更新完成 v" + cfg.version);
        emitUi(L"更新已完成 v" + cfg.version, L"点屿已就绪，正在重新启动", L"100%", 1.f);
        outcome.ok = true;
        outcome.uiTitle = L"更新已完成 v" + cfg.version;
        outcome.uiSubtitle = L"点屿已就绪，正在重新启动";
        outcome.logMessage = L"更新完成 v" + cfg.version;
        outcome.uiHoldMs = 1400;
        return outcome;
    } catch (const std::exception& error) {
        std::wstring whatW;
        for (unsigned char ch : std::string_view(error.what())) {
            whatW.push_back(static_cast<wchar_t>(ch));
        }
        return finishFailure(ApplyFailureStage::Exception,
                             L"更新失败",
                             L"更新过程出现异常，原程序保持不变",
                             L"更新异常：" + whatW,
                             3500);
    } catch (...) {
        return finishFailure(ApplyFailureStage::Exception,
                             L"更新失败",
                             L"更新过程出现异常，原程序保持不变",
                             L"更新过程发生未知异常",
                             3500);
    }
}

// ---------------------------------------------------------------------------
// 3. 跳过版本（updateSkip / updateUnskip）纯 C++23 状态转移与磁盘持久化核心
// ---------------------------------------------------------------------------

inline constexpr const wchar_t* kUpdaterStateFileName = L"updater_state.json";
inline constexpr size_t kMaxUpdaterStateBytes = 4096;

inline bool isUpdaterBusyPhase(std::wstring_view phase) noexcept {
    return phase == L"checking" || phase == L"downloading" ||
           phase == L"verifying" || phase == L"applying";
}

struct SkipTransitionState {
    std::wstring phase = L"idle";
    std::wstring version;
    std::wstring skippedVersion;
    std::wstring source;
    std::wstring packageUrl;
    std::wstring message;
};

inline bool applySkipTransition(SkipTransitionState& state,
                                std::wstring_view requestedVersion) {
    if (isUpdaterBusyPhase(state.phase)) {
        return false;
    }
    std::wstring target = requestedVersion.empty()
                              ? sanitizeSemverVersion(state.version)
                              : sanitizeSemverVersion(requestedVersion);
    if (target.empty()) {
        target = sanitizeSemverVersion(state.version);
    }
    if (target.empty()) {
        return false;
    }
    state.skippedVersion = target;
    state.phase = L"skipped";
    state.message = L"已跳过此次更新 v" + target;
    return true;
}

inline bool applyUnskipTransition(SkipTransitionState& state,
                                  std::wstring_view currentVersion) {
    if (isUpdaterBusyPhase(state.phase)) {
        return false;
    }
    state.skippedVersion.clear();
    if (state.phase == L"skipped") {
        if (!state.packageUrl.empty() && !state.version.empty() &&
            isNewerSemver(state.version, currentVersion)) {
            state.phase = L"available";
            state.message = L"发现新版本 v" + state.version + L"（来源：" + state.source + L"）";
        } else {
            state.phase = L"idle";
            state.message = L"已恢复更新提示，可重新检查更新";
        }
    }
    return true;
}

/// 从 `dataDir/updater_state.json` 读取持久化的 `skippedVersion`（严格 SemVer 校验）。
/// 文件缺失返回空且 `*outCorrupted = false`；文件损坏/超限/格式非法返回空且 `*outCorrupted = true`，不覆盖原文件。
inline std::wstring loadPersistedSkippedVersion(const std::filesystem::path& dataDir,
                                                bool* outCorrupted = nullptr) {
    if (outCorrupted) *outCorrupted = false;
    if (dataDir.empty()) return {};
    const std::filesystem::path filePath = dataDir / kUpdaterStateFileName;
    std::error_code ec;
    if (!std::filesystem::exists(filePath, ec) || ec) {
        return {};
    }
    const auto sz = std::filesystem::file_size(filePath, ec);
    if (ec || sz > kMaxUpdaterStateBytes) {
        if (outCorrupted) *outCorrupted = true;
        return {};
    }
    std::ifstream ifs(filePath, std::ios::binary);
    if (!ifs) {
        if (outCorrupted) *outCorrupted = true;
        return {};
    }
    std::string raw(static_cast<size_t>(sz), '\0');
    if (sz > 0) {
        ifs.read(raw.data(), static_cast<std::streamsize>(sz));
        if (!ifs) {
            if (outCorrupted) *outCorrupted = true;
            return {};
        }
    }
    std::string_view sv = stripUtf8BomInline(raw);
    auto skipWs = [&](size_t& pos) {
        while (pos < sv.size() &&
               (sv[pos] == ' ' || sv[pos] == '\t' || sv[pos] == '\r' || sv[pos] == '\n')) {
            ++pos;
        }
    };
    size_t pos = 0;
    skipWs(pos);
    if (pos >= sv.size() || sv[pos] != '{') {
        if (outCorrupted) *outCorrupted = true;
        return {};
    }
    ++pos;
    bool foundKey = false;
    std::string extracted;
    while (pos < sv.size()) {
        skipWs(pos);
        if (pos < sv.size() && sv[pos] == '}') {
            ++pos;
            skipWs(pos);
            if (pos != sv.size()) {
                if (outCorrupted) *outCorrupted = true;
                return {};
            }
            if (!foundKey || extracted.empty()) return {};
            std::wstring wide = asciiToWideSafe(extracted);
            std::wstring clean = sanitizeSemverVersion(wide);
            if (clean.empty()) {
                if (outCorrupted) *outCorrupted = true;
                return {};
            }
            return clean;
        }
        if (pos >= sv.size() || sv[pos] != '"') {
            if (outCorrupted) *outCorrupted = true;
            return {};
        }
        ++pos;
        const size_t keyStart = pos;
        while (pos < sv.size() && sv[pos] != '"') {
            if (sv[pos] == '\\' || static_cast<unsigned char>(sv[pos]) < 0x20) {
                if (outCorrupted) *outCorrupted = true;
                return {};
            }
            ++pos;
        }
        if (pos >= sv.size()) {
            if (outCorrupted) *outCorrupted = true;
            return {};
        }
        const std::string_view key = sv.substr(keyStart, pos - keyStart);
        ++pos; // closing quote
        skipWs(pos);
        if (pos >= sv.size() || sv[pos] != ':') {
            if (outCorrupted) *outCorrupted = true;
            return {};
        }
        ++pos;
        skipWs(pos);
        if (pos >= sv.size() || sv[pos] != '"') {
            if (outCorrupted) *outCorrupted = true;
            return {};
        }
        ++pos;
        const size_t valStart = pos;
        while (pos < sv.size() && sv[pos] != '"') {
            if (sv[pos] == '\\' || static_cast<unsigned char>(sv[pos]) < 0x20) {
                if (outCorrupted) *outCorrupted = true;
                return {};
            }
            ++pos;
        }
        if (pos >= sv.size()) {
            if (outCorrupted) *outCorrupted = true;
            return {};
        }
        const std::string_view val = sv.substr(valStart, pos - valStart);
        ++pos; // closing quote
        if (key == "skippedVersion") {
            foundKey = true;
            extracted.assign(val);
        }
        skipWs(pos);
        if (pos < sv.size() && sv[pos] == ',') {
            ++pos;
            continue;
        }
        if (pos < sv.size() && sv[pos] == '}') {
            continue;
        }
        if (outCorrupted) *outCorrupted = true;
        return {};
    }
    if (outCorrupted) *outCorrupted = true;
    return {};
}

/// 原子持久化 `skippedVersion` 到 `dataDir/updater_state.json`。
/// 传入空字符串表示清除跳过状态。
inline bool savePersistedSkippedVersion(const std::filesystem::path& dataDir,
                                        std::wstring_view version) {
    if (dataDir.empty()) return true;
    std::string asciiVer;
    if (!version.empty()) {
        const std::wstring clean = sanitizeSemverVersion(version);
        if (clean.empty()) return false;
        asciiVer = wideAsciiToStringSafe(clean);
        if (asciiVer.empty()) return false;
    }
    std::error_code ec;
    std::filesystem::create_directories(dataDir, ec);
    if (ec) return false;
    const std::filesystem::path target = dataDir / kUpdaterStateFileName;
    const std::filesystem::path tmp = dataDir / L"updater_state.json.tmp";
    const std::string payload = "{\"skippedVersion\":\"" + asciiVer + "\"}\n";
    {
        std::ofstream ofs(tmp, std::ios::binary | std::ios::trunc);
        if (!ofs) return false;
        ofs.write(payload.data(), static_cast<std::streamsize>(payload.size()));
        ofs.flush();
        if (!ofs) return false;
    }
    std::filesystem::rename(tmp, target, ec);
    if (ec) {
        std::error_code rmEc;
        std::filesystem::remove(target, rmEc);
        ec.clear();
        std::filesystem::rename(tmp, target, ec);
        if (ec) {
            std::filesystem::remove(tmp, rmEc);
            return false;
        }
    }
    return true;
}

} // namespace island::updater_core
