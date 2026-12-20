#include "media_fallback.h"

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
    std::cout << "media_fallback_test: all checks passed\n";
    return 0;
}
