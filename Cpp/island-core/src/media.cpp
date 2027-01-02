#include "media.h"
#include "dotisle_version.h"
#include "media_fallback.h"
#include "media_polling.h"
#include "media_session_core.h"
#include "music_pulse_core.h"
#include "lyrics.h"
#include "online_lyrics.h"
#include "qq_transport.h"
#include "netease_cdp.h"
#include "netease_cover_async.h"
#include "netease_native.h"
#include "netease_window.h"
#include "kugou_native.h"
#include "sources.h"
#include <winhttp.h>
#include "handles.h"
#include <audiopolicy.h>
#include <appmodel.h>
#include <endpointvolume.h>
#include <mmdeviceapi.h>
#include <psapi.h>
#include <wincodec.h>
#include <wrl/client.h>
#include <winrt/Windows.Foundation.Collections.h>
#include <winrt/Windows.Media.h>
#include <winrt/Windows.Media.Control.h>
#include <winrt/Windows.Storage.Streams.h>
#include <chrono>
#include <cwctype>
#include <functional>
#include <system_error>
#include <utility>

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

template<class Operation>
auto awaitResult(const Operation& operation) {
    if (operation.wait_for(750ms)==winrt::Windows::Foundation::AsyncStatus::Started) {
        operation.Cancel();
        winrt::throw_hresult(HRESULT_FROM_WIN32(ERROR_TIMEOUT));
    }
    return operation.GetResults();
}

std::shared_ptr<Artwork> decodeFromBytes(const uint8_t* data, uint32_t count) {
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
        FAILED(decoder->GetFrame(0, &image)) || FAILED(image->GetSize(&width, &height)) ||
        !width || !height || UINT64(width) * height > 16777216 || FAILED(wic->CreateBitmapScaler(&scaler)) ||
        FAILED(scaler->Initialize(image.Get(), side, side, WICBitmapInterpolationModeFant)) ||
        FAILED(wic->CreateFormatConverter(&converter)) || FAILED(converter->Initialize(scaler.Get(),
            GUID_WICPixelFormat32bppPBGRA, WICBitmapDitherTypeNone, nullptr, 0, WICBitmapPaletteTypeCustom))) return {};
    auto art = std::make_shared<Artwork>();
    if (FAILED(converter->CopyPixels(nullptr, side * 4, side * side * 4, art->pixels.data()))) return {};
    return art;
}

std::shared_ptr<Artwork> decode(const IRandomAccessStreamReference& thumbnail) {
    if (!thumbnail) return {};
    auto stream = awaitResult(thumbnail.OpenReadAsync());
    const auto length = stream.Size();
    if (!length || length>4*1024*1024) return {};
    const auto count = static_cast<uint32_t>(length);
    auto bytes = awaitResult(stream.ReadAsync(Buffer(count),count,InputStreamOptions::None));
    if (bytes.Length()!=count) return {};
    return decodeFromBytes(bytes.data(), count);
}

std::shared_ptr<Artwork> downloadTrustedNeteaseCoverWithSession(HINTERNET sharedSession, std::wstring_view url) {
    auto safeUrl = normalizeTrustedNeteaseCoverUrl(url);
    if (!safeUrl) return {};
    URL_COMPONENTSW parts{};
    parts.dwStructSize = sizeof(parts);
    wchar_t hostBuf[256]{};
    wchar_t pathBuf[2048]{};
    parts.lpszHostName = hostBuf;
    parts.dwHostNameLength = ARRAYSIZE(hostBuf);
    parts.lpszUrlPath = pathBuf;
    parts.dwUrlPathLength = ARRAYSIZE(pathBuf);
    if (!WinHttpCrackUrl(safeUrl->c_str(), static_cast<DWORD>(safeUrl->size()), 0, &parts)) return {};
    if (parts.nScheme != INTERNET_SCHEME_HTTPS || parts.nPort != INTERNET_DEFAULT_HTTPS_PORT) return {};

    std::wstring host(parts.lpszHostName, parts.dwHostNameLength);
    std::wstring path(parts.lpszUrlPath, parts.dwUrlPathLength);
    if (path.empty()) path = L"/";

    UniqueWinHttp localSession;
    HINTERNET session = sharedSession;
    if (!session) {
        localSession.reset(WinHttpOpen(L"DotIsle/" DOTISLE_VERSION_WSTR L" CoverFetch", WINHTTP_ACCESS_TYPE_NO_PROXY,
                                       WINHTTP_NO_PROXY_NAME, WINHTTP_NO_PROXY_BYPASS, 0));
        if (!localSession) return {};
        WinHttpSetTimeouts(localSession.get(), 800, 800, 1000, 1500);
        session = localSession.get();
    }
    UniqueWinHttp conn(WinHttpConnect(session, host.c_str(), INTERNET_DEFAULT_HTTPS_PORT, 0));
    if (!conn) return {};
    UniqueWinHttp req(WinHttpOpenRequest(conn.get(), L"GET", path.c_str(), nullptr,
                                         WINHTTP_NO_REFERER, WINHTTP_DEFAULT_ACCEPT_TYPES, WINHTTP_FLAG_SECURE));
    if (!req) return {};
    DWORD noRedirect = WINHTTP_OPTION_REDIRECT_POLICY_NEVER;
    if (!WinHttpSetOption(req.get(), WINHTTP_OPTION_REDIRECT_POLICY, &noRedirect, sizeof(noRedirect))) return {};
    if (!WinHttpSendRequest(req.get(), WINHTTP_NO_ADDITIONAL_HEADERS, 0, WINHTTP_NO_REQUEST_DATA, 0, 0, 0) ||
        !WinHttpReceiveResponse(req.get(), nullptr)) return {};
    DWORD status = 0, stSize = sizeof(status);
    WinHttpQueryHeaders(req.get(), WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER,
                        WINHTTP_HEADER_NAME_BY_INDEX, &status, &stSize, WINHTTP_NO_HEADER_INDEX);
    if (status != 200) return {};

    std::vector<uint8_t> bytes;
    bytes.reserve(65536);
    while (bytes.size() < 4 * 1024 * 1024) {
        uint8_t buf[8192];
        DWORD read = 0;
        if (!WinHttpReadData(req.get(), buf, sizeof(buf), &read) || read == 0) break;
        if (bytes.size() + read > 4 * 1024 * 1024) return {};
        bytes.insert(bytes.end(), buf, buf + read);
    }
    if (bytes.empty()) return {};
    return decodeFromBytes(bytes.data(), static_cast<uint32_t>(bytes.size()));
}

std::wstring processExeNameLower(DWORD pid) {
    if (!pid) return {};
    UniqueHandle proc(OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid));
    if (!proc) return {};
    // 优先使用 1024 宽字符（2 KiB）栈缓冲，避免每次调用清零 64 KiB 栈内存；仅超长路径按需动态扩展
    wchar_t stackBuf[1024]{};
    DWORD len = ARRAYSIZE(stackBuf);
    std::wstring_view pathView;
    std::wstring heapBuf;
    if (QueryFullProcessImageNameW(proc.get(), 0, stackBuf, &len) && len > 0) {
        pathView = std::wstring_view(stackBuf, len);
    } else if (GetLastError() == ERROR_INSUFFICIENT_BUFFER) {
        DWORD cap = 4096;
        while (cap <= 32768) {
            heapBuf.assign(cap, L'\0');
            len = cap;
            if (QueryFullProcessImageNameW(proc.get(), 0, heapBuf.data(), &len) && len > 0) {
                pathView = std::wstring_view(heapBuf.data(), len);
                break;
            }
            if (GetLastError() != ERROR_INSUFFICIENT_BUFFER) return {};
            cap *= 2;
        }
        if (pathView.empty()) return {};
    } else {
        return {};
    }
    return music_pulse::toLowerWideAsciiAndUnicode(music_pulse::extractFileNameView(pathView));
}

bool isProcessAlive(DWORD pid) {
    if (!pid) return false;
    UniqueHandle proc(OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid));
    if (!proc) return false;
    DWORD code = 0;
    return GetExitCodeProcess(proc.get(), &code) != FALSE && code == STILL_ACTIVE;
}

template<class Match, class Visit>
bool visitAudioMeters(IMMDeviceEnumerator& enumerator, Match matches, Visit visit) {
    ComPtr<IMMDeviceCollection> collection;
    if (FAILED(enumerator.EnumAudioEndpoints(eRender, DEVICE_STATE_ACTIVE, &collection)) || !collection) {
        return false;
    }
    UINT devCount = 0;
    if (FAILED(collection->GetCount(&devCount)) || devCount == 0) return false;

    for (UINT d = 0; d < devCount; ++d) {
        ComPtr<IMMDevice> device;
        if (FAILED(collection->Item(d, &device)) || !device) continue;
        ComPtr<IAudioSessionManager2> mgr;
        if (FAILED(device->Activate(__uuidof(IAudioSessionManager2), CLSCTX_ALL, nullptr,
                                    reinterpret_cast<void**>(mgr.GetAddressOf()))) || !mgr) {
            continue;
        }
        ComPtr<IAudioSessionEnumerator> sessionEnum;
        if (FAILED(mgr->GetSessionEnumerator(&sessionEnum)) || !sessionEnum) continue;
        int count = 0;
        if (FAILED(sessionEnum->GetCount(&count)) || count <= 0) continue;

        for (int i = 0; i < count; ++i) {
            ComPtr<IAudioSessionControl> ctrl;
            if (FAILED(sessionEnum->GetSession(i, &ctrl)) || !ctrl) continue;
            AudioSessionState state = AudioSessionStateInactive;
            if (FAILED(ctrl->GetState(&state)) || state != AudioSessionStateActive) continue;

            ComPtr<IAudioSessionControl2> ctrl2;
            if (FAILED(ctrl.As(&ctrl2)) || !ctrl2) continue;
            DWORD sessionPid = 0;
            if (FAILED(ctrl2->GetProcessId(&sessionPid)) || sessionPid == 0) continue;

            if (!matches(sessionPid)) continue;

            ComPtr<IAudioMeterInformation> meter;
            if (SUCCEEDED(ctrl.As(&meter)) && meter && visit(std::move(meter))) return true;
        }
    }
    return false;
}

bool isProcessPlayingAudio(DWORD targetPid, std::wstring_view targetExeLower) {
    ComPtr<IMMDeviceEnumerator> enumerator;
    if (FAILED(CoCreateInstance(__uuidof(MMDeviceEnumerator), nullptr, CLSCTX_ALL, IID_PPV_ARGS(&enumerator)))) return false;
    return visitAudioMeters(*enumerator.Get(), [&](DWORD pid) {
        return pid == targetPid || (!targetExeLower.empty() && processExeNameLower(pid) == targetExeLower);
    }, [](const ComPtr<IAudioMeterInformation>& meter) {
        float peak = 0.f;
        return SUCCEEDED(meter->GetPeakValue(&peak)) && peak > 1e-4f;
    });
}

bool matchesAudioSource(DWORD pid, const music_pulse::ParsedAudioSourceTarget& target) {
    if (target.matchByExe) {
        return music_pulse::matchesParsedAudioSourceExe(target, processExeNameLower(pid));
    }
    UniqueHandle process(OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid));
    if (!process) return false;
    wchar_t appId[256]{};
    UINT32 size = ARRAYSIZE(appId);
    return GetApplicationUserModelId(process.get(), &size, appId) == ERROR_SUCCESS &&
        _wcsicmp(appId, target.rawLower.c_str()) == 0;
}

std::vector<ComPtr<IAudioMeterInformation>> musicMeters(const std::wstring& source,
                                                        IMMDeviceEnumerator* reusableEnumerator = nullptr) {
    std::vector<ComPtr<IAudioMeterInformation>> meters;
    ComPtr<IMMDeviceEnumerator> ownedEnumerator;
    IMMDeviceEnumerator* enumerator = reusableEnumerator;
    if (!enumerator) {
        if (FAILED(CoCreateInstance(__uuidof(MMDeviceEnumerator), nullptr, CLSCTX_ALL, IID_PPV_ARGS(&ownedEnumerator))) ||
            !ownedEnumerator) {
            return meters;
        }
        enumerator = ownedEnumerator.Get();
    }

    // 预解析音频源：空源或通配源 "*" 直接短路绑定系统默认渲染端点，跳过全量会话与 OpenProcess 枚举
    const auto target = music_pulse::parseAudioSourceTarget(source);
    if (!target.isWildcardOrEmpty) {
        visitAudioMeters(*enumerator, [&](DWORD pid) { return matchesAudioSource(pid, target); },
            [&](ComPtr<IAudioMeterInformation> meter) {
                meters.push_back(std::move(meter));
                return false;
            });
    }
    if (meters.empty()) {
        ComPtr<IMMDevice> device;
        ComPtr<IAudioMeterInformation> meter;
        if (SUCCEEDED(enumerator->GetDefaultAudioEndpoint(eRender, eMultimedia, &device)) && device &&
            SUCCEEDED(device->Activate(__uuidof(IAudioMeterInformation), CLSCTX_ALL, nullptr,
                reinterpret_cast<void**>(meter.GetAddressOf()))) && meter) {
            meters.push_back(std::move(meter));
        }
    }
    return meters;
}

HWND findProcessMainWindowByExe(std::wstring_view targetExeLower) {
    struct Ctx {
        std::wstring_view exeLower;
        HWND found = nullptr;
    } ctx{targetExeLower, nullptr};
    EnumWindows([](HWND hwnd, LPARAM lp) -> BOOL {
        auto* c = reinterpret_cast<Ctx*>(lp);
        if (!IsWindowVisible(hwnd)) return TRUE;
        if ((GetWindowLongW(hwnd, GWL_EXSTYLE) & WS_EX_TOOLWINDOW) != 0) return TRUE;
        DWORD pid = 0;
        GetWindowThreadProcessId(hwnd, &pid);
        if (!pid) return TRUE;
        if (processExeNameLower(pid) == c->exeLower) {
            c->found = hwnd;
            return FALSE;
        }
        return TRUE;
    }, reinterpret_cast<LPARAM>(&ctx));
    return ctx.found;
}

struct DesktopWindowCandidate {
    HWND hwnd = nullptr;
    DWORD pid = 0;
    DesktopPlayerKind kind = DesktopPlayerKind::netease;
    std::wstring canonicalSource;
    std::wstring exeLower;
    std::wstring title;
    std::wstring artist;
};

std::vector<DesktopWindowCandidate> enumerateDesktopPlayers(const MediaPolicy* policy, std::wstring_view pinned) {
    struct Ctx {
        const MediaPolicy* policy;
        std::wstring_view pinned;
        std::vector<DesktopWindowCandidate> out;
    } ctx{policy, pinned, {}};

    EnumWindows([](HWND hwnd, LPARAM lp) -> BOOL {
        auto* c = reinterpret_cast<Ctx*>(lp);
        if (!IsWindowVisible(hwnd)) return TRUE;
        if ((GetWindowLongW(hwnd, GWL_EXSTYLE) & WS_EX_TOOLWINDOW) != 0) return TRUE;
        const int len = GetWindowTextLengthW(hwnd);
        if (len <= 0 || len > 512) return TRUE;
        std::wstring rawTitle(static_cast<size_t>(len) + 1, L'\0');
        const int copied = GetWindowTextW(hwnd, rawTitle.data(), len + 1);
        if (copied <= 0) return TRUE;
        rawTitle.resize(static_cast<size_t>(copied));

        DWORD pid = 0;
        GetWindowThreadProcessId(hwnd, &pid);
        if (!pid) return TRUE;
        std::wstring exeLower = processExeNameLower(pid);
        if (exeLower.empty()) return TRUE;

        auto matched = matchDesktopPlayer(exeLower);
        if (!matched) return TRUE;
        if (c->policy && !c->policy->allows(matched->canonicalSource, c->pinned)) return TRUE;

        auto parsed = parseDesktopWindowTitle(matched->kind, rawTitle);
        if (!parsed) return TRUE;

        DesktopWindowCandidate cand;
        cand.hwnd = hwnd;
        cand.pid = pid;
        cand.kind = matched->kind;
        cand.canonicalSource = std::wstring(matched->canonicalSource);
        cand.exeLower = std::move(exeLower);
        cand.title = std::move(parsed->title);
        cand.artist = std::move(parsed->artist);
        c->out.push_back(std::move(cand));
        return TRUE;
    }, reinterpret_cast<LPARAM>(&ctx));
    return ctx.out;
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
    struct SmtcReading { int64_t start = 0, end = 0, pos = 0, stamp = 0; };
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
    ULONGLONG nativeCapturedMs = 0;
    media_polling::ProbeBackoff nativeProbeBackoff{{
        .activeIntervalMs = 120,
        .pausedIntervalMs = 600,
        .failBaseMs = 500,
        .failMaxMs = 5000,
        .absentBaseMs = 1000,
        .absentMaxMs = 10000,
    }};
    media_polling::ProbeBackoff fallbackNativeProbeBackoff{{
        .activeIntervalMs = 250,
        .pausedIntervalMs = 1000,
        .failBaseMs = 500,
        .failMaxMs = 5000,
        .absentBaseMs = 1000,
        .absentMaxMs = 10000,
    }};
    std::optional<KuGouTarget> kugouTarget;
    std::wstring kugouTitle, kugouArtist;
    double kugouPosition = 0.0, kugouDuration = 0.0;
    std::optional<bool> kugouPlaying;
    ULONGLONG kugouCapturedMs = 0;
    media_polling::ProbeBackoff kugouProbeBackoff{{
        .activeIntervalMs = 120,
        .pausedIntervalMs = 600,
        .failBaseMs = 500,
        .failMaxMs = 5000,
        .absentBaseMs = 1000,
        .absentMaxMs = 10000,
    }};
    media_polling::ProbeBackoff fallbackKugouProbeBackoff{{
        .activeIntervalMs = 250,
        .pausedIntervalMs = 1000,
        .failBaseMs = 500,
        .failMaxMs = 5000,
        .absentBaseMs = 1000,
        .absentMaxMs = 10000,
    }};
    std::wstring qqSongId;
    DWORD cdpPid = 0;
    std::wstring cdpSongId;
    std::wstring cdpTitle, cdpArtist, cdpAlbum, cdpCoverUrl, fetchedCdpCoverUrl;
    bool cdpPlaying = false;
    bool cdpHasTimeline = false;
    bool cdpCanSeek = false;
    double cdpPosition = 0.0, cdpDuration = 0.0;
    ULONGLONG cdpCapturedMs = 0;
    media_polling::ProbeBackoff cdpProbeBackoff{{
        .activeIntervalMs = 1000,
        .pausedIntervalMs = 1500,
        .failBaseMs = 1000,
        .failMaxMs = 15000,
        .absentBaseMs = 2000,
        .absentMaxMs = 30000,
    }};
    media_polling::ProbeBackoff fallbackCdpProbeBackoff{{
        .activeIntervalMs = 500,
        .pausedIntervalMs = 1500,
        .failBaseMs = 1000,
        .failMaxMs = 15000,
        .absentBaseMs = 2000,
        .absentMaxMs = 30000,
    }};
    GsmtcFallbackTracker tracker;
    bool forceGsmtcUnavailable = false;
    bool fallbackLogged = false;
    FallbackChannel activeFallbackChannel = FallbackChannel::none;
    HWND fallbackHwnd = nullptr;
    media_polling::ExpiringPidMap lastAudioActiveMs{128, 5000};
    Playback sample;
    std::shared_ptr<std::atomic<bool>> changed = std::make_shared<std::atomic<bool>>(true);
    std::shared_ptr<std::atomic<bool>> wakeAlive = std::make_shared<std::atomic<bool>>(true);
    std::function<void()> onWake;
    Manager::SessionsChanged_revoker sessionsListener;
    Session::MediaPropertiesChanged_revoker listener;
    Session::PlaybackInfoChanged_revoker playbackListener;
    Session::TimelinePropertiesChanged_revoker timelineListener;
    Clock::time_point nextProperties{}, nextCover{}, missingSince{}, blankSince{};
    double coverVersion = 0;
    int64_t startTicks{}, lastStamp{}, lastPosition{};
    Clock::time_point anchor{};
    bool timed = false;
    UniqueWinHttp coverHttpSession;
    media_async::NeteaseCoverAsyncLoader<std::shared_ptr<Artwork>> coverAsync;

    static bool& tlCoverComInitialized() noexcept {
        thread_local bool initialized = false;
        return initialized;
    }

    explicit Backend(const Settings& server)
        : settings(server),
          coverAsync(
              media_async::NeteaseCoverLoaderConfig{/*maxCacheEntries=*/16u, /*failureCooldownMs=*/30'000ULL},
              [this](std::wstring_view url) {
                  return downloadTrustedNeteaseCoverWithSession(coverHttpSession.get(), url);
              },
              [alive = wakeAlive, this]() {
                  if (alive && alive->load(std::memory_order_acquire) && onWake) onWake();
              },
              [this]() {
                  tlCoverComInitialized() = SUCCEEDED(CoInitializeEx(nullptr, COINIT_MULTITHREADED));
                  coverHttpSession.reset(WinHttpOpen(L"DotIsle/" DOTISLE_VERSION_WSTR L" CoverFetch", WINHTTP_ACCESS_TYPE_NO_PROXY,
                                                     WINHTTP_NO_PROXY_NAME, WINHTTP_NO_PROXY_BYPASS, 0));
                  if (coverHttpSession) {
                      WinHttpSetTimeouts(coverHttpSession.get(), 800, 800, 1000, 1500);
                  }
              },
              [this]() {
                  coverHttpSession.reset();
                  if (tlCoverComInitialized()) {
                      tlCoverComInitialized() = false;
                      CoUninitialize();
                  }
              }) {
        auto root = environment(L"DOTISLE_POC_MEDIA_DIR");
        folder = std::filesystem::path(root.empty() ? settings.data : root)/L"Lyrics";
        testMode = settings.name.starts_with(L"LyricIsland.Settings.test.");
        forceGsmtcUnavailable = (environment(L"DOTISLE_FORCE_GSMTC_UNAVAILABLE") == L"1");
    }

    uint16_t cdpPort() const noexcept {
        return policy ? policy->neteaseCdpPort : NeteaseCdp::kDefaultPort;
    }

    unsigned lastSessionCount = 0, lastSessionIndex = 0;
    std::wstring lockedSessionKey;
    bool pendingCycleSession = false;

    void shutdown() {
        if (wakeAlive) wakeAlive->store(false, std::memory_order_release);
        sessionsListener.revoke();
        listener.revoke();
        playbackListener.revoke();
        timelineListener.revoke();
        online.cancel();
        coverAsync.shutdown();
        lastAudioActiveMs.clear();
        active = nullptr;
        manager = nullptr;
        NeteaseWindow::shutdownAttentionGuard();
    }

    void probeGsmtc() {
        if (forceGsmtcUnavailable) {
            winrt::throw_hresult(static_cast<winrt::hresult>(kHrRegdbClassNotReg));
        }
        if (!manager) {
            manager = awaitResult(Manager::RequestAsync());
            if (manager) {
                sessionsListener = manager.SessionsChanged(
                    winrt::auto_revoke,
                    [alive = wakeAlive, wake = onWake](auto&&, auto&&) {
                        if (alive && alive->load(std::memory_order_acquire) && wake) wake();
                    });
            }
        }
    }

    Session select() {
        probeGsmtc();
        const auto current = manager.GetCurrentSession();
        std::vector<Session> valid;
        std::vector<media_session::SessionDescriptor> descriptors;
        for (const auto& candidate : manager.GetSessions()) {
            try {
                if (!policy->allows(candidate.SourceAppUserModelId(),pinned)) continue;
                auto info = candidate.GetPlaybackInfo();
                if (!info || info.PlaybackStatus()==Status::Closed) continue;
                media_session::SessionDescriptor desc;
                desc.sourceAppId = candidate.SourceAppUserModelId().c_str();
                desc.playing = (info.PlaybackStatus() == Status::Playing);
                desc.isCurrent = (candidate == current);
                desc.isActive = (candidate == active);
                valid.push_back(candidate);
                descriptors.push_back(std::move(desc));
            } catch (const winrt::hresult_error&) {}
        }
        media_session::assignStableSessionKeys(descriptors);
        lastSessionCount = static_cast<unsigned>(valid.size());

        const bool cycling = std::exchange(pendingCycleSession, false);
        const auto decision = cycling
            ? media_session::cycleLockedSession(descriptors, lockedSessionKey)
            : media_session::selectSession(descriptors, lockedSessionKey);

        if (decision.lockCleared) {
            lockedSessionKey.clear();
        } else if (!decision.lockedKey.empty()) {
            lockedSessionKey = decision.lockedKey;
        }

        if (decision.selectedIndex < 0 || static_cast<size_t>(decision.selectedIndex) >= valid.size()) {
            lastSessionIndex = 0;
            return Session{nullptr};
        }

        // 切源激活目标播放器时，自动暂停其他正在播放的 SMTC 会话
        for (int pauseIdx : decision.indicesToAutoPause) {
            if (pauseIdx >= 0 && static_cast<size_t>(pauseIdx) < valid.size()) {
                try {
                    (void)awaitResult(valid[static_cast<size_t>(pauseIdx)].TryPauseAsync());
                } catch (const winrt::hresult_error&) {}
            }
        }

        lastSessionIndex = static_cast<unsigned>(decision.selectedIndex);
        return valid[static_cast<size_t>(decision.selectedIndex)];
    }

    void switchSession(const Session& selected) {
        listener.revoke();
        playbackListener.revoke();
        timelineListener.revoke();
        online.cancel();
        ++trackGen;
        coverAsync.cancel(trackGen);
        onlineAttempted = false;
        onlineRequestedSongId.clear();
        sampleAlbum.clear();
        trackSwitchedAt = Clock::now();
        trackStartedUnixMs = std::chrono::duration_cast<std::chrono::milliseconds>(
            std::chrono::system_clock::now().time_since_epoch()).count();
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
        nativeProbeBackoff.reset();
        fallbackNativeProbeBackoff.reset();
        kugouTitle.clear();
        kugouArtist.clear();
        kugouDuration = 0.0;
        kugouPosition = 0.0;
        kugouPlaying.reset();
        kugouCapturedMs = 0;
        kugouProbeBackoff.reset();
        fallbackKugouProbeBackoff.reset();
        cdpSongId.clear();
        cdpTitle.clear();
        cdpArtist.clear();
        cdpAlbum.clear();
        cdpCoverUrl.clear();
        fetchedCdpCoverUrl.clear();
        cdpPlaying = false;
        cdpHasTimeline = false;
        cdpCanSeek = false;
        cdpDuration = 0.0;
        cdpProbeBackoff.reset();
        fallbackCdpProbeBackoff.reset();
        activeFallbackChannel = FallbackChannel::none;
        fallbackHwnd = nullptr;
        active = selected;
        sample = {};
        sample.ready = true;
        sample.backend = L"Windows GSMTC";
        sample.gsmtcAvailable = tracker.gsmtcAvailable();
        sample.fallbackActive = tracker.fallbackActive();
        lyrics = {};
        timed = false;
        blankSince = {};
        if (!active) return;
        changed->store(true);
        listener = active.MediaPropertiesChanged(
            winrt::auto_revoke,
            [flag = changed, alive = wakeAlive, wake = onWake](auto&&, auto&&) {
                flag->store(true);
                if (alive && alive->load(std::memory_order_acquire) && wake) wake();
            });
        playbackListener = active.PlaybackInfoChanged(
            winrt::auto_revoke,
            [alive = wakeAlive, wake = onWake](auto&&, auto&&) {
                if (alive && alive->load(std::memory_order_acquire) && wake) wake();
            });
        timelineListener = active.TimelinePropertiesChanged(
            winrt::auto_revoke,
            [alive = wakeAlive, wake = onWake](auto&&, auto&&) {
                if (alive && alive->load(std::memory_order_acquire) && wake) wake();
            });
    }

    void loadLyrics() {
        online.cancel();
        ++trackGen;
        coverAsync.cancel(trackGen);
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
        nativeProbeBackoff.reset();
        fallbackNativeProbeBackoff.reset();
        kugouTitle.clear();
        kugouArtist.clear();
        kugouDuration = 0.0;
        kugouPosition = 0.0;
        kugouPlaying.reset();
        kugouCapturedMs = 0;
        kugouProbeBackoff.reset();
        fallbackKugouProbeBackoff.reset();
        qqSongId.clear();
        cdpSongId.clear();
        cdpCanSeek = false;
        cdpDuration = 0.0;
        cdpProbeBackoff.reset();
        fallbackCdpProbeBackoff.reset();
        lyrics = {};
        sample.line.clear();
        sample.translation.clear();
        sample.nextLine.clear();
        sample.prevLine.clear();
        sample.prevTranslation.clear();
        sample.nextTranslation.clear();
        for (const auto& path : policy->folders) {
            auto root = std::filesystem::path(path).root_path();
            auto drive = GetDriveTypeW(root.c_str());
            if (drive!=DRIVE_FIXED && drive!=DRIVE_REMOVABLE && drive!=DRIVE_RAMDISK) continue;
            lyrics.load(path,sample.artist,sample.title);
            if (!lyrics.empty()) return;
        }
        lyrics.load(folder,sample.artist,sample.title);
        if (lyrics.empty()) {
            lyrics.loadPlayerCache(sample.artist, sample.title, sample.source,
                                   sample.duration, trackStartedUnixMs, &OnlineLyrics::decodeKrcToEnhancedLrc);
        }
    }

    void metadata(bool force) {
        if (!force && Clock::now()<nextProperties) return;
        nextProperties = Clock::now()+800ms;
        const auto props = awaitResult(active.TryGetMediaPropertiesAsync());
        if (!props) return;
        std::wstring title = props.Title().c_str(), artist = props.Artist().c_str();
        if (title.empty() && !sample.title.empty()) {
            if (blankSince==Clock::time_point{}) blankSince = Clock::now();
            if (Clock::now()-blankSince<1500ms) return;
        } else blankSince = {};
        if (artist.empty()) artist = props.AlbumArtist().c_str();
        const std::wstring source = active.SourceAppUserModelId().c_str();
        std::wstring album = props.AlbumTitle().c_str();
        // 对照 brimdeck_smtc::artist_album：Apple Music 将「歌手 — 专辑」合写在 artist 中
        {
            std::wstring lowSrc = source;
            for (auto& ch : lowSrc) ch = static_cast<wchar_t>(std::towlower(ch));
            if ((lowSrc.find(L"applemusic") != std::wstring::npos || lowSrc.find(L"appleinc") != std::wstring::npos) && album.empty()) {
                auto dash = artist.find(L" \u2014 ");
                if (dash != std::wstring::npos && dash > 0) {
                    album = artist.substr(dash + 3);
                    artist = artist.substr(0, dash);
                }
            }
        }
        normalizeMetadata(source,title,artist);
        // 对照 brimdeck_smtc::BrowserSwapGuard：浏览器短暂切标签页 1.5s 防抖
        {
            std::wstring lowSrc = source;
            for (auto& ch : lowSrc) ch = static_cast<wchar_t>(std::towlower(ch));
            bool isBrowser = lowSrc.find(L"chrome") != std::wstring::npos ||
                             lowSrc.find(L"msedge") != std::wstring::npos ||
                             lowSrc.find(L"firefox") != std::wstring::npos ||
                             lowSrc.find(L"brave") != std::wstring::npos ||
                             lowSrc.find(L"opera") != std::wstring::npos ||
                             lowSrc.find(L"arc") != std::wstring::npos;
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
        auto key = source+L"\n"+title+L"\n"+artist+L"\n"+album;
        bool switched = sample.key!=key;
        if (switched) {
            sample = {};
            sample.ready = true;
            sample.key = std::move(key);
            sample.source = source;
            sample.title = std::move(title);
            sample.artist = std::move(artist);
            sampleAlbum = album;
            trackStartedUnixMs = std::chrono::duration_cast<std::chrono::milliseconds>(
                std::chrono::system_clock::now().time_since_epoch()).count();
            wholeSecWindow.reset();
            qqSongId.clear();
            loadLyrics();
            sample.coverVersion = ++coverVersion;
            timed = false;
        }
        if (force || switched || Clock::now()>=nextCover) {
            nextCover = Clock::now()+(sample.artwork ? 15s : 2s);
            try {
                auto art = decode(props.Thumbnail());
                if (art && (!sample.artwork || sample.artwork->pixels!=art->pixels)) {
                    sample.artwork = std::move(art);
                    sample.coverVersion = ++coverVersion;
                }
            } catch (const winrt::hresult_error&) {}
        }
    }

    Playback snapshot(bool force) {
        auto next = settings.mediaPolicy.load();
        bool reload = policy && policy!=next && policy->folders!=next->folders;
        if (policy && next && policy->neteaseCdpPort != next->neteaseCdpPort) {
            cdpProbeBackoff.reset();
            fallbackCdpProbeBackoff.reset();
        }
        force |= policy!=next;
        policy = std::move(next);
        if (policy && !policy->enabled) {
            if (active) switchSession(nullptr);
            qq.disconnect();
            missingSince = {};
            sample = {};
            sample.ready = true;
            sample.failed = false;
            sample.gsmtcAvailable = true;
            sample.fallbackActive = false;
            sample.backend = L"Windows GSMTC";
            return sample;
        }
        auto selected = select();
        if (!selected && active && !force) {
            if (missingSince==Clock::time_point{}) missingSince = Clock::now();
            if (Clock::now()-missingSince<900ms) return sample;
        }
        missingSince = {};
        if (active!=selected) switchSession(selected);
        else if (active && reload) loadLyrics();
        sample.ready = true;
        sample.failed = false;
        sample.gsmtcAvailable = true;
        sample.fallbackActive = false;
        sample.backend = L"Windows GSMTC";
        if (!active) {
            bool allowQq = !testMode && pinned.empty() && policy && policy->allows(L"QQMusic.exe", pinned);
            if (auto q = qq.poll(allowQq, GetTickCount64())) {
                std::wstring qKey = L"QQMusic.exe\n" + q->title + L"\n" + q->artist + L"\n" + q->album;
                bool switched = sample.key != qKey;
                if (switched) {
                    sample = {};
                    sample.ready = true;
                    sample.source = L"QQMusic.exe";
                    sample.title = q->title;
                    sample.artist = q->artist;
                    sample.key = qKey;
                    sampleAlbum = q->album;
                    qqSongId = q->songId;
                    loadLyrics();
                }
                sample.playing = q->playing;
                sample.rate = 1.0;
                sample.duration = q->duration;
                sample.position = q->hasProgress ? std::clamp(q->position + (q->playing ? (GetTickCount64() - q->updatedMs) / 1000.0 : 0.0), 0.0, q->duration > 0 ? q->duration : 86400.0) : 0.0;
                if (!q->songId.empty()) qqSongId = q->songId;
                if (lyrics.empty() && !sample.title.empty() && policy && policy->onlineLyrics) {
                    if (!onlineAttempted || (!qqSongId.empty() && qqSongId != onlineRequestedSongId)) {
                        onlineAttempted = true;
                        onlineRequestedSongId = qqSongId;
                        ++trackGen;
                        online.request(trackGen, sample.key, sample.source, sample.artist, sample.title,
                                       sampleAlbum, qqSongId, sample.duration, folder);
                    } else if (auto res = online.poll(trackGen)) {
                        if (res->key == sample.key && !res->lrc.empty()) lyrics.parse(res->lrc);
                    }
                }
                auto cue = lyrics.at(sample.position + settings.offset.load() / 1000.);
                sample.line = !cue.text.empty() ? std::wstring(cue.text) : q->lyric;
                sample.translation = cue.translation;
                sample.nextLine = cue.next;
                sample.prevLine = cue.prev;
                sample.prevTranslation = cue.prevTranslation;
                sample.nextTranslation = cue.nextTranslation;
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
        bool playing = info.PlaybackStatus()==Status::Playing;
        const auto speed = info.PlaybackRate();
        double rate = speed ? speed.Value() : 1.;
        if (!std::isfinite(rate) || rate<0 || rate>32) rate = 1.;
        auto controls = info.Controls();
        const bool smtcCanSeekFlag = controls && controls.IsPlaybackPositionEnabled();
        sample.canChangeRepeat = controls && controls.IsRepeatEnabled();
        sample.canChangeShuffle = controls && controls.IsShuffleEnabled();
        if (auto rep = info.AutoRepeatMode()) {
            switch (rep.Value()) {
            case winrt::Windows::Media::MediaPlaybackAutoRepeatMode::Track:
                sample.repeatMode = RepeatMode::track;
                break;
            case winrt::Windows::Media::MediaPlaybackAutoRepeatMode::List:
                sample.repeatMode = RepeatMode::list;
                break;
            default:
                sample.repeatMode = RepeatMode::none;
                break;
            }
        } else {
            sample.repeatMode = RepeatMode::none;
        }
        if (auto shuf = info.IsShuffleActive()) {
            sample.shuffleActive = shuf.Value();
        } else {
            sample.shuffleActive = false;
        }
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
            double tlDur = std::clamp((double(endTicks)-startTicks)/1e7,0.,86400.);
            if (tlDur > 0.0 && startTicks >= 0) {
                // 对照 brimdeck_smtc::TimelineOwnership：切歌瞬间拦截沿用上一首歌的非零旧时间轴
                SmtcReading reading{startTicks, endTicks, position, stamp};
                auto sameReading = [](const SmtcReading& a, const SmtcReading& b) {
                    return a.start == b.start && a.end == b.end && a.pos == b.pos && a.stamp == b.stamp;
                };
                if (ownerKey != sample.key) {
                    ownerKey = sample.key;
                    wholeSecWindow.reset();
                    synthActive = false;
                    synthPosition = 0.0;
                    if (lastOwnerReading && lastOwnerReading->pos > lastOwnerReading->start && sameReading(*lastOwnerReading, reading)) {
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
                    if (!timed || lastStamp!=stamp || lastPosition!=position || sample.playing!=playing || sample.rate!=rate) {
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
                        baseSec = std::clamp(latest + baseSec - (wholeSecWindow->first + wholeSecWindow->second) * 0.5, 0.0, sample.duration);
                    } else {
                        wholeSecWindow.reset();
                    }
                    double elapsed = playing ? std::chrono::duration<double>(now-anchor).count()*rate : 0.;
                    sample.position = std::clamp(baseSec+elapsed,0.,sample.duration);
                    sample.canSeek = media_session::resolveSeekCapability({
                        .hasGsmtcTimeline = true,
                        .smtcPlaybackPositionEnabled = smtcCanSeekFlag,
                        .hasSeekBounds = hasSeekBounds,
                        .durationSeconds = sample.duration,
                    });
                }
            }
        }

        // QQ 音乐在 SMTC 会话存在时并行读取本地管道，补齐精确 qq:mid/qqid 与实时进度
        bool isQq = !sample.source.empty() && (
            sample.source.find(L"QQMusic") != std::wstring::npos ||
            sample.source.find(L"qqmusic") != std::wstring::npos);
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
        bool isNetease = !sample.source.empty() && (
            sample.source.find(L"cloudmusic") != std::wstring::npos ||
            sample.source.find(L"CloudMusic") != std::wstring::npos ||
            sample.source.find(L"Netease") != std::wstring::npos ||
            sample.source.find(L"netease") != std::wstring::npos);
        bool usedNeteaseTimeline = false;
        if (isNetease && !testMode && pinned.empty()) {
            ULONGLONG tick = GetTickCount64();
            if (nativeProbeBackoff.shouldProbe(tick, force)) {
                bool staleSongRejected = false;
                auto acceptNative = [&](const NeteaseNativeSample& ns) -> bool {
                    // 切歌瞬间底层 AudioPlayInfo 可能短暂滞后 GSMTC 100~400ms：严禁把上一首歌的 songId 串给新歌！
                    if (!prevTrackSongId.empty() && ns.songId == prevTrackSongId) {
                        staleSongRejected = true;
                        return false;
                    }
                    nativeSongId = ns.songId;
                    nativePosition = ns.position;
                    nativeDuration = ns.duration;
                    nativePlaying = ns.playing;
                    nativeCapturedMs = ns.capturedMs;
                    return true;
                };
                bool readOk = false;
                bool processPresent = false;
                if (nativeTarget) {
                    if (auto ns = NeteaseNative::read(*nativeTarget)) {
                        processPresent = true;
                        readOk = acceptNative(*ns);
                    } else if (isProcessAlive(nativeTarget->pid)) {
                        processPresent = true;
                    }
                }
                if (!readOk && !staleSongRejected) {
                    auto players = NeteaseNative::findPlayers();
                    if (!players.empty()) processPresent = true;
                    for (const auto& t : players) {
                        if (auto ns = NeteaseNative::read(t)) {
                            nativeTarget = t;
                            if (acceptNative(*ns)) {
                                readOk = true;
                                break;
                            }
                        }
                    }
                    if (!readOk) {
                        if (!players.empty()) nativeTarget = players.front();
                        else nativeTarget.reset();
                    }
                }
                const bool withinSettleWindow = (now - trackSwitchedAt < 1500ms);
                const ULONGLONG postNativeProbeTick = GetTickCount64();
                if (readOk) {
                    nativeProbeBackoff.record(
                        nativePlaying ? media_polling::ProbeOutcome::SuccessPlaying
                                      : media_polling::ProbeOutcome::SuccessPaused,
                        postNativeProbeTick);
                } else if (staleSongRejected || (processPresent && withinSettleWindow)) {
                    nativeProbeBackoff.record(media_polling::ProbeOutcome::Settling, postNativeProbeTick);
                } else if (processPresent) {
                    nativeProbeBackoff.record(media_polling::ProbeOutcome::FailedProcessPresent, postNativeProbeTick);
                } else {
                    nativeProbeBackoff.record(media_polling::ProbeOutcome::ProcessAbsent, postNativeProbeTick);
                }
            }
            // Both readers timestamp their result after I/O. Compare against time after the read.
            tick = GetTickCount64();
            if (nativeDuration > 0.0 && !nativeSongId.empty() && tick >= nativeCapturedMs && tick - nativeCapturedMs < 2000) {
                usedNeteaseTimeline = true;
                sample.duration = nativeDuration;
                playing = nativePlaying;
                double extra = playing ? (tick - nativeCapturedMs) / 1000.0 * rate : 0.0;
                sample.position = std::clamp(nativePosition + extra, 0.0, nativeDuration);
                const bool hasNeteaseWin = nativeTarget.has_value() && (NeteaseWindow::findMainWindow(*nativeTarget) != nullptr);
                sample.canSeek = media_session::resolveSeekCapability({
                    .usedNeteaseNative = true,
                    .neteaseNativeHasWindow = hasNeteaseWin,
                    .durationSeconds = sample.duration,
                });
            }
            if (!usedNeteaseTimeline && cdpProbeBackoff.shouldProbe(tick, force)) {
                const uint16_t port = cdpPort();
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
                        cdpProbeBackoff.record(
                            tl->playing ? media_polling::ProbeOutcome::SuccessPlaying
                                        : media_polling::ProbeOutcome::SuccessPaused,
                            GetTickCount64());
                    } else {
                        cdpCanSeek = false;
                        cdpHasTimeline = false;
                        cdpDuration = 0.0;
                        cdpProbeBackoff.record(media_polling::ProbeOutcome::FailedProcessPresent, GetTickCount64());
                    }
                } else {
                    cdpPid = 0;
                    cdpSongId.clear();
                    cdpTitle.clear();
                    cdpArtist.clear();
                    cdpAlbum.clear();
                    cdpCoverUrl.clear();
                    cdpPlaying = false;
                    cdpHasTimeline = false;
                    cdpCanSeek = false;
                    cdpDuration = 0.0;
                    cdpProbeBackoff.record(media_polling::ProbeOutcome::ProcessAbsent, GetTickCount64());
                }
            }
            tick = GetTickCount64();
            if (!usedNeteaseTimeline && cdpHasTimeline && cdpDuration > 0.0 && !cdpSongId.empty() && tick >= cdpCapturedMs && tick - cdpCapturedMs < 5000) {
                usedNeteaseTimeline = true;
                sample.duration = cdpDuration;
                double extra = playing ? (tick - cdpCapturedMs) / 1000.0 * rate : 0.0;
                sample.position = std::clamp(cdpPosition + extra, 0.0, cdpDuration);
                sample.canSeek = cdpCanSeek;
            }
        }

        // 在线歌词按原版 taskbar.rs 顺序链触发；网易云/QQ 音乐优先携带精确 song_id 直取不串歌
        if (!sample.title.empty() && !testMode && policy && policy->onlineLyrics) {
            const std::wstring currentSongId = isNetease
                ? (!nativeSongId.empty() ? nativeSongId : cdpSongId)
                : (isQq ? qqSongId : std::wstring{});
            const bool songIdArrived = !currentSongId.empty() && currentSongId != onlineRequestedSongId;
            const bool waitNativeId = isNetease && currentSongId.empty() && (now - trackSwitchedAt < 1200ms);
            if (lyrics.empty() && sample.duration > 0.0 && !onlineAttempted) {
                // 当时长刚就绪时再补查一次 Apple Music TTML 本地缓存
                lyrics.loadPlayerCache(sample.artist, sample.title, sample.source,
                                       sample.duration, trackStartedUnixMs, &OnlineLyrics::decodeKrcToEnhancedLrc);
            }
            if ((!onlineAttempted && !waitNativeId && (lyrics.empty() || enrichedDuration <= 0.0)) ||
                songIdArrived) {
                onlineAttempted = true;
                onlineRequestedSongId = currentSongId;
                ++trackGen;
                lyrics = {};
                online.request(trackGen, sample.key, sample.source, sample.artist, sample.title,
                               sampleAlbum, currentSongId, sample.duration, folder);
            } else if (auto res = online.poll(trackGen)) {
                if (res->key == sample.key) {
                    if (lyrics.empty() && !res->lrc.empty()) lyrics.parse(res->lrc);
                    if (res->durationSeconds > 0.0) enrichedDuration = res->durationSeconds;
                }
            }
        }

        // 酷狗音乐在 SMTC 未上报时间轴时，通过只读进程内存补齐实时进度与时长
        bool isKuGou = !sample.source.empty() && (
            sample.source.find(L"KuGou") != std::wstring::npos ||
            sample.source.find(L"kugou") != std::wstring::npos ||
            sample.source.find(L"KUGOU") != std::wstring::npos);
        bool usedKuGouTimeline = false;
        if (isKuGou && !hasGsmtcTimeline && !testMode && pinned.empty()) {
            ULONGLONG tick = GetTickCount64();
            if (kugouProbeBackoff.shouldProbe(tick, force)) {
                auto titleMatches = [&](const std::wstring& memTitle) -> bool {
                    if (memTitle.empty() || sample.title.empty()) return true;
                    return _wcsicmp(memTitle.c_str(), sample.title.c_str()) == 0;
                };
                bool readOk = false;
                bool processPresent = false;
                auto acceptKuGou = [&](const KuGouNativeSample& ks) -> bool {
                    if (!titleMatches(ks.title)) return false;
                    kugouTitle = ks.title;
                    kugouArtist = ks.artist;
                    kugouPosition = ks.position;
                    kugouDuration = ks.duration;
                    kugouPlaying = ks.playing;
                    kugouCapturedMs = ks.capturedMs;
                    return true;
                };
                if (kugouTarget) {
                    if (auto ks = KuGouNative::read(*kugouTarget)) {
                        processPresent = true;
                        readOk = acceptKuGou(*ks);
                    } else if (isProcessAlive(kugouTarget->pid)) {
                        processPresent = true;
                    }
                }
                if (!readOk) {
                    auto players = KuGouNative::findPlayers();
                    if (!players.empty()) processPresent = true;
                    for (const auto& t : players) {
                        if (auto ks = KuGouNative::read(t)) {
                            kugouTarget = t;
                            if (acceptKuGou(*ks)) {
                                readOk = true;
                                break;
                            }
                        }
                    }
                    if (!readOk) {
                        if (!players.empty()) kugouTarget = players.front();
                        else kugouTarget.reset();
                    }
                }
                const ULONGLONG postTick = GetTickCount64();
                if (readOk) {
                    const bool kgPlay = kugouPlaying.value_or(playing);
                    kugouProbeBackoff.record(
                        kgPlay ? media_polling::ProbeOutcome::SuccessPlaying
                               : media_polling::ProbeOutcome::SuccessPaused,
                        postTick);
                } else if (processPresent && (now - trackSwitchedAt < 1500ms)) {
                    kugouProbeBackoff.record(media_polling::ProbeOutcome::Settling, postTick);
                } else if (processPresent) {
                    kugouProbeBackoff.record(media_polling::ProbeOutcome::FailedProcessPresent, postTick);
                } else {
                    kugouProbeBackoff.record(media_polling::ProbeOutcome::ProcessAbsent, postTick);
                }
            }
            tick = GetTickCount64();
            if (kugouDuration > 0.0 && tick >= kugouCapturedMs && tick - kugouCapturedMs < 2000) {
                usedKuGouTimeline = true;
                sample.duration = kugouDuration;
                if (kugouPlaying.has_value()) playing = *kugouPlaying;
                double extra = playing ? (tick - kugouCapturedMs) / 1000.0 * rate : 0.0;
                sample.position = std::clamp(kugouPosition + extra, 0.0, kugouDuration);
            }
        }

        // 当 GSMTC 与原生/CDP/QQ/酷狗通道均未提供有效时间轴时，使用在线元数据/歌词末行补齐总时长并用本地时钟推进进度
        if (!hasGsmtcTimeline && !usedNeteaseTimeline && !usedQqTimeline && !usedKuGouTimeline) {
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
            // 严禁伪造 Seek：仅靠合成时钟推进进度时，真实标记为不可拖动
            sample.canSeek = false;
        }
        sample.playing = playing;
        sample.rate = rate;
        auto cue = lyrics.at(sample.position+settings.offset.load()/1000.);
        sample.line = cue.text;
        sample.translation = cue.translation;
        sample.nextLine = cue.next;
        sample.prevLine = cue.prev;
        sample.prevTranslation = cue.prevTranslation;
        sample.nextTranslation = cue.nextTranslation;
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

    void applyFallbackLyrics(const std::wstring& songId, std::wstring_view qqRealtimeLyric = {}) {
        if (!sample.title.empty() && !testMode && policy && policy->onlineLyrics) {
            const bool songIdArrived = !songId.empty() && songId != onlineRequestedSongId;
            if ((lyrics.empty() && !onlineAttempted) || songIdArrived) {
                onlineAttempted = true;
                onlineRequestedSongId = songId;
                ++trackGen;
                lyrics = {};
                online.request(trackGen, sample.key, sample.source, sample.artist, sample.title,
                               sampleAlbum, songId, sample.duration, folder);
            } else if (auto res = online.poll(trackGen)) {
                if (res->key == sample.key && lyrics.empty() && !res->lrc.empty()) {
                    lyrics.parse(res->lrc);
                }
            }
        }
        auto cue = lyrics.at(sample.position + settings.offset.load() / 1000.);
        sample.line = !cue.text.empty() ? std::wstring(cue.text) : std::wstring(qqRealtimeLyric);
        sample.translation = cue.translation;
        sample.nextLine = cue.next;
        sample.prevLine = cue.prev;
        sample.prevTranslation = cue.prevTranslation;
        sample.nextTranslation = cue.nextTranslation;
        sample.wordStart = cue.start;
        sample.wordEnd = cue.end;
        sample.wordFraction = cue.fraction;
        sample.wordDuration = cue.duration;
    }

    void loadFallbackLyrics() {
        online.cancel();
        ++trackGen;
        onlineAttempted = false;
        onlineRequestedSongId.clear();
        trackSwitchedAt = Clock::now();
        trackStartedUnixMs = std::chrono::duration_cast<std::chrono::milliseconds>(
            std::chrono::system_clock::now().time_since_epoch()).count();
        fallbackNativeProbeBackoff.reset();
        fallbackCdpProbeBackoff.reset();
        lyrics = {};
        sample.line.clear();
        sample.translation.clear();
        sample.nextLine.clear();
        sample.prevLine.clear();
        sample.prevTranslation.clear();
        sample.nextTranslation.clear();
        if (policy) {
            for (const auto& path : policy->folders) {
                auto root = std::filesystem::path(path).root_path();
                auto drive = GetDriveTypeW(root.c_str());
                if (drive != DRIVE_FIXED && drive != DRIVE_REMOVABLE && drive != DRIVE_RAMDISK) continue;
                lyrics.load(path, sample.artist, sample.title);
                if (!lyrics.empty()) return;
            }
        }
        lyrics.load(folder, sample.artist, sample.title);
        if (lyrics.empty()) {
            lyrics.loadPlayerCache(sample.artist, sample.title, sample.source,
                                   sample.duration, trackStartedUnixMs, &OnlineLyrics::decodeKrcToEnhancedLrc);
        }
    }

    Playback fallbackSnapshot(bool force) {
        auto next = settings.mediaPolicy.load();
        bool reload = policy && policy != next && policy->folders != next->folders;
        if (policy && next && policy->neteaseCdpPort != next->neteaseCdpPort) {
            cdpProbeBackoff.reset();
            fallbackCdpProbeBackoff.reset();
        }
        force |= policy != next;
        policy = std::move(next);
        lastSessionCount = 0;
        lastSessionIndex = 0;
        if (policy && !policy->enabled) {
            qq.disconnect();
            sample = {};
            sample.ready = true;
            sample.failed = false;
            sample.gsmtcAvailable = false;
            sample.fallbackActive = false;
            sample.backend = L"Desktop Fallback";
            activeFallbackChannel = FallbackChannel::none;
            fallbackHwnd = nullptr;
            return sample;
        }

        if (!hasExclusiveFallbackAdapters(policy.get(), pinned)) {
            sample = {};
            sample.failed = true;
            sample.ready = false;
            sample.gsmtcAvailable = false;
            sample.fallbackActive = true;
            sample.backend = L"Desktop Fallback";
            activeFallbackChannel = FallbackChannel::none;
            fallbackHwnd = nullptr;
            return sample;
        }

        const ULONGLONG nowTick = GetTickCount64();
        const bool allowNetease = !testMode && (!policy || policy->allows(L"cloudmusic.exe", pinned));
        const bool allowQq = !testMode && (!policy || policy->allows(L"QQMusic.exe", pinned));
        if (!allowQq) qq.disconnect();

        auto adoptTrack = [&](std::wstring_view source, std::wstring_view title, std::wstring_view artist,
                              std::wstring_view album, std::wstring_view backendName, double initialDuration) {
            std::wstring key = std::wstring(source) + L"\n" + std::wstring(title) + L"\n" +
                               std::wstring(artist) + L"\n" + std::wstring(album);
            bool switched = sample.key != key;
            if (switched) {
                sample = {};
                sample.key = std::move(key);
                sample.source = std::wstring(source);
                sample.title = std::wstring(title);
                sample.artist = std::wstring(artist);
                sample.duration = initialDuration;
                sampleAlbum = std::wstring(album);
                fetchedCdpCoverUrl.clear();
                loadFallbackLyrics();
                sample.coverVersion = ++coverVersion;
            } else if (reload) {
                sample.duration = initialDuration;
                loadFallbackLyrics();
            }
            sample.ready = true;
            sample.failed = false;
            sample.gsmtcAvailable = false;
            sample.fallbackActive = true;
            sample.backend = std::wstring(backendName);
            sample.rate = 1.0;
            lastSessionCount = 1;
            lastSessionIndex = 0;
        };

        struct FallbackOffer {
            FallbackChannel channel = FallbackChannel::none;
            int priority = 99;
            std::wstring source;
            std::wstring title;
            std::wstring artist;
            std::wstring album;
            std::wstring backendName;
            std::wstring songId;
            std::wstring coverUrl;
            std::wstring qqLyric;
            HWND hwnd = nullptr;
            FallbackPlaybackResolved resolved{};
        };
        std::vector<FallbackOffer> offers;

        // 1. 探测网易云 CDP（仅在 127.0.0.1:NeteaseCdpPort 监听且进程身份校验通过时生效，无监听时按指数退避）
        if (allowNetease) {
            const uint16_t port = cdpPort();
            if (fallbackCdpProbeBackoff.shouldProbe(nowTick, force)) {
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
                        fallbackCdpProbeBackoff.record(
                            tl->playing ? media_polling::ProbeOutcome::SuccessPlaying
                                        : media_polling::ProbeOutcome::SuccessPaused,
                            GetTickCount64());
                    } else {
                        cdpTitle.clear();
                        cdpPlaying = false;
                        cdpHasTimeline = false;
                        cdpCanSeek = false;
                        cdpDuration = 0.0;
                        cdpCapturedMs = 0;
                        fallbackCdpProbeBackoff.record(media_polling::ProbeOutcome::FailedProcessPresent, GetTickCount64());
                    }
                } else {
                    cdpPid = 0;
                    cdpSongId.clear();
                    cdpTitle.clear();
                    cdpArtist.clear();
                    cdpAlbum.clear();
                    cdpCoverUrl.clear();
                    cdpPlaying = false;
                    cdpHasTimeline = false;
                    cdpCanSeek = false;
                    cdpDuration = 0.0;
                    cdpCapturedMs = 0;
                    fallbackCdpProbeBackoff.record(media_polling::ProbeOutcome::ProcessAbsent, GetTickCount64());
                }
            }
            const ULONGLONG postCdpTick = GetTickCount64();
            if (cdpPid != 0 && !cdpTitle.empty() && postCdpTick >= cdpCapturedMs && postCdpTick - cdpCapturedMs < 5000) {
                double elapsed = (cdpHasTimeline && cdpPlaying) ? (postCdpTick - cdpCapturedMs) / 1000.0 : 0.0;
                auto resolved = resolveFallbackPlayback({
                    .channel = FallbackChannel::neteaseCdp,
                    .reportedPlaying = cdpPlaying,
                    .wasapiAudioActive = false,
                    .hasRealTimeline = cdpHasTimeline,
                    .position = cdpPosition + elapsed,
                    .duration = cdpDuration,
                    .cdpControlReady = cdpCanSeek,
                    .neteaseUiaAvailable = false,
                });
                offers.push_back(FallbackOffer{
                    .channel = FallbackChannel::neteaseCdp,
                    .priority = 1,
                    .source = L"cloudmusic.exe",
                    .title = cdpTitle,
                    .artist = cdpArtist,
                    .album = cdpAlbum,
                    .backendName = L"NetEase CDP",
                    .songId = cdpSongId,
                    .coverUrl = cdpCoverUrl,
                    .qqLyric = {},
                    .hwnd = nullptr,
                    .resolved = resolved,
                });
            }

            // 2. 探测网易云免参数原生只读内存（仅新鲜采样 < 2000ms）+ 进程存在性门控与指数退避
            if (fallbackNativeProbeBackoff.shouldProbe(nowTick, force)) {
                bool readOk = false;
                bool processPresent = false;
                if (nativeTarget) {
                    if (auto ns = NeteaseNative::read(*nativeTarget)) {
                        processPresent = true;
                        nativeSongId = ns->songId;
                        nativePosition = ns->position;
                        nativeDuration = ns->duration;
                        nativePlaying = ns->playing;
                        nativeCapturedMs = ns->capturedMs;
                        readOk = true;
                    } else if (isProcessAlive(nativeTarget->pid)) {
                        processPresent = true;
                    }
                }
                if (!readOk) {
                    auto players = NeteaseNative::findPlayers();
                    if (!players.empty()) processPresent = true;
                    for (const auto& t : players) {
                        if (auto ns = NeteaseNative::read(t)) {
                            nativeTarget = t;
                            nativeSongId = ns->songId;
                            nativePosition = ns->position;
                            nativeDuration = ns->duration;
                            nativePlaying = ns->playing;
                            nativeCapturedMs = ns->capturedMs;
                            readOk = true;
                            break;
                        }
                    }
                    if (!readOk) {
                        if (!players.empty()) nativeTarget = players.front();
                        else nativeTarget.reset();
                    }
                }
                const ULONGLONG postFbNativeTick = GetTickCount64();
                if (readOk) {
                    fallbackNativeProbeBackoff.record(
                        nativePlaying ? media_polling::ProbeOutcome::SuccessPlaying
                                      : media_polling::ProbeOutcome::SuccessPaused,
                        postFbNativeTick);
                } else if (processPresent) {
                    fallbackNativeProbeBackoff.record(media_polling::ProbeOutcome::FailedProcessPresent, postFbNativeTick);
                } else {
                    fallbackNativeProbeBackoff.record(media_polling::ProbeOutcome::ProcessAbsent, postFbNativeTick);
                }
            }
            const ULONGLONG postNativeTick = GetTickCount64();
            if (nativeTarget && !nativeSongId.empty() && nativeDuration > 0.0 &&
                postNativeTick >= nativeCapturedMs && postNativeTick - nativeCapturedMs < 2000) {
                std::wstring title, artist;
                if (auto meta = NeteaseWindow::metadata(*nativeTarget)) {
                    title = std::move(meta->first);
                    artist = std::move(meta->second);
                }
                if (!title.empty() && !isIdleWindowTitle(title)) {
                    HWND mainHwnd = NeteaseWindow::findMainWindow(*nativeTarget);
                    double elapsed = nativePlaying ? (postNativeTick - nativeCapturedMs) / 1000.0 : 0.0;
                    auto resolved = resolveFallbackPlayback({
                        .channel = FallbackChannel::neteaseNative,
                        .reportedPlaying = nativePlaying,
                        .wasapiAudioActive = false,
                        .hasRealTimeline = nativeDuration > 0.0,
                        .position = nativePosition + elapsed,
                        .duration = nativeDuration,
                        .cdpControlReady = false,
                        .neteaseUiaAvailable = (mainHwnd != nullptr),
                    });
                    offers.push_back(FallbackOffer{
                        .channel = FallbackChannel::neteaseNative,
                        .priority = 2,
                        .source = L"cloudmusic.exe",
                        .title = std::move(title),
                        .artist = std::move(artist),
                        .album = L"",
                        .backendName = L"NetEase Native",
                        .songId = nativeSongId,
                        .coverUrl = {},
                        .qqLyric = {},
                        .hwnd = mainHwnd,
                        .resolved = resolved,
                    });
                }
            }
        }

        // 3. 探测 QQ 音乐本地只读管道
        if (allowQq) {
            const ULONGLONG qqNow = GetTickCount64();
            if (auto q = qq.poll(true, qqNow); q && !q->title.empty() && !isIdleWindowTitle(q->title)) {
                const ULONGLONG deltaMs = qqNow >= q->updatedMs ? (qqNow - q->updatedMs) : 0;
                double extra = (q->hasProgress && q->playing) ? deltaMs / 1000.0 : 0.0;
                auto resolved = resolveFallbackPlayback({
                    .channel = FallbackChannel::qqTransport,
                    .reportedPlaying = q->playing,
                    .wasapiAudioActive = false,
                    .hasRealTimeline = q->hasProgress && q->duration > 0.0,
                    .position = q->position + extra,
                    .duration = q->duration,
                    .cdpControlReady = false,
                    .neteaseUiaAvailable = false,
                });
                offers.push_back(FallbackOffer{
                    .channel = FallbackChannel::qqTransport,
                    .priority = 3,
                    .source = L"QQMusic.exe",
                    .title = q->title,
                    .artist = q->artist,
                    .album = q->album,
                    .backendName = L"QQ Transport",
                    .songId = q->songId,
                    .coverUrl = {},
                    .qqLyric = q->lyric,
                    .hwnd = findProcessMainWindowByExe(L"qqmusic.exe"),
                    .resolved = resolved,
                });
            }
        }

        // 3.5 探测酷狗音乐只读进程内存时间轴（无 GSMTC 降级补齐实时进度）
        const bool allowKuGou = !testMode && (!policy || policy->allows(L"KuGou.exe", pinned));
        if (allowKuGou) {
            if (fallbackKugouProbeBackoff.shouldProbe(nowTick, force)) {
                bool readOk = false;
                bool processPresent = false;
                if (kugouTarget) {
                    if (auto ks = KuGouNative::read(*kugouTarget)) {
                        processPresent = true;
                        kugouTitle = ks->title;
                        kugouArtist = ks->artist;
                        kugouPosition = ks->position;
                        kugouDuration = ks->duration;
                        kugouPlaying = ks->playing;
                        kugouCapturedMs = ks->capturedMs;
                        readOk = true;
                    } else if (isProcessAlive(kugouTarget->pid)) {
                        processPresent = true;
                    }
                }
                if (!readOk) {
                    auto players = KuGouNative::findPlayers();
                    if (!players.empty()) processPresent = true;
                    for (const auto& t : players) {
                        if (auto ks = KuGouNative::read(t)) {
                            kugouTarget = t;
                            kugouTitle = ks->title;
                            kugouArtist = ks->artist;
                            kugouPosition = ks->position;
                            kugouDuration = ks->duration;
                            kugouPlaying = ks->playing;
                            kugouCapturedMs = ks->capturedMs;
                            readOk = true;
                            break;
                        }
                    }
                    if (!readOk) {
                        if (!players.empty()) kugouTarget = players.front();
                        else kugouTarget.reset();
                    }
                }
                const ULONGLONG postFbKgTick = GetTickCount64();
                if (readOk) {
                    fallbackKugouProbeBackoff.record(
                        kugouPlaying.value_or(true) ? media_polling::ProbeOutcome::SuccessPlaying
                                                    : media_polling::ProbeOutcome::SuccessPaused,
                        postFbKgTick);
                } else if (processPresent) {
                    fallbackKugouProbeBackoff.record(media_polling::ProbeOutcome::FailedProcessPresent, postFbKgTick);
                } else {
                    fallbackKugouProbeBackoff.record(media_polling::ProbeOutcome::ProcessAbsent, postFbKgTick);
                }
            }
            const ULONGLONG postKgTick = GetTickCount64();
            if (kugouTarget && !kugouTitle.empty() && !isIdleWindowTitle(kugouTitle) && kugouDuration > 0.0 &&
                postKgTick >= kugouCapturedMs && postKgTick - kugouCapturedMs < 2000) {
                const bool kgPlaying = kugouPlaying.has_value()
                    ? *kugouPlaying
                    : isProcessPlayingAudio(kugouTarget->pid, L"kugou.exe");
                const double elapsed = kgPlaying ? (postKgTick - kugouCapturedMs) / 1000.0 : 0.0;
                auto resolved = resolveFallbackPlayback({
                    .channel = FallbackChannel::qqTransport,
                    .reportedPlaying = kgPlaying,
                    .wasapiAudioActive = kgPlaying,
                    .hasRealTimeline = true,
                    .position = std::clamp(kugouPosition + elapsed, 0.0, kugouDuration),
                    .duration = kugouDuration,
                    .cdpControlReady = false,
                    .neteaseUiaAvailable = false,
                });
                offers.push_back(FallbackOffer{
                    .channel = FallbackChannel::windowTitle,
                    .priority = 3,
                    .source = L"KuGou.exe",
                    .title = kugouTitle,
                    .artist = kugouArtist,
                    .album = L"",
                    .backendName = L"KuGou Native",
                    .songId = {},
                    .coverUrl = {},
                    .qqLyric = {},
                    .hwnd = findProcessMainWindowByExe(L"kugou.exe"),
                    .resolved = resolved,
                });
            }
        }

        // 4. 探测常见桌面播放器窗口标题降级 + WASAPI 真实音频活跃判定（含 1200ms 静音防抖，严禁伪造 playing=true 与进度）
        if (!testMode) {
            auto candidates = enumerateDesktopPlayers(policy.get(), pinned);
            const ULONGLONG audioNow = GetTickCount64();
            if (!candidates.empty()) {
                for (const auto& cand : candidates) {
                    if (cand.kind == DesktopPlayerKind::netease) {
                        fallbackNativeProbeBackoff.onProcessAppeared();
                        fallbackCdpProbeBackoff.onProcessAppeared();
                        break;
                    }
                }
                size_t chosenIdx = 0;
                bool chosenPlaying = false;
                for (size_t i = 0; i < candidates.size(); ++i) {
                    const DWORD pid = candidates[i].pid;
                    bool activeAudio = isProcessPlayingAudio(pid, candidates[i].exeLower);
                    if (activeAudio) {
                        lastAudioActiveMs.recordActive(static_cast<uint32_t>(pid), audioNow);
                    } else if (lastAudioActiveMs.isWithinHold(static_cast<uint32_t>(pid), audioNow, 1200)) {
                        activeAudio = true;
                    }
                    if (activeAudio) {
                        chosenIdx = i;
                        chosenPlaying = true;
                        break;
                    }
                }
                const auto& chosen = candidates[chosenIdx];
                auto resolved = resolveFallbackPlayback({
                    .channel = FallbackChannel::windowTitle,
                    .reportedPlaying = false,
                    .wasapiAudioActive = chosenPlaying,
                    .hasRealTimeline = false,
                    .position = 0.0,
                    .duration = 0.0,
                    .cdpControlReady = false,
                    .neteaseUiaAvailable = false,
                });
                offers.push_back(FallbackOffer{
                    .channel = FallbackChannel::windowTitle,
                    .priority = 4,
                    .source = chosen.canonicalSource,
                    .title = chosen.title,
                    .artist = chosen.artist,
                    .album = L"",
                    .backendName = L"Desktop Fallback",
                    .songId = {},
                    .coverUrl = {},
                    .qqLyric = {},
                    .hwnd = chosen.hwnd,
                    .resolved = resolved,
                });
            }
            lastAudioActiveMs.prune(audioNow, [&candidates](uint32_t trackedPid) {
                for (const auto& cand : candidates) {
                    if (cand.pid == static_cast<DWORD>(trackedPid)) return true;
                }
                return isProcessAlive(static_cast<DWORD>(trackedPid));
            });
        }

        // 统一裁决：优先采纳「正在播放」的通道，同态再按优先级（CDP > Native > QQ > WindowTitle）
        if (!offers.empty()) {
            const auto bestIt = std::min_element(offers.begin(), offers.end(), [](const FallbackOffer& a, const FallbackOffer& b) {
                if (a.resolved.playing != b.resolved.playing) return a.resolved.playing > b.resolved.playing;
                return a.priority < b.priority;
            });
            const auto& chosen = *bestIt;
            adoptTrack(chosen.source, chosen.title, chosen.artist, chosen.album, chosen.backendName, chosen.resolved.duration);
            if (chosen.channel == FallbackChannel::qqTransport && !chosen.songId.empty()) {
                qqSongId = chosen.songId;
            }
            sample.playing = chosen.resolved.playing;
            sample.position = chosen.resolved.position;
            sample.duration = chosen.resolved.duration;
            sample.canSeek = chosen.resolved.canSeek;
            activeFallbackChannel = chosen.channel;
            fallbackHwnd = chosen.hwnd;
            applyFallbackLyrics(chosen.songId, chosen.qqLyric);
            if (chosen.channel == FallbackChannel::neteaseCdp && !chosen.coverUrl.empty()) {
                if (chosen.coverUrl != fetchedCdpCoverUrl) {
                    fetchedCdpCoverUrl = chosen.coverUrl;
                    coverAsync.request(trackGen, chosen.coverUrl);
                }
                if (auto art = coverAsync.poll(trackGen)) {
                    sample.artwork = std::move(*art);
                    sample.coverVersion = ++coverVersion;
                }
            }
            return sample;
        }

        // 5. 无任何桌面播放器活动：保持正常就绪待机（绝不伪造播放，也不报错“音乐模块不可用”）
        if (!sample.key.empty() || sample.failed || !sample.ready || sample.backend != L"Desktop Fallback") {
            sample = {};
            lyrics = {};
            online.cancel();
            ++trackGen;
            coverAsync.cancel(trackGen);
            fetchedCdpCoverUrl.clear();
        }
        sample.ready = true;
        sample.failed = false;
        sample.gsmtcAvailable = false;
        sample.fallbackActive = true;
        sample.playing = false;
        sample.canSeek = false;
        sample.position = 0.0;
        sample.duration = 0.0;
        sample.backend = L"Desktop Fallback";
        activeFallbackChannel = FallbackChannel::none;
        fallbackHwnd = nullptr;
        return sample;
    }

    bool sendFallback(Control control, double seconds) {
        if (control == Control::seek) {
            if (!sample.canSeek || !std::isfinite(seconds) || seconds < 0.0 ||
                (sample.duration > 0.0 && seconds > sample.duration)) {
                return false;
            }
            if (activeFallbackChannel == FallbackChannel::neteaseCdp && cdpPid && cdpCanSeek && !cdpSongId.empty()) {
                if (NeteaseCdp::seek(cdpPid, cdpPort(), cdpSongId, seconds)) {
                    refreshNeteaseTimelineAfterSeek();
                    return true;
                }
                return false;
            }
            if (activeFallbackChannel == FallbackChannel::neteaseNative && nativeTarget && sample.duration > 0.0) {
                if (NeteaseWindow::seek(*nativeTarget, seconds, sample.duration)) {
                    refreshNeteaseTimelineAfterSeek();
                    return true;
                }
                return false;
            }
            // 严禁伪造 seek 成功
            return false;
        }

        if (activeFallbackChannel == FallbackChannel::neteaseCdp && cdpPid && cdpCanSeek) {
            const char* action = control == Control::play ? "play"
                               : control == Control::previous ? "previous"
                               : control == Control::next ? "next" : nullptr;
            if (action && NeteaseCdp::control(cdpPid, cdpPort(), action)) {
                fallbackCdpProbeBackoff.reset();
                cdpProbeBackoff.reset();
                return true;
            }
        }
        if (fallbackHwnd && IsWindow(fallbackHwnd)) {
            WORD appCmd = 0;
            if (control == Control::play) appCmd = APPCOMMAND_MEDIA_PLAY_PAUSE;
            else if (control == Control::previous) appCmd = APPCOMMAND_MEDIA_PREVIOUSTRACK;
            else if (control == Control::next) appCmd = APPCOMMAND_MEDIA_NEXTTRACK;
            if (appCmd != 0) {
                DWORD_PTR res = 0;
                return SendMessageTimeoutW(fallbackHwnd, WM_APPCOMMAND,
                                           reinterpret_cast<WPARAM>(fallbackHwnd),
                                           MAKELPARAM(0, appCmd), SMTO_ABORTIFHUNG, 300, &res) != 0;
            }
        }
        return false;
    }

    void refreshNeteaseTimelineAfterSeek() {
        // A posted gesture or accepted seek does not report the position reached by the player.
        nativeCapturedMs = cdpCapturedMs = 0;
        nativeProbeBackoff.reset();
        fallbackNativeProbeBackoff.reset();
        kugouTitle.clear();
        kugouArtist.clear();
        kugouDuration = 0.0;
        kugouPosition = 0.0;
        kugouPlaying.reset();
        kugouCapturedMs = 0;
        kugouProbeBackoff.reset();
        fallbackKugouProbeBackoff.reset();
        cdpProbeBackoff.reset();
        fallbackCdpProbeBackoff.reset();
        wholeSecWindow.reset();
    }

    bool send(Control control, double seconds) {
        if (!active || blankSince!=Clock::time_point{}) return false;
        switch (control) {
        case Control::play: return awaitResult(active.TryTogglePlayPauseAsync());
        case Control::previous: return awaitResult(active.TrySkipPreviousAsync());
        case Control::next: return awaitResult(active.TrySkipNextAsync());
        case Control::seek: {
            if (!sample.canSeek || !std::isfinite(seconds) || seconds<0 || (sample.duration > 0 && seconds>sample.duration)) return false;
            bool isNetease = !sample.source.empty() && (
                sample.source.find(L"cloudmusic") != std::wstring::npos ||
                sample.source.find(L"CloudMusic") != std::wstring::npos ||
                sample.source.find(L"Netease") != std::wstring::npos ||
                sample.source.find(L"netease") != std::wstring::npos);
            if (isNetease && !testMode && pinned.empty()) {
                if (!nativeTarget) {
                    auto players = NeteaseNative::findPlayers();
                    if (!players.empty()) nativeTarget = players.front();
                }
                if (nativeTarget && sample.duration > 0.0 && NeteaseWindow::seek(*nativeTarget, seconds, sample.duration)) {
                    refreshNeteaseTimelineAfterSeek();
                    return true;
                }
                if (cdpPid && cdpCanSeek && !cdpSongId.empty() &&
                    NeteaseCdp::seek(cdpPid, cdpPort(), cdpSongId, seconds)) {
                    refreshNeteaseTimelineAfterSeek();
                    return true;
                }
            }
            auto info = active.GetPlaybackInfo();
            auto controls = info ? info.Controls() : nullptr;
            if (!controls || !controls.IsPlaybackPositionEnabled() || !hasSeekBounds) {
                return false;
            }
            auto ticks = std::llround(seconds*1e7);
            if (startTicks<=INT64_MAX-ticks) {
                int64_t targetTicks = startTicks + ticks;
                if (hasSeekBounds) targetTicks = std::clamp(targetTicks, minSeekTicks, maxSeekTicks);
                if (awaitResult(active.TryChangePlaybackPositionAsync(targetTicks))) {
                    if (isNetease) refreshNeteaseTimelineAfterSeek();
                    return true;
                }
            }
            // 严禁伪造 Seek 成功或篡改本地 synthPosition
            return false;
        }
        case Control::repeatMode: {
            auto info = active.GetPlaybackInfo();
            auto controls = info ? info.Controls() : nullptr;
            if (!controls || !controls.IsRepeatEnabled()) return false;
            auto cur = media_session::RepeatMode::None;
            if (auto rep = info.AutoRepeatMode()) {
                if (rep.Value() == winrt::Windows::Media::MediaPlaybackAutoRepeatMode::Track) cur = media_session::RepeatMode::Track;
                else if (rep.Value() == winrt::Windows::Media::MediaPlaybackAutoRepeatMode::List) cur = media_session::RepeatMode::List;
            }
            const auto next = media_session::nextRepeatMode(cur);
            winrt::Windows::Media::MediaPlaybackAutoRepeatMode target = winrt::Windows::Media::MediaPlaybackAutoRepeatMode::None;
            if (next == media_session::RepeatMode::Track) target = winrt::Windows::Media::MediaPlaybackAutoRepeatMode::Track;
            else if (next == media_session::RepeatMode::List) target = winrt::Windows::Media::MediaPlaybackAutoRepeatMode::List;
            return awaitResult(active.TryChangeAutoRepeatModeAsync(target));
        }
        case Control::shuffle: {
            auto info = active.GetPlaybackInfo();
            auto controls = info ? info.Controls() : nullptr;
            if (!controls || !controls.IsShuffleEnabled()) return false;
            const bool currentlyActive = info.IsShuffleActive() ? info.IsShuffleActive().Value() : false;
            return awaitResult(active.TryChangeShuffleActiveAsync(!currentlyActive));
        }
        default: return false;
        }
    }
};
}

std::array<float, 5> MusicPulse::sample(std::wstring_view current) {
    // 声明在锁外：若前一次采样线程已因 COM/异常退出，确保在释放 mutex 后再 join 回收，避免死锁
    std::jthread finishedWorker;
    std::scoped_lock lock(mutex);
    if (source != current) {
        source = current;
        levels = {};
        signal.notify_all();
    }
    // 初始化失败时音源通常不会变化，同一音源也要在退避期后重新启动。
    if (!source.empty() && !workerRunning && Clock::now() >= retryAfter) {
        finishedWorker = std::move(worker);
        try {
            worker = std::jthread([this](std::stop_token stop) { poll(stop); });
            workerRunning = true;
        } catch (const std::system_error&) {
            retryAfter = Clock::now() + std::chrono::milliseconds(music_pulse::kWorkerRestartCooldownMs);
        }
    }
    return levels;
}

void MusicPulse::poll(std::stop_token stop) {
    const auto init = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
    const bool comInitialized = SUCCEEDED(init);
    // RAII 退出守卫：无论正常停止、COM 初始化失败或异常退出，均重置 workerRunning 以支持后续安全重启
    struct ExitGuard {
        MusicPulse& self;
        bool uninitCom;
        ~ExitGuard() noexcept {
            {
                std::scoped_lock lk(self.mutex);
                self.levels = {};
                self.workerRunning = false;
                self.retryAfter = Clock::now() + std::chrono::milliseconds(music_pulse::kWorkerRestartCooldownMs);
            }
            if (uninitCom) CoUninitialize();
        }
    } guard{*this, comInitialized};

    if (!comInitialized && init != RPC_E_CHANGED_MODE) {
        return;
    }

    // 采样线程内复用单个 IMMDeviceEnumerator，减少每 3 秒重复 CoCreateInstance 开销
    ComPtr<IMMDeviceEnumerator> enumerator;
    std::vector<music_pulse::PeakSampleResult> sampleResults;
    sampleResults.reserve(8);

    std::unique_lock lock(mutex);
    while (signal.wait(lock, stop, [&] { return !source.empty(); }) && !stop.stop_requested()) {
        const auto active = source;
        const auto lower = music_pulse::toLowerWideAsciiAndUnicode(active);
        auto refreshAt = Clock::time_point{};
        std::vector<ComPtr<IAudioMeterInformation>> meters;
        music_pulse::PulseEnvelopeFilter filter;
        while (!stop.stop_requested() && source == active) {
            lock.unlock();
            std::array<float, 5> nextLevels{};
            // 仅在无锁区域包裹 WASAPI 调用异常，彻底消除 unique_lock 异常重入死锁风险
            try {
                const auto now = Clock::now();
                if (now >= refreshAt) {
                    if (!enumerator) {
                        (void)CoCreateInstance(__uuidof(MMDeviceEnumerator), nullptr, CLSCTX_ALL, IID_PPV_ARGS(&enumerator));
                    }
                    meters = enumerator ? musicMeters(lower, enumerator.Get()) : std::vector<ComPtr<IAudioMeterInformation>>{};
                    refreshAt = now + std::chrono::milliseconds(
                        meters.empty() ? music_pulse::kEmptyMetersRefreshMs : music_pulse::kSteadyMetersRefreshMs);
                }

                sampleResults.clear();
                for (const auto& meter : meters) {
                    float value = 0.f;
                    const HRESULT hr = meter ? meter->GetPeakValue(&value) : E_POINTER;
                    sampleResults.push_back(music_pulse::PeakSampleResult{static_cast<std::int32_t>(hr), value});
                }

                const auto outcome = music_pulse::evaluatePeakPoll(sampleResults);
                const auto refreshAction = music_pulse::decidePostPollRefresh(outcome, !meters.empty());
                if (refreshAction.clearMeters) {
                    meters.clear();
                    if (refreshAction.resetEnumerator) {
                        enumerator.Reset();
                    }
                    // 设备切换或全部计量器失效时立即触发 150ms 防抖重建，消除最长 3 秒假死
                    refreshAt = now + std::chrono::milliseconds(refreshAction.nextRefreshDelayMs);
                }
                nextLevels = filter.step(outcome.peak);
            } catch (...) {
                meters.clear();
                enumerator.Reset();
                filter.reset();
                refreshAt = Clock::now() + std::chrono::milliseconds(music_pulse::kDeviceInvalidatedDebounceMs);
                nextLevels = {};
            }
            lock.lock();
            if (source == active) levels = nextLevels;
            signal.wait_for(lock, stop, 25ms, [&] { return source != active; });
        }
    }
}

void Media::start(HWND window, const Settings& settings) {
    worker = std::jthread([this,window,&settings](std::stop_token stop) {
        const auto init = RoInitialize(RO_INIT_MULTITHREADED);
        try {
            winrt::check_hresult(init);
            poll(stop,window,settings);
        } catch (...) {
            auto failure = std::make_shared<Playback>();
            failure->failed = true;
            latest.store(failure);
            PostMessageW(window,changed,0,0);
        }
        if (SUCCEEDED(init)) RoUninitialize();
    });
}

void Media::suspend(bool active) {
    std::lock_guard lock(mutex);
    suspended = active;
    if (!active) wakeRequested = true;
    if (active && !commands.empty()) {
        receipt.store(commands.back().id<<1);
        commands.clear();
    }
    signal.notify_one();
}

void Media::notifyWake() {
    std::lock_guard lock(mutex);
    wakeRequested = true;
    signal.notify_one();
}

uint64_t Media::enqueue(Control control, const Playback& current, double seconds) {
    if (current.key.empty()) return 0;
    if (control == Control::seek && (!current.canSeek || !std::isfinite(seconds) || seconds < 0 || seconds > current.duration)) return 0;
    if (control == Control::repeatMode && !current.canChangeRepeat) return 0;
    if (control == Control::shuffle && !current.canChangeShuffle) return 0;
    std::lock_guard lock(mutex);
    if (suspended || commands.size()>=8) return 0;
    commands.push_back({++sequence,control,current.key,seconds});
    wakeRequested = true;
    signal.notify_one();
    return sequence;
}

void Media::cycleSession() {
    {
        std::lock_guard lock(mutex);
        pendingCycleSession = true;
        wakeRequested = true;
    }
    signal.notify_one();
}

void Media::poll(std::stop_token stop, HWND window, const Settings& settings) {
    Backend backend(settings);
    backend.onWake = [this] { notifyWake(); };
    struct PollShutdownGuard {
        Backend& ref;
        ~PollShutdownGuard() { ref.shutdown(); }
    } shutdownGuard{backend};
    media_polling::MediaPollScheduler pollScheduler;
    std::wstring lastSnapshotKey;

    while (!stop.stop_requested()) {
        Command command{};
        bool eventWoken = false;
        {
            std::unique_lock lock(mutex);
            if (suspended) {
                lock.unlock();
                backend.sessionsListener.revoke();
                backend.switchSession(nullptr);
                backend.manager = nullptr;
                backend.lastAudioActiveMs.clear();
                pollScheduler.reset();
                lock.lock();
            }
            signal.wait(lock,stop,[&]{ return !suspended; });
            if (stop.stop_requested()) break;
            eventWoken = std::exchange(wakeRequested, false);
            if (std::exchange(pendingCycleSession, false)) {
                backend.pendingCycleSession = true;
                eventWoken = true;
            }
            if (!commands.empty()) {
                command = std::move(commands.front());
                commands.pop_front();
                eventWoken = true;
            }
        }
        Playback current;
        bool sent = false;
        bool publishSnapshot = true;
        const ULONGLONG nowMs = GetTickCount64();

        if (backend.tracker.fallbackActive() && backend.tracker.shouldProbeGsmtc(nowMs)) {
            try {
                backend.probeGsmtc();
                backend.tracker.onSuccess();
                backend.fallbackLogged = false;
            } catch (const winrt::hresult_error& error) {
                backend.tracker.onFailure(static_cast<int32_t>(error.code()), nowMs);
            }
        }

        auto safeFallbackSnapshot = [&](bool forceSnap) -> Playback {
            try {
                Playback fb = backend.fallbackSnapshot(forceSnap);
                fb.sessionCount = backend.lastSessionCount;
                fb.sessionIndex = backend.lastSessionIndex;
                return fb;
            } catch (const winrt::hresult_error&) {
            } catch (const std::exception&) {
            }
            Playback idle;
            idle.ready = true;
            idle.failed = false;
            idle.gsmtcAvailable = false;
            idle.fallbackActive = true;
            idle.backend = L"Desktop Fallback";
            return idle;
        };

        if (backend.tracker.fallbackActive()) {
            current = safeFallbackSnapshot(command.id != 0);
            if (command.id && command.key == current.key && !stop.stop_requested()) {
                try {
                    sent = backend.sendFallback(command.control, command.seconds);
                } catch (const winrt::hresult_error&) {
                } catch (const std::exception&) {
                }
            }
        } else {
            try {
                current = backend.snapshot(command.id!=0);
                current.sessionCount = backend.lastSessionCount;
                current.sessionIndex = backend.lastSessionIndex;
                backend.tracker.onSuccess();
                backend.fallbackLogged = false;
                if (command.id && command.key==current.key && !stop.stop_requested()) {
                    try { sent = backend.send(command.control,command.seconds); }
                    catch (const winrt::hresult_error&) {}
                }
            } catch (const winrt::hresult_error& error) {
                backend.tracker.onFailure(static_cast<int32_t>(error.code()), nowMs);
                if (backend.tracker.fallbackActive()) {
                    if (!backend.fallbackLogged) {
                        backend.fallbackLogged = true;
                        std::fprintf(stderr,"GSMTC unavailable (0x%08lX), switching to desktop fallback\n",
                                     static_cast<unsigned long>(error.code()));
                    }
                    backend.sessionsListener.revoke();
                    backend.switchSession(nullptr);
                    backend.manager = nullptr;
                    current = safeFallbackSnapshot(true);
                } else {
                    publishSnapshot = false;
                }
            }
        }
        if (command.id) {
            auto previous = receipt.load();
            if ((previous>>1)<command.id) receipt.compare_exchange_strong(previous,(command.id<<1)|uint64_t(sent));
            PostMessageW(window,changed,0,0);
        }
        const bool trackChanged = (current.key != lastSnapshotKey);
        lastSnapshotKey = current.key;
        const bool seekSucceeded = sent && command.control == Control::seek;
        const uint64_t delayMs = pollScheduler.nextDelayMs({
            .playing = current.playing,
            .hasActiveTrack = !current.key.empty(),
            .trackChanged = trackChanged,
            .seekSucceeded = seekSucceeded,
            .eventWoken = eventWoken,
            .fallbackMode = backend.tracker.fallbackActive(),
        });
        const bool allowEventEarlyWake = !current.playing;
        auto last = latest.load();
        if (publishSnapshot && (!last || *last!=current)) {
            latest.store(std::make_shared<Playback>(std::move(current)));
            PostMessageW(window,changed,0,0);
        }
        std::unique_lock lock(mutex);
        signal.wait_for(lock, stop, std::chrono::milliseconds(delayMs), [&] {
            return suspended || !commands.empty() || (allowEventEarlyWake && wakeRequested);
        });
    }
}
}
