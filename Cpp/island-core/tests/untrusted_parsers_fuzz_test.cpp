// DotIsle 非受信任解析器边界单元测试与确定性 Fuzz / 畸形输入测试套件。
// 覆盖：Zlib Inflate / KRC / QRC 解压解密、TTML、LRC/QRC/KRC/YRC、ICS、AI Quota 响应、
// 更新器 Manifest、严格 JSON / UTF-8 边界。
// 纯 C++23，支持 Linux GCC ASan/UBSan、MinGW 交叉编译检查与 Windows MSVC Release/ASan CTest。

#include "ai_quota_parse.h"
#include "apple_ttml_parse.h"
#include "calendar_duration.h"
#include "calendar_sync.h"
#include "config_backup.h"
#include "online_lyrics_codec.h"
#include "online_lyrics_parse.h"
#include "settings_merge.h"
#include "updater_manifest_parse.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <limits>
#include <string>
#include <string_view>
#include <vector>

namespace {

int gPassed = 0;
int gFailed = 0;

void checkImpl(bool cond, const char* expr, int line) {
    if (cond) {
        ++gPassed;
    } else {
        ++gFailed;
        std::fprintf(stderr, "[FAIL] line %d: %s\n", line, expr);
    }
}

#define CHECK(expr) checkImpl(static_cast<bool>(expr), #expr, __LINE__)

// 确定性 SplitMix64 PRNG，保证每次运行可复现且跨平台一致。
struct DeterministicRng {
    uint64_t state;
    explicit DeterministicRng(uint64_t seed) : state(seed) {}

    uint64_t nextU64() {
        uint64_t z = (state += 0x9e3779b97f4a7c15ULL);
        z = (z ^ (z >> 30)) * 0xbf58476d1ce4e5b9ULL;
        z = (z ^ (z >> 27)) * 0x94d049bb133111ebULL;
        return z ^ (z >> 31);
    }

    uint8_t nextByte() { return static_cast<uint8_t>(nextU64() & 0xFFu); }

    size_t nextRange(size_t bound) {
        if (bound == 0) return 0;
        return static_cast<size_t>(nextU64() % bound);
    }

    std::string randomBytes(size_t maxLen) {
        const size_t n = nextRange(maxLen + 1);
        std::string out(n, '\0');
        for (size_t i = 0; i < n; ++i) {
            out[i] = static_cast<char>(nextByte());
        }
        return out;
    }

    std::string mutate(std::string_view seed, size_t maxExtra = 32) {
        std::string s(seed);
        const size_t ops = 1 + nextRange(6);
        for (size_t k = 0; k < ops; ++k) {
            const size_t mode = nextRange(4);
            if (mode == 0 && !s.empty()) {
                s[nextRange(s.size())] = static_cast<char>(nextByte());
            } else if (mode == 1 && !s.empty()) {
                const size_t cut = nextRange(s.size());
                s.erase(cut, 1 + nextRange(std::min<size_t>(8, s.size() - cut)));
            } else if (mode == 2 && s.size() < seed.size() + maxExtra) {
                const size_t pos = nextRange(s.size() + 1);
                s.insert(pos, 1, static_cast<char>(nextByte()));
            } else if (mode == 3 && !s.empty()) {
                s.resize(nextRange(s.size()));
            }
        }
        return s;
    }
};

// 构造合法 RFC1950 + stored-block RFC1951 压缩流，用于往返验证与截断/篡改测试。
std::vector<uint8_t> makeZlibStored(std::string_view payload) {
    std::vector<uint8_t> out;
    out.push_back(0x78u);
    out.push_back(0x01u); // (0x7801 % 31) == 0
    size_t off = 0;
    do {
        const size_t chunk = std::min<size_t>(65535u, payload.size() - off);
        const bool isFinal = (off + chunk >= payload.size());
        out.push_back(isFinal ? 0x01u : 0x00u); // BFINAL | BTYPE=00
        const uint16_t len = static_cast<uint16_t>(chunk);
        const uint16_t nlen = static_cast<uint16_t>(~len);
        out.push_back(static_cast<uint8_t>(len & 0xFFu));
        out.push_back(static_cast<uint8_t>((len >> 8) & 0xFFu));
        out.push_back(static_cast<uint8_t>(nlen & 0xFFu));
        out.push_back(static_cast<uint8_t>((nlen >> 8) & 0xFFu));
        for (size_t i = 0; i < chunk; ++i) {
            out.push_back(static_cast<uint8_t>(payload[off + i]));
        }
        off += chunk;
    } while (off < payload.size());
    // 4-byte Adler-32 trailer (placeholder, inflate stops at BFINAL)
    out.insert(out.end(), {0x00u, 0x00u, 0x00u, 0x01u});
    return out;
}

// 构造合法固定 Huffman LZ77 压缩炸弹：用极短输入重复回溯扩展超过 maxOutputBytes。
std::vector<uint8_t> makeFixedHuffmanZipBomb(size_t repeatCopies) {
    std::vector<uint8_t> out{0x78u, 0x9Cu};
    uint32_t bitBuf = 0;
    int bitCount = 0;
    auto pushBits = [&](uint32_t val, int n) {
        bitBuf |= (val << bitCount);
        bitCount += n;
        while (bitCount >= 8) {
            out.push_back(static_cast<uint8_t>(bitBuf & 0xFFu));
            bitBuf >>= 8;
            bitCount -= 8;
        }
    };
    auto pushCodeMsb = [&](uint32_t code, int n) {
        uint32_t rev = 0;
        for (int i = 0; i < n; ++i) {
            rev = (rev << 1) | ((code >> i) & 1u);
        }
        pushBits(rev, n);
    };

    // BFINAL=1, BTYPE=01 (fixed Huffman)
    pushBits(1u, 1);
    pushBits(1u, 2);
    // Literal 'A' (65): fixed Huffman code = 0x30 + 65 = 113 (8 bits)
    pushCodeMsb(0x30u + static_cast<uint32_t>('A'), 8);
    // Repeat length=258 (sym 285 -> fixed code 0xC0 + (285-280) = 0xC5, 8 bits), dist=1 (code 0, 5 bits)
    for (size_t i = 0; i < repeatCopies; ++i) {
        pushCodeMsb(0xC0u + (285u - 280u), 8);
        pushCodeMsb(0u, 5);
    }
    // End-of-block sym 256 -> fixed code 0 (7 bits)
    pushCodeMsb(0u, 7);
    if (bitCount > 0) {
        out.push_back(static_cast<uint8_t>(bitBuf & 0xFFu));
    }
    out.insert(out.end(), {0x00u, 0x00u, 0x00u, 0x01u});
    return out;
}

std::string bytesToHex(const std::vector<uint8_t>& bytes) {
    static constexpr char kHex[] = "0123456789abcdef";
    std::string out;
    out.reserve(bytes.size() * 2);
    for (uint8_t b : bytes) {
        out.push_back(kHex[(b >> 4) & 0x0Fu]);
        out.push_back(kHex[b & 0x0Fu]);
    }
    return out;
}

void testCodecDecompressionAndDecryptionFuzz() {
    using namespace island::lyrics_codec;

    // 1. Zlib stored block 往返 + UTF-8 BOM 剥离
    const std::string plain = "\xEF\xBB\xBF[00:01.00]Hello DotIsle 歌词\n";
    auto zBytes = makeZlibStored(plain);
    auto inflated = zlibInflate(zBytes.data(), zBytes.size());
    CHECK(inflated.has_value());
    CHECK(*inflated == "[00:01.00]Hello DotIsle 歌词\n");

    // 2. 合法固定 Huffman 回溯往返（20 份 * 258 + 1 = 5161 字节 'A'）
    auto smallHuff = makeFixedHuffmanZipBomb(20);
    auto smallInflated = zlibInflate(smallHuff.data(), smallHuff.size(), 8192);
    CHECK(smallInflated.has_value());
    CHECK(smallInflated->size() == 1 + 20 * 258);

    // 3. 压缩炸弹防护：短输入试图解压超过上限必须安全拒绝
    auto zipBomb = makeFixedHuffmanZipBomb(200); // ~51 KB > 4096 limit
    CHECK(!zlibInflate(zipBomb.data(), zipBomb.size(), 4096).has_value());
    auto hugeBomb = makeFixedHuffmanZipBomb(33000); // > 8 MiB kMaxLyricBytes
    CHECK(!zlibInflate(hugeBomb.data(), hugeBomb.size()).has_value());

    // 4. 截断流全前缀扫描（0 .. size-5 均必须拒绝而非越界读取）
    for (size_t cut = 0; cut + 4 < zBytes.size(); ++cut) {
        CHECK(!zlibInflate(zBytes.data(), cut).has_value());
    }
    for (size_t cut = 0; cut + 4 < smallHuff.size(); ++cut) {
        CHECK(!zlibInflate(smallHuff.data(), cut).has_value());
    }

    // 5. KRC XOR + Base64 + Zlib 往返与畸形拒绝
    static constexpr uint8_t kKrcKey[16] = {
        64, 71, 97, 119, 94, 50, 116, 71, 81, 54, 49, 45, 206, 210, 110, 105
    };
    std::string krcRaw = "krc1";
    for (size_t i = 0; i < zBytes.size(); ++i) {
        krcRaw.push_back(static_cast<char>(zBytes[i] ^ kKrcKey[i % 16]));
    }
    auto krcDirect = decryptKrc(krcRaw);
    CHECK(krcDirect.has_value() && *krcDirect == "[00:01.00]Hello DotIsle 歌词\n");
    const std::string krcB64 = island::backup::base64Encode(krcRaw);
    auto krcFromB64 = decryptKrc(krcB64);
    CHECK(krcFromB64.has_value() && *krcFromB64 == "[00:01.00]Hello DotIsle 歌词\n");
    CHECK(!decryptKrc("").has_value());
    CHECK(!decryptKrc("krc1").has_value());
    CHECK(!decryptKrc("not-valid-base64!!!").has_value());
    CHECK(!decryptKrc("krc1\x00\x01\x02\x03\x04\x05").has_value());

    // 6. QRC 3DES + Hex + Zlib 往返与畸形拒绝
    std::vector<uint8_t> paddedZ = zBytes;
    while ((paddedZ.size() % 8) != 0) paddedZ.push_back(0u);
    static constexpr unsigned char kQrcKey[24] = {
        '!', '@', '#', ')', '(', '*', '$', '%', '1', '2', '3', 'Z',
        'X', 'C', '!', '@', '!', '@', '#', ')', '(', 'N', 'H', 'L'
    };
    unsigned char encSched[3][16][6]{};
    three_des_key_setup(kQrcKey, encSched, 0 /* DES_ENCRYPT */);
    std::vector<uint8_t> cipher(paddedZ.size());
    for (size_t i = 0; i < paddedZ.size(); i += 8) {
        three_des_crypt(paddedZ.data() + i, cipher.data() + i, encSched);
    }
    const std::string qrcHex = bytesToHex(cipher);
    auto qrcDec = decryptQrc(qrcHex);
    CHECK(qrcDec.has_value() && *qrcDec == "[00:01.00]Hello DotIsle 歌词\n");
    CHECK(!decryptQrc("").has_value());
    CHECK(!decryptQrc("abcd").has_value()); // not multiple of 16
    CHECK(!decryptQrc("zzzzzzzzzzzzzzzz").has_value()); // non-hex

    // 7. 确定性 Fuzz：1000 组随机/变异输入测试 zlibInflate / decryptKrc / decryptQrc / base64DecodeBounded
    DeterministicRng rng(0xC0DEC001ULL);
    for (int i = 0; i < 1000; ++i) {
        std::string fuzz = (i % 3 == 0)
            ? rng.mutate(std::string_view(reinterpret_cast<const char*>(smallHuff.data()), smallHuff.size()))
            : rng.randomBytes(256);
        (void)zlibInflate(reinterpret_cast<const uint8_t*>(fuzz.data()), fuzz.size(), 65536);
        (void)base64DecodeBounded(fuzz, 4096);
        (void)decryptKrc(fuzz);
        if (fuzz.size() >= 16) {
            fuzz.resize((fuzz.size() / 16) * 16);
            (void)decryptQrc(fuzz);
        }
    }

    std::printf("[PASS] testCodecDecompressionAndDecryptionFuzz\n");
}

void testTtmlAndLrcParsersFuzz() {
    using namespace island::apple_ttml;
    using namespace island::lyrics_parse;

    // 1. TTML 负时间戳、NaN/Inf、十六进制浮点、超长时钟段拒绝
    CHECK(!parseTtmlTimeMs("-1.0s").has_value());
    CHECK(!parseTtmlTimeMs("NaNs").has_value());
    CHECK(!parseTtmlTimeMs("infs").has_value());
    CHECK(!parseTtmlTimeMs("0x1p2s").has_value());
    CHECK(!parseTtmlTimeMs("999999999999s").has_value());
    CHECK(!parseTtmlTimeMs("1:2:3:4:5").has_value());
    CHECK(parseTtmlTimeMs("00:01:02.500").value_or(0) == 62500ULL);
    CHECK(parseTtmlTimeMs("1250ms").value_or(0) == 1250ULL);

    // 2. JSON \uXXXX 孤立代理对与非法转义恢复（避免 MSVC C3850，不使用原始字符串中的 \ud83d）
    const std::string surrogateJson =
        "{\"status\":\"success\",\"ttml\":\"<tt><body dur=\\\"10s\\\">"
        "<p begin=\\\"1s\\\" end=\\\"2s\\\">\\ud83d\\ude00 \\ud83d \\ude00 \\uZZZZ &amp;&lt;ok&gt;</p>"
        "</body></tt>\"}";
    const std::string ttmlOut = parseAppleTtmlToLrc(surrogateJson, 10.0);
    CHECK(!ttmlOut.empty());
    CHECK(isValidUtf8(ttmlOut));
    CHECK(ttmlOut.find("&<ok>") != std::string::npos);

    // 3. 畸形未闭合 XML 与无效 UTF-8
    CHECK(parseAppleTtmlToLrc("{\"status\":\"success\",\"ttml\":\"<tt><body><p begin=\\\"1s\\\">unclosed\"}", 0.0).empty());
    CHECK(parseAppleTtmlToLrc("{\"status\":\"error\",\"ttml\":\"<tt><body></body></tt>\"}", 0.0).empty());
    CHECK(parseAppleTtmlToLrc("{\"status\":\"success\",\"ttml\":\"<tt><body dur=\\\"bad\\\"></body></tt>\"}", 0.0).empty());

    // 4. LRC / QRC / KRC / YRC 确定性 Fuzz（确保不崩溃且输出恒为合法 RFC 3629 UTF-8）
    DeterministicRng rng(0x77110022ULL);
    const std::string seedLrc = "[00:01.00][00:02.50]Hello 世界\n[99:59.999]Tail";
    const std::string seedKrc = "[1000,500]<0,200,0>Hi<200,300,0>世界";
    const std::string seedQrc = "<Lyric_1 LyricContent=\"[1000,500]Hi(1000,200)世界(1200,300)\"/>";
    const std::string seedYrc = "[1000,500](1000,200,0)Hi(1200,300,0)世界";

    for (int i = 0; i < 600; ++i) {
        const std::string raw = (i % 2 == 0) ? rng.randomBytes(300) : rng.mutate(seedLrc);
        auto lrc = parseLrcLines(raw);
        CHECK(lrc.size() <= kMaxOutputLines);
        for (const auto& ln : lrc) {
            CHECK(isValidUtf8(ln.text));
        }
        const std::string serialized = serializeToEnhancedLrc(lrc);
        CHECK(isValidUtf8(serialized));

        auto krc = parseWordLines((i % 2 == 0) ? rng.mutate(seedKrc) : raw, "Krc");
        for (const auto& ln : krc) {
            CHECK(isValidUtf8(ln.text));
        }
        auto qrc = parseWordLines((i % 2 == 0) ? rng.mutate(seedQrc) : raw, "Qrc");
        for (const auto& ln : qrc) {
            CHECK(isValidUtf8(ln.text));
        }
        auto yrc = parseWordLines((i % 2 == 0) ? rng.mutate(seedYrc) : raw, "Yrc");
        for (const auto& ln : yrc) {
            CHECK(isValidUtf8(ln.text));
        }
        const std::string ttmlFuzz = parseAppleTtmlToLrc((i % 2 == 0) ? rng.mutate(surrogateJson) : raw, 0.0);
        CHECK(isValidUtf8(ttmlFuzz));
    }

    std::printf("[PASS] testTtmlAndLrcParsersFuzz\n");
}

void testIcsCalendarParserFuzz() {
    using namespace island::calendar;

    // 1. RFC 5545 DURATION 严格边界
    int64_t sec = -1;
    CHECK(parseIcsDuration("PT1H0M30S", sec) && sec == 3630);
    CHECK(parseIcsDuration("-P1DT2H", sec) && sec == -(86400 + 7200));
    CHECK(parseIcsDuration("P2W", sec) && sec == 14 * 86400);
    sec = 999;
    CHECK(!parseIcsDuration("PT1H30S", sec) && sec == 999);
    CHECK(!parseIcsDuration("P1W1D", sec) && sec == 999);
    CHECK(!parseIcsDuration("P99999999999999999999D", sec) && sec == 999);
    CHECK(!parseIcsDuration(std::string(5000, '0'), sec) && sec == 999);

    // 2. 畸形 ICS / RRULE DoS / 负时间戳 / 截断事件 Fuzz
    const int64_t windowStart = 1767225600LL; // 2026-01-01T00:00:00Z
    const int64_t windowEnd = windowStart + 30 * 86400LL;
    const std::string seedIcs =
        "BEGIN:VCALENDAR\r\n"
        "VERSION:2.0\r\n"
        "BEGIN:VEVENT\r\n"
        "UID:fuzz-1\r\n"
        "DTSTART:20260102T090000Z\r\n"
        "DURATION:PT45M\r\n"
        "RRULE:FREQ=DAILY;COUNT=1000000\r\n"
        "SUMMARY:Standup\r\n"
        "END:VEVENT\r\n"
        "END:VCALENDAR\r\n";

    auto baseEvents = parseIcsEvents(seedIcs, "src-fuzz", "FuzzCal", windowStart, windowEnd);
    CHECK(!baseEvents.empty());
    CHECK(baseEvents.size() <= 2048);

    DeterministicRng rng(0x1C500033ULL);
    for (int i = 0; i < 300; ++i) {
        const std::string payload = (i % 2 == 0) ? rng.mutate(seedIcs, 64) : rng.randomBytes(512);
        auto evs = parseIcsEvents(payload, "src-fuzz", "FuzzCal", windowStart, windowEnd);
        CHECK(evs.size() <= 2048);
    }

    std::printf("[PASS] testIcsCalendarParserFuzz\n");
}

void testAiQuotaResponseParserFuzz() {
    using namespace island::ai_quota_parse;

    const int64_t nowSec = 1767225600LL;

    // 1. Codex 限额正向与异常边界
    const std::string validCodex =
        R"({"limit_id":"codex","primary":{"used_percent":35.5,"window_minutes":300,"resets_at":1767236400},"secondary":{"used_percent":80,"window_minutes":10080,"resets_at":"2026-01-10T00:00:00Z"}})";
    auto codexOk = parseCodexLimitsJson(validCodex, nowSec, nowSec);
    CHECK(codexOk.has_value());
    CHECK(codexOk->status == "ok");
    CHECK(std::fabs(codexOk->fiveHour - 64.5) < 1e-6);
    CHECK(std::fabs(codexOk->weekly - 20.0) < 1e-6);

    // 拒绝非 codex limit_id、过期重置窗口、负数/溢出字段
    CHECK(!parseCodexLimitsJson(R"({"limit_id":"other","primary":{"used_percent":10,"window_minutes":300}})", nowSec, nowSec).has_value());
    auto expiredCodex = parseCodexLimitsJson(
        R"({"limit_id":"codex","primary":{"used_percent":10,"window_minutes":300,"resets_at":1000}})", nowSec, nowSec);
    CHECK(expiredCodex.has_value() && expiredCodex->metrics.empty());
    auto weirdCodex = parseCodexLimitsJson(
        R"({"limit_id":"codex","primary":{"used_percent":-50,"window_minutes":300,"reset_after_seconds":999999999999}})", nowSec, nowSec);
    CHECK(weirdCodex.has_value() && std::fabs(weirdCodex->fiveHour - 100.0) < 1e-6);

    // 2. DeepSeek / OpenRouter / Kimi / Relay 正向与负向
    auto dsOk = parseDeepSeekBalanceJson(
        R"({"balance_infos":[{"currency":"CNY","total_balance":"12.34","granted_balance":"2.00","topped_up_balance":"10.34"}]})");
    CHECK(dsOk.has_value() && dsOk->metrics.size() == 3);
    CHECK(!parseDeepSeekBalanceJson(R"({"balance_infos":[{"currency":"CNY","total_balance":-5}]})").has_value());

    auto orOk = parseOpenRouterCreditsJson(R"({"data":{"total_credits":25.0,"total_usage":5.5}})");
    CHECK(orOk.has_value() && orOk->metrics.size() == 1 && orOk->metrics[0].value == "$19.50");
    CHECK(!parseOpenRouterCreditsJson(R"({"data":{"total_credits":-1,"total_usage":0}})").has_value());

    auto kimiOk = parseKimiBalanceJson(R"({"data":{"available_balance":88.5,"voucher_balance":10.0}})");
    CHECK(kimiOk.has_value() && kimiOk->metrics.size() == 2);
    CHECK(!parseKimiBalanceJson(R"({"data":{"available_balance":"0x1p10"}})").has_value());

    auto relayOk = parseRelayBillingJson(R"({"hard_limit_usd":100.0})", R"({"total_usage":2550})");
    CHECK(relayOk.has_value() && relayOk->metrics.size() == 1 && relayOk->metrics[0].value == "$74.50");
    CHECK(!parseRelayBillingJson(R"({"hard_limit_usd":1e300})", R"({"total_usage":10})").has_value());

    // 3. 确定性 Fuzz
    DeterministicRng rng(0xA100A744ULL);
    for (int i = 0; i < 400; ++i) {
        const std::string p = (i % 2 == 0) ? rng.mutate(validCodex) : rng.randomBytes(256);
        (void)parseCodexLimitsJson(p, nowSec, nowSec);
        (void)parseDeepSeekBalanceJson(p);
        (void)parseOpenRouterCreditsJson(p);
        (void)parseKimiBalanceJson(p);
        (void)parseRelayBillingJson(p, p);
    }

    std::printf("[PASS] testAiQuotaResponseParserFuzz\n");
}

void testUpdaterManifestParserFuzz() {
    using namespace island::updater_manifest;

    // 1. SHA-256 清单解析边界
    const std::string validSha =
        "\xEF\xBB\xBF"
        "ABCDEF0123456789ABCDEF0123456789ABCDEF0123456789ABCDEF0123456789 *LyricIsland-5.6.5-Portable.zip\r\n"
        "0000000000000000000000000000000000000000000000000000000000000000  other.zip\n";
    const std::string gotHash = extractSha256ForAsset(validSha, "LyricIsland-5.6.5-Portable.zip");
    CHECK(gotHash == "abcdef0123456789abcdef0123456789abcdef0123456789abcdef0123456789");

    // 拒绝非法十六进制、长度错误、路径穿越资产名、超长清单
    const std::string badHexManifest =
        "ZZZZEF0123456789ABCDEF0123456789ABCDEF0123456789ABCDEF0123456789  LyricIsland-5.6.5-Portable.zip\n";
    CHECK(extractSha256ForAsset(badHexManifest, "LyricIsland-5.6.5-Portable.zip").empty());
    CHECK(extractSha256ForAsset(validSha, "../LyricIsland-5.6.5-Portable.zip").empty());
    CHECK(extractSha256ForAsset(std::string(kMaxShaManifestBytes + 16, 'a'), "a.zip").empty());

    // 2. Release JSON 清单解析边界（draft / prerelease / SSRF URL / 版本比较）
    const std::string releaseFeed = R"([
        {
            "draft": true,
            "prerelease": false,
            "tag_name": "v9.9.9",
            "assets": [
                {"name": "LyricIsland-9.9.9-Portable.zip", "browser_download_url": "https://github.com/Heiamer/DotIsle/releases/download/v9.9.9/LyricIsland-9.9.9-Portable.zip"},
                {"name": "LyricIsland-9.9.9-SHA256.txt", "browser_download_url": "https://github.com/Heiamer/DotIsle/releases/download/v9.9.9/LyricIsland-9.9.9-SHA256.txt"}
            ]
        },
        {
            "draft": false,
            "prerelease": false,
            "tag_name": "v5.7.0",
            "assets": [
                {"name": "LyricIsland-5.7.0-Portable.zip", "browser_download_url": "https://evil.attacker.invalid/pkg.zip"},
                {"name": "LyricIsland-5.7.0-SHA256.txt", "browser_download_url": "https://github.com/Heiamer/DotIsle/releases/download/v5.7.0/LyricIsland-5.7.0-SHA256.txt"}
            ]
        },
        {
            "draft": false,
            "prerelease": true,
            "tag_name": "v5.6.6-beta.1",
            "body": "beta notes",
            "assets": [
                {"name": "LyricIsland-5.6.6-beta.1-Portable.zip", "browser_download_url": "https://github.com/Heiamer/DotIsle/releases/download/v5.6.6-beta.1/LyricIsland-5.6.6-beta.1-Portable.zip"},
                {"name": "LyricIsland-5.6.6-beta.1-SHA256.txt", "browser_download_url": "https://github.com/Heiamer/DotIsle/releases/download/v5.6.6-beta.1/LyricIsland-5.6.6-beta.1-SHA256.txt"}
            ]
        },
        {
            "draft": false,
            "prerelease": false,
            "tag_name": "v5.6.5",
            "body": "stable notes",
            "assets": [
                {"name": "LyricIsland-5.6.5-Portable.zip", "browser_download_url": "https://github.com/Heiamer/DotIsle/releases/download/v5.6.5/LyricIsland-5.6.5-Portable.zip"},
                {"name": "LyricIsland-5.6.5-SHA256.txt", "browser_download_url": "https://github.com/Heiamer/DotIsle/releases/download/v5.6.5/LyricIsland-5.6.5-SHA256.txt"}
            ]
        }
    ])";

    auto stable = parseUpdaterReleaseManifestJson(releaseFeed, L"github", L"stable", false);
    CHECK(stable.has_value());
    CHECK(stable->version == L"5.6.5");

    auto beta = parseUpdaterReleaseManifestJson(releaseFeed, L"github", L"beta", false);
    CHECK(beta.has_value());
    CHECK(beta->version == L"5.6.6-beta.1");

    // 3. 确定性 Fuzz
    DeterministicRng rng(0x0D47E055ULL);
    for (int i = 0; i < 300; ++i) {
        const std::string p = (i % 2 == 0) ? rng.mutate(releaseFeed) : rng.randomBytes(256);
        (void)extractSha256ForAsset(p, "LyricIsland-5.6.5-Portable.zip");
        (void)parseUpdaterReleaseManifestJson(p, L"github", L"stable", false);
    }

    std::printf("[PASS] testUpdaterManifestParserFuzz\n");
}

void testStrictJsonAndUtf8BoundariesFuzz() {
    using namespace island::backup;
    using namespace island::settings_merge;

    // 1. 深层嵌套 JSON 炸弹必须安全拒绝而非栈溢出
    std::string deepArr(512, '[');
    deepArr.append(512, ']');
    JsonValue out;
    CHECK(!parseJsonStrict(deepArr, out, nullptr));

    std::string deepObj;
    for (int i = 0; i < 200; ++i) deepObj.append("{\"a\":");
    deepObj.append("1");
    deepObj.append(200, '}');
    CHECK(!parseJsonStrict(deepObj, out, nullptr));

    // 2. 尾随垃圾、截断转义、内嵌 NUL
    CHECK(!parseJsonStrict("{\"a\":1} trailing", out, nullptr));
    CHECK(!parseJsonStrict("{\"a\":\"unterminated", out, nullptr));
    CHECK(!parseJsonStrict(std::string("{\"a\":1}\0extra", 13), out, nullptr));

    // 3. 非法显示配置与越界字段规范化（与 E2E 升级契约 1:1 对齐）
    JsonValue legacy;
    CHECK(parseJsonStrict(
        R"({"SettingsTheme":"Dark","HiddenDisplay":"InvalidLegacyHidden","TaskbarDockAlign":"InvalidAlign","IslandOpacity":5,"TopFraction":2.5,"CenterX":-0.5,"CompactWidth":340})",
        legacy, nullptr));
    JsonValue norm = normalizeSettingsJsonValue(legacy);
    CHECK(norm.isObject());
    const auto& obj = norm.asObject();
    CHECK(obj.at("SettingsTheme").asString() == "Dark");
    CHECK(obj.at("HiddenDisplay").asString() == "Strip");
    CHECK(obj.at("TaskbarDockAlign").asString() == "Auto");
    CHECK(obj.at("IslandOpacity").asNumber() == 20.0);
    CHECK(obj.at("TopFraction").asNumber() == 0.95);
    CHECK(obj.at("CenterX").asNumber() == 0.05);
    CHECK(obj.at("CompactWidth").asNumber() == 340.0);

    // 4. 确定性 JSON Fuzz（500 组随机/变异 JSON + 规范化）
    DeterministicRng rng(0x1507F066ULL);
    const std::string seedJson = R"({"SettingsTheme":"Dark","Motion":{"Radius":30,"Curve":[0.2,0.8,0.2,1.0]},"SelectedSources":["Netease"]})";
    for (int i = 0; i < 500; ++i) {
        const std::string raw = (i % 2 == 0) ? rng.mutate(seedJson) : rng.randomBytes(256);
        JsonValue parsed;
        if (parseJsonStrict(raw, parsed, nullptr) && parsed.isObject()) {
            JsonValue normalized = normalizeSettingsJsonValue(parsed);
            CHECK(normalized.isObject());
        }
    }

    std::printf("[PASS] testStrictJsonAndUtf8BoundariesFuzz\n");
}

} // namespace

int main() {
    testCodecDecompressionAndDecryptionFuzz();
    testTtmlAndLrcParsersFuzz();
    testIcsCalendarParserFuzz();
    testAiQuotaResponseParserFuzz();
    testUpdaterManifestParserFuzz();
    testStrictJsonAndUtf8BoundariesFuzz();

    std::printf("untrusted_parsers_fuzz_test: passed=%d failed=%d\n", gPassed, gFailed);
    return gFailed == 0 ? 0 : 1;
}
