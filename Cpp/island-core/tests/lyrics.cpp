#ifndef ONLINE_LYRICS_PARSE_ONLY
#include "lyrics.h"
#endif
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
#endif
    if (testLrcMemoryAmplificationBounds() != 0) return 10;
    if (testWordLinesOverflowAndUbProtection() != 0) return 11;
    if (testSafeDoubleToU64() != 0) return 12;
    if (testNormalLrcAndWordRegressions() != 0) return 13;
    std::printf("ALL ONLINE LYRICS PARSE TESTS PASSED (4 suites)\n");
    return 0;
}
