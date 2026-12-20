#pragma once

#include <cctype>
#include <cstddef>
#include <string>
#include <string_view>

namespace dotisle::cc {

[[nodiscard]] inline std::string toLowerAscii(std::string_view sv) {
    std::string out;
    out.reserve(sv.size());
    for (unsigned char ch : sv) {
        out.push_back(static_cast<char>(std::tolower(ch)));
    }
    return out;
}

[[nodiscard]] inline std::string trimAscii(std::string_view sv) {
    std::size_t start = 0;
    while (start < sv.size() && std::isspace(static_cast<unsigned char>(sv[start]))) {
        ++start;
    }
    std::size_t end = sv.size();
    while (end > start && std::isspace(static_cast<unsigned char>(sv[end - 1]))) {
        --end;
    }
    return std::string(sv.substr(start, end - start));
}

[[nodiscard]] inline std::string formatPlaceholder(std::string tpl, std::string_view token, std::string_view value) {
    if (token.empty()) return tpl;
    std::size_t pos = 0;
    while ((pos = tpl.find(token, pos)) != std::string::npos) {
        tpl.replace(pos, token.size(), value);
        pos += value.size();
    }
    return tpl;
}

} // namespace dotisle::cc
