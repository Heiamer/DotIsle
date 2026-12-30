#include <windows.h>
#include <objbase.h>
#include <atomic>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <stdexcept>
#include <string>
#include <thread>
#include <vector>

#pragma comment(lib, "ole32.lib")

namespace {

constexpr uint8_t kPngSig[8]{0x89, 'P', 'N', 'G', 0x0D, 0x0A, 0x1A, 0x0A};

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

std::string buildRichPreviewPayload(const char* id, const char* kind, const char* size, const char* material, int seq) {
    return std::string(R"({"snapshot":{"widgetSystemEnabled":true,"settings":{"WeatherCity":"Shanghai"},)") +
        R"("systemMetrics":{"cpuPercent":)" + std::to_string(20 + (seq % 50)) +
        R"(,"memoryPercent":58,"gpuPercent":31,"rxKiB":128,"txKiB":64},)" +
        R"("weather":{"city":"Shanghai","temp":23,"condition":"Sunny","high":26,"low":18},)" +
        R"("todos":[{"id":"t1","title":"Verify COM lifecycle","done":false}],)" +
        R"("widgetData":{")" + id + R"(":{"cpu":)" + std::to_string(20 + (seq % 50)) +
        R"(,"mem":58,"note":"round-)" + std::to_string(seq) + R"("}}},)" +
        R"("placement":{"id":")" + id + R"(","kind":")" + kind + R"(","size":")" + size +
        R"(","material":")" + material + R"(","opacity":0.95,"config":{"showSeconds":true,"accent":"blue","round":)" +
        std::to_string(seq) + R"(}}})";
}

} // namespace

int main() {
    wchar_t exePath[MAX_PATH]{};
    expect(GetModuleFileNameW(nullptr, exePath, MAX_PATH) > 0, "GetModuleFileNameW");
    auto dllPath = std::filesystem::path(exePath).parent_path() / L"dotisle_desktop.dll";
    HMODULE mod = LoadLibraryW(dllPath.c_str());
    expect(mod != nullptr, "LoadLibraryW dotisle_desktop.dll");

    using VerifyFn = int32_t (*)(const uint8_t*, size_t);
    using PreviewFn = ptrdiff_t (*)(const uint8_t*, size_t, uint8_t*, size_t);
    using LayoutFn = ptrdiff_t (*)(const uint8_t*, size_t, uint8_t*, size_t);

    auto verify = reinterpret_cast<VerifyFn>(GetProcAddress(mod, "dotisle_desktop_verify"));
    expect(verify != nullptr, "GetProcAddress dotisle_desktop_verify");
    auto preview = reinterpret_cast<PreviewFn>(GetProcAddress(mod, "dotisle_desktop_preview"));
    expect(preview != nullptr, "GetProcAddress dotisle_desktop_preview");
    auto layout = reinterpret_cast<LayoutFn>(GetProcAddress(mod, "dotisle_desktop_layout"));
    expect(layout != nullptr, "GetProcAddress dotisle_desktop_layout");

    auto outDir = std::filesystem::temp_directory_path() /
        (L"dotisle-aw42-test-" + std::to_wstring(GetCurrentProcessId()));
    std::error_code ec;
    std::filesystem::remove_all(outDir, ec);
    std::string utf8Dir = outDir.u8string().empty() ? std::string{} :
        std::string(reinterpret_cast<const char*>(outDir.u8string().data()), outDir.u8string().size());

    int32_t rc = verify(reinterpret_cast<const uint8_t*>(utf8Dir.data()), utf8Dir.size());
    expect(rc == 0, "dotisle_desktop_verify returned 0");

    size_t pngCount = 0;
    for (const auto& entry : std::filesystem::directory_iterator(outDir)) {
        if (entry.path().extension() != L".png") continue;
        auto bytes = readBytes(entry.path());
        expect(bytes.size() > 500, "png size > 500 bytes");
        expect(std::memcmp(bytes.data(), kPngSig, 8) == 0, "valid PNG magic header");
        ++pngCount;
    }
    expect(pngCount >= 90, "all 42+ widgets rendered in both solidLight and solidDark (>= 90 PNGs)");

    // 校验深浅主题及新增光学玻璃材质均真实生效且视觉输出互异
    for (const wchar_t* stem : {L"system_medium", L"aiQuota_medium", L"focus_small"}) {
        auto lightBytes = readBytes(outDir / (std::wstring(stem) + L"_solidLight.png"));
        auto darkBytes = readBytes(outDir / (std::wstring(stem) + L"_solidDark.png"));
        expect(!lightBytes.empty() && !darkBytes.empty() && lightBytes != darkBytes, "light/dark surfaces differ");
    }
    for (const wchar_t* stem : {L"clock_small", L"weather_medium", L"music_medium"}) {
        auto lg = readBytes(outDir / (std::wstring(stem) + L"_liquidGlass.png"));
        auto mf = readBytes(outDir / (std::wstring(stem) + L"_monetFrost.png"));
        auto cc = readBytes(outDir / (std::wstring(stem) + L"_colorCard.png"));
        auto sd = readBytes(outDir / (std::wstring(stem) + L"_solidDark.png"));
        expect(lg.size() > 500 && mf.size() > 500 && cc.size() > 500, "all 3 new glass/dynamic materials rendered");
        expect(lg != sd && mf != sd && cc != sd && lg != mf, "liquidGlass/monetFrost/colorCard/solidDark visually differ");
    }

    // 校验 default 主题与 macos 主题经 dotisle_desktop_preview 真实渲染且视觉输出互异
    {
        auto renderThemed = [&](const char* kind, const char* size, const char* theme) -> std::vector<uint8_t> {
            std::string payload = std::string(R"({"snapshot":{"widgetSystemEnabled":true,"settings":{"WeatherCity":"Shanghai","DesktopWidgetGlass":{"widgetTheme":")") +
                theme + R"(","backdropMode":"wallpaper","refraction":0.65,"dispersion":0.35,"blur":0.55,"saturation":1.35,"specularAngle":135,"borderEnabled":true,"tintStrength":0.32,"cornerPreset":"medium"}},)" +
                R"("weather":{"city":"Los Angeles","temp":15,"condition":"Cloudy","high":16,"low":11},)" +
                R"("todos":[{"id":"t1","title":"核对天气小组件","time":"2-3PM","completed":false}]},)" +
                R"("placement":{"id":"w-theme-cmp","kind":")" + kind + R"(","size":")" + size + R"(","material":"liquidGlass","opacity":1.0}})";
            std::vector<uint8_t> buf(1024 * 1024);
            ptrdiff_t n = preview(reinterpret_cast<const uint8_t*>(payload.data()), payload.size(), buf.data(), buf.size());
            expect(n > 500 && static_cast<size_t>(n) <= buf.size(), "themed preview rendered valid PNG");
            expect(std::memcmp(buf.data(), kPngSig, 8) == 0, "themed preview has PNG magic");
            buf.resize(static_cast<size_t>(n));
            return buf;
        };
        for (const auto& [k, sz] : std::vector<std::pair<const char*, const char*>>{
                 {"clock", "small"}, {"calendar", "small"}, {"calendar", "medium"}, {"weather", "medium"}, {"todos", "small"},
                 {"yearProgress", "medium"}, {"uptime", "small"}, {"anniversary", "small"}, {"countdown", "small"},
                 {"schedule", "medium"}, {"activityRings", "medium"}, {"habitTracker", "medium"}, {"waterGoal", "medium"},
                 {"hydration", "small"}, {"whiteNoise", "medium"}, {"vinylRecord", "medium"}, {"moonPhase", "medium"},
                 {"photoFrame", "small"}, {"polaroidMemories", "medium"}, {"storage", "medium"}, {"systemPro", "medium"},
                 {"cpuTemp", "small"}, {"diskSpeed", "small"}, {"netQuality", "small"}, {"launcher", "small"},
                 {"appFolder", "small"}, {"volumeSlider", "small"}, {"clipboard", "small"}, {"dropzone", "medium"},
                 {"aiAgentBoard", "medium"}, {"declarative", "small"}}) {
            auto defPng = renderThemed(k, sz, "default");
            auto macPng = renderThemed(k, sz, "macos");
            expect(defPng != macPng, "default and macos widget themes produce distinct visual renders");
        }
    }

    // 回归测试 1：从全新未初始化 COM 的 OS 线程多轮顺序调用 dotisle_desktop_preview（完整 JSON 载荷）
    {
        std::atomic<bool> freshOk{false};
        std::string freshErr;
        std::thread worker([&]() {
            try {
                struct PreviewCase {
                    const char* id;
                    const char* kind;
                    const char* size;
                    const char* material;
                };
                static constexpr PreviewCase kCases[]{
                    {"w-clock", "clock", "small", "solidDark"},
                    {"w-sys", "systemPro", "medium", "solidLight"},
                    {"w-weather", "weather", "medium", "solidDark"},
                    {"w-todos", "todos", "medium", "solidLight"},
                    {"w-quota", "aiQuota", "medium", "solidDark"},
                    {"w-focus", "focus", "small", "solidLight"},
                };
                std::vector<uint8_t> buf(1024 * 1024);
                for (int round = 0; round < 4; ++round) {
                    for (const auto& c : kCases) {
                        std::string payload = buildRichPreviewPayload(c.id, c.kind, c.size, c.material, round);
                        ptrdiff_t written = preview(
                            reinterpret_cast<const uint8_t*>(payload.data()),
                            payload.size(),
                            buf.data(),
                            buf.size());
                        expect(written > 500 && static_cast<size_t>(written) <= buf.size(),
                            "fresh-thread dotisle_desktop_preview returned valid PNG byte count");
                        expect(std::memcmp(buf.data(), kPngSig, 8) == 0,
                            "fresh-thread dotisle_desktop_preview valid PNG header");
                    }
                }
                freshOk.store(true);
            } catch (const std::exception& ex) {
                freshErr = ex.what();
            }
        });
        worker.join();
        expect(freshOk.load(), freshErr.empty() ? "fresh-thread preview test passed" : freshErr.c_str());
    }

    // 回归测试 2：多条全新未初始化 COM 的 OS 线程并发多轮调用 dotisle_desktop_preview
    {
        constexpr int kThreads = 4;
        constexpr int kRounds = 5;
        std::atomic<int> passed{0};
        std::atomic<bool> crashed{false};
        std::vector<std::thread> workers;
        workers.reserve(kThreads);
        for (int t = 0; t < kThreads; ++t) {
            workers.emplace_back([&, t]() {
                try {
                std::vector<uint8_t> buf(1024 * 1024);
                for (int r = 0; r < kRounds; ++r) {
                    const char* mat = ((t + r) % 2 == 0) ? "solidDark" : "solidLight";
                    const char* kind = (t % 2 == 0) ? "systemPro" : "weather";
                    std::string payload = buildRichPreviewPayload("w-conc", kind, "medium", mat, t * 100 + r);
                    ptrdiff_t written = preview(
                        reinterpret_cast<const uint8_t*>(payload.data()),
                        payload.size(),
                        buf.data(),
                        buf.size());
                    if (written <= 500 || static_cast<size_t>(written) > buf.size()) return;
                    if (std::memcmp(buf.data(), kPngSig, 8) != 0) return;
                }
                passed.fetch_add(1);
                } catch (...) {
                    crashed.store(true);
                }
            });
        }
        for (auto& w : workers) w.join();
        expect(!crashed.load(), "concurrent preview workers completed without exceptions");
        expect(passed.load() == kThreads, "all concurrent non-COM threads rendered valid preview PNGs");
    }

    // 回归测试 3：外部已初始化 MTA 套间（触发 RPC_E_CHANGED_MODE）时，不得错误反初始化外部套间
    {
        std::atomic<bool> mtaOk{false};
        std::atomic<bool> mtaCrashed{false};
        std::thread mtaWorker([&]() {
            try {
                HRESULT hr = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
                if (FAILED(hr)) return;
                std::vector<uint8_t> buf(1024 * 1024);
                std::string payload = buildRichPreviewPayload("w-mta", "clock", "small", "solidDark", 7);
                ptrdiff_t written = preview(
                    reinterpret_cast<const uint8_t*>(payload.data()),
                    payload.size(),
                    buf.data(),
                    buf.size());
                // 再次确认外部 MTA 套间未被 CoScopeGuard 破坏：二次 CoInitializeEx(MTA) 仍应返回 S_FALSE
                HRESULT hrCheck = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
                HRESULT hrLeak = E_FAIL;
                if (SUCCEEDED(hrCheck)) {
                    CoUninitialize();
                }
                if (hrCheck == S_FALSE) {
                    CoUninitialize();
                    // 泄漏检测：两次配对释放后 MTA 应被彻底拆除，第三次初始化必须重新返回 S_OK；
                    // 若守卫少调了一次 RoUninitialize（引用泄漏），这里会得到 S_FALSE。
                    hrLeak = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
                    if (SUCCEEDED(hrLeak)) {
                        CoUninitialize();
                    }
                }
                if (written > 500 && static_cast<size_t>(written) <= buf.size() &&
                    std::memcmp(buf.data(), kPngSig, 8) == 0 && hrCheck == S_FALSE && hrLeak == S_OK) {
                    mtaOk.store(true);
                }
            } catch (...) {
                mtaCrashed.store(true);
            }
        });
        mtaWorker.join();
        expect(!mtaCrashed.load(), "MTA worker completed without exceptions");
        expect(mtaOk.load(), "MTA caller apartment preserved across dotisle_desktop_preview (RPC_E_CHANGED_MODE)");
    }

    // 回归测试 4：负向路径 —— 畸形 JSON 与过小缓冲区必须返回负值错误码（绝不返回伪造 PNG）
    {
        std::atomic<bool> negOk{false};
        std::atomic<bool> negCrashed{false};
        std::thread negWorker([&]() {
            try {
                std::vector<uint8_t> buf(1024 * 1024, 0);
                const std::string badJson = "{invalid-json";
                ptrdiff_t badRc = preview(
                    reinterpret_cast<const uint8_t*>(badJson.data()),
                    badJson.size(),
                    buf.data(),
                    buf.size());
                if (badRc >= 0) return;

                std::string validPayload = buildRichPreviewPayload("w-small", "clock", "small", "solidDark", 1);
                std::vector<uint8_t> tiny(16, 0);
                ptrdiff_t tinyRc = preview(
                    reinterpret_cast<const uint8_t*>(validPayload.data()),
                    validPayload.size(),
                    tiny.data(),
                    tiny.size());
                if (tinyRc >= 0) return;

                // 顺带验证 dotisle_desktop_layout 在全新线程上的错误响应路径不崩溃
                std::vector<uint8_t> layoutBuf(65536, 0);
                ptrdiff_t layoutRc = layout(
                    reinterpret_cast<const uint8_t*>(badJson.data()),
                    badJson.size(),
                    layoutBuf.data(),
                    layoutBuf.size());
                if (layoutRc <= 0) return;

                negOk.store(true);
            } catch (...) {
                negCrashed.store(true);
            }
        });
        negWorker.join();
        expect(!negCrashed.load(), "negative-path worker completed without exceptions");
        expect(negOk.load(), "negative paths reject malformed JSON and undersized buffers without fake PNGs");
    }

    // 回归测试 5：高频混合 STA / MTA / 未初始化 COM 多线程风暴 + 活跃作用域反复归零压力测试
    // 专门压测“多线程并发退出 CoScopeGuard -> 活跃作用域归零清理工厂缓存并反初始化 ->
    // 紧接 MTA / STA 交替调用 JsonObject::Parse”全链路，防止 C++/WinRT factory_cache 竞态孤儿缓存与悬空指针复发。
    {
        constexpr int kWaves = 3;
        constexpr int kThreadsPerWave = 9; // 3 未初始化 + 3 外部 MTA + 3 外部 STA
        constexpr int kRoundsPerThread = 3;
        const std::string layoutReq = R"({"fontSize":14})";

        for (int wave = 0; wave < kWaves; ++wave) {
            std::atomic<int> ready{0};
            std::atomic<int> passed{0};
            std::atomic<bool> crashed{false};
            std::vector<std::thread> workers;
            workers.reserve(kThreadsPerWave);

            for (int t = 0; t < kThreadsPerWave; ++t) {
                workers.emplace_back([&, wave, t]() {
                    try {
                        const int mode = t % 3; // 0: 未初始化, 1: 外部 MTA, 2: 外部 STA
                        bool needCoUninit = false;
                        bool initOk = true;
                        if (mode == 1) {
                            HRESULT hr = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
                            if (FAILED(hr)) {
                                initOk = false;
                            } else {
                                needCoUninit = true;
                            }
                        } else if (mode == 2) {
                            HRESULT hr = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
                            if (FAILED(hr)) {
                                initOk = false;
                            } else {
                                needCoUninit = true;
                            }
                        }

                        // 屏障同步：最大化多线程同时进入/退出 CoScopeGuard 与 Object::Parse 的重叠窗口
                        ready.fetch_add(1, std::memory_order_acq_rel);
                        while (ready.load(std::memory_order_acquire) < kThreadsPerWave) {
                            std::this_thread::yield();
                        }
                        if (!initOk) return;

                        std::vector<uint8_t> buf(1024 * 1024);
                        std::vector<uint8_t> layoutBuf(65536);
                        bool threadOk = true;
                        for (int r = 0; r < kRoundsPerThread; ++r) {
                            const char* mat = ((wave + t + r) % 2 == 0) ? "solidDark" : "solidLight";
                            const char* kind = (r % 3 == 0) ? "clock" : ((r % 3 == 1) ? "systemPro" : "weather");
                            const char* sz = (r % 3 == 0) ? "small" : "medium";
                            std::string payload = buildRichPreviewPayload(
                                "w-storm", kind, sz, mat, wave * 1000 + t * 10 + r);
                            ptrdiff_t written = preview(
                                reinterpret_cast<const uint8_t*>(payload.data()),
                                payload.size(),
                                buf.data(),
                                buf.size());
                            if (written <= 500 || static_cast<size_t>(written) > buf.size() ||
                                std::memcmp(buf.data(), kPngSig, 8) != 0) {
                                threadOk = false;
                                break;
                            }
                            ptrdiff_t layoutWritten = layout(
                                reinterpret_cast<const uint8_t*>(layoutReq.data()),
                                layoutReq.size(),
                                layoutBuf.data(),
                                layoutBuf.size());
                            if (layoutWritten <= 0 || static_cast<size_t>(layoutWritten) > layoutBuf.size()) {
                                threadOk = false;
                                break;
                            }
                        }

                        if (needCoUninit) {
                            const DWORD expectedInit = (mode == 1) ? COINIT_MULTITHREADED : COINIT_APARTMENTTHREADED;
                            HRESULT hrCheck = CoInitializeEx(nullptr, expectedInit);
                            HRESULT hrLeak = E_FAIL;
                            if (SUCCEEDED(hrCheck)) {
                                CoUninitialize();
                            }
                            if (hrCheck == S_FALSE) {
                                CoUninitialize();
                                hrLeak = CoInitializeEx(nullptr, expectedInit);
                                if (SUCCEEDED(hrLeak)) {
                                    CoUninitialize();
                                }
                            }
                            if (hrCheck != S_FALSE || hrLeak != S_OK) {
                                threadOk = false;
                            }
                        }

                        if (threadOk) {
                            passed.fetch_add(1, std::memory_order_relaxed);
                        }
                    } catch (...) {
                        crashed.store(true, std::memory_order_relaxed);
                    }
                });
            }
            for (auto& w : workers) w.join();
            expect(!crashed.load(), "mixed STA/MTA storm wave completed without exceptions");
            expect(passed.load() == kThreadsPerWave, "all mixed STA/MTA storm workers passed without apartment corruption");

            // 每轮风暴全量退出（活跃作用域归零）后，立即在全新 MTA 与 STA 线程交替调用 preview 与 layout，
            // 验证 Windows.Data.Json.dll 卸载重载后工厂缓存无悬空指针。
            for (int followMode = 0; followMode < 2; ++followMode) {
                std::atomic<bool> followOk{false};
                std::atomic<bool> followCrashed{false};
                std::thread followWorker([&, wave, followMode]() {
                    try {
                        const DWORD coinit = (followMode == 0) ? COINIT_MULTITHREADED : COINIT_APARTMENTTHREADED;
                        HRESULT hr = CoInitializeEx(nullptr, coinit);
                        if (FAILED(hr)) return;
                        std::vector<uint8_t> buf(1024 * 1024);
                        std::vector<uint8_t> layoutBuf(65536);
                        std::string payload = buildRichPreviewPayload(
                            "w-follow", followMode == 0 ? "weather" : "clock",
                            followMode == 0 ? "medium" : "small",
                            (wave + followMode) % 2 == 0 ? "solidDark" : "solidLight",
                            wave * 10 + followMode);
                        ptrdiff_t written = preview(
                            reinterpret_cast<const uint8_t*>(payload.data()),
                            payload.size(),
                            buf.data(),
                            buf.size());
                        ptrdiff_t layoutWritten = layout(
                            reinterpret_cast<const uint8_t*>(layoutReq.data()),
                            layoutReq.size(),
                            layoutBuf.data(),
                            layoutBuf.size());
                        HRESULT hrCheck = CoInitializeEx(nullptr, coinit);
                        HRESULT hrLeak = E_FAIL;
                        if (SUCCEEDED(hrCheck)) {
                            CoUninitialize();
                        }
                        if (hrCheck == S_FALSE) {
                            CoUninitialize();
                            hrLeak = CoInitializeEx(nullptr, coinit);
                            if (SUCCEEDED(hrLeak)) {
                                CoUninitialize();
                            }
                        }
                        if (written > 500 && static_cast<size_t>(written) <= buf.size() &&
                            std::memcmp(buf.data(), kPngSig, 8) == 0 &&
                            layoutWritten > 0 && static_cast<size_t>(layoutWritten) <= layoutBuf.size() &&
                            hrCheck == S_FALSE && hrLeak == S_OK) {
                            followOk.store(true);
                        }
                    } catch (...) {
                        followCrashed.store(true);
                    }
                });
                followWorker.join();
                expect(!followCrashed.load(), "post-storm MTA/STA follow-up worker completed without exceptions");
                expect(followOk.load(), "post-storm MTA/STA follow-up preview & layout succeeded cleanly");
            }
        }
    }

    std::filesystem::remove_all(outDir, ec);
    FreeLibrary(mod);
    std::printf("desktop_widgets_42_test: ALL PASS (%zu verify PNGs + preview COM lifecycle & mixed STA/MTA storm regression)\n", pngCount);
    return 0;
}
