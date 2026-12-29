#!/usr/bin/env python3
"""tools/local_check.py 与根目录格式化/静态分析配置单元测试。"""

from __future__ import annotations

import json
import sys
import tempfile
import unittest
from pathlib import Path
from unittest.mock import patch

REPO_ROOT = Path(__file__).resolve().parent.parent
TOOLS_DIR = REPO_ROOT / "tools"
if str(TOOLS_DIR) not in sys.path:
    sys.path.insert(0, str(TOOLS_DIR))

import local_check
import pr_gate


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

    def test_missing_pyyaml_fails_closed_for_yaml_files(self) -> None:
        with tempfile.TemporaryDirectory(prefix="local-check-noyaml-") as tmp:
            root = Path(tmp)
            (root / "sample.yml").write_text("name: test\n", encoding="utf-8")
            with patch.dict(sys.modules, {"yaml": None}):
                res = local_check.check_file_hygiene(root, ["sample.yml"])
            self.assertFalse(res.passed)
            self.assertTrue(any("PyYAML" in d for d in res.details), msg=str(res.details))

    def test_missing_ruff_fails_closed_for_python_files(self) -> None:
        with tempfile.TemporaryDirectory(prefix="local-check-noruff-") as tmp:
            root = Path(tmp)
            (root / "sample.py").write_text("x = 1\n", encoding="utf-8")
            with patch.object(local_check.shutil, "which", return_value=None):
                res_lint = local_check.check_python_lint(root, ["sample.py"], check_format=False)
                res_fmt = local_check.check_python_lint(root, ["sample.py"], check_format=True)
            self.assertFalse(res_lint.passed)
            self.assertTrue(any("ruff" in d for d in res_lint.details), msg=str(res_lint.details))
            self.assertFalse(res_fmt.passed)
            self.assertTrue(any("ruff" in d for d in res_fmt.details), msg=str(res_fmt.details))

    def test_missing_gofmt_and_clang_format_fail_closed_only_when_target_files_exist(self) -> None:
        with tempfile.TemporaryDirectory(prefix="local-check-notools-") as tmp:
            root = Path(tmp)
            go_file = root / "Go" / "settings-center" / "main.go"
            cpp_file = root / "Cpp" / "island-core" / "main.cpp"
            go_file.parent.mkdir(parents=True)
            cpp_file.parent.mkdir(parents=True)
            go_file.write_text("package main\n", encoding="utf-8")
            cpp_file.write_text("int main() { return 0; }\n", encoding="utf-8")
            with patch.object(local_check.shutil, "which", return_value=None):
                go_empty = local_check.check_go_format(root, ["README.md"])
                go_has = local_check.check_go_format(root, ["Go/settings-center/main.go"])
                cpp_empty = local_check.check_cpp_format(root, ["README.md"])
                cpp_has = local_check.check_cpp_format(root, ["Cpp/island-core/main.cpp"])
            self.assertTrue(go_empty.passed)
            self.assertFalse(go_has.passed)
            self.assertTrue(any("gofmt" in d for d in go_has.details))
            self.assertTrue(cpp_empty.passed)
            self.assertFalse(cpp_has.passed)
            self.assertTrue(any("clang-format" in d for d in cpp_has.details))

    def test_missing_pyyaml_fails_closed_on_yaml_hygiene_and_contracts(self) -> None:
        real_import = __import__

        def block_yaml(name: str, *args, **kwargs):
            if name in {"yaml", "check_release_workflows", "generate_package_manifests"}:
                raise ImportError("simulated missing PyYAML")
            return real_import(name, *args, **kwargs)

        with tempfile.TemporaryDirectory(prefix="local-check-noyaml-") as tmp:
            root = Path(tmp)
            (root / "sample.yml").write_bytes(b"key: value\n")
            (root / "sample.json").write_bytes(b'{"ok": true}\n')

            with patch("builtins.__import__", side_effect=block_yaml):
                # 含 YAML 文件时必须 fail-closed
                yaml_res = local_check.check_file_hygiene(root, ["sample.yml"])
                self.assertFalse(yaml_res.passed)
                self.assertTrue(any("PyYAML" in d for d in yaml_res.details))

                # 不含 YAML 文件时不触发 PyYAML 依赖阻断
                json_res = local_check.check_file_hygiene(root, ["sample.json"])
                self.assertTrue(json_res.passed, msg=str(json_res.details))

                # check_contracts_and_workflows 缺 PyYAML 时工作流与包清单两项必须 fail-closed
                with (
                    patch.dict(sys.modules, {"check_release_workflows": None, "generate_package_manifests": None}),
                ):
                    items = local_check.check_contracts_and_workflows(REPO_ROOT)
                wf_item = next(i for i in items if "工作流安全" in i.name)
                pkg_item = next(i for i in items if "包管理器清单" in i.name)
                self.assertFalse(wf_item.passed)
                self.assertTrue(any("PyYAML" in d for d in wf_item.details))
                self.assertFalse(pkg_item.passed)
                self.assertTrue(any("PyYAML" in d for d in pkg_item.details))

    def test_missing_ruff_fails_closed_and_incremental_zero_py_skips(self) -> None:
        with patch.object(local_check.shutil, "which", return_value=None):
            # 增量模式零 Python 变更不触发全仓 ruff 且不因缺 ruff 误报
            inc_res = local_check.check_python_lint(REPO_ROOT, ["README.md"], scope="changed")
            self.assertTrue(inc_res.passed, msg=str(inc_res.details))
            self.assertTrue(any("无变更的 Python 源码文件" in d for d in inc_res.details))

            # 存在 Python 文件但缺 ruff 必须 fail-closed
            py_res = local_check.check_python_lint(REPO_ROOT, ["tools/local_check.py"], scope="changed")
            self.assertFalse(py_res.passed)
            self.assertTrue(any("ruff" in d for d in py_res.details))

            # --scope all 即使 rel_paths 为空，缺 ruff 也必须 fail-closed
            all_res = local_check.check_python_lint(REPO_ROOT, [], scope="all")
            self.assertFalse(all_res.passed)
            self.assertTrue(any("ruff" in d for d in all_res.details))

        # 增量模式零 Python 变更不得调用 subprocess.run（避免退化为 ruff check .）
        with (
            patch.object(local_check.shutil, "which", return_value="/usr/bin/ruff"),
            patch.object(local_check.subprocess, "run") as mock_run,
        ):
            inc_ok = local_check.check_python_lint(REPO_ROOT, ["README.md"], scope="changed")
            self.assertTrue(inc_ok.passed)
            mock_run.assert_not_called()

    def test_explicit_missing_or_escaped_files_fail_nonzero(self) -> None:
        with self.assertRaises(ValueError) as ctx:
            local_check.discover_target_files(
                REPO_ROOT,
                explicit_files=["tools/local_check.py", "does/not/exist.py", "../outside.py", "tools"],
            )
        msg = str(ctx.exception)
        self.assertIn("does/not/exist.py", msg)
        self.assertIn("../outside.py", msg)
        self.assertIn("tools", msg)

        rc = local_check.main(["--repo-root", str(REPO_ROOT), "--files", "does/not/exist.py"])
        self.assertNotEqual(rc, 0)

    def test_scope_all_passes_on_clean_repo_and_governance_protects_local_check(self) -> None:
        self.assertIn("tools/local_check.py", pr_gate.PROTECTED_GOVERNANCE_EXACT_FILES)
        rc = local_check.main(["--repo-root", str(REPO_ROOT), "--scope", "all"])
        self.assertEqual(rc, 0)

    def test_local_check_workflows_gate_enforces_tag_sync_timeout_upper_bound(self) -> None:
        import shutil

        with tempfile.TemporaryDirectory(prefix="local-check-timeout-bound-") as tmp:
            fake = Path(tmp)
            shutil.copytree(REPO_ROOT / ".github", fake / ".github")
            shutil.copytree(REPO_ROOT / "tools" / "ci-templates", fake / "tools" / "ci-templates")
            (fake / "Cpp" / "island-core").mkdir(parents=True)
            shutil.copy2(
                REPO_ROOT / "Cpp" / "island-core" / "CMakeLists.txt",
                fake / "Cpp" / "island-core" / "CMakeLists.txt",
            )
            # 放宽到 901 必须被门禁拦截
            mir_wf = fake / ".github" / "workflows" / "publish-release-mirrors.yml"
            mir_wf.write_text(
                mir_wf.read_text(encoding="utf-8").replace(
                    'DOTISLE_TAG_SYNC_TIMEOUT: "900"',
                    'DOTISLE_TAG_SYNC_TIMEOUT: "901"',
                ),
                encoding="utf-8",
            )
            import check_release_workflows as gate

            passed, errs = gate.run_all_checks(fake)
            self.assertFalse(passed)
            self.assertTrue(
                any("DOTISLE_TAG_SYNC_TIMEOUT=901 must be within 1..900" in e for e in errs),
                msg="\n".join(errs),
            )


if __name__ == "__main__":
    unittest.main()
