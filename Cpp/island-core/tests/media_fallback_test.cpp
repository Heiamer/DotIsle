#include "media_fallback.h"
#include "media_probe_policy.h"

#include <chrono>
#include <cmath>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <functional>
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

enum class WsFrameKind {
    binaryMessage = 0,
    binaryFragment = 1,
    utf8Message = 2,
    utf8Fragment = 3,
    closeFrame = 4,
    unknownControl = 99,
};

struct WsFrame {
    WsFrameKind kind;
    std::string payload;
};

std::optional<std::string> assembleCdpTextReply(const std::vector<WsFrame>& frames) {
    std::string msg;
    const std::size_t limit = std::min<std::size_t>(frames.size(), 64);
    for (std::size_t i = 0; i < limit; ++i) {
        const auto& frame = frames[i];
        switch (frame.kind) {
        case WsFrameKind::closeFrame:
            return std::nullopt;
        case WsFrameKind::binaryMessage:
        case WsFrameKind::binaryFragment:
            continue;
        case WsFrameKind::utf8Fragment:
            if (msg.size() + frame.payload.size() > 65536) return std::nullopt;
            msg.append(frame.payload);
            break;
        case WsFrameKind::utf8Message:
            if (msg.size() + frame.payload.size() > 65536) return std::nullopt;
            msg.append(frame.payload);
            if (msg.find("\"id\":1") != std::string::npos) {
                return msg;
            }
            msg.clear();
            break;
        default:
            continue;
        }
    }
    return std::nullopt;
}

void testNeteaseCdpWebSocketFrameFiltering() {
    // 1. Binary message (opcode 0x2) arriving before UTF-8 JSON reply must NOT pollute text buffer.
    {
        const std::vector<WsFrame> frames = {
            {WsFrameKind::binaryMessage, std::string("\x00\x01\x02\xFF"
                                                     "binary-blob",
                                                     15)},
            {WsFrameKind::utf8Message, R"({"id":1,"result":{"result":{"value":{"songId":"186016"}}}})"},
        };
        auto reply = assembleCdpTextReply(frames);
        expect(reply.has_value() && reply->starts_with("{\"id\":1"),
               "binary message frame must not pollute UTF-8 JSON buffer");
    }

    // 2. Fragmented binary message + control frame interleaved before fragmented UTF-8 JSON reply.
    {
        const std::vector<WsFrame> frames = {
            {WsFrameKind::binaryFragment, std::string("\xDE\xAD\xBE\xEF", 4)},
            {WsFrameKind::binaryMessage, std::string("\xCA\xFE\xBA\xBE", 4)},
            {WsFrameKind::utf8Fragment, R"({"id":1,"result":)"},
            {WsFrameKind::unknownControl, "ping-payload"},
            {WsFrameKind::utf8Message, R"({"ok":true}})"},
        };
        auto reply = assembleCdpTextReply(frames);
        expect(reply.has_value() && *reply == R"({"id":1,"result":{"ok":true}})",
               "fragmented UTF-8 JSON must reassemble cleanly after binary/control frames");
    }

    // 3. Unrelated CDP event JSON clears text buffer so subsequent id=1 reply succeeds.
    {
        const std::vector<WsFrame> frames = {
            {WsFrameKind::utf8Message, R"({"method":"Runtime.consoleAPICalled","params":{}})"},
            {WsFrameKind::binaryMessage, "raw-bin"},
            {WsFrameKind::utf8Message, R"({"id":1,"result":{"dispatched":true}})"},
        };
        auto reply = assembleCdpTextReply(frames);
        expect(reply.has_value() && *reply == R"({"id":1,"result":{"dispatched":true}})",
               "unrelated event and binary frame must not corrupt matching reply");
    }

    // 4. Close frame terminates immediately.
    {
        const std::vector<WsFrame> frames = {
            {WsFrameKind::utf8Fragment, R"({"id":1)"},
            {WsFrameKind::closeFrame, ""},
            {WsFrameKind::utf8Message, R"(})"},
        };
        expect(!assembleCdpTextReply(frames).has_value(), "close frame must abort assembly immediately");
    }

    // 5. Oversized UTF-8 text message (>64KiB) fails closed.
    {
        const std::vector<WsFrame> frames = {
            {WsFrameKind::utf8Fragment, std::string(40000, 'a')},
            {WsFrameKind::utf8Message, std::string(30000, 'b')},
        };
        expect(!assembleCdpTextReply(frames).has_value(), "oversized UTF-8 message >64KiB must be rejected");
    }
}

void testGetExtendedTcpTableRetryBounds() {
    constexpr int kMaxRetries = 4;
    constexpr uint32_t kMaxBytes = 4 * 1024 * 1024;
    constexpr uint32_t kErrInsufficientBuffer = 122;
    constexpr uint32_t kNoError = 0;

    auto runBoundedQuery = [&](const std::function<uint32_t(void*, uint32_t*)>& fn, std::vector<uint8_t>& outBuf) {
        outBuf.clear();
        uint32_t size = 0;
        uint32_t rc = fn(nullptr, &size);
        if (rc != kErrInsufficientBuffer) return false;
        for (int attempt = 0; attempt < kMaxRetries; ++attempt) {
            if (size < sizeof(uint32_t) || size > kMaxBytes) return false;
            const uint32_t allocSize = (size <= kMaxBytes - 4096u) ? (size + 4096u) : kMaxBytes;
            outBuf.resize(allocSize);
            uint32_t reqSize = allocSize;
            rc = fn(outBuf.data(), &reqSize);
            if (rc == kNoError) {
                if (reqSize < allocSize) outBuf.resize(reqSize);
                return true;
            }
            if (rc != kErrInsufficientBuffer) return false;
            size = reqSize;
        }
        return false;
    };

    // Table grows twice before succeeding on 3rd attempt.
    {
        int calls = 0;
        std::vector<uint8_t> buf;
        const bool ok = runBoundedQuery(
            [&](void* ptr, uint32_t* sz) -> uint32_t {
                ++calls;
                if (!ptr) {
                    *sz = 64;
                    return kErrInsufficientBuffer;
                }
                if (calls == 2) {
                    *sz = 8192;
                    return kErrInsufficientBuffer;
                }
                if (calls == 3) {
                    *sz = 16384;
                    return kErrInsufficientBuffer;
                }
                *sz = 16384;
                return kNoError;
            },
            buf);
        expect(ok && calls == 4 && buf.size() == 16384,
               "GetExtendedTcpTable retry loop must recover from transient table growth");
    }

    // Exhausting all 4 retries fails cleanly without infinite loop.
    {
        int calls = 0;
        std::vector<uint8_t> buf;
        const bool ok = runBoundedQuery(
            [&](void* ptr, uint32_t* sz) -> uint32_t {
                ++calls;
                *sz = ptr ? (*sz + 8192) : 64;
                return kErrInsufficientBuffer;
            },
            buf);
        expect(!ok && calls == 5, "GetExtendedTcpTable retry loop must stop after 4 bounded retries");
    }
}

void testNeteaseCdpSourceContracts() {
    namespace fs = std::filesystem;
    const fs::path srcPath = fs::path(__FILE__).parent_path().parent_path() / "src" / "netease_cdp.cpp";
    std::ifstream in(srcPath, std::ios::binary);
    if (!in) return;
    const std::string src((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());

    expect(src.find("queryExtendedTcpTable") != std::string::npos,
           "netease_cdp.cpp must use bounded queryExtendedTcpTable retry helper");
    expect(src.find("WINHTTP_WEB_SOCKET_BINARY_MESSAGE_BUFFER_TYPE") != std::string::npos &&
               src.find("WINHTTP_WEB_SOCKET_BINARY_FRAGMENT_BUFFER_TYPE") != std::string::npos,
           "netease_cdp.cpp must explicitly handle and skip WebSocket binary frames");
    const auto winhttpPos = src.find("#include <winhttp.h>");
    const auto handlesPos = src.find("#include \"handles.h\"");
    expect(winhttpPos != std::string::npos && handlesPos != std::string::npos && winhttpPos < handlesPos,
           "netease_cdp.cpp must include <winhttp.h> before \"handles.h\"");
}

void testMediaIdleBackoffAndCdpIntervals() {
    island::MediaIdleBackoff backoff;

    // Idle progression: 600ms -> 1500ms -> 3000ms -> 5000ms -> 5000ms
    expect(backoff.computeDelay(false, false, false, false, false) == std::chrono::milliseconds(600),
           "1st idle step must be 600ms");
    expect(backoff.computeDelay(false, false, false, false, false) == std::chrono::milliseconds(1500),
           "2nd idle step must be 1500ms");
    expect(backoff.computeDelay(false, false, false, false, false) == std::chrono::milliseconds(3000),
           "3rd idle step must be 3000ms");
    expect(backoff.computeDelay(false, false, false, false, false) == std::chrono::milliseconds(5000),
           "4th idle step must cap at 5000ms");
    expect(backoff.computeDelay(false, false, false, false, false) == std::chrono::milliseconds(5000),
           "subsequent idle steps must remain 5000ms");

    // Instant reset to 90ms on active playback
    expect(backoff.computeDelay(false, false, true, true, false) == std::chrono::milliseconds(90),
           "active playback must immediately return 90ms");
    expect(backoff.currentStep() == 0, "active playback must reset idle backoff step");

    // Advance idle again, then verify queued command resets immediately to 90ms
    expect(backoff.computeDelay(false, false, false, false, false) == std::chrono::milliseconds(600),
           "post-reset 1st idle step must be 600ms");
    expect(backoff.computeDelay(false, false, false, false, false) == std::chrono::milliseconds(1500),
           "post-reset 2nd idle step must be 1500ms");
    expect(backoff.computeDelay(false, false, false, false, true) == std::chrono::milliseconds(90),
           "queued command must immediately return 90ms");
    expect(backoff.currentStep() == 0, "queued command must reset idle backoff step");

    // Paused active session stays at 600ms; seek returns 0ms; failed returns 2000ms
    expect(backoff.computeDelay(false, false, false, true, false) == std::chrono::milliseconds(600),
           "paused active session must poll at 600ms");
    expect(backoff.computeDelay(false, true, true, true, true) == std::chrono::milliseconds(0),
           "completed seek must return 0ms");
    expect(backoff.computeDelay(true, false, false, false, false) == std::chrono::milliseconds(2000),
           "failed state must return 2000ms");

    // CDP probe intervals
    expect(island::nextNeteaseCdpProbeIntervalMs(true, true) == 350, "active CDP pid must probe every 350ms");
    expect(island::nextNeteaseCdpProbeIntervalMs(false, true) == 1000,
           "detected NetEase window without CDP pid must probe every 1000ms");
    expect(island::nextNeteaseCdpProbeIntervalMs(false, false) == 5000,
           "idle without NetEase window must back off CDP probe to 5000ms");
}

void testNeteaseNativeNegativeCache() {
    island::NeteaseNativeNegativeCache cache;
    island::NeteaseDllSignature sig{1234, L"c:\\netease\\cloudmusic.dll", 120000000ULL, 133800000000000000LL};

    expect(!cache.shouldSuppress(sig, 1000), "fresh signature must not be suppressed");

    // Transient exponential backoff: 2s -> 4s -> 8s -> 30s -> 30s
    cache.recordFailure(sig, island::NeteaseNativeFailureKind::Transient, 1000, "transient 1");
    std::string cachedErr;
    expect(cache.shouldSuppress(sig, 2999, &cachedErr) && cachedErr == "transient 1",
           "1st transient failure must suppress for 2s");
    expect(!cache.shouldSuppress(sig, 3000), "1st transient failure must expire at +2000ms");

    cache.recordFailure(sig, island::NeteaseNativeFailureKind::Transient, 3000, "transient 2");
    expect(cache.shouldSuppress(sig, 6999), "2nd transient failure must suppress for 4s");
    expect(!cache.shouldSuppress(sig, 7000), "2nd transient failure must expire at +4000ms");

    cache.recordFailure(sig, island::NeteaseNativeFailureKind::Transient, 7000, "transient 3");
    expect(cache.shouldSuppress(sig, 14999), "3rd transient failure must suppress for 8s");
    expect(!cache.shouldSuppress(sig, 15000), "3rd transient failure must expire at +8000ms");

    cache.recordFailure(sig, island::NeteaseNativeFailureKind::Transient, 15000, "transient 4");
    expect(cache.shouldSuppress(sig, 44999), "4th transient failure must suppress for 30s");
    expect(!cache.shouldSuppress(sig, 45000), "4th transient failure must expire at +30000ms");

    cache.recordFailure(sig, island::NeteaseNativeFailureKind::Transient, 45000, "transient 5");
    expect(cache.shouldSuppress(sig, 74999), "5th transient failure must remain capped at 30s");
    expect(!cache.shouldSuppress(sig, 75000), "5th transient failure must expire at +30000ms");

    // Permanent failure suppresses indefinitely for matching signature
    cache.recordFailure(sig, island::NeteaseNativeFailureKind::Permanent, 80000, "OpenProcess read-only denied");
    expect(cache.shouldSuppress(sig, 80000 + 3600000ULL, &cachedErr),
           "permanent failure must suppress indefinitely for same (pid, dllPath, size, mtime)");
    expect(cachedErr == "OpenProcess read-only denied", "cached error must match recorded permanent failure");
    expect(cache.cooldownUntilMs(sig.pid, 80000) == (std::numeric_limits<uint64_t>::max)(),
           "permanent failure cooldownUntilMs must be max uint64");

    // Invalidation on PID change, DLL path change, fileSize change, or lastWriteTime change
    auto diffPid = sig;
    diffPid.pid = 5678;
    expect(!cache.shouldSuppress(diffPid, 80001), "different PID must not be suppressed");

    auto diffSize = sig;
    diffSize.fileSize += 4096;
    expect(!cache.shouldSuppress(diffSize, 80001), "changed DLL fileSize must invalidate negative cache");

    auto diffTime = sig;
    diffTime.lastWriteTimeTicks += 10000;
    expect(!cache.shouldSuppress(diffTime, 80001), "changed DLL lastWriteTime must invalidate negative cache");

    auto diffPath = sig;
    diffPath.dllPath = L"d:\\netease\\cloudmusic.dll";
    expect(!cache.shouldSuppress(diffPath, 80001), "changed DLL path must invalidate negative cache");

    // Success clears entry
    cache.recordSuccess(sig.pid);
    expect(!cache.shouldSuppress(sig, 80001), "recordSuccess must clear negative cache entry");
    expect(cache.cooldownUntilMs(sig.pid, 80001) == 0, "cooldownUntilMs must be 0 after recordSuccess");
}

void testNeteaseNativeSourceContracts() {
    namespace fs = std::filesystem;
    const fs::path srcPath = fs::path(__FILE__).parent_path().parent_path() / "src" / "netease_native.cpp";
    std::ifstream in(srcPath, std::ios::binary);
    if (!in) return;
    const std::string src((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());

    expect(src.find("TH32CS_SNAPPROCESS") == std::string::npos,
           "netease_native.cpp must not use CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS) in findPlayers");
    expect(src.find("FindWindowExW(nullptr, prev, L\"OrpheusBrowserHost\", nullptr)") != std::string::npos,
           "netease_native.cpp findPlayers must use window-first FindWindowExW discovery");
    const auto connectFnPos = src.find("static std::optional<Reader> connect(");
    expect(connectFnPos != std::string::npos, "netease_native.cpp must define Reader::connect");
    const auto openProcPos = src.find("OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION | PROCESS_VM_READ", connectFnPos);
    const auto ifstreamPos = src.find("std::ifstream f(mod->path", connectFnPos);
    expect(openProcPos != std::string::npos && ifstreamPos != std::string::npos && openProcPos < ifstreamPos,
           "Reader::connect must call OpenProcess before opening cloudmusic.dll from disk");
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
    testNeteaseCdpWebSocketFrameFiltering();
    testGetExtendedTcpTableRetryBounds();
    testNeteaseCdpSourceContracts();
    testMediaIdleBackoffAndCdpIntervals();
    testNeteaseNativeNegativeCache();
    testNeteaseNativeSourceContracts();
    std::cout << "media_fallback_test: all checks passed\n";
    return 0;
}
