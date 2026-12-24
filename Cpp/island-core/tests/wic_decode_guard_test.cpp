#include "wic_decode_guard.h"

#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <limits>
#include <string>
#include <string_view>

#define CHECK(cond)                                                                                \
    do {                                                                                           \
        if (!(cond)) {                                                                             \
            std::fprintf(stderr, "CHECK FAILED at %s:%d: %s\n", __FILE__, __LINE__, #cond);       \
            std::exit(1);                                                                          \
        }                                                                                          \
    } while (0)

namespace {

using namespace island::wic_guard;

void testImageByteSizeBounds() {
    // 图标 4 MiB 边界
    CHECK(!isValidImageByteSize(0, kMaxIconBytes));
    CHECK(isValidImageByteSize(1, kMaxIconBytes));
    CHECK(isValidImageByteSize(kMaxIconBytes - 1, kMaxIconBytes));
    CHECK(isValidImageByteSize(kMaxIconBytes, kMaxIconBytes));
    CHECK(!isValidImageByteSize(kMaxIconBytes + 1, kMaxIconBytes));

    // 壁纸 32 MiB 边界
    CHECK(!isValidImageByteSize(0, kMaxWallpaperBytes));
    CHECK(isValidImageByteSize(1, kMaxWallpaperBytes));
    CHECK(isValidImageByteSize(kMaxWallpaperBytes - 1, kMaxWallpaperBytes));
    CHECK(isValidImageByteSize(kMaxWallpaperBytes, kMaxWallpaperBytes));
    CHECK(!isValidImageByteSize(kMaxWallpaperBytes + 1, kMaxWallpaperBytes));

    // 极端值与零上限
    CHECK(!isValidImageByteSize(std::numeric_limits<uint64_t>::max(), kMaxWallpaperBytes));
    CHECK(!isValidImageByteSize(1, 0));
    CHECK(!isValidImageByteSize(0, 0));
    std::printf("[PASS] testImageByteSizeBounds\n");
}

void testBase64PayloadLengthBounds() {
    CHECK(!isValidBase64PayloadLength(0, kMaxIconBytes));
    CHECK(!isValidBase64PayloadLength(4, 0));

    // 4 MiB = 4,194,304 字节 -> ceil(4,194,304 / 3) * 4 = 5,592,408 字符
    constexpr uint64_t kExactIconBase64 = ((kMaxIconBytes + 2ULL) / 3ULL) * 4ULL;
    uint64_t maxIconB64 = maxBase64PayloadLength(kMaxIconBytes);
    CHECK(maxIconB64 >= kExactIconBase64);
    CHECK(isValidBase64PayloadLength(1, kMaxIconBytes));
    CHECK(isValidBase64PayloadLength(static_cast<size_t>(kExactIconBase64), kMaxIconBytes));
    CHECK(isValidBase64PayloadLength(static_cast<size_t>(maxIconB64), kMaxIconBytes));
    CHECK(!isValidBase64PayloadLength(static_cast<size_t>(maxIconB64 + 1ULL), kMaxIconBytes));

    // 防 uint64_t 溢出与超 DWORD (UINT32_MAX) 拦截
    static_assert(maxBase64PayloadLength(std::numeric_limits<uint64_t>::max()) == std::numeric_limits<uint64_t>::max());
    static_assert(maxBase64PayloadLength(std::numeric_limits<uint64_t>::max() - 1ULL) == std::numeric_limits<uint64_t>::max());
    if constexpr (sizeof(size_t) > sizeof(uint32_t)) {
        const size_t overDword = static_cast<size_t>(std::numeric_limits<uint32_t>::max()) + 1ULL;
        CHECK(!isValidBase64PayloadLength(overDword, std::numeric_limits<uint64_t>::max()));
    }
    std::printf("[PASS] testBase64PayloadLengthBounds\n");
}

void testZeroAndOverflowDimensions() {
    // 0 尺寸拦截
    CHECK(!isValidImageDimensions(0, 0, kMaxIconPixels));
    CHECK(!isValidImageDimensions(0, 96, kMaxIconPixels));
    CHECK(!isValidImageDimensions(96, 0, kMaxIconPixels));
    CHECK(!isValidImageDimensions(0, 2160, kMaxWallpaperPixels, kMaxWallpaperDimension));
    CHECK(!isValidImageDimensions(3840, 0, kMaxWallpaperPixels, kMaxWallpaperDimension));
    CHECK(!isValidImageDimensions(96, 96, 0));

    // 65535 x 65535 解压炸弹拦截（4,294,836,225 像素）
    CHECK(!isValidImageDimensions(65535U, 65535U, kMaxIconPixels));
    CHECK(!isValidImageDimensions(65535U, 65535U, kMaxWallpaperPixels, kMaxWallpaperDimension));
    CHECK(!isValidImageDimensions(65535U, 65535U, kMaxWallpaperPixels));

    // UINT32_MAX 乘法溢出安全验证（在 UBSan 下验证无溢出）
    constexpr uint32_t kU32Max = std::numeric_limits<uint32_t>::max();
    CHECK(!isValidImageDimensions(kU32Max, kU32Max, kMaxIconPixels));
    CHECK(!isValidImageDimensions(kU32Max, kU32Max, kMaxWallpaperPixels, kMaxWallpaperDimension));
    CHECK(!isValidImageDimensions(kU32Max, 2U, kMaxIconPixels));
    CHECK(!isValidImageDimensions(2U, kU32Max, kMaxWallpaperPixels, kMaxWallpaperDimension));
    CHECK(!isValidImageDimensions(65536U, 65536U, kMaxIconPixels)); // 2^32，若按 uint32_t 相乘会回绕为 0
    CHECK(!isValidImageDimensions(65536U, 65536U, kMaxWallpaperPixels));
    std::printf("[PASS] testZeroAndOverflowDimensions\n");
}

void testIconAndWallpaperDimensionBoundaries() {
    // 图标正常与边界尺寸（16,777,216 = 4096 * 4096）
    CHECK(isValidImageDimensions(1U, 1U, kMaxIconPixels));
    CHECK(isValidImageDimensions(96U, 96U, kMaxIconPixels));
    CHECK(isValidImageDimensions(192U, 192U, kMaxIconPixels));
    CHECK(isValidImageDimensions(4096U, 4096U, kMaxIconPixels));
    CHECK(!isValidImageDimensions(4096U, 4097U, kMaxIconPixels));
    CHECK(!isValidImageDimensions(4097U, 4096U, kMaxIconPixels));

    // 合法 4K / 5K / 8K / 双屏 8K 壁纸
    CHECK(isValidImageDimensions(1920U, 1080U, kMaxWallpaperPixels, kMaxWallpaperDimension));
    CHECK(isValidImageDimensions(3840U, 2160U, kMaxWallpaperPixels, kMaxWallpaperDimension));  // 4K UHD
    CHECK(isValidImageDimensions(5120U, 2880U, kMaxWallpaperPixels, kMaxWallpaperDimension));  // 5K
    CHECK(isValidImageDimensions(7680U, 4320U, kMaxWallpaperPixels, kMaxWallpaperDimension));  // 8K UHD
    CHECK(isValidImageDimensions(15360U, 4320U, kMaxWallpaperPixels, kMaxWallpaperDimension)); // 双屏 8K

    // 壁纸像素上限精确边界（67,108,864 = 8192 * 8192）
    CHECK(isValidImageDimensions(8192U, 8192U, kMaxWallpaperPixels, kMaxWallpaperDimension));
    CHECK(!isValidImageDimensions(8192U, 8193U, kMaxWallpaperPixels, kMaxWallpaperDimension));
    CHECK(!isValidImageDimensions(8193U, 8192U, kMaxWallpaperPixels, kMaxWallpaperDimension));

    // 壁纸单边上限精确边界（16,384）
    CHECK(isValidImageDimensions(16384U, 4096U, kMaxWallpaperPixels, kMaxWallpaperDimension)); // 67,108,864 像素且单边恰好 16384
    CHECK(isValidImageDimensions(4096U, 16384U, kMaxWallpaperPixels, kMaxWallpaperDimension));
    CHECK(!isValidImageDimensions(16385U, 1U, kMaxWallpaperPixels, kMaxWallpaperDimension));
    CHECK(!isValidImageDimensions(1U, 16385U, kMaxWallpaperPixels, kMaxWallpaperDimension));
    CHECK(!isValidImageDimensions(32768U, 100U, kMaxWallpaperPixels, kMaxWallpaperDimension));
    std::printf("[PASS] testIconAndWallpaperDimensionBoundaries\n");
}

void testExtractDataImageBase64Payload() {
    // 合法 data:image/*;base64 字符串
    {
        const auto p = extractDataImageBase64Payload(L"data:image/png;base64,iVBORw0KGgo=");
        CHECK(p.has_value());
        CHECK(*p == L"iVBORw0KGgo=");
        CHECK(isValidBase64PayloadLength(p->size(), kMaxIconBytes));
    }
    {
        const auto p = extractDataImageBase64Payload(L"data:image/x-icon;BASE64,AAABAAE=");
        CHECK(p.has_value());
        CHECK(*p == L"AAABAAE=");
    }
    {
        const auto p = extractDataImageBase64Payload(L"data:image/jpeg;charset=utf-8;base64,/9j/4AAQ");
        CHECK(p.has_value());
        CHECK(*p == L"/9j/4AAQ");
    }

    // 畸形 data:image/ 字符串拦截
    CHECK(!extractDataImageBase64Payload(L"").has_value());
    CHECK(!extractDataImageBase64Payload(L"builtin:music").has_value());
    CHECK(!extractDataImageBase64Payload(L"data:text/plain;base64,SGVsbG8=").has_value());
    CHECK(!extractDataImageBase64Payload(L"data:image/png;base64").has_value());        // 缺少逗号
    CHECK(!extractDataImageBase64Payload(L"data:image/png;base64,").has_value());       // 空载荷
    CHECK(!extractDataImageBase64Payload(L"data:image/png,rawdata").has_value());       // 缺少 ;base64
    CHECK(!extractDataImageBase64Payload(L"data:image/;base64,AAAA").has_value());      // 空子类型
    CHECK(!extractDataImageBase64Payload(L"data:image/p ng;base64,AAAA").has_value());  // 子类型含空白
    CHECK(!extractDataImageBase64Payload(L"data:image/png;utf8,AAAA").has_value());     // 非 base64 编码声明

    // 超大 base64 载荷在 extract + length 校验阶段被直接拦截
    const size_t oversizedLen = static_cast<size_t>(maxBase64PayloadLength(kMaxIconBytes) + 16ULL);
    std::wstring hugeSpec = L"data:image/png;base64,";
    hugeSpec.append(oversizedLen, L'A');
    const auto hugePayload = extractDataImageBase64Payload(hugeSpec);
    CHECK(hugePayload.has_value());
    CHECK(!isValidBase64PayloadLength(hugePayload->size(), kMaxIconBytes));
    std::printf("[PASS] testExtractDataImageBase64Payload\n");
}

} // namespace

int main() {
    testImageByteSizeBounds();
    testBase64PayloadLengthBounds();
    testZeroAndOverflowDimensions();
    testIconAndWallpaperDimensionBoundaries();
    testExtractDataImageBase64Payload();
    std::printf("wic_decode_guard_test: ALL 5 TEST GROUPS PASSED\n");
    return 0;
}
