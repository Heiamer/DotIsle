"""Unified Windows Named Pipe IPC client and isolated environment helpers for DotIsle E2E tests."""

from __future__ import annotations

import ctypes
import json
import os
import threading
import time
import uuid
from pathlib import Path
from typing import Any, Protocol

TEST_PIPE_PREFIX = "LyricIsland.Settings.test.cpp."

if os.name == "nt":
    import msvcrt
    from ctypes import wintypes

    _kernel32 = ctypes.WinDLL("kernel32", use_last_error=True)
    _kernel32.WaitNamedPipeW.argtypes = [wintypes.LPCWSTR, wintypes.DWORD]
    _kernel32.WaitNamedPipeW.restype = wintypes.BOOL
    _kernel32.PeekNamedPipe.argtypes = [
        wintypes.HANDLE,
        ctypes.c_void_p,
        wintypes.DWORD,
        ctypes.c_void_p,
        ctypes.POINTER(wintypes.DWORD),
        ctypes.c_void_p,
    ]
    _kernel32.PeekNamedPipe.restype = wintypes.BOOL
else:
    msvcrt = None  # type: ignore[assignment]
    wintypes = None  # type: ignore[assignment]
    _kernel32 = None  # type: ignore[assignment]


class PipeTransport(Protocol):
    def request(self, command: str, value: Any = None, timeout_s: float = 8.0) -> dict[str, Any]: ...


def make_test_pipe_name(tag: str, *, prefix: str = TEST_PIPE_PREFIX) -> str:
    safe_tag = "".join(ch if ch.isalnum() or ch in "._-" else "_" for ch in tag)
    suffix = f"{safe_tag}.{os.getpid()}.{uuid.uuid4().hex[:8]}"
    return f"{prefix}{suffix}"


def validate_test_pipe_name(pipe_name: str, *, prefix: str = TEST_PIPE_PREFIX) -> None:
    if not pipe_name.startswith(prefix):
        raise ValueError(
            f"测试管道名必须以 {prefix!r} 开头以激活 DOTISLE_TEST_STORE 隔离存储，实际值: {pipe_name!r}"
        )


def build_isolated_env(
    data_dir: Path,
    pipe_name: str,
    base_env: dict[str, str] | None = None,
) -> dict[str, str]:
    validate_test_pipe_name(pipe_name)
    env = dict(os.environ if base_env is None else base_env)
    env["DOTISLE_POC_MEDIA"] = "0"
    env["DOTISLE_TEST_STORE"] = "1"
    env["LYRICISLAND_TEST_PIPE"] = pipe_name
    env["LYRICISLAND_NATIVE_DATA"] = str(data_dir)
    return env


class WindowsNamedPipeClient:
    """Line-delimited JSON v1 Named Pipe client aligned with Cpp/island-core/src/settings.cpp."""

    def __init__(self, pipe_name: str, connect_timeout_s: float = 12.0) -> None:
        self.pipe_name = pipe_name
        if pipe_name.startswith("\\\\.\\pipe\\"):
            self.pipe_path = pipe_name
        else:
            self.pipe_path = "\\\\.\\pipe\\" + pipe_name
        self.connect_timeout_s = connect_timeout_s

    def request(self, command: str, value: Any = None, timeout_s: float = 8.0) -> dict[str, Any]:
        payload = (
            json.dumps({"version": 1, "command": command, "value": value}, ensure_ascii=False).encode("utf-8")
            + b"\n"
        )
        return self.send_raw_line(payload, timeout_s=timeout_s)

    def request_fragmented(
        self,
        command: str,
        value: Any = None,
        chunk_size: int = 13,
        timeout_s: float = 8.0,
    ) -> dict[str, Any]:
        payload = (
            json.dumps({"version": 1, "command": command, "value": value}, ensure_ascii=False).encode("utf-8")
            + b"\n"
        )
        return self.send_raw_line(payload, timeout_s=timeout_s, chunk_size=chunk_size)

    def send_raw_line(
        self,
        payload: bytes,
        timeout_s: float = 8.0,
        chunk_size: int | None = None,
    ) -> dict[str, Any]:
        deadline = time.monotonic() + self.connect_timeout_s
        last_err: OSError | None = None
        handle = None
        while time.monotonic() < deadline:
            try:
                handle = Path(self.pipe_path).open("r+b", buffering=0)
                break
            except OSError as exc:
                last_err = exc
                time.sleep(0.12)
        if handle is None:
            raise ConnectionError(f"无法连接命名管道 {self.pipe_path}: {last_err}")
        with handle:
            if chunk_size is not None and chunk_size > 0:
                handle.writelines(
                    payload[idx : idx + chunk_size] for idx in range(0, len(payload), chunk_size)
                )
            else:
                handle.write(payload)
            return self._read_line(handle, timeout_s)

    @staticmethod
    def _read_line(handle: Any, timeout_s: float) -> dict[str, Any]:
        box: dict[str, bytes | None] = {"line": None}
        err_box: dict[str, Exception | None] = {"exc": None}

        def reader() -> None:
            buf = bytearray()
            try:
                while b"\n" not in buf:
                    chunk = handle.read(65536)
                    if not chunk:
                        break
                    buf.extend(chunk)
                    if len(buf) > 2 * 1024 * 1024:
                        break
                box["line"] = bytes(buf)
            except OSError as exc:
                err_box["exc"] = exc

        worker = threading.Thread(target=reader, daemon=True)
        worker.start()
        worker.join(timeout_s)
        if worker.is_alive():
            raise TimeoutError(f"等待命名管道响应超时（>{timeout_s:.1f}s）")
        if err_box["exc"] is not None:
            raise ConnectionError(f"读取命名管道响应失败: {err_box['exc']}") from err_box["exc"]
        raw = box["line"]
        if not raw or b"\n" not in raw:
            raise ConnectionError("命名管道对端在返回完整 JSON 行前关闭连接")
        first_line = raw.split(b"\n", 1)[0].decode("utf-8", errors="replace")
        parsed = json.loads(first_line)
        if not isinstance(parsed, dict):
            raise TypeError(f"管道返回非 JSON 对象: {parsed!r}")
        return parsed


def wait_pipe_request(
    pipe_name_or_path: str,
    command: str,
    value: Any = None,
    *,
    timeout: float = 8.0,
    connect_timeout: float = 4.0,
    allow_closed: bool = False,
) -> dict[str, Any] | None:
    """Send a JSON v1 request using WaitNamedPipeW + PeekNamedPipe (Windows) for responsive polling."""
    if os.name != "nt" or _kernel32 is None or msvcrt is None or wintypes is None:
        raise RuntimeError("wait_pipe_request requires Windows Named Pipes")

    pipe_path = (
        pipe_name_or_path
        if pipe_name_or_path.startswith("\\\\.\\pipe\\")
        else "\\\\.\\pipe\\" + pipe_name_or_path
    )
    deadline = time.monotonic() + connect_timeout
    stream = None
    while True:
        if _kernel32.WaitNamedPipeW(pipe_path, 100):
            try:
                stream = Path(pipe_path).open("r+b", buffering=0)  # noqa: SIM115 - enters `with stream:` immediately below
                break
            except OSError:
                pass
        if time.monotonic() >= deadline:
            raise TimeoutError(f"Cannot connect to test pipe for {command}: {pipe_path}")
        time.sleep(0.01)

    with stream:
        packet = (json.dumps({"version": 1, "command": command, "value": value}, ensure_ascii=False) + "\n").encode(
            "utf-8"
        )
        try:
            stream.write(packet)
        except OSError:
            if allow_closed:
                return None
            raise

        response = bytearray()
        deadline = time.monotonic() + timeout
        while time.monotonic() < deadline:
            available = wintypes.DWORD()
            if not _kernel32.PeekNamedPipe(
                msvcrt.get_osfhandle(stream.fileno()),
                None,
                0,
                None,
                ctypes.byref(available),
                None,
            ):
                error = ctypes.get_last_error()
                if allow_closed and error in (109, 232, 233):
                    return None
                raise ctypes.WinError(error)
            if available.value:
                try:
                    chunk = stream.read(min(available.value, 65536))
                except OSError:
                    if allow_closed:
                        return None
                    raise
                if not chunk:
                    if allow_closed:
                        return None
                    continue
                response.extend(chunk)
                if b"\n" in response:
                    return json.loads(response.split(b"\n", 1)[0].decode("utf-8", errors="replace"))
            time.sleep(0.005)
        if allow_closed:
            return None
        raise TimeoutError(f"Pipe response timed out: {command}")
