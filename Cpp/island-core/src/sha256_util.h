#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <string>
#include <string_view>
#include <vector>

namespace island::crypto {

/// 纯 C++23 流式 FIPS 180-4 SHA-256 哈希器（跨平台零外部依赖）。
class Sha256Hasher {
public:
    Sha256Hasher() noexcept = default;

    void update(const uint8_t* data, size_t len) noexcept {
        if (!data || len == 0) return;
        totalBits_ += static_cast<uint64_t>(len) * 8u;
        size_t offset = 0;
        if (bufLen_ > 0) {
            const size_t take = (len < (64u - bufLen_)) ? len : (64u - bufLen_);
            std::memcpy(buf_.data() + bufLen_, data, take);
            bufLen_ += take;
            offset += take;
            if (bufLen_ == 64u) {
                processBlock(buf_.data());
                bufLen_ = 0;
            }
        }
        while (offset + 64u <= len) {
            processBlock(data + offset);
            offset += 64u;
        }
        if (offset < len) {
            bufLen_ = len - offset;
            std::memcpy(buf_.data(), data + offset, bufLen_);
        }
    }

    void update(std::string_view data) noexcept {
        update(reinterpret_cast<const uint8_t*>(data.data()), data.size());
    }

    [[nodiscard]] std::array<uint8_t, 32> finalize() noexcept {
        buf_[bufLen_++] = 0x80u;
        if (bufLen_ > 56u) {
            std::memset(buf_.data() + bufLen_, 0, 64u - bufLen_);
            processBlock(buf_.data());
            bufLen_ = 0;
        }
        std::memset(buf_.data() + bufLen_, 0, 56u - bufLen_);
        for (int i = 0; i < 8; ++i) {
            buf_[56u + static_cast<size_t>(i)] =
                static_cast<uint8_t>((totalBits_ >> (56 - i * 8)) & 0xFFu);
        }
        processBlock(buf_.data());
        bufLen_ = 0;

        std::array<uint8_t, 32> out{};
        for (size_t i = 0; i < 8u; ++i) {
            out[i * 4u + 0u] = static_cast<uint8_t>((state_[i] >> 24) & 0xFFu);
            out[i * 4u + 1u] = static_cast<uint8_t>((state_[i] >> 16) & 0xFFu);
            out[i * 4u + 2u] = static_cast<uint8_t>((state_[i] >> 8) & 0xFFu);
            out[i * 4u + 3u] = static_cast<uint8_t>(state_[i] & 0xFFu);
        }
        return out;
    }

private:
    static constexpr uint32_t rotr(uint32_t x, uint32_t n) noexcept {
        return (x >> n) | (x << (32u - n));
    }

    void processBlock(const uint8_t block[64]) noexcept {
        static constexpr std::array<uint32_t, 64> k = {
            0x428a2f98u, 0x71374491u, 0xb5c0fbcfu, 0xe9b5dba5u,
            0x3956c25bu, 0x59f111f1u, 0x923f82a4u, 0xab1c5ed5u,
            0xd807aa98u, 0x12835b01u, 0x243185beu, 0x550c7dc3u,
            0x72be5d74u, 0x80deb1feu, 0x9bdc06a7u, 0xc19bf174u,
            0xe49b69c1u, 0xefbe4786u, 0x0fc19dc6u, 0x240ca1ccu,
            0x2de92c6fu, 0x4a7484aau, 0x5cb0a9dcu, 0x76f988dau,
            0x983e5152u, 0xa831c66du, 0xb00327c8u, 0xbf597fc7u,
            0xc6e00bf3u, 0xd5a79147u, 0x06ca6351u, 0x14292967u,
            0x27b70a85u, 0x2e1b2138u, 0x4d2c6dfcu, 0x53380d13u,
            0x650a7354u, 0x766a0abbu, 0x81c2c92eu, 0x92722c85u,
            0xa2bfe8a1u, 0xa81a664bu, 0xc24b8b70u, 0xc76c51a3u,
            0xd192e819u, 0xd6990624u, 0xf40e3585u, 0x106aa070u,
            0x19a4c116u, 0x1e376c08u, 0x2748774cu, 0x34b0bcb5u,
            0x391c0cb3u, 0x4ed8aa4au, 0x5b9cca4fu, 0x682e6ff3u,
            0x748f82eeu, 0x78a5636fu, 0x84c87814u, 0x8cc70208u,
            0x90befffau, 0xa4506cebu, 0xbef9a3f7u, 0xc67178f2u
        };

        std::array<uint32_t, 64> w{};
        for (size_t i = 0; i < 16u; ++i) {
            w[i] = (static_cast<uint32_t>(block[i * 4u + 0u]) << 24) |
                   (static_cast<uint32_t>(block[i * 4u + 1u]) << 16) |
                   (static_cast<uint32_t>(block[i * 4u + 2u]) << 8) |
                   static_cast<uint32_t>(block[i * 4u + 3u]);
        }
        for (size_t i = 16u; i < 64u; ++i) {
            const uint32_t s0 = rotr(w[i - 15u], 7u) ^ rotr(w[i - 15u], 18u) ^ (w[i - 15u] >> 3u);
            const uint32_t s1 = rotr(w[i - 2u], 17u) ^ rotr(w[i - 2u], 19u) ^ (w[i - 2u] >> 10u);
            w[i] = w[i - 16u] + s0 + w[i - 7u] + s1;
        }

        uint32_t a = state_[0];
        uint32_t b = state_[1];
        uint32_t c = state_[2];
        uint32_t d = state_[3];
        uint32_t e = state_[4];
        uint32_t f = state_[5];
        uint32_t g = state_[6];
        uint32_t h = state_[7];

        for (size_t i = 0; i < 64u; ++i) {
            const uint32_t S1 = rotr(e, 6u) ^ rotr(e, 11u) ^ rotr(e, 25u);
            const uint32_t ch = (e & f) ^ ((~e) & g);
            const uint32_t temp1 = h + S1 + ch + k[i] + w[i];
            const uint32_t S0 = rotr(a, 2u) ^ rotr(a, 13u) ^ rotr(a, 22u);
            const uint32_t maj = (a & b) ^ (a & c) ^ (b & c);
            const uint32_t temp2 = S0 + maj;

            h = g;
            g = f;
            f = e;
            e = d + temp1;
            d = c;
            c = b;
            b = a;
            a = temp1 + temp2;
        }

        state_[0] += a;
        state_[1] += b;
        state_[2] += c;
        state_[3] += d;
        state_[4] += e;
        state_[5] += f;
        state_[6] += g;
        state_[7] += h;
    }

    std::array<uint32_t, 8> state_ = {
        0x6a09e667u, 0xbb67ae85u, 0x3c6ef372u, 0xa54ff53au,
        0x510e527fu, 0x9b05688cu, 0x1f83d9abu, 0x5be0cd19u
    };
    std::array<uint8_t, 64> buf_{};
    size_t bufLen_ = 0;
    uint64_t totalBits_ = 0;
};

[[nodiscard]] inline std::string digestToHex(const std::array<uint8_t, 32>& digest) {
    static constexpr char kHex[] = "0123456789abcdef";
    std::string out;
    out.reserve(64);
    for (uint8_t b : digest) {
        out.push_back(kHex[(b >> 4) & 0x0Fu]);
        out.push_back(kHex[b & 0x0Fu]);
    }
    return out;
}

[[nodiscard]] inline std::wstring digestToWideHex(const std::array<uint8_t, 32>& digest) {
    static constexpr wchar_t kHex[] = L"0123456789abcdef";
    std::wstring out;
    out.reserve(64);
    for (uint8_t b : digest) {
        out.push_back(kHex[(b >> 4) & 0x0Fu]);
        out.push_back(kHex[b & 0x0Fu]);
    }
    return out;
}

[[nodiscard]] inline std::string sha256Hex(std::string_view data) {
    Sha256Hasher hasher;
    hasher.update(data);
    return digestToHex(hasher.finalize());
}

[[nodiscard]] inline std::wstring sha256WideHex(std::string_view data) {
    Sha256Hasher hasher;
    hasher.update(data);
    return digestToWideHex(hasher.finalize());
}

/// 以 64 KiB 分块流式计算文件 SHA-256（小写十六进制）；文件不存在/非普通文件/读取失败时返回空串。
[[nodiscard]] inline std::string sha256FileHex(const std::filesystem::path& file) {
    std::error_code ec;
    if (!std::filesystem::is_regular_file(file, ec) || ec) {
        return {};
    }
    std::ifstream ifs(file, std::ios::binary);
    if (!ifs) {
        return {};
    }
    Sha256Hasher hasher;
    std::vector<uint8_t> buf(64u * 1024u);
    while (ifs) {
        ifs.read(reinterpret_cast<char*>(buf.data()), static_cast<std::streamsize>(buf.size()));
        const auto n = ifs.gcount();
        if (n > 0) {
            hasher.update(buf.data(), static_cast<size_t>(n));
        }
    }
    if (ifs.bad()) {
        return {};
    }
    return digestToHex(hasher.finalize());
}

/// 以 64 KiB 分块流式计算文件 SHA-256（小写宽字符十六进制）；失败返回空串。
[[nodiscard]] inline std::wstring sha256FileWideHex(const std::filesystem::path& file) {
    const std::string hex = sha256FileHex(file);
    if (hex.empty()) return {};
    std::wstring out;
    out.reserve(hex.size());
    for (char c : hex) {
        out.push_back(static_cast<wchar_t>(c));
    }
    return out;
}

} // namespace island::crypto
