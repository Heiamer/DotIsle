#pragma once
// 现代 Direct2D + DirectWrite 自绘圆角输入浮层（薄 Win32 外壳，取代老式模板对话框）。
#ifdef _WIN32

#include "modern_ui_core.h"
#include "modern_popup_menu.h"
#include <windows.h>
#include <windowsx.h>
#include <d2d1.h>
#include <dwmapi.h>
#include <dwrite.h>
#include <wincodec.h>
#include <wrl/client.h>
#include <algorithm>
#include <cmath>
#include <functional>
#include <memory>
#include <string>
#include <vector>

namespace island::modern_ui {

struct InputPopupConfig {
    std::wstring windowTitle;
    std::wstring promptText;
    std::wstring initialText;
    std::wstring statusText;
    std::wstring cancelLabel = L"取消";
    std::wstring primaryLabel = L"确定";
    int editControlId = 111;
    int statusControlId = 112;
    int maxLength = 512;
    float widthDip = 420.f;
    float heightDip = 196.f;
    bool useCursorAnchor = false;
    POINT anchorPoint{0, 0};
    bool topmost = true;
    bool selectAllOnShow = false;
    std::function<void()> onSubmit;
    std::function<void()> onTextChanged;
    std::function<void()> onDestroyed;
};

class ModernInputPopup {
public:
    ModernInputPopup() = default;
    ~ModernInputPopup() { close(); }

    ModernInputPopup(const ModernInputPopup&) = delete;
    ModernInputPopup& operator=(const ModernInputPopup&) = delete;

    HWND create(InputPopupConfig cfg, bool showNow) {
        close();
        config_ = std::move(cfg);
        light_ = detail::querySystemLightTheme();
        layout_ = computeInputPopupLayout(config_.widthDip, config_.heightDip);

        POINT refPt = config_.anchorPoint;
        if (!config_.useCursorAnchor) {
            GetCursorPos(&refPt);
        }
        HMONITOR mon = MonitorFromPoint(refPt, MONITOR_DEFAULTTONEAREST);
        MONITORINFO mi{sizeof(mi)};
        RECT work{0, 0, GetSystemMetrics(SM_CXSCREEN), GetSystemMetrics(SM_CYSCREEN)};
        if (mon && GetMonitorInfoW(mon, &mi)) {
            work = mi.rcWork;
        }

        // 先按主屏 DPI 估算，创建后再按 GetDpiForWindow 精确校正。
        HDC screenDc = GetDC(nullptr);
        const int sysDpi = screenDc ? GetDeviceCaps(screenDc, LOGPIXELSX) : 96;
        if (screenDc) ReleaseDC(nullptr, screenDc);
        dpiScale_ = static_cast<float>(std::max(96, sysDpi)) / 96.f;

        const int pxW = static_cast<int>(std::lround(layout_.width * dpiScale_));
        const int pxH = static_cast<int>(std::lround(layout_.height * dpiScale_));
        PointI pos{};
        if (config_.useCursorAnchor) {
            pos = clampPopupToWorkArea(config_.anchorPoint.x, config_.anchorPoint.y, pxW, pxH,
                                       work.left, work.top, work.right, work.bottom);
        } else {
            pos.x = static_cast<int>(work.left) + std::max<int>(0, (static_cast<int>(work.right - work.left) - pxW) / 2);
            pos.y = static_cast<int>(work.top) + std::max<int>(0, (static_cast<int>(work.bottom - work.top) - pxH) / 2);
        }

        static constexpr wchar_t kClassName[] = L"DotIsleModernInputPopup";
        HINSTANCE hInst = GetModuleHandleW(nullptr);
        WNDCLASSEXW wc{sizeof(wc)};
        if (!GetClassInfoExW(hInst, kClassName, &wc)) {
            wc.style = CS_HREDRAW | CS_VREDRAW | CS_DROPSHADOW;
            wc.lpfnWndProc = &ModernInputPopup::wndProc;
            wc.hInstance = hInst;
            wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
            wc.lpszClassName = kClassName;
            RegisterClassExW(&wc);
        }

        const DWORD exStyle = WS_EX_TOOLWINDOW | (config_.topmost ? WS_EX_TOPMOST : 0);
        hwnd_ = CreateWindowExW(
            exStyle,
            kClassName,
            config_.windowTitle.c_str(),
            WS_POPUP | WS_CLIPCHILDREN,
            pos.x, pos.y, pxW, pxH,
            nullptr,
            nullptr,
            hInst,
            this);
        if (!hwnd_) return nullptr;

        const UINT winDpi = GetDpiForWindow(hwnd_);
        if (winDpi >= 96) {
            dpiScale_ = static_cast<float>(winDpi) / 96.f;
            const int realW = static_cast<int>(std::lround(layout_.width * dpiScale_));
            const int realH = static_cast<int>(std::lround(layout_.height * dpiScale_));
            PointI realPos = pos;
            if (config_.useCursorAnchor) {
                realPos = clampPopupToWorkArea(config_.anchorPoint.x, config_.anchorPoint.y, realW, realH,
                                               work.left, work.top, work.right, work.bottom);
            } else {
                realPos.x = static_cast<int>(work.left) + std::max<int>(0, (static_cast<int>(work.right - work.left) - realW) / 2);
                realPos.y = static_cast<int>(work.top) + std::max<int>(0, (static_cast<int>(work.bottom - work.top) - realH) / 2);
            }
            SetWindowPos(hwnd_, config_.topmost ? HWND_TOPMOST : nullptr,
                         realPos.x, realPos.y, realW, realH,
                         SWP_NOACTIVATE | (config_.topmost ? 0 : SWP_NOZORDER));
        }

        detail::applyDwmRoundedAndTheme(hwnd_, light_);
        createChildControls();

        if (showNow) {
            show();
        }
        return hwnd_;
    }

    void show() {
        if (!hwnd_) return;
        SetWindowPos(hwnd_, config_.topmost ? HWND_TOPMOST : HWND_TOP,
                     0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_SHOWWINDOW);
        SetForegroundWindow(hwnd_);
        if (editHwnd_) {
            SetFocus(editHwnd_);
            if (config_.selectAllOnShow) {
                SendMessageW(editHwnd_, EM_SETSEL, 0, -1);
            }
        }
        InvalidateRect(hwnd_, nullptr, FALSE);
    }

    void close() {
        if (hwnd_) {
            HWND target = hwnd_;
            hwnd_ = nullptr;
            DestroyWindow(target);
        }
    }

    HWND hwnd() const noexcept { return hwnd_; }
    HWND editHwnd() const noexcept { return editHwnd_; }

    std::wstring text() const {
        if (!editHwnd_) return {};
        const int len = GetWindowTextLengthW(editHwnd_);
        if (len <= 0) return {};
        std::wstring buf(static_cast<size_t>(len) + 1, L'\0');
        const int copied = GetWindowTextW(editHwnd_, buf.data(), len + 1);
        buf.resize(static_cast<size_t>(std::max(0, copied)));
        return buf;
    }

    void setText(const std::wstring& value) {
        if (editHwnd_) {
            SetWindowTextW(editHwnd_, value.c_str());
        }
    }

    void setStatusText(const std::wstring& value) {
        config_.statusText = value;
        if (statusHwnd_) {
            SetWindowTextW(statusHwnd_, value.c_str());
        }
        if (hwnd_) InvalidateRect(hwnd_, nullptr, FALSE);
    }

    void setPrimaryLabel(const std::wstring& value) {
        config_.primaryLabel = value;
        if (hwnd_) InvalidateRect(hwnd_, nullptr, FALSE);
    }

    void setBusy(bool busy) {
        busy_ = busy;
        if (editHwnd_) EnableWindow(editHwnd_, busy ? FALSE : TRUE);
        if (hwnd_) InvalidateRect(hwnd_, nullptr, FALSE);
    }

    bool isBusy() const noexcept { return busy_; }

    void focusPrimaryOrInput(bool focusInput) {
        if (!hwnd_ || !IsWindowVisible(hwnd_)) return;
        if (focusInput && editHwnd_) {
            SetFocus(editHwnd_);
        } else {
            SetFocus(hwnd_);
        }
    }

    bool translateMessage(MSG& msg) {
        if (!hwnd_) return false;
        if (msg.hwnd != hwnd_ && (!editHwnd_ || msg.hwnd != editHwnd_)) return false;
        if (msg.message == WM_KEYDOWN) {
            if (msg.wParam == VK_ESCAPE) {
                close();
                return true;
            }
            if (msg.wParam == VK_RETURN) {
                triggerSubmit();
                return true;
            }
        }
        return false;
    }

private:
    InputPopupConfig config_{};
    InputPopupLayout layout_{};
    HWND hwnd_ = nullptr;
    HWND editHwnd_ = nullptr;
    HWND statusHwnd_ = nullptr;
    HFONT editFont_ = nullptr;
    HBRUSH editBgBrush_ = nullptr;
    WNDPROC origEditProc_ = nullptr;
    float dpiScale_ = 1.f;
    bool light_ = true;
    bool busy_ = false;
    InputPopupHit hoverHit_ = InputPopupHit::None;

    Microsoft::WRL::ComPtr<IWICImagingFactory> wic_;
    Microsoft::WRL::ComPtr<ID2D1Factory> d2d_;
    Microsoft::WRL::ComPtr<IDWriteFactory> dw_;
    Microsoft::WRL::ComPtr<IWICBitmap> wicBmp_;
    Microsoft::WRL::ComPtr<ID2D1RenderTarget> rt_;
    Microsoft::WRL::ComPtr<ID2D1SolidColorBrush> brush_;
    Microsoft::WRL::ComPtr<IDWriteTextFormat> titleFmt_;
    Microsoft::WRL::ComPtr<IDWriteTextFormat> promptFmt_;
    Microsoft::WRL::ComPtr<IDWriteTextFormat> statusFmt_;
    Microsoft::WRL::ComPtr<IDWriteTextFormat> btnFmt_;
    UINT bmpW_ = 0;
    UINT bmpH_ = 0;
    std::vector<uint8_t> pixels_;

    void triggerSubmit() {
        if (busy_) return;
        if (config_.onSubmit) {
            config_.onSubmit();
        }
    }

    void createChildControls() {
        HINSTANCE hInst = GetModuleHandleW(nullptr);
        const int ex = static_cast<int>(std::lround(layout_.inputInnerRect.left * dpiScale_));
        const int ey = static_cast<int>(std::lround(layout_.inputInnerRect.top * dpiScale_));
        const int ew = static_cast<int>(std::lround(layout_.inputInnerRect.width() * dpiScale_));
        const int eh = static_cast<int>(std::lround(layout_.inputInnerRect.height() * dpiScale_));

        editHwnd_ = CreateWindowExW(
            0, L"EDIT", config_.initialText.c_str(),
            WS_CHILD | WS_VISIBLE | WS_TABSTOP | ES_AUTOHSCROLL,
            ex, ey, ew, eh,
            hwnd_,
            reinterpret_cast<HMENU>(static_cast<INT_PTR>(config_.editControlId)),
            hInst,
            nullptr);
        if (editHwnd_) {
            SendMessageW(editHwnd_, EM_SETLIMITTEXT, static_cast<WPARAM>(config_.maxLength), 0);
            const int fontH = -static_cast<int>(std::lround(14.f * dpiScale_));
            editFont_ = CreateFontW(fontH, 0, 0, 0, FW_NORMAL, FALSE, FALSE, FALSE,
                                    DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS,
                                    CLEARTYPE_QUALITY, DEFAULT_PITCH | FF_SWISS, L"Microsoft YaHei UI");
            if (editFont_) {
                SendMessageW(editHwnd_, WM_SETFONT, reinterpret_cast<WPARAM>(editFont_), TRUE);
            }
            SetWindowLongPtrW(editHwnd_, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(this));
            origEditProc_ = reinterpret_cast<WNDPROC>(
                SetWindowLongPtrW(editHwnd_, GWLP_WNDPROC, reinterpret_cast<LONG_PTR>(&ModernInputPopup::editSubProc)));
        }

        const COLORREF inputBg = light_ ? RGB(0xff, 0xff, 0xff) : RGB(0x13, 0x17, 0x22);
        editBgBrush_ = CreateSolidBrush(inputBg);

        // 保留隐藏静态子控件以同步状态文案（供既有自动化/单元测试查询 GetDlgItem(hwnd, statusControlId)）
        if (config_.statusControlId > 0) {
            statusHwnd_ = CreateWindowExW(
                0, L"STATIC", config_.statusText.c_str(),
                WS_CHILD,
                0, 0, 0, 0,
                hwnd_,
                reinterpret_cast<HMENU>(static_cast<INT_PTR>(config_.statusControlId)),
                hInst,
                nullptr);
        }
    }

    void initResources() {
        if (!wic_) {
            CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&wic_));
        }
        if (!d2d_) {
            D2D1CreateFactory(D2D1_FACTORY_TYPE_SINGLE_THREADED, d2d_.GetAddressOf());
        }
        if (!dw_) {
            DWriteCreateFactory(DWRITE_FACTORY_TYPE_SHARED, __uuidof(IDWriteFactory),
                                reinterpret_cast<IUnknown**>(dw_.GetAddressOf()));
        }
        if (!rt_ && wic_ && d2d_ && hwnd_) {
            bmpW_ = static_cast<UINT>(std::max(1l, std::lround(layout_.width * dpiScale_)));
            bmpH_ = static_cast<UINT>(std::max(1l, std::lround(layout_.height * dpiScale_)));
            if (SUCCEEDED(wic_->CreateBitmap(bmpW_, bmpH_, GUID_WICPixelFormat32bppPBGRA, WICBitmapCacheOnLoad, &wicBmp_))) {
                auto props = D2D1::RenderTargetProperties(
                    D2D1_RENDER_TARGET_TYPE_SOFTWARE,
                    D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_PREMULTIPLIED),
                    96.f * dpiScale_, 96.f * dpiScale_);
                if (SUCCEEDED(d2d_->CreateWicBitmapRenderTarget(wicBmp_.Get(), props, &rt_))) {
                    rt_->SetAntialiasMode(D2D1_ANTIALIAS_MODE_PER_PRIMITIVE);
                    rt_->SetTextAntialiasMode(D2D1_TEXT_ANTIALIAS_MODE_CLEARTYPE);
                    rt_->CreateSolidColorBrush(D2D1::ColorF(0xffffffu, 1.f), &brush_);
                }
            }
        }
        if (dw_ && !titleFmt_) {
            dw_->CreateTextFormat(L"Microsoft YaHei UI", nullptr, DWRITE_FONT_WEIGHT_SEMI_BOLD,
                                  DWRITE_FONT_STYLE_NORMAL, DWRITE_FONT_STRETCH_NORMAL,
                                  14.5f, L"zh-CN", &titleFmt_);
            if (titleFmt_) titleFmt_->SetParagraphAlignment(DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
            dw_->CreateTextFormat(L"Microsoft YaHei UI", nullptr, DWRITE_FONT_WEIGHT_NORMAL,
                                  DWRITE_FONT_STYLE_NORMAL, DWRITE_FONT_STRETCH_NORMAL,
                                  12.f, L"zh-CN", &promptFmt_);
            if (promptFmt_) promptFmt_->SetParagraphAlignment(DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
            dw_->CreateTextFormat(L"Microsoft YaHei UI", nullptr, DWRITE_FONT_WEIGHT_NORMAL,
                                  DWRITE_FONT_STYLE_NORMAL, DWRITE_FONT_STRETCH_NORMAL,
                                  12.f, L"zh-CN", &statusFmt_);
            if (statusFmt_) {
                statusFmt_->SetWordWrapping(DWRITE_WORD_WRAPPING_WRAP);
                statusFmt_->SetParagraphAlignment(DWRITE_PARAGRAPH_ALIGNMENT_NEAR);
            }
            dw_->CreateTextFormat(L"Microsoft YaHei UI", nullptr, DWRITE_FONT_WEIGHT_SEMI_BOLD,
                                  DWRITE_FONT_STYLE_NORMAL, DWRITE_FONT_STRETCH_NORMAL,
                                  12.5f, L"zh-CN", &btnFmt_);
            if (btnFmt_) {
                btnFmt_->SetTextAlignment(DWRITE_TEXT_ALIGNMENT_CENTER);
                btnFmt_->SetParagraphAlignment(DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
            }
        }
    }

    void paint(HDC hdc) {
        initResources();
        if (!rt_ || !brush_ || !wicBmp_) return;

        const uint32_t bg = light_ ? 0xf7f9fcu : 0x191d27u;
        const uint32_t inputBg = light_ ? 0xffffffu : 0x131722u;
        const uint32_t borderCol = light_ ? 0xd2d8e4u : 0x343b4du;
        const uint32_t inputBorder = light_ ? 0xc2cbdau : 0x3d465cu;
        const uint32_t fg = light_ ? 0x151a24u : 0xf1f5f9u;
        const uint32_t muted = light_ ? 0x5c667au : 0x9aa4b8u;
        const uint32_t accent = light_ ? 0x2563ebu : 0x3b82f6u;
        const uint32_t accentHover = light_ ? 0x1d4ed8u : 0x60a5fau;
        const uint32_t secondaryBg = light_ ? 0xe9eef6u : 0x272d3cu;
        const uint32_t secondaryHover = light_ ? 0xdce3efu : 0x323a4du;

        rt_->BeginDraw();
        rt_->Clear(D2D1::ColorF(bg, 1.f));

        // 标题文字
        if (titleFmt_ && !config_.windowTitle.empty()) {
            brush_->SetColor(D2D1::ColorF(fg, 1.f));
            rt_->DrawTextW(config_.windowTitle.c_str(), static_cast<UINT32>(config_.windowTitle.size()),
                           titleFmt_.Get(),
                           D2D1::RectF(20.f, 8.f, layout_.closeRect.left - 8.f, 40.f),
                           brush_.Get());
        }

        // 关闭按钮
        if (hoverHit_ == InputPopupHit::Close) {
            brush_->SetColor(D2D1::ColorF(secondaryHover, 1.f));
            rt_->FillRoundedRectangle(
                D2D1::RoundedRect(D2D1::RectF(layout_.closeRect.left, layout_.closeRect.top,
                                              layout_.closeRect.right, layout_.closeRect.bottom), 6.f, 6.f),
                brush_.Get());
        }
        brush_->SetColor(D2D1::ColorF(muted, 1.f));
        const float cx = (layout_.closeRect.left + layout_.closeRect.right) * 0.5f;
        const float cy = (layout_.closeRect.top + layout_.closeRect.bottom) * 0.5f;
        rt_->DrawLine(D2D1::Point2F(cx - 4.5f, cy - 4.5f), D2D1::Point2F(cx + 4.5f, cy + 4.5f), brush_.Get(), 1.5f);
        rt_->DrawLine(D2D1::Point2F(cx + 4.5f, cy - 4.5f), D2D1::Point2F(cx - 4.5f, cy + 4.5f), brush_.Get(), 1.5f);

        // 提示行
        if (promptFmt_ && !config_.promptText.empty()) {
            brush_->SetColor(D2D1::ColorF(muted, 1.f));
            rt_->DrawTextW(config_.promptText.c_str(), static_cast<UINT32>(config_.promptText.size()),
                           promptFmt_.Get(),
                           D2D1::RectF(layout_.promptRect.left, layout_.promptRect.top,
                                       layout_.promptRect.right, layout_.promptRect.bottom),
                           brush_.Get());
        }

        // 输入框外框（内嵌原生无边框 EDIT 控件）
        const D2D1_ROUNDED_RECT inputBox = D2D1::RoundedRect(
            D2D1::RectF(layout_.inputOuterRect.left, layout_.inputOuterRect.top,
                        layout_.inputOuterRect.right, layout_.inputOuterRect.bottom),
            8.f, 8.f);
        brush_->SetColor(D2D1::ColorF(inputBg, 1.f));
        rt_->FillRoundedRectangle(inputBox, brush_.Get());
        brush_->SetColor(D2D1::ColorF(inputBorder, 1.f));
        rt_->DrawRoundedRectangle(inputBox, brush_.Get(), 1.f);

        // 状态与解析预览文本
        if (statusFmt_ && !config_.statusText.empty()) {
            brush_->SetColor(D2D1::ColorF(muted, 1.f));
            rt_->DrawTextW(config_.statusText.c_str(), static_cast<UINT32>(config_.statusText.size()),
                           statusFmt_.Get(),
                           D2D1::RectF(layout_.statusRect.left, layout_.statusRect.top,
                                       layout_.statusRect.right, layout_.statusRect.bottom),
                           brush_.Get());
        }

        // 取消按钮
        const D2D1_ROUNDED_RECT cancelBtn = D2D1::RoundedRect(
            D2D1::RectF(layout_.cancelRect.left, layout_.cancelRect.top,
                        layout_.cancelRect.right, layout_.cancelRect.bottom),
            8.f, 8.f);
        brush_->SetColor(D2D1::ColorF(hoverHit_ == InputPopupHit::Cancel ? secondaryHover : secondaryBg, 1.f));
        rt_->FillRoundedRectangle(cancelBtn, brush_.Get());
        if (btnFmt_) {
            brush_->SetColor(D2D1::ColorF(fg, 1.f));
            rt_->DrawTextW(config_.cancelLabel.c_str(), static_cast<UINT32>(config_.cancelLabel.size()),
                           btnFmt_.Get(), cancelBtn.rect, brush_.Get());
        }

        // 主操作按钮
        const D2D1_ROUNDED_RECT primaryBtn = D2D1::RoundedRect(
            D2D1::RectF(layout_.primaryRect.left, layout_.primaryRect.top,
                        layout_.primaryRect.right, layout_.primaryRect.bottom),
            8.f, 8.f);
        const uint32_t priCol = busy_
            ? secondaryBg
            : (hoverHit_ == InputPopupHit::Primary ? accentHover : accent);
        brush_->SetColor(D2D1::ColorF(priCol, 1.f));
        rt_->FillRoundedRectangle(primaryBtn, brush_.Get());
        if (btnFmt_) {
            brush_->SetColor(D2D1::ColorF(busy_ ? muted : 0xffffffu, 1.f));
            rt_->DrawTextW(config_.primaryLabel.c_str(), static_cast<UINT32>(config_.primaryLabel.size()),
                           btnFmt_.Get(), primaryBtn.rect, brush_.Get());
        }

        // 外框细描边
        brush_->SetColor(D2D1::ColorF(borderCol, 1.f));
        rt_->DrawRoundedRectangle(
            D2D1::RoundedRect(D2D1::RectF(0.5f, 0.5f, layout_.width - 0.5f, layout_.height - 0.5f), 10.f, 10.f),
            brush_.Get(), 1.f);

        rt_->EndDraw();

        const UINT stride = bmpW_ * 4;
        pixels_.resize(static_cast<size_t>(stride) * bmpH_);
        WICRect rc{0, 0, static_cast<INT>(bmpW_), static_cast<INT>(bmpH_)};
        if (SUCCEEDED(wicBmp_->CopyPixels(&rc, stride, static_cast<UINT>(pixels_.size()), pixels_.data()))) {
            BITMAPINFO bmi{};
            bmi.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
            bmi.bmiHeader.biWidth = static_cast<LONG>(bmpW_);
            bmi.bmiHeader.biHeight = -static_cast<LONG>(bmpH_);
            bmi.bmiHeader.biPlanes = 1;
            bmi.bmiHeader.biBitCount = 32;
            bmi.bmiHeader.biCompression = BI_RGB;
            StretchDIBits(hdc, 0, 0, static_cast<int>(bmpW_), static_cast<int>(bmpH_),
                          0, 0, static_cast<int>(bmpW_), static_cast<int>(bmpH_),
                          pixels_.data(), &bmi, DIB_RGB_COLORS, SRCCOPY);
        }
    }

    static LRESULT CALLBACK editSubProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
        auto* self = reinterpret_cast<ModernInputPopup*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
        if (self && msg == WM_KEYDOWN) {
            if (wp == VK_RETURN) {
                self->triggerSubmit();
                return 0;
            }
            if (wp == VK_ESCAPE) {
                self->close();
                return 0;
            }
        }
        if (self && self->origEditProc_) {
            return CallWindowProcW(self->origEditProc_, hwnd, msg, wp, lp);
        }
        return DefWindowProcW(hwnd, msg, wp, lp);
    }

    static LRESULT CALLBACK wndProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
        if (msg == WM_NCCREATE) {
            auto* cs = reinterpret_cast<CREATESTRUCTW*>(lp);
            SetWindowLongPtrW(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(cs->lpCreateParams));
            return TRUE;
        }
        auto* self = reinterpret_cast<ModernInputPopup*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
        if (!self) return DefWindowProcW(hwnd, msg, wp, lp);

        switch (msg) {
        case WM_PAINT: {
            PAINTSTRUCT ps{};
            HDC hdc = BeginPaint(hwnd, &ps);
            self->paint(hdc);
            EndPaint(hwnd, &ps);
            return 0;
        }
        case WM_ERASEBKGND:
            return 1;
        case WM_CTLCOLOREDIT: {
            HDC hdc = reinterpret_cast<HDC>(wp);
            SetTextColor(hdc, self->light_ ? RGB(0x15, 0x1a, 0x24) : RGB(0xf1, 0xf5, 0xf9));
            SetBkColor(hdc, self->light_ ? RGB(0xff, 0xff, 0xff) : RGB(0x13, 0x17, 0x22));
            return reinterpret_cast<LRESULT>(self->editBgBrush_);
        }
        case WM_NCHITTEST: {
            POINT pt{GET_X_LPARAM(lp), GET_Y_LPARAM(lp)};
            ScreenToClient(hwnd, &pt);
            const float x = static_cast<float>(pt.x) / self->dpiScale_;
            const float y = static_cast<float>(pt.y) / self->dpiScale_;
            if (hitTestInputPopup(self->layout_, x, y) == InputPopupHit::HeaderDrag) {
                return HTCAPTION;
            }
            return HTCLIENT;
        }
        case WM_MOUSEMOVE: {
            const float x = static_cast<float>(GET_X_LPARAM(lp)) / self->dpiScale_;
            const float y = static_cast<float>(GET_Y_LPARAM(lp)) / self->dpiScale_;
            const InputPopupHit hit = hitTestInputPopup(self->layout_, x, y);
            if (hit != self->hoverHit_) {
                self->hoverHit_ = hit;
                InvalidateRect(hwnd, nullptr, FALSE);
            }
            TRACKMOUSEEVENT tme{sizeof(tme), TME_LEAVE, hwnd, 0};
            TrackMouseEvent(&tme);
            return 0;
        }
        case WM_MOUSELEAVE:
            if (self->hoverHit_ != InputPopupHit::None) {
                self->hoverHit_ = InputPopupHit::None;
                InvalidateRect(hwnd, nullptr, FALSE);
            }
            return 0;
        case WM_LBUTTONUP: {
            const float x = static_cast<float>(GET_X_LPARAM(lp)) / self->dpiScale_;
            const float y = static_cast<float>(GET_Y_LPARAM(lp)) / self->dpiScale_;
            const InputPopupHit hit = hitTestInputPopup(self->layout_, x, y);
            if (hit == InputPopupHit::Close || hit == InputPopupHit::Cancel) {
                self->close();
            } else if (hit == InputPopupHit::Primary) {
                self->triggerSubmit();
            } else if (hit == InputPopupHit::Input && self->editHwnd_) {
                SetFocus(self->editHwnd_);
            }
            return 0;
        }
        case WM_COMMAND: {
            const WORD id = LOWORD(wp);
            const WORD notify = HIWORD(wp);
            if (id == IDCANCEL) {
                self->close();
                return 0;
            }
            if (id == IDOK) {
                self->triggerSubmit();
                return 0;
            }
            if (id == static_cast<WORD>(self->config_.editControlId) && notify == EN_CHANGE) {
                if (self->config_.onTextChanged) {
                    self->config_.onTextChanged();
                }
                return 0;
            }
            return 0;
        }
        case WM_KEYDOWN:
            if (wp == VK_ESCAPE) {
                self->close();
                return 0;
            }
            if (wp == VK_RETURN) {
                self->triggerSubmit();
                return 0;
            }
            return 0;
        case WM_CLOSE:
            self->close();
            return 0;
        case WM_NCDESTROY:
            if (self->editFont_) {
                DeleteObject(self->editFont_);
                self->editFont_ = nullptr;
            }
            if (self->editBgBrush_) {
                DeleteObject(self->editBgBrush_);
                self->editBgBrush_ = nullptr;
            }
            self->editHwnd_ = nullptr;
            self->statusHwnd_ = nullptr;
            self->hwnd_ = nullptr;
            self->rt_.Reset();
            self->wicBmp_.Reset();
            self->brush_.Reset();
            if (self->config_.onDestroyed) {
                auto cb = std::move(self->config_.onDestroyed);
                cb();
            }
            return 0;
        }
        return DefWindowProcW(hwnd, msg, wp, lp);
    }
};

} // namespace island::modern_ui

#endif // _WIN32
