#pragma once

#include <cstddef>
#include <cstdint>
#include <limits>
#include <optional>
#include <string_view>

namespace island::wic_guard {

// 与 media.cpp 保持一致的图标解码上限（4 MiB / 16,777,216 像素）
inline constexpr uint64_t kMaxIconBytes = 4ULL * 1024ULL * 1024ULL;
inline constexpr uint64_t kMaxIconPixels = 16'777'216ULL;

// 高分桌面壁纸上限（32 MiB 编码字节 / 67,108,864 像素 / 单边 16,384 / 256 MiB 32bpp BGRA 像素缓冲，兼容 4K/8K 及双屏 8K 壁纸并拦截 65535x65535 像素炸弹）
inline constexpr uint64_t kMaxWallpaperBytes = 32ULL * 1024ULL * 1024ULL;
inline constexpr uint64_t kMaxWallpaperPixels = 67'108'864ULL;
inline constexpr uint32_t kMaxWallpaperDimension = 16'384U;
inline constexpr uint64_t kMaxWallpaperDecodedBytes = kMaxWallpaperPixels * 4ULL;

struct BgraBufferLayout {
    uint32_t stride = 0;
    uint32_t bufferBytes = 0;
};

// 严格校验 32bpp BGRA 图像宽高、总像素数、WICRect 有符号 INT 范围、stride = width * 4 以及 stride * height 字节数乘法无溢出。
constexpr std::optional<BgraBufferLayout> computeCheckedBgraBufferLayout(
    uint32_t width,
    uint32_t height,
    uint64_t maxPixels = kMaxWallpaperPixels,
    uint32_t maxDimension = kMaxWallpaperDimension,
    uint64_t maxBytes = kMaxWallpaperDecodedBytes) noexcept {
    if (width == 0u || height == 0u || maxPixels == 0u || maxBytes == 0u) return std::nullopt;
    if (maxDimension > 0u && (width > maxDimension || height > maxDimension)) return std::nullopt;
    constexpr uint32_t kMaxInt32 = static_cast<uint32_t>(std::numeric_limits<int32_t>::max());
    if (width > kMaxInt32 || height > kMaxInt32) return std::nullopt;
    const uint64_t pixels = static_cast<uint64_t>(width) * static_cast<uint64_t>(height);
    if (pixels > maxPixels) return std::nullopt;
    const uint64_t stride64 = static_cast<uint64_t>(width) * 4ULL;
    if (stride64 > std::numeric_limits<uint32_t>::max()) return std::nullopt;
    if (stride64 > maxBytes / static_cast<uint64_t>(height)) return std::nullopt;
    const uint64_t bytes64 = stride64 * static_cast<uint64_t>(height);
    if (bytes64 == 0u || bytes64 > maxBytes) return std::nullopt;
    if (bytes64 > std::numeric_limits<uint32_t>::max()) return std::nullopt;
    if (bytes64 > static_cast<uint64_t>(std::numeric_limits<size_t>::max())) return std::nullopt;
    return BgraBufferLayout{static_cast<uint32_t>(stride64), static_cast<uint32_t>(bytes64)};
}

// 计算 base64 载荷的最大允许字符数（含 CRLF 折行余量），仅作为内存分配前的预过滤上界；
// 真实解码后字节上限由解码完成后的二次校验兜底。
constexpr uint64_t maxBase64PayloadLength(uint64_t maxDecodedBytes) noexcept {
    if (maxDecodedBytes == 0) return 0;
    const uint64_t groups = (maxDecodedBytes / 3ULL) + ((maxDecodedBytes % 3ULL) != 0ULL ? 1ULL : 0ULL);
    constexpr uint64_t kMaxGroups = std::numeric_limits<uint64_t>::max() / 4ULL;
    if (groups > kMaxGroups) return std::numeric_limits<uint64_t>::max();
    const uint64_t encoded = groups * 4ULL;
    // 允许标准 MIME 换行折行（每 64 字符最多 2 字节 \r\n）
    const uint64_t lineWrapAllowance = (encoded / 64ULL) * 2ULL;
    if (encoded > std::numeric_limits<uint64_t>::max() - lineWrapAllowance) {
        return std::numeric_limits<uint64_t>::max();
    }
    return encoded + lineWrapAllowance;
}

constexpr bool isValidImageByteSize(uint64_t byteSize, uint64_t maxBytes) noexcept {
    return byteSize > 0 && byteSize <= maxBytes;
}

// 预过滤 base64 载荷长度（上限含 CRLF 折行余量），用于分配/解码前快速拦截；
// 通过此检查不代表字节数一定合规，真实字节上限仍由解码后二次校验兜底。
constexpr bool isValidBase64PayloadLength(size_t payloadLength, uint64_t maxDecodedBytes) noexcept {
    if (payloadLength == 0 || maxDecodedBytes == 0) return false;
    const uint64_t len64 = static_cast<uint64_t>(payloadLength);
    // CryptStringToBinaryW 接收 DWORD (uint32_t) 长度，必须拦截超出 uint32_t 范围的输入防止截断
    if (len64 > std::numeric_limits<uint32_t>::max()) return false;
    return len64 <= maxBase64PayloadLength(maxDecodedBytes);
}

constexpr bool isValidImageDimensions(
    uint32_t width,
    uint32_t height,
    uint64_t maxPixels,
    uint32_t maxDimension = 0) noexcept {
    if (width == 0 || height == 0 || maxPixels == 0) return false;
    if (maxDimension > 0 && (width > maxDimension || height > maxDimension)) return false;
    // 两个 uint32_t 转为 uint64_t 相乘最大为 (2^32 - 1)^2 < 2^64 - 1，绝不会发生 uint64_t 溢出
    const uint64_t pixels = static_cast<uint64_t>(width) * static_cast<uint64_t>(height);
    return pixels <= maxPixels;
}

constexpr bool endsWithAsciiCaseInsensitive(std::wstring_view text, std::wstring_view suffix) noexcept {
    if (text.size() < suffix.size()) return false;
    const size_t offset = text.size() - suffix.size();
    for (size_t i = 0; i < suffix.size(); ++i) {
        wchar_t a = text[offset + i];
        wchar_t b = suffix[i];
        if (a >= L'A' && a <= L'Z') a = static_cast<wchar_t>(a - L'A' + L'a');
        if (b >= L'A' && b <= L'Z') b = static_cast<wchar_t>(b - L'A' + L'a');
        if (a != b) return false;
    }
    return true;
}

constexpr std::optional<std::wstring_view> extractDataImageBase64Payload(std::wstring_view spec) noexcept {
    constexpr std::wstring_view kPrefix = L"data:image/";
    constexpr std::wstring_view kBase64Suffix = L";base64";
    if (!spec.starts_with(kPrefix)) return std::nullopt;
    const size_t comma = spec.find(L',');
    if (comma == std::wstring_view::npos) return std::nullopt;

    const std::wstring_view header = spec.substr(5, comma - 5); // "image/..."
    if (!header.starts_with(L"image/") || !endsWithAsciiCaseInsensitive(header, kBase64Suffix)) {
        return std::nullopt;
    }

    const size_t firstSemi = header.find(L';');
    if (firstSemi == std::wstring_view::npos || firstSemi <= 6) {
        return std::nullopt;
    }

    const std::wstring_view subtype = header.substr(6, firstSemi - 6);
    for (const wchar_t ch : subtype) {
        if (ch == L' ' || ch == L'\t' || ch == L'\r' || ch == L'\n' || ch == L'\0') {
            return std::nullopt;
        }
    }

    const std::wstring_view payload = spec.substr(comma + 1);
    if (payload.empty()) return std::nullopt;
    return payload;
}

} // namespace island::wic_guard
