#include "im_aggregator.h"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstdio>
#include <cwctype>
#include <deque>
#include <fstream>
#include <map>
#include <sstream>
#include <thread>
#include <unordered_map>

#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#include <objbase.h>
#include <oleauto.h>
#include <uiautomation.h>
#include "wechat4_uia.h"
#endif

namespace island::im {

namespace {

std::wstring toLowerCopy(std::wstring_view input) {
    std::wstring out;
    out.reserve(input.size());
    for (wchar_t ch : input) {
        out.push_back(static_cast<wchar_t>(std::towlower(static_cast<wint_t>(ch))));
    }
    return out;
}

bool containsCI(std::wstring_view hay, std::wstring_view needle) {
    if (hay.empty() || needle.empty() || hay.size() < needle.size()) return false;
    return toLowerCopy(hay).find(toLowerCopy(needle)) != std::wstring::npos;
}

std::wstring extractFilenameLower(std::wstring_view raw) {
    auto pos = raw.find_last_of(L"\\/");
    std::wstring_view tail = (pos == std::wstring_view::npos) ? raw : raw.substr(pos + 1);
    return toLowerCopy(tail);
}

std::wstring trimSpaces(std::wstring_view sv) {
    size_t start = 0;
    while (start < sv.size() && (sv[start] == L' ' || sv[start] == L'\t' || sv[start] == L'\r' || sv[start] == L'\n')) {
        ++start;
    }
    size_t end = sv.size();
    while (end > start && (sv[end - 1] == L' ' || sv[end - 1] == L'\t' || sv[end - 1] == L'\r' || sv[end - 1] == L'\n')) {
        --end;
    }
    return std::wstring(sv.substr(start, end - start));
}

#ifdef _WIN32
bool isUnreadNoiseText(std::wstring_view text) {
    if (text.empty()) return true;
    // Ignore pure digits (e.g. unread badge numbers "3", "99") or HH:MM timestamps
    bool allDigitsOrColon = true;
    for (wchar_t ch : text) {
        if (!((ch >= L'0' && ch <= L'9') || ch == L':' || ch == L'+' || ch == L' ')) {
            allDigitsOrColon = false;
            break;
        }
    }
    return allDigitsOrColon;
}
#endif

// Minimal strict JSON parser for portable three-state settings.json compatibility
// (zero external dependencies so im_aggregator_test compiles identically on Linux & Windows).
struct JsonNode {
    enum class Type { Null, Bool, Number, String, Array, Object };
    Type type = Type::Null;
    bool boolVal = false;
    double numVal = 0.0;
    std::string strVal;
    std::vector<JsonNode> arrVal;
    std::map<std::string, JsonNode> objVal;
};

class MiniJsonParser {
public:
    explicit MiniJsonParser(std::string_view src) : src_(src) {
        if (src_.size() >= 3 &&
            static_cast<unsigned char>(src_[0]) == 0xEF &&
            static_cast<unsigned char>(src_[1]) == 0xBB &&
            static_cast<unsigned char>(src_[2]) == 0xBF) {
            pos_ = 3;
        }
    }

    bool parse(JsonNode& out) {
        skipWs();
        if (!parseValue(out, 0)) return false;
        skipWs();
        return pos_ == src_.size();
    }

private:
    std::string_view src_;
    size_t pos_ = 0;

    void skipWs() {
        while (pos_ < src_.size()) {
            char c = src_[pos_];
            if (c == ' ' || c == '\t' || c == '\r' || c == '\n') ++pos_;
            else break;
        }
    }

    bool parseValue(JsonNode& out, int depth) {
        if (depth > 32 || pos_ >= src_.size()) return false;
        skipWs();
        if (pos_ >= src_.size()) return false;
        char c = src_[pos_];
        if (c == '{') return parseObject(out, depth + 1);
        if (c == '[') return parseArray(out, depth + 1);
        if (c == '"') {
            out.type = JsonNode::Type::String;
            return parseString(out.strVal);
        }
        if (c == 't' && src_.substr(pos_, 4) == "true") {
            pos_ += 4;
            out.type = JsonNode::Type::Bool;
            out.boolVal = true;
            return true;
        }
        if (c == 'f' && src_.substr(pos_, 5) == "false") {
            pos_ += 5;
            out.type = JsonNode::Type::Bool;
            out.boolVal = false;
            return true;
        }
        if (c == 'n' && src_.substr(pos_, 4) == "null") {
            pos_ += 4;
            out.type = JsonNode::Type::Null;
            return true;
        }
        if (c == '-' || (c >= '0' && c <= '9')) {
            return parseNumber(out);
        }
        return false;
    }

    bool parseString(std::string& out) {
        if (pos_ >= src_.size() || src_[pos_] != '"') return false;
        ++pos_;
        out.clear();
        while (pos_ < src_.size()) {
            char c = src_[pos_++];
            if (c == '"') return true;
            if (static_cast<unsigned char>(c) < 0x20) return false;
            if (c == '\\') {
                if (pos_ >= src_.size()) return false;
                char esc = src_[pos_++];
                switch (esc) {
                    case '"': out.push_back('"'); break;
                    case '\\': out.push_back('\\'); break;
                    case '/': out.push_back('/'); break;
                    case 'b': out.push_back('\b'); break;
                    case 'f': out.push_back('\f'); break;
                    case 'n': out.push_back('\n'); break;
                    case 'r': out.push_back('\r'); break;
                    case 't': out.push_back('\t'); break;
                    case 'u': {
                        if (pos_ + 4 > src_.size()) return false;
                        unsigned code = 0;
                        for (int i = 0; i < 4; ++i) {
                            char h = src_[pos_++];
                            code <<= 4;
                            if (h >= '0' && h <= '9') code |= static_cast<unsigned>(h - '0');
                            else if (h >= 'a' && h <= 'f') code |= static_cast<unsigned>(10 + h - 'a');
                            else if (h >= 'A' && h <= 'F') code |= static_cast<unsigned>(10 + h - 'A');
                            else return false;
                        }
                        if (code < 0x80) {
                            out.push_back(static_cast<char>(code));
                        } else if (code < 0x800) {
                            out.push_back(static_cast<char>(0xC0 | (code >> 6)));
                            out.push_back(static_cast<char>(0x80 | (code & 0x3F)));
                        } else {
                            out.push_back(static_cast<char>(0xE0 | (code >> 12)));
                            out.push_back(static_cast<char>(0x80 | ((code >> 6) & 0x3F)));
                            out.push_back(static_cast<char>(0x80 | (code & 0x3F)));
                        }
                        break;
                    }
                    default: return false;
                }
            } else {
                out.push_back(c);
            }
        }
        return false;
    }

    bool parseNumber(JsonNode& out) {
        size_t start = pos_;
        if (src_[pos_] == '-') ++pos_;
        if (pos_ >= src_.size()) return false;
        if (src_[pos_] == '0') {
            ++pos_;
        } else if (src_[pos_] >= '1' && src_[pos_] <= '9') {
            while (pos_ < src_.size() && src_[pos_] >= '0' && src_[pos_] <= '9') ++pos_;
        } else {
            return false;
        }
        if (pos_ < src_.size() && src_[pos_] == '.') {
            ++pos_;
            if (pos_ >= src_.size() || src_[pos_] < '0' || src_[pos_] > '9') return false;
            while (pos_ < src_.size() && src_[pos_] >= '0' && src_[pos_] <= '9') ++pos_;
        }
        if (pos_ < src_.size() && (src_[pos_] == 'e' || src_[pos_] == 'E')) {
            ++pos_;
            if (pos_ < src_.size() && (src_[pos_] == '+' || src_[pos_] == '-')) ++pos_;
            if (pos_ >= src_.size() || src_[pos_] < '0' || src_[pos_] > '9') return false;
            while (pos_ < src_.size() && src_[pos_] >= '0' && src_[pos_] <= '9') ++pos_;
        }
        try {
            out.numVal = std::stod(std::string(src_.substr(start, pos_ - start)));
        } catch (...) {
            return false;
        }
        out.type = JsonNode::Type::Number;
        return true;
    }

    bool parseArray(JsonNode& out, int depth) {
        ++pos_; // '['
        out.type = JsonNode::Type::Array;
        out.arrVal.clear();
        skipWs();
        if (pos_ < src_.size() && src_[pos_] == ']') {
            ++pos_;
            return true;
        }
        while (pos_ < src_.size()) {
            JsonNode elem;
            if (!parseValue(elem, depth)) return false;
            out.arrVal.push_back(std::move(elem));
            skipWs();
            if (pos_ < src_.size() && src_[pos_] == ',') {
                ++pos_;
                continue;
            }
            if (pos_ < src_.size() && src_[pos_] == ']') {
                ++pos_;
                return true;
            }
            return false;
        }
        return false;
    }

    bool parseObject(JsonNode& out, int depth) {
        ++pos_; // '{'
        out.type = JsonNode::Type::Object;
        out.objVal.clear();
        skipWs();
        if (pos_ < src_.size() && src_[pos_] == '}') {
            ++pos_;
            return true;
        }
        while (pos_ < src_.size()) {
            skipWs();
            std::string key;
            if (!parseString(key)) return false;
            skipWs();
            if (pos_ >= src_.size() || src_[pos_] != ':') return false;
            ++pos_;
            JsonNode val;
            if (!parseValue(val, depth)) return false;
            out.objVal[std::move(key)] = std::move(val);
            skipWs();
            if (pos_ < src_.size() && src_[pos_] == ',') {
                ++pos_;
                continue;
            }
            if (pos_ < src_.size() && src_[pos_] == '}') {
                ++pos_;
                return true;
            }
            return false;
        }
        return false;
    }
};

std::string jsonEscape(std::string_view input) {
    std::string out;
    out.reserve(input.size() + 2);
    out.push_back('"');
    for (unsigned char c : input) {
        switch (c) {
            case '"': out += "\\\""; break;
            case '\\': out += "\\\\"; break;
            case '\b': out += "\\b"; break;
            case '\f': out += "\\f"; break;
            case '\n': out += "\\n"; break;
            case '\r': out += "\\r"; break;
            case '\t': out += "\\t"; break;
            default:
                if (c < 0x20) {
                    char buf[8]{};
                    std::snprintf(buf, sizeof(buf), "\\u%04x", c);
                    out += buf;
                } else {
                    out.push_back(static_cast<char>(c));
                }
        }
    }
    out.push_back('"');
    return out;
}

std::string serializeJson(const JsonNode& node) {
    switch (node.type) {
        case JsonNode::Type::Null: return "null";
        case JsonNode::Type::Bool: return node.boolVal ? "true" : "false";
        case JsonNode::Type::Number: {
            std::ostringstream oss;
            oss << node.numVal;
            return oss.str();
        }
        case JsonNode::Type::String: return jsonEscape(node.strVal);
        case JsonNode::Type::Array: {
            std::string out = "[";
            for (size_t i = 0; i < node.arrVal.size(); ++i) {
                if (i > 0) out.push_back(',');
                out += serializeJson(node.arrVal[i]);
            }
            out.push_back(']');
            return out;
        }
        case JsonNode::Type::Object: {
            std::string out = "{";
            bool first = true;
            for (const auto& [k, v] : node.objVal) {
                if (!first) out.push_back(',');
                first = false;
                out += jsonEscape(k);
                out.push_back(':');
                out += serializeJson(v);
            }
            out.push_back('}');
            return out;
        }
    }
    return "null";
}

#ifdef _WIN32

// Custom lightweight COM RAII wrapper — avoids <wrl/client.h> / <roapi.h> / <shlobj.h>
// which collide with Cpp/island-core/src/activation.h under PRIVATE src includes.
template <typename T>
class ComPtr {
public:
    ComPtr() = default;
    ~ComPtr() { reset(); }

    ComPtr(const ComPtr&) = delete;
    ComPtr& operator=(const ComPtr&) = delete;

    ComPtr(ComPtr&& other) noexcept : ptr_(other.ptr_) { other.ptr_ = nullptr; }
    ComPtr& operator=(ComPtr&& other) noexcept {
        if (this != &other) {
            reset();
            ptr_ = other.ptr_;
            other.ptr_ = nullptr;
        }
        return *this;
    }

    T* get() const noexcept { return ptr_; }
    T** put() noexcept {
        reset();
        return &ptr_;
    }
    T* operator->() const noexcept { return ptr_; }
    explicit operator bool() const noexcept { return ptr_ != nullptr; }

    void reset() noexcept {
        if (ptr_) {
            ptr_->Release();
            ptr_ = nullptr;
        }
    }

private:
    T* ptr_ = nullptr;
};

class ScopedCoInit {
public:
    explicit ScopedCoInit(DWORD coinit = COINIT_MULTITHREADED) noexcept {
        hr_ = CoInitializeEx(nullptr, coinit);
        initialized_ = (hr_ == S_OK || hr_ == S_FALSE);
    }
    ~ScopedCoInit() noexcept {
        if (initialized_) {
            CoUninitialize();
        }
    }
    ScopedCoInit(const ScopedCoInit&) = delete;
    ScopedCoInit& operator=(const ScopedCoInit&) = delete;

    bool ok() const noexcept { return initialized_ || hr_ == RPC_E_CHANGED_MODE; }
    HRESULT hr() const noexcept { return hr_; }

private:
    HRESULT hr_ = E_FAIL;
    bool initialized_ = false;
};

class ScopedBstr {
public:
    ScopedBstr() = default;
    ~ScopedBstr() noexcept { reset(); }
    ScopedBstr(const ScopedBstr&) = delete;
    ScopedBstr& operator=(const ScopedBstr&) = delete;

    BSTR* put() noexcept {
        reset();
        return &value_;
    }
    BSTR get() const noexcept { return value_; }
    std::wstring_view view() const noexcept {
        if (!value_) return {};
        return std::wstring_view(value_, SysStringLen(value_));
    }
    void reset() noexcept {
        if (value_) {
            SysFreeString(value_);
            value_ = nullptr;
        }
    }

private:
    BSTR value_ = nullptr;
};

struct WindowSearchCtx {
    ImPlatform platform = ImPlatform::Unknown;
    std::wstring appIdLower;
    HWND found = nullptr;
};

BOOL CALLBACK findImWindowProc(HWND hwnd, LPARAM lp) {
    auto* ctx = reinterpret_cast<WindowSearchCtx*>(lp);
    if (!IsWindowVisible(hwnd)) return TRUE;
    DWORD pid = 0;
    GetWindowThreadProcessId(hwnd, &pid);
    if (!pid || pid == GetCurrentProcessId()) return TRUE;

    HANDLE proc = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid);
    if (!proc) return TRUE;
    wchar_t path[1024]{};
    DWORD len = ARRAYSIZE(path);
    bool ok = QueryFullProcessImageNameW(proc, 0, path, &len) != FALSE;
    CloseHandle(proc);
    if (!ok || len == 0) return TRUE;

    std::wstring_view fullPath(path, len);
    ImPlatform detected = identifyPlatform(fullPath);
    if (ctx->platform != ImPlatform::Unknown && detected == ctx->platform) {
        ctx->found = hwnd;
        return FALSE;
    }
    if (!ctx->appIdLower.empty()) {
        std::wstring fileLower = extractFilenameLower(fullPath);
        if (fileLower == ctx->appIdLower || fileLower.find(ctx->appIdLower) != std::wstring::npos) {
            ctx->found = hwnd;
            return FALSE;
        }
    }
    return TRUE;
}

// 线程级 UIA COM 会话缓存：在 UiaWorker 线程生命周期内复用 IUIAutomation / IUIAutomation2，
// 作用域严格嵌套在 ScopedCoInit 之内，线程退出时先释放全部 COM 接口再 CoUninitialize()。
struct ThreadUiaSession {
    ComPtr<IUIAutomation> automation;
    ComPtr<IUIAutomation2> automation2;
    int lastBudgetMs = -1;

    IUIAutomation* acquire(int budgetMs, HRESULT* hrOut = nullptr) {
        if (!automation) {
            HRESULT hr = E_FAIL;
            ComPtr<IUIAutomation2> a2;
            hr = CoCreateInstance(
                __uuidof(CUIAutomation8),
                nullptr,
                CLSCTX_INPROC_SERVER,
                __uuidof(IUIAutomation2),
                reinterpret_cast<void**>(a2.put()));
            if (SUCCEEDED(hr) && a2) {
                ComPtr<IUIAutomation> a1;
                hr = a2->QueryInterface(
                    __uuidof(IUIAutomation),
                    reinterpret_cast<void**>(a1.put()));
                if (SUCCEEDED(hr) && a1) {
                    automation2 = std::move(a2);
                    automation = std::move(a1);
                }
            }
            if (!automation) {
                hr = CoCreateInstance(
                    __uuidof(CUIAutomation),
                    nullptr,
                    CLSCTX_INPROC_SERVER,
                    __uuidof(IUIAutomation),
                    reinterpret_cast<void**>(automation.put()));
            }
            if (hrOut) *hrOut = hr;
            lastBudgetMs = -1;
            if (!automation) {
                return nullptr;
            }
        } else if (hrOut) {
            *hrOut = S_OK;
        }
        if (automation2 && lastBudgetMs != budgetMs) {
            automation2->put_ConnectionTimeout(static_cast<DWORD>(budgetMs));
            automation2->put_TransactionTimeout(static_cast<DWORD>(budgetMs));
            lastBudgetMs = budgetMs;
        }
        return automation.get();
    }

    void reset() noexcept {
        automation.reset();
        automation2.reset();
        lastBudgetMs = -1;
    }
};

thread_local ThreadUiaSession* gThreadUiaSession = nullptr;

class ScopedThreadUiaSession {
public:
    ScopedThreadUiaSession() noexcept : prev_(gThreadUiaSession) {
        gThreadUiaSession = &session_;
    }
    ~ScopedThreadUiaSession() noexcept {
        gThreadUiaSession = prev_;
        session_.reset();
    }
    ScopedThreadUiaSession(const ScopedThreadUiaSession&) = delete;
    ScopedThreadUiaSession& operator=(const ScopedThreadUiaSession&) = delete;

private:
    ThreadUiaSession session_;
    ThreadUiaSession* prev_ = nullptr;
};

#endif // _WIN32

} // namespace

bool ImConfig::isPlatformEnabled(ImPlatform platform) const noexcept {
    if (!enabled) return false;
    switch (platform) {
        case ImPlatform::WeChat: return wechat;
        case ImPlatform::QQ: return qq;
        case ImPlatform::Discord: return discord;
        case ImPlatform::Telegram: return telegram;
        case ImPlatform::DingTalk: return dingtalk;
        case ImPlatform::Feishu: return feishu;
        case ImPlatform::WeCom: return wecom;
        case ImPlatform::Unknown: return false;
    }
    return false;
}

void ImConfig::setPlatformEnabled(ImPlatform platform, bool value) noexcept {
    switch (platform) {
        case ImPlatform::WeChat: wechat = value; break;
        case ImPlatform::QQ: qq = value; break;
        case ImPlatform::Discord: discord = value; break;
        case ImPlatform::Telegram: telegram = value; break;
        case ImPlatform::DingTalk: dingtalk = value; break;
        case ImPlatform::Feishu: feishu = value; break;
        case ImPlatform::WeCom: wecom = value; break;
        case ImPlatform::Unknown: break;
    }
}

bool ImConfig::needsActiveWindowPolling() const noexcept {
    // 仅微信使用后台 UIA 主动会话轮询；QQ/Telegram/Discord 走系统 Toast，钉钉/飞书/企微走任务栏闪烁。
    return enabled && uiaReadBody && wechat;
}

void ImConfig::normalize() noexcept {
    dedupeWindowSeconds = std::clamp(dedupeWindowSeconds, 1, 120);
    uiaTimeoutMs = std::clamp(uiaTimeoutMs, 50, 2000);
    uiaThrottleMs = std::clamp(uiaThrottleMs, 200, 10000);
    maxConversations = std::clamp(maxConversations, 4, 64);
}

ImPlatform identifyPlatform(std::wstring_view exeOrAppId, std::wstring_view displayName) {
    const std::wstring file = extractFilenameLower(exeOrAppId);
    const std::wstring idLower = toLowerCopy(exeOrAppId);
    const std::wstring nameLower = toLowerCopy(displayName);

    // Check WeCom before WeChat because "企业微信" contains "微信"
    if (file == L"wxwork.exe" || containsCI(idLower, L"wxwork") || containsCI(idLower, L"wecom") ||
        containsCI(nameLower, L"企业微信") || containsCI(nameLower, L"wecom")) {
        return ImPlatform::WeCom;
    }
    if (file == L"wechat.exe" || file == L"weixin.exe" || containsCI(idLower, L"wechat") ||
        containsCI(idLower, L"weixin") || containsCI(nameLower, L"微信") || containsCI(nameLower, L"wechat")) {
        return ImPlatform::WeChat;
    }
    if (file == L"qq.exe" || file == L"qqnt.exe" || file == L"tim.exe" ||
        idLower == L"qq" || idLower == L"qqnt" || containsCI(idLower, L"tencent.qq") ||
        containsCI(idLower, L"qqnt") || nameLower == L"qq" || nameLower == L"qqnt" ||
        containsCI(nameLower, L"腾讯qq")) {
        return ImPlatform::QQ;
    }
    if (file == L"discord.exe" || file == L"discordptb.exe" || file == L"discordcanary.exe" ||
        containsCI(idLower, L"discord") || containsCI(nameLower, L"discord")) {
        return ImPlatform::Discord;
    }
    if (file == L"telegram.exe" || file == L"ayugram.exe" || file == L"kotatogram.exe" ||
        containsCI(idLower, L"telegram") || containsCI(idLower, L"unigram") ||
        containsCI(nameLower, L"telegram")) {
        return ImPlatform::Telegram;
    }
    if (file == L"dingtalk.exe" || containsCI(idLower, L"dingtalk") ||
        containsCI(nameLower, L"钉钉") || containsCI(nameLower, L"dingtalk")) {
        return ImPlatform::DingTalk;
    }
    if (file == L"feishu.exe" || file == L"lark.exe" || containsCI(idLower, L"feishu") ||
        containsCI(idLower, L"lark") || containsCI(nameLower, L"飞书") || containsCI(nameLower, L"lark")) {
        return ImPlatform::Feishu;
    }
    return ImPlatform::Unknown;
}

std::wstring_view platformKey(ImPlatform platform) noexcept {
    switch (platform) {
        case ImPlatform::WeChat: return L"wechat";
        case ImPlatform::QQ: return L"qq";
        case ImPlatform::Discord: return L"discord";
        case ImPlatform::Telegram: return L"telegram";
        case ImPlatform::DingTalk: return L"dingtalk";
        case ImPlatform::Feishu: return L"feishu";
        case ImPlatform::WeCom: return L"wecom";
        case ImPlatform::Unknown: return L"unknown";
    }
    return L"unknown";
}

std::wstring_view platformDisplayName(ImPlatform platform) noexcept {
    switch (platform) {
        case ImPlatform::WeChat: return L"微信";
        case ImPlatform::QQ: return L"QQ";
        case ImPlatform::Discord: return L"Discord";
        case ImPlatform::Telegram: return L"Telegram";
        case ImPlatform::DingTalk: return L"钉钉";
        case ImPlatform::Feishu: return L"飞书";
        case ImPlatform::WeCom: return L"企业微信";
        case ImPlatform::Unknown: return L"未知";
    }
    return L"未知";
}

std::wstring_view platformLegacySettingKey(ImPlatform platform) noexcept {
    switch (platform) {
        case ImPlatform::WeChat: return L"WeChatMessageHintsEnabled";
        case ImPlatform::WeCom: return L"WeComMessageHintsEnabled";
        case ImPlatform::Feishu: return L"FeishuMessageHintsEnabled";
        case ImPlatform::DingTalk: return L"DingTalkMessageHintsEnabled";
        case ImPlatform::QQ:
        case ImPlatform::Discord:
        case ImPlatform::Telegram:
        case ImPlatform::Unknown:
            return L"";
    }
    return L"";
}

ImPlatform parsePlatformKey(std::wstring_view key) noexcept {
    std::wstring lower = toLowerCopy(key);
    if (lower == L"wechat" || lower == L"weixin") return ImPlatform::WeChat;
    if (lower == L"qq" || lower == L"qqnt") return ImPlatform::QQ;
    if (lower == L"discord") return ImPlatform::Discord;
    if (lower == L"telegram") return ImPlatform::Telegram;
    if (lower == L"dingtalk") return ImPlatform::DingTalk;
    if (lower == L"feishu" || lower == L"lark") return ImPlatform::Feishu;
    if (lower == L"wecom" || lower == L"wxwork") return ImPlatform::WeCom;
    return ImPlatform::Unknown;
}

bool platformUsesTaskbarFlash(ImPlatform platform) noexcept {
    switch (platform) {
        case ImPlatform::WeChat:
        case ImPlatform::DingTalk:
        case ImPlatform::Feishu:
        case ImPlatform::WeCom:
            return true;
        case ImPlatform::QQ:
        case ImPlatform::Telegram:
        case ImPlatform::Discord:
        case ImPlatform::Unknown:
        default:
            return false;
    }
}

bool isFlashMainFrameWindow(ImPlatform platform, std::wstring_view className, uint32_t style, uint32_t exStyle, bool hasOwner) noexcept {
    constexpr uint32_t kWsChild = 0x40000000u;
    constexpr uint32_t kWsCaption = 0x00C00000u;
    constexpr uint32_t kWsSysMenu = 0x00080000u;
    constexpr uint32_t kWsThickFrame = 0x00040000u;
    constexpr uint32_t kWsMinimizeBox = 0x00020000u;
    constexpr uint32_t kWsExToolWindow = 0x00000080u;
    constexpr uint32_t kWsExNoActivate = 0x08000000u;

    if (hasOwner || (style & kWsChild) != 0 || (exStyle & (kWsExToolWindow | kWsExNoActivate)) != 0) {
        return false;
    }
    const uint32_t frameMask = kWsSysMenu | kWsMinimizeBox;
    const uint32_t resizableMask = kWsCaption | kWsThickFrame | kWsMinimizeBox;
    const bool isQtOrChrome = className.starts_with(L"Qt") || className == L"Chrome_WidgetWin_1";
    const bool framed = ((style & frameMask) == frameMask) ||
                        (isQtOrChrome && ((style & resizableMask) == resizableMask));

    switch (platform) {
        case ImPlatform::WeCom:
            return className == L"WeWorkWindow";
        case ImPlatform::Feishu:
            return className == L"Chrome_WidgetWin_1" && framed;
        case ImPlatform::DingTalk:
            return (className == L"StandardFrame_DingTalk" ||
                    (className.starts_with(L"Qt") && className.ends_with(L"QWindowIcon"))) && framed;
        case ImPlatform::WeChat:
            return (className == L"WeChatMainWndForPC" ||
                    (className.starts_with(L"Qt") && className.ends_with(L"QWindowIcon"))) && framed;
        default:
            return false;
    }
}

std::wstring_view uiaStatusKey(UiaStatus status) noexcept {
    switch (status) {
        case UiaStatus::Ok: return L"ok";
        case UiaStatus::Disabled: return L"uia_disabled";
        case UiaStatus::Unavailable: return L"uia_unavailable";
        case UiaStatus::Timeout: return L"uia_timeout";
        case UiaStatus::Empty: return L"uia_empty";
        case UiaStatus::AccessDenied: return L"uia_access_denied";
        case UiaStatus::WindowMinimized: return L"uia_window_minimized";
        case UiaStatus::Throttled: return L"uia_throttled";
        case UiaStatus::InvalidPayload: return L"uia_invalid";
    }
    return L"uia_unavailable";
}

std::wstring_view uiaStatusDefaultReason(UiaStatus status) noexcept {
    switch (status) {
        case UiaStatus::Ok: return L"已通过 UIA 读取实时消息正文";
        case UiaStatus::Disabled: return L"UIA 正文读取已关闭";
        case UiaStatus::Unavailable: return L"UIA 接口或目标窗口不可用";
        case UiaStatus::Timeout: return L"UIA 控件树探测超时";
        case UiaStatus::Empty: return L"UIA 控件树未返回可读正文";
        case UiaStatus::AccessDenied: return L"跨权限拒绝访问目标窗口 UIA";
        case UiaStatus::WindowMinimized: return L"目标窗口已最小化或隐藏";
        case UiaStatus::Throttled: return L"UIA 探测节流保护中";
        case UiaStatus::InvalidPayload: return L"UIA 返回内容无效";
    }
    return L"UIA 不可用";
}

std::wstring_view bodySourceKey(BodySource source) noexcept {
    switch (source) {
        case BodySource::None: return L"none";
        case BodySource::Toast: return L"toast";
        case BodySource::Uia: return L"uia";
    }
    return L"none";
}

std::wstring sanitizeText(std::wstring_view input, size_t maxCodePoints) {
    if (input.empty() || maxCodePoints == 0) return {};
    std::wstring cleaned;
    cleaned.reserve(std::min(input.size(), maxCodePoints));
    bool prevSpace = false;
    size_t count = 0;

    for (size_t i = 0; i < input.size(); ++i) {
        wchar_t ch = input[i];
        // Normalize newlines/tabs to single spaces; drop other control characters
        if (ch == L'\r' || ch == L'\n' || ch == L'\t') {
            if (!cleaned.empty() && !prevSpace) {
                if (count >= maxCodePoints) break;
                cleaned.push_back(L' ');
                ++count;
                prevSpace = true;
            }
            continue;
        }
        if (static_cast<unsigned int>(ch) < 0x20u || ch == 0x7F) {
            continue;
        }
        if (ch == L' ') {
            if (cleaned.empty() || prevSpace) continue;
            if (count >= maxCodePoints) break;
            cleaned.push_back(L' ');
            ++count;
            prevSpace = true;
            continue;
        }
        // Handle UTF-16 surrogate pairs on Windows without splitting them
        if constexpr (sizeof(wchar_t) == 2) {
            if (ch >= 0xD800 && ch <= 0xDBFF) {
                if (i + 1 < input.size() && input[i + 1] >= 0xDC00 && input[i + 1] <= 0xDFFF) {
                    if (count >= maxCodePoints) break;
                    cleaned.push_back(ch);
                    cleaned.push_back(input[++i]);
                    ++count;
                    prevSpace = false;
                }
                continue;
            }
            if (ch >= 0xDC00 && ch <= 0xDFFF) {
                continue;
            }
        }
        if (count >= maxCodePoints) break;
        cleaned.push_back(ch);
        ++count;
        prevSpace = false;
    }

    while (!cleaned.empty() && cleaned.back() == L' ') {
        cleaned.pop_back();
    }
    return cleaned;
}

std::wstring extractSenderFromMetadata(ImPlatform platform, std::wstring_view explicitSender,
                                       std::wstring_view windowTitle, std::wstring_view toastTitle) {
    auto cleanedExplicit = sanitizeText(explicitSender, 80);
    if (!cleanedExplicit.empty()) {
        return cleanedExplicit;
    }

    auto stripUnreadPrefix = [](std::wstring s) {
        // Strip leading "(3)" or "[3条]" style unread prefixes
        if (!s.empty() && (s.front() == L'(' || s.front() == L'[')) {
            wchar_t close = (s.front() == L'(') ? L')' : L']';
            auto idx = s.find(close);
            if (idx != std::wstring::npos && idx < 12) {
                s = trimSpaces(std::wstring_view(s).substr(idx + 1));
            }
        }
        return s;
    };

    auto parseCandidate = [&](std::wstring_view raw) -> std::wstring {
        std::wstring s = sanitizeText(raw, 120);
        if (s.empty()) return {};
        s = stripUnreadPrefix(std::move(s));

        // Strip trailing " - Platform" suffix (e.g. "#general - Discord", "张三 - 飞书")
        auto dash = s.rfind(L" - ");
        if (dash != std::wstring::npos && dash > 0) {
            std::wstring suffix = s.substr(dash + 3);
            if (identifyPlatform(suffix, suffix) == platform) {
                s = trimSpaces(std::wstring_view(s).substr(0, dash));
            }
        }
        // Strip leading "Platform - " prefix (e.g. "飞书 - 产品群")
        auto leadDash = s.find(L" - ");
        if (leadDash != std::wstring::npos && leadDash + 3 < s.size()) {
            std::wstring prefix = s.substr(0, leadDash);
            if (identifyPlatform(prefix, prefix) == platform) {
                s = trimSpaces(std::wstring_view(s).substr(leadDash + 3));
            }
        }
        // If "Sender: preview" or "Sender：preview" format, take left side
        auto colon = s.find_first_of(L":：");
        if (colon != std::wstring::npos && colon > 0 && colon < 48) {
            s = trimSpaces(std::wstring_view(s).substr(0, colon));
        }

        s = sanitizeText(s, 80);
        if (s.empty() || toLowerCopy(s) == toLowerCopy(platformDisplayName(platform)) ||
            toLowerCopy(s) == toLowerCopy(platformKey(platform))) {
            return {};
        }
        return s;
    };

    if (auto fromToast = parseCandidate(toastTitle); !fromToast.empty()) {
        return fromToast;
    }
    if (auto fromWindow = parseCandidate(windowTitle); !fromWindow.empty()) {
        return fromWindow;
    }
    return std::wstring(platformDisplayName(platform));
}

namespace {

std::mutex gWeChatBaselineMu;
wechat4::WeChatBaselineCache gWeChatBaselineCache;

int64_t steadyNowMs() {
    return std::chrono::duration_cast<std::chrono::milliseconds>(
               std::chrono::steady_clock::now().time_since_epoch())
        .count();
}

} // namespace

void pruneWeChatBaselineCache(int64_t nowMs) {
    std::lock_guard<std::mutex> lock(gWeChatBaselineMu);
    gWeChatBaselineCache.pruneExpired(nowMs > 0 ? nowMs : steadyNowMs());
}

void clearWeChatBaselineCache() {
    std::lock_guard<std::mutex> lock(gWeChatBaselineMu);
    gWeChatBaselineCache.clear();
}

UiaProbeResult evaluateWeChatUiaProbe(
    const UiaProbeRequest& request,
    wechat4::WeChatBaselineCache& baselineCache,
    std::mutex& baselineMu,
    const std::function<wechat4::WeChatSessionSnapshot(uintptr_t, int)>& captureSnapshot,
    const std::function<int64_t()>& clockMs,
    const std::function<void(int)>& sleepMs,
    int64_t baselineTtlMs) {
    UiaProbeResult result;
    const int64_t startMs = clockMs ? clockMs() : steadyNowMs();
    const int budgetMs = std::clamp(std::max(request.timeoutMs, 1500), 150, 2000);
    const bool isBackgroundPoll = request.conversationId.starts_with(L"poll:");

    if (isBackgroundPoll) {
        auto snap = captureSnapshot ? captureSnapshot(request.windowHandle, 0) : wechat4::WeChatSessionSnapshot{};
        if (snap.available) {
            const int64_t nowMs = clockMs ? clockMs() : steadyNowMs();
            {
                std::lock_guard<std::mutex> vlock(baselineMu);
                baselineCache.seed(request.windowHandle, snap, nowMs);
            }
            result.hasSessionSnapshot = true;
            for (const auto& s : snap.sessions) {
                if (!s.eligible) continue;
                UiaProbeResult::ObservedSessionState obs;
                obs.sessionKey = sanitizeText(s.key, 160);
                obs.sender = sanitizeText(s.title, 80);
                obs.body = sanitizeText(s.mention ? (L"[有人@我] " + s.body) : s.body, 240);
                obs.unreadCount = s.unread;
                if (obs.body.empty()) continue;
                result.observedSessions.push_back(std::move(obs));
            }
            if (!result.observedSessions.empty()) {
                const auto& first = result.observedSessions.front();
                result.status = UiaStatus::Ok;
                result.sender = first.sender;
                result.body = first.body;
                result.sessionKey = first.sessionKey;
                result.unreadCount = first.unreadCount;
                result.reason = L"已通过微信 4.x Qt 无障碍树读取实时正文";
                result.hasVerifiedBody = true;
                return result;
            }
            result.status = UiaStatus::Empty;
            result.reason = std::wstring(uiaStatusDefaultReason(UiaStatus::Empty));
            return result;
        }
        result.status = UiaStatus::Unavailable;
        result.reason = std::wstring(uiaStatusDefaultReason(UiaStatus::Unavailable));
        return result;
    }

    wechat4::FlashCrossValidator validator(4, 80);
    {
        std::lock_guard<std::mutex> vlock(baselineMu);
        if (auto cached = baselineCache.getValid(request.windowHandle, startMs, baselineTtlMs)) {
            validator.seedBaseline(std::move(*cached));
        }
    }

    const auto eval = validator.validateFlash(
        [&](int attempt) -> wechat4::WeChatSessionSnapshot {
            const int64_t nowMs = clockMs ? clockMs() : steadyNowMs();
            if (nowMs - startMs >= budgetMs) {
                return {};
            }
            return captureSnapshot ? captureSnapshot(request.windowHandle, attempt)
                                   : wechat4::WeChatSessionSnapshot{};
        },
        [&](int delayMs) {
            const int64_t nowMs = clockMs ? clockMs() : steadyNowMs();
            const int remain = budgetMs - static_cast<int>(nowMs - startMs);
            if (remain > 0 && sleepMs) {
                sleepMs(std::min(delayMs, remain));
            }
        });

    if (validator.baseline().has_value()) {
        const int64_t nowMs = clockMs ? clockMs() : steadyNowMs();
        std::lock_guard<std::mutex> vlock(baselineMu);
        baselineCache.seed(request.windowHandle, *validator.baseline(), nowMs);
    }

    if (eval.verdict == wechat4::FlashVerdict::NotifyWithUia && eval.matchedSession.has_value()) {
        result.status = UiaStatus::Ok;
        result.sender = sanitizeText(eval.matchedSession->title, 80);
        result.body = sanitizeText(
            eval.matchedSession->mention ? (L"[有人@我] " + eval.matchedSession->body) : eval.matchedSession->body,
            240);
        result.sessionKey = eval.matchedSession->key;
        result.unreadCount = eval.matchedSession->unread;
        result.reason = L"已通过微信 4.x UIA 交叉验证读取实时正文";
        result.hasVerifiedBody = true;
        return result;
    }
    if (eval.verdict == wechat4::FlashVerdict::SuppressNoise) {
        result.status = UiaStatus::Empty;
        result.suppressed = true;
        result.hasVerifiedBody = false;
        result.reason = eval.reason;
        return result;
    }
    const int64_t endMs = clockMs ? clockMs() : steadyNowMs();
    result.status = (endMs - startMs >= budgetMs) ? UiaStatus::Timeout : UiaStatus::Unavailable;
    result.reason = eval.reason.empty() ? std::wstring(uiaStatusDefaultReason(result.status)) : eval.reason;
    result.hasVerifiedBody = false;
    return result;
}

UiaProbeResult defaultWindowsUiaProbe(const UiaProbeRequest& request) {
    UiaProbeResult result;
#ifndef _WIN32
    (void)request;
    result.status = UiaStatus::Unavailable;
    result.reason = std::wstring(uiaStatusDefaultReason(UiaStatus::Unavailable));
    result.hasVerifiedBody = false;
    return result;
#else
    if (request.windowHandle == 0) {
        result.status = UiaStatus::Unavailable;
        result.reason = std::wstring(uiaStatusDefaultReason(UiaStatus::Unavailable));
        return result;
    }
    HWND hwnd = reinterpret_cast<HWND>(request.windowHandle);
    if (!IsWindow(hwnd)) {
        result.status = UiaStatus::Unavailable;
        result.reason = L"目标窗口句柄已失效";
        return result;
    }
    // 微信 4.x（Weixin.exe）最小化到任务栏时仍可通过 Qt UIA 树读取 session_list，仅在彻底隐藏且非微信时跳过
    if (request.platform != ImPlatform::WeChat && (IsIconic(hwnd) || !IsWindowVisible(hwnd))) {
        result.status = UiaStatus::WindowMinimized;
        result.reason = std::wstring(uiaStatusDefaultReason(UiaStatus::WindowMinimized));
        return result;
    }
    if (IsHungAppWindow(hwnd)) {
        result.status = UiaStatus::Timeout;
        result.reason = L"目标窗口未响应，已跳过 UIA 读取";
        return result;
    }

    const auto start = std::chrono::steady_clock::now();
    const int budgetMs = (request.platform == ImPlatform::WeChat)
        ? std::clamp(std::max(request.timeoutMs, 1500), 150, 2000)
        : std::clamp(request.timeoutMs, 50, 2000);

    ThreadUiaSession localSession;
    ThreadUiaSession* session = gThreadUiaSession ? gThreadUiaSession : &localSession;
    HRESULT hr = E_FAIL;
    IUIAutomation* automation = session->acquire(budgetMs, &hr);
    if (!automation) {
        result.status = (hr == E_ACCESSDENIED) ? UiaStatus::AccessDenied : UiaStatus::Unavailable;
        result.reason = std::wstring(uiaStatusDefaultReason(result.status));
        return result;
    }

    // 微信 4.x 专属高精度路径：
    // 自动激活 Qt 无障碍树（停止/退出自动恢复 0）+ CacheRequest 批量采样会话快照 + 智能过滤免打扰/折叠聊天/公众号 + 闪烁交叉验证
    if (request.platform == ImPlatform::WeChat) {
        return evaluateWeChatUiaProbe(
            request,
            gWeChatBaselineCache,
            gWeChatBaselineMu,
            [&](uintptr_t, int) -> wechat4::WeChatSessionSnapshot {
                return wechat4::captureWeChat4SessionSnapshot(automation, hwnd);
            },
            steadyNowMs,
            [](int delayMs) {
                if (delayMs > 0) {
                    std::this_thread::sleep_for(std::chrono::milliseconds(delayMs));
                }
            });
    }

    ComPtr<IUIAutomationElement> root;
    hr = automation->ElementFromHandle(hwnd, root.put());
    if (FAILED(hr) || !root) {
        if (hr == RPC_E_DISCONNECTED || hr == CO_E_OBJNOTCONNECTED) {
            session->reset();
        }
        result.status = (hr == E_ACCESSDENIED) ? UiaStatus::AccessDenied : UiaStatus::Unavailable;
        result.reason = std::wstring(uiaStatusDefaultReason(result.status));
        return result;
    }

    auto elapsedMs = [&]() {
        return static_cast<int>(std::chrono::duration_cast<std::chrono::milliseconds>(
            std::chrono::steady_clock::now() - start).count());
    };
    if (elapsedMs() >= budgetMs) {
        result.status = UiaStatus::Timeout;
        result.reason = std::wstring(uiaStatusDefaultReason(UiaStatus::Timeout));
        return result;
    }

    const std::wstring platformNameLower = toLowerCopy(platformDisplayName(request.platform));
    const std::wstring winTitleLower = toLowerCopy(sanitizeText(request.windowTitle, 120));
    auto isUiChromeNoise = [&](std::wstring_view raw) -> bool {
        if (raw.size() < 2) return true;
        if (isUnreadNoiseText(raw)) return true;
        std::wstring low = toLowerCopy(raw);
        if (low == platformNameLower || (!winTitleLower.empty() && low == winTitleLower)) return true;
        // 过滤时间戳（HH:MM / MM/DD / YYYY/MM/DD）
        bool allTimeChars = true;
        int digitCount = 0;
        for (wchar_t ch : raw) {
            if (ch >= L'0' && ch <= L'9') { ++digitCount; continue; }
            if (ch == L':' || ch == L'/' || ch == L'-' || ch == L' ') continue;
            allTimeChars = false;
            break;
        }
        if (allTimeChars && digitCount > 0 && raw.size() <= 16) return true;
        static constexpr std::wstring_view kExactNoise[] = {
            L"搜索", L"发送", L"发送(s)", L"输入", L"聊天", L"通讯录", L"收藏", L"朋友圈",
            L"表情", L"截图", L"聊天记录", L"语音聊天", L"视频通话", L"发送文件", L"最小化",
            L"最大化", L"关闭", L"置顶", L"消息免打扰", L"折叠置顶聊天", L"更多", L"工作台",
            L"云文档", L"日历", L"任务", L"邮箱", L"消息", L"刚刚", L"昨天", L"前天",
            L"星期一", L"星期二", L"星期三", L"星期四", L"星期五", L"星期六", L"星期日",
            L"search", L"send", L"chat", L"contacts", L"minimize", L"maximize", L"close",
        };
        for (auto n : kExactNoise) {
            if (low == n) return true;
        }
        if (low.starts_with(L"输入") || low.starts_with(L"发送给") || low.starts_with(L"搜索 ") ||
            low.find(L"全员禁言") != std::wstring::npos ||
            low.find(L"仅群主") != std::wstring::npos ||
            low.find(L"免打扰") != std::wstring::npos ||
            low.find(L"已静音") != std::wstring::npos) return true;
        return false;
    };

    auto hasUnreadMarker = [](std::wstring_view s) -> bool {
        return s.find(L"条新消息") != std::wstring_view::npos ||
               s.find(L"条未读") != std::wstring_view::npos ||
               s.find(L"未读") != std::wstring_view::npos ||
               s.find(L"new message") != std::wstring_view::npos ||
               s.find(L"unread") != std::wstring_view::npos;
    };

    auto isPureUnreadBadge = [](std::wstring_view s) -> bool {
        if (s.empty() || s.size() > 4) return false;
        size_t digits = 0;
        for (size_t i = 0; i < s.size(); ++i) {
            wchar_t ch = s[i];
            if (ch >= L'0' && ch <= L'9') ++digits;
            else if (ch == L'+' && i + 1 == s.size()) continue;
            else return false;
        }
        return digits > 0;
    };

    // 竞品策略 A（对照 wxauto / 飞书钉钉 Electron ListItem 监听）：
    // 优先扫描 ListControl 中的 ListItem，精准识别左侧会话列表带未读标记的项（发信人 + 最新消息预览）
    std::wstring bestSender;
    std::wstring bestBody;
    {
        VARIANT varListType{};
        varListType.vt = VT_I4;
        varListType.lVal = UIA_ListControlTypeId;
        ComPtr<IUIAutomationCondition> listCond;
        VARIANT varItemType{};
        varItemType.vt = VT_I4;
        varItemType.lVal = UIA_ListItemControlTypeId;
        ComPtr<IUIAutomationCondition> itemCond;
        VARIANT varTextType{};
        varTextType.vt = VT_I4;
        varTextType.lVal = UIA_TextControlTypeId;
        ComPtr<IUIAutomationCondition> textCond;
        ComPtr<IUIAutomationCacheRequest> nameCache;

        if (SUCCEEDED(automation->CreatePropertyCondition(UIA_ControlTypePropertyId, varListType, listCond.put())) &&
            SUCCEEDED(automation->CreatePropertyCondition(UIA_ControlTypePropertyId, varItemType, itemCond.put())) &&
            SUCCEEDED(automation->CreatePropertyCondition(UIA_ControlTypePropertyId, varTextType, textCond.put())) &&
            SUCCEEDED(automation->CreateCacheRequest(nameCache.put())) &&
            listCond && itemCond && textCond && nameCache) {
            nameCache->AddProperty(UIA_NamePropertyId);
            ComPtr<IUIAutomationElementArray> lists;
            if (SUCCEEDED(root->FindAllBuildCache(TreeScope_Descendants, listCond.get(), nameCache.get(), lists.put())) && lists) {
                int listCount = 0;
                lists->get_Length(&listCount);
                const int maxLists = std::min(listCount, 8);
                std::wstring fallbackMsgBody;

                for (int li = 0; li < maxLists && bestBody.empty(); ++li) {
                    if (elapsedMs() >= budgetMs) break;
                    ComPtr<IUIAutomationElement> listEl;
                    if (FAILED(lists->GetElement(li, listEl.put())) || !listEl) continue;

                    ScopedBstr listName;
                    listEl->get_CachedName(listName.put());
                    std::wstring listNameStr = listName.get() ? toLowerCopy(sanitizeText(listName.view(), 64)) : std::wstring{};
                    const bool isMsgList = (listNameStr.find(L"消息") != std::wstring::npos ||
                                            listNameStr.find(L"message") != std::wstring::npos ||
                                            listNameStr.find(L"chat") != std::wstring::npos);

                    ComPtr<IUIAutomationElementArray> items;
                    if (FAILED(listEl->FindAllBuildCache(TreeScope_Children, itemCond.get(), nameCache.get(), items.put())) || !items) continue;
                    int itemCount = 0;
                    items->get_Length(&itemCount);
                    if (itemCount <= 0) continue;

                    // 1) 若为会话列表：从前 20 项中查找带未读红点/未读字样的会话摘要
                    if (!isMsgList) {
                        const int scanMax = std::min(itemCount, 20);
                        for (int ii = 0; ii < scanMax && bestBody.empty(); ++ii) {
                            if (elapsedMs() >= budgetMs) break;
                            ComPtr<IUIAutomationElement> itemEl;
                            if (FAILED(items->GetElement(ii, itemEl.put())) || !itemEl) continue;

                            ScopedBstr itemName;
                            itemEl->get_CachedName(itemName.put());
                            std::wstring itemTitle = itemName.get() ? sanitizeText(itemName.view(), 240) : std::wstring{};
                            // 严格跳过已设置消息免打扰/静音的群组与联系人
                            if (itemTitle.find(L"免打扰") != std::wstring::npos ||
                                itemTitle.find(L"已静音") != std::wstring::npos ||
                                toLowerCopy(itemTitle).find(L"mute") != std::wstring::npos) {
                                continue;
                            }
                            bool unread = hasUnreadMarker(itemTitle);
                            bool muted = false;

                            // 读取该会话项内部子 Text（微信 3.9/4.0、飞书、钉钉常见结构：[联系人, 时间, 摘要, 未读数字]）
                            std::vector<std::wstring> parts;
                            ComPtr<IUIAutomationElementArray> subTexts;
                            if (SUCCEEDED(itemEl->FindAllBuildCache(TreeScope_Descendants, textCond.get(), nameCache.get(), subTexts.put())) && subTexts) {
                                int tc = 0;
                                subTexts->get_Length(&tc);
                                const int maxSub = std::min(tc, 10);
                                for (int ti = 0; ti < maxSub; ++ti) {
                                    ComPtr<IUIAutomationElement> tEl;
                                    if (FAILED(subTexts->GetElement(ti, tEl.put())) || !tEl) continue;
                                    ScopedBstr tn;
                                    if (FAILED(tEl->get_CachedName(tn.put())) || !tn.get()) continue;
                                    std::wstring ts = sanitizeText(tn.view(), 180);
                                    if (ts.empty()) continue;
                                    if (ts.find(L"免打扰") != std::wstring::npos || ts.find(L"已静音") != std::wstring::npos) {
                                        muted = true;
                                        break;
                                    }
                                    if (isPureUnreadBadge(ts) || hasUnreadMarker(ts)) {
                                        unread = true;
                                        continue;
                                    }
                                    if (!isUiChromeNoise(ts)) parts.push_back(std::move(ts));
                                }
                            }
                            if (muted || !unread) continue;

                            if (parts.size() >= 2) {
                                bestSender = sanitizeText(parts.front(), 60);
                                bestBody = sanitizeText(parts.back(), 240);
                            } else if (parts.size() == 1) {
                                bestBody = sanitizeText(parts.front(), 240);
                            } else if (!itemTitle.empty() && !isUiChromeNoise(itemTitle)) {
                                bestBody = itemTitle;
                            }
                        }
                    }

                    // 2) 策略 B：仅在明确为聊天消息列表时倒序扫描最新 8 条消息（绝不盲扫非消息区）
                    if (isMsgList && bestBody.empty() && fallbackMsgBody.empty()) {
                        const int startIdx = std::max(0, itemCount - 8);
                        for (int ii = itemCount - 1; ii >= startIdx; --ii) {
                            if (elapsedMs() >= budgetMs) break;
                            ComPtr<IUIAutomationElement> itemEl;
                            if (FAILED(items->GetElement(ii, itemEl.put())) || !itemEl) continue;
                            ScopedBstr itemName;
                            if (SUCCEEDED(itemEl->get_CachedName(itemName.put())) && itemName.get()) {
                                std::wstring txt = sanitizeText(itemName.view(), 240);
                                if (!isUiChromeNoise(txt) && !isPureUnreadBadge(txt)) {
                                    fallbackMsgBody = std::move(txt);
                                    break;
                                }
                            }
                        }
                    }
                }
                if (bestBody.empty() && !fallbackMsgBody.empty()) {
                    bestBody = std::move(fallbackMsgBody);
                }
            }
        }
    }

    if (bestBody.empty()) {
        result.status = (elapsedMs() >= budgetMs) ? UiaStatus::Timeout : UiaStatus::Empty;
        result.reason = std::wstring(uiaStatusDefaultReason(result.status));
        return result;
    }

    result.status = UiaStatus::Ok;
    result.sender = std::move(bestSender);
    result.body = std::move(bestBody);
    result.reason = std::wstring(uiaStatusDefaultReason(UiaStatus::Ok));
    result.hasVerifiedBody = true;
    return result;
#endif
}

FocusResult defaultWindowsFocusWindow(uintptr_t windowHandle, std::wstring_view appId, ImPlatform platform) {
#ifndef _WIN32
    (void)windowHandle;
    (void)appId;
    (void)platform;
    return {false, L"当前平台不支持 Windows 窗口置前"};
#else
    HWND target = reinterpret_cast<HWND>(windowHandle);
    if (target && !IsWindow(target)) {
        target = nullptr;
    }
    if (platform == ImPlatform::WeChat) {
        if (!target || !IsWindowVisible(target)) {
            WindowSearchCtx ctx{platform, toLowerCopy(appId), nullptr};
            EnumWindows(findImWindowProc, reinterpret_cast<LPARAM>(&ctx));
            if (ctx.found) {
                target = ctx.found;
            }
        }
        if (wechat4::activateWeChatWindowSafely(target)) {
            return {true, L"已安全唤起微信窗口"};
        }
        return {false, L"微信窗口隐藏或不可用，且未检测到有效 weixin:// 协议"};
    }
    if (!target) {
        WindowSearchCtx ctx{platform, toLowerCopy(appId), nullptr};
        EnumWindows(findImWindowProc, reinterpret_cast<LPARAM>(&ctx));
        target = ctx.found;
    }
    if (!target || !IsWindow(target)) {
        return {false, L"目标 IM 窗口已关闭或不可用"};
    }
    if (IsIconic(target)) {
        ShowWindow(target, SW_RESTORE);
    } else {
        ShowWindow(target, SW_SHOW);
    }
    SetForegroundWindow(target);
    return {true, L"已跳回原窗口"};
#endif
}

std::vector<ActiveImWindow> defaultActiveWindowScanner(const ImConfig& cfg) {
    std::vector<ActiveImWindow> found;
    // 零功耗闲置守卫：微信/IM 主动轮询关闭时直接返回，绝不执行 EnumWindows / OpenProcess
    if (!cfg.needsActiveWindowPolling()) {
        return found;
    }
#ifndef _WIN32
    (void)cfg;
#else
    struct ScanCtx {
        ImConfig cfg;
        std::vector<ActiveImWindow>* found = nullptr;
        uint8_t seenMask = 0;
    } ctx{cfg, &found, 0};

    EnumWindows([](HWND hwnd, LPARAM lp) -> BOOL {
        auto* c = reinterpret_cast<ScanCtx*>(lp);
        if (!IsWindowVisible(hwnd) || IsHungAppWindow(hwnd)) return TRUE;
        const bool hasOwner = GetWindow(hwnd, GW_OWNER) != nullptr;
        const uint32_t style = static_cast<uint32_t>(GetWindowLongW(hwnd, GWL_STYLE));
        const uint32_t exStyle = static_cast<uint32_t>(GetWindowLongW(hwnd, GWL_EXSTYLE));
        if (hasOwner || (exStyle & (WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE)) != 0) return TRUE;
        const bool minimized = IsIconic(hwnd) != FALSE;
        DWORD pid = 0;
        GetWindowThreadProcessId(hwnd, &pid);
        if (!pid) return TRUE;
        HANDLE proc = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid);
        if (!proc) return TRUE;
        wchar_t path[1024]{};
        DWORD len = ARRAYSIZE(path);
        bool ok = QueryFullProcessImageNameW(proc, 0, path, &len) != 0;
        CloseHandle(proc);
        if (!ok || len == 0) return TRUE;
        ImPlatform plat = identifyPlatform(std::wstring_view(path, len));
        // 仅微信使用后台 UIA 主动会话轮询（具备 4.x 会话树与未读基线校验）；
        // QQ/Telegram/Discord 严格走 Windows 系统通知通道，钉钉/飞书/企微走主窗口任务栏闪烁通道，避免误扫悬浮窗/辅助窗口
        if (plat != ImPlatform::WeChat || !c->cfg.isPlatformEnabled(plat)) return TRUE;
        wchar_t clsBuf[128]{};
        int clsLen = GetClassNameW(hwnd, clsBuf, ARRAYSIZE(clsBuf));
        std::wstring_view cls(clsBuf, clsLen > 0 ? static_cast<size_t>(clsLen) : 0u);
        if (!isFlashMainFrameWindow(plat, cls, style, exStyle, hasOwner)) return TRUE;
        if (!minimized) {
            RECT wr{};
            if (!GetWindowRect(hwnd, &wr) || (wr.right - wr.left) < 200 || (wr.bottom - wr.top) < 200) return TRUE;
        }
        uint8_t bit = static_cast<uint8_t>(1u << static_cast<uint8_t>(plat));
        if ((c->seenMask & bit) != 0) return TRUE;
        c->seenMask |= bit;
        wchar_t titleBuf[256]{};
        int tLen = GetWindowTextW(hwnd, titleBuf, ARRAYSIZE(titleBuf));
        std::wstring title = tLen > 0 ? std::wstring(titleBuf, static_cast<size_t>(tLen)) : std::wstring{};
        c->found->push_back(ActiveImWindow{plat, reinterpret_cast<uintptr_t>(hwnd), std::move(title)});
        return TRUE;
    }, reinterpret_cast<LPARAM>(&ctx));
#endif
    return found;
}

// ---- UiaWorker ----

struct UiaWorker::Impl {
    std::mutex mu;
    std::condition_variable cv;
    std::deque<UiaProbeRequest> pending;
    std::vector<CompletedProbe> completed;
    std::unordered_map<std::wstring, int64_t> lastProbeByConv;
    UiaProbeFn probeFn;
    bool running = false;
    bool stopping = false;
    bool joining = false;
    std::thread thread;

    explicit Impl(UiaProbeFn fn) : probeFn(std::move(fn)) {}

    void loop() {
#ifdef _WIN32
        ScopedCoInit coInit(COINIT_MULTITHREADED);
        ScopedThreadUiaSession uiaSession;
#endif
        while (true) {
            UiaProbeRequest req;
            UiaProbeFn fnCopy;
            {
                std::unique_lock<std::mutex> lock(mu);
                cv.wait(lock, [&]() { return stopping || !pending.empty(); });
                if (stopping && pending.empty()) break;
                if (stopping) break;
                req = std::move(pending.front());
                pending.pop_front();
                fnCopy = probeFn;
            }

            UiaProbeResult res;
            try {
                if (fnCopy) {
                    res = fnCopy(req);
                } else {
                    res.status = UiaStatus::Unavailable;
                    res.reason = std::wstring(uiaStatusDefaultReason(UiaStatus::Unavailable));
                }
            } catch (...) {
                res.status = UiaStatus::Unavailable;
                res.body.clear();
                res.hasVerifiedBody = false;
                res.reason = L"UIA 探测发生异常";
            }

            {
                std::lock_guard<std::mutex> lock(mu);
                if (completed.size() < 128) {
                    completed.push_back(CompletedProbe{req.conversationId, req.generation, std::move(res)});
                }
            }
        }
    }
};

UiaWorker::UiaWorker(UiaProbeFn probeFn) : impl_(std::make_unique<Impl>(std::move(probeFn))) {}

UiaWorker::~UiaWorker() {
    stop();
}

void UiaWorker::start() {
    std::lock_guard<std::mutex> lock(impl_->mu);
    if (impl_->running || impl_->joining) return;
    impl_->stopping = false;
    impl_->running = true;
    impl_->thread = std::thread([this]() { impl_->loop(); });
}

void UiaWorker::stop() {
    std::thread toJoin;
    {
        std::lock_guard<std::mutex> lock(impl_->mu);
        if (!impl_->running || impl_->joining) return;
        impl_->stopping = true;
        impl_->joining = true;
        impl_->pending.clear();
        toJoin = std::move(impl_->thread);
        impl_->running = false;
    }
    impl_->cv.notify_all();
    if (toJoin.joinable()) {
        toJoin.join();
    }
    {
        std::lock_guard<std::mutex> lock(impl_->mu);
        impl_->joining = false;
    }
}

bool UiaWorker::isRunning() const {
    std::lock_guard<std::mutex> lock(impl_->mu);
    return impl_->running;
}

size_t UiaWorker::pendingCount() const {
    std::lock_guard<std::mutex> lock(impl_->mu);
    return impl_->pending.size();
}

bool UiaWorker::enqueue(UiaProbeRequest request, int64_t nowMs, int throttleMs, UiaStatus* failStatusOut) {
    std::lock_guard<std::mutex> lock(impl_->mu);
    if (impl_->joining) {
        if (failStatusOut) *failStatusOut = UiaStatus::Unavailable;
        return false;
    }
    auto it = impl_->lastProbeByConv.find(request.conversationId);
    if (it != impl_->lastProbeByConv.end() && nowMs > 0 && nowMs - it->second < throttleMs) {
        if (failStatusOut) *failStatusOut = UiaStatus::Throttled;
        return false;
    }
    if (impl_->pending.size() >= 16) {
        if (failStatusOut) *failStatusOut = UiaStatus::Unavailable;
        return false;
    }
    // 定期淘汰过期节流记录，防止长时间运行内存无界增长
    if (impl_->lastProbeByConv.size() > 128 && nowMs > 0) {
        const int64_t expireMs = std::max<int64_t>(static_cast<int64_t>(throttleMs) * 4LL, 60000LL);
        for (auto mit = impl_->lastProbeByConv.begin(); mit != impl_->lastProbeByConv.end();) {
            if (nowMs - mit->second >= expireMs) {
                mit = impl_->lastProbeByConv.erase(mit);
            } else {
                ++mit;
            }
        }
        if (impl_->lastProbeByConv.size() > 256) {
            impl_->lastProbeByConv.clear();
        }
    }
    impl_->lastProbeByConv[request.conversationId] = nowMs;
    if (!impl_->running) {
        impl_->stopping = false;
        impl_->running = true;
        impl_->thread = std::thread([this]() { impl_->loop(); });
    }
    impl_->pending.push_back(std::move(request));
    impl_->cv.notify_one();
    return true;
}

std::vector<UiaWorker::CompletedProbe> UiaWorker::drainCompleted() {
    std::lock_guard<std::mutex> lock(impl_->mu);
    std::vector<CompletedProbe> out;
    out.swap(impl_->completed);
    return out;
}

void UiaWorker::setProbeFn(UiaProbeFn fn) {
    std::lock_guard<std::mutex> lock(impl_->mu);
    impl_->probeFn = std::move(fn);
}

// ---- ImAggregator ----

ImAggregator::ImAggregator(UiaProbeFn uiaProbe, WindowFocusFn focusFn)
    : focusFn_(std::move(focusFn)),
      windowScanner_(defaultActiveWindowScanner),
      worker_(std::move(uiaProbe)) {
    config_.normalize();
}

ImAggregator::~ImAggregator() {
    stopWorker();
}

void ImAggregator::configure(const ImConfig& config) {
    bool shouldRestoreWeChatGate = false;
    {
        std::lock_guard<std::mutex> lock(mu_);
        config_ = config;
        config_.normalize();
        shouldRestoreWeChatGate = (!config_.enabled || !config_.wechat || !config_.uiaReadBody);
        if (shouldRestoreWeChatGate) {
            clearWeChatBaselineCache();
            activePolls_.erase(L"poll:wechat");
        }
        if (!config_.enabled || !config_.uiaReadBody) {
            activePolls_.clear();
        }
        if (!config_.uiaReadBody) {
            uiaLastStatus_ = UiaStatus::Disabled;
            uiaLastReason_ = std::wstring(uiaStatusDefaultReason(UiaStatus::Disabled));
        } else if (uiaLastStatus_ == UiaStatus::Disabled) {
            uiaLastStatus_ = UiaStatus::Ok;
            uiaLastReason_ = L"已启用实时正文读取（仅在非免打扰新消息到达时按需触发）";
        }
        sortAndTrimLocked();
    }
#ifdef _WIN32
    if (shouldRestoreWeChatGate) {
        wechat4::AccessibilityGate::instance().restore();
    }
#endif
}

ImConfig ImAggregator::config() const {
    std::lock_guard<std::mutex> lock(mu_);
    return config_;
}

void ImAggregator::setDisplaySuppressed(bool locked, bool fullscreen) noexcept {
    std::lock_guard<std::mutex> lock(mu_);
    displayLocked_ = locked;
    displayFullscreen_ = fullscreen;
}

bool ImAggregator::isDisplaySuppressed() const noexcept {
    std::lock_guard<std::mutex> lock(mu_);
    return displayLocked_ || displayFullscreen_;
}

bool ImAggregator::isWorkerRunning() const {
    return worker_.isRunning();
}

size_t ImAggregator::pendingProbeCount() const {
    return worker_.pendingCount();
}

ImAggregator::DedupeRecord* ImAggregator::findDedupeLocked(std::wstring_view convId) {
    for (auto& [k, rec] : dedupeHistory_) {
        if (k == convId) return &rec;
    }
    return nullptr;
}

ImConversation* ImAggregator::findConversationLocked(std::wstring_view convId) {
    for (auto& c : conversations_) {
        if (c.id == convId) return &c;
    }
    return nullptr;
}

void ImAggregator::sortAndTrimLocked() {
    std::ranges::stable_sort(conversations_, [](const ImConversation& a, const ImConversation& b) {
        if (a.lastTimestampMs != b.lastTimestampMs) return a.lastTimestampMs > b.lastTimestampMs;
        return a.unreadCount > b.unreadCount;
    });
    const size_t limit = static_cast<size_t>(std::max(1, config_.maxConversations));
    if (conversations_.size() > limit) {
        conversations_.resize(limit);
    }
}

static bool platformAllowsUiaProbe(ImPlatform p) noexcept {
    return p == ImPlatform::WeChat || p == ImPlatform::Feishu || p == ImPlatform::DingTalk;
}

static bool erasePendingFlashGeneration(ImConversation& conv, uint64_t generation) {
    bool erased = false;
    if (generation == 0) {
        if (!conv.pendingFlashGenerations.empty()) {
            conv.pendingFlashGenerations.erase(conv.pendingFlashGenerations.begin());
            erased = true;
        }
    } else {
        auto it = std::ranges::find(conv.pendingFlashGenerations, generation);
        if (it != conv.pendingFlashGenerations.end()) {
            conv.pendingFlashGenerations.erase(it);
            erased = true;
        }
    }
    conv.pendingFlashCount = static_cast<int>(conv.pendingFlashGenerations.size());
    conv.pendingFlashVerification = !conv.pendingFlashGenerations.empty();
    return erased;
}

// 优先按稳定 sessionKey/wxid 判定是否为同一会话；仅当双方都缺少 sessionKey 时才退化为 sender 比较，
// 避免“同名不同 wxid”互相误判为重复。
static bool sameSessionIdentity(std::wstring_view keyA,
                                std::wstring_view senderA,
                                std::wstring_view keyB,
                                std::wstring_view senderB) {
    if (!keyA.empty() || !keyB.empty()) {
        return !keyA.empty() && !keyB.empty() && toLowerCopy(keyA) == toLowerCopy(keyB);
    }
    return !senderA.empty() && !senderB.empty() && toLowerCopy(senderA) == toLowerCopy(senderB);
}

static bool sameSenderName(std::wstring_view a, std::wstring_view b) {
    return !a.empty() && !b.empty() && toLowerCopy(a) == toLowerCopy(b);
}

static bool matchesNotifiedMessage(const ImConversation& conv,
                                   ImPlatform platform,
                                   std::wstring_view sessionKey,
                                   std::wstring_view sender,
                                   std::wstring_view body,
                                   uint32_t observedUnread = 0,
                                   bool allowUniqueKeylessToastBridge = false) {
    if (conv.platform != platform || conv.bodySource == BodySource::None || body.empty() || conv.body != body) {
        return false;
    }
    bool sameIdentity = sameSessionIdentity(conv.sessionKey, conv.sender, sessionKey, sender);
    if (!sameIdentity && allowUniqueKeylessToastBridge && conv.sessionKey.empty() &&
        conv.bodySource == BodySource::Toast && !sessionKey.empty() &&
        sameSenderName(conv.sender, sender)) {
        sameIdentity = true;
    }
    if (!sameIdentity) {
        return false;
    }
    const uint64_t effectiveSum = static_cast<uint64_t>(conv.lastObservedUiaUnread) +
                                  conv.pendingLocalUnread +
                                  static_cast<uint64_t>(std::max(0, conv.fallbackFlashCount));
    uint32_t effectiveObserved = static_cast<uint32_t>(std::min<uint64_t>(effectiveSum, 999));
    if (effectiveObserved == 0 && conv.bodySource == BodySource::Toast && conv.unreadCount > 0) {
        // Toast 来源的 observedUnread 未知，但本地已按每条 +1 计账；用已计未读作为有效基线，
        // 让随后确认同一条消息的 UIA 结果按重复处理，而不是再次累加。
        effectiveObserved = static_cast<uint32_t>(std::min(conv.unreadCount, 999));
    }
    // 已读/清零后进入新未读周期，不得再按旧记录判重
    if (conv.unreadCount == 0 && observedUnread > 0) {
        return false;
    }
    // 未读数上升（同人同文收到新未读）不算重复
    if (observedUnread > 0 && observedUnread > effectiveObserved) {
        return false;
    }
    // 权威未读数回落（用户部分已读，observed < lastObserved）不得当作同代重复直接吞掉，
    // 必须交给后续对账/合并分支同步下调 unreadCount、lastObservedUiaUnread 与去重/poll 基线。
    if (observedUnread > 0 && effectiveObserved > 0 && observedUnread < effectiveObserved) {
        return false;
    }
    return true;
}

void ImAggregator::resetConversationDedupBaselineLocked(ImPlatform platform,
                                                        std::wstring_view convId,
                                                        std::wstring_view sessionKey,
                                                        std::wstring_view sender) {
    if (!convId.empty()) {
        std::erase_if(dedupeHistory_, [&](const auto& kv) { return kv.first == convId; });
    }
    const std::wstring pollSlot = L"poll:" + std::wstring(platformKey(platform));
    if (auto pit = activePolls_.find(pollSlot); pit != activePolls_.end()) {
        if (sameSessionIdentity(pit->second.lastSessionKey, pit->second.lastSender, sessionKey, sender)) {
            pit->second.lastSender.clear();
            pit->second.lastBody.clear();
            pit->second.lastSessionKey.clear();
            pit->second.lastUnread = 0;
        }
        std::erase_if(pit->second.lastObservedSessions, [&](const auto& obs) {
            return sameSessionIdentity(obs.sessionKey, obs.sender, sessionKey, sender);
        });
    }
}

IngestResult ImAggregator::ingest(const ImRawEvent& event) {
    std::lock_guard<std::mutex> lock(mu_);
    IngestResult res;

    if (!config_.enabled) {
        res.rejectReason = L"im_aggregator_disabled";
        return res;
    }
    // Strictly require real positive event timestamp; never fabricate current time
    if (event.timestampMs <= 0) {
        res.rejectReason = L"invalid_timestamp";
        return res;
    }

    ImPlatform platform = event.platform;
    if (platform == ImPlatform::Unknown) {
        platform = identifyPlatform(event.appId, event.appName);
    }
    if (platform == ImPlatform::Unknown) {
        res.rejectReason = L"unknown_platform";
        return res;
    }
    if (!config_.isPlatformEnabled(platform)) {
        res.rejectReason = L"platform_disabled";
        return res;
    }

    const std::wstring sender = extractSenderFromMetadata(platform, event.sender, event.windowTitle, event.toastTitle);
    const std::wstring cleanBody = sanitizeText(event.toastBody, 240);
    const std::wstring cleanAppId = sanitizeText(event.appId, 160);
    const std::wstring cleanSessionKey = sanitizeText(event.sessionKey, 160);
    std::wstring convId =
        std::wstring(platformKey(platform)) + L":" + toLowerCopy(!cleanSessionKey.empty() ? cleanSessionKey : sender);
    // 若该会话此前由无 key 的 Toast/闪烁占位创建，或由闪烁占位在 UIA 校验后绑定了稳定 sessionKey，
    // 后续事件按稳定 key 复用；缺 key 的桥接只接受唯一同名候选，避免误合并同名不同联系人。
    if (findConversationLocked(convId) == nullptr) {
        const ImConversation* match = nullptr;
        if (!cleanSessionKey.empty()) {
            for (const auto& c : conversations_) {
                if (c.platform == platform && !c.sessionKey.empty() &&
                    toLowerCopy(c.sessionKey) == toLowerCopy(cleanSessionKey)) {
                    match = &c;
                    break;
                }
            }
            if (match == nullptr) {
                for (const auto& c : conversations_) {
                    if (c.platform == platform && c.sessionKey.empty() && sameSenderName(c.sender, sender)) {
                        match = &c;
                        break;
                    }
                }
            }
        } else {
            const ImConversation* uniqueKeyedMatch = nullptr;
            int keyedMatchCount = 0;
            for (const auto& c : conversations_) {
                if (c.platform == platform && !c.sessionKey.empty() && sameSenderName(c.sender, sender)) {
                    uniqueKeyedMatch = &c;
                    ++keyedMatchCount;
                }
            }
            if (keyedMatchCount == 1) {
                match = uniqueKeyedMatch;
            }
        }
        if (match != nullptr) {
            convId = match->id;
        }
    }

    const int64_t dedupeWindowMs = static_cast<int64_t>(config_.dedupeWindowSeconds) * 1000LL;
    // 无正文信号（如 HSHELL_FLASH）仅做 1500ms 闪烁防抖，避免在 8~120 秒去重窗口内误吞连续新消息
    const int64_t effectiveDedupeMs = cleanBody.empty()
        ? std::min<int64_t>(dedupeWindowMs, 1500LL)
        : dedupeWindowMs;
    auto* dedupe = findDedupeLocked(convId);
    if (dedupe != nullptr) {
        const int64_t delta = std::abs(event.timestampMs - dedupe->lastTimestampMs);
        const bool unreadIncreased =
            (event.observedUnread > 0 && event.observedUnread > dedupe->lastUnread);
        const bool senderChanged =
            (!sender.empty() && !dedupe->lastSender.empty() && dedupe->lastSender != sender);
        if (delta <= effectiveDedupeMs && dedupe->lastBody == cleanBody && !unreadIncreased && !senderChanged) {
            res.accepted = true;
            res.deduplicated = true;
            res.shouldPopup = false;
            res.shouldProbeUia = false;
            res.conversationId = convId;
            if (auto* existing = findConversationLocked(convId)) {
                res.generation = existing->generation;
            }
            return res;
        }
    }

    if (dedupe != nullptr) {
        if (event.timestampMs >= dedupe->lastTimestampMs) {
            dedupe->lastTimestampMs = event.timestampMs;
            dedupe->lastBody = cleanBody;
            dedupe->lastSender = sender;
            if (event.observedUnread > 0) {
                dedupe->lastUnread = event.observedUnread;
            }
        }
    } else {
        if (dedupeHistory_.size() >= 128) {
            dedupeHistory_.erase(dedupeHistory_.begin());
        }
        dedupeHistory_.push_back({convId, DedupeRecord{cleanBody, sender, event.observedUnread, event.timestampMs}});
    }

    const bool deferWeChatFlash =
        (platform == ImPlatform::WeChat && cleanBody.empty() && config_.uiaReadBody && event.windowHandle != 0);

    const uint64_t gen = nextGeneration_++;
    bool renameOnlyNoNewUnread = false;
    auto* existing = findConversationLocked(convId);
    if (existing == nullptr) {
        ImConversation conv;
        conv.id = convId;
        conv.platform = platform;
        conv.platformKey = std::wstring(platformKey(platform));
        conv.platformName = std::wstring(platformDisplayName(platform));
        conv.sender = sender;
        conv.sessionKey = cleanSessionKey;
        if (!cleanBody.empty()) {
            conv.body = cleanBody;
            conv.bodySource = BodySource::Toast;
        } else {
            conv.body.clear();
            conv.bodySource = BodySource::None;
        }
        conv.uiaStatus = config_.uiaReadBody ? UiaStatus::Unavailable : UiaStatus::Disabled;
        conv.uiaReason = std::wstring(uiaStatusDefaultReason(conv.uiaStatus));
        conv.unreadCount = (event.observedUnreadDelta > 0)
                               ? std::min<int>(static_cast<int>(event.observedUnreadDelta), 999)
                               : ((event.observedUnread > 0)
                                      ? std::min<int>(static_cast<int>(event.observedUnread), 999)
                                      : 1);
        conv.lastObservedUiaUnread = event.observedUnread;
        conv.pendingLocalUnread = (!deferWeChatFlash && event.observedUnread == 0) ? 1u : 0u;
        conv.lastTimestampMs = event.timestampMs;
        conv.appId = cleanAppId.empty() ? std::wstring(platformDisplayName(platform)) : cleanAppId;
        conv.windowHandle = event.windowHandle;
        conv.canFocus = (event.windowHandle != 0 || !conv.appId.empty());
        conv.pendingFlashVerification = deferWeChatFlash;
        conv.flashCreatedPlaceholder = deferWeChatFlash;
        conv.pendingFlashCount = deferWeChatFlash ? 1 : 0;
        if (deferWeChatFlash) {
            conv.pendingFlashGenerations.push_back(gen);
        }
        conv.generation = gen;
        conversations_.push_back(std::move(conv));
    } else {
        const uint64_t effectiveSum = static_cast<uint64_t>(existing->lastObservedUiaUnread) +
                                      existing->pendingLocalUnread +
                                      static_cast<uint64_t>(std::max(0, existing->fallbackFlashCount));
        uint32_t effectiveObservedBefore = static_cast<uint32_t>(std::min<uint64_t>(effectiveSum, 999));
        if (effectiveObservedBefore == 0 && existing->bodySource == BodySource::Toast &&
            existing->unreadCount > 0) {
            effectiveObservedBefore = static_cast<uint32_t>(std::min(existing->unreadCount, 999));
        }
        // 同 key 仅改名同文且 observedUnread 未增加时，只刷新显示名，不累加未读也不触发误弹窗
        renameOnlyNoNewUnread =
            !cleanBody.empty() && existing->body == cleanBody &&
            event.observedUnread > 0 && event.observedUnread <= effectiveObservedBefore;
        int unreadDelta = 0;
        if (renameOnlyNoNewUnread) {
            unreadDelta = 0;
        } else if (event.observedUnread > 0) {
            // 权威未读数已知（observed > 0）：仅在相对既有观测值增加时按真实差值入账；
            // 同未读数仅正文/预览变化时 delta=0（不 fallback +1），待后续计数增加再补差。
            if (event.observedUnread > effectiveObservedBefore) {
                const uint32_t diff = event.observedUnread - effectiveObservedBefore;
                unreadDelta = static_cast<int>(
                    (event.observedUnreadDelta > 0 && event.observedUnreadDelta < diff)
                        ? event.observedUnreadDelta
                        : diff);
            } else {
                unreadDelta = 0;
            }
        } else {
            // 仅未知未读数（observed == 0，如 Toast / 无正文闪烁占位）才 fallback +1
            unreadDelta = 1;
        }
        existing->unreadCount = std::min(existing->unreadCount + unreadDelta, 999);
        if (event.observedUnread > 0) {
            if (effectiveObservedBefore > 0 &&
                event.observedUnread < effectiveObservedBefore &&
                existing->unreadCount > static_cast<int>(event.observedUnread)) {
                existing->unreadCount = static_cast<int>(event.observedUnread);
            }
            existing->lastObservedUiaUnread = event.observedUnread;
            existing->pendingLocalUnread = 0;
            existing->fallbackFlashCount = 0;
        } else if (!deferWeChatFlash) {
            existing->pendingLocalUnread = std::min<uint32_t>(existing->pendingLocalUnread + 1, 999);
        }
        if (!sender.empty()) {
            existing->sender = sender;
        }
        if (!cleanSessionKey.empty()) {
            existing->sessionKey = cleanSessionKey;
        }
        if (event.windowHandle != 0) {
            existing->windowHandle = event.windowHandle;
            existing->canFocus = true;
        }
        if (!cleanAppId.empty()) {
            existing->appId = cleanAppId;
            existing->canFocus = true;
        }
        // Handle out-of-order timestamps: only newer or equal events overwrite latest body/timestamp
        if (event.timestampMs >= existing->lastTimestampMs) {
            existing->lastTimestampMs = event.timestampMs;
            existing->generation = gen;
            if (!cleanBody.empty()) {
                existing->body = cleanBody;
                existing->bodySource = BodySource::Toast;
                existing->pendingFlashVerification = false;
                existing->flashCreatedPlaceholder = false;
                existing->pendingFlashCount = 0;
                existing->pendingFlashGenerations.clear();
            } else if (deferWeChatFlash) {
                existing->pendingFlashGenerations.push_back(gen);
                if (existing->pendingFlashGenerations.size() > 64) {
                    existing->pendingFlashGenerations.erase(existing->pendingFlashGenerations.begin());
                }
                existing->pendingFlashVerification = true;
                // 保留 flashCreatedPlaceholder（若原本就是闪烁占位会话，重复闪烁不应抹掉占位身份）
                existing->pendingFlashCount = static_cast<int>(existing->pendingFlashGenerations.size());
            }
        }
    }

    sortAndTrimLocked();

    res.accepted = true;
    res.deduplicated = false;
    res.shouldPopup = !deferWeChatFlash && !renameOnlyNoNewUnread;
    res.shouldProbeUia = config_.uiaReadBody && cleanBody.empty() && platformAllowsUiaProbe(platform);
    res.conversationId = convId;
    res.generation = gen;
    return res;
}

bool ImAggregator::applyUiaResult(std::wstring_view conversationId, uint64_t generation, const UiaProbeResult& result) {
    return applyUiaResultImpl(conversationId, generation, result, nullptr);
}

bool ImAggregator::applyUiaResultImpl(std::wstring_view conversationId,
                                      uint64_t generation,
                                      const UiaProbeResult& result,
                                      std::wstring* resolvedConversationIdOut) {
    std::lock_guard<std::mutex> lock(mu_);
    auto* conv = findConversationLocked(conversationId);
    if (!conv) return false;

    const bool isTrackedPendingFlash =
        (generation != 0 &&
         std::ranges::find(conv->pendingFlashGenerations, generation) != conv->pendingFlashGenerations.end());
    // 仅当该 generation 不在待结清闪烁队列中时，才按旧 generation 淘汰；
    // 避免 gen1 已完成校验但尚未 drain 时被后来的 gen2 直接丢弃。
    if (generation != 0 && conv->generation > generation && !isTrackedPendingFlash) {
        return false; // Stale async UIA result
    }

    if (!config_.uiaReadBody) {
        conv->uiaStatus = UiaStatus::Disabled;
        conv->uiaReason = std::wstring(uiaStatusDefaultReason(UiaStatus::Disabled));
        conv->pendingFlashVerification = false;
        conv->flashCreatedPlaceholder = false;
        conv->pendingFlashCount = 0;
        conv->pendingFlashGenerations.clear();
        uiaLastStatus_ = UiaStatus::Disabled;
        uiaLastReason_ = conv->uiaReason;
        return false;
    }

    // 微信闪烁交叉验证确认仅免打扰/折叠聊天/公众号变化：
    // 严格按 generation 仅归还当前这一条被抑制闪烁的占位计数，绝不抵消已确认消息或其他待验闪烁。
    if (result.suppressed) {
        uiaLastStatus_ = UiaStatus::Ok;
        uiaLastReason_ = result.reason.empty()
                             ? L"已抑制免打扰/折叠聊天/公众号误报闪烁提醒"
                             : sanitizeText(result.reason, 120);
        const bool wasPending = erasePendingFlashGeneration(*conv, generation);
        if (wasPending) {
            conv->unreadCount = std::max(0, conv->unreadCount - 1);
            if (conv->flashCreatedPlaceholder && conv->bodySource == BodySource::None &&
                conv->unreadCount == 0 && conv->pendingFlashGenerations.empty()) {
                auto it = std::ranges::find_if(conversations_, [&](const ImConversation& c) {
                    return c.id == conversationId;
                });
                if (it != conversations_.end()) {
                    conversations_.erase(it);
                }
            } else if (conv->pendingFlashGenerations.empty() && conv->bodySource != BodySource::None) {
                conv->flashCreatedPlaceholder = false;
            }
        }
        return false;
    }

    // Strict zero-fabrication rule: ONLY accept verified non-empty sanitized UIA body when status == Ok
    if (result.status == UiaStatus::Ok && result.hasVerifiedBody) {
        std::wstring sanitizedBody = sanitizeText(result.body, 240);
        if (!sanitizedBody.empty()) {
            std::wstring cleanSender = sanitizeText(result.sender, 80);
            std::wstring cleanSessionKey = sanitizeText(result.sessionKey, 160);
            const bool wasTracked = erasePendingFlashGeneration(*conv, generation);

            const bool hadPlaceholderIncrement =
                wasTracked || (conv->bodySource == BodySource::None && conv->unreadCount > 0);
            auto releasePlaceholderLocked = [&](ImConversation* placeholder, bool absorbFallback = false) {
                if (!placeholder) return;
                if (hadPlaceholderIncrement) {
                    placeholder->unreadCount = std::max(0, placeholder->unreadCount - 1);
                }
                if (absorbFallback && placeholder->fallbackFlashCount > 0) {
                    const int absorbed = std::min(placeholder->unreadCount, placeholder->fallbackFlashCount);
                    placeholder->unreadCount -= absorbed;
                    placeholder->fallbackFlashCount = std::max(0, placeholder->fallbackFlashCount - absorbed);
                }
                if (placeholder->flashCreatedPlaceholder && placeholder->bodySource == BodySource::None &&
                    placeholder->unreadCount == 0 && placeholder->pendingFlashGenerations.empty()) {
                    auto it = std::ranges::find_if(conversations_, [&](const ImConversation& c) {
                        return c.id == conversationId;
                    });
                    if (it != conversations_.end()) {
                        conversations_.erase(it);
                    }
                }
            };

            // 缺 key 的 Toast 只能按唯一同名候选桥接；存在多个同名 wxid 时不猜测具体联系人。
            std::wstring uniqueKeylessToastTargetId;
            {
                int keylessToastMatchCount = 0;
                for (const auto& other : conversations_) {
                    if (other.id != conv->id && other.platform == conv->platform &&
                        other.sessionKey.empty() && other.bodySource == BodySource::Toast &&
                        sameSenderName(other.sender, cleanSender)) {
                        uniqueKeylessToastTargetId = other.id;
                        ++keylessToastMatchCount;
                    }
                }
                if (keylessToastMatchCount != 1) {
                    uniqueKeylessToastTargetId.clear();
                }
            }

            // 跨通道去重（poll 先发、flash 后到）：若同平台已有会话通知过完全相同的 (sessionKey, sender, body)
            // 且属于同代未读（observed == lastObserved）或未知未读（observed == 0），仅归还当前闪烁占位，
            // 不再重复弹出提醒或重复计未读；权威未读回落（observed < lastObserved）则进入下方合并分支同步下调基线。
            const bool duplicatedByOtherConv = std::ranges::any_of(conversations_, [&](const ImConversation& other) {
                return other.id != conv->id &&
                       matchesNotifiedMessage(
                           other, conv->platform, cleanSessionKey, cleanSender, sanitizedBody, result.unreadCount,
                           other.id == uniqueKeylessToastTargetId);
            });
            if (duplicatedByOtherConv) {
                releasePlaceholderLocked(conv);
                return false;
            }

            if (generation != 0 && conv->lastDeliveredUiaGeneration > generation) {
                return false;
            }

            const ImPlatform sourcePlatform = conv->platform;
            const int64_t sourceTimestampMs = conv->lastTimestampMs;
            const uintptr_t sourceWindowHandle = conv->windowHandle;
            const std::wstring sourceAppId = conv->appId;
            const std::wstring pollSlot = L"poll:" + std::wstring(platformKey(sourcePlatform));
            uint32_t pollBaselineUnread = 0;
            bool foundInPollBaseline = false;
            if (auto pit = activePolls_.find(pollSlot); pit != activePolls_.end() && pit->second.seeded) {
                for (const auto& obs : pit->second.lastObservedSessions) {
                    if (sameSessionIdentity(obs.sessionKey, obs.sender, cleanSessionKey, cleanSender)) {
                        pollBaselineUnread = obs.unreadCount;
                        foundInPollBaseline = true;
                        break;
                    }
                }
                if (!foundInPollBaseline &&
                    sameSessionIdentity(pit->second.lastSessionKey, pit->second.lastSender, cleanSessionKey, cleanSender)) {
                    pollBaselineUnread = pit->second.lastUnread;
                    foundInPollBaseline = true;
                }
            }

            auto syncPollBaselineLocked = [&](const ImConversation& targetConv) {
                if (auto pit = activePolls_.find(pollSlot); pit != activePolls_.end()) {
                    pit->second.seeded = true;
                    pit->second.lastSender = targetConv.sender;
                    pit->second.lastBody = targetConv.body;
                    pit->second.lastSessionKey = targetConv.sessionKey;
                    pit->second.lastUnread = result.unreadCount;
                    bool updatedObs = false;
                    for (auto& obs : pit->second.lastObservedSessions) {
                        if (sameSessionIdentity(obs.sessionKey, obs.sender, targetConv.sessionKey, targetConv.sender)) {
                            obs.sessionKey = targetConv.sessionKey;
                            obs.sender = targetConv.sender;
                            obs.body = targetConv.body;
                            obs.unreadCount = result.unreadCount;
                            updatedObs = true;
                            break;
                        }
                    }
                    if (!updatedObs) {
                        pit->second.lastObservedSessions.push_back(
                            UiaProbeResult::ObservedSessionState{
                                targetConv.sessionKey, targetConv.sender, targetConv.body, result.unreadCount});
                    }
                }
            };

            auto syncDedupeLocked = [&](const ImConversation& targetConv) {
                if (auto* d = findDedupeLocked(targetConv.id)) {
                    d->lastBody = targetConv.body;
                    if (!targetConv.sender.empty()) {
                        d->lastSender = targetConv.sender;
                    }
                    if (result.unreadCount > 0) {
                        d->lastUnread = result.unreadCount;
                    }
                    if (targetConv.lastTimestampMs > d->lastTimestampMs) {
                        d->lastTimestampMs = targetConv.lastTimestampMs;
                    }
                }
            };

            // 反向查找同平台已有会话（先 poll 后 flash 同 sessionKey）：
            // 若另一会话已跟踪该 (platform, sessionKey)，将本次净增量、正文与权威未读并入该会话并移除/归还占位，
            // 避免同一好友拆出重复卡片与分裂未读计数。
            std::wstring mergeTargetId;
            for (const auto& other : conversations_) {
                if (other.id != conv->id && other.platform == sourcePlatform &&
                    sameSessionIdentity(other.sessionKey, other.sender, cleanSessionKey, cleanSender)) {
                    mergeTargetId = other.id;
                    break;
                }
            }
            if (mergeTargetId.empty()) {
                mergeTargetId = uniqueKeylessToastTargetId;
            }

            if (!mergeTargetId.empty()) {
                releasePlaceholderLocked(conv, true);
                auto* target = findConversationLocked(mergeTargetId);
                if (!target) {
                    return false;
                }
                const bool sameBodyAsTarget =
                    (target->bodySource != BodySource::None && target->body == sanitizedBody);
                const uint64_t targetEffectiveSum = static_cast<uint64_t>(target->lastObservedUiaUnread) +
                                                    target->pendingLocalUnread +
                                                    static_cast<uint64_t>(std::max(0, target->fallbackFlashCount));
                uint32_t prevTargetObserved = static_cast<uint32_t>(std::min<uint64_t>(targetEffectiveSum, 999));
                if (prevTargetObserved == 0 && target->bodySource == BodySource::Toast && target->unreadCount > 0) {
                    prevTargetObserved = static_cast<uint32_t>(std::min(target->unreadCount, 999));
                }
                const uint32_t prevObserved =
                    (foundInPollBaseline && pollBaselineUnread > prevTargetObserved)
                        ? pollBaselineUnread
                        : prevTargetObserved;
                const bool isAuthoritativeUnreadDrop =
                    (result.unreadCount > 0 && prevObserved > 0 && result.unreadCount < prevObserved);

                // 同正文权威未读回落（如用户部分已读）：同步下调目标会话未读与去重/poll 基线，
                // 不新增未读、不触发重复弹窗，确保后续同文新消息能以回落后的基线正常触发通知。
                if (sameBodyAsTarget && isAuthoritativeUnreadDrop) {
                    if (!cleanSender.empty()) {
                        target->sender = std::move(cleanSender);
                    }
                    if (!cleanSessionKey.empty()) {
                        target->sessionKey = std::move(cleanSessionKey);
                    }
                    target->unreadCount = std::min(target->unreadCount, static_cast<int>(result.unreadCount));
                    target->lastObservedUiaUnread = result.unreadCount;
                    target->pendingLocalUnread = 0;
                    target->fallbackFlashCount = 0;
                    if (generation != 0 && generation > target->generation) {
                        target->generation = generation;
                    }
                    if (generation != 0 && generation > target->lastDeliveredUiaGeneration) {
                        target->lastDeliveredUiaGeneration = generation;
                    }
                    target->uiaStatus = UiaStatus::Ok;
                    target->uiaReason = result.reason.empty()
                        ? std::wstring(uiaStatusDefaultReason(UiaStatus::Ok))
                        : sanitizeText(result.reason, 120);
                    uiaLastStatus_ = UiaStatus::Ok;
                    uiaLastReason_ = target->uiaReason;

                    syncDedupeLocked(*target);
                    syncPollBaselineLocked(*target);
                    return false;
                }

                target->body = std::move(sanitizedBody);
                target->bodySource = BodySource::Uia;
                if (!cleanSender.empty()) {
                    target->sender = std::move(cleanSender);
                }
                if (!cleanSessionKey.empty()) {
                    target->sessionKey = std::move(cleanSessionKey);
                }
                if (sourceTimestampMs > target->lastTimestampMs) {
                    target->lastTimestampMs = sourceTimestampMs;
                }
                if (target->windowHandle == 0 && sourceWindowHandle != 0) {
                    target->windowHandle = sourceWindowHandle;
                    target->canFocus = true;
                }
                if (target->appId.empty() && !sourceAppId.empty()) {
                    target->appId = sourceAppId;
                    target->canFocus = true;
                }
                if (result.unreadCount > 0) {
                    const int observedDelta =
                        (result.unreadCount > prevObserved) ? static_cast<int>(result.unreadCount - prevObserved) : 0;
                    int updatedUnread = target->unreadCount + observedDelta;
                    if (result.unreadCount < prevObserved) {
                        updatedUnread = std::min(updatedUnread, static_cast<int>(result.unreadCount));
                    }
                    if (!foundInPollBaseline && prevTargetObserved == 0) {
                        updatedUnread = std::max(updatedUnread, static_cast<int>(result.unreadCount));
                    }
                    target->unreadCount = std::min(updatedUnread, 999);
                    target->lastObservedUiaUnread = result.unreadCount;
                    target->pendingLocalUnread = 0;
                    target->fallbackFlashCount = 0;
                } else {
                    target->unreadCount = std::min(target->unreadCount + 1, 999);
                }
                if (generation != 0 && generation > target->generation) {
                    target->generation = generation;
                }
                if (generation != 0 && generation > target->lastDeliveredUiaGeneration) {
                    target->lastDeliveredUiaGeneration = generation;
                }
                target->uiaStatus = UiaStatus::Ok;
                target->uiaReason = result.reason.empty()
                    ? std::wstring(uiaStatusDefaultReason(UiaStatus::Ok))
                    : sanitizeText(result.reason, 120);
                uiaLastStatus_ = UiaStatus::Ok;
                uiaLastReason_ = target->uiaReason;

                syncDedupeLocked(*target);
                syncPollBaselineLocked(*target);
                const std::wstring resolvedId = target->id;
                sortAndTrimLocked();
                if (resolvedConversationIdOut) {
                    *resolvedConversationIdOut = resolvedId;
                }
                return true;
            }

            // 多会话隔离：若当前占位槽位（如 wechat:微信）已归属另一已确认 sessionKey，
            // 而本次闪烁属于全新的第三会话 sessionKey，则归还原槽位占位计数并按规范化 sessionKey 独立建卡，
            // 避免覆盖既有好友会话或串台未读数。
            const bool splitNewSessionFromOccupiedSlot =
                (conv->bodySource != BodySource::None && !conv->sessionKey.empty() && !cleanSessionKey.empty() &&
                 !sameSessionIdentity(conv->sessionKey, conv->sender, cleanSessionKey, cleanSender));
            if (splitNewSessionFromOccupiedSlot) {
                releasePlaceholderLocked(conv);
                ImConversation newConv;
                newConv.id = std::wstring(platformKey(sourcePlatform)) + L":" + toLowerCopy(cleanSessionKey);
                newConv.platform = sourcePlatform;
                newConv.platformKey = std::wstring(platformKey(sourcePlatform));
                newConv.platformName = std::wstring(platformDisplayName(sourcePlatform));
                newConv.sender = !cleanSender.empty() ? std::move(cleanSender) : std::wstring(platformDisplayName(sourcePlatform));
                newConv.sessionKey = std::move(cleanSessionKey);
                newConv.body = std::move(sanitizedBody);
                newConv.bodySource = BodySource::Uia;
                newConv.uiaStatus = UiaStatus::Ok;
                newConv.uiaReason = result.reason.empty()
                    ? std::wstring(uiaStatusDefaultReason(UiaStatus::Ok))
                    : sanitizeText(result.reason, 120);
                if (result.unreadCount > 0) {
                    const uint32_t prevObserved = foundInPollBaseline ? pollBaselineUnread : 0;
                    int initialUnread = (result.unreadCount > prevObserved)
                                            ? static_cast<int>(result.unreadCount - prevObserved)
                                            : static_cast<int>(result.unreadCount);
                    if (initialUnread <= 0) {
                        initialUnread = 1;
                    }
                    newConv.unreadCount = std::min(initialUnread, 999);
                    newConv.lastObservedUiaUnread = result.unreadCount;
                } else {
                    newConv.unreadCount = 1;
                }
                newConv.lastTimestampMs = sourceTimestampMs;
                newConv.appId = sourceAppId.empty() ? std::wstring(platformDisplayName(sourcePlatform)) : sourceAppId;
                newConv.windowHandle = sourceWindowHandle;
                newConv.canFocus = (sourceWindowHandle != 0 || !newConv.appId.empty());
                newConv.generation = (generation != 0) ? generation : nextGeneration_++;
                newConv.lastDeliveredUiaGeneration = generation;
                uiaLastStatus_ = UiaStatus::Ok;
                uiaLastReason_ = newConv.uiaReason;

                const std::wstring resolvedId = newConv.id;
                syncPollBaselineLocked(newConv);
                conversations_.push_back(std::move(newConv));
                sortAndTrimLocked();
                if (resolvedConversationIdOut) {
                    *resolvedConversationIdOut = resolvedId;
                }
                return true;
            }

            const bool sameConvSession =
                (conv->bodySource == BodySource::None) ||
                sameSessionIdentity(conv->sessionKey, conv->sender, cleanSessionKey, cleanSender);
            const bool sameBodyAsConv =
                sameConvSession && (conv->bodySource != BodySource::None) && (conv->body == sanitizedBody);
            const uint32_t prevConvObserved = sameConvSession ? conv->lastObservedUiaUnread : 0;
            uint32_t prevObserved = prevConvObserved;
            if (foundInPollBaseline && pollBaselineUnread > prevObserved) {
                prevObserved = pollBaselineUnread;
            }
            const bool isAuthoritativeUnreadDrop =
                (sameConvSession && result.unreadCount > 0 && prevObserved > 0 && result.unreadCount < prevObserved);

            // 同会话（flash -> flash）同正文权威未读回落：扣除本次闪烁占位增量而不删除已确认会话，
            // 同步下调 unreadCount / lastObservedUiaUnread 与去重/poll 基线，返回 false 不重复弹窗。
            if (sameBodyAsConv && isAuthoritativeUnreadDrop) {
                const int remainingPending = static_cast<int>(conv->pendingFlashGenerations.size());
                const int baseUnread = hadPlaceholderIncrement ? std::max(0, conv->unreadCount - 1) : conv->unreadCount;
                conv->unreadCount = std::min(baseUnread, static_cast<int>(result.unreadCount) + remainingPending);
                conv->lastObservedUiaUnread = result.unreadCount;
                conv->pendingLocalUnread = 0;
                conv->fallbackFlashCount = 0;
                if (!cleanSender.empty()) {
                    conv->sender = std::move(cleanSender);
                }
                if (!cleanSessionKey.empty()) {
                    conv->sessionKey = std::move(cleanSessionKey);
                }
                conv->flashCreatedPlaceholder = false;
                if (generation != 0 && generation > conv->lastDeliveredUiaGeneration) {
                    conv->lastDeliveredUiaGeneration = generation;
                }
                conv->uiaStatus = UiaStatus::Ok;
                conv->uiaReason = result.reason.empty()
                    ? std::wstring(uiaStatusDefaultReason(UiaStatus::Ok))
                    : sanitizeText(result.reason, 120);
                uiaLastStatus_ = UiaStatus::Ok;
                uiaLastReason_ = conv->uiaReason;

                syncDedupeLocked(*conv);
                syncPollBaselineLocked(*conv);
                return false;
            }

            conv->body = std::move(sanitizedBody);
            conv->bodySource = BodySource::Uia;
            if (!cleanSender.empty()) {
                conv->sender = std::move(cleanSender);
            }
            if (!cleanSessionKey.empty()) {
                conv->sessionKey = std::move(cleanSessionKey);
            }
            if (result.unreadCount > 0) {
                // 本次闪烁/空正文入队时 ingest() 已预先计入 1 条占位未读；
                // 拿到权威 result.unreadCount 后先扣除本次占位，再按真实增量入账，避免重复加本次占位。
                const int remainingPending = static_cast<int>(conv->pendingFlashGenerations.size());
                const int fallbackBefore = conv->fallbackFlashCount;
                const int baseUnread = hadPlaceholderIncrement ? std::max(0, conv->unreadCount - 1) : conv->unreadCount;
                const int observedDelta =
                    (result.unreadCount > prevObserved) ? static_cast<int>(result.unreadCount - prevObserved) : 0;
                int updatedUnread = baseUnread + observedDelta;
                if (sameConvSession && result.unreadCount < prevObserved) {
                    updatedUnread = std::min(updatedUnread, static_cast<int>(result.unreadCount) + remainingPending);
                }
                if (!foundInPollBaseline && sameConvSession) {
                    const int authoritativeFloor = static_cast<int>(result.unreadCount) + remainingPending;
                    if (fallbackBefore > 0) {
                        // 队列失败时已弹过通用回退提醒并保留占位。随后同一批闪烁的权威结果到达时，
                        // 以 UIA 当前观测为准合并回退占位，避免把已包含在权威计数里的消息再加一遍。
                        if (static_cast<int>(result.unreadCount) > baseUnread) {
                            // 权威值已高于原有残留占位，说明本次快照覆盖了回退消息，吸收旧占位。
                            updatedUnread = std::max(authoritativeFloor, updatedUnread - fallbackBefore);
                            conv->fallbackFlashCount = 0;
                        } else {
                            // 快照尚未追平回退消息时保留已通知的回退占位；
                            // 有效观测基线会把它计入，防止后续 poll/闪烁重复计数。
                            updatedUnread = std::max(updatedUnread, authoritativeFloor);
                        }
                    } else {
                        updatedUnread = std::max(updatedUnread, authoritativeFloor);
                    }
                } else if (updatedUnread == 0) {
                    updatedUnread = 1;
                }
                conv->unreadCount = std::min(updatedUnread, 999);
                conv->lastObservedUiaUnread = result.unreadCount;
                conv->pendingLocalUnread = 0;
            }
            conv->flashCreatedPlaceholder = false;
            if (generation != 0) {
                conv->lastDeliveredUiaGeneration = generation;
            }
            conv->uiaStatus = UiaStatus::Ok;
            conv->uiaReason = result.reason.empty()
                ? std::wstring(uiaStatusDefaultReason(UiaStatus::Ok))
                : sanitizeText(result.reason, 120);
            uiaLastStatus_ = UiaStatus::Ok;
            uiaLastReason_ = conv->uiaReason;

            syncDedupeLocked(*conv);
            // 跨通道同步（flash 先发、poll 后到）：将已通过闪烁 UIA 确认的消息同步到 poll 基线，
            // 防止下一轮 pollActiveWindows 对同一条消息再次创建会话与重复通知。
            syncPollBaselineLocked(*conv);
            if (resolvedConversationIdOut) {
                *resolvedConversationIdOut = conv->id;
            }
            return true;
        }
        // UIA claimed Ok but body sanitized to empty -> honestly degrade to uia_empty!
        erasePendingFlashGeneration(*conv, generation);
        conv->flashCreatedPlaceholder = false;
        conv->uiaStatus = UiaStatus::Empty;
        conv->uiaReason = std::wstring(uiaStatusDefaultReason(UiaStatus::Empty));
        uiaLastStatus_ = UiaStatus::Empty;
        uiaLastReason_ = conv->uiaReason;
        if (conv->bodySource == BodySource::None) {
            conv->body.clear();
        }
        return false;
    }

    // Non-Ok UIA probe: NEVER fabricate body; preserve Toast or already-verified UIA body if present
    erasePendingFlashGeneration(*conv, generation);
    conv->flashCreatedPlaceholder = false;
    conv->uiaStatus = (result.status == UiaStatus::Ok) ? UiaStatus::Empty : result.status;
    conv->uiaReason = result.reason.empty()
        ? std::wstring(uiaStatusDefaultReason(conv->uiaStatus))
        : sanitizeText(result.reason, 120);
    uiaLastStatus_ = conv->uiaStatus;
    uiaLastReason_ = conv->uiaReason;
    if (conv->bodySource == BodySource::None) {
        conv->body.clear();
    }
    return false;
}

bool ImAggregator::requestUiaProbeAsync(std::wstring_view conversationId, int64_t nowMs) {
    UiaProbeRequest req;
    int throttleMs = 1200;
    auto scheduleHonestFallbackLocked = [&](ImConversation* conv, uint64_t failedGen, UiaStatus status, std::wstring reason) {
        if (!conv) return;
        conv->uiaStatus = status;
        conv->uiaReason = std::move(reason);
        const bool hadPending =
            (failedGen != 0) ? erasePendingFlashGeneration(*conv, failedGen) : conv->pendingFlashVerification;
        if (hadPending) {
            if (failedGen == 0) {
                conv->fallbackFlashCount += static_cast<int>(conv->pendingFlashGenerations.size());
                conv->pendingFlashGenerations.clear();
                conv->pendingFlashCount = 0;
                conv->pendingFlashVerification = false;
            } else {
                conv->fallbackFlashCount += 1;
            }
            if (!conv->pendingFlashVerification) {
                conv->flashCreatedPlaceholder = false;
            }
            if (conv->bodySource == BodySource::None) {
                conv->body.clear();
            }
            if (std::ranges::find(pendingFallbackUpdates_, conv->id) == pendingFallbackUpdates_.end()) {
                pendingFallbackUpdates_.push_back(conv->id);
            }
        }
    };
    {
        std::lock_guard<std::mutex> lock(mu_);
        if (!config_.enabled || !config_.uiaReadBody) {
            uiaLastStatus_ = UiaStatus::Disabled;
            uiaLastReason_ = std::wstring(uiaStatusDefaultReason(UiaStatus::Disabled));
            scheduleHonestFallbackLocked(findConversationLocked(conversationId),
                                         0,
                                         UiaStatus::Disabled,
                                         uiaLastReason_);
            return false;
        }
        if (displayLocked_ || displayFullscreen_) {
            return false;
        }
        auto* conv = findConversationLocked(conversationId);
        if (!conv || !platformAllowsUiaProbe(conv->platform)) {
            scheduleHonestFallbackLocked(conv,
                                         0,
                                         UiaStatus::Unavailable,
                                         std::wstring(uiaStatusDefaultReason(UiaStatus::Unavailable)));
            return false;
        }
        req.platform = conv->platform;
        req.conversationId = conv->id;
        req.appId = conv->appId;
        req.windowTitle = conv->sender;
        req.windowHandle = conv->windowHandle;
        req.timeoutMs = config_.uiaTimeoutMs;
        req.generation = conv->generation;
        throttleMs = config_.uiaThrottleMs;
    }
    const uint64_t reqGen = req.generation;
    UiaStatus failStatus = UiaStatus::Throttled;
    bool queued = worker_.enqueue(std::move(req), nowMs, throttleMs, &failStatus);
    if (!queued) {
        std::lock_guard<std::mutex> lock(mu_);
        std::wstring reason = (failStatus == UiaStatus::Throttled)
                                  ? std::wstring(uiaStatusDefaultReason(UiaStatus::Throttled))
                                  : L"UIA 探测队列繁忙或已停止，已回退真实提醒";
        uiaLastStatus_ = failStatus;
        uiaLastReason_ = reason;
        scheduleHonestFallbackLocked(findConversationLocked(conversationId), reqGen, failStatus, std::move(reason));
    }
    return queued;
}

void ImAggregator::pollActiveWindows(int64_t nowMs) {
    ImConfig cfg;
    ActiveWindowScannerFn scanner;
    {
        std::lock_guard<std::mutex> lock(mu_);
        // 零功耗闲置与锁屏/全屏门控：未开启微信主动轮询或处于锁屏/全屏状态时立即返回，零桌面窗口扫描开销
        if (!config_.needsActiveWindowPolling() || displayLocked_ || displayFullscreen_) return;
        const int scanInterval = std::max(1500, config_.uiaThrottleMs);
        if (lastActiveScanMs_ > 0 && nowMs - lastActiveScanMs_ < scanInterval) return;
        lastActiveScanMs_ = nowMs;
        cfg = config_;
        scanner = windowScanner_;
        // 清理过期的活动窗口轮询基线（超过 2 分钟未再观测到的窗口）
        constexpr int64_t kActivePollTtlMs = wechat4::WeChatBaselineCache::kDefaultTtlMs;
        for (auto it = activePolls_.begin(); it != activePolls_.end();) {
            if (it->second.lastSeenMs > 0 && nowMs > 0 && (nowMs - it->second.lastSeenMs) > kActivePollTtlMs) {
                it = activePolls_.erase(it);
            } else {
                ++it;
            }
        }
    }
    pruneWeChatBaselineCache(nowMs);
    if (!scanner) {
        return;
    }

    const auto windows = scanner(cfg);
    for (const auto& w : windows) {
        if (w.platform == ImPlatform::Unknown || !cfg.isPlatformEnabled(w.platform) || w.windowHandle == 0) {
            continue;
        }
        std::wstring slotId = L"poll:" + std::wstring(platformKey(w.platform));
        {
            std::lock_guard<std::mutex> lock(mu_);
            auto& snap = activePolls_[slotId];
            snap.platform = w.platform;
            snap.windowHandle = w.windowHandle;
            snap.appId = std::wstring(platformKey(w.platform));
            snap.lastSeenMs = nowMs;
        }
        UiaProbeRequest req;
        req.platform = w.platform;
        req.conversationId = slotId;
        req.appId = std::wstring(platformKey(w.platform));
        req.windowTitle = w.title;
        req.windowHandle = w.windowHandle;
        req.timeoutMs = cfg.uiaTimeoutMs;
        req.generation = 0;
        worker_.enqueue(std::move(req), nowMs, std::max(1200, cfg.uiaThrottleMs));
    }
}

std::vector<std::wstring> ImAggregator::pollUiaUpdates() {
    std::vector<std::wstring> updatedIds;
    auto pushUnique = [&](const std::wstring& cid) {
        if (!cid.empty() && std::ranges::find(updatedIds, cid) == updatedIds.end()) {
            updatedIds.push_back(cid);
        }
    };
    {
        std::lock_guard<std::mutex> lock(mu_);
        for (const auto& cid : pendingFallbackUpdates_) {
            if (findConversationLocked(cid) != nullptr) {
                pushUnique(cid);
            }
        }
        pendingFallbackUpdates_.clear();
    }

    auto completed = worker_.drainCompleted();
    for (const auto& item : completed) {
        if (item.conversationId.starts_with(L"poll:")) {
            if (item.result.status == UiaStatus::Empty) {
                std::lock_guard<std::mutex> lock(mu_);
                if (auto it = activePolls_.find(item.conversationId); it != activePolls_.end()) {
                    // 所有未读均已读清零或会话消失时，重置 poll 与对话的 unread/lastObserved/dedupe 基线，
                    // 确保后续新未读周期同文消息正常通知且绝不累加旧未读。
                    const ImPlatform plat = it->second.platform;
                    const uintptr_t pollHwnd = it->second.windowHandle;
                    it->second.seeded = true;
                    it->second.lastSender.clear();
                    it->second.lastBody.clear();
                    it->second.lastSessionKey.clear();
                    it->second.lastUnread = 0;
                    it->second.lastObservedSessions.clear();
                    for (auto& c : conversations_) {
                        if (c.platform == plat && !c.pendingFlashVerification &&
                            (pollHwnd == 0 || c.windowHandle == 0 || c.windowHandle == pollHwnd)) {
                            c.unreadCount = 0;
                            c.lastObservedUiaUnread = 0;
                            c.pendingLocalUnread = 0;
                            c.fallbackFlashCount = 0;
                            std::erase_if(dedupeHistory_, [&](const auto& kv) { return kv.first == c.id; });
                        }
                    }
                }
                continue;
            }
            if (item.result.status != UiaStatus::Ok || !item.result.hasVerifiedBody) continue;

            // 多会话快照逐会话对账路径（微信 4.x 等提供完整有效未读会话列表的平台）：
            // 即使其他会话仍存在（poll 非 Empty），也能逐快照识别某个会话的消失/已读并清零该会话的 baseline/lastObserved/unread。
            if (item.result.hasSessionSnapshot) {
                std::vector<ImRawEvent> eventsToEmit;
                const int64_t nowEpochMs = std::chrono::duration_cast<std::chrono::milliseconds>(
                    std::chrono::system_clock::now().time_since_epoch()).count();
                {
                    std::lock_guard<std::mutex> lock(mu_);
                    if (!config_.enabled || !config_.uiaReadBody) continue;
                    auto it = activePolls_.find(item.conversationId);
                    if (it == activePolls_.end()) continue;
                    auto& snap = it->second;

                    // 先清洗本轮快照中的所有有效未读会话
                    std::vector<UiaProbeResult::ObservedSessionState> curSessions;
                    curSessions.reserve(item.result.observedSessions.size());
                    for (const auto& rawObs : item.result.observedSessions) {
                        std::wstring b = sanitizeText(rawObs.body, 240);
                        if (b.empty()) continue;
                        UiaProbeResult::ObservedSessionState cleanObs;
                        cleanObs.sessionKey = sanitizeText(rawObs.sessionKey, 160);
                        cleanObs.sender = sanitizeText(rawObs.sender, 80);
                        cleanObs.body = std::move(b);
                        cleanObs.unreadCount = rawObs.unreadCount;
                        curSessions.push_back(std::move(cleanObs));
                    }

                    // 逐会话对账：
                    // 1) 若既有会话已从当前有效未读快照中消失（或未读数降为 0），立即清零其未读与去重基线；
                    // 2) 若既有会话发生部分已读（观测未读数回落），同步下调 lastObservedUiaUnread、unreadCount 与去重基线，
                    //    确保后续未读回升（即便同文）能触发新通知并准确计数。
                    for (auto& c : conversations_) {
                        if (c.platform != snap.platform || c.pendingFlashVerification) continue;
                        if (snap.windowHandle != 0 && c.windowHandle != 0 && c.windowHandle != snap.windowHandle) {
                            continue;
                        }
                        auto obsIt = std::ranges::find_if(curSessions, [&](const auto& obs) {
                            return sameSessionIdentity(c.sessionKey, c.sender, obs.sessionKey, obs.sender);
                        });
                        if (obsIt == curSessions.end() && c.sessionKey.empty() &&
                            c.bodySource == BodySource::Toast) {
                            // 无 key 的 Toast 只能桥接到唯一同名会话；存在多个同名 wxid 时保持独立，
                            // 不猜测具体联系人，也不影响其余已带 key 的会话对账。
                            const auto* uniqueObs = static_cast<const UiaProbeResult::ObservedSessionState*>(nullptr);
                            int sameNameCount = 0;
                            for (const auto& obs : curSessions) {
                                if (!obs.sessionKey.empty() && sameSenderName(c.sender, obs.sender)) {
                                    uniqueObs = &obs;
                                    ++sameNameCount;
                                }
                            }
                            if (sameNameCount == 1) {
                                obsIt = std::ranges::find_if(curSessions, [&](const auto& obs) {
                                    return &obs == uniqueObs;
                                });
                            }
                        }
                        if (obsIt == curSessions.end() || obsIt->unreadCount == 0) {
                            c.unreadCount = 0;
                            c.lastObservedUiaUnread = 0;
                            std::erase_if(dedupeHistory_, [&](const auto& kv) { return kv.first == c.id; });
                        } else {
                            if (c.sessionKey.empty() && !obsIt->sessionKey.empty()) {
                                c.sessionKey = obsIt->sessionKey;
                                if (!obsIt->sender.empty()) {
                                    c.sender = obsIt->sender;
                                }
                                if (auto* d = findDedupeLocked(c.id)) {
                                    if (!c.sender.empty()) d->lastSender = c.sender;
                                }
                            }
                            const uint64_t effectiveSum = static_cast<uint64_t>(c.lastObservedUiaUnread) +
                                                          c.pendingLocalUnread +
                                                          static_cast<uint64_t>(std::max(0, c.fallbackFlashCount));
                            uint32_t effectivePrev = static_cast<uint32_t>(std::min<uint64_t>(effectiveSum, 999));
                            if (effectivePrev == 0 && c.bodySource == BodySource::Toast && c.unreadCount > 0) {
                                effectivePrev = static_cast<uint32_t>(std::min(c.unreadCount, 999));
                            }
                            if (obsIt->unreadCount > effectivePrev) {
                                // 权威值高于“已确认基线 + 本地待确认 Toast/回退”：保留新增量待发射，
                                // 但先把本地待确认计数并入已确认基线，避免重复计算同一批消息。
                                c.lastObservedUiaUnread = effectivePrev;
                            } else {
                                c.lastObservedUiaUnread = obsIt->unreadCount;
                                c.unreadCount = std::min(c.unreadCount, static_cast<int>(obsIt->unreadCount));
                            }
                            c.pendingLocalUnread = 0;
                            c.fallbackFlashCount = 0;
                            if (auto* d = findDedupeLocked(c.id)) {
                                d->lastUnread = std::min(obsIt->unreadCount, effectivePrev);
                            }
                        }
                    }

                    if (!snap.seeded) {
                        snap.seeded = true;
                        snap.lastObservedSessions = curSessions;
                        if (!curSessions.empty()) {
                            snap.lastSender = curSessions.front().sender;
                            snap.lastBody = curSessions.front().body;
                            snap.lastSessionKey = curSessions.front().sessionKey;
                            snap.lastUnread = curSessions.front().unreadCount;
                        } else {
                            snap.lastSender.clear();
                            snap.lastBody.clear();
                            snap.lastSessionKey.clear();
                            snap.lastUnread = 0;
                        }
                        uiaLastStatus_ = UiaStatus::Ok;
                        uiaLastReason_ = std::wstring(uiaStatusDefaultReason(UiaStatus::Ok));
                        continue;
                    }

                    // 闪烁交叉验证仍在途时抑制同窗口 poll 并发发射，避免与闪烁通道竞态重复通知
                    const bool flashPendingOnWindow = std::ranges::any_of(conversations_, [&](const ImConversation& c) {
                        return c.platform == snap.platform && c.pendingFlashVerification &&
                               (snap.windowHandle == 0 || c.windowHandle == 0 || c.windowHandle == snap.windowHandle);
                    });
                    if (flashPendingOnWindow) {
                        continue;
                    }

                    for (const auto& obs : curSessions) {
                        const UiaProbeResult::ObservedSessionState* prev = nullptr;
                        for (const auto& p : snap.lastObservedSessions) {
                            if (sameSessionIdentity(p.sessionKey, p.sender, obs.sessionKey, obs.sender)) {
                                prev = &p;
                                break;
                            }
                        }
                        const bool wasInPrev = (prev != nullptr);
                        const bool unreadIncreased =
                            (obs.unreadCount > 0 && (!wasInPrev || obs.unreadCount > prev->unreadCount));
                        const bool bodyChanged = (!wasInPrev || prev->body != obs.body);
                        const bool senderChanged =
                            (wasInPrev && !obs.sender.empty() && !prev->sender.empty() &&
                             toLowerCopy(prev->sender) != toLowerCopy(obs.sender));

                        if (wasInPrev && !bodyChanged && !unreadIncreased && !senderChanged) {
                            continue;
                        }
                        if (wasInPrev && !bodyChanged && !unreadIncreased && senderChanged) {
                            // 同 key 仅改名同文且未读未增加：仅刷新显示名，不累加未读、不触发重复提醒
                            for (auto& c : conversations_) {
                                if (c.platform == snap.platform &&
                                    sameSessionIdentity(c.sessionKey, c.sender, obs.sessionKey, obs.sender)) {
                                    c.sender = obs.sender;
                                    if (auto* d = findDedupeLocked(c.id)) {
                                        d->lastSender = obs.sender;
                                    }
                                }
                            }
                            continue;
                        }

                        // 跨通道指纹去重（若闪烁通道已通知过且未读未增加，刷新显示名后跳过）
                        bool alreadyNotified = false;
                        for (auto& c : conversations_) {
                            if (matchesNotifiedMessage(
                                    c, snap.platform, obs.sessionKey, obs.sender, obs.body, obs.unreadCount)) {
                                if (!obs.sender.empty() && c.sender != obs.sender) {
                                    c.sender = obs.sender;
                                    if (auto* d = findDedupeLocked(c.id)) {
                                        d->lastSender = obs.sender;
                                    }
                                }
                                alreadyNotified = true;
                                break;
                            }
                        }
                        if (alreadyNotified) {
                            continue;
                        }

                        ImRawEvent ev;
                        ev.platform = snap.platform;
                        ev.appId = snap.appId;
                        ev.appName = std::wstring(platformDisplayName(snap.platform));
                        ev.sender = obs.sender;
                        ev.toastBody = obs.body;
                        ev.windowHandle = snap.windowHandle;
                        ev.sessionKey = obs.sessionKey;
                        ev.observedUnread = obs.unreadCount;
                        if (obs.unreadCount > 0) {
                            if (!wasInPrev) {
                                ev.observedUnreadDelta = obs.unreadCount;
                            } else if (obs.unreadCount > prev->unreadCount) {
                                ev.observedUnreadDelta = obs.unreadCount - prev->unreadCount;
                            }
                        }
                        ev.timestampMs = nowEpochMs;
                        eventsToEmit.push_back(std::move(ev));
                    }

                    snap.lastObservedSessions = std::move(curSessions);
                    if (!snap.lastObservedSessions.empty()) {
                        snap.lastSender = snap.lastObservedSessions.front().sender;
                        snap.lastBody = snap.lastObservedSessions.front().body;
                        snap.lastSessionKey = snap.lastObservedSessions.front().sessionKey;
                        snap.lastUnread = snap.lastObservedSessions.front().unreadCount;
                    } else {
                        snap.lastSender.clear();
                        snap.lastBody.clear();
                        snap.lastSessionKey.clear();
                        snap.lastUnread = 0;
                    }
                }
                for (const auto& ev : eventsToEmit) {
                    auto ing = ingest(ev);
                    if (ing.accepted && !ing.conversationId.empty()) {
                        std::lock_guard<std::mutex> lock(mu_);
                        if (auto* conv = findConversationLocked(ing.conversationId)) {
                            conv->bodySource = BodySource::Uia;
                            conv->uiaStatus = UiaStatus::Ok;
                            conv->uiaReason = std::wstring(uiaStatusDefaultReason(UiaStatus::Ok));
                            uiaLastStatus_ = UiaStatus::Ok;
                            uiaLastReason_ = conv->uiaReason;
                        }
                        if (ing.shouldPopup) {
                            pushUnique(ing.conversationId);
                        }
                    }
                }
                continue;
            }

            std::wstring body = sanitizeText(item.result.body, 240);
            if (body.empty()) continue;
            std::wstring sender = sanitizeText(item.result.sender, 80);
            std::wstring sessionKey = sanitizeText(item.result.sessionKey, 160);
            const uint32_t observedUnread = item.result.unreadCount;
            ImRawEvent ev;
            bool shouldEmit = false;
            {
                std::lock_guard<std::mutex> lock(mu_);
                if (!config_.enabled || !config_.uiaReadBody) continue;
                auto it = activePolls_.find(item.conversationId);
                if (it == activePolls_.end()) continue;
                auto& snap = it->second;
                if (!snap.seeded) {
                    // 首次扫描仅建立当前画面基线，避免把旧消息弹窗轰炸用户
                    snap.seeded = true;
                    snap.lastSender = sender;
                    snap.lastBody = body;
                    snap.lastSessionKey = sessionKey;
                    snap.lastUnread = observedUnread;
                    uiaLastStatus_ = UiaStatus::Ok;
                    uiaLastReason_ = std::wstring(uiaStatusDefaultReason(UiaStatus::Ok));
                    continue;
                }
                // 闪烁交叉验证仍在途时抑制同窗口 poll 并发发射，避免与闪烁通道竞态重复通知
                const bool flashPendingOnWindow = std::ranges::any_of(conversations_, [&](const ImConversation& c) {
                    return c.platform == snap.platform && c.pendingFlashVerification &&
                           (snap.windowHandle == 0 || c.windowHandle == 0 || c.windowHandle == snap.windowHandle);
                });
                if (flashPendingOnWindow) {
                    continue;
                }
                const bool sameIdentity =
                    sameSessionIdentity(snap.lastSessionKey, snap.lastSender, sessionKey, sender);
                const bool unreadIncreased = (observedUnread > 0 && observedUnread > snap.lastUnread);
                const bool unreadDecreased = (sameIdentity && observedUnread < snap.lastUnread);
                const bool senderChanged =
                    (!sender.empty() && !snap.lastSender.empty() && toLowerCopy(snap.lastSender) != toLowerCopy(sender));
                if (unreadDecreased) {
                    snap.lastUnread = observedUnread;
                    for (auto& c : conversations_) {
                        if (c.platform != snap.platform || c.pendingFlashVerification) continue;
                        if (snap.windowHandle != 0 && c.windowHandle != 0 && c.windowHandle != snap.windowHandle) {
                            continue;
                        }
                        if (!sameSessionIdentity(c.sessionKey, c.sender, sessionKey, sender)) continue;
                        if (observedUnread == 0) {
                            c.unreadCount = 0;
                            c.lastObservedUiaUnread = 0;
                            c.pendingLocalUnread = 0;
                            c.fallbackFlashCount = 0;
                            std::erase_if(dedupeHistory_, [&](const auto& kv) { return kv.first == c.id; });
                        } else if (c.lastObservedUiaUnread > observedUnread ||
                                   c.unreadCount > static_cast<int>(observedUnread)) {
                            c.lastObservedUiaUnread = observedUnread;
                            c.pendingLocalUnread = 0;
                            c.fallbackFlashCount = 0;
                            c.unreadCount = std::min(c.unreadCount, static_cast<int>(observedUnread));
                            if (auto* d = findDedupeLocked(c.id)) {
                                if (d->lastUnread > observedUnread) {
                                    d->lastUnread = observedUnread;
                                }
                            }
                        }
                    }
                }
                const bool sameAsLastPoll =
                    sameIdentity && (snap.lastBody == body) && !unreadIncreased && !senderChanged;
                if (sameAsLastPoll) continue;

                // 同 key 仅改名同文且未读未增加：仅刷新显示名与基线，不累加未读、不触发重复提醒
                const bool renameOnly =
                    sameIdentity && (snap.lastBody == body) && !unreadIncreased && senderChanged;
                if (renameOnly) {
                    snap.lastSender = sender;
                    for (auto& c : conversations_) {
                        if (c.platform == snap.platform &&
                            sameSessionIdentity(c.sessionKey, c.sender, sessionKey, sender)) {
                            c.sender = sender;
                            if (auto* d = findDedupeLocked(c.id)) {
                                d->lastSender = sender;
                            }
                        }
                    }
                    continue;
                }

                // 跨通道指纹去重：若闪烁通道已通过 UIA 通知过相同的 (sessionKey, body) 且未读未增加，刷新显示名与基线并跳过
                bool alreadyNotified = false;
                for (auto& c : conversations_) {
                    if (matchesNotifiedMessage(c, snap.platform, sessionKey, sender, body, observedUnread)) {
                        if (!sender.empty() && c.sender != sender) {
                            c.sender = sender;
                            if (auto* d = findDedupeLocked(c.id)) {
                                d->lastSender = sender;
                            }
                        }
                        alreadyNotified = true;
                        break;
                    }
                }
                if (alreadyNotified) {
                    snap.lastSender = sender;
                    snap.lastBody = body;
                    snap.lastSessionKey = sessionKey;
                    snap.lastUnread = observedUnread;
                    continue;
                }

                const uint32_t prevSnapUnread = snap.lastUnread;
                snap.lastSender = sender;
                snap.lastBody = body;
                snap.lastSessionKey = sessionKey;
                snap.lastUnread = observedUnread;
                ev.platform = snap.platform;
                ev.appId = snap.appId;
                ev.appName = std::wstring(platformDisplayName(snap.platform));
                ev.sender = sender;
                ev.toastBody = body;
                ev.windowHandle = snap.windowHandle;
                ev.sessionKey = sessionKey;
                ev.observedUnread = observedUnread;
                if (observedUnread > 0) {
                    if (!sameIdentity) {
                        ev.observedUnreadDelta = observedUnread;
                    } else if (observedUnread > prevSnapUnread) {
                        ev.observedUnreadDelta = observedUnread - prevSnapUnread;
                    }
                }
                ev.timestampMs = std::chrono::duration_cast<std::chrono::milliseconds>(
                    std::chrono::system_clock::now().time_since_epoch()).count();
                shouldEmit = true;
            }
            if (shouldEmit) {
                auto ing = ingest(ev);
                if (ing.accepted && !ing.conversationId.empty()) {
                    std::lock_guard<std::mutex> lock(mu_);
                    if (auto* conv = findConversationLocked(ing.conversationId)) {
                        conv->bodySource = BodySource::Uia;
                        conv->uiaStatus = UiaStatus::Ok;
                        conv->uiaReason = std::wstring(uiaStatusDefaultReason(UiaStatus::Ok));
                        if (!sessionKey.empty()) {
                            conv->sessionKey = sessionKey;
                        }
                        if (observedUnread > 0) {
                            conv->lastObservedUiaUnread = observedUnread;
                        }
                    }
                    uiaLastStatus_ = UiaStatus::Ok;
                    uiaLastReason_ = std::wstring(uiaStatusDefaultReason(UiaStatus::Ok));
                    if (ing.shouldPopup) pushUnique(ing.conversationId);
                }
            }
            continue;
        }
        bool wasPendingFlash = false;
        {
            std::lock_guard<std::mutex> lock(mu_);
            if (auto* conv = findConversationLocked(item.conversationId)) {
                if (item.generation != 0) {
                    wasPendingFlash =
                        std::ranges::find(conv->pendingFlashGenerations, item.generation) !=
                        conv->pendingFlashGenerations.end();
                } else {
                    wasPendingFlash = conv->pendingFlashVerification;
                }
            }
        }
        const bool isVerifiedNonEmpty =
            (item.result.status == UiaStatus::Ok && item.result.hasVerifiedBody &&
             !sanitizeText(item.result.body, 240).empty());
        std::wstring resolvedConversationId = item.conversationId;
        if (applyUiaResultImpl(item.conversationId, item.generation, item.result, &resolvedConversationId)) {
            pushUnique(resolvedConversationId);
        } else if (wasPendingFlash && !item.result.suppressed && !isVerifiedNonEmpty) {
            // UIA 不可用/超时/拒绝访问时，对已延迟的微信闪烁事件按真实状态回退触发提醒（绝不伪造正文）
            pushUnique(item.conversationId);
        }
    }
    return updatedIds;
}

size_t ImAggregator::pollUiaResults() {
    return pollUiaUpdates().size();
}

void ImAggregator::stopWorker() {
#ifdef _WIN32
    wechat4::AccessibilityGate::instance().cancelPending();
#endif
    worker_.stop();
#ifdef _WIN32
    wechat4::AccessibilityGate::instance().restore();
#endif
}

bool ImAggregator::markRead(std::wstring_view conversationId) {
    std::lock_guard<std::mutex> lock(mu_);
    auto* conv = findConversationLocked(conversationId);
    if (!conv) return false;
    conv->unreadCount = 0;
    conv->lastObservedUiaUnread = 0;
    conv->pendingLocalUnread = 0;
    conv->fallbackFlashCount = 0;
    resetConversationDedupBaselineLocked(conv->platform, conv->id, conv->sessionKey, conv->sender);
    return true;
}

size_t ImAggregator::markPlatformRead(ImPlatform platform) {
    if (platform == ImPlatform::Unknown) return 0;
    std::lock_guard<std::mutex> lock(mu_);
    size_t cleared = 0;
    for (auto& conv : conversations_) {
        if (conv.platform != platform) continue;
        if (conv.unreadCount > 0 || conv.pendingFlashVerification || conv.fallbackFlashCount > 0) {
            ++cleared;
        }
        conv.unreadCount = 0;
        conv.lastObservedUiaUnread = 0;
        conv.pendingLocalUnread = 0;
        conv.fallbackFlashCount = 0;
        conv.pendingFlashVerification = false;
        conv.pendingFlashGenerations.clear();
        resetConversationDedupBaselineLocked(conv.platform, conv.id, conv.sessionKey, conv.sender);
    }
    return cleared;
}

bool ImAggregator::dismiss(std::wstring_view conversationId) {
    std::lock_guard<std::mutex> lock(mu_);
    auto it = std::ranges::find_if(conversations_, [&](const ImConversation& c) {
        return c.id == conversationId;
    });
    if (it == conversations_.end()) return false;
    resetConversationDedupBaselineLocked(it->platform, it->id, it->sessionKey, it->sender);
    conversations_.erase(it);
    return true;
}

void ImAggregator::dismissAll() {
    std::lock_guard<std::mutex> lock(mu_);
    conversations_.clear();
    dedupeHistory_.clear();
    for (auto& kv : activePolls_) {
        kv.second.lastSender.clear();
        kv.second.lastBody.clear();
        kv.second.lastSessionKey.clear();
        kv.second.lastUnread = 0;
        kv.second.lastObservedSessions.clear();
    }
}

FocusResult ImAggregator::focusConversation(std::wstring_view conversationId) {
    uintptr_t hwnd = 0;
    std::wstring appId;
    std::wstring sessionKey;
    std::wstring sender;
    ImPlatform platform = ImPlatform::Unknown;
    WindowFocusFn fn;
    {
        std::lock_guard<std::mutex> lock(mu_);
        auto* conv = findConversationLocked(conversationId);
        if (!conv) {
            return {false, L"未找到目标会话"};
        }
        hwnd = conv->windowHandle;
        appId = conv->appId;
        sessionKey = conv->sessionKey;
        sender = conv->sender;
        platform = conv->platform;
        fn = focusFn_;
        conv->unreadCount = 0;
        conv->lastObservedUiaUnread = 0;
        conv->pendingLocalUnread = 0;
        conv->fallbackFlashCount = 0;
        resetConversationDedupBaselineLocked(conv->platform, conv->id, conv->sessionKey, conv->sender);
    }
    if (!fn) {
        return {false, L"窗口跳回能力不可用"};
    }
    try {
        FocusResult res = fn(hwnd, appId, platform);
#ifdef _WIN32
        if (res.success && platform == ImPlatform::WeChat) {
            const std::wstring targetRow = !sessionKey.empty() ? sessionKey : sender;
            if (!targetRow.empty() && targetRow != platformDisplayName(ImPlatform::WeChat)) {
                HWND wxHwnd = reinterpret_cast<HWND>(hwnd);
                if (!wxHwnd || !IsWindow(wxHwnd) || !IsWindowVisible(wxHwnd)) {
                    WindowSearchCtx ctx{ImPlatform::WeChat, toLowerCopy(appId), nullptr};
                    EnumWindows(findImWindowProc, reinterpret_cast<LPARAM>(&ctx));
                    wxHwnd = ctx.found;
                }
                if (wxHwnd && IsWindow(wxHwnd) && IsWindowVisible(wxHwnd)) {
                    ScopedCoInit coInit(COINIT_MULTITHREADED);
                    ComPtr<IUIAutomation> automation;
                    HRESULT hr = CoCreateInstance(
                        __uuidof(CUIAutomation8),
                        nullptr,
                        CLSCTX_INPROC_SERVER,
                        __uuidof(IUIAutomation),
                        reinterpret_cast<void**>(automation.put()));
                    if (FAILED(hr) || !automation) {
                        hr = CoCreateInstance(
                            __uuidof(CUIAutomation),
                            nullptr,
                            CLSCTX_INPROC_SERVER,
                            __uuidof(IUIAutomation),
                            reinterpret_cast<void**>(automation.put()));
                    }
                    if (SUCCEEDED(hr) && automation) {
                        wechat4::jumpToWeChat4Session(automation.get(), wxHwnd, targetRow);
                    }
                }
            }
        }
#endif
        return res;
    } catch (...) {
        return {false, L"跳回目标窗口失败"};
    }
}

FocusResult ImAggregator::focusByAppOrId(std::wstring_view idOrApp) {
    std::wstring matchedId;
    {
        std::lock_guard<std::mutex> lock(mu_);
        for (const auto& c : conversations_) {
            if (c.id == idOrApp || toLowerCopy(c.appId) == toLowerCopy(idOrApp) ||
                toLowerCopy(c.platformKey) == toLowerCopy(idOrApp)) {
                matchedId = c.id;
                break;
            }
        }
    }
    if (!matchedId.empty()) {
        return focusConversation(matchedId);
    }
    return {false, L"未找到匹配的 IM 会话"};
}

std::optional<ImConversation> ImAggregator::findConversation(std::wstring_view conversationId) const {
    std::lock_guard<std::mutex> lock(mu_);
    for (const auto& c : conversations_) {
        if (c.id == conversationId) return c;
    }
    return std::nullopt;
}

ImSnapshot ImAggregator::snapshot() const {
    std::lock_guard<std::mutex> lock(mu_);
    ImSnapshot snap;
    snap.config = config_;
    snap.uiaLastStatus = uiaLastStatus_;
    snap.uiaLastReason = uiaLastReason_;
    snap.conversations = conversations_;
    for (const auto& c : conversations_) {
        snap.totalUnread += std::max(0, c.unreadCount);
    }
    return snap;
}

void ImAggregator::setUiaProbeFn(UiaProbeFn fn) {
    worker_.setProbeFn(std::move(fn));
}

void ImAggregator::setWindowFocusFn(WindowFocusFn fn) {
    std::lock_guard<std::mutex> lock(mu_);
    focusFn_ = std::move(fn);
}

void ImAggregator::setActiveWindowScannerFn(ActiveWindowScannerFn fn) {
    std::lock_guard<std::mutex> lock(mu_);
    windowScanner_ = std::move(fn);
}

// ---- Three-state settings.json compatibility ----

ImSettingsLoadResult loadImConfigFromSettingsFile(const std::filesystem::path& settingsPath) {
    ImSettingsLoadResult res;
    res.config.normalize();

    std::error_code ec;
    if (settingsPath.empty() || !std::filesystem::exists(settingsPath, ec)) {
        // State 1: Clean install
        res.ok = true;
        res.corrupted = false;
        return res;
    }

    auto size = std::filesystem::file_size(settingsPath, ec);
    if (ec || size == 0 || size > 16 * 1024 * 1024) {
        res.ok = false;
        res.corrupted = true;
        res.error = L"settings.json 读取失败，原文件已保留";
        return res;
    }

    std::ifstream ifs(settingsPath, std::ios::binary);
    std::string raw(static_cast<size_t>(size), '\0');
    if (!ifs.read(raw.data(), static_cast<std::streamsize>(size))) {
        res.ok = false;
        res.corrupted = true;
        res.error = L"settings.json 读取失败，原文件已保留";
        return res;
    }

    JsonNode root;
    MiniJsonParser parser(raw);
    if (!parser.parse(root) || root.type != JsonNode::Type::Object) {
        // State 3: Corrupted settings.json — preserve original bytes untouched
        res.ok = false;
        res.corrupted = true;
        res.error = L"settings.json 读取失败，原文件已保留";
        return res;
    }

    auto getBool = [](const std::map<std::string, JsonNode>& obj, const std::string& key, bool fallback) {
        auto it = obj.find(key);
        if (it != obj.end() && it->second.type == JsonNode::Type::Bool) return it->second.boolVal;
        return fallback;
    };
    auto getInt = [](const std::map<std::string, JsonNode>& obj, const std::string& key, int fallback) {
        auto it = obj.find(key);
        if (it != obj.end() && it->second.type == JsonNode::Type::Number) return static_cast<int>(it->second.numVal);
        return fallback;
    };

    auto itIm = root.objVal.find("ImAggregator");
    if (itIm != root.objVal.end() && itIm->second.type == JsonNode::Type::Object) {
        const auto& im = itIm->second.objVal;
        res.config.enabled = getBool(im, "enabled", res.config.enabled);
        res.config.uiaReadBody = getBool(im, "uiaReadBody", res.config.uiaReadBody);
        res.config.wechat = getBool(im, "wechat", res.config.wechat);
        res.config.qq = getBool(im, "qq", res.config.qq);
        res.config.discord = getBool(im, "discord", res.config.discord);
        res.config.telegram = getBool(im, "telegram", res.config.telegram);
        res.config.dingtalk = getBool(im, "dingtalk", res.config.dingtalk);
        res.config.feishu = getBool(im, "feishu", res.config.feishu);
        res.config.wecom = getBool(im, "wecom", res.config.wecom);
        res.config.dedupeWindowSeconds = getInt(im, "dedupeWindowSeconds", res.config.dedupeWindowSeconds);
        res.config.uiaTimeoutMs = getInt(im, "uiaTimeoutMs", res.config.uiaTimeoutMs);
        res.config.uiaThrottleMs = getInt(im, "uiaThrottleMs", res.config.uiaThrottleMs);
        res.config.maxConversations = getInt(im, "maxConversations", res.config.maxConversations);
    } else {
        // State 2: Upgrade from 5.6.2 (no ImAggregator object, migrate legacy *MessageHintsEnabled)
        res.migratedFromLegacy = true;
        res.config.wechat = getBool(root.objVal, "WeChatMessageHintsEnabled", res.config.wechat);
        res.config.wecom = getBool(root.objVal, "WeComMessageHintsEnabled", res.config.wecom);
        res.config.feishu = getBool(root.objVal, "FeishuMessageHintsEnabled", res.config.feishu);
        res.config.dingtalk = getBool(root.objVal, "DingTalkMessageHintsEnabled", res.config.dingtalk);
    }

    res.config.normalize();
    res.ok = true;
    res.corrupted = false;
    return res;
}

bool saveImConfigToSettingsFile(const std::filesystem::path& settingsPath, const ImConfig& config, std::wstring* errorOut) {
    if (settingsPath.empty()) return false;
    ImConfig normalized = config;
    normalized.normalize();

    JsonNode root;
    root.type = JsonNode::Type::Object;

    std::error_code ec;
    if (std::filesystem::exists(settingsPath, ec)) {
        auto size = std::filesystem::file_size(settingsPath, ec);
        if (ec || size == 0 || size > 16 * 1024 * 1024) {
            if (errorOut) *errorOut = L"设置文件异常，原文件已保留";
            return false;
        }
        std::ifstream ifs(settingsPath, std::ios::binary);
        std::string raw(static_cast<size_t>(size), '\0');
        if (!ifs.read(raw.data(), static_cast<std::streamsize>(size))) {
            if (errorOut) *errorOut = L"设置文件异常，原文件已保留";
            return false;
        }
        MiniJsonParser parser(raw);
        if (!parser.parse(root) || root.type != JsonNode::Type::Object) {
            if (errorOut) *errorOut = L"设置文件异常，原文件已保留";
            return false;
        }
    }

    auto makeBool = [](bool v) {
        JsonNode n;
        n.type = JsonNode::Type::Bool;
        n.boolVal = v;
        return n;
    };
    auto makeNum = [](double v) {
        JsonNode n;
        n.type = JsonNode::Type::Number;
        n.numVal = v;
        return n;
    };

    JsonNode imObj;
    imObj.type = JsonNode::Type::Object;
    imObj.objVal["enabled"] = makeBool(normalized.enabled);
    imObj.objVal["uiaReadBody"] = makeBool(normalized.uiaReadBody);
    imObj.objVal["wechat"] = makeBool(normalized.wechat);
    imObj.objVal["qq"] = makeBool(normalized.qq);
    imObj.objVal["discord"] = makeBool(normalized.discord);
    imObj.objVal["telegram"] = makeBool(normalized.telegram);
    imObj.objVal["dingtalk"] = makeBool(normalized.dingtalk);
    imObj.objVal["feishu"] = makeBool(normalized.feishu);
    imObj.objVal["wecom"] = makeBool(normalized.wecom);
    imObj.objVal["dedupeWindowSeconds"] = makeNum(normalized.dedupeWindowSeconds);
    imObj.objVal["uiaTimeoutMs"] = makeNum(normalized.uiaTimeoutMs);
    imObj.objVal["uiaThrottleMs"] = makeNum(normalized.uiaThrottleMs);
    imObj.objVal["maxConversations"] = makeNum(normalized.maxConversations);

    root.objVal["ImAggregator"] = std::move(imObj);
    root.objVal["WeChatMessageHintsEnabled"] = makeBool(normalized.wechat);
    root.objVal["WeComMessageHintsEnabled"] = makeBool(normalized.wecom);
    root.objVal["FeishuMessageHintsEnabled"] = makeBool(normalized.feishu);
    root.objVal["DingTalkMessageHintsEnabled"] = makeBool(normalized.dingtalk);

    if (settingsPath.has_parent_path()) {
        std::filesystem::create_directories(settingsPath.parent_path(), ec);
    }

    auto tmpPath = settingsPath;
    tmpPath += L".im.tmp";
    {
        std::ofstream ofs(tmpPath, std::ios::binary | std::ios::trunc);
        if (!ofs) {
            if (errorOut) *errorOut = L"无法创建临时设置文件";
            return false;
        }
        std::string payload = serializeJson(root);
        ofs.write(payload.data(), static_cast<std::streamsize>(payload.size()));
        ofs.flush();
        if (!ofs) {
            if (errorOut) *errorOut = L"写入临时设置文件失败";
            return false;
        }
    }
    std::filesystem::rename(tmpPath, settingsPath, ec);
    if (ec) {
        std::filesystem::remove(tmpPath, ec);
        if (errorOut) *errorOut = L"替换设置文件失败，原文件已保留";
        return false;
    }
    return true;
}

bool syncFlatImToggle(ImConfig& config, std::wstring_view flatKey, bool value) noexcept {
    if (flatKey == L"WeChatMessageHintsEnabled") {
        config.wechat = value;
        return true;
    }
    if (flatKey == L"WeComMessageHintsEnabled") {
        config.wecom = value;
        return true;
    }
    if (flatKey == L"FeishuMessageHintsEnabled") {
        config.feishu = value;
        return true;
    }
    if (flatKey == L"DingTalkMessageHintsEnabled") {
        config.dingtalk = value;
        return true;
    }
    return false;
}

bool applyFlatImToggleToSettingsFile(const std::filesystem::path& settingsPath,
                                     std::wstring_view flatKey,
                                     bool value,
                                     ImConfig* updatedConfigOut,
                                     std::wstring* errorOut) {
    auto loaded = loadImConfigFromSettingsFile(settingsPath);
    if (!loaded.ok || loaded.corrupted) {
        if (errorOut) *errorOut = loaded.error;
        return false;
    }
    if (!syncFlatImToggle(loaded.config, flatKey, value)) {
        if (errorOut) *errorOut = L"不支持的扁平 IM 开关字段";
        return false;
    }
    loaded.config.normalize();
    if (!saveImConfigToSettingsFile(settingsPath, loaded.config, errorOut)) {
        return false;
    }
    if (updatedConfigOut) {
        *updatedConfigOut = loaded.config;
    }
    return true;
}

} // namespace island::im
