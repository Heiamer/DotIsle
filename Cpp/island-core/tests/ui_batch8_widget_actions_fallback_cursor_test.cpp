#include "desktop_widget_action.h"
#include "desktop_widget_pointer_fsm.h"
#include "desktop_widget_scheduler.h"
#include "skia_text_fallback_core.h"

#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <limits>
#include <string>
#include <unordered_map>
#include <vector>

namespace {

int g_passed = 0;
int g_failed = 0;

void check(bool cond, const char* expr, int line) {
    if (cond) {
        ++g_passed;
    } else {
        ++g_failed;
        std::fprintf(stderr, "[FAIL] 行 %d: %s\n", line, expr);
    }
}

#define CHECK(expr) check(static_cast<bool>(expr), #expr, __LINE__)

using namespace island::desktop_widget;
using namespace island::skia_text;

// ---------------- 1. 强类型动作契约与 4 处动作错配回归测试 ----------------
void testWidgetActionContract() {
    // 核实 4 处已修复的动作枚举值精确对齐宿主 runWidgetAction
    CHECK(toWidgetActionInt(WidgetActionId::WhiteNoiseToggle) == 10);
    CHECK(toWidgetActionInt(WidgetActionId::HydrationRecord) == 3);
    CHECK(toWidgetActionInt(WidgetActionId::FocusReset) == 25);
    CHECK(toWidgetActionInt(WidgetActionId::SettingsSystem) == 15);
    CHECK(toWidgetActionInt(WidgetActionId::SettingsNetwork) == 16);
    CHECK(toWidgetActionInt(WidgetActionId::MediaPrevious) == 18);

    // 确认错配编号之间严格区分
    CHECK(WidgetActionId::WhiteNoiseToggle != WidgetActionId::MediaPrevious);
    CHECK(WidgetActionId::SettingsSystem != WidgetActionId::SettingsNetwork);

    // 全量 15 个合法动作双向编解码一致
    const WidgetActionId allValid[] = {
        WidgetActionId::HydrationRecord,
        WidgetActionId::FocusToggle,
        WidgetActionId::WhiteNoiseToggle,
        WidgetActionId::VolumeMuteToggle,
        WidgetActionId::SettingsDisplay,
        WidgetActionId::SettingsSystem,
        WidgetActionId::SettingsNetwork,
        WidgetActionId::SettingsBluetooth,
        WidgetActionId::MediaPrevious,
        WidgetActionId::MediaToggle,
        WidgetActionId::MediaNext,
        WidgetActionId::SettingsClipboard,
        WidgetActionId::SettingsPowerSleep,
        WidgetActionId::OpenTaskManager,
        WidgetActionId::FocusReset,
    };
    for (const auto id : allValid) {
        const std::string tag = makeWidgetActionHitTag(id);
        CHECK(!tag.empty());
        const auto parsed = parseWidgetActionHitTag(tag);
        CHECK(parsed.has_value());
        CHECK(*parsed == id);
        const auto fromInt = widgetActionFromInt(toWidgetActionInt(id));
        CHECK(fromInt.has_value() && *fromInt == id);
    }

    // 严禁静默映射：所有未知、非法、越界、格式损坏的编号与标签必须返回 nullopt
    CHECK(makeWidgetActionHitTag(WidgetActionId::None).empty());
    CHECK(!widgetActionFromInt(0).has_value());
    CHECK(!widgetActionFromInt(7).has_value());   // 旧番茄钟重置错配编号
    CHECK(!widgetActionFromInt(-1).has_value());
    CHECK(!widgetActionFromInt(999).has_value());

    CHECK(!parseWidgetActionHitTag("").has_value());
    CHECK(!parseWidgetActionHitTag("action:").has_value());
    CHECK(!parseWidgetActionHitTag("action:0").has_value());
    CHECK(!parseWidgetActionHitTag("action:7").has_value());
    CHECK(!parseWidgetActionHitTag("action:-3").has_value());
    CHECK(!parseWidgetActionHitTag("action:10 ").has_value());
    CHECK(!parseWidgetActionHitTag("action: 10").has_value());
    CHECK(!parseWidgetActionHitTag("action:10x").has_value());
    CHECK(!parseWidgetActionHitTag("action:999999999999").has_value());
    CHECK(!parseWidgetActionHitTag("ACTION:10").has_value());
    CHECK(!parseWidgetActionHitTag("todo:3").has_value());
}

// ---------------- 2. 指针交互与拖拽阈值状态机边界测试 ----------------
void testPointerFsmDragThresholdAndFullSurfaceWidgets() {
    const auto threshold = DragThreshold::fromSystemMetrics(4, 4);
    const auto quickToggleTarget = PointerTarget::action(WidgetActionId::SettingsNetwork);
    const auto clipboardTarget = PointerTarget::action(WidgetActionId::SettingsClipboard);
    const auto pomodoroTarget = PointerTarget::action(WidgetActionId::FocusToggle);

    // 场景 A：全表面热区组件（quickToggle）轻点 + 微小手抖（< 4px）-> 准确触发动作，不进入拖拽
    {
        DesktopWidgetPointerFsm fsm;
        auto s1 = fsm.onLeftButtonDown(quickToggleTarget, 100, 200, /*locked=*/false);
        CHECK(fsm.phase() == PointerPhase::PressedPendingAction);
        CHECK(s1.shouldStartCapture);
        CHECK(!s1.beganDragging);
        CHECK(s1.needsRepaint);
        CHECK(fsm.activePressedVisual() == quickToggleTarget);

        // 手抖 3px（低于 4px 阈值）
        auto s2 = fsm.onMouseMove(quickToggleTarget, 103, 202, /*leftDown=*/true, /*locked=*/false, threshold);
        CHECK(fsm.phase() == PointerPhase::PressedPendingAction);
        CHECK(!s2.beganDragging);
        CHECK(!s2.needsRepaint); // 同热区微移 0 唤醒！

        auto s3 = fsm.onLeftButtonUp(quickToggleTarget);
        CHECK(fsm.phase() == PointerPhase::Idle);
        CHECK(s3.shouldReleaseCapture);
        CHECK(s3.triggeredTarget.has_value());
        CHECK(*s3.triggeredTarget == quickToggleTarget);
        CHECK(!s3.finishedDragging);
        CHECK(s3.needsRepaint);
    }

    // 场景 B：全表面热区组件（clipboard）按住拖动 >= SM_CXDRAG -> 自动取消待触发动作并转拖拽，松手不误触
    {
        DesktopWidgetPointerFsm fsm;
        fsm.onLeftButtonDown(clipboardTarget, 500, 300, /*locked=*/false);
        auto sMove = fsm.onMouseMove(clipboardTarget, 504, 300, /*leftDown=*/true, /*locked=*/false, threshold);
        CHECK(fsm.phase() == PointerPhase::Dragging);
        CHECK(sMove.beganDragging);
        CHECK(sMove.needsRepaint); // 清空按钮悬停/按压视觉反馈
        CHECK(fsm.activeHoverVisual().isNone());
        CHECK(fsm.activePressedVisual().isNone());
        CHECK(fsm.resolveCursor(true, clipboardTarget) == PointerCursor::Arrow);

        // 拖拽中继续移动不置脏
        auto sDragMove = fsm.onMouseMove(clipboardTarget, 620, 410, /*leftDown=*/true, /*locked=*/false, threshold);
        CHECK(!sDragMove.needsRepaint);

        auto sUp = fsm.onLeftButtonUp(clipboardTarget);
        CHECK(fsm.phase() == PointerPhase::Idle);
        CHECK(sUp.finishedDragging);
        CHECK(sUp.shouldReleaseCapture);
        CHECK(!sUp.triggeredTarget.has_value()); // 严禁误触发动作
    }

    // 场景 C：锁定态全表面小组件（小号 pomodoro）即使大幅拖动也不进入拖拽，松手仍在热区则正常点击
    {
        DesktopWidgetPointerFsm fsm;
        fsm.onLeftButtonDown(pomodoroTarget, 200, 200, /*locked=*/true);
        auto sMove = fsm.onMouseMove(pomodoroTarget, 260, 280, /*leftDown=*/true, /*locked=*/true, threshold);
        CHECK(fsm.phase() == PointerPhase::PressedPendingAction);
        CHECK(!sMove.beganDragging);
        auto sUp = fsm.onLeftButtonUp(pomodoroTarget);
        CHECK(sUp.triggeredTarget.has_value() && *sUp.triggeredTarget == pomodoroTarget);
    }

    // 场景 D：非合法系统拖拽阈值（0 / 负数）安全回退为默认 4px，且极端跨屏坐标不溢出
    {
        const auto safe = DragThreshold::fromSystemMetrics(0, -8);
        CHECK(safe.cx == 4 && safe.cy == 4);
        CHECK(!safe.exceeded(0, 0, 3, -3));
        CHECK(safe.exceeded(0, 0, -4, 0));
        CHECK(safe.exceeded(std::numeric_limits<int>::min() / 2, 0, std::numeric_limits<int>::max() / 2, 0));
    }
}

void testPointerFsmHoverCursorLeaveAndCaptureChanged() {
    const auto threshold = DragThreshold::fromSystemMetrics(4, 4);
    const auto btnA = PointerTarget::action(WidgetActionId::WhiteNoiseToggle);
    const auto btnB = PointerTarget::todo("todo-42");
    const auto disabledPlugin = PointerTarget::pluginButton("plug-disabled", /*isEnabled=*/false);
    const auto enabledPlugin = PointerTarget::pluginButton("plug-ok", /*isEnabled=*/true);

    DesktopWidgetPointerFsm fsm;

    // 1. 空白区移动：首次注册 TrackMouseEvent，绝不置脏，光标为 Arrow
    auto m1 = fsm.onMouseMove(PointerTarget::none(), 10, 10, false, false, threshold);
    CHECK(m1.needsTrackMouseEvent);
    CHECK(!m1.needsRepaint);
    CHECK(m1.cursor == PointerCursor::Arrow);

    auto m2 = fsm.onMouseMove(PointerTarget::none(), 20, 20, false, false, threshold);
    CHECK(!m2.needsTrackMouseEvent);
    CHECK(!m2.needsRepaint);
    CHECK(m2.cursor == PointerCursor::Arrow);

    // 2. 移入热区 A -> 切手型光标并置脏
    auto m3 = fsm.onMouseMove(btnA, 50, 50, false, false, threshold);
    CHECK(m3.needsRepaint);
    CHECK(m3.cursor == PointerCursor::Hand);
    CHECK(fsm.activeHoverVisual() == btnA);
    CHECK(fsm.activeHoverVisual().toHitTag() == "action:10");

    // 3. 同热区内微移 -> 0 置脏（守护 0-CPU 空闲休眠）
    auto m4 = fsm.onMouseMove(btnA, 52, 51, false, false, threshold);
    CHECK(!m4.needsRepaint);
    CHECK(m4.cursor == PointerCursor::Hand);

    // 4. 热区 A 无缝切换至待办热区 B -> 置脏并更新目标
    auto m5 = fsm.onMouseMove(btnB, 80, 50, false, false, threshold);
    CHECK(m5.needsRepaint);
    CHECK(m5.cursor == PointerCursor::Hand);
    CHECK(fsm.activeHoverVisual() == btnB);
    CHECK(fsm.activeHoverVisual().toHitTag() == "todo:todo-42");

    // 5. 按下后移出热区再松手 -> 取消触发（锁定态防止转拖拽）
    auto d1 = fsm.onLeftButtonDown(btnB, 80, 50, /*locked=*/true);
    CHECK(d1.needsRepaint);
    CHECK(fsm.activePressedVisual() == btnB);
    auto mOut = fsm.onMouseMove(PointerTarget::none(), 82, 50, true, /*locked=*/true, threshold);
    CHECK(mOut.needsRepaint);
    CHECK(fsm.activePressedVisual().isNone());
    auto uCancel = fsm.onLeftButtonUp(PointerTarget::none());
    CHECK(!uCancel.triggeredTarget.has_value());
    CHECK(fsm.phase() == PointerPhase::Idle);

    // 6. WM_MOUSELEAVE 强制清空悬停态并重置 trackingMouse
    fsm.onMouseMove(enabledPlugin, 90, 90, false, false, threshold);
    CHECK(fsm.activeHoverVisual() == enabledPlugin);
    auto leave1 = fsm.onMouseLeave();
    CHECK(leave1.needsRepaint);
    CHECK(!fsm.isTrackingMouse());
    CHECK(fsm.activeHoverVisual().isNone());
    auto leave2 = fsm.onMouseLeave();
    CHECK(!leave2.needsRepaint);

    // 7. 禁用插件按钮不触发手型光标、不触发按压态、也不意外拖拽
    auto mDis = fsm.onMouseMove(disabledPlugin, 100, 100, false, false, threshold);
    CHECK(mDis.cursor == PointerCursor::Arrow);
    CHECK(!mDis.needsRepaint);
    auto dDis = fsm.onLeftButtonDown(disabledPlugin, 100, 100, false);
    CHECK(fsm.phase() == PointerPhase::Idle);
    CHECK(!dDis.beganDragging);
    CHECK(!dDis.shouldStartCapture);
    CHECK(!dDis.needsRepaint);

    // 8. WM_CAPTURECHANGED 强制取消拖拽并清理状态
    auto dBlank = fsm.onLeftButtonDown(PointerTarget::none(), 120, 120, false);
    CHECK(dBlank.beganDragging);
    CHECK(fsm.isDragging());
    auto cap = fsm.onCaptureChanged();
    CHECK(cap.canceledDragging);
    CHECK(fsm.phase() == PointerPhase::Idle);
    CHECK(!fsm.isDragging());

    // 9. 灵动岛/任务栏/侧边栏统一 WM_SETCURSOR 决议
    CHECK(resolveHostSurfaceCursor(true, true) == PointerCursor::Hand);
    CHECK(resolveHostSurfaceCursor(true, false) == PointerCursor::Arrow);
    CHECK(resolveHostSurfaceCursor(false, true) == PointerCursor::Arrow);
    CHECK(resolveHostSurfaceCursor(false, false) == PointerCursor::Arrow);
}

// ---------------- 3. 轻量多字体字形回退、UTF-8 容错与 tabularNums 测试 ----------------
void testSkiaTextFallbackAndTabularNums() {
    // 1. 合法 UTF-8 码点解码（ASCII / 中文 / 日文假名 / 韩文 / 数学符号 / Emoji）
    const std::string mixed = "Hi中文あ한→🎵";
    std::vector<char32_t> cps;
    std::size_t pos = 0;
    while (pos < mixed.size()) {
        const auto dec = decodeUtf8At(mixed, pos);
        CHECK(dec.valid);
        CHECK(dec.byteLength > 0);
        cps.push_back(dec.codepoint);
        pos += dec.byteLength;
    }
    CHECK(cps.size() == 8u);
    CHECK(cps[0] == U'H');
    CHECK(cps[1] == U'i');
    CHECK(cps[2] == 0x4E2Du); // 中
    CHECK(cps[3] == 0x6587u); // 文
    CHECK(cps[4] == 0x3042u); // あ
    CHECK(cps[5] == 0xD55Cu); // 한
    CHECK(cps[6] == 0x2192u); // →
    CHECK(cps[7] == 0x1F3B5u); // 🎵

    // 2. 损坏 UTF-8 容错：截断序列、过长编码、孤立代理码点、超范围码点绝不越界
    const std::string broken =
        std::string("A") +
        std::string("\xE4\xB8", 2) +          // 截断 3 字节
        std::string("\xC0\xAF", 2) +          // 过长编码
        std::string("\xED\xA0\x80", 3) +      // U+D800 孤立代理码点
        std::string("\xF4\x90\x80\x80", 4) +  // > U+10FFFF
        std::string("\xF0\x9F\x8E", 3) +      // 截断 4 字节 Emoji
        "Z";
    const std::string sanitized = sanitizeUtf8(broken);
    CHECK(sanitized.front() == 'A');
    CHECK(sanitized.back() == 'Z');
    // 清洗后的字符串必须 100% 为合法 UTF-8
    pos = 0;
    while (pos < sanitized.size()) {
        const auto dec = decodeUtf8At(sanitized, pos);
        CHECK(dec.valid);
        pos += dec.byteLength;
    }

    // 3. 多字体字形回退分段与相邻同槽位 run 合并
    auto mockFontResolver = [](char32_t cp) -> std::uint32_t {
        if (cp < 0x80u) return 0u;                           // 主拉丁字体
        if (cp >= 0x4E00u && cp <= 0x9FFFu) return 1u;       // 随包 NotoSansSC
        if (cp >= 0x1F000u) return 2u;                       // 系统 Segoe UI Emoji
        return 3u;                                           // 日韩/符号系统回退字体
    };
    const auto runs = segmentTextRuns(mixed, mockFontResolver);
    CHECK(runs.size() == 4u);
    CHECK(runs[0].fontSlot == 0u && mixed.substr(runs[0].byteOffset, runs[0].byteLength) == "Hi");
    CHECK(runs[1].fontSlot == 1u && mixed.substr(runs[1].byteOffset, runs[1].byteLength) == "中文");
    CHECK(runs[2].fontSlot == 3u && mixed.substr(runs[2].byteOffset, runs[2].byteLength) == "あ한→");
    CHECK(runs[3].fontSlot == 2u && mixed.substr(runs[3].byteOffset, runs[3].byteLength) == "🎵");

    // 4. serifFaces 缓存键必须严格隔离 preferCjk=true 与 preferCjk=false
    std::unordered_map<FontFaceCacheKey, std::string, FontFaceCacheKeyHash> serifCache;
    const FontFaceCacheKey enSerifKey{400, false, true};
    const FontFaceCacheKey zhSerifKey{400, true, true};
    serifCache[enSerifKey] = "Georgia";
    serifCache[zhSerifKey] = "NSimSun";
    CHECK(serifCache.size() == 2u);
    CHECK(serifCache[enSerifKey] == "Georgia");
    CHECK(serifCache[zhSerifKey] == "NSimSun");

    // 5. tabularNums 等宽数字宽度一致性（0-9 跳变零水平抖动）
    const std::array<float, 10> propDigits{10.f, 6.f, 9.5f, 9.5f, 10.f, 9.5f, 10.f, 8.5f, 10.5f, 10.f};
    const TabularMetrics tab = computeTabularMetrics(propDigits);
    CHECK(std::fabs(tab.digitSlotWidth - 10.5f) < 1e-5f);
    CHECK(std::fabs(tabularDigitOffsetX(tab, 1) - 2.25f) < 1e-5f);
    CHECK(std::fabs(tabularDigitOffsetX(tab, 8) - 0.0f) < 1e-5f);

    auto measureCp = [&](char32_t cp, std::string_view) -> float {
        if (isAsciiDigit(cp)) return propDigits[static_cast<std::size_t>(cp - U'0')];
        if (cp == U':') return 4.f;
        return cp < 0x80u ? 8.f : 16.f;
    };
    const float w1111Tab = measureUtf8Width("11:11:11", true, tab, measureCp);
    const float w8888Tab = measureUtf8Width("88:88:88", true, tab, measureCp);
    const float w1234Tab = measureUtf8Width("12:34:56", true, tab, measureCp);
    CHECK(std::fabs(w1111Tab - w8888Tab) < 1e-5f);
    CHECK(std::fabs(w1234Tab - w8888Tab) < 1e-5f);

    const float w1111Prop = measureUtf8Width("11:11:11", false, tab, measureCp);
    const float w8888Prop = measureUtf8Width("88:88:88", false, tab, measureCp);
    CHECK(w1111Prop < w8888Prop - 10.f);

    // 6. 精确 UTF-8 码点边界省略号截断与多行换行（绝不截断多字节 Emoji/汉字）
    auto measureText = [&](std::string_view sv) -> float {
        return measureUtf8Width(sv, false, tab, measureCp);
    };
    const std::string ell = ellipsizeUtf8("你好🎵世界", 48.f, measureText);
    CHECK(ell.size() >= kEllipsisUtf8.size());
    CHECK(ell.ends_with(kEllipsisUtf8));
    // 验证截断结果不含半截 UTF-8 字节
    pos = 0;
    while (pos < ell.size()) {
        const auto dec = decodeUtf8At(ell, pos);
        CHECK(dec.valid);
        pos += dec.byteLength;
    }

    const auto wrapped = wrapUtf8Lines("第一行\n第二行非常长需要被截断🎵🚀", 64.f, 2, measureText);
    CHECK(wrapped.size() == 2u);
    CHECK(wrapped[0] == "第一行");
    CHECK(wrapped[1].ends_with(kEllipsisUtf8));
}

// ---------------- 4. glassClock showSeconds 配置感知时间粒度调度测试 ----------------
void testGlassClockSecondsScheduler() {
    // 兼容旧两参数调用：默认 showSeconds=false -> Minute
    CHECK(classifyWidgetTimeGranularity(L"glassClock", L"wide") == TimeGranularity::Minute);
    CHECK(classifyWidgetTimeGranularity(L"glassClock", L"wide", WidgetTimeOptions{false}) == TimeGranularity::Minute);
    // 开启 showSeconds=true -> Second
    CHECK(classifyWidgetTimeGranularity(L"glassClock", L"wide", WidgetTimeOptions{true}) == TimeGranularity::Second);
    CHECK(classifyWidgetTimeGranularity(L"glassClock", L"small", WidgetTimeOptions{true}) == TimeGranularity::Second);

    // 确认开启 showSeconds 后时间桶每秒真实递增（不再冻结 60 秒），且跨分/跨午夜正常递增
    const LocalClockTime t1{2026, 12, 28, 23, 59, 58, 200, 0};
    const LocalClockTime t2{2026, 12, 28, 23, 59, 59, 200, 0};
    const LocalClockTime t3{2026, 12, 29, 0, 0, 0, 10, 0};

    const auto gSec = classifyWidgetTimeGranularity(L"glassClock", L"wide", WidgetTimeOptions{true});
    const auto gMin = classifyWidgetTimeGranularity(L"glassClock", L"wide", WidgetTimeOptions{false});

    CHECK(computeTimeBucket(gSec, t1) != computeTimeBucket(gSec, t2));
    CHECK(computeTimeBucket(gSec, t2) != computeTimeBucket(gSec, t3));
    // 关闭 showSeconds 时同分钟内时间桶保持稳定，跨分才推进
    CHECK(computeTimeBucket(gMin, t1) == computeTimeBucket(gMin, t2));
    CHECK(computeTimeBucket(gMin, t2) != computeTimeBucket(gMin, t3));

    // 调度超时：showSeconds=true 对齐整秒（800ms），showSeconds=false 对齐整分（1800ms）
    const WidgetScheduleEntry secEntry{gSec, false, false, 0};
    const WidgetScheduleEntry minEntry{gMin, false, false, 0};
    CHECK(computeDesktopWaitTimeoutMs(std::span(&secEntry, 1), t1) == 800u);
    CHECK(computeDesktopWaitTimeoutMs(std::span(&minEntry, 1), t1) == 1800u);
}

} // namespace

int main() {
    testWidgetActionContract();
    testPointerFsmDragThresholdAndFullSurfaceWidgets();
    testPointerFsmHoverCursorLeaveAndCaptureChanged();
    testSkiaTextFallbackAndTabularNums();
    testGlassClockSecondsScheduler();

    std::printf("[ui_batch8_widget_actions_fallback_cursor_test] 通过: %d, 失败: %d\n", g_passed, g_failed);
    return g_failed == 0 ? EXIT_SUCCESS : EXIT_FAILURE;
}
