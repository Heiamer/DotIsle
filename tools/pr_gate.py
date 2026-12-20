#!/usr/bin/env python3
"""DotIsle 自动化 PR 门控审核引擎（纯 Python 标准库，无第三方依赖）。

支持在 GitHub Actions `pull_request` 工作流或本地命令行下执行全套硬校验：
1. PR 标题与正文中文校验（标题 >= 4 汉字，正文 >= 80 汉字）；
2. 长篇中文测试报告 4 大必需章节结构与实质内容校验（每节 >= 30 非空白字符）；
3. 占位符与未完成标记零容忍（排除行内代码与围栏代码块后严格扫描）；
4. PR Diff 合规与红线硬阻断（非空 diff、受保护着色器、禁止新增/修改 Cpp/control-center/、
   禁止在新增行重新引入历史原生控制中心或 Yoga GUI 依赖）；
5. 防漏提交校验（核对「变更与 Diff 核对」章节中宣称改动的核心路径与实际 git diff 一致）；
6. 输出清晰 Markdown 审核报告并支持追加写入 GITHUB_STEP_SUMMARY。
"""

from __future__ import annotations

import argparse
import json
import os
import re
import subprocess
import sys
from dataclasses import dataclass, field
from pathlib import Path
from typing import Iterable

REPO_ROOT = Path(__file__).resolve().parents[1]

MIN_TITLE_CJK = 4
MIN_BODY_CJK = 80
MIN_SECTION_NON_WS = 30

REQUIRED_SECTIONS: tuple[str, ...] = (
    "测试环境",
    "变更与 Diff 核对",
    "测试命令与用例矩阵",
    "实测结果与 CI 结论",
)

PROTECTED_FILES: tuple[str, ...] = ("Cpp/island-core/shaders/crystal.hlsl",)
FORBIDDEN_MODIFY_PREFIXES: tuple[str, ...] = ("Cpp/control-center/",)

# 门禁与校验脚本自身包含规则关键字定义，对新增行扫描做精准豁免。
ADDED_LINE_EXEMPT_FILES: frozenset[str] = frozenset(
    {
        "tools/pr_gate.py",
        "tests/test_pr_gate.py",
        "tests/qa_full_e2e_gate.py",
        "tests/test_qa_full_e2e_gate.py",
    }
)

FORBIDDEN_ADDED_PATTERNS: tuple[tuple[str, re.Pattern[str]], ...] = (
    ("Cpp/control-center", re.compile(r"Cpp[/\\]control-center", re.IGNORECASE)),
    ("DotIsle.Center.Native", re.compile(r"DotIsle\.Center\.Native", re.IGNORECASE)),
    ("facebook/yoga", re.compile(r"facebook/yoga", re.IGNORECASE)),
    ("yoga::yogacore", re.compile(r"yoga::yogacore", re.IGNORECASE)),
    ("YGNode", re.compile(r"\bYGNode\w*")),
    ("find_package(yoga", re.compile(r"find_package\s*\(\s*yoga\b", re.IGNORECASE)),
    ("FetchContent_Declare(yoga", re.compile(r"FetchContent_Declare\s*\(\s*yoga\b", re.IGNORECASE)),
    ("yoga/Yoga.h", re.compile(r"yoga/Yoga\.h", re.IGNORECASE)),
)

ASCII_PLACEHOLDER_PATTERNS: tuple[tuple[str, re.Pattern[str]], ...] = (
    ("TBD", re.compile(r"\bTBD\b", re.IGNORECASE)),
    ("TODO", re.compile(r"\bTODO\b", re.IGNORECASE)),
    ("FIXME", re.compile(r"\bFIXME\b", re.IGNORECASE)),
    ("WIP", re.compile(r"\bWIP\b", re.IGNORECASE)),
    ("placeholder", re.compile(r"\bplaceholder\b", re.IGNORECASE)),
)

CJK_PLACEHOLDERS: tuple[str, ...] = (
    "待补充",
    "待填写",
)

CJK_CHAR_RE = re.compile(r"[\u4e00-\u9fff]")

REPO_PATH_PREFIXES: tuple[str, ...] = (
    "Cpp/",
    "Go/",
    "tests/",
    "tools/",
    ".github/",
    "build/",
    "Assets/",
    "docs/",
    "e2e/",
    "sdk/",
    "examples/",
)

_PREFIX_ALT = "|".join(re.escape(p) for p in REPO_PATH_PREFIXES)
REPO_PATH_RE = re.compile(rf"(?<![A-Za-z0-9_.\-/])((?:{_PREFIX_ALT})[A-Za-z0-9_.\-/]*)")

UNCHANGED_CONTEXT_MARKERS: tuple[str, ...] = (
    "未修改",
    "未触碰",
    "保持不变",
    "不修改",
    "不触碰",
    "零修改",
    "未改动",
    "未变更",
    "严禁修改",
    "禁止修改",
    "参考",
    "不涉及",
    "无需修改",
    "未受影响",
    "unchanged",
    "untouched",
    "not modified",
    "reference only",
)

ACTIVE_CHANGE_MARKERS: tuple[str, ...] = (
    "新增",
    "修改",
    "删除",
    "重命名",
    "added",
    "modified",
    "deleted",
)


@dataclass(frozen=True)
class DiffEntry:
    status: str
    path: str
    old_path: str | None = None

    @property
    def status_code(self) -> str:
        return self.status[:1].upper()


@dataclass
class CheckResult:
    rule_id: str
    title: str
    passed: bool
    summary: str
    details: list[str] = field(default_factory=list)
    remediation: str = ""


@dataclass
class GateReport:
    title: str
    checks: list[CheckResult]
    changed_files: list[str] = field(default_factory=list)

    @property
    def passed(self) -> bool:
        return all(c.passed for c in self.checks)


def normalize_repo_path(path: str) -> str:
    cleaned = path.strip().replace("\\", "/")
    while cleaned.startswith("./"):
        cleaned = cleaned[2:]
    return cleaned


def count_cjk_chars(text: str) -> int:
    return len(CJK_CHAR_RE.findall(text))


def strip_code_blocks_and_inline_code(text: str) -> str:
    """移除围栏代码块与反引号行内代码，保留换行结构以便定位行号。"""
    lines = text.splitlines()
    out_lines: list[str] = []
    in_fence = False
    fence_char = ""
    fence_len = 0

    for line in lines:
        stripped = line.lstrip()
        if not in_fence:
            m = re.match(r"^(`{3,}|~{3,})", stripped)
            if m:
                in_fence = True
                fence_char = m.group(1)[0]
                fence_len = len(m.group(1))
                out_lines.append("")
                continue
            # 替换行内代码（支持单反引号与多反引号包裹）
            cleaned_line = re.sub(r"(`+)([^`\n]+?)\1", " ", line)
            out_lines.append(cleaned_line)
        else:
            if stripped.startswith(fence_char * fence_len) and stripped[fence_len:].strip() == "":
                in_fence = False
                fence_char = ""
                fence_len = 0
            out_lines.append("")

    return "\n".join(out_lines)


def _normalize_heading_text(raw: str) -> str:
    text = raw.strip()
    text = re.sub(r"[#]+$", "", text).strip()
    # 去掉常见前缀序号，例如 "1. "、"一、"、"[1] "
    text = re.sub(r"^(?:[0-9]+[.、)\s]+|[一二三四五六七八九十]+[、.\s]+)", "", text).strip()
    text = re.sub(r"\s+", " ", text)
    return text


def parse_markdown_sections(body: str) -> dict[str, str]:
    """按 Markdown 标题提取章节正文，忽略围栏代码块内的伪标题。"""
    lines = body.splitlines()
    headings: list[tuple[int, int, str]] = []  # (line_idx, level, normalized_title)
    in_fence = False
    fence_char = ""
    fence_len = 0

    for idx, line in enumerate(lines):
        stripped = line.lstrip()
        if not in_fence:
            fence_match = re.match(r"^(`{3,}|~{3,})", stripped)
            if fence_match:
                in_fence = True
                fence_char = fence_match.group(1)[0]
                fence_len = len(fence_match.group(1))
                continue
            heading_match = re.match(r"^(#{1,6})\s+(.+?)\s*$", stripped)
            if heading_match:
                level = len(heading_match.group(1))
                title = _normalize_heading_text(heading_match.group(2))
                headings.append((idx, level, title))
        else:
            if stripped.startswith(fence_char * fence_len) and stripped[fence_len:].strip() == "":
                in_fence = False
                fence_char = ""
                fence_len = 0

    sections: dict[str, str] = {}
    for pos, (start_idx, level, title) in enumerate(headings):
        end_idx = len(lines)
        for next_idx, next_level, _ in headings[pos + 1 :]:
            if next_level <= level:
                end_idx = next_idx
                break
        content = "\n".join(lines[start_idx + 1 : end_idx])
        sections[title] = content
    return sections


def _match_required_section(sections: dict[str, str], required: str) -> tuple[str | None, str]:
    req_norm = re.sub(r"\s+", "", required).lower()
    for heading, content in sections.items():
        head_norm = re.sub(r"\s+", "", heading).lower()
        if head_norm == req_norm or req_norm in head_norm:
            return heading, content
    return None, ""


def _meaningful_non_whitespace_len(section_text: str) -> int:
    # 去除 HTML 注释
    cleaned = re.sub(r"<!--.*?-->", "", section_text, flags=re.DOTALL)
    meaningful_lines: list[str] = []
    for line in cleaned.splitlines():
        stripped = line.strip()
        if not stripped:
            continue
        # 跳过纯水平分隔线与 Markdown 表格分隔行
        if re.fullmatch(r"[-*_=\s|:]+", stripped):
            continue
        meaningful_lines.append(stripped)
    joined = "".join(meaningful_lines)
    joined = re.sub(r"\s+", "", joined)
    return len(joined)


def parse_name_status(text: str) -> list[DiffEntry]:
    entries: list[DiffEntry] = []
    for raw_line in text.splitlines():
        line = raw_line.strip()
        if not line:
            continue
        parts = line.split("\t")
        if len(parts) < 2:
            parts = line.split()
        if len(parts) < 2:
            continue
        status = parts[0].strip()
        code = status[:1].upper()
        if code in ("R", "C") and len(parts) >= 3:
            old_path = normalize_repo_path(parts[1])
            new_path = normalize_repo_path(parts[2])
            entries.append(DiffEntry(status=status, path=new_path, old_path=old_path))
        else:
            path = normalize_repo_path(parts[1])
            entries.append(DiffEntry(status=status, path=path))
    return entries


def check_chinese_content(title: str, body: str) -> CheckResult:
    title_stripped = title.strip()
    title_cjk = count_cjk_chars(title_stripped)
    body_cjk = count_cjk_chars(body)
    failures: list[str] = []

    if not title_stripped:
        failures.append("PR 标题为空，必须提供清晰的中文标题。")
    elif title_cjk < MIN_TITLE_CJK:
        failures.append(
            f"PR 标题汉字数不足：当前 {title_cjk} 个汉字，要求至少 {MIN_TITLE_CJK} 个汉字（严禁纯英文标题）。"
        )

    if body_cjk < MIN_BODY_CJK:
        failures.append(f"PR 正文实质中文内容不足：当前 {body_cjk} 个汉字，要求至少 {MIN_BODY_CJK} 个汉字。")

    if failures:
        return CheckResult(
            rule_id="chinese-content",
            title="PR 标题与正文中文校验",
            passed=False,
            summary=f"标题汉字={title_cjk}（要求>={MIN_TITLE_CJK}），正文汉字={body_cjk}（要求>={MIN_BODY_CJK}）",
            details=failures,
            remediation="请将 PR 标题修改为清晰的中文概述（至少 4 个汉字），并在 PR 正文中填写详实的中文变更与测试报告（至少 80 个汉字）。",
        )

    return CheckResult(
        rule_id="chinese-content",
        title="PR 标题与正文中文校验",
        passed=True,
        summary=f"标题汉字={title_cjk}，正文汉字={body_cjk}",
    )


def check_report_sections(body: str) -> CheckResult:
    sections = parse_markdown_sections(body)
    missing: list[str] = []
    too_short: list[str] = []
    lengths: list[str] = []

    for req in REQUIRED_SECTIONS:
        matched_heading, content = _match_required_section(sections, req)
        if matched_heading is None:
            missing.append(f"缺少必需章节：`## {req}`")
            continue
        meaningful_len = _meaningful_non_whitespace_len(content)
        lengths.append(f"{req}={meaningful_len}字")
        if meaningful_len < MIN_SECTION_NON_WS:
            too_short.append(
                f"章节 `## {req}` 实质内容过短：当前 {meaningful_len} 个非空白字符，要求至少 {MIN_SECTION_NON_WS} 个非空白字符。"
            )

    failures = [*missing, *too_short]
    if failures:
        return CheckResult(
            rule_id="report-sections",
            title="长篇中文测试报告结构硬校验",
            passed=False,
            summary=f"缺失 {len(missing)} 个章节，过短 {len(too_short)} 个章节",
            details=failures,
            remediation=(
                "请严格按照 `.github/PULL_REQUEST_TEMPLATE.md` 填写 4 个核心章节"
                "（`## 测试环境`、`## 变更与 Diff 核对`、`## 测试命令与用例矩阵`、`## 实测结果与 CI 结论`），"
                f"且每节实质内容不少于 {MIN_SECTION_NON_WS} 个非空白字符。"
            ),
        )

    return CheckResult(
        rule_id="report-sections",
        title="长篇中文测试报告结构硬校验",
        passed=True,
        summary="4 大核心章节完整且内容充实（" + "，".join(lengths) + "）",
    )


def check_placeholders(title: str, body: str) -> CheckResult:
    violations: list[str] = []

    def _scan(label: str, text: str) -> None:
        cleaned = strip_code_blocks_and_inline_code(text)
        for line_no, line in enumerate(cleaned.splitlines(), start=1):
            for token, pattern in ASCII_PLACEHOLDER_PATTERNS:
                if pattern.search(line):
                    snippet = line.strip()[:80]
                    violations.append(f"{label}第 {line_no} 行命中禁用占位符 `{token}`：{snippet}")
            for token in CJK_PLACEHOLDERS:
                if token in line:
                    snippet = line.strip()[:80]
                    violations.append(f"{label}第 {line_no} 行命中禁用占位符 `{token}`：{snippet}")

    _scan("PR 标题", title)
    _scan("PR 正文", body)

    if violations:
        return CheckResult(
            rule_id="zero-placeholders",
            title="占位符与未完成标记零容忍",
            passed=False,
            summary=f"检测到 {len(violations)} 处未完成占位符",
            details=violations,
            remediation="请补全全部实测结果与说明，移除正文与标题中的未完成标记后再提交审核。",
        )

    return CheckResult(
        rule_id="zero-placeholders",
        title="占位符与未完成标记零容忍",
        passed=True,
        summary="未检测到禁用占位符或未完成标记",
    )


def check_diff_compliance(entries: list[DiffEntry], diff_text: str) -> CheckResult:
    violations: list[str] = []

    if not entries:
        return CheckResult(
            rule_id="diff-compliance",
            title="PR Diff 合规与红线硬阻断",
            passed=False,
            summary="本次 PR 的 git diff 为空",
            details=["未检测到任何文件改动（至少需要包含 1 个文件变动）。"],
            remediation="请确认已提交目标改动并传入正确的 `--base-ref` / `--head-ref` 或 `--name-status-file`。",
        )

    for entry in entries:
        touched_paths = [entry.path]
        if entry.old_path:
            touched_paths.append(entry.old_path)

        for p in touched_paths:
            if p in PROTECTED_FILES:
                violations.append(f"严禁修改受保护文件：`{p}`（检测到状态 `{entry.status}`）。")

            for prefix in FORBIDDEN_MODIFY_PREFIXES:
                if p.startswith(prefix) and entry.status_code != "D":
                    violations.append(
                        f"严禁新增/修改/重命名 `{prefix}` 路径下文件：`{p}`（检测到状态 `{entry.status}`，仅允许 `D` 删除操作）。"
                    )

    current_file: str | None = None
    for line_no, raw_line in enumerate(diff_text.splitlines(), start=1):
        if raw_line.startswith("+++ "):
            target = raw_line[4:].strip()
            if target == "/dev/null":
                current_file = None
            elif target.startswith("b/"):
                current_file = normalize_repo_path(target[2:])
            else:
                current_file = normalize_repo_path(target)
            continue

        if raw_line.startswith("diff --git "):
            current_file = None
            continue

        if not raw_line.startswith("+") or raw_line.startswith("+++"):
            continue

        if current_file in ADDED_LINE_EXEMPT_FILES:
            continue

        added_content = raw_line[1:]
        for pattern_name, regex in FORBIDDEN_ADDED_PATTERNS:
            if regex.search(added_content):
                file_label = current_file or "<unknown>"
                snippet = added_content.strip()[:100]
                violations.append(
                    f"禁止在 Diff 新增行重新引入 `{pattern_name}`：{file_label}（diff 第 {line_no} 行）：`{snippet}`"
                )

    if violations:
        return CheckResult(
            rule_id="diff-compliance",
            title="PR Diff 合规与红线硬阻断",
            passed=False,
            summary=f"命中 {len(violations)} 项 Diff 红线违规",
            details=violations,
            remediation="请还原受保护文件改动、移除对 `Cpp/control-center/` 的非删除修改，并清理新增行中引入的历史原生控制中心或 Yoga 依赖。",
        )

    return CheckResult(
        rule_id="diff-compliance",
        title="PR Diff 合规与红线硬阻断",
        passed=True,
        summary=f"共校验 {len(entries)} 个变更文件，未触发任何受保护文件或历史依赖红线",
    )


def _is_excluded_context(line: str, match_start: int, match_end: int) -> bool:
    """判断路径所在语句/表格行是否明确标注为未修改/未触碰/参考。"""
    stripped = line.lstrip()
    # 如果是 Markdown 表格行，先判断路径所在单元格是否处于「变更说明」列而非「文件路径」列，
    # 若该行明确标注为新增/修改/删除且当前路径位于首列，则不应被后续说明文字误排除。
    if stripped.startswith("|"):
        cells = [c.strip() for c in stripped.strip("|").split("|")]
        lower_line = line.lower()
        has_unchanged = any(marker in lower_line for marker in UNCHANGED_CONTEXT_MARKERS)
        if not has_unchanged:
            return False
        if len(cells) >= 2:
            status_cell = cells[1].lower()
            first_cell_end = line.find("|", line.find("|") + 1)
            in_first_cell = first_cell_end != -1 and match_end <= first_cell_end
            if in_first_cell and any(m in status_cell for m in ACTIVE_CHANGE_MARKERS):
                return False
        return True

    # 非表格行按句内分句切分，避免同一行前半分句宣称新增、后半分句声明未修改时相互干扰
    clause_breaks = "，,；;。!！?"
    left = match_start
    while left > 0 and line[left - 1] not in clause_breaks:
        left -= 1
    right = match_end
    while right < len(line) and line[right] not in clause_breaks:
        right += 1

    clause = line[left:right].lower()
    return any(marker in clause for marker in UNCHANGED_CONTEXT_MARKERS)


def extract_claimed_paths(section_text: str) -> list[str]:
    """从「变更与 Diff 核对」章节提取宣称发生改动的核心仓库路径。"""
    claimed: list[str] = []
    seen: set[str] = set()
    in_fence = False
    fence_char = ""
    fence_len = 0

    for line in section_text.splitlines():
        stripped = line.lstrip()
        if not in_fence:
            m = re.match(r"^(`{3,}|~{3,})", stripped)
            if m:
                in_fence = True
                fence_char = m.group(1)[0]
                fence_len = len(m.group(1))
                continue
        else:
            if stripped.startswith(fence_char * fence_len) and stripped[fence_len:].strip() == "":
                in_fence = False
                fence_char = ""
                fence_len = 0
            continue

        for match in REPO_PATH_RE.finditer(line):
            raw_path = match.group(1).rstrip(".,:;)")
            norm_path = normalize_repo_path(raw_path)
            if not norm_path or norm_path.endswith("..."):
                continue
            if _is_excluded_context(line, match.start(), match.end()):
                continue
            if norm_path not in seen:
                seen.add(norm_path)
                claimed.append(norm_path)

    return claimed


def _path_exists_in_diff(claimed: str, actual_paths: set[str]) -> bool:
    if claimed in actual_paths:
        return True
    prefix = claimed.rstrip("/") + "/"
    return any(p.startswith(prefix) for p in actual_paths)


def check_diff_claims_consistency(body: str, entries: list[DiffEntry]) -> CheckResult:
    sections = parse_markdown_sections(body)
    matched_heading, diff_section = _match_required_section(sections, "变更与 Diff 核对")
    if matched_heading is None:
        return CheckResult(
            rule_id="diff-claims-consistency",
            title="防漏提交校验（PR 描述与实际 Diff 一致性）",
            passed=False,
            summary="缺少「变更与 Diff 核对」章节，无法核对改动路径",
            details=["请先补充 `## 变更与 Diff 核对` 章节并列出本次改动文件。"],
            remediation="在 `## 变更与 Diff 核对` 章节中明确列出本次实际变更文件清单。",
        )

    actual_paths: set[str] = set()
    for entry in entries:
        actual_paths.add(entry.path)
        if entry.old_path:
            actual_paths.add(entry.old_path)

    claimed_paths = extract_claimed_paths(diff_section)
    missing_in_diff = [p for p in claimed_paths if not _path_exists_in_diff(p, actual_paths)]

    if missing_in_diff:
        details = [f"宣称改动但实际 `git diff` 未包含：`{p}`" for p in missing_in_diff]
        return CheckResult(
            rule_id="diff-claims-consistency",
            title="防漏提交校验（PR 描述与实际 Diff 一致性）",
            passed=False,
            summary=f"发现 {len(missing_in_diff)} 个漏提交或描述失实路径",
            details=details,
            remediation=(
                "请检查是否遗漏 `git add` / `git commit` 上述文件；"
                "若该路径仅为背景说明或受保护未改动文件，请在同行明确标注“未修改 / 未触碰 / 保持不变 / 参考”。"
            ),
        )

    return CheckResult(
        rule_id="diff-claims-consistency",
        title="防漏提交校验（PR 描述与实际 Diff 一致性）",
        passed=True,
        summary=f"共核对 {len(claimed_paths)} 个宣称改动路径，全部与实际 Diff 一致",
    )


def evaluate_pr_gate(
    *,
    title: str,
    body: str,
    name_status_text: str,
    diff_text: str,
) -> GateReport:
    entries = parse_name_status(name_status_text)
    checks = [
        check_chinese_content(title, body),
        check_report_sections(body),
        check_placeholders(title, body),
        check_diff_compliance(entries, diff_text),
        check_diff_claims_consistency(body, entries),
    ]
    changed_files = [entry.path for entry in entries]
    return GateReport(title=title, checks=checks, changed_files=changed_files)


def render_markdown_report(report: GateReport) -> str:
    status_badge = "PASSED（全部门控校验通过）" if report.passed else "FAILED（门控拦截，请修复后重试）"
    lines: list[str] = [
        "## DotIsle PR 自动化门控审核报告",
        "",
        f"- **审核结论**: {status_badge}",
        f"- **PR 标题**: {report.title.strip() or '(空)'}",
        f"- **实际 Diff 文件数**: {len(report.changed_files)}",
        "",
        "| 规则编号 | 校验项 | 状态 | 摘要 |",
        "| --- | --- | --- | --- |",
    ]

    for check in report.checks:
        icon = "PASS" if check.passed else "FAIL"
        lines.append(f"| `{check.rule_id}` | {check.title} | {icon} | {check.summary} |")

    failed_checks = [c for c in report.checks if not c.passed]
    if failed_checks:
        lines.extend(["", "### 详细打回原因与修复指引", ""])
        for check in failed_checks:
            lines.append(f"#### {check.title} (`{check.rule_id}`)")
            for detail in check.details:
                lines.append(f"- {detail}")
            if check.remediation:
                lines.append(f"- **修复指引**: {check.remediation}")
            lines.append("")

    return "\n".join(lines).rstrip() + "\n"


def write_step_summary(summary_path: str | Path, markdown: str) -> None:
    target = Path(summary_path)
    target.parent.mkdir(parents=True, exist_ok=True)
    with target.open("a", encoding="utf-8") as fh:
        fh.write(markdown)
        if not markdown.endswith("\n"):
            fh.write("\n")


def _run_git(args: Iterable[str], cwd: Path) -> str:
    result = subprocess.run(
        ["git", *args],
        cwd=cwd,
        capture_output=True,
        text=True,
        encoding="utf-8",
        errors="replace",
        check=False,
    )
    if result.returncode != 0:
        raise RuntimeError(f"git {' '.join(args)} failed (code {result.returncode}): {result.stderr.strip()}")
    return result.stdout


def load_git_diff_data(
    *,
    repo_root: Path,
    base_ref: str | None,
    head_ref: str | None,
    name_status_file: str | None,
    diff_file: str | None,
) -> tuple[str, str]:
    name_status_text: str | None = None
    diff_text: str | None = None

    if name_status_file:
        name_status_text = Path(name_status_file).read_text(encoding="utf-8", errors="replace")
    if diff_file:
        diff_text = Path(diff_file).read_text(encoding="utf-8", errors="replace")

    if name_status_text is not None and diff_text is not None:
        return name_status_text, diff_text

    if base_ref:
        ref_range = f"{base_ref}...{head_ref or 'HEAD'}"
        if name_status_text is None:
            name_status_text = _run_git(["diff", "--name-status", ref_range], repo_root)
        if diff_text is None:
            diff_text = _run_git(["diff", "-U0", ref_range], repo_root)
        return name_status_text, diff_text

    # 默认回退：优先比较 main...HEAD；若为空则比较已暂存与工作区改动
    fallback_range = "main...HEAD"
    try:
        ns_candidate = _run_git(["diff", "--name-status", fallback_range], repo_root)
        if ns_candidate.strip():
            if name_status_text is None:
                name_status_text = ns_candidate
            if diff_text is None:
                diff_text = _run_git(["diff", "-U0", fallback_range], repo_root)
            return name_status_text, diff_text
    except RuntimeError:
        pass

    if name_status_text is None:
        staged = _run_git(["diff", "--cached", "--name-status"], repo_root)
        unstaged = _run_git(["diff", "--name-status"], repo_root)
        name_status_text = "\n".join(part for part in (staged.strip(), unstaged.strip()) if part)
    if diff_text is None:
        staged_diff = _run_git(["diff", "--cached", "-U0"], repo_root)
        unstaged_diff = _run_git(["diff", "-U0"], repo_root)
        diff_text = "\n".join(part for part in (staged_diff, unstaged_diff) if part)
    return name_status_text, diff_text


def load_event_payload(event_path: str | None) -> tuple[str, str, str | None, str | None]:
    if not event_path:
        return "", "", None, None
    path = Path(event_path)
    if not path.is_file():
        raise FileNotFoundError(f"GitHub event payload not found: {event_path}")
    payload = json.loads(path.read_text(encoding="utf-8"))
    pr = payload.get("pull_request") or {}
    title = str(pr.get("title") or "")
    body = str(pr.get("body") or "")
    base_ref = (pr.get("base") or {}).get("sha") or (pr.get("base") or {}).get("ref")
    head_ref = (pr.get("head") or {}).get("sha") or (pr.get("head") or {}).get("ref")
    return title, body, base_ref, head_ref


def build_arg_parser() -> argparse.ArgumentParser:
    parser = argparse.ArgumentParser(description="DotIsle 自动化 PR 门控审核引擎")
    parser.add_argument(
        "--event-path", default=os.environ.get("GITHUB_EVENT_PATH"), help="GitHub Actions event JSON 路径"
    )
    parser.add_argument("--title", default=None, help="PR 标题（覆盖 event JSON）")
    parser.add_argument("--body", default=None, help="PR 正文字符串（覆盖 event JSON）")
    parser.add_argument("--body-file", default=None, help="PR 正文 Markdown 文件路径（覆盖 --body 与 event JSON）")
    parser.add_argument("--base-ref", default=None, help="Git diff 基准 ref/SHA（如 origin/main）")
    parser.add_argument("--head-ref", default=None, help="Git diff 目标 ref/SHA（默认 HEAD）")
    parser.add_argument("--diff-file", default=None, help="预先导出的 unified diff 文件路径")
    parser.add_argument("--name-status-file", default=None, help="预先导出的 git diff --name-status 文件路径")
    parser.add_argument("--repo-root", default=str(REPO_ROOT), help="Git 仓库根目录")
    parser.add_argument(
        "--step-summary",
        default=os.environ.get("GITHUB_STEP_SUMMARY"),
        help="Markdown 审核摘要输出路径（默认读取 GITHUB_STEP_SUMMARY）",
    )
    parser.add_argument("--json-out", default=None, help="可选：输出结构化 JSON 审核结果路径")
    return parser


def main(argv: list[str] | None = None) -> int:
    parser = build_arg_parser()
    args = parser.parse_args(argv)

    ev_title, ev_body, ev_base, ev_head = load_event_payload(args.event_path)
    title = args.title if args.title is not None else (os.environ.get("PR_TITLE") or ev_title)

    if args.body_file:
        body = Path(args.body_file).read_text(encoding="utf-8")
    elif args.body is not None:
        body = args.body
    else:
        body = os.environ.get("PR_BODY") or ev_body

    base_ref = args.base_ref or ev_base
    head_ref = args.head_ref or ev_head

    name_status_text, diff_text = load_git_diff_data(
        repo_root=Path(args.repo_root),
        base_ref=base_ref,
        head_ref=head_ref,
        name_status_file=args.name_status_file,
        diff_file=args.diff_file,
    )

    report = evaluate_pr_gate(
        title=title,
        body=body,
        name_status_text=name_status_text,
        diff_text=diff_text,
    )
    markdown = render_markdown_report(report)
    sys.stdout.write(markdown)

    if args.step_summary:
        write_step_summary(args.step_summary, markdown)

    if args.json_out:
        out_path = Path(args.json_out)
        out_path.parent.mkdir(parents=True, exist_ok=True)
        payload = {
            "passed": report.passed,
            "title": report.title,
            "changed_files": report.changed_files,
            "checks": [
                {
                    "rule_id": c.rule_id,
                    "title": c.title,
                    "passed": c.passed,
                    "summary": c.summary,
                    "details": c.details,
                    "remediation": c.remediation,
                }
                for c in report.checks
            ],
        }
        out_path.write_text(json.dumps(payload, ensure_ascii=False, indent=2) + "\n", encoding="utf-8")

    return 0 if report.passed else 1


if __name__ == "__main__":
    raise SystemExit(main())
