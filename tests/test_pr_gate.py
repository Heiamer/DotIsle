#!/usr/bin/env python3
"""tools/pr_gate.py 单元测试（覆盖正向通过与各类负向拦截场景）。"""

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

import pr_gate

VALID_PR_TITLE = "恢复 5.6.2 PR 门禁校验与实机进程级 E2E 体系"

VALID_PR_BODY = """## 变更摘要

基于 DotIsle 5.6.2 基线恢复 PR 门禁脚本、中文 PR 模板与实机进程级 E2E 校验体系，确保后续提交具备真实门禁保护。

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
| PR 门禁单测 | 正向通过 + 负向拦截 | PASS |

### 3. 逐项用例结果与通过/失败统计

- 统计汇总：总计 12 项，通过 12 项，失败 0 项。
- [PASS] 正向完整 PR 描述与 diff 一致性通过。

### 4. 边界与异常状态验证

- 覆盖空标题、缺失章节、局部提交漏传、损坏配置保留与伪降级模式拦截。

### 5. CI 与实机验证状态

- GitHub Actions CI 将在 PR 打开后运行，本仓库严禁自动合并，等待人工审查。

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

    def test_rejects_partial_commit_claimed_file_missing_in_diff(self) -> None:
        report = pr_gate.evaluate_pr_gate(
            pr_title=VALID_PR_TITLE,
            pr_body=VALID_PR_BODY,
            changed_files=["tools/pr_gate.py"],  # 漏传 tests/test_pr_gate.py 与模板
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

    def test_rejects_fake_degradation_and_e2e_laziness(self) -> None:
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
@@ -0,0 +1,4 @@
+import shutil, subprocess
+shutil.rmtree("/tmp/x", ignore_errors=True)
+subprocess.run(["taskkill", "/T", "/F", "/PID", "123"])
+try:
+    pass
+except Exception: pass
"""
        body = VALID_PR_BODY.replace(
            "- `tools/pr_gate.py`\n- `tests/test_pr_gate.py`\n- `.github/PULL_REQUEST_TEMPLATE.md`",
            "- `Cpp/island-core/src/media.cpp`\n- `tests/qa_bad_e2e.py`",
        )
        report = pr_gate.evaluate_pr_gate(
            pr_title=VALID_PR_TITLE,
            pr_body=body,
            changed_files=["Cpp/island-core/src/media.cpp", "tests/qa_bad_e2e.py"],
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

    def test_rejects_crystal_shader_modification(self) -> None:
        body = VALID_PR_BODY.replace(
            "- `tools/pr_gate.py`\n- `tests/test_pr_gate.py`\n- `.github/PULL_REQUEST_TEMPLATE.md`",
            "- `Cpp/island-core/shaders/crystal.hlsl`",
        )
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

    def test_rejects_forbidden_feature_keywords_and_obsolete_arch(self) -> None:
        obsolete_dir = "Cpp/" + "control-center" + "/main.cpp"
        obsolete_kw = "co" + "ui"
        bad_diff = f"""diff --git a/tools/sample.py b/tools/sample.py
new file mode 100644
--- /dev/null
+++ b/tools/sample.py
@@ -0,0 +1,5 @@
+FEATURE_1 = "Brightness HUD"
+FEATURE_2 = "Per-App Volume Mixer"
+FEATURE_3 = "摄像头占用检测"
+LEGACY_PATH = "{obsolete_dir}"
+LEGACY_STYLE = "{obsolete_kw}"
"""
        body = VALID_PR_BODY.replace(
            "- `tools/pr_gate.py`\n- `tests/test_pr_gate.py`\n- `.github/PULL_REQUEST_TEMPLATE.md`",
            "- `tools/sample.py`",
        )
        report = pr_gate.evaluate_pr_gate(
            pr_title=VALID_PR_TITLE,
            pr_body=body,
            changed_files=["tools/sample.py"],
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

    def test_rejects_auto_merge_workflow_injection(self) -> None:
        bad_diff = """diff --git a/tools/ci-templates/auto-merge.yml b/tools/ci-templates/auto-merge.yml
new file mode 100644
--- /dev/null
+++ b/tools/ci-templates/auto-merge.yml
@@ -0,0 +1,2 @@
+run: gh pr merge --auto --squash
"""
        body = VALID_PR_BODY.replace(
            "- `tools/pr_gate.py`\n- `tests/test_pr_gate.py`\n- `.github/PULL_REQUEST_TEMPLATE.md`",
            "- `tools/ci-templates/auto-merge.yml`",
        )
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
                            "body": VALID_PR_BODY.replace(
                                "- `tools/pr_gate.py`\n- `tests/test_pr_gate.py`\n- `.github/PULL_REQUEST_TEMPLATE.md`",
                                "- `tools/helper.py`",
                            ),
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


if __name__ == "__main__":
    unittest.main()
