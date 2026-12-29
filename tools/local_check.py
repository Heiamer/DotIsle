#!/usr/bin/env python3
"""DotIsle 本地一键卫生、格式化与静态分析门禁脚本（与 .pre-commit-config.yaml / CI 对齐）。

默认以增量模式（`--scope changed`，相对 `--base-ref origin/main` 及工作区未提交改动）运行，
确保在现有仓库上可干净执行而不触发存量无关格式化扩散；亦支持 `--scope all` 或显式 `--files`。
"""

from __future__ import annotations

import argparse
import json
import py_compile
import re
import shutil
import subprocess
import sys
import tomllib
from dataclasses import dataclass, field
from pathlib import Path
from typing import Any

TOOLS_DIR = Path(__file__).resolve().parent
if str(TOOLS_DIR) not in sys.path:
    sys.path.insert(0, str(TOOLS_DIR))

from verification_contract import (
    configure_utf8_io,
    verify_crystal_shader,
    verify_version_consistency,
)

configure_utf8_io()

# 与 .pre-commit-config.yaml 保持一致的排除名单与行尾规则
HYGIENE_EXCLUDED_EXACT = frozenset(
    {
        "Assets/Fonts/HarmonyOS-Sans-LICENSE.txt",
        "licenses/HarmonyOS-Sans-LICENSE.txt",
    }
)
HYGIENE_EXCLUDED_PREFIXES = ("licenses/",)
HYGIENE_EXCLUDED_SVG_PREFIXES = (
    "Assets/",
    "Go/settings-center/ui/assets/icons/",
)
CRLF_EXTENSIONS = frozenset({".bat", ".cmd", ".ps1", ".psm1", ".psd1"})
TEXT_EXTENSIONS = frozenset(
    {
        ".py",
        ".go",
        ".c",
        ".cc",
        ".cpp",
        ".cxx",
        ".h",
        ".hh",
        ".hpp",
        ".hlsl",
        ".in",
        ".rc",
        ".cmake",
        ".yml",
        ".yaml",
        ".md",
        ".json",
        ".toml",
        ".txt",
        ".xml",
        ".manifest",
        ".svg",
        ".js",
        ".cjs",
        ".mjs",
        ".cs",
        ".sh",
        ".iss",
        ".isl",
        ".bat",
        ".cmd",
        ".ps1",
        ".psm1",
        ".psd1",
    }
)
TEXT_EXACT_NAMES = frozenset(
    {
        ".editorconfig",
        ".clang-format",
        ".clang-tidy",
        ".gitattributes",
        ".gitignore",
        "CMakeLists.txt",
        "LICENSE",
        "Makefile",
    }
)
CPP_FORMAT_EXTENSIONS = frozenset({".c", ".cc", ".cpp", ".cxx", ".h", ".hh", ".hpp"})
MERGE_CONFLICT_RE = re.compile(rb"^(?:<<<<<<< |=======\r?$|>>>>>>> )", re.MULTILINE)


@dataclass
class CheckItem:
    name: str
    passed: bool
    details: list[str] = field(default_factory=list)


def _norm_rel(path: str) -> str:
    return path.replace("\\", "/").removeprefix("./")


def _is_hygiene_excluded(rel_path: str) -> bool:
    if rel_path in HYGIENE_EXCLUDED_EXACT:
        return True
    if any(rel_path.startswith(prefix) for prefix in HYGIENE_EXCLUDED_PREFIXES):
        return True
    if rel_path.lower().endswith(".svg") and any(
        rel_path.startswith(prefix) for prefix in HYGIENE_EXCLUDED_SVG_PREFIXES
    ):
        return True
    return False


def _is_text_candidate(rel_path: str) -> bool:
    p = Path(rel_path)
    if p.name in TEXT_EXACT_NAMES:
        return True
    return p.suffix.lower() in TEXT_EXTENSIONS


def discover_target_files(
    repo_root: Path,
    *,
    scope: str = "changed",
    base_ref: str = "origin/main",
    explicit_files: list[str] | None = None,
) -> list[str]:
    """发现本次待检查的仓库相对路径列表。"""
    if explicit_files:
        root_resolved = repo_root.resolve()
        found: list[str] = []
        invalid: list[str] = []
        for raw in explicit_files:
            rel = _norm_rel(raw)
            candidate = (root_resolved / rel).resolve()
            try:
                rel_resolved = candidate.relative_to(root_resolved).as_posix()
            except ValueError:
                invalid.append(f"{raw}（越界路径，不在仓库根目录内）")
                continue
            if not candidate.is_file():
                invalid.append(f"{raw}（路径不存在或不是普通文件）")
                continue
            found.append(rel_resolved)
        if invalid:
            raise ValueError("以下 --files 路径无效或不存在: " + "; ".join(invalid))
        return sorted(set(found))

    commands = [["git", "ls-files", "-z"]] if scope == "all" else [
        ["git", "diff", "-z", "--name-only", "--diff-filter=ACMRT", f"{base_ref}...HEAD"],
        ["git", "diff", "-z", "--name-only", "--diff-filter=ACMRT"],
        ["git", "diff", "-z", "--cached", "--name-only", "--diff-filter=ACMRT"],
        ["git", "ls-files", "-z", "--others", "--exclude-standard"],
    ]
    paths: set[str] = set()
    for cmd in commands:
        output = subprocess.check_output(cmd, cwd=repo_root)
        for rel in output.decode("utf-8", errors="surrogateescape").split("\0"):
            if rel and (repo_root / rel).is_file():
                paths.add(rel)
    return sorted(paths)


def check_file_hygiene(repo_root: Path, rel_paths: list[str]) -> CheckItem:
    """校验尾换行、尾随空格、混合行尾、合并冲突标记及 JSON/TOML/YAML 语法。"""
    errors: list[str] = []
    yaml_mod: Any = None
    try:
        import yaml as _yaml  # type: ignore[import-untyped]

        yaml_mod = _yaml
    except ImportError:
        yaml_mod = None

    missing_yaml_files: list[str] = []
    for rel in rel_paths:
        if _is_hygiene_excluded(rel):
            continue
        full = repo_root / rel
        if not full.is_file() or not _is_text_candidate(rel):
            continue

        raw = full.read_bytes()
        if b"\x00" in raw:
            continue

        suffix = full.suffix.lower()

        # 1. 合并冲突标记
        if MERGE_CONFLICT_RE.search(raw):
            errors.append(f"{rel}: 检测到未解决的 Git 合并冲突标记")

        # 2. 尾换行与混合行尾（与 .pre-commit-config.yaml / .gitattributes 对齐）
        if raw:
            if not raw.endswith(b"\n"):
                errors.append(f"{rel}: 文件末尾缺少换行符（end-of-file-fixer）")

            has_crlf = b"\r\n" in raw
            has_lf_only = b"\n" in raw.replace(b"\r\n", b"")
            if has_crlf and has_lf_only:
                errors.append(f"{rel}: 检测到混合行尾 CRLF/LF（mixed-line-ending）")
            elif suffix not in CRLF_EXTENSIONS and has_crlf:
                errors.append(f"{rel}: 跨平台源码/配置文件禁止使用 CRLF，请统一为 LF")

        # 3. 尾随空格
        try:
            text = raw.decode("utf-8")
        except UnicodeDecodeError as exc:
            errors.append(f"{rel}: 非法 UTF-8 编码: {exc}")
            continue

        for idx, line in enumerate(text.splitlines(), start=1):
            if line.endswith((" ", "\t")):
                errors.append(f"{rel}:{idx}: 行尾存在多余空白字符（trailing-whitespace）")
                break

        # 4. JSON / TOML / YAML 语法校验
        if suffix == ".json":
            try:
                json.loads(text.lstrip("\ufeff"))
            except json.JSONDecodeError as exc:
                errors.append(f"{rel}: JSON 语法错误: {exc}")
        elif suffix == ".toml":
            try:
                tomllib.loads(text)
            except tomllib.TOMLDecodeError as exc:
                errors.append(f"{rel}: TOML 语法错误: {exc}")
        elif suffix in {".yml", ".yaml"}:
            if yaml_mod is None:
                missing_yaml_files.append(rel)
            else:
                try:
                    list(yaml_mod.safe_load_all(text))
                except Exception as exc:
                    errors.append(f"{rel}: YAML 语法错误: {exc}")

    if missing_yaml_files:
        sample = ", ".join(missing_yaml_files[:5])
        suffix_more = f" 等 {len(missing_yaml_files)} 个文件" if len(missing_yaml_files) > 5 else ""
        errors.append(
            f"缺少 PyYAML 依赖，无法校验 YAML 文件（{sample}{suffix_more}），请先安装: pip install pyyaml==6.0.2"
        )

    return CheckItem("文件卫生与配置语法（EOF/尾空格/行尾/JSON/TOML/YAML）", not errors, errors)


def check_python_lint(
    repo_root: Path,
    rel_paths: list[str],
    *,
    scope: str = "changed",
    check_format: bool = False,
) -> CheckItem:
    errors: list[str] = []
    py_files = [
        rel
        for rel in rel_paths
        if Path(rel).suffix.lower() == ".py" and not rel.startswith("Cpp/island-core/third_party/")
    ]
    if not py_files and scope != "all":
        return CheckItem("Python 语法编译与 Ruff 静态检查", True, ["无变更的 Python 源码文件"])

    for rel in py_files:
        try:
            py_compile.compile(str(repo_root / rel), doraise=True)
        except py_compile.PyCompileError as exc:
            errors.append(f"{rel}: py_compile 失败: {exc.msg}")

    ruff_bin = shutil.which("ruff")
    if ruff_bin is None:
        errors.append("缺少 ruff 工具，无法执行 Python 静态检查与格式化校验，请先安装: pip install ruff==0.17.6")
    else:
        ruff_targets = py_files if py_files else ["."]
        cmd = [ruff_bin, "check", "--config", "ruff.toml", *ruff_targets]
        proc = subprocess.run(cmd, cwd=repo_root, capture_output=True, text=True, encoding="utf-8", errors="replace", check=False)
        if proc.returncode != 0:
            out = (proc.stdout + "\n" + proc.stderr).strip()
            errors.extend(line for line in out.splitlines()[:20] if line.strip())

        if check_format and py_files:
            fmt_cmd = [ruff_bin, "format", "--check", "--config", "ruff.toml", *py_files]
            fmt_proc = subprocess.run(fmt_cmd, cwd=repo_root, capture_output=True, text=True, encoding="utf-8", errors="replace", check=False)
            if fmt_proc.returncode != 0:
                out = (fmt_proc.stdout + "\n" + fmt_proc.stderr).strip()
                errors.extend(line for line in out.splitlines()[:20] if line.strip())

    return CheckItem("Python 语法编译与 Ruff 静态检查", not errors, errors)


def check_go_format(repo_root: Path, rel_paths: list[str], *, scope: str = "changed") -> CheckItem:
    errors: list[str] = []
    go_files = [rel for rel in rel_paths if rel.startswith("Go/settings-center/") and rel.endswith(".go")]
    if not go_files and scope == "all":
        go_dir = repo_root / "Go" / "settings-center"
        if go_dir.is_dir() and any(go_dir.rglob("*.go")):
            go_files = ["Go/settings-center"]
    if not go_files:
        return CheckItem("Go 格式化检查（gofmt）", True, ["无变更的 Go 源码文件"])

    gofmt_bin = shutil.which("gofmt")
    if gofmt_bin is None:
        return CheckItem(
            "Go 格式化检查（gofmt）",
            False,
            [f"缺少 gofmt 工具，无法校验 {len(go_files)} 个 Go 源码目标，请安装 Go 1.27.3 并确保 gofmt 在 PATH 中"],
        )

    proc = subprocess.run([gofmt_bin, "-l", *go_files], cwd=repo_root, capture_output=True, text=True, encoding="utf-8", errors="replace", check=False)
    if proc.returncode != 0:
        errors.append(f"gofmt 执行失败: {proc.stderr.strip()}")
    else:
        unformatted = [line.strip() for line in proc.stdout.splitlines() if line.strip()]
        if unformatted:
            errors.append(f"以下 Go 文件未按 gofmt 格式化: {', '.join(unformatted)}")
    return CheckItem("Go 格式化检查（gofmt）", not errors, errors)


def check_cpp_format(repo_root: Path, rel_paths: list[str]) -> CheckItem:
    errors: list[str] = []
    cpp_files = [
        rel
        for rel in rel_paths
        if Path(rel).suffix.lower() in CPP_FORMAT_EXTENSIONS
        and not rel.startswith("Cpp/island-core/third_party/")
    ]
    if not cpp_files:
        return CheckItem("C++ 增量格式化检查（clang-format）", True, ["无变更的 C++ 源码文件"])

    clang_fmt = shutil.which("clang-format")
    if clang_fmt is None:
        return CheckItem(
            "C++ 增量格式化检查（clang-format）",
            False,
            [f"缺少 clang-format 工具，无法校验 {len(cpp_files)} 个 C++ 源码文件，请安装 clang-format 并确保其在 PATH 中"],
        )

    proc = subprocess.run(
        [clang_fmt, "--dry-run", "--Werror", *cpp_files],
        cwd=repo_root,
        capture_output=True,
        text=True,
        encoding="utf-8",
        errors="replace",
        check=False,
    )
    if proc.returncode != 0:
        out = (proc.stderr or proc.stdout).strip()
        errors.extend(line for line in out.splitlines()[:20] if line.strip())
    return CheckItem("C++ 增量格式化检查（clang-format）", not errors, errors)


def check_contracts_and_workflows(repo_root: Path, *, check_workflow_versions: bool = False) -> list[CheckItem]:
    items: list[CheckItem] = []

    shader_res = verify_crystal_shader(repo_root)
    items.append(CheckItem("受保护着色器 crystal.hlsl SHA-256 锁", bool(shader_res["ok"]), list(shader_res["errors"])))

    ver_res = verify_version_consistency(repo_root, check_workflows=check_workflow_versions)
    ver_details = list(ver_res["errors"])
    if not ver_details and ver_res.get("workflow_warnings"):
        ver_details = [f"[告警] {w}" for w in ver_res["workflow_warnings"]]
    items.append(CheckItem("全仓版本号单一真相源一致性", bool(ver_res["ok"]), ver_details))

    try:
        import check_release_workflows as crw

        wf_ok, wf_errors = crw.run_all_checks(repo_root)
        items.append(CheckItem("工作流安全、模板同步与 CTest 覆盖", wf_ok, wf_errors))
    except ImportError as exc:
        items.append(
            CheckItem(
                "工作流安全、模板同步与 CTest 覆盖",
                False,
                [f"缺少工作流安全校验依赖 PyYAML（{exc}），请先安装: pip install pyyaml==6.0.2"],
            )
        )

    try:
        import generate_package_manifests as gpm

        pkg_errors = gpm.validate_manifests(
            repo_root / "packaging",
            repo_root=repo_root,
            allow_placeholder=False,
        )
        items.append(CheckItem("包管理器清单校验（WinGet/Scoop）", not pkg_errors, pkg_errors))
    except ImportError as exc:
        items.append(
            CheckItem(
                "包管理器清单校验（WinGet/Scoop）",
                False,
                [f"缺少包管理器清单校验依赖 PyYAML（{exc}），请先安装: pip install pyyaml==6.0.2"],
            )
        )

    return items


def run_local_checks(
    repo_root: Path,
    *,
    scope: str = "changed",
    base_ref: str = "origin/main",
    explicit_files: list[str] | None = None,
    check_format: bool = False,
    cpp_format: bool = False,
    check_workflow_versions: bool = False,
) -> dict[str, Any]:
    rel_paths = discover_target_files(repo_root, scope=scope, base_ref=base_ref, explicit_files=explicit_files)
    checks: list[CheckItem] = [
        check_file_hygiene(repo_root, rel_paths),
        check_python_lint(repo_root, rel_paths, scope=scope, check_format=check_format),
        check_go_format(repo_root, rel_paths, scope=scope),
    ]
    if cpp_format:
        checks.append(check_cpp_format(repo_root, rel_paths))
    checks.extend(check_contracts_and_workflows(repo_root, check_workflow_versions=check_workflow_versions))

    passed = all(c.passed for c in checks)
    return {
        "passed": passed,
        "scope": scope,
        "checked_files_count": len(rel_paths),
        "summary": {
            "total": len(checks),
            "passed": sum(1 for c in checks if c.passed),
            "failed": sum(1 for c in checks if not c.passed),
        },
        "checks": [{"name": c.name, "passed": c.passed, "details": c.details} for c in checks],
    }


def main(argv: list[str] | None = None) -> int:
    parser = argparse.ArgumentParser(description="DotIsle 本地一键卫生、格式化与静态分析门禁")
    parser.add_argument("--repo-root", type=Path, default=Path("."), help="仓库根目录")
    parser.add_argument("--scope", choices=("changed", "all"), default="changed", help="文件扫描范围（默认 changed 增量）")
    parser.add_argument("--base-ref", default="origin/main", help="增量模式 Git 对比基准（默认 origin/main）")
    parser.add_argument("--files", nargs="*", help="显式指定待检查文件列表")
    parser.add_argument("--check-format", action="store_true", help="启用 ruff format --check 校验增量 Python 排版")
    parser.add_argument("--cpp-format", action="store_true", help="启用 clang-format --dry-run --Werror 校验增量 C++ 排版")
    parser.add_argument("--check-workflow-versions", action="store_true", help="将 workflow 默认版本漂移升级为阻断错误")
    parser.add_argument("--json-out", type=Path, default=None, help="写入 JSON 报告路径")
    args = parser.parse_args(argv)

    try:
        report = run_local_checks(
            args.repo_root.resolve(),
            scope=args.scope,
            base_ref=args.base_ref,
            explicit_files=args.files,
            check_format=args.check_format,
            cpp_format=args.cpp_format,
            check_workflow_versions=args.check_workflow_versions,
        )
    except subprocess.CalledProcessError as exc:
        print(f"无法确定待检查文件（Git 退出码 {exc.returncode}）: {exc.cmd}", file=sys.stderr)
        return 1
    except ValueError as exc:
        print(f"参数路径校验失败: {exc}", file=sys.stderr)
        return 1

    print("=== DotIsle 本地一键检查报告 ===")
    print(f"扫描范围: {report['scope']} ({report['checked_files_count']} 个文件)")
    for item in report["checks"]:
        status = "PASS" if item["passed"] else "FAIL"
        print(f"[{status}] {item['name']}")
        for d in item["details"]:
            print(f"       - {d}")
    print(
        f"汇总: 通过 {report['summary']['passed']} 项，失败 {report['summary']['failed']} 项 -> "
        f"{'PASS' if report['passed'] else 'FAIL'}"
    )

    if args.json_out:
        args.json_out.parent.mkdir(parents=True, exist_ok=True)
        args.json_out.write_text(json.dumps(report, ensure_ascii=False, indent=2) + "\n", encoding="utf-8")

    return 0 if report["passed"] else 1


if __name__ == "__main__":
    raise SystemExit(main())
