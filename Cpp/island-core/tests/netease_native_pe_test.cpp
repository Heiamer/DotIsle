#include "netease_pe_parser.h"

#include <cstdint>
#include <cstdio>
#include <cstring>
#include <map>
#include <optional>
#include <string>
#include <vector>

namespace {

int g_failures = 0;

void checkImpl(bool cond, const char* expr, int line) {
    if (!cond) {
        std::fprintf(stderr, "[FAIL] netease_native_pe_test.cpp:%d: %s\n", line, expr);
        ++g_failures;
    }
}

#define CHECK(expr) checkImpl(static_cast<bool>(expr), #expr, __LINE__)

void writeU16(std::vector<uint8_t>& buf, size_t off, uint16_t v) {
    std::memcpy(buf.data() + off, &v, 2u);
}
void writeU32(std::vector<uint8_t>& buf, size_t off, uint32_t v) {
    std::memcpy(buf.data() + off, &v, 4u);
}
void writeU64(std::vector<uint8_t>& buf, size_t off, uint64_t v) {
    std::memcpy(buf.data() + off, &v, 8u);
}

class MockMemory final : public island::netease_pe::IMemoryReader {
public:
    void map(uint64_t addr, std::vector<uint8_t> bytes) { regions_[addr] = std::move(bytes); }

    std::optional<std::vector<uint8_t>> read(uint64_t addr, size_t len) const override {
        for (const auto& [base, data] : regions_) {
            if (addr >= base && addr - base <= data.size() && len <= data.size() - (addr - base)) {
                const size_t off = static_cast<size_t>(addr - base);
                return std::vector<uint8_t>(data.begin() + static_cast<std::ptrdiff_t>(off),
                                            data.begin() + static_cast<std::ptrdiff_t>(off + len));
            }
        }
        return std::nullopt;
    }

private:
    std::map<uint64_t, std::vector<uint8_t>> regions_;
};

std::vector<uint8_t> buildValidPe64(bool withPdata = true) {
    std::vector<uint8_t> buf(0x1000u, 0u);
    buf[0] = 'M';
    buf[1] = 'Z';
    const uint32_t pe = 0x80u;
    writeU32(buf, 0x3cu, pe);
    buf[pe] = 'P';
    buf[pe + 1u] = 'E';
    writeU16(buf, pe + 4u, 0x8664u); // AMD64
    writeU16(buf, pe + 6u, 2u);      // 2 sections: .text and .pdata
    writeU32(buf, pe + 8u, 0x65001234u);
    writeU16(buf, pe + 20u, 240u);   // OptionalHeader size
    writeU16(buf, pe + 24u, 0x20bu); // PE32+
    writeU64(buf, pe + 24u + 24u, 0x180000000ull);
    writeU32(buf, pe + 24u + 56u, 0x4000u); // SizeOfImage

    if (withPdata) {
        writeU32(buf, pe + 24u + 112u + 3u * 8u, 0x2000u); // Exception table RVA
        writeU32(buf, pe + 24u + 116u + 3u * 8u, 12u);     // 1 RUNTIME_FUNCTION entry
    }

    // Section 0: .text (RVA 0x1000, VSize 0x1000, Raw 0x400, RawSize 0x400, Exec|Read)
    const size_t s0 = pe + 24u + 240u;
    writeU32(buf, s0 + 8u, 0x1000u);
    writeU32(buf, s0 + 12u, 0x1000u);
    writeU32(buf, s0 + 16u, 0x400u);
    writeU32(buf, s0 + 20u, 0x400u);
    writeU32(buf, s0 + 36u, island::netease_pe::kSecExec | island::netease_pe::kSecRead);

    // Section 1: .pdata (RVA 0x2000, VSize 0x1000, Raw 0x800, RawSize 0x400, Read)
    const size_t s1 = s0 + 40u;
    writeU32(buf, s1 + 8u, 0x1000u);
    writeU32(buf, s1 + 12u, 0x2000u);
    writeU32(buf, s1 + 16u, 0x400u);
    writeU32(buf, s1 + 20u, 0x800u);
    writeU32(buf, s1 + 36u, island::netease_pe::kSecRead);

    if (withPdata) {
        // RUNTIME_FUNCTION: Begin=0x1010, End=0x1080
        writeU32(buf, 0x800u, 0x1010u);
        writeU32(buf, 0x804u, 0x1080u);
    }
    return buf;
}

void testPrimitiveReaders() {
    using namespace island::netease_pe;
    const uint8_t raw[8] = {0x34u, 0x12u, 0x78u, 0x56u, 0x9Au, 0xBCu, 0xDEu, 0xF0u};
    uint16_t u16 = 0;
    uint32_t u32 = 0;
    uint64_t u64 = 0;
    CHECK(readU16(raw, 0u, u16) && u16 == 0x1234u);
    CHECK(readU32(raw, 0u, u32) && u32 == 0x56781234u);
    CHECK(readU64(raw, 0u, u64) && u64 == 0xF0DEBC9A56781234ull);
    CHECK(!readU16(raw, 7u, u16));
    CHECK(!readU32(raw, 5u, u32));
    CHECK(!readU64(raw, 1u, u64));
    CHECK(!readU16(raw, SIZE_MAX, u16));
}

void testPeImageParseValidAndMalformed() {
    using namespace island::netease_pe;
    const auto validBuf = buildValidPe64(true);
    const auto img = PeImage::parse(validBuf);
    CHECK(img.has_value());
    CHECK(img->bits == 64u);
    CHECK(img->base == 0x180000000ull);
    CHECK(img->size == 0x4000u);
    CHECK(img->sections.size() == 2u);
    CHECK(img->functions.size() == 1u);
    CHECK(img->functions[0].first == 0x1010u && img->functions[0].second == 0x1080u);
    CHECK(img->executable(0x1010u, 0x40u));
    CHECK(!img->executable(0x2000u, 0x10u));
    CHECK(img->rvaOf(0x180001010ull) == 0x1010u);
    CHECK(!img->rvaOf(0x1000ull).has_value());

    // Invalid MZ signature.
    auto badMz = validBuf;
    badMz[0] = 'X';
    CHECK(!PeImage::parse(badMz).has_value());

    // Invalid PE signature.
    auto badPe = validBuf;
    badPe[0x80u] = 'N';
    CHECK(!PeImage::parse(badPe).has_value());

    // Out-of-bounds section raw offset.
    auto oobSec = validBuf;
    writeU32(oobSec, 0x80u + 24u + 240u + 20u, 0xFFFFFF00u);
    CHECK(!PeImage::parse(oobSec).has_value());

    // Overlapping virtual sections.
    auto overlap = validBuf;
    writeU32(overlap, 0x80u + 24u + 240u + 40u + 12u, 0x1800u);
    CHECK(!PeImage::parse(overlap).has_value());

    // Malformed .pdata entry pointing outside executable section.
    auto badPdata = validBuf;
    writeU32(badPdata, 0x800u, 0x2010u);
    writeU32(badPdata, 0x804u, 0x2020u);
    CHECK(!PeImage::parse(badPdata).has_value());

    // Truncated buffer.
    CHECK(!PeImage::parse(std::vector<uint8_t>{'M', 'Z'}).has_value());
}

void testParsePlayIdAndReadIdentity() {
    using namespace island::netease_pe;
    MockMemory mem;

    // 1. SSO std::string (cap < 16) playId "123456_play"
    std::vector<uint8_t> sso(32u, 0u);
    const std::string ssoText = "123456_play";
    std::memcpy(sso.data(), ssoText.data(), ssoText.size());
    writeU64(sso, 16u, ssoText.size());
    writeU64(sso, 24u, 15u);
    const auto id1 = parsePlayId(sso, 8u, mem);
    CHECK(id1.has_value() && *id1 == "123456");

    // 2. Heap-allocated std::string (cap >= 16) playId "987654321_0001_high"
    const uint64_t heapAddr = 0x200000ull;
    const std::string heapText = "987654321_0001_high";
    mem.map(heapAddr, std::vector<uint8_t>(heapText.begin(), heapText.end()));
    std::vector<uint8_t> heapStr(32u, 0u);
    writeU64(heapStr, 0u, heapAddr);
    writeU64(heapStr, 16u, heapText.size());
    writeU64(heapStr, 24u, 31u);
    const auto id2 = parsePlayId(heapStr, 8u, mem);
    CHECK(id2.has_value() && *id2 == "987654321");

    // 3. Invalid playId (non-digit prefix or huge length).
    std::vector<uint8_t> badStr(32u, 0u);
    std::memcpy(badStr.data(), "abc_123", 7u);
    writeU64(badStr, 16u, 7u);
    writeU64(badStr, 24u, 15u);
    CHECK(!parsePlayId(badStr, 8u, mem).has_value());

    // 4. readIdentity over MockMemory with valid AudioPlayer -> AudioPlayInfo RTTI vtables.
    const auto img = PeImage::parse(buildValidPe64(false));
    CHECK(img.has_value());
    const uint64_t modBase = 0x180000000ull;
    Layout lay{};
    lay.audio = 0x1100u;
    lay.info = 0x1200u;
    lay.secondary = 0x1280u;
    lay.secondaryOffset = 0x10u;
    lay.idFields = {0x40u};

    const uint64_t infoAddr = 0x300000ull;
    std::vector<uint8_t> infoObj(0x80u, 0u);
    writeU64(infoObj, 0u, modBase + lay.info);
    writeU64(infoObj, lay.secondaryOffset, modBase + lay.secondary);
    std::memcpy(infoObj.data() + 0x40u, sso.data(), sso.size());
    mem.map(infoAddr, infoObj);

    std::vector<uint8_t> audioObj(0x80u, 0u);
    writeU64(audioObj, 0u, modBase + lay.audio);
    writeU64(audioObj, 0x18u, infoAddr + lay.secondaryOffset);

    std::optional<std::pair<size_t, size_t>> link;
    std::optional<size_t> idField;
    const auto ident = readIdentity(*img, modBase, lay, audioObj, mem, link, idField);
    CHECK(ident.has_value());
    CHECK(ident->pointer == infoAddr);
    CHECK(ident->id == "123456");

    // Malformed RTTI vtable in audioObj must fail.
    std::vector<uint8_t> badAudioObj = audioObj;
    writeU64(badAudioObj, 0u, modBase + 0x9999u);
    CHECK(!readIdentity(*img, modBase, lay, badAudioObj, mem, link, idField).has_value());
}

} // namespace

int main() {
    testPrimitiveReaders();
    testPeImageParseValidAndMalformed();
    testParsePlayIdAndReadIdentity();
    if (g_failures != 0) {
        std::fprintf(stderr, "netease_native_pe_test: %d failure(s)\n", g_failures);
        return 1;
    }
    std::puts("netease_native_pe_test: PASS");
    return 0;
}
