"""Exercise per-relay Agent start with actual process scans and an isolated HTTP endpoint."""

import argparse
import json
import shutil
import subprocess
import threading
import time
import uuid
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer
from pathlib import Path

from _harness import poll_until
from verify_pomodoro import Runtime
from verify_relay_balance import seal


def run(runtime, fixture, report):
    root = report.parent / ('relay-agent-' + uuid.uuid4().hex)
    root.mkdir(parents=True)
    canary = 'private-relay-agent-fixture'
    count = [0]
    app = Runtime(runtime, root / 'data')
    children = []
    private_home = root / 'empty-home'
    private_home.mkdir()
    # Poll the fixture without touching credentials from installed providers.
    environment = {
        k: str(private_home)
        for k in (
            'USERPROFILE',
            'APPDATA',
            'LOCALAPPDATA',
            'XDG_DATA_HOME',
            'CODEX_HOME',
            'CLAUDE_CONFIG_DIR',
            'ZCODE_HOME',
            'DSH_HOME',
            'KIMI_CODE_HOME',
            'CODEAGENT_HOME',
        )
    }
    environment.update(
        {
            k: ''
            for k in (
                'CODEAGENT_API_KEY',
                'CODE_AGENT_API_KEY',
                'ZCODE_CREDENTIAL_SECRET',
                'ZCODE_CREDENTIAL_SECRET_FILE',
            )
        }
    )

    class Relay(BaseHTTPRequestHandler):
        def log_message(self, *_):
            pass

        def do_GET(self):
            if self.path != '/v1/usage' or self.headers.get('Authorization') != 'Bearer ' + canary:
                self.send_error(403)
                return
            count[0] += 1
            body = b'{"isValid":true,"mode":"unrestricted","balance":4.2,"unit":"USD"}'
            self.send_response(200)
            self.send_header('Content-Type', 'application/json')
            self.send_header('Content-Length', str(len(body)))
            self.end_headers()
            self.wfile.write(body)

    def launch_agent(name):
        exe = root / (name + '.exe')
        if not exe.exists():
            shutil.copy2(fixture, exe)
        proc = subprocess.Popen([str(exe)], creationflags=subprocess.CREATE_NO_WINDOW)
        children.append(proc)
        return proc

    def stop_agent(proc):
        if proc.poll() is None:
            proc.terminate()
            proc.wait(timeout=5)

    def wait(predicate, timeout=12):
        def check():
            quota = app.request('state')['aiQuota']
            return quota if predicate(quota) else None

        return poll_until(
            check,
            timeout=timeout,
            interval=0.1,
            on_timeout=lambda _: AssertionError(f'Relay Agent check timed out, calls={count[0]}'),
        )

    with ThreadingHTTPServer(('127.0.0.1', 0), Relay) as server:
        thread = threading.Thread(target=server.serve_forever, daemon=True)
        thread.start()
        try:
            site = f'http://127.0.0.1:{server.server_port}'
            identifier = 'ace00ace00ace00ace00ace00ace00aa'
            app.data.mkdir()
            app.write_settings()
            path = app.data / 'settings.json'
            settings = json.loads(path.read_text(encoding='utf-8'))
            settings.update(
                AiQuotaMonitor=dict(enabled=True, fiveHour=20, weekly=10),
                AiQuotaSources=[
                    dict(id=identifier, provider='sub2api', site=site, name='Agent Relay Fixture', agent='cursor')
                ],
            )
            path.write_text(json.dumps(settings), encoding='utf-8')
            seal(app.data / 'ai-quota' / f'{identifier}.dpapi', dict(site=site, provider='sub2api', token=canary))
            app.launch(env=environment)
            row = lambda q: next((r for r in q['readings'] if r['id'] == identifier), {})
            tiles = lambda q: {tile['id']: tile['lines'] for tile in q['activeRelayTiles']}
            idle = wait(lambda q: not q['pending'] and row(q).get('status') == '等待 Cursor 启动')
            assert identifier not in tiles(idle)
            assert not idle['activeAgents'] and not idle['replyPending'], idle
            assert all(idle['settings'][key] is False for key in ('codex', 'claude', 'antigravity', 'codexQuestions'))
            time.sleep(2.3)
            assert count[0] == 0, 'Background collection contacted an inactive bound relay'
            wrong = launch_agent('Claude')
            time.sleep(3.0)
            assert wrong.poll() is None and count[0] == 0, 'An unrelated Agent triggered the relay'
            state = app.request('state')
            assert identifier not in tiles(state['aiQuota']) and state['activeComponent'] != 'agent-quota'
            stop_agent(wrong)
            correct = launch_agent('Cursor')
            on_island = wait(
                lambda q: (
                    count[0] == 1
                    and not q['pending']
                    and identifier in tiles(q)
                    and any('4.2' in line for line in tiles(q)[identifier])
                )
            )
            state = app.request('state')
            assert state['activeComponent'] == 'agent-quota' and not on_island['activeAgents']
            assert canary not in json.dumps(state)
            time.sleep(3.1)
            assert count[0] == 1, 'A continuously running Agent repeatedly queried a startup-only relay'
            assert app.request('aiQuotaConfigure', dict(enabled=True, claude=True))['success']
            time.sleep(2.4)
            assert count[0] == 1, 'Enabling an unrelated local quota repeated the relay request'
            assert app.request('aiQuotaConfigure', dict(enabled=True, claude=False))['success']
            stop_agent(correct)
            wait(lambda q: identifier not in tiles(q))
            correct = launch_agent('Cursor')
            wait(lambda q: count[0] == 2 and not q['pending'])
            stop_agent(correct)
            assert not app.request('aiQuotaSourceTrigger', {'id': identifier, 'agent': 'unknown-agent'})['success']
            assert app.request('aiQuotaSourceTrigger', {'id': identifier, 'agent': 'dsh'})['success']
            wait(lambda q: not q['pending'] and row(q).get('status') == '等待 DeepSeek Harness 启动')
            time.sleep(2.5)
            assert count[0] == 2, 'Changing the binding queried a stopped Agent'
            assert app.request('aiQuotaRefresh')['success']
            info = wait(lambda q: count[0] == 3 and not q['pending'] and bool(row(q).get('metrics')))
            assert info['profiles'][0]['agent'] == 'dsh' and canary not in json.dumps(info)
            assert app.request('prepareUpdateExit')['success']
            app.process.wait(timeout=10)
            app.stop()
            state = app.launch(env=environment)
            assert state['aiQuota']['profiles'][0]['agent'] == 'dsh'
            wait(lambda q: not q['pending'] and row(q).get('status') == '等待 DeepSeek Harness 启动')
            assert count[0] == 3
            assert app.request('aiQuotaSourceTrigger', {'id': identifier, 'agent': None})['success']
            periodic = wait(lambda q: count[0] == 4 and not q['pending'] and bool(row(q).get('metrics')))
            assert identifier not in tiles(periodic), 'Unbound relay must not permanently occupy the island'
            assert canary not in json.dumps(periodic)
            assert canary.encode() not in (app.data / 'settings.json').read_bytes()
            assert canary.encode() not in (app.data / 'ai-quota' / f'{identifier}.dpapi').read_bytes()
            report.write_text(
                json.dumps(
                    dict(
                        success=True,
                        relayCalls=count[0],
                        checks=[
                            'No requests while the configured Agent is stopped, even when other Agents run',
                            'Disabled built-in Agent cards never appear, and changing a local quota switch does not re-query an active relay',
                            'Correct Agent starts and restarts each trigger exactly one real balance request',
                            'Bound relay shows its own named balance on the island and disappears on Agent exit',
                            'Unbound relay is polled but never adds a resident island item',
                            'Test key is absent from plaintext settings and settings IPC',
                            'Existing binding can be changed without re-entering credentials',
                            'Manual refresh bypasses the trigger and binding persists through restart',
                        ],
                    ),
                    indent=2,
                ),
                encoding='utf-8',
            )
        finally:
            for proc in children:
                stop_agent(proc)
            app.stop()
            server.shutdown()
            thread.join(timeout=3)


if __name__ == '__main__':
    cli = argparse.ArgumentParser()
    cli.add_argument('--runtime', type=Path, required=True)
    cli.add_argument('--fixture', type=Path, required=True)
    cli.add_argument('--report', type=Path, required=True)
    a = cli.parse_args()
    run(a.runtime.resolve(), a.fixture.resolve(), a.report.resolve())
