import base64
import contextlib
import hashlib
import io
import json
import sys
import tempfile
import unittest
import urllib.error
import urllib.parse
from pathlib import Path
from unittest import mock

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / "build"))
import publish_release_channels as channels

SPECIAL_TOKEN = "tok+en/123=45%67"
SPECIAL_TOKEN_ENCODED = urllib.parse.quote(SPECIAL_TOKEN, safe="")


class PublishReleaseChannelTests(unittest.TestCase):
    def setUp(self):
        self.temp = tempfile.TemporaryDirectory()
        self.addCleanup(self.temp.cleanup)
        self.root = Path(self.temp.name)
        self.version = "5.5.5"
        self.assets = self.root / "gitee-ota"
        self.assets.mkdir()
        self.archive = self.assets / f"LyricIsland-{self.version}-Portable.zip"
        self.archive.write_bytes(b"portable-archive")
        self.checksum = self.assets / f"LyricIsland-{self.version}-SHA256.txt"
        self.checksum.write_text(
            f"{hashlib.sha256(self.archive.read_bytes()).hexdigest()}  {self.archive.name}\n",
            encoding="utf-8",
        )
        self.notes = self.root / f"DotIsle-{self.version}-Notes.md"
        self.notes.write_text("# 点屿\n\n- tests.\n", encoding="utf-8")
        self.sources = self.root / "UpdateSources.json"
        self.sources.write_text(
            json.dumps(
                {
                    "giteeRepository": "https://gitee.com/heiamer/DotIsle",
                    "gitcodeRepository": "https://gitcode.com/Heiamer/DotIsle",
                }
            ),
            encoding="utf-8",
        )

    def test_repository_urls_and_endpoints_are_derived_from_update_sources(self):
        sources = channels.load_sources(self.sources)
        self.assertEqual(sources["gitee"]["owner"], "heiamer")
        self.assertEqual(sources["gitee"]["repo"], "DotIsle")
        self.assertEqual(sources["gitcode"]["host"], "gitcode.com")
        self.assertEqual(
            channels.release_lookup_url(sources["gitcode"], self.version),
            "https://gitcode.com/api/v5/repos/Heiamer/DotIsle/releases/tags/v5.5.5",
        )

    def test_collects_and_verifies_the_mirror_assets(self):
        archive, _checksum, digest = channels.verify_checksum(self.assets, self.version)
        self.assertEqual(archive.name, self.archive.name)
        self.assertEqual(digest, hashlib.sha256(self.archive.read_bytes()).hexdigest())
        self.archive.write_bytes(b"tampered")
        with self.assertRaisesRegex(ValueError, "Checksum mismatch"):
            channels.verify_checksum(self.assets, self.version)

    def test_builds_release_payload(self):
        payload = channels.build_release_payload(self.version, "- notes")
        self.assertEqual(payload["tag_name"], "v5.5.5")
        self.assertEqual(payload["target_commitish"], "v5.5.5")
        self.assertEqual(payload["prerelease"], "false")
        self.assertIn("DotIsle 5.5.5", payload["name"])
        self.assertEqual(payload["body"], "- notes")

    def test_dry_run_skips_network_and_reports_endpoints(self):
        original = channels.http_request
        channels.http_request = lambda *args, **kwargs: self.fail(
            "network request attempted"
        )
        self.addCleanup(setattr, channels, "http_request", original)
        output = io.StringIO()
        with contextlib.redirect_stdout(output):
            code = channels.main(
                [
                    "--version",
                    self.version,
                    "--assets-dir",
                    str(self.assets),
                    "--notes-file",
                    str(self.notes),
                    "--sources",
                    str(self.sources),
                    "--dry-run",
                ]
            )
        self.assertEqual(code, 0)
        text = output.getvalue()
        self.assertIn("[gitee]", text)
        self.assertIn("[gitcode]", text)
        self.assertIn("releases/tags/v5.5.5", text)
        self.assertIn("DOTISLE_TAG_SYNC_TIMEOUT", text)
        self.assertIn("Dry-run complete", text)

    def test_publish_fails_fast_without_tokens(self):
        env = {"GITEE_TOKEN": "", "GITCODE_TOKEN": ""}
        original = channels.os.environ
        channels.os.environ = env
        self.addCleanup(setattr, channels.os, "environ", original)
        with self.assertRaisesRegex(ValueError, "Missing tokens"):
            channels.publish(
                self.version, self.assets, self.notes, self.sources, self.root
            )

    def test_main_sanitizes_top_level_exception_output(self):
        output = io.StringIO()
        leaked_error = RuntimeError(
            f"fatal: raw={SPECIAL_TOKEN} enc={SPECIAL_TOKEN_ENCODED} "
            f"Authorization: Bearer {SPECIAL_TOKEN} ?access_token={SPECIAL_TOKEN_ENCODED}"
        )
        with (
            mock.patch.dict(
                channels.os.environ, {"GITEE_TOKEN": SPECIAL_TOKEN}, clear=False
            ),
            mock.patch.object(channels, "publish", side_effect=leaked_error),
            contextlib.redirect_stdout(output),
        ):
            code = channels.main(
                [
                    "--version",
                    self.version,
                    "--assets-dir",
                    str(self.assets),
                    "--notes-file",
                    str(self.notes),
                    "--sources",
                    str(self.sources),
                ]
            )
        self.assertEqual(code, 1)
        text = output.getvalue()
        self.assertIn("Error:", text)
        self.assertNotIn(SPECIAL_TOKEN, text)
        self.assertNotIn(SPECIAL_TOKEN_ENCODED, text)
        self.assertNotIn(SPECIAL_TOKEN_ENCODED.lower(), text)

    def test_configure_utf8_io_reconfigures_stdout_and_stderr(self):
        fake_stdout = mock.Mock()
        fake_stderr = mock.Mock()
        fake_stderr.reconfigure.side_effect = OSError("unsupported")
        with (
            mock.patch.object(channels.sys, "stdout", fake_stdout),
            mock.patch.object(channels.sys, "stderr", fake_stderr),
        ):
            channels.configure_utf8_io()
        fake_stdout.reconfigure.assert_called_once_with(
            encoding="utf-8", errors="replace"
        )
        fake_stderr.reconfigure.assert_called_once_with(
            encoding="utf-8", errors="replace"
        )


TAG = "v5.5.5"
TAG_OBJECT = "1" * 40
COMMIT = "2" * 40
OTHER = "3" * 40


def ls_remote(*entries):
    return "".join(f"{sha}\t{ref}\n" for sha, ref in entries)


class ParseRemoteTagOutputTests(unittest.TestCase):
    def test_prefers_peeled_commit_for_annotated_tag(self):
        output = ls_remote(
            (TAG_OBJECT, "refs/tags/v5.5.5"), (COMMIT, "refs/tags/v5.5.5^{}")
        )
        self.assertEqual(channels.parse_remote_tag_output(output, TAG), COMMIT)

    def test_uses_plain_commit_for_lightweight_tag(self):
        self.assertEqual(
            channels.parse_remote_tag_output(
                ls_remote((COMMIT, "refs/tags/v5.5.5")), TAG
            ),
            COMMIT,
        )

    def test_missing_tag_returns_empty(self):
        self.assertEqual(channels.parse_remote_tag_output("", TAG), "")


class EnsureTagTests(unittest.TestCase):
    def ensure(self, remote_output, local_output, token="token"):
        results = [
            mock.Mock(returncode=0, stdout=remote_output, stderr=""),
            mock.Mock(returncode=0, stdout=local_output, stderr=""),
        ]
        source = {"host": "gitcode.com", "owner": "Heiamer", "repo": "Dotisle"}
        with mock.patch.object(channels.subprocess, "run", side_effect=results) as run:
            channels.ensure_tag("gitcode", source, TAG, token, Path("."))
        return [entry.args[0] for entry in run.call_args_list]

    def test_annotated_remote_and_lightweight_local_match(self):
        output = ls_remote(
            (TAG_OBJECT, "refs/tags/v5.5.5"), (COMMIT, "refs/tags/v5.5.5^{}")
        )
        commands = self.ensure(output, COMMIT + "\n")
        self.assertEqual(commands[0][-2:], ["refs/tags/v5.5.5", "refs/tags/v5.5.5^{}"])
        self.assertEqual(commands[1], ["git", "rev-parse", "v5.5.5^{}"])

    def test_lightweight_remote_and_annotated_local_match(self):
        commands = self.ensure(ls_remote((COMMIT, "refs/tags/v5.5.5")), COMMIT + "\n")
        self.assertEqual(commands[1], ["git", "rev-parse", "v5.5.5^{}"])

    def test_mismatched_commits_still_fail(self):
        with self.assertRaises(ValueError):
            self.ensure(ls_remote((COMMIT, "refs/tags/v5.5.5")), OTHER + "\n")

    def test_git_ls_remote_and_push_never_embed_token_in_remote_url(self):
        source = {"host": "gitee.com", "owner": "heiamer", "repo": "DotIsle"}
        results = [
            mock.Mock(returncode=0, stdout="", stderr=""),
            mock.Mock(returncode=0, stdout=COMMIT + "\n", stderr=""),
            mock.Mock(returncode=0, stdout="", stderr=""),
        ]
        with mock.patch.object(channels.subprocess, "run", side_effect=results) as run:
            channels.ensure_tag("gitee", source, TAG, SPECIAL_TOKEN, Path("."))

        commands = [entry.args[0] for entry in run.call_args_list]
        ls_cmd = commands[0]
        push_cmd = commands[2]
        expected_url = "https://gitee.com/heiamer/DotIsle.git"
        expected_b64 = base64.b64encode(f"heiamer:{SPECIAL_TOKEN}".encode()).decode(
            "ascii"
        )
        expected_header = f"http.extraHeader=Authorization: Basic {expected_b64}"

        self.assertIn(expected_url, ls_cmd)
        self.assertIn(expected_url, push_cmd)
        self.assertIn(expected_header, ls_cmd)
        self.assertIn(expected_header, push_cmd)
        for cmd in (ls_cmd, push_cmd):
            urls = [arg for arg in cmd if arg.startswith("https://")]
            self.assertEqual(urls, [expected_url])
            for url in urls:
                self.assertNotIn(SPECIAL_TOKEN, url)
                self.assertNotIn(SPECIAL_TOKEN_ENCODED, url)
                self.assertNotIn("@", url)

    def test_git_push_stderr_is_sanitized_before_logging(self):
        source = {"host": "gitee.com", "owner": "heiamer", "repo": "DotIsle"}
        b64 = channels.git_basic_auth_value(source, SPECIAL_TOKEN)
        dirty_stderr = (
            f"remote: denied https://heiamer:{SPECIAL_TOKEN_ENCODED}@gitee.com/heiamer/DotIsle.git "
            f"raw={SPECIAL_TOKEN} lower={SPECIAL_TOKEN_ENCODED.lower()} "
            f"Authorization: Basic {b64} access_token={SPECIAL_TOKEN_ENCODED}"
        )
        results = [
            mock.Mock(returncode=0, stdout="", stderr=""),
            mock.Mock(returncode=0, stdout=COMMIT + "\n", stderr=""),
            mock.Mock(returncode=1, stdout="", stderr=dirty_stderr),
        ]
        output = io.StringIO()
        with (
            mock.patch.object(channels.subprocess, "run", side_effect=results),
            contextlib.redirect_stdout(output),
        ):
            channels.ensure_tag("gitee", source, TAG, SPECIAL_TOKEN, Path("."))

        logged = output.getvalue()
        self.assertIn("warning: tag push was rejected:", logged)
        self.assertNotIn(SPECIAL_TOKEN, logged)
        self.assertNotIn(SPECIAL_TOKEN_ENCODED, logged)
        self.assertNotIn(SPECIAL_TOKEN_ENCODED.lower(), logged)
        self.assertNotIn(b64, logged)


class TokenSanitizationAndHeaderAuthTests(unittest.TestCase):
    def setUp(self):
        self.gitee = {"host": "gitee.com", "owner": "heiamer", "repo": "DotIsle"}
        self.gitcode = {"host": "gitcode.com", "owner": "Heiamer", "repo": "DotIsle"}

    def test_sanitize_text_scrubs_raw_encoded_headers_and_query_tokens(self):
        raw_text = (
            f"raw={SPECIAL_TOKEN} upper={SPECIAL_TOKEN_ENCODED} "
            f"lower={SPECIAL_TOKEN_ENCODED.lower()} "
            "Authorization: Basic dXNlcjpzZWNyZXQ= "
            f"Authorization: Bearer {SPECIAL_TOKEN} "
            f"PRIVATE-TOKEN: {SPECIAL_TOKEN} "
            f"https://user:{SPECIAL_TOKEN_ENCODED}@gitee.com/a/b.git?access_token=other_tok&x=1"
        )
        cleaned = channels.sanitize_text(raw_text, (SPECIAL_TOKEN,))
        self.assertNotIn(SPECIAL_TOKEN, cleaned)
        self.assertNotIn(SPECIAL_TOKEN_ENCODED, cleaned)
        self.assertNotIn(SPECIAL_TOKEN_ENCODED.lower(), cleaned)
        self.assertNotIn("dXNlcjpzZWNyZXQ=", cleaned)
        self.assertNotIn("other_tok", cleaned)
        self.assertIn("Authorization: Basic ***", cleaned)
        self.assertIn("Authorization: Bearer ***", cleaned)
        self.assertIn("PRIVATE-TOKEN: ***", cleaned)
        self.assertIn("access_token=***", cleaned)
        self.assertIn("//***@gitee.com", cleaned)

    def test_http_request_sanitizes_urlerror_and_http_4xx_5xx_responses(self):
        url = "https://gitee.com/api/v5/repos/heiamer/DotIsle/releases/tags/v5.5.5"
        headers = channels.api_auth_headers(self.gitee, SPECIAL_TOKEN)

        url_error = urllib.error.URLError(
            f"failed for {url}?access_token={SPECIAL_TOKEN_ENCODED} raw={SPECIAL_TOKEN}"
        )
        with (
            mock.patch.object(
                channels.urllib.request, "urlopen", side_effect=url_error
            ),
            self.assertRaises(urllib.error.URLError) as ctx,
        ):
            channels.http_request(url, headers=headers, secrets=(SPECIAL_TOKEN,))
        err_text = str(ctx.exception)
        self.assertNotIn(SPECIAL_TOKEN, err_text)
        self.assertNotIn(SPECIAL_TOKEN_ENCODED, err_text)
        self.assertIn("access_token=***", err_text)

        for code in (401, 502):
            body_bytes = (
                f'{{"error":"bad token {SPECIAL_TOKEN} ({SPECIAL_TOKEN_ENCODED}) '
                f'Authorization: Bearer {SPECIAL_TOKEN}"}}'
            ).encode()
            http_err = urllib.error.HTTPError(
                url, code, "err", {}, io.BytesIO(body_bytes)
            )
            with mock.patch.object(
                channels.urllib.request, "urlopen", side_effect=http_err
            ):
                status, body = channels.http_request(
                    url, headers=headers, secrets=(SPECIAL_TOKEN,)
                )
            self.assertEqual(status, code)
            self.assertNotIn(SPECIAL_TOKEN, body)
            self.assertNotIn(SPECIAL_TOKEN_ENCODED, body)

    def test_api_functions_send_token_in_headers_not_url_query(self):
        recorded = []

        def fake_http_request(url, method="GET", data=None, headers=None, secrets=()):
            recorded.append((method, url, headers or {}, secrets))
            if "upload_url" in url:
                return 200, json.dumps(
                    {"url": "https://storage.example/upload", "headers": {}}
                )
            if url == "https://storage.example/upload":
                return 200, ""
            if "attach_files" in url and method == "GET":
                return 200, json.dumps([{"name": "a.zip"}])
            return 200, json.dumps({"id": 42})

        with tempfile.TemporaryDirectory() as tmp:
            asset = Path(tmp) / "LyricIsland-5.5.5-Portable.zip"
            asset.write_bytes(b"zipdata")
            with mock.patch.object(
                channels, "http_request", side_effect=fake_http_request
            ):
                channels.find_release(self.gitee, "5.5.5", SPECIAL_TOKEN)
                channels.list_attachment_names(self.gitee, 42, SPECIAL_TOKEN)
                channels.delete_gitcode_attachment(
                    self.gitcode, TAG, 99, asset.name, SPECIAL_TOKEN
                )
                channels.upload_asset_gitcode(self.gitcode, TAG, asset, SPECIAL_TOKEN)
                channels.delete_release(
                    "gitee", self.gitee, {"id": 42}, TAG, SPECIAL_TOKEN
                )
                channels.delete_release("gitcode", self.gitcode, {}, TAG, SPECIAL_TOKEN)

        api_calls = [
            item for item in recorded if item[1] != "https://storage.example/upload"
        ]
        self.assertEqual(len(api_calls), 6)
        for _method, url, headers, _secrets in api_calls:
            self.assertNotIn("access_token=", url)
            self.assertNotIn(SPECIAL_TOKEN, url)
            self.assertNotIn(SPECIAL_TOKEN_ENCODED, url)
            self.assertEqual(headers.get("Authorization"), f"Bearer {SPECIAL_TOKEN}")
            if "gitcode.com" in url:
                self.assertEqual(headers.get("PRIVATE-TOKEN"), SPECIAL_TOKEN)

        put_calls = [
            item for item in recorded if item[1] == "https://storage.example/upload"
        ]
        self.assertEqual(len(put_calls), 1)
        self.assertNotIn("Authorization", put_calls[0][2])
        self.assertNotIn("PRIVATE-TOKEN", put_calls[0][2])

    def test_upload_retries_sanitize_network_and_http_errors(self):
        with tempfile.TemporaryDirectory() as tmp:
            asset = Path(tmp) / "LyricIsland-5.5.5-Portable.zip"
            asset.write_bytes(b"zipdata")
            output = io.StringIO()
            side_effects = [
                urllib.error.URLError(f"conn reset token={SPECIAL_TOKEN}"),
                (503, f"upstream failed {SPECIAL_TOKEN_ENCODED}"),
                (500, f"still failing {SPECIAL_TOKEN}"),
            ]
            with (
                mock.patch.object(channels, "http_request", side_effect=side_effects),
                mock.patch.object(channels.time, "sleep"),
                contextlib.redirect_stdout(output),
                self.assertRaises(ValueError) as ctx,
            ):
                channels.upload_asset("gitee", self.gitee, 42, asset, SPECIAL_TOKEN)

        combined = output.getvalue() + "\n" + str(ctx.exception)
        self.assertNotIn(SPECIAL_TOKEN, combined)
        self.assertNotIn(SPECIAL_TOKEN_ENCODED, combined)


class TagSyncTimeoutTests(unittest.TestCase):
    def test_tag_sync_timeout_default_and_valid_override(self):
        with mock.patch.dict(channels.os.environ, {}, clear=True):
            self.assertEqual(
                channels.tag_sync_timeout(), channels.TAG_SYNC_TIMEOUT_SECONDS
            )
        with mock.patch.dict(
            channels.os.environ, {"DOTISLE_TAG_SYNC_TIMEOUT": "   "}, clear=True
        ):
            self.assertEqual(
                channels.tag_sync_timeout(), channels.TAG_SYNC_TIMEOUT_SECONDS
            )
        with mock.patch.dict(
            channels.os.environ, {"DOTISLE_TAG_SYNC_TIMEOUT": "45"}, clear=True
        ):
            self.assertEqual(channels.tag_sync_timeout(), 45)

    def test_tag_sync_timeout_rejects_invalid_and_non_positive_values(self):
        for bad in ("abc", "12.5"):
            with (
                mock.patch.dict(
                    channels.os.environ, {"DOTISLE_TAG_SYNC_TIMEOUT": bad}, clear=True
                ),
                self.assertRaisesRegex(ValueError, "Invalid DOTISLE_TAG_SYNC_TIMEOUT"),
            ):
                channels.tag_sync_timeout()
        for non_pos in ("0", "-10"):
            with (
                mock.patch.dict(
                    channels.os.environ,
                    {"DOTISLE_TAG_SYNC_TIMEOUT": non_pos},
                    clear=True,
                ),
                self.assertRaisesRegex(
                    ValueError, "DOTISLE_TAG_SYNC_TIMEOUT must be positive"
                ),
            ):
                channels.tag_sync_timeout()

    def test_wait_for_tag_sync_uses_env_timeout(self):
        source = {"host": "gitcode.com", "owner": "Heiamer", "repo": "DotIsle"}
        with (
            mock.patch.dict(
                channels.os.environ, {"DOTISLE_TAG_SYNC_TIMEOUT": "45"}, clear=True
            ),
            mock.patch.object(channels, "remote_tag_sha", return_value=("", True)),
            mock.patch.object(channels.time, "monotonic", side_effect=[100.0, 146.0]),
            self.assertRaisesRegex(ValueError, "after 45 seconds"),
        ):
            channels.wait_for_tag_sync(source, TAG, SPECIAL_TOKEN, Path("."))


if __name__ == "__main__":
    unittest.main()
