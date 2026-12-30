#!/usr/bin/env python3
"""DotIsle 6.0.0 全链路 E2E 验收门禁脚本。

验收层次（零静默跳过，任一必检项失败即 FAIL）：
1. 源码与着色器锁：核对 Cpp/island-core/CMakeLists.txt 版本、crystal.hlsl SHA-256 锁；
2. 打包产物/运行时目录完整性：支持目录（--runtime）或 ZIP 归档（--package-zip），
   核对正式二进制白名单（含 13 个服务模块 DLL）、禁用旧架构/调试残留二进制、必备随包资源与字体、零私有数据泄漏；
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
import json
import os
import subprocess
import sys
import tempfile
import zipfile
from pathlib import Path
from typing import Any

# 支持脚本作为顶层或模块导入
TESTS_DIR = Path(__file__).resolve().parent
REPO_ROOT = TESTS_DIR.parent
TOOLS_DIR = REPO_ROOT / "tools"
for _dir in (TESTS_DIR, TOOLS_DIR):
    if str(_dir) not in sys.path:
        sys.path.insert(0, str(_dir))

import qa_process_e2e
from verification_contract import (
    configure_utf8_io,
    load_verification_contract,
    resolve_source_version,
    verify_runtime_layout,
    verify_source_contract,
)

configure_utf8_io()

VERIFICATION_CONTRACT = load_verification_contract()
CRYSTAL_HLSL_SHA256 = VERIFICATION_CONTRACT.crystal_shader_sha256
REQUIRED_BINARIES = set(VERIFICATION_CONTRACT.required_binaries)
FORBIDDEN_BINARIES = set(VERIFICATION_CONTRACT.forbidden_binaries)
REQUIRED_DESKTOP_EXPORTS = list(VERIFICATION_CONTRACT.required_desktop_exports)
REQUIRED_RUNTIME_PATHS = list(VERIFICATION_CONTRACT.required_runtime_paths)


def check_source_gate(repo: Path, version: str) -> dict[str, Any]:
    return verify_source_contract(repo, version, VERIFICATION_CONTRACT)


def check_runtime_directory(runtime: Path) -> dict[str, Any]:
    return verify_runtime_layout(runtime, VERIFICATION_CONTRACT)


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
    version = report.get("version") or resolve_source_version(REPO_ROOT)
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
    default_version = resolve_source_version(REPO_ROOT)
    parser = argparse.ArgumentParser(description=f"DotIsle {default_version} 全链路实机 E2E 与打包完整性验收门禁")
    parser.add_argument("--repo", type=Path, default=Path("."), help="仓库根目录")
    parser.add_argument("--version", default=default_version, help=f"目标版本号（默认 {default_version}）")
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
