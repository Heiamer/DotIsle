#!/usr/bin/env python3
"""
Issue #122 进程级实机 E2E 验证脚本（Windows）：
拉起真实编译产物 LyricIsland.exe，通过命名管道查询与 GET /api/v1/state 同源的状态快照，验证：
1. 强制注入 GSMTC 不可用（DOTISLE_FORCE_GSMTC_UNAVAILABLE=1，模拟 REGDB_E_CLASSNOTREG / 0x80040154）且无播放器时：
   capabilities.gsmtc == False、capabilities.exclusiveAdapters == True、mediaMode == "live" (!= "unavailable")、
   mediaBackend != "Windows GSMTC"、isPlaying == False、title == ""、canSeek == False；
2. 强制 GSMTC 不可用 + 真实桌面播放器顶层窗口（foobar2000.exe）出现：
   - 空闲标题（"foobar2000"）被严格过滤（title == ""、isPlaying == False）；
   - 曲目标题（"周杰伦 - 晴天 [foobar2000]"）但无任何音频输出时，被识别为 title == "晴天" / artist == "周杰伦"，
     且 WASAPI 诚实判定 isPlaying == False、canSeek == False、position == 0、duration == 0（绝不伪造播放或进度）；
3. 正常启动（不注入故障）时：
   capabilities.gsmtc == True、capabilities.exclusiveAdapters == True、mediaBackend == "Windows GSMTC"、mediaMode == "live"，零回归。
"""

from __future__ import annotations

import argparse
import json
import os
import shutil
import subprocess
import sys
import tempfile
import time
from pathlib import Path
from typing import Any

if hasattr(sys.stdout, "reconfigure"):
    sys.stdout.reconfigure(encoding="utf-8", errors="replace")
if hasattr(sys.stderr, "reconfigure"):
    sys.stderr.reconfigure(encoding="utf-8", errors="replace")


def pipe_request(pipe_name: str, command: str, value: Any = None, timeout: float = 5.0) -> dict[str, Any]:
    pipe_path = rf"\\.\pipe\{pipe_name}"
    payload = (json.dumps({"version": 1, "command": command, "value": value}, ensure_ascii=False) + "\n").encode("utf-8")
    deadline = time.monotonic() + timeout
    last_err: Exception | None = None
    while time.monotonic() < deadline:
        try:
            with open(pipe_path, "r+b", buffering=0) as f:
                f.write(payload)
                raw = bytearray()
                while True:
                    chunk = f.read(4096)
                    if not chunk:
                        break
                    raw.extend(chunk)
                    if b"\n" in chunk:
                        break
                line = bytes(raw).split(b"\n", 1)[0].decode("utf-8", errors="replace")
                resp = json.loads(line)
                if not resp.get("success"):
                    raise RuntimeError(f"Pipe command '{command}' failed: {line}")
                return resp
        except OSError as exc:
            last_err = exc
            time.sleep(0.15)
    raise RuntimeError(f"Timed out talking to pipe {pipe_path}: {last_err}")


def prepare_data_dir(data_dir: Path) -> None:
    data_dir.mkdir(parents=True, exist_ok=True)
    (data_dir / "consent.json").write_text(
        json.dumps({"accepted": True, "acceptedAtUnix": 1700000000}, ensure_ascii=False),
        encoding="utf-8",
    )
    (data_dir / "settings.json").write_text(
        json.dumps({"GesturePracticeSeen": True, "GestureTutorialSeen": True}, ensure_ascii=False),
        encoding="utf-8",
    )


def wait_ready_state(pipe_name: str, timeout: float = 15.0) -> dict[str, Any]:
    deadline = time.monotonic() + timeout
    last_state: dict[str, Any] = {}
    while time.monotonic() < deadline:
        try:
            st = pipe_request(pipe_name, "state", timeout=2.0)
            last_state = st
            if st.get("mediaMode") != "starting":
                return st
        except Exception:
            pass
        time.sleep(0.2)
    raise RuntimeError(f"Timed out waiting for ready state; last={last_state}")


def stop_island(proc: subprocess.Popen[bytes], pipe_name: str) -> None:
    try:
        pipe_request(pipe_name, "exit", timeout=2.0)
    except Exception:
        pass
    try:
        proc.wait(timeout=6.0)
    except subprocess.TimeoutExpired:
        proc.terminate()
        try:
            proc.wait(timeout=3.0)
        except subprocess.TimeoutExpired:
            proc.kill()


def launch_island(
    runtime_dir: Path,
    data_dir: Path,
    pipe_name: str,
    extra_env: dict[str, str],
) -> subprocess.Popen[bytes]:
    exe = runtime_dir / "LyricIsland.exe"
    if not exe.is_file():
        raise FileNotFoundError(f"LyricIsland.exe not found in {runtime_dir}")
    prepare_data_dir(data_dir)
    env = os.environ.copy()
    env.pop("DOTISLE_POC_SOURCE", None)
    env.pop("DOTISLE_FORCE_GSMTC_UNAVAILABLE", None)
    env["LYRICISLAND_TEST_PIPE"] = pipe_name
    env["DOTISLE_POC_MEDIA"] = "1"
    env.update(extra_env)
    return subprocess.Popen(
        [str(exe), "--data-dir", str(data_dir)],
        cwd=str(runtime_dir),
        env=env,
        stdout=subprocess.PIPE,
        stderr=subprocess.PIPE,
    )


DUMMY_WINDOW_SCRIPT = r"""
import ctypes, sys, time
from ctypes import wintypes

user32 = ctypes.windll.user32
kernel32 = ctypes.windll.kernel32
title_file = sys.argv[1]
ready_file = sys.argv[2]

WNDPROCTYPE = ctypes.WINFUNCTYPE(ctypes.c_ssize_t, wintypes.HWND, wintypes.UINT, wintypes.WPARAM, wintypes.LPARAM)

@WNDPROCTYPE
def wndproc(hwnd, msg, wp, lp):
    if msg == 0x0002:
        user32.PostQuitMessage(0)
        return 0
    return user32.DefWindowProcW(hwnd, msg, wp, lp)

class WNDCLASSW(ctypes.Structure):
    _fields_ = [
        ("style", wintypes.UINT),
        ("lpfnWndProc", WNDPROCTYPE),
        ("cbClsExtra", ctypes.c_int),
        ("cbWndExtra", ctypes.c_int),
        ("hInstance", wintypes.HINSTANCE),
        ("hIcon", wintypes.HICON),
        ("hCursor", wintypes.HANDLE),
        ("hbrBackground", wintypes.HBRUSH),
        ("lpszMenuName", wintypes.LPCWSTR),
        ("lpszClassName", wintypes.LPCWSTR),
    ]

hinst = kernel32.GetModuleHandleW(None)
cls_name = "DotIsleIssue122DummyPlayer"
wc = WNDCLASSW()
wc.lpfnWndProc = wndproc
wc.hInstance = hinst
wc.lpszClassName = cls_name
user32.RegisterClassW(ctypes.byref(wc))

initial_title = open(title_file, "r", encoding="utf-8").read().strip()
hwnd = user32.CreateWindowExW(
    0, cls_name, initial_title,
    0x00CF0000 | 0x10000000,  # WS_OVERLAPPEDWINDOW | WS_VISIBLE
    80, 80, 320, 180,
    None, None, hinst, None,
)
user32.ShowWindow(hwnd, 5)
user32.UpdateWindow(hwnd)
open(ready_file, "w", encoding="utf-8").write("ready")

msg = wintypes.MSG()
last_title = initial_title
deadline = time.monotonic() + 45.0
while time.monotonic() < deadline:
    while user32.PeekMessageW(ctypes.byref(msg), None, 0, 0, 1):
        user32.TranslateMessage(ctypes.byref(msg))
        user32.DispatchMessageW(ctypes.byref(msg))
    try:
        cur = open(title_file, "r", encoding="utf-8").read().strip()
        if cur == "__EXIT__":
            break
        if cur != last_title:
            user32.SetWindowTextW(hwnd, cur)
            last_title = cur
    except OSError:
        pass
    time.sleep(0.05)

user32.DestroyWindow(hwnd)
"""


def spawn_silent_foobar_window(tmp_root: Path, initial_title: str) -> tuple[subprocess.Popen[bytes], Path]:
    fake_dir = tmp_root / "fake_player"
    fake_dir.mkdir(parents=True, exist_ok=True)
    fake_exe = fake_dir / "foobar2000.exe"
    shutil.copy2(sys.executable, fake_exe)
    title_file = fake_dir / "title.txt"
    ready_file = fake_dir / "ready.txt"
    title_file.write_text(initial_title, encoding="utf-8")

    py_dir = str(Path(sys.executable).resolve().parent)
    env = os.environ.copy()
    env["PYTHONHOME"] = py_dir
    env["PATH"] = py_dir + os.pathsep + env.get("PATH", "")

    proc = subprocess.Popen(
        [str(fake_exe), "-c", DUMMY_WINDOW_SCRIPT, str(title_file), str(ready_file)],
        cwd=str(fake_dir),
        env=env,
        stdout=subprocess.PIPE,
        stderr=subprocess.PIPE,
    )
    deadline = time.monotonic() + 10.0
    while time.monotonic() < deadline:
        if ready_file.is_file():
            return proc, title_file
        if proc.poll() is not None:
            out, err = proc.communicate(timeout=2)
            raise RuntimeError(f"Dummy foobar2000 window exited early ({proc.returncode}): {out!r} {err!r}")
        time.sleep(0.1)
    proc.terminate()
    raise RuntimeError("Timed out waiting for dummy foobar2000 window")


def assert_eq(actual: Any, expected: Any, label: str) -> None:
    if actual != expected:
        raise AssertionError(f"{label}: expected {expected!r}, got {actual!r}")


def main() -> int:
    parser = argparse.ArgumentParser(description="Issue #122 real-process E2E verification")
    parser.add_argument("--runtime", type=Path, required=True, help="Directory containing LyricIsland.exe and dotisle_core.dll")
    parser.add_argument("--report", type=Path, default=None, help="Optional JSON report output path")
    args = parser.parse_args()

    if os.name != "nt":
        print("This E2E script requires Windows.", file=sys.stderr)
        return 2

    results: dict[str, Any] = {"ok": True, "scenarios": []}
    pid = os.getpid()

    with tempfile.TemporaryDirectory(prefix="dotisle-issue122-e2e-") as tmp:
        tmp_root = Path(tmp)

        # 场景 1：强制 GSMTC 不可用（模拟精简镜像 REGDB_E_CLASSNOTREG），无播放器运行
        pipe1 = f"LyricIsland.Settings.test.issue122.s1.{pid}"
        proc1 = launch_island(args.runtime, tmp_root / "data1", pipe1, {"DOTISLE_FORCE_GSMTC_UNAVAILABLE": "1"})
        try:
            st1 = wait_ready_state(pipe1)
            caps1 = st1.get("capabilities", {})
            assert_eq(caps1.get("gsmtc"), False, "S1 capabilities.gsmtc")
            assert_eq(caps1.get("exclusiveAdapters"), True, "S1 capabilities.exclusiveAdapters")
            assert_eq(st1.get("mediaMode"), "live", "S1 mediaMode")
            if st1.get("mediaBackend") == "Windows GSMTC":
                raise AssertionError(f"S1 mediaBackend should be fallback, got {st1.get('mediaBackend')!r}")
            assert_eq(st1.get("isPlaying"), False, "S1 isPlaying")
            assert_eq(st1.get("title"), "", "S1 title")
            assert_eq(st1.get("canSeek"), False, "S1 canSeek")
            results["scenarios"].append({
                "name": "forced_gsmtc_unavailable_standby",
                "passed": True,
                "mediaMode": st1.get("mediaMode"),
                "mediaBackend": st1.get("mediaBackend"),
                "capabilities": caps1,
                "isPlaying": st1.get("isPlaying"),
                "title": st1.get("title"),
                "canSeek": st1.get("canSeek"),
            })
            print("[PASS] Scenario 1: Forced GSMTC unavailable standby verified")
        finally:
            stop_island(proc1, pipe1)

        # 场景 2：强制 GSMTC 不可用 + 模拟桌面播放器窗口（空闲标题过滤 + 无音频输出时不伪造 playing=true）
        pipe2 = f"LyricIsland.Settings.test.issue122.s2.{pid}"
        dummy_proc, title_file = spawn_silent_foobar_window(tmp_root, "foobar2000")
        proc2 = launch_island(args.runtime, tmp_root / "data2", pipe2, {"DOTISLE_FORCE_GSMTC_UNAVAILABLE": "1"})
        try:
            st2_idle = wait_ready_state(pipe2)
            time.sleep(0.8)
            st2_idle = pipe_request(pipe2, "state")
            assert_eq(st2_idle.get("mediaMode"), "live", "S2-idle mediaMode")
            assert_eq(st2_idle.get("title"), "", "S2-idle title (must filter idle title)")
            assert_eq(st2_idle.get("isPlaying"), False, "S2-idle isPlaying")

            # 切换窗口标题为真实曲目，但无任何音频输出
            title_file.write_text("周杰伦 - 晴天 [foobar2000]", encoding="utf-8")
            st2_track: dict[str, Any] = {}
            deadline = time.monotonic() + 10.0
            while time.monotonic() < deadline:
                st2_track = pipe_request(pipe2, "state")
                if st2_track.get("title") == "晴天":
                    break
                time.sleep(0.25)

            caps2 = st2_track.get("capabilities", {})
            assert_eq(caps2.get("gsmtc"), False, "S2-track capabilities.gsmtc")
            assert_eq(caps2.get("exclusiveAdapters"), True, "S2-track capabilities.exclusiveAdapters")
            assert_eq(st2_track.get("mediaMode"), "live", "S2-track mediaMode")
            assert_eq(st2_track.get("title"), "晴天", "S2-track title")
            assert_eq(st2_track.get("artist"), "周杰伦", "S2-track artist")
            assert_eq(st2_track.get("isPlaying"), False, "S2-track isPlaying (must NOT fake true without audio)")
            assert_eq(st2_track.get("canSeek"), False, "S2-track canSeek (must NOT fake true)")
            assert_eq(st2_track.get("position"), 0, "S2-track position (must NOT fake ticking)")
            assert_eq(st2_track.get("duration"), 0, "S2-track duration")

            results["scenarios"].append({
                "name": "silent_desktop_player_window_no_fake_playing",
                "passed": True,
                "idleFiltered": True,
                "mediaMode": st2_track.get("mediaMode"),
                "mediaBackend": st2_track.get("mediaBackend"),
                "title": st2_track.get("title"),
                "artist": st2_track.get("artist"),
                "isPlaying": st2_track.get("isPlaying"),
                "canSeek": st2_track.get("canSeek"),
                "position": st2_track.get("position"),
                "duration": st2_track.get("duration"),
            })
            print("[PASS] Scenario 2: Silent desktop player window verified (idle filtered, isPlaying=False, canSeek=False)")
        finally:
            stop_island(proc2, pipe2)
            try:
                title_file.write_text("__EXIT__", encoding="utf-8")
                dummy_proc.wait(timeout=3.0)
            except Exception:
                dummy_proc.terminate()

        # 场景 3：正常启动（不注入故障），验证 GSMTC 正常路径零回归
        pipe3 = f"LyricIsland.Settings.test.issue122.s3.{pid}"
        proc3 = launch_island(args.runtime, tmp_root / "data3", pipe3, {})
        try:
            st3 = wait_ready_state(pipe3)
            caps3 = st3.get("capabilities", {})
            assert_eq(caps3.get("gsmtc"), True, "S3 capabilities.gsmtc")
            assert_eq(caps3.get("exclusiveAdapters"), True, "S3 capabilities.exclusiveAdapters")
            assert_eq(st3.get("mediaMode"), "live", "S3 mediaMode")
            assert_eq(st3.get("mediaBackend"), "Windows GSMTC", "S3 mediaBackend")
            results["scenarios"].append({
                "name": "normal_gsmtc_path_zero_regression",
                "passed": True,
                "mediaMode": st3.get("mediaMode"),
                "mediaBackend": st3.get("mediaBackend"),
                "capabilities": caps3,
            })
            print("[PASS] Scenario 3: Normal GSMTC startup zero-regression verified")
        finally:
            stop_island(proc3, pipe3)

    if args.report:
        args.report.parent.mkdir(parents=True, exist_ok=True)
        args.report.write_text(json.dumps(results, ensure_ascii=False, indent=2), encoding="utf-8")

    print("ALL ISSUE #122 E2E SCENARIOS PASSED (3/3)")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
