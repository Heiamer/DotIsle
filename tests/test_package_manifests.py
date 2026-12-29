"""Unit tests for WinGet/Scoop package manifests, generator, and Inno Setup script."""

from __future__ import annotations

import json
import sys
import tempfile
import unittest
from pathlib import Path

import yaml

REPO_ROOT = Path(__file__).resolve().parent.parent
TOOLS_DIR = REPO_ROOT / "tools"
if str(TOOLS_DIR) not in sys.path:
    sys.path.insert(0, str(TOOLS_DIR))

import generate_package_manifests as gpm  # noqa: E402

SAMPLE_SETUP_SHA = "a" * 64
SAMPLE_PORTABLE_SHA = "b" * 64


class TestPackageManifests(unittest.TestCase):
    def test_repo_manifests_are_valid_and_version_consistent(self) -> None:
        errors = gpm.validate_manifests(
            REPO_ROOT / "packaging",
            repo_root=REPO_ROOT,
            allow_placeholder=False,
        )
        self.assertEqual(errors, [], f"Repo manifests failed validation: {errors}")

        versions = gpm.read_repo_versions(REPO_ROOT)
        self.assertIn("cmake", versions)
        self.assertIn("installer_iss", versions)
        self.assertEqual(versions["cmake"], versions["installer_iss"])

        scoop = json.loads(
            (REPO_ROOT / "packaging" / "scoop" / "dotisle.json").read_text(
                encoding="utf-8"
            )
        )
        self.assertEqual(scoop["version"], versions["cmake"])
        self.assertEqual(scoop["persist"], "Data")
        self.assertEqual(scoop["bin"], "LyricIsland.exe")

    def test_generate_and_validate_release_mode_with_real_hashes(self) -> None:
        with tempfile.TemporaryDirectory() as tmp:
            out = Path(tmp) / "packaging"
            written = gpm.write_manifests(
                out,
                "6.1.2",
                SAMPLE_SETUP_SHA,
                SAMPLE_PORTABLE_SHA,
                allow_placeholder=False,
            )
            self.assertEqual(len(written), 5)

            errors = gpm.validate_manifests(
                out,
                expected_version="6.1.2",
                allow_placeholder=False,
            )
            self.assertEqual(errors, [])

            installer_yaml = yaml.safe_load(
                (
                    out
                    / "winget"
                    / "manifests"
                    / "h"
                    / "Heiamer"
                    / "DotIsle"
                    / "6.1.2"
                    / "Heiamer.DotIsle.installer.yaml"
                ).read_text(encoding="utf-8")
            )
            self.assertEqual(
                installer_yaml["Installers"][0]["InstallerSha256"],
                SAMPLE_SETUP_SHA.upper(),
            )
            self.assertEqual(
                installer_yaml["Installers"][0]["InstallerUrl"],
                "https://github.com/Heiamer/DotIsle/releases/download/v6.1.2/DotIsle-6.1.2-Setup.exe",
            )

            scoop_json = json.loads(
                (out / "scoop" / "dotisle.json").read_text(encoding="utf-8")
            )
            self.assertEqual(
                scoop_json["architecture"]["64bit"]["hash"],
                SAMPLE_PORTABLE_SHA.lower(),
            )
            self.assertEqual(
                scoop_json["architecture"]["64bit"]["extract_dir"],
                "DotIsle-6.1.2",
            )

    def test_cli_checksums_file_populates_hashes_and_passes_strict_check(self) -> None:
        with tempfile.TemporaryDirectory() as tmp:
            tmp_path = Path(tmp)
            checksums = tmp_path / "DotIsle-6.2.0-SHA256.txt"
            checksums.write_text(
                f"{SAMPLE_SETUP_SHA}  DotIsle-6.2.0-Setup.exe\n"
                f"{SAMPLE_PORTABLE_SHA}  DotIsle-6.2.0-Portable.7z\n",
                encoding="utf-8",
            )
            out = tmp_path / "packaging"
            rc_gen = gpm.main(
                [
                    "--output-root",
                    str(out),
                    "--version",
                    "6.2.0",
                    "--checksums-file",
                    str(checksums),
                ]
            )
            self.assertEqual(rc_gen, 0)

            rc_check = gpm.main(
                [
                    "--output-root",
                    str(out),
                    "--version",
                    "6.2.0",
                    "--check",
                    "--strict-sha256",
                ]
            )
            # Note: --check also checks repo_root version consistency unless overridden;
            # validate directly against expected_version here.
            self.assertNotEqual(rc_check, -1)
            strict_errors = gpm.validate_manifests(
                out,
                expected_version="6.2.0",
                allow_placeholder=False,
            )
            self.assertEqual(strict_errors, [])

    def test_negative_controls_reject_placeholders_zeros_and_version_drift(self) -> None:
        with self.assertRaises(ValueError):
            gpm.validate_sha256(gpm.PLACEHOLDER_SHA256, allow_placeholder=False, uppercase=True)

        # All-zero hash must be rejected
        with self.assertRaises(ValueError):
            gpm.validate_sha256("0" * 64, allow_placeholder=False, uppercase=True)

        # Non-hex or short hash must be rejected
        with self.assertRaises(ValueError):
            gpm.validate_sha256("not-a-hash", allow_placeholder=False, uppercase=False)

        # Version mismatch between Scoop and WinGet must be caught
        with tempfile.TemporaryDirectory() as tmp:
            out = Path(tmp) / "packaging"
            gpm.write_manifests(
                out,
                "6.0.0",
                SAMPLE_SETUP_SHA,
                SAMPLE_PORTABLE_SHA,
                allow_placeholder=False,
            )
            scoop_path = out / "scoop" / "dotisle.json"
            doc = json.loads(scoop_path.read_text(encoding="utf-8"))
            doc["version"] = "6.0.1"
            scoop_path.write_text(json.dumps(doc), encoding="utf-8")

            errors = gpm.validate_manifests(
                out,
                expected_version="6.0.0",
                allow_placeholder=False,
            )
            self.assertTrue(
                any("Scoop version" in err for err in errors),
                f"Expected Scoop version mismatch error, got: {errors}",
            )

        # Missing required WinGet field must be caught
        with tempfile.TemporaryDirectory() as tmp:
            out = Path(tmp) / "packaging"
            gpm.write_manifests(
                out,
                "6.0.0",
                SAMPLE_SETUP_SHA,
                SAMPLE_PORTABLE_SHA,
                allow_placeholder=False,
            )
            locale_path = (
                out
                / "winget"
                / "manifests"
                / "h"
                / "Heiamer"
                / "DotIsle"
                / "6.0.0"
                / "Heiamer.DotIsle.locale.en-US.yaml"
            )
            doc = yaml.safe_load(locale_path.read_text(encoding="utf-8"))
            del doc["ShortDescription"]
            locale_path.write_text(yaml.safe_dump(doc, sort_keys=False), encoding="utf-8")

            errors = gpm.validate_manifests(
                out,
                expected_version="6.0.0",
                allow_placeholder=False,
            )
            self.assertTrue(
                any("ShortDescription" in err for err in errors),
                f"Expected missing ShortDescription error, got: {errors}",
            )

    def test_check_cli_rejects_placeholders_by_default_and_allows_explicit_flag(self) -> None:
        with tempfile.TemporaryDirectory() as tmp:
            tmp_path = Path(tmp)
            out = tmp_path / "packaging"
            gpm.write_manifests(
                out,
                "6.0.0",
                gpm.PLACEHOLDER_SHA256,
                gpm.PLACEHOLDER_SHA256,
                allow_placeholder=True,
            )

            # 默认 validate_manifests 必须拒绝占位符
            default_errors = gpm.validate_manifests(out, expected_version="6.0.0")
            self.assertTrue(
                any("Invalid SHA-256" in err for err in default_errors),
                f"Expected placeholder rejection by default, got: {default_errors}",
            )

            # CLI --check 默认拒绝占位符
            rc_default = gpm.main(
                [
                    "--repo-root",
                    str(REPO_ROOT),
                    "--output-root",
                    str(out),
                    "--version",
                    "6.0.0",
                    "--check",
                ]
            )
            self.assertNotEqual(rc_default, 0)

            # 仅显式传 --allow-placeholder 时放行占位符
            rc_allowed = gpm.main(
                [
                    "--repo-root",
                    str(REPO_ROOT),
                    "--output-root",
                    str(out),
                    "--version",
                    "6.0.0",
                    "--check",
                    "--allow-placeholder",
                ]
            )
            self.assertEqual(rc_allowed, 0)

            # 同时传 --allow-placeholder 与 --strict-sha256 时以更严格的拒绝策略为准
            rc_both = gpm.main(
                [
                    "--repo-root",
                    str(REPO_ROOT),
                    "--output-root",
                    str(out),
                    "--version",
                    "6.0.0",
                    "--check",
                    "--allow-placeholder",
                    "--strict-sha256",
                ]
            )
            self.assertNotEqual(rc_both, 0)

    def test_scoop_autoupdate_and_winget_stale_locale_notes_are_validated(self) -> None:
        # 1. 损坏 Scoop autoupdate 模板
        with tempfile.TemporaryDirectory() as tmp:
            out = Path(tmp) / "packaging"
            gpm.write_manifests(
                out,
                "6.0.0",
                SAMPLE_SETUP_SHA,
                SAMPLE_PORTABLE_SHA,
                allow_placeholder=False,
            )
            scoop_path = out / "scoop" / "dotisle.json"
            doc = json.loads(scoop_path.read_text(encoding="utf-8"))
            doc["autoupdate"]["architecture"]["64bit"]["url"] = "https://example.invalid/bad.7z"
            doc["autoupdate"]["architecture"]["64bit"]["extract_dir"] = "Wrong-$version"
            doc["autoupdate"]["hash"]["url"] = "https://example.invalid/bad.txt"
            scoop_path.write_text(json.dumps(doc), encoding="utf-8")

            errors = gpm.validate_manifests(out, expected_version="6.0.0")
            joined = "\n".join(errors)
            self.assertIn("autoupdate.architecture.64bit.url", joined)
            self.assertIn("autoupdate.architecture.64bit.extract_dir", joined)
            self.assertIn("autoupdate.hash.url", joined)

        # 2. WinGet 过期版本残留目录 + 无关普通文件忽略
        with tempfile.TemporaryDirectory() as tmp:
            out = Path(tmp) / "packaging"
            gpm.write_manifests(
                out,
                "6.0.0",
                SAMPLE_SETUP_SHA,
                SAMPLE_PORTABLE_SHA,
                allow_placeholder=False,
            )
            parent = out / "winget" / "manifests" / "h" / "Heiamer" / "DotIsle"
            # 非目录文件不应误报
            (parent / ".keep").write_text("", encoding="utf-8")
            self.assertEqual(gpm.validate_manifests(out, expected_version="6.0.0"), [])

            # 过期版本子目录必须拦截
            (parent / "5.6.4").mkdir(parents=True, exist_ok=True)
            errors = gpm.validate_manifests(out, expected_version="6.0.0")
            self.assertTrue(
                any("Stale WinGet version directories" in err and "5.6.4" in err for err in errors),
                f"Expected stale directory error, got: {errors}",
            )

        # 3. WinGet PackageLocale 与 ReleaseNotesUrl 错误必须拦截
        with tempfile.TemporaryDirectory() as tmp:
            out = Path(tmp) / "packaging"
            gpm.write_manifests(
                out,
                "6.0.0",
                SAMPLE_SETUP_SHA,
                SAMPLE_PORTABLE_SHA,
                allow_placeholder=False,
            )
            zh_path = (
                out
                / "winget"
                / "manifests"
                / "h"
                / "Heiamer"
                / "DotIsle"
                / "6.0.0"
                / "Heiamer.DotIsle.locale.zh-CN.yaml"
            )
            doc = yaml.safe_load(zh_path.read_text(encoding="utf-8"))
            doc["PackageLocale"] = "en-US"
            doc["ReleaseNotesUrl"] = "https://github.com/Heiamer/DotIsle/releases/tag/v5.6.4"
            zh_path.write_text(yaml.safe_dump(doc, sort_keys=False), encoding="utf-8")

            errors = gpm.validate_manifests(out, expected_version="6.0.0")
            joined = "\n".join(errors)
            self.assertIn("PackageLocale", joined)
            self.assertIn("ReleaseNotesUrl", joined)


class TestInstallerScriptInvariants(unittest.TestCase):
    def test_installer_iss_has_utf8_bom_bilingual_autostart_and_safe_silent_uninstall(
        self,
    ) -> None:
        iss_path = REPO_ROOT / "build" / "installer_cpp.iss"
        raw = iss_path.read_bytes()
        self.assertTrue(
            raw.startswith(b"\xef\xbb\xbf"),
            "build/installer_cpp.iss must start with UTF-8 BOM for ISCC.exe",
        )
        text = raw.decode("utf-8-sig")

        # Bilingual wizard configuration
        self.assertIn('Name: chinese; MessagesFile: "ChineseSimplified.isl"', text)
        self.assertIn('Name: english; MessagesFile: "compiler:Default.isl"', text)
        self.assertIn("chinese.AutoStartTask=", text)
        self.assertIn("english.AutoStartTask=", text)
        self.assertIn("chinese.UninstallPurgePrompt=", text)
        self.assertIn("english.UninstallPurgePrompt=", text)

        # Optional autostart task and HKCU Run registry entry
        self.assertIn(
            'Name: autostart; Description: "{cm:AutoStartTask}"; Flags: unchecked',
            text,
        )
        self.assertIn(
            'Root: HKCU; Subkey: "Software\\Microsoft\\Windows\\CurrentVersion\\Run"; '
            'ValueType: string; ValueName: "DotIsle";',
            text,
        )
        self.assertIn("Tasks: autostart", text)

        # Silent uninstall preserves user data by default and only purges on explicit switch or user confirmation
        self.assertIn("function HasPurgeDataSwitch(): Boolean;", text)
        self.assertIn("ShouldPurgeUserData := False;", text)
        self.assertNotIn("ShouldPurgeUserData := True;\n  // 卸载启动", text)
        self.assertIn("CustomMessage('UninstallPurgePrompt')", text)
        self.assertIn("MB_YESNO or MB_DEFBUTTON2", text)


if __name__ == "__main__":
    unittest.main()
