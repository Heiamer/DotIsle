#include "cc/json.h"

#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <iomanip>
#include <sstream>
#include <unordered_map>

namespace dotisle::cc {

namespace {

class Parser {
public:
    explicit Parser(std::string_view src) : src_(src) {
        if (src_.size() >= 3 && static_cast<unsigned char>(src_[0]) == 0xEF &&
            static_cast<unsigned char>(src_[1]) == 0xBB && static_cast<unsigned char>(src_[2]) == 0xBF) {
            pos_ = 3;
        }
    }

    std::optional<JsonValue> parseRoot() {
        skipWs();
        auto val = parseValue();
        if (!val) return std::nullopt;
        skipWs();
        if (pos_ != src_.size()) return std::nullopt;
        return val;
    }

private:
    std::string_view src_;
    std::size_t pos_ = 0;
    std::size_t depth_ = 0;

    void skipWs() {
        while (pos_ < src_.size()) {
            const char c = src_[pos_];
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

    std::optional<JsonValue> parseValue() {
        skipWs();
        if (pos_ >= src_.size()) return std::nullopt;
        const char c = src_[pos_];
        if (c == '{') return parseObject();
        if (c == '[') return parseArray();
        if (c == '"') {
            auto s = parseString();
            if (!s) return std::nullopt;
            return JsonValue(std::move(*s));
        }
        if (c == 't' && src_.substr(pos_, 4) == "true") {
            pos_ += 4;
            return JsonValue(true);
        }
        if (c == 'f' && src_.substr(pos_, 5) == "false") {
            pos_ += 5;
            return JsonValue(false);
        }
        if (c == 'n' && src_.substr(pos_, 4) == "null") {
            pos_ += 4;
            return JsonValue(nullptr);
        }
        if (c == '-' || (c >= '0' && c <= '9')) {
            return parseNumber();
        }
        return std::nullopt;
    }

    static void appendUtf8(std::string& out, uint32_t cp) {
        if (cp <= 0x7F) {
            out.push_back(static_cast<char>(cp));
        } else if (cp <= 0x7FF) {
            out.push_back(static_cast<char>(0xC0 | (cp >> 6)));
            out.push_back(static_cast<char>(0x80 | (cp & 0x3F)));
        } else if (cp <= 0xFFFF) {
            out.push_back(static_cast<char>(0xE0 | (cp >> 12)));
            out.push_back(static_cast<char>(0x80 | ((cp >> 6) & 0x3F)));
            out.push_back(static_cast<char>(0x80 | (cp & 0x3F)));
        } else if (cp <= 0x10FFFF) {
            out.push_back(static_cast<char>(0xF0 | (cp >> 18)));
            out.push_back(static_cast<char>(0x80 | ((cp >> 12) & 0x3F)));
            out.push_back(static_cast<char>(0x80 | ((cp >> 6) & 0x3F)));
            out.push_back(static_cast<char>(0x80 | (cp & 0x3F)));
        }
    }

    std::optional<uint32_t> parseHex4() {
        if (pos_ + 4 > src_.size()) return std::nullopt;
        uint32_t value = 0;
        for (int i = 0; i < 4; ++i) {
            const char c = src_[pos_++];
            value <<= 4;
            if (c >= '0' && c <= '9')
                value |= static_cast<uint32_t>(c - '0');
            else if (c >= 'a' && c <= 'f')
                value |= static_cast<uint32_t>(10 + (c - 'a'));
            else if (c >= 'A' && c <= 'F')
                value |= static_cast<uint32_t>(10 + (c - 'A'));
            else
                return std::nullopt;
        }
        return value;
    }

    std::optional<std::string> parseString() {
        if (!consume('"')) return std::nullopt;
        std::string out;
        while (pos_ < src_.size()) {
            const char c = src_[pos_++];
            if (c == '"') return out;
            if (c == '\\') {
                if (pos_ >= src_.size()) return std::nullopt;
                const char esc = src_[pos_++];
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
                    auto u1 = parseHex4();
                    if (!u1) return std::nullopt;
                    uint32_t cp = *u1;
                    if (cp >= 0xD800 && cp <= 0xDBFF) {
                        if (pos_ + 2 <= src_.size() && src_[pos_] == '\\' && src_[pos_ + 1] == 'u') {
                            pos_ += 2;
                            auto u2 = parseHex4();
                            if (!u2 || *u2 < 0xDC00 || *u2 > 0xDFFF) return std::nullopt;
                            cp = 0x10000 + (((cp - 0xD800) << 10) | (*u2 - 0xDC00));
                        } else {
                            return std::nullopt;
                        }
                    }
                    appendUtf8(out, cp);
                    break;
                }
                default:
                    return std::nullopt;
                }
            } else if (static_cast<unsigned char>(c) < 0x20) {
                return std::nullopt;
            } else {
                out.push_back(c);
            }
        }
        return std::nullopt;
    }

    std::optional<JsonValue> parseNumber() {
        const std::size_t start = pos_;
        if (src_[pos_] == '-') ++pos_;
        if (pos_ >= src_.size()) return std::nullopt;
        if (src_[pos_] == '0') {
            ++pos_;
        } else if (src_[pos_] >= '1' && src_[pos_] <= '9') {
            while (pos_ < src_.size() && src_[pos_] >= '0' && src_[pos_] <= '9')
                ++pos_;
        } else {
            return std::nullopt;
        }
        if (pos_ < src_.size() && src_[pos_] == '.') {
            ++pos_;
            if (pos_ >= src_.size() || src_[pos_] < '0' || src_[pos_] > '9') return std::nullopt;
            while (pos_ < src_.size() && src_[pos_] >= '0' && src_[pos_] <= '9')
                ++pos_;
        }
        if (pos_ < src_.size() && (src_[pos_] == 'e' || src_[pos_] == 'E')) {
            ++pos_;
            if (pos_ < src_.size() && (src_[pos_] == '+' || src_[pos_] == '-')) ++pos_;
            if (pos_ >= src_.size() || src_[pos_] < '0' || src_[pos_] > '9') return std::nullopt;
            while (pos_ < src_.size() && src_[pos_] >= '0' && src_[pos_] <= '9')
                ++pos_;
        }
        const std::string token(src_.substr(start, pos_ - start));
        char* endPtr = nullptr;
        const double value = std::strtod(token.c_str(), &endPtr);
        if (!endPtr || *endPtr != '\0' || !std::isfinite(value)) return std::nullopt;
        return JsonValue(value);
    }

    std::optional<JsonValue> parseArray() {
        if (depth_ >= kMaxJsonDepth) return std::nullopt;
        if (!consume('[')) return std::nullopt;
        ++depth_;
        struct DepthGuard {
            std::size_t& depth;
            ~DepthGuard() { --depth; }
        } guard{depth_};
        JsonArray arr;
        skipWs();
        if (consume(']')) return JsonValue(std::move(arr));
        while (true) {
            auto item = parseValue();
            if (!item) return std::nullopt;
            arr.push_back(std::move(*item));
            skipWs();
            if (consume(']')) return JsonValue(std::move(arr));
            if (!consume(',')) return std::nullopt;
        }
    }

    std::optional<JsonValue> parseObject() {
        if (depth_ >= kMaxJsonDepth) return std::nullopt;
        if (!consume('{')) return std::nullopt;
        ++depth_;
        struct DepthGuard {
            std::size_t& depth;
            ~DepthGuard() { --depth; }
        } guard{depth_};
        JsonObject obj;
        std::unordered_map<std::string, std::size_t> keyIndex;
        skipWs();
        if (consume('}')) return JsonValue(std::move(obj));
        while (true) {
            skipWs();
            auto key = parseString();
            if (!key) return std::nullopt;
            skipWs();
            if (!consume(':')) return std::nullopt;
            auto val = parseValue();
            if (!val) return std::nullopt;
            auto [it, inserted] = keyIndex.emplace(*key, obj.size());
            if (!inserted) {
                obj[it->second].second = std::move(*val);
            } else {
                obj.emplace_back(std::move(*key), std::move(*val));
            }
            skipWs();
            if (consume('}')) return JsonValue(std::move(obj));
            if (!consume(',')) return std::nullopt;
        }
    }
};

void escapeString(std::string& out, std::string_view text) {
    out.push_back('"');
    for (unsigned char c : text) {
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
            if (c < 0x20) {
                char buf[8];
                std::snprintf(buf, sizeof(buf), "\\u%04x", static_cast<unsigned>(c));
                out += buf;
            } else {
                out.push_back(static_cast<char>(c));
            }
            break;
        }
    }
    out.push_back('"');
}

void writeJson(std::string& out, const JsonValue& value, bool pretty, int indent) {
    if (value.isNull()) {
        out += "null";
        return;
    }
    if (value.isBool()) {
        out += value.asBool() ? "true" : "false";
        return;
    }
    if (value.isNumber()) {
        const double v = value.asNumber();
        if (!std::isfinite(v)) {
            out += "0";
            return;
        }
        const double rounded = std::round(v);
        if (std::abs(v - rounded) < 1e-9 && std::abs(rounded) < 9007199254740992.0) {
            out += std::to_string(static_cast<long long>(rounded));
        } else {
            std::ostringstream oss;
            oss << std::setprecision(15) << v;
            out += oss.str();
        }
        return;
    }
    if (value.isString()) {
        escapeString(out, value.asString());
        return;
    }
    if (value.isArray()) {
        const auto& arr = value.asArray();
        out.push_back('[');
        if (!arr.empty()) {
            for (std::size_t i = 0; i < arr.size(); ++i) {
                if (i > 0) out.push_back(',');
                if (pretty) {
                    out.push_back('\n');
                    out.append(static_cast<std::size_t>(indent + 2), ' ');
                }
                writeJson(out, arr[i], pretty, indent + 2);
            }
            if (pretty) {
                out.push_back('\n');
                out.append(static_cast<std::size_t>(indent), ' ');
            }
        }
        out.push_back(']');
        return;
    }
    const auto& obj = value.asObject();
    out.push_back('{');
    if (!obj.empty()) {
        for (std::size_t i = 0; i < obj.size(); ++i) {
            if (i > 0) out.push_back(',');
            if (pretty) {
                out.push_back('\n');
                out.append(static_cast<std::size_t>(indent + 2), ' ');
            }
            escapeString(out, obj[i].first);
            out += pretty ? ": " : ":";
            writeJson(out, obj[i].second, pretty, indent + 2);
        }
        if (pretty) {
            out.push_back('\n');
            out.append(static_cast<std::size_t>(indent), ' ');
        }
    }
    out.push_back('}');
}

} // namespace

std::optional<JsonValue> parseJson(std::string_view input) {
    Parser parser(input);
    return parser.parseRoot();
}

std::string stringifyJson(const JsonValue& value, bool pretty, int indent) {
    std::string out;
    writeJson(out, value, pretty, indent);
    return out;
}

} // namespace dotisle::cc
