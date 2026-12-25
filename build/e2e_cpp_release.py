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
import time
import urllib.error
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
    res: dict[str, Any] = {"ok": True, "errors": [], "manifests": {}}
    if not assets.is_dir():
        return {"ok": False, "errors": [f"发布目录不存在: {assets}"]}

    for manifest_name in [f"DotIsle-{version}-SHA256.txt", f"LyricIsland-{version}-SHA256.txt"]:
        mf = assets / manifest_name
        if not mf.is_file():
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

    compat_zip = assets / f"LyricIsland-{version}-Portable.zip"
    if compat_zip.is_file():
        with zipfile.ZipFile(compat_zip, "r") as zf:
            file_entries = [n for n in zf.namelist() if not n.endswith("/")]
            top_dirs = {n.split("/")[0] for n in file_entries if "/" in n}
            root_files = [n for n in file_entries if "/" not in n]
            if root_files or len(top_dirs) != 1:
                res["ok"] = False
                res["errors"].append(f"{compat_zip.name} 必须包含唯一顶层目录（兼容旧版 5.5.6 OTA），实际 top_dirs={sorted(top_dirs)}, root_files={root_files[:3]}")
            else:
                prefix = next(iter(top_dirs)) + "/"
                inv_entry = prefix + "Assets/RuntimeFiles.json"
                if inv_entry not in zf.namelist():
                    res["ok"] = False
                    res["errors"].append(f"{compat_zip.name} 缺少 {inv_entry}（旧版 5.5.6 OTA 必检清单）")
                else:
                    inv = json.loads(zf.read(inv_entry).decode("utf-8"))
                    if inv.get("schemaVersion") != 1 or inv.get("product") != "DotIsle" or inv.get("version") != version:
                        res["ok"] = False
                        res["errors"].append(f"{compat_zip.name} 的 RuntimeFiles.json 元数据不匹配")
                    declared = inv.get("files", {})
                    actual_rels = {n[len(prefix):] for n in file_entries if n.startswith(prefix) and n != inv_entry}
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


def check_public_mirrors(repo: Path, assets: Path | None, version: str, platforms: list[str]) -> dict[str, Any]:
    res: dict[str, Any] = {"ok": True, "platforms": {}}
    sources_path = repo / "Assets" / "UpdateSources.json"
    cfg = json.loads(sources_path.read_text(encoding="utf-8")) if sources_path.is_file() else {}
    tag = f"v{version}"

    local_hashes: dict[str, str] = {}
    if assets and assets.is_dir():
        for p in assets.iterdir():
            if p.is_file():
                local_hashes[p.name] = sha256_file(p)

    def fetch_json(url: str) -> dict[str, Any]:
        req = urllib.request.Request(url, headers={"User-Agent": "DotIsle-E2E-Verifier/3.0"})
        with urllib.request.urlopen(req, timeout=20) as resp:
            return json.loads(resp.read().decode("utf-8", errors="replace"))

    def fetch_sha256(url: str) -> str:
        req = urllib.request.Request(url, headers={"User-Agent": "DotIsle-E2E-Verifier/3.0"})
        h = hashlib.sha256()
        with urllib.request.urlopen(req, timeout=60) as resp:
            for chunk in iter(lambda: resp.read(256 * 1024), b""):
                h.update(chunk)
        return h.hexdigest().upper()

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
            rel = fetch_json(api_url)
            remote_assets = rel.get("assets", [])
            for item in remote_assets:
                aname = item.get("name", "")
                dl = item.get("browser_download_url", "")
                if not aname or not dl:
                    continue
                if aname.endswith("-SHA256.txt") and aname in local_hashes:
                    remote_hash = fetch_sha256(dl)
                    p_res["checked_assets"][aname] = remote_hash == local_hashes[aname]
                    if remote_hash != local_hashes[aname]:
                        p_res["ok"] = False
                        p_res["errors"].append(f"{plat} 附件 {aname} 哈希与本地不一致")
        except (urllib.error.URLError, TimeoutError, ValueError) as exc:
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
