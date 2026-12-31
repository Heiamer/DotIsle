// DotIsle 非受信任解析器边界单元测试与确定性 Fuzz / 畸形输入测试套件。
// 覆盖：Zlib Inflate / KRC / QRC 解压解密、TTML、LRC/QRC/KRC/YRC、ICS、AI Quota 响应、
// 更新器 Manifest、严格 JSON / UTF-8 边界、Named Pipe 帧解析、AI 会话 JSONL 尾部游标、
// 通知文本与 XML 提取、微信 4 会话/协议解析。
// 纯 C++23，支持 Linux GCC ASan/UBSan、MinGW 交叉编译检查与 Windows MSVC Release/ASan CTest。

#include "ai_quota_parse.h"
#include "ai_session_http_security.h"
#include "ai_session_jsonl_tail.h"
#include "apple_ttml_parse.h"
#include "autostart_sync.h"
#include "calendar_duration.h"
#include "calendar_sync.h"
#include "clipboard_core.h"
#include "clipboard_history_core.h"
#include "config_backup.h"
#include "declarative_widget_core.h"
#include "media_fallback.h"
#include "netease_cdp_core.h"
#include "notification_text.h"
#include "online_lyrics_codec.h"
#include "online_lyrics_parse.h"
#include "pipe_framing.h"
#include "quick_reminder_parser.h"
#include "settings_merge.h"
#include "updater_manifest_parse.h"
#include "wechat4_logic.h"

#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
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

std::wstring makeRandomWide(DeterministicRng& rng, size_t maxLen) {
    static constexpr wchar_t kInteresting[] = {
        L'\0', L'\r', L'\n', L'\t', L' ', L'[', L']', L'<', L'>', L'&', L';', L'"', L'\'', L'/', L'\\', L':',
        L'.',  L'~',  L'|',  L'`',  L'@', L'+', L'-', L'0', L'9', L'a', L'Z', L'我', L'你', L'条', L'静', L'音',
        static_cast<wchar_t>(0x001F), static_cast<wchar_t>(0x007F), static_cast<wchar_t>(0x00A0),
        static_cast<wchar_t>(0x200B), static_cast<wchar_t>(0x3000), static_cast<wchar_t>(0xD83D),
        static_cast<wchar_t>(0xDE00), static_cast<wchar_t>(0xDBFF), static_cast<wchar_t>(0xDC00),
        static_cast<wchar_t>(0xFF01), static_cast<wchar_t>(0xFF3B), static_cast<wchar_t>(0xFF3D),
    };
    const size_t n = rng.nextRange(maxLen + 1);
    std::wstring out;
    out.reserve(n);
    for (size_t i = 0; i < n; ++i) {
        if (rng.nextRange(3) != 0) {
            out.push_back(kInteresting[rng.nextRange(std::size(kInteresting))]);
        } else {
            out.push_back(static_cast<wchar_t>(rng.nextU64() & 0xFFFFu));
        }
    }
    return out;
}

std::wstring mutateWide(DeterministicRng& rng, std::wstring_view seed, size_t maxExtra = 32) {
    std::wstring s(seed);
    const size_t ops = 1 + rng.nextRange(6);
    for (size_t k = 0; k < ops; ++k) {
        const size_t mode = rng.nextRange(4);
        if (mode == 0 && !s.empty()) {
            auto r = makeRandomWide(rng, 1);
            if (!r.empty()) {
                s[rng.nextRange(s.size())] = r[0];
            }
        } else if (mode == 1 && !s.empty()) {
            const size_t cut = rng.nextRange(s.size());
            s.erase(cut, 1 + rng.nextRange(std::min<size_t>(8, s.size() - cut)));
        } else if (mode == 2 && s.size() < seed.size() + maxExtra) {
            auto r = makeRandomWide(rng, 2);
            s.insert(rng.nextRange(s.size() + 1), r);
        } else if (mode == 3 && !s.empty()) {
            s.resize(rng.nextRange(s.size()));
        }
    }
    return s;
}

void testPipeFramingFuzz() {
    using namespace island::pipe_framing;

    // 1. 空输入、空行、CRLF 分片边界
    {
        PipeRequestFrameReader r;
        CHECK(r.append("") == FrameStatus::Incomplete);
        CHECK(r.append("\n") == FrameStatus::Complete);
        CHECK(r.line().empty());
        // Complete 后后续 append 必须幂等
        CHECK(r.append("ignored\n") == FrameStatus::Complete);
        CHECK(r.line().empty());
    }
    {
        PipeRequestFrameReader r;
        CHECK(r.append("{\"cmd\":\"ping\"}\r") == FrameStatus::Incomplete);
        CHECK(r.append("\ntrailing") == FrameStatus::Complete);
        CHECK(r.line() == "{\"cmd\":\"ping\"}");
    }

    // 2. 精确 64 KiB 边界与 64 KiB + 1 超大负载拒绝
    {
        PipeRequestFrameReader exact;
        const std::string maxLine(kMaxPipeRequestBytes, 'x');
        CHECK(exact.append(maxLine) == FrameStatus::Incomplete);
        CHECK(exact.append("\n") == FrameStatus::Complete);
        CHECK(exact.line().size() == kMaxPipeRequestBytes);
    }
    {
        PipeRequestFrameReader overWithNl;
        const std::string tooLong(kMaxPipeRequestBytes + 1, 'y');
        CHECK(overWithNl.append(tooLong + "\n") == FrameStatus::TooLarge);
        CHECK(overWithNl.sawNewlineWhileOversized());
        CHECK(overWithNl.append("more") == FrameStatus::TooLarge);
    }
    {
        PipeRequestFrameReader overNoNl;
        const std::string chunk(kMaxPipeRequestBytes / 2 + 16, 'z');
        CHECK(overNoNl.append(chunk) == FrameStatus::Incomplete);
        CHECK(overNoNl.append(chunk) == FrameStatus::TooLarge);
        CHECK(!overNoNl.sawNewlineWhileOversized());
    }

    // 3. oversizedRequestErrorJson 必须是合法严格 JSON 且以 '\n' 结尾
    {
        const std::string errJson = oversizedRequestErrorJson();
        CHECK(!errJson.empty() && errJson.back() == '\n');
        island::backup::JsonValue parsed;
        CHECK(island::backup::parseJsonStrict(errJson.substr(0, errJson.size() - 1), parsed, nullptr));
        CHECK(parsed.isObject());
        CHECK(parsed.asObject().at("errorCode").asString() == "REQUEST_TOO_LARGE");
    }

    // 4. writeAllChunks 部分写入、0 字节写入、越界写入与 I/O 失败防护
    {
        std::string payload(kPipeWriteChunkBytes * 2 + 137, 'A');
        std::string captured;
        CHECK(writeAllChunks(
            payload,
            [&](const char* ptr, std::size_t len, std::size_t& outWritten) {
                const std::size_t step = std::min<std::size_t>(len, 1021);
                captured.append(ptr, step);
                outWritten = step;
                return true;
            },
            0 /* fallback to default */));
        CHECK(captured == payload);

        // 0 字节写入必须中止返回 false
        CHECK(!writeAllChunks("abc", [](const char*, std::size_t, std::size_t& outWritten) {
            outWritten = 0;
            return true;
        }));
        // 越界写入必须中止返回 false
        CHECK(!writeAllChunks("abc", [](const char*, std::size_t len, std::size_t& outWritten) {
            outWritten = len + 1;
            return true;
        }));
        // 底层 I/O 失败返回 false
        CHECK(!writeAllChunks("abc", [](const char*, std::size_t, std::size_t&) { return false; }));
        // 空负载直接成功
        CHECK(writeAllChunks("", [](const char*, std::size_t, std::size_t&) { return false; }));
    }

    // 5. resolveHistoryOpenSource 边界与畸形输入
    {
        CHECK(resolveHistoryOpenSource({"id1", "src1"}, "legacy", [](std::string_view) { return std::string("hit"); }) == "src1");
        CHECK(resolveHistoryOpenSource({"id1", ""}, "legacy", [](std::string_view id) { return std::string("lookup:") + std::string(id); }) == "lookup:id1");
        CHECK(resolveHistoryOpenSource({"", ""}, "legacy", [](std::string_view id) { return std::string("lookup:") + std::string(id); }) == "lookup:legacy");
        CHECK(resolveHistoryOpenSource({"", ""}, "", [](std::string_view) { return std::string("bad"); }).empty());
    }

    // 6. 确定性 Fuzz：500 轮随机切片、畸形 UTF-8、内嵌 NUL、控制字符与超大负载
    DeterministicRng rng(0xB1FE0077ULL);
    const std::string seedFrame = "{\"command\":\"update\",\"value\":{\"key\":\"Theme\",\"val\":\"\xFF\xFE\xC0\xAF\"}}\r\n";
    for (int i = 0; i < 500; ++i) {
        const std::size_t limit = (i % 5 == 0) ? 128 : kMaxPipeRequestBytes;
        PipeRequestFrameReader reader(limit);
        std::string stream;
        if (i % 7 == 0) {
            // 构造超大含控制字符与内嵌 NUL 的流
            stream.assign(limit + 32, '\0');
            for (std::size_t j = 0; j < stream.size(); j += 17) {
                stream[j] = static_cast<char>(rng.nextByte());
            }
            if (i % 14 == 0) stream.push_back('\n');
        } else if (i % 2 == 0) {
            stream = rng.mutate(seedFrame, 64);
        } else {
            stream = rng.randomBytes(384);
        }

        std::size_t off = 0;
        while (off < stream.size()) {
            const std::size_t step = 1 + rng.nextRange(std::min<std::size_t>(64, stream.size() - off));
            const auto st = reader.append(std::string_view(stream.data() + off, step));
            off += step;
            if (st == FrameStatus::Complete) {
                CHECK(reader.line().size() <= limit);
                break;
            }
            if (st == FrameStatus::TooLarge) {
                break;
            }
        }
        (void)resolveHistoryOpenSource(
            {stream.substr(0, std::min<std::size_t>(stream.size(), 32)), ""},
            stream.substr(0, std::min<std::size_t>(stream.size(), 16)),
            [](std::string_view id) { return std::string(id); });
    }

    std::printf("[PASS] testPipeFramingFuzz\n");
}

void testAiSessionJsonlTailFuzz() {
    using namespace island::ai_session;
    namespace fs = std::filesystem;

    struct ScopedTempDir {
        fs::path dir;
        ScopedTempDir() {
            static std::atomic<int> seq{0};
            const auto stamp = std::chrono::steady_clock::now().time_since_epoch().count();
            dir = fs::temp_directory_path() /
                  ("dotisle_fuzz_jsonl_" + std::to_string(stamp) + "_" + std::to_string(++seq));
            std::error_code ec;
            fs::remove_all(dir, ec);
            fs::create_directories(dir, ec);
        }
        ~ScopedTempDir() {
            std::error_code ec;
            fs::remove_all(dir, ec);
        }
    } tmp;

    struct FuzzLineState {
        int64_t timestampSec = 0;
        std::string status;
    };

    auto consumer = [](std::string_view line,
                       std::string& inheritedSid,
                       std::string& inheritedProj,
                       std::optional<FuzzLineState>& latest) {
        if (line.empty()) return;
        if (line.back() == '\r') line.remove_suffix(1);
        island::backup::JsonValue parsed;
        if (!island::backup::parseJsonStrict(line, parsed, nullptr) || !parsed.isObject()) {
            return;
        }
        const auto& obj = parsed.asObject();
        if (auto it = obj.find("sessionId"); it != obj.end() && it->second.isString()) {
            inheritedSid = it->second.asString();
        }
        if (auto it = obj.find("project"); it != obj.end() && it->second.isString()) {
            inheritedProj = it->second.asString();
        }
        if (auto it = obj.find("status"); it != obj.end() && it->second.isString()) {
            latest = FuzzLineState{1767225600LL, it->second.asString()};
        }
    };

    auto writeAll = [](const fs::path& p, std::string_view data) {
        std::ofstream f(p, std::ios::binary | std::ios::trunc);
        f.write(data.data(), static_cast<std::streamsize>(data.size()));
        f.flush();
    };
    auto appendAll = [](const fs::path& p, std::string_view data) {
        std::ofstream f(p, std::ios::binary | std::ios::app);
        f.write(data.data(), static_cast<std::streamsize>(data.size()));
        f.flush();
    };

    const fs::path logPath = tmp.dir / "fuzz_session.jsonl";
    JsonlTailCursor<FuzzLineState> cursor{};

    // 1. 不存在文件与空文件
    CHECK(!queryFileIdentity(logPath).valid);
    CHECK(!updateJsonlTailCursor(logPath, cursor, consumer).has_value());

    writeAll(logPath, "");
    CHECK(!updateJsonlTailCursor(logPath, cursor, consumer).has_value());
    CHECK(cursor.fullResetCount == 1);

    // 2. 深层嵌套 JSON 炸弹 + 畸形 UTF-8 + 内嵌 NUL + 合法行混合
    std::string deepBomb(256, '{');
    deepBomb.append(256, '}');
    const std::string invalidUtf8Line = "{\"status\":\"\xFF\xFE\xC0\xAF\"}\n";
    const std::string nulLine = std::string("{\"status\":\"bad\0nul\"}\n", 21);
    const std::string validLine = "{\"sessionId\":\"s1\",\"project\":\"DotIsle\",\"status\":\"thinking\"}\n";
    writeAll(logPath, deepBomb + "\n" + invalidUtf8Line + nulLine + validLine);
    auto r1 = updateJsonlTailCursor(logPath, cursor, consumer);
    CHECK(r1.has_value() && r1->status == "thinking");
    CHECK(cursor.inheritedSessionId == "s1");
    CHECK(cursor.inheritedProject == "DotIsle");

    // 3. 超长无换行残片（> kMaxPendingPartialLineBytes）必须推进 committedOffset 防止死循环重读
    const std::string hugePartial(kMaxPendingPartialLineBytes + 128, 'A');
    appendAll(logPath, hugePartial);
    auto rHuge = updateJsonlTailCursor(logPath, cursor, consumer);
    CHECK(rHuge.has_value());
    CHECK(cursor.committedOffset == fs::file_size(logPath));

    // 4. 确定性 Fuzz：200 轮随机追加/半行/截断/轮转/畸形字节（配合小窗口 4096 覆盖滑窗与 skipFirstPartialLine）
    DeterministicRng rng(0x15041088ULL);
    JsonlTailCursor<FuzzLineState> fuzzCursor{};
    const fs::path fuzzPath = tmp.dir / "fuzz_stream.jsonl";
    const fs::path rotatePath = tmp.dir / "fuzz_stream.jsonl.old";
    writeAll(fuzzPath, validLine);

    for (int i = 0; i < 200; ++i) {
        const size_t action = rng.nextRange(6);
        if (action == 0) {
            appendAll(fuzzPath, rng.randomBytes(256));
        } else if (action == 1) {
            appendAll(fuzzPath, rng.mutate(validLine, 64));
        } else if (action == 2) {
            // 写半行再立刻轮询，再补齐
            const std::string half = "{\"status\":\"tool_";
            appendAll(fuzzPath, half);
            (void)updateJsonlTailCursor(fuzzPath, fuzzCursor, consumer, 4096);
            appendAll(fuzzPath, "use\"}\n");
        } else if (action == 3) {
            // 截断覆写
            writeAll(fuzzPath, rng.randomBytes(128));
        } else if (action == 4) {
            // 轮转重建
            std::error_code ec;
            fs::remove(rotatePath, ec);
            fs::rename(fuzzPath, rotatePath, ec);
            writeAll(fuzzPath, validLine + rng.randomBytes(512));
        } else {
            // 超过 4096 窗口的大块无换行/多行数据
            std::string big(5000, 'x');
            if (i % 2 == 0) {
                big[2500] = '\n';
                big.append(validLine);
            }
            appendAll(fuzzPath, big);
        }
        (void)updateJsonlTailCursor(fuzzPath, fuzzCursor, consumer, 4096);
        CHECK(fuzzCursor.committedOffset <= fuzzCursor.lastObservedSize);
    }

    std::printf("[PASS] testAiSessionJsonlTailFuzz\n");
}

void testNotificationTextFuzz() {
    using namespace island;

    // 1. 空输入、极小截断与控制字符清理
    CHECK(sanitizeToastText(L"", 160).empty());
    CHECK(sanitizeToastText(L"hello", 0).empty());
    CHECK(sanitizeToastText(L"   \r\n\t  \x01\x02\x1F\x7F  ").empty());
    CHECK(sanitizeToastText(L"  验证码：\r\n\t 123456 \x07 ", 160) == L"验证码： 123456");

    // 2. UTF-16 代理对边界与孤立代理过滤（兼容 Linux 32-bit wchar_t 与 Windows 16-bit wchar_t）
    const wchar_t hi = static_cast<wchar_t>(0xD83D);
    const wchar_t lo = static_cast<wchar_t>(0xDE00);
    std::wstring validPair{hi, lo};
    CHECK(sanitizeToastText(validPair, 2) == validPair);
    CHECK(sanitizeToastText(validPair, 1).empty()); // 不截断代理对
    std::wstring edgePair{L'A', hi, lo};
    CHECK(sanitizeToastText(edgePair, 2) == L"A");
    std::wstring loneSurrogates{hi, L'X', lo, L'Y', hi, hi, lo};
    CHECK(sanitizeToastText(loneSurrogates, 16) == (std::wstring(L"XY") + validPair));

    // 3. XML 实体解码与 Toast 节点提取对抗边界
    CHECK(decodeXmlEntities(L"&amp;&lt;&gt;&quot;&apos;&amp;lt;&unknown;&") == L"&<>\"'&lt;&unknown;&");
    CHECK(extractToastTextNodes(L"<nottoast><text>hi</text></nottoast>").empty());
    {
        const std::wstring xml =
            L"<toast><visual><binding>"
            L"<texture>skip</texture>"
            L"<text id=\"0\"/>"
            L"<text>  \x01验证码 &lt;8848&gt;\r\n</text>"
            L"<text id=\"2\">来自 &quot;DotIsle&quot;</text>"
            L"<text>第三行</text>"
            L"<text>第四行被上限截断</text>"
            L"</binding></visual></toast>";
        const auto nodes = extractToastTextNodes(xml, 64);
        CHECK(nodes.size() == 3);
        CHECK(nodes[0] == L"验证码 <8848>");
        CHECK(nodes[1] == L"来自 \"DotIsle\"");
        CHECK(nodes[2] == L"第三行");
    }
    // 未闭合标签与超长负载
    CHECK(extractToastTextNodes(L"<toast><text>unclosed").empty());
    CHECK(extractToastTextNodes(L"<toast><text").empty());
    {
        std::wstring hugeXml = L"<toast><text>";
        hugeXml.append(32768, L'A');
        hugeXml.append(L"</text></toast>");
        const auto nodes = extractToastTextNodes(hugeXml, 80);
        CHECK(nodes.size() == 1 && nodes[0].size() == 80);
    }

    // 4. 确定性 Fuzz：400 轮随机/变异宽字符与畸形 Toast XML
    DeterministicRng rng(0x10A57099ULL);
    const std::wstring seedToast = L"<toast><visual><text>验证码 654321 &amp; &lt;ok&gt;</text><text>Body</text></visual></toast>";
    for (int i = 0; i < 400; ++i) {
        const size_t maxChars = (i % 7 == 0) ? rng.nextRange(4) : (8 + rng.nextRange(160));
        const std::wstring raw = (i % 2 == 0) ? mutateWide(rng, seedToast, 64) : makeRandomWide(rng, 256);
        const std::wstring sanitized = sanitizeToastText(raw, maxChars);
        CHECK(sanitized.size() <= maxChars);
        using UnsignedWChar = std::make_unsigned_t<wchar_t>;
        for (size_t k = 0; k < sanitized.size(); ++k) {
            const uint32_t u = static_cast<uint32_t>(static_cast<UnsignedWChar>(sanitized[k]));
            CHECK(u >= 0x20u && u != 0x7Fu);
            if (isUtf16HighSurrogate(u)) {
                CHECK(k + 1 < sanitized.size());
                const uint32_t nextU = static_cast<uint32_t>(static_cast<UnsignedWChar>(sanitized[k + 1]));
                CHECK(isUtf16LowSurrogate(nextU));
                ++k;
            } else {
                CHECK(!isUtf16LowSurrogate(u));
            }
        }
        const auto nodes = extractToastTextNodes(raw, maxChars);
        CHECK(nodes.size() <= 3);
        for (const auto& node : nodes) {
            CHECK(!node.empty() && node.size() <= maxChars);
        }
    }

    std::printf("[PASS] testNotificationTextFuzz\n");
}

void testWeChat4LogicFuzz() {
    using namespace island::im::wechat4;

    // 1. 未读计数与时间戳边界
    CHECK(parseUnreadCount(L"[3]").value_or(0) == 3);
    CHECK(parseUnreadCount(L"12条未读").value_or(0) == 12);
    CHECK(parseUnreadCount(L"99+条未读消息").value_or(0) == 99);
    CHECK(parseUnreadCount(L"5 unread").value_or(0) == 5);
    CHECK(!parseUnreadCount(L"").has_value());
    CHECK(!parseUnreadCount(L"123456条未读").has_value()); // > 5 digits
    CHECK(!parseUnreadCount(L"42").has_value()); // 无单位无方括号

    CHECK(isWeChatTimestamp(L"刚刚"));
    CHECK(isWeChatTimestamp(L"12:34"));
    CHECK(!isWeChatTimestamp(L"12:34:56:78:90:12:34"));

    // 2. 会话行解析、免打扰/@我/@所有人/公众号/折叠聊天与多前缀剥离
    {
        auto p = parseWeChat4SessionRow(L"研发群\n消息免打扰\n3条未读\n15:03\n[有人@我] 请看下构建日志", L"session_item_dev_1");
        CHECK(p.has_value());
        CHECK(p->muted && p->mention && p->unread == 3);
        CHECK(p->body == L"请看下构建日志");
        CHECK(shouldNotifyWeChatSession(*p));
    }
    {
        auto p = parseWeChat4SessionRow(L"研发群\n消息免打扰\n3条未读\n15:03\n[@所有人] 公告", L"session_item_dev_2");
        CHECK(p.has_value());
        CHECK(p->muted && p->mentionAll && !p->mention);
        CHECK(!shouldNotifyWeChatSession(*p));
    }
    {
        auto p = parseWeChat4SessionRow(L"公众号\n2条未读\n15:03\n每日推送", L"session_item_gh_123");
        CHECK(p.has_value() && p->officialAccount);
        CHECK(!shouldNotifyWeChatSession(*p));
    }
    {
        // 好友普通消息含短词 "静音" 不能被误吞为免打扰
        auto p = parseWeChat4SessionRow(L"张三\n静音\n16:01\n明天见", L"session_item_zhangsan");
        CHECK(p.has_value() && !p->muted);
        CHECK(p->body.find(L"静音") != std::wstring::npos);
    }
    {
        // 大量重复方括号前缀（防无限循环）
        std::wstring nested;
        for (int i = 0; i < 64; ++i) nested += L"[有人@我]";
        nested += L"最终正文";
        auto p = parseWeChat4SessionRow(L"群聊\n1条未读\n10:00\n" + nested, L"session_item_nested");
        CHECK(p.has_value() && p->mention && p->body == L"最终正文");
    }

    // 3. weixin:// 协议命令与安装路径对抗校验
    CHECK(isTrustedWeChatInstallPath(L"C:\\Program Files\\Tencent\\Weixin\\Weixin.exe", L'c'));
    CHECK(isTrustedWeChatInstallPath(L"D:\\Software\\Weixin\\4.0.3.22\\Weixin.exe", L'c'));
    CHECK(!isTrustedWeChatInstallPath(L"C:\\Users\\Alice\\Weixin\\Weixin.exe", L'c'));
    CHECK(!isTrustedWeChatInstallPath(L"C:\\Program Files.\\Tencent\\Weixin\\Weixin.exe", L'c'));
    CHECK(!isTrustedWeChatInstallPath(L"C:\\PROGRA~1\\Tencent\\Weixin\\Weixin.exe", L'c'));
    CHECK(!isTrustedWeChatInstallPath(L"C:\\Program Files\\Tencent\\Weixin\\Weixin.exe:ads", L'c'));
    CHECK(!isTrustedWeChatInstallPath(L"\\\\evil\\share\\Weixin.exe", L'c'));

    CHECK(validateWeixinProtocolCommand(L"\"C:\\Program Files\\Tencent\\Weixin\\Weixin.exe\" \"%1\"", L'c').valid);
    CHECK(!validateWeixinProtocolCommand(L"\"C:\\Program Files\\Tencent\\Weixin\\Weixin.exe\" & calc.exe", L'c').valid);
    CHECK(!validateWeixinProtocolCommand(L"\"C:\\Program Files\\Tencent\\Weixin\\..\\..\\cmd.exe\"", L'c').valid);
    CHECK(!validateWeixinProtocolCommand(L"\"C:\\Program Files\\Tencent\\Weixin\\Weixin.exe", L'c').valid);
    CHECK(!validateWeixinProtocolCommand(std::wstring(1200, L'A'), L'c').valid);

    // 4. 闪烁交叉验证状态机边界
    {
        WeChatSessionSnapshot emptyAvail{true, {}};
        WeChatSessionSnapshot unavail{false, {}};
        CHECK(evaluateFlashCrossValidation(std::nullopt, unavail, false).verdict == FlashVerdict::PendingRetry);
        CHECK(evaluateFlashCrossValidation(std::nullopt, unavail, true).verdict == FlashVerdict::FallbackUiaUnavailable);
        CHECK(evaluateFlashCrossValidation(emptyAvail, emptyAvail, true).verdict == FlashVerdict::SuppressNoise);
    }

    // 5. 确定性 Fuzz：400 轮随机/变异会话行、UIA 子节点与协议命令
    DeterministicRng rng(0x4EC4A744ULL);
    const std::wstring seedRow = L"测试群\n消息免打扰\n[2条]\n15:03\n[有人@我] 你好世界";
    const std::wstring seedCmd = L"\"C:\\Program Files\\Tencent\\Weixin\\Weixin.exe\" \"%1\"";
    for (int i = 0; i < 400; ++i) {
        const std::wstring rawRow = (i % 2 == 0) ? mutateWide(rng, seedRow, 64) : makeRandomWide(rng, 256);
        const std::wstring rawId = makeRandomWide(rng, 48);
        const std::wstring rawHelp = makeRandomWide(rng, 48);
        const std::wstring rawStatus = makeRandomWide(rng, 48);

        (void)parseUnreadCount(rawId);
        (void)isWeChatTimestamp(rawId);
        if (auto parsed = parseWeChat4SessionRow(rawRow, rawId)) {
            (void)shouldNotifyWeChatSession(*parsed);
        }

        std::vector<WeChatUiaChildElement> children;
        const size_t childCount = rng.nextRange(5);
        for (size_t c = 0; c < childCount; ++c) {
            static constexpr int kTypes[] = {0, 50000, 50006, 50020, 50033};
            children.push_back(WeChatUiaChildElement{
                kTypes[rng.nextRange(std::size(kTypes))],
                makeRandomWide(rng, 24),
                makeRandomWide(rng, 24),
                makeRandomWide(rng, 48),
            });
        }
        if (auto structuredIn = buildWeChatSessionRowInputFromUia(rawRow, rawId, rawHelp, rawStatus, (i % 2) == 0, children)) {
            if (auto parsed = parseWeChat4SessionRowStructured(*structuredIn)) {
                (void)shouldNotifyWeChatSession(*parsed);
            }
        }

        const std::wstring rawCmd = (i % 2 == 0) ? mutateWide(rng, seedCmd, 64) : makeRandomWide(rng, 160);
        auto protoRes = validateWeixinProtocolCommand(rawCmd, L'c');
        if (protoRes.valid) {
            CHECK(isTrustedWeChatInstallPath(protoRes.executablePath, L'c'));
        }
    }

    std::printf("[PASS] testWeChat4LogicFuzz\n");
}

void testAiSessionHttpSecurityFuzz() {
    using namespace island::ai_session::http_security;
    constexpr uint16_t kPort = 19876;
    const std::string token(64, 'a');

    // 1. 确定性对抗报文：超 16 KiB 头部、obs-fold、裸 CR/LF、控制字符头名、HTTP/2.0、重复关键头
    {
        const std::string hugeHead =
            "POST /hook HTTP/1.1\r\nHost: 127.0.0.1:19876\r\nX-Pad: " +
            std::string(kMaxHttpHeaderBytes + 64, 'x');
        const auto parsed = parseHttpRequestHead(hugeHead);
        CHECK(!parsed.valid && parsed.errorStatus == 431);
        const auto res = validateHttpHookRequest(parsed, kPort, token);
        CHECK(!res.ok && res.statusCode == 431);
    }
    const std::vector<std::string> hostileHeads = {
        "POST /hook HTTP/1.1\r\nHost: 127.0.0.1:19876\r\n folded: value\r\nAuthorization: Bearer " + token,
        "POST /hook HTTP/1.1\r\nHost: 127.0.0.1:19876\nAuthorization: Bearer " + token,
        "POST /hook HTTP/1.1\r\nHost: 127.0.0.1:19876\rAuthorization: Bearer " + token,
        "POST /hook HTTP/1.1\r\nBad\x01Name: 1\r\nHost: 127.0.0.1:19876\r\nAuthorization: Bearer " + token,
        "POST /hook HTTP/2.0\r\nHost: 127.0.0.1:19876\r\nAuthorization: Bearer " + token,
        "POST /hook HTTP/1.1\r\nHost: 127.0.0.1:19876\r\nHost: localhost:19876\r\nAuthorization: Bearer " + token + "\r\nContent-Type: application/json",
        "POST /hook HTTP/1.1\r\nHost: 127.0.0.1:19876\r\nAuthorization: Bearer " + token + "\r\nAuthorization: Bearer " + token + "\r\nContent-Type: application/json",
        "POST /hook HTTP/1.1\r\nHost: 127.0.0.1:19876\r\nAuthorization: Bearer " + token + "\r\nContent-Type: application/json\r\nContent-Type: application/json",
    };
    for (const auto& raw : hostileHeads) {
        const auto head = parseHttpRequestHead(raw);
        const auto res = validateHttpHookRequest(head, kPort, token);
        CHECK(!res.ok);
    }

    // 2. 确定性 Fuzz：500 轮随机/变异 HTTP 请求头
    DeterministicRng rng(0x48545450534543ULL);
    const std::string seedValid =
        "POST /hook HTTP/1.1\r\nHost: 127.0.0.1:19876\r\nAuthorization: Bearer " +
        token + "\r\nContent-Type: application/json\r\nContent-Length: 2";
    for (int i = 0; i < 500; ++i) {
        const std::string raw = (i % 2 == 0) ? rng.mutate(seedValid, 96) : rng.randomBytes(512);
        const auto head = parseHttpRequestHead(raw);
        const auto res = validateHttpHookRequest(head, kPort, token);
        if (res.ok) {
            CHECK(head.valid);
            CHECK(head.origins.empty());
            CHECK(head.hosts.size() == 1);
            CHECK(head.authorizations.size() == 1);
        }
    }

    std::printf("[PASS] testAiSessionHttpSecurityFuzz\n");
}

void testQuickReminderParserFuzz() {
    using namespace island::quick_reminder;

    // 1. 确定性边界：控制字符、孤立代理对、全角数字、超大字符串、整数溢出与极端日期
    const std::vector<std::wstring> edgeInputs = {
        L"",
        L"   \t  ",
        L"10分钟后 开会\x01",
        L"\xD800 明天 9:00 孤立代理对",
        L"\xDC00 15分钟后 反向代理对",
        L"９９９９９９９９９９９９９９９９９９分钟后 溢出测试",
        L"99999999999999999999小时后 溢出测试",
        L"9999-12-31 23:59 极端年末",
        L"10000-01-01 00:00 越界年份",
        L"0000-00-00 99:99 非法日期",
        L"２０２６-０２-２９ １２:３０ 非闰年全角",
        std::wstring(2048, L'明') + L" 9:00 超长输入",
        L"in 999999999999m overflow",
    };
    for (const auto& s : edgeInputs) {
        const auto r = parseQuickReminder(s, L"2026-05-01", L"10:30");
        if (r.ok) {
            CHECK(!r.date.empty() && !r.time.empty() && !r.title.empty());
        }
    }

    // 非法 today/now 基准参数不得崩溃
    CHECK(!parseQuickReminder(L"10分钟后 喝水", L"bad-date", L"10:00").ok);
    CHECK(!parseQuickReminder(L"10分钟后 喝水", L"2026-05-01", L"99:99").ok);

    // 2. 确定性 Fuzz：500 轮中英文自然语言变异与随机宽字符串
    DeterministicRng rng(0x5152454D494E44ULL);
    const std::vector<std::wstring> seeds = {
        L"明天 9:00 开会",
        L"15分钟后 喝水",
        L"今晚 8点半 健身",
        L"in 25m standup",
        L"2026-12-31 23:55 跨年",
        L"开会 后天 14:30",
    };
    for (int i = 0; i < 500; ++i) {
        const std::wstring raw = (i % 2 == 0)
            ? mutateWide(rng, seeds[rng.nextRange(seeds.size())], 48)
            : makeRandomWide(rng, 256);
        const auto r = parseQuickReminder(raw, L"2026-05-01", L"10:30");
        if (r.ok) {
            CHECK(r.date.size() == 10);
            CHECK(r.time.size() == 5);
            CHECK(!r.title.empty());
        }
    }

    std::printf("[PASS] testQuickReminderParserFuzz\n");
}

void testAutoStartSyncFuzz() {
    using namespace island::autostart_sync;

    // 1. 确定性边界：未闭合引号、连续转义符、UNC 路径、含空字符/控制字符命令、畸形 StartupApproved
    CHECK(extractExecutableFromRunCommand("\"C:\\Program Files\\DotIsle\\LyricIsland.exe").empty());
    CHECK(extractExecutableFromRunCommand("\"\"").empty());
    CHECK(normalizeWindowsPath("\\\\Server\\Share\\DotIsle\\LyricIsland.exe") ==
          "\\\\server\\share\\dotisle\\lyricisland.exe");
    CHECK(normalizeWindowsPath("C://Program Files///DotIsle\\\\LyricIsland.exe\\") ==
          "c:\\program files\\dotisle\\lyricisland.exe");
    {
        std::string withNull = "\"C:\\DotIsle\\LyricIsland.exe\" --startup";
        withNull[10] = '\0';
        (void)extractExecutableFromRunCommand(withNull);
        (void)normalizeWindowsPath(withNull);
    }

    // 2. 确定性 Fuzz：500 轮注册表命令与 StartupApproved 二进制缓冲区变异
    DeterministicRng rng(0x4155544F535441ULL);
    const std::string seedCmd = "\"C:\\Program Files\\DotIsle\\LyricIsland.exe\" --startup";
    const std::string expectedExe = "C:\\Program Files\\DotIsle\\LyricIsland.exe";
    for (int i = 0; i < 500; ++i) {
        AutoStartRegistrySnapshot snap{};
        snap.hasRunValue = (rng.nextByte() & 1u) != 0;
        snap.runCommand = (i % 2 == 0) ? rng.mutate(seedCmd, 64) : rng.randomBytes(160);
        snap.hasStartupApproved = (rng.nextByte() & 1u) != 0;
        const size_t approvedLen = rng.nextRange(24);
        snap.startupApprovedBytes.resize(approvedLen);
        for (size_t b = 0; b < approvedLen; ++b) {
            snap.startupApprovedBytes[b] = rng.nextByte();
        }

        const std::string extracted = extractExecutableFromRunCommand(snap.runCommand);
        const std::string norm = normalizeWindowsPath(extracted);
        (void)norm;
        const auto rec = reconcileAutoStartState(
            (i % 2) == 0,
            snap,
            expectedExe,
            (i % 3) == 0);
        if (!snap.hasRunValue) {
            CHECK(!rec.effectiveEnabled);
        }
        if ((i % 3) == 0) {
            CHECK(!rec.shouldPersistConfig);
        }
    }

    std::printf("[PASS] testAutoStartSyncFuzz\n");
}

void testConfigBackupDataFilesFuzz() {
    using namespace island::backup;

    // 1. 构造含非法 dataFiles 的确定性对抗备份载荷（非对象、路径穿越、非白名单、标量值类型混淆、篡改校验和）
    const JsonValue baseSettings = defaultSettingsObject();
    const std::string baseChecksum = computePayloadChecksum(baseSettings, std::nullopt, std::nullopt, std::nullopt);
    const std::string validBaseJson =
        "{\"schemaVersion\":1,\"appVersion\":\"6.0.0\",\"exportedAt\":\"2026-05-01T00:00:00Z\","
        "\"checksum\":\"" + baseChecksum + "\",\"settings\":" + serializeCanonicalJson(baseSettings) + "}";
    {
        BackupBundle b{};
        BackupError e{};
        CHECK(validateBackupBytes(validBaseJson, b, e) && e.ok());
    }

    // 构造合法 dataFiles 基准
    JsonValue::Object validDf;
    validDf["todos.json"] = JsonValue::Array{};
    const JsonValue validDfVal(validDf);
    const std::string validDfChecksum =
        computePayloadChecksum(baseSettings, std::nullopt, std::nullopt, validDfVal);
    const std::string validDfJson =
        "{\"schemaVersion\":1,\"appVersion\":\"6.0.0\",\"exportedAt\":\"2026-05-01T00:00:00Z\","
        "\"checksum\":\"" + validDfChecksum + "\",\"settings\":" + serializeCanonicalJson(baseSettings) +
        ",\"dataFiles\":{\"todos.json\":[]}}";
    {
        BackupBundle b{};
        BackupError e{};
        CHECK(validateBackupBytes(validDfJson, b, e) && e.ok());
    }

    // 恶意 dataFiles 载荷必须全部被 validateBackupBytes 拒绝
    const std::vector<std::string> hostileDataFilesFragments = {
        "\"dataFiles\":[]",
        "\"dataFiles\":\"todos.json\"",
        "\"dataFiles\":123",
        "\"dataFiles\":{\"../settings.json\":{}}",
        "\"dataFiles\":{\"..\\\\a.json\":{}}",
        "\"dataFiles\":{\"C:/Windows/win.ini\":{}}",
        "\"dataFiles\":{\"/etc/passwd\":{}}",
        "\"dataFiles\":{\"secrets.dpapi\":{}}",
        "\"dataFiles\":{\"evil.json\":{}}",
        "\"dataFiles\":{\"todos.json\":\"not-object-or-array\"}",
        "\"dataFiles\":{\"todos.json\":42}",
        "\"dataFiles\":{\"todos.json\":true}",
    };
    for (const auto& frag : hostileDataFilesFragments) {
        const std::string payload =
            "{\"schemaVersion\":1,\"appVersion\":\"6.0.0\",\"exportedAt\":\"2026-05-01T00:00:00Z\","
            "\"checksum\":\"" + validDfChecksum + "\",\"settings\":" + serializeCanonicalJson(baseSettings) +
            "," + frag + "}";
        BackupBundle b{};
        BackupError e{};
        CHECK(!validateBackupBytes(payload, b, e));
    }

    // 篡改合法 dataFiles 备份的校验和必须拒绝
    {
        std::string tampered = validDfJson;
        const size_t pos = tampered.find(validDfChecksum);
        CHECK(pos != std::string::npos);
        tampered[pos] = (tampered[pos] == 'a') ? 'b' : 'a';
        BackupBundle b{};
        BackupError e{};
        CHECK(!validateBackupBytes(tampered, b, e));
    }

    // 2. 确定性 Fuzz：300 轮针对带 dataFiles 备份载荷的随机变异
    DeterministicRng rng(0x4441544146494CULL);
    for (int i = 0; i < 300; ++i) {
        const std::string mutated = (i % 2 == 0) ? rng.mutate(validDfJson, 64) : rng.randomBytes(512);
        BackupBundle b{};
        BackupError e{};
        const bool ok = validateBackupBytes(mutated, b, e);
        if (ok) {
            CHECK(e.ok());
            if (b.dataFiles && b.dataFiles->isObject()) {
                for (const auto& [k, v] : b.dataFiles->asObject()) {
                    CHECK(isAllowedSubsystemDataFile(k));
                    CHECK(v.isObject() || v.isArray());
                }
            }
        }
    }

    std::printf("[PASS] testConfigBackupDataFilesFuzz\n");
}

void testClipboardHistoryParserFuzz() {
    using namespace island::clipboard_core;

    // 1. 超大文本与畸形 UTF-16（高代理项截断边界、孤立低代理项、反转代理对、内嵌 NUL 与控制字符）
    {
        // 300 KiB 超大文本截断时必须保持有界且不撕裂末尾高代理项
        std::u16string huge(150'000, u'A');
        huge[4095] = static_cast<char16_t>(0xD83Du);
        huge[4096] = static_cast<char16_t>(0xDE00u);
        bool truncated = false;
        const auto safe = truncateUtf16Safe(huge, 4096, &truncated);
        CHECK(truncated);
        CHECK(safe.size() == 4095);
        CHECK(!safe.empty() && !isUtf16HighSurrogate(static_cast<uint32_t>(safe.back())));

        // 孤立高代理项、孤立低代理项、反转代理对、控制字符
        std::wstring weirdWide;
        weirdWide.push_back(static_cast<wchar_t>(0xD83D));
        weirdWide.push_back(L'\0');
        weirdWide.push_back(static_cast<wchar_t>(0xDC00));
        weirdWide.push_back(static_cast<wchar_t>(0x001F));
        weirdWide.push_back(static_cast<wchar_t>(0xD83D));
        bool wTrunc = false;
        const auto wSafe = truncateUtf16Safe(weirdWide, 1, &wTrunc);
        CHECK(wTrunc && wSafe.empty());
        const auto wZero = truncateUtf16Safe(weirdWide, 0, &wTrunc);
        CHECK(wTrunc && wZero.empty());
    }

    // 2. 损坏图片元数据（CF_DIB / CF_DIBV5 畸形头、INT32_MIN 高度、超大宽高、溢出步幅、坏 BMP 头）
    {
        // 构造合法 2x2 32bpp DIB 并验证 BMP 封装/解包往返
        std::vector<uint8_t> validDib(40u + 2u * 2u * 4u, 0u);
        writeLe32(validDib.data() + 0, 40u);
        writeLe32(validDib.data() + 4, 2u);
        writeLe32(validDib.data() + 8, 2u);
        writeLe16(validDib.data() + 12, 1u);
        writeLe16(validDib.data() + 14, 32u);
        writeLe32(validDib.data() + 16, 0u);
        std::vector<uint8_t> bmpOut;
        DibInfo dibInfo{};
        CHECK(buildBmpFromDib(validDib.data(), validDib.size(), bmpOut, &dibInfo));
        CHECK(dibInfo.valid && dibInfo.width == 2u && dibInfo.height == 2u);
        std::vector<uint8_t> extractedDib;
        CHECK(extractDibFromBmp(bmpOut.data(), bmpOut.size(), extractedDib));
        CHECK(extractedDib == validDib);

        // 恶意 DIB 边界：INT32_MIN 高度、超大尺寸、非法 bpp、截断像素、超配额
        auto makeBadDib = [&](uint32_t biSize, uint32_t w, uint32_t h, uint16_t planes, uint16_t bpp, uint32_t comp) {
            std::vector<uint8_t> buf(48u, 0u);
            writeLe32(buf.data() + 0, biSize);
            writeLe32(buf.data() + 4, w);
            writeLe32(buf.data() + 8, h);
            writeLe16(buf.data() + 12, planes);
            writeLe16(buf.data() + 14, bpp);
            writeLe32(buf.data() + 16, comp);
            return buf;
        };
        const auto badHeightMin = makeBadDib(40u, 4u, 0x80000000u, 1u, 32u, 0u);
        CHECK(!parseDibBuffer(badHeightMin.data(), badHeightMin.size()).valid);
        const auto badHugeDim = makeBadDib(40u, 20000u, 20000u, 1u, 32u, 0u);
        CHECK(!parseDibBuffer(badHugeDim.data(), badHugeDim.size()).valid);
        const auto badBpp = makeBadDib(40u, 4u, 4u, 1u, 23u, 0u);
        CHECK(!parseDibBuffer(badBpp.data(), badBpp.size()).valid);
        const auto badComp = makeBadDib(40u, 4u, 4u, 1u, 32u, 99u);
        CHECK(!parseDibBuffer(badComp.data(), badComp.size()).valid);
        const auto badHdrSize = makeBadDib(500u, 4u, 4u, 1u, 32u, 0u);
        CHECK(!parseDibBuffer(badHdrSize.data(), badHdrSize.size()).valid);
        CHECK(!parseDibBuffer(validDib.data(), 12u).valid);
        CHECK(!extractDibFromBmp(validDib.data(), validDib.size(), extractedDib));
    }

    // 3. 剪贴板图片路径穿越、保留设备名、控制字符与非法前缀拦截
    {
        CHECK(sanitizeClipboardImagePath("clipboard_images/img_01.bmp") == "clipboard_images/img_01.bmp");
        CHECK(sanitizeClipboardImagePath("clipboard_images\\img_02.png") == "clipboard_images/img_02.png");
        CHECK(sanitizeClipboardImagePath("../secrets.dpapi").empty());
        CHECK(sanitizeClipboardImagePath("clipboard_images/../evil.bmp").empty());
        CHECK(sanitizeClipboardImagePath("clipboard_images/sub/a.bmp").empty());
        CHECK(sanitizeClipboardImagePath("C:/Windows/win.ini").empty());
        CHECK(sanitizeClipboardImagePath("\\\\server\\share\\a.bmp").empty());
        CHECK(sanitizeClipboardImagePath("clipboard_images/CON.bmp").empty());
        CHECK(sanitizeClipboardImagePath("clipboard_images/COM1.png").empty());
        CHECK(sanitizeClipboardImagePath("clipboard_images/bad\x01.bmp").empty());
        CHECK(sanitizeClipboardImagePathWide(L"clipboard_images/NUL.bmp").empty());
        CHECK(sanitizeClipboardImagePathWide(L"clipboard_images/ok_123.bmp") == L"clipboard_images/ok_123.bmp");
    }

    // 4. 截断/畸形剪贴板历史 JSON、控制字符文件列表与确定性 Fuzz（400 轮）
    {
        const std::string validHistoryJson =
            R"([{"id":"clip-1","kind":"text","text":"hello 世界","sourceApp":"notepad.exe","pinned":false,"copiedAt":1767225600},)"
            R"({"id":"clip-2","kind":"image","imagePath":"clipboard_images/a.bmp","imageHash":"0123456789abcdef","imageWidth":16,"imageHeight":16,"byteLength":1024},)"
            R"({"id":"clip-3","kind":"files","files":["C:\\temp\\a.txt","C:\\temp\\b.png"]}])";
        island::backup::JsonValue parsed;
        CHECK(island::backup::parseJsonStrict(validHistoryJson, parsed, nullptr) && parsed.isArray());

        // 截断历史 JSON 必须被安全拒绝
        for (size_t cut = 1; cut < 32 && cut < validHistoryJson.size(); ++cut) {
            island::backup::JsonValue trunc;
            CHECK(!island::backup::parseJsonStrict(validHistoryJson.substr(0, cut), trunc, nullptr));
        }

        // 含控制字符、超长路径与重复条目的文件列表必须被清洗去重
        const std::vector<std::string> hostileFiles = {
            "  C:\\Docs\\report.pdf  ",
            "c:\\docs\\report.pdf",
            std::string("bad\x07path.txt"),
            std::string(40000, 'x'),
            "",
        };
        const auto cleaned = sanitizeFileList(hostileFiles);
        CHECK(cleaned.size() == 1u && cleaned[0] == "C:\\Docs\\report.pdf");
        CHECK(isProcessBlacklisted("C:\\Program Files\\KeePassXC\\KeePassXC.exe", {}));
        CHECK(!isProcessBlacklisted("bad\x01proc.exe", {}));

        DeterministicRng rng(0xC11B0A2DULL);
        for (int i = 0; i < 400; ++i) {
            const std::string rawBytes = (i % 3 == 0) ? rng.mutate(validHistoryJson, 64) : rng.randomBytes(256);
            (void)parseClipboardKind(rawBytes);
            (void)normalizeProcessName(rawBytes);
            (void)sanitizeClipboardImagePath(rawBytes);
            (void)parseDibBuffer(reinterpret_cast<const uint8_t*>(rawBytes.data()), rawBytes.size());
            std::vector<uint8_t> tmpOut;
            (void)extractDibFromBmp(reinterpret_cast<const uint8_t*>(rawBytes.data()), rawBytes.size(), tmpOut);

            const std::wstring wRaw = makeRandomWide(rng, 128);
            bool wTrunc = false;
            const auto tWide = truncateUtf16Safe(wRaw, rng.nextRange(64), &wTrunc);
            CHECK(tWide.size() <= wRaw.size());
            (void)sanitizeClipboardImagePathWide(wRaw);

            island::backup::JsonValue histVal;
            if (island::backup::parseJsonStrict(rawBytes, histVal, nullptr) && histVal.isArray()) {
                for (const auto& item : histVal.asArray()) {
                    if (!item.isObject()) continue;
                    const auto& obj = item.asObject();
                    SearchableEntry entry{};
                    if (auto it = obj.find("kind"); it != obj.end() && it->second.isString()) {
                        if (auto k = parseClipboardKind(it->second.asString())) {
                            entry.kind = std::string(kindToString(*k));
                        }
                    }
                    if (auto it = obj.find("text"); it != obj.end() && it->second.isString()) {
                        entry.text = it->second.asString();
                    }
                    if (auto it = obj.find("imagePath"); it != obj.end() && it->second.isString()) {
                        const auto safePath = sanitizeClipboardImagePath(it->second.asString());
                        CHECK(safePath.empty() || isValidClipboardImagePath(safePath));
                    }
                    (void)matchesSearchQuery(entry, SearchQuery{.keyword = "hello", .kind = "all"});
                }
            }
        }
    }

    std::printf("[PASS] testClipboardHistoryParserFuzz\n");
}

void testNeteaseCdpAndLyricsParserFuzz() {
    using namespace island::netease_cdp_core;
    using namespace island::lyrics_parse;

    // 1. CDP WebSocket 路径校验边界（端口不匹配、外域 SSRF、路径穿越、超长 ID、非法字符）
    {
        std::string outPath;
        CHECK(validNeteaseWebSocketPath("ws://127.0.0.1:9223/devtools/page/ABC-123-def", 9223, outPath));
        CHECK(outPath == "/devtools/page/ABC-123-def");
        CHECK(!validNeteaseWebSocketPath("ws://127.0.0.1:9224/devtools/page/ABC", 9223, outPath));
        CHECK(!validNeteaseWebSocketPath("ws://[::1]:9223/devtools/page/ABC", 9223, outPath));
        CHECK(!validNeteaseWebSocketPath("ws://evil.com:9223/devtools/page/ABC", 9223, outPath));
        CHECK(!validNeteaseWebSocketPath("ws://127.0.0.1:9223/devtools/page/../../etc", 9223, outPath));
        CHECK(!validNeteaseWebSocketPath("ws://127.0.0.1:9223/devtools/page/", 9223, outPath));
        CHECK(!validNeteaseWebSocketPath("ws://127.0.0.1:9223/devtools/page/" + std::string(200, 'a'), 9223, outPath));
        CHECK(validNeteaseSongId(L"186016"));
        CHECK(!validNeteaseSongId(L""));
        CHECK(!validNeteaseSongId(L"186016abc"));
        CHECK(!validNeteaseSongId(std::wstring(40, L'1')));
    }

    // 2. CDP WebSocket 响应帧与 Timeline JSON 边界（残缺帧、异常封面 URL、非法转义、超界时长）
    {
        const std::string validWsFrame =
            R"({"id":1,"result":{"result":{"type":"object","value":{"songId":"186016","title":"晴天","artist":"周杰伦","album":"叶惠美","coverUrl":"http://p2.music.126.net/abc.jpg","position":42.5,"duration":269.0,"hasTimeline":true,"playing":true,"controlReady":true}}}})";
        const auto extracted = extractCdpEvaluateValueJson(validWsFrame, 1);
        CHECK(extracted.has_value());
        if (extracted) {
            const auto tl = island::parseNeteaseCdpTimelineJson(*extracted, 1000);
            CHECK(tl.has_value());
            CHECK(tl->songId == L"186016");
            CHECK(tl->coverUrl == L"https://p2.music.126.net/abc.jpg");
        }

        // 拒绝错误帧、exceptionDetails、不匹配 id、超大帧与截断帧
        CHECK(!extractCdpEvaluateValueJson(R"({"id":1,"error":{"code":-32000,"message":"fail"}})", 1).has_value());
        CHECK(!extractCdpEvaluateValueJson(R"({"id":1,"result":{"exceptionDetails":{"text":"boom"},"result":{"value":{}}}})", 1).has_value());
        CHECK(!extractCdpEvaluateValueJson(R"({"id":2,"result":{"result":{"value":{}}}})", 1).has_value());
        CHECK(!extractCdpEvaluateValueJson(std::string(kMaxCdpFrameBytes + 16, '{'), 1).has_value());
        CHECK(!extractCdpEvaluateValueJson(validWsFrame.substr(0, 48), 1).has_value());

        // 异常封面 URL 与非法转义边界
        CHECK(island::isTrustedNeteaseCoverUrl(L"https://p1.music.126.net/cover.jpg"));
        CHECK(!island::isTrustedNeteaseCoverUrl(L"https://music.126.net.evil.com/a.jpg"));
        CHECK(!island::isTrustedNeteaseCoverUrl(L"javascript:alert(1)"));
        CHECK(!island::isTrustedNeteaseCoverUrl(L"https://user@p1.music.126.net/a.jpg"));
        CHECK(!island::isTrustedNeteaseCoverUrl(L"https://p1.music.126.net:99999/a.jpg"));
        CHECK(!island::normalizeTrustedNeteaseCoverUrl(L"https://p1.music.126.net:8443/a.jpg").has_value());
        CHECK(!island::normalizeTrustedNeteaseCoverUrl(L"http://127.0.0.1/a.jpg").has_value());

        // 非法 \u 转义与孤立代理对不得崩溃
        CHECK(!island::parseNeteaseCdpTimelineJson(R"({"songId":"123","title":"\uZZZZ","playing":true})", 1).has_value());
        const auto badSurrogate = island::parseNeteaseCdpTimelineJson(
            "{\"songId\":\"123\",\"title\":\"\\ud83d\",\"playing\":true,\"coverUrl\":\"https://p1.music.126.net/x.jpg\"}", 1);
        (void)badSurrogate;
    }

    // 3. 网易云 YRC / LRC 残缺歌词时间戳与非法转义边界
    {
        const std::string brokenYrc =
            "[1000,500](1000,200,0)晴(1200,300,0)天\n"
            "[bad,time](abc,def,0)broken\n"
            "[99999999999999999999,10](-5,-10,0)overflow\n"
            "[2000,](2000,100\n"
            "{\"t\":0,\"c\":[{\"tx\":\"作词：\\uZZZZ\"}]}\n";
        const auto yrcLines = parseWordLines(brokenYrc, "Yrc");
        CHECK(yrcLines.size() <= kMaxOutputLines);
        for (const auto& ln : yrcLines) {
            CHECK(isValidUtf8(ln.text));
        }
    }

    // 4. 确定性 Fuzz（400 轮随机/变异 CDP WebSocket 帧、Timeline JSON、封面 URL 与网易云 YRC/LRC 歌词）
    {
        DeterministicRng rng(0x7E7EA5E1ULL);
        const std::string seedFrame =
            R"({"id":1,"result":{"result":{"value":{"songId":"186016","title":"晴天\n","artist":"周杰伦","coverUrl":"https://p1.music.126.net/a.jpg","position":12.5,"duration":240.0,"hasTimeline":true,"playing":true,"controlReady":true}}}})";
        const std::string seedYrc = "[1000,500](1000,200,0)山海(1200,300,0)之间\n[2000,400](2000,200,0)晚霞";

        for (int i = 0; i < 400; ++i) {
            const std::string wsMut = (i % 2 == 0) ? rng.mutate(seedFrame, 64) : rng.randomBytes(320);
            std::string wsPath;
            (void)validNeteaseWebSocketPath(wsMut, 9223, wsPath);
            if (auto valJson = extractCdpEvaluateValueJson(wsMut, 1)) {
                (void)island::parseNeteaseCdpTimelineJson(*valJson, static_cast<uint64_t>(i));
            }
            (void)island::parseNeteaseCdpTimelineJson(wsMut, static_cast<uint64_t>(i));

            const std::wstring wMut = makeRandomWide(rng, 96);
            (void)validNeteaseSongId(wMut);
            (void)island::isTrustedNeteaseCoverUrl(wMut);
            (void)island::normalizeTrustedNeteaseCoverUrl(wMut);
            (void)island::parseDesktopWindowTitle(island::DesktopPlayerKind::netease, wMut);

            const std::string yrcMut = (i % 2 == 0) ? rng.mutate(seedYrc, 64) : rng.randomBytes(256);
            const auto yrcOut = parseWordLines(yrcMut, "Yrc");
            CHECK(yrcOut.size() <= kMaxOutputLines);
            for (const auto& ln : yrcOut) {
                CHECK(isValidUtf8(ln.text));
            }
            const auto lrcOut = parseLrcLines(yrcMut);
            CHECK(lrcOut.size() <= kMaxOutputLines);
            for (const auto& ln : lrcOut) {
                CHECK(isValidUtf8(ln.text));
            }
        }
    }

    std::printf("[PASS] testNeteaseCdpAndLyricsParserFuzz\n");
}

void testDeclarativeWidgetCoreFuzz() {
    using namespace island::declarative_widget;

    DeterministicRng rng(0xD3C1A2A71E0603ULL);
    const std::string seedSpec = R"json({
        "schemaVersion": 1,
        "id": "fuzz-water",
        "name": "模糊测试打卡",
        "supportedSizes": ["2x2", "4x2"],
        "permissions": {"allowedHosts": ["api.github.com"], "allowSystemMetrics": true},
        "settings": [{"key": "goal", "type": "number", "default": 8, "min": 1, "max": 20}],
        "initialState": {"cups": 2, "done": false},
        "actions": {
            "inc": {"op": "increment", "key": "cups", "step": 1, "min": 0, "max": 20},
            "tog": {"op": "toggle", "key": "done"},
            "rst": {"op": "resetDaily", "key": "cups"}
        },
        "layouts": {
            "2x2": {
                "type": "column",
                "children": [
                    {"type": "ring", "value": "ratio(state.cups, settings.goal)", "label": "{{state.cups}}/{{settings.goal}}"},
                    {"type": "button", "text": "+1", "action": "inc"}
                ]
            }
        }
    })json";

    EvalContext ctx{};
    ctx.state["cups"] = 2.0;
    ctx.settings["goal"] = 8.0;
    ctx.cpuPct = 35.f;
    ctx.memPct = 52.f;
    ctx.hourText = "10";
    ctx.minuteText = "45";
    ctx.dateKey = "2026-12-30";

    // 450 轮种子变异 + 随机字节输入，覆盖全部核心公开接口
    for (int round = 0; round < 450; ++round) {
        std::string payload;
        if (round % 3 == 0) {
            payload = seedSpec;
            const int edits = 1 + static_cast<int>(rng.nextU64() % 12u);
            for (int e = 0; e < edits && !payload.empty(); ++e) {
                const std::size_t idx = static_cast<std::size_t>(rng.nextU64() % payload.size());
                const unsigned op = static_cast<unsigned>(rng.nextU64() % 4u);
                if (op == 0) {
                    payload[idx] = static_cast<char>(rng.nextU64() & 0xFFu);
                } else if (op == 1) {
                    payload.erase(idx, 1);
                } else if (op == 2 && payload.size() < 8192u) {
                    payload.insert(idx, 1, static_cast<char>(rng.nextU64() & 0xFFu));
                } else {
                    const std::size_t len = std::min<std::size_t>(payload.size() - idx, 16u);
                    payload.resize(idx + len);
                }
            }
        } else if (round % 3 == 1) {
            const std::size_t len = static_cast<std::size_t>(rng.nextU64() % 512u);
            payload.resize(len);
            for (std::size_t i = 0; i < len; ++i) {
                payload[i] = static_cast<char>(rng.nextU64() & 0xFFu);
            }
        } else {
            // 构造深嵌套表达式或主机名变异输入
            payload = R"json({"schemaVersion":1,"id":"f-)json" + std::to_string(round) +
                      R"json(","name":"n","layout":{"type":"ring","value":")json" +
                      std::string(static_cast<std::size_t>(rng.nextU64() % 64u), '(') +
                      R"json(add(min(1,2),3))"}})json";
        }

        const auto parsed = parseAndValidateSpec(payload);
        if (parsed.ok) {
            (void)selectLayoutForSize(parsed.spec, (round % 2 == 0) ? "small" : "medium");
            auto st = parsed.spec.initialState;
            (void)applyDeclarativeAction(parsed.spec, "inc", st, "2026-12-30");
            (void)applyDeclarativeAction(parsed.spec, "tog", st, "2026-12-30");
            (void)applyDeclarativeAction(parsed.spec, "rst", st, "2026-12-31");
            const std::string encoded = serializeStateJson(st);
            std::map<std::string, ScalarValue> merged;
            CHECK(mergeStateJson(encoded, merged));
        }

        (void)resolveTemplateText(payload, ctx);
        const double numVal = resolveNumericValue(payload, ctx, 0.0);
        CHECK(std::isfinite(numVal));
        (void)detail::isSafeAllowedHost(payload.substr(0, std::min<std::size_t>(payload.size(), 160u)));
        std::map<std::string, ScalarValue> stateBuf;
        (void)mergeStateJson(payload, stateBuf);
    }

    std::printf("[PASS] testDeclarativeWidgetCoreFuzz\n");
}

} // namespace

int main() {
    testCodecDecompressionAndDecryptionFuzz();
    testTtmlAndLrcParsersFuzz();
    testIcsCalendarParserFuzz();
    testAiQuotaResponseParserFuzz();
    testUpdaterManifestParserFuzz();
    testStrictJsonAndUtf8BoundariesFuzz();
    testPipeFramingFuzz();
    testAiSessionJsonlTailFuzz();
    testNotificationTextFuzz();
    testWeChat4LogicFuzz();
    testAiSessionHttpSecurityFuzz();
    testQuickReminderParserFuzz();
    testAutoStartSyncFuzz();
    testConfigBackupDataFilesFuzz();
    testClipboardHistoryParserFuzz();
    testNeteaseCdpAndLyricsParserFuzz();
    testDeclarativeWidgetCoreFuzz();

    std::printf("untrusted_parsers_fuzz_test: passed=%d failed=%d\n", gPassed, gFailed);
    return gFailed == 0 ? 0 : 1;
}
