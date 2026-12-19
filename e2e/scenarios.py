"""Release scenarios and their declared coverage."""

import hashlib
import shutil
import stat
import subprocess
import time
import zipfile
from dataclasses import dataclass
from pathlib import Path

import tomllib
from PIL import ImageChops
from rig import ROOT, capture, close_window, owner, read, rect, require, write

MODULES = (
    'automation',
    'core',
    'desktop',
    'devices',
    'focus',
    'glow',
    'history',
    'lyrics',
    'music',
    'notifications',
    'osd',
    'sound',
    'themes',
    'todos',
    'widgets',
)
KINDS = (
    'clock',
    'calendar',
    'todos',
    'focus',
    'music',
    'system',
    'note',
    'anniversary',
    'weather',
    'today',
    'battery',
    'storage',
    'worldClock',
    'launcher',
    'focusStats',
    'wireless',
    'schedule',
    'screenTime',
    'photoFrame',
    'dropzone',
    'systemPro',
    'analogClock',
    'activityRings',
    'quickDock',
    'quote',
    'appFolder',
)
CASES = []


@dataclass(frozen=True)
class Release:
    directory: Path
    version: str

    @property
    def runtime(self):
        return self.directory / f'DotIsle-{self.version}'

    @property
    def zip(self):
        return self.directory / f'LyricIsland-{self.version}-Portable.zip'

    @property
    def seven(self):
        return self.directory / f'DotIsle-{self.version}-Portable.7z'


@dataclass(frozen=True)
class Case:
    name: str
    modules: tuple
    features: str
    method: str
    runtime: bool
    run: object


def case(name, modules, features, *, method='release', runtime=True):
    def register(function):
        CASES.append(Case(name, tuple(modules.split()), features, method, runtime, function))
        return function

    return register


def sha(path):
    with path.open('rb') as stream:
        return hashlib.file_digest(stream, 'sha256').hexdigest()


def module_version(module, bundle_version):
    crate = 'lyric-native' if module == 'core' else f'dotisle-{module}'
    manifest = ROOT / 'Rust/crates' / crate / 'Cargo.toml'
    version = tomllib.loads(manifest.read_text(encoding='utf-8'))['package']['version']
    return bundle_version if version == {'workspace': True} else version


def inventory(directory, version):
    path = directory / 'Assets/RuntimeFiles.json'
    manifest = read(path)
    require(manifest['version'] == version, 'RuntimeFiles version mismatch')
    expected = manifest['files'] | {'Assets/RuntimeFiles.json': sha(path)}
    actual = {}
    for item in directory.rglob('*'):
        require(
            not item.is_symlink() and not getattr(item, 'is_junction', lambda: False)(),
            f'Reparse point in runtime: {item.name}',
        )
        if not item.is_file():
            continue
        relative = item.relative_to(directory)
        forbidden = {
            'data',
            'logs',
            'outputs',
            'figma-ref',
            'target',
            'tests',
            '.git',
            '.env',
            'settings.json',
            'desktop-widgets.json',
            'consent.json',
            'preferences.json',
        }
        require(
            not (set(p.casefold() for p in relative.parts) & forbidden)
            and item.suffix.lower() not in {'.log', '.key', '.pem', '.p12', '.pfx', '.dpapi', '.db', '.pyc'},
            f'Unexpected private or test content: {relative}',
        )
        actual[relative.as_posix()] = sha(item)
    require(actual == expected, f'RuntimeFiles inventory mismatch: {set(actual) ^ set(expected)}')
    require(
        {p.name for p in directory.glob('dotisle_*.dll')} == {f'dotisle_{m}.dll' for m in MODULES},
        'Unexpected DLL inventory',
    )
    return actual


def safe_entry(name, root):
    # Windows aliases trailing separators and spaces. Reject alternate spellings before extraction.
    pieces = name.rstrip('/').split('/')
    return pieces[0] == root and all(
        piece and piece not in ('.', '..') and piece == piece.rstrip(' .') and ':' not in piece and chr(92) not in piece
        for piece in pieces
    )


def extract_zip(release, target):
    root = f'LyricIsland-{release.version}'
    with zipfile.ZipFile(release.zip) as archive:
        entries = archive.infolist()
        names = [entry.filename.casefold() for entry in entries]
        require(len(names) == len(set(names)), 'Duplicate ZIP paths')
        for entry in entries:
            require(
                safe_entry(entry.filename, root) and not stat.S_ISLNK(entry.external_attr >> 16),
                f'Unsafe ZIP path: {entry.filename}',
            )
        archive.extractall(target)
    return target / root


@case('package-integrity', 'packaging', 'ZIP + 7z digests, extraction and exact runtime inventory', runtime=False)
def package(release, rig):
    manifest = release.directory / f'DotIsle-{release.version}-SHA256.txt'
    checks = {}
    for line in manifest.read_text(encoding='utf-8-sig').splitlines():
        digest, name = line.split(maxsplit=1)
        require(name == Path(name).name and name not in checks, f'Invalid checksum entry {name}')
        checks[name] = sha(release.directory / name)
        require(checks[name] == digest.lower(), f'Hash mismatch for {name}')
    require({release.zip.name, release.seven.name} <= checks.keys(), 'Both archives need SHA-256 entries')
    older = release.directory / f'LyricIsland-{release.version}-SHA256.txt'
    require(
        older.read_text(encoding='utf-8-sig').split() == [checks[release.zip.name], release.zip.name],
        'ZIP compatibility checksum mismatch',
    )
    expected = inventory(release.runtime, release.version)
    expanded = extract_zip(release, rig.scratch)
    require(inventory(expanded, release.version) == expected, 'ZIP differs from the runtime directory')
    seven = rig.scratch / 'seven'
    seven.mkdir()
    # Windows 11 ships bsdtar with 7z support. Validate names before extracting.
    tar = shutil.which('tar.exe')
    require(tar is not None, 'Windows tar.exe is required for the 7z check')
    listing = subprocess.check_output([tar, '-tf', str(release.seven)], timeout=30, encoding='utf-8')
    require(all(safe_entry(n, release.runtime.name) for n in listing.splitlines()), 'Unsafe 7z paths')
    names = [n for n in listing.splitlines() if not n.endswith('/')]
    require(
        sorted(names) == sorted(f'{release.runtime.name}/{p}' for p in expected),
        '7z file listing differs from RuntimeFiles',
    )
    subprocess.run([tar, '-xf', str(release.seven), '-C', str(seven)], timeout=45, check=True)
    require(inventory(seven / release.runtime.name, release.version) == expected, '7z content differs from ZIP')
    write(rig.evidence / 'inventory.json', expected)
    return {'filesPerArchive': len(expected), 'sha256': checks}


def installed_smoke(release, rig):
    rig.seed()
    rig.launch('--expanded')
    state = rig.drawn()
    require(state['version'] == state['bundleVersion'] == release.version, 'Host / package version mismatch')
    require(state['moduleReady'] and not state['lastError'], 'Host failed to initialize')
    bounds = rect(rig.island())
    require(bounds[2] > bounds[0] and bounds[3] > bounds[1], f'Bad island geometry {bounds}')
    rig.native_capture('island')
    hwnd = rig.route('overview', 7)
    time.sleep(0.4)
    image = capture(hwnd, rig.evidence / 'center.png')
    require(image.width > 700 and image.height > 400, 'Go center window too small')
    code = close_window(hwnd, owner(hwnd))
    require(code == 35, f'Expected clean managed Center exit 35, got {code}')
    rig.quit()
    return {
        'version': state['version'],
        'islandBounds': bounds,
        'centerExit': code,
        'islandExit': rig.process.returncode,
        'centerPixels': image.size,
    }


@case('startup-directory', 'core center', 'Portable directory startup and native window lifecycle')
def startup_dir(release, rig):
    return installed_smoke(release, rig)


@case('startup-zip', 'packaging core center', 'Launch both executables from freshly extracted ZIP', runtime=False)
def startup_zip(release, rig):
    extract_zip(release, rig.scratch).rename(rig.runtime)
    return installed_smoke(release, rig)


@case('updater-offline-rollback', 'updater packaging', 'Shipped updater self-test, rollback and user-data preservation')
def updater(_, rig):
    report = rig.evidence / 'updater.json'
    process = rig.spawn('LyricIsland.Updater.exe', ['--self-test', report], 'updater.log')
    require(process.wait(timeout=45) == 0, f'Updater self-test exited {process.returncode}')
    data = read(report)
    keys = (
        'success',
        'rollback',
        'preservesData',
        'packageInventory',
        'removedComponent',
        'preservesModifiedComponent',
        'rejectsCorruptMissingExtraAliasAndWrongVersion',
    )
    require(all(data.get(key) is True for key in keys), data)
    return data


@case('center-routes-themes', 'center themes', 'Native navigation and light/dark presentation')
def center_routes(_, rig):
    rig.seed(WidgetSystemEnabled=True, SettingsTheme='Light')
    rig.launch()
    verified = []
    for page, number in [
        ('overview', 7),
        ('island', 8),
        ('todos', 9),
        ('widgets', 1),
        ('notifications', 4),
        ('plugins', 6),
        ('music', 5),
        ('extensions', 5),
    ]:
        hwnd = rig.route(page, number)
        time.sleep(0.32)
        capture(hwnd, rig.evidence / f'{page}-light.png')
        verified.append(page)
    hwnd = rig.route('overview', 7)
    time.sleep(0.4)
    light = capture(hwnd, rig.evidence / 'overview-light.png')
    rig.setting('SettingsTheme', 'Dark')
    time.sleep(1)
    dark = capture(hwnd, rig.evidence / 'overview-dark.png')
    require(light.size == dark.size and ImageChops.difference(light, dark).getbbox(), 'Theme did not repaint')
    return {'routes': verified, 'themes': ['Light', 'Dark']}


@case('modules-ready', ' '.join(MODULES), 'Each packaged DLL is mapped and reports matching version')
def modules(release, rig):
    from verify_unified_center import Module, snapshot

    rig.seed(WidgetSystemEnabled=True)
    state = rig.launch()
    versions = {m: module_version(m, release.version) for m in MODULES}
    require(state['moduleReady'] and not state['moduleErrors'], state['moduleErrors'])
    require(state['moduleVersions'] == versions, state['moduleVersions'])
    loaded = {m['name'].lower() for m in snapshot(0x18, rig.process.pid, Module, 'Module32')}
    require({f'dotisle_{m}.dll' for m in MODULES} <= loaded, 'Module versions without mapped DLL')
    return {'versions': versions, 'moduleErrors': state['moduleErrors']}


@case('bad-module-contained', 'core focus todos', 'Invalid focus DLL in private copy and recovery')
def bad_module(_, rig):
    path = rig.runtime / 'dotisle_focus.dll'
    original = path.read_bytes()
    path.write_bytes(b'DotIsle synthetic invalid PE')
    rig.seed()
    state = rig.launch()
    require(
        'focus' not in state['moduleVersions'] and any(k.startswith('focus.') for k in state['moduleErrors']),
        state['moduleErrors'],
    )
    todo = rig.ok('todoSave', {'title': 'E2E unaffected todo', 'date': '2099-01-01', 'time': '09:00'})
    require(any(t['title'] == 'E2E unaffected todo' for t in rig.state()['todos']), 'Unrelated service stopped')
    updater = rig.request('prepareUpdateExit')
    write(rig.evidence / 'update-exit-with-bad-focus.json', updater)
    if not updater.get('success'):
        rig.ok('exit')
    require(rig.process.wait(timeout=12) == 0, 'Island crashed during bad module shutdown')
    path.write_bytes(original)
    recovered = rig.launch()
    require(
        recovered['moduleReady'] and recovered['moduleVersions'].get('focus') == module_version('focus', rig.version),
        recovered['moduleErrors'],
    )
    write(
        rig.evidence / 'module-recovery.json',
        {
            'missingBefore': 'focus' not in state['moduleVersions'],
            'unaffectedTodoSaved': todo['success'],
            'normalExitCode': 0,
            'readyWithOriginalDll': recovered['moduleReady'],
            'restoredVersion': recovered['moduleVersions']['focus'],
        },
    )
    require(updater.get('success'), 'Invalid focus DLL blocks the prepareUpdateExit shutdown path')
    return {'initialErrors': state['moduleErrors'], 'unaffectedTodoSaved': todo['success'], 'recovered': True}


@case(
    'module-stage-rejects-bad-dll',
    'core focus updater',
    'Module management rejects invalid image and mismatched module ID',
)
def module_stage(_, rig):
    from verify_modules import stage

    rig.seed()
    rig.launch()
    baseline = sha(rig.runtime / 'dotisle_focus.dll')
    bad = rig.scratch / 'invalid.dll'
    bad.write_bytes(b'DotIsle synthetic invalid PE')
    errors = []
    for source in (bad, rig.runtime / 'dotisle_themes.dll'):
        status = stage(rig, source, expected=False)['moduleManagement']
        require(status['phase'] == 'failed' and sha(rig.runtime / 'dotisle_focus.dll') == baseline, status)
        errors.append(status.get('message'))
        rig.ok('moduleCancel')
    return {'rejected': errors, 'focusDigest': baseline}


@case('settings-restart', 'core widgets storage', 'Settings and desktop placements round trip and survive restart')
def settings_restart(_, rig):
    rig.seed(WidgetSystemEnabled=True)
    rig.launch()
    rig.setting('MusicExpandedLayout', 'SideBySide')
    rig.setting('OffsetMilliseconds', -300)
    identifier = rig.ok('widgetAdd', {'kind': 'note', 'config': {'text': 'Synthetic settings fixture'}})['id']
    path = rig.data / 'desktop-widgets.json'
    expected = read(path)
    require(expected[0]['id'] == identifier, 'Placement not saved')
    rig.quit()
    state = rig.launch()
    require(
        state['settings']['MusicExpandedLayout'] == 'SideBySide'
        and state['settings']['OffsetMilliseconds'] == -300
        and state['desktopWidgets'] == expected,
        'Settings or placements lost across restart',
    )
    return {'placement': identifier, 'offsetMs': -300, 'layout': 'SideBySide'}


@case(
    'settings-corrupt-recovery', 'core widgets storage', 'Corrupt settings and placements, default fallback and repair'
)
def corrupt_settings(_, rig):
    rig.seed()
    (rig.data / 'settings.json').write_bytes(b'{ malformed fixture')
    (rig.data / 'desktop-widgets.json').write_bytes(b'[ malformed fixture')
    # Test pipe and sandboxed APPDATA still isolate first-run defaults.
    state = rig.launch()
    require(
        state['settings']['MusicExpandedLayout'] == 'Console' and state['settings']['Display'] == '',
        'Expected default appearance and primary display',
    )
    require(state['desktopWidgets'] == [], 'Corrupt widget file created phantom placements')
    rig.setting('SettingsTheme', 'Dark')
    path = rig.data / 'desktop-widgets.json'
    result = rig.request('widgetAdd', {'kind': 'note'})
    require(
        not result['success'] and path.read_bytes() == b'[ malformed fixture',
        'Corrupt placements must be preserved and writes rejected',
    )
    rig.quit()
    path.rename(rig.scratch / 'corrupt-placements.saved')
    rig.launch()
    added = rig.ok('widgetAdd', {'kind': 'note'})['id']
    require(read(path)[0]['id'] == added, 'Missing placement file did not recover')
    return {'fallback': 'Console, primary display, empty widgets', 'repairAfterBackup': added}
