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

    // 验收 15：WNF 状态戳低开销门控、动态扩缓冲重试与兜底对账时间线集成回归
    {
        using island::kDefaultToastFreshnessWindowMs;
        using island::kDefaultWnfReconcileIntervalMs;
        using island::kMaxReconcileToastAgeMs;
        using island::kMaxWnfBufferBytes;
        using island::kNtStatusBufferTooSmall;
        using island::kNtStatusSuccess;
        using island::queryWnfStampWithRetry;
        using island::ToastIdentityKey;
        using island::WnfEnumerateReason;
        using island::WnfNotificationGate;
        using island::WnfStampSample;
        using island::WnfStateName;

        // 15.0 默认兜底对账周期严格小于 10s 新鲜度窗口
        static_assert(kDefaultWnfReconcileIntervalMs < kDefaultToastFreshnessWindowMs,
                      "15.0 default WNF reconcile interval is strictly shorter than 10s freshness window");

        WnfNotificationGate gate;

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
        auto dBeforeReconcile =
            gate.evaluate(7520 + kDefaultWnfReconcileIntervalMs - 1, WnfStampSample{true, 0u});
        CHECK(!dBeforeReconcile.shouldEnumerate && dBeforeReconcile.reason == WnfEnumerateReason::Skip,
              "15.5 1ms before reconcile interval still skips");
        auto dReconcile = gate.evaluate(7520 + kDefaultWnfReconcileIntervalMs, WnfStampSample{true, 0u});
        CHECK(dReconcile.shouldEnumerate && dReconcile.reason == WnfEnumerateReason::ReconcileInterval,
              "15.5 reaching reconcile interval triggers fallback enumeration");
        gate.recordEnumerationCompleted(7520 + kDefaultWnfReconcileIntervalMs + 10, WnfStampSample{true, 0u});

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

        // 15.8 WNF 动态扩缓冲重试（STATUS_BUFFER_TOO_SMALL -> 扩容重试成功、越界拒绝与错误降级）
        {
            // (a) 首次 256B 不够，返回 STATUS_BUFFER_TOO_SMALL 并回填 512B 需求 -> 动态扩容重试成功
            int calls = 0;
            uint32_t observedRetryBufSize = 0;
            auto sGrow = queryWnfStampWithRetry(
                [&](const WnfStateName* name, uint32_t* stamp, void* buf, uint32_t* bufSize) -> int32_t {
                    ++calls;
                    CHECK(name != nullptr && name->data[0] == 0xA3BC1035u && name->data[1] == 0x0D83063Eu,
                          "15.8 WNF state name matches WNF_SHEL_NOTIFICATIONS");
                    if (calls == 1) {
                        CHECK(*bufSize == 256u && buf != nullptr, "15.8 initial call uses 256B stack buffer");
                        *bufSize = 512u;
                        return kNtStatusBufferTooSmall;
                    }
                    observedRetryBufSize = *bufSize;
                    *stamp = 0x9Cu;
                    *bufSize = 512u;
                    return kNtStatusSuccess;
                });
            CHECK(calls == 2 && observedRetryBufSize == 512u && sGrow.available && sGrow.changeStamp == 0x9Cu,
                  "15.8 STATUS_BUFFER_TOO_SMALL dynamically grows buffer and succeeds on retry");

            // (b) 需求超过上限（> kMaxWnfBufferBytes）拒绝扩容，不发生无界分配
            int oversizeCalls = 0;
            auto sOversize = queryWnfStampWithRetry(
                [&](const WnfStateName*, uint32_t*, void*, uint32_t* bufSize) -> int32_t {
                    ++oversizeCalls;
                    *bufSize = kMaxWnfBufferBytes + 1u;
                    return kNtStatusBufferTooSmall;
                });
            CHECK(oversizeCalls == 1 && !sOversize.available,
                  "15.8 oversized STATUS_BUFFER_TOO_SMALL is rejected without retry");

            // (c) 连续两次 STATUS_BUFFER_TOO_SMALL 仅重试一次后诚实降级
            int doubleSmallCalls = 0;
            auto sDoubleSmall = queryWnfStampWithRetry(
                [&](const WnfStateName*, uint32_t*, void*, uint32_t* bufSize) -> int32_t {
                    ++doubleSmallCalls;
                    *bufSize = 512u;
                    return kNtStatusBufferTooSmall;
                });
            CHECK(doubleSmallCalls == 2 && !sDoubleSmall.available,
                  "15.8 repeated STATUS_BUFFER_TOO_SMALL is bounded to single retry");

            // (d) 非法参数（0xC000000D）直接降级，不重试
            int errCalls = 0;
            auto sErr = queryWnfStampWithRetry(
                [&](const WnfStateName*, uint32_t*, void*, uint32_t*) -> int32_t {
                    ++errCalls;
                    return static_cast<int32_t>(0xC000000Du);
                });
            CHECK(errCalls == 1 && !sErr.available, "15.8 invalid parameter status falls back without retry");
        }

        // 15.9 集成时间线回归：changeStamp 漏报 + 兜底到期 + 通知超过 10s 不漏报不吞通知
        {
            struct SimulatedToast {
                uint32_t id = 0;
                int64_t createdMs = 0;
            };
            auto runTimeline = [](uint64_t reconcileMs, uint64_t lastEnumMs, uint64_t toastCreatedMs,
                                  uint64_t reconcileAtMs, int& delivered, int& skippedByAge) {
                WnfNotificationGate timelineGate(reconcileMs);
                std::set<ToastIdentityKey> seen;
                bool seeded = false;

                // 基线枚举（t = lastEnumMs）
                auto dBase = timelineGate.evaluate(lastEnumMs, WnfStampSample{true, 7u});
                CHECK(dBase.shouldEnumerate, "15.9 baseline enumerates");
                seeded = true;
                timelineGate.recordEnumerationCompleted(lastEnumMs, WnfStampSample{true, 7u});

                // 通知在 toastCreatedMs 到达，但 WNF changeStamp 漏报仍为 7u
                auto dMid = timelineGate.evaluate(toastCreatedMs + 1000, WnfStampSample{true, 7u});
                CHECK(!dMid.shouldEnumerate, "15.9 missed changeStamp skips before reconcile");

                // 兜底对账在 reconcileAtMs 触发
                auto dRec = timelineGate.evaluate(reconcileAtMs, WnfStampSample{true, 7u});
                CHECK(dRec.shouldEnumerate && dRec.reason == WnfEnumerateReason::ReconcileInterval,
                      "15.9 reconcile fires at reconcileAtMs");

                const uint64_t maxAgeMs = timelineGate.effectiveMaxToastAgeMs(reconcileAtMs, dRec.reason);
                std::set<ToastIdentityKey> current;
                SimulatedToast toast{101u, static_cast<int64_t>(toastCreatedMs)};
                ToastIdentityKey key{toast.id, toast.createdMs};
                current.insert(key);
                if (seeded && !seen.contains(key)) {
                    const int64_t ageMs = static_cast<int64_t>(reconcileAtMs) - toast.createdMs;
                    if (ageMs < 0 || static_cast<uint64_t>(ageMs) > maxAgeMs) {
                        ++skippedByAge;
                    } else {
                        ++delivered;
                    }
                }
                seen.swap(current);
                timelineGate.recordEnumerationCompleted(reconcileAtMs, WnfStampSample{true, 7u});
            };

            // (a) 默认 8s 兜底窗口：lastEnum=1s, toast=2s, reconcile=9s, age=7s <= 10s -> 必须送达
            int delivered8s = 0, skipped8s = 0;
            runTimeline(kDefaultWnfReconcileIntervalMs, 1000, 2000, 9000, delivered8s, skipped8s);
            CHECK(delivered8s == 1 && skipped8s == 0,
                  "15.9 default 8s reconcile delivers toast (age=7s) with 0 skipped");

            // (b) 延迟/15s 兜底窗口：lastEnum=1s, toast=2s, reconcile=16s, age=14s > 10s -> 动态放宽上限后必须送达
            int delivered15s = 0, skipped15s = 0;
            runTimeline(15000, 1000, 2000, 16000, delivered15s, skipped15s);
            CHECK(delivered15s == 1 && skipped15s == 0,
                  "15.9 delayed 15s reconcile relaxes age ceiling so 14s-old toast is delivered instead of swallowed");

            // (c) 非兜底枚举（StampChanged）仍严格执行 10s 新鲜度上限；长休眠后兜底上限受 60s 封顶保护
            WnfNotificationGate capGate(15000);
            capGate.recordEnumerationCompleted(1000, WnfStampSample{true, 7u});
            CHECK(capGate.effectiveMaxToastAgeMs(16000, WnfEnumerateReason::StampChanged) ==
                      kDefaultToastFreshnessWindowMs,
                  "15.9 non-reconcile StampChanged keeps strict 10s freshness ceiling");
            CHECK(capGate.effectiveMaxToastAgeMs(1000 + 3600000, WnfEnumerateReason::ReconcileInterval) ==
                      kMaxReconcileToastAgeMs,
                  "15.9 reconcile age relaxation is capped at 60s after long suspend");
        }
    }

    // 验收 16：AUMID -> DisplayName 有界 LRU + TTL 缓存与同轮/跨轮 RPC 次数集成断言
    {
        using island::AppDisplayNameCache;
        using island::resolveAppDisplayName;
        using island::ToastIdentityKey;

        // 16.1 空 AUMID / 空 DisplayName 拒绝写入，不污染缓存
        {
            AppDisplayNameCache cache(3, 300000);
            CHECK(!cache.put(L"", L"EmptyApp", 1000), "16.1 empty AUMID is rejected");
            CHECK(!cache.put(L"Contoso.Chat", L"", 1000), "16.1 empty DisplayName is rejected");
            CHECK(cache.empty() && cache.find(L"Contoso.Chat", 1000) == nullptr,
                  "16.1 cache remains empty after rejected inserts");
        }

        // 16.2 有界容量 LRU 淘汰与 TTL 过期刷新
        {
            AppDisplayNameCache cache(3, 60000);
            CHECK(cache.put(L"App.One", L"One", 1000), "16.2 insert App.One");
            CHECK(cache.put(L"App.Two", L"Two", 1000), "16.2 insert App.Two");
            CHECK(cache.put(L"App.Three", L"Three", 1000), "16.2 insert App.Three");
            // 命中 App.One 使其成为 MRU，插入 App.Four 应淘汰最久未用的 App.Two
            const auto* oneHit = cache.find(L"App.One", 2000);
            CHECK(oneHit != nullptr && *oneHit == L"One", "16.2 touch App.One promotes MRU");
            CHECK(cache.put(L"App.Four", L"Four", 2000), "16.2 insert 4th triggers LRU eviction");
            CHECK(cache.size() == 3 && cache.find(L"App.Two", 2000) == nullptr,
                  "16.2 LRU entry App.Two evicted and size bounded at 3");
            CHECK(cache.find(L"App.One", 2000) != nullptr && cache.find(L"App.Three", 2000) != nullptr &&
                      cache.find(L"App.Four", 2000) != nullptr,
                  "16.2 most recent 3 entries retained");
            // 超过 TTL（60000ms）后过期失效
            CHECK(cache.find(L"App.One", 1000 + 60000) == nullptr,
                  "16.2 entry expires once TTL elapses");
        }

        // 16.3 集成顺序建模（seen 过滤 + resolveAppDisplayName）：证明同轮并发与跨轮新通知均真实命中并减少 DisplayInfo RPC
        {
            struct MockToast {
                uint32_t id = 0;
                int64_t createdTicks = 0;
                std::wstring aumid;
                std::wstring displayName;
            };

            AppDisplayNameCache cache(256, 300000);
            std::set<ToastIdentityKey> seen;
            bool seeded = false;
            int displayInfoRpcCalls = 0;
            int deliveredCount = 0;

            auto processSnapshot = [&](uint64_t nowMs, const std::vector<MockToast>& items) {
                std::set<ToastIdentityKey> current;
                for (const auto& item : items) {
                    const ToastIdentityKey key{item.id, item.createdTicks};
                    current.insert(key);
                    if (!seeded || seen.contains(key)) {
                        continue;
                    }
                    const std::wstring label = resolveAppDisplayName(cache, item.aumid, nowMs, [&]() {
                        ++displayInfoRpcCalls;
                        return item.displayName;
                    });
                    CHECK(label == item.displayName, "16.3 resolved displayName matches source app");
                    ++deliveredCount;
                }
                seen.swap(current);
                seeded = true;
            };

            // 第 1 轮（基线 seed）：1 条历史通知，不触发 DisplayInfo RPC
            processSnapshot(1000, {{1u, 100, L"Contoso.Chat", L"Contoso Chat"}});
            CHECK(displayInfoRpcCalls == 0 && deliveredCount == 0,
                  "16.3 seed round invokes 0 DisplayInfo RPCs");

            // 第 2 轮（同轮多条同应用通知）：Contoso.Chat x2 + Fabrikam.Mail x1（共 3 条新通知）
            // 预期仅 2 次 DisplayInfo RPC（第 2 条 Contoso.Chat 同轮命中缓存）
            processSnapshot(2000, {
                                      {1u, 100, L"Contoso.Chat", L"Contoso Chat"},
                                      {2u, 200, L"Contoso.Chat", L"Contoso Chat"},
                                      {3u, 201, L"Contoso.Chat", L"Contoso Chat"},
                                      {4u, 202, L"Fabrikam.Mail", L"Fabrikam Mail"},
                                  });
            CHECK(deliveredCount == 3 && displayInfoRpcCalls == 2,
                  "16.3 same-round burst hits cache (3 new toasts -> 2 DisplayInfo RPCs, 1 hit)");

            // 第 3 轮（前序通知全部消失后，跨轮再来 2 条新通知）：Contoso.Chat + Fabrikam.Mail
            // 预期 0 次新增 DisplayInfo RPC（2 次全部跨轮命中缓存！）
            processSnapshot(5000, {
                                      {5u, 500, L"Contoso.Chat", L"Contoso Chat"},
                                      {6u, 501, L"Fabrikam.Mail", L"Fabrikam Mail"},
                                  });
            CHECK(deliveredCount == 5 && displayInfoRpcCalls == 2,
                  "16.3 cross-round new toasts after dismissal hit cache (5 delivered -> still 2 DisplayInfo RPCs, 3 total hits)");

            // 第 4 轮（超过 300000ms TTL 后应用改名）：刷新 1 次 DisplayInfo RPC 并更新缓存
            processSnapshot(305000, {
                                        {7u, 30500, L"Contoso.Chat", L"Contoso Chat Pro"},
                                    });
            CHECK(deliveredCount == 6 && displayInfoRpcCalls == 3,
                  "16.3 expired TTL refreshes DisplayInfo once (3 RPCs total)");
        }
    }

    // 验收 17：常驻配置快照完整性与 avoid_maximized 整包往返保真（防止下发快照漏字段导致 UI 弹回与静默抹除）
    {
        auto cfg = Config::defaults();
        cfg.mode = Mode::AlwaysOn;
        cfg.layoutStyle = LayoutStyle::InlineStrip;
        cfg.stripStyle = StripStyle::Stacked;
        cfg.stripMaxTiles = 6;
        cfg.stripMaxWidth = 1080;
        cfg.stripCompressOnMedia = false;
        cfg.avoidMaximized = true;
        cfg.idleOpacity = 72;
        cfg.expandTrigger = ExpandTrigger::Click;
        cfg.hoverExpandDelayMs = 420;
        cfg.collapseDelayMs = 680;
        cfg.wheelPagingEnabled = false;
        cfg.globalClickThrough = true;
        cfg.reducedMotion = false;

        std::unordered_map<std::wstring, std::wstring> strs;
        std::unordered_map<std::wstring, int> nums;
        std::unordered_map<std::wstring, bool> bools;
        visitConfigSnapshotFields(
            cfg,
            [&](const wchar_t* key, const std::wstring& val) { strs[key] = val; },
            [&](const wchar_t* key, int val) { nums[key] = val; },
            [&](const wchar_t* key, bool val) { bools[key] = val; });

        CHECK(strs.size() + nums.size() + bools.size() == 17, "17. snapshot emits all 17 scalar persistent fields");
        CHECK(bools.contains(L"avoid_maximized") && bools[L"avoid_maximized"] == true,
              "17. snapshot includes avoid_maximized=true");
        CHECK(strs.contains(L"strip_style") && strs[L"strip_style"] == L"stacked",
              "17. snapshot includes strip_style");
        CHECK(nums.contains(L"strip_max_width") && nums[L"strip_max_width"] == 1080,
              "17. snapshot includes strip_max_width");
        CHECK(nums.contains(L"idle_opacity") && nums[L"idle_opacity"] == 72,
              "17. snapshot includes idle_opacity");

        // 模拟控制中心修改另一项设置（如 reduced_motion=true）后整包回传并反序列化，avoid_maximized 必须保持 true
        bools[L"reduced_motion"] = true;
        auto roundTrip = Config::defaults();
        roundTrip.mode = parseMode(strs[L"mode"]);
        roundTrip.layoutStyle = parseLayoutStyle(strs[L"layout_style"]);
        roundTrip.stripStyle = parseStripStyle(strs[L"strip_style"]);
        roundTrip.edgePeekAnchor = parseEdgeAnchor(strs[L"edge_peek_anchor"]);
        roundTrip.idleContent = parseIdleContent(strs[L"idle_content"]);
        roundTrip.idleClockFormat = parseClockFormat(strs[L"idle_clock_format"]);
        roundTrip.stripMaxTiles = nums[L"strip_max_tiles"];
        roundTrip.stripMaxWidth = nums[L"strip_max_width"];
        roundTrip.stripCompressOnMedia = bools[L"strip_compress_on_media"];
        roundTrip.avoidMaximized = bools[L"avoid_maximized"];
        roundTrip.idleOpacity = nums[L"idle_opacity"];
        roundTrip.expandTrigger = parseExpandTrigger(strs[L"expand_trigger"]);
        roundTrip.hoverExpandDelayMs = nums[L"hover_expand_delay_ms"];
        roundTrip.collapseDelayMs = nums[L"collapse_delay_ms"];
        roundTrip.wheelPagingEnabled = bools[L"wheel_paging_enabled"];
        roundTrip.globalClickThrough = bools[L"global_click_through"];
        roundTrip.reducedMotion = bools[L"reduced_motion"];

        CHECK(roundTrip.avoidMaximized == true, "17. avoid_maximized survives full-package update round-trip");
        CHECK(roundTrip.reducedMotion == true, "17. updated sibling field applied");
        CHECK(roundTrip.stripMaxWidth == 1080 && roundTrip.idleOpacity == 72,
              "17. strip_max_width and idle_opacity survive round-trip");
    }

    if (g_failures == 0) {
        std::puts("[PASS] All 17 DotIsle persistent, toast & WNF/AUMID cache acceptance checks passed.");
        return 0;
    }
    std::fprintf(stderr, "[SUMMARY] %d check(s) failed.\n", g_failures);
    return 1;
}
