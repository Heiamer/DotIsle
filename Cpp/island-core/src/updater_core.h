#pragma once

// 纯 C++23 更新器预检、状态机与失败自动恢复核心模块（零 Win32/WinRT 依赖，支持 Linux ASan/UBSan 与 Windows MSVC 双端测试）。
// 职责：
// 1. 下载安装包前强制先拉取并校验 SHA-256 清单，清单缺失/拉取失败/格式无效时立即以明确错误中止，绝不误报“校验和不匹配”；
// 2. 在关闭运行中 DotIsle 之前尽量完成全部预检（摘要格式、安装包 SHA-256、目录安全、解压与清单完整性校验）；
// 3. 若关闭 DotIsle 后（或父进程已退出交接后）任意阶段失败，自动检测并尝试重新拉起保留的旧版本 DotIsle 主程序并记录清晰日志。

#include "updater_security.h"

#include <algorithm>
#include <atomic>
#include <cctype>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <exception>
#include <filesystem>
#include <fstream>
#include <functional>
#include <span>
#include <sstream>
#include <string>
#include <string_view>
#include <vector>

namespace island::updater_core {

inline constexpr size_t kMaxShaManifestBytes = 256 * 1024;
inline constexpr size_t kMaxUpdaterStateBytes = 64 * 1024;
inline constexpr std::string_view kUpdaterStateFileName = "updater_state.json";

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

[[nodiscard]] constexpr int exitCodeForApplyOutcome(const ApplyOutcome& outcome) noexcept {
    if (outcome.ok) return 0;
    const int stageCode = static_cast<int>(outcome.failureStage);
    return stageCode > 0 ? stageCode : 1;
}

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
// 3. skippedVersion 持久化（updater_state.json）与损坏文件字节保留保护
// ---------------------------------------------------------------------------

enum class PersistedStateStatus {
    Missing,
    Valid,
    Corrupted,
};

struct PersistedUpdaterState {
    PersistedStateStatus status = PersistedStateStatus::Missing;
    std::wstring skippedVersion;
    std::wstring errorMessage;
};

namespace detail {

class StrictJsonCursor {
public:
    explicit StrictJsonCursor(std::string_view input) noexcept : sv_(input) {}

    void skipWs() noexcept {
        while (pos_ < sv_.size()) {
            const char c = sv_[pos_];
            if (c == ' ' || c == '\t' || c == '\r' || c == '\n') {
                ++pos_;
            } else {
                break;
            }
        }
    }

    bool eof() const noexcept { return pos_ >= sv_.size(); }

    bool peek(char& out) const noexcept {
        if (pos_ >= sv_.size()) return false;
        out = sv_[pos_];
        return true;
    }

    bool consume(char expected) noexcept {
        if (pos_ >= sv_.size() || sv_[pos_] != expected) return false;
        ++pos_;
        return true;
    }

    bool parseString(std::string& out) {
        out.clear();
        if (!consume('"')) return false;
        while (pos_ < sv_.size()) {
            const unsigned char ch = static_cast<unsigned char>(sv_[pos_++]);
            if (ch == '"') return true;
            if (ch < 0x20u) return false; // unescaped control char
            if (ch == '\\') {
                if (pos_ >= sv_.size()) return false;
                const char esc = sv_[pos_++];
                switch (esc) {
                    case '"': out.push_back('"'); break;
                    case '\\': out.push_back('\\'); break;
                    case '/': out.push_back('/'); break;
                    case 'b': out.push_back('\b'); break;
                    case 'f': out.push_back('\f'); break;
                    case 'n': out.push_back('\n'); break;
                    case 'r': out.push_back('\r'); break;
                    case 't': out.push_back('\t'); break;
                    case 'u': {
                        if (pos_ + 4u > sv_.size()) return false;
                        uint32_t code = 0u;
                        for (int i = 0; i < 4; ++i) {
                            const char h = sv_[pos_++];
                            if (!isAsciiHexChar(h)) return false;
                            code <<= 4u;
                            if (h >= '0' && h <= '9') code |= static_cast<uint32_t>(h - '0');
                            else if (h >= 'a' && h <= 'f') code |= static_cast<uint32_t>(h - 'a' + 10);
                            else code |= static_cast<uint32_t>(h - 'A' + 10);
                        }
                        if (code <= 0x7Fu) {
                            out.push_back(static_cast<char>(code));
                        } else if (code <= 0x7FFu) {
                            out.push_back(static_cast<char>(0xC0u | (code >> 6u)));
                            out.push_back(static_cast<char>(0x80u | (code & 0x3Fu)));
                        } else {
                            out.push_back(static_cast<char>(0xE0u | (code >> 12u)));
                            out.push_back(static_cast<char>(0x80u | ((code >> 6u) & 0x3Fu)));
                            out.push_back(static_cast<char>(0x80u | (code & 0x3Fu)));
                        }
                        break;
                    }
                    default:
                        return false;
                }
            } else {
                out.push_back(static_cast<char>(ch));
            }
        }
        return false;
    }

    bool parsePositiveInteger(int64_t& out) {
        skipWs();
        if (pos_ >= sv_.size()) return false;
        const size_t start = pos_;
        if (sv_[pos_] == '0') {
            ++pos_;
            if (pos_ < sv_.size() && sv_[pos_] >= '0' && sv_[pos_] <= '9') return false;
            return false; // schemaVersion must be >= 1
        }
        if (sv_[pos_] < '1' || sv_[pos_] > '9') return false;
        int64_t val = 0;
        while (pos_ < sv_.size() && sv_[pos_] >= '0' && sv_[pos_] <= '9') {
            const int digit = sv_[pos_++] - '0';
            if (val > 1000000LL) return false;
            val = val * 10 + digit;
        }
        if (pos_ == start) return false;
        if (pos_ < sv_.size() && (sv_[pos_] == '.' || sv_[pos_] == 'e' || sv_[pos_] == 'E')) {
            return false;
        }
        out = val;
        return true;
    }

    bool parseNull() noexcept {
        if (sv_.substr(pos_).starts_with("null")) {
            pos_ += 4u;
            return true;
        }
        return false;
    }

    bool skipValue(int depth = 0) {
        if (depth > 16) return false;
        skipWs();
        char ch = '\0';
        if (!peek(ch)) return false;
        if (ch == '"') {
            std::string dummy;
            return parseString(dummy);
        }
        if (ch == '{') {
            ++pos_;
            skipWs();
            if (consume('}')) return true;
            for (;;) {
                skipWs();
                std::string key;
                if (!parseString(key)) return false;
                skipWs();
                if (!consume(':')) return false;
                if (!skipValue(depth + 1)) return false;
                skipWs();
                if (consume('}')) return true;
                if (!consume(',')) return false;
            }
        }
        if (ch == '[') {
            ++pos_;
            skipWs();
            if (consume(']')) return true;
            for (;;) {
                if (!skipValue(depth + 1)) return false;
                skipWs();
                if (consume(']')) return true;
                if (!consume(',')) return false;
            }
        }
        if (sv_.substr(pos_).starts_with("true")) {
            pos_ += 4u;
            return true;
        }
        if (sv_.substr(pos_).starts_with("false")) {
            pos_ += 5u;
            return true;
        }
        if (parseNull()) return true;
        return skipNumber();
    }

private:
    bool skipNumber() noexcept {
        if (pos_ < sv_.size() && sv_[pos_] == '-') ++pos_;
        if (pos_ >= sv_.size()) return false;
        if (sv_[pos_] == '0') {
            ++pos_;
            if (pos_ < sv_.size() && sv_[pos_] >= '0' && sv_[pos_] <= '9') return false;
        } else if (sv_[pos_] >= '1' && sv_[pos_] <= '9') {
            while (pos_ < sv_.size() && sv_[pos_] >= '0' && sv_[pos_] <= '9') ++pos_;
        } else {
            return false;
        }
        if (pos_ < sv_.size() && sv_[pos_] == '.') {
            ++pos_;
            if (pos_ >= sv_.size() || sv_[pos_] < '0' || sv_[pos_] > '9') return false;
            while (pos_ < sv_.size() && sv_[pos_] >= '0' && sv_[pos_] <= '9') ++pos_;
        }
        if (pos_ < sv_.size() && (sv_[pos_] == 'e' || sv_[pos_] == 'E')) {
            ++pos_;
            if (pos_ < sv_.size() && (sv_[pos_] == '+' || sv_[pos_] == '-')) ++pos_;
            if (pos_ >= sv_.size() || sv_[pos_] < '0' || sv_[pos_] > '9') return false;
            while (pos_ < sv_.size() && sv_[pos_] >= '0' && sv_[pos_] <= '9') ++pos_;
        }
        return true;
    }

    std::string_view sv_;
    size_t pos_ = 0u;
};

} // namespace detail

inline std::filesystem::path updaterStatePath(const std::filesystem::path& dataDir) {
    if (dataDir.empty()) return {};
    return dataDir / std::filesystem::path(std::string(kUpdaterStateFileName));
}

inline PersistedUpdaterState parsePersistedUpdaterStateBytes(std::string_view rawBytes) {
    PersistedUpdaterState res;
    const std::string_view stripped = stripUtf8BomInline(rawBytes);
    if (stripped.empty() || stripped.size() > kMaxUpdaterStateBytes) {
        res.status = PersistedStateStatus::Corrupted;
        res.errorMessage = L"updater_state.json 为空或超过大小上限，原文件已保留";
        return res;
    }

    detail::StrictJsonCursor cur(stripped);
    cur.skipWs();
    if (!cur.consume('{')) {
        res.status = PersistedStateStatus::Corrupted;
        res.errorMessage = L"updater_state.json 格式无效，原文件已保留";
        return res;
    }

    bool seenSchema = false, seenSkipped = false;
    std::wstring parsedSkipped;
    cur.skipWs();
    if (!cur.consume('}')) {
        for (;;) {
            cur.skipWs();
            std::string key;
            if (!cur.parseString(key)) {
                res.status = PersistedStateStatus::Corrupted;
                res.errorMessage = L"updater_state.json 字段名解析失败，原文件已保留";
                return res;
            }
            cur.skipWs();
            if (!cur.consume(':')) {
                res.status = PersistedStateStatus::Corrupted;
                res.errorMessage = L"updater_state.json 语法错误，原文件已保留";
                return res;
            }
            cur.skipWs();
            if (key == "schemaVersion") {
                int64_t schemaVer = 0;
                if (seenSchema || !cur.parsePositiveInteger(schemaVer) || schemaVer != 1) {
                    res.status = PersistedStateStatus::Corrupted;
                    res.errorMessage = L"updater_state.json 的 schemaVersion 无效，原文件已保留";
                    return res;
                }
                seenSchema = true;
            } else if (key == "skippedVersion") {
                if (seenSkipped) {
                    res.status = PersistedStateStatus::Corrupted;
                    res.errorMessage = L"updater_state.json 的 skippedVersion 重复，原文件已保留";
                    return res;
                }
                seenSkipped = true;
                char nextCh = '\0';
                if (!cur.peek(nextCh)) {
                    res.status = PersistedStateStatus::Corrupted;
                    res.errorMessage = L"updater_state.json 的 skippedVersion 截断，原文件已保留";
                    return res;
                }
                if (nextCh == 'n') {
                    if (!cur.parseNull()) {
                        res.status = PersistedStateStatus::Corrupted;
                        res.errorMessage = L"updater_state.json 的 skippedVersion 类型无效，原文件已保留";
                        return res;
                    }
                    parsedSkipped.clear();
                } else if (nextCh == '"') {
                    std::string rawVer;
                    if (!cur.parseString(rawVer)) {
                        res.status = PersistedStateStatus::Corrupted;
                        res.errorMessage = L"updater_state.json 的 skippedVersion 字符串无效，原文件已保留";
                        return res;
                    }
                    if (rawVer.empty()) {
                        parsedSkipped.clear();
                    } else {
                        const std::wstring wideVer = asciiToWideSafe(rawVer);
                        const std::wstring safeVer = sanitizeSemverVersion(wideVer);
                        if (safeVer.empty()) {
                            res.status = PersistedStateStatus::Corrupted;
                            res.errorMessage = L"updater_state.json 的 skippedVersion 未通过 SemVer 校验，原文件已保留";
                            return res;
                        }
                        parsedSkipped = safeVer;
                    }
                } else {
                    res.status = PersistedStateStatus::Corrupted;
                    res.errorMessage = L"updater_state.json 的 skippedVersion 类型无效，原文件已保留";
                    return res;
                }
            } else {
                if (!cur.skipValue()) {
                    res.status = PersistedStateStatus::Corrupted;
                    res.errorMessage = L"updater_state.json 包含非法字段值，原文件已保留";
                    return res;
                }
            }
            cur.skipWs();
            if (cur.consume('}')) break;
            if (!cur.consume(',')) {
                res.status = PersistedStateStatus::Corrupted;
                res.errorMessage = L"updater_state.json 缺少分隔符，原文件已保留";
                return res;
            }
        }
    }

    cur.skipWs();
    if (!cur.eof()) {
        res.status = PersistedStateStatus::Corrupted;
        res.errorMessage = L"updater_state.json 存在尾随非法内容，原文件已保留";
        return res;
    }

    res.status = PersistedStateStatus::Valid;
    res.skippedVersion = std::move(parsedSkipped);
    return res;
}

inline PersistedUpdaterState loadPersistedUpdaterState(const std::filesystem::path& dataDir) {
    PersistedUpdaterState res;
    const auto statePath = updaterStatePath(dataDir);
    if (statePath.empty()) {
        res.status = PersistedStateStatus::Missing;
        return res;
    }

    std::error_code ec;
    const auto st = std::filesystem::symlink_status(statePath, ec);
    if (ec) {
        if (ec == std::errc::no_such_file_or_directory) {
            res.status = PersistedStateStatus::Missing;
            return res;
        }
        res.status = PersistedStateStatus::Corrupted;
        res.errorMessage = L"无法读取 updater_state.json 文件状态，原文件已保留";
        return res;
    }
    if (!std::filesystem::exists(st)) {
        res.status = PersistedStateStatus::Missing;
        return res;
    }
    if (std::filesystem::is_symlink(st) || !std::filesystem::is_regular_file(st)) {
        res.status = PersistedStateStatus::Corrupted;
        res.errorMessage = L"updater_state.json 不是常规文件或为符号链接，原文件已保留";
        return res;
    }

    const auto fsize = std::filesystem::file_size(statePath, ec);
    if (ec || fsize == 0u || fsize > kMaxUpdaterStateBytes) {
        res.status = PersistedStateStatus::Corrupted;
        res.errorMessage = L"updater_state.json 大小异常，原文件已保留";
        return res;
    }

    std::ifstream ifs(statePath, std::ios::binary);
    if (!ifs.is_open()) {
        res.status = PersistedStateStatus::Corrupted;
        res.errorMessage = L"无法打开 updater_state.json，原文件已保留";
        return res;
    }
    std::string raw(static_cast<size_t>(fsize), '\0');
    ifs.read(raw.data(), static_cast<std::streamsize>(raw.size()));
    if (!ifs || static_cast<size_t>(ifs.gcount()) != raw.size()) {
        res.status = PersistedStateStatus::Corrupted;
        res.errorMessage = L"读取 updater_state.json 失败，原文件已保留";
        return res;
    }
    return parsePersistedUpdaterStateBytes(raw);
}

// 原子写入 updater_state.json：
// - 严格校验 SemVer（空串表示清空 skippedVersion）；
// - 若磁盘上已有损坏的 updater_state.json，绝不覆盖破坏现场，直接返回 false。
inline bool savePersistedUpdaterState(const std::filesystem::path& dataDir,
                                      std::wstring_view skippedVersion,
                                      std::wstring& outError) {
    outError.clear();
    if (dataDir.empty()) {
        outError = L"未启用持久化数据目录";
        return false;
    }

    std::string safeAscii;
    if (!skippedVersion.empty()) {
        const std::wstring safeWide = sanitizeSemverVersion(skippedVersion);
        if (safeWide.empty()) {
            outError = L"跳过版本号未通过 SemVer 安全校验";
            return false;
        }
        safeAscii = wideAsciiToStringSafe(safeWide);
        if (safeAscii.empty()) {
            outError = L"跳过版本号包含非法字符";
            return false;
        }
    }

    // 损坏保护：若磁盘文件已损坏，严禁静默覆盖破坏现场
    const auto existing = loadPersistedUpdaterState(dataDir);
    if (existing.status == PersistedStateStatus::Corrupted) {
        outError = existing.errorMessage.empty()
                       ? L"updater_state.json 已损坏，原文件已保留，拒绝覆盖写入"
                       : existing.errorMessage;
        return false;
    }

    std::error_code ec;
    const auto dirSt = std::filesystem::symlink_status(dataDir, ec);
    if (!ec && std::filesystem::exists(dirSt) && std::filesystem::is_symlink(dirSt)) {
        outError = L"数据目录为符号链接，拒绝写入 updater_state.json";
        return false;
    }
    std::filesystem::create_directories(dataDir, ec);
    if (ec) {
        outError = L"无法创建更新状态数据目录";
        return false;
    }

    const auto statePath = updaterStatePath(dataDir);
    const auto dstSt = std::filesystem::symlink_status(statePath, ec);
    if (!ec && std::filesystem::exists(dstSt) && std::filesystem::is_symlink(dstSt)) {
        outError = L"updater_state.json 为符号链接，拒绝覆盖";
        return false;
    }

    static std::atomic<uint64_t> tempSeq{0u};
    const auto stamp = std::chrono::steady_clock::now().time_since_epoch().count();
    const uint64_t seq = tempSeq.fetch_add(1u, std::memory_order_relaxed);
    const auto tmpPath = dataDir / (".updater_state." + std::to_string(stamp) + "." + std::to_string(seq) + ".tmp");

    const std::string payload =
        "{\n"
        "  \"schemaVersion\": 1,\n"
        "  \"skippedVersion\": \"" + safeAscii + "\"\n"
        "}\n";

    {
        std::ofstream ofs(tmpPath, std::ios::binary | std::ios::trunc);
        if (!ofs.is_open()) {
            outError = L"无法创建 updater_state.json 临时文件";
            return false;
        }
        ofs.write(payload.data(), static_cast<std::streamsize>(payload.size()));
        ofs.flush();
        if (!ofs.good()) {
            ofs.close();
            std::filesystem::remove(tmpPath, ec);
            outError = L"写入 updater_state.json 临时文件失败";
            return false;
        }
    }

    std::filesystem::rename(tmpPath, statePath, ec);
    if (ec) {
        std::error_code rmEc;
        std::filesystem::remove(tmpPath, rmEc);
        outError = L"原子替换 updater_state.json 失败";
        return false;
    }
    return true;
}

// ---------------------------------------------------------------------------
// 4. 自动更新 6 小时周期调度器与可用更新主动提醒状态判定
// ---------------------------------------------------------------------------

inline constexpr uint64_t kAutoUpdateCheckIntervalMs = 6ULL * 60ULL * 60ULL * 1000ULL; // 6 小时

class AutoUpdateScheduler {
public:
    explicit AutoUpdateScheduler(uint64_t intervalMs = kAutoUpdateCheckIntervalMs) noexcept
        : intervalMs_(intervalMs == 0 ? kAutoUpdateCheckIntervalMs : intervalMs) {}

    /// 依据单调时钟判断当前是否应当触发自动更新检查：
    /// - 关闭自动检查或更新器正忙时永不触发；
    /// - 首次检查立即可触发；
    /// - 之后严格等待 >= intervalMs（默认 6 小时），避免重复高频请求。
    bool shouldTrigger(uint64_t nowMonoMs, bool enabled, bool busy) const noexcept {
        if (!enabled || busy) return false;
        if (!hasChecked_) return true;
        if (nowMonoMs < lastCheckMonoMs_) return false;
        return (nowMonoMs - lastCheckMonoMs_) >= intervalMs_;
    }

    void markChecked(uint64_t nowMonoMs) noexcept {
        hasChecked_ = true;
        lastCheckMonoMs_ = nowMonoMs;
    }

    void reset() noexcept {
        hasChecked_ = false;
        lastCheckMonoMs_ = 0;
    }

    bool hasChecked() const noexcept { return hasChecked_; }
    uint64_t lastCheckMonoMs() const noexcept { return lastCheckMonoMs_; }
    uint64_t intervalMs() const noexcept { return intervalMs_; }
    uint64_t nextCheckMonoMs() const noexcept {
        return hasChecked_ ? (lastCheckMonoMs_ + intervalMs_) : 0ULL;
    }

private:
    uint64_t intervalMs_ = kAutoUpdateCheckIntervalMs;
    bool hasChecked_ = false;
    uint64_t lastCheckMonoMs_ = 0;
};

struct UpdateReminderState {
    bool updateAvailable = false; // 检测到新版本（available 或 ready）
    bool reminderActive = false;  // 可用且未被用户跳过，应向状态快照暴露主动提醒
    bool transferring = false;    // 正在下载或校验中（用于下载流光）
};

inline UpdateReminderState computeUpdateReminderState(
    std::wstring_view phase,
    std::wstring_view version,
    std::wstring_view skippedVersion) noexcept {
    UpdateReminderState s;
    s.transferring = (phase == L"downloading" || phase == L"verifying");
    s.updateAvailable = (phase == L"available" || phase == L"ready");
    const bool isSkipped = !skippedVersion.empty() && !version.empty() && (version == skippedVersion);
    s.reminderActive = s.updateAvailable && !isSkipped;
    return s;
}

/// 纯 C++23 命令行参数解析：检测是否由独立更新器在静默升级成功后通过 --post-update 拉起。
inline bool parsePostUpdateLaunchFlag(std::span<const std::wstring_view> args) noexcept {
    for (const auto arg : args) {
        if (arg == L"--post-update") {
            return true;
        }
    }
    return false;
}

/// 灵动岛与托盘新版本徽标纯状态投影（零 Win32 依赖，绝不伪造版本）。
struct UpdateBadgeProjection {
    bool visible = false;
    std::wstring version;
    std::wstring trayLabel;
    std::wstring targetPage;
};

inline UpdateBadgeProjection projectUpdateBadgeState(
    bool updateAvailable,
    bool reminderActive,
    std::wstring_view availableVersion) {
    UpdateBadgeProjection p{};
    if (!updateAvailable || !reminderActive) {
        return p;
    }
    p.visible = true;
    p.version = std::wstring(availableVersion);
    p.trayLabel = p.version.empty()
        ? L"发现新版本"
        : (L"发现新版本 v" + p.version);
    p.targetPage = L"about";
    return p;
}

// ---------------------------------------------------------------------------
// 5. OTA 更新包解压前纯 C++23 ZIP 中央目录 Zip Slip / 符号链接预检器
// ---------------------------------------------------------------------------

inline constexpr size_t kMaxUpdateZipBytes = 512ULL * 1024ULL * 1024ULL; // 512 MB 上限

namespace zip_detail {

inline uint16_t readLe16(std::span<const uint8_t> data, size_t off) noexcept {
    return static_cast<uint16_t>(data[off]) |
           (static_cast<uint16_t>(data[off + 1]) << 8);
}

inline uint32_t readLe32(std::span<const uint8_t> data, size_t off) noexcept {
    return static_cast<uint32_t>(data[off]) |
           (static_cast<uint32_t>(data[off + 1]) << 8) |
           (static_cast<uint32_t>(data[off + 2]) << 16) |
           (static_cast<uint32_t>(data[off + 3]) << 24);
}

inline bool isAsciiAlphaZip(unsigned char ch) noexcept {
    return (ch >= 'A' && ch <= 'Z') || (ch >= 'a' && ch <= 'z');
}

} // namespace zip_detail

/// 校验单个 ZIP 归档条目路径：拒绝空路径、空字节、控制字符、绝对路径、盘符/冒号流与任意 ".." 越界段。
inline bool validateZipEntryPath(std::string_view name, std::wstring& err) {
    if (name.empty() || name.size() > 1024) {
        err = L"更新包包含空路径或超长路径条目";
        return false;
    }
    for (unsigned char ch : name) {
        if (ch == 0 || ch < 0x20 || ch == 0x7f) {
            err = L"更新包条目路径包含空字节或非法控制字符";
            return false;
        }
    }
    if (name.front() == '/' || name.front() == '\\') {
        err = L"更新包包含绝对路径或 UNC 路径条目";
        return false;
    }
    if (name.size() >= 2 && zip_detail::isAsciiAlphaZip(static_cast<unsigned char>(name[0])) && name[1] == ':') {
        err = L"更新包包含带盘符的路径条目";
        return false;
    }
    if (name.contains(':')) {
        err = L"更新包包含非法冒号路径条目";
        return false;
    }

    size_t pos = 0;
    while (pos < name.size()) {
        size_t next = name.find_first_of("/\\", pos);
        const std::string_view seg = (next == std::string_view::npos)
                                         ? name.substr(pos)
                                         : name.substr(pos, next - pos);
        if (seg == "..") {
            err = L"更新包包含目录穿越（..）越界条目";
            return false;
        }
        if (next == std::string_view::npos) break;
        pos = next + 1;
    }
    return true;
}

/// 解析 ZIP 中央目录并遍历全部条目，解压前阻断 Zip Slip 与 Unix 符号链接条目。
inline bool validateZipArchiveBytes(std::span<const uint8_t> data, std::wstring& err) {
    constexpr size_t kEocdMinSize = 22;
    constexpr size_t kMaxCommentLen = 65535;
    constexpr uint32_t kEocdSig = 0x06054b50u;
    constexpr uint32_t kCdHeaderSig = 0x02014b50u;
    constexpr size_t kCdHeaderFixedSize = 46;
    constexpr size_t kLocalHeaderSize = 30;
    constexpr uint32_t kLocalHeaderSig = 0x04034b50u;

    if (data.size() < kEocdMinSize) {
        err = L"更新包不是有效的 ZIP 归档（长度不足）";
        return false;
    }

    const size_t minSearchPos = (data.size() > kEocdMinSize + kMaxCommentLen)
                                    ? (data.size() - kEocdMinSize - kMaxCommentLen)
                                    : 0;
    size_t eocdPos = std::string_view::npos;
    for (size_t pos = data.size() - kEocdMinSize;; --pos) {
        if (zip_detail::readLe32(data, pos) == kEocdSig) {
            const uint16_t commentLen = zip_detail::readLe16(data, pos + 20);
            if (pos + kEocdMinSize + commentLen == data.size()) {
                eocdPos = pos;
                break;
            }
        }
        if (pos == minSearchPos) break;
    }
    if (eocdPos == std::string_view::npos) {
        err = L"更新包缺少有效的 ZIP 中央目录结束标记";
        return false;
    }

    const uint16_t diskNumber = zip_detail::readLe16(data, eocdPos + 4);
    const uint16_t cdStartDisk = zip_detail::readLe16(data, eocdPos + 6);
    const uint16_t entriesOnDisk = zip_detail::readLe16(data, eocdPos + 8);
    const uint16_t totalEntries = zip_detail::readLe16(data, eocdPos + 10);
    const uint32_t cdSize = zip_detail::readLe32(data, eocdPos + 12);
    const uint32_t cdOffset = zip_detail::readLe32(data, eocdPos + 16);

    if (diskNumber != 0 || cdStartDisk != 0 || entriesOnDisk != totalEntries) {
        err = L"更新包不支持分卷 ZIP 归档";
        return false;
    }
    if (totalEntries == 0xFFFFu || cdSize == 0xFFFFFFFFu || cdOffset == 0xFFFFFFFFu) {
        err = L"更新包不支持未受检的 ZIP64 扩展格式";
        return false;
    }
    if (totalEntries == 0) {
        err = L"更新包 ZIP 归档为空";
        return false;
    }
    if (static_cast<size_t>(cdOffset) > eocdPos ||
        static_cast<size_t>(cdSize) != eocdPos - static_cast<size_t>(cdOffset)) {
        err = L"更新包 ZIP 中央目录偏移或长度越界";
        return false;
    }

    size_t cursor = static_cast<size_t>(cdOffset);
    const size_t cdEnd = cursor + static_cast<size_t>(cdSize);
    for (uint16_t i = 0; i < totalEntries; ++i) {
        if (cursor > cdEnd || cdEnd - cursor < kCdHeaderFixedSize) {
            err = L"更新包 ZIP 中央目录条目截断";
            return false;
        }
        if (zip_detail::readLe32(data, cursor) != kCdHeaderSig) {
            err = L"更新包 ZIP 中央目录条目签名无效";
            return false;
        }

        const uint16_t versionMadeBy = zip_detail::readLe16(data, cursor + 4);
        const uint16_t nameLen = zip_detail::readLe16(data, cursor + 28);
        const uint16_t extraLen = zip_detail::readLe16(data, cursor + 30);
        const uint16_t commentLen = zip_detail::readLe16(data, cursor + 32);
        const uint32_t externalAttr = zip_detail::readLe32(data, cursor + 38);

        const size_t tailLen = static_cast<size_t>(nameLen) +
                               static_cast<size_t>(extraLen) +
                               static_cast<size_t>(commentLen);
        if (tailLen > cdEnd - cursor - kCdHeaderFixedSize) {
            err = L"更新包 ZIP 条目元数据长度越界";
            return false;
        }

        // 检查 Unix 符号链接属性（S_IFLNK = 0120000，S_IFMT = 0170000）
        const uint8_t hostOs = static_cast<uint8_t>(versionMadeBy >> 8);
        const uint32_t unixMode = (externalAttr >> 16) & 0xFFFFu;
        if (hostOs == 3u && (unixMode & 0170000u) == 0120000u) {
            err = L"更新包包含被禁止的 Unix 符号链接条目";
            return false;
        }

        const std::string_view entryName(
            reinterpret_cast<const char*>(data.data() + cursor + kCdHeaderFixedSize),
            nameLen);
        if (!validateZipEntryPath(entryName, err)) {
            return false;
        }

        // 解压器可能读取本地文件头中的名称。两份名称必须完全相同，且数据不得跨入中央目录。
        const size_t local = zip_detail::readLe32(data, cursor + 42);
        if (local > cdOffset || cdOffset - local < kLocalHeaderSize ||
            zip_detail::readLe32(data, local) != kLocalHeaderSig) {
            err = L"更新包本地文件头无效";
            return false;
        }
        const size_t available = cdOffset - local - kLocalHeaderSize;
        const size_t localNameLen = zip_detail::readLe16(data, local + 26);
        const size_t metadataLen = localNameLen + zip_detail::readLe16(data, local + 28);
        const size_t compressedSize = zip_detail::readLe32(data, cursor + 20);
        if (metadataLen > available || compressedSize > available - metadataLen ||
            localNameLen != nameLen ||
            std::string_view(reinterpret_cast<const char*>(data.data() + local + kLocalHeaderSize), localNameLen) != entryName) {
            err = L"更新包本地文件头与中央目录不一致";
            return false;
        }
        cursor += kCdHeaderFixedSize + tailLen;
    }
    if (cursor != cdEnd) {
        err = L"更新包中央目录条目数与长度不一致";
        return false;
    }

    return true;
}

/// 从磁盘读取更新包并在调用 tar.exe 解压前执行 ZIP 中央目录安全预检。
inline bool validateZipArchiveForExtract(const std::filesystem::path& zipPath, std::wstring& err) {
    std::error_code ec;
    if (!std::filesystem::is_regular_file(zipPath, ec) || ec) {
        err = L"找不到待解压的更新包文件";
        return false;
    }
    const auto fileSize = std::filesystem::file_size(zipPath, ec);
    if (ec || fileSize == 0 || fileSize > kMaxUpdateZipBytes) {
        err = L"更新包文件大小无效或超出安全上限";
        return false;
    }
    std::ifstream in(zipPath, std::ios::binary);
    if (!in) {
        err = L"无法打开更新包执行解压前安全预检";
        return false;
    }
    std::vector<uint8_t> bytes(static_cast<size_t>(fileSize));
    in.read(reinterpret_cast<char*>(bytes.data()), static_cast<std::streamsize>(bytes.size()));
    if (!in || static_cast<size_t>(in.gcount()) != bytes.size()) {
        err = L"读取更新包内容失败";
        return false;
    }
    return validateZipArchiveBytes(bytes, err);
}

} // namespace island::updater_core
