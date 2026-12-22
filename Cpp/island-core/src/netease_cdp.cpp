#include "netease_cdp.h"
#include "media_fallback.h"
#include <winsock2.h>
#include <ws2tcpip.h>
#include <iphlpapi.h>
#include <winhttp.h>
#include <winrt/Windows.Data.Json.h>
#include <winrt/Windows.Foundation.Collections.h>
#include <algorithm>
#include <cmath>
#include <filesystem>
#include <vector>

namespace island {
using namespace winrt::Windows::Data::Json;
namespace fs = std::filesystem;

namespace {
struct HttpHandle {
    HINTERNET h{};
    ~HttpHandle() { if (h) WinHttpCloseHandle(h); }
    HttpHandle(const HttpHandle&) = delete;
    HttpHandle& operator=(const HttpHandle&) = delete;
    explicit HttpHandle(HINTERNET handle) : h(handle) {}
};

constexpr char kTimelineJs[] = R"JS((() => {
  if (location.href.split(/[?#]/)[0] !== 'orpheus://orpheus/pub/app.html') throw Error('page_mismatch');
  const element = document.getElementById('root');
  if (!element) throw Error('root_unavailable');
  const key = Object.keys(element).find(k => /^__react(Container|Fiber)\$/.test(k));
  const root = element._reactRootContainer?._internalRoot?.current || element[key]?.current || element[key];
  const stack = root ? [root] : [];
  const seen = new Set();
  const until = Date.now() + 100;
  let playing;
  while (stack.length && seen.size < 4096 && Date.now() < until) {
    const node = stack.pop();
    if (!node || seen.has(node)) continue;
    seen.add(node);
    const props = node.memoizedProps || {};
    for (const candidate of [props.store, props.value?.store, node.stateNode?.store]) {
      if (typeof candidate?.getState === 'function') {
        const state = candidate.getState().playing;
        if (state?.resourceType === 'track' && state.resourceTrackId) { playing = state; break; }
      }
    }
    if (playing) break;
    if (node.sibling) stack.push(node.sibling);
    if (node.child) stack.push(node.child);
  }
  if (!playing || playing.isLoadingFirst || playing.isPlayingVideo) throw Error('track_unavailable');
  const id = String(playing.resourceTrackId);
  const track = playing.curPlaying?.track;
  if (!/^\d+$/.test(id) || !track || String(track.id) !== id) throw Error('metadata_mismatch');
  const duration = Number(track.duration) / 1000 || Number(playing.resourceDuration) || 0;
  const sliders = [...document.querySelectorAll('[aria-label="播放进度调节"]')];
  let hasTimeline = false;
  let position = 0;
  let outDuration = 0;
  if (![1,2].includes(playing.playingState)) throw Error('playback_state_unavailable');
  const restored = playing.restoreResource;
  if (sliders.length === 1 && Number.isFinite(duration) && duration > 0 && duration <= 86400) {
    const percentText = sliders[0].style.getPropertyValue('--track-precent').trim();
    if (/^\d+(\.\d+)?%$/.test(percentText)) {
      const fraction = Number(percentText.slice(0, -1)) / 100;
      if (fraction >= 0 && fraction <= 1) {
        hasTimeline = true;
        outDuration = duration;
        position = restored && Number.isFinite(restored.current) ? restored.current : duration * fraction;
      }
    }
  }
  const albumObj = track.album || track.al || {};
  return {
    songId: id, title: String(track.name || playing.resourceName || ''),
    artist: (track.artists || track.ar || []).map(a => a.name).filter(Boolean).join(' / '),
    album: String(albumObj.name || ''),
    coverUrl: String(albumObj.picUrl || albumObj.blurPicUrl || ''),
    position, duration: outDuration, hasTimeline, playing: playing.playingState === 2,
    controlReady: !restored && typeof playing.playId === 'string' && !!playing.playId
  };
})())JS";

constexpr char kControlJsPrefix[] = R"JS((function(action) {
  if (location.href.split(/[?#]/)[0] !== 'orpheus://orpheus/pub/app.html') throw Error('player_page_mismatch');
  const labels = action === 'play'
    ? ['暂停', '播放', 'Pause', 'Play']
    : action === 'previous'
      ? ['上一首', 'Previous']
      : action === 'next'
        ? ['下一首', 'Next']
        : [];
  for (const label of labels) {
    const btn = document.querySelector(`[aria-label="${label}"]`);
    if (btn && typeof btn.click === 'function') {
      btn.click();
      return {dispatched: true};
    }
  }
  return {dispatched: false};
}))JS";

constexpr char kSeekJsPrefix[] = R"JS((function(expected, seconds, commit) {
  if (location.href.split(/[?#]/)[0] !== 'orpheus://orpheus/pub/app.html') throw Error('player_page_mismatch');
  const element = document.getElementById('root');
  const root = element && element._reactRootContainer;
  const containerKey = element && Object.keys(element).find(key => key.startsWith('__reactContainer$') || key.startsWith('__reactFiber$'));
  const container = containerKey && element[containerKey];
  const fiber = (root && root._internalRoot && root._internalRoot.current) || (container && container.current) || container;
  const queue = fiber ? [fiber] : [];
  const deadline = Date.now() + 120;
  const seen = new Set();
  let store;
  for (let index = 0; index < queue.length && seen.size < 4096 && Date.now() < deadline; index++) {
    const node = queue[index];
    if (!node || seen.has(node)) continue;
    seen.add(node);
    const props = node.memoizedProps || {};
    for (const candidate of [props.store, props.value && props.value.store, node.stateNode && node.stateNode.store]) {
      if (candidate && typeof candidate.getState === 'function' && typeof candidate.dispatch === 'function' && candidate.getState().playing) {
        store = candidate; break;
      }
    }
    if (store) break;
    if (node.child) queue.push(node.child);
    if (node.sibling) queue.push(node.sibling);
  }
  if (!store) throw Error('player_store_unavailable');
  const playing = store.getState().playing;
  const trackId = String(playing.resourceTrackId || '');
  const playId = playing.playId;
  if (!expected || trackId !== expected) throw Error('track_changed');
  if (playing.resourceType !== 'track' || playing.isPlayingVideo || playing.isLoadingFirst || playing.restoreResource || typeof playId !== 'string' || !playId) throw Error('player_not_ready');
  if (commit) {
    store.dispatch({type: 'playing/setPlayingPosition', payload: {duration: seconds}});
  }
  return {dispatched: !!commit, trackId, playId};
}))JS";

bool isCloudMusicProcess(DWORD pid) {
    HANDLE proc = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid);
    if (!proc) return false;
    wchar_t path[32768]{};
    DWORD len = ARRAYSIZE(path);
    bool ok = QueryFullProcessImageNameW(proc, 0, path, &len) != FALSE;
    CloseHandle(proc);
    if (!ok || len == 0) return false;
    auto name = fs::path(std::wstring_view(path, len)).filename().wstring();
    return _wcsicmp(name.c_str(), L"cloudmusic.exe") == 0;
}

bool hasIpv6Listener(uint16_t port) {
    DWORD size = 0;
    if (GetExtendedTcpTable(nullptr, &size, FALSE, AF_INET6, TCP_TABLE_OWNER_PID_LISTENER, 0) != ERROR_INSUFFICIENT_BUFFER) {
        return false;
    }
    if (size < sizeof(DWORD) || size > 1024 * 1024) return true;
    std::vector<BYTE> buf(size);
    if (GetExtendedTcpTable(buf.data(), &size, FALSE, AF_INET6, TCP_TABLE_OWNER_PID_LISTENER, 0) != NO_ERROR) return true;
    auto* table = reinterpret_cast<const MIB_TCP6TABLE_OWNER_PID*>(buf.data());
    for (DWORD i = 0; i < table->dwNumEntries; ++i) {
        uint16_t p = ntohs(static_cast<u_short>(table->table[i].dwLocalPort));
        if (p == port) return true;
    }
    return false;
}

std::optional<JsonObject> evaluate(DWORD pid, uint16_t port, const std::string& expr) {
    auto activePid = NeteaseCdp::findListenerPid(port);
    if (!activePid || *activePid != pid) return {};

    HttpHandle session(WinHttpOpen(L"DotIsle/5.6.4 LocalMusicControl", WINHTTP_ACCESS_TYPE_NO_PROXY, WINHTTP_NO_PROXY_NAME, WINHTTP_NO_PROXY_BYPASS, 0));
    if (!session.h) return {};
    WinHttpSetTimeouts(session.h, 350, 350, 500, 700);
    HttpHandle conn(WinHttpConnect(session.h, L"127.0.0.1", port, 0));
    if (!conn.h) return {};

    // 1. GET /json/list
    HttpHandle listReq(WinHttpOpenRequest(conn.h, L"GET", L"/json/list", nullptr, WINHTTP_NO_REFERER, WINHTTP_DEFAULT_ACCEPT_TYPES, 0));
    if (!listReq.h) return {};
    DWORD noRedirect = WINHTTP_OPTION_REDIRECT_POLICY_NEVER;
    WinHttpSetOption(listReq.h, WINHTTP_OPTION_REDIRECT_POLICY, &noRedirect, sizeof(noRedirect));
    if (!WinHttpSendRequest(listReq.h, WINHTTP_NO_ADDITIONAL_HEADERS, 0, WINHTTP_NO_REQUEST_DATA, 0, 0, 0) ||
        !WinHttpReceiveResponse(listReq.h, nullptr)) return {};

    std::string body;
    while (body.size() < 65536) {
        char buf[4096];
        DWORD read = 0;
        if (!WinHttpReadData(listReq.h, buf, sizeof(buf), &read) || read == 0) break;
        body.append(buf, read);
    }
    JsonArray pages{nullptr};
    if (!JsonArray::TryParse(winrt::to_hstring(body), pages) || pages.Size() > 64) return {};

    std::string wsPath;
    int matchCount = 0;
    for (unsigned i = 0; i < pages.Size(); ++i) {
        auto val = pages.GetAt(i);
        if (val.ValueType() != JsonValueType::Object) continue;
        auto page = val.GetObject();
        auto typeVal = page.TryLookup(L"type");
        if (!typeVal || typeVal.ValueType() != JsonValueType::String || typeVal.GetString() != L"page") continue;
        auto urlVal = page.TryLookup(L"url");
        if (!urlVal || urlVal.ValueType() != JsonValueType::String) continue;
        std::wstring url(urlVal.GetString());
        auto cut = url.find_first_of(L"?#");
        if (cut != std::wstring::npos) url.resize(cut);
        if (url != L"orpheus://orpheus/pub/app.html") continue;
        auto wsVal = page.TryLookup(L"webSocketDebuggerUrl");
        if (!wsVal || wsVal.ValueType() != JsonValueType::String) continue;
        std::string wsUrl = winrt::to_string(wsVal.GetString());
        if (NeteaseCdp::validWebSocketPath(wsUrl, port, wsPath)) ++matchCount;
    }
    if (matchCount != 1 || wsPath.empty()) return {};

    // 2. WebSocket Upgrade + Runtime.evaluate
    std::wstring wPath(wsPath.begin(), wsPath.end());
    HttpHandle wsReq(WinHttpOpenRequest(conn.h, L"GET", wPath.c_str(), nullptr, WINHTTP_NO_REFERER, WINHTTP_DEFAULT_ACCEPT_TYPES, 0));
    if (!wsReq.h) return {};
    WinHttpSetOption(wsReq.h, WINHTTP_OPTION_REDIRECT_POLICY, &noRedirect, sizeof(noRedirect));
    if (!WinHttpSetOption(wsReq.h, WINHTTP_OPTION_UPGRADE_TO_WEB_SOCKET, nullptr, 0)) return {};
    if (!WinHttpSendRequest(wsReq.h, WINHTTP_NO_ADDITIONAL_HEADERS, 0, WINHTTP_NO_REQUEST_DATA, 0, 0, 0) ||
        !WinHttpReceiveResponse(wsReq.h, nullptr)) return {};
    DWORD status = 0, stSize = sizeof(status);
    WinHttpQueryHeaders(wsReq.h, WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER, WINHTTP_HEADER_NAME_BY_INDEX, &status, &stSize, WINHTTP_NO_HEADER_INDEX);
    if (status != 101) return {};

    HttpHandle sock(WinHttpWebSocketCompleteUpgrade(wsReq.h, 0));
    if (!sock.h) return {};

    JsonObject params, cmd;
    params.SetNamedValue(L"expression", JsonValue::CreateStringValue(winrt::to_hstring(expr)));
    params.SetNamedValue(L"returnByValue", JsonValue::CreateBooleanValue(true));
    params.SetNamedValue(L"awaitPromise", JsonValue::CreateBooleanValue(false));
    params.SetNamedValue(L"timeout", JsonValue::CreateNumberValue(600));
    cmd.SetNamedValue(L"id", JsonValue::CreateNumberValue(1));
    cmd.SetNamedValue(L"method", JsonValue::CreateStringValue(L"Runtime.evaluate"));
    cmd.SetNamedValue(L"params", params);
    std::string payload = winrt::to_string(cmd.Stringify());

    if (WinHttpWebSocketSend(sock.h, WINHTTP_WEB_SOCKET_UTF8_MESSAGE_BUFFER_TYPE, payload.data(), static_cast<DWORD>(payload.size())) != ERROR_SUCCESS) {
        return {};
    }

    std::string msg;
    for (int iter = 0; iter < 16; ++iter) {
        char buf[8192];
        DWORD read = 0;
        WINHTTP_WEB_SOCKET_BUFFER_TYPE kind{};
        if (WinHttpWebSocketReceive(sock.h, buf, sizeof(buf), &read, &kind) != ERROR_SUCCESS) return {};
        if (kind == WINHTTP_WEB_SOCKET_CLOSE_BUFFER_TYPE) return {};
        if (msg.size() + read > 65536) return {};
        msg.append(buf, read);
        if (kind == WINHTTP_WEB_SOCKET_UTF8_MESSAGE_BUFFER_TYPE) {
            JsonObject reply{nullptr};
            if (JsonObject::TryParse(winrt::to_hstring(msg), reply)) {
                auto idVal = reply.TryLookup(L"id");
                if (idVal && idVal.ValueType() == JsonValueType::Number && idVal.GetNumber() == 1.0) {
                    return reply;
                }
            }
            msg.clear();
        }
    }
    return {};
}
} // namespace

bool NeteaseCdp::validWebSocketPath(std::string_view url, uint16_t port, std::string& outPath) {
    std::string prefix = "ws://127.0.0.1:" + std::to_string(port);
    if (!url.starts_with(prefix)) return false;
    auto path = url.substr(prefix.size());
    constexpr std::string_view marker = "/devtools/page/";
    if (!path.starts_with(marker)) return false;
    auto id = path.substr(marker.size());
    if (id.empty() || id.size() > 128) return false;
    for (char c : id) {
        if (!std::isalnum(static_cast<unsigned char>(c)) && c != '-') return false;
    }
    outPath = std::string(path);
    return true;
}

bool NeteaseCdp::validSongId(std::wstring_view songId) {
    if (songId.empty() || songId.size() > 32) return false;
    return std::ranges::all_of(songId, [](wchar_t c) { return c >= L'0' && c <= L'9'; });
}

bool NeteaseCdp::isTrustedCoverUrl(std::wstring_view url) {
    return isTrustedNeteaseCoverUrl(url);
}

std::optional<DWORD> NeteaseCdp::findListenerPid(uint16_t port) {
    if (hasIpv6Listener(port)) return {};
    DWORD size = 0;
    if (GetExtendedTcpTable(nullptr, &size, FALSE, AF_INET, TCP_TABLE_OWNER_PID_LISTENER, 0) != ERROR_INSUFFICIENT_BUFFER) {
        return {};
    }
    if (size < sizeof(DWORD) || size > 1024 * 1024) return {};
    std::vector<BYTE> buf(size);
    if (GetExtendedTcpTable(buf.data(), &size, FALSE, AF_INET, TCP_TABLE_OWNER_PID_LISTENER, 0) != NO_ERROR) return {};
    auto* table = reinterpret_cast<const MIB_TCPTABLE_OWNER_PID*>(buf.data());
    constexpr DWORD loopback = 0x0100007Fu; // 127.0.0.1 in network byte order (little endian)
    DWORD foundPid = 0;
    for (DWORD i = 0; i < table->dwNumEntries; ++i) {
        const auto& row = table->table[i];
        uint16_t p = ntohs(static_cast<u_short>(row.dwLocalPort));
        if (p != port) continue;
        if (row.dwLocalAddr != loopback) return {};
        if (foundPid && foundPid != row.dwOwningPid) return {};
        foundPid = row.dwOwningPid;
    }
    if (!foundPid || !isCloudMusicProcess(foundPid)) return {};
    return foundPid;
}

std::optional<NeteaseCdp::Timeline> NeteaseCdp::readTimeline(DWORD pid, uint16_t port) {
    auto reply = evaluate(pid, port, kTimelineJs);
    if (!reply) return {};
    if (reply->HasKey(L"error")) return {};
    auto resVal = reply->TryLookup(L"result");
    if (!resVal || resVal.ValueType() != JsonValueType::Object) return {};
    auto resObj = resVal.GetObject();
    if (resObj.HasKey(L"exceptionDetails")) return {};
    auto innerVal = resObj.TryLookup(L"result");
    if (!innerVal || innerVal.ValueType() != JsonValueType::Object) return {};
    auto valVal = innerVal.GetObject().TryLookup(L"value");
    if (!valVal || valVal.ValueType() != JsonValueType::Object) return {};
    auto parsed = parseNeteaseCdpTimelineJson(winrt::to_string(valVal.GetObject().Stringify()), GetTickCount64());
    if (!parsed) return {};

    Timeline out;
    out.songId = std::move(parsed->songId);
    out.title = std::move(parsed->title);
    out.artist = std::move(parsed->artist);
    out.album = std::move(parsed->album);
    out.coverUrl = std::move(parsed->coverUrl);
    out.position = parsed->position;
    out.duration = parsed->duration;
    out.playing = parsed->playing;
    out.hasTimeline = parsed->hasTimeline;
    out.controlReady = parsed->controlReady;
    out.capturedMs = parsed->capturedMs;
    return out;
}

bool NeteaseCdp::control(DWORD pid, uint16_t port, std::string_view action) {
    if (action != "play" && action != "previous" && action != "next") return false;
    std::string expr = std::string(kControlJsPrefix) + "(\"" + std::string(action) + "\")";
    auto reply = evaluate(pid, port, expr);
    if (!reply || reply->HasKey(L"error")) return false;
    auto resVal = reply->TryLookup(L"result");
    if (!resVal || resVal.ValueType() != JsonValueType::Object) return false;
    auto resObj = resVal.GetObject();
    if (resObj.HasKey(L"exceptionDetails")) return false;
    auto innerVal = resObj.TryLookup(L"result");
    if (!innerVal || innerVal.ValueType() != JsonValueType::Object) return false;
    auto valVal = innerVal.GetObject().TryLookup(L"value");
    if (!valVal || valVal.ValueType() != JsonValueType::Object) return false;
    auto dispVal = valVal.GetObject().TryLookup(L"dispatched");
    return dispVal && dispVal.ValueType() == JsonValueType::Boolean && dispVal.GetBoolean();
}

bool NeteaseCdp::seek(DWORD pid, uint16_t port, std::wstring_view songId, double seconds) {
    if (!validSongId(songId) || !std::isfinite(seconds) || seconds < 0.0 || seconds > 86400.0) return false;
    std::string idAscii;
    idAscii.reserve(songId.size());
    for (wchar_t c : songId) idAscii.push_back(static_cast<char>(c));
    std::string expr = std::string(kSeekJsPrefix) + "(\"" + idAscii + "\", " + std::to_string(seconds) + ", true)";
    auto reply = evaluate(pid, port, expr);
    if (!reply || reply->HasKey(L"error")) return false;
    auto resVal = reply->TryLookup(L"result");
    if (!resVal || resVal.ValueType() != JsonValueType::Object) return false;
    auto resObj = resVal.GetObject();
    if (resObj.HasKey(L"exceptionDetails")) return false;
    auto innerVal = resObj.TryLookup(L"result");
    if (!innerVal || innerVal.ValueType() != JsonValueType::Object) return false;
    auto valVal = innerVal.GetObject().TryLookup(L"value");
    if (!valVal || valVal.ValueType() != JsonValueType::Object) return false;
    auto dispVal = valVal.GetObject().TryLookup(L"dispatched");
    return dispVal && dispVal.ValueType() == JsonValueType::Boolean && dispVal.GetBoolean();
}

} // namespace island
