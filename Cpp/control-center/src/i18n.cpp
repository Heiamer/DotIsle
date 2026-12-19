#include "cc/i18n.h"
#include "cc/json.h"

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#endif

#include <algorithm>
#include <atomic>
#include <cctype>
#include <fstream>
#include <mutex>
#include <shared_mutex>
#include <sstream>
#include <unordered_map>

namespace dotisle::cc::i18n {

namespace {

struct CatalogState {
    std::shared_mutex mu;
    std::filesystem::path localesDir;
    std::string setting = "auto";
    std::string activeLocale = "zh-CN";
    std::string systemLocaleOverride;
    std::unordered_map<std::string, std::string> zhMap;
    std::unordered_map<std::string, std::string> enMap;
    std::unordered_map<std::string, std::string> zhToKey;
    bool loaded = false;
    std::atomic<bool> english{false};
    std::atomic<std::uint64_t> generation{1};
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

#ifdef _WIN32
std::string wideToUtf8Local(std::wstring_view wide) {
    if (wide.empty()) return {};
    const int needed =
        WideCharToMultiByte(CP_UTF8, 0, wide.data(), static_cast<int>(wide.size()), nullptr, 0, nullptr, nullptr);
    if (needed <= 0) return {};
    std::string out(static_cast<std::size_t>(needed), '\0');
    WideCharToMultiByte(CP_UTF8, 0, wide.data(), static_cast<int>(wide.size()), out.data(), needed, nullptr, nullptr);
    return out;
}
#endif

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

bool parseFlatLocaleJson(std::string_view jsonText, std::unordered_map<std::string, std::string>& out) {
    auto parsed = parseJson(jsonText);
    if (!parsed || !parsed->isObject()) return false;
    for (const auto& [k, v] : parsed->asObject()) {
        if (!k.empty() && v.isString() && !v.asString().empty()) {
            out[k] = v.asString();
        }
    }
    return !out.empty();
}

std::filesystem::path findLocalesDir(const std::filesystem::path& appDir) {
    std::error_code ec;
    auto checkDir = [&](const std::filesystem::path& candidate) -> std::filesystem::path {
        if (candidate.empty()) return {};
        if (std::filesystem::exists(candidate / "zh-CN.json", ec) ||
            std::filesystem::exists(candidate / "en-US.json", ec)) {
            return candidate;
        }
        return {};
    };
    auto checkBase = [&](const std::filesystem::path& base) -> std::filesystem::path {
        if (base.empty()) return {};
        if (auto direct = checkDir(base); !direct.empty()) return direct;
        return checkDir(base / "Assets" / "Locales");
    };

    if (auto found = checkBase(appDir); !found.empty()) return found;

#ifdef _WIN32
    wchar_t exe[32768]{};
    if (GetModuleFileNameW(nullptr, exe, ARRAYSIZE(exe)) > 0) {
        std::filesystem::path dir = std::filesystem::path(exe).parent_path();
        for (int depth = 0; depth < 6 && !dir.empty(); ++depth) {
            if (auto found = checkBase(dir); !found.empty()) return found;
            auto parent = dir.parent_path();
            if (parent == dir) break;
            dir = parent;
        }
    }
#endif

    std::filesystem::path cwd = std::filesystem::current_path(ec);
    for (int depth = 0; depth < 6 && !cwd.empty(); ++depth) {
        if (auto found = checkBase(cwd); !found.empty()) return found;
        auto parent = cwd.parent_path();
        if (parent == cwd) break;
        cwd = parent;
    }
    return {};
}

std::string detectSystemLocaleOS() {
#ifdef _WIN32
    LANGID uiLang = GetUserDefaultUILanguage();
    if (PRIMARYLANGID(uiLang) == LANG_CHINESE) {
        return "zh-CN";
    }
    if (PRIMARYLANGID(uiLang) == LANG_ENGLISH) {
        return "en-US";
    }
    wchar_t localeName[LOCALE_NAME_MAX_LENGTH]{};
    if (GetUserDefaultLocaleName(localeName, LOCALE_NAME_MAX_LENGTH) > 0) {
        return normalizeLocaleTag(wideToUtf8Local(localeName));
    }
    return "zh-CN";
#else
    return "zh-CN";
#endif
}

std::string resolveForSettingLocked(const CatalogState& s, std::string_view normalizedSetting) {
    if (normalizedSetting == "zh-CN") return "zh-CN";
    if (normalizedSetting == "en-US") return "en-US";
    if (!s.systemLocaleOverride.empty()) {
        return normalizeLocaleTag(s.systemLocaleOverride);
    }
    return detectSystemLocaleOS();
}

bool loadCatalogsFromDirLocked(CatalogState& s, const std::filesystem::path& dir) {
    if (dir.empty()) return false;
    std::unordered_map<std::string, std::string> zh;
    std::unordered_map<std::string, std::string> en;
    if (auto raw = readFileUtf8(dir / "zh-CN.json"); !raw.empty()) {
        parseFlatLocaleJson(raw, zh);
    }
    if (auto raw = readFileUtf8(dir / "en-US.json"); !raw.empty()) {
        parseFlatLocaleJson(raw, en);
    }
    if (zh.empty() && en.empty()) return false;

    s.localesDir = dir;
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
    return true;
}

void ensureLoaded() {
    auto& s = state();
    {
        std::shared_lock lock(s.mu);
        if (s.loaded) return;
    }
    std::unique_lock lock(s.mu);
    if (s.loaded) return;
    if (auto dir = findLocalesDir({}); !dir.empty()) {
        loadCatalogsFromDirLocked(s, dir);
    }
}

} // namespace

std::string normalizeLocaleTag(std::string_view tag) {
    std::string low = toLowerAscii(tag);
    std::replace(low.begin(), low.end(), '_', '-');
    if (low == "en" || low == "en-us" || low.starts_with("en-")) {
        return "en-US";
    }
    if (low == "zh" || low == "zh-cn" || low == "zh-sg" || low.starts_with("zh-hans") || low.starts_with("zh-cn-") ||
        low.starts_with("zh-sg-") || low.starts_with("zh-")) {
        return "zh-CN";
    }
    return "zh-CN";
}

std::string normalizeLanguageSetting(std::string_view setting) {
    std::string low = toLowerAscii(setting);
    std::replace(low.begin(), low.end(), '_', '-');
    if (low.empty() || low == "auto") return "auto";
    if (low == "zh" || low == "zh-cn" || low == "zh-sg" || low.starts_with("zh-")) return "zh-CN";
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

std::string resolveLocale(std::string_view languageSetting) {
    const std::string norm = normalizeLanguageSetting(languageSetting);
    auto& s = state();
    std::shared_lock lock(s.mu);
    return resolveForSettingLocked(s, norm);
}

bool init(const std::filesystem::path& appDir, std::string_view languageSetting) {
    auto& s = state();
    std::unique_lock lock(s.mu);
    s.setting = normalizeLanguageSetting(languageSetting);
    s.activeLocale = resolveForSettingLocked(s, s.setting);
    const auto dir = findLocalesDir(appDir);
    const bool ok = !dir.empty() && loadCatalogsFromDirLocked(s, dir);
    s.english.store(s.activeLocale == "en-US", std::memory_order_release);
    s.generation.fetch_add(1, std::memory_order_acq_rel);
    return ok;
}

bool loadFromLocalesDir(const std::filesystem::path& localesDir) {
    auto& s = state();
    std::unique_lock lock(s.mu);
    const bool ok = loadCatalogsFromDirLocked(s, localesDir);
    s.generation.fetch_add(1, std::memory_order_acq_rel);
    return ok;
}

void setLanguage(std::string_view languageSetting) {
    auto& s = state();
    std::unique_lock lock(s.mu);
    s.setting = normalizeLanguageSetting(languageSetting);
    s.activeLocale = resolveForSettingLocked(s, s.setting);
    if (!s.loaded) {
        if (auto dir = findLocalesDir({}); !dir.empty()) {
            loadCatalogsFromDirLocked(s, dir);
        }
    }
    s.english.store(s.activeLocale == "en-US", std::memory_order_release);
    s.generation.fetch_add(1, std::memory_order_acq_rel);
}

void setSystemLocaleOverrideForTest(std::string_view locale) {
    auto& s = state();
    std::unique_lock lock(s.mu);
    s.systemLocaleOverride = std::string(locale);
    s.activeLocale = resolveForSettingLocked(s, s.setting);
    s.english.store(s.activeLocale == "en-US", std::memory_order_release);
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

bool isEnglish() noexcept {
    return state().english.load(std::memory_order_acquire);
}

std::uint64_t localeGeneration() noexcept {
    return state().generation.load(std::memory_order_acquire);
}

std::string trFor(std::string_view locale, std::string_view key, std::string_view fallback) {
    ensureLoaded();
    auto& s = state();
    std::shared_lock lock(s.mu);
    const std::string k(key);
    const bool wantEn = (locale == "en-US");
    const auto& primary = wantEn ? s.enMap : s.zhMap;
    if (const auto it = primary.find(k); it != primary.end() && !it->second.empty()) {
        return it->second;
    }
    if (const auto it = s.zhMap.find(k); it != s.zhMap.end() && !it->second.empty()) {
        return it->second;
    }
    if (const auto it = s.enMap.find(k); it != s.enMap.end() && !it->second.empty()) {
        return it->second;
    }
    if (!fallback.empty()) {
        return std::string(fallback);
    }
    return k;
}

std::string tr(std::string_view key, std::string_view fallback) {
    return trFor(currentLocale(), key, fallback);
}

std::string trText(std::string_view locale, std::string_view zhText) {
    if (zhText.empty() || locale != "en-US") return std::string(zhText);
    ensureLoaded();
    auto& s = state();
    std::shared_lock lock(s.mu);
    const std::string text(zhText);
    if (const auto kit = s.zhToKey.find(text); kit != s.zhToKey.end()) {
        if (const auto eit = s.enMap.find(kit->second); eit != s.enMap.end() && !eit->second.empty()) {
            return eit->second;
        }
    }
    return text;
}

bool hasKey(std::string_view locale, std::string_view key) {
    ensureLoaded();
    auto& s = state();
    std::shared_lock lock(s.mu);
    const std::string k(key);
    const auto& map = (locale == "en-US") ? s.enMap : s.zhMap;
    return map.find(k) != map.end();
}

int languageSettingIndex(std::string_view setting) noexcept {
    const std::string norm = normalizeLanguageSetting(setting);
    if (norm == "zh-CN") return 1;
    if (norm == "en-US") return 2;
    return 0;
}

std::string languageSettingByIndex(int index) {
    if (index == 1) return "zh-CN";
    if (index == 2) return "en-US";
    return "auto";
}

} // namespace dotisle::cc::i18n
