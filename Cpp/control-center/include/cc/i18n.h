#pragma once

#include <cstdint>
#include <filesystem>
#include <string>
#include <string_view>

namespace dotisle::cc::i18n {

// Canonical locale codes: "zh-CN" and "en-US".
// Persisted settings.json "Language" values: "auto", "zh-CN", "en-US".
[[nodiscard]] std::string normalizeLocaleTag(std::string_view tag);
[[nodiscard]] std::string normalizeLanguageSetting(std::string_view setting);
[[nodiscard]] std::string detectSystemLocale();

// Resolves a Language setting ("auto", "zh-CN", "en-US") to a canonical locale ("zh-CN" or "en-US").
[[nodiscard]] std::string resolveLocale(std::string_view languageSetting);

// Initializes catalogs from <appDir>/Assets/Locales/{zh-CN,en-US}.json.
// When appDir is empty, auto-discovers Assets/Locales from executable path or current working directory.
// Returns true if at least one catalog was loaded.
bool init(const std::filesystem::path& appDir = {}, std::string_view languageSetting = "auto");

// Loads catalogs directly from a directory containing zh-CN.json and en-US.json (useful for tests).
bool loadFromLocalesDir(const std::filesystem::path& localesDir);

// Updates the active language setting ("auto", "zh-CN", "en-US") at runtime.
void setLanguage(std::string_view languageSetting);

// Test hook to override detected system locale (empty string clears override).
void setSystemLocaleOverrideForTest(std::string_view locale);

[[nodiscard]] std::string languageSetting();
[[nodiscard]] std::string currentLocale();
[[nodiscard]] bool isEnglish() noexcept;
[[nodiscard]] std::uint64_t localeGeneration() noexcept;

// Primary key lookup for the active locale:
//   active locale -> zh-CN -> en-US -> fallback -> key.
[[nodiscard]] std::string tr(std::string_view key, std::string_view fallback = {});

// Explicit-locale key lookup (decoupled from global active setting so computeLayout/tests remain deterministic):
//   requested locale -> zh-CN -> en-US -> fallback -> key.
[[nodiscard]] std::string trFor(std::string_view locale, std::string_view key, std::string_view fallback = {});

// Reverse-translates a registered Chinese UI string into the target locale.
// In "zh-CN" or if unregistered, returns zhText unchanged.
[[nodiscard]] std::string trText(std::string_view locale, std::string_view zhText);

// Returns true if the given key exists in the specified canonical locale catalog.
[[nodiscard]] bool hasKey(std::string_view locale, std::string_view key);

// Maps language setting <-> segmented control index (0 = auto, 1 = zh-CN, 2 = en-US).
[[nodiscard]] int languageSettingIndex(std::string_view setting) noexcept;
[[nodiscard]] std::string languageSettingByIndex(int index);

} // namespace dotisle::cc::i18n
