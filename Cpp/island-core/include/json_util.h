#pragma once

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace island::json_util {

inline void appendJsonString(std::string& out, std::string_view s) {
    out.push_back('"');
    for (unsigned char c : s) {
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
                static constexpr char kHex[] = "0123456789abcdef";
                out += "\\u00";
                out.push_back(kHex[(c >> 4) & 0xFu]);
                out.push_back(kHex[c & 0xFu]);
            } else {
                out.push_back(static_cast<char>(c));
            }
            break;
        }
    }
    out.push_back('"');
}

inline std::string escapeJsonString(std::string_view s) {
    std::string out;
    out.reserve(s.size() + 2);
    appendJsonString(out, s);
    return out;
}

namespace detail {

inline bool isJsonWs(char c) noexcept {
    return c == ' ' || c == '\t' || c == '\r' || c == '\n';
}

inline void appendUtf8(std::string& out, uint32_t cp) {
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

inline std::optional<uint32_t> parseHex4(std::string_view src, size_t& pos) noexcept {
    if (pos + 4 > src.size()) return std::nullopt;
    uint32_t val = 0;
    for (int i = 0; i < 4; ++i) {
        const char h = src[pos++];
        val <<= 4;
        if (h >= '0' && h <= '9') {
            val |= static_cast<uint32_t>(h - '0');
        } else if (h >= 'a' && h <= 'f') {
            val |= static_cast<uint32_t>(h - 'a' + 10);
        } else if (h >= 'A' && h <= 'F') {
            val |= static_cast<uint32_t>(h - 'A' + 10);
        } else {
            return std::nullopt;
        }
    }
    return val;
}

inline bool decodeJsonString(std::string_view src, size_t& pos, std::string& out, bool allowControlChars,
                             bool lenientEscapes) {
    if (pos >= src.size() || src[pos] != '"') return false;
    ++pos;
    out.clear();
    while (pos < src.size()) {
        const char c = src[pos++];
        if (c == '"') return true;
        if (!allowControlChars && static_cast<unsigned char>(c) < 0x20u) return false;
        if (c == '\\') {
            if (pos >= src.size()) return false;
            const char esc = src[pos++];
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
                const auto h1 = parseHex4(src, pos);
                if (!h1) return false;
                uint32_t cp = *h1;
                if (cp >= 0xD800u && cp <= 0xDBFFu && pos + 2 <= src.size() && src[pos] == '\\' &&
                    src[pos + 1] == 'u') {
                    const size_t saved = pos;
                    pos += 2;
                    const auto h2 = parseHex4(src, pos);
                    if (!h2) return false;
                    if (*h2 >= 0xDC00u && *h2 <= 0xDFFFu) {
                        cp = 0x10000u + (((cp - 0xD800u) << 10) | (*h2 - 0xDC00u));
                    } else {
                        pos = saved;
                    }
                }
                appendUtf8(out, cp);
                break;
            }
            default:
                if (lenientEscapes) {
                    out.push_back(esc);
                } else {
                    return false;
                }
                break;
            }
        } else {
            out.push_back(c);
        }
    }
    return false;
}

} // namespace detail

// Streaming cursor for lightweight lossless JSON scanning without building a full DOM.
struct JsonCursor {
    std::string_view src;
    size_t pos = 0;
    int maxDepth = 64;

    JsonCursor() = default;
    explicit JsonCursor(std::string_view text, size_t startPos = 0, int depthLimit = 64) noexcept
        : src(text), pos(startPos), maxDepth(depthLimit) {
        skipLeadingBom();
    }

    void skipLeadingBom() noexcept {
        if (pos == 0 && src.size() >= 3 && static_cast<unsigned char>(src[0]) == 0xEFu &&
            static_cast<unsigned char>(src[1]) == 0xBBu && static_cast<unsigned char>(src[2]) == 0xBFu) {
            pos = 3;
        }
    }

    void skipWs() noexcept {
        skipLeadingBom();
        while (pos < src.size() && detail::isJsonWs(src[pos])) {
            ++pos;
        }
    }

    bool consume(char ch) noexcept {
        skipWs();
        if (pos < src.size() && src[pos] == ch) {
            ++pos;
            return true;
        }
        return false;
    }

    bool parseString(std::string& out) {
        skipWs();
        return detail::decodeJsonString(src, pos, out, true, false);
    }

    bool parseBool(bool& out) noexcept {
        skipWs();
        if (src.substr(pos).starts_with("true")) {
            pos += 4;
            out = true;
            return true;
        }
        if (src.substr(pos).starts_with("false")) {
            pos += 5;
            out = false;
            return true;
        }
        return false;
    }

    bool parseInt64(int64_t& out) {
        skipWs();
        const size_t start = pos;
        if (pos < src.size() && src[pos] == '-') ++pos;
        if (pos >= src.size() || !std::isdigit(static_cast<unsigned char>(src[pos]))) {
            pos = start;
            return false;
        }
        while (pos < src.size() && std::isdigit(static_cast<unsigned char>(src[pos]))) {
            ++pos;
        }
        if (pos < src.size() && (src[pos] == '.' || src[pos] == 'e' || src[pos] == 'E')) {
            while (pos < src.size() && (std::isdigit(static_cast<unsigned char>(src[pos])) || src[pos] == '.' ||
                                        src[pos] == 'e' || src[pos] == 'E' || src[pos] == '+' || src[pos] == '-')) {
                ++pos;
            }
            try {
                const double d = std::stod(std::string(src.substr(start, pos - start)));
                if (!std::isfinite(d)) {
                    pos = start;
                    return false;
                }
                out = static_cast<int64_t>(std::llround(d));
                return true;
            } catch (...) {
                pos = start;
                return false;
            }
        }
        try {
            out = std::stoll(std::string(src.substr(start, pos - start)));
            return true;
        } catch (...) {
            pos = start;
            return false;
        }
    }

    bool parseUint64(uint64_t& out) noexcept {
        skipWs();
        if (pos >= src.size() || src[pos] < '0' || src[pos] > '9') return false;
        uint64_t val = 0;
        while (pos < src.size() && src[pos] >= '0' && src[pos] <= '9') {
            val = val * 10u + static_cast<uint64_t>(src[pos] - '0');
            ++pos;
        }
        out = val;
        return true;
    }

    bool parseInt(int& out) noexcept {
        skipWs();
        const size_t start = pos;
        bool neg = false;
        if (pos < src.size() && src[pos] == '-') {
            neg = true;
            ++pos;
        }
        if (pos >= src.size() || src[pos] < '0' || src[pos] > '9') {
            pos = start;
            return false;
        }
        int64_t val = 0;
        while (pos < src.size() && src[pos] >= '0' && src[pos] <= '9') {
            if (val < 1000000000LL) {
                val = val * 10 + (src[pos] - '0');
            }
            ++pos;
        }
        out = static_cast<int>(neg ? -val : val);
        return true;
    }

    bool skipValue(int depth = 0) {
        if (depth > maxDepth) return false;
        skipWs();
        if (pos >= src.size()) return false;
        const char c = src[pos];
        if (c == '"') {
            std::string dummy;
            return parseString(dummy);
        }
        if (c == '{') {
            ++pos;
            if (consume('}')) return true;
            while (pos < src.size()) {
                std::string key;
                if (!parseString(key) || !consume(':')) return false;
                if (!skipValue(depth + 1)) return false;
                if (consume('}')) return true;
                if (!consume(',')) return false;
            }
            return false;
        }
        if (c == '[') {
            ++pos;
            if (consume(']')) return true;
            while (pos < src.size()) {
                if (!skipValue(depth + 1)) return false;
                if (consume(']')) return true;
                if (!consume(',')) return false;
            }
            return false;
        }
        if (src.substr(pos).starts_with("true")) {
            pos += 4;
            return true;
        }
        if (src.substr(pos).starts_with("false")) {
            pos += 5;
            return true;
        }
        if (src.substr(pos).starts_with("null")) {
            pos += 4;
            return true;
        }
        if (c == '-' || (c >= '0' && c <= '9')) {
            if (c == '-') ++pos;
            if (pos >= src.size() || src[pos] < '0' || src[pos] > '9') return false;
            while (pos < src.size() && src[pos] >= '0' && src[pos] <= '9') {
                ++pos;
            }
            if (pos < src.size() && src[pos] == '.') {
                ++pos;
                if (pos >= src.size() || src[pos] < '0' || src[pos] > '9') return false;
                while (pos < src.size() && src[pos] >= '0' && src[pos] <= '9') {
                    ++pos;
                }
            }
            if (pos < src.size() && (src[pos] == 'e' || src[pos] == 'E')) {
                ++pos;
                if (pos < src.size() && (src[pos] == '+' || src[pos] == '-')) ++pos;
                if (pos >= src.size() || src[pos] < '0' || src[pos] > '9') return false;
                while (pos < src.size() && src[pos] >= '0' && src[pos] <= '9') {
                    ++pos;
                }
            }
            return true;
        }
        return false;
    }
};

// Lightweight DOM value preserving object key insertion order.
struct JsonValue {
    enum class Kind { Null, Bool, Number, String, Array, Object };

    Kind kind = Kind::Null;
    bool boolVal = false;
    double numVal = 0.0;
    std::string strVal;
    std::vector<JsonValue> arrVal;
    std::vector<std::pair<std::string, JsonValue>> objVal;

    JsonValue() noexcept;
    ~JsonValue() noexcept;
    JsonValue(const JsonValue&);
    JsonValue& operator=(const JsonValue&);
    JsonValue(JsonValue&&) noexcept;
    JsonValue& operator=(JsonValue&&) noexcept;

    [[nodiscard]] bool isNull() const noexcept { return kind == Kind::Null; }
    [[nodiscard]] bool isBool() const noexcept { return kind == Kind::Bool; }
    [[nodiscard]] bool isNumber() const noexcept { return kind == Kind::Number; }
    [[nodiscard]] bool isString() const noexcept { return kind == Kind::String; }
    [[nodiscard]] bool isArray() const noexcept { return kind == Kind::Array; }
    [[nodiscard]] bool isObject() const noexcept { return kind == Kind::Object; }

    [[nodiscard]] bool asBool() const noexcept { return isBool() ? boolVal : false; }
    [[nodiscard]] double asNumber() const noexcept { return isNumber() ? numVal : 0.0; }
    [[nodiscard]] const std::string& asString() const noexcept {
        static const std::string kEmpty;
        return isString() ? strVal : kEmpty;
    }
    [[nodiscard]] const std::vector<JsonValue>& asArray() const noexcept;
    [[nodiscard]] const std::vector<std::pair<std::string, JsonValue>>& asObject() const noexcept;

    static JsonValue makeNull();
    static JsonValue makeBool(bool b);
    static JsonValue makeNumber(double n);
    static JsonValue makeString(std::string s);
    static JsonValue makeArray();
    static JsonValue makeObject();

    [[nodiscard]] const JsonValue* find(std::string_view key) const noexcept;
    void set(std::string key, JsonValue val);
};

inline JsonValue::JsonValue() noexcept = default;
inline JsonValue::~JsonValue() noexcept = default;
inline JsonValue::JsonValue(const JsonValue&) = default;
inline JsonValue& JsonValue::operator=(const JsonValue&) = default;
inline JsonValue::JsonValue(JsonValue&&) noexcept = default;
inline JsonValue& JsonValue::operator=(JsonValue&&) noexcept = default;

inline const JsonValue* JsonValue::find(std::string_view key) const noexcept {
    if (kind != Kind::Object) return nullptr;
    for (const auto& [k, v] : objVal) {
        if (k == key) return &v;
    }
    return nullptr;
}

inline void JsonValue::set(std::string key, JsonValue val) {
    if (kind != Kind::Object) {
        kind = Kind::Object;
        objVal.clear();
    }
    for (auto& [k, v] : objVal) {
        if (k == key) {
            v = std::move(val);
            return;
        }
    }
    objVal.emplace_back(std::move(key), std::move(val));
}

inline const std::vector<JsonValue>& JsonValue::asArray() const noexcept {
    static const std::vector<JsonValue> kEmpty;
    return isArray() ? arrVal : kEmpty;
}

inline const std::vector<std::pair<std::string, JsonValue>>& JsonValue::asObject() const noexcept {
    static const std::vector<std::pair<std::string, JsonValue>> kEmpty;
    return isObject() ? objVal : kEmpty;
}

inline JsonValue JsonValue::makeNull() {
    return JsonValue{};
}

inline JsonValue JsonValue::makeBool(bool b) {
    JsonValue j;
    j.kind = Kind::Bool;
    j.boolVal = b;
    return j;
}

inline JsonValue JsonValue::makeNumber(double n) {
    JsonValue j;
    j.kind = Kind::Number;
    j.numVal = n;
    return j;
}

inline JsonValue JsonValue::makeString(std::string s) {
    JsonValue j;
    j.kind = Kind::String;
    j.strVal = std::move(s);
    return j;
}

inline JsonValue JsonValue::makeArray() {
    JsonValue j;
    j.kind = Kind::Array;
    return j;
}

inline JsonValue JsonValue::makeObject() {
    JsonValue j;
    j.kind = Kind::Object;
    return j;
}

struct ParseOptions {
    int maxDepth = 32;
    bool stripBom = false;
    bool requireEof = true;
    bool allowControlCharsInString = false;
    bool lenientEscapes = false;
};

namespace detail {

class DomParser {
public:
    DomParser(std::string_view src, ParseOptions opts) noexcept : src_(src), opts_(opts) {
        if (opts_.stripBom && src_.size() >= 3 && static_cast<unsigned char>(src_[0]) == 0xEFu &&
            static_cast<unsigned char>(src_[1]) == 0xBBu && static_cast<unsigned char>(src_[2]) == 0xBFu) {
            pos_ = 3;
        }
    }

    std::optional<JsonValue> parse() {
        skipWs();
        auto val = parseValue(0);
        if (!val) return std::nullopt;
        skipWs();
        if (opts_.requireEof && pos_ != src_.size()) return std::nullopt;
        return val;
    }

private:
    std::string_view src_;
    size_t pos_ = 0;
    ParseOptions opts_;

    void skipWs() noexcept {
        while (pos_ < src_.size() && isJsonWs(src_[pos_])) {
            ++pos_;
        }
    }

    std::optional<JsonValue> parseValue(int depth) {
        if (depth > opts_.maxDepth || pos_ >= src_.size()) return std::nullopt;
        skipWs();
        if (pos_ >= src_.size()) return std::nullopt;
        const char c = src_[pos_];
        if (c == '{') return parseObject(depth + 1);
        if (c == '[') return parseArray(depth + 1);
        if (c == '"') {
            std::string s;
            if (!decodeJsonString(src_, pos_, s, opts_.allowControlCharsInString, opts_.lenientEscapes)) {
                return std::nullopt;
            }
            return JsonValue::makeString(std::move(s));
        }
        if (c == 't' && src_.substr(pos_, 4) == "true") {
            pos_ += 4;
            return JsonValue::makeBool(true);
        }
        if (c == 'f' && src_.substr(pos_, 5) == "false") {
            pos_ += 5;
            return JsonValue::makeBool(false);
        }
        if (c == 'n' && src_.substr(pos_, 4) == "null") {
            pos_ += 4;
            return JsonValue::makeNull();
        }
        if (c == '-' || (c >= '0' && c <= '9')) {
            return parseNumber();
        }
        return std::nullopt;
    }

    std::optional<JsonValue> parseNumber() {
        const size_t start = pos_;
        if (src_[pos_] == '-') ++pos_;
        if (pos_ >= src_.size() || !std::isdigit(static_cast<unsigned char>(src_[pos_]))) return std::nullopt;
        while (pos_ < src_.size() && std::isdigit(static_cast<unsigned char>(src_[pos_]))) {
            ++pos_;
        }
        if (pos_ < src_.size() && src_[pos_] == '.') {
            ++pos_;
            if (pos_ >= src_.size() || !std::isdigit(static_cast<unsigned char>(src_[pos_]))) return std::nullopt;
            while (pos_ < src_.size() && std::isdigit(static_cast<unsigned char>(src_[pos_]))) {
                ++pos_;
            }
        }
        if (pos_ < src_.size() && (src_[pos_] == 'e' || src_[pos_] == 'E')) {
            ++pos_;
            if (pos_ < src_.size() && (src_[pos_] == '+' || src_[pos_] == '-')) ++pos_;
            if (pos_ >= src_.size() || !std::isdigit(static_cast<unsigned char>(src_[pos_]))) return std::nullopt;
            while (pos_ < src_.size() && std::isdigit(static_cast<unsigned char>(src_[pos_]))) {
                ++pos_;
            }
        }
        try {
            const double val = std::stod(std::string(src_.substr(start, pos_ - start)));
            if (!std::isfinite(val)) return std::nullopt;
            return JsonValue::makeNumber(val);
        } catch (...) {
            return std::nullopt;
        }
    }

    std::optional<JsonValue> parseArray(int depth) {
        ++pos_; // '['
        JsonValue arr = JsonValue::makeArray();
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

    std::optional<JsonValue> parseObject(int depth) {
        ++pos_; // '{'
        JsonValue obj = JsonValue::makeObject();
        skipWs();
        if (pos_ < src_.size() && src_[pos_] == '}') {
            ++pos_;
            return obj;
        }
        while (pos_ < src_.size()) {
            skipWs();
            std::string key;
            if (!decodeJsonString(src_, pos_, key, opts_.allowControlCharsInString, opts_.lenientEscapes)) {
                return std::nullopt;
            }
            skipWs();
            if (pos_ >= src_.size() || src_[pos_] != ':') return std::nullopt;
            ++pos_;
            auto val = parseValue(depth);
            if (!val) return std::nullopt;
            obj.set(std::move(key), std::move(*val));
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

} // namespace detail

inline std::optional<JsonValue> parseJson(std::string_view src, ParseOptions opts = {}) {
    detail::DomParser parser(src, opts);
    return parser.parse();
}

inline bool parseJson(std::string_view src, JsonValue& out, ParseOptions opts = {}) {
    auto parsed = parseJson(src, opts);
    if (!parsed) return false;
    out = std::move(*parsed);
    return true;
}

} // namespace island::json_util
