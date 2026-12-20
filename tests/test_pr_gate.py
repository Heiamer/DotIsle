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
        self.assertEqual(len(report.checks), 7)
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
            self.assertIn("`high-risk-code-patterns`", summary_text)

    def test_high_risk_blocking_patterns_fail(self) -> None:
        blocking_samples = [
            (
                "CreateProcessW-single-line",
                "CreateProcessW(nullptr, cmd.data(), nullptr, nullptr, TRUE, CREATE_NO_WINDOW, nullptr, nullptr, &si, &pi);",
                "CreateProcessW",
            ),
            (
                "CreateProcessA-short",
                "CreateProcessA(app, cmd, nullptr, nullptr, TRUE);",
                "CreateProcessA",
            ),
            (
                "CreateProcessW-multiline",
                "CreateProcessW(\n+    nullptr,\n+    cmd.data(),\n+    nullptr,\n+    nullptr,\n+    /*bInheritHandles=*/TRUE,\n+    0);",
                "CreateProcessW",
            ),
            ("sprintf", 'sprintf(buf, "%d", value);', "sprintf"),
            ("strcpy", "strcpy(dst, src);", "strcpy"),
            ("strcat", "strcat(dst, suffix);", "strcat"),
            ("gets", "gets(raw_buf);", "gets"),
        ]
        for case_name, added_snippet, expected_token in blocking_samples:
            with self.subTest(case=case_name):
                diff_text = (
                    "diff --git a/Cpp/island-core/src/launcher.cpp b/Cpp/island-core/src/launcher.cpp\n"
                    "--- a/Cpp/island-core/src/launcher.cpp\n"
                    "+++ b/Cpp/island-core/src/launcher.cpp\n"
                    "@@ -10,0 +42,1 @@\n"
                    f"+{added_snippet}\n"
                )
                ns = "M\tCpp/island-core/src/launcher.cpp\n" + VALID_NAME_STATUS
                report = pr_gate.evaluate_pr_gate(
                    title=VALID_TITLE,
                    body=VALID_BODY,
                    name_status_text=ns,
                    diff_text=diff_text,
                )
                self.assertFalse(report.passed)
                hr_check = next(c for c in report.checks if c.rule_id == "high-risk-code-patterns")
                self.assertFalse(hr_check.passed)
                self.assertTrue(
                    any("Cpp/island-core/src/launcher.cpp:42" in d and expected_token in d for d in hr_check.details),
                    hr_check.details,
                )

    def test_high_risk_safe_alternatives_not_blocked(self) -> None:
        safe_diff = (
            "diff --git a/Cpp/island-core/src/launcher.cpp b/Cpp/island-core/src/launcher.cpp\n"
            "--- a/Cpp/island-core/src/launcher.cpp\n"
            "+++ b/Cpp/island-core/src/launcher.cpp\n"
            "@@ -10,0 +11,5 @@\n"
            '+CreateProcessW(nullptr, L"TRUE", nullptr, nullptr, FALSE, 0, nullptr, nullptr, &si, &pi);\n'
            "+strncpy(dst, src, sizeof(dst) - 1);\n"
            "+strncat(dst, suffix, sizeof(dst) - strlen(dst) - 1);\n"
            "+std::thread worker([this]() { try { run(); } catch (...) {} });\n"
            "+worker.detach();\n"
        )
        result = pr_gate.check_high_risk_code_patterns(safe_diff)
        self.assertTrue(result.passed, result.details)
        self.assertEqual(result.details, [])

    def test_high_risk_warning_patterns_default_pass_and_strict_fail(self) -> None:
        warn_diff = (
            "diff --git a/Cpp/island-core/src/worker.cpp b/Cpp/island-core/src/worker.cpp\n"
            "--- a/Cpp/island-core/src/worker.cpp\n"
            "+++ b/Cpp/island-core/src/worker.cpp\n"
            "@@ -20,0 +25,4 @@\n"
            '+std::snprintf(buf, sizeof(buf), "%d", count);\n'
            '+snprintf(buf2, sizeof(buf2), "%s", name);\n'
            "+std::thread([this]() {\n"
            "+    doWork();\n"
            "+}).detach();\n"
        )
        ns = "M\tCpp/island-core/src/worker.cpp\n" + VALID_NAME_STATUS

        # 默认模式：PASS 且在摘要、details 与 Markdown 报告中明确标注 [WARN]
        default_report = pr_gate.evaluate_pr_gate(
            title=VALID_TITLE,
            body=VALID_BODY,
            name_status_text=ns,
            diff_text=warn_diff,
        )
        self.assertTrue(default_report.passed)
        hr_default = next(c for c in default_report.checks if c.rule_id == "high-risk-code-patterns")
        self.assertTrue(hr_default.passed)
        self.assertIn("[WARN]", hr_default.summary)
        self.assertEqual(len(hr_default.details), 3)
        self.assertTrue(
            any("Cpp/island-core/src/worker.cpp:25" in d and "std::snprintf" in d for d in hr_default.details)
        )
        self.assertTrue(any("Cpp/island-core/src/worker.cpp:26" in d and "snprintf" in d for d in hr_default.details))
        self.assertTrue(
            any("Cpp/island-core/src/worker.cpp:27" in d and "std::thread" in d for d in hr_default.details)
        )

        md = pr_gate.render_markdown_report(default_report)
        self.assertIn("PASS (WARN)", md)
        self.assertIn("告警提示与优化建议", md)
        self.assertIn("[WARN]", md)

        # 严格模式：升级为 FAIL
        strict_report = pr_gate.evaluate_pr_gate(
            title=VALID_TITLE,
            body=VALID_BODY,
            name_status_text=ns,
            diff_text=warn_diff,
            strict_high_risk_patterns=True,
        )
        self.assertFalse(strict_report.passed)
        hr_strict = next(c for c in strict_report.checks if c.rule_id == "high-risk-code-patterns")
        self.assertFalse(hr_strict.passed)
        self.assertEqual(len(hr_strict.details), 3)

        # CLI --strict-high-risk-patterns 与 --json-out 验证
        with tempfile.TemporaryDirectory() as tmp:
            tmp_dir = Path(tmp)
            event_file = tmp_dir / "event.json"
            ns_file = tmp_dir / "name_status.txt"
            diff_file = tmp_dir / "diff.patch"
            json_out = tmp_dir / "result.json"

            event_file.write_text(
                json.dumps({"pull_request": {"title": VALID_TITLE, "body": VALID_BODY}}, ensure_ascii=False),
                encoding="utf-8",
            )
            ns_file.write_text(ns, encoding="utf-8")
            diff_file.write_text(warn_diff, encoding="utf-8")

            rc_default = pr_gate.main(
                [
                    "--event-path",
                    str(event_file),
                    "--name-status-file",
                    str(ns_file),
                    "--diff-file",
                    str(diff_file),
                    "--json-out",
                    str(json_out),
                ]
            )
            self.assertEqual(rc_default, 0)
            payload_default = json.loads(json_out.read_text(encoding="utf-8"))
            self.assertTrue(payload_default["passed"])
            hr_json_default = next(c for c in payload_default["checks"] if c["rule_id"] == "high-risk-code-patterns")
            self.assertTrue(hr_json_default["passed"])
            self.assertEqual(len(hr_json_default["details"]), 3)

            rc_strict = pr_gate.main(
                [
                    "--event-path",
                    str(event_file),
                    "--name-status-file",
                    str(ns_file),
                    "--diff-file",
                    str(diff_file),
                    "--strict-high-risk-patterns",
                    "--json-out",
                    str(json_out),
                ]
            )
            self.assertEqual(rc_strict, 1)
            payload_strict = json.loads(json_out.read_text(encoding="utf-8"))
            self.assertFalse(payload_strict["passed"])
            hr_json_strict = next(c for c in payload_strict["checks"] if c["rule_id"] == "high-risk-code-patterns")
            self.assertFalse(hr_json_strict["passed"])

    def test_high_risk_exemptions_and_no_false_positives(self) -> None:
        exempt_diff = (
            # 1. 仅删除行与单行注释行不误报
            "diff --git a/Cpp/island-core/src/legacy.cpp b/Cpp/island-core/src/legacy.cpp\n"
            "--- a/Cpp/island-core/src/legacy.cpp\n"
            "+++ b/Cpp/island-core/src/legacy.cpp\n"
            "@@ -1,4 +1,4 @@\n"
            '-sprintf(old_buf, "%d", 1);\n'
            "-CreateProcessW(nullptr, cmd, nullptr, nullptr, TRUE, 0, nullptr, nullptr, &si, &pi);\n"
            "-std::thread([]() { work(); }).detach();\n"
            "+// 严禁使用 sprintf(buf, ...) 或 CreateProcessW(..., TRUE) 或裸 std::thread\n"
            "+// std::snprintf(buf, sizeof(buf), fmt);\n"
            '+const char* doc = "strcpy(dst, src) and std::snprintf(buf, n, fmt)";\n'
            # 2. Cpp/island-core/tests/ 下测试文件豁免
            "diff --git a/Cpp/island-core/tests/launcher_test.cpp b/Cpp/island-core/tests/launcher_test.cpp\n"
            "--- a/Cpp/island-core/tests/launcher_test.cpp\n"
            "+++ b/Cpp/island-core/tests/launcher_test.cpp\n"
            "@@ -1,0 +1,3 @@\n"
            '+sprintf(buf, "%d", 1);\n'
            "+CreateProcessW(app, cmd, nullptr, nullptr, TRUE);\n"
            "+std::thread([]() { run(); }).join();\n"
            # 3. *test*.cpp 与 *test*.h 文件豁免
            "diff --git a/Cpp/island-core/src/helper_test.cpp b/Cpp/island-core/src/helper_test.cpp\n"
            "--- a/Cpp/island-core/src/helper_test.cpp\n"
            "+++ b/Cpp/island-core/src/helper_test.cpp\n"
            "@@ -1,0 +1,1 @@\n"
            "+strcpy(dst, src);\n"
            "diff --git a/Cpp/island-core/include/mock_test_util.h b/Cpp/island-core/include/mock_test_util.h\n"
            "--- a/Cpp/island-core/include/mock_test_util.h\n"
            "+++ b/Cpp/island-core/include/mock_test_util.h\n"
            "@@ -1,0 +1,1 @@\n"
            "+strcat(dst, src);\n"
            # 4. 非 Cpp/ 目录文件豁免
            "diff --git a/Go/settings-center/main.go b/Go/settings-center/main.go\n"
            "--- a/Go/settings-center/main.go\n"
            "+++ b/Go/settings-center/main.go\n"
            "@@ -1,0 +1,2 @@\n"
            '+_ = "sprintf(buf, fmt); CreateProcessW(..., TRUE); std::snprintf(a, b, c)"\n'
            '+_ = "std::thread([](){})"\n'
        )
        result = pr_gate.check_high_risk_code_patterns(exempt_diff, strict=True)
        self.assertTrue(result.passed, result.details)
        self.assertEqual(result.details, [])

    def test_weakening_patterns_across_python_go_cpp_and_ci_blocked(self) -> None:
        samples = [
            ("tests/test_sample.py", "@unittest.skip('flaky')", "@unittest.skip"),
            ("tests/test_sample.py", "@unittest.skipIf(True, 'skip')", "@unittest.skipIf"),
            ("tests/test_sample.py", "@unittest.skipUnless(False, 'skip')", "@unittest.skipUnless"),
            ("tests/test_sample.py", "self.skipTest('not now')", "skipTest("),
            ("tests/test_sample.py", "@pytest.mark.skip(reason='x')", "@pytest.mark.skip"),
            ("tests/test_sample.py", "@pytest.mark.xfail(strict=False)", "@pytest.mark.xfail"),
            ("Go/settings-center/foo_test.go", 't.Skip("flaky")', "t.Skip("),
            ("Go/settings-center/foo_test.go", 't.Skipf("skip %d", 1)', "t.Skipf("),
            ("Go/settings-center/foo_test.go", "t.SkipNow()", "t.SkipNow("),
            ("Cpp/island-core/tests/foo_test.cpp", "GTEST_SKIP();", "GTEST_SKIP"),
            (
                "Cpp/island-core/CMakeLists.txt",
                "set_tests_properties(t PROPERTIES SKIP_RETURN_CODE 77)",
                "SKIP_RETURN_CODE",
            ),
            (".github/workflows/ci.yml", "    continue-on-error: true", "continue-on-error: true"),
            (".github/workflows/ci.yml", "          # ctest --test-dir build -C Release", "ctest"),
            (".github/workflows/ci.yml", "          # go test ./...", "go test"),
        ]
        for file_path, added_line, expected_token in samples:
            with self.subTest(file=file_path, token=expected_token):
                diff_text = (
                    f"diff --git a/{file_path} b/{file_path}\n"
                    f"--- a/{file_path}\n"
                    f"+++ b/{file_path}\n"
                    "@@ -1,0 +1,1 @@\n"
                    f"+{added_line}\n"
                )
                entries = pr_gate.parse_name_status(f"M\t{file_path}\n")
                res = pr_gate.check_protected_files_and_no_weakening(entries, diff_text)
                self.assertFalse(res.passed, f"Expected FAIL for {file_path}: {added_line}")
                self.assertTrue(any(expected_token in d for d in res.details), res.details)

    def test_ci_removing_gate_command_blocked_but_upgrade_to_unified_gate_allowed(self) -> None:
        removed_ctest_diff = (
            "diff --git a/.github/workflows/ci.yml b/.github/workflows/ci.yml\n"
            "--- a/.github/workflows/ci.yml\n"
            "+++ b/.github/workflows/ci.yml\n"
            "@@ -10,1 +10,1 @@\n"
            "-          ctest --test-dir $bld -C Release --output-on-failure\n"
            "+          Write-Host 'skipped'\n"
        )
        entries = pr_gate.parse_name_status("M\t.github/workflows/ci.yml\n")
        res_removed = pr_gate.check_protected_files_and_no_weakening(entries, removed_ctest_diff)
        self.assertFalse(res_removed.passed)
        self.assertTrue(any("ctest" in d for d in res_removed.details))

        upgraded_diff = (
            "diff --git a/.github/workflows/ci.yml b/.github/workflows/ci.yml\n"
            "--- a/.github/workflows/ci.yml\n"
            "+++ b/.github/workflows/ci.yml\n"
            "@@ -10,1 +10,1 @@\n"
            "-          & python tests/qa_full_e2e_gate.py --require-center\n"
            "+          & python tools/gate.py --mode ci-e2e --require-center\n"
        )
        res_upgraded = pr_gate.check_protected_files_and_no_weakening(entries, upgraded_diff)
        self.assertTrue(res_upgraded.passed, res_upgraded.details)
        self.assertIn("PROTECTED_FILES_TOUCHED", res_upgraded.summary)

    def test_deleting_test_file_blocked(self) -> None:
        for deleted_path in (
            "tests/test_old.py",
            "sdk/python/tests/test_sdk.py",
            "Cpp/island-core/tests/foo_test.cpp",
            "Go/settings-center/island/island_test.go",
        ):
            with self.subTest(deleted_path=deleted_path):
                entries = pr_gate.parse_name_status(f"D\t{deleted_path}\n")
                res = pr_gate.check_protected_files_and_no_weakening(entries, "")
                self.assertFalse(res.passed)
                self.assertTrue(any(deleted_path in d for d in res.details), res.details)

    def test_protected_files_marker_and_test_pr_gate_string_literal_exemption(self) -> None:
        ns = (
            "A\tGATE.md\n"
            "A\t.github/CODEOWNERS\n"
            "A\ttools/gate.py\n"
            "A\tscripts/gate.ps1\n"
            "M\ttools/pr_gate.py\n"
            "M\t.github/workflows/ci.yml\n"
            "M\ttests/test_pr_gate.py\n"
        )
        # tests/test_pr_gate.py 中的字符串字面量不误报，但真实装饰器仍拦截
        safe_literal_diff = (
            "diff --git a/tests/test_pr_gate.py b/tests/test_pr_gate.py\n"
            "--- a/tests/test_pr_gate.py\n"
            "+++ b/tests/test_pr_gate.py\n"
            "@@ -1,0 +1,1 @@\n"
            '+sample = "@unittest.skip"\n'
        )
        entries = pr_gate.parse_name_status(ns)
        res_ok = pr_gate.check_protected_files_and_no_weakening(entries, safe_literal_diff)
        self.assertTrue(res_ok.passed, res_ok.details)
        self.assertIn("PROTECTED_FILES_TOUCHED", res_ok.summary)
        self.assertTrue(any("GATE.md" in d for d in res_ok.details))
        self.assertTrue(any(".github/CODEOWNERS" in d for d in res_ok.details))

        real_skip_diff = (
            "diff --git a/tests/test_pr_gate.py b/tests/test_pr_gate.py\n"
            "--- a/tests/test_pr_gate.py\n"
            "+++ b/tests/test_pr_gate.py\n"
            "@@ -1,0 +1,1 @@\n"
            "+@unittest.skip('bad')\n"
        )
        res_bad = pr_gate.check_protected_files_and_no_weakening(entries, real_skip_diff)
        self.assertFalse(res_bad.passed)
        self.assertTrue(any("@unittest.skip" in d for d in res_bad.details))


if __name__ == "__main__":
    unittest.main()
