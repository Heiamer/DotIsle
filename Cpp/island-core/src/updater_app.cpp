// 独立纯 C++23 点屿更新器（DotIsle.Updater.exe）：
// 1:1 仿照老版 Rust update_card.rs + vello_overlay.rs 的顶置悬浮烟熏水晶卡片与纯白光学彗星进度条，
// 负责在主程序退出后执行 SHA-256 校验、解压替换与自动重启新版 LyricIsland.exe。
#include "a11y_policy.h"
#include "uia_focus.h"
#include <windows.h>
#include "i18n.h"
#include <windowsx.h>
#include <winrt/Windows.UI.ViewManagement.h>
#include "text_scale.h"
#include "accessible_palette.h"
#include <bcrypt.h>
#include "updater_security.h"
#include <d2d1.h>
#include <dwrite.h>
#include <shellapi.h>
#include <shellscalingapi.h>
#include <tlhelp32.h>
#include <wincodec.h>
#include <wrl/client.h>
#include "bcrypt_hash.h"
#include "layered_window.h"
#include "tokens60.h"
#include "squircle.h"
#include "utf8_util.h"
#include "updater_ui.h"
#include <algorithm>
#include <array>
#include <atomic>
#include <cmath>
#include <condition_variable>
#include <cstdint>
#include <cwctype>
#include <filesystem>
#include <format>
#include <fstream>
#include <map>
#include <mutex>
#include <set>
#include <sstream>
#include <string>
#include <string_view>
#include <thread>
#include <vector>

namespace {
using island::presentLayered;
using island::sha256File;
using island::utf8ToWide;
using island::wideToUtf8;
using Microsoft::WRL::ComPtr;
namespace fs = std::filesystem;
namespace ui = dotisle::updater_ui;

constexpr float kPi = 3.14159265358979323846f;
constexpr UINT kWmSyncMode = WM_APP + 1;
constexpr UINT kMsgTextScaleChanged = WM_APP + 42;

bool isSystemLightTheme() {
    DWORD val = 1, sz = sizeof(val);
    RegGetValueW(HKEY_CURRENT_USER, L"Software\\Microsoft\\Windows\\CurrentVersion\\Themes\\Personalize",
                 L"AppsUseLightTheme", RRF_RT_REG_DWORD, nullptr, &val, &sz);
    return val != 0;
}

enum class RecoveryAction {
    none = 0,
    retry,
    relaunch,
};

struct UiState {
    std::wstring title;
    std::wstring subtitle;
    std::wstring value;
    float progress = -1.f; // <0 表示不确定往复彗星，0..1 表示确定进度
    bool done = false;
    bool failed = false;
    bool canRetry = true;
    bool relaunching = false;
    ui::ControlId hovered = ui::ControlId::none;
    ui::ControlId pressed = ui::ControlId::none;
    ui::ControlId focused = ui::ControlId::none;
};

struct AppCtx {
    std::mutex mu;
    std::condition_variable cv;
    UiState state;
    RecoveryAction pendingAction = RecoveryAction::none;
    fs::path logPath;
    island::accessible::HighContrastPalette hc{};
    ui::UpdaterLayout layout = ui::computeLayout(false);
    std::atomic<bool> quit{false};
    std::atomic<bool> interactiveDismiss{false};
    std::atomic<bool> textScaleDirty{false};
    bool animationEnabled = true;
    bool reduceMotionEnabled = false;
    island::a11y::TimingConfig timing{};
    ULONGLONG startMs = 0;
    float dpiScale = 1.f;
    float textScale = 1.f;
    float winW = ui::kWinW;
    float winH = ui::kWinH;
    float cardW = ui::kCardW;
    float cardH = ui::kCardHProgress;
    HWND hwnd = nullptr;
    int winX = 0, winY = 0;
    UINT pxW = static_cast<UINT>(ui::kWinW), pxH = static_cast<UINT>(ui::kWinH);
    bool interactiveApplied = false;
    bool trackingMouse = false;
    island::a11y::SurfaceUiaHost uia;
};

island::a11y::ParsedSettings loadUpdaterSettings(const fs::path& targetDir) {
    std::vector<fs::path> candidates;
    if (!targetDir.empty()) {
        if (fs::exists(targetDir / L"Portable.json")) {
            candidates.push_back(targetDir / L"Data" / L"settings.json");
        }
        candidates.push_back(targetDir / L"Data" / L"settings.json");
    }
    wchar_t appData[32768]{};
    const DWORD appDataLen = GetEnvironmentVariableW(L"APPDATA", appData, ARRAYSIZE(appData));
    if (appDataLen > 0 && appDataLen < ARRAYSIZE(appData)) {
        candidates.push_back(fs::path(appData) / L"DotIsle" / L"V3" / L"settings.json");
    }
    for (const auto& path : candidates) {
        std::error_code ec;
        if (!fs::exists(path, ec)) continue;
        std::ifstream ifs(path, std::ios::binary);
        if (!ifs) continue;
        std::string raw((std::istreambuf_iterator<char>(ifs)), {});
        return island::a11y::parseSettingsJson(raw);
    }
    return {};
}

D2D1_RECT_F toD2D(const ui::RectF& r) {
    return D2D1::RectF(r.left, r.top, r.right, r.bottom);
}

BOOL CALLBACK enumMonitorProc(HMONITOR monitor, HDC, LPRECT, LPARAM payload) {
    MONITORINFOEXW info{};
    info.cbSize = sizeof(info);
    if (!GetMonitorInfoW(monitor, &info) || !info.szDevice[0]) return TRUE;
    const RECT area = info.rcWork;
    if (area.right <= area.left || area.bottom <= area.top) return TRUE;
    ui::MonitorCandidate item{};
    item.workLeft = area.left;
    item.workTop = area.top;
    item.workRight = area.right;
    item.workBottom = area.bottom;
    item.device = info.szDevice;
    item.primary = (info.dwFlags & MONITORINFOF_PRIMARY) != 0;
    UINT dpiX = 96, dpiY = 96;
    if (SUCCEEDED(GetDpiForMonitor(monitor, MDT_EFFECTIVE_DPI, &dpiX, &dpiY)) && dpiX >= 96) {
        item.dpi = dpiX;
    }
    DISPLAY_DEVICEW adapter{};
    adapter.cb = sizeof(adapter);
    for (DWORD num = 0; EnumDisplayDevicesW(info.szDevice, num, &adapter, EDD_GET_DEVICE_INTERFACE_NAME); ++num) {
        if ((adapter.StateFlags & DISPLAY_DEVICE_ACTIVE) && adapter.DeviceID[0]) {
            item.id = adapter.DeviceID;
            break;
        }
    }
    const RECT bounds = info.rcMonitor;
    if (item.id.empty()) {
        item.id = std::format(L"{}@{},{}:{}x{}", item.device, bounds.left, bounds.top, bounds.right - bounds.left,
                              bounds.bottom - bounds.top);
    }
    reinterpret_cast<std::vector<ui::MonitorCandidate>*>(payload)->push_back(std::move(item));
    return TRUE;
}

ui::MonitorCandidate resolveTargetMonitor(const std::wstring& requestedDisplayId) {
    std::vector<ui::MonitorCandidate> monitors;
    EnumDisplayMonitors(nullptr, nullptr, enumMonitorProc, reinterpret_cast<LPARAM>(&monitors));
    if (!monitors.empty()) {
        const size_t idx = ui::resolveTargetDisplayIndex(monitors, requestedDisplayId);
        return monitors[idx];
    }
    ui::MonitorCandidate fallback{};
    fallback.workRight = 1920;
    fallback.workBottom = 1080;
    fallback.dpi = 96;
    fallback.primary = true;
    HMONITOR primary = MonitorFromPoint(POINT{0, 0}, MONITOR_DEFAULTTOPRIMARY);
    MONITORINFO info{};
    info.cbSize = sizeof(info);
    if (primary && GetMonitorInfoW(primary, &info)) {
        fallback.workLeft = info.rcWork.left;
        fallback.workTop = info.rcWork.top;
        fallback.workRight = info.rcWork.right;
        fallback.workBottom = info.rcWork.bottom;
        UINT dpiX = 96, dpiY = 96;
        if (SUCCEEDED(GetDpiForMonitor(primary, MDT_EFFECTIVE_DPI, &dpiX, &dpiY)) && dpiX >= 96) {
            fallback.dpi = dpiX;
        }
    }
    return fallback;
}

void syncWindowInteractivity(AppCtx& ctx) {
    if (!ctx.hwnd) return;
    bool wantInteractive = false;
    {
        std::scoped_lock lock(ctx.mu);
        wantInteractive =
            (ctx.state.failed && !ctx.state.relaunching) || ctx.interactiveDismiss.load(std::memory_order_acquire);
    }
    if (wantInteractive == ctx.interactiveApplied) return;
    LONG_PTR exStyle = GetWindowLongPtrW(ctx.hwnd, GWL_EXSTYLE);
    if (wantInteractive) {
        exStyle &= ~(static_cast<LONG_PTR>(WS_EX_TRANSPARENT) | static_cast<LONG_PTR>(WS_EX_NOACTIVATE));
        SetWindowLongPtrW(ctx.hwnd, GWL_EXSTYLE, exStyle);
        SetWindowPos(ctx.hwnd, HWND_TOPMOST, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_FRAMECHANGED | SWP_SHOWWINDOW);
        SetForegroundWindow(ctx.hwnd);
        SetFocus(ctx.hwnd);
    } else {
        exStyle |= (static_cast<LONG_PTR>(WS_EX_TRANSPARENT) | static_cast<LONG_PTR>(WS_EX_NOACTIVATE));
        SetWindowLongPtrW(ctx.hwnd, GWL_EXSTYLE, exStyle);
        SetWindowPos(ctx.hwnd, HWND_TOPMOST, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE | SWP_FRAMECHANGED);
    }
    ctx.interactiveApplied = wantInteractive;
}

void openDiagnosticLog(HWND hwnd, const fs::path& logPath) {
    if (logPath.empty()) return;
    const auto result =
        reinterpret_cast<INT_PTR>(ShellExecuteW(hwnd, L"open", logPath.c_str(), nullptr, nullptr, SW_SHOWNORMAL));
    if (result <= 32) {
        const std::wstring quoted = L"\"" + logPath.wstring() + L"\"";
        ShellExecuteW(hwnd, L"open", L"notepad.exe", quoted.c_str(), nullptr, SW_SHOWNORMAL);
    }
}

void executeUiCommand(AppCtx& ctx, ui::UiCommand cmd) {
    if (cmd == ui::UiCommand::viewLog) {
        fs::path path;
        {
            std::scoped_lock lock(ctx.mu);
            path = ctx.logPath;
        }
        openDiagnosticLog(ctx.hwnd, path);
        return;
    }
    if (cmd == ui::UiCommand::retry) {
        bool accepted = false;
        {
            std::scoped_lock lock(ctx.mu);
            if (ctx.state.failed && ctx.state.canRetry && !ctx.state.relaunching) {
                ctx.pendingAction = RecoveryAction::retry;
                ctx.state.failed = false;
                ctx.state.hovered = ui::ControlId::none;
                ctx.state.pressed = ui::ControlId::none;
                ctx.state.focused = ui::ControlId::none;
                ctx.state.progress = -1.f;
                accepted = true;
            }
        }
        if (accepted) {
            ctx.cv.notify_all();
            syncWindowInteractivity(ctx);
        }
        return;
    }
    if (cmd == ui::UiCommand::relaunch) {
        bool accepted = false;
        {
            std::scoped_lock lock(ctx.mu);
            if (ctx.state.failed && !ctx.state.relaunching) {
                ctx.pendingAction = RecoveryAction::relaunch;
                ctx.state.relaunching = true;
                ctx.state.hovered = ui::ControlId::none;
                ctx.state.pressed = ui::ControlId::none;
                ctx.state.subtitle = L"正在重新启动原版点屿…";
                accepted = true;
            }
        }
        if (accepted) {
            ctx.cv.notify_all();
            syncWindowInteractivity(ctx);
        }
    }
}

LRESULT CALLBACK updaterWndProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam) {
    if (msg == WM_NCCREATE) {
        const auto* cs = reinterpret_cast<const CREATESTRUCTW*>(lParam);
        SetWindowLongPtrW(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(cs->lpCreateParams));
        return TRUE;
    }
    auto* ctx = reinterpret_cast<AppCtx*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
    if (!ctx) return DefWindowProcW(hwnd, msg, wParam, lParam);

    switch (msg) {
    case WM_GETOBJECT: {
        LRESULT uiaRes = 0;
        if (ctx->uia.handleGetObject(hwnd, wParam, lParam, uiaRes)) return uiaRes;
        return DefWindowProcW(hwnd, msg, wParam, lParam);
    }
    case kWmSyncMode:
        syncWindowInteractivity(*ctx);
        return 0;
    case WM_SETCURSOR: {
        bool overControl = false;
        {
            std::scoped_lock lock(ctx->mu);
            overControl = ctx->state.failed && !ctx->state.relaunching && ctx->state.hovered != ui::ControlId::none;
        }
        if (LOWORD(lParam) == HTCLIENT) {
            SetCursor(LoadCursorW(nullptr, overControl ? IDC_HAND : IDC_ARROW));
            return TRUE;
        }
        break;
    }
    case WM_MOUSEMOVE: {
        if (!ctx->trackingMouse) {
            TRACKMOUSEEVENT tme{sizeof(tme), TME_LEAVE, hwnd, 0};
            if (TrackMouseEvent(&tme)) ctx->trackingMouse = true;
        }
        const float dipX = ui::clientPxToDip(GET_X_LPARAM(lParam), ctx->dpiScale);
        const float dipY = ui::clientPxToDip(GET_Y_LPARAM(lParam), ctx->dpiScale);
        std::scoped_lock lock(ctx->mu);
        ctx->state.hovered = ctx->state.relaunching
                                 ? ui::ControlId::none
                                 : ui::hitTestControl(ctx->layout, dipX, dipY, ctx->state.failed, ctx->state.canRetry);
        return 0;
    }
    case WM_MOUSELEAVE: {
        ctx->trackingMouse = false;
        std::scoped_lock lock(ctx->mu);
        ctx->state.hovered = ui::ControlId::none;
        return 0;
    }
    case WM_LBUTTONDOWN: {
        SetFocus(hwnd);
        const float dipX = ui::clientPxToDip(GET_X_LPARAM(lParam), ctx->dpiScale);
        const float dipY = ui::clientPxToDip(GET_Y_LPARAM(lParam), ctx->dpiScale);
        ui::ControlId hit = ui::ControlId::none;
        {
            std::scoped_lock lock(ctx->mu);
            hit = ctx->state.relaunching
                      ? ui::ControlId::none
                      : ui::hitTestControl(ctx->layout, dipX, dipY, ctx->state.failed, ctx->state.canRetry);
            ctx->state.pressed = hit;
            if (hit != ui::ControlId::none) ctx->state.focused = hit;
        }
        if (hit != ui::ControlId::none) SetCapture(hwnd);
        return 0;
    }
    case WM_LBUTTONUP: {
        const float dipX = ui::clientPxToDip(GET_X_LPARAM(lParam), ctx->dpiScale);
        const float dipY = ui::clientPxToDip(GET_Y_LPARAM(lParam), ctx->dpiScale);
        ui::UiCommand cmd = ui::UiCommand::none;
        bool isFailed = false;
        {
            std::scoped_lock lock(ctx->mu);
            isFailed = ctx->state.failed;
            const auto pressed = ctx->state.pressed;
            ctx->state.pressed = ui::ControlId::none;
            if (pressed != ui::ControlId::none && !ctx->state.relaunching) {
                const auto hit = ui::hitTestControl(ctx->layout, dipX, dipY, ctx->state.failed, ctx->state.canRetry);
                if (hit == pressed) {
                    cmd = ui::commandForControl(hit, ctx->state.canRetry);
                }
            }
        }
        if (GetCapture() == hwnd) ReleaseCapture();
        if (cmd != ui::UiCommand::none) {
            executeUiCommand(*ctx, cmd);
        } else if (!isFailed && ctx->interactiveDismiss.load(std::memory_order_acquire)) {
            ctx->quit.store(true, std::memory_order_release);
            ctx->cv.notify_all();
        }
        return 0;
    }
    case WM_CAPTURECHANGED: {
        std::scoped_lock lock(ctx->mu);
        ctx->state.pressed = ui::ControlId::none;
        return 0;
    }
    case WM_KEYDOWN: {
        if (ctx->interactiveDismiss.load(std::memory_order_acquire) && (wParam == VK_ESCAPE || wParam == VK_RETURN)) {
            bool isFailed = false;
            {
                std::scoped_lock lock(ctx->mu);
                isFailed = ctx->state.failed;
            }
            if (!isFailed) {
                ctx->quit.store(true, std::memory_order_release);
                ctx->cv.notify_all();
                return 0;
            }
        }
        ui::KeyCode key = ui::KeyCode::none;
        switch (wParam) {
        case VK_ESCAPE:
            key = ui::KeyCode::escape;
            break;
        case VK_TAB:
            key = ui::KeyCode::tab;
            break;
        case VK_LEFT:
            key = ui::KeyCode::left;
            break;
        case VK_RIGHT:
            key = ui::KeyCode::right;
            break;
        case VK_RETURN:
            key = ui::KeyCode::enter;
            break;
        case VK_SPACE:
            key = ui::KeyCode::space;
            break;
        default:
            break;
        }
        if (key != ui::KeyCode::none) {
            const bool shiftDown = (GetKeyState(VK_SHIFT) & 0x8000) != 0;
            ui::UiCommand cmd = ui::UiCommand::none;
            {
                std::scoped_lock lock(ctx->mu);
                ui::RecoveryUiState rs{
                    ctx->state.failed,  ctx->state.canRetry, ctx->state.relaunching,
                    ctx->state.hovered, ctx->state.pressed,  ctx->state.focused,
                };
                cmd = ui::handleKeyAction(key, shiftDown, rs);
                ctx->state.focused = rs.focused;
            }
            if (cmd != ui::UiCommand::none) executeUiCommand(*ctx, cmd);
            return 0;
        }
        break;
    }
    case WM_DPICHANGED: {
        const UINT newDpi = HIWORD(wParam);
        if (newDpi >= 96) {
            ctx->dpiScale = std::max(1.f, static_cast<float>(newDpi) / 96.f);
        }
        int pxW = static_cast<int>(std::lround(ctx->winW * ctx->dpiScale));
        int pxH = static_cast<int>(std::lround(ctx->winH * ctx->dpiScale));
        int x = ctx->winX, y = ctx->winY;
        if (const auto* suggested = reinterpret_cast<const RECT*>(lParam)) {
            x = suggested->left;
            y = suggested->top;
        }
        island::clampWindowToWorkArea(hwnd, x, y, pxW, pxH, 8);
        ctx->winX = x;
        ctx->winY = y;
        ctx->pxW = static_cast<UINT>(pxW);
        ctx->pxH = static_cast<UINT>(pxH);
        SetWindowPos(hwnd, nullptr, x, y, pxW, pxH, SWP_NOZORDER | SWP_NOACTIVATE);
        ctx->textScaleDirty.store(true, std::memory_order_release);
        return 0;
    }
    case WM_SETTINGCHANGE:
        island::a11y::refreshSystemClientAreaAnimation();
        [[fallthrough]];
    case WM_SYSCOLORCHANGE: {
        auto nextHc = island::accessible::queryHighContrast();
        {
            std::scoped_lock lock(ctx->mu);
            ctx->hc = nextHc;
        }
        ctx->textScaleDirty.store(true, std::memory_order_release);
        return 0;
    }
    case kMsgTextScaleChanged:
        ctx->textScaleDirty.store(true, std::memory_order_release);
        return 0;
    case WM_CLOSE: {
        bool isFailed = false;
        {
            std::scoped_lock lock(ctx->mu);
            isFailed = ctx->state.failed;
        }
        if (isFailed) {
            executeUiCommand(*ctx, ui::UiCommand::relaunch);
            return 0;
        }
        ctx->quit.store(true, std::memory_order_release);
        ctx->cv.notify_all();
        return 0;
    }
    case WM_DESTROY:
        ctx->uia.disconnect();
        return DefWindowProcW(hwnd, msg, wParam, lParam);
    default:
        break;
    }
    return DefWindowProcW(hwnd, msg, wParam, lParam);
}

ComPtr<ID2D1PathGeometry> makeSquircle(ID2D1Factory* d2d, const D2D1_RECT_F& rect, float radius) {
    return dotisle::geometry::createD2DSquircle<ComPtr<ID2D1PathGeometry>>(d2d, rect, radius);
}

float cometTravel(float phase) {
    float u = std::fmod(phase, 2.f);
    if (u < 0.f) u += 2.f;
    float tri = (u <= 1.f) ? u : (2.f - u);
    return 0.5f - 0.5f * std::cos(kPi * tri);
}

void renderFrame(IWICImagingFactory* wic, ID2D1Factory* d2d, IDWriteFactory* dw, AppCtx& ctx,
                 std::vector<uint8_t>& pixels) {
    UiState s;
    island::accessible::HighContrastPalette hc{};
    {
        std::scoped_lock lock(ctx.mu);
        s = ctx.state;
        hc = ctx.hc;
    }
    const auto pal = island::accessible::updaterTokens(hc);
    const float timeMs = static_cast<float>(GetTickCount64() - ctx.startMs);
    const float ts = island::clampTextScale(ctx.textScale);

    const bool light = isSystemLightTheme();
    const auto& tok = dotisle::tokens60::palette(!light);
    const wchar_t* uiFont =
        island::i18n::isEnglish() ? island::i18n::uiFontFamily() : dotisle::tokens60::resolveFontFamily(dw);

    auto makeFmt = [&](float sz, DWRITE_FONT_WEIGHT w, DWRITE_TEXT_ALIGNMENT al = DWRITE_TEXT_ALIGNMENT_LEADING,
                       bool wrap = false) {
        ComPtr<IDWriteTextFormat> f;
        dw->CreateTextFormat(uiFont, nullptr, w, DWRITE_FONT_STYLE_NORMAL, DWRITE_FONT_STRETCH_NORMAL,
                             dotisle::tokens60::clampFontSize(sz) * ts, island::i18n::dwriteLocale(), &f);
        if (f) {
            f->SetTextAlignment(al);
            f->SetWordWrapping(wrap ? DWRITE_WORD_WRAPPING_WRAP : DWRITE_WORD_WRAPPING_NO_WRAP);
        }
        return f;
    };
    auto fLabel = makeFmt(12.f, DWRITE_FONT_WEIGHT_SEMI_BOLD);
    auto fTitle = makeFmt(15.5f, DWRITE_FONT_WEIGHT_BOLD, DWRITE_TEXT_ALIGNMENT_LEADING, true);
    auto fSub = makeFmt(12.f, DWRITE_FONT_WEIGHT_NORMAL, DWRITE_TEXT_ALIGNMENT_LEADING, true);
    auto fRight = makeFmt(12.f, DWRITE_FONT_WEIGHT_SEMI_BOLD, DWRITE_TEXT_ALIGNMENT_TRAILING);
    auto fBtn = makeFmt(12.5f, DWRITE_FONT_WEIGHT_SEMI_BOLD, DWRITE_TEXT_ALIGNMENT_CENTER);
    if (fBtn) fBtn->SetParagraphAlignment(DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
    auto fBtnLead = makeFmt(12.5f, DWRITE_FONT_WEIGHT_SEMI_BOLD, DWRITE_TEXT_ALIGNMENT_LEADING);
    if (fBtnLead) fBtnLead->SetParagraphAlignment(DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
    auto fFoot = makeFmt(11.5f, DWRITE_FONT_WEIGHT_NORMAL);
    auto fFootR = makeFmt(11.5f, DWRITE_FONT_WEIGHT_NORMAL, DWRITE_TEXT_ALIGNMENT_TRAILING);

    auto makeLayout = [&](IDWriteTextFormat* fmt, std::wstring_view text, float maxW, float maxH,
                          DWRITE_TEXT_METRICS& tm) {
        tm = {};
        ComPtr<IDWriteTextLayout> layout;
        if (fmt && !text.empty() &&
            SUCCEEDED(dw->CreateTextLayout(text.data(), static_cast<UINT32>(text.size()), fmt, std::max(1.f, maxW),
                                           std::max(1.f, maxH), &layout))) {
            layout->GetMetrics(&tm);
        }
        return layout;
    };

    const RECT wa = island::currentMonitorWorkArea(ctx.hwnd);
    const float maxWorkW = std::max(320.f, static_cast<float>(wa.right - wa.left) / std::max(1.f, ctx.dpiScale) - 16.f);
    const float maxWorkH = std::max(220.f, static_cast<float>(wa.bottom - wa.top) / std::max(1.f, ctx.dpiScale) - 16.f);
    const float cardW = std::clamp(ui::kCardW * (1.f + (ts - 1.f) * 0.45f), ui::kCardW,
                                   std::max(ui::kCardW, maxWorkW - ui::kCardX * 2.f));
    const float pad = 24.f;
    const float tile = 44.f;
    const float textRelX = pad + tile + 14.f;
    const float rightRelX = cardW - pad;

    const bool en = island::i18n::isEnglish();
    const std::wstring kHdr = island::i18n::tr("updater.header", en ? L"Software Update" : L"软件更新");
    const std::wstring kSvc = island::i18n::tr("updater.service_name", en ? L"DotIsle Updater" : L"点屿更新服务");
    const std::wstring hint =
        s.failed
            ? island::i18n::tr("updater.footer_preserved",
                               en ? L"Original app preserved · Press Esc to relaunch DotIsle"
                                  : L"原程序已保留 · 按 Esc 重启点屿")
            : (s.progress >= 1.f
                   ? (ctx.timing.autoDismiss
                          ? island::i18n::tr("updater.footer_done", en ? L"Done — ready to use" : L"已完成，可继续使用")
                          : island::i18n::tr("updater.footer_done_manual",
                                             en ? L"Done · Press Esc to close" : L"已完成 · 按 Esc 关闭"))
                   : island::i18n::tr("updater.footer_keep_running", en ? L"Keep DotIsle running" : L"请保持点屿运行"));

    DWRITE_TEXT_METRICS mVal{}, mHdr{}, mTitle{}, mSub{}, mFootL{}, mFootR{};
    const float valReserve = (!s.failed && !s.value.empty()) ? (72.f * ts) : 0.f;
    auto lVal = (!s.failed && !s.value.empty())
                    ? makeLayout(fRight.Get(), s.value, std::max(40.f, valReserve), 60.f, mVal)
                    : ComPtr<IDWriteTextLayout>{};
    const float closeReserve = s.failed ? 46.f : 0.f;
    const float hdrW =
        std::max(80.f, rightRelX - textRelX -
                           std::max(closeReserve, (!s.failed && !s.value.empty())
                                                      ? (std::ceil(mVal.widthIncludingTrailingWhitespace) + 12.f)
                                                      : 0.f));
    auto lHdr = makeLayout(fLabel.Get(), kHdr, hdrW, 60.f, mHdr);
    const float titleW =
        std::max(80.f, rightRelX - textRelX - (s.failed ? closeReserve : (s.progress >= 1.f ? 40.f : 0.f)));
    auto lTitle = makeLayout(fTitle.Get(), s.title, titleW, 120.f, mTitle);
    const float subW = std::max(80.f, rightRelX - textRelX);
    auto lSub = makeLayout(fSub.Get(), s.subtitle, subW, 160.f, mSub);
    const float footAvailW = std::max(80.f, (cardW - pad * 2.f) * 0.56f - 6.f);
    auto lFootL = makeLayout(fFoot.Get(), kSvc, footAvailW, 60.f, mFootL);
    auto lFootR = makeLayout(fFootR.Get(), hint, footAvailW, 60.f, mFootR);

    const float hdrH = std::max(17.f, std::ceil(mHdr.height));
    const float titleH = std::max(22.f, std::ceil(mTitle.height));
    const float subH = std::max(20.f, std::ceil(mSub.height));
    const float footH = std::max({20.f, std::ceil(mFootL.height), std::ceil(mFootR.height)});
    const float textBlockBottom = 22.f + hdrH + 2.f + titleH + 6.f + subH;

    auto layout = ui::computeResponsiveLayout(s.failed, ts, cardW, textBlockBottom, footH);
    const float maxAllowedCardH = std::max(ui::kCardHError, maxWorkH - ui::kCardY * 2.f - 4.f);
    if (layout.card.height() > maxAllowedCardH) {
        layout.card.bottom = layout.card.top + maxAllowedCardH;
        layout.winH = maxAllowedCardH + ui::kCardY * 2.f + 4.f;
    }
    {
        std::scoped_lock lock(ctx.mu);
        ctx.layout = layout;
    }

    int nextPxW = static_cast<int>(std::lround(layout.winW * ctx.dpiScale));
    int nextPxH = static_cast<int>(std::lround(layout.winH * ctx.dpiScale));
    int nextX = wa.left + ((wa.right - wa.left) - nextPxW) / 2;
    int nextY = wa.top + static_cast<int>(std::lround(ui::kTopWorkAreaOffsetDip * ctx.dpiScale));
    island::clampWindowToWorkArea(ctx.hwnd, nextX, nextY, nextPxW, nextPxH, 0);
    ctx.winW = static_cast<float>(nextPxW) / std::max(1.f, ctx.dpiScale);
    ctx.winH = static_cast<float>(nextPxH) / std::max(1.f, ctx.dpiScale);
    ctx.cardW = layout.card.width();
    ctx.cardH = layout.card.height();
    ctx.winX = nextX;
    ctx.winY = nextY;
    ctx.pxW = static_cast<UINT>(nextPxW);
    ctx.pxH = static_cast<UINT>(nextPxH);

    ComPtr<IWICBitmap> bmp;
    if (FAILED(wic->CreateBitmap(ctx.pxW, ctx.pxH, GUID_WICPixelFormat32bppPBGRA, WICBitmapCacheOnLoad, &bmp))) return;
    auto props = D2D1::RenderTargetProperties(
        D2D1_RENDER_TARGET_TYPE_SOFTWARE, D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_PREMULTIPLIED),
        96.f * ctx.dpiScale, 96.f * ctx.dpiScale);
    ComPtr<ID2D1RenderTarget> rt;
    if (FAILED(d2d->CreateWicBitmapRenderTarget(bmp.Get(), props, &rt))) return;
    rt->SetAntialiasMode(D2D1_ANTIALIAS_MODE_PER_PRIMITIVE);
    rt->SetTextAntialiasMode(D2D1_TEXT_ANTIALIAS_MODE_GRAYSCALE);

    ComPtr<ID2D1SolidColorBrush> brush;
    rt->CreateSolidColorBrush(D2D1::ColorF(tok.textPrimary, 1.f), &brush);

    rt->BeginDraw();
    rt->Clear(D2D1::ColorF(0, 0.f));

    const D2D1_RECT_F card = toD2D(layout.card);
    auto squircle = makeSquircle(d2d, card, ui::kCardR);

    if (pal.highContrast) {
        if (squircle) {
            brush->SetColor(D2D1::ColorF(pal.cardBg, 1.f));
            rt->FillGeometry(squircle.Get(), brush.Get());
        }
    } else {
        // 外缘柔和投影
        const uint32_t shadowRgb = light ? tok.shadowSurface.rgb : tok.bgCanvas;
        const float shadowBaseAlpha = light ? 0.06f : 0.10f;
        for (int i = 0; i < 4; ++i) {
            float expand = 2.f + i * 3.5f;
            if (auto sh = makeSquircle(d2d,
                                       D2D1::RectF(card.left - expand, card.top - expand * 0.4f + 4.f,
                                                   card.right + expand, card.bottom + expand + 4.f),
                                       ui::kCardR + expand * 0.5f)) {
                brush->SetColor(D2D1::ColorF(shadowRgb, shadowBaseAlpha * (4 - i) / 4.f));
                rt->FillGeometry(sh.Get(), brush.Get());
            }
        }

        // 跟随系统深浅色的 Tokens60 四段垂直渐变底
        {
            ComPtr<ID2D1GradientStopCollection> stops;
            D2D1_GRADIENT_STOP gs[] = {
                {0.00f, D2D1::ColorF(light ? tok.bgSurface : tok.bgCanvas, 0.98f)},
                {0.35f, D2D1::ColorF(light ? tok.bgSurface : tok.bgSidebar, 0.98f)},
                {0.72f, D2D1::ColorF(light ? tok.bgCanvas : tok.bgSurface, 0.98f)},
                {1.00f, D2D1::ColorF(tok.bgInset, 0.98f)},
            };
            if (squircle && SUCCEEDED(rt->CreateGradientStopCollection(gs, ARRAYSIZE(gs), &stops))) {
                ComPtr<ID2D1LinearGradientBrush> grad;
                if (SUCCEEDED(rt->CreateLinearGradientBrush(
                        D2D1::LinearGradientBrushProperties(D2D1::Point2F(0, card.top), D2D1::Point2F(0, card.bottom)),
                        stops.Get(), &grad))) {
                    rt->FillGeometry(squircle.Get(), grad.Get());
                }
            }
        }

        // 顶部 1px 中性细玻璃丝光
        brush->SetColor(D2D1::ColorF(light ? tok.borderSurface.rgb : tok.accentTextOn, light ? 0.10f : 0.24f));
        rt->DrawLine(D2D1::Point2F(card.left + 28.f, card.top + 1.2f),
                     D2D1::Point2F(card.right - 28.f, card.top + 1.2f), brush.Get(), 1.f);
    }

    // 左侧 44x44 圆角 14px 中性玻璃图标座 + 灵动岛胶囊微标
    const float tx = layout.iconTile.left;
    const float ty = layout.iconTile.top;
    brush->SetColor(pal.highContrast ? D2D1::ColorF(pal.tileBg, pal.tileBgAlpha)
                                     : D2D1::ColorF(tok.bgControl, light ? 0.92f : 0.72f));
    rt->FillRoundedRectangle(D2D1::RoundedRect(D2D1::RectF(tx, ty, tx + tile, ty + tile), 14.f, 14.f), brush.Get());
    brush->SetColor(pal.highContrast ? D2D1::ColorF(pal.tileBorder, pal.tileBorderAlpha)
                                     : D2D1::ColorF(tok.borderSurface.rgb, light ? 0.12f : 0.16f));
    rt->DrawRoundedRectangle(
        D2D1::RoundedRect(D2D1::RectF(tx + 0.5f, ty + 0.5f, tx + tile - 0.5f, ty + tile - 0.5f), 13.5f, 13.5f),
        brush.Get(), pal.highContrast ? 1.5f : 1.f);
    brush->SetColor(pal.highContrast ? D2D1::ColorF(pal.tileGlyph, 1.f)
                                     : D2D1::ColorF(light ? tok.accent : tok.textPrimary, 0.96f));
    rt->FillRoundedRectangle(D2D1::RoundedRect(D2D1::RectF(tx + 10.f, ty + 16.f, tx + 34.f, ty + 28.f), 6.f, 6.f),
                             brush.Get());

    if (s.failed) {
        // 错误态警告角标
        const D2D1_POINT_2F dotCenter = D2D1::Point2F(tx + tile - 2.f, ty + 2.f);
        brush->SetColor(D2D1::ColorF(pal.highContrast ? pal.cardBg : tok.bgSurface, 1.f));
        rt->FillEllipse(D2D1::Ellipse(dotCenter, 6.5f, 6.5f), brush.Get());
        brush->SetColor(D2D1::ColorF(pal.highContrast ? hc.highlightBg : tok.semCritical, 1.f));
        rt->FillEllipse(D2D1::Ellipse(dotCenter, 4.5f, 4.5f), brush.Get());

        // 右上角关闭按钮（关闭即重启原版点屿）
        const D2D1_RECT_F closeRc = toD2D(layout.closeBtn);
        const float ccx = (closeRc.left + closeRc.right) * 0.5f;
        const float ccy = (closeRc.top + closeRc.bottom) * 0.5f;
        const float cr = layout.closeBtn.width() * 0.5f;
        const bool closeHot = s.hovered == ui::ControlId::close || s.pressed == ui::ControlId::close;
        if (pal.highContrast) {
            brush->SetColor(D2D1::ColorF(closeHot ? hc.highlightBg : hc.buttonBg, 1.f));
            rt->FillEllipse(D2D1::Ellipse(D2D1::Point2F(ccx, ccy), cr, cr), brush.Get());
            brush->SetColor(D2D1::ColorF(hc.border, 1.f));
            rt->DrawEllipse(D2D1::Ellipse(D2D1::Point2F(ccx, ccy), cr, cr), brush.Get(), 1.5f);
        } else if (s.pressed == ui::ControlId::close) {
            brush->SetColor(D2D1::ColorF(tok.bgRowHover.rgb, 0.22f));
            rt->FillEllipse(D2D1::Ellipse(D2D1::Point2F(ccx, ccy), cr, cr), brush.Get());
        } else if (s.hovered == ui::ControlId::close) {
            brush->SetColor(D2D1::ColorF(tok.bgRowHover.rgb, 0.12f));
            rt->FillEllipse(D2D1::Ellipse(D2D1::Point2F(ccx, ccy), cr, cr), brush.Get());
        }
        if (s.focused == ui::ControlId::close) {
            brush->SetColor(
                D2D1::ColorF(pal.highContrast ? hc.highlightBg : tok.accent, pal.highContrast ? 1.f : 0.85f));
            rt->DrawEllipse(D2D1::Ellipse(D2D1::Point2F(ccx, ccy), cr + 2.f, cr + 2.f), brush.Get(), 1.5f);
        }
        brush->SetColor(D2D1::ColorF(pal.highContrast
                                         ? (closeHot ? hc.highlightText : hc.buttonText)
                                         : (s.hovered == ui::ControlId::close ? tok.textPrimary : tok.textSecondary),
                                     pal.highContrast ? 1.f : 0.95f));
        rt->DrawLine(D2D1::Point2F(ccx - 4.5f, ccy - 4.5f), D2D1::Point2F(ccx + 4.5f, ccy + 4.5f), brush.Get(), 1.5f);
        rt->DrawLine(D2D1::Point2F(ccx + 4.5f, ccy - 4.5f), D2D1::Point2F(ccx - 4.5f, ccy + 4.5f), brush.Get(), 1.5f);
    }

    // 两级标题与副标题（使用 DirectWrite 实测指标动态排版）
    const float textX = card.left + textRelX;
    const float rightEdge = card.right - pad;
    if (lHdr) {
        brush->SetColor(pal.highContrast ? D2D1::ColorF(pal.muted, pal.mutedAlpha)
                                         : D2D1::ColorF(tok.textSecondary, 0.95f));
        rt->DrawTextLayout(D2D1::Point2F(textX, ty + 1.f), lHdr.Get(), brush.Get());
    }
    if (lTitle) {
        brush->SetColor(pal.highContrast ? D2D1::ColorF(s.failed ? pal.titleError : pal.title, 1.f)
                                         : D2D1::ColorF(s.failed ? tok.semCritical : tok.textPrimary, 0.98f));
        rt->DrawTextLayout(D2D1::Point2F(textX, ty + hdrH + 2.f), lTitle.Get(), brush.Get());
    }
    if (lSub) {
        brush->SetColor(pal.highContrast ? D2D1::ColorF(pal.muted, pal.mutedAlpha)
                                         : D2D1::ColorF(tok.textSecondary, 0.92f));
        rt->DrawTextLayout(D2D1::Point2F(textX, ty + hdrH + 2.f + titleH + 6.f), lSub.Get(), brush.Get());
    }
    if (lVal) {
        brush->SetColor(pal.highContrast ? D2D1::ColorF(pal.title, 1.f) : D2D1::ColorF(tok.textPrimary, 0.96f));
        const float valW = std::max(40.f, valReserve);
        rt->DrawTextLayout(D2D1::Point2F(rightEdge - valW, ty + 2.f), lVal.Get(), brush.Get());
    }
    if (!s.failed && s.progress >= 1.f) {
        float cx = rightEdge - 14.f, cy = ty + tile * 0.5f;
        brush->SetColor(pal.highContrast ? D2D1::ColorF(pal.tileBg, 1.f) : D2D1::ColorF(tok.semHealth, 0.16f));
        rt->FillEllipse(D2D1::Ellipse(D2D1::Point2F(cx, cy), 14.f, 14.f), brush.Get());
        brush->SetColor(pal.highContrast ? D2D1::ColorF(pal.success, 1.f) : D2D1::ColorF(tok.semHealth, 0.98f));
        rt->DrawLine(D2D1::Point2F(cx - 5.f, cy), D2D1::Point2F(cx - 1.f, cy + 4.f), brush.Get(), 2.2f);
        rt->DrawLine(D2D1::Point2F(cx - 1.f, cy + 4.f), D2D1::Point2F(cx + 6.f, cy - 4.f), brush.Get(), 2.2f);
    }

    const float barX = card.left + pad;
    if (s.failed) {
        auto drawFocusRing = [&](const ui::RectF& r) {
            const float radius = r.height() * 0.5f + 2.5f;
            brush->SetColor(
                D2D1::ColorF(pal.highContrast ? hc.highlightBg : tok.accent, pal.highContrast ? 1.f : 0.85f));
            rt->DrawRoundedRectangle(
                D2D1::RoundedRect(D2D1::RectF(r.left - 2.5f, r.top - 2.5f, r.right + 2.5f, r.bottom + 2.5f), radius,
                                  radius),
                brush.Get(), pal.highContrast ? 2.f : 1.5f);
        };

        // 1. 重试安装（主按钮；SHA-256 / 签名校验失败时禁用）
        {
            const auto& r = layout.retryBtn;
            const float radius = r.height() * 0.5f;
            if (s.canRetry) {
                const uint32_t primaryBase = light ? tok.accent : tok.textPrimary;
                const uint32_t primaryInk = light ? tok.accentTextOn : tok.bgCanvas;
                const uint32_t bg =
                    pal.highContrast                      ? hc.highlightBg
                    : (s.pressed == ui::ControlId::retry) ? dotisle::tokens60::mixRgb(primaryBase, tok.bgCanvas, 0.18f)
                    : (s.hovered == ui::ControlId::retry) ? dotisle::tokens60::mixRgb(primaryBase, tok.bgCanvas, 0.08f)
                                                          : primaryBase;
                brush->SetColor(D2D1::ColorF(bg, pal.highContrast ? 1.f : 0.98f));
                rt->FillRoundedRectangle(D2D1::RoundedRect(toD2D(r), radius, radius), brush.Get());
                if (pal.highContrast) {
                    brush->SetColor(D2D1::ColorF(hc.border, 1.f));
                    rt->DrawRoundedRectangle(D2D1::RoundedRect(toD2D(r), radius, radius), brush.Get(), 1.5f);
                }
                if (s.focused == ui::ControlId::retry) drawFocusRing(r);
                if (fBtn) {
                    brush->SetColor(D2D1::ColorF(pal.highContrast ? hc.highlightText : primaryInk, 1.f));
                    static constexpr std::wstring_view kRetry = L"重试安装";
                    rt->DrawText(kRetry.data(), static_cast<UINT32>(kRetry.size()), fBtn.Get(), toD2D(r), brush.Get());
                }
            } else {
                brush->SetColor(
                    D2D1::ColorF(pal.highContrast ? hc.buttonBg : tok.bgControl, pal.highContrast ? 1.f : 0.25f));
                rt->FillRoundedRectangle(D2D1::RoundedRect(toD2D(r), radius, radius), brush.Get());
                brush->SetColor(
                    D2D1::ColorF(pal.highContrast ? hc.border : tok.borderSurface.rgb, pal.highContrast ? 1.f : 0.20f));
                rt->DrawRoundedRectangle(D2D1::RoundedRect(toD2D(r), radius, radius), brush.Get(), 1.f);
                if (fBtn) {
                    brush->SetColor(D2D1::ColorF(pal.highContrast ? hc.disabledText : tok.textTertiary,
                                                 pal.highContrast ? 1.f : 0.90f));
                    static constexpr std::wstring_view kRetry = L"重试安装";
                    rt->DrawText(kRetry.data(), static_cast<UINT32>(kRetry.size()), fBtn.Get(), toD2D(r), brush.Get());
                }
            }
        }

        // 2. 重新启动点屿（次按钮）
        {
            const auto& r = layout.relaunchBtn;
            const float radius = r.height() * 0.5f;
            const bool hot = s.pressed == ui::ControlId::relaunch || s.hovered == ui::ControlId::relaunch;
            if (pal.highContrast) {
                brush->SetColor(D2D1::ColorF(hot ? hc.highlightBg : hc.buttonBg, 1.f));
                rt->FillRoundedRectangle(D2D1::RoundedRect(toD2D(r), radius, radius), brush.Get());
                brush->SetColor(D2D1::ColorF(hc.border, 1.f));
                rt->DrawRoundedRectangle(D2D1::RoundedRect(toD2D(r), radius, radius), brush.Get(), 1.5f);
            } else {
                const float bgAlpha = (s.pressed == ui::ControlId::relaunch)   ? 0.26f
                                      : (s.hovered == ui::ControlId::relaunch) ? 0.20f
                                                                               : 0.12f;
                brush->SetColor(D2D1::ColorF(tok.bgRowHover.rgb, bgAlpha));
                rt->FillRoundedRectangle(D2D1::RoundedRect(toD2D(r), radius, radius), brush.Get());
                brush->SetColor(D2D1::ColorF(tok.borderSurface.rgb, 0.28f));
                rt->DrawRoundedRectangle(D2D1::RoundedRect(toD2D(r), radius, radius), brush.Get(), 1.f);
            }
            if (s.focused == ui::ControlId::relaunch) drawFocusRing(r);
            if (fBtn) {
                brush->SetColor(
                    D2D1::ColorF(pal.highContrast ? (hot ? hc.highlightText : hc.buttonText) : tok.textPrimary,
                                 pal.highContrast ? 1.f : 0.98f));
                static constexpr std::wstring_view kRelaunch = L"重新启动点屿";
                rt->DrawText(kRelaunch.data(), static_cast<UINT32>(kRelaunch.size()), fBtn.Get(), toD2D(r),
                             brush.Get());
            }
        }

        // 3. 查看日志（右侧幽灵按钮 + 文档图标）
        {
            const auto& r = layout.viewLogBtn;
            const float radius = r.height() * 0.5f;
            const bool hot = s.hovered == ui::ControlId::viewLog || s.focused == ui::ControlId::viewLog ||
                             s.pressed == ui::ControlId::viewLog;
            if (pal.highContrast) {
                brush->SetColor(D2D1::ColorF(hot ? hc.highlightBg : hc.buttonBg, 1.f));
                rt->FillRoundedRectangle(D2D1::RoundedRect(toD2D(r), radius, radius), brush.Get());
                brush->SetColor(D2D1::ColorF(hc.border, 1.f));
                rt->DrawRoundedRectangle(D2D1::RoundedRect(toD2D(r), radius, radius), brush.Get(), 1.5f);
            } else if (s.pressed == ui::ControlId::viewLog) {
                brush->SetColor(D2D1::ColorF(tok.bgRowHover.rgb, 0.18f));
                rt->FillRoundedRectangle(D2D1::RoundedRect(toD2D(r), radius, radius), brush.Get());
            } else if (s.hovered == ui::ControlId::viewLog) {
                brush->SetColor(D2D1::ColorF(tok.bgRowHover.rgb, 0.10f));
                rt->FillRoundedRectangle(D2D1::RoundedRect(toD2D(r), radius, radius), brush.Get());
            }
            if (s.focused == ui::ControlId::viewLog) drawFocusRing(r);

            brush->SetColor(D2D1::ColorF(pal.highContrast ? (hot ? hc.highlightText : hc.buttonText)
                                                          : (hot ? tok.textPrimary : tok.textSecondary),
                                         pal.highContrast ? 1.f : 0.96f));
            const float ix = r.left + 12.f;
            const float iy = r.top + (r.height() - 14.f) * 0.5f;
            rt->DrawRoundedRectangle(D2D1::RoundedRect(D2D1::RectF(ix, iy, ix + 11.f, iy + 14.f), 2.f, 2.f),
                                     brush.Get(), 1.2f);
            rt->DrawLine(D2D1::Point2F(ix + 2.5f, iy + 5.f), D2D1::Point2F(ix + 8.5f, iy + 5.f), brush.Get(), 1.1f);
            rt->DrawLine(D2D1::Point2F(ix + 2.5f, iy + 8.5f), D2D1::Point2F(ix + 8.5f, iy + 8.5f), brush.Get(), 1.1f);
            rt->DrawLine(D2D1::Point2F(ix + 2.5f, iy + 11.5f), D2D1::Point2F(ix + 6.5f, iy + 11.5f), brush.Get(), 1.1f);
            if (fBtnLead) {
                static constexpr std::wstring_view kViewLog = L"查看日志";
                rt->DrawText(kViewLog.data(), static_cast<UINT32>(kViewLog.size()), fBtnLead.Get(),
                             D2D1::RectF(ix + 16.f, r.top, r.right - 4.f, r.bottom), brush.Get());
            }
        }

        // 底部细分隔线
        brush->SetColor(D2D1::ColorF(pal.highContrast ? hc.border : tok.divider.rgb, pal.highContrast ? 1.f : 0.16f));
        rt->DrawLine(D2D1::Point2F(barX, layout.footerDividerY), D2D1::Point2F(rightEdge, layout.footerDividerY),
                     brush.Get(), 1.f);
    } else {
        // 光学彗星进度条（高对比度遵循系统主题，常规模式由 Tokens60 驱动深浅色轨道与光晕）
        const float barY = layout.footerDividerY;
        const float barW = layout.card.width() - pad * 2.f;
        const float barH = 4.f;
        const uint32_t barFill = pal.highContrast ? pal.trackFilled : (light ? tok.accent : tok.textPrimary);
        const uint32_t barGlowCore = light ? tok.accent : tok.accentTextOn;
        brush->SetColor(pal.highContrast ? D2D1::ColorF(pal.trackUnfilled, pal.trackUnfilledAlpha)
                                         : D2D1::ColorF(light ? tok.switchTrackOff : tok.borderSurface.rgb,
                                                        light ? 1.f : pal.trackUnfilledAlpha));
        rt->FillRoundedRectangle(D2D1::RoundedRect(D2D1::RectF(barX, barY, barX + barW, barY + barH), 2.f, 2.f),
                                 brush.Get());

        auto drawFlare = [&](float hx, float cy, float rx, float ry) {
            if (pal.highContrast) return;
            D2D1_GRADIENT_STOP flareStops[] = {
                {0.0f, D2D1::ColorF(barGlowCore, light ? 0.55f : 0.85f)},
                {0.5f, D2D1::ColorF(tok.semWater, light ? 0.22f : 0.30f)},
                {1.0f, D2D1::ColorF(tok.semWater, 0.00f)},
            };
            ComPtr<ID2D1GradientStopCollection> sc;
            ComPtr<ID2D1RadialGradientBrush> rb;
            if (SUCCEEDED(rt->CreateGradientStopCollection(flareStops, 3, &sc)) &&
                SUCCEEDED(rt->CreateRadialGradientBrush(
                    D2D1::RadialGradientBrushProperties(D2D1::Point2F(hx, cy), D2D1::Point2F(), rx, ry), sc.Get(),
                    &rb))) {
                rt->FillEllipse(D2D1::Ellipse(D2D1::Point2F(hx, cy), rx, ry), rb.Get());
            }
        };

        const bool motionAllowed = island::a11y::isMotionAllowed(island::a11y::MotionInputs{
            .animationEnabled = ctx.animationEnabled,
            .reduceMotionEnabled = ctx.reduceMotionEnabled,
            .persistentReducedMotion = false,
            .systemClientAreaAnimation = island::a11y::systemClientAreaAnimation(),
        });

        if (s.progress >= 0.f) {
            float frac = std::clamp(s.progress, 0.f, 1.f);
            if (frac > 0.005f) {
                float fw = barW * frac;
                brush->SetColor(D2D1::ColorF(barFill, pal.highContrast ? 1.f : 0.96f));
                rt->FillRoundedRectangle(D2D1::RoundedRect(D2D1::RectF(barX, barY, barX + fw, barY + barH), 2.f, 2.f),
                                         brush.Get());
                if (motionAllowed) drawFlare(barX + fw - 4.f, barY + barH * 0.5f, 22.f, 8.f);
            }
        } else {
            float headW = std::clamp(barW * 0.26f, 44.f, barW);
            if (motionAllowed) {
                float ease = cometTravel(timeMs / 1400.f);
                float hx = barX + (barW - headW) * ease;
                drawFlare(hx + headW * 0.5f, barY + barH * 0.5f, headW * 0.72f, 10.f);
                brush->SetColor(D2D1::ColorF(barFill, pal.highContrast ? 1.f : 0.96f));
                rt->FillRoundedRectangle(D2D1::RoundedRect(D2D1::RectF(hx, barY, hx + headW, barY + barH), 2.f, 2.f),
                                         brush.Get());
            } else {
                // Reduced-motion static indeterminate indicator (WCAG 2.2 SC 2.2.2 / 2.3.3)
                float hx = barX + (barW - headW) * 0.5f;
                brush->SetColor(D2D1::ColorF(barFill, pal.highContrast ? 1.f : 0.85f));
                rt->FillRoundedRectangle(D2D1::RoundedRect(D2D1::RectF(hx, barY, hx + headW, barY + barH), 2.f, 2.f),
                                         brush.Get());
            }
        }
    }

    // 底部状态栏
    const float footY = layout.footerTextTop;
    if (lFootL) {
        brush->SetColor(pal.highContrast ? D2D1::ColorF(pal.muted, pal.mutedAlpha)
                                         : D2D1::ColorF(tok.textSecondary, 0.85f));
        rt->DrawTextLayout(D2D1::Point2F(barX, footY), lFootL.Get(), brush.Get());
    }
    if (lFootR) {
        brush->SetColor(pal.highContrast ? D2D1::ColorF(pal.muted, pal.mutedAlpha)
                                         : D2D1::ColorF(tok.textSecondary, 0.85f));
        rt->DrawTextLayout(D2D1::Point2F(rightEdge - footAvailW, footY), lFootR.Get(), brush.Get());
    }

    // 卡片 1px 外缘微光学边
    if (squircle) {
        brush->SetColor(pal.highContrast ? D2D1::ColorF(pal.border, pal.borderAlpha)
                                         : D2D1::ColorF(tok.borderSurface.rgb, light ? 0.14f : pal.borderAlpha));
        rt->DrawGeometry(squircle.Get(), brush.Get(), pal.highContrast ? 2.f : 1.f);
    }

    if (FAILED(rt->EndDraw())) return;
    pixels.resize(static_cast<size_t>(ctx.pxW) * ctx.pxH * 4);
    WICRect rc{0, 0, static_cast<INT>(ctx.pxW), static_cast<INT>(ctx.pxH)};
    bmp->CopyPixels(&rc, ctx.pxW * 4, static_cast<UINT>(pixels.size()), pixels.data());
}

bool runCommandWait(const std::wstring& cmdLine, const wchar_t* appPath = nullptr) {
    std::wstring mutableCmd = cmdLine;
    STARTUPINFOW si{};
    si.cb = sizeof(si);
    si.dwFlags = STARTF_USESHOWWINDOW;
    si.wShowWindow = SW_HIDE;
    PROCESS_INFORMATION pi{};
    if (!CreateProcessW(appPath, mutableCmd.data(), nullptr, nullptr, FALSE, CREATE_NO_WINDOW, nullptr, nullptr, &si,
                        &pi)) {
        return false;
    }
    WaitForSingleObject(pi.hProcess, 120000);
    DWORD code = 1;
    GetExitCodeProcess(pi.hProcess, &code);
    CloseHandle(pi.hThread);
    CloseHandle(pi.hProcess);
    return code == 0;
}

fs::path resolvePayloadRoot(const fs::path& extractedDir) {
    if (fs::exists(extractedDir / L"LyricIsland.exe")) return extractedDir;
    std::error_code ec;
    fs::path found;
    for (const auto& entry : fs::directory_iterator(extractedDir, ec)) {
        if (entry.is_directory() && fs::exists(entry.path() / L"LyricIsland.exe")) {
            if (!found.empty()) return extractedDir;
            found = entry.path();
        }
    }
    return found.empty() ? extractedDir : found;
}

std::wstring lowerCopy(std::wstring text) {
    for (auto& ch : text)
        ch = static_cast<wchar_t>(towlower(ch));
    return text;
}

std::wstring normalizeRelative(const std::wstring& name) {
    std::wstring text = name;
    std::replace(text.begin(), text.end(), L'/', L'\\');
    return text;
}

class UpdateLog {
public:
    void open(const fs::path& targetDir, const std::wstring& version) {
        if (targetDir.empty() || !island::isValidVersionTag(version)) return;
        std::error_code ec;
        fs::path dir = targetDir / L"Logs" / L"Update";
        SYSTEMTIME st{};
        GetLocalTime(&st);
        const auto name = std::format(L"updater-{}-{:04}{:02}{:02}-{:02}{:02}{:02}.log", version, st.wYear, st.wMonth,
                                      st.wDay, st.wHour, st.wMinute, st.wSecond);
        fs::path candidate = dir / name;
        if (!island::isDirectChildPath(dir, candidate)) return;
        fs::create_directories(dir, ec);
        if (ec) return;
        path = std::move(candidate);
    }
    void write(const std::wstring& text) {
        std::scoped_lock lock(mu);
        if (path.empty()) return;
        std::ofstream ofs(path, std::ios::app | std::ios::binary);
        if (!ofs) return;
        SYSTEMTIME st{};
        GetLocalTime(&st);
        const auto stamp = std::format(L"[{:02}:{:02}:{:02}] ", st.wHour, st.wMinute, st.wSecond);
        const std::string line = wideToUtf8(stamp + text + L"\r\n");
        ofs.write(line.data(), static_cast<std::streamsize>(line.size()));
    }
    fs::path path;

private:
    std::mutex mu;
};

class JsonScanner {
public:
    explicit JsonScanner(std::string_view text) : s(text) {}
    void ws() {
        while (pos < s.size() && (s[pos] == ' ' || s[pos] == '\n' || s[pos] == '\r' || s[pos] == '\t'))
            ++pos;
    }
    bool consume(char c) {
        ws();
        if (pos < s.size() && s[pos] == c) {
            ++pos;
            return true;
        }
        return false;
    }
    bool string(std::string& out) {
        ws();
        if (pos >= s.size() || s[pos] != '"') return false;
        ++pos;
        out.clear();
        while (pos < s.size()) {
            const char c = s[pos++];
            if (c == '"') return true;
            if (c != '\\') {
                out.push_back(c);
                continue;
            }
            if (pos >= s.size()) return false;
            const char esc = s[pos++];
            switch (esc) {
            case '"':
                out.push_back('"');
                break;
            case '\\':
                out.push_back('\\');
                break;
            case '/':
                out.push_back('/');
                break;
            case 'b':
                out.push_back('\b');
                break;
            case 'f':
                out.push_back('\f');
                break;
            case 'n':
                out.push_back('\n');
                break;
            case 'r':
                out.push_back('\r');
                break;
            case 't':
                out.push_back('\t');
                break;
            case 'u': {
                if (pos + 4 > s.size()) return false;
                unsigned code = 0;
                for (int i = 0; i < 4; ++i) {
                    const char h = s[pos++];
                    code <<= 4;
                    if (h >= '0' && h <= '9')
                        code |= static_cast<unsigned>(h - '0');
                    else if (h >= 'a' && h <= 'f')
                        code |= static_cast<unsigned>(h - 'a' + 10);
                    else if (h >= 'A' && h <= 'F')
                        code |= static_cast<unsigned>(h - 'A' + 10);
                    else
                        return false;
                }
                if (code < 0x80)
                    out.push_back(static_cast<char>(code));
                else if (code < 0x800) {
                    out.push_back(static_cast<char>(0xC0 | (code >> 6)));
                    out.push_back(static_cast<char>(0x80 | (code & 0x3F)));
                } else {
                    out.push_back(static_cast<char>(0xE0 | (code >> 12)));
                    out.push_back(static_cast<char>(0x80 | ((code >> 6) & 0x3F)));
                    out.push_back(static_cast<char>(0x80 | (code & 0x3F)));
                }
                break;
            }
            default:
                return false;
            }
        }
        return false;
    }
    bool number(int& out) {
        ws();
        if (pos >= s.size() || s[pos] < '0' || s[pos] > '9') return false;
        out = 0;
        while (pos < s.size() && s[pos] >= '0' && s[pos] <= '9') {
            if (out < 100000000) out = out * 10 + (s[pos] - '0');
            ++pos;
        }
        return true;
    }
    bool skipValue() {
        ws();
        if (pos >= s.size()) return false;
        const char c = s[pos];
        if (c == '"') {
            std::string tmp;
            return string(tmp);
        }
        if (c == '{') {
            ++pos;
            if (consume('}')) return true;
            for (;;) {
                std::string key;
                if (!string(key) || !consume(':') || !skipValue()) return false;
                if (consume(',')) continue;
                return consume('}');
            }
        }
        if (c == '[') {
            ++pos;
            if (consume(']')) return true;
            for (;;) {
                if (!skipValue()) return false;
                if (consume(',')) continue;
                return consume(']');
            }
        }
        const size_t start = pos;
        while (pos < s.size() && s[pos] != ',' && s[pos] != '}' && s[pos] != ']' && s[pos] != ' ' && s[pos] != '\n' &&
               s[pos] != '\r' && s[pos] != '\t')
            ++pos;
        return pos > start;
    }

private:
    std::string_view s;
    size_t pos = 0;
};

struct RuntimeInventory {
    bool present = false;
    int schema = 0;
    std::wstring product;
    std::wstring version;
    std::vector<std::pair<std::wstring, std::wstring>> files;
};

RuntimeInventory parseInventory(std::string_view raw) {
    RuntimeInventory inv;
    JsonScanner js(raw);
    if (!js.consume('{')) return inv;
    if (js.consume('}')) {
        inv.present = true;
        return inv;
    }
    for (;;) {
        std::string key;
        if (!js.string(key) || !js.consume(':')) return inv;
        if (key == "schemaVersion") {
            int value = 0;
            if (!js.number(value)) return inv;
            inv.schema = value;
        } else if (key == "product") {
            std::string value;
            if (!js.string(value)) return inv;
            inv.product = utf8ToWide(value);
        } else if (key == "version") {
            std::string value;
            if (!js.string(value)) return inv;
            inv.version = utf8ToWide(value);
        } else if (key == "files") {
            if (!js.consume('{')) return inv;
            if (!js.consume('}')) {
                for (;;) {
                    std::string name, hash;
                    if (!js.string(name) || !js.consume(':') || !js.string(hash)) return inv;
                    inv.files.emplace_back(utf8ToWide(name), utf8ToWide(hash));
                    if (js.consume(',')) continue;
                    if (!js.consume('}')) return inv;
                    break;
                }
            }
        } else if (!js.skipValue())
            return inv;
        if (js.consume(',')) continue;
        if (!js.consume('}')) return inv;
        break;
    }
    inv.present = true;
    return inv;
}

bool safeRelative(const fs::path& rel) {
    if (rel.empty() || rel.is_absolute()) return false;
    for (const auto& part : rel) {
        const std::wstring text = part.wstring();
        if (text.empty() || text == L"." || text == L".." || text.find(L':') != std::wstring::npos) return false;
    }
    return true;
}

bool collectFiles(const fs::path& root, std::vector<fs::path>& files, std::wstring& err) {
    std::error_code ec;
    fs::recursive_directory_iterator it(root, fs::directory_options::skip_permission_denied, ec), end;
    if (ec) {
        err = L"无法读取更新包目录";
        return false;
    }
    for (; it != end; it.increment(ec)) {
        if (ec) {
            err = L"遍历更新包失败";
            return false;
        }
        std::error_code sec;
        const auto status = fs::symlink_status(it->path(), sec);
        if (sec) {
            err = L"读取更新包文件状态失败";
            return false;
        }
        if (fs::is_symlink(status)) {
            err = L"更新包包含链接，已拒绝";
            return false;
        }
        if (!fs::is_regular_file(status)) continue;
        const fs::path rel = fs::relative(it->path(), root, sec);
        if (sec || !safeRelative(rel)) {
            err = L"更新包包含无效路径";
            return false;
        }
        files.push_back(rel);
    }
    if (ec) {
        err = L"遍历更新包失败";
        return false;
    }
    return true;
}

bool validatePayload(const fs::path& root, const std::wstring& version, UpdateLog& log, std::vector<fs::path>& files,
                     std::wstring& err) {
    std::error_code ec;
    if (!fs::is_regular_file(root / L"LyricIsland.exe", ec)) {
        log.write(L"更新包校验失败：缺少主程序文件 LyricIsland.exe");
        err = L"更新包缺少主程序文件，请重新下载更新包。";
        return false;
    }
    if (!collectFiles(root, files, err)) {
        log.write(L"更新包文件遍历失败：" + err);
        return false;
    }
    std::ifstream ifs(root / L"Assets" / L"RuntimeFiles.json", std::ios::binary);
    if (!ifs) {
        log.write(L"更新包校验失败：缺少校验清单 Assets/RuntimeFiles.json");
        err = L"更新包缺少完整性校验清单，请重新下载更新包。";
        return false;
    }
    const std::string raw((std::istreambuf_iterator<char>(ifs)), {});
    const RuntimeInventory inv = parseInventory(raw);
    if (!inv.present || inv.schema != 1 || inv.product != L"DotIsle" || inv.version != version) {
        log.write(L"更新包校验失败：清单版本或产品标识与目标版本不符");
        err = L"更新包文件清单与目标版本不符，请重新下载更新包。";
        return false;
    }
    std::map<std::wstring, std::wstring> declared;
    for (const auto& [name, hash] : inv.files) {
        if (hash.size() != 64 || hash.find_first_not_of(L"0123456789abcdefABCDEF") != std::wstring::npos) {
            log.write(L"更新包校验失败：清单包含无效摘要：" + name);
            err = L"更新包校验信息已损坏，请重新下载更新包。";
            return false;
        }
        const fs::path rel(name);
        if (!safeRelative(rel)) {
            log.write(L"更新包校验失败：清单包含无效路径：" + name);
            err = L"更新包内容异常，请重新下载更新包。";
            return false;
        }
        declared[lowerCopy(normalizeRelative(name))] = hash;
    }
    if (declared.find(L"lyricisland.exe") == declared.end()) {
        log.write(L"更新包校验失败：清单缺少主程序条目 LyricIsland.exe");
        err = L"更新包校验清单不完整，请重新下载更新包。";
        return false;
    }
    if (declared.size() + 1 != files.size()) {
        log.write(L"更新包校验失败：文件数量与清单不一致");
        err = L"更新包内容不完整，请重新下载更新包。";
        return false;
    }
    for (const auto& rel : files) {
        const std::wstring key = lowerCopy(rel.wstring());
        if (key == L"assets\\runtimefiles.json") continue;
        const auto it = declared.find(key);
        if (it == declared.end()) {
            log.write(L"更新包校验失败：包含清单外文件：" + rel.wstring());
            err = L"更新包内容异常，请重新下载更新包。";
            return false;
        }
        const std::wstring actual = sha256File(root / rel);
        if (actual.empty() || _wcsicmp(actual.c_str(), it->second.c_str()) != 0) {
            log.write(L"更新包校验失败：文件摘要不符：" + rel.wstring());
            err = L"更新包部分文件已损坏，请重新下载更新包。";
            return false;
        }
    }
    return true;
}

std::wstring normalizedDirectory(const fs::path& dir) {
    std::error_code ec;
    fs::path abs = fs::weakly_canonical(dir, ec);
    if (ec) abs = fs::absolute(dir, ec);
    std::wstring text = abs.lexically_normal().wstring();
    while (text.size() > 3 && (text.back() == L'\\' || text.back() == L'/'))
        text.pop_back();
    return text;
}

bool sameDirectory(const fs::path& left, const fs::path& right) {
    return _wcsicmp(normalizedDirectory(left).c_str(), normalizedDirectory(right).c_str()) == 0;
}

std::vector<DWORD> appProcessesInDirectory(const fs::path& targetDir) {
    std::vector<DWORD> pids;
    const HANDLE snap = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
    if (snap == INVALID_HANDLE_VALUE) return pids;
    PROCESSENTRY32W entry{};
    entry.dwSize = sizeof(entry);
    for (BOOL ok = Process32FirstW(snap, &entry); ok; ok = Process32NextW(snap, &entry)) {
        if (entry.th32ProcessID == 0 || entry.th32ProcessID == GetCurrentProcessId()) continue;
        const HANDLE process = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, entry.th32ProcessID);
        if (!process) continue;
        wchar_t image[32768]{};
        DWORD length = ARRAYSIZE(image);
        if (QueryFullProcessImageNameW(process, 0, image, &length)) {
            const fs::path exe(image);
            const std::wstring name = exe.filename().wstring();
            if ((_wcsicmp(name.c_str(), L"LyricIsland.exe") == 0 ||
                 _wcsicmp(name.c_str(), L"LyricIsland.Center.exe") == 0 ||
                 _wcsicmp(name.c_str(), L"DotIsle.Center.Native.exe") == 0 ||
                 _wcsicmp(name.c_str(), L"DotIsle.Updater.exe") == 0) &&
                sameDirectory(exe.parent_path(), targetDir)) {
                pids.push_back(entry.th32ProcessID);
            }
        }
        CloseHandle(process);
    }
    CloseHandle(snap);
    return pids;
}

struct WindowCloseContext {
    DWORD pid;
};

BOOL CALLBACK closeProcessWindow(HWND window, LPARAM param) {
    DWORD pid = 0;
    GetWindowThreadProcessId(window, &pid);
    if (pid == reinterpret_cast<WindowCloseContext*>(param)->pid) PostMessageW(window, WM_CLOSE, 0, 0);
    return TRUE;
}

bool waitNoAppProcesses(const fs::path& targetDir, int timeoutMs) {
    const ULONGLONG deadline = GetTickCount64() + static_cast<ULONGLONG>(timeoutMs);
    for (;;) {
        if (appProcessesInDirectory(targetDir).empty()) return true;
        if (GetTickCount64() >= deadline) return false;
        Sleep(100);
    }
}

bool stopDirectoryProcesses(const fs::path& targetDir, UpdateLog& log, std::wstring& err) {
    const auto pids = appProcessesInDirectory(targetDir);
    if (pids.empty()) return true;
    log.write(L"发现同目录运行中的点屿进程，正在请求退出");
    for (const DWORD pid : pids) {
        WindowCloseContext context{pid};
        EnumWindows(closeProcessWindow, reinterpret_cast<LPARAM>(&context));
    }
    if (waitNoAppProcesses(targetDir, 4000)) {
        log.write(L"同目录进程已退出");
        return true;
    }
    for (const DWORD pid : appProcessesInDirectory(targetDir)) {
        const HANDLE process = OpenProcess(PROCESS_TERMINATE | SYNCHRONIZE, FALSE, pid);
        if (!process) continue;
        TerminateProcess(process, 1);
        WaitForSingleObject(process, 2000);
        CloseHandle(process);
    }
    if (waitNoAppProcesses(targetDir, 2500)) {
        log.write(L"已结束未退出的同目录进程");
        return true;
    }
    err = L"无法关闭同目录的点屿进程，请手动退出后重试";
    return false;
}

bool copyReplace(const fs::path& src, const fs::path& dst, std::wstring& err) {
    std::error_code ec;
    fs::create_directories(dst.parent_path(), ec);
    fs::path temp =
        dst.parent_path() / (dst.filename().wstring() + L".dotisle-new-" + std::to_wstring(GetCurrentProcessId()));
    fs::remove(temp, ec);
    ec.clear();
    fs::copy_file(src, temp, fs::copy_options::overwrite_existing, ec);
    if (ec) {
        err = L"无法写入临时文件：" + dst.filename().wstring();
        return false;
    }
    for (int retry = 0; retry < 40; ++retry) {
        if (MoveFileExW(temp.c_str(), dst.c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH)) return true;
        const DWORD code = GetLastError();
        if (code != ERROR_ACCESS_DENIED && code != ERROR_SHARING_VIOLATION && code != ERROR_LOCK_VIOLATION) break;
        Sleep(100);
    }
    fs::remove(temp, ec);
    err = L"无法替换文件：" + dst.filename().wstring();
    return false;
}

struct ChangedFile {
    fs::path rel;
    bool existed = false;
};

void rollbackFiles(const fs::path& targetDir, const fs::path& backupDir, const std::vector<ChangedFile>& changed,
                   UpdateLog& log) {
    for (auto it = changed.rbegin(); it != changed.rend(); ++it) {
        std::error_code ec;
        const fs::path dst = targetDir / it->rel;
        if (it->existed) {
            std::wstring err;
            if (copyReplace(backupDir / it->rel, dst, err))
                log.write(L"已回滚文件：" + it->rel.wstring());
            else
                log.write(L"回滚文件失败：" + it->rel.wstring() + L" " + err);
        } else {
            ec.clear();
            fs::remove(dst, ec);
            if (ec)
                log.write(L"回滚删除失败：" + it->rel.wstring());
            else
                log.write(L"已移除新文件：" + it->rel.wstring());
        }
    }
}

bool installFiles(const fs::path& srcRoot, const fs::path& targetDir, const fs::path& backupDir,
                  const std::vector<fs::path>& files, UpdateLog& log, std::vector<ChangedFile>& changed,
                  std::wstring& err) {
    for (const auto& rel : files) {
        if (!safeRelative(rel)) {
            err = L"更新包包含无效路径";
            return false;
        }
        if (_wcsicmp(rel.begin()->wstring().c_str(), L"Data") == 0) continue;
        const fs::path src = srcRoot / rel;
        const fs::path dst = targetDir / rel;
        std::error_code ec;
        if (fs::is_regular_file(dst, ec)) {
            const auto srcSize = fs::file_size(src, ec);
            if (!ec) {
                const auto dstSize = fs::file_size(dst, ec);
                if (!ec && srcSize == dstSize) {
                    const std::wstring left = sha256File(src);
                    const std::wstring right = sha256File(dst);
                    if (!left.empty() && _wcsicmp(left.c_str(), right.c_str()) == 0) continue;
                }
            }
            const fs::path backup = backupDir / rel;
            fs::create_directories(backup.parent_path(), ec);
            ec.clear();
            fs::copy_file(dst, backup, fs::copy_options::overwrite_existing, ec);
            if (ec) {
                err = L"无法备份文件：" + rel.wstring();
                return false;
            }
            if (!copyReplace(src, dst, err)) return false;
            changed.push_back(ChangedFile{rel, true});
        } else {
            if (!copyReplace(src, dst, err)) return false;
            changed.push_back(ChangedFile{rel, false});
        }
    }
    log.write(L"已替换 " + std::to_wstring(changed.size()) + L" 个文件");
    return true;
}

bool managedPath(const std::wstring& key) {
    const std::wstring lower = lowerCopy(key);
    if (lower.empty() || lower.find(L"..") != std::wstring::npos || lower.find(L':') != std::wstring::npos)
        return false;
    const auto slash = lower.find(L'\\');
    if (slash == std::wstring::npos) {
        return lower.ends_with(L".exe") || lower.ends_with(L".dll") || lower == L"readme.md" || lower == L"license" ||
               lower == L"changelog.md" || lower == L"font-notice.md" || lower == L"third-party-notices.md" ||
               lower == L"rewrite.md" || lower == L"gesture-tutorial.md" || lower == L"netease-seekfix.md" ||
               lower == L"releasenotes.md" || lower == L"发布说明.md";
    }
    const std::wstring first = lower.substr(0, slash);
    return first == L"assets" || first == L"licenses" || first == L"docs" || first == L"examples" || first == L"sdk";
}

void cleanupObsolete(const fs::path& targetDir, const RuntimeInventory& oldInv, const std::vector<fs::path>& newFiles,
                     UpdateLog& log) {
    std::set<std::wstring> keep;
    for (const auto& rel : newFiles)
        keep.insert(lowerCopy(rel.wstring()));
    std::error_code ec;
    for (const auto& [name, hash] : oldInv.files) {
        const std::wstring key = normalizeRelative(name);
        const std::wstring lower = lowerCopy(key);
        if (keep.contains(lower) || !managedPath(lower)) continue;
        const fs::path file = targetDir / key;
        if (!fs::is_regular_file(file, ec)) continue;
        const std::wstring actual = sha256File(file);
        if (actual.empty() || _wcsicmp(actual.c_str(), hash.c_str()) != 0) continue;
        ec.clear();
        if (!fs::remove(file, ec) || ec) continue;
        log.write(L"已清理旧版本文件：" + key);
        fs::path parent = file.parent_path();
        while (parent != targetDir && parent != targetDir.root_path()) {
            ec.clear();
            if (!fs::remove(parent, ec) || ec) break;
            parent = parent.parent_path();
        }
    }
}

std::wstring systemTarPath() {
    wchar_t dir[MAX_PATH]{};
    const UINT length = GetSystemDirectoryW(dir, MAX_PATH);
    if (length > 0 && length < MAX_PATH) {
        const fs::path tar = fs::path(dir) / L"tar.exe";
        std::error_code ec;
        if (fs::exists(tar, ec)) return tar.wstring();
    }
    return L"tar.exe";
}

bool readSmallFile(const fs::path& file, size_t maxBytes, std::string& out) {
    out.clear();
    if (file.empty()) return false;
    std::error_code ec;
    if (!fs::is_regular_file(file, ec)) return false;
    const auto sz = fs::file_size(file, ec);
    if (ec || sz == 0 || sz > maxBytes) return false;
    std::ifstream ifs(file, std::ios::binary);
    if (!ifs) return false;
    out.resize(static_cast<size_t>(sz));
    ifs.read(out.data(), static_cast<std::streamsize>(out.size()));
    return static_cast<size_t>(ifs.gcount()) == out.size();
}

std::string testPublicKeyFromEnv() {
    wchar_t pipeBuf[256]{};
    const DWORD pipeLen = GetEnvironmentVariableW(L"LYRICISLAND_TEST_PIPE", pipeBuf, ARRAYSIZE(pipeBuf));
    if (pipeLen == 0 || pipeLen >= ARRAYSIZE(pipeBuf)) return {};
    const std::wstring_view pipeName(pipeBuf, pipeLen);
    if (!pipeName.starts_with(L"LyricIsland.Settings.test.")) return {};
    wchar_t keyBuf[256]{};
    const DWORD keyLen = GetEnvironmentVariableW(L"DOTISLE_TEST_UPDATE_PUBKEY", keyBuf, ARRAYSIZE(keyBuf));
    if (keyLen == 0 || keyLen >= ARRAYSIZE(keyBuf)) return {};
    return island::updater_sec::wideToAscii(std::wstring_view(keyBuf, keyLen));
}

bool launchApp(const fs::path& exe, const fs::path& cwd, UpdateLog& log, bool confirm, std::wstring& err) {
    std::error_code ec;
    if (!fs::is_regular_file(exe, ec)) {
        err = L"找不到启动程序";
        return false;
    }
    std::wstring command = island::quoteWindowsArg(exe.wstring());
    std::vector<wchar_t> buffer(command.begin(), command.end());
    buffer.push_back(L'\0');
    STARTUPINFOW si{};
    si.cb = sizeof(si);
    PROCESS_INFORMATION pi{};
    if (!CreateProcessW(exe.c_str(), buffer.data(), nullptr, nullptr, FALSE, 0, nullptr, cwd.c_str(), &si, &pi)) {
        const DWORD lastErr = GetLastError();
        log.write(L"无法启动程序 (" + exe.wstring() + L")，Win32 错误码：" + std::to_wstring(lastErr));
        err = L"无法启动新版点屿，请检查安全软件拦截设置或手动重新启动。";
        return false;
    }
    bool ok = true;
    if (confirm) {
        const DWORD wait = WaitForSingleObject(pi.hProcess, 4500);
        DWORD code = 0;
        ok = wait == WAIT_TIMEOUT && GetExitCodeProcess(pi.hProcess, &code) && code == STILL_ACTIVE;
        if (!ok) err = L"新版启动后未能保持运行";
    }
    CloseHandle(pi.hThread);
    CloseHandle(pi.hProcess);
    if (ok)
        log.write(L"已启动：" + exe.wstring());
    else
        log.write(err);
    return ok;
}

} // namespace

int WINAPI wWinMain(HINSTANCE inst, HINSTANCE, PWSTR, int) {
    SetProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
    CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);

    int argc = 0;
    LPWSTR* argv = CommandLineToArgvW(GetCommandLineW(), &argc);
    bool previewMode = false;
    bool previewErrorMode = false;
    bool applyMode = false;
    DWORD parentPid = 0;
    fs::path targetDir, packageFile, manifestFile, manifestSigFile;
    std::wstring version = L"5.6.3", expectedSha, langArg, displayId;

    for (int i = 1; i < argc; ++i) {
        std::wstring a = argv[i];
        if (a == L"--preview")
            previewMode = true;
        else if (a == L"--preview-error")
            previewErrorMode = true;
        else if (a == L"--apply")
            applyMode = true;
        else if (a == L"--pid" && i + 1 < argc)
            parentPid = static_cast<DWORD>(_wtoi(argv[++i]));
        else if (a == L"--target" && i + 1 < argc)
            targetDir = argv[++i];
        else if (a == L"--package" && i + 1 < argc)
            packageFile = argv[++i];
        else if (a == L"--version" && i + 1 < argc)
            version = argv[++i];
        else if (a == L"--sha256" && i + 1 < argc)
            expectedSha = argv[++i];
        else if (a == L"--lang" && i + 1 < argc)
            langArg = argv[++i];
        else if (a == L"--manifest" && i + 1 < argc)
            manifestFile = argv[++i];
        else if (a == L"--manifest-sig" && i + 1 < argc)
            manifestSigFile = argv[++i];
        else if (a == L"--display" && i + 1 < argc)
            displayId = argv[++i];
    }
    if (argv) LocalFree(argv);

    if (!island::isValidVersionTag(version)) {
        CoUninitialize();
        return 1;
    }

    if (!applyMode && !previewMode && !previewErrorMode) previewMode = true;

    island::i18n::init(targetDir, langArg.empty() ? std::string("auto") : island::i18n::wideToUtf8(langArg));
    const bool en = island::i18n::isEnglish();
    auto trU = [&](const char* key, const wchar_t* enFb, const wchar_t* zhFb) {
        return island::i18n::tr(key, en ? enFb : zhFb);
    };

    AppCtx ctx;
    ctx.hc = island::accessible::queryHighContrast();
    ctx.state.title = trU("updater.preparing", L"Preparing update", L"正在准备更新");
    ctx.state.subtitle = trU("updater.preparing_sub", L"Please keep DotIsle running; it will restart automatically",
                             L"请保持点屿运行，完成后将自动重启");
    island::a11y::refreshSystemClientAreaAnimation();
    {
        const auto parsed = loadUpdaterSettings(targetDir);
        ctx.animationEnabled = parsed.animationEnabled;
        ctx.reduceMotionEnabled = parsed.reduceMotionEnabled;
        ctx.timing = parsed.timing;
    }
    ctx.startMs = GetTickCount64();
    const ui::MonitorCandidate targetMonitor = resolveTargetMonitor(displayId);
    const ui::OverlayPlacement placement = ui::computeOverlayPlacement(targetMonitor, ui::kWinW, ui::kWinH);
    ctx.dpiScale = placement.dpiScale;
    ctx.textScale = island::querySystemTextScale();
    ctx.pxW = placement.pxW;
    ctx.pxH = placement.pxH;
    ctx.winX = placement.winX;
    ctx.winY = placement.winY;

    WNDCLASSW wc{};
    wc.lpfnWndProc = updaterWndProc;
    wc.hInstance = inst;
    wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    wc.lpszClassName = L"DotIsle.UpdaterOverlay.v1";
    RegisterClassW(&wc);

    auto svcTitle = trU("updater.service_name", L"DotIsle Updater", L"点屿更新服务");
    ctx.hwnd = CreateWindowExW(WS_EX_LAYERED | WS_EX_TOPMOST | WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE | WS_EX_TRANSPARENT,
                               wc.lpszClassName, svcTitle.c_str(), WS_POPUP | WS_VISIBLE, ctx.winX, ctx.winY,
                               static_cast<int>(ctx.pxW), static_cast<int>(ctx.pxH), nullptr, nullptr, inst, &ctx);
    if (!ctx.hwnd) {
        CoUninitialize();
        return 1;
    }
    SetWindowLongPtrW(ctx.hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(&ctx));
    ctx.uia.attach(ctx.hwnd);
    if (UINT wdpi = GetDpiForWindow(ctx.hwnd); wdpi >= 96) {
        ctx.dpiScale = static_cast<float>(wdpi) / 96.f;
    }
    island::TextScaleSubscription textScaleSub;
    ctx.textScale = textScaleSub.start(ctx.hwnd, kMsgTextScaleChanged);

    auto setUi = [&](std::wstring title, std::wstring sub, std::wstring val, float prog, bool failed = false,
                     bool canRetry = true) {
        {
            std::scoped_lock lock(ctx.mu);
            ctx.state.title = std::move(title);
            ctx.state.subtitle = std::move(sub);
            ctx.state.value = std::move(val);
            ctx.state.progress = prog;
            ctx.state.failed = failed;
            ctx.state.canRetry = canRetry;
            if (!failed) {
                ctx.state.relaunching = false;
                ctx.state.hovered = ui::ControlId::none;
                ctx.state.pressed = ui::ControlId::none;
                ctx.state.focused = ui::ControlId::none;
            } else {
                ctx.state.focused = ui::defaultFocusControl(canRetry);
            }
        }
        PostMessageW(ctx.hwnd, kWmSyncMode, 0, 0);
    };

    std::thread worker([&]() {
        if (previewErrorMode) {
            setUi(L"文件替换失败 · v" + version,
                  L"已恢复到原版本，诊断日志已保存。点屿将保持暂停，直到您选择下一步操作。", L"", 0.f, true, true);
            std::unique_lock lock(ctx.mu);
            ctx.cv.wait(lock, [&]() {
                return ctx.pendingAction != RecoveryAction::none || ctx.quit.load(std::memory_order_acquire);
            });
            ctx.quit.store(true, std::memory_order_release);
            return;
        }
        if (previewMode) {
            setUi(trU("updater.downloading_prefix", L"Downloading update v", L"正在下载更新 v") + version,
                  trU("updater.preview_download_sub", L"Downloaded 14.2 MB / 24.8 MB · GitHub",
                      L"已下载 14.2 MB / 24.8 MB · 来源 GitCode"),
                  L"57%", 0.57f);
            Sleep(1800);
            setUi(trU("updater.installing_prefix", L"Installing update v", L"正在安装更新 v") + version,
                  trU("updater.preview_install_sub", L"Verifying and replacing files, please do not close…",
                      L"正在校验并替换文件，请勿关闭…"),
                  L"", -1.f);
            Sleep(1800);
            setUi(
                trU("updater.completed_prefix", L"Update complete v", L"更新已完成 v") + version,
                trU("updater.completed_sub", L"DotIsle is ready and will restart shortly", L"点屿已就绪，即将重新启动"),
                L"100%", 1.f);
            Sleep(1200);
            ctx.quit.store(true, std::memory_order_release);
            return;
        }

        UpdateLog log;
        log.open(targetDir, version);
        {
            std::scoped_lock lock(ctx.mu);
            ctx.logPath = log.path;
        }
        log.write(L"开始安装 v" + version + L"，目标目录：" + targetDir.wstring() + L"，安装包：" +
                  packageFile.wstring());
        auto sleepPolicy = [&](uint64_t baseMs) {
            auto scaled = island::a11y::scaledDurationMs(baseMs, ctx.timing);
            if (!scaled) {
                ctx.interactiveDismiss.store(true, std::memory_order_release);
                PostMessageW(ctx.hwnd, kWmSyncMode, 0, 0);
                return false;
            }
            const ULONGLONG deadline = GetTickCount64() + *scaled;
            while (!ctx.quit.load(std::memory_order_acquire) && GetTickCount64() < deadline) {
                Sleep(50);
            }
            return true;
        };

        auto failAndWait = [&](ui::FailureKind kind, const std::wstring& title, const std::wstring& detail,
                               const std::wstring& logMessage) -> bool {
            log.write(logMessage);
            const bool canRetry = ui::canRetryFailure(kind);
            {
                std::scoped_lock lock(ctx.mu);
                ctx.pendingAction = RecoveryAction::none;
            }
            setUi(title, detail, L"", 0.f, true, canRetry);

            RecoveryAction action = RecoveryAction::none;
            {
                std::unique_lock lock(ctx.mu);
                ctx.cv.wait(lock, [&]() {
                    return ctx.pendingAction != RecoveryAction::none || ctx.quit.load(std::memory_order_acquire);
                });
                action = ctx.pendingAction;
                ctx.pendingAction = RecoveryAction::none;
            }

            if (action == RecoveryAction::retry && canRetry && !ctx.quit.load(std::memory_order_acquire)) {
                log.write(L"用户选择重试安装 v" + version);
                return true;
            }

            log.write(L"正在重新启动原版点屿");
            std::wstring restartError;
            launchApp(targetDir / L"LyricIsland.exe", targetDir, log, false, restartError);
            ctx.quit.store(true, std::memory_order_release);
            return false;
        };

        for (int attempt = 1; !ctx.quit.load(std::memory_order_acquire); ++attempt) {
            try {
                // 1. 等待原主进程退出释放文件锁（首次尝试时等待 parentPid）
                setUi(trU("updater.preparing_install_prefix", L"Preparing installation v", L"正在准备安装 v") + version,
                      trU("updater.waiting_exit_sub", L"Waiting for DotIsle to save data and exit…",
                          L"等待点屿主程序保存数据并退出…"),
                      L"", -1.f);
                if (attempt == 1 && parentPid != 0) {
                    if (HANDLE hp = OpenProcess(SYNCHRONIZE, FALSE, parentPid)) {
                        if (WaitForSingleObject(hp, 15000) == WAIT_TIMEOUT)
                            log.write(L"等待原主进程退出超时，将尝试关闭同目录进程");
                        CloseHandle(hp);
                    }
                }
                Sleep(300);

                // 2. 校验已签名清单与更新包 SHA-256
                setUi(trU("updater.verifying_prefix", L"Verifying package v", L"正在校验更新包 v") + version,
                      trU("updater.verifying_sub", L"Checking signed manifest and package integrity for a safe update",
                          L"校验签名清单与下载文件完整性，确保安全替换"),
                      L"20%", 0.20f);
                std::string manifestData;
                std::string manifestSigData;
                if (!readSmallFile(manifestFile, 256 * 1024, manifestData) ||
                    !readSmallFile(manifestSigFile, 4 * 1024, manifestSigData)) {
                    if (failAndWait(
                            ui::FailureKind::sha256,
                            trU("updater.err_verify_title", L"Verification Failed", L"校验失败") + L" · v" + version,
                            trU("updater.err_missing_sha", L"Missing signed update manifest; original app preserved",
                                L"缺少已签名的更新清单文件，无法重试当前安装包。请重新启动点屿后重新下载更新。"),
                            L"更新清单或签名文件缺失")) {
                        continue;
                    }
                    return;
                }
                if (!island::updater_sec::verifyManifestSignature(manifestData, manifestSigData,
                                                                  testPublicKeyFromEnv())) {
                    if (failAndWait(ui::FailureKind::sha256,
                                    trU("updater.err_verify_title", L"Verification Failed", L"校验失败") + L" · v" +
                                        version,
                                    trU("updater.err_sha_mismatch",
                                        L"Manifest signature verification failed; original app preserved",
                                        L"更新清单签名校验失败，无法重试当前安装包。请重新启动点屿后重新下载更新。"),
                                    L"更新清单签名校验失败")) {
                        continue;
                    }
                    return;
                }
                log.write(L"更新清单签名校验通过");

                const std::string expectedAssetName = "LyricIsland-" + wideToUtf8(version) + "-Portable.zip";
                const std::wstring manifestSha = island::updater_sec::asciiToWide(
                    island::updater_sec::extractShaForAssetUtf8(manifestData, expectedAssetName));
                if (manifestSha.size() != 64 || expectedSha.size() != 64 ||
                    expectedSha.find_first_not_of(L"0123456789abcdefABCDEF") != std::wstring::npos ||
                    _wcsicmp(manifestSha.c_str(), expectedSha.c_str()) != 0) {
                    if (failAndWait(
                            ui::FailureKind::sha256,
                            trU("updater.err_verify_title", L"Verification Failed", L"校验失败") + L" · v" + version,
                            trU("updater.err_sha_mismatch",
                                L"Package checksum does not match signed manifest; original app preserved",
                                L"更新包摘要与已签名清单不符，无法重试当前安装包。请重新启动点屿后重新下载更新。"),
                            L"更新包摘要与签名清单不符")) {
                        continue;
                    }
                    return;
                }
                const std::wstring actualSha = sha256File(packageFile);
                if (actualSha.empty() || _wcsicmp(actualSha.c_str(), manifestSha.c_str()) != 0) {
                    if (failAndWait(
                            ui::FailureKind::sha256,
                            trU("updater.err_verify_title", L"Verification Failed", L"校验失败") + L" · v" + version,
                            trU("updater.err_sha_mismatch", L"Package checksum mismatch; original app preserved",
                                L"更新包摘要不匹配，无法重试当前安装包。请重新启动点屿后重新下载更新。"),
                            L"更新包 SHA-256 校验失败")) {
                        continue;
                    }
                    return;
                }
                log.write(L"更新包 SHA-256 校验通过");

                // 3. 关闭同安装目录下的点屿进程（不影响其他目录的便携副本）
                setUi(trU("updater.preparing_install_prefix", L"Preparing installation v", L"正在准备安装 v") + version,
                      trU("updater.closing_procs_sub", L"Closing DotIsle processes in the target folder…",
                          L"正在关闭同目录的点屿进程…"),
                      L"", -1.f);
                std::wstring stopError;
                if (!stopDirectoryProcesses(targetDir, log, stopError)) {
                    if (failAndWait(
                            ui::FailureKind::processStop,
                            trU("updater.err_close_title", L"Unable to Close Running App", L"无法关闭占用程序") +
                                L" · v" + version,
                            trU("updater.err_close_sub",
                                L"Please close DotIsle manually and retry; original app preserved",
                                L"请手动退出点屿相关进程后点击重试安装，或重新启动原版点屿。"),
                            stopError)) {
                        continue;
                    }
                    return;
                }

                // 4. 解压更新包到临时目录
                setUi(trU("updater.extracting_prefix", L"Extracting update v", L"正在解压更新 v") + version,
                      trU("updater.extracting_sub", L"Unpacking new runtime files…", L"正在展开新版运行文件…"), L"48%",
                      0.48f);
                const fs::path workBaseDir = packageFile.parent_path();
                const fs::path stageDir = workBaseDir / (L"stage-" + version);
                if (!island::isDirectChildPath(workBaseDir, stageDir)) {
                    if (failAndWait(ui::FailureKind::extract,
                                    trU("updater.err_path_title", L"Path Validation Failed", L"路径校验失败") +
                                        L" · v" + version,
                                    trU("updater.err_stage_path_sub",
                                        L"Invalid staging directory; original app preserved",
                                        L"临时解压目录无效，原程序已保留。您可以重试安装、重新启动点屿或查看日志。"),
                                    L"临时解压目录超出预期范围")) {
                        continue;
                    }
                    return;
                }
                std::error_code ec;
                fs::remove_all(stageDir, ec);
                fs::create_directories(stageDir, ec);
                const std::wstring tarExe = systemTarPath();
                const fs::path tarPath(tarExe);
                const wchar_t* tarAppName = tarPath.is_absolute() ? tarExe.c_str() : nullptr;
                const std::wstring packageStr = packageFile.wstring();
                const std::wstring stageStr = stageDir.wstring();
                const std::wstring extractCmd = island::joinWindowsArgs({
                    tarExe,
                    L"-xf",
                    packageStr,
                    L"-C",
                    stageStr,
                });
                if (!runCommandWait(extractCmd, tarAppName)) {
                    fs::remove_all(stageDir, ec);
                    if (failAndWait(ui::FailureKind::extract,
                                    trU("updater.err_extract_title", L"Extraction Failed", L"解压更新包失败") +
                                        L" · v" + version,
                                    trU("updater.err_extract_sub",
                                        L"Could not extract update archive; original app preserved",
                                        L"无法展开更新归档，原程序已保留。您可以重试安装、重新启动点屿或查看日志。"),
                                    L"解压更新包失败")) {
                        continue;
                    }
                    return;
                }
                const fs::path srcRoot = resolvePayloadRoot(stageDir);
                std::vector<fs::path> newFiles;
                std::wstring validateError;
                if (!validatePayload(srcRoot, version, log, newFiles, validateError)) {
                    fs::remove_all(stageDir, ec);
                    if (failAndWait(ui::FailureKind::payloadValidate,
                                    trU("updater.err_payload_title", L"Invalid Update Package", L"更新包校验失败") +
                                        L" · v" + version,
                                    validateError.empty()
                                        ? trU("updater.err_payload_sub",
                                              L"Package contents are incomplete or mismatched; original app preserved",
                                              L"更新包内容不完整或与版本不符，原程序保持不变")
                                        : validateError,
                                    L"更新包校验未通过：" + validateError)) {
                        continue;
                    }
                    return;
                }
                log.write(L"更新包内容校验通过，共 " + std::to_wstring(newFiles.size()) + L" 个文件");

                RuntimeInventory oldInventory;
                {
                    std::ifstream oldFile(targetDir / L"Assets" / L"RuntimeFiles.json", std::ios::binary);
                    if (oldFile) {
                        const std::string raw((std::istreambuf_iterator<char>(oldFile)), {});
                        oldInventory = parseInventory(raw);
                    }
                }

                // 5. 备份并替换文件（保留用户 Data/ 目录）
                setUi(trU("updater.installing_prefix", L"Installing update v", L"正在安装更新 v") + version,
                      trU("updater.replacing_sub", L"Replacing application files, please do not power off or close…",
                          L"正在替换程序文件，请勿断电或关闭…"),
                      L"78%", 0.78f);
                const fs::path backupDir = workBaseDir / (L"backup-" + version);
                if (!island::isDirectChildPath(workBaseDir, backupDir)) {
                    fs::remove_all(stageDir, ec);
                    if (failAndWait(ui::FailureKind::fileReplace,
                                    trU("updater.err_path_title", L"Path Validation Failed", L"路径校验失败") +
                                        L" · v" + version,
                                    trU("updater.err_backup_path_sub",
                                        L"Invalid backup directory; original app preserved",
                                        L"备份目录无效，原程序已保留。您可以重试安装、重新启动点屿或查看日志。"),
                                    L"备份目录超出预期范围")) {
                        continue;
                    }
                    return;
                }
                fs::remove_all(backupDir, ec);
                fs::create_directories(backupDir, ec);
                std::vector<ChangedFile> changed;
                std::wstring copyError;
                if (!installFiles(srcRoot, targetDir, backupDir, newFiles, log, changed, copyError)) {
                    log.write(L"文件替换失败：" + copyError);
                    rollbackFiles(targetDir, backupDir, changed, log);
                    fs::remove_all(stageDir, ec);
                    if (failAndWait(ui::FailureKind::fileReplace,
                                    trU("updater.err_replace_title", L"File Replacement Failed", L"文件替换失败") +
                                        L" · v" + version,
                                    trU("updater.err_rolled_back", L"Restored original version; diagnostic log saved",
                                        L"已恢复到原版本，诊断日志已保存。点屿将保持暂停，直到您选择下一步操作。"),
                                    copyError)) {
                        continue;
                    }
                    return;
                }

                // 6. 启动并确认新版，失败则回滚并等待用户选择操作
                setUi(trU("updater.launching_prefix", L"Starting DotIsle v", L"正在启动新版点屿 v") + version,
                      trU("updater.launching_sub", L"Launching and verifying the new version…",
                          L"正在启动并确认新版运行…"),
                      L"88%", 0.88f);
                std::wstring launchError;
                if (!launchApp(targetDir / L"LyricIsland.exe", targetDir, log, true, launchError)) {
                    rollbackFiles(targetDir, backupDir, changed, log);
                    fs::remove_all(stageDir, ec);
                    if (failAndWait(
                            ui::FailureKind::launch,
                            trU("updater.err_launch_title", L"Launch Failed", L"新版启动失败") + L" · v" + version,
                            launchError + L" " +
                                trU("updater.err_rolled_back", L"Restored original version; diagnostic log saved",
                                    L"已自动恢复到原版本。"),
                            L"新版启动失败：" + launchError)) {
                        continue;
                    }
                    return;
                }

                // 7. 清理旧版本遗留且未修改的文件，保留用户修改过的文件
                if (oldInventory.present) cleanupObsolete(targetDir, oldInventory, newFiles, log);
                fs::remove_all(stageDir, ec);
                fs::remove_all(backupDir, ec);

                // 8. 完成
                log.write(L"更新完成 v" + version);
                setUi(
                    trU("updater.completed_prefix", L"Update complete v", L"更新已完成 v") + version,
                    trU("updater.restarting_sub", L"DotIsle is ready and restarting now", L"点屿已就绪，正在重新启动"),
                    L"100%", 1.f);
                if (sleepPolicy(1400)) {
                    ctx.quit.store(true, std::memory_order_release);
                }
                return;
            } catch (const std::exception& error) {
                if (failAndWait(ui::FailureKind::exception,
                                trU("updater.err_failed_title", L"Update Failed", L"更新失败") + L" · v" + version,
                                trU("updater.err_exception_sub",
                                    L"An error occurred during update; original app preserved",
                                    L"更新过程出现异常，原程序已保留。您可以重试安装、重新启动点屿或查看日志。"),
                                L"更新异常：" + utf8ToWide(error.what()))) {
                    continue;
                }
                return;
            } catch (...) {
                if (failAndWait(ui::FailureKind::exception,
                                trU("updater.err_failed_title", L"Update Failed", L"更新失败") + L" · v" + version,
                                trU("updater.err_exception_sub",
                                    L"An error occurred during update; original app preserved",
                                    L"更新过程出现异常，原程序已保留。您可以重试安装、重新启动点屿或查看日志。"),
                                L"更新过程发生未知异常")) {
                    continue;
                }
                return;
            }
        }
    });

    ComPtr<IWICImagingFactory> wic;
    ComPtr<ID2D1Factory> d2d;
    ComPtr<IDWriteFactory> dw;
    CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&wic));
    D2D1CreateFactory(D2D1_FACTORY_TYPE_SINGLE_THREADED, d2d.GetAddressOf());
    DWriteCreateFactory(DWRITE_FACTORY_TYPE_SHARED, __uuidof(IDWriteFactory),
                        reinterpret_cast<IUnknown**>(dw.GetAddressOf()));

    std::vector<uint8_t> pixels;
    MSG msg{};
    while (!ctx.quit.load(std::memory_order_acquire)) {
        while (PeekMessageW(&msg, nullptr, 0, 0, PM_REMOVE)) {
            if (msg.message == WM_QUIT) {
                ctx.quit.store(true, std::memory_order_release);
                ctx.cv.notify_all();
            }
            TranslateMessage(&msg);
            DispatchMessageW(&msg);
        }
        syncWindowInteractivity(ctx);
        if (ctx.textScaleDirty.exchange(false, std::memory_order_acq_rel)) {
            ctx.textScale = textScaleSub.current();
        }
        {
            UiState snapState;
            {
                std::scoped_lock lock(ctx.mu);
                snapState = ctx.state;
            }
            island::a11y::A11yTreeSnapshot a11ySnap{};
            a11ySnap.surface = island::a11y::SurfaceKind::UpdaterOverlay;
            a11ySnap.rootName = L"点屿更新服务";
            a11ySnap.rootRole = island::a11y::A11yRole::StatusBar;
            a11ySnap.interactive = snapState.failed && !snapState.relaunching;
            a11ySnap.liveStatus = true;
            a11ySnap.liveAssertive = snapState.failed;
            a11ySnap.dpiScale = ctx.dpiScale;
            a11ySnap.rootBounds = island::a11y::DipRect{ui::kCardX, ui::kCardY, ctx.cardW, ctx.cardH};

            std::wstring combined = snapState.title;
            if (!snapState.subtitle.empty()) {
                if (!combined.empty()) combined += L"，";
                combined += snapState.subtitle;
            }
            if (!snapState.value.empty()) {
                if (!combined.empty()) combined += L"，";
                combined += snapState.value;
            }
            a11ySnap.statusText = combined;

            island::a11y::A11yNode statusNode{};
            statusNode.id = L"updater_status";
            statusNode.name = snapState.title.empty() ? L"更新状态" : snapState.title;
            statusNode.value = combined;
            statusNode.role = island::a11y::A11yRole::Text;
            statusNode.patterns = island::a11y::kPatternValue;
            statusNode.bounds =
                island::a11y::DipRect{ui::kCardX + 18.f, ui::kCardY + 18.f, std::max(40.f, ctx.cardW - 36.f),
                                      std::max(48.f, ctx.cardH - 80.f)};
            statusNode.enabled = true;
            statusNode.focusable = false;
            a11ySnap.nodes.push_back(std::move(statusNode));

            island::a11y::A11yNode progressNode{};
            progressNode.id = L"updater_progress";
            progressNode.name = L"更新进度";
            progressNode.value = snapState.value.empty() ? L"进行中" : snapState.value;
            progressNode.role = island::a11y::A11yRole::ProgressBar;
            progressNode.patterns = island::a11y::kPatternRangeValue | island::a11y::kPatternValue;
            progressNode.bounds = island::a11y::DipRect{ui::kCardX + 24.f, ui::kCardY + ctx.cardH - 40.f,
                                                        std::max(40.f, ctx.cardW - 48.f), 16.f};
            progressNode.enabled = true;
            progressNode.focusable = false;
            progressNode.valueReadOnly = true;
            progressNode.rangeMin = 0.0;
            progressNode.rangeMax = 100.0;
            progressNode.rangeValue = snapState.progress >= 0.f
                                          ? std::clamp(static_cast<double>(snapState.progress) * 100.0, 0.0, 100.0)
                                          : 0.0;
            a11ySnap.nodes.push_back(std::move(progressNode));

            ctx.uia.syncSnapshot(std::move(a11ySnap));
            ctx.uia.announce(combined, snapState.failed, L"DotIsleUpdaterStatus");
        }
        if (wic && d2d && dw) {
            renderFrame(wic.Get(), d2d.Get(), dw.Get(), ctx, pixels);
            if (!pixels.empty()) presentLayered(ctx.hwnd, ctx.winX, ctx.winY, ctx.pxW, ctx.pxH, pixels);
        }
        Sleep(16);
    }

    ctx.cv.notify_all();
    textScaleSub.stop();
    if (worker.joinable()) worker.join();
    ctx.uia.disconnect();
    dw.Reset();
    d2d.Reset();
    wic.Reset();
    DestroyWindow(ctx.hwnd);
    CoUninitialize();
    return 0;
}
