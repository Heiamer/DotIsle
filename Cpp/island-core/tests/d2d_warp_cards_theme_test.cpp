#include "renderer.h"
#include <objbase.h>
#include <wincrypt.h>
#include <wincodec.h>
#include <wrl/client.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <iomanip>
#include <iostream>
#include <memory>
#include <optional>
#include <stdexcept>
#include <string>
#include <utility>
#include <vector>

namespace {

using Microsoft::WRL::ComPtr;
using namespace island;

void expect(bool condition, const std::string& message) {
    if (!condition) {
        std::cerr << "[FAIL] " << message << "\n";
        throw std::runtime_error(message);
    }
}

struct ComApartmentGuard {
    bool initialized = false;

    ComApartmentGuard() {
        const HRESULT hr = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
        if (SUCCEEDED(hr)) {
            initialized = true;
        } else if (hr != RPC_E_CHANGED_MODE) {
            expect(false, "CoInitializeEx(COINIT_APARTMENTTHREADED) failed");
        }
    }

    ~ComApartmentGuard() {
        if (initialized) CoUninitialize();
    }
};

struct WindowClassGuard {
    std::wstring className;
    HINSTANCE instance = nullptr;

    explicit WindowClassGuard(const wchar_t* clsName) : className(clsName), instance(GetModuleHandleW(nullptr)) {
        WNDCLASSW wc{};
        wc.hInstance = instance;
        wc.lpfnWndProc = DefWindowProcW;
        wc.lpszClassName = className.c_str();
        if (!RegisterClassW(&wc) && GetLastError() != ERROR_CLASS_ALREADY_EXISTS) {
            expect(false, "RegisterClassW failed for offscreen D2D/WARP cards theme test window");
        }
    }

    WindowClassGuard(const WindowClassGuard&) = delete;
    WindowClassGuard& operator=(const WindowClassGuard&) = delete;

    ~WindowClassGuard() {
        if (!className.empty() && instance) {
            UnregisterClassW(className.c_str(), instance);
        }
    }
};

struct ScopedHwnd {
    HWND hwnd = nullptr;

    ScopedHwnd() = default;
    explicit ScopedHwnd(const WindowClassGuard& wc) { recreate(wc); }

    ScopedHwnd(const ScopedHwnd&) = delete;
    ScopedHwnd& operator=(const ScopedHwnd&) = delete;

    void recreate(const WindowClassGuard& wc) {
        reset();
        hwnd = CreateWindowExW(WS_EX_NOREDIRECTIONBITMAP | WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE, wc.className.c_str(),
                               L"DotIsle D2D WARP Cards Theme Test", WS_POPUP, 0, 0, static_cast<int>(canvasWidth),
                               static_cast<int>(canvasHeight), nullptr, nullptr, wc.instance, nullptr);
        expect(hwnd != nullptr, "CreateWindowExW failed for offscreen D2D/WARP cards theme test window");
    }

    void reset() {
        if (hwnd) {
            DestroyWindow(hwnd);
            hwnd = nullptr;
        }
    }

    ~ScopedHwnd() { reset(); }
};

void drainThreadMessages() {
    MSG msg{};
    while (PeekMessageW(&msg, nullptr, 0, 0, PM_REMOVE)) {
        TranslateMessage(&msg);
        DispatchMessageW(&msg);
    }
}

struct DecodedImage {
    UINT width = 0;
    UINT height = 0;
    std::vector<BYTE> pixels; // 32bpp PBGRA
};

struct PixelMetrics {
    UINT width = 0;
    UINT height = 0;
    size_t totalPixels = 0;
    size_t nonTransparentPixels = 0;
    size_t nonZeroRgbPixels = 0;
    size_t capsuleCoreTotal = 0;
    size_t capsuleCoreAlpha = 0;
    size_t capsuleInteriorTotal = 0;
    size_t capsuleOpaqueInterior = 0;
    size_t foregroundContrastPixels = 0;
    double modeBgLuminance = 0.0;
    double meanBgLuminance = 0.0;
    double meanFgLuminance = 0.0;
    double meanInteriorLuminance = 0.0;
    UINT minX = 0;
    UINT maxX = 0;
    UINT minY = 0;
    UINT maxY = 0;
    bool hasBounds = false;

    double nonTransparentRatio() const {
        return totalPixels > 0 ? static_cast<double>(nonTransparentPixels) / static_cast<double>(totalPixels) : 0.0;
    }

    double nonZeroRgbRatio() const {
        return totalPixels > 0 ? static_cast<double>(nonZeroRgbPixels) / static_cast<double>(totalPixels) : 0.0;
    }

    double capsuleCoreAlphaRatio() const {
        return capsuleCoreTotal > 0 ? static_cast<double>(capsuleCoreAlpha) / static_cast<double>(capsuleCoreTotal)
                                    : 0.0;
    }

    double foregroundContrastRatio() const {
        return capsuleInteriorTotal > 0
                   ? static_cast<double>(foregroundContrastPixels) / static_cast<double>(capsuleInteriorTotal)
                   : 0.0;
    }

    double fgBgLuminanceDelta() const { return std::abs(meanFgLuminance - meanBgLuminance); }
};

DecodedImage decodeBase64Png(const std::wstring& pngB64) {
    expect(!pngB64.empty(), "Renderer::preview returned empty Base64 PNG");

    DWORD binarySize = 0;
    expect(CryptStringToBinaryW(pngB64.c_str(), static_cast<DWORD>(pngB64.size()), CRYPT_STRING_BASE64, nullptr,
                                &binarySize, nullptr, nullptr) != FALSE &&
               binarySize > 8,
           "Base64 PNG size query failed");

    std::vector<BYTE> pngBytes(binarySize);
    expect(CryptStringToBinaryW(pngB64.c_str(), static_cast<DWORD>(pngB64.size()), CRYPT_STRING_BASE64, pngBytes.data(),
                                &binarySize, nullptr, nullptr) != FALSE,
           "Base64 PNG decode failed");
    pngBytes.resize(binarySize);
    expect(pngBytes[0] == 0x89 && pngBytes[1] == 'P' && pngBytes[2] == 'N' && pngBytes[3] == 'G',
           "Decoded preview does not have a valid PNG header");

    ComPtr<IWICImagingFactory> wic;
    expect(SUCCEEDED(CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&wic))),
           "WIC factory creation failed");

    ComPtr<IStream> stream;
    expect(SUCCEEDED(CreateStreamOnHGlobal(nullptr, TRUE, &stream)), "WIC memory stream creation failed");
    ULONG written = 0;
    expect(SUCCEEDED(stream->Write(pngBytes.data(), static_cast<ULONG>(pngBytes.size()), &written)) &&
               written == pngBytes.size(),
           "Writing PNG bytes to memory stream failed");
    LARGE_INTEGER zero{};
    expect(SUCCEEDED(stream->Seek(zero, STREAM_SEEK_SET, nullptr)), "Rewinding PNG stream failed");

    ComPtr<IWICBitmapDecoder> decoder;
    expect(SUCCEEDED(wic->CreateDecoderFromStream(stream.Get(), nullptr, WICDecodeMetadataCacheOnLoad, &decoder)),
           "WIC PNG decoder creation failed");
    ComPtr<IWICBitmapFrameDecode> frameDecode;
    expect(SUCCEEDED(decoder->GetFrame(0, &frameDecode)), "WIC PNG frame 0 decode failed");
    ComPtr<IWICFormatConverter> converter;
    expect(SUCCEEDED(wic->CreateFormatConverter(&converter)), "WIC format converter creation failed");
    expect(SUCCEEDED(converter->Initialize(frameDecode.Get(), GUID_WICPixelFormat32bppPBGRA, WICBitmapDitherTypeNone,
                                           nullptr, 0.0, WICBitmapPaletteTypeCustom)),
           "WIC format converter initialization failed");

    DecodedImage out;
    expect(SUCCEEDED(converter->GetSize(&out.width, &out.height)), "WIC GetSize failed");
    expect(out.width > 0 && out.height > 0 && out.width <= 8192 && out.height <= 8192,
           "Decoded PNG dimensions must be non-zero and free of overflow");

    const uint64_t expectedBytes = static_cast<uint64_t>(out.width) * static_cast<uint64_t>(out.height) * 4ull;
    expect(expectedBytes > 0 && expectedBytes <= 64ull * 1024ull * 1024ull, "Decoded pixel buffer size overflow");
    const UINT stride = out.width * 4u;
    out.pixels.resize(static_cast<size_t>(expectedBytes));
    expect(SUCCEEDED(converter->CopyPixels(nullptr, stride, static_cast<UINT>(out.pixels.size()), out.pixels.data())),
           "WIC CopyPixels readback failed");
    return out;
}

double unpremultipliedLuminance(BYTE b, BYTE g, BYTE r, BYTE a) {
    if (a == 0) return 0.0;
    const double invA = 255.0 / static_cast<double>(a);
    const double ur = std::min(255.0, static_cast<double>(r) * invA);
    const double ug = std::min(255.0, static_cast<double>(g) * invA);
    const double ub = std::min(255.0, static_cast<double>(b) * invA);
    return 0.2126 * ur + 0.7152 * ug + 0.0722 * ub;
}

PixelMetrics analyzeImage(const DecodedImage& img, const Frame& frame, UINT dpi) {
    PixelMetrics m;
    m.width = img.width;
    m.height = img.height;
    m.totalPixels = static_cast<size_t>(img.width) * static_cast<size_t>(img.height);
    m.minX = img.width;
    m.minY = img.height;

    const double scale = static_cast<double>(dpi) / 96.0;
    const double padPx = static_cast<double>(layoutPadding) * scale;
    const double capW = static_cast<double>(frame.width) * scale;
    const double capH = static_cast<double>(frame.height) * scale;

    const UINT capLeft = static_cast<UINT>(std::clamp(std::floor(padPx), 0.0, static_cast<double>(img.width)));
    const UINT capRight = static_cast<UINT>(std::clamp(std::ceil(padPx + capW), 0.0, static_cast<double>(img.width)));
    const UINT capTop = static_cast<UINT>(std::clamp(std::floor(padPx), 0.0, static_cast<double>(img.height)));
    const UINT capBottom = static_cast<UINT>(std::clamp(std::ceil(padPx + capH), 0.0, static_cast<double>(img.height)));

    const UINT coreLeft =
        static_cast<UINT>(std::clamp(std::floor(padPx + capW * 0.25), 0.0, static_cast<double>(img.width)));
    const UINT coreRight =
        static_cast<UINT>(std::clamp(std::ceil(padPx + capW * 0.75), 0.0, static_cast<double>(img.width)));
    const UINT coreTop =
        static_cast<UINT>(std::clamp(std::floor(padPx + capH * 0.30), 0.0, static_cast<double>(img.height)));
    const UINT coreBottom =
        static_cast<UINT>(std::clamp(std::ceil(padPx + capH * 0.70), 0.0, static_cast<double>(img.height)));

    std::array<size_t, 256> lumHist{};
    double interiorLumSum = 0.0;

    for (UINT y = 0; y < img.height; ++y) {
        const size_t rowBase = static_cast<size_t>(y) * static_cast<size_t>(img.width) * 4u;
        for (UINT x = 0; x < img.width; ++x) {
            const size_t idx = rowBase + static_cast<size_t>(x) * 4u;
            const BYTE b = img.pixels[idx + 0];
            const BYTE g = img.pixels[idx + 1];
            const BYTE r = img.pixels[idx + 2];
            const BYTE a = img.pixels[idx + 3];

            if (a > 0) {
                ++m.nonTransparentPixels;
                m.hasBounds = true;
                m.minX = std::min(m.minX, x);
                m.maxX = std::max(m.maxX, x);
                m.minY = std::min(m.minY, y);
                m.maxY = std::max(m.maxY, y);
                if (r > 0 || g > 0 || b > 0) {
                    ++m.nonZeroRgbPixels;
                }
            }

            if (x >= coreLeft && x < coreRight && y >= coreTop && y < coreBottom) {
                ++m.capsuleCoreTotal;
                if (a >= 128) ++m.capsuleCoreAlpha;
            }

            if (x >= capLeft && x < capRight && y >= capTop && y < capBottom) {
                ++m.capsuleInteriorTotal;
                if (a >= 128) {
                    ++m.capsuleOpaqueInterior;
                    const double lum = unpremultipliedLuminance(b, g, r, a);
                    interiorLumSum += lum;
                    const size_t bin = static_cast<size_t>(std::clamp(std::lround(lum), 0l, 255l));
                    ++lumHist[bin];
                }
            }
        }
    }

    if (m.capsuleOpaqueInterior > 0) {
        m.meanInteriorLuminance = interiorLumSum / static_cast<double>(m.capsuleOpaqueInterior);
        size_t modeBin = 0;
        size_t modeCount = 0;
        for (size_t bin = 0; bin < lumHist.size(); ++bin) {
            if (lumHist[bin] > modeCount) {
                modeCount = lumHist[bin];
                modeBin = bin;
            }
        }
        m.modeBgLuminance = static_cast<double>(modeBin);

        double bgLumSum = 0.0;
        size_t bgCount = 0;
        double fgLumSum = 0.0;
        for (UINT y = capTop; y < capBottom; ++y) {
            const size_t rowBase = static_cast<size_t>(y) * static_cast<size_t>(img.width) * 4u;
            for (UINT x = capLeft; x < capRight; ++x) {
                const size_t idx = rowBase + static_cast<size_t>(x) * 4u;
                const BYTE b = img.pixels[idx + 0];
                const BYTE g = img.pixels[idx + 1];
                const BYTE r = img.pixels[idx + 2];
                const BYTE a = img.pixels[idx + 3];
                if (a < 128) continue;

                const double lum = unpremultipliedLuminance(b, g, r, a);
                const double diff = std::abs(lum - m.modeBgLuminance);
                if (diff <= 16.0) {
                    bgLumSum += lum;
                    ++bgCount;
                }
                if (diff >= 36.0) {
                    ++m.foregroundContrastPixels;
                    fgLumSum += lum;
                }
            }
        }

        m.meanBgLuminance = bgCount > 0 ? bgLumSum / static_cast<double>(bgCount) : m.modeBgLuminance;
        m.meanFgLuminance = m.foregroundContrastPixels > 0 ? fgLumSum / static_cast<double>(m.foregroundContrastPixels)
                                                           : m.meanBgLuminance;
    }

    return m;
}

double computeMeanAbsoluteError(const DecodedImage& a, const DecodedImage& b) {
    expect(a.width == b.width && a.height == b.height && a.pixels.size() == b.pixels.size(),
           "Golden comparison requires matching image dimensions");
    if (a.pixels.empty()) return 0.0;
    uint64_t diffSum = 0;
    for (size_t i = 0; i < a.pixels.size(); ++i) {
        const int d = static_cast<int>(a.pixels[i]) - static_cast<int>(b.pixels[i]);
        diffSum += static_cast<uint64_t>(d < 0 ? -d : d);
    }
    return static_cast<double>(diffSum) / static_cast<double>(a.pixels.size());
}

float roundEvenDip(float value) {
    return std::ceil(value * 0.5f) * 2.f;
}

Frame makeCardFrame(std::shared_ptr<Activity> activity, bool expanded, float compactWidthDip = 260.f) {
    activity->animation = false;
    activity->musicGlow = false;
    activity->timerGlow = false;
    activity->updateGlow = false;
    activity->opacity = 1.f;

    Frame frame;
    frame.activity = std::move(activity);
    frame.layoutPreview = true;
    frame.posY = top;
    frame.age = 0.f;
    frame.rippleAge = 2.f;
    if (expanded) {
        frame.width = ActivityLayout::width;
        frame.height = roundEvenDip(ActivityLayout::expandedHeight(*frame.activity));
        frame.radius = apple_hig::expandedRadiusForHeight(frame.height, frame.activity->radius);
    } else {
        frame.width = compactWidthDip;
        frame.height = 42.f;
        frame.radius = 21.f;
    }
    return frame;
}

std::shared_ptr<Activity> makeQuotaActivity() {
    auto a = std::make_shared<Activity>();
    a->card = Card::quota;
    a->title = L"AI 额度 / Quota";
    a->value = L"78% left";
    a->quotaRows = {
        QuotaRow{L"claude", L"Claude Pro", L"ok", L"剩余 78%", 78.f, 64.f, 78.f},
        QuotaRow{L"codex", L"OpenAI Codex", L"ok", L"剩余 52%", 52.f, 41.f, 52.f},
        QuotaRow{L"gemini", L"Gemini Ultra", L"ok", L"剩余 91%", 91.f, 88.f, 91.f},
    };
    return a;
}

std::shared_ptr<Activity> makeInboxActivity() {
    auto a = std::make_shared<Activity>();
    a->card = Card::inbox;
    a->title = L"通知收件箱 · Inbox";
    a->detail = L"3 unread · 3 条未读";
    a->unreadNotificationCount = 3;
    a->inboxRows = {
        InboxRow{L"in1", L"GitHub", L"PR #215 Checks Passed", L"全部 CI 用例通过 · Ready to merge", L"12:04", L"gh",
                 true},
        InboxRow{L"in2", L"日历 Calendar", L"架构评审 Architecture Review", L"会议将在 10 分钟后开始", L"11:50", L"cal",
                 true},
        InboxRow{L"in3", L"Mail", L"Build Summary", L"Release 5.6.3 artifacts signed", L"11:20", L"mail", false},
    };
    return a;
}

std::shared_ptr<Activity> makeClipboardActivity() {
    auto a = std::make_shared<Activity>();
    a->card = Card::clipboard;
    a->title = L"剪贴板 · Clipboard";
    a->detail = L"12 items · 12 条历史";
    a->clipboardTotalCount = 12;
    a->clipboardPinnedCount = 2;
    a->clipboardStatus = L"12 条";
    a->clipboardHotkey = L"Ctrl+Shift+V";
    a->clipboardRows = {
        ClipboardRow{L"cb1", L"cmake --build build --config Release · 灵动岛构建命令", L"PIN", L"刚刚",
                     L"WindowsTerminal", L"cmake build", ClipboardKind::text, true, true},
        ClipboardRow{L"cb2", L"https://github.com/Heiamer/DotIsle/pulls", L"URL", L"2m", L"Edge", L"github dotisle",
                     ClipboardKind::text, false, true},
        ClipboardRow{L"cb3", L"Direct2D WARP 黄金像素回归测试夹具", L"TXT", L"5m", L"VSCode", L"warp golden",
                     ClipboardKind::text, false, true},
    };
    return a;
}

std::shared_ptr<Activity> makeShelfActivity() {
    auto a = std::make_shared<Activity>();
    a->card = Card::shelf;
    a->title = L"文件暂存台 · File Shelf";
    a->detail = L"3 files staged · 3 项已暂存";
    a->shelfMode = L"copy";
    a->shelfMaxItems = 20;
    a->shelfStatus = L"就绪 Ready";
    a->shelfRows = {
        ShelfRow{L"sh1", L"C:\\Temp\\design_spec_v2.pdf", L"设计规范_v2.pdf", L"2.4 MB", 1, false, false},
        ShelfRow{L"sh2", L"C:\\Temp\\warp_golden_assets", L"WARP_Assets", L"14 files", 14, true, false},
        ShelfRow{L"sh3", L"C:\\Temp\\release_notes.md", L"ReleaseNotes_中文.md", L"18 KB", 1, false, false},
    };
    return a;
}

std::shared_ptr<Activity> makeAiSessionActivity() {
    auto a = std::make_shared<Activity>();
    a->card = Card::aiSession;
    a->title = L"AI 编码会话 · Sessions";
    a->value = L"2 active";
    a->aiSessionActiveCount = 2;
    a->aiSessionApprovalCount = 1;
    a->aiSessionUnreadCount = 1;
    a->aiSessionStatus = L"awaiting_approval";
    a->aiSessionTokenBadge = L"42k tok";
    a->aiSessionQuotaBadge = L"76%";
    a->aiSessionRows = {
        AiSessionRow{L"ai1",
                     L"Claude Code",
                     L"anthropic",
                     L"claude-sonnet-4",
                     L"DotIsle",
                     L"WARP 回归扩展",
                     L"等待审批",
                     L"awaiting_approval",
                     L"03:18",
                     L"28k tok",
                     L"76%",
                     L"Run ctest --output-on-failure?",
                     L"ctest -C Release",
                     L"C:\\src\\DotIsle",
                     0.72f,
                     76.f,
                     true,
                     true,
                     true,
                     4096u,
                     0ull,
                     L"appr-1"},
        AiSessionRow{L"ai2",     L"Codex CLI",
                     L"openai",  L"gpt-5-codex",
                     L"DotIsle", L"Lint & Format Check",
                     L"Running", L"running",
                     L"01:05",   L"14k tok",
                     L"68%",     L"",
                     L"",        L"C:\\src\\DotIsle",
                     0.45f,      68.f,
                     false,      false,
                     true,       4097u,
                     0ull,       L""},
    };
    return a;
}

std::shared_ptr<Activity> makeImActivity() {
    auto a = std::make_shared<Activity>();
    a->card = Card::im;
    a->title = L"IM 消息聚合 · Messages";
    a->value = L"4 未读";
    a->imTotalUnread = 4;
    a->imConversationCount = 3;
    a->imSummary = L"微信 / Discord / 飞书";
    a->imRows = {
        ImConversationRow{L"im1", L"wechat", L"微信", L"研发群 Dev Team", L"WARP 卡片回归已合入，请验证 DPI", L"12:01",
                          2, false},
        ImConversationRow{L"im2", L"discord", L"Discord", L"#dotisle-ci", L"Windows ASan job passed 100%", L"11:56", 1,
                          false},
        ImConversationRow{L"im3", L"feishu", L"飞书", L"产品评审", L"高对比度与浅色主题验收清单", L"11:42", 1, false},
    };
    return a;
}

std::shared_ptr<Activity> makeExtensionActivity() {
    auto a = std::make_shared<Activity>();
    a->card = Card::extension;
    a->id = L"plugin:ci-monitor";
    a->title = L"构建监控 · CI Monitor";
    a->detail = L"Windows MSVC x64 + ASan";
    a->value = L"72%";
    a->displayIcon = L"rocket_launch";
    a->displayLink = L"https://github.com/Heiamer/DotIsle/actions";
    a->displayProgress = 0.72f;
    a->displayIndeterminate = false;
    a->extensionFeedback = L"上次同步 10s 前 · Synced";
    a->blocks = {
        ExtensionBlock{L"text", L"cpp-build-test (Release)", L"阶段", 0.f},
        ExtensionBlock{L"progress", L"ctest 24/33", L"进度 Progress", 0.72f},
    };
    a->buttons = {
        ExtensionButton{L"open", L"查看日志 Logs", true},
        ExtensionButton{L"retry", L"重新运行 Retry", true},
    };
    return a;
}

std::shared_ptr<Activity> makeTodoActivity() {
    auto a = std::make_shared<Activity>();
    a->card = Card::todo;
    a->title = L"待办清单 · Todo";
    a->detail = L"2/5 done · 已完成 2 项";
    a->todoDoneCount = 2;
    a->todoTotalCount = 5;
    a->todoRows = {
        TodoRow{L"td1", L"验证 9 张非音乐卡片 WARP 像素基线", L"14:00"},
        TodoRow{L"td2", L"Review bilingual DirectWrite metrics", L"15:30"},
        TodoRow{L"td3", L"确认 MSVC ASan 零句柄泄漏", L"17:00"},
    };
    return a;
}

std::shared_ptr<Activity> makeClockActivity() {
    auto a = std::make_shared<Activity>();
    a->card = Card::clock;
    a->title = L"常驻时钟 · Clock";
    a->residentPage = 0;
    a->residentClock = L"12:05";
    a->residentDate = L"12月20日 周日 · Sun";
    a->residentCpu = 24;
    a->residentMem = 58;
    a->residentGpu = 16;
    a->residentHostBattery = 86;
    a->residentHostCharging = true;
    a->updateAvailable = true;
    return a;
}

struct CardCase {
    std::string name;
    Frame frame;
};

std::vector<CardCase> buildAllCardCases() {
    std::vector<CardCase> cases;
    cases.reserve(18);
    cases.push_back({"quota_expanded", makeCardFrame(makeQuotaActivity(), true)});
    cases.push_back({"quota_compact", makeCardFrame(makeQuotaActivity(), false, 288.f)});
    cases.push_back({"inbox_expanded", makeCardFrame(makeInboxActivity(), true)});
    cases.push_back({"inbox_compact", makeCardFrame(makeInboxActivity(), false)});
    cases.push_back({"clipboard_expanded", makeCardFrame(makeClipboardActivity(), true)});
    cases.push_back({"clipboard_compact", makeCardFrame(makeClipboardActivity(), false)});
    cases.push_back({"shelf_expanded", makeCardFrame(makeShelfActivity(), true)});
    cases.push_back({"shelf_compact", makeCardFrame(makeShelfActivity(), false)});
    cases.push_back({"ai_session_expanded", makeCardFrame(makeAiSessionActivity(), true)});
    cases.push_back({"ai_session_compact", makeCardFrame(makeAiSessionActivity(), false)});
    cases.push_back({"im_expanded", makeCardFrame(makeImActivity(), true)});
    cases.push_back({"im_compact", makeCardFrame(makeImActivity(), false)});
    cases.push_back({"extension_expanded", makeCardFrame(makeExtensionActivity(), true)});
    cases.push_back({"extension_compact", makeCardFrame(makeExtensionActivity(), false)});
    cases.push_back({"todo_expanded", makeCardFrame(makeTodoActivity(), true)});
    cases.push_back({"todo_compact", makeCardFrame(makeTodoActivity(), false)});
    cases.push_back({"clock_expanded", makeCardFrame(makeClockActivity(), true)});
    cases.push_back({"clock_compact", makeCardFrame(makeClockActivity(), false)});
    return cases;
}

Frame cloneFrameWithTheme(const Frame& base, const std::wstring& material, bool highContrast, uint32_t hcEpoch) {
    auto act = std::make_shared<Activity>(*base.activity);
    act->islandMaterial = material;
    act->popupMaterial = material;
    act->classicMaterial = material;

    Frame out = base;
    out.activity = std::move(act);
    out.highContrast = highContrast;
    out.highContrastEpoch = hcEpoch;
    return out;
}

Frame makeTaskbarThemeFrame(std::shared_ptr<Activity> baseActivity, bool lightTheme) {
    auto act = std::make_shared<Activity>(*baseActivity);
    act->animation = false;
    act->musicGlow = false;
    act->timerGlow = false;
    act->updateGlow = false;
    act->opacity = 1.f;
    act->taskbar.enabled = true;
    act->taskbar.transparent = false;
    act->islandMaterial = lightTheme ? L"LightField" : L"SmokedCrystal";

    constexpr float stripW = 340.f;
    constexpr float stripH = 42.f;

    Frame frame;
    frame.activity = std::move(act);
    frame.layoutPreview = true;
    frame.taskbar = true;
    frame.taskbarLight = lightTheme;
    frame.width = stripW;
    frame.height = stripH;
    frame.radius = 6.f;
    frame.posY = top;
    frame.taskbarCapsule = Box{(canvasWidth - stripW) * 0.5f, top, stripW, stripH};
    frame.age = 0.f;
    frame.rippleAge = 2.f;
    frame.highContrast = false;
    frame.highContrastEpoch = 3u;
    return frame;
}

void assertCommonPixelInvariants(const std::string& label, const DecodedImage& img, const PixelMetrics& m,
                                 const Frame& frame, UINT dpi) {
    const UINT expectedW100 = static_cast<UINT>(std::ceil(frame.width + 2.f * layoutPadding));
    const UINT expectedH100 = static_cast<UINT>(std::ceil(frame.height + 2.f * layoutPadding));
    const double scale = static_cast<double>(dpi) / 96.0;
    const UINT expectedW = static_cast<UINT>(std::ceil(static_cast<double>(expectedW100) * scale));
    const UINT expectedH = static_cast<UINT>(std::ceil(static_cast<double>(expectedH100) * scale));

    expect(img.width == expectedW && img.height == expectedH,
           label + ": physical size mismatch at DPI " + std::to_string(dpi) + " (got " + std::to_string(img.width) +
               "x" + std::to_string(img.height) + ", expected " + std::to_string(expectedW) + "x" +
               std::to_string(expectedH) + ")");

    if (dpi == 144u) {
        expect(img.width * 2u == expectedW100 * 3u && img.height * 2u == expectedH100 * 3u,
               label + ": 150% DPI dimensions must strictly scale 1.5x");
    } else if (dpi == 192u) {
        expect(img.width == expectedW100 * 2u && img.height == expectedH100 * 2u,
               label + ": 200% DPI dimensions must strictly scale 2.0x");
    }

    expect(m.hasBounds, label + ": rendered image must have non-transparent bounds");
    expect(m.nonTransparentRatio() >= 0.25 && m.nonTransparentRatio() <= 0.95,
           label + ": non-transparent pixel ratio out of [0.25, 0.95] range at DPI " + std::to_string(dpi));
    expect(m.nonZeroRgbRatio() >= 0.01 && m.nonZeroRgbPixels >= 200u,
           label + ": non-zero RGB pixel ratio must be >= 0.01 (>=200px) at DPI " + std::to_string(dpi));
    expect(m.capsuleCoreAlphaRatio() >= 0.85,
           label + ": capsule core alpha coverage must be >= 0.85 at DPI " + std::to_string(dpi));
    expect(m.foregroundContrastRatio() >= 0.005,
           label + ": relative foreground contrast ratio must be >= 0.005 at DPI " + std::to_string(dpi));
    expect(m.fgBgLuminanceDelta() >= 35.0,
           label + ": foreground/background luminance delta must be >= 35.0 at DPI " + std::to_string(dpi));
}

void runDpiAndRoundTripMatrix(const std::vector<CardCase>& cases, const WindowClassGuard& wc) {
    constexpr std::array<UINT, 3> kDpis{96u, 144u, 192u};

    // Declare ScopedHwnd before Renderer so Renderer releases DirectComposition targets before DestroyWindow on unwind.
    ScopedHwnd window;
    Renderer renderer;

    const auto resumeOnFreshWindow = [&](UINT dpi) {
        if (renderer.active()) {
            renderer.SuspendRenderer();
        }
        window.reset();
        drainThreadMessages();
        window.recreate(wc);
        renderer.ResumeRenderer(window.hwnd, dpi);
    };

    std::vector<DecodedImage> golden100(cases.size());
    std::vector<PixelMetrics> metrics100(cases.size());

    for (UINT dpi : kDpis) {
        resumeOnFreshWindow(dpi);
        expect(renderer.active(), "ResumeRenderer must activate resources at DPI " + std::to_string(dpi));

        for (size_t i = 0; i < cases.size(); ++i) {
            const auto& tc = cases[i];
            (void)renderer.draw(tc.frame);
            DecodedImage img = decodeBase64Png(renderer.preview(tc.frame, std::nullopt));
            const PixelMetrics m = analyzeImage(img, tc.frame, dpi);

            std::cout << "[METRIC] " << tc.name << " dpi=" << dpi << " size=" << m.width << "x" << m.height
                      << " alphaRatio=" << std::fixed << std::setprecision(4) << m.nonTransparentRatio()
                      << " coreAlpha=" << m.capsuleCoreAlphaRatio() << " fgContrast=" << m.foregroundContrastRatio()
                      << " bgLum=" << std::setprecision(1) << m.meanBgLuminance << " fgLum=" << m.meanFgLuminance
                      << "\n";

            assertCommonPixelInvariants(tc.name, img, m, tc.frame, dpi);

            if (dpi == 96u) {
                golden100[i] = std::move(img);
                metrics100[i] = m;
            } else {
                expect(std::abs(m.nonTransparentRatio() - metrics100[i].nonTransparentRatio()) <= 0.12,
                       tc.name + ": non-transparent ratio drifted excessively across DPI " + std::to_string(dpi));
            }
        }
    }

    // Suspend -> Resume(144) -> Reset -> Resume(96) round-trip MAE regression across all 18 states.
    renderer.SuspendRenderer();
    expect(!renderer.active(), "SuspendRenderer must deactivate resources before round-trip");
    resumeOnFreshWindow(144u);
    expect(renderer.active(), "ResumeRenderer(144) after SuspendRenderer failed");
    (void)renderer.draw(cases.front().frame);

    renderer.ResetRenderer();
    expect(!renderer.active(), "ResetRenderer must release device and resources");
    resumeOnFreshWindow(96u);
    expect(renderer.active(), "ResumeRenderer(96) after ResetRenderer failed");

    const auto absDiffU = [](UINT a, UINT b) -> UINT { return a > b ? a - b : b - a; };
    for (size_t i = 0; i < cases.size(); ++i) {
        const auto& tc = cases[i];
        (void)renderer.draw(tc.frame);
        const DecodedImage final100 = decodeBase64Png(renderer.preview(tc.frame, std::nullopt));
        const PixelMetrics finalMetrics = analyzeImage(final100, tc.frame, 96u);

        expect(final100.width == golden100[i].width && final100.height == golden100[i].height,
               tc.name + ": final 100% frame dimensions must match initial 100% golden baseline");

        const double mae = computeMeanAbsoluteError(golden100[i], final100);
        const double alphaDrift = std::abs(finalMetrics.nonTransparentRatio() - metrics100[i].nonTransparentRatio());
        const double fgDrift =
            std::abs(finalMetrics.foregroundContrastRatio() - metrics100[i].foregroundContrastRatio());
        const UINT maxBoundDiff = std::max(
            {absDiffU(finalMetrics.minX, metrics100[i].minX), absDiffU(finalMetrics.maxX, metrics100[i].maxX),
             absDiffU(finalMetrics.minY, metrics100[i].minY), absDiffU(finalMetrics.maxY, metrics100[i].maxY)});

        std::cout << "[METRIC] " << tc.name << " roundtrip mae=" << std::fixed << std::setprecision(4) << mae
                  << " alphaDrift=" << alphaDrift << " fgDrift=" << fgDrift << " maxBoundDiff=" << maxBoundDiff
                  << "px\n";

        expect(mae <= 1.5, tc.name + ": round-trip 100% frame diverged from golden baseline (MAE > 1.5)");
        expect(alphaDrift <= 0.005, tc.name + ": round-trip 100% alpha coverage drifted from golden baseline");
        expect(fgDrift <= 0.005, tc.name + ": round-trip 100% foreground contrast ratio drifted from golden baseline");
        expect(maxBoundDiff <= 2u, tc.name + ": round-trip 100% capsule bounds drifted by > 2px");
    }

    renderer.SuspendRenderer();
    window.reset();
    drainThreadMessages();
}

void runThemeAndHighContrastMatrix(const std::vector<CardCase>& cases, const WindowClassGuard& wc) {
    // Declare ScopedHwnd before Renderer so Renderer releases DirectComposition targets before DestroyWindow on unwind.
    ScopedHwnd window(wc);
    Renderer renderer;
    renderer.ResumeRenderer(window.hwnd, 96u);
    expect(renderer.active(), "Theme matrix: ResumeRenderer(96) must activate resources");

    // 1. Expanded cards: SmokedCrystal (dark), LightField, and High Contrast (highContrast = true).
    for (const auto& tc : cases) {
        if (tc.name.find("_expanded") == std::string::npos) continue;

        const Frame darkFrame = cloneFrameWithTheme(tc.frame, L"SmokedCrystal", false, 1u);
        const Frame lightMatFrame = cloneFrameWithTheme(tc.frame, L"LightField", false, 1u);
        const Frame hcFrame = cloneFrameWithTheme(tc.frame, L"SmokedCrystal", true, 2u);

        (void)renderer.draw(darkFrame);
        const DecodedImage darkImg = decodeBase64Png(renderer.preview(darkFrame, std::nullopt));
        const PixelMetrics darkMetrics = analyzeImage(darkImg, darkFrame, 96u);
        assertCommonPixelInvariants(tc.name + "[SmokedCrystal]", darkImg, darkMetrics, darkFrame, 96u);

        (void)renderer.draw(lightMatFrame);
        const DecodedImage lightMatImg = decodeBase64Png(renderer.preview(lightMatFrame, std::nullopt));
        const PixelMetrics lightMatMetrics = analyzeImage(lightMatImg, lightMatFrame, 96u);
        assertCommonPixelInvariants(tc.name + "[LightField]", lightMatImg, lightMatMetrics, lightMatFrame, 96u);

        (void)renderer.draw(hcFrame);
        const DecodedImage hcImg = decodeBase64Png(renderer.preview(hcFrame, std::nullopt));
        const PixelMetrics hcMetrics = analyzeImage(hcImg, hcFrame, 96u);
        assertCommonPixelInvariants(tc.name + "[HighContrast]", hcImg, hcMetrics, hcFrame, 96u);

        const double hcVsDarkMae = computeMeanAbsoluteError(darkImg, hcImg);
        std::cout << "[METRIC] " << tc.name << " theme darkBgLum=" << std::fixed << std::setprecision(1)
                  << darkMetrics.meanBgLuminance << " darkFgLum=" << darkMetrics.meanFgLuminance
                  << " hcBgLum=" << hcMetrics.meanBgLuminance << " hcFgLum=" << hcMetrics.meanFgLuminance
                  << " hcVsDarkMae=" << std::setprecision(4) << hcVsDarkMae << "\n";

        expect(hcVsDarkMae >= 0.2,
               tc.name + ": High Contrast frame must show measurable visual separation from SmokedCrystal");
    }

    // 2. Dark vs Light surface luminance separation across all 9 uncovered cards (taskbar pill dark vs light).
    const std::array<std::pair<const char*, std::shared_ptr<Activity>>, 9> themeCards{{
        {"quota", makeQuotaActivity()},
        {"inbox", makeInboxActivity()},
        {"clipboard", makeClipboardActivity()},
        {"shelf", makeShelfActivity()},
        {"ai_session", makeAiSessionActivity()},
        {"im", makeImActivity()},
        {"extension", makeExtensionActivity()},
        {"todo", makeTodoActivity()},
        {"clock", makeClockActivity()},
    }};

    for (const auto& [name, act] : themeCards) {
        const Frame darkStrip = makeTaskbarThemeFrame(act, false);
        const Frame lightStrip = makeTaskbarThemeFrame(act, true);

        (void)renderer.draw(darkStrip);
        const DecodedImage darkImg = decodeBase64Png(renderer.preview(darkStrip, std::nullopt));
        const PixelMetrics darkM = analyzeImage(darkImg, darkStrip, 96u);
        assertCommonPixelInvariants(std::string(name) + "[dark_surface]", darkImg, darkM, darkStrip, 96u);

        (void)renderer.draw(lightStrip);
        const DecodedImage lightImg = decodeBase64Png(renderer.preview(lightStrip, std::nullopt));
        const PixelMetrics lightM = analyzeImage(lightImg, lightStrip, 96u);
        assertCommonPixelInvariants(std::string(name) + "[light_surface]", lightImg, lightM, lightStrip, 96u);

        const double bgLumSeparation = lightM.meanBgLuminance - darkM.meanBgLuminance;
        const double fgLumSeparation = darkM.meanFgLuminance - lightM.meanFgLuminance;
        std::cout << "[METRIC] " << name << " surface darkBgLum=" << std::fixed << std::setprecision(1)
                  << darkM.meanBgLuminance << " lightBgLum=" << lightM.meanBgLuminance << " bgDelta=" << bgLumSeparation
                  << " darkFgLum=" << darkM.meanFgLuminance << " lightFgLum=" << lightM.meanFgLuminance
                  << " fgDelta=" << fgLumSeparation << "\n";

        expect(bgLumSeparation >= 120.0,
               std::string(name) + ": light vs dark surface must have >= 120.0 background luminance separation");
        expect(darkM.meanFgLuminance > darkM.meanBgLuminance + 35.0,
               std::string(name) + ": dark surface foreground must be measurably brighter than dark background");
        expect(lightM.meanFgLuminance + 35.0 < lightM.meanBgLuminance,
               std::string(name) + ": light surface foreground must be measurably darker than light background");
    }

    renderer.SuspendRenderer();
    window.reset();
    drainThreadMessages();
}

void runTests() {
    WindowClassGuard wc(L"DotIsle.Test.D2dWarpCardsTheme");
    const std::vector<CardCase> cases = buildAllCardCases();
    runDpiAndRoundTripMatrix(cases, wc);
    runThemeAndHighContrastMatrix(cases, wc);
}

} // namespace

int main() {
    try {
        ComApartmentGuard com;
        runTests();
        std::cout << "[PASS] d2d_warp_cards_theme_test\n";
        return 0;
    } catch (const std::exception& ex) {
        std::cerr << "[FAIL] d2d_warp_cards_theme_test exception: " << ex.what() << "\n";
        return 1;
    } catch (HRESULT hr) {
        std::cerr << "[FAIL] d2d_warp_cards_theme_test HRESULT: 0x" << std::hex << static_cast<unsigned long>(hr)
                  << std::dec << "\n";
        return 1;
    } catch (...) {
        std::cerr << "[FAIL] d2d_warp_cards_theme_test unknown exception\n";
        return 1;
    }
}
