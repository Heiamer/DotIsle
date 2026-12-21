import contextlib
import hashlib
import io
import json
from pathlib import Path
import sys
import tempfile
import unittest
from unittest import mock

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / 'build'))
import publish_release_channels as channels


class PublishReleaseChannelTests(unittest.TestCase):
    def setUp(self):
        self.temp = tempfile.TemporaryDirectory()
        self.addCleanup(self.temp.cleanup)
        self.root = Path(self.temp.name)
        self.version = '5.5.5'
        self.assets = self.root / 'gitee-ota'
        self.assets.mkdir()
        self.archive = self.assets / f'LyricIsland-{self.version}-Portable.zip'
        self.archive.write_bytes(b'portable-archive')
        self.checksum = self.assets / f'LyricIsland-{self.version}-SHA256.txt'
        self.checksum.write_text(
            f'{hashlib.sha256(self.archive.read_bytes()).hexdigest()}  {self.archive.name}\n',
            encoding='utf-8')
        self.notes = self.root / f'DotIsle-{self.version}-Notes.md'
        self.notes.write_text('# 点屿\n\n- tests.\n', encoding='utf-8')
        self.sources = self.root / 'UpdateSources.json'
        self.sources.write_text(json.dumps({
            'giteeRepository': 'https://gitee.com/heiamer/DotIsle',
            'gitcodeRepository': 'https://gitcode.com/Heiamer/DotIsle',
        }), encoding='utf-8')

    def test_repository_urls_and_endpoints_are_derived_from_update_sources(self):
        sources = channels.load_sources(self.sources)
        self.assertEqual(sources['gitee']['owner'], 'heiamer')
        self.assertEqual(sources['gitee']['repo'], 'DotIsle')
        self.assertEqual(sources['gitcode']['host'], 'gitcode.com')
        self.assertEqual(
            channels.release_lookup_url(sources['gitcode'], self.version),
            'https://gitcode.com/api/v5/repos/Heiamer/DotIsle/releases/tags/v5.5.5')

    def test_collects_and_verifies_the_mirror_assets(self):
        archive, checksum, digest = channels.verify_checksum(self.assets, self.version)
        self.assertEqual(archive.name, self.archive.name)
        self.assertEqual(digest, hashlib.sha256(self.archive.read_bytes()).hexdigest())
        self.archive.write_bytes(b'tampered')
        with self.assertRaisesRegex(ValueError, 'Checksum mismatch'):
            channels.verify_checksum(self.assets, self.version)

    def test_builds_release_payload(self):
        payload = channels.build_release_payload(self.version, '- notes')
        self.assertEqual(payload['tag_name'], 'v5.5.5')
        self.assertEqual(payload['target_commitish'], 'v5.5.5')
        self.assertEqual(payload['prerelease'], 'false')
        self.assertIn('DotIsle 5.5.5', payload['name'])
        self.assertEqual(payload['body'], '- notes')

    def test_dry_run_skips_network_and_reports_endpoints(self):
        original = channels.http_request
        channels.http_request = lambda *args, **kwargs: self.fail('network request attempted')
        self.addCleanup(setattr, channels, 'http_request', original)
        output = io.StringIO()
        with contextlib.redirect_stdout(output):
            code = channels.main([
                '--version', self.version,
                '--assets-dir', str(self.assets),
                '--notes-file', str(self.notes),
                '--sources', str(self.sources),
                '--dry-run',
            ])
        self.assertEqual(code, 0)
        text = output.getvalue()
        self.assertIn('[gitee]', text)
        self.assertIn('[gitcode]', text)
        self.assertIn('releases/tags/v5.5.5', text)
        self.assertIn('Dry-run complete', text)

    def test_publish_fails_fast_without_tokens(self):
        env = {'GITEE_TOKEN': '', 'GITCODE_TOKEN': ''}
        original = channels.os.environ
        channels.os.environ = env
        self.addCleanup(setattr, channels.os, 'environ', original)
        with self.assertRaisesRegex(ValueError, 'Missing tokens'):
            channels.publish(self.version, self.assets, self.notes, self.sources, self.root)


TAG = 'v5.5.5'
TAG_OBJECT = '1' * 40
COMMIT = '2' * 40
OTHER = '3' * 40


def ls_remote(*entries):
    return ''.join('%s\t%s\n' % (sha, ref) for sha, ref in entries)


class ParseRemoteTagOutputTests(unittest.TestCase):
    def test_prefers_peeled_commit_for_annotated_tag(self):
        output = ls_remote((TAG_OBJECT, 'refs/tags/v5.5.5'), (COMMIT, 'refs/tags/v5.5.5^{}'))
        self.assertEqual(channels.parse_remote_tag_output(output, TAG), COMMIT)

    def test_uses_plain_commit_for_lightweight_tag(self):
        self.assertEqual(channels.parse_remote_tag_output(ls_remote((COMMIT, 'refs/tags/v5.5.5')), TAG), COMMIT)

    def test_missing_tag_returns_empty(self):
        self.assertEqual(channels.parse_remote_tag_output('', TAG), '')


class EnsureTagTests(unittest.TestCase):
    def ensure(self, remote_output, local_output):
        results = [
            mock.Mock(returncode=0, stdout=remote_output, stderr=''),
            mock.Mock(returncode=0, stdout=local_output, stderr=''),
        ]
        source = {'host': 'gitcode.com', 'owner': 'Heiamer', 'repo': 'Dotisle'}
        with mock.patch.object(channels.subprocess, 'run', side_effect=results) as run:
            channels.ensure_tag('gitcode', source, TAG, 'token', Path('.'))
        return [entry.args[0] for entry in run.call_args_list]

    def test_annotated_remote_and_lightweight_local_match(self):
        output = ls_remote((TAG_OBJECT, 'refs/tags/v5.5.5'), (COMMIT, 'refs/tags/v5.5.5^{}'))
        commands = self.ensure(output, COMMIT + '\n')
        self.assertEqual(commands[0][-2:], ['refs/tags/v5.5.5', 'refs/tags/v5.5.5^{}'])
        self.assertEqual(commands[1], ['git', 'rev-parse', 'v5.5.5^{}'])

    def test_lightweight_remote_and_annotated_local_match(self):
        commands = self.ensure(ls_remote((COMMIT, 'refs/tags/v5.5.5')), COMMIT + '\n')
        self.assertEqual(commands[1], ['git', 'rev-parse', 'v5.5.5^{}'])

    def test_mismatched_commits_still_fail(self):
        with self.assertRaises(ValueError):
            self.ensure(ls_remote((COMMIT, 'refs/tags/v5.5.5')), OTHER + '\n')


SPECIAL_TOKEN = 'tok+en/with=special%2Fchars'
SPECIAL_TOKEN_QUOTED = 'tok%2Ben%2Fwith%3Dspecial%252Fchars'
SPECIAL_TOKEN_QUOTED_LOWER = SPECIAL_TOKEN_QUOTED.lower()


def _assert_no_token_leaks(test_case, text, token=SPECIAL_TOKEN, owner='Heiamer'):
    import base64
    import urllib.parse

    candidates = {
        token,
        urllib.parse.quote(token, safe=''),
        urllib.parse.quote(token, safe='/'),
        urllib.parse.quote_plus(token),
        urllib.parse.quote(token, safe='').lower(),
        base64.b64encode(token.encode('utf-8')).decode('ascii'),
        base64.b64encode(f'{owner}:{token}'.encode('utf-8')).decode('ascii'),
    }
    for leaked in candidates:
        test_case.assertNotIn(leaked, text, f'Leaked secret variant {leaked!r} in: {text!r}')


class GitCredentialIsolationTests(unittest.TestCase):
    def setUp(self):
        self.source = {'host': 'gitcode.com', 'owner': 'Heiamer', 'repo': 'DotIsle'}

    def test_git_push_url_never_embeds_token(self):
        url = channels.git_push_url(self.source, SPECIAL_TOKEN)
        self.assertEqual(url, 'https://gitcode.com/Heiamer/DotIsle.git')
        _assert_no_token_leaks(self, url)

    def test_git_ls_remote_and_push_commands_never_contain_token_in_argv(self):
        results = [
            mock.Mock(returncode=0, stdout='', stderr=''),
            mock.Mock(returncode=0, stdout=COMMIT + '\n', stderr=''),
            mock.Mock(returncode=0, stdout='', stderr=''),
        ]
        output = io.StringIO()
        with mock.patch.object(channels.subprocess, 'run', side_effect=results) as run:
            with contextlib.redirect_stdout(output):
                channels.ensure_tag('gitee', self.source, TAG, SPECIAL_TOKEN, Path('.'))

        ls_call = run.call_args_list[0]
        push_call = run.call_args_list[2]
        for call_entry in (ls_call, push_call):
            cmd = call_entry.args[0]
            cmd_joined = ' '.join(cmd)
            _assert_no_token_leaks(self, cmd_joined)
            self.assertIn('https://gitcode.com/Heiamer/DotIsle.git', cmd)
            env = call_entry.kwargs.get('env') or {}
            self.assertEqual(env.get('GIT_TERMINAL_PROMPT'), '0')
            count = int(env['GIT_CONFIG_COUNT'])
            self.assertGreaterEqual(count, 1)
            key = env[f'GIT_CONFIG_KEY_{count - 1}']
            val = env[f'GIT_CONFIG_VALUE_{count - 1}']
            self.assertEqual(key, 'http.https://gitcode.com/.extraHeader')
            self.assertTrue(val.startswith('Authorization: Basic '))

        _assert_no_token_leaks(self, output.getvalue())

    def test_git_auth_env_preserves_existing_git_config_entries(self):
        base = {
            'GIT_CONFIG_COUNT': '1',
            'GIT_CONFIG_KEY_0': 'core.autocrlf',
            'GIT_CONFIG_VALUE_0': 'false',
        }
        env = channels.git_auth_env(self.source, SPECIAL_TOKEN, base_env=base)
        self.assertEqual(env['GIT_CONFIG_COUNT'], '2')
        self.assertEqual(env['GIT_CONFIG_KEY_0'], 'core.autocrlf')
        self.assertEqual(env['GIT_CONFIG_KEY_1'], 'http.https://gitcode.com/.extraHeader')

    def test_git_push_stderr_is_sanitized_before_500_char_truncation(self):
        prefix = 'x' * 490
        raw_stderr = (
            f'{prefix}{SPECIAL_TOKEN} '
            f'https://Heiamer:{SPECIAL_TOKEN_QUOTED}@gitcode.com/Heiamer/DotIsle.git '
            f'Authorization: Basic {channels.git_basic_credentials(self.source, SPECIAL_TOKEN)}'
        )
        results = [
            mock.Mock(returncode=0, stdout='', stderr=''),
            mock.Mock(returncode=0, stdout=COMMIT + '\n', stderr=''),
            mock.Mock(returncode=1, stdout='', stderr=raw_stderr),
        ]
        output = io.StringIO()
        with mock.patch.object(channels.subprocess, 'run', side_effect=results):
            with contextlib.redirect_stdout(output):
                channels.ensure_tag('gitee', self.source, TAG, SPECIAL_TOKEN, Path('.'))

        printed = output.getvalue()
        _assert_no_token_leaks(self, printed)
        self.assertNotIn(SPECIAL_TOKEN[:8], printed)
        self.assertIn('warning: tag push was rejected:', printed)


class SecretSanitizationTests(unittest.TestCase):
    def test_sanitize_secret_text_covers_all_token_and_header_forms(self):
        sample = (
            f'raw={SPECIAL_TOKEN} '
            f'quoted={SPECIAL_TOKEN_QUOTED} '
            f'lower={SPECIAL_TOKEN_QUOTED_LOWER} '
            f'url=https://Heiamer:{SPECIAL_TOKEN_QUOTED}@gitee.com/heiamer/DotIsle.git '
            f'query=https://gitee.com/api/v5/repos/a/b?access_token={SPECIAL_TOKEN_QUOTED}&x=1 '
            f'h1="Authorization: Basic dXNlcjpwYXNz" '
            f'h2="Authorization: Bearer {SPECIAL_TOKEN}" '
            f'h3="PRIVATE-TOKEN: {SPECIAL_TOKEN}"'
        )
        cleaned = channels.sanitize_secret_text(sample, (SPECIAL_TOKEN,))
        _assert_no_token_leaks(self, cleaned)
        self.assertNotIn('dXNlcjpwYXNz', cleaned)
        self.assertIn('https://***@gitee.com/heiamer/DotIsle.git', cleaned)
        self.assertIn('access_token=***', cleaned)
        self.assertIn('Authorization: Basic ***', cleaned)
        self.assertIn('Authorization: Bearer ***', cleaned)
        self.assertIn('PRIVATE-TOKEN: ***', cleaned)

    def test_http_request_sanitizes_http_4xx_5xx_and_urlerror(self):
        import urllib.error

        # 4xx HTTPError echoing raw + URL-encoded token + headers
        raw_err_body = (
            f'denied for access_token={SPECIAL_TOKEN_QUOTED} '
            f'raw={SPECIAL_TOKEN} PRIVATE-TOKEN: {SPECIAL_TOKEN}'
        ).encode('utf-8')
        http_err = urllib.error.HTTPError(
            url='https://gitcode.com/api/v5/repos/Heiamer/DotIsle/releases',
            code=401,
            msg='Unauthorized',
            hdrs={},
            fp=io.BytesIO(raw_err_body),
        )
        with mock.patch.object(channels.urllib.request, 'urlopen', side_effect=http_err):
            status, body = channels.http_request(
                'https://gitcode.com/api/v5/repos/Heiamer/DotIsle/releases',
                headers=channels.api_auth_headers(SPECIAL_TOKEN, channel='gitcode'),
            )
        self.assertEqual(status, 401)
        _assert_no_token_leaks(self, body)

        # URLError with URL-encoded secret in reason
        url_err = urllib.error.URLError(
            f'connect failed to https://Heiamer:{SPECIAL_TOKEN_QUOTED}@gitcode.com/api?access_token={SPECIAL_TOKEN_QUOTED_LOWER}'
        )
        with mock.patch.object(channels.urllib.request, 'urlopen', side_effect=url_err):
            with self.assertRaises(urllib.error.URLError) as ctx:
                channels.http_request(
                    'https://gitcode.com/api/v5/repos/Heiamer/DotIsle/releases',
                    headers=channels.api_auth_headers(SPECIAL_TOKEN, channel='gitcode'),
                )
        _assert_no_token_leaks(self, str(ctx.exception))

    def test_nested_exception_chain_is_fully_sanitized(self):
        import urllib.error

        try:
            try:
                raise urllib.error.URLError(f'inner https://u:{SPECIAL_TOKEN_QUOTED}@gitee.com')
            except urllib.error.URLError as inner:
                raise RuntimeError(f'outer Authorization: Bearer {SPECIAL_TOKEN}') from inner
        except RuntimeError as outer:
            formatted = channels.format_sanitized_exception(outer, (SPECIAL_TOKEN,))
        _assert_no_token_leaks(self, formatted)
        self.assertIn('Authorization: Bearer ***', formatted)
        self.assertIn('https://***@gitee.com', formatted)

    def test_top_level_main_sanitizes_uncaught_exception_from_env_secrets(self):
        with tempfile.TemporaryDirectory() as tmp:
            root = Path(tmp)
            assets = root / 'assets'
            assets.mkdir()
            output = io.StringIO()
            env = {'GITEE_TOKEN': SPECIAL_TOKEN, 'GITCODE_TOKEN': SPECIAL_TOKEN}
            with mock.patch.dict(channels.os.environ, env, clear=False):
                with mock.patch.object(
                    channels,
                    'publish',
                    side_effect=RuntimeError(f'boom {SPECIAL_TOKEN} {SPECIAL_TOKEN_QUOTED}'),
                ):
                    with contextlib.redirect_stdout(output):
                        code = channels.main([
                            '--version', '5.5.5',
                            '--assets-dir', str(assets),
                        ])
            self.assertEqual(code, 1)
            _assert_no_token_leaks(self, output.getvalue())


class ApiHeaderAuthAndMalformedResponseTests(unittest.TestCase):
    def setUp(self):
        self.temp = tempfile.TemporaryDirectory()
        self.addCleanup(self.temp.cleanup)
        self.asset = Path(self.temp.name) / 'LyricIsland-5.5.5-Portable.zip'
        self.asset.write_bytes(b'zip-payload')
        self.gitee = {'host': 'gitee.com', 'owner': 'heiamer', 'repo': 'DotIsle'}
        self.gitcode = {'host': 'gitcode.com', 'owner': 'Heiamer', 'repo': 'DotIsle'}

    def test_all_api_calls_use_headers_instead_of_query_access_token(self):
        calls = []

        def fake_http(url, method='GET', data=None, headers=None, secrets=None):
            calls.append((method, url, headers or {}))
            if 'upload_url' in url:
                return 200, json.dumps({'url': 'https://storage.example.invalid/put-object', 'headers': {'X-Test': '1'}})
            if method == 'PUT':
                return 200, ''
            if 'attach_files' in url and method == 'GET':
                return 200, json.dumps([{'name': self.asset.name}])
            if method == 'DELETE':
                return 204, ''
            return 200, json.dumps({'id': 42})

        with mock.patch.object(channels, 'http_request', side_effect=fake_http):
            channels.find_release(self.gitee, '5.5.5', SPECIAL_TOKEN)
            channels.list_attachment_names(self.gitee, 42, SPECIAL_TOKEN)
            channels.delete_gitcode_attachment(self.gitcode, 'v5.5.5', 99, self.asset.name, SPECIAL_TOKEN)
            channels.upload_asset_gitcode(self.gitcode, 'v5.5.5', self.asset, SPECIAL_TOKEN)
            channels.delete_release('gitcode', self.gitcode, {'id': None}, 'v5.5.5', SPECIAL_TOKEN)
            channels.create_release(self.gitee, '5.5.5', 'notes', SPECIAL_TOKEN)
            channels.update_release_body(self.gitee, {'id': 42}, 'notes', SPECIAL_TOKEN)
            channels.upload_asset('gitee', self.gitee, 42, self.asset, SPECIAL_TOKEN)

        for method, url, headers in calls:
            self.assertNotIn('access_token', url, f'access_token found in URL: {url}')
            _assert_no_token_leaks(self, url)
            if method != 'PUT':
                self.assertEqual(headers.get('Authorization'), f'Bearer {SPECIAL_TOKEN}')
                if 'gitcode.com' in url:
                    self.assertEqual(headers.get('PRIVATE-TOKEN'), SPECIAL_TOKEN)
            else:
                # Pre-signed object storage PUT must not receive mirror API tokens
                self.assertNotIn('Authorization', headers)
                self.assertNotIn('PRIVATE-TOKEN', headers)

    def test_empty_and_malformed_json_responses_raise_sanitized_errors(self):
        with mock.patch.object(channels, 'http_request', return_value=(200, '')):
            with self.assertRaisesRegex(ValueError, 'invalid JSON'):
                channels.find_release(self.gitee, '5.5.5', SPECIAL_TOKEN)

        with mock.patch.object(channels, 'http_request', return_value=(200, f'not-json {SPECIAL_TOKEN}')):
            with self.assertRaises(ValueError) as ctx:
                channels.list_attachment_names(self.gitee, 42, SPECIAL_TOKEN)
            _assert_no_token_leaks(self, str(ctx.exception))

        with mock.patch.object(channels, 'http_request', return_value=(200, '[]')):
            with self.assertRaisesRegex(ValueError, 'unexpected JSON payload'):
                channels.find_release(self.gitee, '5.5.5', SPECIAL_TOKEN)

    def test_upload_asset_gitcode_rejects_non_http_put_url_and_sanitizes_5xx(self):
        malicious = json.dumps({'url': 'file:///etc/passwd', 'token': SPECIAL_TOKEN})
        with mock.patch.object(channels, 'http_request', return_value=(200, malicious)):
            with self.assertRaises(ValueError) as ctx:
                channels.upload_asset_gitcode(self.gitcode, 'v5.5.5', self.asset, SPECIAL_TOKEN)
            self.assertIn('missing valid http(s) url', str(ctx.exception))
            _assert_no_token_leaks(self, str(ctx.exception))

        with mock.patch.object(channels, 'UPLOAD_ATTEMPTS', 2), \
                mock.patch.object(channels.time, 'sleep'), \
                mock.patch.object(
                    channels,
                    'http_request',
                    return_value=(503, f'upstream error {SPECIAL_TOKEN} {SPECIAL_TOKEN_QUOTED}'),
                ):
            output = io.StringIO()
            with contextlib.redirect_stdout(output):
                with self.assertRaises(ValueError) as ctx:
                    channels.upload_asset_gitcode(self.gitcode, 'v5.5.5', self.asset, SPECIAL_TOKEN)
            _assert_no_token_leaks(self, str(ctx.exception))
            _assert_no_token_leaks(self, output.getvalue())


class TimeoutAndMirrorFailureResilienceTests(unittest.TestCase):
    def setUp(self):
        self.temp = tempfile.TemporaryDirectory()
        self.addCleanup(self.temp.cleanup)
        self.root = Path(self.temp.name)
        self.version = '5.5.5'
        self.assets = self.root / 'mirror-ota'
        self.assets.mkdir()
        self.archive = self.assets / f'LyricIsland-{self.version}-Portable.zip'
        self.archive.write_bytes(b'portable-archive')
        self.checksum = self.assets / f'LyricIsland-{self.version}-SHA256.txt'
        self.checksum.write_text(
            f'{hashlib.sha256(self.archive.read_bytes()).hexdigest()}  {self.archive.name}\n',
            encoding='utf-8')
        self.notes = self.root / f'DotIsle-{self.version}-Notes.md'
        self.notes.write_text('# 点屿\n\n- tests.\n', encoding='utf-8')
        self.sources = self.root / 'UpdateSources.json'
        self.sources.write_text(json.dumps({
            'giteeRepository': 'https://gitee.com/heiamer/DotIsle',
            'gitcodeRepository': 'https://gitcode.com/Heiamer/DotIsle',
        }), encoding='utf-8')

    def test_tag_sync_timeout_env_override_and_strict_validation(self):
        with mock.patch.dict(channels.os.environ, {'DOTISLE_TAG_SYNC_TIMEOUT': '45'}, clear=False):
            self.assertEqual(channels.tag_sync_timeout(), 45)

        for bad in ('0', '-10', 'abc', '1.5'):
            with mock.patch.dict(channels.os.environ, {'DOTISLE_TAG_SYNC_TIMEOUT': bad}, clear=False):
                with self.assertRaisesRegex(ValueError, 'DOTISLE_TAG_SYNC_TIMEOUT'):
                    channels.tag_sync_timeout()

    def test_partial_mirror_failure_strict_vs_allow_mirror_failure_and_step_summary(self):
        summary_file = self.root / 'step_summary.md'

        def fake_run_channel(channel, *args, **kwargs):
            if channel == 'gitcode':
                raise ValueError(f'GitCode down for {SPECIAL_TOKEN}')

        env = {
            'GITEE_TOKEN': SPECIAL_TOKEN,
            'GITCODE_TOKEN': SPECIAL_TOKEN,
            'GITHUB_STEP_SUMMARY': str(summary_file),
        }

        # Default strict mode must raise ValueError
        output_strict = io.StringIO()
        with mock.patch.dict(channels.os.environ, env, clear=False):
            with mock.patch.object(channels, 'run_channel', side_effect=fake_run_channel):
                with contextlib.redirect_stdout(output_strict):
                    with self.assertRaisesRegex(ValueError, 'PARTIAL_FAILURE.*gitcode'):
                        channels.publish(
                            self.version, self.assets, self.notes, self.sources, self.root,
                            allow_mirror_failure=False,
                        )
        _assert_no_token_leaks(self, output_strict.getvalue())

        # --allow-mirror-failure reports honest PARTIAL_FAILURE and returns 0 with retry command
        summary_file.write_text('', encoding='utf-8')
        output_relaxed = io.StringIO()
        with mock.patch.dict(channels.os.environ, env, clear=False):
            with mock.patch.object(channels, 'run_channel', side_effect=fake_run_channel):
                with contextlib.redirect_stdout(output_relaxed):
                    code = channels.main([
                        '--version', self.version,
                        '--assets-dir', str(self.assets),
                        '--notes-file', str(self.notes),
                        '--sources', str(self.sources),
                        '--allow-mirror-failure',
                    ])
        self.assertEqual(code, 0)
        text = output_relaxed.getvalue()
        summary = summary_file.read_text(encoding='utf-8')
        for blob in (text, summary):
            _assert_no_token_leaks(self, blob)
            self.assertIn('PARTIAL_FAILURE', blob)
            self.assertIn('`gitee`: SUCCEEDED', blob)
            self.assertIn('`gitcode`: FAILED', blob)
            self.assertIn('--channels gitcode', blob)

    def test_windows_gbk_console_utf8_safety(self):
        raw_buf = io.BytesIO()
        gbk_stream = io.TextIOWrapper(raw_buf, encoding='gbk', errors='strict')
        with mock.patch.object(channels.sys, 'stdout', gbk_stream), \
                mock.patch.object(channels.sys, 'stderr', gbk_stream):
            channels.configure_utf8_io()
            gbk_stream.write('第 1 次上传 点屿 DotIsle 🚀\n')
            gbk_stream.flush()
        decoded = raw_buf.getvalue().decode('utf-8')
        self.assertIn('点屿 DotIsle', decoded)


if __name__ == '__main__':
    unittest.main()
