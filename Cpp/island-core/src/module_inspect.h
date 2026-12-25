#pragma once

#include "module_management.h"

#include <string>
#include <string_view>

#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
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
                                            bool requireHealth) {
    ModuleInspectResult res{};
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

inline std::string queryFocusProbeSuffix(const std::filesystem::path& filePath) {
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
    const auto identity = inspectModuleDll(sourcePath, id, false);
    if (!identity.valid) {
        return {false, identity.errorZh.empty() ? "模块身份校验失败" : identity.errorZh, false};
    }
    return mgr.stage(appDir, dataDir, id, sourcePath);
}

inline bool loadAndHealthCheckModules(const std::filesystem::path& appDir,
                                      std::string& errorZh,
                                      std::string& focusProbe) {
    focusProbe.clear();
    for (const auto& desc : kModuleCatalog) {
        const auto path = appDir / desc.fileName;
        std::error_code ec;
        if (!std::filesystem::is_regular_file(path, ec)) {
            errorZh = std::string("缺少模块文件 ") + std::string(desc.fileName);
            return false;
        }
        const auto inspected = inspectModuleDll(path, desc.id, desc.id != "desktop");
        if (!inspected.valid) {
            errorZh = inspected.errorZh.empty()
                          ? (std::string("模块 ") + std::string(desc.id) + " 初始化失败")
                          : inspected.errorZh;
            return false;
        }
        if (desc.id == "focus") {
            focusProbe = inspected.probe;
            if (focusProbe.empty()) focusProbe = queryFocusProbeSuffix(path);
        }
    }
    return true;
}

#endif // _WIN32

} // namespace island::module_mgmt
