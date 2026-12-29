#pragma once
// 跨平台纯 C++23 双语国际化核心模块（不依赖 Win32/WinRT，供 Linux ASan/UBSan 单测与 Windows 共用）。

#include <atomic>
#include <cstdint>
#include <format>
#include <initializer_list>
#include <string>
#include <string_view>
#include <utility>

namespace island::i18n {

enum class Locale : uint8_t {
    ZhCN = 0,
    EnUS = 1,
};

/// 将任意语言配置字符串归一化为支持的双语枚举（en/en-* -> EnUS，其余默认 ZhCN）。
inline Locale parseLocale(std::string_view raw) noexcept {
    std::string lower;
    lower.reserve(raw.size());
    for (char ch : raw) {
        const auto code = static_cast<uint32_t>(static_cast<unsigned char>(ch));
        if (code >= static_cast<uint32_t>('A') && code <= static_cast<uint32_t>('Z')) {
            lower.push_back(static_cast<char>(code + (static_cast<uint32_t>('a') - static_cast<uint32_t>('A'))));
        } else if (ch == '_') {
            lower.push_back('-');
        } else if (ch != ' ' && ch != '\t' && ch != '\r' && ch != '\n') {
            lower.push_back(ch);
        }
    }
    if (lower == "en" || lower.starts_with("en-")) {
        return Locale::EnUS;
    }
    return Locale::ZhCN;
}

inline Locale parseLocaleWide(std::wstring_view raw) noexcept {
    std::string ascii;
    ascii.reserve(raw.size());
    for (wchar_t ch : raw) {
        const auto code = static_cast<uint32_t>(ch);
        if (code < 128u) {
            ascii.push_back(static_cast<char>(code));
        }
    }
    return parseLocale(ascii);
}

inline std::string_view localeCodeUtf8(Locale loc) noexcept {
    return loc == Locale::EnUS ? std::string_view{"en-US"} : std::string_view{"zh-CN"};
}

inline std::wstring_view localeCodeWide(Locale loc) noexcept {
    return loc == Locale::EnUS ? std::wstring_view{L"en-US"} : std::wstring_view{L"zh-CN"};
}

/// 优先采用显式配置的 Language；为空时回退系统 UI 语言；最终默认 zh-CN。
inline Locale resolveLocale(std::string_view configuredLang, std::string_view systemLang) noexcept {
    if (!configuredLang.empty()) {
        return parseLocale(configuredLang);
    }
    if (!systemLang.empty()) {
        return parseLocale(systemLang);
    }
    return Locale::ZhCN;
}

namespace detail {
inline std::atomic<uint8_t>& activeLocaleAtom() noexcept {
    static std::atomic<uint8_t> gLocale{static_cast<uint8_t>(Locale::ZhCN)};
    return gLocale;
}
} // namespace detail

/// 获取当前进程活动语言（原子读取，无数据竞争）。
inline Locale activeLocale() noexcept {
    const uint8_t v = detail::activeLocaleAtom().load(std::memory_order_acquire);
    return v == static_cast<uint8_t>(Locale::EnUS) ? Locale::EnUS : Locale::ZhCN;
}

/// 设置当前进程活动语言（由配置加载与热切换链路调用）。
inline void setActiveLocale(Locale loc) noexcept {
    detail::activeLocaleAtom().store(static_cast<uint8_t>(loc), std::memory_order_release);
}

/// 命名占位符插值（UTF-8）：将模板中 `{name}` 替换为对应实参。
inline std::string interpolateUtf8(
    std::string_view tmpl,
    std::initializer_list<std::pair<std::string_view, std::string_view>> args) {
    std::string out;
    out.reserve(tmpl.size() + 32u);
    size_t pos = 0;
    while (pos < tmpl.size()) {
        const size_t open = tmpl.find('{', pos);
        if (open == std::string_view::npos) {
            out.append(tmpl.substr(pos));
            break;
        }
        out.append(tmpl.substr(pos, open - pos));
        const size_t close = tmpl.find('}', open + 1u);
        if (close == std::string_view::npos) {
            out.append(tmpl.substr(open));
            break;
        }
        const std::string_view key = tmpl.substr(open + 1u, close - open - 1u);
        bool matched = false;
        for (const auto& [k, v] : args) {
            if (k == key) {
                out.append(v);
                matched = true;
                break;
            }
        }
        if (!matched) {
            out.append(tmpl.substr(open, close - open + 1u));
        }
        pos = close + 1u;
    }
    return out;
}

/// 命名占位符插值（UTF-16/Wide）：将模板中 `{name}` 替换为对应实参。
inline std::wstring interpolateWide(
    std::wstring_view tmpl,
    std::initializer_list<std::pair<std::wstring_view, std::wstring_view>> args) {
    std::wstring out;
    out.reserve(tmpl.size() + 32u);
    size_t pos = 0;
    while (pos < tmpl.size()) {
        const size_t open = tmpl.find(L'{', pos);
        if (open == std::wstring_view::npos) {
            out.append(tmpl.substr(pos));
            break;
        }
        out.append(tmpl.substr(pos, open - pos));
        const size_t close = tmpl.find(L'}', open + 1u);
        if (close == std::wstring_view::npos) {
            out.append(tmpl.substr(open));
            break;
        }
        const std::wstring_view key = tmpl.substr(open + 1u, close - open - 1u);
        bool matched = false;
        for (const auto& [k, v] : args) {
            if (k == key) {
                out.append(v);
                matched = true;
                break;
            }
        }
        if (!matched) {
            out.append(tmpl.substr(open, close - open + 1u));
        }
        pos = close + 1u;
    }
    return out;
}

/// 运行期动态格式串格式化（UTF-8，支持任意左值/右值实参，供双语词典查表使用）。
template <typename... Args>
inline std::string vformatUtf8(std::string_view fmt, Args&&... args) {
    return std::vformat(fmt, std::make_format_args(args...));
}

/// 运行期动态格式串格式化（Wide，支持任意左值/右值实参，供双语词典查表使用）。
template <typename... Args>
inline std::wstring vformatWide(std::wstring_view fmt, Args&&... args) {
    return std::vformat(fmt, std::make_wformat_args(args...));
}

} // namespace island::i18n
