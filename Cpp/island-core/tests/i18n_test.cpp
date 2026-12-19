#include "i18n.h"

#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <set>
#include <sstream>
#include <string>

namespace {

int gFailures = 0;

void expect(bool cond, const char* expr, int line) {
    if (!cond) {
        std::cerr << "[FAIL] line " << line << ": " << expr << "\n";
        ++gFailures;
    }
}

#define EXPECT(expr) expect((expr), #expr, __LINE__)

std::string readTextFile(const std::filesystem::path& p) {
    std::ifstream ifs(p, std::ios::binary);
    std::ostringstream oss;
    oss << ifs.rdbuf();
    return oss.str();
}

std::filesystem::path findRepoRoot() {
#ifdef DOTISLE_REPO_ROOT
    {
        std::filesystem::path configured(DOTISLE_REPO_ROOT);
        if (std::filesystem::is_regular_file(configured / "Assets" / "Locales" / "zh-CN.json")) {
            return configured;
        }
    }
#endif
    auto cur = std::filesystem::current_path();
    for (int i = 0; i < 6; ++i) {
        if (std::filesystem::is_regular_file(cur / "Assets" / "Locales" / "zh-CN.json")) {
            return cur;
        }
        if (!cur.has_parent_path() || cur == cur.parent_path()) break;
        cur = cur.parent_path();
    }
    return {};
}

void testLocaleNormalization() {
    EXPECT(island::i18n::normalizeLocaleTag("zh-CN") == "zh-CN");
    EXPECT(island::i18n::normalizeLocaleTag("zh_CN") == "zh-CN");
    EXPECT(island::i18n::normalizeLocaleTag("zh-Hans-CN") == "zh-CN");
    EXPECT(island::i18n::normalizeLocaleTag("zh-SG") == "zh-CN");
    EXPECT(island::i18n::normalizeLocaleTag("zh-TW") == "en-US");
    EXPECT(island::i18n::normalizeLocaleTag("zh-HK") == "en-US");
    EXPECT(island::i18n::normalizeLocaleTag("en-US") == "en-US");
    EXPECT(island::i18n::normalizeLocaleTag("ja-JP") == "en-US");
    EXPECT(island::i18n::normalizeLocaleTag("de-DE") == "en-US");
    EXPECT(island::i18n::normalizeLocaleTag("") == "en-US");

    EXPECT(island::i18n::normalizeLanguageSetting("auto") == "auto");
    EXPECT(island::i18n::normalizeLanguageSetting("AUTO") == "auto");
    EXPECT(island::i18n::normalizeLanguageSetting("") == "auto");
    EXPECT(island::i18n::normalizeLanguageSetting("zh-CN") == "zh-CN");
    EXPECT(island::i18n::normalizeLanguageSetting("zh-Hans") == "zh-CN");
    EXPECT(island::i18n::normalizeLanguageSetting("en-US") == "en-US");
    EXPECT(island::i18n::normalizeLanguageSetting("en") == "en-US");
    EXPECT(island::i18n::normalizeLanguageSetting("fr-FR") == "auto");
}

void testFlatJsonParser() {
    const std::string sample = R"json({
        "tray.open_center": "Open Control Center",
        "escaped.quote": "Say \"Hello\"\nLine 2\\Path",
        "unicode.cjk": "\u70b9\u5c7f DotIsle",
        "empty.val": ""
    })json";

    std::unordered_map<std::string, std::string> m;
    EXPECT(island::i18n::parseFlatJson(sample, m));
    EXPECT(m.size() == 4);
    EXPECT(m["tray.open_center"] == "Open Control Center");
    EXPECT(m["escaped.quote"] == "Say \"Hello\"\nLine 2\\Path");
    EXPECT(m["unicode.cjk"] == "\xE7\x82\xB9\xE5\xB1\xBF DotIsle");
    EXPECT(m["empty.val"].empty());
}

void testCatalogLoadingAndParity() {
    auto root = findRepoRoot();
    EXPECT(!root.empty());
    if (root.empty()) return;

    std::unordered_map<std::string, std::string> zhMap, enMap;
    EXPECT(island::i18n::parseFlatJson(readTextFile(root / "Assets" / "Locales" / "zh-CN.json"), zhMap));
    EXPECT(island::i18n::parseFlatJson(readTextFile(root / "Assets" / "Locales" / "en-US.json"), enMap));
    EXPECT(!zhMap.empty());
    EXPECT(zhMap.size() == enMap.size());

    for (const auto& [k, v] : zhMap) {
        EXPECT(!v.empty());
        auto it = enMap.find(k);
        EXPECT(it != enMap.end() && !it->second.empty());
    }
    for (const auto& [k, v] : enMap) {
        EXPECT(zhMap.find(k) != zhMap.end());
    }

    island::i18n::setSystemLocaleOverrideForTest("en-US");
    island::i18n::init(root, "en-US");
    EXPECT(island::i18n::currentLocale() == "en-US");
    EXPECT(island::i18n::languageSetting() == "en-US");
    EXPECT(island::i18n::defaultUpdateSource() == L"github");
    EXPECT(island::i18n::trUtf8("tray.settings", "fallback") == "Settings");
    EXPECT(island::i18n::tr("tray.exit", L"fallback") == L"Exit");
    EXPECT(island::i18n::trText(L"检查更新") == L"Check for Updates");
    EXPECT(island::i18n::tr("nonexistent.key", L"Safe Fallback") == L"Safe Fallback");
    EXPECT(island::i18n::resolveBuiltinWorkflowName(L"builtin-focus", L"专注") == L"Focus");
    EXPECT(island::i18n::resolveBuiltinWorkflowName(L"builtin-focus", L"My Custom Name") == L"My Custom Name");

    island::i18n::setSystemLocaleOverrideForTest("zh-CN");
    island::i18n::setLanguage("zh-CN");
    EXPECT(island::i18n::currentLocale() == "zh-CN");
    EXPECT(island::i18n::defaultUpdateSource() == L"gitcode");
    EXPECT(island::i18n::tr("tray.exit", L"fallback") == L"退出");
    EXPECT(island::i18n::trText(L"检查更新") == L"检查更新");
    EXPECT(island::i18n::resolveBuiltinWorkflowName(L"builtin-focus", L"Focus") == L"专注");
    island::i18n::setSystemLocaleOverrideForTest("");
}

void testInitAutoWithoutOverride() {
    auto root = findRepoRoot();
    EXPECT(!root.empty());
    if (root.empty()) return;

    // Must not deadlock when systemLocaleOverride is empty (acquires unique_lock in init/setLanguage).
    island::i18n::setSystemLocaleOverrideForTest("");
    island::i18n::init(root, "auto");
    EXPECT(island::i18n::languageSetting() == "auto");
    std::string loc = island::i18n::currentLocale();
    EXPECT(loc == "en-US" || loc == "zh-CN");

    island::i18n::setLanguage("auto");
    EXPECT(island::i18n::currentLocale() == loc);
}

void testLocaleGenerationAndFastPath() {
    const uint64_t g0 = island::i18n::localeGeneration();
    island::i18n::setLanguage("zh-CN");
    const uint64_t g1 = island::i18n::localeGeneration();
    EXPECT(g1 > g0);
    EXPECT(!island::i18n::isEnglish());
    EXPECT(island::i18n::trText(L"测试文本") == L"测试文本");

    island::i18n::setLanguage("en-US");
    const uint64_t g2 = island::i18n::localeGeneration();
    EXPECT(g2 > g1);
    EXPECT(island::i18n::isEnglish());
    EXPECT(island::i18n::localeGeneration() == g2);
}

} // namespace

int main() {
    testLocaleNormalization();
    testFlatJsonParser();
    testInitAutoWithoutOverride();
    testCatalogLoadingAndParity();
    testLocaleGenerationAndFastPath();
    if (gFailures > 0) {
        std::cerr << gFailures << " test assertion(s) failed.\n";
        return 1;
    }
    std::cout << "All C++ i18n tests passed.\n";
    return 0;
}
