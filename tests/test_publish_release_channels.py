import contextlib
import hashlib
import io
import json
from pathlib import Path
import sys
import tempfile
import unittest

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


if __name__ == '__main__':
    unittest.main()