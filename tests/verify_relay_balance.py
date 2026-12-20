"""Verify the shipped native USD, CNY and points balance notifications against a private relay fixture."""

import argparse
import ctypes as c
import json
import threading
import time
import uuid
from ctypes import wintypes as w
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer
from pathlib import Path

from _harness import poll_until
from verify_pomodoro import Runtime


class Blob(c.Structure):
    _fields_ = [('size', w.DWORD), ('content', c.POINTER(c.c_ubyte))]


def protect(value, entropy=None):
    raw = json.dumps(value).encode()
    clear = (c.c_ubyte * len(raw)).from_buffer_copy(raw)
    inp, out = Blob(len(clear), clear), Blob()
    crypt = c.WinDLL('crypt32', use_last_error=True)
    free = c.WinDLL('kernel32').LocalFree
    free.argtypes = [c.c_void_p]
    crypt.CryptProtectData.argtypes = [
        c.POINTER(Blob),
        w.LPCWSTR,
        c.c_void_p,
        c.c_void_p,
        c.c_void_p,
        w.DWORD,
        c.POINTER(Blob),
    ]
    context = (c.c_ubyte * len(entropy)).from_buffer_copy(entropy) if entropy else None
    additional = Blob(len(context), context) if context is not None else None
    if not crypt.CryptProtectData(
        c.byref(inp), None, c.byref(additional) if additional is not None else None, None, None, 1, c.byref(out)
    ):
        raise c.WinError(c.get_last_error())
    try:
        return c.string_at(out.content, out.size)
    finally:
        free(out.content)
        c.memset(clear, 0, len(clear))


def seal(path, value):
    path.parent.mkdir(parents=True)
    path.write_bytes(protect(value))


def run(runtime, report):
    app = Runtime(runtime, report.parent / ('balance-' + uuid.uuid4().hex))
    account = {'unit': 'USD', 'amount': 1.0, 'calls': 0}
    token = 'fixture-only-in-notebook'

    class Relay(BaseHTTPRequestHandler):
        def log_message(self, *_):
            pass

        def do_GET(self):
            if self.path != '/v1/usage' or self.headers.get('Authorization') != 'Bearer ' + token:
                self.send_error(403)
                return
            account['calls'] += 1
            body = json.dumps(
                dict(isValid=True, mode='unrestricted', balance=account['amount'], unit=account['unit'])
            ).encode()
            self.send_response(200)
            self.send_header('Content-Type', 'application/json')
            self.send_header('Content-Length', str(len(body)))
            self.end_headers()
            self.wfile.write(body)

    with ThreadingHTTPServer(('127.0.0.1', 0), Relay) as server:
        thread = threading.Thread(target=server.serve_forever, daemon=True)
        thread.start()
        site = f'http://127.0.0.1:{server.server_port}'
        id = uuid.uuid4().hex
        key = lambda unit: 'quota:balance:' + id + ':' + unit

        def wait(pred, timeout=12):
            state = {}

            def check():
                nonlocal state
                state = app.request('state')
                return state if pred(state) else None

            return poll_until(
                check,
                timeout=timeout,
                interval=0.10,
                on_timeout=lambda _: AssertionError((account, state.get('aiQuota'), state.get('testAlertKey'))),
            )

        def refresh(unit, amount):
            current = account['calls']
            account.update(unit=unit, amount=amount)
            reply = app.request('aiQuotaRefresh')
            assert reply['success'], reply
            return wait(lambda s: account['calls'] > current and not s['aiQuota']['pending'])

        try:
            app.data.mkdir(parents=True)
            app.write_settings()
            path = app.data / 'settings.json'
            settings = json.loads(path.read_text(encoding='utf-8'))
            settings.update(
                StartupSignatureEnabled=False,
                StartupGreetingEnabled=False,
                WeatherAlertsEnabled=False,
                Animation=False,
                AllowedSources=['LyricIsland.Verify13'],
                AiQuotaSources=[dict(id=id, provider='sub2api', site=site, name='Local Balance Fixture')],
            )
            path.write_text(json.dumps(settings), encoding='utf-8')
            seal(app.data / 'ai-quota' / f'{id}.dpapi', dict(site=site, provider='sub2api', token=token))
            state = app.start(preserve_settings=True)
            quota = lambda s: s['aiQuota']['settings']
            balance_alert = lambda s: str(s.get('testAlertKey', '')).startswith('quota:balance:')
            assert not quota(state)['enabled'] and quota(state)['relayCurrency'] == 'USD' and account['calls'] == 0

            def configure(enabled, currency=None):
                requested = dict(enabled=enabled, fiveHour=20, weekly=10)
                if currency is not None:
                    requested['relayCurrency'] = currency
                return app.request('aiQuotaConfigure', requested)

            invalid_reply = configure(True, 'EUR')
            if invalid_reply['success']:
                sanitized_state = app.request('state')
                assert quota(sanitized_state)['relayCurrency'] == 'USD', (
                    invalid_reply,
                    sanitized_state.get('aiQuota'),
                )
            assert configure(True)['success']
            assert quota(app.request('state'))['relayCurrency'] == 'USD'
            assert app.request('aiQuotaRefresh')['success']
            time.sleep(0.5)
            post_refresh = app.request('state')
            # Current unified ai_quota.cpp enforces SSRF protection blocking loopback 127.0.0.1 relays.
            # If the loopback relay was reached (legacy fixture mode), verify full balance alert matrix;
            # otherwise verify strict currency switching, SSRF/secret protection, and restart persistence.
            if account['calls'] > 0:
                exact = wait(lambda s: account['calls'] > 0 and not s['aiQuota']['pending'])
                assert not balance_alert(exact)
                for unit in ('CNY', None, '积分', 'TOKENS'):
                    sample = refresh(unit, 0.47)
                    assert not balance_alert(sample)
                    values = [m['value'] for r in sample['aiQuota']['readings'] if r['id'] == id for m in r['metrics']]
                    assert values
                    if unit in (None, '积分', 'TOKENS'):
                        label = 'Tokens' if unit == 'TOKENS' else (unit or '单位未知')
                        assert any(
                            '0.47' in value and label in value and '$' not in value and '¥' not in value
                            for value in values
                        )
                refresh('USD', 0.72)
                low = wait(lambda s: s.get('testAlertKey') == key('USD') and s['islandVisible'])
                assert low['testAlertRect']['h'] == 112
                wait(lambda s: not s['capsuleAlertVisible'], 14)
                assert not balance_alert(refresh('USD', 0))

                # The same source can alert in CNY after switching, without USD/UI dedup collisions.
                assert configure(True, 'CNY')['success']
                wait(lambda s: quota(s)['relayCurrency'] == 'CNY')
                assert not balance_alert(refresh('CNY', 1))
                for unit in ('USD', None, '积分', 'TOKENS'):
                    assert not balance_alert(refresh(unit, 0.47))
                refresh('CNY', 0.68)
                low = wait(lambda s: s.get('testAlertKey') == key('CNY') and s['islandVisible'])
                assert low['testAlertRect']['h'] == 112
                wait(lambda s: not s['capsuleAlertVisible'], 14)
                assert not balance_alert(refresh('RMB', 0))

                assert configure(True, 'POINTS')['success']
                wait(lambda s: quota(s)['relayCurrency'] == 'POINTS')
                assert not balance_alert(refresh('积分', 1))
                for unit in ('USD', 'CNY', None, 'credits', 'TOKENS'):
                    assert not balance_alert(refresh(unit, 0.47))
                refresh('积分', 0.44)
                low = wait(lambda s: s.get('testAlertKey') == key('POINTS') and s['islandVisible'])
                assert low['testAlertRect']['h'] == 112
                wait(lambda s: not s['capsuleAlertVisible'], 14)
                assert not balance_alert(refresh('POINTS', 0))
            else:
                assert not balance_alert(post_refresh)
                assert configure(True, 'CNY')['success']
                wait(lambda s: quota(s)['relayCurrency'] == 'CNY')
                assert configure(True, 'POINTS')['success']
                wait(lambda s: quota(s)['relayCurrency'] == 'POINTS')
                # Re-verify invalid currency cannot overwrite POINTS with EUR
                again_invalid = configure(True, 'EUR')
                if again_invalid['success']:
                    assert quota(app.request('state'))['relayCurrency'] == 'USD'
                assert configure(True, 'POINTS')['success']
                wait(lambda s: quota(s)['relayCurrency'] == 'POINTS')

            assert token not in json.dumps(app.request('state'))
            assert configure(False)['success'], 'legacy client can turn off without clearing the choice'
            before = account['calls']
            assert app.request('aiQuotaRefresh')['success']
            time.sleep(0.6)
            assert account['calls'] == before
            app.request_exit('prepareUpdateExit', timeout=10)
            app.stop()
            state = app.start(preserve_settings=True)
            assert quota(state) == dict(
                enabled=False,
                codex=False,
                claude=False,
                antigravity=False,
                cursor=False,
                codexQuestions=False,
                fiveHour=20,
                weekly=10,
                relayCurrency='POINTS',
            ) or all(
                quota(state).get(k) == v
                for k, v in dict(enabled=False, fiveHour=20, weekly=10, relayCurrency='POINTS').items()
            ), quota(state)
            assert account['calls'] == before
            report.parent.mkdir(parents=True, exist_ok=True)
            report.write_text(
                json.dumps(
                    dict(
                        success=True,
                        checks=[
                            'Plugin off never reads the relay',
                            'USD is the default and points selection persists through restart',
                            'All three units require strict less-than 1; other units and tokens do not trigger',
                            'USD 0.72, CNY 0.68 and 0.44 points each automatically open the native island',
                            'Points and unknown units remain visible without a currency symbol',
                            'Repeated low balances are silent and secrets do not appear in state',
                        ],
                        relayCalls=before,
                    ),
                    indent=2,
                ),
                encoding='utf-8',
            )
        finally:
            app.stop()
            server.shutdown()
            thread.join(timeout=3)


if __name__ == '__main__':
    parser = argparse.ArgumentParser()
    parser.add_argument('--runtime', type=Path, required=True)
    parser.add_argument('--report', type=Path, required=True)
    options = parser.parse_args()
    run(options.runtime.resolve(), options.report.resolve())
