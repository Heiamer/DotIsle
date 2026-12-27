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
import http.client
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
from datetime import UTC, datetime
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
ZIP_MAGICS = (b"PK\x03\x04", b"PK\x05\x06", b"PK\x07\x08")
PE_MAGIC = b"MZ"
HTML_PREFIXES = (b"<!doctype html", b"<html", b"<head", b"<script", b"<title", b"<body")


def _validate_remote_payload(
    asset_name: str,
    head_sample: bytes,
    content_type: str,
    *,
    is_manifest: bool,
) -> None:
    """拦截 HTTP 200 返回的 HTML 落地页/错误页以及魔数不符的伪造二进制产物。"""
    ct_lower = content_type.lower()
    if "text/html" in ct_lower or "application/xhtml+xml" in ct_lower:
        raise ValueError(f"远端 {asset_name} 返回 HTML 响应（Content-Type={content_type!r}），疑似落地页或防盗链拦截")

    probe = head_sample.lstrip()[:64].lower()
    if any(probe.startswith(prefix) for prefix in HTML_PREFIXES):
        raise ValueError(f"远端 {asset_name} 内容以 HTML 标签开头，疑似错误页或登录页冒充产物")

    if is_manifest:
        return

    lower_name = asset_name.lower()
    if lower_name.endswith(".zip"):
        if not any(head_sample.startswith(magic) for magic in ZIP_MAGICS):
            raise ValueError(f"远端 {asset_name} 魔数头无效（非合法 ZIP 归档）")
    elif lower_name.endswith(".7z"):
        if not head_sample.startswith(SEVENZIP_MAGIC):
            raise ValueError(f"远端 {asset_name} 魔数头无效（非合法 7z 归档）")
    elif lower_name.endswith(".exe") and not head_sample.startswith(PE_MAGIC):
        raise ValueError(f"远端 {asset_name} 魔数头无效（非合法 Windows PE/MZ 可执行文件）")


def parse_sha256_manifest_text_strict(text: str) -> tuple[dict[str, str], list[str]]:
    entries: dict[str, str] = {}
    seen_lower: dict[str, str] = {}
    invalid_lines: list[str] = []
    for lineno, raw in enumerate(text.splitlines(), start=1):
        line = raw.strip()
        if not line:
            continue
        m = re.match(r"^([0-9a-fA-F]{64})\s+\*?(.+)$", line)
        if m:
            name = m.group(2).strip()
            lower_name = name.lower()
            if (
                not name
                or name in {".", ".."}
                or any(c in name for c in "/\\:\0")
                or name in entries
                or lower_name in seen_lower
            ):
                invalid_lines.append(f"第 {lineno} 行文件名无效、重复或大小写冲突: {name[:80]}")
                continue
            entries[name] = m.group(1).upper()
            seen_lower[lower_name] = name
        else:
            invalid_lines.append(f"第 {lineno} 行格式无效: {line[:80]}")
    return entries, invalid_lines


def parse_sha256_manifest_strict(path: Path) -> tuple[dict[str, str], list[str]]:
    return parse_sha256_manifest_text_strict(path.read_text(encoding="utf-8", errors="replace"))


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


def run_live_smoke(runtime: Path) -> dict[str, Any]:
    res: dict[str, Any] = {"ok": True, "errors": []}
    if os.name != "nt":
        return {
            "ok": False,
            "errors": [f"隔离冷启动实跑探针仅支持 Windows（当前平台: {sys.platform}），拒绝静默跳过"],
        }
    with tempfile.TemporaryDirectory(prefix="dotisle-e2e-smoke-") as tmp:
        isolated = Path(tmp) / "DotIsle"
        shutil.copytree(runtime, isolated)
        launcher = isolated / "LyricIsland.exe"
        proc = subprocess.Popen([str(launcher)], cwd=isolated)
        try:
            time.sleep(2.5)
            code = proc.poll()
            if code is not None:
                res["ok"] = False
                res["errors"].append(f"隔离冷启动在 2.5s 内异常退出 (exit={code})")
            else:
                res["pid"] = proc.pid
                res["alive_after_sec"] = 2.5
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

    # 2. 严格校验主便携 7z 归档存在且非空、魔数头合法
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


def _expected_public_mirror_assets(version: str, platform: str) -> tuple[dict[str, list[str]], list[str]]:
    """返回指定平台预期的 (manifest -> 必检产物列表映射, 全部预期二进制归档列表)。"""
    compat_zip = f"LyricIsland-{version}-Portable.zip"
    portable_7z = f"DotIsle-{version}-Portable.7z"
    source_zip = f"DotIsle-{version}-Source.zip"
    setup_exe = f"DotIsle-{version}-Setup.exe"
    dot_manifest = f"DotIsle-{version}-SHA256.txt"
    compat_manifest = f"LyricIsland-{version}-SHA256.txt"

    if platform == "github":
        return (
            {
                dot_manifest: [portable_7z, compat_zip, source_zip, setup_exe],
                compat_manifest: [compat_zip],
            },
            [portable_7z, compat_zip, source_zip, setup_exe],
        )
    return (
        {
            compat_manifest: [compat_zip],
        },
        [compat_zip],
    )


ALLOWED_REMOTE_URL_SCHEMES = frozenset({"http", "https"})
MAX_RELEASE_JSON_BYTES = 10 * 1024 * 1024
MAX_MANIFEST_CAPTURE_BYTES = 4 * 1024 * 1024


def _validate_remote_url(url: str) -> str:
    parsed = urllib.parse.urlparse(url)
    scheme = (parsed.scheme or "").lower()
    if scheme not in ALLOWED_REMOTE_URL_SCHEMES or not parsed.netloc:
        raise ValueError(f"拒绝非 HTTP/HTTPS 远端 URL（仅允许 http/https）: {url!r}")
    return url


class _SafeHttpRedirectHandler(urllib.request.HTTPRedirectHandler):
    def redirect_request(
        self,
        req: urllib.request.Request,
        fp: Any,
        code: int,
        msg: str,
        headers: Any,
        newurl: str,
    ) -> urllib.request.Request | None:
        _validate_remote_url(newurl)
        return super().redirect_request(req, fp, code, msg, headers, newurl)


def check_public_mirrors(
    repo: Path,
    assets: Path | None,
    version: str,
    platforms: list[str],
    *,
    api_base_overrides: dict[str, str] | None = None,
    timeout: float = 20.0,
    download_timeout: float = 60.0,
) -> dict[str, Any]:
    res: dict[str, Any] = {"ok": True, "platforms": {}}
    if not platforms:
        return {"ok": False, "errors": ["未指定任何公开镜像校验平台"], "platforms": {}}

    sources_path = repo / "Assets" / "UpdateSources.json"
    cfg = json.loads(sources_path.read_text(encoding="utf-8")) if sources_path.is_file() else {}
    tag = f"v{version}"
    overrides = api_base_overrides or {}
    opener = urllib.request.build_opener(_SafeHttpRedirectHandler())

    local_hashes: dict[str, str] = {}
    if assets and assets.is_dir():
        for p in assets.iterdir():
            if p.is_file():
                local_hashes[p.name] = sha256_file(p)

    def _parse_content_length(raw_hdr: str | None) -> int | None:
        if raw_hdr is None:
            return None
        try:
            expected_len = int(raw_hdr.strip())
        except ValueError as exc:
            raise ValueError(f"非法 Content-Length 响应头: {raw_hdr!r}") from exc
        if expected_len < 0:
            raise ValueError(f"非法负值 Content-Length 响应头: {raw_hdr!r}")
        return expected_len

    def fetch_json(url: str, *, max_bytes: int = MAX_RELEASE_JSON_BYTES) -> Any:
        _validate_remote_url(url)
        req = urllib.request.Request(url, headers={"User-Agent": "DotIsle-E2E-Verifier/3.0"})
        chunks: list[bytes] = []
        total_read = 0
        with opener.open(req, timeout=timeout) as resp:
            expected_len = _parse_content_length(resp.headers.get("Content-Length") if resp.headers else None)
            if expected_len is not None and expected_len > max_bytes:
                raise ValueError(f"远端 JSON 响应体积超过上限: Content-Length={expected_len} > {max_bytes} 字节")
            for chunk in iter(lambda: resp.read(64 * 1024), b""):
                total_read += len(chunk)
                if total_read > max_bytes:
                    raise ValueError(f"远端 JSON 响应体积超过上限: 已读取 {total_read} > {max_bytes} 字节")
                chunks.append(chunk)
        return json.loads(b"".join(chunks).decode("utf-8", errors="replace"))

    def fetch_stream_sha256(
        url: str,
        *,
        capture_bytes: bool = False,
        max_bytes: int | None = None,
    ) -> tuple[str, int, bytes, bytes, str]:
        _validate_remote_url(url)
        effective_max_bytes = (
            MAX_MANIFEST_CAPTURE_BYTES if (capture_bytes and max_bytes is None) else max_bytes
        )
        if effective_max_bytes is not None and effective_max_bytes <= 0:
            raise ValueError(f"非法下载体积上限 max_bytes: {effective_max_bytes}")
        req = urllib.request.Request(url, headers={"User-Agent": "DotIsle-E2E-Verifier/3.0"})
        h = hashlib.sha256()
        chunks: list[bytes] = []
        head_chunks: list[bytes] = []
        head_len = 0
        total_read = 0
        with opener.open(req, timeout=download_timeout) as resp:
            expected_len = _parse_content_length(resp.headers.get("Content-Length") if resp.headers else None)
            if effective_max_bytes is not None and expected_len is not None and expected_len > effective_max_bytes:
                raise ValueError(
                    f"远端下载体积超过上限: Content-Length={expected_len} > {effective_max_bytes} 字节"
                )
            content_type = str(resp.headers.get("Content-Type") or "") if resp.headers else ""
            for chunk in iter(lambda: resp.read(256 * 1024), b""):
                total_read += len(chunk)
                if effective_max_bytes is not None and total_read > effective_max_bytes:
                    raise ValueError(
                        f"远端下载体积超过上限: 已读取 {total_read} > {effective_max_bytes} 字节"
                    )
                h.update(chunk)
                if head_len < 512:
                    take = chunk[: 512 - head_len]
                    head_chunks.append(take)
                    head_len += len(take)
                if capture_bytes:
                    chunks.append(chunk)
        if expected_len is not None and total_read != expected_len:
            raise ValueError(f"下载被截断或 Content-Length 不匹配: 实际读取 {total_read} 字节，Content-Length={expected_len}")
        if total_read == 0:
            raise ValueError("远端附件内容为空（0 字节）")
        return h.hexdigest().upper(), total_read, b"".join(chunks), b"".join(head_chunks), content_type

    def parse_owner_repo(raw_val: str) -> str:
        raw_val = (raw_val or "").strip().rstrip("/").removesuffix(".git")
        if "://" in raw_val:
            parts = [p for p in raw_val.split("/") if p]
            return f"{parts[-2]}/{parts[-1]}" if len(parts) >= 2 else ""
        return raw_val

    for plat in platforms:
        p_res: dict[str, Any] = {"ok": True, "errors": [], "checked_assets": {}}
        if plat == "github":
            owner_repo = parse_owner_repo(cfg.get("githubRepository") or cfg.get("githubRepo") or "Heiamer/DotIsle")
            default_api = f"https://api.github.com/repos/{owner_repo}/releases/tags/{tag}" if owner_repo else ""
        elif plat == "gitcode":
            owner_repo = parse_owner_repo(cfg.get("gitcodeRepository") or cfg.get("gitcodeRepo") or "")
            default_api = f"https://api.gitcode.com/api/v5/repos/{owner_repo}/releases/tags/{tag}" if owner_repo else ""
        elif plat == "gitee":
            owner_repo = parse_owner_repo(cfg.get("giteeRepository") or cfg.get("giteeRepo") or "")
            default_api = f"https://gitee.com/api/v5/repos/{owner_repo}/releases/tags/{tag}" if owner_repo else ""
        else:
            p_res["ok"] = False
            p_res["errors"].append(f"未知平台: {plat}")
            res["platforms"][plat] = p_res
            res["ok"] = False
            continue

        if plat in overrides:
            api_url = overrides[plat].format(owner_repo=owner_repo, tag=tag, version=version)
        else:
            api_url = default_api

        if not api_url:
            p_res["ok"] = False
            p_res["errors"].append(f"UpdateSources.json 未配置 {plat} 仓库地址")
            res["platforms"][plat] = p_res
            res["ok"] = False
            continue

        required_manifests, required_binaries = _expected_public_mirror_assets(version, plat)
        expected_all = list(required_manifests.keys()) + required_binaries

        try:
            rel = fetch_json(api_url)
            if not isinstance(rel, dict):
                raise ValueError("Release API 返回格式非法（非 JSON 对象）")
            remote_assets = rel.get("assets")
            if not isinstance(remote_assets, list) or not remote_assets:
                p_res["ok"] = False
                p_res["errors"].append(f"{plat} 远端 Release 附件列表为空，拒绝空循环通过")
                res["platforms"][plat] = p_res
                res["ok"] = False
                continue

            remote_map: dict[str, str] = {}
            remote_lower: dict[str, str] = {}
            for item in remote_assets:
                if not isinstance(item, dict):
                    continue
                aname = str(item.get("name") or "").strip()
                dl = str(item.get("browser_download_url") or "").strip()
                if aname and dl:
                    lower_aname = aname.lower()
                    if lower_aname in remote_lower:
                        p_res["ok"] = False
                        p_res["errors"].append(
                            f"{plat} 远端附件列表存在重复或大小写冲突条目: {remote_lower[lower_aname]} vs {aname}"
                        )
                        continue
                    remote_map[aname] = dl
                    remote_lower[lower_aname] = aname

            missing_assets = [name for name in expected_all if name not in remote_map]
            if missing_assets:
                p_res["ok"] = False
                p_res["errors"].append(f"{plat} 缺少预期发布产物: {', '.join(missing_assets)}")

            manifest_expected_hashes: dict[str, str] = {}
            manifest_expected_lower: dict[str, tuple[str, str]] = {}
            for manifest_name, required_entries in required_manifests.items():
                if manifest_name not in remote_map:
                    p_res["checked_assets"][manifest_name] = False
                    continue
                try:
                    remote_mf_hash, _, mf_bytes, mf_head, mf_ct = fetch_stream_sha256(
                        remote_map[manifest_name],
                        capture_bytes=True,
                        max_bytes=MAX_MANIFEST_CAPTURE_BYTES,
                    )
                    _validate_remote_payload(manifest_name, mf_head, mf_ct, is_manifest=True)
                except (urllib.error.URLError, http.client.HTTPException, TimeoutError, OSError, ValueError) as exc:
                    p_res["ok"] = False
                    p_res["checked_assets"][manifest_name] = False
                    p_res["errors"].append(f"{plat} 下载清单 {manifest_name} 失败: {exc}")
                    continue

                mf_ok = True
                if manifest_name in local_hashes and remote_mf_hash != local_hashes[manifest_name]:
                    mf_ok = False
                    p_res["ok"] = False
                    p_res["errors"].append(
                        f"{plat} 清单 {manifest_name} 哈希与本地不一致: 远端 {remote_mf_hash} != 本地 {local_hashes[manifest_name]}"
                    )

                parsed, invalid_lines = parse_sha256_manifest_text_strict(mf_bytes.decode("utf-8", errors="replace"))
                if invalid_lines:
                    mf_ok = False
                    p_res["ok"] = False
                    p_res["errors"].append(f"{plat} 清单 {manifest_name} 包含非法校验行: {'; '.join(invalid_lines[:3])}")
                if not parsed:
                    mf_ok = False
                    p_res["ok"] = False
                    p_res["errors"].append(f"{plat} 清单 {manifest_name} 不含任何有效 SHA-256 条目")
                else:
                    missing_in_mf = [req for req in required_entries if req not in parsed]
                    if missing_in_mf:
                        mf_ok = False
                        p_res["ok"] = False
                        p_res["errors"].append(
                            f"{plat} 清单 {manifest_name} 缺少必需产物校验项: {', '.join(missing_in_mf)}"
                        )
                    for fname, fhash in parsed.items():
                        lower_fname = fname.lower()
                        if lower_fname in manifest_expected_lower:
                            prev_name, prev_hash = manifest_expected_lower[lower_fname]
                            if prev_hash != fhash or prev_name != fname:
                                mf_ok = False
                                p_res["ok"] = False
                                p_res["errors"].append(
                                    f"{plat} 多份清单对 {fname}（对比 {prev_name}）声明存在大小写或 SHA-256 冲突"
                                )
                        manifest_expected_hashes[fname] = fhash
                        manifest_expected_lower[lower_fname] = (fname, fhash)
                p_res["checked_assets"][manifest_name] = mf_ok

            for bin_name in required_binaries:
                if bin_name not in remote_map:
                    p_res["checked_assets"][bin_name] = False
                    continue
                try:
                    remote_bin_hash, _, _, bin_head, bin_ct = fetch_stream_sha256(
                        remote_map[bin_name], capture_bytes=False
                    )
                    _validate_remote_payload(bin_name, bin_head, bin_ct, is_manifest=False)
                except (urllib.error.URLError, http.client.HTTPException, TimeoutError, OSError, ValueError) as exc:
                    p_res["ok"] = False
                    p_res["checked_assets"][bin_name] = False
                    p_res["errors"].append(f"{plat} 流式下载二进制产物 {bin_name} 失败: {exc}")
                    continue

                bin_ok = True
                expected_from_mf = manifest_expected_hashes.get(bin_name)
                if not expected_from_mf:
                    bin_ok = False
                    p_res["ok"] = False
                    p_res["errors"].append(f"{plat} 缺少 {bin_name} 对应的远端 SHA-256 清单基准")
                elif remote_bin_hash != expected_from_mf:
                    bin_ok = False
                    p_res["ok"] = False
                    p_res["errors"].append(
                        f"{plat} 二进制产物 {bin_name} 哈希与远端清单不一致: 实际 {remote_bin_hash} != 清单 {expected_from_mf}"
                    )

                if bin_name in local_hashes and remote_bin_hash != local_hashes[bin_name]:
                    bin_ok = False
                    p_res["ok"] = False
                    p_res["errors"].append(
                        f"{plat} 二进制产物 {bin_name} 哈希与本地不一致: 远端 {remote_bin_hash} != 本地 {local_hashes[bin_name]}"
                    )

                p_res["checked_assets"][bin_name] = bin_ok

            if not p_res["checked_assets"] or any(name not in p_res["checked_assets"] for name in expected_all):
                p_res["ok"] = False
                p_res["errors"].append(f"{plat} 校验产物覆盖不完整，拒绝放行")
        except (urllib.error.URLError, http.client.HTTPException, TimeoutError, OSError, ValueError) as exc:
            p_res["ok"] = False
            p_res["errors"].append(f"匿名访问 {plat} 失败: {exc}")

        if not p_res["ok"]:
            res["ok"] = False
        res["platforms"][plat] = p_res

    return res


def main() -> int:
    ap = argparse.ArgumentParser(description="DotIsle C++ 3.0 发布全链路 E2E 验收脚本")
    ap.add_argument("--repo", required=True, help="仓库根目录")
    ap.add_argument("--version", required=True, help="目标版本号（不带 v，如 5.5.7）")
    ap.add_argument("--runtime", help="已组装的运行时目录（含正式二进制白名单）")
    ap.add_argument("--assets", help="发布归档输出目录（含 Portable/Setup/SHA256）")
    ap.add_argument("--live-smoke", action="store_true", help="在隔离临时目录实际冷启动 LyricIsland.exe 验证不崩溃")
    ap.add_argument("--generate-inventory", action="store_true", help="为运行时目录生成兼容旧版 5.5.6 OTA 的 Assets/RuntimeFiles.json")
    ap.add_argument("--public", nargs="*", choices=["github", "gitcode", "gitee"], help="匿名回验已发布的公开镜像源")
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
        "timestamp_utc": datetime.now(UTC).isoformat(),
        "version": args.version,
        "repo": str(repo),
        "gates": {},
        "ok": True,
    }

    report["gates"]["source"] = check_source_gate(repo, args.version)
    if args.runtime:
        rt = Path(args.runtime).resolve()
        report["gates"]["runtime"] = check_runtime_gate(rt)
        if args.live_smoke and report["gates"]["runtime"]["ok"]:
            report["gates"]["live_smoke"] = run_live_smoke(rt)
    if args.assets:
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
