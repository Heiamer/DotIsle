"""tools/pr_gate.py 全覆盖单元测试。"""

from __future__ import annotations

import json
import os
import sys
import tempfile
import unittest
from pathlib import Path

REPO_ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(REPO_ROOT / "tools"))
import pr_gate  # noqa: E402

VALID_TITLE = "新增自动化 PR 门控审核引擎与全链路 E2E 校验套件"

VALID_BODY = """## 测试环境

- 操作系统：Ubuntu 24.04 LTS x64（Linux 沙盒）与 Windows 11 24H2 x64。
- 工具链版本：Python 3.12.16、ruff 0.17.6、标准库 unittest。
- 基线分支：基于 main 最新提交验证，未修改工作流配置。

## 变更与 Diff 核对

| 文件路径 | 变更类型 | 变更说明 |
| --- | --- | --- |
| `tools/pr_gate.py` | 新增 | 实现中文 PR 校验、四章节检查、占位符扫描、Diff 红线与防漏提交门控 |
| `tests/test_pr_gate.py` | 新增 | 覆盖 PR 门控引擎全部规则与边界条件的单元测试 |

- 红线确认：未修改受保护着色器 `Cpp/island-core/shaders/crystal.hlsl`，未触碰 `.github/workflows/`。

## 测试命令与用例矩阵

```bash
python3 -m unittest discover -s tests -p "test_*.py" -v
ruff check build e2e examples/plugins sdk/python tests tools
```

| 编号 | 校验维度 | 验证场景 | 实测状态 |
| --- | --- | --- | --- |
| 1 | 中文规范 | 中文标题与正文通过，纯英文与短正文阻断 | 通过 |
| 2 | Diff 合规 | 受保护文件与历史依赖新增行精准拦截 | 通过 |

## 实测结果与 CI 结论

- 全部 Python 单元测试均已通过，零失败、零错误、零跳过。
- 代码静态检查与格式化校验全部通过，符合仓库 ruff 规范。
- 本地运行门控自检脚本返回状态码 0，确认变更清单与实际 Diff 完全一致，具备自动合入条件。
"""

VALID_NAME_STATUS = "A\ttools/pr_gate.py\nA\ttests/test_pr_gate.py\n"

VALID_DIFF = """diff --git a/tools/pr_gate.py b/tools/pr_gate.py
new file mode 100644
--- /dev/null
+++ b/tools/pr_gate.py
@@ -0,0 +1,2 @@
+# 规则校验脚本允许包含关键字 DotIsle.Center.Native 与 yoga::yogacore
+print("ok")
diff --git a/tests/test_pr_gate.py b/tests/test_pr_gate.py
new file mode 100644
--- /dev/null
+++ b/tests/test_pr_gate.py
@@ -0,0 +1,2 @@
+# 单元测试允许构造 YGNode 样例
+assert True
"""


class PrGateTests(unittest.TestCase):
    def test_valid_chinese_pr_and_diff_passes(self) -> None:
        report = pr_gate.evaluate_pr_gate(
            title=VALID_TITLE,
            body=VALID_BODY,
            name_status_text=VALID_NAME_STATUS,
            diff_text=VALID_DIFF,
        )
        self.assertTrue(report.passed, pr_gate.render_markdown_report(report))
        self.assertEqual(len(report.checks), 5)
        self.assertTrue(all(c.passed for c in report.checks))

    def test_english_title_and_short_chinese_body_blocked(self) -> None:
        report_en_title = pr_gate.evaluate_pr_gate(
            title="Add automated PR gate engine",
            body=VALID_BODY,
            name_status_text=VALID_NAME_STATUS,
            diff_text=VALID_DIFF,
        )
        self.assertFalse(report_en_title.passed)
        cjk_check = next(c for c in report_en_title.checks if c.rule_id == "chinese-content")
        self.assertFalse(cjk_check.passed)

        report_short_body = pr_gate.evaluate_pr_gate(
            title=VALID_TITLE,
            body="## 测试环境\nUbuntu\n## 变更与 Diff 核对\n无\n## 测试命令与用例矩阵\n无\n## 实测结果与 CI 结论\n通过\n",
            name_status_text=VALID_NAME_STATUS,
            diff_text=VALID_DIFF,
        )
        self.assertFalse(report_short_body.passed)
        cjk_check2 = next(c for c in report_short_body.checks if c.rule_id == "chinese-content")
        self.assertFalse(cjk_check2.passed)

    def test_missing_any_required_section_blocked(self) -> None:
        for section in pr_gate.REQUIRED_SECTIONS:
            with self.subTest(missing_section=section):
                mutated = VALID_BODY.replace(f"## {section}", "## 其他无关章节")
                report = pr_gate.evaluate_pr_gate(
                    title=VALID_TITLE,
                    body=mutated,
                    name_status_text=VALID_NAME_STATUS,
                    diff_text=VALID_DIFF,
                )
                self.assertFalse(report.passed)
                sec_check = next(c for c in report.checks if c.rule_id == "report-sections")
                self.assertFalse(sec_check.passed)
                self.assertTrue(any(section in d for d in sec_check.details))

    def test_empty_or_too_short_section_blocked(self) -> None:
        short_body = VALID_BODY.replace(
            "- 全部 Python 单元测试均已通过，零失败、零错误、零跳过。\n"
            "- 代码静态检查与格式化校验全部通过，符合仓库 ruff 规范。\n"
            "- 本地运行门控自检脚本返回状态码 0，确认变更清单与实际 Diff 完全一致，具备自动合入条件。",
            "全部通过。",
        )
        report = pr_gate.evaluate_pr_gate(
            title=VALID_TITLE,
            body=short_body,
            name_status_text=VALID_NAME_STATUS,
            diff_text=VALID_DIFF,
        )
        self.assertFalse(report.passed)
        sec_check = next(c for c in report.checks if c.rule_id == "report-sections")
        self.assertFalse(sec_check.passed)
        self.assertTrue(any("实测结果与 CI 结论" in d for d in sec_check.details))

    def test_placeholders_blocked_and_backtick_rules_not_false_positive(self) -> None:
        for token in ("TBD", "待补充", "TODO", "FIXME", "待填写", "WIP", "placeholder", "tbd"):
            with self.subTest(token=token):
                mutated = VALID_BODY + f"\n补充说明：当前内容为 {token}。\n"
                report = pr_gate.evaluate_pr_gate(
                    title=VALID_TITLE,
                    body=mutated,
                    name_status_text=VALID_NAME_STATUS,
                    diff_text=VALID_DIFF,
                )
                self.assertFalse(report.passed)
                ph_check = next(c for c in report.checks if c.rule_id == "zero-placeholders")
                self.assertFalse(ph_check.passed)

        # 反引号行内代码与围栏代码块中的规则引用不应误报
        body_with_code_refs = (
            VALID_BODY
            + "\n- 规则说明：门控脚本会拦截 `TBD`、`待补充`、`TODO`、`WIP` 等占位符。\n"
            + "```text\nTODO / FIXME / placeholder / 待填写 示例不触发误报\n```\n"
        )
        report_ok = pr_gate.evaluate_pr_gate(
            title=VALID_TITLE,
            body=body_with_code_refs,
            name_status_text=VALID_NAME_STATUS,
            diff_text=VALID_DIFF,
        )
        ph_check_ok = next(c for c in report_ok.checks if c.rule_id == "zero-placeholders")
        self.assertTrue(ph_check_ok.passed, ph_check_ok.details)

    def test_protected_crystal_shader_diff_blocked(self) -> None:
        for status in ("M", "A", "D"):
            with self.subTest(status=status):
                ns = f"{status}\tCpp/island-core/shaders/crystal.hlsl\n" + VALID_NAME_STATUS
                report = pr_gate.evaluate_pr_gate(
                    title=VALID_TITLE,
                    body=VALID_BODY,
                    name_status_text=ns,
                    diff_text=VALID_DIFF,
                )
                self.assertFalse(report.passed)
                diff_check = next(c for c in report.checks if c.rule_id == "diff-compliance")
                self.assertFalse(diff_check.passed)
                self.assertTrue(any("crystal.hlsl" in d for d in diff_check.details))

    def test_control_center_add_modify_blocked_but_delete_allowed(self) -> None:
        for status in ("A", "M"):
            with self.subTest(blocked_status=status):
                ns = f"{status}\tCpp/control-center/foo.cpp\n" + VALID_NAME_STATUS
                report = pr_gate.evaluate_pr_gate(
                    title=VALID_TITLE,
                    body=VALID_BODY,
                    name_status_text=ns,
                    diff_text=VALID_DIFF,
                )
                self.assertFalse(report.passed)
                diff_check = next(c for c in report.checks if c.rule_id == "diff-compliance")
                self.assertFalse(diff_check.passed)

        # 删除 Cpp/control-center/foo.cpp 应被放行
        ns_delete = "D\tCpp/control-center/foo.cpp\n" + VALID_NAME_STATUS
        report_del = pr_gate.evaluate_pr_gate(
            title=VALID_TITLE,
            body=VALID_BODY,
            name_status_text=ns_delete,
            diff_text=VALID_DIFF,
        )
        diff_check_del = next(c for c in report_del.checks if c.rule_id == "diff-compliance")
        self.assertTrue(diff_check_del.passed, diff_check_del.details)

    def test_forbidden_added_lines_in_business_files_blocked(self) -> None:
        samples = [
            "DotIsle.Center.Native.exe",
            "target_link_libraries(app PRIVATE yoga::yogacore)",
            "YGNodeRef node = YGNodeNew();",
            "find_package(yoga REQUIRED)",
            "FetchContent_Declare(yoga GIT_REPOSITORY https://github.com/facebook/yoga)",
            "add_subdirectory(Cpp/control-center)",
        ]
        for added_line in samples:
            with self.subTest(added_line=added_line):
                bad_diff = (
                    "diff --git a/Cpp/island-core/src/model.cpp b/Cpp/island-core/src/model.cpp\n"
                    "--- a/Cpp/island-core/src/model.cpp\n"
                    "+++ b/Cpp/island-core/src/model.cpp\n"
                    "@@ -1,0 +2,1 @@\n"
                    f"+{added_line}\n"
                )
                ns = "M\tCpp/island-core/src/model.cpp\n" + VALID_NAME_STATUS
                report = pr_gate.evaluate_pr_gate(
                    title=VALID_TITLE,
                    body=VALID_BODY,
                    name_status_text=ns,
                    diff_text=bad_diff,
                )
                self.assertFalse(report.passed)
                diff_check = next(c for c in report.checks if c.rule_id == "diff-compliance")
                self.assertFalse(diff_check.passed)

    def test_anti_omission_claims_consistency(self) -> None:
        # 宣称修改了 Cpp/island-core/src/model.cpp 但实际 diff 未包含 -> 必须硬阻断
        body_with_missing_file = VALID_BODY.replace(
            "| `tests/test_pr_gate.py` | 新增 | 覆盖 PR 门控引擎全部规则与边界条件的单元测试 |",
            "| `tests/test_pr_gate.py` | 新增 | 覆盖 PR 门控引擎全部规则与边界条件的单元测试 |\n"
            "| `Cpp/island-core/src/model.cpp` | 修改 | 修复灵动岛核心状态机同步问题 |",
        )
        report = pr_gate.evaluate_pr_gate(
            title=VALID_TITLE,
            body=body_with_missing_file,
            name_status_text=VALID_NAME_STATUS,
            diff_text=VALID_DIFF,
        )
        self.assertFalse(report.passed)
        claim_check = next(c for c in report.checks if c.rule_id == "diff-claims-consistency")
        self.assertFalse(claim_check.passed)
        self.assertTrue(any("Cpp/island-core/src/model.cpp" in d for d in claim_check.details))

        # 明确标注“未修改 Cpp/island-core/shaders/crystal.hlsl”不误报
        claim_check_valid = pr_gate.check_diff_claims_consistency(
            VALID_BODY, pr_gate.parse_name_status(VALID_NAME_STATUS)
        )
        self.assertTrue(claim_check_valid.passed, claim_check_valid.details)

    def test_step_summary_and_cli_event_payload(self) -> None:
        with tempfile.TemporaryDirectory() as tmp:
            tmp_dir = Path(tmp)
            event_file = tmp_dir / "event.json"
            ns_file = tmp_dir / "name_status.txt"
            diff_file = tmp_dir / "diff.patch"
            summary_file = tmp_dir / "step_summary.md"

            event_file.write_text(
                json.dumps({"pull_request": {"title": VALID_TITLE, "body": VALID_BODY}}, ensure_ascii=False),
                encoding="utf-8",
            )
            ns_file.write_text(VALID_NAME_STATUS, encoding="utf-8")
            diff_file.write_text(VALID_DIFF, encoding="utf-8")

            old_env = os.environ.get("GITHUB_STEP_SUMMARY")
            os.environ["GITHUB_STEP_SUMMARY"] = str(summary_file)
            try:
                rc = pr_gate.main(
                    [
                        "--event-path",
                        str(event_file),
                        "--name-status-file",
                        str(ns_file),
                        "--diff-file",
                        str(diff_file),
                    ]
                )
            finally:
                if old_env is None:
                    os.environ.pop("GITHUB_STEP_SUMMARY", None)
                else:
                    os.environ["GITHUB_STEP_SUMMARY"] = old_env

            self.assertEqual(rc, 0)
            self.assertTrue(summary_file.is_file())
            summary_text = summary_file.read_text(encoding="utf-8")
            self.assertIn("DotIsle PR 自动化门控审核报告", summary_text)
            self.assertIn("PASSED", summary_text)
            self.assertIn("`diff-claims-consistency`", summary_text)


if __name__ == "__main__":
    unittest.main()
