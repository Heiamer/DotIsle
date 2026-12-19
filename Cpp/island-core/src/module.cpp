#include "host.h"
#include <cstdint>
#include <roapi.h>
#include <winrt/Windows.Data.Json.h>

extern "C" __declspec(dllexport) uint32_t dotisle_module_abi() {
    return 1;
}
extern "C" __declspec(dllexport) uint32_t dotisle_module_kind() {
    return 1;
}
extern "C" __declspec(dllexport) int32_t dotisle_module_run() {
    return island::run(false);
}

struct Buffer {
    uint8_t* ptr;
    size_t len;
};

extern "C" __declspec(dllexport) Buffer dotisle_service_call(const uint8_t* ptr, size_t len) noexcept {
    using winrt::Windows::Data::Json::JsonObject;
    std::string_view result = R"({"ok":false,"error":"invalid module request"})";
    auto init = RoInitialize(RO_INIT_MULTITHREADED);
    try {
        if (ptr && len && len <= 4 * 1024 * 1024 && (SUCCEEDED(init) || init == RPC_E_CHANGED_MODE)) {
            auto request =
                JsonObject::Parse(winrt::to_hstring(std::string_view(reinterpret_cast<const char*>(ptr), len)));
            auto method = request.GetNamedString(L"method", L"");
            if (method == L"describe")
                result =
                    R"({"ok":true,"value":{"id":"core","version":"5.6.3","abi":1,"coreApi":1,"coreMin":1,"coreMax":1,"dataSchema":1,"dependencies":[]}})";
            else if (method == L"health")
                result = R"({"ok":true,"value":{"success":true,"commands":0}})";
            else
                result = R"({"ok":false,"error":"bootstrap module has no service commands"})";
        }
    } catch (...) {}
    if (SUCCEEDED(init)) RoUninitialize();
    auto bytes = static_cast<uint8_t*>(CoTaskMemAlloc(result.size()));
    if (!bytes) return {};
    memcpy(bytes, result.data(), result.size());
    return {bytes, result.size()};
}

extern "C" __declspec(dllexport) void dotisle_service_free(Buffer buffer) noexcept {
    CoTaskMemFree(buffer.ptr);
}
