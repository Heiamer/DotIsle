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
        if ((ch >= 0x00 && ch < 0x20) || ch == 0x7F) {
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
    if (IsIconic(hwnd) || !IsWindowVisible(hwnd)) {
        result.status = UiaStatus::WindowMinimized;
        result.reason = std::wstring(uiaStatusDefaultReason(UiaStatus::WindowMinimized));
        return result;
    }

    const auto start = std::chrono::steady_clock::now();
    const int budgetMs = std::clamp(request.timeoutMs, 50, 2000);

    ComPtr<IUIAutomation> automation;
    HRESULT hr = CoCreateInstance(
        __uuidof(CUIAutomation),
        nullptr,
        CLSCTX_INPROC_SERVER,
        __uuidof(IUIAutomation),
        reinterpret_cast<void**>(automation.put()));
    if (FAILED(hr) || !automation) {
        result.status = (hr == E_ACCESSDENIED) ? UiaStatus::AccessDenied : UiaStatus::Unavailable;
        result.reason = std::wstring(uiaStatusDefaultReason(result.status));
        return result;
    }

    ComPtr<IUIAutomationElement> root;
    hr = automation->ElementFromHandle(hwnd, root.put());
    if (FAILED(hr) || !root) {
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

    VARIANT varTextType{};
    varTextType.vt = VT_I4;
    varTextType.lVal = UIA_TextControlTypeId;
    ComPtr<IUIAutomationCondition> cond;
    hr = automation->CreatePropertyCondition(UIA_ControlTypePropertyId, varTextType, cond.put());
    if (FAILED(hr) || !cond) {
        result.status = UiaStatus::Unavailable;
        result.reason = std::wstring(uiaStatusDefaultReason(UiaStatus::Unavailable));
        return result;
    }

    ComPtr<IUIAutomationElementArray> elements;
    hr = root->FindAll(TreeScope_Descendants, cond.get(), elements.put());
    if (FAILED(hr) || !elements) {
        result.status = (hr == E_ACCESSDENIED) ? UiaStatus::AccessDenied : UiaStatus::Empty;
        result.reason = std::wstring(uiaStatusDefaultReason(result.status));
        return result;
    }

    int length = 0;
    if (FAILED(elements->get_Length(&length)) || length <= 0) {
        result.status = UiaStatus::Empty;
        result.reason = std::wstring(uiaStatusDefaultReason(UiaStatus::Empty));
        return result;
    }

    const int maxScan = std::min(length, 256);
    std::wstring lastCandidate;
    const std::wstring platformNameLower = toLowerCopy(platformDisplayName(request.platform));
    const std::wstring winTitleLower = toLowerCopy(sanitizeText(request.windowTitle, 120));

    // Walk from the end to prioritize the most recent message text in chat lists
    for (int i = maxScan - 1; i >= 0; --i) {
        if (elapsedMs() >= budgetMs) {
            result.status = UiaStatus::Timeout;
            result.reason = std::wstring(uiaStatusDefaultReason(UiaStatus::Timeout));
            result.body.clear();
            result.hasVerifiedBody = false;
            return result;
        }
        ComPtr<IUIAutomationElement> elem;
        if (FAILED(elements->GetElement(i, elem.put())) || !elem) continue;
        ScopedBstr name;
        if (FAILED(elem->get_CurrentName(name.put())) || !name.get()) continue;
        std::wstring text = sanitizeText(name.view(), 240);
        if (text.size() < 2 || isUnreadNoiseText(text)) continue;
        std::wstring lower = toLowerCopy(text);
        if (lower == platformNameLower || (!winTitleLower.empty() && lower == winTitleLower)) continue;
        lastCandidate = std::move(text);
        break;
    }

    if (lastCandidate.empty()) {
        result.status = UiaStatus::Empty;
        result.reason = std::wstring(uiaStatusDefaultReason(UiaStatus::Empty));
        result.hasVerifiedBody = false;
        return result;
    }

    result.status = UiaStatus::Ok;
    result.body = std::move(lastCandidate);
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
    std::thread thread;

    explicit Impl(UiaProbeFn fn) : probeFn(std::move(fn)) {}

    void loop() {
#ifdef _WIN32
        ScopedCoInit coInit(COINIT_MULTITHREADED);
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
    if (impl_->running) return;
    impl_->stopping = false;
    impl_->running = true;
    impl_->thread = std::thread([this]() { impl_->loop(); });
}

void UiaWorker::stop() {
    std::thread toJoin;
    {
        std::lock_guard<std::mutex> lock(impl_->mu);
        if (!impl_->running) return;
        impl_->stopping = true;
        impl_->pending.clear();
        toJoin = std::move(impl_->thread);
        impl_->running = false;
    }
    impl_->cv.notify_all();
    if (toJoin.joinable()) {
        toJoin.join();
    }
}

bool UiaWorker::enqueue(UiaProbeRequest request, int64_t nowMs, int throttleMs) {
    std::lock_guard<std::mutex> lock(impl_->mu);
    auto it = impl_->lastProbeByConv.find(request.conversationId);
    if (it != impl_->lastProbeByConv.end() && nowMs > 0 && nowMs - it->second < throttleMs) {
        return false;
    }
    if (impl_->pending.size() >= 16) {
        return false;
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
    : focusFn_(std::move(focusFn)), worker_(std::move(uiaProbe)) {
    config_.normalize();
}

ImAggregator::~ImAggregator() {
    worker_.stop();
}

void ImAggregator::configure(const ImConfig& config) {
    std::lock_guard<std::mutex> lock(mu_);
    config_ = config;
    config_.normalize();
    if (!config_.uiaReadBody) {
        uiaLastStatus_ = UiaStatus::Disabled;
        uiaLastReason_ = std::wstring(uiaStatusDefaultReason(UiaStatus::Disabled));
    }
    sortAndTrimLocked();
}

ImConfig ImAggregator::config() const {
    std::lock_guard<std::mutex> lock(mu_);
    return config_;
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

    const std::wstring sender = extractSenderFromMetadata(platform, event.sender, event.windowTitle);
    const std::wstring cleanBody = sanitizeText(event.toastBody, 240);
    const std::wstring cleanAppId = sanitizeText(event.appId, 160);
    const std::wstring convId = std::wstring(platformKey(platform)) + L":" + toLowerCopy(sender);

    const int64_t dedupeWindowMs = static_cast<int64_t>(config_.dedupeWindowSeconds) * 1000LL;
    auto* dedupe = findDedupeLocked(convId);
    if (dedupe != nullptr) {
        const int64_t delta = std::abs(event.timestampMs - dedupe->lastTimestampMs);
        if (delta <= dedupeWindowMs && dedupe->lastBody == cleanBody) {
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
        }
    } else {
        if (dedupeHistory_.size() >= 128) {
            dedupeHistory_.erase(dedupeHistory_.begin());
        }
        dedupeHistory_.push_back({convId, DedupeRecord{cleanBody, event.timestampMs}});
    }

    const uint64_t gen = nextGeneration_++;
    auto* existing = findConversationLocked(convId);
    if (existing == nullptr) {
        ImConversation conv;
        conv.id = convId;
        conv.platform = platform;
        conv.platformKey = std::wstring(platformKey(platform));
        conv.platformName = std::wstring(platformDisplayName(platform));
        conv.sender = sender;
        if (!cleanBody.empty()) {
            conv.body = cleanBody;
            conv.bodySource = BodySource::Toast;
        } else {
            conv.body.clear();
            conv.bodySource = BodySource::None;
        }
        conv.uiaStatus = config_.uiaReadBody ? UiaStatus::Unavailable : UiaStatus::Disabled;
        conv.uiaReason = std::wstring(uiaStatusDefaultReason(conv.uiaStatus));
        conv.unreadCount = 1;
        conv.lastTimestampMs = event.timestampMs;
        conv.appId = cleanAppId.empty() ? std::wstring(platformDisplayName(platform)) : cleanAppId;
        conv.windowHandle = event.windowHandle;
        conv.canFocus = (event.windowHandle != 0 || !conv.appId.empty());
        conv.generation = gen;
        conversations_.push_back(std::move(conv));
    } else {
        existing->unreadCount = std::min(existing->unreadCount + 1, 999);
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
            }
        }
    }

    sortAndTrimLocked();

    res.accepted = true;
    res.deduplicated = false;
    res.shouldPopup = true;
    res.shouldProbeUia = config_.uiaReadBody && cleanBody.empty();
    res.conversationId = convId;
    res.generation = gen;
    return res;
}

bool ImAggregator::applyUiaResult(std::wstring_view conversationId, uint64_t generation, const UiaProbeResult& result) {
    std::lock_guard<std::mutex> lock(mu_);
    auto* conv = findConversationLocked(conversationId);
    if (!conv) return false;
    if (generation != 0 && conv->generation > generation) {
        return false; // Stale async UIA result
    }

    if (!config_.uiaReadBody) {
        conv->uiaStatus = UiaStatus::Disabled;
        conv->uiaReason = std::wstring(uiaStatusDefaultReason(UiaStatus::Disabled));
        uiaLastStatus_ = UiaStatus::Disabled;
        uiaLastReason_ = conv->uiaReason;
        return false;
    }

    // Strict zero-fabrication rule: ONLY accept verified non-empty sanitized UIA body when status == Ok
    if (result.status == UiaStatus::Ok && result.hasVerifiedBody) {
        std::wstring sanitizedBody = sanitizeText(result.body, 240);
        if (!sanitizedBody.empty()) {
            conv->body = std::move(sanitizedBody);
            conv->bodySource = BodySource::Uia;
            if (!result.sender.empty()) {
                std::wstring cleanSender = sanitizeText(result.sender, 80);
                if (!cleanSender.empty()) conv->sender = std::move(cleanSender);
            }
            conv->uiaStatus = UiaStatus::Ok;
            conv->uiaReason = result.reason.empty()
                ? std::wstring(uiaStatusDefaultReason(UiaStatus::Ok))
                : sanitizeText(result.reason, 120);
            uiaLastStatus_ = UiaStatus::Ok;
            uiaLastReason_ = conv->uiaReason;
            return true;
        }
        // UIA claimed Ok but body sanitized to empty -> honestly degrade to uia_empty!
        conv->uiaStatus = UiaStatus::Empty;
        conv->uiaReason = std::wstring(uiaStatusDefaultReason(UiaStatus::Empty));
        uiaLastStatus_ = UiaStatus::Empty;
        uiaLastReason_ = conv->uiaReason;
        if (conv->bodySource != BodySource::Toast) {
            conv->body.clear();
            conv->bodySource = BodySource::None;
        }
        return false;
    }

    // Non-Ok UIA probe: NEVER fabricate body; keep Toast metadata if already present, else strictly empty
    conv->uiaStatus = (result.status == UiaStatus::Ok) ? UiaStatus::Empty : result.status;
    conv->uiaReason = result.reason.empty()
        ? std::wstring(uiaStatusDefaultReason(conv->uiaStatus))
        : sanitizeText(result.reason, 120);
    uiaLastStatus_ = conv->uiaStatus;
    uiaLastReason_ = conv->uiaReason;
    if (conv->bodySource != BodySource::Toast) {
        conv->body.clear();
        conv->bodySource = BodySource::None;
    }
    return false;
}

bool ImAggregator::requestUiaProbeAsync(std::wstring_view conversationId, int64_t nowMs) {
    UiaProbeRequest req;
    int throttleMs = 1200;
    {
        std::lock_guard<std::mutex> lock(mu_);
        if (!config_.enabled || !config_.uiaReadBody) {
            uiaLastStatus_ = UiaStatus::Disabled;
            uiaLastReason_ = std::wstring(uiaStatusDefaultReason(UiaStatus::Disabled));
            return false;
        }
        auto* conv = findConversationLocked(conversationId);
        if (!conv) return false;
        req.platform = conv->platform;
        req.conversationId = conv->id;
        req.appId = conv->appId;
        req.windowTitle = conv->sender;
        req.windowHandle = conv->windowHandle;
        req.timeoutMs = config_.uiaTimeoutMs;
        req.generation = conv->generation;
        throttleMs = config_.uiaThrottleMs;
    }
    bool queued = worker_.enqueue(std::move(req), nowMs, throttleMs);
    if (!queued) {
        std::lock_guard<std::mutex> lock(mu_);
        if (auto* conv = findConversationLocked(conversationId)) {
            conv->uiaStatus = UiaStatus::Throttled;
            conv->uiaReason = std::wstring(uiaStatusDefaultReason(UiaStatus::Throttled));
        }
        uiaLastStatus_ = UiaStatus::Throttled;
        uiaLastReason_ = std::wstring(uiaStatusDefaultReason(UiaStatus::Throttled));
    }
    return queued;
}

size_t ImAggregator::pollUiaResults() {
    auto completed = worker_.drainCompleted();
    size_t applied = 0;
    for (const auto& item : completed) {
        if (applyUiaResult(item.conversationId, item.generation, item.result)) {
            ++applied;
        }
    }
    return applied;
}

void ImAggregator::stopWorker() {
    worker_.stop();
}

bool ImAggregator::markRead(std::wstring_view conversationId) {
    std::lock_guard<std::mutex> lock(mu_);
    auto* conv = findConversationLocked(conversationId);
    if (!conv) return false;
    conv->unreadCount = 0;
    return true;
}

bool ImAggregator::dismiss(std::wstring_view conversationId) {
    std::lock_guard<std::mutex> lock(mu_);
    auto it = std::ranges::find_if(conversations_, [&](const ImConversation& c) {
        return c.id == conversationId;
    });
    if (it == conversations_.end()) return false;
    conversations_.erase(it);
    return true;
}

void ImAggregator::dismissAll() {
    std::lock_guard<std::mutex> lock(mu_);
    conversations_.clear();
}

FocusResult ImAggregator::focusConversation(std::wstring_view conversationId) {
    uintptr_t hwnd = 0;
    std::wstring appId;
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
        platform = conv->platform;
        fn = focusFn_;
        conv->unreadCount = 0;
    }
    if (!fn) {
        return {false, L"窗口跳回能力不可用"};
    }
    try {
        return fn(hwnd, appId, platform);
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

} // namespace island::im
