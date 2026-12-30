// Generic DotIsle service module DLL. Identity is selected at compile time via
// DOTISLE_MODULE_ID so each packaged dotisle_<id>.dll describes itself correctly.
#include "dotisle_version.h"
#include <cstdint>
#include <cstring>
#include <new>
#include <string>
#include <string_view>

#ifndef DOTISLE_MODULE_ID
#define DOTISLE_MODULE_ID "unknown"
#endif

namespace {

constexpr const char* kModuleId = DOTISLE_MODULE_ID;
constexpr const char* kModuleVersion = DOTISLE_VERSION_STR;

std::string describeJson() {
    std::string json = "{\"ok\":true,\"value\":{\"id\":\"";
    json += kModuleId;
    json += "\",\"version\":\"";
    json += kModuleVersion;
    json += "\",\"abi\":1,\"coreApi\":1,\"coreMin\":1,\"coreMax\":1,\"dataSchema\":1,\"dependencies\":[]";
#ifdef DOTISLE_MODULE_PROBE
    json += ",\"probe\":\"DLL-PROBE\"";
#endif
    json += "}}";
    return json;
}

std::string healthJson() {
#ifdef DOTISLE_MODULE_BROKEN
    return R"({"ok":true,"value":{"success":false,"error":"broken module fixture"}})";
#else
    return R"({"ok":true,"value":{"success":true,"commands":0}})";
#endif
}

} // namespace

extern "C" __declspec(dllexport) uint32_t dotisle_module_abi() { return 1; }

struct Buffer { uint8_t* ptr; size_t len; };

extern "C" __declspec(dllexport) Buffer dotisle_service_call(const uint8_t* ptr, size_t len) noexcept {
    std::string result = R"({"ok":false,"error":"invalid module request"})";
    try {
        if (ptr && len && len <= 4u * 1024u * 1024u) {
            const std::string_view req(reinterpret_cast<const char*>(ptr), len);
            if (req.find("\"describe\"") != std::string_view::npos) {
                result = describeJson();
            } else if (req.find("\"health\"") != std::string_view::npos) {
                result = healthJson();
            } else if (req.find("\"timerSubtitle\"") != std::string_view::npos) {
#ifdef DOTISLE_MODULE_PROBE
                result = R"({"ok":true,"value":{"suffix":"DLL-PROBE"}})";
#else
                result = R"({"ok":true,"value":{"suffix":""}})";
#endif
            } else {
                result = R"({"ok":false,"error":"unsupported service method"})";
            }
        }
    } catch (...) {
        result = R"({"ok":false,"error":"module request failed"})";
    }
    auto* bytes = static_cast<uint8_t*>(::operator new(result.size(), std::nothrow));
    if (!bytes) return {};
    std::memcpy(bytes, result.data(), result.size());
    return {bytes, result.size()};
}

extern "C" __declspec(dllexport) void dotisle_service_free(Buffer buffer) noexcept {
    ::operator delete(buffer.ptr);
}
