#pragma once

// PE 偏移 64 位无回绕校验与有符号 64 位安全算术辅助（纯 C++23，零 Win32 依赖）。
// 防御目标：
// 1. 杜绝 wechat4_uia.h / netease_native.cpp 中 uint32_t 加法回绕导致的 PE 头与节表越界读；
// 2. 杜绝 netease_native.cpp 反汇编/符号执行中的 int64_t 算术溢出 UB（含 -INT64_MIN）。

#include <cstddef>
#include <cstdint>
#include <limits>
#include <optional>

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

// 校验单个 PE 节的虚拟区间 [rva, rva+virtualSize) 与文件区间 [raw, raw+rawSize) 不发生 uint32_t 回绕且不越界。
constexpr bool isValidPeSectionBounds(
    uint32_t rva,
    uint32_t virtualSize,
    uint32_t raw,
    uint32_t rawSize,
    size_t imageSize,
    size_t fileSize) noexcept {
    const uint64_t rvaEnd = static_cast<uint64_t>(rva) + static_cast<uint64_t>(virtualSize);
    const uint64_t rawEnd = static_cast<uint64_t>(raw) + static_cast<uint64_t>(rawSize);
    return rvaEnd <= static_cast<uint64_t>(imageSize) &&
           rawEnd <= static_cast<uint64_t>(fileSize);
}

// 校验两个 PE 节虚拟区间是否重叠，全程使用 uint64_t 避免 rva + virtualSize 32 位回绕。
constexpr bool peSectionsOverlap(
    uint32_t rvaA,
    uint32_t virtualSizeA,
    uint32_t rvaB,
    uint32_t virtualSizeB) noexcept {
    const uint64_t endA = static_cast<uint64_t>(rvaA) + static_cast<uint64_t>(virtualSizeA);
    const uint64_t endB = static_cast<uint64_t>(rvaB) + static_cast<uint64_t>(virtualSizeB);
    return static_cast<uint64_t>(rvaA) < endB && static_cast<uint64_t>(rvaB) < endA;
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

} // namespace island::pe_int_guard
