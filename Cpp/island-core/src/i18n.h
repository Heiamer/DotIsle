#pragma once

#include <cstdint>
#include <filesystem>
#include <initializer_list>
#include <string>
#include <string_view>
#include <unordered_map>
#include <utility>

namespace island::i18n {

// Supported canonical locale codes: "zh-CN" and "en-US".
// Setting values: "auto", "zh-CN", "en-US".

std::string normalizeLocaleTag(std::string_view tag);
std::string normalizeLanguageSetting(std::string_view setting);
std::string detectSystemLocale();

// Initialize catalogs from <appDir>/Assets/Locales/{zh-CN,en-US}.json.
// Safe to call multiple times; can also be called with empty appDir to auto-locate from executable path.
void init(const std::filesystem::path& appDir, std::string_view languageSetting = "auto");

// Change active language setting ("auto", "zh-CN", "en-US") at runtime.
void setLanguage(std::string_view languageSetting);

// Test hook to override detected system locale (empty clears override).
void setSystemLocaleOverrideForTest(std::string_view locale);

std::string languageSetting();
std::string currentLocale();
std::wstring currentLocaleW();
bool isEnglish() noexcept;
uint64_t localeGeneration() noexcept;

// DirectWrite locale and default UI font family for the active locale.
const wchar_t* dwriteLocale();
const wchar_t* uiFontFamily();

// Default update source for fresh installs ("gitcode" for zh-CN, "github" otherwise).
std::wstring defaultUpdateSource();

// Primary key lookup: active locale -> en-US -> fallback (or key if fallback is empty).
std::wstring tr(std::string_view key, std::wstring_view fallback = {});
std::string trUtf8(std::string_view key, std::string_view fallback = {});

// Parameterized key lookup substituting {name} placeholders.
std::wstring trFormat(std::string_view key, std::initializer_list<std::pair<std::wstring_view, std::wstring>> args,
                      std::wstring_view fallback = {});
inline std::wstring trFormat(std::string_view key, std::wstring_view fallback,
                             std::initializer_list<std::pair<std::wstring_view, std::wstring>> args) {
    return trFormat(key, args, fallback);
}

// Thread-local NUL-terminated translation suitable for `throw const wchar_t*` error paths.
const wchar_t* trError(std::string_view key, std::wstring_view fallback = {});

// Translate a Chinese UI string by looking up its registered catalog entry.
// In zh-CN mode (or if unregistered), returns the input unchanged.
std::wstring trText(std::wstring_view zhText);

// Resolve built-in workflow module display name if the stored name has not been customized by the user.
std::wstring resolveBuiltinWorkflowName(std::wstring_view id, std::wstring_view storedName);

// Flat JSON object parser ("key": "value") exposed for unit testing.
bool parseFlatJson(std::string_view jsonText, std::unordered_map<std::string, std::string>& out);

// UTF-8 <-> UTF-16 helpers.
std::wstring utf8ToWide(std::string_view utf8);
std::string wideToUtf8(std::wstring_view wide);

} // namespace island::i18n
