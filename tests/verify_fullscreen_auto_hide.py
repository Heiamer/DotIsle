"""Verify fullscreen auto-hide against a real, temporary Win32 window.

Run in an interactive desktop session: the fixture briefly takes foreground focus.
Never moves or constrains the mouse and never closes another application's window.
"""
import argparse
import ctypes as c
import hashlib
import json
import time
import uuid
from ctypes import wintypes as w
from pathlib import Path

from verify_pomodoro import Runtime
from verify_unified_center import WindowCallback, center_children, kernel, user


class MonitorInfo(c.Structure):
    _fields_ = [('size', w.DWORD), ('monitor', w.RECT), ('work', w.RECT), ('flags', w.DWORD)]


kernel.GetCurrentThreadId.argtypes = []
kernel.GetCurrentThreadId.restype = w.DWORD
user.MonitorFromPoint.argtypes = [w.POINT, w.DWORD]
user.MonitorFromPoint.restype = w.HANDLE
user.GetMonitorInfoW.argtypes = [w.HANDLE, c.POINTER(MonitorInfo)]
user.GetMonitorInfoW.restype = w.BOOL
user.CreateWindowExW.argtypes = [w.DWORD, w.LPCWSTR, w.LPCWSTR, w.DWORD, c.c_int, c.c_int,
                                 c.c_int, c.c_int, w.HWND, w.HMENU, w.HINSTANCE, c.c_void_p]
user.CreateWindowExW.restype = w.HWND
user.GetWindowThreadProcessId.restype = w.DWORD
user.IsWindow.argtypes = [w.HWND]
user.IsWindow.restype = w.BOOL
user.IsIconic.argtypes = [w.HWND]
user.IsIconic.restype = w.BOOL
user.GetForegroundWindow.restype = w.HWND
user.SetForegroundWindow.argtypes = [w.HWND]
user.SetForegroundWindow.restype = w.BOOL
user.BringWindowToTop.argtypes = [w.HWND]
user.BringWindowToTop.restype = w.BOOL
user.AllowSetForegroundWindow.argtypes = [w.DWORD]
user.AllowSetForegroundWindow.restype = w.BOOL
user.AttachThreadInput.argtypes = [w.DWORD, w.DWORD, w.BOOL]
user.AttachThreadInput.restype = w.BOOL
user.FindWindowW.argtypes = [w.LPCWSTR, w.LPCWSTR]
user.FindWindowW.restype = w.HWND
user.ShowWindow.argtypes = [w.HWND, c.c_int]
user.ShowWindow.restype = w.BOOL
user.DestroyWindow.argtypes = [w.HWND]
user.PostMessageW.argtypes = [w.HWND, w.UINT, w.WPARAM, w.LPARAM]
user.PostMessageW.restype = w.BOOL
user.SetWindowPos.argtypes = [w.HWND, w.HWND, c.c_int, c.c_int, c.c_int, c.c_int, w.UINT]
user.PeekMessageW.argtypes = [c.POINTER(w.MSG), w.HWND, w.UINT, w.UINT, w.UINT]
user.DispatchMessageW.argtypes = [c.POINTER(w.MSG)]

KEY = 'HideIslandWhenFullscreen'
ISLAND_WINDOW_CLASSES = {'DotIsle.Core.Poc'}
ASFW_ANY = 0xFFFFFFFF


def island_window_visibility_matches(flags, visible, suppressed):
    if not flags:
        return False
    if suppressed:
        return not any(flags.values())
    if visible:
        return all(flags.values())
    return not any(flags.values())


def island_windows(pid):
    handles = {}

    @WindowCallback
    def visit(hwnd, _):
        process = w.DWORD()
        user.GetWindowThreadProcessId(hwnd, c.byref(process))
        if process.value == pid:
            name = c.create_unicode_buffer(128)
            user.GetClassNameW(hwnd, name, len(name))
            if name.value in ISLAND_WINDOW_CLASSES:
                handles[f'{name.value}#{int(hwnd):#x}'] = hwnd
        return True

    user.EnumWindows(visit, 0)
    return handles


def find_center_window(pid):
    matches = []

    @WindowCallback
    def collect(hwnd, _):
        owner = w.DWORD()
        user.GetWindowThreadProcessId(hwnd, c.byref(owner))
        if owner.value == pid and user.IsWindowVisible(hwnd):
            title = c.create_unicode_buffer(256)
            cls = c.create_unicode_buffer(256)
            user.GetWindowTextW(hwnd, title, len(title))
            user.GetClassNameW(hwnd, cls, len(cls))
            if title.value.startswith('点屿 · 控制中心') and cls.value and cls.value != '#32770':
                matches.append(hwnd)
        return True

    user.EnumWindows(collect, 0)
    return matches[0] if matches else 0


def find_own_focus_window(pid):
    visible_matches = []
    fallback_matches = []

    @WindowCallback
    def collect(hwnd, _):
        owner = w.DWORD()
        user.GetWindowThreadProcessId(hwnd, c.byref(owner))
        if owner.value == pid and user.IsWindow(hwnd):
            cls = c.create_unicode_buffer(128)
            user.GetClassNameW(hwnd, cls, len(cls))
            if cls.value and cls.value != '#32770':
                if user.IsWindowVisible(hwnd) and not user.IsIconic(hwnd):
                    visible_matches.append(hwnd)
                elif cls.value in ISLAND_WINDOW_CLASSES:
                    fallback_matches.append(hwnd)
        return True

    user.EnumWindows(collect, 0)
    if visible_matches:
        return visible_matches[0], False
    if fallback_matches:
        return fallback_matches[0], True
    raise AssertionError(f'No focusable DotIsle own window found for pid={pid}')


def pump():
    message = w.MSG()
    while user.PeekMessageW(c.byref(message), None, 0, 0, 1):
        user.DispatchMessageW(c.byref(message))


def write_isolated_data(runtime, data_dir):
    data_dir.mkdir(parents=True, exist_ok=True)
    manifest = runtime / 'Assets' / 'RuntimeFiles.json'
    version = json.loads(manifest.read_text(encoding='utf-8'))['version'] if manifest.is_file() else '5.6.3'
    disclaimer = Path(__file__).resolve().parents[1] / 'Go' / 'settings-center' / 'consent' / 'disclaimer.zh-CN.txt'
    text = disclaimer.read_text(encoding='utf-8')
    (data_dir / 'consent.json').write_text(
        json.dumps({
            'appVersion': version,
            'revision': '2026-11-17.1',
            'sha256': hashlib.sha256(text.encode('utf-8')).hexdigest(),
            'accepted': True,
            'acceptedAtUnix': int(time.time()),
        }),
        encoding='utf-8',
    )
    (data_dir / 'center-release-notes.json').write_text(json.dumps({'version': version}), encoding='utf-8')
    (data_dir / 'settings.json').write_text(
        json.dumps({
            'AutoStart': False,
            'AutoCheckUpdatesEnabled': False,
            'DeviceRemindersEnabled': False,
            'SystemStateHintsEnabled': False,
            'NotificationsEnabled': False,
            'TodoSoundEnabled': False,
            'NotificationSoundEnabled': False,
            'DeviceSoundEnabled': False,
            'OnlineSongInfo': False,
            'IslandKeepVisibleEnabled': True,
            'HiddenDisplay': 'None',
            'Animation': False,
            'StartupSignatureEnabled': False,
            'StartupGreetingEnabled': False,
            'WeatherAlertsEnabled': False,
            'GestureTutorialSeen': True,
            'GesturePracticeSeen': True,
        }),
        encoding='utf-8',
    )


def verify(runtime, report):
    app = Runtime(runtime, report.parent / ('fullscreen-' + uuid.uuid4().hex))
    app.pipe = r'\\.\pipe\LyricIsland.Settings.test.cpp.fullscreen.' + uuid.uuid4().hex
    launch_env = {
        'DOTISLE_POC_MEDIA': '0',
        'DOTISLE_TEST_STORE': '1',
        'LYRICISLAND_NATIVE_DATA': str(app.data),
    }
    info = MonitorInfo(size=c.sizeof(MonitorInfo))
    assert user.GetMonitorInfoW(user.MonitorFromPoint(w.POINT(0, 0), 1), c.byref(info))
    rect = info.monitor
    fixture = user.CreateWindowExW(0, 'STATIC', 'DotIsle fullscreen verification', 0x80000000,
                                   rect.left, rect.top, 520, 360, None, None, None, None)
    if not fixture:
        raise c.WinError(c.get_last_error())
    normal_window = user.CreateWindowExW(0, 'STATIC', 'DotIsle normal window verification', 0x80000000,
                                         rect.left + 80, rect.top + 80, 480, 320, None, None, None, None)
    if not normal_window:
        user.DestroyWindow(fixture)
        raise c.WinError(c.get_last_error())
    second_fullscreen = user.CreateWindowExW(0, 'STATIC', 'DotIsle second fullscreen verification', 0x80000000,
                                             rect.left, rect.top, 520, 360, None, None, None, None)
    if not second_fullscreen:
        user.DestroyWindow(normal_window)
        user.DestroyWindow(fixture)
        raise c.WinError(c.get_last_error())
    checks = []
    active_focus = fixture
    prior = user.GetForegroundWindow()

    def switch_foreground(target, label, timeout=5.0, restore_if_iconic=False):
        nonlocal active_focus
        assert target and user.IsWindow(target), f'{label}: invalid target HWND {target}'
        if restore_if_iconic and user.IsIconic(target):
            user.ShowWindow(target, 9)  # SW_RESTORE
        user.AllowSetForegroundWindow(ASFW_ANY)
        cur_tid = kernel.GetCurrentThreadId()
        deadline = time.monotonic() + timeout
        while time.monotonic() < deadline:
            fg = user.GetForegroundWindow()
            if fg == target:
                active_focus = target
                return
            fg_tid = user.GetWindowThreadProcessId(fg, None) if fg else 0
            tgt_tid = user.GetWindowThreadProcessId(target, None)
            attached_fg = bool(fg_tid and fg_tid != cur_tid and user.AttachThreadInput(cur_tid, fg_tid, True))
            attached_tgt = bool(tgt_tid and tgt_tid != cur_tid and tgt_tid != fg_tid
                                and user.AttachThreadInput(cur_tid, tgt_tid, True))
            try:
                user.BringWindowToTop(target)
                user.SetForegroundWindow(target)
            finally:
                if attached_tgt:
                    user.AttachThreadInput(cur_tid, tgt_tid, False)
                if attached_fg:
                    user.AttachThreadInput(cur_tid, fg_tid, False)
            pump()
            if user.GetForegroundWindow() == target:
                active_focus = target
                return
            time.sleep(0.05)
        raise AssertionError(
            f'{label}: failed to switch foreground to {int(target):#x} '
            f'(actual foreground={int(user.GetForegroundWindow() or 0):#x})'
        )

    def fixture_is_fullscreen(target=None):
        hwnd = fixture if target is None else target
        if not user.IsWindow(hwnd) or not user.IsWindowVisible(hwnd) or user.IsIconic(hwnd):
            return False
        bounds = w.RECT()
        if not user.GetWindowRect(hwnd, c.byref(bounds)):
            return False
        tol = 2
        return (bounds.left <= rect.left + tol and bounds.top <= rect.top + tol
                and bounds.right >= rect.right - tol and bounds.bottom >= rect.bottom - tol)

    def focus_window(target, x, y, width, height):
        user.ShowWindow(target, 9)  # SW_RESTORE
        assert user.SetWindowPos(target, None, x, y, width, height, 0x0040 | 0x0004)
        switch_foreground(target, f'The temporary test window {int(target):#x}')

    def place(full):
        width, height = (rect.right - rect.left, rect.bottom - rect.top) if full else (520, 360)
        focus_window(fixture, rect.left, rect.top, width, height)

    def expect(command, value=None):
        reply = app.request(command, value)
        assert reply['success'], reply
        return reply

    def update(key, value):
        expect('update', {'key': key, 'value': value})

    def wait(label, visible, suppressed, enabled, timeout=15, expect_focus=None):
        last = None
        deadline = time.monotonic() + timeout
        focus_target = active_focus if expect_focus is None else expect_focus
        while time.monotonic() < deadline:
            pump()
            state = app.request('state')
            handles = island_windows(state['processId'])
            flags = {key: bool(user.IsWindowVisible(hwnd)) for key, hwnd in handles.items()}
            last = (state['islandVisible'], state['fullscreenSuppressed'], state['islandEnabled'], flags)
            if focus_target is not None:
                assert user.GetForegroundWindow() == focus_target, f'{label}: DotIsle must not activate itself'
            if (last[:3] == (visible, suppressed, enabled)
                    and island_window_visibility_matches(flags, visible, suppressed)):
                checks.append(label)
                return state
            time.sleep(.04)
        raise AssertionError(f'{label}: {last}')

    def wait_trigger(label, expected_hwnd, suppressed, timeout=10):
        last = None
        deadline = time.monotonic() + timeout
        while time.monotonic() < deadline:
            pump()
            state = app.request('state')
            trig_win = int(state.get('fullscreenTriggerWindow', 0))
            trig_mon = int(state.get('fullscreenTriggerMonitor', 0))
            last = (state['fullscreenSuppressed'], trig_win, trig_mon, state['foregroundFullscreen'])
            if (state['fullscreenSuppressed'] == suppressed
                    and trig_win == int(expected_hwnd)
                    and (not suppressed or trig_mon != 0)):
                checks.append(label)
                return state
            time.sleep(.04)
        raise AssertionError(f'{label}: {last}')

    def assert_memory_held(label, expected_focus, expected_trigger, hold_seconds=0.6,
                           require_all_windows_hidden=True):
        # Hold across multiple 200ms probe ticks so DotIsle genuinely evaluates under expected_focus.
        assert user.GetForegroundWindow() == expected_focus, (
            f'{label}: expected foreground {int(expected_focus):#x}, '
            f'got {int(user.GetForegroundWindow() or 0):#x}'
        )
        assert fixture_is_fullscreen(expected_trigger), (
            f'{label}: trigger fixture {int(expected_trigger):#x} must remain fullscreen'
        )
        deadline = time.monotonic() + hold_seconds
        last_state = None
        while time.monotonic() < deadline:
            pump()
            assert user.GetForegroundWindow() == expected_focus, (
                f'{label}: foreground unexpectedly moved to {int(user.GetForegroundWindow() or 0):#x}'
            )
            assert fixture_is_fullscreen(expected_trigger), (
                f'{label}: trigger fixture {int(expected_trigger):#x} stopped covering monitor'
            )
            state = app.request('state')
            trig_win = int(state.get('fullscreenTriggerWindow', 0))
            trig_mon = int(state.get('fullscreenTriggerMonitor', 0))
            assert state['fullscreenSuppressed'] is True, f'{label}: fullscreenSuppressed dropped: {state}'
            assert state['islandVisible'] is False, f'{label}: islandVisible became True: {state}'
            assert state['islandEnabled'] is True, f'{label}: islandEnabled became False: {state}'
            assert trig_win == int(expected_trigger), (
                f'{label}: remembered trigger drifted from {int(expected_trigger):#x} to {trig_win:#x}'
            )
            assert trig_mon != 0, f'{label}: fullscreenTriggerMonitor unexpectedly cleared'
            if require_all_windows_hidden:
                handles = island_windows(state['processId'])
                flags = {key: bool(user.IsWindowVisible(hwnd)) for key, hwnd in handles.items()}
                assert island_window_visibility_matches(flags, False, True), (
                    f'{label}: island windows must stay hidden: {flags}'
                )
            last_state = state
            time.sleep(0.05)
        checks.append(label)
        return last_state

    def launch_and_wait_center(timeout=35.0):
        user.AllowSetForegroundWindow(ASFW_ANY)
        expect('settings', {'page': 'overview'})
        deadline = time.monotonic() + timeout
        while time.monotonic() < deadline:
            pump()
            centers = center_children(app)
            if centers:
                center_hwnd = find_center_window(centers[0]['pid'])
                if center_hwnd:
                    return centers[0]['pid'], center_hwnd
            time.sleep(0.1)
        raise AssertionError('Timed out waiting for real ControlCenter (LyricIsland.Center.exe) window')

    try:
        write_isolated_data(app.runtime, app.data)
        place(True)
        state = app.launch(env=launch_env)
        assert state['settings'][KEY] is True
        wait('Default on: starting in fullscreen hides the island', False, True, True)
        update(KEY, False)
        wait('Opting out keeps the island visible in fullscreen', True, False, True)
        update(KEY, True)
        hidden = wait('Turning on the setting hides island windows without changing focus', False, True, True)
        assert hidden['foregroundFullscreen'] and int(hidden.get('fullscreenTriggerMonitor', 0)) != 0, hidden
        timer = app.create({'mode': 'stopwatch'})
        started = time.monotonic()
        while time.monotonic() - started < 1.2:
            pump()
            state = expect('state')
            assert state['fullscreenSuppressed'] and state['renderFrames'] == hidden['renderFrames']
            time.sleep(.04)
        assert app.timer(timer)['elapsedMs'] >= 1000
        checks.append('Frequent state requests do not present hidden frames or pause the timer')
        place(False)
        restored = wait('Exiting fullscreen restores island windows without changing focus', True, False, True)
        assert not restored['foregroundFullscreen'], restored
        assert restored['renderFrames'] > hidden['renderFrames'], (restored, hidden)
        assert restored['rendererGeneration'] > hidden['rendererGeneration'], (
            'Hidden GPU renderer was not released and recreated on exit', restored, hidden
        )
        checks.append('Fullscreen suppression pauses hidden rendering and recreates the GPU renderer on exit')
        assert app.act(timer, 'delete')['success']
        # Trigger window memory scenarios:
        # 1. Entering fullscreen records fullscreenTriggerWindow & fullscreenTriggerMonitor.
        place(True)
        wait('Re-entering fullscreen remembers the primary fixture window', False, True, True)
        wait_trigger('Primary fixture handle and monitor are recorded', fixture, True)

        # 2. Brief focus shift to system tray/taskbar (Shell_TrayWnd) holds suppression via memory.
        tray_hwnd = user.FindWindowW('Shell_TrayWnd', None)
        assert tray_hwnd and user.IsWindow(tray_hwnd), 'Shell_TrayWnd not found for transient focus check'
        switch_foreground(tray_hwnd, 'Shell_TrayWnd (system taskbar/tray)')
        assert_memory_held(
            'Transient focus to system taskbar/tray keeps island hidden via trigger memory',
            tray_hwnd, fixture,
        )

        # 3. Launching and focusing the real ControlCenter (LyricIsland.Center.exe) window holds memory.
        place(True)
        wait('Primary fullscreen fixture restored before ControlCenter check', False, True, True)
        wait_trigger('Primary fixture still remembered before ControlCenter check', fixture, True)
        _, center_hwnd = launch_and_wait_center()
        try:
            switch_foreground(center_hwnd, 'ControlCenter (LyricIsland.Center.exe)', restore_if_iconic=True)
            assert_memory_held(
                'Transient focus to real ControlCenter window keeps island hidden via trigger memory',
                center_hwnd, fixture,
            )
        finally:
            if user.IsWindow(center_hwnd):
                user.PostMessageW(center_hwnd, 0x0010, 0, 0)  # WM_CLOSE
                close_deadline = time.monotonic() + 5.0
                while time.monotonic() < close_deadline and user.IsWindow(center_hwnd) and user.IsWindowVisible(center_hwnd):
                    pump()
                    time.sleep(0.05)
                if user.IsWindow(center_hwnd):
                    user.ShowWindow(center_hwnd, 0)  # SW_HIDE

        # 4. Focusing a real DotIsle own window (DotIsleSelf) holds suppression via memory.
        place(True)
        mem_state = wait('Primary fullscreen fixture restored before DotIsleSelf check', False, True, True)
        wait_trigger('Primary fixture still remembered before DotIsleSelf check', fixture, True)
        own_hwnd, temp_shown = find_own_focus_window(mem_state['processId'])
        try:
            if temp_shown:
                user.ShowWindow(own_hwnd, 5)  # SW_SHOW so SetForegroundWindow can genuinely activate it
                pump()
                assert user.IsWindowVisible(own_hwnd), (
                    f'Temporarily shown DotIsle own window {int(own_hwnd):#x} did not become visible'
                )
            switch_foreground(own_hwnd, 'DotIsle own window (DotIsleSelf)')
            assert_memory_held(
                'Transient focus to DotIsle own window keeps island hidden via trigger memory',
                own_hwnd, fixture,
                require_all_windows_hidden=not temp_shown,
            )
        finally:
            if temp_shown and user.IsWindow(own_hwnd):
                user.ShowWindow(own_hwnd, 0)  # SW_HIDE
        place(True)
        wait('Island windows remain hidden after DotIsleSelf focus check', False, True, True)
        wait_trigger('Remembered trigger handle stays on primary fixture after DotIsleSelf check', fixture, True)

        # 5. Switching from fullscreen to a normal non-fullscreen window on the same monitor exits fullscreen DND.
        focus_window(normal_window, rect.left + 80, rect.top + 80, 480, 320)
        wait('Switching to a normal non-fullscreen window on the same monitor restores the island', True, False, True)
        wait_trigger('Normal window foreground clears remembered trigger handle', 0, False)
        user.ShowWindow(normal_window, 0)  # SW_HIDE

        # 6. Switching directly to another fullscreen window smoothly updates the remembered handle.
        place(True)
        wait('Fullscreen fixture active before handoff', False, True, True)
        wait_trigger('Primary fixture recorded before handoff', fixture, True)
        focus_window(second_fullscreen, rect.left, rect.top, rect.right - rect.left, rect.bottom - rect.top)
        wait('Switching to a second fullscreen window maintains suppression without jitter', False, True, True)
        wait_trigger('Remembered trigger handle updates to second fullscreen window', second_fullscreen, True)
        user.ShowWindow(second_fullscreen, 0)  # SW_HIDE
        place(False)
        wait('Returning to windowed fixture after second fullscreen closes restores the island', True, False, True)
        wait_trigger('Exiting fullscreen clears remembered trigger handle', 0, False)

        # 7. Minimizing the remembered fullscreen window exits fullscreen DND immediately.
        place(True)
        wait('Fullscreen fixture active before minimize', False, True, True)
        wait_trigger('Primary fixture recorded before minimize', fixture, True)
        user.ShowWindow(fixture, 6)  # SW_MINIMIZE
        focus_window(normal_window, rect.left + 80, rect.top + 80, 480, 320)
        wait('Minimizing the remembered fullscreen window exits fullscreen suppression', True, False, True)
        wait_trigger('Minimizing remembered window clears trigger handle', 0, False)
        user.ShowWindow(normal_window, 0)  # SW_HIDE

        # 8. Disabling HideIslandWhenFullscreen clears memory (keeping foregroundFullscreen true) and
        #    re-enabling after transient focus does not resurrect the stale handle.
        place(True)
        wait('Fullscreen fixture active before disable/re-enable test', False, True, True)
        wait_trigger('Primary fixture recorded before disable', fixture, True)
        update(KEY, False)
        disabled_state = wait('Disabling HideIslandWhenFullscreen restores island while fullscreen remains active',
                              True, False, True)
        assert disabled_state['foregroundFullscreen'], 'foregroundFullscreen must still reflect active fullscreen'
        wait_trigger('Disabling HideIslandWhenFullscreen clears trigger handle', 0, False)
        switch_foreground(tray_hwnd, 'Shell_TrayWnd before re-enabling HideIslandWhenFullscreen')
        assert fixture_is_fullscreen(), 'Primary fixture must remain fullscreen during disable/re-enable check'
        update(KEY, True)
        wait('Re-enabling HideIslandWhenFullscreen during tray focus does not resurrect stale handle',
             True, False, True, expect_focus=tray_hwnd)
        # Hold across multiple 200ms probe ticks to verify stale trigger memory is never resurrected.
        hold_deadline = time.monotonic() + 0.6
        while time.monotonic() < hold_deadline:
            pump()
            assert user.GetForegroundWindow() == tray_hwnd, 'Tray focus must remain active during non-resurrection check'
            assert fixture_is_fullscreen(), 'Primary fixture must remain fullscreen during non-resurrection check'
            re_state = app.request('state')
            assert re_state['settings'][KEY] is True, re_state
            assert re_state['islandVisible'] is True and re_state['fullscreenSuppressed'] is False, re_state
            assert int(re_state.get('fullscreenTriggerWindow', 0)) == 0, re_state
            assert int(re_state.get('fullscreenTriggerMonitor', 0)) == 0, re_state
            time.sleep(0.05)
        checks.append('No stale handle resurrected after re-enable under tray focus')
        place(False)
        update('IslandSizeMode', 'Mini')
        place(True)
        wait('Mini is hidden too', False, True, True)
        update(KEY, False)
        wait('Turning off the setting restores the island while still fullscreen', True, False, True)
        place(False)
        update(KEY, True)
        expect('toggleVisibility')
        wait('Manual hide before fullscreen', False, False, False)
        place(True)
        wait('Fullscreen does not change the manual hide flag', False, True, False)
        place(False)
        wait('Exiting fullscreen does not reveal a manually hidden island', False, False, False)
        expect('prepareUpdateExit')
        app.process.wait(timeout=10)
        app.stop()
        place(True)
        state = app.launch(env=launch_env)
        assert state['settings'][KEY] is True
        wait('Restart into fullscreen respects the saved setting', False, True, True)
        report.write_text(json.dumps({'success': True, 'checks': checks}, indent=2), encoding='utf-8')
    finally:
        app.stop()
        if prior and user.IsWindow(prior):
            user.AllowSetForegroundWindow(ASFW_ANY)
            user.SetForegroundWindow(prior)
        user.DestroyWindow(second_fullscreen)
        user.DestroyWindow(normal_window)
        user.DestroyWindow(fixture)


if __name__ == '__main__':
    p = argparse.ArgumentParser(description=__doc__)
    p.add_argument('--runtime', type=Path, required=True)
    p.add_argument('--report', type=Path, required=True)
    args = p.parse_args()
    args.report.parent.mkdir(parents=True, exist_ok=True)
    verify(args.runtime, args.report)
