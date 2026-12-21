#include <windows.h>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <stdexcept>
#include <string>
#include <vector>

namespace {

void expect(bool cond, const char* msg) {
    if (!cond) {
        std::fprintf(stderr, "FAIL: %s\n", msg);
        throw std::runtime_error(msg);
    }
}

std::vector<uint8_t> readBytes(const std::filesystem::path& p) {
    std::ifstream in(p, std::ios::binary);
    return std::vector<uint8_t>((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
}

} // namespace

int main() {
    wchar_t exePath[MAX_PATH]{};
    expect(GetModuleFileNameW(nullptr, exePath, MAX_PATH) > 0, "GetModuleFileNameW");
    auto dllPath = std::filesystem::path(exePath).parent_path() / L"dotisle_desktop.dll";
    HMODULE mod = LoadLibraryW(dllPath.c_str());
    expect(mod != nullptr, "LoadLibraryW dotisle_desktop.dll");

    using VerifyFn = int32_t (*)(const uint8_t*, size_t);
    auto verify = reinterpret_cast<VerifyFn>(GetProcAddress(mod, "dotisle_desktop_verify"));
    expect(verify != nullptr, "GetProcAddress dotisle_desktop_verify");

    auto outDir = std::filesystem::temp_directory_path() /
        (L"dotisle-aw42-test-" + std::to_wstring(GetCurrentProcessId()));
    std::error_code ec;
    std::filesystem::remove_all(outDir, ec);
    std::string utf8Dir = outDir.u8string().empty() ? std::string{} :
        std::string(reinterpret_cast<const char*>(outDir.u8string().data()), outDir.u8string().size());

    int32_t rc = verify(reinterpret_cast<const uint8_t*>(utf8Dir.data()), utf8Dir.size());
    expect(rc == 0, "dotisle_desktop_verify returned 0");

    size_t pngCount = 0;
    const uint8_t pngSig[8]{0x89, 'P', 'N', 'G', 0x0D, 0x0A, 0x1A, 0x0A};
    for (const auto& entry : std::filesystem::directory_iterator(outDir)) {
        if (entry.path().extension() != L".png") continue;
        auto bytes = readBytes(entry.path());
        expect(bytes.size() > 500, "png size > 500 bytes");
        expect(std::memcmp(bytes.data(), pngSig, 8) == 0, "valid PNG magic header");
        ++pngCount;
    }
    expect(pngCount >= 90, "all 42+ widgets rendered in both solidLight and solidDark (>= 90 PNGs)");

    // 校验深浅主题双生效（system_medium / aiQuota_medium / focus_small）
    for (const wchar_t* stem : {L"system_medium", L"aiQuota_medium", L"focus_small"}) {
        auto lightBytes = readBytes(outDir / (std::wstring(stem) + L"_solidLight.png"));
        auto darkBytes = readBytes(outDir / (std::wstring(stem) + L"_solidDark.png"));
        expect(!lightBytes.empty() && !darkBytes.empty() && lightBytes != darkBytes, "light/dark surfaces differ");
    }

    std::filesystem::remove_all(outDir, ec);
    FreeLibrary(mod);
    std::printf("desktop_widgets_42_test: ALL PASS (%zu PNGs verified)\n", pngCount);
    return 0;
}
