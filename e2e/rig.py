"""[Category C · 本地手动专项脚本] Launch a private copy and reuse the production pipe and existing probe helpers.

本模块供 `e2e/` 本地交互式桌面验收套件使用（依赖解锁交互桌面与 Pillow `ImageGrab`），不进入 headless CI。
"""

import ctypes as c
import json
import os
import shutil
import subprocess
import sys
import time
from ctypes import wintypes as w
from pathlib import Path

from PIL import Image, ImageGrab, ImageStat

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT / 'tests'))
from _harness import read_runtime_version
from verify_pomodoro import Runtime, native
from verify_unified_center import Process, WindowCallback, kernel, snapshot, user, wait, widget_coverage, widget_windows


def require(condition, detail):
    if not condition:
        raise AssertionError(detail)


def read(path):
    return json.loads(path.read_text(encoding='utf-8-sig'))


def write(path, value):
    path.write_text(json.dumps(value, ensure_ascii=False, indent=2) + '\n', encoding='utf-8')


def api(dll, name, result, *arguments):
    function = getattr(dll, name)
    function.argtypes = list(arguments)
    function.restype = result
    return function


create_job = api(kernel, 'CreateJobObjectW', w.HANDLE, c.c_void_p, w.LPCWSTR)
set_job = api(kernel, 'SetInformationJobObject', w.BOOL, w.HANDLE, c.c_int, c.c_void_p, w.DWORD)
assign_job = api(kernel, 'AssignProcessToJobObject', w.BOOL, w.HANDLE, w.HANDLE)
in_job = api(kernel, 'IsProcessInJob', w.BOOL, w.HANDLE, w.HANDLE, c.POINTER(w.BOOL))
open_process = api(kernel, 'OpenProcess', w.HANDLE, w.DWORD, w.BOOL, w.DWORD)
wait_handle = api(kernel, 'WaitForSingleObject', w.DWORD, w.HANDLE, w.DWORD)
exit_code = api(kernel, 'GetExitCodeProcess', w.BOOL, w.HANDLE, c.POINTER(w.DWORD))
post = api(user, 'PostMessageW', w.BOOL, w.HWND, w.UINT, w.WPARAM, w.LPARAM)
foreground = api(user, 'GetForegroundWindow', w.HWND)
set_foreground = api(user, 'SetForegroundWindow', w.BOOL, w.HWND)
at_point = api(user, 'WindowFromPoint', w.HWND, w.POINT)
ancestor = api(user, 'GetAncestor', w.HWND, w.HWND, w.UINT)
monitor_from_window = api(user, 'MonitorFromWindow', w.HANDLE, w.HWND, w.DWORD)
monitor_from_point = api(user, 'MonitorFromPoint', w.HANDLE, w.POINT, w.DWORD)
dpi_for_window = api(user, 'GetDpiForWindow', w.UINT, w.HWND)
find_child = api(user, 'FindWindowExW', w.HWND, w.HWND, w.HWND, w.LPCWSTR, w.LPCWSTR)
key = api(user, 'keybd_event', None, w.BYTE, w.BYTE, w.DWORD, c.c_size_t)


class MonitorInfo(c.Structure):
    _fields_ = [('size', w.DWORD), ('bounds', w.RECT), ('work', w.RECT), ('flags', w.DWORD), ('device', w.WCHAR * 32)]


def monitor(handle):
    info = MonitorInfo()
    info.size = c.sizeof(info)
    get_info = api(user, 'GetMonitorInfoW', w.BOOL, w.HANDLE, c.POINTER(MonitorInfo))
    require(get_info(handle, c.byref(info)), 'GetMonitorInfoW failed')
    return info


def focus_isolated(hwnd):
    """Bring the case's own window forward even if another process launched the runner."""
    if foreground() == hwnd:
        return
    set_foreground(hwnd)
    if foreground() == hwnd:
        return
    previous = foreground()
    if not previous:
        return
    thread_of = api(user, 'GetWindowThreadProcessId', w.DWORD, w.HWND, c.POINTER(w.DWORD))
    caller = api(kernel, 'GetCurrentThreadId', w.DWORD)()
    thread = thread_of(previous, None)
    attach = api(user, 'AttachThreadInput', w.BOOL, w.DWORD, w.DWORD, w.BOOL)
    if caller != thread and attach(caller, thread, True):
        try:
            set_foreground(hwnd)
        finally:
            attach(caller, thread, False)


def center_shortcut(hwnd, letter, control=False):
    focus_isolated(hwnd)
    require(foreground() == hwnd, 'Focus unavailable for center shortcut')
    scan_code = api(user, 'MapVirtualKeyW', w.UINT, w.UINT, w.UINT)
    letter_scan = scan_code(letter, 0)
    if control:
        key(0x11, 0x1D, 0, 0)
        time.sleep(0.08)
    try:
        key(letter, letter_scan, 0, 0)
        time.sleep(0.12)
        key(letter, letter_scan, 2, 0)
    finally:
        if control:
            key(0x11, 0x1D, 2, 0)


def click(hwnd, x, y):
    target = find_child(hwnd, None, 'MyGoSurface', None) or hwnd
    scale = dpi_for_window(hwnd) / 96
    point = round(y * scale) << 16 | round(x * scale)
    for message, flags in ((0x200, 0), (0x201, 1), (0x202, 0)):
        require(post(target, message, flags, point), 'Posting click to isolated HWND failed')


class BasicLimits(c.Structure):
    _fields_ = [
        ('processTime', c.c_int64),
        ('jobTime', c.c_int64),
        ('flags', w.DWORD),
        ('minimum', c.c_size_t),
        ('maximum', c.c_size_t),
        ('processes', w.DWORD),
        ('affinity', c.c_size_t),
        ('priority', w.DWORD),
        ('scheduling', w.DWORD),
    ]


class ExtendedLimits(c.Structure):
    _fields_ = [('basic', BasicLimits), ('io', c.c_uint64 * 6), ('memory', c.c_size_t * 4)]


class Job:
    def __init__(self):
        self.handle = create_job(None, None)
        if not self.handle:
            raise c.WinError(c.get_last_error())
        limits = ExtendedLimits()
        limits.basic.flags = 0x2000  # KILL_ON_JOB_CLOSE
        if not set_job(self.handle, 9, c.byref(limits), c.sizeof(limits)):
            error = c.WinError(c.get_last_error())
            kernel.CloseHandle(self.handle)
            raise error

    def adopt(self, process):
        if not assign_job(self.handle, int(process._handle)) and process.poll() is None:
            error = c.WinError(c.get_last_error())
            process.kill()
            process.wait(timeout=10)
            raise error

    def members(self):
        for row in snapshot(2, 0, Process, 'Process32'):
            if row['name'].lower() not in {'lyricisland.exe', 'lyricisland.center.exe'}:
                continue
            handle = open_process(0x1000, False, row['pid'])
            if handle:
                try:
                    member = w.BOOL()
                    if in_job(handle, self.handle, c.byref(member)) and member.value:
                        yield row['pid']
                finally:
                    kernel.CloseHandle(handle)


class Rig(Runtime):
    def __init__(self, source, scratch, evidence):
        self.scratch, self.evidence = scratch, evidence
        if source is not None:
            shutil.copytree(source, scratch / 'app')
        super().__init__(scratch / 'app', scratch / 'data')
        self.data.mkdir()
        self.temp = scratch / 'temp'
        local, roaming = scratch / 'local', scratch / 'roaming'
        for path in (self.temp, local, roaming):
            path.mkdir()
        self.child_env = {
            k: v
            for k, v in os.environ.items()
            if not k.upper().startswith(('DOTISLE_', 'LYRICISLAND_', 'HTTP_PROXY', 'HTTPS_PROXY', 'ALL_PROXY'))
        }
        self.child_env.update(
            TEMP=str(self.temp),
            TMP=str(self.temp),
            LOCALAPPDATA=str(local),
            APPDATA=str(roaming),
            LYRICISLAND_TEST_PIPE=Path(self.pipe).name,
            DOTISLE_TRACE_UI='1',
            DOTISLE_STARTUP_TRACE=str(evidence / 'center-startup.json'),
            LYRICISLAND_DESKTOP_TOAST_FIXTURE=str(scratch / 'toasts.json'),
            LYRICISLAND_NOTIFICATION_DB=str(scratch / 'notifications.db'),
        )
        write(scratch / 'toasts.json', [])
        self.job = Job()
        self.generation = 0
        self.processes = []

    def seed(self, **overrides):
        self.write_settings()
        write(self.data / 'center-release-notes.json', {'version': self.version})
        settings = read(self.data / 'settings.json')
        settings.update(
            StartupSignatureEnabled=False,
            StartupGreetingEnabled=False,
            GesturePracticeSeen=True,
            WeatherAlertsEnabled=False,
            DefaultsOnboardingVersion=1,
            MailExtensionEnabled=False,
            FeishuMessageHintsEnabled=False,
            DingTalkMessageHintsEnabled=False,
            WeComMessageHintsEnabled=False,
            LocalLyricsOnly=True,
            AllowedSources=['DotIsle-E2E-Synthetic'],
            AlwaysOnTop=False,
            Animation=False,
            WeatherCity='',
            HideWhenPaused=False,
            WidgetSystemEnabled=False,
        )
        write(self.data / 'settings.json', settings | overrides)

    @property
    def version(self):
        return read_runtime_version(self.runtime)

    def spawn(self, name, args, log, extra_env=None):
        return self.spawn_command(self.runtime / name, args, log, self.runtime, extra_env)

    def spawn_command(self, executable, args, log, cwd, extra_env=None):
        with (self.evidence / log).open('ab') as stream:
            process = subprocess.Popen(
                [str(executable), *map(str, args)],
                cwd=cwd,
                env=self.child_env | (extra_env or {}),
                stdout=stream,
                stderr=subprocess.STDOUT,
                creationflags=subprocess.CREATE_NO_WINDOW | 0x4,
            )  # CREATE_SUSPENDED
        self.processes.append(process)
        self.job.adopt(process)
        require(native.NtResumeProcess(int(process._handle)) == 0, 'Cannot resume isolated release process')
        return process

    def launch(self, *args):
        self.generation += 1
        self.process = self.spawn(
            'LyricIsland.exe',
            ['--startup', '--data-dir', self.data, '--test-pipe', self.child_env['LYRICISLAND_TEST_PIPE'], *args],
            f'island-{self.generation}.log',
        )

        def ready():
            require(self.process.poll() is None, f'Island exited ({self.process.returncode})')
            try:
                return self.state()
            except (OSError, TimeoutError):
                return None

        state = wait(ready, 'private settings pipe', 35)
        require(
            state['processId'] == self.process.pid and Path(state['dataDirectory']).samefile(self.data),
            'Wrong pipe owner or data directory',
        )
        return state

    def request(self, command, value=None):
        reply = super().request(command, value)
        # Native state can include the actual foreground application's metadata.
        with (self.evidence / 'pipe.jsonl').open('a', encoding='utf-8') as stream:
            stream.write(
                json.dumps(
                    {'command': command, 'success': reply.get('success'), 'message': reply.get('message')},
                    ensure_ascii=False,
                )
                + '\n'
            )
        return reply

    def ok(self, command, value=None):
        reply = self.request(command, value)
        require(reply.get('success') is True, f'{command}: {reply.get("message", reply)}')
        return reply

    def state(self):
        return self.ok('state')

    def setting(self, key, value):
        self.ok('update', {'key': key, 'value': value})
        require(self.state()['settings'][key] == value, f'{key} did not apply')
        require(read(self.data / 'settings.json')[key] == value, f'{key} did not persist')

    def until(self, predicate, label, seconds=15):
        def probe():
            state = self.state()
            return state if predicate(state) else None

        return wait(probe, label, seconds)

    def drawn(self):
        return self.until(lambda s: s['islandVisible'] and s['renderFrames'] > 1, 'visible render frames')

    def island(self):
        return wait(
            lambda: next(iter(windows([self.process.pid], 'DotIsle.Core.Poc')), None),
            'visible island HWND',
            12,
        )

    def center(self):
        return wait(
            lambda: next(iter(windows(self.job.members(), title='点屿 · 控制中心')), None), 'Go center HWND', 20
        )

    def route(self, page, number):
        trace = self.temp / 'ui-trace.txt'
        before = trace.stat().st_size if trace.exists() else 0
        self.ok('settings', {'page': page})
        hwnd = self.center()
        self.until(lambda s: not s['pendingPage'], f'Go acknowledged {page}')
        wait(
            lambda: (
                trace.exists()
                and any(
                    line.endswith(f'page={number}') for line in trace.read_text(encoding='utf-8')[before:].splitlines()
                )
            ),
            f'Go rendered {page}',
            10,
        )
        return hwnd

    def native_capture(self, name):
        path = self.evidence / f'{name}.png'
        self.ok('debugSnapshot', str(path))
        return check_png(path)

    def quit(self):
        if self.process and self.process.poll() is None:
            self.ok('prepareUpdateExit')
            require(self.process.wait(timeout=20) == 0, f'Island shutdown: {self.process.returncode}')

    def cleanup(self):
        try:
            self.quit()
        finally:
            members = list(self.job.members())
            kernel.CloseHandle(self.job.handle)
            for process in self.processes:
                process.wait(timeout=10)
            wait(
                lambda: not set(members).intersection(p['pid'] for p in snapshot(2, 0, Process, 'Process32')),
                'release process tree cleanup',
                10,
            )
            for name in ('ui-trace.txt', 'view-panic.txt'):
                path = self.temp / name
                if path.is_file():
                    shutil.copy2(path, self.evidence / name)


def windows(pids, class_name=None, title=None):
    owners = set(pids)
    result = []

    @WindowCallback
    def collect(hwnd, _):
        if owner(hwnd) in owners and user.IsWindowVisible(hwnd):
            buffer = c.create_unicode_buffer(256)
            user.GetClassNameW(hwnd, buffer, len(buffer))
            if class_name is not None and buffer.value != class_name:
                return True
            user.GetWindowTextW(hwnd, buffer, len(buffer))
            if title is None or title == buffer.value:
                result.append(hwnd)
        return True

    user.EnumWindows(collect, 0)
    return result


def rect(hwnd):
    bounds = w.RECT()
    require(user.GetWindowRect(hwnd, c.byref(bounds)), 'GetWindowRect failed')
    return bounds.left, bounds.top, bounds.right, bounds.bottom


def check_png(path):
    with Image.open(path) as file:
        require(file.format == 'PNG', f'Invalid PNG: {path.name}')
        image = file.convert('RGB')
    require(
        min(image.size) >= 16 and max(ImageStat.Stat(image).stddev) >= 2, f'Blank or undersized capture: {path.name}'
    )
    return image


def capture(hwnd, path, crop=None):
    frame = ImageGrab.grab(window=hwnd).convert('RGB')
    if crop:
        frame = frame.crop(crop)
    if max(ImageStat.Stat(frame).stddev) < 2:
        # PrintWindow omits some D3D swap chains. Use the composed client interior
        # only if our opaque window owns the sampled area and is in foreground.
        focus_isolated(hwnd)
        require(foreground() == hwnd, 'D3D capture needs the isolated Center in foreground')
        x1, y1, x2, y2 = rect(hwnd)
        box = (x1 + 18, y1 + 18, x2 - 18, y2 - 18)
        if crop:
            box = (x1 + crop[0], y1 + crop[1], x1 + crop[2], y1 + crop[3])
        for x in range(box[0], box[2], 36):
            for y in range(box[1], box[3], 36):
                require(ancestor(at_point(w.POINT(x, y)), 2) == hwnd, 'Cannot capture an occluded Center window')
        frame = ImageGrab.grab(bbox=box, all_screens=True).convert('RGB')
    frame.save(path)
    return check_png(path)


def close_window(hwnd, pid):
    handle = open_process(0x100000 | 0x1000, False, pid)
    require(handle, 'Cannot open isolated Center process')
    try:
        require(post(hwnd, 0x10, 0, 0), 'Center WM_CLOSE failed')
        require(wait_handle(handle, 15000) == 0, 'Center did not exit after closing its last window')
        code = w.DWORD()
        require(exit_code(handle, c.byref(code)), 'Cannot query Center exit code')
        return code.value
    finally:
        kernel.CloseHandle(handle)


def owner(hwnd):
    pid = w.DWORD()
    user.GetWindowThreadProcessId(hwnd, c.byref(pid))
    return pid.value
