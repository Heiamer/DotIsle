"""Desktop behavior and captures from native windows and existing render hooks."""

import ctypes as c
import time
from ctypes import wintypes as w

from PIL import Image, ImageChops
from rig import (
    api,
    at_point,
    capture,
    center_shortcut,
    check_png,
    click,
    dpi_for_window,
    monitor,
    monitor_from_point,
    monitor_from_window,
    read,
    rect,
    require,
    user,
    wait,
    widget_coverage,
    widget_windows,
)
from scenarios import KINDS, case


def canvas(rig, handle=None):
    for pid in rig.job.members():
        for hwnd in widget_windows(pid):
            if handle is None or monitor_from_window(hwnd, 2) == handle:
                return hwnd, pid
    return None


def placement(rig, identifier):
    return next(row for row in rig.state()['desktopWidgets'] if row['id'] == identifier)


def layout(display, x=48, y=96):
    return {'display': display, 'x': x, 'y': y}


def click_drag(hwnd, start, end, wait_for_drop):
    set_pos = api(user, 'SetCursorPos', w.BOOL, c.c_int, c.c_int)
    get_pos = api(user, 'GetCursorPos', w.BOOL, c.POINTER(w.POINT))
    mouse = api(user, 'mouse_event', None, w.DWORD, w.DWORD, w.DWORD, w.DWORD, c.c_size_t)
    previous = w.POINT()
    require(get_pos(c.byref(previous)), 'Cannot read cursor position')
    try:
        require(set_pos(*start), 'Cannot reach widget drag start')
        require(at_point(w.POINT(*start)) == hwnd, 'Drag start is covered by a different window')
        mouse(2, 0, 0, 0, 0)
        try:
            for step in range(1, 13):
                point = tuple(round(a + (b - a) * step / 12) for a, b in zip(start, end))
                require(set_pos(*point), 'Cannot move drag cursor')
                time.sleep(0.035)
        finally:
            mouse(4, 0, 0, 0, 0)
        return wait_for_drop()
    finally:
        set_pos(previous.x, previous.y)


def center_of(rectangle):
    return ((rectangle.left + rectangle.right) // 2, (rectangle.top + rectangle.bottom) // 2)


def physical_position(display, x, y):
    origin = display.work
    return origin.left + x, origin.top + y


def monitor_map():
    callback_type = c.WINFUNCTYPE(w.BOOL, w.HANDLE, w.HDC, c.POINTER(w.RECT), w.LPARAM)
    found = {}

    @callback_type
    def collect(handle, *_):
        found[monitor(handle).device.casefold()] = handle
        return True

    enumerate_monitors = api(user, 'EnumDisplayMonitors', w.BOOL, w.HDC, c.POINTER(w.RECT), callback_type, w.LPARAM)
    require(enumerate_monitors(None, None, collect, 0), 'Monitor enumeration failed')
    return found


@case('island-display-fallback', 'core desktop', 'Issue 16 primary geometry, missing-ID fallback and restart')
def display_fallback(_, rig):
    rig.seed(WidgetSystemEnabled=True)
    rig.launch('--expanded')
    rig.drawn()
    primary = monitor_from_point(w.POINT(0, 0), 1)
    require(monitor(primary).flags & 1, 'MonitorFromPoint did not resolve primary')
    initial = rect(rig.island())
    info = monitor(primary)
    center = (initial[0] + initial[2]) / 2
    require(
        abs(center - (info.work.left + info.work.right) / 2) <= 2,
        f'Island is not centered in primary work area: {initial}',
    )
    rig.native_capture('primary')
    missing = 'DotIsle-E2E-Disconnected-Display'
    rig.setting('Display', missing)
    position = layout(missing)
    identifier = rig.ok('widgetAdd', {'kind': 'note', 'displayPosition': position})['id']
    require(placement(rig, identifier)['displayPosition'] == position, 'Missing monitor coordinates not retained')
    for generation in range(2):
        if generation:
            rig.quit()
            rig.launch('--expanded')
        require(monitor_from_window(rig.island(), 2) == primary, 'Island did not fall back to primary')
        hwnd, pid = wait(lambda: canvas(rig, primary), 'primary widget canvas fallback', 15)
        scale = dpi_for_window(hwnd) / 96
        x, y = physical_position(info, round(100 * scale), round(145 * scale))
        wait(lambda: widget_coverage(pid, [(x, y)])[0], 'fallback widget region', 10)
        require(
            read(rig.data / 'desktop-widgets.json')[0]['displayPosition'] == position,
            'Fallback overwrote the intended monitor ID',
        )
    rig.native_capture('missing-monitor-restarted')
    return {'initialBounds': initial, 'primaryDevice': info.device, 'preserved': position}


@case(
    'secondary-monitor-drag',
    'core desktop widgets',
    'Issue 16 secondary placement, real drag and restart',
    method='release / geometry fixture on single screen',
)
def secondary(_, rig):
    rig.seed(WidgetSystemEnabled=True)
    state = rig.launch('--expanded')
    screens = state['displays']
    primary = next(s for s in screens if s['primary'])
    target = next((s for s in screens if not s['primary']), None)
    if target is None:
        # Existing geometry fixtures exercise negative coordinates and mixed DPI;
        # a fabricated ID only exercises persisted position and real fallback above.
        from source_cases import cargo

        cargo(
            rig,
            'allegro',
            'cross_screen_drag_keeps_the_grip_and_uses_the_destination_work_area',
            'display-geometry.log',
        )
        return {'mode': 'simulated geometry', 'activeDisplays': len(screens)}
    handles = monitor_map()
    primary_handle = handles[primary['device'].casefold()]
    target_handle = handles[target['device'].casefold()]
    rig.setting('Display', target['id'])
    wait(lambda: monitor_from_window(rig.island(), 2) == target_handle, 'island on secondary', 12)
    identifier = rig.ok('widgetAdd', {'kind': 'note', 'size': 'small', 'displayPosition': layout(primary['id'])})['id']
    hwnd, _ = wait(lambda: canvas(rig, primary_handle), 'widget on primary', 12)
    scale = dpi_for_window(hwnd) / 96
    start = physical_position(monitor(primary_handle), round(110 * scale), round(125 * scale))
    end = center_of(monitor(target_handle).work)

    def wait_for_drop():
        return wait(
            lambda: next(
                (
                    r['displayPosition']
                    for r in read(rig.data / 'desktop-widgets.json')
                    if r['id'] == identifier and r.get('displayPosition', {}).get('display') == target['id']
                ),
                None,
            ),
            'cross-display placement saved',
            12,
        )

    persisted = click_drag(hwnd, start, end, wait_for_drop)
    rig.native_capture('secondary')
    rig.quit()
    rig.launch('--expanded')
    wait(lambda: canvas(rig, target_handle), 'widget restored to secondary', 12)
    require(monitor_from_window(rig.island(), 2) == target_handle, 'Island restored to wrong monitor')
    require(placement(rig, identifier)['displayPosition'] == persisted, 'Drag coordinates did not survive restart')
    rig.native_capture('secondary-restarted')
    return {'mode': 'real attached display', 'position': persisted, 'dpi': target['dpi']}


@case('widget-registration', 'widgets desktop', '26 built-in kinds registered via the production pipe')
def all_widgets(_, rig):
    rig.seed(WidgetSystemEnabled=True)
    rig.launch()
    ids = []
    for kind in KINDS:
        item = rig.ok('widgetAdd', {'kind': kind, 'hidden': True})
        ids.append(item['id'])
        require(placement(rig, item['id'])['kind'] == kind, f'{kind} not registered')
        rig.ok('widgetRemove', {'id': item['id']})
    require(not rig.state()['desktopWidgets'] and len(set(ids)) == len(KINDS), 'Widget registration leaked placements')
    return {'builtinKinds': KINDS}


@case('widget-desktop-lifecycle', 'widgets desktop', 'Live host, resize, deletion and extension shutdown')
def widget_lifecycle(_, rig):
    rig.seed(WidgetSystemEnabled=True)
    state = rig.launch()
    primary = next(row for row in state['displays'] if row['primary'])
    identifier = rig.ok('widgetAdd', {'kind': 'note', 'size': 'small', 'displayPosition': layout(primary['id'])})['id']
    hwnd, pid = wait(lambda: canvas(rig), 'visible desktop host', 15)
    info = monitor(monitor_from_window(hwnd, 2))
    scale = dpi_for_window(hwnd) / 96
    points = [physical_position(info, round(x * scale), round(150 * scale)) for x in (110, 320)]
    wait(lambda: widget_coverage(pid, points) == [True, False], '176 DIP card region', 12)
    rig.ok('widgetUpdate', {'id': identifier, 'size': 'large'})
    wait(lambda: widget_coverage(pid, points) == [True, True], '368 DIP resized card region', 12)
    rig.ok('widgetRemove', {'id': identifier})
    wait(lambda: not canvas(rig), 'no widget canvas after deleting last placement', 15)
    recovered = rig.ok('widgetAdd', {'kind': 'note'})['id']
    wait(lambda: canvas(rig), 'host after new placement', 12)
    rig.ok('extensionSetEnabled', {'id': 'widgets', 'enabled': False})
    wait(lambda: not canvas(rig), 'no desktop canvas after widget extension disabled', 15)
    require(
        not rig.state()['desktopWidgets'] and not rig.request('widgetAdd', {'kind': 'clock'})['success'],
        'Widget runtime accepted changes while disabled',
    )
    rig.ok('extensionSetEnabled', {'id': 'widgets', 'enabled': True})
    require(placement(rig, recovered)['kind'] == 'note', 'Widget data not restored')
    wait(lambda: canvas(rig), 'canvas restored after enable', 12)
    return {'gridDIP': [176, 368], 'desktopHostEnabledRestored': True}


@case('widget-live-drag', 'widgets desktop', 'Physical on-screen drag persists in the native widget store')
def widget_drag(_, rig):
    rig.seed(WidgetSystemEnabled=True)
    state = rig.launch()
    primary = next(row for row in state['displays'] if row['primary'])
    position = layout(primary['id'], 360, 255)
    identifier = rig.ok('widgetAdd', {'kind': 'clock', 'size': 'small', 'displayPosition': position})['id']
    hwnd, pid = wait(lambda: canvas(rig), 'visible desktop canvas', 15)
    info = monitor(monitor_from_window(hwnd, 2))
    scale = dpi_for_window(hwnd) / 96
    start = physical_position(info, round(420 * scale), round(300 * scale))
    end = physical_position(info, round(540 * scale), round(353 * scale))
    wait(lambda: widget_coverage(pid, [start])[0], 'card drag region', 12)
    bring_forward(hwnd)

    def wait_for_drop():
        return wait(
            lambda: next(
                (
                    r['displayPosition']
                    for r in read(rig.data / 'desktop-widgets.json')
                    if r['id'] == identifier and r.get('displayPosition') != position
                ),
                None,
            ),
            'drag landed in desktop-widgets.json',
            12,
        )

    saved = click_drag(hwnd, start, end, wait_for_drop)
    require(
        saved['display'] == primary['id'] and saved['x'] > position['x'],
        f'Drag moved to the wrong destination: {position!r} -> {saved!r}',
    )
    return {'before': position, 'after': saved}


def bring_forward(hwnd):
    set_position = api(user, 'SetWindowPos', w.BOOL, w.HWND, w.HWND, c.c_int, c.c_int, c.c_int, c.c_int, w.UINT)
    require(set_position(hwnd, w.HWND(-1), 0, 0, 0, 0, 0x13), 'Cannot raise isolated widget canvas')


@case('application-folder-formats', 'widgets desktop center', 'Live PNG, JPEG, BMP, ICO, missing file and 4/9 layouts')
def folder_formats(_, rig):
    from PIL import ImageDraw, ImageGrab

    colors = {'png': (244, 9, 14), 'jpeg': (12, 231, 30), 'bmp': (23, 16, 238), 'ico': (241, 28, 209)}
    items = []
    for name, rgb in colors.items():
        file = rig.scratch / f'icon.{name}'
        image = Image.new('RGB', (96, 96), (16, 16, 16))
        ImageDraw.Draw(image).rectangle((4, 4, 91, 91), fill=rgb)
        if name == 'ico':
            image.convert('RGBA').save(file, sizes=[(96, 96)])
        else:
            image.save(file)
        items.append(f'{name}|{rig.scratch / "unlaunched.exe"}|{file}')
    items += [
        f'Missing|{rig.scratch / "missing.exe"}|{rig.scratch / "missing.png"}',
        f'Initial|{rig.scratch / "initial.exe"}',
    ]
    rig.seed(WidgetSystemEnabled=True)
    state = rig.launch()
    primary = next(row for row in state['displays'] if row['primary'])
    x, y = 360, 255
    config = {'caption': '4', 'items': items}
    identifier = rig.ok(
        'widgetAdd',
        {
            'kind': 'appFolder',
            'size': 'small',
            'material': 'solidLight',
            'displayPosition': layout(primary['id'], x, y),
            'config': config,
        },
    )['id']
    hwnd, pid = wait(lambda: canvas(rig), 'application folder canvas', 15)
    info = monitor(monitor_from_window(hwnd, 2))
    scale = dpi_for_window(hwnd) / 96
    left, top = physical_position(info, round((x + 19) * scale), round((y + 19) * scale))
    right, bottom = physical_position(info, round((x + 157) * scale), round((y + 157) * scale))
    points = [(left, top), (right - 1, top), (left, bottom - 1), (right - 1, bottom - 1)]
    wait(lambda: all(widget_coverage(pid, points)), 'folder region', 12)
    bring_forward(hwnd)

    def grab(name):
        require(all(at_point(w.POINT(*point)) == hwnd for point in points), 'Application folder crop is occluded')
        image = ImageGrab.grab(bbox=(left, top, right, bottom), all_screens=True).convert('RGB')
        image.save(rig.evidence / f'{name}.png')
        return image

    def counts(image):
        hist = image.getcolors(image.width * image.height)
        return {
            name: sum(n for n, p in hist if max(abs(a - b) for a, b in zip(p, rgb)) < 22)
            for name, rgb in colors.items()
        }

    def painted(name, previous=None):
        image = grab(name)
        if all(n >= 10 for n in counts(image).values()) and (
            previous is None or ImageChops.difference(previous, image).getbbox()
        ):
            return image
        return None

    four = wait(lambda: painted('four'), 'all four actual custom icon formats', 12)
    config['caption'] = '9'
    rig.ok('widgetUpdate', {'id': identifier, 'config': config})
    nine = wait(lambda: painted('nine', four), '9-cell folder relayout', 10)
    require(placement(rig, identifier)['config']['items'] == items, 'Explicit icon path did not persist')
    return {'fourIconPixels': counts(four), 'nineIconPixels': counts(nine), 'modes': [4, 9]}


@case('packaged-renderers', 'desktop center themes', 'Shipped Go verification and 162 desktop render captures')
def packaged_renderers(_, rig):
    destination = rig.evidence / 'capture'
    proc = rig.spawn('LyricIsland.Center.exe', ['--verify', destination], 'verify.log')
    require(proc.wait(timeout=180) == 0, f'Packaged --verify exited {proc.returncode}')
    for sub in ('', 'control-center', 'desktop'):
        require(read(destination / sub / 'report.json')['success'], f'{sub} verify failed')
    captures = read(destination / 'desktop/report.json')['captures']
    require(
        len(captures) == 162 and len({row['file'] for row in captures}) == 162, 'Expected 27 kinds × 3 sizes × 2 themes'
    )
    for row in captures:
        image = check_png(destination / 'desktop' / row['file'])
        require(image.size == (row['width'], row['height']), row)
    return {'desktopPngs': len(captures), 'goViews': len(read(destination / 'control-center/coverage.json'))}


@case('center-search', 'center', 'Ctrl+K opens and closes the real Center command palette')
def search(_, rig):
    rig.seed(SettingsTheme='Light')
    rig.launch()
    hwnd = rig.route('island', 8)
    click(hwnd, 230, 69)  # Focus the MyGo content surface before sending real Windows keyboard input.
    time.sleep(0.5)
    before = capture(hwnd, rig.evidence / 'before.png')
    center_shortcut(hwnd, 0x4B, control=True)
    time.sleep(0.38)
    opened = capture(hwnd, rig.evidence / 'search-open.png')
    center_shortcut(hwnd, 0x4B, control=True)
    time.sleep(0.38)
    closed = capture(hwnd, rig.evidence / 'search-closed.png')
    require(before.size == opened.size == closed.size, 'Unexpected window resize')
    area = (int(before.width * 0.66), int(before.height * 0.08), int(before.width * 0.985), int(before.height * 0.36))
    delta = lambda a, b: sum(ImageChops.difference(a.crop(area), b.crop(area)).convert('L').histogram()[20:])
    changed, remaining = delta(before, opened), delta(before, closed)
    require(changed > 1000 and remaining < changed / 4, f'Palette did not open/close: {changed}, {remaining}')
    return {'openedChangedPixels': changed, 'closedChangedPixels': remaining}
