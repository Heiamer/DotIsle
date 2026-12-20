#include "online_lyrics.h"
#include "online_lyrics_codec.h"
#include "handles.h"
#include "utf8_util.h"
#include "lyric_worker_mux.h"
#include "online_lyrics_hedger.h"
#include <windows.h>
#include <wincrypt.h>
#include <roapi.h>
#include <winrt/Windows.Data.Json.h>
#include <winrt/Windows.Foundation.Collections.h>

extern "C" {
void three_des_key_setup(const unsigned char key[], unsigned char schedule[][16][6], int mode);
void three_des_crypt(const unsigned char in[], unsigned char out[], const unsigned char key[][16][6]);
}
#include <algorithm>
#include <array>
#include <charconv>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <cwctype>
#include <format>
#include <fstream>
#include <optional>
#include <set>
#include <sstream>
#include <utility>
#include <vector>

namespace island {
namespace {

using namespace winrt::Windows::Data::Json;
using lyrics_codec::alignPreview;
using lyrics_codec::attachSecondary;
using lyrics_codec::base64Decode;
using lyrics_codec::BitReader;
using lyrics_codec::decryptKrc;
using lyrics_codec::decryptQrc;
using lyrics_codec::finishLines;
using lyrics_codec::formatMsTag;
using lyrics_codec::HuffTable;
using lyrics_codec::kMaxLyricBytes;
using lyrics_codec::LyricLine;
using lyrics_codec::parseLrcLines;
using lyrics_codec::parseStampMs;
using lyrics_codec::parseWordLines;
using lyrics_codec::replaceAll;
using lyrics_codec::serializeToEnhancedLrc;
using lyrics_codec::stripBom;
using lyrics_codec::trimAscii;
using lyrics_codec::unwrapQrcXml;
using lyrics_codec::WordSpan;
using lyrics_codec::zlibInflate;

// ---------- Go Lyrics Worker IPC 客户端（多路复用 + 阻塞读线程，协议 v1） ----------

class Win32WorkerTransport final : public WorkerTransport {
public:
    ~Win32WorkerTransport() override {
        closeForShutdown();
        terminate();
    }

    bool ensureStarted() override {
        {
            std::lock_guard lk(handleMtx);
            if (process && !closing.load(std::memory_order_acquire)) {
                DWORD code = 0;
                if (GetExitCodeProcess(process, &code) && code == STILL_ACTIVE) return true;
            }
        }
        terminate();
        auto exe = findCenterExe();
        if (exe.empty()) return false;

        SECURITY_ATTRIBUTES sa{};
        sa.nLength = sizeof(sa);
        sa.bInheritHandle = TRUE;

        UniqueHandle inR, inW, outR, outW;
        if (!CreatePipe(inR.put(), inW.put(), &sa, 0)) return false;
        if (!CreatePipe(outR.put(), outW.put(), &sa, 0)) return false;
        SetHandleInformation(inW.get(), HANDLE_FLAG_INHERIT, 0);
        SetHandleInformation(outR.get(), HANDLE_FLAG_INHERIT, 0);

        STARTUPINFOW si{};
        si.cb = sizeof(si);
        si.dwFlags = STARTF_USESTDHANDLES;
        si.hStdInput = inR.get();
        si.hStdOutput = outW.get();
        si.hStdError = nullptr;

        std::wstring cmd = L"\"" + exe.wstring() + L"\" --lyrics-worker";
        PROCESS_INFORMATION pi{};
        BOOL ok = CreateProcessW(exe.c_str(), cmd.data(), nullptr, nullptr, TRUE, CREATE_NO_WINDOW, nullptr,
                                 exe.parent_path().c_str(), &si, &pi);
        inR.reset();
        outW.reset();
        if (!ok) return false;
        UniqueHandle thread(pi.hThread);
        thread.reset();
        {
            std::lock_guard lk(handleMtx);
            closing.store(false, std::memory_order_release);
            process = pi.hProcess;
            stdinWrite = inW.release();
            stdoutRead = outR.release();
        }
        return true;
    }

    bool writeAll(std::string_view data) override {
        HANDLE h = nullptr;
        {
            std::lock_guard lk(handleMtx);
            if (closing.load(std::memory_order_acquire) || !stdinWrite) return false;
            h = stdinWrite;
            writeActive = true;
        }
        struct WriteGuard {
            Win32WorkerTransport* self;
            ~WriteGuard() {
                std::lock_guard lk(self->handleMtx);
                self->writeActive = false;
                self->ioCv.notify_all();
            }
        } guard{this};

        const char* ptr = data.data();
        std::size_t remaining = data.size();
        while (remaining > 0) {
            if (closing.load(std::memory_order_acquire)) return false;
            const DWORD chunk = static_cast<DWORD>(std::min<std::size_t>(remaining, 65536));
            DWORD written = 0;
            if (!WriteFile(h, ptr, chunk, &written, nullptr) || written == 0) {
                return false;
            }
            ptr += written;
            remaining -= written;
        }
        return true;
    }

    std::ptrdiff_t readSome(char* buf, std::size_t maxBytes) override {
        if (maxBytes == 0) return 0;
        HANDLE h = nullptr;
        {
            std::lock_guard lk(handleMtx);
            if (closing.load(std::memory_order_acquire) || !stdoutRead) return 0;
            h = stdoutRead;
            readActive = true;
        }
        struct ReadGuard {
            Win32WorkerTransport* self;
            ~ReadGuard() {
                std::lock_guard lk(self->handleMtx);
                self->readActive = false;
                self->ioCv.notify_all();
            }
        } guard{this};

        const DWORD toRead = static_cast<DWORD>(std::min<std::size_t>(maxBytes, 65536));
        DWORD got = 0;
        if (!ReadFile(h, buf, toRead, &got, nullptr) || got == 0) {
            return 0;
        }
        return static_cast<std::ptrdiff_t>(got);
    }

    void closeForShutdown() override {
        HANDLE hIn = nullptr;
        HANDLE hOut = nullptr;
        HANDLE hProc = nullptr;
        {
            std::lock_guard lk(handleMtx);
            closing.store(true, std::memory_order_release);
            hIn = stdinWrite;
            hOut = stdoutRead;
            hProc = process;
        }
        if (hIn) {
            CancelIoEx(hIn, nullptr);
        }
        if (hOut) {
            CancelIoEx(hOut, nullptr);
        }
        if (hProc) {
            // Terminating the worker closes its stdout write pipe handle; combined with
            // CancelIoEx(stdoutRead, nullptr) this unblocks ReadFile even if TerminateProcess
            // is delayed or a grandchild inherited the pipe.
            TerminateProcess(hProc, 0);
            WaitForSingleObject(hProc, 300);
        }
        // Re-issue CancelIoEx with bounded wait if reader/writer thread entered I/O right before the first cancel.
        std::unique_lock lk(handleMtx);
        for (int attempt = 0; attempt < 20 && (readActive || writeActive); ++attempt) {
            const HANDLE retryIn = writeActive ? stdinWrite : nullptr;
            const HANDLE retryOut = readActive ? stdoutRead : nullptr;
            lk.unlock();
            if (retryIn) CancelIoEx(retryIn, nullptr);
            if (retryOut) CancelIoEx(retryOut, nullptr);
            lk.lock();
            if (ioCv.wait_for(lk, std::chrono::milliseconds(50), [&]() { return !readActive && !writeActive; })) {
                break;
            }
        }
        if (!writeActive && stdinWrite) {
            HANDLE toClose = std::exchange(stdinWrite, nullptr);
            lk.unlock();
            CloseHandle(toClose);
        }
    }

    void terminate() override {
        closeForShutdown();
        HANDLE hIn = nullptr;
        HANDLE hOut = nullptr;
        HANDLE hProc = nullptr;
        {
            std::unique_lock lk(handleMtx);
            ioCv.wait_for(lk, std::chrono::milliseconds(500), [&]() { return !readActive && !writeActive; });
            if (!writeActive) hIn = std::exchange(stdinWrite, nullptr);
            if (!readActive) hOut = std::exchange(stdoutRead, nullptr);
            hProc = std::exchange(process, nullptr);
        }
        if (hIn) CloseHandle(hIn);
        if (hOut) CloseHandle(hOut);
        if (hProc) {
            TerminateProcess(hProc, 0);
            WaitForSingleObject(hProc, 300);
            CloseHandle(hProc);
        }
    }

private:
    std::mutex handleMtx;
    std::condition_variable ioCv;
    std::atomic<bool> closing{false};
    bool readActive = false;
    bool writeActive = false;
    HANDLE process = nullptr;
    HANDLE stdinWrite = nullptr;
    HANDLE stdoutRead = nullptr;

    static std::filesystem::path findCenterExe() {
        wchar_t modPath[32768]{};
        DWORD len = GetModuleFileNameW(nullptr, modPath, ARRAYSIZE(modPath));
        if (len == 0 || len >= ARRAYSIZE(modPath)) return {};
        std::filesystem::path dir = std::filesystem::path(modPath, modPath + len).parent_path();
        std::error_code ec;
        auto direct = dir / L"LyricIsland.Center.exe";
        if (std::filesystem::is_regular_file(direct, ec)) return direct;
        return {};
    }
};

class LyricWorkerClient {
public:
    static LyricWorkerClient& instance() {
        static LyricWorkerClient inst;
        return inst;
    }

    JsonObject call(const JsonObject& req, std::stop_token stop, int timeoutMs = 12000) {
        if (stop.stop_requested()) return JsonObject{nullptr};
        const uint64_t id = mux_.allocateId();
        req.Insert(L"ID", JsonValue::CreateNumberValue(static_cast<double>(id)));
        req.Insert(L"Version", JsonValue::CreateNumberValue(1));
        req.Insert(L"TimeoutMS", JsonValue::CreateNumberValue(timeoutMs));

        std::string line = wideToUtf8(req.Stringify());
        line.push_back('\n');

        auto respLine = mux_.call(id, line, stop, timeoutMs);
        if (!respLine) return JsonObject{nullptr};

        JsonObject env{nullptr};
        if (!JsonObject::TryParse(utf8ToWide(*respLine), env) || !env) {
            return JsonObject{nullptr};
        }
        auto errVal = env.TryLookup(L"Error");
        if (errVal && errVal.ValueType() == JsonValueType::String && !errVal.GetString().empty()) {
            return JsonObject{nullptr};
        }
        return env;
    }

private:
    LyricWorkerClient() : mux_(std::make_unique<Win32WorkerTransport>()) {}
    WorkerMux mux_;
};

// ---------- 原版 taskbar.rs Engine 1:1 顺序多源引擎 ----------

std::wstring detectOfficialPlayer(std::wstring_view source) {
    std::wstring low(source);
    for (auto& ch : low)
        ch = static_cast<wchar_t>(std::towlower(ch));
    if (low.contains(L"cloudmusic") || low.contains(L"netease")) return L"Netease";
    if (low.contains(L"qqmusic")) return L"QQMusic";
    if (low.contains(L"soda") || low.contains(L"qishui")) return L"SodaMusic";
    return {};
}

std::string jsonStr(const JsonObject& obj, std::wstring_view key) {
    if (!obj) return {};
    auto v = obj.TryLookup(key);
    return (v && v.ValueType() == JsonValueType::String) ? wideToUtf8(v.GetString()) : std::string{};
}

std::string jsonExtra(const JsonObject& hit, std::wstring_view key) {
    if (!hit) return {};
    auto ex = hit.TryLookup(L"Extra");
    if (!ex || ex.ValueType() != JsonValueType::Object) return {};
    return jsonStr(ex.GetObject(), key);
}

std::vector<JsonObject> hitsFrom(const JsonObject& resp) {
    std::vector<JsonObject> out;
    if (!resp) return out;
    auto h = resp.TryLookup(L"Hits");
    if (!h || h.ValueType() != JsonValueType::Array) return out;
    for (const auto& item : h.GetArray()) {
        if (item.ValueType() == JsonValueType::Object) out.push_back(item.GetObject());
    }
    return out;
}

std::vector<LyricLine> decodePayload(const JsonObject& payload, std::wstring_view source, const JsonObject& hit,
                                     uint64_t trackDurMs) {
    auto jsonUint = [](const JsonObject& obj, std::wstring_view key) -> uint64_t {
        if (!obj) return 0;
        auto v = obj.TryLookup(key);
        if (!v || v.ValueType() != JsonValueType::Number) return 0;
        const double n = v.GetNumber();
        if (!std::isfinite(n) || n <= 0.0) return 0;
        return static_cast<uint64_t>(n);
    };

    std::vector<LyricLine> lines;
    auto docVal = payload.TryLookup(L"Document");
    if (docVal && docVal.ValueType() == JsonValueType::Object) {
        auto arrVal = docVal.GetObject().TryLookup(L"lines");
        if (arrVal && arrVal.ValueType() == JsonValueType::Array) {
            for (const auto& itemVal : arrVal.GetArray()) {
                if (itemVal.ValueType() != JsonValueType::Object) continue;
                auto item = itemVal.GetObject();
                LyricLine ln;
                ln.at = jsonUint(item, L"at");
                ln.until = jsonUint(item, L"until");
                ln.text = jsonStr(item, L"text");
                ln.translation = jsonStr(item, L"translation");
                ln.romanization = jsonStr(item, L"romanization");
                auto wordsVal = item.TryLookup(L"words");
                if (wordsVal && wordsVal.ValueType() == JsonValueType::Array) {
                    for (const auto& wordVal : wordsVal.GetArray()) {
                        if (wordVal.ValueType() != JsonValueType::Object) continue;
                        auto wObj = wordVal.GetObject();
                        std::string wText = jsonStr(wObj, L"text");
                        if (wText.empty()) continue;
                        uint64_t wAt = jsonUint(wObj, L"at");
                        uint64_t wUntil = jsonUint(wObj, L"until");
                        if (wUntil < wAt) wUntil = wAt;
                        ln.words.push_back(WordSpan{wAt, wUntil, std::move(wText)});
                    }
                }
                if (ln.text.empty() && !ln.words.empty()) {
                    for (const auto& w : ln.words)
                        ln.text.append(w.text);
                }
                if (!ln.text.empty()) lines.push_back(std::move(ln));
            }
            if (!lines.empty()) finishLines(lines);
        }
    }
    const std::string fmt = jsonStr(payload, L"Format");
    const std::string orig = jsonStr(payload, L"Original");
    const std::string fallback = jsonStr(payload, L"Fallback");
    const std::string trans = jsonStr(payload, L"Translation");
    const std::string roma = jsonStr(payload, L"Romanization");

    if (lines.empty()) {
        if (fmt == "Qrc") {
            if (auto txt = decryptQrc(orig)) lines = parseWordLines(*txt, "Qrc");
        } else if (fmt == "Krc") {
            std::string txt;
            std::string trimmed = stripBom(orig);
            bool alreadyPlain = false;
            if (!trimmed.empty() && trimmed.front() == '[') {
                auto end = trimmed.find(']');
                if (end != std::string::npos && trimmed.substr(0, end).contains(',')) alreadyPlain = true;
            }
            if (alreadyPlain)
                txt = std::move(trimmed);
            else if (auto dec = decryptKrc(orig))
                txt = std::move(*dec);
            if (!txt.empty()) lines = parseWordLines(txt, "Krc");
        } else if (fmt == "Yrc") {
            lines = parseWordLines(orig, "Yrc");
            if (lines.empty() && !fallback.empty()) lines = parseLrcLines(fallback);
        } else {
            lines = parseLrcLines(orig);
        }
    }
    if (lines.empty()) return {};

    for (auto [secText, isRoma] :
         {std::pair<const std::string&, bool>(trans, false), std::pair<const std::string&, bool>(roma, true)}) {
        if (secText.empty()) continue;
        auto extra = parseWordLines(secText, "Yrc");
        if (extra.empty()) extra = parseLrcLines(secText);
        attachSecondary(lines, extra, isRoma);
    }

    if (source == L"SodaMusic") {
        uint64_t off = 0, full = 0;
        std::string offStr = jsonExtra(hit, L"previewOffsetMs");
        std::string fullStr = jsonExtra(hit, L"fullDurationMs");
        if (!offStr.empty()) std::from_chars(offStr.data(), offStr.data() + offStr.size(), off);
        if (!fullStr.empty()) std::from_chars(fullStr.data(), fullStr.data() + fullStr.size(), full);
        if (off > 0) alignPreview(lines, off, full, trackDurMs);
    }
    return lines;
}

struct TaskbarEngine {
    struct RoThreadGuard {
        HRESULT hr = E_FAIL;
        RoThreadGuard() : hr(RoInitialize(RO_INIT_MULTITHREADED)) {}
        ~RoThreadGuard() {
            if (SUCCEEDED(hr)) RoUninitialize();
        }
    };

    struct FetchResult {
        std::vector<LyricLine> lines;
        double durationSec = 0.0;
    };

    enum class SecondaryKind { None, KugouQqBackfill, QrcQqBackfill };

    struct OnlineOutcome {
        std::vector<LyricLine> lines;
        double durationSec = 0.0;
        SecondaryKind secondaryKind = SecondaryKind::None;
        std::wstring qqHitJson;
    };

    std::wstring title, artist, album, sourceApp, songId;
    uint64_t durationMs = 0;
    std::stop_token stop;
    std::vector<std::wstring> variantJsons;
    std::mutex qqCacheMutex;
    std::wstring cachedQqHitJson;

    JsonObject invoke(const JsonObject& req, std::stop_token token) const {
        req.Insert(L"Title", JsonValue::CreateStringValue(title));
        req.Insert(L"Artist", JsonValue::CreateStringValue(artist));
        req.Insert(L"Album", JsonValue::CreateStringValue(album));
        req.Insert(L"DurationMS", JsonValue::CreateNumberValue(static_cast<double>(durationMs)));
        return LyricWorkerClient::instance().call(req, token);
    }

    std::vector<JsonObject> plan(std::stop_token token) const {
        JsonObject req;
        req.Insert(L"Op", JsonValue::CreateStringValue(L"taskbar-plan"));
        return hitsFrom(invoke(req, token));
    }

    std::vector<JsonObject> search(const std::wstring& source, const JsonObject& variant, std::stop_token token) const {
        JsonObject req;
        req.Insert(L"Op", JsonValue::CreateStringValue(L"taskbar-search"));
        req.Insert(L"Source", JsonValue::CreateStringValue(source));
        req.Insert(L"Hit", variant);
        return hitsFrom(invoke(req, token));
    }

    FetchResult fetch(const std::wstring& source, const JsonObject& hit, bool qrc, std::stop_token token) const {
        JsonObject req;
        req.Insert(L"Op", JsonValue::CreateStringValue(qrc ? L"taskbar-qrc" : L"taskbar-fetch"));
        req.Insert(L"Source", JsonValue::CreateStringValue(source));
        req.Insert(L"Hit", hit);
        auto resp = invoke(req, token);
        if (!resp) return {};
        auto pVal = resp.TryLookup(L"Payload");
        if (!pVal || pVal.ValueType() != JsonValueType::Object) return {};
        FetchResult out;
        out.lines = decodePayload(pVal.GetObject(), source, hit, durationMs);
        if (!out.lines.empty() && hit) {
            double dm = hit.GetNamedNumber(L"DurationMS", 0);
            if (dm > 0) out.durationSec = dm / 1000.0;
        }
        return out;
    }

    void qqSecondary(const JsonObject& hit, std::vector<LyricLine>& content, std::stop_token token) const {
        auto res = fetch(L"QQMusic", hit, false, token);
        if (res.lines.empty()) return;
        std::vector<LyricLine> trans, roma;
        for (const auto& c : res.lines) {
            if (!c.translation.empty()) trans.push_back(LyricLine{c.at, c.until, c.translation, {}, {}, {}});
            if (!c.romanization.empty()) roma.push_back(LyricLine{c.at, c.until, c.romanization, {}, {}, {}});
        }
        attachSecondary(content, trans, false);
        attachSecondary(content, roma, true);
    }

    static std::vector<JsonObject> parseVariants(const std::vector<std::wstring>& serialized) {
        std::vector<JsonObject> out;
        out.reserve(serialized.size());
        for (const auto& raw : serialized) {
            JsonObject obj{nullptr};
            if (JsonObject::TryParse(raw, obj) && obj) out.push_back(std::move(obj));
        }
        return out;
    }

    std::optional<OnlineOutcome> metadata(const std::wstring& source,
                                          const std::vector<std::wstring>& serializedVariants,
                                          std::stop_token token) const {
        auto variants = parseVariants(serializedVariants);
        std::set<std::string> searched, attempted;
        for (const auto& variant : variants) {
            if (token.stop_requested()) return std::nullopt;
            std::string q = jsonExtra(variant, L"query");
            if (!searched.insert(q).second) continue;
            auto ranked = search(source, variant, token);
            size_t limit = (source == L"SodaMusic") ? 3 : ranked.size();
            size_t tried = 0;
            for (const auto& hit : ranked) {
                if (tried >= limit || token.stop_requested()) break;
                std::string id = jsonStr(hit, L"ID");
                if (!attempted.insert(id).second) continue;
                ++tried;
                auto res = fetch(source, hit, false, token);
                if (!res.lines.empty()) {
                    return OnlineOutcome{std::move(res.lines), res.durationSec, SecondaryKind::None, {}};
                }
            }
        }
        return std::nullopt;
    }

    void runSecondaryBackfill(const OnlineOutcome& outcome, std::vector<LyricLine>& lines, std::stop_token token) {
        if (token.stop_requested() || lines.empty()) return;
        if (outcome.secondaryKind == SecondaryKind::QrcQqBackfill) {
            JsonObject hit{nullptr};
            if (!outcome.qqHitJson.empty() && JsonObject::TryParse(outcome.qqHitJson, hit) && hit) {
                qqSecondary(hit, lines, token);
            }
            return;
        }
        if (outcome.secondaryKind == SecondaryKind::KugouQqBackfill) {
            std::wstring cachedHit;
            {
                std::lock_guard lk(qqCacheMutex);
                cachedHit = cachedQqHitJson;
            }
            if (!cachedHit.empty()) {
                JsonObject hit{nullptr};
                if (JsonObject::TryParse(cachedHit, hit) && hit) {
                    qqSecondary(hit, lines, token);
                    return;
                }
            }
            auto variants = parseVariants(variantJsons);
            for (const auto& v : variants) {
                if (token.stop_requested()) return;
                auto qqHits = search(L"QQMusic", v, token);
                if (!qqHits.empty()) {
                    qqSecondary(qqHits.front(), lines, token);
                    return;
                }
            }
        }
    }

    std::optional<OnlineOutcome> runOnline() {
        if (title.empty() || stop.stop_requested()) return std::nullopt;
        auto variants = plan(stop);
        variantJsons.clear();
        variantJsons.reserve(variants.size());
        for (const auto& v : variants) {
            variantJsons.emplace_back(v.Stringify().c_str());
        }
        const std::wstring& player = sourceApp;

        // 1. 网易云精准 song_id 直取（100% 不串歌，严格串行优先）
        if (player == L"Netease" && !songId.empty()) {
            JsonObject hit;
            hit.Insert(L"ID", JsonValue::CreateStringValue(songId));
            auto res = fetch(L"Netease", hit, false, stop);
            if (!res.lines.empty()) {
                return OnlineOutcome{std::move(res.lines), res.durationSec, SecondaryKind::None, {}};
            }
        }
        // 2. QQ 音乐精准 qq:/qqid: 直取（严格串行优先）
        if (player == L"QQMusic" && !songId.empty()) {
            if (songId.starts_with(L"qq:") && songId.size() >= 11 && songId.size() <= 35) {
                JsonObject hit, extra;
                extra.Insert(L"mid", JsonValue::CreateStringValue(songId.substr(3)));
                hit.Insert(L"Extra", extra);
                auto res = fetch(L"QQMusic", hit, false, stop);
                if (!res.lines.empty()) {
                    return OnlineOutcome{std::move(res.lines), res.durationSec, SecondaryKind::None, {}};
                }
            } else if (songId.starts_with(L"qqid:") && songId.size() > 5 && songId.size() <= 21) {
                JsonObject hit;
                hit.Insert(L"ID", JsonValue::CreateStringValue(songId.substr(5)));
                auto res = fetch(L"QQMusic", hit, true, stop);
                if (!res.lines.empty()) {
                    return OnlineOutcome{std::move(res.lines), res.durationSec, SecondaryKind::QrcQqBackfill,
                                         std::wstring(hit.Stringify().c_str())};
                }
            }
        }

        // Tiers 3..9: 有界对冲并发（最多 4 路并发，按既有层级优先级裁决，低优先级立即 cancel）
        std::vector<std::function<std::optional<OnlineOutcome>(std::stop_token)>> tiers;
        tiers.reserve(6);

        // 3. 汽水音乐优先
        if (player == L"SodaMusic") {
            tiers.push_back([this](std::stop_token token) -> std::optional<OnlineOutcome> {
                RoThreadGuard ro;
                return metadata(L"SodaMusic", variantJsons, token);
            });
        }

        // 4. Kugou（逐字 KRC 主歌词立即返回；QQ 补译文异步回填）
        tiers.push_back([this](std::stop_token token) -> std::optional<OnlineOutcome> {
            RoThreadGuard ro;
            auto localVariants = parseVariants(variantJsons);
            for (const auto& variant : localVariants) {
                if (token.stop_requested()) return std::nullopt;
                auto ranked = search(L"Kugou", variant, token);
                for (const auto& hit : ranked) {
                    if (token.stop_requested()) return std::nullopt;
                    uint64_t dur = durationMs;
                    if (dur == 0) {
                        double dm = hit.GetNamedNumber(L"DurationMS", 0);
                        if (dm > 0) dur = static_cast<uint64_t>(dm);
                    }
                    JsonObject candReq;
                    candReq.Insert(L"Op", JsonValue::CreateStringValue(L"taskbar-kugou-candidates"));
                    candReq.Insert(L"Source", JsonValue::CreateStringValue(L"Kugou"));
                    candReq.Insert(L"Hit", hit);
                    candReq.Insert(L"DurationMS", JsonValue::CreateNumberValue(static_cast<double>(dur)));
                    auto cands = hitsFrom(LyricWorkerClient::instance().call(candReq, token));
                    for (const auto& cand : cands) {
                        if (token.stop_requested()) return std::nullopt;
                        auto res = fetch(L"Kugou", cand, false, token);
                        if (!res.lines.empty()) {
                            double resolvedDur = res.durationSec;
                            if (resolvedDur <= 0.0) {
                                double dm = hit.GetNamedNumber(L"DurationMS", 0);
                                if (dm > 0) resolvedDur = dm / 1000.0;
                            }
                            return OnlineOutcome{std::move(res.lines), resolvedDur, SecondaryKind::KugouQqBackfill, {}};
                        }
                    }
                }
            }
            return std::nullopt;
        });

        // 5 & 6. QQMusic QRC（主歌词立即返回，译文异步回填）+ 复用候选列表的 QQMusic LRC
        tiers.push_back([this](std::stop_token token) -> std::optional<OnlineOutcome> {
            RoThreadGuard ro;
            auto localVariants = parseVariants(variantJsons);
            std::vector<std::vector<JsonObject>> qqSaved;
            for (const auto& variant : localVariants) {
                if (token.stop_requested()) return std::nullopt;
                auto cands = search(L"QQMusic", variant, token);
                if (!cands.empty()) {
                    std::lock_guard lk(qqCacheMutex);
                    if (cachedQqHitJson.empty()) {
                        cachedQqHitJson = cands.front().Stringify().c_str();
                    }
                }
                for (const auto& hit : cands) {
                    if (token.stop_requested()) return std::nullopt;
                    if (jsonStr(hit, L"ID").empty()) continue;
                    auto res = fetch(L"QQMusic", hit, true, token);
                    if (!res.lines.empty()) {
                        return OnlineOutcome{std::move(res.lines), res.durationSec, SecondaryKind::QrcQqBackfill,
                                             std::wstring(hit.Stringify().c_str())};
                    }
                }
                qqSaved.push_back(std::move(cands));
            }
            for (const auto& cands : qqSaved) {
                for (const auto& hit : cands) {
                    if (token.stop_requested()) return std::nullopt;
                    auto res = fetch(L"QQMusic", hit, false, token);
                    if (!res.lines.empty()) {
                        return OnlineOutcome{std::move(res.lines), res.durationSec, SecondaryKind::None, {}};
                    }
                }
            }
            return std::nullopt;
        });

        // 7. LRCLIB（原文 + 简体，串行遵守 Go worker tbLrclib 冷却）
        tiers.push_back([this](std::stop_token token) -> std::optional<OnlineOutcome> {
            RoThreadGuard ro;
            for (bool structured : {false, true}) {
                if (token.stop_requested()) return std::nullopt;
                JsonObject req;
                req.Insert(L"Op", JsonValue::CreateStringValue(L"taskbar-fetch"));
                req.Insert(L"Source", JsonValue::CreateStringValue(L"LRCLIB"));
                req.Insert(L"Structured", JsonValue::CreateBooleanValue(structured));
                auto resp = invoke(req, token);
                if (resp) {
                    auto pVal = resp.TryLookup(L"Payload");
                    if (pVal && pVal.ValueType() == JsonValueType::Object) {
                        auto lines = decodePayload(pVal.GetObject(), L"LRCLIB", JsonObject{}, durationMs);
                        if (!lines.empty()) {
                            return OnlineOutcome{std::move(lines), 0.0, SecondaryKind::None, {}};
                        }
                    }
                }
            }
            return std::nullopt;
        });

        // 8. 非网易云时尝试网易云元数据搜索
        if (player != L"Netease") {
            tiers.push_back([this](std::stop_token token) -> std::optional<OnlineOutcome> {
                RoThreadGuard ro;
                return metadata(L"Netease", variantJsons, token);
            });
        }

        // 9. 非汽水时尝试汽水元数据搜索
        if (player != L"SodaMusic") {
            tiers.push_back([this](std::stop_token token) -> std::optional<OnlineOutcome> {
                RoThreadGuard ro;
                return metadata(L"SodaMusic", variantJsons, token);
            });
        }

        return runHedgedTiers<OnlineOutcome>(tiers, stop, /*maxInFlight=*/4, std::chrono::milliseconds(40));
    }
};

std::wstring makeCacheName(const std::wstring& source, const std::wstring& songId, const std::wstring& artist,
                           const std::wstring& title) {
    std::wstring base = !songId.empty() ? (L"v2_" + source + L"_" + songId) : (L"v2_" + artist + L" - " + title);
    std::wstring clean;
    for (wchar_t ch : base) {
        if (ch < 32 || ch == L'\\' || ch == L'/' || ch == L':' || ch == L'*' || ch == L'?' || ch == L'"' ||
            ch == L'<' || ch == L'>' || ch == L'|')
            clean.push_back(L'_');
        else
            clean.push_back(ch);
    }
    if (clean.size() > 140) clean.resize(140);
    return clean + L".lrc";
}

} // namespace

OnlineLyrics::~OnlineLyrics() {
    cancel();
}

void OnlineLyrics::cancel() {
    activeGen.store(0, std::memory_order_release);
    if (worker.joinable()) {
        worker.request_stop();
        worker.join();
    }
    std::lock_guard guard(lock);
    completed.reset();
}

std::shared_ptr<const OnlineLyrics::Result> OnlineLyrics::poll(uint64_t expectedGeneration) {
    std::lock_guard guard(lock);
    if (completed && completed->generation == expectedGeneration) return completed;
    return {};
}

std::wstring OnlineLyrics::urlEncodeUtf8(std::wstring_view input) {
    std::string utf8 = wideToUtf8(input);
    static constexpr wchar_t kHex[] = L"0123456789ABCDEF";
    std::wstring out;
    out.reserve(utf8.size() * 3);
    for (unsigned char c : utf8) {
        if ((c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '-' || c == '_' ||
            c == '.' || c == '~') {
            out.push_back(static_cast<wchar_t>(c));
        } else {
            out.push_back(L'%');
            out.push_back(kHex[c >> 4]);
            out.push_back(kHex[c & 0xF]);
        }
    }
    return out;
}

std::string OnlineLyrics::mergeTranslatedLrc(std::string_view original, std::string_view translation) {
    auto main = parseLrcLines(original);
    if (main.empty()) return std::string(original);
    if (!translation.empty()) {
        auto extra = parseLrcLines(translation);
        attachSecondary(main, extra, false);
    }
    return serializeToEnhancedLrc(main);
}

std::string OnlineLyrics::parseWordToEnhancedLrc(std::string_view raw, std::string_view format,
                                                 std::string_view translation, std::string_view fallback) {
    auto lines = parseWordLines(raw, format);
    if (lines.empty() && !fallback.empty()) lines = parseLrcLines(fallback);
    if (!lines.empty() && !translation.empty()) {
        auto extra = parseWordLines(translation, "Yrc");
        if (extra.empty()) extra = parseLrcLines(translation);
        attachSecondary(lines, extra, false);
    }
    return serializeToEnhancedLrc(lines);
}

std::string OnlineLyrics::decodeKrcToEnhancedLrc(std::string_view rawBytes) {
    auto plain = decryptKrc(rawBytes);
    if (!plain || plain->empty()) return {};
    auto lines = parseWordLines(*plain, "Krc");
    return serializeToEnhancedLrc(lines);
}

void OnlineLyrics::request(uint64_t generation, const std::wstring& key, const std::wstring& source,
                           const std::wstring& artist, const std::wstring& title, const std::wstring& album,
                           const std::wstring& songId, double durationSeconds, const std::filesystem::path& cacheDir) {
    cancel();
    if (title.empty()) return;
    activeGen.store(generation, std::memory_order_release);

    worker = std::jthread(
        [this, generation, key, source, artist, title, album, songId, durationSeconds, cacheDir](std::stop_token stop) {
            const HRESULT hrInit = RoInitialize(RO_INIT_MULTITHREADED);

            auto isActive = [&]() -> bool {
                return !stop.stop_requested() && activeGen.load(std::memory_order_acquire) == generation;
            };

            std::wstring player = detectOfficialPlayer(source);
            std::filesystem::path cacheFile;
            if (!cacheDir.empty()) {
                cacheFile = cacheDir / L"OnlineCache" / makeCacheName(player, songId, artist, title);
            }

            auto publish = [&](uint64_t revision, const std::string& lrc, double durationSec, bool writeCache) {
                if (!isActive() || lrc.empty()) return;
                auto res = std::make_shared<Result>();
                res->generation = generation;
                res->revision = revision;
                res->key = key;
                res->lrc = lrc;
                res->durationSeconds = durationSec;
                res->ready = true;
                {
                    std::lock_guard guard(lock);
                    if (activeGen.load(std::memory_order_acquire) != generation) return;
                    if (!completed || completed->generation != generation || revision > completed->revision) {
                        completed = std::move(res);
                    }
                }
                if (writeCache && !cacheFile.empty()) {
                    writeCacheAtomicallyIfActive(cacheFile, lrc, generation, revision, isActive);
                }
            };

            bool loadedFromCache = false;
            if (!cacheFile.empty()) {
                std::error_code ec;
                if (std::filesystem::is_regular_file(cacheFile, ec)) {
                    auto sz = std::filesystem::file_size(cacheFile, ec);
                    if (!ec && sz > 0 && sz <= kMaxLyricBytes) {
                        std::ifstream f(cacheFile, std::ios::binary);
                        std::string cached(static_cast<size_t>(sz), '\0');
                        if (f.read(cached.data(), static_cast<std::streamsize>(sz)) && !cached.empty()) {
                            publish(1, cached, 0.0, false);
                            loadedFromCache = true;
                        }
                    }
                }
            }

            if (!loadedFromCache && isActive()) {
                TaskbarEngine engine;
                engine.title = title;
                engine.artist = artist;
                engine.album = album;
                engine.sourceApp = player;
                engine.songId = songId;
                engine.durationMs = (durationSeconds > 0.0 && std::isfinite(durationSeconds))
                                        ? static_cast<uint64_t>(std::llround(durationSeconds * 1000.0))
                                        : 0;
                engine.stop = stop;

                if (auto outcome = engine.runOnline(); outcome && !outcome->lines.empty() && isActive()) {
                    std::string primaryLrc = serializeToEnhancedLrc(outcome->lines);
                    publish(1, primaryLrc, outcome->durationSec, true);

                    if (outcome->secondaryKind != TaskbarEngine::SecondaryKind::None && isActive()) {
                        engine.runSecondaryBackfill(*outcome, outcome->lines, stop);
                        if (isActive()) {
                            std::string enrichedLrc = serializeToEnhancedLrc(outcome->lines);
                            if (!enrichedLrc.empty() && enrichedLrc != primaryLrc) {
                                publish(2, enrichedLrc, outcome->durationSec, true);
                            }
                        }
                    }
                }
            }

            if (SUCCEEDED(hrInit)) RoUninitialize();
        });
}

} // namespace island
