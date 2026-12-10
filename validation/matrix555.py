"""5.5.5 expand/collapse matrix on isolated fixed-build instances.

usage: python matrix555.py <group> [name-filter]
groups: demo | fade | resident
"""
import ctypes
import ctypes.wintypes as wt
import json
import os
import sys
import threading
import time

from PIL import ImageGrab

import expr2lib

user32 = ctypes.WinDLL('user32', use_last_error=True)
user32.SetProcessDpiAwarenessContext(ctypes.c_void_p(-4))
WNDENUMPROC = ctypes.WINFUNCTYPE(wt.BOOL, wt.HWND, wt.LPARAM)
user32.EnumWindows.argtypes = [WNDENUMPROC, wt.LPARAM]
user32.GetWindowThreadProcessId.argtypes = [wt.HWND, ctypes.POINTER(wt.DWORD)]
user32.GetClassNameW.argtypes = [wt.HWND, wt.LPWSTR, ctypes.c_int]
user32.GetWindowRect.argtypes = [wt.HWND, ctypes.POINTER(wt.RECT)]
user32.PostMessageW.argtypes = [wt.HWND, wt.UINT, wt.WPARAM, wt.LPARAM]
user32.SetCursorPos.argtypes = [ctypes.c_int, ctypes.c_int]
user32.mouse_event.argtypes = [wt.DWORD, wt.DWORD, wt.DWORD, wt.DWORD, ctypes.c_void_p]

GROUP = sys.argv[1]
FILTER = sys.argv[2] if len(sys.argv) > 2 else ''

INSTANCES = {
    'demo': {'pipe': 'LyricIsland.Settings.test.fixdemo', 'pid': 215784, 'origin': None},
    'fade': {'pipe': 'LyricIsland.Settings.test.fixfade', 'pid': 221720, 'origin': None},
    'resident': {'pipe': 'LyricIsland.Settings.test.resident', 'pid': None, 'origin': None},
}


def visual_hwnd(pid):
    found = []

    def cb(hwnd, lparam):
        p = wt.DWORD()
        user32.GetWindowThreadProcessId(hwnd, ctypes.byref(p))
        if p.value == pid:
            cls = ctypes.create_unicode_buffer(64)
            user32.GetClassNameW(hwnd, cls, 64)
            if cls.value == 'LyricIsland.Native.Visual.v1':
                found.append(hwnd)
        return True

    user32.EnumWindows(WNDENUMPROC(cb), 0)
    return found[0] if found else None


def physical_rect(pid):
    hwnd = visual_hwnd(pid)
    if hwnd is None:
        return None
    r = wt.RECT()
    user32.GetWindowRect(hwnd, ctypes.byref(r))
    return (r.left, r.top, r.right, r.bottom)


def set_pipe(name):
    expr2lib.PIPE = INSTANCES[name]['pipe']


def state(name):
    set_pipe(name)
    return expr2lib.cmd('state')


def hit(name, x=-1.0, y=-1.0):
    set_pipe(name)
    return expr2lib.cmd('testHit', {'x': x, 'y': y})


def click_frac(name, fx, fy):
    set_pipe(name)
    return expr2lib.cmd('testPointerClick', {'x': fx, 'y': fy})


def post_mouse(name, msg, x_dip, y_dip):
    """Post a mouse message in DIP window coordinates (handler divides by scale)."""
    inst = INSTANCES[name]
    hwnd = inst['hwnd']
    s = 1.5
    x = round(x_dip * s)
    y = round(y_dip * s)
    user32.PostMessageW(hwnd, msg, 1 if msg == 0x0201 else 0, (y << 16) | x)


def pick_blank(name):
    h = hit(name)
    shape = h.get('shape') or {}
    for fx, fy in ((0.94, 0.82), (0.9, 0.82), (0.94, 0.6), (0.86, 0.55), (0.5, 0.82), (0.94, 0.45)):
        x = shape.get('x', 0) + shape.get('w', 0) * fx
        y = shape.get('y', 0) + shape.get('h', 0) * fy
        if hit(name, x, y).get('hit') == 0:
            return x, y
    return shape.get('x', 0) + shape.get('w', 0) * 0.94, shape.get('y', 0) + shape.get('h', 0) * 0.82


def drag(name, start_dip, dx_dip, dy_dip, steps=8, step_ms=24, move_cursor=True):
    """Post a left-button drag; optionally move the real cursor for liquid drag."""
    inst = INSTANCES[name]
    origin = inst['origin']
    s = 1.5
    sx, sy = start_dip
    if move_cursor:
        user32.SetCursorPos(round(origin[0] + sx * s), round(origin[1] + sy * s))
        time.sleep(0.02)
    post_mouse(name, 0x0201, sx, sy)
    time.sleep(0.03)
    for i in range(1, steps + 1):
        x = sx + dx_dip * i / steps
        y = sy + dy_dip * i / steps
        if move_cursor:
            user32.SetCursorPos(round(origin[0] + x * s), round(origin[1] + y * s))
        post_mouse(name, 0x0200, x, y)
        time.sleep(step_ms / 1000.0)
    post_mouse(name, 0x0202, sx + dx_dip, sy + dy_dip)
    time.sleep(0.04)


def wait_for(pred, timeout=2.0, interval=0.03):
    end = time.time() + timeout
    while time.time() < end:
        if pred():
            return True
        time.sleep(interval)
    return False


def ensure_collapsed(name):
    st = state(name)
    if st.get('expanded'):
        click_frac(name, 0.975, 0.452)
        wait_for(lambda: state(name).get('expanded') is False, 1.5)
        time.sleep(0.5)


def select(name, component):
    ensure_collapsed(name)
    set_pipe(name)
    r = expr2lib.cmd('islandSelect', component)
    time.sleep(0.35)
    return r


def ensure_expanded(name):
    st = state(name)
    if not st.get('expanded'):
        set_pipe(name)
        expr2lib.cmd('expand')
        wait_for(lambda: state(name).get('expanded') is True, 1.5)
        time.sleep(0.75)


def run(name, instance, prep, actions, seconds=1.5):
    if FILTER and FILTER not in name:
        return None
    inst = INSTANCES[instance]
    set_pipe(instance)
    st = expr2lib.cmd('state')
    inst['hwnd'] = inst.get('hwnd') or visual_hwnd(st.get('processId'))
    rect = physical_rect(st.get('processId'))
    inst['origin'] = (rect[0], rect[1])
    region = (rect[0], max(rect[1], 0), rect[2], rect[3])
    prep()
    time.sleep(0.25)
    prefix = os.path.abspath(f'validation/expand-collapse-555/frames/{name}')
    os.makedirs(os.path.dirname(prefix), exist_ok=True)
    samples = open(prefix + '-grabs.jsonl', 'w', encoding='utf-8')
    errors = []

    def act():
        start = time.time()
        for at_ms, fn in actions:
            remain = at_ms / 1000.0 - (time.time() - start)
            if remain > 0:
                time.sleep(remain)
            try:
                fn()
            except Exception as e:  # noqa: BLE001 - recorded for the report
                errors.append(f'{at_ms}:{e}')

    thread = threading.Thread(target=act, daemon=True)
    thread.start()
    start = time.time()
    i = 0
    while time.time() - start < seconds:
        t = round((time.time() - start) * 1000)
        png = f'{prefix}-{i:03d}.png'
        try:
            ImageGrab.grab(bbox=region, all_screens=True).save(png)
            samples.write(json.dumps({'_i': i, '_t': t, 'png': png}) + '\n')
        except Exception as e:  # noqa: BLE001
            samples.write(json.dumps({'_i': i, '_t': t, 'error': str(e)}) + '\n')
        i += 1
        drift = (time.time() - start) * 1000 - (t + 40)
        if drift < 0:
            time.sleep(-drift / 1000.0)
    thread.join(timeout=0.1)
    samples.close()
    time.sleep(0.3)
    st = state(instance)
    end = hit(instance)
    snap = os.path.abspath(f'validation/expand-collapse-555/frames/{name}-final.png')
    try:
        expr2lib.cmd('debugSnapshot', snap)
    except SystemExit:
        pass
    row = {
        'name': name, 'instance': instance, 'frames': i, 'errors': errors,
        'final': {k: st.get(k) for k in ('expanded', 'islandVisible', 'activeComponent')},
        'endShape': end.get('shape'), 'endExpanded': end.get('expanded'),
        'geometry': (st.get('islandGeometry') or {}),
    }
    print(json.dumps(row, ensure_ascii=False))
    return row


def c(fx, fy):
    return lambda: click_frac(CURRENT[0], fx, fy)


CURRENT = ['']


def make(name, instance, prep, points):
    """points: list of (ms, kind, args...)"""
    CURRENT[0] = instance

    def prep_run():
        prep()

    def actions_build():
        pass

    actions = []
    # points are constructed by caller as callables referencing instance explicitly
    return name, instance, prep_run, points


demo = 'demo'
fade = 'fade'
results = []


def demo_comp_runs(comp, label, instance=demo):
    select(instance, comp)

    def prep_open():
        select(instance, comp)
        time.sleep(0.2)

    def prep_close():
        select(instance, comp)
        ensure_expanded(instance)

    run(f'final-{label}-open', instance, prep_open,
        [(300, lambda: click_frac(instance, 0.5, 0.5))], 1.4)
    run(f'final-{label}-close', instance, prep_close,
        [(300, lambda: click_frac(instance, 0.975, 0.452))], 1.4)


if GROUP == 'demo':
    st = state(demo)
    comps = st.get('components') or []
    music = 'music'
    todos = next((x for x in comps if x == 'todos'), None)
    timers = [x for x in comps if x.startswith('timer:')]
    demo_comp_runs(music, 'music')
    if todos:
        demo_comp_runs(todos, 'todos')
    if timers:
        demo_comp_runs(timers[0], 'timer-countdown')
    if len(timers) > 1:
        demo_comp_runs(timers[1], 'timer-stopwatch')

    def prep_swipe():
        select(demo, music)
        ensure_expanded(demo)
        time.sleep(0.2)

    def swipe_left():
        start = pick_blank(demo)
        drag(demo, start, -180, 0, steps=8, step_ms=22, move_cursor=False)

    run('final-swipe-left', demo, prep_swipe, [(300, swipe_left)], 1.6)

    def prep_int_open():
        select(demo, music)
        time.sleep(0.2)

    run('final-int-open', demo, prep_int_open, [
        (300, lambda: click_frac(demo, 0.5, 0.5)),
        (560, lambda: click_frac(demo, 0.975, 0.452)),
    ], 1.6)

    def prep_int_close():
        select(demo, music)
        ensure_expanded(demo)

    run('final-int-close', demo, prep_int_close, [
        (300, lambda: click_frac(demo, 0.975, 0.452)),
        (560, lambda: click_frac(demo, 0.5, 0.5)),
    ], 1.6)

    def prep_liquid_open():
        select(demo, music)
        time.sleep(0.2)

    def liquid_drag():
        start = pick_blank(demo)
        drag(demo, start, 0, 60, steps=8, step_ms=22, move_cursor=True)

    run('final-liquid-expand', demo, prep_liquid_open, [
        (300, lambda: click_frac(demo, 0.5, 0.5)),
        (430, liquid_drag),
    ], 1.6)

    def prep_liquid_close():
        select(demo, music)
        ensure_expanded(demo)

    run('final-liquid-close', demo, prep_liquid_close, [
        (300, lambda: click_frac(demo, 0.975, 0.452)),
        (430, liquid_drag),
    ], 1.6)

    def prep_hidden():
        select(demo, music)
        time.sleep(0.2)
        set_pipe(demo)
        expr2lib.cmd('toggleVisibility')
        time.sleep(0.9)

    run('final-hidden-strip-open', demo, prep_hidden, [
        (300, lambda: click_frac(demo, 0.5, 0.5)),
    ], 1.8)

    def prep_collapse_swipe():
        select(demo, music)
        ensure_expanded(demo)

    def mid_drag():
        h = hit(demo)
        shape = h.get('shape') or {}
        start = (shape.get('x', 0) + shape.get('w', 0) * 0.5,
                 shape.get('y', 0) + shape.get('h', 0) * 0.5)
        drag(demo, start, -140, 0, steps=7, step_ms=20, move_cursor=False)

    run('final-collapse-mid-swipe', demo, prep_collapse_swipe, [
        (300, lambda: click_frac(demo, 0.975, 0.452)),
        (430, mid_drag),
    ], 1.7)

elif GROUP == 'fade':
    st = state(fade)
    comps = st.get('components') or []
    plugin = next((x for x in comps if x.startswith('plugin:')), None)
    update = next((x for x in comps if x == 'update'), None)
    timer = next((x for x in comps if x.startswith('timer:')), None)
    if plugin:
        demo_comp_runs(plugin, 'plugin', fade)
    if update:
        demo_comp_runs(update, 'update', fade)
    if timer:
        demo_comp_runs(timer, 'timer-fade', fade)

elif GROUP == 'resident':
    def prep_resident():
        set_pipe('resident')
        expr2lib.cmd('islandSelect', 'resident')
        time.sleep(0.2)

    select('resident', 'resident')
    run('final-resident-open', 'resident', prep_resident,
        [(300, lambda: click_frac('resident', 0.5, 0.5))], 1.4)
    run('final-resident-close', 'resident', lambda: ensure_expanded('resident'),
        [(300, lambda: click_frac('resident', 0.975, 0.452))], 1.4)
