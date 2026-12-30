"""
点屿 DotIsle v3.0（纯 C++23 原生内核 + Go/MyGo 硬件控制中心）全链路发布 E2E 验收脚本。

验收覆盖：
1. 源码与着色器锁：核对 CMakeLists.txt 版本、git HEAD、crystal.hlsl 锁定 SHA-256；
2. 运行时包内零污染：严格校验正式二进制白名单（含 13 个服务模块 DLL），无 island_poc.exe / 旧 Rust DLL / 私有用户数据；
3. 原生模块与 ABI 实加载：运行 LyricIsland.exe --module-check，ctypes 实加载 dotisle_desktop.dll 核验 7 个导出符号；
4. 隔离便携实跑探针（--live-smoke）：复制到独立临时目录冷启动，验证进程存活且无崩溃后优雅退出；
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
import threading
import time
import urllib.error
import urllib.request
import uuid
import zipfile
from collections.abc import Callable
from datetime import UTC, datetime
from email.utils import parsedate_to_datetime
from pathlib import Path
from typing import Any

TOOLS_DIR = Path(__file__).resolve().parent.parent / "tools"
if str(TOOLS_DIR) not in sys.path:
    sys.path.insert(0, str(TOOLS_DIR))

from verification_contract import (
    configure_utf8_io,
    load_verification_contract,
    sha256_file,
    verify_runtime_layout,
    verify_source_contract,
)

configure_utf8_io()

VERIFICATION_CONTRACT = load_verification_contract()

# 锁定的 crystal.hlsl SHA-256（来自单一权威契约 tools/verification_contract.json）
CRYSTAL_HLSL_SHA256 = VERIFICATION_CONTRACT.crystal_shader_sha256

# 正式交付包允许且必需的二进制文件（含 13 个服务模块 DLL）
REQUIRED_BINARIES = set(VERIFICATION_CONTRACT.required_binaries)

# 禁止出现的旧架构或调试残留文件名（小写匹配）
FORBIDDEN_BINARIES = set(VERIFICATION_CONTRACT.forbidden_binaries)

# dotisle_desktop.dll 必须导出的 7 个 C ABI 符号
REQUIRED_DESKTOP_EXPORTS = list(VERIFICATION_CONTRACT.required_desktop_exports)

REQUIRED_RUNTIME_PATHS = list(VERIFICATION_CONTRACT.required_runtime_paths)


SEVENZIP_MAGIC = b"7z\xbc\xaf\x27\x1c"

# 安装器覆盖升级时应清理的旧版残留二进制（与 build/installer_cpp.iss [InstallDelete] 对齐）
LEGACY_INSTALLER_BINARIES = (
    "LyricIsland.Settings.exe",
    "lyric-island-settings.exe",
    "LyricIsland.Updater.exe",
    "dotisle_settings.dll",
    "e_sqlite3.dll",
    "island_poc.exe",
)

DEFAULT_MIRROR_MAX_ATTEMPTS = 4
DEFAULT_MIRROR_MAX_BACKOFF_SECONDS = 180.0
DEFAULT_MIRROR_INITIAL_BACKOFF_SECONDS = 15.0

SMOKE_PIPE_PREFIX = "LyricIsland.Settings.test.cpp.smoke."

MIRROR_USER_AGENT = (
    "Mozilla/5.0 (Windows NT 10.0; Win64; x64) "
    "AppleWebKit/537.36 (KHTML, like Gecko) "
    "Chrome/131.0.0.0 Safari/537.36"
)

PLATFORM_TOKEN_ENVS: dict[str, str] = {
    "github": "GITHUB_TOKEN",
    "gitcode": "GITCODE_TOKEN",
    "gitee": "GITEE_TOKEN",
}


def find_7z_executable() -> str | None:
    """查找系统 7z 可执行文件（Linux/macOS/Windows）。"""
    for name in ("7z", "7zz", "7za", "7z.exe"):
        found = shutil.which(name)
        if found:
            return found
    if os.name == "nt":
        for candidate in (
            Path(os.environ.get("ProgramFiles", r"C:\Program Files")) / "7-Zip" / "7z.exe",
            Path(os.environ.get("ProgramFiles(x86)", r"C:\Program Files (x86)")) / "7-Zip" / "7z.exe",
        ):
            if candidate.is_file():
                return str(candidate)
    return None


def extract_7z_archive(
    archive_path: Path,
    dest_dir: Path,
    *,
    sevenzip_exe: str | None = None,
) -> str:
    """将 .7z 归档解压至隔离目录；缺少解压能力或归档损坏时 fail-closed 抛错。"""
    seven_zip = _find_sevenzip_exe(sevenzip_exe)
    if seven_zip is not None:
        proc = subprocess.run(
            [seven_zip, "x", "-y", f"-o{dest_dir}", str(archive_path)],
            capture_output=True,
            text=True,
            encoding="utf-8",
            errors="replace",
            timeout=120,
            check=False,
        )
        if proc.returncode != 0:
            detail = (proc.stderr or proc.stdout or "").strip().splitlines()
            summary = detail[-1][:300] if detail else f"exit={proc.returncode}"
            raise RuntimeError(
                f"{archive_path.name} 7z x 解包失败（归档损坏或解压校验失败, exit={proc.returncode}）: {summary}"
            )
        return "7z-cli"

    try:
        import py7zr  # type: ignore[import-not-found]
    except ImportError as exc:
        raise RuntimeError(
            "缺少系统 7z 可执行工具且未安装 py7zr，拒绝降级为魔数头检查，无法解压校验 .7z 归档完整性（fail-closed）"
        ) from exc

    try:
        with py7zr.SevenZipFile(archive_path, mode="r") as zf:
            zf.extractall(path=dest_dir)
    except Exception as exc:
        raise RuntimeError(f"{archive_path.name} py7zr 解压校验失败（归档损坏）: {exc}") from exc
    return "py7zr"


def send_smoke_pipe_request(
    pipe_name: str,
    command: str,
    value: Any = None,
    *,
    timeout_s: float = 8.0,
    connect_timeout_s: float = 3.0,
) -> dict[str, Any]:
    """向隔离命名管道发送 JSON v1 请求并读取单行响应（与 Cpp/island-core/src/settings.cpp 对齐）。"""
    pipe_path = pipe_name if pipe_name.startswith("\\\\.\\pipe\\") else "\\\\.\\pipe\\" + pipe_name
    payload = (
        json.dumps({"version": 1, "command": command, "value": value}, ensure_ascii=False).encode("utf-8")
        + b"\n"
    )
    deadline = time.monotonic() + connect_timeout_s
    last_err: OSError | None = None
    handle = None
    while time.monotonic() < deadline:
        try:
            handle = Path(pipe_path).open("r+b", buffering=0)
            break
        except OSError as exc:
            last_err = exc
            time.sleep(0.1)
    if handle is None:
        raise ConnectionError(f"无法连接隔离命名管道 {pipe_path}: {last_err}")

    with handle:
        handle.write(payload)
        box: dict[str, bytes | None] = {"line": None}
        err_box: dict[str, Exception | None] = {"exc": None}

        def _reader() -> None:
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

        worker = threading.Thread(target=_reader, daemon=True)
        worker.start()
        worker.join(timeout_s)
        if worker.is_alive():
            raise TimeoutError(f"等待命名管道 {command} 响应超时（>{timeout_s:.1f}s）")
        if err_box["exc"] is not None:
            raise ConnectionError(f"读取命名管道 {command} 响应失败: {err_box['exc']}") from err_box["exc"]
        raw = box["line"]
        if not raw or b"\n" not in raw:
            raise ConnectionError(f"命名管道在返回 {command} 完整响应前关闭")
        first_line = raw.split(b"\n", 1)[0].decode("utf-8", errors="replace")
        parsed = json.loads(first_line)
        if not isinstance(parsed, dict):
            raise TypeError(f"命名管道返回非对象 JSON: {parsed!r}")
        return parsed


def parse_sha256_manifest_strict(path: Path) -> tuple[dict[str, str], list[str]]:
    entries: dict[str, str] = {}
    invalid_lines: list[str] = []
    for lineno, raw in enumerate(path.read_text(encoding="utf-8", errors="replace").splitlines(), start=1):
        line = raw.strip()
        if not line:
            continue
        m = re.match(r"^([0-9a-fA-F]{64})\s+\*?(.+)$", line)
        if m:
            name = m.group(2).strip()
            if not name or name in {".", ".."} or any(c in name for c in "/\\:\0") or name in entries:
                invalid_lines.append(f"第 {lineno} 行文件名无效或重复: {name[:80]}")
                continue
            entries[name] = m.group(1).upper()
        else:
            invalid_lines.append(f"第 {lineno} 行格式无效: {line[:80]}")
    return entries, invalid_lines


def parse_sha256_manifest(path: Path) -> dict[str, str]:
    entries, _ = parse_sha256_manifest_strict(path)
    return entries


def check_source_gate(repo: Path, version: str) -> dict[str, Any]:
    res = verify_source_contract(repo, version, VERIFICATION_CONTRACT)

    try:
        head = subprocess.check_output(["git", "rev-parse", "HEAD"], cwd=repo, text=True).strip()
        status = subprocess.check_output(["git", "status", "--short"], cwd=repo, text=True).strip()
        res["git_head"] = head
        res["git_dirty"] = bool(status)
    except (subprocess.SubprocessError, OSError) as exc:
        res["git_warning"] = str(exc)

    return res


def _probe_desktop_dll_in_subprocess(runtime: Path) -> tuple[bool, list[str], int]:
    """在隔离短生命周期子进程中加载 dotisle_desktop.dll 校验 ABI 导出，避免父进程锁住临时目录导致清理失败。"""
    probe_code = (
        "import ctypes, json, os, sys\n"
        "rt, dll, syms = sys.argv[1], sys.argv[2], json.loads(sys.argv[3])\n"
        "hdir = os.add_dll_directory(rt)\n"
        "try:\n"
        "    lib = ctypes.WinDLL(dll)\n"
        "    missing = [s for s in syms if not hasattr(lib, s)]\n"
        "    print(json.dumps({'ok': not missing, 'missing': missing}))\n"
        "finally:\n"
        "    hdir.close()\n"
    )
    proc = subprocess.run(
        [
            sys.executable,
            "-c",
            probe_code,
            str(runtime),
            str(runtime / "dotisle_desktop.dll"),
            json.dumps(list(REQUIRED_DESKTOP_EXPORTS)),
        ],
        cwd=runtime,
        capture_output=True,
        text=True,
        timeout=20,
        check=False,
    )
    if proc.returncode != 0:
        detail = (proc.stderr or proc.stdout).strip() or f"exit={proc.returncode}"
        return False, [f"加载 dotisle_desktop.dll 失败: {detail}"], 0
    try:
        data = json.loads(proc.stdout.strip().splitlines()[-1])
    except (ValueError, IndexError) as exc:
        return False, [f"解析 dotisle_desktop.dll 探测结果失败: {exc}"], 0
    missing = data.get("missing") or []
    if missing:
        return False, [f"dotisle_desktop.dll 缺少导出符号: {', '.join(missing)}"], len(REQUIRED_DESKTOP_EXPORTS)
    return True, [], len(REQUIRED_DESKTOP_EXPORTS)


def check_runtime_gate(runtime: Path, *, isolate_dll_probe: bool = False) -> dict[str, Any]:
    res = verify_runtime_layout(runtime, VERIFICATION_CONTRACT)
    if not runtime.is_dir():
        return res

    # 校验 --module-check
    launcher = runtime / "LyricIsland.exe"
    if launcher.is_file():
        proc = subprocess.run(
            [str(launcher), "--module-check"],
            cwd=runtime,
            capture_output=True,
            text=True,
            timeout=20,
            check=False,
        )
        res["module_check_exit"] = proc.returncode
        if proc.returncode != 0:
            res["ok"] = False
            res["errors"].append(f"LyricIsland.exe --module-check 失败 (exit={proc.returncode}): {proc.stderr.strip()}")

    # 校验 dotisle_desktop.dll 导出全部 7 个 ABI 符号
    desktop_dll = runtime / "dotisle_desktop.dll"
    if desktop_dll.is_file() and _is_windows():
        if isolate_dll_probe:
            ok_dll, dll_errs, checked = _probe_desktop_dll_in_subprocess(runtime)
            if checked:
                res["desktop_exports_checked"] = checked
            if not ok_dll:
                res["ok"] = False
                res["errors"].extend(dll_errs)
        else:
            dll_dir = None
            lib = None
            try:
                dll_dir = os.add_dll_directory(str(runtime))
                lib = ctypes.WinDLL(str(desktop_dll))
                missing_syms = [sym for sym in REQUIRED_DESKTOP_EXPORTS if not hasattr(lib, sym)]
                res["desktop_exports_checked"] = len(REQUIRED_DESKTOP_EXPORTS)
                if missing_syms:
                    res["ok"] = False
                    res["errors"].append(f"dotisle_desktop.dll 缺少导出符号: {', '.join(missing_syms)}")
            except OSError as exc:
                res["ok"] = False
                res["errors"].append(f"加载 dotisle_desktop.dll 失败: {exc}")
            finally:
                handle = getattr(lib, "_handle", None)
                if isinstance(handle, int) and handle:
                    try:
                        k32 = ctypes.windll.kernel32
                        k32.FreeLibrary.argtypes = [ctypes.c_void_p]
                        k32.FreeLibrary.restype = ctypes.c_int
                        k32.FreeLibrary(ctypes.c_void_p(handle))
                    except (AttributeError, OSError):
                        pass
                if dll_dir is not None:
                    dll_dir.close()

    return res


def _is_windows() -> bool:
    return os.name == "nt"


def run_live_smoke(
    runtime: Path,
    *,
    expected_version: str | None = None,
    pipe_request_fn: Callable[..., dict[str, Any]] | None = None,
    startup_timeout_s: float = 15.0,
    exit_timeout_s: float = 10.0,
    poll_interval_s: float = 0.2,
) -> dict[str, Any]:
    res: dict[str, Any] = {
        "ok": True,
        "errors": [],
        "ping_ok": False,
        "state_ok": False,
        "graceful_exit": False,
    }
    if not _is_windows():
        return {
            "ok": False,
            "errors": [f"隔离冷启动实跑探针仅支持 Windows（当前平台: {sys.platform}），拒绝静默跳过"],
        }

    request_fn = pipe_request_fn or send_smoke_pipe_request
    pipe_name = f"{SMOKE_PIPE_PREFIX}{os.getpid()}.{uuid.uuid4().hex[:8]}"
    res["pipe_name"] = pipe_name

    with tempfile.TemporaryDirectory(prefix="dotisle-e2e-smoke-") as tmp:
        tmp_path = Path(tmp)
        isolated = tmp_path / "DotIsle"
        data_dir = tmp_path / "Data"
        data_dir.mkdir(parents=True, exist_ok=True)
        shutil.copytree(runtime, isolated)
        launcher = isolated / "LyricIsland.exe"

        env = dict(os.environ)
        env["LYRICISLAND_TEST_PIPE"] = pipe_name
        env["LYRICISLAND_NATIVE_DATA"] = str(data_dir)
        env["DOTISLE_TEST_STORE"] = "1"
        env["DOTISLE_POC_MEDIA"] = "0"

        proc = subprocess.Popen(
            [str(launcher), "--data-dir", str(data_dir), "--startup"],
            cwd=isolated,
            env=env,
        )
        res["pid"] = proc.pid
        try:
            # 1. 等待隔离命名管道就绪并探测 ping
            deadline = time.monotonic() + startup_timeout_s
            last_probe_err: str | None = None
            while time.monotonic() < deadline:
                code = proc.poll()
                if code is not None:
                    res["ok"] = False
                    res["errors"].append(f"隔离冷启动在 IPC 就绪前提前异常退出 (exit={code})")
                    return res
                try:
                    ping_resp = request_fn(pipe_name, "ping", None, timeout_s=4.0, connect_timeout_s=1.0)
                    if ping_resp.get("success") is True:
                        res["ping_ok"] = True
                        break
                    last_probe_err = f"ping 返回失败: {ping_resp}"
                except (OSError, TimeoutError, ValueError, TypeError, ConnectionError) as exc:
                    last_probe_err = str(exc)
                time.sleep(poll_interval_s)

            if not res["ping_ok"]:
                res["ok"] = False
                res["errors"].append(
                    f"隔离冷启动在 {startup_timeout_s:.1f}s 内未响应 ping 探活: {last_probe_err or '超时'}"
                )
                return res

            # 2. 探测 state 快照确认主循环存活并强校验运行时版本
            try:
                state_resp = request_fn(pipe_name, "state", None, timeout_s=5.0, connect_timeout_s=2.0)
                if state_resp.get("success") is True:
                    res["state_ok"] = True
                    actual_version = state_resp.get("version")
                    res["state_version"] = actual_version
                    if expected_version is not None:
                        expected_base = expected_version.strip().split("-")[0]
                        actual_str = actual_version.strip() if isinstance(actual_version, str) else ""
                        res["expected_version"] = expected_base
                        if not expected_base or not actual_str or actual_str != expected_base:
                            res["ok"] = False
                            res["errors"].append(
                                f"隔离冷启动 state_version 版本不匹配: 实际 {actual_version!r} != 期望 {expected_base!r}"
                            )
                            return res
                else:
                    res["ok"] = False
                    res["errors"].append(f"隔离冷启动 state 探活失败: {state_resp}")
                    return res
            except (OSError, TimeoutError, ValueError, TypeError, ConnectionError) as exc:
                res["ok"] = False
                res["errors"].append(f"隔离冷启动 state 探活异常: {exc}")
                return res

            # 3. 发送 prepareUpdateExit（回退 exit）并校验在超时窗口内优雅退出
            exit_sent = False
            for exit_cmd in ("prepareUpdateExit", "exit"):
                try:
                    exit_resp = request_fn(pipe_name, exit_cmd, None, timeout_s=4.0, connect_timeout_s=2.0)
                    if exit_resp.get("success") is True:
                        res["exit_command"] = exit_cmd
                        exit_sent = True
                        break
                except (OSError, TimeoutError, ValueError, TypeError, ConnectionError):
                    if proc.poll() is not None:
                        res["exit_command"] = exit_cmd
                        exit_sent = True
                        break

            if not exit_sent:
                res["ok"] = False
                res["errors"].append("发送 prepareUpdateExit / exit 优雅退出指令失败")
                return res

            try:
                exit_code = proc.wait(timeout=exit_timeout_s)
                res["exit_code"] = exit_code
                if exit_code == 0:
                    res["graceful_exit"] = True
                else:
                    res["ok"] = False
                    res["errors"].append(f"隔离冷启动优雅退出返回非零退出码 (exit={exit_code})")
            except subprocess.TimeoutExpired:
                res["ok"] = False
                res["errors"].append(f"隔离冷启动在 {exit_timeout_s:.1f}s 内未完成优雅退出")
        finally:
            if proc.poll() is None:
                proc.terminate()
                try:
                    proc.wait(timeout=5)
                except subprocess.TimeoutExpired:
                    proc.kill()
                    proc.wait(timeout=5)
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


def _find_sevenzip_exe(explicit: str | None = None) -> str | None:
    if explicit:
        p = Path(explicit)
        if p.is_file():
            return str(p)
        resolved = shutil.which(explicit)
        if resolved:
            return resolved
        return None
    env_exe = os.environ.get("SEVENZIP_EXE", "").strip()
    if env_exe:
        p = Path(env_exe)
        if p.is_file():
            return str(p)
        resolved = shutil.which(env_exe)
        if resolved:
            return resolved
    return find_7z_executable()


def _verify_archive_runtime_entries(
    archive_name: str,
    file_entries: list[str],
    read_entry_bytes: Callable[[str], bytes],
    version: str,
    *,
    expected_top_dir: str | None = None,
) -> tuple[bool, list[str], dict[str, Any]]:
    """公共归档内容校验：唯一顶层目录、RuntimeFiles.json 元数据与逐文件 SHA-256、正式二进制白名单与禁用黑名单。"""
    errors: list[str] = []
    info: dict[str, Any] = {"file_count": len(file_entries)}
    if not file_entries:
        return False, [f"{archive_name} 为空归档"], info

    top_dirs = {n.split("/")[0] for n in file_entries if "/" in n}
    root_files = [n for n in file_entries if "/" not in n]
    if root_files or len(top_dirs) != 1:
        errors.append(
            f"{archive_name} 必须包含唯一顶层目录（兼容旧版 5.5.6 OTA），"
            f"实际 top_dirs={sorted(top_dirs)}, root_files={root_files[:3]}"
        )
    else:
        top_dir = next(iter(top_dirs))
        info["top_dir"] = top_dir
        if expected_top_dir is not None and top_dir != expected_top_dir:
            errors.append(f"{archive_name} 顶层目录应为 {expected_top_dir}，实际为 {top_dir}")
        prefix = top_dir + "/"
        inv_entry = prefix + "Assets/RuntimeFiles.json"
        entry_set = set(file_entries)
        actual_rels = {
            n[len(prefix) :] for n in file_entries if n.startswith(prefix) and n != inv_entry
        }
        if inv_entry not in entry_set:
            errors.append(f"{archive_name} 缺少 {inv_entry}（旧版 5.5.6 OTA 必检清单）")
        else:
            try:
                inv = json.loads(read_entry_bytes(inv_entry).decode("utf-8"))
            except (ValueError, UnicodeDecodeError, OSError) as exc:
                errors.append(f"{archive_name} 的 RuntimeFiles.json 解析失败: {exc}")
                inv = None
            if not isinstance(inv, dict):
                errors.append(f"{archive_name} 的 RuntimeFiles.json 必须为对象")
            else:
                if (
                    not isinstance(inv.get("schemaVersion"), int)
                    or isinstance(inv.get("schemaVersion"), bool)
                    or inv.get("schemaVersion") != 1
                    or inv.get("product") != "DotIsle"
                    or inv.get("version") != version
                ):
                    errors.append(f"{archive_name} 的 RuntimeFiles.json 元数据不匹配")
                declared = inv.get("files")
                if not isinstance(declared, dict):
                    errors.append(f"{archive_name} 的 RuntimeFiles.json 缺少有效的 files 映射")
                elif set(declared.keys()) != actual_rels:
                    errors.append(f"{archive_name} 文件列表与 RuntimeFiles.json 不一致")
                else:
                    for rel_path, expected_hash in declared.items():
                        actual_hash = hashlib.sha256(read_entry_bytes(prefix + rel_path)).hexdigest().lower()
                        if str(expected_hash).lower() != actual_hash:
                            errors.append(
                                f"{archive_name} 内文件 {rel_path} 哈希与 RuntimeFiles.json 不一致"
                            )

        for req_rel in REQUIRED_RUNTIME_PATHS:
            has_path = req_rel in actual_rels or any(
                p.startswith(req_rel + "/") for p in actual_rels
            )
            if not has_path:
                errors.append(f"{archive_name} 缺少必需随包资源或字体文件: {req_rel}")

        if VERIFICATION_CONTRACT.require_wav_in_sounds and not any(
            p.startswith("Assets/Sounds/") and p.lower().endswith(".wav") for p in actual_rels
        ):
            errors.append(f"{archive_name} 的 Assets/Sounds 目录缺少 .wav 音频资源")

        # 复用 verify_runtime_layout 规则：拦截根目录非白名单 .exe/.dll 与 Data/ 私密数据泄漏
        root_bins = {
            p
            for p in actual_rels
            if "/" not in p and Path(p).suffix.lower() in {".exe", ".dll"}
        }
        extra_bins = sorted(root_bins - REQUIRED_BINARIES)
        if extra_bins:
            errors.append(
                f"{archive_name} 根目录存在非白名单二进制: {', '.join(extra_bins)}"
            )
        leaked_data = sorted(
            p
            for p in actual_rels
            if p.startswith("Data/")
            and Path(p).suffix.lower() in VERIFICATION_CONTRACT.leaked_data_extensions
        )
        if leaked_data:
            errors.append(
                f"{archive_name} 检测到私有数据文件泄漏: {', '.join(leaked_data[:8])}"
            )

    names = {Path(n).name for n in file_entries}
    root_binaries = {n.split("/", 1)[-1] for n in file_entries}
    missing = sorted(REQUIRED_BINARIES - root_binaries)
    if missing:
        errors.append(f"{archive_name} 缺少正式二进制: {', '.join(missing)}")
    bad = sorted(n for n in names if n.lower() in FORBIDDEN_BINARIES)
    if bad:
        errors.append(f"{archive_name} 混入禁止文件: {', '.join(bad)}")

    return (not errors), errors, info


def check_assets_gate(
    assets: Path,
    version: str,
    *,
    sevenzip_exe: str | None = None,
    live_probes: bool = False,
) -> dict[str, Any]:
    res: dict[str, Any] = {"ok": True, "errors": [], "manifests": {}, "archives": {}}
    if not assets.is_dir():
        return {"ok": False, "errors": [f"发布目录不存在: {assets}"], "manifests": {}, "archives": {}}

    compat_zip_name = f"LyricIsland-{version}-Portable.zip"
    portable_7z_name = f"DotIsle-{version}-Portable.7z"
    source_zip_name = f"DotIsle-{version}-Source.zip"
    setup_exe_name = f"DotIsle-{version}-Setup.exe"
    dot_manifest_name = f"DotIsle-{version}-SHA256.txt"
    compat_manifest_name = f"LyricIsland-{version}-SHA256.txt"

    required_manifest_coverage: dict[str, list[str]] = {
        dot_manifest_name: [portable_7z_name, compat_zip_name, source_zip_name, setup_exe_name],
        compat_manifest_name: [compat_zip_name],
    }

    # 1. 严格校验双套 SHA-256 清单（缺失、为空、格式损坏、漏项或哈希不匹配均立即失败）
    for manifest_name, required_entries in required_manifest_coverage.items():
        mf = assets / manifest_name
        if not mf.is_file():
            res["ok"] = False
            res["errors"].append(f"缺少必需 SHA-256 校验清单: {manifest_name}")
            continue
        parsed, invalid_lines = parse_sha256_manifest_strict(mf)
        res["manifests"][manifest_name] = len(parsed)
        if invalid_lines:
            res["ok"] = False
            res["errors"].append(f"{manifest_name} 包含非法校验行: {'; '.join(invalid_lines[:3])}")
        if not parsed:
            res["ok"] = False
            res["errors"].append(f"{manifest_name} 为空或不含任何有效 SHA-256 条目")
            continue
        missing_in_manifest = [req for req in required_entries if req not in parsed]
        if missing_in_manifest:
            res["ok"] = False
            res["errors"].append(f"{manifest_name} 缺少必需发布产物校验项: {', '.join(missing_in_manifest)}")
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

    # 2. 严格校验主便携 7z 归档：必须调用真实 7z x / py7zr 解包执行全量运行时契约与 RuntimeFiles.json 校验（严禁回退仅查魔数头）
    portable_7z = assets / portable_7z_name
    if not portable_7z.is_file():
        res["ok"] = False
        res["errors"].append(f"缺少必需主便携 7z 归档: {portable_7z_name}")
    else:
        size_7z = portable_7z.stat().st_size
        with portable_7z.open("rb") as f:
            head_7z = f.read(len(SEVENZIP_MAGIC))
        res["archives"][portable_7z_name] = {"size": size_7z}
        if size_7z <= len(SEVENZIP_MAGIC) or head_7z != SEVENZIP_MAGIC:
            res["ok"] = False
            res["errors"].append(f"{portable_7z_name} 文件为空或不是有效的 7z 归档")
        else:
            with tempfile.TemporaryDirectory(prefix="dotisle-7z-verify-") as tmp_dir:
                extract_root = Path(tmp_dir)
                try:
                    backend = extract_7z_archive(portable_7z, extract_root, sevenzip_exe=sevenzip_exe)
                    res["archives"][portable_7z_name]["extractor"] = backend
                    extracted_files = sorted(
                        p.relative_to(extract_root).as_posix()
                        for p in extract_root.rglob("*")
                        if p.is_file()
                    )
                    ok_7z, errs_7z, info_7z = _verify_archive_runtime_entries(
                        portable_7z_name,
                        extracted_files,
                        lambda rel: (extract_root / rel).read_bytes(),
                        version,
                        expected_top_dir=f"DotIsle-{version}",
                    )
                    res["archives"][portable_7z_name].update(info_7z)
                    if not ok_7z:
                        res["ok"] = False
                        res["errors"].extend(errs_7z)
                    elif live_probes and os.name == "nt":
                        rt_7z = extract_root / f"DotIsle-{version}"
                        rt_probe = check_runtime_gate(rt_7z, isolate_dll_probe=True)
                        res["archives"][portable_7z_name]["runtime_probe_ok"] = rt_probe["ok"]
                        if not rt_probe["ok"]:
                            res["ok"] = False
                            res["errors"].extend(
                                f"{portable_7z_name} 解包运行时校验失败: {e}" for e in rt_probe["errors"]
                            )
                        else:
                            smoke_probe = run_live_smoke(rt_7z, expected_version=version)
                            res["archives"][portable_7z_name]["live_smoke_ok"] = smoke_probe["ok"]
                            if not smoke_probe["ok"]:
                                res["ok"] = False
                                res["errors"].extend(
                                    f"{portable_7z_name} 解包冷启动失败: {e}" for e in smoke_probe["errors"]
                                )
                except (RuntimeError, OSError, subprocess.SubprocessError) as exc:
                    res["ok"] = False
                    res["errors"].append(str(exc))

    # 3. 严格校验源码 ZIP 归档存在、可打开且非空
    source_zip = assets / source_zip_name
    if not source_zip.is_file():
        res["ok"] = False
        res["errors"].append(f"缺少必需源码压缩包: {source_zip_name}")
    else:
        try:
            with zipfile.ZipFile(source_zip, "r") as szf:
                src_files = [n for n in szf.namelist() if not n.endswith("/")]
                res["archives"][source_zip_name] = {"file_count": len(src_files)}
                if not src_files:
                    res["ok"] = False
                    res["errors"].append(f"{source_zip_name} 不包含任何源码文件")
        except (zipfile.BadZipFile, OSError) as exc:
            res["ok"] = False
            res["errors"].append(f"{source_zip_name} 损坏或无法读取: {exc}")

    # 4. 严格校验安装器可执行产物存在、非空且具备 PE 头
    setup_exe = assets / setup_exe_name
    if not setup_exe.is_file():
        res["ok"] = False
        res["errors"].append(f"缺少必需安装程序可执行产物: {setup_exe_name}")
    else:
        size_exe = setup_exe.stat().st_size
        with setup_exe.open("rb") as f:
            head_exe = f.read(2)
        res["archives"][setup_exe_name] = {"size": size_exe}
        if size_exe <= 2 or head_exe != b"MZ":
            res["ok"] = False
            res["errors"].append(f"{setup_exe_name} 文件为空或不是有效的 Windows 可执行文件")

    # 5. 严格校验兼容便携 ZIP 归档（缺失、损坏、缺少二进制/资源/多语言字体或清单不匹配均立即失败）
    compat_zip = assets / compat_zip_name
    if not compat_zip.is_file():
        res["ok"] = False
        res["errors"].append(f"缺少必需兼容便携包: {compat_zip_name}")
    else:
        try:
            with zipfile.ZipFile(compat_zip, "r") as zf:
                file_entries = [n for n in zf.namelist() if not n.endswith("/")]
                ok_zip, errs_zip, info_zip = _verify_archive_runtime_entries(
                    compat_zip_name,
                    file_entries,
                    zf.read,
                    version,
                )
                res["archives"][compat_zip_name] = info_zip
                if not ok_zip:
                    res["ok"] = False
                    res["errors"].extend(errs_zip)
        except (zipfile.BadZipFile, OSError) as exc:
            res["ok"] = False
            res["errors"].append(f"{compat_zip.name} 损坏或无法读取: {exc}")

    return res


def _run_process_probe(
    exe_path: Path,
    args: list[str],
    *,
    cwd: Path,
    hold_seconds: float = 2.0,
) -> tuple[bool, str]:
    """启动进程并断言其在 hold_seconds 内不崩溃，随后优雅终止。"""
    proc = subprocess.Popen([str(exe_path), *args], cwd=cwd)
    try:
        time.sleep(hold_seconds)
        code = proc.poll()
        if code is not None:
            return False, f"{exe_path.name} 在 {hold_seconds}s 内异常退出 (exit={code})"
        return True, f"{exe_path.name} 存活 {hold_seconds}s"
    finally:
        if proc.poll() is None:
            proc.terminate()
            try:
                proc.wait(timeout=5)
            except subprocess.TimeoutExpired:
                proc.kill()
                proc.wait(timeout=5)


def verify_installer_states(
    setup_exe: Path,
    version: str,
    *,
    scratch_dir: Path | None = None,
    run_cmd: Callable[..., subprocess.CompletedProcess[str]] | None = None,
    probe_process: Callable[..., tuple[bool, str]] | None = None,
    allow_non_windows_runner: bool = False,
) -> dict[str, Any]:
    """对真实 DotIsle-<ver>-Setup.exe 执行三态实机验收（洁净安装 / 覆盖升级 / 损坏配置恢复 + 卸载与 /PURGEDATA）。"""
    res: dict[str, Any] = {
        "ok": True,
        "version": version,
        "setup_exe": str(setup_exe),
        "states": {},
        "errors": [],
    }
    if not setup_exe.is_file():
        res["ok"] = False
        res["errors"].append(f"安装器文件不存在: {setup_exe}")
        return res
    if os.name != "nt" and not allow_non_windows_runner:
        res["ok"] = False
        res["errors"].append(
            f"安装器三态实机验收仅支持 Windows（当前平台: {sys.platform}），拒绝静默跳过"
        )
        return res

    exec_cmd = run_cmd or subprocess.run
    probe_fn = probe_process or _run_process_probe

    def fail_state(state_name: str, msg: str) -> None:
        res["ok"] = False
        res["errors"].append(f"[{state_name}] {msg}")
        res["states"].setdefault(state_name, {"ok": True, "errors": []})
        res["states"][state_name]["ok"] = False
        res["states"][state_name]["errors"].append(msg)

    def run_silent_install(install_dir: Path, log_file: Path) -> subprocess.CompletedProcess[str]:
        return exec_cmd(
            [
                str(setup_exe),
                "/VERYSILENT",
                "/SUPPRESSMSGBOXES",
                "/NORESTART",
                "/CURRENTUSER",
                "/NOICONS",
                f"/DIR={install_dir}",
                f"/LOG={log_file}",
            ],
            cwd=setup_exe.parent,
            capture_output=True,
            text=True,
            timeout=180,
            check=False,
        )

    def run_silent_uninstall(
        install_dir: Path, log_file: Path, *, purge_data: bool = False
    ) -> subprocess.CompletedProcess[str]:
        uninst = install_dir / "unins000.exe"
        cmd = [str(uninst), "/VERYSILENT", "/SUPPRESSMSGBOXES", "/NORESTART", f"/LOG={log_file}"]
        if purge_data:
            cmd.append("/PURGEDATA")
        return exec_cmd(
            cmd,
            cwd=install_dir,
            capture_output=True,
            text=True,
            timeout=120,
            check=False,
        )

    def verify_installed_layout(install_dir: Path) -> tuple[bool, list[str]]:
        # 安装目录中会多出 unins000.exe，且按 build/installer_cpp.iss 契约排除便携版标记 Portable.json
        layout = verify_runtime_layout(install_dir, VERIFICATION_CONTRACT)
        filtered_errors = [
            e
            for e in layout["errors"]
            if not e.startswith("根目录存在非白名单二进制:")
            and e != "缺少必需随包资源: Portable.json"
        ]
        # 如果存在除 unins000.exe 以外的额外二进制，必须报错
        found_bins = {
            p.name
            for p in install_dir.iterdir()
            if p.is_file() and p.suffix.lower() in {".exe", ".dll"}
        }
        extra_bins = sorted(found_bins - REQUIRED_BINARIES - {"unins000.exe"})
        if extra_bins:
            filtered_errors.append(f"根目录存在非白名单二进制: {', '.join(extra_bins)}")
        if "unins000.exe" not in found_bins:
            filtered_errors.append("缺少卸载程序 unins000.exe")
        if (install_dir / "Portable.json").exists():
            filtered_errors.append("安装版目录不应包含便携版标记文件: Portable.json")
        return (not filtered_errors), filtered_errors

    # 注意：临时目录前缀不得以 dotisle- / DotIsle 开头，否则卸载器 CleanupTempArtifacts()
    # 会按合法临时残留清理规则删除 %LOCALAPPDATA%\Temp\dotisle-* 导致验收工作目录被一并清空。
    tmp_ctx = (
        tempfile.TemporaryDirectory(prefix=f"setup-3state-{version}-")
        if scratch_dir is None
        else None
    )
    try:
        work_root = Path(tmp_ctx.name) if tmp_ctx is not None else scratch_dir
        assert work_root is not None
        work_root.mkdir(parents=True, exist_ok=True)

        # 状态 1：洁净安装态
        clean_dir = work_root / "clean-install"
        clean_state: dict[str, Any] = {"ok": True, "errors": []}
        res["states"]["clean_install"] = clean_state
        p_clean = run_silent_install(clean_dir, work_root / "clean-install.log")
        if p_clean.returncode != 0:
            fail_state("clean_install", f"洁净静默安装失败 (exit={p_clean.returncode})")
        else:
            ok_layout, layout_errs = verify_installed_layout(clean_dir)
            if not ok_layout:
                for err in layout_errs:
                    fail_state("clean_install", err)
            p_mod = exec_cmd(
                [str(clean_dir / "LyricIsland.exe"), "--module-check"],
                cwd=clean_dir,
                capture_output=True,
                text=True,
                timeout=30,
                check=False,
            )
            if p_mod.returncode != 0:
                fail_state("clean_install", f"LyricIsland.exe --module-check 失败 (exit={p_mod.returncode})")
            p_center = exec_cmd(
                [str(clean_dir / "LyricIsland.Center.exe"), "--check-renderer-build"],
                cwd=clean_dir,
                capture_output=True,
                text=True,
                timeout=30,
                check=False,
            )
            if p_center.returncode != 0:
                fail_state(
                    "clean_install",
                    f"LyricIsland.Center.exe --check-renderer-build 失败 (exit={p_center.returncode})",
                )
            alive, detail = probe_fn(clean_dir / "LyricIsland.exe", [], cwd=clean_dir)
            if not alive:
                fail_state("clean_install", f"洁净安装后冷启动失败: {detail}")

        # 状态 3（置于洁净目录卸载前执行，避免后续升级态覆盖同 AppId 卸载记录）：
        # 损坏配置恢复态（截断/非法 JSON 的 Data/settings.json 下主程序与控制中心均不得崩溃）
        corrupt_state: dict[str, Any] = {"ok": True, "errors": []}
        res["states"]["corrupted_config_recovery"] = corrupt_state
        if clean_dir.is_dir() and (clean_dir / "LyricIsland.exe").is_file():
            corrupt_data_dir = clean_dir / "Data"
            corrupt_data_dir.mkdir(parents=True, exist_ok=True)
            corrupt_file = corrupt_data_dir / "settings.json"
            corrupt_file.write_bytes(b'{"broken_json": [1, 2, ')
            alive_main, detail_main = probe_fn(
                clean_dir / "LyricIsland.exe", ["--data-dir", str(corrupt_data_dir)], cwd=clean_dir
            )
            if not alive_main:
                fail_state("corrupted_config_recovery", f"损坏配置下 LyricIsland.exe 崩溃: {detail_main}")
            alive_center, detail_center = probe_fn(
                clean_dir / "LyricIsland.Center.exe", ["--data-dir", str(corrupt_data_dir)], cwd=clean_dir
            )
            if not alive_center:
                fail_state("corrupted_config_recovery", f"损坏配置下 LyricIsland.Center.exe 崩溃: {detail_center}")
            # 清理 clean_dir 安装记录，确保下一阶段的覆盖升级安装处于干净注册表环境
            if (clean_dir / "unins000.exe").is_file():
                p_clean_uninst = run_silent_uninstall(clean_dir, work_root / "clean-uninstall.log", purge_data=True)
                if p_clean_uninst.returncode != 0:
                    fail_state("corrupted_config_recovery", f"洁净目录收尾卸载失败 (exit={p_clean_uninst.returncode})")
                elif os.name == "nt" and run_cmd is None:
                    time.sleep(2.0)
        else:
            fail_state("corrupted_config_recovery", "前置洁净安装未就绪，无法执行损坏配置恢复验证")

        # 状态 2：覆盖升级态（保留 Data/settings.json + 清理旧版残留 + 默认卸载保留数据 + /PURGEDATA 彻底清除）
        upgrade_dir = work_root / "upgrade-install"
        upgrade_state: dict[str, Any] = {"ok": True, "errors": []}
        res["states"]["upgrade_install"] = upgrade_state
        sentinel_data_dir = upgrade_dir / "Data"
        sentinel_data_dir.mkdir(parents=True, exist_ok=True)
        sentinel_settings = sentinel_data_dir / "settings.json"
        sentinel_payload = (
            json.dumps(
                {"sentinel": "dotisle-upgrade-preserve", "version": version, "theme": "glass"},
                ensure_ascii=False,
                indent=2,
            )
            + "\n"
        ).encode("utf-8")
        sentinel_settings.write_bytes(sentinel_payload)
        for legacy_bin in LEGACY_INSTALLER_BINARIES:
            (upgrade_dir / legacy_bin).write_bytes(b"MZ-legacy-stub")

        p_upg = run_silent_install(upgrade_dir, work_root / "upgrade-install.log")
        if p_upg.returncode != 0:
            fail_state("upgrade_install", f"覆盖升级安装失败 (exit={p_upg.returncode})")
        else:
            if not sentinel_settings.is_file() or sentinel_settings.read_bytes() != sentinel_payload:
                fail_state("upgrade_install", "覆盖升级后 Data/settings.json 未按字节保留")
            remained_legacy = [b for b in LEGACY_INSTALLER_BINARIES if (upgrade_dir / b).exists()]
            if remained_legacy:
                fail_state("upgrade_install", f"覆盖升级后未清理旧版残留二进制: {', '.join(remained_legacy)}")
            alive_upg, detail_upg = probe_fn(upgrade_dir / "LyricIsland.exe", [], cwd=upgrade_dir)
            if not alive_upg:
                fail_state("upgrade_install", f"覆盖升级后进程启动失败: {detail_upg}")

            # 默认静默卸载：应移除主程序但保留 Data/settings.json
            p_uninst = run_silent_uninstall(upgrade_dir, work_root / "upgrade-uninstall.log", purge_data=False)
            if p_uninst.returncode != 0:
                fail_state("upgrade_install", f"默认静默卸载失败 (exit={p_uninst.returncode})")
            else:
                if os.name == "nt" and run_cmd is None:
                    time.sleep(2.0)
                remained_bins = [
                    b for b in ("LyricIsland.exe", "LyricIsland.Center.exe", "dotisle_core.dll") if (upgrade_dir / b).exists()
                ]
                if remained_bins:
                    fail_state("upgrade_install", f"默认静默卸载后残留主二进制: {', '.join(remained_bins)}")
                if not sentinel_settings.is_file() or sentinel_settings.read_bytes() != sentinel_payload:
                    fail_state("upgrade_install", "默认静默卸载误删或篡改了 Data/settings.json")

            # 重新安装并执行 /PURGEDATA 卸载：必须彻底清除 Data/settings.json
            p_reinst = run_silent_install(upgrade_dir, work_root / "reinstall-for-purge.log")
            if p_reinst.returncode != 0:
                fail_state("upgrade_install", f"/PURGEDATA 前重装失败 (exit={p_reinst.returncode})")
            else:
                p_purge = run_silent_uninstall(upgrade_dir, work_root / "upgrade-purge-uninstall.log", purge_data=True)
                if p_purge.returncode != 0:
                    fail_state("upgrade_install", f"/PURGEDATA 静默卸载失败 (exit={p_purge.returncode})")
                else:
                    if os.name == "nt" and run_cmd is None:
                        time.sleep(2.0)
                    if sentinel_settings.exists():
                        fail_state("upgrade_install", "/PURGEDATA 静默卸载后仍残留 Data/settings.json")
    finally:
        if tmp_ctx is not None:
            tmp_ctx.cleanup()

    return res


def _parse_retry_after_seconds(
    headers_or_raw: Any,
    *,
    now_ts: float | None = None,
    max_delay_s: float | None = None,
) -> float | None:
    """解析 HTTP 响应头（或原始字符串）中的 Retry-After（秒数或 HTTP-date）与 X-RateLimit-Reset，返回建议等待秒数。"""
    if headers_or_raw is None:
        return None
    now = time.time() if now_ts is None else now_ts

    def _clamp(val: float) -> float:
        out = max(0.0, val)
        return min(out, max_delay_s) if max_delay_s is not None else out

    raw_retry: Any = headers_or_raw if isinstance(headers_or_raw, str) else (
        headers_or_raw.get("Retry-After") if hasattr(headers_or_raw, "get") else None
    )
    if raw_retry is not None:
        val = str(raw_retry).strip()
        if val:
            try:
                return _clamp(float(val))
            except ValueError:
                try:
                    dt = parsedate_to_datetime(val)
                    if dt.tzinfo is None:
                        dt = dt.replace(tzinfo=UTC)
                    return _clamp(dt.timestamp() - now)
                except (TypeError, ValueError, OverflowError):
                    raw_retry = None

    raw_reset = headers_or_raw.get("X-RateLimit-Reset") if hasattr(headers_or_raw, "get") else None
    if raw_reset is not None:
        val = str(raw_reset).strip()
        if val:
            try:
                reset_num = float(val)
                # 大于 1e9 视为 Unix 时间戳，否则视为剩余秒数
                if reset_num > 1_000_000_000:
                    return _clamp(reset_num - now)
                return _clamp(reset_num)
            except ValueError:
                return None
    return None


def _classify_http_error(code: int) -> str:
    if code == 429:
        return "rate_limited_429"
    if code == 418:
        return "waf_blocked_418"
    if code == 404:
        return "not_found_404"
    return f"http_{code}"


def _load_publish_manifest_urls(manifest_paths: list[Path] | None) -> dict[str, dict[str, str]]:
    """从 publish_release_channels.py 产出的结构化 JSON 清单中加载各渠道公开下载直链。"""
    merged: dict[str, dict[str, str]] = {}
    for path in manifest_paths or []:
        if not path.is_file():
            continue
        payload = json.loads(path.read_text(encoding="utf-8"))
        if not isinstance(payload, dict):
            continue
        channels = payload.get("channels")
        if not isinstance(channels, dict):
            continue
        for ch_name, ch_info in channels.items():
            if not isinstance(ch_info, dict) or not ch_info.get("ok"):
                continue
            assets_map = ch_info.get("assets")
            if not isinstance(assets_map, dict):
                continue
            clean_map = {
                str(k): str(v).strip()
                for k, v in assets_map.items()
                if isinstance(k, str) and isinstance(v, str) and v.strip()
            }
            if clean_map:
                merged.setdefault(str(ch_name), {}).update(clean_map)
    return merged


def _metadata_auth_headers(plat: str) -> dict[str, str]:
    """仅在显式允许时为元数据 API 查询构造鉴权头（严禁用于普通 403 附件下载）。"""
    if plat == "github":
        tok = os.environ.get("GH_TOKEN", "").strip() or os.environ.get("GITHUB_TOKEN", "").strip()
        return {"Authorization": f"Bearer {tok}"} if tok else {}
    if plat == "gitcode":
        tok = os.environ.get("GITCODE_TOKEN", "").strip()
        return {"PRIVATE-TOKEN": tok} if tok else {}
    if plat == "gitee":
        tok = os.environ.get("GITEE_TOKEN", "").strip()
        return {"Authorization": f"Bearer {tok}"} if tok else {}
    return {}


def check_public_mirrors(
    repo: Path,
    assets: Path | None,
    version: str,
    platforms: list[str],
    *,
    publish_manifests: list[Path] | None = None,
    max_attempts: int = DEFAULT_MIRROR_MAX_ATTEMPTS,
    max_retries: int | None = None,
    max_backoff_seconds: float = DEFAULT_MIRROR_MAX_BACKOFF_SECONDS,
    sleep_fn: Callable[[float], None] | None = None,
    allow_auth_metadata: bool = False,
) -> dict[str, Any]:
    res: dict[str, Any] = {"ok": True, "platforms": {}}
    sources_path = repo / "Assets" / "UpdateSources.json"
    cfg = json.loads(sources_path.read_text(encoding="utf-8")) if sources_path.is_file() else {}
    tag = f"v{version}"
    manifest_urls = _load_publish_manifest_urls(publish_manifests)
    sleeper = sleep_fn or time.sleep
    effective_attempts = max(1, int(max_retries if max_retries is not None else max_attempts))

    local_hashes: dict[str, str] = {}
    if assets and assets.is_dir():
        for p in assets.iterdir():
            if p.is_file():
                local_hashes[p.name] = sha256_file(p)

    required_ota_assets = (
        f"LyricIsland-{version}-SHA256.txt",
        f"LyricIsland-{version}-Portable.zip",
    )
    extra_dotisle_assets = (
        f"DotIsle-{version}-SHA256.txt",
        f"DotIsle-{version}-Portable.7z",
        f"DotIsle-{version}-Setup.exe",
    )
    has_extra_dotisle_local = any(name in local_hashes for name in extra_dotisle_assets)

    def _target_assets_for_platform(plat: str) -> tuple[str, ...]:
        # 国内镜像（gitee / gitcode）按三源发布契约仅托管 2 个 OTA 附件，
        # 即使 --assets 传入包含全部 5 项产物的 publish/public-release 目录也不得误检 DotIsle-* 安装包，
        # 同时确保 publish_manifest 直链命中生效。
        if plat == "github" and has_extra_dotisle_local:
            return (*extra_dotisle_assets, *required_ota_assets)
        return required_ota_assets

    def _platform_env_token(plat: str) -> str:
        token_env = PLATFORM_TOKEN_ENVS.get(plat, "")
        return os.environ.get(token_env, "").strip() if token_env else ""

    def urlopen_with_retry(
        url: str,
        *,
        plat: str,
        headers: dict[str, str],
        timeout: int,
        reader: Callable[[Any], Any],
        p_res: dict[str, Any],
        allow_waf_token_fallback: bool,
        allow_rate_token_fallback: bool,
    ) -> Any:
        spent_backoff = 0.0
        stats = p_res["retry_stats"]
        env_token = _platform_env_token(plat)
        use_token_fallback = False
        attempt = 0

        while attempt < effective_attempts:
            req_headers = dict(headers)
            if use_token_fallback and env_token:
                req_headers.update(_metadata_auth_headers(plat))
                req_headers["Authorization"] = f"Bearer {env_token}"
            req = urllib.request.Request(url, headers=req_headers)
            try:
                with urllib.request.urlopen(req, timeout=timeout) as resp:
                    return reader(resp)
            except urllib.error.HTTPError as exc:
                status = exc.code
                cat = _classify_http_error(status)
                if cat not in p_res["error_categories"]:
                    p_res["error_categories"].append(cat)

                retry_hdr = exc.headers.get("Retry-After") if exc.headers else None
                reset_hdr = exc.headers.get("X-RateLimit-Reset") if exc.headers else None
                stats["last_http_status"] = status
                if retry_hdr is not None:
                    stats["last_retry_after"] = str(retry_hdr)
                if reset_hdr is not None:
                    stats["last_ratelimit_reset"] = str(reset_hdr)

                # 匿名 WAF 418 或元数据限流且存在只读令牌时自动回退鉴权（绝不记录令牌值；下载 403 始终 fail-closed）
                can_fallback = (
                    bool(env_token)
                    and not use_token_fallback
                    and (
                        (status == 418 and allow_waf_token_fallback)
                        or (status in (403, 429) and allow_rate_token_fallback)
                    )
                )
                if can_fallback:
                    use_token_fallback = True
                    p_res["auth_fallback_used"] = True
                    continue

                attempt += 1
                retryable = status in (418, 429) or 500 <= status < 600
                if not retryable or attempt >= effective_attempts:
                    raise

                parsed_wait = _parse_retry_after_seconds(exc.headers)
                if parsed_wait is None:
                    wait_sec = DEFAULT_MIRROR_INITIAL_BACKOFF_SECONDS * (2 ** (attempt - 1))
                else:
                    wait_sec = parsed_wait
                remaining_budget = max_backoff_seconds - spent_backoff
                if wait_sec > remaining_budget:
                    raise urllib.error.HTTPError(
                        url,
                        status,
                        f"{exc.reason} (Retry-After={wait_sec:.1f}s 超过剩余退避预算 {remaining_budget:.1f}s)",
                        exc.headers,
                        None,
                    ) from exc
                if wait_sec > 0:
                    sleeper(wait_sec)
                    spent_backoff += wait_sec
                p_res["retries"] = p_res.get("retries", 0) + 1
                stats["retries"] = p_res["retries"]
                stats["retry_backoff_seconds"] = round(spent_backoff, 3)
            except (urllib.error.URLError, TimeoutError, OSError):
                if "network_error" not in p_res["error_categories"]:
                    p_res["error_categories"].append("network_error")
                attempt += 1
                if attempt >= effective_attempts:
                    raise
                wait_sec = DEFAULT_MIRROR_INITIAL_BACKOFF_SECONDS * (2 ** (attempt - 1))
                remaining_budget = max_backoff_seconds - spent_backoff
                if wait_sec > remaining_budget:
                    raise
                if wait_sec > 0:
                    sleeper(wait_sec)
                    spent_backoff += wait_sec
                p_res["retries"] = p_res.get("retries", 0) + 1
                stats["retries"] = p_res["retries"]
                stats["retry_backoff_seconds"] = round(spent_backoff, 3)
        raise RuntimeError(f"请求 {url} 超过最大重试次数")

    def fetch_json(url: str, *, plat: str, p_res: dict[str, Any]) -> dict[str, Any]:
        headers = {
            "User-Agent": MIRROR_USER_AGENT,
            "Accept": "application/json, */*",
        }
        if allow_auth_metadata:
            headers.update(_metadata_auth_headers(plat))
        return urlopen_with_retry(
            url,
            plat=plat,
            headers=headers,
            timeout=20,
            reader=lambda resp: json.loads(resp.read().decode("utf-8", errors="replace")),
            p_res=p_res,
            allow_waf_token_fallback=True,
            allow_rate_token_fallback=True,
        )

    def fetch_anonymous_sha256(url: str, *, plat: str, p_res: dict[str, Any]) -> str:
        # 严格匿名下载：默认仅携带 User-Agent，禁止任何 Authorization / PRIVATE-TOKEN / Cookie 头（仅 418 WAF 允许回退只读令牌）
        anon_headers = {
            "User-Agent": MIRROR_USER_AGENT,
            "Accept": "application/json, */*",
        }

        def _hash_stream(resp: Any) -> str:
            h = hashlib.sha256()
            for chunk in iter(lambda: resp.read(256 * 1024), b""):
                h.update(chunk)
            return h.hexdigest().upper()

        return urlopen_with_retry(
            url,
            plat=plat,
            headers=anon_headers,
            timeout=60,
            reader=_hash_stream,
            p_res=p_res,
            allow_waf_token_fallback=True,
            allow_rate_token_fallback=False,
        )

    def parse_owner_repo(raw_val: str) -> str:
        raw_val = (raw_val or "").strip().rstrip("/").removesuffix(".git")
        if "://" in raw_val:
            parts = [p for p in raw_val.split("/") if p]
            return f"{parts[-2]}/{parts[-1]}" if len(parts) >= 2 else ""
        return raw_val

    for plat in platforms:
        p_res: dict[str, Any] = {
            "ok": True,
            "errors": [],
            "error_categories": [],
            "auth_fallback_used": False,
            "retries": 0,
            "checked_assets": {},
            "asset_diagnostics": {},
            "url_source": "",
            "retry_stats": {"retries": 0, "retry_backoff_seconds": 0.0},
        }
        if plat == "github":
            owner_repo = parse_owner_repo(cfg.get("githubRepository") or cfg.get("githubRepo") or "Heiamer/DotIsle")
            api_url = f"https://api.github.com/repos/{owner_repo}/releases/tags/{tag}" if owner_repo else ""
        elif plat == "gitcode":
            owner_repo = parse_owner_repo(cfg.get("gitcodeRepository") or cfg.get("gitcodeRepo") or "")
            api_url = f"https://api.gitcode.com/api/v5/repos/{owner_repo}/releases/tags/{tag}" if owner_repo else ""
        elif plat == "gitee":
            owner_repo = parse_owner_repo(cfg.get("giteeRepository") or cfg.get("giteeRepo") or "")
            api_url = f"https://gitee.com/api/v5/repos/{owner_repo}/releases/tags/{tag}" if owner_repo else ""
        else:
            p_res["ok"] = False
            p_res["errors"].append(f"未知平台: {plat}")
            res["platforms"][plat] = p_res
            res["ok"] = False
            continue

        platform_targets = _target_assets_for_platform(plat)
        direct_urls = manifest_urls.get(plat, {})
        has_complete_manifest = all(bool(direct_urls.get(name)) for name in platform_targets)

        if not has_complete_manifest and not api_url:
            p_res["ok"] = False
            p_res["errors"].append(f"UpdateSources.json 未配置 {plat} 仓库地址")
            res["platforms"][plat] = p_res
            res["ok"] = False
            continue

        try:
            if has_complete_manifest:
                asset_urls = dict(direct_urls)
                p_res["url_source"] = "publish_manifest"
            else:
                rel = fetch_json(api_url, plat=plat, p_res=p_res)
                remote_assets = rel.get("assets", []) if isinstance(rel, dict) else []
                asset_urls = {
                    item.get("name"): item.get("browser_download_url")
                    for item in remote_assets
                    if isinstance(item, dict)
                }
                p_res["url_source"] = "api"

            for aname in platform_targets:
                dl = asset_urls.get(aname)
                local_hash = local_hashes.get(aname)
                if not dl or not local_hash:
                    p_res["ok"] = False
                    if "not_found_404" not in p_res["error_categories"]:
                        p_res["error_categories"].append("not_found_404")
                    p_res["checked_assets"][aname] = False
                    p_res["asset_diagnostics"][aname] = "missing_remote_or_local"
                    p_res["errors"].append(f"{plat} 或本地缺少发布附件 {aname}")
                    continue
                try:
                    remote_hash = fetch_anonymous_sha256(dl, plat=plat, p_res=p_res)
                    matches = remote_hash == local_hash
                    p_res["checked_assets"][aname] = matches
                    if matches:
                        p_res["asset_diagnostics"][aname] = "ok"
                    else:
                        p_res["ok"] = False
                        if "hash_mismatch" not in p_res["error_categories"]:
                            p_res["error_categories"].append("hash_mismatch")
                        p_res["asset_diagnostics"][aname] = "hash_mismatch"
                        p_res["errors"].append(f"{plat} 附件 {aname} 哈希与本地不一致")
                except urllib.error.HTTPError as exc:
                    cat = _classify_http_error(exc.code)
                    p_res["ok"] = False
                    p_res["checked_assets"][aname] = False
                    p_res["asset_diagnostics"][aname] = cat
                    p_res["errors"].append(f"{plat} 下载附件 {aname} 失败 [{cat}]: HTTP {exc.code}")
                except (urllib.error.URLError, TimeoutError, OSError) as exc:
                    p_res["ok"] = False
                    p_res["checked_assets"][aname] = False
                    p_res["asset_diagnostics"][aname] = "network_error"
                    p_res["errors"].append(f"{plat} 下载附件 {aname} 网络异常: {exc}")
        except urllib.error.HTTPError as exc:
            cat = _classify_http_error(exc.code)
            p_res["ok"] = False
            p_res["errors"].append(f"访问 {plat} Release API 失败 [{cat}]: HTTP {exc.code}")
        except (urllib.error.URLError, TimeoutError, ValueError, OSError) as exc:
            p_res["ok"] = False
            p_res["errors"].append(f"访问 {plat} 失败: {exc}")

        if not p_res["ok"]:
            res["ok"] = False
        res["platforms"][plat] = p_res

    return res


def main(argv: list[str] | None = None) -> int:
    ap = argparse.ArgumentParser(description="DotIsle C++ 3.0 发布全链路 E2E 验收脚本")
    ap.add_argument("--repo", required=True, help="仓库根目录")
    ap.add_argument("--version", required=True, help="目标版本号（不带 v，如 6.0.0）")
    ap.add_argument("--runtime", help="已组装的运行时目录（含正式二进制白名单）")
    ap.add_argument("--assets", help="发布归档输出目录（含 Portable/Setup/SHA256）")
    ap.add_argument("--setup-exe", help="安装器路径（配合 --verify-installer-states 执行三态验收）")
    ap.add_argument("--verify-installer-states", action="store_true", help="对安装器执行洁净安装/覆盖升级/损坏配置恢复三态实机验收")
    ap.add_argument("--live-smoke", action="store_true", help="在隔离临时目录实际冷启动 LyricIsland.exe 验证不崩溃")
    ap.add_argument("--generate-inventory", action="store_true", help="为运行时目录生成兼容旧版 5.5.6 OTA 的 Assets/RuntimeFiles.json")
    ap.add_argument("--public", nargs="*", choices=["github", "gitcode", "gitee"], help="匿名回验已发布的公开镜像源")
    ap.add_argument("--public-only", action="store_true", help="仅使用本地 OTA 文件回验公开镜像")
    ap.add_argument("--publish-manifest", action="append", default=[], help="由 publish_release_channels.py 生成的公开直链清单 JSON（可重复传入）")
    ap.add_argument("--allow-auth-metadata", action="store_true", help="仅在查询元数据 API 时允许使用环境变量令牌（附件下载始终强制匿名）")
    ap.add_argument("--max-mirror-attempts", type=int, default=DEFAULT_MIRROR_MAX_ATTEMPTS, help="公开镜像校验最大尝试次数")
    ap.add_argument("--max-mirror-backoff", type=float, default=DEFAULT_MIRROR_MAX_BACKOFF_SECONDS, help="公开镜像校验最大累计退避秒数")
    ap.add_argument("--report", help="JSON 报告输出路径")
    args = ap.parse_args(argv)

    if args.public_only and (not args.public or not args.assets or args.runtime or args.generate_inventory or args.verify_installer_states):
        ap.error("--public-only 需要 --public 和 --assets，且不能与运行时或安装器检查同时使用")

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
        "timestamp_utc": datetime.now(UTC).isoformat(),
        "version": args.version,
        "repo": str(repo),
        "gates": {},
        "ok": True,
    }

    if not args.public_only and not (args.verify_installer_states and not args.runtime and not args.assets):
        report["gates"]["source"] = check_source_gate(repo, args.version)
    if args.runtime:
        rt = Path(args.runtime).resolve()
        report["gates"]["runtime"] = check_runtime_gate(rt)
        if args.live_smoke and report["gates"]["runtime"]["ok"]:
            report["gates"]["live_smoke"] = run_live_smoke(rt, expected_version=args.version)
    if args.assets and not args.public_only:
        report["gates"]["assets"] = check_assets_gate(
            Path(args.assets).resolve(),
            args.version,
            live_probes=bool(args.live_smoke),
        )
    if args.verify_installer_states:
        setup_path = (
            Path(args.setup_exe).resolve()
            if args.setup_exe
            else (
                Path(args.assets).resolve() / f"DotIsle-{args.version}-Setup.exe"
                if args.assets
                else Path(f"DotIsle-{args.version}-Setup.exe")
            )
        )
        report["gates"]["installer_states"] = verify_installer_states(setup_path, args.version)
    if args.public:
        assets_dir = Path(args.assets).resolve() if args.assets else None
        manifest_paths = [Path(p).resolve() for p in args.publish_manifest]
        report["gates"]["public_mirrors"] = check_public_mirrors(
            repo,
            assets_dir,
            args.version,
            args.public,
            publish_manifests=manifest_paths,
            max_attempts=args.max_mirror_attempts,
            max_backoff_seconds=args.max_mirror_backoff,
            allow_auth_metadata=bool(args.allow_auth_metadata),
        )

    report["ok"] = bool(report["gates"]) and all(g.get("ok", False) for g in report["gates"].values())

    if args.report:
        rp = Path(args.report)
        rp.parent.mkdir(parents=True, exist_ok=True)
        rp.write_text(json.dumps(report, ensure_ascii=False, indent=2), encoding="utf-8")

    print(json.dumps(report, ensure_ascii=False, indent=2))
    return 0 if report["ok"] else 1


if __name__ == "__main__":
    sys.exit(main())
