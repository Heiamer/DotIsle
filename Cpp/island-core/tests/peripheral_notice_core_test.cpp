#include "peripheral_notice_core.h"

#include <cstdio>

namespace island::persistent {
Config Config::defaults() { return {}; }
}  // namespace island::persistent

namespace pn = island::peripheral_notice;

namespace {

int gChecks = 0;
int gFailures = 0;

void checkImpl(bool cond, const char* expr, int line) {
    ++gChecks;
    if (!cond) {
        ++gFailures;
        std::fprintf(stderr, "[FAIL] peripheral_notice_core_test.cpp:%d: %s\n", line, expr);
    }
}

#define CHECK(expr) checkImpl(static_cast<bool>(expr), #expr, __LINE__)

void testPlainVsInteractiveUsbCapsule() {
    island::Activity plainBt{};
    plainBt.card = island::Card::notice;
    plainBt.device = island::DeviceKind::headphones;
    plainBt.id = L"bt:headset";
    plainBt.title = L"AirPods 已连接";
    CHECK(!pn::hasInteractiveDeviceNoticeButtons(plainBt));
    const auto plainSize = pn::computeDeviceNoticeCapsuleSize(false);
    CHECK(plainSize.width == 276.f && plainSize.height == 48.f);

    island::Activity usb{};
    usb.card = island::Card::notice;
    usb.device = island::DeviceKind::usb;
    usb.id = L"usb:E";
    usb.title = L"可移动磁盘 (E:)";
    usb.detail = L"已接入";
    usb.buttons = {
        {L"open:E", L"打开", true},
        {L"eject:E", L"弹出", true},
    };
    CHECK(pn::hasInteractiveDeviceNoticeButtons(usb));
    CHECK(pn::interactiveDeviceNoticeButtonCount(usb) == 2u);

    const auto usbSize = pn::computeDeviceNoticeCapsuleSize(true);
    CHECK(usbSize.width == 388.f && usbSize.height == 56.f);

    const auto openBox = pn::computeDeviceNoticeButtonBox(usbSize.width, usbSize.height, 0, 2);
    const auto ejectBox = pn::computeDeviceNoticeButtonBox(usbSize.width, usbSize.height, 1, 2);
    CHECK(openBox.width > 0.f && ejectBox.width > 0.f);
    CHECK(openBox.left + openBox.width < ejectBox.left);
    CHECK(ejectBox.left + ejectBox.width <= usbSize.width);

    CHECK(pn::hitTestDeviceNoticeButton(usb, usbSize.width, usbSize.height,
                                        openBox.left + openBox.width * 0.5f,
                                        openBox.top + openBox.height * 0.5f) == island::Control::extensionFirst);
    CHECK(pn::hitTestDeviceNoticeButton(usb, usbSize.width, usbSize.height,
                                        ejectBox.left + ejectBox.width * 0.5f,
                                        ejectBox.top + ejectBox.height * 0.5f) == island::Control::extensionSecond);
    // 非按钮文本区命中返回 Control::none（由外层保持 surface -> dismissNotice 语义）
    CHECK(pn::hitTestDeviceNoticeButton(usb, usbSize.width, usbSize.height, 80.f, 28.f) == island::Control::none);

    // 验证 pluginActionKey 正确拼接 usb:<id>/<buttonId>
    CHECK(island::pluginActionKey(usb, island::Control::extensionFirst) == L"usb:E/open:E");
    CHECK(island::pluginActionKey(usb, island::Control::extensionSecond) == L"usb:E/eject:E");

    // 禁用按钮不得命中
    usb.buttons[1].enabled = false;
    CHECK(pn::hitTestDeviceNoticeButton(usb, usbSize.width, usbSize.height,
                                        ejectBox.left + ejectBox.width * 0.5f,
                                        ejectBox.top + ejectBox.height * 0.5f) == island::Control::none);
    CHECK(island::pluginActionKey(usb, island::Control::extensionSecond).empty());
}

} // namespace

int main() {
    testPlainVsInteractiveUsbCapsule();
    if (gFailures != 0) {
        std::fprintf(stderr, "peripheral_notice_core_test: %d/%d checks FAILED\n", gFailures, gChecks);
        return 1;
    }
    std::printf("peripheral_notice_core_test: all %d checks passed\n", gChecks);
    return 0;
}
