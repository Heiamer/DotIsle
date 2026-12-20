#include "cc/layout.h"

#include "test_check.h"
#include <cmath>
#include <iostream>
#include <unordered_set>

namespace {

bool rectsOverlap(const dotisle::cc::Rect& a, const dotisle::cc::Rect& b) {
    constexpr float eps = 0.5f;
    return (a.x + eps < b.right()) && (a.right() - eps > b.x) && (a.y + eps < b.bottom()) && (a.bottom() - eps > b.y);
}

} // namespace

int main() {
    using namespace dotisle::cc;

    const auto theme = makeTheme(ThemeMode::Light);

    // 1. Desktop wide viewport (1200x760) Island page: COUI 17 single-column grouped cards, 224px nav rail, 9 nav items
    {
        ControlCenterState st{};
        st.viewportWidth = 1200.0f;
        st.viewportHeight = 760.0f;
        st.activePage = PageId::Island;

        const auto tree = computeLayout(st, theme);
        CC_CHECK(!tree.twoColumnBento);
        CC_CHECK(std::abs(tree.navRailRect.w - 224.0f) < 0.5f);
        CC_CHECK(std::abs(tree.contentViewportRect.x - 224.0f) < 0.5f);
        CC_CHECK(tree.findById("seg_island_subtab") == nullptr);

        // Verify all 9 nav items + 3 group labels + clickable footer
        for (const char* navId :
             {"nav_island", "nav_focus_clipboard", "nav_widgets", "nav_music_lyrics", "nav_notifications_devices",
              "nav_ai_quota", "nav_mail_verify", "nav_health_reminders", "nav_system"}) {
            CC_CHECK(tree.findById(navId) != nullptr);
        }
        const auto* footer = tree.findById("nav_footer");
        CC_CHECK(footer != nullptr && footer->interactive);

        const auto* hero = tree.findById("hero_preview");
        const auto* toggles = tree.findById("card_quick_toggles");
        const auto* dims = tree.findById("card_dimensions");
        const auto* previewLink = tree.findById("hero_toggle_expand");
        CC_CHECK(hero && toggles && dims && previewLink);
        CC_CHECK(previewLink->kind == LayoutItemKind::HeroActionButton);
        CC_CHECK(previewLink->badge == "link");

        // Hero spans full content inner width and cards stack cleanly in single column with zero overlap
        CC_CHECK(hero->rect.w > 900.0f);
        CC_CHECK(toggles->rect.y >= hero->rect.bottom() + 12.0f);
        CC_CHECK(dims->rect.y >= toggles->rect.bottom() + 12.0f);
        CC_CHECK(!rectsOverlap(toggles->rect, dims->rect));

        // 4 grouped SwitchRow items inside toggles card: zero overlap
        const auto* t1 = tree.findById("tile_island_visible");
        const auto* t2 = tree.findById("tile_always_on_top");
        const auto* t3 = tree.findById("tile_hide_fullscreen");
        const auto* t4 = tree.findById("tile_animation");
        CC_CHECK(t1 && t2 && t3 && t4);
        CC_CHECK(t1->kind == LayoutItemKind::SwitchRow);
        CC_CHECK(t2->kind == LayoutItemKind::SwitchRow);
        CC_CHECK(t3->kind == LayoutItemKind::SwitchRow);
        CC_CHECK(t4->kind == LayoutItemKind::SwitchRow);
        CC_CHECK(!rectsOverlap(t1->rect, t2->rect));
        CC_CHECK(!rectsOverlap(t2->rect, t3->rect));
        CC_CHECK(!rectsOverlap(t3->rect, t4->rect));
        CC_CHECK(t1->rect.x >= toggles->rect.x && t2->rect.right() <= toggles->rect.right());

        // Zero duplicate item IDs on Island page and duplicate controls removed
        std::unordered_set<std::string> seenIds;
        for (const auto& item : tree.items) {
            if (!item.id.empty()) {
                CC_CHECK(seenIds.insert(item.id).second);
            }
        }
        CC_CHECK(tree.findById("sw_hide_fullscreen") == nullptr);
        CC_CHECK(tree.findById("card_lyrics_material") == nullptr);
        CC_CHECK(tree.findById("app_mat_smoked") == nullptr);
        CC_CHECK(tree.findById("app_mat_light") == nullptr);
        CC_CHECK(tree.findById("app_mat_acrylic") == nullptr);
        CC_CHECK(tree.findById("slider_app_opacity") == nullptr);
        CC_CHECK(tree.findById("slider_capsule_radius") == nullptr);

        // Unified optical material & frost card retains primary IDs and 92px MaterialCard height
        for (const char* matId : {"mat_smoked", "mat_light", "mat_acrylic"}) {
            const auto* mat = tree.findById(matId);
            CC_CHECK(mat != nullptr);
            CC_CHECK(mat->kind == LayoutItemKind::MaterialCard);
            CC_CHECK(mat->rect.h >= 90.0f);
        }
        for (const char* uniqueId :
             {"slider_opacity", "slider_radius", "slider_card_frost", "slider_card_acrylic", "slider_expanded_radius",
              "sw_cover_overlay", "sw_music_glow", "sw_high_contrast", "sw_reduce_motion"}) {
            CC_CHECK(tree.findById(uniqueId) != nullptr);
        }

        // All five Island segmented controls pass the >= 54px top-label height gate
        for (const char* segId : {"seg_dock_mode", "seg_persistent_style", "seg_persistent_theme", "seg_pill_order",
                                  "seg_multi_monitor_mode"}) {
            const auto* seg = tree.findById(segId);
            CC_CHECK(seg != nullptr);
            CC_CHECK(seg->kind == LayoutItemKind::SegmentedControl);
            CC_CHECK(seg->rect.h >= 54.0f);
            CC_CHECK(!seg->title.empty());
        }
    }

    // 2. Narrow viewport (820x640) collapses gracefully to 1 column with zero overlap
    {
        ControlCenterState st{};
        st.viewportWidth = 820.0f;
        st.viewportHeight = 640.0f;
        st.activePage = PageId::Island;

        const auto tree = computeLayout(st, theme);
        CC_CHECK(!tree.twoColumnBento);
        const auto* toggles = tree.findById("card_quick_toggles");
        const auto* dims = tree.findById("card_dimensions");
        CC_CHECK(toggles && dims);
        CC_CHECK(dims->rect.y >= toggles->rect.bottom() + 10.0f);
        CC_CHECK(!rectsOverlap(toggles->rect, dims->rect));
    }

    // 3. Focus & Clipboard page: CircularProgressRing + COUI capsule buttons + Clipboard + File Shelf
    {
        ControlCenterState st{};
        st.viewportWidth = 1200.0f;
        st.viewportHeight = 760.0f;
        st.activePage = PageId::FocusClipboard;

        const auto tree = computeLayout(st, theme);
        const auto* focusCard = tree.findById("card_focus_timer");
        const auto* ring = tree.findById("ring_focus_progress");
        const auto* startBtn = tree.findById("btn_focus_start_pause");
        const auto* resetBtn = tree.findById("btn_focus_reset");
        const auto* cbCard = tree.findById("card_clipboard_history");
        const auto* shelfCard = tree.findById("card_file_shelf");
        const auto* calCard = tree.findById("card_calendar_sync");
        CC_CHECK(focusCard && ring && startBtn && resetBtn && cbCard && shelfCard && calCard);
        CC_CHECK(ring->kind == LayoutItemKind::CircularProgressRing);
        CC_CHECK(startBtn->kind == LayoutItemKind::HeroActionButton);
        CC_CHECK(resetBtn->kind == LayoutItemKind::HeroActionButton);
        CC_CHECK(!rectsOverlap(startBtn->rect, resetBtn->rect));
        CC_CHECK(!rectsOverlap(focusCard->rect, cbCard->rect));
        CC_CHECK(!rectsOverlap(shelfCard->rect, calCard->rect));
    }

    // 4. Desktop Widgets page (Phase 2): wide & narrow viewports, zero overlap, zero out-of-bounds
    {
        ControlCenterState st{};
        st.viewportWidth = 1200.0f;
        st.viewportHeight = 860.0f;
        st.activePage = PageId::Widgets;
        st.live.displays = {
            {"DISPLAY1", R"(\\.\DISPLAY1)", "主屏", true},
            {"DISPLAY2", R"(\\.\DISPLAY2)", "副屏", false},
        };
        st.store.settings().desktopWidgets = {
            {"w-music-1", "music", "medium", "solidDark", 0.95, 1.25, 32, 32, "", false, false, "", 0,
             JsonValue::object()},
            {"w-clock-1", "clock", "small", "solidLight", 1.0, 1.25, 420, 32, "DISPLAY2", false, true, "", 0,
             JsonValue::object()},
        };
        st.selectedWidgetId = "w-music-1";

        const auto wideTree = computeLayout(st, theme);
        CC_CHECK(!wideTree.twoColumnBento);
        const auto* activeCard = wideTree.findById("card_active_widgets");
        const auto* editorCard = wideTree.findById("card_widget_editor");
        const auto* galleryCard = wideTree.findById("card_widget_gallery");
        const auto* w1 = wideTree.findById("wcard_select_w-music-1");
        const auto* w2 = wideTree.findById("wcard_select_w-clock-1");
        const auto* segSize = wideTree.findById("seg_widget_size");
        const auto* slOp = wideTree.findById("slider_widget_opacity");
        const auto* g1 = wideTree.findById("wgallery_add_clock");
        const auto* g2 = wideTree.findById("wgallery_add_analogClock");
        const auto* g3 = wideTree.findById("wgallery_add_worldClock");
        CC_CHECK(activeCard && editorCard && galleryCard);
        CC_CHECK(w1 && w2 && segSize && slOp && g1 && g2 && g3);

        // Top-to-bottom single-column section ordering with zero overlap
        CC_CHECK(editorCard->rect.y >= activeCard->rect.bottom() + 12.0f);
        CC_CHECK(galleryCard->rect.y >= editorCard->rect.bottom() + 12.0f);
        CC_CHECK(!rectsOverlap(w1->rect, w2->rect));
        CC_CHECK(!rectsOverlap(segSize->rect, slOp->rect));
        CC_CHECK(!rectsOverlap(g1->rect, g2->rect));
        CC_CHECK(!rectsOverlap(g2->rect, g3->rect));
        CC_CHECK(g1->rect.x >= galleryCard->rect.x && g3->rect.right() <= galleryCard->rect.right() + 0.5f);

        // Narrow viewport (760x640) collapses gracefully to single column with zero overlap
        st.viewportWidth = 760.0f;
        st.viewportHeight = 640.0f;
        const auto narrowTree = computeLayout(st, theme);
        CC_CHECK(!narrowTree.twoColumnBento);
        const auto* nw1 = narrowTree.findById("wcard_select_w-music-1");
        const auto* nw2 = narrowTree.findById("wcard_select_w-clock-1");
        const auto* nSegSize = narrowTree.findById("seg_widget_size");
        const auto* nSlOp = narrowTree.findById("slider_widget_opacity");
        const auto* ng1 = narrowTree.findById("wgallery_add_clock");
        const auto* ng2 = narrowTree.findById("wgallery_add_analogClock");
        CC_CHECK(nw1 && nw2 && nSegSize && nSlOp && ng1 && ng2);
        CC_CHECK(!rectsOverlap(nw1->rect, nw2->rect));
        CC_CHECK(nw2->rect.y >= nw1->rect.bottom() + 8.0f);
        CC_CHECK(!rectsOverlap(nSegSize->rect, nSlOp->rect));
        CC_CHECK(!rectsOverlap(ng1->rect, ng2->rect));
        CC_CHECK(ng2->rect.y >= ng1->rect.bottom() + 8.0f);
    }

    // 5. Island Appearance cards (unified single-column) + Music & Lyrics Typography: zero overlap
    {
        ControlCenterState st{};
        st.viewportWidth = 1200.0f;
        st.viewportHeight = 1380.0f;
        st.activePage = PageId::Island;
        st.live.expanded = true;

        const auto wideTree = computeLayout(st, theme);
        CC_CHECK(!wideTree.twoColumnBento);

        const auto* hero = wideTree.findById("hero_preview");
        const auto* monetCard = wideTree.findById("card_theme_monet");
        const auto* matCard = wideTree.findById("card_material_frost");
        const auto* swBlue = wideTree.findById("swatch_blue");
        const auto* swMint = wideTree.findById("swatch_mint");
        const auto* slFrost = wideTree.findById("slider_card_frost");
        CC_CHECK(hero && monetCard && matCard);
        CC_CHECK(swBlue && swMint && slFrost);

        CC_CHECK(monetCard->rect.y >= hero->rect.bottom() + 12.0f);
        CC_CHECK(matCard->rect.y >= monetCard->rect.bottom() + 12.0f);
        CC_CHECK(!rectsOverlap(monetCard->rect, matCard->rect));
        CC_CHECK(!rectsOverlap(swBlue->rect, swMint->rect));

        // Music & Lyrics page carries typography + transport controls
        st.activePage = PageId::MusicLyrics;
        const auto musicTree = computeLayout(st, theme);
        const auto* npCard = musicTree.findById("card_music_now_playing");
        const auto* visCard = musicTree.findById("card_music_visuals");
        const auto* typoCard = musicTree.findById("card_typography");
        const auto* fontNoto = musicTree.findById("font_noto");
        const auto* fontSegoe = musicTree.findById("font_segoe");
        const auto* typoPreview = musicTree.findById("typo_preview");
        CC_CHECK(npCard && visCard && typoCard && fontNoto && fontSegoe && typoPreview);
        CC_CHECK(!rectsOverlap(npCard->rect, visCard->rect));
        CC_CHECK(!rectsOverlap(fontNoto->rect, fontSegoe->rect));
        CC_CHECK(typoPreview->rect.y >= fontNoto->rect.bottom() + 8.0f);
    }

    // 6. Notifications & Devices + AI Quota (all 28 providers) + Health Reminders (CircularProgressRing)
    {
        ControlCenterState st{};
        st.activePage = PageId::NotificationsDevices;
        st.viewportWidth = 1200.0f;
        st.viewportHeight = 1660.0f;
        st.live.unreadNotificationCount = 2;
        st.live.notificationHistory = {
            NotificationHistoryItem{.id = "m1",
                                    .kind = "notice",
                                    .appId = "",
                                    .sourceId = "",
                                    .appName = "Feishu",
                                    .title = "评审会议",
                                    .body = "15:00 开始",
                                    .date = "2026-12-18",
                                    .clock = "14:55",
                                    .todoId = "",
                                    .unread = true},
            NotificationHistoryItem{.id = "m2",
                                    .kind = "todo",
                                    .appId = "",
                                    .sourceId = "",
                                    .appName = "DotIsle",
                                    .title = "版本发布",
                                    .body = "检查测试结果",
                                    .date = "2026-12-18",
                                    .clock = "13:20",
                                    .todoId = "",
                                    .unread = false},
        };
        st.live.aiQuotaReadings = {
            AiQuotaReading{.id = "q1",
                           .provider = "codex",
                           .name = "Codex",
                           .plan = "Pro",
                           .status = "ok",
                           .percent = 80,
                           .detail = "5h 80%",
                           .needsAuth = false},
        };

        const auto notifTree = computeLayout(st, theme);
        CC_CHECK(!notifTree.twoColumnBento);
        const auto* cardNotif = notifTree.findById("card_notif_rules");
        const auto* cardDev = notifTree.findById("card_devices_reminders");
        const auto* cardInbox = notifTree.findById("card_mailbox_inbox");
        const auto* row1 = notifTree.findById("inbox_row_m1");
        const auto* row2 = notifTree.findById("inbox_row_m2");
        CC_CHECK(cardNotif && cardDev && cardInbox && row1 && row2);
        CC_CHECK(!rectsOverlap(cardNotif->rect, cardDev->rect));
        CC_CHECK(!rectsOverlap(row1->rect, row2->rect));

        // AI Quota page renders ALL 28 providers from quotaProviderCatalog()
        st.activePage = PageId::AiQuota;
        const auto quotaTree = computeLayout(st, theme);
        CC_CHECK(quotaTree.findById("card_ai_quota") != nullptr);
        CC_CHECK(quotaTree.findById("card_quota_custom_source") != nullptr);
        CC_CHECK(quotaTree.findById("card_ai_session_monitor") != nullptr);
        int providerChipCount = 0;
        for (const auto& item : quotaTree.items) {
            if (item.id.starts_with("quota_agent_")) ++providerChipCount;
        }
        CC_CHECK(providerChipCount == static_cast<int>(quotaProviderCatalog().size()));
        CC_CHECK(providerChipCount >= 28);

        // Health Reminders page renders 12px hydration CircularProgressRing
        st.activePage = PageId::HealthReminders;
        const auto healthTree = computeLayout(st, theme);
        const auto* hydRing = healthTree.findById("ring_hydration_progress");
        CC_CHECK(hydRing != nullptr && hydRing->kind == LayoutItemKind::CircularProgressRing);
        CC_CHECK(healthTree.findById("card_health_hydration") != nullptr);
        CC_CHECK(healthTree.findById("card_health_sedentary") != nullptr);
    }

    // 7. Phase 5 (System, Hotkeys, Updates & About) wide + narrow Bento layout
    {
        ControlCenterState st{};
        st.activePage = PageId::System;
        st.viewportWidth = 1200.0f;
        st.viewportHeight = 1480.0f;
        st.live.version = "5.7.0";
        st.live.softwareUpdate.phase = "available";
        st.live.softwareUpdate.version = "v5.8.0";

        const auto wideTree = computeLayout(st, theme);
        CC_CHECK(!wideTree.twoColumnBento);

        const auto* hero = wideTree.findById("card_system_hero");
        const auto* cardBehavior = wideTree.findById("card_system_behavior");
        const auto* cardUpdates = wideTree.findById("card_system_updates");
        const auto* cardAbout = wideTree.findById("card_system_about");
        const auto* cardSponsor = wideTree.findById("card_system_sponsor");
        const auto* cardHotkeys = wideTree.findById("card_system_hotkeys");
        const auto* hk1 = wideTree.findById("hk_row_QuickReminderHotkey");
        const auto* hk5 = wideTree.findById("hk_row_ClipboardHotkey");

        CC_CHECK(hero && cardBehavior && cardUpdates && cardAbout && cardSponsor && cardHotkeys);
        CC_CHECK(cardSponsor->kind == LayoutItemKind::SponsorCard);
        CC_CHECK(cardSponsor->sponsorNames.size() == 1 && cardSponsor->sponsorNames[0] == "💖 爱发电用户_cd84b");
        CC_CHECK(hk1 && hk5);

        CC_CHECK(cardUpdates->rect.y >= cardBehavior->rect.bottom() + 12.0f);
        CC_CHECK(!rectsOverlap(cardBehavior->rect, cardUpdates->rect));
        CC_CHECK(cardAbout->rect.y >= cardUpdates->rect.bottom() + 12.0f);
        CC_CHECK(!rectsOverlap(cardUpdates->rect, cardAbout->rect));
        CC_CHECK(cardHotkeys->rect.y >= cardAbout->rect.bottom() + 12.0f);
        CC_CHECK(cardSponsor->rect.y >= cardHotkeys->rect.bottom() + 12.0f);
        CC_CHECK(!rectsOverlap(cardHotkeys->rect, cardSponsor->rect));
        CC_CHECK(!rectsOverlap(hk1->rect, hk5->rect));

        // Narrow viewport (< 840px) collapses cleanly to single column with zero overlap
        st.viewportWidth = 760.0f;
        st.viewportHeight = 680.0f;
        const auto narrowTree = computeLayout(st, theme);
        CC_CHECK(!narrowTree.twoColumnBento);
        const auto* nBeh = narrowTree.findById("card_system_behavior");
        const auto* nUpd = narrowTree.findById("card_system_updates");
        const auto* nAbt = narrowTree.findById("card_system_about");
        const auto* nSpn = narrowTree.findById("card_system_sponsor");
        const auto* nHk = narrowTree.findById("card_system_hotkeys");
        CC_CHECK(nBeh && nUpd && nAbt && nSpn && nHk);
        CC_CHECK(nUpd->rect.y >= nBeh->rect.bottom() + 12.0f);
        CC_CHECK(nAbt->rect.y >= nUpd->rect.bottom() + 12.0f);
        CC_CHECK(nHk->rect.y >= nAbt->rect.bottom() + 12.0f);
        CC_CHECK(nSpn->rect.y >= nHk->rect.bottom() + 12.0f);
        CC_CHECK(!rectsOverlap(nBeh->rect, nUpd->rect));
        CC_CHECK(!rectsOverlap(nUpd->rect, nAbt->rect));
        CC_CHECK(!rectsOverlap(nAbt->rect, nHk->rect));
        CC_CHECK(!rectsOverlap(nHk->rect, nSpn->rect));
    }

    // 8. WCAG 2.2 SC 1.4.4: TextScaleFactor 1.5x and 2.0x scale row heights and total height with zero overlap
    {
        ControlCenterState st{};
        st.viewportWidth = 1200.0f;
        st.viewportHeight = 760.0f;
        st.activePage = PageId::Island;

        st.textScaleFactor = 1.0f;
        const auto tree10 = computeLayout(st, theme);

        st.textScaleFactor = 1.5f;
        const auto tree15 = computeLayout(st, theme);

        st.textScaleFactor = 2.0f;
        const auto tree20 = computeLayout(st, theme);

        CC_CHECK(tree15.contentTotalHeight > tree10.contentTotalHeight * 1.25f);
        CC_CHECK(tree20.contentTotalHeight > tree15.contentTotalHeight * 1.15f);

        const auto* hdr10 = tree10.findById("page_header");
        const auto* hdr15 = tree15.findById("page_header");
        const auto* hdr20 = tree20.findById("page_header");
        CC_CHECK(hdr10 && hdr15 && hdr20);
        CC_CHECK(hdr15->rect.h >= hdr10->rect.h * 1.45f);
        CC_CHECK(hdr20->rect.h >= hdr10->rect.h * 1.95f);

        const auto* sl10 = tree10.findById("slider_opacity");
        const auto* sl20 = tree20.findById("slider_opacity");
        CC_CHECK(sl10 && sl20);
        CC_CHECK(sl20->rect.h >= sl10->rect.h * 1.95f);

        // Zero overlap between stacked Bento cards at 200% text scale
        const auto* toggles20 = tree20.findById("card_quick_toggles");
        const auto* dims20 = tree20.findById("card_dimensions");
        const auto* hero20 = tree20.findById("hero_preview");
        CC_CHECK(toggles20 && dims20 && hero20);
        CC_CHECK(!rectsOverlap(hero20->rect, toggles20->rect));
        CC_CHECK(!rectsOverlap(toggles20->rect, dims20->rect));

        // SponsorCard dynamically grows with TextScaleFactor (1.0x -> 1.5x -> 2.0x) to prevent text clipping
        st.activePage = PageId::System;
        st.textScaleFactor = 1.0f;
        const auto sys10 = computeLayout(st, theme);
        st.textScaleFactor = 1.5f;
        const auto sys15 = computeLayout(st, theme);
        st.textScaleFactor = 2.0f;
        const auto sys20 = computeLayout(st, theme);
        const auto* sp10 = sys10.findById("card_system_sponsor");
        const auto* sp15 = sys15.findById("card_system_sponsor");
        const auto* sp20 = sys20.findById("card_system_sponsor");
        CC_CHECK(sp10 && sp15 && sp20);
        CC_CHECK(sp15->rect.h > sp10->rect.h + 80.0f);
        CC_CHECK(sp20->rect.h > sp15->rect.h + 80.0f);
    }

    // 9. WCAG 2.2 SC 1.4.10: Narrow viewport reflow (320px / 360px / 480px) across all 9 pages with zero overflow
    {
        for (float narrowW : {320.0f, 360.0f, 480.0f}) {
            for (PageId page : {PageId::Island, PageId::FocusClipboard, PageId::Widgets, PageId::MusicLyrics,
                                PageId::NotificationsDevices, PageId::AiQuota, PageId::MailVerify,
                                PageId::HealthReminders, PageId::System}) {
                ControlCenterState st{};
                st.viewportWidth = narrowW;
                st.viewportHeight = 640.0f;
                st.activePage = page;

                const auto tree = computeLayout(st, theme);
                CC_CHECK(std::abs(tree.viewportWidth - narrowW) < 0.5f);
                CC_CHECK(!tree.twoColumnBento);

                // Compact top navigation bar spans full viewport width above content viewport
                CC_CHECK(std::abs(tree.navRailRect.w - narrowW) < 0.5f);
                CC_CHECK(tree.contentViewportRect.x < 0.5f);
                CC_CHECK(tree.contentViewportRect.y >= tree.navRailRect.bottom() - 0.5f);
                CC_CHECK(std::abs(tree.contentViewportRect.w - narrowW) < 0.5f);

                // Every layout item must fit horizontally within [0, narrowW] without overflow
                for (const auto& item : tree.items) {
                    CC_CHECK(item.rect.x >= -0.5f);
                    CC_CHECK(item.rect.right() <= narrowW + 0.5f);
                }
            }
        }
    }

    // 10. Global status banner across all 9 pages (offline, renderHealth.tripped, systemStatusBanner)
    {
        for (PageId page : {PageId::Island, PageId::FocusClipboard, PageId::Widgets, PageId::MusicLyrics,
                            PageId::NotificationsDevices, PageId::AiQuota, PageId::MailVerify, PageId::HealthReminders,
                            PageId::System}) {
            // 10a. Offline state surfaces global banner + launch action on every page
            ControlCenterState st{};
            st.viewportWidth = 1200.0f;
            st.viewportHeight = 820.0f;
            st.activePage = page;
            st.live.connected = false;

            const auto offlineTree = computeLayout(st, theme);
            const auto* banner = offlineTree.findById("global_status_banner");
            const auto* launchBtn = offlineTree.findById("btn_global_launch_island");
            const auto* header = offlineTree.findById("page_header");
            CC_CHECK(banner != nullptr && banner->kind == LayoutItemKind::GlobalStatusBanner);
            CC_CHECK(launchBtn != nullptr && launchBtn->interactive);
            CC_CHECK(header != nullptr && !rectsOverlap(banner->rect, header->rect));

            if (page == PageId::Island) {
                CC_CHECK(header->badge != "ColorOS 17 · Native");
                CC_CHECK(offlineTree.findById("btn_hero_launch_island") != nullptr);
            }

            // 10b. Online + renderHealth.tripped surfaces global banner + renderRetry button on every page
            st.live.connected = true;
            st.live.renderHealth.tripped = true;
            st.live.renderHealth.failures = 3;
            st.live.renderHealth.lastError = "DXGI_ERROR_DEVICE_REMOVED";
            const auto healthTree = computeLayout(st, theme);
            const auto* hBanner = healthTree.findById("global_status_banner");
            const auto* retryBtn = healthTree.findById("btn_global_render_retry");
            CC_CHECK(hBanner != nullptr && hBanner->kind == LayoutItemKind::GlobalStatusBanner);
            CC_CHECK(retryBtn != nullptr && retryBtn->interactive);

            // 10c. Online + healthy + no banner message -> no global banner shown
            st.live.renderHealth.tripped = false;
            st.systemStatusBanner.clear();
            const auto cleanTree = computeLayout(st, theme);
            CC_CHECK(cleanTree.findById("global_status_banner") == nullptr);
        }

        // 10d. Verify "特大 4×4" only appears when widget kind supportsLarge
        {
            ControlCenterState st{};
            st.store.settings().language = "zh-CN";
            st.viewportWidth = 1200.0f;
            st.viewportHeight = 820.0f;
            st.activePage = PageId::Widgets;
            DesktopWidgetItem wClock{};
            wClock.id = "w-clock";
            wClock.kind = "clock";
            wClock.size = "medium";
            DesktopWidgetItem wBattery{};
            wBattery.id = "w-battery";
            wBattery.kind = "battery";
            wBattery.size = "small";
            st.store.settings().desktopWidgets = {wClock, wBattery};

            st.selectedWidgetId = "w-clock";
            const auto clockTree = computeLayout(st, theme);
            const auto* clockSizeSeg = clockTree.findById("seg_widget_size");
            CC_CHECK(clockSizeSeg != nullptr);
            CC_CHECK(clockSizeSeg->options.size() == 3);
            CC_CHECK(clockSizeSeg->options[2] == "特大 4×4");

            st.selectedWidgetId = "w-battery";
            const auto batTree = computeLayout(st, theme);
            const auto* batSizeSeg = batTree.findById("seg_widget_size");
            CC_CHECK(batSizeSeg != nullptr);
            CC_CHECK(batSizeSeg->options.size() == 2);
        }

        // 10e. Explicit StatusBannerSeverity (language-independent Error/Warning/Info)
        {
            ControlCenterState st{};
            st.viewportWidth = 1200.0f;
            st.viewportHeight = 820.0f;
            st.activePage = PageId::Island;
            st.live.connected = true;
            st.store.settings().language = "en-US";

            // English error message with no Chinese substrings must still render as danger=true
            st.setStatusBanner("Connection timed out while saving settings", StatusBannerSeverity::Error);
            const auto errTree = computeLayout(st, theme);
            const auto* errBanner = errTree.findById("global_status_banner");
            CC_CHECK(errBanner != nullptr && errBanner->danger);

            // Info severity with Chinese "失败" text in content must NOT be misclassified as danger
            st.setStatusBanner("已清除上次失败记录", StatusBannerSeverity::Info);
            const auto infoTree = computeLayout(st, theme);
            const auto* infoBanner = infoTree.findById("global_status_banner");
            CC_CHECK(infoBanner != nullptr && !infoBanner->danger);

            // Warning severity keeps danger=false
            st.setStatusBanner("Service running in degraded mode", StatusBannerSeverity::Warning);
            const auto warnTree = computeLayout(st, theme);
            const auto* warnBanner = warnTree.findById("global_status_banner");
            CC_CHECK(warnBanner != nullptr && !warnBanner->danger);

            // Offline + Error severity preserves danger=true and keeps launch button
            st.live.connected = false;
            st.setStatusBanner("Launch failed: executable not found", StatusBannerSeverity::Error);
            const auto offErrTree = computeLayout(st, theme);
            const auto* offErrBanner = offErrTree.findById("global_status_banner");
            CC_CHECK(offErrBanner != nullptr && offErrBanner->danger);
            CC_CHECK(offErrTree.findById("btn_global_launch_island") != nullptr);
        }

        // 10f. Inline calendar source form items and conditional CalDAV credential fields
        {
            ControlCenterState st{};
            st.viewportWidth = 1200.0f;
            st.viewportHeight = 820.0f;
            st.activePage = PageId::FocusClipboard;
            st.store.settings().calendarSync.enabled = true;
            st.calendarSourceTypeInput = "IcsUrl";

            const auto icsTree = computeLayout(st, theme);
            CC_CHECK(icsTree.findById("cal_type_ics_url") != nullptr);
            CC_CHECK(icsTree.findById("cal_type_caldav") != nullptr);
            CC_CHECK(icsTree.findById("cal_type_local_ics") != nullptr);
            CC_CHECK(icsTree.findById("input_calendar_source_name") != nullptr);
            CC_CHECK(icsTree.findById("input_calendar_source_url") != nullptr);
            CC_CHECK(icsTree.findById("btn_calendar_add_source") != nullptr);
            CC_CHECK(icsTree.findById("btn_calendar_add_sample") == nullptr);
            CC_CHECK(icsTree.findById("input_calendar_source_username") == nullptr);
            CC_CHECK(icsTree.findById("input_calendar_source_credential") == nullptr);

            st.calendarSourceTypeInput = "CalDav";
            const auto davTree = computeLayout(st, theme);
            CC_CHECK(davTree.findById("input_calendar_source_username") != nullptr);
            const auto* credItem = davTree.findById("input_calendar_source_credential");
            CC_CHECK(credItem != nullptr && credItem->password);
        }

        // System page: release notes block & GitHub Issues feedback button
        {
            ControlCenterState st{};
            st.activePage = PageId::System;
            st.live.softwareUpdate.phase = "available";
            st.live.softwareUpdate.version = "5.7.0";
            st.live.softwareUpdate.releaseNotes = "Line 1\nLine 2";
            const auto tree = computeLayout(st, theme);
            CC_CHECK(tree.findById("btn_sys_update_changelog") != nullptr);
            const auto* notes = tree.findById("card_sys_release_notes");
            CC_CHECK(notes != nullptr);
            CC_CHECK(notes->subtitle.contains("Line 1"));
            const auto* issuesBtn = tree.findById("btn_sys_github_issues");
            CC_CHECK(issuesBtn != nullptr && issuesBtn->interactive);
        }

        // Island page: onboarding checklist visible when GestureTutorialSeen is false, hidden when true
        {
            ControlCenterState st{};
            st.activePage = PageId::Island;
            st.live.connected = true;
            st.live.notificationAccess = "denied";
            st.store.settings().gestureTutorialSeen = false;
            const auto firstRunTree = computeLayout(st, theme);
            CC_CHECK(firstRunTree.findById("card_island_onboarding") != nullptr);
            CC_CHECK(firstRunTree.findById("btn_onboarding_gesture_start") != nullptr);
            CC_CHECK(firstRunTree.findById("btn_onboarding_monitor") != nullptr);
            CC_CHECK(firstRunTree.findById("btn_onboarding_autostart") != nullptr);
            CC_CHECK(firstRunTree.findById("card_onboarding_notif_denied") != nullptr);
            CC_CHECK(firstRunTree.findById("btn_onboarding_notif_settings") != nullptr);
            CC_CHECK(firstRunTree.findById("btn_onboarding_notif_recheck") != nullptr);
            CC_CHECK(firstRunTree.findById("btn_island_replay_gesture") == nullptr);

            st.store.settings().gestureTutorialSeen = true;
            const auto returningTree = computeLayout(st, theme);
            CC_CHECK(returningTree.findById("card_island_onboarding") == nullptr);
            CC_CHECK(returningTree.findById("btn_island_replay_gesture") != nullptr);
        }

        // Notifications page: denied recovery banner visible iff connected && notificationAccess == "denied"
        {
            ControlCenterState st{};
            st.activePage = PageId::NotificationsDevices;
            st.live.connected = true;
            st.live.notificationAccess = "denied";
            const auto deniedTree = computeLayout(st, theme);
            CC_CHECK(deniedTree.findById("card_notif_denied_banner") != nullptr);
            CC_CHECK(deniedTree.findById("btn_notif_open_windows_settings") != nullptr);
            CC_CHECK(deniedTree.findById("btn_notif_recheck_access") != nullptr);

            st.live.notificationAccess = "granted";
            const auto grantedTree = computeLayout(st, theme);
            CC_CHECK(grantedTree.findById("card_notif_denied_banner") == nullptr);

            st.live.connected = false;
            st.live.notificationAccess = "denied";
            const auto offlineTree = computeLayout(st, theme);
            CC_CHECK(offlineTree.findById("card_notif_denied_banner") == nullptr);
        }
    }

    std::cout << "layout_test PASSED\n";
    return 0;
}
