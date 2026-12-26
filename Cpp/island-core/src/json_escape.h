#pragma once

#include <string>
#include <string_view>

namespace island::json_util {

inline void appendJsonEscaped(std::string& out, std::string_view s) {
    constexpr char kHex[] = "0123456789abcdef";
    out.reserve(out.size() + s.size() + 8u);
    for (unsigned char c : s) {
        switch (c) {
        case '"':  out.append("\\\""); break;
        case '\\': out.append("\\\\"); break;
        case '\b': out.append("\\b"); break;
        case '\f': out.append("\\f"); break;
        case '\n': out.append("\\n"); break;
        case '\r': out.append("\\r"); break;
        case '\t': out.append("\\t"); break;
        default:
            if (c < 0x20u) {
                char buf[6] = {
                    '\\', 'u', '0', '0',
                    kHex[(c >> 4u) & 0x0Fu],
                    kHex[c & 0x0Fu],
                };
                out.append(buf, sizeof(buf));
            } else {
                out.push_back(static_cast<char>(c));
            }
            break;
        }
    }
}

inline std::string jsonEscape(std::string_view s) {
    std::string out;
    out.reserve(s.size() + 8u);
    appendJsonEscaped(out, s);
    return out;
}

inline void appendJsonQuoted(std::string& out, std::string_view s) {
    out.reserve(out.size() + s.size() + 10u);
    out.push_back('"');
    appendJsonEscaped(out, s);
    out.push_back('"');
}

inline std::string jsonQuote(std::string_view s) {
    std::string out;
    out.reserve(s.size() + 10u);
    appendJsonQuoted(out, s);
    return out;
}

} // namespace island::json_util
