#include "media.h"
#include "media_fallback.h"
#include "media_probe_policy.h"
#include <winhttp.h>
#include "handles.h"
#include "lyrics.h"
#include "online_lyrics.h"
#include "qq_transport.h"
#include "netease_cdp.h"
#include "netease_native.h"
#include "netease_window.h"
#include "sources.h"
#include <wincodec.h>
#include <wrl/client.h>
#include <winrt/Windows.Foundation.Collections.h>
#include <winrt/Windows.Media.Control.h>
#include <winrt/Windows.Storage.Streams.h>
#include <chrono>
#include <cwctype>

namespace island {
namespace {
using namespace winrt::Windows::Media::Control;
using namespace winrt::Windows::Storage::Streams;
using namespace std::chrono_literals;
using Microsoft::WRL::ComPtr;
using Session = GlobalSystemMediaTransportControlsSession;
using Manager = GlobalSystemMediaTransportControlsSessionManager;
using Status = GlobalSystemMediaTransportControlsSessionPlaybackStatus;
using Clock = std::chrono::steady_clock;

template <class Operation> auto awaitResult(const Operation& operation) {
    if (operation.wait_for(750ms) == winrt::Windows::Foundation::AsyncStatus::Started) {
        operation.Cancel();
        winrt::throw_hresult(HRESULT_FROM_WIN32(ERROR_TIMEOUT));
    }
    return operation.GetResults();
}

std::shared_ptr<Artwork> decodeBytes(const uint8_t* data, uint32_t count) {
    if (!data || !count || count > 4 * 1024 * 1024) return {};
    ComPtr<IWICImagingFactory> wic;
    ComPtr<IWICStream> source;
    ComPtr<IWICBitmapDecoder> decoder;
    ComPtr<IWICBitmapFrameDecode> image;
    ComPtr<IWICBitmapScaler> scaler;
    ComPtr<IWICFormatConverter> converter;
    constexpr UINT side = Artwork::side;
    UINT width{}, height{};
    if (FAILED(CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&wic))) ||
        FAILED(wic->CreateStream(&source)) || FAILED(source->InitializeFromMemory(const_cast<BYTE*>(data), count)) ||
        FAILED(wic->CreateDecoderFromStream(source.Get(), nullptr, WICDecodeMetadataCacheOnDemand, &decoder)) ||
        FAILED(decoder->GetFrame(0, &image)) || FAILED(image->GetSize(&width, &height)) || !width || !height ||
        UINT64(width) * height > 16777216 || FAILED(wic->CreateBitmapScaler(&scaler)) ||
        FAILED(scaler->Initialize(image.Get(), side, side, WICBitmapInterpolationModeFant)) ||
        FAILED(wic->CreateFormatConverter(&converter)) ||
        FAILED(converter->Initialize(scaler.Get(), GUID_WICPixelFormat32bppPBGRA, WICBitmapDitherTypeNone, nullptr, 0,
                                     WICBitmapPaletteTypeCustom)))
        return {};
    auto art = std::make_shared<Artwork>();
    if (FAILED(converter->CopyPixels(nullptr, side * 4, side * side * 4, art->pixels.data()))) return {};
    return art;
}

std::shared_ptr<Artwork> decode(const IRandomAccessStreamReference& thumbnail) {
    if (!thumbnail) return {};
    auto stream = awaitResult(thumbnail.OpenReadAsync());
    const auto length = stream.Size();
    if (!length || length > 4 * 1024 * 1024) return {};
    const auto count = static_cast<uint32_t>(length);
    auto bytes = awaitResult(stream.ReadAsync(Buffer(count), count, InputStreamOptions::None));
    if (bytes.Length() != count) return {};
    return decodeBytes(bytes.data(), count);
}

std::shared_ptr<Artwork> fetchCoverFromUrl(const std::wstring& url) {
    const auto normalized = normalizeTrustedNeteaseCoverUrl(url);
    if (!normalized) return {};
    URL_COMPONENTSW parts{};
    parts.dwStructSize = sizeof(parts);
    wchar_t user[64]{};
    wchar_t pass[64]{};
    wchar_t host[256]{};
    wchar_t path[2048]{};
    parts.lpszUserName = user;
    parts.dwUserNameLength = ARRAYSIZE(user);
    parts.lpszPassword = pass;
    parts.dwPasswordLength = ARRAYSIZE(pass);
    parts.lpszHostName = host;
    parts.dwHostNameLength = ARRAYSIZE(host);
    parts.lpszUrlPath = path;
    parts.dwUrlPathLength = ARRAYSIZE(path);
    if (!WinHttpCrackUrl(normalized->c_str(), static_cast<DWORD>(normalized->size()), 0, &parts)) return {};
    if (parts.dwUserNameLength > 0 || parts.dwPasswordLength > 0) return {};
    if (parts.nScheme != INTERNET_SCHEME_HTTPS || parts.nPort != INTERNET_DEFAULT_HTTPS_PORT) return {};
    if (!isTrustedNeteaseCoverHost(std::wstring_view(host, parts.dwHostNameLength))) return {};

    UniqueWinHttp session(WinHttpOpen(L"DotIsle/5.6.3 CoverFetch", WINHTTP_ACCESS_TYPE_NO_PROXY, WINHTTP_NO_PROXY_NAME,
                                      WINHTTP_NO_PROXY_BYPASS, 0));
    if (!session) return {};
    WinHttpSetTimeouts(session.get(), 600, 600, 800, 1200);
    UniqueWinHttp conn(WinHttpConnect(session.get(), host, parts.nPort, 0));
    if (!conn) return {};
    UniqueWinHttp req(WinHttpOpenRequest(conn.get(), L"GET", path[0] ? path : L"/", nullptr, WINHTTP_NO_REFERER,
                                         WINHTTP_DEFAULT_ACCEPT_TYPES, WINHTTP_FLAG_SECURE));
    if (!req) return {};
    DWORD redirectPolicy = WINHTTP_OPTION_REDIRECT_POLICY_NEVER;
    if (!WinHttpSetOption(req.get(), WINHTTP_OPTION_REDIRECT_POLICY, &redirectPolicy, sizeof(redirectPolicy)))
        return {};
    if (!WinHttpSendRequest(req.get(), WINHTTP_NO_ADDITIONAL_HEADERS, 0, WINHTTP_NO_REQUEST_DATA, 0, 0, 0) ||
        !WinHttpReceiveResponse(req.get(), nullptr))
        return {};

    DWORD status = 0, stSize = sizeof(status);
    WinHttpQueryHeaders(req.get(), WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER, WINHTTP_HEADER_NAME_BY_INDEX,
                        &status, &stSize, WINHTTP_NO_HEADER_INDEX);
    if (status != 200) return {};

    std::vector<uint8_t> bytes;
    constexpr size_t kMaxCoverBytes = 4 * 1024 * 1024;
    while (bytes.size() < kMaxCoverBytes) {
        uint8_t chunk[8192];
        DWORD read = 0;
        if (!WinHttpReadData(req.get(), chunk, sizeof(chunk), &read) || read == 0) break;
        if (bytes.size() + read > kMaxCoverBytes) return {};
        bytes.insert(bytes.end(), chunk, chunk + read);
    }
    if (bytes.empty()) return {};
    return decodeBytes(bytes.data(), static_cast<uint32_t>(bytes.size()));
}

bool sendMediaKey(WORD vk) {
    INPUT inputs[2]{};
    inputs[0].type = INPUT_KEYBOARD;
    inputs[0].ki.wVk = vk;
    inputs[0].ki.dwFlags = KEYEVENTF_EXTENDEDKEY;
    inputs[1].type = INPUT_KEYBOARD;
    inputs[1].ki.wVk = vk;
    inputs[1].ki.dwFlags = KEYEVENTF_EXTENDEDKEY | KEYEVENTF_KEYUP;
    return SendInput(2, inputs, sizeof(INPUT)) == 2;
}

std::optional<ParsedDesktopTrack> scanDesktopPlayerWindows(const MediaPolicy* policy, std::wstring_view pinned) {
    struct Ctx {
        const MediaPolicy* policy;
        std::wstring_view pinned;
        std::optional<ParsedDesktopTrack> best;
        size_t bestPriority = SIZE_MAX;
    } ctx{policy, pinned, std::nullopt, SIZE_MAX};

    EnumWindows(
        [](HWND hwnd, LPARAM lp) -> BOOL {
            auto* c = reinterpret_cast<Ctx*>(lp);
            if (!IsWindowVisible(hwnd)) return TRUE;
            const int len = GetWindowTextLengthW(hwnd);
            if (len <= 0 || len > 512) return TRUE;
            std::wstring title(static_cast<size_t>(len) + 1, L'\0');
            const int copied = GetWindowTextW(hwnd, title.data(), static_cast<int>(title.size()));
            if (copied <= 0) return TRUE;
            title.resize(static_cast<size_t>(copied));

            DWORD pid = 0;
            GetWindowThreadProcessId(hwnd, &pid);
            if (!pid) return TRUE;
            UniqueHandle proc(OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid));
            if (!proc) return TRUE;
            wchar_t path[1024]{};
            DWORD pathLen = ARRAYSIZE(path);
            if (!QueryFullProcessImageNameW(proc.get(), 0, path, &pathLen) || pathLen == 0) return TRUE;

            const std::wstring_view exeView(path, pathLen);
            auto rule = matchDesktopPlayerExe(exeView);
            if (!rule) return TRUE;
            if (c->policy && !c->policy->allows(rule->canonicalSource, c->pinned)) return TRUE;

            size_t priority = kSupportedDesktopPlayers.size();
            for (size_t i = 0; i < kSupportedDesktopPlayers.size(); ++i) {
                if (kSupportedDesktopPlayers[i].exeLower == rule->exeLower) {
                    priority = i;
                    break;
                }
            }
            if (priority >= c->bestPriority) return TRUE;

            if (auto parsed = parseDesktopWindowTitle(exeView, title)) {
                c->best = std::move(parsed);
                c->bestPriority = priority;
                if (priority == 0) return FALSE;
            }
            return TRUE;
        },
        reinterpret_cast<LPARAM>(&ctx));

    return ctx.best;
}

struct Backend {
    const Settings& settings;
    std::shared_ptr<const MediaPolicy> policy;
    Manager manager{nullptr};
    Session active{nullptr};
    const std::wstring pinned = environment(L"DOTISLE_POC_SOURCE");
    std::filesystem::path folder;
    Lyrics lyrics;
    OnlineLyrics online;
    QqTransport qq;
    uint64_t trackGen = 0;
    uint64_t onlineAppliedRevision = 0;
    bool onlineAttempted = false;
    std::wstring onlineRequestedSongId;
    std::wstring sampleAlbum;
    Clock::time_point trackSwitchedAt{};
    int64_t trackStartedUnixMs = 0;
    bool testMode = false;
    double enrichedDuration = 0.0;
    double synthPosition = 0.0;
    Clock::time_point synthAnchor{};
    bool synthActive = false;
    // BrimDeck SMTC 保护：切歌防沿用旧时间轴 + Apple Music 整秒平滑 + Seek 边界 + 浏览器切标签页防抖
    struct SmtcReading {
        int64_t start = 0, end = 0, pos = 0, stamp = 0;
    };
    std::wstring ownerKey;
    std::optional<SmtcReading> lastOwnerReading, blockedOwnerReading;
    std::optional<std::pair<double, double>> wholeSecWindow;
    int64_t minSeekTicks = 0, maxSeekTicks = 0;
    bool hasSeekBounds = false;
    std::optional<Clock::time_point> browserSwapSince;
    std::optional<NeteaseTarget> nativeTarget;
    std::wstring nativeSongId;
    std::wstring prevTrackSongId;
    std::wstring prevTrackTitle;
    double nativePosition = 0.0, nativeDuration = 0.0;
    bool nativePlaying = false;
    ULONGLONG nativeCapturedMs = 0, nextNativeProbe = 0;
    std::wstring qqSongId;
    DWORD cdpPid = 0;
    std::wstring cdpSongId, cdpTitle, cdpArtist, cdpAlbum, cdpCoverUrl;
    bool cdpCanSeek = false;
    bool cdpHasTimeline = false;
    bool cdpPlaying = false;
    double cdpPosition = 0.0, cdpDuration = 0.0;
    ULONGLONG cdpCapturedMs = 0, nextCdpProbe = 0;
    std::wstring lastCoverUrl;
    GsmtcFallbackTracker fallbackTracker;
    std::atomic<bool>* gsmtcAvailablePtr = nullptr;
    std::atomic<bool>* exclusiveAdaptersPtr = nullptr;
    bool fallbackActiveSession = false;
    Playback sample;
    std::shared_ptr<std::atomic<bool>> changed = std::make_shared<std::atomic<bool>>(true);
    Session::MediaPropertiesChanged_revoker listener;
    Clock::time_point nextProperties{}, nextCover{}, missingSince{}, blankSince{};
    double coverVersion = 0;
    int64_t startTicks{}, lastStamp{}, lastPosition{};
    Clock::time_point anchor{};
    bool timed = false;

    explicit Backend(const Settings& server) : settings(server) {
        auto root = environment(L"DOTISLE_POC_MEDIA_DIR");
        folder = std::filesystem::path(root.empty() ? settings.data : root) / L"Lyrics";
        testMode = settings.name.starts_with(L"LyricIsland.Settings.test.");
    }

    unsigned lastSessionCount = 0, lastSessionIndex = 0;
    std::atomic<int>* lockedSlotPtr = nullptr;

    Session select() {
        if (!manager) manager = awaitResult(Manager::RequestAsync());
        const auto current = manager.GetCurrentSession();
        std::vector<Session> valid;
        Session best{nullptr};
        int priority = 5;
        unsigned bestIdx = 0;
        for (const auto& candidate : manager.GetSessions()) {
            try {
                if (!policy->allows(candidate.SourceAppUserModelId(), pinned)) continue;
                auto info = candidate.GetPlaybackInfo();
                if (!info || info.PlaybackStatus() == Status::Closed) continue;
                unsigned idx = static_cast<unsigned>(valid.size());
                valid.push_back(candidate);
                const int rank = info.PlaybackStatus() == Status::Playing ? (candidate == current ? 0 : 1)
                                 : candidate == active                    ? 2
                                 : candidate == current                   ? 3
                                                                          : 4;
                if (rank < priority) {
                    best = candidate;
                    priority = rank;
                    bestIdx = idx;
                }
            } catch (const winrt::hresult_error&) {}
        }
        lastSessionCount = static_cast<unsigned>(valid.size());
        if (lastSessionCount <= 1) {
            if (lockedSlotPtr) lockedSlotPtr->store(-1, std::memory_order_relaxed);
            lastSessionIndex = 0;
            return valid.empty() ? Session{nullptr} : valid.front();
        }
        int locked = lockedSlotPtr ? lockedSlotPtr->load(std::memory_order_relaxed) : -1;
        if (locked >= 0) {
            unsigned slot = static_cast<unsigned>(locked) % lastSessionCount;
            lastSessionIndex = slot;
            return valid[slot];
        }
        lastSessionIndex = bestIdx;
        return best;
    }

    void switchSession(const Session& selected) {
        listener.revoke();
        online.cancel();
        ++trackGen;
        onlineAppliedRevision = 0;
        onlineAttempted = false;
        onlineRequestedSongId.clear();
        sampleAlbum.clear();
        trackSwitchedAt = Clock::now();
        trackStartedUnixMs =
            std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::system_clock::now().time_since_epoch())
                .count();
        enrichedDuration = 0.0;
        synthPosition = 0.0;
        synthActive = false;
        wholeSecWindow.reset();
        hasSeekBounds = false;
        browserSwapSince.reset();
        nativeSongId.clear();
        qqSongId.clear();
        nativeDuration = 0.0;
        nativeCapturedMs = 0;
        cdpSongId.clear();
        cdpCanSeek = false;
        cdpDuration = 0.0;
        active = selected;
        sample = {};
        sample.ready = true;
        lyrics = {};
        timed = false;
        blankSince = {};
        if (!active) return;
        changed->store(true);
        listener =
            active.MediaPropertiesChanged(winrt::auto_revoke, [flag = changed](auto&&, auto&&) { flag->store(true); });
    }

    void loadLyrics() {
        online.cancel();
        ++trackGen;
        onlineAppliedRevision = 0;
        onlineAttempted = false;
        onlineRequestedSongId.clear();
        trackSwitchedAt = Clock::now();
        enrichedDuration = 0.0;
        synthPosition = 0.0;
        synthActive = false;
        if (!nativeSongId.empty() && sample.title != prevTrackTitle) {
            prevTrackSongId = nativeSongId;
        }
        prevTrackTitle = sample.title;
        nativeSongId.clear();
        nativeDuration = 0.0;
        nativeCapturedMs = 0;
        nextNativeProbe = 0;
        qqSongId.clear();
        cdpSongId.clear();
        cdpCanSeek = false;
        cdpDuration = 0.0;
        lyrics = {};
        sample.line.clear();
        sample.translation.clear();
        sample.nextLine.clear();
        for (const auto& path : policy->folders) {
            auto root = std::filesystem::path(path).root_path();
            auto drive = GetDriveTypeW(root.c_str());
            if (drive != DRIVE_FIXED && drive != DRIVE_REMOVABLE && drive != DRIVE_RAMDISK) continue;
            lyrics.load(path, sample.artist, sample.title);
            if (!lyrics.empty()) return;
        }
        lyrics.load(folder, sample.artist, sample.title);
        if (lyrics.empty()) {
            lyrics.loadPlayerCache(sample.artist, sample.title, sample.source, sample.duration, trackStartedUnixMs,
                                   &OnlineLyrics::decodeKrcToEnhancedLrc);
        }
    }

    void metadata(bool force) {
        if (!force && Clock::now() < nextProperties) return;
        nextProperties = Clock::now() + 800ms;
        const auto props = awaitResult(active.TryGetMediaPropertiesAsync());
        if (!props) return;
        std::wstring title = props.Title().c_str(), artist = props.Artist().c_str();
        if (title.empty() && !sample.title.empty()) {
            if (blankSince == Clock::time_point{}) blankSince = Clock::now();
            if (Clock::now() - blankSince < 1500ms) return;
        } else
            blankSince = {};
        if (artist.empty()) artist = props.AlbumArtist().c_str();
        const std::wstring source = active.SourceAppUserModelId().c_str();
        std::wstring album = props.AlbumTitle().c_str();
        // 对照 brimdeck_smtc::artist_album：Apple Music 将「歌手 — 专辑」合写在 artist 中
        {
            std::wstring lowSrc = source;
            for (auto& ch : lowSrc)
                ch = static_cast<wchar_t>(std::towlower(ch));
            if ((lowSrc.contains(L"applemusic") || lowSrc.contains(L"appleinc")) && album.empty()) {
                auto dash = artist.find(L" \u2014 ");
                if (dash != std::wstring::npos && dash > 0) {
                    album = artist.substr(dash + 3);
                    artist = artist.substr(0, dash);
                }
            }
        }
        normalizeMetadata(source, title, artist);
        // 对照 brimdeck_smtc::BrowserSwapGuard：浏览器短暂切标签页 1.5s 防抖
        {
            std::wstring lowSrc = source;
            for (auto& ch : lowSrc)
                ch = static_cast<wchar_t>(std::towlower(ch));
            bool isBrowser = lowSrc.contains(L"chrome") || lowSrc.contains(L"msedge") || lowSrc.contains(L"firefox") ||
                             lowSrc.contains(L"brave") || lowSrc.contains(L"opera") || lowSrc.contains(L"arc");
            if (isBrowser && sample.playing && !sample.title.empty() && title != sample.title) {
                auto tl = active.GetTimelineProperties();
                auto info = active.GetPlaybackInfo();
                bool readPlaying = info && info.PlaybackStatus() == Status::Playing;
                double posSec = tl ? (double(tl.Position().count() - tl.StartTime().count()) / 1e7) : 0.0;
                bool freshSong = readPlaying && (!tl || posSec <= 3.0);
                if (!freshSong) {
                    auto nowTp = Clock::now();
                    if (!browserSwapSince) browserSwapSince = nowTp;
                    if (nowTp - *browserSwapSince < 1500ms) return;
                }
            }
            browserSwapSince.reset();
        }
        auto key = source + L"\n" + title + L"\n" + artist + L"\n" + album;
        bool switched = sample.key != key;
        if (switched) {
            sample = {};
            sample.ready = true;
            sample.key = std::move(key);
            sample.source = source;
            sample.title = std::move(title);
            sample.artist = std::move(artist);
            sampleAlbum = album;
            trackStartedUnixMs = std::chrono::duration_cast<std::chrono::milliseconds>(
                                     std::chrono::system_clock::now().time_since_epoch())
                                     .count();
            wholeSecWindow.reset();
            qqSongId.clear();
            loadLyrics();
            sample.coverVersion = ++coverVersion;
            timed = false;
        }
        if (force || switched || Clock::now() >= nextCover) {
            nextCover = Clock::now() + (sample.artwork ? 15s : 2s);
            try {
                auto art = decode(props.Thumbnail());
                if (art && (!sample.artwork || sample.artwork->pixels != art->pixels)) {
                    sample.artwork = std::move(art);
                    sample.coverVersion = ++coverVersion;
                }
            } catch (const winrt::hresult_error&) {}
        }
    }

    uint16_t cdpPort() const { return policy ? policy->neteaseCdpPort : NeteaseCdp::kDefaultPort; }

    Playback snapshotDesktopFallback(bool force, bool reload) {
        const bool fallbackAllowed = !testMode && hasSupportedDesktopFallbackSource(policy.get(), pinned);
        if (exclusiveAdaptersPtr) exclusiveAdaptersPtr->store(fallbackAllowed, std::memory_order_relaxed);
        if (!fallbackAllowed) {
            sample = {};
            sample.failed = true;
            sample.backend = std::wstring(mediaBackendLabel(MediaBackendKind::unavailable));
            lastSessionCount = 0;
            lastSessionIndex = 0;
            fallbackActiveSession = false;
            return sample;
        }

        struct FallbackTrack {
            MediaBackendKind kind = MediaBackendKind::desktopWindow;
            std::wstring source;
            std::wstring title;
            std::wstring artist;
            std::wstring album;
            std::wstring songId;
            std::wstring coverUrl;
            std::wstring inlineLyric;
            bool playing = false;
            bool hasTimeline = false;
            bool canSeek = false;
            double position = 0.0;
            double duration = 0.0;
            ULONGLONG capturedMs = 0;
        };

        std::optional<FallbackTrack> found;
        ULONGLONG tick = GetTickCount64();

        // 1. 优先尝试网易云音乐（CDP -> 原生只读内存 + 窗口标题）
        if (policy && policy->allows(L"cloudmusic.exe", pinned)) {
            const uint16_t port = cdpPort();
            const bool neteaseWindowPresent = NeteaseNative::hasPlayerWindow();
            if (!neteaseWindowPresent && !cdpPid && !force && nextCdpProbe == 0) {
                nextCdpProbe = tick + kNeteaseCdpIdleBackoffProbeMs;
            }
            if (force || tick >= nextCdpProbe) {
                nextCdpProbe = tick + nextNeteaseCdpProbeIntervalMs(cdpPid != 0, neteaseWindowPresent);
                if (auto pid = NeteaseCdp::findListenerPid(port)) {
                    if (auto tl = NeteaseCdp::readTimeline(*pid, port)) {
                        cdpPid = *pid;
                        cdpSongId = tl->songId;
                        cdpTitle = tl->title;
                        cdpArtist = tl->artist;
                        cdpAlbum = tl->album;
                        cdpCoverUrl = tl->coverUrl;
                        cdpPosition = tl->position;
                        cdpDuration = tl->duration;
                        cdpPlaying = tl->playing;
                        cdpHasTimeline = tl->hasTimeline;
                        cdpCanSeek = tl->controlReady;
                        cdpCapturedMs = tl->capturedMs;
                    } else {
                        cdpCanSeek = false;
                        cdpHasTimeline = false;
                        cdpDuration = 0.0;
                    }
                } else {
                    cdpPid = 0;
                    cdpSongId.clear();
                    cdpTitle.clear();
                    cdpArtist.clear();
                    cdpAlbum.clear();
                    cdpCoverUrl.clear();
                    cdpCanSeek = false;
                    cdpHasTimeline = false;
                    cdpDuration = 0.0;
                }
            }
            tick = GetTickCount64();
            if (cdpPid && !cdpSongId.empty() && !cdpTitle.empty() && tick >= cdpCapturedMs &&
                tick - cdpCapturedMs < 5000) {
                FallbackTrack t;
                t.kind = MediaBackendKind::neteaseCdp;
                t.source = L"cloudmusic.exe";
                t.title = cdpTitle;
                t.artist = cdpArtist;
                t.album = cdpAlbum;
                t.songId = cdpSongId;
                t.coverUrl = cdpCoverUrl;
                t.playing = cdpPlaying;
                t.hasTimeline = cdpHasTimeline && cdpDuration > 0.0;
                t.position = cdpPosition;
                t.duration = cdpDuration;
                t.canSeek = cdpCanSeek || cdpDuration > 0.0;
                t.capturedMs = cdpCapturedMs;
                found = std::move(t);
            }

            if (!found) {
                if (!neteaseWindowPresent) {
                    nativeTarget.reset();
                } else if (force || tick >= nextNativeProbe) {
                    nextNativeProbe = tick + kNeteaseNativeIdleProbeMs;
                    auto acceptNative = [&](const NeteaseNativeSample& ns) -> bool {
                        if (!prevTrackSongId.empty() && ns.songId == prevTrackSongId) return false;
                        nativeSongId = ns.songId;
                        nativePosition = ns.position;
                        nativeDuration = ns.duration;
                        nativePlaying = ns.playing;
                        nativeCapturedMs = ns.capturedMs;
                        return true;
                    };
                    bool readOk = false;
                    if (nativeTarget) {
                        if (auto ns = NeteaseNative::read(*nativeTarget)) {
                            readOk = acceptNative(*ns);
                        }
                    }
                    if (!readOk) {
                        auto players = NeteaseNative::findPlayers();
                        for (const auto& target : players) {
                            if (auto ns = NeteaseNative::read(target)) {
                                nativeTarget = target;
                                if (acceptNative(*ns)) {
                                    readOk = true;
                                    break;
                                }
                            }
                        }
                        if (!readOk && !players.empty()) nativeTarget = players.front();
                        if (players.empty()) nativeTarget.reset();
                    }
                    if (!readOk && nativeTarget) {
                        const ULONGLONG cooldown = NeteaseNative::failureCooldownUntilMs(nativeTarget->pid);
                        if (cooldown > tick) {
                            nextNativeProbe =
                                std::max(nextNativeProbe, std::min(cooldown, tick + kNeteaseNativeCooldownMaxPollMs));
                        }
                    }
                }
                if (nativeTarget) {
                    if (auto meta = NeteaseWindow::metadata(*nativeTarget)) {
                        tick = GetTickCount64();
                        const bool nativeFresh = nativeDuration > 0.0 && !nativeSongId.empty() &&
                                                 tick >= nativeCapturedMs && tick - nativeCapturedMs < 2000;
                        FallbackTrack t;
                        t.kind = nativeFresh ? MediaBackendKind::neteaseNative : MediaBackendKind::desktopWindow;
                        t.source = L"cloudmusic.exe";
                        t.title = meta->first;
                        t.artist = meta->second;
                        if (nativeFresh) {
                            t.songId = nativeSongId;
                            t.playing = nativePlaying;
                            t.hasTimeline = true;
                            t.position = nativePosition;
                            t.duration = nativeDuration;
                            t.capturedMs = nativeCapturedMs;
                            t.canSeek = true;
                        } else {
                            t.playing = true;
                            t.hasTimeline = false;
                            t.canSeek = true;
                        }
                        found = std::move(t);
                    }
                }
            }
        }

        // 2. 尝试 QQ 音乐本地只读管道
        if (!found && policy && policy->allows(L"QQMusic.exe", pinned)) {
            if (auto q = qq.poll(true, GetTickCount64())) {
                FallbackTrack t;
                t.kind = MediaBackendKind::qqTransport;
                t.source = L"QQMusic.exe";
                t.title = q->title;
                t.artist = q->artist;
                t.album = q->album;
                t.songId = q->songId;
                t.inlineLyric = q->lyric;
                t.playing = q->playing;
                t.hasTimeline = q->hasProgress && q->duration > 0.0;
                t.position = q->position;
                t.duration = q->duration;
                t.capturedMs = q->updatedMs;
                t.canSeek = q->duration > 0.0;
                found = std::move(t);
            }
        }

        // 3. 通用桌面播放器窗口标题回退（QQ 音乐 / 酷狗 / 酷我 / Spotify / foobar2000 等）
        if (!found) {
            if (auto parsed = scanDesktopPlayerWindows(policy.get(), pinned)) {
                FallbackTrack t;
                t.kind = MediaBackendKind::desktopWindow;
                t.source = std::move(parsed->source);
                t.title = std::move(parsed->title);
                t.artist = std::move(parsed->artist);
                t.playing = true;
                t.hasTimeline = false;
                found = std::move(t);
            }
        }

        if (!found) {
            sample = {};
            sample.ready = true;
            sample.failed = false;
            sample.backend = std::wstring(mediaBackendLabel(MediaBackendKind::desktopWindow));
            lastSessionCount = 0;
            lastSessionIndex = 0;
            fallbackActiveSession = false;
            return sample;
        }

        normalizeMetadata(found->source, found->title, found->artist);
        const std::wstring key = found->source + L"\n" + found->title + L"\n" + found->artist + L"\n" + found->album;
        const bool switched = sample.key != key;
        if (switched) {
            sample = {};
            sample.ready = true;
            sample.failed = false;
            sample.key = key;
            sample.source = found->source;
            sample.title = found->title;
            sample.artist = found->artist;
            sampleAlbum = found->album;
            lastCoverUrl.clear();
            trackStartedUnixMs = std::chrono::duration_cast<std::chrono::milliseconds>(
                                     std::chrono::system_clock::now().time_since_epoch())
                                     .count();
            loadLyrics();
            sample.coverVersion = ++coverVersion;
            timed = false;
        } else if (reload) {
            loadLyrics();
        }

        sample.ready = true;
        sample.failed = false;
        sample.backend = std::wstring(mediaBackendLabel(found->kind));
        sample.playing = found->playing;
        sample.rate = 1.0;

        if (!found->coverUrl.empty() && found->coverUrl != lastCoverUrl) {
            lastCoverUrl = found->coverUrl;
            if (auto art = fetchCoverFromUrl(found->coverUrl)) {
                sample.artwork = std::move(art);
                sample.coverVersion = ++coverVersion;
            }
        }

        const auto now = Clock::now();
        if (!sample.title.empty() && policy && policy->onlineLyrics) {
            const bool songIdArrived = !found->songId.empty() && found->songId != onlineRequestedSongId;
            if ((!onlineAttempted && (lyrics.empty() || enrichedDuration <= 0.0)) || songIdArrived) {
                onlineAttempted = true;
                onlineRequestedSongId = found->songId;
                ++trackGen;
                onlineAppliedRevision = 0;
                lyrics = {};
                online.request(trackGen, sample.key, sample.source, sample.artist, sample.title, sampleAlbum,
                               found->songId, found->duration > 0.0 ? found->duration : sample.duration, folder);
            } else if (auto res = online.poll(trackGen)) {
                if (res->key == sample.key) {
                    if (res->revision > onlineAppliedRevision && !res->lrc.empty()) {
                        lyrics.parse(res->lrc);
                        onlineAppliedRevision = res->revision;
                    }
                    if (res->durationSeconds > 0.0) enrichedDuration = res->durationSeconds;
                }
            }
        }

        if (found->hasTimeline && found->duration > 0.0) {
            sample.duration = found->duration;
            const ULONGLONG nowTick = GetTickCount64();
            const double extra =
                (found->playing && nowTick >= found->capturedMs) ? (nowTick - found->capturedMs) / 1000.0 : 0.0;
            sample.position = std::clamp(found->position + extra, 0.0, found->duration);
            synthPosition = sample.position;
            synthAnchor = now;
            synthActive = true;
        } else {
            const double fallbackDur = found->duration > 0.0    ? found->duration
                                       : enrichedDuration > 0.0 ? enrichedDuration
                                                                : lyrics.estimatedDuration();
            sample.duration = fallbackDur;
            if (!synthActive) {
                synthActive = true;
                synthAnchor = now;
            } else {
                if (sample.playing) {
                    synthPosition += std::chrono::duration<double>(now - synthAnchor).count();
                }
                synthAnchor = now;
            }
            if (fallbackDur > 0.0) synthPosition = std::clamp(synthPosition, 0.0, fallbackDur);
            sample.position = synthPosition;
        }
        sample.canSeek = found->canSeek || sample.duration > 0.0;

        auto cue = lyrics.at(sample.position + settings.offset.load() / 1000.);
        sample.line = !cue.text.empty() ? std::wstring(cue.text) : found->inlineLyric;
        sample.translation = cue.translation;
        sample.nextLine = cue.next;
        sample.wordStart = cue.start;
        sample.wordEnd = cue.end;
        sample.wordFraction = cue.fraction;
        sample.wordDuration = cue.duration;

        lastSessionCount = 1;
        lastSessionIndex = 0;
        fallbackActiveSession = true;
        return sample;
    }

    Playback snapshot(bool force) {
        auto next = settings.mediaPolicy.load();
        bool reload = policy && policy != next && policy->folders != next->folders;
        force |= policy != next;
        policy = std::move(next);
        if (exclusiveAdaptersPtr) {
            exclusiveAdaptersPtr->store(!testMode && hasSupportedDesktopFallbackSource(policy.get(), pinned),
                                        std::memory_order_relaxed);
        }

        const auto probeNow = Clock::now();
        if (!fallbackTracker.shouldProbeGsmtc(probeNow)) {
            return snapshotDesktopFallback(force, reload);
        }

        Session selected{nullptr};
        try {
            selected = select();
            fallbackTracker.recordGsmtcSuccess();
            if (gsmtcAvailablePtr) gsmtcAvailablePtr->store(true, std::memory_order_relaxed);
            fallbackActiveSession = false;
        } catch (const winrt::hresult_error& error) {
            fallbackTracker.recordGsmtcFailure(static_cast<uint32_t>(error.code()), Clock::now());
            switchSession(nullptr);
            manager = nullptr;
            if (fallbackTracker.enteredFallbackJustNow()) {
                std::fprintf(stderr, "GSMTC unavailable (0x%08lX); switching to desktop player fallback\n",
                             static_cast<unsigned long>(error.code()));
            }
            if (fallbackTracker.inFallbackMode()) {
                if (gsmtcAvailablePtr) gsmtcAvailablePtr->store(false, std::memory_order_relaxed);
                return snapshotDesktopFallback(force, reload);
            }
            throw;
        }
        if (!selected && active && !force) {
            if (missingSince == Clock::time_point{}) missingSince = Clock::now();
            if (Clock::now() - missingSince < 900ms) return sample;
        }
        missingSince = {};
        if (active != selected)
            switchSession(selected);
        else if (active && reload)
            loadLyrics();
        sample.ready = true;
        sample.failed = false;
        sample.backend = std::wstring(mediaBackendLabel(MediaBackendKind::gsmtc));
        if (!active) {
            bool allowQq = !testMode && pinned.empty() && policy && policy->allows(L"QQMusic.exe", pinned);
            if (auto q = qq.poll(allowQq, GetTickCount64())) {
                std::wstring qKey = L"QQMusic.exe\n" + q->title + L"\n" + q->artist + L"\n" + q->album;
                bool switched = sample.key != qKey;
                if (switched) {
                    sample = {};
                    sample.ready = true;
                    sample.source = L"QQMusic.exe";
                    sample.backend = std::wstring(mediaBackendLabel(MediaBackendKind::qqTransport));
                    sample.title = q->title;
                    sample.artist = q->artist;
                    sample.key = qKey;
                    sampleAlbum = q->album;
                    qqSongId = q->songId;
                    loadLyrics();
                }
                sample.backend = std::wstring(mediaBackendLabel(MediaBackendKind::qqTransport));
                sample.playing = q->playing;
                sample.rate = 1.0;
                sample.duration = q->duration;
                sample.position =
                    q->hasProgress
                        ? std::clamp(q->position + (q->playing ? (GetTickCount64() - q->updatedMs) / 1000.0 : 0.0), 0.0,
                                     q->duration > 0 ? q->duration : 86400.0)
                        : 0.0;
                if (!q->songId.empty()) qqSongId = q->songId;
                if (!sample.title.empty() && policy && policy->onlineLyrics) {
                    if ((lyrics.empty() && !onlineAttempted) ||
                        (!qqSongId.empty() && qqSongId != onlineRequestedSongId)) {
                        onlineAttempted = true;
                        onlineRequestedSongId = qqSongId;
                        ++trackGen;
                        onlineAppliedRevision = 0;
                        online.request(trackGen, sample.key, sample.source, sample.artist, sample.title, sampleAlbum,
                                       qqSongId, sample.duration, folder);
                    } else if (onlineAttempted) {
                        if (auto res = online.poll(trackGen)) {
                            if (res->key == sample.key && res->revision > onlineAppliedRevision && !res->lrc.empty()) {
                                lyrics.parse(res->lrc);
                                onlineAppliedRevision = res->revision;
                            }
                        }
                    }
                }
                auto cue = lyrics.at(sample.position + settings.offset.load() / 1000.);
                sample.line = !cue.text.empty() ? std::wstring(cue.text) : q->lyric;
                sample.translation = cue.translation;
                sample.nextLine = cue.next;
                sample.wordStart = cue.start;
                sample.wordEnd = cue.end;
                sample.wordFraction = cue.fraction;
                sample.wordDuration = cue.duration;
            }
            return sample;
        }
        if (changed->exchange(false)) force = true;
        metadata(force);
        auto info = active.GetPlaybackInfo();
        if (!info) return sample;
        bool playing = info.PlaybackStatus() == Status::Playing;
        const auto speed = info.PlaybackRate();
        double rate = speed ? speed.Value() : 1.;
        if (!std::isfinite(rate) || rate < 0 || rate > 32) rate = 1.;
        auto timeline = active.GetTimelineProperties();
        sample.canSeek = false;
        const auto now = Clock::now();
        bool hasGsmtcTimeline = false;
        hasSeekBounds = false;
        if (timeline) {
            startTicks = timeline.StartTime().count();
            int64_t endTicks = timeline.EndTime().count();
            int64_t minSeek = timeline.MinSeekTime().count();
            int64_t maxSeek = timeline.MaxSeekTime().count();
            if (endTicks <= startTicks && maxSeek > startTicks) endTicks = maxSeek;
            auto stamp = timeline.LastUpdatedTime().time_since_epoch().count();
            auto position = timeline.Position().count();
            double tlDur = std::clamp((double(endTicks) - startTicks) / 1e7, 0., 86400.);
            if (tlDur > 0.0 && startTicks >= 0) {
                // 对照 brimdeck_smtc::TimelineOwnership：切歌瞬间拦截沿用上一首歌的非零旧时间轴
                SmtcReading reading{startTicks, endTicks, position, stamp};
                auto sameReading = [](const SmtcReading& a, const SmtcReading& b) {
                    return a.start == b.start && a.end == b.end && a.pos == b.pos && a.stamp == b.stamp;
                };
                if (ownerKey != sample.key) {
                    ownerKey = sample.key;
                    if (lastOwnerReading && lastOwnerReading->pos > lastOwnerReading->start &&
                        sameReading(*lastOwnerReading, reading)) {
                        blockedOwnerReading = *lastOwnerReading;
                    } else {
                        blockedOwnerReading.reset();
                    }
                }
                lastOwnerReading = reading;
                bool accepted = !(blockedOwnerReading && sameReading(*blockedOwnerReading, reading));
                if (accepted) {
                    blockedOwnerReading.reset();
                    hasGsmtcTimeline = true;
                    sample.duration = tlDur;
                    minSeekTicks = std::clamp(minSeek, startTicks, endTicks);
                    maxSeekTicks = std::clamp(maxSeek > startTicks ? maxSeek : endTicks, startTicks, endTicks);
                    hasSeekBounds = (minSeekTicks < maxSeekTicks);
                    if (!timed || lastStamp != stamp || lastPosition != position || sample.playing != playing ||
                        sample.rate != rate) {
                        timed = true;
                        lastStamp = stamp;
                        lastPosition = position;
                        anchor = now;
                    }
                    int64_t relTicks = position - startTicks;
                    double baseSec = double(relTicks) / 1e7;
                    // 对照 brimdeck_smtc::WholeSecondClock：Apple Music 等整秒报告平滑
                    if (playing && rate == 1.0 && (relTicks % 10000000LL) == 0 && stamp > 0) {
                        double stampSec = double(stamp) / 1e7;
                        double latest = stampSec - baseSec;
                        double earliest = latest - 1.0;
                        if (wholeSecWindow && wholeSecWindow->first < latest && earliest < wholeSecWindow->second) {
                            wholeSecWindow->first = std::max(wholeSecWindow->first, earliest);
                            wholeSecWindow->second = std::min(wholeSecWindow->second, latest);
                        } else {
                            wholeSecWindow = std::make_pair(earliest, latest);
                        }
                        baseSec = std::clamp(latest + baseSec - (wholeSecWindow->first + wholeSecWindow->second) * 0.5,
                                             0.0, sample.duration);
                    } else {
                        wholeSecWindow.reset();
                    }
                    double elapsed = playing ? std::chrono::duration<double>(now - anchor).count() * rate : 0.;
                    sample.position = std::clamp(baseSec + elapsed, 0., sample.duration);
                    auto controls = info.Controls();
                    sample.canSeek = controls && controls.IsPlaybackPositionEnabled();
                }
            }
        }

        // QQ 音乐在 SMTC 会话存在时并行读取本地管道，补齐精确 qq:mid/qqid 与实时进度
        bool isQq =
            !sample.source.empty() && (sample.source.contains(L"QQMusic") || sample.source.contains(L"qqmusic"));
        bool usedQqTimeline = false;
        if (isQq && !testMode && pinned.empty()) {
            if (auto q = qq.poll(true, GetTickCount64())) {
                if (!q->songId.empty()) qqSongId = q->songId;
                if (!hasGsmtcTimeline && q->hasProgress && q->duration > 0.0) {
                    usedQqTimeline = true;
                    sample.duration = q->duration;
                    double extra = q->playing ? (GetTickCount64() - q->updatedMs) / 1000.0 * rate : 0.0;
                    sample.position = std::clamp(q->position + extra, 0.0, q->duration);
                }
            }
        }

        // 网易云免参数原生只读时间轴（PE/RTTI + ReadProcessMemory）+ 后台窗口拖动，CDP 作为兜底
        bool isNetease =
            !sample.source.empty() && (sample.source.contains(L"cloudmusic") || sample.source.contains(L"CloudMusic") ||
                                       sample.source.contains(L"Netease") || sample.source.contains(L"netease"));
        bool usedNeteaseTimeline = false;
        if (isNetease && !testMode && pinned.empty()) {
            ULONGLONG tick = GetTickCount64();
            if (tick >= nextNativeProbe) {
                nextNativeProbe = tick + kNeteaseNativeActiveProbeMs;
                auto acceptNative = [&](const NeteaseNativeSample& ns) -> bool {
                    // 切歌瞬间底层 AudioPlayInfo 可能短暂滞后 GSMTC 100~400ms：严禁把上一首歌的 songId 串给新歌！
                    if (!prevTrackSongId.empty() && ns.songId == prevTrackSongId) return false;
                    nativeSongId = ns.songId;
                    nativePosition = ns.position;
                    nativeDuration = ns.duration;
                    nativePlaying = ns.playing;
                    nativeCapturedMs = ns.capturedMs;
                    return true;
                };
                bool readOk = false;
                if (nativeTarget) {
                    if (auto ns = NeteaseNative::read(*nativeTarget)) {
                        readOk = acceptNative(*ns);
                    }
                }
                if (!readOk) {
                    auto players = NeteaseNative::findPlayers();
                    for (const auto& t : players) {
                        if (auto ns = NeteaseNative::read(t)) {
                            nativeTarget = t;
                            if (acceptNative(*ns)) {
                                readOk = true;
                                break;
                            }
                        }
                    }
                    if (!readOk && !players.empty()) nativeTarget = players.front();
                    if (players.empty()) nativeTarget.reset();
                }
                if (!readOk && nativeTarget) {
                    const ULONGLONG cooldown = NeteaseNative::failureCooldownUntilMs(nativeTarget->pid);
                    if (cooldown > tick) {
                        nextNativeProbe =
                            std::max(nextNativeProbe, std::min(cooldown, tick + kNeteaseNativeCooldownMaxPollMs));
                    }
                }
            }
            // Both readers timestamp their result after I/O. Compare against time after the read.
            tick = GetTickCount64();
            if (nativeDuration > 0.0 && !nativeSongId.empty() && tick >= nativeCapturedMs &&
                tick - nativeCapturedMs < 2000) {
                usedNeteaseTimeline = true;
                sample.duration = nativeDuration;
                playing = nativePlaying;
                double extra = playing ? (tick - nativeCapturedMs) / 1000.0 * rate : 0.0;
                sample.position = std::clamp(nativePosition + extra, 0.0, nativeDuration);
                sample.canSeek = true;
            }
            if (!usedNeteaseTimeline && tick >= nextCdpProbe) {
                nextCdpProbe = tick + 1000;
                const uint16_t port = cdpPort();
                if (auto pid = NeteaseCdp::findListenerPid(port)) {
                    if (auto tl = NeteaseCdp::readTimeline(*pid, port); tl && tl->hasTimeline) {
                        cdpPid = *pid;
                        cdpSongId = tl->songId;
                        cdpPosition = tl->position;
                        cdpDuration = tl->duration;
                        cdpCanSeek = tl->controlReady;
                        cdpHasTimeline = tl->hasTimeline;
                        cdpCapturedMs = tl->capturedMs;
                    } else {
                        cdpCanSeek = false;
                        cdpHasTimeline = false;
                        cdpDuration = 0.0;
                    }
                } else {
                    cdpPid = 0;
                    cdpSongId.clear();
                    cdpCanSeek = false;
                    cdpHasTimeline = false;
                    cdpDuration = 0.0;
                }
            }
            tick = GetTickCount64();
            if (!usedNeteaseTimeline && cdpDuration > 0.0 && !cdpSongId.empty() && tick >= cdpCapturedMs &&
                tick - cdpCapturedMs < 5000) {
                usedNeteaseTimeline = true;
                sample.duration = cdpDuration;
                double extra = playing ? (tick - cdpCapturedMs) / 1000.0 * rate : 0.0;
                sample.position = std::clamp(cdpPosition + extra, 0.0, cdpDuration);
                sample.canSeek = cdpCanSeek;
            }
        }

        // 在线歌词按原版 taskbar.rs 顺序链触发；网易云/QQ 音乐优先携带精确 song_id 直取不串歌
        if (!sample.title.empty() && !testMode && policy && policy->onlineLyrics) {
            const std::wstring currentSongId =
                isNetease ? (!nativeSongId.empty() ? nativeSongId : cdpSongId) : (isQq ? qqSongId : std::wstring{});
            const bool songIdArrived = !currentSongId.empty() && currentSongId != onlineRequestedSongId;
            const bool waitNativeId = isNetease && currentSongId.empty() && (now - trackSwitchedAt < 1200ms);
            if (lyrics.empty() && sample.duration > 0.0 && !onlineAttempted) {
                // 当时长刚就绪时再补查一次 Apple Music TTML 本地缓存
                lyrics.loadPlayerCache(sample.artist, sample.title, sample.source, sample.duration, trackStartedUnixMs,
                                       &OnlineLyrics::decodeKrcToEnhancedLrc);
            }
            if ((!onlineAttempted && !waitNativeId && (lyrics.empty() || enrichedDuration <= 0.0)) || songIdArrived) {
                onlineAttempted = true;
                onlineRequestedSongId = currentSongId;
                ++trackGen;
                onlineAppliedRevision = 0;
                lyrics = {};
                online.request(trackGen, sample.key, sample.source, sample.artist, sample.title, sampleAlbum,
                               currentSongId, sample.duration, folder);
            } else if (auto res = online.poll(trackGen)) {
                if (res->key == sample.key) {
                    if (res->revision > onlineAppliedRevision && !res->lrc.empty()) {
                        lyrics.parse(res->lrc);
                        onlineAppliedRevision = res->revision;
                    }
                    if (res->durationSeconds > 0.0) enrichedDuration = res->durationSeconds;
                }
            }
        }

        // 当 GSMTC 与原生/CDP/QQ 管道均未提供有效时间轴时，使用在线元数据/歌词末行补齐总时长并用本地时钟推进进度
        if (!hasGsmtcTimeline && !usedNeteaseTimeline && !usedQqTimeline) {
            double fallbackDur = enrichedDuration > 0.0 ? enrichedDuration : lyrics.estimatedDuration();
            sample.duration = fallbackDur;
            if (!synthActive) {
                synthActive = true;
                synthAnchor = now;
            } else {
                if (sample.playing) {
                    synthPosition += std::chrono::duration<double>(now - synthAnchor).count() * sample.rate;
                }
                synthAnchor = now;
            }
            if (fallbackDur > 0.0) synthPosition = std::clamp(synthPosition, 0.0, fallbackDur);
            sample.position = synthPosition;
            if (!testMode && pinned.empty() && fallbackDur > 0.0) sample.canSeek = true;
        }
        if (!testMode && pinned.empty() && sample.duration > 0.0) sample.canSeek = true;
        sample.playing = playing;
        sample.rate = rate;
        auto cue = lyrics.at(sample.position + settings.offset.load() / 1000.);
        sample.line = cue.text;
        sample.translation = cue.translation;
        sample.nextLine = cue.next;
        sample.wordStart = cue.start;
        sample.wordEnd = cue.end;
        sample.wordFraction = cue.fraction;
        sample.wordDuration = cue.duration;
        if (sample.line.empty() && !testMode && pinned.empty() && policy && policy->allows(L"QQMusic.exe", pinned)) {
            if (auto q = qq.poll(true, GetTickCount64()); q && !q->lyric.empty() && q->title == sample.title) {
                sample.line = q->lyric;
            }
        } else if (testMode || !pinned.empty()) {
            qq.disconnect();
        }
        return sample;
    }

    void refreshNeteaseTimelineAfterSeek() {
        // A posted gesture or accepted seek does not report the position reached by the player.
        nativeCapturedMs = cdpCapturedMs = 0;
        nextNativeProbe = nextCdpProbe = 0;
        wholeSecWindow.reset();
    }

    bool send(Control control, double seconds) {
        if (blankSince != Clock::time_point{}) return false;
        const bool isNetease =
            !sample.source.empty() && (sample.source.contains(L"cloudmusic") || sample.source.contains(L"CloudMusic") ||
                                       sample.source.contains(L"Netease") || sample.source.contains(L"netease"));
        if (!active) {
            if (sample.key.empty() || testMode) return false;
            switch (control) {
            case Control::play:
            case Control::previous:
            case Control::next: {
                const char* actionAscii =
                    control == Control::play ? "play" : (control == Control::previous ? "previous" : "next");
                const wchar_t* actionWide =
                    control == Control::play ? L"play" : (control == Control::previous ? L"previous" : L"next");
                const WORD vk = control == Control::play       ? VK_MEDIA_PLAY_PAUSE
                                : control == Control::previous ? VK_MEDIA_PREV_TRACK
                                                               : VK_MEDIA_NEXT_TRACK;
                if (isNetease && pinned.empty()) {
                    if (cdpPid && NeteaseCdp::control(cdpPid, cdpPort(), actionAscii)) {
                        refreshNeteaseTimelineAfterSeek();
                        return true;
                    }
                    if (!nativeTarget) {
                        auto players = NeteaseNative::findPlayers();
                        if (!players.empty()) nativeTarget = players.front();
                    }
                    if (nativeTarget && NeteaseWindow::invokeControl(*nativeTarget, actionWide)) {
                        refreshNeteaseTimelineAfterSeek();
                        return true;
                    }
                }
                if (sendMediaKey(vk)) {
                    if (isNetease) refreshNeteaseTimelineAfterSeek();
                    return true;
                }
                return false;
            }
            case Control::seek: {
                if (seconds < 0 || (sample.duration > 0 && seconds > sample.duration)) return false;
                if (isNetease && pinned.empty()) {
                    if (!nativeTarget) {
                        auto players = NeteaseNative::findPlayers();
                        if (!players.empty()) nativeTarget = players.front();
                    }
                    if (nativeTarget && sample.duration > 0.0 &&
                        NeteaseWindow::seek(*nativeTarget, seconds, sample.duration)) {
                        refreshNeteaseTimelineAfterSeek();
                        return true;
                    }
                    if (cdpPid && cdpCanSeek && !cdpSongId.empty() &&
                        NeteaseCdp::seek(cdpPid, cdpPort(), cdpSongId, seconds)) {
                        refreshNeteaseTimelineAfterSeek();
                        return true;
                    }
                }
                if (pinned.empty() && sample.duration > 0.0) {
                    synthPosition = seconds;
                    synthAnchor = Clock::now();
                    return true;
                }
                return false;
            }
            default:
                return false;
            }
        }
        switch (control) {
        case Control::play:
            return awaitResult(active.TryTogglePlayPauseAsync());
        case Control::previous:
            return awaitResult(active.TrySkipPreviousAsync());
        case Control::next:
            return awaitResult(active.TrySkipNextAsync());
        case Control::seek: {
            if (seconds < 0 || (sample.duration > 0 && seconds > sample.duration)) return false;
            if (isNetease && !testMode && pinned.empty()) {
                if (!nativeTarget) {
                    auto players = NeteaseNative::findPlayers();
                    if (!players.empty()) nativeTarget = players.front();
                }
                if (nativeTarget && sample.duration > 0.0 &&
                    NeteaseWindow::seek(*nativeTarget, seconds, sample.duration)) {
                    refreshNeteaseTimelineAfterSeek();
                    return true;
                }
                if (cdpPid && cdpCanSeek && !cdpSongId.empty() &&
                    NeteaseCdp::seek(cdpPid, cdpPort(), cdpSongId, seconds)) {
                    refreshNeteaseTimelineAfterSeek();
                    return true;
                }
            }
            auto ticks = std::llround(seconds * 1e7);
            if (startTicks <= INT64_MAX - ticks) {
                int64_t targetTicks = startTicks + ticks;
                if (hasSeekBounds) targetTicks = std::clamp(targetTicks, minSeekTicks, maxSeekTicks);
                if (awaitResult(active.TryChangePlaybackPositionAsync(targetTicks))) {
                    if (isNetease) refreshNeteaseTimelineAfterSeek();
                    return true;
                }
            }
            if (!testMode && pinned.empty()) {
                synthPosition = seconds;
                synthAnchor = Clock::now();
                return true;
            }
            return false;
        }
        default:
            return false;
        }
    }
};
} // namespace

void Media::start(HWND window, const Settings& settings) {
    worker = std::jthread([this, window, &settings](std::stop_token stop) {
        const auto init = RoInitialize(RO_INIT_MULTITHREADED);
        try {
            winrt::check_hresult(init);
            poll(stop, window, settings);
        } catch (...) {
            auto failure = std::make_shared<Playback>();
            failure->failed = true;
            latest.store(failure);
            PostMessageW(window, changed, 0, 0);
        }
        if (SUCCEEDED(init)) RoUninitialize();
    });
}

void Media::suspend(bool active) {
    std::lock_guard lock(mutex);
    suspended = active;
    if (active && !commands.empty()) {
        receipt.store(commands.back().id << 1);
        commands.clear();
    }
    signal.notify_one();
}

uint64_t Media::enqueue(Control control, const Playback& current, double seconds) {
    if (current.key.empty() || (control == Control::seek && (!current.canSeek || !std::isfinite(seconds) ||
                                                             seconds < 0 || seconds > current.duration)))
        return 0;
    std::lock_guard lock(mutex);
    if (suspended || commands.size() >= 8) return 0;
    commands.push_back({++sequence, control, current.key, seconds});
    signal.notify_one();
    return sequence;
}

void Media::cycleSession() {
    int cur = lockedSessionSlot.load(std::memory_order_relaxed);
    lockedSessionSlot.store(cur < 0 ? 1 : (cur + 1), std::memory_order_relaxed);
    signal.notify_one();
}

void Media::poll(std::stop_token stop, HWND window, const Settings& settings) {
    Backend backend(settings);
    backend.lockedSlotPtr = &lockedSessionSlot;
    backend.gsmtcAvailablePtr = &gsmtcAvailable;
    backend.exclusiveAdaptersPtr = &exclusiveAdaptersAvailable;
    unsigned failures{};
    MediaIdleBackoff idleBackoff;
    while (!stop.stop_requested()) {
        Command command{};
        {
            std::unique_lock lock(mutex);
            if (suspended) {
                lock.unlock();
                backend.switchSession(nullptr);
                backend.manager = nullptr;
                lock.lock();
            }
            signal.wait(lock, stop, [&] { return !suspended; });
            if (stop.stop_requested()) break;
            if (!commands.empty()) {
                command = std::move(commands.front());
                commands.pop_front();
            }
        }
        Playback current;
        bool sent = false;
        try {
            current = backend.snapshot(command.id != 0);
            current.sessionCount = backend.lastSessionCount;
            current.sessionIndex = backend.lastSessionIndex;
            failures = 0;
            if (command.id && command.key == current.key && !stop.stop_requested()) {
                try {
                    sent = backend.send(command.control, command.seconds);
                } catch (const winrt::hresult_error&) {}
            }
        } catch (const winrt::hresult_error& error) {
            if (++failures >= 3) {
                if (failures == 3)
                    std::fprintf(stderr, "GSMTC unavailable (0x%08lX)\n", static_cast<unsigned long>(error.code()));
                backend.switchSession(nullptr);
                backend.manager = nullptr;
            }
            current.failed = true;
            current.backend = std::wstring(mediaBackendLabel(MediaBackendKind::unavailable));
        }
        if (command.id) {
            auto previous = receipt.load();
            if ((previous >> 1) < command.id)
                receipt.compare_exchange_strong(previous, (command.id << 1) | uint64_t(sent));
            PostMessageW(window, changed, 0, 0);
        }
        const auto delay =
            idleBackoff.computeDelay(failures >= 3 || current.failed, sent && command.control == Control::seek,
                                     current.playing, !current.key.empty(), command.id != 0);
        auto last = latest.load();
        if ((!last || *last != current) && (!failures || failures >= 3)) {
            latest.store(std::make_shared<Playback>(std::move(current)));
            PostMessageW(window, changed, 0, 0);
        }
        std::unique_lock lock(mutex);
        signal.wait_for(lock, stop, delay, [&] { return suspended || !commands.empty(); });
        if (!commands.empty()) {
            idleBackoff.reset();
        }
    }
}
} // namespace island
