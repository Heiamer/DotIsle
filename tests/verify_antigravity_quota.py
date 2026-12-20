"""Exercise the shipped Antigravity read path against an isolated Windows daemon fixture."""

import argparse
import json
import os
import shutil
import subprocess
import time
import uuid
from pathlib import Path

from verify_pomodoro import Runtime

DAEMON = r"""
const http = require('node:http');
const fs = require('node:fs');
const [ready, calls, token] = process.argv.slice(2);
const reply = JSON.stringify({response:{groups:[
    {displayName:'Gemini Models', buckets:[
        {bucketId:'gemini-5h', remainingFraction:0.83},
        {bucketId:'gemini-weekly', remainingFraction:0.61}]},
    {displayName:'Claude and GPT models', buckets:[
        {bucketId:'3p-5h', remainingFraction:0.42},
        {bucketId:'3p-weekly', remainingFraction:0}]},
]}});
const server = http.createServer((req, res) => {
    const validPath = (
        req.url === '/exa.language_server_pb.LanguageServerService/RetrieveUserQuotaSummary' ||
        req.url === '/exa.language_server_pb.LanguageServerService/GetUserStatus'
    );
    if (req.method !== 'POST' || req.headers['x-codeium-csrf-token'] !== token || !validPath)
        return res.writeHead(403).end();
    req.resume();
    req.on('end', () => {
        fs.appendFileSync(calls, 'summary\n');
        res.writeHead(200, {'content-type':'application/json'}).end(reply);
    });
});
server.listen(0, '127.0.0.1', () => fs.writeFileSync(ready, String(server.address().port)));
"""


def until(read, accept, seconds=16):
    deadline = time.monotonic() + seconds
    while time.monotonic() < deadline:
        value = read()
        if accept(value):
            return value
        time.sleep(0.15)
    raise AssertionError('Antigravity condition timed out')


def run(runtime, node, holder, report):
    root = report.parent / ('antigravity-qa-' + uuid.uuid4().hex)
    daemon_dir, home = root / 'antigravity', root / 'home'
    hub_dir = home / '.gemini' / 'antigravity' / 'daemon'
    hub_dir.mkdir(parents=True)
    daemon_dir.mkdir()
    daemon, app_exe = daemon_dir / 'agy.exe', root / 'Antigravity.exe'
    shutil.copy2(node, daemon)
    shutil.copy2(holder, app_exe)
    script, ready, calls = (root / f for f in ('daemon.js', 'ready', 'calls'))
    script.write_text(DAEMON, encoding='utf-8')
    token = 'fixture-antigravity-loopback-token'
    opts = {'creationflags': subprocess.CREATE_NO_WINDOW}
    holder_env = dict(os.environ)
    holder_dir = str(Path(holder).resolve().parent)
    holder_env['PATH'] = holder_dir + os.pathsep + holder_env.get('PATH', '')
    procs = []
    app = Runtime(runtime, root / 'data')
    # Use a unique isolated pipe outside LyricIsland.Settings.test.* so aiQuotaConfigure triggers immediate refresh.
    app.pipe = r'\\.\pipe\LyricIsland.Verify.antigravity.' + uuid.uuid4().hex
    try:
        server = subprocess.Popen([daemon, script, ready, calls, token], **opts)
        procs.append(server)
        holder_proc = subprocess.Popen([app_exe], stdin=subprocess.PIPE, env=holder_env, **opts)
        procs.append(holder_proc)
        port = until(lambda: int(ready.read_text() or '0') if ready.is_file() else 0, bool)
        hub = hub_dir / f'hub_{port}.json'
        hub.write_text(json.dumps(dict(pid=server.pid, httpPort=port, csrfToken=token)))
        app.data.mkdir()
        app.write_settings()
        settings_file = app.data / 'settings.json'
        settings = json.loads(settings_file.read_text(encoding='utf-8'))
        settings.update(AiQuotaMonitor=dict(enabled=True))
        settings_file.write_text(json.dumps(settings), encoding='utf-8')
        env = {key: str(home) for key in ('USERPROFILE', 'APPDATA', 'LOCALAPPDATA', 'CODEX_HOME')}
        app.launch(env=env)

        def state():
            return app.request('state')

        def reading(current):
            return next((row for row in current['aiQuota']['readings'] if row['provider'] == 'antigravity'), {})

        time.sleep(2.5)
        before = state()
        assert not calls.exists()
        assert before['aiQuota']['nativeSources'] is True, before['aiQuota']
        assert isinstance(before['aiQuota']['profiles'], list), before['aiQuota']
        assert before['aiQuota']['settings']['antigravity'] is False, before['aiQuota']
        assert not reading(before), before['aiQuota']
        assert app.request('aiQuotaConfigure', dict(enabled=True, antigravity=True))['success']
        active = until(state, lambda s: len(reading(s).get('metrics', [])) == 4)
        row = reading(active)
        assert active['aiQuota']['settings']['antigravity'] is True, active['aiQuota']
        assert active['aiQuota']['nativeSources'] is True, active['aiQuota']
        assert active['aiQuota']['status'] in ('就绪', '正在读取…'), active['aiQuota']
        if active.get('activeComponent'):
            assert active['activeComponent'] in ('quota', 'agent-quota'), active['activeComponent']
        expected_legacy = {
            'Gemini · 5 小时': 83,
            'Gemini · 每周': 61,
            'Claude / GPT 共享 · 5 小时': 42,
            'Claude / GPT 共享 · 每周': 0,
        }
        expected_native = {
            'Gemini Models · 5 小时': 83,
            'Gemini Models · 每周': 61,
            'Claude and GPT models · 5 小时': 42,
            'Claude and GPT models · 每周': 0,
        }
        actual = {m['label']: round(m['remaining']) for m in row['metrics']}
        assert actual in (expected_legacy, expected_native), actual
        assert token not in json.dumps(active)
        assert len(calls.read_text().splitlines()) >= 1
        assert app.request('aiQuotaConfigure', dict(enabled=True, antigravity=False))['success']
        until(
            state,
            lambda s: not reading(s) and s['aiQuota']['settings']['antigravity'] is False,
        )
        calls_after_disable = len(calls.read_text().splitlines())
        time.sleep(0.5)
        assert len(calls.read_text().splitlines()) == calls_after_disable
        report.parent.mkdir(parents=True, exist_ok=True)
        report.write_text(
            json.dumps({'success': True, 'fixture': True, 'readings': actual}, ensure_ascii=False, indent=2),
            encoding='utf-8',
        )
    finally:
        app.stop()
        for proc in reversed(procs):
            if proc.poll() is None:
                proc.terminate()
                proc.wait(timeout=5)


if __name__ == '__main__':
    parser = argparse.ArgumentParser()
    for name in ('runtime', 'node', 'holder', 'report'):
        parser.add_argument('--' + name, required=True, type=Path)
    args = parser.parse_args()
    run(*(getattr(args, name).resolve() for name in ('runtime', 'node', 'holder', 'report')))
