"""Inno Setup 双语安装器静态检查与 WinGet / Scoop 分发清单生成校验测试。"""

from __future__ import annotations

import json
import re
import sys
import tempfile
import unittest
from pathlib import Path

REPO_ROOT = Path(__file__).resolve().parent.parent
ISS_PATH = REPO_ROOT / "build" / "installer_cpp.iss"
CMAKE_PATH = REPO_ROOT / "Cpp" / "island-core" / "CMakeLists.txt"
PACKAGING_DIR = REPO_ROOT / "build" / "packaging"

if str(PACKAGING_DIR) not in sys.path:
    sys.path.insert(0, str(PACKAGING_DIR))

import generate_manifests as gm  # noqa: E402

_CJK_RE = re.compile(r"[\u4e00-\u9fff]")


def _parse_iss_sections(text: str) -> dict[str, list[str]]:
    sections: dict[str, list[str]] = {"__header__": []}
    current = "__header__"
    for raw_line in text.splitlines():
        line = raw_line.strip()
        if line.startswith("[") and line.endswith("]") and len(line) > 2:
            current = line[1:-1]
            sections.setdefault(current, [])
            continue
        sections.setdefault(current, []).append(raw_line)
    return sections


class InnoSetupInstallerStaticTests(unittest.TestCase):
    def setUp(self) -> None:
        self.iss_bytes = ISS_PATH.read_bytes()
        self.iss_text = self.iss_bytes.decode("utf-8-sig")
        self.sections = _parse_iss_sections(self.iss_text)

    def test_installer_script_has_utf8_bom(self) -> None:
        self.assertTrue(
            self.iss_bytes.startswith(b"\xef\xbb\xbf"),
            "build/installer_cpp.iss 必须包含 UTF-8 BOM (EF BB BF) 以防英文 Windows Runner 上 ISCC 中文乱码",
        )

    def test_bilingual_languages_and_version_alignment(self) -> None:
        cmake_version = gm.read_version_from_cmake(CMAKE_PATH)
        self.assertIn(f'#define AppVersion "{cmake_version}"', self.iss_text)

        setup_block = "\n".join(self.sections["Setup"])
        self.assertIn("ShowLanguageDialog=auto", setup_block)
        self.assertIn("UninstallDisplayName={cm:AppDisplayName}", setup_block)

        lang_block = "\n".join(self.sections["Languages"])
        self.assertIn('Name: "chinese"; MessagesFile: "ChineseSimplified.isl"', lang_block)
        self.assertIn('Name: "english"; MessagesFile: "compiler:Default.isl"', lang_block)
        self.assertTrue((REPO_ROOT / "build" / "ChineseSimplified.isl").is_file())

    def test_custom_messages_complete_and_no_hardcoded_chinese_outside_custom_messages(self) -> None:
        self.assertIn("CustomMessages", self.sections)
        zh_keys: set[str] = set()
        en_keys: set[str] = set()
        for raw_line in self.sections["CustomMessages"]:
            line = raw_line.strip()
            if not line or line.startswith(";"):
                continue
            if line.startswith("chinese."):
                zh_keys.add(line.split("=", 1)[0].split(".", 1)[1].strip())
            elif line.startswith("english."):
                en_keys.add(line.split("=", 1)[0].split(".", 1)[1].strip())

        self.assertGreaterEqual(len(zh_keys), 6)
        self.assertEqual(zh_keys, en_keys, "CustomMessages 中英双语键必须严格对称")

        # 所有 {cm:Key} 与 CustomMessage('Key') 引用都必须在双语表中存在
        referenced = set(re.findall(r"\{cm:([A-Za-z0-9_]+)\}", self.iss_text))
        referenced |= set(re.findall(r"CustomMessage\('([A-Za-z0-9_]+)'\)", self.iss_text))
        self.assertTrue(referenced, "安装脚本必须实际使用 CustomMessages")
        self.assertEqual(referenced - zh_keys, set(), f"存在未定义的 CustomMessages 键: {referenced - zh_keys}")

        # 除 [CustomMessages] 和注释外，其他段不得出现硬编码中文文案
        for sec_name, lines in self.sections.items():
            if sec_name == "CustomMessages":
                continue
            for line in lines:
                stripped = line.strip()
                if stripped.startswith(";") or stripped.startswith("//"):
                    continue
                self.assertIsNone(
                    _CJK_RE.search(stripped),
                    f"[{sec_name}] 存在硬编码中文文案: {stripped}",
                )

    def test_uninstall_cleanup_autostart_and_data_directory_behavior(self) -> None:
        uninstall_delete = "\n".join(self.sections["UninstallDelete"])
        self.assertIn('{app}\\Installed.json', uninstall_delete)

        code_block = "\n".join(self.sections["Code"])
        self.assertIn("procedure CurUninstallStepChanged(CurUninstallStep: TUninstallStep);", code_block)
        self.assertIn(r"Software\Microsoft\Windows\CurrentVersion\Run", code_block)
        self.assertIn("RegDeleteValue(HKEY_CURRENT_USER, RunKey, 'DotIsle')", code_block)
        self.assertIn("ExpandConstant('{userappdata}\\DotIsle')", code_block)
        self.assertIn("UninstallSilent", code_block)
        self.assertIn("SuppressibleMsgBox(", code_block)
        self.assertIn("CustomMessage('UninstallRemoveDataPrompt')", code_block)
        self.assertIn("HasUninstallSwitch('/PURGEDATA')", code_block)
        self.assertIn("HasUninstallSwitch('/KEEPDATA')", code_block)
        self.assertIn("DelTree(DataDir, True, True, True)", code_block)


class WinGetAndScoopManifestTests(unittest.TestCase):
    _VALID_INSTALLER_SHA = "a1b2c3d4" * 8
    _VALID_PORTABLE_SHA = "1234567890abcdef" * 4

    def test_read_version_from_cmake_matches_semver(self) -> None:
        version = gm.read_version_from_cmake(CMAKE_PATH)
        self.assertRegex(version, r"^\d+\.\d+\.\d+$")

    def test_parse_sha256_manifest_handles_bom_and_star_prefix(self) -> None:
        sample = (
            "\ufeff"
            f"{self._VALID_INSTALLER_SHA.upper()}  DotIsle-5.6.4-Setup.exe\r\n"
            f"{self._VALID_PORTABLE_SHA} *LyricIsland-5.6.4-Portable.zip\n"
            "not-a-valid-line\n"
        )
        parsed = gm.parse_sha256_manifest(sample)
        self.assertEqual(parsed["DotIsle-5.6.4-Setup.exe"], self._VALID_INSTALLER_SHA.lower())
        self.assertEqual(parsed["LyricIsland-5.6.4-Portable.zip"], self._VALID_PORTABLE_SHA.lower())

    def test_generate_and_validate_winget_and_scoop_manifests_end_to_end(self) -> None:
        version = gm.read_version_from_cmake(CMAKE_PATH)
        installer_url, portable_url, notes_url = gm.build_default_urls(version)
        inputs = gm.ManifestInputs(
            version=version,
            installer_url=installer_url,
            installer_sha256=self._VALID_INSTALLER_SHA,
            portable_url=portable_url,
            portable_sha256=self._VALID_PORTABLE_SHA.upper(),
            release_date="2026-12-26",
            release_notes_url=notes_url,
        )

        with tempfile.TemporaryDirectory(prefix="dotisle_pkg_") as tmp:
            out_dir = Path(tmp)
            outputs = gm.generate_manifests(inputs, out_dir)
            self.assertEqual(
                set(outputs.keys()),
                {"winget_version", "winget_installer", "winget_locale_en", "winget_locale_zh", "scoop"},
            )
            gm.validate_generated_manifests(outputs, inputs)

            # 校验 WinGet 输出路径规范（manifests/h/Heiamer/DotIsle/<ver>/）
            expected_winget_dir = out_dir / "winget" / "manifests" / "h" / "Heiamer" / "DotIsle" / version
            self.assertEqual(outputs["winget_version"].parent, expected_winget_dir)
            self.assertIn(self._VALID_INSTALLER_SHA.upper(), outputs["winget_installer"].read_text(encoding="utf-8"))

            # 校验 Scoop JSON 字段与小写 SHA-256
            scoop_doc = json.loads(outputs["scoop"].read_text(encoding="utf-8"))
            self.assertEqual(scoop_doc["version"], version)
            self.assertEqual(scoop_doc["architecture"]["64bit"]["hash"], self._VALID_PORTABLE_SHA.lower())
            self.assertEqual(scoop_doc["architecture"]["64bit"]["extract_dir"], f"LyricIsland-{version}")
            self.assertEqual(scoop_doc["persist"], "Data")

    def test_cli_with_cmake_version_and_sha256_file(self) -> None:
        version = gm.read_version_from_cmake(CMAKE_PATH)
        with tempfile.TemporaryDirectory(prefix="dotisle_pkg_cli_") as tmp:
            tmp_path = Path(tmp)
            sha_file = tmp_path / f"DotIsle-{version}-SHA256.txt"
            sha_file.write_text(
                f"{self._VALID_INSTALLER_SHA}  DotIsle-{version}-Setup.exe\n"
                f"{self._VALID_PORTABLE_SHA}  LyricIsland-{version}-Portable.zip\n",
                encoding="utf-8",
            )
            out_dir = tmp_path / "out"
            rc = gm.main(
                [
                    "--version-from-cmake",
                    "--sha256-file",
                    str(sha_file),
                    "--release-date",
                    "2026-12-26",
                    "--output-dir",
                    str(out_dir),
                ]
            )
            self.assertEqual(rc, 0)
            self.assertTrue((out_dir / "scoop" / "bucket" / "dotisle.json").is_file())
            self.assertTrue(
                (out_dir / "winget" / "manifests" / "h" / "Heiamer" / "DotIsle" / version / "Heiamer.DotIsle.yaml").is_file()
            )

    def test_rejects_invalid_version_sha256_url_and_date(self) -> None:
        # 合法 SemVer 2.0.0 prerelease 应通过
        self.assertEqual(gm.validate_version("5.6.4-rc.1"), "5.6.4-rc.1")
        self.assertEqual(gm.validate_version("5.6.4-beta.0"), "5.6.4-beta.0")

        for bad_ver in (
            "v5.6.4",
            "../5.6.4",
            "5.6",
            "05.6.4",
            "5.6.4-rc.",
            "5.6.4-..",
            "5.6.4-.rc",
            "5.6.4-rc..1",
            "5.6.4-",
            "5.6.4-01",
            "5.6.4\n",
            "5.6.4\x7f",
        ):
            with self.subTest(bad_ver=bad_ver), self.assertRaises(ValueError):
                gm.validate_version(bad_ver)

        with self.assertRaises(ValueError):
            gm.validate_sha256("deadbeef")
        with self.assertRaises(ValueError):
            gm.validate_sha256("g" * 64)

        for bad_url in (
            "http://github.com/Heiamer/DotIsle/releases/download/v5.6.4/a.exe",
            "https://user:pass@github.com/Heiamer/DotIsle/a.exe",
            'https://github.com/Heiamer/DotIsle/a"b.exe',
            "https://github.com/Heiamer/DotIsle/a'b.exe",
            "https://github.com/Heiamer/DotIsle/a\\b.exe",
            "https://github.com/Heiamer/DotIsle/a\x7fb.exe",
            "https://github.com/Heiamer/DotIsle/a\nb.exe",
            "https://github.com/Heiamer/DotIsle/a\rb.exe",
            "https://github.com/Heiamer/DotIsle/a b.exe",
            "https://github.com/Heiamer/DotIsle/a#frag.exe",
            "https://github.com/Heiamer/DotIsle/a{b}.exe",
        ):
            with self.subTest(bad_url=bad_url), self.assertRaises(ValueError):
                gm.validate_https_url(bad_url)

        with self.assertRaises(ValueError):
            gm.validate_release_date("2026-13-45")

    def test_json_and_yaml_renderers_prevent_injection(self) -> None:
        # Scoop JSON 渲染使用 json.dumps 序列化，即使注入引号/反斜杠也不会破坏 JSON 结构
        scoop_tmpl = PACKAGING_DIR / "templates" / "scoop" / "dotisle.json.tmpl"
        injected_mapping = {
            "VERSION": '5.6.4","evil":"injected',
            "PORTABLE_URL": r'https://example.com/a\"b',
            "PORTABLE_SHA256_LOWER": self._VALID_PORTABLE_SHA,
        }
        rendered_json = gm._render_json_template(scoop_tmpl, injected_mapping)
        parsed = json.loads(rendered_json)
        self.assertNotIn("evil", parsed)
        self.assertEqual(parsed["version"], injected_mapping["VERSION"])
        self.assertEqual(parsed["architecture"]["64bit"]["url"], injected_mapping["PORTABLE_URL"])

        # WinGet YAML 标量校验拒绝任何注释/引号/键值/控制字符注入
        for bad_scalar in (
            'val"quote',
            "val'quote",
            "val\\slash",
            "val\nInjected: true",
            "val #comment",
            "val: mapping",
            "- listitem",
            "val\x7fdel",
        ):
            with self.subTest(bad_scalar=bad_scalar), self.assertRaises(ValueError):
                gm._format_yaml_scalar(bad_scalar, key="TEST")


if __name__ == "__main__":
    unittest.main()
