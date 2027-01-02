#include "ai_session.h"
#include "ai_session_hooks.h"
#include "ai_session_routing.h"
#include "json_escape.h"
#include "pipe_security_win32.h"
#include "utf8_util.h"

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <winsock2.h>
#include <ws2tcpip.h>
#include <windows.h>
#include <tlhelp32.h>
#endif

#include "ai_session_http_security.h"

#include <algorithm>
#include <cctype>
#include <charconv>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <ctime>
#include <fstream>
#include <map>
#include <set>
#include <sstream>
#include <unordered_map>

namespace island::ai_session {
namespace {

constexpr int64_t kMinValidEpochSec = 1577836800LL; // 2020-01-01T00:00:00Z
constexpr int64_t kMaxValidEpochSec = 4102444800LL; // 2100-01-01T00:00:00Z
constexpr double kMaxValidEpochMs = 4102444800000.0;
constexpr int64_t kMaxFutureSkewSec = 300LL;
constexpr size_t kMaxSessionFileBytes = 2 * 1024 * 1024;
constexpr size_t kMaxFilesPerAgent = 64;

std::string toLowerAscii(std::string_view s) {
    std::string out;
    out.reserve(s.size());
    for (unsigned char ch : s) {
        out.push_back(static_cast<char>(std::tolower(ch)));
    }
    return out;
}

std::string trimAscii(std::string_view s) {
    size_t start = 0;
    while (start < s.size() && std::isspace(static_cast<unsigned char>(s[start]))) ++start;
    size_t end = s.size();
    while (end > start && std::isspace(static_cast<unsigned char>(s[end - 1]))) --end;
    return std::string(s.substr(start, end - start));
}

int64_t currentUnixSec() {
    return std::chrono::duration_cast<std::chrono::seconds>(
               std::chrono::system_clock::now().time_since_epoch())
        .count();
}

std::filesystem::path envPath(const wchar_t* wname, const char* asciiName) {
#ifdef _WIN32
    (void)asciiName;
    DWORD needed = GetEnvironmentVariableW(wname, nullptr, 0);
    if (needed == 0) return {};
    std::wstring wval(needed, L'\0');
    DWORD got = GetEnvironmentVariableW(wname, wval.data(), needed);
    if (got == 0) return {};
    wval.resize(got);
    return std::filesystem::path(std::move(wval));
#else
    (void)wname;
    const char* v = std::getenv(asciiName);
    return v ? std::filesystem::path(v) : std::filesystem::path{};
#endif
}

bool isTokenBoundary(char c) {
    return c == ' ' || c == '\t' || c == '"' || c == '\'' || c == '/' || c == '\\' ||
           c == ':' || c == ';' || c == '@' || c == '.' || c == '-' || c == '_';
}

bool containsToken(std::string_view haystackLower, std::string_view needleLower) {
    if (needleLower.empty() || haystackLower.size() < needleLower.size()) return false;
    size_t pos = 0;
    while ((pos = haystackLower.find(needleLower, pos)) != std::string_view::npos) {
        bool leftOk = (pos == 0) || isTokenBoundary(haystackLower[pos - 1]);
        size_t after = pos + needleLower.size();
        bool rightOk = (after == haystackLower.size()) || isTokenBoundary(haystackLower[after]);
        if (leftOk && rightOk) return true;
        pos += 1;
    }
    return false;
}

// ---------- Minimal, strict UTF-8 JSON parser (zero external deps, cross-platform) ----------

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
        return hooks::decodeJsonStringLiteral(src_, pos_);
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
        ++pos_; // '['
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
        ++pos_; // '{'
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

std::optional<JsonNode> parseJson(std::string_view text) {
    JsonParser parser(text);
    return parser.parse();
}

std::string jsonEscape(std::string_view s) {
    return island::json_util::jsonEscape(s);
}

std::optional<int64_t> extractTimestamp(const JsonNode& obj) {
    static constexpr const char* kKeys[] = {
        "timestamp", "updatedAt", "updated_at", "lastActivityAt", "last_activity_at",
        "ts", "time", "createdAt", "created_at",
    };
    for (const char* key : kKeys) {
        if (const auto* v = obj.get(key)) {
            if (v->type == JsonNode::Type::String) {
                if (auto ts = parseStrictTimestampSec(v->strVal)) return ts;
            } else if (v->type == JsonNode::Type::Number) {
                if (auto ts = parseStrictEpochNumber(v->numVal)) return ts;
            }
        }
    }
    return std::nullopt;
}

struct ParsedState {
    bool recognized = false;
    bool terminal = false;
    bool isSubagent = false;
    SessionStatus status = SessionStatus::Running;
    std::string currentTool;
    std::string approvalId;
    std::string approvalPrompt;
    std::string project;
    std::string gitBranch;
    std::string sessionId;
    std::filesystem::path responseFile;
    int64_t timestampSec = 0;
};

std::string shortBaseName(std::string_view p) {
    while (!p.empty() && (p.back() == '/' || p.back() == '\\')) p.remove_suffix(1);
    if (p.empty()) return {};
    const auto slash = p.find_last_of("/\\");
    return std::string(slash == std::string_view::npos ? p : p.substr(slash + 1));
}

std::string compactOneLine(std::string_view raw, size_t maxBytes = 44) {
    std::string out;
    out.reserve(std::min<size_t>(raw.size(), maxBytes + 4));
    bool prevSpace = false;
    for (unsigned char ch : raw) {
        if (ch == '\r' || ch == '\n') break;
        if (ch == '\t' || ch == ' ') {
            if (!out.empty() && !prevSpace) out.push_back(' ');
            prevSpace = true;
            continue;
        }
        prevSpace = false;
        out.push_back(static_cast<char>(ch));
        if (out.size() >= maxBytes + 12) break;
    }
    return hooks::truncateUtf8Safe(trimAscii(out), maxBytes);
}

std::string describeToolActivityFromNode(std::string_view toolName, const JsonNode* inputNode, std::string_view rawFallback = {}) {
    const std::string trimmedName = trimAscii(toolName);
    if (trimmedName.empty()) return {};
    const std::string lower = toLowerAscii(trimmedName);

    auto pickStr = [&](std::initializer_list<const char*> keys) -> std::string {
        if (inputNode && inputNode->type == JsonNode::Type::Object) {
            for (const char* k : keys) {
                if (auto v = inputNode->str(k); v && !v->empty()) return *v;
            }
        }
        return {};
    };

    // MCP 工具命名规范：mcp__<server>__<action>
    if (lower.starts_with("mcp__")) {
        std::string_view rest = std::string_view(trimmedName).substr(5);
        const auto sep = rest.find("__");
        if (sep != std::string_view::npos) {
            std::string server(rest.substr(0, sep));
            std::string action(rest.substr(sep + 2));
            return hooks::truncateUtf8Safe("MCP " + server + ": " + action, 56);
        }
    }

    if (lower == "bash" || lower == "powershell" || lower == "shell" ||
        lower == "exec_command" || lower == "run_command" || lower == "run_shell_command") {
        std::string cmd = pickStr({"command", "cmd", "commandline", "CommandLine", "toolSummary"});
        if (cmd.empty() && !rawFallback.empty()) cmd = std::string(rawFallback);
        const std::string brief = compactOneLine(cmd, 38);
        return brief.empty() ? "运行命令" : ("运行 " + brief);
    }
    if (lower == "read" || lower == "read_file" || lower == "view_file" || lower == "cat") {
        std::string fp = pickStr({"file_path", "path", "AbsolutePath", "Path"});
        const std::string name = shortBaseName(fp);
        return name.empty() ? "读取文件" : ("读取 " + hooks::truncateUtf8Safe(name, 38));
    }
    if (lower == "edit" || lower == "multiedit" || lower == "edit_file" ||
        lower == "replace_file_content" || lower == "multi_replace_file_content" || lower == "apply_patch") {
        std::string fp = pickStr({"file_path", "path", "TargetFile", "Path"});
        const std::string name = shortBaseName(fp);
        return name.empty() ? "编辑代码" : ("编辑 " + hooks::truncateUtf8Safe(name, 38));
    }
    if (lower == "write" || lower == "write_file" || lower == "write_to_file") {
        std::string fp = pickStr({"file_path", "path", "TargetFile", "Path"});
        const std::string name = shortBaseName(fp);
        return name.empty() ? "写入文件" : ("写入 " + hooks::truncateUtf8Safe(name, 38));
    }
    if (lower == "grep" || lower == "grep_search" || lower == "search_files") {
        std::string pat = pickStr({"pattern", "query", "Query"});
        const std::string brief = compactOneLine(pat, 36);
        return brief.empty() ? "检索代码" : ("检索 " + brief);
    }
    if (lower == "glob" || lower == "find_by_name" || lower == "list_dir") {
        std::string pat = pickStr({"pattern", "Pattern", "path"});
        const std::string brief = compactOneLine(pat, 36);
        return brief.empty() ? "查找文件" : ("查找 " + brief);
    }
    if (lower == "websearch" || lower == "search_web") {
        std::string q = pickStr({"query", "q"});
        const std::string brief = compactOneLine(q, 36);
        return brief.empty() ? "网页搜索" : ("搜索 " + brief);
    }
    if (lower == "webfetch" || lower == "read_url_content") {
        std::string u = pickStr({"url", "Url"});
        const std::string brief = compactOneLine(u, 36);
        return brief.empty() ? "抓取网页" : ("读取 " + brief);
    }
    if (lower == "task" || lower == "agent" || lower == "invoke_subagent") {
        std::string desc = pickStr({"description", "prompt", "Role"});
        const std::string brief = compactOneLine(desc, 36);
        return brief.empty() ? "委派子任务" : ("子任务 " + brief);
    }
    return hooks::truncateUtf8Safe(trimmedName, 48);
}

bool isTerminalWord(std::string_view lower) {
    return lower == "completed" || lower == "complete" || lower == "ended" || lower == "exited" ||
           lower == "closed" || lower == "terminated" || lower == "cancelled" || lower == "canceled" ||
           lower == "idle" || lower == "stopped" || lower == "done" || lower == "error" || lower == "failed" ||
           lower == "session_end" || lower == "turn_complete" || lower == "task_complete";
}

std::optional<SessionStatus> parseActiveStatusWord(std::string_view lower) {
    if (lower == "waiting_approval" || lower == "awaiting_approval" || lower == "needs_approval" ||
        lower == "permission_request" || lower == "approval_required" || lower == "waiting_permission") {
        return SessionStatus::WaitingApproval;
    }
    if (lower == "tool_use" || lower == "tool_call" || lower == "executing_tool" || lower == "function_call") {
        return SessionStatus::ToolUse;
    }
    if (lower == "thinking" || lower == "reasoning" || lower == "planning") {
        return SessionStatus::Thinking;
    }
    if (lower == "compacting" || lower == "pre_compact" || lower == "precompact") {
        return SessionStatus::Compacting;
    }
    if (lower == "stale" || lower == "degraded") {
        return SessionStatus::Stale;
    }
    if (lower == "running" || lower == "active" || lower == "working" || lower == "in_progress" ||
        lower == "assistant" || lower == "streaming") {
        return SessionStatus::Running;
    }
    return std::nullopt;
}

std::string projectBaseName(std::string_view cwd) {
    while (!cwd.empty() && (cwd.back() == '/' || cwd.back() == '\\')) cwd.remove_suffix(1);
    if (cwd.empty()) return {};
    auto slash = cwd.find_last_of("/\\");
    return std::string(slash == std::string_view::npos ? cwd : cwd.substr(slash + 1));
}

bool parseSessionObject(const JsonNode& obj, ParsedState& out) {
    if (obj.type != JsonNode::Type::Object) return false;
    auto ts = extractTimestamp(obj);
    if (!ts) {
        if (const auto* payload = obj.get("payload"); payload && payload->type == JsonNode::Type::Object) {
            ts = extractTimestamp(*payload);
        }
    }
    if (!ts) return false;
    out.timestampSec = *ts;

    if (auto sid = obj.str("sessionId"); sid && !sid->empty()) out.sessionId = *sid;
    else if (auto sid2 = obj.str("session_id"); sid2 && !sid2->empty()) out.sessionId = *sid2;
    else if (auto sid3 = obj.str("id"); sid3 && !sid3->empty()) out.sessionId = *sid3;

    if (auto proj = obj.str("project"); proj && !proj->empty()) out.project = *proj;
    else if (auto cwd = obj.str("cwd"); cwd && !cwd->empty()) out.project = projectBaseName(*cwd);
    else if (auto ws = obj.str("workspace"); ws && !ws->empty()) out.project = projectBaseName(*ws);

    if (auto gb = obj.str("gitBranch"); gb && !gb->empty()) out.gitBranch = *gb;
    else if (auto gb2 = obj.str("git_branch"); gb2 && !gb2->empty()) out.gitBranch = *gb2;

    // 过滤 Codex 子代理 rollout 文件（source.subagent 或 parent_thread_id 非空），防止子任务污染主灵动岛
    if (const auto* payload = obj.get("payload"); payload && payload->type == JsonNode::Type::Object) {
        if (const auto* src = payload->get("source"); src && src->type == JsonNode::Type::Object) {
            if (src->get("subagent") != nullptr) {
                out.isSubagent = true;
            }
        }
        if (auto pt = payload->str("parent_thread_id"); pt && !pt->empty()) {
            out.isSubagent = true;
        }
        if (out.gitBranch.empty()) {
            if (const auto* gitObj = payload->get("git"); gitObj && gitObj->type == JsonNode::Type::Object) {
                if (auto br = gitObj->str("branch"); br && !br->empty()) out.gitBranch = *br;
            }
        }
    }

    // 提取干净的用户指令首行摘要（过滤 <USER_REQUEST> / <CONTEXT_SUMMARY> 等包装标签）
    auto extractUserPromptSummary = [](std::string_view raw) -> std::string {
        std::string cleaned;
        cleaned.reserve(std::min<size_t>(raw.size(), 256));
        bool inTag = false;
        for (size_t i = 0; i < raw.size() && cleaned.size() < 160; ++i) {
            const char c = raw[i];
            if (c == '<') { inTag = true; continue; }
            if (c == '>') { inTag = false; continue; }
            if (inTag) continue;
            if (c == '\r' || c == '\n') {
                if (!cleaned.empty()) break;
                continue;
            }
            if ((c == ' ' || c == '\t') && cleaned.empty()) continue;
            cleaned.push_back(c);
        }
        return compactOneLine(cleaned, 44);
    };

    // Antigravity transcript.jsonl 专用精准状态机（step_index + type: PLANNER_RESPONSE / GENERIC / USER_INPUT）：
    // - PLANNER_RESPONSE 含非空 tool_calls => 模型正在发起工具调用（ToolUse，解析真实工具名与目标）；
    // - PLANNER_RESPONSE 无 tool_calls 且 status == DONE/COMPLETED/CANCELLED/ERROR => 本轮最终回复已送达用户、Agent 已空闲停下（terminal = true），绝不滞留假“思考中”！
    // - USER_INPUT => 用户刚发出新指令，模型开始处理（Thinking，"开始处理指令 <摘要>"）；
    // - GENERIC => 工具执行中或刚落盘返回结果等待模型下一步推理。
    if (obj.get("step_index") != nullptr) {
        const std::string stype = toLowerAscii(obj.str("type").value_or(""));
        const std::string src = toLowerAscii(obj.str("source").value_or(""));
        const std::string st = toLowerAscii(obj.str("status").value_or(""));
        out.recognized = true;
        if (stype == "planner_response") {
            const auto* toolCalls = obj.get("tool_calls");
            if (toolCalls && toolCalls->type == JsonNode::Type::Array && !toolCalls->arrVal.empty()) {
                out.terminal = false;
                out.status = SessionStatus::ToolUse;
                const auto& lastCall = toolCalls->arrVal.back();
                if (lastCall.type == JsonNode::Type::Object) {
                    const std::string tname = lastCall.str("name").value_or("");
                    const auto* argsNode = lastCall.get("args");
                    out.currentTool = describeToolActivityFromNode(tname, argsNode);
                }
                if (out.currentTool.empty()) out.currentTool = "执行工具步骤";
                return true;
            }
            if (st == "done" || st == "completed" || st == "cancelled" || st == "canceled" || st == "error" || st == "failed") {
                // 没有 tool_calls 且已 DONE：本轮已回复完毕进入空闲，立刻下岛不挂假转圈
                out.terminal = true;
                return true;
            }
            out.terminal = false;
            out.status = SessionStatus::Thinking;
            out.currentTool = "正在思考规划";
            return true;
        }
        if (src == "user" || stype == "user_input") {
            out.terminal = false;
            out.status = SessionStatus::Thinking;
            const std::string brief = obj.str("content") ? extractUserPromptSummary(*obj.str("content")) : std::string{};
            out.currentTool = brief.empty() ? "开始处理指令" : ("开始处理指令 " + brief);
            return true;
        }
        if (stype == "generic") {
            out.terminal = false;
            if (st == "running" || st == "pending" || st == "in_progress") {
                out.status = SessionStatus::ToolUse;
                out.currentTool = "运行工具步骤";
            } else {
                out.status = SessionStatus::Thinking;
                out.currentTool = "分析执行结果";
            }
            return true;
        }
        if (st == "done" || st == "completed" || st == "error" || st == "failed") {
            out.terminal = true;
            return true;
        }
        out.terminal = false;
        out.status = SessionStatus::Running;
        out.currentTool = "会话活跃中";
        return true;
    }

    // Codex rollout-*.jsonl 专用事件语义解析（event_msg / response_item）
    if (auto topType = obj.str("type"); topType && (*topType == "event_msg" || *topType == "response_item")) {
        if (const auto* payload = obj.get("payload"); payload && payload->type == JsonNode::Type::Object) {
            const std::string ptype = toLowerAscii(payload->str("type").value_or(""));
            if (ptype == "user_message") {
                out.recognized = true;
                out.terminal = false;
                out.status = SessionStatus::Thinking;
                std::string rawMsg = payload->str("message").value_or(payload->str("text").value_or(""));
                const std::string brief = extractUserPromptSummary(rawMsg);
                out.currentTool = brief.empty() ? "开始处理指令" : ("开始处理指令 " + brief);
                return true;
            }
            if (ptype == "task_complete" || ptype == "turn_complete" || ptype == "agent_message") {
                out.recognized = true;
                out.terminal = true;
                return true;
            }
            if (ptype == "function_call" || ptype == "custom_tool_call") {
                out.recognized = true;
                out.terminal = false;
                out.status = SessionStatus::ToolUse;
                const std::string name = payload->str("name").value_or("");
                const std::string argsRaw = payload->str("arguments").value_or(payload->str("input").value_or(""));
                std::optional<JsonNode> parsedArgs;
                if (!argsRaw.empty() && argsRaw.front() == '{') {
                    parsedArgs = parseJson(argsRaw);
                }
                out.currentTool = describeToolActivityFromNode(name, parsedArgs ? &(*parsedArgs) : nullptr, argsRaw);
                if (auto cid = payload->str("call_id"); cid && !cid->empty()) out.approvalId = *cid;
                return true;
            }
            if (ptype == "function_call_output" || ptype == "custom_tool_call_output") {
                out.recognized = true;
                out.terminal = false;
                out.status = SessionStatus::Thinking;
                return true;
            }
        }
    }

    // 安全红线（P0-1）：严禁采信外部会话 JSON 传入的 responseFile/response_file 路径，避免任意文件覆写。

    auto inspectNode = [&](const JsonNode& node) {
        if (auto tool = node.str("currentTool"); tool && !tool->empty()) out.currentTool = *tool;
        else if (auto tool2 = node.str("current_tool"); tool2 && !tool2->empty()) out.currentTool = *tool2;
        else if (auto tool3 = node.str("tool"); tool3 && !tool3->empty()) out.currentTool = *tool3;
        else if (auto tool4 = node.str("toolName"); tool4 && !tool4->empty()) out.currentTool = *tool4;

        if (auto aid = node.str("approvalId"); aid && !aid->empty()) out.approvalId = *aid;
        else if (auto aid2 = node.str("approval_id"); aid2 && !aid2->empty()) out.approvalId = *aid2;
        else if (auto tcid = node.str("toolCallId"); tcid && !tcid->empty()) out.approvalId = *tcid;

        if (auto ap = node.str("approvalPrompt"); ap && !ap->empty()) out.approvalPrompt = *ap;
        else if (auto ap2 = node.str("approval_prompt"); ap2 && !ap2->empty()) out.approvalPrompt = *ap2;
        else if (auto ap3 = node.str("prompt"); ap3 && !ap3->empty()) out.approvalPrompt = *ap3;

        if (const auto* pending = node.get("pendingApproval"); pending && pending->type == JsonNode::Type::Object) {
            out.recognized = true;
            out.terminal = false;
            out.status = SessionStatus::WaitingApproval;
            if (auto id = pending->str("id"); id && !id->empty()) out.approvalId = *id;
            if (auto tool = pending->str("tool"); tool && !tool->empty()) out.currentTool = *tool;
            if (auto prompt = pending->str("prompt"); prompt && !prompt->empty()) out.approvalPrompt = *prompt;
            else if (auto cmd = pending->str("command"); cmd && !cmd->empty()) out.approvalPrompt = *cmd;
            return;
        }

        for (const char* key : {"status", "state", "phase", "type", "event"}) {
            if (auto val = node.str(key); val && !val->empty()) {
                auto lower = toLowerAscii(*val);
                if (isTerminalWord(lower)) {
                    out.recognized = true;
                    out.terminal = true;
                    return;
                }
                if (auto st = parseActiveStatusWord(lower)) {
                    out.recognized = true;
                    out.terminal = false;
                    out.status = *st;
                    return;
                }
            }
        }
    };

    inspectNode(obj);
    if (!out.recognized) {
        if (const auto* payload = obj.get("payload"); payload && payload->type == JsonNode::Type::Object) {
            inspectNode(*payload);
            if (out.project.empty()) {
                if (auto cwd = payload->str("cwd"); cwd && !cwd->empty()) out.project = projectBaseName(*cwd);
            }
        }
    }

    // Claude / Gemini message content blocks: 精细解析 tool_use / thinking / stop_reason / tool_result
    if (!out.recognized) {
        if (const auto* msg = obj.get("message"); msg && msg->type == JsonNode::Type::Object) {
            const std::string role = msg->str("role").value_or("");
            if (role == "assistant") {
                bool sawToolUse = false;
                bool sawThinking = false;
                if (const auto* content = msg->get("content"); content && content->type == JsonNode::Type::Array) {
                    for (const auto& block : content->arrVal) {
                        if (block.type != JsonNode::Type::Object) continue;
                        const std::string btype = block.str("type").value_or("");
                        if (btype == "tool_use") {
                            sawToolUse = true;
                            out.recognized = true;
                            out.terminal = false;
                            out.status = SessionStatus::ToolUse;
                            const std::string name = block.str("name").value_or("");
                            out.currentTool = describeToolActivityFromNode(name, block.get("input"));
                            if (auto id = block.str("id"); id && !id->empty()) out.approvalId = *id;
                        } else if (btype == "thinking") {
                            sawThinking = true;
                        }
                    }
                }
                if (!sawToolUse) {
                    const std::string stopReason = toLowerAscii(msg->str("stop_reason").value_or(""));
                    if (stopReason == "end_turn" || stopReason == "stop_sequence") {
                        out.recognized = true;
                        out.terminal = true;
                    } else if (sawThinking) {
                        out.recognized = true;
                        out.terminal = false;
                        out.status = SessionStatus::Thinking;
                    }
                }
            } else if (role == "user") {
                if (const auto* content = msg->get("content"); content && content->type == JsonNode::Type::Array) {
                    for (const auto& block : content->arrVal) {
                        if (block.type == JsonNode::Type::Object && block.str("type").value_or("") == "tool_result") {
                            out.recognized = true;
                            out.terminal = false;
                            out.status = SessionStatus::Thinking;
                            break;
                        }
                    }
                }
            }
        }
    }

    return out.recognized;
}

std::optional<std::string> readTailUtf8(const std::filesystem::path& path) {
    std::ifstream f(path, std::ios::binary | std::ios::ate);
    if (!f) return std::nullopt;
    auto sz = f.tellg();
    if (sz <= 0) return std::nullopt;
    uint64_t total = static_cast<uint64_t>(sz);
    uint64_t start = total > kMaxSessionFileBytes ? (total - kMaxSessionFileBytes) : 0;
    size_t toRead = static_cast<size_t>(total - start);
    f.seekg(static_cast<std::streamoff>(start));
    std::string buf(toRead, '\0');
    if (!f.read(buf.data(), static_cast<std::streamsize>(toRead))) return std::nullopt;
    if (start > 0) {
        auto nl = buf.find('\n');
        if (nl != std::string::npos) buf.erase(0, nl + 1);
    }
    return buf;
}

template <typename StateT>
void consumeJsonlSessionLine(std::string_view line,
                             std::string& inheritedSessionId,
                             std::string& inheritedProject,
                             std::optional<StateT>& latest) {
    auto trimmed = trimAscii(line);
    if (trimmed.empty() || trimmed.front() != '{') return;
    auto node = parseJson(trimmed);
    if (!node || node->type != JsonNode::Type::Object) return;

    // Carry forward sessionId / project / subagent flag from earlier header lines (e.g. session_meta)
    if (auto sid = node->str("sessionId"); sid && !sid->empty()) inheritedSessionId = *sid;
    else if (auto sid2 = node->str("session_id"); sid2 && !sid2->empty()) inheritedSessionId = *sid2;
    if (auto cwd = node->str("cwd"); cwd && !cwd->empty()) inheritedProject = projectBaseName(*cwd);
    bool lineMarksSubagent = false;
    std::string lineGitBranch = node->str("gitBranch").value_or("");
    if (const auto* payload = node->get("payload"); payload && payload->type == JsonNode::Type::Object) {
        if (auto pid = payload->str("id"); pid && !pid->empty() && inheritedSessionId.empty()) inheritedSessionId = *pid;
        if (auto cwd = payload->str("cwd"); cwd && !cwd->empty()) inheritedProject = projectBaseName(*cwd);
        if (const auto* src = payload->get("source"); src && src->type == JsonNode::Type::Object && src->get("subagent") != nullptr) {
            lineMarksSubagent = true;
        }
        if (auto pt = payload->str("parent_thread_id"); pt && !pt->empty()) {
            lineMarksSubagent = true;
        }
        if (lineGitBranch.empty()) {
            if (const auto* gitObj = payload->get("git"); gitObj && gitObj->type == JsonNode::Type::Object) {
                lineGitBranch = gitObj->str("branch").value_or("");
            }
        }
    }
    if (lineMarksSubagent) {
        if (!latest) latest.emplace();
        latest->isSubagent = true;
        latest->terminal = true;
        return;
    }
    if (latest && latest->isSubagent) {
        return;
    }

    ParsedState st;
    if (parseSessionObject(*node, st)) {
        if (st.isSubagent) {
            if (!latest) latest.emplace();
            latest->isSubagent = true;
            latest->terminal = true;
            return;
        }
        if (st.sessionId.empty()) st.sessionId = inheritedSessionId;
        if (st.project.empty()) st.project = inheritedProject;
        if (st.gitBranch.empty()) st.gitBranch = lineGitBranch;
        if (!latest || st.timestampSec >= latest->timestampSec) {
            StateT converted{};
            converted.recognized = st.recognized;
            converted.terminal = st.terminal;
            converted.isSubagent = st.isSubagent;
            converted.status = st.status;
            converted.currentTool = std::move(st.currentTool);
            converted.approvalId = std::move(st.approvalId);
            converted.approvalPrompt = std::move(st.approvalPrompt);
            converted.project = std::move(st.project);
            converted.gitBranch = std::move(st.gitBranch);
            converted.sessionId = std::move(st.sessionId);
            converted.timestampSec = st.timestampSec;
            latest = std::move(converted);
        }
    }
}

std::optional<ParsedState> parseSessionFile(const std::filesystem::path& path) {
    auto raw = readTailUtf8(path);
    if (!raw || raw->empty()) return std::nullopt;

    auto ext = toLowerAscii(path.extension().string());
    if (ext == ".jsonl") {
        std::optional<ParsedState> latest;
        std::string inheritedSessionId;
        std::string inheritedProject;
        size_t pos = 0;
        while (pos < raw->size()) {
            auto nl = raw->find('\n', pos);
            std::string_view line = (nl == std::string::npos)
                                        ? std::string_view(*raw).substr(pos)
                                        : std::string_view(*raw).substr(pos, nl - pos);
            pos = (nl == std::string::npos) ? raw->size() : nl + 1;
            consumeJsonlSessionLine(line, inheritedSessionId, inheritedProject, latest);
        }
        return latest;
    }

    // Single JSON document
    auto doc = parseJson(*raw);
    if (!doc || doc->type != JsonNode::Type::Object) return std::nullopt;

    ParsedState st;
    if (parseSessionObject(*doc, st)) return st;

    // Gemini chat JSON: { "sessionId": "...", "messages": [ { "timestamp": "...", ... } ] }
    if (const auto* msgs = doc->get("messages"); msgs && msgs->type == JsonNode::Type::Array && !msgs->arrVal.empty()) {
        std::optional<ParsedState> latest;
        std::string sid = doc->str("sessionId").value_or(doc->str("id").value_or(""));
        std::string proj = doc->str("project").value_or(projectBaseName(doc->str("cwd").value_or("")));
        for (const auto& m : msgs->arrVal) {
            ParsedState mst;
            if (parseSessionObject(m, mst)) {
                if (mst.sessionId.empty()) mst.sessionId = sid;
                if (mst.project.empty()) mst.project = proj;
                if (!latest || mst.timestampSec >= latest->timestampSec) {
                    latest = std::move(mst);
                }
            }
        }
        return latest;
    }

    return std::nullopt;
}

void collectCandidateFiles(const std::filesystem::path& root,
                           AgentKind agent,
                           std::vector<std::filesystem::path>& out,
                           std::vector<IncrementalDirScanner::WatchedDir>* watchedDirs = nullptr) {
    std::error_code ec;
    if (watchedDirs) {
        IncrementalDirScanner::recordWatchedDir(*watchedDirs, root);
    }
    if (root.empty() || !std::filesystem::is_directory(root, ec)) return;

    std::vector<std::pair<std::filesystem::file_time_type, std::filesystem::path>> found;
    auto pushIfMatch = [&](const std::filesystem::directory_entry& e) {
        if (!e.is_regular_file(ec)) return;
        auto ext = toLowerAscii(e.path().extension().string());
        if (ext != ".json" && ext != ".jsonl") return;
        auto fname = toLowerAscii(e.path().filename().string());
        if (agent == AgentKind::Codex && ext == ".jsonl" && !fname.starts_with("rollout-") && !fname.starts_with("session")) {
            return;
        }
        auto wt = e.last_write_time(ec);
        if (!ec) found.emplace_back(wt, e.path());
    };

    auto scanDir = [&](const std::filesystem::path& dir, int maxDepth) {
        if (watchedDirs) {
            IncrementalDirScanner::recordWatchedDir(*watchedDirs, dir);
        }
        if (!std::filesystem::is_directory(dir, ec)) return;
        auto opts = std::filesystem::directory_options::skip_permission_denied;
        for (auto it = std::filesystem::recursive_directory_iterator(dir, opts, ec);
             !ec && it != std::filesystem::recursive_directory_iterator(); it.increment(ec)) {
            if (it.depth() > maxDepth) {
                it.disable_recursion_pending();
                continue;
            }
            if (watchedDirs && it->is_directory(ec) && !ec) {
                IncrementalDirScanner::recordWatchedDir(*watchedDirs, it->path());
            }
            pushIfMatch(*it);
            if (found.size() >= 512) break;
        }
    };

    if (agent == AgentKind::Claude) {
        scanDir(root / "projects", 3);
        scanDir(root / "sessions", 2);
    } else if (agent == AgentKind::Codex) {
        scanDir(root / "sessions", 4);
    } else if (agent == AgentKind::Gemini) {
        scanDir(root / "tmp", 3);
        scanDir(root / "sessions", 2);
    } else if (agent == AgentKind::Antigravity) {
        // 扫描 %USERPROFILE%\.gemini\antigravity\brain\<conversation-uuid>\.system_generated\logs\transcript.jsonl
        const auto brainDir = root / "antigravity" / "brain";
        if (watchedDirs) IncrementalDirScanner::recordWatchedDir(*watchedDirs, brainDir);
        if (std::filesystem::is_directory(brainDir, ec)) {
            for (auto it = std::filesystem::directory_iterator(brainDir, std::filesystem::directory_options::skip_permission_denied, ec);
                 !ec && it != std::filesystem::directory_iterator(); it.increment(ec)) {
                if (!it->is_directory(ec)) continue;
                const auto dirName = toLowerAscii(it->path().filename().string());
                if (dirName == "tempmediastorage" || dirName.empty()) continue;
                const auto logFile = it->path() / ".system_generated" / "logs" / "transcript.jsonl";
                if (watchedDirs) IncrementalDirScanner::recordWatchedDir(*watchedDirs, logFile.parent_path());
                if (std::filesystem::is_regular_file(logFile, ec)) {
                    auto wt = std::filesystem::last_write_time(logFile, ec);
                    if (!ec) found.emplace_back(wt, logFile);
                }
            }
        }
    }

    std::sort(found.begin(), found.end(), [](const auto& a, const auto& b) { return a.first > b.first; });
    for (size_t i = 0; i < found.size() && i < kMaxFilesPerAgent; ++i) {
        out.push_back(found[i].second);
    }
}

bool writeTextAtomic(const std::filesystem::path& path, std::string_view content) {
    std::error_code ec;
    if (path.has_parent_path()) {
        std::filesystem::create_directories(path.parent_path(), ec);
    }
    auto tmp = path;
    tmp += ".tmp";
    {
        std::ofstream f(tmp, std::ios::binary | std::ios::trunc);
        if (!f) return false;
        f.write(content.data(), static_cast<std::streamsize>(content.size()));
        f.flush();
        if (!f) return false;
    }
    std::filesystem::rename(tmp, path, ec);
    if (ec) {
        std::filesystem::remove(path, ec);
        ec.clear();
        std::filesystem::rename(tmp, path, ec);
    }
    return !ec;
}

std::string sanitizeSessionId(std::string_view raw) {
    std::string out;
    out.reserve(std::min<size_t>(raw.size(), 64));
    for (unsigned char c : raw) {
        // 严格禁止 '.' '/' '\' 防止任何路径穿越或保留文件名
        if (std::isalnum(c) || c == '-' || c == '_') {
            out.push_back(static_cast<char>(c));
        }
        if (out.size() >= 64) break;
    }
    return out;
}

std::string makeApprovalKey(const std::string& approvalId, const std::string& prompt, int64_t lastActivitySec) {
    if (!approvalId.empty()) return "id:" + approvalId;
    return "ts:" + std::to_string(lastActivitySec) + ":" + prompt.substr(0, 64);
}

} // namespace

std::string agentIdString(AgentKind agent) {
    switch (agent) {
    case AgentKind::Claude: return "claude";
    case AgentKind::Codex: return "codex";
    case AgentKind::Gemini: return "gemini";
    case AgentKind::Antigravity: return "antigravity";
    case AgentKind::Cursor: return "cursor";
    }
    return "claude";
}

std::string agentDisplayName(AgentKind agent) {
    switch (agent) {
    case AgentKind::Claude: return "Claude Code";
    case AgentKind::Codex: return "Codex CLI";
    case AgentKind::Gemini: return "Gemini CLI";
    case AgentKind::Antigravity: return "Antigravity";
    case AgentKind::Cursor: return "Cursor";
    }
    return "Claude Code";
}

std::string statusString(SessionStatus status) {
    switch (status) {
    case SessionStatus::Running: return "running";
    case SessionStatus::Thinking: return "thinking";
    case SessionStatus::ToolUse: return "tool_use";
    case SessionStatus::WaitingApproval: return "waiting_approval";
    case SessionStatus::Compacting: return "compacting";
    case SessionStatus::Stale: return "stale";
    }
    return "running";
}

std::string promptKindString(PromptKind kind) {
    switch (kind) {
    case PromptKind::Permission: return "permission";
    case PromptKind::Question: return "question";
    default: return "none";
    }
}

std::string describeToolActivity(std::string_view toolName, std::string_view rawInputJsonOrText) {
    std::optional<JsonNode> parsed;
    const auto trimmed = trimAscii(rawInputJsonOrText);
    if (!trimmed.empty() && trimmed.front() == '{') {
        parsed = parseJson(trimmed);
    }
    return describeToolActivityFromNode(toolName, parsed ? &(*parsed) : nullptr, trimmed);
}

std::string buildHookDecisionJson(const AiSession& session, std::string_view action, std::string_view reply) {
    return hooks::buildNativeHookDecisionJson(session, action, reply);
}

std::optional<int64_t> parseStrictEpochNumber(double raw) {
    if (!std::isfinite(raw) || raw <= 0.0 || raw > kMaxValidEpochMs) return std::nullopt;
    int64_t v = static_cast<int64_t>(raw);
    if (v >= 100000000000LL) v /= 1000; // milliseconds -> seconds
    if (v < kMinValidEpochSec || v > kMaxValidEpochSec) return std::nullopt;
    return v;
}

std::optional<int64_t> parseStrictTimestampSec(std::string_view raw) {
    auto s = trimAscii(raw);
    if (s.empty()) return std::nullopt;

    // ISO-8601: YYYY-MM-DD[T ]HH:MM:SS[.fff][Z|+HH:MM|-HH:MM]
    if (s.size() >= 19 && s[4] == '-' && s[7] == '-' && (s[10] == 'T' || s[10] == ' ') &&
        s[13] == ':' && s[16] == ':') {
        auto parseDigits = [&](size_t offset, size_t len, int& out) -> bool {
            if (offset + len > s.size()) return false;
            int val = 0;
            for (size_t i = 0; i < len; ++i) {
                char c = s[offset + i];
                if (c < '0' || c > '9') return false;
                val = val * 10 + (c - '0');
            }
            out = val;
            return true;
        };
        int y = 0, mo = 0, d = 0, h = 0, mi = 0, sc = 0;
        if (!parseDigits(0, 4, y) || !parseDigits(5, 2, mo) || !parseDigits(8, 2, d) ||
            !parseDigits(11, 2, h) || !parseDigits(14, 2, mi) || !parseDigits(17, 2, sc)) {
            return std::nullopt;
        }
        if (y < 2020 || mo < 1 || mo > 12 || d < 1 || d > 31 || h < 0 || h > 23 || mi < 0 || mi > 59 || sc < 0 || sc > 60) {
            return std::nullopt;
        }
        size_t idx = 19;
        if (idx < s.size() && s[idx] == '.') {
            ++idx;
            while (idx < s.size() && std::isdigit(static_cast<unsigned char>(s[idx]))) ++idx;
        }
        int tzOffsetSec = 0;
        if (idx < s.size()) {
            if (s[idx] == 'Z' || s[idx] == 'z') {
                ++idx;
            } else if (s[idx] == '+' || s[idx] == '-') {
                int sign = (s[idx] == '+') ? 1 : -1;
                ++idx;
                int tzh = 0, tzm = 0;
                if (!parseDigits(idx, 2, tzh)) return std::nullopt;
                idx += 2;
                if (idx < s.size() && s[idx] == ':') ++idx;
                if (idx + 2 <= s.size()) {
                    if (!parseDigits(idx, 2, tzm)) return std::nullopt;
                    idx += 2;
                }
                if (tzh > 14 || tzm > 59) return std::nullopt;
                tzOffsetSec = sign * (tzh * 3600 + tzm * 60);
            }
        }
        if (idx != s.size()) return std::nullopt;

        std::tm tm{};
        tm.tm_year = y - 1900;
        tm.tm_mon = mo - 1;
        tm.tm_mday = d;
        tm.tm_hour = h;
        tm.tm_min = mi;
        tm.tm_sec = sc;
#ifdef _WIN32
        time_t t = _mkgmtime(&tm);
#else
        time_t t = timegm(&tm);
#endif
        if (t <= 0) return std::nullopt;
        int64_t epoch = static_cast<int64_t>(t) - tzOffsetSec;
        if (epoch < kMinValidEpochSec) return std::nullopt;
        return epoch;
    }

    // Pure integer epoch string (seconds or milliseconds)
    int64_t v = 0;
    auto [ptr, ec] = std::from_chars(s.data(), s.data() + s.size(), v);
    if (ec == std::errc{} && ptr == s.data() + s.size()) {
        return parseStrictEpochNumber(static_cast<double>(v));
    }
    return std::nullopt;
}

bool processMatchesAgent(const RunningProcess& proc, AgentKind agent) {
    if (proc.pid == 0) return false;
    auto exe = toLowerAscii(proc.exeName);
    auto cmd = toLowerAscii(proc.commandLine);
    std::replace(cmd.begin(), cmd.end(), '\\', '/');
    auto title = toLowerAscii(proc.windowTitle);

    switch (agent) {
    case AgentKind::Claude:
        if (exe == "claude.exe" || exe == "claude" || exe == "claude-code.exe") return true;
        if (containsToken(cmd, "claude-code") || containsToken(cmd, "@anthropic-ai/claude-code") ||
            containsToken(cmd, "claude.js") || containsToken(cmd, "claude.mjs") || containsToken(cmd, "claude.cmd")) {
            return true;
        }
        if ((exe == "node.exe" || exe == "node" || exe == "bun.exe" || exe == "deno.exe") &&
            containsToken(cmd, "claude")) {
            return true;
        }
        return false;
    case AgentKind::Codex:
        if (exe == "codex.exe" || exe == "codex") return true;
        if (containsToken(cmd, "@openai/codex") || containsToken(cmd, "codex-cli") ||
            containsToken(cmd, "codex.js") || containsToken(cmd, "codex.mjs") || containsToken(cmd, "codex.cmd")) {
            return true;
        }
        if ((exe == "node.exe" || exe == "node" || exe == "bun.exe" || exe == "deno.exe") &&
            containsToken(cmd, "codex")) {
            return true;
        }
        return false;
    case AgentKind::Gemini:
        if (exe == "gemini.exe" || exe == "gemini") return true;
        if (containsToken(cmd, "@google/gemini-cli") || containsToken(cmd, "gemini-cli") ||
            containsToken(cmd, "gemini.js") || containsToken(cmd, "gemini.mjs") || containsToken(cmd, "gemini.cmd")) {
            return true;
        }
        if ((exe == "node.exe" || exe == "node" || exe == "bun.exe" || exe == "deno.exe") &&
            containsToken(cmd, "gemini")) {
            return true;
        }
        return false;
    case AgentKind::Antigravity:
        if (exe == "antigravity.exe" || exe == "agy.exe" || containsToken(cmd, "antigravity")) return true;
        return false;
    case AgentKind::Cursor:
        if (exe == "cursor.exe" || exe == "cursor-agent.exe" || containsToken(cmd, "cursor-agent")) return true;
        return false;
    }
    (void)title;
    return false;
}

#ifdef _WIN32
namespace {

struct UNICODE_STRING_LOCAL {
    USHORT Length;
    USHORT MaximumLength;
    PWSTR Buffer;
};

using NtQueryInformationProcessFn = LONG(WINAPI*)(HANDLE ProcessHandle,
                                                  ULONG ProcessInformationClass,
                                                  PVOID ProcessInformation,
                                                  ULONG ProcessInformationLength,
                                                  PULONG ReturnLength);

constexpr ULONG kProcessCommandLineInformation = 60;
constexpr LONG kStatusBufferTooSmall = static_cast<LONG>(0xC0000023UL);
constexpr LONG kStatusInfoLengthMismatch = static_cast<LONG>(0xC0000004UL);
constexpr LONG kStatusBufferOverflow = static_cast<LONG>(0x80000005UL);
constexpr ULONG kMaxCommandLineBufferBytes = 128 * 1024;

std::string wideToUtf8Local(std::wstring_view w) {
    return island::utf8::wideToUtf8(w);
}

NtQueryInformationProcessFn loadNtQueryInformationProcess() {
    static NtQueryInformationProcessFn fn = []() -> NtQueryInformationProcessFn {
        HMODULE ntdll = GetModuleHandleW(L"ntdll.dll");
        if (!ntdll) return nullptr;
        return reinterpret_cast<NtQueryInformationProcessFn>(GetProcAddress(ntdll, "NtQueryInformationProcess"));
    }();
    return fn;
}

bool isScriptHostExe(std::string_view exeLower) {
    return exeLower == "node.exe" || exeLower == "bun.exe" || exeLower == "deno.exe" || exeLower == "cmd.exe" ||
           exeLower == "pwsh.exe" || exeLower == "powershell.exe" || exeLower == "python.exe";
}

std::string queryProcessCommandLineUtf8(DWORD pid, NtQueryInformationProcessFn queryFn) {
    if (pid == 0 || !queryFn) return {};
    HANDLE proc = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid);
    if (!proc) return {};

    std::vector<uint8_t> buf(4096);
    ULONG retLen = 0;
    LONG status = queryFn(proc, kProcessCommandLineInformation, buf.data(), static_cast<ULONG>(buf.size()), &retLen);
    if ((status == kStatusBufferTooSmall || status == kStatusInfoLengthMismatch || status == kStatusBufferOverflow) &&
        retLen > buf.size() && retLen <= kMaxCommandLineBufferBytes) {
        buf.resize(retLen);
        status = queryFn(proc, kProcessCommandLineInformation, buf.data(), static_cast<ULONG>(buf.size()), &retLen);
    }
    CloseHandle(proc);

    if (status < 0 || buf.size() < sizeof(UNICODE_STRING_LOCAL)) return {};
    const auto* us = reinterpret_cast<const UNICODE_STRING_LOCAL*>(buf.data());
    if (!us->Buffer || us->Length == 0) return {};

    const auto bufStart = reinterpret_cast<uintptr_t>(buf.data());
    const auto bufEnd = bufStart + buf.size();
    const auto strStart = reinterpret_cast<uintptr_t>(us->Buffer);
    if (strStart < bufStart || strStart > bufEnd) return {};
    const size_t availBytes = static_cast<size_t>(bufEnd - strStart);
    const size_t byteLen = std::min<size_t>(us->Length, availBytes);
    const size_t wcharCount = byteLen / sizeof(wchar_t);
    if (wcharCount == 0) return {};

    return wideToUtf8Local(std::wstring_view(us->Buffer, wcharCount));
}

std::string readWindowTextSafeUtf8(HWND hwnd) {
    wchar_t buf[512]{};
    DWORD_PTR res = 0;
    if (!SendMessageTimeoutW(hwnd, WM_GETTEXT, ARRAYSIZE(buf), reinterpret_cast<LPARAM>(buf),
                             SMTO_ABORTIFHUNG | SMTO_BLOCK, 50, &res)) {
        return {};
    }
    size_t len = std::min<size_t>(static_cast<size_t>(res), ARRAYSIZE(buf) - 1);
    if (len == 0) return {};
    return wideToUtf8Local(std::wstring_view(buf, len));
}

struct WindowCollectCtx {
    std::unordered_map<uint32_t, std::string> titles;
};

BOOL CALLBACK collectVisibleWindowsProc(HWND hwnd, LPARAM lparam) {
    if (!IsWindowVisible(hwnd)) return TRUE;
    DWORD pid = 0;
    GetWindowThreadProcessId(hwnd, &pid);
    if (pid == 0) return TRUE;
    auto* ctx = reinterpret_cast<WindowCollectCtx*>(lparam);
    if (ctx->titles.contains(pid)) return TRUE;
    auto title = readWindowTextSafeUtf8(hwnd);
    if (!title.empty()) {
        ctx->titles.emplace(pid, std::move(title));
    }
    return TRUE;
}

struct FocusFindCtx {
    std::vector<uint32_t> ancestorChain; // [pid, parentPid, grandParentPid, ...]
    std::string titleHintLower;
    HWND bestAncestorMatch = nullptr;
    size_t bestAncestorDepth = SIZE_MAX;
    HWND titleMatch = nullptr;
};

BOOL CALLBACK findTargetWindowProc(HWND hwnd, LPARAM lparam) {
    if (!IsWindowVisible(hwnd)) return TRUE;
    if (GetWindow(hwnd, GW_OWNER) != nullptr) return TRUE;
    DWORD pid = 0;
    GetWindowThreadProcessId(hwnd, &pid);
    auto* ctx = reinterpret_cast<FocusFindCtx*>(lparam);
    for (size_t depth = 0; depth < ctx->ancestorChain.size(); ++depth) {
        if (ctx->ancestorChain[depth] != 0 && pid == ctx->ancestorChain[depth]) {
            if (depth < ctx->bestAncestorDepth) {
                ctx->bestAncestorDepth = depth;
                ctx->bestAncestorMatch = hwnd;
            }
            if (depth == 0) return FALSE;
            break;
        }
    }
    if (!ctx->titleHintLower.empty() && !ctx->titleMatch) {
        auto titleLower = toLowerAscii(readWindowTextSafeUtf8(hwnd));
        if (!titleLower.empty() && titleLower.find(ctx->titleHintLower) != std::string::npos) {
            ctx->titleMatch = hwnd;
        }
    }
    return TRUE;
}

} // namespace

std::vector<RunningProcess> defaultProcessProbe() {
    std::vector<RunningProcess> out;
    WindowCollectCtx wctx;
    EnumWindows(collectVisibleWindowsProc, reinterpret_cast<LPARAM>(&wctx));

    HANDLE snap = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
    if (snap == INVALID_HANDLE_VALUE) return out;

    const auto queryFn = loadNtQueryInformationProcess();

    PROCESSENTRY32W pe{};
    pe.dwSize = sizeof(pe);
    if (Process32FirstW(snap, &pe)) {
        do {
            RunningProcess p;
            p.pid = pe.th32ProcessID;
            p.parentPid = pe.th32ParentProcessID;
            p.exeName = wideToUtf8Local(pe.szExeFile);
            if (isScriptHostExe(toLowerAscii(p.exeName))) {
                p.commandLine = queryProcessCommandLineUtf8(p.pid, queryFn);
            }
            if (auto it = wctx.titles.find(p.pid); it != wctx.titles.end()) {
                p.windowTitle = it->second;
            }
            out.push_back(std::move(p));
        } while (Process32NextW(snap, &pe));
    }
    CloseHandle(snap);
    return out;
}

bool defaultFocusWindow(uint32_t pid, uint32_t parentPid, const std::string& windowTitleHint) {
    FocusFindCtx ctx;
    if (pid != 0) ctx.ancestorChain.push_back(pid);
    if (parentPid != 0 && parentPid != pid) ctx.ancestorChain.push_back(parentPid);

    // 向上追溯最多 4 层父进程（覆盖 WindowsTerminal -> pwsh -> node 等多层宿主）
    HANDLE snap = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
    if (snap != INVALID_HANDLE_VALUE) {
        std::unordered_map<uint32_t, uint32_t> parentMap;
        PROCESSENTRY32W pe{};
        pe.dwSize = sizeof(pe);
        if (Process32FirstW(snap, &pe)) {
            do {
                if (pe.th32ProcessID != 0) parentMap[pe.th32ProcessID] = pe.th32ParentProcessID;
            } while (Process32NextW(snap, &pe));
        }
        CloseHandle(snap);
        uint32_t cur = !ctx.ancestorChain.empty() ? ctx.ancestorChain.back() : 0;
        for (int hops = 0; hops < 4 && cur != 0; ++hops) {
            auto it = parentMap.find(cur);
            if (it == parentMap.end() || it->second == 0 || it->second == cur) break;
            uint32_t nextPid = it->second;
            if (std::find(ctx.ancestorChain.begin(), ctx.ancestorChain.end(), nextPid) != ctx.ancestorChain.end()) break;
            ctx.ancestorChain.push_back(nextPid);
            cur = nextPid;
        }
    }

    ctx.titleHintLower = toLowerAscii(windowTitleHint);
    EnumWindows(findTargetWindowProc, reinterpret_cast<LPARAM>(&ctx));

    HWND target = ctx.bestAncestorMatch ? ctx.bestAncestorMatch : ctx.titleMatch;
    if (!target || !IsWindow(target)) return false;

    if (IsIconic(target)) {
        ShowWindow(target, SW_RESTORE);
    }
    BringWindowToTop(target);
    if (SetForegroundWindow(target)) return true;

    // Fallback: attach thread input briefly to satisfy foreground lock
    HWND fg = GetForegroundWindow();
    DWORD fgThread = fg ? GetWindowThreadProcessId(fg, nullptr) : 0;
    DWORD curThread = GetCurrentThreadId();
    if (fgThread && fgThread != curThread && AttachThreadInput(fgThread, curThread, TRUE)) {
        SetForegroundWindow(target);
        BringWindowToTop(target);
        AttachThreadInput(fgThread, curThread, FALSE);
        return GetForegroundWindow() == target;
    }
    return false;
}
#else
std::vector<RunningProcess> defaultProcessProbe() {
    return {};
}

bool defaultFocusWindow(uint32_t, uint32_t, const std::string&) {
    return false;
}
#endif

SearchPaths defaultSearchPaths(const std::filesystem::path& dataDir) {
    SearchPaths p;
    p.dataDir = dataDir;
    if (auto root = envPath(L"DOTISLE_AI_SESSION_ROOT", "DOTISLE_AI_SESSION_ROOT"); !root.empty()) {
        p.claudeRoot = root / L".claude";
        p.codexRoot = root / L".codex";
        p.geminiRoot = root / L".gemini";
        return p;
    }
    auto homePath = envPath(L"USERPROFILE", "USERPROFILE");
    if (homePath.empty()) homePath = envPath(L"HOME", "HOME");

    auto claudeEnv = envPath(L"CLAUDE_CONFIG_DIR", "CLAUDE_CONFIG_DIR");
    p.claudeRoot = !claudeEnv.empty() ? claudeEnv : (homePath.empty() ? std::filesystem::path{} : homePath / L".claude");

    auto codexEnv = envPath(L"CODEX_HOME", "CODEX_HOME");
    p.codexRoot = !codexEnv.empty() ? codexEnv : (homePath.empty() ? std::filesystem::path{} : homePath / L".codex");

    auto geminiEnv = envPath(L"GEMINI_HOME", "GEMINI_HOME");
    p.geminiRoot = !geminiEnv.empty() ? geminiEnv : (homePath.empty() ? std::filesystem::path{} : homePath / L".gemini");

    return p;
}

AiSessionTracker::~AiSessionTracker() {
    stopHookServer();
    stopBackground();
}

void AiSessionTracker::setConfig(const Config& cfg) {
    std::vector<std::shared_ptr<PendingHookRequest>> pendingToWake;
    {
        std::lock_guard lock(mutex_);
        config_ = cfg;
        config_.activeWindowSec = std::clamp<int64_t>(config_.activeWindowSec, 30, 3600);
        config_.staleThresholdSec = std::clamp<int64_t>(config_.staleThresholdSec, 30, 3600);
        config_.staleRetentionSec = std::max<int64_t>(
            config_.staleThresholdSec,
            std::clamp<int64_t>(config_.staleRetentionSec, 60, 7200));
        config_.approvalTimeoutSec = std::clamp<int64_t>(config_.approvalTimeoutSec, 5, 3600);
        if (!config_.enabled) {
            sessions_.clear();
            hookSessions_.clear();
            for (auto& [_, queue] : pendingHooks_) {
                for (auto& req : queue) pendingToWake.push_back(req);
            }
            pendingHooks_.clear();
        } else {
            auto agentAllowed = [&](AgentKind kind) {
                return (kind == AgentKind::Claude && config_.claude) ||
                       (kind == AgentKind::Codex && config_.codex) ||
                       (kind == AgentKind::Gemini && config_.gemini) ||
                       (kind == AgentKind::Antigravity && config_.antigravity) ||
                       (kind == AgentKind::Cursor && config_.cursor);
            };
            std::erase_if(sessions_, [&](const AiSession& s) { return !agentAllowed(s.agent); });
            for (auto it = hookSessions_.begin(); it != hookSessions_.end();) {
                if (!agentAllowed(it->second.agent)) {
                    if (auto pit = pendingHooks_.find(it->first); pit != pendingHooks_.end()) {
                        for (auto& req : pit->second) pendingToWake.push_back(req);
                        pendingHooks_.erase(pit);
                    }
                    it = hookSessions_.erase(it);
                } else {
                    ++it;
                }
            }
            if (!config_.allowApproval && !pendingHooks_.empty()) {
                for (auto& [_, queue] : pendingHooks_) {
                    for (auto& req : queue) pendingToWake.push_back(req);
                }
                pendingHooks_.clear();
                for (auto& [sid, hs] : hookSessions_) {
                    syncSessionFromPendingQueueLocked(hs, sid);
                    if (!hs.hookWaiting && hs.status == SessionStatus::WaitingApproval) {
                        hs.status = SessionStatus::Running;
                        hs.statusText = statusString(hs.status);
                    }
                }
                for (auto& s : sessions_) {
                    if (s.hookWaiting) {
                        syncSessionFromPendingQueueLocked(s, s.id);
                        if (!s.hookWaiting && s.status == SessionStatus::WaitingApproval) {
                            s.status = SessionStatus::Running;
                            s.statusText = statusString(s.status);
                        }
                    }
                }
            }
        }
    }
    wakePendingRequests(pendingToWake, "{}");
    bgHookEventPending_.store(true, std::memory_order_release);
    triggerAsyncPoll();
}

Config AiSessionTracker::config() const {
    std::lock_guard lock(mutex_);
    return config_;
}

void AiSessionTracker::setSearchPaths(SearchPaths paths) {
    std::lock_guard lock(mutex_);
    paths_ = std::move(paths);
    customPaths_ = true;
    searchPathsEpoch_.fetch_add(1, std::memory_order_release);
}

void AiSessionTracker::setProcessProbe(ProcessProbe probe) {
    std::lock_guard lock(mutex_);
    processProbe_ = std::move(probe);
}

void AiSessionTracker::setWindowFocusCallback(WindowFocusCallback cb) {
    std::lock_guard lock(mutex_);
    focusCallback_ = std::move(cb);
}

void AiSessionTracker::setApprovalCallback(ApprovalCallback cb) {
    std::lock_guard lock(mutex_);
    approvalCallback_ = std::move(cb);
}

void AiSessionTracker::startBackground(std::function<void()> onChanged) {
    stopBackground();
    bgIterations_.store(0, std::memory_order_release);
    bgLastWaitMs_.store(0, std::memory_order_release);
    bgWorker_ = std::jthread([this, cb = std::move(onChanged)](std::stop_token stop) {
        uint32_t consecutiveEmptyProbes = 0;
        while (!stop.stop_requested()) {
            uint64_t seenEpoch = 0;
            {
                std::lock_guard lock(bgMutex_);
                seenEpoch = bgWakeEpoch_;
            }
            bgIterations_.fetch_add(1, std::memory_order_acq_rel);
            const bool enabledNow = config().enabled;
            const bool suspendedNow = bgSuspended_.load(std::memory_order_acquire);
            const bool hookTriggered = bgHookEventPending_.exchange(false, std::memory_order_acq_rel);

            PollScheduleInput preIn{};
            preIn.enabled = enabledNow;
            preIn.suspended = suspendedNow;
            preIn.hookEventPending = hookTriggered;
            const auto preDecision = evaluatePollSchedule(preIn);

            if (!preDecision.shouldPoll) {
                consecutiveEmptyProbes = 0;
                bgLastWaitMs_.store(0u, std::memory_order_release);
                std::unique_lock lock(bgMutex_);
                if (bgWakeEpoch_ != seenEpoch) {
                    continue;
                }
                // 禁用态或待机挂起态（锁屏/全屏/隐藏）完全事件驱动等待：零周期唤醒。
                bgCv_.wait(lock, stop, [&] { return bgWakeEpoch_ != seenEpoch; });
                continue;
            }

            if (hookTriggered) {
                consecutiveEmptyProbes = 0;
            }
            if (poll(0) && cb) cb();

            const bool hasActiveOrMatched = lastPollHadMatchedProcess_.load(std::memory_order_acquire);
            const bool postHookPending = bgHookEventPending_.load(std::memory_order_acquire);
            consecutiveEmptyProbes = nextConsecutiveEmptyProbes(
                consecutiveEmptyProbes, hasActiveOrMatched, postHookPending);

            PollScheduleInput postIn{};
            postIn.enabled = config().enabled;
            postIn.suspended = bgSuspended_.load(std::memory_order_acquire);
            postIn.hasActiveOrMatchedProcess = hasActiveOrMatched;
            postIn.consecutiveEmptyProbes = consecutiveEmptyProbes;
            postIn.hookEventPending = postHookPending;
            const auto postDecision = evaluatePollSchedule(postIn);
            bgLastWaitMs_.store(postDecision.nextWaitMs, std::memory_order_release);

            std::unique_lock lock(bgMutex_);
            if (bgWakeEpoch_ != seenEpoch) {
                continue;
            }
            if (postDecision.indefiniteWait) {
                bgCv_.wait(lock, stop, [&] { return bgWakeEpoch_ != seenEpoch; });
            } else {
                bgCv_.wait_for(lock, stop, std::chrono::milliseconds(postDecision.nextWaitMs),
                               [&] { return bgWakeEpoch_ != seenEpoch; });
            }
        }
    });
}

void AiSessionTracker::stopBackground() {
    if (bgWorker_.joinable()) {
        bgWorker_.request_stop();
        {
            std::lock_guard lock(bgMutex_);
            ++bgWakeEpoch_;
        }
        bgCv_.notify_all();
        bgWorker_.join();
    }
}

void AiSessionTracker::setSuspended(bool suspended) {
    const bool prev = bgSuspended_.exchange(suspended, std::memory_order_acq_rel);
    if (prev == suspended) {
        return;
    }
    if (!suspended) {
        bgHookEventPending_.store(true, std::memory_order_release);
    }
    triggerAsyncPoll();
}

void AiSessionTracker::triggerAsyncPoll() {
    bgHookEventPending_.store(true, std::memory_order_release);
    {
        std::lock_guard lock(bgMutex_);
        ++bgWakeEpoch_;
    }
    bgCv_.notify_all();
}

bool AiSessionTracker::poll(int64_t nowSec) {
    if (nowSec <= 0) nowSec = currentUnixSec();

    Config cfgSnapshot;
    SearchPaths pathsSnapshot;
    ProcessProbe probeSnapshot;
    {
        std::lock_guard lock(mutex_);
        cfgSnapshot = config_;
        if (!cfgSnapshot.enabled) {
            bool changed = !sessions_.empty();
            sessions_.clear();
            return changed;
        }
        pathsSnapshot = customPaths_ ? paths_ : defaultSearchPaths(paths_.dataDir);
        probeSnapshot = processProbe_;
    }

    const auto processes = probeSnapshot ? probeSnapshot() : defaultProcessProbe();

    // Build parent map to locate terminal/IDE window title for child agent processes
    std::unordered_map<uint32_t, RunningProcess> procByPid;
    for (const auto& p : processes) {
        if (p.pid != 0) procByPid[p.pid] = p;
    }

    auto resolveWindowTitle = [&](const RunningProcess& proc) -> std::string {
        if (!proc.windowTitle.empty()) return proc.windowTitle;
        uint32_t cur = proc.parentPid;
        for (int hops = 0; hops < 4 && cur != 0; ++hops) {
            auto it = procByPid.find(cur);
            if (it == procByPid.end()) break;
            if (!it->second.windowTitle.empty()) return it->second.windowTitle;
            if (it->second.parentPid == cur) break;
            cur = it->second.parentPid;
        }
        return {};
    };

    const struct {
        AgentKind kind;
        bool enabled;
        std::filesystem::path root;
    } targets[] = {
        {AgentKind::Claude, cfgSnapshot.claude, pathsSnapshot.claudeRoot},
        {AgentKind::Codex, cfgSnapshot.codex, pathsSnapshot.codexRoot},
        {AgentKind::Gemini, cfgSnapshot.gemini, pathsSnapshot.geminiRoot},
        {AgentKind::Antigravity, cfgSnapshot.antigravity, pathsSnapshot.geminiRoot},
    };

    std::vector<AiSession> nextSessions;
    bool anyMatchedProcess = false;

    auto buildTemplateFromState = [](AgentKind kind,
                                     const std::filesystem::path& file,
                                     const auto& parsedOpt) -> std::optional<AiSession> {
        if (!parsedOpt || parsedOpt->isSubagent || parsedOpt->terminal || parsedOpt->timestampSec < kMinValidEpochSec) {
            return std::nullopt;
        }
        std::string sid = sanitizeSessionId(parsedOpt->sessionId);
        if (sid.empty() && kind == AgentKind::Antigravity) {
            // brain/<conversation-uuid>/.system_generated/logs/transcript.jsonl -> 取 UUID 目录名作为唯一会话 ID
            auto convDir = file.parent_path().parent_path().parent_path();
            sid = sanitizeSessionId(convDir.filename().string());
        }
        if (sid.empty()) sid = sanitizeSessionId(file.stem().string());
        if (sid.empty()) return std::nullopt;

        AiSession tmpl;
        tmpl.id = agentIdString(kind) + "-" + sid;
        tmpl.agent = kind;
        tmpl.agentId = agentIdString(kind);
        tmpl.displayName = agentDisplayName(kind);
        tmpl.project = parsedOpt->project;
        tmpl.gitBranch = parsedOpt->gitBranch;
        tmpl.status = parsedOpt->status;
        tmpl.currentTool = parsedOpt->currentTool;
        tmpl.approvalId = parsedOpt->approvalId;
        tmpl.approvalPrompt = parsedOpt->approvalPrompt;
        tmpl.sessionFile = file;
        tmpl.lastActivitySec = parsedOpt->timestampSec;
        return tmpl;
    };

    {
        // 轮询线程独占细粒度 pollStateMutex_ 原地维护 fileCache_ 与 dirScanner_，
        // 彻底消除每 1.5s 在主 mutex_ 内深拷贝整张 fileCache_，且不阻塞 sessions()/respond() 快照读取。
        std::lock_guard pollLock(pollStateMutex_);
        const uint64_t targetEpoch = searchPathsEpoch_.load(std::memory_order_acquire);
        if (appliedSearchPathsEpoch_ != targetEpoch) {
            fileCache_.clear();
            dirScanner_.clear();
            appliedSearchPathsEpoch_ = targetEpoch;
        }

        for (const auto& target : targets) {
            if (!target.enabled) continue;

            // Verification Step 1 (MANDATORY): Real live process check
            std::vector<RunningProcess> liveProcs;
            for (const auto& p : processes) {
                if (processMatchesAgent(p, target.kind)) {
                    liveProcs.push_back(p);
                }
            }
            if (liveProcs.empty()) {
                continue;
            }
            anyMatchedProcess = true;

            // Verification Step 2 (MANDATORY): Real fresh session file with strict timestamp + non-terminal status
            std::vector<std::filesystem::path> files;
            dirScanner_.collect(
                static_cast<int>(target.kind),
                target.root,
                nowSec,
                [&](const std::filesystem::path& scanRoot,
                    std::vector<std::filesystem::path>& scannedFiles,
                    std::vector<IncrementalDirScanner::WatchedDir>& watchedDirs) {
                    collectCandidateFiles(scanRoot, target.kind, scannedFiles, &watchedDirs);
                },
                files);

            std::set<std::string> seenIds;
            for (const auto& file : files) {
                const std::wstring cacheKey = file.wstring();
                const bool isJsonl = (toLowerAscii(file.extension().string()) == ".jsonl");
                std::optional<AiSession> cachedTemplate;

                if (isJsonl) {
                    if (fileCache_.size() > 256 && !fileCache_.contains(cacheKey)) {
                        fileCache_.clear();
                    }
                    auto& entry = fileCache_[cacheKey];
                    if (!entry.isJsonl) {
                        entry = CachedFileEntry{};
                        entry.isJsonl = true;
                    }
                    const uint64_t prevHits = entry.jsonlCursor.cacheHitCount;
                    auto parsed = updateJsonlTailCursor<CachedParsedState>(
                        file,
                        entry.jsonlCursor,
                        [](std::string_view line,
                           std::string& inheritedSid,
                           std::string& inheritedProj,
                           std::optional<CachedParsedState>& latest) {
                            consumeJsonlSessionLine(line, inheritedSid, inheritedProj, latest);
                        },
                        kMaxSessionFileBytes);
                    if (entry.jsonlCursor.cacheHitCount == prevHits) {
                        entry.cachedTemplate = buildTemplateFromState(target.kind, file, parsed);
                    }
                    cachedTemplate = entry.cachedTemplate;
                } else {
                    std::error_code ec;
                    auto mtime = std::filesystem::last_write_time(file, ec);
                    auto fsize = ec ? uintmax_t{0} : std::filesystem::file_size(file, ec);

                    bool cacheHit = false;
                    if (!ec) {
                        if (auto cit = fileCache_.find(cacheKey); cit != fileCache_.end()) {
                            if (!cit->second.isJsonl && cit->second.mtime == mtime && cit->second.fileSize == fsize) {
                                cachedTemplate = cit->second.cachedTemplate;
                                cacheHit = true;
                            }
                        }
                    }

                    if (!cacheHit) {
                        auto parsed = parseSessionFile(file);
                        cachedTemplate = buildTemplateFromState(target.kind, file, parsed);
                        if (!ec) {
                            if (fileCache_.size() > 256 && !fileCache_.contains(cacheKey)) {
                                fileCache_.clear();
                            }
                            CachedFileEntry entry{};
                            entry.isJsonl = false;
                            entry.mtime = mtime;
                            entry.fileSize = fsize;
                            entry.cachedTemplate = cachedTemplate;
                            fileCache_[cacheKey] = std::move(entry);
                        }
                    }
                }

                if (!cachedTemplate) continue;
                // Antigravity transcript 文件会话采用更紧凑的活跃窗口（默认最多 120s 无新事件即自然下岛），防止中断后残留假“思考中”
                int64_t effectiveStaleThreshold =
                    (cfgSnapshot.staleThresholdSec != hooks::kDefaultStaleThresholdSec)
                        ? cfgSnapshot.staleThresholdSec
                        : cfgSnapshot.activeWindowSec;
                int64_t effectiveRetention = std::max<int64_t>(effectiveStaleThreshold, cfgSnapshot.staleRetentionSec);
                if (target.kind == AgentKind::Antigravity && cachedTemplate->status != SessionStatus::WaitingApproval) {
                    effectiveStaleThreshold = std::min<int64_t>(effectiveStaleThreshold, 120);
                    effectiveRetention = std::min<int64_t>(effectiveRetention, 120);
                }
                const auto freshness = hooks::evaluateRunningFreshness(
                    cachedTemplate->lastActivitySec, nowSec,
                    effectiveStaleThreshold, effectiveRetention);
                if (freshness == hooks::FreshnessState::Invalid || freshness == hooks::FreshnessState::Expired) {
                    continue;
                }
                if (!seenIds.insert(cachedTemplate->id).second) continue;

                const auto& matchedProc = liveProcs.front();
                AiSession s = *cachedTemplate;
                s.pid = matchedProc.pid;
                s.parentPid = matchedProc.parentPid;
                s.windowTitle = resolveWindowTitle(matchedProc);
                if (freshness == hooks::FreshnessState::StaleDegraded && hooks::isRunningLikeStatus(s.status)) {
                    s.status = SessionStatus::Stale;
                    s.stale = true;
                    if (s.lastFeedback.empty()) {
                        s.lastFeedback = "超过 10 分钟无新事件，请检查终端";
                    }
                }
                nextSessions.push_back(std::move(s));
            }
        }
    }

    std::vector<std::shared_ptr<PendingHookRequest>> timedOutHooks;
    bool changed = false;
    {
        std::lock_guard lock(mutex_);
        if (!config_.enabled) {
            bool wasNonEmpty = !sessions_.empty();
            sessions_.clear();
            return wasNonEmpty;
        }

        const int64_t effectiveStaleThreshold =
            (cfgSnapshot.staleThresholdSec != hooks::kDefaultStaleThresholdSec)
                ? cfgSnapshot.staleThresholdSec
                : cfgSnapshot.activeWindowSec;
        const int64_t effectiveRetention = std::max<int64_t>(effectiveStaleThreshold, cfgSnapshot.staleRetentionSec);

        // 检查并回收超时的挂起审批（按队列逐项回收，安全返回 "{}" 交还终端，不误伤未超时请求）
        const int64_t approvalTimeout = std::clamp<int64_t>(cfgSnapshot.approvalTimeoutSec, 5, 3600);
        for (auto pit = pendingHooks_.begin(); pit != pendingHooks_.end();) {
            const std::string sid = pit->first;
            auto& queue = pit->second;
            bool removedAny = false;
            for (auto it = queue.begin(); it != queue.end();) {
                const auto& req = *it;
                if (req && req->createdAtSec > 0 && nowSec - req->createdAtSec >= approvalTimeout) {
                    timedOutHooks.push_back(req);
                    it = queue.erase(it);
                    removedAny = true;
                } else {
                    ++it;
                }
            }
            if (queue.empty()) pit = pendingHooks_.erase(pit);
            else ++pit;

            if (removedAny) {
                if (auto hit = hookSessions_.find(sid); hit != hookSessions_.end()) {
                    syncSessionFromPendingQueueLocked(hit->second, sid);
                    if (!hit->second.hookWaiting) {
                        hit->second.status = SessionStatus::Running;
                        hit->second.statusText = statusString(SessionStatus::Running);
                        hit->second.lastFeedback = "审批超时，已交还终端";
                        hit->second.lastFeedbackAtSec = nowSec;
                    }
                }
            }
        }

        for (auto& s : nextSessions) {
            if (s.status == SessionStatus::WaitingApproval) {
                const auto key = makeApprovalKey(s.approvalId, s.approvalPrompt, s.lastActivitySec);
                for (const auto& [rsid, rkey] : resolvedApprovals_) {
                    if (rsid == s.id && rkey == key) {
                        s.approvalResolved = true;
                        s.status = SessionStatus::Running;
                        break;
                    }
                }
            }
            s.statusText = statusString(s.status);

            for (const auto& [fsid, fmsg, fat] : feedbackCache_) {
                if (fsid == s.id && nowSec - fat <= 10) {
                    s.lastFeedback = fmsg;
                    s.lastFeedbackAtSec = fat;
                    break;
                }
            }
        }

        // 合并实时命名管道 Hook 会话（置顶优先，并对运行中会话执行 10 分钟陈旧黄灯降级与超期清理）
        for (auto hit = hookSessions_.begin(); hit != hookSessions_.end();) {
            AiSession& hs = hit->second;
            if (!hs.hookWaiting) {
                const auto hFresh = hooks::evaluateRunningFreshness(
                    hs.lastActivitySec, nowSec,
                    effectiveStaleThreshold, effectiveRetention);
                if (hFresh == hooks::FreshnessState::Invalid || hFresh == hooks::FreshnessState::Expired) {
                    hit = hookSessions_.erase(hit);
                    continue;
                }
                if (hFresh == hooks::FreshnessState::StaleDegraded && hooks::isRunningLikeStatus(hs.status)) {
                    hs.status = SessionStatus::Stale;
                    hs.statusText = statusString(SessionStatus::Stale);
                    hs.stale = true;
                    if (hs.lastFeedback.empty()) {
                        hs.lastFeedback = "超过 10 分钟无新事件，请检查终端";
                    }
                }
            }
            auto it = std::find_if(nextSessions.begin(), nextSessions.end(),
                                   [&](const AiSession& s) { return s.id == hit->first; });
            if (it != nextSessions.end()) {
                *it = hs;
            } else {
                nextSessions.push_back(hs);
            }
            ++hit;
        }

        // Sort: waiting_approval first, then newest activity
        std::sort(nextSessions.begin(), nextSessions.end(), [](const AiSession& a, const AiSession& b) {
            if (a.hookWaiting != b.hookWaiting) return a.hookWaiting > b.hookWaiting;
            bool aWait = a.status == SessionStatus::WaitingApproval;
            bool bWait = b.status == SessionStatus::WaitingApproval;
            if (aWait != bWait) return aWait > bWait;
            if (a.lastActivitySec != b.lastActivitySec) return a.lastActivitySec > b.lastActivitySec;
            return a.id < b.id;
        });

        // Prune resolved/feedback entries for sessions that are no longer active
        std::set<std::string> activeIds;
        for (const auto& s : nextSessions) activeIds.insert(s.id);
        std::erase_if(resolvedApprovals_, [&](const auto& pair) { return !activeIds.contains(pair.first); });
        std::erase_if(feedbackCache_, [&](const auto& item) { return !activeIds.contains(std::get<0>(item)); });

        changed = (nextSessions != sessions_);
        sessions_ = std::move(nextSessions);
        lastPollHadMatchedProcess_.store(anyMatchedProcess || !sessions_.empty(), std::memory_order_release);
    }

    wakePendingRequests(timedOutHooks, "{}");
    return changed;
}

std::vector<AiSession> AiSessionTracker::sessions() const {
    std::lock_guard lock(mutex_);
    if (!config_.enabled) return {};
    return sessions_;
}

std::optional<AiSession> AiSessionTracker::findSession(std::string_view sessionId) const {
    std::lock_guard lock(mutex_);
    if (!config_.enabled) return std::nullopt;
    for (const auto& s : sessions_) {
        if (s.id == sessionId) return s;
    }
    return std::nullopt;
}

void AiSessionTracker::syncSessionFromPendingQueueLocked(AiSession& sess, const std::string& sid) {
    auto pit = pendingHooks_.find(sid);
    if (pit == pendingHooks_.end() || pit->second.empty()) {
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
        return;
    }
    const auto& front = pit->second.front();
    sess.status = SessionStatus::WaitingApproval;
    sess.statusText = statusString(SessionStatus::WaitingApproval);
    sess.hookWaiting = true;
    sess.approvalResolved = false;
    sess.stale = false;
    sess.pendingToken = front->token;
    sess.pendingCount = pit->second.size();
    sess.pendingSinceSec = front->createdAtSec;
    sess.promptKind = front->session.promptKind;
    sess.currentTool = front->session.currentTool;
    sess.hookEventName = front->session.hookEventName;
    sess.approvalId = front->session.approvalId;
    sess.approvalPrompt = front->session.approvalPrompt;
    sess.questionHeader = front->session.questionHeader;
    sess.questionText = front->session.questionText;
    sess.options = front->session.options;
    sess.questions = front->session.questions;
    sess.rawToolInputJson = front->session.rawToolInputJson;
}

void AiSessionTracker::wakePendingRequests(std::vector<std::shared_ptr<PendingHookRequest>>& reqs,
                                           std::string_view responseJson) {
    for (auto& req : reqs) {
        if (!req) continue;
        {
            std::lock_guard plock(req->mtx);
            if (!req->decided) {
                req->responseJson = responseJson.empty() ? std::string("{}") : std::string(responseJson);
                req->decided = true;
            }
        }
        req->cv.notify_all();
    }
}

ApprovalResult AiSessionTracker::respond(std::string_view sessionId,
                                         std::string_view action,
                                         std::string_view reply,
                                         int64_t nowSec,
                                         std::string_view expectedToken) {
    ApprovalResult res;
    res.sessionId = std::string(sessionId);
    res.action = toLowerAscii(action);
    if (nowSec <= 0) nowSec = currentUnixSec();

    AiSession sessionCopy;
    std::string targetToken;
    std::string fb;
    SearchPaths pathsSnapshot;
    ApprovalCallback approvalCb;
    {
        std::lock_guard lock(mutex_);
        if (!config_.allowApproval) {
            res.message = "交互审批已关闭";
            return res;
        }
        const bool isHandoff = hooks::isHandoffOrCancelAction(res.action);
        if (res.action != "approve" && res.action != "reject" && res.action != "reply" && !isHandoff) {
            res.message = "不支持的审批操作";
            return res;
        }
        auto it = std::find_if(sessions_.begin(), sessions_.end(),
                               [&](const AiSession& s) { return s.id == sessionId; });
        if (it == sessions_.end()) {
            res.message = "会话不存在或已退出";
            return res;
        }
        targetToken = !expectedToken.empty() ? std::string(expectedToken) : it->pendingToken;
        std::string previewDecision;
        if (!targetToken.empty()) {
            auto pit = pendingHooks_.find(it->id);
            if (pit == pendingHooks_.end()) {
                res.message = "审批请求已失效或已被处理";
                return res;
            }
            auto qit = std::find_if(pit->second.begin(), pit->second.end(),
                                    [&](const std::shared_ptr<PendingHookRequest>& r) {
                                        return r && r->token == targetToken;
                                    });
            if (qit == pit->second.end()) {
                res.message = "审批请求已变更，请重新确认";
                return res;
            }
            sessionCopy = (*qit)->session;
            previewDecision = buildHookDecisionJson(sessionCopy, res.action, reply);
            if (previewDecision.size() > hooks::kMaxHookResponseWireBytes) {
                res.message = "响应载荷超过原子发送上限（256 KiB），请精简回答或交还终端处理";
                return res;
            }
        } else {
            sessionCopy = *it;
        }
        const auto validation = routing::validateAndClassifyRespond(
            sessionCopy.promptKind, res.action, reply, previewDecision);
        if (!validation.ok) {
            res.message = validation.errorMessage;
            return res;
        }
        res.action = validation.normalizedAction;
        fb = validation.feedback;
        pathsSnapshot = customPaths_ ? paths_ : defaultSearchPaths(paths_.dataDir);
        approvalCb = approvalCallback_;
    }

    // 安全红线（P0-1）：审批响应固定只写入受控目录 <dataDir>/ai-sessions/responses/<safeId>.json，严禁路径逃逸
    if (!pathsSnapshot.dataDir.empty()) {
        std::string safeId = sanitizeSessionId(sessionCopy.id);
        if (safeId.empty()) safeId = "session";
        std::filesystem::path responsesDir = pathsSnapshot.dataDir / L"ai-sessions" / L"responses";
        std::filesystem::path targetFile = responsesDir / (safeId + ".json");
        std::error_code ec;
        if (std::filesystem::is_symlink(responsesDir, ec) || std::filesystem::is_symlink(targetFile, ec)) {
            res.message = "审批目录安全校验失败";
            return res;
        }
        std::ostringstream oss;
        oss << "{"
            << "\"sessionId\":\"" << jsonEscape(sessionCopy.id) << "\","
            << "\"agent\":\"" << jsonEscape(sessionCopy.agentId) << "\","
            << "\"approvalId\":\"" << jsonEscape(sessionCopy.approvalId) << "\","
            << "\"pendingToken\":\"" << jsonEscape(targetToken) << "\","
            << "\"action\":\"" << jsonEscape(res.action) << "\","
            << "\"reply\":\"" << jsonEscape(reply) << "\","
            << "\"respondedAt\":" << nowSec
            << "}";
        if (!writeTextAtomic(targetFile, oss.str())) {
            res.message = "写入审批结果失败";
            return res;
        }
        res.responseFile = targetFile;
    }

    if (approvalCb) {
        if (!approvalCb(sessionCopy, res.action, std::string(reply))) {
            res.message = "审批回调执行失败";
            return res;
        }
    }

    std::shared_ptr<PendingHookRequest> pendingToNotify;
    std::string hookDecisionPayload;
    {
        std::lock_guard lock(mutex_);
        if (!targetToken.empty()) {
            // 最终锁内严格按 targetToken 校验并消费，防止 TOCTOU 把旧批准发给未见过的新请求
            auto pit = pendingHooks_.find(sessionCopy.id);
            if (pit == pendingHooks_.end()) {
                res.message = "审批请求已过期或被新请求替换";
                return res;
            }
            auto& queue = pit->second;
            auto qit = std::find_if(queue.begin(), queue.end(),
                                    [&](const std::shared_ptr<PendingHookRequest>& r) {
                                        return r && r->token == targetToken;
                                    });
            if (qit == queue.end()) {
                res.message = "审批请求已过期或被新请求替换";
                return res;
            }
            pendingToNotify = *qit;
            // 从匹配的那个 PendingHookRequest 重建决策载荷，绝不使用过期 sessionCopy
            hookDecisionPayload = buildHookDecisionJson(pendingToNotify->session, res.action, reply);
            if (hookDecisionPayload.size() > hooks::kMaxHookResponseWireBytes) {
                res.message = "响应载荷超过原子发送上限（256 KiB），请精简回答或交还终端处理";
                return res;
            }
            const auto finalValidation = routing::validateAndClassifyRespond(
                pendingToNotify->session.promptKind, res.action, reply, hookDecisionPayload);
            if (!finalValidation.ok) {
                res.message = finalValidation.errorMessage;
                return res;
            }
            fb = finalValidation.feedback;
            // 在 mutex_ 持锁期间原子写入 decided/responseJson，消除与 stopHookServer() 的竞态窗口
            {
                std::lock_guard plock(pendingToNotify->mtx);
                pendingToNotify->responseJson = std::move(hookDecisionPayload);
                pendingToNotify->decided = true;
            }
            queue.erase(qit);
            if (queue.empty()) pendingHooks_.erase(pit);

            if (auto hit = hookSessions_.find(sessionCopy.id); hit != hookSessions_.end()) {
                syncSessionFromPendingQueueLocked(hit->second, sessionCopy.id);
                if (!hit->second.hookWaiting) {
                    hit->second.approvalResolved = true;
                    hit->second.status = SessionStatus::Running;
                    hit->second.statusText = statusString(SessionStatus::Running);
                    hit->second.stale = false;
                }
                hit->second.lastFeedback = fb;
                hit->second.lastFeedbackAtSec = nowSec;
            }

            auto it = std::find_if(sessions_.begin(), sessions_.end(),
                                   [&](const AiSession& s) { return s.id == sessionId; });
            if (it != sessions_.end()) {
                syncSessionFromPendingQueueLocked(*it, sessionCopy.id);
                if (!it->hookWaiting) {
                    it->approvalResolved = true;
                    it->status = SessionStatus::Running;
                    it->statusText = statusString(it->status);
                    it->stale = false;
                }
                it->lastFeedback = fb;
                it->lastFeedbackAtSec = nowSec;
            }
        } else {
            // 非 Hook 文件型会话：绝不误消费期间新到达的 Hook 挂起请求
            const auto key = makeApprovalKey(sessionCopy.approvalId, sessionCopy.approvalPrompt, sessionCopy.lastActivitySec);
            resolvedApprovals_.emplace_back(sessionCopy.id, key);
            std::erase_if(feedbackCache_, [&](const auto& item) { return std::get<0>(item) == sessionCopy.id; });
            feedbackCache_.emplace_back(sessionCopy.id, fb, nowSec);

            auto it = std::find_if(sessions_.begin(), sessions_.end(),
                                   [&](const AiSession& s) { return s.id == sessionId; });
            if (it != sessions_.end() && !it->hookWaiting) {
                it->approvalResolved = true;
                it->status = SessionStatus::Running;
                it->statusText = statusString(it->status);
                it->promptKind = PromptKind::None;
                it->approvalId.clear();
                it->approvalPrompt.clear();
                it->stale = false;
                it->lastFeedback = fb;
                it->lastFeedbackAtSec = nowSec;
            }
        }
    }

    if (pendingToNotify) {
        pendingToNotify->cv.notify_all();
    }

    res.ok = true;
    res.message = fb;
    return res;
}

FocusResult AiSessionTracker::focusWindow(std::string_view sessionId) {
    FocusResult res;
    res.sessionId = std::string(sessionId);

    AiSession sessionCopy;
    WindowFocusCallback focusCb;
    {
        std::lock_guard lock(mutex_);
        if (!config_.jumpToWindow) {
            res.message = "跳回窗口功能已关闭";
            return res;
        }
        auto it = std::find_if(sessions_.begin(), sessions_.end(),
                               [&](const AiSession& s) { return s.id == sessionId; });
        if (it == sessions_.end()) {
            res.message = "会话不存在或已退出";
            return res;
        }
        sessionCopy = *it;
        focusCb = focusCallback_;
    }

    res.targetPid = sessionCopy.pid;
    bool focused = focusCb
                       ? focusCb(sessionCopy.pid, sessionCopy.parentPid, sessionCopy.windowTitle)
                       : defaultFocusWindow(sessionCopy.pid, sessionCopy.parentPid, sessionCopy.windowTitle);
    res.ok = focused;
    res.message = focused ? "已切换到目标窗口" : "未找到可激活的关联窗口";
    return res;
}

std::string AiSessionTracker::allocateHookTokenLocked() {
    return "hook-req-" + std::to_string(++nextHookToken_);
}

std::optional<std::string> AiSessionTracker::ingestHookPayload(std::string_view rawJson,
                                                               int64_t nowSec,
                                                               std::string* immediateReply) {
    if (immediateReply) *immediateReply = "{}";
    if (nowSec <= 0) nowSec = currentUnixSec();

    auto parsedEv = hooks::parseHookEventPayload(rawJson, nowSec);
    if (!parsedEv) return std::nullopt;
    bgHookEventPending_.store(true, std::memory_order_release);
    const auto& ev = *parsedEv;

    std::vector<std::shared_ptr<PendingHookRequest>> dismissedPending;
    std::function<void()> onChangedCb;
    std::optional<std::string> createdToken;
    bool stateChanged = false;

    auto upsertSessionLocked = [&](const AiSession& sess, bool prepend) {
        hookSessions_[sess.id] = sess;
        auto it = std::find_if(sessions_.begin(), sessions_.end(), [&](const AiSession& s) { return s.id == sess.id; });
        if (it != sessions_.end()) {
            *it = sess;
        } else if (prepend) {
            sessions_.insert(sessions_.begin(), sess);
        } else {
            sessions_.push_back(sess);
        }
    };

    auto popAllPendingLocked = [&](const std::string& sid) {
        if (auto pit = pendingHooks_.find(sid); pit != pendingHooks_.end()) {
            for (auto& r : pit->second) dismissedPending.push_back(r);
            pendingHooks_.erase(pit);
        }
    };

    auto makeBaseSessionLocked = [&]() -> AiSession {
        AiSession sess;
        if (auto hit = hookSessions_.find(ev.fullSessionId); hit != hookSessions_.end()) {
            sess = hit->second;
        }
        sess.id = ev.fullSessionId;
        sess.agent = ev.agent;
        sess.agentId = agentIdString(ev.agent);
        sess.displayName = agentDisplayName(ev.agent);
        if (!ev.project.empty()) sess.project = ev.project;
        if (!ev.toolName.empty()) sess.currentTool = ev.toolName;
        if (!ev.eventName.empty()) sess.hookEventName = ev.eventName;
        // 内部 lastActivitySec 严格取单调真实到达时刻 nowSec，绝不被载荷中的过去/未来时间戳覆盖
        sess.lastActivitySec = std::max(sess.lastActivitySec, nowSec);
        return sess;
    };

    {
        std::lock_guard lock(mutex_);
        if (!config_.enabled) {
            return std::nullopt;
        }
        const bool agentEnabled =
            (ev.agent == AgentKind::Claude && config_.claude) ||
            (ev.agent == AgentKind::Codex && config_.codex) ||
            (ev.agent == AgentKind::Gemini && config_.gemini) ||
            (ev.agent == AgentKind::Antigravity && config_.antigravity) ||
            (ev.agent == AgentKind::Cursor && config_.cursor);
        if (!agentEnabled) {
            return std::nullopt;
        }
        onChangedCb = hookOnChanged_;

        // 0. 子代理事件（带 agent_id）或 SubagentStop 绝不消解或覆盖主会话挂起审批
        if (!ev.subagentId.empty() || ev.kind == hooks::HookEventKind::SubagentStop) {
            if (auto hit = hookSessions_.find(ev.fullSessionId); hit != hookSessions_.end()) {
                hit->second.lastActivitySec = std::max(hit->second.lastActivitySec, nowSec);
                auto it = std::find_if(sessions_.begin(), sessions_.end(),
                                       [&](const AiSession& s) { return s.id == ev.fullSessionId; });
                if (it != sessions_.end()) {
                    it->lastActivitySec = hit->second.lastActivitySec;
                }
            }
            return std::nullopt;
        }

        // 1. SessionEnd：唯一删除会话并清理其全部挂起审批的事件
        if (ev.kind == hooks::HookEventKind::SessionEnd) {
            popAllPendingLocked(ev.fullSessionId);
            hookSessions_.erase(ev.fullSessionId);
            std::erase_if(sessions_, [&](const AiSession& s) { return s.id == ev.fullSessionId; });
            stateChanged = true;
        } else if (ev.kind == hooks::HookEventKind::Stop) {
            // 2. Stop：仅表示当前回合结束，保留会话并置回空闲运行态（绝不删除会话）
            popAllPendingLocked(ev.fullSessionId);
            AiSession sess = makeBaseSessionLocked();
            syncSessionFromPendingQueueLocked(sess, ev.fullSessionId);
            sess.status = SessionStatus::Running;
            sess.statusText = statusString(sess.status);
            sess.currentTool.clear();
            sess.stale = false;
            sess.lastFeedback = "当前回合已结束";
            sess.lastFeedbackAtSec = nowSec;
            upsertSessionLocked(sess, false);
            stateChanged = true;
        } else if (ev.kind == hooks::HookEventKind::UserPromptSubmit) {
            // 3. UserPromptSubmit：用户提交新提示 -> 消解全部旧挂起并进入思考态
            const bool hadPending = pendingHooks_.contains(ev.fullSessionId);
            popAllPendingLocked(ev.fullSessionId);
            AiSession sess = makeBaseSessionLocked();
            const bool wasWaiting = hadPending || sess.hookWaiting || sess.status == SessionStatus::WaitingApproval;
            syncSessionFromPendingQueueLocked(sess, ev.fullSessionId);
            sess.approvalResolved = true;
            sess.status = SessionStatus::Thinking;
            sess.statusText = statusString(sess.status);
            sess.currentTool.clear();
            sess.stale = false;
            if (wasWaiting) {
                sess.lastFeedback = "终端已提交新提示";
                sess.lastFeedbackAtSec = nowSec;
            }
            upsertSessionLocked(sess, false);
            stateChanged = true;
        } else if (ev.kind == hooks::HookEventKind::PostToolUse ||
                   ev.kind == hooks::HookEventKind::PostToolUseFailure) {
            // 4. PostToolUse / PostToolUseFailure：仅按 tool_use_id（无则 tool_name+输入摘要）精确匹配消解
            bool matchedAny = false;
            if (auto pit = pendingHooks_.find(ev.fullSessionId); pit != pendingHooks_.end()) {
                auto& queue = pit->second;
                for (auto it = queue.begin(); it != queue.end();) {
                    if (*it && hooks::hookEventMatchesPending((*it)->toolUseId, (*it)->toolName, (*it)->inputSummary, ev)) {
                        dismissedPending.push_back(*it);
                        it = queue.erase(it);
                        matchedAny = true;
                    } else {
                        ++it;
                    }
                }
                if (queue.empty()) pendingHooks_.erase(pit);
            }

            AiSession sess = makeBaseSessionLocked();
            syncSessionFromPendingQueueLocked(sess, ev.fullSessionId);
            if (!sess.hookWaiting) {
                sess.status = SessionStatus::Running;
                sess.statusText = statusString(sess.status);
                sess.stale = false;
                if (matchedAny) {
                    sess.approvalResolved = true;
                    sess.lastFeedback = "终端已处理审批";
                    sess.lastFeedbackAtSec = nowSec;
                }
            }
            upsertSessionLocked(sess, false);
            stateChanged = true;
        } else if (ev.kind == hooks::HookEventKind::PreCompact) {
            // 5. 上下文压缩开始
            popAllPendingLocked(ev.fullSessionId);
            AiSession sess = makeBaseSessionLocked();
            syncSessionFromPendingQueueLocked(sess, ev.fullSessionId);
            sess.status = SessionStatus::Compacting;
            sess.statusText = statusString(sess.status);
            sess.currentTool = "Compact";
            sess.stale = false;
            sess.lastFeedback = "上下文压缩中";
            sess.lastFeedbackAtSec = nowSec;
            upsertSessionLocked(sess, false);
            stateChanged = true;
        } else if (ev.kind == hooks::HookEventKind::PostCompact) {
            // 6. 上下文压缩完成，恢复正常态
            popAllPendingLocked(ev.fullSessionId);
            AiSession sess = makeBaseSessionLocked();
            syncSessionFromPendingQueueLocked(sess, ev.fullSessionId);
            sess.status = SessionStatus::Running;
            sess.statusText = statusString(sess.status);
            if (sess.currentTool == "Compact") sess.currentTool.clear();
            sess.stale = false;
            sess.lastFeedback = "上下文压缩完成";
            sess.lastFeedbackAtSec = nowSec;
            upsertSessionLocked(sess, false);
            stateChanged = true;
        } else if (ev.blocking) {
            // 7. 阻塞式审批或 PreToolUse AskUserQuestion 问答
            // 若已关闭交互审批（allowApproval=false），立即返回 "{}" 放行，不建立挂起也不阻塞终端
            if (!config_.allowApproval) {
                AiSession sess = makeBaseSessionLocked();
                if (!sess.hookWaiting) {
                    sess.status = ev.toolName.empty() ? SessionStatus::Running : SessionStatus::ToolUse;
                    sess.statusText = statusString(sess.status);
                    sess.stale = false;
                }
                upsertSessionLocked(sess, false);
                stateChanged = true;
            } else {
                AiSession sess = makeBaseSessionLocked();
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

                auto req = std::make_shared<PendingHookRequest>();
                req->token = allocateHookTokenLocked();
                req->sessionId = ev.fullSessionId;
                req->toolUseId = ev.approvalId;
                req->toolName = ev.toolName;
                req->inputSummary = ev.inputSummary;
                reqSnap.pendingToken = req->token;
                req->session = std::move(reqSnap);
                req->createdAtSec = nowSec;

                // 追加到该会话挂起队列，支持并行工具调用不互相覆盖丢失
                pendingHooks_[ev.fullSessionId].push_back(req);
                syncSessionFromPendingQueueLocked(sess, ev.fullSessionId);
                upsertSessionLocked(sess, true);
                createdToken = req->token;
                stateChanged = true;
            }
        } else {
            // 8. 非阻塞生命周期/工具事件
            AiSession sess = makeBaseSessionLocked();
            if (!sess.hookWaiting) {
                sess.status = ev.toolName.empty() ? SessionStatus::Running : SessionStatus::ToolUse;
                sess.statusText = statusString(sess.status);
                sess.stale = false;
            }
            upsertSessionLocked(sess, false);
            stateChanged = true;
        }
    }

    wakePendingRequests(dismissedPending, "{}");

    if (stateChanged && onChangedCb && !hookStop_.load(std::memory_order_acquire)) {
        onChangedCb();
    }
    return createdToken;
}

bool AiSessionTracker::disconnectPendingHook(std::string_view sessionId, std::string_view token, int64_t nowSec) {
    if (nowSec <= 0) nowSec = currentUnixSec();
    const std::string sid(sessionId);
    std::vector<std::shared_ptr<PendingHookRequest>> removed;
    std::function<void()> onChangedCb;
    {
        std::lock_guard lock(mutex_);
        auto pit = pendingHooks_.find(sid);
        if (pit == pendingHooks_.end() || pit->second.empty()) return false;
        auto& queue = pit->second;
        auto qit = token.empty()
                       ? queue.begin()
                       : std::find_if(queue.begin(), queue.end(),
                                      [&](const std::shared_ptr<PendingHookRequest>& r) {
                                          return r && r->token == token;
                                      });
        if (qit == queue.end()) return false;
        removed.push_back(*qit);
        queue.erase(qit);
        if (queue.empty()) pendingHooks_.erase(pit);
        onChangedCb = hookOnChanged_;

        auto updateSession = [&](AiSession& sess) {
            syncSessionFromPendingQueueLocked(sess, sid);
            if (!sess.hookWaiting) {
                sess.status = SessionStatus::Running;
                sess.statusText = statusString(sess.status);
                sess.lastFeedback = "终端连接已断开，审批已关闭";
                sess.lastFeedbackAtSec = nowSec;
            }
        };
        if (auto hit = hookSessions_.find(sid); hit != hookSessions_.end()) {
            updateSession(hit->second);
        }
        auto it = std::find_if(sessions_.begin(), sessions_.end(), [&](const AiSession& s) { return s.id == sid; });
        if (it != sessions_.end()) {
            updateSession(*it);
        }
    }

    wakePendingRequests(removed, "{}");
    if (onChangedCb && !hookStop_.load(std::memory_order_acquire)) {
        onChangedCb();
    }
    return true;
}

void AiSessionTracker::reapFinishedHookClientsLocked() {
    for (auto it = hookClients_.begin(); it != hookClients_.end();) {
        if (*it && (*it)->done.load(std::memory_order_acquire)) {
            if ((*it)->thread.joinable()) (*it)->thread.join();
            it = hookClients_.erase(it);
        } else {
            ++it;
        }
    }
}

void AiSessionTracker::startHookServer(std::wstring pipeName, std::function<void()> onChanged) {
#ifdef _WIN32
    stopHookServer();
    if (pipeName.empty()) pipeName = L"\\\\.\\pipe\\DotIsle.AgentHook";
    hookPipeName_ = std::move(pipeName);
    {
        std::lock_guard lock(mutex_);
        hookOnChanged_ = std::move(onChanged);
    }
    const uint64_t gen = hookGeneration_.fetch_add(1, std::memory_order_acq_rel) + 1;
    hookStop_.store(false, std::memory_order_release);
    HANDLE stopEv = CreateEventW(nullptr, TRUE, FALSE, nullptr);
    hookStopEvent_ = static_cast<void*>(stopEv);

    hookAcceptThread_ = std::thread([this, gen, stopEv] {
        std::wstring secErr;
        auto pipeSec = pipe_security::PipeSecurityDescriptor::createForCurrentUser(&secErr);
        if (!pipeSec || !pipeSec->attributes()) {
            // 安全描述符构造失败时严禁降级为 nullptr 默认 DACL，显式报错并终止监听
            std::fprintf(stderr, "agent hook pipe security descriptor creation failed; refusing to start insecure pipe\n");
            return;
        }
        HANDLE connectEv = CreateEventW(nullptr, TRUE, FALSE, nullptr);
        bool isFirstInstance = true;
        while (!hookStop_.load(std::memory_order_acquire)) {
            DWORD openMode = PIPE_ACCESS_DUPLEX | FILE_FLAG_OVERLAPPED;
            if (isFirstInstance) {
                openMode |= FILE_FLAG_FIRST_PIPE_INSTANCE;
            }
            HANDLE pipe = CreateNamedPipeW(
                hookPipeName_.c_str(),
                openMode,
                PIPE_TYPE_BYTE | PIPE_READMODE_BYTE | PIPE_WAIT | PIPE_REJECT_REMOTE_CLIENTS,
                static_cast<DWORD>(hooks::kMaxConcurrentHookClients),
                static_cast<DWORD>(hooks::kMaxHookResponseWireBytes), 65536, 0,
                pipeSec->attributes());
            if (pipe == INVALID_HANDLE_VALUE) {
                if (stopEv) {
                    if (WaitForSingleObject(stopEv, 100) == WAIT_OBJECT_0) break;
                } else {
                    Sleep(100);
                }
                continue;
            }
            isFirstInstance = false;

            ResetEvent(connectEv);
            OVERLAPPED ov{};
            ov.hEvent = connectEv;
            BOOL ok = ConnectNamedPipe(pipe, &ov);
            bool connected = false;
            if (ok) {
                connected = true;
            } else {
                DWORD err = GetLastError();
                if (err == ERROR_PIPE_CONNECTED) {
                    connected = true;
                } else if (err == ERROR_IO_PENDING) {
                    HANDLE handles[2] = {connectEv, stopEv};
                    DWORD waitRes = WaitForMultipleObjects(stopEv ? 2 : 1, handles, FALSE, INFINITE);
                    if (waitRes == WAIT_OBJECT_0) {
                        DWORD dummy = 0;
                        connected = GetOverlappedResult(pipe, &ov, &dummy, FALSE) != FALSE;
                    } else {
                        CancelIoEx(pipe, &ov);
                        DWORD dummy = 0;
                        GetOverlappedResult(pipe, &ov, &dummy, TRUE);
                        connected = false;
                    }
                }
            }

            if (hookStop_.load(std::memory_order_acquire) || !connected) {
                CloseHandle(pipe);
                if (hookStop_.load(std::memory_order_acquire)) break;
                continue;
            }

            if (!pipe_security::verifyConnectedPipeClient(pipe)) {
                DisconnectNamedPipe(pipe);
                CloseHandle(pipe);
                continue;
            }

            std::lock_guard clock(hookClientsMtx_);
            reapFinishedHookClientsLocked();
            if (hookStop_.load(std::memory_order_acquire) ||
                hookClients_.size() >= hooks::kMaxConcurrentHookClients) {
                DisconnectNamedPipe(pipe);
                CloseHandle(pipe);
                continue;
            }

            auto slot = std::make_unique<HookClientSlot>();
            slot->id = ++nextHookClientId_;
            slot->generation = gen;
            slot->pipe = static_cast<void*>(pipe);
            HookClientSlot* rawSlot = slot.get();
            slot->thread = std::thread(&AiSessionTracker::handleHookClient, this, rawSlot);
            hookClients_.push_back(std::move(slot));
        }
        if (connectEv) CloseHandle(connectEv);
    });
#else
    (void)pipeName;
    (void)onChanged;
#endif
}

void AiSessionTracker::stopHookServer() {
    stopHttpHookServer();
#ifdef _WIN32
    hookStop_.store(true, std::memory_order_release);
    hookGeneration_.fetch_add(1, std::memory_order_acq_rel);
    HANDLE stopEv = static_cast<HANDLE>(hookStopEvent_);
    if (stopEv) SetEvent(stopEv);

    if (hookAcceptThread_.joinable()) hookAcceptThread_.join();

    // 唤醒所有挂起中的 Hook 客户端，返回合法 "{}" 防止上游 JSON 解析失败，并清空回调防止停机后触发
    std::vector<std::shared_ptr<PendingHookRequest>> pending;
    {
        std::lock_guard lock(mutex_);
        hookOnChanged_ = nullptr;
        for (auto& [_, queue] : pendingHooks_) {
            for (auto& req : queue) pending.push_back(req);
        }
        pendingHooks_.clear();
        hookSessions_.clear();
    }
    wakePendingRequests(pending, "{}");

    // 严格 join 所有客户端工作线程（零 detach / 零 UAF）：
    // - 仍在读阶段的静默客户端已由 stopEv 立即唤醒并自取消 ReadFile 退出；
    // - 已进入 pending 的客户端被 wakePendingRequests 唤醒后，会限时写回合法 "{}" 再安全关闭句柄。
    std::vector<std::unique_ptr<HookClientSlot>> slotsToJoin;
    {
        std::lock_guard clock(hookClientsMtx_);
        slotsToJoin = std::move(hookClients_);
        hookClients_.clear();
    }
    for (auto& slot : slotsToJoin) {
        if (slot && slot->thread.joinable()) {
            slot->thread.join();
        }
    }

    if (stopEv) {
        CloseHandle(stopEv);
        hookStopEvent_ = nullptr;
    }
#endif
}

void AiSessionTracker::handleHookClient(HookClientSlot* slot) {
#ifdef _WIN32
    struct SlotDoneGuard {
        HookClientSlot* s;
        ~SlotDoneGuard() {
            if (s) s->done.store(true, std::memory_order_release);
        }
    } doneGuard{slot};

    if (!slot || !slot->pipe) return;
    HANDLE pipe = static_cast<HANDLE>(slot->pipe);
    HANDLE stopEv = static_cast<HANDLE>(hookStopEvent_);
    const uint64_t myGen = slot->generation;
    HANDLE ioEv = CreateEventW(nullptr, TRUE, FALSE, nullptr);

    auto isStopped = [&]() -> bool {
        return hookStop_.load(std::memory_order_acquire) ||
               hookGeneration_.load(std::memory_order_acquire) != myGen;
    };

    auto closePipe = [&]() {
        HANDLE toClose = nullptr;
        {
            std::lock_guard clock(hookClientsMtx_);
            toClose = static_cast<HANDLE>(slot->pipe);
            slot->pipe = nullptr;
        }
        if (toClose && toClose != INVALID_HANDLE_VALUE) {
            // 仅 CloseHandle 而不先 DisconnectNamedPipe：
            // 避免内核在客户端尚未读走 "{}"/决策 JSON 前丢弃管道缓冲区中的未读字节，同时不阻塞。
            CloseHandle(toClose);
        }
        if (ioEv) {
            CloseHandle(ioEv);
            ioEv = nullptr;
        }
    };

    constexpr DWORD kDecidedWriteDrainTimeoutMs = 2500;
    constexpr DWORD kFallbackEmptyWriteTimeoutMs = 250;

    auto writeAllBounded = [&](std::string_view payload,
                               DWORD timeoutMs,
                               bool abortOnStop,
                               size_t* totalWrittenOut,
                               bool* peerDisconnectedOut) -> bool {
        if (totalWrittenOut) *totalWrittenOut = 0;
        if (peerDisconnectedOut) *peerDisconnectedOut = false;
        if (!ioEv || payload.empty()) return false;
        if (abortOnStop && isStopped()) return false;

        const auto writeDeadline = std::chrono::steady_clock::now() + std::chrono::milliseconds(timeoutMs);
        size_t offset = 0;
        while (offset < payload.size()) {
            if (abortOnStop && isStopped()) {
                if (totalWrittenOut) *totalWrittenOut = offset;
                return false;
            }
            const auto now = std::chrono::steady_clock::now();
            if (now >= writeDeadline) {
                if (totalWrittenOut) *totalWrittenOut = offset;
                return false;
            }
            DWORD remainMs = static_cast<DWORD>(
                std::chrono::duration_cast<std::chrono::milliseconds>(writeDeadline - now).count());
            if (remainMs == 0) remainMs = 1;

            const DWORD chunkSize = static_cast<DWORD>(
                std::min<size_t>(payload.size() - offset, static_cast<size_t>(0x40000000u)));
            ResetEvent(ioEv);
            OVERLAPPED ov{};
            ov.hEvent = ioEv;
            DWORD written = 0;
            BOOL ok = WriteFile(pipe, payload.data() + offset, chunkSize, &written, &ov);
            if (!ok) {
                const DWORD err = GetLastError();
                if (err == ERROR_IO_PENDING) {
                    DWORD waitRes = WAIT_TIMEOUT;
                    if (abortOnStop && stopEv) {
                        HANDLE handles[2] = {ioEv, stopEv};
                        waitRes = WaitForMultipleObjects(2, handles, FALSE, remainMs);
                    } else {
                        waitRes = WaitForSingleObject(ioEv, remainMs);
                    }
                    if (waitRes == WAIT_OBJECT_0) {
                        if (!GetOverlappedResult(pipe, &ov, &written, FALSE)) {
                            const DWORD ovErr = GetLastError();
                            const size_t partialTransferred = std::max<size_t>(
                                static_cast<size_t>(written),
                                static_cast<size_t>(ov.InternalHigh));
                            offset += partialTransferred;
                            if (peerDisconnectedOut &&
                                (ovErr == ERROR_BROKEN_PIPE || ovErr == ERROR_NO_DATA ||
                                 ovErr == ERROR_PIPE_NOT_CONNECTED)) {
                                *peerDisconnectedOut = true;
                            }
                            if (totalWrittenOut) *totalWrittenOut = offset;
                            return false;
                        }
                    } else {
                        CancelIoEx(pipe, &ov);
                        DWORD cancelledWritten = 0;
                        const BOOL ovOk = GetOverlappedResult(pipe, &ov, &cancelledWritten, TRUE);
                        const DWORD ovErr = ovOk ? ERROR_SUCCESS : GetLastError();
                        // 即使 CancelIoEx 使 GetOverlappedResult 返回 FALSE (ERROR_OPERATION_ABORTED)，
                        // 仍需按实际已交付字节（cancelledWritten / ov.InternalHigh）计入 offset，
                        // 防止客户端已读走部分前缀后被误判为 0 字节写入并追写 "{}" 破坏 JSON。
                        const size_t cancelledTransferred = std::max<size_t>(
                            static_cast<size_t>(cancelledWritten),
                            static_cast<size_t>(ov.InternalHigh));
                        offset += cancelledTransferred;
                        if (!ovOk && peerDisconnectedOut &&
                            (ovErr == ERROR_BROKEN_PIPE || ovErr == ERROR_NO_DATA ||
                             ovErr == ERROR_PIPE_NOT_CONNECTED)) {
                            *peerDisconnectedOut = true;
                        }
                        if (totalWrittenOut) *totalWrittenOut = offset;
                        return false;
                    }
                } else {
                    if (peerDisconnectedOut &&
                        (err == ERROR_BROKEN_PIPE || err == ERROR_NO_DATA ||
                         err == ERROR_PIPE_NOT_CONNECTED)) {
                        *peerDisconnectedOut = true;
                    }
                    if (totalWrittenOut) *totalWrittenOut = offset;
                    return false;
                }
            }
            if (written == 0) {
                if (totalWrittenOut) *totalWrittenOut = offset;
                return false;
            }
            offset += written;
        }
        if (totalWrittenOut) *totalWrittenOut = offset;
        return true;
    };

    auto writeBoundedAndClose = [&](std::string_view resp,
                                    DWORD timeoutMs = 1000,
                                    bool abortOnStop = true) {
        if (resp.empty() || resp.size() > hooks::kMaxHookResponseWireBytes) {
            // 纵深防御：绝不向管道写入超过 256 KiB 原子出站缓冲配额的响应，
            // 避免停服取消后产生半截 JSON 或 0B EOF；超限统一在发起 WriteFile 前安全退回 "{}"。
            resp = "{}";
        }
        size_t totalWritten = 0;
        bool peerDisconnected = false;
        // 注意：Windows npfs.sys 在 CancelIoEx 取消部分已读的 WriteFile IRP 时可能将
        // IoStatus.Information (ov.InternalHigh) 置 0；因此一旦已发起 WriteFile 且未完整写完，
        // 绝不可事后追写 "{}"，否则会在客户端已读走的响应前缀后拼接 "{}" 形成非法 JSON。
        // 所有被 respond() 接受的决策均已严格校验 <= kMaxHookResponseWireBytes（256 KiB），
        // 可在单次 WriteFile 中原子写入内核管道出站缓冲，停服时保证完整送达。
        (void)writeAllBounded(resp, timeoutMs, abortOnStop, &totalWritten, &peerDisconnected);
        closePipe();
    };

    // 使用 overlapped ReadFile（带停机事件取消与 5 秒读超时），绝不在静默客户端上永久阻塞
    std::string raw;
    char buf[8192];
    const auto readDeadline = std::chrono::steady_clock::now() + std::chrono::seconds(5);
    bool readAborted = false;
    while (!isStopped()) {
        auto nowSteady = std::chrono::steady_clock::now();
        if (nowSteady >= readDeadline) {
            readAborted = true;
            break;
        }
        DWORD waitMs = static_cast<DWORD>(
            std::chrono::duration_cast<std::chrono::milliseconds>(readDeadline - nowSteady).count());
        if (waitMs == 0) waitMs = 1;

        ResetEvent(ioEv);
        OVERLAPPED ov{};
        ov.hEvent = ioEv;
        DWORD readBytes = 0;
        BOOL ok = ReadFile(pipe, buf, sizeof(buf), &readBytes, &ov);
        if (!ok) {
            DWORD err = GetLastError();
            if (err == ERROR_IO_PENDING) {
                HANDLE handles[2] = {ioEv, stopEv};
                DWORD waitRes = WaitForMultipleObjects(stopEv ? 2 : 1, handles, FALSE, waitMs);
                if (waitRes == WAIT_OBJECT_0) {
                    if (!GetOverlappedResult(pipe, &ov, &readBytes, FALSE)) {
                        DWORD ovErr = GetLastError();
                        if (ovErr == ERROR_BROKEN_PIPE || ovErr == ERROR_HANDLE_EOF) break;
                        readAborted = true;
                        break;
                    }
                } else {
                    CancelIoEx(pipe, &ov);
                    DWORD dummy = 0;
                    GetOverlappedResult(pipe, &ov, &dummy, TRUE);
                    readAborted = true;
                    break;
                }
            } else if (err == ERROR_BROKEN_PIPE || err == ERROR_HANDLE_EOF) {
                break;
            } else {
                readAborted = true;
                break;
            }
        }
        if (readBytes == 0) break;
        if (raw.size() + readBytes > hooks::kMaxHookPayloadBytes) {
            writeBoundedAndClose("{}");
            return;
        }
        raw.append(buf, readBytes);
        if (!raw.empty() && raw.back() == '\n') break;
    }

    if (readAborted || isStopped() || raw.empty()) {
        closePipe();
        return;
    }

    const int64_t nowSec = currentUnixSec();
    std::string immediateReply = "{}";
    auto pendingToken = ingestHookPayload(raw, nowSec, &immediateReply);
    if (!pendingToken || isStopped()) {
        const bool stoppedNow = isStopped();
        writeBoundedAndClose(immediateReply, stoppedNow ? 250 : 1000, /*abortOnStop=*/!stoppedNow);
        return;
    }

    // 查找本次创建的挂起请求句柄并获取超时配置
    std::shared_ptr<PendingHookRequest> req;
    int64_t timeoutSec = hooks::kDefaultApprovalTimeoutSec;
    {
        std::lock_guard lock(mutex_);
        timeoutSec = std::clamp<int64_t>(config_.approvalTimeoutSec, 5, 3600);
        for (const auto& [_, queue] : pendingHooks_) {
            for (const auto& candidate : queue) {
                if (candidate && candidate->token == *pendingToken) {
                    req = candidate;
                    break;
                }
            }
            if (req) break;
        }
    }
    if (!req) {
        const bool stoppedNow = isStopped();
        writeBoundedAndClose("{}", stoppedNow ? 250 : 1000, /*abortOnStop=*/!stoppedNow);
        return;
    }

    // 阻塞等待用户决策 / 异步钩子精确消解 / 超时 / 客户端断管 / 服务关闭
    std::string decision = "{}";
    bool reqDecided = false;
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(timeoutSec);
    bool disconnected = false;
    bool timedOut = false;
    {
        std::unique_lock plock(req->mtx);
        while (!req->decided) {
            if (isStopped()) {
                // 若 respond() 或 stopHookServer() 正在写入 req->decided，短暂等待其落位后再读出最终决策
                req->cv.wait_for(plock, std::chrono::milliseconds(500), [&] {
                    return req->decided;
                });
                break;
            }
            if (std::chrono::steady_clock::now() >= deadline) {
                timedOut = true;
                break;
            }
            req->cv.wait_for(plock, std::chrono::milliseconds(150), [&] {
                return req->decided || isStopped();
            });
            if (req->decided) break;
            if (isStopped()) continue;

            // 主动探测对端是否已退出或关闭管道，避免残留僵尸审批卡
            DWORD avail = 0;
            if (!PeekNamedPipe(pipe, nullptr, 0, nullptr, &avail, nullptr)) {
                DWORD err = GetLastError();
                if (err == ERROR_BROKEN_PIPE || err == ERROR_PIPE_NOT_CONNECTED) {
                    disconnected = true;
                    break;
                }
            }
        }
        reqDecided = req->decided;
        if (req->decided && !req->responseJson.empty()) {
            decision = req->responseJson;
        }
    }

    const bool hasNonEmptyDecision = reqDecided && !decision.empty() && decision != "{}";

    if (isStopped()) {
        // 停服时：
        // - 对已 respond 成功的非空决策响应，给予有界排空预算（2500ms）且不被 stopEv 提前取消；
        // - 对未决 pending 被停服唤醒的 "{}"，限时 250ms 写回合法 "{}" 后关闭句柄。
        if (!disconnected) {
            writeBoundedAndClose(decision.empty() ? std::string_view("{}") : std::string_view(decision),
                                 /*timeoutMs=*/hasNonEmptyDecision ? kDecidedWriteDrainTimeoutMs
                                                                   : kFallbackEmptyWriteTimeoutMs,
                                 /*abortOnStop=*/false);
        } else {
            closePipe();
        }
        return;
    }

    if (disconnected) {
        disconnectPendingHook(req->sessionId, req->token, currentUnixSec());
        closePipe();
        return;
    }

    if (timedOut) {
        // 审批超时：按 token 精确清理当前请求，安全退回 "{}" 交还终端
        std::function<void()> onChangedCb;
        {
            std::lock_guard lock(mutex_);
            auto pit = pendingHooks_.find(req->sessionId);
            if (pit != pendingHooks_.end()) {
                auto& queue = pit->second;
                auto qit = std::find_if(queue.begin(), queue.end(),
                                        [&](const std::shared_ptr<PendingHookRequest>& r) {
                                            return r && r->token == req->token;
                                        });
                if (qit != queue.end()) {
                    queue.erase(qit);
                    if (queue.empty()) pendingHooks_.erase(pit);
                    onChangedCb = hookOnChanged_;
                    const int64_t ts = currentUnixSec();
                    auto markTimeout = [&](AiSession& sess) {
                        syncSessionFromPendingQueueLocked(sess, req->sessionId);
                        if (!sess.hookWaiting) {
                            sess.status = SessionStatus::Running;
                            sess.statusText = statusString(sess.status);
                            sess.lastFeedback = "审批超时，已交还终端";
                            sess.lastFeedbackAtSec = ts;
                        }
                    };
                    if (auto hit = hookSessions_.find(req->sessionId); hit != hookSessions_.end()) {
                        markTimeout(hit->second);
                    }
                    auto it = std::find_if(sessions_.begin(), sessions_.end(),
                                           [&](const AiSession& s) { return s.id == req->sessionId; });
                    if (it != sessions_.end()) {
                        markTimeout(*it);
                    }
                }
            }
        }
        if (onChangedCb && !isStopped()) onChangedCb();
        writeBoundedAndClose("{}", kFallbackEmptyWriteTimeoutMs, /*abortOnStop=*/false);
        return;
    }

    // 已决定的响应（即使写回期间并发触发 stopHookServer）也必须走有界排空（不被 stopEv 提前取消）
    writeBoundedAndClose(decision,
                         /*timeoutMs=*/hasNonEmptyDecision ? kDecidedWriteDrainTimeoutMs : 1000,
                         /*abortOnStop=*/false);
#else
    (void)slot;
#endif
}

void AiSessionTracker::reapFinishedHttpClientsLocked() {
    for (auto it = httpClients_.begin(); it != httpClients_.end();) {
        if (*it && (*it)->done.load(std::memory_order_acquire)) {
            if ((*it)->thread.joinable()) (*it)->thread.join();
            it = httpClients_.erase(it);
        } else {
            ++it;
        }
    }
}

std::string AiSessionTracker::httpHookToken() const {
    std::lock_guard lock(httpAuthMtx_);
    return httpHookToken_;
}

std::filesystem::path AiSessionTracker::httpHookCurlConfigPath() const {
    std::lock_guard lock(httpAuthMtx_);
    return httpHookCurlConfigPath_;
}

bool AiSessionTracker::startHttpHookServer(uint16_t port, std::string bearerToken) {
#ifdef _WIN32
    stopHttpHookServer();
    std::filesystem::path dataDirSnapshot;
    {
        std::lock_guard lock(mutex_);
        dataDirSnapshot = paths_.dataDir;
    }
    std::filesystem::path curlCfgPath;
    if (!bearerToken.empty()) {
        if (!http_security::isValidHookBearerToken(bearerToken)) {
            return false;
        }
    } else if (!dataDirSnapshot.empty()) {
        bearerToken = http_security::loadOrCreatePersistedHookToken(dataDirSnapshot, &curlCfgPath);
        if (!http_security::isValidHookBearerToken(bearerToken)) {
            return false;
        }
    } else {
        bearerToken = http_security::generateRandomHexToken(http_security::kDefaultTokenBytes);
    }

    static const bool wsaReady = []() {
        WSADATA wsa{};
        return WSAStartup(MAKEWORD(2, 2), &wsa) == 0;
    }();
    if (!wsaReady) return false;

    SOCKET listenSock = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
    if (listenSock == INVALID_SOCKET) return false;

    // 严格独占环回地址绑定（SO_EXCLUSIVEADDRUSE 防止端口劫持）
    BOOL excl = TRUE;
    setsockopt(listenSock, SOL_SOCKET, SO_EXCLUSIVEADDRUSE, reinterpret_cast<const char*>(&excl), sizeof(excl));

    sockaddr_in addr{};
    addr.sin_family = AF_INET;
    addr.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    addr.sin_port = htons(port);
    if (bind(listenSock, reinterpret_cast<sockaddr*>(&addr), sizeof(addr)) != 0 ||
        listen(listenSock, 16) != 0) {
        closesocket(listenSock);
        return false;
    }

    sockaddr_in bound{};
    int boundLen = sizeof(bound);
    if (getsockname(listenSock, reinterpret_cast<sockaddr*>(&bound), &boundLen) != 0) {
        closesocket(listenSock);
        return false;
    }
    const uint16_t actualPort = ntohs(bound.sin_port);
    {
        std::lock_guard authLock(httpAuthMtx_);
        httpHookToken_ = std::move(bearerToken);
        httpHookCurlConfigPath_ = std::move(curlCfgPath);
    }
    const uint64_t gen = httpHookGeneration_.fetch_add(1, std::memory_order_acq_rel) + 1;
    httpHookStop_.store(false, std::memory_order_release);
    httpHookPort_.store(actualPort, std::memory_order_release);
    httpListenSocket_.store(static_cast<uintptr_t>(listenSock), std::memory_order_release);

    httpAcceptThread_ = std::thread([this, gen, listenSock] {
        while (!httpHookStop_.load(std::memory_order_acquire)) {
            sockaddr_in peer{};
            int peerLen = sizeof(peer);
            SOCKET client = accept(listenSock, reinterpret_cast<sockaddr*>(&peer), &peerLen);
            if (client == INVALID_SOCKET) {
                if (httpHookStop_.load(std::memory_order_acquire)) break;
                Sleep(20);
                continue;
            }
            // 双重校验对端必须是本机环回 127.0.0.1
            if (ntohl(peer.sin_addr.s_addr) != INADDR_LOOPBACK) {
                closesocket(client);
                continue;
            }
            std::lock_guard clock(httpClientsMtx_);
            reapFinishedHttpClientsLocked();
            const auto nowTp = std::chrono::steady_clock::now();
            if (httpClients_.size() >= hooks::kMaxConcurrentHookClients) {
                // 主动唤醒并驱逐已超过最大生命周期的滞留长连接，防止槽位永久耗尽
                const auto maxLife = std::chrono::seconds(hooks::kMaxApprovalTimeoutSec + 30);
                for (auto& existing : httpClients_) {
                    if (existing && !existing->done.load(std::memory_order_acquire) &&
                        existing->acceptedAt.time_since_epoch().count() != 0 &&
                        nowTp - existing->acceptedAt >= maxLife) {
                        existing->shutdownSocket([](uintptr_t s) {
                            shutdown(static_cast<SOCKET>(s), SD_BOTH);
                        });
                    }
                }
                reapFinishedHttpClientsLocked();
            }
            if (httpHookStop_.load(std::memory_order_acquire) ||
                httpClients_.size() >= hooks::kMaxConcurrentHookClients) {
                closesocket(client);
                continue;
            }
            auto slot = std::make_unique<HttpHookClientSlot>();
            slot->id = ++nextHttpClientId_;
            slot->generation = gen;
            slot->sock = static_cast<uintptr_t>(client);
            slot->acceptedAt = nowTp;
            HttpHookClientSlot* rawSlot = slot.get();
            slot->thread = std::thread(&AiSessionTracker::handleHttpHookClient, this, rawSlot);
            httpClients_.push_back(std::move(slot));
        }
    });
    return true;
#else
    (void)port;
    (void)bearerToken;
    return false;
#endif
}

void AiSessionTracker::stopHttpHookServer() {
#ifdef _WIN32
    httpHookStop_.store(true, std::memory_order_release);
    httpHookGeneration_.fetch_add(1, std::memory_order_acq_rel);
    httpHookPort_.store(0, std::memory_order_release);

    const uintptr_t rawSock = httpListenSocket_.exchange(~static_cast<uintptr_t>(0), std::memory_order_acq_rel);
    if (rawSock != ~static_cast<uintptr_t>(0)) {
        closesocket(static_cast<SOCKET>(rawSock));
    }
    if (httpAcceptThread_.joinable()) {
        httpAcceptThread_.join();
    }

    // 唤醒任何挂起等待中的 HTTP Hook 客户端，再安全 join 所有工作线程
    std::vector<std::shared_ptr<PendingHookRequest>> pending;
    {
        std::lock_guard lock(mutex_);
        for (auto& [_, queue] : pendingHooks_) {
            for (auto& req : queue) pending.push_back(req);
        }
    }
    wakePendingRequests(pending, "{}");

    std::vector<std::unique_ptr<HttpHookClientSlot>> slotsToJoin;
    {
        std::lock_guard clock(httpClientsMtx_);
        for (auto& s : httpClients_) {
            if (s) {
                s->shutdownSocket([](uintptr_t raw) {
                    shutdown(static_cast<SOCKET>(raw), SD_BOTH);
                });
            }
        }
        slotsToJoin = std::move(httpClients_);
        httpClients_.clear();
    }
    for (auto& s : slotsToJoin) {
        if (s && s->thread.joinable()) s->thread.join();
    }
#endif
}

void AiSessionTracker::handleHttpHookClient(HttpHookClientSlot* slot) {
#ifdef _WIN32
    auto closeSlotSocket = [](HttpHookClientSlot* s) noexcept {
        if (!s) return;
        s->closeSocket([](uintptr_t raw) {
            const SOCKET sc = static_cast<SOCKET>(raw);
            shutdown(sc, SD_BOTH);
            closesocket(sc);
        });
    };

    struct SlotCleanupGuard {
        HttpHookClientSlot* s;
        decltype(closeSlotSocket)& closer;
        ~SlotCleanupGuard() {
            closer(s);
            if (s) s->done.store(true, std::memory_order_release);
        }
    } cleanupGuard{slot, closeSlotSocket};

    if (!slot) return;
    SOCKET client = INVALID_SOCKET;
    {
        std::lock_guard lk(slot->sockMtx);
        if (slot->sock == HttpHookClientSlot::kInvalidSocket) return;
        client = static_cast<SOCKET>(slot->sock);
    }
    const uint64_t myGen = slot->generation;

    auto isStopped = [&]() -> bool {
        return httpHookStop_.load(std::memory_order_acquire) ||
               httpHookGeneration_.load(std::memory_order_acquire) != myGen;
    };

    auto sendHttpAndClose = [&](int code, std::string_view statusText, std::string_view jsonBody) {
        std::ostringstream oss;
        oss << "HTTP/1.1 " << code << " " << statusText << "\r\n"
            << "Content-Type: application/json; charset=utf-8\r\n"
            << "Cache-Control: no-store\r\n"
            << "X-Content-Type-Options: nosniff\r\n"
            << "Content-Length: " << jsonBody.size() << "\r\n"
            << "Connection: close\r\n\r\n"
            << jsonBody;
        const std::string wire = oss.str();
        size_t sent = 0;
        while (sent < wire.size()) {
            const int n = send(client, wire.data() + sent, static_cast<int>(wire.size() - sent), 0);
            if (n <= 0) break;
            sent += static_cast<size_t>(n);
        }
        // RFC 7230 §6.6 优雅半关闭：先发 FIN 再有界排空对端残余请求体，避免提前 closesocket 触发 TCP RST
        // （例如客户端分两次 send 发送请求头与请求体，而服务端在头校验阶段即返回 401/403/415/413）。
        shutdown(client, SD_SEND);
        if (!isStopped()) {
            constexpr size_t kMaxGracefulDrainBytes = 64 * 1024;
            constexpr int64_t kMaxGracefulDrainMs = 200;
            DWORD drainTimeoutMs = 50;
            setsockopt(client, SOL_SOCKET, SO_RCVTIMEO,
                       reinterpret_cast<const char*>(&drainTimeoutMs), sizeof(drainTimeoutMs));
            const auto drainDeadline = std::chrono::steady_clock::now() +
                                       std::chrono::milliseconds(kMaxGracefulDrainMs);
            char drainBuf[2048];
            size_t drained = 0;
            while (!isStopped() && drained < kMaxGracefulDrainBytes &&
                   std::chrono::steady_clock::now() < drainDeadline) {
                const int dn = recv(client, drainBuf, static_cast<int>(sizeof(drainBuf)), 0);
                if (dn <= 0) break;
                drained += static_cast<size_t>(dn);
            }
        }
        closeSlotSocket(slot);
    };

    // 限制单次读超时 5 秒且总读取时间不超过 10 秒，避免慢速连接（Slowloris）占死槽位
    DWORD rcvTimeoutMs = 5000;
    setsockopt(client, SOL_SOCKET, SO_RCVTIMEO, reinterpret_cast<const char*>(&rcvTimeoutMs), sizeof(rcvTimeoutMs));
    DWORD sndTimeoutMs = 3000;
    setsockopt(client, SOL_SOCKET, SO_SNDTIMEO, reinterpret_cast<const char*>(&sndTimeoutMs), sizeof(sndTimeoutMs));

    const auto readDeadline = std::chrono::steady_clock::now() + std::chrono::milliseconds(hooks::kMaxHttpReadTotalMs);
    std::string reqBuf;
    reqBuf.reserve(4096);
    size_t headerEnd = std::string::npos;
    http_security::ParsedHttpHead parsedHead{};
    http_security::HttpHookValidationResult validation{};
    bool validated = false;
    const uint16_t boundPort = httpHookPort();
    const std::string expectedToken = httpHookToken();
    char tmp[4096];

    http_security::BodyReadOutcome readOutcome = http_security::BodyReadOutcome::Complete;
    while (!isStopped()) {
        const auto nowTp = std::chrono::steady_clock::now();
        if (nowTp >= readDeadline) {
            readOutcome = http_security::BodyReadOutcome::TimedOut;
            break;
        }
        const auto remMs = std::chrono::duration_cast<std::chrono::milliseconds>(readDeadline - nowTp).count();
        DWORD stepTimeoutMs = static_cast<DWORD>(std::clamp<int64_t>(remMs, 1, 5000));
        setsockopt(client, SOL_SOCKET, SO_RCVTIMEO, reinterpret_cast<const char*>(&stepTimeoutMs), sizeof(stepTimeoutMs));

        const int n = recv(client, tmp, sizeof(tmp), 0);
        if (n == 0) {
            readOutcome = http_security::BodyReadOutcome::PrematureEofOrError;
            break;
        }
        if (n < 0) {
            const int wsaErr = WSAGetLastError();
            if (wsaErr == WSAETIMEDOUT) {
                if (std::chrono::steady_clock::now() >= readDeadline) {
                    readOutcome = http_security::BodyReadOutcome::TimedOut;
                    break;
                }
                continue;
            }
            readOutcome = http_security::BodyReadOutcome::PrematureEofOrError;
            break;
        }
        reqBuf.append(tmp, static_cast<size_t>(n));
        if (headerEnd == std::string::npos) {
            headerEnd = reqBuf.find("\r\n\r\n");
            if (headerEnd != std::string::npos) {
                parsedHead = http_security::parseHttpRequestHead(std::string_view(reqBuf.data(), headerEnd));
                validation = http_security::validateHttpHookRequest(parsedHead, boundPort, expectedToken);
                validated = true;
                if (!validation.ok) {
                    sendHttpAndClose(validation.statusCode, validation.statusText,
                                     std::string("{\"error\":\"") + validation.errorCode + "\"}");
                    return;
                }
            } else if (reqBuf.size() > http_security::kMaxHttpHeaderBytes) {
                sendHttpAndClose(431, "Request Header Fields Too Large", "{\"error\":\"header_too_large\"}");
                return;
            }
        }
        if (headerEnd != std::string::npos && reqBuf.size() >= headerEnd + 4 + parsedHead.contentLength) {
            readOutcome = http_security::BodyReadOutcome::Complete;
            break;
        }
    }

    if (headerEnd == std::string::npos || !validated || isStopped()) {
        closeSlotSocket(slot);
        return;
    }

    if (validation.route == http_security::HookRoute::Health) {
        std::ostringstream health;
        health << "{\"ok\":true,\"service\":\"dotisle-agent-hook\",\"port\":" << boundPort << "}";
        sendHttpAndClose(200, "OK", health.str());
        return;
    }

    if (validation.route != http_security::HookRoute::Hook &&
        validation.route != http_security::HookRoute::Quota) {
        sendHttpAndClose(404, "Not Found", "{\"error\":\"not_found\"}");
        return;
    }

    const size_t receivedBodyBytes = reqBuf.size() - (headerEnd + 4);
    const auto bodyCheck = http_security::validateHttpBodyCompleteness(
        parsedHead.contentLength,
        receivedBodyBytes,
        isStopped() ? http_security::BodyReadOutcome::ServerStopped : readOutcome);
    if (!bodyCheck.ok) {
        sendHttpAndClose(bodyCheck.statusCode, bodyCheck.statusText,
                         std::string("{\"error\":\"") + bodyCheck.errorCode + "\"}");
        return;
    }

    const std::string_view body(reqBuf.data() + headerEnd + 4, parsedHead.contentLength);
    if (validation.route == http_security::HookRoute::Quota) {
        if (body.empty()) {
            sendHttpAndClose(400, "Bad Request", "{\"ok\":false,\"error\":\"empty_quota_payload\"}");
            return;
        }
        std::function<size_t(std::string_view, int64_t)> handler;
        {
            std::lock_guard lock(mutex_);
            handler = quotaIngestHandler_;
        }
        if (!handler) {
            sendHttpAndClose(503, "Service Unavailable", "{\"ok\":false,\"error\":\"quota_handler_unavailable\"}");
            return;
        }
        const size_t ingested = handler(body, currentUnixSec());
        if (ingested == 0) {
            sendHttpAndClose(400, "Bad Request", "{\"ok\":false,\"ingested\":0,\"error\":\"invalid_quota_payload\"}");
            return;
        }
        std::ostringstream reply;
        reply << "{\"ok\":true,\"ingested\":" << ingested << "}";
        sendHttpAndClose(200, "OK", reply.str());
        return;
    }

    if (body.empty()) {
        sendHttpAndClose(200, "OK", "{}");
        return;
    }

    const int64_t nowSec = currentUnixSec();
    std::string immediateReply = "{}";
    auto pendingToken = ingestHookPayload(body, nowSec, &immediateReply);
    if (!pendingToken || isStopped()) {
        sendHttpAndClose(200, "OK", immediateReply.empty() ? std::string_view("{}") : std::string_view(immediateReply));
        return;
    }

    std::shared_ptr<PendingHookRequest> req;
    int64_t timeoutSec = hooks::kDefaultApprovalTimeoutSec;
    {
        std::lock_guard lock(mutex_);
        timeoutSec = std::clamp<int64_t>(config_.approvalTimeoutSec, 5, hooks::kMaxApprovalTimeoutSec);
        for (const auto& [_, queue] : pendingHooks_) {
            for (const auto& candidate : queue) {
                if (candidate && candidate->token == *pendingToken) {
                    req = candidate;
                    break;
                }
            }
            if (req) break;
        }
    }
    if (!req) {
        sendHttpAndClose(200, "OK", "{}");
        return;
    }

    std::string decision = "{}";
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(timeoutSec);
    bool disconnected = false;
    bool timedOut = false;
    {
        std::unique_lock plock(req->mtx);
        while (!req->decided) {
            if (isStopped()) break;
            if (std::chrono::steady_clock::now() >= deadline) {
                timedOut = true;
                break;
            }
            req->cv.wait_for(plock, std::chrono::milliseconds(150), [&] {
                return req->decided || isStopped();
            });
            if (req->decided || isStopped()) break;

            // 非阻塞探测对端是否已断开或异常重置连接
            fd_set readfds;
            FD_ZERO(&readfds);
            FD_SET(client, &readfds);
            timeval tv{0, 0};
            if (select(0, &readfds, nullptr, nullptr, &tv) > 0) {
                char peekByte = 0;
                const int peeked = recv(client, &peekByte, 1, MSG_PEEK);
                if (peeked == 0 || (peeked == SOCKET_ERROR && WSAGetLastError() != WSAEWOULDBLOCK)) {
                    disconnected = true;
                    break;
                }
            }
        }
        if (req->decided && !req->responseJson.empty()) {
            decision = req->responseJson;
        }
    }

    if (disconnected) {
        disconnectPendingHook(req->sessionId, req->token, currentUnixSec());
        closeSlotSocket(slot);
        return;
    }
    if (timedOut) {
        disconnectPendingHook(req->sessionId, req->token, currentUnixSec());
        sendHttpAndClose(200, "OK", "{}");
        return;
    }
    sendHttpAndClose(200, "OK", decision.empty() ? std::string_view("{}") : std::string_view(decision));
#else
    (void)slot;
#endif
}

} // namespace island::ai_session
