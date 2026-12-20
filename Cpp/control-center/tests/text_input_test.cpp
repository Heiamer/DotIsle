#include "cc/controller.h"
#include "cc/i18n.h"
#include "cc/layout.h"
#include "cc/runtime_bridge.h"
#include "cc/text_input.h"
#include "cc/theme.h"

#include <cstdio>
#include <filesystem>
#include <fstream>
#include <sstream>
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

std::string readWholeFile(const std::filesystem::path& p) {
    std::ifstream ifs(p, std::ios::binary);
    std::ostringstream oss;
    oss << ifs.rdbuf();
    return oss.str();
}

} // namespace

int main() {
    using namespace dotisle::cc;
    namespace fs = std::filesystem;

    // 1. Utf16SurrogateDecoder: ASCII, BMP CJK, Emoji surrogate pair, CJK Ext B, unpaired surrogates
    {
        Utf16SurrogateDecoder dec;
        CC_CHECK(dec.feedCodeUnit(0x0041) == "A");
        CC_CHECK(dec.feedCodeUnit(0x000D).empty());           // control char ignored
        CC_CHECK(dec.feedCodeUnit(0x4E2D) == "\xE4\xB8\xAD"); // '中'
        // Emoji 😀 (U+1F600 = 0xD83D 0xDE00)
        CC_CHECK(dec.feedCodeUnit(0xD83D).empty());
        CC_CHECK(dec.hasPendingHighSurrogate());
        CC_CHECK(dec.feedCodeUnit(0xDE00) == "\xF0\x9F\x98\x80");
        CC_CHECK(!dec.hasPendingHighSurrogate());
        // CJK Ext B 𠮷 (U+20BB7 = 0xD842 0xDFB7)
        CC_CHECK(dec.feedCodeUnit(0xD842).empty());
        CC_CHECK(dec.feedCodeUnit(0xDFB7) == "\xF0\xA0\xAE\xB7");
        // Unpaired low surrogate ignored
        CC_CHECK(dec.feedCodeUnit(0xDC00).empty());
        // High surrogate followed by normal ASCII drops stale high surrogate and emits ASCII
        CC_CHECK(dec.feedCodeUnit(0xD83D).empty());
        CC_CHECK(dec.feedCodeUnit(0x007A) == "z");
    }

    // 2. TextInputState editing, caret movement across UTF-8, select-all, password masking
    {
        TextInputState in;
        CC_CHECK(in.insertUtf8("Hi"));
        CC_CHECK(in.insertUtf8("\xE4\xB8\xAD"));     // 中
        CC_CHECK(in.insertUtf8("\xF0\x9F\x98\x80")); // 😀
        CC_CHECK(in.value == "Hi\xE4\xB8\xAD\xF0\x9F\x98\x80");
        CC_CHECK(utf8CodePointCount(in.value) == 4);
        CC_CHECK(in.maskedDisplay() == "\xE2\x80\xA2\xE2\x80\xA2\xE2\x80\xA2\xE2\x80\xA2");

        // Move left over emoji, backspace over '中'
        CC_CHECK(in.moveLeft());
        CC_CHECK(in.backspace());
        CC_CHECK(in.value == "Hi\xF0\x9F\x98\x80");

        // Home, right, deleteForward
        CC_CHECK(in.moveHome());
        CC_CHECK(in.cursorByte == 0);
        CC_CHECK(in.moveRight());
        CC_CHECK(in.deleteForward());
        CC_CHECK(in.value == "H\xF0\x9F\x98\x80");

        // Select all + replace
        CC_CHECK(in.selectAllText());
        CC_CHECK(in.selectAll);
        CC_CHECK(in.insertUtf8("ok"));
        CC_CHECK(in.value == "ok");
        CC_CHECK(!in.selectAll);
    }

    // 3. End-to-end Controller + RuntimeBridge offline persistence tests
    const fs::path tmpDir = fs::temp_directory_path() / "dotisle_text_input_test";
    std::error_code ec;
    fs::remove_all(tmpDir, ec);
    fs::create_directories(tmpDir, ec);
    const fs::path settingsPath = tmpDir / "settings.json";

    ControlCenterState state{};
    state.viewportWidth = 1200.0f;
    state.viewportHeight = 2400.0f;
    state.activePage = PageId::Island;

    RuntimeBridge bridge(
        state,
        [](std::string_view, const JsonValue&) -> IpcResponse {
            return IpcResponse{false, "offline", JsonValue::object(), true};
        },
        tmpDir);
    Controller ctrl(state, bridge.makeCallbacks());

    auto clickItem = [&](std::string_view id) -> bool {
        const auto tree = ctrl.layout();
        const auto* item = tree.findById(id);
        if (!item) return false;
        const float cx = item->rect.x + item->rect.w * 0.5f;
        const float cy = item->rect.y + item->rect.h * 0.5f;
        ctrl.onPointerDown(cx, cy);
        ctrl.onPointerUp(cx, cy);
        return true;
    };

    // 3A. Settings Search workflow: focus -> type -> jump to System -> Escape clears
    CC_CHECK(clickItem("input_settings_search"));
    CC_CHECK(ctrl.isTextInputFocused());
    CC_CHECK(ctrl.onTextInput("language"));
    {
        const auto tree = ctrl.layout();
        CC_CHECK(tree.findById("card_search_results") != nullptr);
        CC_CHECK(tree.findById("search_result_system_language") != nullptr);
    }
    CC_CHECK(clickItem("search_result_system_language"));
    CC_CHECK(state.activePage == PageId::System);
    CC_CHECK(state.searchInput.value.empty());

    // Type query and press Escape to clear
    CC_CHECK(clickItem("input_settings_search"));
    CC_CHECK(ctrl.onTextInput("IMAP"));
    CC_CHECK(!state.searchInput.value.empty());
    CC_CHECK(ctrl.onKeyDown(KeyCode::Escape));
    CC_CHECK(state.searchInput.value.empty());

    // 3B. Custom Notification Filter App workflow on NotificationsDevices page
    state.activePage = PageId::NotificationsDevices;
    CC_CHECK(clickItem("input_notif_custom_app"));
    CC_CHECK(ctrl.onTextInput("Slack.exe"));
    CC_CHECK(ctrl.onKeyDown(KeyCode::Enter));
    CC_CHECK(state.customNotifAppInput.value.empty());
    CC_CHECK(containsFilterApp(state.store.settings().notificationAllowedApps, "Slack.exe"));
    {
        const auto tree = ctrl.layout();
        CC_CHECK(tree.findById("app_chip_Slack.exe") != nullptr);
    }

    // 3C. Custom AI Quota API Source workflow (no plaintext API key persisted on disk!)
    state.activePage = PageId::AiQuota;
    CC_CHECK(clickItem("input_quota_source_name"));
    CC_CHECK(ctrl.onTextInput("My Relay"));
    CC_CHECK(clickItem("input_quota_source_endpoint"));
    CC_CHECK(ctrl.onTextInput("https://relay.example.com/v1"));
    CC_CHECK(clickItem("input_quota_source_key"));
    CC_CHECK(ctrl.onTextInput("sk-super-secret-token-987654"));
    CC_CHECK(clickItem("btn_quota_add_source"));

    CC_CHECK(state.customQuotaKeyInput.value.empty());
    CC_CHECK(state.store.settings().aiQuotaSources.size() == 1);
    CC_CHECK(state.store.settings().aiQuotaSources[0].name == "My Relay");
    CC_CHECK(state.store.settings().aiQuotaSources[0].site == "https://relay.example.com/v1");
    CC_CHECK(!state.store.settings().aiQuotaSources[0].maskedCredential.empty());

    // 3D. IMAP Account Credentials workflow (no plaintext password persisted on disk!)
    state.activePage = PageId::MailVerify;
    CC_CHECK(clickItem("input_imap_server"));
    CC_CHECK(ctrl.onTextInput("imap.example.com:993"));
    CC_CHECK(clickItem("input_imap_address"));
    CC_CHECK(ctrl.onTextInput("dev@example.com"));
    CC_CHECK(clickItem("input_imap_password"));
    CC_CHECK(ctrl.onTextInput("imap-super-secret-pass-4321"));
    CC_CHECK(clickItem("btn_imap_save"));

    CC_CHECK(state.imapPasswordInput.value.empty());
    CC_CHECK(state.store.settings().imapAccount.server == "imap.example.com:993");
    CC_CHECK(state.store.settings().imapAccount.address == "dev@example.com");
    CC_CHECK(state.store.settings().imapAccount.hasPassword);
    CC_CHECK(!state.store.settings().imapAccount.maskedPassword.empty());

    // Verify settings.json on disk contains ZERO plaintext secrets
    const std::string rawDisk = readWholeFile(settingsPath);
    CC_CHECK(rawDisk.find("sk-super-secret-token-987654") == std::string::npos);
    CC_CHECK(rawDisk.find("imap-super-secret-pass-4321") == std::string::npos);
    CC_CHECK(rawDisk.find("imap.example.com:993") != std::string::npos);
    CC_CHECK(rawDisk.find("Slack.exe") != std::string::npos);

    // Verify remove button deletes custom quota source
    state.activePage = PageId::AiQuota;
    const std::string customSrcId = state.store.settings().aiQuotaSources[0].id;
    CC_CHECK(clickItem("btn_quota_remove_" + customSrcId));
    CC_CHECK(state.store.settings().aiQuotaSources.empty());

    // 3E. Narrow viewport reflow check (320px) with search results + text inputs
    state.viewportWidth = 320.0f;
    state.viewportHeight = 640.0f;
    state.searchInput.setText("quota");
    for (PageId p : {PageId::NotificationsDevices, PageId::AiQuota, PageId::MailVerify, PageId::System}) {
        state.activePage = p;
        const auto narrowTree = computeLayout(state, makeTheme(ThemeMode::Light));
        for (const auto& item : narrowTree.items) {
            CC_CHECK(item.rect.x >= -0.5f);
            CC_CHECK(item.rect.right() <= 320.5f);
        }
    }

    // 3F. Click-to-caret placement & Ctrl+C / Ctrl+X clipboard helpers (with password protection)
    {
        state.viewportWidth = 1200.0f;
        state.viewportHeight = 2400.0f;
        state.activePage = PageId::Island;
        state.searchInput.clear();
        CC_CHECK(clickItem("input_settings_search"));
        CC_CHECK(ctrl.onTextInput("HelloWorldTest"));
        CC_CHECK(state.searchInput.cursorByte == 14);

        const auto tree = ctrl.layout();
        const auto* searchItem = tree.findById("input_settings_search");
        CC_CHECK(searchItem != nullptr);
        const float cy = searchItem->rect.y + searchItem->rect.h * 0.5f;

        // Clicking near left padding places caret near start (not forced to end)
        ctrl.onPointerDown(searchItem->rect.x + 12.0f, cy);
        ctrl.onPointerUp(searchItem->rect.x + 12.0f, cy);
        CC_CHECK(state.searchInput.cursorByte < 14);

        // Clicking slightly into the text places caret strictly inside the string
        ctrl.onPointerDown(searchItem->rect.x + 12.0f + 36.0f, cy);
        ctrl.onPointerUp(searchItem->rect.x + 12.0f + 36.0f, cy);
        CC_CHECK(state.searchInput.cursorByte > 0 && state.searchInput.cursorByte < 14);

        // Copy & cut on plain text input
        const auto copied = ctrl.copyFocusedTextInput();
        CC_CHECK(copied == "HelloWorldTest");
        const auto cut = ctrl.cutFocusedTextInput();
        CC_CHECK(cut == "HelloWorldTest");
        CC_CHECK(state.searchInput.value.empty());

        // Password fields must refuse copy & cut
        state.activePage = PageId::MailVerify;
        CC_CHECK(clickItem("input_imap_password"));
        CC_CHECK(ctrl.onTextInput("secret-pass"));
        CC_CHECK(ctrl.copyFocusedTextInput().empty());
        CC_CHECK(ctrl.cutFocusedTextInput().empty());
        CC_CHECK(state.imapPasswordInput.value == "secret-pass");
        state.imapPasswordInput.clear();
    }

    fs::remove_all(tmpDir, ec);
    std::printf("text_input_test: ALL PASSED\n");
    return 0;
}
