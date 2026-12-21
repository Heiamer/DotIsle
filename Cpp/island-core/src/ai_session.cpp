#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <tlhelp32.h>
#include <winternl.h>
#elif defined(__linux__)
#include <cerrno>
#include <csignal>
#endif

#include "ai_session.h"
#include "json_util.h"

#include <algorithm>
#include <atomic>
#include <cctype>
#include <charconv>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <ctime>
#include <fstream>
#include <limits>
#include <set>
#include <sstream>
#include <variant>

namespace island::ai_session {

namespace {

constexpr size_t kMaxFileBytes = 512 * 1024;
constexpr size_t kMaxScanFilesPerSource = 32;
constexpr int kMaxJsonDepth = 32;
constexpr int64_t kCliActiveGraceSec = 300;
constexpr int64_t kWatchFileFreshWindowSec = 300;

int64_t currentUnixSec() noexcept {
    return std::chrono::duration_cast<std::chrono::seconds>(std::chrono::system_clock::now().time_since_epoch())
        .count();
}

int64_t fileTimeToUnixSec(std::filesystem::file_time_type ft) noexcept {
    try {
        const auto sctp = std::chrono::time_point_cast<std::chrono::system_clock::duration>(
            ft - std::filesystem::file_time_type::clock::now() + std::chrono::system_clock::now());
        return std::chrono::duration_cast<std::chrono::seconds>(sctp.time_since_epoch()).count();
    } catch (...) {
        return 0;
    }
}

int64_t computeFileAgeSec(int64_t fileMtimeSec, int64_t nowSec, int64_t realNowSec) noexcept {
    if (fileMtimeSec <= 0) return std::numeric_limits<int64_t>::max();
    const int64_t ageReal = realNowSec - fileMtimeSec;
    if (nowSec > 0) {
        return std::max(nowSec - fileMtimeSec, ageReal);
    }
    return ageReal;
}

bool isCliOrigin(SessionOrigin origin) noexcept {
    return origin == SessionOrigin::ClaudeCode || origin == SessionOrigin::Codex || origin == SessionOrigin::GeminiCli;
}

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

// ---------- 复用共享轻量标准库 JSON 解析器（零 WinRT 依赖，跨平台可测） ----------

using JVal = island::json_util::JsonValue;

std::optional<JVal> parseJson(std::string_view text) {
    return island::json_util::parseJson(text, {.maxDepth = kMaxJsonDepth,
                                               .stripBom = true,
                                               .requireEof = false,
                                               .allowControlCharsInString = true,
                                               .lenientEscapes = true});
}

std::string getStr(const JVal& obj, std::initializer_list<std::string_view> keys, std::string_view fallback = {}) {
    for (auto k : keys) {
        if (const auto* v = obj.find(k); v && v->isString() && !v->asString().empty()) {
            return v->asString();
        }
    }
    return std::string(fallback);
}

constexpr double kMinInt64AsDouble = -9223372036854775808.0;         // -2^63 (exact in IEEE-754 double)
constexpr double kMaxInt64ExclusiveDouble = 9223372036854775808.0;   // +2^63 (exact in IEEE-754 double)
constexpr double kMaxUint64ExclusiveDouble = 18446744073709551616.0; // 2^64 (exact in IEEE-754 double)

int64_t safeDoubleToInt64(double d, int64_t fallback = 0) noexcept {
    if (!std::isfinite(d)) return fallback;
    if (d <= kMinInt64AsDouble) return std::numeric_limits<int64_t>::min();
    if (d >= kMaxInt64ExclusiveDouble) return std::numeric_limits<int64_t>::max();
    return static_cast<int64_t>(d);
}

uint64_t safeDoubleToUint64(double d, uint64_t fallback = 0) noexcept {
    if (!std::isfinite(d) || d <= 0.0) return fallback;
    if (d >= kMaxUint64ExclusiveDouble) return std::numeric_limits<uint64_t>::max();
    return static_cast<uint64_t>(d);
}

uint32_t safeDoubleToUint32(double d, uint32_t fallback = 0) noexcept {
    if (!std::isfinite(d) || d <= 0.0) return fallback;
    if (d >= static_cast<double>(std::numeric_limits<uint32_t>::max())) {
        return std::numeric_limits<uint32_t>::max();
    }
    return static_cast<uint32_t>(d);
}

uint64_t saturatingAddU64(uint64_t a, uint64_t b) noexcept {
    constexpr uint64_t kMax = std::numeric_limits<uint64_t>::max();
    return (a > kMax - b) ? kMax : (a + b);
}

bool isValidCalendarDateTime(int y, int mo, int d, int h, int mi, int sc) noexcept {
    if (y < 1970 || y > 3000) return false;
    if (mo < 1 || mo > 12) return false;
    static constexpr int kDaysInMonth[12] = {31, 28, 31, 30, 31, 30, 31, 31, 30, 31, 30, 31};
    int maxDay = kDaysInMonth[mo - 1];
    if (mo == 2 && ((y % 4 == 0 && y % 100 != 0) || (y % 400 == 0))) {
        maxDay = 29;
    }
    if (d < 1 || d > maxDay) return false;
    if (h < 0 || h > 23 || mi < 0 || mi > 59 || sc < 0 || sc > 60) return false;
    return true;
}

std::optional<double> getNum(const JVal& obj, std::initializer_list<std::string_view> keys) {
    for (auto k : keys) {
        if (const auto* v = obj.find(k)) {
            if (v->isNumber()) {
                const double d = v->asNumber();
                if (std::isfinite(d)) return d;
                continue;
            }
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
        if (!std::isfinite(d) || d <= 0.0 || d >= kMaxInt64ExclusiveDouble) return std::nullopt;
        int64_t n = safeDoubleToInt64(d, 0);
        if (n <= 0) return std::nullopt;
        return (n >= 100000000000LL) ? (n / 1000) : n;
    }
    if (v->isString()) {
        const auto& s = v->asString();
        if (s.size() >= 19 && s[4] == '-' && s[7] == '-' && (s[10] == 'T' || s[10] == ' ')) {
            auto parseInt = [](const char*& p, const char* end, int& out) -> bool {
                auto [ptr, ec] = std::from_chars(p, end, out);
                if (ec != std::errc{}) return false;
                p = ptr;
                return true;
            };
            auto expectChar = [](const char*& p, const char* end, char ch) -> bool {
                if (p >= end || *p != ch) return false;
                ++p;
                return true;
            };
            const char* p = s.data();
            const char* end = s.data() + s.size();
            int y = 0, mo = 0, d = 0, h = 0, mi = 0, sc = 0;
            const bool parsed = parseInt(p, end, y) && expectChar(p, end, '-') && parseInt(p, end, mo) &&
                                expectChar(p, end, '-') && parseInt(p, end, d) && p < end && (++p, true) &&
                                parseInt(p, end, h) && expectChar(p, end, ':') && parseInt(p, end, mi) &&
                                expectChar(p, end, ':') && parseInt(p, end, sc);
            if (parsed && isValidCalendarDateTime(y, mo, d, h, mi, sc)) {
                std::tm tm{};
                tm.tm_year = y - 1900;
                tm.tm_mon = mo - 1;
                tm.tm_mday = d;
                tm.tm_hour = h;
                tm.tm_min = mi;
                tm.tm_sec = std::min(sc, 59);
#ifdef _WIN32
                time_t t = _mkgmtime(&tm);
#else
                time_t t = timegm(&tm);
#endif
                if (t > 0) return static_cast<int64_t>(t);
            }
        }
        int64_t n = 0;
        const char* p = s.data();
        const char* end = s.data() + s.size();
        auto [ptr, ec] = std::from_chars(p, end, n);
        if (ec == std::errc{} && ptr == end && n > 0) {
            return (n >= 100000000000LL) ? (n / 1000) : n;
        }
    }
    return std::nullopt;
}

std::optional<int64_t> getStamp(const JVal& obj, std::initializer_list<std::string_view> keys) {
    for (auto k : keys) {
        if (auto ts = parseTimestampSec(obj.find(k))) return ts;
    }
    return std::nullopt;
}

void normalizeCliParsedFreshness(Session& s, int64_t nowSec) noexcept {
    if (s.updatedAt <= 0 || (nowSec > 0 && (nowSec - s.updatedAt) > kCliActiveGraceSec)) {
        s.status = SessionStatus::Idle;
    }
}

std::optional<Session> parseSessionObject(const JVal& obj, SessionOrigin origin, int64_t fallbackTimestampSec) {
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

    const std::string_view defaultStatus = (origin == SessionOrigin::Ipc) ? "running" : "idle";
    auto stStr = getStr(obj, {"status", "state"}, defaultStatus);
    s.status = statusFromString(stStr);

    if (auto ts = getStamp(obj, {"startedAt", "started_at", "startTime"})) s.startedAt = *ts;
    if (auto ts = getStamp(obj, {"updatedAt", "updated_at", "timestamp", "ts"})) s.updatedAt = *ts;
    if (s.updatedAt <= 0 && fallbackTimestampSec > 0) s.updatedAt = fallbackTimestampSec;
    if (s.startedAt <= 0) s.startedAt = s.updatedAt;

    if (auto el = getNum(obj, {"elapsedSec", "elapsed_sec", "elapsed", "durationSec", "duration_sec"})) {
        s.elapsedSec = std::max<int64_t>(0, safeDoubleToInt64(*el, 0));
    } else if (s.updatedAt > s.startedAt) {
        s.elapsedSec = s.updatedAt - s.startedAt;
    }

    if (auto prog = getNum(obj, {"progress", "percent", "progressPct"})) {
        double p = *prog;
        if (std::isfinite(p)) {
            if (p >= 0.0 && p <= 1.0 && obj.find("progressPct") == nullptr && obj.find("percent") == nullptr) {
                // 兼容 0.0..1.0 小数进度
                if (p > 0.0 && p < 1.0) p *= 100.0;
            }
            if (p >= 0.0) s.progress = std::clamp(p, 0.0, 100.0);
        }
    }

    if (auto inTok = getNum(obj, {"inputTokens", "input_tokens", "promptTokens", "prompt_tokens"})) {
        s.inputTokens = safeDoubleToUint64(*inTok, 0);
    }
    if (auto outTok = getNum(obj, {"outputTokens", "output_tokens", "completionTokens", "completion_tokens"})) {
        s.outputTokens = safeDoubleToUint64(*outTok, 0);
    }
    if (const auto* tokens = obj.find("tokens"); tokens && tokens->isObject()) {
        if (auto inTok = getNum(*tokens, {"input", "inputTokens", "input_tokens", "prompt"})) {
            s.inputTokens = safeDoubleToUint64(*inTok, 0);
        }
        if (auto outTok = getNum(*tokens, {"output", "outputTokens", "output_tokens", "completion"})) {
            s.outputTokens = safeDoubleToUint64(*outTok, 0);
        }
    }

    if (auto pid = getNum(obj, {"pid", "processId", "process_id"})) {
        if (*pid > 0.0) s.approval.pid = safeDoubleToUint32(*pid, 0);
    }
    if (auto hwnd = getNum(obj, {"hwnd", "windowHandle", "window_handle"})) {
        if (*hwnd > 0.0) s.approval.hwnd = safeDoubleToUint64(*hwnd, 0);
    }
    s.approval.approvalId = getStr(obj, {"approvalId", "approval_id"});
    s.approval.prompt = truncateUtf8(getStr(obj, {"approvalPrompt", "approval_prompt"}), 200);
    s.approval.command = truncateUtf8(getStr(obj, {"approvalCommand", "approval_command"}), 200);
    s.approval.workingDir = getStr(obj, {"workingDir", "working_dir", "cwd"});
    if (const auto* appr = obj.find("approval"); appr && appr->isObject()) {
        if (auto pid = getNum(*appr, {"pid"})) s.approval.pid = safeDoubleToUint32(*pid, 0);
        if (auto hwnd = getNum(*appr, {"hwnd"})) s.approval.hwnd = safeDoubleToUint64(*hwnd, 0);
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

bool matchesAgentProcessName(SessionOrigin origin, std::string_view processName) noexcept {
    std::string norm = toLowerAscii(trimAscii(processName));
    if (norm.empty()) return false;
    if (const size_t slash = norm.find_last_of("/\\"); slash != std::string::npos) {
        norm.erase(0, slash + 1);
    }
    if (norm.size() > 4 && norm.ends_with(".exe")) {
        norm.resize(norm.size() - 4);
    }
    switch (origin) {
    case SessionOrigin::ClaudeCode:
        return norm == "claude" || norm == "claude-code" || norm == "claude_code";
    case SessionOrigin::Codex:
        return norm == "codex" || norm == "codex-cli" || norm == "codex_cli" || norm == "openai-codex";
    case SessionOrigin::GeminiCli:
        return norm == "gemini" || norm == "gemini-cli" || norm == "gemini_cli";
    default:
        return false;
    }
}

bool matchesAgentCommandLine(SessionOrigin origin, std::string_view commandLine) noexcept {
    if (!isCliOrigin(origin) || commandLine.empty()) return false;
    try {
        std::string norm;
        norm.reserve(commandLine.size());
        for (unsigned char c : commandLine) {
            if (c == '\\') {
                norm.push_back('/');
            } else if (c == '\0') {
                norm.push_back(' ');
            } else {
                norm.push_back(static_cast<char>(std::tolower(c)));
            }
        }
        auto matchesAny = [&](std::initializer_list<std::string_view> patterns) {
            for (std::string_view pat : patterns) {
                if (norm.contains(pat)) return true;
            }
            return false;
        };
        switch (origin) {
        case SessionOrigin::ClaudeCode:
            return matchesAny({
                "@anthropic-ai/claude-code",
                "claude-code/cli",
                "claude-code/dist/",
                "claude-code/bin/",
                "/bin/claude.js",
                "/bin/claude.mjs",
                "/bin/claude.cjs",
                "/bin/claude-code.js",
                "/bin/claude-code.mjs",
                "/bin/claude-code.cjs",
            });
        case SessionOrigin::Codex:
            return matchesAny({
                "@openai/codex",
                "bin/codex.js",
                "bin/codex.mjs",
                "bin/codex.cjs",
                "codex/bin/codex",
                "codex/dist/",
                "codex-cli/dist/",
                "codex-cli/bin/",
                "openai-codex/bin/",
                "openai-codex/dist/",
            });
        case SessionOrigin::GeminiCli:
            return matchesAny({
                "@google/gemini-cli",
                "gemini-cli/dist",
                "gemini-cli/bin/",
                "gemini-cli/bundle/",
                "/bin/gemini.js",
                "/bin/gemini.mjs",
                "/bin/gemini.cjs",
                "/bin/gemini-cli.js",
                "/bin/gemini-cli.mjs",
                "/bin/gemini-cli.cjs",
            });
        default:
            return false;
        }
    } catch (...) {
        return false;
    }
}

bool shouldShowOnIsland(const UnifiedSnapshot& snapshot) noexcept {
    if (snapshot.activeCount > 0 || snapshot.awaitingApprovalCount > 0) {
        return true;
    }
    for (const auto& s : snapshot.sessions) {
        if (s.dismissed || s.status == SessionStatus::Idle) continue;
        if (s.status == SessionStatus::Running || s.status == SessionStatus::AwaitingApproval) {
            return true;
        }
        if (!s.acknowledged && (s.status == SessionStatus::Completed || s.status == SessionStatus::Failed)) {
            return true;
        }
    }
    return false;
}

namespace {

constexpr size_t kMaxProcessCmdLineChars = 4096;

bool isScriptRuntimeProcessName(std::string_view processName) noexcept {
    try {
        std::string norm = toLowerAscii(trimAscii(processName));
        if (norm.empty()) return false;
        if (const size_t slash = norm.find_last_of("/\\"); slash != std::string::npos) {
            norm.erase(0, slash + 1);
        }
        if (norm.size() > 4 && norm.ends_with(".exe")) {
            norm.resize(norm.size() - 4);
        }
        return norm == "node" || norm == "bun" || norm == "deno";
    } catch (...) {
        return false;
    }
}

#ifdef _WIN32
std::string readWindowsProcessCommandLineUtf8(DWORD pid) {
    using NtQueryInformationProcessFn = NTSTATUS(NTAPI*)(HANDLE, PROCESSINFOCLASS, PVOID, ULONG, PULONG);
    static const auto pNtQueryInformationProcess = []() -> NtQueryInformationProcessFn {
        HMODULE ntdll = GetModuleHandleW(L"ntdll.dll");
        if (!ntdll) return nullptr;
        return reinterpret_cast<NtQueryInformationProcessFn>(GetProcAddress(ntdll, "NtQueryInformationProcess"));
    }();
    if (!pNtQueryInformationProcess) return {};

    HANDLE hProc = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION | PROCESS_VM_READ, FALSE, pid);
    if (!hProc) return {};
    struct ScopedHandle {
        HANDLE h = nullptr;
        ~ScopedHandle() {
            if (h && h != INVALID_HANDLE_VALUE) CloseHandle(h);
        }
    };
    ScopedHandle guard{hProc};

    PROCESS_BASIC_INFORMATION pbi{};
    ULONG retLen = 0;
    const NTSTATUS status = pNtQueryInformationProcess(hProc, ProcessBasicInformation, &pbi, sizeof(pbi), &retLen);
    if (!NT_SUCCESS(status) || !pbi.PebBaseAddress) return {};

    PEB peb{};
    SIZE_T bytesRead = 0;
    if (!ReadProcessMemory(hProc, pbi.PebBaseAddress, &peb, sizeof(peb), &bytesRead) || bytesRead < sizeof(peb) ||
        !peb.ProcessParameters) {
        return {};
    }

    RTL_USER_PROCESS_PARAMETERS params{};
    bytesRead = 0;
    if (!ReadProcessMemory(hProc, peb.ProcessParameters, &params, sizeof(params), &bytesRead) ||
        bytesRead < sizeof(params)) {
        return {};
    }
    if (!params.CommandLine.Buffer || params.CommandLine.Length == 0) return {};

    const size_t charCount = std::min<size_t>(params.CommandLine.Length / sizeof(wchar_t), kMaxProcessCmdLineChars);
    if (charCount == 0) return {};

    std::wstring wideBuf(charCount, L'\0');
    bytesRead = 0;
    if (!ReadProcessMemory(hProc, params.CommandLine.Buffer, wideBuf.data(), charCount * sizeof(wchar_t), &bytesRead) ||
        bytesRead < sizeof(wchar_t)) {
        return {};
    }
    wideBuf.resize(bytesRead / sizeof(wchar_t));

    const int utf8Len =
        WideCharToMultiByte(CP_UTF8, 0, wideBuf.data(), static_cast<int>(wideBuf.size()), nullptr, 0, nullptr, nullptr);
    if (utf8Len <= 0) return {};
    std::string utf8(static_cast<size_t>(utf8Len), '\0');
    if (WideCharToMultiByte(CP_UTF8, 0, wideBuf.data(), static_cast<int>(wideBuf.size()), utf8.data(), utf8Len, nullptr,
                            nullptr) <= 0) {
        return {};
    }
    return utf8;
}
#elif defined(__linux__)
std::string readLinuxProcessCommandLine(const std::filesystem::path& procPidDir) {
    std::ifstream cmdFile(procPidDir / "cmdline", std::ios::binary);
    if (!cmdFile) return {};
    std::string buf(kMaxProcessCmdLineChars, '\0');
    cmdFile.read(buf.data(), static_cast<std::streamsize>(kMaxProcessCmdLineChars));
    const auto got = static_cast<size_t>(std::max<std::streamsize>(0, cmdFile.gcount()));
    buf.resize(got);
    for (char& ch : buf) {
        if (ch == '\0') ch = ' ';
    }
    return buf;
}
#endif

class SystemProcessLivenessProbe final : public IProcessLivenessProbe {
public:
    bool isAgentRunning(SessionOrigin origin) const override {
        if (!isCliOrigin(origin)) return true;
#ifdef _WIN32
        HANDLE snap = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
        if (snap == INVALID_HANDLE_VALUE) return false;
        PROCESSENTRY32W entry{};
        entry.dwSize = sizeof(entry);
        bool found = false;
        if (Process32FirstW(snap, &entry)) {
            do {
                std::string exeAscii;
                for (const wchar_t* p = entry.szExeFile; *p != L'\0'; ++p) {
                    if (*p < 0x80) {
                        exeAscii.push_back(static_cast<char>(*p));
                    } else {
                        exeAscii.clear();
                        break;
                    }
                }
                if (!exeAscii.empty()) {
                    if (matchesAgentProcessName(origin, exeAscii)) {
                        found = true;
                        break;
                    }
                    if (isScriptRuntimeProcessName(exeAscii)) {
                        const std::string cmdLine = readWindowsProcessCommandLineUtf8(entry.th32ProcessID);
                        if (!cmdLine.empty() && matchesAgentCommandLine(origin, cmdLine)) {
                            found = true;
                            break;
                        }
                    }
                }
            } while (Process32NextW(snap, &entry));
        }
        CloseHandle(snap);
        return found;
#elif defined(__linux__)
        std::error_code ec;
        std::filesystem::directory_iterator it("/proc", std::filesystem::directory_options::skip_permission_denied, ec);
        std::filesystem::directory_iterator end;
        for (; !ec && it != end; it.increment(ec)) {
            const std::string name = it->path().filename().string();
            if (name.empty() ||
                !std::all_of(name.begin(), name.end(), [](unsigned char ch) { return std::isdigit(ch) != 0; })) {
                continue;
            }
            std::ifstream commFile(it->path() / "comm");
            if (!commFile) continue;
            std::string comm;
            if (!std::getline(commFile, comm)) continue;
            if (matchesAgentProcessName(origin, comm)) {
                return true;
            }
            if (isScriptRuntimeProcessName(comm)) {
                const std::string cmdLine = readLinuxProcessCommandLine(it->path());
                if (!cmdLine.empty() && matchesAgentCommandLine(origin, cmdLine)) {
                    return true;
                }
            }
        }
        return false;
#else
        return false;
#endif
    }

    bool isPidRunning(uint32_t pid) const override {
        if (pid == 0) return false;
#ifdef _WIN32
        HANDLE hProc = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, static_cast<DWORD>(pid));
        if (!hProc) {
            return GetLastError() == ERROR_ACCESS_DENIED;
        }
        DWORD exitCode = 0;
        const BOOL ok = GetExitCodeProcess(hProc, &exitCode);
        CloseHandle(hProc);
        return ok != FALSE && exitCode == STILL_ACTIVE;
#elif defined(__linux__)
        if (::kill(static_cast<pid_t>(pid), 0) != 0 && errno != EPERM) {
            return false;
        }
        std::ifstream statFile("/proc/" + std::to_string(pid) + "/stat");
        if (statFile) {
            std::string line;
            if (std::getline(statFile, line)) {
                if (const size_t rp = line.rfind(')'); rp != std::string::npos && rp + 2 < line.size()) {
                    if (line[rp + 2] == 'Z') return false;
                }
            }
        }
        return true;
#else
        return false;
#endif
    }
};

} // namespace

const IProcessLivenessProbe& defaultProcessLivenessProbe() noexcept {
    static const SystemProcessLivenessProbe kProbe{};
    return kProbe;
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

std::vector<Session> parseGenericSessionJson(std::string_view jsonText, SessionOrigin origin,
                                             int64_t fallbackTimestampSec) {
    std::vector<Session> out;
    auto root = parseJson(jsonText);
    if (!root) return out;
    if (root->isArray()) {
        for (const auto& item : root->asArray()) {
            if (auto s = parseSessionObject(item, origin, fallbackTimestampSec)) {
                out.push_back(std::move(*s));
            }
        }
        return out;
    }
    if (root->isObject()) {
        if (const auto* arr = root->find("sessions"); arr && arr->isArray()) {
            for (const auto& item : arr->asArray()) {
                if (auto s = parseSessionObject(item, origin, fallbackTimestampSec)) {
                    out.push_back(std::move(*s));
                }
            }
            return out;
        }
        if (auto s = parseSessionObject(*root, origin, fallbackTimestampSec)) {
            out.push_back(std::move(*s));
        }
    }
    return out;
}

std::optional<Session> parseClaudeCodeSessionContent(std::string_view content, std::string_view fallbackId,
                                                     int64_t nowSec, int64_t fileMtimeSec) {
    std::string trimmed = trimAscii(content);
    if (trimmed.empty()) return std::nullopt;

    // 优先尝试单 JSON 对象（Claude Code hooks / status JSON）
    if (trimmed.front() == '{' && !trimmed.contains('\n')) {
        auto parsed = parseGenericSessionJson(trimmed, SessionOrigin::ClaudeCode, fileMtimeSec);
        if (!parsed.empty()) {
            auto s = std::move(parsed.front());
            if (s.source == "custom" || s.source.empty()) s.source = "claude-code";
            if (s.provider.empty() || s.provider == "custom") s.provider = "claude";
            normalizeCliParsedFreshness(s, nowSec);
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
                    s.inputTokens = saturatingAddU64(s.inputTokens, safeDoubleToUint64(*inT, 0));
                if (auto outT = getNum(*usage, {"output_tokens", "outputTokens"}))
                    s.outputTokens = saturatingAddU64(s.outputTokens, safeDoubleToUint64(*outT, 0));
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
    // 严禁用当前时间 nowSec 伪造缺失时间戳：仅允许回退到文件真实 last_write_time
    if (s.updatedAt <= 0 && fileMtimeSec > 0) s.updatedAt = fileMtimeSec;
    if (s.startedAt <= 0) s.startedAt = s.updatedAt;
    if (s.updatedAt > s.startedAt) s.elapsedSec = s.updatedAt - s.startedAt;
    if (s.title.empty()) s.title = !s.workspace.empty() ? ("Claude · " + s.workspace) : "Claude Code 会话";
    normalizeCliParsedFreshness(s, nowSec);
    return s;
}

std::optional<Session> parseCodexRolloutContent(std::string_view content, std::string_view fallbackId, int64_t nowSec,
                                                int64_t fileMtimeSec) {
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
                        if (auto inT = getNum(*total, {"input_tokens"})) s.inputTokens = safeDoubleToUint64(*inT, 0);
                        if (auto outT = getNum(*total, {"output_tokens"}))
                            s.outputTokens = safeDoubleToUint64(*outT, 0);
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
    // 严禁用当前时间 nowSec 伪造缺失时间戳：仅允许回退到文件真实 last_write_time
    if (s.updatedAt <= 0 && fileMtimeSec > 0) s.updatedAt = fileMtimeSec;
    if (s.startedAt <= 0) s.startedAt = s.updatedAt;
    if (s.updatedAt > s.startedAt) s.elapsedSec = s.updatedAt - s.startedAt;
    if (s.title.empty()) s.title = !s.workspace.empty() ? ("Codex · " + s.workspace) : "Codex 会话";
    normalizeCliParsedFreshness(s, nowSec);
    return s;
}

std::optional<Session> parseGeminiSessionContent(std::string_view content, std::string_view fallbackId, int64_t nowSec,
                                                 int64_t fileMtimeSec) {
    auto root = parseJson(content);
    if (!root || !root->isObject()) return std::nullopt;

    // 若为标准自定义状态格式直接复用（仅使用文件真实 mtime 兜底，严禁用 nowSec）
    if (root->find("status") || root->find("state")) {
        auto parsed = parseGenericSessionJson(content, SessionOrigin::GeminiCli, fileMtimeSec);
        if (!parsed.empty()) {
            auto s = std::move(parsed.front());
            if (s.source == "custom" || s.source.empty()) s.source = "gemini-cli";
            if (s.provider.empty() || s.provider == "custom") s.provider = "antigravity";
            normalizeCliParsedFreshness(s, nowSec);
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
                    s.inputTokens = saturatingAddU64(s.inputTokens, safeDoubleToUint64(*inT, 0));
                if (auto outT = getNum(*tok, {"output", "candidates"}))
                    s.outputTokens = saturatingAddU64(s.outputTokens, safeDoubleToUint64(*outT, 0));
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

    // 严禁用当前时间 nowSec 伪造缺失时间戳：仅允许回退到文件真实 last_write_time
    if (s.updatedAt <= 0 && fileMtimeSec > 0) s.updatedAt = fileMtimeSec;
    if (s.startedAt <= 0) s.startedAt = s.updatedAt;
    if (s.updatedAt > s.startedAt) s.elapsedSec = s.updatedAt - s.startedAt;
    if (s.title.empty()) s.title = !s.workspace.empty() ? ("Gemini · " + s.workspace) : "Gemini CLI 会话";
    normalizeCliParsedFreshness(s, nowSec);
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

void SessionTracker::setProcessLivenessProbe(std::shared_ptr<IProcessLivenessProbe> probe) {
    processLivenessProbe_ = std::move(probe);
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
    if (session.updatedAt <= 0) {
        if (session.origin != SessionOrigin::Ipc) return false;
        session.updatedAt = nowSec;
    }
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
    const IProcessLivenessProbe& probe = processLivenessProbe_ ? *processLivenessProbe_ : defaultProcessLivenessProbe();
    bool changed = false;
    for (auto it = sessions_.begin(); it != sessions_.end();) {
        const auto& s = it->second;
        bool shouldErase = false;
        if (s.status == SessionStatus::Idle) {
            shouldErase = true;
        } else if (isCliOrigin(s.origin) && !probe.isAgentRunning(s.origin)) {
            shouldErase = true;
        } else if (s.origin != SessionOrigin::Ipc && s.approval.pid > 0 && !probe.isPidRunning(s.approval.pid)) {
            shouldErase = true;
        } else if ((s.status == SessionStatus::Completed || s.status == SessionStatus::Failed) &&
                   config_.autoHideCompletedSeconds > 0 && s.completedAt > 0 &&
                   (nowSec - s.completedAt) >= config_.autoHideCompletedSeconds) {
            shouldErase = true;
        } else if ((s.status == SessionStatus::Running || s.status == SessionStatus::AwaitingApproval) &&
                   isCliOrigin(s.origin) &&
                   (s.updatedAt <= 0 || (nowSec > 0 && (nowSec - s.updatedAt) > kCliActiveGraceSec))) {
            shouldErase = true;
        }

        if (shouldErase) {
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
                           std::map<std::string, FileStamp, std::less<>>& fileStamps,
                           const IProcessLivenessProbe* processProbe) {
    ScanBatch batch;
    batch.scannedAtSec = nowSec;
    if (!cfg.enabled) return batch;
    batch.valid = true;
    const IProcessLivenessProbe& probe = processProbe ? *processProbe : defaultProcessLivenessProbe();
    const int64_t realNowSec = currentUnixSec();
    std::error_code ec;

    auto isSessionFreshAndLive = [&](const Session& s, int64_t freshWindowSec) -> bool {
        if (s.status == SessionStatus::Idle) return false;
        if (s.updatedAt <= 0) return false;
        if (nowSec > 0 && (nowSec - s.updatedAt) > freshWindowSec) return false;
        if ((s.status == SessionStatus::Completed || s.status == SessionStatus::Failed) &&
            cfg.autoHideCompletedSeconds > 0 && nowSec > 0 && (nowSec - s.updatedAt) >= cfg.autoHideCompletedSeconds) {
            return false;
        }
        if (s.approval.pid > 0 && !probe.isPidRunning(s.approval.pid)) return false;
        return true;
    };

    auto processFile = [&](const std::filesystem::path& filePath, const std::string& key, int64_t fileMtimeSec,
                           const std::function<std::vector<Session>(std::string_view, int64_t)>& parser) {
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
        auto parsed = parser(*content, fileMtimeSec);
        if (!parsed.empty()) {
            fileStamps[key] = stamp;
        } else {
            fileStamps.erase(key);
        }
        batch.updatedOrigins[key] = std::move(parsed);
    };

    auto safeDirectoryWalk = [](const std::filesystem::path& dir, auto&& onEntry) {
        try {
            std::error_code walkEc;
            if (!std::filesystem::is_directory(dir, walkEc) || walkEc) return;
            std::filesystem::directory_iterator it(dir, std::filesystem::directory_options::skip_permission_denied,
                                                   walkEc);
            std::filesystem::directory_iterator end;
            while (!walkEc && it != end) {
                bool shouldContinue = true;
                try {
                    shouldContinue = onEntry(*it);
                } catch (...) {
                    shouldContinue = true;
                }
                if (!shouldContinue) break;
                walkEc.clear();
                it.increment(walkEc);
                if (walkEc) break;
            }
        } catch (...) {}
    };

    auto safeRecursiveWalk = [](const std::filesystem::path& dir, auto&& onEntry) {
        try {
            std::error_code walkEc;
            if (!std::filesystem::is_directory(dir, walkEc) || walkEc) return;
            std::filesystem::recursive_directory_iterator it(
                dir, std::filesystem::directory_options::skip_permission_denied, walkEc);
            std::filesystem::recursive_directory_iterator end;
            while (!walkEc && it != end) {
                bool shouldContinue = true;
                try {
                    shouldContinue = onEntry(*it);
                } catch (...) {
                    shouldContinue = true;
                }
                if (!shouldContinue) break;
                walkEc.clear();
                it.increment(walkEc);
                if (walkEc) break;
            }
        } catch (...) {}
    };

    // 1. 本地状态目录 JSON 监听（Data/ai-sessions/*.json）
    if (cfg.watchDirectoryEnabled && !paths.watchDir.empty() && std::filesystem::is_directory(paths.watchDir, ec)) {
        const int64_t watchWindowSec =
            std::max<int64_t>(kWatchFileFreshWindowSec, static_cast<int64_t>(cfg.autoHideCompletedSeconds));
        std::vector<std::tuple<std::filesystem::file_time_type, int64_t, std::filesystem::path>> files;
        safeDirectoryWalk(paths.watchDir, [&](const std::filesystem::directory_entry& entry) {
            std::error_code entryEc;
            if (!entry.is_regular_file(entryEc) || entryEc) return true;
            auto ext = toLowerAscii(pathToUtf8(entry.path().extension()));
            if (ext != ".json") return true;
            auto wt = entry.last_write_time(entryEc);
            if (entryEc) return true;
            const int64_t mtimeSec = fileTimeToUnixSec(wt);
            if (computeFileAgeSec(mtimeSec, nowSec, realNowSec) > watchWindowSec) return true;
            files.emplace_back(wt, mtimeSec, entry.path());
            return true;
        });
        std::sort(files.begin(), files.end(),
                  [](const auto& a, const auto& b) { return std::get<0>(a) > std::get<0>(b); });
        for (size_t i = 0; i < files.size() && i < kMaxScanFilesPerSource; ++i) {
            const auto& [wt, mtimeSec, filePath] = files[i];
            (void)wt;
            std::string key = "watch:" + pathToUtf8(filePath);
            processFile(filePath, key, mtimeSec, [&](std::string_view text, int64_t fileMtime) {
                auto parsed = parseGenericSessionJson(text, SessionOrigin::WatchFile, fileMtime);
                std::vector<Session> live;
                live.reserve(parsed.size());
                for (auto& s : parsed) {
                    if (isSessionFreshAndLive(s, watchWindowSec)) {
                        live.push_back(std::move(s));
                    }
                }
                return live;
            });
        }
    }

    // 2. Claude Code 适配器（仅当本机 claude 进程存活且文件在近期活跃窗口内才读取）
    if (cfg.claudeCode && !paths.claudeDir.empty() && probe.isAgentRunning(SessionOrigin::ClaudeCode) &&
        std::filesystem::is_directory(paths.claudeDir, ec)) {
        std::vector<std::tuple<std::filesystem::file_time_type, int64_t, std::filesystem::path>> files;
        auto collectDir = [&](const std::filesystem::path& dir) {
            safeRecursiveWalk(dir, [&](const std::filesystem::directory_entry& entry) {
                std::error_code entryEc;
                if (!entry.is_regular_file(entryEc) || entryEc) return true;
                auto ext = toLowerAscii(pathToUtf8(entry.path().extension()));
                if (ext != ".jsonl" && ext != ".json") return true;
                auto wt = entry.last_write_time(entryEc);
                if (entryEc) return true;
                const int64_t mtimeSec = fileTimeToUnixSec(wt);
                if (computeFileAgeSec(mtimeSec, nowSec, realNowSec) > kCliActiveGraceSec) return true;
                files.emplace_back(wt, mtimeSec, entry.path());
                return files.size() < 128;
            });
        };
        collectDir(paths.claudeDir / "projects");
        collectDir(paths.claudeDir / "sessions");
        std::sort(files.begin(), files.end(),
                  [](const auto& a, const auto& b) { return std::get<0>(a) > std::get<0>(b); });
        for (size_t i = 0; i < files.size() && i < 8; ++i) {
            const auto& [wt, mtimeSec, filePath] = files[i];
            (void)wt;
            std::string key = "claude:" + pathToUtf8(filePath);
            std::string stem = pathToUtf8(filePath.stem());
            processFile(filePath, key, mtimeSec, [&, stem](std::string_view text, int64_t fileMtime) {
                std::vector<Session> res;
                if (auto s = parseClaudeCodeSessionContent(text, "claude-" + stem, nowSec, fileMtime)) {
                    if (isSessionFreshAndLive(*s, kCliActiveGraceSec)) {
                        res.push_back(std::move(*s));
                    }
                }
                return res;
            });
        }
    }

    // 3. Codex 适配器（~/.codex/sessions/YYYY/MM/DD/rollout-*.jsonl，需本机 codex 进程存活且近期写入）
    if (cfg.codex && !paths.codexDir.empty() && probe.isAgentRunning(SessionOrigin::Codex) &&
        std::filesystem::is_directory(paths.codexDir, ec)) {
        std::vector<std::tuple<std::filesystem::file_time_type, int64_t, std::filesystem::path>> files;
        auto sessDir = paths.codexDir / "sessions";
        safeRecursiveWalk(sessDir, [&](const std::filesystem::directory_entry& entry) {
            std::error_code entryEc;
            if (!entry.is_regular_file(entryEc) || entryEc) return true;
            auto fn = pathToUtf8(entry.path().filename());
            if (fn.starts_with("rollout-") && fn.ends_with(".jsonl")) {
                auto wt = entry.last_write_time(entryEc);
                if (entryEc) return true;
                const int64_t mtimeSec = fileTimeToUnixSec(wt);
                if (computeFileAgeSec(mtimeSec, nowSec, realNowSec) > kCliActiveGraceSec) return true;
                files.emplace_back(wt, mtimeSec, entry.path());
                if (files.size() >= 128) return false;
            }
            return true;
        });
        std::sort(files.begin(), files.end(),
                  [](const auto& a, const auto& b) { return std::get<0>(a) > std::get<0>(b); });
        for (size_t i = 0; i < files.size() && i < 8; ++i) {
            const auto& [wt, mtimeSec, filePath] = files[i];
            (void)wt;
            std::string key = "codex:" + pathToUtf8(filePath);
            std::string stem = pathToUtf8(filePath.stem());
            processFile(filePath, key, mtimeSec, [&, stem](std::string_view text, int64_t fileMtime) {
                std::vector<Session> res;
                if (auto s = parseCodexRolloutContent(text, "codex-" + stem, nowSec, fileMtime)) {
                    if (isSessionFreshAndLive(*s, kCliActiveGraceSec)) {
                        res.push_back(std::move(*s));
                    }
                }
                return res;
            });
        }
    }

    // 4. Gemini CLI 适配器（~/.gemini/tmp/*/chats/session-*.json 或 ~/.gemini/sessions/*.json，需本机 gemini 进程存活）
    if (cfg.geminiCli && !paths.geminiDir.empty() && probe.isAgentRunning(SessionOrigin::GeminiCli) &&
        std::filesystem::is_directory(paths.geminiDir, ec)) {
        std::vector<std::tuple<std::filesystem::file_time_type, int64_t, std::filesystem::path>> files;
        auto collectGemini = [&](const std::filesystem::path& dir) {
            safeRecursiveWalk(dir, [&](const std::filesystem::directory_entry& entry) {
                std::error_code entryEc;
                if (!entry.is_regular_file(entryEc) || entryEc) return true;
                auto fn = pathToUtf8(entry.path().filename());
                if (fn.ends_with(".json") && (fn.starts_with("session-") || dir.filename() == "sessions")) {
                    auto wt = entry.last_write_time(entryEc);
                    if (entryEc) return true;
                    const int64_t mtimeSec = fileTimeToUnixSec(wt);
                    if (computeFileAgeSec(mtimeSec, nowSec, realNowSec) > kCliActiveGraceSec) return true;
                    files.emplace_back(wt, mtimeSec, entry.path());
                    if (files.size() >= 64) return false;
                }
                return true;
            });
        };
        collectGemini(paths.geminiDir / "tmp");
        collectGemini(paths.geminiDir / "sessions");
        std::sort(files.begin(), files.end(),
                  [](const auto& a, const auto& b) { return std::get<0>(a) > std::get<0>(b); });
        for (size_t i = 0; i < files.size() && i < 8; ++i) {
            const auto& [wt, mtimeSec, filePath] = files[i];
            (void)wt;
            std::string key = "gemini:" + pathToUtf8(filePath);
            std::string stem = pathToUtf8(filePath.stem());
            processFile(filePath, key, mtimeSec, [&, stem](std::string_view text, int64_t fileMtime) {
                std::vector<Session> res;
                if (auto s = parseGeminiSessionContent(text, "gemini-" + stem, nowSec, fileMtime)) {
                    if (isSessionFreshAndLive(*s, kCliActiveGraceSec)) {
                        res.push_back(std::move(*s));
                    }
                }
                return res;
            });
        }
    }

    // 清理缓存中不再存在或已过期的文件时间戳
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
    auto batch = collectScanBatch(config_, paths, nowSec, fileStamps_, processLivenessProbe_.get());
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

void SessionScanWorker::setProcessLivenessProbe(std::shared_ptr<IProcessLivenessProbe> probe) {
    {
        std::scoped_lock lock(controlLock_);
        processProbe_ = std::move(probe);
        configDirty_ = true;
        if (config_.enabled) refreshRequested_ = true;
    }
    cv_.notify_one();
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
        std::shared_ptr<IProcessLivenessProbe> probeSnapshot;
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
            probeSnapshot = processProbe_;
        }

        if (resetCache) workerStamps.clear();
        if (!cfgSnapshot.enabled) continue;

        const int64_t nowUnixSec = currentUnixSec();
        ScanBatch batch{};
        try {
            batch = customScanner
                        ? customScanner(cfgSnapshot, pathsSnapshot, nowUnixSec, workerStamps)
                        : collectScanBatch(cfgSnapshot, pathsSnapshot, nowUnixSec, workerStamps, probeSnapshot.get());
        } catch (...) {
            continue;
        }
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
        if (orig.dismissed || orig.status == SessionStatus::Idle) continue;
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
