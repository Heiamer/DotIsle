#pragma once

// DotIsle 原生 AI 会话钩子核心（纯 C++23 跨平台头文件）
// 职责：
// 1. 严格解析 AI 会话钩子 JSON 载荷（UTF-8 校验、UTF-16 代理对解码、节点/容器/解码字节配额防护）；
// 2. 完整保留 AskUserQuestion 原始 tool_input、全部问题/选项与 multiSelect，合并回传 updatedInput；
// 3. 管理多挂起审批队列、按 tool_use_id / 工具摘要精确匹配消解、子代理 agent_id 隔离、Stop/SessionEnd 语义区分；
// 4. 管理上下文压缩状态切换与 10 分钟陈旧运行黄灯降级（内部 lastActivitySec 严格单调采用真实到达时间）。

#include "ai_session.h"
#include "ai_session_routing.h"
#include "json_escape.h"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <initializer_list>
#include <map>
#include <optional>
#include <sstream>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

namespace island::ai_session::hooks {

inline constexpr int64_t kMinValidEpochSec = 1577836800LL; // 2020-01-01T00:00:00Z
inline constexpr int64_t kMaxValidEpochSec = 4102444800LL; // 2100-01-01T00:00:00Z
inline constexpr int64_t kMaxFutureSkewSec = 300LL;
inline constexpr int64_t kDefaultStaleThresholdSec = 600LL;  // 10 分钟无新心跳/事件 -> 黄灯降级
inline constexpr int64_t kDefaultStaleRetentionSec = 1800LL; // 30 分钟后彻底清理陈旧会话
inline constexpr int64_t kDefaultApprovalTimeoutSec = 300LL; // 5 分钟审批超时安全交还终端
inline constexpr int64_t kMaxApprovalTimeoutSec = 600LL;     // 审批挂起上限 10 分钟，避免长连接长期占死槽位
inline constexpr int64_t kMaxHttpReadTotalMs = 10000LL;      // 单次 HTTP 请求总读取超时 10 秒，防慢速连接耗尽槽位
inline constexpr size_t kMaxHookPayloadBytes = 4 * 1024 * 1024;
inline constexpr size_t kMaxHookResponseWireBytes = 262144; // 256 KiB：与 Win32 命名管道出站缓冲一致，确保单次原子写入内核缓冲
inline constexpr size_t kMaxJsonNodes = 16384;
inline constexpr size_t kMaxJsonContainerElements = 4096;
inline constexpr size_t kMaxJsonDecodedStringBytes = 2 * 1024 * 1024;
inline constexpr int kMaxJsonDepth = 32;
inline constexpr size_t kMaxConcurrentHookClients = 32;
inline constexpr size_t kMaxQuestionItems = 32;
inline constexpr size_t kMaxQuestionOptions = 64;
inline constexpr size_t kMaxToolNameBytes = 64;
inline constexpr size_t kMaxProjectBytes = 80;
inline constexpr size_t kMaxDisplayPromptBytes = 256;

enum class HookEventKind {
    Unknown,
    PreToolUse,
    PermissionRequest,
    BeforeTool,
    PostToolUse,
    PostToolUseFailure,
    Stop,
    SubagentStop,
    UserPromptSubmit,
    PreCompact,
    PostCompact,
    SessionEnd,
    Heartbeat,
};

enum class FreshnessState {
    Invalid,
    Active,
    StaleDegraded,
    Expired,
};

inline std::string toLowerAscii(std::string_view s) {
    std::string out;
    out.reserve(s.size());
    for (unsigned char ch : s) {
        out.push_back(static_cast<char>(std::tolower(ch)));
    }
    return out;
}

inline std::string trimAscii(std::string_view s) {
    size_t start = 0;
    while (start < s.size() && std::isspace(static_cast<unsigned char>(s[start]))) ++start;
    size_t end = s.size();
    while (end > start && std::isspace(static_cast<unsigned char>(s[end - 1]))) --end;
    return std::string(s.substr(start, end - start));
}

inline std::string sanitizeId(std::string_view raw) {
    std::string out;
    out.reserve(std::min<size_t>(raw.size(), 96));
    for (unsigned char c : raw) {
        if (std::isalnum(c) || c == '-' || c == '_' || c == ':' || c == '.') {
            out.push_back(static_cast<char>(c));
        }
        if (out.size() >= 96) break;
    }
    return out;
}

/// 严格校验 RFC 3629 UTF-8（拒绝过长编码、孤立/成对代理码点 U+D800..U+DFFF、超 U+10FFFF 与非法原始字节）。
inline bool isValidUtf8(std::string_view s) {
    size_t i = 0;
    const size_t n = s.size();
    while (i < n) {
        unsigned char c0 = static_cast<unsigned char>(s[i]);
        if (c0 < 0x80u) {
            ++i;
            continue;
        }
        if (c0 >= 0xC2u && c0 <= 0xDFu) {
            if (i + 1 >= n) return false;
            unsigned char c1 = static_cast<unsigned char>(s[i + 1]);
            if ((c1 & 0xC0u) != 0x80u) return false;
            i += 2;
            continue;
        }
        if (c0 >= 0xE0u && c0 <= 0xEFu) {
            if (i + 2 >= n) return false;
            unsigned char c1 = static_cast<unsigned char>(s[i + 1]);
            unsigned char c2 = static_cast<unsigned char>(s[i + 2]);
            if ((c1 & 0xC0u) != 0x80u || (c2 & 0xC0u) != 0x80u) return false;
            if (c0 == 0xE0u && c1 < 0xA0u) return false; // overlong
            if (c0 == 0xEDu && c1 >= 0xA0u) return false; // UTF-16 surrogates U+D800..U+DFFF
            i += 3;
            continue;
        }
        if (c0 >= 0xF0u && c0 <= 0xF4u) {
            if (i + 3 >= n) return false;
            unsigned char c1 = static_cast<unsigned char>(s[i + 1]);
            unsigned char c2 = static_cast<unsigned char>(s[i + 2]);
            unsigned char c3 = static_cast<unsigned char>(s[i + 3]);
            if ((c1 & 0xC0u) != 0x80u || (c2 & 0xC0u) != 0x80u || (c3 & 0xC0u) != 0x80u) return false;
            if (c0 == 0xF0u && c1 < 0x90u) return false; // overlong
            if (c0 == 0xF4u && c1 > 0x8Fu) return false; // > U+10FFFF
            i += 4;
            continue;
        }
        return false;
    }
    return true;
}

inline void appendUtf8CodePoint(std::string& out, uint32_t cp) {
    if (cp < 0x80u) {
        out.push_back(static_cast<char>(cp));
    } else if (cp < 0x800u) {
        out.push_back(static_cast<char>(0xC0u | (cp >> 6)));
        out.push_back(static_cast<char>(0x80u | (cp & 0x3Fu)));
    } else if (cp < 0x10000u) {
        out.push_back(static_cast<char>(0xE0u | (cp >> 12)));
        out.push_back(static_cast<char>(0x80u | ((cp >> 6) & 0x3Fu)));
        out.push_back(static_cast<char>(0x80u | (cp & 0x3Fu)));
    } else {
        out.push_back(static_cast<char>(0xF0u | (cp >> 18)));
        out.push_back(static_cast<char>(0x80u | ((cp >> 12) & 0x3Fu)));
        out.push_back(static_cast<char>(0x80u | ((cp >> 6) & 0x3Fu)));
        out.push_back(static_cast<char>(0x80u | (cp & 0x3Fu)));
    }
}

/// 按 RFC 8259 解码 JSON 字符串字面量（从起始双引号开始）：
/// - 正确合并 UTF-16 高低代理对（\uD800..\uDBFF 后紧跟 \uDC00..\uDFFF）为标准 4 字节 UTF-8；
/// - 严格拒绝孤立高代理项、孤立低代理项、截断或非法十六进制转义，返回 std::nullopt。
inline std::optional<std::string> decodeJsonStringLiteral(std::string_view src, size_t& pos) {
    if (pos >= src.size() || src[pos] != '"') return std::nullopt;
    ++pos;
    auto parseHex4 = [&](uint32_t& outUnit) -> bool {
        if (pos + 4 > src.size()) return false;
        uint32_t code = 0;
        for (int i = 0; i < 4; ++i) {
            const char h = src[pos++];
            code <<= 4;
            if (h >= '0' && h <= '9') code |= static_cast<uint32_t>(h - '0');
            else if (h >= 'a' && h <= 'f') code |= static_cast<uint32_t>(h - 'a' + 10);
            else if (h >= 'A' && h <= 'F') code |= static_cast<uint32_t>(h - 'A' + 10);
            else return false;
        }
        outUnit = code;
        return true;
    };

    std::string out;
    while (pos < src.size()) {
        const char c = src[pos++];
        if (c == '"') return out;
        if (static_cast<unsigned char>(c) < 0x20u) return std::nullopt;
        if (c == '\\') {
            if (pos >= src.size()) return std::nullopt;
            const char e = src[pos++];
            switch (e) {
            case '"': out.push_back('"'); break;
            case '\\': out.push_back('\\'); break;
            case '/': out.push_back('/'); break;
            case 'b': out.push_back('\b'); break;
            case 'f': out.push_back('\f'); break;
            case 'n': out.push_back('\n'); break;
            case 'r': out.push_back('\r'); break;
            case 't': out.push_back('\t'); break;
            case 'u': {
                uint32_t code = 0;
                if (!parseHex4(code)) return std::nullopt;
                if (code >= 0xD800u && code <= 0xDBFFu) {
                    // 高代理项后必须紧跟 \uYYYY 低代理项
                    if (pos + 2 > src.size() || src[pos] != '\\' || src[pos + 1] != 'u') {
                        return std::nullopt;
                    }
                    pos += 2;
                    uint32_t low = 0;
                    if (!parseHex4(low) || low < 0xDC00u || low > 0xDFFFu) {
                        return std::nullopt;
                    }
                    const uint32_t cp = 0x10000u + ((code - 0xD800u) << 10) + (low - 0xDC00u);
                    appendUtf8CodePoint(out, cp);
                } else if (code >= 0xDC00u && code <= 0xDFFFu) {
                    // 拒绝孤立低代理项
                    return std::nullopt;
                } else {
                    appendUtf8CodePoint(out, code);
                }
                break;
            }
            default:
                return std::nullopt;
            }
        } else {
            out.push_back(c);
        }
    }
    return std::nullopt;
}

/// 过滤非法 UTF-8 字节后按 UTF-8 字符边界安全截断文本（仅用于 UI 展示，绝不用于 wire 协议键值）。
inline std::string truncateUtf8Safe(std::string_view s, size_t maxBytes, std::string_view ellipsis = "...") {
    if (maxBytes == 0) return {};

    // 先将输入规范为合法 UTF-8 序列（跳过非法字节）
    std::string clean;
    clean.reserve(std::min<size_t>(s.size(), maxBytes + 4));
    size_t i = 0;
    const size_t n = s.size();
    bool truncated = false;
    const bool useEllipsis = !ellipsis.empty() && maxBytes > ellipsis.size();
    const size_t budget = useEllipsis ? (maxBytes - ellipsis.size()) : maxBytes;

    // 第一遍判断合法 UTF-8 总字节数是否超出 maxBytes
    std::string sanitized;
    sanitized.reserve(s.size());
    while (i < n) {
        unsigned char c0 = static_cast<unsigned char>(s[i]);
        size_t len = 0;
        if (c0 < 0x80u) {
            len = 1;
        } else if (c0 >= 0xC2u && c0 <= 0xDFu && i + 1 < n &&
                   (static_cast<unsigned char>(s[i + 1]) & 0xC0u) == 0x80u) {
            len = 2;
        } else if (c0 >= 0xE0u && c0 <= 0xEFu && i + 2 < n) {
            unsigned char c1 = static_cast<unsigned char>(s[i + 1]);
            unsigned char c2 = static_cast<unsigned char>(s[i + 2]);
            if ((c1 & 0xC0u) == 0x80u && (c2 & 0xC0u) == 0x80u &&
                !(c0 == 0xE0u && c1 < 0xA0u) && !(c0 == 0xEDu && c1 >= 0xA0u)) {
                len = 3;
            }
        } else if (c0 >= 0xF0u && c0 <= 0xF4u && i + 3 < n) {
            unsigned char c1 = static_cast<unsigned char>(s[i + 1]);
            unsigned char c2 = static_cast<unsigned char>(s[i + 2]);
            unsigned char c3 = static_cast<unsigned char>(s[i + 3]);
            if ((c1 & 0xC0u) == 0x80u && (c2 & 0xC0u) == 0x80u && (c3 & 0xC0u) == 0x80u &&
                !(c0 == 0xF0u && c1 < 0x90u) && !(c0 == 0xF4u && c1 > 0x8Fu)) {
                len = 4;
            }
        }
        if (len > 0) {
            sanitized.append(s.substr(i, len));
            i += len;
        } else {
            ++i; // 跳过非法原始字节
        }
    }

    if (sanitized.size() <= maxBytes) return sanitized;

    size_t pos = 0;
    while (pos < sanitized.size()) {
        unsigned char c0 = static_cast<unsigned char>(sanitized[pos]);
        size_t len = (c0 < 0x80u) ? 1 : ((c0 & 0xE0u) == 0xC0u ? 2 : ((c0 & 0xF0u) == 0xE0u ? 3 : 4));
        if (clean.size() + len > budget) {
            truncated = true;
            break;
        }
        clean.append(sanitized, pos, len);
        pos += len;
    }
    if (truncated && useEllipsis) clean.append(ellipsis);
    return clean;
}

inline std::string jsonEscape(std::string_view s) {
    return island::json_util::jsonEscape(s);
}

inline std::string projectBaseName(std::string_view cwd) {
    while (!cwd.empty() && (cwd.back() == '/' || cwd.back() == '\\')) cwd.remove_suffix(1);
    if (cwd.empty()) return {};
    auto slash = cwd.find_last_of("/\\");
    return truncateUtf8Safe(slash == std::string_view::npos ? cwd : cwd.substr(slash + 1), kMaxProjectBytes);
}

// ---------- 严格轻量 UTF-8 JSON 解析与无损序列化器（带节点/容器/字节配额防护） ----------

struct JsonNode {
    enum class Type { Null, Bool, Number, String, Array, Object };
    Type type = Type::Null;
    bool boolVal = false;
    double numVal = 0.0;
    std::string rawNumber;
    std::string strVal;
    std::vector<JsonNode> arrVal;
    std::map<std::string, JsonNode> objVal;

    const JsonNode* get(std::string_view key) const {
        if (type != Type::Object) return nullptr;
        auto it = objVal.find(std::string(key));
        return it == objVal.end() ? nullptr : &it->second;
    }
    std::optional<std::string> str(std::string_view key) const {
        const auto* n = get(key);
        if (!n || n->type != Type::String) return std::nullopt;
        return n->strVal;
    }
    std::optional<double> num(std::string_view key) const {
        const auto* n = get(key);
        if (!n || n->type != Type::Number) return std::nullopt;
        return n->numVal;
    }
    std::optional<bool> flag(std::string_view key) const {
        const auto* n = get(key);
        if (!n || n->type != Type::Bool) return std::nullopt;
        return n->boolVal;
    }
};

inline void serializeJsonInto(const JsonNode& node, std::string& out) {
    switch (node.type) {
    case JsonNode::Type::Null:
        out += "null";
        break;
    case JsonNode::Type::Bool:
        out += node.boolVal ? "true" : "false";
        break;
    case JsonNode::Type::Number:
        if (!node.rawNumber.empty()) {
            out += node.rawNumber;
        } else {
            char buf[64]{};
            std::snprintf(buf, sizeof(buf), "%.17g", node.numVal);
            out += buf;
        }
        break;
    case JsonNode::Type::String:
        out.push_back('"');
        out += jsonEscape(node.strVal);
        out.push_back('"');
        break;
    case JsonNode::Type::Array:
        out.push_back('[');
        for (size_t i = 0; i < node.arrVal.size(); ++i) {
            if (i > 0) out.push_back(',');
            serializeJsonInto(node.arrVal[i], out);
        }
        out.push_back(']');
        break;
    case JsonNode::Type::Object:
        out.push_back('{');
        bool first = true;
        for (const auto& [k, v] : node.objVal) {
            if (!first) out.push_back(',');
            first = false;
            out.push_back('"');
            out += jsonEscape(k);
            out += "\":";
            serializeJsonInto(v, out);
        }
        out.push_back('}');
        break;
    }
}

inline std::string serializeJson(const JsonNode& node) {
    std::string out;
    out.reserve(256);
    serializeJsonInto(node, out);
    return out;
}

class JsonParser {
public:
    explicit JsonParser(std::string_view input) : src_(input) {}

    std::optional<JsonNode> parse() {
        skipWs();
        auto val = parseValue(0);
        if (!val) return std::nullopt;
        skipWs();
        if (pos_ != src_.size()) return std::nullopt;
        return val;
    }

private:
    std::string_view src_;
    size_t pos_ = 0;
    size_t nodeCount_ = 0;
    size_t decodedStringBytes_ = 0;

    bool consumeNodeQuota() {
        if (++nodeCount_ > kMaxJsonNodes) return false;
        return true;
    }

    void skipWs() {
        while (pos_ < src_.size() &&
               (src_[pos_] == ' ' || src_[pos_] == '\t' || src_[pos_] == '\r' || src_[pos_] == '\n')) {
            ++pos_;
        }
    }

    static std::optional<uint16_t> parseHex4(std::string_view src, size_t& pos) {
        if (pos + 4 > src.size()) return std::nullopt;
        uint16_t code = 0;
        for (int i = 0; i < 4; ++i) {
            char h = src[pos++];
            code <<= 4;
            if (h >= '0' && h <= '9') code |= static_cast<uint16_t>(h - '0');
            else if (h >= 'a' && h <= 'f') code |= static_cast<uint16_t>(h - 'a' + 10);
            else if (h >= 'A' && h <= 'F') code |= static_cast<uint16_t>(h - 'A' + 10);
            else return std::nullopt;
        }
        return code;
    }

    std::optional<JsonNode> parseValue(int depth) {
        if (depth > kMaxJsonDepth || pos_ >= src_.size()) return std::nullopt;
        if (!consumeNodeQuota()) return std::nullopt;
        skipWs();
        if (pos_ >= src_.size()) return std::nullopt;
        char c = src_[pos_];
        if (c == '{') return parseObject(depth + 1);
        if (c == '[') return parseArray(depth + 1);
        if (c == '"') {
            auto s = parseString();
            if (!s) return std::nullopt;
            JsonNode n;
            n.type = JsonNode::Type::String;
            n.strVal = std::move(*s);
            return n;
        }
        if (c == 't' && src_.substr(pos_, 4) == "true") {
            pos_ += 4;
            JsonNode n;
            n.type = JsonNode::Type::Bool;
            n.boolVal = true;
            return n;
        }
        if (c == 'f' && src_.substr(pos_, 5) == "false") {
            pos_ += 5;
            JsonNode n;
            n.type = JsonNode::Type::Bool;
            n.boolVal = false;
            return n;
        }
        if (c == 'n' && src_.substr(pos_, 4) == "null") {
            pos_ += 4;
            return JsonNode{};
        }
        if (c == '-' || (c >= '0' && c <= '9')) return parseNumber();
        return std::nullopt;
    }

    std::optional<std::string> parseString() {
        if (pos_ >= src_.size() || src_[pos_] != '"') return std::nullopt;
        ++pos_;
        std::string out;
        while (pos_ < src_.size()) {
            char c = src_[pos_++];
            if (c == '"') {
                decodedStringBytes_ += out.size();
                if (decodedStringBytes_ > kMaxJsonDecodedStringBytes) return std::nullopt;
                return out;
            }
            if (static_cast<unsigned char>(c) < 0x20u) return std::nullopt;
            if (c == '\\') {
                if (pos_ >= src_.size()) return std::nullopt;
                char e = src_[pos_++];
                switch (e) {
                case '"': out.push_back('"'); break;
                case '\\': out.push_back('\\'); break;
                case '/': out.push_back('/'); break;
                case 'b': out.push_back('\b'); break;
                case 'f': out.push_back('\f'); break;
                case 'n': out.push_back('\n'); break;
                case 'r': out.push_back('\r'); break;
                case 't': out.push_back('\t'); break;
                case 'u': {
                    auto u1 = parseHex4(src_, pos_);
                    if (!u1) return std::nullopt;
                    uint32_t cp = *u1;
                    if (cp >= 0xD800u && cp <= 0xDBFFu) {
                        // 必须紧跟低代理 \uDC00..\uDFFF
                        if (pos_ + 6 > src_.size() || src_[pos_] != '\\' || src_[pos_ + 1] != 'u') {
                            return std::nullopt;
                        }
                        pos_ += 2;
                        auto u2 = parseHex4(src_, pos_);
                        if (!u2 || *u2 < 0xDC00u || *u2 > 0xDFFFu) return std::nullopt;
                        cp = 0x10000u + ((cp - 0xD800u) << 10) + (static_cast<uint32_t>(*u2) - 0xDC00u);
                    } else if (cp >= 0xDC00u && cp <= 0xDFFFu) {
                        // 拒绝孤立低代理
                        return std::nullopt;
                    }
                    appendUtf8CodePoint(out, cp);
                    break;
                }
                default: return std::nullopt;
                }
            } else {
                out.push_back(c);
            }
            if (decodedStringBytes_ + out.size() > kMaxJsonDecodedStringBytes) return std::nullopt;
        }
        return std::nullopt;
    }

    std::optional<JsonNode> parseNumber() {
        size_t start = pos_;
        if (src_[pos_] == '-') ++pos_;
        if (pos_ >= src_.size() || !std::isdigit(static_cast<unsigned char>(src_[pos_]))) return std::nullopt;
        while (pos_ < src_.size() && std::isdigit(static_cast<unsigned char>(src_[pos_]))) ++pos_;
        if (pos_ < src_.size() && src_[pos_] == '.') {
            ++pos_;
            if (pos_ >= src_.size() || !std::isdigit(static_cast<unsigned char>(src_[pos_]))) return std::nullopt;
            while (pos_ < src_.size() && std::isdigit(static_cast<unsigned char>(src_[pos_]))) ++pos_;
        }
        if (pos_ < src_.size() && (src_[pos_] == 'e' || src_[pos_] == 'E')) {
            ++pos_;
            if (pos_ < src_.size() && (src_[pos_] == '+' || src_[pos_] == '-')) ++pos_;
            if (pos_ >= src_.size() || !std::isdigit(static_cast<unsigned char>(src_[pos_]))) return std::nullopt;
            while (pos_ < src_.size() && std::isdigit(static_cast<unsigned char>(src_[pos_]))) ++pos_;
        }
        std::string token(src_.substr(start, pos_ - start));
        char* endPtr = nullptr;
        double val = std::strtod(token.c_str(), &endPtr);
        if (!endPtr || *endPtr != '\0' || !std::isfinite(val)) return std::nullopt;
        JsonNode n;
        n.type = JsonNode::Type::Number;
        n.numVal = val;
        n.rawNumber = std::move(token);
        return n;
    }

    std::optional<JsonNode> parseArray(int depth) {
        ++pos_;
        JsonNode arr;
        arr.type = JsonNode::Type::Array;
        skipWs();
        if (pos_ < src_.size() && src_[pos_] == ']') {
            ++pos_;
            return arr;
        }
        while (pos_ < src_.size()) {
            if (arr.arrVal.size() >= kMaxJsonContainerElements) return std::nullopt;
            auto elem = parseValue(depth);
            if (!elem) return std::nullopt;
            arr.arrVal.push_back(std::move(*elem));
            skipWs();
            if (pos_ >= src_.size()) return std::nullopt;
            if (src_[pos_] == ']') {
                ++pos_;
                return arr;
            }
            if (src_[pos_] != ',') return std::nullopt;
            ++pos_;
        }
        return std::nullopt;
    }

    std::optional<JsonNode> parseObject(int depth) {
        ++pos_;
        JsonNode obj;
        obj.type = JsonNode::Type::Object;
        skipWs();
        if (pos_ < src_.size() && src_[pos_] == '}') {
            ++pos_;
            return obj;
        }
        while (pos_ < src_.size()) {
            if (obj.objVal.size() >= kMaxJsonContainerElements) return std::nullopt;
            skipWs();
            auto key = parseString();
            if (!key) return std::nullopt;
            skipWs();
            if (pos_ >= src_.size() || src_[pos_] != ':') return std::nullopt;
            ++pos_;
            auto val = parseValue(depth);
            if (!val) return std::nullopt;
            obj.objVal[std::move(*key)] = std::move(*val);
            skipWs();
            if (pos_ >= src_.size()) return std::nullopt;
            if (src_[pos_] == '}') {
                ++pos_;
                return obj;
            }
            if (src_[pos_] != ',') return std::nullopt;
            ++pos_;
        }
        return std::nullopt;
    }
};

inline std::optional<JsonNode> parseJson(std::string_view text) {
    if (text.empty() || text.size() > kMaxHookPayloadBytes) return std::nullopt;
    if (!isValidUtf8(text)) return std::nullopt;
    JsonParser parser(text);
    return parser.parse();
}

inline HookEventKind classifyHookEvent(std::string_view eventName) {
    const std::string lower = toLowerAscii(trimAscii(eventName));
    if (lower == "pretooluse" || lower == "pre_tool_use") return HookEventKind::PreToolUse;
    if (lower == "permissionrequest" || lower == "permission_request") return HookEventKind::PermissionRequest;
    if (lower == "beforetool" || lower == "before_tool") return HookEventKind::BeforeTool;
    if (lower == "posttooluse" || lower == "post_tool_use" || lower == "aftertool" || lower == "after_tool") {
        return HookEventKind::PostToolUse;
    }
    if (lower == "posttoolusefailure" || lower == "post_tool_use_failure") {
        return HookEventKind::PostToolUseFailure;
    }
    if (lower == "stop" || lower == "turncomplete" || lower == "turn_complete") return HookEventKind::Stop;
    if (lower == "subagentstop" || lower == "subagent_stop") return HookEventKind::SubagentStop;
    if (lower == "userpromptsubmit" || lower == "user_prompt_submit") return HookEventKind::UserPromptSubmit;
    if (lower == "precompact" || lower == "pre_compact" || lower == "compacting") return HookEventKind::PreCompact;
    if (lower == "postcompact" || lower == "post_compact" || lower == "compactcomplete" || lower == "compact_complete") {
        return HookEventKind::PostCompact;
    }
    if (lower == "sessionend" || lower == "session_end") return HookEventKind::SessionEnd;
    if (lower == "heartbeat" || lower == "notification" || lower == "progress" || lower == "sessionstart" ||
        lower == "session_start") {
        return HookEventKind::Heartbeat;
    }
    return HookEventKind::Unknown;
}

inline bool isAskUserToolName(std::string_view toolName) {
    const std::string lower = toLowerAscii(trimAscii(toolName));
    return lower == "askuserquestion" || lower == "ask_user_question" || lower == "ask_question";
}

inline bool isHandoffOrCancelAction(std::string_view action) {
    return routing::isHandoffOrCancelVerb(action);
}

inline bool isRunningLikeStatus(SessionStatus status) {
    return status == SessionStatus::Running || status == SessionStatus::Thinking ||
           status == SessionStatus::ToolUse || status == SessionStatus::Compacting;
}

/// 严格评估运行中会话的真实时间新鲜度：
/// - 绝不伪造时间戳或将缺失时间戳兜底为当前时间；
/// - <= staleThresholdSec（默认 600s / 10 分钟）：Active；
/// - (staleThresholdSec, staleRetentionSec]（默认 601s..1800s）：StaleDegraded（黄灯降级）；
/// - > staleRetentionSec 或超前未来 > 300s 或早于 2020-01-01：Expired / Invalid（绝不误亮）。
inline FreshnessState evaluateRunningFreshness(int64_t lastActivitySec,
                                               int64_t nowSec,
                                               int64_t staleThresholdSec = kDefaultStaleThresholdSec,
                                               int64_t staleRetentionSec = kDefaultStaleRetentionSec) {
    if (lastActivitySec < kMinValidEpochSec || lastActivitySec > kMaxValidEpochSec) {
        return FreshnessState::Invalid;
    }
    if (nowSec < kMinValidEpochSec) {
        return FreshnessState::Invalid;
    }
    if (lastActivitySec > nowSec + kMaxFutureSkewSec) {
        return FreshnessState::Invalid;
    }
    const int64_t threshold = std::clamp<int64_t>(staleThresholdSec, 30, 3600);
    const int64_t retention = std::max<int64_t>(threshold, std::clamp<int64_t>(staleRetentionSec, 60, 7200));
    const int64_t age = nowSec - lastActivitySec;
    if (age <= threshold) return FreshnessState::Active;
    if (age <= retention) return FreshnessState::StaleDegraded;
    return FreshnessState::Expired;
}

/// 构造 AskUserQuestion 的完整 updatedInput（保留原始 tool_input 中的 questions 及所有字段，合并 answers）。
/// 若无法完整作答所有问题（例如多题或 multiSelect 场景只传了单字符串而非完整答案映射），返回 std::nullopt，由调用方安全交还终端 "{}"。
inline std::optional<JsonNode> buildCompleteAskUpdatedInput(const AiSession& session, std::string_view reply) {
    if (reply.empty()) return std::nullopt;
    if (session.questions.size() > kMaxQuestionItems) return std::nullopt;
    for (const auto& q : session.questions) {
        if (q.options.size() > kMaxQuestionOptions) return std::nullopt;
    }

    JsonNode answersNode;
    answersNode.type = JsonNode::Type::Object;

    const bool hasStructuredQuestions = !session.questions.empty();
    const bool isComplexQuestion =
        session.questions.size() > 1 || (session.questions.size() == 1 && session.questions[0].multiSelect);

    // 尝试将 reply 解析为 JSON 对象（支持多题 / multiSelect 完整答案映射，键为原始问题文本）
    std::optional<JsonNode> replyObj;
    const std::string trimmedReply = trimAscii(reply);
    if (!trimmedReply.empty() && trimmedReply.front() == '{') {
        if (auto parsed = parseJson(trimmedReply); parsed && parsed->type == JsonNode::Type::Object) {
            replyObj = std::move(*parsed);
        }
    }

    if (hasStructuredQuestions) {
        if (replyObj) {
            for (const auto& q : session.questions) {
                if (q.question.empty()) continue;
                auto ans = replyObj->str(q.question);
                if (!ans || trimAscii(*ans).empty()) {
                    // 缺失任意一道问题的答案 -> 绝不以半答案 allow
                    return std::nullopt;
                }
                JsonNode val;
                val.type = JsonNode::Type::String;
                val.strVal = *ans;
                answersNode.objVal[q.question] = std::move(val);
            }
            if (answersNode.objVal.empty()) return std::nullopt;
        } else {
            if (isComplexQuestion) {
                // 多题或 multiSelect 不能用单字符串直接覆盖，返回 nullopt 交还终端
                return std::nullopt;
            }
            const std::string& qKey = session.questions[0].question.empty() ? session.questionText : session.questions[0].question;
            if (qKey.empty()) return std::nullopt;
            JsonNode val;
            val.type = JsonNode::Type::String;
            val.strVal = std::string(reply);
            answersNode.objVal[qKey] = std::move(val);
        }
    } else {
        const std::string qKey = session.questionText.empty() ? "question" : session.questionText;
        JsonNode val;
        val.type = JsonNode::Type::String;
        val.strVal = std::string(reply);
        answersNode.objVal[qKey] = std::move(val);
    }

    // 保留原始 tool_input 完整对象（含 questions 及所有原字段），仅合并/追加 answers
    JsonNode updatedInput;
    updatedInput.type = JsonNode::Type::Object;
    if (!session.rawToolInputJson.empty()) {
        if (auto parsedInput = parseJson(session.rawToolInputJson);
            parsedInput && parsedInput->type == JsonNode::Type::Object) {
            updatedInput = std::move(*parsedInput);
        }
    }
    if (const auto* rawQs = updatedInput.get("questions"); rawQs && rawQs->type == JsonNode::Type::Array) {
        if (rawQs->arrVal.size() > kMaxQuestionItems) return std::nullopt;
        for (const auto& qNode : rawQs->arrVal) {
            if (qNode.type != JsonNode::Type::Object) continue;
            if (const auto* opts = qNode.get("options");
                opts && opts->type == JsonNode::Type::Array && opts->arrVal.size() > kMaxQuestionOptions) {
                return std::nullopt;
            }
            if (auto qt = qNode.str("question"); qt && !qt->empty()) {
                if (!answersNode.objVal.contains(*qt)) {
                    // wire questions 与 answers 必须一一对应，绝不返回部分映射
                    return std::nullopt;
                }
            }
        }
    }
    // 若原始 tool_input 缺失但 session.questions 存在，补建 questions 数组确保 updatedInput 完整
    if (updatedInput.get("questions") == nullptr && !session.questions.empty()) {
        JsonNode qsArr;
        qsArr.type = JsonNode::Type::Array;
        for (const auto& q : session.questions) {
            JsonNode qObj;
            qObj.type = JsonNode::Type::Object;
            if (!q.header.empty()) {
                JsonNode h;
                h.type = JsonNode::Type::String;
                h.strVal = q.header;
                qObj.objVal["header"] = std::move(h);
            }
            {
                JsonNode qt;
                qt.type = JsonNode::Type::String;
                qt.strVal = q.question;
                qObj.objVal["question"] = std::move(qt);
            }
            {
                JsonNode ms;
                ms.type = JsonNode::Type::Bool;
                ms.boolVal = q.multiSelect;
                qObj.objVal["multiSelect"] = std::move(ms);
            }
            JsonNode optArr;
            optArr.type = JsonNode::Type::Array;
            for (const auto& opt : q.options) {
                JsonNode oObj;
                oObj.type = JsonNode::Type::Object;
                JsonNode l;
                l.type = JsonNode::Type::String;
                l.strVal = opt.label;
                oObj.objVal["label"] = std::move(l);
                if (!opt.description.empty()) {
                    JsonNode d;
                    d.type = JsonNode::Type::String;
                    d.strVal = opt.description;
                    oObj.objVal["description"] = std::move(d);
                }
                optArr.arrVal.push_back(std::move(oObj));
            }
            qObj.objVal["options"] = std::move(optArr);
            qsArr.arrVal.push_back(std::move(qObj));
        }
        updatedInput.objVal["questions"] = std::move(qsArr);
    }

    updatedInput.objVal["answers"] = std::move(answersNode);
    return updatedInput;
}

/// 按 DotIsle 原生 AI 会话钩子协议生成标准决策回复 JSON（始终返回合法 JSON，绝不返回空串）。
/// - handoff / terminal / cancel：统一返回 "{}" 安全交还终端，不阻断也不误拒；
/// - AskUserQuestion 无法完整作答全部问题时：返回 "{}" 安全交还终端，绝不以半答案 allow；
/// - PreToolUse：输出标准 PreToolUse hookSpecificOutput（permissionDecision + 完整 updatedInput）；
/// - PermissionRequest 及其他 Agent：保持既有兼容协议格式并保留完整 updatedInput。
inline std::string buildNativeHookDecisionJson(const AiSession& session,
                                               std::string_view action,
                                               std::string_view reply) {
    const std::string act = toLowerAscii(trimAscii(action));
    if (isHandoffOrCancelAction(act)) {
        return "{}";
    }

    const bool allow = (act == "approve" || act == "allow" || act == "reply");
    if (allow && session.promptKind == PromptKind::Question && trimAscii(reply).empty()) {
        return "{}";
    }
    const std::string behavior = allow ? "allow" : "deny";
    const std::string evLower = toLowerAscii(trimAscii(session.hookEventName));

    if (session.agent == AgentKind::Claude) {
        std::optional<JsonNode> updatedInput;
        if (allow && session.promptKind == PromptKind::Question) {
            updatedInput = buildCompleteAskUpdatedInput(session, reply);
            if (!updatedInput) {
                // 无法完整作答全部问题（或多选未提供完整映射）-> 安全交还终端
                return "{}";
            }
        }

        std::ostringstream oss;
        if (evLower == "pretooluse" || evLower == "pre_tool_use") {
            oss << "{\"hookSpecificOutput\":{\"hookEventName\":\"PreToolUse\",\"permissionDecision\":\""
                << behavior << "\"";
            if (updatedInput) {
                oss << ",\"updatedInput\":" << serializeJson(*updatedInput);
            } else if (!allow) {
                const std::string msg = reply.empty() ? "Denied from DotIsle" : std::string(reply);
                oss << ",\"permissionDecisionReason\":\"" << jsonEscape(msg) << "\"";
            }
            oss << "}}";
            return oss.str();
        }

        oss << "{\"hookSpecificOutput\":{\"hookEventName\":\"PermissionRequest\",\"decision\":{\"behavior\":\""
            << behavior << "\"";
        if (updatedInput) {
            oss << ",\"updatedInput\":" << serializeJson(*updatedInput);
        } else if (!allow) {
            const std::string msg = reply.empty() ? "Denied from DotIsle" : std::string(reply);
            oss << ",\"message\":\"" << jsonEscape(msg) << "\"";
        }
        oss << "}}}";
        return oss.str();
    }

    if (session.agent == AgentKind::Gemini || session.agent == AgentKind::Antigravity) {
        std::ostringstream oss;
        oss << "{\"decision\":\"" << behavior << "\"";
        if (!reply.empty()) {
            oss << ",\"reason\":\"" << jsonEscape(reply) << "\"";
        }
        oss << "}";
        return oss.str();
    }

    std::ostringstream oss;
    oss << "{\"decision\":\"" << behavior << "\"";
    if (!reply.empty()) {
        oss << ",\"reply\":\"" << jsonEscape(reply) << "\"";
    }
    oss << "}";
    return oss.str();
}

struct ParsedHookEvent {
    HookEventKind kind = HookEventKind::Unknown;
    std::string eventName;
    AgentKind agent = AgentKind::Claude;
    std::string sessionId;        // sanitized short id
    std::string fullSessionId;    // "<agent>-<sessionId>"
    std::string subagentId;       // 非空表示来自子代理（agent_id / subagent_id），与主会话隔离
    std::string project;
    std::string toolName;
    std::string approvalId;       // tool_use_id / request_id / approval_id
    std::string inputSummary;     // 工具输入摘要（用于无 tool_use_id 时的精确匹配）
    std::string approvalPrompt;
    std::string questionHeader;   // 首题原文标题（wire 层不截断）
    std::string questionText;     // 首题原文问题（wire 层不截断）
    std::vector<QuestionOption> options;       // 首题全部原文选项（wire 层不截断）
    std::vector<AskQuestionItem> questions;    // 全部问题（含 multiSelect 与全部选项原文）
    std::string rawToolInputJson;              // 原始 tool_input 完整 JSON（无损保存）
    bool blocking = false;
    bool isQuestion = false;
    int64_t arrivalSec = 0;                    // 真实事件到达时刻（唯一用于内部 lastActivitySec）
    std::optional<int64_t> payloadTimestampSec; // 载荷携带的显式时间戳（仅作展示参考，绝不覆盖 lastActivitySec）
};

inline bool extractQuestionOptionsRaw(const JsonNode& arr, std::vector<QuestionOption>& out) {
    if (arr.type != JsonNode::Type::Array) return true;
    if (arr.arrVal.size() > kMaxQuestionOptions) return false;
    for (const auto& opt : arr.arrVal) {
        if (opt.type == JsonNode::Type::String) {
            if (!trimAscii(opt.strVal).empty()) {
                out.push_back({opt.strVal, ""});
            }
        } else if (opt.type == JsonNode::Type::Object) {
            auto lbl = opt.str("label");
            if (!lbl || trimAscii(*lbl).empty()) lbl = opt.str("title");
            if (!lbl || trimAscii(*lbl).empty()) lbl = opt.str("value");
            if (lbl && !trimAscii(*lbl).empty()) {
                std::string rawDesc = opt.str("description").value_or("");
                out.push_back({*lbl, std::move(rawDesc)});
            }
        }
    }
    return true;
}

inline std::string extractToolInputSummary(const JsonNode& obj) {
    if (const auto* ti = obj.get("tool_input"); ti && ti->type == JsonNode::Type::Object) {
        if (auto c = ti->str("command"); c && !trimAscii(*c).empty()) return trimAscii(*c);
        if (auto fp = ti->str("file_path"); fp && !trimAscii(*fp).empty()) return trimAscii(*fp);
        if (auto p = ti->str("path"); p && !trimAscii(*p).empty()) return trimAscii(*p);
        if (auto pat = ti->str("pattern"); pat && !trimAscii(*pat).empty()) return trimAscii(*pat);
    }
    if (auto p = obj.str("prompt"); p && !trimAscii(*p).empty()) return trimAscii(*p);
    return {};
}

/// 解析来自管道/钩子通道的单条原始 JSON 载荷。
/// 畸形 JSON、非法 UTF-8、孤立代理、超配额或非对象根节点直接返回 std::nullopt（调用方安全返回 "{}"）。
inline std::optional<ParsedHookEvent> parseHookEventPayload(std::string_view rawJson, int64_t eventArrivalSec) {
    auto trimmed = trimAscii(rawJson);
    if (trimmed.empty() || trimmed.size() > kMaxHookPayloadBytes) return std::nullopt;
    auto parsed = parseJson(trimmed);
    if (!parsed || parsed->type != JsonNode::Type::Object) return std::nullopt;

    const auto& obj = *parsed;
    const auto* edge = obj.get("_edge");
    if (edge && edge->type != JsonNode::Type::Object) edge = nullptr;

    auto pickStr = [&](std::initializer_list<std::string_view> keys) -> std::string {
        for (auto k : keys) {
            if (auto v = obj.str(k); v && !v->empty()) return *v;
        }
        return {};
    };

    ParsedHookEvent ev;
    ev.arrivalSec = eventArrivalSec;
    ev.eventName = pickStr({"hook_event_name", "hookEventName", "eventName", "event"});
    if (ev.eventName.empty() && edge) {
        if (auto v = edge->str("event"); v && !v->empty()) ev.eventName = *v;
    }
    ev.kind = classifyHookEvent(ev.eventName);

    std::string source = pickStr({"_source", "source"});
    if (source.empty() && edge) {
        if (auto v = edge->str("source"); v && !v->empty()) source = *v;
    }
    const std::string srcLower = toLowerAscii(source);
    if (srcLower.find("codex") != std::string::npos) ev.agent = AgentKind::Codex;
    else if (srcLower.find("antigravity") != std::string::npos || srcLower == "agy") ev.agent = AgentKind::Antigravity;
    else if (srcLower.find("gemini") != std::string::npos) ev.agent = AgentKind::Gemini;
    else if (srcLower.find("cursor") != std::string::npos) ev.agent = AgentKind::Cursor;
    else ev.agent = AgentKind::Claude;

    std::string rawSid = pickStr({"session_id", "sessionId", "conversationId"});
    ev.sessionId = sanitizeId(rawSid);
    if (ev.sessionId.empty()) {
        if (eventArrivalSec < kMinValidEpochSec) return std::nullopt;
        ev.sessionId = "hook-" + std::to_string(eventArrivalSec);
    }
    ev.fullSessionId = agentIdString(ev.agent) + "-" + ev.sessionId;

    // 子代理标识（非空说明该事件属于子代理，绝不干扰主会话挂起审批）
    ev.subagentId = sanitizeId(pickStr({"agent_id", "agentId", "subagent_id", "subagentId"}));
    if (ev.subagentId.empty() && edge) {
        if (auto v = edge->str("agent_id"); v && !v->empty()) ev.subagentId = sanitizeId(*v);
        else if (auto v2 = edge->str("agentId"); v2 && !v2->empty()) ev.subagentId = sanitizeId(*v2);
    }

    std::string cwd = pickStr({"cwd"});
    if (cwd.empty() && edge) {
        if (auto v = edge->str("cwd"); v && !v->empty()) cwd = *v;
    }
    ev.project = projectBaseName(cwd);
    if (ev.project.empty()) {
        if (auto p = obj.str("project"); p && !p->empty()) {
            ev.project = truncateUtf8Safe(trimAscii(*p), kMaxProjectBytes);
        }
    }

    ev.toolName = truncateUtf8Safe(trimAscii(pickStr({"tool_name", "toolName"})), kMaxToolNameBytes);
    ev.approvalId = sanitizeId(pickStr({"tool_use_id", "toolUseId", "request_id", "approval_id", "approvalId"}));
    ev.inputSummary = extractToolInputSummary(obj);

    // 解析载荷中的显式时间戳（仅作信息记录，绝不覆盖内部 lastActivitySec）
    for (const char* key : {"timestamp", "ts", "time", "updatedAt", "updated_at"}) {
        if (const auto* v = obj.get(key)) {
            if (v->type == JsonNode::Type::String) {
                if (auto ts = parseStrictTimestampSec(v->strVal)) {
                    ev.payloadTimestampSec = ts;
                    break;
                }
            } else if (v->type == JsonNode::Type::Number) {
                if (auto ts = parseStrictEpochNumber(v->numVal)) {
                    ev.payloadTimestampSec = ts;
                    break;
                }
            }
        }
    }

    const auto* ti = obj.get("tool_input");
    if (ti && ti->type == JsonNode::Type::Object) {
        ev.rawToolInputJson = serializeJson(*ti);
    }

    const bool isPermissionEvent =
        (ev.kind == HookEventKind::PermissionRequest || ev.kind == HookEventKind::BeforeTool);
    const bool isAskTool = isAskUserToolName(ev.toolName);
    const auto topQuestion = obj.str("question");
    const bool hasTopQuestion = topQuestion.has_value() && !trimAscii(*topQuestion).empty();
    const bool isPreToolAsk = (ev.kind == HookEventKind::PreToolUse && (isAskTool || hasTopQuestion));
    ev.isQuestion = isAskTool || hasTopQuestion;

    bool edgeWaits = true;
    if (edge) {
        if (auto w = edge->flag("waits")) edgeWaits = *w;
    }
    ev.blocking = edgeWaits && (isPermissionEvent || isPreToolAsk ||
                                (ev.kind == HookEventKind::Unknown && ev.isQuestion));

    if (ev.isQuestion) {
        // 完整保留原文问题、全部 questions、全部 options 与 multiSelect（wire 层零截断、零 trim；超协议上限直接拒绝返回 nullopt -> "{}"）
        if (ti && ti->type == JsonNode::Type::Object) {
            if (const auto* qs = ti->get("questions"); qs && qs->type == JsonNode::Type::Array && !qs->arrVal.empty()) {
                if (qs->arrVal.size() > kMaxQuestionItems) return std::nullopt;
                for (const auto& qNode : qs->arrVal) {
                    if (qNode.type != JsonNode::Type::Object) continue;
                    AskQuestionItem item;
                    if (auto hdr = qNode.str("header"); hdr && !trimAscii(*hdr).empty()) {
                        item.header = *hdr;
                    }
                    if (auto qt = qNode.str("question"); qt && !trimAscii(*qt).empty()) {
                        item.question = *qt;
                    }
                    if (auto ms = qNode.flag("multiSelect")) {
                        item.multiSelect = *ms;
                    } else if (auto ms2 = qNode.flag("multi_select")) {
                        item.multiSelect = *ms2;
                    }
                    if (const auto* opts = qNode.get("options")) {
                        if (!extractQuestionOptionsRaw(*opts, item.options)) return std::nullopt;
                    }
                    if (!item.question.empty() || !item.options.empty()) {
                        ev.questions.push_back(std::move(item));
                    }
                }
            }
            if (ev.questions.empty()) {
                AskQuestionItem single;
                if (auto qt = ti->str("question"); qt && !trimAscii(*qt).empty()) {
                    single.question = *qt;
                }
                if (auto ms = ti->flag("multiSelect")) single.multiSelect = *ms;
                else if (auto ms2 = ti->flag("multi_select")) single.multiSelect = *ms2;
                if (const auto* opts = ti->get("options")) {
                    if (!extractQuestionOptionsRaw(*opts, single.options)) return std::nullopt;
                }
                if (!single.question.empty() || !single.options.empty()) {
                    ev.questions.push_back(std::move(single));
                }
            }
        }
        if (ev.questions.empty() && hasTopQuestion) {
            AskQuestionItem single;
            single.question = *topQuestion;
            if (const auto* topOpts = obj.get("options")) {
                if (!extractQuestionOptionsRaw(*topOpts, single.options)) return std::nullopt;
            }
            ev.questions.push_back(std::move(single));
        }

        if (!ev.questions.empty()) {
            ev.questionHeader = ev.questions[0].header;
            ev.questionText = ev.questions[0].question;
            ev.options = ev.questions[0].options;
            ev.approvalPrompt = trimAscii(ev.questions[0].question);
        }
        if (ev.approvalPrompt.empty()) ev.approvalPrompt = "等待你的选择与回复";
    } else if (ev.blocking) {
        std::string summary = truncateUtf8Safe(ev.inputSummary, 120);
        ev.approvalPrompt = summary.empty()
                                ? ("请求执行工具：" + (ev.toolName.empty() ? std::string("Tool") : ev.toolName))
                                : summary;
    }

    return ev;
}

/// 精确判定一个 PostToolUse / PostToolUseFailure 事件是否匹配某个挂起审批：
/// 1. 双方都有 tool_use_id -> 必须严格相等；
/// 2. 否则要求 tool_name 忽略大小写相等且非空，且若双方都有 inputSummary 则必须相等。
inline bool hookEventMatchesPending(std::string_view pendingToolUseId,
                                    std::string_view pendingToolName,
                                    std::string_view pendingInputSummary,
                                    const ParsedHookEvent& ev) {
    if (!pendingToolUseId.empty() && !ev.approvalId.empty()) {
        return pendingToolUseId == ev.approvalId;
    }
    if (!pendingToolName.empty() && !ev.toolName.empty()) {
        if (toLowerAscii(pendingToolName) != toLowerAscii(ev.toolName)) {
            return false;
        }
        if (!pendingInputSummary.empty() && !ev.inputSummary.empty()) {
            return pendingInputSummary == ev.inputSummary;
        }
        return true;
    }
    return false;
}

// ---------- 纯 C++23 钩子状态机（多挂起队列、精确消解、子代理隔离、压缩、10 分钟黄灯降级） ----------

struct PendingEntry {
    std::string token;
    std::string sessionId;
    std::string toolUseId;
    std::string toolName;
    std::string inputSummary;
    AiSession sessionSnapshot;
    int64_t createdAtSec = 0;
};

struct DismissedPending {
    std::string sessionId;
    std::string token;
    std::string replyJson = "{}";
    std::string reason;
};

struct HookTransitionResult {
    bool recognized = false;
    bool blocking = false;
    bool removedSession = false;
    std::string sessionId;
    std::string pendingToken;
    std::string immediateReply = "{}";
    std::optional<DismissedPending> dismissed;
    std::vector<DismissedPending> dismissedAll;
    std::optional<AiSession> updatedSession;
};

struct SweepResult {
    std::vector<DismissedPending> timedOutApprovals;
    std::vector<std::string> degradedToStaleIds;
    std::vector<std::string> expiredRemovedIds;
    bool changed = false;
};

class HookStateMachine {
public:
    HookTransitionResult applyEvent(const ParsedHookEvent& ev, int64_t nowSec, bool allowApproval = true) {
        HookTransitionResult out;
        out.recognized = true;
        out.sessionId = ev.fullSessionId;

        // 子代理事件（带 agent_id）与 SubagentStop 绝不消解或覆盖主会话挂起审批
        if (!ev.subagentId.empty() || ev.kind == HookEventKind::SubagentStop) {
            if (auto sit = sessions_.find(ev.fullSessionId); sit != sessions_.end()) {
                sit->second.lastActivitySec = std::max(sit->second.lastActivitySec, nowSec);
                out.updatedSession = sit->second;
            }
            return out;
        }

        auto recordDismissed = [&](DismissedPending d) {
            if (!out.dismissed) out.dismissed = d;
            out.dismissedAll.push_back(std::move(d));
        };

        auto dismissAllForSession = [&](const std::string& sid, const std::string& reason) {
            auto pit = pending_.find(sid);
            if (pit == pending_.end()) return;
            for (const auto& entry : pit->second) {
                recordDismissed(DismissedPending{sid, entry.token, "{}", reason});
            }
            pending_.erase(pit);
        };

        // 1. SessionEnd：唯一删除会话并清理其全部挂起审批的事件
        if (ev.kind == HookEventKind::SessionEnd) {
            dismissAllForSession(ev.fullSessionId, "会话已结束");
            sessions_.erase(ev.fullSessionId);
            out.removedSession = true;
            return out;
        }

        // 2. Stop：仅表示当前回合结束，置为空闲运行态并保留会话（绝不删除会话）
        if (ev.kind == HookEventKind::Stop) {
            dismissAllForSession(ev.fullSessionId, "当前回合已结束");
            AiSession& sess = upsertBaseSession(ev, nowSec);
            clearPendingFields(sess);
            sess.status = SessionStatus::Running;
            sess.statusText = statusString(SessionStatus::Running);
            sess.currentTool.clear();
            sess.stale = false;
            sess.lastFeedback = "当前回合已结束";
            sess.lastFeedbackAtSec = nowSec;
            out.updatedSession = sess;
            return out;
        }

        // 3. UserPromptSubmit：用户提交新提示 -> 消解该会话全部旧挂起并进入思考态
        if (ev.kind == HookEventKind::UserPromptSubmit) {
            dismissAllForSession(ev.fullSessionId, "终端已提交新提示");
            AiSession& sess = upsertBaseSession(ev, nowSec);
            clearPendingFields(sess);
            sess.approvalResolved = true;
            sess.status = SessionStatus::Thinking;
            sess.statusText = statusString(SessionStatus::Thinking);
            sess.currentTool.clear();
            sess.stale = false;
            if (!out.dismissedAll.empty()) {
                sess.lastFeedback = "终端已提交新提示";
                sess.lastFeedbackAtSec = nowSec;
            }
            out.updatedSession = sess;
            return out;
        }

        // 4. PostToolUse / PostToolUseFailure：仅精确匹配 tool_use_id（无则 tool_name + inputSummary）才消解对应挂起项
        if (ev.kind == HookEventKind::PostToolUse || ev.kind == HookEventKind::PostToolUseFailure) {
            bool matchedAny = false;
            if (auto pit = pending_.find(ev.fullSessionId); pit != pending_.end()) {
                auto& queue = pit->second;
                for (auto it = queue.begin(); it != queue.end();) {
                    if (hookEventMatchesPending(it->toolUseId, it->toolName, it->inputSummary, ev)) {
                        recordDismissed(DismissedPending{ev.fullSessionId, it->token, "{}", "终端已处理审批"});
                        it = queue.erase(it);
                        matchedAny = true;
                    } else {
                        ++it;
                    }
                }
                if (queue.empty()) pending_.erase(pit);
            }

            AiSession& sess = upsertBaseSession(ev, nowSec);
            syncSessionFromPending(sess, ev.fullSessionId);
            if (!sess.hookWaiting) {
                sess.status = SessionStatus::Running;
                sess.statusText = statusString(SessionStatus::Running);
                sess.stale = false;
                if (matchedAny) {
                    sess.approvalResolved = true;
                    sess.lastFeedback = "终端已处理审批";
                    sess.lastFeedbackAtSec = nowSec;
                }
            }
            out.updatedSession = sess;
            return out;
        }

        // 5. 上下文压缩钩子（PreCompact / PostCompact）
        if (ev.kind == HookEventKind::PreCompact) {
            dismissAllForSession(ev.fullSessionId, "进入上下文压缩");
            AiSession& sess = upsertBaseSession(ev, nowSec);
            clearPendingFields(sess);
            sess.status = SessionStatus::Compacting;
            sess.statusText = statusString(SessionStatus::Compacting);
            sess.currentTool = "Compact";
            sess.stale = false;
            sess.lastFeedback = "上下文压缩中";
            sess.lastFeedbackAtSec = nowSec;
            out.updatedSession = sess;
            return out;
        }
        if (ev.kind == HookEventKind::PostCompact) {
            dismissAllForSession(ev.fullSessionId, "上下文压缩完成");
            AiSession& sess = upsertBaseSession(ev, nowSec);
            clearPendingFields(sess);
            sess.status = SessionStatus::Running;
            sess.statusText = statusString(SessionStatus::Running);
            if (sess.currentTool == "Compact") sess.currentTool.clear();
            sess.stale = false;
            sess.lastFeedback = "上下文压缩完成";
            sess.lastFeedbackAtSec = nowSec;
            out.updatedSession = sess;
            return out;
        }

        // 6. 阻塞式权限审批 / AskUserQuestion 问答（支持单会话并行多挂起队列；allowApproval=false 时立即放行不阻塞）
        if (ev.blocking) {
            if (!allowApproval) {
                AiSession& sess = upsertBaseSession(ev, nowSec);
                if (!sess.hookWaiting) {
                    sess.status = ev.toolName.empty() ? SessionStatus::Running : SessionStatus::ToolUse;
                    sess.statusText = statusString(sess.status);
                    sess.stale = false;
                }
                out.updatedSession = sess;
                out.blocking = false;
                out.immediateReply = "{}";
                return out;
            }

            AiSession& sess = upsertBaseSession(ev, nowSec);
            AiSession reqSnap = sess;
            reqSnap.status = SessionStatus::WaitingApproval;
            reqSnap.statusText = statusString(SessionStatus::WaitingApproval);
            reqSnap.hookWaiting = true;
            reqSnap.approvalResolved = false;
            reqSnap.stale = false;
            reqSnap.pendingSinceSec = nowSec;
            reqSnap.promptKind = ev.isQuestion ? PromptKind::Question : PromptKind::Permission;
            reqSnap.approvalId = ev.approvalId;
            reqSnap.approvalPrompt = ev.approvalPrompt;
            reqSnap.questionHeader = ev.questionHeader;
            reqSnap.questionText = ev.questionText;
            reqSnap.options = ev.options;
            reqSnap.questions = ev.questions;
            reqSnap.rawToolInputJson = ev.rawToolInputJson;

            const std::string token = "hook-" + std::to_string(++tokenSeq_);
            reqSnap.pendingToken = token;

            pending_[ev.fullSessionId].push_back(PendingEntry{
                token,
                ev.fullSessionId,
                ev.approvalId,
                ev.toolName,
                ev.inputSummary,
                reqSnap,
                nowSec,
            });
            syncSessionFromPending(sess, ev.fullSessionId);

            out.blocking = true;
            out.pendingToken = token;
            out.updatedSession = sess;
            return out;
        }

        // 7. 非阻塞 PreToolUse / Heartbeat / 其他活跃事件
        AiSession& sess = upsertBaseSession(ev, nowSec);
        if (!sess.hookWaiting) {
            sess.status = ev.toolName.empty() ? SessionStatus::Running : SessionStatus::ToolUse;
            sess.statusText = statusString(sess.status);
            sess.stale = false;
        }
        out.updatedSession = sess;
        return out;
    }

    /// 处理用户交互决策（approve / reject / reply / handoff / cancel），按 expectedToken 精确消费对应挂起项。
    std::optional<DismissedPending> resolveAction(std::string_view sessionId,
                                                  std::string_view action,
                                                  std::string_view reply,
                                                  int64_t nowSec,
                                                  AiSession* outUpdated = nullptr,
                                                  std::string_view expectedToken = {}) {
        const std::string sid(sessionId);
        auto sit = sessions_.find(sid);
        if (sit == sessions_.end()) return std::nullopt;

        const std::string act = toLowerAscii(trimAscii(action));
        std::string feedback;

        std::optional<DismissedPending> woken;
        if (auto pit = pending_.find(sid); pit != pending_.end() && !pit->second.empty()) {
            auto& queue = pit->second;
            auto matchIt = queue.begin();
            if (!expectedToken.empty()) {
                matchIt = std::find_if(queue.begin(), queue.end(),
                                       [&](const PendingEntry& e) { return e.token == expectedToken; });
                if (matchIt == queue.end()) return std::nullopt;
            }
            const std::string decisionJson = buildNativeHookDecisionJson(matchIt->sessionSnapshot, act, reply);
            const auto validation = routing::validateAndClassifyRespond(
                matchIt->sessionSnapshot.promptKind, act, reply, decisionJson);
            if (!validation.ok) return std::nullopt;
            feedback = validation.feedback;
            woken = DismissedPending{sid, matchIt->token, decisionJson, feedback};
            queue.erase(matchIt);
            if (queue.empty()) pending_.erase(pit);
        } else if (!expectedToken.empty()) {
            return std::nullopt;
        } else {
            const auto validation = routing::validateAndClassifyRespond(sit->second.promptKind, act, reply);
            if (!validation.ok) return std::nullopt;
            feedback = validation.feedback;
        }

        syncSessionFromPending(sit->second, sid);
        if (!sit->second.hookWaiting) {
            sit->second.approvalResolved = true;
            sit->second.status = SessionStatus::Running;
            sit->second.statusText = statusString(SessionStatus::Running);
            sit->second.stale = false;
        }
        sit->second.lastFeedback = feedback;
        sit->second.lastFeedbackAtSec = nowSec;
        if (outUpdated) *outUpdated = sit->second;
        return woken;
    }

    /// 客户端退出或管道断开：仅按 token 精确清理对应挂起项，不误删队列中其他并发请求。
    bool onClientDisconnected(std::string_view sessionId, std::string_view token, int64_t nowSec) {
        const std::string sid(sessionId);
        auto pit = pending_.find(sid);
        if (pit == pending_.end()) return false;
        auto& queue = pit->second;
        auto it = std::find_if(queue.begin(), queue.end(), [&](const PendingEntry& e) { return e.token == token; });
        if (it == queue.end()) return false;
        queue.erase(it);
        if (queue.empty()) pending_.erase(pit);

        if (auto sit = sessions_.find(sid); sit != sessions_.end()) {
            syncSessionFromPending(sit->second, sid);
            if (!sit->second.hookWaiting) {
                sit->second.status = SessionStatus::Running;
                sit->second.statusText = statusString(SessionStatus::Running);
                sit->second.lastFeedback = "终端连接已断开，审批已关闭";
                sit->second.lastFeedbackAtSec = nowSec;
            }
        }
        return true;
    }

    /// 扫描审批超时与 10 分钟陈旧运行黄灯降级（绝不伪造刷新 lastActivitySec）。
    SweepResult sweep(int64_t nowSec,
                      int64_t approvalTimeoutSec = kDefaultApprovalTimeoutSec,
                      int64_t staleThresholdSec = kDefaultStaleThresholdSec,
                      int64_t staleRetentionSec = kDefaultStaleRetentionSec) {
        SweepResult res;
        const int64_t timeout = std::clamp<int64_t>(approvalTimeoutSec, 5, 3600);

        // 1. 审批超时检查
        for (auto pit = pending_.begin(); pit != pending_.end();) {
            const std::string sid = pit->first;
            auto& queue = pit->second;
            bool removedAny = false;
            for (auto it = queue.begin(); it != queue.end();) {
                if (it->createdAtSec > 0 && nowSec - it->createdAtSec >= timeout) {
                    res.timedOutApprovals.push_back(
                        DismissedPending{sid, it->token, "{}", "审批超时，已交还终端"});
                    it = queue.erase(it);
                    removedAny = true;
                    res.changed = true;
                } else {
                    ++it;
                }
            }
            if (queue.empty()) pit = pending_.erase(pit);
            else ++pit;

            if (removedAny) {
                if (auto sit = sessions_.find(sid); sit != sessions_.end()) {
                    syncSessionFromPending(sit->second, sid);
                    if (!sit->second.hookWaiting) {
                        sit->second.status = SessionStatus::Running;
                        sit->second.statusText = statusString(SessionStatus::Running);
                        sit->second.lastFeedback = "审批超时，已交还终端";
                        sit->second.lastFeedbackAtSec = nowSec;
                    }
                }
            }
        }

        // 2. 运行中会话 10 分钟陈旧黄灯降级与超期清理
        for (auto it = sessions_.begin(); it != sessions_.end();) {
            AiSession& s = it->second;
            if (s.hookWaiting) {
                ++it;
                continue;
            }
            const auto fresh = evaluateRunningFreshness(s.lastActivitySec, nowSec, staleThresholdSec, staleRetentionSec);
            if (fresh == FreshnessState::Invalid || fresh == FreshnessState::Expired) {
                res.expiredRemovedIds.push_back(it->first);
                it = sessions_.erase(it);
                res.changed = true;
                continue;
            }
            if (fresh == FreshnessState::StaleDegraded && isRunningLikeStatus(s.status)) {
                s.status = SessionStatus::Stale;
                s.statusText = statusString(SessionStatus::Stale);
                s.stale = true;
                if (s.lastFeedback.empty()) {
                    s.lastFeedback = "超过 10 分钟无新事件，请检查终端";
                }
                res.degradedToStaleIds.push_back(it->first);
                res.changed = true;
            }
            ++it;
        }

        return res;
    }

    const std::unordered_map<std::string, AiSession>& sessions() const { return sessions_; }
    const std::unordered_map<std::string, std::vector<PendingEntry>>& pending() const { return pending_; }

    size_t pendingCount(std::string_view sessionId) const {
        auto it = pending_.find(std::string(sessionId));
        return it == pending_.end() ? 0 : it->second.size();
    }

    std::optional<AiSession> findSession(std::string_view sessionId) const {
        auto it = sessions_.find(std::string(sessionId));
        if (it == sessions_.end()) return std::nullopt;
        return it->second;
    }

    void clear() {
        sessions_.clear();
        pending_.clear();
    }

private:
    static void clearPendingFields(AiSession& sess) {
        sess.hookWaiting = false;
        sess.pendingSinceSec = 0;
        sess.pendingToken.clear();
        sess.pendingCount = 0;
        sess.promptKind = PromptKind::None;
        sess.approvalId.clear();
        sess.approvalPrompt.clear();
        sess.questionHeader.clear();
        sess.questionText.clear();
        sess.options.clear();
        sess.questions.clear();
        sess.rawToolInputJson.clear();
    }

    void syncSessionFromPending(AiSession& sess, const std::string& sid) {
        auto pit = pending_.find(sid);
        if (pit == pending_.end() || pit->second.empty()) {
            clearPendingFields(sess);
            return;
        }
        const auto& front = pit->second.front();
        sess.status = SessionStatus::WaitingApproval;
        sess.statusText = statusString(SessionStatus::WaitingApproval);
        sess.hookWaiting = true;
        sess.approvalResolved = false;
        sess.stale = false;
        sess.pendingToken = front.token;
        sess.pendingCount = pit->second.size();
        sess.pendingSinceSec = front.createdAtSec;
        sess.promptKind = front.sessionSnapshot.promptKind;
        sess.currentTool = front.sessionSnapshot.currentTool;
        sess.hookEventName = front.sessionSnapshot.hookEventName;
        sess.approvalId = front.sessionSnapshot.approvalId;
        sess.approvalPrompt = front.sessionSnapshot.approvalPrompt;
        sess.questionHeader = front.sessionSnapshot.questionHeader;
        sess.questionText = front.sessionSnapshot.questionText;
        sess.options = front.sessionSnapshot.options;
        sess.questions = front.sessionSnapshot.questions;
        sess.rawToolInputJson = front.sessionSnapshot.rawToolInputJson;
    }

    AiSession& upsertBaseSession(const ParsedHookEvent& ev, int64_t nowSec) {
        auto& sess = sessions_[ev.fullSessionId];
        sess.id = ev.fullSessionId;
        sess.agent = ev.agent;
        sess.agentId = agentIdString(ev.agent);
        sess.displayName = agentDisplayName(ev.agent);
        if (!ev.project.empty()) sess.project = ev.project;
        if (!ev.toolName.empty()) sess.currentTool = ev.toolName;
        if (!ev.eventName.empty()) sess.hookEventName = ev.eventName;
        // 严格单调采用事件真实到达时刻，绝不被载荷中的历史/未来时间戳覆盖
        sess.lastActivitySec = std::max(sess.lastActivitySec, nowSec);
        return sess;
    }

    uint64_t tokenSeq_ = 0;
    std::unordered_map<std::string, AiSession> sessions_;
    std::unordered_map<std::string, std::vector<PendingEntry>> pending_;
};

} // namespace island::ai_session::hooks
