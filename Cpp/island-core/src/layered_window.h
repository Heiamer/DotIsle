#pragma once
#include <windows.h>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <vector>

namespace island {

inline void presentLayered(HWND hwnd, int x, int y, UINT w, UINT h, const std::vector<uint8_t>& bgra) {
    if (!hwnd || w == 0 || h == 0 || bgra.size() < static_cast<size_t>(w) * h * 4) return;
    HDC screenDc = GetDC(nullptr);
    if (!screenDc) return;
    struct ScreenDcGuard {
        HDC dc;
        ~ScreenDcGuard() {
            if (dc) ReleaseDC(nullptr, dc);
        }
    } screenGuard{screenDc};

    HDC memDc = CreateCompatibleDC(screenDc);
    if (!memDc) return;
    struct MemDcGuard {
        HDC dc;
        ~MemDcGuard() {
            if (dc) DeleteDC(dc);
        }
    } memGuard{memDc};

    BITMAPINFO bmi{};
    bmi.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
    bmi.bmiHeader.biWidth = static_cast<LONG>(w);
    bmi.bmiHeader.biHeight = -static_cast<LONG>(h);
    bmi.bmiHeader.biPlanes = 1;
    bmi.bmiHeader.biBitCount = 32;
    bmi.bmiHeader.biCompression = BI_RGB;
    void* bits = nullptr;
    HBITMAP dib = CreateDIBSection(screenDc, &bmi, DIB_RGB_COLORS, &bits, nullptr, 0);
    if (!dib) return;
    struct DibGuard {
        HBITMAP bmp;
        ~DibGuard() {
            if (bmp) DeleteObject(bmp);
        }
    } dibGuard{dib};

    if (bits) {
        std::memcpy(bits, bgra.data(), static_cast<size_t>(w) * h * 4);
        HGDIOBJ old = SelectObject(memDc, dib);
        POINT ptDst{x, y};
        SIZE sz{static_cast<LONG>(w), static_cast<LONG>(h)};
        POINT ptSrc{0, 0};
        BLENDFUNCTION bf{AC_SRC_OVER, 0, 255, AC_SRC_ALPHA};
        UpdateLayeredWindow(hwnd, screenDc, &ptDst, &sz, memDc, &ptSrc, 0, &bf, ULW_ALPHA);
        SelectObject(memDc, old);
    }
}

} // namespace island
