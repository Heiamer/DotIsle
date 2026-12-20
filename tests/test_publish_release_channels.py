import contextlib
import hashlib
import io
import json
import sys
import tempfile
import unittest
from pathlib import Path
from unittest import mock

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / 'build'))
import publish_release_channels as channels
import sign_manifest as sm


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
            f'{hashlib.sha256(self.archive.read_bytes()).hexdigest()}  {self.archive.name}\n', encoding='utf-8'
        )
        priv_pem, _, _ = sm.generate_keypair_pem()
        self.sig = self.assets / f'LyricIsland-{self.version}-SHA256.txt.sig'
        self.sig.write_text(sm.sign_manifest_bytes(self.checksum.read_bytes(), priv_pem), encoding='ascii')
        self.notes = self.root / f'DotIsle-{self.version}-Notes.md'
        self.notes.write_text('# 点屿\n\n- tests.\n', encoding='utf-8')
        self.sources = self.root / 'UpdateSources.json'
        self.sources.write_text(
            json.dumps(
                {
                    'giteeRepository': 'https://gitee.com/heiamer/DotIsle',
                    'gitcodeRepository': 'https://gitcode.com/Heiamer/DotIsle',
                }
            ),
            encoding='utf-8',
        )

    def test_repository_urls_and_endpoints_are_derived_from_update_sources(self):
        sources = channels.load_sources(self.sources)
        self.assertEqual(sources['gitee']['owner'], 'heiamer')
        self.assertEqual(sources['gitee']['repo'], 'DotIsle')
        self.assertEqual(sources['gitcode']['host'], 'gitcode.com')
        self.assertEqual(
            channels.release_lookup_url(sources['gitcode'], self.version),
            'https://gitcode.com/api/v5/repos/Heiamer/DotIsle/releases/tags/v5.5.5',
        )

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
            code = channels.main(
                [
                    '--version',
                    self.version,
                    '--assets-dir',
                    str(self.assets),
                    '--notes-file',
                    str(self.notes),
                    '--sources',
                    str(self.sources),
                    '--dry-run',
                ]
            )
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

    def test_mirror_upload_assets_requires_valid_non_ephemeral_signature(self):
        assets = channels.mirror_upload_assets(self.archive, self.checksum)
        self.assertEqual([p.name for p in assets], [self.archive.name, self.checksum.name, self.sig.name])

        # Reject ephemeral signature
        priv_pem, _, _ = sm.generate_keypair_pem()
        self.sig.write_text(
            sm.sign_manifest_bytes(self.checksum.read_bytes(), priv_pem, key_id=sm.EPHEMERAL_KEY_ID),
            encoding='ascii',
        )
        with self.assertRaisesRegex(ValueError, 'ephemeral'):
            channels.mirror_upload_assets(self.archive, self.checksum)

        # Reject malformed signature
        self.sig.write_text('not-a-valid-signature\n', encoding='ascii')
        with self.assertRaisesRegex(ValueError, 'Invalid detached signature'):
            channels.mirror_upload_assets(self.archive, self.checksum)

        # Reject missing signature
        self.sig.unlink()
        with self.assertRaisesRegex(ValueError, 'Missing detached signature'):
            channels.mirror_upload_assets(self.archive, self.checksum)


TAG = 'v5.5.5'
TAG_OBJECT = '1' * 40
COMMIT = '2' * 40
OTHER = '3' * 40


def ls_remote(*entries):
    return ''.join(f'{sha}\t{ref}\n' for sha, ref in entries)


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

    def test_rejected_push_stderr_masks_url_encoded_token(self):
        raw_token = 'tok/en+sec@ret=123'
        source = {'host': 'gitee.com', 'owner': 'heiamer', 'repo': 'abc'}
        push_url = channels.git_push_url(source, raw_token)
        encoded_token = channels.urllib.parse.quote(raw_token, safe='')
        self.assertIn(encoded_token, push_url)
        stderr = f'remote: error: hook declined\nfatal: unable to access \'{push_url}\': The requested URL returned error: 403\n'
        results = [
            mock.Mock(returncode=0, stdout='', stderr=''),
            mock.Mock(returncode=0, stdout=COMMIT + '\n', stderr=''),
            mock.Mock(returncode=1, stdout='', stderr=stderr),
        ]
        output = io.StringIO()
        with (
            mock.patch.object(channels.subprocess, 'run', side_effect=results),
            contextlib.redirect_stdout(output),
        ):
            channels.ensure_tag('gitee', source, TAG, raw_token, Path('.'))
        text = output.getvalue()
        self.assertIn('//***@gitee.com/heiamer/abc.git', text)
        self.assertNotIn(raw_token, text)
        self.assertNotIn(encoded_token, text)
        self.assertIn('remote: error: hook declined', text)

    def test_mask_url_does_not_span_whitespace_or_newlines(self):
        sample = 'line1 //not-a-cred\nline2 user@example.com\nhttps://owner:tok%2F1@gitcode.com/o/r.git'
        masked = channels.mask_url(sample)
        self.assertIn('line1 //not-a-cred\nline2 user@example.com', masked)
        self.assertIn('https://***@gitcode.com/o/r.git', masked)
        self.assertNotIn('tok%2F1', masked)


if __name__ == '__main__':
    unittest.main()
