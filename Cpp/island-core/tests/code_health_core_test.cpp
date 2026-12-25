#include "ai_quota_parse.h"
#include "ai_session_hooks.h"
#include "apple_ttml_parse.h"
#include "d2d_layered_util.h"
#include "format_log.h"
#include "online_lyrics_parse.h"
#include "sha256_util.h"
#include "unique_resource_core.h"
#include "utf8_util.h"

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include "handles.h"
#endif

#include <cmath>
#include <cstdint>
#include <filesystem>
#include <format>
#include <fstream>
#include <iostream>
#include <limits>
#include <string>
#include <string_view>
#include <vector>

namespace {

int g_failures = 0;

void check(bool cond, std::string_view expr, int line) {
    if (!cond) {
        std::cerr << "[FAIL] line " << line << ": " << expr << "\n";
        ++g_failures;
    }
}

#define CHECK(expr) check(static_cast<bool>(expr), #expr, __LINE__)

// ---- 1. UniqueResource core tests ----

struct FakeHandleLog {
    std::vector<intptr_t> closed;
};

FakeHandleLog* g_fakeLog = nullptr;

struct FakeWin32Traits {
    static constexpr intptr_t invalid() noexcept { return 0; }
    static constexpr bool isValid(intptr_t h) noexcept { return h != 0 && h != -1; }
    static constexpr intptr_t normalize(intptr_t h) noexcept { return isValid(h) ? h : invalid(); }
    static void close(intptr_t h) noexcept {
        if (g_fakeLog) g_fakeLog->closed.push_back(h);
    }
};

using FakeHandle = island::UniqueResource<intptr_t, FakeWin32Traits>;

void testUniqueResourceCore() {
    FakeHandleLog log;
    g_fakeLog = &log;

    // Default and invalid sentinel normalization (both 0 and -1)
    {
        FakeHandle h0;
        CHECK(!h0);
        CHECK(h0.get() == 0);

        FakeHandle hInvalid(-1);
        CHECK(!hInvalid);
        CHECK(hInvalid.get() == 0);
    }
    CHECK(log.closed.empty());

    // Scope exit closes valid handle once
    {
        FakeHandle h1(101);
        CHECK(static_cast<bool>(h1));
        CHECK(h1.get() == 101);
    }
    CHECK(log.closed.size() == 1 && log.closed[0] == 101);

    // Move constructor transfers ownership without double-close
    log.closed.clear();
    {
        FakeHandle a(201);
        FakeHandle b(std::move(a));
        CHECK(!a);
        CHECK(b.get() == 201);
    }
    CHECK(log.closed.size() == 1 && log.closed[0] == 201);

    // Move assignment closes old target and transfers ownership
    log.closed.clear();
    {
        FakeHandle a(301);
        FakeHandle b(302);
        b = std::move(a);
        CHECK(!a);
        CHECK(b.get() == 301);
        CHECK(log.closed.size() == 1 && log.closed[0] == 302);
    }
    CHECK(log.closed.size() == 2 && log.closed[1] == 301);

    // Self move-assignment is a safe no-op
    log.closed.clear();
    {
        FakeHandle a(401);
        FakeHandle& alias = a;
        a = std::move(alias);
        CHECK(a.get() == 401);
        CHECK(log.closed.empty());
    }
    CHECK(log.closed.size() == 1 && log.closed[0] == 401);

    // reset(same) must not double-close; reset(new) closes old; reset(-1) normalizes
    log.closed.clear();
    {
        FakeHandle a(501);
        a.reset(501);
        CHECK(a.get() == 501);
        CHECK(log.closed.empty());

        a.reset(502);
        CHECK(a.get() == 502);
        CHECK(log.closed.size() == 1 && log.closed[0] == 501);

        a.reset(-1);
        CHECK(!a);
        CHECK(a.get() == 0);
        CHECK(log.closed.size() == 2 && log.closed[1] == 502);
    }
    CHECK(log.closed.size() == 2);

    // release() detaches without closing
    log.closed.clear();
    {
        FakeHandle a(601);
        const intptr_t raw = a.release();
        CHECK(raw == 601);
        CHECK(!a);
    }
    CHECK(log.closed.empty());

    // put() closes existing handle and allows out-param population
    log.closed.clear();
    {
        FakeHandle a(701);
        *a.put() = 702;
        CHECK(log.closed.size() == 1 && log.closed[0] == 701);
        CHECK(a.get() == 702);
    }
    CHECK(log.closed.size() == 2 && log.closed[1] == 702);

    // swap() exchanges ownership cleanly and reverse destruction order holds
    log.closed.clear();
    {
        FakeHandle a(801);
        FakeHandle b(802);
        a.swap(b);
        CHECK(a.get() == 802);
        CHECK(b.get() == 801);
    }
    CHECK(log.closed.size() == 2 && log.closed[0] == 801 && log.closed[1] == 802);

    g_fakeLog = nullptr;

#ifdef _WIN32
    // Real Win32 handle RAII smoke test
    {
        island::UniqueHandle ev(CreateEventW(nullptr, TRUE, FALSE, nullptr));
        CHECK(static_cast<bool>(ev));
        island::UniqueHandle ev2(std::move(ev));
        CHECK(!ev);
        CHECK(static_cast<bool>(ev2));
        island::UniqueHandle invalidHandle(INVALID_HANDLE_VALUE);
        CHECK(!invalidHandle);
        CHECK(invalidHandle.get() == nullptr);
    }
#endif
}

// ---- 2. UTF-8 conversion tests ----

void testUtf8Util() {
    using namespace island::utf8;

    // Empty
    CHECK(utf8ToUtf16Lossy("").empty());
    CHECK(utf8ToUtf16Strict("").has_value() && utf8ToUtf16Strict("")->empty());
    CHECK(utf16ToUtf8(std::u16string_view{}).empty());
    CHECK(utf8ToWide("").empty());
    CHECK(wideToUtf8(L"").empty());

    // ASCII + CJK + supplementary emoji (surrogate pairs)
    const std::string mixed = "DotIsle \xE7\x82\xB9\xE5\xB1\xBF \xF0\x9F\x8E\xB5 \xF0\x9F\x9A\x80 \xF0\xA0\x80\x80";
    const auto strictU16 = utf8ToUtf16Strict(mixed);
    CHECK(strictU16.has_value());
    CHECK(utf16ToUtf8(*strictU16) == mixed);
    CHECK(utf8ToUtf16Lossy(mixed) == *strictU16);

    const std::wstring wMixed = utf8ToWide(mixed);
    CHECK(!wMixed.empty());
    CHECK(wideToUtf8(wMixed) == mixed);
    const std::wstring wStrict = utf8ToWideStrict(mixed);
    CHECK(wStrict == wMixed);

    // Large > 64 KiB string round-trip
    std::string large;
    large.reserve(80000);
    for (int i = 0; i < 4000; ++i) {
        large += "ABC\xE4\xB8\xAD\xE6\x96\x87\xF0\x9F\x8E\xB5";
    }
    const auto largeU16 = utf8ToUtf16Strict(large);
    CHECK(largeU16.has_value());
    CHECK(utf16ToUtf8(*largeU16) == large);
    CHECK(wideToUtf8(utf8ToWide(large)) == large);

    // Malformed UTF-8 sequences: strict rejects, lossy replaces with U+FFFD
    const std::vector<std::string> malformed = {
        std::string("\x80", 1),                     // lone continuation
        std::string("\xC2", 1),                     // truncated 2-byte
        std::string("\xE4\xB8", 2),                 // truncated 3-byte
        std::string("\xF0\x9F\x8E", 3),             // truncated 4-byte
        std::string("\xC0\xAF", 2),                 // overlong '/'
        std::string("\xE0\x80\xAF", 3),             // overlong 3-byte
        std::string("\xF0\x80\x80\xAF", 4),         // overlong 4-byte
        std::string("\xED\xA0\x80", 3),             // UTF-16 high surrogate U+D800
        std::string("\xED\xBF\xBF", 3),             // UTF-16 low surrogate U+DFFF
        std::string("\xF4\x90\x80\x80", 4),         // > U+10FFFF
        std::string("\xF5\x80\x80\x80", 4),         // invalid lead byte
    };
    for (const auto& bad : malformed) {
        CHECK(!utf8ToUtf16Strict(bad).has_value());
        CHECK(utf8ToWideStrict(bad).empty());
        const std::u16string lossy = utf8ToUtf16Lossy(bad);
        CHECK(!lossy.empty());
        bool hasReplacement = false;
        for (char16_t ch : lossy) {
            if (ch == 0xFFFDu) hasReplacement = true;
        }
        CHECK(hasReplacement);
    }

    // Lone UTF-16 surrogates in utf16ToUtf8 -> U+FFFD (EF BF BD), no crash
    const std::u16string loneHigh = {u'A', static_cast<char16_t>(0xD800), u'B'};
    const std::u16string loneLow = {u'A', static_cast<char16_t>(0xDC00), u'B'};
    CHECK(utf16ToUtf8(loneHigh) == "A\xEF\xBF\xBD" "B");
    CHECK(utf16ToUtf8(loneLow) == "A\xEF\xBF\xBD" "B");
}

// ---- 3. SHA-256 tests (FIPS 180-4 + streaming + file) ----

void testSha256Util() {
    using namespace island::crypto;

    // NIST FIPS 180-4 standard test vectors
    CHECK(sha256Hex("") == "e3b0c44298fc1c149afbf4c8996fb92427ae41e4649b934ca495991b7852b855");
    CHECK(sha256Hex("abc") == "ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad");
    CHECK(sha256Hex("abcdbcdecdefdefgefghfghighijhijkijkljklmklmnlmnomnopnopq") ==
          "248d6a61d20638b8e5c026930c3e6039a33ce45964ff2167f6ecedd419db06c1");
    CHECK(sha256Hex("abcdefghbcdefghicdefghijdefghijkefghijklfghijklmghijklmnhijklmno"
                    "ijklmnopjklmnopqklmnopqrlmnopqrsmnopqrstnopqrstu") ==
          "cf5b16a778af8380036ce59e7b0492370b249b11e8f07a51afac45037afee9d1");

    // 1,000,000 'a's
    {
        Sha256Hasher h;
        const std::string chunk(1000, 'a');
        for (int i = 0; i < 1000; ++i) {
            h.update(chunk);
        }
        CHECK(digestToHex(h.finalize()) ==
              "cdc76e5c9914fb9281a1c7e284d73e67f1809a48a497200e046d39ccc7112cd0");
    }

    // Streaming chunk-size invariance across block boundaries (64B)
    std::string payload;
    payload.reserve(513);
    for (size_t i = 0; i < 513; ++i) {
        payload.push_back(static_cast<char>((i * 37 + 13) & 0xFFu));
    }
    const std::string expected = sha256Hex(payload);
    for (size_t step : {size_t{1}, size_t{7}, size_t{63}, size_t{64}, size_t{65}, size_t{128}}) {
        Sha256Hasher h;
        for (size_t off = 0; off < payload.size(); off += step) {
            const size_t n = std::min(step, payload.size() - off);
            h.update(std::string_view(payload.data() + off, n));
        }
        CHECK(digestToHex(h.finalize()) == expected);
    }

    // Wide hex matches narrow hex
    const std::wstring wideEmpty = sha256WideHex("");
    CHECK(wideEmpty == L"e3b0c44298fc1c149afbf4c8996fb92427ae41e4649b934ca495991b7852b855");

    // File hashing: empty file, multi-chunk (> 200 KiB), nonexistent, directory
    const std::filesystem::path tmpDir =
        std::filesystem::temp_directory_path() / "dotisle_code_health_sha256_test";
    std::error_code ec;
    std::filesystem::create_directories(tmpDir, ec);
    CHECK(!ec);

    const std::filesystem::path emptyFile = tmpDir / "empty.bin";
    {
        std::ofstream f(emptyFile, std::ios::binary | std::ios::trunc);
        CHECK(f.good());
    }
    CHECK(sha256FileHex(emptyFile) ==
          "e3b0c44298fc1c149afbf4c8996fb92427ae41e4649b934ca495991b7852b855");
    CHECK(sha256FileWideHex(emptyFile) == wideEmpty);

    const std::filesystem::path bigFile = tmpDir / "big_200k.bin";
    std::string bigData(210000, '\0');
    for (size_t i = 0; i < bigData.size(); ++i) {
        bigData[i] = static_cast<char>((i * 131 + 7) & 0xFFu);
    }
    {
        std::ofstream f(bigFile, std::ios::binary | std::ios::trunc);
        f.write(bigData.data(), static_cast<std::streamsize>(bigData.size()));
        CHECK(f.good());
    }
    CHECK(sha256FileHex(bigFile) == sha256Hex(bigData));
    CHECK(sha256FileWideHex(bigFile) == sha256WideHex(bigData));

    // Nonexistent & directory must return empty string
    CHECK(sha256FileHex(tmpDir / "does_not_exist.bin").empty());
    CHECK(sha256FileWideHex(tmpDir / "does_not_exist.bin").empty());
    CHECK(sha256FileHex(tmpDir).empty());

    std::filesystem::remove_all(tmpDir, ec);
}

// ---- 4. D2D / layered window pure geometry & buffer validation tests ----

void testD2dLayeredUtil() {
    using namespace island::d2d_util;

    // Desktop bridge extFactor = 1.24f vs Updater extFactor = 1.28f
    const auto mDesktop = computeSquircleMetrics(0.0f, 0.0f, 200.0f, 100.0f, 20.0f, 1.24f);
    CHECK(std::fabs(mDesktop.extX - 24.8f) < 1e-4f);
    CHECK(std::fabs(mDesktop.extY - 24.8f) < 1e-4f);
    CHECK(std::fabs(mDesktop.ctrlX - 24.8f * 0.36f) < 1e-4f);
    CHECK(std::fabs(mDesktop.ctrlY - 24.8f * 0.36f) < 1e-4f);

    const auto mUpdater = computeSquircleMetrics(0.0f, 0.0f, 200.0f, 100.0f, 20.0f, 1.28f);
    CHECK(std::fabs(mUpdater.extX - 25.6f) < 1e-4f);
    CHECK(std::fabs(mUpdater.extY - 25.6f) < 1e-4f);
    CHECK(std::fabs(mUpdater.ctrlX - 25.6f * 0.36f) < 1e-4f);

    // Radius clamped to half of min(width, height) and ext clamped per axis
    const auto mClamped = computeSquircleMetrics(10.0f, 20.0f, 50.0f, 80.0f, 999.0f, 1.28f);
    CHECK(std::fabs(mClamped.extX - 20.0f) < 1e-5f);
    CHECK(std::fabs(mClamped.extY - 25.6f) < 1e-4f);

    // Negative radius clamped to 0
    const auto mNegR = computeSquircleMetrics(0.0f, 0.0f, 100.0f, 100.0f, -10.0f, 1.24f);
    CHECK(mNegR.extX == 0.0f && mNegR.extY == 0.0f && mNegR.ctrlX == 0.0f && mNegR.ctrlY == 0.0f);

    // Degenerate / inverted rectangles safely clamp width/height to 1.0f without NaN/negative ext
    const auto mDegen = computeSquircleMetrics(10.0f, 10.0f, 10.0f, 50.0f, 8.0f);
    CHECK(std::fabs(mDegen.extX - 0.5f) < 1e-5f);
    CHECK(mDegen.extY > 0.0f && mDegen.extY <= 20.0f);

    // Layered buffer bounds & overflow safety
    CHECK(isValidLayeredBuffer(1u, 1u, 4u));
    CHECK(isValidLayeredBuffer(400u, 300u, 400u * 300u * 4u));
    CHECK(isValidLayeredBuffer(400u, 300u, 400u * 300u * 4u + 128u));
    CHECK(!isValidLayeredBuffer(0u, 100u, 400u));
    CHECK(!isValidLayeredBuffer(100u, 0u, 400u));
    CHECK(!isValidLayeredBuffer(400u, 300u, 400u * 300u * 4u - 1u));
    CHECK(!isValidLayeredBuffer(std::numeric_limits<uint32_t>::max(),
                                std::numeric_limits<uint32_t>::max(),
                                std::numeric_limits<size_t>::max() - 1u));
}

// ---- 5. Formatting helpers (std::format modernization) ----

void testFormatHelpers() {
    CHECK(island::ai_quota_parse::detail::formatMoneyUtf8(12.345, "USD") == "$12.35");
    CHECK(island::ai_quota_parse::detail::formatMoneyUtf8(99.5, "CNY") == "\xC2\xA5" "99.50");
    CHECK(island::ai_quota_parse::detail::formatMoneyUtf8(7.1, "EUR") == "7.10 EUR");
    CHECK(island::ai_quota_parse::detail::formatMoneyUtf8(
              std::numeric_limits<double>::quiet_NaN(), "USD")
              .empty());
    CHECK(island::ai_quota_parse::detail::formatPercentLeftUtf8(42.56) == "42.6%");
    CHECK(island::ai_quota_parse::detail::formatPercentLeftUtf8(-10.0) == "0.0%");
    CHECK(island::ai_quota_parse::detail::formatPercentLeftUtf8(150.0) == "100.0%");

    CHECK(island::apple_ttml::formatLrcStamp(0, '[', ']') == "[00:00.000]");
    CHECK(island::apple_ttml::formatLrcStamp(65005, '<', '>') == "<01:05.005>");
    CHECK(island::lyrics_parse::formatMsTag(6000000, '[', ']') == "[100:00.000]");

    const std::string ctrlStr = std::string("a") + '\x01' + '\x1f' + "b";
    CHECK(island::ai_session::hooks::jsonEscape(ctrlStr) == "a\\u0001\\u001fb");

    island::ai_session::hooks::JsonNode numNode;
    numNode.type = island::ai_session::hooks::JsonNode::Type::Number;
    numNode.numVal = 3.5;
    std::string serialized;
    island::ai_session::hooks::serializeJsonInto(numNode, serialized);
    CHECK(serialized == "3.5");
}

} // namespace

int main() {
    testUniqueResourceCore();
    testUtf8Util();
    testSha256Util();
    testD2dLayeredUtil();
    testFormatHelpers();

    if (g_failures != 0) {
        island::logStderr("code_health_core_test: {} check(s) failed\n", g_failures);
        return 1;
    }
    island::logStdout("code_health_core_test: all checks passed\n");
    return 0;
}
