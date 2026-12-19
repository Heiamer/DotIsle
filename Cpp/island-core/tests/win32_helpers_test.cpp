#include "bcrypt_hash.h"
#include "utf8_util.h"
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <string>
#include <string_view>

int main() {
    // 1. Empty string conversions
    if (!island::wideToUtf8(L"").empty()) return 1;
    if (!island::utf8ToWide("").empty()) return 2;
    if (!island::utf8ToWide(nullptr, 0).empty()) return 3;
    if (!island::utf8ToWide(nullptr, 5).empty()) return 4;
    const uint8_t dummy = 'A';
    if (!island::utf8ToWide(&dummy, 0).empty()) return 5;

    // 2. ASCII and multi-byte UTF-8 (CJK + 4-byte emoji / UTF-16 surrogate pair)
    const std::string utf8Sample = "DotIsle \xE7\x82\xB9\xE5\xB1\xBF \xF0\x9F\x8E\xB5"; // "DotIsle 点屿 🎵"
    const std::wstring wideSample = L"DotIsle \u70B9\u5C7F \U0001F3B5";
    if (island::utf8ToWide(utf8Sample) != wideSample) return 6;
    if (island::wideToUtf8(wideSample) != utf8Sample) return 7;
    if (island::utf8ToWide(reinterpret_cast<const uint8_t*>(utf8Sample.data()), utf8Sample.size()) != wideSample)
        return 8;
    if (island::utf8ToWide(utf8Sample, MB_ERR_INVALID_CHARS) != wideSample) return 9;

    // 3. Invalid UTF-8 sequences rejected when MB_ERR_INVALID_CHARS is passed
    const std::string invalidContinuation("\x80\x81", 2);
    const std::string truncatedMultibyte("\xE7\x82", 2);
    const std::string invalidLead("\xFF\xFE", 2);
    if (!island::utf8ToWide(invalidContinuation, MB_ERR_INVALID_CHARS).empty()) return 10;
    if (!island::utf8ToWide(truncatedMultibyte, MB_ERR_INVALID_CHARS).empty()) return 11;
    if (!island::utf8ToWide(invalidLead, MB_ERR_INVALID_CHARS).empty()) return 12;

    // 4. BCrypt SHA-256 file hashing: missing file, empty file, "abc", and multi-chunk (>64 KiB)
    std::error_code ec;
    const auto tempDir = std::filesystem::temp_directory_path(ec) / L"dotisle_win32_helpers_test";
    if (ec) return 13;
    std::filesystem::remove_all(tempDir, ec);
    std::filesystem::create_directories(tempDir, ec);
    if (ec) return 14;

    struct Cleanup {
        std::filesystem::path dir;
        ~Cleanup() {
            std::error_code ignore;
            std::filesystem::remove_all(dir, ignore);
        }
    } cleanup{tempDir};

    // Missing file returns empty string
    if (!island::sha256File(tempDir / L"does_not_exist.bin").empty()) return 15;

    // Empty file digest
    const auto emptyFile = tempDir / L"empty.bin";
    {
        std::ofstream ofs(emptyFile, std::ios::binary | std::ios::trunc);
        if (!ofs) return 16;
    }
    if (island::sha256File(emptyFile) != L"e3b0c44298fc1c149afbf4c8996fb92427ae41e4649b934ca495991b7852b855") return 17;

    // Known NIST vector: "abc"
    const auto abcFile = tempDir / L"abc.bin";
    {
        std::ofstream ofs(abcFile, std::ios::binary | std::ios::trunc);
        ofs.write("abc", 3);
        if (!ofs) return 18;
    }
    if (island::sha256File(abcFile) != L"ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad") return 19;

    // Known NIST vector: 1,000,000 repetitions of 'a' (exercises >64 KiB streaming loop)
    const auto bigFile = tempDir / L"million_a.bin";
    {
        std::ofstream ofs(bigFile, std::ios::binary | std::ios::trunc);
        const std::string block(100000, 'a');
        for (int i = 0; i < 10; ++i)
            ofs.write(block.data(), static_cast<std::streamsize>(block.size()));
        if (!ofs) return 20;
    }
    if (island::sha256File(bigFile) != L"cdc76e5c9914fb9281a1c7e284d73e67f1809a48a497200e046d39ccc7112cd0") return 21;

    return 0;
}
