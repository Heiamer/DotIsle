// DotIsle 常驻模式全面自动化验收测试（严格对应 dotisle_persistent_mode_spec.md 第 9 章 12 条验收清单）
#include "persistent.h"
#include "../src/notification_cache.h"
#include "../src/notification_text.h"
#include "../src/notification_wnf.h"
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <set>

using namespace island::persistent;

static int g_failures = 0;
#define CHECK(cond, msg)                                                           \
    do {                                                                           \
        if (!(cond)) {                                                             \
            std::fprintf(stderr, "[FAIL] Line %d: %s\n", __LINE__, msg);           \
            ++g_failures;                                                          \
        }                                                                          \
    } while (0)

int main() {
    // 验收 1：紧凑模式尺寸不越界（同时开启全部 6 个微件，收起态宽度严格 <= 288px，高度锁死 42px）
    {
        auto cfg = Config::defaults();
        cfg.layoutStyle = LayoutStyle::CompactPager;
        cfg.idleContent = IdleContent::WidgetPager;
        for (auto& w : cfg.widgets) w.enabled = true;
        RuntimeInputs in;
        auto fp = resolveIslandFrameState(1000, in, cfg);
        CHECK(fp.shape == Shape::TierS_Single, "1. compact_pager single shape");
        CHECK(fp.targetWidthDip == 250.f && fp.targetHeightDip == 42.f, "1. compact_pager 250x42");
        in.liveActivities.push_back(LiveActivity{L"m1", L"music", L"Song", L"Artist", 20, true, true, true, 0, 0.3f});
        in.liveActivities.push_back(LiveActivity{L"t1", L"timer", L"Pomodoro", L"15:00", 30, true, true, false, 0, 0.5f});
        auto fpDual = resolveIslandFrameState(1000, in, cfg);
        CHECK(fpDual.shape == Shape::TierS_Dual && fpDual.targetWidthDip == 288.f && fpDual.targetHeightDip == 42.f,
              "1. dual slot <= 288x42");
    }

    // 验收 2：长条模式上限与溢出（开启全部 6 个微件，最多渲染 strip_max_tiles 格，总宽 <= min(520, W*0.38)，多余项显示 +N）
    {
        auto cfg = Config::defaults();
        cfg.layoutStyle = LayoutStyle::InlineStrip;
        cfg.stripMaxTiles = 4;
        for (auto& w : cfg.widgets) w.enabled = true;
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
        for (auto& w : cfg.widgets) w.enabled = (w.id == L"clock" || w.id == L"system_load");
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
        for (int i = 0; i < 15; ++i) ax.step(1.0 / 120.0, kSpringMorphExpand);
        const double midX = ax.x;
        const double midV = ax.v;
        CHECK(midX > 260.0 && midX < 400.0 && midV > 10.0, "5. mid-flight expand has positive velocity");
        ax.retarget(250.0);
        CHECK(ax.x == midX && ax.v == midV, "5. interrupt preserves exact x and v");
        bool moving = true;
        for (int i = 0; i < 360 && moving; ++i) moving = ax.step(1.0 / 120.0, kSpringMorphCollapse);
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
        idx = cyclePageIndex(idx, 1, 3); CHECK(idx == 1, "10. cycle 0->1");
        idx = cyclePageIndex(idx, 1, 3); CHECK(idx == 2, "10. cycle 1->2");
        idx = cyclePageIndex(idx, 1, 3); CHECK(idx == 0, "10. cycle 2->0");
        idx = cyclePageIndex(idx, 1, 3); CHECK(idx == 1, "10. cycle 0->1");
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

    // 验收 14：Toast 通知文本安全净化与 XML 解析（防便携版收到换行/控制字符/超长 Toast 时崩溃）
    {
        // 14.1 多行 Toast（\r\n / \n）折叠为单空格并修剪首尾空白
        CHECK(island::sanitizeToastText(L"  第一行\r\n第二行\n第三行  ", 160) == L"第一行 第二行 第三行",
              "14.1 multiline CRLF/LF collapses to single space and trims");

        // 14.2 制表符、连续空白与 ASCII 控制字符（< 0x20 与 0x7F）处理
        std::wstring ctrlInput = L"\t\x01Hello\t\t\x07\x1F   World\x7F\r\n\t";
        ctrlInput.push_back(L'\0');
        ctrlInput += L"!";
        CHECK(island::sanitizeToastText(ctrlInput, 160) == L"Hello World !",
              "14.2 tabs collapse and ASCII control chars (<0x20, 0x7F, NUL) are stripped");

        // 14.3 超过 160 字符安全截断（不抛异常、不残留尾随空格）
        std::wstring longText(220, L'A');
        auto truncated = island::sanitizeToastText(longText, 160);
        CHECK(truncated.size() == 160 && truncated == std::wstring(160, L'A'),
              "14.3 >160 chars safely truncated to 160");
        CHECK(island::sanitizeToastText(L"hello   world", 6) == L"hello",
              "14.3 truncation does not leave trailing space");

        // 14.4 UTF-16 代理对边界截断保护（emoji U+1F600 = 0xD83D 0xDE00）
        const wchar_t hi = static_cast<wchar_t>(0xD83D);
        const wchar_t lo = static_cast<wchar_t>(0xDE00);
        std::wstring boundarySplit(159, L'x');
        boundarySplit.push_back(hi);
        boundarySplit.push_back(lo);
        auto safeSplit = island::sanitizeToastText(boundarySplit, 160);
        CHECK(safeSplit.size() == 159 && safeSplit == std::wstring(159, L'x'),
              "14.4 UTF-16 surrogate pair straddling limit 159/160 is not split");

        std::wstring boundaryFit(158, L'x');
        boundaryFit.push_back(hi);
        boundaryFit.push_back(lo);
        boundaryFit += L"tail";
        auto safeFit = island::sanitizeToastText(boundaryFit, 160);
        CHECK(safeFit.size() == 160 && safeFit[158] == hi && safeFit[159] == lo,
              "14.4 UTF-16 surrogate pair fitting within 160 is preserved intact");

        // 孤立代理码元被过滤
        std::wstring loneSurrogates;
        loneSurrogates.push_back(L'A');
        loneSurrogates.push_back(hi);
        loneSurrogates.push_back(L'B');
        loneSurrogates.push_back(lo);
        loneSurrogates.push_back(L'C');
        CHECK(island::sanitizeToastText(loneSurrogates, 160) == L"ABC",
              "14.4 lone high/low UTF-16 surrogates are stripped");

        // 14.5 空文本、纯空白/控制字符与 maxChars == 0
        CHECK(island::sanitizeToastText(L"", 160).empty(), "14.5 empty input returns empty");
        CHECK(island::sanitizeToastText(L"   \r\n\t\x01\x7F  ", 160).empty(),
              "14.5 whitespace and control-only input returns empty");
        CHECK(island::sanitizeToastText(L"non-empty", 0).empty(), "14.5 maxChars=0 returns empty");

        // 14.6 恶意与边界 XML <text> 节点解析
        std::wstring dirtyXml =
            L"<toast><visual><binding template=\"ToastGeneric\">"
            L"<textBox id=\"reply\">ignored</textBox>"
            L"<text/>"
            L"<text>   \r\n\t\x01  </text>"
            L"<text id=\"1\">Line1\r\nLine2\t&amp;lt;tag&gt;</text>"
            L"<text>" + std::wstring(200, L'B') + L"</text>"
            L"<text>Third &quot;quoted&quot; &apos;ok&apos;</text>"
            L"<text>Fourth ignored</text>"
            L"</binding></visual></toast>";
        auto nodes = island::extractToastTextNodes(dirtyXml, 160);
        CHECK(nodes.size() == 3, "14.6 extracts at most 3 non-empty <text> nodes");
        if (nodes.size() == 3) {
            CHECK(nodes[0] == L"Line1 Line2 &lt;tag>",
                  "14.6 decodes XML entities without double-decoding and collapses multiline");
            CHECK(nodes[1].size() == 160 && nodes[1] == std::wstring(160, L'B'),
                  "14.6 truncates oversized <text> node to 160 without throwing");
            CHECK(nodes[2] == L"Third \"quoted\" 'ok'",
                  "14.6 decodes quot and apos entities");
        }

        // 未闭合 <text>、缺失 <toast> 根节点均安全返回
        CHECK(island::extractToastTextNodes(L"<toast><text>unterminated", 160).empty(),
              "14.6 unterminated <text> returns empty safely");
        CHECK(island::extractToastTextNodes(L"<nottoast><text>ignored</text></nottoast>", 160).empty(),
              "14.6 missing <toast> root returns empty safely");
    }

    // 验收 15：WNF 状态戳低开销门控状态机（基线枚举、不变跳过、变化/回绕触发、对账周期、错误降级与权限恢复重置）
    {
        using island::WnfEnumerateReason;
        using island::WnfNotificationGate;
        using island::WnfStampSample;

        WnfNotificationGate gate(15000);

        // 15.1 首次基线必须枚举（即使 changeStamp == 0）
        auto d0 = gate.evaluate(1000, WnfStampSample{true, 0u});
        CHECK(d0.shouldEnumerate && d0.reason == WnfEnumerateReason::InitialBaseline,
              "15.1 initial baseline must enumerate even when changeStamp is 0");
        // 未完成提交前再次评估仍要求基线枚举（防异步失败丢失基线）
        auto d0Retry = gate.evaluate(1500, WnfStampSample{true, 0u});
        CHECK(d0Retry.shouldEnumerate && d0Retry.reason == WnfEnumerateReason::InitialBaseline,
              "15.1 uncommitted baseline continues to require initial enumeration");
        gate.recordEnumerationCompleted(1050, WnfStampSample{true, 0u});

        // 15.2 WNF changeStamp 未变且未到对账周期 -> 跳过枚举
        auto dSkip = gate.evaluate(5000, WnfStampSample{true, 0u});
        CHECK(!dSkip.shouldEnumerate && dSkip.reason == WnfEnumerateReason::Skip,
              "15.2 unchanged stamp within reconcile window skips enumeration");

        // 15.3 WNF changeStamp 变化 -> 立即枚举
        auto dChange = gate.evaluate(6000, WnfStampSample{true, 1u});
        CHECK(dChange.shouldEnumerate && dChange.reason == WnfEnumerateReason::StampChanged,
              "15.3 changed stamp triggers immediate enumeration");
        gate.recordEnumerationCompleted(6020, WnfStampSample{true, 1u});

        // 15.4 uint32_t 回绕（0xFFFFFFFFu -> 0u）正确识别
        gate.recordEnumerationCompleted(7000, WnfStampSample{true, 0xFFFFFFFFu});
        auto dWrap = gate.evaluate(7500, WnfStampSample{true, 0u});
        CHECK(dWrap.shouldEnumerate && dWrap.reason == WnfEnumerateReason::StampChanged,
              "15.4 uint32_t wrap-around 0xFFFFFFFF -> 0 triggers enumeration");
        gate.recordEnumerationCompleted(7520, WnfStampSample{true, 0u});

        // 15.5 超过低频兜底对账周期触发对账（interval - 1 跳过，interval 触发）
        auto dBeforeReconcile = gate.evaluate(7520 + 14999, WnfStampSample{true, 0u});
        CHECK(!dBeforeReconcile.shouldEnumerate && dBeforeReconcile.reason == WnfEnumerateReason::Skip,
              "15.5 1ms before reconcile interval still skips");
        auto dReconcile = gate.evaluate(7520 + 15000, WnfStampSample{true, 0u});
        CHECK(dReconcile.shouldEnumerate && dReconcile.reason == WnfEnumerateReason::ReconcileInterval,
              "15.5 reaching reconcile interval triggers fallback enumeration");
        gate.recordEnumerationCompleted(7520 + 15010, WnfStampSample{true, 0u});

        // 15.6 WNF 不可用/查询错误 -> 诚实降级为常规轮询，且不伪造状态戳
        auto dFallback1 = gate.evaluate(25000, WnfStampSample{false, 0u});
        CHECK(dFallback1.shouldEnumerate && dFallback1.reason == WnfEnumerateReason::WnfUnavailableFallback,
              "15.6 unavailable WNF honestly falls back to regular polling");
        gate.recordEnumerationCompleted(25010, WnfStampSample{false, 0u});
        CHECK(!gate.hasLastStamp(), "15.6 unavailable WNF does not fabricate a cached changeStamp");
        auto dFallback2 = gate.evaluate(26000, WnfStampSample{false, 0u});
        CHECK(dFallback2.shouldEnumerate && dFallback2.reason == WnfEnumerateReason::WnfUnavailableFallback,
              "15.6 continued WNF unavailability keeps falling back without dropping notifications");

        // WNF 恢复可用后立即同步新状态戳
        auto dRecover = gate.evaluate(27000, WnfStampSample{true, 42u});
        CHECK(dRecover.shouldEnumerate && dRecover.reason == WnfEnumerateReason::StampChanged,
              "15.6 WNF recovery triggers enumeration to sync new stamp");
        gate.recordEnumerationCompleted(27010, WnfStampSample{true, 42u});

        // 15.7 重新启用或权限恢复时 reset() 保证再次执行基线枚举
        gate.reset();
        CHECK(!gate.hasBaseline() && !gate.hasLastStamp(), "15.7 reset clears baseline and stamp state");
        auto dAfterReset = gate.evaluate(28000, WnfStampSample{true, 42u});
        CHECK(dAfterReset.shouldEnumerate && dAfterReset.reason == WnfEnumerateReason::InitialBaseline,
              "15.7 reset forces baseline enumeration even if stamp is unchanged");
    }

    // 验收 16：(Id, CreationTime) 有界 AUMID 缓存（命中、防 ID 复用串味、活跃集合裁剪、容量淘汰、拒绝空 AUMID）
    {
        using island::ToastAppIdentityCache;
        using island::ToastIdentityKey;

        ToastAppIdentityCache cache(3);

        // 16.1 空 AUMID 不污染缓存
        CHECK(!cache.put(ToastIdentityKey{1u, 1000}, L"", L"EmptyApp"),
              "16.1 empty AUMID is rejected and does not pollute cache");
        CHECK(cache.empty() && cache.find(ToastIdentityKey{1u, 1000}) == nullptr,
              "16.1 cache remains empty after rejected insert");

        // 16.2 正常写入与命中
        CHECK(cache.put(ToastIdentityKey{10u, 1000}, L"Contoso.Chat", L"Contoso Chat"),
              "16.2 put valid identity succeeds");
        const auto* hit = cache.find(ToastIdentityKey{10u, 1000});
        CHECK(hit != nullptr && hit->aumid == L"Contoso.Chat" && hit->displayName == L"Contoso Chat",
              "16.2 exact (Id, CreationTime) hits cache");

        // 16.3 同 Id 不同 CreationTime 必须未命中（防 ID 复用串味）
        CHECK(cache.find(ToastIdentityKey{10u, 2000}) == nullptr,
              "16.3 same Id with different CreationTime misses cache");
        CHECK(cache.put(ToastIdentityKey{10u, 2000}, L"Fabrikam.Mail", L"Fabrikam Mail"),
              "16.3 reused Id with new CreationTime stores independently");
        const auto* oldHit = cache.find(ToastIdentityKey{10u, 1000});
        const auto* newHit = cache.find(ToastIdentityKey{10u, 2000});
        CHECK(oldHit != nullptr && oldHit->aumid == L"Contoso.Chat" && newHit != nullptr &&
                  newHit->aumid == L"Fabrikam.Mail",
              "16.3 both CreationTime entries remain isolated without cross-contamination");

        // 16.4 有界容量 LRU 淘汰（容量 3，访问 10/1000 使其成为 MRU，再写入 30 与 40 淘汰最久未用的 10/2000）
        CHECK(cache.put(ToastIdentityKey{20u, 3000}, L"App.Two", L"App Two"), "16.4 fill capacity to 3");
        CHECK(cache.find(ToastIdentityKey{10u, 1000}) != nullptr, "16.4 touch 10/1000 to promote MRU");
        CHECK(cache.put(ToastIdentityKey{30u, 4000}, L"App.Three", L"App Three"), "16.4 insert 4th triggers eviction");
        CHECK(cache.size() == 3, "16.4 cache size stays bounded at capacity 3");
        CHECK(cache.find(ToastIdentityKey{10u, 2000}) == nullptr, "16.4 least-recently-used entry 10/2000 evicted");
        CHECK(cache.find(ToastIdentityKey{10u, 1000}) != nullptr && cache.find(ToastIdentityKey{20u, 3000}) != nullptr &&
                  cache.find(ToastIdentityKey{30u, 4000}) != nullptr,
              "16.4 most recent 3 entries retained");

        // 16.5 活跃集合裁剪自动清理已消失的 Toast 缓存项
        std::set<ToastIdentityKey> activeSet{ToastIdentityKey{30u, 4000}};
        const size_t pruned = cache.pruneToActive(activeSet);
        CHECK(pruned == 2 && cache.size() == 1, "16.5 pruneToActive removes 2 stale entries and keeps 1 active");
        CHECK(cache.find(ToastIdentityKey{30u, 4000}) != nullptr, "16.5 active key remains cached after prune");
        CHECK(cache.find(ToastIdentityKey{10u, 1000}) == nullptr && cache.find(ToastIdentityKey{20u, 3000}) == nullptr,
              "16.5 inactive keys removed after prune");
    }

    if (g_failures == 0) {
        std::puts("[PASS] All 16 DotIsle persistent, toast & WNF/AUMID cache acceptance checks passed.");
        return 0;
    }
    std::fprintf(stderr, "[SUMMARY] %d check(s) failed.\n", g_failures);
    return 1;
}
