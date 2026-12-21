#include "i18n.h"
#include "widget_i18n.h"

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

bool hasCjkCodePoint(std::wstring_view text) {
    for (wchar_t ch : text) {
        const uint32_t cp = static_cast<uint32_t>(ch);
        if ((cp >= 0x4E00u && cp <= 0x9FFFu) || (cp >= 0x3400u && cp <= 0x4DBFu) || (cp >= 0x3000u && cp <= 0x303Fu) ||
            (cp >= 0xFF00u && cp <= 0xFFEFu)) {
            return true;
        }
    }
    return false;
}

void testWidgetEnUsZeroCjkGuard() {
    auto root = findRepoRoot();
    EXPECT(!root.empty());
    if (root.empty()) return;

    std::unordered_map<std::string, std::string> enMap;
    EXPECT(island::i18n::parseFlatJson(readTextFile(root / "Assets" / "Locales" / "en-US.json"), enMap));

    island::i18n::setSystemLocaleOverrideForTest("en-US");
    island::i18n::init(root, "en-US");
    EXPECT(island::i18n::currentLocale() == "en-US");

    size_t widgetKeyCount = 0;
    for (const auto& [k, v] : enMap) {
        if (!k.starts_with("widgets.")) continue;
        ++widgetKeyCount;
        const std::wstring wv = island::i18n::utf8ToWide(v);
        if (hasCjkCodePoint(wv)) {
            std::cerr << "[FAIL] CJK leaked in en-US key: " << k << " = " << v << "\n";
            ++gFailures;
        }
    }
    EXPECT(widgetKeyCount >= 350);

    using namespace island::widget_i18n;
    const SimpleDateTime now{2026, 12, 19, 17, 30};

    // Exercise all widget formatters in pinned en-US mode -> zero CJK allowed.
    for (uint16_t d = 0; d < 7; ++d) {
        EXPECT(!hasCjkCodePoint(weekdayShort(d)));
        EXPECT(!hasCjkCodePoint(weekdayTiny(d)));
    }
    for (uint16_t m = 1; m <= 12; ++m) {
        EXPECT(!hasCjkCodePoint(monthLabel(m)));
        EXPECT(!hasCjkCodePoint(formatMonthDay(m, 15)));
        EXPECT(!hasCjkCodePoint(formatYearMonth(2026, m)));
    }
    EXPECT(!hasCjkCodePoint(formatMonthDayDotWeekday(12, 19, 6)));
    EXPECT(!hasCjkCodePoint(formatMonthDaySpaceWeekday(12, 19, 6)));
    EXPECT(!hasCjkCodePoint(formatMonthDayWideWeekday(12, 19, 6)));
    for (int code : {0, 3, 45, 61, 71, 80, 95, 999}) {
        EXPECT(!hasCjkCodePoint(weatherConditionText(code)));
    }
    for (const wchar_t* city : {L"Beijing",
                                L"Tokyo",
                                L"London",
                                L"New York",
                                L"Sydney",
                                L"UTC",
                                L"Singapore",
                                L"Paris",
                                L"Berlin",
                                L"Los Angeles",
                                L"Seoul",
                                L"Hong Kong",
                                L"Dubai",
                                L"Chicago",
                                L"Toronto",
                                L"Mumbai",
                                L"\u5317\u4eac",
                                L"\u4e1c\u4eac",
                                L"\u4f26\u6566",
                                L"\u7ebd\u7ea6",
                                L"\u6089\u5c3c",
                                L"\u65b0\u52a0\u5761",
                                L"\u5df4\u9ece",
                                L"\u67cf\u6797",
                                L"\u6d1b\u6749\u77f6",
                                L"\u9996\u5c14",
                                L"\u9999\u6e2f",
                                L"\u8fea\u62dc",
                                L"\u829d\u52a0\u54e5",
                                L"\u591a\u4f26\u591a",
                                L"\u5b5f\u4e70"}) {
        const auto resolved = resolveWorldCity(city);
        EXPECT(resolved.has_value());
        EXPECT(!hasCjkCodePoint(worldCityDisplayName(city)));
    }
    EXPECT(worldCityPresets().size() == 9u);
    for (const auto& preset : worldCityPresets()) {
        const auto label = island::i18n::tr(preset.localeKey);
        EXPECT(!label.empty() && !hasCjkCodePoint(label));
    }
    EXPECT(!hasCjkCodePoint(island::i18n::tr("widgets.menu.removeWidgetConfirm")));
    EXPECT(!hasCjkCodePoint(island::i18n::tr("widgets.popover.errTargetInvalid")));
    EXPECT(!hasCjkCodePoint(island::i18n::tr("widgets.popover.errLaunchFailed")));
    EXPECT(!hasCjkCodePoint(formatTimeLeft(L"2026-12-19", now, false)));
    EXPECT(!hasCjkCodePoint(formatTimeLeft(L"2026-12-25", now, false)));
    EXPECT(!hasCjkCodePoint(formatTimeLeft(L"2026-12-01", now, false)));
    EXPECT(!hasCjkCodePoint(formatTimeLeft(L"2026-12-25 09:00", now, true)));
    EXPECT(!hasCjkCodePoint(formatTimeLeft(L"2026-12-01 09:00", now, true)));
    EXPECT(!hasCjkCodePoint(formatTimeLeft(L"bad", now, false)));
    EXPECT(!hasCjkCodePoint(formatTimeLeft(L"2026-02-30", now, false)));

    for (const wchar_t* kind : {L"clock", L"calendar", L"todos", L"focus", L"music", L"system", L"note", L"weather",
                                L"battery", L"volumeSlider", L"hydration", L"plugin", L"dropzone"}) {
        const auto name = widgetAccessibleName(kind, L"Demo");
        EXPECT(!name.empty() && !hasCjkCodePoint(name));
        EXPECT(!hasCjkCodePoint(widgetMenuAccessibleName(name)));
        EXPECT(!hasCjkCodePoint(widgetPopoverAccessibleName(name)));
    }

    // Verify zh-CN mode switches dynamically and formats Chinese cleanly.
    island::i18n::setSystemLocaleOverrideForTest("zh-CN");
    island::i18n::setLanguage("zh-CN");
    EXPECT(island::i18n::currentLocale() == "zh-CN");
    EXPECT(worldCityDisplayName(L"Tokyo") == L"\u4e1c\u4eac");
    EXPECT(formatTimeLeft(L"2026-12-19", now, false) == L"\u4eca\u5929");
    island::i18n::setSystemLocaleOverrideForTest("");
}

void testIslandEnUsZeroCjkGuardAndFormat() {
    auto root = findRepoRoot();
    EXPECT(!root.empty());
    if (root.empty()) return;

    std::unordered_map<std::string, std::string> enMap;
    EXPECT(island::i18n::parseFlatJson(readTextFile(root / "Assets" / "Locales" / "en-US.json"), enMap));

    island::i18n::setSystemLocaleOverrideForTest("en-US");
    island::i18n::init(root, "en-US");
    EXPECT(island::i18n::currentLocale() == "en-US");

    size_t checkedKeys = 0;
    for (const auto& [k, v] : enMap) {
        if (!(k.starts_with("island.") || k.starts_with("menu.") || k.starts_with("quick.") ||
              k.starts_with("shortcut."))) {
            continue;
        }
        ++checkedKeys;
        const std::wstring wv = island::i18n::utf8ToWide(v);
        if (hasCjkCodePoint(wv)) {
            std::cerr << "[FAIL] CJK leaked in en-US key: " << k << " = " << v << "\n";
            ++gFailures;
        }
    }
    EXPECT(checkedKeys >= 250);

    // Parameterized trFormat in en-US and zh-CN
    const auto enTodo = island::i18n::trFormat("island.card.todo.doneCount", L"已完成 {count} 项", {{L"count", L"3"}});
    EXPECT(enTodo == L"3 done");
    EXPECT(!hasCjkCodePoint(enTodo));

    const auto enQuota = island::i18n::trFormat("island.card.aiSession.quotaLeft", L"余量 {pct}", {{L"pct", L"85%"}});
    EXPECT(enQuota == L"85% left");
    EXPECT(!hasCjkCodePoint(enQuota));

    const wchar_t* enErr = island::i18n::trError("island.model.err.invalidSourceId", L"来源 ID 格式无效");
    EXPECT(enErr != nullptr && std::wstring_view(enErr) == L"Invalid source ID format");

    island::i18n::setSystemLocaleOverrideForTest("zh-CN");
    island::i18n::setLanguage("zh-CN");
    EXPECT(island::i18n::currentLocale() == "zh-CN");
    const auto zhTodo = island::i18n::trFormat("island.card.todo.doneCount", L"已完成 {count} 项", {{L"count", L"3"}});
    EXPECT(zhTodo == L"\u5df2\u5b8c\u6210 3 \u9879");
    const wchar_t* zhErr = island::i18n::trError("island.model.err.invalidSourceId", L"来源 ID 格式无效");
    EXPECT(zhErr != nullptr && std::wstring_view(zhErr) == L"\u6765\u6e90 ID \u683c\u5f0f\u65e0\u6548");
    island::i18n::setSystemLocaleOverrideForTest("");
}

void testCoreDynamicModulesEnUsAndZhCn() {
    auto root = findRepoRoot();
    EXPECT(!root.empty());
    if (root.empty()) return;

    // 1. Pin en-US and verify zero CJK leakage across Focus, Clipboard, Notifications, Shelf, OLE DnD, and Music.
    island::i18n::setSystemLocaleOverrideForTest("en-US");
    island::i18n::init(root, "en-US");
    EXPECT(island::i18n::currentLocale() == "en-US");
    const uint64_t enGen = island::i18n::localeGeneration();

    // Focus subtitles, defaults, and errors
    const auto enWorkflow =
        island::i18n::trFormat("island.focus.subtitle.workflow", L"流程 · 第 {current} / {total} 阶段 · {stage}",
                               {{L"current", L"1"},
                                {L"total", L"3"},
                                {L"stage", island::i18n::tr("island.focus.subtitle.waitingNext", L"等待下一阶段")}});
    EXPECT(enWorkflow == L"Workflow \u00b7 Stage 1 / 3 \u00b7 Waiting for next stage");
    EXPECT(!hasCjkCodePoint(enWorkflow));

    const auto enPomo = island::i18n::trFormat(
        "island.focus.subtitle.pomodoro", L"{phase} · 第 {round} / {rounds} 轮",
        {{L"phase", island::i18n::tr("island.workflow.focus", L"专注")}, {L"round", L"2"}, {L"rounds", L"4"}});
    EXPECT(enPomo == L"Focus \u00b7 Round 2 / 4");
    EXPECT(!hasCjkCodePoint(enPomo));

    for (const char* key : {
             "island.focus.defaultName.workflow",
             "island.focus.defaultName.pomodoro",
             "island.focus.defaultName.stopwatch",
             "island.focus.defaultName.countdown",
             "island.focus.subtitle.stopwatch",
             "island.focus.subtitle.countdown",
             "island.focus.subtitle.pausedSuffix",
             "island.focus.err.stageCount",
             "island.focus.err.stageDuration",
             "island.focus.err.unknownMode",
             "island.focus.err.timerNotFound",
             "island.focus.err.staleRevision",
             "island.notice.app.timer",
             "island.notice.app.todo",
             "island.notice.app.device",
             "island.notice.im.wechat",
             "island.notice.im.wxwork",
             "island.notice.im.feishu",
             "island.notice.im.dingtalk",
             "island.notice.newMessage",
             "island.notice.newNotification",
             "island.notice.status.paused",
             "island.notice.status.denied",
             "island.notice.status.allowed",
             "island.notice.status.unavailable",
             "island.notice.err.readFailed",
             "island.shelf.type.folder",
             "island.shelf.type.file",
             "island.shelf.status.moving",
             "island.shelf.status.copying",
             "island.shelf.status.moved",
             "island.shelf.status.copied",
             "island.shelf.err.targetUnavailable",
             "island.shelf.err.sourceMissing",
             "island.shelf.err.transferPartialFailed",
             "island.shelf.err.transferException",
             "island.media.unavailable",
             "island.media.idle",
             "island.media.connecting",
         }) {
        const auto val = island::i18n::tr(key);
        EXPECT(!val.empty() && !hasCjkCodePoint(val));
    }

    // Clipboard and Shelf formatted/badge catalog keys under en-US
    EXPECT(island::i18n::tr("island.clipboard.files.empty") == L"Empty file list");
    const auto enMultiFiles = island::i18n::trFormat("island.clipboard.files.multiple", L"{first} 等 {count} 个文件",
                                                     {{L"first", L"report.pdf"}, {L"count", L"2"}});
    EXPECT(enMultiFiles == L"report.pdf and 2 files" && !hasCjkCodePoint(enMultiFiles));
    EXPECT(island::i18n::tr("island.clipboard.kind.text") == L"Text");
    EXPECT(island::i18n::tr("island.clipboard.kind.image") == L"Image");
    EXPECT(island::i18n::tr("island.clipboard.kind.files") == L"File");
    EXPECT(island::i18n::tr("island.shelf.type.folder") == L"Folder");
    EXPECT(island::i18n::tr("island.shelf.type.file") == L"File");
    const auto enDirSize = island::i18n::trFormat("island.shelf.dirSizeText", L"{count} 项 · {size}",
                                                  {{L"count", L"3"}, {L"size", L"1.2 MB"}});
    EXPECT(enDirSize == L"3 items \u00b7 1.2 MB" && !hasCjkCodePoint(enDirSize));

    // 2. Runtime switch to zh-CN increments localeGeneration and restores Chinese copy.
    island::i18n::setSystemLocaleOverrideForTest("zh-CN");
    island::i18n::setLanguage("zh-CN");
    EXPECT(island::i18n::currentLocale() == "zh-CN");
    EXPECT(island::i18n::localeGeneration() > enGen);
    EXPECT(island::i18n::trFormat("island.clipboard.files.multiple", L"{first} 等 {count} 个文件",
                                  {{L"first", L"report.pdf"}, {L"count", L"2"}}) ==
           L"report.pdf \u7b49 2 \u4e2a\u6587\u4ef6");
    EXPECT(island::i18n::tr("island.clipboard.kind.files") == L"\u6587\u4ef6");
    EXPECT(island::i18n::tr("island.shelf.type.folder") == L"\u6587\u4ef6\u5939");
    EXPECT(island::i18n::tr("island.media.idle") == L"\u6682\u65e0\u64ad\u653e");
    EXPECT(island::i18n::tr("updater.err_copy_updater", L"") != L"");
    const auto zhTitle = island::i18n::tr("island.a11y.appTitle", L"");
    EXPECT(!zhTitle.empty());

    // 3. Switching back to en-US bumps localeGeneration and translates tray tooltip & updater key.
    const auto zhGen = island::i18n::localeGeneration();
    island::i18n::setLanguage("en-US");
    EXPECT(island::i18n::localeGeneration() > zhGen);
    const auto enTitle = island::i18n::tr("island.a11y.appTitle", L"");
    EXPECT(!enTitle.empty() && enTitle != zhTitle);
    const auto enCopyErr = island::i18n::tr("updater.err_copy_updater", L"");
    EXPECT(!enCopyErr.empty() && !hasCjkCodePoint(enCopyErr));

    island::i18n::setSystemLocaleOverrideForTest("");
}

} // namespace

int main() {
    testLocaleNormalization();
    testFlatJsonParser();
    testInitAutoWithoutOverride();
    testCatalogLoadingAndParity();
    testLocaleGenerationAndFastPath();
    testWidgetEnUsZeroCjkGuard();
    testIslandEnUsZeroCjkGuardAndFormat();
    testCoreDynamicModulesEnUsAndZhCn();
    if (gFailures > 0) {
        std::cerr << gFailures << " test assertion(s) failed.\n";
        return 1;
    }
    std::cout << "All C++ i18n tests passed.\n";
    return 0;
}
