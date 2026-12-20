#include "i18n.h"

#ifdef _WIN32
#include <windows.h>
#include "utf8_util.h"
#endif

#include <algorithm>
#include <atomic>
#include <cctype>
#include <fstream>
#include <mutex>
#include <shared_mutex>
#include <sstream>

namespace island::i18n {
namespace {

struct CatalogState {
    std::shared_mutex mu;
    std::filesystem::path localesDir;
    std::string setting = "auto";
    std::string activeLocale = "en-US";
    std::string systemLocaleOverride;
    std::unordered_map<std::string, std::string> zhMap;
    std::unordered_map<std::string, std::string> enMap;
    // Reverse lookup: zh-CN string -> catalog key, for translating inline strings cleanly.
    std::unordered_map<std::string, std::string> zhToKey;
    bool loaded = false;
    std::atomic<bool> english{true};
    std::atomic<uint64_t> generation{1};
};

CatalogState& state() {
    static CatalogState s;
    return s;
}

std::string toLowerAscii(std::string_view s) {
    std::string out;
    out.reserve(s.size());
    for (unsigned char ch : s) {
        out.push_back(static_cast<char>(std::tolower(ch)));
    }
    return out;
}

void appendUtf8(std::string& out, uint32_t cp) {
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

bool parseHex4(std::string_view s, size_t pos, uint32_t& out) {
    if (pos + 4 > s.size()) return false;
    uint32_t v = 0;
    for (size_t i = 0; i < 4; ++i) {
        char c = s[pos + i];
        v <<= 4;
        if (c >= '0' && c <= '9')
            v |= static_cast<uint32_t>(c - '0');
        else if (c >= 'a' && c <= 'f')
            v |= static_cast<uint32_t>(c - 'a' + 10);
        else if (c >= 'A' && c <= 'F')
            v |= static_cast<uint32_t>(c - 'A' + 10);
        else
            return false;
    }
    out = v;
    return true;
}

bool parseJsonString(std::string_view s, size_t& i, std::string& out) {
    if (i >= s.size() || s[i] != '"') return false;
    ++i;
    out.clear();
    while (i < s.size()) {
        char c = s[i++];
        if (c == '"') return true;
        if (c == '\\') {
            if (i >= s.size()) return false;
            char esc = s[i++];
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
                uint32_t cp = 0;
                if (!parseHex4(s, i, cp)) return false;
                i += 4;
                if (cp >= 0xD800u && cp <= 0xDBFFu && i + 6 <= s.size() && s[i] == '\\' && s[i + 1] == 'u') {
                    uint32_t low = 0;
                    if (parseHex4(s, i + 2, low) && low >= 0xDC00u && low <= 0xDFFFu) {
                        i += 6;
                        cp = 0x10000u + (((cp - 0xD800u) << 10) | (low - 0xDC00u));
                    }
                }
                appendUtf8(out, cp);
                break;
            }
            default:
                return false;
            }
        } else {
            out.push_back(c);
        }
    }
    return false;
}

void skipWs(std::string_view s, size_t& i) {
    while (i < s.size() && (s[i] == ' ' || s[i] == '\t' || s[i] == '\r' || s[i] == '\n'))
        ++i;
}

std::string readFileUtf8(const std::filesystem::path& p) {
    std::ifstream ifs(p, std::ios::binary);
    if (!ifs) return {};
    std::ostringstream oss;
    oss << ifs.rdbuf();
    std::string data = oss.str();
    if (data.size() >= 3 && static_cast<unsigned char>(data[0]) == 0xEF &&
        static_cast<unsigned char>(data[1]) == 0xBB && static_cast<unsigned char>(data[2]) == 0xBF) {
        data.erase(0, 3);
    }
    return data;
}

std::filesystem::path findLocalesDir(const std::filesystem::path& appDir) {
    std::error_code ec;
    auto check = [&](const std::filesystem::path& base) -> std::filesystem::path {
        if (base.empty()) return {};
        auto candidate = base / "Assets" / "Locales";
        if (std::filesystem::exists(candidate / "en-US.json", ec) ||
            std::filesystem::exists(candidate / "zh-CN.json", ec)) {
            return candidate;
        }
        return {};
    };
    if (auto found = check(appDir); !found.empty()) return found;
#ifdef _WIN32
    wchar_t exe[32768]{};
    if (GetModuleFileNameW(nullptr, exe, ARRAYSIZE(exe)) > 0) {
        std::filesystem::path dir = std::filesystem::path(exe).parent_path();
        for (int depth = 0; depth < 5 && !dir.empty(); ++depth) {
            if (auto found = check(dir); !found.empty()) return found;
            auto parent = dir.parent_path();
            if (parent == dir) break;
            dir = parent;
        }
    }
#endif
    std::filesystem::path cwd = std::filesystem::current_path(ec);
    for (int depth = 0; depth < 5 && !cwd.empty(); ++depth) {
        if (auto found = check(cwd); !found.empty()) return found;
        auto parent = cwd.parent_path();
        if (parent == cwd) break;
        cwd = parent;
    }
    return {};
}

std::string detectSystemLocaleOS() {
#ifdef _WIN32
    // Primary check: Windows UI language (GetUserDefaultUILanguage).
    LANGID uiLang = GetUserDefaultUILanguage();
    if (PRIMARYLANGID(uiLang) == LANG_CHINESE) {
        WORD sub = SUBLANGID(uiLang);
        if (sub == SUBLANG_CHINESE_SIMPLIFIED || sub == SUBLANG_CHINESE_SINGAPORE) {
            return "zh-CN";
        }
    }
    // Secondary check: BCP-47 locale name (GetUserDefaultLocaleName) for zh-Hans / zh-CN.
    wchar_t localeName[LOCALE_NAME_MAX_LENGTH]{};
    if (GetUserDefaultLocaleName(localeName, LOCALE_NAME_MAX_LENGTH) > 0) {
        if (PRIMARYLANGID(uiLang) == LANG_CHINESE) {
            return normalizeLocaleTag(wideToUtf8(localeName));
        }
    }
    return "en-US";
#else
    return "en-US";
#endif
}

std::string resolveActiveLocked(const CatalogState& s) {
    if (s.setting == "zh-CN") return "zh-CN";
    if (s.setting == "en-US") return "en-US";
    if (!s.systemLocaleOverride.empty()) return normalizeLocaleTag(s.systemLocaleOverride);
    return detectSystemLocaleOS();
}

void loadCatalogsLocked(CatalogState& s, const std::filesystem::path& appDir) {
    auto dir = findLocalesDir(appDir);
    if (dir.empty()) return;
    s.localesDir = dir;
    std::unordered_map<std::string, std::string> zh, en;
    if (auto raw = readFileUtf8(dir / "zh-CN.json"); !raw.empty()) {
        parseFlatJson(raw, zh);
    }
    if (auto raw = readFileUtf8(dir / "en-US.json"); !raw.empty()) {
        parseFlatJson(raw, en);
    }
    if (!zh.empty() || !en.empty()) {
        s.zhMap = std::move(zh);
        s.enMap = std::move(en);
        s.zhToKey.clear();
        s.zhToKey.reserve(s.zhMap.size());
        for (const auto& [k, v] : s.zhMap) {
            if (!v.empty() && s.zhToKey.find(v) == s.zhToKey.end()) {
                s.zhToKey.emplace(v, k);
            }
        }
        s.loaded = true;
    }
}

} // namespace

std::wstring utf8ToWide(std::string_view utf8) {
    if (utf8.empty()) return {};
#ifdef _WIN32
    return ::island::utf8ToWide(utf8);
#else
    std::wstring out;
    size_t i = 0;
    while (i < utf8.size()) {
        unsigned char c = static_cast<unsigned char>(utf8[i]);
        uint32_t cp = 0;
        if (c < 0x80) {
            cp = c;
            i += 1;
        } else if ((c & 0xE0) == 0xC0 && i + 1 < utf8.size()) {
            cp = ((c & 0x1F) << 6) | (static_cast<unsigned char>(utf8[i + 1]) & 0x3F);
            i += 2;
        } else if ((c & 0xF0) == 0xE0 && i + 2 < utf8.size()) {
            cp = ((c & 0x0F) << 12) | ((static_cast<unsigned char>(utf8[i + 1]) & 0x3F) << 6) |
                 (static_cast<unsigned char>(utf8[i + 2]) & 0x3F);
            i += 3;
        } else if ((c & 0xF8) == 0xF0 && i + 3 < utf8.size()) {
            cp = ((c & 0x07) << 18) | ((static_cast<unsigned char>(utf8[i + 1]) & 0x3F) << 12) |
                 ((static_cast<unsigned char>(utf8[i + 2]) & 0x3F) << 6) |
                 (static_cast<unsigned char>(utf8[i + 3]) & 0x3F);
            i += 4;
        } else {
            cp = 0xFFFD;
            i += 1;
        }
        out.push_back(static_cast<wchar_t>(cp));
    }
    return out;
#endif
}

std::string wideToUtf8(std::wstring_view wide) {
    if (wide.empty()) return {};
#ifdef _WIN32
    return ::island::wideToUtf8(wide);
#else
    std::string out;
    for (wchar_t wc : wide)
        appendUtf8(out, static_cast<uint32_t>(wc));
    return out;
#endif
}

bool parseFlatJson(std::string_view jsonText, std::unordered_map<std::string, std::string>& out) {
    size_t i = 0;
    skipWs(jsonText, i);
    if (i >= jsonText.size() || jsonText[i] != '{') return false;
    ++i;
    skipWs(jsonText, i);
    if (i < jsonText.size() && jsonText[i] == '}') return true;
    while (i < jsonText.size()) {
        std::string key, val;
        skipWs(jsonText, i);
        if (!parseJsonString(jsonText, i, key)) return false;
        skipWs(jsonText, i);
        if (i >= jsonText.size() || jsonText[i] != ':') return false;
        ++i;
        skipWs(jsonText, i);
        if (!parseJsonString(jsonText, i, val)) return false;
        out[std::move(key)] = std::move(val);
        skipWs(jsonText, i);
        if (i >= jsonText.size()) return false;
        if (jsonText[i] == ',') {
            ++i;
            continue;
        }
        if (jsonText[i] == '}') {
            ++i;
            skipWs(jsonText, i);
            return i == jsonText.size();
        }
        return false;
    }
    return false;
}

std::string normalizeLocaleTag(std::string_view tag) {
    std::string low = toLowerAscii(tag);
    std::replace(low.begin(), low.end(), '_', '-');
    if (low == "zh" || low == "zh-cn" || low == "zh-sg" || low.starts_with("zh-hans") || low.starts_with("zh-cn-") ||
        low.starts_with("zh-sg-")) {
        return "zh-CN";
    }
    return "en-US";
}

std::string normalizeLanguageSetting(std::string_view setting) {
    std::string low = toLowerAscii(setting);
    std::replace(low.begin(), low.end(), '_', '-');
    if (low.empty() || low == "auto") return "auto";
    if (low == "zh" || low == "zh-cn" || low == "zh-sg" || low.starts_with("zh-hans")) return "zh-CN";
    if (low == "en" || low == "en-us" || low.starts_with("en-")) return "en-US";
    return "auto";
}

std::string detectSystemLocale() {
    {
        auto& s = state();
        std::shared_lock lock(s.mu);
        if (!s.systemLocaleOverride.empty()) {
            return normalizeLocaleTag(s.systemLocaleOverride);
        }
    }
    return detectSystemLocaleOS();
}

void init(const std::filesystem::path& appDir, std::string_view languageSetting) {
    auto& s = state();
    std::unique_lock lock(s.mu);
    s.setting = normalizeLanguageSetting(languageSetting);
    s.activeLocale = resolveActiveLocked(s);
    loadCatalogsLocked(s, appDir);
    s.english.store(s.activeLocale != "zh-CN", std::memory_order_release);
    s.generation.fetch_add(1, std::memory_order_acq_rel);
}

void setLanguage(std::string_view languageSetting) {
    auto& s = state();
    std::unique_lock lock(s.mu);
    s.setting = normalizeLanguageSetting(languageSetting);
    s.activeLocale = resolveActiveLocked(s);
    if (!s.loaded) {
        loadCatalogsLocked(s, {});
    }
    s.english.store(s.activeLocale != "zh-CN", std::memory_order_release);
    s.generation.fetch_add(1, std::memory_order_acq_rel);
}

void setSystemLocaleOverrideForTest(std::string_view locale) {
    auto& s = state();
    std::unique_lock lock(s.mu);
    s.systemLocaleOverride = std::string(locale);
    s.activeLocale = resolveActiveLocked(s);
    s.english.store(s.activeLocale != "zh-CN", std::memory_order_release);
    s.generation.fetch_add(1, std::memory_order_acq_rel);
}

std::string languageSetting() {
    auto& s = state();
    std::shared_lock lock(s.mu);
    return s.setting;
}

std::string currentLocale() {
    auto& s = state();
    std::shared_lock lock(s.mu);
    return s.activeLocale;
}

std::wstring currentLocaleW() {
    return utf8ToWide(currentLocale());
}

bool isEnglish() noexcept {
    return state().english.load(std::memory_order_acquire);
}

uint64_t localeGeneration() noexcept {
    return state().generation.load(std::memory_order_acquire);
}

const wchar_t* dwriteLocale() {
    return isEnglish() ? L"en-US" : L"zh-CN";
}

const wchar_t* uiFontFamily() {
    return isEnglish() ? L"Segoe UI" : L"Microsoft YaHei UI";
}

std::wstring defaultUpdateSource() {
    return detectSystemLocale() == "zh-CN" ? L"gitcode" : L"github";
}

std::string trUtf8(std::string_view key, std::string_view fallback) {
    auto& s = state();
    std::shared_lock lock(s.mu);
    std::string k(key);
    const auto& primary = (s.activeLocale == "zh-CN") ? s.zhMap : s.enMap;
    if (auto it = primary.find(k); it != primary.end() && !it->second.empty()) {
        return it->second;
    }
    if (auto it = s.enMap.find(k); it != s.enMap.end() && !it->second.empty()) {
        return it->second;
    }
    if (auto it = s.zhMap.find(k); it != s.zhMap.end() && !it->second.empty()) {
        return it->second;
    }
    if (!fallback.empty()) return std::string(fallback);
    return k;
}

std::wstring tr(std::string_view key, std::wstring_view fallback) {
    std::string fb = fallback.empty() ? std::string{} : wideToUtf8(fallback);
    return utf8ToWide(trUtf8(key, fb));
}

std::wstring trFormat(std::string_view key, std::initializer_list<std::pair<std::wstring_view, std::wstring>> args,
                      std::wstring_view fallback) {
    std::wstring result = tr(key, fallback);
    for (const auto& [name, value] : args) {
        std::wstring token;
        token.reserve(name.size() + 2);
        token.push_back(L'{');
        token.append(name);
        token.push_back(L'}');
        size_t pos = 0;
        while ((pos = result.find(token, pos)) != std::wstring::npos) {
            result.replace(pos, token.size(), value);
            pos += value.size();
        }
    }
    return result;
}

const wchar_t* trError(std::string_view key, std::wstring_view fallback) {
    thread_local std::wstring buffer;
    buffer = tr(key, fallback);
    return buffer.c_str();
}

std::wstring trText(std::wstring_view zhText) {
    if (zhText.empty()) return {};
    if (!isEnglish()) return std::wstring(zhText);
    auto& s = state();
    std::shared_lock lock(s.mu);
    if (s.activeLocale == "zh-CN") return std::wstring(zhText);
    std::string utf8 = wideToUtf8(zhText);
    if (auto kit = s.zhToKey.find(utf8); kit != s.zhToKey.end()) {
        if (auto eit = s.enMap.find(kit->second); eit != s.enMap.end() && !eit->second.empty()) {
            return utf8ToWide(eit->second);
        }
    }
    return std::wstring(zhText);
}

std::wstring resolveBuiltinWorkflowName(std::wstring_view id, std::wstring_view storedName) {
    struct BuiltinDef {
        std::wstring_view id;
        std::string_view key;
        std::wstring_view zhDefault;
        std::wstring_view enDefault;
    };
    static constexpr BuiltinDef kBuiltins[] = {
        {L"builtin-thinking", "island.workflow.thinking", L"整理思路", L"Brainstorm"},
        {L"builtin-focus", "island.workflow.focus", L"专注", L"Focus"},
        {L"builtin-rest", "island.workflow.rest", L"休息", L"Rest"},
        {L"builtin-review", "island.workflow.review", L"复盘", L"Review"},
        {L"builtin-move", "island.workflow.move", L"活动一下", L"Stretch"},
        {L"builtin-custom", "island.workflow.custom", L"自定义", L"Custom"},
    };
    for (const auto& def : kBuiltins) {
        if (id == def.id) {
            if (storedName.empty() || storedName == def.zhDefault || storedName == def.enDefault) {
                return tr(def.key, isEnglish() ? def.enDefault : def.zhDefault);
            }
            return std::wstring(storedName);
        }
    }
    return std::wstring(storedName);
}

} // namespace island::i18n
