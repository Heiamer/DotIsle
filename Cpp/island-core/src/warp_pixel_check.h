#pragma once

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <vector>

namespace island::warp_pixel {

struct PixelRegion {
    uint32_t x = 0;
    uint32_t y = 0;
    uint32_t width = 0;
    uint32_t height = 0;
};

struct RegionMetrics {
    uint64_t totalPixels = 0;
    uint64_t nonTransparentPixels = 0;
    uint64_t visibleColorPixels = 0;
    uint8_t maxAlpha = 0;
    uint8_t maxChannel = 0;
    double meanAlpha = 0.0;
    double meanLuma = 0.0;
    double lumaVariance = 0.0;
    bool validBounds = false;
};

struct SurfaceCheckResult {
    bool nonBlank = false;
    bool hasOpaqueCore = false;
    bool hasColorDetail = false;
    bool cornersTransparent = false;
    RegionMetrics full;
    RegionMetrics focus;
    RegionMetrics corners;
};

inline RegionMetrics analyzeBgraRegion(const uint8_t* bgra,
                                       uint32_t surfaceWidth,
                                       uint32_t surfaceHeight,
                                       PixelRegion region,
                                       uint8_t alphaThreshold = 8u) noexcept {
    RegionMetrics out{};
    if (!bgra || surfaceWidth == 0 || surfaceHeight == 0) return out;
    if (region.x >= surfaceWidth || region.y >= surfaceHeight) return out;
    const uint32_t xEnd = std::min(surfaceWidth, region.x + region.width);
    const uint32_t yEnd = std::min(surfaceHeight, region.y + region.height);
    if (xEnd <= region.x || yEnd <= region.y) return out;

    out.validBounds = true;
    double alphaSum = 0.0;
    double lumaSum = 0.0;
    double lumaSqSum = 0.0;

    for (uint32_t y = region.y; y < yEnd; ++y) {
        const std::size_t rowBase = static_cast<std::size_t>(y) * static_cast<std::size_t>(surfaceWidth) * 4u;
        for (uint32_t x = region.x; x < xEnd; ++x) {
            const std::size_t idx = rowBase + static_cast<std::size_t>(x) * 4u;
            const uint8_t b = bgra[idx + 0];
            const uint8_t g = bgra[idx + 1];
            const uint8_t r = bgra[idx + 2];
            const uint8_t a = bgra[idx + 3];

            ++out.totalPixels;
            if (a > out.maxAlpha) out.maxAlpha = a;
            const uint8_t hi = std::max({r, g, b});
            if (hi > out.maxChannel) out.maxChannel = hi;
            alphaSum += static_cast<double>(a);

            if (a >= alphaThreshold) {
                ++out.nonTransparentPixels;
                if (hi >= 12u) {
                    ++out.visibleColorPixels;
                }
                const double luma = 0.2126 * static_cast<double>(r) +
                                    0.7152 * static_cast<double>(g) +
                                    0.0722 * static_cast<double>(b);
                lumaSum += luma;
                lumaSqSum += luma * luma;
            }
        }
    }

    if (out.totalPixels > 0) {
        out.meanAlpha = alphaSum / static_cast<double>(out.totalPixels);
    }
    if (out.nonTransparentPixels > 0) {
        const double n = static_cast<double>(out.nonTransparentPixels);
        out.meanLuma = lumaSum / n;
        const double var = (lumaSqSum / n) - (out.meanLuma * out.meanLuma);
        out.lumaVariance = var > 0.0 ? var : 0.0;
    }
    return out;
}

inline RegionMetrics analyzeBgraCorners(const uint8_t* bgra,
                                        uint32_t surfaceWidth,
                                        uint32_t surfaceHeight,
                                        uint32_t cornerSize = 4u) noexcept {
    RegionMetrics combined{};
    if (!bgra || surfaceWidth < cornerSize * 2u || surfaceHeight < cornerSize * 2u) {
        return combined;
    }
    const PixelRegion regions[4] = {
        {0u, 0u, cornerSize, cornerSize},
        {surfaceWidth - cornerSize, 0u, cornerSize, cornerSize},
        {0u, surfaceHeight - cornerSize, cornerSize, cornerSize},
        {surfaceWidth - cornerSize, surfaceHeight - cornerSize, cornerSize, cornerSize},
    };
    combined.validBounds = true;
    double alphaWeighted = 0.0;
    for (const auto& reg : regions) {
        const auto m = analyzeBgraRegion(bgra, surfaceWidth, surfaceHeight, reg, 8u);
        combined.totalPixels += m.totalPixels;
        combined.nonTransparentPixels += m.nonTransparentPixels;
        combined.visibleColorPixels += m.visibleColorPixels;
        combined.maxAlpha = std::max(combined.maxAlpha, m.maxAlpha);
        combined.maxChannel = std::max(combined.maxChannel, m.maxChannel);
        alphaWeighted += m.meanAlpha * static_cast<double>(m.totalPixels);
    }
    if (combined.totalPixels > 0) {
        combined.meanAlpha = alphaWeighted / static_cast<double>(combined.totalPixels);
    }
    return combined;
}

inline SurfaceCheckResult evaluateRenderedSurface(const std::vector<uint8_t>& bgra,
                                                  uint32_t surfaceWidth,
                                                  uint32_t surfaceHeight,
                                                  PixelRegion focusRegion,
                                                  uint64_t minOpaquePixels = 64u) noexcept {
    SurfaceCheckResult res{};
    const std::size_t expectedBytes =
        static_cast<std::size_t>(surfaceWidth) * static_cast<std::size_t>(surfaceHeight) * 4u;
    if (surfaceWidth == 0 || surfaceHeight == 0 || bgra.size() != expectedBytes) {
        return res;
    }

    res.full = analyzeBgraRegion(bgra.data(), surfaceWidth, surfaceHeight,
                                 PixelRegion{0u, 0u, surfaceWidth, surfaceHeight}, 8u);
    res.focus = analyzeBgraRegion(bgra.data(), surfaceWidth, surfaceHeight, focusRegion, 8u);
    res.corners = analyzeBgraCorners(bgra.data(), surfaceWidth, surfaceHeight, 4u);

    res.nonBlank = res.full.nonTransparentPixels >= minOpaquePixels && res.full.maxAlpha >= 120u;
    res.hasOpaqueCore = res.focus.validBounds &&
                        res.focus.nonTransparentPixels >= minOpaquePixels &&
                        res.focus.maxAlpha >= 150u;
    res.hasColorDetail = res.focus.visibleColorPixels >= (minOpaquePixels / 2u) &&
                         res.focus.maxChannel >= 24u;
    res.cornersTransparent = res.corners.validBounds && res.corners.maxAlpha <= 16u;
    return res;
}

inline uint32_t expectedPhysicalPixels(float dipSize, uint32_t dpi) noexcept {
    if (dipSize <= 0.0f || dpi == 0u) return 0u;
    const double scaled = static_cast<double>(dipSize) * (static_cast<double>(dpi) / 96.0);
    return static_cast<uint32_t>(std::ceil(scaled));
}

} // namespace island::warp_pixel
