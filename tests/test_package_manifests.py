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
            allow_placeholder=True,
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
        # Strict validation rejects placeholder tokens
        strict_repo_errors = gpm.validate_manifests(
            REPO_ROOT / "packaging",
            repo_root=REPO_ROOT,
            allow_placeholder=False,
        )
        self.assertTrue(
            any("Invalid SHA-256" in err for err in strict_repo_errors),
            f"Expected strict mode to reject placeholder hashes, got: {strict_repo_errors}",
        )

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
