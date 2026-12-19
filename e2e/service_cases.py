"""Release service workflows exercised via isolated inputs and the real settings pipe."""

import base64
import json
import os
import sqlite3
import sys
import threading
import time
import uuid
import wave
from contextlib import closing
from html import escape
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer
from pathlib import Path

from PIL import ImageChops
from rig import ROOT, capture, check_png, read, require, wait, write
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


def lyric_files(rig):
    folder = rig.scratch / 'lyrics'
    folder.mkdir()
    (folder / 'First track.lrc').write_text('[00:01.00]Morning light\n[00:10.00]Across the sea', encoding='utf-8')
    body = bytes([3]) + b'eng' + bytes(1) + b'[00:01.00]Embedded first\n[00:10.00]Embedded second'
    tag = b'USLT' + len(body).to_bytes(4, 'big') + bytes(2) + body
    synchsafe = bytes((len(tag) >> shift) & 127 for shift in (21, 14, 7, 0))
    (folder / 'Embedded song.mp3').write_bytes(b'ID3' + bytes([3, 0, 0]) + synchsafe + tag)
    translated = base64.b64encode(
        json.dumps({'content': [{'type': 1, 'lyricContent': [['First line'], ['Second line']]}]}).encode()
    ).decode()
    (folder / 'Translated song.krc').write_text(
        f'[language:{translated}]\n[1000,8000]<0,8000,0>第一行\n[10000,8000]<0,8000,0>第二行', encoding='utf-8'
    )
    return folder


@case(
    'lyrics-local-dll-seek',
    'lyrics music',
    'Shipped local resolver: LRC, ID3 USLT, KRC translation and seek',
    method='packaged C ABI',
)
def local_lyrics(_, rig):
    lyric_files(rig)
    output = rig.evidence / 'lyric-frames.json'
    proc = rig.spawn_command(
        sys.executable,
        ['-I', ROOT / 'e2e/lyrics_probe.py', rig.runtime, rig.scratch, output],
        'lyrics-abi.log',
        rig.runtime,
    )
    require(proc.wait(timeout=40) == 0, 'Packaged lyrics probe failed, see lyrics-abi.log')
    return {'fixtures': list(read(output)), 'timelinePositionsMs': [2000, 12000, 2000]}


@case('lyrics-smtc-rendering', 'music lyrics glow', 'Synthetic Windows SMTC -> local lyrics -> release island frames')
def smtc(_, rig):
    from PIL import Image
    from source_cases import cargo

    publisher = cargo(rig, 'dotisle-music', 'verify_smtc', 'smtc-build.log', example=True)
    folder = lyric_files(rig)
    for name, color in [('cover-a.png', 'firebrick'), ('cover-b.png', 'royalblue')]:
        Image.new('RGB', (96, 96), color).save(rig.scratch / name)
    rig.seed(AllowedSources=['verify_smtc'], LocalFolders=[str(folder)], MusicGlowEnabled=True)
    rig.launch()
    process = rig.spawn_command(
        publisher,
        [rig.scratch, rig.scratch / 'cover-a.png', rig.scratch / 'cover-b.png', '32'],
        'smtc.log',
        rig.scratch,
    )
    frames = []
    images = []
    for expected in ('Morning light', 'Across the sea'):
        state = rig.until(
            lambda s: s['title'] == 'First track' and s['isPlaying'] and s['musicPreview']['lyric'] == expected,
            f'local lyric display: {expected}',
            14,
        )
        rig.ok('expand')
        time.sleep(0.35)
        frames.append({'positionSeconds': state['position'], 'line': expected, 'source': state['lyricSource']})
        images.append(rig.native_capture(f'line-{len(frames)}'))
        require(process.poll() is None, 'Synthetic SMTC publisher stopped early')
    require(
        frames[1]['positionSeconds'] > frames[0]['positionSeconds']
        and (images[0].size != images[1].size or ImageChops.difference(*images).getbbox()),
        'Playing lyric timeline or frame did not advance',
    )
    write(rig.evidence / 'frames.json', frames)
    return {'frames': frames, 'source': 'isolated Windows SMTC fixture'}
