"""DotIsle P2 本地工程规范与多语言格式化配置文件一致性单元测试。"""

from __future__ import annotations

import importlib.util
import re
import shutil
import subprocess
import tomllib
import unittest
from pathlib import Path

REPO_ROOT = Path(__file__).resolve().parent.parent


class LocalStandardsConfigTests(unittest.TestCase):
    def test_required_standards_files_exist_utf8_and_lf(self) -> None:
        required_files = [
            "AGENTS.md",
            "docs/VERIFICATION-GATE.md",
            ".editorconfig",
            ".clang-format",
            "pyproject.toml",
            "ruff.toml",
            ".gitattributes",
            ".pre-commit-config.yaml",
        ]
        for rel in required_files:
            path = REPO_ROOT / rel
            with self.subTest(file=rel):
                self.assertTrue(path.is_file(), f"缺少规范文件: {rel}")
                raw = path.read_bytes()
                self.assertNotIn(b"\r\n", raw, f"规范文件必须使用 LF 换行符: {rel}")
                self.assertTrue(raw.endswith(b"\n"), f"规范文件必须以换行符结尾: {rel}")
                self.assertFalse(
                    raw.endswith(b"\n\n"), f"规范文件末尾不得存在多余空行: {rel}"
                )
                raw.decode("utf-8")

    def test_editorconfig_aligns_with_gitattributes(self) -> None:
        gitattributes = (REPO_ROOT / ".gitattributes").read_text(encoding="utf-8")
        self.assertIn(".editorconfig text eol=lf", gitattributes)
        self.assertIn(".clang-format text eol=lf", gitattributes)

        editorconfig = (REPO_ROOT / ".editorconfig").read_text(encoding="utf-8")
        self.assertIn("root = true", editorconfig)
        self.assertIn("charset = utf-8", editorconfig)
        self.assertIn("end_of_line = lf", editorconfig)
        self.assertIn("insert_final_newline = true", editorconfig)
        self.assertIn("end_of_line = crlf", editorconfig)
        self.assertIn("[*.{bat,cmd,ps1,psm1,psd1}]", editorconfig)
        self.assertIn("HarmonyOS-Sans-LICENSE.txt", editorconfig)

    def test_clang_format_valid_yaml_and_matches_cpp23_baseline(self) -> None:
        clang_format_text = (REPO_ROOT / ".clang-format").read_text(encoding="utf-8")
        parsed: dict[str, str] = {}
        for raw_line in clang_format_text.splitlines():
            line = raw_line.strip()
            if not line or line.startswith("#") or line in ("---", "..."):
                continue
            key, sep, value = line.partition(":")
            self.assertEqual(sep, ":", f".clang-format 配置行格式非法: {raw_line!r}")
            parsed[key.strip()] = value.strip()

        self.assertEqual(parsed.get("Language"), "Cpp")
        self.assertEqual(parsed.get("Standard"), "Latest")
        self.assertEqual(parsed.get("IndentWidth"), "4")
        self.assertEqual(parsed.get("UseTab"), "Never")
        self.assertEqual(parsed.get("PointerAlignment"), "Left")
        self.assertEqual(parsed.get("BreakBeforeBraces"), "Attach")
        self.assertEqual(parsed.get("SortIncludes"), "Never")

        if importlib.util.find_spec("yaml") is not None:
            import yaml

            yaml_doc = yaml.safe_load(clang_format_text)
            self.assertIsInstance(yaml_doc, dict)
            self.assertEqual(yaml_doc.get("IndentWidth"), 4)

        clang_format_bin = shutil.which("clang-format")
        if clang_format_bin:
            sample_files = [
                "Cpp/island-core/src/telemetry_policy.cpp",
                "Cpp/island-core/src/ai_quota_parse.h",
                "Cpp/island-core/src/ai_session.cpp",
            ]
            for rel in sample_files:
                sample_path = REPO_ROOT / rel
                self.assertTrue(
                    sample_path.is_file(), f"缺少代表性 C++23 样本文件: {rel}"
                )
                with self.subTest(clang_format_sample=rel):
                    proc = subprocess.run(
                        [clang_format_bin, "--dry-run", rel],
                        cwd=REPO_ROOT,
                        capture_output=True,
                        text=True,
                        encoding="utf-8",
                        check=False,
                    )
                    self.assertEqual(
                        proc.returncode,
                        0,
                        f"clang-format --dry-run {rel} 失败 (rc={proc.returncode}): {proc.stderr}",
                    )
                    self.assertNotIn("Error reading", proc.stderr)
                    self.assertNotIn("unknown enumerated scalar", proc.stderr)

    def test_pyproject_toml_aligns_with_ruff_toml(self) -> None:
        ruff_cfg = tomllib.loads((REPO_ROOT / "ruff.toml").read_text(encoding="utf-8"))
        pyproject = tomllib.loads(
            (REPO_ROOT / "pyproject.toml").read_text(encoding="utf-8")
        )

        tool_ruff = pyproject.get("tool", {}).get("ruff", {})
        self.assertEqual(
            tool_ruff.get("target-version"), ruff_cfg.get("target-version")
        )
        self.assertEqual(
            tool_ruff.get("lint", {}).get("select"),
            ruff_cfg.get("lint", {}).get("select"),
        )
        self.assertEqual(
            tool_ruff.get("lint", {}).get("ignore"),
            ruff_cfg.get("lint", {}).get("ignore"),
        )
        fmt_cfg = tool_ruff.get("format", {})
        self.assertEqual(fmt_cfg.get("indent-style"), "space")
        self.assertEqual(fmt_cfg.get("line-ending"), "lf")

    def test_docs_referenced_scripts_and_configs_exist(self) -> None:
        script_ref_re = re.compile(
            r"\b((?:tools|tests|build|docs|sdk/python|Cpp/island-core|Go/settings-center)/[A-Za-z0-9_./-]+\.(?:py|mjs|cjs|cmd|json|md|hlsl|txt))\b"
        )
        for doc_rel in ("AGENTS.md", "docs/VERIFICATION-GATE.md"):
            content = (REPO_ROOT / doc_rel).read_text(encoding="utf-8")
            refs = sorted(set(script_ref_re.findall(content)))
            self.assertGreater(len(refs), 5, f"{doc_rel} 应包含仓库真实脚本路径引用")
            for ref in refs:
                if ref.startswith("validation/") or "build-" in ref:
                    continue
                with self.subTest(doc=doc_rel, ref=ref):
                    self.assertTrue(
                        (REPO_ROOT / ref).exists(),
                        f"{doc_rel} 引用了不存在的路径: {ref}",
                    )


if __name__ == "__main__":
    unittest.main()
