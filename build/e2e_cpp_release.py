#!/usr/bin/env python3
"""
点屿 DotIsle（C++23 原生内核 + MyGo 控制中心 LyricIsland.Center.exe）全链路发布 E2E 验收脚本。

验收覆盖：
1. 源码与着色器锁：核对 CMakeLists.txt 版本、git HEAD、crystal.hlsl 锁定 SHA-256；
2. 运行时包内零污染：严格校验仅含 5 个正式二进制（含默认 MyGo 控制中心 LyricIsland.Center.exe），显式拒绝已废弃旧控制中心 / island_poc.exe / 旧 Rust DLL / 私有用户数据；
3. 原生模块与控制中心实加载：运行 LyricIsland.exe --module-check、LyricIsland.Center.exe --check-renderer-build 与无头 --lyrics-worker JSON-RPC 探针，ctypes 实加载 dotisle_desktop.dll 核验 7 个导出符号；
4. 隔离便携实跑探针（--live-smoke / --process-e2e-only）：在独立临时目录覆盖全新零配置 / 旧配置迁移 / 损坏配置三态拉起 LyricIsland.exe（并校验 LyricIsland.Center.exe --lyrics-worker 退出码），验证进程存活且无崩溃后优雅退出；
5. 归档与 SHA-256 清单核对：校验 DotIsle-<v>-SHA256.txt / LyricIsland-<v>-SHA256.txt 与本地产物字节级一致；
6. 三源镜像匿名回验（--public github gitcode gitee）：匿名查询各平台 Release API 并验证附件下载哈希。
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
import time
import urllib.error
import urllib.parse
import urllib.request
import zipfile
from datetime import datetime, timezone
from pathlib import Path
from typing import Any

_BUILD_DIR = str(Path(__file__).resolve().parent)
if _BUILD_DIR not in sys.path:
    sys.path.insert(0, _BUILD_DIR)
import sign_manifest  # noqa: E402

# 锁定的 crystal.hlsl SHA-256（严禁修改）
CRYSTAL_HLSL_SHA256 = "2D0DC9B2387C940DF35F32347C308656CE0D9F73C07CB6891137B86D896C82F3"

# 正式交付包允许且必需的 5 个二进制文件（含默认 MyGo 控制中心与 --lyrics-worker）
REQUIRED_BINARIES = {
    "LyricIsland.exe",
    "LyricIsland.Center.exe",
    "DotIsle.Updater.exe",
    "dotisle_core.dll",
    "dotisle_desktop.dll",
}

# 禁止出现的旧架构、已废弃控制中心或调试残留文件名（小写匹配）
FORBIDDEN_BINARIES = {
    "dotisle.center.native.exe",
    "island_poc.exe",
    "lyricisland.settings.exe",
    "lyricisland.updater.exe",
    "dotisle_settings.dll",
    "e_sqlite3.dll",
}

# dotisle_desktop.dll 必须导出的 7 个 C ABI 符号
REQUIRED_DESKTOP_EXPORTS = [
    "dotisle_desktop_run",
    "dotisle_desktop_snapshot",
    "dotisle_desktop_stop",
    "dotisle_desktop_layout",
    "dotisle_desktop_verify",
    "dotisle_desktop_abi",
    "dotisle_desktop_preview",
]

REQUIRED_RUNTIME_PATHS = [
    "Portable.json",
    "LICENSE",
    "THIRD-PARTY-NOTICES.md",
    "Assets/UpdateSources.json",
    "Assets/DotIsle-Tray.ico",
    "Assets/Fonts/NotoSansSC.ttf",
    "Assets/Locales/zh-CN.json",
    "Assets/Locales/en-US.json",
    "Assets/Sponsor/wechat-qr.png",
    "Assets/Sponsor/alipay-qr.png",
    "licenses",
]


def sha256_file(path: Path) -> str:
    h = hashlib.sha256()
    with path.open("rb") as f:
        for chunk in iter(lambda: f.read(1024 * 1024), b""):
            h.update(chunk)
    return h.hexdigest().upper()


def parse_sha256_manifest(path: Path) -> dict[str, str]:
    entries: dict[str, str] = {}
    for raw in path.read_text(encoding="utf-8", errors="replace").splitlines():
        line = raw.strip()
        if not line:
            continue
        m = re.match(r"^([0-9a-fA-F]{64})\s+\*?(.+)$", line)
        if m:
            entries[m.group(2).strip()] = m.group(1).upper()
    return entries


def check_source_gate(repo: Path, version: str) -> dict[str, Any]:
    res: dict[str, Any] = {"ok": True, "errors": []}
    cmake = repo / "Cpp" / "island-core" / "CMakeLists.txt"
    if not cmake.is_file():
        res["ok"] = False
        res["errors"].append(f"缺少 CMakeLists.txt: {cmake}")
    else:
        txt = cmake.read_text(encoding="utf-8", errors="replace")
        m = re.search(r"project\(\s*island_core\s+VERSION\s+([0-9]+\.[0-9]+\.[0-9]+)", txt)
        cmake_ver = m.group(1) if m else ""
        res["cmake_version"] = cmake_ver
        base_ver = version.split("-")[0]
        if cmake_ver != base_ver:
            res["ok"] = False
            res["errors"].append(f"CMakeLists.txt 版本 ({cmake_ver}) 与目标版本 ({base_ver}) 不一致")

    shader = repo / "Cpp" / "island-core" / "shaders" / "crystal.hlsl"
    if not shader.is_file():
        res["ok"] = False
        res["errors"].append(f"缺少着色器: {shader}")
    else:
        digest = sha256_file(shader)
        res["crystal_hlsl_sha256"] = digest
        if digest != CRYSTAL_HLSL_SHA256:
            res["ok"] = False
            res["errors"].append(f"crystal.hlsl 哈希不匹配: 实际 {digest} != 锁定 {CRYSTAL_HLSL_SHA256}")

    checker = repo / "tools" / "check_locales.py"
    if checker.is_file():
        proc = subprocess.run([sys.executable, str(checker)], cwd=repo, capture_output=True, text=True)
        res["locale_check_ok"] = proc.returncode == 0
        if proc.returncode != 0:
            res["ok"] = False
            detail = (proc.stderr or proc.stdout).strip()
            res["errors"].append(f"本地化语言包校验失败: {detail}")

    try:
        head = subprocess.check_output(["git", "rev-parse", "HEAD"], cwd=repo, text=True).strip()
        status = subprocess.check_output(["git", "status", "--short"], cwd=repo, text=True).strip()
        res["git_head"] = head
        res["git_dirty"] = bool(status)
    except Exception as exc:
        res["git_warning"] = str(exc)

    return res


def check_center_lyrics_worker(center_exe: Path, *, timeout: float = 10.0) -> dict[str, Any]:
    """校验 LyricIsland.Center.exe --lyrics-worker 无头 JSON-RPC 协议（ping + taskbar-plan + EOF 优雅退出）。"""
    res: dict[str, Any] = {"ok": True, "errors": [], "replies": []}
    requests = [
        {"ID": 1, "Version": 1, "Op": "ping", "TimeoutMS": 2000},
        {"ID": 2, "Version": 1, "Op": "taskbar-plan", "Title": "Afterglow", "Artist": "DotIsle", "TimeoutMS": 2000},
    ]
    by_id: dict[int, dict[str, Any]] = {}
    try:
        proc = subprocess.Popen(
            [str(center_exe), "--lyrics-worker"],
            cwd=center_exe.parent,
            stdin=subprocess.PIPE,
            stdout=subprocess.PIPE,
            stderr=subprocess.PIPE,
            text=True,
            encoding="utf-8",
        )
    except Exception as exc:
        return {"ok": False, "errors": [f"执行 --lyrics-worker 失败: {exc}"], "replies": []}

    stderr_text = ""
    try:
        assert proc.stdin is not None and proc.stdout is not None
        for req in requests:
            proc.stdin.write(json.dumps(req) + "\n")
            proc.stdin.flush()
            line = proc.stdout.readline().strip()
            if not line:
                continue
            try:
                obj = json.loads(line)
            except json.JSONDecodeError as exc:
                res["ok"] = False
                res["errors"].append(f"--lyrics-worker 返回非 JSON 行: {line!r} ({exc})")
                continue
            res["replies"].append(obj)
            if isinstance(obj, dict) and isinstance(obj.get("ID"), int):
                by_id[obj["ID"]] = obj
        proc.stdin.close()
        proc.stdin = None
        _, stderr_text = proc.communicate(timeout=timeout)
    except Exception as exc:
        proc.kill()
        return {"ok": False, "errors": [f"执行 --lyrics-worker 失败: {exc}"], "replies": res["replies"]}

    res["exit_code"] = proc.returncode
    if proc.returncode != 0:
        res["ok"] = False
        res["errors"].append(
            f"LyricIsland.Center.exe --lyrics-worker 退出码非零 ({proc.returncode}): {stderr_text.strip()}"
        )

    for expected_id in (1, 2):
        reply = by_id.get(expected_id)
        if reply is None:
            res["ok"] = False
            res["errors"].append(f"--lyrics-worker 缺少 ID={expected_id} 的响应")
        elif reply.get("Error"):
            res["ok"] = False
            res["errors"].append(f"--lyrics-worker ID={expected_id} 返回错误: {reply['Error']}")
    if 2 in by_id and not by_id[2].get("Hits"):
        res["ok"] = False
        res["errors"].append("--lyrics-worker taskbar-plan 未返回任何搜索变体")
    return res


def check_center_renderer_build(center_exe: Path, *, timeout: float = 10.0) -> dict[str, Any]:
    """校验 LyricIsland.Center.exe --check-renderer-build 确认已内置 MyGo 硬件渲染补丁。"""
    try:
        proc = subprocess.run(
            [str(center_exe), "--check-renderer-build"],
            cwd=center_exe.parent,
            capture_output=True,
            text=True,
            encoding="utf-8",
            timeout=timeout,
        )
    except Exception as exc:
        return {"ok": False, "errors": [f"执行 --check-renderer-build 失败: {exc}"]}

    ok = proc.returncode == 0 and "DOTISLE_HARDWARE_RENDERER=1" in proc.stdout
    errors: list[str] = []
    if not ok:
        errors.append(
            f"LyricIsland.Center.exe --check-renderer-build 失败 (exit={proc.returncode}, stdout={proc.stdout.strip()!r}, stderr={proc.stderr.strip()!r})"
        )
    return {"ok": ok, "exit_code": proc.returncode, "errors": errors}


def check_runtime_gate(runtime: Path) -> dict[str, Any]:
    res: dict[str, Any] = {"ok": True, "errors": [], "binaries": {}}
    if not runtime.is_dir():
        return {"ok": False, "errors": [f"运行时目录不存在: {runtime}"]}

    found_bins = {p.name for p in runtime.iterdir() if p.is_file() and p.suffix.lower() in {".exe", ".dll"}}
    missing = sorted(REQUIRED_BINARIES - found_bins)
    extra = sorted(found_bins - REQUIRED_BINARIES)
    forbidden = sorted(b for b in found_bins if b.lower() in FORBIDDEN_BINARIES)

    if missing:
        res["ok"] = False
        res["errors"].append(f"缺少正式二进制: {', '.join(missing)}")
    if forbidden:
        res["ok"] = False
        res["errors"].append(f"发现禁止的旧架构或调试二进制: {', '.join(forbidden)}")
    if extra:
        res["ok"] = False
        res["errors"].append(f"根目录存在非白名单二进制: {', '.join(extra)}")

    for name in sorted(REQUIRED_BINARIES & found_bins):
        p = runtime / name
        size = p.stat().st_size
        if size <= 0:
            res["ok"] = False
            res["errors"].append(f"二进制文件为空: {name}")
        res["binaries"][name] = {"size": size, "sha256": sha256_file(p)}

    for rel in REQUIRED_RUNTIME_PATHS:
        target = runtime / rel
        if not target.exists():
            res["ok"] = False
            res["errors"].append(f"缺少必需随包资源: {rel}")

    # 校验私有用户数据未泄漏进运行时目录
    data_dir = runtime / "Data"
    if data_dir.is_dir():
        leaked = [
            str(p.relative_to(runtime))
            for p in data_dir.rglob("*")
            if p.is_file() and p.suffix.lower() in {".json", ".db", ".log", ".sqlite"}
        ]
        if leaked:
            res["ok"] = False
            res["errors"].append(f"检测到私有数据文件泄漏: {', '.join(leaked[:8])}")

    # 校验 --module-check
    launcher = runtime / "LyricIsland.exe"
    if launcher.is_file():
        proc = subprocess.run(
            [str(launcher), "--module-check"], cwd=runtime, capture_output=True, text=True, timeout=20
        )
        res["module_check_exit"] = proc.returncode
        if proc.returncode != 0:
            res["ok"] = False
            res["errors"].append(f"LyricIsland.exe --module-check 失败 (exit={proc.returncode}): {proc.stderr.strip()}")

    # 校验恢复后的 MyGo 控制中心（--check-renderer-build 与无头 --lyrics-worker）
    center_exe = runtime / "LyricIsland.Center.exe"
    if center_exe.is_file() and os.name == "nt":
        renderer_res = check_center_renderer_build(center_exe)
        res["center_renderer_check"] = renderer_res
        if not renderer_res["ok"]:
            res["ok"] = False
            res["errors"].extend(renderer_res["errors"])

        worker_res = check_center_lyrics_worker(center_exe)
        res["center_lyrics_worker"] = worker_res
        if not worker_res["ok"]:
            res["ok"] = False
            res["errors"].extend(worker_res["errors"])

    # 校验 dotisle_desktop.dll 导出全部 7 个 ABI 符号
    desktop_dll = runtime / "dotisle_desktop.dll"
    if desktop_dll.is_file() and os.name == "nt":
        try:
            os.add_dll_directory(str(runtime))
            lib = ctypes.WinDLL(str(desktop_dll))
            missing_syms = [sym for sym in REQUIRED_DESKTOP_EXPORTS if not hasattr(lib, sym)]
            res["desktop_exports_checked"] = len(REQUIRED_DESKTOP_EXPORTS)
            if missing_syms:
                res["ok"] = False
                res["errors"].append(f"dotisle_desktop.dll 缺少导出符号: {', '.join(missing_syms)}")
        except Exception as exc:
            res["ok"] = False
            res["errors"].append(f"加载 dotisle_desktop.dll 失败: {exc}")

    return res


THREE_STATE_CONFIGS: dict[str, str | None] = {
    "fresh": None,
    "legacy_migration": json.dumps(
        {
            "ControlCenterStartPage": "overview",
            "SettingsTheme": "System",
            "CapsuleCornerRadius": None,
            "LegacyCompatFlag": True,
        },
        ensure_ascii=False,
    ),
    "corrupted_config": '{"SettingsTheme": [corrupted-json',
}


_PIPE_KERNEL: Any = None


def _get_pipe_kernel() -> Any:
    """Lazily load Win32 kernel32 WaitNamedPipeW / PeekNamedPipe on Windows."""
    global _PIPE_KERNEL
    if _PIPE_KERNEL is None and os.name == "nt":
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


def _named_pipe_request(
    pipe_short: str,
    command: str,
    value: Any = None,
    *,
    connect_timeout: float = 8.0,
    read_timeout: float = 8.0,
) -> dict[str, Any]:
    """Send a version-1 JSON request over a Windows Named Pipe and return the parsed reply."""
    pipe_path = rf"\\.\pipe\{pipe_short}"
    payload = (json.dumps({"version": 1, "command": command, "value": value}, ensure_ascii=False) + "\n").encode(
        "utf-8"
    )
    kernel = _get_pipe_kernel()
    deadline = time.monotonic() + connect_timeout
    last_exc: Exception | None = None
    stream = None
    while time.monotonic() < deadline:
        if kernel is not None and not kernel.WaitNamedPipeW(pipe_path, 100):
            time.sleep(0.05)
            continue
        try:
            stream = open(pipe_path, "r+b", buffering=0)
            break
        except OSError as exc:
            last_exc = exc
            time.sleep(0.05)

    if stream is None:
        raise TimeoutError(f"连接 Named Pipe {pipe_short} 超时 ({command}): {last_exc}")

    # Retry only connection establishment; never replay a mutation after write.
    with stream:
        stream.write(payload)
        buf = bytearray()
        read_deadline = time.monotonic() + read_timeout
        if kernel is not None:
            import msvcrt

            handle = msvcrt.get_osfhandle(stream.fileno())
            while time.monotonic() < read_deadline:
                available = ctypes.c_ulong()
                if not kernel.PeekNamedPipe(handle, None, 0, None, ctypes.byref(available), None):
                    err = ctypes.get_last_error()
                    if err in (109, 232, 233):
                        break
                    raise OSError(err, f"PeekNamedPipe 失败 ({pipe_short}, {command}): winerr={err}")
                if available.value:
                    chunk = stream.read(min(available.value, 65536))
                    if not chunk:
                        break
                    buf.extend(chunk)
                    if b"\n" in buf:
                        break
                else:
                    time.sleep(0.005)
            else:
                if b"\n" not in buf:
                    raise TimeoutError(f"等待 Named Pipe {pipe_short} 响应超时 ({command})")
        else:
            while True:
                chunk = stream.read(4096)
                if not chunk:
                    break
                buf.extend(chunk)
                if b"\n" in buf:
                    break
        line = bytes(buf).split(b"\n", 1)[0].decode("utf-8", errors="replace").strip()
        if not line:
            raise RuntimeError(f"Named Pipe {pipe_short} 返回空响应 ({command})")
        return json.loads(line)


def _seed_isolated_consent(data_dir: Path, version: str = "5.6.3") -> None:
    data_dir.mkdir(parents=True, exist_ok=True)
    consent = {
        "appVersion": version,
        "revision": "2026-11-17.1",
        "sha256": "e2e",
        "accepted": True,
        "acceptedAtUnix": int(time.time()),
    }
    (data_dir / "consent.json").write_text(json.dumps(consent, indent=2) + "\n", encoding="utf-8")


def _run_island_state_smoke(runtime: Path, state_name: str, settings_payload: str | None) -> dict[str, Any]:
    state_res: dict[str, Any] = {"ok": True, "state": state_name, "errors": []}
    with tempfile.TemporaryDirectory(prefix=f"dotisle-e2e-{state_name}-") as tmp:
        isolated = Path(tmp) / "DotIsle"
        shutil.copytree(runtime, isolated)
        portable_marker = isolated / "Portable.json"
        if not portable_marker.exists():
            portable_marker.write_text('{"portable": true}\n', encoding="utf-8")
        data_dir = isolated / "Data"
        _seed_isolated_consent(data_dir)
        original_settings_bytes: bytes | None = None
        if settings_payload is not None:
            original_settings_bytes = settings_payload.encode("utf-8")
            (data_dir / "settings.json").write_bytes(original_settings_bytes)

        launcher = isolated / "LyricIsland.exe"
        if not launcher.is_file():
            return {"ok": False, "state": state_name, "errors": [f"缺少启动器: {launcher}"]}

        pipe_short = f"LyricIsland.Settings.test.cpp.e2e.{os.getpid()}.{state_name}"
        env = os.environ.copy()
        env["DOTISLE_POC_MEDIA"] = "0"
        env["DOTISLE_TEST_STORE"] = "1"
        env["DOTISLE_SKIP_STARTUP"] = "1"
        env["LYRICISLAND_NATIVE_DATA"] = str(data_dir)
        env["LYRICISLAND_TEST_PIPE"] = pipe_short

        proc = subprocess.Popen([str(launcher), "--startup", "--data-dir", str(data_dir)], cwd=isolated, env=env)
        try:
            time.sleep(2.0)
            code = proc.poll()
            if code is not None:
                state_res["ok"] = False
                state_res["errors"].append(f"[{state_name}] 隔离启动在 2.0s 内异常退出 (exit={code})")
            else:
                state_res["pid"] = proc.pid
                state_res["alive_after_sec"] = 2.0
                # Verify real Named Pipe IPC state + config write (or write-protection on corrupted config) + clean shutdown
                try:
                    state_reply = _named_pipe_request(pipe_short, "state", connect_timeout=8.0)
                    state_res["pipe_state_ok"] = bool(state_reply.get("success"))
                    if not state_reply.get("success"):
                        state_res["ok"] = False
                        state_res["errors"].append(f"[{state_name}] Named Pipe state 失败: {state_reply}")
                    else:
                        upd_reply = _named_pipe_request(
                            pipe_short,
                            "update",
                            {"key": "SettingsTheme", "value": "Dark"},
                            connect_timeout=5.0,
                        )
                        state_res["pipe_update_ok"] = bool(upd_reply.get("success"))
                        settings_file = data_dir / "settings.json"
                        if state_name == "corrupted_config":
                            # C++ Model::configure intentionally rejects writes when invalidSettings=true
                            # and preserves the corrupted settings.json byte-for-byte on disk.
                            write_rejected = not bool(upd_reply.get("success"))
                            bytes_preserved = (
                                settings_file.is_file()
                                and original_settings_bytes is not None
                                and settings_file.read_bytes() == original_settings_bytes
                            )
                            state_res["corrupted_write_protected"] = write_rejected and bytes_preserved
                            if not write_rejected:
                                state_res["ok"] = False
                                state_res["errors"].append(
                                    f"[{state_name}] 损坏配置状态下 Named Pipe update 应被拒绝保护原文件，实际返回: {upd_reply}"
                                )
                            if not bytes_preserved:
                                state_res["ok"] = False
                                state_res["errors"].append(
                                    f"[{state_name}] 损坏的 settings.json 未被原样保留（疑似被覆盖或删除）"
                                )
                        else:
                            if not upd_reply.get("success"):
                                state_res["ok"] = False
                                state_res["errors"].append(f"[{state_name}] Named Pipe update 失败: {upd_reply}")
                            elif not settings_file.is_file():
                                state_res["ok"] = False
                                state_res["errors"].append(f"[{state_name}] Named Pipe update 后未生成 settings.json")
                            else:
                                saved = json.loads(settings_file.read_text(encoding="utf-8-sig"))
                                if saved.get("SettingsTheme") != "Dark":
                                    state_res["ok"] = False
                                    state_res["errors"].append(
                                        f"[{state_name}] settings.json 未持久化 SettingsTheme=Dark: {saved.get('SettingsTheme')!r}"
                                    )
                        try:
                            _named_pipe_request(pipe_short, "prepareUpdateExit", connect_timeout=3.0)
                            proc.wait(timeout=8)
                            state_res["graceful_exit_code"] = proc.returncode
                        except Exception:
                            pass
                except Exception as exc:
                    state_res["ok"] = False
                    state_res["errors"].append(f"[{state_name}] Named Pipe 通信校验失败: {exc}")
        finally:
            if proc.poll() is None:
                proc.terminate()
                try:
                    proc.wait(timeout=5)
                except subprocess.TimeoutExpired:
                    proc.kill()
                    proc.wait(timeout=5)
            state_res["exit_code_after_stop"] = proc.returncode
    return state_res


def _run_island_and_center_pipe_smoke(runtime: Path) -> dict[str, Any]:
    """Co-launch real LyricIsland.exe + LyricIsland.Center.exe over a shared Named Pipe and verify round-trip + clean exit."""
    res: dict[str, Any] = {"ok": True, "errors": []}
    with tempfile.TemporaryDirectory(prefix="dotisle-e2e-coproc-") as tmp:
        isolated = Path(tmp) / "DotIsle"
        shutil.copytree(runtime, isolated)
        portable_marker = isolated / "Portable.json"
        if not portable_marker.exists():
            portable_marker.write_text('{"portable": true}\n', encoding="utf-8")
        data_dir = isolated / "Data"
        _seed_isolated_consent(data_dir)
        pipe_short = f"LyricIsland.Settings.test.cpp.coproc.{os.getpid()}"
        env = os.environ.copy()
        env["DOTISLE_POC_MEDIA"] = "0"
        env["DOTISLE_TEST_STORE"] = "1"
        env["DOTISLE_SKIP_STARTUP"] = "1"
        env["LYRICISLAND_NATIVE_DATA"] = str(data_dir)
        env["LYRICISLAND_TEST_PIPE"] = pipe_short

        island_proc = subprocess.Popen(
            [str(isolated / "LyricIsland.exe"), "--startup", "--data-dir", str(data_dir)],
            cwd=isolated,
            env=env,
        )
        center_proc: subprocess.Popen[Any] | None = None
        try:
            state_reply = _named_pipe_request(pipe_short, "state", connect_timeout=10.0)
            if not state_reply.get("success"):
                return {"ok": False, "errors": [f"co-proc LyricIsland.exe state 失败: {state_reply}"]}

            center_proc = subprocess.Popen(
                [
                    str(isolated / "LyricIsland.Center.exe"),
                    "--warm",
                    "--data-dir",
                    str(data_dir),
                    "--page=calendar-sync",
                ],
                cwd=isolated,
                env=env,
            )
            ep_path = data_dir / "api-endpoint.json"
            ep: dict[str, Any] = {}
            deadline = time.monotonic() + 15.0
            while time.monotonic() < deadline:
                if center_proc.poll() is not None:
                    res["ok"] = False
                    res["errors"].append(f"LyricIsland.Center.exe 提前退出 (exit={center_proc.returncode})")
                    break
                if ep_path.is_file():
                    try:
                        parsed = json.loads(ep_path.read_text(encoding="utf-8"))
                        if parsed.get("baseUrl") and parsed.get("token"):
                            ep = parsed
                            break
                    except Exception:
                        pass
                time.sleep(0.1)

            if res["ok"] and not ep:
                res["ok"] = False
                res["errors"].append("等待 LyricIsland.Center.exe 发布 api-endpoint.json 超时")
            elif res["ok"]:
                req = urllib.request.Request(
                    f"{ep['baseUrl']}/api/v1/state",
                    headers={"Authorization": f"Bearer {ep['token']}"},
                )
                with urllib.request.urlopen(req, timeout=5) as resp:
                    if resp.status != 200:
                        res["ok"] = False
                        res["errors"].append(f"GET /api/v1/state HTTP {resp.status}")
                    else:
                        body = json.loads(resp.read().decode("utf-8"))
                        res["center_api_state_ok"] = bool(body.get("success", True))

            try:
                _named_pipe_request(pipe_short, "prepareUpdateExit", connect_timeout=3.0)
                island_proc.wait(timeout=8)
            except Exception:
                pass
            if center_proc is not None:
                try:
                    center_proc.wait(timeout=10)
                    res["center_exit_code"] = center_proc.returncode
                    if center_proc.returncode != 0:
                        res["ok"] = False
                        res["errors"].append(f"LyricIsland.Center.exe 退出码非零 ({center_proc.returncode})")
                except subprocess.TimeoutExpired:
                    res["ok"] = False
                    res["errors"].append("LyricIsland.Center.exe 未随 LyricIsland.exe 优雅退出")
        except Exception as exc:
            res["ok"] = False
            res["errors"].append(f"LyricIsland.exe + LyricIsland.Center.exe 联调失败: {exc}")
        finally:
            for proc in (center_proc, island_proc):
                if proc is not None and proc.poll() is None:
                    proc.terminate()
                    try:
                        proc.wait(timeout=5)
                    except subprocess.TimeoutExpired:
                        proc.kill()
                        proc.wait(timeout=5)
    return res


def _is_windows() -> bool:
    return os.name == "nt"


def run_live_smoke(runtime: Path) -> dict[str, Any]:
    res: dict[str, Any] = {"ok": True, "errors": [], "states": {}}
    if not _is_windows():
        return {"ok": True, "skipped": "non-windows", "states": {}}

    # 1. Verify no DotIsle.Center.Native.exe residual in runtime before launching
    forbidden_native = runtime / "DotIsle.Center.Native.exe"
    if forbidden_native.exists():
        res["ok"] = False
        res["errors"].append(f"运行时目录存在已废弃的 DotIsle.Center.Native.exe 残留: {forbidden_native}")
        return res

    # 2. Verify LyricIsland.exe --module-check
    launcher = runtime / "LyricIsland.exe"
    if not launcher.is_file():
        res["ok"] = False
        res["errors"].append(f"缺少 LyricIsland.exe: {launcher}")
        return res
    mod_proc = subprocess.run(
        [str(launcher), "--module-check"], cwd=runtime, capture_output=True, text=True, timeout=20
    )
    res["module_check_exit"] = mod_proc.returncode
    if mod_proc.returncode != 0:
        res["ok"] = False
        res["errors"].append(f"LyricIsland.exe --module-check 失败 (exit={mod_proc.returncode})")

    # 3. Three-state isolated launch checks: fresh / legacy_migration / corrupted_config
    for state_name, payload in THREE_STATE_CONFIGS.items():
        st = _run_island_state_smoke(runtime, state_name, payload)
        res["states"][state_name] = st
        if not st["ok"]:
            res["ok"] = False
            res["errors"].extend(st["errors"])

    # 4. If LyricIsland.Center.exe is present, verify renderer build, real --lyrics-worker JSON-RPC,
    #    and real LyricIsland.exe + LyricIsland.Center.exe Named Pipe co-process round-trip.
    center_exe = runtime / "LyricIsland.Center.exe"
    if center_exe.is_file():
        renderer_res = check_center_renderer_build(center_exe)
        res["center_renderer_check"] = renderer_res
        if not renderer_res["ok"]:
            res["ok"] = False
            res["errors"].extend(renderer_res["errors"])

        worker_res = check_center_lyrics_worker(center_exe)
        res["center_lyrics_worker"] = worker_res
        res["center_lyrics_worker_exit"] = worker_res.get("exit_code", 0 if worker_res["ok"] else 1)
        if not worker_res["ok"]:
            res["ok"] = False
            res["errors"].extend(worker_res["errors"])

        coproc_res = _run_island_and_center_pipe_smoke(runtime)
        res["center_island_coproc"] = coproc_res
        if not coproc_res["ok"]:
            res["ok"] = False
            res["errors"].extend(coproc_res["errors"])

    return res


def generate_runtime_inventory(runtime: Path, version: str) -> Path:
    """生成兼容旧版 5.5.6 更新器与新版校验的 Assets/RuntimeFiles.json。"""
    inv_rel = "Assets/RuntimeFiles.json"
    inv_path = runtime / inv_rel
    inv_path.parent.mkdir(parents=True, exist_ok=True)
    files: dict[str, str] = {}
    for p in sorted(runtime.rglob("*")):
        if not p.is_file():
            continue
        rel = p.relative_to(runtime).as_posix()
        first = rel.split("/")[0].lower()
        if rel == inv_rel or first in {"data", "logs", "cache"}:
            continue
        if rel.lower() in {"installed.json", "modulestate.json", "otainstall.json", "settings.json"}:
            continue
        files[rel] = sha256_file(p).lower()
    payload = {
        "schemaVersion": 1,
        "product": "DotIsle",
        "version": version,
        "files": files,
    }
    inv_path.write_text(json.dumps(payload, ensure_ascii=False, indent=2) + "\n", encoding="utf-8")
    return inv_path


def check_assets_gate(
    assets: Path,
    version: str,
    repo: Path | None = None,
    *,
    allow_ephemeral_sig: bool = False,
    pinned_header: Path | None = None,
) -> dict[str, Any]:
    res: dict[str, Any] = {"ok": True, "errors": [], "manifests": {}, "signatures": {}}
    if not assets.is_dir():
        return {"ok": False, "errors": [f"发布目录不存在: {assets}"]}

    repo_root = repo.resolve() if repo is not None else Path(__file__).resolve().parents[1]
    header_path = pinned_header if pinned_header is not None else repo_root / sign_manifest.DEFAULT_PINNED_HEADER
    pinned_keys: list[tuple[str, str]] | None = None
    pinned_load_error = ""

    def ensure_pinned_keys() -> list[tuple[str, str]] | None:
        nonlocal pinned_keys, pinned_load_error
        if pinned_keys is not None or pinned_load_error:
            return pinned_keys
        try:
            pinned_keys = sign_manifest.load_pinned_keys_from_header(header_path)
        except Exception as exc:
            pinned_load_error = f"加载固定公钥失败 ({header_path}): {exc}"
        return pinned_keys

    for manifest_name in [f"DotIsle-{version}-SHA256.txt", f"LyricIsland-{version}-SHA256.txt"]:
        mf = assets / manifest_name
        if not mf.is_file():
            res["ok"] = False
            res["errors"].append(f"缺少必需的 SHA-256 清单文件: {manifest_name}")
            continue
        parsed = parse_sha256_manifest(mf)
        res["manifests"][manifest_name] = len(parsed)
        for fname, expected in parsed.items():
            fp = assets / fname
            if not fp.is_file():
                res["ok"] = False
                res["errors"].append(f"{manifest_name} 引用的文件缺失: {fname}")
                continue
            actual = sha256_file(fp)
            if actual != expected:
                res["ok"] = False
                res["errors"].append(f"{fname} 哈希不匹配: 清单 {expected} != 实际 {actual}")

        sig_name = f"{manifest_name}.sig"
        sig_path = assets / sig_name
        if not sig_path.is_file():
            res["ok"] = False
            res["errors"].append(f"缺少必需的清单签名文件: {sig_name}")
            res["signatures"][sig_name] = {"ok": False, "error": "missing"}
            continue
        try:
            sig_text = sig_path.read_text(encoding="ascii")
            sig_key_id, _ = sign_manifest.parse_detached_signature(sig_text)
        except Exception as exc:
            res["ok"] = False
            res["errors"].append(f"清单签名格式无效 ({sig_name}): {exc}")
            res["signatures"][sig_name] = {"ok": False, "error": str(exc)}
            continue

        if sig_key_id == sign_manifest.EPHEMERAL_KEY_ID:
            if allow_ephemeral_sig:
                res["signatures"][sig_name] = {
                    "ok": True,
                    "key_id": sig_key_id,
                    "ephemeral_allowed": True,
                }
            else:
                res["ok"] = False
                res["errors"].append(f"严格模式拒绝临时签名 ({sig_name}, key={sig_key_id})")
                res["signatures"][sig_name] = {"ok": False, "key_id": sig_key_id, "error": "ephemeral rejected"}
            continue

        keys = ensure_pinned_keys()
        if not keys:
            res["ok"] = False
            res["errors"].append(pinned_load_error or "未找到可用的固定公钥")
            res["signatures"][sig_name] = {"ok": False, "key_id": sig_key_id, "error": pinned_load_error}
            continue
        sig_ok, matched_key_id, sig_err = sign_manifest.verify_manifest_bytes_pinned(
            mf.read_bytes(), sig_text, keys, reject_ephemeral=True
        )
        if not sig_ok:
            res["ok"] = False
            res["errors"].append(f"清单签名校验失败 ({sig_name}): {sig_err}")
            res["signatures"][sig_name] = {"ok": False, "key_id": sig_key_id, "error": sig_err}
        else:
            res["signatures"][sig_name] = {
                "ok": True,
                "key_id": sig_key_id,
                "matched_pinned_key": matched_key_id,
            }

    compat_zip = assets / f"LyricIsland-{version}-Portable.zip"
    if compat_zip.is_file():
        with zipfile.ZipFile(compat_zip, "r") as zf:
            file_entries = [n for n in zf.namelist() if not n.endswith("/")]
            top_dirs = {n.split("/")[0] for n in file_entries if "/" in n}
            root_files = [n for n in file_entries if "/" not in n]
            if root_files or len(top_dirs) != 1:
                res["ok"] = False
                res["errors"].append(
                    f"{compat_zip.name} 必须包含唯一顶层目录（兼容旧版 5.5.6 OTA），实际 top_dirs={sorted(top_dirs)}, root_files={root_files[:3]}"
                )
            else:
                prefix = next(iter(top_dirs)) + "/"
                inv_entry = prefix + "Assets/RuntimeFiles.json"
                if inv_entry not in zf.namelist():
                    res["ok"] = False
                    res["errors"].append(f"{compat_zip.name} 缺少 {inv_entry}（旧版 5.5.6 OTA 必检清单）")
                else:
                    inv = json.loads(zf.read(inv_entry).decode("utf-8"))
                    if (
                        inv.get("schemaVersion") != 1
                        or inv.get("product") != "DotIsle"
                        or inv.get("version") != version
                    ):
                        res["ok"] = False
                        res["errors"].append(f"{compat_zip.name} 的 RuntimeFiles.json 元数据不匹配")
                    declared = inv.get("files", {})
                    actual_rels = {n[len(prefix) :] for n in file_entries if n.startswith(prefix) and n != inv_entry}
                    if set(declared.keys()) != actual_rels:
                        res["ok"] = False
                        res["errors"].append(f"{compat_zip.name} 文件列表与 RuntimeFiles.json 不一致")
            names = {Path(n).name for n in file_entries}
            missing = sorted(REQUIRED_BINARIES - names)
            if missing:
                res["ok"] = False
                res["errors"].append(f"{compat_zip.name} 缺少正式二进制: {', '.join(missing)}")
            bad = sorted(n for n in names if n.lower() in FORBIDDEN_BINARIES)
            if bad:
                res["ok"] = False
                res["errors"].append(f"{compat_zip.name} 混入禁止文件: {', '.join(bad)}")

    return res


def check_public_mirrors(
    repo: Path,
    assets: Path | None,
    version: str,
    platforms: list[str],
    *,
    pinned_header: Path | None = None,
) -> dict[str, Any]:
    res: dict[str, Any] = {"ok": True, "platforms": {}}
    sources_path = repo / "Assets" / "UpdateSources.json"
    cfg = json.loads(sources_path.read_text(encoding="utf-8")) if sources_path.is_file() else {}
    tag = f"v{version}"

    header_path = pinned_header if pinned_header is not None else repo / sign_manifest.DEFAULT_PINNED_HEADER
    try:
        pinned_keys = sign_manifest.load_pinned_keys_from_header(header_path)
    except Exception as exc:
        res["ok"] = False
        res["error"] = f"加载固定公钥失败 ({header_path}): {exc}"
        return res

    local_hashes: dict[str, str] = {}
    if assets and assets.is_dir():
        for p in assets.iterdir():
            if p.is_file():
                local_hashes[p.name] = sha256_file(p)

    def fetch_json(url: str) -> dict[str, Any]:
        req = urllib.request.Request(url, headers={"User-Agent": "DotIsle-E2E-Verifier/3.0"})
        with urllib.request.urlopen(req, timeout=20) as resp:
            return json.loads(resp.read().decode("utf-8", errors="replace"))

    def fetch_bytes(url: str) -> bytes:
        req = urllib.request.Request(url, headers={"User-Agent": "DotIsle-E2E-Verifier/3.0"})
        with urllib.request.urlopen(req, timeout=60) as resp:
            return resp.read()

    def parse_host_and_owner_repo(raw_val: str, default_host: str) -> tuple[str, str]:
        raw_val = (raw_val or "").strip().rstrip("/")
        if raw_val.endswith(".git"):
            raw_val = raw_val[:-4]
        if "://" in raw_val:
            parsed = urllib.parse.urlparse(raw_val)
            host = parsed.netloc or default_host
            segments = [seg for seg in parsed.path.strip("/").split("/") if seg]
            owner_repo = f"{segments[-2]}/{segments[-1]}" if len(segments) >= 2 else ""
            return host, owner_repo
        return default_host, raw_val

    required_manifest = f"LyricIsland-{version}-SHA256.txt"
    required_sig = f"{required_manifest}.sig"

    for plat in platforms:
        p_res: dict[str, Any] = {"ok": True, "errors": [], "checked_assets": {}, "verified_signatures": {}}
        if plat == "github":
            _, owner_repo = parse_host_and_owner_repo(
                cfg.get("githubRepository") or cfg.get("githubRepo") or "Heiamer/DotIsle",
                "github.com",
            )
            api_url = f"https://api.github.com/repos/{owner_repo}/releases/tags/{tag}" if owner_repo else ""
        elif plat == "gitcode":
            host, owner_repo = parse_host_and_owner_repo(
                cfg.get("gitcodeRepository") or cfg.get("gitcodeRepo") or "",
                "gitcode.com",
            )
            api_url = f"https://{host}/api/v5/repos/{owner_repo}/releases/tags/{tag}" if owner_repo else ""
        elif plat == "gitee":
            host, owner_repo = parse_host_and_owner_repo(
                cfg.get("giteeRepository") or cfg.get("giteeRepo") or "",
                "gitee.com",
            )
            api_url = f"https://{host}/api/v5/repos/{owner_repo}/releases/tags/{tag}" if owner_repo else ""
        else:
            p_res["ok"] = False
            p_res["errors"].append(f"未知平台: {plat}")
            res["platforms"][plat] = p_res
            res["ok"] = False
            continue

        if not api_url:
            p_res["ok"] = False
            p_res["errors"].append(f"UpdateSources.json 未配置 {plat} 仓库地址")
            res["platforms"][plat] = p_res
            res["ok"] = False
            continue

        try:
            rel = fetch_json(api_url)
            remote_assets = rel.get("assets") or []
            if not remote_assets:
                p_res["ok"] = False
                p_res["errors"].append(f"{plat} 镜像 Release 附件列表为空")
            else:
                asset_urls: dict[str, str] = {}
                for item in remote_assets:
                    aname = item.get("name", "")
                    dl = item.get("browser_download_url", "")
                    if aname and dl:
                        asset_urls[aname] = dl

                manifest_names = sorted(name for name in asset_urls if name.endswith("-SHA256.txt"))
                if required_manifest not in asset_urls:
                    p_res["ok"] = False
                    p_res["errors"].append(f"{plat} 缺少必需的清单附件: {required_manifest}")
                if required_sig not in asset_urls:
                    p_res["ok"] = False
                    p_res["errors"].append(f"{plat} 缺少必需的签名附件: {required_sig}")

                for mname in manifest_names:
                    m_bytes = fetch_bytes(asset_urls[mname])
                    m_hash = hashlib.sha256(m_bytes).hexdigest().upper()
                    if mname in local_hashes:
                        matched = m_hash == local_hashes[mname]
                        p_res["checked_assets"][mname] = matched
                        if not matched:
                            p_res["ok"] = False
                            p_res["errors"].append(f"{plat} 附件 {mname} 哈希与本地不一致")
                    else:
                        p_res["checked_assets"][mname] = True

                    sname = f"{mname}.sig"
                    if sname not in asset_urls:
                        p_res["ok"] = False
                        p_res["errors"].append(f"{plat} 附件 {mname} 缺少对应签名 {sname}")
                        p_res["verified_signatures"][sname] = {"ok": False, "error": "missing"}
                        continue

                    s_bytes = fetch_bytes(asset_urls[sname])
                    s_hash = hashlib.sha256(s_bytes).hexdigest().upper()
                    if sname in local_hashes:
                        s_matched = s_hash == local_hashes[sname]
                        p_res["checked_assets"][sname] = s_matched
                        if not s_matched:
                            p_res["ok"] = False
                            p_res["errors"].append(f"{plat} 附件 {sname} 哈希与本地不一致")
                    else:
                        p_res["checked_assets"][sname] = True

                    try:
                        s_text = s_bytes.decode("ascii")
                    except UnicodeDecodeError as exc:
                        p_res["ok"] = False
                        p_res["errors"].append(f"{plat} 签名 {sname} 非 ASCII 文本: {exc}")
                        p_res["verified_signatures"][sname] = {"ok": False, "error": str(exc)}
                        continue

                    sig_ok, matched_key_id, sig_err = sign_manifest.verify_manifest_bytes_pinned(
                        m_bytes, s_text, pinned_keys, reject_ephemeral=True
                    )
                    if not sig_ok:
                        p_res["ok"] = False
                        p_res["errors"].append(f"{plat} 签名校验失败 ({sname}): {sig_err}")
                        p_res["verified_signatures"][sname] = {"ok": False, "error": sig_err}
                    else:
                        p_res["verified_signatures"][sname] = {"ok": True, "matched_pinned_key": matched_key_id}

                if not p_res["checked_assets"]:
                    p_res["ok"] = False
                    p_res["errors"].append(f"{plat} 未校验到任何 -SHA256.txt / .sig 附件")
        except (urllib.error.URLError, TimeoutError, ValueError) as exc:
            p_res["ok"] = False
            p_res["errors"].append(f"匿名访问 {plat} 失败: {exc}")

        if not p_res["ok"]:
            res["ok"] = False
        res["platforms"][plat] = p_res

    return res


def _configure_utf8_stdio() -> None:
    """Ensure stdout/stderr can emit UTF-8 JSON reports on Windows cp1252 consoles."""
    for stream in (sys.stdout, sys.stderr):
        if hasattr(stream, "reconfigure"):
            try:
                stream.reconfigure(encoding="utf-8", errors="replace")
            except Exception:
                pass


def _print_json_report(report: dict[str, Any]) -> None:
    rendered = json.dumps(report, ensure_ascii=False, indent=2)
    try:
        print(rendered)
    except UnicodeEncodeError:
        print(json.dumps(report, ensure_ascii=True, indent=2))


def main() -> int:
    _configure_utf8_stdio()
    ap = argparse.ArgumentParser(description="DotIsle C++ 3.0 发布全链路 E2E 验收脚本")
    ap.add_argument("--repo", required=True, help="仓库根目录")
    ap.add_argument("--version", required=True, help="目标版本号（不带 v，如 5.5.7）")
    ap.add_argument("--runtime", help="已组装的运行时目录（含 6 个正式二进制）")
    ap.add_argument("--assets", help="发布归档输出目录（含 Portable/Setup/SHA256）")
    ap.add_argument("--live-smoke", action="store_true", help="在隔离临时目录实际三态冷启动 LyricIsland.exe 验证不崩溃")
    ap.add_argument(
        "--process-e2e-only",
        action="store_true",
        help="仅执行真实进程级三态 E2E（全新零配置 / 旧配置迁移 / 损坏配置）并跳过完整 5 二进制资产清单门禁",
    )
    ap.add_argument(
        "--generate-inventory",
        action="store_true",
        help="为运行时目录生成兼容旧版 5.5.6 OTA 的 Assets/RuntimeFiles.json",
    )
    ap.add_argument("--public", nargs="*", choices=["github", "gitcode", "gitee"], help="匿名回验已发布的公开镜像源")
    ap.add_argument(
        "--allow-ephemeral-sig",
        action="store_true",
        help="允许非严格 verify-only 演练使用 dotisle-ota-ephemeral 临时签名（跳过固定公钥验签）",
    )
    ap.add_argument("--report", help="JSON 报告输出路径")
    args = ap.parse_args()

    if args.generate_inventory:
        if not args.runtime:
            print("--generate-inventory 需要配合 --runtime", file=sys.stderr)
            return 2
        inv_path = generate_runtime_inventory(Path(args.runtime).resolve(), args.version)
        print(f"Generated {inv_path}")
        return 0

    repo = Path(args.repo).resolve()
    report: dict[str, Any] = {
        "schema": "dotisle-cpp-e2e-v3.0",
        "timestamp_utc": datetime.now(timezone.utc).isoformat(),
        "version": args.version,
        "repo": str(repo),
        "gates": {},
        "ok": True,
    }

    report["gates"]["source"] = check_source_gate(repo, args.version)
    if args.runtime:
        rt = Path(args.runtime).resolve()
        if args.process_e2e_only:
            report["gates"]["live_smoke"] = run_live_smoke(rt)
        else:
            report["gates"]["runtime"] = check_runtime_gate(rt)
            if args.live_smoke and report["gates"]["runtime"]["ok"]:
                report["gates"]["live_smoke"] = run_live_smoke(rt)
    if args.assets:
        report["gates"]["assets"] = check_assets_gate(
            Path(args.assets).resolve(),
            args.version,
            repo=repo,
            allow_ephemeral_sig=args.allow_ephemeral_sig,
        )
    if args.public:
        assets_dir = Path(args.assets).resolve() if args.assets else None
        report["gates"]["public_mirrors"] = check_public_mirrors(repo, assets_dir, args.version, args.public)

    report["ok"] = all(g.get("ok", False) for g in report["gates"].values())

    if args.report:
        rp = Path(args.report)
        rp.parent.mkdir(parents=True, exist_ok=True)
        rp.write_text(json.dumps(report, ensure_ascii=False, indent=2), encoding="utf-8")

    _print_json_report(report)
    return 0 if report["ok"] else 1


if __name__ == "__main__":
    sys.exit(main())
