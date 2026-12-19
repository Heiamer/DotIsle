#include "cc/layout.h"

#include "test_check.h"
#include <cmath>
#include <iostream>

namespace {

bool rectsOverlap(const dotisle::cc::Rect& a, const dotisle::cc::Rect& b) {
    constexpr float eps = 0.5f;
    return (a.x + eps < b.right()) && (a.right() - eps > b.x) && (a.y + eps < b.bottom()) && (a.bottom() - eps > b.y);
}

} // namespace

int main() {
    using namespace dotisle::cc;

    const auto theme = makeTheme(ThemeMode::Light);

    // 1. Desktop wide viewport (1200x780) Overview: 2-column Bento grid, 224px nav rail
    {
        ControlCenterState st{};
        st.viewportWidth = 1200.0f;
        st.viewportHeight = 780.0f;
        st.activePage = PageId::Overview;

        const auto tree = computeLayout(st, theme);
        CC_CHECK(tree.twoColumnBento);
        CC_CHECK(std::abs(tree.navRailRect.w - 224.0f) < 0.5f);
        CC_CHECK(std::abs(tree.contentViewportRect.x - 224.0f) < 0.5f);

        const auto* hero = tree.findById("hero_preview");
        const auto* toggles = tree.findById("card_quick_toggles");
        const auto* params = tree.findById("card_quick_params");
        CC_CHECK(hero && toggles && params);

        // Hero spans full content inner width and sits above the 2-column Bento cards
        CC_CHECK(hero->rect.w > 900.0f);
        CC_CHECK(toggles->rect.y >= hero->rect.bottom() + 14.0f);
        // 2-column Bento: toggles on left, params on right, zero overlap!
        CC_CHECK(params->rect.x >= toggles->rect.right() + 14.0f);
        CC_CHECK(!rectsOverlap(toggles->rect, params->rect));

        // 2x2 quick toggle tiles inside toggles card: zero overlap
        const auto* t1 = tree.findById("tile_island_visible");
        const auto* t2 = tree.findById("tile_always_on_top");
        const auto* t3 = tree.findById("tile_hide_fullscreen");
        const auto* t4 = tree.findById("tile_animation");
        CC_CHECK(t1 && t2 && t3 && t4);
        CC_CHECK(!rectsOverlap(t1->rect, t2->rect));
        CC_CHECK(!rectsOverlap(t1->rect, t3->rect));
        CC_CHECK(!rectsOverlap(t2->rect, t4->rect));
        CC_CHECK(!rectsOverlap(t3->rect, t4->rect));
        CC_CHECK(t1->rect.x >= toggles->rect.x && t2->rect.right() <= toggles->rect.right());
    }

    // 2. Narrow viewport (820x640) collapses gracefully to 1 column with zero overlap
    {
        ControlCenterState st{};
        st.viewportWidth = 820.0f;
        st.viewportHeight = 640.0f;
        st.activePage = PageId::Overview;

        const auto tree = computeLayout(st, theme);
        CC_CHECK(!tree.twoColumnBento);
        const auto* toggles = tree.findById("card_quick_toggles");
        const auto* params = tree.findById("card_quick_params");
        CC_CHECK(toggles && params);
        CC_CHECK(params->rect.y >= toggles->rect.bottom() + 10.0f);
        CC_CHECK(!rectsOverlap(toggles->rect, params->rect));
    }

    // 3. Core Island Settings page: 2-column Bento + compact preview strip + material cards
    {
        ControlCenterState st{};
        st.viewportWidth = 1200.0f;
        st.viewportHeight = 780.0f;
        st.activePage = PageId::IslandCore;

        const auto tree = computeLayout(st, theme);
        const auto* strip = tree.findById("compact_preview_strip");
        const auto* dockCard = tree.findById("card_dock_interaction");
        const auto* dimCard = tree.findById("card_dimensions");
        const auto* matCard = tree.findById("card_lyrics_material");
        const auto* m1 = tree.findById("mat_smoked");
        const auto* m2 = tree.findById("mat_light");
        const auto* m3 = tree.findById("mat_acrylic");
        CC_CHECK(strip && dockCard && dimCard && matCard && m1 && m2 && m3);
        CC_CHECK(!rectsOverlap(dockCard->rect, dimCard->rect));
        CC_CHECK(matCard->rect.y >= std::max(dockCard->rect.bottom(), dimCard->rect.bottom()) + 12.0f);
        CC_CHECK(!rectsOverlap(m1->rect, m2->rect));
        CC_CHECK(!rectsOverlap(m2->rect, m3->rect));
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
        CC_CHECK(wideTree.twoColumnBento);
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

        // Top-to-bottom Bento section ordering with zero overlap
        CC_CHECK(editorCard->rect.y >= activeCard->rect.bottom() + 12.0f);
        CC_CHECK(galleryCard->rect.y >= editorCard->rect.bottom() + 12.0f);
        CC_CHECK(!rectsOverlap(w1->rect, w2->rect));
        CC_CHECK(!rectsOverlap(segSize->rect, slOp->rect));
        CC_CHECK(!rectsOverlap(g1->rect, g2->rect));
        CC_CHECK(!rectsOverlap(g2->rect, g3->rect));
        // Wide gallery has 3 cards on the same row within galleryCard bounds
        CC_CHECK(std::abs(g1->rect.y - g3->rect.y) < 1.0f);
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

    // 5. Appearance & Themes page (Phase 3): wide & narrow viewports, zero overlap, no P3 badge
    {
        ControlCenterState st{};
        st.viewportWidth = 1200.0f;
        st.viewportHeight = 1380.0f;
        st.activePage = PageId::Appearance;
        st.live.expanded = true;

        const auto wideTree = computeLayout(st, theme);
        CC_CHECK(wideTree.twoColumnBento);

        const auto* navApp = wideTree.findById("nav_appearance");
        CC_CHECK(navApp != nullptr);
        CC_CHECK(navApp->badge.empty());

        const auto* hero = wideTree.findById("appearance_hero_preview");
        const auto* monetCard = wideTree.findById("card_theme_monet");
        const auto* matCard = wideTree.findById("card_material_frost");
        const auto* typoCard = wideTree.findById("card_typography");
        const auto* swBlue = wideTree.findById("swatch_blue");
        const auto* swMint = wideTree.findById("swatch_mint");
        const auto* slFrost = wideTree.findById("slider_card_frost");
        const auto* fontNoto = wideTree.findById("font_noto");
        const auto* fontSegoe = wideTree.findById("font_segoe");
        const auto* typoPreview = wideTree.findById("typo_preview");
        CC_CHECK(hero && monetCard && matCard && typoCard);
        CC_CHECK(swBlue && swMint && slFrost && fontNoto && fontSegoe && typoPreview);

        CC_CHECK(monetCard->rect.y >= hero->rect.bottom() + 14.0f);
        CC_CHECK(matCard->rect.x >= monetCard->rect.right() + 14.0f);
        CC_CHECK(!rectsOverlap(monetCard->rect, matCard->rect));
        CC_CHECK(typoCard->rect.y >= std::max(monetCard->rect.bottom(), matCard->rect.bottom()) + 14.0f);
        CC_CHECK(!rectsOverlap(swBlue->rect, swMint->rect));
        CC_CHECK(!rectsOverlap(fontNoto->rect, fontSegoe->rect));
        CC_CHECK(typoPreview->rect.y >= fontNoto->rect.bottom() + 8.0f);

        // Narrow viewport (760x680) collapses cleanly to 1 column with zero overlap
        st.viewportWidth = 760.0f;
        st.viewportHeight = 680.0f;
        const auto narrowTree = computeLayout(st, theme);
        CC_CHECK(!narrowTree.twoColumnBento);
        const auto* nMonet = narrowTree.findById("card_theme_monet");
        const auto* nMat = narrowTree.findById("card_material_frost");
        const auto* nTypo = narrowTree.findById("card_typography");
        CC_CHECK(nMonet && nMat && nTypo);
        CC_CHECK(nMat->rect.y >= nMonet->rect.bottom() + 12.0f);
        CC_CHECK(nTypo->rect.y >= nMat->rect.bottom() + 12.0f);
        CC_CHECK(!rectsOverlap(nMonet->rect, nMat->rect));
        CC_CHECK(!rectsOverlap(nMat->rect, nTypo->rect));
    }

    // 6. Phase 4 (Integrations, Notifications & Mailbox) wide + narrow Bento layout
    {
        ControlCenterState st{};
        st.activePage = PageId::Integrations;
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

        const auto wideTree = computeLayout(st, theme);
        CC_CHECK(wideTree.twoColumnBento);

        // Sidebar "P4" and "P5" badges are both removed now that all 5 phases are complete
        const auto* navInt = wideTree.findById("nav_integrations");
        const auto* navSys = wideTree.findById("nav_system");
        CC_CHECK(navInt != nullptr && navInt->badge.empty());
        CC_CHECK(navSys != nullptr && navSys->badge.empty());

        const auto* statNotif = wideTree.findById("stat_int_notif");
        const auto* statInbox = wideTree.findById("stat_int_inbox");
        const auto* statQuota = wideTree.findById("stat_int_quota");
        const auto* cardNotif = wideTree.findById("card_notif_rules");
        const auto* cardQuota = wideTree.findById("card_ai_quota");
        const auto* cardRem = wideTree.findById("card_reminders_ext");
        const auto* cardInbox = wideTree.findById("card_mailbox_inbox");
        const auto* row1 = wideTree.findById("inbox_row_m1");
        const auto* row2 = wideTree.findById("inbox_row_m2");
        CC_CHECK(statNotif && statInbox && statQuota);
        CC_CHECK(cardNotif && cardQuota && cardRem && cardInbox);
        CC_CHECK(row1 && row2);

        CC_CHECK(!rectsOverlap(statNotif->rect, statInbox->rect));
        CC_CHECK(!rectsOverlap(statInbox->rect, statQuota->rect));
        CC_CHECK(cardQuota->rect.x >= cardNotif->rect.right() + 14.0f);
        CC_CHECK(!rectsOverlap(cardNotif->rect, cardQuota->rect));
        CC_CHECK(cardRem->rect.y >= cardQuota->rect.bottom() + 14.0f);
        CC_CHECK(!rectsOverlap(cardQuota->rect, cardRem->rect));
        CC_CHECK(cardInbox->rect.y >= std::max(cardNotif->rect.bottom(), cardRem->rect.bottom()) + 14.0f);
        CC_CHECK(!rectsOverlap(row1->rect, row2->rect));

        // Narrow viewport (< 840px) collapses cleanly to 1 column with zero overlap
        st.viewportWidth = 760.0f;
        st.viewportHeight = 680.0f;
        const auto narrowTree = computeLayout(st, theme);
        CC_CHECK(!narrowTree.twoColumnBento);
        const auto* nNotif = narrowTree.findById("card_notif_rules");
        const auto* nQuota = narrowTree.findById("card_ai_quota");
        const auto* nRem = narrowTree.findById("card_reminders_ext");
        const auto* nInbox = narrowTree.findById("card_mailbox_inbox");
        CC_CHECK(nNotif && nQuota && nRem && nInbox);
        CC_CHECK(nQuota->rect.y >= nNotif->rect.bottom() + 12.0f);
        CC_CHECK(nRem->rect.y >= nQuota->rect.bottom() + 12.0f);
        CC_CHECK(nInbox->rect.y >= nRem->rect.bottom() + 12.0f);
        CC_CHECK(!rectsOverlap(nNotif->rect, nQuota->rect));
        CC_CHECK(!rectsOverlap(nQuota->rect, nRem->rect));
        CC_CHECK(!rectsOverlap(nRem->rect, nInbox->rect));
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
        CC_CHECK(wideTree.twoColumnBento);

        const auto* hero = wideTree.findById("card_system_hero");
        const auto* statEngine = wideTree.findById("stat_sys_engine");
        const auto* statIpc = wideTree.findById("stat_sys_ipc");
        const auto* statHk = wideTree.findById("stat_sys_hotkeys");
        const auto* cardBehavior = wideTree.findById("card_system_behavior");
        const auto* cardUpdates = wideTree.findById("card_system_updates");
        const auto* cardAbout = wideTree.findById("card_system_about");
        const auto* cardHotkeys = wideTree.findById("card_system_hotkeys");
        const auto* hk1 = wideTree.findById("hk_row_QuickReminderHotkey");
        const auto* hk5 = wideTree.findById("hk_row_ClipboardHotkey");

        CC_CHECK(hero && statEngine && statIpc && statHk);
        CC_CHECK(cardBehavior && cardUpdates && cardAbout && cardHotkeys);
        CC_CHECK(hk1 && hk5);

        CC_CHECK(!rectsOverlap(statEngine->rect, statIpc->rect));
        CC_CHECK(!rectsOverlap(statIpc->rect, statHk->rect));
        CC_CHECK(cardUpdates->rect.x >= cardBehavior->rect.right() + 14.0f);
        CC_CHECK(!rectsOverlap(cardBehavior->rect, cardUpdates->rect));
        CC_CHECK(cardAbout->rect.y >= cardUpdates->rect.bottom() + 14.0f);
        CC_CHECK(!rectsOverlap(cardUpdates->rect, cardAbout->rect));
        CC_CHECK(cardHotkeys->rect.y >= std::max(cardBehavior->rect.bottom(), cardAbout->rect.bottom()) + 14.0f);
        CC_CHECK(!rectsOverlap(hk1->rect, hk5->rect));

        // Narrow viewport (< 840px) collapses cleanly to single column with zero overlap
        st.viewportWidth = 760.0f;
        st.viewportHeight = 680.0f;
        const auto narrowTree = computeLayout(st, theme);
        CC_CHECK(!narrowTree.twoColumnBento);
        const auto* nBeh = narrowTree.findById("card_system_behavior");
        const auto* nUpd = narrowTree.findById("card_system_updates");
        const auto* nAbt = narrowTree.findById("card_system_about");
        const auto* nHk = narrowTree.findById("card_system_hotkeys");
        CC_CHECK(nBeh && nUpd && nAbt && nHk);
        CC_CHECK(nUpd->rect.y >= nBeh->rect.bottom() + 12.0f);
        CC_CHECK(nAbt->rect.y >= nUpd->rect.bottom() + 12.0f);
        CC_CHECK(nHk->rect.y >= nAbt->rect.bottom() + 12.0f);
        CC_CHECK(!rectsOverlap(nBeh->rect, nUpd->rect));
        CC_CHECK(!rectsOverlap(nUpd->rect, nAbt->rect));
        CC_CHECK(!rectsOverlap(nAbt->rect, nHk->rect));
    }

    // 8. WCAG 2.2 SC 1.4.4: TextScaleFactor 1.5x and 2.0x scale row heights and total height with zero overlap
    {
        ControlCenterState st{};
        st.viewportWidth = 1200.0f;
        st.viewportHeight = 780.0f;
        st.activePage = PageId::Overview;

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
        const auto* params20 = tree20.findById("card_quick_params");
        const auto* hero20 = tree20.findById("hero_preview");
        CC_CHECK(toggles20 && params20 && hero20);
        CC_CHECK(!rectsOverlap(hero20->rect, toggles20->rect));
        CC_CHECK(!rectsOverlap(toggles20->rect, params20->rect));
    }

    // 9. WCAG 2.2 SC 1.4.10: Narrow viewport reflow (320px / 360px / 480px) with compact top nav and zero horizontal overflow
    {
        for (float narrowW : {320.0f, 360.0f, 480.0f}) {
            for (PageId page : {PageId::Overview, PageId::IslandCore, PageId::Widgets, PageId::Appearance,
                                PageId::Integrations, PageId::System}) {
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

    // 10. Global status banner across all 6 pages (offline, renderHealth.tripped, systemStatusBanner)
    //     + honest offline Overview badge + supportsLarge gating for "特大 4×4"
    {
        for (PageId page : {PageId::Overview, PageId::IslandCore, PageId::Widgets, PageId::Appearance,
                            PageId::Integrations, PageId::System}) {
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

            if (page == PageId::Overview) {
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
    }

    std::cout << "layout_test PASSED\n";
    return 0;
}
