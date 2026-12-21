#include "ai_session.h"

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <tlhelp32.h>
#endif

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

std::string envUtf8(const char* name) {
#ifdef _WIN32
    int wlen = MultiByteToWideChar(CP_UTF8, 0, name, -1, nullptr, 0);
    if (wlen <= 1) return {};
    std::wstring wname(static_cast<size_t>(wlen - 1), L'\0');
    MultiByteToWideChar(CP_UTF8, 0, name, -1, wname.data(), wlen - 1);
    DWORD needed = GetEnvironmentVariableW(wname.c_str(), nullptr, 0);
    if (needed == 0) return {};
    std::wstring wval(needed, L'\0');
    DWORD got = GetEnvironmentVariableW(wname.c_str(), wval.data(), needed);
    if (got == 0) return {};
    wval.resize(got);
    int ulen = WideCharToMultiByte(CP_UTF8, 0, wval.data(), static_cast<int>(wval.size()), nullptr, 0, nullptr, nullptr);
    if (ulen <= 0) return {};
    std::string out(static_cast<size_t>(ulen), '\0');
    WideCharToMultiByte(CP_UTF8, 0, wval.data(), static_cast<int>(wval.size()), out.data(), ulen, nullptr, nullptr);
    return out;
#else
    const char* v = std::getenv(name);
    return v ? std::string(v) : std::string{};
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
    SessionStatus status = SessionStatus::Running;
    std::string currentTool;
    std::string approvalId;
    std::string approvalPrompt;
    std::string project;
    std::string sessionId;
    std::filesystem::path responseFile;
    int64_t timestampSec = 0;
};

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
    if (lower == "running" || lower == "active" || lower == "working" || lower == "in_progress" ||
        lower == "assistant" || lower == "streaming") {
        return SessionStatus::Running;
    }
    return std::nullopt;
}

std::string projectBaseName(std::string_view cwd) {
    if (cwd.empty()) return {};
    std::filesystem::path p(cwd);
    auto name = p.filename().string();
    if (name.empty() && p.has_parent_path()) name = p.parent_path().filename().string();
    return name;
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

    if (auto rf = obj.str("responseFile"); rf && !rf->empty()) out.responseFile = std::filesystem::path(*rf);
    else if (auto rf2 = obj.str("response_file"); rf2 && !rf2->empty()) out.responseFile = std::filesystem::path(*rf2);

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

    // Claude / Gemini message content blocks: check tool_use or waiting_approval markers
    if (!out.recognized) {
        if (const auto* msg = obj.get("message"); msg && msg->type == JsonNode::Type::Object) {
            if (auto role = msg->str("role"); role && *role == "assistant") {
                if (const auto* content = msg->get("content"); content && content->type == JsonNode::Type::Array) {
                    for (const auto& block : content->arrVal) {
                        if (block.type != JsonNode::Type::Object) continue;
                        if (auto btype = block.str("type"); btype && *btype == "tool_use") {
                            out.recognized = true;
                            out.terminal = false;
                            out.status = SessionStatus::ToolUse;
                            if (auto name = block.str("name"); name && !name->empty()) out.currentTool = *name;
                            if (auto id = block.str("id"); id && !id->empty()) out.approvalId = *id;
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
            auto trimmed = trimAscii(line);
            if (trimmed.empty() || trimmed.front() != '{') continue;
            auto node = parseJson(trimmed);
            if (!node || node->type != JsonNode::Type::Object) continue;

            // Carry forward sessionId / project from earlier header lines (e.g. session_meta)
            if (auto sid = node->str("sessionId"); sid && !sid->empty()) inheritedSessionId = *sid;
            else if (auto sid2 = node->str("session_id"); sid2 && !sid2->empty()) inheritedSessionId = *sid2;
            if (auto cwd = node->str("cwd"); cwd && !cwd->empty()) inheritedProject = projectBaseName(*cwd);
            if (const auto* payload = node->get("payload"); payload && payload->type == JsonNode::Type::Object) {
                if (auto pid = payload->str("id"); pid && !pid->empty() && inheritedSessionId.empty()) inheritedSessionId = *pid;
                if (auto cwd = payload->str("cwd"); cwd && !cwd->empty()) inheritedProject = projectBaseName(*cwd);
            }

            ParsedState st;
            if (parseSessionObject(*node, st)) {
                if (st.sessionId.empty()) st.sessionId = inheritedSessionId;
                if (st.project.empty()) st.project = inheritedProject;
                if (!latest || st.timestampSec >= latest->timestampSec) {
                    latest = std::move(st);
                }
            }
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
                           std::vector<std::filesystem::path>& out) {
    std::error_code ec;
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
        if (!std::filesystem::is_directory(dir, ec)) return;
        auto opts = std::filesystem::directory_options::skip_permission_denied;
        for (auto it = std::filesystem::recursive_directory_iterator(dir, opts, ec);
             !ec && it != std::filesystem::recursive_directory_iterator(); it.increment(ec)) {
            if (it.depth() > maxDepth) {
                it.disable_recursion_pending();
                continue;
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
        if (std::isalnum(c) || c == '-' || c == '_' || c == '.') {
            out.push_back(static_cast<char>(c));
        }
        if (out.size() >= 64) break;
    }
    return out;
}

} // namespace

std::string agentIdString(AgentKind agent) {
    switch (agent) {
    case AgentKind::Claude: return "claude";
    case AgentKind::Codex: return "codex";
    case AgentKind::Gemini: return "gemini";
    }
    return "claude";
}

std::string agentDisplayName(AgentKind agent) {
    switch (agent) {
    case AgentKind::Claude: return "Claude Code";
    case AgentKind::Codex: return "Codex CLI";
    case AgentKind::Gemini: return "Gemini CLI";
    }
    return "Claude Code";
}

std::string statusString(SessionStatus status) {
    switch (status) {
    case SessionStatus::Running: return "running";
    case SessionStatus::Thinking: return "thinking";
    case SessionStatus::ToolUse: return "tool_use";
    case SessionStatus::WaitingApproval: return "waiting_approval";
    }
    return "running";
}

std::optional<int64_t> parseStrictEpochNumber(double raw) {
    if (!std::isfinite(raw) || raw <= 0.0) return std::nullopt;
    int64_t v = static_cast<int64_t>(raw);
    if (v >= 100000000000LL) v /= 1000; // milliseconds -> seconds
    if (v < kMinValidEpochSec) return std::nullopt;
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
    if (w.empty()) return {};
    int n = WideCharToMultiByte(CP_UTF8, 0, w.data(), static_cast<int>(w.size()), nullptr, 0, nullptr, nullptr);
    if (n <= 0) return {};
    std::string out(static_cast<size_t>(n), '\0');
    WideCharToMultiByte(CP_UTF8, 0, w.data(), static_cast<int>(w.size()), out.data(), n, nullptr, nullptr);
    return out;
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

struct WindowCollectCtx {
    std::unordered_map<uint32_t, std::string> titles;
};

BOOL CALLBACK collectVisibleWindowsProc(HWND hwnd, LPARAM lparam) {
    if (!IsWindowVisible(hwnd)) return TRUE;
    int len = GetWindowTextLengthW(hwnd);
    if (len <= 0) return TRUE;
    DWORD pid = 0;
    GetWindowThreadProcessId(hwnd, &pid);
    if (pid == 0) return TRUE;
    auto* ctx = reinterpret_cast<WindowCollectCtx*>(lparam);
    if (ctx->titles.contains(pid)) return TRUE;
    std::wstring buf(static_cast<size_t>(len + 1), L'\0');
    int got = GetWindowTextW(hwnd, buf.data(), len + 1);
    if (got > 0) {
        buf.resize(static_cast<size_t>(got));
        ctx->titles.emplace(pid, wideToUtf8Local(buf));
    }
    return TRUE;
}

struct FocusFindCtx {
    uint32_t pid = 0;
    uint32_t parentPid = 0;
    std::string titleHintLower;
    HWND exactMatch = nullptr;
    HWND parentMatch = nullptr;
    HWND titleMatch = nullptr;
};

BOOL CALLBACK findTargetWindowProc(HWND hwnd, LPARAM lparam) {
    if (!IsWindowVisible(hwnd)) return TRUE;
    if (GetWindow(hwnd, GW_OWNER) != nullptr) return TRUE;
    DWORD pid = 0;
    GetWindowThreadProcessId(hwnd, &pid);
    auto* ctx = reinterpret_cast<FocusFindCtx*>(lparam);
    if (pid == ctx->pid && !ctx->exactMatch) {
        ctx->exactMatch = hwnd;
        return FALSE;
    }
    if (ctx->parentPid != 0 && pid == ctx->parentPid && !ctx->parentMatch) {
        ctx->parentMatch = hwnd;
    }
    if (!ctx->titleHintLower.empty() && !ctx->titleMatch) {
        int len = GetWindowTextLengthW(hwnd);
        if (len > 0 && len < 512) {
            std::wstring buf(static_cast<size_t>(len + 1), L'\0');
            int got = GetWindowTextW(hwnd, buf.data(), len + 1);
            if (got > 0) {
                buf.resize(static_cast<size_t>(got));
                auto titleLower = toLowerAscii(wideToUtf8Local(buf));
                if (titleLower.find(ctx->titleHintLower) != std::string::npos) {
                    ctx->titleMatch = hwnd;
                }
            }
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
    ctx.pid = pid;
    ctx.parentPid = parentPid;
    ctx.titleHintLower = toLowerAscii(windowTitleHint);
    EnumWindows(findTargetWindowProc, reinterpret_cast<LPARAM>(&ctx));

    HWND target = ctx.exactMatch ? ctx.exactMatch : (ctx.parentMatch ? ctx.parentMatch : ctx.titleMatch);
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
    if (auto overrideRoot = envUtf8("DOTISLE_AI_SESSION_ROOT"); !overrideRoot.empty()) {
        std::filesystem::path root(overrideRoot);
        p.claudeRoot = root / ".claude";
        p.codexRoot = root / ".codex";
        p.geminiRoot = root / ".gemini";
        return p;
    }
    std::string home = envUtf8("USERPROFILE");
    if (home.empty()) home = envUtf8("HOME");
    std::filesystem::path homePath(home);

    auto claudeEnv = envUtf8("CLAUDE_CONFIG_DIR");
    p.claudeRoot = !claudeEnv.empty() ? std::filesystem::path(claudeEnv) : (homePath.empty() ? std::filesystem::path{} : homePath / ".claude");

    auto codexEnv = envUtf8("CODEX_HOME");
    p.codexRoot = !codexEnv.empty() ? std::filesystem::path(codexEnv) : (homePath.empty() ? std::filesystem::path{} : homePath / ".codex");

    auto geminiEnv = envUtf8("GEMINI_HOME");
    p.geminiRoot = !geminiEnv.empty() ? std::filesystem::path(geminiEnv) : (homePath.empty() ? std::filesystem::path{} : homePath / ".gemini");

    return p;
}

void AiSessionTracker::setConfig(const Config& cfg) {
    config_ = cfg;
    config_.activeWindowSec = std::clamp<int64_t>(config_.activeWindowSec, 30, 3600);
    if (!config_.enabled) {
        sessions_.clear();
    }
}

void AiSessionTracker::setSearchPaths(SearchPaths paths) {
    paths_ = std::move(paths);
    customPaths_ = true;
}

void AiSessionTracker::setProcessProbe(ProcessProbe probe) {
    processProbe_ = std::move(probe);
}

void AiSessionTracker::setWindowFocusCallback(WindowFocusCallback cb) {
    focusCallback_ = std::move(cb);
}

void AiSessionTracker::setApprovalCallback(ApprovalCallback cb) {
    approvalCallback_ = std::move(cb);
}

bool AiSessionTracker::poll(int64_t nowSec) {
    if (nowSec <= 0) nowSec = currentUnixSec();

    std::vector<AiSession> nextSessions;
    if (!config_.enabled) {
        bool changed = !sessions_.empty();
        sessions_.clear();
        return changed;
    }

    const auto paths = customPaths_ ? paths_ : defaultSearchPaths(paths_.dataDir);
    const auto processes = processProbe_ ? processProbe_() : defaultProcessProbe();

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
        {AgentKind::Claude, config_.claude, paths.claudeRoot},
        {AgentKind::Codex, config_.codex, paths.codexRoot},
        {AgentKind::Gemini, config_.gemini, paths.geminiRoot},
    };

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
            // No live OS process for this agent -> strictly 0 sessions on island
            continue;
        }

        // Verification Step 2 (MANDATORY): Real fresh session file with strict timestamp + non-terminal status
        std::vector<std::filesystem::path> files;
        collectCandidateFiles(target.root, target.kind, files);

        std::set<std::string> seenIds;
        for (const auto& file : files) {
            auto parsed = parseSessionFile(file);
            if (!parsed) continue;
            if (parsed->terminal) continue;
            if (parsed->timestampSec < kMinValidEpochSec) continue;
            if (parsed->timestampSec > nowSec + kMaxFutureSkewSec) continue;
            if (nowSec - parsed->timestampSec > config_.activeWindowSec) continue;

            std::string sid = sanitizeSessionId(parsed->sessionId);
            if (sid.empty()) sid = sanitizeSessionId(file.stem().string());
            if (sid.empty()) continue;
            std::string fullId = agentIdString(target.kind) + "-" + sid;
            if (!seenIds.insert(fullId).second) continue;

            const auto& matchedProc = liveProcs.front();

            AiSession s;
            s.id = fullId;
            s.agent = target.kind;
            s.agentId = agentIdString(target.kind);
            s.displayName = agentDisplayName(target.kind);
            s.project = parsed->project;
            s.status = parsed->status;
            s.currentTool = parsed->currentTool;
            s.approvalId = parsed->approvalId;
            s.approvalPrompt = parsed->approvalPrompt;
            s.sessionFile = file;
            s.responseFile = parsed->responseFile;
            s.pid = matchedProc.pid;
            s.parentPid = matchedProc.parentPid;
            s.windowTitle = resolveWindowTitle(matchedProc);
            s.lastActivitySec = parsed->timestampSec;

            // If user already resolved this specific approvalId, avoid showing stale approval buttons
            if (s.status == SessionStatus::WaitingApproval) {
                for (const auto& [rsid, raid] : resolvedApprovals_) {
                    if (rsid == s.id && raid == s.approvalId) {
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

            nextSessions.push_back(std::move(s));
        }
    }

    // Sort: waiting_approval first, then newest activity
    std::sort(nextSessions.begin(), nextSessions.end(), [](const AiSession& a, const AiSession& b) {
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

    bool changed = (nextSessions != sessions_);
    sessions_ = std::move(nextSessions);
    return changed;
}

std::optional<AiSession> AiSessionTracker::findSession(std::string_view sessionId) const {
    for (const auto& s : sessions_) {
        if (s.id == sessionId) return s;
    }
    return std::nullopt;
}

ApprovalResult AiSessionTracker::respond(std::string_view sessionId,
                                         std::string_view action,
                                         std::string_view reply,
                                         int64_t nowSec) {
    ApprovalResult res;
    res.sessionId = std::string(sessionId);
    res.action = toLowerAscii(action);
    if (nowSec <= 0) nowSec = currentUnixSec();

    if (!config_.allowApproval) {
        res.message = "交互审批已关闭";
        return res;
    }
    if (res.action != "approve" && res.action != "reject" && res.action != "reply") {
        res.message = "不支持的审批操作";
        return res;
    }

    auto it = std::find_if(sessions_.begin(), sessions_.end(),
                           [&](const AiSession& s) { return s.id == sessionId; });
    if (it == sessions_.end()) {
        res.message = "会话不存在或已退出";
        return res;
    }

    const auto paths = customPaths_ ? paths_ : defaultSearchPaths(paths_.dataDir);
    std::filesystem::path targetFile = it->responseFile;
    if (targetFile.empty() && !paths.dataDir.empty()) {
        targetFile = paths.dataDir / "ai-sessions" / "responses" / (sanitizeSessionId(it->id) + ".json");
    }

    if (!targetFile.empty()) {
        std::ostringstream oss;
        oss << "{"
            << "\"sessionId\":\"" << jsonEscape(it->id) << "\","
            << "\"agent\":\"" << jsonEscape(it->agentId) << "\","
            << "\"approvalId\":\"" << jsonEscape(it->approvalId) << "\","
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

    if (approvalCallback_) {
        if (!approvalCallback_(*it, res.action, std::string(reply))) {
            res.message = "审批回调执行失败";
            return res;
        }
    }

    std::string fb = (res.action == "approve") ? "已批准" : ((res.action == "reject") ? "已拒绝" : "已回复");
    resolvedApprovals_.emplace_back(it->id, it->approvalId);
    std::erase_if(feedbackCache_, [&](const auto& item) { return std::get<0>(item) == it->id; });
    feedbackCache_.emplace_back(it->id, fb, nowSec);

    it->approvalResolved = true;
    it->status = SessionStatus::Running;
    it->statusText = statusString(it->status);
    it->lastFeedback = fb;
    it->lastFeedbackAtSec = nowSec;

    res.ok = true;
    res.message = fb;
    return res;
}

FocusResult AiSessionTracker::focusWindow(std::string_view sessionId) {
    FocusResult res;
    res.sessionId = std::string(sessionId);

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

    res.targetPid = it->pid;
    bool focused = focusCallback_
                       ? focusCallback_(it->pid, it->parentPid, it->windowTitle)
                       : defaultFocusWindow(it->pid, it->parentPid, it->windowTitle);
    res.ok = focused;
    res.message = focused ? "已切换到目标窗口" : "未找到可激活的关联窗口";
    return res;
}

} // namespace island::ai_session
