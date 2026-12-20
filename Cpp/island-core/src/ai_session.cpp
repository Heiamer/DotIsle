#include "ai_session.h"

#include <algorithm>
#include <atomic>
#include <cctype>
#include <charconv>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <ctime>
#include <fstream>
#include <set>
#include <sstream>
#include <variant>

namespace island::ai_session {

namespace {

constexpr size_t kMaxFileBytes = 512 * 1024;
constexpr size_t kMaxScanFilesPerSource = 32;
constexpr int kMaxJsonDepth = 32;
constexpr int64_t kCliActiveGraceSec = 300;
constexpr int64_t kCliFreshWindowSec = 6 * 3600;

std::string toLowerAscii(std::string_view s) {
    std::string out;
    out.reserve(s.size());
    for (unsigned char c : s) {
        out.push_back(static_cast<char>(std::tolower(c)));
    }
    return out;
}

std::string trimAscii(std::string_view s) {
    size_t start = 0;
    while (start < s.size() && std::isspace(static_cast<unsigned char>(s[start])))
        ++start;
    size_t end = s.size();
    while (end > start && std::isspace(static_cast<unsigned char>(s[end - 1])))
        --end;
    return std::string(s.substr(start, end - start));
}

std::string truncateUtf8(std::string_view text, size_t maxBytes) {
    if (text.size() <= maxBytes) return std::string(text);
    size_t cut = maxBytes;
    while (cut > 0 && (static_cast<unsigned char>(text[cut]) & 0xC0u) == 0x80u) {
        --cut;
    }
    return std::string(text.substr(0, cut));
}

std::string pathToUtf8(const std::filesystem::path& p) {
    auto u8 = p.u8string();
    return std::string(reinterpret_cast<const char*>(u8.data()), u8.size());
}

std::string basenameFromPath(std::string_view raw) {
    std::string s = trimAscii(raw);
    while (!s.empty() && (s.back() == '/' || s.back() == '\\'))
        s.pop_back();
    if (s.empty()) return {};
    size_t pos = s.find_last_of("/\\");
    return (pos == std::string::npos) ? s : s.substr(pos + 1);
}

// ---------- 轻量标准库 JSON 解析器（零 WinRT 依赖，跨平台可测） ----------

struct JVal;
using JArr = std::vector<JVal>;
using JObj = std::map<std::string, JVal, std::less<>>;

struct JVal {
    std::variant<std::nullptr_t, bool, double, std::string, JArr, JObj> data{nullptr};

    bool isNull() const noexcept { return std::holds_alternative<std::nullptr_t>(data); }
    bool isBool() const noexcept { return std::holds_alternative<bool>(data); }
    bool isNumber() const noexcept { return std::holds_alternative<double>(data); }
    bool isString() const noexcept { return std::holds_alternative<std::string>(data); }
    bool isArray() const noexcept { return std::holds_alternative<JArr>(data); }
    bool isObject() const noexcept { return std::holds_alternative<JObj>(data); }

    bool asBool() const noexcept { return isBool() ? std::get<bool>(data) : false; }
    double asNumber() const noexcept { return isNumber() ? std::get<double>(data) : 0.0; }
    const std::string& asString() const {
        static const std::string kEmpty;
        return isString() ? std::get<std::string>(data) : kEmpty;
    }
    const JArr& asArray() const {
        static const JArr kEmpty;
        return isArray() ? std::get<JArr>(data) : kEmpty;
    }
    const JObj& asObject() const {
        static const JObj kEmpty;
        return isObject() ? std::get<JObj>(data) : kEmpty;
    }

    const JVal* find(std::string_view key) const {
        if (!isObject()) return nullptr;
        const auto& obj = std::get<JObj>(data);
        auto it = obj.find(key);
        return it == obj.end() ? nullptr : &it->second;
    }
};

class JsonParser {
public:
    explicit JsonParser(std::string_view src) : src_(src) {}

    std::optional<JVal> parse() {
        skipWs();
        auto v = parseValue(0);
        if (!v) return std::nullopt;
        skipWs();
        return v;
    }

private:
    std::string_view src_;
    size_t pos_ = 0;

    void skipWs() {
        while (pos_ < src_.size()) {
            unsigned char c = static_cast<unsigned char>(src_[pos_]);
            if (c == ' ' || c == '\t' || c == '\r' || c == '\n') {
                ++pos_;
            } else {
                break;
            }
        }
    }

    bool consume(char expected) {
        if (pos_ < src_.size() && src_[pos_] == expected) {
            ++pos_;
            return true;
        }
        return false;
    }

    static void appendUtf8(std::string& out, uint32_t cp) {
        if (cp <= 0x7Fu) {
            out.push_back(static_cast<char>(cp));
        } else if (cp <= 0x7FFu) {
            out.push_back(static_cast<char>(0xC0u | (cp >> 6)));
            out.push_back(static_cast<char>(0x80u | (cp & 0x3Fu)));
        } else if (cp <= 0xFFFFu) {
            out.push_back(static_cast<char>(0xE0u | (cp >> 12)));
            out.push_back(static_cast<char>(0x80u | ((cp >> 6) & 0x3Fu)));
            out.push_back(static_cast<char>(0x80u | (cp & 0x3Fu)));
        } else if (cp <= 0x10FFFFu) {
            out.push_back(static_cast<char>(0xF0u | (cp >> 18)));
            out.push_back(static_cast<char>(0x80u | ((cp >> 12) & 0x3Fu)));
            out.push_back(static_cast<char>(0x80u | ((cp >> 6) & 0x3Fu)));
            out.push_back(static_cast<char>(0x80u | (cp & 0x3Fu)));
        }
    }

    std::optional<uint32_t> parseHex4() {
        if (pos_ + 4 > src_.size()) return std::nullopt;
        uint32_t val = 0;
        for (int i = 0; i < 4; ++i) {
            char c = src_[pos_++];
            val <<= 4;
            if (c >= '0' && c <= '9')
                val |= static_cast<uint32_t>(c - '0');
            else if (c >= 'a' && c <= 'f')
                val |= static_cast<uint32_t>(c - 'a' + 10);
            else if (c >= 'A' && c <= 'F')
                val |= static_cast<uint32_t>(c - 'A' + 10);
            else
                return std::nullopt;
        }
        return val;
    }

    std::optional<std::string> parseString() {
        if (!consume('"')) return std::nullopt;
        std::string out;
        while (pos_ < src_.size()) {
            char c = src_[pos_++];
            if (c == '"') return out;
            if (c == '\\') {
                if (pos_ >= src_.size()) return std::nullopt;
                char esc = src_[pos_++];
                switch (esc) {
                case '"':
                    out.push_back('"');
                    break;
                case '\\':
                    out.push_back('\\');
                    break;
                case '/':
                    out.push_back('/');
                    break;
                case 'b':
                    out.push_back('\b');
                    break;
                case 'f':
                    out.push_back('\f');
                    break;
                case 'n':
                    out.push_back('\n');
                    break;
                case 'r':
                    out.push_back('\r');
                    break;
                case 't':
                    out.push_back('\t');
                    break;
                case 'u': {
                    auto h1 = parseHex4();
                    if (!h1) return std::nullopt;
                    uint32_t cp = *h1;
                    if (cp >= 0xD800u && cp <= 0xDBFFu && pos_ + 2 <= src_.size() && src_[pos_] == '\\' &&
                        src_[pos_ + 1] == 'u') {
                        pos_ += 2;
                        auto h2 = parseHex4();
                        if (!h2) return std::nullopt;
                        if (*h2 >= 0xDC00u && *h2 <= 0xDFFFu) {
                            cp = 0x10000u + (((cp - 0xD800u) << 10) | (*h2 - 0xDC00u));
                        }
                    }
                    appendUtf8(out, cp);
                    break;
                }
                default:
                    out.push_back(esc);
                    break;
                }
            } else {
                out.push_back(c);
            }
        }
        return std::nullopt;
    }

    std::optional<JVal> parseNumber() {
        size_t start = pos_;
        if (pos_ < src_.size() && src_[pos_] == '-') ++pos_;
        if (pos_ >= src_.size() || !std::isdigit(static_cast<unsigned char>(src_[pos_]))) return std::nullopt;
        while (pos_ < src_.size() && std::isdigit(static_cast<unsigned char>(src_[pos_])))
            ++pos_;
        if (pos_ < src_.size() && src_[pos_] == '.') {
            ++pos_;
            while (pos_ < src_.size() && std::isdigit(static_cast<unsigned char>(src_[pos_])))
                ++pos_;
        }
        if (pos_ < src_.size() && (src_[pos_] == 'e' || src_[pos_] == 'E')) {
            ++pos_;
            if (pos_ < src_.size() && (src_[pos_] == '+' || src_[pos_] == '-')) ++pos_;
            while (pos_ < src_.size() && std::isdigit(static_cast<unsigned char>(src_[pos_])))
                ++pos_;
        }
        std::string token(src_.substr(start, pos_ - start));
        try {
            double v = std::stod(token);
            if (!std::isfinite(v)) return std::nullopt;
            JVal out;
            out.data = v;
            return out;
        } catch (...) {
            return std::nullopt;
        }
    }

    std::optional<JVal> parseValue(int depth) {
        if (depth > kMaxJsonDepth) return std::nullopt;
        skipWs();
        if (pos_ >= src_.size()) return std::nullopt;
        char c = src_[pos_];
        if (c == '"') {
            auto s = parseString();
            if (!s) return std::nullopt;
            JVal v;
            v.data = std::move(*s);
            return v;
        }
        if (c == '{') {
            ++pos_;
            JObj obj;
            skipWs();
            if (consume('}')) {
                JVal v;
                v.data = std::move(obj);
                return v;
            }
            while (pos_ < src_.size()) {
                skipWs();
                auto key = parseString();
                if (!key) return std::nullopt;
                skipWs();
                if (!consume(':')) return std::nullopt;
                auto val = parseValue(depth + 1);
                if (!val) return std::nullopt;
                obj.insert_or_assign(std::move(*key), std::move(*val));
                skipWs();
                if (consume('}')) {
                    JVal v;
                    v.data = std::move(obj);
                    return v;
                }
                if (!consume(',')) return std::nullopt;
            }
            return std::nullopt;
        }
        if (c == '[') {
            ++pos_;
            JArr arr;
            skipWs();
            if (consume(']')) {
                JVal v;
                v.data = std::move(arr);
                return v;
            }
            while (pos_ < src_.size()) {
                auto val = parseValue(depth + 1);
                if (!val) return std::nullopt;
                arr.push_back(std::move(*val));
                skipWs();
                if (consume(']')) {
                    JVal v;
                    v.data = std::move(arr);
                    return v;
                }
                if (!consume(',')) return std::nullopt;
            }
            return std::nullopt;
        }
        if (src_.substr(pos_, 4) == "true") {
            pos_ += 4;
            JVal v;
            v.data = true;
            return v;
        }
        if (src_.substr(pos_, 5) == "false") {
            pos_ += 5;
            JVal v;
            v.data = false;
            return v;
        }
        if (src_.substr(pos_, 4) == "null") {
            pos_ += 4;
            return JVal{};
        }
        return parseNumber();
    }
};

std::optional<JVal> parseJson(std::string_view text) {
    // Strip UTF-8 BOM if present
    if (text.size() >= 3 && static_cast<unsigned char>(text[0]) == 0xEFu &&
        static_cast<unsigned char>(text[1]) == 0xBBu && static_cast<unsigned char>(text[2]) == 0xBFu) {
        text.remove_prefix(3);
    }
    JsonParser p(text);
    return p.parse();
}

std::string getStr(const JVal& obj, std::initializer_list<std::string_view> keys, std::string_view fallback = {}) {
    for (auto k : keys) {
        if (const auto* v = obj.find(k); v && v->isString() && !v->asString().empty()) {
            return v->asString();
        }
    }
    return std::string(fallback);
}

std::optional<double> getNum(const JVal& obj, std::initializer_list<std::string_view> keys) {
    for (auto k : keys) {
        if (const auto* v = obj.find(k)) {
            if (v->isNumber()) return v->asNumber();
            if (v->isString() && !v->asString().empty()) {
                try {
                    double d = std::stod(v->asString());
                    if (std::isfinite(d)) return d;
                } catch (...) {}
            }
        }
    }
    return std::nullopt;
}

std::optional<int64_t> parseTimestampSec(const JVal* v) {
    if (!v) return std::nullopt;
    if (v->isNumber()) {
        double d = v->asNumber();
        if (!std::isfinite(d) || d <= 0.0) return std::nullopt;
        int64_t n = static_cast<int64_t>(d);
        return (n >= 100000000000LL) ? (n / 1000) : n;
    }
    if (v->isString()) {
        const auto& s = v->asString();
        if (s.size() >= 19 && s[4] == '-' && s[7] == '-' && (s[10] == 'T' || s[10] == ' ')) {
            int y = 0, mo = 0, d = 0, h = 0, mi = 0, sc = 0;
            if (std::sscanf(s.c_str(), "%d-%d-%d%*c%d:%d:%d", &y, &mo, &d, &h, &mi, &sc) == 6) {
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
                if (t > 0) return static_cast<int64_t>(t);
            }
        }
        try {
            int64_t n = std::stoll(s);
            if (n > 0) return (n >= 100000000000LL) ? (n / 1000) : n;
        } catch (...) {}
    }
    return std::nullopt;
}

std::optional<int64_t> getStamp(const JVal& obj, std::initializer_list<std::string_view> keys) {
    for (auto k : keys) {
        if (auto ts = parseTimestampSec(obj.find(k))) return ts;
    }
    return std::nullopt;
}

std::optional<Session> parseSessionObject(const JVal& obj, SessionOrigin origin, int64_t fallbackNowSec) {
    if (!obj.isObject()) return std::nullopt;
    Session s;
    s.origin = origin;
    s.id = trimAscii(getStr(obj, {"id", "sessionId", "session_id"}));
    if (s.id.empty()) return std::nullopt;

    s.source = trimAscii(getStr(obj, {"source", "tool", "agent", "client"}, "custom"));
    s.model = trimAscii(getStr(obj, {"model", "modelName", "model_name"}));
    s.provider = trimAscii(getStr(obj, {"provider"}));
    if (s.provider.empty()) {
        s.provider = inferProvider(s.source, s.model);
    } else {
        s.provider = toLowerAscii(s.provider);
    }
    s.workspace = trimAscii(getStr(obj, {"workspace", "project", "repo", "cwd"}));
    if (s.workspace.contains('/') || s.workspace.contains('\\')) {
        s.workspace = basenameFromPath(s.workspace);
    }
    s.title = truncateUtf8(trimAscii(getStr(obj, {"title", "task", "summary", "prompt"})), 160);
    s.stage = truncateUtf8(trimAscii(getStr(obj, {"stage", "phase", "step", "detail", "statusText"})), 160);
    if (s.title.empty()) {
        s.title = !s.workspace.empty() ? s.workspace : s.source;
    }

    auto stStr = getStr(obj, {"status", "state"}, "running");
    s.status = statusFromString(stStr);

    if (auto ts = getStamp(obj, {"startedAt", "started_at", "startTime"})) s.startedAt = *ts;
    if (auto ts = getStamp(obj, {"updatedAt", "updated_at", "timestamp", "ts"})) s.updatedAt = *ts;
    if (s.updatedAt <= 0) s.updatedAt = fallbackNowSec;
    if (s.startedAt <= 0) s.startedAt = s.updatedAt;

    if (auto el = getNum(obj, {"elapsedSec", "elapsed_sec", "elapsed", "durationSec", "duration_sec"})) {
        s.elapsedSec = std::max<int64_t>(0, static_cast<int64_t>(*el));
    } else if (s.updatedAt > s.startedAt) {
        s.elapsedSec = s.updatedAt - s.startedAt;
    }

    if (auto prog = getNum(obj, {"progress", "percent", "progressPct"})) {
        double p = *prog;
        if (p >= 0.0 && p <= 1.0 && obj.find("progressPct") == nullptr && obj.find("percent") == nullptr) {
            // 兼容 0.0..1.0 小数进度
            if (p > 0.0 && p < 1.0) p *= 100.0;
        }
        if (p >= 0.0) s.progress = std::clamp(p, 0.0, 100.0);
    }

    if (auto inTok = getNum(obj, {"inputTokens", "input_tokens", "promptTokens", "prompt_tokens"})) {
        s.inputTokens = static_cast<uint64_t>(std::max(0.0, *inTok));
    }
    if (auto outTok = getNum(obj, {"outputTokens", "output_tokens", "completionTokens", "completion_tokens"})) {
        s.outputTokens = static_cast<uint64_t>(std::max(0.0, *outTok));
    }
    if (const auto* tokens = obj.find("tokens"); tokens && tokens->isObject()) {
        if (auto inTok = getNum(*tokens, {"input", "inputTokens", "input_tokens", "prompt"})) {
            s.inputTokens = static_cast<uint64_t>(std::max(0.0, *inTok));
        }
        if (auto outTok = getNum(*tokens, {"output", "outputTokens", "output_tokens", "completion"})) {
            s.outputTokens = static_cast<uint64_t>(std::max(0.0, *outTok));
        }
    }

    if (auto pid = getNum(obj, {"pid", "processId", "process_id"})) {
        if (*pid > 0.0) s.approval.pid = static_cast<uint32_t>(*pid);
    }
    if (auto hwnd = getNum(obj, {"hwnd", "windowHandle", "window_handle"})) {
        if (*hwnd > 0.0) s.approval.hwnd = static_cast<uint64_t>(*hwnd);
    }
    s.approval.approvalId = getStr(obj, {"approvalId", "approval_id"});
    s.approval.prompt = truncateUtf8(getStr(obj, {"approvalPrompt", "approval_prompt"}), 200);
    s.approval.command = truncateUtf8(getStr(obj, {"approvalCommand", "approval_command"}), 200);
    s.approval.workingDir = getStr(obj, {"workingDir", "working_dir", "cwd"});
    if (const auto* appr = obj.find("approval"); appr && appr->isObject()) {
        if (auto pid = getNum(*appr, {"pid"})) s.approval.pid = static_cast<uint32_t>(std::max(0.0, *pid));
        if (auto hwnd = getNum(*appr, {"hwnd"})) s.approval.hwnd = static_cast<uint64_t>(std::max(0.0, *hwnd));
        if (auto id = getStr(*appr, {"id", "approvalId", "approval_id"}); !id.empty()) s.approval.approvalId = id;
        if (auto pr = getStr(*appr, {"prompt", "message", "question"}); !pr.empty())
            s.approval.prompt = truncateUtf8(pr, 200);
        if (auto cmd = getStr(*appr, {"command", "tool"}); !cmd.empty()) s.approval.command = truncateUtf8(cmd, 200);
        if (auto wd = getStr(*appr, {"workingDir", "cwd"}); !wd.empty()) s.approval.workingDir = wd;
    }

    if (const auto* ack = obj.find("acknowledged"); ack && ack->isBool()) s.acknowledged = ack->asBool();
    if (const auto* dis = obj.find("dismissed"); dis && dis->isBool()) s.dismissed = dis->asBool();
    return s;
}

std::optional<std::string> readTailBytes(const std::filesystem::path& path, size_t maxBytes = kMaxFileBytes) {
    std::ifstream f(path, std::ios::binary | std::ios::ate);
    if (!f) return std::nullopt;
    auto sz = f.tellg();
    if (sz <= 0) return std::nullopt;
    uint64_t total = static_cast<uint64_t>(sz);
    uint64_t start = (total > maxBytes) ? (total - maxBytes) : 0;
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

std::string escapeJsonString(std::string_view input) {
    std::string out;
    out.reserve(input.size() + 8);
    for (unsigned char c : input) {
        switch (c) {
        case '"':
            out += "\\\"";
            break;
        case '\\':
            out += "\\\\";
            break;
        case '\b':
            out += "\\b";
            break;
        case '\f':
            out += "\\f";
            break;
        case '\n':
            out += "\\n";
            break;
        case '\r':
            out += "\\r";
            break;
        case '\t':
            out += "\\t";
            break;
        default:
            if (c < 0x20u) {
                char buf[8]{};
                std::snprintf(buf, sizeof(buf), "\\u%04x", static_cast<unsigned>(c));
                out += buf;
            } else {
                out.push_back(static_cast<char>(c));
            }
            break;
        }
    }
    return out;
}

bool writeTextFileAtomically(const std::filesystem::path& targetPath, std::string_view content, std::string& outError) {
    static std::atomic<uint64_t> sTmpSeq{0};
    std::error_code ec;
    const auto parent = targetPath.parent_path();
    if (!parent.empty()) {
        std::filesystem::create_directories(parent, ec);
        if (ec) {
            outError = "无法创建决策目录: " + ec.message();
            return false;
        }
    }

    const uint64_t seq = sTmpSeq.fetch_add(1, std::memory_order_relaxed) + 1;
    std::filesystem::path tmpPath = targetPath;
    tmpPath += ".tmp." + std::to_string(seq);

    {
        std::ofstream ofs(tmpPath, std::ios::binary | std::ios::trunc);
        if (!ofs) {
            outError = "无法创建临时决策文件";
            return false;
        }
        ofs.write(content.data(), static_cast<std::streamsize>(content.size()));
        ofs.flush();
        if (!ofs.good()) {
            ofs.close();
            std::filesystem::remove(tmpPath, ec);
            outError = "写入临时决策文件失败";
            return false;
        }
    }

    std::filesystem::rename(tmpPath, targetPath, ec);
    if (ec) {
        std::error_code rmEc;
        std::filesystem::remove(targetPath, rmEc);
        ec.clear();
        std::filesystem::rename(tmpPath, targetPath, ec);
        if (ec) {
            std::filesystem::remove(tmpPath, rmEc);
            outError = "原子替换决策文件失败: " + ec.message();
            return false;
        }
    }
    return true;
}

bool containsCaseInsensitive(std::string_view haystack, std::string_view needle) {
    if (needle.empty() || haystack.size() < needle.size()) return false;
    std::string h = toLowerAscii(haystack);
    std::string n = toLowerAscii(needle);
    return h.contains(n);
}

bool isKnownTerminalOrIdeHost(std::string_view processName, std::string_view title) {
    const std::string p = toLowerAscii(processName);
    const std::string t = toLowerAscii(title);
    constexpr std::string_view kKnownHosts[] = {
        "windowsterminal", "wt",         "code",      "cursor", "windsurf", "powershell",  "pwsh",    "cmd",
        "conhost",         "wezterm",    "alacritty", "mintty", "idea64",   "pycharm64",   "clion64", "goland64",
        "rider64",         "webstorm64", "devenv",    "zed",    "trae",     "antigravity",
    };
    for (auto kw : kKnownHosts) {
        if (!p.empty() && p.contains(kw)) return true;
    }
    constexpr std::string_view kTitleHints[] = {
        "visual studio code",
        "cursor",
        "windsurf",
        "windows terminal",
        "powershell",
        "command prompt",
        "cmd.exe",
        "bash",
        "zsh",
        "claude",
        "codex",
        "gemini",
        "wezterm",
        "alacritty",
        "jetbrains",
    };
    for (auto kw : kTitleHints) {
        if (!t.empty() && t.contains(kw)) return true;
    }
    return false;
}

} // namespace

void MonitorConfig::clamp() {
    autoHideCompletedSeconds = std::clamp(autoHideCompletedSeconds, 0, 3600);
    if (watchPath.size() > 512) watchPath.resize(512);
}

std::string_view statusToString(SessionStatus status) noexcept {
    switch (status) {
    case SessionStatus::Running:
        return "running";
    case SessionStatus::AwaitingApproval:
        return "awaiting_approval";
    case SessionStatus::Completed:
        return "completed";
    case SessionStatus::Failed:
        return "failed";
    case SessionStatus::Idle:
        return "idle";
    }
    return "running";
}

SessionStatus statusFromString(std::string_view text) noexcept {
    std::string low = toLowerAscii(trimAscii(text));
    if (low == "awaiting_approval" || low == "awaiting-approval" || low == "approval" || low == "waiting" ||
        low == "waiting_approval" || low == "pending_approval" || low == "needs_approval") {
        return SessionStatus::AwaitingApproval;
    }
    if (low == "completed" || low == "done" || low == "finished" || low == "success" || low == "succeeded") {
        return SessionStatus::Completed;
    }
    if (low == "failed" || low == "error" || low == "errored" || low == "cancelled" || low == "canceled" ||
        low == "aborted") {
        return SessionStatus::Failed;
    }
    if (low == "idle" || low == "paused" || low == "standby") {
        return SessionStatus::Idle;
    }
    return SessionStatus::Running;
}

std::string_view statusLabelZh(SessionStatus status) noexcept {
    switch (status) {
    case SessionStatus::Running:
        return "运行中";
    case SessionStatus::AwaitingApproval:
        return "等待确认";
    case SessionStatus::Completed:
        return "已完成";
    case SessionStatus::Failed:
        return "失败";
    case SessionStatus::Idle:
        return "空闲";
    }
    return "运行中";
}

std::string_view originToString(SessionOrigin origin) noexcept {
    switch (origin) {
    case SessionOrigin::Ipc:
        return "ipc";
    case SessionOrigin::WatchFile:
        return "watch_file";
    case SessionOrigin::ClaudeCode:
        return "claude_code";
    case SessionOrigin::Codex:
        return "codex";
    case SessionOrigin::GeminiCli:
        return "gemini_cli";
    }
    return "ipc";
}

std::string_view windowFocusMatchToString(WindowFocusMatch match) noexcept {
    switch (match) {
    case WindowFocusMatch::None:
        return "none";
    case WindowFocusMatch::Hwnd:
        return "hwnd";
    case WindowFocusMatch::Pid:
        return "pid";
    case WindowFocusMatch::ParentPid:
        return "parent_pid";
    case WindowFocusMatch::Title:
        return "title";
    case WindowFocusMatch::ProcessName:
        return "process_name";
    }
    return "none";
}

std::string sanitizeApprovalId(std::string_view approvalId) {
    std::string out;
    out.reserve(std::min<size_t>(approvalId.size(), 96));
    for (unsigned char c : approvalId) {
        if (out.size() >= 96) break;
        if (std::isalnum(c) || c == '-' || c == '_') {
            out.push_back(static_cast<char>(c));
        } else if (c == '.' && !out.empty() && out.back() != '.') {
            out.push_back('.');
        } else {
            if (out.empty() || out.back() != '_') out.push_back('_');
        }
    }
    while (!out.empty() && (out.back() == '.' || out.back() == '_')) {
        out.pop_back();
    }
    while (!out.empty() && (out.front() == '.' || out.front() == '_')) {
        out.erase(out.begin());
    }
    if (out.empty()) return "approval";
    return out;
}

std::string formatApprovalDecisionJson(const ApprovalRecord& record) {
    std::string out;
    out.reserve(256);
    out += "{\"sessionId\":\"";
    out += escapeJsonString(record.sessionId);
    out += "\",\"approvalId\":\"";
    out += escapeJsonString(record.approvalId);
    out += "\",\"decision\":\"";
    out += escapeJsonString(record.decision);
    out += "\",\"reason\":\"";
    out += escapeJsonString(record.reason);
    out += "\",\"decidedAtMs\":";
    out += std::to_string(record.decidedAtMs);
    out += "}\n";
    return out;
}

bool canSessionFocusWindow(const Session& session) noexcept {
    return session.approval.hwnd != 0 || session.approval.pid != 0 || !session.approval.workingDir.empty() ||
           !session.workspace.empty() || !session.title.empty();
}

CascadingWindowFocusAdapter::CascadingWindowFocusAdapter(std::shared_ptr<IWindowSystemProbe> probe)
    : probe_(std::move(probe)) {}

WindowFocusResult CascadingWindowFocusAdapter::focusWindow(const WindowFocusRequest& request) {
    WindowFocusResult res{};
    if (!probe_) {
        res.error = "窗口探针未初始化";
        return res;
    }

    auto tryActivate = [&](const WindowCandidateInfo& cand,
                           WindowFocusMatch match) -> std::optional<WindowFocusResult> {
        std::string actErr;
        if (probe_->activateWindow(cand.hwnd, cand.minimized, actErr)) {
            WindowFocusResult ok{};
            ok.success = true;
            ok.matchedBy = match;
            ok.focusedHwnd = cand.hwnd;
            ok.focusedPid = cand.pid;
            ok.matchedTitle = cand.title;
            return ok;
        }
        if (!actErr.empty()) res.error = actErr;
        return std::nullopt;
    };

    // 1. 优先使用 ApprovalMeta.hwnd（校验存在且可见或最小化）
    if (request.hwnd != 0) {
        if (auto info = probe_->inspectHwnd(request.hwnd); info && (info->visible || info->minimized)) {
            if (auto ok = tryActivate(*info, WindowFocusMatch::Hwnd)) return *ok;
        }
    }

    const auto windows = probe_->enumerateTopLevelWindows();

    // 2. 按精确 pid 查找顶级可见/最小化窗口
    if (request.pid != 0) {
        for (const auto& w : windows) {
            if (w.pid == request.pid && (w.visible || w.minimized)) {
                if (auto ok = tryActivate(w, WindowFocusMatch::Pid)) return *ok;
            }
        }

        // 3. 向上回溯父进程链以覆盖 Windows Terminal / VS Code / Cursor / Windsurf / PowerShell / cmd 等宿主
        std::set<uint32_t> visited{request.pid};
        uint32_t curPid = request.pid;
        for (int depth = 0; depth < 8; ++depth) {
            const uint32_t parentPid = probe_->queryParentPid(curPid);
            if (parentPid == 0 || visited.contains(parentPid)) break;
            visited.insert(parentPid);
            curPid = parentPid;

            const WindowCandidateInfo* preferred = nullptr;
            const WindowCandidateInfo* fallback = nullptr;
            for (const auto& w : windows) {
                if (w.pid != parentPid || !(w.visible || w.minimized)) continue;
                if (isKnownTerminalOrIdeHost(w.processName, w.title)) {
                    preferred = &w;
                    break;
                }
                if (!fallback) fallback = &w;
            }
            if (preferred) {
                if (auto ok = tryActivate(*preferred, WindowFocusMatch::ParentPid)) return *ok;
            } else if (fallback) {
                if (auto ok = tryActivate(*fallback, WindowFocusMatch::ParentPid)) return *ok;
            }
        }
    }

    // 4. 按进程名精确匹配（如 IM 客户端 WeChat / QQ / QQNT / Discord / Telegram）
    if (!request.processNames.empty()) {
        auto normalizeProc = [](std::string_view name) {
            std::string low = toLowerAscii(trimAscii(name));
            if (low.size() > 4 && low.ends_with(".exe")) low.resize(low.size() - 4);
            return low;
        };
        std::vector<std::string> wantedProcs;
        wantedProcs.reserve(request.processNames.size());
        for (const auto& p : request.processNames) {
            if (auto norm = normalizeProc(p); !norm.empty()) wantedProcs.push_back(std::move(norm));
        }
        const std::string titleHint = trimAscii(request.title);
        const WindowCandidateInfo* titleAndProcMatch = nullptr;
        const WindowCandidateInfo* procMatch = nullptr;
        for (const auto& w : windows) {
            if (!(w.visible || w.minimized) || w.processName.empty()) continue;
            const std::string candProc = normalizeProc(w.processName);
            bool matchedProc = false;
            for (const auto& wp : wantedProcs) {
                if (candProc == wp) {
                    matchedProc = true;
                    break;
                }
            }
            if (!matchedProc) continue;
            if (!titleHint.empty() && !w.title.empty() && containsCaseInsensitive(w.title, titleHint)) {
                titleAndProcMatch = &w;
                break;
            }
            if (!procMatch) procMatch = &w;
        }
        if (titleAndProcMatch) {
            if (auto ok = tryActivate(*titleAndProcMatch, WindowFocusMatch::ProcessName)) return *ok;
        } else if (procMatch) {
            if (auto ok = tryActivate(*procMatch, WindowFocusMatch::ProcessName)) return *ok;
        }
    }

    // 5. 按 workingDir 目录名 / workspace / 会话 title 匹配常见 IDE / 终端窗口标题
    std::vector<std::string> needles;
    if (auto wdBase = basenameFromPath(request.workingDir); wdBase.size() >= 2) {
        needles.push_back(std::move(wdBase));
    }
    if (auto ws = trimAscii(request.workspace); ws.size() >= 2) {
        if (std::find(needles.begin(), needles.end(), ws) == needles.end()) needles.push_back(std::move(ws));
    }
    if (auto ttl = trimAscii(request.title); ttl.size() >= 3) {
        if (std::find(needles.begin(), needles.end(), ttl) == needles.end()) needles.push_back(std::move(ttl));
    }

    if (!needles.empty()) {
        const WindowCandidateInfo* hostMatch = nullptr;
        const WindowCandidateInfo* anyMatch = nullptr;
        for (const auto& needle : needles) {
            for (const auto& w : windows) {
                if (!(w.visible || w.minimized) || w.title.empty()) continue;
                if (!containsCaseInsensitive(w.title, needle)) continue;
                if (isKnownTerminalOrIdeHost(w.processName, w.title)) {
                    hostMatch = &w;
                    break;
                }
                if (!anyMatch) anyMatch = &w;
            }
            if (hostMatch) break;
        }
        if (hostMatch) {
            if (auto ok = tryActivate(*hostMatch, WindowFocusMatch::Title)) return *ok;
        } else if (anyMatch) {
            if (auto ok = tryActivate(*anyMatch, WindowFocusMatch::Title)) return *ok;
        }
    }

    if (res.error.empty()) {
        res.error = "未找到可激活的终端或 IDE 窗口（目标窗口可能已关闭）";
    }
    return res;
}

std::string inferProvider(std::string_view source, std::string_view model) {
    std::string s = toLowerAscii(source);
    std::string m = toLowerAscii(model);
    if (s.contains("claude") || m.contains("claude") || m.contains("sonnet") || m.contains("opus") ||
        m.contains("haiku")) {
        return "claude";
    }
    if (s.contains("codex") || s.contains("openai") || m.contains("codex") || m.contains("gpt-") ||
        m.starts_with("o1") || m.starts_with("o3") || m.starts_with("o4")) {
        return "codex";
    }
    if (s.contains("gemini") || s.contains("antigravity") || m.contains("gemini")) {
        return "antigravity";
    }
    if (s.contains("cursor")) return "cursor";
    if (s.contains("deepseek") || m.contains("deepseek")) return "deepseek";
    if (s.contains("openrouter")) return "openrouter";
    if (s.contains("kimi") || m.contains("kimi")) return "kimi-api";
    if (s.contains("glm") || m.contains("glm")) return "glm-cn";
    return s.empty() ? "custom" : s;
}

std::string formatDurationShort(int64_t seconds) {
    if (seconds < 0) seconds = 0;
    if (seconds < 60) return std::to_string(seconds) + "s";
    int64_t mins = seconds / 60;
    int64_t secs = seconds % 60;
    if (mins < 60) {
        if (secs == 0) return std::to_string(mins) + "m";
        return std::to_string(mins) + "m " + std::to_string(secs) + "s";
    }
    int64_t hours = mins / 60;
    mins %= 60;
    return std::to_string(hours) + "h " + std::to_string(mins) + "m";
}

std::string formatTokenCount(uint64_t inputTokens, uint64_t outputTokens) {
    uint64_t total = inputTokens + outputTokens;
    if (total == 0) return "0 tok";
    char buf[64]{};
    if (total >= 1000000ULL) {
        std::snprintf(buf, sizeof(buf), "%.1fM tok", static_cast<double>(total) / 1000000.0);
    } else if (total >= 1000ULL) {
        std::snprintf(buf, sizeof(buf), "%.1fk tok", static_cast<double>(total) / 1000.0);
    } else {
        std::snprintf(buf, sizeof(buf), "%llu tok", static_cast<unsigned long long>(total));
    }
    return buf;
}

int statusPriority(SessionStatus status, bool acknowledged) noexcept {
    switch (status) {
    case SessionStatus::AwaitingApproval:
        return 500;
    case SessionStatus::Running:
        return 400;
    case SessionStatus::Failed:
        return acknowledged ? 150 : 320;
    case SessionStatus::Completed:
        return acknowledged ? 100 : 260;
    case SessionStatus::Idle:
        return 50;
    }
    return 0;
}

std::vector<Session> parseGenericSessionJson(std::string_view jsonText, SessionOrigin origin, int64_t fallbackNowSec) {
    std::vector<Session> out;
    auto root = parseJson(jsonText);
    if (!root) return out;
    if (root->isArray()) {
        for (const auto& item : root->asArray()) {
            if (auto s = parseSessionObject(item, origin, fallbackNowSec)) {
                out.push_back(std::move(*s));
            }
        }
        return out;
    }
    if (root->isObject()) {
        if (const auto* arr = root->find("sessions"); arr && arr->isArray()) {
            for (const auto& item : arr->asArray()) {
                if (auto s = parseSessionObject(item, origin, fallbackNowSec)) {
                    out.push_back(std::move(*s));
                }
            }
            return out;
        }
        if (auto s = parseSessionObject(*root, origin, fallbackNowSec)) {
            out.push_back(std::move(*s));
        }
    }
    return out;
}

std::optional<Session> parseClaudeCodeSessionContent(std::string_view content, std::string_view fallbackId,
                                                     int64_t fallbackNowSec) {
    std::string trimmed = trimAscii(content);
    if (trimmed.empty()) return std::nullopt;

    // 优先尝试单 JSON 对象（Claude Code hooks / status JSON）
    if (trimmed.front() == '{' && !trimmed.contains('\n')) {
        auto parsed = parseGenericSessionJson(trimmed, SessionOrigin::ClaudeCode, fallbackNowSec);
        if (!parsed.empty()) {
            auto s = std::move(parsed.front());
            if (s.source == "custom" || s.source.empty()) s.source = "claude-code";
            if (s.provider.empty() || s.provider == "custom") s.provider = "claude";
            return s;
        }
    }

    // 解析 Claude Code JSONL transcript（每行一个事件）
    Session s;
    s.id = std::string(fallbackId);
    s.source = "claude-code";
    s.provider = "claude";
    s.origin = SessionOrigin::ClaudeCode;
    s.status = SessionStatus::Idle;
    bool sawAny = false;

    size_t pos = 0;
    while (pos < content.size()) {
        size_t nl = content.find('\n', pos);
        std::string_view line = (nl == std::string_view::npos) ? content.substr(pos) : content.substr(pos, nl - pos);
        pos = (nl == std::string_view::npos) ? content.size() : nl + 1;
        auto obj = parseJson(line);
        if (!obj || !obj->isObject()) continue;
        sawAny = true;

        if (auto sid = getStr(*obj, {"sessionId", "session_id"}); !sid.empty()) s.id = sid;
        if (auto cwd = getStr(*obj, {"cwd", "projectPath"}); !cwd.empty()) {
            s.approval.workingDir = cwd;
            s.workspace = basenameFromPath(cwd);
        }
        if (auto ts = getStamp(*obj, {"timestamp", "ts"})) {
            if (s.startedAt <= 0 || *ts < s.startedAt) s.startedAt = *ts;
            if (*ts > s.updatedAt) s.updatedAt = *ts;
        }
        auto type = toLowerAscii(getStr(*obj, {"type"}));
        if (const auto* msg = obj->find("message"); msg && msg->isObject()) {
            if (auto m = getStr(*msg, {"model"}); !m.empty()) s.model = m;
            if (const auto* usage = msg->find("usage"); usage && usage->isObject()) {
                if (auto inT = getNum(*usage, {"input_tokens", "inputTokens"}))
                    s.inputTokens += static_cast<uint64_t>(std::max(0.0, *inT));
                if (auto outT = getNum(*usage, {"output_tokens", "outputTokens"}))
                    s.outputTokens += static_cast<uint64_t>(std::max(0.0, *outT));
            }
            if (auto stopReason = toLowerAscii(getStr(*msg, {"stop_reason"})); !stopReason.empty()) {
                if (stopReason == "tool_use") {
                    s.status = SessionStatus::Running;
                    s.stage = "执行工具调用";
                } else if (stopReason == "end_turn") {
                    s.status = SessionStatus::Completed;
                    s.stage = "本轮回复已完成";
                }
            }
            if (type == "user" && s.title.empty()) {
                if (const auto* c = msg->find("content"); c && c->isString() && !c->asString().empty()) {
                    s.title = truncateUtf8(trimAscii(c->asString()), 120);
                }
            }
        }
        if (type == "permission_request" || type == "approval_request") {
            s.status = SessionStatus::AwaitingApproval;
            s.stage = getStr(*obj, {"tool_name", "tool", "message"}, "等待工具执行确认");
            s.approval.approvalId = getStr(*obj, {"approval_id", "request_id", "id"});
            s.approval.prompt = truncateUtf8(getStr(*obj, {"prompt", "message"}), 200);
        } else if (type == "error" || type == "failed") {
            s.status = SessionStatus::Failed;
            s.stage = truncateUtf8(getStr(*obj, {"error", "message"}, "执行失败"), 120);
        } else if (type == "result" || type == "done") {
            s.status = SessionStatus::Completed;
            s.stage = "任务已完成";
        } else if (type == "assistant" && s.status == SessionStatus::Idle) {
            s.status = SessionStatus::Running;
            if (s.stage.empty()) s.stage = "生成回复中";
        }
    }

    if (!sawAny || s.id.empty()) return std::nullopt;
    if (s.updatedAt <= 0) s.updatedAt = fallbackNowSec;
    if (s.startedAt <= 0) s.startedAt = s.updatedAt;
    if (s.updatedAt > s.startedAt) s.elapsedSec = s.updatedAt - s.startedAt;
    if (s.title.empty()) s.title = !s.workspace.empty() ? ("Claude · " + s.workspace) : "Claude Code 会话";
    if (s.status == SessionStatus::Running && fallbackNowSec > 0 && s.updatedAt > 0 &&
        (fallbackNowSec - s.updatedAt) > kCliActiveGraceSec) {
        s.status = SessionStatus::Idle;
    }
    return s;
}

std::optional<Session> parseCodexRolloutContent(std::string_view content, std::string_view fallbackId,
                                                int64_t fallbackNowSec) {
    Session s;
    s.id = std::string(fallbackId);
    s.source = "codex";
    s.provider = "codex";
    s.origin = SessionOrigin::Codex;
    s.status = SessionStatus::Running;
    bool sawAny = false;

    size_t pos = 0;
    while (pos < content.size()) {
        size_t nl = content.find('\n', pos);
        std::string_view line = (nl == std::string_view::npos) ? content.substr(pos) : content.substr(pos, nl - pos);
        pos = (nl == std::string_view::npos) ? content.size() : nl + 1;
        auto ev = parseJson(line);
        if (!ev || !ev->isObject()) continue;
        sawAny = true;

        if (auto ts = getStamp(*ev, {"timestamp", "ts"})) {
            if (s.startedAt <= 0 || *ts < s.startedAt) s.startedAt = *ts;
            if (*ts > s.updatedAt) s.updatedAt = *ts;
        }
        auto evType = toLowerAscii(getStr(*ev, {"type"}));
        const auto* payload = ev->find("payload");
        if (evType == "session_meta" && payload && payload->isObject()) {
            if (auto id = getStr(*payload, {"id", "session_id"}); !id.empty()) s.id = id;
            if (auto cwd = getStr(*payload, {"cwd"}); !cwd.empty()) {
                s.approval.workingDir = cwd;
                s.workspace = basenameFromPath(cwd);
            }
            if (auto m = getStr(*payload, {"model"}); !m.empty()) s.model = m;
        } else if (evType == "event_msg" && payload && payload->isObject()) {
            auto pType = toLowerAscii(getStr(*payload, {"type"}));
            if (pType == "token_count") {
                if (const auto* info = payload->find("info"); info && info->isObject()) {
                    if (const auto* total = info->find("total_token_usage"); total && total->isObject()) {
                        if (auto inT = getNum(*total, {"input_tokens"}))
                            s.inputTokens = static_cast<uint64_t>(std::max(0.0, *inT));
                        if (auto outT = getNum(*total, {"output_tokens"}))
                            s.outputTokens = static_cast<uint64_t>(std::max(0.0, *outT));
                    }
                }
            } else if (pType == "task_started" || pType == "turn_started") {
                s.status = SessionStatus::Running;
                if (auto t = getStr(*payload, {"title", "task", "prompt"}); !t.empty()) s.title = truncateUtf8(t, 120);
                s.stage = getStr(*payload, {"stage"}, "执行任务中");
            } else if (pType == "task_complete" || pType == "turn_complete") {
                s.status = SessionStatus::Completed;
                s.stage = "任务已完成";
            } else if (pType == "task_failed" || pType == "error") {
                s.status = SessionStatus::Failed;
                s.stage = truncateUtf8(getStr(*payload, {"message", "error"}, "任务失败"), 120);
            } else if (pType == "approval_request" || pType == "exec_approval_request") {
                s.status = SessionStatus::AwaitingApproval;
                s.approval.approvalId = getStr(*payload, {"call_id", "approval_id", "id"});
                s.approval.command = truncateUtf8(getStr(*payload, {"command", "cmd"}), 200);
                s.approval.prompt = truncateUtf8(getStr(*payload, {"reason", "prompt", "message"}), 200);
                s.stage = !s.approval.command.empty() ? ("待审批: " + s.approval.command) : "等待审批确认";
            } else if (pType == "user_message" && s.title.empty()) {
                if (auto msg = getStr(*payload, {"message", "text"}); !msg.empty()) s.title = truncateUtf8(msg, 120);
            }
        }
    }

    if (!sawAny || s.id.empty()) return std::nullopt;
    if (s.updatedAt <= 0) s.updatedAt = fallbackNowSec;
    if (s.startedAt <= 0) s.startedAt = s.updatedAt;
    if (s.updatedAt > s.startedAt) s.elapsedSec = s.updatedAt - s.startedAt;
    if (s.title.empty()) s.title = !s.workspace.empty() ? ("Codex · " + s.workspace) : "Codex 会话";
    if (s.status == SessionStatus::Running && fallbackNowSec > 0 && s.updatedAt > 0 &&
        (fallbackNowSec - s.updatedAt) > kCliActiveGraceSec) {
        s.status = SessionStatus::Idle;
    }
    return s;
}

std::optional<Session> parseGeminiSessionContent(std::string_view content, std::string_view fallbackId,
                                                 int64_t fallbackNowSec) {
    auto root = parseJson(content);
    if (!root || !root->isObject()) return std::nullopt;

    // 若为标准自定义状态格式直接复用
    if (root->find("status") || root->find("state")) {
        auto parsed = parseGenericSessionJson(content, SessionOrigin::GeminiCli, fallbackNowSec);
        if (!parsed.empty()) {
            auto s = std::move(parsed.front());
            if (s.source == "custom" || s.source.empty()) s.source = "gemini-cli";
            if (s.provider.empty() || s.provider == "custom") s.provider = "antigravity";
            return s;
        }
    }

    Session s;
    s.id = getStr(*root, {"sessionId", "session_id", "id"}, fallbackId);
    if (s.id.empty()) return std::nullopt;
    s.source = "gemini-cli";
    s.provider = "antigravity";
    s.origin = SessionOrigin::GeminiCli;
    s.model = getStr(*root, {"model", "modelName"});
    s.workspace = basenameFromPath(getStr(*root, {"workspace", "project", "cwd"}));
    if (auto ts = getStamp(*root, {"startTime", "startedAt", "createdAt"})) s.startedAt = *ts;
    if (auto ts = getStamp(*root, {"lastUpdated", "updatedAt"})) s.updatedAt = *ts;

    if (const auto* msgs = root->find("messages"); msgs && msgs->isArray()) {
        for (const auto& m : msgs->asArray()) {
            if (!m.isObject()) continue;
            auto mType = toLowerAscii(getStr(m, {"type", "role"}));
            if (s.title.empty() && mType == "user") {
                if (auto c = getStr(m, {"content", "text"}); !c.empty()) s.title = truncateUtf8(trimAscii(c), 120);
            }
            if (auto mm = getStr(m, {"model"}); !mm.empty()) s.model = mm;
            if (const auto* tok = m.find("tokens"); tok && tok->isObject()) {
                if (auto inT = getNum(*tok, {"input", "prompt"}))
                    s.inputTokens += static_cast<uint64_t>(std::max(0.0, *inT));
                if (auto outT = getNum(*tok, {"output", "candidates"}))
                    s.outputTokens += static_cast<uint64_t>(std::max(0.0, *outT));
            }
            if (auto ts = getStamp(m, {"timestamp", "ts"})) {
                if (*ts > s.updatedAt) s.updatedAt = *ts;
            }
        }
        s.status = (!msgs->asArray().empty()) ? SessionStatus::Completed : SessionStatus::Idle;
        s.stage = "最近会话记录";
    } else {
        s.status = SessionStatus::Idle;
    }

    if (s.updatedAt <= 0) s.updatedAt = fallbackNowSec;
    if (s.startedAt <= 0) s.startedAt = s.updatedAt;
    if (s.updatedAt > s.startedAt) s.elapsedSec = s.updatedAt - s.startedAt;
    if (s.title.empty()) s.title = !s.workspace.empty() ? ("Gemini · " + s.workspace) : "Gemini CLI 会话";
    return s;
}

// ---------- SessionTracker ----------

void SessionTracker::setConfig(const MonitorConfig& cfg) {
    config_ = cfg;
    config_.clamp();
    ++revision_;
}

void SessionTracker::setCallbacks(SessionCallbacks callbacks) {
    callbacks_ = std::move(callbacks);
}

void SessionTracker::setDecisionDirectory(std::filesystem::path dir) {
    decisionDir_ = std::move(dir);
}

void SessionTracker::setWindowFocusAdapter(std::shared_ptr<IWindowFocusAdapter> adapter) {
    windowFocusAdapter_ = std::move(adapter);
}

bool SessionTracker::shouldNotify(SessionStatus status) const noexcept {
    if (!config_.enabled) return false;
    switch (status) {
    case SessionStatus::AwaitingApproval:
        return config_.notifyAwaitingApproval;
    case SessionStatus::Completed:
        return config_.notifyCompleted;
    case SessionStatus::Failed:
        return config_.notifyFailed;
    default:
        return false;
    }
}

bool SessionTracker::upsert(Session session, int64_t nowSec) {
    if (session.id.empty()) return false;
    if (session.source.empty()) session.source = "custom";
    if (session.provider.empty()) session.provider = inferProvider(session.source, session.model);
    if (session.updatedAt <= 0) session.updatedAt = nowSec;
    if (session.startedAt <= 0) session.startedAt = session.updatedAt;
    if (session.elapsedSec <= 0 && session.updatedAt > session.startedAt) {
        session.elapsedSec = session.updatedAt - session.startedAt;
    }
    if (session.progress >= 0.0) session.progress = std::clamp(session.progress, 0.0, 100.0);

    auto it = sessions_.find(session.id);
    if (it == sessions_.end()) {
        if (session.status == SessionStatus::Completed || session.status == SessionStatus::Failed) {
            session.completedAt = (session.updatedAt > 0) ? session.updatedAt : nowSec;
        }
        bool fire = shouldNotify(session.status) && !session.acknowledged && !session.dismissed;
        StatusTransitionEvent ev{};
        if (fire) {
            ev.sessionId = session.id;
            ev.source = session.source;
            ev.title = session.title;
            ev.stage = session.stage;
            ev.previousStatus = SessionStatus::Idle;
            ev.currentStatus = session.status;
            ev.timestamp = nowSec;
            ev.approval = session.approval;
        }
        sessions_.emplace(session.id, std::move(session));
        ++revision_;
        if (fire) {
            pendingTransitions_.push_back(ev);
            if (callbacks_.onTransition) callbacks_.onTransition(ev);
        }
        return true;
    }

    Session& cur = it->second;
    const SessionStatus prevStatus = cur.status;
    const bool prevDismissed = cur.dismissed;
    const bool prevAck = cur.acknowledged;

    // 保留起始时间，避免多次增量上报丢失耗时起点
    if (cur.startedAt > 0 && (session.startedAt <= 0 || session.startedAt > cur.startedAt)) {
        session.startedAt = cur.startedAt;
    }
    if (session.elapsedSec <= 0 && session.updatedAt > session.startedAt) {
        session.elapsedSec = session.updatedAt - session.startedAt;
    }

    // 状态变化处理
    const bool statusChanged = (prevStatus != session.status);
    if (statusChanged) {
        session.acknowledged = false;
        if (session.status == SessionStatus::Running || session.status == SessionStatus::AwaitingApproval) {
            session.dismissed = false;
            session.completedAt = 0;
        } else if (session.status == SessionStatus::Completed || session.status == SessionStatus::Failed) {
            session.completedAt = nowSec;
            session.dismissed = false;
        }
    } else {
        session.acknowledged = prevAck || session.acknowledged;
        session.dismissed = prevDismissed || session.dismissed;
        session.completedAt = cur.completedAt;
    }

    if (cur == session) return false;

    cur = std::move(session);
    ++revision_;

    if (statusChanged && shouldNotify(cur.status) && !cur.dismissed) {
        StatusTransitionEvent ev{};
        ev.sessionId = cur.id;
        ev.source = cur.source;
        ev.title = cur.title;
        ev.stage = cur.stage;
        ev.previousStatus = prevStatus;
        ev.currentStatus = cur.status;
        ev.timestamp = nowSec;
        ev.approval = cur.approval;
        pendingTransitions_.push_back(ev);
        if (callbacks_.onTransition) callbacks_.onTransition(ev);
    }
    return true;
}

bool SessionTracker::remove(std::string_view sessionId) {
    auto it = sessions_.find(sessionId);
    if (it == sessions_.end()) return false;
    sessions_.erase(it);
    ++revision_;
    return true;
}

bool SessionTracker::acknowledge(std::string_view sessionId) {
    auto it = sessions_.find(sessionId);
    if (it == sessions_.end() || it->second.acknowledged) return false;
    it->second.acknowledged = true;
    ++revision_;
    return true;
}

bool SessionTracker::acknowledgeAll() {
    bool changed = false;
    for (auto& [id, s] : sessions_) {
        if (!s.acknowledged) {
            s.acknowledged = true;
            changed = true;
        }
    }
    if (changed) ++revision_;
    return changed;
}

bool SessionTracker::dismiss(std::string_view sessionId) {
    auto it = sessions_.find(sessionId);
    if (it == sessions_.end() || it->second.dismissed) return false;
    it->second.dismissed = true;
    it->second.acknowledged = true;
    ++revision_;
    return true;
}

bool SessionTracker::pruneExpired(int64_t nowSec) {
    if (config_.autoHideCompletedSeconds <= 0) return false;
    bool changed = false;
    for (auto it = sessions_.begin(); it != sessions_.end();) {
        const auto& s = it->second;
        if ((s.status == SessionStatus::Completed || s.status == SessionStatus::Failed) && s.completedAt > 0 &&
            (nowSec - s.completedAt) >= config_.autoHideCompletedSeconds) {
            it = sessions_.erase(it);
            changed = true;
        } else {
            ++it;
        }
    }
    if (changed) ++revision_;
    return changed;
}

void SessionTracker::syncOriginFileSessions(const std::string& originKey, std::vector<Session> parsed, int64_t nowSec,
                                            bool& changed) {
    std::vector<std::string> newIds;
    newIds.reserve(parsed.size());
    for (auto& s : parsed) {
        s.originKey = originKey;
        newIds.push_back(s.id);
        if (upsert(std::move(s), nowSec)) changed = true;
    }

    auto prevIt = fileSessionIds_.find(originKey);
    if (prevIt != fileSessionIds_.end()) {
        for (const auto& oldId : prevIt->second) {
            if (std::find(newIds.begin(), newIds.end(), oldId) == newIds.end()) {
                auto sit = sessions_.find(oldId);
                if (sit != sessions_.end() && sit->second.originKey == originKey) {
                    sessions_.erase(sit);
                    changed = true;
                    ++revision_;
                }
            }
        }
    }
    fileSessionIds_[originKey] = std::move(newIds);
}

ScanBatch collectScanBatch(const MonitorConfig& cfg, const ScanPaths& paths, int64_t nowSec,
                           std::map<std::string, FileStamp, std::less<>>& fileStamps) {
    ScanBatch batch;
    batch.scannedAtSec = nowSec;
    if (!cfg.enabled) return batch;
    batch.valid = true;
    std::error_code ec;

    auto processFile = [&](const std::filesystem::path& filePath, const std::string& key,
                           const std::function<std::vector<Session>(std::string_view)>& parser) {
        batch.seenKeys.insert(key);
        auto wt = std::filesystem::last_write_time(filePath, ec);
        if (ec) return;
        auto sz = std::filesystem::file_size(filePath, ec);
        if (ec || sz == 0) return;
        FileStamp stamp{wt, sz};
        auto it = fileStamps.find(key);
        if (it != fileStamps.end() && it->second == stamp) return;

        auto content = readTailBytes(filePath);
        if (!content) return;
        fileStamps[key] = stamp;
        batch.updatedOrigins[key] = parser(*content);
    };

    // 1. 本地状态目录 JSON 监听（Data/ai-sessions/*.json）
    if (cfg.watchDirectoryEnabled && !paths.watchDir.empty() && std::filesystem::is_directory(paths.watchDir, ec)) {
        std::vector<std::pair<std::filesystem::file_time_type, std::filesystem::path>> files;
        for (const auto& entry : std::filesystem::directory_iterator(paths.watchDir, ec)) {
            if (!entry.is_regular_file(ec)) continue;
            auto ext = toLowerAscii(pathToUtf8(entry.path().extension()));
            if (ext != ".json") continue;
            auto wt = entry.last_write_time(ec);
            if (!ec) files.emplace_back(wt, entry.path());
        }
        std::sort(files.begin(), files.end(), [](const auto& a, const auto& b) { return a.first > b.first; });
        for (size_t i = 0; i < files.size() && i < kMaxScanFilesPerSource; ++i) {
            std::string key = "watch:" + pathToUtf8(files[i].second);
            processFile(files[i].second, key, [nowSec](std::string_view text) {
                return parseGenericSessionJson(text, SessionOrigin::WatchFile, nowSec);
            });
        }
    }

    // 2. Claude Code 适配器
    if (cfg.claudeCode && !paths.claudeDir.empty() && std::filesystem::is_directory(paths.claudeDir, ec)) {
        std::vector<std::pair<std::filesystem::file_time_type, std::filesystem::path>> files;
        auto collectDir = [&](const std::filesystem::path& dir) {
            if (!std::filesystem::is_directory(dir, ec)) return;
            for (const auto& entry : std::filesystem::recursive_directory_iterator(
                     dir, std::filesystem::directory_options::skip_permission_denied, ec)) {
                if (!entry.is_regular_file(ec)) continue;
                auto ext = toLowerAscii(pathToUtf8(entry.path().extension()));
                if (ext != ".jsonl" && ext != ".json") continue;
                auto wt = entry.last_write_time(ec);
                if (!ec) files.emplace_back(wt, entry.path());
                if (files.size() >= 128) break;
            }
        };
        collectDir(paths.claudeDir / "projects");
        collectDir(paths.claudeDir / "sessions");
        std::sort(files.begin(), files.end(), [](const auto& a, const auto& b) { return a.first > b.first; });
        for (size_t i = 0; i < files.size() && i < 8; ++i) {
            std::string key = "claude:" + pathToUtf8(files[i].second);
            std::string stem = pathToUtf8(files[i].second.stem());
            processFile(files[i].second, key, [stem, nowSec](std::string_view text) {
                std::vector<Session> res;
                if (auto s = parseClaudeCodeSessionContent(text, "claude-" + stem, nowSec)) {
                    if (nowSec <= 0 || s->updatedAt <= 0 || (nowSec - s->updatedAt) <= kCliFreshWindowSec) {
                        res.push_back(std::move(*s));
                    }
                }
                return res;
            });
        }
    }

    // 3. Codex 适配器（~/.codex/sessions/YYYY/MM/DD/rollout-*.jsonl）
    if (cfg.codex && !paths.codexDir.empty() && std::filesystem::is_directory(paths.codexDir, ec)) {
        std::vector<std::pair<std::filesystem::file_time_type, std::filesystem::path>> files;
        auto sessDir = paths.codexDir / "sessions";
        if (std::filesystem::is_directory(sessDir, ec)) {
            for (const auto& entry : std::filesystem::recursive_directory_iterator(
                     sessDir, std::filesystem::directory_options::skip_permission_denied, ec)) {
                if (!entry.is_regular_file(ec)) continue;
                auto fn = pathToUtf8(entry.path().filename());
                if (fn.starts_with("rollout-") && fn.ends_with(".jsonl")) {
                    auto wt = entry.last_write_time(ec);
                    if (!ec) files.emplace_back(wt, entry.path());
                    if (files.size() >= 128) break;
                }
            }
        }
        std::sort(files.begin(), files.end(), [](const auto& a, const auto& b) { return a.first > b.first; });
        for (size_t i = 0; i < files.size() && i < 8; ++i) {
            std::string key = "codex:" + pathToUtf8(files[i].second);
            std::string stem = pathToUtf8(files[i].second.stem());
            processFile(files[i].second, key, [stem, nowSec](std::string_view text) {
                std::vector<Session> res;
                if (auto s = parseCodexRolloutContent(text, "codex-" + stem, nowSec)) {
                    if (nowSec <= 0 || s->updatedAt <= 0 || (nowSec - s->updatedAt) <= kCliFreshWindowSec) {
                        res.push_back(std::move(*s));
                    }
                }
                return res;
            });
        }
    }

    // 4. Gemini CLI 适配器（~/.gemini/tmp/*/chats/session-*.json 或 ~/.gemini/sessions/*.json）
    if (cfg.geminiCli && !paths.geminiDir.empty() && std::filesystem::is_directory(paths.geminiDir, ec)) {
        std::vector<std::pair<std::filesystem::file_time_type, std::filesystem::path>> files;
        auto collectGemini = [&](const std::filesystem::path& dir) {
            if (!std::filesystem::is_directory(dir, ec)) return;
            for (const auto& entry : std::filesystem::recursive_directory_iterator(
                     dir, std::filesystem::directory_options::skip_permission_denied, ec)) {
                if (!entry.is_regular_file(ec)) continue;
                auto fn = pathToUtf8(entry.path().filename());
                if (fn.ends_with(".json") && (fn.starts_with("session-") || dir.filename() == "sessions")) {
                    auto wt = entry.last_write_time(ec);
                    if (!ec) files.emplace_back(wt, entry.path());
                    if (files.size() >= 64) break;
                }
            }
        };
        collectGemini(paths.geminiDir / "tmp");
        collectGemini(paths.geminiDir / "sessions");
        std::sort(files.begin(), files.end(), [](const auto& a, const auto& b) { return a.first > b.first; });
        for (size_t i = 0; i < files.size() && i < 8; ++i) {
            std::string key = "gemini:" + pathToUtf8(files[i].second);
            std::string stem = pathToUtf8(files[i].second.stem());
            processFile(files[i].second, key, [stem, nowSec](std::string_view text) {
                std::vector<Session> res;
                if (auto s = parseGeminiSessionContent(text, "gemini-" + stem, nowSec)) {
                    if (nowSec <= 0 || s->updatedAt <= 0 || (nowSec - s->updatedAt) <= kCliFreshWindowSec) {
                        res.push_back(std::move(*s));
                    }
                }
                return res;
            });
        }
    }

    // 清理缓存中不再存在的文件时间戳
    for (auto it = fileStamps.begin(); it != fileStamps.end();) {
        if (!batch.seenKeys.contains(it->first)) {
            it = fileStamps.erase(it);
        } else {
            ++it;
        }
    }
    return batch;
}

bool SessionTracker::applyScanBatch(ScanBatch batch) {
    if (!config_.enabled || !batch.valid) return false;
    bool changed = false;

    for (auto& [originKey, parsed] : batch.updatedOrigins) {
        syncOriginFileSessions(originKey, std::move(parsed), batch.scannedAtSec, changed);
    }

    // 回收已删除文件对应的会话
    for (auto it = fileSessionIds_.begin(); it != fileSessionIds_.end();) {
        if (!batch.seenKeys.contains(it->first)) {
            for (const auto& sid : it->second) {
                auto sit = sessions_.find(sid);
                if (sit != sessions_.end() && sit->second.originKey == it->first) {
                    sessions_.erase(sit);
                    changed = true;
                    ++revision_;
                }
            }
            it = fileSessionIds_.erase(it);
        } else {
            ++it;
        }
    }

    if (pruneExpired(batch.scannedAtSec)) changed = true;
    return changed;
}

bool SessionTracker::scanSources(const ScanPaths& paths, int64_t nowSec) {
    if (!config_.enabled) return false;
    auto batch = collectScanBatch(config_, paths, nowSec, fileStamps_);
    return applyScanBatch(std::move(batch));
}

SessionScanWorker::~SessionScanWorker() {
    stop();
}

void SessionScanWorker::start(MonitorConfig initialConfig, ScanPaths initialPaths, ReadyCallback onBatchReady,
                              uint32_t intervalMs, ScanHook customScanner) {
    stop();
    {
        std::scoped_lock lock(controlLock_);
        stopFlag_ = false;
        refreshRequested_ = initialConfig.enabled;
        configDirty_ = false;
        config_ = std::move(initialConfig);
        paths_ = std::move(initialPaths);
    }
    {
        std::scoped_lock lock(mailboxLock_);
        pendingBatch_.reset();
    }
    thread_ = std::jthread(
        [this, intervalMs, onBatchReady = std::move(onBatchReady), customScanner = std::move(customScanner)]() mutable {
            run(intervalMs, std::move(onBatchReady), std::move(customScanner));
        });
}

void SessionScanWorker::stop() {
    {
        std::scoped_lock lock(controlLock_);
        stopFlag_ = true;
    }
    cv_.notify_all();
    if (thread_.joinable()) {
        thread_.request_stop();
        thread_.join();
    }
}

void SessionScanWorker::updateConfig(MonitorConfig nextConfig, ScanPaths nextPaths) {
    bool wake = false;
    {
        std::scoped_lock lock(controlLock_);
        const bool pathsChanged = paths_.watchDir != nextPaths.watchDir || paths_.claudeDir != nextPaths.claudeDir ||
                                  paths_.codexDir != nextPaths.codexDir || paths_.geminiDir != nextPaths.geminiDir;
        const bool cfgChanged = config_ != nextConfig;
        if (cfgChanged || pathsChanged) {
            config_ = std::move(nextConfig);
            paths_ = std::move(nextPaths);
            configDirty_ = true;
            if (config_.enabled) refreshRequested_ = true;
            wake = true;
        }
    }
    if (wake) cv_.notify_one();
}

void SessionScanWorker::requestRefresh() {
    {
        std::scoped_lock lock(controlLock_);
        refreshRequested_ = true;
    }
    cv_.notify_one();
}

std::optional<ScanBatch> SessionScanWorker::takePendingBatch() {
    std::scoped_lock lock(mailboxLock_);
    if (!pendingBatch_.has_value()) return std::nullopt;
    auto out = std::move(pendingBatch_);
    pendingBatch_.reset();
    return out;
}

void SessionScanWorker::run(uint32_t intervalMs, ReadyCallback onBatchReady, ScanHook customScanner) {
    std::map<std::string, FileStamp, std::less<>> workerStamps;
    const auto cadence = std::chrono::milliseconds(std::max<uint32_t>(intervalMs, 10u));

    while (true) {
        MonitorConfig cfgSnapshot;
        ScanPaths pathsSnapshot;
        bool resetCache = false;
        {
            std::unique_lock lock(controlLock_);
            if (stopFlag_) break;
            if (!config_.enabled) {
                cv_.wait(lock, [&] { return stopFlag_ || config_.enabled; });
                if (stopFlag_) break;
            } else if (!refreshRequested_) {
                cv_.wait_for(lock, cadence, [&] { return stopFlag_ || refreshRequested_ || !config_.enabled; });
                if (stopFlag_) break;
                if (!config_.enabled) continue;
            }
            refreshRequested_ = false;
            resetCache = configDirty_;
            configDirty_ = false;
            cfgSnapshot = config_;
            pathsSnapshot = paths_;
        }

        if (resetCache) workerStamps.clear();
        if (!cfgSnapshot.enabled) continue;

        const int64_t nowUnixSec =
            std::chrono::duration_cast<std::chrono::seconds>(std::chrono::system_clock::now().time_since_epoch())
                .count();
        ScanBatch batch = customScanner ? customScanner(cfgSnapshot, pathsSnapshot, nowUnixSec, workerStamps)
                                        : collectScanBatch(cfgSnapshot, pathsSnapshot, nowUnixSec, workerStamps);
        if (!batch.valid) continue;

        {
            std::scoped_lock lock(mailboxLock_);
            if (pendingBatch_.has_value()) {
                for (auto& [k, v] : batch.updatedOrigins) {
                    pendingBatch_->updatedOrigins[k] = std::move(v);
                }
                for (auto it = pendingBatch_->updatedOrigins.begin(); it != pendingBatch_->updatedOrigins.end();) {
                    if (!batch.seenKeys.contains(it->first)) {
                        it = pendingBatch_->updatedOrigins.erase(it);
                    } else {
                        ++it;
                    }
                }
                pendingBatch_->seenKeys = std::move(batch.seenKeys);
                pendingBatch_->scannedAtSec = batch.scannedAtSec;
                pendingBatch_->valid = true;
            } else {
                pendingBatch_ = std::move(batch);
            }
        }
        if (onBatchReady) onBatchReady();
    }
}

std::vector<StatusTransitionEvent> SessionTracker::drainTransitions() {
    std::vector<StatusTransitionEvent> out;
    out.swap(pendingTransitions_);
    return out;
}

ApprovalDecisionResult SessionTracker::submitApprovalDecisionDetailed(std::string_view sessionId,
                                                                      std::string_view approvalId, bool approved,
                                                                      std::string_view reason, int64_t nowMs) {
    ApprovalDecisionResult res{};
    auto it = sessions_.find(sessionId);
    if (it == sessions_.end()) {
        res.error = "未找到指定 AI 会话";
        return res;
    }

    Session& sess = it->second;
    if (sess.status != SessionStatus::AwaitingApproval) {
        res.error = "当前会话不处于等待审批状态，可能已处理或已过期";
        return res;
    }

    const std::string reqApprovalId = trimAscii(approvalId);
    const std::string curApprovalId = trimAscii(sess.approval.approvalId);
    if (!reqApprovalId.empty() && !curApprovalId.empty() && reqApprovalId != curApprovalId) {
        res.error = "审批 ID 不匹配或已过期";
        return res;
    }

    const std::string effectiveApprovalId =
        !reqApprovalId.empty() ? reqApprovalId : (!curApprovalId.empty() ? curApprovalId : sess.id);
    const bool hasExplicitApprovalId = !reqApprovalId.empty() || !curApprovalId.empty();
    if (hasExplicitApprovalId && consumedApprovalIds_.contains(effectiveApprovalId)) {
        res.error = "该审批请求已处理，请勿重复提交";
        return res;
    }

    const int64_t decidedMs =
        (nowMs > 0)
            ? nowMs
            : std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::system_clock::now().time_since_epoch())
                  .count();
    const int64_t decidedSec = decidedMs / 1000;
    const std::string cleanReason = truncateUtf8(trimAscii(reason), 240);

    ApprovalRecord rec{};
    rec.sessionId = sess.id;
    rec.approvalId = effectiveApprovalId;
    rec.decision = approved ? "approve" : "reject";
    rec.reason = cleanReason;
    rec.decidedAtMs = decidedMs;

    bool persisted = false;
    if (!decisionDir_.empty()) {
        const std::filesystem::path outPath = decisionDir_ / (sanitizeApprovalId(effectiveApprovalId) + ".json");
        std::string writeErr;
        if (!writeTextFileAtomically(outPath, formatApprovalDecisionJson(rec), writeErr)) {
            res.error = writeErr.empty() ? "写入审批决策文件失败" : writeErr;
            return res;
        }
        rec.decisionFilePath = pathToUtf8(outPath);
        persisted = true;
    }

    if (callbacks_.onApprovalDecision) {
        const bool cbOk = callbacks_.onApprovalDecision(sess.id, effectiveApprovalId, approved, cleanReason);
        if (!cbOk && !persisted) {
            res.error = "审批决策回调拒绝了本次提交";
            return res;
        }
    }

    // 即时更新会话内存状态并清除待审批元数据（保留 pid / hwnd / workingDir 以支持继续回跳窗口）
    sess.status = approved ? SessionStatus::Running : SessionStatus::Failed;
    if (approved) {
        sess.stage = cleanReason.empty() ? "已批准继续执行" : ("已批准 · " + cleanReason);
        sess.completedAt = 0;
    } else {
        sess.stage = cleanReason.empty() ? "已拒绝审批" : ("已拒绝 · " + cleanReason);
        sess.completedAt = decidedSec;
    }
    sess.acknowledged = true;
    if (decidedSec > 0) sess.updatedAt = decidedSec;
    sess.approval.approvalId.clear();
    sess.approval.prompt.clear();
    sess.approval.command.clear();

    if (hasExplicitApprovalId) {
        consumedApprovalIds_.insert(effectiveApprovalId);
    }
    recentApprovals_.insert(recentApprovals_.begin(), rec);
    if (recentApprovals_.size() > 20) {
        recentApprovals_.resize(20);
    }
    ++revision_;

    res.success = true;
    res.decisionFilePath = rec.decisionFilePath;
    res.record = std::move(rec);
    return res;
}

bool SessionTracker::submitApprovalDecision(std::string_view sessionId, bool approved, std::string_view note) {
    return submitApprovalDecisionDetailed(sessionId, {}, approved, note, 0).success;
}

WindowFocusResult SessionTracker::requestFocusWindowDetailed(std::string_view sessionId) const {
    WindowFocusResult res{};
    auto it = sessions_.find(sessionId);
    if (it == sessions_.end()) {
        res.error = "未找到指定 AI 会话";
        return res;
    }

    const Session& sess = it->second;
    WindowFocusRequest req{};
    req.sessionId = sess.id;
    req.pid = sess.approval.pid;
    req.hwnd = sess.approval.hwnd;
    req.workingDir = sess.approval.workingDir;
    req.workspace = sess.workspace;
    req.title = sess.title;
    req.source = sess.source;

    if (windowFocusAdapter_) {
        return windowFocusAdapter_->focusWindow(req);
    }
    if (callbacks_.onFocusWindowRequested) {
        const bool ok =
            callbacks_.onFocusWindowRequested(sess.id, sess.approval.pid, sess.approval.hwnd, sess.workspace);
        res.success = ok;
        if (ok) {
            if (sess.approval.hwnd != 0)
                res.matchedBy = WindowFocusMatch::Hwnd;
            else if (sess.approval.pid != 0)
                res.matchedBy = WindowFocusMatch::Pid;
            else
                res.matchedBy = WindowFocusMatch::Title;
            res.focusedHwnd = sess.approval.hwnd;
            res.focusedPid = sess.approval.pid;
            res.matchedTitle = sess.title;
        } else {
            res.error = "未能激活目标终端或 IDE 窗口";
        }
        return res;
    }
    res.error = "未配置窗口回跳适配器";
    return res;
}

bool SessionTracker::requestFocusWindow(std::string_view sessionId) const {
    return requestFocusWindowDetailed(sessionId).success;
}

UnifiedSnapshot SessionTracker::buildUnifiedSnapshot(const std::vector<QuotaSummaryInput>& quotaInputs,
                                                     int64_t nowSec) const {
    UnifiedSnapshot snap;

    // 索引当前各 provider 的额度读数
    std::map<std::string, LinkedQuota, std::less<>> quotaByProvider;
    for (const auto& q : quotaInputs) {
        std::string key = toLowerAscii(q.provider);
        if (key.empty()) continue;
        LinkedQuota lq;
        lq.available = (q.remainingPct >= 0.0 || q.fiveHourPct >= 0.0 || q.weeklyPct >= 0.0 || !q.detail.empty());
        lq.provider = key;
        lq.displayName = q.name.empty() ? q.provider : q.name;
        lq.fiveHourPct = q.fiveHourPct;
        lq.weeklyPct = q.weeklyPct;
        lq.remainingPct =
            (q.remainingPct >= 0.0) ? q.remainingPct : (q.fiveHourPct >= 0.0 ? q.fiveHourPct : q.weeklyPct);
        lq.detail = !q.detail.empty() ? q.detail : q.status;
        auto existing = quotaByProvider.find(key);
        if (existing == quotaByProvider.end() || (!existing->second.available && lq.available)) {
            quotaByProvider[key] = std::move(lq);
        }
    }

    std::map<std::string, ProviderUsageSummary, std::less<>> usageMap;

    for (const auto& [id, orig] : sessions_) {
        if (orig.dismissed) continue;
        Session s = orig;
        if (s.status == SessionStatus::Running && nowSec > 0 && s.startedAt > 0 && nowSec > s.startedAt) {
            s.elapsedSec = std::max(s.elapsedSec, nowSec - s.startedAt);
        }
        std::string provKey = toLowerAscii(s.provider.empty() ? inferProvider(s.source, s.model) : s.provider);
        s.provider = provKey;

        // 关联额度信息（支持 gemini <-> antigravity 互查）
        auto qIt = quotaByProvider.find(provKey);
        if (qIt == quotaByProvider.end() && provKey == "gemini") {
            qIt = quotaByProvider.find("antigravity");
        }
        if (qIt != quotaByProvider.end()) {
            s.quota = qIt->second;
        }

        if (s.status == SessionStatus::Running || s.status == SessionStatus::AwaitingApproval) {
            ++snap.activeCount;
        }
        if (s.status == SessionStatus::AwaitingApproval) {
            ++snap.awaitingApprovalCount;
        }
        if (!s.acknowledged && s.status != SessionStatus::Idle) {
            ++snap.unreadCount;
        }
        snap.totalInputTokens += s.inputTokens;
        snap.totalOutputTokens += s.outputTokens;

        auto& pu = usageMap[provKey];
        if (pu.provider.empty()) {
            pu.provider = provKey;
            pu.displayName = s.quota.displayName.empty() ? s.source : s.quota.displayName;
            pu.quota = s.quota;
        }
        ++pu.totalSessions;
        if (s.status == SessionStatus::Running || s.status == SessionStatus::AwaitingApproval) {
            ++pu.activeSessions;
        }
        pu.inputTokens += s.inputTokens;
        pu.outputTokens += s.outputTokens;

        snap.sessions.push_back(std::move(s));
    }

    // 优先级排序：等待确认 > 运行中 > 未读失败 > 未读完成 > 已读 > 空闲；同级按 updatedAt 降序
    std::sort(snap.sessions.begin(), snap.sessions.end(), [](const Session& a, const Session& b) {
        int pa = statusPriority(a.status, a.acknowledged);
        int pb = statusPriority(b.status, b.acknowledged);
        if (pa != pb) return pa > pb;
        if (a.updatedAt != b.updatedAt) return a.updatedAt > b.updatedAt;
        return a.id < b.id;
    });

    snap.providerUsage.reserve(usageMap.size());
    for (auto& [k, v] : usageMap) {
        snap.providerUsage.push_back(std::move(v));
    }
    snap.recentApprovals = recentApprovals_;
    return snap;
}

std::optional<Session> SessionTracker::find(std::string_view sessionId) const {
    auto it = sessions_.find(sessionId);
    if (it == sessions_.end()) return std::nullopt;
    return it->second;
}

} // namespace island::ai_session
