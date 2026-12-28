#pragma once
// 跨平台纯 C++23 首启免责声明多语言文案表（仅文案/i18n，不涉及任何 UI 布局或样式参数）。

#include <array>
#include <cstdint>
#include <string>
#include <string_view>

namespace island::consent_i18n {

struct ConsentCopy {
    std::string_view locale;
    std::string_view windowTitle;
    std::string_view headerTitle;
    std::string_view subtitle;
    std::string_view hintScroll;
    std::string_view hintReady;
    std::string_view declineButton;
    std::string_view acceptButton;
    int disclaimerResourceId;
};

inline std::string normalizeConsentLocale(std::string_view lang) {
    std::string lower;
    lower.reserve(lang.size());
    for (char ch : lang) {
        const auto code = static_cast<uint32_t>(static_cast<unsigned char>(ch));
        if (code >= static_cast<uint32_t>('A') && code <= static_cast<uint32_t>('Z')) {
            lower.push_back(static_cast<char>(code + (static_cast<uint32_t>('a') - static_cast<uint32_t>('A'))));
        } else if (ch == '_') {
            lower.push_back('-');
        } else {
            lower.push_back(ch);
        }
    }
    if (lower == "en" || lower.starts_with("en-")) {
        return "en-US";
    }
    return "zh-CN";
}

/// 优先采用 settings.json 中的 Language 设置；若为空则回退到系统 UI 语言；最终默认 zh-CN。
inline std::string resolveConsentLocale(std::string_view configuredLang, std::string_view systemLang) {
    if (!configuredLang.empty()) {
        return normalizeConsentLocale(configuredLang);
    }
    if (!systemLang.empty()) {
        return normalizeConsentLocale(systemLang);
    }
    return "zh-CN";
}

inline ConsentCopy copyForLocale(std::string_view locale) {
    if (normalizeConsentLocale(locale) == "en-US") {
        return ConsentCopy{
            "en-US",
            "DotIsle · Terms of Use & Disclaimer",
            "DotIsle · Terms of Use & Disclaimer",
            "Please read the full terms and scroll to the bottom before continuing",
            "Scroll down to the bottom to continue",
            "✓ Reached the bottom — you may continue",
            "Decline & Exit",
            "Agree & Continue",
            105,
        };
    }
    return ConsentCopy{
        "zh-CN",
        "点屿 · 使用声明与免责条款",
        "点屿 · 使用声明与免责条款",
        "请完整阅读以下条款并滚动至末尾，再选择是否继续使用",
        "请向下滚动阅读至底部",
        "✓ 已阅读至底部，可以继续",
        "不同意并退出",
        "同意并继续",
        102,
    };
}

/// 判断免责声明正文中的章节标题行（兼容中文“一、..七、”与英文“1. ..7. ”）。
inline bool isSectionHeadingLine(std::string_view line) {
    static constexpr std::array<std::string_view, 14> kPrefixes = {
        "一、", "二、", "三、", "四、", "五、", "六、", "七、",
        "1. ", "2. ", "3. ", "4. ", "5. ", "6. ", "7. ",
    };
    for (std::string_view prefix : kPrefixes) {
        if (line.starts_with(prefix)) return true;
    }
    return false;
}

} // namespace island::consent_i18n
