"""Shared internal test harness helpers for DotIsle Python verification scripts.

Provides:
- ``pipe_request``: Win32 named-pipe newline-delimited JSON IPC client.
- ``write_consent`` / ``write_baseline_settings``: isolated test data seeding.
- ``poll_until``: monotonic-clock polling loop with optional exception catching
  and custom timeout callbacks.
"""

from __future__ import annotations

import ctypes
import hashlib
import json
import re
import time
from pathlib import Path

REPO_ROOT = Path(__file__).resolve().parents[1]
CONSENT_DISCLAIMER = REPO_ROOT / "Go" / "settings-center" / "consent" / "disclaimer.zh-CN.txt"
CONSENT_REVISION = "2026-11-17.1"
DEFAULT_RUNTIME_VERSION = "5.6.3"
PIPE_CLOSED_ERRORS = (109, 232, 233)

BASELINE_SETTINGS = {
    "AutoStart": False,
    "AutoCheckUpdatesEnabled": False,
    "DeviceRemindersEnabled": False,
    "SystemStateHintsEnabled": False,
    "NotificationsEnabled": False,
    "TodoSoundEnabled": False,
    "NotificationSoundEnabled": False,
    "DeviceSoundEnabled": False,
    "GestureTutorialSeen": True,
    "OnlineSongInfo": False,
}

_PIPE_KERNEL = None


def _get_pipe_kernel():
    """Lazily load and configure kernel32 named-pipe functions on Windows."""
    global _PIPE_KERNEL
    if _PIPE_KERNEL is None:
        from ctypes import wintypes

        kernel = ctypes.WinDLL("kernel32", use_last_error=True)
        kernel.WaitNamedPipeW.argtypes = [wintypes.LPCWSTR, wintypes.DWORD]
        kernel.WaitNamedPipeW.restype = wintypes.BOOL
        kernel.PeekNamedPipe.argtypes = [
            wintypes.HANDLE,
            ctypes.c_void_p,
            wintypes.DWORD,
            ctypes.c_void_p,
            ctypes.POINTER(wintypes.DWORD),
            ctypes.c_void_p,
        ]
        kernel.PeekNamedPipe.restype = wintypes.BOOL
        _PIPE_KERNEL = kernel
    return _PIPE_KERNEL


def _get_osfhandle(fd: int):
    import msvcrt

    return msvcrt.get_osfhandle(fd)


def _get_last_error() -> int:
    return ctypes.get_last_error()


def _raise_win_error(error_code: int) -> None:
    if hasattr(ctypes, "WinError"):
        raise ctypes.WinError(error_code)
    raise OSError(error_code, f"Win32 error {error_code}")


def pipe_request(
    pipe: str,
    command: str,
    value=None,
    *,
    timeout: float = 8.0,
    connect_timeout: float = 4.0,
    connect_interval: float = 0.01,
    ensure_ascii: bool = True,
    allow_closed: bool = False,
    connect_error=None,
):
    """Send a version-1 JSON request over a Windows named pipe and return the reply."""
    kernel = _get_pipe_kernel()
    deadline = time.monotonic() + connect_timeout
    stream = None
    while True:
        if kernel.WaitNamedPipeW(pipe, 100):
            try:
                stream = open(pipe, "r+b", buffering=0)
                break
            except OSError:
                pass
        if time.monotonic() >= deadline:
            if connect_error is not None:
                raise connect_error() if callable(connect_error) else connect_error
            raise TimeoutError(f"Cannot connect to test pipe for {command}")
        time.sleep(connect_interval)

    with stream:
        # Retry only connection establishment; never replay a mutation.
        packet = (
            json.dumps(
                {"version": 1, "command": command, "value": value},
                ensure_ascii=ensure_ascii,
            )
            + "\n"
        )
        try:
            stream.write(packet.encode("utf-8"))
        except OSError:
            if allow_closed:
                return None
            raise

        response = bytearray()
        deadline = time.monotonic() + timeout
        while time.monotonic() < deadline:
            available = ctypes.c_ulong()
            if not kernel.PeekNamedPipe(
                _get_osfhandle(stream.fileno()),
                None,
                0,
                None,
                ctypes.byref(available),
                None,
            ):
                error = _get_last_error()
                if b"\n" in response:
                    line = response.split(b"\n", 1)[0]
                    return json.loads(line.decode("utf-8", "replace"))
                if allow_closed and error in PIPE_CLOSED_ERRORS:
                    return None
                _raise_win_error(error)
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
                    line = response.split(b"\n", 1)[0]
                    return json.loads(line.decode("utf-8", "replace"))
            time.sleep(0.005)

        if allow_closed:
            return None
        raise TimeoutError(f"Pipe response timed out: {command}")


def read_runtime_version(
    runtime: Path | None = None,
    *,
    repo_root: Path = REPO_ROOT,
    default: str = DEFAULT_RUNTIME_VERSION,
) -> str:
    """Read the runtime version with graceful fallbacks.

    Resolution order:
    1. ``runtime/Assets/RuntimeFiles.json`` (``version`` field)
    2. Repository ``VERSION`` file (first non-empty line)
    3. ``Cpp/island-core/CMakeLists.txt`` (``project(island_core VERSION x.y.z ...)``)
    4. ``default`` fallback constant
    """
    if runtime is not None:
        manifest = Path(runtime) / "Assets" / "RuntimeFiles.json"
        if manifest.is_file():
            try:
                parsed = json.loads(manifest.read_text(encoding="utf-8"))
                if isinstance(parsed, dict):
                    version = str(parsed.get("version", "") or "").strip()
                    if version:
                        return version
            except (OSError, ValueError):
                pass

    version_file = Path(repo_root) / "VERSION"
    if version_file.is_file():
        try:
            for line in version_file.read_text(encoding="utf-8", errors="replace").splitlines():
                stripped = line.strip()
                if stripped:
                    return stripped
        except OSError:
            pass

    cmake_file = Path(repo_root) / "Cpp" / "island-core" / "CMakeLists.txt"
    if cmake_file.is_file():
        try:
            text = cmake_file.read_text(encoding="utf-8", errors="replace")
            match = re.search(r"project\(\s*island_core\s+VERSION\s+([0-9]+\.[0-9]+\.[0-9]+)", text)
            if match:
                return match.group(1)
        except OSError:
            pass

    return default


def write_consent(data: Path, runtime: Path | None = None, *, minimal: bool = False) -> Path:
    """Seed an isolated consent.json in ``data``.

    When ``minimal=True``, writes the compact accepted payload used by smoke
    tests. Otherwise hashes the repository disclaimer and reads ``version`` via
    ``read_runtime_version(runtime)``, gracefully degrading when
    ``runtime/Assets/RuntimeFiles.json`` is absent (e.g. CI ``full-e2e-gate``).
    """
    data_dir = Path(data)
    data_dir.mkdir(parents=True, exist_ok=True)
    target = data_dir / "consent.json"
    if minimal:
        payload = {"accepted": True, "acceptedAtUnix": 1}
        target.write_text(json.dumps(payload, separators=(",", ":")), encoding="utf-8")
        return target
    if runtime is None:
        raise ValueError("runtime is required when minimal is False")
    try:
        text = CONSENT_DISCLAIMER.read_text(encoding="utf-8")
    except OSError:
        text = ""
    app_version = read_runtime_version(runtime)
    payload = {
        "appVersion": app_version,
        "revision": CONSENT_REVISION,
        "sha256": hashlib.sha256(text.encode()).hexdigest(),
        "accepted": True,
        "acceptedAtUnix": int(time.time()),
    }
    target.write_text(json.dumps(payload), encoding="utf-8")
    return target


def write_baseline_settings(data: Path, overrides: dict | None = None) -> Path:
    """Seed ``settings.json`` with the ten shared baseline keys plus overrides."""
    settings = dict(BASELINE_SETTINGS)
    if overrides:
        settings.update(overrides)
    target = Path(data) / "settings.json"
    target.write_text(json.dumps(settings), encoding="utf-8")
    return target


def poll_until(
    fn,
    *,
    timeout: float = 20.0,
    interval: float = 0.1,
    catch=(),
    on_timeout=None,
):
    """Poll ``fn()`` until it returns a truthy value or the monotonic deadline expires."""
    deadline = time.monotonic() + timeout
    last_error = None
    while time.monotonic() < deadline:
        try:
            result = fn()
            if result:
                return result
        except catch as error:
            last_error = error
        time.sleep(interval)

    if on_timeout is not None:
        outcome = on_timeout(last_error)
        if isinstance(outcome, BaseException):
            raise outcome
        raise TimeoutError(str(outcome) if outcome is not None else "poll_until timed out")
    detail = f" ({last_error})" if last_error is not None else ""
    raise TimeoutError(f"poll_until timed out{detail}")
