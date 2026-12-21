"""[Category C · 本地手动专项脚本] DotIsle 3.0 update acceptance matrix (isolated copies only).

手动本地专项脚本说明：
- 本脚本依赖本地预构建的历史版本发布包（`dist-test/update-tests/old` 中的 5.6.0/5.6.1
  旧包以及 `publish/release-output/DotIsle-<ver>` / `LyricIsland-<ver>-Portable.zip`），
  无法在无历史发布包资产的 headless `windows-latest` CI 中直接运行。
- 每 PR 自动门禁中的 OTA 负向安全校验（路径穿越/篡改清单/错误哈希/签名校验）与原地
  升级/回滚闭环已由 `tests/qa_ota_upgrade_e2e.py`（随 `full-e2e-gate` 执行）覆盖。

Covers real upgrades from older C++ releases (5.6.0 / 5.6.1 -> current), an
in-app update using the transactional updater against a synthetic newer
package, downgrade handling (in-app refusal + forced rollback install), stale
Center lock handling, isolation from other portable copies, and failure /
rollback / diagnostic-log paths.

Every scenario runs in its own temporary directory with a unique test pipe and
data directory; the user's real DotIsle installation is never touched.
"""

from __future__ import annotations

import argparse
import ctypes
import hashlib
import json
import os
import shutil
import subprocess
import sys
import tempfile
import threading
import time
import traceback
import uuid
import zipfile
from ctypes import wintypes
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer
from pathlib import Path

from _harness import (
    pipe_request as _pipe_request,
)
from _harness import (
    poll_until,
    read_runtime_version,
    write_baseline_settings,
)
from _harness import (
    write_consent as _write_consent,
)

ROOT = Path(__file__).resolve().parent.parent
sys.path.insert(0, str(ROOT / "build"))
import sign_manifest as _sign_manifest  # noqa: E402

VERSION = read_runtime_version()
RELEASE_OUT = ROOT / "publish" / "release-output"
RELEASE_RUNTIME = RELEASE_OUT / f"DotIsle-{VERSION}"
RELEASE_ZIP = RELEASE_OUT / f"LyricIsland-{VERSION}-Portable.zip"
OLD = ROOT / "dist-test" / "update-tests" / "old"
OLD_ZIPS = ROOT / "dist-test" / "update-tests" / "releases"
REQUIRED_BINS = [
    "LyricIsland.exe",
    "LyricIsland.Center.exe",
    "DotIsle.Updater.exe",
    "dotisle_core.dll",
    "dotisle_desktop.dll",
]

kernel32 = ctypes.WinDLL("kernel32", use_last_error=True)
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

PROCESS_QUERY_LIMITED_INFORMATION = 0x1000
PROCESS_TERMINATE = 0x0001
SYNCHRONIZE = 0x00100000
STILL_ACTIVE = 259
FILE_SHARE_READ = 0x1
FILE_SHARE_WRITE = 0x2
OPEN_EXISTING = 3
FILE_ATTRIBUTE_NORMAL = 0x80


def sha256_file(path: Path) -> str:
    with Path(path).open("rb") as stream:
        return hashlib.file_digest(stream, "sha256").hexdigest()


def wait_for(fn, timeout=20.0, interval=0.15, description="condition"):
    def on_timeout(last_error):
        detail = f" ({last_error})" if last_error else ""
        return TimeoutError(f"timed out waiting for {description}{detail}")

    return poll_until(fn, timeout=timeout, interval=interval, catch=Exception, on_timeout=on_timeout)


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


def wait_pid_gone(pid: int, timeout=8.0) -> bool:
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


def open_no_delete_lock(path: Path):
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


def close_handle(handle) -> None:
    if handle:
        kernel32.CloseHandle(handle)


def pipe_request(pipe: str, command: str, value=None, *, timeout=8.0, connect_timeout=5.0, allow_closed=False):
    return _pipe_request(
        pipe,
        command,
        value,
        timeout=timeout,
        connect_timeout=connect_timeout,
        connect_interval=0.02,
        allow_closed=allow_closed,
    )


class UpdateFeed:
    def __init__(
        self,
        version: str,
        package_path: Path,
        sha_override: str | None = None,
        *,
        include_sig: bool = True,
        sig_override: str | None = None,
        package_url_override: str | None = None,
        sha_url_override: str | None = None,
        sha_sig_url_override: str | None = None,
    ):
        self.version = version
        self.package_path = Path(package_path)
        self.package_bytes = self.package_path.read_bytes()
        self.sha = sha_override if sha_override is not None else sha256_file(self.package_path)
        self.asset = f"LyricIsland-{version}-Portable.zip"
        self.manifest_bytes = f"{self.sha}  {self.asset}\n".encode("ascii")
        self.priv_pem, _, self.pubkey_hex = _sign_manifest.generate_keypair_pem()
        self.sig_text = (
            sig_override
            if sig_override is not None
            else _sign_manifest.sign_manifest_bytes(self.manifest_bytes, self.priv_pem, key_id="dotisle-test-key")
        )
        self.include_sig = include_sig
        self.package_url_override = package_url_override
        self.sha_url_override = sha_url_override
        self.sha_sig_url_override = sha_sig_url_override
        feed = self

        class Handler(BaseHTTPRequestHandler):
            protocol_version = "HTTP/1.0"

            def log_message(self, *_):
                pass

            def reply(self, data: bytes, content_type="application/octet-stream"):
                self.send_response(200)
                self.send_header("Content-Type", content_type)
                self.send_header("Content-Length", str(len(data)))
                self.end_headers()
                try:
                    self.wfile.write(data)
                except (ConnectionAbortedError, ConnectionResetError, BrokenPipeError):
                    pass

            def do_GET(self):
                if self.path == "/releases":
                    assets = [
                        {
                            "name": feed.asset,
                            "browser_download_url": feed.package_url_override or (feed.base + "/package"),
                        },
                        {
                            "name": f"LyricIsland-{feed.version}-SHA256.txt",
                            "browser_download_url": feed.sha_url_override or (feed.base + "/sha"),
                        },
                    ]
                    if feed.include_sig:
                        assets.append(
                            {
                                "name": f"LyricIsland-{feed.version}-SHA256.txt.sig",
                                "browser_download_url": feed.sha_sig_url_override or (feed.base + "/sha.sig"),
                            }
                        )
                    payload = [
                        {
                            "tag_name": "v" + feed.version,
                            "body": "update matrix fixture",
                            "assets": assets,
                        }
                    ]
                    self.reply(json.dumps(payload).encode("utf-8"), "application/json")
                elif self.path == "/sha":
                    self.reply(feed.manifest_bytes, "text/plain")
                elif self.path == "/sha.sig":
                    self.reply(feed.sig_text.encode("ascii"), "text/plain")
                elif self.path == "/package":
                    self.reply(feed.package_bytes)
                else:
                    self.send_error(404)

        self.http = ThreadingHTTPServer(("127.0.0.1", 0), Handler)
        self.base = f"http://127.0.0.1:{self.http.server_port}"
        self.endpoint = self.base + "/releases"
        self.thread = threading.Thread(target=self.http.serve_forever, daemon=True)
        self.thread.start()

    def close(self):
        self.http.shutdown()
        self.http.server_close()
        self.thread.join(timeout=5)


def clean_env() -> dict[str, str]:
    env = dict(os.environ)
    for key in (
        "DOTISLE_TEST_UPDATE_ENDPOINT",
        "DOTISLE_TEST_UPDATE_PUBKEY",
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
    _write_consent(data, runtime)


def prepare_data(data: Path, runtime: Path, marker="keep-me") -> None:
    data.mkdir(parents=True, exist_ok=True)
    write_consent(data, runtime)
    write_baseline_settings(data, {"UpdateGlowEnabled": True, "UpdateMatrixMarker": marker})


class Session:
    def __init__(
        self,
        runtime: Path,
        data: Path,
        *,
        endpoint: str | None = None,
        pubkey_hex: str | None = None,
        pipe: str | None = None,
        env_extra: dict | None = None,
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
        if pubkey_hex:
            self.env["DOTISLE_TEST_UPDATE_PUBKEY"] = pubkey_hex
        if env_extra:
            self.env.update(env_extra)
        self.proc: subprocess.Popen | None = None
        self.pid: int | None = None
        self.log_path = self.data / "process.log"
        self._log = None

    def launch(self, args=("--demo",), timeout=30.0) -> dict:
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

        def ready():
            if self.proc.poll() is not None:
                raise RuntimeError(f"process exited early with {self.proc.returncode}")
            return pipe_request(self.pipe, "state", timeout=4, connect_timeout=2)

        try:
            state = wait_for(ready, timeout=timeout, interval=0.2, description="test pipe startup")
        except Exception:
            raise RuntimeError(f"app did not start; log: {self.log_tail()}")
        assert state["processId"] == self.proc.pid, (state.get("processId"), self.proc.pid)
        return state

    def state(self, *, connect_timeout=2.0, timeout=5.0, not_pid=None) -> dict:
        state = pipe_request(self.pipe, "state", connect_timeout=connect_timeout, timeout=timeout)
        if not_pid is not None:
            assert state.get("processId") != not_pid, f"still connected to old process {not_pid}"
        return state

    def command(self, name: str, value=None, **kwargs):
        return pipe_request(self.pipe, name, value, **kwargs)

    def wait_phase(self, phase: str, timeout=60.0, version: str | None = None) -> dict:
        def check():
            state = self.state(connect_timeout=1, timeout=4)
            update = state.get("softwareUpdate") or {}
            if update.get("phase") != phase:
                return None
            if version is not None and update.get("version") != version:
                return None
            return state

        return wait_for(check, timeout=timeout, interval=0.15, description=f"update phase {phase}")

    def wait_new_state(self, old_pid: int, predicate, timeout=45.0, description="new process state") -> dict:
        def check():
            state = self.state(connect_timeout=1.5, timeout=4, not_pid=old_pid)
            return state if predicate(state) else None

        return wait_for(check, timeout=timeout, interval=0.2, description=description)

    def log_tail(self, limit=4000) -> str:
        try:
            return self.log_path.read_text(encoding="utf-8", errors="replace")[-limit:]
        except OSError:
            return ""

    def stop(self, pid: int | None = None) -> None:
        target_pid = pid or self.pid
        if target_pid and pid_alive(target_pid):
            try:
                pipe_request(self.pipe, "exit", timeout=2, connect_timeout=0.5, allow_closed=True)
            except Exception:
                pass
            if not wait_pid_gone(target_pid, 5):
                terminate_pid(target_pid)
                wait_pid_gone(target_pid, 3)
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


def extract_official(version: str, destination: Path) -> Path:
    archive = OLD_ZIPS / f"v{version}" / f"LyricIsland-{version}-Portable.zip"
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
        json.dumps(
            {
                "schemaVersion": 1,
                "product": "DotIsle",
                "version": version,
                "files": files,
            },
            ensure_ascii=False,
            indent=2,
        )
        + "\n",
        encoding="utf-8",
    )


def build_synthetic_package(destination: Path, version: str, mutate) -> tuple[Path, str]:
    with tempfile.TemporaryDirectory(prefix="dotisle-synthetic-") as tmp:
        payload = Path(tmp) / f"LyricIsland-{version}"
        shutil.copytree(RELEASE_RUNTIME, payload)
        mutate(payload)
        (payload / "Portable.json").write_text(
            json.dumps(
                {
                    "portable": True,
                    "version": version,
                    "channel": "native-preview",
                }
            )
            + "\n",
            encoding="utf-8",
        )
        write_inventory(payload, version)
        destination.parent.mkdir(parents=True, exist_ok=True)
        with zipfile.ZipFile(destination, "w", zipfile.ZIP_DEFLATED, compresslevel=6) as zf:
            for path in sorted(payload.rglob("*")):
                if path.is_file():
                    zf.write(path, f"LyricIsland-{version}/" + path.relative_to(payload).as_posix())
    return destination, sha256_file(destination)


def tree_hashes(runtime: Path, exclude_top=("Logs", "Data", "Cache")) -> dict[str, str]:
    result = {}
    for path in sorted(runtime.rglob("*")):
        if not path.is_file():
            continue
        rel = path.relative_to(runtime)
        if rel.parts and rel.parts[0].lower() in {x.lower() for x in exclude_top}:
            continue
        result[rel.as_posix()] = sha256_file(path).lower()
    return result


def copy_updater(runtime: Path, destination: Path) -> Path:
    destination.parent.mkdir(parents=True, exist_ok=True)
    shutil.copy2(runtime / "DotIsle.Updater.exe", destination)
    return destination


def write_signed_manifest(
    cache: Path, version: str, sha: str, *, sig_override: str | None = None
) -> tuple[Path, Path, str]:
    cache.mkdir(parents=True, exist_ok=True)
    asset = f"LyricIsland-{version}-Portable.zip"
    manifest = cache / f"DotIsle-{version}-SHA256.txt"
    manifest_bytes = f"{sha}  {asset}\n".encode("ascii")
    manifest.write_bytes(manifest_bytes)
    priv_pem, _, pubkey_hex = _sign_manifest.generate_keypair_pem()
    sig_text = (
        sig_override
        if sig_override is not None
        else _sign_manifest.sign_manifest_bytes(manifest_bytes, priv_pem, key_id="dotisle-test-key")
    )
    manifest_sig = cache / f"DotIsle-{version}-SHA256.txt.sig"
    manifest_sig.write_text(sig_text, encoding="ascii", newline="\n")
    return manifest, manifest_sig, pubkey_hex


def run_updater(
    updater: Path,
    target: Path,
    package: Path,
    version: str,
    sha: str,
    env: dict[str, str],
    timeout=90.0,
    *,
    manifest: Path | None = None,
    manifest_sig: Path | None = None,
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
    if manifest is not None:
        cmd.extend(["--manifest", str(manifest)])
    if manifest_sig is not None:
        cmd.extend(["--manifest-sig", str(manifest_sig)])
    proc = subprocess.Popen(cmd, cwd=updater.parent, env=env, stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
    return proc.wait(timeout=timeout)


def updater_logs(target: Path, version: str) -> list[Path]:
    folder = target / "Logs" / "Update"
    if not folder.is_dir():
        return []
    return sorted(folder.glob(f"updater-{version}-*.log"))


def log_text(target: Path, version: str) -> str:
    return "\n".join(p.read_text(encoding="utf-8", errors="replace") for p in updater_logs(target, version))


def wait_updater_done(target: Path, version: str, timeout=60.0) -> str:
    def done():
        text = log_text(target, version)
        if any(
            marker in text
            for marker in (
                "更新完成 v",
                "新版启动失败",
                "文件替换失败",
                "解压更新包失败",
                "更新包内容校验失败",
                "更新包 SHA-256 校验失败",
            )
        ):
            return text
        return None

    return wait_for(done, timeout=timeout, interval=0.2, description=f"updater {version} completion log")


def assert_version(runtime: Path, expected: str) -> None:
    inventory = json.loads((runtime / "Assets/RuntimeFiles.json").read_text(encoding="utf-8"))
    assert inventory["version"] == expected, inventory["version"]
    assert (runtime / "Portable.json").is_file()
    portable = json.loads((runtime / "Portable.json").read_text(encoding="utf-8"))
    assert portable["version"] == expected, portable


def assert_binaries_match_release(runtime: Path) -> None:
    for name in REQUIRED_BINS:
        assert sha256_file(runtime / name) == sha256_file(RELEASE_RUNTIME / name), f"binary differs: {name}"


def scenario_561_in_app_upgrade(scratch: Path) -> dict:
    name = "5.6.1_in_app_upgrade_to_5.6.3"
    base = scratch / name
    shutil.rmtree(base, ignore_errors=True)
    base.mkdir(parents=True)
    runtime = extract_official("5.6.1", base / "official")
    data = base / "data"
    prepare_data(data, runtime)
    feed = UpdateFeed(VERSION, RELEASE_ZIP)
    session = Session(runtime, data, endpoint=feed.endpoint)
    checks = []
    evidence = {}
    center_proc = None
    center_log = None
    try:
        state = session.launch()
        assert state["version"] == state["bundleVersion"] == "5.6.1", state.get("version")
        checks.append("5.6.1 starts with test pipe")
        assert session.command("todoSave", {"title": "matrix-561"})["success"]
        checks.append("todo marker saved in isolated data")

        # Normal old-version usage: the old control center is attached to the app.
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
        state = session.wait_phase("available", timeout=30, version=VERSION)
        evidence["availableSource"] = state["softwareUpdate"].get("source")
        checks.append("5.6.1 sees v5.6.3 from local feed")

        session.command("updateDownload")
        state = session.wait_phase("ready", timeout=90, version=VERSION)
        staged = data / "Cache" / "Updates" / "DotIsle-5.6.3-update.zip"
        assert staged.is_file(), staged
        assert sha256_file(staged) == sha256_file(RELEASE_ZIP)
        checks.append("5.6.1 downloads and verifies 5.6.3 package")

        old_pid = session.pid
        reply = session.command("updateInstall", timeout=15, allow_closed=True)
        evidence["installReply"] = reply
        assert session.proc.wait(timeout=30) == 0 or not pid_alive(old_pid)
        checks.append("5.6.1 exits after handing off to its updater")

        state = session.wait_new_state(
            old_pid,
            lambda s: s.get("version") == VERSION and s.get("bundleVersion") == VERSION,
            timeout=75,
            description="5.6.3 after 5.6.1 update",
        )
        session.pid = state["processId"]
        evidence["newPid"] = session.pid
        checks.append("5.6.3 launched and answers on the same test pipe")
        assert_binaries_match_release(runtime)
        assert_version(runtime, VERSION)
        checks.append("runtime binaries and inventory match the 5.6.3 release")
        assert (runtime / "sdk" / "python" / "dotisle" / "__init__.py").is_file()
        checks.append("new 5.6.3 sdk files installed")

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
        if center_log is not None:
            center_log.close()
        session.stop()


def scenario_560_old_updater_upgrade(scratch: Path) -> dict:
    name = "5.6.0_old_updater_upgrade_to_5.6.3"
    base = scratch / name
    shutil.rmtree(base, ignore_errors=True)
    base.mkdir(parents=True)
    runtime = extract_official("5.6.0", base / "official")
    data = base / "data"
    prepare_data(data, runtime)
    session = Session(runtime, data)
    checks = []
    evidence = {}
    try:
        state = session.launch()
        assert state["version"] == state["bundleVersion"] == "5.6.0"
        assert session.command("todoSave", {"title": "matrix-560"})["success"]
        checks.append("5.6.0 starts and stores marker data")
        old_pid = session.pid
        session.stop()
        assert wait_pid_gone(old_pid, 5)

        cache = base / "cache"
        updater = copy_updater(runtime, cache / "DotIsle.Updater.run.exe")
        package = cache / "DotIsle-5.6.3-update.zip"
        shutil.copy2(RELEASE_ZIP, package)
        env = clean_env()
        env.update(
            {
                "LYRICISLAND_TEST_PIPE": session.pipe.split("\\")[-1],
                "LYRICISLAND_NATIVE_DATA": str(data),
                "DOTISLE_TEST_STORE": "1",
                "DOTISLE_POC_MEDIA": "0",
            }
        )
        code = run_updater(updater, runtime, package, VERSION, sha256_file(package), env, timeout=90)
        evidence["updaterExit"] = code
        assert code == 0, code
        checks.append("5.6.0 DotIsle.Updater.exe applied 5.6.3 package")

        state = wait_for(
            lambda: session.state(connect_timeout=2, timeout=4),
            timeout=45,
            description="5.6.3 launched by 5.6.0 updater",
        )
        assert state["version"] == state["bundleVersion"] == VERSION, state.get("version")
        session.pid = state["processId"]
        evidence["newPid"] = session.pid
        checks.append("5.6.3 launched after 5.6.0 updater apply")
        assert_binaries_match_release(runtime)
        assert_version(runtime, VERSION)
        checks.append("runtime binaries and inventory match the 5.6.3 release")
        todos = [t.get("title") for t in state.get("todos", [])]
        assert "matrix-560" in todos, todos
        settings = json.loads((data / "settings.json").read_text(encoding="utf-8"))
        assert settings.get("UpdateGlowEnabled") is True
        checks.append("5.6.0 user data preserved")
        return {"ok": True, "checks": checks, "evidence": evidence}
    finally:
        session.stop()


def scenario_downgrade_check_refused(scratch: Path) -> dict:
    name = "5.6.3_in_app_downgrade_refused"
    base = scratch / name
    shutil.rmtree(base, ignore_errors=True)
    base.mkdir(parents=True)
    runtime = base / "app"
    shutil.copytree(RELEASE_RUNTIME, runtime)
    data = base / "data"
    prepare_data(data, runtime)
    old_zip = OLD_ZIPS / "v5.6.1" / "LyricIsland-5.6.1-Portable.zip"
    feed = UpdateFeed("5.6.1", old_zip)
    session = Session(runtime, data, endpoint=feed.endpoint, pubkey_hex=feed.pubkey_hex)
    checks = []
    evidence = {}
    before = tree_hashes(runtime)
    try:
        state = session.launch()
        assert state["version"] == VERSION
        session.command("updateCheck")
        state = session.wait_phase("upToDate", timeout=30)
        update = state["softwareUpdate"]
        evidence["update"] = {
            "phase": update.get("phase"),
            "version": update.get("version"),
            "message": update.get("message"),
        }
        assert update.get("version") == VERSION, update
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


def scenario_562_in_app_upgrade_synthetic(scratch: Path) -> dict:
    name = "5.6.3_in_app_upgrade_synthetic_5.6.4_center_lock_isolation"
    base = scratch / name
    shutil.rmtree(base, ignore_errors=True)
    base.mkdir(parents=True)
    runtime = base / "app"
    shutil.copytree(RELEASE_RUNTIME, runtime)
    data = base / "data"
    prepare_data(data, runtime)
    other_runtime = base / "other-copy"
    shutil.copytree(RELEASE_RUNTIME, other_runtime)
    other_data = base / "other-data"
    prepare_data(other_data, other_runtime, marker="other")

    marker_name = "Synthetic-5.6.4.txt"
    synthetic_zip = base / "LyricIsland-5.6.4-Portable.zip"
    removed_rel = "sdk/python/README.md"

    def mutate(payload: Path):
        (payload / removed_rel).unlink()
        (payload / "docs" / marker_name).write_text("synthetic 5.6.4 marker\n", encoding="utf-8")
        # Force LyricIsland.Center.exe to differ so a running Center really blocks replacement.
        with (payload / "LyricIsland.Center.exe").open("ab") as stream:
            stream.write(b"DOTISLE-SYNTHETIC-5.6.4\n")

    build_synthetic_package(synthetic_zip, "5.6.4", mutate)
    feed = UpdateFeed("5.6.4", synthetic_zip)
    session = Session(runtime, data, endpoint=feed.endpoint, pubkey_hex=feed.pubkey_hex)
    other = Session(other_runtime, other_data)
    checks = []
    evidence = {}
    center_proc = None
    center_log = None
    try:
        state = session.launch()
        assert state["version"] == VERSION
        assert session.command("todoSave", {"title": "matrix-563"})["success"]
        other_state = other.launch()
        other_pid = other_state["processId"]
        assert other_pid != session.pid
        checks.append("second portable copy runs in its own directory")

        # Lingering Center from the target directory. It is attached to the other
        # portable copy's pipe so it stays alive when the target app exits.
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
            f"Center exited before update rc={center_proc.poll()} log={(base / 'center.log').read_text(encoding='utf-8', errors='replace')[:500]}"
        )
        checks.append("stale Center process is running from target directory")

        session.command("updateCheck")
        session.wait_phase("available", timeout=30, version="5.6.4")
        session.command("updateDownload")
        session.wait_phase("ready", timeout=90, version="5.6.4")
        checks.append("5.6.3 discovers, downloads and verifies synthetic 5.6.4")

        old_pid = session.pid
        session.command("updateInstall", timeout=15, allow_closed=True)
        assert not pid_alive(old_pid) or wait_pid_gone(old_pid, 10)
        wait_updater_done(runtime, "5.6.4", timeout=75)
        state = session.wait_new_state(
            old_pid,
            lambda s: True,
            timeout=30,
            description="new process after 5.6.4 install",
        )
        session.pid = state["processId"]
        evidence["newPid"] = session.pid
        checks.append("transactional updater launched the new app")

        assert wait_pid_gone(center_proc.pid, 10), "stale Center was not stopped"
        assert center_proc.poll() is not None
        checks.append("updater stopped the stale same-directory Center")
        assert other.proc.poll() is None and pid_alive(other_pid), "other portable copy was killed"
        assert other.state()["processId"] == other_pid
        checks.append("other portable copy survived untouched")

        assert_version(runtime, "5.6.4")
        assert (runtime / "docs" / marker_name).is_file()
        assert not (runtime / removed_rel).exists(), "obsolete file was not cleaned"
        assert (runtime / "LyricIsland.Center.exe").read_bytes().endswith(b"DOTISLE-SYNTHETIC-5.6.4\n")
        checks.append("new files installed, obsolete unmodified file cleaned")
        log = log_text(runtime, "5.6.4")
        evidence["log"] = log[-2500:]
        assert "更新包 SHA-256 校验通过" in log
        assert "更新包内容校验通过" in log
        assert "发现同目录运行中的点屿进程" in log
        assert "已清理旧版本文件：sdk\\python\\README.md" in log
        assert "更新完成 v5.6.4" in log
        checks.append("diagnostic update log records verification, lock stop, cleanup and success")
        assert not (data / "Cache" / "Updates" / "backup-5.6.4").exists()
        assert not (data / "Cache" / "Updates" / "stage-5.6.4").exists()
        checks.append("backup and stage directories removed after success")

        todos = [t.get("title") for t in state.get("todos", [])]
        assert "matrix-563" in todos, todos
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
        if center_log is not None:
            center_log.close()
        other.stop()
        session.stop()


def scenario_forced_downgrade(scratch: Path) -> dict:
    name = "5.6.3_forced_downgrade_to_5.6.1"
    base = scratch / name
    shutil.rmtree(base, ignore_errors=True)
    base.mkdir(parents=True)
    runtime = base / "app"
    shutil.copytree(RELEASE_RUNTIME, runtime)
    data = base / "data"
    prepare_data(data, runtime)
    old_zip = OLD_ZIPS / "v5.6.1" / "LyricIsland-5.6.1-Portable.zip"
    session = Session(runtime, data)
    checks = []
    evidence = {}
    try:
        state = session.launch()
        assert state["version"] == VERSION
        assert session.command("todoSave", {"title": "matrix-downgrade"})["success"]
        old_pid = session.pid
        session.stop()
        assert wait_pid_gone(old_pid, 5)

        cache = base / "cache"
        updater = copy_updater(runtime, cache / "DotIsle.Updater.run.exe")
        package = cache / "DotIsle-5.6.1-update.zip"
        shutil.copy2(old_zip, package)
        package_sha = sha256_file(package)
        manifest, manifest_sig, pubkey_hex = write_signed_manifest(cache, "5.6.1", package_sha)
        env = clean_env()
        env.update(
            {
                "LYRICISLAND_TEST_PIPE": session.pipe.split("\\")[-1],
                "LYRICISLAND_NATIVE_DATA": str(data),
                "DOTISLE_TEST_STORE": "1",
                "DOTISLE_POC_MEDIA": "0",
                "DOTISLE_TEST_UPDATE_PUBKEY": pubkey_hex,
            }
        )
        code = run_updater(
            updater,
            runtime,
            package,
            "5.6.1",
            package_sha,
            env,
            timeout=90,
            manifest=manifest,
            manifest_sig=manifest_sig,
        )
        evidence["updaterExit"] = code
        assert code == 0, code
        checks.append("5.6.3 updater accepted the official 5.6.1 package for downgrade")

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
            assert sha256_file(runtime / binary) == sha256_file(Path(OLD / "5.6.1" / "LyricIsland-5.6.1" / binary))
        checks.append("downgraded binaries and inventory match official 5.6.1")
        assert not (runtime / "sdk").exists(), "5.6.3 sdk files should be cleaned on downgrade"
        checks.append("5.6.3-only sdk files cleaned after downgrade")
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


def scenario_download_bad_sha(scratch: Path) -> dict:
    name = "5.6.3_download_sha_mismatch"
    base = scratch / name
    shutil.rmtree(base, ignore_errors=True)
    base.mkdir(parents=True)
    runtime = base / "app"
    shutil.copytree(RELEASE_RUNTIME, runtime)
    data = base / "data"
    prepare_data(data, runtime)
    feed = UpdateFeed("5.6.6", RELEASE_ZIP, sha_override="0" * 64)
    session = Session(runtime, data, endpoint=feed.endpoint, pubkey_hex=feed.pubkey_hex)
    checks = []
    evidence = {}
    before = tree_hashes(runtime)
    try:
        session.launch()
        session.command("updateCheck")
        session.wait_phase("available", timeout=30, version="5.6.6")
        session.command("updateDownload")
        state = session.wait_phase("failed", timeout=90)
        evidence["message"] = state["softwareUpdate"].get("message")
        assert "SHA-256" in state["softwareUpdate"].get("message", ""), state["softwareUpdate"]
        checks.append("download with mismatched SHA-256 fails cleanly")
        assert tree_hashes(runtime) == before
        staged = data / "Cache" / "Updates" / "DotIsle-5.6.6-update.zip"
        assert not staged.exists(), "bad download should be removed"
        checks.append("target untouched and bad download removed")
        return {"ok": True, "checks": checks, "evidence": evidence}
    finally:
        feed.close()
        session.stop()


def scenario_updater_bad_sha(scratch: Path) -> dict:
    name = "updater_rejects_bad_sha_before_changes"
    base = scratch / name
    shutil.rmtree(base, ignore_errors=True)
    base.mkdir(parents=True)
    runtime = base / "app"
    shutil.copytree(RELEASE_RUNTIME, runtime)
    cache = base / "cache"
    updater = copy_updater(runtime, cache / "DotIsle.Updater.run.exe")
    package = cache / "DotIsle-5.6.3-update.zip"
    shutil.copy2(RELEASE_ZIP, package)
    before = tree_hashes(runtime)
    manifest, manifest_sig, pubkey_hex = write_signed_manifest(cache, VERSION, "0" * 64)
    env = clean_env()
    env["LYRICISLAND_TEST_PIPE"] = "LyricIsland.Settings.test.badsha." + uuid.uuid4().hex
    env["DOTISLE_TEST_UPDATE_PUBKEY"] = pubkey_hex
    code = run_updater(
        updater, runtime, package, VERSION, "0" * 64, env, timeout=45, manifest=manifest, manifest_sig=manifest_sig
    )
    assert code == 0, code
    log = log_text(runtime, VERSION)
    assert "更新包 SHA-256 校验失败" in log, log
    assert tree_hashes(runtime) == before
    assert not (cache / "backup-5.6.3").exists()
    assert not (cache / "stage-5.6.3").exists()
    assert not pid_alive(0)
    return {
        "ok": True,
        "checks": [
            "updater rejects SHA-256 mismatch without touching target",
            "diagnostic log records the rejection; no stage/backup left",
        ],
        "evidence": {"log": log[-1500:]},
    }


def scenario_updater_invalid_inventory(scratch: Path) -> dict:
    name = "updater_rejects_invalid_package_inventory"
    base = scratch / name
    shutil.rmtree(base, ignore_errors=True)
    base.mkdir(parents=True)
    runtime = base / "app"
    shutil.copytree(RELEASE_RUNTIME, runtime)
    cache = base / "cache"
    updater = copy_updater(runtime, cache / "DotIsle.Updater.run.exe")

    def mutate(payload: Path):
        (payload / "README.md").write_text("tampered after inventory\n", encoding="utf-8")
        # Corrupt the inventory hash so payload validation must fail.
        inv_path = payload / "Assets" / "RuntimeFiles.json"
        inv = json.loads(inv_path.read_text(encoding="utf-8"))
        inv["files"]["README.md"] = "1" * 64
        inv_path.write_text(json.dumps(inv, ensure_ascii=False, indent=2) + "\n", encoding="utf-8")

    # Build without regenerating inventory: mutate after inventory creation.
    with tempfile.TemporaryDirectory(prefix="dotisle-bad-inv-") as tmp:
        payload = Path(tmp) / "LyricIsland-5.6.3"
        shutil.copytree(RELEASE_RUNTIME, payload)
        mutate(payload)
        bad_zip = cache / "DotIsle-5.6.3-bad.zip"
        with zipfile.ZipFile(bad_zip, "w", zipfile.ZIP_DEFLATED, compresslevel=6) as zf:
            for path in sorted(payload.rglob("*")):
                if path.is_file():
                    zf.write(path, "LyricIsland-5.6.3/" + path.relative_to(payload).as_posix())
    before = tree_hashes(runtime)
    bad_sha = sha256_file(bad_zip)
    manifest, manifest_sig, pubkey_hex = write_signed_manifest(cache, VERSION, bad_sha)
    env = clean_env()
    env["LYRICISLAND_TEST_PIPE"] = "LyricIsland.Settings.test.badinv." + uuid.uuid4().hex
    env["DOTISLE_TEST_UPDATE_PUBKEY"] = pubkey_hex
    code = run_updater(
        updater, runtime, bad_zip, VERSION, bad_sha, env, timeout=45, manifest=manifest, manifest_sig=manifest_sig
    )
    assert code == 0, code
    log = log_text(runtime, VERSION)
    assert "更新文件摘要不符" in log, log
    assert tree_hashes(runtime) == before
    assert not (cache / "stage-5.6.3").exists()
    assert not (cache / "backup-5.6.3").exists()
    return {
        "ok": True,
        "checks": [
            "updater validates RuntimeFiles.json before replacing any file",
            "tampered package rejected, target untouched, stage removed",
        ],
        "evidence": {"log": log[-1500:]},
    }


def scenario_launch_failure_rollback(scratch: Path) -> dict:
    name = "5.6.3_update_launch_failure_rolls_back"
    base = scratch / name
    shutil.rmtree(base, ignore_errors=True)
    base.mkdir(parents=True)
    runtime = base / "app"
    shutil.copytree(RELEASE_RUNTIME, runtime)
    data = base / "data"
    prepare_data(data, runtime)
    bad_exe = Path(os.environ.get("SystemRoot", r"C:\Windows")) / "System32" / "where.exe"
    assert bad_exe.is_file(), bad_exe
    marker_name = "Synthetic-5.6.4.txt"
    synthetic_zip = base / "LyricIsland-5.6.4-Portable.zip"

    def mutate(payload: Path):
        shutil.copy2(bad_exe, payload / "LyricIsland.exe")
        (payload / "docs" / marker_name).write_text("bad launch marker\n", encoding="utf-8")

    build_synthetic_package(synthetic_zip, "5.6.4", mutate)
    feed = UpdateFeed("5.6.4", synthetic_zip)
    session = Session(runtime, data, endpoint=feed.endpoint, pubkey_hex=feed.pubkey_hex)
    checks = []
    evidence = {}
    before = tree_hashes(runtime)
    try:
        state = session.launch()
        assert state["version"] == VERSION
        assert session.command("todoSave", {"title": "matrix-564"})["success"]
        session.command("updateCheck")
        session.wait_phase("available", timeout=30, version="5.6.4")
        session.command("updateDownload")
        session.wait_phase("ready", timeout=90, version="5.6.4")
        old_pid = session.pid
        session.command("updateInstall", timeout=15, allow_closed=True)
        assert wait_pid_gone(old_pid, 15)
        wait_updater_done(runtime, "5.6.4", timeout=75)
        state = session.wait_new_state(
            old_pid,
            lambda s: s.get("version") == VERSION,
            timeout=30,
            description="rolled-back 5.6.3 relaunch",
        )
        session.pid = state["processId"]
        evidence["newPid"] = session.pid
        checks.append("failed new-version launch triggered rollback and old app relaunch")

        assert not (runtime / "docs" / marker_name).exists(), "new marker file survived rollback"
        after = tree_hashes(runtime)
        assert after == before, f"tree differs after rollback: {set(after.items()) ^ set(before.items())}"
        checks.append("target tree restored byte-for-byte after failed launch")
        assert (runtime / "LyricIsland.exe").read_bytes() == (RELEASE_RUNTIME / "LyricIsland.exe").read_bytes()
        log = log_text(runtime, "5.6.4")
        evidence["log"] = log[-3000:]
        assert "新版启动失败" in log and "已回滚文件" in log
        checks.append("diagnostic log records launch failure and rollback")
        assert (data / "Cache" / "Updates" / "backup-5.6.4" / "LyricIsland.exe").is_file()
        assert not (data / "Cache" / "Updates" / "stage-5.6.4").exists()
        checks.append("backup kept for diagnosis, stage removed")
        todos = [t.get("title") for t in state.get("todos", [])]
        assert "matrix-564" in todos, todos
        checks.append("user data intact after rollback")
        return {"ok": True, "checks": checks, "evidence": evidence}
    finally:
        feed.close()
        session.stop()


def scenario_install_failure_rollback(scratch: Path) -> dict:
    name = "updater_install_failure_rolls_back_partial_changes"
    base = scratch / name
    shutil.rmtree(base, ignore_errors=True)
    base.mkdir(parents=True)
    runtime = base / "app"
    shutil.copytree(RELEASE_RUNTIME, runtime)
    cache = base / "cache"
    updater = copy_updater(runtime, cache / "DotIsle.Updater.run.exe")
    synthetic_zip = base / "LyricIsland-5.6.5-Portable.zip"

    def mutate(payload: Path):
        # Make several early files differ so a later locked file exercises rollback.
        for rel in ["LICENSE", "README.md", "LyricIsland.Center.exe", "sdk/python/README.md"]:
            with (payload / rel).open("ab") as stream:
                stream.write(b"DOTISLE-SYNTHETIC-5.6.5\n")
        (payload / "docs" / "Synthetic-5.6.5.txt").write_text("synthetic\n", encoding="utf-8")

    build_synthetic_package(synthetic_zip, "5.6.5", mutate)
    before = tree_hashes(runtime)
    syn_sha = sha256_file(synthetic_zip)
    manifest, manifest_sig, pubkey_hex = write_signed_manifest(cache, "5.6.5", syn_sha)
    env = clean_env()
    env["LYRICISLAND_TEST_PIPE"] = "LyricIsland.Settings.test.rollback." + uuid.uuid4().hex
    env["DOTISLE_TEST_UPDATE_PUBKEY"] = pubkey_hex
    locked_path = runtime / "sdk" / "python" / "README.md"
    lock = open_no_delete_lock(locked_path)
    try:
        code = run_updater(
            updater,
            runtime,
            synthetic_zip,
            "5.6.5",
            syn_sha,
            env,
            timeout=90,
            manifest=manifest,
            manifest_sig=manifest_sig,
        )
    finally:
        close_handle(lock)
    assert code == 0, code
    log = log_text(runtime, "5.6.5")
    assert "无法替换文件" in log, log
    assert "已回滚文件" in log, log
    assert not (runtime / "docs" / "Synthetic-5.6.5.txt").exists()
    after = tree_hashes(runtime)
    assert after == before, f"partial changes were not rolled back: {set(after.items()) ^ set(before.items())}"
    assert not (cache / "stage-5.6.5").exists()
    return {
        "ok": True,
        "checks": [
            "locked target file causes clean install failure",
            "all earlier replaced/added files rolled back byte-for-byte",
            "diagnostic log records failure and rollback",
        ],
        "evidence": {"log": log[-2500:]},
    }


def scenario_reject_disallowed_host(scratch: Path) -> dict:
    name = "5.6.3_reject_disallowed_download_host"
    base = scratch / name
    shutil.rmtree(base, ignore_errors=True)
    base.mkdir(parents=True)
    runtime = base / "app"
    shutil.copytree(RELEASE_RUNTIME, runtime)
    data = base / "data"
    prepare_data(data, runtime)
    feed = UpdateFeed(
        "5.6.7",
        RELEASE_ZIP,
        package_url_override="https://evil.example.invalid/LyricIsland-5.6.7-Portable.zip",
    )
    session = Session(runtime, data, endpoint=feed.endpoint, pubkey_hex=feed.pubkey_hex)
    try:
        session.launch()
        session.command("updateCheck")
        state = session.wait_phase("failed", timeout=30)
        return {
            "ok": True,
            "checks": ["disallowed download host in release feed is rejected"],
            "evidence": {"message": state["softwareUpdate"].get("message")},
        }
    finally:
        feed.close()
        session.stop()


def scenario_reject_cleartext_non_loopback(scratch: Path) -> dict:
    name = "5.6.3_reject_cleartext_non_loopback_url"
    base = scratch / name
    shutil.rmtree(base, ignore_errors=True)
    base.mkdir(parents=True)
    runtime = base / "app"
    shutil.copytree(RELEASE_RUNTIME, runtime)
    data = base / "data"
    prepare_data(data, runtime)
    feed = UpdateFeed(
        "5.6.7",
        RELEASE_ZIP,
        package_url_override="http://github.com/Heiamer/DotIsle/releases/download/v5.6.7/LyricIsland-5.6.7-Portable.zip",
    )
    session = Session(runtime, data, endpoint=feed.endpoint, pubkey_hex=feed.pubkey_hex)
    try:
        session.launch()
        session.command("updateCheck")
        state = session.wait_phase("failed", timeout=30)
        return {
            "ok": True,
            "checks": ["cleartext http:// non-loopback asset URL is rejected"],
            "evidence": {"message": state["softwareUpdate"].get("message")},
        }
    finally:
        feed.close()
        session.stop()


def scenario_reject_missing_manifest_sig(scratch: Path) -> dict:
    name = "5.6.3_reject_missing_manifest_signature"
    base = scratch / name
    shutil.rmtree(base, ignore_errors=True)
    base.mkdir(parents=True)
    runtime = base / "app"
    shutil.copytree(RELEASE_RUNTIME, runtime)
    data = base / "data"
    prepare_data(data, runtime)
    feed = UpdateFeed("5.6.7", RELEASE_ZIP, include_sig=False)
    session = Session(runtime, data, endpoint=feed.endpoint, pubkey_hex=feed.pubkey_hex)
    try:
        session.launch()
        session.command("updateCheck")
        state = session.wait_phase("failed", timeout=30)
        return {
            "ok": True,
            "checks": ["release missing detached .sig manifest asset is rejected"],
            "evidence": {"message": state["softwareUpdate"].get("message")},
        }
    finally:
        feed.close()
        session.stop()


def scenario_reject_bad_manifest_sig(scratch: Path) -> dict:
    name = "5.6.3_reject_invalid_manifest_signature"
    base = scratch / name
    shutil.rmtree(base, ignore_errors=True)
    base.mkdir(parents=True)
    runtime = base / "app"
    shutil.copytree(RELEASE_RUNTIME, runtime)
    data = base / "data"
    prepare_data(data, runtime)
    bad_sig = _sign_manifest.format_detached_signature(b"\x01" * 64, key_id="dotisle-test-key")
    feed = UpdateFeed("5.6.7", RELEASE_ZIP, sig_override=bad_sig)
    session = Session(runtime, data, endpoint=feed.endpoint, pubkey_hex=feed.pubkey_hex)
    before = tree_hashes(runtime)
    try:
        session.launch()
        session.command("updateCheck")
        session.wait_phase("available", timeout=30, version="5.6.7")
        session.command("updateDownload")
        state = session.wait_phase("failed", timeout=60)
        msg = state["softwareUpdate"].get("message", "")
        assert "签名" in msg, state["softwareUpdate"]
        assert tree_hashes(runtime) == before
        assert not (data / "Cache" / "Updates" / "DotIsle-5.6.7-update.zip").exists()
        return {
            "ok": True,
            "checks": ["invalid manifest signature rejected before downloading/staging package"],
            "evidence": {"message": msg},
        }
    finally:
        feed.close()
        session.stop()


def scenario_updater_rejects_bad_manifest_sig(scratch: Path) -> dict:
    name = "updater_rejects_invalid_manifest_signature"
    base = scratch / name
    shutil.rmtree(base, ignore_errors=True)
    base.mkdir(parents=True)
    runtime = base / "app"
    shutil.copytree(RELEASE_RUNTIME, runtime)
    cache = base / "cache"
    updater = copy_updater(runtime, cache / "DotIsle.Updater.run.exe")
    package = cache / "DotIsle-5.6.3-update.zip"
    shutil.copy2(RELEASE_ZIP, package)
    pkg_sha = sha256_file(package)
    bad_sig = _sign_manifest.format_detached_signature(b"\x02" * 64, key_id="dotisle-test-key")
    manifest, manifest_sig, pubkey_hex = write_signed_manifest(cache, VERSION, pkg_sha, sig_override=bad_sig)
    env = clean_env()
    env["LYRICISLAND_TEST_PIPE"] = "LyricIsland.Settings.test.badsig." + uuid.uuid4().hex
    env["DOTISLE_TEST_UPDATE_PUBKEY"] = pubkey_hex
    before = tree_hashes(runtime)
    code = run_updater(
        updater, runtime, package, VERSION, pkg_sha, env, timeout=45, manifest=manifest, manifest_sig=manifest_sig
    )
    assert code == 0, code
    log = log_text(runtime, VERSION)
    assert "更新清单签名校验失败" in log, log
    assert tree_hashes(runtime) == before
    assert not (cache / "stage-5.6.3").exists()
    assert not (cache / "backup-5.6.3").exists()
    return {
        "ok": True,
        "checks": [
            "DotIsle.Updater.exe rejects invalid manifest signature before extraction",
            "target untouched and no stage/backup directory created",
        ],
        "evidence": {"log": log[-1500:]},
    }


SCENARIOS = [
    ("561_in_app", scenario_561_in_app_upgrade),
    ("560_old_updater", scenario_560_old_updater_upgrade),
    ("downgrade_check", scenario_downgrade_check_refused),
    ("562_synthetic", scenario_562_in_app_upgrade_synthetic),
    ("forced_downgrade", scenario_forced_downgrade),
    ("download_bad_sha", scenario_download_bad_sha),
    ("updater_bad_sha", scenario_updater_bad_sha),
    ("invalid_inventory", scenario_updater_invalid_inventory),
    ("launch_rollback", scenario_launch_failure_rollback),
    ("install_rollback", scenario_install_failure_rollback),
    ("reject_disallowed_host", scenario_reject_disallowed_host),
    ("reject_cleartext_non_loopback", scenario_reject_cleartext_non_loopback),
    ("reject_missing_manifest_sig", scenario_reject_missing_manifest_sig),
    ("reject_bad_manifest_sig", scenario_reject_bad_manifest_sig),
    ("updater_bad_manifest_sig", scenario_updater_rejects_bad_manifest_sig),
]


def main() -> int:
    parser = argparse.ArgumentParser()
    parser.add_argument("--only", action="append", default=[], help="scenario key to run (repeatable)")
    parser.add_argument("--scratch", type=Path, default=ROOT / "dist-test" / "update-tests" / "runs")
    parser.add_argument("--report", type=Path, default=ROOT / "publish" / "validation" / "update-matrix-report.json")
    args = parser.parse_args()

    selected = [(key, fn) for key, fn in SCENARIOS if not args.only or key in args.only]
    if not selected:
        parser.error("no matching scenarios")
    args.scratch.mkdir(parents=True, exist_ok=True)
    report = {
        "schema": "dotisle-update-matrix-v1",
        "version": VERSION,
        "startedUtc": time.strftime("%Y-%m-%dT%H:%M:%SZ", time.gmtime()),
        "scenarios": {},
    }
    for key, fn in selected:
        started = time.monotonic()
        entry = {"name": fn.__name__, "ok": False, "checks": [], "evidence": {}}
        try:
            result = fn(args.scratch)
            entry.update(result)
            entry["ok"] = True
            print(f"PASS {key}: {fn.__name__}", flush=True)
        except Exception as error:  # noqa: BLE001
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
