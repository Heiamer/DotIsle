#pragma once

#include "atomic_file_replace.h"
#include "config_backup.h"
#include "json_escape.h"
#include "pending_apply_security.h"
#include "utf8_util.h"

#include <algorithm>
#include <array>
#include <cctype>
#include <chrono>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <limits>
#include <optional>
#include <string>
#include <string_view>
#include <vector>
#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#endif

namespace island::module_mgmt {

inline constexpr std::uintmax_t kMaxModuleDllBytes = 64u * 1024u * 1024u;
inline constexpr std::string_view kBuiltinModuleVersion = "6.0.2";

struct ModuleDescriptor {
    std::string_view id;
    std::string_view fileName;
    bool standaloneDll = false;
};

inline constexpr std::array<ModuleDescriptor, 15> kModuleCatalog = {{
    {"core", "dotisle_core.dll", true},
    {"desktop", "dotisle_desktop.dll", true},
    {"focus", "dotisle_focus.dll", false},
    {"todos", "dotisle_todos.dll", false},
    {"music", "dotisle_music.dll", false},
    {"lyrics", "dotisle_lyrics.dll", false},
    {"notifications", "dotisle_notifications.dll", false},
    {"history", "dotisle_history.dll", false},
    {"automation", "dotisle_automation.dll", false},
    {"devices", "dotisle_devices.dll", false},
    {"osd", "dotisle_osd.dll", false},
    {"sound", "dotisle_sound.dll", false},
    {"widgets", "dotisle_widgets.dll", false},
    {"themes", "dotisle_themes.dll", false},
    {"glow", "dotisle_glow.dll", false},
}};

inline const ModuleDescriptor* findModule(std::string_view id) noexcept {
    for (const auto& entry : kModuleCatalog) {
        if (entry.id == id) return &entry;
    }
    return nullptr;
}

inline bool isKnownModuleId(std::string_view id) noexcept {
    return findModule(id) != nullptr;
}

// 校验并返回来自控制中心的 callerSettingsPid；非有限、非正整数、越界或与当前主进程相同均返回 0。
inline uint32_t parseCallerSettingsPid(double rawPid, uint32_t currentPid) noexcept {
    if (!std::isfinite(rawPid) || rawPid <= 0.0) return 0;
    if (rawPid > static_cast<double>((std::numeric_limits<uint32_t>::max)())) return 0;
    const double floored = std::floor(rawPid);
    if (floored != rawPid) return 0;
    const auto pid = static_cast<uint32_t>(floored);
    if (pid == 0 || pid == currentPid) return 0;
    return pid;
}

// 构造模块安装助手命令行，必要时附加 --wait-settings-pid 以便同时等待控制中心释放已加载 DLL。
inline std::wstring buildModuleApplyHelperArgs(std::wstring_view exePath,
                                               uint32_t waitPid,
                                               uint32_t waitSettingsPid,
                                               std::wstring_view dataDir) {
    std::wstring helper;
    helper.reserve(exePath.size() + dataDir.size() + 96);
    helper += L"\"";
    helper += exePath;
    helper += L"\" --apply-module-update --wait-pid ";
    helper += std::to_wstring(waitPid);
    if (waitSettingsPid != 0 && waitSettingsPid != waitPid) {
        helper += L" --wait-settings-pid ";
        helper += std::to_wstring(waitSettingsPid);
    }
    helper += L" --data-dir \"";
    helper += dataDir;
    helper += L"\"";
    return helper;
}

inline bool isSafeModulePath(const std::filesystem::path& p) {
    if (p.empty()) return false;
    const std::string ext = [&]() {
        std::string s = p.extension().string();
        for (char& ch : s) ch = static_cast<char>(std::tolower(static_cast<unsigned char>(ch)));
        return s;
    }();
    if (ext != ".dll") return false;
    for (const auto& part : p) {
        if (part == "..") return false;
    }
    return true;
}

struct PeValidationResult {
    bool valid = false;
    bool is64Bit = false;
    std::string errorZh;
};

inline uint16_t readLe16(const uint8_t* p) noexcept {
    return static_cast<uint16_t>(p[0]) | (static_cast<uint16_t>(p[1]) << 8u);
}

inline uint32_t readLe32(const uint8_t* p) noexcept {
    return static_cast<uint32_t>(p[0]) |
           (static_cast<uint32_t>(p[1]) << 8u) |
           (static_cast<uint32_t>(p[2]) << 16u) |
           (static_cast<uint32_t>(p[3]) << 24u);
}

inline PeValidationResult validatePeDllBytes(const std::vector<uint8_t>& bytes) {
    PeValidationResult res{};
    if (bytes.size() < 64u) {
        res.errorZh = "文件不是有效的 PE DLL（长度不足）";
        return res;
    }
    if (bytes[0] != 'M' || bytes[1] != 'Z') {
        res.errorZh = "文件不是有效的 PE DLL（缺少 MZ 签名）";
        return res;
    }
    const uint32_t peOffset = readLe32(bytes.data() + 0x3Cu);
    if (peOffset < 0x40u || static_cast<std::size_t>(peOffset) + 26u > bytes.size()) {
        res.errorZh = "文件不是有效的 PE DLL（PE 头偏移越界）";
        return res;
    }
    if (bytes[peOffset + 0] != 'P' || bytes[peOffset + 1] != 'E' ||
        bytes[peOffset + 2] != 0 || bytes[peOffset + 3] != 0) {
        res.errorZh = "文件不是有效的 PE DLL（缺少 PE 签名）";
        return res;
    }
    const uint16_t machine = readLe16(bytes.data() + peOffset + 4u);
    const uint16_t optSize = readLe16(bytes.data() + peOffset + 20u);
    const uint16_t characteristics = readLe16(bytes.data() + peOffset + 22u);
    constexpr uint16_t kImageFileDll = 0x2000u;
    if ((characteristics & kImageFileDll) == 0u) {
        res.errorZh = "目标 PE 文件不是动态链接库（缺少 DLL 标志）";
        return res;
    }
    if (optSize < 2u || static_cast<std::size_t>(peOffset) + 24u + optSize > bytes.size()) {
        res.errorZh = "PE 可选头不完整";
        return res;
    }
    const uint16_t optMagic = readLe16(bytes.data() + peOffset + 24u);
    if (optMagic != 0x20Bu && optMagic != 0x10Bu) {
        res.errorZh = "不支持的 PE 可选头格式";
        return res;
    }
    res.is64Bit = (machine == 0x8664u || machine == 0xAA64u || optMagic == 0x20Bu);
    res.valid = true;
    return res;
}

inline bool processIs64Bit() noexcept {
#if defined(_WIN64) || defined(__x86_64__) || defined(__aarch64__)
    return true;
#else
    return false;
#endif
}

inline PeValidationResult validatePeDllFile(const std::filesystem::path& filePath) {
    PeValidationResult res{};
    if (!isSafeModulePath(filePath)) {
        res.errorZh = "模块文件路径无效（仅支持安全的 .dll 文件路径）";
        return res;
    }
    std::error_code ec;
    if (!std::filesystem::exists(filePath, ec) || !std::filesystem::is_regular_file(filePath, ec)) {
        res.errorZh = "找不到指定的模块 DLL 文件";
        return res;
    }
    const auto sz = std::filesystem::file_size(filePath, ec);
    if (ec || sz < 64u || sz > kMaxModuleDllBytes) {
        res.errorZh = "模块 DLL 文件大小超出合法范围";
        return res;
    }
    std::ifstream in(filePath, std::ios::binary);
    if (!in) {
        res.errorZh = "无法读取模块 DLL 文件";
        return res;
    }
    const std::size_t headerBytes = static_cast<std::size_t>(std::min<std::uintmax_t>(sz, 4096u));
    std::vector<uint8_t> buf(headerBytes);
    if (!in.read(reinterpret_cast<char*>(buf.data()), static_cast<std::streamsize>(headerBytes))) {
        res.errorZh = "读取模块 DLL 头部失败";
        return res;
    }
    return validatePeDllBytes(buf);
}

struct ModuleItemStatus {
    std::string id;
    std::string fileName;
    std::string version;
    bool present = false;
    bool standaloneDll = false;
    bool staged = false;
    bool rollbackAvailable = false;
};

struct ModuleManagementState {
    std::string phase = "idle"; // idle | staged | applying | failed
    std::string message = "模块状态已就绪";
    std::string stagedId;
    std::string stagedPath;
    bool stagedIsRollback = false;
    std::vector<ModuleItemStatus> items;
};

struct CommandOutcome {
    bool success = false;
    std::string messageZh;
    bool shouldExitForApply = false;
};

class ModuleManager {
public:
    ModuleManager() {
        refresh({}, {});
    }

    void refresh(const std::filesystem::path& appDir, const std::filesystem::path& dataDir) {
        state_.items.clear();
        state_.items.reserve(kModuleCatalog.size());
        std::size_t dllCount = 0;
        for (const auto& desc : kModuleCatalog) {
            ModuleItemStatus item{};
            item.id = std::string(desc.id);
            item.fileName = std::string(desc.fileName);
            item.standaloneDll = desc.standaloneDll;

            std::error_code ec;
            const bool fileExists = !appDir.empty() &&
                                    std::filesystem::is_regular_file(appDir / desc.fileName, ec);
            item.present = fileExists || !desc.standaloneDll;
            if (fileExists) ++dllCount;
            item.version = item.present ? std::string(kBuiltinModuleVersion) : std::string{};
            item.staged = (state_.phase == "staged" && state_.stagedId == item.id);
            if (!dataDir.empty()) {
                const auto bak = backupPath(dataDir, item.id);
                item.rollbackAvailable = std::filesystem::is_regular_file(bak, ec);
            }
            state_.items.push_back(std::move(item));
        }
        if (state_.phase != "staged") {
            state_.phase = "idle";
            state_.message = dllCount > 0
                                 ? "已加载本地原生模块，可校验并暂存替换"
                                 : "模块目录已刷新（内置核心模块就绪）";
        }
    }

    CommandOutcome stage(const std::filesystem::path& appDir,
                         const std::filesystem::path& dataDir,
                         std::string_view id,
                         const std::filesystem::path& sourcePath) {
        if (!isKnownModuleId(id)) {
            state_.phase = "failed";
            state_.message = "未知模块标识";
            return {false, state_.message, false};
        }
        const auto pe = validatePeDllFile(sourcePath);
        if (!pe.valid) {
            state_.phase = "failed";
            state_.stagedId.clear();
            state_.stagedPath.clear();
            state_.stagedIsRollback = false;
            state_.message = pe.errorZh;
            refreshItemsFlags(appDir, dataDir);
            return {false, pe.errorZh, false};
        }
        if (pe.is64Bit != processIs64Bit()) {
            state_.phase = "failed";
            state_.stagedId.clear();
            state_.stagedPath.clear();
            state_.stagedIsRollback = false;
            state_.message = "模块 DLL 架构与当前进程不匹配";
            refreshItemsFlags(appDir, dataDir);
            return {false, state_.message, false};
        }

        std::filesystem::path finalStagePath = sourcePath;
        if (!dataDir.empty()) {
            std::error_code ec;
            const auto stageDir = dataDir / "Cache" / "ModuleStage" / std::string(id);
            std::filesystem::create_directories(stageDir, ec);
            if (ec) {
                state_.phase = "failed";
                state_.message = "无法创建模块暂存目录";
                return {false, state_.message, false};
            }
            const auto dst = stageDir / "staged.dll";
            std::filesystem::copy_file(sourcePath, dst,
                                       std::filesystem::copy_options::overwrite_existing, ec);
            if (ec) {
                state_.phase = "failed";
                state_.message = "复制暂存模块文件失败";
                return {false, state_.message, false};
            }
            finalStagePath = dst;
        }

        state_.phase = "staged";
        state_.stagedId = std::string(id);
        state_.stagedPath = finalStagePath.string();
        state_.stagedIsRollback = false;
        state_.message = "已校验并暂存模块 " + state_.stagedId + "，等待安装并重启";
        refresh(appDir, dataDir);
        return {true, state_.message, false};
    }

    // 提交已通过锁定句柄原子写入并核验 SHA-256 的暂存副本（避免二次按原始路径读取造成 TOCTOU 窗口）
    CommandOutcome commitPreStagedFile(const std::filesystem::path& appDir,
                                       const std::filesystem::path& dataDir,
                                       std::string_view id,
                                       const std::filesystem::path& preStagedPath) {
        if (!isKnownModuleId(id)) {
            state_.phase = "failed";
            state_.message = "未知模块标识";
            return {false, state_.message, false};
        }
        const auto pe = validatePeDllFile(preStagedPath);
        if (!pe.valid) {
            state_.phase = "failed";
            state_.stagedId.clear();
            state_.stagedPath.clear();
            state_.stagedIsRollback = false;
            state_.message = pe.errorZh;
            refreshItemsFlags(appDir, dataDir);
            return {false, pe.errorZh, false};
        }
        if (pe.is64Bit != processIs64Bit()) {
            state_.phase = "failed";
            state_.stagedId.clear();
            state_.stagedPath.clear();
            state_.stagedIsRollback = false;
            state_.message = "模块 DLL 架构与当前进程不匹配";
            refreshItemsFlags(appDir, dataDir);
            return {false, state_.message, false};
        }
        state_.phase = "staged";
        state_.stagedId = std::string(id);
        state_.stagedPath = preStagedPath.string();
        state_.stagedIsRollback = false;
        state_.message = "已校验并暂存模块 " + state_.stagedId + "，等待安装并重启";
        refresh(appDir, dataDir);
        return {true, state_.message, false};
    }

    CommandOutcome cancel(const std::filesystem::path& appDir,
                          const std::filesystem::path& dataDir) {
        if (!dataDir.empty()) {
            std::error_code ec;
            std::filesystem::remove_all(dataDir / "Cache" / "ModuleStage", ec);
        }
        state_.phase = "idle";
        state_.stagedId.clear();
        state_.stagedPath.clear();
        state_.stagedIsRollback = false;
        state_.message = "已取消暂存的模块更新";
        refreshItemsFlags(appDir, dataDir);
        return {true, state_.message, false};
    }

    CommandOutcome rollback(const std::filesystem::path& appDir,
                            const std::filesystem::path& dataDir,
                            std::string_view id) {
        if (!isKnownModuleId(id)) {
            state_.phase = "failed";
            state_.message = "未知模块标识";
            return {false, state_.message, false};
        }
        if (dataDir.empty()) {
            state_.phase = "failed";
            state_.message = "未启用持久化数据目录，无可用模块回滚备份";
            return {false, state_.message, false};
        }
        const auto bak = backupPath(dataDir, id);
        const auto pe = validatePeDllFile(bak);
        if (!pe.valid) {
            state_.phase = "failed";
            state_.message = "未找到该模块的有效上一版本备份";
            refreshItemsFlags(appDir, dataDir);
            return {false, state_.message, false};
        }
        auto staged = stage(appDir, dataDir, id, bak);
        if (staged.success) {
            state_.stagedIsRollback = true;
            state_.message = "已暂存模块 " + state_.stagedId + " 的上一版本备份，等待安装并重启";
            staged.messageZh = state_.message;
        }
        return staged;
    }

    CommandOutcome apply(const std::filesystem::path& appDir,
                         const std::filesystem::path& dataDir,
                         bool isTestPipe) {
        if (state_.phase != "staged" || state_.stagedId.empty() || state_.stagedPath.empty()) {
            return {false, "当前没有已暂存的模块更新", false};
        }
        const auto stagedPath = std::filesystem::path(state_.stagedPath);
        const auto pe = validatePeDllFile(stagedPath);
        if (!pe.valid) {
            state_.phase = "failed";
            state_.message = "暂存模块校验失败：" + pe.errorZh;
            return {false, state_.message, false};
        }
        if (pe.is64Bit != processIs64Bit()) {
            state_.phase = "failed";
            state_.message = "暂存模块架构与当前进程不匹配";
            return {false, state_.message, false};
        }
        const auto* desc = findModule(state_.stagedId);
        if (!desc) {
            state_.phase = "failed";
            state_.message = "未知模块标识";
            return {false, state_.message, false};
        }
        if (dataDir.empty()) {
            state_.phase = "failed";
            state_.message = "未启用持久化数据目录，无法安装模块";
            return {false, state_.message, false};
        }
        std::error_code ec;
        if (!appDir.empty()) {
            const auto liveDll = appDir / desc->fileName;
            if (std::filesystem::is_regular_file(liveDll, ec)) {
                const auto bak = backupPath(dataDir, desc->id);
                std::filesystem::create_directories(bak.parent_path(), ec);
                if (ec) {
                    state_.phase = "failed";
                    state_.message = "无法创建模块备份目录";
                    return {false, state_.message, false};
                }
                ec.clear();
                std::filesystem::copy_file(liveDll, bak,
                                           std::filesystem::copy_options::overwrite_existing, ec);
                if (ec) {
                    state_.phase = "failed";
                    state_.message = "备份当前模块 DLL 失败";
                    return {false, state_.message, false};
                }
            }
        }
        if (!writePendingApply(dataDir, appDir, desc->id, desc->fileName, stagedPath, state_.stagedIsRollback)) {
            state_.phase = "failed";
            state_.message = "无法写入模块安装事务文件";
            return {false, state_.message, false};
        }
        writeJournal(dataDir, "applying", state_.stagedId, "正在准备重启并安装模块");
        state_.phase = "applying";
        state_.message = "正在准备重启并安装模块 " + state_.stagedId;
        (void)isTestPipe;
        return {true, state_.message, true};
    }

    bool completeStartup(const std::filesystem::path& appDir,
                         const std::filesystem::path& dataDir,
                         bool modulesReady,
                         std::string_view errorZh) {
        if (dataDir.empty()) return modulesReady;
        const auto pending = pendingApplyPath(dataDir);
        std::error_code ec;
        if (!std::filesystem::is_regular_file(pending, ec)) {
            return modulesReady;
        }
        const auto parsed = readPendingApply(dataDir);
        if (modulesReady) {
            writeJournal(dataDir, parsed.rollbackFailed ? "failed" : "completed",
                         parsed.id, parsed.rollbackFailed ? "启动失败已自动回滚到上一版本模块" : "模块安装完成");
            std::filesystem::remove(pending, ec);
            std::filesystem::remove_all(dataDir / "Cache" / "ModuleStage", ec);
            state_.phase = "idle";
            state_.stagedId.clear();
            state_.stagedPath.clear();
            state_.stagedIsRollback = false;
            state_.message = parsed.rollbackFailed ? "模块启动失败，已恢复上一版本" : "模块安装完成";
            refresh(appDir, dataDir);
            return true;
        }
        if (!parsed.id.empty() && !parsed.backup.empty() && !appDir.empty()) {
            const auto backupPathOpt = pathFromUtf8(parsed.backup);
            if (backupPathOpt && std::filesystem::is_regular_file(*backupPathOpt, ec)) {
                const auto* desc = findModule(parsed.id);
                if (desc) {
                    const auto liveDll = appDir / desc->fileName;
                    std::string replaceErr;
                    (void)island::atomic_file::atomicReplaceFileFromSource(*backupPathOpt, liveDll, replaceErr, 10);
                }
            }
        }
        const auto rollbackSource = pathFromUtf8(parsed.backup).value_or(std::filesystem::path{});
        writePendingApply(dataDir, appDir, parsed.id, parsed.fileName, rollbackSource, true, true,
                          parsed.exe, parsed.args, parsed.cwd);
        writeJournal(dataDir, "rolling_back", parsed.id,
                     errorZh.empty() ? "新模块启动失败，正在回滚" : std::string(errorZh));
        return false;
    }

    void markFailed(std::string message) {
        state_.phase = "failed";
        state_.stagedId.clear();
        state_.stagedPath.clear();
        state_.stagedIsRollback = false;
        state_.message = std::move(message);
    }

    const ModuleManagementState& state() const noexcept { return state_; }

    static std::filesystem::path backupPath(const std::filesystem::path& dataDir,
                                            std::string_view id) {
        return dataDir / "Cache" / "ModuleBackups" / std::string(id) / "previous.dll";
    }

    static std::filesystem::path pendingApplyPath(const std::filesystem::path& dataDir) {
        return dataDir / "Cache" / "ModuleStage" / "pending-apply.txt";
    }

    struct PendingApply {
        std::string id;
        std::string fileName;
        std::string staged;
        std::string live;
        std::string backup;
        std::string exe;
        std::string args;
        std::string cwd;
        bool rollback = false;
        bool rollbackFailed = false;
    };

    static PendingApply readPendingApply(const std::filesystem::path& dataDir) {
        PendingApply out{};
        std::ifstream in(pendingApplyPath(dataDir), std::ios::binary);
        if (!in) return out;
        std::string line;
        while (std::getline(in, line)) {
            if (!line.empty() && line.back() == '\r') line.pop_back();
            const auto eq = line.find('=');
            if (eq == std::string::npos) continue;
            const auto key = line.substr(0, eq);
            const auto value = line.substr(eq + 1);
            if (key == "id") out.id = value;
            else if (key == "fileName") out.fileName = value;
            else if (key == "staged") out.staged = value;
            else if (key == "live") out.live = value;
            else if (key == "backup") out.backup = value;
            else if (key == "exe") out.exe = value;
            else if (key == "args") out.args = value;
            else if (key == "cwd") out.cwd = value;
            else if (key == "rollback") out.rollback = (value == "1");
            else if (key == "rollbackFailed") out.rollbackFailed = (value == "1");
        }
        return out;
    }

    static std::string pathToUtf8(const std::filesystem::path& p) {
        if (p.empty()) return {};
        return island::utf8::wideToUtf8(p.wstring());
    }

    static std::optional<std::filesystem::path> pathFromUtf8(std::string_view utf8) {
        if (utf8.empty()) return std::filesystem::path{};
        const auto wide = island::utf8::utf8ToWideStrict(utf8);
        if (!wide.has_value()) return std::nullopt;
        return std::filesystem::path(*wide);
    }

    static bool writePendingApply(const std::filesystem::path& dataDir,
                                  const std::filesystem::path& appDir,
                                  std::string_view id,
                                  std::string_view fileName,
                                  const std::filesystem::path& staged,
                                  bool rollback,
                                  bool rollbackFailed = false,
                                  std::string_view exe = {},
                                  std::string_view args = {},
                                  std::string_view cwd = {}) {
        const auto live = appDir.empty() ? std::filesystem::path{} : (appDir / std::string(fileName));
        std::string payload;
        payload.reserve(512);
        payload += "id=";
        payload += id;
        payload += "\nfileName=";
        payload += fileName;
        payload += "\nstaged=";
        payload += pathToUtf8(staged);
        payload += "\nlive=";
        payload += pathToUtf8(live);
        payload += "\nbackup=";
        payload += pathToUtf8(backupPath(dataDir, id));
        payload += "\nexe=";
        payload += exe;
        payload += "\nargs=";
        payload += args;
        payload += "\ncwd=";
        payload += cwd;
        payload += "\nrollback=";
        payload += (rollback ? "1" : "0");
        payload += "\nrollbackFailed=";
        payload += (rollbackFailed ? "1" : "0");
        payload += "\n";

        island::backup::BackupError writeErr;
        return island::backup::atomicWriteFile(pendingApplyPath(dataDir), payload, writeErr);
    }

    static bool applyPendingFiles(const std::filesystem::path& dataDir,
                                  const std::filesystem::path& appDir,
                                  std::string& errorZh) {
        if (dataDir.empty() || appDir.empty()) {
            errorZh = "模块安装事务缺少数据目录或程序目录";
            return false;
        }
        const auto pendingPath = pendingApplyPath(dataDir);
        if (island::atomic_file::isSymlinkOrReparsePoint(pendingPath)) {
            errorZh = "模块安装事务文件为符号链接或重解析点，拒绝执行";
            return false;
        }
        const auto pending = readPendingApply(dataDir);
        if (pending.staged.empty() || pending.live.empty()) {
            errorZh = "模块安装事务缺少暂存或目标路径";
            return false;
        }
        const std::string dataDirUtf8 = pathToUtf8(dataDir);
        const std::string appDirUtf8 = pathToUtf8(appDir);
        const std::string exeForValidation = pending.exe.empty()
            ? pathToUtf8(appDir / "LyricIsland.exe")
            : pending.exe;
        const auto validation = island::pending_apply_security::validatePendingApplyPaths(
            dataDirUtf8,
            appDirUtf8,
            pending.staged,
            pending.live,
            exeForValidation,
            pending.cwd);
        if (!validation.ok) {
            errorZh = validation.errorZh.empty() ? "模块安装事务路径校验失败" : validation.errorZh;
            return false;
        }
        const auto argsValidation = island::pending_apply_security::validateAndRebuildPendingApplyArgs(
            pending.args, dataDirUtf8);
        if (!argsValidation.ok) {
            errorZh = argsValidation.errorZh.empty() ? "模块安装事务启动参数校验失败" : argsValidation.errorZh;
            return false;
        }
        const auto stagedOpt = pathFromUtf8(pending.staged);
        const auto liveOpt = pathFromUtf8(pending.live);
        if (!stagedOpt.has_value() || !liveOpt.has_value()) {
            errorZh = "模块安装事务路径包含非法 UTF-8 字节";
            return false;
        }
        if (island::atomic_file::isSymlinkOrReparsePoint(*stagedOpt) ||
            island::atomic_file::isSymlinkOrReparsePoint(*liveOpt)) {
            errorZh = "模块暂存或目标路径为符号链接或重解析点，拒绝替换";
            return false;
        }
        return island::atomic_file::atomicReplaceFileFromSource(*stagedOpt, *liveOpt, errorZh, 40);
    }

private:
    void refreshItemsFlags(const std::filesystem::path& appDir,
                           const std::filesystem::path& dataDir) {
        if (state_.items.empty()) {
            refresh(appDir, dataDir);
            return;
        }
        std::error_code ec;
        for (auto& item : state_.items) {
            item.staged = (state_.phase == "staged" && state_.stagedId == item.id);
            if (!dataDir.empty()) {
                item.rollbackAvailable = std::filesystem::is_regular_file(backupPath(dataDir, item.id), ec);
            }
        }
    }

    static void SleepMs(unsigned ms) {
#ifdef _WIN32
        Sleep(ms);
#else
        (void)ms;
#endif
    }

public:
    static void writeJournal(const std::filesystem::path& dataDir,
                             std::string_view phase,
                             std::string_view id,
                             std::string_view message) {
        const auto stamp = std::chrono::duration_cast<std::chrono::milliseconds>(
                               std::chrono::system_clock::now().time_since_epoch())
                               .count();
        std::string payload;
        payload.reserve(128 + phase.size() + id.size() + message.size());
        payload += "{\"phase\":";
        island::json_util::appendJsonQuoted(payload, phase);
        payload += ",\"id\":";
        island::json_util::appendJsonQuoted(payload, id);
        payload += ",\"message\":";
        island::json_util::appendJsonQuoted(payload, message);
        payload += ",\"stamp\":";
        payload += std::to_string(stamp);
        payload += "}\n";
        island::backup::BackupError writeErr;
        (void)island::backup::atomicWriteFile(dataDir / "module-update-result.json", payload, writeErr);
    }

private:

    ModuleManagementState state_;
};

} // namespace island::module_mgmt
