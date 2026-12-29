#pragma once

// PE 偏移 64 位无回绕校验与有符号 64 位安全算术辅助（纯 C++23，零 Win32 依赖）。
// 防御目标：
// 1. 杜绝 wechat4_uia.h / netease_native.cpp 中 uint32_t 加法回绕导致的 PE 头与节表越界读；
// 2. 杜绝 netease_native.cpp 反汇编/符号执行中的 int64_t 算术溢出 UB（含 -INT64_MIN）。

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <optional>
#include <type_traits>

namespace island::pe_int_guard {

// 校验 DOS 头 e_lfanew 指向的 PE 签名 + COFF 头 + 可选头 Magic（至少 26 字节），全程 uint64_t 提升防回绕。
constexpr bool isValidPeHeaderOffset(uint32_t peOffset, size_t bufferSize) noexcept {
    const uint64_t pe64 = static_cast<uint64_t>(peOffset);
    const uint64_t buf64 = static_cast<uint64_t>(bufferSize);
    if (pe64 < 0x40u || pe64 > buf64) return false;
    return (buf64 - pe64) >= 26u;
}

// 校验 PE 节表项区间 [tableOffset + index*40, +40) 在 bufferSize 内，杜绝 32/64 位回绕。
constexpr std::optional<size_t> checkedPeSectionEntryOffset(
    uint32_t peOffset,
    uint16_t optionalHeaderSize,
    uint16_t sectionIndex,
    size_t bufferSize) noexcept {
    const uint64_t table = static_cast<uint64_t>(peOffset) + 24u + static_cast<uint64_t>(optionalHeaderSize);
    const uint64_t off = table + static_cast<uint64_t>(sectionIndex) * 40u;
    const uint64_t buf64 = static_cast<uint64_t>(bufferSize);
    if (off > buf64 || (buf64 - off) < 40u) return std::nullopt;
    return static_cast<size_t>(off);
}

// 校验单个 PE 节的虚拟区间 [rva, rva+virtualSize) 与文件区间 [raw, raw+rawSize) 不发生 32/64 位回绕且不越界。
constexpr bool isValidPeSectionBounds(
    uint64_t rva,
    uint64_t virtualSize,
    uint64_t raw,
    uint64_t rawSize,
    uint64_t imageSize,
    uint64_t fileSize) noexcept {
    if (rva > imageSize || virtualSize > imageSize - rva) return false;
    if (raw > fileSize || rawSize > fileSize - raw) return false;
    return true;
}

// 校验两个 PE 节虚拟区间是否重叠，全程使用 uint64_t 无回绕比较。
constexpr bool peSectionsOverlap(
    uint64_t rvaA,
    uint64_t virtualSizeA,
    uint64_t rvaB,
    uint64_t virtualSizeB) noexcept {
    const bool aBeforeEndB = (rvaA < rvaB) || ((rvaA - rvaB) < virtualSizeB);
    const bool bBeforeEndA = (rvaB < rvaA) || ((rvaB - rvaA) < virtualSizeA);
    return aBeforeEndB && bBeforeEndA;
}

// 无 UB 的有符号 64 位安全加法。
constexpr std::optional<int64_t> checkedAddI64(int64_t a, int64_t b) noexcept {
    if (b > 0 && a > std::numeric_limits<int64_t>::max() - b) return std::nullopt;
    if (b < 0 && a < std::numeric_limits<int64_t>::min() - b) return std::nullopt;
    return a + b;
}

// 无 UB 的有符号 64 位安全减法（正确处理 b == INT64_MIN）。
constexpr std::optional<int64_t> checkedSubI64(int64_t a, int64_t b) noexcept {
    if (b < 0 && a > std::numeric_limits<int64_t>::max() + b) return std::nullopt;
    if (b > 0 && a < std::numeric_limits<int64_t>::min() + b) return std::nullopt;
    return a - b;
}

// 无 UB 的无符号 64 位基址 + 有符号 64 位相对位移（按机器补码模 2^64 语义，避免 int64_t 溢出 UB）。
constexpr uint64_t addU64SignedOffset(uint64_t base, int64_t signedOffset) noexcept {
    return base + static_cast<uint64_t>(signedOffset);
}

// 无 float-cast-overflow UB 的浮点转整数夹紧辅助：
// - 非有限值（NaN / +Inf / -Inf）或非法区间直接返回 fallback；
// - 对 64 位整型严格拦截 >= 2^63（int64_t）与 >= 2^64（uint64_t），避免 static_cast<double>(INT64_MAX) 向上舍入导致的 UB。
template <typename T>
inline T clampDoubleToInt(double value,
                          T minVal = std::numeric_limits<T>::min(),
                          T maxVal = std::numeric_limits<T>::max(),
                          T fallback = T{0}) noexcept {
    static_assert(std::is_integral_v<T> && !std::is_same_v<T, bool>, "T must be an integer type");
    if (!std::isfinite(value) || minVal > maxVal) return fallback;

    if constexpr (std::is_signed_v<T>) {
        if constexpr (sizeof(T) >= 8) {
            constexpr double kMinI64 = -9223372036854775808.0; // -2^63（精确）
            constexpr double kExclusiveMaxI64 = 9223372036854775808.0; // 2^63（精确）
            if (value <= kMinI64) return minVal;
            if (value >= kExclusiveMaxI64) return maxVal;
            return std::clamp(static_cast<T>(value), minVal, maxVal);
        } else {
            const double lo = static_cast<double>(minVal);
            const double hi = static_cast<double>(maxVal);
            if (value <= lo) return minVal;
            if (value >= hi) return maxVal;
            return static_cast<T>(value);
        }
    } else {
        if (value <= 0.0) return minVal;
        if constexpr (sizeof(T) >= 8) {
            constexpr double kExclusiveMaxU64 = 18446744073709551616.0; // 2^64（精确）
            if (value >= kExclusiveMaxU64) return maxVal;
            return std::clamp(static_cast<T>(value), minVal, maxVal);
        } else {
            const double lo = static_cast<double>(minVal);
            const double hi = static_cast<double>(maxVal);
            if (value <= lo) return minVal;
            if (value >= hi) return maxVal;
            return static_cast<T>(value);
        }
    }
}

// 无 UB 的四舍五入浮点转整数辅助（先过滤非有限值并在 double 域 std::round，再经 clampDoubleToInt 转换）。
template <typename T>
inline T roundDoubleToInt(double value,
                          T minVal = std::numeric_limits<T>::min(),
                          T maxVal = std::numeric_limits<T>::max(),
                          T fallback = T{0}) noexcept {
    static_assert(std::is_integral_v<T> && !std::is_same_v<T, bool>, "T must be an integer type");
    if (!std::isfinite(value) || minVal > maxVal) return fallback;
    return clampDoubleToInt<T>(std::round(value), minVal, maxVal, fallback);
}

} // namespace island::pe_int_guard
