#pragma once

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>

namespace island::desktop_cache {

/// D2D / WIC / GDI 桌面组件离屏渲染表面的缓存键。
/// 任一字段变化（尺寸、DPI 缩放、超采样因子、设备丢失重建 epoch）都会触发安全重建。
struct SurfaceCacheKey {
    std::uint32_t dipW = 0;
    std::uint32_t dipH = 0;
    std::uint32_t pxW = 0;
    std::uint32_t pxH = 0;
    std::uint32_t oversampleFactor = 1;
    std::uint32_t dpiMilli = 1000; ///< round(dpiScale * 1000)
    std::uint64_t deviceEpoch = 0;

    constexpr bool valid() const noexcept {
        return dipW > 0 && dipH > 0 && pxW > 0 && pxH > 0 && oversampleFactor > 0 && dpiMilli > 0;
    }

    constexpr bool operator==(const SurfaceCacheKey&) const noexcept = default;
};

constexpr SurfaceCacheKey makeSurfaceCacheKey(
    std::uint32_t dipW,
    std::uint32_t dipH,
    float dpiScale,
    std::uint32_t oversampleFactor,
    std::uint64_t deviceEpoch) noexcept {
    const float clampedScale = dpiScale > 0.1f ? dpiScale : 1.0f;
    const auto pxW = static_cast<std::uint32_t>(
        dipW > 0 ? std::max<long long>(1LL, static_cast<long long>(dipW * clampedScale + 0.5f)) : 0LL);
    const auto pxH = static_cast<std::uint32_t>(
        dipH > 0 ? std::max<long long>(1LL, static_cast<long long>(dipH * clampedScale + 0.5f)) : 0LL);
    const auto dpiMilli = static_cast<std::uint32_t>(clampedScale * 1000.0f + 0.5f);
    return SurfaceCacheKey{
        dipW,
        dipH,
        pxW,
        pxH,
        oversampleFactor == 0 ? 1u : oversampleFactor,
        dpiMilli == 0 ? 1000u : dpiMilli,
        deviceEpoch,
    };
}

enum class CacheAction : std::uint8_t {
    Reuse = 0,
    Rebuild,
};

/// 评估离屏渲染表面（WICBitmap + D2D RenderTarget + Brush + Layer + Shell + Scaler）是否可复用。
constexpr CacheAction evaluateSurfaceCache(
    const SurfaceCacheKey& cachedKey,
    const SurfaceCacheKey& requestedKey,
    bool hasLiveResources,
    bool deviceLost) noexcept {
    if (!hasLiveResources || deviceLost || !requestedKey.valid()) {
        return CacheAction::Rebuild;
    }
    return (cachedKey == requestedKey) ? CacheAction::Reuse : CacheAction::Rebuild;
}

/// 评估 GDI 分层窗口表面（HDC + DIBSection）是否可复用。
constexpr CacheAction evaluateGdiSurfaceCache(
    std::uint32_t cachedPxW,
    std::uint32_t cachedPxH,
    std::uint32_t requestedPxW,
    std::uint32_t requestedPxH,
    bool hasLiveGdiHandles) noexcept {
    if (!hasLiveGdiHandles || requestedPxW == 0 || requestedPxH == 0) {
        return CacheAction::Rebuild;
    }
    return (cachedPxW == requestedPxW && cachedPxH == requestedPxH)
        ? CacheAction::Reuse
        : CacheAction::Rebuild;
}

/// DirectWrite TextFormat 缓存键（纯 C++23，不依赖 dwrite.h 枚举定义）。
struct TextFormatCacheKey {
    std::uint32_t sizeMilli = 0; ///< round(size * 1000)
    std::uint32_t weight = 400;
    std::uint32_t alignment = 0;
    bool wrap = false;
    bool numericHero = false;
    bool isClock = false;

    constexpr bool operator==(const TextFormatCacheKey&) const noexcept = default;
};

struct TextFormatCacheKeyHash {
    constexpr std::size_t operator()(const TextFormatCacheKey& k) const noexcept {
        std::uint64_t h = 14695981039346656037ULL;
        auto mix = [&](std::uint64_t v) noexcept {
            h ^= v;
            h *= 1099511628211ULL;
        };
        mix(k.sizeMilli);
        mix(k.weight);
        mix(k.alignment);
        mix((k.wrap ? 1u : 0u) | (k.numericHero ? 2u : 0u) | (k.isClock ? 4u : 0u));
        return static_cast<std::size_t>(h);
    }
};

constexpr TextFormatCacheKey makeTextFormatKey(
    float size,
    std::uint32_t weight,
    std::uint32_t alignment,
    bool wrap,
    bool numericHero,
    bool isClock = false) noexcept {
    const float safeSize = size > 0.1f ? size : 12.0f;
    return TextFormatCacheKey{
        static_cast<std::uint32_t>(safeSize * 1000.0f + 0.5f),
        weight,
        alignment,
        wrap,
        numericHero,
        isClock,
    };
}

/// 缓存命中/重建统计计数器（用于单测验证缓存复用率与零抖动）。
struct CacheStats {
    std::uint64_t hits = 0;
    std::uint64_t rebuilds = 0;

    constexpr void record(CacheAction action) noexcept {
        if (action == CacheAction::Reuse) ++hits;
        else ++rebuilds;
    }

    constexpr void reset() noexcept {
        hits = 0;
        rebuilds = 0;
    }
};

/// 进程级 TextFormat 缓存容量上限（防止异常动态字号导致无界增长）。
inline constexpr std::size_t kMaxTextFormatCacheEntries = 256;

} // namespace island::desktop_cache
