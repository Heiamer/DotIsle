#pragma once

#include <algorithm>
#include <array>
#include <cctype>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace island::module_mgmt {

inline constexpr std::uintmax_t kMaxModuleDllBytes = 64u * 1024u * 1024u;
inline constexpr std::string_view kBuiltinModuleVersion = "5.6.4";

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
        const auto pe = validatePeDllFile(std::filesystem::path(state_.stagedPath));
        if (!pe.valid) {
            state_.phase = "failed";
            state_.message = "暂存模块校验失败：" + pe.errorZh;
            return {false, state_.message, false};
        }
        if (isTestPipe) {
            if (!dataDir.empty()) {
                writeJournal(dataDir, "completed", state_.stagedId, "测试管道已校验并模拟应用暂存模块");
            }
            state_.phase = "idle";
            const std::string appliedId = state_.stagedId;
            state_.stagedId.clear();
            state_.stagedPath.clear();
            state_.stagedIsRollback = false;
            state_.message = "模块 " + appliedId + " 暂存校验已完成";
            refreshItemsFlags(appDir, dataDir);
            return {true, state_.message, false};
        }
        const auto* desc = findModule(state_.stagedId);
        if (!desc) {
            state_.phase = "failed";
            state_.message = "未知模块标识";
            return {false, state_.message, false};
        }
        // Snapshot current DLL as rollback backup if present on disk.
        if (!appDir.empty() && !dataDir.empty()) {
            std::error_code ec;
            const auto liveDll = appDir / desc->fileName;
            if (std::filesystem::is_regular_file(liveDll, ec)) {
                const auto bak = backupPath(dataDir, desc->id);
                std::filesystem::create_directories(bak.parent_path(), ec);
                std::filesystem::copy_file(liveDll, bak,
                                           std::filesystem::copy_options::overwrite_existing, ec);
            }
        }
        state_.phase = "applying";
        state_.message = "正在准备重启并安装模块 " + state_.stagedId;
        return {true, state_.message, true};
    }

    const ModuleManagementState& state() const noexcept { return state_; }

    static std::filesystem::path backupPath(const std::filesystem::path& dataDir,
                                            std::string_view id) {
        return dataDir / "Cache" / "ModuleBackups" / std::string(id) / "previous.dll";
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

    static void writeJournal(const std::filesystem::path& dataDir,
                             std::string_view phase,
                             std::string_view id,
                             std::string_view message) {
        std::error_code ec;
        std::filesystem::create_directories(dataDir, ec);
        std::ofstream out(dataDir / "module-update-result.json", std::ios::binary | std::ios::trunc);
        if (!out) return;
        out << "{\"phase\":\"" << phase << "\",\"id\":\"" << id
            << "\",\"message\":\"" << message << "\"}\n";
    }

    ModuleManagementState state_;
};

} // namespace island::module_mgmt
