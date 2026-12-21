"""[Category C · 本地手动专项脚本] Release service workflows exercised via isolated inputs and Pillow window captures."""

import base64
import os
import sqlite3
import threading
import time
import uuid
import wave
from contextlib import closing
from html import escape
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer
from pathlib import Path

from rig import capture, check_png, read, require, wait, write
from scenarios import case


def extension_enabled(s, extension):
    if extension == 'quota':
        return (s.get('AiQuotaMonitor') or {}).get('enabled', False)
    if extension == 'mail':
        return s['MailExtensionEnabled']
    if extension == 'widgets':
        return s['WidgetSystemEnabled']
    return (s.get('ReminderPlugins', {}).get(extension) or {}).get('enabled', False)


def extension_case(extension, number):
    def exercise(_, rig):
        from benchmark_idle_reminders import sample

        rig.seed()
        rig.launch()

        def toggle(value):
            rig.ok('extensionSetEnabled', {'id': extension, 'enabled': value})
            rig.until(lambda s: extension_enabled(s['settings'], extension) is value, f'{extension} applied')
            require(
                extension_enabled(read(rig.data / 'settings.json'), extension) is value,
                f'{extension} was not persisted',
            )

        toggle(True)
        hwnd = rig.route(extension, number)
        time.sleep(0.4)
        capture(hwnd, rig.evidence / 'enabled.png')
        enabled_memory = sample(rig.process)[1]
        toggle(False)
        hwnd = rig.route('overview', 7)
        time.sleep(0.4)
        disabled_memory = sample(rig.process)[1]
        capture(hwnd, rig.evidence / 'disabled-sidebar.png')
        trace = rig.temp / 'ui-trace.txt'
        before = trace.stat().st_size
        response = rig.request('settings', {'page': extension})
        if response['success']:
            rig.until(lambda s: not s['pendingPage'], 'disabled navigation was acknowledged')
        time.sleep(0.4)
        require(
            not any(
                line.endswith(f'page={number}') for line in trace.read_text(encoding='utf-8')[before:].splitlines()
            ),
            'Disabled extension page rendered',
        )
        rig.quit()
        require(not extension_enabled(rig.launch()['settings'], extension), 'Disabled state lost on restart')
        toggle(True)
        rig.quit()
        require(extension_enabled(rig.launch()['settings'], extension), 'Enabled state lost on restart')
        time.sleep(0.2)
        capture(rig.route(extension, number), rig.evidence / 'restored.png')
        return {
            'enabledDisabledReenabled': True,
            'disabledRouteBlocked': True,
            'restarts': 2,
            'islandPrivateBytes': {'enabled': enabled_memory, 'disabled': disabled_memory},
        }

    return exercise


for name, page, module in [
    ('quota', 10, 'core'),
    ('mail', 11, 'notifications'),
    ('hydration', 12, 'widgets'),
    ('sedentary', 13, 'widgets'),
    ('widgets', 1, 'desktop'),
]:
    case(f'extension-{name}', f'{module} center', f'{name} enable, disable, blocked route and persistence')(
        extension_case(name, page)
    )


@case('extension-quota-loopback', 'core center', 'Disable/re-enable active quota work on an ephemeral localhost port')
def quota_loopback(_, rig):
    from verify_relay_balance import seal

    seen = []
    source = uuid.uuid4().hex

    class Relay(BaseHTTPRequestHandler):
        def log_message(self, *_):
            pass

        def do_GET(self):
            seen.append(self.path)
            content = b'{"isValid":true,"mode":"unrestricted","balance":5,"unit":"USD"}'
            self.send_response(200)
            self.send_header('Content-Type', 'application/json')
            self.send_header('Content-Length', str(len(content)))
            self.end_headers()
            self.wfile.write(content)

    with ThreadingHTTPServer(('127.0.0.1', 0), Relay) as http:
        server = threading.Thread(target=http.serve_forever, daemon=True)
        server.start()
        site = f'http://127.0.0.1:{http.server_port}'
        try:
            rig.seed(
                AiQuotaSources=[{'id': source, 'provider': 'sub2api', 'site': site, 'name': 'DotIsle synthetic quota'}]
            )
            seal(
                rig.data / 'ai-quota' / f'{source}.dpapi',
                {'provider': 'sub2api', 'site': site, 'token': uuid.uuid4().hex},
            )
            rig.launch()
            rig.ok('aiQuotaRefresh')
            time.sleep(0.7)
            require(not seen, 'Disabled extension contacted loopback service')
            for _ in range(2):
                before = len(seen)
                rig.ok('extensionSetEnabled', {'id': 'quota', 'enabled': True})
                rig.ok('aiQuotaRefresh')
                rig.until(
                    lambda s: (
                        len(seen) > before
                        and not s['aiQuota']['pending']
                        and any(r['id'] == source for r in s['aiQuota']['readings'])
                    ),
                    'local quota response',
                    15,
                )
                rig.ok('extensionSetEnabled', {'id': 'quota', 'enabled': False})
                before = len(seen)
                rig.ok('aiQuotaRefresh')
                time.sleep(0.7)
                state = rig.state()['aiQuota']
                require(
                    len(seen) == before and not state['pending'] and not state['readings'],
                    'Quota work or retained readings survived disable',
                )
        finally:
            http.shutdown()
            server.join(timeout=3)
    return {'sampledRequests': len(seen), 'readsWhileDisabled': 0, 'disabledReadingsCleared': True}


@case('sound-local-selection', 'sound core', 'Select synthetic silent WAV, reject broken WAV and persist fallback')
def sounds(_, rig):
    wav = rig.scratch / 'silence.wav'
    with wave.open(str(wav), 'wb') as file:
        file.setparams((1, 2, 44100, 0, 'NONE', 'not compressed'))
        file.writeframes(bytes(8820))
    broken = rig.scratch / 'broken.wav'
    broken.write_bytes(b'Not PCM')
    rig.seed(NotificationVolume=0)
    rig.launch()
    rig.setting('NotificationSoundPath', str(wav))
    rig.ok('soundSelect', {'category': 'Notification', 'source': 'Custom'})
    require(rig.state()['settings']['NotificationSoundSource'] == 'Custom', 'Custom selection did not apply')
    rig.ok('soundPreview', {'category': 'Notification'})
    require(
        not rig.request('update', {'key': 'NotificationSoundPath', 'value': str(broken)})['success'],
        'Malformed WAV accepted',
    )
    rig.ok('soundSelect', {'category': 'Notification', 'source': 'Builtin', 'kind': 'Bell'})
    rig.quit()
    settings = rig.launch()['settings']
    require(
        settings['NotificationSound'] == 'Bell'
        and settings['NotificationSoundSource'] == 'Builtin'
        and settings['NotificationSoundPath'] == str(wav)
        and settings['NotificationVolume'] == 0,
        'Sound settings did not persist',
    )
    return {'custom': 'silent PCM', 'rejectedMalformedWav': True, 'builtinAfterRestart': 'Bell'}


@case(
    'notifications-sources-history',
    'notifications history center',
    'Private pipe and synthetic SQLite toasts, source icons, long text and persisted history',
)
def notification_history(_, rig):
    database = rig.scratch / 'notifications.db'
    sources = [
        str(Path(os.environ['SystemRoot']) / 'explorer.exe'),
        'Microsoft.WindowsCalculator_8wekyb3d8bbwe!App',
        'DotIsle.E2E.Unregistered!App',
    ]
    with closing(sqlite3.connect(database)) as db, db:
        db.executescript(
            'CREATE TABLE NotificationHandler(RecordId INTEGER,PrimaryId TEXT);'
            'CREATE TABLE Notification(Id INTEGER,HandlerId INTEGER,ArrivalTime INTEGER,'
            'Type TEXT,[Order] INTEGER,Payload BLOB);'
        )
        db.executemany('INSERT INTO NotificationHandler VALUES(?,?)', enumerate(sources, 1))
    rig.seed(
        NotificationsEnabled=True,
        VerificationCodeEnabled=False,
        NotificationHistoryEnabled=True,
        Animation=True,
        NotificationWhitelistEnabled=True,
        NotificationAllowedApps=sources,
    )
    rig.launch('--expanded')
    rig.drawn()
    rig.native_capture('before-notification')
    rig.until(lambda s: s['notificationState']['access'] == 'compatible', 'isolated notification DB reader')
    rig.ok('notificationPreview')
    rig.until(lambda s: s['notificationVisible'], 'pipe preview visible')
    rig.native_capture('preview-entry')
    rig.until(lambda s: s['notificationGeometry']['mix'] >= 0.99, 'notification entry settled')
    time.sleep(0.15)
    rig.native_capture('pipe-preview-settled')
    rig.until(lambda s: not s['notificationVisible'], 'preview dismissed', 18)
    inserted = []
    for index, source in enumerate(sources, 1):
        title = f'DotIsle E2E synthetic toast {index}'
        body = '合成长文用于通知排版。' * 120 if index == 3 else 'Synthetic notification body'
        xml = (
            '<toast><visual><binding template="ToastGeneric">'
            f'<text>{escape(title)}</text><text>{escape(body)}</text></binding></visual></toast>'
        )
        with closing(sqlite3.connect(database)) as db, db:
            db.execute(
                'INSERT INTO Notification VALUES(?,?,?,?,?,?)',
                (index, index, time.time_ns() // 100 + 116444736000000000, 'toast', index, xml.encode()),
            )
        state = rig.until(
            lambda s: (
                s['notificationVisible']
                and s['notificationGeometry']['mix'] >= 0.99
                and any(row['title'] == title for row in s['notificationHistory'])
            ),
            f'synthetic toast history {index}',
            18,
        )
        event = next(row for row in state['notificationHistory'] if row['title'] == title)
        rig.native_capture(f'toast-{index}')
        require(
            state['notificationGeometry']['w'] > 0 and state['notificationGeometry']['h'] > 0,
            'No notification surface geometry',
        )

        def resolved():
            reply = rig.ok('notificationSourceIcon', {'id': event['id'], 'pixels': 64})
            return reply if not reply.get('pending') else None

        icon = wait(resolved, f'source icon {index}', 12).get('png')
        if icon:
            icon = base64.b64decode(icon, validate=True)
            path = rig.evidence / f'source-{index}.png'
            path.write_bytes(icon)
            check_png(path)
        inserted.append(
            {
                'appId': source,
                'iconBytes': len(icon or []),
                'historyId': event['id'],
                'title': title,
                'geometry': state['notificationGeometry'],
            }
        )
        rig.until(lambda s: not s['notificationVisible'], f'toast {index} dismissed', 18)
    write(rig.evidence / 'source-results.json', inserted)
    rig.quit()
    restart = rig.launch()
    require(
        {item['title'] for item in inserted} <= {row['title'] for row in restart['notificationHistory']},
        'Synthetic history not persisted',
    )
    hwnd = rig.route('notifications', 4)
    time.sleep(0.4)
    capture(hwnd, rig.evidence / 'center-history.png')
    rig.ok('historyClear')
    require(not rig.state()['notificationHistory'], 'History clear did not apply')
    require(
        all(row['iconBytes'] > 0 for row in inserted[:2]) and inserted[2]['iconBytes'] == 0,
        'Missing Win32 or installed Calculator icon, or unknown identity did not use fallback',
    )
    return {'sources': inserted, 'historyRestoredAndCleared': True}


@case('a2-alerts', 'core notifications osd devices', 'A2 OTP geometry, device alerts and OSD snapshots')
def alerts(_, rig):
    rig.seed()
    rig.launch('--expanded')
    rig.drawn()
    rig.native_capture('before-alert')
    for kind in ('otp', 'device'):
        rig.ok('testClearAlerts')
        rig.ok('testAlertPreview', {'kind': kind})
        result = rig.until(
            lambda s: (
                s['capsuleAlertVisible'] and (s.get('testAlertHasCode') if kind == 'otp' else s.get('testAlertKey'))
            ),
            f'{kind} alert',
            10,
        )
        if kind == 'otp':
            layout = result['testVerificationLayout']
            body, action = layout['body'], layout['action']
            require(
                (body['w'], body['h']) == (440, 80)
                and (action['w'], action['h']) == (76, 32)
                and body['x'] + body['w'] - (action['x'] + action['w']) == 16
                and action['y'] - body['y'] == 24
                and action['x'] - (body['x'] + 68) >= 100,
                f'OTP action escapes card or leaves no text space: {layout}',
            )
            write(rig.evidence / 'otp-geometry.json', layout)
        # The pipe exposes logical visibility before the GPU reaches the final shape.
        time.sleep(0.55)
        rig.native_capture(kind)
    rig.ok('testClearAlerts')
    time.sleep(0.45)
    rig.ok('osdPreview', {'kind': 'caps', 'on': True})
    rig.until(lambda s: s['osdVisible'], 'Caps Lock preview')
    time.sleep(0.5)
    rig.native_capture('caps-osd')
    return {'otpGeometry': layout, 'usedSystemClipboard': False}


@case('wechat-consent', 'notifications center', 'WeChat cooldown requires explicit one-time consent')
def wechat(_, rig):
    rig.seed()
    rig.launch()
    token = uuid.uuid4().hex
    require(
        not rig.request('update', {'key': 'WeChatMessageHintsEnabled', 'value': True})['success'],
        'WeChat switch bypassed confirmation',
    )
    rig.ok('wechatWarningOpen', token)
    require(not rig.request('wechatWarningConfirm', token)['success'], 'Confirmation allowed before cooldown')
    time.sleep(10.1)
    require(rig.state()['settings']['WeChatMessageHintsEnabled'] is False, 'Elapsed time enabled WeChat')
    rig.ok('wechatWarningConfirm', token)
    require(rig.state()['settings']['WeChatMessageHintsEnabled'] is True, 'Explicit confirmation not applied')
    require(not rig.request('wechatWarningConfirm', token)['success'], 'Confirmation accepted twice')
    return {'wechatCooldownSeconds': 10}


@case('focus-todo-reminder-flow', 'focus todos automation core', 'User-facing timer, todo, reminder and rule lifecycle')
def productivity(_, rig):
    rig.seed()
    rig.launch()
    state = rig.state()
    rig.ok('todoSave', {'title': 'Synthetic task', 'content': 'E2E fixture', 'date': state['today'], 'time': '23:59'})
    todo = next(t for t in rig.state()['todos'] if t['title'] == 'Synthetic task')
    task = rig.ok(
        'timerCreate',
        {'mode': 'pomodoro', 'duration': 1500, 'focus': 1500, 'rest': 300, 'rounds': 1, 'todoId': todo['id']},
    )['id']
    timer = next(row for row in rig.state()['timers'] if row['id'] == task)
    rig.ok('timerAction', {'id': task, 'action': 'delete', 'revision': timer['revision']})
    require(all(row['id'] != task for row in rig.state()['timers']), 'Timer survived delete')
    preview = rig.ok('quickReminderPreview', {'text': '20分钟后喝水'})
    rig.ok('quickReminderCommit', {'previewToken': preview['previewToken'], 'clientRequestId': 'e2e-reminder'})
    rig.ok(
        'appRuleSave',
        {
            'name': 'E2E local rule',
            'executablePath': str(rig.runtime / 'LyricIsland.exe'),
            'message': '合成提醒',
            'cooldownMinutes': 30,
            'thresholdMinutes': 60,
            'trigger': 'foregroundDaily',
            'enabled': True,
        },
    )
    rule = next(r for r in rig.state()['appRules'] if r['name'] == 'E2E local rule')
    rig.ok('appRuleAction', {'id': rule['id'], 'action': 'disable', 'revision': rule['revision']})
    require(not next(r for r in rig.state()['appRules'] if r['id'] == rule['id'])['enabled'], 'Rule stayed enabled')
    rig.ok('todoComplete', {'id': todo['id']})
    require(next(t for t in rig.state()['todos'] if t['id'] == todo['id'])['completed'], 'Todo stayed active')
    rig.ok('todoDelete', {'id': todo['id']})
    require(all(t['id'] != todo['id'] for t in rig.state()['todos']), 'Todo survived delete')
    capture(rig.route('todos', 9), rig.evidence / 'focus-todos.png')
    return {'focusTimer': task, 'rule': rule['id'], 'todo': todo['id']}


@case('plugin-lifecycle', 'core widgets center', 'Install bundled local example, disable, restart, restore and remove')
def plugins(_, rig):
    rig.seed(WidgetSystemEnabled=True)
    rig.launch()
    path = rig.runtime / 'examples/plugins/hello'
    identifier = read(path / 'manifest.json')['id']

    def plugin(s):
        return next((v for v in s['plugins'] if v['id'] == identifier), None)

    rig.ok('pluginInstall', {'path': str(path)})
    state = rig.until(lambda s: bool(plugin(s) and plugin(s)['enabled']), 'enabled plugin')
    require(f'plugin:{identifier}' in state['components'], 'Installed plugin missing from island')
    hwnd = rig.route('plugins', 6)
    time.sleep(0.4)
    capture(hwnd, rig.evidence / 'installed-plugin.png')
    rig.ok('pluginEnable', {'id': identifier, 'enabled': False})
    rig.quit()
    state = rig.launch()
    require(
        plugin(state) and not plugin(state)['enabled'] and f'plugin:{identifier}' not in state['components'],
        'Disabled plugin returned after restart',
    )
    rig.ok('pluginEnable', {'id': identifier, 'enabled': True})
    require(f'plugin:{identifier}' in rig.state()['components'], 'Re-enabled plugin did not return')
    rig.ok('pluginRemove', {'id': identifier})
    require(plugin(rig.state()) is None, 'Plugin survived removal')
    return {'id': identifier, 'disablePersisted': True, 'removed': True}


@case(
    'center-lyrics-worker',
    'center lyrics',
    'Headless LyricIsland.Center.exe --lyrics-worker JSON-RPC ping and taskbar-plan',
)
def center_lyrics_worker(_, rig):
    import json
    import subprocess

    center_exe = rig.runtime / 'LyricIsland.Center.exe'
    payload = (
        json.dumps({'ID': 1, 'Version': 1, 'Op': 'ping', 'TimeoutMS': 2000})
        + '\n'
        + json.dumps(
            {'ID': 2, 'Version': 1, 'Op': 'taskbar-plan', 'Title': 'Afterglow', 'Artist': 'DotIsle', 'TimeoutMS': 2000}
        )
        + '\n'
    )
    proc = subprocess.run(
        [str(center_exe), '--lyrics-worker'],
        input=payload,
        cwd=rig.runtime,
        env=rig.child_env,
        capture_output=True,
        text=True,
        encoding='utf-8',
        timeout=15,
    )
    require(proc.returncode == 0, f'--lyrics-worker exited {proc.returncode}: {proc.stderr.strip()}')
    replies = {row['ID']: row for row in (json.loads(line) for line in proc.stdout.splitlines() if line.strip())}
    require(1 in replies and not replies[1].get('Error'), f'Invalid ping reply: {replies}')
    require(
        2 in replies and not replies[2].get('Error') and bool(replies[2].get('Hits')),
        f'Invalid taskbar-plan reply: {replies}',
    )
    return {'replies': len(replies), 'taskbarPlanHits': len(replies[2]['Hits'])}


@case(
    'center-restored-features-ipc',
    'center core storage',
    'Restored MyGo --page routing, full settings.json round-trip and Named Pipe IPC',
)
def center_restored_features_ipc(_, rig):
    from rig import close_window, owner

    rig.seed(WidgetSystemEnabled=True)
    rig.launch()

    # 1. Exercise Phase 1 Named Pipe IPC commands and verify Data/settings.json persistence
    rig.ok(
        'aiSessionConfigure',
        {
            'enabled': True,
            'claudeCode': True,
            'codex': True,
            'geminiCli': False,
            'watchDirectoryEnabled': True,
            'notifyAwaitingApproval': True,
            'notifyCompleted': True,
            'notifyFailed': True,
            'autoHideCompletedSeconds': 120,
        },
    )
    rig.ok(
        'imAggregatorConfigure',
        {
            'enabled': True,
            'wechat': True,
            'qq': True,
            'dingTalkEnabled': True,
            'feishuEnabled': True,
            'discord': True,
            'telegram': True,
            'mergeWindowSeconds': 45,
            'privacyMode': True,
            'uiaBodyCapture': True,
        },
    )
    rig.ok(
        'setCalendarConfig',
        {
            'enabled': True,
            'reminderLeadMinutes': 15,
            'syncIntervalMinutes': 20,
            'todayOnly': False,
            'showTodos': True,
            'oneClickJoinEnabled': True,
        },
    )
    rig.ok(
        'setMultiMonitorConfig',
        {
            'mode': 'IndependentPerMonitor',
            'monitors': [],
        },
    )
    rig.ok(
        'setShelfConfig',
        {
            'enabled': True,
            'transferMode': 'move',
            'maxItems': 48,
            'autoExpireMinutes': 60,
            'showPreviewBadge': True,
        },
    )
    widget_id = rig.ok('widgetAdd', {'kind': 'clock', 'material': 'couiLight'})['id']
    rig.ok('reloadSettings')

    persisted = read(rig.data / 'settings.json')
    require(persisted.get('AiSessionMonitor', {}).get('autoHideCompletedSeconds') == 120, 'AiSessionMonitor not saved')
    require(persisted.get('ImAggregator', {}).get('dingTalkEnabled') is True, 'ImAggregator 6-source not saved')
    require(persisted.get('CalendarSync', {}).get('oneClickJoinEnabled') is True, 'CalendarSync not saved')
    require(persisted.get('multiMonitor', {}).get('mode') == 'IndependentPerMonitor', 'multiMonitor not saved')
    require(persisted.get('FileShelf', {}).get('maxItems') == 48, 'FileShelf not saved')

    # 2. Launch LyricIsland.Center.exe directly with --page=calendar-sync and test single-instance --page wake
    rig.spawn('LyricIsland.Center.exe', ['--data-dir', rig.data, '--page=calendar-sync'], 'center-direct.log')
    hwnd = rig.center()
    time.sleep(0.5)
    capture(hwnd, rig.evidence / 'center-calendar-sync.png')
    wake = rig.spawn('LyricIsland.Center.exe', ['--data-dir', rig.data, '--page=config-backup'], 'center-wake.log')
    require(wake.wait(timeout=15) == 0, f'Single-instance wake exited {wake.returncode}')
    time.sleep(0.5)
    capture(hwnd, rig.evidence / 'center-config-backup.png')
    close_window(hwnd, owner(hwnd))

    # 3. Verify all settings survive an island restart
    rig.quit()
    restarted = rig.launch()['settings']
    require(restarted.get('AiSessionMonitor', {}).get('autoHideCompletedSeconds') == 120, 'AiSessionMonitor lost')
    require(restarted.get('ImAggregator', {}).get('feishuEnabled') is True, 'ImAggregator lost')
    require(restarted.get('CalendarSync', {}).get('enabled') is True, 'CalendarSync lost')
    require(restarted.get('multiMonitor', {}).get('mode') == 'IndependentPerMonitor', 'multiMonitor lost')
    require(restarted.get('FileShelf', {}).get('transferMode') == 'move', 'FileShelf lost')
    return {
        'widgetId': widget_id,
        'routesVerified': ['calendar-sync', 'config-backup'],
        'persistedAcrossRestart': True,
    }
