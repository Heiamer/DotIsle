#pragma once

#include "module_management.h"

#include <algorithm>
#include <cctype>
#include <filesystem>
#include <string>
#include <string_view>
#include <vector>

#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <wintrust.h>
#include <softpub.h>
#endif

namespace island::module_mgmt {

struct ModuleInspectResult {
    bool valid = false;
    bool is64Bit = false;
    std::string id;
    std::string version;
    std::string probe;
    std::string errorZh;
};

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

} // namespace detail

// 纯 C++23 跨平台模块 DLL 路径安全校验：
// 阻断空路径、控制字符、UNC（\\...、//...、\/...、/\...）、Win32 设备/NT 命名空间（\\.\、\\?\、\??\、\\?\UNC\...）、
// NTFS 备用数据流（ADS 冒号）、相对盘符路径、目录穿越（..）、尾随点号/空格以及非 .dll 扩展名。
inline bool validateModuleDllPathString(std::string_view raw, std::string* errorZhOut = nullptr) {
    auto fail = [&](const char* msg) {
        if (errorZhOut) *errorZhOut = msg;
        return false;
    };
    if (raw.empty()) return fail("模块 DLL 路径为空");
    for (unsigned char ch : raw) {
        if (ch < 0x20u || ch == 0x7Fu) return fail("模块 DLL 路径包含非法控制字符");
    }
    if (raw.size() >= 2 && detail::isPathSep(raw[0]) && detail::isPathSep(raw[1])) {
        return fail("安全策略拒绝加载 UNC 或设备命名空间路径的模块 DLL");
    }
    if (raw.size() >= 4 && detail::isPathSep(raw[0]) && raw[1] == '?' && raw[2] == '?' && detail::isPathSep(raw[3])) {
        return fail("安全策略拒绝加载 NT 对象命名空间路径的模块 DLL");
    }
    const size_t firstColon = raw.find(':');
    if (firstColon != std::string_view::npos) {
        if (firstColon != 1 || !detail::isAsciiAlpha(static_cast<unsigned char>(raw[0]))) {
            return fail("安全策略拒绝包含非法冒号或 NTFS 备用数据流（ADS）的模块路径");
        }
        if (raw.size() < 3 || !detail::isPathSep(raw[2])) {
            return fail("安全策略拒绝相对盘符路径的模块 DLL");
        }
        if (raw.find(':', 2) != std::string_view::npos) {
            return fail("安全策略拒绝包含 NTFS 备用数据流（ADS）的模块 DLL 路径");
        }
    }
    size_t pos = 0;
    while (pos < raw.size()) {
        size_t next = raw.find_first_of("\\/", pos);
        const std::string_view seg = (next == std::string_view::npos)
                                         ? raw.substr(pos)
                                         : raw.substr(pos, next - pos);
        if (seg == "..") {
            return fail("安全策略拒绝包含目录穿越（..）的模块 DLL 路径");
        }
        if (!seg.empty() && seg != "." && (seg.back() == '.' || seg.back() == ' ')) {
            return fail("安全策略拒绝包含尾随点号或空格的模块 DLL 路径");
        }
        if (next == std::string_view::npos) break;
        pos = next + 1;
    }
    if (!detail::endsWithAsciiIgnoreCase(raw, ".dll")) {
        return fail("模块文件必须以 .dll 结尾");
    }
    return true;
}

inline bool validateModuleDllPath(const std::filesystem::path& filePath, std::string* errorZhOut = nullptr) {
    return validateModuleDllPathString(detail::pathToUtf8String(filePath), errorZhOut);
}

inline bool isPathWithinControlledRoots(
    std::string_view candidatePath,
    const std::vector<std::string>& controlledRoots) {
    if (controlledRoots.empty()) return false;
    const auto candParts = detail::normalizePathComponents(candidatePath);
    if (candParts.empty()) return false;
    for (const auto& root : controlledRoots) {
        if (root.empty()) continue;
        if (root.size() >= 2 && detail::isPathSep(root[0]) && detail::isPathSep(root[1])) continue;
        const auto rootParts = detail::normalizePathComponents(root);
        if (rootParts.empty() || candParts.size() <= rootParts.size()) continue;
        bool match = true;
        for (size_t i = 0; i < rootParts.size(); ++i) {
            if (candParts[i] != rootParts[i]) {
                match = false;
                break;
            }
        }
        if (match) return true;
    }
    return false;
}

// 综合模块加载安全策略（纯 C++23 跨平台，供 Windows 加载器与 Linux ASan/UBSan 单测共同调用）：
// 1. 路径安全边界（阻断 UNC/设备前缀/ADS/目录穿越/非 .dll）无条件强制；
// 2. 目标 DLL 必须通过 Authenticode 签名校验，或（允许受控目录白名单时）严格位于受控根目录内，防止任意未验签 DLL 触发 DllMain。
inline bool evaluateModuleLoadPolicy(
    std::string_view candidatePath,
    bool authenticodeSigned,
    const std::vector<std::string>& controlledRoots,
    bool allowUnsignedInControlledRoots = true,
    std::string* errorZhOut = nullptr) {
    if (!validateModuleDllPathString(candidatePath, errorZhOut)) {
        return false;
    }
    if (authenticodeSigned) {
        return true;
    }
    if (allowUnsignedInControlledRoots && isPathWithinControlledRoots(candidatePath, controlledRoots)) {
        return true;
    }
    if (errorZhOut) {
        *errorZhOut = "模块 DLL 未通过 Authenticode 签名校验且不在受控目录白名单内，拒绝加载";
    }
    return false;
}

#ifdef _WIN32

inline std::vector<std::string> defaultControlledModuleRoots() {
    std::vector<std::string> roots;
    wchar_t selfPath[32768]{};
    const DWORD selfLen = GetModuleFileNameW(nullptr, selfPath, ARRAYSIZE(selfPath));
    if (selfLen > 0 && selfLen < ARRAYSIZE(selfPath)) {
        const auto appDir = std::filesystem::path(selfPath).parent_path();
        if (!appDir.empty()) roots.push_back(detail::pathToUtf8String(appDir));
    }
    wchar_t dataBuf[32768]{};
    const DWORD dataLen = GetEnvironmentVariableW(L"LYRICISLAND_NATIVE_DATA", dataBuf, ARRAYSIZE(dataBuf));
    if (dataLen > 0 && dataLen < ARRAYSIZE(dataBuf)) {
        const std::filesystem::path dataDir(std::wstring(dataBuf, dataLen));
        roots.push_back(detail::pathToUtf8String(dataDir / "Cache" / "ModuleStage"));
        roots.push_back(detail::pathToUtf8String(dataDir / "Cache" / "ModuleBackups"));
    }
    return roots;
}

inline bool verifyModuleAuthenticode(HANDLE hFile, const std::wstring& filePath) noexcept {
    using WinVerifyTrustFn = LONG(WINAPI*)(HWND, GUID*, LPVOID);
    HMODULE wintrust = LoadLibraryExW(L"wintrust.dll", nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32);
    if (!wintrust) return false;
    auto verifyTrust = reinterpret_cast<WinVerifyTrustFn>(GetProcAddress(wintrust, "WinVerifyTrust"));
    bool signedOk = false;
    if (verifyTrust) {
        WINTRUST_FILE_INFO fileInfo{};
        fileInfo.cbStruct = sizeof(fileInfo);
        fileInfo.pcwszFilePath = filePath.c_str();
        fileInfo.hFile = hFile;

        WINTRUST_DATA trustData{};
        trustData.cbStruct = sizeof(trustData);
        trustData.dwUIChoice = WTD_UI_NONE;
        trustData.fdwRevocationChecks = WTD_REVOKE_NONE;
        trustData.dwUnionChoice = WTD_CHOICE_FILE;
        trustData.pFile = &fileInfo;
        trustData.dwStateAction = WTD_STATEACTION_VERIFY;
        trustData.dwProvFlags = WTD_CACHE_ONLY_URL_RETRIEVAL;

        GUID action = WINTRUST_ACTION_GENERIC_VERIFY_V2;
        const LONG status = verifyTrust(static_cast<HWND>(INVALID_HANDLE_VALUE), &action, &trustData);
        signedOk = (status == ERROR_SUCCESS);

        trustData.dwStateAction = WTD_STATEACTION_CLOSE;
        verifyTrust(static_cast<HWND>(INVALID_HANDLE_VALUE), &action, &trustData);
    }
    FreeLibrary(wintrust);
    return signedOk;
}

// 在执行任何可能触发 DllMain 的 LoadLibraryExW 之前完成全部安全边界校验与非执行映像预检。
inline bool verifyModuleBeforeExecutableLoad(
    const std::filesystem::path& filePath,
    const std::vector<std::filesystem::path>& controlledRoots,
    std::string& errorZhOut) {
    if (!validateModuleDllPath(filePath, &errorZhOut)) {
        return false;
    }
    const DWORD attrs = GetFileAttributesW(filePath.c_str());
    if (attrs == INVALID_FILE_ATTRIBUTES || (attrs & FILE_ATTRIBUTE_DIRECTORY) != 0) {
        errorZhOut = "找不到指定的模块 DLL 文件";
        return false;
    }
    if ((attrs & FILE_ATTRIBUTE_REPARSE_POINT) != 0) {
        errorZhOut = "安全策略拒绝加载符号链接或重解析点指向的模块 DLL";
        return false;
    }

    HANDLE hFile = CreateFileW(
        filePath.c_str(),
        GENERIC_READ,
        FILE_SHARE_READ,
        nullptr,
        OPEN_EXISTING,
        FILE_ATTRIBUTE_NORMAL,
        nullptr);
    if (hFile == INVALID_HANDLE_VALUE) {
        errorZhOut = "无法以只读方式打开模块 DLL 进行安全校验";
        return false;
    }

    std::wstring finalWide;
    const DWORD needed = GetFinalPathNameByHandleW(hFile, nullptr, 0, FILE_NAME_NORMALIZED | VOLUME_NAME_DOS);
    if (needed == 0 || needed > 32768u) {
        CloseHandle(hFile);
        errorZhOut = "无法规范化模块 DLL 最终路径";
        return false;
    }
    finalWide.resize(needed);
    const DWORD got = GetFinalPathNameByHandleW(hFile, finalWide.data(), needed, FILE_NAME_NORMALIZED | VOLUME_NAME_DOS);
    if (got == 0 || got >= needed) {
        CloseHandle(hFile);
        errorZhOut = "无法解析模块 DLL 最终路径";
        return false;
    }
    finalWide.resize(got);

    // 规范化后若落入 \\?\UNC\ 立即拒绝，剥离本地盘符前缀 \\?\ 后再次做完整路径策略校验
    std::wstring normalizedLocal = finalWide;
    if (normalizedLocal.size() >= 8 &&
        _wcsnicmp(normalizedLocal.c_str(), L"\\\\?\\UNC\\", 8) == 0) {
        CloseHandle(hFile);
        errorZhOut = "安全策略拒绝重定向至 UNC 网络路径的模块 DLL";
        return false;
    }
    if (normalizedLocal.size() >= 4 && normalizedLocal.compare(0, 4, L"\\\\?\\") == 0) {
        normalizedLocal.erase(0, 4);
    }

    const std::string normalizedUtf8 = detail::pathToUtf8String(std::filesystem::path(normalizedLocal));
    std::vector<std::string> rootStrings;
    if (controlledRoots.empty()) {
        rootStrings = defaultControlledModuleRoots();
    } else {
        rootStrings.reserve(controlledRoots.size());
        for (const auto& r : controlledRoots) {
            if (!r.empty()) rootStrings.push_back(detail::pathToUtf8String(r));
        }
    }

    const bool authenticodeSigned = verifyModuleAuthenticode(hFile, normalizedLocal);
    CloseHandle(hFile);

    if (!evaluateModuleLoadPolicy(normalizedUtf8, authenticodeSigned, rootStrings, true, &errorZhOut)) {
        return false;
    }

    // 优先以非执行方式映射校验映像完整性（绝不触发 DllMain）
    const UINT prevMode = SetErrorMode(SEM_FAILCRITICALERRORS | SEM_NOGPFAULTERRORBOX | SEM_NOOPENFILEERRORBOX);
    HMODULE dataMod = LoadLibraryExW(
        normalizedLocal.c_str(),
        nullptr,
        LOAD_LIBRARY_AS_DATAFILE_EXCLUSIVE | LOAD_LIBRARY_AS_IMAGE_RESOURCE);
    SetErrorMode(prevMode);
    if (!dataMod) {
        errorZhOut = "模块 DLL 非执行映像预检失败";
        return false;
    }
    FreeLibrary(dataMod);
    return true;
}

inline std::string extractJsonStringField(std::string_view json, std::string_view key) {
    const std::string needle = std::string("\"") + std::string(key) + "\":\"";
    const auto pos = json.find(needle);
    if (pos == std::string_view::npos) return {};
    const auto start = pos + needle.size();
    const auto end = json.find('"', start);
    if (end == std::string_view::npos) return {};
    return std::string(json.substr(start, end - start));
}

inline bool jsonHealthSucceeded(std::string_view json) {
    return json.find("\"success\":true") != std::string_view::npos ||
           json.find("\"success\": true") != std::string_view::npos;
}

inline std::string callService(HMODULE mod, std::string_view request) {
    struct Buffer { uint8_t* ptr; size_t len; };
    using Call = Buffer(__cdecl*)(const uint8_t*, size_t);
    using Free = void(__cdecl*)(Buffer);
    auto call = reinterpret_cast<Call>(GetProcAddress(mod, "dotisle_service_call"));
    auto release = reinterpret_cast<Free>(GetProcAddress(mod, "dotisle_service_free"));
    if (!call || !release) return {};
    const auto buf = call(reinterpret_cast<const uint8_t*>(request.data()), request.size());
    std::string out;
    if (buf.ptr && buf.len) out.assign(reinterpret_cast<char*>(buf.ptr), buf.len);
    release(buf);
    return out;
}

inline ModuleInspectResult inspectModuleDll(const std::filesystem::path& filePath,
                                            std::string_view expectedId,
                                            bool requireHealth,
                                            const std::vector<std::filesystem::path>& controlledRoots = {}) {
    ModuleInspectResult res{};
    if (!validateModuleDllPath(filePath, &res.errorZh)) {
        return res;
    }
    const auto pe = validatePeDllFile(filePath);
    res.is64Bit = pe.is64Bit;
    if (!pe.valid) {
        res.errorZh = pe.errorZh;
        return res;
    }
    if (pe.is64Bit != processIs64Bit()) {
        res.errorZh = "模块 DLL 架构与当前进程不匹配";
        return res;
    }
    if (!verifyModuleBeforeExecutableLoad(filePath, controlledRoots, res.errorZh)) {
        return res;
    }

    const UINT previous = SetErrorMode(SEM_FAILCRITICALERRORS | SEM_NOGPFAULTERRORBOX | SEM_NOOPENFILEERRORBOX);
    HMODULE mod = LoadLibraryExW(filePath.c_str(), nullptr,
                                 LOAD_LIBRARY_SEARCH_DLL_LOAD_DIR | LOAD_LIBRARY_SEARCH_SYSTEM32);
    SetErrorMode(previous);
    if (!mod) {
        res.errorZh = "无法加载模块 DLL 进行身份校验";
        return res;
    }

    auto fail = [&](const char* message) {
        FreeLibrary(mod);
        res.errorZh = message;
        return res;
    };

    if (expectedId == "desktop") {
        using Abi = uint32_t(__cdecl*)();
        auto abi = reinterpret_cast<Abi>(GetProcAddress(mod, "dotisle_desktop_abi"));
        if (!abi || abi() != 1u) return fail("桌面模块身份校验失败");
        res.id = "desktop";
        res.version = std::string(kBuiltinModuleVersion);
        res.valid = true;
        FreeLibrary(mod);
        return res;
    }

    if (expectedId == "core") {
        using Abi = uint32_t(__cdecl*)();
        using Kind = uint32_t(__cdecl*)();
        auto abi = reinterpret_cast<Abi>(GetProcAddress(mod, "dotisle_module_abi"));
        auto kind = reinterpret_cast<Kind>(GetProcAddress(mod, "dotisle_module_kind"));
        if (!abi || !kind || abi() != 1u || kind() != 1u) return fail("CORE 模块身份校验失败");
    }

    const auto describe = callService(mod, R"({"method":"describe"})");
    if (describe.empty()) return fail("模块缺少 describe 身份接口");
    res.id = extractJsonStringField(describe, "id");
    res.version = extractJsonStringField(describe, "version");
    res.probe = extractJsonStringField(describe, "probe");
    if (res.id != expectedId) {
        FreeLibrary(mod);
        res.errorZh = "模块身份与目标模块不匹配";
        return res;
    }
    if (requireHealth) {
        const auto health = callService(mod, R"({"method":"health"})");
        if (!jsonHealthSucceeded(health)) return fail("模块健康检查失败");
    }
    res.valid = true;
    FreeLibrary(mod);
    return res;
}

inline std::string queryFocusProbeSuffix(const std::filesystem::path& filePath,
                                         const std::vector<std::filesystem::path>& controlledRoots = {}) {
    std::string errZh;
    if (!verifyModuleBeforeExecutableLoad(filePath, controlledRoots, errZh)) {
        return {};
    }
    const UINT previous = SetErrorMode(SEM_FAILCRITICALERRORS | SEM_NOGPFAULTERRORBOX | SEM_NOOPENFILEERRORBOX);
    HMODULE mod = LoadLibraryExW(filePath.c_str(), nullptr,
                                 LOAD_LIBRARY_SEARCH_DLL_LOAD_DIR | LOAD_LIBRARY_SEARCH_SYSTEM32);
    SetErrorMode(previous);
    if (!mod) return {};
    const auto describe = callService(mod, R"({"method":"describe"})");
    auto probe = extractJsonStringField(describe, "probe");
    if (probe.empty()) {
        const auto reply = callService(mod, R"({"method":"timerSubtitle"})");
        probe = extractJsonStringField(reply, "suffix");
    }
    FreeLibrary(mod);
    return probe;
}

inline CommandOutcome stageInspected(ModuleManager& mgr,
                                     const std::filesystem::path& appDir,
                                     const std::filesystem::path& dataDir,
                                     std::string_view id,
                                     const std::filesystem::path& sourcePath) {
    std::vector<std::filesystem::path> roots;
    if (!appDir.empty()) roots.push_back(appDir);
    if (!dataDir.empty()) {
        roots.push_back(dataDir / "Cache" / "ModuleStage");
        roots.push_back(dataDir / "Cache" / "ModuleBackups");
    }
    const auto identity = inspectModuleDll(sourcePath, id, false, roots);
    if (!identity.valid) {
        return {false, identity.errorZh.empty() ? "模块身份校验失败" : identity.errorZh, false};
    }
    return mgr.stage(appDir, dataDir, id, sourcePath);
}

inline bool loadAndHealthCheckModules(const std::filesystem::path& appDir,
                                      std::string& errorZh,
                                      std::string& focusProbe) {
    focusProbe.clear();
    const std::vector<std::filesystem::path> roots = appDir.empty()
                                                         ? std::vector<std::filesystem::path>{}
                                                         : std::vector<std::filesystem::path>{appDir};
    for (const auto& desc : kModuleCatalog) {
        const auto path = appDir / desc.fileName;
        std::error_code ec;
        if (!std::filesystem::is_regular_file(path, ec)) {
            errorZh = std::string("缺少模块文件 ") + std::string(desc.fileName);
            return false;
        }
        const auto inspected = inspectModuleDll(path, desc.id, desc.id != "desktop", roots);
        if (!inspected.valid) {
            errorZh = inspected.errorZh.empty()
                          ? (std::string("模块 ") + std::string(desc.id) + " 初始化失败")
                          : inspected.errorZh;
            return false;
        }
        if (desc.id == "focus") {
            focusProbe = inspected.probe;
            if (focusProbe.empty()) focusProbe = queryFocusProbeSuffix(path, roots);
        }
    }
    return true;
}

#endif // _WIN32

} // namespace island::module_mgmt
