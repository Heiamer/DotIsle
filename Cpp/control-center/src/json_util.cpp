#include "center/json_util.h"
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <sstream>

namespace dotisle::center::json {

namespace {

void appendUtf8(std::string& out, uint32_t cp) {
    if (cp <= 0x7Fu) {
        out.push_back(static_cast<char>(cp));
    } else if (cp <= 0x7FFu) {
        out.push_back(static_cast<char>(0xC0u | ((cp >> 6) & 0x1Fu)));
        out.push_back(static_cast<char>(0x80u | (cp & 0x3Fu)));
    } else if (cp <= 0xFFFFu) {
        out.push_back(static_cast<char>(0xE0u | ((cp >> 12) & 0x0Fu)));
        out.push_back(static_cast<char>(0x80u | ((cp >> 6) & 0x3Fu)));
        out.push_back(static_cast<char>(0x80u | (cp & 0x3Fu)));
    } else if (cp <= 0x10FFFFu) {
        out.push_back(static_cast<char>(0xF0u | ((cp >> 18) & 0x07u)));
        out.push_back(static_cast<char>(0x80u | ((cp >> 12) & 0x3Fu)));
        out.push_back(static_cast<char>(0x80u | ((cp >> 6) & 0x3Fu)));
        out.push_back(static_cast<char>(0x80u | (cp & 0x3Fu)));
    }
}

class Parser {
public:
    explicit Parser(std::string_view src) : src_(src) {}

    std::optional<Value> run(std::string* err) {
        skipWs();
        auto val = parseValue(0);
        if (!val) {
            if (err) *err = error_;
            return std::nullopt;
        }
        skipWs();
        if (pos_ != src_.size()) {
            if (err) *err = "trailing characters after JSON value";
            return std::nullopt;
        }
        return val;
    }

private:
    static constexpr int kMaxDepth = 64;
    std::string_view src_;
    size_t pos_ = 0;
    std::string error_;

    void skipWs() noexcept {
        while (pos_ < src_.size()) {
            const char c = src_[pos_];
            if (c == ' ' || c == '\t' || c == '\r' || c == '\n') ++pos_;
            else break;
        }
    }

    bool fail(std::string msg) {
        if (error_.empty()) error_ = std::move(msg);
        return false;
    }

    std::optional<Value> parseValue(int depth) {
        if (depth > kMaxDepth) {
            fail("maximum JSON nesting depth exceeded");
            return std::nullopt;
        }
        skipWs();
        if (pos_ >= src_.size()) {
            fail("unexpected end of JSON input");
            return std::nullopt;
        }
        const char c = src_[pos_];
        if (c == '{') return parseObject(depth + 1);
        if (c == '[') return parseArray(depth + 1);
        if (c == '"') {
            auto s = parseString();
            if (!s) return std::nullopt;
            return Value(std::move(*s));
        }
        if (c == 't') return parseLiteral("true", Value(true));
        if (c == 'f') return parseLiteral("false", Value(false));
        if (c == 'n') return parseLiteral("null", Value(nullptr));
        if (c == '-' || (c >= '0' && c <= '9')) return parseNumber();
        fail("unexpected token in JSON");
        return std::nullopt;
    }

    std::optional<Value> parseLiteral(std::string_view lit, Value val) {
        if (src_.substr(pos_, lit.size()) == lit) {
            pos_ += lit.size();
            return val;
        }
        fail("invalid JSON literal");
        return std::nullopt;
    }

    std::optional<uint32_t> parseHex4() {
        if (pos_ + 4 > src_.size()) {
            fail("truncated unicode escape");
            return std::nullopt;
        }
        uint32_t v = 0;
        for (int i = 0; i < 4; ++i) {
            const char ch = src_[pos_++];
            v <<= 4;
            if (ch >= '0' && ch <= '9') v |= static_cast<uint32_t>(ch - '0');
            else if (ch >= 'a' && ch <= 'f') v |= static_cast<uint32_t>(10 + ch - 'a');
            else if (ch >= 'A' && ch <= 'F') v |= static_cast<uint32_t>(10 + ch - 'A');
            else {
                fail("invalid hex digit in unicode escape");
                return std::nullopt;
            }
        }
        return v;
    }

    std::optional<std::string> parseString() {
        if (pos_ >= src_.size() || src_[pos_] != '"') {
            fail("expected '\"'");
            return std::nullopt;
        }
        ++pos_;
        std::string out;
        while (pos_ < src_.size()) {
            const char c = src_[pos_++];
            if (c == '"') return out;
            if (static_cast<unsigned char>(c) < 0x20u) {
                fail("unescaped control character in string");
                return std::nullopt;
            }
            if (c == '\\') {
                if (pos_ >= src_.size()) {
                    fail("unterminated escape sequence");
                    return std::nullopt;
                }
                const char esc = src_[pos_++];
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
                    auto hi = parseHex4();
                    if (!hi) return std::nullopt;
                    uint32_t cp = *hi;
                    if (cp >= 0xD800u && cp <= 0xDBFFu) {
                        if (pos_ + 2 <= src_.size() && src_[pos_] == '\\' && src_[pos_ + 1] == 'u') {
                            pos_ += 2;
                            auto lo = parseHex4();
                            if (!lo) return std::nullopt;
                            if (*lo >= 0xDC00u && *lo <= 0xDFFFu) {
                                cp = 0x10000u + (((cp - 0xD800u) << 10) | (*lo - 0xDC00u));
                            }
                        }
                    }
                    appendUtf8(out, cp);
                    break;
                }
                default:
                    fail("invalid escape character");
                    return std::nullopt;
                }
            } else {
                out.push_back(c);
            }
        }
        fail("unterminated string");
        return std::nullopt;
    }

    std::optional<Value> parseNumber() {
        const size_t start = pos_;
        if (src_[pos_] == '-') ++pos_;
        if (pos_ >= src_.size()) {
            fail("invalid number");
            return std::nullopt;
        }
        if (src_[pos_] == '0') {
            ++pos_;
        } else if (src_[pos_] >= '1' && src_[pos_] <= '9') {
            while (pos_ < src_.size() && src_[pos_] >= '0' && src_[pos_] <= '9') ++pos_;
        } else {
            fail("invalid number");
            return std::nullopt;
        }
        if (pos_ < src_.size() && src_[pos_] == '.') {
            ++pos_;
            if (pos_ >= src_.size() || src_[pos_] < '0' || src_[pos_] > '9') {
                fail("invalid fraction in number");
                return std::nullopt;
            }
            while (pos_ < src_.size() && src_[pos_] >= '0' && src_[pos_] <= '9') ++pos_;
        }
        if (pos_ < src_.size() && (src_[pos_] == 'e' || src_[pos_] == 'E')) {
            ++pos_;
            if (pos_ < src_.size() && (src_[pos_] == '+' || src_[pos_] == '-')) ++pos_;
            if (pos_ >= src_.size() || src_[pos_] < '0' || src_[pos_] > '9') {
                fail("invalid exponent in number");
                return std::nullopt;
            }
            while (pos_ < src_.size() && src_[pos_] >= '0' && src_[pos_] <= '9') ++pos_;
        }
        const std::string token(src_.substr(start, pos_ - start));
        char* endPtr = nullptr;
        const double num = std::strtod(token.c_str(), &endPtr);
        if (endPtr != token.c_str() + token.size() || !std::isfinite(num)) {
            fail("number out of range");
            return std::nullopt;
        }
        return Value(num);
    }

    std::optional<Value> parseArray(int depth) {
        ++pos_; // '['
        Array arr;
        skipWs();
        if (pos_ < src_.size() && src_[pos_] == ']') {
            ++pos_;
            return Value(std::move(arr));
        }
        while (true) {
            auto elem = parseValue(depth);
            if (!elem) return std::nullopt;
            arr.push_back(std::move(*elem));
            skipWs();
            if (pos_ >= src_.size()) {
                fail("unterminated array");
                return std::nullopt;
            }
            if (src_[pos_] == ']') {
                ++pos_;
                return Value(std::move(arr));
            }
            if (src_[pos_] != ',') {
                fail("expected ',' or ']' in array");
                return std::nullopt;
            }
            ++pos_;
        }
    }

    std::optional<Value> parseObject(int depth) {
        ++pos_; // '{'
        Object obj;
        skipWs();
        if (pos_ < src_.size() && src_[pos_] == '}') {
            ++pos_;
            return Value(std::move(obj));
        }
        while (true) {
            skipWs();
            auto key = parseString();
            if (!key) return std::nullopt;
            skipWs();
            if (pos_ >= src_.size() || src_[pos_] != ':') {
                fail("expected ':' in object");
                return std::nullopt;
            }
            ++pos_;
            auto val = parseValue(depth);
            if (!val) return std::nullopt;
            obj.insert_or_assign(std::move(*key), std::move(*val));
            skipWs();
            if (pos_ >= src_.size()) {
                fail("unterminated object");
                return std::nullopt;
            }
            if (src_[pos_] == '}') {
                ++pos_;
                return Value(std::move(obj));
            }
            if (src_[pos_] != ',') {
                fail("expected ',' or '}' in object");
                return std::nullopt;
            }
            ++pos_;
        }
    }
};

void writeEscaped(std::string& out, std::string_view s) {
    out.push_back('"');
    for (unsigned char c : s) {
        switch (c) {
        case '"': out += "\\\""; break;
        case '\\': out += "\\\\"; break;
        case '\b': out += "\\b"; break;
        case '\f': out += "\\f"; break;
        case '\n': out += "\\n"; break;
        case '\r': out += "\\r"; break;
        case '\t': out += "\\t"; break;
        default:
            if (c < 0x20u) {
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

void writeIndent(std::string& out, int spaces) {
    out.append(static_cast<size_t>(spaces > 0 ? spaces : 0), ' ');
}

void writeValue(std::string& out, const Value& value, bool pretty, int indentStep, int depth) {
    if (value.isNull()) {
        out += "null";
    } else if (value.isBool()) {
        out += value.asBool() ? "true" : "false";
    } else if (value.isNumber()) {
        const double v = value.asNumber();
        if (!std::isfinite(v)) {
            out += "0";
        } else if (std::floor(v) == v && std::abs(v) < 9007199254740992.0) {
            char buf[32];
            std::snprintf(buf, sizeof(buf), "%.0f", v == 0.0 ? 0.0 : v);
            out += buf;
        } else {
            char buf[64];
            std::snprintf(buf, sizeof(buf), "%.15g", v);
            out += buf;
        }
    } else if (value.isString()) {
        writeEscaped(out, value.asString());
    } else if (value.isArray()) {
        const auto& arr = value.asArray();
        out.push_back('[');
        if (!arr.empty()) {
            for (size_t i = 0; i < arr.size(); ++i) {
                if (i > 0) out.push_back(',');
                if (pretty) {
                    out.push_back('\n');
                    writeIndent(out, (depth + 1) * indentStep);
                }
                writeValue(out, arr[i], pretty, indentStep, depth + 1);
            }
            if (pretty) {
                out.push_back('\n');
                writeIndent(out, depth * indentStep);
            }
        }
        out.push_back(']');
    } else if (value.isObject()) {
        const auto& obj = value.asObject();
        out.push_back('{');
        if (!obj.empty()) {
            size_t i = 0;
            for (const auto& [k, v] : obj) {
                if (i++ > 0) out.push_back(',');
                if (pretty) {
                    out.push_back('\n');
                    writeIndent(out, (depth + 1) * indentStep);
                }
                writeEscaped(out, k);
                out.push_back(':');
                if (pretty) out.push_back(' ');
                writeValue(out, v, pretty, indentStep, depth + 1);
            }
            if (pretty) {
                out.push_back('\n');
                writeIndent(out, depth * indentStep);
            }
        }
        out.push_back('}');
    }
}

} // namespace

std::optional<Value> parse(std::string_view input, std::string* errorOut) {
    // Strip optional UTF-8 BOM
    if (input.size() >= 3 &&
        static_cast<unsigned char>(input[0]) == 0xEF &&
        static_cast<unsigned char>(input[1]) == 0xBB &&
        static_cast<unsigned char>(input[2]) == 0xBF) {
        input.remove_prefix(3);
    }
    Parser parser(input);
    return parser.run(errorOut);
}

std::string stringify(const Value& value, bool pretty, int indentStep) {
    std::string out;
    out.reserve(256);
    writeValue(out, value, pretty, indentStep, 0);
    return out;
}

} // namespace dotisle::center::json
