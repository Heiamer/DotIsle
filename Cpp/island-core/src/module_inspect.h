#pragma once

#include "module_management.h"

#include <string>
#include <string_view>

#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <softpub.h>
#include <wintrust.h>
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

#ifdef _WIN32

inline std::string readEnvAllowlistA() {
    char buf[8192]{};
    const DWORD n = GetEnvironmentVariableA("DOTISLE_MODULE_SHA256_ALLOWLIST", buf, static_cast<DWORD>(sizeof(buf)));
    if (n == 0 || n >= sizeof(buf)) return {};
    return std::string(buf, n);
}

inline bool verifyAuthenticodeSignatureWin32(const std::filesystem::path& filePath) {
    HMODULE wintrust = LoadLibraryExW(L"wintrust.dll", nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32);
    if (!wintrust) return false;
    using WinVerifyTrustFn = LONG(WINAPI*)(HWND, GUID*, LPVOID);
    auto fn = reinterpret_cast<WinVerifyTrustFn>(GetProcAddress(wintrust, "WinVerifyTrust"));
    if (!fn) {
        FreeLibrary(wintrust);
        return false;
    }

    const std::wstring wpath = filePath.wstring();
    WINTRUST_FILE_INFO fileInfo{};
    fileInfo.cbStruct = sizeof(fileInfo);
    fileInfo.pcwszFilePath = wpath.c_str();

    WINTRUST_DATA trustData{};
    trustData.cbStruct = sizeof(trustData);
    trustData.dwUIChoice = WTD_UI_NONE;
    trustData.fdwRevocationChecks = WTD_REVOKE_NONE;
    trustData.dwUnionChoice = WTD_CHOICE_FILE;
    trustData.pFile = &fileInfo;
    trustData.dwStateAction = WTD_STATEACTION_VERIFY;
    trustData.dwProvFlags = WTD_SAFER_FLAG | WTD_CACHE_ONLY_URL_RETRIEVAL;

    GUID action = WINTRUST_ACTION_GENERIC_VERIFY_V2;
    const LONG status = fn(static_cast<HWND>(INVALID_HANDLE_VALUE), &action, &trustData);

    trustData.dwStateAction = WTD_STATEACTION_CLOSE;
    fn(static_cast<HWND>(INVALID_HANDLE_VALUE), &action, &trustData);

    FreeLibrary(wintrust);
    return status == ERROR_SUCCESS;
}

inline bool verifyDatafileMappingWin32(const std::filesystem::path& filePath) {
    const UINT previous = SetErrorMode(SEM_FAILCRITICALERRORS | SEM_NOGPFAULTERRORBOX | SEM_NOOPENFILEERRORBOX);
    HMODULE dataMod = LoadLibraryExW(filePath.c_str(), nullptr,
                                     LOAD_LIBRARY_AS_DATAFILE | LOAD_LIBRARY_AS_IMAGE_RESOURCE);
    SetErrorMode(previous);
    if (!dataMod) return false;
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
                                            const std::filesystem::path& appDir = {},
                                            const std::filesystem::path& dataDir = {},
                                            const ModuleTrustPolicy* explicitPolicy = nullptr) {
    ModuleInspectResult res{};
    // 1. 路径词法安全 + 静态 PE 头与导出表解析（零 LoadLibrary / 零 DllMain 执行）
    const auto peStatic = inspectPeModuleStatic(filePath, expectedId);
    res.is64Bit = peStatic.is64Bit;
    if (!peStatic.valid) {
        res.errorZh = peStatic.errorZh;
        return res;
    }
    if (peStatic.is64Bit != processIs64Bit()) {
        res.errorZh = "模块 DLL 架构与当前进程不匹配";
        return res;
    }

    // 2. 使用 LOAD_LIBRARY_AS_DATAFILE 预检 PE 映像结构（绝不执行 DllMain）
    if (!verifyDatafileMappingWin32(filePath)) {
        res.errorZh = "模块 DLL 数据映像校验失败";
        return res;
    }

    // 3. 在实际可执行 LoadLibraryExW 前强制执行 Authenticode 签名或白名单 SHA-256 校验（fail-closed）
    ModuleTrustPolicy effectivePolicy{};
    if (explicitPolicy) {
        effectivePolicy = *explicitPolicy;
    } else {
        effectivePolicy.requireTrustedModule = true;
        effectivePolicy.allowAuthenticode = true;
        effectivePolicy.allowedSha256Hex = loadModuleSha256Whitelist(appDir, dataDir, readEnvAllowlistA());
    }
    const bool authValid = effectivePolicy.allowAuthenticode && verifyAuthenticodeSignatureWin32(filePath);
    std::string trustErr;
    if (!evaluateModuleTrust(authValid, peStatic.sha256Hex, effectivePolicy, trustErr)) {
        res.errorZh = trustErr;
        return res;
    }

    // 4. 全部安全与信任校验通过后，方可执行 LoadLibraryExW 查询运行时身份与健康状态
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
                                         const std::filesystem::path& appDir = {},
                                         const std::filesystem::path& dataDir = {}) {
    const auto peStatic = inspectPeModuleStatic(filePath, "focus");
    if (!peStatic.valid || peStatic.is64Bit != processIs64Bit()) return {};
    ModuleTrustPolicy policy{};
    policy.requireTrustedModule = true;
    policy.allowAuthenticode = true;
    policy.allowedSha256Hex = loadModuleSha256Whitelist(appDir, dataDir, readEnvAllowlistA());
    const bool authValid = verifyAuthenticodeSignatureWin32(filePath);
    std::string trustErr;
    if (!evaluateModuleTrust(authValid, peStatic.sha256Hex, policy, trustErr)) return {};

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
    const auto identity = inspectModuleDll(sourcePath, id, false, appDir, dataDir);
    if (!identity.valid) {
        return {false, identity.errorZh.empty() ? "模块身份校验失败" : identity.errorZh, false};
    }
    return mgr.stage(appDir, dataDir, id, sourcePath);
}

inline bool loadAndHealthCheckModules(const std::filesystem::path& appDir,
                                      std::string& errorZh,
                                      std::string& focusProbe,
                                      const std::filesystem::path& dataDir = {}) {
    focusProbe.clear();
    for (const auto& desc : kModuleCatalog) {
        const auto path = appDir / desc.fileName;
        std::error_code ec;
        if (!std::filesystem::is_regular_file(path, ec)) {
            errorZh = std::string("缺少模块文件 ") + std::string(desc.fileName);
            return false;
        }
        const auto inspected = inspectModuleDll(path, desc.id, desc.id != "desktop", appDir, dataDir);
        if (!inspected.valid) {
            errorZh = inspected.errorZh.empty()
                          ? (std::string("模块 ") + std::string(desc.id) + " 初始化失败")
                          : inspected.errorZh;
            return false;
        }
        if (desc.id == "focus") {
            focusProbe = inspected.probe;
            if (focusProbe.empty()) focusProbe = queryFocusProbeSuffix(path, appDir, dataDir);
        }
    }
    return true;
}

#endif // _WIN32

} // namespace island::module_mgmt
