#include "host_input_policy.h"

#include <cstdlib>
#include <iostream>

namespace {

void expect(bool cond, const char* msg) {
    if (!cond) {
        std::cerr << "[FAIL] " << msg << "\n";
        std::exit(1);
    }
}

void testLocationHookScopingAndShellSkips() {
    island::LocationHookInputs base{};
    base.hideFullscreen = true;
    base.avoidMaximized = false;
    base.sessionLocked = false;
    base.selfPid = 1000;
    base.foregroundPid = 2000;
    base.foregroundTid = 2001;
    base.foregroundClassName = L"Chrome_WidgetWin_1";

    // Normal foreground app binds strictly to (fgPid, fgTid), never (0, 0).
    const auto bound = island::computeLocationHookTarget(base);
    expect(bound.shouldHook, "foreground app should bind location hook when hideFullscreen is enabled");
    expect(bound.pid == 2000 && bound.tid == 2001, "location hook must target foreground (pid, tid)");

    // avoidMaximized alone also enables hook scoping.
    auto avoidOnly = base;
    avoidOnly.hideFullscreen = false;
    avoidOnly.avoidMaximized = true;
    expect(island::computeLocationHookTarget(avoidOnly) == bound, "avoidMaximized alone should enable location hook");

    // Neither hideFullscreen nor avoidMaximized -> unhook.
    auto disabled = base;
    disabled.hideFullscreen = false;
    disabled.avoidMaximized = false;
    expect(!island::computeLocationHookTarget(disabled).shouldHook,
           "location hook must unhook when neither hideFullscreen nor avoidMaximized is active");

    // Session locked -> unhook.
    auto locked = base;
    locked.sessionLocked = true;
    expect(!island::computeLocationHookTarget(locked).shouldHook, "location hook must unhook when session is locked");

    // Self PID -> skip.
    auto selfFg = base;
    selfFg.foregroundPid = base.selfPid;
    expect(!island::computeLocationHookTarget(selfFg).shouldHook, "location hook must skip DotIsle own PID");

    // Zero PID or TID -> skip (never bind global 0, 0).
    auto zeroPid = base;
    zeroPid.foregroundPid = 0;
    expect(!island::computeLocationHookTarget(zeroPid).shouldHook, "location hook must never bind pid=0");

    auto zeroTid = base;
    zeroTid.foregroundTid = 0;
    expect(!island::computeLocationHookTarget(zeroTid).shouldHook, "location hook must never bind tid=0");

    // Shell desktop & taskbar classes -> skip.
    for (std::wstring_view shellCls :
         {std::wstring_view(L"Progman"), std::wstring_view(L"WorkerW"), std::wstring_view(L"Shell_TrayWnd"),
          std::wstring_view(L"Shell_SecondaryTrayWnd")}) {
        expect(island::isShellDesktopClass(shellCls), "shell class must be recognized");
        auto shellIn = base;
        shellIn.foregroundClassName = shellCls;
        expect(!island::computeLocationHookTarget(shellIn).shouldHook, "location hook must skip shell desktop windows");
    }
    expect(!island::isShellDesktopClass(L"Chrome_WidgetWin_1"), "regular app class must not be classified as shell");
}

void testRawKeyboardSubscriptionGating() {
    island::RawKeyboardPolicyInputs active{};
    active.isTestPipe = false;
    active.activityEnabled = true;
    active.osdEnabled = true;
    active.manualHidden = false;
    active.sessionLocked = false;
    active.fullscreen = false;

    expect(island::shouldSubscribeRawKeyboard(active), "active OSD state should register RIDEV_INPUTSINK");

    // Every single guard becoming false/blocking must unregister RIDEV_INPUTSINK.
    {
        auto in = active;
        in.isTestPipe = true;
        expect(!island::shouldSubscribeRawKeyboard(in), "test pipe must not register raw keyboard");
    }
    {
        auto in = active;
        in.activityEnabled = false;
        expect(!island::shouldSubscribeRawKeyboard(in), "disabled activity must unregister raw keyboard");
    }
    {
        auto in = active;
        in.osdEnabled = false;
        expect(!island::shouldSubscribeRawKeyboard(in), "disabled OSD must unregister raw keyboard");
    }
    {
        auto in = active;
        in.manualHidden = true;
        expect(!island::shouldSubscribeRawKeyboard(in), "manual hidden must unregister raw keyboard");
    }
    {
        auto in = active;
        in.sessionLocked = true;
        expect(!island::shouldSubscribeRawKeyboard(in), "locked session must unregister raw keyboard");
    }
    {
        auto in = active;
        in.fullscreen = true;
        expect(!island::shouldSubscribeRawKeyboard(in), "fullscreen must unregister raw keyboard");
    }
}

void testShellProbeOnActivityChange() {
    // Compile-time constexpr verification for key transitions.
    static_assert(island::shouldRequestShellProbeOnActivityChange(false, false, true, false));
    static_assert(island::shouldRequestShellProbeOnActivityChange(true, false, false, false));
    static_assert(!island::shouldRequestShellProbeOnActivityChange(false, false, false, false));
    static_assert(!island::shouldRequestShellProbeOnActivityChange(true, false, true, false));
    static_assert(island::shouldRequestShellProbeOnActivityChange(false, false, false, true));
    static_assert(island::shouldRequestShellProbeOnActivityChange(false, true, false, false));
    static_assert(!island::shouldRequestShellProbeOnActivityChange(true, true, true, true));

    // Explicit hideFullscreen transitions (with avoidMaximized = false).
    expect(island::shouldRequestShellProbeOnActivityChange(false, false, true, false),
           "hideFullscreen false -> true must request shell probe");
    expect(island::shouldRequestShellProbeOnActivityChange(true, false, false, false),
           "hideFullscreen true -> false must request shell probe");
    expect(!island::shouldRequestShellProbeOnActivityChange(false, false, false, false),
           "hideFullscreen false -> false (unchanged) must not request shell probe");
    expect(!island::shouldRequestShellProbeOnActivityChange(true, false, true, false),
           "hideFullscreen true -> true (unchanged) must not request shell probe");

    // Explicit avoidMaximized transitions (with hideFullscreen = false).
    expect(island::shouldRequestShellProbeOnActivityChange(false, false, false, true),
           "avoidMaximized false -> true must request shell probe");
    expect(island::shouldRequestShellProbeOnActivityChange(false, true, false, false),
           "avoidMaximized true -> false must request shell probe");
    expect(!island::shouldRequestShellProbeOnActivityChange(false, true, false, true),
           "avoidMaximized true -> true (unchanged) must not request shell probe");

    // Combined transitions across hideFullscreen and avoidMaximized.
    expect(island::shouldRequestShellProbeOnActivityChange(false, false, true, true),
           "both flags false -> true must request shell probe");
    expect(island::shouldRequestShellProbeOnActivityChange(true, true, false, false),
           "both flags true -> false must request shell probe");
    expect(island::shouldRequestShellProbeOnActivityChange(true, false, false, true),
           "swapping hideFullscreen and avoidMaximized must request shell probe");
    expect(island::shouldRequestShellProbeOnActivityChange(false, true, true, false),
           "swapping avoidMaximized and hideFullscreen must request shell probe");
    expect(island::shouldRequestShellProbeOnActivityChange(false, true, true, true),
           "hideFullscreen false -> true while avoidMaximized stays true must request shell probe");
    expect(island::shouldRequestShellProbeOnActivityChange(true, true, false, true),
           "hideFullscreen true -> false while avoidMaximized stays true must request shell probe");
    expect(island::shouldRequestShellProbeOnActivityChange(true, false, true, true),
           "avoidMaximized false -> true while hideFullscreen stays true must request shell probe");
    expect(island::shouldRequestShellProbeOnActivityChange(true, true, true, false),
           "avoidMaximized true -> false while hideFullscreen stays true must request shell probe");
    expect(!island::shouldRequestShellProbeOnActivityChange(true, true, true, true),
           "both flags true -> true (unchanged) must not request shell probe");

    // Exhaustive verification of all 16 boolean state transitions.
    for (bool oldHide : {false, true}) {
        for (bool oldAvoid : {false, true}) {
            for (bool newHide : {false, true}) {
                for (bool newAvoid : {false, true}) {
                    const bool expected = (oldHide != newHide) || (oldAvoid != newAvoid);
                    expect(island::shouldRequestShellProbeOnActivityChange(oldHide, oldAvoid, newHide, newAvoid) ==
                               expected,
                           "exhaustive transition mismatch in shouldRequestShellProbeOnActivityChange");
                }
            }
        }
    }
}

} // namespace

int main() {
    testLocationHookScopingAndShellSkips();
    testRawKeyboardSubscriptionGating();
    testShellProbeOnActivityChange();
    std::cout << "[PASS] host_input_policy_test\n";
    return 0;
}
