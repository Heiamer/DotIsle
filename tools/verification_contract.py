"""DotIsle 单一权威验证契约模块（供 PR 门禁、发布 E2E、全链路门禁与 CI 工作流共同消费）。"""

from __future__ import annotations

import argparse
import hashlib
import json
import re
import sys
import xml.etree.ElementTree as ET
from dataclasses import dataclass
from pathlib import Path
from typing import Any

DEFAULT_CONTRACT_PATH = Path(__file__).resolve().with_name("verification_contract.json")


def configure_utf8_io() -> None:
    """确保 Windows 默认非 UTF-8 控制台下输出中文不触发 UnicodeEncodeError。"""
    for stream_name in ("stdout", "stderr"):
        stream = getattr(sys, stream_name, None)
        if stream is not None and hasattr(stream, "reconfigure"):
            try:
                stream.reconfigure(encoding="utf-8", errors="replace")
            except (OSError, ValueError):
                pass


def sha256_file(path: Path) -> str:
    h = hashlib.sha256()
    with path.open("rb") as f:
        for chunk in iter(lambda: f.read(1024 * 1024), b""):
            h.update(chunk)
    return h.hexdigest().upper()


@dataclass(frozen=True)
class VerificationContract:
    schema_version: int
    crystal_shader_path: str
    crystal_shader_sha256: str
    required_binaries: frozenset[str]
    forbidden_binaries: frozenset[str]
    required_desktop_exports: tuple[str, ...]
    required_runtime_paths: tuple[str, ...]
    leaked_data_extensions: frozenset[str]
    require_wav_in_sounds: bool


def load_verification_contract(contract_path: Path | None = None) -> VerificationContract:
    path = contract_path or DEFAULT_CONTRACT_PATH
    raw = json.loads(path.read_text(encoding="utf-8"))
    if not isinstance(raw, dict):
        raise TypeError(f"验证契约必须是 JSON 对象: {path}")

    shader = raw.get("crystal_shader")
    if not isinstance(shader, dict):
        raise TypeError(f"验证契约缺少 crystal_shader 配置: {path}")

    shader_path = str(shader.get("path") or "").strip()
    shader_sha256 = str(shader.get("sha256") or "").strip().upper()
    if not shader_path or not re.fullmatch(r"[0-9A-F]{64}", shader_sha256):
        raise ValueError(f"验证契约 crystal_shader 配置无效: {shader!r}")

    return VerificationContract(
        schema_version=int(raw.get("schema_version") or 1),
        crystal_shader_path=shader_path,
        crystal_shader_sha256=shader_sha256,
        required_binaries=frozenset(str(x) for x in raw.get("required_binaries", [])),
        forbidden_binaries=frozenset(str(x).lower() for x in raw.get("forbidden_binaries", [])),
        required_desktop_exports=tuple(str(x) for x in raw.get("required_desktop_exports", [])),
        required_runtime_paths=tuple(str(x) for x in raw.get("required_runtime_paths", [])),
        leaked_data_extensions=frozenset(str(x).lower() for x in raw.get("leaked_data_extensions", [])),
        require_wav_in_sounds=bool(raw.get("require_wav_in_sounds", True)),
    )


def verify_crystal_shader(
    repo_root: Path,
    contract: VerificationContract | None = None,
) -> dict[str, Any]:
    cfg = contract or load_verification_contract()
    shader_file = repo_root / cfg.crystal_shader_path
    res: dict[str, Any] = {
        "ok": True,
        "path": cfg.crystal_shader_path,
        "expected_sha256": cfg.crystal_shader_sha256,
        "actual_sha256": "",
        "errors": [],
    }
    if not shader_file.is_file():
        res["ok"] = False
        res["errors"].append(f"缺少受保护着色器: {shader_file}")
        return res

    digest = sha256_file(shader_file)
    res["actual_sha256"] = digest
    if digest != cfg.crystal_shader_sha256:
        res["ok"] = False
        res["errors"].append(
            f"受保护着色器 {cfg.crystal_shader_path} SHA-256 校验失败: "
            f"实际 {digest} != 锁定 {cfg.crystal_shader_sha256}"
        )
    return res


def verify_source_contract(
    repo_root: Path,
    version: str,
    contract: VerificationContract | None = None,
) -> dict[str, Any]:
    cfg = contract or load_verification_contract()
    res: dict[str, Any] = {"ok": True, "errors": []}

    cmake = repo_root / "Cpp" / "island-core" / "CMakeLists.txt"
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

    shader_res = verify_crystal_shader(repo_root, cfg)
    if shader_res["actual_sha256"]:
        res["crystal_hlsl_sha256"] = shader_res["actual_sha256"]
    if not shader_res["ok"]:
        res["ok"] = False
        res["errors"].extend(shader_res["errors"])

    return res


def resolve_source_version(repo_root: Path) -> str:
    """从单一真相源 Cpp/island-core/CMakeLists.txt 解析语义版本号（X.Y.Z）。"""
    cmake = repo_root / "Cpp" / "island-core" / "CMakeLists.txt"
    if not cmake.is_file():
        raise FileNotFoundError(f"缺少单一真相源 CMakeLists.txt: {cmake}")
    txt = cmake.read_text(encoding="utf-8", errors="replace")
    m = re.search(r"project\(\s*island_core\s+VERSION\s+([0-9]+\.[0-9]+\.[0-9]+)\b", txt)
    if not m:
        raise ValueError(f"无法从 {cmake} 解析 project(island_core VERSION X.Y.Z)")
    return m.group(1)


def verify_version_consistency(
    repo_root: Path,
    expected_version: str | None = None,
    *,
    check_workflows: bool = False,
) -> dict[str, Any]:
    """以 Cpp/island-core/CMakeLists.txt 为单一真相源校验全仓版本声明一致性。

    默认仅将 `.github/workflows/*.yml` 中的旧版本 `default:` 记录到 `workflow_warnings`（非阻断），
    传入 `check_workflows=True` 时将其升级为阻断错误。
    """
    res: dict[str, Any] = {
        "ok": True,
        "source_version": "",
        "expected_version": "",
        "checks": [],
        "errors": [],
        "workflow_warnings": [],
    }

    try:
        ssot_version = resolve_source_version(repo_root)
    except (OSError, ValueError) as exc:
        res["ok"] = False
        res["errors"].append(str(exc))
        return res

    target_version = (expected_version or ssot_version).strip()
    base_version = target_version.split("-")[0]
    comma_version = base_version.replace(".", ",") + ",0"
    res["source_version"] = ssot_version
    res["expected_version"] = base_version

    def record(rel_path: str, field: str, actual: str, expected: str, ok: bool, detail: str = "") -> None:
        entry = {
            "path": rel_path,
            "field": field,
            "actual": actual,
            "expected": expected,
            "ok": ok,
        }
        if detail:
            entry["detail"] = detail
        res["checks"].append(entry)
        if not ok:
            res["ok"] = False
            msg = detail or f"{rel_path} [{field}] 版本漂移: 实际 {actual!r} != 期望 {expected!r}"
            res["errors"].append(msg)

    def check_regex(
        rel_path: str,
        field: str,
        pattern: str,
        expected: str = base_version,
        *,
        flags: int = 0,
    ) -> None:
        target = repo_root / rel_path
        if not target.is_file():
            record(rel_path, field, "<missing>", expected, False, f"缺少版本声明文件: {rel_path}")
            return
        text = target.read_text(encoding="utf-8", errors="replace")
        m = re.search(pattern, text, flags)
        actual = m.group(1) if m else "<not-found>"
        record(rel_path, field, actual, expected, actual == expected)

    # 1. C++ 单一真相源、便携配置与安装更新说明路径
    record(
        "Cpp/island-core/CMakeLists.txt",
        "project_version",
        ssot_version,
        base_version,
        ssot_version == base_version,
    )
    check_regex(
        "Cpp/island-core/CMakeLists.txt",
        "release_notes_install_path",
        r"install\(\s*FILES\s+\.\./\.\./release-notes/DotIsle-([0-9]+\.[0-9]+\.[0-9]+)-Notes\.md\b",
    )

    portable_rel = "Cpp/island-core/Portable.json"
    portable_path = repo_root / portable_rel
    if not portable_path.is_file():
        record(portable_rel, "version", "<missing>", base_version, False, f"缺少便携配置文件: {portable_rel}")
    else:
        try:
            portable_doc = json.loads(portable_path.read_text(encoding="utf-8"))
            portable_ver = (
                str(portable_doc.get("version", "<not-found>"))
                if isinstance(portable_doc, dict)
                else "<invalid-root>"
            )
        except (OSError, ValueError) as exc:
            portable_ver = f"<invalid-json: {exc}>"
        record(portable_rel, "version", portable_ver, base_version, portable_ver == base_version)

    # 1.5 防回退扫描：禁止在 Cpp/island-core/src/ 中重新引入硬编码运行时版本号字面量
    cpp_src_dir = repo_root / "Cpp" / "island-core" / "src"
    if cpp_src_dir.is_dir():
        hardcoded_patterns = (
            re.compile(r'DotIsle(?:-(?:Updater|Calendar))?/([0-9]+\.[0-9]+\.[0-9]+)\b'),
            re.compile(r'点屿\s+DotIsle\s+([0-9]+\.[0-9]+\.[0-9]+)\b'),
            re.compile(r'\bk(?:Current|BackupApp|Module|BuiltinModule)Version\s*=\s*L?"([0-9]+\.[0-9]+\.[0-9]+)"'),
            re.compile(r'SetNamedValue\(\s*L"(?:version|bundleVersion|appVersion)"[^\n]{0,60}L?"([0-9]+\.[0-9]+\.[0-9]+)"'),
            re.compile(r'(?:\b(?:appVersion|bundleVersion)\s*=\s*L?|\\?"(?:appVersion|bundleVersion|version)\\?"\s*(?:\]\s*=|[:=])\s*\\?")([0-9]+\.[0-9]+\.[0-9]+)'),
            re.compile(r'\bstd::w?string\s+version\s*=\s*L?"([0-9]+\.[0-9]+\.[0-9]+)"'),
        )
        block_comment_re = re.compile(r"/\*.*?\*/", re.DOTALL)
        cpp_violations: list[str] = []
        for src_file in sorted(cpp_src_dir.rglob("*")):
            if not src_file.is_file() or src_file.suffix.lower() not in {".h", ".hpp", ".c", ".cpp", ".inl"}:
                continue
            raw_text = src_file.read_text(encoding="utf-8", errors="replace")
            no_blocks = block_comment_re.sub(lambda m: "\n" * m.group(0).count("\n"), raw_text)
            rel_src = src_file.relative_to(repo_root).as_posix()
            for lineno, line in enumerate(no_blocks.splitlines(), start=1):
                # 跳过整行注释（保留字符串内的 // 如 https://）
                stripped = line.lstrip()
                if stripped.startswith("//"):
                    continue
                for pat in hardcoded_patterns:
                    m = pat.search(line)
                    if m:
                        cpp_violations.append(f"{rel_src}:{lineno} (硬编码 {m.group(1)})")
                        break
        record(
            "Cpp/island-core/src",
            "no_hardcoded_runtime_version",
            "clean" if not cpp_violations else ", ".join(cpp_violations[:8]),
            "clean",
            not cpp_violations,
            ""
            if not cpp_violations
            else (
                "检测到 Cpp/island-core/src/ 存在硬编码运行时版本号，请改用 dotisle_version.h "
                f"中的 DOTISLE_VERSION_STR / DOTISLE_VERSION_WSTR: {', '.join(cpp_violations[:8])}"
            ),
        )

    # 2. 更新说明文件存在性
    notes_rel = f"release-notes/DotIsle-{base_version}-Notes.md"
    notes_exists = (repo_root / notes_rel).is_file()
    record(
        notes_rel,
        "release_notes_file",
        notes_rel if notes_exists else "<missing>",
        notes_rel,
        notes_exists,
        "" if notes_exists else f"缺少对应版本的更新说明文件: {notes_rel}",
    )

    # 3. Go 资源文件、清单与默认版本常量
    check_regex("Go/settings-center/resources.rc", "FILEVERSION", r"^\s*FILEVERSION\s+([0-9]+,[0-9]+,[0-9]+,[0-9]+)", comma_version, flags=re.MULTILINE)
    check_regex("Go/settings-center/resources.rc", "PRODUCTVERSION", r"^\s*PRODUCTVERSION\s+([0-9]+,[0-9]+,[0-9]+,[0-9]+)", comma_version, flags=re.MULTILINE)
    check_regex("Go/settings-center/resources.rc", "FileVersion", r'VALUE\s+"FileVersion"\s*,\s*"([0-9]+\.[0-9]+\.[0-9]+)\\0"')
    check_regex("Go/settings-center/resources.rc", "ProductVersion", r'VALUE\s+"ProductVersion"\s*,\s*"([0-9]+\.[0-9]+\.[0-9]+)\\0"')
    manifest_rel = "Go/settings-center/app.manifest"
    manifest_path = repo_root / manifest_rel
    if not manifest_path.is_file():
        record(manifest_rel, "Common-Controls.version", "<missing>", "6.0.0.0", False, f"缺少清单文件: {manifest_rel}")
    else:
        def _local_tag(tag: str) -> str:
            return tag.split("}", 1)[1] if "}" in tag else tag

        try:
            manifest_root = ET.fromstring(manifest_path.read_text(encoding="utf-8", errors="replace"))
        except ET.ParseError as exc:
            record(
                manifest_rel,
                "xml_syntax",
                f"<parse-error: {exc}>",
                "valid-xml",
                False,
                f"清单 XML 解析失败 ({manifest_rel}): {exc}",
            )
        else:
            common_ctrl_versions: list[str] = []
            for dep in manifest_root:
                if _local_tag(dep.tag) != "dependency":
                    continue
                for dep_asm in dep:
                    if _local_tag(dep_asm.tag) != "dependentAssembly":
                        continue
                    for ident in dep_asm:
                        if _local_tag(ident.tag) == "assemblyIdentity" and ident.attrib.get("name") == "Microsoft.Windows.Common-Controls":
                            common_ctrl_versions.append(ident.attrib.get("version", "<missing>"))

            if not common_ctrl_versions:
                record(
                    manifest_rel,
                    "Common-Controls.version",
                    "<not-found>",
                    "6.0.0.0",
                    False,
                    f"{manifest_rel} 缺少 Microsoft.Windows.Common-Controls 依赖声明",
                )
            else:
                cc_ver = common_ctrl_versions[0]
                cc_ok = all(v == "6.0.0.0" for v in common_ctrl_versions)
                record(
                    manifest_rel,
                    "Common-Controls.version",
                    cc_ver if len(common_ctrl_versions) == 1 else ", ".join(common_ctrl_versions),
                    "6.0.0.0",
                    cc_ok,
                    ""
                    if cc_ok
                    else (
                        f"{manifest_rel} 中 Microsoft.Windows.Common-Controls 版本必须固定为 Win32 SxS "
                        f"要求的 6.0.0.0（当前为 {', '.join(common_ctrl_versions)}）"
                    ),
                )

            top_identities = [child for child in manifest_root if _local_tag(child.tag) == "assemblyIdentity"]
            for idx, top_ident in enumerate(top_identities):
                top_ver = top_ident.attrib.get("version", "<missing>")
                top_expected = f"{base_version}.0"
                field_name = "assemblyIdentity.version" if idx == 0 else f"assemblyIdentity[{idx}].version"
                record(
                    manifest_rel,
                    field_name,
                    top_ver,
                    top_expected,
                    top_ver == top_expected,
                )
    check_regex("Go/settings-center/consent/consent_windows.go", "fallback_version", r'return\s+"([0-9]+\.[0-9]+\.[0-9]+)"')
    check_regex("Go/settings-center/diagnostics/bundle.go", "fallback_version", r'ver\s*=\s*"([0-9]+\.[0-9]+\.[0-9]+)"')
    check_regex("Go/settings-center/prefs/backup_migration.go", "MigrationAppVersion", r'MigrationAppVersion\s*=\s*"([0-9]+\.[0-9]+\.[0-9]+)"')

    # 4. Inno Setup 安装器脚本
    check_regex("build/installer_cpp.iss", "AppVersion", r'#define\s+AppVersion\s+"([0-9]+\.[0-9]+\.[0-9]+)"')

    # 5. Python SDK 与 PowerShell SDK
    check_regex("sdk/python/pyproject.toml", "version", r'^\s*version\s*=\s*"([0-9]+\.[0-9]+\.[0-9]+)"', flags=re.MULTILINE)
    check_regex("sdk/python/dotisle/__init__.py", "__version__", r'^\s*__version__\s*=\s*"([0-9]+\.[0-9]+\.[0-9]+)"', flags=re.MULTILINE)
    check_regex("sdk/python/README.md", "title_version", r"^#\s*DotIsle Python SDK\s*\(([0-9]+\.[0-9]+\.[0-9]+)\)", flags=re.MULTILINE)
    check_regex("sdk/powershell/DotIsle/DotIsle.psd1", "ModuleVersion", r"ModuleVersion\s*=\s*'([0-9]+\.[0-9]+\.[0-9]+)'")
    check_regex("sdk/powershell/DotIsle/DotIsle.psm1", "DotIsleVersion", r"\$script:DotIsleVersion\s*=\s*'([0-9]+\.[0-9]+\.[0-9]+)'")
    check_regex("sdk/powershell/README.md", "title_version", r"^#\s*DotIsle PowerShell SDK\s*\(([0-9]+\.[0-9]+\.[0-9]+)\)", flags=re.MULTILINE)

    # 6. README 与 AGENTS 本地构建/打包命令版本
    check_regex("README.md", "e2e_cpp_release_version", r"build/e2e_cpp_release\.py[^\n]*--version\s+([0-9]+\.[0-9]+\.[0-9]+)")
    check_regex("README_EN.md", "e2e_cpp_release_version", r"build/e2e_cpp_release\.py[^\n]*--version\s+([0-9]+\.[0-9]+\.[0-9]+)")
    check_regex("AGENTS.md", "portable_version", r"\$ver\s*=\s*'([0-9]+\.[0-9]+\.[0-9]+)'")

    # 6.5 包管理器清单（Scoop / WinGet）版本一致性
    scoop_rel = "packaging/scoop/dotisle.json"
    scoop_path = repo_root / scoop_rel
    if not scoop_path.is_file():
        record(scoop_rel, "version", "<missing>", base_version, False, f"缺少 Scoop 清单文件: {scoop_rel}")
    else:
        try:
            scoop_doc = json.loads(scoop_path.read_text(encoding="utf-8"))
            scoop_ver = str(scoop_doc.get("version", "<not-found>")) if isinstance(scoop_doc, dict) else "<invalid-root>"
        except (OSError, ValueError) as exc:
            scoop_ver = f"<invalid-json: {exc}>"
        record(scoop_rel, "version", scoop_ver, base_version, scoop_ver == base_version)

    winget_dir_rel = f"packaging/winget/manifests/h/Heiamer/DotIsle/{base_version}"
    for winget_file in (
        "Heiamer.DotIsle.yaml",
        "Heiamer.DotIsle.installer.yaml",
        "Heiamer.DotIsle.locale.en-US.yaml",
        "Heiamer.DotIsle.locale.zh-CN.yaml",
    ):
        check_regex(
            f"{winget_dir_rel}/{winget_file}",
            "PackageVersion",
            r"""^\s*PackageVersion:\s*['"]?([0-9]+\.[0-9]+\.[0-9]+)['"]?\s*$""",
            flags=re.MULTILINE,
        )

    # 7. 可选检测 .github/workflows/*.yml 中的默认版本漂移（默认仅告警不阻断，--check-workflows 开启阻断）
    workflows_dir = repo_root / ".github" / "workflows"
    if workflows_dir.is_dir():
        for wf_name in ("windows-cpp-release.yml", "publish-release-mirrors.yml"):
            wf_file = workflows_dir / wf_name
            if not wf_file.is_file():
                continue
            wf_text = wf_file.read_text(encoding="utf-8", errors="replace")
            m = re.search(r'^\s*default:\s*"([0-9]+\.[0-9]+\.[0-9]+)"', wf_text, re.MULTILINE)
            if m and m.group(1) != base_version:
                rel_wf = f".github/workflows/{wf_name}"
                warn_msg = f"{rel_wf} [inputs.version.default] 版本漂移: 实际 {m.group(1)!r} != 期望 {base_version!r}"
                res["workflow_warnings"].append(warn_msg)
                if check_workflows:
                    record(rel_wf, "inputs.version.default", m.group(1), base_version, False, warn_msg)

    return res


def verify_runtime_layout(
    runtime: Path,
    contract: VerificationContract | None = None,
) -> dict[str, Any]:
    cfg = contract or load_verification_contract()
    res: dict[str, Any] = {"ok": True, "errors": [], "binaries": {}}
    if not runtime.is_dir():
        return {"ok": False, "errors": [f"运行时目录不存在: {runtime}"], "binaries": {}}

    found_bins = {
        p.name
        for p in runtime.iterdir()
        if p.is_file() and p.suffix.lower() in {".exe", ".dll"}
    }
    missing = sorted(cfg.required_binaries - found_bins)
    extra = sorted(found_bins - cfg.required_binaries)
    forbidden = sorted(b for b in found_bins if b.lower() in cfg.forbidden_binaries)

    if missing:
        res["ok"] = False
        res["errors"].append(f"缺少正式二进制: {', '.join(missing)}")
    if forbidden:
        res["ok"] = False
        res["errors"].append(f"发现禁止的旧架构或调试二进制: {', '.join(forbidden)}")
    if extra:
        res["ok"] = False
        res["errors"].append(f"根目录存在非白名单二进制: {', '.join(extra)}")

    for name in sorted(cfg.required_binaries & found_bins):
        p = runtime / name
        size = p.stat().st_size
        if size <= 0:
            res["ok"] = False
            res["errors"].append(f"二进制文件为空: {name}")
        res["binaries"][name] = {"size": size, "sha256": sha256_file(p)}

    for rel in cfg.required_runtime_paths:
        target = runtime / rel
        if not target.exists():
            res["ok"] = False
            res["errors"].append(f"缺少必需随包资源: {rel}")

    if cfg.require_wav_in_sounds:
        sounds_dir = runtime / "Assets" / "Sounds"
        if sounds_dir.is_dir() and not any(sounds_dir.glob("*.wav")):
            res["ok"] = False
            res["errors"].append("Assets/Sounds 目录缺少 .wav 音频资源")

    data_dir = runtime / "Data"
    if data_dir.is_dir():
        leaked = [
            p.relative_to(runtime).as_posix()
            for p in data_dir.rglob("*")
            if p.is_file() and p.suffix.lower() in cfg.leaked_data_extensions
        ]
        if leaked:
            res["ok"] = False
            res["errors"].append(f"检测到私有数据文件泄漏: {', '.join(leaked[:8])}")

    return res


def build_arg_parser() -> argparse.ArgumentParser:
    parser = argparse.ArgumentParser(description="DotIsle 统一验证契约 CLI")
    parser.add_argument(
        "--contract",
        type=Path,
        default=DEFAULT_CONTRACT_PATH,
        help="验证契约 JSON 路径（默认 tools/verification_contract.json）",
    )
    sub = parser.add_subparsers(dest="command", required=True)

    p_shader = sub.add_parser("verify-shader", help="校验受保护 crystal.hlsl 的 SHA-256 锁")
    p_shader.add_argument("--repo", type=Path, default=Path("."), help="仓库根目录")

    p_runtime = sub.add_parser("verify-runtime", help="校验运行时目录的二进制与必需随包资源契约")
    p_runtime.add_argument("--runtime", type=Path, required=True, help="运行时目录路径")

    p_versions = sub.add_parser("verify-versions", help="校验全仓版本号与 CMakeLists.txt 单一真相源的一致性")
    p_versions.add_argument("--repo", type=Path, default=Path("."), help="仓库根目录")
    p_versions.add_argument("--version", default=None, help="期望版本号（默认读取 Cpp/island-core/CMakeLists.txt）")
    p_versions.add_argument(
        "--check-workflows",
        action="store_true",
        help="将 .github/workflows/*.yml 中的默认版本漂移升级为阻断错误",
    )

    return parser


def main(argv: list[str] | None = None) -> int:
    configure_utf8_io()
    args = build_arg_parser().parse_args(argv)
    contract = load_verification_contract(args.contract.resolve())

    if args.command == "verify-shader":
        res = verify_crystal_shader(args.repo.resolve(), contract)
        print(f"CRYSTAL_SHA256={res['actual_sha256']}")
        if not res["ok"]:
            for err in res["errors"]:
                print(err, file=sys.stderr)
            return 1
        return 0

    if args.command == "verify-runtime":
        res = verify_runtime_layout(args.runtime.resolve(), contract)
        print(json.dumps(res, ensure_ascii=False, indent=2))
        return 0 if res["ok"] else 1

    if args.command == "verify-versions":
        res = verify_version_consistency(
            args.repo.resolve(),
            expected_version=args.version,
            check_workflows=args.check_workflows,
        )
        print(json.dumps(res, ensure_ascii=False, indent=2))
        return 0 if res["ok"] else 1

    return 2


if __name__ == "__main__":
    raise SystemExit(main())
