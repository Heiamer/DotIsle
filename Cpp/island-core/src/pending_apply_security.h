#pragma once

// pending-apply.txt 目标路径安全边界校验器（纯 C++23，零 Win32 库依赖）。
// 防御目标：
// 1. 阻断 UNC 路径（\\server\share、//server/share、\/、/\）、Win32 设备/NT 命名空间（\\.\、\\?\、\??\）与 NTFS ADS 备用数据流；
// 2. 阻断目录穿越（..）、绝对路径逃逸、尾随点号/空格与控制字符；
// 3. 严格限定 staged 位于 dataDir/Cache/ModuleStage 或 dataDir/Cache/ModuleBackups 下的 .dll；
// 4. 严格限定 live 为 appDir 直接子目录下的 .dll，exe 为 appDir 直接子目录下的 .exe，cwd（若非空）位于 appDir 或 dataDir 内。

#include <algorithm>
#include <cctype>
#include <filesystem>
#include <string>
#include <string_view>
#include <vector>

namespace island::pending_apply_security {

namespace detail {

inline bool isAsciiAlpha(unsigned char ch) noexcept {
    return (ch >= 'A' && ch <= 'Z') || (ch >= 'a' && ch <= 'z');
}

inline bool isPathSep(char ch) noexcept {
    return ch == '\\' || ch == '/';
}

inline std::string asciiLower(std::string_view sv) {
    std::string out;
    out.reserve(sv.size());
    for (unsigned char ch : sv) {
        if (ch >= 'A' && ch <= 'Z') {
            out.push_back(static_cast<char>(ch - 'A' + 'a'));
        } else {
            out.push_back(static_cast<char>(ch));
        }
    }
    return out;
}

inline bool hasUnsafePathSyntax(std::string_view raw) noexcept {
    if (raw.empty()) return true;
    for (unsigned char ch : raw) {
        if (ch < 0x20u || ch == 0x7Fu) return true;
    }
    // 阻断 UNC 路径与 Win32 设备前缀（\\...、//...、\/...、/\...）
    if (raw.size() >= 2 && isPathSep(raw[0]) && isPathSep(raw[1])) {
        return true;
    }
    // 阻断 NT 对象命名空间 \??\ 或 /??/（逐字符判断以避免触发三字母组告警）
    if (raw.size() >= 4 && isPathSep(raw[0]) && raw[1] == '?' && raw[2] == '?' && isPathSep(raw[3])) {
        return true;
    }
    // 阻断 NTFS ADS 备用数据流与相对盘符路径（如 C:foo.dll 或 C:\dir\file.dll:ads）
    const size_t firstColon = raw.find(':');
    if (firstColon != std::string_view::npos) {
        if (firstColon != 1 || !isAsciiAlpha(static_cast<unsigned char>(raw[0]))) {
            return true;
        }
        if (raw.size() < 3 || !isPathSep(raw[2])) {
            return true;
        }
        if (raw.find(':', 2) != std::string_view::npos) {
            return true;
        }
    }
    // 阻断任何 `..` 路径段与尾随点号/空格绕过
    size_t pos = 0;
    while (pos < raw.size()) {
        size_t next = raw.find_first_of("\\/", pos);
        const std::string_view seg = (next == std::string_view::npos)
                                         ? raw.substr(pos)
                                         : raw.substr(pos, next - pos);
        if (seg == "..") return true;
        if (!seg.empty() && (seg.back() == '.' || seg.back() == ' ')) {
            if (seg != ".") return true;
        }
        if (next == std::string_view::npos) break;
        pos = next + 1;
    }
    return false;
}

inline std::vector<std::string> normalizePathComponents(std::string_view raw) {
    std::vector<std::string> parts;
    size_t pos = 0;
    if (raw.size() >= 3 && isAsciiAlpha(static_cast<unsigned char>(raw[0])) &&
        raw[1] == ':' && isPathSep(raw[2])) {
        std::string drive(1, static_cast<char>(std::tolower(static_cast<unsigned char>(raw[0]))));
        drive.push_back(':');
        parts.push_back(std::move(drive));
        pos = 3;
    } else if (!raw.empty() && isPathSep(raw[0])) {
        parts.emplace_back("/");
        pos = 1;
    }
    while (pos < raw.size()) {
        size_t next = raw.find_first_of("\\/", pos);
        const std::string_view seg = (next == std::string_view::npos)
                                         ? raw.substr(pos)
                                         : raw.substr(pos, next - pos);
        if (!seg.empty() && seg != ".") {
#ifdef _WIN32
            parts.push_back(asciiLower(seg));
#else
            // 跨平台单测也会传入 Windows 盘符路径（如 C:\App），统一对盘符路径做大小写不敏感匹配
            if (!parts.empty() && parts.front().size() == 2 && parts.front()[1] == ':') {
                parts.push_back(asciiLower(seg));
            } else {
                parts.emplace_back(seg);
            }
#endif
        }
        if (next == std::string_view::npos) break;
        pos = next + 1;
    }
    return parts;
}

inline bool isSubpathOf(std::string_view candidate, std::string_view root, bool allowEqual, bool requireDirectChild) {
    if (hasUnsafePathSyntax(candidate) || hasUnsafePathSyntax(root)) return false;
    const auto candParts = normalizePathComponents(candidate);
    const auto rootParts = normalizePathComponents(root);
    if (rootParts.empty() || candParts.size() < rootParts.size()) return false;
    for (size_t i = 0; i < rootParts.size(); ++i) {
        if (candParts[i] != rootParts[i]) return false;
    }
    if (candParts.size() == rootParts.size()) {
        return allowEqual && !requireDirectChild;
    }
    if (requireDirectChild) {
        return candParts.size() == rootParts.size() + 1;
    }
    return true;
}

inline bool endsWithAsciiIgnoreCase(std::string_view text, std::string_view suffix) noexcept {
    if (text.size() < suffix.size()) return false;
    const size_t offset = text.size() - suffix.size();
    for (size_t i = 0; i < suffix.size(); ++i) {
        unsigned char a = static_cast<unsigned char>(text[offset + i]);
        unsigned char b = static_cast<unsigned char>(suffix[i]);
        if (a >= 'A' && a <= 'Z') a = static_cast<unsigned char>(a - 'A' + 'a');
        if (b >= 'A' && b <= 'Z') b = static_cast<unsigned char>(b - 'A' + 'a');
        if (a != b) return false;
    }
    return true;
}

inline std::string pathToUtf8String(const std::filesystem::path& p) {
    const auto u8 = p.u8string();
    return std::string(reinterpret_cast<const char*>(u8.data()), u8.size());
}

} // namespace detail

struct PendingApplyValidation {
    bool ok = false;
    std::string errorZh;
};

inline PendingApplyValidation validatePendingApplyPaths(
    std::string_view dataDir,
    std::string_view appDir,
    std::string_view staged,
    std::string_view live,
    std::string_view exe,
    std::string_view cwd) {
    PendingApplyValidation res{};
    if (detail::hasUnsafePathSyntax(dataDir) || detail::hasUnsafePathSyntax(appDir)) {
        res.errorZh = "受控根目录路径非法";
        return res;
    }
    if (detail::hasUnsafePathSyntax(staged)) {
        res.errorZh = "pending-apply staged 路径非法（阻断 UNC/ADS/穿越）";
        return res;
    }
    if (detail::hasUnsafePathSyntax(live)) {
        res.errorZh = "pending-apply live 目标路径非法（阻断 UNC/ADS/穿越）";
        return res;
    }
    if (detail::hasUnsafePathSyntax(exe)) {
        res.errorZh = "pending-apply exe 路径非法（阻断 UNC/ADS/穿越）";
        return res;
    }
    if (!cwd.empty() && detail::hasUnsafePathSyntax(cwd)) {
        res.errorZh = "pending-apply cwd 路径非法（阻断 UNC/ADS/穿越）";
        return res;
    }

    if (!detail::endsWithAsciiIgnoreCase(staged, ".dll")) {
        res.errorZh = "pending-apply staged 必须为 .dll 文件";
        return res;
    }
    if (!detail::endsWithAsciiIgnoreCase(live, ".dll")) {
        res.errorZh = "pending-apply live 必须为 .dll 文件";
        return res;
    }
    if (!detail::endsWithAsciiIgnoreCase(exe, ".exe")) {
        res.errorZh = "pending-apply exe 必须为 .exe 可执行文件";
        return res;
    }

    const char sep = (dataDir.find('\\') != std::string_view::npos) ? '\\' : '/';
    std::string stageRoot(dataDir);
    if (!stageRoot.empty() && !detail::isPathSep(stageRoot.back())) stageRoot.push_back(sep);
    stageRoot += "Cache";
    stageRoot.push_back(sep);
    stageRoot += "ModuleStage";

    std::string backupRoot(dataDir);
    if (!backupRoot.empty() && !detail::isPathSep(backupRoot.back())) backupRoot.push_back(sep);
    backupRoot += "Cache";
    backupRoot.push_back(sep);
    backupRoot += "ModuleBackups";

    const bool stagedInStage = detail::isSubpathOf(staged, stageRoot, false, false);
    const bool stagedInBackup = detail::isSubpathOf(staged, backupRoot, false, false);
    if (!stagedInStage && !stagedInBackup) {
        res.errorZh = "pending-apply staged 越出受控暂存/备份目录";
        return res;
    }

    if (!detail::isSubpathOf(live, appDir, false, true)) {
        res.errorZh = "pending-apply live 越出受控程序目录";
        return res;
    }

    if (!detail::isSubpathOf(exe, appDir, false, true)) {
        res.errorZh = "pending-apply exe 越出受控程序目录";
        return res;
    }

    if (!cwd.empty() &&
        !detail::isSubpathOf(cwd, appDir, true, false) &&
        !detail::isSubpathOf(cwd, dataDir, true, false)) {
        res.errorZh = "pending-apply cwd 越出受控目录边界";
        return res;
    }

    res.ok = true;
    return res;
}

} // namespace island::pending_apply_security
