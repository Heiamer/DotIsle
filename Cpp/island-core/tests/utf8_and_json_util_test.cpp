#include "clipboard_core.h"
#include "json_escape.h"
#include "pe_and_int_guard.h"
#include "utf8_util.h"

#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <limits>
#include <string>
#include <string_view>

namespace {

int gFailures = 0;

void checkImpl(bool cond, const char* expr, int line) {
    if (!cond) {
        std::fprintf(stderr, "FAIL [line %d]: %s\n", line, expr);
        ++gFailures;
    }
}

#define CHECK(expr) checkImpl(static_cast<bool>(expr), #expr, __LINE__)

void testUtf8EmptyAndAscii() {
    CHECK(island::utf8::utf8ToWide("").empty());
    CHECK(island::utf8::wideToUtf8(L"").empty());
    CHECK(island::utf8::utf8ToWide(static_cast<const uint8_t*>(nullptr), 0).empty());
    CHECK(island::utf8::utf8ToWide(static_cast<const uint8_t*>(nullptr), 5).empty());
    CHECK(island::utf8::utf8ToWide(static_cast<const char*>(nullptr), 0).empty());
    CHECK(island::utf8::utf8ToWide("abc", 0).empty());
    CHECK(island::utf8::utf8ToWide("abc", -3).empty());

    const std::string ascii = "DotIsle-5.6.4 / Hello, World! 0123456789";
    const std::wstring wide = island::utf8::utf8ToWide(ascii);
    CHECK(wide == L"DotIsle-5.6.4 / Hello, World! 0123456789");
    CHECK(island::utf8::wideToUtf8(wide) == ascii);

    auto strictAscii = island::utf8::utf8ToWideStrict(ascii);
    CHECK(strictAscii.has_value() && *strictAscii == wide);
}

void testUtf8EmbeddedNul() {
    std::string withNul("ab\0cd", 5);
    std::wstring w = island::utf8::utf8ToWide(withNul);
    CHECK(w.size() == 5u);
    CHECK(w[2] == L'\0');
    CHECK(island::utf8::wideToUtf8(w) == withNul);

    auto strictNul = island::utf8::utf8ToWideStrict(withNul);
    CHECK(strictNul.has_value() && strictNul->size() == 5u && (*strictNul)[2] == L'\0');
}

void testUtf8MultibyteAndSurrogatePairs() {
    // 2-byte (é U+00E9), 3-byte (点屿 U+70B9 U+5C7F), 4-byte supplementary plane (🎵 U+1F3B5, 🚀 U+1F680)
    const std::string sample = "caf\xC3\xA9 \xE7\x82\xB9\xE5\xB1\xBF \xF0\x9F\x8E\xB5\xF0\x9F\x9A\x80";
    const std::wstring w = island::utf8::utf8ToWide(sample);
    CHECK(island::utf8::wideToUtf8(w) == sample);

    auto strict = island::utf8::utf8ToWideStrict(sample);
    CHECK(strict.has_value() && *strict == w);

    // 显式验证 UTF-16 代理对路径（在 Linux 32-bit wchar_t 与 Windows 16-bit wchar_t 上均执行）
    const std::u16string u16 = island::utf8::utf8ToUtf16(sample);
    // "caf" (3) + é (1) + " " (1) + 点屿 (2) + " " (1) + 🎵 (2 surrogates) + 🚀 (2 surrogates) = 12
    CHECK(u16.size() == 12u);
    CHECK(u16[8] == 0xD83Cu && u16[9] == 0xDFB5u);   // U+1F3B5
    CHECK(u16[10] == 0xD83Du && u16[11] == 0xDE80u); // U+1F680
    CHECK(island::utf8::utf16ToUtf8(u16) == sample);

    // 最大合法 Unicode 码点 U+10FFFF
    const std::string maxCpUtf8 = "\xF4\x8F\xBF\xBF";
    const std::u16string maxCpU16 = island::utf8::utf8ToUtf16(maxCpUtf8);
    CHECK(maxCpU16.size() == 2u && maxCpU16[0] == 0xDBFFu && maxCpU16[1] == 0xDFFFu);
    CHECK(island::utf8::utf16ToUtf8(maxCpU16) == maxCpUtf8);
    CHECK(island::utf8::utf8ToUtf16Strict(maxCpUtf8).has_value());
}

void testUtf8InvalidSequencesAndLoneSurrogates() {
    const std::string kReplUtf8 = "\xEF\xBF\xBD";

    // 1. 孤立续字节
    CHECK(!island::utf8::utf8ToWideStrict("\x80").has_value());
    CHECK(island::utf8::wideToUtf8(island::utf8::utf8ToWide("\x80")) == kReplUtf8);

    // 2. 过长编码（overlong 2-byte / 3-byte / 4-byte）
    CHECK(!island::utf8::utf8ToWideStrict("\xC0\xAF").has_value());
    CHECK(!island::utf8::utf8ToWideStrict("\xC1\xBF").has_value());
    CHECK(!island::utf8::utf8ToWideStrict("\xE0\x80\xAF").has_value());
    CHECK(!island::utf8::utf8ToWideStrict("\xF0\x80\x80\xAF").has_value());

    // 3. UTF-8 编码的 UTF-16 代理对码点（U+D800 / U+DFFF，RFC 3629 非法）
    CHECK(!island::utf8::utf8ToWideStrict("\xED\xA0\x80").has_value());
    CHECK(!island::utf8::utf8ToWideStrict("\xED\xBF\xBF").has_value());
    const std::u16string badSurr = island::utf8::utf8ToUtf16("A\xED\xA0\x80" "B");
    CHECK(badSurr.front() == u'A' && badSurr.back() == u'B');
    CHECK(island::utf8::utf16ToUtf8(badSurr).find(kReplUtf8) != std::string::npos);

    // 4. 超范围码点（> U+10FFFF: F4 90 80 80 / F5 80 80 80 / FE / FF）
    CHECK(!island::utf8::utf8ToWideStrict("\xF4\x90\x80\x80").has_value());
    CHECK(!island::utf8::utf8ToWideStrict("\xF5\x80\x80\x80").has_value());
    CHECK(!island::utf8::utf8ToWideStrict("\xFF").has_value());

    // 5. 截断的多字节序列（末尾不完整）
    CHECK(!island::utf8::utf8ToWideStrict("ok\xE7\x82").has_value());
    CHECK(!island::utf8::utf8ToWideStrict("ok\xF0\x9F\x8E").has_value());
    const std::string truncDecoded = island::utf8::wideToUtf8(island::utf8::utf8ToWide("ok\xE7\x82"));
    CHECK(truncDecoded == "ok" + kReplUtf8);

    // 6. UTF-16 孤立高代理 / 孤立低代理 / 反转代理对 -> 替换为 U+FFFD，不崩溃不越界
    const std::u16string loneHigh = {u'X', 0xD83Cu, u'Y'};
    CHECK(island::utf8::utf16ToUtf8(loneHigh) == "X" + kReplUtf8 + "Y");

    const std::u16string loneHighEnd = {u'X', 0xD83Cu};
    CHECK(island::utf8::utf16ToUtf8(loneHighEnd) == "X" + kReplUtf8);

    const std::u16string loneLow = {u'X', 0xDFB5u, u'Y'};
    CHECK(island::utf8::utf16ToUtf8(loneLow) == "X" + kReplUtf8 + "Y");

    const std::u16string reversedSurr = {0xDFB5u, 0xD83Cu};
    CHECK(island::utf8::utf16ToUtf8(reversedSurr) == kReplUtf8 + kReplUtf8);
}

void testJsonEscapeBasicsAndControlChars() {
    CHECK(island::json_util::jsonEscape("").empty());
    CHECK(island::json_util::jsonQuote("") == "\"\"");

    CHECK(island::json_util::jsonEscape("plain text 123") == "plain text 123");
    CHECK(island::json_util::jsonEscape("a\"b\\c\bd\fe\nf\rg\th") ==
          "a\\\"b\\\\c\\bd\\fe\\nf\\rg\\th");
    CHECK(island::json_util::jsonQuote("hi\"\\") == "\"hi\\\"\\\\\"");

    // 覆盖全部 0x00..0x1F 控制字符
    std::string allControls;
    for (int c = 0; c < 0x20; ++c) {
        allControls.push_back(static_cast<char>(c));
    }
    const std::string escaped = island::json_util::jsonEscape(allControls);
    for (unsigned char c : escaped) {
        CHECK(c >= 0x20u);
    }
    CHECK(escaped.find("\\u0000") == 0u);
    CHECK(escaped.find("\\b") != std::string::npos);
    CHECK(escaped.find("\\t") != std::string::npos);
    CHECK(escaped.find("\\n") != std::string::npos);
    CHECK(escaped.find("\\f") != std::string::npos);
    CHECK(escaped.find("\\r") != std::string::npos);
    CHECK(escaped.find("\\u001f") != std::string::npos);

    // UTF-8 非 ASCII 内容原样保留
    const std::string utf8Text = "\xE7\x82\xB9\xE5\xB1\xBF\xF0\x9F\x8E\xB5";
    CHECK(island::json_util::jsonEscape(utf8Text) == utf8Text);
}

void testLongStrings() {
    // > 64 KiB 超长串往返与转义测试
    const std::string unit = "DotIsle-\xE7\x82\xB9\xE5\xB1\xBF-\xF0\x9F\x8E\xB5-\"\\\n\x01";
    std::string longInput;
    longInput.reserve(unit.size() * 4096u);
    for (int i = 0; i < 4096; ++i) {
        longInput.append(unit);
    }
    CHECK(longInput.size() > 65536u);

    const std::wstring wide = island::utf8::utf8ToWide(longInput);
    CHECK(island::utf8::wideToUtf8(wide) == longInput);

    const std::u16string u16 = island::utf8::utf8ToUtf16(longInput);
    CHECK(island::utf8::utf16ToUtf8(u16) == longInput);

    const std::string escaped = island::json_util::jsonEscape(longInput);
    CHECK(escaped.size() > longInput.size());
    for (unsigned char c : escaped) {
        CHECK(c >= 0x20u);
    }
}

void testClipboardUtf16SafeTruncationAndDoubleToIntGuards() {
    using island::clipboard_core::truncateUtf16Safe;
    using island::pe_int_guard::clampDoubleToInt;
    using island::pe_int_guard::roundDoubleToInt;

    // 1. UTF-16 代理对安全截断：Emoji (U+1F600 = D83D DE00) 与扩展汉字 (U+20000 = D840 DC00)
    const std::u16string emojiStr = {u'A', 0xD83Du, 0xDE00u, u'B'};
    bool truncated = false;
    // maxUnits=2 正好落在高代理 0xD83D 处 -> 回退为 "A"（绝不残留孤立高代理）
    const std::u16string cutMid = truncateUtf16Safe(emojiStr, 2, &truncated);
    CHECK(truncated && cutMid.size() == 1u && cutMid[0] == u'A');
    // maxUnits=3 包含完整代理对 -> "A😀"
    const std::u16string cutFull = truncateUtf16Safe(emojiStr, 3, &truncated);
    CHECK(truncated && cutFull.size() == 3u && cutFull[1] == 0xD83Du && cutFull[2] == 0xDE00u);
    // 单码元边界且首字符为代理对 -> 回退为空串
    const std::u16string onlyExtCjk = {0xD840u, 0xDC00u};
    const std::u16string cutOne = truncateUtf16Safe(onlyExtCjk, 1, &truncated);
    CHECK(truncated && cutOne.empty());
    // 无需截断 -> 原样返回
    const std::u16string noCut = truncateUtf16Safe(emojiStr, 10, &truncated);
    CHECK(!truncated && noCut == emojiStr);

    // 2. clampDoubleToInt / roundDoubleToInt（UBSan float-cast-overflow 零触发）
    const double nanVal = std::numeric_limits<double>::quiet_NaN();
    const double posInf = std::numeric_limits<double>::infinity();
    const double negInf = -std::numeric_limits<double>::infinity();

    CHECK(clampDoubleToInt<int64_t>(1e30, 0, std::numeric_limits<int64_t>::max(), 0) == std::numeric_limits<int64_t>::max());
    CHECK(clampDoubleToInt<int64_t>(9223372036854775808.0, 0, std::numeric_limits<int64_t>::max(), 0) == std::numeric_limits<int64_t>::max());
    CHECK(clampDoubleToInt<int64_t>(-1e30, 30, 3600, 600) == 30);
    CHECK(clampDoubleToInt<int64_t>(nanVal, 30, 3600, 600) == 600);
    CHECK(clampDoubleToInt<int64_t>(posInf, 30, 3600, 600) == 600);
    CHECK(clampDoubleToInt<int64_t>(negInf, 30, 3600, 600) == 600);
    CHECK(clampDoubleToInt<int64_t>(1200.0, 30, 3600, 600) == 1200);

    CHECK(clampDoubleToInt<uint64_t>(1e30, 0u, std::numeric_limits<uint64_t>::max(), 0u) == std::numeric_limits<uint64_t>::max());
    CHECK(clampDoubleToInt<uint64_t>(18446744073709551616.0, 0u, std::numeric_limits<uint64_t>::max(), 0u) == std::numeric_limits<uint64_t>::max());
    CHECK(clampDoubleToInt<uint64_t>(-5.0, 0u, 100u, 10u) == 0u);
    CHECK(clampDoubleToInt<unsigned>(1e20, 0u, std::numeric_limits<unsigned>::max(), 0u) == std::numeric_limits<unsigned>::max());
    CHECK(clampDoubleToInt<unsigned>(-1.0, 0u, 100u, 0u) == 0u);

    CHECK(roundDoubleToInt<int>(1e30, 1, 64, 10) == 64);
    CHECK(roundDoubleToInt<int>(-1e30, 1, 64, 10) == 1);
    CHECK(roundDoubleToInt<int>(nanVal, 1, 64, 10) == 10);
    CHECK(roundDoubleToInt<int>(posInf, 1, 64, 10) == 10);
    CHECK(roundDoubleToInt<int>(9.6, 1, 64, 10) == 10);
    CHECK(roundDoubleToInt<int>(9.4, 1, 64, 10) == 9);
}

void testIsValidUtf8Strict() {
    CHECK(island::utf8::isValidUtf8(""));
    CHECK(island::utf8::isValidUtf8("hello world"));
    CHECK(island::utf8::isValidUtf8("\xE4\xB8\xBB\xE5\xB1\x8F\xF0\x9F\x8E\xB5")); // "主屏🎵"
    CHECK(!island::utf8::isValidUtf8(std::string_view("\xFF\xFE", 2)));
    CHECK(!island::utf8::isValidUtf8(std::string_view("\xD6\xF7\xC6\xC1", 4))); // GBK "主屏"
    CHECK(!island::utf8::isValidUtf8(std::string_view("\x80", 1)));             // lone continuation
    CHECK(!island::utf8::isValidUtf8(std::string_view("\xC0\xAF", 2)));         // overlong '/'
    CHECK(!island::utf8::isValidUtf8(std::string_view("\xE2\x82", 2)));         // truncated 3-byte
    CHECK(!island::utf8::isValidUtf8(std::string_view("\xED\xA0\x80", 3)));     // UTF-16 high surrogate
    CHECK(!island::utf8::isValidUtf8(std::string_view("\xF4\x90\x80\x80", 4))); // > U+10FFFF
}

} // namespace

int main() {
    testUtf8EmptyAndAscii();
    testUtf8EmbeddedNul();
    testUtf8MultibyteAndSurrogatePairs();
    testUtf8InvalidSequencesAndLoneSurrogates();
    testJsonEscapeBasicsAndControlChars();
    testLongStrings();
    testClipboardUtf16SafeTruncationAndDoubleToIntGuards();
    testIsValidUtf8Strict();

    if (gFailures != 0) {
        std::fprintf(stderr, "utf8_and_json_util_test FAILED (%d failures)\n", gFailures);
        return 1;
    }
    std::printf("utf8_and_json_util_test PASSED\n");
    return 0;
}
