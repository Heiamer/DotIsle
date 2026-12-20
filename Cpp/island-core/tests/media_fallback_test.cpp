#include "media_fallback.h"
#include "../include/json_util.h"

#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstdlib>
#include <iostream>
#include <optional>
#include <string>
#include <vector>

namespace {

using Clock = island::GsmtcFallbackTracker::Clock;

void expect(bool cond, const char* msg) {
    if (!cond) {
        std::cerr << "[FAIL] " << msg << "\n";
        std::exit(1);
    }
}

void testGsmtcPermanentFailureImmediateFallback() {
    island::GsmtcFallbackTracker tracker;
    const auto t0 = Clock::now();
    expect(tracker.gsmtcAvailable(), "initial state must treat GSMTC as available");
    expect(!tracker.inFallbackMode(), "initial state must not be in fallback mode");
    expect(tracker.shouldProbeGsmtc(t0), "initial state must probe GSMTC");

    // REGDB_E_CLASSNOTREG (0x80040154): stripped Windows image missing Windows.Media.Control.dll
    tracker.recordGsmtcFailure(0x80040154u, t0);
    expect(tracker.inFallbackMode(), "REGDB_E_CLASSNOTREG must enter fallback mode immediately");
    expect(tracker.enteredFallbackJustNow(), "first REGDB_E_CLASSNOTREG must report newly entered fallback");
    expect(!tracker.gsmtcAvailable(), "gsmtcAvailable must be false in fallback mode");
    expect(tracker.lastErrorCode() == 0x80040154u, "lastErrorCode must record 0x80040154");
    expect(!tracker.shouldProbeGsmtc(t0 + std::chrono::seconds(5)), "must not spam GSMTC probes before interval");
    expect(!tracker.shouldProbeGsmtc(t0 + std::chrono::seconds(29)), "must wait 30s for permanent failure reprobe");
    expect(tracker.shouldProbeGsmtc(t0 + std::chrono::seconds(30)), "must allow reprobe after 30s");

    // Second failure while already in fallback does not re-emit newlyEnteredFallback.
    tracker.recordGsmtcFailure(0x80040154u, t0 + std::chrono::seconds(30));
    expect(!tracker.enteredFallbackJustNow(), "repeat failure must not re-flag newlyEnteredFallback");
    expect(tracker.inFallbackMode(), "must remain in fallback mode");

    // Recovery if GSMTC ever becomes available again.
    tracker.recordGsmtcSuccess();
    expect(tracker.gsmtcAvailable(), "success must restore gsmtcAvailable");
    expect(!tracker.inFallbackMode(), "success must exit fallback mode");
    expect(tracker.consecutiveFailures() == 0, "success must reset failure counter");
}

void testGsmtcTransientFailureThreshold() {
    island::GsmtcFallbackTracker tracker;
    const auto t0 = Clock::now();

    tracker.recordGsmtcFailure(0x800705B4u, t0); // ERROR_TIMEOUT
    expect(!tracker.inFallbackMode(), "1st transient error should not enter fallback yet");
    expect(tracker.shouldProbeGsmtc(t0 + std::chrono::milliseconds(100)), "should retry after 1st transient error");

    tracker.recordGsmtcFailure(0x800705B4u, t0 + std::chrono::seconds(1));
    expect(!tracker.inFallbackMode(), "2nd transient error should not enter fallback yet");

    tracker.recordGsmtcFailure(0x800705B4u, t0 + std::chrono::seconds(2));
    expect(tracker.inFallbackMode(), "3rd consecutive transient error must enter fallback mode");
    expect(tracker.enteredFallbackJustNow(), "3rd transient error must flag newlyEnteredFallback");
    expect(!tracker.shouldProbeGsmtc(t0 + std::chrono::seconds(10)), "must wait 15s for transient reprobe");
    expect(tracker.shouldProbeGsmtc(t0 + std::chrono::seconds(17)), "must allow reprobe after 15s");
}

void testBackendLabels() {
    expect(island::mediaBackendLabel(island::MediaBackendKind::gsmtc) == L"Windows GSMTC",
           "GSMTC backend label must remain 'Windows GSMTC' for zero regression");
    expect(island::mediaBackendLabel(island::MediaBackendKind::neteaseCdp) == L"Desktop Fallback (Netease CDP)",
           "Netease CDP label mismatch");
    expect(island::mediaBackendLabel(island::MediaBackendKind::neteaseNative) == L"Desktop Fallback (Netease Native)",
           "Netease Native label mismatch");
    expect(island::mediaBackendLabel(island::MediaBackendKind::qqTransport) == L"Desktop Fallback (QQ Transport)",
           "QQ Transport label mismatch");
    expect(island::mediaBackendLabel(island::MediaBackendKind::desktopWindow) == L"Desktop Fallback (Window/UIA)",
           "Desktop Window label mismatch");
    expect(island::mediaBackendLabel(island::MediaBackendKind::unavailable) == L"Unavailable",
           "Unavailable label mismatch");
}

void testDesktopWindowTitleParsing() {
    // Netease: Title - Artist
    {
        auto t = island::parseDesktopWindowTitle(L"C:\\Program Files\\Netease\\cloudmusic.exe", L"晴天 - 周杰伦");
        expect(t.has_value(), "Netease track title must parse");
        expect(t->source == L"cloudmusic.exe", "Netease canonical source mismatch");
        expect(t->title == L"晴天" && t->artist == L"周杰伦", "Netease title/artist mismatch");
    }
    // Netease with dash inside song title (uses rfind)
    {
        auto t = island::parseDesktopWindowTitle(L"cloudmusic.exe", L"A - B (Live) - 周杰伦");
        expect(t.has_value() && t->title == L"A - B (Live)" && t->artist == L"周杰伦",
               "Netease multi-dash title must split on last delimiter");
    }
    // Netease idle title must be rejected
    {
        auto t = island::parseDesktopWindowTitle(L"cloudmusic.exe", L"网易云音乐");
        expect(!t.has_value(), "Netease idle title must be ignored");
    }
    // QQ Music: Artist - Title - QQ音乐
    {
        auto t = island::parseDesktopWindowTitle(L"QQMusic.exe", L"林俊杰 - 江南 - QQ音乐");
        expect(t.has_value(), "QQ Music track with suffix must parse");
        expect(t->source == L"QQMusic.exe", "QQ canonical source mismatch");
        expect(t->artist == L"林俊杰" && t->title == L"江南", "QQ artist/title mismatch");
    }
    // KuGou: Artist - Title - 酷狗音乐
    {
        auto t = island::parseDesktopWindowTitle(L"KuGou.exe", L"邓紫棋 - 光年之外 - 酷狗音乐");
        expect(t.has_value() && t->source == L"KuGou.exe" && t->artist == L"邓紫棋" && t->title == L"光年之外",
               "KuGou title must parse");
    }
    // KuWo: Title - Artist - 酷我音乐
    {
        auto t = island::parseDesktopWindowTitle(L"kwmusic.exe", L"起风了 - 买辣椒也用券 - 酷我音乐");
        expect(t.has_value() && t->source == L"kwmusic.exe" && t->title == L"起风了" && t->artist == L"买辣椒也用券",
               "KuWo title must parse");
    }
    // Spotify: Artist - Title, and idle Spotify Premium ignored
    {
        auto t = island::parseDesktopWindowTitle(L"Spotify.exe", L"Daft Punk - Instant Crush");
        expect(t.has_value() && t->source == L"Spotify.exe" && t->artist == L"Daft Punk" &&
                   t->title == L"Instant Crush",
               "Spotify track must parse");
        auto idle = island::parseDesktopWindowTitle(L"Spotify.exe", L"Spotify Premium");
        expect(!idle.has_value(), "Spotify Premium idle title must be ignored");
    }
    // foobar2000 with [foobar2000] suffix
    {
        auto t = island::parseDesktopWindowTitle(L"foobar2000.exe", L"Hans Zimmer - Time [foobar2000]");
        expect(t.has_value() && t->source == L"foobar2000.exe" && t->artist == L"Hans Zimmer" && t->title == L"Time",
               "foobar2000 track must parse");
    }
    // Single-segment title with explicit player suffix (e.g. foobar2000)
    {
        auto t = island::parseDesktopWindowTitle(L"foobar2000.exe", L"Track 01 [foobar2000]");
        expect(t.has_value() && t->title == L"Track 01" && t->artist.empty(),
               "single-segment title with explicit player suffix must parse");
    }
    // Unknown executable must be rejected
    {
        auto t = island::parseDesktopWindowTitle(L"notepad.exe", L"Hello - World");
        expect(!t.has_value(), "non-player executable must be rejected");
    }
    // Unicode en-dash delimiter
    {
        auto t = island::parseDesktopWindowTitle(L"Spotify.exe", L"YOASOBI \u2013 Idol");
        expect(t.has_value() && t->artist == L"YOASOBI" && t->title == L"Idol", "Unicode dash must parse");
    }
}

void testNeteaseCdpPayloadParsing() {
    // Full CDP payload with coverUrl and timeline
    {
        const std::string json =
            R"({"songId":"186016","title":"晴天","artist":"周杰伦","album":"叶惠美","coverUrl":"https://p1.music.126.net/abc/123.jpg","position":42.5,"duration":269.0,"playing":true,"hasTimeline":true,"controlReady":true})";
        auto parsed = island::parseNeteaseCdpPayload(json);
        expect(parsed.has_value(), "full CDP payload must parse");
        expect(parsed->songId == "186016", "CDP songId mismatch");
        expect(parsed->title == "晴天" && parsed->artist == "周杰伦" && parsed->album == "叶惠美",
               "CDP metadata mismatch");
        expect(parsed->coverUrl == "https://p1.music.126.net/abc/123.jpg", "CDP coverUrl mismatch");
        expect(std::abs(parsed->position - 42.5) < 1e-6 && std::abs(parsed->duration - 269.0) < 1e-6,
               "CDP timeline mismatch");
        expect(parsed->playing && parsed->hasTimeline && parsed->controlReady, "CDP booleans mismatch");
    }
    // Slider-less metadata-only payload (fallback mode when slider DOM is absent)
    {
        const std::string json =
            R"({"songId":"186016","title":"晴天","artist":"周杰伦","album":"叶惠美","coverUrl":"","position":0,"duration":269.0,"playing":true,"hasTimeline":false,"controlReady":false})";
        auto parsed = island::parseNeteaseCdpPayload(json);
        expect(parsed.has_value(), "slider-less CDP metadata payload must still parse");
        expect(!parsed->hasTimeline, "hasTimeline must be false when slider missing");
        expect(parsed->title == "晴天" && parsed->playing, "metadata and playing state must survive");
    }
    // Invalid non-numeric songId rejected
    {
        const std::string json = R"({"songId":"abc","title":"X","position":1,"duration":100,"playing":true})";
        expect(!island::parseNeteaseCdpPayload(json).has_value(), "non-numeric songId must be rejected");
    }
    // Malformed JSON rejected
    { expect(!island::parseNeteaseCdpPayload("not-json").has_value(), "malformed JSON must be rejected"); }
}

void testCdpPortAndCoverUrlValidation() {
    expect(island::parseNeteaseCdpPort(L"9223") == 9223, "default port 9223 must parse");
    expect(island::parseNeteaseCdpPort(L" 9333 ") == 9333, "custom port must parse");
    expect(island::parseNeteaseCdpPort(L"80") == 9223, "privileged port <1024 must fall back to default");
    expect(island::parseNeteaseCdpPort(L"70000") == 9223, "out-of-range port must fall back to default");
    expect(island::parseNeteaseCdpPort(L"abc") == 9223, "non-numeric port must fall back to default");

    expect(island::isTrustedNeteaseCoverUrl(L"https://p2.music.126.net/foo/bar.jpg"),
           "trusted Netease CDN https URL must pass");
    expect(island::isTrustedNeteaseCoverUrl(L"http://music.126.net/foo/bar.jpg"),
           "trusted Netease CDN root host must pass");
    expect(island::isTrustedNeteaseCoverUrl(L"https://p1.music.126.net:443/foo/bar.jpg?param=200y200"),
           "trusted Netease CDN explicit 443 port must pass");
    {
        const auto upgraded = island::normalizeTrustedNeteaseCoverUrl(L"http://music.126.net:80/foo/bar.jpg#frag");
        expect(upgraded.has_value() && *upgraded == L"https://music.126.net/foo/bar.jpg",
               "trusted http Netease cover URL must upgrade to https without fragment or :80");
    }
    expect(!island::isTrustedNeteaseCoverUrl(L"https://evil.example.com/music.126.net/a.jpg"),
           "untrusted host must be rejected");
    expect(!island::isTrustedNeteaseCoverUrl(L"file:///C:/secret.png"), "non-http scheme must be rejected");

    // Authority-confusion SSRF regressions (@, ?, #, \)
    expect(!island::isTrustedNeteaseCoverUrl(L"https://music.126.net:80@127.0.0.1:9/cover.jpg"),
           "userinfo @ authority confusion must be rejected");
    expect(!island::isTrustedNeteaseCoverUrl(L"http://127.0.0.1?.music.126.net/cover.jpg"),
           "query ? authority confusion must be rejected");
    expect(!island::isTrustedNeteaseCoverUrl(L"https://127.0.0.1#.music.126.net/cover.jpg"),
           "fragment # authority confusion must be rejected");
    expect(!island::isTrustedNeteaseCoverUrl(L"https://127.0.0.1\\.music.126.net/cover.jpg"),
           "backslash authority confusion must be rejected");
    expect(!island::isTrustedNeteaseCoverUrl(L"https://p1.music.126.net:8443/cover.jpg"),
           "non-standard https port must be rejected");
    expect(!island::isTrustedNeteaseCoverUrl(L"http://music.126.net:8080/cover.jpg"),
           "non-standard http port must be rejected");
    expect(!island::isTrustedNeteaseCoverUrl(L"https://music.126.net:80/cover.jpg"),
           "mismatched port for https must be rejected");
    expect(!island::isTrustedNeteaseCoverUrl(L"https:// p1.music.126.net/cover.jpg"),
           "whitespace in URL must be rejected");
    expect(!island::isTrustedNeteaseCoverUrl(L"https://p1.music.126.net/cover.jpg\r\nX-Test: 1"),
           "control characters in URL must be rejected");
    expect(!island::isTrustedNeteaseCoverUrl(L"https://.music.126.net/cover.jpg"),
           "empty leading host label must be rejected");
    expect(!island::isTrustedNeteaseCoverUrl(L"https://p1..music.126.net/cover.jpg"),
           "consecutive dots in host must be rejected");
}

void testCapabilitiesAndPolicy() {
    // GSMTC unavailable, exclusiveAdapters available -> exclusiveAdapters MUST stay true!
    {
        const auto caps = island::computeMediaCapabilities(false, true);
        expect(!caps.gsmtc, "gsmtc should be false when GSMTC is unavailable");
        expect(caps.exclusiveAdapters, "exclusiveAdapters must remain true when GSMTC is unavailable");
    }
    // Both available (normal Windows)
    {
        const auto caps = island::computeMediaCapabilities(true, true);
        expect(caps.gsmtc && caps.exclusiveAdapters, "both capabilities should be true on normal Windows");
    }
    // Policy allowing Netease in Selected mode
    {
        island::MediaPolicy policy;
        policy.selectedOnly = true;
        policy.selected = {L"Netease"};
        expect(island::hasSupportedDesktopFallbackSource(&policy),
               "Selected=[Netease] must enable desktop fallback adapters");
    }
    // Policy allowing ONLY Browser (no desktop player allowed)
    {
        island::MediaPolicy policy;
        policy.selectedOnly = true;
        policy.browser = true;
        policy.selected = {L"Browser"};
        expect(!island::hasSupportedDesktopFallbackSource(&policy),
               "Selected=[Browser] only must not claim desktop fallback source");
    }
    // Policy in All mode with Netease ignored -> other desktop players still supported
    {
        island::MediaPolicy policy;
        policy.selectedOnly = false;
        policy.ignored = {L"Netease"};
        expect(island::hasSupportedDesktopFallbackSource(&policy),
               "All mode with only Netease ignored still supports QQ/Spotify/etc.");
    }
}

enum class TestTcpTableStatus {
    Ok,
    Empty,
    Error,
};

constexpr uint32_t kTestNoError = 0;
constexpr uint32_t kTestInsufficientBuffer = 122; // ERROR_INSUFFICIENT_BUFFER

template <typename QueryFn>
TestTcpTableStatus queryTcpTableRetryHelper(QueryFn&& queryFn, std::vector<uint8_t>& outBuf,
                                            uint32_t maxBytes = 1024 * 1024, int maxAttempts = 4) {
    uint32_t size = 0;
    uint32_t rc = queryFn(nullptr, &size);
    if (rc != kTestInsufficientBuffer) {
        outBuf.clear();
        return TestTcpTableStatus::Empty;
    }
    for (int attempt = 0; attempt < maxAttempts; ++attempt) {
        if (size < sizeof(uint32_t) || size > maxBytes) {
            return TestTcpTableStatus::Error;
        }
        outBuf.resize(size);
        rc = queryFn(outBuf.data(), &size);
        if (rc == kTestNoError) {
            return TestTcpTableStatus::Ok;
        }
        if (rc != kTestInsufficientBuffer) {
            return TestTcpTableStatus::Error;
        }
    }
    return TestTcpTableStatus::Error;
}

void testTcpTableRetryLoop() {
    // Probe + 2x ERROR_INSUFFICIENT_BUFFER + 3rd attempt NO_ERROR -> succeeds without false positive.
    {
        int calls = 0;
        std::vector<uint8_t> buf;
        const auto status = queryTcpTableRetryHelper(
            [&](void* data, uint32_t* size) -> uint32_t {
                ++calls;
                if (!data) {
                    *size = 64;
                    return kTestInsufficientBuffer;
                }
                if (calls == 2) {
                    *size = 128;
                    return kTestInsufficientBuffer;
                }
                if (calls == 3) {
                    *size = 256;
                    return kTestInsufficientBuffer;
                }
                return kTestNoError;
            },
            buf);
        expect(status == TestTcpTableStatus::Ok, "3rd attempt NO_ERROR must succeed after 2 resizes");
        expect(calls == 4, "probe + 3 data attempts expected");
        expect(buf.size() == 256, "buffer must grow to final required size");
    }

    // Exhausting all 4 attempts returns Error.
    {
        int calls = 0;
        std::vector<uint8_t> buf;
        const auto status = queryTcpTableRetryHelper(
            [&](void*, uint32_t* size) -> uint32_t {
                ++calls;
                *size = 64u * static_cast<uint32_t>(calls);
                return kTestInsufficientBuffer;
            },
            buf);
        expect(status == TestTcpTableStatus::Error, "exhausting 4 resize attempts must return Error");
        expect(calls == 5, "probe + 4 attempts expected before giving up");
    }

    // Initial NO_ERROR returns Empty (e.g., no listeners / IPv6 disabled).
    {
        std::vector<uint8_t> buf;
        const auto status = queryTcpTableRetryHelper([](void*, uint32_t*) { return kTestNoError; }, buf);
        expect(status == TestTcpTableStatus::Empty, "initial NO_ERROR must return Empty");
    }
}

enum class TestWsFrameKind {
    BinaryMessage,
    BinaryFragment,
    Utf8Fragment,
    Utf8Message,
    Close,
};

struct TestWsFrame {
    TestWsFrameKind kind;
    std::string payload;
};

std::optional<island::json_util::JsonValue> reassembleCdpWsReply(const std::vector<TestWsFrame>& frames,
                                                                 bool& closedGracefully) {
    closedGracefully = false;
    auto closeWs = [&]() { closedGracefully = true; };
    std::string msg;
    for (const auto& frame : frames) {
        if (frame.kind == TestWsFrameKind::Close) {
            closeWs();
            return std::nullopt;
        }
        if (frame.kind == TestWsFrameKind::BinaryFragment || frame.kind == TestWsFrameKind::BinaryMessage) {
            continue;
        }
        if (frame.kind != TestWsFrameKind::Utf8Fragment && frame.kind != TestWsFrameKind::Utf8Message) {
            continue;
        }
        if (msg.size() + frame.payload.size() > 65536) {
            closeWs();
            return std::nullopt;
        }
        msg.append(frame.payload);
        if (frame.kind == TestWsFrameKind::Utf8Message) {
            auto parsed = island::json_util::parseJson(msg);
            if (parsed && parsed->isObject()) {
                const auto* idVal = parsed->find("id");
                if (idVal && idVal->isNumber() && idVal->asNumber() == 1.0) {
                    closeWs();
                    return parsed;
                }
            }
            msg.clear();
        }
    }
    closeWs();
    return std::nullopt;
}

void testWebSocketFrameReassemblyIgnoresBinary() {
    const std::vector<TestWsFrame> frames = {
        {TestWsFrameKind::BinaryMessage, std::string("\x00\x01\x02\xff", 4)},
        {TestWsFrameKind::Utf8Fragment, "{\"id\":1,\"result\":"},
        {TestWsFrameKind::BinaryFragment, std::string("\xde\xad\xbe\xef", 4)},
        {TestWsFrameKind::Utf8Message, "{\"value\":{\"songId\":\"186016\"}}}"},
    };
    bool closedGracefully = false;
    auto reply = reassembleCdpWsReply(frames, closedGracefully);
    expect(closedGracefully, "WebSocket must be closed gracefully before returning");
    expect(reply.has_value() && reply->isObject(), "UTF-8 reply must parse after ignoring binary frames");
    const auto* idVal = reply->find("id");
    expect(idVal && idVal->isNumber() && idVal->asNumber() == 1.0, "reply id must be 1");
    const auto* res = reply->find("result");
    expect(res && res->isObject(), "reply result object must be intact");
    const auto* val = res->find("value");
    expect(val && val->isObject() && val->find("songId") && val->find("songId")->asString() == "186016",
           "reassembled nested JSON value must match");

    // CLOSE frame aborts cleanly.
    bool closedOnCloseFrame = false;
    auto aborted = reassembleCdpWsReply({{TestWsFrameKind::Close, ""}}, closedOnCloseFrame);
    expect(!aborted.has_value() && closedOnCloseFrame, "CLOSE frame must return nullopt and close cleanly");
}

} // namespace

int main() {
    testGsmtcPermanentFailureImmediateFallback();
    testGsmtcTransientFailureThreshold();
    testBackendLabels();
    testDesktopWindowTitleParsing();
    testNeteaseCdpPayloadParsing();
    testCdpPortAndCoverUrlValidation();
    testCapabilitiesAndPolicy();
    testTcpTableRetryLoop();
    testWebSocketFrameReassemblyIgnoresBinary();
    std::cout << "media_fallback_test: all checks passed\n";
    return 0;
}
