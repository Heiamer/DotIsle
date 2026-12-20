#include "online_lyrics_codec.h"

#include <array>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <string>
#include <string_view>
#include <vector>

namespace {

int g_failures = 0;

void checkImpl(bool cond, const char* expr, int line) {
    if (!cond) {
        std::fprintf(stderr, "[FAIL] online_lyrics_codec_test.cpp:%d: %s\n", line, expr);
        ++g_failures;
    }
}

#define CHECK(expr) checkImpl(static_cast<bool>(expr), #expr, __LINE__)

// Build a minimal valid RFC1950 zlib stream containing a single stored (BTYPE=0) deflate block.
std::vector<uint8_t> makeZlibStored(std::string_view payload) {
    std::vector<uint8_t> out;
    out.push_back(0x78u);
    out.push_back(0x9Cu);
    out.push_back(0x01u); // BFINAL=1, BTYPE=00 (stored)
    const uint16_t len = static_cast<uint16_t>(payload.size());
    const uint16_t nlen = static_cast<uint16_t>(~len);
    out.push_back(static_cast<uint8_t>(len & 0xFFu));
    out.push_back(static_cast<uint8_t>((len >> 8) & 0xFFu));
    out.push_back(static_cast<uint8_t>(nlen & 0xFFu));
    out.push_back(static_cast<uint8_t>((nlen >> 8) & 0xFFu));
    out.insert(out.end(), payload.begin(), payload.end());
    // 4-byte Adler-32 trailer (ignored by inflate, but ensures >= 6 bytes)
    out.push_back(0x00u);
    out.push_back(0x00u);
    out.push_back(0x00u);
    out.push_back(0x01u);
    return out;
}

std::string makeKrcRaw(std::string_view plainKrc) {
    static constexpr uint8_t kKey[16] = {64, 71, 97, 119, 94, 50, 116, 71, 81, 54, 49, 45, 206, 210, 110, 105};
    const auto zlibBytes = makeZlibStored(plainKrc);
    std::string raw = "krc1";
    raw.reserve(4u + zlibBytes.size());
    for (size_t i = 0; i < zlibBytes.size(); ++i) {
        raw.push_back(static_cast<char>(zlibBytes[i] ^ kKey[i % 16u]));
    }
    return raw;
}

std::string makeQrcHex(std::string_view plainQrc) {
    static constexpr unsigned char kQrcKey[24] = {'!', '@', '#', ')', '(', '*', '$', '%', '1', '2', '3', 'Z',
                                                  'X', 'C', '!', '@', '!', '@', '#', ')', '(', 'N', 'H', 'L'};
    auto zlibBytes = makeZlibStored(plainQrc);
    while ((zlibBytes.size() % 8u) != 0u)
        zlibBytes.push_back(0u);
    unsigned char schedule[3][16][6]{};
    three_des_key_setup(kQrcKey, schedule, 0 /* DES_ENCRYPT */);
    std::vector<uint8_t> cipher(zlibBytes.size(), 0u);
    for (size_t i = 0; i < zlibBytes.size(); i += 8u) {
        three_des_crypt(zlibBytes.data() + i, cipher.data() + i, schedule);
    }
    static constexpr char kHex[] = "0123456789ABCDEF";
    std::string hex;
    hex.reserve(cipher.size() * 2u);
    for (uint8_t b : cipher) {
        hex.push_back(kHex[(b >> 4) & 0x0Fu]);
        hex.push_back(kHex[b & 0x0Fu]);
    }
    return hex;
}

std::string base64Encode(std::string_view data) {
    static constexpr char kTbl[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
    std::string out;
    out.reserve(((data.size() + 2u) / 3u) * 4u);
    size_t i = 0;
    while (i < data.size()) {
        const uint32_t a = static_cast<uint8_t>(data[i++]);
        const bool hasB = i < data.size();
        const uint32_t b = hasB ? static_cast<uint8_t>(data[i++]) : 0u;
        const bool hasC = i < data.size();
        const uint32_t c = hasC ? static_cast<uint8_t>(data[i++]) : 0u;
        const uint32_t triple = (a << 16) | (b << 8) | c;
        out.push_back(kTbl[(triple >> 18) & 0x3Fu]);
        out.push_back(kTbl[(triple >> 12) & 0x3Fu]);
        out.push_back(hasB ? kTbl[(triple >> 6) & 0x3Fu] : '=');
        out.push_back(hasC ? kTbl[triple & 0x3Fu] : '=');
    }
    return out;
}

void testBitReaderAndHuffTable() {
    using namespace island::lyrics_codec;
    const uint8_t bytes[2] = {0xB5u, 0x2Au};
    BitReader br{bytes, sizeof(bytes), 0, 0, 0};
    CHECK(br.read(0) == 0u);
    CHECK(br.read(4) == 0x05u);
    CHECK(br.read(4) == 0x0Bu);
    CHECK(br.read(8) == 0x2Au);
    CHECK(br.read(1) == 0xFFFFFFFFu);

    HuffTable tbl;
    const int validLengths[4] = {2, 2, 2, 2};
    CHECK(tbl.build(validLengths, 4));
    const uint8_t huffBytes[1] = {0x00u};
    BitReader hbr{huffBytes, sizeof(huffBytes), 0, 0, 0};
    CHECK(tbl.decode(hbr) == 0);

    // Oversubscribed Huffman tree must be rejected.
    const int badLengths[3] = {1, 1, 1};
    CHECK(!tbl.build(badLengths, 3));

    // Negative or > 15 bit lengths must be rejected.
    const int negLengths[2] = {-1, 1};
    CHECK(!tbl.build(negLengths, 2));
    const int bigLengths[2] = {16, 1};
    CHECK(!tbl.build(bigLengths, 2));
}

void testZlibInflateValidAndCorrupt() {
    using namespace island::lyrics_codec;
    const auto z = makeZlibStored("[00:01.00]Hello Inflate");
    const auto inflated = zlibInflate(z.data(), z.size());
    CHECK(inflated.has_value());
    CHECK(*inflated == "[00:01.00]Hello Inflate");

    // Truncated / bad header / bad NLEN / invalid BTYPE=3 must fail cleanly.
    CHECK(!zlibInflate(nullptr, 0).has_value());
    const uint8_t shortBuf[4] = {0x78u, 0x9Cu, 0x01u, 0x00u};
    CHECK(!zlibInflate(shortBuf, sizeof(shortBuf)).has_value());
    const uint8_t badHeader[8] = {0x79u, 0x9Cu, 0x01u, 0x00u, 0x00u, 0xFFu, 0xFFu, 0x00u};
    CHECK(!zlibInflate(badHeader, sizeof(badHeader)).has_value());
    const uint8_t badNlen[10] = {0x78u, 0x9Cu, 0x01u, 0x02u, 0x00u, 0x00u, 0x00u, 0x41u, 0x42u, 0x00u};
    CHECK(!zlibInflate(badNlen, sizeof(badNlen)).has_value());
    const uint8_t badBtype[8] = {0x78u, 0x9Cu, 0x07u, 0x00u, 0x00u, 0x00u, 0x00u, 0x00u};
    CHECK(!zlibInflate(badBtype, sizeof(badBtype)).has_value());
}

void testDecryptKrcAndQrc() {
    using namespace island::lyrics_codec;
    const std::string plainKrc = "[1000,2000]<0,500,0>Hello<500,500,0>World\n";
    const std::string rawKrc = makeKrcRaw(plainKrc);

    const auto decRaw = decryptKrc(rawKrc);
    CHECK(decRaw.has_value());
    CHECK(*decRaw == plainKrc);

    // Base64-wrapped KRC must also decrypt.
    const auto decB64 = decryptKrc(base64Encode(rawKrc));
    CHECK(decB64.has_value());
    CHECK(*decB64 == plainKrc);

    // Plaintext bracketed KRC passes through directly.
    const auto decPlain = decryptKrc("  [0,1000]<0,500,0>Hi");
    CHECK(decPlain.has_value());
    CHECK(*decPlain == "[0,1000]<0,500,0>Hi");

    // Corrupted KRC inputs must return nullopt.
    CHECK(!decryptKrc("").has_value());
    CHECK(!decryptKrc("krc1").has_value());
    CHECK(!decryptKrc("krc1\x01\x02\x03\x04\x05").has_value());
    CHECK(!decryptKrc("!!!not-base64!!!").has_value());

    // QRC 3DES + zlib round-trip via third_party/qq-lyric-codec/des.c.
    const std::string plainQrc = "<Lyric_1 LyricContent=\"[1000,1500]Hi(1000,500)There(1500,1000)\"/>";
    const std::string qrcHex = makeQrcHex(plainQrc);
    const auto decQrc = decryptQrc(qrcHex);
    CHECK(decQrc.has_value());
    CHECK(*decQrc == plainQrc);

    // Invalid QRC hex inputs.
    CHECK(!decryptQrc("").has_value());
    CHECK(!decryptQrc("ABC").has_value());
    CHECK(!decryptQrc("ZZZZZZZZZZZZZZZZ").has_value());
    CHECK(!decryptQrc("00112233445566778899AABBCCDDEEFF").has_value());
}

void testLrcAndWordLineParsers() {
    using namespace island::lyrics_codec;

    const std::string lrc = "\xEF\xBB\xBF[ti:Song]\n[00:10.50][00:20.00]Chorus\n[00:05.00]Verse 1\n[bad]ignored\n";
    const auto lrcLines = parseLrcLines(lrc);
    CHECK(lrcLines.size() == 3u);
    CHECK(lrcLines[0].at == 5000u && lrcLines[0].text == "Verse 1" && lrcLines[0].until == 10500u);
    CHECK(lrcLines[1].at == 10500u && lrcLines[1].text == "Chorus" && lrcLines[1].until == 20000u);
    CHECK(lrcLines[2].at == 20000u && lrcLines[2].text == "Chorus" && lrcLines[2].until == 26000u);

    // QRC XML unwrapping + word spans.
    const std::string qrcXml = "<Lyric_1 LyricContent=\"[1000,1200]Hello(1000,400) &amp; World(1400,800)\"/>";
    const auto qrcLines = parseWordLines(qrcXml, "Qrc");
    CHECK(qrcLines.size() == 1u);
    CHECK(qrcLines[0].at == 1000u);
    CHECK(qrcLines[0].text == "Hello & World");
    CHECK(qrcLines[0].words.size() == 2u);
    CHECK(qrcLines[0].words[0].at == 1000u && qrcLines[0].words[0].until == 1400u);
    CHECK(qrcLines[0].words[1].at == 1400u && qrcLines[0].words[1].until == 2200u);

    // KRC with embedded [language:base64] translation & romanization.
    const std::string langJson =
        R"({"content":[{"type":0,"lyricContent":[["ni","hao"]]},{"type":1,"lyricContent":[["Hello"]]}]})";
    const std::string krcText = "[language:" + base64Encode(langJson) + "]\n[2000,1000]<0,400,0>Ni<400,600,0>Hao\n";
    const auto krcLines = parseWordLines(krcText, "Krc");
    CHECK(krcLines.size() == 1u);
    CHECK(krcLines[0].text == "NiHao");
    CHECK(krcLines[0].romanization == "ni hao");
    CHECK(krcLines[0].translation == "Hello");

    // Full KRC binary -> enhanced LRC pipeline.
    const std::string enhanced = decodeKrcToEnhancedLrc(makeKrcRaw(krcText));
    CHECK(enhanced.find("[00:02.000]<00:02.000>Ni<00:02.400>Hao<00:03.000>") != std::string::npos);
    CHECK(enhanced.find("[00:02.000]Hello") != std::string::npos);
    CHECK(decodeKrcToEnhancedLrc("corrupt-krc-bytes").empty());
}

} // namespace

int main() {
    testBitReaderAndHuffTable();
    testZlibInflateValidAndCorrupt();
    testDecryptKrcAndQrc();
    testLrcAndWordLineParsers();
    if (g_failures != 0) {
        std::fprintf(stderr, "online_lyrics_codec_test: %d failure(s)\n", g_failures);
        return 1;
    }
    std::puts("online_lyrics_codec_test: PASS");
    return 0;
}
