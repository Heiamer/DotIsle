"""WinGet 与 Scoop 包管理器分发清单生成与校验工具。

支持根据版本号（可直接传入或从 Cpp/island-core/CMakeLists.txt 动态读取）、
安装包/便携包 SHA-256 校验和（可直接传入或从官方 SHA256.txt 清单解析）与
HTTPS 发布地址生成合规的 WinGet 1.6.0 与 Scoop 清单，并执行完整格式校验。
"""

from __future__ import annotations

import argparse
import datetime as dt
import json
import re
import sys
import urllib.parse
from dataclasses import dataclass
from pathlib import Path
from typing import Any

REPO_ROOT = Path(__file__).resolve().parent.parent.parent
DEFAULT_CMAKE_PATH = REPO_ROOT / "Cpp" / "island-core" / "CMakeLists.txt"
TEMPLATES_DIR = Path(__file__).resolve().parent / "templates"

_SEMVER_RE = re.compile(
    r"^(?:0|[1-9]\d*)\.(?:0|[1-9]\d*)\.(?:0|[1-9]\d*)"
    r"(?:-(?:0|[1-9]\d*|\d*[A-Za-z-][0-9A-Za-z-]*)(?:\.(?:0|[1-9]\d*|\d*[A-Za-z-][0-9A-Za-z-]*))*)?$"
)
_SHA256_RE = re.compile(r"^[0-9a-fA-F]{64}$")
_DATE_RE = re.compile(r"^\d{4}-\d{2}-\d{2}$")
_PLACEHOLDER_RE = re.compile(r"\$\{[A-Z0-9_]+\}")
_SAFE_HTTPS_URL_RE = re.compile(r"^https://[A-Za-z0-9._~:/?@!$&()*+,;=%-]+$")
_YAML_FORBIDDEN_CHARS = set("\"'\\#{}[]`|>")
_YAML_LEADING_INDICATORS = set("-?:,&*!%@")


@dataclass(frozen=True)
class ManifestInputs:
    version: str
    installer_url: str
    installer_sha256: str
    portable_url: str
    portable_sha256: str
    release_date: str
    release_notes_url: str


def read_version_from_cmake(cmake_path: Path = DEFAULT_CMAKE_PATH) -> str:
    """从 Cpp/island-core/CMakeLists.txt 动态解析 project(island_core VERSION x.y.z)。"""
    text = cmake_path.read_text(encoding="utf-8")
    match = re.search(r"project\(\s*island_core\s+VERSION\s+(\d+\.\d+\.\d+)\b", text)
    if not match:
        raise ValueError(f"无法从 {cmake_path} 解析 project(island_core VERSION x.y.z)")
    return validate_version(match.group(1))


def validate_version(version: str) -> str:
    """严格校验标准 SemVer 2.0.0 版本号（不含前导 v，禁止尾点/连续点/空标识符）。"""
    if any(ord(ch) < 0x20 or ord(ch) >= 0x7F for ch in version):
        raise ValueError(f"非法版本号（包含控制字符或非 ASCII 字符）: {version!r}")
    clean = version.strip()
    if not _SEMVER_RE.fullmatch(clean) or len(clean) > 64:
        raise ValueError(f"非法版本号（需为标准 SemVer 2.0.0 且不含前导 v）: {version!r}")
    return clean


def validate_sha256(digest: str, *, label: str = "sha256") -> str:
    """严格校验 64 位十六进制 SHA-256 摘要并返回小写规范形式。"""
    clean = digest.strip()
    if not _SHA256_RE.fullmatch(clean):
        raise ValueError(f"非法 {label} SHA-256 校验和（必须为 64 位十六进制）: {digest!r}")
    return clean.lower()


def validate_https_url(url: str, *, label: str = "url") -> str:
    """严格校验公网 HTTPS 发布地址（白名单字符集，拒绝引号/反斜杠/空白/控制字符/0x7F）。"""
    if any(ord(ch) < 0x20 or ord(ch) >= 0x7F for ch in url):
        raise ValueError(f"非法 {label}（包含控制字符或非 ASCII 字符）: {url!r}")
    clean = url.strip()
    if not _SAFE_HTTPS_URL_RE.fullmatch(clean):
        raise ValueError(f"非法 {label}（包含不允许的字符或非 https:// 地址）: {url!r}")
    parsed = urllib.parse.urlsplit(clean)
    if (
        parsed.scheme != "https"
        or not parsed.netloc
        or not parsed.hostname
        or parsed.username
        or parsed.password
        or parsed.fragment
    ):
        raise ValueError(f"非法 {label}（必须为无凭据的 https:// 地址）: {url!r}")
    return clean


def validate_release_date(release_date: str) -> str:
    """校验 YYYY-MM-DD 格式的发布日期。"""
    clean = release_date.strip()
    if not _DATE_RE.fullmatch(clean):
        raise ValueError(f"非法发布日期（需为 YYYY-MM-DD）: {release_date!r}")
    dt.date.fromisoformat(clean)
    return clean


def parse_sha256_manifest(manifest_text: str) -> dict[str, str]:
    """解析标准 `<64-hex>  <filename>` 或 `<64-hex> *<filename>` 校验和清单。"""
    result: dict[str, str] = {}
    cleaned = manifest_text.lstrip("\ufeff")
    for raw_line in cleaned.splitlines():
        line = raw_line.strip()
        if not line:
            continue
        parts = line.split()
        if len(parts) < 2:
            continue
        digest, filename = parts[0], parts[1].lstrip("*")
        if _SHA256_RE.fullmatch(digest):
            result[filename] = digest.lower()
    return result


def build_default_urls(version: str, repo: str = "Heiamer/DotIsle") -> tuple[str, str, str]:
    """根据版本号生成官方 GitHub Release 安装包、便携包与发布说明 URL。"""
    ver = validate_version(version)
    base = f"https://github.com/{repo}/releases/download/v{ver}"
    installer_url = f"{base}/DotIsle-{ver}-Setup.exe"
    portable_url = f"{base}/LyricIsland-{ver}-Portable.zip"
    notes_url = f"https://github.com/{repo}/releases/tag/v{ver}"
    return installer_url, portable_url, notes_url


def _format_yaml_scalar(value: str, *, key: str) -> str:
    """严格校验 WinGet YAML 标量值，防止 YAML 注释/键值/流语法注入。"""
    if not value or any(ord(ch) < 0x20 or ord(ch) >= 0x7F or ch.isspace() for ch in value):
        raise ValueError(f"WinGet YAML 字段 {key} 包含非法空白或控制字符: {value!r}")
    if any(ch in _YAML_FORBIDDEN_CHARS for ch in value):
        raise ValueError(f"WinGet YAML 字段 {key} 包含禁止字符: {value!r}")
    if value[0] in _YAML_LEADING_INDICATORS or ": " in value or " #" in value:
        raise ValueError(f"WinGet YAML 字段 {key} 包含非法 YAML 语法前缀或分隔符: {value!r}")
    return value


def _render_yaml_template(template_path: Path, mapping: dict[str, str]) -> str:
    raw = template_path.read_text(encoding="utf-8")

    def _replace(match: re.Match[str]) -> str:
        key = match.group(0)[2:-1]
        if key not in mapping:
            raise ValueError(f"模板 {template_path.name} 包含未知占位符: {match.group(0)}")
        return _format_yaml_scalar(mapping[key], key=key)

    rendered = _PLACEHOLDER_RE.sub(_replace, raw)
    leftover = _PLACEHOLDER_RE.findall(rendered)
    if leftover:
        raise ValueError(f"模板 {template_path.name} 存在未替换占位符: {leftover}")
    return rendered.replace("\r\n", "\n")


def _substitute_json_placeholders(obj: Any, mapping: dict[str, str], template_name: str) -> Any:
    if isinstance(obj, str):
        def _replace(match: re.Match[str]) -> str:
            key = match.group(0)[2:-1]
            if key not in mapping:
                raise ValueError(f"模板 {template_name} 包含未知占位符: {match.group(0)}")
            return mapping[key]

        replaced = _PLACEHOLDER_RE.sub(_replace, obj)
        leftover = _PLACEHOLDER_RE.findall(replaced)
        if leftover:
            raise ValueError(f"模板 {template_name} 存在未替换占位符: {leftover}")
        return replaced
    if isinstance(obj, list):
        return [_substitute_json_placeholders(item, mapping, template_name) for item in obj]
    if isinstance(obj, dict):
        return {k: _substitute_json_placeholders(v, mapping, template_name) for k, v in obj.items()}
    return obj


def _render_json_template(template_path: Path, mapping: dict[str, str]) -> str:
    """使用 json.loads + json.dumps 安全渲染 Scoop JSON 清单，彻底杜绝裸字符串替换注入。"""
    template_doc = json.loads(template_path.read_text(encoding="utf-8"))
    rendered_doc = _substitute_json_placeholders(template_doc, mapping, template_path.name)
    return json.dumps(rendered_doc, indent=4, ensure_ascii=False) + "\n"


def generate_manifests(
    inputs: ManifestInputs,
    output_dir: Path,
    templates_dir: Path = TEMPLATES_DIR,
) -> dict[str, Path]:
    """生成 WinGet 1.6.0（4 个 YAML）与 Scoop（1 个 JSON）分发清单并返回输出路径映射。"""
    ver = validate_version(inputs.version)
    installer_url = validate_https_url(inputs.installer_url, label="installer_url")
    portable_url = validate_https_url(inputs.portable_url, label="portable_url")
    release_notes_url = validate_https_url(inputs.release_notes_url, label="release_notes_url")
    installer_sha_lower = validate_sha256(inputs.installer_sha256, label="installer_sha256")
    portable_sha_lower = validate_sha256(inputs.portable_sha256, label="portable_sha256")
    release_date = validate_release_date(inputs.release_date)

    mapping = {
        "VERSION": ver,
        "INSTALLER_URL": installer_url,
        "INSTALLER_SHA256_UPPER": installer_sha_lower.upper(),
        "PORTABLE_URL": portable_url,
        "PORTABLE_SHA256_LOWER": portable_sha_lower,
        "RELEASE_DATE": release_date,
        "RELEASE_NOTES_URL": release_notes_url,
    }

    winget_out = output_dir / "winget" / "manifests" / "h" / "Heiamer" / "DotIsle" / ver
    scoop_out = output_dir / "scoop" / "bucket"
    winget_out.mkdir(parents=True, exist_ok=True)
    scoop_out.mkdir(parents=True, exist_ok=True)

    outputs: dict[str, Path] = {}
    winget_templates = (
        ("winget_version", "Heiamer.DotIsle.yaml"),
        ("winget_installer", "Heiamer.DotIsle.installer.yaml"),
        ("winget_locale_en", "Heiamer.DotIsle.locale.en-US.yaml"),
        ("winget_locale_zh", "Heiamer.DotIsle.locale.zh-CN.yaml"),
    )
    for key, filename in winget_templates:
        src = templates_dir / "winget" / f"{filename}.tmpl"
        dst = winget_out / filename
        dst.write_text(_render_yaml_template(src, mapping), encoding="utf-8", newline="\n")
        outputs[key] = dst

    scoop_dst = scoop_out / "dotisle.json"
    scoop_src = templates_dir / "scoop" / "dotisle.json.tmpl"
    scoop_dst.write_text(_render_json_template(scoop_src, mapping), encoding="utf-8", newline="\n")
    outputs["scoop"] = scoop_dst

    return outputs


def _load_yaml_doc(path: Path) -> dict[str, Any]:
    import yaml  # type: ignore[import-untyped]

    raw = path.read_text(encoding="utf-8")
    if "\r" in raw:
        raise ValueError(f"清单文件必须使用 LF 换行符: {path}")
    if _PLACEHOLDER_RE.search(raw):
        raise ValueError(f"清单文件存在未替换占位符: {path}")
    doc = yaml.safe_load(raw)
    if not isinstance(doc, dict):
        raise ValueError(f"YAML 根节点必须为映射对象: {path}")
    return doc


def validate_generated_manifests(
    outputs: dict[str, Path],
    expected: ManifestInputs,
) -> None:
    """对生成的 WinGet YAML 与 Scoop JSON 执行完整结构与字段契约校验。"""
    ver = validate_version(expected.version)
    installer_sha_upper = validate_sha256(expected.installer_sha256, label="installer_sha256").upper()
    portable_sha_lower = validate_sha256(expected.portable_sha256, label="portable_sha256")

    # 1. WinGet version manifest
    v_doc = _load_yaml_doc(outputs["winget_version"])
    if v_doc.get("PackageIdentifier") != "Heiamer.DotIsle":
        raise ValueError("WinGet version 清单 PackageIdentifier 不匹配")
    if v_doc.get("PackageVersion") != ver:
        raise ValueError("WinGet version 清单 PackageVersion 不匹配")
    if v_doc.get("DefaultLocale") != "en-US":
        raise ValueError("WinGet version 清单 DefaultLocale 必须为 en-US")
    if v_doc.get("ManifestType") != "version" or v_doc.get("ManifestVersion") != "1.6.0":
        raise ValueError("WinGet version 清单 ManifestType/ManifestVersion 无效")

    # 2. WinGet installer manifest
    i_doc = _load_yaml_doc(outputs["winget_installer"])
    if i_doc.get("PackageIdentifier") != "Heiamer.DotIsle" or i_doc.get("PackageVersion") != ver:
        raise ValueError("WinGet installer 清单标识或版本不匹配")
    if i_doc.get("ManifestType") != "installer" or i_doc.get("ManifestVersion") != "1.6.0":
        raise ValueError("WinGet installer 清单 ManifestType/ManifestVersion 无效")
    if i_doc.get("InstallerType") != "inno" or i_doc.get("Scope") != "user":
        raise ValueError("WinGet installer 清单 InstallerType/Scope 无效")
    installers = i_doc.get("Installers")
    if not isinstance(installers, list) or len(installers) != 1:
        raise ValueError("WinGet installer 清单必须包含 1 个 x64 安装器条目")
    entry = installers[0]
    if entry.get("Architecture") != "x64":
        raise ValueError("WinGet installer 架构必须为 x64")
    if entry.get("InstallerUrl") != expected.installer_url:
        raise ValueError("WinGet installer URL 不匹配")
    if entry.get("InstallerSha256") != installer_sha_upper:
        raise ValueError("WinGet installer SHA-256 不匹配或未规范为大写")

    # 3. WinGet locales (en-US + zh-CN)
    en_doc = _load_yaml_doc(outputs["winget_locale_en"])
    if en_doc.get("PackageLocale") != "en-US" or en_doc.get("ManifestType") != "defaultLocale":
        raise ValueError("WinGet en-US 清单字段无效")
    if en_doc.get("PackageVersion") != ver or en_doc.get("ReleaseNotesUrl") != expected.release_notes_url:
        raise ValueError("WinGet en-US 清单版本或 ReleaseNotesUrl 不匹配")

    zh_doc = _load_yaml_doc(outputs["winget_locale_zh"])
    if zh_doc.get("PackageLocale") != "zh-CN" or zh_doc.get("ManifestType") != "locale":
        raise ValueError("WinGet zh-CN 清单字段无效")
    if zh_doc.get("PackageVersion") != ver or zh_doc.get("ReleaseNotesUrl") != expected.release_notes_url:
        raise ValueError("WinGet zh-CN 清单版本或 ReleaseNotesUrl 不匹配")

    # 4. Scoop JSON manifest
    scoop_raw = outputs["scoop"].read_text(encoding="utf-8")
    if "\r" in scoop_raw:
        raise ValueError(f"Scoop 清单必须使用 LF 换行符: {outputs['scoop']}")
    if _PLACEHOLDER_RE.search(scoop_raw):
        raise ValueError(f"Scoop 清单存在未替换占位符: {outputs['scoop']}")
    scoop_doc = json.loads(scoop_raw)
    if scoop_doc.get("version") != ver:
        raise ValueError("Scoop 清单 version 不匹配")
    arch64 = scoop_doc.get("architecture", {}).get("64bit", {})
    if arch64.get("url") != expected.portable_url:
        raise ValueError("Scoop 64bit url 不匹配")
    if arch64.get("hash") != portable_sha_lower:
        raise ValueError("Scoop 64bit hash 不匹配或未规范为小写")
    if arch64.get("extract_dir") != f"LyricIsland-{ver}":
        raise ValueError("Scoop 64bit extract_dir 不匹配")
    if scoop_doc.get("bin") != "LyricIsland.exe" or scoop_doc.get("persist") != "Data":
        raise ValueError("Scoop bin/persist 配置不匹配")


def main(argv: list[str] | None = None) -> int:
    parser = argparse.ArgumentParser(description="生成并校验 DotIsle 的 WinGet 与 Scoop 分发清单")
    parser.add_argument("--version", help="目标版本号（不含 v，例如 5.6.4）；留空时可配合 --version-from-cmake 自动读取")
    parser.add_argument("--version-from-cmake", action="store_true", help="从 Cpp/island-core/CMakeLists.txt 自动解析版本号")
    parser.add_argument("--cmake-file", type=Path, default=DEFAULT_CMAKE_PATH, help="CMakeLists.txt 路径")
    parser.add_argument("--sha256-file", type=Path, help="官方 SHA256.txt 清单文件路径（自动提取 Setup.exe 与 Portable.zip 摘要）")
    parser.add_argument("--installer-sha256", help="DotIsle-<ver>-Setup.exe 的 64 位 SHA-256")
    parser.add_argument("--portable-sha256", help="LyricIsland-<ver>-Portable.zip 的 64 位 SHA-256")
    parser.add_argument("--installer-url", help="安装包 HTTPS 下载地址（默认按 GitHub Release 规律生成）")
    parser.add_argument("--portable-url", help="便携包 HTTPS 下载地址（默认按 GitHub Release 规律生成）")
    parser.add_argument("--release-notes-url", help="发布说明 HTTPS 地址（默认按 GitHub Tag 规律生成）")
    parser.add_argument(
        "--release-date",
        default=dt.datetime.now(dt.UTC).date().isoformat(),
        help="发布日期（YYYY-MM-DD，默认当天 UTC）",
    )
    parser.add_argument("--output-dir", type=Path, required=True, help="清单输出根目录")
    parser.add_argument("--skip-validate", action="store_true", help="跳过生成后的 YAML/JSON 校验")
    args = parser.parse_args(argv)

    if args.version:
        version = validate_version(args.version)
    elif args.version_from_cmake:
        version = read_version_from_cmake(args.cmake_file)
    else:
        parser.error("必须指定 --version 或 --version-from-cmake")

    installer_sha = args.installer_sha256 or ""
    portable_sha = args.portable_sha256 or ""
    if args.sha256_file is not None:
        parsed = parse_sha256_manifest(args.sha256_file.read_text(encoding="utf-8"))
        if not installer_sha:
            installer_sha = parsed.get(f"DotIsle-{version}-Setup.exe", "")
        if not portable_sha:
            portable_sha = parsed.get(f"LyricIsland-{version}-Portable.zip", "")

    if not installer_sha or not portable_sha:
        parser.error("必须通过 --installer-sha256 / --portable-sha256 或 --sha256-file 提供真实 SHA-256 校验和")

    default_installer_url, default_portable_url, default_notes_url = build_default_urls(version)
    inputs = ManifestInputs(
        version=version,
        installer_url=args.installer_url or default_installer_url,
        installer_sha256=installer_sha,
        portable_url=args.portable_url or default_portable_url,
        portable_sha256=portable_sha,
        release_date=args.release_date,
        release_notes_url=args.release_notes_url or default_notes_url,
    )

    outputs = generate_manifests(inputs, args.output_dir)
    if not args.skip_validate:
        validate_generated_manifests(outputs, inputs)

    for key, path in sorted(outputs.items()):
        print(f"[OK] {key}: {path}")
    return 0


if __name__ == "__main__":
    sys.exit(main())
