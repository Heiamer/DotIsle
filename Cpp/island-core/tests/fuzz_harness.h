#pragma once
// Zero-dependency C++23 fuzz corpus loader and deterministic bounded-mutation harness.
// Designed for fast, deterministic replay under Release and MSVC/Clang/GCC AddressSanitizer CTest targets.

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <random>
#include <string>
#include <string_view>
#include <vector>

namespace island::fuzz {

struct SeedSample {
    std::string name;
    std::string bytes;
};

inline std::filesystem::path resolveCorpusDir(std::string_view parserName) {
#ifdef DOTISLE_REPO_ROOT
    const std::filesystem::path root(DOTISLE_REPO_ROOT);
#else
    const std::filesystem::path root = std::filesystem::current_path();
#endif
    return root / "Cpp" / "island-core" / "tests" / "fuzz_corpus" / std::string(parserName);
}

inline std::vector<SeedSample> loadCorpus(std::string_view parserName, size_t maxFileBytes = 256u * 1024u) {
    const auto dir = resolveCorpusDir(parserName);
    std::vector<std::filesystem::path> paths;
    std::error_code ec;
    if (std::filesystem::is_directory(dir, ec)) {
        for (const auto& entry : std::filesystem::directory_iterator(dir, ec)) {
            if (entry.is_regular_file(ec)) {
                paths.push_back(entry.path());
            }
        }
    }
    std::sort(paths.begin(), paths.end());

    std::vector<SeedSample> samples;
    samples.reserve(paths.size());
    for (const auto& p : paths) {
        std::ifstream ifs(p, std::ios::binary);
        if (!ifs) continue;
        std::string data;
        data.resize(maxFileBytes + 1u);
        ifs.read(data.data(), static_cast<std::streamsize>(data.size()));
        const size_t n = static_cast<size_t>(ifs.gcount());
        if (n > maxFileBytes) continue;
        data.resize(n);
        samples.push_back(SeedSample{p.filename().string(), std::move(data)});
    }
    return samples;
}

inline std::string mutateBytes(const std::string& seed, std::mt19937_64& rng, size_t maxBytes = 32768u) {
    std::string out = seed;
    if (out.size() > maxBytes) out.resize(maxBytes);

    static constexpr std::array<uint8_t, 16> kInterestingBytes{0x00u,
                                                               0x01u,
                                                               0x7Fu,
                                                               0x80u,
                                                               0xFEu,
                                                               0xFFu,
                                                               static_cast<uint8_t>('"'),
                                                               static_cast<uint8_t>('\\'),
                                                               static_cast<uint8_t>('['),
                                                               static_cast<uint8_t>(']'),
                                                               static_cast<uint8_t>('{'),
                                                               static_cast<uint8_t>('}'),
                                                               static_cast<uint8_t>(':'),
                                                               static_cast<uint8_t>(','),
                                                               static_cast<uint8_t>('\n'),
                                                               static_cast<uint8_t>('<')};

    static constexpr std::array<std::string_view, 8> kIntExtremes{
        "0", "-1", "2147483647", "-2147483648", "18446744073709551615", "99999999999999999999", "NaN", "Infinity"};

    static constexpr std::array<std::string_view, 7> kInvalidUtf8{
        std::string_view("\xC0\xAF", 2),         // overlong '/'
        std::string_view("\xE0\x80\xAF", 3),     // overlong 3-byte
        std::string_view("\xED\xA0\x80", 3),     // UTF-8 high surrogate
        std::string_view("\xED\xBF\xBF", 3),     // UTF-8 low surrogate
        std::string_view("\xF4\x90\x80\x80", 4), // > U+10FFFF
        std::string_view("\x80", 1),             // lone continuation byte
        std::string_view("\xFF\xFE", 2),         // invalid lead bytes
    };

    const int ops = 1 + static_cast<int>(rng() % 3u);
    for (int op = 0; op < ops; ++op) {
        const uint64_t strategy = rng() % 8u;
        switch (strategy) {
        case 0: {
            // Bit flip
            if (!out.empty()) {
                const size_t pos = static_cast<size_t>(rng() % out.size());
                const uint8_t mask = static_cast<uint8_t>(1u << (rng() & 7u));
                out[pos] = static_cast<char>(static_cast<uint8_t>(out[pos]) ^ mask);
            }
            break;
        }
        case 1: {
            // Byte flip / interesting byte replacement
            if (!out.empty()) {
                const size_t pos = static_cast<size_t>(rng() % out.size());
                out[pos] = static_cast<char>(kInterestingBytes[static_cast<size_t>(rng() % kInterestingBytes.size())]);
            }
            break;
        }
        case 2: {
            // Truncation
            if (!out.empty()) {
                const size_t cut = static_cast<size_t>(rng() % out.size());
                out.resize(cut);
            }
            break;
        }
        case 3: {
            // Length boundary duplication
            if (!out.empty() && out.size() < maxBytes) {
                const size_t chunkStart = static_cast<size_t>(rng() % out.size());
                const size_t chunkLen =
                    std::min<size_t>(out.size() - chunkStart, 1u + static_cast<size_t>(rng() % 64u));
                const size_t reps = 1u + static_cast<size_t>(rng() % 4u);
                const std::string chunk = out.substr(chunkStart, chunkLen);
                for (size_t r = 0; r < reps && out.size() + chunk.size() <= maxBytes; ++r) {
                    out.append(chunk);
                }
            }
            break;
        }
        case 4: {
            // Integer extremes injection
            const auto token = kIntExtremes[static_cast<size_t>(rng() % kIntExtremes.size())];
            if (out.size() + token.size() <= maxBytes) {
                const size_t pos = out.empty() ? 0u : static_cast<size_t>(rng() % (out.size() + 1u));
                out.insert(pos, token);
            }
            break;
        }
        case 5: {
            // Embedded NUL byte injection
            if (out.size() + 1u <= maxBytes) {
                const size_t pos = out.empty() ? 0u : static_cast<size_t>(rng() % (out.size() + 1u));
                out.insert(pos, 1u, '\0');
            }
            break;
        }
        case 6: {
            // Invalid UTF-8 sequence injection
            const auto bad = kInvalidUtf8[static_cast<size_t>(rng() % kInvalidUtf8.size())];
            if (out.size() + bad.size() <= maxBytes) {
                const size_t pos = out.empty() ? 0u : static_cast<size_t>(rng() % (out.size() + 1u));
                out.insert(pos, bad);
            }
            break;
        }
        default: {
            // Deeply nested delimiters
            static constexpr std::array<std::pair<char, char>, 4> kPairs{
                {{'{', '}'}, {'[', ']'}, {'(', ')'}, {'<', '>'}}};
            const auto [openCh, closeCh] = kPairs[static_cast<size_t>(rng() % kPairs.size())];
            const size_t depth = 16u + static_cast<size_t>(rng() % 96u);
            if (out.size() + depth * 2u <= maxBytes) {
                std::string nest(depth, openCh);
                nest.append(depth, closeCh);
                const size_t pos = out.empty() ? 0u : static_cast<size_t>(rng() % (out.size() + 1u));
                out.insert(pos, nest);
            }
            break;
        }
        }
    }
    return out;
}

template <typename Fn>
int runFuzzSuite(std::string_view parserName, uint64_t seed, size_t mutationIterations, Fn&& fn,
                 size_t maxBytes = 32768u) {
    const auto corpus = loadCorpus(parserName);
    if (corpus.empty()) {
        std::fprintf(stderr, "[FAIL] fuzz_%.*s: seed corpus directory is empty or missing (%s)\n",
                     static_cast<int>(parserName.size()), parserName.data(),
                     resolveCorpusDir(parserName).string().c_str());
        return 1;
    }

    // 1. Replay every checked-in seed sample verbatim.
    for (const auto& sample : corpus) {
        fn(sample.bytes);
    }

    // 2. Replay canonical edge payloads (empty, NUL, 0xFF, deep nesting).
    fn(std::string{});
    fn(std::string(1u, '\0'));
    fn(std::string(64u, static_cast<char>(0xFFu)));
    fn(std::string(128u, '{') + std::string(128u, '}'));
    fn(std::string(128u, '[') + std::string(128u, ']'));

    // 3. Deterministic bounded mutations with fixed seed.
    std::mt19937_64 rng(seed);
    for (size_t i = 0; i < mutationIterations; ++i) {
        const auto& base = corpus[static_cast<size_t>(rng() % corpus.size())];
        const std::string mutated = mutateBytes(base.bytes, rng, maxBytes);
        fn(mutated);
    }

    std::printf("fuzz_%.*s: PASS (seeds=%zu, mutations=%zu, seed=0x%llx)\n", static_cast<int>(parserName.size()),
                parserName.data(), corpus.size(), mutationIterations, static_cast<unsigned long long>(seed));
    return 0;
}

} // namespace island::fuzz
