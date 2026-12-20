#include "cc/controller.h"
#include "cc/i18n.h"
#include "cc/layout.h"
#include "cc/runtime_bridge.h"
#include "cc/settings_store.h"
#include "cc/string_util.h"
#include "cc/theme.h"

#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <string>
#include <vector>

#define CC_CHECK(expr)                                                                                                 \
    do {                                                                                                               \
        if (!(expr)) {                                                                                                 \
            std::fprintf(stderr, "CHECK FAILED at %s:%d: %s\n", __FILE__, __LINE__, #expr);                            \
            return 1;                                                                                                  \
        }                                                                                                              \
    } while (0)

namespace {

std::filesystem::path locateRepoLocalesDir() {
    namespace fs = std::filesystem;
    fs::path dir = fs::path(__FILE__).parent_path();
    for (int i = 0; i < 6 && !dir.empty(); ++i) {
        fs::path candidate = dir / "Assets" / "Locales";
        if (fs::exists(candidate / "zh-CN.json") && fs::exists(candidate / "en-US.json")) {
            return candidate;
        }
        dir = dir.parent_path();
    }
    return {};
}

bool containsCjk(std::string_view utf8) {
    for (std::size_t i = 0; i + 2 < utf8.size(); ++i) {
        const unsigned char b0 = static_cast<unsigned char>(utf8[i]);
        const unsigned char b1 = static_cast<unsigned char>(utf8[i + 1]);
        const unsigned char b2 = static_cast<unsigned char>(utf8[i + 2]);
        if ((b0 & 0xF0u) == 0xE0u && (b1 & 0xC0u) == 0x80u && (b2 & 0xC0u) == 0x80u) {
            const unsigned int cp = ((b0 & 0x0Fu) << 12) | ((b1 & 0x3Fu) << 6) | (b2 & 0x3Fu);
            if ((cp >= 0x4E00u && cp <= 0x9FFFu) || (cp >= 0x3400u && cp <= 0x4DBFu)) {
                return true;
            }
        }
    }
    return false;
}

} // namespace

int main() {
    using namespace dotisle::cc;
    namespace fs = std::filesystem;

    // 1. Load real Assets/Locales catalogs and verify canonical key lookup
    const fs::path localesDir = locateRepoLocalesDir();
    CC_CHECK(!localesDir.empty());
    CC_CHECK(i18n::loadFromLocalesDir(localesDir));

    const char* requiredKeys[] = {
        "cc.window.title",
        "cc.brand.title",
        "cc.nav.overview",
        "cc.nav.island",
        "cc.nav.widgets",
        "cc.nav.appearance",
        "cc.nav.integrations",
        "cc.nav.system",
        "cc.search.placeholder",
        "cc.search.results_title",
        "cc.system.language",
        "cc.system.language_auto",
        "cc.integrations.notif_custom_placeholder",
        "cc.integrations.notif_add_app",
        "cc.integrations.quota_custom_title",
        "cc.integrations.imap_title",
        "cc.dialog.backup_save_title",
        "cc.dialog.backup_open_title",
        "cc.dialog.filter_backup_json",
        "cc.dialog.filter_all_files",
        "cc.runtime.offline_autostart_enabled",
        "cc.runtime.offline_diag_exported",
        "cc.runtime.island_launching",
        "cc.runtime.backup_export_ok",
        "cc.runtime.offline_ai_focus_unavailable",
        "cc.runtime.offline_im_focus_unavailable",
    };
    for (const char* k : requiredKeys) {
        CC_CHECK(i18n::hasKey("zh-CN", k));
        CC_CHECK(i18n::hasKey("en-US", k));
        CC_CHECK(!i18n::trFor("zh-CN", k).empty());
        CC_CHECK(!i18n::trFor("en-US", k).empty());
        CC_CHECK(!containsCjk(i18n::trFor("en-US", k)));
    }

    // 2. Normalization & "auto" system locale resolution
    CC_CHECK(i18n::normalizeLocaleTag("en_GB") == "en-US");
    CC_CHECK(i18n::normalizeLocaleTag("zh-Hans-CN") == "zh-CN");
    CC_CHECK(i18n::normalizeLocaleTag("fr-FR") == "zh-CN");
    CC_CHECK(i18n::normalizeLanguageSetting("auto") == "auto");
    CC_CHECK(i18n::normalizeLanguageSetting("en") == "en-US");
    CC_CHECK(i18n::normalizeLanguageSetting("zh_CN") == "zh-CN");
    CC_CHECK(i18n::normalizeLanguageSetting("invalid") == "auto");

    i18n::setSystemLocaleOverrideForTest("en-US");
    CC_CHECK(i18n::resolveLocale("auto") == "en-US");
    CC_CHECK(i18n::resolveLocale("zh-CN") == "zh-CN");
    i18n::setSystemLocaleOverrideForTest("zh-CN");
    CC_CHECK(i18n::resolveLocale("auto") == "zh-CN");
    CC_CHECK(i18n::resolveLocale("en-US") == "en-US");
    i18n::setSystemLocaleOverrideForTest("");

    // 3. SettingsStore Language persistence & clamping
    const fs::path tmpDir = fs::temp_directory_path() / "dotisle_i18n_test";
    std::error_code ec;
    fs::remove_all(tmpDir, ec);
    fs::create_directories(tmpDir, ec);
    const fs::path settingsPath = tmpDir / "settings.json";

    {
        SettingsStore store;
        CC_CHECK(store.settings().language == "auto");
        store.settings().language = "en-US";
        CC_CHECK(store.saveToFile(settingsPath));
    }
    {
        SettingsStore reloaded;
        CC_CHECK(reloaded.loadFromFile(settingsPath));
        CC_CHECK(reloaded.settings().language == "en-US");
        CC_CHECK(reloaded.loadFromJson(R"({"Language":"bogus"})"));
        CC_CHECK(reloaded.settings().language == "auto");
        CC_CHECK(reloaded.saveToFile(settingsPath));
    }

    // 4. Language switcher on System page updates UI immediately & persists to settings.json
    {
        ControlCenterState state{};
        CC_CHECK(state.store.loadFromFile(settingsPath));
        state.viewportWidth = 1200.0f;
        state.viewportHeight = 1600.0f;
        state.activePage = PageId::System;
        state.live.connected = true;

        std::vector<std::string> changedKeys;
        ControllerCallbacks cb{};
        cb.onSettingChanged = [&](std::string_view key, const JsonValue&) {
            changedKeys.emplace_back(key);
            state.store.saveToFile(settingsPath);
        };
        Controller ctrl(state, cb);

        // Switch to en-US (index 2 of seg_sys_language)
        const auto beforeTree = ctrl.layout();
        const auto* langSeg = beforeTree.findById("seg_sys_language");
        CC_CHECK(langSeg != nullptr);
        CC_CHECK(langSeg->options.size() == 3);
        const float clickX = langSeg->rect.x + langSeg->rect.w * (5.0f / 6.0f);
        const float clickY = langSeg->rect.y + langSeg->rect.h * 0.75f;
        ctrl.onPointerDown(clickX, clickY);
        ctrl.onPointerUp(clickX, clickY);

        CC_CHECK(state.store.settings().language == "en-US");
        CC_CHECK(!changedKeys.empty() && changedKeys.back() == "Language");
        CC_CHECK(i18n::currentLocale() == "en-US");

        // Verify persisted on disk
        SettingsStore verifyStore;
        CC_CHECK(verifyStore.loadFromFile(settingsPath));
        CC_CHECK(verifyStore.settings().language == "en-US");

        // Verify all 9 pages render English across EVERY item (title/subtitle/badge/valueText/placeholder/options)
        // without CJK leakage (except the language switcher's native endonym "简体中文").
        const PageId allPages[] = {
            PageId::Island,      PageId::FocusClipboard,       PageId::Widgets,
            PageId::MusicLyrics, PageId::NotificationsDevices, PageId::AiQuota,
            PageId::MailVerify,  PageId::HealthReminders,      PageId::System,
        };
        int cjkLeakCount = 0;
        for (bool connected : {true, false}) {
            state.live.connected = connected;
            for (PageId p : allPages) {
                state.activePage = p;
                const auto tree = computeLayout(state, makeTheme(ThemeMode::Light));
                const auto* hdr = tree.findById("page_header");
                CC_CHECK(hdr != nullptr);
                CC_CHECK(!containsCjk(hdr->title));
                CC_CHECK(!containsCjk(hdr->subtitle));
                const auto* navSys = tree.findById("nav_system");
                CC_CHECK(navSys != nullptr);
                CC_CHECK(navSys->title == "System & Updates");

                for (const auto& item : tree.items) {
                    auto checkField = [&](const char* field, const std::string& val) {
                        if (val.empty() || val == "简体中文") return;
                        if (containsCjk(val)) {
                            std::fprintf(stderr, "[CJK LEAK] page=%d conn=%d id=%s %s=%s\n", static_cast<int>(p),
                                         connected ? 1 : 0, item.id.c_str(), field, val.c_str());
                            ++cjkLeakCount;
                        }
                    };
                    checkField("title", item.title);
                    checkField("subtitle", item.subtitle);
                    checkField("badge", item.badge);
                    checkField("valueText", item.valueText);
                    checkField("placeholder", item.placeholder);
                    for (const auto& opt : item.options) {
                        checkField("option", opt);
                    }
                }
            }
        }
        state.live.connected = true;
        CC_CHECK(cjkLeakCount == 0);

        // Switch back to zh-CN (index 1)
        state.activePage = PageId::System;
        const auto enTree = ctrl.layout();
        const auto* langSegEn = enTree.findById("seg_sys_language");
        CC_CHECK(langSegEn != nullptr);
        ctrl.onPointerDown(langSegEn->rect.x + langSegEn->rect.w * 0.5f, langSegEn->rect.y + langSegEn->rect.h * 0.75f);
        ctrl.onPointerUp(langSegEn->rect.x + langSegEn->rect.w * 0.5f, langSegEn->rect.y + langSegEn->rect.h * 0.75f);
        CC_CHECK(state.store.settings().language == "zh-CN");
        CC_CHECK(i18n::currentLocale() == "zh-CN");
    }

    // Shared string_util.h and trState helpers
    {
        CC_CHECK(toLowerAscii("DotIsle-V5_ABC") == "dotisle-v5_abc");
        CC_CHECK(trimAscii("  \t\r\nhello world \n") == "hello world");
        CC_CHECK(trimAscii("   ") == "");
        CC_CHECK(formatPlaceholder("Hello {name}, welcome {name}!", "{name}", "DotIsle") ==
                 "Hello DotIsle, welcome DotIsle!");
        CC_CHECK(formatPlaceholder("No infinite loop", "", "X") == "No infinite loop");

        ControlCenterState st{};
        st.store.settings().language = "en-US";
        CC_CHECK(trState(st, "cc.system.start_page", "控制中心默认打开页面") == "Default Start Page");
        st.store.settings().language = "zh-CN";
        CC_CHECK(trState(st, "cc.system.start_page", "Default Start Page") == "控制中心默认打开页面");
    }

    fs::remove_all(tmpDir, ec);
    std::printf("i18n_test: ALL PASSED\n");
    return 0;
}
