#pragma once

#include <algorithm>
#include <cctype>
#include <cstdint>
#include <deque>
#include <mutex>
#include <optional>
#include <sstream>
#include <string>
#include <string_view>
#include <vector>

namespace island::diagnostics {

enum class ErrorCategory {
    Config,
    Hotkey,
    Widget,
    Ipc,
    Audio,
    Storage,
    Runtime,
};

inline std::string_view categoryToString(ErrorCategory cat) noexcept {
    switch (cat) {
    case ErrorCategory::Config:  return "config";
    case ErrorCategory::Hotkey:  return "hotkey";
    case ErrorCategory::Widget:  return "widget";
    case ErrorCategory::Ipc:     return "ipc";
    case ErrorCategory::Audio:   return "audio";
    case ErrorCategory::Storage: return "storage";
    case ErrorCategory::Runtime: return "runtime";
    }
    return "runtime";
}

// Truncates a UTF-8 string to at most maxBytes without splitting a multi-byte sequence.
inline std::string truncateUtf8Safe(std::string_view input, std::size_t maxBytes) {
    if (input.size() <= maxBytes) return std::string(input);
    if (maxBytes == 0) return {};
    std::size_t cut = maxBytes;
    while (cut > 0 && (static_cast<unsigned char>(input[cut]) & 0xC0u) == 0x80u) {
        --cut;
    }
    if (cut == 0) return {};
    // Verify the leading byte at cut-1 doesn't start a multi-byte char extending past maxBytes.
    std::size_t lead = cut - 1;
    while (lead > 0 && (static_cast<unsigned char>(input[lead]) & 0xC0u) == 0x80u) {
        --lead;
    }
    const unsigned char b = static_cast<unsigned char>(input[lead]);
    std::size_t seqLen = 1;
    if ((b & 0x80u) == 0x00u) seqLen = 1;
    else if ((b & 0xE0u) == 0xC0u) seqLen = 2;
    else if ((b & 0xF0u) == 0xE0u) seqLen = 3;
    else if ((b & 0xF8u) == 0xF0u) seqLen = 4;
    if (lead + seqLen > maxBytes) {
        cut = lead;
    }
    return std::string(input.substr(0, cut));
}

inline std::string toLowerAscii(std::string_view s) {
    std::string out;
    out.reserve(s.size());
    for (unsigned char ch : s) {
        out.push_back(static_cast<char>(std::tolower(ch)));
    }
    return out;
}

inline bool isSensitiveKey(std::string_view key) {
    const std::string lower = toLowerAscii(key);
    static constexpr std::string_view kSensitiveTokens[] = {
        "token", "secret", "password", "passwd", "cookie", "apikey", "api_key",
        "authorization", "bearer", "credential", "private_key", "privatekey",
        "access_key", "accesskey", "session_key", "sessionkey", "refresh_token",
        "webhook", "email", "imap", "smtp", "auth", "phone", "sessionid"
    };
    for (std::string_view tok : kSensitiveTokens) {
        if (lower.find(tok) != std::string::npos) return true;
    }
    return false;
}

namespace detail {

inline bool isTokenChar(char ch) noexcept {
    const unsigned char c = static_cast<unsigned char>(ch);
    return std::isalnum(c) != 0 || c == '-' || c == '_' || c == '.' || c == '+' || c == '/' || c == '=';
}

inline bool isEmailChar(char ch) noexcept {
    const unsigned char c = static_cast<unsigned char>(ch);
    return std::isalnum(c) != 0 || c == '.' || c == '_' || c == '%' || c == '+' || c == '-';
}

inline bool matchPrefixIgnoreCase(std::string_view text, std::size_t pos, std::string_view prefix) noexcept {
    if (pos + prefix.size() > text.size()) return false;
    for (std::size_t i = 0; i < prefix.size(); ++i) {
        if (std::tolower(static_cast<unsigned char>(text[pos + i])) !=
            std::tolower(static_cast<unsigned char>(prefix[i]))) {
            return false;
        }
    }
    return true;
}

inline std::string redactWindowsUserPaths(std::string_view input) {
    std::string out;
    out.reserve(input.size());
    std::size_t i = 0;
    while (i < input.size()) {
        if (matchPrefixIgnoreCase(input, i, "\\users\\") || matchPrefixIgnoreCase(input, i, "/users/")) {
            const char sep = input[i];
            out.append(input.substr(i, 7));
            i += 7;
            std::size_t userEnd = i;
            while (userEnd < input.size() && input[userEnd] != '\\' && input[userEnd] != '/' &&
                   input[userEnd] != '"' && input[userEnd] != '\'' && !std::isspace(static_cast<unsigned char>(input[userEnd]))) {
                ++userEnd;
            }
            if (userEnd > i) {
                const std::string_view user = input.substr(i, userEnd - i);
                if (user != "[REDACTED]" && user != "Public" && user != "Default") {
                    out.append("[REDACTED]");
                } else {
                    out.append(user);
                }
                i = userEnd;
            }
            (void)sep;
            continue;
        }
        out.push_back(input[i++]);
    }
    return out;
}

inline std::string redactBearerAndPrefixes(std::string_view input) {
    std::string out;
    out.reserve(input.size());
    std::size_t i = 0;
    while (i < input.size()) {
        if (matchPrefixIgnoreCase(input, i, "bearer ")) {
            out.append("Bearer [REDACTED]");
            i += 7;
            while (i < input.size() && input[i] == ' ') ++i;
            while (i < input.size() && isTokenChar(input[i])) ++i;
            continue;
        }
        bool matchedKeyPrefix = false;
        static constexpr std::string_view kKeyPrefixes[] = {
            "sk-", "ghp_", "gho_", "ghu_", "ghs_", "ghr_", "AIza", "xoxb-", "xoxp-"
        };
        for (std::string_view pfx : kKeyPrefixes) {
            if (i + pfx.size() + 6 <= input.size() && input.substr(i, pfx.size()) == pfx) {
                std::size_t end = i + pfx.size();
                while (end < input.size() && isTokenChar(input[end])) ++end;
                if (end - i >= pfx.size() + 6) {
                    out.append("[REDACTED_KEY]");
                    i = end;
                    matchedKeyPrefix = true;
                    break;
                }
            }
        }
        if (matchedKeyPrefix) continue;
        out.push_back(input[i++]);
    }
    return out;
}

inline std::string redactKeyValueSecrets(std::string_view input) {
    static constexpr std::string_view kKeys[] = {
        "password", "passwd", "token", "secret", "cookie", "apikey", "api_key", "authorization", "access_key"
    };
    std::string out;
    out.reserve(input.size());
    std::size_t i = 0;
    while (i < input.size()) {
        bool matched = false;
        for (std::string_view key : kKeys) {
            if (matchPrefixIgnoreCase(input, i, key)) {
                const bool boundaryBefore = (i == 0) || !std::isalnum(static_cast<unsigned char>(input[i - 1]));
                std::size_t after = i + key.size();
                // JSON keys are quoted: {"password":"secret"} / {"token": "abc"}.
                if (after < input.size() && (input[after] == '"' || input[after] == '\'')) {
                    ++after;
                }
                while (after < input.size() && (input[after] == ' ' || input[after] == '\t')) {
                    ++after;
                }
                if (boundaryBefore && after < input.size() && (input[after] == '=' || input[after] == ':')) {
                    const char delim = input[after];
                    out.append(input.substr(i, after - i));
                    out.push_back(delim);
                    ++after;
                    while (after < input.size() && (input[after] == ' ' || input[after] == '\t')) {
                        out.push_back(input[after]);
                        ++after;
                    }
                    if (after < input.size() && (input[after] == '"' || input[after] == '\'')) {
                        const char quote = input[after++];
                        out.push_back(quote);
                        while (after < input.size() && input[after] != quote) ++after;
                        out.append("[REDACTED]");
                        if (after < input.size() && input[after] == quote) {
                            out.push_back(quote);
                            ++after;
                        }
                    } else {
                        while (after < input.size() && !std::isspace(static_cast<unsigned char>(input[after])) &&
                               input[after] != '&' && input[after] != ';' && input[after] != ',' && input[after] != '}') {
                            ++after;
                        }
                        out.append("[REDACTED]");
                    }
                    i = after;
                    matched = true;
                    break;
                }
            }
        }
        if (!matched) {
            out.push_back(input[i++]);
        }
    }
    return out;
}

inline std::string redactEmails(std::string_view input) {
    std::string out;
    out.reserve(input.size());
    std::size_t i = 0;
    while (i < input.size()) {
        if (input[i] == '@' && !out.empty() && isEmailChar(out.back())) {
            std::size_t localStart = out.size();
            while (localStart > 0 && isEmailChar(out[localStart - 1])) --localStart;
            std::size_t domEnd = i + 1;
            bool hasDot = false;
            while (domEnd < input.size() && (std::isalnum(static_cast<unsigned char>(input[domEnd])) || input[domEnd] == '.' || input[domEnd] == '-')) {
                if (input[domEnd] == '.') hasDot = true;
                ++domEnd;
            }
            if (hasDot && domEnd > i + 3 && localStart < out.size()) {
                out.resize(localStart);
                out.append("[REDACTED_EMAIL]");
                i = domEnd;
                continue;
            }
        }
        out.push_back(input[i++]);
    }
    return out;
}

} // namespace detail

inline std::string redactSensitiveText(std::string_view input, std::size_t maxBytes = 1024) {
    std::string s = detail::redactBearerAndPrefixes(input);
    s = detail::redactKeyValueSecrets(s);
    s = detail::redactEmails(s);
    s = detail::redactWindowsUserPaths(s);
    return truncateUtf8Safe(s, maxBytes);
}

struct ErrorRecord {
    std::uint64_t seq = 0;
    std::int64_t timestampMs = 0;
    ErrorCategory category = ErrorCategory::Runtime;
    std::string code;
    std::string message;
    std::string context;
};

struct ErrorRingSnapshot {
    std::size_t capacity = 64;
    std::uint64_t totalRecorded = 0;
    std::uint64_t droppedCount = 0;
    std::vector<ErrorRecord> entries;
};

class ErrorRingBuffer {
public:
    explicit ErrorRingBuffer(std::size_t capacity = 64) noexcept
        : capacity_(std::clamp<std::size_t>(capacity, 1, 1024)) {}

    std::uint64_t push(
        ErrorCategory category,
        std::string_view code,
        std::string_view message,
        std::string_view context,
        std::int64_t timestampMs) {
        std::lock_guard lk(mu_);
        ErrorRecord rec{};
        rec.seq = ++nextSeq_;
        rec.timestampMs = timestampMs;
        rec.category = category;
        rec.code = truncateUtf8Safe(code.empty() ? std::string_view("UNKNOWN_ERROR") : code, 64);
        rec.message = redactSensitiveText(message, 512);
        rec.context = redactSensitiveText(context, 256);

        if (entries_.size() >= capacity_) {
            entries_.pop_front();
            ++droppedCount_;
        }
        entries_.push_back(std::move(rec));
        ++totalRecorded_;
        return nextSeq_;
    }

    ErrorRingSnapshot snapshot() const {
        std::lock_guard lk(mu_);
        ErrorRingSnapshot out{};
        out.capacity = capacity_;
        out.totalRecorded = totalRecorded_;
        out.droppedCount = droppedCount_;
        out.entries.assign(entries_.begin(), entries_.end());
        return out;
    }

    std::optional<ErrorRecord> latest() const {
        std::lock_guard lk(mu_);
        if (entries_.empty()) return std::nullopt;
        return entries_.back();
    }

    std::size_t size() const {
        std::lock_guard lk(mu_);
        return entries_.size();
    }

    std::size_t capacity() const noexcept { return capacity_; }

    void clear() {
        std::lock_guard lk(mu_);
        entries_.clear();
    }

private:
    std::size_t capacity_ = 64;
    mutable std::mutex mu_;
    std::deque<ErrorRecord> entries_;
    std::uint64_t nextSeq_ = 0;
    std::uint64_t totalRecorded_ = 0;
    std::uint64_t droppedCount_ = 0;
};

inline std::string escapeJsonString(std::string_view s) {
    std::string out;
    out.reserve(s.size() + 8);
    for (unsigned char c : s) {
        switch (c) {
        case '"':  out += "\\\""; break;
        case '\\': out += "\\\\"; break;
        case '\b': out += "\\b"; break;
        case '\f': out += "\\f"; break;
        case '\n': out += "\\n"; break;
        case '\r': out += "\\r"; break;
        case '\t': out += "\\t"; break;
        default:
            if (c < 0x20u) {
                char buf[8];
                constexpr char hex[] = "0123456789abcdef";
                buf[0] = '\\'; buf[1] = 'u'; buf[2] = '0'; buf[3] = '0';
                buf[4] = hex[(c >> 4u) & 0x0Fu];
                buf[5] = hex[c & 0x0Fu];
                buf[6] = '\0';
                out += buf;
            } else {
                out.push_back(static_cast<char>(c));
            }
            break;
        }
    }
    return out;
}

struct DiagnosticsBundleData {
    std::string version = "5.6.4";
    std::uint32_t processId = 0;
    std::int64_t generatedAtMs = 0;
    std::string dataDirectory;
    bool taskbarMode = false;
    bool invalidSettings = false;
    std::string lastError;
    ErrorRingSnapshot errorRing;
    std::vector<std::pair<std::string, std::string>> configEntries;
    std::vector<std::string> logLines;
};

inline std::string serializeDiagnosticsJson(const DiagnosticsBundleData& data) {
    std::ostringstream os;
    os << "{\"schemaVersion\":2"
       << ",\"redacted\":true"
       << ",\"version\":\"" << escapeJsonString(data.version) << "\""
       << ",\"processId\":" << data.processId
       << ",\"generatedAtMs\":" << data.generatedAtMs
       << ",\"dataDirectory\":\"" << escapeJsonString(redactSensitiveText(data.dataDirectory, 512)) << "\""
       << ",\"taskbarMode\":" << (data.taskbarMode ? "true" : "false")
       << ",\"invalidSettings\":" << (data.invalidSettings ? "true" : "false")
       << ",\"lastError\":";
    if (data.lastError.empty()) {
        os << "null";
    } else {
        os << "\"" << escapeJsonString(redactSensitiveText(data.lastError, 512)) << "\"";
    }
    os << ",\"errorSummary\":{\"capacity\":" << data.errorRing.capacity
       << ",\"totalRecorded\":" << data.errorRing.totalRecorded
       << ",\"retainedCount\":" << data.errorRing.entries.size()
       << ",\"droppedCount\":" << data.errorRing.droppedCount << "}";

    os << ",\"recentErrors\":[";
    for (std::size_t i = 0; i < data.errorRing.entries.size(); ++i) {
        const auto& e = data.errorRing.entries[i];
        if (i > 0) os << ",";
        os << "{\"seq\":" << e.seq
           << ",\"timestampMs\":" << e.timestampMs
           << ",\"category\":\"" << categoryToString(e.category) << "\""
           << ",\"code\":\"" << escapeJsonString(e.code) << "\""
           << ",\"message\":\"" << escapeJsonString(e.message) << "\""
           << ",\"context\":\"" << escapeJsonString(e.context) << "\"}";
    }
    os << "]";

    os << ",\"configSnapshot\":{";
    bool firstCfg = true;
    for (const auto& [k, v] : data.configEntries) {
        if (!firstCfg) os << ",";
        firstCfg = false;
        const std::string safeVal = isSensitiveKey(k) ? std::string("[REDACTED]") : redactSensitiveText(v, 256);
        os << "\"" << escapeJsonString(k) << "\":\"" << escapeJsonString(safeVal) << "\"";
    }
    os << "}";

    os << ",\"logSummary\":[";
    for (std::size_t i = 0; i < data.logLines.size(); ++i) {
        if (i > 0) os << ",";
        os << "\"" << escapeJsonString(redactSensitiveText(data.logLines[i], 512)) << "\"";
    }
    os << "]}";
    return os.str();
}

} // namespace island::diagnostics
