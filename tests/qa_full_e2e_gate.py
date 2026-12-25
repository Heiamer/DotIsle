#!/usr/bin/env python3
"""DotIsle 5.6.4 全链路 E2E 验收门禁脚本。

验收层次（零静默跳过，任一必检项失败即 FAIL）：
1. 源码与着色器锁：核对 Cpp/island-core/CMakeLists.txt 版本、crystal.hlsl SHA-256 锁；
2. 打包产物/运行时目录完整性：支持目录（--runtime）或 ZIP 归档（--package-zip），
   核对 5 个正式二进制、禁用旧架构/调试残留二进制、必备随包资源与字体、零私有数据泄漏；
3. 原生模块与控制中心自检（Windows）：
   - LyricIsland.exe --module-check
   - LyricIsland.Center.exe --check-renderer-build（输出 DOTISLE_HARDWARE_RENDERER=1）
   - LyricIsland.Center.exe --module-health <tmp>（report.json 中 success=true）
   - dotisle_desktop.dll 导出全部 7 个 C ABI 符号；
4. 实机进程级三态 E2E（clean_install / upgrade / corrupted）：调用 qa_process_e2e 严格验收。
"""

from __future__ import annotations

import argparse
import ctypes
import hashlib
import json
import os
import re
import subprocess
import sys
import tempfile
import zipfile
from pathlib import Path
from typing import Any


def configure_utf8_io() -> None:
    """确保 Windows 默认非 UTF-8 控制台下输出中文不触发 UnicodeEncodeError。"""
    for stream_name in ("stdout", "stderr"):
        stream = getattr(sys, stream_name, None)
        if stream is not None and hasattr(stream, "reconfigure"):
            try:
                stream.reconfigure(encoding="utf-8", errors="replace")
            except (OSError, ValueError):
                pass


configure_utf8_io()

# 支持脚本作为顶层或模块导入
TESTS_DIR = Path(__file__).resolve().parent
if str(TESTS_DIR) not in sys.path:
    sys.path.insert(0, str(TESTS_DIR))

import qa_process_e2e

CRYSTAL_HLSL_SHA256 = "2D0DC9B2387C940DF35F32347C308656CE0D9F73C07CB6891137B86D896C82F3"

REQUIRED_BINARIES = {
    "LyricIsland.exe",
    "LyricIsland.Center.exe",
    "DotIsle.Updater.exe",
    "dotisle_core.dll",
    "dotisle_desktop.dll",
}

FORBIDDEN_BINARIES = {
    "island_poc.exe",
    "lyricisland.settings.exe",
    "lyricisland.updater.exe",
    "dotisle_settings.dll",
    "e_sqlite3.dll",
    "dotisle.center.native.exe",
}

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
    "Assets/DemoCover.png",
    "Assets/Fonts/NotoSansSC.ttf",
    "Assets/Fonts/NotoSansJP.ttf",
    "Assets/MaterialSymbols/play_arrow.svg",
    "Assets/MaterialSymbols/pause.svg",
    "Assets/MaterialSymbols/skip_previous.svg",
    "Assets/MaterialSymbols/skip_next.svg",
    "Assets/Sounds",
    "Assets/TransportIcons",
    "Assets/DeviceIcons",
    "licenses",
]


def sha256_file(path: Path) -> str:
    h = hashlib.sha256()
    with path.open("rb") as f:
        for chunk in iter(lambda: f.read(1024 * 1024), b""):
            h.update(chunk)
    return h.hexdigest().upper()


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
        res["errors"].append(f"缺少受保护着色器: {shader}")
    else:
        digest = sha256_file(shader)
        res["crystal_hlsl_sha256"] = digest
        if digest != CRYSTAL_HLSL_SHA256:
            res["ok"] = False
            res["errors"].append(f"crystal.hlsl SHA-256 不匹配: 实际 {digest} != 锁定 {CRYSTAL_HLSL_SHA256}")

    return res


def check_runtime_directory(runtime: Path) -> dict[str, Any]:
    res: dict[str, Any] = {"ok": True, "errors": [], "binaries": {}}
    if not runtime.is_dir():
        return {"ok": False, "errors": [f"运行时目录不存在: {runtime}"], "binaries": {}}

    found_bins = {
        p.name
        for p in runtime.iterdir()
        if p.is_file() and p.suffix.lower() in {".exe", ".dll"}
    }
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

    sounds_dir = runtime / "Assets" / "Sounds"
    if sounds_dir.is_dir() and not any(sounds_dir.glob("*.wav")):
        res["ok"] = False
        res["errors"].append("Assets/Sounds 目录缺少 .wav 音频资源")

    data_dir = runtime / "Data"
    if data_dir.is_dir():
        leaked = [
            p.relative_to(runtime).as_posix()
            for p in data_dir.rglob("*")
            if p.is_file() and p.suffix.lower() in {".json", ".db", ".log", ".sqlite"}
        ]
        if leaked:
            res["ok"] = False
            res["errors"].append(f"检测到私有数据文件泄漏: {', '.join(leaked[:8])}")

    return res


def check_package_zip(zip_path: Path) -> dict[str, Any]:
    res: dict[str, Any] = {"ok": True, "errors": [], "zip": str(zip_path)}
    if not zip_path.is_file():
        return {"ok": False, "errors": [f"打包 ZIP 文件不存在: {zip_path}"], "zip": str(zip_path)}

    with tempfile.TemporaryDirectory(prefix="dotisle-zip-verify-") as tmp:
        extract_root = Path(tmp)
        with zipfile.ZipFile(zip_path, "r") as zf:
            names = [n for n in zf.namelist() if n and not n.endswith("/")]
            if not names:
                return {"ok": False, "errors": [f"ZIP 归档为空: {zip_path}"], "zip": str(zip_path)}
            top_levels = {n.split("/", 1)[0] for n in names if "/" in n}
            zf.extractall(extract_root)

        if len(top_levels) == 1 and (extract_root / next(iter(top_levels))).is_dir():
            runtime_root = extract_root / next(iter(top_levels))
        else:
            runtime_root = extract_root

        dir_check = check_runtime_directory(runtime_root)
        res["runtime_check"] = dir_check
        res["ok"] = dir_check["ok"]
        res["errors"].extend(dir_check["errors"])
    return res


def check_windows_binaries(runtime: Path) -> dict[str, Any]:
    res: dict[str, Any] = {"ok": True, "errors": []}
    if os.name != "nt":
        res["ok"] = False
        res["errors"].append(f"二进制实机自检仅支持 Windows（当前平台: {sys.platform}），拒绝静默跳过")
        return res

    # 1. LyricIsland.exe --module-check
    launcher = runtime / "LyricIsland.exe"
    if not launcher.is_file():
        res["ok"] = False
        res["errors"].append(f"缺少 LyricIsland.exe: {launcher}")
    else:
        proc = subprocess.run(
            [str(launcher), "--module-check"],
            cwd=str(runtime),
            capture_output=True,
            text=True,
            encoding="utf-8",
            errors="replace",
            timeout=20,
            check=False,
        )
        res["module_check_exit"] = proc.returncode
        if proc.returncode != 0:
            res["ok"] = False
            res["errors"].append(
                f"LyricIsland.exe --module-check 失败 (exit={proc.returncode}): {proc.stderr.strip()}"
            )

    # 2. LyricIsland.Center.exe --check-renderer-build & --module-health
    center = runtime / "LyricIsland.Center.exe"
    if not center.is_file():
        res["ok"] = False
        res["errors"].append(f"缺少 LyricIsland.Center.exe: {center}")
    else:
        renderer_proc = subprocess.run(
            [str(center), "--check-renderer-build"],
            cwd=str(runtime),
            capture_output=True,
            text=True,
            encoding="utf-8",
            errors="replace",
            timeout=20,
            check=False,
        )
        res["center_renderer_check_exit"] = renderer_proc.returncode
        if renderer_proc.returncode != 0 or "DOTISLE_HARDWARE_RENDERER=1" not in renderer_proc.stdout:
            res["ok"] = False
            res["errors"].append(
                f"LyricIsland.Center.exe --check-renderer-build 失败 (exit={renderer_proc.returncode}): "
                f"stdout={renderer_proc.stdout.strip()!r} stderr={renderer_proc.stderr.strip()!r}"
            )

        with tempfile.TemporaryDirectory(prefix="dotisle-center-health-") as health_tmp:
            health_dir = Path(health_tmp)
            health_proc = subprocess.run(
                [str(center), "--module-health", str(health_dir)],
                cwd=str(runtime),
                capture_output=True,
                text=True,
                encoding="utf-8",
                errors="replace",
                timeout=30,
                check=False,
            )
            res["center_health_exit"] = health_proc.returncode
            report_file = health_dir / "report.json"
            if health_proc.returncode != 0 or not report_file.is_file():
                res["ok"] = False
                res["errors"].append(
                    f"LyricIsland.Center.exe --module-health 失败 (exit={health_proc.returncode}): "
                    f"{health_proc.stderr.strip()}"
                )
            else:
                health_payload = json.loads(report_file.read_text(encoding="utf-8"))
                res["center_health_report"] = health_payload
                if health_payload.get("success") is not True:
                    res["ok"] = False
                    res["errors"].append(f"控制中心健康检查报告未通过: {health_payload}")

    # 3. dotisle_desktop.dll 7 个 C ABI 导出符号
    desktop_dll = runtime / "dotisle_desktop.dll"
    if not desktop_dll.is_file():
        res["ok"] = False
        res["errors"].append(f"缺少 dotisle_desktop.dll: {desktop_dll}")
    else:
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


def run_full_e2e_gate(
    *,
    repo: Path,
    version: str,
    runtime: Path | None = None,
    package_zip: Path | None = None,
    package_only: bool = False,
) -> dict[str, Any]:
    report: dict[str, Any] = {
        "ok": True,
        "version": version,
        "repo": str(repo),
        "package_only": package_only,
        "gates": {},
    }

    source_gate = check_source_gate(repo, version)
    report["gates"]["source"] = source_gate
    if not source_gate["ok"]:
        report["ok"] = False

    if package_zip is not None:
        zip_gate = check_package_zip(package_zip)
        report["gates"]["package_zip"] = zip_gate
        if not zip_gate["ok"]:
            report["ok"] = False

    if runtime is not None:
        runtime_gate = check_runtime_directory(runtime)
        report["gates"]["runtime_completeness"] = runtime_gate
        if not runtime_gate["ok"]:
            report["ok"] = False
    elif package_zip is None:
        report["gates"]["runtime_completeness"] = {
            "ok": False,
            "errors": ["必须提供 --runtime 目录或 --package-zip 归档路径"],
        }
        report["ok"] = False

    if not package_only:
        if runtime is None:
            report["gates"]["binary_self_check"] = {
                "ok": False,
                "errors": ["全链路实机门禁必须提供 --runtime 目录"],
            }
            report["gates"]["process_e2e"] = {
                "ok": False,
                "errors": ["全链路实机门禁必须提供 --runtime 目录"],
            }
            report["ok"] = False
        else:
            bin_gate = check_windows_binaries(runtime)
            report["gates"]["binary_self_check"] = bin_gate
            if not bin_gate["ok"]:
                report["ok"] = False

            proc_gate = qa_process_e2e.run_process_e2e_suite(
                runtime / "LyricIsland.exe",
                expected_version=version.split("-")[0],
            )
            report["gates"]["process_e2e"] = proc_gate
            if not proc_gate["ok"]:
                report["ok"] = False

    return report


def print_gate_summary(report: dict[str, Any]) -> None:
    version = report.get("version", "5.6.4")
    is_gha = os.environ.get("GITHUB_ACTIONS", "").lower() == "true"
    print(f"=== DotIsle {version} 全链路 E2E 门禁报告 ===")
    gates = report.get("gates", {})
    passed_cnt = 0
    failed_cnt = 0
    for name, payload in gates.items():
        ok = bool(payload.get("ok"))
        if ok:
            passed_cnt += 1
        else:
            failed_cnt += 1
        print(f"[{'PASS' if ok else 'FAIL'}] {name}")
        for err in payload.get("errors", []):
            print(f"       - {err}")
            if is_gha and not ok:
                print(f"::error title=E2E Gate {name}::{err}")
        if not ok and isinstance(payload.get("scenarios"), list):
            for sc in payload["scenarios"]:
                if not isinstance(sc, dict) or sc.get("passed", True):
                    continue
                sc_name = sc.get("scenario", "unknown")
                if sc.get("error"):
                    msg = f"scenario={sc_name} error={sc['error']}"
                    print(f"       - {msg}")
                    if is_gha:
                        print(f"::error title=E2E {sc_name}::{msg}")
                for chk in sc.get("checks", []):
                    if isinstance(chk, dict) and not chk.get("passed", True):
                        detail = str(chk.get("detail") or "")[:200].replace("\n", " ")
                        msg = f"scenario={sc_name} check={chk.get('name')} detail={detail}"
                        print(f"       - {msg}")
                        if is_gha:
                            print(f"::error title=E2E {sc_name}::{msg}")
    print(f"汇总: 通过 {passed_cnt} 项，失败 {failed_cnt} 项")
    print(f"最终结论: {'PASS' if report.get('ok') else 'FAIL'}")


def build_arg_parser() -> argparse.ArgumentParser:
    parser = argparse.ArgumentParser(description="DotIsle 5.6.4 全链路实机 E2E 与打包完整性验收门禁")
    parser.add_argument("--repo", type=Path, default=Path("."), help="仓库根目录")
    parser.add_argument("--version", default="5.6.4", help="目标版本号（默认 5.6.4）")
    parser.add_argument("--runtime", type=Path, help="已安装的运行时目录路径")
    parser.add_argument("--package-zip", type=Path, help="待校验的便携包 ZIP 文件路径")
    parser.add_argument("--package-only", action="store_true", help="仅校验源码锁与打包目录/ZIP 完整性（不启动实机进程）")
    parser.add_argument("--report", type=Path, help="输出 JSON 报告路径")
    return parser


def main(argv: list[str] | None = None) -> int:
    args = build_arg_parser().parse_args(argv)
    report = run_full_e2e_gate(
        repo=args.repo.resolve(),
        version=args.version,
        runtime=args.runtime.resolve() if args.runtime else None,
        package_zip=args.package_zip.resolve() if args.package_zip else None,
        package_only=args.package_only,
    )
    print_gate_summary(report)
    if args.report:
        args.report.parent.mkdir(parents=True, exist_ok=True)
        args.report.write_text(json.dumps(report, ensure_ascii=False, indent=2) + "\n", encoding="utf-8")
    return 0 if report["ok"] else 1


if __name__ == "__main__":
    raise SystemExit(main())
