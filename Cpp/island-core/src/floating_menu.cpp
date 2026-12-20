#ifdef _WIN32

#include <windows.h>
#include <windowsx.h>
#include <d2d1_1.h>
#include <dwrite.h>
#include <wincodec.h>
#include <shellscalingapi.h>
#include <wrl/client.h>

#include "squircle.h"
#include "floating_menu.h"
#include "layered_window.h"
#include "uia_focus.h"

#include <chrono>
#include <cmath>
#include <cstring>
#include <vector>

namespace island::floating_menu {
namespace {

using Microsoft::WRL::ComPtr;

constexpr wchar_t kMenuWindowClass[] = L"DotIsle.FloatingMenu.D2D";
constexpr UINT_PTR kMenuAnimTimerId = 1u;

double monotonicSeconds() noexcept {
    static const auto kStart = std::chrono::steady_clock::now();
    return std::chrono::duration<double>(std::chrono::steady_clock::now() - kStart).count();
}

D2D1_RECT_F toD2dRect(const RectF& r) noexcept {
    return D2D1::RectF(r.left, r.top, r.right, r.bottom);
}

a11y::DipRect toDipRect(const RectF& r) noexcept {
    return a11y::DipRect{r.left, r.top, r.width(), r.height()};
}

D2D1_COLOR_F rgbAlpha(uint32_t rgb, float alpha) noexcept {
    return D2D1::ColorF(static_cast<float>((rgb >> 16) & 0xFFu) / 255.f, static_cast<float>((rgb >> 8) & 0xFFu) / 255.f,
                        static_cast<float>(rgb & 0xFFu) / 255.f, std::clamp(alpha, 0.f, 1.f));
}

UINT dpiForMonitorAt(POINT pt) noexcept {
    HMONITOR mon = MonitorFromPoint(pt, MONITOR_DEFAULTTONEAREST);
    if (mon) {
        UINT dx = 96, dy = 96;
        if (SUCCEEDED(GetDpiForMonitor(mon, MDT_EFFECTIVE_DPI, &dx, &dy)) && dx > 0) {
            return dx;
        }
    }
    return 96u;
}

WorkAreaI workAreaAt(POINT pt) noexcept {
    HMONITOR mon = MonitorFromPoint(pt, MONITOR_DEFAULTTONEAREST);
    MONITORINFO mi{sizeof(mi)};
    if (mon && GetMonitorInfoW(mon, &mi)) {
        return {mi.rcWork.left, mi.rcWork.top, mi.rcWork.right, mi.rcWork.bottom};
    }
    return {0, 0, GetSystemMetrics(SM_CXSCREEN), GetSystemMetrics(SM_CYSCREEN)};
}

struct MenuSession {
    HWND hwnd = nullptr;
    HWND owner = nullptr;
    HWND priorForeground = nullptr;
    POINT anchor{};
    FloatingMenuOptions options{};
    std::vector<FloatingMenuItem> items;
    FloatingMenuLayout layout{};
    FloatingMenuNavState nav{};
    FloatingMenuAnim openAnim{};
    a11y::SurfaceUiaHost uia{};

    ComPtr<ID2D1Factory1> d2d;
    ComPtr<IDWriteFactory> dw;
    ComPtr<IWICImagingFactory> wic;
    std::vector<uint8_t> pixels;

    float dpiScale = 1.f;
    int winX = 0;
    int winY = 0;
    UINT winPxW = 0;
    UINT winPxH = 0;
    int pressedIndex = -1;
    bool keyboardFocused = false;
    bool trackingMouse = false;
    bool finished = false;
    UINT resultId = 0;

    bool initGraphics() {
        D2D1_FACTORY_OPTIONS opts{};
        if (FAILED(D2D1CreateFactory(D2D1_FACTORY_TYPE_SINGLE_THREADED, __uuidof(ID2D1Factory1), &opts,
                                     reinterpret_cast<void**>(d2d.ReleaseAndGetAddressOf())))) {
            return false;
        }
        if (FAILED(DWriteCreateFactory(DWRITE_FACTORY_TYPE_SHARED, __uuidof(IDWriteFactory),
                                       reinterpret_cast<IUnknown**>(dw.ReleaseAndGetAddressOf())))) {
            return false;
        }
        if (FAILED(CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER,
                                    IID_PPV_ARGS(wic.ReleaseAndGetAddressOf())))) {
            return false;
        }
        return true;
    }

    ComPtr<IDWriteTextFormat> makeFormat(float sizeDip, DWRITE_FONT_WEIGHT weight,
                                         DWRITE_TEXT_ALIGNMENT align = DWRITE_TEXT_ALIGNMENT_LEADING) const {
        ComPtr<IDWriteTextFormat> fmt;
        if (!dw) return fmt;
        if (FAILED(dw->CreateTextFormat(i18n::uiFontFamily(), nullptr, weight, DWRITE_FONT_STYLE_NORMAL,
                                        DWRITE_FONT_STRETCH_NORMAL, sizeDip, i18n::dwriteLocale(), &fmt))) {
            return {};
        }
        fmt->SetTextAlignment(align);
        fmt->SetParagraphAlignment(DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
        fmt->SetWordWrapping(DWRITE_WORD_WRAPPING_NO_WRAP);
        ComPtr<IDWriteInlineObject> ellipsis;
        if (SUCCEEDED(dw->CreateEllipsisTrimmingSign(fmt.Get(), &ellipsis)) && ellipsis) {
            DWRITE_TRIMMING trim{DWRITE_TRIMMING_GRANULARITY_CHARACTER, 0, 0};
            fmt->SetTrimming(&trim, ellipsis.Get());
        }
        return fmt;
    }

    void updateBounds() {
        layout = FloatingMenuLayout::build(items);
        winPxW = std::max<UINT>(1u, static_cast<UINT>(std::ceil(layout.widthDip * dpiScale)));
        winPxH = std::max<UINT>(1u, static_cast<UINT>(std::ceil(layout.heightDip * dpiScale)));
        const auto pos = clampToWorkArea({anchor.x, anchor.y}, static_cast<long>(winPxW), static_cast<long>(winPxH),
                                         workAreaAt(anchor));
        winX = static_cast<int>(pos.x);
        winY = static_cast<int>(pos.y);
    }

    void syncUia() {
        if (!hwnd) return;
        uia.attach(hwnd);
        a11y::A11yTreeSnapshot snap{};
        snap.surface = a11y::SurfaceKind::MainIsland;
        snap.rootName = options.accessibleName.empty()
                            ? i18n::tr("menu.root.island",
                                       i18n::isEnglish() ? L"DotIsle · Dynamic Island Menu" : L"点屿 · 灵动岛菜单")
                            : options.accessibleName;
        snap.rootRole = a11y::A11yRole::Pane;
        snap.interactive = true;
        snap.dpiScale = dpiScale;
        snap.screenOriginX = winX;
        snap.screenOriginY = winY;
        snap.rootBounds = a11y::DipRect{0.f, 0.f, layout.widthDip, layout.heightDip};

        for (const auto& row : layout.rows) {
            if (row.separator || row.itemIndex < 0 || static_cast<size_t>(row.itemIndex) >= items.size()) continue;
            const auto& item = items[static_cast<size_t>(row.itemIndex)];
            a11y::A11yNode node{};
            node.id = L"menu_item_" + std::to_wstring(row.itemIndex);
            node.name = item.label;
            node.role = item.checked ? a11y::A11yRole::ToggleButton : a11y::A11yRole::Button;
            node.patterns = item.checked ? (a11y::kPatternToggle | a11y::kPatternInvoke) : a11y::kPatternInvoke;
            node.toggleState = item.checked ? a11y::ToggleValue::On : a11y::ToggleValue::Off;
            node.bounds = toDipRect(row.rect);
            node.cornerRadius = 8.f;
            node.enabled = item.enabled && item.id != 0;
            node.focusable = node.enabled;
            snap.nodes.push_back(std::move(node));
        }

        uia.syncSnapshot(std::move(snap));
        uia.setCallbacks({.onInvoke =
                              [this](const std::wstring& id) {
                                  for (size_t i = 0; i < items.size(); ++i) {
                                      if (id == L"menu_item_" + std::to_wstring(i) &&
                                          FloatingMenuNavState::isSelectable(items, static_cast<int>(i))) {
                                          complete(items[i].id);
                                          return true;
                                      }
                                  }
                                  return false;
                              },
                          .onToggle =
                              [this](const std::wstring& id) {
                                  for (size_t i = 0; i < items.size(); ++i) {
                                      if (id == L"menu_item_" + std::to_wstring(i) &&
                                          FloatingMenuNavState::isSelectable(items, static_cast<int>(i))) {
                                          complete(items[i].id);
                                          return true;
                                      }
                                  }
                                  return false;
                              },
                          .onSetFocus =
                              [this](const std::wstring& id) {
                                  for (size_t i = 0; i < items.size(); ++i) {
                                      if (id == L"menu_item_" + std::to_wstring(i) &&
                                          FloatingMenuNavState::isSelectable(items, static_cast<int>(i))) {
                                          nav.selectedIndex = static_cast<int>(i);
                                          keyboardFocused = true;
                                          uia.state().setFocusById(id);
                                          uia.notifyFocusChanged();
                                          render();
                                          return true;
                                      }
                                  }
                                  return false;
                              }});
    }

    void syncFocusToSelected(bool announce) {
        if (nav.selectedIndex >= 0) {
            const std::wstring id = L"menu_item_" + std::to_wstring(nav.selectedIndex);
            uia.state().setFocusById(id);
            if (announce) uia.notifyFocusChanged();
        }
    }

    void render() {
        if (!hwnd || !d2d || !dw || !wic || winPxW == 0 || winPxH == 0) return;
        ComPtr<IWICBitmap> bmp;
        if (FAILED(wic->CreateBitmap(winPxW, winPxH, GUID_WICPixelFormat32bppPBGRA, WICBitmapCacheOnDemand, &bmp))) {
            return;
        }
        const D2D1_RENDER_TARGET_PROPERTIES props =
            D2D1::RenderTargetProperties(D2D1_RENDER_TARGET_TYPE_DEFAULT,
                                         D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_PREMULTIPLIED),
                                         96.f * dpiScale, 96.f * dpiScale);
        ComPtr<ID2D1RenderTarget> rt;
        if (FAILED(d2d->CreateWicBitmapRenderTarget(bmp.Get(), props, &rt))) return;
        rt->SetAntialiasMode(D2D1_ANTIALIAS_MODE_PER_PRIMITIVE);
        rt->SetTextAntialiasMode(D2D1_TEXT_ANTIALIAS_MODE_GRAYSCALE);

        ComPtr<ID2D1SolidColorBrush> brush;
        if (FAILED(rt->CreateSolidColorBrush(D2D1::ColorF(1.f, 1.f, 1.f, 1.f), &brush))) return;

        const double nowSec = monotonicSeconds();
        const float animAlpha = std::clamp(openAnim.alpha(nowSec), 0.f, 1.f);
        const float animScale = openAnim.scale(nowSec);
        const auto& pal = dotisle::tokens60::palette(options.dark);

        const float w = layout.widthDip;
        const float h = layout.heightDip;
        const D2D1_RECT_F shellRc = D2D1::RectF(1.f, 1.f, w - 1.f, h - 1.f);
        const float outerRadius = 14.f;
        auto shell = dotisle::geometry::createD2DSquircle<ComPtr<ID2D1PathGeometry>>(d2d.Get(), shellRc, outerRadius);

        rt->BeginDraw();
        rt->SetTransform(D2D1::Matrix3x2F::Identity());
        rt->Clear(D2D1::ColorF(0, 0, 0, 0));

        if (std::abs(animScale - 1.f) > 1e-4f) {
            rt->SetTransform(D2D1::Matrix3x2F::Scale(animScale, animScale, D2D1::Point2F(w * 0.5f, 0.f)));
        }

        if (shell) {
            brush->SetColor(rgbAlpha(pal.bgSurface, 0.98f * animAlpha));
            rt->FillGeometry(shell.Get(), brush.Get());
            brush->SetColor(rgbAlpha(pal.borderSurface.rgb, std::min(0.32f, pal.borderSurface.alpha) * animAlpha));
            rt->DrawGeometry(shell.Get(), brush.Get(), 1.f);
        } else {
            const D2D1_ROUNDED_RECT rr = D2D1::RoundedRect(shellRc, outerRadius, outerRadius);
            brush->SetColor(rgbAlpha(pal.bgSurface, 0.98f * animAlpha));
            rt->FillRoundedRectangle(rr, brush.Get());
            brush->SetColor(rgbAlpha(pal.borderSurface.rgb, std::min(0.32f, pal.borderSurface.alpha) * animAlpha));
            rt->DrawRoundedRectangle(rr, brush.Get(), 1.f);
        }

        auto fmtItem = makeFormat(kMenuFontSizeDip, DWRITE_FONT_WEIGHT_NORMAL);
        auto fmtCheck = makeFormat(12.5f, DWRITE_FONT_WEIGHT_SEMI_BOLD, DWRITE_TEXT_ALIGNMENT_CENTER);

        for (const auto& row : layout.rows) {
            if (row.separator) {
                brush->SetColor(rgbAlpha(pal.divider.rgb, (options.dark ? 0.14f : 0.12f) * animAlpha));
                rt->DrawLine(D2D1::Point2F(row.rect.left + 8.f, row.separatorY),
                             D2D1::Point2F(row.rect.right - 8.f, row.separatorY), brush.Get(), 1.f);
                continue;
            }
            if (row.itemIndex < 0 || static_cast<size_t>(row.itemIndex) >= items.size()) continue;
            const auto& item = items[static_cast<size_t>(row.itemIndex)];
            const D2D1_RECT_F rc = toD2dRect(row.rect);
            const bool isSelected = (nav.selectedIndex == row.itemIndex) && item.enabled;
            const bool isPressed = (pressedIndex == row.itemIndex) && item.enabled;

            if (isSelected || isPressed) {
                if (item.destructive) {
                    brush->SetColor(rgbAlpha(pal.semCritical, (isPressed ? 0.22f : 0.14f) * animAlpha));
                } else {
                    const auto bg = isPressed ? pal.bgRowActive : pal.bgRowHover;
                    brush->SetColor(rgbAlpha(bg.rgb, std::max(bg.alpha, isPressed ? 0.16f : 0.09f) * animAlpha));
                }
                rt->FillRoundedRectangle(D2D1::RoundedRect(rc, 8.f, 8.f), brush.Get());
            }

            const D2D1_RECT_F labelRc = D2D1::RectF(rc.left + 10.f, rc.top, rc.right - 26.f, rc.bottom);
            const uint32_t fgRgb = !item.enabled      ? pal.textTertiary
                                   : item.destructive ? pal.semCritical
                                                      : pal.textPrimary;
            const float fgAlpha = (item.enabled ? 1.f : 0.55f) * animAlpha;
            if (fmtItem) {
                brush->SetColor(rgbAlpha(fgRgb, fgAlpha));
                rt->DrawTextW(item.label.c_str(), static_cast<UINT32>(item.label.size()), fmtItem.Get(), labelRc,
                              brush.Get(), D2D1_DRAW_TEXT_OPTIONS_CLIP);
            }
            if (item.checked && fmtCheck) {
                brush->SetColor(rgbAlpha(pal.accent, animAlpha));
                const D2D1_RECT_F chkRc = D2D1::RectF(rc.right - 24.f, rc.top, rc.right - 6.f, rc.bottom);
                rt->DrawTextW(L"\u2713", 1, fmtCheck.Get(), chkRc, brush.Get(), D2D1_DRAW_TEXT_OPTIONS_CLIP);
            }
        }

        if (keyboardFocused && nav.selectedIndex >= 0) {
            if (auto focusedOpt = uia.state().focusedNode(); focusedOpt && !focusedOpt->bounds.empty()) {
                a11y::drawFocusRing(rt.Get(), brush.Get(), focusedOpt->bounds, focusedOpt->cornerRadius,
                                    a11y::cachedSystemFocusRingStyle());
            }
        }

        rt->SetTransform(D2D1::Matrix3x2F::Identity());
        if (FAILED(rt->EndDraw())) return;

        pixels.resize(static_cast<size_t>(winPxW) * winPxH * 4);
        if (SUCCEEDED(bmp->CopyPixels(nullptr, winPxW * 4, static_cast<UINT>(pixels.size()), pixels.data()))) {
            presentLayered(hwnd, winX, winY, winPxW, winPxH, pixels);
        }
    }

    void complete(UINT cmdId) {
        if (finished) return;
        resultId = cmdId;
        finished = true;
        if (hwnd) {
            KillTimer(hwnd, kMenuAnimTimerId);
            uia.state().exitFocusMode();
            uia.disconnect();
            ShowWindow(hwnd, SW_HIDE);
        }
    }

    static LRESULT CALLBACK wndProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
        if (msg == WM_NCCREATE) {
            auto* cs = reinterpret_cast<CREATESTRUCTW*>(lp);
            SetWindowLongPtrW(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(cs->lpCreateParams));
            return TRUE;
        }
        auto* self = reinterpret_cast<MenuSession*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
        if (!self) return DefWindowProcW(hwnd, msg, wp, lp);

        if (msg == WM_GETOBJECT) {
            LRESULT out = 0;
            if (self->uia.handleGetObject(hwnd, wp, lp, out)) return out;
        }

        switch (msg) {
        case WM_ERASEBKGND:
            return 1;
        case WM_SETCURSOR: {
            if (LOWORD(lp) == HTCLIENT) {
                SetCursor(LoadCursorW(nullptr, self->nav.selectedIndex >= 0 ? IDC_HAND : IDC_ARROW));
                return TRUE;
            }
            break;
        }
        case WM_MOUSEMOVE: {
            if (!self->trackingMouse) {
                TRACKMOUSEEVENT tme{sizeof(tme), TME_LEAVE, hwnd, 0};
                TrackMouseEvent(&tme);
                self->trackingMouse = true;
            }
            const float dipX = static_cast<float>(GET_X_LPARAM(lp)) / self->dpiScale;
            const float dipY = static_cast<float>(GET_Y_LPARAM(lp)) / self->dpiScale;
            const int hit = self->layout.hitTest(dipX, dipY);
            if (hit != self->nav.selectedIndex) {
                self->nav.selectedIndex = hit;
                self->keyboardFocused = false;
                self->render();
            }
            return 0;
        }
        case WM_MOUSELEAVE:
            self->trackingMouse = false;
            if (!self->keyboardFocused && self->nav.selectedIndex != -1) {
                self->nav.selectedIndex = -1;
                self->pressedIndex = -1;
                self->render();
            }
            return 0;
        case WM_LBUTTONDOWN:
        case WM_RBUTTONDOWN: {
            const float dipX = static_cast<float>(GET_X_LPARAM(lp)) / self->dpiScale;
            const float dipY = static_cast<float>(GET_Y_LPARAM(lp)) / self->dpiScale;
            const int hit = self->layout.hitTest(dipX, dipY);
            if (hit >= 0) {
                self->nav.selectedIndex = hit;
                self->pressedIndex = hit;
                self->render();
            } else {
                self->complete(0u);
            }
            return 0;
        }
        case WM_LBUTTONUP:
        case WM_RBUTTONUP: {
            const float dipX = static_cast<float>(GET_X_LPARAM(lp)) / self->dpiScale;
            const float dipY = static_cast<float>(GET_Y_LPARAM(lp)) / self->dpiScale;
            const int hit = self->layout.hitTest(dipX, dipY);
            self->pressedIndex = -1;
            if (hit >= 0 && FloatingMenuNavState::isSelectable(self->items, hit)) {
                self->complete(self->items[static_cast<size_t>(hit)].id);
            } else {
                self->render();
            }
            return 0;
        }
        case WM_KEYDOWN:
            if (wp == VK_ESCAPE) {
                self->complete(0u);
                return 0;
            }
            if (wp == VK_DOWN || wp == VK_TAB) {
                const bool shift = (wp == VK_TAB) && ((GetKeyState(VK_SHIFT) & 0x8000) != 0);
                self->nav.move(self->items, shift ? -1 : 1);
                self->keyboardFocused = true;
                self->syncFocusToSelected(true);
                self->render();
                return 0;
            }
            if (wp == VK_UP) {
                self->nav.move(self->items, -1);
                self->keyboardFocused = true;
                self->syncFocusToSelected(true);
                self->render();
                return 0;
            }
            if (wp == VK_HOME) {
                self->nav.selectFirst(self->items);
                self->keyboardFocused = true;
                self->syncFocusToSelected(true);
                self->render();
                return 0;
            }
            if (wp == VK_END) {
                self->nav.selectLast(self->items);
                self->keyboardFocused = true;
                self->syncFocusToSelected(true);
                self->render();
                return 0;
            }
            if (wp == VK_RETURN || wp == VK_SPACE) {
                if (const unsigned cmd = self->nav.activeCommandId(self->items); cmd != 0u) {
                    self->complete(cmd);
                }
                return 0;
            }
            return 0;
        case WM_TIMER:
            if (wp == kMenuAnimTimerId) {
                const double nowSec = monotonicSeconds();
                self->openAnim.settleIfDone(nowSec);
                self->render();
                if (!self->openAnim.active(nowSec)) {
                    KillTimer(hwnd, kMenuAnimTimerId);
                }
                return 0;
            }
            break;
        case WM_DPICHANGED: {
            const UINT newDpi = HIWORD(wp);
            if (newDpi > 0) {
                self->dpiScale = static_cast<float>(newDpi) / 96.f;
                self->updateBounds();
                self->syncUia();
                self->render();
            }
            return 0;
        }
        case WM_ACTIVATE:
            if (LOWORD(wp) == WA_INACTIVE) {
                self->complete(0u);
            }
            return 0;
        case WM_CANCELMODE:
        case WM_KILLFOCUS:
            self->complete(0u);
            return 0;
        case WM_DESTROY:
            KillTimer(hwnd, kMenuAnimTimerId);
            self->hwnd = nullptr;
            return 0;
        default:
            break;
        }
        return DefWindowProcW(hwnd, msg, wp, lp);
    }
};

void ensureMenuClassRegistered() {
    static bool registered = false;
    if (registered) return;
    WNDCLASSEXW wc{sizeof(wc)};
    wc.lpfnWndProc = MenuSession::wndProc;
    wc.hInstance = GetModuleHandleW(nullptr);
    wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    wc.lpszClassName = kMenuWindowClass;
    if (RegisterClassExW(&wc) || GetLastError() == ERROR_CLASS_ALREADY_EXISTS) {
        registered = true;
    }
}

} // namespace

UINT showFloatingMenu(HWND owner, POINT anchor, const std::vector<FloatingMenuItem>& items,
                      const FloatingMenuOptions& options) {
    if (items.empty()) return 0u;
    ensureMenuClassRegistered();

    MenuSession session{};
    session.owner = owner;
    session.anchor = anchor;
    session.options = options;
    session.items = items;
    session.priorForeground = GetForegroundWindow();
    if (!session.initGraphics()) return 0u;

    session.dpiScale = static_cast<float>(dpiForMonitorAt(anchor)) / 96.f;
    session.updateBounds();

    const DWORD exStyle = WS_EX_LAYERED | WS_EX_TOPMOST | WS_EX_TOOLWINDOW;
    session.hwnd = CreateWindowExW(exStyle, kMenuWindowClass, L"", WS_POPUP, session.winX, session.winY,
                                   static_cast<int>(session.winPxW), static_cast<int>(session.winPxH), owner, nullptr,
                                   GetModuleHandleW(nullptr), &session);
    if (!session.hwnd) return 0u;

    const double nowSec = monotonicSeconds();
    session.openAnim.startOpen(nowSec, options.animationEnabled, options.reduceMotionEnabled,
                               options.persistentReducedMotion);
    session.syncUia();
    session.uia.state().enterFocusMode();
    session.render();

    ShowWindow(session.hwnd, SW_SHOW);
    SetForegroundWindow(session.hwnd);
    SetFocus(session.hwnd);
    if (session.openAnim.active(nowSec)) {
        SetTimer(session.hwnd, kMenuAnimTimerId, 16u, nullptr);
    }

    MSG msg{};
    while (!session.finished && GetMessageW(&msg, nullptr, 0, 0) > 0) {
        if (msg.message == WM_QUIT) {
            PostQuitMessage(static_cast<int>(msg.wParam));
            break;
        }
        TranslateMessage(&msg);
        DispatchMessageW(&msg);
    }

    if (session.hwnd && IsWindow(session.hwnd)) {
        DestroyWindow(session.hwnd);
    }
    if (owner && IsWindow(owner)) {
        PostMessageW(owner, WM_NULL, 0, 0);
    }
    return session.resultId;
}

} // namespace island::floating_menu

#endif // _WIN32
