#ifndef ONLINE_LYRICS_PARSE_ONLY
#include "lyrics.h"
#endif
#include "apple_ttml_parse.h"
#include "online_lyrics_parse.h"

#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <limits>
#include <string>

#define CHECK(cond)                                                                                \
    do {                                                                                           \
        if (!(cond)) {                                                                             \
            std::fprintf(stderr, "[FAIL] CHECK failed at %s:%d: %s\n", __FILE__, __LINE__, #cond); \
            return 1;                                                                              \
        }                                                                                          \
    } while (0)

namespace {

int testLrcMemoryAmplificationBounds() {
    using namespace island::lyrics_parse;

    // 1. 40 KB 恶意重复时间戳放大测试：2000 个 [00:01.00] + 20 KB 正文
    std::string payload;
    payload.reserve(42000);
    for (int i = 0; i < 2000; ++i) {
        payload.append("[00:01.00]");
    }
    payload.append(20000, 'A');
    CHECK(payload.size() == 40000);

    auto lines = parseLrcLines(payload);
    CHECK(lines.size() == kMaxLrcTimestampsPerLine);
    size_t totalChars = 0;
    for (const auto& ln : lines) {
        CHECK(ln.at == 1000);
        CHECK(ln.text.size() == kMaxLrcLineTextBytes);
        totalChars += ln.text.size();
    }
    CHECK(totalChars == kMaxLrcTimestampsPerLine * kMaxLrcLineTextBytes);
    CHECK(totalChars <= kMaxTotalOutputChars);

    // 2. 多行总字符预算上限测试（超过 kMaxTotalOutputChars 时安全停止）
    std::string multiHeavy;
    std::string chunk(kMaxLrcLineTextBytes, 'B');
    for (int i = 0; i < 600; ++i) {
        multiHeavy.append("[00:01.00][00:02.00]");
        multiHeavy.append(chunk);
        multiHeavy.push_back('\n');
    }
    auto budgetLines = parseLrcLines(multiHeavy);
    CHECK(!budgetLines.empty());
    CHECK(budgetLines.size() <= kMaxOutputLines);
    size_t budgetChars = 0;
    for (const auto& ln : budgetLines) {
        CHECK(ln.text.size() <= kMaxLrcLineTextBytes);
        budgetChars += ln.text.size();
    }
    CHECK(budgetChars <= kMaxTotalOutputChars);

    // 3. 总输出行数上限测试（超过 kMaxOutputLines 时安全截断）
    std::string manyLines;
    manyLines.reserve(10000 * 16);
    for (int i = 0; i < 10000; ++i) {
        manyLines.append("[00:01.00]x\n");
    }
    auto capped = parseLrcLines(manyLines);
    CHECK(capped.size() == kMaxOutputLines);

    // 4. UTF-8 截断边界测试（不截断多字节中文字符）
    std::string utf8Line = "[00:05.00]";
    for (size_t i = 0; i < 2000; ++i) {
        utf8Line.append("歌"); // 3 bytes per char -> 6000 bytes > 4096
    }
    auto utf8Res = parseLrcLines(utf8Line);
    CHECK(utf8Res.size() == 1);
    CHECK(utf8Res[0].text.size() <= kMaxLrcLineTextBytes);
    CHECK(utf8Res[0].text.size() % 3 == 0);

    // 5. 超长分钟数时间戳溢出回绕防护
    CHECK(!parseStampMs("99999999999999999999999999:00.00").has_value());
    CHECK(!parseStampMs("20000:00.00").has_value());
    CHECK(parseStampMs("01:02.345").value_or(0) == 62345);

    std::printf("[PASS] testLrcMemoryAmplificationBounds\n");
    return 0;
}

int testWordLinesOverflowAndUbProtection() {
    using namespace island::lyrics_parse;

    // 1. KRC 有符号 64 位时间戳溢出 UB 用例：[9223372036854775807,100]<100,10,0>hi
    auto overflowKrc = parseWordLines("[9223372036854775807,100]<100,10,0>hi", "Krc");
    CHECK(overflowKrc.empty());

    // 2. UINT64_MAX 行时间戳与行时长拒绝
    auto u64MaxKrc = parseWordLines("[18446744073709551615,100]<100,10,0>hi", "Krc");
    CHECK(u64MaxKrc.empty());
    auto u64MaxLenFallback = parseWordLines("[1000,18446744073709551615]hello", "Krc");
    CHECK(u64MaxLenFallback.empty());

    // 3. 合法行时间戳 + 极端逐字标签偏移（INT64_MAX 正溢出 & INT64_MIN 负偏移）
    auto tagOverflow = parseWordLines("[1000,500]<9223372036854775807,10,0>bad<100,200,0>good", "Krc");
    CHECK(tagOverflow.size() == 1);
    CHECK(tagOverflow[0].text == "good");
    CHECK(tagOverflow[0].words.size() == 1);
    CHECK(tagOverflow[0].words[0].at == 1100);
    CHECK(tagOverflow[0].words[0].until == 1300);

    auto negMinTag = parseWordLines("[1000,500]<-9223372036854775808,100,0>clamped", "Krc");
    CHECK(negMinTag.size() == 1);
    CHECK(negMinTag[0].words.size() == 1);
    CHECK(negMinTag[0].words[0].at == 0);
    CHECK(negMinTag[0].words[0].until == 100);

    // 4. 安全算术辅助函数边界单测
    constexpr uint64_t kU64Max = std::numeric_limits<uint64_t>::max();
    constexpr int64_t kI64Max = std::numeric_limits<int64_t>::max();
    constexpr int64_t kI64Min = std::numeric_limits<int64_t>::min();

    CHECK(!checkedAddU64(kU64Max, 1ULL).has_value());
    CHECK(checkedAddU64(100ULL, 200ULL).value_or(0) == 300ULL);
    CHECK(saturatingAddU64(kU64Max, 6000ULL) == kU64Max);

    CHECK(!checkedMulU64(kU64Max, 2ULL).has_value());
    CHECK(!checkedMulU64(1ULL << 40, 1ULL << 40).has_value());
    CHECK(checkedMulU64(0ULL, kU64Max).value_or(1) == 0ULL);
    CHECK(checkedMulU64(123ULL, 456ULL).value_or(0) == 56088ULL);

    CHECK(!checkedAddSignedOffset(static_cast<uint64_t>(kI64Max), 100).has_value());
    CHECK(!checkedAddSignedOffset(1000ULL, kI64Max).has_value());
    CHECK(checkedAddSignedOffset(1000ULL, kI64Min).value_or(1) == 0ULL);
    CHECK(checkedAddSignedOffset(1000ULL, -250).value_or(0) == 750ULL);
    CHECK(checkedAddSignedOffset(1000ULL, 250).value_or(0) == 1250ULL);

    CHECK(!safeScaledOffset(2ULL, kU64Max, 5ULL).has_value());
    CHECK(!safeScaledOffset(1ULL, 1000ULL, 0ULL).has_value());
    CHECK(safeScaledOffset(3ULL, 1000ULL, 4ULL).value_or(0) == 750ULL);

    std::printf("[PASS] testWordLinesOverflowAndUbProtection\n");
    return 0;
}

int testSafeDoubleToU64() {
    using namespace island::lyrics_parse;

    const double qnan = std::numeric_limits<double>::quiet_NaN();
    const double pinf = std::numeric_limits<double>::infinity();
    const double ninf = -std::numeric_limits<double>::infinity();

    CHECK(!safeDoubleToU64(qnan).has_value());
    CHECK(!safeDoubleToU64(pinf).has_value());
    CHECK(!safeDoubleToU64(ninf).has_value());
    CHECK(!safeDoubleToU64(-1.0).has_value());
    CHECK(!safeDoubleToU64(-0.0001).has_value());
    CHECK(!safeDoubleToU64(kMaxSafeDoubleU64 + 1.0).has_value());
    CHECK(!safeDoubleToU64(18446744073709551616.0).has_value()); // 2^64
    CHECK(!safeDoubleToU64(1e308).has_value());

    CHECK(safeDoubleToU64(-0.0).has_value() && *safeDoubleToU64(-0.0) == 0ULL);
    CHECK(safeDoubleToU64(0.0).has_value() && *safeDoubleToU64(0.0) == 0ULL);
    CHECK(safeDoubleToU64(1234.9).has_value() && *safeDoubleToU64(1234.9) == 1234ULL);
    CHECK(safeDoubleToU64(kMaxSafeDoubleU64).has_value() &&
          *safeDoubleToU64(kMaxSafeDoubleU64) == 9007199254740991ULL);

    CHECK(safeDoubleToU64(static_cast<double>(kMaxLyricTimestampMs), static_cast<double>(kMaxLyricTimestampMs)).value_or(0) ==
          kMaxLyricTimestampMs);
    CHECK(!safeDoubleToU64(static_cast<double>(kMaxLyricTimestampMs) + 1.0, static_cast<double>(kMaxLyricTimestampMs)).has_value());

    std::printf("[PASS] testSafeDoubleToU64\n");
    return 0;
}

int testNormalLrcAndWordRegressions() {
    using namespace island::lyrics_parse;

    // 1. 正常 LRC + BOM + 双时间戳 + 译文合并
    auto lrc = parseLrcLines("\xef\xbb\xbf[00:01.00][00:05.00]晚风轻吹\r\n[00:03.50]夜色温柔\n");
    CHECK(lrc.size() == 3);
    CHECK(lrc[0].at == 1000 && lrc[0].text == "晚风轻吹" && lrc[0].until == 3500);
    CHECK(lrc[1].at == 3500 && lrc[1].text == "夜色温柔" && lrc[1].until == 5000);
    CHECK(lrc[2].at == 5000 && lrc[2].text == "晚风轻吹" && lrc[2].until == 11000);

    auto trans = parseLrcLines("[00:01.20]Evening breeze\n[00:03.50]Gentle night\n");
    attachSecondary(lrc, trans, false);
    CHECK(lrc[0].translation == "Evening breeze");
    CHECK(lrc[1].translation == "Gentle night");

    // 2. 正常 KRC 逐字解析与无标签降级分字
    auto krc = parseWordLines("[1000,2000]<0,500,0>晚<500,500,0>风\n[4000,1200]星辰\n", "Krc");
    CHECK(krc.size() == 2);
    CHECK(krc[0].at == 1000 && krc[0].text == "晚风");
    CHECK(krc[0].words.size() == 2);
    CHECK(krc[0].words[0].at == 1000 && krc[0].words[0].until == 1500 && krc[0].words[0].text == "晚");
    CHECK(krc[0].words[1].at == 1500 && krc[0].words[1].until == 2000 && krc[0].words[1].text == "风");
    CHECK(krc[1].at == 4000 && krc[1].text == "星辰");
    CHECK(krc[1].words.size() == 2);
    CHECK(krc[1].words[0].text == "星" && krc[1].words[1].text == "辰");
    CHECK(krc[1].words[0].at == 4000 && krc[1].words[1].until == 5200);

    // 3. 正常 YRC 与 QRC 解析 + 增强 LRC 序列化
    auto yrc = parseWordLines("[1000,1500](1000,700,0)Hello (1700,800,0)World\n", "Yrc");
    CHECK(yrc.size() == 1);
    CHECK(yrc[0].text == "Hello World");
    CHECK(yrc[0].words.size() == 2);
    const std::string enhanced = serializeToEnhancedLrc(yrc);
    CHECK(enhanced.find("[00:01.000]<00:01.000>Hello <00:01.700>World<00:02.500>") != std::string::npos);

    auto qrc = parseWordLines("<Lyric_1 LyricContent=\"[2000,1000]月(2000,400)光(2400,600)\"/>", "Qrc");
    CHECK(qrc.size() == 1);
    CHECK(qrc[0].text == "月光");
    CHECK(qrc[0].words.size() == 2);
    CHECK(qrc[0].words[0].at == 2000 && qrc[0].words[0].until == 2400);
    CHECK(qrc[0].words[1].at == 2400 && qrc[0].words[1].until == 3000);

    std::printf("[PASS] testNormalLrcAndWordRegressions\n");
    return 0;
}

bool isValidUtf8(std::string_view s) {
    size_t i = 0;
    while (i < s.size()) {
        const uint8_t b0 = static_cast<uint8_t>(s[i]);
        if (b0 <= 0x7Fu) {
            ++i;
            continue;
        }
        if (b0 >= 0xC2u && b0 <= 0xDFu) {
            if (i + 2 > s.size()) return false;
            const uint8_t b1 = static_cast<uint8_t>(s[i + 1]);
            if ((b1 & 0xC0u) != 0x80u) return false;
            i += 2;
            continue;
        }
        if (b0 >= 0xE0u && b0 <= 0xEFu) {
            if (i + 3 > s.size()) return false;
            const uint8_t b1 = static_cast<uint8_t>(s[i + 1]);
            const uint8_t b2 = static_cast<uint8_t>(s[i + 2]);
            if ((b1 & 0xC0u) != 0x80u || (b2 & 0xC0u) != 0x80u) return false;
            if (b0 == 0xE0u && b1 < 0xA0u) return false;
            if (b0 == 0xEDu && b1 >= 0xA0u) return false;
            i += 3;
            continue;
        }
        if (b0 >= 0xF0u && b0 <= 0xF4u) {
            if (i + 4 > s.size()) return false;
            const uint8_t b1 = static_cast<uint8_t>(s[i + 1]);
            const uint8_t b2 = static_cast<uint8_t>(s[i + 2]);
            const uint8_t b3 = static_cast<uint8_t>(s[i + 3]);
            if ((b1 & 0xC0u) != 0x80u || (b2 & 0xC0u) != 0x80u || (b3 & 0xC0u) != 0x80u) return false;
            if (b0 == 0xF0u && b1 < 0x90u) return false;
            if (b0 == 0xF4u && b1 >= 0x90u) return false;
            i += 4;
            continue;
        }
        return false;
    }
    return true;
}

int testWordLinesBoundaryRegressions() {
    using namespace island::lyrics_parse;

    // 1. 单行超过 1024 个逐字标签（KRC / YRC / QRC）：截断至 kMaxWordsPerLine 且不混入原始标签标记
    {
        std::string krc = "[0,2000]";
        std::string yrc = "[0,2000]";
        std::string qrc = "[0,2000]";
        std::string expected;
        expected.reserve(kMaxWordsPerLine);
        for (size_t i = 0; i < 1030; ++i) {
            const char ch = static_cast<char>('A' + (i % 26));
            if (i < kMaxWordsPerLine) expected.push_back(ch);
            krc.append("<" + std::to_string(i * 10) + ",10,0>");
            krc.push_back(ch);
            yrc.append("(" + std::to_string(i * 10) + ",10,0)");
            yrc.push_back(ch);
            qrc.push_back(ch);
            qrc.append("(" + std::to_string(i * 10) + ",10)");
        }

        auto krcRes = parseWordLines(krc, "Krc");
        CHECK(krcRes.size() == 1);
        CHECK(krcRes[0].words.size() == kMaxWordsPerLine);
        CHECK(krcRes[0].text == expected);
        CHECK(krcRes[0].text.find('<') == std::string::npos);
        CHECK(krcRes[0].text.find('>') == std::string::npos);
        CHECK(krcRes[0].words.back().text == std::string(1, expected.back()));
        std::string krcConcat;
        for (const auto& w : krcRes[0].words) krcConcat.append(w.text);
        CHECK(krcConcat == krcRes[0].text);
        CHECK(isValidUtf8(serializeToEnhancedLrc(krcRes)));

        auto yrcRes = parseWordLines(yrc, "Yrc");
        CHECK(yrcRes.size() == 1);
        CHECK(yrcRes[0].words.size() == kMaxWordsPerLine);
        CHECK(yrcRes[0].text == expected);
        CHECK(yrcRes[0].text.find('(') == std::string::npos);
        CHECK(yrcRes[0].text.find(')') == std::string::npos);
        CHECK(yrcRes[0].words.back().text == std::string(1, expected.back()));
        std::string yrcConcat;
        for (const auto& w : yrcRes[0].words) yrcConcat.append(w.text);
        CHECK(yrcConcat == yrcRes[0].text);

        auto qrcRes = parseWordLines(qrc, "Qrc");
        CHECK(qrcRes.size() == 1);
        CHECK(qrcRes[0].words.size() == kMaxWordsPerLine);
        CHECK(qrcRes[0].text == expected);
        CHECK(qrcRes[0].text.find('(') == std::string::npos);
        CHECK(qrcRes[0].text.find(')') == std::string::npos);
        CHECK(qrcRes[0].words.back().text == std::string(1, expected.back()));
        std::string qrcConcat;
        for (const auto& w : qrcRes[0].words) qrcConcat.append(w.text);
        CHECK(qrcConcat == qrcRes[0].text);
    }

    // 2. 无标签 KRC 长行（1500 个 'a'）：ln.text 与 words 覆盖范围一致且增强 LRC 序列化无尾部丢失
    {
        std::string longPlain = "[0,1000]" + std::string(1500, 'a');
        auto res = parseWordLines(longPlain, "Krc");
        CHECK(res.size() == 1);
        CHECK(res[0].words.size() == kMaxWordsPerLine);
        CHECK(res[0].text.size() == kMaxWordsPerLine);
        std::string concat;
        for (const auto& w : res[0].words) concat.append(w.text);
        CHECK(concat == res[0].text);

        const std::string enhanced = serializeToEnhancedLrc(res);
        size_t aCount = 0;
        for (char c : enhanced) {
            if (c == 'a') ++aCount;
        }
        CHECK(aCount == res[0].text.size());
        CHECK(aCount == kMaxWordsPerLine);
    }

    // 3. 无标签 KRC 超长中文（1400 个 "歌"，4200 字节）与 4093/4094/4095/4096/4097 字节 UTF-8 边界校验
    {
        std::string zh1400 = "[0,1000]";
        for (size_t i = 0; i < 1400; ++i) zh1400.append("歌");
        auto res = parseWordLines(zh1400, "Krc");
        CHECK(res.size() == 1);
        CHECK(isValidUtf8(res[0].text));
        CHECK(res[0].words.size() == kMaxWordsPerLine);
        CHECK(res[0].text.size() == kMaxWordsPerLine * 3);
        std::string concat;
        for (const auto& w : res[0].words) {
            CHECK(isValidUtf8(w.text));
            CHECK(w.text == "歌");
            concat.append(w.text);
        }
        CHECK(concat == res[0].text);
        CHECK(isValidUtf8(serializeToEnhancedLrc(res)));

        // 加固 truncateUtf8 校验：即使 s.size() <= maxBytes 也不会保留尾部截断的不完整或非法 UTF-8 字节序列
        CHECK(truncateUtf8(std::string_view("歌\xE6", 4), 4) == "歌");
        CHECK(truncateUtf8(std::string_view("歌\xE6\xAD", 5), 10) == "歌");
        CHECK(truncateUtf8(std::string_view("歌\xF0\x9F\x8E", 6), 10) == "歌");
        CHECK(truncateUtf8(std::string_view("abc\xC2", 4), 4) == "abc");
        CHECK(truncateUtf8(std::string_view("歌\x80", 4), 10) == "歌");
        CHECK(truncateUtf8(std::string_view("\x80\x80", 2), 2).empty());
        CHECK(truncateUtf8("歌", 1).empty());
        CHECK(truncateUtf8("歌", 2).empty());
        CHECK(truncateUtf8("歌", 3) == "歌");

        // 链式残缺首字节与尾部非法 RFC-3629 序列回退校验
        CHECK(truncateUtf8(std::string_view("歌\xE6\xE6", 5), 100) == "歌");
        CHECK(truncateUtf8(std::string_view("歌\xE6\xE6\xE6", 6), 100) == "歌");
        CHECK(truncateUtf8(std::string_view("歌\xF0\x9F\xE6\xAD\xC2", 8), 100) == "歌");
        CHECK(truncateUtf8(std::string_view("\xE6\xE6\xC2", 3), 100).empty());
        CHECK(truncateUtf8(std::string_view("歌\xC0\xAF", 5), 100) == "歌");
        CHECK(truncateUtf8(std::string_view("歌\xE0\x80\xAF", 6), 100) == "歌");
        CHECK(truncateUtf8(std::string_view("歌\xED\xA0\x80", 6), 100) == "歌");
        CHECK(truncateUtf8(std::string_view("歌\xF0\x80\x80\xAF", 7), 100) == "歌");
        CHECK(truncateUtf8(std::string_view("歌\xF4\x90\x80\x80", 7), 100) == "歌");
        CHECK(truncateUtf8(std::string_view("歌\xFF\xFE", 5), 100) == "歌");

        // 带标签 KRC 与 LRC 尾部连续残缺首字节校验
        {
            const std::string taggedMalformed =
                std::string("[0,1000]<0,500,0>") + std::string("歌\xE6\xE6", 5) + "<500,500,0>风";
            auto taggedRes = parseWordLines(taggedMalformed, "Krc");
            CHECK(taggedRes.size() == 1);
            CHECK(taggedRes[0].text == "歌风");
            CHECK(taggedRes[0].words.size() == 2);
            CHECK(taggedRes[0].words[0].text == "歌");
            CHECK(taggedRes[0].words[1].text == "风");
            CHECK(isValidUtf8(taggedRes[0].text));
            CHECK(isValidUtf8(serializeToEnhancedLrc(taggedRes)));

            const std::string taggedPureInvalidFirst =
                std::string("[0,1000]<0,500,0>") + std::string("\xE6\xE6", 2) + "<500,500,0>风";
            auto taggedSkipRes = parseWordLines(taggedPureInvalidFirst, "Krc");
            CHECK(taggedSkipRes.size() == 1);
            CHECK(taggedSkipRes[0].text == "风");
            CHECK(taggedSkipRes[0].words.size() == 1);
            CHECK(taggedSkipRes[0].words[0].text == "风");
            CHECK(isValidUtf8(serializeToEnhancedLrc(taggedSkipRes)));

            const std::string lrcMalformed = std::string("[00:01.00]") + std::string("歌\xE6\xE6", 5);
            auto lrcMalRes = parseLrcLines(lrcMalformed);
            CHECK(lrcMalRes.size() == 1);
            CHECK(lrcMalRes[0].text == "歌");
            CHECK(isValidUtf8(lrcMalRes[0].text));
        }

        // 内嵌非法 UTF-8 字节（合法字符 + 非法首字节/非法序列 + ASCII/空格）：truncateUtf8 / sanitizeUtf8 / 带标签 KRC/YRC/QRC / LRC / 序列化
        {
            CHECK(truncateUtf8(std::string_view("歌\xE6" "A", 5), 100) == "歌");
            CHECK(isValidUtf8(truncateUtf8(std::string_view("歌\xE6" "A", 5), 100)));
            CHECK(truncateUtf8(std::string_view("歌\xE6 ", 5), 100) == "歌");
            CHECK(isValidUtf8(truncateUtf8(std::string_view("歌\xE6 ", 5), 100)));
            CHECK(truncateUtf8(std::string_view("歌\xC0\xAF" "A", 6), 100) == "歌");
            CHECK(truncateUtf8(std::string_view("歌\xED\xA0\x80" "A", 7), 100) == "歌");
            CHECK(truncateUtf8(std::string_view("歌\xF4\x90\x80\x80" "A", 8), 100) == "歌");
            CHECK(truncateUtf8(std::string_view("\xE6" "A", 2), 100).empty());

            CHECK(sanitizeUtf8(std::string_view("歌\xE6" "A", 5), 100) == "歌A");
            CHECK(sanitizeUtf8(std::string_view("歌\xE6 ", 5), 100) == "歌 ");
            CHECK(sanitizeUtf8(std::string_view("歌\xC0\xAF" "A", 6), 100) == "歌A");
            CHECK(sanitizeUtf8(std::string_view("歌\xE0\x80\xAF" "A", 7), 100) == "歌A");
            CHECK(sanitizeUtf8(std::string_view("歌\xED\xA0\x80" "A", 7), 100) == "歌A");
            CHECK(sanitizeUtf8(std::string_view("歌\xF4\x90\x80\x80" "A", 8), 100) == "歌A");
            CHECK(sanitizeUtf8(std::string_view("歌\xFF\x80风", 8), 100) == "歌风");

            // 带标签 KRC: "歌\xE6 "、"歌\xC0\xAF" "A"、"歌\xED\xA0\x80" "A"、"歌\xF4\x90\x80\x80" "A"
            {
                const std::string krcTrailingSpace = std::string("[0,1000]<0,500,0>") + std::string("歌\xE6 ", 5);
                auto krcSpaceRes = parseWordLines(krcTrailingSpace, "Krc");
                CHECK(krcSpaceRes.size() == 1);
                CHECK(krcSpaceRes[0].text == "歌");
                CHECK(isValidUtf8(krcSpaceRes[0].text));
                CHECK(krcSpaceRes[0].words.size() == 1);
                CHECK(krcSpaceRes[0].words[0].text == "歌 ");
                CHECK(isValidUtf8(krcSpaceRes[0].words[0].text));
                CHECK(isValidUtf8(serializeToEnhancedLrc(krcSpaceRes)));
            }
            {
                const std::string krcEmbedded =
                    std::string("[0,1000]<0,200,0>") + std::string("歌\xC0\xAF" "A", 6) +
                    "<200,200,0>" + std::string("歌\xED\xA0\x80" "B", 7) +
                    "<400,200,0>" + std::string("歌\xF4\x90\x80\x80" "C", 8) +
                    "<600,200,0>" + std::string("歌\xE6" "D", 5);
                auto krcEmbRes = parseWordLines(krcEmbedded, "Krc");
                CHECK(krcEmbRes.size() == 1);
                CHECK(krcEmbRes[0].text == "歌A歌B歌C歌D");
                CHECK(isValidUtf8(krcEmbRes[0].text));
                CHECK(krcEmbRes[0].words.size() == 4);
                CHECK(krcEmbRes[0].words[0].text == "歌A");
                CHECK(krcEmbRes[0].words[1].text == "歌B");
                CHECK(krcEmbRes[0].words[2].text == "歌C");
                CHECK(krcEmbRes[0].words[3].text == "歌D");
                for (const auto& w : krcEmbRes[0].words) CHECK(isValidUtf8(w.text));
                CHECK(isValidUtf8(serializeToEnhancedLrc(krcEmbRes)));
            }
            // 带标签 YRC 与 YRC 降级 LRC 行
            {
                const std::string yrcEmbedded =
                    std::string("[0,1000](0,500,0)") + std::string("歌\xE6 ", 5) +
                    "(500,500,0)" + std::string("风\xC0\xAF" "A", 6) + "\n" +
                    "[00:02.00]" + std::string("月\xED\xA0\x80" "A", 7) + "\n";
                auto yrcEmbRes = parseWordLines(yrcEmbedded, "Yrc");
                CHECK(yrcEmbRes.size() == 2);
                CHECK(yrcEmbRes[0].text == "歌 风A");
                CHECK(isValidUtf8(yrcEmbRes[0].text));
                CHECK(yrcEmbRes[0].words.size() == 2);
                CHECK(yrcEmbRes[0].words[0].text == "歌 ");
                CHECK(yrcEmbRes[0].words[1].text == "风A");
                CHECK(yrcEmbRes[1].text == "月A");
                CHECK(isValidUtf8(yrcEmbRes[1].text));
                CHECK(isValidUtf8(serializeToEnhancedLrc(yrcEmbRes)));
            }
            // 带标签 QRC 内嵌非法序列
            {
                const std::string qrcEmbedded =
                    std::string("[0,1000]") + std::string("歌\xE6" "A", 5) + "(0,500)" +
                    std::string("风\xF4\x90\x80\x80" "B", 8) + "(500,500)";
                auto qrcEmbRes = parseWordLines(qrcEmbedded, "Qrc");
                CHECK(qrcEmbRes.size() == 1);
                CHECK(qrcEmbRes[0].text == "歌A风B");
                CHECK(isValidUtf8(qrcEmbRes[0].text));
                CHECK(qrcEmbRes[0].words.size() == 2);
                CHECK(qrcEmbRes[0].words[0].text == "歌A");
                CHECK(qrcEmbRes[0].words[1].text == "风B");
                CHECK(isValidUtf8(serializeToEnhancedLrc(qrcEmbRes)));
            }
            // LRC 正文内嵌非法序列（含合法字符 + 非法字节 + ASCII/空格）
            {
                const std::string lrcEmbedded =
                    std::string("[00:01.00]") + std::string("歌\xE6 ", 5) + "\n" +
                    "[00:02.00]" + std::string("歌\xE6" "A", 5) + "\n" +
                    "[00:03.00]" + std::string("歌\xC0\xAF" "A", 6) + "\n" +
                    "[00:04.00]" + std::string("歌\xED\xA0\x80\xF4\x90\x80\x80" "B", 11) + "\n" +
                    "[00:05.00]" + std::string("\xE6   \xC0\xAF", 6) + "\n";
                auto lrcEmbRes = parseLrcLines(lrcEmbedded);
                CHECK(lrcEmbRes.size() == 4);
                CHECK(lrcEmbRes[0].text == "歌");
                CHECK(lrcEmbRes[1].text == "歌A");
                CHECK(lrcEmbRes[2].text == "歌A");
                CHECK(lrcEmbRes[3].text == "歌B");
                for (const auto& ln : lrcEmbRes) CHECK(isValidUtf8(ln.text));
                CHECK(isValidUtf8(serializeToEnhancedLrc(lrcEmbRes)));
            }
            // 序列化路径兜底防御：即使外部手工构造含非法 UTF-8 的 LyricLine，输出仍保证合法 UTF-8
            {
                LyricLine dirty;
                dirty.at = 1000;
                dirty.until = 2000;
                dirty.text = std::string("歌\xE6" "A", 5);
                dirty.translation = std::string("译\xC0\xAF" "B", 6);
                dirty.words.push_back(WordSpan{1000, 2000, std::string("歌\xE6 ", 5)});
                const std::string serialized = serializeToEnhancedLrc({dirty});
                CHECK(isValidUtf8(serialized));
                CHECK(serialized.find("歌 ") != std::string::npos);
                CHECK(serialized.find("译B") != std::string::npos);
            }
        }

        // 无标签 KRC RFC-3629 非法序列整段跳过（overlong / 代理区 / 超 U+10FFFF / 非法首字节）
        {
            std::string badSeqs;
            badSeqs.append("\xC0\xAF", 2);         // overlong '/'
            badSeqs.append("\xC1\xBF", 2);         // overlong 2-byte
            badSeqs.append("\xE0\x80\xAF", 3);     // overlong 3-byte
            badSeqs.append("\xE0\x9F\xBF", 3);     // overlong 3-byte upper
            badSeqs.append("\xED\xA0\x80", 3);     // UTF-16 surrogate U+D800
            badSeqs.append("\xED\xBF\xBF", 3);     // UTF-16 surrogate U+DFFF
            badSeqs.append("\xF0\x80\x80\xAF", 4); // overlong 4-byte
            badSeqs.append("\xF0\x8F\xBF\xBF", 4); // overlong 4-byte upper
            badSeqs.append("\xF4\x90\x80\x80", 4); // > U+10FFFF (U+110000)
            badSeqs.append("\xF5\x80\x80\x80", 4); // invalid lead >= 0xF5
            badSeqs.append("\xFE\xFF\x80", 3);     // invalid bytes & stray continuation

            auto mixedRes = parseWordLines("[0,1000]前" + badSeqs + "后", "Krc");
            CHECK(mixedRes.size() == 1);
            CHECK(mixedRes[0].text == "前后");
            CHECK(mixedRes[0].words.size() == 2);
            CHECK(mixedRes[0].words[0].text == "前");
            CHECK(mixedRes[0].words[1].text == "后");
            CHECK(isValidUtf8(mixedRes[0].text));
            for (const auto& w : mixedRes[0].words) CHECK(isValidUtf8(w.text));
            CHECK(isValidUtf8(serializeToEnhancedLrc(mixedRes)));

            auto onlyBadRes = parseWordLines("[0,1000]" + badSeqs, "Krc");
            CHECK(onlyBadRes.empty());

            // 合法 RFC-3629 临界码点必须完整保留
            std::string validBounds;
            validBounds.append("\xC2\x80", 2);         // U+0080 (min 2-byte)
            validBounds.append("\xE0\xA0\x80", 3);     // U+0800 (min 3-byte)
            validBounds.append("\xED\x9F\xBF", 3);     // U+D7FF (before surrogates)
            validBounds.append("\xEE\x80\x80", 3);     // U+E000 (after surrogates)
            validBounds.append("\xF0\x90\x80\x80", 4); // U+10000 (min 4-byte)
            validBounds.append("\xF4\x8F\xBF\xBF", 4); // U+10FFFF (max Unicode)
            CHECK(isValidUtf8(validBounds));

            auto validBoundRes = parseWordLines("[0,1000]" + validBounds, "Krc");
            CHECK(validBoundRes.size() == 1);
            CHECK(validBoundRes[0].text == validBounds);
            CHECK(validBoundRes[0].words.size() == 6);
            CHECK(isValidUtf8(validBoundRes[0].text));
            for (const auto& w : validBoundRes[0].words) CHECK(isValidUtf8(w.text));
            CHECK(isValidUtf8(serializeToEnhancedLrc(validBoundRes)));
        }

        // 覆盖 4093/4094/4095/4096/4097 字节边界（3 字节中文与 4 字节 UTF-8）
        const size_t targetSizes[] = {4093, 4094, 4095, 4096, 4097};
        for (size_t target : targetSizes) {
            // 构造总字节数严格等于 target 的合法 UTF-8 中文串（前缀 0~2 个 'x' + 若干 "歌"）
            const size_t zhCount = target / 3;
            const size_t pad = target % 3;
            std::string body(pad, 'x');
            for (size_t i = 0; i < zhCount; ++i) body.append("歌");
            CHECK(body.size() == target);
            CHECK(isValidUtf8(body));

            const std::string_view trunc = truncateUtf8(body, kMaxLrcLineTextBytes);
            CHECK(trunc.size() <= kMaxLrcLineTextBytes);
            CHECK(isValidUtf8(trunc));

            auto lrcRes = parseLrcLines("[00:01.00]" + body);
            CHECK(lrcRes.size() == 1);
            CHECK(lrcRes[0].text.size() <= kMaxLrcLineTextBytes);
            CHECK(isValidUtf8(lrcRes[0].text));

            auto krcRes = parseWordLines("[0,1000]" + body, "Krc");
            CHECK(krcRes.size() == 1);
            CHECK(krcRes[0].text.size() <= kMaxLrcLineTextBytes);
            CHECK(isValidUtf8(krcRes[0].text));
            std::string krcConcat;
            for (const auto& w : krcRes[0].words) {
                CHECK(isValidUtf8(w.text));
                krcConcat.append(w.text);
            }
            CHECK(krcConcat == krcRes[0].text);
            CHECK(isValidUtf8(serializeToEnhancedLrc(krcRes)));
        }

        // 4 字节 UTF-8 在 4093~4097 字节边界触发 kMaxLrcLineTextBytes 截断且码点数 <= kMaxWordsPerLine
        for (size_t target : targetSizes) {
            const size_t emojiCount = target / 4;
            const size_t pad = target % 4;
            std::string body(pad, 'x');
            for (size_t i = 0; i < emojiCount; ++i) body.append("\xF0\x9F\x8E\xB5"); // 🎵 (4 bytes)
            CHECK(body.size() == target);
            CHECK(isValidUtf8(body));

            auto krcRes = parseWordLines("[0,1000]" + body, "Krc");
            CHECK(krcRes.size() == 1);
            CHECK(krcRes[0].text.size() <= kMaxLrcLineTextBytes);
            CHECK(krcRes[0].words.size() <= kMaxWordsPerLine);
            CHECK(isValidUtf8(krcRes[0].text));
            std::string krcConcat;
            for (const auto& w : krcRes[0].words) {
                CHECK(isValidUtf8(w.text));
                krcConcat.append(w.text);
            }
            CHECK(krcConcat == krcRes[0].text);
            CHECK(isValidUtf8(serializeToEnhancedLrc(krcRes)));
        }
    }

    std::printf("[PASS] testWordLinesBoundaryRegressions\n");
    return 0;
}

int testAppleTtmlJsonUnescapeAndSurrogates() {
    using namespace island::apple_ttml;

    // 1. Valid UTF-16 surrogate pairs -> RFC 3629 4-byte UTF-8
    {
        const std::string note = jsonUnescapeField(R"({"ttml":"\uD83C\uDFB5"})", "ttml");
        CHECK(note == "\xF0\x9F\x8E\xB5");
        CHECK(isValidUtf8(note));

        const std::string smile = jsonUnescapeField(R"({"ttml":"Hi \uD83D\uDE00!"})", "ttml");
        CHECK(smile == "Hi \xF0\x9F\x98\x80!");
        CHECK(isValidUtf8(smile));

        const std::string minSupp = jsonUnescapeField(R"({"ttml":"\uD800\uDC00"})", "ttml");
        CHECK(minSupp == "\xF0\x90\x80\x80");
        CHECK(isValidUtf8(minSupp));

        const std::string rareCjk = jsonUnescapeField(R"({"ttml":"\uD840\uDC00"})", "ttml");
        CHECK(rareCjk == "\xF0\xA0\x80\x80");
        CHECK(isValidUtf8(rareCjk));

        const std::string maxUnicode = jsonUnescapeField(R"({"ttml":"\uDBFF\uDFFF"})", "ttml");
        CHECK(maxUnicode == "\xF4\x8F\xBF\xBF");
        CHECK(isValidUtf8(maxUnicode));
    }

    // 2. Unpaired high & low surrogates -> U+FFFD (EF BF BD)
    {
        const std::string loneHighEnd = jsonUnescapeField(R"({"ttml":"\uD83C"})", "ttml");
        CHECK(loneHighEnd == "\xEF\xBF\xBD");
        CHECK(isValidUtf8(loneHighEnd));

        const std::string loneHighAscii = jsonUnescapeField(R"({"ttml":"\uD83Cabc"})", "ttml");
        CHECK(loneHighAscii == "\xEF\xBF\xBD" "abc");
        CHECK(isValidUtf8(loneHighAscii));

        const std::string loneHighBmp = jsonUnescapeField(R"({"ttml":"\uD83C\u0041"})", "ttml");
        CHECK(loneHighBmp == "\xEF\xBF\xBD" "A");
        CHECK(isValidUtf8(loneHighBmp));

        const std::string highThenPair = jsonUnescapeField(R"({"ttml":"\uD83C\uD83C\uDFB5"})", "ttml");
        CHECK(highThenPair == "\xEF\xBF\xBD\xF0\x9F\x8E\xB5");
        CHECK(isValidUtf8(highThenPair));

        const std::string loneLow = jsonUnescapeField(R"({"ttml":"\uDFB5"})", "ttml");
        CHECK(loneLow == "\xEF\xBF\xBD");
        CHECK(isValidUtf8(loneLow));

        const std::string reversedPair = jsonUnescapeField(R"({"ttml":"\uDFB5\uD83C"})", "ttml");
        CHECK(reversedPair == "\xEF\xBF\xBD\xEF\xBF\xBD");
        CHECK(isValidUtf8(reversedPair));
    }

    // 3. Invalid non-hex and truncated \uXXXX escapes: maximal-subpart-style replacement.
    // Emit exactly one U+FFFD and consume only through 'u' (the for-loop ++i steps past 'u'),
    // so subsequent hex/non-hex characters are re-parsed as literal text instead of being
    // swallowed, while closing quotes and backslash escapes are never crossed. Never emit NUL.
    {
        const std::string badHex = jsonUnescapeField(R"({"ttml":"a\uZZZZb"})", "ttml");
        CHECK(badHex.find('\0') == std::string::npos);
        CHECK(badHex == "a\xEF\xBF\xBD" "ZZZZb");
        CHECK(isValidUtf8(badHex));

        const std::string partialHex = jsonUnescapeField(R"({"ttml":"a\u12G4b"})", "ttml");
        CHECK(partialHex.find('\0') == std::string::npos);
        CHECK(partialHex == "a\xEF\xBF\xBD" "12G4b");
        CHECK(isValidUtf8(partialHex));

        const std::string truncEnd = jsonUnescapeField(R"({"ttml":"ok\u12"})", "ttml");
        CHECK(truncEnd.find('\0') == std::string::npos);
        CHECK(truncEnd == "ok\xEF\xBF\xBD" "12");
        CHECK(isValidUtf8(truncEnd));

        const std::string truncBeforePair = jsonUnescapeField(R"({"ttml":"\u12\uD83C\uDFB5"})", "ttml");
        CHECK(truncBeforePair.find('\0') == std::string::npos);
        CHECK(truncBeforePair == "\xEF\xBF\xBD" "12" "\xF0\x9F\x8E\xB5");
        CHECK(isValidUtf8(truncBeforePair));

        const std::string highThenBadHex = jsonUnescapeField(R"({"ttml":"\uD83C\uZZZZ"})", "ttml");
        CHECK(highThenBadHex.find('\0') == std::string::npos);
        CHECK(highThenBadHex == "\xEF\xBF\xBD\xEF\xBF\xBD" "ZZZZ");
        CHECK(isValidUtf8(highThenBadHex));

        const std::string zzPrefix = jsonUnescapeField(R"({"ttml":"x\uZZ12y"})", "ttml");
        CHECK(zzPrefix.find('\0') == std::string::npos);
        CHECK(zzPrefix.find('2') != std::string::npos);
        CHECK(zzPrefix.find("\xEF\xBF\xBD") != std::string::npos);
        CHECK(zzPrefix == "x\xEF\xBF\xBD" "ZZ12y");
        CHECK(isValidUtf8(zzPrefix));

        const std::string nulEscape = jsonUnescapeField(R"({"ttml":"A\u0000B"})", "ttml");
        CHECK(nulEscape.find('\0') == std::string::npos);
        CHECK(nulEscape == "A\xEF\xBF\xBD" "B");
        CHECK(isValidUtf8(nulEscape));

        // Truncated \u12 right before the closing quote must stop at '"', not swallow following fields.
        const std::string truncBeforeQuote = jsonUnescapeField(R"({"ttml":"ok\u12","next":"KEEP"})", "ttml");
        CHECK(truncBeforeQuote.find('\0') == std::string::npos);
        CHECK(truncBeforeQuote == "ok\xEF\xBF\xBD" "12");
        CHECK(isValidUtf8(truncBeforeQuote));

        // Backslash after invalid \u12 starts a fresh escape on the next iteration.
        const std::string truncBeforeEsc = jsonUnescapeField(R"({"ttml":"a\u12\nb"})", "ttml");
        CHECK(truncBeforeEsc.find('\0') == std::string::npos);
        CHECK(truncBeforeEsc == "a\xEF\xBF\xBD" "12\nb");
        CHECK(isValidUtf8(truncBeforeEsc));
    }

    // 4. Standard JSON escapes & BMP Unicode
    {
        const std::string stdEsc = jsonUnescapeField(R"({"ttml":"A\nB\rC\t\"\\\/\u4E2D\u00E9"})", "ttml");
        CHECK(stdEsc == "A\nB\rC\t\"\\/中\xC3\xA9");
        CHECK(isValidUtf8(stdEsc));
    }

    std::printf("[PASS] testAppleTtmlJsonUnescapeAndSurrogates\n");
    return 0;
}

int testAppleTtmlTimestampParsingAndBounds() {
    using namespace island::apple_ttml;
    using island::lyrics_parse::kMaxLyricTimestampMs;

    // 1. Valid formats: ms, s, m, h, MM:SS.fff, HH:MM:SS.fff, plain seconds, whitespace-trimmed
    CHECK(parseTtmlTimeMs("0ms").value_or(1) == 0ULL);
    CHECK(parseTtmlTimeMs("500ms").value_or(0) == 500ULL);
    CHECK(parseTtmlTimeMs("1234.6ms").value_or(0) == 1235ULL);
    CHECK(parseTtmlTimeMs("  1500ms\t").value_or(0) == 1500ULL);
    CHECK(parseTtmlTimeMs("1ms").value_or(0) == 1ULL);
    CHECK(parseTtmlTimeMs("0s").value_or(1) == 0ULL);
    CHECK(parseTtmlTimeMs("1.5s").value_or(0) == 1500ULL);
    CHECK(parseTtmlTimeMs("3m").value_or(0) == 180000ULL);
    CHECK(parseTtmlTimeMs("1m").value_or(0) == 60000ULL);
    CHECK(parseTtmlTimeMs("2h").value_or(0) == 7200000ULL);
    CHECK(parseTtmlTimeMs("0.05h").value_or(0) == 180000ULL);
    CHECK(parseTtmlTimeMs("14400m").value_or(0) == kMaxLyricTimestampMs);
    CHECK(parseTtmlTimeMs("240h").value_or(0) == kMaxLyricTimestampMs);
    CHECK(parseTtmlTimeMs("\n1.5s\r\n").value_or(0) == 1500ULL);
    CHECK(parseTtmlTimeMs("\r\n 1500ms \t\n").value_or(0) == 1500ULL);
    CHECK(parseTtmlTimeMs("\r3m\n").value_or(0) == 180000ULL);
    CHECK(parseTtmlTimeMs("12.34").value_or(0) == 12340ULL);
    CHECK(parseTtmlTimeMs("01:02.345").value_or(0) == 62345ULL);
    CHECK(parseTtmlTimeMs("01:02:03.456").value_or(0) == 3723456ULL);
    CHECK(parseTtmlTimeMs("864000000ms").value_or(0) == kMaxLyricTimestampMs);

    // 2. Overflow / extreme / out-of-range inputs must be rejected (std::nullopt)
    CHECK(!parseTtmlTimeMs("1e20ms").has_value());
    CHECK(!parseTtmlTimeMs("1e306s").has_value());
    CHECK(!parseTtmlTimeMs("1e308").has_value());
    CHECK(!parseTtmlTimeMs("9223372036854775800ms").has_value());
    CHECK(!parseTtmlTimeMs("864000001ms").has_value());
    CHECK(!parseTtmlTimeMs("864001s").has_value());
    CHECK(!parseTtmlTimeMs("14401m").has_value());
    CHECK(!parseTtmlTimeMs("241h").has_value());
    CHECK(!parseTtmlTimeMs("1e306m").has_value());
    CHECK(!parseTtmlTimeMs("1e306h").has_value());
    CHECK(!parseTtmlTimeMs("999999:00:00").has_value());

    // 3. Negative, NaN, Inf, trailing garbage, hex floats, malformed colons, embedded NUL
    CHECK(!parseTtmlTimeMs("").has_value());
    CHECK(!parseTtmlTimeMs("   ").has_value());
    CHECK(!parseTtmlTimeMs("\r\n \t\n").has_value());
    CHECK(!parseTtmlTimeMs("ms").has_value());
    CHECK(!parseTtmlTimeMs("s").has_value());
    CHECK(!parseTtmlTimeMs("m").has_value());
    CHECK(!parseTtmlTimeMs("h").has_value());
    CHECK(!parseTtmlTimeMs("-1ms").has_value());
    CHECK(!parseTtmlTimeMs("-0ms").has_value());
    CHECK(!parseTtmlTimeMs("-1.5s").has_value());
    CHECK(!parseTtmlTimeMs("-01:02.0").has_value());
    CHECK(!parseTtmlTimeMs("01:-02.0").has_value());
    CHECK(!parseTtmlTimeMs("NaN").has_value());
    CHECK(!parseTtmlTimeMs("nanms").has_value());
    CHECK(!parseTtmlTimeMs("infs").has_value());
    CHECK(!parseTtmlTimeMs("-infs").has_value());
    CHECK(!parseTtmlTimeMs("100ms_garbage").has_value());
    CHECK(!parseTtmlTimeMs("12.3abc").has_value());
    CHECK(!parseTtmlTimeMs("01:02.3xyz").has_value());
    CHECK(!parseTtmlTimeMs("100 ms").has_value());
    CHECK(!parseTtmlTimeMs("100 m").has_value());
    CHECK(!parseTtmlTimeMs("100 h").has_value());
    CHECK(!parseTtmlTimeMs("\n1.5s extra\r\n").has_value());
    CHECK(!parseTtmlTimeMs("0x10ms").has_value());
    CHECK(!parseTtmlTimeMs("1:2:3:4:5").has_value());
    CHECK(!parseTtmlTimeMs("01:02:").has_value());
    CHECK(!parseTtmlTimeMs(":02").has_value());
    CHECK(!parseTtmlTimeMs(std::string_view("100\0abc", 7)).has_value());

    std::printf("[PASS] testAppleTtmlTimestampParsingAndBounds\n");
    return 0;
}

int testAppleTtmlEndToEndAndAdversarial() {
    using namespace island::apple_ttml;

    // 1. Valid Apple Music TTML JSON with BOM, word-level spans, surrogate pair emoji, XML entities
    {
        const std::string json =
            "\xef\xbb\xbf"
            R"({"status":"success","ttml":"<tt><body dur=\"180.0s\"><p begin=\"00:01.000\" end=\"00:03.000\"><span begin=\"00:01.000\" end=\"00:02.000\">\uD83C\uDFB5 &amp; Rock</span><span begin=\"00:02.000\" end=\"00:03.000\"> &lt;Live&gt;</span></p></body></tt>"})";
        const std::string lrc = parseAppleTtmlToLrc(json, 180.5);
        CHECK(lrc == "[00:01.000]<00:01.000>\xF0\x9F\x8E\xB5 & Rock<00:02.000> <Live><00:03.000>\n");
        CHECK(isValidUtf8(lrc));

        // Duration mismatch (> 1000 ms) must be rejected
        CHECK(parseAppleTtmlToLrc(json, 185.0).empty());
    }

    // 2. Plain <p> text with surrogate pair emoji and raw invalid UTF-8 bytes -> sanitized valid UTF-8
    {
        std::string json =
            R"({"status":"success","ttml":"<tt><body><p begin=\"2.5s\" end=\"4s\">Hello \uD83C\uDFB5 )";
        json.append("\xED\xA0\xBC\xFF", 4);
        json.append(R"( World</p></body></tt>"})");
        const std::string lrc = parseAppleTtmlToLrc(json, 0.0);
        CHECK(lrc == "[00:02.500]Hello \xF0\x9F\x8E\xB5  World\n");
        CHECK(isValidUtf8(lrc));
    }

    // 2b. TTML1 m/h units and CR/LF XML attribute whitespace end-to-end
    {
        const std::string unitJson =
            R"({"status":"success","ttml":"<tt><body dur=\"3m\">)"
            R"(<p begin=\"1m\" end=\"70s\"><span begin=\"1m\" end=\"70s\">Min</span></p>)"
            R"(<p begin=\"0.05h\">Hour</p>)"
            R"(</body></tt>"})";
        const std::string unitLrc = parseAppleTtmlToLrc(unitJson, 180.0);
        CHECK(unitLrc == "[01:00.000]<01:00.000>Min<01:10.000>\n[03:00.000]Hour\n");
        CHECK(isValidUtf8(unitLrc));

        const std::string wsJson =
            R"({"status":"success","ttml":"<tt><body><p begin=\"\n1.5s\r\n\">CRLF</p></body></tt>"})";
        const std::string wsLrc = parseAppleTtmlToLrc(wsJson, 0.0);
        CHECK(wsLrc == "[00:01.500]CRLF\n");
        CHECK(isValidUtf8(wsLrc));
    }

    // 3. Extreme / overflow dur, begin, end, and durationSeconds must produce zero UB
    {
        const std::string badDur =
            R"({"status":"success","ttml":"<tt><body dur=\"1e20ms\"><p begin=\"1s\" end=\"2s\">hi</p></body></tt>"})";
        CHECK(parseAppleTtmlToLrc(badDur, 180.0).empty());
        CHECK(parseAppleTtmlToLrc(badDur, 0.0).empty());

        const std::string badDurI64 =
            R"({"status":"success","ttml":"<tt><body dur=\"9223372036854775800ms\"><p begin=\"1s\" end=\"2s\">hi</p></body></tt>"})";
        CHECK(parseAppleTtmlToLrc(badDurI64, 180.0).empty());

        const std::string validBody =
            R"({"status":"success","ttml":"<tt><body dur=\"180s\"><p begin=\"1s\" end=\"2s\">hi</p></body></tt>"})";
        CHECK(parseAppleTtmlToLrc(validBody, 1e306).empty());
        CHECK(parseAppleTtmlToLrc(validBody, std::numeric_limits<double>::infinity()).empty());
        CHECK(!parseAppleTtmlToLrc(validBody, std::numeric_limits<double>::quiet_NaN()).empty());
        CHECK(!parseAppleTtmlToLrc(validBody, -5.0).empty());

        // Extreme begin/end inside <p> and <span>: out-of-range <p> skipped, valid <p> preserved
        const std::string extremeP =
            R"({"status":"success","ttml":"<tt><body>)"
            R"(<p begin=\"1e20ms\" end=\"2s\">drop1</p>)"
            R"(<p begin=\"9223372036854775800ms\">drop2</p>)"
            R"(<p begin=\"-5s\">drop3</p>)"
            R"(<p begin=\"864000000ms\"><span begin=\"864000000ms\" end=\"1e306s\">edge</span></p>)"
            R"(</body></tt>"})";
        const std::string edgeLrc = parseAppleTtmlToLrc(extremeP, 0.0);
        CHECK(edgeLrc == "[14400:00.000]<14400:00.000>edge<14400:00.500>\n");
        CHECK(isValidUtf8(edgeLrc));
    }

    // 4. Malformed JSON / XML caches and deterministic adversarial fuzz corpus
    {
        const std::string corpus[] = {
            "",
            "{}",
            R"({"status":"error","ttml":"<tt><body><p begin=\"1s\">x</p></body></tt>"})",
            R"({"status":"success","ttml":"not xml"})",
            R"({"status":"success","ttml":"<tt><body"})",
            R"({"status":"success","ttml":"<tt><body><p begin=\"1s\">unclosed"})",
            R"({"status":"success","ttml":"<tt><body><p begin=\"1s\"><span begin=\"1s\">unclosed</p></body></tt>"})",
            R"({"status":"success","ttml":"<tt><body><p begin=\"1s\">\uZZZZ\uD83C\uDFB5\uD800\uDC00\uD83C\uDFB5\uDFB5</p></body></tt>"})",
            R"({"status":"success","ttml":"<tt><body><p begin=\"1s\">\)",
            std::string(R"({"status":"success","ttml":"<tt><body><p begin=\"1s\">)") +
                std::string("\xC0\xAF\xED\xA0\x80\xF4\x90\x80\x80\xFF", 10) +
                R"(</p></body></tt>"})",
        };
        for (const auto& sample : corpus) {
            const std::string out = parseAppleTtmlToLrc(sample, 0.0);
            CHECK(isValidUtf8(out));
            CHECK(out.find('\0') == std::string::npos);
        }

        // Malformed mixed corpus with recoverable text: must produce non-empty lyrics retaining
        // recoverable words/digits and U+FFFD replacements, with no NUL and valid UTF-8.
        const std::string mixedRecoverable =
            R"({"status":"success","ttml":"<tt><body dur=\"3m\"><p begin=\"\n1.5s\r\n\">)"
            R"(Head \u12G4 Tail \uZZ12 \u0000 \uD83C\uDFB5 EndWord</p></body></tt>"})";
        const std::string mixedOut = parseAppleTtmlToLrc(mixedRecoverable, 180.0);
        CHECK(!mixedOut.empty());
        CHECK(mixedOut.find("Head ") != std::string::npos);
        CHECK(mixedOut.find("Tail ") != std::string::npos);
        CHECK(mixedOut.find("12G4") != std::string::npos);
        CHECK(mixedOut.find("ZZ12") != std::string::npos);
        CHECK(mixedOut.find("EndWord") != std::string::npos);
        CHECK(mixedOut.find('\0') == std::string::npos);
        CHECK(isValidUtf8(mixedOut));
        CHECK(mixedOut ==
              "[00:01.500]Head \xEF\xBF\xBD" "12G4 Tail \xEF\xBF\xBD" "ZZ12 \xEF\xBF\xBD \xF0\x9F\x8E\xB5 EndWord\n");
    }

    std::printf("[PASS] testAppleTtmlEndToEndAndAdversarial\n");
    return 0;
}

int testWordLinesLinearTimeDosProtection() {
    using namespace island::lyrics_parse;
    // 1. 畸形未闭合括号/尖括号大负载线性时间保护（20KB / 80KB / 320KB / 1MB 均需在毫秒级完成）
    const std::size_t sizes[] = {20'000u, 80'000u, 320'000u, 1'000'000u};
    for (std::size_t n : sizes) {
        const std::string yrcOpen = "[0,1000]" + std::string(n, '(');
        const std::string krcOpen = "[0,1000]" + std::string(n, '<');
        const std::string qrcUnclosed = "[0,1000]abc" + std::string(n, '(') + "tail";
        const std::string yrcLongTag = "[0,1000](" + std::string(n, '1');

        const auto r1 = parseWordLines(yrcOpen, "Yrc");
        const auto r2 = parseWordLines(krcOpen, "Krc");
        const auto r3 = parseWordLines(qrcUnclosed, "Qrc");
        const auto r4 = parseWordLines(yrcLongTag, "Yrc");
        CHECK(r1.size() <= kMaxOutputLines);
        CHECK(r2.size() <= kMaxOutputLines);
        CHECK(r3.size() <= kMaxOutputLines);
        CHECK(r4.size() <= kMaxOutputLines);
    }

    // 2. 正常歌词中携带括号 (Chorus) / (Live) 与尖括号 <feat. A> 不被误吞或破坏
    {
        const std::string yrcWithParen = "[0,4000](0,1000,0)Hello (Chorus)(1000,1000,0) World";
        const auto res = parseWordLines(yrcWithParen, "Yrc");
        CHECK(res.size() == 1);
        CHECK(res[0].words.size() == 2);
        CHECK(res[0].words[0].text == "Hello (Chorus)");
        CHECK(res[0].words[1].text == " World");
        CHECK(res[0].text == "Hello (Chorus) World");
    }
    {
        const std::string krcWithAngle = "[0,4000]<0,1000,0>Song <Live><1000,1000,0> Ver";
        const auto res = parseWordLines(krcWithAngle, "Krc");
        CHECK(res.size() == 1);
        CHECK(res[0].words.size() == 2);
        CHECK(res[0].words[0].text == "Song <Live>");
        CHECK(res[0].words[1].text == " Ver");
        CHECK(res[0].text == "Song <Live> Ver");
    }
    {
        const std::string qrcWithParen = "[0,4000]Hey (Live)(0,1000) Now(1000,1000)";
        const auto res = parseWordLines(qrcWithParen, "Qrc");
        CHECK(res.size() == 1);
        CHECK(res[0].words.size() == 2);
        CHECK(res[0].words[0].text == "Hey (Live)");
        CHECK(res[0].words[1].text == " Now");
    }

    std::printf("[PASS] testWordLinesLinearTimeDosProtection\n");
    return 0;
}

} // namespace

int main() {
#ifndef ONLINE_LYRICS_PARSE_ONLY
    island::Lyrics lyrics;
    lyrics.parse("\xef\xbb\xbf[offset:+200]\r\n[00:04.500]最后\n[00:01.00][00:03.0]<00:01.00>晚风<00:02.00>轻吹\r\n[00:02.00]\n[00:90.00]无效");
    if (!lyrics.line(0.79).empty() || lyrics.line(0.80)!=L"晚风轻吹" || !lyrics.line(2).empty()) return 1;
    if (lyrics.line(3)!=L"晚风轻吹" || lyrics.line(4.3)!=L"最后" || lyrics.line(100)!=L"最后") return 2;
    auto repeat = lyrics.at(3.3);
    if (repeat.start!=0 || repeat.end!=2 || repeat.fraction!=0.5 || repeat.next!=L"最后") return 5;
    lyrics.parse("[00:01]<00:01>🎵<00:01.5>风<00:02>\n[00:01]Wind\n[00:03]夜");
    auto cue = lyrics.at(1.75);
    if (cue.translation!=L"Wind" || cue.next!=L"夜" || cue.start!=2 || cue.end!=3 || cue.fraction!=0.5 || cue.duration!=0.5) return 6;
    if (lyrics.at(2.1).start!=3 || lyrics.at(2.1).end!=3 || lyrics.at(3).start!=0) return 7;
    lyrics.parse("[offset:-500]\n[00:00]Hello\n[100:00.12]世界");
    if (!lyrics.line(0.49).empty() || lyrics.line(0.5)!=L"Hello" || lyrics.line(6001)!=L"世界") return 3;
    lyrics.parse("");
    if (!lyrics.line(10).empty()) return 4;

    // Windows end-to-end: Apple TTML with escaped UTF-16 surrogate pair -> Lyrics::parse -> non-empty wstring with emoji
    {
        const std::string appleJson =
            R"({"status":"success","ttml":"<tt><body dur=\"120s\"><p begin=\"00:01.000\" end=\"00:03.000\"><span begin=\"00:01.000\" end=\"00:02.000\">\uD83C\uDFB5</span><span begin=\"00:02.000\" end=\"00:03.000\">风</span></p><p begin=\"00:04.000\" end=\"00:05.000\">夜\uD83C\uDFB5</p></body></tt>"})";
        const std::string appleLrc = island::apple_ttml::parseAppleTtmlToLrc(appleJson, 120.0);
        if (appleLrc.empty()) return 8;
        lyrics.parse(appleLrc);
        if (lyrics.line(1.5) != L"🎵风") return 8;
        auto appleCue = lyrics.at(2.5);
        if (appleCue.text != L"🎵风" || appleCue.start != 2 || appleCue.end != 3 || appleCue.fraction != 0.5) return 9;
        if (lyrics.line(4.5) != L"夜🎵") return 9;
    }
#endif
    if (testLrcMemoryAmplificationBounds() != 0) return 10;
    if (testWordLinesOverflowAndUbProtection() != 0) return 11;
    if (testSafeDoubleToU64() != 0) return 12;
    if (testNormalLrcAndWordRegressions() != 0) return 13;
    if (testWordLinesBoundaryRegressions() != 0) return 14;
    if (testAppleTtmlJsonUnescapeAndSurrogates() != 0) return 15;
    if (testAppleTtmlTimestampParsingAndBounds() != 0) return 16;
    if (testAppleTtmlEndToEndAndAdversarial() != 0) return 17;
    if (testWordLinesLinearTimeDosProtection() != 0) return 18;
    std::printf("ALL ONLINE LYRICS & APPLE TTML PARSE TESTS PASSED (9 suites)\n");
    return 0;
}
