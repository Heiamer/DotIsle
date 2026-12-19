"""Run existing offscreen / geometry fixtures where release hooks are absent."""

import os
import re
import shutil
from pathlib import Path

from PIL import ImageChops
from rig import ROOT, check_png, read, require
from scenarios import KINDS, case


def cargo(rig, package, test, log, *, ignored=False, env=None, example=False):
    dlltool = os.environ.get('DOTISLE_DLLTOOL') or shutil.which('llvm-dlltool') or shutil.which('dlltool.exe')
    gcc = os.environ.get('DOTISLE_CC') or shutil.which('gcc.exe')
    require(dlltool, 'Rust source fixtures require the GNU dlltool or LLVM llvm-dlltool')
    # Build cache may be shared, fixture data and child processes are case-local.
    settings = {
        k: os.environ[k]
        for k in ('DOTISLE_RUST_TOOLCHAIN', 'DOTISLE_AR', 'DOTISLE_TARGET_DIR', 'DOTISLE_ZIG')
        if k in os.environ
    }
    settings.setdefault('DOTISLE_TARGET_DIR', str(Path(os.environ['TEMP']) / 'dotisle-e2e-cargo'))
    if gcc:
        settings['DOTISLE_CC'] = gcc
    settings.update(DOTISLE_DLLTOOL=dlltool, DOTISLE_MODULE_DIR=str(rig.runtime), CARGO_NET_OFFLINE='true')
    command = [
        '-NoProfile',
        '-ExecutionPolicy',
        'Bypass',
        '-File',
        ROOT / 'tools/li-cargo.ps1',
        'build' if example else 'test',
        '--offline',
        '--release',
        '--locked',
        '-p',
        package,
    ]
    command.extend(['--example', test] if example else ['--lib', test, '--', '--nocapture'])
    if ignored:
        command.append('--ignored')
    proc = rig.spawn_command('powershell.exe', command, log, ROOT, settings | (env or {}))
    exit_status = proc.wait(timeout=600)
    require(exit_status == 0, f'Rust fixture {test} failed ({exit_status}), see {log}')
    if example:
        return Path(settings['DOTISLE_TARGET_DIR']) / 'release/examples' / f'{test}.exe'
    text = (rig.evidence / log).read_text(encoding='utf-8', errors='replace')
    require(re.search(r'test result: ok[.] [1-9][0-9]* passed', text), f'No Rust cases ran: {test}')


def go(rig, test, env):
    root = ROOT / 'Go/settings-center'
    module = rig.scratch / 'mygo' / 'center.mod'
    settings = {
        'GOTOOLCHAIN': 'local',
        'GOPROXY': 'off',
        'GOSUMDB': 'off',
        'GOCACHE': os.environ.get('GOCACHE', str(Path(os.environ['TEMP']) / 'DotIsle-go-build')),
    }
    tool = Path(os.environ.get('DOTISLE_GO_BIN', '')) / 'go.exe'
    go_binary = str(tool) if tool.is_file() else shutil.which('go.exe')
    require(go_binary, 'Go source fixtures require a locally installed Go toolchain')
    stages = [
        ['run', './cmd/mygo-patch', '-out', module],
        [
            'test',
            f'-modfile={module}',
            '-tags=dotisle_mygo_fontfile',
            '-count=1',
            '-v',
            '-timeout=90s',
            './ui',
            '-run',
            test,
        ],
    ]
    for stage in stages:
        proc = rig.spawn_command(go_binary, stage, 'go-fixtures.log', root, settings | env)
        require(proc.wait(timeout=180) == 0, 'Go fixture failed, see go-fixtures.log')
    log = (rig.evidence / 'go-fixtures.log').read_text(encoding='utf-8', errors='replace')
    require('--- PASS:' in log, 'No Go fixture assertions ran')


@case(
    'macos27-solid-materials',
    'desktop widgets themes',
    'All 54 named macOS27 variants and 176/368 DIP grid',
    method='existing Rust GPU capture',
)
def materials(_, rig):
    cargo(
        rig,
        'dotisle-desktop',
        'gpu_captures_a4_reference_variants',
        'gpu.log',
        ignored=True,
        env={'DOTISLE_A4_EVIDENCE': str(rig.evidence), 'DOTISLE_MACOS27_EVIDENCE': '1'},
    )
    rows = read(rig.evidence / 'macos27-manifest.json')
    expected = {(kind, material) for kind in KINDS for material in ('solidDark', 'solidLight')}
    require(
        len(rows) == 54 and {(row['kind'][0].lower() + row['kind'][1:], row['material']) for row in rows} == expected,
        'Wrong Kind × material coverage',
    )
    groups = {}
    for item in rows:
        image = check_png(rig.evidence / item['file'])
        require(image.size == (176 if item['size'] == 'Small' else 368, 176), item)
        groups.setdefault((item['kind'], item['size']), []).append(image)
    require(
        all(len(pair) == 2 and ImageChops.difference(*pair).getbbox() for pair in groups.values()),
        'Dark and light images must be distinct for each variant',
    )
    return {'pngs': 54, 'kindSizePairs': len(groups), 'renderMethod': 'source GPU hook, packaged supporting DLLs'}


@case(
    'application-folder-gpu',
    'desktop widgets',
    'Exe/LNK icons, explicit icon precedence, fallback, 4/9 capture',
    method='existing Rust GPU capture',
)
def folder_gpu(_, rig):
    cargo(
        rig,
        'dotisle-desktop',
        'app_folder_gpu_captures_real_icons_in_both_layouts',
        'app-folder-gpu.log',
        ignored=True,
        env={'DOTISLE_APPFOLDER_EVIDENCE': str(rig.evidence)},
    )
    for name, size in [('appfolder-four-100.png', 176), ('appfolder-nine-200.png', 352)]:
        require(check_png(rig.evidence / name).size == (size, size), name)
    return {'modes': ['4 @ 96 DPI', '9 @ 192 DPI'], 'source': 'existing GPU icon pixel assertions'}


@case(
    'center-brand-dialogs',
    'center notifications automation widgets',
    'Sidebar brand text removed and notification / warning / editor captures',
    method='existing MyGo fixture',
)
def dialogs(_, rig):
    shell = rig.evidence / 'shell'
    layouts = rig.evidence / 'dialogs'
    go(
        rig,
        '^(TestShell60Captures|TestNotificationDialogCaptures|TestExtensionManagementNavigation|TestMailExtensionCancelsAndClearsSession)$',
        {'DOTISLE_DESIGN_CAPTURE_60': str(shell), 'DOTISLE_NOTIFICATION_DIALOG_CAPTURE': str(layouts)},
    )
    for theme in ('light', 'dark'):
        path = shell / f'B-overview-{theme}'
        texts = read(path.with_suffix('.texts.json'))
        require('点屿' not in {line.strip() for line in texts}, 'Old standalone brand wordmark visible')
        check_png(path.with_suffix('.png'))
    expected = {
        'notification-list',
        'application-notification-settings',
        'allowed-apps-editor',
        'blocked-apps-editor',
        'wechat-warning',
        'app-folder-editor',
        'app-reminder-editor',
    }
    for variant in expected:
        for theme in ('true', 'false'):
            check_png(layouts / f'{variant}-dark-{theme}.png')
    return {'dialogs': sorted(expected), 'themes': 2, 'standaloneBrandTextAbsent': True}
