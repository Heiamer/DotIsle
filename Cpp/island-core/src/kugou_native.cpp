#include "kugou_native.h"
#include "handles.h"
#include "kugou_mem_layout.h"
#include "media_fallback.h"
#include <tlhelp32.h>
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <cwctype>
#include <fstream>
#include <mutex>
#include <unordered_map>
#include <vector>

namespace island {
namespace {

constexpr uint64_t kMaxModuleFileBytes = 64ull * 1024ull * 1024ull;
constexpr size_t kMaxCaptionBytes = 2048u;
constexpr size_t kMaxSigCacheEntries = 8u;

bool isUserPointer(uint64_t ptr, size_t len) noexcept {
    return ptr >= 0x10000ull && len <= 0x0000800000000000ull && ptr <= 0x0000800000000000ull - len;
}

std::wstring queryProcessPath(DWORD pid) {
    UniqueHandle h(OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid));
    if (!h) return {};
    wchar_t buf[1024]{};
    DWORD len = ARRAYSIZE(buf);
    if (QueryFullProcessImageNameW(h.get(), 0, buf, &len) && len > 0) return std::wstring(buf, len);
    return {};
}

class ReadOnlyProcess {
public:
    HANDLE handle = nullptr;
    ReadOnlyProcess() = default;
    explicit ReadOnlyProcess(HANDLE h) noexcept : handle(h) {}
    ~ReadOnlyProcess() {
        if (handle) CloseHandle(handle);
    }
    ReadOnlyProcess(const ReadOnlyProcess&) = delete;
    ReadOnlyProcess& operator=(const ReadOnlyProcess&) = delete;
    ReadOnlyProcess(ReadOnlyProcess&& o) noexcept : handle(o.handle) { o.handle = nullptr; }
    ReadOnlyProcess& operator=(ReadOnlyProcess&& o) noexcept {
        if (this != &o) {
            if (handle) CloseHandle(handle);
            handle = o.handle;
            o.handle = nullptr;
        }
        return *this;
    }

    bool alive() const noexcept {
        if (!handle) return false;
        DWORD code = 0;
        return GetExitCodeProcess(handle, &code) != FALSE && code == STILL_ACTIVE;
    }

    bool readInto(uint64_t addr, void* out, size_t len) const noexcept {
        if (!handle || !out || len == 0 || !isUserPointer(addr, len)) return false;
        SIZE_T actual = 0;
        return ReadProcessMemory(handle, reinterpret_cast<LPCVOID>(addr), out, len, &actual) != FALSE &&
               actual == len;
    }

    template <typename T>
    std::optional<T> readPod(uint64_t addr) const noexcept {
        T value{};
        if (!readInto(addr, &value, sizeof(T))) return std::nullopt;
        return value;
    }
};

struct LoadedModule {
    std::wstring name;
    std::filesystem::path path;
    uint64_t base = 0;
    size_t size = 0;

    bool contains(uint64_t addr) const noexcept {
        return addr >= base && (addr - base) < size;
    }

    std::optional<uint64_t> address(size_t offset, size_t len) const noexcept {
        if (offset > size || size - offset < len) return std::nullopt;
        return base + offset;
    }
};

std::vector<LoadedModule> enumerateModules(DWORD pid) {
    std::vector<LoadedModule> out;
    UniqueHandle snap(CreateToolhelp32Snapshot(TH32CS_SNAPMODULE | TH32CS_SNAPMODULE32, pid));
    if (!snap) return out;
    MODULEENTRY32W me{};
    me.dwSize = sizeof(me);
    if (Module32FirstW(snap.get(), &me)) {
        do {
            out.push_back(LoadedModule{
                me.szModule,
                std::filesystem::path(me.szExePath),
                reinterpret_cast<uint64_t>(me.modBaseAddr),
                static_cast<size_t>(me.modBaseSize),
            });
        } while (Module32NextW(snap.get(), &me));
    }
    return out;
}

std::optional<LoadedModule> findModule(const std::vector<LoadedModule>& mods, const wchar_t* name) {
    for (const auto& m : mods) {
        if (_wcsicmp(m.name.c_str(), name) == 0) return m;
    }
    return std::nullopt;
}

std::optional<kugou_layout::PeBuildFingerprint> readProcessFingerprint(const ReadOnlyProcess& proc, uint64_t base) {
    uint8_t header[4096]{};
    if (!proc.readInto(base, header, sizeof(header))) return std::nullopt;
    return kugou_layout::parsePeBuildFingerprint(header);
}

std::optional<kugou_layout::PeBuildFingerprint> readFileFingerprint(const std::filesystem::path& path) {
    std::ifstream f(path, std::ios::binary);
    if (!f) return std::nullopt;
    uint8_t header[4096]{};
    f.read(reinterpret_cast<char*>(header), sizeof(header));
    const auto got = f.gcount();
    if (got < 0x40) return std::nullopt;
    return kugou_layout::parsePeBuildFingerprint(std::span<const uint8_t>(header, static_cast<size_t>(got)));
}

std::optional<kugou_layout::FileVersionQuad> readFileVersion(const std::filesystem::path& path) {
    DWORD dummy = 0;
    const DWORD size = GetFileVersionInfoSizeW(path.c_str(), &dummy);
    if (size == 0 || size > 1024u * 1024u) return std::nullopt;
    std::vector<uint8_t> buf(size);
    if (!GetFileVersionInfoW(path.c_str(), 0, size, buf.data())) return std::nullopt;
    void* root = nullptr;
    UINT len = 0;
    if (!VerQueryValueW(buf.data(), L"\\", &root, &len) || !root || len < sizeof(VS_FIXEDFILEINFO)) {
        return std::nullopt;
    }
    VS_FIXEDFILEINFO fixed{};
    std::memcpy(&fixed, root, sizeof(fixed));
    if (fixed.dwSignature != 0xFEEF04BDu) return std::nullopt;
    return kugou_layout::FileVersionQuad{
        static_cast<uint16_t>(fixed.dwFileVersionMS >> 16),
        static_cast<uint16_t>(fixed.dwFileVersionMS & 0xFFFFu),
        static_cast<uint16_t>(fixed.dwFileVersionLS >> 16),
        static_cast<uint16_t>(fixed.dwFileVersionLS & 0xFFFFu),
    };
}

std::optional<std::wstring> readUtf16Caption(const ReadOnlyProcess& proc, uint64_t addr) {
    if (!isUserPointer(addr, 2u)) return std::nullopt;
    constexpr size_t kPageSize = 4096u;
    std::vector<uint8_t> raw;
    raw.reserve(256u);
    uint64_t cursor = addr;
    while (raw.size() < kMaxCaptionBytes) {
        const size_t remaining = kMaxCaptionBytes - raw.size();
        const size_t toPageEnd = kPageSize - static_cast<size_t>(cursor & (kPageSize - 1u));
        const size_t chunkLen = std::min(remaining, toPageEnd);
        const size_t prevPairs = raw.size() / 2u;
        const size_t baseOff = raw.size();
        raw.resize(baseOff + chunkLen);
        if (!proc.readInto(cursor, raw.data() + baseOff, chunkLen)) return std::nullopt;
        const size_t pairs = raw.size() / 2u;
        for (size_t idx = prevPairs; idx < pairs; ++idx) {
            if (raw[idx * 2u] == 0 && raw[idx * 2u + 1u] == 0) {
                raw.resize(idx * 2u);
                goto done;
            }
        }
        cursor += chunkLen;
    }
done:
    const size_t wcharCount = raw.size() / 2u;
    if (wcharCount == 0) return std::nullopt;
    std::wstring text(wcharCount, L'\0');
    std::memcpy(text.data(), raw.data(), wcharCount * 2u);
    while (!text.empty() && std::iswspace(text.front())) text.erase(text.begin());
    while (!text.empty() && std::iswspace(text.back())) text.pop_back();
    if (text.empty()) return std::nullopt;
    return text;
}

std::optional<std::pair<std::wstring, std::wstring>> parseKuGouTitle(std::wstring_view raw) {
    if (auto parsed = parseDesktopWindowTitle(DesktopPlayerKind::kugou, raw)) {
        return std::make_pair(std::move(parsed->title), std::move(parsed->artist));
    }
    std::wstring trimmed(raw);
    while (!trimmed.empty() && std::iswspace(trimmed.front())) trimmed.erase(trimmed.begin());
    while (!trimmed.empty() && std::iswspace(trimmed.back())) trimmed.pop_back();
    if (trimmed.empty() || isIdleWindowTitle(trimmed)) return std::nullopt;
    const auto sep = trimmed.find(L" - ");
    if (sep == std::wstring::npos) return std::make_pair(trimmed, std::wstring{});
    std::wstring artist = trimmed.substr(0, sep);
    std::wstring title = trimmed.substr(sep + 3u);
    while (!artist.empty() && std::iswspace(artist.back())) artist.pop_back();
    while (!title.empty() && std::iswspace(title.front())) title.erase(title.begin());
    if (title.empty()) return std::nullopt;
    std::ranges::replace(artist, L'、', L',');
    return std::make_pair(std::move(title), std::move(artist));
}

std::optional<std::wstring> readWindowCaption(DWORD pid) {
    struct Ctx {
        DWORD pid = 0;
        std::wstring found;
    } ctx{pid, {}};
    EnumWindows([](HWND hwnd, LPARAM lp) -> BOOL {
        auto* c = reinterpret_cast<Ctx*>(lp);
        DWORD owner = 0;
        GetWindowThreadProcessId(hwnd, &owner);
        if (owner != c->pid) return TRUE;
        if ((GetWindowLongW(hwnd, GWL_EXSTYLE) & WS_EX_TOOLWINDOW) != 0) return TRUE;
        if (GetWindow(hwnd, GW_OWNER) != nullptr) return TRUE;
        const int len = GetWindowTextLengthW(hwnd);
        if (len <= 0 || len > 512) return TRUE;
        std::wstring buf(static_cast<size_t>(len) + 1u, L'\0');
        const int copied = GetWindowTextW(hwnd, buf.data(), len + 1);
        if (copied <= 0) return TRUE;
        buf.resize(static_cast<size_t>(copied));
        if (parseDesktopWindowTitle(DesktopPlayerKind::kugou, buf)) {
            c->found = std::move(buf);
            return FALSE;
        }
        return TRUE;
    }, reinterpret_cast<LPARAM>(&ctx));
    if (ctx.found.empty()) return std::nullopt;
    return ctx.found;
}

struct SigCacheEntry {
    std::wstring pathLower;
    uint64_t fileSize = 0;
    uint64_t mtimeTicks = 0;
    std::optional<kugou_layout::KuGouModuleLayout> layout;
};

std::mutex g_sigCacheMutex;
std::vector<SigCacheEntry> g_sigCache;

std::optional<kugou_layout::KuGouModuleLayout> resolveCachedSignature(const std::filesystem::path& dllPath) {
    std::error_code ec;
    const auto fsize = std::filesystem::file_size(dllPath, ec);
    if (ec || fsize == 0 || fsize > kMaxModuleFileBytes) return std::nullopt;
    const auto mtime = std::filesystem::last_write_time(dllPath, ec);
    if (ec) return std::nullopt;
    const uint64_t ticks = static_cast<uint64_t>(mtime.time_since_epoch().count());
    std::wstring key = dllPath.wstring();
    for (auto& ch : key) ch = static_cast<wchar_t>(std::towlower(ch));

    {
        std::lock_guard lk(g_sigCacheMutex);
        for (const auto& entry : g_sigCache) {
            if (entry.pathLower == key && entry.fileSize == fsize && entry.mtimeTicks == ticks) {
                return entry.layout;
            }
        }
    }

    std::ifstream f(dllPath, std::ios::binary);
    if (!f) return std::nullopt;
    std::vector<uint8_t> bytes(static_cast<size_t>(fsize));
    if (!f.read(reinterpret_cast<char*>(bytes.data()), static_cast<std::streamsize>(fsize))) return std::nullopt;
    auto layout = kugou_layout::resolveKuGouModuleLayout(bytes);

    {
        std::lock_guard lk(g_sigCacheMutex);
        if (g_sigCache.size() >= kMaxSigCacheEntries) g_sigCache.clear();
        g_sigCache.push_back(SigCacheEntry{std::move(key), fsize, ticks, layout});
    }
    return layout;
}

struct KuGouReader {
    enum class Mode { Profile, Signature };

    KuGouTarget target;
    ReadOnlyProcess proc;
    Mode mode = Mode::Signature;
    LoadedModule kugouMod;
    LoadedModule playerMod;
    std::optional<LoadedModule> quartzMod;
    kugou_layout::KuGouBuildLayout profileLayout{};
    kugou_layout::KuGouModuleLayout sigLayout{};

    static std::optional<KuGouReader> connect(const KuGouTarget& target, std::string* err) {
        HANDLE raw = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION | PROCESS_VM_READ, FALSE, target.pid);
        if (!raw) {
            if (err) *err = "OpenProcess read-only denied";
            return std::nullopt;
        }
        ReadOnlyProcess proc(raw);
        auto mods = enumerateModules(target.pid);
        auto kugou = findModule(mods, L"kugou.dll");
        if (!kugou) {
            if (err) *err = "kugou.dll not found";
            return std::nullopt;
        }
        const auto kugouFp = readProcessFingerprint(proc, kugou->base);
        const auto kugouDiskFp = readFileFingerprint(kugou->path);
        if (kugouFp && kugouDiskFp && *kugouFp != *kugouDiskFp) {
            if (err) *err = "kugou.dll loaded/disk fingerprint mismatch";
            return std::nullopt;
        }

        // 1. 优先匹配已知构建的 PE 构建指纹档案（支持精确 DirectShow 播放态）
        if (auto player = findModule(mods, L"kgplayer.dll")) {
            const auto playerFp = readProcessFingerprint(proc, player->base);
            const auto playerVer = readFileVersion(player->path);
            const auto kugouVer = readFileVersion(kugou->path);
            if (auto prof = kugou_layout::matchKuGouBuildProfile(playerFp, kugouFp, playerVer, kugouVer)) {
                KuGouReader r;
                r.target = target;
                r.proc = std::move(proc);
                r.mode = Mode::Profile;
                r.kugouMod = std::move(*kugou);
                r.playerMod = std::move(*player);
                r.quartzMod = findModule(mods, L"quartz.dll");
                r.profileLayout = *prof;
                return r;
            }
        }

        // 2. 跨版本自适配：x64 PE32+ 签名扫描反解单例与虚表 RVA
        if (auto sig = resolveCachedSignature(kugou->path)) {
            KuGouReader r;
            r.target = target;
            r.proc = std::move(proc);
            r.mode = Mode::Signature;
            r.kugouMod = std::move(*kugou);
            r.sigLayout = *sig;
            return r;
        }

        if (err) *err = "unsupported kugou build";
        return std::nullopt;
    }

    std::optional<uint64_t> followChain(uint64_t rootAddr, const std::array<size_t, 4>& offsets, size_t count) const {
        uint64_t cur = rootAddr;
        for (size_t i = 0; i < count; ++i) {
            auto next = proc.readPod<uint64_t>(cur);
            if (!next || *next == 0) return std::nullopt;
            if (*next > std::numeric_limits<uint64_t>::max() - offsets[i]) return std::nullopt;
            cur = *next + offsets[i];
        }
        return cur;
    }

    std::optional<bool> readQuartzPlaying() {
        if (!quartzMod) {
            auto mods = enumerateModules(target.pid);
            quartzMod = findModule(mods, L"quartz.dll");
            if (!quartzMod) return std::nullopt;
        }
        auto root = playerMod.address(profileLayout.graphRva, 8u);
        if (!root) return std::nullopt;
        static constexpr std::array<size_t, 4> kGraphOffsets{0xC0u, 0xB8u, 0u, 0u};
        auto slot = followChain(*root, kGraphOffsets, 2u);
        if (!slot) return std::nullopt;
        auto filter = proc.readPod<uint64_t>(*slot);
        if (!filter || *filter == 0) return std::nullopt;
        auto vtbl = proc.readPod<uint64_t>(*filter);
        if (!vtbl || !quartzMod->contains(*vtbl)) {
            quartzMod.reset();
            return std::nullopt;
        }
        auto state = proc.readPod<int32_t>(*filter + 0x28u);
        if (!state) return std::nullopt;
        if (*state == 1) return false;
        if (*state == 2) return true;
        return std::nullopt;
    }

    std::optional<KuGouNativeSample> sampleProfileOnce() {
        auto posAddr = playerMod.address(profileLayout.positionRva, 8u);
        auto durRoot = kugouMod.address(profileLayout.durationRva, 8u);
        if (!posAddr || !durRoot) return std::nullopt;
        auto posSec = proc.readPod<double>(*posAddr);
        if (!posSec || !std::isfinite(*posSec) || *posSec < 0.0 || *posSec > 86402.0) return std::nullopt;
        auto durAddr = followChain(*durRoot, profileLayout.durationChain, profileLayout.durationChainLen);
        if (!durAddr) return std::nullopt;
        auto rawDur = proc.readPod<int32_t>(*durAddr);
        if (!rawDur || *rawDur <= 0) return std::nullopt;
        const int64_t durationMs = static_cast<int64_t>(*rawDur) * profileLayout.durationMsPerUnit;
        const int64_t positionMs = static_cast<int64_t>(std::llround(*posSec * 1000.0));
        if (!kugou_layout::isValidKuGouTimelineMs(durationMs, positionMs)) return std::nullopt;

        auto caption = readWindowCaption(target.pid);
        std::wstring title, artist;
        if (caption) {
            if (auto parsed = parseKuGouTitle(*caption)) {
                title = std::move(parsed->first);
                artist = std::move(parsed->second);
            }
        }
        auto state = readQuartzPlaying();
        KuGouNativeSample s;
        s.title = std::move(title);
        s.artist = std::move(artist);
        s.duration = static_cast<double>(durationMs) / 1000.0;
        s.position = std::min(static_cast<double>(positionMs) / 1000.0, s.duration);
        s.playing = state;
        s.capturedMs = GetTickCount64();
        return s;
    }

    std::optional<KuGouNativeSample> sampleSignature(std::string* err) const {
        auto rootAddr = kugouMod.address(sigLayout.rootRva, 8u);
        auto expectedPlayerVtbl = kugouMod.address(sigLayout.playerVtableRva, 8u);
        auto expectedSongVtbl = kugouMod.address(sigLayout.songVtableRva, 8u);
        if (!rootAddr || !expectedPlayerVtbl || !expectedSongVtbl) return std::nullopt;

        auto playerAddr = proc.readPod<uint64_t>(*rootAddr);
        if (!playerAddr || *playerAddr == 0) return std::nullopt;

        constexpr size_t kPlayerReadLen = kugou_layout::kSongPointerOffset + 8u;
        uint8_t playerBytes[kPlayerReadLen]{};
        if (!proc.readInto(*playerAddr, playerBytes, kPlayerReadLen)) return std::nullopt;
        uint64_t playerVtbl = 0, songAddr = 0;
        std::memcpy(&playerVtbl, playerBytes, 8u);
        std::memcpy(&songAddr, playerBytes + kugou_layout::kSongPointerOffset, 8u);
        if (playerVtbl != *expectedPlayerVtbl || songAddr == 0) {
            if (err) *err = "player vtable mismatch";
            return std::nullopt;
        }

        constexpr size_t kSongReadLen = kugou_layout::kMixSongIdOffset + 4u;
        uint8_t songBytes[kSongReadLen]{};
        if (!proc.readInto(songAddr, songBytes, kSongReadLen)) return std::nullopt;
        uint64_t songVtbl = 0, captionAddr = 0;
        int32_t durMsI32 = 0;
        int64_t posMs = 0;
        uint32_t mixSongId = 0;
        std::memcpy(&songVtbl, songBytes, 8u);
        std::memcpy(&captionAddr, songBytes + kugou_layout::kCaptionPointerOffset, 8u);
        std::memcpy(&durMsI32, songBytes + kugou_layout::kDurationOffset, 4u);
        std::memcpy(&posMs, songBytes + kugou_layout::kPositionOffset, 8u);
        std::memcpy(&mixSongId, songBytes + kugou_layout::kMixSongIdOffset, 4u);
        if (songVtbl != *expectedSongVtbl) {
            if (err) *err = "song vtable mismatch";
            return std::nullopt;
        }
        const int64_t durationMs = static_cast<int64_t>(durMsI32);
        auto caption = readUtf16Caption(proc, captionAddr);
        if (!caption) return std::nullopt;

        // 防切歌撕裂重读：核对标题指针、总时长和 MixSongId 与首次读取一致
        constexpr size_t kRereadStart = kugou_layout::kCaptionPointerOffset;
        constexpr size_t kRereadLen = kugou_layout::kMixSongIdOffset + 4u - kRereadStart;
        uint8_t reread[kRereadLen]{};
        if (!proc.readInto(songAddr + kRereadStart, reread, kRereadLen)) return std::nullopt;
        uint64_t captionAddr2 = 0;
        int32_t durMs2 = 0;
        uint32_t mixSongId2 = 0;
        std::memcpy(&captionAddr2, reread, 8u);
        std::memcpy(&durMs2, reread + (kugou_layout::kDurationOffset - kRereadStart), 4u);
        std::memcpy(&mixSongId2, reread + (kugou_layout::kMixSongIdOffset - kRereadStart), 4u);
        if (captionAddr2 != captionAddr || durMs2 != durMsI32 || mixSongId2 != mixSongId) {
            if (err) *err = "song switch tear detected";
            return std::nullopt;
        }
        if (durationMs <= 0 || !kugou_layout::isValidKuGouTimelineMs(durationMs, posMs)) {
            if (err) *err = "invalid kugou timeline";
            return std::nullopt;
        }

        auto parsed = parseKuGouTitle(*caption);
        if (!parsed) return std::nullopt;
        KuGouNativeSample s;
        s.title = std::move(parsed->first);
        s.artist = std::move(parsed->second);
        s.mixSongId = mixSongId;
        s.duration = static_cast<double>(durationMs) / 1000.0;
        s.position = std::min(static_cast<double>(posMs) / 1000.0, s.duration);
        s.capturedMs = GetTickCount64();
        return s;
    }

    std::optional<KuGouNativeSample> sample(std::string* err) {
        if (!proc.alive()) {
            if (err) *err = "process exited";
            return std::nullopt;
        }
        if (mode == Mode::Signature) return sampleSignature(err);
        auto first = sampleProfileOnce();
        if (!first) return std::nullopt;
        auto second = sampleProfileOnce();
        if (!second) return std::nullopt;
        if (first->title != second->title || first->playing != second->playing ||
            std::abs(first->duration - second->duration) > 1.0 ||
            std::abs(first->position - second->position) > 2.0) {
            if (err) *err = "inconsistent profile double read";
            return std::nullopt;
        }
        return second;
    }
};

std::mutex g_kugouReaderMutex;
std::optional<KuGouReader> g_kugouReader;

} // namespace

std::vector<KuGouTarget> KuGouNative::findPlayers() {
    std::vector<KuGouTarget> out;
    DWORD selfSession = 0;
    const bool hasSelfSession = ProcessIdToSessionId(GetCurrentProcessId(), &selfSession) != FALSE;
    UniqueHandle snap(CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0));
    if (!snap) return out;
    PROCESSENTRY32W pe{};
    pe.dwSize = sizeof(pe);
    if (Process32FirstW(snap.get(), &pe)) {
        do {
            if (_wcsicmp(pe.szExeFile, L"KuGou.exe") != 0 && _wcsicmp(pe.szExeFile, L"KuGouMusic.exe") != 0) {
                continue;
            }
            DWORD procSession = 0;
            if (hasSelfSession && (!ProcessIdToSessionId(pe.th32ProcessID, &procSession) || procSession != selfSession)) {
                continue;
            }
            auto exePath = queryProcessPath(pe.th32ProcessID);
            if (exePath.empty()) continue;
            out.push_back(KuGouTarget{pe.th32ProcessID, std::move(exePath)});
        } while (Process32NextW(snap.get(), &pe));
    }
    return out;
}

std::optional<KuGouNativeSample> KuGouNative::read(const KuGouTarget& target, std::string* errorOut) {
    std::lock_guard lk(g_kugouReaderMutex);
    if (!g_kugouReader || g_kugouReader->target != target || !g_kugouReader->proc.alive()) {
        g_kugouReader = KuGouReader::connect(target, errorOut);
        if (!g_kugouReader) return std::nullopt;
    }
    auto res = g_kugouReader->sample(errorOut);
    if (!res && !g_kugouReader->proc.alive()) g_kugouReader.reset();
    return res;
}

} // namespace island
