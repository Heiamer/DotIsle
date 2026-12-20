#include "cc/layout.h"
#include "cc/state.h"
#include "cc/theme.h"
#include "cc/uia_tree.h"

#include "test_check.h"

#include <iostream>
#include <unordered_set>

using namespace dotisle::cc;

namespace {

void testOverviewControlsAndRoles() {
    ControlCenterState state{};
    state.store.settings().language = "zh-CN";
    state.activePage = PageId::Island;
    state.store.settings().alwaysOnTop = true;
    state.store.settings().hideWhenFullscreen = false;
    state.store.settings().islandOpacity = 85;
    state.themeMode = ThemeMode::Dark;

    const ThemeTokens theme = makeTheme(state.themeMode);
    const LayoutTree layout = computeLayout(state, theme);
    const UiaTreeSnapshot snapshot = buildUiaTreeSnapshot(layout, state);

    CC_CHECK(!snapshot.rootName.empty());
    CC_CHECK(!snapshot.nodes.empty());

    // Unique non-zero runtime IDs across all nodes
    std::unordered_set<std::int32_t> runtimeIds;
    for (const auto& node : snapshot.nodes) {
        CC_CHECK(node.runtimeId > 0);
        CC_CHECK(!node.id.empty());
        CC_CHECK(!node.name.empty());
        CC_CHECK(runtimeIds.insert(node.runtimeId).second);
    }

    // All 9 Navigation items -> TabItem
    const char* allNavIds[] = {
        "nav_island",   "nav_focus_clipboard", "nav_widgets",          "nav_music_lyrics", "nav_notifications_devices",
        "nav_ai_quota", "nav_mail_verify",     "nav_health_reminders", "nav_system",
    };
    for (const char* navId : allNavIds) {
        const auto* navNode = findUiaNodeById(snapshot, navId);
        CC_CHECK(navNode != nullptr);
        CC_CHECK(navNode->role == UiaRole::TabItem);
        CC_CHECK(navNode->isFocusable);
        CC_CHECK((navNode->patterns & kUiaPatternInvoke) != 0);
    }

    const auto* navIsland = findUiaNodeById(snapshot, "nav_island");
    CC_CHECK(navIsland != nullptr);
    CC_CHECK(navIsland->name == "灵动岛");
    CC_CHECK(navIsland->value == "已选中");

    const auto* navSystem = findUiaNodeById(snapshot, "nav_system");
    CC_CHECK(navSystem != nullptr);
    CC_CHECK(navSystem->role == UiaRole::TabItem);
    CC_CHECK(navSystem->name == "系统与更新");
    CC_CHECK(navSystem->value.empty());

    // Clickable FooterCard connection status pill -> Button with Invoke pattern
    const auto* footerPill = findUiaNodeById(snapshot, "nav_footer");
    CC_CHECK(footerPill != nullptr);
    CC_CHECK(footerPill->role == UiaRole::Button);
    CC_CHECK((footerPill->patterns & kUiaPatternInvoke) != 0);

    // COUI 17 unified Island page: no top sub-tab bar
    CC_CHECK(findUiaNodeById(snapshot, "seg_island_subtab") == nullptr);

    // Grouped basic control SwitchRows -> Switch with ToggleState
    const auto* tileTop = findUiaNodeById(snapshot, "tile_always_on_top");
    CC_CHECK(tileTop != nullptr);
    CC_CHECK(tileTop->role == UiaRole::Switch);
    CC_CHECK(tileTop->toggleState == UiaToggleState::On);
    CC_CHECK((tileTop->patterns & kUiaPatternToggle) != 0);

    const auto* tileFull = findUiaNodeById(snapshot, "tile_hide_fullscreen");
    CC_CHECK(tileFull != nullptr);
    CC_CHECK(tileFull->role == UiaRole::Switch);
    CC_CHECK(tileFull->toggleState == UiaToggleState::Off);

    // Hero SplitButton -> Button with Invoke pattern
    const auto* expandBtn = findUiaNodeById(snapshot, "hero_toggle_expand");
    CC_CHECK(expandBtn != nullptr);
    CC_CHECK(expandBtn->role == UiaRole::Button);
    CC_CHECK((expandBtn->patterns & kUiaPatternInvoke) != 0);
    CC_CHECK(expandBtn->isEnabled);

    // Thick slider -> Slider with RangeValue bounds
    const auto* opacitySlider = findUiaNodeById(snapshot, "slider_opacity");
    CC_CHECK(opacitySlider != nullptr);
    CC_CHECK(opacitySlider->role == UiaRole::Slider);
    CC_CHECK((opacitySlider->patterns & kUiaPatternRangeValue) != 0);
    CC_CHECK(opacitySlider->rangeMin == 30.0);
    CC_CHECK(opacitySlider->rangeMax == 100.0);
    CC_CHECK(opacitySlider->rangeValue == 85.0);
    CC_CHECK(!opacitySlider->value.empty());
}

void testSystemPageSwitchesAndStatusBanner() {
    ControlCenterState state{};
    state.store.settings().language = "zh-CN";
    state.activePage = PageId::System;
    state.store.settings().autoStart = true;
    state.systemStatusBanner = "诊断快照已导出至 Logs 目录";
    state.hotkeyConflictMessage = "Ctrl+Shift+V 已被剪贴板占用";
    state.live.softwareUpdate.phase = "downloading";
    state.live.softwareUpdate.version = "5.7.0";
    state.live.softwareUpdate.receivedBytes = 500;
    state.live.softwareUpdate.totalBytes = 1000;

    const ThemeTokens theme = makeTheme(state.themeMode);
    const LayoutTree layout = computeLayout(state, theme);
    const UiaTreeSnapshot snapshot = buildUiaTreeSnapshot(layout, state);

    const auto* autoStart = findUiaNodeById(snapshot, "sw_sys_autostart");
    CC_CHECK(autoStart != nullptr);
    CC_CHECK(autoStart->role == UiaRole::Switch);
    CC_CHECK(autoStart->toggleState == UiaToggleState::On);
    CC_CHECK(autoStart->isFocusable);

    const auto* updateCard = findUiaNodeById(snapshot, "card_sys_update_status");
    CC_CHECK(updateCard != nullptr);
    CC_CHECK(updateCard->role == UiaRole::StatusBar);
    CC_CHECK(updateCard->isLiveRegion);
    CC_CHECK(updateCard->liveSetting == UiaLiveSetting::Polite);

    const auto* bannerNode = findUiaNodeById(snapshot, "live_system_status_banner");
    CC_CHECK(bannerNode != nullptr);
    CC_CHECK(bannerNode->role == UiaRole::StatusBar);
    CC_CHECK(bannerNode->isLiveRegion);
    CC_CHECK(bannerNode->liveSetting == UiaLiveSetting::Polite);
    CC_CHECK(bannerNode->value == "诊断快照已导出至 Logs 目录");

    const auto* conflictNode = findUiaNodeById(snapshot, "live_hotkey_conflict");
    CC_CHECK(conflictNode != nullptr);
    CC_CHECK(conflictNode->role == UiaRole::StatusBar);
    CC_CHECK(conflictNode->isLiveRegion);
    CC_CHECK(conflictNode->liveSetting == UiaLiveSetting::Assertive);
    CC_CHECK(conflictNode->value == "Ctrl+Shift+V 已被剪贴板占用");
}

void testFocusLookupAndHitTesting() {
    ControlCenterState state{};
    state.activePage = PageId::Island;
    state.focusedId = "tile_always_on_top";

    const ThemeTokens theme = makeTheme(state.themeMode);
    const LayoutTree layout = computeLayout(state, theme);
    const UiaTreeSnapshot snapshot = buildUiaTreeSnapshot(layout, state);

    const auto* focused = findFocusedUiaNode(snapshot);
    CC_CHECK(focused != nullptr);
    CC_CHECK(focused->id == "tile_always_on_top");
    CC_CHECK(focused->isFocused);

    // Verify no other node is marked focused
    int focusedCount = 0;
    for (const auto& node : snapshot.nodes) {
        if (node.isFocused) ++focusedCount;
    }
    CC_CHECK(focusedCount == 1);

    // Hit testing the center of tile_always_on_top should return the tile (not its parent BentoCard)
    const float cx = focused->bounds.x + focused->bounds.w * 0.5f;
    const float cy = focused->bounds.y + focused->bounds.h * 0.5f;
    const auto* hit = hitTestUiaNode(snapshot, cx, cy);
    CC_CHECK(hit != nullptr);
    CC_CHECK(hit->id == "tile_always_on_top");

    // Hit testing outside viewport returns nullptr
    CC_CHECK(hitTestUiaNode(snapshot, -50.0f, -50.0f) == nullptr);
    CC_CHECK(hitTestUiaNode(snapshot, 5000.0f, 5000.0f) == nullptr);
}

void testLiveRegionDiffAndDeduplication() {
    ControlCenterState state{};
    state.store.settings().language = "zh-CN";
    state.activePage = PageId::System;
    const ThemeTokens theme = makeTheme(state.themeMode);

    auto makeSnap = [&]() { return buildUiaTreeSnapshot(computeLayout(state, theme), state); };

    UiaLiveRegionTracker tracker;
    const UiaTreeSnapshot snap0 = makeSnap();
    CC_CHECK(tracker.update(snap0).empty()); // Initial baseline does not announce

    // 1. systemStatusBanner appears -> polite announcement
    state.systemStatusBanner = "已同步至灵动岛主进程";
    const UiaTreeSnapshot snap1 = makeSnap();
    const auto diff1 = diffLiveRegionAnnouncements(snap0, snap1);
    CC_CHECK(diff1.size() == 1);
    CC_CHECK(diff1[0].channel == "system_status");
    CC_CHECK(diff1[0].text == "已同步至灵动岛主进程");
    CC_CHECK(!diff1[0].assertive);

    const auto tracked1 = tracker.update(snap1);
    CC_CHECK(tracked1.size() == 1);
    CC_CHECK(tracked1[0].text == "已同步至灵动岛主进程");

    // Repeating the same snapshot must deduplicate (no duplicate announcement)
    CC_CHECK(diffLiveRegionAnnouncements(snap1, snap1).empty());
    CC_CHECK(tracker.update(snap1).empty());

    // 2. hotkeyConflictMessage appears -> assertive announcement
    state.hotkeyConflictMessage = "Alt+Q 与快速提醒快捷键冲突";
    const UiaTreeSnapshot snap2 = makeSnap();
    const auto tracked2 = tracker.update(snap2);
    CC_CHECK(tracked2.size() == 1);
    CC_CHECK(tracked2[0].channel == "hotkey_conflict");
    CC_CHECK(tracked2[0].assertive);
    CC_CHECK(tracked2[0].text.find("Alt+Q 与快速提醒快捷键冲突") != std::string::npos);

    // Repeating conflict text must deduplicate
    CC_CHECK(tracker.update(snap2).empty());

    // 3. Software update progress & failure -> polite then assertive
    state.live.softwareUpdate.phase = "downloading";
    state.live.softwareUpdate.version = "5.8.0";
    state.live.softwareUpdate.receivedBytes = 250;
    state.live.softwareUpdate.totalBytes = 1000;
    const UiaTreeSnapshot snap3 = makeSnap();
    const auto tracked3 = tracker.update(snap3);
    CC_CHECK(tracked3.size() == 1);
    CC_CHECK(tracked3[0].channel == "software_update");
    CC_CHECK(!tracked3[0].assertive);
    CC_CHECK(tracked3[0].text.find("25%") != std::string::npos);

    // Same progress deduplicated
    CC_CHECK(tracker.update(snap3).empty());

    // Failure -> assertive
    state.live.softwareUpdate.phase = "failed";
    state.live.softwareUpdate.message = "SHA-256 校验失败";
    const UiaTreeSnapshot snap4 = makeSnap();
    const auto tracked4 = tracker.update(snap4);
    CC_CHECK(tracked4.size() == 1);
    CC_CHECK(tracked4[0].channel == "software_update");
    CC_CHECK(tracked4[0].assertive);
    CC_CHECK(tracked4[0].text.find("SHA-256 校验失败") != std::string::npos);
}

void testGlobalStatusBannerRoleAndLiveSetting() {
    // 1. Offline banner -> StatusBar + Polite LiveRegion
    ControlCenterState offlineState{};
    offlineState.activePage = PageId::Island;
    offlineState.live.connected = false;
    const ThemeTokens theme = makeTheme(offlineState.themeMode);
    const UiaTreeSnapshot offlineSnap = buildUiaTreeSnapshot(computeLayout(offlineState, theme), offlineState);

    const auto* offlineBanner = findUiaNodeById(offlineSnap, "global_status_banner");
    CC_CHECK(offlineBanner != nullptr);
    CC_CHECK(offlineBanner->role == UiaRole::StatusBar);
    CC_CHECK(offlineBanner->isLiveRegion);
    CC_CHECK(offlineBanner->liveSetting == UiaLiveSetting::Polite);
    CC_CHECK((offlineBanner->patterns & kUiaPatternValue) != 0);
    CC_CHECK(!offlineBanner->value.empty());

    // 2. Render tripped banner -> StatusBar + Assertive LiveRegion
    ControlCenterState trippedState{};
    trippedState.activePage = PageId::Island;
    trippedState.live.connected = true;
    trippedState.live.renderHealth.tripped = true;
    trippedState.live.renderHealth.failures = 3;
    trippedState.live.renderHealth.lastError = "DXGI_ERROR_DEVICE_REMOVED";
    const UiaTreeSnapshot trippedSnap = buildUiaTreeSnapshot(computeLayout(trippedState, theme), trippedState);

    const auto* trippedBanner = findUiaNodeById(trippedSnap, "global_status_banner");
    CC_CHECK(trippedBanner != nullptr);
    CC_CHECK(trippedBanner->role == UiaRole::StatusBar);
    CC_CHECK(trippedBanner->isLiveRegion);
    CC_CHECK(trippedBanner->liveSetting == UiaLiveSetting::Assertive);
    CC_CHECK(trippedBanner->value.find("DXGI_ERROR_DEVICE_REMOVED") != std::string::npos);

    const auto* retryBtn = findUiaNodeById(trippedSnap, "btn_global_render_retry");
    CC_CHECK(retryBtn != nullptr);
    CC_CHECK(retryBtn->role == UiaRole::Button);
    CC_CHECK((retryBtn->patterns & kUiaPatternInvoke) != 0);
}

void testTextInputRoleValueAndPasswordMasking() {
    // 1. Plain text input (settings search in left rail)
    ControlCenterState searchState{};
    searchState.activePage = PageId::Island;
    searchState.searchInput.value = "透明度";
    searchState.searchInput.cursorByte = searchState.searchInput.value.size();
    const ThemeTokens theme = makeTheme(searchState.themeMode);
    const UiaTreeSnapshot searchSnap = buildUiaTreeSnapshot(computeLayout(searchState, theme), searchState);

    const auto* searchNode = findUiaNodeById(searchSnap, "input_settings_search");
    CC_CHECK(searchNode != nullptr);
    CC_CHECK(searchNode->role == UiaRole::Edit);
    CC_CHECK(uiaRoleName(searchNode->role) == "Edit");
    CC_CHECK(searchNode->isEnabled);
    CC_CHECK(searchNode->isFocusable);
    CC_CHECK(!searchNode->isPassword);
    CC_CHECK((searchNode->patterns & kUiaPatternValue) != 0);
    CC_CHECK(!searchNode->name.empty());
    CC_CHECK(searchNode->name != "透明度");
    CC_CHECK(searchNode->value == "透明度");

    // 2. Password/secret inputs on AiQuota & MailVerify pages must never expose plaintext
    ControlCenterState aiState{};
    aiState.activePage = PageId::AiQuota;
    const UiaTreeSnapshot emptyAiSnap = buildUiaTreeSnapshot(computeLayout(aiState, theme), aiState);

    const auto* emptyKeyNode = findUiaNodeById(emptyAiSnap, "input_quota_source_key");
    CC_CHECK(emptyKeyNode != nullptr);
    CC_CHECK(emptyKeyNode->role == UiaRole::Edit);
    CC_CHECK(emptyKeyNode->isPassword);
    CC_CHECK(emptyKeyNode->value.empty());

    ControlCenterState mailState{};
    mailState.activePage = PageId::MailVerify;
    const UiaTreeSnapshot emptyMailSnap = buildUiaTreeSnapshot(computeLayout(mailState, theme), mailState);

    const auto* emptyPwdNode = findUiaNodeById(emptyMailSnap, "input_imap_password");
    CC_CHECK(emptyPwdNode != nullptr);
    CC_CHECK(emptyPwdNode->role == UiaRole::Edit);
    CC_CHECK(emptyPwdNode->isPassword);
    CC_CHECK(emptyPwdNode->value.empty());

    const std::string apiSecret = "sk-live-secret-token-987654";
    const std::string imapSecret = "imap-app-password-xyz789";
    aiState.customQuotaKeyInput.value = apiSecret;
    aiState.customQuotaKeyInput.cursorByte = apiSecret.size();
    mailState.imapPasswordInput.value = imapSecret;
    mailState.imapPasswordInput.cursorByte = imapSecret.size();

    const UiaTreeSnapshot filledAiSnap = buildUiaTreeSnapshot(computeLayout(aiState, theme), aiState);
    const auto* keyNode = findUiaNodeById(filledAiSnap, "input_quota_source_key");
    CC_CHECK(keyNode != nullptr);
    CC_CHECK(keyNode->role == UiaRole::Edit);
    CC_CHECK(keyNode->isFocusable);
    CC_CHECK(keyNode->isPassword);
    CC_CHECK((keyNode->patterns & kUiaPatternValue) != 0);
    CC_CHECK(keyNode->value == "••••••••");
    CC_CHECK(keyNode->name.find(apiSecret) == std::string::npos);
    CC_CHECK(keyNode->value.find(apiSecret) == std::string::npos);
    CC_CHECK(keyNode->helpText.find(apiSecret) == std::string::npos);

    const UiaTreeSnapshot filledMailSnap = buildUiaTreeSnapshot(computeLayout(mailState, theme), mailState);
    const auto* pwdNode = findUiaNodeById(filledMailSnap, "input_imap_password");
    CC_CHECK(pwdNode != nullptr);
    CC_CHECK(pwdNode->role == UiaRole::Edit);
    CC_CHECK(pwdNode->isFocusable);
    CC_CHECK(pwdNode->isPassword);
    CC_CHECK((pwdNode->patterns & kUiaPatternValue) != 0);
    CC_CHECK(pwdNode->value == "••••••••");
    CC_CHECK(pwdNode->name.find(imapSecret) == std::string::npos);
    CC_CHECK(pwdNode->value.find(imapSecret) == std::string::npos);
    CC_CHECK(pwdNode->helpText.find(imapSecret) == std::string::npos);
}

void testStatusBannerSeverityLiveSettingAndAnnouncements() {
    ControlCenterState state{};
    state.viewportWidth = 1120.0f;
    state.viewportHeight = 820.0f;
    state.activePage = PageId::System;
    state.live.connected = true;
    state.store.settings().language = "en-US";
    const ThemeTokens theme = makeTheme(ThemeMode::Dark);

    // Info severity -> Polite live setting on both global_status_banner and live_system_status_banner
    state.setStatusBanner("Settings saved", StatusBannerSeverity::Info);
    const auto infoTree = computeLayout(state, theme);
    const auto infoSnap = buildUiaTreeSnapshot(infoTree, state);
    const auto* globalInfo = findUiaNodeById(infoSnap, "global_status_banner");
    const auto* liveInfo = findUiaNodeById(infoSnap, "live_system_status_banner");
    CC_CHECK(globalInfo != nullptr && globalInfo->liveSetting == UiaLiveSetting::Polite);
    CC_CHECK(liveInfo != nullptr && liveInfo->liveSetting == UiaLiveSetting::Polite);

    // Error severity with English text (no Chinese keywords) -> Assertive live setting + assertive announcement
    state.setStatusBanner("Network request timed out", StatusBannerSeverity::Error);
    const auto errTree = computeLayout(state, theme);
    const auto errSnap = buildUiaTreeSnapshot(errTree, state);
    const auto* globalErr = findUiaNodeById(errSnap, "global_status_banner");
    const auto* liveErr = findUiaNodeById(errSnap, "live_system_status_banner");
    CC_CHECK(globalErr != nullptr && globalErr->liveSetting == UiaLiveSetting::Assertive);
    CC_CHECK(liveErr != nullptr && liveErr->liveSetting == UiaLiveSetting::Assertive);

    const auto announcements = diffLiveRegionAnnouncements(infoSnap, errSnap);
    bool sawAssertive = false;
    for (const auto& ann : announcements) {
        if (ann.channel == "system_status" && ann.assertive &&
            ann.text.find("Network request timed out") != std::string::npos) {
            sawAssertive = true;
        }
    }
    CC_CHECK(sawAssertive);
}

void testUiaSyncGatingAndLocaleParity() {
    // 1. On-demand gating: skip when no active client unless force == true (first WM_GETOBJECT).
    CC_CHECK(!shouldSyncUiaSnapshot(false, false));
    CC_CHECK(shouldSyncUiaSnapshot(false, true));
    CC_CHECK(shouldSyncUiaSnapshot(true, false));
    CC_CHECK(shouldSyncUiaSnapshot(true, true));

    // 2. Single-resolved locale parity across zh-CN, en-US, and auto.
    const ThemeTokens theme = makeTheme(ThemeMode::Light);
    for (const char* lang : {"zh-CN", "en-US", "auto"}) {
        ControlCenterState st{};
        st.store.settings().language = lang;
        st.activePage = PageId::Island;
        st.store.settings().alwaysOnTop = true;
        st.store.settings().hideWhenFullscreen = false;
        const LayoutTree layout = computeLayout(st, theme);
        const UiaTreeSnapshot snap = buildUiaTreeSnapshot(layout, st);
        CC_CHECK(!snap.rootName.empty());
        const auto* navIsland = findUiaNodeById(snap, "nav_island");
        const auto* tileTop = findUiaNodeById(snap, "tile_always_on_top");
        const auto* tileFull = findUiaNodeById(snap, "tile_hide_fullscreen");
        CC_CHECK(navIsland != nullptr && !navIsland->value.empty());
        CC_CHECK(tileTop != nullptr && !tileTop->value.empty());
        CC_CHECK(tileFull != nullptr && !tileFull->value.empty());
        CC_CHECK(tileTop->value != tileFull->value);
    }
}

void testSponsorCardStructuredUiaNodes() {
    ControlCenterState state{};
    state.store.settings().language = "zh-CN";
    state.viewportWidth = 1200.0f;
    state.viewportHeight = 820.0f;
    state.activePage = PageId::System;
    state.textScaleFactor = 2.0f;

    const ThemeTokens theme = makeTheme(ThemeMode::Light);
    const LayoutTree layout = computeLayout(state, theme);
    const UiaTreeSnapshot snapshot = buildUiaTreeSnapshot(layout, state);

    const auto* card = findUiaNodeById(snapshot, "card_system_sponsor");
    const auto* header = findUiaNodeById(snapshot, "card_system_sponsor_header");
    const auto* note = findUiaNodeById(snapshot, "card_system_sponsor_note");
    const auto* wechat = findUiaNodeById(snapshot, "card_system_sponsor_wechat");
    const auto* alipay = findUiaNodeById(snapshot, "card_system_sponsor_alipay");
    const auto* wall = findUiaNodeById(snapshot, "card_system_sponsor_wall");

    CC_CHECK(card != nullptr && card->role == UiaRole::Group);
    CC_CHECK(header != nullptr && header->role == UiaRole::Text && header->name == "支持与赞助");
    CC_CHECK(note != nullptr && note->role == UiaRole::Text && !note->value.empty());
    CC_CHECK(wechat != nullptr && wechat->role == UiaRole::Group && wechat->value == "WeChat");
    CC_CHECK(alipay != nullptr && alipay->role == UiaRole::Group && alipay->value == "Alipay");
    CC_CHECK(wall != nullptr && wall->role == UiaRole::Group &&
             wall->value.find("爱发电用户_cd84b") != std::string::npos);

    // Every structured child node must have a unique runtime ID and bounds contained within the parent SponsorCard.
    std::unordered_set<std::int32_t> ids;
    for (const auto* n : {card, header, note, wechat, alipay, wall}) {
        CC_CHECK(ids.insert(n->runtimeId).second);
        CC_CHECK(n->bounds.w > 0.0f && n->bounds.h > 0.0f);
        CC_CHECK(n->bounds.x >= card->bounds.x - 0.5f);
        CC_CHECK(n->bounds.right() <= card->bounds.right() + 0.5f);
        CC_CHECK(n->bounds.y >= card->bounds.y - 0.5f);
        CC_CHECK(n->bounds.bottom() <= card->bounds.bottom() + 0.5f);
    }
}

} // namespace

int main() {
    testOverviewControlsAndRoles();
    testSystemPageSwitchesAndStatusBanner();
    testFocusLookupAndHitTesting();
    testLiveRegionDiffAndDeduplication();
    testGlobalStatusBannerRoleAndLiveSetting();
    testTextInputRoleValueAndPasswordMasking();
    testStatusBannerSeverityLiveSettingAndAnnouncements();
    testUiaSyncGatingAndLocaleParity();
    testSponsorCardStructuredUiaNodes();
    std::cout << "uia_tree_test: all checks passed\n";
    return 0;
}
