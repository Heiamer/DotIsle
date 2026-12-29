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
    for name in ("7z", "7zz", "7za"):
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


def extract_7z_archive(archive_path: Path, dest_dir: Path) -> str:
    """将 .7z 归档解压至隔离目录；缺少解压能力或归档损坏时 fail-closed 抛错。"""
    seven_zip = find_7z_executable()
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
            detail = (proc.stderr or proc.stdout).strip().splitlines()
            summary = detail[-1] if detail else f"exit={proc.returncode}"
            raise RuntimeError(f"7z 解压校验失败 ({archive_path.name}): {summary}")
        return "7z-cli"

    try:
        import py7zr  # type: ignore[import-not-found]
    except ImportError as exc:
        raise RuntimeError(
            "缺少系统 7z 可执行工具且未安装 py7zr，无法解压校验 .7z 归档完整性（fail-closed）"
        ) from exc

    try:
        with py7zr.SevenZipFile(archive_path, mode="r") as zf:
            zf.extractall(path=dest_dir)
    except Exception as exc:
        raise RuntimeError(f"py7zr 解压校验失败 ({archive_path.name}): {exc}") from exc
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


def check_runtime_gate(runtime: Path) -> dict[str, Any]:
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
    if desktop_dll.is_file() and os.name == "nt":
        try:
            os.add_dll_directory(str(runtime))
            lib = ctypes.WinDLL(str(desktop_dll))
            missing_syms = [sym for sym in REQUIRED_DESKTOP_EXPORTS if not hasattr(lib, sym)]
            res["desktop_exports_checked"] = len(REQUIRED_DESKTOP_EXPORTS)
            if missing_syms:
                res["ok"] = False
                res["errors"].append(f"dotisle_desktop.dll 缺少导出符号: {', '.join(missing_syms)}")
        except OSError as exc:
            res["ok"] = False
            res["errors"].append(f"加载 dotisle_desktop.dll 失败: {exc}")

    return res


def _is_windows() -> bool:
    return os.name == "nt"


def run_live_smoke(
    runtime: Path,
    *,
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

            # 2. 探测 state 快照确认主循环存活
            try:
                state_resp = request_fn(pipe_name, "state", None, timeout_s=5.0, connect_timeout_s=2.0)
                if state_resp.get("success") is True:
                    res["state_ok"] = True
                    res["state_version"] = state_resp.get("version")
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


def check_assets_gate(assets: Path, version: str) -> dict[str, Any]:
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

    # 2. 严格校验主便携 7z 归档：真实解包校验归档完整性、唯一顶层目录及全量运行时布局契约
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
            with tempfile.TemporaryDirectory(prefix="dotisle-7z-verify-") as tmp_7z:
                extract_root = Path(tmp_7z)
                try:
                    backend = extract_7z_archive(portable_7z, extract_root)
                    res["archives"][portable_7z_name]["extractor"] = backend
                    top_entries = list(extract_root.iterdir())
                    top_dirs_7z = [p for p in top_entries if p.is_dir()]
                    root_files_7z = [p.name for p in top_entries if p.is_file()]
                    if root_files_7z or len(top_dirs_7z) != 1:
                        res["ok"] = False
                        res["errors"].append(
                            f"{portable_7z_name} 必须包含唯一顶层目录，"
                            f"实际 top_dirs={[p.name for p in top_dirs_7z]}, root_files={root_files_7z[:3]}"
                        )
                    else:
                        extracted_runtime = top_dirs_7z[0]
                        extracted_files = [p for p in extracted_runtime.rglob("*") if p.is_file()]
                        res["archives"][portable_7z_name]["file_count"] = len(extracted_files)
                        layout_res = verify_runtime_layout(extracted_runtime, VERIFICATION_CONTRACT)
                        if not layout_res["ok"]:
                            res["ok"] = False
                            for err in layout_res["errors"]:
                                res["errors"].append(f"{portable_7z_name} 布局校验失败: {err}")
                except (RuntimeError, OSError, subprocess.SubprocessError) as exc:
                    res["ok"] = False
                    res["errors"].append(f"{portable_7z_name} 归档损坏或解包校验失败: {exc}")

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
                res["archives"][compat_zip_name] = {"file_count": len(file_entries)}
                if not file_entries:
                    res["ok"] = False
                    res["errors"].append(f"{compat_zip.name} 为空归档")
                top_dirs = {n.split("/")[0] for n in file_entries if "/" in n}
                root_files = [n for n in file_entries if "/" not in n]
                if root_files or len(top_dirs) != 1:
                    res["ok"] = False
                    res["errors"].append(
                        f"{compat_zip.name} 必须包含唯一顶层目录（兼容旧版 5.5.6 OTA），"
                        f"实际 top_dirs={sorted(top_dirs)}, root_files={root_files[:3]}"
                    )
                else:
                    prefix = next(iter(top_dirs)) + "/"
                    inv_entry = prefix + "Assets/RuntimeFiles.json"
                    actual_rels = {
                        n[len(prefix) :] for n in file_entries if n.startswith(prefix) and n != inv_entry
                    }
                    if inv_entry not in zf.namelist():
                        res["ok"] = False
                        res["errors"].append(f"{compat_zip.name} 缺少 {inv_entry}（旧版 5.5.6 OTA 必检清单）")
                    else:
                        try:
                            inv = json.loads(zf.read(inv_entry).decode("utf-8"))
                        except (ValueError, UnicodeDecodeError) as exc:
                            res["ok"] = False
                            res["errors"].append(f"{compat_zip.name} 的 RuntimeFiles.json 解析失败: {exc}")
                            inv = None
                        if not isinstance(inv, dict):
                            res["ok"] = False
                            res["errors"].append(f"{compat_zip.name} 的 RuntimeFiles.json 必须为对象")
                        else:
                            if (
                                not isinstance(inv.get("schemaVersion"), int)
                                or isinstance(inv.get("schemaVersion"), bool)
                                or inv.get("schemaVersion") != 1
                                or inv.get("product") != "DotIsle"
                                or inv.get("version") != version
                            ):
                                res["ok"] = False
                                res["errors"].append(f"{compat_zip.name} 的 RuntimeFiles.json 元数据不匹配")
                            declared = inv.get("files")
                            if not isinstance(declared, dict):
                                res["ok"] = False
                                res["errors"].append(f"{compat_zip.name} 的 RuntimeFiles.json 缺少有效的 files 映射")
                            elif set(declared.keys()) != actual_rels:
                                res["ok"] = False
                                res["errors"].append(f"{compat_zip.name} 文件列表与 RuntimeFiles.json 不一致")
                            else:
                                for rel_path, expected_hash in declared.items():
                                    actual_hash = hashlib.sha256(zf.read(prefix + rel_path)).hexdigest().lower()
                                    if str(expected_hash).lower() != actual_hash:
                                        res["ok"] = False
                                        res["errors"].append(
                                            f"{compat_zip.name} 内文件 {rel_path} 哈希与 RuntimeFiles.json 不一致"
                                        )

                    for req_rel in REQUIRED_RUNTIME_PATHS:
                        has_path = req_rel in actual_rels or any(
                            p.startswith(req_rel + "/") for p in actual_rels
                        )
                        if not has_path:
                            res["ok"] = False
                            res["errors"].append(f"{compat_zip.name} 缺少必需随包资源或字体文件: {req_rel}")

                    if VERIFICATION_CONTRACT.require_wav_in_sounds and not any(
                        p.startswith("Assets/Sounds/") and p.lower().endswith(".wav") for p in actual_rels
                    ):
                        res["ok"] = False
                        res["errors"].append(f"{compat_zip.name} 的 Assets/Sounds 目录缺少 .wav 音频资源")

                    # 复用 verify_runtime_layout 规则：拦截根目录非白名单 .exe/.dll 与 Data/ 私密数据泄漏
                    root_bins = {
                        p
                        for p in actual_rels
                        if "/" not in p and Path(p).suffix.lower() in {".exe", ".dll"}
                    }
                    extra_bins = sorted(root_bins - REQUIRED_BINARIES)
                    if extra_bins:
                        res["ok"] = False
                        res["errors"].append(
                            f"{compat_zip.name} 根目录存在非白名单二进制: {', '.join(extra_bins)}"
                        )
                    leaked_data = sorted(
                        p
                        for p in actual_rels
                        if p.startswith("Data/")
                        and Path(p).suffix.lower() in VERIFICATION_CONTRACT.leaked_data_extensions
                    )
                    if leaked_data:
                        res["ok"] = False
                        res["errors"].append(
                            f"{compat_zip.name} 检测到私有数据文件泄漏: {', '.join(leaked_data[:8])}"
                        )

                names = {Path(n).name for n in file_entries}
                root_binaries = {n.split("/", 1)[-1] for n in file_entries}
                missing = sorted(REQUIRED_BINARIES - root_binaries)
                if missing:
                    res["ok"] = False
                    res["errors"].append(f"{compat_zip.name} 缺少正式二进制: {', '.join(missing)}")
                bad = sorted(n for n in names if n.lower() in FORBIDDEN_BINARIES)
                if bad:
                    res["ok"] = False
                    res["errors"].append(f"{compat_zip.name} 混入禁止文件: {', '.join(bad)}")
        except (zipfile.BadZipFile, OSError) as exc:
            res["ok"] = False
            res["errors"].append(f"{compat_zip.name} 损坏或无法读取: {exc}")

    return res


def _parse_retry_after_seconds(raw_value: str | None, *, max_delay_s: float = 10.0) -> float | None:
    if not raw_value:
        return None
    text = raw_value.strip()
    if not text:
        return None
    try:
        delay = float(text)
        return max(0.0, min(delay, max_delay_s))
    except ValueError:
        # Not numeric seconds; fall through to RFC 7231 HTTP-date parsing.
        delay = -1.0
    try:
        dt = parsedate_to_datetime(text)
        if dt.tzinfo is None:
            dt = dt.replace(tzinfo=UTC)
        delay = (dt - datetime.now(UTC)).total_seconds()
        return max(0.0, min(delay, max_delay_s))
    except (TypeError, ValueError, OverflowError):
        return None


def _classify_http_error(code: int) -> str:
    if code == 429:
        return "rate_limited_429"
    if code == 418:
        return "waf_blocked_418"
    if code == 404:
        return "not_found_404"
    return f"http_{code}"


def check_public_mirrors(
    repo: Path,
    assets: Path | None,
    version: str,
    platforms: list[str],
    *,
    max_retries: int = 3,
    sleep_fn: Callable[[float], None] | None = None,
) -> dict[str, Any]:
    res: dict[str, Any] = {"ok": True, "platforms": {}}
    sources_path = repo / "Assets" / "UpdateSources.json"
    cfg = json.loads(sources_path.read_text(encoding="utf-8")) if sources_path.is_file() else {}
    tag = f"v{version}"
    sleeper = sleep_fn or time.sleep

    local_hashes: dict[str, str] = {}
    if assets and assets.is_dir():
        for p in assets.iterdir():
            if p.is_file():
                local_hashes[p.name] = sha256_file(p)

    required_mirror_assets = (
        f"DotIsle-{version}-SHA256.txt",
        f"DotIsle-{version}-Portable.7z",
        f"DotIsle-{version}-Setup.exe",
        f"LyricIsland-{version}-SHA256.txt",
        f"LyricIsland-{version}-Portable.zip",
    )

    def _build_headers(token: str | None) -> dict[str, str]:
        headers = {
            "User-Agent": MIRROR_USER_AGENT,
            "Accept": "application/json, */*",
        }
        if token:
            headers["Authorization"] = f"Bearer {token}"
        return headers

    def _open_with_retry(
        url: str,
        *,
        plat: str,
        timeout: int,
        p_res: dict[str, Any],
    ) -> bytes:
        token_env = PLATFORM_TOKEN_ENVS.get(plat, "")
        env_token = os.environ.get(token_env, "").strip() if token_env else ""
        use_token = False
        last_exc: Exception | None = None

        for attempt in range(max_retries):
            req = urllib.request.Request(
                url,
                headers=_build_headers(env_token if use_token else None),
            )
            try:
                with urllib.request.urlopen(req, timeout=timeout) as resp:
                    return resp.read()
            except urllib.error.HTTPError as exc:
                last_exc = exc
                category = _classify_http_error(exc.code)
                if category not in p_res["error_categories"]:
                    p_res["error_categories"].append(category)

                # 匿名限流/WAF 拦截且环境变量存在只读令牌时自动回退鉴权（绝不记录令牌值）
                if exc.code in (403, 418, 429) and env_token and not use_token:
                    use_token = True
                    p_res["auth_fallback_used"] = True
                    continue

                if exc.code in (418, 429, 500, 502, 503, 504) and attempt + 1 < max_retries:
                    retry_after = None
                    if exc.headers is not None:
                        retry_after = _parse_retry_after_seconds(exc.headers.get("Retry-After"))
                    delay = retry_after if retry_after is not None else min(1.0 * (2**attempt), 8.0)
                    p_res["retries"] = p_res.get("retries", 0) + 1
                    sleeper(delay)
                    continue
                raise
            except (urllib.error.URLError, TimeoutError, OSError) as exc:
                last_exc = exc
                if "network_error" not in p_res["error_categories"]:
                    p_res["error_categories"].append("network_error")
                if attempt + 1 < max_retries:
                    p_res["retries"] = p_res.get("retries", 0) + 1
                    sleeper(min(1.0 * (2**attempt), 8.0))
                    continue
                raise

        if last_exc is not None:
            raise last_exc
        raise RuntimeError(f"请求 {plat} 失败且无详细异常")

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

        if not api_url:
            p_res["ok"] = False
            p_res["errors"].append(f"UpdateSources.json 未配置 {plat} 仓库地址")
            res["platforms"][plat] = p_res
            res["ok"] = False
            continue

        try:
            raw_json = _open_with_retry(api_url, plat=plat, timeout=20, p_res=p_res)
            rel = json.loads(raw_json.decode("utf-8", errors="replace"))
            remote_assets = rel.get("assets", []) if isinstance(rel, dict) else []
            asset_urls = {
                item.get("name"): item.get("browser_download_url")
                for item in remote_assets
                if isinstance(item, dict)
            }
            for aname in required_mirror_assets:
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
                    data = _open_with_retry(dl, plat=plat, timeout=60, p_res=p_res)
                    remote_hash = hashlib.sha256(data).hexdigest().upper()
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


def main() -> int:
    ap = argparse.ArgumentParser(description="DotIsle C++ 3.0 发布全链路 E2E 验收脚本")
    ap.add_argument("--repo", required=True, help="仓库根目录")
    ap.add_argument("--version", required=True, help="目标版本号（不带 v，如 6.0.0）")
    ap.add_argument("--runtime", help="已组装的运行时目录（含正式二进制白名单）")
    ap.add_argument("--assets", help="发布归档输出目录（含 Portable/Setup/SHA256）")
    ap.add_argument("--live-smoke", action="store_true", help="在隔离临时目录实际冷启动 LyricIsland.exe 验证不崩溃")
    ap.add_argument("--generate-inventory", action="store_true", help="为运行时目录生成兼容旧版 5.5.6 OTA 的 Assets/RuntimeFiles.json")
    ap.add_argument("--public", nargs="*", choices=["github", "gitcode", "gitee"], help="匿名回验已发布的公开镜像源")
    ap.add_argument("--public-only", action="store_true", help="仅使用本地 OTA 文件回验公开镜像")
    ap.add_argument("--report", help="JSON 报告输出路径")
    args = ap.parse_args()

    if args.public_only and (not args.public or not args.assets or args.runtime or args.generate_inventory):
        ap.error("--public-only 需要 --public 和 --assets，且不能与运行时检查同时使用")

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

    if not args.public_only:
        report["gates"]["source"] = check_source_gate(repo, args.version)
    if args.runtime:
        rt = Path(args.runtime).resolve()
        report["gates"]["runtime"] = check_runtime_gate(rt)
        if args.live_smoke and report["gates"]["runtime"]["ok"]:
            report["gates"]["live_smoke"] = run_live_smoke(rt)
    if args.assets and not args.public_only:
        report["gates"]["assets"] = check_assets_gate(Path(args.assets).resolve(), args.version)
    if args.public:
        assets_dir = Path(args.assets).resolve() if args.assets else None
        report["gates"]["public_mirrors"] = check_public_mirrors(repo, assets_dir, args.version, args.public)

    report["ok"] = all(g.get("ok", False) for g in report["gates"].values())

    if args.report:
        rp = Path(args.report)
        rp.parent.mkdir(parents=True, exist_ok=True)
        rp.write_text(json.dumps(report, ensure_ascii=False, indent=2), encoding="utf-8")

    print(json.dumps(report, ensure_ascii=False, indent=2))
    return 0 if report["ok"] else 1


if __name__ == "__main__":
    sys.exit(main())
