#include "qq_transport.h"
#include "handles.h"
#include <winrt/Windows.Data.Json.h>
#include <algorithm>
#include <filesystem>

namespace island {
using namespace winrt::Windows::Data::Json;
namespace fs = std::filesystem;

namespace {
constexpr size_t kMaxLine = 65536;
constexpr wchar_t kPipeName[] = L"\\\\.\\pipe\\y.qq.com\\QQMusicTransportServer";
constexpr char kLoginFrame[] = "{\"cmd\":\"login\",\"params\":{\"appName\":\"DotIsle\",\"appKey\":\"DotIsle\"}}\n";

std::wstring trimCopy(std::wstring_view v) {
    while (!v.empty() && iswspace(v.front()))
        v.remove_prefix(1);
    while (!v.empty() && iswspace(v.back()))
        v.remove_suffix(1);
    return std::wstring(v);
}

std::wstring fieldStr(const JsonObject& obj, const wchar_t* key) {
    auto val = obj.TryLookup(key);
    if (!val || val.ValueType() != JsonValueType::String) return {};
    return trimCopy(val.GetString());
}

std::optional<uint64_t> fieldU64(const JsonObject& obj, const wchar_t* key) {
    auto val = obj.TryLookup(key);
    if (!val) return {};
    if (val.ValueType() == JsonValueType::Number) {
        double d = val.GetNumber();
        if (d >= 0.0 && d < 1e16) return static_cast<uint64_t>(d);
    } else if (val.ValueType() == JsonValueType::String) {
        try {
            auto s = std::wstring(val.GetString());
            if (!s.empty()) return std::stoull(s);
        } catch (...) {}
    }
    return {};
}

std::wstring parseSongId(const JsonObject& data) {
    for (auto key : {L"songmid", L"mid"}) {
        auto mid = fieldStr(data, key);
        if (mid.size() >= 8 && mid.size() <= 32 &&
            std::ranges::all_of(mid, [](wchar_t c) { return iswalnum(c) != 0; })) {
            return L"qq:" + mid;
        }
    }
    for (auto key : {L"songid", L"id"}) {
        if (auto id = fieldU64(data, key); id && *id >= 1 && *id < 10000000000000000ULL) {
            return L"qqid:" + std::to_wstring(*id);
        }
    }
    return {};
}

bool verifiedQqOwner(HANDLE pipeHandle) {
    ULONG pid = 0;
    if (!GetNamedPipeServerProcessId(pipeHandle, &pid) || pid == 0) return false;
    HANDLE proc = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid);
    if (!proc) return false;
    wchar_t path[32768]{};
    DWORD len = ARRAYSIZE(path);
    bool ok = QueryFullProcessImageNameW(proc, 0, path, &len) != FALSE;
    CloseHandle(proc);
    if (!ok || len == 0) return false;
    auto file = fs::path(std::wstring_view(path, len)).filename().wstring();
    return _wcsicmp(file.c_str(), L"QQMusic.exe") == 0;
}
} // namespace

QqTransport::~QqTransport() {
    disconnect();
}

void QqTransport::disconnect() {
    if (pipe != INVALID_HANDLE_VALUE) {
        CloseHandle(pipe);
        pipe = INVALID_HANDLE_VALUE;
    }
    pending.clear();
    ready = false;
    status = Status::unknown;
    song = {};
}

bool QqTransport::acceptMessage(std::string_view jsonLine, ULONGLONG nowMs) {
    JsonObject root{nullptr};
    if (!JsonObject::TryParse(winrt::to_hstring(jsonLine), root)) return false;

    if (fieldStr(root, L"reply") == L"login") {
        auto code = fieldU64(root, L"code");
        if (!code || *code != 0) return false;
        ready = true;
        return true;
    }
    if (!ready) return true;
    auto dataVal = root.TryLookup(L"data");
    if (!dataVal || dataVal.ValueType() != JsonValueType::Object) return true;
    auto data = dataVal.GetObject();

    auto notify = fieldStr(root, L"notify");
    if (notify == L"song") {
        auto title = fieldStr(data, L"title");
        auto artist = fieldStr(data, L"singer");
        auto album = fieldStr(data, L"album");
        auto id = parseSongId(data);
        bool changed = title != song.title || artist != song.artist || album != song.album ||
                       (!id.empty() && !song.songId.empty() && id != song.songId);
        if (changed) {
            song.hasProgress = false;
            song.position = song.duration = 0.0;
            song.lyric.clear();
        }
        song.title = std::move(title);
        song.artist = std::move(artist);
        song.album = std::move(album);
        if (!id.empty() || changed) song.songId = std::move(id);
    } else if (notify == L"status") {
        auto val = fieldU64(data, L"value");
        if (!val) return true;
        switch (*val) {
        case 2:
            status = Status::stopped;
            break;
        case 3:
            status = Status::playing;
            break;
        case 4:
            status = Status::paused;
            break;
        default:
            status = Status::unknown;
            break;
        }
        song.playing = (status == Status::playing);
        if (status == Status::stopped || status == Status::unknown) song.lyric.clear();
    } else if (notify == L"lyric") {
        if (song.title.empty() || status == Status::stopped) return true;
        auto line = fieldStr(data, L"text");
        if (line.size() <= 4096) song.lyric = std::move(line);
    } else if (notify == L"progress") {
        auto dur = fieldU64(data, L"duration");
        auto pos = fieldU64(data, L"playtime");
        if (dur && pos && *dur > 0 && *dur <= 86400000ULL && *pos <= *dur && !song.title.empty()) {
            song.duration = static_cast<double>(*dur) / 1000.0;
            song.position = static_cast<double>(*pos) / 1000.0;
            song.hasProgress = true;
            song.updatedMs = nowMs;
        }
    }
    return true;
}

std::optional<QqTransport::Sample> QqTransport::current() const {
    if (!ready || song.title.empty() || status == Status::unknown || status == Status::stopped) return {};
    return song;
}

bool QqTransport::connect(ULONGLONG nowMs) {
    UniqueHandle handle(CreateFileW(kPipeName, GENERIC_READ | GENERIC_WRITE, 0, nullptr, OPEN_EXISTING,
                                    SECURITY_SQOS_PRESENT | SECURITY_IDENTIFICATION, nullptr));
    if (!handle) return false;
    if (!verifiedQqOwner(handle.get())) return false;
    DWORD written = 0;
    if (!WriteFile(handle.get(), kLoginFrame, static_cast<DWORD>(sizeof(kLoginFrame) - 1), &written, nullptr) ||
        written != sizeof(kLoginFrame) - 1) {
        return false;
    }
    if (pipe && pipe != INVALID_HANDLE_VALUE) CloseHandle(pipe);
    pipe = handle.release();
    openedMs = nowMs;
    pending.clear();
    ready = false;
    status = Status::unknown;
    song = {};
    return true;
}

bool QqTransport::drain(ULONGLONG nowMs) {
    if (!ready && nowMs - openedMs > 1500) return false;
    for (int iter = 0; iter < 4; ++iter) {
        DWORD available = 0;
        if (!PeekNamedPipe(pipe, nullptr, 0, nullptr, &available, nullptr)) return false;
        if (available == 0) break;
        char buffer[8192];
        DWORD take = std::min<DWORD>(available, sizeof(buffer));
        DWORD read = 0;
        if (!ReadFile(pipe, buffer, take, &read, nullptr) || read == 0) return false;
        size_t start = 0;
        for (size_t i = 0; i < read; ++i) {
            if (buffer[i] == '\n') {
                size_t len = i - start;
                if (pending.size() + len > kMaxLine) return false;
                pending.append(buffer + start, len);
                if (!pending.empty() && !acceptMessage(pending, nowMs)) return false;
                pending.clear();
                start = i + 1;
            }
        }
        if (start < read) {
            size_t len = read - start;
            if (pending.size() + len > kMaxLine) return false;
            pending.append(buffer + start, len);
        }
    }
    return true;
}

std::optional<QqTransport::Sample> QqTransport::poll(bool allowed, ULONGLONG nowMs) {
    if (!allowed) {
        disconnect();
        retryAtMs = 0;
        return {};
    }
    if (pipe == INVALID_HANDLE_VALUE && nowMs >= retryAtMs) {
        retryAtMs = nowMs + 5000;
        connect(nowMs);
    }
    if (pipe != INVALID_HANDLE_VALUE && !drain(nowMs)) {
        disconnect();
        retryAtMs = nowMs + 5000;
    }
    return current();
}

} // namespace island
