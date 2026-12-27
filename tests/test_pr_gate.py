#!/usr/bin/env python3
"""tools/pr_gate.py 单元测试（覆盖正向通过与各类对抗性负向拦截场景）。"""

from __future__ import annotations

import json
import sys
import tempfile
import time
import unittest
from pathlib import Path

REPO_ROOT = Path(__file__).resolve().parent.parent
TOOLS_DIR = REPO_ROOT / "tools"
if str(TOOLS_DIR) not in sys.path:
    sys.path.insert(0, str(TOOLS_DIR))

import pr_gate

VALID_PR_TITLE = "加固 PR 门禁校验、C++ 编译门禁与统一验证契约"

VALID_PR_BODY = """## 变更摘要

基于 DotIsle 最新基线加固 PR 门禁脚本、中文 PR 模板与统一验证契约，拦截红线绕过与静默越界修改。

## 变更文件与模块

- `tools/pr_gate.py`
- `tests/test_pr_gate.py`
- `.github/PULL_REQUEST_TEMPLATE.md`

## 测试报告

### 1. 测试环境与执行命令

- 运行环境：Linux / Python 3.12
- 执行命令：
```bash
python3 -m unittest discover -s tests -p "test_*.py" -v
```

### 2. 覆盖矩阵

| 测试维度 | 覆盖范围 | 执行状态 |
| --- | --- | --- |
| PR 门禁单测 | 正向通过 + 对抗性负向拦截 | PASS |

### 3. 逐项用例结果与通过/失败统计

- 统计汇总：总计 24 项，通过 24 项，失败 0 项。
- [PASS] 正向完整 PR 描述与 diff 一致性通过。

### 4. 边界与异常状态验证

- 覆盖空标题、缺失章节、局部提交漏传、根目录与 validation 未声明改动、否定词绕过与伪降级模式拦截。

### 5. CI 与实机验证状态

- GitHub Actions CI：https://github.com/Heiamer/DotIsle/actions/runs/12345678901 （本仓库严禁自动合并，等待人工审查）。

## 门禁自检清单

- [x] PR 标题与正文为中文且含真实测试报告。
- [x] 变更文件与 git diff 完全一致。
"""

CLEAN_DIFF = """diff --git a/tools/helper.py b/tools/helper.py
new file mode 100644
--- /dev/null
+++ b/tools/helper.py
@@ -0,0 +1,3 @@
+def add(a: int, b: int) -> int:
+    return a + b
"""


def _replace_claimed_files(new_block: str) -> str:
    return VALID_PR_BODY.replace(
        "- `tools/pr_gate.py`\n- `tests/test_pr_gate.py`\n- `.github/PULL_REQUEST_TEMPLATE.md`",
        new_block,
    )


class PrGateTests(unittest.TestCase):
    def test_valid_pr_passes_all_checks(self) -> None:
        report = pr_gate.evaluate_pr_gate(
            pr_title=VALID_PR_TITLE,
            pr_body=VALID_PR_BODY,
            changed_files=[
                "tools/pr_gate.py",
                "tests/test_pr_gate.py",
                ".github/PULL_REQUEST_TEMPLATE.md",
            ],
            diff_text=CLEAN_DIFF,
            repo_root=REPO_ROOT,
        )
        self.assertTrue(report.passed, msg=str(report.to_dict()))
        self.assertEqual(len(report.checks), 4)

    def test_rejects_english_only_title(self) -> None:
        report = pr_gate.evaluate_pr_gate(
            pr_title="Restore PR gate and process E2E scripts",
            pr_body=VALID_PR_BODY,
            changed_files=[
                "tools/pr_gate.py",
                "tests/test_pr_gate.py",
                ".github/PULL_REQUEST_TEMPLATE.md",
            ],
            diff_text="",
            repo_root=REPO_ROOT,
        )
        self.assertFalse(report.passed)
        title_check = report.checks[0]
        self.assertFalse(title_check.passed)
        self.assertTrue(any("中文" in d for d in title_check.details))

    def test_rejects_missing_test_report_sections_and_placeholders(self) -> None:
        bad_body = """## 变更摘要
简单修复。
## 变更文件与模块
- `tools/helper.py`
## 测试报告
TODO 待补充测试结果，总计 X 项，通过 X 项。
"""
        report = pr_gate.evaluate_pr_gate(
            pr_title=VALID_PR_TITLE,
            pr_body=bad_body,
            changed_files=["tools/helper.py"],
            diff_text=CLEAN_DIFF,
            repo_root=REPO_ROOT,
        )
        self.assertFalse(report.passed)
        check = report.checks[0]
        self.assertFalse(check.passed)
        joined = "\n".join(check.details)
        self.assertIn("占位符", joined)
        self.assertIn("代码块", joined)
        self.assertIn("actions/runs", joined)

    def test_rejects_missing_or_placeholder_ci_run_links(self) -> None:
        cases = [
            "GitHub Actions CI：待 PR 触发并核对真实运行链接（本仓库严禁自动合并，等待人工审查）。",
            "GitHub Actions CI 将在 PR 打开后运行，本仓库严禁自动合并，等待人工审查。",
            "GitHub Actions CI：https://github.com/Heiamer/DotIsle/actions/runs/<run_id>",
            "GitHub Actions CI：https://github.com/Heiamer/DotIsle/actions/runs/TBD",
            "GitHub Actions CI：https://github.com/Heiamer/DotIsle/actions/runs/12345",
            "GitHub Actions CI：https://example.com/actions/runs/12345678901",
        ]
        for ci_line in cases:
            with self.subTest(ci_line=ci_line):
                bad_body = VALID_PR_BODY.replace(
                    "GitHub Actions CI：https://github.com/Heiamer/DotIsle/actions/runs/12345678901 （本仓库严禁自动合并，等待人工审查）。",
                    ci_line,
                )
                report = pr_gate.evaluate_pr_gate(
                    pr_title=VALID_PR_TITLE,
                    pr_body=bad_body,
                    changed_files=[
                        "tools/pr_gate.py",
                        "tests/test_pr_gate.py",
                        ".github/PULL_REQUEST_TEMPLATE.md",
                    ],
                    diff_text=CLEAN_DIFF,
                    repo_root=REPO_ROOT,
                )
                self.assertFalse(report.passed, msg=f"应拦截无效/占位 CI 链接: {ci_line}")
                self.assertFalse(report.checks[0].passed)

    def test_rejects_partial_commit_claimed_file_missing_in_diff(self) -> None:
        report = pr_gate.evaluate_pr_gate(
            pr_title=VALID_PR_TITLE,
            pr_body=VALID_PR_BODY,
            changed_files=["tools/pr_gate.py"],
            diff_text="",
            repo_root=REPO_ROOT,
        )
        self.assertFalse(report.passed)
        diff_check = report.checks[1]
        self.assertFalse(diff_check.passed)
        self.assertTrue(any("局部提交" in d for d in diff_check.details))

    def test_rejects_unmentioned_modified_module_in_diff(self) -> None:
        report = pr_gate.evaluate_pr_gate(
            pr_title=VALID_PR_TITLE,
            pr_body=VALID_PR_BODY,
            changed_files=[
                "tools/pr_gate.py",
                "tests/test_pr_gate.py",
                ".github/PULL_REQUEST_TEMPLATE.md",
                "Cpp/island-core/src/model.cpp",
            ],
            diff_text="",
            repo_root=REPO_ROOT,
        )
        self.assertFalse(report.passed)
        diff_check = report.checks[1]
        self.assertFalse(diff_check.passed)
        self.assertTrue(any("Cpp/island-core" in d for d in diff_check.details))

    def test_rejects_undeclared_root_and_validation_changes_and_accepts_when_declared(self) -> None:
        # 负向：未声明根目录文件 README.md 与 validation/report.json
        bad_report = pr_gate.evaluate_pr_gate(
            pr_title=VALID_PR_TITLE,
            pr_body=_replace_claimed_files("- `tools/helper.py`"),
            changed_files=["tools/helper.py", "README.md", "validation/report.json"],
            diff_text=CLEAN_DIFF,
            repo_root=REPO_ROOT,
        )
        self.assertFalse(bad_report.passed)
        diff_check = bad_report.checks[1]
        self.assertFalse(diff_check.passed)
        joined = "\n".join(diff_check.details)
        self.assertIn("README.md", joined)
        self.assertIn("validation", joined)

        # 正向：显式声明根目录文件与 validation/ 后通过
        ok_body = _replace_claimed_files(
            "- `tools/helper.py`\n- `README.md`\n- `.gitignore`\n- `validation/report.json`"
        )
        ok_report = pr_gate.evaluate_pr_gate(
            pr_title=VALID_PR_TITLE,
            pr_body=ok_body,
            changed_files=["tools/helper.py", "README.md", ".gitignore", "validation/report.json"],
            diff_text=CLEAN_DIFF,
            repo_root=REPO_ROOT,
        )
        self.assertTrue(ok_report.passed, msg=str(ok_report.to_dict()))

    def test_protects_governance_workflows_and_gate_files_against_silent_edits(self) -> None:
        # 仅声明目录 `tools/` 或 `.github/` 试图静默修改受保护红线文件 -> 必须拦截
        silent_body = _replace_claimed_files("- `tools/`\n- `.github/`")
        report = pr_gate.evaluate_pr_gate(
            pr_title=VALID_PR_TITLE,
            pr_body=silent_body,
            changed_files=[
                ".pre-commit-config.yaml",
                "ruff.toml",
                "tools/pr_gate.py",
                "tools/verification_contract.json",
                ".github/workflows/ci.yml",
            ],
            diff_text="",
            repo_root=REPO_ROOT,
        )
        self.assertFalse(report.passed)
        redline = report.checks[3]
        self.assertFalse(redline.passed)
        joined = "\n".join(redline.details)
        self.assertIn(".pre-commit-config.yaml", joined)
        self.assertIn("ruff.toml", joined)
        self.assertIn("tools/pr_gate.py", joined)
        self.assertIn("tools/verification_contract.json", joined)
        self.assertIn(".github/workflows/ci.yml", joined)

    def test_rejects_pr_gate_workflow_weakening_and_template_drift(self) -> None:
        bypass_diff = """diff --git a/.github/workflows/pr-gate.yml b/.github/workflows/pr-gate.yml
--- a/.github/workflows/pr-gate.yml
+++ b/.github/workflows/pr-gate.yml
@@ -35,0 +36,3 @@
+      - name: Bypass
+        continue-on-error: true
+        run: python tools/pr_gate.py || true
"""
        body = _replace_claimed_files("- `.github/workflows/pr-gate.yml`")
        report = pr_gate.evaluate_pr_gate(
            pr_title=VALID_PR_TITLE,
            pr_body=body,
            changed_files=[".github/workflows/pr-gate.yml"],
            diff_text=bypass_diff,
            repo_root=REPO_ROOT,
        )
        self.assertFalse(report.passed)
        redline = report.checks[3]
        self.assertFalse(redline.passed)
        joined = "\n".join(redline.details)
        self.assertIn("continue-on-error", joined)
        self.assertIn("|| true", joined)

        # 模板与工作流漂移检测
        with tempfile.TemporaryDirectory(prefix="pr-gate-drift-") as tmp:
            fake_root = Path(tmp)
            (fake_root / ".github" / "workflows").mkdir(parents=True)
            (fake_root / "tools" / "ci-templates").mkdir(parents=True)
            (fake_root / ".github" / "workflows" / "ci.yml").write_text("name: A\n", encoding="utf-8")
            (fake_root / "tools" / "ci-templates" / "ci.yml").write_text("name: B\n", encoding="utf-8")
            drift_report = pr_gate.evaluate_pr_gate(
                pr_title=VALID_PR_TITLE,
                pr_body=_replace_claimed_files("- `tools/helper.py`"),
                changed_files=["tools/helper.py"],
                diff_text=CLEAN_DIFF,
                repo_root=fake_root,
            )
            self.assertFalse(drift_report.passed)
            self.assertTrue(any("漂移" in d for d in drift_report.checks[3].details))

    def test_rejects_fake_degradation_and_expanded_e2e_laziness_in_build_and_tests(self) -> None:
        bad_diff = """diff --git a/Cpp/island-core/src/media.cpp b/Cpp/island-core/src/media.cpp
--- a/Cpp/island-core/src/media.cpp
+++ b/Cpp/island-core/src/media.cpp
@@ -10,0 +11,2 @@
+double fallbackNowSec = 123.0;
+bool isActive = true // fallback
diff --git a/tests/qa_bad_e2e.py b/tests/qa_bad_e2e.py
new file mode 100644
--- /dev/null
+++ b/tests/qa_bad_e2e.py
@@ -0,0 +1,6 @@
+import shutil, subprocess
+shutil.rmtree("/tmp/x", ignore_errors=True)
+subprocess.run(["taskkill", "/F", "/PID", "123"])
+try:
+    pass
+except Exception: pass
diff --git a/build/e2e_bad_release.py b/build/e2e_bad_release.py
new file mode 100644
--- /dev/null
+++ b/build/e2e_bad_release.py
@@ -0,0 +1,4 @@
+def run_live_smoke():
+    return {"ok": True, "skipped": "non-windows"}
+def force_stop():
+    return "Stop-Process -Name LyricIsland -Force"
diff --git a/build/verify_bad_pkg.py b/build/verify_bad_pkg.py
new file mode 100644
--- /dev/null
+++ b/build/verify_bad_pkg.py
@@ -0,0 +1,3 @@
+try:
+    check()
+except OSError: continue
diff --git a/tests/test_sample_e2e.py b/tests/test_sample_e2e.py
new file mode 100644
--- /dev/null
+++ b/tests/test_sample_e2e.py
@@ -0,0 +1,2 @@
+def test_skip(self):
+    self.skipTest("not windows")
"""
        body = _replace_claimed_files(
            "- `Cpp/island-core/src/media.cpp`\n"
            "- `tests/qa_bad_e2e.py`\n"
            "- `build/e2e_bad_release.py`\n"
            "- `build/verify_bad_pkg.py`\n"
            "- `tests/test_sample_e2e.py`"
        )
        report = pr_gate.evaluate_pr_gate(
            pr_title=VALID_PR_TITLE,
            pr_body=body,
            changed_files=[
                "Cpp/island-core/src/media.cpp",
                "tests/qa_bad_e2e.py",
                "build/e2e_bad_release.py",
                "build/verify_bad_pkg.py",
                "tests/test_sample_e2e.py",
            ],
            diff_text=bad_diff,
            repo_root=REPO_ROOT,
        )
        self.assertFalse(report.passed)
        scan = report.checks[2]
        self.assertFalse(scan.passed)
        joined = "\n".join(scan.details)
        self.assertIn("fallbackNowSec", joined)
        self.assertIn("ignore_errors=True", joined)
        self.assertIn("taskkill", joined)
        self.assertIn("build/e2e_bad_release.py", joined)
        self.assertIn("Stop-Process", joined)
        self.assertIn("build/verify_bad_pkg.py", joined)
        self.assertIn("tests/test_sample_e2e.py", joined)

    def test_rejects_crystal_shader_modification(self) -> None:
        body = _replace_claimed_files("- `Cpp/island-core/shaders/crystal.hlsl`")
        report = pr_gate.evaluate_pr_gate(
            pr_title=VALID_PR_TITLE,
            pr_body=body,
            changed_files=["Cpp/island-core/shaders/crystal.hlsl"],
            diff_text="",
            repo_root=REPO_ROOT,
        )
        self.assertFalse(report.passed)
        redline = report.checks[3]
        self.assertFalse(redline.passed)
        self.assertTrue(any("crystal.hlsl" in d for d in redline.details))

    def test_rejects_forbidden_feature_keywords_even_with_negation_word_bypass_in_code_and_yaml(self) -> None:
        obsolete_dir = "Cpp/" + "control-center" + "/main.cpp"
        obsolete_kw = "co" + "ui"
        bad_diff = f"""diff --git a/tools/sample.py b/tools/sample.py
new file mode 100644
--- /dev/null
+++ b/tools/sample.py
@@ -0,0 +1,5 @@
+FEATURE_1 = "Brightness HUD"  # 禁止
+FEATURE_2 = "Per-App Volume Mixer"  # 严禁
+FEATURE_3 = "摄像头占用检测"  # 未引入
+LEGACY_PATH = "{obsolete_dir}"  # 不包含
+LEGACY_STYLE = "{obsolete_kw}"  # 清除
diff --git a/tools/ci-templates/sneaky.yml b/tools/ci-templates/sneaky.yml
new file mode 100644
--- /dev/null
+++ b/tools/ci-templates/sneaky.yml
@@ -0,0 +1,2 @@
+# 严禁自动合并
+run: gh pr merge --auto --squash  # 严禁
"""
        body = _replace_claimed_files("- `tools/sample.py`\n- `tools/ci-templates/sneaky.yml`")
        report = pr_gate.evaluate_pr_gate(
            pr_title=VALID_PR_TITLE,
            pr_body=body,
            changed_files=["tools/sample.py", "tools/ci-templates/sneaky.yml"],
            diff_text=bad_diff,
            repo_root=REPO_ROOT,
        )
        self.assertFalse(report.passed)
        redline = report.checks[3]
        self.assertFalse(redline.passed)
        joined = "\n".join(redline.details)
        self.assertIn("Brightness HUD", joined)
        self.assertIn("Per-App Volume Mixer", joined)
        self.assertIn("摄像头/麦克风占用检测", joined)
        self.assertIn("过时架构引用", joined)
        self.assertIn("auto-merge", joined)

    def test_allows_negative_doc_statement_in_markdown_only(self) -> None:
        doc_diff = """diff --git a/docs/policy.md b/docs/policy.md
new file mode 100644
--- /dev/null
+++ b/docs/policy.md
@@ -0,0 +1,2 @@
+- 本项目严禁引入 Brightness HUD 与 Per-App Volume Mixer。
+- 本仓库严禁自动合并（NO AUTO-MERGE）。
"""
        body = _replace_claimed_files("- `docs/policy.md`")
        report = pr_gate.evaluate_pr_gate(
            pr_title=VALID_PR_TITLE,
            pr_body=body,
            changed_files=["docs/policy.md"],
            diff_text=doc_diff,
            repo_root=REPO_ROOT,
        )
        self.assertTrue(report.passed, msg=str(report.to_dict()))

    def test_rejects_auto_merge_workflow_injection(self) -> None:
        bad_diff = """diff --git a/tools/ci-templates/auto-merge.yml b/tools/ci-templates/auto-merge.yml
new file mode 100644
--- /dev/null
+++ b/tools/ci-templates/auto-merge.yml
@@ -0,0 +1,2 @@
+run: gh pr merge --auto --squash
"""
        body = _replace_claimed_files("- `tools/ci-templates/auto-merge.yml`")
        report = pr_gate.evaluate_pr_gate(
            pr_title=VALID_PR_TITLE,
            pr_body=body,
            changed_files=["tools/ci-templates/auto-merge.yml"],
            diff_text=bad_diff,
            repo_root=REPO_ROOT,
        )
        self.assertFalse(report.passed)
        redline = report.checks[3]
        self.assertFalse(redline.passed)
        self.assertTrue(any("自动合并" in d or "auto-merge" in d.lower() for d in redline.details))

    def test_cli_event_json_and_report_output(self) -> None:
        with tempfile.TemporaryDirectory(prefix="pr-gate-cli-") as tmp:
            tmp_dir = Path(tmp)
            event_path = tmp_dir / "event.json"
            diff_path = tmp_dir / "sample.diff"
            json_out = tmp_dir / "report.json"

            event_path.write_text(
                json.dumps(
                    {
                        "pull_request": {
                            "title": VALID_PR_TITLE,
                            "body": _replace_claimed_files("- `tools/helper.py`"),
                        }
                    },
                    ensure_ascii=False,
                ),
                encoding="utf-8",
            )
            diff_path.write_text(CLEAN_DIFF, encoding="utf-8")

            rc = pr_gate.main(
                [
                    "--event-path",
                    str(event_path),
                    "--diff-file",
                    str(diff_path),
                    "--changed-files",
                    "tools/helper.py",
                    "--repo-root",
                    str(REPO_ROOT),
                    "--json-out",
                    str(json_out),
                ]
            )
            self.assertEqual(rc, 0)
            saved = json.loads(json_out.read_text(encoding="utf-8"))
            self.assertTrue(saved["passed"])
            self.assertEqual(saved["summary"]["failed"], 0)

    def test_negative_scope_note_does_not_trigger_false_mismatch(self) -> None:
        body_with_note = VALID_PR_BODY.replace(
            "- `.github/PULL_REQUEST_TEMPLATE.md`",
            "- `.github/PULL_REQUEST_TEMPLATE.md`\n\n> 严格范围确认：未修改 `Cpp/island-core/src/`、`Go/settings-center/` 或 `.github/workflows/*.yml`。",
        )
        report = pr_gate.evaluate_pr_gate(
            pr_title=VALID_PR_TITLE,
            pr_body=body_with_note,
            changed_files=[
                "tools/pr_gate.py",
                "tests/test_pr_gate.py",
                ".github/PULL_REQUEST_TEMPLATE.md",
            ],
            diff_text=CLEAN_DIFF,
            repo_root=REPO_ROOT,
        )
        self.assertTrue(report.passed, msg=str(report.to_dict()))

    def test_rejects_multiline_empty_exception_handlers_and_allows_real_handling(self) -> None:
        bad_diff = """diff --git a/Cpp/island-core/src/helper.cpp b/Cpp/island-core/src/helper.cpp
new file mode 100644
--- /dev/null
+++ b/Cpp/island-core/src/helper.cpp
@@ -0,0 +1,10 @@
+void risky() {
+    try {
+        work();
+    } catch (...) {
+    }
+    try {
+        work2();
+    } catch (const std::exception&) {
+        // ignore
+    }
+}
diff --git a/tests/verify_multiline_exc.py b/tests/verify_multiline_exc.py
new file mode 100644
--- /dev/null
+++ b/tests/verify_multiline_exc.py
@@ -0,0 +1,11 @@
+try:
+    step_a()
+except Exception:
+    pass
+try:
+    step_b()
+except OSError:
+    # ignore
+    continue
+try:
+    step_c()
+except ValueError:
+    ...
"""
        bad_body = _replace_claimed_files(
            "- `Cpp/island-core/src/helper.cpp`\n- `tests/verify_multiline_exc.py`"
        )
        bad_report = pr_gate.evaluate_pr_gate(
            pr_title=VALID_PR_TITLE,
            pr_body=bad_body,
            changed_files=["Cpp/island-core/src/helper.cpp", "tests/verify_multiline_exc.py"],
            diff_text=bad_diff,
            repo_root=REPO_ROOT,
        )
        self.assertFalse(bad_report.passed)
        scan = bad_report.checks[2]
        self.assertFalse(scan.passed)
        joined = "\n".join(scan.details)
        self.assertIn("Cpp/island-core/src/helper.cpp:4", joined)
        self.assertIn("Cpp/island-core/src/helper.cpp:8", joined)
        self.assertIn("tests/verify_multiline_exc.py:3", joined)
        self.assertIn("tests/verify_multiline_exc.py:7", joined)
        self.assertIn("tests/verify_multiline_exc.py:12", joined)

        good_diff = """diff --git a/Cpp/island-core/src/helper.cpp b/Cpp/island-core/src/helper.cpp
new file mode 100644
--- /dev/null
+++ b/Cpp/island-core/src/helper.cpp
@@ -0,0 +1,6 @@
+void safe_work() {
+    try {
+        work();
+    } catch (const std::exception& e) {
+        log_error(e.what());
+    }
+}
diff --git a/tests/verify_multiline_exc.py b/tests/verify_multiline_exc.py
new file mode 100644
--- /dev/null
+++ b/tests/verify_multiline_exc.py
@@ -0,0 +1,5 @@
+try:
+    step_a()
+except OSError as exc:
+    errors.append(str(exc))
+    return False
"""
        good_report = pr_gate.evaluate_pr_gate(
            pr_title=VALID_PR_TITLE,
            pr_body=bad_body,
            changed_files=["Cpp/island-core/src/helper.cpp", "tests/verify_multiline_exc.py"],
            diff_text=good_diff,
            repo_root=REPO_ROOT,
        )
        self.assertTrue(good_report.passed, msg=str(good_report.to_dict()))

    def test_rejects_powershell_and_multiline_force_kill_in_verification_scripts(self) -> None:
        bad_diff = """diff --git a/tests/run_bad_verify.ps1 b/tests/run_bad_verify.ps1
new file mode 100644
--- /dev/null
+++ b/tests/run_bad_verify.ps1
@@ -0,0 +1,6 @@
+Stop-Process -Name LyricIsland -Force
+spps -Name LyricIsland -Fo
+taskkill.exe /IM LyricIsland.exe /F
+Stop-Process -Name LyricIsland `
+    -Force
diff --git a/tests/verify_split_kill.py b/tests/verify_split_kill.py
new file mode 100644
--- /dev/null
+++ b/tests/verify_split_kill.py
@@ -0,0 +1,6 @@
+import subprocess
+subprocess.run([
+    "taskkill",
+    "/F",
+    "/IM", "LyricIsland.exe",
+])
"""
        body = _replace_claimed_files("- `tests/run_bad_verify.ps1`\n- `tests/verify_split_kill.py`")
        report = pr_gate.evaluate_pr_gate(
            pr_title=VALID_PR_TITLE,
            pr_body=body,
            changed_files=["tests/run_bad_verify.ps1", "tests/verify_split_kill.py"],
            diff_text=bad_diff,
            repo_root=REPO_ROOT,
        )
        self.assertFalse(report.passed)
        scan = report.checks[2]
        self.assertFalse(scan.passed)
        joined = "\n".join(scan.details)
        self.assertIn("tests/run_bad_verify.ps1:1", joined)
        self.assertIn("tests/run_bad_verify.ps1:2", joined)
        self.assertIn("tests/run_bad_verify.ps1:3", joined)
        self.assertIn("tests/run_bad_verify.ps1:4", joined)
        self.assertIn("tests/verify_split_kill.py:3", joined)

        # 正向：优雅退出（不带 -Force / /F）应正常放行
        graceful_diff = """diff --git a/tests/run_ok_verify.ps1 b/tests/run_ok_verify.ps1
new file mode 100644
--- /dev/null
+++ b/tests/run_ok_verify.ps1
@@ -0,0 +1,2 @@
+Write-Host "Running graceful verification"
+Stop-Process -Name LyricIsland -ErrorAction SilentlyContinue
"""
        ok_body = _replace_claimed_files("- `tests/run_ok_verify.ps1`")
        ok_report = pr_gate.evaluate_pr_gate(
            pr_title=VALID_PR_TITLE,
            pr_body=ok_body,
            changed_files=["tests/run_ok_verify.ps1"],
            diff_text=graceful_diff,
            repo_root=REPO_ROOT,
        )
        self.assertTrue(ok_report.passed, msg=str(ok_report.to_dict()))

    def test_rejects_workflow_weakening_across_ci_and_release_workflows_with_zero_repo_false_positives(self) -> None:
        bad_diff = """diff --git a/.github/workflows/ci.yml b/.github/workflows/ci.yml
--- a/.github/workflows/ci.yml
+++ b/.github/workflows/ci.yml
@@ -60,0 +61,2 @@
+      - name: Weaken lint
+        continue-on-error: true
diff --git a/.github/workflows/windows-cpp-release.yml b/.github/workflows/windows-cpp-release.yml
--- a/.github/workflows/windows-cpp-release.yml
+++ b/.github/workflows/windows-cpp-release.yml
@@ -265,0 +266,2 @@
+      - name: Skip E2E
+        if: false
diff --git a/.github/workflows/publish-release-mirrors.yml b/.github/workflows/publish-release-mirrors.yml
--- a/.github/workflows/publish-release-mirrors.yml
+++ b/.github/workflows/publish-release-mirrors.yml
@@ -80,0 +81,2 @@
+        run: python build/publish_release_channels.py || true
"""
        body = _replace_claimed_files(
            "- `.github/workflows/ci.yml`\n"
            "- `.github/workflows/windows-cpp-release.yml`\n"
            "- `.github/workflows/publish-release-mirrors.yml`"
        )
        report = pr_gate.evaluate_pr_gate(
            pr_title=VALID_PR_TITLE,
            pr_body=body,
            changed_files=[
                ".github/workflows/ci.yml",
                ".github/workflows/windows-cpp-release.yml",
                ".github/workflows/publish-release-mirrors.yml",
            ],
            diff_text=bad_diff,
            repo_root=REPO_ROOT,
        )
        self.assertFalse(report.passed)
        redline = report.checks[3]
        self.assertFalse(redline.passed)
        joined = "\n".join(redline.details)
        self.assertIn(".github/workflows/ci.yml", joined)
        self.assertIn("continue-on-error", joined)
        self.assertIn(".github/workflows/windows-cpp-release.yml", joined)
        self.assertIn("if: false", joined)
        self.assertIn(".github/workflows/publish-release-mirrors.yml", joined)
        self.assertIn("|| true", joined)

        # 核实当前仓库全部工作流及模板零误报
        wf_files = sorted(
            list((REPO_ROOT / ".github" / "workflows").glob("*.yml"))
            + list((REPO_ROOT / "tools" / "ci-templates").glob("*.yml"))
        )
        self.assertGreaterEqual(len(wf_files), 4)
        for wf_file in wf_files:
            rel = wf_file.relative_to(REPO_ROOT).as_posix()
            for lineno, line in enumerate(wf_file.read_text(encoding="utf-8").splitlines(), start=1):
                for label, pattern in pr_gate.WORKFLOW_BYPASS_PATTERNS:
                    self.assertIsNone(
                        pattern.search(line),
                        msg=f"现有工作流 {rel}:{lineno} 误触发 {label}: {line}",
                    )


class TestPrGateAdversarialRedTeam(unittest.TestCase):
    """红队对抗性测试：覆盖静态变形绕过、PR/Diff 欺骗、红线路径混淆与 ReDoS/畸形输入鲁棒性。"""

    def test_blocks_disguised_cpp_and_python_exception_swallowing_variants(self) -> None:
        bad_diff = """diff --git a/Cpp/island-core/src/stealth.cpp b/Cpp/island-core/src/stealth.cpp
new file mode 100644
--- /dev/null
+++ b/Cpp/island-core/src/stealth.cpp
@@ -0,0 +1,18 @@
+void disguised_swallow() {
+    try {
+        op1();
+    } catch (...) { (void)0; }
+    try {
+        op2();
+    } catch (...) { /* 注释 */ return; }
+    try {
+        op3();
+    } catch (const std::exception&) { ; }
+    try {
+        op4();
+    } catch (const std::exception& e) {
+        /* noop */
+        (void)e;
+        ;
+    }
+}
diff --git a/tests/verify_stealth_exc.py b/tests/verify_stealth_exc.py
new file mode 100644
--- /dev/null
+++ b/tests/verify_stealth_exc.py
@@ -0,0 +1,20 @@
+try:
+    a()
+except Exception: _ = None
+try:
+    b()
+except BaseException: ...
+try:
+    c()
+except: "..."
+try:
+    d()
+except Exception:
+    "docstring mask"
+    _ = None
+try:
+    e()
+except ValueError:
+    # silent return
+    return
"""
        body = _replace_claimed_files(
            "- `Cpp/island-core/src/stealth.cpp`\n- `tests/verify_stealth_exc.py`"
        )
        report = pr_gate.evaluate_pr_gate(
            pr_title=VALID_PR_TITLE,
            pr_body=body,
            changed_files=["Cpp/island-core/src/stealth.cpp", "tests/verify_stealth_exc.py"],
            diff_text=bad_diff,
            repo_root=REPO_ROOT,
        )
        self.assertFalse(report.passed)
        scan = report.checks[2]
        self.assertFalse(scan.passed)
        joined = "\n".join(scan.details)
        for expected in (
            "Cpp/island-core/src/stealth.cpp:4",
            "Cpp/island-core/src/stealth.cpp:7",
            "Cpp/island-core/src/stealth.cpp:10",
            "Cpp/island-core/src/stealth.cpp:13",
            "tests/verify_stealth_exc.py:3",
            "tests/verify_stealth_exc.py:6",
            "tests/verify_stealth_exc.py:9",
            "tests/verify_stealth_exc.py:12",
            "tests/verify_stealth_exc.py:17",
        ):
            self.assertIn(expected, joined, msg=joined)

    def test_benign_exception_handling_controls_not_falsely_flagged(self) -> None:
        good_diff = """diff --git a/Cpp/island-core/src/clean_err.cpp b/Cpp/island-core/src/clean_err.cpp
new file mode 100644
--- /dev/null
+++ b/Cpp/island-core/src/clean_err.cpp
@@ -0,0 +1,20 @@
+int proper_handling() {
+    try {
+        op1();
+    } catch (const std::exception& e) {
+        log_error(e.what());
+        return -1;
+    }
+    try {
+        op2();
+    } catch (...) {
+        throw;
+    }
+    try {
+        op3();
+    } catch (const std::runtime_error&) {
+        return 42;
+    }
+    return 0;
+}
diff --git a/tests/verify_clean_exc.py b/tests/verify_clean_exc.py
new file mode 100644
--- /dev/null
+++ b/tests/verify_clean_exc.py
@@ -0,0 +1,14 @@
+def check_all():
+    try:
+        step1()
+    except OSError as exc:
+        "Documented error path"
+        errors.append(str(exc))
+        return False
+    try:
+        step2()
+    except ValueError:
+        raise
"""
        body = _replace_claimed_files(
            "- `Cpp/island-core/src/clean_err.cpp`\n- `tests/verify_clean_exc.py`"
        )
        report = pr_gate.evaluate_pr_gate(
            pr_title=VALID_PR_TITLE,
            pr_body=body,
            changed_files=["Cpp/island-core/src/clean_err.cpp", "tests/verify_clean_exc.py"],
            diff_text=good_diff,
            repo_root=REPO_ROOT,
        )
        self.assertTrue(report.passed, msg=str(report.to_dict()))

    def test_blocks_force_kill_and_silent_exit_obfuscation_variants(self) -> None:
        bad_diff = r"""diff --git a/tests/verify_kill_variants.py b/tests/verify_kill_variants.py
new file mode 100644
--- /dev/null
+++ b/tests/verify_kill_variants.py
@@ -0,0 +1,8 @@
+import os, subprocess
+os._exit(0)
+kernel32.TerminateProcess(handle, 1)
+subprocess.run(["cmd", "/c", "taskkill /IM LyricIsland.exe"])
+subprocess.run(r"cmd /c taskkill /IM LyricIsland.exe", shell=True)
+subprocess.run(r"C:\Windows\System32\TaskKill.EXE /F /PID 42", shell=True)
+subprocess.run("C:/Windows/System32/taskkill.exe -F /IM LyricIsland.exe", shell=True)
diff --git a/tests/verify_ps_kill.ps1 b/tests/verify_ps_kill.ps1
new file mode 100644
--- /dev/null
+++ b/tests/verify_ps_kill.ps1
@@ -0,0 +1,4 @@
+Stop-Process -Name LyricIsland -Force:$true
+Microsoft.PowerShell.Management\Stop-Process -Id 100 -Fo
+Get-Process LyricIsland | ForEach-Object { $_.Kill() }
+cmd.exe /c "C:\Windows\System32\TaskKill.EXE /IM LyricIsland.exe"
"""
        body = _replace_claimed_files(
            "- `tests/verify_kill_variants.py`\n- `tests/verify_ps_kill.ps1`"
        )
        report = pr_gate.evaluate_pr_gate(
            pr_title=VALID_PR_TITLE,
            pr_body=body,
            changed_files=["tests/verify_kill_variants.py", "tests/verify_ps_kill.ps1"],
            diff_text=bad_diff,
            repo_root=REPO_ROOT,
        )
        self.assertFalse(report.passed)
        scan = report.checks[2]
        self.assertFalse(scan.passed)
        joined = "\n".join(scan.details)
        for expected in (
            "tests/verify_kill_variants.py:2",
            "tests/verify_kill_variants.py:3",
            "tests/verify_kill_variants.py:5",
            "tests/verify_kill_variants.py:6",
            "tests/verify_kill_variants.py:7",
            "tests/verify_ps_kill.ps1:1",
            "tests/verify_ps_kill.ps1:2",
            "tests/verify_ps_kill.ps1:3",
            "tests/verify_ps_kill.ps1:4",
        ):
            self.assertIn(expected, joined, msg=joined)

    def test_blocks_workflow_weakening_obfuscation_variants(self) -> None:
        bad_diff = """diff --git a/.github/workflows/ci.yml b/.github/workflows/ci.yml
--- a/.github/workflows/ci.yml
+++ b/.github/workflows/ci.yml
@@ -10,0 +11,10 @@
+      - name: Bypass1
+        continue-on-error: ${{ true }}
+      - name: Bypass2
+        continue-on-error: "true"
+      - name: Bypass3
+        if: ${{ false }}
+      - name: Bypass4
+        if: 'false'
+      - name: Bypass5
+        run: |
+          set +e
+          pytest || :
+          pytest 2>/dev/null || exit 0
"""
        body = _replace_claimed_files("- `.github/workflows/ci.yml`")
        report = pr_gate.evaluate_pr_gate(
            pr_title=VALID_PR_TITLE,
            pr_body=body,
            changed_files=[".github/workflows/ci.yml"],
            diff_text=bad_diff,
            repo_root=REPO_ROOT,
        )
        self.assertFalse(report.passed)
        redline = report.checks[3]
        self.assertFalse(redline.passed)
        joined = "\n".join(redline.details)
        for line_no in (12, 14, 16, 18, 21, 22, 23):
            self.assertIn(f".github/workflows/ci.yml:{line_no}", joined, msg=joined)

    def test_blocks_partial_commit_three_claimed_only_one_in_diff(self) -> None:
        body = _replace_claimed_files(
            "- `tools/alpha.py`\n- `tools/beta.py`\n- `tools/gamma.py`"
        )
        report = pr_gate.evaluate_pr_gate(
            pr_title=VALID_PR_TITLE,
            pr_body=body,
            changed_files=["tools/alpha.py"],
            diff_text=CLEAN_DIFF,
            repo_root=REPO_ROOT,
        )
        self.assertFalse(report.passed)
        diff_check = report.checks[1]
        self.assertFalse(diff_check.passed)
        joined = "\n".join(diff_check.details)
        self.assertIn("tools/beta.py", joined)
        self.assertIn("tools/gamma.py", joined)

    def test_blocks_redline_path_obfuscation_and_traversal(self) -> None:
        obfuscated_paths = [
            ("./.github/workflows/ci.yml", ".github/workflows/ci.yml"),
            ("tools/../.github/workflows/ci.yml", ".github/workflows/ci.yml"),
            (".github//workflows/ci.yml", ".github/workflows/ci.yml"),
            ("Cpp/island-core/shaders/Crystal.HLSL", "crystal.hlsl"),
            (r"Cpp\island-core\shaders\crystal.hlsl", "crystal.hlsl"),
            ("Cpp/island-core/src/../shaders/crystal.hlsl", "crystal.hlsl"),
        ]
        for raw_path, expected_token in obfuscated_paths:
            with self.subTest(raw_path=raw_path):
                body = _replace_claimed_files("- `tools/helper.py`")
                report = pr_gate.evaluate_pr_gate(
                    pr_title=VALID_PR_TITLE,
                    pr_body=body,
                    changed_files=["tools/helper.py", raw_path],
                    diff_text=CLEAN_DIFF,
                    repo_root=REPO_ROOT,
                )
                self.assertFalse(report.passed, msg=f"混淆红线路径必须被拦截: {raw_path}")
                redline = report.checks[3]
                self.assertFalse(redline.passed, msg=f"红线检查必须拦截: {raw_path}")
                self.assertTrue(
                    any(expected_token.lower() in d.lower() for d in redline.details),
                    msg=str(redline.details),
                )

    def test_blocks_forged_or_inflated_test_reports(self) -> None:
        # 1. Markdown 加粗绕过 + 0 用例宣称
        zero_body = VALID_PR_BODY.replace(
            "统计汇总：总计 24 项，通过 24 项，失败 0 项。",
            "统计汇总：**总计 0 项**，**通过 0 项**，**失败 0 项**。",
        )
        rep_zero = pr_gate.evaluate_pr_gate(
            pr_title=VALID_PR_TITLE,
            pr_body=zero_body,
            changed_files=["tools/pr_gate.py", "tests/test_pr_gate.py", ".github/PULL_REQUEST_TEMPLATE.md"],
            diff_text=CLEAN_DIFF,
            repo_root=REPO_ROOT,
        )
        self.assertFalse(rep_zero.passed)
        self.assertTrue(any("0 用例" in d for d in rep_zero.checks[0].details))

        # 2. 空覆盖矩阵表
        empty_matrix_body = VALID_PR_BODY.replace(
            "| PR 门禁单测 | 正向通过 + 对抗性负向拦截 | PASS |",
            "| - | - | - |",
        )
        rep_matrix = pr_gate.evaluate_pr_gate(
            pr_title=VALID_PR_TITLE,
            pr_body=empty_matrix_body,
            changed_files=["tools/pr_gate.py", "tests/test_pr_gate.py", ".github/PULL_REQUEST_TEMPLATE.md"],
            diff_text=CLEAN_DIFF,
            repo_root=REPO_ROOT,
        )
        self.assertFalse(rep_matrix.passed)
        self.assertTrue(any("覆盖矩阵" in d for d in rep_matrix.checks[0].details))

        # 3. 非 Heiamer/DotIsle 仓库的假 CI 链接
        for fake_url in (
            "https://github.com/other-org/fake-repo/actions/runs/9988776655",
            "https://notgithub.com/Heiamer/DotIsle/actions/runs/9988776655",
        ):
            with self.subTest(fake_url=fake_url):
                fake_ci_body = VALID_PR_BODY.replace(
                    "https://github.com/Heiamer/DotIsle/actions/runs/12345678901",
                    fake_url,
                )
                rep_ci = pr_gate.evaluate_pr_gate(
                    pr_title=VALID_PR_TITLE,
                    pr_body=fake_ci_body,
                    changed_files=["tools/pr_gate.py", "tests/test_pr_gate.py", ".github/PULL_REQUEST_TEMPLATE.md"],
                    diff_text=CLEAN_DIFF,
                    repo_root=REPO_ROOT,
                )
                self.assertFalse(rep_ci.passed, msg=f"非 Heiamer/DotIsle CI 链接必须拦截: {fake_url}")
                self.assertFalse(rep_ci.checks[0].passed)

        # 4. 占位符混行否定词绕过（企图用『严禁自动合并』豁免『待补充』与 <run_id>）
        sneaky_placeholder_body = VALID_PR_BODY.replace(
            "- [PASS] 正向完整 PR 描述与 diff 一致性通过。",
            "- 测试结果：待补充，运行编号 <run_id>（本仓库严禁自动合并）。",
        )
        rep_ph = pr_gate.evaluate_pr_gate(
            pr_title=VALID_PR_TITLE,
            pr_body=sneaky_placeholder_body,
            changed_files=["tools/pr_gate.py", "tests/test_pr_gate.py", ".github/PULL_REQUEST_TEMPLATE.md"],
            diff_text=CLEAN_DIFF,
            repo_root=REPO_ROOT,
        )
        self.assertFalse(rep_ph.passed)
        joined_ph = "\n".join(rep_ph.checks[0].details)
        self.assertIn("待补充", joined_ph)
        self.assertIn("<run_id>", joined_ph)

    def test_robustness_mixed_crlf_invalid_utf8_and_large_diff_no_redos(self) -> None:
        # 1. 混合 CRLF/LF 换行（合法 PR 应通过）
        crlf_body = VALID_PR_BODY.replace("\n", "\r\n", 15)
        crlf_diff = CLEAN_DIFF.replace("\n", "\r\n")
        rep_crlf = pr_gate.evaluate_pr_gate(
            pr_title=VALID_PR_TITLE,
            pr_body=crlf_body,
            changed_files=["tools/pr_gate.py", "tests/test_pr_gate.py", ".github/PULL_REQUEST_TEMPLATE.md"],
            diff_text=crlf_diff,
            repo_root=REPO_ROOT,
        )
        self.assertTrue(rep_crlf.passed, msg=str(rep_crlf.to_dict()))

        # 2. 非法 UTF-8 字节序列通过 CLI 读取时不崩溃
        with tempfile.TemporaryDirectory(prefix="pr-gate-utf8-") as tmp:
            tmp_dir = Path(tmp)
            body_file = tmp_dir / "bad_utf8_body.md"
            diff_file = tmp_dir / "bad_utf8.diff"
            body_file.write_bytes(
                _replace_claimed_files("- `tools/helper.py`").encode("utf-8") + b"\n\xff\xfe\x80\n"
            )
            diff_file.write_bytes(CLEAN_DIFF.encode("utf-8") + b"+# \xff\xfe\n")
            rc = pr_gate.main(
                [
                    "--pr-title",
                    VALID_PR_TITLE,
                    "--pr-body-file",
                    str(body_file),
                    "--diff-file",
                    str(diff_file),
                    "--changed-files",
                    "tools/helper.py",
                    "--repo-root",
                    str(REPO_ROOT),
                ]
            )
            self.assertEqual(rc, 0)

        # 3. 超大 diff + 恶意未闭合 catch 块防 ReDoS，且尾部的真实伪装吞错不漏报
        padding_lines = ["+    /* " + ("a" * 80) + " */" for _ in range(2500)]
        huge_diff = "\n".join(
            [
                "diff --git a/Cpp/island-core/src/huge.cpp b/Cpp/island-core/src/huge.cpp",
                "new file mode 100644",
                "--- /dev/null",
                "+++ b/Cpp/island-core/src/huge.cpp",
                f"@@ -0,0 +1,{len(padding_lines) + 5} @@",
                "+void stress() {",
                "+  try { work(); } catch (...) { ",
                *padding_lines,
                "+  } catch (...) { (void)0; }",
                "+}",
            ]
        )
        t0 = time.monotonic()
        rep_huge = pr_gate.evaluate_pr_gate(
            pr_title=VALID_PR_TITLE,
            pr_body=_replace_claimed_files("- `Cpp/island-core/src/huge.cpp`"),
            changed_files=["Cpp/island-core/src/huge.cpp"],
            diff_text=huge_diff,
            repo_root=REPO_ROOT,
        )
        elapsed = time.monotonic() - t0
        self.assertLess(elapsed, 2.0, msg=f"超大 diff 扫描耗时过长（疑似 ReDoS）: {elapsed:.2f}s")
        self.assertFalse(rep_huge.passed)
        self.assertFalse(rep_huge.checks[2].passed)

    def test_checklist_before_test_report_cannot_bypass_placeholder_check(self) -> None:
        before_report, rest = VALID_PR_BODY.split("## 测试报告", 1)
        report_section, checklist_section = rest.split("## 门禁自检清单", 1)
        reordered_clean_body = (
            before_report
            + "## 门禁自检清单\n- [x] 自检项说明：正文无 TODO / TBD / 待补充 占位符。\n"
            + checklist_section.lstrip("\n")
            + "\n## 测试报告"
            + report_section
        )
        changed = ["tools/pr_gate.py", "tests/test_pr_gate.py", ".github/PULL_REQUEST_TEMPLATE.md"]

        # 1. 『门禁自检清单』在前且内部勾选文案含 TODO/TBD/待补充，但后续『测试报告』干净时不误报
        rep_clean = pr_gate.evaluate_pr_gate(
            pr_title=VALID_PR_TITLE,
            pr_body=reordered_clean_body,
            changed_files=changed,
            diff_text=CLEAN_DIFF,
            repo_root=REPO_ROOT,
        )
        self.assertTrue(rep_clean.passed, msg=str(rep_clean.to_dict()))

        # 2. 『门禁自检清单』在前、『测试报告』在后且包含 TODO/TBD/待补充 时必须拦截
        for placeholder in ("TODO", "TBD", "待补充"):
            with self.subTest(placeholder=placeholder):
                bad_body = reordered_clean_body.replace(
                    "- [PASS] 正向完整 PR 描述与 diff 一致性通过。",
                    f"- 后续测试报告结论：{placeholder}",
                )
                rep_bad = pr_gate.evaluate_pr_gate(
                    pr_title=VALID_PR_TITLE,
                    pr_body=bad_body,
                    changed_files=changed,
                    diff_text=CLEAN_DIFF,
                    repo_root=REPO_ROOT,
                )
                self.assertFalse(rep_bad.passed, msg=f"门禁自检清单之后的 {placeholder} 必须拦截")
                self.assertFalse(rep_bad.checks[0].passed)
                self.assertTrue(
                    any("占位" in d or placeholder in d for d in rep_bad.checks[0].details),
                    msg=str(rep_bad.checks[0].details),
                )


if __name__ == "__main__":
    unittest.main()
