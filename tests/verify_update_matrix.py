"""DotIsle 3.0 update acceptance matrix (isolated copies only).

Covers real DotIsle.Updater.exe apply and rollback paths against a packaged
portable runtime directory and ZIP archive without relying on external local
release directories, plus optional historical upgrade/downgrade scenarios when
--old-zips-dir is explicitly provided.

Every scenario runs in its own temporary directory with a unique test pipe and
data directory; the user's real DotIsle installation is never touched. Cleanup
is strict and never ignores errors so leaked file handles fail immediately.
"""

from __future__ import annotations

import argparse
import ctypes
import hashlib
import json
import os
import re
import shutil
import subprocess
import sys
import tempfile
import threading
import time
import traceback
import uuid
import zipfile
from collections.abc import Callable
from dataclasses import dataclass
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer
from pathlib import Path
from typing import Any

if os.name == "nt":
    import msvcrt
    from ctypes import wintypes

    kernel32 = ctypes.WinDLL("kernel32", use_last_error=True)
    kernel32.WaitNamedPipeW.argtypes = [wintypes.LPCWSTR, wintypes.DWORD]
    kernel32.WaitNamedPipeW.restype = wintypes.BOOL
    kernel32.PeekNamedPipe.argtypes = [
        wintypes.HANDLE,
        ctypes.c_void_p,
        wintypes.DWORD,
        ctypes.c_void_p,
        ctypes.POINTER(wintypes.DWORD),
        ctypes.c_void_p,
    ]
    kernel32.PeekNamedPipe.restype = wintypes.BOOL
    kernel32.OpenProcess.argtypes = [wintypes.DWORD, wintypes.BOOL, wintypes.DWORD]
    kernel32.OpenProcess.restype = wintypes.HANDLE
    kernel32.GetExitCodeProcess.argtypes = [wintypes.HANDLE, ctypes.POINTER(wintypes.DWORD)]
    kernel32.GetExitCodeProcess.restype = wintypes.BOOL
    kernel32.TerminateProcess.argtypes = [wintypes.HANDLE, wintypes.UINT]
    kernel32.TerminateProcess.restype = wintypes.BOOL
    kernel32.WaitForSingleObject.argtypes = [wintypes.HANDLE, wintypes.DWORD]
    kernel32.WaitForSingleObject.restype = wintypes.DWORD
    kernel32.CloseHandle.argtypes = [wintypes.HANDLE]
    kernel32.CloseHandle.restype = wintypes.BOOL
    kernel32.CreateFileW.argtypes = [
        wintypes.LPCWSTR,
        wintypes.DWORD,
        wintypes.DWORD,
        ctypes.c_void_p,
        wintypes.DWORD,
        wintypes.DWORD,
        wintypes.HANDLE,
    ]
    kernel32.CreateFileW.restype = wintypes.HANDLE
    kernel32.INVALID_HANDLE_VALUE = ctypes.c_void_p(-1).value
else:
    msvcrt = None  # type: ignore[assignment]
    wintypes = None  # type: ignore[assignment]
    kernel32 = None  # type: ignore[assignment]

ROOT = Path(__file__).resolve().parent.parent
REQUIRED_BINS = [
    "LyricIsland.exe",
    "LyricIsland.Center.exe",
    "DotIsle.Updater.exe",
    "dotisle_core.dll",
    "dotisle_desktop.dll",
]

PROCESS_QUERY_LIMITED_INFORMATION = 0x1000
PROCESS_TERMINATE = 0x0001
SYNCHRONIZE = 0x00100000
STILL_ACTIVE = 259
FILE_SHARE_READ = 0x1
FILE_SHARE_WRITE = 0x2
OPEN_EXISTING = 3
FILE_ATTRIBUTE_NORMAL = 0x80


@dataclass(frozen=True)
class MatrixContext:
    runtime: Path
    version: str
    package_zip: Path | None = None
    old_dir: Path | None = None
    old_zips_dir: Path | None = None


def bump_patch_version(version: str, delta: int = 1) -> str:
    """Return a synthetic higher patch version (e.g. 5.6.4 + 1 -> 5.6.5)."""
    base = version.split("-", 1)[0]
    match = re.fullmatch(r"(\d+)\.(\d+)\.(\d+)", base)
    if not match:
        raise ValueError(f"Unsupported semantic version format: {version!r}")
    major, minor, patch = (int(part) for part in match.groups())
    return f"{major}.{minor}.{patch + delta}"


def detect_runtime_version(runtime: Path) -> str:
    """Read version from Assets/RuntimeFiles.json or Portable.json inside runtime."""
    inv_path = runtime / "Assets" / "RuntimeFiles.json"
    if inv_path.is_file():
        inv = json.loads(inv_path.read_text(encoding="utf-8"))
        ver = str(inv.get("version") or "").strip()
        if ver:
            return ver
    portable_path = runtime / "Portable.json"
    if portable_path.is_file():
        portable = json.loads(portable_path.read_text(encoding="utf-8"))
        ver = str(portable.get("version") or "").strip()
        if ver:
            return ver
    raise RuntimeError(f"Cannot detect runtime version from {runtime} (missing RuntimeFiles.json / Portable.json)")


def strict_rmtree(path: Path, *, retries: int = 20, delay: float = 0.2) -> None:
    """Remove directory strictly without ignoring errors so handle leaks fail loudly."""
    if not path.exists():
        return
    last_error: OSError | None = None
    for attempt in range(retries):
        try:
            shutil.rmtree(path)
            return
        except OSError as exc:
            last_error = exc
            if attempt + 1 < retries:
                time.sleep(delay)
    msg = f"Failed to clean directory (possible leaked file handle): {path} ({last_error})"
    if sys.exc_info()[0] is not None:
        print(f"[matrix] cleanup warning (preserving primary failure): {msg}", flush=True)
        return
    raise RuntimeError(msg) from last_error


def reset_scratch_dir(base: Path) -> None:
    strict_rmtree(base)
    base.mkdir(parents=True)


def sha256_file(path: Path) -> str:
    with Path(path).open("rb") as stream:
        return hashlib.file_digest(stream, "sha256").hexdigest()


def wait_for(fn: Callable[[], Any], timeout: float = 20.0, interval: float = 0.15, description: str = "condition") -> Any:
    deadline = time.monotonic() + timeout
    last_error: Exception | None = None
    while time.monotonic() < deadline:
        try:
            result = fn()
            if result:
                return result
        except (OSError, ValueError, RuntimeError, TimeoutError, AssertionError) as error:
            last_error = error
        time.sleep(interval)
    detail = f" ({last_error})" if last_error else ""
    raise TimeoutError(f"timed out waiting for {description}{detail}")


def pid_alive(pid: int) -> bool:
    handle = kernel32.OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, False, int(pid))
    if not handle:
        return False
    try:
        code = wintypes.DWORD()
        if not kernel32.GetExitCodeProcess(handle, ctypes.byref(code)):
            return False
        return code.value == STILL_ACTIVE
    finally:
        kernel32.CloseHandle(handle)


def wait_pid_gone(pid: int, timeout: float = 8.0) -> bool:
    deadline = time.monotonic() + timeout
    while time.monotonic() < deadline:
        if not pid_alive(pid):
            return True
        time.sleep(0.1)
    return not pid_alive(pid)


def terminate_pid(pid: int) -> None:
    handle = kernel32.OpenProcess(PROCESS_TERMINATE | SYNCHRONIZE, False, int(pid))
    if not handle:
        return
    try:
        kernel32.TerminateProcess(handle, 1)
        kernel32.WaitForSingleObject(handle, 5000)
    finally:
        kernel32.CloseHandle(handle)


def open_no_delete_lock(path: Path) -> int:
    """Hold a read/write handle without FILE_SHARE_DELETE so replace fails."""
    handle = kernel32.CreateFileW(
        str(path),
        0x80000000 | 0x40000000,
        FILE_SHARE_READ | FILE_SHARE_WRITE,
        None,
        OPEN_EXISTING,
        FILE_ATTRIBUTE_NORMAL,
        None,
    )
    if handle in (None, 0, kernel32.INVALID_HANDLE_VALUE):
        raise ctypes.WinError(ctypes.get_last_error())
    return handle


def close_handle(handle: int | None) -> None:
    if handle:
        kernel32.CloseHandle(handle)


def pipe_request(
    pipe: str,
    command: str,
    value: Any = None,
    *,
    timeout: float = 8.0,
    connect_timeout: float = 5.0,
    allow_closed: bool = False,
) -> Any:
    deadline = time.monotonic() + connect_timeout
    stream = None
    while True:
        if kernel32.WaitNamedPipeW(pipe, 100):
            try:
                stream = Path(pipe).open("r+b", buffering=0)  # noqa: SIM115 - enters `with stream:` immediately below
                break
            except OSError:
                pass
        if time.monotonic() >= deadline:
            raise TimeoutError(f"Cannot connect to test pipe for {command}")
        time.sleep(0.02)
    with stream:
        packet = json.dumps({"version": 1, "command": command, "value": value}) + "\n"
        try:
            stream.write(packet.encode("utf-8"))
        except OSError:
            if allow_closed:
                return None
            raise
        response = bytearray()
        deadline = time.monotonic() + timeout
        while time.monotonic() < deadline:
            available = wintypes.DWORD()
            if not kernel32.PeekNamedPipe(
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
                    return json.loads(response)
            time.sleep(0.005)
        if allow_closed:
            return None
        raise TimeoutError(f"Pipe response timed out: {command}")


class UpdateFeed:
    def __init__(self, version: str, package_path: Path, sha_override: str | None = None):
        self.version = version
        self.package_path = Path(package_path)
        self.package_bytes = self.package_path.read_bytes()
        self.sha = sha_override if sha_override is not None else sha256_file(self.package_path)
        self.asset = f"LyricIsland-{version}-Portable.zip"
        feed = self

        class Handler(BaseHTTPRequestHandler):
            protocol_version = "HTTP/1.0"

            def log_message(self, *_: Any) -> None:
                pass

            def reply(self, data: bytes, content_type: str = "application/octet-stream") -> None:
                self.send_response(200)
                self.send_header("Content-Type", content_type)
                self.send_header("Content-Length", str(len(data)))
                self.end_headers()
                try:
                    self.wfile.write(data)
                except (ConnectionAbortedError, ConnectionResetError, BrokenPipeError):
                    pass

            def do_GET(self) -> None:
                if self.path == "/releases":
                    payload = [
                        {
                            "tag_name": "v" + feed.version,
                            "body": "update matrix fixture",
                            "assets": [
                                {"name": feed.asset, "browser_download_url": feed.base + "/package"},
                                {
                                    "name": f"LyricIsland-{feed.version}-SHA256.txt",
                                    "browser_download_url": feed.base + "/sha",
                                },
                            ],
                        }
                    ]
                    self.reply(json.dumps(payload).encode("utf-8"), "application/json")
                elif self.path == "/sha":
                    self.reply(f"{feed.sha}  {feed.asset}\n".encode("ascii"), "text/plain")
                elif self.path == "/package":
                    self.reply(feed.package_bytes)
                else:
                    self.send_error(404)

        self.http = ThreadingHTTPServer(("127.0.0.1", 0), Handler)
        self.base = f"http://127.0.0.1:{self.http.server_port}"
        self.endpoint = self.base + "/releases"
        self.thread = threading.Thread(target=self.http.serve_forever, daemon=True)
        self.thread.start()

    def close(self) -> None:
        self.http.shutdown()
        self.http.server_close()
        self.thread.join(timeout=5)


def clean_env() -> dict[str, str]:
    env = dict(os.environ)
    for key in (
        "DOTISLE_TEST_UPDATE_ENDPOINT",
        "DOTISLE_TEST_STORE",
        "DOTISLE_TEST_WIDGETS",
        "LYRICISLAND_TEST_PIPE",
        "LYRICISLAND_NATIVE_DATA",
        "DOTISLE_POC_MEDIA",
    ):
        env.pop(key, None)
    env["PATH"] = r"C:\Windows\System32;C:\Windows;" + env.get("PATH", "")
    return env


def write_consent(data: Path, runtime: Path) -> None:
    text = (ROOT / "Go/settings-center/consent/disclaimer.zh-CN.txt").read_text(encoding="utf-8")
    app_version = detect_runtime_version(runtime)
    (data / "consent.json").write_text(
        json.dumps(
            {
                "appVersion": app_version,
                "revision": "2026-11-17.1",
                "sha256": hashlib.sha256(text.encode()).hexdigest(),
                "accepted": True,
                "acceptedAtUnix": int(time.time()),
            }
        ),
        encoding="utf-8",
    )


def prepare_data(data: Path, runtime: Path, marker: str = "keep-me") -> None:
    data.mkdir(parents=True, exist_ok=True)
    write_consent(data, runtime)
    (data / "settings.json").write_text(
        json.dumps(
            {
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
                "UpdateGlowEnabled": True,
                "UpdateMatrixMarker": marker,
            }
        ),
        encoding="utf-8",
    )


class Session:
    def __init__(
        self,
        runtime: Path,
        data: Path,
        *,
        endpoint: str | None = None,
        pipe: str | None = None,
        env_extra: dict[str, str] | None = None,
    ):
        self.runtime = runtime.resolve()
        self.data = data.resolve()
        self.pipe = pipe or (r"\\.\pipe\LyricIsland.Settings.test.cpp.matrix." + uuid.uuid4().hex)
        self.env = clean_env()
        self.env.update(
            {
                "LYRICISLAND_TEST_PIPE": self.pipe.split("\\")[-1],
                "LYRICISLAND_NATIVE_DATA": str(self.data),
                "DOTISLE_TEST_STORE": "1",
                "DOTISLE_POC_MEDIA": "0",
            }
        )
        if endpoint:
            self.env["DOTISLE_TEST_UPDATE_ENDPOINT"] = endpoint
        if env_extra:
            self.env.update(env_extra)
        self.proc: subprocess.Popen[bytes] | None = None
        self.pid: int | None = None
        self.log_path = self.data / "process.log"
        self._log = None

    def launch(self, args: tuple[str, ...] = ("--demo",), timeout: float = 30.0) -> dict[str, Any]:
        self._log = self.log_path.open("ab")
        self.proc = subprocess.Popen(
            [str(self.runtime / "LyricIsland.exe"), *args],
            cwd=self.runtime,
            env=self.env,
            stdout=self._log,
            stderr=self._log,
            creationflags=subprocess.CREATE_NO_WINDOW,
        )
        self.pid = self.proc.pid

        def ready() -> dict[str, Any]:
            assert self.proc is not None
            if self.proc.poll() is not None:
                raise RuntimeError(f"process exited early with {self.proc.returncode}")
            return pipe_request(self.pipe, "state", timeout=4, connect_timeout=2)

        try:
            state = wait_for(ready, timeout=timeout, interval=0.2, description="test pipe startup")
        except (TimeoutError, RuntimeError, OSError) as exc:
            raise RuntimeError(f"app did not start; log: {self.log_tail()}") from exc
        assert state["processId"] == self.proc.pid, (state.get("processId"), self.proc.pid)
        return state

    def state(self, *, connect_timeout: float = 2.0, timeout: float = 5.0, not_pid: int | None = None) -> dict[str, Any]:
        state = pipe_request(self.pipe, "state", connect_timeout=connect_timeout, timeout=timeout)
        if not_pid is not None:
            assert state.get("processId") != not_pid, f"still connected to old process {not_pid}"
        return state

    def command(self, name: str, value: Any = None, **kwargs: Any) -> Any:
        return pipe_request(self.pipe, name, value, **kwargs)

    def wait_phase(self, phase: str, timeout: float = 60.0, version: str | None = None) -> dict[str, Any]:
        def check() -> dict[str, Any] | None:
            state = self.state(connect_timeout=1, timeout=4)
            update = state.get("softwareUpdate") or {}
            if update.get("phase") != phase:
                return None
            if version is not None and update.get("version") != version:
                return None
            return state

        return wait_for(check, timeout=timeout, interval=0.15, description=f"update phase {phase}")

    def wait_new_state(
        self,
        old_pid: int,
        predicate: Callable[[dict[str, Any]], bool],
        timeout: float = 45.0,
        description: str = "new process state",
    ) -> dict[str, Any]:
        def check() -> dict[str, Any] | None:
            state = self.state(connect_timeout=1.5, timeout=4, not_pid=old_pid)
            return state if predicate(state) else None

        return wait_for(check, timeout=timeout, interval=0.2, description=description)

    def log_tail(self, limit: int = 4000) -> str:
        try:
            return self.log_path.read_text(encoding="utf-8", errors="replace")[-limit:]
        except OSError:
            return ""

    def stop(self, pid: int | None = None) -> None:
        target_pid = pid or self.pid
        if target_pid and pid_alive(target_pid):
            try:
                pipe_request(self.pipe, "exit", timeout=2, connect_timeout=0.5, allow_closed=True)
            except (OSError, TimeoutError) as exc:
                print(f"[matrix] graceful exit pipe closed/timed out for pid {target_pid}: {exc}", flush=True)
            if not wait_pid_gone(target_pid, 5):
                terminate_pid(target_pid)
                wait_pid_gone(target_pid, 3)
        else:
            # Handle relaunched instance whose PID replaced self.pid before failure.
            try:
                live = pipe_request(self.pipe, "state", timeout=1.5, connect_timeout=0.3)
                live_pid = int(live.get("processId") or 0) if isinstance(live, dict) else 0
                if live_pid and pid_alive(live_pid):
                    try:
                        pipe_request(self.pipe, "exit", timeout=2, connect_timeout=0.5, allow_closed=True)
                    except (OSError, TimeoutError):
                        pass
                    if not wait_pid_gone(live_pid, 5):
                        terminate_pid(live_pid)
                        wait_pid_gone(live_pid, 3)
            except (OSError, TimeoutError, ValueError):
                pass
        if self.proc is not None and self.proc.poll() is None:
            self.proc.terminate()
            try:
                self.proc.wait(timeout=5)
            except subprocess.TimeoutExpired:
                self.proc.kill()
                self.proc.wait(timeout=5)
        if self._log is not None:
            self._log.close()
            self._log = None


def extract_official(ctx: MatrixContext, version: str, destination: Path) -> Path:
    if ctx.old_zips_dir is None:
        raise RuntimeError(f"Scenario requires --old-zips-dir containing v{version}/LyricIsland-{version}-Portable.zip")
    archive = ctx.old_zips_dir / f"v{version}" / f"LyricIsland-{version}-Portable.zip"
    if not archive.is_file():
        raise FileNotFoundError(f"Missing historical archive: {archive}")
    with zipfile.ZipFile(archive) as zf:
        zf.extractall(destination)
    extracted = destination / f"LyricIsland-{version}"
    assert (extracted / "LyricIsland.exe").is_file()
    return extracted


def write_inventory(runtime: Path, version: str) -> None:
    inv_rel = "Assets/RuntimeFiles.json"
    files = {}
    for path in sorted(runtime.rglob("*")):
        if not path.is_file():
            continue
        rel = path.relative_to(runtime).as_posix()
        first = rel.split("/")[0].lower()
        if rel == inv_rel or first in {"data", "logs", "cache"}:
            continue
        if rel.lower() in {"installed.json", "modulestate.json", "otainstall.json", "settings.json"}:
            continue
        files[rel] = sha256_file(path).lower()
    (runtime / inv_rel).write_text(
        json.dumps({"schemaVersion": 1, "product": "DotIsle", "version": version, "files": files}, ensure_ascii=False, indent=2)
        + "\n",
        encoding="utf-8",
    )


def build_synthetic_package(
    base_runtime: Path,
    destination: Path,
    version: str,
    mutate: Callable[[Path], None],
) -> tuple[Path, str]:
    with tempfile.TemporaryDirectory(prefix="dotisle-synthetic-") as tmp:
        payload = Path(tmp) / f"LyricIsland-{version}"
        shutil.copytree(base_runtime, payload)
        mutate(payload)
        (payload / "Portable.json").write_text(
            json.dumps({"portable": True, "version": version, "channel": "native-preview"}) + "\n",
            encoding="utf-8",
        )
        write_inventory(payload, version)
        destination.parent.mkdir(parents=True, exist_ok=True)
        with zipfile.ZipFile(destination, "w", zipfile.ZIP_DEFLATED, compresslevel=6) as zf:
            for path in sorted(payload.rglob("*")):
                if path.is_file():
                    zf.write(path, f"LyricIsland-{version}/" + path.relative_to(payload).as_posix())
    return destination, sha256_file(destination)


def ensure_package_zip(ctx: MatrixContext, fallback_dest: Path) -> Path:
    if ctx.package_zip is not None:
        if not ctx.package_zip.is_file():
            raise FileNotFoundError(f"Provided --package-zip does not exist: {ctx.package_zip}")
        return ctx.package_zip
    pkg, _ = build_synthetic_package(ctx.runtime, fallback_dest, ctx.version, lambda _payload: None)
    return pkg


def tree_hashes(runtime: Path, exclude_top: tuple[str, ...] = ("Logs", "Data", "Cache")) -> dict[str, str]:
    result = {}
    excluded = {x.lower() for x in exclude_top}
    for path in sorted(runtime.rglob("*")):
        if not path.is_file():
            continue
        rel = path.relative_to(runtime)
        if rel.parts and rel.parts[0].lower() in excluded:
            continue
        result[rel.as_posix()] = sha256_file(path).lower()
    return result


def copy_updater(runtime: Path, destination: Path) -> Path:
    destination.parent.mkdir(parents=True, exist_ok=True)
    shutil.copy2(runtime / "DotIsle.Updater.exe", destination)
    return destination


def run_updater(
    updater: Path,
    target: Path,
    package: Path,
    version: str,
    sha: str,
    env: dict[str, str],
    timeout: float = 90.0,
) -> int:
    cmd = [
        str(updater),
        "--apply",
        "--pid",
        "0",
        "--target",
        str(target),
        "--package",
        str(package),
        "--version",
        version,
        "--sha256",
        sha,
    ]
    proc = subprocess.Popen(cmd, cwd=updater.parent, env=env, stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
    try:
        return proc.wait(timeout=timeout)
    except subprocess.TimeoutExpired:
        proc.kill()
        proc.wait(timeout=5)
        raise


def updater_logs(target: Path, version: str) -> list[Path]:
    folder = target / "Logs" / "Update"
    if not folder.is_dir():
        return []
    return sorted(folder.glob(f"updater-{version}-*.log"))


def log_text(target: Path, version: str) -> str:
    return "\n".join(p.read_text(encoding="utf-8", errors="replace") for p in updater_logs(target, version))


def wait_updater_done(target: Path, version: str, timeout: float = 60.0) -> str:
    markers = (
        "更新完成 v",
        "新版启动失败",
        "文件替换失败",
        "解压更新包失败",
        "更新包内容校验失败",
        "更新包 SHA-256 校验失败",
    )

    def done() -> str | None:
        text = log_text(target, version)
        return text if any(marker in text for marker in markers) else None

    return wait_for(done, timeout=timeout, interval=0.2, description=f"updater {version} completion log")


def assert_version(runtime: Path, expected: str) -> None:
    inventory = json.loads((runtime / "Assets/RuntimeFiles.json").read_text(encoding="utf-8"))
    assert inventory["version"] == expected, inventory["version"]
    assert (runtime / "Portable.json").is_file()
    portable = json.loads((runtime / "Portable.json").read_text(encoding="utf-8"))
    assert portable["version"] == expected, portable


def assert_binaries_match_release(ctx: MatrixContext, runtime: Path) -> None:
    for name in REQUIRED_BINS:
        assert sha256_file(runtime / name) == sha256_file(ctx.runtime / name), f"binary differs: {name}"


def scenario_updater_apply(ctx: MatrixContext, scratch: Path) -> dict[str, Any]:
    """Self-contained real DotIsle.Updater.exe --apply test against a synthetic next version."""
    next_ver = bump_patch_version(ctx.version, 1)
    name = f"updater_apply_{ctx.version}_to_{next_ver}"
    base = scratch / name
    reset_scratch_dir(base)
    runtime = base / "app"
    shutil.copytree(ctx.runtime, runtime)
    data = base / "data"
    prepare_data(data, runtime)
    session = Session(runtime, data)
    marker_name = f"Synthetic-{next_ver}.txt"
    removed_rel = "sdk/python/README.md"
    synthetic_zip = base / f"LyricIsland-{next_ver}-Portable.zip"

    def mutate(payload: Path) -> None:
        if (payload / removed_rel).is_file():
            (payload / removed_rel).unlink()
        (payload / "docs").mkdir(parents=True, exist_ok=True)
        (payload / "docs" / marker_name).write_text(f"synthetic {next_ver} apply marker\n", encoding="utf-8")
        with (payload / "README.md").open("ab") as stream:
            stream.write(f"\nDOTISLE-SYNTHETIC-{next_ver}\n".encode("ascii"))

    _, pkg_sha = build_synthetic_package(ctx.runtime, synthetic_zip, next_ver, mutate)
    checks: list[str] = []
    evidence: dict[str, Any] = {}
    try:
        state = session.launch()
        assert state["version"] == ctx.version, state.get("version")
        assert session.command("todoSave", {"title": f"matrix-apply-{ctx.version}"})["success"]
        checks.append(f"{ctx.version} starts on isolated pipe and persists todo marker")
        old_pid = session.pid
        session.stop()
        assert old_pid is not None and wait_pid_gone(old_pid, 5)

        cache = base / "cache"
        updater = copy_updater(runtime, cache / "DotIsle.Updater.run.exe")
        package = cache / f"DotIsle-{next_ver}-update.zip"
        shutil.copy2(synthetic_zip, package)
        env = clean_env()
        env.update(
            {
                "LYRICISLAND_TEST_PIPE": session.pipe.split("\\")[-1],
                "LYRICISLAND_NATIVE_DATA": str(data),
                "DOTISLE_TEST_STORE": "1",
                "DOTISLE_POC_MEDIA": "0",
            }
        )
        code = run_updater(updater, runtime, package, next_ver, pkg_sha, env, timeout=90)
        evidence["updaterExit"] = code
        assert code == 0, code
        checks.append(f"real DotIsle.Updater.exe applied synthetic {next_ver} package")

        state = wait_for(
            lambda: session.state(connect_timeout=2, timeout=4),
            timeout=45,
            description=f"relaunched app after updater apply {next_ver}",
        )
        session.pid = state["processId"]
        evidence["newPid"] = session.pid
        checks.append("relaunched LyricIsland.exe answers on the same test pipe")

        assert_version(runtime, next_ver)
        assert (runtime / "docs" / marker_name).is_file()
        assert not (runtime / removed_rel).exists(), "obsolete file was not cleaned"
        assert (runtime / "README.md").read_bytes().endswith(f"\nDOTISLE-SYNTHETIC-{next_ver}\n".encode("ascii"))
        checks.append("new files installed, modified file updated, obsolete file cleaned")

        log = log_text(runtime, next_ver)
        evidence["log"] = log[-2500:]
        assert "更新包 SHA-256 校验通过" in log, log
        assert "更新包内容校验通过" in log, log
        assert f"更新完成 v{next_ver}" in log, log
        checks.append("updater diagnostic log verified")
        assert not (cache / f"backup-{next_ver}").exists()
        assert not (cache / f"stage-{next_ver}").exists()
        checks.append("stage and backup directories cleaned after apply")

        todos = [t.get("title") for t in state.get("todos", [])]
        assert f"matrix-apply-{ctx.version}" in todos, todos
        settings = json.loads((data / "settings.json").read_text(encoding="utf-8"))
        assert settings.get("UpdateMatrixMarker") == "keep-me"
        checks.append("user data preserved across updater apply")
        return {"ok": True, "checks": checks, "evidence": evidence}
    finally:
        session.stop()
        strict_rmtree(base)


def scenario_561_in_app_upgrade(ctx: MatrixContext, scratch: Path) -> dict[str, Any]:
    name = f"5.6.1_in_app_upgrade_to_{ctx.version}"
    base = scratch / name
    reset_scratch_dir(base)
    runtime = extract_official(ctx, "5.6.1", base / "official")
    data = base / "data"
    prepare_data(data, runtime)
    release_zip = ensure_package_zip(ctx, base / f"LyricIsland-{ctx.version}-Portable.zip")
    feed = UpdateFeed(ctx.version, release_zip)
    session = Session(runtime, data, endpoint=feed.endpoint)
    checks: list[str] = []
    evidence: dict[str, Any] = {}
    center_proc = None
    center_log = None
    try:
        state = session.launch()
        assert state["version"] == state["bundleVersion"] == "5.6.1", state.get("version")
        checks.append("5.6.1 starts with test pipe")
        assert session.command("todoSave", {"title": "matrix-561"})["success"]
        checks.append("todo marker saved in isolated data")

        center_env = clean_env()
        center_env["LYRICISLAND_TEST_PIPE"] = session.pipe.split("\\")[-1]
        center_env["LYRICISLAND_NATIVE_DATA"] = str(data)
        center_env["DOTISLE_POC_MEDIA"] = "0"
        center_log = (base / "center.log").open("wb")
        center_proc = subprocess.Popen(
            [str(runtime / "LyricIsland.Center.exe"), "--data-dir", str(data)],
            cwd=runtime,
            env=center_env,
            stdout=center_log,
            stderr=center_log,
            creationflags=subprocess.CREATE_NO_WINDOW,
        )
        time.sleep(1.2)
        assert center_proc.poll() is None, "old Center exited before update"
        checks.append("5.6.1 control center running beside app")

        session.command("updateCheck")
        state = session.wait_phase("available", timeout=30, version=ctx.version)
        evidence["availableSource"] = state["softwareUpdate"].get("source")
        checks.append(f"5.6.1 sees v{ctx.version} from local feed")

        session.command("updateDownload")
        state = session.wait_phase("ready", timeout=90, version=ctx.version)
        staged = data / "Cache" / "Updates" / f"DotIsle-{ctx.version}-update.zip"
        assert staged.is_file(), staged
        assert sha256_file(staged) == sha256_file(release_zip)
        checks.append(f"5.6.1 downloads and verifies {ctx.version} package")

        old_pid = session.pid
        assert old_pid is not None
        reply = session.command("updateInstall", timeout=15, allow_closed=True)
        evidence["installReply"] = reply
        assert session.proc is not None and (session.proc.wait(timeout=30) == 0 or not pid_alive(old_pid))
        checks.append("5.6.1 exits after handing off to its updater")

        state = session.wait_new_state(
            old_pid,
            lambda s: s.get("version") == ctx.version and s.get("bundleVersion") == ctx.version,
            timeout=75,
            description=f"{ctx.version} after 5.6.1 update",
        )
        session.pid = state["processId"]
        evidence["newPid"] = session.pid
        checks.append(f"{ctx.version} launched and answers on the same test pipe")
        assert_binaries_match_release(ctx, runtime)
        assert_version(runtime, ctx.version)
        checks.append(f"runtime binaries and inventory match {ctx.version}")
        assert (runtime / "sdk" / "python" / "dotisle" / "__init__.py").is_file()
        checks.append("sdk files installed")

        todos = [t.get("title") for t in state.get("todos", [])]
        assert "matrix-561" in todos, todos
        settings = json.loads((data / "settings.json").read_text(encoding="utf-8"))
        assert settings.get("UpdateGlowEnabled") is True
        assert settings.get("UpdateMatrixMarker") == "keep-me"
        checks.append("todo and settings data preserved")
        assert wait_pid_gone(center_proc.pid, 8), "old Center still running after update"
        checks.append("old Center exited and did not block replacement")
        return {"ok": True, "checks": checks, "evidence": evidence}
    finally:
        feed.close()
        if center_proc is not None and center_proc.poll() is None:
            center_proc.terminate()
            try:
                center_proc.wait(timeout=5)
            except subprocess.TimeoutExpired:
                center_proc.kill()
                center_proc.wait(timeout=5)
        if center_log is not None:
            center_log.close()
        session.stop()
        strict_rmtree(base)


def scenario_560_old_updater_upgrade(ctx: MatrixContext, scratch: Path) -> dict[str, Any]:
    name = f"5.6.0_old_updater_upgrade_to_{ctx.version}"
    base = scratch / name
    reset_scratch_dir(base)
    runtime = extract_official(ctx, "5.6.0", base / "official")
    data = base / "data"
    prepare_data(data, runtime)
    release_zip = ensure_package_zip(ctx, base / f"LyricIsland-{ctx.version}-Portable.zip")
    session = Session(runtime, data)
    checks: list[str] = []
    evidence: dict[str, Any] = {}
    try:
        state = session.launch()
        assert state["version"] == state["bundleVersion"] == "5.6.0"
        assert session.command("todoSave", {"title": "matrix-560"})["success"]
        checks.append("5.6.0 starts and stores marker data")
        old_pid = session.pid
        session.stop()
        assert old_pid is not None and wait_pid_gone(old_pid, 5)

        cache = base / "cache"
        updater = copy_updater(runtime, cache / "DotIsle.Updater.run.exe")
        package = cache / f"DotIsle-{ctx.version}-update.zip"
        shutil.copy2(release_zip, package)
        env = clean_env()
        env.update(
            {
                "LYRICISLAND_TEST_PIPE": session.pipe.split("\\")[-1],
                "LYRICISLAND_NATIVE_DATA": str(data),
                "DOTISLE_TEST_STORE": "1",
                "DOTISLE_POC_MEDIA": "0",
            }
        )
        code = run_updater(updater, runtime, package, ctx.version, sha256_file(package), env, timeout=90)
        evidence["updaterExit"] = code
        assert code == 0, code
        checks.append(f"5.6.0 DotIsle.Updater.exe applied {ctx.version} package")

        state = wait_for(
            lambda: session.state(connect_timeout=2, timeout=4),
            timeout=45,
            description=f"{ctx.version} launched by 5.6.0 updater",
        )
        assert state["version"] == state["bundleVersion"] == ctx.version, state.get("version")
        session.pid = state["processId"]
        evidence["newPid"] = session.pid
        checks.append(f"{ctx.version} launched after 5.6.0 updater apply")
        assert_binaries_match_release(ctx, runtime)
        assert_version(runtime, ctx.version)
        checks.append(f"runtime binaries and inventory match {ctx.version}")
        todos = [t.get("title") for t in state.get("todos", [])]
        assert "matrix-560" in todos, todos
        settings = json.loads((data / "settings.json").read_text(encoding="utf-8"))
        assert settings.get("UpdateGlowEnabled") is True
        checks.append("5.6.0 user data preserved")
        return {"ok": True, "checks": checks, "evidence": evidence}
    finally:
        session.stop()
        strict_rmtree(base)


def scenario_downgrade_check_refused(ctx: MatrixContext, scratch: Path) -> dict[str, Any]:
    if ctx.old_zips_dir is None:
        raise RuntimeError("downgrade_check requires --old-zips-dir containing v5.6.1 archive")
    name = f"{ctx.version}_in_app_downgrade_refused"
    base = scratch / name
    reset_scratch_dir(base)
    runtime = base / "app"
    shutil.copytree(ctx.runtime, runtime)
    data = base / "data"
    prepare_data(data, runtime)
    old_zip = ctx.old_zips_dir / "v5.6.1" / "LyricIsland-5.6.1-Portable.zip"
    if not old_zip.is_file():
        raise FileNotFoundError(f"Missing historical archive: {old_zip}")
    feed = UpdateFeed("5.6.1", old_zip)
    session = Session(runtime, data, endpoint=feed.endpoint)
    checks: list[str] = []
    evidence: dict[str, Any] = {}
    before = tree_hashes(runtime)
    try:
        state = session.launch()
        assert state["version"] == ctx.version
        session.command("updateCheck")
        state = session.wait_phase("upToDate", timeout=30)
        update = state["softwareUpdate"]
        evidence["update"] = {
            "phase": update.get("phase"),
            "version": update.get("version"),
            "message": update.get("message"),
        }
        assert update.get("version") == ctx.version, update
        checks.append("older feed is reported as upToDate, not offered as an update")

        reply = session.command("updateInstall", allow_closed=True)
        evidence["installReply"] = reply
        assert isinstance(reply, dict), reply
        assert "尚无已就绪" in (reply.get("message") or ""), reply
        assert reply["softwareUpdate"]["phase"] == "upToDate", reply
        assert not (data / "Cache" / "Updates" / "DotIsle-5.6.1-update.zip").exists()
        checks.append("updateInstall without a staged newer package is rejected")
        assert tree_hashes(runtime) == before
        checks.append("target files untouched")
        return {"ok": True, "checks": checks, "evidence": evidence}
    finally:
        feed.close()
        session.stop()
        strict_rmtree(base)


def scenario_562_in_app_upgrade_synthetic(ctx: MatrixContext, scratch: Path) -> dict[str, Any]:
    next_ver = bump_patch_version(ctx.version, 1)
    name = f"{ctx.version}_in_app_upgrade_synthetic_{next_ver}_center_lock_isolation"
    base = scratch / name
    reset_scratch_dir(base)
    runtime = base / "app"
    shutil.copytree(ctx.runtime, runtime)
    data = base / "data"
    prepare_data(data, runtime)
    other_runtime = base / "other-copy"
    shutil.copytree(ctx.runtime, other_runtime)
    other_data = base / "other-data"
    prepare_data(other_data, other_runtime, marker="other")

    marker_name = f"Synthetic-{next_ver}.txt"
    synthetic_zip = base / f"LyricIsland-{next_ver}-Portable.zip"
    removed_rel = "sdk/python/README.md"

    def mutate(payload: Path) -> None:
        if (payload / removed_rel).is_file():
            (payload / removed_rel).unlink()
        (payload / "docs").mkdir(parents=True, exist_ok=True)
        (payload / "docs" / marker_name).write_text(f"synthetic {next_ver} marker\n", encoding="utf-8")
        with (payload / "LyricIsland.Center.exe").open("ab") as stream:
            stream.write(f"DOTISLE-SYNTHETIC-{next_ver}\n".encode("ascii"))

    build_synthetic_package(ctx.runtime, synthetic_zip, next_ver, mutate)
    feed = UpdateFeed(next_ver, synthetic_zip)
    session = Session(runtime, data, endpoint=feed.endpoint)
    other = Session(other_runtime, other_data)
    checks: list[str] = []
    evidence: dict[str, Any] = {}
    center_proc = None
    center_log = None
    try:
        state = session.launch()
        assert state["version"] == ctx.version
        assert session.command("todoSave", {"title": f"matrix-{ctx.version}"})["success"]
        other_state = other.launch()
        other_pid = other_state["processId"]
        assert other_pid != session.pid
        checks.append("second portable copy runs in its own directory")

        center_env = clean_env()
        center_env["LYRICISLAND_TEST_PIPE"] = other.pipe.split("\\")[-1]
        center_env["LYRICISLAND_NATIVE_DATA"] = str(other_data)
        center_env["DOTISLE_POC_MEDIA"] = "0"
        center_log = (base / "center.log").open("wb")
        center_proc = subprocess.Popen(
            [str(runtime / "LyricIsland.Center.exe"), "--data-dir", str(other_data)],
            cwd=runtime,
            env=center_env,
            stdout=center_log,
            stderr=center_log,
            creationflags=subprocess.CREATE_NO_WINDOW,
        )
        wait_for(lambda: center_proc.poll() is None, timeout=8, interval=0.2, description="Center startup")
        time.sleep(1.0)
        assert center_proc.poll() is None, (
            f"Center exited before update rc={center_proc.poll()} "
            f"log={(base / 'center.log').read_text(encoding='utf-8', errors='replace')[:500]}"
        )
        checks.append("stale Center process is running from target directory")

        session.command("updateCheck")
        session.wait_phase("available", timeout=30, version=next_ver)
        session.command("updateDownload")
        session.wait_phase("ready", timeout=90, version=next_ver)
        checks.append(f"{ctx.version} discovers, downloads and verifies synthetic {next_ver}")

        old_pid = session.pid
        assert old_pid is not None
        session.command("updateInstall", timeout=15, allow_closed=True)
        assert not pid_alive(old_pid) or wait_pid_gone(old_pid, 10)
        wait_updater_done(runtime, next_ver, timeout=75)
        state = session.wait_new_state(old_pid, lambda _s: True, timeout=30, description=f"new process after {next_ver} install")
        session.pid = state["processId"]
        evidence["newPid"] = session.pid
        checks.append("transactional updater launched the new app")

        assert wait_pid_gone(center_proc.pid, 10), "stale Center was not stopped"
        assert center_proc.poll() is not None
        checks.append("updater stopped the stale same-directory Center")
        assert other.proc is not None and other.proc.poll() is None and pid_alive(other_pid), "other portable copy was killed"
        assert other.state()["processId"] == other_pid
        checks.append("other portable copy survived untouched")

        assert_version(runtime, next_ver)
        assert (runtime / "docs" / marker_name).is_file()
        assert not (runtime / removed_rel).exists(), "obsolete file was not cleaned"
        assert (runtime / "LyricIsland.Center.exe").read_bytes().endswith(f"DOTISLE-SYNTHETIC-{next_ver}\n".encode("ascii"))
        checks.append("new files installed, obsolete unmodified file cleaned")
        log = log_text(runtime, next_ver)
        evidence["log"] = log[-2500:]
        assert "更新包 SHA-256 校验通过" in log
        assert "更新包内容校验通过" in log
        assert "发现同目录运行中的点屿进程" in log
        assert "已清理旧版本文件：sdk\\python\\README.md" in log
        assert f"更新完成 v{next_ver}" in log
        checks.append("diagnostic update log records verification, lock stop, cleanup and success")
        assert not (data / "Cache" / "Updates" / f"backup-{next_ver}").exists()
        assert not (data / "Cache" / "Updates" / f"stage-{next_ver}").exists()
        checks.append("backup and stage directories removed after success")

        todos = [t.get("title") for t in state.get("todos", [])]
        assert f"matrix-{ctx.version}" in todos, todos
        settings = json.loads((data / "settings.json").read_text(encoding="utf-8"))
        assert settings.get("UpdateGlowEnabled") is True
        checks.append("user data preserved across transactional update")
        return {"ok": True, "checks": checks, "evidence": evidence}
    finally:
        feed.close()
        if center_proc is not None and center_proc.poll() is None:
            center_proc.terminate()
            try:
                center_proc.wait(timeout=5)
            except subprocess.TimeoutExpired:
                center_proc.kill()
                center_proc.wait(timeout=5)
        if center_log is not None:
            center_log.close()
        other.stop()
        session.stop()
        strict_rmtree(base)


def scenario_forced_downgrade(ctx: MatrixContext, scratch: Path) -> dict[str, Any]:
    if ctx.old_zips_dir is None or ctx.old_dir is None:
        raise RuntimeError("forced_downgrade requires --old-zips-dir and --old-dir")
    name = f"{ctx.version}_forced_downgrade_to_5.6.1"
    base = scratch / name
    reset_scratch_dir(base)
    runtime = base / "app"
    shutil.copytree(ctx.runtime, runtime)
    data = base / "data"
    prepare_data(data, runtime)
    old_zip = ctx.old_zips_dir / "v5.6.1" / "LyricIsland-5.6.1-Portable.zip"
    if not old_zip.is_file():
        raise FileNotFoundError(f"Missing historical archive: {old_zip}")
    session = Session(runtime, data)
    checks: list[str] = []
    evidence: dict[str, Any] = {}
    try:
        state = session.launch()
        assert state["version"] == ctx.version
        assert session.command("todoSave", {"title": "matrix-downgrade"})["success"]
        old_pid = session.pid
        session.stop()
        assert old_pid is not None and wait_pid_gone(old_pid, 5)

        cache = base / "cache"
        updater = copy_updater(runtime, cache / "DotIsle.Updater.run.exe")
        package = cache / "DotIsle-5.6.1-update.zip"
        shutil.copy2(old_zip, package)
        env = clean_env()
        env.update(
            {
                "LYRICISLAND_TEST_PIPE": session.pipe.split("\\")[-1],
                "LYRICISLAND_NATIVE_DATA": str(data),
                "DOTISLE_TEST_STORE": "1",
                "DOTISLE_POC_MEDIA": "0",
            }
        )
        code = run_updater(updater, runtime, package, "5.6.1", sha256_file(package), env, timeout=90)
        evidence["updaterExit"] = code
        assert code == 0, code
        checks.append(f"{ctx.version} updater accepted the official 5.6.1 package for downgrade")

        state = wait_for(
            lambda: session.state(connect_timeout=2, timeout=4),
            timeout=45,
            description="5.6.1 relaunched after downgrade",
        )
        assert state["version"] == state["bundleVersion"] == "5.6.1", state.get("version")
        session.pid = state["processId"]
        evidence["newPid"] = session.pid
        assert_version(runtime, "5.6.1")
        for binary in REQUIRED_BINS:
            assert sha256_file(runtime / binary) == sha256_file(ctx.old_dir / "5.6.1" / "LyricIsland-5.6.1" / binary)
        checks.append("downgraded binaries and inventory match official 5.6.1")
        assert not (runtime / "sdk").exists(), "sdk files should be cleaned on downgrade"
        checks.append("sdk files cleaned after downgrade")
        log = log_text(runtime, "5.6.1")
        evidence["log"] = log[-2500:]
        assert "更新完成 v5.6.1" in log
        assert "已清理旧版本文件：sdk\\python\\README.md" in log
        checks.append("downgrade logged completion and obsolete-file cleanup")
        todos = [t.get("title") for t in state.get("todos", [])]
        assert "matrix-downgrade" in todos, todos
        settings = json.loads((data / "settings.json").read_text(encoding="utf-8"))
        assert settings.get("UpdateGlowEnabled") is True
        checks.append("user data preserved across downgrade")
        return {"ok": True, "checks": checks, "evidence": evidence}
    finally:
        session.stop()
        strict_rmtree(base)


def scenario_download_bad_sha(ctx: MatrixContext, scratch: Path) -> dict[str, Any]:
    target_ver = bump_patch_version(ctx.version, 3)
    name = f"{ctx.version}_download_sha_mismatch"
    base = scratch / name
    reset_scratch_dir(base)
    runtime = base / "app"
    shutil.copytree(ctx.runtime, runtime)
    data = base / "data"
    prepare_data(data, runtime)
    release_zip = ensure_package_zip(ctx, base / f"LyricIsland-{ctx.version}-Portable.zip")
    feed = UpdateFeed(target_ver, release_zip, sha_override="0" * 64)
    session = Session(runtime, data, endpoint=feed.endpoint)
    checks: list[str] = []
    evidence: dict[str, Any] = {}
    before = tree_hashes(runtime)
    try:
        session.launch()
        session.command("updateCheck")
        session.wait_phase("available", timeout=30, version=target_ver)
        session.command("updateDownload")
        state = session.wait_phase("failed", timeout=90)
        evidence["message"] = state["softwareUpdate"].get("message")
        assert "SHA-256" in state["softwareUpdate"].get("message", ""), state["softwareUpdate"]
        checks.append("download with mismatched SHA-256 fails cleanly")
        assert tree_hashes(runtime) == before
        staged = data / "Cache" / "Updates" / f"DotIsle-{target_ver}-update.zip"
        assert not staged.exists(), "bad download should be removed"
        checks.append("target untouched and bad download removed")
        return {"ok": True, "checks": checks, "evidence": evidence}
    finally:
        feed.close()
        session.stop()
        strict_rmtree(base)


def scenario_updater_bad_sha(ctx: MatrixContext, scratch: Path) -> dict[str, Any]:
    name = "updater_rejects_bad_sha_before_changes"
    base = scratch / name
    reset_scratch_dir(base)
    runtime = base / "app"
    shutil.copytree(ctx.runtime, runtime)
    cache = base / "cache"
    updater = copy_updater(runtime, cache / "DotIsle.Updater.run.exe")
    release_zip = ensure_package_zip(ctx, base / f"LyricIsland-{ctx.version}-Portable.zip")
    package = cache / f"DotIsle-{ctx.version}-update.zip"
    shutil.copy2(release_zip, package)
    before = tree_hashes(runtime)
    try:
        code = run_updater(updater, runtime, package, ctx.version, "0" * 64, clean_env(), timeout=45)
        assert code == 0, code
        log = log_text(runtime, ctx.version)
        assert "更新包 SHA-256 校验失败" in log, log
        assert tree_hashes(runtime) == before
        assert not (cache / f"backup-{ctx.version}").exists()
        assert not (cache / f"stage-{ctx.version}").exists()
        return {
            "ok": True,
            "checks": [
                "updater rejects SHA-256 mismatch without touching target",
                "diagnostic log records the rejection; no stage/backup left",
            ],
            "evidence": {"log": log[-1500:]},
        }
    finally:
        strict_rmtree(base)


def scenario_updater_invalid_inventory(ctx: MatrixContext, scratch: Path) -> dict[str, Any]:
    name = "updater_rejects_invalid_package_inventory"
    base = scratch / name
    reset_scratch_dir(base)
    runtime = base / "app"
    shutil.copytree(ctx.runtime, runtime)
    cache = base / "cache"
    updater = copy_updater(runtime, cache / "DotIsle.Updater.run.exe")

    def mutate(payload: Path) -> None:
        (payload / "README.md").write_text("tampered after inventory\n", encoding="utf-8")
        inv_path = payload / "Assets" / "RuntimeFiles.json"
        inv = json.loads(inv_path.read_text(encoding="utf-8"))
        inv["files"]["README.md"] = "1" * 64
        inv_path.write_text(json.dumps(inv, ensure_ascii=False, indent=2) + "\n", encoding="utf-8")

    try:
        with tempfile.TemporaryDirectory(prefix="dotisle-bad-inv-") as tmp:
            payload = Path(tmp) / f"LyricIsland-{ctx.version}"
            shutil.copytree(ctx.runtime, payload)
            mutate(payload)
            bad_zip = cache / f"DotIsle-{ctx.version}-bad.zip"
            with zipfile.ZipFile(bad_zip, "w", zipfile.ZIP_DEFLATED, compresslevel=6) as zf:
                for path in sorted(payload.rglob("*")):
                    if path.is_file():
                        zf.write(path, f"LyricIsland-{ctx.version}/" + path.relative_to(payload).as_posix())
        before = tree_hashes(runtime)
        code = run_updater(updater, runtime, bad_zip, ctx.version, sha256_file(bad_zip), clean_env(), timeout=45)
        assert code == 0, code
        log = log_text(runtime, ctx.version)
        assert "更新文件摘要不符" in log, log
        assert tree_hashes(runtime) == before
        assert not (cache / f"stage-{ctx.version}").exists()
        assert not (cache / f"backup-{ctx.version}").exists()
        return {
            "ok": True,
            "checks": [
                "updater validates RuntimeFiles.json before replacing any file",
                "tampered package rejected, target untouched, stage removed",
            ],
            "evidence": {"log": log[-1500:]},
        }
    finally:
        strict_rmtree(base)


def scenario_launch_failure_rollback(ctx: MatrixContext, scratch: Path) -> dict[str, Any]:
    next_ver = bump_patch_version(ctx.version, 1)
    name = f"{ctx.version}_update_launch_failure_rolls_back"
    base = scratch / name
    reset_scratch_dir(base)
    runtime = base / "app"
    shutil.copytree(ctx.runtime, runtime)
    data = base / "data"
    prepare_data(data, runtime)
    bad_exe = Path(os.environ.get("SystemRoot", r"C:\Windows")) / "System32" / "where.exe"
    assert bad_exe.is_file(), bad_exe
    marker_name = f"Synthetic-{next_ver}.txt"
    synthetic_zip = base / f"LyricIsland-{next_ver}-Portable.zip"

    def mutate(payload: Path) -> None:
        shutil.copy2(bad_exe, payload / "LyricIsland.exe")
        (payload / "docs").mkdir(parents=True, exist_ok=True)
        (payload / "docs" / marker_name).write_text("bad launch marker\n", encoding="utf-8")

    build_synthetic_package(ctx.runtime, synthetic_zip, next_ver, mutate)
    feed = UpdateFeed(next_ver, synthetic_zip)
    session = Session(runtime, data, endpoint=feed.endpoint)
    checks: list[str] = []
    evidence: dict[str, Any] = {}
    before = tree_hashes(runtime)
    try:
        state = session.launch()
        assert state["version"] == ctx.version
        assert session.command("todoSave", {"title": f"matrix-rollback-{ctx.version}"})["success"]
        session.command("updateCheck")
        session.wait_phase("available", timeout=30, version=next_ver)
        session.command("updateDownload")
        session.wait_phase("ready", timeout=90, version=next_ver)
        old_pid = session.pid
        assert old_pid is not None
        session.command("updateInstall", timeout=15, allow_closed=True)
        assert wait_pid_gone(old_pid, 15)
        wait_updater_done(runtime, next_ver, timeout=75)
        state = session.wait_new_state(
            old_pid,
            lambda s: s.get("version") == ctx.version,
            timeout=30,
            description=f"rolled-back {ctx.version} relaunch",
        )
        session.pid = state["processId"]
        evidence["newPid"] = session.pid
        checks.append("failed new-version launch triggered rollback and old app relaunch")

        assert not (runtime / "docs" / marker_name).exists(), "new marker file survived rollback"
        after = tree_hashes(runtime)
        assert after == before, f"tree differs after rollback: {set(after.items()) ^ set(before.items())}"
        checks.append("target tree restored byte-for-byte after failed launch")
        assert (runtime / "LyricIsland.exe").read_bytes() == (ctx.runtime / "LyricIsland.exe").read_bytes()
        log = log_text(runtime, next_ver)
        evidence["log"] = log[-3000:]
        assert "新版启动失败" in log and "已回滚文件" in log
        checks.append("diagnostic log records launch failure and rollback")
        assert (data / "Cache" / "Updates" / f"backup-{next_ver}" / "LyricIsland.exe").is_file()
        assert not (data / "Cache" / "Updates" / f"stage-{next_ver}").exists()
        checks.append("backup kept for diagnosis, stage removed")
        todos = [t.get("title") for t in state.get("todos", [])]
        assert f"matrix-rollback-{ctx.version}" in todos, todos
        checks.append("user data intact after rollback")
        return {"ok": True, "checks": checks, "evidence": evidence}
    finally:
        feed.close()
        session.stop()
        strict_rmtree(base)


def scenario_install_failure_rollback(ctx: MatrixContext, scratch: Path) -> dict[str, Any]:
    next_ver = bump_patch_version(ctx.version, 2)
    name = "updater_install_failure_rolls_back_partial_changes"
    base = scratch / name
    reset_scratch_dir(base)
    runtime = base / "app"
    shutil.copytree(ctx.runtime, runtime)
    cache = base / "cache"
    updater = copy_updater(runtime, cache / "DotIsle.Updater.run.exe")
    synthetic_zip = base / f"LyricIsland-{next_ver}-Portable.zip"

    def mutate(payload: Path) -> None:
        for rel in ["LICENSE", "README.md", "LyricIsland.Center.exe", "sdk/python/README.md"]:
            with (payload / rel).open("ab") as stream:
                stream.write(f"DOTISLE-SYNTHETIC-{next_ver}\n".encode("ascii"))
        (payload / "docs").mkdir(parents=True, exist_ok=True)
        (payload / "docs" / f"Synthetic-{next_ver}.txt").write_text("synthetic\n", encoding="utf-8")

    build_synthetic_package(ctx.runtime, synthetic_zip, next_ver, mutate)
    before = tree_hashes(runtime)
    locked_path = runtime / "sdk" / "python" / "README.md"
    lock = open_no_delete_lock(locked_path)
    try:
        try:
            code = run_updater(updater, runtime, synthetic_zip, next_ver, sha256_file(synthetic_zip), clean_env(), timeout=90)
        finally:
            close_handle(lock)
        assert code == 0, code
        log = log_text(runtime, next_ver)
        assert "无法替换文件" in log, log
        assert "已回滚文件" in log, log
        assert not (runtime / "docs" / f"Synthetic-{next_ver}.txt").exists()
        after = tree_hashes(runtime)
        assert after == before, f"partial changes were not rolled back: {set(after.items()) ^ set(before.items())}"
        assert not (cache / f"stage-{next_ver}").exists()
        return {
            "ok": True,
            "checks": [
                "locked target file causes clean install failure",
                "all earlier replaced/added files rolled back byte-for-byte",
                "diagnostic log records failure and rollback",
            ],
            "evidence": {"log": log[-2500:]},
        }
    finally:
        strict_rmtree(base)


SCENARIOS: list[tuple[str, Callable[[MatrixContext, Path], dict[str, Any]]]] = [
    ("updater_apply", scenario_updater_apply),
    ("updater_bad_sha", scenario_updater_bad_sha),
    ("invalid_inventory", scenario_updater_invalid_inventory),
    ("install_rollback", scenario_install_failure_rollback),
    ("launch_rollback", scenario_launch_failure_rollback),
    ("download_bad_sha", scenario_download_bad_sha),
    ("562_synthetic", scenario_562_in_app_upgrade_synthetic),
    ("561_in_app", scenario_561_in_app_upgrade),
    ("560_old_updater", scenario_560_old_updater_upgrade),
    ("downgrade_check", scenario_downgrade_check_refused),
    ("forced_downgrade", scenario_forced_downgrade),
]

CI_SCENARIO_KEYS = (
    "updater_apply",
    "updater_bad_sha",
    "invalid_inventory",
    "install_rollback",
    "launch_rollback",
    "download_bad_sha",
)


def build_arg_parser() -> argparse.ArgumentParser:
    parser = argparse.ArgumentParser(description="DotIsle 3.0 real-process update & rollback E2E matrix")
    parser.add_argument("--runtime", type=Path, required=True, help="Extracted portable runtime directory to test")
    parser.add_argument("--package-zip", type=Path, default=None, help="Packaged portable ZIP archive path")
    parser.add_argument("--version", default=None, help="Runtime version (auto-detected from runtime metadata if omitted)")
    parser.add_argument("--old-dir", type=Path, default=None, help="Optional extracted historical releases dir (for forced_downgrade)")
    parser.add_argument("--old-zips-dir", type=Path, default=None, help="Optional historical portable ZIPs dir (for 5.6.0/5.6.1 scenarios)")
    parser.add_argument("--suite", choices=("ci", "all"), default="ci", help="Scenario preset when --only is not given")
    parser.add_argument("--only", action="append", default=[], help="Scenario key to run (repeatable)")
    parser.add_argument(
        "--scratch",
        type=Path,
        default=Path(tempfile.gettempdir()) / "dotisle-update-matrix-runs",
        help="Isolated scratch root directory",
    )
    parser.add_argument(
        "--report",
        type=Path,
        default=ROOT / "validation" / "update-matrix-report.json",
        help="Output JSON report path",
    )
    return parser


def main(argv: list[str] | None = None) -> int:
    parser = build_arg_parser()
    args = parser.parse_args(argv)

    if os.name != "nt":
        raise RuntimeError("verify_update_matrix.py requires Windows to launch real LyricIsland.exe and DotIsle.Updater.exe")

    runtime = args.runtime.resolve()
    if not runtime.is_dir():
        raise FileNotFoundError(f"Runtime directory does not exist: {runtime}")

    version = args.version or detect_runtime_version(runtime)
    ctx = MatrixContext(
        runtime=runtime,
        version=version,
        package_zip=args.package_zip.resolve() if args.package_zip else None,
        old_dir=args.old_dir.resolve() if args.old_dir else None,
        old_zips_dir=args.old_zips_dir.resolve() if args.old_zips_dir else None,
    )

    if args.only:
        selected = [(key, fn) for key, fn in SCENARIOS if key in args.only]
    elif args.suite == "ci":
        selected = [(key, fn) for key, fn in SCENARIOS if key in CI_SCENARIO_KEYS]
    else:
        selected = list(SCENARIOS)

    if not selected:
        parser.error("no matching scenarios")

    args.scratch.mkdir(parents=True, exist_ok=True)
    report: dict[str, Any] = {
        "schema": "dotisle-update-matrix-v2",
        "version": ctx.version,
        "runtime": str(ctx.runtime),
        "packageZip": str(ctx.package_zip) if ctx.package_zip else None,
        "startedUtc": time.strftime("%Y-%m-%dT%H:%M:%SZ", time.gmtime()),
        "scenarios": {},
    }
    for key, fn in selected:
        started = time.monotonic()
        entry: dict[str, Any] = {"name": fn.__name__, "ok": False, "checks": [], "evidence": {}}
        try:
            result = fn(ctx, args.scratch)
            entry.update(result)
            entry["ok"] = True
            print(f"PASS {key}: {fn.__name__}", flush=True)
        except (AssertionError, OSError, RuntimeError, TimeoutError, ValueError, KeyError, subprocess.SubprocessError) as error:
            entry["error"] = f"{type(error).__name__}: {error}"
            entry["traceback"] = traceback.format_exc()
            print(f"FAIL {key}: {entry['error']}", flush=True)
            print(entry["traceback"], flush=True)
        entry["durationSec"] = round(time.monotonic() - started, 2)
        report["scenarios"][key] = entry

    report["finishedUtc"] = time.strftime("%Y-%m-%dT%H:%M:%SZ", time.gmtime())
    passed = sum(1 for item in report["scenarios"].values() if item["ok"])
    report["summary"] = {
        "passed": passed,
        "failed": len(report["scenarios"]) - passed,
        "total": len(report["scenarios"]),
    }
    args.report.parent.mkdir(parents=True, exist_ok=True)
    args.report.write_text(json.dumps(report, ensure_ascii=False, indent=2) + "\n", encoding="utf-8")
    print(f"SUMMARY {passed}/{len(report['scenarios'])} passed -> {args.report}", flush=True)
    return 0 if passed == len(report["scenarios"]) else 1


if __name__ == "__main__":
    raise SystemExit(main())
