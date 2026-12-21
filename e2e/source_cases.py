"""[Category C · 本地手动专项脚本] Run existing offscreen / geometry Go fixtures (requires local Go toolchain & Pillow)."""

import os
import shutil
from pathlib import Path

from rig import ROOT, check_png, read, require
from scenarios import case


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
