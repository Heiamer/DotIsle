"""Unit tests for shared test helpers in tests/_harness.py."""

from __future__ import annotations

import hashlib
import json
import sys
import tempfile
import unittest
from pathlib import Path
from unittest import mock

TESTS_DIR = Path(__file__).resolve().parent
if str(TESTS_DIR) not in sys.path:
    sys.path.insert(0, str(TESTS_DIR))

import _harness
from _harness import (
    BASELINE_SETTINGS,
    CONSENT_DISCLAIMER,
    CONSENT_REVISION,
    PIPE_CLOSED_ERRORS,
    pipe_request,
    poll_until,
    write_baseline_settings,
    write_consent,
)


class _FakePipeStream:
    """In-memory stand-in for a Windows named-pipe binary stream."""

    def __init__(self, chunks=None, *, write_error=None, read_error=None):
        self.written = bytearray()
        self._chunks = list(chunks or [])
        self._write_error = write_error
        self._read_error = read_error
        self.closed = False

    def __enter__(self):
        return self

    def __exit__(self, exc_type, exc, tb):
        self.closed = True
        return False

    def fileno(self):
        return 42

    def write(self, data: bytes):
        if self._write_error is not None:
            raise self._write_error
        self.written.extend(data)
        return len(data)

    def read(self, size: int) -> bytes:
        if self._read_error is not None:
            raise self._read_error
        if not self._chunks:
            return b""
        chunk = self._chunks.pop(0)
        return chunk[:size]


class _FakeKernel:
    def __init__(self, *, wait_results=None, peek_sequence=None):
        self.wait_results = list(wait_results if wait_results is not None else [1])
        self.peek_sequence = list(peek_sequence or [])
        self.wait_calls = 0
        self.peek_calls = 0

    def WaitNamedPipeW(self, pipe, timeout_ms):
        self.wait_calls += 1
        if self.wait_results:
            return self.wait_results.pop(0)
        return 0

    def PeekNamedPipe(self, handle, buf, size, read_ptr, avail_ptr, left_ptr):
        self.peek_calls += 1
        if not self.peek_sequence:
            avail_ptr._obj.value = 0
            return 1
        ok, available = self.peek_sequence.pop(0)
        avail_ptr._obj.value = available
        return ok


class PipeRequestTests(unittest.TestCase):
    def test_sends_json_and_reads_chunked_response(self):
        reply = b'{"success":true,"text":"\xe4\xb8\xad\xe6\x96\x87"}\nextra'
        stream = _FakePipeStream([reply[:12], reply[12:]])
        kernel = _FakeKernel(
            wait_results=[0, 1],
            peek_sequence=[(1, 0), (1, 12), (1, len(reply) - 12)],
        )

        with (
            mock.patch.object(_harness, "_get_pipe_kernel", return_value=kernel),
            mock.patch.object(_harness, "_get_osfhandle", return_value=1234),
            mock.patch("builtins.open", return_value=stream),
            mock.patch.object(_harness.time, "sleep"),
        ):
            result = pipe_request(r"\\.\pipe\test", "update", {"label": "中文"}, ensure_ascii=False)

        self.assertEqual(result, {"success": True, "text": "中文"})
        self.assertTrue(stream.closed)
        self.assertIn("中文".encode(), bytes(stream.written))
        self.assertTrue(bytes(stream.written).endswith(b"\n"))
        sent = json.loads(bytes(stream.written).decode("utf-8"))
        self.assertEqual(sent, {"version": 1, "command": "update", "value": {"label": "中文"}})

    def test_ensure_ascii_true_escapes_non_ascii(self):
        stream = _FakePipeStream([b'{"ok":true}\n'])
        kernel = _FakeKernel(wait_results=[1], peek_sequence=[(1, 12)])

        with (
            mock.patch.object(_harness, "_get_pipe_kernel", return_value=kernel),
            mock.patch.object(_harness, "_get_osfhandle", return_value=1234),
            mock.patch("builtins.open", return_value=stream),
            mock.patch.object(_harness.time, "sleep"),
        ):
            pipe_request(r"\\.\pipe\test", "ping", {"label": "中文"}, ensure_ascii=True)

        self.assertNotIn("中文".encode(), bytes(stream.written))
        self.assertIn(b"\\u4e2d\\u6587", bytes(stream.written))

    def test_connect_timeout_raises_default_or_custom_error(self):
        kernel = _FakeKernel(wait_results=[0, 0])
        times = iter([0.0, 0.5, 5.0])

        with (
            mock.patch.object(_harness, "_get_pipe_kernel", return_value=kernel),
            mock.patch.object(_harness.time, "monotonic", side_effect=times),
            mock.patch.object(_harness.time, "sleep"),
        ):
            with self.assertRaises(TimeoutError):
                pipe_request(r"\\.\pipe\test", "state", connect_timeout=1.0)

        kernel2 = _FakeKernel(wait_results=[0])
        times2 = iter([0.0, 2.0])
        with (
            mock.patch.object(_harness, "_get_pipe_kernel", return_value=kernel2),
            mock.patch.object(_harness.time, "monotonic", side_effect=times2),
            mock.patch.object(_harness.time, "sleep"),
        ):
            with self.assertRaisesRegex(ConnectionError, "无法连接管道"):
                pipe_request(
                    r"\\.\pipe\test",
                    "state",
                    connect_timeout=1.0,
                    connect_error=lambda: ConnectionError("无法连接管道"),
                )

    def test_allow_closed_handles_win32_pipe_closed_errors(self):
        for code in PIPE_CLOSED_ERRORS:
            with self.subTest(error_code=code):
                stream = _FakePipeStream()
                kernel = _FakeKernel(wait_results=[1], peek_sequence=[(0, 0)])
                with (
                    mock.patch.object(_harness, "_get_pipe_kernel", return_value=kernel),
                    mock.patch.object(_harness, "_get_osfhandle", return_value=1234),
                    mock.patch("builtins.open", return_value=stream),
                    mock.patch.object(_harness, "_get_last_error", return_value=code),
                    mock.patch.object(_harness.time, "sleep"),
                ):
                    self.assertIsNone(pipe_request(r"\\.\pipe\test", "exit", allow_closed=True))

    def test_allow_closed_still_raises_for_non_closed_win32_error(self):
        stream = _FakePipeStream()
        kernel = _FakeKernel(wait_results=[1], peek_sequence=[(0, 0)])
        with (
            mock.patch.object(_harness, "_get_pipe_kernel", return_value=kernel),
            mock.patch.object(_harness, "_get_osfhandle", return_value=1234),
            mock.patch("builtins.open", return_value=stream),
            mock.patch.object(_harness, "_get_last_error", return_value=5),
            mock.patch.object(_harness.time, "sleep"),
        ):
            with self.assertRaises(OSError):
                pipe_request(r"\\.\pipe\test", "exit", allow_closed=True)

    def test_allow_closed_handles_write_read_empty_and_timeout(self):
        # 1. write OSError
        stream = _FakePipeStream(write_error=BrokenPipeError("closed"))
        kernel = _FakeKernel(wait_results=[1, 1])
        with (
            mock.patch.object(_harness, "_get_pipe_kernel", return_value=kernel),
            mock.patch("builtins.open", return_value=stream),
        ):
            self.assertIsNone(pipe_request(r"\\.\pipe\test", "exit", allow_closed=True))
            with self.assertRaises(BrokenPipeError):
                pipe_request(r"\\.\pipe\test", "exit", allow_closed=False)

        # 2. read OSError
        stream = _FakePipeStream(read_error=BrokenPipeError("closed"))
        kernel = _FakeKernel(wait_results=[1], peek_sequence=[(1, 16)])
        with (
            mock.patch.object(_harness, "_get_pipe_kernel", return_value=kernel),
            mock.patch.object(_harness, "_get_osfhandle", return_value=1234),
            mock.patch("builtins.open", return_value=stream),
        ):
            self.assertIsNone(pipe_request(r"\\.\pipe\test", "exit", allow_closed=True))

        # 3. empty chunk
        stream = _FakePipeStream([b""])
        kernel = _FakeKernel(wait_results=[1], peek_sequence=[(1, 8)])
        with (
            mock.patch.object(_harness, "_get_pipe_kernel", return_value=kernel),
            mock.patch.object(_harness, "_get_osfhandle", return_value=1234),
            mock.patch("builtins.open", return_value=stream),
        ):
            self.assertIsNone(pipe_request(r"\\.\pipe\test", "exit", allow_closed=True))

        # 4. read timeout
        stream = _FakePipeStream()
        kernel = _FakeKernel(wait_results=[1])
        with (
            mock.patch.object(_harness, "_get_pipe_kernel", return_value=kernel),
            mock.patch.object(_harness, "_get_osfhandle", return_value=1234),
            mock.patch("builtins.open", return_value=stream),
            mock.patch.object(_harness.time, "monotonic", side_effect=[0.0, 0.0, 10.0]),
        ):
            self.assertIsNone(pipe_request(r"\\.\pipe\test", "exit", timeout=1.0, allow_closed=True))

        stream = _FakePipeStream()
        kernel = _FakeKernel(wait_results=[1])
        with (
            mock.patch.object(_harness, "_get_pipe_kernel", return_value=kernel),
            mock.patch.object(_harness, "_get_osfhandle", return_value=1234),
            mock.patch("builtins.open", return_value=stream),
            mock.patch.object(_harness.time, "monotonic", side_effect=[0.0, 0.0, 10.0]),
        ):
            with self.assertRaisesRegex(TimeoutError, "Pipe response timed out: state"):
                pipe_request(r"\\.\pipe\test", "state", timeout=1.0, allow_closed=False)


class ConsentAndSettingsTests(unittest.TestCase):
    def test_write_consent_full_and_minimal(self):
        with tempfile.TemporaryDirectory() as tmp:
            root = Path(tmp)
            data = root / "data"
            runtime = root / "runtime"
            data.mkdir()
            (runtime / "Assets").mkdir(parents=True)
            (runtime / "Assets" / "RuntimeFiles.json").write_text(json.dumps({"version": "5.6.2"}), encoding="utf-8")

            path = write_consent(data, runtime)
            payload = json.loads(path.read_text(encoding="utf-8"))
            expected_sha = hashlib.sha256(CONSENT_DISCLAIMER.read_text(encoding="utf-8").encode()).hexdigest()
            self.assertEqual(payload["appVersion"], "5.6.2")
            self.assertEqual(payload["revision"], CONSENT_REVISION)
            self.assertEqual(payload["sha256"], expected_sha)
            self.assertTrue(payload["accepted"])
            self.assertIsInstance(payload["acceptedAtUnix"], int)

            minimal_dir = root / "minimal"
            minimal_dir.mkdir()
            minimal_path = write_consent(minimal_dir, minimal=True)
            self.assertEqual(
                minimal_path.read_text(encoding="utf-8"),
                '{"accepted":true,"acceptedAtUnix":1}',
            )

            with self.assertRaises(ValueError):
                write_consent(minimal_dir)

    def test_write_consent_degrades_gracefully_without_runtime_files_json(self):
        with tempfile.TemporaryDirectory() as tmp:
            root = Path(tmp)
            data = root / "nested" / "data"
            runtime = root / "runtime_no_manifest"
            runtime.mkdir(parents=True)

            # 无 Assets/RuntimeFiles.json 时不得抛 FileNotFoundError，应自动回退读取仓库 VERSION/默认版本
            path = write_consent(data, runtime)
            self.assertTrue(path.is_file())
            payload = json.loads(path.read_text(encoding="utf-8"))
            self.assertTrue(payload["accepted"])
            self.assertTrue(payload["appVersion"])
            self.assertEqual(payload["revision"], CONSENT_REVISION)

            # read_runtime_version 回退链路：RuntimeFiles.json -> VERSION -> CMakeLists.txt -> default
            fake_repo = root / "fake_repo"
            fake_repo.mkdir()
            self.assertEqual(_harness.read_runtime_version(runtime, repo_root=fake_repo, default="9.9.9"), "9.9.9")

            cmake = fake_repo / "Cpp" / "island-core" / "CMakeLists.txt"
            cmake.parent.mkdir(parents=True)
            cmake.write_text("project(island_core VERSION 5.7.1 LANGUAGES CXX)\n", encoding="utf-8")
            self.assertEqual(_harness.read_runtime_version(runtime, repo_root=fake_repo), "5.7.1")

            (fake_repo / "VERSION").write_text("5.8.2\n", encoding="utf-8")
            self.assertEqual(_harness.read_runtime_version(runtime, repo_root=fake_repo), "5.8.2")

            (runtime / "Assets").mkdir(parents=True)
            (runtime / "Assets" / "RuntimeFiles.json").write_text(json.dumps({"version": "5.9.0"}), encoding="utf-8")
            self.assertEqual(_harness.read_runtime_version(runtime, repo_root=fake_repo), "5.9.0")

    def test_write_baseline_settings_and_overrides(self):
        with tempfile.TemporaryDirectory() as tmp:
            data = Path(tmp)
            path = write_baseline_settings(data)
            loaded = json.loads(path.read_text(encoding="utf-8"))
            self.assertEqual(loaded, BASELINE_SETTINGS)
            self.assertEqual(len(loaded), 10)

            write_baseline_settings(
                data,
                {"UpdateGlowEnabled": True, "UpdateMatrixMarker": "keep-me"},
            )
            overridden = json.loads(path.read_text(encoding="utf-8"))
            self.assertEqual(overridden["UpdateGlowEnabled"], True)
            self.assertEqual(overridden["UpdateMatrixMarker"], "keep-me")
            self.assertNotIn("UpdateMatrixMarker", BASELINE_SETTINGS)


class PollUntilTests(unittest.TestCase):
    def test_returns_first_truthy_result(self):
        values = iter([None, False, {"ready": True}])
        with mock.patch.object(_harness.time, "sleep") as sleep_mock:
            result = poll_until(lambda: next(values), timeout=5.0, interval=0.05)
        self.assertEqual(result, {"ready": True})
        self.assertEqual(sleep_mock.call_count, 2)

    def test_catches_configured_exceptions_and_reports_last_error(self):
        attempts = [0]

        def flaky():
            attempts[0] += 1
            if attempts[0] < 3:
                raise RuntimeError(f"boom {attempts[0]}")
            return "ok"

        with mock.patch.object(_harness.time, "sleep"):
            self.assertEqual(poll_until(flaky, timeout=5.0, interval=0.01, catch=RuntimeError), "ok")

        seen = []

        def always_fails():
            raise RuntimeError("still broken")

        with (
            mock.patch.object(_harness.time, "monotonic", side_effect=[0.0, 0.1, 2.0]),
            mock.patch.object(_harness.time, "sleep"),
        ):
            with self.assertRaisesRegex(AssertionError, "custom: still broken"):
                poll_until(
                    always_fails,
                    timeout=1.0,
                    interval=0.01,
                    catch=Exception,
                    on_timeout=lambda err: (seen.append(err), AssertionError(f"custom: {err}"))[1],
                )
        self.assertEqual(len(seen), 1)
        self.assertIsInstance(seen[0], RuntimeError)

    def test_uncaught_exception_propagates_immediately(self):
        def bad():
            raise AssertionError("foreground lost")

        with self.assertRaisesRegex(AssertionError, "foreground lost"):
            poll_until(bad, timeout=5.0, interval=0.01)

    def test_default_timeout_and_raising_callback(self):
        with (
            mock.patch.object(_harness.time, "monotonic", side_effect=[0.0, 2.0]),
            mock.patch.object(_harness.time, "sleep"),
        ):
            with self.assertRaises(TimeoutError):
                poll_until(lambda: False, timeout=1.0, interval=0.01)

        def raise_custom(_err):
            raise AssertionError({"code": 42})

        with (
            mock.patch.object(_harness.time, "monotonic", side_effect=[0.0, 2.0]),
            mock.patch.object(_harness.time, "sleep"),
        ):
            with self.assertRaises(AssertionError) as ctx:
                poll_until(lambda: False, timeout=1.0, interval=0.01, on_timeout=raise_custom)
        self.assertEqual(ctx.exception.args[0], {"code": 42})


class DotIsleE2EPipeClientTests(unittest.TestCase):
    def test_pipe_client_delegates_to_harness_with_ensure_ascii_false(self):
        import dotisle_e2e

        client = dotisle_e2e.PipeClient("LyricIsland.Test")
        with mock.patch.object(dotisle_e2e, "pipe_request", return_value={"ok": True}) as patched:
            reply = client.request("state", {"k": "值"}, timeout_s=3.5)

        self.assertEqual(reply, {"ok": True})
        self.assertEqual(patched.call_count, 1)
        args, kwargs = patched.call_args
        self.assertEqual(args, (r"\\.\pipe\LyricIsland.Test", "state", {"k": "值"}))
        self.assertEqual(kwargs["timeout"], 3.5)
        self.assertEqual(kwargs["connect_timeout"], 10.0)
        self.assertIs(kwargs["ensure_ascii"], False)
        self.assertIsInstance(kwargs["connect_error"](), ConnectionError)


if __name__ == "__main__":
    unittest.main()
