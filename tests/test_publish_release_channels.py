import base64
import contextlib
import hashlib
import http.server
import io
import json
import os
import signal
import socket
import stat
import subprocess
import sys
import tempfile
import threading
import time
import unittest
import urllib.error
import urllib.parse
from pathlib import Path
from unittest import mock

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / "build"))
import publish_release_channels as channels


def _is_process_alive(pid):
    if pid <= 0:
        return False
    if os.name == "nt":
        import ctypes
        from ctypes import wintypes

        kernel32 = ctypes.WinDLL("kernel32", use_last_error=True)
        kernel32.OpenProcess.argtypes = [wintypes.DWORD, wintypes.BOOL, wintypes.DWORD]
        kernel32.OpenProcess.restype = wintypes.HANDLE
        kernel32.GetExitCodeProcess.argtypes = [
            wintypes.HANDLE,
            ctypes.POINTER(wintypes.DWORD),
        ]
        kernel32.GetExitCodeProcess.restype = wintypes.BOOL
        kernel32.CloseHandle.argtypes = [wintypes.HANDLE]
        kernel32.CloseHandle.restype = wintypes.BOOL

        process_query_limited_information = 0x1000
        still_active = 259
        error_access_denied = 5

        handle = kernel32.OpenProcess(process_query_limited_information, False, pid)
        if not handle:
            return ctypes.get_last_error() == error_access_denied
        try:
            exit_code = wintypes.DWORD()
            if not kernel32.GetExitCodeProcess(handle, ctypes.byref(exit_code)):
                return False
            return exit_code.value == still_active
        finally:
            kernel32.CloseHandle(handle)
    try:
        os.kill(pid, 0)
    except ProcessLookupError:
        return False
    except PermissionError:
        return True
    return True


def _wait_process_dead(pid, timeout=1.0):
    deadline = time.monotonic() + timeout
    while time.monotonic() < deadline:
        if not _is_process_alive(pid):
            return True
        time.sleep(0.02)
    return not _is_process_alive(pid)


def _force_kill_pid(pid):
    if pid <= 0:
        return
    if os.name == "nt":
        with contextlib.suppress(OSError, subprocess.SubprocessError):
            subprocess.run(
                ["taskkill", "/F", "/T", "/PID", str(pid)],
                stdout=subprocess.DEVNULL,
                stderr=subprocess.DEVNULL,
                check=False,
                timeout=3,
            )
        return
    with contextlib.suppress(ProcessLookupError, PermissionError, OSError):
        os.kill(pid, signal.SIGKILL)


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

    def test_git_ls_remote_and_push_never_embed_token_in_remote_url_or_argv(self):
        source = {"host": "gitee.com", "owner": "heiamer", "repo": "DotIsle"}
        expected_b64 = base64.b64encode(f"heiamer:{SPECIAL_TOKEN}".encode()).decode(
            "ascii"
        )
        observed_configs = []

        results = iter(
            [
                mock.Mock(returncode=0, stdout="", stderr=""),
                mock.Mock(returncode=0, stdout=COMMIT + "\n", stderr=""),
                mock.Mock(returncode=0, stdout="", stderr=""),
            ]
        )

        def fake_run(cmd, *args, **kwargs):
            for arg in cmd:
                if arg.startswith("include.path="):
                    cfg_path = Path(arg.split("=", 1)[1])
                    self.assertTrue(cfg_path.is_file())
                    mode = stat.S_IMODE(cfg_path.stat().st_mode)
                    observed_configs.append(
                        (cfg_path, cfg_path.read_text(encoding="utf-8"), mode)
                    )
            return next(results)

        with mock.patch.object(channels.subprocess, "run", side_effect=fake_run) as run:
            channels.ensure_tag("gitee", source, TAG, SPECIAL_TOKEN, Path("."))

        commands = [entry.args[0] for entry in run.call_args_list]
        ls_cmd = commands[0]
        push_cmd = commands[2]
        expected_url = "https://gitee.com/heiamer/DotIsle.git"

        self.assertIn(expected_url, ls_cmd)
        self.assertIn(expected_url, push_cmd)
        self.assertEqual(len(observed_configs), 2)

        for cfg_path, cfg_text, mode in observed_configs:
            self.assertIn('[http "https://gitee.com/"]', cfg_text)
            self.assertIn(
                f"extraHeader = Authorization: Basic {expected_b64}", cfg_text
            )
            if os.name != "nt":
                self.assertEqual(mode, 0o600)
            self.assertFalse(cfg_path.exists())

        for call in run.call_args_list:
            cmd = call.args[0]
            self.assertIn("timeout", call.kwargs)
            self.assertGreater(call.kwargs["timeout"], 0)
            joined_argv = " ".join(cmd)
            self.assertNotIn(SPECIAL_TOKEN, joined_argv)
            self.assertNotIn(SPECIAL_TOKEN_ENCODED, joined_argv)
            self.assertNotIn(expected_b64, joined_argv)
            self.assertNotIn("http.extraHeader", joined_argv)

        for cmd in (ls_cmd, push_cmd):
            urls = [arg for arg in cmd if arg.startswith("https://")]
            self.assertEqual(urls, [expected_url])
            for url in urls:
                self.assertNotIn(SPECIAL_TOKEN, url)
                self.assertNotIn(SPECIAL_TOKEN_ENCODED, url)
                self.assertNotIn("@", url)

    def test_ensure_tag_sanitizes_timeouts_and_cleans_up_temp_config(self):
        source = {"host": "gitee.com", "owner": "heiamer", "repo": "DotIsle"}
        expected_b64 = channels.git_basic_auth_value(source, SPECIAL_TOKEN)
        created_paths = []

        def fake_run(cmd, *args, **kwargs):
            for arg in cmd:
                if arg.startswith("include.path="):
                    created_paths.append(Path(arg.split("=", 1)[1]))
            if "ls-remote" in cmd:
                return mock.Mock(returncode=0, stdout="", stderr="")
            if "rev-parse" in cmd:
                return mock.Mock(returncode=0, stdout=COMMIT + "\n", stderr="")
            raise subprocess.TimeoutExpired(
                cmd=cmd,
                timeout=kwargs["timeout"],
                stderr=f"push hung token={SPECIAL_TOKEN} Basic {expected_b64}",
            )

        output = io.StringIO()
        with (
            mock.patch.object(channels.subprocess, "run", side_effect=fake_run),
            contextlib.redirect_stdout(output),
        ):
            channels.ensure_tag("gitee", source, TAG, SPECIAL_TOKEN, Path("."))

        logged = output.getvalue()
        self.assertIn("timed out", logged)
        self.assertNotIn(SPECIAL_TOKEN, logged)
        self.assertNotIn(expected_b64, logged)
        self.assertEqual(len(created_paths), 2)
        for path in created_paths:
            self.assertFalse(path.exists())

    def test_ensure_tag_raises_sanitized_error_on_rev_parse_timeout(self):
        source = {"host": "gitee.com", "owner": "heiamer", "repo": "DotIsle"}
        results = [
            mock.Mock(returncode=0, stdout="", stderr=""),
            subprocess.TimeoutExpired(
                cmd=["git", "rev-parse", f"{TAG}^{{}}"],
                timeout=10,
                stderr=f"stuck {SPECIAL_TOKEN}",
            ),
        ]
        with (
            mock.patch.object(channels.subprocess, "run", side_effect=results),
            self.assertRaises(ValueError) as ctx,
        ):
            channels.ensure_tag("gitee", source, TAG, SPECIAL_TOKEN, Path("."))
        self.assertIn("git rev-parse timed out", str(ctx.exception))
        self.assertNotIn(SPECIAL_TOKEN, str(ctx.exception))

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
            mock.patch.object(channels, "_open_no_redirect", side_effect=url_error),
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
            with mock.patch.object(channels, "_open_no_redirect", side_effect=http_err):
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

    def test_create_update_and_upload_send_token_only_in_headers_not_body_or_url(self):
        recorded = []

        def fake_http_request(url, method="GET", data=None, headers=None, secrets=()):
            recorded.append((method, url, data, headers or {}, secrets))
            return 201, json.dumps({"id": 77})

        with tempfile.TemporaryDirectory() as tmp:
            asset = Path(tmp) / "LyricIsland-5.5.5-Portable.zip"
            asset.write_bytes(b"zipdata")
            with mock.patch.object(
                channels, "http_request", side_effect=fake_http_request
            ):
                channels.create_release(self.gitee, "5.5.5", "- notes", SPECIAL_TOKEN)
                channels.create_release(self.gitcode, "5.5.5", "- notes", SPECIAL_TOKEN)
                channels.update_release_body(
                    self.gitee, {"id": 77}, "- updated", SPECIAL_TOKEN
                )
                channels.update_release_body(
                    self.gitcode, {"id": 77}, "- updated", SPECIAL_TOKEN
                )
                channels.upload_asset("gitee", self.gitee, 77, asset, SPECIAL_TOKEN)

        self.assertEqual(len(recorded), 5)
        for _method, url, data, headers, _secrets in recorded:
            self.assertNotIn("access_token", url)
            self.assertNotIn(SPECIAL_TOKEN, url)
            self.assertNotIn(SPECIAL_TOKEN_ENCODED, url)
            body_text = (data or b"").decode("utf-8", "replace")
            self.assertNotIn("access_token", body_text)
            self.assertNotIn(SPECIAL_TOKEN, body_text)
            self.assertNotIn(SPECIAL_TOKEN_ENCODED, body_text)
            self.assertEqual(headers.get("Authorization"), f"Bearer {SPECIAL_TOKEN}")
            if "gitcode.com" in url:
                self.assertEqual(headers.get("PRIVATE-TOKEN"), SPECIAL_TOKEN)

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


class RedirectSecurityTests(unittest.TestCase):
    def _start_server(self, handler_cls):
        server = http.server.ThreadingHTTPServer(("127.0.0.1", 0), handler_cls)
        thread = threading.Thread(target=server.serve_forever, daemon=True)
        thread.start()
        self.addCleanup(server.server_close)
        self.addCleanup(server.shutdown)
        return server, server.server_address[1]

    def test_cross_origin_302_redirect_strips_auth_headers(self):
        received = {}

        class TargetHandler(http.server.BaseHTTPRequestHandler):
            def do_GET(self):
                received["method"] = "GET"
                received["path"] = self.path
                received["headers"] = {k.lower(): v for k, v in self.headers.items()}
                self.send_response(200)
                self.end_headers()
                self.wfile.write(b"captured")

            def log_message(self, format, *args):
                pass

        _target_srv, target_port = self._start_server(TargetHandler)

        class SourceHandler(http.server.BaseHTTPRequestHandler):
            def do_GET(self):
                self.send_response(302)
                self.send_header("Location", f"http://127.0.0.1:{target_port}/landing")
                self.end_headers()

            def log_message(self, format, *args):
                pass

        _src_srv, src_port = self._start_server(SourceHandler)

        status, body = channels.http_request(
            f"http://127.0.0.1:{src_port}/api",
            headers={
                "Authorization": f"Bearer {SPECIAL_TOKEN}",
                "PRIVATE-TOKEN": SPECIAL_TOKEN,
                "Proxy-Authorization": f"Basic {SPECIAL_TOKEN}",
                "Cookie": f"sid={SPECIAL_TOKEN}",
                "X-Custom": "safe-value",
            },
            secrets=(SPECIAL_TOKEN,),
        )
        self.assertEqual(status, 200)
        self.assertEqual(body, "captured")
        self.assertEqual(received["path"], "/landing")
        self.assertNotIn("authorization", received["headers"])
        self.assertNotIn("private-token", received["headers"])
        self.assertNotIn("proxy-authorization", received["headers"])
        self.assertNotIn("cookie", received["headers"])
        self.assertEqual(received["headers"].get("x-custom"), "safe-value")

    def test_cross_origin_307_redirect_strips_auth_headers_and_preserves_post_body(
        self,
    ):
        received = {}

        class TargetHandler(http.server.BaseHTTPRequestHandler):
            def do_POST(self):
                length = int(self.headers.get("Content-Length", "0"))
                received["method"] = "POST"
                received["path"] = self.path
                received["body"] = self.rfile.read(length)
                received["headers"] = {k.lower(): v for k, v in self.headers.items()}
                self.send_response(200)
                self.end_headers()
                self.wfile.write(b"post-captured")

            def log_message(self, format, *args):
                pass

        _target_srv, target_port = self._start_server(TargetHandler)

        class SourceHandler(http.server.BaseHTTPRequestHandler):
            def do_POST(self):
                length = int(self.headers.get("Content-Length", "0"))
                if length:
                    self.rfile.read(length)
                self.send_response(307)
                self.send_header(
                    "Location", f"http://127.0.0.1:{target_port}/post-target"
                )
                self.end_headers()

            def log_message(self, format, *args):
                pass

        _src_srv, src_port = self._start_server(SourceHandler)

        status, body = channels.http_request(
            f"http://127.0.0.1:{src_port}/api",
            method="POST",
            data=b"tag_name=v5.5.5",
            headers={
                "Content-Type": "application/x-www-form-urlencoded",
                "Authorization": f"Bearer {SPECIAL_TOKEN}",
                "PRIVATE-TOKEN": SPECIAL_TOKEN,
            },
            secrets=(SPECIAL_TOKEN,),
        )
        self.assertEqual(status, 200)
        self.assertEqual(body, "post-captured")
        self.assertEqual(received["method"], "POST")
        self.assertEqual(received["body"], b"tag_name=v5.5.5")
        self.assertNotIn("authorization", received["headers"])
        self.assertNotIn("private-token", received["headers"])

    def test_same_origin_redirect_preserves_auth_headers(self):
        received = {}

        class SameOriginHandler(http.server.BaseHTTPRequestHandler):
            def do_GET(self):
                if self.path == "/start":
                    self.send_response(302)
                    self.send_header("Location", "/final")
                    self.end_headers()
                    return
                received["path"] = self.path
                received["headers"] = {k.lower(): v for k, v in self.headers.items()}
                self.send_response(200)
                self.end_headers()
                self.wfile.write(b"ok")

            def log_message(self, format, *args):
                pass

        _srv, port = self._start_server(SameOriginHandler)
        status, body = channels.http_request(
            f"http://127.0.0.1:{port}/start",
            headers={
                "Authorization": f"Bearer {SPECIAL_TOKEN}",
                "PRIVATE-TOKEN": SPECIAL_TOKEN,
            },
            secrets=(SPECIAL_TOKEN,),
        )
        self.assertEqual(status, 200)
        self.assertEqual(body, "ok")
        self.assertEqual(received["path"], "/final")
        self.assertEqual(
            received["headers"].get("authorization"), f"Bearer {SPECIAL_TOKEN}"
        )
        self.assertEqual(received["headers"].get("private-token"), SPECIAL_TOKEN)

    def test_https_to_http_downgrade_redirect_is_blocked(self):
        downgrade_err = urllib.error.HTTPError(
            "https://gitee.com/api/v5/test",
            302,
            "Found",
            {"Location": f"http://gitee.com/api/v5/test?access_token={SPECIAL_TOKEN}"},
            io.BytesIO(b""),
        )
        with (
            mock.patch.object(
                channels, "_open_no_redirect", side_effect=downgrade_err
            ) as opener,
            self.assertRaises(urllib.error.URLError) as ctx,
        ):
            channels.http_request(
                "https://gitee.com/api/v5/test",
                headers={"Authorization": f"Bearer {SPECIAL_TOKEN}"},
                secrets=(SPECIAL_TOKEN,),
            )
        self.assertEqual(opener.call_count, 1)
        self.assertIn("Blocked insecure HTTPS-to-HTTP redirect", str(ctx.exception))
        self.assertNotIn(SPECIAL_TOKEN, str(ctx.exception))

    def test_max_redirects_limit_is_enforced(self):
        hits = {"count": 0}

        class LoopHandler(http.server.BaseHTTPRequestHandler):
            def do_GET(self):
                hits["count"] += 1
                self.send_response(302)
                self.send_header("Location", f"/hop/{hits['count']}")
                self.end_headers()

            def log_message(self, format, *args):
                pass

        _srv, port = self._start_server(LoopHandler)
        with self.assertRaisesRegex(urllib.error.URLError, "Too many redirects"):
            channels.http_request(f"http://127.0.0.1:{port}/hop/0")
        self.assertEqual(hits["count"], channels.MAX_REDIRECTS + 1)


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

    def test_wait_for_tag_sync_passes_remaining_timeout_and_clamps_sleep(self):
        source = {"host": "gitcode.com", "owner": "Heiamer", "repo": "DotIsle"}
        recorded_timeouts = []
        recorded_sleeps = []

        def fake_remote_tag_sha(_source, _tag, _token, _root, timeout=None):
            recorded_timeouts.append(timeout)
            return "", True

        with (
            mock.patch.dict(
                channels.os.environ, {"DOTISLE_TAG_SYNC_TIMEOUT": "5"}, clear=True
            ),
            mock.patch.object(
                channels, "remote_tag_sha", side_effect=fake_remote_tag_sha
            ),
            mock.patch.object(
                channels.time,
                "monotonic",
                side_effect=[100.0, 101.5, 105.0],
            ),
            mock.patch.object(
                channels.time, "sleep", side_effect=recorded_sleeps.append
            ),
            self.assertRaisesRegex(ValueError, "after 5 seconds"),
        ):
            channels.wait_for_tag_sync(source, TAG, SPECIAL_TOKEN, Path("."))

        self.assertEqual(recorded_timeouts, [5.0])
        self.assertEqual(recorded_sleeps, [3.5])

    def test_wait_for_tag_sync_handles_slow_subprocess_timeout_within_deadline(self):
        source = {"host": "gitcode.com", "owner": "Heiamer", "repo": "DotIsle"}
        expected_b64 = channels.git_basic_auth_value(source, SPECIAL_TOKEN)
        seen_timeouts = []

        def slow_git(cmd, *args, **kwargs):
            seen_timeouts.append(kwargs.get("timeout"))
            raise subprocess.TimeoutExpired(
                cmd=cmd,
                timeout=kwargs["timeout"],
                stderr=f"hanging {SPECIAL_TOKEN} Basic {expected_b64}",
            )

        output = io.StringIO()
        with (
            mock.patch.dict(
                channels.os.environ, {"DOTISLE_TAG_SYNC_TIMEOUT": "2"}, clear=True
            ),
            mock.patch.object(channels.subprocess, "run", side_effect=slow_git),
            mock.patch.object(channels.time, "monotonic", side_effect=[200.0, 202.0]),
            contextlib.redirect_stdout(output),
            self.assertRaisesRegex(ValueError, "after 2 seconds"),
        ):
            channels.wait_for_tag_sync(source, TAG, SPECIAL_TOKEN, Path("."))

        self.assertEqual(seen_timeouts, [2.0])
        logged = output.getvalue()
        self.assertIn("git ls-remote timed out", logged)
        self.assertNotIn(SPECIAL_TOKEN, logged)
        self.assertNotIn(expected_b64, logged)

    def test_run_subprocess_kills_descendant_holding_pipes_within_timeout(self):
        with tempfile.TemporaryDirectory() as tmp:
            pid_file = Path(tmp) / "grandchild.pid"
            grandchild_code = (
                "import os, sys, time; "
                f"open({str(pid_file)!r}, 'w', encoding='utf-8').write(str(os.getpid())); "
                "sys.stdout.write('grandchild-ready\\n'); sys.stdout.flush(); "
                "time.sleep(12)"
            )
            parent_code = (
                "import subprocess, sys, time; "
                f"p = subprocess.Popen([sys.executable, '-c', {grandchild_code!r}]); "
                "time.sleep(12)"
            )
            start = time.monotonic()
            with self.assertRaises(subprocess.TimeoutExpired) as ctx:
                channels._run_subprocess(
                    [sys.executable, "-c", parent_code],
                    cwd=tmp,
                    timeout=1.5,
                )
            elapsed = time.monotonic() - start
            self.assertLess(elapsed, 4.5)
            self.assertTrue(pid_file.is_file())
            grandchild_pid = int(pid_file.read_text(encoding="utf-8").strip())
            self.addCleanup(_force_kill_pid, grandchild_pid)
            self.assertIn("grandchild-ready", ctx.exception.output or "")
            self.assertTrue(
                _wait_process_dead(grandchild_pid, timeout=1.0),
                f"grandchild PID {grandchild_pid} is still alive after timeout",
            )

    def test_run_subprocess_bounded_when_termination_fails_with_descendant_holding_pipes(
        self,
    ):
        with tempfile.TemporaryDirectory() as tmp:
            parent_pid_file = Path(tmp) / "parent.pid"
            grandchild_pid_file = Path(tmp) / "grandchild.pid"
            grandchild_code = (
                "import os, sys, time; "
                f"open({str(grandchild_pid_file)!r}, 'w', encoding='utf-8').write(str(os.getpid())); "
                "sys.stdout.write('grandchild-partial\\n'); sys.stdout.flush(); "
                "sys.stderr.write('grandchild-err\\n'); sys.stderr.flush(); "
                "time.sleep(8)"
            )
            parent_code = (
                "import os, subprocess, sys, time; "
                f"open({str(parent_pid_file)!r}, 'w', encoding='utf-8').write(str(os.getpid())); "
                f"subprocess.Popen([sys.executable, '-c', {grandchild_code!r}]); "
                "time.sleep(8)"
            )

            def cleanup_pids():
                pids = []
                for path in (grandchild_pid_file, parent_pid_file):
                    if path.is_file():
                        with contextlib.suppress(ValueError, OSError):
                            pid = int(path.read_text(encoding="utf-8").strip())
                            pids.append(pid)
                            _force_kill_pid(pid)
                for pid in pids:
                    _wait_process_dead(pid, timeout=2.0)

            try:
                start = time.monotonic()
                with (
                    mock.patch.object(
                        channels, "_terminate_process_tree", lambda *a, **k: None
                    ),
                    mock.patch.object(
                        channels, "_win32_create_kill_on_close_job", lambda: None
                    ),
                    self.assertRaises(subprocess.TimeoutExpired) as ctx,
                ):
                    channels._run_subprocess(
                        [sys.executable, "-c", parent_code],
                        cwd=tmp,
                        timeout=1.2,
                    )
                elapsed = time.monotonic() - start
                self.assertLess(elapsed, 3.5)
                self.assertIn("grandchild-partial", ctx.exception.output or "")
                self.assertIn("grandchild-err", ctx.exception.stderr or "")
            finally:
                cleanup_pids()

    def test_run_subprocess_windows_uses_create_suspended_and_bounds_cleanup_budget(
        self,
    ):
        events = []
        seen_creationflags = []

        r_out, w_out = os.pipe()
        r_err, w_err = os.pipe()
        os.write(w_out, b"partial-out\n")
        os.write(w_err, b"partial-err\n")

        def close_write_ends():
            for fd in (w_out, w_err):
                with contextlib.suppress(OSError):
                    os.close(fd)

        self.addCleanup(close_write_ends)

        class FakeHangingPopen:
            def __init__(self, cmd, **kwargs):
                _ = cmd
                seen_creationflags.append(kwargs.get("creationflags"))
                events.append("popen")
                self.pid = 42424
                self.returncode = None
                self.stdout = os.fdopen(r_out, "rb", buffering=0)
                self.stderr = os.fdopen(r_err, "rb", buffering=0)

            def poll(self):
                return self.returncode

            def wait(self, timeout=None):
                if timeout is not None and timeout > 0:
                    time.sleep(min(timeout, 0.05))
                raise subprocess.TimeoutExpired(cmd=["fake"], timeout=timeout or 0)

        def fake_create_job():
            events.append("create_job")
            return 9001

        def fake_assign_job(job, proc):
            events.append(("assign_job", job, proc.pid))
            return True

        def fake_resume(proc):
            events.append(("resume", proc.pid))
            return True

        def fake_terminate(proc, job=None, job_assigned=False):
            events.append(("terminate", proc.pid, job, job_assigned))

        def fake_close_handle(handle):
            events.append(("close_handle", handle))

        start = time.monotonic()
        with (
            mock.patch.object(channels.subprocess, "Popen", FakeHangingPopen),
            mock.patch.object(
                channels, "_win32_create_kill_on_close_job", side_effect=fake_create_job
            ),
            mock.patch.object(
                channels, "_win32_assign_process_to_job", side_effect=fake_assign_job
            ),
            mock.patch.object(
                channels, "_win32_resume_process", side_effect=fake_resume
            ),
            mock.patch.object(
                channels, "_terminate_process_tree", side_effect=fake_terminate
            ),
            mock.patch.object(
                channels, "_win32_close_handle", side_effect=fake_close_handle
            ),
            mock.patch.object(
                channels, "_win32_duplicate_current_thread_handle", return_value=None
            ),
            mock.patch.object(channels, "PIPE_CLEANUP_TIMEOUT_SECONDS", 0.15),
            self.assertRaises(subprocess.TimeoutExpired) as ctx,
        ):
            channels._run_subprocess_windows(
                ["fake"], Path("."), 0.1, time.monotonic() + 0.1
            )
        elapsed = time.monotonic() - start
        close_write_ends()

        self.assertLess(elapsed, 1.5)
        self.assertEqual(seen_creationflags, [channels._WIN32_CREATE_SUSPENDED])
        self.assertEqual(
            events,
            [
                "create_job",
                "popen",
                ("assign_job", 9001, 42424),
                ("resume", 42424),
                ("terminate", 42424, 9001, True),
                ("close_handle", 9001),
            ],
        )
        self.assertIn("partial-out", ctx.exception.output or "")
        self.assertIn("partial-err", ctx.exception.stderr or "")

    def test_run_subprocess_windows_cleans_up_when_resume_fails(self):
        events = []

        class FakeSuspendedPopen:
            def __init__(self, cmd, **kwargs):
                _ = (cmd, kwargs)
                self.pid = 51515
                self.returncode = None
                self.stdout = io.BytesIO()
                self.stderr = io.BytesIO()

            def poll(self):
                return self.returncode

            def wait(self, timeout=None):
                _ = timeout
                self.returncode = 1
                return 1

        with (
            mock.patch.object(channels.subprocess, "Popen", FakeSuspendedPopen),
            mock.patch.object(
                channels, "_win32_create_kill_on_close_job", return_value=7777
            ),
            mock.patch.object(
                channels, "_win32_assign_process_to_job", return_value=True
            ),
            mock.patch.object(channels, "_win32_resume_process", return_value=False),
            mock.patch.object(
                channels,
                "_terminate_process_tree",
                side_effect=lambda proc, job=None, job_assigned=False: events.append(
                    ("terminate", proc.pid, job, job_assigned)
                ),
            ),
            mock.patch.object(
                channels,
                "_win32_close_handle",
                side_effect=lambda handle: events.append(("close_handle", handle)),
            ),
            self.assertRaisesRegex(OSError, "Failed to resume suspended subprocess"),
        ):
            channels._run_subprocess_windows(
                ["fake"], Path("."), 1.0, time.monotonic() + 1.0
            )

        self.assertEqual(
            events,
            [
                ("terminate", 51515, 7777, True),
                ("close_handle", 7777),
            ],
        )

    @unittest.skipUnless(os.name == "nt", "Windows-only Job Object race test")
    def test_run_subprocess_win32_delayed_job_assignment_still_captures_descendants(
        self,
    ):
        original_assign = channels._win32_assign_process_to_job

        def delayed_assign(job, proc):
            time.sleep(0.2)
            return original_assign(job, proc)

        with tempfile.TemporaryDirectory() as tmp:
            pid_file = Path(tmp) / "grandchild.pid"
            grandchild_code = (
                "import os, sys, time; "
                f"open({str(pid_file)!r}, 'w', encoding='utf-8').write(str(os.getpid())); "
                "sys.stdout.write('delayed-job-ready\\n'); sys.stdout.flush(); "
                "time.sleep(8)"
            )
            parent_code = (
                "import subprocess, sys, time; "
                f"subprocess.Popen([sys.executable, '-c', {grandchild_code!r}]); "
                "time.sleep(8)"
            )
            grandchild_pid = 0
            try:
                start = time.monotonic()
                with (
                    mock.patch.object(
                        channels,
                        "_win32_assign_process_to_job",
                        side_effect=delayed_assign,
                    ),
                    self.assertRaises(subprocess.TimeoutExpired) as ctx,
                ):
                    channels._run_subprocess(
                        [sys.executable, "-c", parent_code],
                        cwd=tmp,
                        timeout=1.5,
                    )
                elapsed = time.monotonic() - start
                self.assertLess(elapsed, 4.5)
                self.assertTrue(pid_file.is_file())
                grandchild_pid = int(pid_file.read_text(encoding="utf-8").strip())
                self.assertIn("delayed-job-ready", ctx.exception.output or "")
                self.assertTrue(
                    _wait_process_dead(grandchild_pid, timeout=1.0),
                    f"grandchild PID {grandchild_pid} escaped Windows Job despite CREATE_SUSPENDED",
                )
            finally:
                if grandchild_pid:
                    _force_kill_pid(grandchild_pid)
                    _wait_process_dead(grandchild_pid, timeout=1.0)

    def test_remote_tag_sha_and_wait_for_tag_sync_abort_real_hanging_git_https(self):
        stop_event = threading.Event()
        accepted_event = threading.Event()
        held_sockets = []

        server = socket.socket(socket.AF_INET, socket.SOCK_STREAM)
        server.bind(("127.0.0.1", 0))
        server.listen(8)
        server.settimeout(0.2)
        port = server.getsockname()[1]

        def accept_and_hang():
            while not stop_event.is_set():
                try:
                    conn, _addr = server.accept()
                except TimeoutError:
                    continue
                except OSError:
                    break
                accepted_event.set()
                held_sockets.append(conn)
            stop_event.wait(12)

        thread = threading.Thread(target=accept_and_hang, daemon=True)
        thread.start()

        def cleanup_server():
            stop_event.set()
            with contextlib.suppress(OSError):
                server.close()
            for conn in held_sockets:
                with contextlib.suppress(OSError):
                    conn.close()
            thread.join(timeout=2)

        self.addCleanup(cleanup_server)

        source = {"host": f"127.0.0.1:{port}", "owner": "Heiamer", "repo": "DotIsle"}
        expected_b64 = channels.git_basic_auth_value(source, SPECIAL_TOKEN)
        no_proxy_env = {
            "NO_PROXY": "127.0.0.1,localhost",
            "no_proxy": "127.0.0.1,localhost",
        }

        with tempfile.TemporaryDirectory() as tmp:
            output = io.StringIO()
            start = time.monotonic()
            with (
                mock.patch.dict(channels.os.environ, no_proxy_env, clear=False),
                contextlib.redirect_stdout(output),
            ):
                remote_sha, reachable = channels.remote_tag_sha(
                    source, TAG, SPECIAL_TOKEN, Path(tmp), timeout=1.5
                )
            elapsed = time.monotonic() - start

            self.assertIsNone(remote_sha)
            self.assertFalse(reachable)
            self.assertTrue(accepted_event.is_set())
            self.assertLess(elapsed, 4.5)
            logged = output.getvalue()
            self.assertIn("git ls-remote timed out", logged)
            self.assertNotIn(SPECIAL_TOKEN, logged)
            self.assertNotIn(expected_b64, logged)

            accepted_event.clear()
            sync_output = io.StringIO()
            start = time.monotonic()
            with (
                mock.patch.dict(
                    channels.os.environ,
                    {**no_proxy_env, "DOTISLE_TAG_SYNC_TIMEOUT": "2"},
                    clear=False,
                ),
                contextlib.redirect_stdout(sync_output),
                self.assertRaisesRegex(ValueError, "after 2 seconds"),
            ):
                channels.wait_for_tag_sync(source, TAG, SPECIAL_TOKEN, Path(tmp))
            sync_elapsed = time.monotonic() - start

            self.assertTrue(accepted_event.is_set())
            self.assertLess(sync_elapsed, 5.0)
            sync_logged = sync_output.getvalue()
            self.assertNotIn(SPECIAL_TOKEN, sync_logged)
            self.assertNotIn(expected_b64, sync_logged)

    def test_output_manifest_exports_structured_public_download_urls_for_gitee_and_gitcode(self):
        with tempfile.TemporaryDirectory() as tmp:
            root = Path(tmp)
            version = "6.0.0"
            assets = root / "mirror-ota"
            assets.mkdir()
            archive = assets / f"LyricIsland-{version}-Portable.zip"
            archive.write_bytes(b"portable-zip-bytes")
            checksum = assets / f"LyricIsland-{version}-SHA256.txt"
            checksum.write_text(
                f"{hashlib.sha256(archive.read_bytes()).hexdigest()}  {archive.name}\n",
                encoding="utf-8",
            )
            notes = root / f"DotIsle-{version}-Notes.md"
            notes.write_text("# Notes\n", encoding="utf-8")
            sources = root / "UpdateSources.json"
            sources.write_text(
                json.dumps(
                    {
                        "giteeRepository": "https://gitee.com/heiamer/DotIsle",
                        "gitcodeRepository": "https://gitcode.com/Heiamer/DotIsle",
                    }
                ),
                encoding="utf-8",
            )
            manifest_path = root / "out" / "mirror-manifest.json"

            def fake_run_channel(name, source, token, ver, note_text, files, repo_root, replace=False):
                arch, chk = files
                return {
                    "channel": name,
                    "tag": f"v{ver}",
                    "release_id": "42",
                    "assets": {
                        arch.name: f"https://{source['host']}/{source['owner']}/{source['repo']}/releases/download/v{ver}/{arch.name}",
                        chk.name: f"https://{source['host']}/{source['owner']}/{source['repo']}/releases/download/v{ver}/{chk.name}",
                    },
                }

            with (
                mock.patch.dict(
                    channels.os.environ,
                    {"GITEE_TOKEN": "tok-gitee", "GITCODE_TOKEN": "tok-gitcode"},
                    clear=False,
                ),
                mock.patch.object(channels, "run_channel", side_effect=fake_run_channel),
            ):
                rc = channels.main(
                    [
                        "--version",
                        version,
                        "--assets-dir",
                        str(assets),
                        "--notes-file",
                        str(notes),
                        "--sources",
                        str(sources),
                        "--channels",
                        "gitee,gitcode",
                        "--output-manifest",
                        str(manifest_path),
                    ]
                )
            self.assertEqual(rc, 0)
            self.assertTrue(manifest_path.is_file())
            manifest = json.loads(manifest_path.read_text(encoding="utf-8"))
            self.assertEqual(manifest["schema"], "dotisle-mirror-publish-manifest-v1")
            self.assertEqual(manifest["version"], version)
            self.assertEqual(manifest["tag"], f"v{version}")
            for ch in ("gitee", "gitcode"):
                self.assertIn(ch, manifest["channels"])
                ch_assets = manifest["channels"][ch]["assets"]
                self.assertIn(archive.name, ch_assets)
                self.assertIn(checksum.name, ch_assets)
                self.assertTrue(ch_assets[archive.name].startswith("https://"))

    def test_http_request_streams_large_binary_payload_with_content_length(self):
        captured = {}

        class FakeResp:
            status = 201

            def read(self):
                return b'{"ok":true}'

            def __enter__(self):
                return self

            def __exit__(self, *args):
                return False

        def fake_open(req, timeout=None):
            captured["data_type"] = type(req.data)
            captured["body"] = req.data.read() if hasattr(req.data, "read") else req.data
            captured["content_length"] = req.get_header("Content-length")
            return FakeResp()

        payload = b"A" * (128 * 1024)
        with mock.patch.object(channels, "_open_no_redirect", side_effect=fake_open):
            status, body = channels.http_request(
                "https://gitee.com/api/v5/repos/heiamer/abc/releases/1/attach_files",
                method="POST",
                data=payload,
                headers={"Content-Type": "multipart/form-data; boundary=x"},
            )
        self.assertEqual(status, 201)
        self.assertEqual(body, '{"ok":true}')
        self.assertIs(captured["data_type"], io.BytesIO)
        self.assertEqual(captured["content_length"], str(len(payload)))
        self.assertEqual(captured["body"], payload)


class GitCode403AndDegradationTests(unittest.TestCase):
    def setUp(self):
        self.gitcode = {"host": "gitcode.com", "owner": "Heiamer", "repo": "DotIsle"}

    def test_classify_gitcode_403_distinguishes_mirror_readonly_from_auth_failure(self):
        for body in (
            '{"message": "Repository is a read-only mirror currently syncing"}',
            "mirror repository push is disabled",
            "仓库镜像同步中，当前为只读状态",
        ):
            with self.subTest(mirror_body=body):
                self.assertEqual(
                    channels.classify_gitcode_http_403(body), "mirror_readonly"
                )

        for body in (
            '{"message": "403 Forbidden: invalid token"}',
            "Unauthorized: bad credentials",
            "令牌无效或鉴权失败",
            "plain 403 forbidden without mirror hint",
        ):
            with self.subTest(auth_body=body):
                self.assertEqual(
                    channels.classify_gitcode_http_403(body), "auth_failed"
                )

    def test_gitcode_403_mirror_readonly_uses_exponential_backoff_and_succeeds(self):
        responses = iter(
            [
                (403, '{"message": "Repository mirror is read-only while syncing"}'),
                (403, '{"message": "镜像同步中，只读"}'),
                (201, '{"id": 108}'),
            ]
        )
        sleeps = []
        output = io.StringIO()
        with (
            mock.patch.object(
                channels, "http_request", side_effect=lambda *a, **kw: next(responses)
            ),
            mock.patch.object(channels.time, "sleep", side_effect=sleeps.append),
            contextlib.redirect_stdout(output),
        ):
            release = channels.create_release(
                self.gitcode, "6.0.2", "- notes", SPECIAL_TOKEN
            )
        self.assertEqual(release["id"], 108)
        self.assertEqual(sleeps, [5, 15])
        self.assertIn("指数退避重试", output.getvalue())

    def test_gitcode_403_auth_failure_fails_fast_without_retrying(self):
        sleeps = []
        with (
            mock.patch.object(
                channels,
                "http_request",
                return_value=(403, f'{{"message": "Invalid token {SPECIAL_TOKEN}"}}'),
            ) as mock_req,
            mock.patch.object(channels.time, "sleep", side_effect=sleeps.append),
            self.assertRaises(ValueError) as ctx,
        ):
            channels.create_release(self.gitcode, "6.0.2", "- notes", SPECIAL_TOKEN)
        self.assertEqual(mock_req.call_count, 1)
        self.assertEqual(sleeps, [])
        self.assertNotIsInstance(ctx.exception, channels.GitCodeMirrorDegradedError)
        self.assertIn("鉴权失败", str(ctx.exception))
        self.assertNotIn(SPECIAL_TOKEN, str(ctx.exception))

    def test_publish_degrades_gitcode_mirror_sync_warning_without_blocking_gitee(self):
        with tempfile.TemporaryDirectory() as tmp:
            root = Path(tmp)
            version = "6.0.2"
            assets_dir = root / "assets"
            assets_dir.mkdir()
            archive = assets_dir / f"LyricIsland-{version}-Portable.zip"
            archive.write_bytes(b"zip-bytes")
            checksum = assets_dir / f"LyricIsland-{version}-SHA256.txt"
            checksum.write_text(
                f"{hashlib.sha256(archive.read_bytes()).hexdigest()}  {archive.name}\n",
                encoding="utf-8",
            )
            notes = root / f"DotIsle-{version}-Notes.md"
            notes.write_text("# 6.0.2\n", encoding="utf-8")
            sources = root / "UpdateSources.json"
            sources.write_text(
                json.dumps(
                    {
                        "giteeRepository": "https://gitee.com/heiamer/DotIsle",
                        "gitcodeRepository": "https://gitcode.com/Heiamer/DotIsle",
                    }
                ),
                encoding="utf-8",
            )
            manifest_path = root / "manifest.json"

            def fake_run_channel(channel, *args, **kwargs):
                if channel == "gitee":
                    return {
                        "channel": "gitee",
                        "ok": True,
                        "assets": {archive.name: "https://gitee.com/a.zip"},
                    }
                raise channels.GitCodeMirrorDegradedError(
                    "GitCode 镜像只读同步等待超时"
                )

            output = io.StringIO()
            with (
                mock.patch.dict(
                    channels.os.environ,
                    {"GITEE_TOKEN": "tok-gitee", "GITCODE_TOKEN": "tok-gitcode"},
                    clear=False,
                ),
                mock.patch.object(channels, "run_channel", side_effect=fake_run_channel),
                contextlib.redirect_stdout(output),
            ):
                rc = channels.publish(
                    version,
                    assets_dir,
                    notes,
                    sources,
                    root,
                    channels=("gitee", "gitcode"),
                    output_manifest=manifest_path,
                    allow_gitcode_degrade=True,
                )
            self.assertEqual(rc, 0)
            self.assertIn("::warning::[gitcode]", output.getvalue())
            manifest = json.loads(manifest_path.read_text(encoding="utf-8"))
            self.assertTrue(manifest["channels"]["gitee"]["ok"])
            self.assertFalse(manifest["channels"]["gitcode"]["ok"])
            self.assertTrue(manifest["channels"]["gitcode"]["degraded"])


if __name__ == "__main__":
    unittest.main()
