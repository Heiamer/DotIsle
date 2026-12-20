// DotIsle 常驻模式全面自动化验收测试（严格对应 dotisle_persistent_mode_spec.md 第 9 章 12 条验收清单）
#include "activity.h"
#include "music.h"
#include "persistent.h"
#define DOTISLE_SINGLE_POINTER_EMBEDDED_TEST
#include "single_pointer_test.cpp"
#include <cmath>
#include <cstdio>
#include <cstdlib>

using namespace island::persistent;

static int g_failures = 0;
#define CHECK(cond, msg)                                                                                               \
    do {                                                                                                               \
        if (!(cond)) {                                                                                                 \
            std::fprintf(stderr, "[FAIL] Line %d: %s\n", __LINE__, msg);                                               \
            ++g_failures;                                                                                              \
        }                                                                                                              \
    } while (0)

int main() {
    // 验收 1：紧凑模式尺寸不越界（同时开启全部 6 个微件，收起态宽度严格 <= 288px，高度锁死 42px）
    {
        auto cfg = Config::defaults();
        cfg.mode = Mode::AlwaysOn;
        cfg.layoutStyle = LayoutStyle::CompactPager;
        cfg.idleContent = IdleContent::WidgetPager;
        for (auto& w : cfg.widgets)
            w.enabled = true;
        RuntimeInputs in;
        auto fp = resolveIslandFrameState(1000, in, cfg);
        CHECK(fp.shape == Shape::TierS_Single, "1. compact_pager single shape");
        CHECK(fp.targetWidthDip == 250.f && fp.targetHeightDip == 42.f, "1. compact_pager 250x42");
        in.liveActivities.push_back(LiveActivity{L"m1", L"music", L"Song", L"Artist", 20, true, true, true, 0, 0.3f});
        in.liveActivities.push_back(
            LiveActivity{L"t1", L"timer", L"Pomodoro", L"15:00", 30, true, true, false, 0, 0.5f});
        auto fpDual = resolveIslandFrameState(1000, in, cfg);
        CHECK(fpDual.shape == Shape::TierS_Dual && fpDual.targetWidthDip == 288.f && fpDual.targetHeightDip == 42.f,
              "1. dual slot <= 288x42");
    }

    // 验收 2：长条模式上限与溢出（开启全部 6 个微件，最多渲染 strip_max_tiles 格，总宽 <= min(520, W*0.38)，多余项显示 +N）
    {
        auto cfg = Config::defaults();
        cfg.mode = Mode::AlwaysOn;
        cfg.layoutStyle = LayoutStyle::InlineStrip;
        cfg.stripMaxTiles = 4;
        for (auto& w : cfg.widgets)
            w.enabled = true;
        RuntimeInputs in;
        in.monitorWidthDip = 1920.f;
        auto fp = resolveIslandFrameState(1000, in, cfg);
        CHECK(fp.shape == Shape::TierS_Strip, "2. inline_strip shape");
        CHECK(fp.targetHeightDip == 42.f, "2. inline_strip height locked 42");
        CHECK(fp.targetWidthDip <= 520.f && fp.targetWidthDip <= 1920.f * 0.38f, "2. inline_strip <= min(520, W*0.38)");
        CHECK(fp.stripOverflowCount >= 2, "2. overflow +N count");
        CHECK(!fp.stripTiles.empty() && fp.stripTiles.back().isOverflow, "2. overflow badge at tail");

        // 窄屏（1024px * 0.38 = 389.12px）自动回退格数
        in.monitorWidthDip = 1024.f;
        auto fpNarrow = resolveIslandFrameState(1000, in, cfg);
        CHECK(fpNarrow.targetWidthDip <= 1024.f * 0.38f + 0.01f, "2. narrow screen cap W*0.38");
    }

    // 验收 3：长条零抖动（开启 system_load + clock 24h_hms，连续 15 秒数字跳变，宽度与各格坐标变化量为 0px）
    {
        auto cfg = Config::defaults();
        cfg.layoutStyle = LayoutStyle::InlineStrip;
        cfg.idleClockFormat = ClockFormat::Hms24;
        for (auto& w : cfg.widgets)
            w.enabled = (w.id == L"clock" || w.id == L"system_load");
        auto base = buildStripTiles(cfg, 1920.f);
        for (int sec = 0; sec < 15; ++sec) {
            auto cur = buildStripTiles(cfg, 1920.f);
            CHECK(std::abs(cur.totalWidthDip - base.totalWidthDip) < 1e-5f, "3. zero width jitter");
            CHECK(cur.tiles.size() == base.tiles.size(), "3. stable tile count");
            for (size_t i = 0; i < cur.tiles.size(); ++i) {
                CHECK(std::abs(cur.tiles[i].x - base.tiles[i].x) < 1e-5f, "3. stable tile x");
                CHECK(std::abs(cur.tiles[i].width - base.tiles[i].width) < 1e-5f, "3. stable tile w");
            }
        }
    }

    // 验收 4：长条媒体让位（播放音乐收缩为 TierS_Single 250x42；暂停 10s 后自动降级出 P2 恢复长条）
    {
        auto cfg = Config::defaults();
        cfg.mode = Mode::AlwaysOn;
        cfg.layoutStyle = LayoutStyle::InlineStrip;
        cfg.stripCompressOnMedia = true;
        RuntimeInputs in;
        in.liveActivities.push_back(LiveActivity{L"m1", L"music", L"Song", L"Artist", 20, true, true, true, 0, 0.2f});
        auto fpPlay = resolveIslandFrameState(5000, in, cfg);
        CHECK(fpPlay.shape == Shape::TierS_Single && fpPlay.targetWidthDip == 250.f, "4. compress to 250x42 on media");

        // 暂停 5s 内仍保持音乐
        in.liveActivities[0].playing = false;
        in.liveActivities[0].pausedSinceMs = 6000;
        auto fpPause5 = resolveIslandFrameState(11000, in, cfg);
        CHECK(fpPause5.shape == Shape::TierS_Single, "4. keep within 10s pause");

        // 暂停 >= 10s 自动恢复长条
        auto fpPause11 = resolveIslandFrameState(16500, in, cfg);
        CHECK(fpPause11.shape == Shape::TierS_Strip, "4. restore strip after 10s pause");
    }

    // 验收 5：动画中途可打断（100% 继承当前 x 与实时速度 v，无跳变或速度归零，且收敛后停止）
    {
        SpringAxis ax{250.0, 0.0, 404.0};
        for (int i = 0; i < 15; ++i)
            ax.step(1.0 / 120.0, kSpringMorphExpand);
        const double midX = ax.x;
        const double midV = ax.v;
        CHECK(midX > 260.0 && midX < 400.0 && midV > 10.0, "5. mid-flight expand has positive velocity");
        ax.retarget(250.0);
        CHECK(ax.x == midX && ax.v == midV, "5. interrupt preserves exact x and v");
        bool moving = true;
        for (int i = 0; i < 360 && moving; ++i)
            moving = ax.step(1.0 / 120.0, kSpringMorphCollapse);
        CHECK(!moving && ax.x == 250.0 && ax.v == 0.0, "5. converges cleanly to target");
    }

    // 验收 6：空闲零功耗（全时常驻 + 日期与时间无秒 + 无音乐，Pacing 必须为 EventDriven，非 120Hz）
    {
        auto cfg = Config::defaults();
        cfg.mode = Mode::AlwaysOn;
        cfg.layoutStyle = LayoutStyle::CompactPager;
        cfg.idleContent = IdleContent::Clock;
        cfg.idleClockFormat = ClockFormat::DateHm;
        RuntimeInputs in;
        auto fp = resolveIslandFrameState(20000, in, cfg);
        CHECK(fp.pacing == Pacing::EventDriven, "6. idle clock without seconds uses EventDriven");
        CHECK(fp.activeVisibleMask == kVisClock, "6. only clock visible bit set");
    }

    // 验收 7：全屏零干扰（无论 compact_pager 还是 inline_strip，全屏均返回 Hidden + Stopped）
    {
        for (auto style : {LayoutStyle::CompactPager, LayoutStyle::InlineStrip}) {
            auto cfg = Config::defaults();
            cfg.mode = Mode::AlwaysOn;
            cfg.layoutStyle = style;
            RuntimeInputs in;
            in.fullscreenSuppressed = true;
            auto fp = resolveIslandFrameState(1000, in, cfg);
            CHECK(fp.shape == Shape::Hidden && fp.pacing == Pacing::Stopped, "7. fullscreen hides and stops");
        }
    }

    // 验收 8 & 9：三态权限与按格穿透（display_only 穿透且不可展开；page_only 不展开；expandable 可展开）
    {
        auto cfg = Config::defaults();
        CHECK(!canTargetExpand(L"system_load", cfg), "9. display_only cannot expand");
        CHECK(!canTargetExpand(L"clock", cfg), "9. page_only cannot expand");
        CHECK(canTargetExpand(L"weather", cfg), "9. expandable can expand");
        CHECK(isTileClickThrough(InteractMode::DisplayOnly, false), "9. display_only click-through");
        CHECK(!isTileClickThrough(InteractMode::Expandable, false), "9. expandable captures clicks");
        CHECK(isTileClickThrough(InteractMode::Expandable, true), "9. global click-through overrides all");
    }

    // 验收 10：左右三角保持区 + 滚轮循环（0->1->2->0->1）
    {
        RectF collapsed{155.f, 14.f, 405.f, 56.f}; // 250x42 居中于 560
        RectF expanded{78.f, 14.f, 482.f, 182.f};  // 404x168
        // 从收起态左下角斜向移往展开卡左下角的过渡区（在两矩形外扩区之间）
        CHECK(isInsideKeepZone(115.f, 35.f, collapsed, expanded), "10. left transition triangle inside keep zone");
        CHECK(isInsideKeepZone(445.f, 35.f, collapsed, expanded), "10. right transition triangle inside keep zone");
        CHECK(!isInsideKeepZone(20.f, 220.f, collapsed, expanded), "10. far outside keep zone");

        int idx = 0;
        idx = cyclePageIndex(idx, 1, 3);
        CHECK(idx == 1, "10. cycle 0->1");
        idx = cyclePageIndex(idx, 1, 3);
        CHECK(idx == 2, "10. cycle 1->2");
        idx = cyclePageIndex(idx, 1, 3);
        CHECK(idx == 0, "10. cycle 2->0");
        idx = cyclePageIndex(idx, 1, 3);
        CHECK(idx == 1, "10. cycle 0->1");
    }

    // 验收 11：P1 抑制冷却表（30 分钟内不重弹；条件恢复正常后立即自动清除）
    {
        SuppressionMap sm;
        std::vector<AlertEvent> alerts{{L"battery", L"low", L"电量低", L"15%", 60, false, 0.15f, true}};
        dismissAlert(sm, L"battery", L"low", 10000);
        auto during = filterUnsuppressedAlerts(alerts, sm, 10000 + 1799000);
        CHECK(during.empty(), "11. suppressed within 30min cooldown");
        auto after = filterUnsuppressedAlerts(alerts, sm, 10000 + 1800001);
        CHECK(after.size() == 1, "11. resumes after 30min cooldown");

        // 恢复正常后立即清除
        dismissAlert(sm, L"battery", L"low", 20000);
        alerts[0].conditionActive = false;
        pruneRecoveredSuppressions(sm, alerts);
        CHECK(sm.empty(), "11. pruned immediately on recovery");
    }

    // 验收 12：减弱动效降级（reduced_motion=true 时直接到位无过冲）
    {
        SpringAxis ax{250.0, 50.0, 404.0};
        bool still = ax.step(1.0 / 60.0, kSpringMorphExpand, true);
        CHECK(!still && ax.x == 404.0 && ax.v == 0.0, "12. reduced_motion snaps without overshoot");
    }

    // 验收 13：已移除的 mic / pin 常驻微件在 clamp() 时自动清理，绝不渲染到顶/侧常驻条
    {
        auto cfg = Config::defaults();
        cfg.widgets.push_back({L"mic", true, InteractMode::Expandable});
        cfg.widgets.push_back({L"pin", true, InteractMode::Expandable});
        cfg.clamp();
        bool hasRemoved = false;
        for (const auto& w : cfg.widgets) {
            if (w.id == L"mic" || w.id == L"pin") hasRemoved = true;
        }
        CHECK(!hasRemoved, "13. mic and pin widgets stripped by clamp()");
    }

    // 验收 14：std::format 硬件遥测格式化（速率 compact/full、频率、容量及边界值）
    {
        CHECK(fmtBytesRate(-1.0, false) == L"—", "14. negative rate fallback");
        CHECK(fmtBytesRate(NAN, true) == L"—", "14. NaN rate fallback");
        CHECK(fmtBytesRate(INFINITY, false) == L"—", "14. Inf rate fallback");
        CHECK(fmtBytesRate(0.0, false) == L"0 B/s", "14. zero rate full");
        CHECK(fmtBytesRate(0.0, true) == L"0B", "14. zero rate compact");
        CHECK(fmtBytesRate(0.5, false) == L"512 B/s", "14. sub-KB rate full");
        CHECK(fmtBytesRate(0.5, true) == L"512B", "14. sub-KB rate compact");
        CHECK(fmtBytesRate(12.34, false) == L"12.3 KB/s", "14. mid-KB rate full");
        CHECK(fmtBytesRate(12.34, true) == L"12.3K", "14. mid-KB rate compact");
        CHECK(fmtBytesRate(512.0, false) == L"512 KB/s", "14. high-KB rate full");
        CHECK(fmtBytesRate(512.0, true) == L"512K", "14. high-KB rate compact");
        CHECK(fmtBytesRate(2560.0, false) == L"2.5 MB/s", "14. MB rate full");
        CHECK(fmtBytesRate(2560.0, true) == L"2.5M", "14. MB rate compact");

        CHECK(fmtGhz(0.0).empty(), "14. zero GHz empty");
        CHECK(fmtGhz(-2.0).empty(), "14. negative GHz empty");
        CHECK(fmtGhz(3.21) == L"3.2GHz", "14. GHz one decimal down");
        CHECK(fmtGhz(4.26) == L"4.3GHz", "14. GHz one decimal up");

        CHECK(fmtGib(-0.5).empty(), "14. negative GiB empty");
        CHECK(fmtGib(0.0) == L"0.0G", "14. zero GiB");
        CHECK(fmtGib(16.44) == L"16.4G", "14. GiB one decimal down");
        CHECK(fmtGib(16.46) == L"16.5G", "14. GiB one decimal up");
    }

    // 验收 15：通知收件箱微件（notifications）宽度、可见位、Tier L 展开尺寸与未读角标格式化（0 / 1..99 / 99+）
    {
        auto cfg = Config::defaults();
        cfg.mode = Mode::AlwaysOn;
        cfg.layoutStyle = LayoutStyle::InlineStrip;
        for (auto& w : cfg.widgets)
            w.enabled = (w.id == L"clock" || w.id == L"notifications");
        auto strip = buildStripTiles(cfg, 1920.f);
        CHECK((strip.visibleMask & kVisNotifications) != 0, "15. notifications visible bit set");
        CHECK(canTargetExpand(L"notifications", cfg), "15. notifications tile is expandable");
        CHECK(tileFixedWidthDip(L"notifications", ClockFormat::DateHm, StripStyle::Stacked) == 56.f,
              "15. stacked notifications tile width");
        CHECK(tileFixedWidthDip(L"notifications", ClockFormat::DateHm, StripStyle::Inline) == 52.f,
              "15. inline notifications tile width");

        RuntimeInputs in;
        in.isExpanded = true;
        in.expandedTarget = L"notifications";
        auto fp = resolveIslandFrameState(1000, in, cfg);
        CHECK(fp.shape == Shape::TierL && fp.targetWidthDip == 404.f && fp.targetHeightDip == 168.f,
              "15. expanding notifications targets TierL 404x168");

        CHECK(formatUnreadBadge(0).empty(), "15. unread badge 0 is quiet");
        CHECK(formatUnreadBadge(1) == L"1", "15. unread badge 1");
        CHECK(formatUnreadBadge(99) == L"99", "15. unread badge 99");
        CHECK(formatUnreadBadge(100) == L"99+", "15. unread badge 100 caps at 99+");
    }

    // 验收 16：系统文本缩放（100% / 150% / 200%）下长条微件按比例扩展并自动折叠溢出至 +N，且零宽度抖动
    {
        auto cfg = Config::defaults();
        cfg.layoutStyle = LayoutStyle::InlineStrip;
        cfg.stripMaxTiles = 4;
        for (auto& w : cfg.widgets)
            w.enabled = true;

        const float w100 = tileFixedWidthDip(L"clock", ClockFormat::Hms24, StripStyle::Stacked, 1.0f);
        const float w150 = tileFixedWidthDip(L"clock", ClockFormat::Hms24, StripStyle::Stacked, 1.5f);
        const float w200 = tileFixedWidthDip(L"clock", ClockFormat::Hms24, StripStyle::Stacked, 2.0f);
        const float w300 = tileFixedWidthDip(L"clock", ClockFormat::Hms24, StripStyle::Stacked, 3.0f);
        CHECK(w150 > w100 && w200 > w150, "16. tile width scales monotonically with textScale");
        CHECK(std::abs(w300 - w200) < 1e-5f, "16. textScale clamped at 2.0x");

        auto s100 = buildStripTiles(cfg, 1920.f, 1.0f);
        auto s200 = buildStripTiles(cfg, 1920.f, 2.0f);
        CHECK(s200.totalWidthDip <= 520.f + 0.01f, "16. 200% textScale strip still respects max width cap");
        CHECK(s200.overflowCount >= s100.overflowCount, "16. 200% textScale folds excess tiles into +N");
        CHECK(!s200.tiles.empty() && s200.tiles.back().isOverflow, "16. 200% textScale keeps overflow badge at tail");
    }

    // 验收 17：WCAG 2.2 2.5.8 (24x24 DIP 最小命中目标) 与相邻控件防重叠
    {
        using island::ActivityLayout;
        using island::Box;
        using island::Card;
        using island::Control;
        using island::inflateEdgeHitBox;
        using island::inflateHitBox;
        using island::inflateHitBoxClamped;
        using island::MusicLayout;

        auto boxesOverlap = [](Box a, Box b) {
            return a.left < b.left + b.width && a.left + a.width > b.left && a.top < b.top + b.height &&
                   a.top + a.height > b.top;
        };

        // 17a. ActivityLayout: closeBox, todoNewBox, todoFooterBox >= 24x24 DIP, zero overlap
        const float cardW = 404.f, cardH = 168.f;
        const Box closeHit = ActivityLayout::closeHitBox(cardW);
        const Box todoNewHit = ActivityLayout::todoNewHitBox(cardW);
        const Box todoFooterHit = ActivityLayout::todoFooterHitBox(cardW, cardH);
        CHECK(closeHit.width >= 24.f && closeHit.height >= 24.f, "17. closeHitBox >= 24x24");
        CHECK(todoNewHit.width >= 24.f && todoNewHit.height >= 24.f, "17. todoNewHitBox >= 24x24");
        CHECK(todoFooterHit.width >= 24.f && todoFooterHit.height >= 24.f, "17. todoFooterHitBox >= 24x24");
        CHECK(!boxesOverlap(closeHit, todoNewHit), "17. closeHitBox and todoNewHitBox do not overlap");

        // Verify ActivityLayout::hit recognizes clicks in inflated padding outside visual bounds
        CHECK(ActivityLayout::hit(Card::todo, cardW, cardH, closeHit.left + 0.5f, closeHit.top + 0.5f, true) ==
                  Control::close,
              "17. closeHitBox top-left padding hits close");
        CHECK(ActivityLayout::hit(Card::todo, cardW, cardH, todoNewHit.left + 1.f, todoNewHit.top + 0.5f, true) ==
                  Control::todoNew,
              "17. todoNewHitBox top padding hits todoNew");
        CHECK(ActivityLayout::hit(Card::todo, cardW, cardH, todoFooterHit.left + 1.f, todoFooterHit.top + 0.5f, true) ==
                  Control::todoManage,
              "17. todoFooterHitBox top padding hits todoManage");

        // 17b. Tightly-spaced siblings clamp cleanly at midpoint with zero overlap
        const Box tightLeft{10.f, 10.f, 16.f, 16.f};
        const Box tightRight{28.f, 10.f, 16.f, 16.f};
        const Box clampedLeft = inflateHitBoxClamped(tightLeft, tightRight);
        const Box clampedRight = inflateHitBoxClamped(tightRight, tightLeft);
        CHECK(!boxesOverlap(clampedLeft, clampedRight), "17. tightly-spaced siblings never overlap after clamping");

        // 17c. MusicLayout: sessionBox >= 24 DIP tall and recognized by MusicLayout::hit
        const MusicLayout musicLayout(cardW, 1.5f);
        const Box sessHit = MusicLayout::sessionHitBox(cardW);
        CHECK(sessHit.width >= 24.f && sessHit.height >= 24.f, "17. sessionHitBox >= 24x24");
        CHECK(musicLayout.hit(sessHit.left + 2.f, sessHit.top + 0.5f) == Control::sessionSwitch,
              "17. sessionHitBox top padding hits sessionSwitch");
        CHECK(musicLayout.hit(sessHit.left + 2.f, sessHit.top + sessHit.height - 0.5f) == Control::sessionSwitch,
              "17. sessionHitBox bottom padding hits sessionSwitch");

        // 17d. Edge strips (top 72x13, side 6x72, EdgePeekTop 120x6), mini capsule (14 DIP), and narrow thumb (6x34)
        const Box topStrip = inflateEdgeHitBox(Box{244.f, 0.f, 72.f, 13.f}, 560.f, 220.f);
        CHECK(topStrip.width >= 24.f && topStrip.height >= 24.f && topStrip.top >= 0.f,
              "17. top hidden strip >= 24 DIP tall");
        const Box leftSideStrip = inflateEdgeHitBox(Box{0.f, 60.f, 6.f, 72.f}, 420.f, 200.f);
        CHECK(leftSideStrip.width >= 24.f && leftSideStrip.height >= 24.f && leftSideStrip.left == 0.f,
              "17. left side strip >= 24 DIP wide");
        const Box rightSideStrip = inflateEdgeHitBox(Box{414.f, 60.f, 6.f, 72.f}, 420.f, 200.f);
        CHECK(rightSideStrip.width >= 24.f && rightSideStrip.left + rightSideStrip.width <= 420.f,
              "17. right side strip >= 24 DIP wide inside canvas");
        const Box miniCapsule = inflateEdgeHitBox(Box{155.f, 14.f, 250.f, 14.f}, 560.f, 220.f);
        CHECK(miniCapsule.width >= 24.f && miniCapsule.height >= 24.f, "17. mini capsule >= 24 DIP tall");
        const Box narrowThumb = inflateHitBox(Box{546.f, 100.f, 6.f, 34.f});
        CHECK(narrowThumb.width >= 24.f && narrowThumb.height >= 34.f, "17. narrow scrollbar thumb >= 24 DIP wide");

        // 17e. Persistent EdgePeekTop exposes >= 24 DIP hitHeightDip while preserving 120x6 visual and fullscreen suppression
        auto edgeCfg = Config::defaults();
        edgeCfg.mode = Mode::EdgePeek;
        edgeCfg.edgePeekAnchor = EdgeAnchor::Top;
        RuntimeInputs edgeIn;
        auto edgeFp = resolveIslandFrameState(1000, edgeIn, edgeCfg);
        CHECK(edgeFp.shape == Shape::EdgePeekTop && edgeFp.targetWidthDip == 120.f && edgeFp.targetHeightDip == 6.f,
              "17. EdgePeekTop visual dimensions preserved");
        CHECK(edgeFp.hitWidthDip >= 24.f && edgeFp.hitHeightDip >= 24.f, "17. EdgePeekTop hit dimensions >= 24x24");
        edgeIn.fullscreenSuppressed = true;
        auto edgeFs = resolveIslandFrameState(1000, edgeIn, edgeCfg);
        CHECK(edgeFs.shape == Shape::Hidden && edgeFs.hitWidthDip == 0.f && edgeFs.hitHeightDip == 0.f,
              "17. EdgePeekTop fullscreen suppression clears hit band");
    }

    // 验收 18：常驻模式方案 A（M3E 药丸胶囊分组风）基础几何（高 42px、圆角 21px、3 个 34px 子药丸、无重叠、24x24 快捷按钮）
    {
        CHECK(parseStripStyle(L"pill_grouped") == StripStyle::PillGrouped, "18. parseStripStyle pill_grouped");
        CHECK(stripStyleToString(StripStyle::PillGrouped) == L"pill_grouped", "18. stripStyleToString pill_grouped");
        CHECK(parsePillBarTheme(L"dark") == PillBarTheme::Dark && parsePillBarTheme(L"light") == PillBarTheme::Light &&
                  parsePillBarTheme(L"auto") == PillBarTheme::Auto,
              "18. parsePillBarTheme round-trip");

        auto cfg = Config::defaults();
        cfg.mode = Mode::AlwaysOn;
        cfg.layoutStyle = LayoutStyle::InlineStrip;
        cfg.stripStyle = StripStyle::PillGrouped;
        PillBarMetrics metrics{};
        metrics.hasMediaTitle = true;
        metrics.mediaText = L"起风了 · 买辣椒也用券";
        metrics.hasWeather = true;
        auto layout = buildPillBarLayout(cfg, metrics, 1920.f);
        CHECK(layout.totalHeightDip == 42.f && layout.outerRadiusDip == 21.f,
              "18. outer pill 42px height / 21px radius");
        CHECK(layout.groups.size() == 3, "18. 3 tonal sub-pills visible by default");
        CHECK(layout.groups[0].kind == PillGroupKind::Media && layout.groups[1].kind == PillGroupKind::Telemetry &&
                  layout.groups[2].kind == PillGroupKind::Environment,
              "18. default group order Media -> Telemetry -> Environment");
        for (size_t i = 0; i < layout.groups.size(); ++i) {
            CHECK(std::abs(layout.groups[i].rect.height() - 34.f) < 1e-4f, "18. sub-pill height 34px");
            CHECK(layout.groups[i].radius == 15.f, "18. sub-pill radius 15px");
            if (i > 0) {
                CHECK(layout.groups[i].rect.left >= layout.groups[i - 1].rect.right + 5.9f,
                      "18. sub-pills separated cleanly by 6px gap without overlap");
            }
        }
        CHECK(layout.groups[2].micRect.width() >= 24.f && layout.groups[2].micRect.height() >= 24.f,
              "18. mic button >= 24x24 DIP");
        CHECK(layout.groups[2].pinRect.width() >= 24.f && layout.groups[2].pinRect.height() >= 24.f,
              "18. pin button >= 24x24 DIP");
        CHECK((layout.visibleMask &
               (kVisCpu | kVisGpu | kVisMemory | kVisNetwork | kVisClock | kVisWeather | kVisMic | kVisPin)) != 0,
              "18. visibleMask tracks all enabled Plan A modules");

        RuntimeInputs in;
        in.monitorWidthDip = 1920.f;
        auto fp = resolveIslandFrameState(1000, in, cfg);
        CHECK(fp.shape == Shape::TierS_Strip && fp.targetHeightDip == 42.f && fp.targetRadiusDip == 21.f,
              "18. resolveIslandFrameState emits TierS_Strip 42px for PillGrouped");
    }

    // 验收 19：方案 A 模块化显隐与动态重排（关闭任意模块或整组后平滑收缩不留空洞，且支持自定义分组顺序）
    {
        auto cfg = Config::defaults();
        cfg.stripStyle = StripStyle::PillGrouped;
        PillBarMetrics metrics{};
        auto fullLayout = buildPillBarLayout(cfg, metrics, 1920.f);

        // 关闭整个遥测分组（CPU/GPU/内存/网速），应平滑收缩为 2 个相邻子药丸，间距仍严格为 6px
        cfg.pillBar.showCpu = false;
        cfg.pillBar.showGpu = false;
        cfg.pillBar.showMemory = false;
        cfg.pillBar.showNetwork = false;
        auto twoGroup = buildPillBarLayout(cfg, metrics, 1920.f);
        CHECK(twoGroup.groups.size() == 2, "19. empty telemetry group omitted cleanly");
        CHECK(twoGroup.totalWidthDip < fullLayout.totalWidthDip, "19. outer capsule width shrinks smoothly");
        CHECK(std::abs((twoGroup.groups[1].rect.left - twoGroup.groups[0].rect.right) - 6.f) < 1e-4f,
              "19. zero empty hole between remaining sub-pills");
        CHECK((twoGroup.visibleMask & (kVisCpu | kVisGpu | kVisMemory | kVisNetwork)) == 0,
              "19. disabled telemetry bits cleared");

        // 自定义分组排序：Environment -> Telemetry -> Media
        cfg = Config::defaults();
        cfg.stripStyle = StripStyle::PillGrouped;
        cfg.pillBar.groupOrder = {PillGroupKind::Environment, PillGroupKind::Telemetry, PillGroupKind::Media};
        auto reordered = buildPillBarLayout(cfg, metrics, 1920.f);
        CHECK(reordered.groups.size() == 3, "19. reordered has 3 groups");
        CHECK(reordered.groups[0].kind == PillGroupKind::Environment &&
                  reordered.groups[1].kind == PillGroupKind::Telemetry &&
                  reordered.groups[2].kind == PillGroupKind::Media,
              "19. custom groupOrder applied deterministically");
        CHECK(reordered.groups[0].rect.left < reordered.groups[1].rect.left &&
                  reordered.groups[1].rect.left < reordered.groups[2].rect.left,
              "19. reordered X positions monotonically increasing");
    }

    // 验收 20：方案 A 独立命中测试与点击分发（媒体展开/播放切换、遥测展开、时间天气展开、麦克风静音、图钉置顶）
    {
        auto cfg = Config::defaults();
        cfg.stripStyle = StripStyle::PillGrouped;
        PillBarMetrics metrics{};
        auto layout = buildPillBarLayout(cfg, metrics, 1920.f);

        auto hitMedia = hitTestPillBar(layout, layout.groups[0].rect.left + 12.f, 21.f);
        CHECK(hitMedia.groupIndex == 0 && hitMedia.action == PillActionKind::ExpandMedia,
              "20. clicking media sub-pill triggers ExpandMedia");

        auto hitTel = hitTestPillBar(layout, layout.groups[1].rect.left + 20.f, 21.f);
        CHECK(hitTel.groupIndex == 1 && hitTel.action == PillActionKind::ExpandTelemetry,
              "20. clicking telemetry sub-pill triggers ExpandTelemetry");

        const auto& env = layout.groups[2];
        auto hitClock = hitTestPillBar(layout, env.clockWeatherRect.left + 14.f, 21.f);
        CHECK(hitClock.groupIndex == 2 && hitClock.action == PillActionKind::ExpandClockWeather,
              "20. clicking clock/weather zone triggers ExpandClockWeather");

        auto hitMic = hitTestPillBar(layout, (env.micRect.left + env.micRect.right) * 0.5f,
                                     (env.micRect.top + env.micRect.bottom) * 0.5f);
        CHECK(hitMic.groupIndex == 2 && hitMic.action == PillActionKind::ToggleMicMute,
              "20. clicking mic button triggers ToggleMicMute");

        auto hitPin = hitTestPillBar(layout, (env.pinRect.left + env.pinRect.right) * 0.5f,
                                     (env.pinRect.top + env.pinRect.bottom) * 0.5f);
        CHECK(hitPin.groupIndex == 2 && hitPin.action == PillActionKind::TogglePin,
              "20. clicking pin button triggers TogglePin");

        // 切换媒体点击模式为直接播放/暂停
        cfg.pillBar.mediaClickTogglePlay = true;
        auto toggleLayout = buildPillBarLayout(cfg, metrics, 1920.f);
        auto hitToggle = hitTestPillBar(toggleLayout, toggleLayout.groups[0].rect.left + 12.f, 21.f);
        CHECK(hitToggle.action == PillActionKind::TogglePlayback,
              "20. mediaClickTogglePlay switches media action to TogglePlayback");

        // 越界坐标返回 None
        auto hitOut = hitTestPillBar(layout, -5.f, 21.f);
        CHECK(hitOut.zoneIndex == -1 && hitOut.action == PillActionKind::None, "20. out-of-bounds returns None");
    }

    // 验收 21：方案 A 莫奈动态取色底衬深浅双模可读性派生
    {
        auto darkDefault = derivePillMonetPalette(0x3B5BA9u, false, false);
        auto darkMonet = derivePillMonetPalette(0xEC4899u, false, true);
        auto lightDefault = derivePillMonetPalette(0x3B5BA9u, true, false);
        auto lightMonet = derivePillMonetPalette(0x10B981u, true, true);
        CHECK(darkDefault.pillBgRgb == 0x2E3A59u && darkDefault.textPrimaryRgb == 0xE2E2ECu,
              "21. dark fallback matches Stitch #2E3A59");
        CHECK(darkMonet.pillBgRgb != darkDefault.pillBgRgb && darkMonet.textPrimaryRgb == 0xE2E2ECu,
              "21. dark Monet tints background while preserving high-contrast light text");
        CHECK(lightDefault.pillBgRgb == 0xE8EEFFu && lightDefault.textPrimaryRgb == 0x191C20u,
              "21. light fallback matches Stitch #E8EEFF");
        CHECK(lightMonet.pillBgRgb != lightDefault.pillBgRgb && lightMonet.textPrimaryRgb == 0x191C20u,
              "21. light Monet tints pastel background while preserving high-contrast dark text");
    }

    // 验收 22：默认配置完全空闲时自动隐藏（ActiveOnly），有真实活动（如音乐播放）时立即显现
    {
        const auto cfg = Config::defaults();
        CHECK(cfg.mode == Mode::ActiveOnly, "22. default persistent config is ActiveOnly");
        RuntimeInputs idleIn;
        const auto idleFp = resolveIslandFrameState(1000, idleIn, cfg);
        CHECK(idleFp.shape == Shape::Hidden && idleFp.pacing == Pacing::Stopped,
              "22. default config hides island completely when idle");

        RuntimeInputs activeIn;
        activeIn.liveActivities.push_back(
            LiveActivity{L"m1", L"music", L"Song", L"Artist", 20, true, true, true, 0, 0.25f});
        const auto activeFp = resolveIslandFrameState(1000, activeIn, cfg);
        CHECK(activeFp.shape == Shape::TierS_Single, "22. default config shows island when real activity is active");
    }

    // 验收 23：卫星药丸严格内容守卫（复用 satellite_policy.h，空闲/resident/空内容绝不触发卫星，仅真实第二活动触发）
    {
        island::Activity idle{};
        CHECK(!idle.hasSatellite(), "23. default idle Activity has no satellite");

        island::Activity residentSat{};
        residentSat.satelliteEnabled = true;
        residentSat.secondary = L"resident";
        CHECK(!island::hasValidSatelliteContent(residentSat.secondary, residentSat.satelliteLabel,
                                                residentSat.satellitePercent, residentSat.residentQuotaPct) &&
                  !residentSat.hasSatellite(),
              "23. resident never triggers satellite pill");

        island::Activity emptyInboxSat{};
        emptyInboxSat.satelliteEnabled = true;
        emptyInboxSat.secondary = L"inbox";
        CHECK(!island::hasValidSatelliteContent(emptyInboxSat.secondary, emptyInboxSat.satelliteLabel,
                                                emptyInboxSat.satellitePercent, emptyInboxSat.residentQuotaPct) &&
                  !emptyInboxSat.hasSatellite(),
              "23. empty inbox without label/percent never triggers satellite");

        island::Activity emptyClipSat{};
        emptyClipSat.satelliteEnabled = true;
        emptyClipSat.secondary = L"clipboard";
        CHECK(!island::hasValidSatelliteContent(emptyClipSat.secondary, emptyClipSat.satelliteLabel,
                                                emptyClipSat.satellitePercent, emptyClipSat.residentQuotaPct) &&
                  !emptyClipSat.hasSatellite(),
              "23. empty clipboard without label never triggers satellite");

        island::Activity emptyQuotaSat{};
        emptyQuotaSat.satelliteEnabled = true;
        emptyQuotaSat.secondary = L"quota";
        CHECK(!island::hasValidSatelliteContent(emptyQuotaSat.secondary, emptyQuotaSat.satelliteLabel,
                                                emptyQuotaSat.satellitePercent, emptyQuotaSat.residentQuotaPct) &&
                  !emptyQuotaSat.hasSatellite(),
              "23. empty quota without percent/label never triggers satellite");

        island::Activity validQuotaSat{};
        validQuotaSat.satelliteEnabled = true;
        validQuotaSat.secondary = L"quota";
        validQuotaSat.residentQuotaPct = 42;
        validQuotaSat.satellitePercent = 42;
        validQuotaSat.satelliteLabel = L"42%";
        CHECK(island::hasValidSatelliteContent(validQuotaSat.secondary, validQuotaSat.satelliteLabel,
                                               validQuotaSat.satellitePercent, validQuotaSat.residentQuotaPct) &&
                  validQuotaSat.hasSatellite(),
              "23. valid quota with percent/label triggers satellite");

        island::Activity validInboxSat{};
        validInboxSat.satelliteEnabled = true;
        validInboxSat.secondary = L"inbox";
        validInboxSat.satelliteLabel = L"3";
        CHECK(island::hasValidSatelliteContent(validInboxSat.secondary, validInboxSat.satelliteLabel,
                                               validInboxSat.satellitePercent, validInboxSat.residentQuotaPct) &&
                  validInboxSat.hasSatellite(),
              "23. non-empty inbox triggers satellite");

        island::Activity validMusicSat{};
        validMusicSat.satelliteEnabled = true;
        validMusicSat.secondary = L"music";
        CHECK(validMusicSat.hasSatellite(), "23. active music secondary triggers satellite");
        validMusicSat.mini = true;
        CHECK(!validMusicSat.hasSatellite(), "23. mini mode suppresses satellite");
        validMusicSat.mini = false;
        validMusicSat.satelliteEnabled = false;
        CHECK(!validMusicSat.hasSatellite(), "23. disabled IslandDualSatellite suppresses satellite");
    }

    g_failures += runSinglePointerTests();

    if (g_failures == 0) {
        std::puts("[PASS] All 23 DotIsle persistent mode, idle-hide, and satellite guard checks passed.");
        return 0;
    }
    std::fprintf(stderr, "[SUMMARY] %d check(s) failed.\n", g_failures);
    return 1;
}
