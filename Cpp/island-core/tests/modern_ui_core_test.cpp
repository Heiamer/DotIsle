#include "modern_ui_core.h"

#include <cmath>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <sstream>
#include <string>
#include <vector>

namespace {

int g_failures = 0;

void expect(bool cond, const char* msg) {
    if (!cond) {
        std::cerr << "[FAIL] " << msg << "\n";
        ++g_failures;
    }
}

void testPopupMenuLayoutAndHitTest() {
    using namespace island::modern_ui;
    std::vector<MenuItemSpec> items = {
        MenuItemSpec::item(1, L"展开灵动岛"),
        MenuItemSpec::item(2, L"显示 / 隐藏灵动岛"),
        MenuItemSpec::divider(),
        MenuItemSpec::item(7, L"开机启动", true),
        MenuItemSpec::item(9, L"禁用项", false, false),
        MenuItemSpec::item(4, L"退出", false, true, true),
    };
    std::vector<float> widths = {70.f, 120.f, 0.f, 60.f, 50.f, 30.f};

    const auto layout = computeMenuLayout(items, widths);
    expect(layout.items.size() == items.size(), "menu item count matches");
    expect(!layout.scrollable, "short tray menu should not scroll");
    expect(layout.maxScrollY == 0.f, "short menu maxScrollY is 0");
    expect(layout.width >= 176.f && layout.width <= 340.f, "menu width within bounds");

    // 命中第一项
    const auto& r0 = layout.items[0].rect;
    expect(hitTestMenuItem(layout, 0.f, (r0.left + r0.right) * 0.5f, (r0.top + r0.bottom) * 0.5f) == 0,
           "hit test first menu item");
    // 分割线不可命中
    const auto& rSep = layout.items[2].rect;
    expect(hitTestMenuItem(layout, 0.f, (rSep.left + rSep.right) * 0.5f, (rSep.top + rSep.bottom) * 0.5f) == -1,
           "separator must not be hittable");
    // 禁用项不可命中
    const auto& rDisabled = layout.items[4].rect;
    expect(hitTestMenuItem(layout, 0.f, (rDisabled.left + rDisabled.right) * 0.5f,
                           (rDisabled.top + rDisabled.bottom) * 0.5f) == -1,
           "disabled item must not be hittable");
    // 越界不可命中
    expect(hitTestMenuItem(layout, 0.f, -5.f, 10.f) == -1, "negative X outside menu");
    expect(hitTestMenuItem(layout, 0.f, 10.f, layout.height + 5.f) == -1, "overflow Y outside menu");

    // 键盘导航跳过分割线与禁用项并循环
    expect(navigateMenuSelection(items, -1, 1) == 0, "down from none selects first");
    expect(navigateMenuSelection(items, 1, 1) == 3, "down skips separator");
    expect(navigateMenuSelection(items, 3, 1) == 5, "down skips disabled item");
    expect(navigateMenuSelection(items, 5, 1) == 0, "down wraps to first");
    expect(navigateMenuSelection(items, 0, -1) == 5, "up wraps to last");
    expect(navigateMenuSelection(items, 5, -1) == 3, "up skips disabled item");
}

void testScrollableLongMenu() {
    using namespace island::modern_ui;
    std::vector<MenuItemSpec> items;
    std::vector<float> widths;
    for (uint32_t i = 1; i <= 30; ++i) {
        items.push_back(MenuItemSpec::item(i, L"小组件菜单项 " + std::to_wstring(i)));
        widths.push_back(110.f);
    }
    const auto layout = computeMenuLayout(items, widths, MenuMetrics{}, 240.f);
    expect(layout.scrollable, "30-item widget menu should scroll when viewport is 240");
    expect(layout.height == 240.f, "scrollable menu height capped to viewport");
    expect(layout.maxScrollY > 0.f, "scrollable menu has positive maxScrollY");

    // 滚动到底部后可命中最后一项
    const int lastIdx = hitTestMenuItem(layout, layout.maxScrollY, 50.f, layout.height - 16.f);
    expect(lastIdx == 29, "hit test last item after scrolling to bottom");
    expect(clampScrollOffset(-20.f, layout.maxScrollY) == 0.f, "clamp negative scroll to 0");
    expect(clampScrollOffset(99999.f, layout.maxScrollY) == layout.maxScrollY, "clamp excessive scroll to max");
}

void testMultiMonitorWorkAreaClamping() {
    using namespace island::modern_ui;
    // 主屏右下角触发：应向左上方翻折
    const auto flipped = clampPopupToWorkArea(1900, 1020, 220, 300, 0, 0, 1920, 1040);
    expect(flipped.x == 1680 && flipped.y == 720, "bottom-right corner flips left and up");

    // 左侧副屏（负 X 坐标）正常钳制
    const auto leftMon = clampPopupToWorkArea(-1850, 100, 240, 200, -1920, 0, 0, 1040);
    expect(leftMon.x >= -1920 && leftMon.x + 240 <= 0, "negative-X secondary monitor clamping");

    // 弹出高度大于屏幕高度时钳制至工作区顶边
    const auto tall = clampPopupToWorkArea(500, 900, 200, 1200, 0, 0, 1920, 1040);
    expect(tall.y == 0, "oversized popup clamps to workTop");
}

void testInputPopupLayoutAndStateMachine() {
    using namespace island::modern_ui;
    const auto layout = computeInputPopupLayout(440.f, 204.f);
    expect(hitTestInputPopup(layout,
                             (layout.closeRect.left + layout.closeRect.right) * 0.5f,
                             (layout.closeRect.top + layout.closeRect.bottom) * 0.5f) == InputPopupHit::Close,
           "hit test close button");
    expect(hitTestInputPopup(layout,
                             (layout.cancelRect.left + layout.cancelRect.right) * 0.5f,
                             (layout.cancelRect.top + layout.cancelRect.bottom) * 0.5f) == InputPopupHit::Cancel,
           "hit test cancel button");
    expect(hitTestInputPopup(layout,
                             (layout.primaryRect.left + layout.primaryRect.right) * 0.5f,
                             (layout.primaryRect.top + layout.primaryRect.bottom) * 0.5f) == InputPopupHit::Primary,
           "hit test primary button");
    expect(hitTestInputPopup(layout,
                             (layout.inputOuterRect.left + layout.inputOuterRect.right) * 0.5f,
                             (layout.inputOuterRect.top + layout.inputOuterRect.bottom) * 0.5f) == InputPopupHit::Input,
           "hit test input box");
    expect(hitTestInputPopup(layout, 40.f, 20.f) == InputPopupHit::HeaderDrag, "hit test header drag area");

    // 一句话提醒两步提交状态机
    QuickReminderState st;
    expect(st.canSubmit(), "initial state can submit");
    expect(st.commandName() == L"quickParse", "initial command is quickParse");
    expect(st.primaryButtonLabel() == L"解析时间", "initial button label is parse");

    const unsigned r1 = st.beginSubmit();
    expect(!st.canSubmit(), "busy during submit");
    // 过期回复应被忽略
    expect(!st.onReply(r1 + 99, true, L"", L""), "stale request reply ignored");
    expect(st.busy, "still busy after stale reply");

    // 解析成功返回 token
    expect(!st.onReply(r1, false, L"tok-123", L"明天 08:00 · 出门"), "parse reply keeps dialog open");
    expect(!st.busy && st.commandName() == L"quickSave", "command switches to quickSave");
    expect(st.primaryButtonLabel() == L"确认创建", "button switches to confirm");

    // 编辑输入会清空旧 token
    st.onTextChanged();
    expect(st.token.empty() && st.commandName() == L"quickParse", "text edit invalidates stale token");

    // 重新解析并最终确认保存
    const unsigned r2 = st.beginSubmit();
    expect(!st.onReply(r2, false, L"tok-456", L"20分钟后 · 喝水"), "second parse succeeds");
    const unsigned r3 = st.beginSubmit();
    expect(st.onReply(r3, true, L"", L""), "save reply returns true to close");
}

void testLauncherTaskDialogSpecsAndManifest() {
    using namespace island::modern_ui;
    const auto zh = buildLauncherErrorSpec(LauncherErrorKind::LoadCoreDllFailed, L"code=126", L"zh-CN");
    expect(zh.errorIcon && zh.windowTitle.find(L"点屿") != std::wstring::npos, "zh-CN launcher title");
    expect(zh.mainInstruction.find(L"dotisle_core.dll") != std::wstring::npos, "zh-CN missing core instruction");
    expect(zh.content.find(L"code=126") != std::wstring::npos, "detail appended to content");

    const auto en = buildLauncherErrorSpec(LauncherErrorKind::CoreAbiMismatch, {}, L"en-US");
    expect(en.windowTitle == L"DotIsle", "en-US launcher title");
    expect(en.mainInstruction.find(L"Incompatible") != std::wstring::npos, "en-US ABI mismatch instruction");

#ifdef DOTISLE_SOURCE_DIR
    const std::filesystem::path srcDir = std::filesystem::path(DOTISLE_SOURCE_DIR) / "src";
    {
        std::ifstream in(srcDir / "LyricIsland.manifest");
        expect(in.good(), "LyricIsland.manifest exists");
        std::ostringstream ss;
        ss << in.rdbuf();
        expect(validateComctlV6ManifestXml(ss.str()), "LyricIsland.manifest declares comctl32 v6 and PerMonitorV2");
    }
    {
        std::ifstream in(srcDir / "consent.rc.in");
        expect(in.good(), "consent.rc.in exists");
        std::ostringstream ss;
        ss << in.rdbuf();
        expect(ss.str().find("DIALOGEX") == std::string::npos, "consent.rc.in has no legacy DIALOGEX");
    }
    expect(!std::filesystem::exists(srcDir / "widget.rc"), "legacy widget.rc has been removed");
#endif
}

} // namespace

int main() {
    testPopupMenuLayoutAndHitTest();
    testScrollableLongMenu();
    testMultiMonitorWorkAreaClamping();
    testInputPopupLayoutAndStateMachine();
    testLauncherTaskDialogSpecsAndManifest();

    if (g_failures > 0) {
        std::cerr << "modern_ui_core_test failed with " << g_failures << " failure(s)\n";
        return 1;
    }
    std::cout << "modern_ui_core_test: ALL PASSED\n";
    return 0;
}
