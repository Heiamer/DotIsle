#!/usr/bin/env python3
"""tools/local_check.py 与根目录格式化/静态分析配置单元测试。"""

from __future__ import annotations

import json
import sys
import tempfile
import unittest
from pathlib import Path

REPO_ROOT = Path(__file__).resolve().parent.parent
TOOLS_DIR = REPO_ROOT / "tools"
if str(TOOLS_DIR) not in sys.path:
    sys.path.insert(0, str(TOOLS_DIR))

import local_check


class LocalCheckTests(unittest.TestCase):
    def test_root_formatting_and_static_analysis_configs_exist_and_are_valid(self) -> None:
        editorconfig = REPO_ROOT / ".editorconfig"
        clang_format = REPO_ROOT / ".clang-format"
        clang_tidy = REPO_ROOT / ".clang-tidy"
        for cfg in (editorconfig, clang_format, clang_tidy):
            self.assertTrue(cfg.is_file(), f"缺少根目录配置文件: {cfg.name}")

        ec_text = editorconfig.read_text(encoding="utf-8")
        self.assertIn("root = true", ec_text)
        self.assertIn("end_of_line = lf", ec_text)
        self.assertIn("end_of_line = crlf", ec_text)
        self.assertIn("insert_final_newline = true", ec_text)
        self.assertIn("trim_trailing_whitespace = true", ec_text)

        cf_text = clang_format.read_text(encoding="utf-8")
        self.assertIn("Standard: Latest", cf_text)
        self.assertIn("IndentWidth: 4", cf_text)

        ct_text = clang_tidy.read_text(encoding="utf-8")
        self.assertIn("bugprone-*", ct_text)
        self.assertIn("HeaderFilterRegex:", ct_text)

    def test_file_hygiene_detects_eof_trailing_ws_mixed_eol_conflicts_and_bad_json_toml(self) -> None:
        with tempfile.TemporaryDirectory(prefix="local-check-hygiene-") as tmp:
            root = Path(tmp)
            (root / "no_eof.py").write_bytes(b"x = 1")
            (root / "trailing_ws.py").write_bytes(b"x = 1   \n")
            (root / "mixed_eol.py").write_bytes(b"a = 1\r\nb = 2\n")
            (root / "crlf_py.py").write_bytes(b"a = 1\r\n")
            (root / "conflict.md").write_bytes(b"<<<<<<< HEAD\na\n=======\nb\n>>>>>>> main\n")
            (root / "bad.json").write_bytes(b'{"a": }\n')
            (root / "bad.toml").write_bytes(b"[broken\n")
            # Windows 脚本允许 CRLF
            (root / "ok.ps1").write_bytes(b"$x = 1\r\n")
            (root / "ok.json").write_bytes(b'{"ok": true}\n')
            (root / "ok.toml").write_bytes(b'key = "val"\n')

            bad = local_check.check_file_hygiene(
                root,
                [
                    "no_eof.py",
                    "trailing_ws.py",
                    "mixed_eol.py",
                    "crlf_py.py",
                    "conflict.md",
                    "bad.json",
                    "bad.toml",
                ],
            )
            self.assertFalse(bad.passed)
            joined = "\n".join(bad.details)
            self.assertIn("no_eof.py", joined)
            self.assertIn("trailing_ws.py", joined)
            self.assertIn("mixed_eol.py", joined)
            self.assertIn("crlf_py.py", joined)
            self.assertIn("conflict.md", joined)
            self.assertIn("bad.json", joined)
            self.assertIn("bad.toml", joined)

            good = local_check.check_file_hygiene(root, ["ok.ps1", "ok.json", "ok.toml"])
            self.assertTrue(good.passed, msg=str(good.details))

    def test_local_check_cli_runs_cleanly_on_explicit_repo_files(self) -> None:
        with tempfile.TemporaryDirectory(prefix="local-check-cli-") as tmp:
            out_json = Path(tmp) / "report.json"
            rc = local_check.main(
                [
                    "--repo-root",
                    str(REPO_ROOT),
                    "--files",
                    ".editorconfig",
                    ".clang-format",
                    ".clang-tidy",
                    ".pre-commit-config.yaml",
                    "tools/local_check.py",
                    "--json-out",
                    str(out_json),
                ]
            )
            self.assertEqual(rc, 0)
            saved = json.loads(out_json.read_text(encoding="utf-8"))
            self.assertTrue(saved["passed"], msg=str(saved))


if __name__ == "__main__":
    unittest.main()
