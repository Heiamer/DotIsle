#pragma once

// DotIsle 原生 AI 会话钩子核心（纯 C++23 跨平台头文件）
// 职责：
// 1. 严格解析 AI 会话钩子 JSON 载荷（含 PreToolUse/PermissionRequest/AskUserQuestion/PostToolUse/Stop/UserPromptSubmit/PreCompact/PostCompact/SessionEnd）；
// 2. 管理审批/提问状态机、异步钩子自动消解挂起审批、审批超时与客户端断管安全回退（"{}"）；
// 3. 管理上下文压缩状态切换与 10 分钟陈旧运行黄灯降级（严禁伪造时间戳或刷新 lastActivitySec）。

#include "ai_session.h"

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
inline constexpr size_t kMaxHookPayloadBytes = 10 * 1024 * 1024;
inline constexpr size_t kMaxQuestionOptions = 6;
inline constexpr size_t kMaxHeaderBytes = 64;
inline constexpr size_t kMaxPromptBytes = 256;
inline constexpr size_t kMaxOptionLabelBytes = 80;
inline constexpr size_t kMaxOptionDescBytes = 160;
inline constexpr size_t kMaxToolNameBytes = 64;
inline constexpr size_t kMaxProjectBytes = 80;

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
    out.reserve(std::min<size_t>(raw.size(), 64));
    for (unsigned char c : raw) {
        if (std::isalnum(c) || c == '-' || c == '_') {
            out.push_back(static_cast<char>(c));
        }
        if (out.size() >= 64) break;
    }
    return out;
}

/// 按 UTF-8 字符边界安全截断文本，绝不把多字节 UTF-8 序列劈成非法字节。
inline std::string truncateUtf8Safe(std::string_view s, size_t maxBytes, std::string_view ellipsis = "...") {
    if (s.size() <= maxBytes) return std::string(s);
    if (maxBytes == 0) return {};
    size_t budget = maxBytes;
    const bool useEllipsis = !ellipsis.empty() && maxBytes > ellipsis.size();
    if (useEllipsis) budget = maxBytes - ellipsis.size();

    size_t cut = budget;
    // 回退到完整 UTF-8 码点起始位置
    while (cut > 0 && (static_cast<unsigned char>(s[cut]) & 0xC0u) == 0x80u) {
        --cut;
    }
    // 检查 cut 处（如果回退前最后一个起始字节不完整，需要确认其总长度）
    if (cut > 0) {
        size_t pos = cut;
        // 找到前一个非续字节
        size_t lead = pos - 1;
        while (lead > 0 && (static_cast<unsigned char>(s[lead]) & 0xC0u) == 0x80u) {
            --lead;
        }
        unsigned char leadByte = static_cast<unsigned char>(s[lead]);
        size_t expectedLen = 1;
        if ((leadByte & 0x80u) == 0x00u) expectedLen = 1;
        else if ((leadByte & 0xE0u) == 0xC0u) expectedLen = 2;
        else if ((leadByte & 0xF0u) == 0xE0u) expectedLen = 3;
        else if ((leadByte & 0xF8u) == 0xF0u) expectedLen = 4;
        if (lead + expectedLen > budget) {
            cut = lead;
        }
    }
    std::string out(s.substr(0, cut));
    if (useEllipsis) out.append(ellipsis);
    return out;
}

inline std::string jsonEscape(std::string_view s) {
    std::string out;
    out.reserve(s.size() + 8);
    for (unsigned char c : s) {
        switch (c) {
        case '"': out += "\\\""; break;
        case '\\': out += "\\\\"; break;
        case '\n': out += "\\n"; break;
        case '\r': out += "\\r"; break;
        case '\t': out += "\\t"; break;
        default:
            if (c < 0x20) {
                char buf[8]{};
                std::snprintf(buf, sizeof(buf), "\\u%04x", static_cast<unsigned>(c));
                out += buf;
            } else {
                out.push_back(static_cast<char>(c));
            }
        }
    }
    return out;
}

inline std::string projectBaseName(std::string_view cwd) {
    while (!cwd.empty() && (cwd.back() == '/' || cwd.back() == '\\')) cwd.remove_suffix(1);
    if (cwd.empty()) return {};
    auto slash = cwd.find_last_of("/\\");
    return truncateUtf8Safe(slash == std::string_view::npos ? cwd : cwd.substr(slash + 1), kMaxProjectBytes);
}

// ---------- 严格轻量 UTF-8 JSON 解析器（零外部依赖，深度限制 32） ----------

struct JsonNode {
    enum class Type { Null, Bool, Number, String, Array, Object };
    Type type = Type::Null;
    bool boolVal = false;
    double numVal = 0.0;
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

    void skipWs() {
        while (pos_ < src_.size() &&
               (src_[pos_] == ' ' || src_[pos_] == '\t' || src_[pos_] == '\r' || src_[pos_] == '\n')) {
            ++pos_;
        }
    }

    std::optional<JsonNode> parseValue(int depth) {
        if (depth > 32 || pos_ >= src_.size()) return std::nullopt;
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
            if (c == '"') return out;
            if (static_cast<unsigned char>(c) < 0x20) return std::nullopt;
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
                    if (pos_ + 4 > src_.size()) return std::nullopt;
                    unsigned code = 0;
                    for (int i = 0; i < 4; ++i) {
                        char h = src_[pos_++];
                        code <<= 4;
                        if (h >= '0' && h <= '9') code |= static_cast<unsigned>(h - '0');
                        else if (h >= 'a' && h <= 'f') code |= static_cast<unsigned>(h - 'a' + 10);
                        else if (h >= 'A' && h <= 'F') code |= static_cast<unsigned>(h - 'A' + 10);
                        else return std::nullopt;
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
                default: return std::nullopt;
                }
            } else {
                out.push_back(c);
            }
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
    const std::string lower = toLowerAscii(trimAscii(action));
    return lower == "handoff" || lower == "terminal" || lower == "cancel" || lower == "return_to_terminal";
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
    const int64_t threshold = std::clamp<int64_t>(staleThresholdSec, 60, 3600);
    const int64_t retention = std::max<int64_t>(threshold, std::clamp<int64_t>(staleRetentionSec, 60, 7200));
    const int64_t age = nowSec - lastActivitySec;
    if (age <= threshold) return FreshnessState::Active;
    if (age <= retention) return FreshnessState::StaleDegraded;
    return FreshnessState::Expired;
}

/// 按 DotIsle 原生 AI 会话钩子协议生成标准决策回复 JSON（始终返回合法 JSON，绝不返回空串）。
/// - handoff / terminal / cancel：统一返回 "{}" 安全交还终端，不阻断也不误拒；
/// - PreToolUse：输出标准 PreToolUse hookSpecificOutput（permissionDecision + updatedInput.answers）；
/// - PermissionRequest 及其他 Agent：保持既有兼容协议格式。
inline std::string buildNativeHookDecisionJson(const AiSession& session,
                                               std::string_view action,
                                               std::string_view reply) {
    const std::string act = toLowerAscii(trimAscii(action));
    if (isHandoffOrCancelAction(act)) {
        return "{}";
    }

    const bool allow = (act == "approve" || act == "allow" || act == "reply");
    const std::string behavior = allow ? "allow" : "deny";
    const std::string evLower = toLowerAscii(trimAscii(session.hookEventName));

    if (session.agent == AgentKind::Claude) {
        std::ostringstream oss;
        if (evLower == "pretooluse" || evLower == "pre_tool_use") {
            oss << "{\"hookSpecificOutput\":{\"hookEventName\":\"PreToolUse\",\"permissionDecision\":\""
                << behavior << "\"";
            if (allow && session.promptKind == PromptKind::Question && !reply.empty()) {
                const std::string qKey = session.questionText.empty() ? "question" : session.questionText;
                oss << ",\"updatedInput\":{\"answers\":{\"" << jsonEscape(qKey) << "\":\"" << jsonEscape(reply) << "\"}}";
            } else if (!allow) {
                const std::string msg = reply.empty() ? "Denied from DotIsle" : std::string(reply);
                oss << ",\"permissionDecisionReason\":\"" << jsonEscape(msg) << "\"";
            }
            oss << "}}";
            return oss.str();
        }

        oss << "{\"hookSpecificOutput\":{\"hookEventName\":\"PermissionRequest\",\"decision\":{\"behavior\":\""
            << behavior << "\"";
        if (allow && session.promptKind == PromptKind::Question && !reply.empty()) {
            const std::string qKey = session.questionText.empty() ? "question" : session.questionText;
            oss << ",\"updatedInput\":{\"answers\":{\"" << jsonEscape(qKey) << "\":\"" << jsonEscape(reply) << "\"}}";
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
    std::string sessionId;      // sanitized short id
    std::string fullSessionId;  // "<agent>-<sessionId>"
    std::string project;
    std::string toolName;
    std::string approvalId;
    std::string approvalPrompt;
    std::string questionHeader;
    std::string questionText;
    std::vector<QuestionOption> options;
    bool blocking = false;
    bool isQuestion = false;
    int64_t timestampSec = 0;   // 优先采用载荷中的真实时间戳，无显式字段时使用调用方传入的实时到达时刻
};

inline void extractQuestionOptionsFromArray(const JsonNode& arr, std::vector<QuestionOption>& out) {
    if (arr.type != JsonNode::Type::Array) return;
    for (const auto& opt : arr.arrVal) {
        if (out.size() >= kMaxQuestionOptions) break;
        if (opt.type == JsonNode::Type::String) {
            std::string lbl = trimAscii(opt.strVal);
            if (!lbl.empty()) {
                out.push_back({truncateUtf8Safe(lbl, kMaxOptionLabelBytes), ""});
            }
        } else if (opt.type == JsonNode::Type::Object) {
            auto lbl = opt.str("label");
            if (!lbl || trimAscii(*lbl).empty()) lbl = opt.str("title");
            if (!lbl || trimAscii(*lbl).empty()) lbl = opt.str("value");
            if (lbl) {
                std::string cleanLabel = trimAscii(*lbl);
                if (!cleanLabel.empty()) {
                    std::string cleanDesc = trimAscii(opt.str("description").value_or(""));
                    out.push_back({
                        truncateUtf8Safe(cleanLabel, kMaxOptionLabelBytes),
                        truncateUtf8Safe(cleanDesc, kMaxOptionDescBytes),
                    });
                }
            }
        }
    }
}

/// 解析来自管道/钩子通道的单条原始 JSON 载荷。
/// 畸形 JSON、非对象根节点、超大载荷直接返回 std::nullopt（调用方安全返回 "{}"）。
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

    // 时间戳：优先使用载荷中严格合法的显式时间戳；实时 IPC 钩子未携带时间戳时使用调用方真实到达时刻
    std::optional<int64_t> explicitTs;
    for (const char* key : {"timestamp", "ts", "time", "updatedAt", "updated_at"}) {
        if (const auto* v = obj.get(key)) {
            if (v->type == JsonNode::Type::String) {
                if (auto ts = parseStrictTimestampSec(v->strVal)) {
                    explicitTs = ts;
                    break;
                }
            } else if (v->type == JsonNode::Type::Number) {
                if (auto ts = parseStrictEpochNumber(v->numVal)) {
                    explicitTs = ts;
                    break;
                }
            }
        }
    }
    ev.timestampSec = explicitTs.value_or(eventArrivalSec);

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
        if (hasTopQuestion) {
            ev.questionText = truncateUtf8Safe(trimAscii(*topQuestion), kMaxPromptBytes);
            ev.approvalPrompt = ev.questionText;
        }
        if (const auto* topOpts = obj.get("options")) {
            extractQuestionOptionsFromArray(*topOpts, ev.options);
        }
        if (const auto* ti = obj.get("tool_input"); ti && ti->type == JsonNode::Type::Object) {
            if (const auto* qs = ti->get("questions"); qs && qs->type == JsonNode::Type::Array && !qs->arrVal.empty()) {
                for (const auto& qNode : qs->arrVal) {
                    if (qNode.type != JsonNode::Type::Object) continue;
                    if (auto hdr = qNode.str("header"); hdr && !trimAscii(*hdr).empty()) {
                        ev.questionHeader = truncateUtf8Safe(trimAscii(*hdr), kMaxHeaderBytes);
                    }
                    if (auto qt = qNode.str("question"); qt && !trimAscii(*qt).empty()) {
                        ev.questionText = truncateUtf8Safe(trimAscii(*qt), kMaxPromptBytes);
                        ev.approvalPrompt = ev.questionText;
                    }
                    if (const auto* opts = qNode.get("options")) {
                        ev.options.clear();
                        extractQuestionOptionsFromArray(*opts, ev.options);
                    }
                    break;
                }
            }
            if (ev.questionText.empty()) {
                if (auto qt = ti->str("question"); qt && !trimAscii(*qt).empty()) {
                    ev.questionText = truncateUtf8Safe(trimAscii(*qt), kMaxPromptBytes);
                    ev.approvalPrompt = ev.questionText;
                }
            }
            if (ev.options.empty()) {
                if (const auto* opts = ti->get("options")) {
                    extractQuestionOptionsFromArray(*opts, ev.options);
                }
            }
        }
        if (ev.approvalPrompt.empty()) ev.approvalPrompt = "等待你的选择与回复";
    } else if (ev.blocking) {
        std::string summary;
        if (const auto* ti = obj.get("tool_input"); ti && ti->type == JsonNode::Type::Object) {
            if (auto c = ti->str("command"); c && !trimAscii(*c).empty()) summary = trimAscii(*c);
            else if (auto fp = ti->str("file_path"); fp && !trimAscii(*fp).empty()) summary = trimAscii(*fp);
            else if (auto p = ti->str("path"); p && !trimAscii(*p).empty()) summary = trimAscii(*p);
        }
        if (summary.empty()) {
            if (auto p = obj.str("prompt"); p && !trimAscii(*p).empty()) summary = trimAscii(*p);
        }
        summary = truncateUtf8Safe(summary, 120);
        ev.approvalPrompt = summary.empty()
                                ? ("请求执行工具：" + (ev.toolName.empty() ? std::string("Tool") : ev.toolName))
                                : summary;
    }

    return ev;
}

// ---------- 纯 C++23 钩子状态机（审批、异步消解、压缩、10 分钟黄灯降级） ----------

struct PendingEntry {
    std::string token;
    std::string sessionId;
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
    HookTransitionResult applyEvent(const ParsedHookEvent& ev, int64_t nowSec) {
        HookTransitionResult out;
        out.recognized = true;
        out.sessionId = ev.fullSessionId;

        const int64_t activitySec = (ev.timestampSec >= kMinValidEpochSec) ? ev.timestampSec : nowSec;

        auto dismissExistingPending = [&](std::string reason) {
            auto pit = pending_.find(ev.fullSessionId);
            if (pit != pending_.end()) {
                out.dismissed = DismissedPending{ev.fullSessionId, pit->second.token, "{}", std::move(reason)};
                pending_.erase(pit);
            }
        };

        // 1. 会话结束 / 停止：立即消解挂起审批并关闭小岛上的对应卡片
        if (ev.kind == HookEventKind::SessionEnd || ev.kind == HookEventKind::Stop ||
            ev.kind == HookEventKind::SubagentStop) {
            dismissExistingPending(ev.kind == HookEventKind::SessionEnd ? "会话已结束" : "终端已停止");
            if (ev.kind == HookEventKind::SessionEnd || ev.kind == HookEventKind::Stop) {
                sessions_.erase(ev.fullSessionId);
                out.removedSession = true;
                return out;
            }
            // SubagentStop：如存在主会话则恢复为运行态
            if (auto sit = sessions_.find(ev.fullSessionId); sit != sessions_.end()) {
                clearPendingFields(sit->second);
                sit->second.status = SessionStatus::Running;
                sit->second.statusText = statusString(SessionStatus::Running);
                sit->second.stale = false;
                sit->second.lastActivitySec = activitySec;
                sit->second.lastFeedback = "子任务已完成";
                sit->second.lastFeedbackAtSec = nowSec;
                out.updatedSession = sit->second;
            }
            return out;
        }

        // 2. 异步活动钩子（PostToolUse / PostToolUseFailure / UserPromptSubmit）：
        // 用户已在终端直接确认/拒绝或提交新提示 -> 立即消解挂起审批并切回正常态
        if (ev.kind == HookEventKind::PostToolUse || ev.kind == HookEventKind::PostToolUseFailure ||
            ev.kind == HookEventKind::UserPromptSubmit) {
            const std::string reason = (ev.kind == HookEventKind::UserPromptSubmit)
                                           ? "终端已提交新提示"
                                           : "终端已处理审批";
            dismissExistingPending(reason);
            AiSession& sess = upsertBaseSession(ev, activitySec);
            clearPendingFields(sess);
            sess.approvalResolved = true;
            sess.status = (ev.kind == HookEventKind::UserPromptSubmit) ? SessionStatus::Thinking : SessionStatus::Running;
            sess.statusText = statusString(sess.status);
            sess.stale = false;
            if (ev.kind == HookEventKind::UserPromptSubmit) sess.currentTool.clear();
            if (out.dismissed) {
                sess.lastFeedback = reason;
                sess.lastFeedbackAtSec = nowSec;
            }
            out.updatedSession = sess;
            return out;
        }

        // 3. 上下文压缩钩子（PreCompact / PostCompact）
        if (ev.kind == HookEventKind::PreCompact) {
            dismissExistingPending("进入上下文压缩");
            AiSession& sess = upsertBaseSession(ev, activitySec);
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
            dismissExistingPending("上下文压缩完成");
            AiSession& sess = upsertBaseSession(ev, activitySec);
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

        // 4. 阻塞式权限审批 / AskUserQuestion 问答
        if (ev.blocking) {
            dismissExistingPending("新审批请求替换旧请求");
            AiSession& sess = upsertBaseSession(ev, activitySec);
            sess.status = SessionStatus::WaitingApproval;
            sess.statusText = statusString(SessionStatus::WaitingApproval);
            sess.hookWaiting = true;
            sess.approvalResolved = false;
            sess.stale = false;
            sess.pendingSinceSec = nowSec;
            sess.promptKind = ev.isQuestion ? PromptKind::Question : PromptKind::Permission;
            sess.approvalId = ev.approvalId;
            sess.approvalPrompt = ev.approvalPrompt;
            sess.questionHeader = ev.questionHeader;
            sess.questionText = ev.questionText;
            sess.options = ev.options;

            const std::string token = "hook-" + std::to_string(++tokenSeq_);
            pending_[ev.fullSessionId] = PendingEntry{token, ev.fullSessionId, nowSec};
            out.blocking = true;
            out.pendingToken = token;
            out.updatedSession = sess;
            return out;
        }

        // 5. 非阻塞 PreToolUse / Heartbeat / 其他活跃事件
        AiSession& sess = upsertBaseSession(ev, activitySec);
        if (!sess.hookWaiting) {
            sess.status = ev.toolName.empty() ? SessionStatus::Running : SessionStatus::ToolUse;
            sess.statusText = statusString(sess.status);
            sess.stale = false;
        }
        out.updatedSession = sess;
        return out;
    }

    /// 处理用户交互决策（approve / reject / reply / handoff / cancel）。
    std::optional<DismissedPending> resolveAction(std::string_view sessionId,
                                                  std::string_view action,
                                                  std::string_view reply,
                                                  int64_t nowSec,
                                                  AiSession* outUpdated = nullptr) {
        const std::string sid(sessionId);
        auto sit = sessions_.find(sid);
        if (sit == sessions_.end()) return std::nullopt;

        const std::string act = toLowerAscii(trimAscii(action));
        const std::string decisionJson = buildNativeHookDecisionJson(sit->second, act, reply);
        const std::string feedback = isHandoffOrCancelAction(act)
                                         ? "已交还终端"
                                         : (act == "approve" ? "已批准" : (act == "reject" ? "已拒绝" : "已回复"));

        std::optional<DismissedPending> woken;
        if (auto pit = pending_.find(sid); pit != pending_.end()) {
            woken = DismissedPending{sid, pit->second.token, decisionJson, feedback};
            pending_.erase(pit);
        }

        clearPendingFields(sit->second);
        sit->second.approvalResolved = true;
        sit->second.status = SessionStatus::Running;
        sit->second.statusText = statusString(SessionStatus::Running);
        sit->second.stale = false;
        sit->second.lastFeedback = feedback;
        sit->second.lastFeedbackAtSec = nowSec;
        if (outUpdated) *outUpdated = sit->second;
        return woken;
    }

    /// 客户端退出或管道断开：仅当 token 匹配当前挂起项时安全回收，防止误删新请求。
    bool onClientDisconnected(std::string_view sessionId, std::string_view token, int64_t nowSec) {
        const std::string sid(sessionId);
        auto pit = pending_.find(sid);
        if (pit == pending_.end() || pit->second.token != token) return false;
        pending_.erase(pit);
        if (auto sit = sessions_.find(sid); sit != sessions_.end()) {
            clearPendingFields(sit->second);
            sit->second.status = SessionStatus::Running;
            sit->second.statusText = statusString(SessionStatus::Running);
            sit->second.lastFeedback = "终端连接已断开，审批已关闭";
            sit->second.lastFeedbackAtSec = nowSec;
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
        for (auto it = pending_.begin(); it != pending_.end();) {
            if (it->second.createdAtSec > 0 && nowSec - it->second.createdAtSec >= timeout) {
                const std::string sid = it->first;
                res.timedOutApprovals.push_back(
                    DismissedPending{sid, it->second.token, "{}", "审批超时，已交还终端"});
                it = pending_.erase(it);
                if (auto sit = sessions_.find(sid); sit != sessions_.end()) {
                    clearPendingFields(sit->second);
                    sit->second.status = SessionStatus::Running;
                    sit->second.statusText = statusString(SessionStatus::Running);
                    sit->second.lastFeedback = "审批超时，已交还终端";
                    sit->second.lastFeedbackAtSec = nowSec;
                }
                res.changed = true;
            } else {
                ++it;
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
    const std::unordered_map<std::string, PendingEntry>& pending() const { return pending_; }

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
        sess.promptKind = PromptKind::None;
        sess.approvalId.clear();
        sess.approvalPrompt.clear();
        sess.questionHeader.clear();
        sess.questionText.clear();
        sess.options.clear();
    }

    AiSession& upsertBaseSession(const ParsedHookEvent& ev, int64_t activitySec) {
        auto& sess = sessions_[ev.fullSessionId];
        sess.id = ev.fullSessionId;
        sess.agent = ev.agent;
        sess.agentId = agentIdString(ev.agent);
        sess.displayName = agentDisplayName(ev.agent);
        if (!ev.project.empty()) sess.project = ev.project;
        if (!ev.toolName.empty()) sess.currentTool = ev.toolName;
        if (!ev.eventName.empty()) sess.hookEventName = ev.eventName;
        sess.lastActivitySec = activitySec;
        return sess;
    }

    uint64_t tokenSeq_ = 0;
    std::unordered_map<std::string, AiSession> sessions_;
    std::unordered_map<std::string, PendingEntry> pending_;
};

} // namespace island::ai_session::hooks
