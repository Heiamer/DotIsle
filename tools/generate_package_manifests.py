#!/usr/bin/env python3
"""Generate and validate WinGet and Scoop package manifests for DotIsle.

Supports two explicit SHA-256 modes:
- Template mode (`--allow-placeholder`): emits explicit placeholder tokens for
  pre-release manifest templates in the repository.
- Release mode (default when generating with hashes, or `--strict-sha256` when
  validating): requires valid 64-character hexadecimal non-zero SHA-256 digests
  supplied either directly or parsed from `DotIsle-<version>-SHA256.txt`.
"""

from __future__ import annotations

import argparse
import json
import re
import sys
from pathlib import Path
from typing import Any

import yaml

PACKAGE_IDENTIFIER = "Heiamer.DotIsle"
PUBLISHER = "Heiamer"
PACKAGE_NAME = "DotIsle"
PACKAGE_NAME_ZH = "点屿 DotIsle"
LICENSE_NAME = "MIT"
REPO_URL = "https://github.com/Heiamer/DotIsle"
ISSUES_URL = "https://github.com/Heiamer/DotIsle/issues"
WINGET_MANIFEST_VERSION = "1.6.0"
PLACEHOLDER_SHA256 = "REPLACE_WITH_64_HEX_SHA256"

_SEMVER_RE = re.compile(r"^\d+\.\d+\.\d+(?:-[0-9A-Za-z.-]+)?$")
_SHA256_RE = re.compile(r"^[0-9A-Fa-f]{64}$")
_CMAKE_VERSION_RE = re.compile(r"project\s*\(\s*island_core\s+VERSION\s+([0-9]+\.[0-9]+\.[0-9]+)")
_ISS_VERSION_RE = re.compile(r'#define\s+AppVersion\s+"([^"]+)"')
_CHECKSUM_LINE_RE = re.compile(r"^\s*([0-9A-Fa-f]{64})\s+\*?(\S+)\s*$")


def read_repo_versions(repo_root: Path) -> dict[str, str]:
    """Read canonical versions from CMakeLists.txt and build/installer_cpp.iss."""
    versions: dict[str, str] = {}
    cmake_path = repo_root / "Cpp" / "island-core" / "CMakeLists.txt"
    if cmake_path.is_file():
        match = _CMAKE_VERSION_RE.search(cmake_path.read_text(encoding="utf-8"))
        if match:
            versions["cmake"] = match.group(1)
    iss_path = repo_root / "build" / "installer_cpp.iss"
    if iss_path.is_file():
        match = _ISS_VERSION_RE.search(iss_path.read_text(encoding="utf-8-sig"))
        if match:
            versions["installer_iss"] = match.group(1)
    return versions


def canonical_repo_version(repo_root: Path) -> str:
    versions = read_repo_versions(repo_root)
    if "cmake" not in versions:
        raise ValueError("Unable to locate project(island_core VERSION ...) in CMakeLists.txt")
    return versions["cmake"]


def validate_version(version: str) -> str:
    if not _SEMVER_RE.match(version):
        raise ValueError(f"Invalid semantic version: {version!r}")
    return version


def validate_sha256(value: str, *, allow_placeholder: bool, uppercase: bool) -> str:
    raw = value.strip()
    if allow_placeholder and raw == PLACEHOLDER_SHA256:
        return PLACEHOLDER_SHA256
    if not _SHA256_RE.match(raw):
        raise ValueError(f"Invalid SHA-256 digest: {value!r}")
    if set(raw.lower()) == {"0"}:
        raise ValueError("All-zero SHA-256 digest is not allowed")
    return raw.upper() if uppercase else raw.lower()


def parse_checksums_file(path: Path) -> dict[str, str]:
    """Parse standard `<sha256>  <filename>` checksum files."""
    checksums: dict[str, str] = {}
    for line in path.read_text(encoding="utf-8").splitlines():
        if not line.strip():
            continue
        match = _CHECKSUM_LINE_RE.match(line)
        if not match:
            raise ValueError(f"Malformed checksum line in {path}: {line!r}")
        digest, filename = match.group(1), match.group(2)
        checksums[filename] = digest
    return checksums


def installer_filename(version: str) -> str:
    return f"DotIsle-{version}-Setup.exe"


def portable_filename(version: str) -> str:
    return f"DotIsle-{version}-Portable.7z"


def release_download_url(version: str, filename: str) -> str:
    return f"{REPO_URL}/releases/download/v{version}/{filename}"


def build_winget_manifests(
    version: str,
    installer_sha256: str,
    *,
    allow_placeholder: bool = False,
) -> dict[str, dict[str, Any]]:
    validate_version(version)
    sha = validate_sha256(
        installer_sha256,
        allow_placeholder=allow_placeholder,
        uppercase=True,
    )
    setup_file = installer_filename(version)
    setup_url = release_download_url(version, setup_file)

    version_doc: dict[str, Any] = {
        "PackageIdentifier": PACKAGE_IDENTIFIER,
        "PackageVersion": version,
        "DefaultLocale": "en-US",
        "ManifestType": "version",
        "ManifestVersion": WINGET_MANIFEST_VERSION,
    }
    installer_doc: dict[str, Any] = {
        "PackageIdentifier": PACKAGE_IDENTIFIER,
        "PackageVersion": version,
        "InstallerLocale": "zh-CN",
        "Platform": ["Windows.Desktop"],
        "MinimumOSVersion": "10.0.19041.0",
        "InstallerType": "inno",
        "Scope": "user",
        "InstallModes": ["interactive", "silent", "silentWithProgress"],
        "UpgradeBehavior": "install",
        "Installers": [
            {
                "Architecture": "x64",
                "InstallerUrl": setup_url,
                "InstallerSha256": sha,
            }
        ],
        "ManifestType": "installer",
        "ManifestVersion": WINGET_MANIFEST_VERSION,
    }
    en_locale_doc: dict[str, Any] = {
        "PackageIdentifier": PACKAGE_IDENTIFIER,
        "PackageVersion": version,
        "PackageLocale": "en-US",
        "Publisher": PUBLISHER,
        "PublisherUrl": REPO_URL,
        "PublisherSupportUrl": ISSUES_URL,
        "PackageName": PACKAGE_NAME,
        "PackageUrl": REPO_URL,
        "License": LICENSE_NAME,
        "LicenseUrl": f"{REPO_URL}/blob/main/LICENSE",
        "ShortDescription": "Native Windows desktop island for lyrics, notifications, timers, and widgets.",
        "Tags": ["lyrics", "island", "widgets", "notifications", "windows"],
        "ReleaseNotesUrl": f"{REPO_URL}/releases/tag/v{version}",
        "ManifestType": "defaultLocale",
        "ManifestVersion": WINGET_MANIFEST_VERSION,
    }
    zh_locale_doc: dict[str, Any] = {
        "PackageIdentifier": PACKAGE_IDENTIFIER,
        "PackageVersion": version,
        "PackageLocale": "zh-CN",
        "Publisher": PUBLISHER,
        "PublisherUrl": REPO_URL,
        "PublisherSupportUrl": ISSUES_URL,
        "PackageName": PACKAGE_NAME_ZH,
        "PackageUrl": REPO_URL,
        "License": LICENSE_NAME,
        "LicenseUrl": f"{REPO_URL}/blob/main/LICENSE",
        "ShortDescription": "原生 Windows 桌面灵动岛，集成歌词、通知、计时与桌面小组件。",
        "Tags": ["点屿", "灵动岛", "歌词", "桌面小组件", "通知"],
        "ReleaseNotesUrl": f"{REPO_URL}/releases/tag/v{version}",
        "ManifestType": "locale",
        "ManifestVersion": WINGET_MANIFEST_VERSION,
    }
    return {
        f"{PACKAGE_IDENTIFIER}.yaml": version_doc,
        f"{PACKAGE_IDENTIFIER}.installer.yaml": installer_doc,
        f"{PACKAGE_IDENTIFIER}.locale.en-US.yaml": en_locale_doc,
        f"{PACKAGE_IDENTIFIER}.locale.zh-CN.yaml": zh_locale_doc,
    }


def build_scoop_manifest(
    version: str,
    portable_sha256: str,
    *,
    allow_placeholder: bool = False,
) -> dict[str, Any]:
    validate_version(version)
    sha = validate_sha256(
        portable_sha256,
        allow_placeholder=allow_placeholder,
        uppercase=False,
    )
    archive = portable_filename(version)
    return {
        "version": version,
        "description": "Native Windows desktop island for lyrics, notifications, timers, and widgets.",
        "homepage": REPO_URL,
        "license": LICENSE_NAME,
        "architecture": {
            "64bit": {
                "url": release_download_url(version, archive),
                "hash": sha,
                "extract_dir": f"DotIsle-{version}",
            }
        },
        "bin": "LyricIsland.exe",
        "shortcuts": [["LyricIsland.exe", "DotIsle"]],
        "persist": "Data",
        "checkver": {"github": REPO_URL},
        "autoupdate": {
            "architecture": {
                "64bit": {
                    "url": f"{REPO_URL}/releases/download/v$version/DotIsle-$version-Portable.7z",
                    "extract_dir": "DotIsle-$version",
                }
            },
            "hash": {
                "url": f"{REPO_URL}/releases/download/v$version/DotIsle-$version-SHA256.txt",
            },
        },
    }


def _dump_winget_yaml(doc: dict[str, Any], schema_type: str) -> str:
    schema_header = (
        f"# yaml-language-server: $schema="
        f"https://aka.ms/winget-manifest.{schema_type}.{WINGET_MANIFEST_VERSION}.schema.json\n"
    )
    body = yaml.safe_dump(
        doc,
        sort_keys=False,
        allow_unicode=True,
        default_flow_style=False,
    )
    return schema_header + body


def write_manifests(
    output_root: Path,
    version: str,
    installer_sha256: str,
    portable_sha256: str,
    *,
    allow_placeholder: bool = False,
) -> list[Path]:
    written: list[Path] = []
    winget_dir = output_root / "winget" / "manifests" / "h" / "Heiamer" / "DotIsle" / version
    winget_dir.mkdir(parents=True, exist_ok=True)

    winget_docs = build_winget_manifests(
        version,
        installer_sha256,
        allow_placeholder=allow_placeholder,
    )
    schema_map = {
        f"{PACKAGE_IDENTIFIER}.yaml": "version",
        f"{PACKAGE_IDENTIFIER}.installer.yaml": "installer",
        f"{PACKAGE_IDENTIFIER}.locale.en-US.yaml": "defaultLocale",
        f"{PACKAGE_IDENTIFIER}.locale.zh-CN.yaml": "locale",
    }
    for filename, doc in winget_docs.items():
        target = winget_dir / filename
        target.write_text(
            _dump_winget_yaml(doc, schema_map[filename]),
            encoding="utf-8",
            newline="\n",
        )
        written.append(target)

    scoop_dir = output_root / "scoop"
    scoop_dir.mkdir(parents=True, exist_ok=True)
    scoop_path = scoop_dir / "dotisle.json"
    scoop_doc = build_scoop_manifest(
        version,
        portable_sha256,
        allow_placeholder=allow_placeholder,
    )
    scoop_path.write_text(
        json.dumps(scoop_doc, ensure_ascii=False, indent=2) + "\n",
        encoding="utf-8",
        newline="\n",
    )
    written.append(scoop_path)
    return written


def validate_manifests(
    packaging_root: Path,
    *,
    expected_version: str | None = None,
    repo_root: Path | None = None,
    allow_placeholder: bool = False,
) -> list[str]:
    """Validate WinGet and Scoop manifests. Returns a list of error strings (empty = valid)."""
    errors: list[str] = []

    if repo_root is not None:
        repo_versions = read_repo_versions(repo_root)
        if "cmake" not in repo_versions:
            errors.append("Missing canonical version in Cpp/island-core/CMakeLists.txt")
        if "installer_iss" not in repo_versions:
            errors.append("Missing AppVersion in build/installer_cpp.iss")
        if (
            "cmake" in repo_versions
            and "installer_iss" in repo_versions
            and repo_versions["cmake"] != repo_versions["installer_iss"]
        ):
            errors.append(
                f"Version mismatch between CMakeLists.txt ({repo_versions['cmake']}) "
                f"and installer_cpp.iss ({repo_versions['installer_iss']})"
            )
        if expected_version is None and "cmake" in repo_versions:
            expected_version = repo_versions["cmake"]

    scoop_path = packaging_root / "scoop" / "dotisle.json"
    scoop_version: str | None = None
    if not scoop_path.is_file():
        errors.append(f"Missing Scoop manifest: {scoop_path}")
    else:
        try:
            scoop = json.loads(scoop_path.read_text(encoding="utf-8"))
        except Exception as exc:
            errors.append(f"Invalid JSON in {scoop_path}: {exc}")
            scoop = None
        if isinstance(scoop, dict):
            for key in (
                "version",
                "description",
                "homepage",
                "license",
                "architecture",
                "bin",
                "persist",
                "checkver",
                "autoupdate",
            ):
                if key not in scoop or not scoop[key]:
                    errors.append(f"Scoop manifest missing required field: {key}")
            scoop_version = str(scoop.get("version", ""))
            if not _SEMVER_RE.match(scoop_version):
                errors.append(f"Scoop manifest invalid version: {scoop_version!r}")
            arch64 = (scoop.get("architecture") or {}).get("64bit")
            if not isinstance(arch64, dict):
                errors.append("Scoop manifest missing architecture.64bit object")
            else:
                expected_url = release_download_url(scoop_version, portable_filename(scoop_version))
                url = str(arch64.get("url", ""))
                if not url.startswith("https://") or url != expected_url:
                    errors.append(f"Scoop url mismatch: got {url!r}, expected {expected_url!r}")
                if arch64.get("extract_dir") != f"DotIsle-{scoop_version}":
                    errors.append(
                        f"Scoop extract_dir mismatch: got {arch64.get('extract_dir')!r}"
                    )
                try:
                    validate_sha256(
                        str(arch64.get("hash", "")),
                        allow_placeholder=allow_placeholder,
                        uppercase=False,
                    )
                except ValueError as exc:
                    errors.append(f"Scoop hash invalid: {exc}")

            autoupdate = scoop.get("autoupdate")
            if not isinstance(autoupdate, dict):
                errors.append("Scoop manifest autoupdate must be an object")
            else:
                auto_arch64 = (autoupdate.get("architecture") or {}).get("64bit")
                if not isinstance(auto_arch64, dict):
                    errors.append("Scoop autoupdate missing architecture.64bit object")
                else:
                    expected_auto_url = (
                        f"{REPO_URL}/releases/download/v$version/DotIsle-$version-Portable.7z"
                    )
                    if auto_arch64.get("url") != expected_auto_url:
                        errors.append(
                            f"Scoop autoupdate.architecture.64bit.url mismatch: "
                            f"got {auto_arch64.get('url')!r}, expected {expected_auto_url!r}"
                        )
                    if auto_arch64.get("extract_dir") != "DotIsle-$version":
                        errors.append(
                            f"Scoop autoupdate.architecture.64bit.extract_dir mismatch: "
                            f"got {auto_arch64.get('extract_dir')!r}, expected 'DotIsle-$version'"
                        )
                auto_hash = autoupdate.get("hash")
                expected_hash_url = (
                    f"{REPO_URL}/releases/download/v$version/DotIsle-$version-SHA256.txt"
                )
                if not isinstance(auto_hash, dict) or auto_hash.get("url") != expected_hash_url:
                    got_hash_url = auto_hash.get("url") if isinstance(auto_hash, dict) else auto_hash
                    errors.append(
                        f"Scoop autoupdate.hash.url mismatch: "
                        f"got {got_hash_url!r}, expected {expected_hash_url!r}"
                    )
        elif scoop is not None:
            errors.append("Scoop manifest root must be a JSON object")

    target_version = expected_version or scoop_version
    if not target_version:
        errors.append("Unable to determine expected version for WinGet manifest validation")
        return errors

    if scoop_version and scoop_version != target_version:
        errors.append(
            f"Scoop version ({scoop_version}) does not match expected version ({target_version})"
        )

    winget_parent = packaging_root / "winget" / "manifests" / "h" / "Heiamer" / "DotIsle"
    if winget_parent.is_dir():
        stale_dirs = sorted(
            p.name for p in winget_parent.iterdir() if p.is_dir() and p.name != target_version
        )
        if stale_dirs:
            errors.append(
                f"Stale WinGet version directories found under {winget_parent}: "
                f"{', '.join(stale_dirs)}"
            )

    winget_dir = winget_parent / target_version
    required_files = {
        f"{PACKAGE_IDENTIFIER}.yaml": "version",
        f"{PACKAGE_IDENTIFIER}.installer.yaml": "installer",
        f"{PACKAGE_IDENTIFIER}.locale.en-US.yaml": "defaultLocale",
        f"{PACKAGE_IDENTIFIER}.locale.zh-CN.yaml": "locale",
    }
    for fname, expected_type in required_files.items():
        fpath = winget_dir / fname
        if not fpath.is_file():
            errors.append(f"Missing WinGet manifest file: {fpath}")
            continue
        try:
            doc = yaml.safe_load(fpath.read_text(encoding="utf-8"))
        except Exception as exc:
            errors.append(f"Invalid YAML in {fpath}: {exc}")
            continue
        if not isinstance(doc, dict):
            errors.append(f"WinGet manifest root must be a mapping: {fpath}")
            continue
        if doc.get("PackageIdentifier") != PACKAGE_IDENTIFIER:
            errors.append(f"{fname}: PackageIdentifier must be {PACKAGE_IDENTIFIER}")
        if str(doc.get("PackageVersion", "")) != target_version:
            errors.append(
                f"{fname}: PackageVersion ({doc.get('PackageVersion')!r}) != {target_version!r}"
            )
        if doc.get("ManifestType") != expected_type:
            errors.append(f"{fname}: ManifestType must be {expected_type}")
        if str(doc.get("ManifestVersion", "")) != WINGET_MANIFEST_VERSION:
            errors.append(f"{fname}: ManifestVersion must be {WINGET_MANIFEST_VERSION}")

        if expected_type == "version":
            if doc.get("DefaultLocale") != "en-US":
                errors.append(f"{fname}: DefaultLocale must be en-US")
        elif expected_type == "installer":
            if doc.get("InstallerType") != "inno":
                errors.append(f"{fname}: InstallerType must be inno")
            if doc.get("Scope") != "user":
                errors.append(f"{fname}: Scope must be user")
            installers = doc.get("Installers")
            if not isinstance(installers, list) or not installers:
                errors.append(f"{fname}: Installers must be a non-empty list")
            else:
                expected_setup_url = release_download_url(
                    target_version, installer_filename(target_version)
                )
                for idx, entry in enumerate(installers):
                    if not isinstance(entry, dict):
                        errors.append(f"{fname}: Installers[{idx}] must be a mapping")
                        continue
                    if entry.get("Architecture") != "x64":
                        errors.append(f"{fname}: Installers[{idx}].Architecture must be x64")
                    url = str(entry.get("InstallerUrl", ""))
                    if not url.startswith("https://") or url != expected_setup_url:
                        errors.append(
                            f"{fname}: Installers[{idx}].InstallerUrl mismatch: {url!r}"
                        )
                    try:
                        validate_sha256(
                            str(entry.get("InstallerSha256", "")),
                            allow_placeholder=allow_placeholder,
                            uppercase=True,
                        )
                    except ValueError as exc:
                        errors.append(f"{fname}: Installers[{idx}].InstallerSha256 invalid: {exc}")
        elif expected_type in ("defaultLocale", "locale"):
            for req in ("PackageLocale", "Publisher", "PackageName", "License", "ShortDescription"):
                if not doc.get(req):
                    errors.append(f"{fname}: missing required field {req}")
            expected_locale = "en-US" if expected_type == "defaultLocale" else "zh-CN"
            if doc.get("PackageLocale") != expected_locale:
                errors.append(
                    f"{fname}: PackageLocale ({doc.get('PackageLocale')!r}) != {expected_locale!r}"
                )
            expected_notes_url = f"{REPO_URL}/releases/tag/v{target_version}"
            if doc.get("ReleaseNotesUrl") != expected_notes_url:
                errors.append(
                    f"{fname}: ReleaseNotesUrl ({doc.get('ReleaseNotesUrl')!r}) != {expected_notes_url!r}"
                )

    return errors


def main(argv: list[str] | None = None) -> int:
    parser = argparse.ArgumentParser(
        description="Generate and validate DotIsle WinGet & Scoop package manifests."
    )
    parser.add_argument(
        "--repo-root",
        type=Path,
        default=Path(__file__).resolve().parent.parent,
        help="Repository root directory",
    )
    parser.add_argument(
        "--output-root",
        type=Path,
        default=None,
        help="Packaging output directory (default: <repo-root>/packaging)",
    )
    parser.add_argument("--version", type=str, default=None, help="Override semantic version")
    parser.add_argument("--installer-sha256", type=str, default=None, help="Setup.exe SHA-256")
    parser.add_argument("--portable-sha256", type=str, default=None, help="Portable.7z SHA-256")
    parser.add_argument(
        "--checksums-file",
        type=Path,
        default=None,
        help="Path to DotIsle-<version>-SHA256.txt to populate hashes automatically",
    )
    parser.add_argument(
        "--allow-placeholder",
        action="store_true",
        help="Allow placeholder SHA-256 tokens for pre-release templates",
    )
    parser.add_argument(
        "--check",
        action="store_true",
        help="Validate existing manifests instead of generating",
    )
    parser.add_argument(
        "--strict-sha256",
        action="store_true",
        help="Reject placeholder SHA-256 tokens during --check validation",
    )
    args = parser.parse_args(argv)

    repo_root = args.repo_root.resolve()
    packaging_root = (args.output_root or (repo_root / "packaging")).resolve()

    if args.check:
        errors = validate_manifests(
            packaging_root,
            expected_version=args.version,
            repo_root=repo_root,
            allow_placeholder=bool(args.allow_placeholder and not args.strict_sha256),
        )
        if errors:
            for err in errors:
                print(f"[FAIL] {err}", file=sys.stderr)
            return 1
        print("Package manifests validation passed.")
        return 0

    version = validate_version(args.version or canonical_repo_version(repo_root))
    inst_sha = args.installer_sha256
    port_sha = args.portable_sha256
    if args.checksums_file is not None:
        checksums = parse_checksums_file(args.checksums_file)
        inst_sha = inst_sha or checksums.get(installer_filename(version))
        port_sha = port_sha or checksums.get(portable_filename(version))

    if args.allow_placeholder:
        inst_sha = inst_sha or PLACEHOLDER_SHA256
        port_sha = port_sha or PLACEHOLDER_SHA256
    elif not inst_sha or not port_sha:
        print(
            "[ERROR] Release mode requires --installer-sha256 and --portable-sha256 "
            "(or --checksums-file), unless --allow-placeholder is specified.",
            file=sys.stderr,
        )
        return 2

    written = write_manifests(
        packaging_root,
        version,
        inst_sha,
        port_sha,
        allow_placeholder=args.allow_placeholder,
    )
    for path in written:
        print(f"Wrote {path}")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
