#pragma once
#include <algorithm>
#include <cmath>
#include <cstdint>
#ifdef _WIN32
#include <windows.h>
#endif

namespace island {

inline float clampTextScale(float scale) {
    if (!std::isfinite(scale) || scale < 1.f) return 1.f;
    if (scale > 2.f) return 2.f;
    return scale;
}

#ifdef _WIN32
inline float querySystemTextScaleRegistry() {
    DWORD pct = 100;
    DWORD sz = sizeof(pct);
    if (RegGetValueW(HKEY_CURRENT_USER, L"Software\\Microsoft\\Accessibility", L"TextScaleFactor", RRF_RT_REG_DWORD,
                     nullptr, &pct, &sz) == ERROR_SUCCESS &&
        pct >= 100 && pct <= 225) {
        return clampTextScale(static_cast<float>(pct) / 100.f);
    }
    return 1.f;
}

inline RECT currentMonitorWorkArea(HWND hwnd) {
    RECT wa{};
    MONITORINFO mi{sizeof(mi)};
    HMONITOR mon = hwnd ? MonitorFromWindow(hwnd, MONITOR_DEFAULTTONEAREST) : nullptr;
    if (mon && GetMonitorInfoW(mon, &mi)) {
        wa = mi.rcWork;
    } else {
        SystemParametersInfoW(SPI_GETWORKAREA, 0, &wa, 0);
    }
    return wa;
}

inline void clampWindowToWorkArea(HWND hwnd, int& x, int& y, int& w, int& h, int marginPx = 16) {
    const RECT wa = currentMonitorWorkArea(hwnd);
    const int maxW = std::max(200, static_cast<int>(wa.right - wa.left) - marginPx * 2);
    const int maxH = std::max(160, static_cast<int>(wa.bottom - wa.top) - marginPx * 2);
    w = std::clamp(w, 200, maxW);
    h = std::clamp(h, 160, maxH);
    const int minX = wa.left + marginPx;
    const int minY = wa.top + marginPx;
    const int maxX = std::max(minX, static_cast<int>(wa.right) - marginPx - w);
    const int maxY = std::max(minY, static_cast<int>(wa.bottom) - marginPx - h);
    x = std::clamp(x, minX, maxX);
    y = std::clamp(y, minY, maxY);
}
#endif

} // namespace island

#if defined(_WIN32) && defined(WINRT_Windows_UI_ViewManagement_H)
#include <winrt/Windows.Foundation.h>
#include <optional>
namespace island {

inline float querySystemTextScale() {
    try {
        winrt::Windows::UI::ViewManagement::UISettings settings;
        return clampTextScale(static_cast<float>(settings.TextScaleFactor()));
    } catch (...) {
        return querySystemTextScaleRegistry();
    }
}

struct TextScaleSubscription {
    std::optional<winrt::Windows::UI::ViewManagement::UISettings> settings;
    winrt::event_token token{};
    bool active = false;

    float start(HWND hwnd, UINT notifyMsg) {
        stop();
        try {
            settings.emplace();
            float scale = clampTextScale(static_cast<float>(settings->TextScaleFactor()));
            if (hwnd && notifyMsg != 0) {
                token = settings->TextScaleFactorChanged([hwnd, notifyMsg](auto const&, auto const&) {
                    if (IsWindow(hwnd)) {
                        PostMessageW(hwnd, notifyMsg, 0, 0);
                    }
                });
                active = true;
            }
            return scale;
        } catch (...) {
            settings.reset();
            active = false;
            return querySystemTextScaleRegistry();
        }
    }

    float current() const {
        if (settings) {
            try {
                return clampTextScale(static_cast<float>(settings->TextScaleFactor()));
            } catch (...) {}
        }
        return querySystemTextScaleRegistry();
    }

    void stop() {
        if (settings && active) {
            try {
                settings->TextScaleFactorChanged(token);
            } catch (...) {}
        }
        active = false;
        settings.reset();
    }

    ~TextScaleSubscription() { stop(); }
};

} // namespace island
#endif
