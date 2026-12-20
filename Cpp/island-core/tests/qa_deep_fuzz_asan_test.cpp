#include "ai_session.h"
#include "calendar_sync.h"
#include "clipboard.h"
#include "json_util.h"

#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <limits>
#include <random>
#include <string>
#include <string_view>
#include <vector>

namespace {

int g_failures = 0;

void checkImpl(bool cond, const char* expr, int line) {
    if (!cond) {
        std::fprintf(stderr, "[FAIL] qa_deep_fuzz_asan_test.cpp:%d: %s\n", line, expr);
        ++g_failures;
    }
}

#define QA_CHECK(expr) checkImpl(static_cast<bool>(expr), #expr, __LINE__)

bool isHighSurrogate(uint32_t u) noexcept {
    return u >= 0xD800u && u <= 0xDBFFu;
}

bool isLowSurrogate(uint32_t u) noexcept {
    return u >= 0xDC00u && u <= 0xDFFFu;
}

bool hasLoneSurrogate(std::wstring_view text) noexcept {
    for (size_t i = 0; i < text.size(); ++i) {
        const uint32_t u = static_cast<uint32_t>(text[i]);
        if (isHighSurrogate(u)) {
            if (i + 1 >= text.size() || !isLowSurrogate(static_cast<uint32_t>(text[i + 1]))) {
                return true;
            }
            ++i;
        } else if (isLowSurrogate(u)) {
            return true;
        }
    }
    return false;
}

bool hasUtf8EncodedSurrogate(std::string_view utf8) noexcept {
    // UTF-8 encoding of U+D800..U+DFFF is ED A0 80 .. ED BF BF.
    for (size_t i = 0; i + 2 < utf8.size(); ++i) {
        const unsigned char b0 = static_cast<unsigned char>(utf8[i]);
        const unsigned char b1 = static_cast<unsigned char>(utf8[i + 1]);
        const unsigned char b2 = static_cast<unsigned char>(utf8[i + 2]);
        if (b0 == 0xEDu && b1 >= 0xA0u && b1 <= 0xBFu && (b2 & 0xC0u) == 0x80u) {
            return true;
        }
    }
    return false;
}

void testMalformedIcsAndCalDavFuzz() {
    using namespace island::calendar_sync;

    const std::vector<std::string> corpus = {
        "",
        "BEGIN:VCALENDAR\r\nBEGIN:VEVENT\r\nSUMMARY:Unclosed",
        "BEGIN:VCALENDAR\r\nBEGIN:VEVENT\r\nUID:u1\r\nDTSTART:99999999T999999Z\r\nDTEND:00000000T000000Z\r\n"
        "RRULE:FREQ=DAILY;COUNT=999999999;INTERVAL=0\r\nEND:VEVENT\r\nEND:VCALENDAR\r\n",
        "BEGIN:VCALENDAR\r\nBEGIN:VEVENT\r\nUID:u2\r\nDTSTART;TZID=Invalid/Zone:20260230T256199\r\n"
        "RRULE:FREQ=WEEKLY;INTERVAL=-5;BYDAY=XX,YY,MO\r\nDESCRIPTION:https://meet.google.com/abc-defg-hij\r\n"
        "END:VEVENT\r\nEND:VCALENDAR\r\n",
        "BEGIN:VCALENDAR\r\nBEGIN:VTODO\r\nUID:t1\r\nDUE:20261345T999999Z\r\nPRIORITY:999999999999\r\n"
        "STATUS:NEEDS-ACTION\r\nSUMMARY:Bad todo\r\nEND:VTODO\r\nEND:VCALENDAR\r\n",
        std::string("BEGIN:VCALENDAR\r\nBEGIN:VEVENT\r\nSUMMARY:NUL") + std::string(1, '\0') +
            "INSIDE\r\nEND:VEVENT\r\nEND:VCALENDAR\r\n",
        "<?xml version=\"1.0\"?><d:multistatus><d:response><d:propstat><c:calendar-data>TRUNCATED",
    };

    IcsParseOptions opts{};
    opts.windowStartUtcSec = 1700000000;
    opts.windowEndUtcSec = 1700086400;
    opts.maxOccurrencesPerEvent = 32;

    for (const auto& payload : corpus) {
        const auto res = parseIcsContent(payload, opts);
        QA_CHECK(res.events.size() <= 1024);
        QA_CHECK(res.todos.size() <= 1024);
    }

    // Long folded line (128 KiB) + random binary mutations.
    std::string hugeIcs = "BEGIN:VCALENDAR\r\nBEGIN:VEVENT\r\nUID:huge\r\nDTSTART:20260601T080000Z\r\nSUMMARY:";
    hugeIcs.append(131072, 'X');
    hugeIcs += "\r\nEND:VEVENT\r\nEND:VCALENDAR\r\n";
    (void)parseIcsContent(hugeIcs, opts);

    std::mt19937 rng(0x2B0201u);
    for (int iter = 0; iter < 64; ++iter) {
        std::string mutated(256, '\0');
        for (char& ch : mutated) {
            ch = static_cast<char>(rng() & 0xFFu);
        }
        (void)parseIcsContent(mutated, opts);
        (void)extractMeetingLink(mutated);
        (void)redactSensitiveText(mutated);
        (void)normalizeHexColor(mutated);
    }

    QA_CHECK(!isSafeMeetingUrl("javascript:alert(1)"));
    QA_CHECK(!isSafeMeetingUrl("https://zoom.us/j/123\r\nEvil: 1"));
    QA_CHECK(!isValidSourceUrl(SourceType::LocalIcsFile, "..\\..\\windows\\system32\\evil.ics"));
    QA_CHECK(!resolveAndValidateRedirectUrl(SourceType::IcsUrl, "https://cal.example.com/a.ics",
                                            "http://cal.example.com/downgrade.ics")
                  .has_value());
    QA_CHECK(formatCountdownMmSs(std::numeric_limits<int64_t>::min()) == "00:00");
    QA_CHECK(!formatCountdownMmSs(std::numeric_limits<int64_t>::max()).empty());
    QA_CHECK(!formatLocalHm(-86400LL * 365 * 50, 0).empty());
    QA_CHECK(!formatLocalHm(86400LL * 365 * 200, 8 * 3600).empty());
}

void testMalformedAiSessionJsonlFuzz() {
    using namespace island::ai_session;
    constexpr int64_t kNowSec = 1760000000;

    // 1. Extreme float values & out-of-range calendar timestamps (must not trigger UB or CRT assert).
    const std::string extremeJson = R"({
        "id": "fuzz-extreme-1",
        "source": "codex",
        "status": "running",
        "startedAt": 1e308,
        "updatedAt": -1e308,
        "elapsedSec": 1e300,
        "progress": 1e300,
        "inputTokens": 1e300,
        "outputTokens": 9e307,
        "pid": 1e20,
        "hwnd": 1e30,
        "approval": {
            "pid": 1e25,
            "hwnd": -1e25
        }
    })";
    auto sessions = parseGenericSessionJson(extremeJson, SessionOrigin::Ipc, kNowSec);
    QA_CHECK(sessions.size() == 1);
    if (!sessions.empty()) {
        const auto& s = sessions.front();
        QA_CHECK(s.startedAt == kNowSec);
        QA_CHECK(s.updatedAt == kNowSec);
        QA_CHECK(s.elapsedSec >= 0);
        QA_CHECK(std::isfinite(s.progress) && s.progress >= 0.0 && s.progress <= 100.0);
        QA_CHECK(s.inputTokens == std::numeric_limits<uint64_t>::max());
        QA_CHECK(s.outputTokens == std::numeric_limits<uint64_t>::max());
        QA_CHECK(s.approval.pid == std::numeric_limits<uint32_t>::max());
        QA_CHECK(s.approval.hwnd == 0u);
    }

    // 2. Boundary double values right at 2^63 and 2^64 + non-finite strings.
    const std::string boundaryJson = R"({
        "id": "fuzz-boundary-2",
        "startedAt": 9223372036854775808.0,
        "updatedAt": "9999-99-99T99:99:99Z",
        "elapsedSec": "NaN",
        "progress": "Infinity",
        "inputTokens": 18446744073709551616.0,
        "outputTokens": -500.0,
        "pid": 4294967296.0
    })";
    auto boundary = parseGenericSessionJson(boundaryJson, SessionOrigin::Ipc, kNowSec);
    QA_CHECK(boundary.size() == 1);
    if (!boundary.empty()) {
        const auto& s = boundary.front();
        QA_CHECK(s.startedAt == kNowSec);
        QA_CHECK(s.updatedAt == kNowSec);
        QA_CHECK(s.inputTokens == std::numeric_limits<uint64_t>::max());
        QA_CHECK(s.outputTokens == 0u);
        QA_CHECK(s.approval.pid == std::numeric_limits<uint32_t>::max());
    }

    // 3. Invalid calendar dates (Feb 29 non-leap, month 0/13, day 0/32, hour 24, year 1969/3001).
    const std::vector<std::string> badDates = {
        "1969-12-31T23:59:59Z", "3001-01-01T00:00:00Z", "2026-00-10T12:00:00Z", "2026-13-10T12:00:00Z",
        "2026-02-29T12:00:00Z", "2026-02-30T12:00:00Z", "2026-04-31T12:00:00Z", "2026-06-01T24:00:00Z",
        "2026-06-01T12:60:00Z", "2026-06-01T12:00:61Z", "2026-06-01T-1:00:00Z",
    };
    for (const auto& dt : badDates) {
        std::string line = "{\"id\":\"dt-check\",\"updatedAt\":\"" + dt + "\"}";
        auto parsed = parseGenericSessionJson(line, SessionOrigin::Ipc, kNowSec);
        QA_CHECK(parsed.size() == 1 && parsed.front().updatedAt == kNowSec);
    }

    // Valid leap-year date with leap second must still parse cleanly.
    {
        auto validLeap = parseGenericSessionJson(R"({"id":"leap-ok","updatedAt":"2024-02-29T23:59:60Z"})",
                                                 SessionOrigin::Ipc, kNowSec);
        QA_CHECK(validLeap.size() == 1 && validLeap.front().updatedAt != kNowSec && validLeap.front().updatedAt > 0);
    }

    // 4. Deeply nested JSON + truncated UTF-8 + saturating token accumulation in Claude/Codex/Gemini JSONL.
    std::string deepJson(128, '{');
    for (int i = 0; i < 128; ++i)
        deepJson += "\"a\":";
    deepJson += "1";
    deepJson.append(128, '}');
    QA_CHECK(parseGenericSessionJson(deepJson, SessionOrigin::Ipc, kNowSec).empty());

    std::string claudeJsonl;
    claudeJsonl += "{\"type\":\"assistant\",\"sessionId\":\"cl-1\",\"timestamp\":\"2026-02-30T99:99:99Z\","
                   "\"message\":{\"usage\":{\"input_tokens\":1e300,\"output_tokens\":1e300}}}\n";
    claudeJsonl += "{\"type\":\"assistant\",\"sessionId\":\"cl-1\","
                   "\"message\":{\"usage\":{\"input_tokens\":1e300,\"output_tokens\":1e300}}}\n";
    claudeJsonl += "{\"type\":\"user\",\"message\":{\"content\":\"Truncated\xE4\xB8\"}}\n";
    claudeJsonl += "{broken json line\n";
    auto clRes = parseClaudeCodeSessionContent(claudeJsonl, "cl-fallback", kNowSec);
    QA_CHECK(clRes.has_value());
    if (clRes) {
        QA_CHECK(clRes->inputTokens == std::numeric_limits<uint64_t>::max());
        QA_CHECK(clRes->outputTokens == std::numeric_limits<uint64_t>::max());
    }

    std::string codexJsonl;
    codexJsonl += "{\"type\":\"session_meta\",\"timestamp\":1e308,\"payload\":{\"id\":\"cx-1\",\"cwd\":\"/repo\"}}\n";
    codexJsonl += "{\"type\":\"event_msg\",\"payload\":{\"type\":\"token_count\",\"info\":{\"total_token_usage\":"
                  "{\"input_tokens\":1e300,\"output_tokens\":-1e300}}}}\n";
    auto cxRes = parseCodexRolloutContent(codexJsonl, "cx-fallback", kNowSec);
    QA_CHECK(cxRes.has_value());
    if (cxRes) {
        QA_CHECK(cxRes->inputTokens == std::numeric_limits<uint64_t>::max());
        QA_CHECK(cxRes->outputTokens == 0u);
    }

    std::string geminiJson = R"({
        "sessionId": "gm-1",
        "startTime": 1e308,
        "lastUpdated": "9999-99-99T99:99:99Z",
        "messages": [
            {"type": "user", "content": "hello", "tokens": {"input": 1e300, "output": 1e300}},
            {"type": "model", "tokens": {"input": 1e300, "output": 1e300}}
        ]
    })";
    auto gmRes = parseGeminiSessionContent(geminiJson, "gm-fallback", kNowSec);
    QA_CHECK(gmRes.has_value());
    if (gmRes) {
        QA_CHECK(gmRes->inputTokens == std::numeric_limits<uint64_t>::max());
        QA_CHECK(gmRes->outputTokens == std::numeric_limits<uint64_t>::max());
    }
}

void testClipboardEmojiSurrogateAndControlFuzz() {
    using namespace island;

    ClipboardHistory history;
    ClipboardPolicy policy = history.policy();
    policy.maxTextChars = 256;
    history.setPolicy(policy);
    ClipboardPrivacyFlags pub{};
    pub.sourceProcess = L"Code.exe";

    const wchar_t hi = static_cast<wchar_t>(0xD83Du); // 🚀 high surrogate
    const wchar_t lo = static_cast<wchar_t>(0xDE80u); // 🚀 low surrogate

    // 1. Surrogate pair straddling maxTextChars boundary (index 255..256): must not split pair.
    std::wstring boundaryEmoji(255, L'a');
    boundaryEmoji.push_back(hi);
    boundaryEmoji.push_back(lo);
    boundaryEmoji.push_back(L'z');
    const auto* eBoundary = history.recordText(boundaryEmoji, pub, 1000, L"10:00");
    QA_CHECK(eBoundary != nullptr);
    if (eBoundary) {
        QA_CHECK(eBoundary->truncated);
        QA_CHECK(eBoundary->fullText.size() == 255);
        QA_CHECK(!hasLoneSurrogate(eBoundary->fullText));
        QA_CHECK(!hasLoneSurrogate(eBoundary->preview));
    }

    // 2. Lone high surrogate, lone low surrogate, reversed pair, embedded NUL, and control chars.
    std::wstring dirtyWide;
    dirtyWide.push_back(L'A');
    dirtyWide.push_back(hi); // lone high
    dirtyWide.push_back(L'B');
    dirtyWide.push_back(lo); // lone low
    dirtyWide.push_back(L'\0');
    dirtyWide.push_back(lo); // reversed pair
    dirtyWide.push_back(hi);
    dirtyWide.push_back(static_cast<wchar_t>(0x07u));
    dirtyWide.push_back(static_cast<wchar_t>(0x7Fu));
    dirtyWide.push_back(hi); // valid pair
    dirtyWide.push_back(lo);
    dirtyWide.push_back(hi); // trailing lone high

    const auto* eDirty = history.recordText(dirtyWide, pub, 2000, L"10:01");
    QA_CHECK(eDirty != nullptr);
    if (eDirty) {
        QA_CHECK(!hasLoneSurrogate(eDirty->fullText));
        QA_CHECK(!hasLoneSurrogate(eDirty->preview));
        QA_CHECK(eDirty->fullText.find(L'\0') == std::wstring::npos);
        QA_CHECK(eDirty->preview.find(L'\0') == std::wstring::npos);
        QA_CHECK(history.togglePin(eDirty->id));
    }

    // 3. Preview truncation right on surrogate pairs across tiny maxChars values.
    std::wstring manyEmoji;
    for (int i = 0; i < 64; ++i) {
        manyEmoji.push_back(hi);
        manyEmoji.push_back(lo);
    }
    for (size_t maxLen : {size_t{0}, size_t{1}, size_t{2}, size_t{3}, size_t{4}, size_t{5}, size_t{9}, size_t{10}}) {
        const std::wstring prev = clipboardMakeTextPreview(manyEmoji, maxLen);
        QA_CHECK(prev.size() <= maxLen);
        QA_CHECK(!hasLoneSurrogate(prev));
    }

    // 4. Ultra-long 64 KiB string with embedded NULs and control chars.
    std::wstring huge(65536, L'X');
    huge[100] = L'\0';
    huge[255] = hi;
    huge[256] = lo;
    const auto* eHuge = history.recordText(huge, pub, 3000, L"10:02");
    QA_CHECK(eHuge != nullptr && eHuge->truncated && !hasLoneSurrogate(eHuge->fullText));

    // 5. Pinned JSON serialization must never emit UTF-8 encoded surrogates.
    const std::string pinnedJson = history.serializePinnedJson();
    QA_CHECK(!hasUtf8EncodedSurrogate(pinnedJson));

    // 6. Malformed UTF-8 byte sequences in loadPinnedJson (overlong, surrogate, >U+10FFFF, truncated).
    std::string badUtf8Json = "{\"version\":1,\"pinned\":[{\"id\":\"clip-99\",\"kind\":\"text\",\"fullText\":\"";
    badUtf8Json += "ok-";
    badUtf8Json.append("\xC0\x80", 2);         // overlong NUL
    badUtf8Json.append("\xE0\x80\x80", 3);     // overlong 3-byte
    badUtf8Json.append("\xED\xA0\x80", 3);     // UTF-8 encoded high surrogate U+D800
    badUtf8Json.append("\xED\xBF\xBF", 3);     // UTF-8 encoded low surrogate U+DFFF
    badUtf8Json.append("\xF4\x90\x80\x80", 4); // > U+10FFFF
    badUtf8Json.append("\xF0\x9F\x9A", 3);     // truncated 4-byte emoji
    badUtf8Json.append("\x80\xBF", 2);         // stray continuation bytes
    badUtf8Json += "-end\"}]}";

    ClipboardHistory restored;
    QA_CHECK(restored.loadPinnedJson(badUtf8Json));
    QA_CHECK(restored.pinnedCount() == 1);
    if (!restored.entries().empty()) {
        QA_CHECK(!hasLoneSurrogate(restored.entries().front().fullText));
        QA_CHECK(!hasLoneSurrogate(restored.entries().front().preview));
    }
}

void testMalformedNamedPipeJsonFuzz() {
    using namespace island::json_util;

    const std::vector<std::string> frames = {
        "",
        "{",
        "{\"cmd\":\"toggle\"",
        "{\"cmd\":\"\\uD83D\"}",
        "{\"cmd\":\"\\uD83D\\u0041\"}",
        "{\"cmd\":\"\\uDC00\"}",
        "{\"cmd\":\"\\uZZZZ\"}",
        "{\"cmd\":\"seek\",\"value\":1e99999}",
        "{\"cmd\":\"seek\",\"value\":-1e99999}",
        "{\"cmd\":\"\\u0000\\u0001\\u001F\"}",
        "[[[[[[[[[[[[[[[[[[[[[[[[[[[[[[[[[[[[[[[[[[[[[[[[[[[[[[[[[[[[[[[[[[[[",
        std::string("{\"cmd\":\"ping") + std::string(1, '\0') + "\"}",
    };

    for (const auto& f : frames) {
        (void)parseJson(f, {.maxDepth = 32, .stripBom = true, .requireEof = false});
        JsonCursor cur{f, 0};
        (void)cur.skipValue();
    }

    std::mt19937 rng(0x2B0204u);
    const std::string seed = R"({"cmd":"aiSession","payload":{"id":"s1","progress":0.5,"tokens":{"input":10}}})";
    for (int iter = 0; iter < 128; ++iter) {
        std::string mutated = seed;
        const size_t flips = 1 + (rng() % 8);
        for (size_t k = 0; k < flips && !mutated.empty(); ++k) {
            mutated[rng() % mutated.size()] = static_cast<char>(rng() & 0xFFu);
        }
        if ((rng() % 3) == 0 && mutated.size() > 4) {
            mutated.resize(rng() % mutated.size());
        }
        (void)parseJson(mutated, {.maxDepth = 32});
    }
}

void testCorruptedImageAndAlbumArtFuzz() {
    using namespace island;
    namespace fs = std::filesystem;

    // 1. Fingerprint safety on null, empty, tiny, and corrupted PNG/JPEG streams.
    (void)clipboardFingerprintImage(0, 0, nullptr, 0);
    (void)clipboardFingerprintImage(1920, 1080, nullptr, 4096);
    const std::vector<uint8_t> corruptPng = {0x89, 0x50, 0x4E, 0x47, 0x0D, 0x0A, 0x1A, 0x0A, 0xFF, 0xFF};
    (void)clipboardFingerprintImage(1, 1, corruptPng.data(), corruptPng.size());
    std::vector<uint8_t> hugeArt(131072, 0xAA);
    (void)clipboardFingerprintImage(4096, 4096, hugeArt.data(), hugeArt.size());

    // 2. Corrupted pinned image blob files on disk.
    const fs::path tmpDir = fs::temp_directory_path() / "dotisle_qa_deep_fuzz_blobs";
    std::error_code ec;
    fs::remove_all(tmpDir, ec);
    fs::create_directories(tmpDir, ec);

    auto writeBlob = [&](const char* name, const std::vector<uint8_t>& bytes) {
        std::ofstream ofs(tmpDir / name, std::ios::binary | std::ios::trunc);
        if (!bytes.empty()) {
            ofs.write(reinterpret_cast<const char*>(bytes.data()), static_cast<std::streamsize>(bytes.size()));
        }
    };

    writeBlob("clip-1.bin", {});                             // 0-byte file
    writeBlob("clip-2.bin", {0x44, 0x49, 0x43, 0x42});       // truncated header
    writeBlob("clip-3.bin", std::vector<uint8_t>(24, 0xFF)); // bad magic / huge sizes
    std::vector<uint8_t> oversizedHdr(32, 0);                // valid magic + version, huge dibBytes
    oversizedHdr[0] = 0x44;                                  // 'D'
    oversizedHdr[1] = 0x49;                                  // 'I'
    oversizedHdr[2] = 0x43;                                  // 'C'
    oversizedHdr[3] = 0x42;                                  // 'B'
    oversizedHdr[4] = 1;                                     // version 1
    oversizedHdr[16] = 0xFF;                                 // thumbBytes = 0xFFFFFFFF
    oversizedHdr[17] = 0xFF;
    oversizedHdr[18] = 0xFF;
    oversizedHdr[19] = 0xFF;
    oversizedHdr[20] = 0xFF; // dibBytes = 0xFFFFFFFF
    oversizedHdr[21] = 0xFF;
    oversizedHdr[22] = 0xFF;
    oversizedHdr[23] = 0xFF;
    writeBlob("clip-4.bin", oversizedHdr);

    ClipboardHistory h;
    const std::string imgPinnedJson = R"({
        "version": 1,
        "pinned": [
            {"id":"clip-1","kind":"image","preview":"img1","imageWidth":64,"imageHeight":64,"byteSize":1024},
            {"id":"clip-2","kind":"image","preview":"img2","imageWidth":64,"imageHeight":64,"byteSize":1024},
            {"id":"clip-3","kind":"image","preview":"img3","imageWidth":64,"imageHeight":64,"byteSize":1024},
            {"id":"clip-4","kind":"image","preview":"img4","imageWidth":64,"imageHeight":64,"byteSize":1024}
        ]
    })";
    QA_CHECK(h.loadPinnedJson(imgPinnedJson));
    h.loadPinnedImageBlobs(tmpDir);
    for (const auto& entry : h.entries()) {
        QA_CHECK(!entry.dibBytes || entry.dibBytes->size() <= h.policy().maxImageBytes);
    }

    fs::remove_all(tmpDir, ec);
}

void testInvalidUtf16AndControlCharBoundaries() {
    using namespace island;

    std::wstring weirdApp;
    weirdApp.push_back(static_cast<wchar_t>(0xD800u));
    weirdApp += L"  \"C:\\Apps\\";
    weirdApp.push_back(L'\0');
    weirdApp += L"TestApp.EXE\" \t";
    (void)clipboardNormalizeAppName(weirdApp);
    (void)clipboardLooksSensitive(weirdApp);
    QA_CHECK(!clipboardContainsInsensitive(L"", weirdApp));
    QA_CHECK(clipboardContainsInsensitive(weirdApp, L""));
}

} // namespace

int main() {
    testMalformedIcsAndCalDavFuzz();
    testMalformedAiSessionJsonlFuzz();
    testClipboardEmojiSurrogateAndControlFuzz();
    testMalformedNamedPipeJsonFuzz();
    testCorruptedImageAndAlbumArtFuzz();
    testInvalidUtf16AndControlCharBoundaries();

    if (g_failures != 0) {
        std::fprintf(stderr, "[FAIL] qa_deep_fuzz_asan_test: %d failure(s)\n", g_failures);
        return 1;
    }
    std::printf("[PASS] qa_deep_fuzz_asan_test\n");
    return 0;
}
