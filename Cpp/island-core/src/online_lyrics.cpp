#include "online_lyrics.h"
#include "online_lyrics_parse.h"
#include "handles.h"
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
#include <cstdio>
#include <cstring>
#include <cwctype>
#include <fstream>
#include <optional>
#include <set>
#include <sstream>
#include <vector>

namespace island {
namespace {

using namespace winrt::Windows::Data::Json;
using namespace island::lyrics_parse;

std::string wideToUtf8(std::wstring_view w) {
    if (w.empty()) return {};
    int n = WideCharToMultiByte(CP_UTF8, 0, w.data(), static_cast<int>(w.size()), nullptr, 0, nullptr, nullptr);
    if (n <= 0) return {};
    std::string out(static_cast<size_t>(n), '\0');
    WideCharToMultiByte(CP_UTF8, 0, w.data(), static_cast<int>(w.size()), out.data(), n, nullptr, nullptr);
    return out;
}

std::wstring utf8ToWide(std::string_view s) {
    if (s.empty()) return {};
    int n = MultiByteToWideChar(CP_UTF8, 0, s.data(), static_cast<int>(s.size()), nullptr, 0);
    if (n <= 0) return {};
    std::wstring out(static_cast<size_t>(n), L'\0');
    MultiByteToWideChar(CP_UTF8, 0, s.data(), static_cast<int>(s.size()), out.data(), n);
    return out;
}

std::optional<std::vector<uint8_t>> base64Decode(std::string_view input) {
    std::string cleaned;
    cleaned.reserve(input.size());
    for (char c : input) {
        if (c != ' ' && c != '\t' && c != '\r' && c != '\n') cleaned.push_back(c);
    }
    if (cleaned.empty()) return std::nullopt;
    DWORD len = 0;
    if (!CryptStringToBinaryA(cleaned.data(), static_cast<DWORD>(cleaned.size()), CRYPT_STRING_BASE64, nullptr, &len, nullptr, nullptr)) {
        return std::nullopt;
    }
    if (len > kMaxLyricBytes * 2) return std::nullopt;
    std::vector<uint8_t> out(len);
    if (!CryptStringToBinaryA(cleaned.data(), static_cast<DWORD>(cleaned.size()), CRYPT_STRING_BASE64, out.data(), &len, nullptr, nullptr)) {
        return std::nullopt;
    }
    out.resize(len);
    return out;
}

// ---------- 纯 C++23 RFC1950 / RFC1951 Zlib Inflate（用于 KRC 与 QRC 解压） ----------

struct BitReader {
    const uint8_t* data = nullptr;
    size_t size = 0;
    size_t pos = 0;
    uint32_t buf = 0;
    int bits = 0;

    bool ensure(int n) {
        while (bits < n) {
            if (pos >= size) return false;
            buf |= static_cast<uint32_t>(data[pos++]) << bits;
            bits += 8;
        }
        return true;
    }
    uint32_t read(int n) {
        if (n == 0) return 0;
        if (!ensure(n)) return 0xFFFFFFFFu;
        uint32_t v = buf & ((1u << n) - 1u);
        buf >>= n;
        bits -= n;
        return v;
    }
    void alignByte() {
        int drop = bits & 7;
        buf >>= drop;
        bits -= drop;
    }
};

struct HuffTable {
    static constexpr int kMaxBits = 15;
    std::array<int, kMaxBits + 1> count{};
    std::vector<int> symbols;

    bool build(const int* lengths, int num) {
        count.fill(0);
        for (int i = 0; i < num; ++i) {
            if (lengths[i] < 0 || lengths[i] > kMaxBits) return false;
            ++count[lengths[i]];
        }
        if (count[0] == num) {
            symbols.clear();
            return true;
        }
        int left = 1;
        for (int len = 1; len <= kMaxBits; ++len) {
            left <<= 1;
            left -= count[len];
            if (left < 0) return false;
        }
        std::array<int, kMaxBits + 1> offs{};
        for (int len = 1; len < kMaxBits; ++len) offs[len + 1] = offs[len] + count[len];
        symbols.assign(num, 0);
        for (int sym = 0; sym < num; ++sym) {
            if (lengths[sym] != 0) symbols[offs[lengths[sym]]++] = sym;
        }
        return true;
    }

    int decode(BitReader& br) const {
        int code = 0, first = 0, index = 0;
        for (int len = 1; len <= kMaxBits; ++len) {
            uint32_t b = br.read(1);
            if (b == 0xFFFFFFFFu) return -1;
            code |= static_cast<int>(b);
            int c = count[len];
            if (code - c < first) return symbols[index + (code - first)];
            index += c;
            first = (first + c) << 1;
            code <<= 1;
        }
        return -1;
    }
};

std::optional<std::string> zlibInflate(const uint8_t* data, size_t size) {
    if (size < 6) return std::nullopt;
    uint8_t cmf = data[0], flg = data[1];
    if ((cmf & 0x0F) != 8 || (((static_cast<uint32_t>(cmf) << 8) | flg) % 31) != 0) return std::nullopt;
    size_t start = (flg & 0x20) ? 6 : 2;
    if (start >= size) return std::nullopt;

    BitReader br{data + start, size - start, 0, 0, 0};
    std::string out;
    out.reserve(std::min<size_t>(size * 4, kMaxLyricBytes));

    static constexpr int kLenBase[29] = {
        3,4,5,6,7,8,9,10,11,13,15,17,19,23,27,31,35,43,51,59,67,83,99,115,131,163,195,227,258
    };
    static constexpr int kLenExtra[29] = {
        0,0,0,0,0,0,0,0,1,1,1,1,2,2,2,2,3,3,3,3,4,4,4,4,5,5,5,5,0
    };
    static constexpr int kDistBase[30] = {
        1,2,3,4,5,7,9,13,17,25,33,49,65,97,129,193,257,385,513,769,
        1025,1537,2049,3073,4097,6145,8193,12289,16385,24577
    };
    static constexpr int kDistExtra[30] = {
        0,0,0,0,1,1,2,2,3,3,4,4,5,5,6,6,7,7,8,8,9,9,10,10,11,11,12,12,13,13
    };
    static constexpr int kOrder[19] = {16,17,18,0,8,7,9,6,10,5,11,4,12,3,13,2,14,1,15};

    bool bfinal = false;
    while (!bfinal) {
        uint32_t bf = br.read(1);
        uint32_t btype = br.read(2);
        if (bf == 0xFFFFFFFFu || btype == 0xFFFFFFFFu || btype == 3) return std::nullopt;
        bfinal = (bf != 0);

        if (btype == 0) {
            br.alignByte();
            uint32_t len = br.read(16);
            uint32_t nlen = br.read(16);
            if (len == 0xFFFFFFFFu || nlen == 0xFFFFFFFFu || ((len ^ 0xFFFFu) & 0xFFFFu) != nlen) return std::nullopt;
            if (out.size() + len > kMaxLyricBytes) return std::nullopt;
            for (uint32_t i = 0; i < len; ++i) {
                uint32_t ch = br.read(8);
                if (ch == 0xFFFFFFFFu) return std::nullopt;
                out.push_back(static_cast<char>(ch));
            }
        } else {
            HuffTable litTable, distTable;
            if (btype == 1) {
                int litLen[288], distLen[32];
                for (int i = 0; i <= 143; ++i) litLen[i] = 8;
                for (int i = 144; i <= 255; ++i) litLen[i] = 9;
                for (int i = 256; i <= 279; ++i) litLen[i] = 7;
                for (int i = 280; i <= 287; ++i) litLen[i] = 8;
                for (int i = 0; i < 32; ++i) distLen[i] = 5;
                if (!litTable.build(litLen, 288) || !distTable.build(distLen, 32)) return std::nullopt;
            } else {
                uint32_t hlit = br.read(5);
                uint32_t hdist = br.read(5);
                uint32_t hclen = br.read(4);
                if (hlit == 0xFFFFFFFFu || hdist == 0xFFFFFFFFu || hclen == 0xFFFFFFFFu) return std::nullopt;
                int nlit = static_cast<int>(hlit) + 257;
                int ndist = static_cast<int>(hdist) + 1;
                int ncode = static_cast<int>(hclen) + 4;
                if (nlit > 286 || ndist > 30) return std::nullopt;
                int clen[19]{};
                for (int i = 0; i < ncode; ++i) {
                    uint32_t v = br.read(3);
                    if (v == 0xFFFFFFFFu) return std::nullopt;
                    clen[kOrder[i]] = static_cast<int>(v);
                }
                HuffTable codeTable;
                if (!codeTable.build(clen, 19)) return std::nullopt;
                std::vector<int> lengths(nlit + ndist, 0);
                int idx = 0;
                while (idx < nlit + ndist) {
                    int sym = codeTable.decode(br);
                    if (sym < 0) return std::nullopt;
                    if (sym < 16) {
                        lengths[idx++] = sym;
                    } else {
                        int repeat = 0, val = 0;
                        if (sym == 16) {
                            if (idx == 0) return std::nullopt;
                            val = lengths[idx - 1];
                            uint32_t r = br.read(2);
                            if (r == 0xFFFFFFFFu) return std::nullopt;
                            repeat = 3 + static_cast<int>(r);
                        } else if (sym == 17) {
                            uint32_t r = br.read(3);
                            if (r == 0xFFFFFFFFu) return std::nullopt;
                            repeat = 3 + static_cast<int>(r);
                        } else if (sym == 18) {
                            uint32_t r = br.read(7);
                            if (r == 0xFFFFFFFFu) return std::nullopt;
                            repeat = 11 + static_cast<int>(r);
                        } else return std::nullopt;
                        if (idx + repeat > nlit + ndist) return std::nullopt;
                        while (repeat-- > 0) lengths[idx++] = val;
                    }
                }
                if (!litTable.build(lengths.data(), nlit) || !distTable.build(lengths.data() + nlit, ndist)) return std::nullopt;
            }
            for (;;) {
                int sym = litTable.decode(br);
                if (sym < 0) return std::nullopt;
                if (sym < 256) {
                    if (out.size() + 1 > kMaxLyricBytes) return std::nullopt;
                    out.push_back(static_cast<char>(sym));
                } else if (sym == 256) {
                    break;
                } else {
                    int li = sym - 257;
                    if (li >= 29) return std::nullopt;
                    uint32_t le = br.read(kLenExtra[li]);
                    if (le == 0xFFFFFFFFu) return std::nullopt;
                    int length = kLenBase[li] + static_cast<int>(le);
                    int di = distTable.decode(br);
                    if (di < 0 || di >= 30) return std::nullopt;
                    uint32_t de = br.read(kDistExtra[di]);
                    if (de == 0xFFFFFFFFu) return std::nullopt;
                    size_t dist = static_cast<size_t>(kDistBase[di] + static_cast<int>(de));
                    if (dist == 0 || dist > out.size() || out.size() + length > kMaxLyricBytes) return std::nullopt;
                    for (int k = 0; k < length; ++k) out.push_back(out[out.size() - dist]);
                }
            }
        }
    }
    while (!out.empty() && out.back() == '\0') out.pop_back();
    return stripBom(out);
}

std::optional<std::string> decryptKrc(std::string_view input) {
    if (input.empty() || input.size() > kMaxLyricBytes * 2) return std::nullopt;
    std::string trimmed = trimAscii(input);
    if (!trimmed.empty() && trimmed.front() == '[') return stripBom(trimmed);
    std::vector<uint8_t> decoded;
    if (input.starts_with("krc1")) {
        decoded.assign(input.begin(), input.end());
    } else {
        auto b = base64Decode(trimmed);
        if (!b) return std::nullopt;
        decoded = std::move(*b);
    }
    if (decoded.size() < 5 || std::memcmp(decoded.data(), "krc1", 4) != 0) return std::nullopt;
    static constexpr uint8_t kKey[16] = {64, 71, 97, 119, 94, 50, 116, 71, 81, 54, 49, 45, 206, 210, 110, 105};
    std::vector<uint8_t> comp(decoded.size() - 4);
    for (size_t i = 0; i < comp.size(); ++i) comp[i] = decoded[4 + i] ^ kKey[i % 16];
    return zlibInflate(comp.data(), comp.size());
}

std::optional<std::string> decryptQrc(std::string_view hex) {
    if (hex.empty() || hex.size() > kMaxLyricBytes * 2 || (hex.size() % 16) != 0) return std::nullopt;
    auto hexVal = [](char c) -> int {
        if (c >= '0' && c <= '9') return c - '0';
        if (c >= 'a' && c <= 'f') return c - 'a' + 10;
        if (c >= 'A' && c <= 'F') return c - 'A' + 10;
        return -1;
    };
    std::vector<uint8_t> cipher(hex.size() / 2);
    for (size_t i = 0; i < cipher.size(); ++i) {
        int hi = hexVal(hex[2 * i]), lo = hexVal(hex[2 * i + 1]);
        if (hi < 0 || lo < 0) return std::nullopt;
        cipher[i] = static_cast<uint8_t>((hi << 4) | lo);
    }
    static constexpr unsigned char kQrcKey[24] = {
        '!','@','#',')','(','*','$','%','1','2','3','Z','X','C','!','@','!','@','#',')','(','N','H','L'
    };
    unsigned char schedule[3][16][6]{};
    three_des_key_setup(kQrcKey, schedule, 1 /* DES_DECRYPT */);
    std::vector<uint8_t> plain(cipher.size());
    for (size_t i = 0; i < cipher.size(); i += 8) {
        three_des_crypt(cipher.data() + i, plain.data() + i, schedule);
    }
    return zlibInflate(plain.data(), plain.size());
}

// ---------- 原版 taskbar_formats.rs 1:1 解析器（纯 C++23 核心位于 online_lyrics_parse.h） ----------

std::vector<LyricLine> parseWordLinesWithKrcLang(std::string_view input, std::string_view fmt) {
    auto out = lyrics_parse::parseWordLines(input, fmt);

    // KRC 内嵌 [language:base64] 翻译与音译（依赖 WinRT JsonObject 解析）
    if (fmt == "Krc" && !out.empty()) {
        std::string_view all2 = stripBomView(input);
        while (!all2.empty()) {
            auto nl = all2.find('\n');
            std::string_view line = (nl == std::string_view::npos) ? all2 : all2.substr(0, nl);
            all2.remove_prefix((nl == std::string_view::npos) ? all2.size() : nl + 1);
            if (!line.empty() && line.back() == '\r') line.remove_suffix(1);
            if (line.starts_with("[language:") && line.ends_with("]")) {
                auto encoded = line.substr(10, line.size() - 11);
                if (auto bytes = base64Decode(encoded)) {
                    JsonObject doc{nullptr};
                    if (JsonObject::TryParse(utf8ToWide(std::string_view(reinterpret_cast<const char*>(bytes->data()), bytes->size())), doc) && doc) {
                        auto groupsVal = doc.TryLookup(L"content");
                        if (groupsVal && groupsVal.ValueType() == JsonValueType::Array) {
                            for (const auto& gVal : groupsVal.GetArray()) {
                                if (gVal.ValueType() != JsonValueType::Object) continue;
                                auto g = gVal.GetObject();
                                const double rawKind = g.GetNamedNumber(L"type", -1.0);
                                if (!std::isfinite(rawKind) || (rawKind != 0.0 && rawKind != 1.0)) continue;
                                const int kind = (rawKind == 0.0) ? 0 : 1;
                                auto rowsVal = g.TryLookup(L"lyricContent");
                                if (!rowsVal || rowsVal.ValueType() != JsonValueType::Array) continue;
                                auto rows = rowsVal.GetArray();
                                for (uint32_t i = 0; i < out.size() && i < rows.Size(); ++i) {
                                    auto rowVal = rows.GetAt(i);
                                    if (rowVal.ValueType() != JsonValueType::Array) continue;
                                    std::string joined;
                                    for (const auto& partVal : rowVal.GetArray()) {
                                        if (partVal.ValueType() != JsonValueType::String) continue;
                                        std::string part = wideToUtf8(partVal.GetString());
                                        if (kind == 0 && !joined.empty() && !part.empty() && joined.back() != ' ' && part.front() != ' ') {
                                            joined.push_back(' ');
                                        }
                                        joined.append(part);
                                        if (joined.size() >= kMaxLrcLineTextBytes) break;
                                    }
                                    joined = trimAscii(truncateUtf8(joined, kMaxLrcLineTextBytes));
                                    if (kind == 0) out[i].romanization = std::move(joined);
                                    else out[i].translation = std::move(joined);
                                }
                            }
                        }
                    }
                }
                break;
            }
        }
    }
    return out;
}

// ---------- Go Lyrics Worker IPC 客户端（完全复刻 worker.rs） ----------

class LyricWorkerClient {
public:
    static LyricWorkerClient& instance() {
        static LyricWorkerClient inst;
        return inst;
    }

    JsonObject call(const JsonObject& req, std::stop_token stop, int timeoutMs = 12000) {
        std::lock_guard guard(callLock);
        if (stop.stop_requested()) return JsonObject{nullptr};
        if (!ensureStarted()) return JsonObject{nullptr};
        uint64_t id = ++nextId;
        req.Insert(L"ID", JsonValue::CreateNumberValue(static_cast<double>(id)));
        req.Insert(L"Version", JsonValue::CreateNumberValue(1));
        req.Insert(L"TimeoutMS", JsonValue::CreateNumberValue(timeoutMs));

        std::string line = wideToUtf8(req.Stringify());
        line.push_back('\n');
        DWORD written = 0;
        if (!WriteFile(stdinWrite, line.data(), static_cast<DWORD>(line.size()), &written, nullptr) || written != line.size()) {
            killLocked();
            return JsonObject{nullptr};
        }

        const ULONGLONG deadline = GetTickCount64() + static_cast<ULONGLONG>(timeoutMs) + 2000;
        while (!stop.stop_requested() && GetTickCount64() < deadline) {
            auto respLine = readLineWithTimeout(stop, deadline);
            if (!respLine) {
                if (stop.stop_requested()) {
                    JsonObject cancelReq;
                    cancelReq.Insert(L"ID", JsonValue::CreateNumberValue(static_cast<double>(id)));
                    cancelReq.Insert(L"Version", JsonValue::CreateNumberValue(1));
                    cancelReq.Insert(L"Op", JsonValue::CreateStringValue(L"cancel"));
                    std::string cl = wideToUtf8(cancelReq.Stringify()) + "\n";
                    DWORD w2 = 0;
                    WriteFile(stdinWrite, cl.data(), static_cast<DWORD>(cl.size()), &w2, nullptr);
                    return JsonObject{nullptr};
                }
                killLocked();
                return JsonObject{nullptr};
            }
            JsonObject env{nullptr};
            if (!JsonObject::TryParse(utf8ToWide(*respLine), env) || !env) {
                killLocked();
                return JsonObject{nullptr};
            }
            auto ridOpt = safeDoubleToU64(env.GetNamedNumber(L"ID", 0.0));
            if (!ridOpt || *ridOpt != id) continue; // 丢弃非法 ID 或已取消旧请求的迟到回复
            auto errVal = env.TryLookup(L"Error");
            if (errVal && errVal.ValueType() == JsonValueType::String && !errVal.GetString().empty()) {
                return JsonObject{nullptr};
            }
            return env;
        }
        return JsonObject{nullptr};
    }

    ~LyricWorkerClient() {
        std::lock_guard guard(callLock);
        killLocked();
    }

private:
    std::mutex callLock;
    HANDLE process = nullptr;
    HANDLE stdinWrite = nullptr;
    HANDLE stdoutRead = nullptr;
    std::string readBuf;
    uint64_t nextId = 0;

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

    bool ensureStarted() {
        if (process) {
            DWORD code = 0;
            if (GetExitCodeProcess(process, &code) && code == STILL_ACTIVE) return true;
            killLocked();
        }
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
        BOOL ok = CreateProcessW(exe.c_str(), cmd.data(), nullptr, nullptr, TRUE,
            CREATE_NO_WINDOW, nullptr, exe.parent_path().c_str(), &si, &pi);
        inR.reset();
        outW.reset();
        if (!ok) return false;
        UniqueHandle thread(pi.hThread);
        thread.reset();
        process = pi.hProcess;
        stdinWrite = inW.release();
        stdoutRead = outR.release();
        readBuf.clear();
        return true;
    }

    void killLocked() {
        if (stdinWrite) { CloseHandle(stdinWrite); stdinWrite = nullptr; }
        if (stdoutRead) { CloseHandle(stdoutRead); stdoutRead = nullptr; }
        if (process) {
            TerminateProcess(process, 0);
            WaitForSingleObject(process, 300);
            CloseHandle(process);
            process = nullptr;
        }
        readBuf.clear();
    }

    std::optional<std::string> readLineWithTimeout(std::stop_token stop, ULONGLONG deadline) {
        for (;;) {
            if (auto nl = readBuf.find('\n'); nl != std::string::npos) {
                std::string line = readBuf.substr(0, nl);
                readBuf.erase(0, nl + 1);
                return line;
            }
            if (stop.stop_requested() || GetTickCount64() >= deadline) return std::nullopt;
            DWORD avail = 0;
            if (!PeekNamedPipe(stdoutRead, nullptr, 0, nullptr, &avail, nullptr)) return std::nullopt;
            if (avail == 0) {
                DWORD code = 0;
                if (GetExitCodeProcess(process, &code) && code != STILL_ACTIVE) return std::nullopt;
                Sleep(15);
                continue;
            }
            char chunk[16384];
            DWORD toRead = std::min<DWORD>(avail, sizeof(chunk));
            DWORD got = 0;
            if (!ReadFile(stdoutRead, chunk, toRead, &got, nullptr) || got == 0) return std::nullopt;
            readBuf.append(chunk, got);
            if (readBuf.size() > 12 * 1024 * 1024) return std::nullopt;
        }
    }
};

// ---------- 原版 taskbar.rs Engine 1:1 顺序多源引擎 ----------

std::wstring detectOfficialPlayer(std::wstring_view source) {
    std::wstring low(source);
    for (auto& ch : low) ch = static_cast<wchar_t>(std::towlower(ch));
    if (low.find(L"cloudmusic") != std::wstring::npos || low.find(L"netease") != std::wstring::npos) return L"Netease";
    if (low.find(L"qqmusic") != std::wstring::npos) return L"QQMusic";
    if (low.find(L"soda") != std::wstring::npos || low.find(L"qishui") != std::wstring::npos) return L"SodaMusic";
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

std::vector<LyricLine> decodePayload(const JsonObject& payload, std::wstring_view source, const JsonObject& hit, uint64_t trackDurMs) {
    std::vector<LyricLine> lines;
    auto docVal = payload.TryLookup(L"Document");
    if (docVal && docVal.ValueType() == JsonValueType::Object) {
        auto arrVal = docVal.GetObject().TryLookup(L"lines");
        if (arrVal && arrVal.ValueType() == JsonValueType::Array) {
            size_t totalChars = 0;
            for (const auto& itemVal : arrVal.GetArray()) {
                if (lines.size() >= kMaxOutputLines || totalChars >= kMaxTotalOutputChars) break;
                if (itemVal.ValueType() != JsonValueType::Object) continue;
                auto item = itemVal.GetObject();
                auto atOpt = safeDoubleToU64(item.GetNamedNumber(L"at", 0.0), static_cast<double>(kMaxLyricTimestampMs));
                if (!atOpt) continue;
                LyricLine ln;
                ln.at = *atOpt;
                ln.text = std::string(truncateUtf8(jsonStr(item, L"text"), kMaxLrcLineTextBytes));
                ln.translation = std::string(truncateUtf8(jsonStr(item, L"translation"), kMaxLrcLineTextBytes));
                ln.romanization = std::string(truncateUtf8(jsonStr(item, L"romanization"), kMaxLrcLineTextBytes));
                if (ln.text.empty()) continue;
                if (ln.text.size() > kMaxTotalOutputChars - totalChars) break;
                totalChars += ln.text.size();
                lines.push_back(std::move(ln));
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
            if (auto txt = decryptQrc(orig)) lines = parseWordLinesWithKrcLang(*txt, "Qrc");
        } else if (fmt == "Krc") {
            std::string txt;
            std::string trimmed = stripBom(orig);
            bool alreadyPlain = false;
            if (!trimmed.empty() && trimmed.front() == '[') {
                auto end = trimmed.find(']');
                if (end != std::string::npos && trimmed.substr(0, end).find(',') != std::string::npos) alreadyPlain = true;
            }
            if (alreadyPlain) txt = std::move(trimmed);
            else if (auto dec = decryptKrc(orig)) txt = std::move(*dec);
            if (!txt.empty()) lines = parseWordLinesWithKrcLang(txt, "Krc");
        } else if (fmt == "Yrc") {
            lines = parseWordLinesWithKrcLang(orig, "Yrc");
            if (lines.empty() && !fallback.empty()) lines = parseLrcLines(fallback);
        } else {
            lines = parseLrcLines(orig);
        }
    }
    if (lines.empty()) return {};

    for (auto [secText, isRoma] : {std::pair<const std::string&, bool>(trans, false), std::pair<const std::string&, bool>(roma, true)}) {
        if (secText.empty()) continue;
        auto extra = parseWordLinesWithKrcLang(secText, "Yrc");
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
    std::wstring title, artist, album, sourceApp, songId;
    uint64_t durationMs = 0;
    std::stop_token stop;
    double resolvedDurationSec = 0.0;

    JsonObject invoke(const JsonObject& req) {
        req.Insert(L"Title", JsonValue::CreateStringValue(title));
        req.Insert(L"Artist", JsonValue::CreateStringValue(artist));
        req.Insert(L"Album", JsonValue::CreateStringValue(album));
        req.Insert(L"DurationMS", JsonValue::CreateNumberValue(static_cast<double>(durationMs)));
        return LyricWorkerClient::instance().call(req, stop);
    }

    std::vector<JsonObject> plan() {
        JsonObject req;
        req.Insert(L"Op", JsonValue::CreateStringValue(L"taskbar-plan"));
        return hitsFrom(invoke(req));
    }

    std::vector<JsonObject> search(const std::wstring& source, const JsonObject& variant) {
        JsonObject req;
        req.Insert(L"Op", JsonValue::CreateStringValue(L"taskbar-search"));
        req.Insert(L"Source", JsonValue::CreateStringValue(source));
        req.Insert(L"Hit", variant);
        return hitsFrom(invoke(req));
    }

    std::vector<LyricLine> fetch(const std::wstring& source, const JsonObject& hit, bool qrc) {
        JsonObject req;
        req.Insert(L"Op", JsonValue::CreateStringValue(qrc ? L"taskbar-qrc" : L"taskbar-fetch"));
        req.Insert(L"Source", JsonValue::CreateStringValue(source));
        req.Insert(L"Hit", hit);
        auto resp = invoke(req);
        if (!resp) return {};
        auto pVal = resp.TryLookup(L"Payload");
        if (!pVal || pVal.ValueType() != JsonValueType::Object) return {};
        auto lines = decodePayload(pVal.GetObject(), source, hit, durationMs);
        if (!lines.empty() && hit) {
            double dm = hit.GetNamedNumber(L"DurationMS", 0.0);
            if (std::isfinite(dm) && dm > 0.0 && dm <= static_cast<double>(kMaxLyricTimestampMs)) {
                resolvedDurationSec = dm / 1000.0;
            }
        }
        return lines;
    }

    void qqSecondary(const JsonObject& hit, std::vector<LyricLine>& content) {
        auto l = fetch(L"QQMusic", hit, false);
        if (l.empty()) return;
        std::vector<LyricLine> trans, roma;
        for (const auto& c : l) {
            if (!c.translation.empty()) trans.push_back(LyricLine{c.at, c.until, c.translation, {}, {}, {}});
            if (!c.romanization.empty()) roma.push_back(LyricLine{c.at, c.until, c.romanization, {}, {}, {}});
        }
        attachSecondary(content, trans, false);
        attachSecondary(content, roma, true);
    }

    std::vector<LyricLine> metadata(const std::wstring& source, const std::vector<JsonObject>& variants) {
        std::set<std::string> searched, attempted;
        for (const auto& variant : variants) {
            if (stop.stop_requested()) return {};
            std::string q = jsonExtra(variant, L"query");
            if (!searched.insert(q).second) continue;
            auto ranked = search(source, variant);
            size_t limit = (source == L"SodaMusic") ? 3 : ranked.size();
            size_t tried = 0;
            for (const auto& hit : ranked) {
                if (tried >= limit || stop.stop_requested()) break;
                std::string id = jsonStr(hit, L"ID");
                if (!attempted.insert(id).second) continue;
                ++tried;
                auto lines = fetch(source, hit, false);
                if (!lines.empty()) return lines;
            }
        }
        return {};
    }

    std::vector<LyricLine> runOnline() {
        if (title.empty() || stop.stop_requested()) return {};
        auto variants = plan();
        const std::wstring& player = sourceApp;

        // 1. 网易云精准 song_id 直取（100% 不串歌）
        if (player == L"Netease" && !songId.empty()) {
            JsonObject hit;
            hit.Insert(L"ID", JsonValue::CreateStringValue(songId));
            auto lines = fetch(L"Netease", hit, false);
            if (!lines.empty()) return lines;
        }
        // 2. QQ 音乐精准 qq:/qqid: 直取
        if (player == L"QQMusic" && !songId.empty()) {
            if (songId.starts_with(L"qq:") && songId.size() >= 11 && songId.size() <= 35) {
                JsonObject hit, extra;
                extra.Insert(L"mid", JsonValue::CreateStringValue(songId.substr(3)));
                hit.Insert(L"Extra", extra);
                auto lines = fetch(L"QQMusic", hit, false);
                if (!lines.empty()) return lines;
            } else if (songId.starts_with(L"qqid:") && songId.size() > 5 && songId.size() <= 21) {
                JsonObject hit;
                hit.Insert(L"ID", JsonValue::CreateStringValue(songId.substr(5)));
                auto lines = fetch(L"QQMusic", hit, true);
                if (!lines.empty()) return lines;
            }
        }
        // 3. 汽水音乐优先
        if (player == L"SodaMusic") {
            auto lines = metadata(L"SodaMusic", variants);
            if (!lines.empty()) return lines;
        }
        // 4. Kugou（逐字 KRC + QQ 补译文）
        for (const auto& variant : variants) {
            if (stop.stop_requested()) return {};
            auto ranked = search(L"Kugou", variant);
            for (const auto& hit : ranked) {
                if (stop.stop_requested()) return {};
                uint64_t dur = durationMs;
                if (dur == 0) {
                    if (auto dmOpt = safeDoubleToU64(hit.GetNamedNumber(L"DurationMS", 0.0), static_cast<double>(kMaxLyricTimestampMs))) {
                        dur = *dmOpt;
                    }
                }
                JsonObject candReq;
                candReq.Insert(L"Op", JsonValue::CreateStringValue(L"taskbar-kugou-candidates"));
                candReq.Insert(L"Source", JsonValue::CreateStringValue(L"Kugou"));
                candReq.Insert(L"Hit", hit);
                candReq.Insert(L"DurationMS", JsonValue::CreateNumberValue(static_cast<double>(dur)));
                auto cands = hitsFrom(LyricWorkerClient::instance().call(candReq, stop));
                for (const auto& cand : cands) {
                    if (stop.stop_requested()) return {};
                    auto lines = fetch(L"Kugou", cand, false);
                    if (!lines.empty()) {
                        for (const auto& v : variants) {
                            auto qqHits = search(L"QQMusic", v);
                            if (!qqHits.empty()) {
                                qqSecondary(qqHits.front(), lines);
                                break;
                            }
                        }
                        if (resolvedDurationSec <= 0.0) {
                            double dm = hit.GetNamedNumber(L"DurationMS", 0.0);
                            if (std::isfinite(dm) && dm > 0.0 && dm <= static_cast<double>(kMaxLyricTimestampMs)) {
                                resolvedDurationSec = dm / 1000.0;
                            }
                        }
                        return lines;
                    }
                }
            }
        }
        // 5. QQMusic QRC（并保存候选列表复用给 LRC）
        std::vector<std::vector<JsonObject>> qqSaved;
        for (const auto& variant : variants) {
            if (stop.stop_requested()) return {};
            auto cands = search(L"QQMusic", variant);
            for (const auto& hit : cands) {
                if (stop.stop_requested()) return {};
                if (jsonStr(hit, L"ID").empty()) continue;
                auto lines = fetch(L"QQMusic", hit, true);
                if (!lines.empty()) {
                    qqSecondary(hit, lines);
                    return lines;
                }
            }
            qqSaved.push_back(std::move(cands));
        }
        // 6. QQMusic LRC（复用上述候选）
        for (const auto& cands : qqSaved) {
            for (const auto& hit : cands) {
                if (stop.stop_requested()) return {};
                auto lines = fetch(L"QQMusic", hit, false);
                if (!lines.empty()) return lines;
            }
        }
        // 7. LRCLIB（原文 + 简体）
        for (bool structured : {false, true}) {
            if (stop.stop_requested()) return {};
            JsonObject req;
            req.Insert(L"Op", JsonValue::CreateStringValue(L"taskbar-fetch"));
            req.Insert(L"Source", JsonValue::CreateStringValue(L"LRCLIB"));
            req.Insert(L"Structured", JsonValue::CreateBooleanValue(structured));
            auto resp = invoke(req);
            if (resp) {
                auto pVal = resp.TryLookup(L"Payload");
                if (pVal && pVal.ValueType() == JsonValueType::Object) {
                    auto lines = decodePayload(pVal.GetObject(), L"LRCLIB", JsonObject{}, durationMs);
                    if (!lines.empty()) return lines;
                }
            }
        }
        // 8. 非网易云时尝试网易云元数据搜索
        if (player != L"Netease") {
            auto lines = metadata(L"Netease", variants);
            if (!lines.empty()) return lines;
        }
        // 9. 非汽水时尝试汽水元数据搜索
        if (player != L"SodaMusic") {
            auto lines = metadata(L"SodaMusic", variants);
            if (!lines.empty()) return lines;
        }
        return {};
    }
};

std::wstring makeCacheName(const std::wstring& source, const std::wstring& songId,
                           const std::wstring& artist, const std::wstring& title) {
    std::wstring base = !songId.empty() ? (L"v2_" + source + L"_" + songId) : (L"v2_" + artist + L" - " + title);
    std::wstring clean;
    for (wchar_t ch : base) {
        if (ch < 32 || ch == L'\\' || ch == L'/' || ch == L':' || ch == L'*' ||
            ch == L'?' || ch == L'"' || ch == L'<' || ch == L'>' || ch == L'|') clean.push_back(L'_');
        else clean.push_back(ch);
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
        if ((c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') ||
            c == '-' || c == '_' || c == '.' || c == '~') {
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
    auto lines = parseWordLinesWithKrcLang(raw, format);
    if (lines.empty() && !fallback.empty()) lines = parseLrcLines(fallback);
    if (!lines.empty() && !translation.empty()) {
        auto extra = parseWordLinesWithKrcLang(translation, "Yrc");
        if (extra.empty()) extra = parseLrcLines(translation);
        attachSecondary(lines, extra, false);
    }
    return serializeToEnhancedLrc(lines);
}

std::string OnlineLyrics::decodeKrcToEnhancedLrc(std::string_view rawBytes) {
    auto plain = decryptKrc(rawBytes);
    if (!plain || plain->empty()) return {};
    auto lines = parseWordLinesWithKrcLang(*plain, "Krc");
    return serializeToEnhancedLrc(lines);
}

void OnlineLyrics::request(uint64_t generation, const std::wstring& key, const std::wstring& source,
                           const std::wstring& artist, const std::wstring& title, const std::wstring& album,
                           const std::wstring& songId, double durationSeconds, const std::filesystem::path& cacheDir) {
    cancel();
    if (title.empty()) return;
    activeGen.store(generation, std::memory_order_release);

    worker = std::jthread([this, generation, key, source, artist, title, album, songId, durationSeconds, cacheDir](std::stop_token stop) {
        const HRESULT hrInit = RoInitialize(RO_INIT_MULTITHREADED);
        auto res = std::make_shared<Result>();
        res->generation = generation;
        res->key = key;

        std::wstring player = detectOfficialPlayer(source);
        std::filesystem::path cacheFile;
        if (!cacheDir.empty()) {
            cacheFile = cacheDir / L"OnlineCache" / makeCacheName(player, songId, artist, title);
            std::error_code ec;
            if (std::filesystem::is_regular_file(cacheFile, ec)) {
                auto sz = std::filesystem::file_size(cacheFile, ec);
                if (!ec && sz > 0 && sz <= kMaxLyricBytes) {
                    std::ifstream f(cacheFile, std::ios::binary);
                    std::string cached(static_cast<size_t>(sz), '\0');
                    if (f.read(cached.data(), static_cast<std::streamsize>(sz)) && !cached.empty()) {
                        res->lrc = std::move(cached);
                        res->ready = true;
                    }
                }
            }
        }

        if (res->lrc.empty() && !stop.stop_requested()) {
            TaskbarEngine engine;
            engine.title = title;
            engine.artist = artist;
            engine.album = album;
            engine.sourceApp = player;
            engine.songId = songId;
            engine.durationMs = (durationSeconds > 0.0 && std::isfinite(durationSeconds))
                ? safeDoubleToU64(std::round(durationSeconds * 1000.0), static_cast<double>(kMaxLyricTimestampMs)).value_or(0)
                : 0;
            engine.stop = stop;

            auto lines = engine.runOnline();
            if (!lines.empty() && !stop.stop_requested()) {
                res->lrc = serializeToEnhancedLrc(lines);
                res->durationSeconds = engine.resolvedDurationSec;
                res->ready = true;
                if (!cacheFile.empty()) {
                    std::error_code ec;
                    std::filesystem::create_directories(cacheFile.parent_path(), ec);
                    std::ofstream out(cacheFile, std::ios::binary | std::ios::trunc);
                    if (out) out.write(res->lrc.data(), static_cast<std::streamsize>(res->lrc.size()));
                }
            }
        }

        if (!stop.stop_requested() && activeGen.load(std::memory_order_acquire) == generation) {
            std::lock_guard guard(lock);
            completed = std::move(res);
        }
        if (SUCCEEDED(hrInit)) RoUninitialize();
    });
}

} // namespace island
