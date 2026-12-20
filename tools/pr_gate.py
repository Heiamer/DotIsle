#!/usr/bin/env python3
"""DotIsle 自动化 PR 门控审核引擎（纯 Python 标准库，无第三方依赖）。

支持在 GitHub Actions `pull_request` 工作流或本地命令行下执行全套硬校验：
1. PR 标题与正文中文校验（标题 >= 4 汉字，正文 >= 80 汉字）；
2. 长篇中文测试报告 4 大必需章节结构与实质内容校验（每节 >= 30 非空白字符）；
3. 占位符与未完成标记零容忍（排除行内代码与围栏代码块后严格扫描）；
4. PR Diff 合规与红线硬阻断（非空 diff、受保护着色器、禁止新增/修改 Cpp/control-center/、
   禁止在新增行重新引入历史原生控制中心或 Yoga GUI 依赖）；
5. 防漏提交校验（核对「变更与 Diff 核对」章节中宣称改动的核心路径与实际 git diff 一致）；
6. 高危 C++ 代码模式静态扫描（仅扫描 `Cpp/` 非测试文件新增行，区分阻断级 `FAIL` 与告警级 `WARN`）；
7. 输出清晰 Markdown 审核报告并支持追加写入 GITHUB_STEP_SUMMARY。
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

CPP_TEST_DIR_RE = re.compile(r"^Cpp/[^/]+/tests/", re.IGNORECASE)
CPP_TEST_FILENAME_RE = re.compile(r"^.*test.*\.(?:cpp|cc|cxx|h|hh|hpp|hxx)$", re.IGNORECASE)
HUNK_HEADER_RE = re.compile(r"^@@\s+-\d+(?:,\d+)?\s+\+(\d+)(?:,\d+)?\s+@@")

CREATE_PROCESS_CALL_RE = re.compile(r"\bCreateProcess[WA]\s*\(")
INHERIT_HANDLES_TRUE_RE = re.compile(r"\bbInheritHandles\s*=\s*TRUE\b")
UNBOUNDED_C_STR_RE = re.compile(r"(?<!\.)(?<!->)\b(gets|sprintf|strcpy|strcat)\s*\(")
SNPRINTF_CALL_RE = re.compile(r"(?<!\.)(?<!->)\b((?:std::)?snprintf)\s*\(")
STD_THREAD_CTOR_RE = re.compile(r"\bstd::thread\b(?!\s*::)(?:\s+[A-Za-z_]\w*)?\s*(?:\((?!\s*\))|\{(?!\s*\}))")
TRY_KEYWORD_RE = re.compile(r"\btry\b")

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
    "scripts/",
    "licenses/",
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


@dataclass(frozen=True)
class _DiffHunkLine:
    line_no: int
    is_added: bool
    raw_content: str
    code_content: str


def _is_cpp_non_test_file(path: str | None) -> bool:
    """仅匹配 Cpp/ 目录下非测试文件（跳过 Cpp/*/tests/、*test*.cpp、*test*.h 等）。"""
    if not path:
        return False
    norm = normalize_repo_path(path)
    if not norm.startswith("Cpp/"):
        return False
    if CPP_TEST_DIR_RE.match(norm):
        return False
    filename = norm.rsplit("/", 1)[-1]
    if CPP_TEST_FILENAME_RE.match(filename):
        return False
    return True


def _strip_cpp_comments_and_strings(line: str) -> str:
    """移除单行 // 注释、行内 /* ... */ 注释，并将字符串/字符字面量内容置空，避免误报。"""
    out: list[str] = []
    i = 0
    n = len(line)
    in_string = False
    in_char = False
    escaped = False

    while i < n:
        ch = line[i]
        nxt = line[i + 1] if i + 1 < n else ""

        if in_string:
            if escaped:
                escaped = False
            elif ch == "\\":
                escaped = True
            elif ch == '"':
                in_string = False
                out.append('"')
            i += 1
            continue

        if in_char:
            if escaped:
                escaped = False
            elif ch == "\\":
                escaped = True
            elif ch == "'":
                in_char = False
                out.append("'")
            i += 1
            continue

        if ch == "/" and nxt == "/":
            break

        if ch == "/" and nxt == "*":
            end_idx = line.find("*/", i + 2)
            if end_idx == -1:
                break
            out.append(" ")
            i = end_idx + 2
            continue

        if ch == '"':
            in_string = True
            out.append('"')
            i += 1
            continue

        if ch == "'":
            in_char = True
            out.append("'")
            i += 1
            continue

        out.append(ch)
        i += 1

    return "".join(out)


def _parse_diff_hunks(diff_text: str) -> list[tuple[str, list[_DiffHunkLine]]]:
    """按文件与 hunk 解析 unified diff，保留目标文件行号及非删除行（新增行与上下文行）。"""
    hunks: list[tuple[str, list[_DiffHunkLine]]] = []
    current_file: str | None = None
    current_hunk: list[_DiffHunkLine] | None = None
    new_line_no = 0

    def _flush() -> None:
        nonlocal current_hunk
        if current_file and current_hunk:
            hunks.append((current_file, current_hunk))
        current_hunk = None

    for raw_line in diff_text.splitlines():
        if raw_line.startswith("diff --git "):
            _flush()
            current_file = None
            new_line_no = 0
            continue

        if raw_line.startswith("+++ "):
            _flush()
            target = raw_line[4:].strip()
            if target == "/dev/null":
                current_file = None
            elif target.startswith("b/"):
                current_file = normalize_repo_path(target[2:])
            else:
                current_file = normalize_repo_path(target)
            new_line_no = 0
            continue

        if raw_line.startswith("--- "):
            continue

        hunk_match = HUNK_HEADER_RE.match(raw_line)
        if hunk_match:
            _flush()
            new_line_no = int(hunk_match.group(1))
            current_hunk = []
            continue

        if current_file is None:
            continue

        if raw_line.startswith("+") and not raw_line.startswith("+++"):
            if current_hunk is None:
                current_hunk = []
                if new_line_no <= 0:
                    new_line_no = 1
            raw_content = raw_line[1:]
            stripped = raw_content.lstrip()
            code_content = "" if stripped.startswith("//") else _strip_cpp_comments_and_strings(raw_content)
            current_hunk.append(
                _DiffHunkLine(
                    line_no=new_line_no,
                    is_added=True,
                    raw_content=raw_content,
                    code_content=code_content,
                )
            )
            new_line_no += 1
        elif raw_line.startswith(" "):
            if current_hunk is None:
                current_hunk = []
                if new_line_no <= 0:
                    new_line_no = 1
            raw_content = raw_line[1:]
            stripped = raw_content.lstrip()
            code_content = "" if stripped.startswith("//") else _strip_cpp_comments_and_strings(raw_content)
            current_hunk.append(
                _DiffHunkLine(
                    line_no=new_line_no,
                    is_added=False,
                    raw_content=raw_content,
                    code_content=code_content,
                )
            )
            new_line_no += 1

    _flush()
    return hunks


def _extract_call_arguments(lines: list[_DiffHunkLine], start_idx: int, open_paren_col: int) -> list[str]:
    """从函数调用的 `(` 开始，跨 hunk 内后续行提取顶层参数列表（已去注释与字符串内容）。"""
    args: list[str] = []
    buf: list[str] = []
    depth = 0
    started = False

    max_idx = min(len(lines), start_idx + 16)
    for idx in range(start_idx, max_idx):
        code = lines[idx].code_content
        col_start = open_paren_col if idx == start_idx else 0
        for ch in code[col_start:]:
            if ch == "(":
                if not started:
                    started = True
                    depth = 1
                    continue
                depth += 1
                buf.append(ch)
            elif ch == ")":
                depth -= 1
                if depth == 0:
                    args.append("".join(buf).strip())
                    return args
                buf.append(ch)
            elif ch == "," and depth == 1:
                args.append("".join(buf).strip())
                buf = []
            elif started:
                buf.append(ch)
        if started:
            buf.append(" ")

    if buf:
        args.append("".join(buf).strip())
    return args


def _has_nearby_try_guard(lines: list[_DiffHunkLine], idx: int) -> bool:
    """检查 std::thread 构造行邻近上下文（前 2 行至后 10 行）是否包含 try 异常保护。"""
    window_start = max(0, idx - 2)
    window_end = min(len(lines), idx + 11)
    for pos in range(window_start, window_end):
        if TRY_KEYWORD_RE.search(lines[pos].code_content):
            return True
    return False


def check_high_risk_code_patterns(diff_text: str, *, strict: bool = False) -> CheckResult:
    """扫描 Cpp/ 非测试文件新增行中的高危 C++ 代码模式（区分阻断级 FAIL 与告警级 WARN）。"""
    blocking_hits: list[str] = []
    warning_hits: list[str] = []

    for file_path, hunk_lines in _parse_diff_hunks(diff_text):
        if not _is_cpp_non_test_file(file_path):
            continue

        for idx, entry in enumerate(hunk_lines):
            if not entry.is_added:
                continue

            code = entry.code_content
            if not code.strip():
                continue

            location = f"{file_path}:{entry.line_no}"

            # 1. 阻断级：CreateProcessW / CreateProcessA 显式传入 bInheritHandles = TRUE
            matched_create_process = False
            for match in CREATE_PROCESS_CALL_RE.finditer(code):
                open_paren_col = match.end() - 1
                call_args = _extract_call_arguments(hunk_lines, idx, open_paren_col)
                if any(arg == "TRUE" or bool(INHERIT_HANDLES_TRUE_RE.search(arg)) for arg in call_args):
                    matched_create_process = True
                    api_name = match.group(0).split("(")[0].strip()
                    blocking_hits.append(
                        f"[FAIL] `{location}` 命中 `{api_name}(..., bInheritHandles=TRUE)`："
                        "跨进程句柄继承存在句柄泄漏风险，请显式传入 `FALSE`（`/*bInheritHandles=*/FALSE`）。"
                    )

            if not matched_create_process and INHERIT_HANDLES_TRUE_RE.search(code):
                blocking_hits.append(
                    f"[FAIL] `{location}` 命中 `bInheritHandles = TRUE`："
                    "跨进程句柄继承存在句柄泄漏风险，请改为 `bInheritHandles = FALSE`。"
                )

            # 2. 阻断级：无边界不安全 C 字符串函数（gets / sprintf / strcpy / strcat）
            for match in UNBOUNDED_C_STR_RE.finditer(code):
                func_name = match.group(1)
                blocking_hits.append(
                    f"[FAIL] `{location}` 命中无边界不安全函数 `{func_name}(`："
                    "存在缓冲区溢出风险，请改用 `std::format`、`std::string` 或带边界检查的安全封装。"
                )

            # 3. 告警级：std::snprintf / snprintf(
            for match in SNPRINTF_CALL_RE.finditer(code):
                func_name = match.group(1)
                warning_hits.append(
                    f"[WARN] `{location}` 新增 `{func_name}(` 调用："
                    "请检查返回值是否发生截断（`ret < 0 || ret >= buf_size`），或优先使用 `std::format` / 安全字符串封装。"
                )

            # 4. 告警级：裸 std::thread 构造且邻近上下文未见 try 异常保护
            if STD_THREAD_CTOR_RE.search(code) and not _has_nearby_try_guard(hunk_lines, idx):
                warning_hits.append(
                    f"[WARN] `{location}` 新增裸 `std::thread` 构造且邻近上下文未见 `try` 异常保护："
                    "后台线程未捕获异常将触发 `std::terminate` 崩溃，请在线程入口内使用 `try { ... } catch (...)` 兜底。"
                )

    if blocking_hits:
        all_details = [*blocking_hits, *warning_hits]
        warn_suffix = f"，另检测到 {len(warning_hits)} 项 `[WARN]` 告警" if warning_hits else ""
        return CheckResult(
            rule_id="high-risk-code-patterns",
            title="高危 C++ 代码模式静态扫描",
            passed=False,
            summary=f"命中 {len(blocking_hits)} 项阻断级高危模式{warn_suffix}",
            details=all_details,
            remediation=(
                "请修复全部 `[FAIL]` 阻断项：将 `CreateProcessW`/`CreateProcessA` 的 `bInheritHandles` 设为 `FALSE`，"
                "并将 `gets`/`sprintf`/`strcpy`/`strcat` 替换为 `std::format`、`std::string` 或有界安全封装。"
            ),
        )

    if warning_hits:
        if strict:
            return CheckResult(
                rule_id="high-risk-code-patterns",
                title="高危 C++ 代码模式静态扫描",
                passed=False,
                summary=f"严格模式已开启：命中 {len(warning_hits)} 项 `[WARN]` 高危模式并升级为阻断",
                details=warning_hits,
                remediation=(
                    "当前启用了 `--strict-high-risk-patterns`，请检查 `snprintf` 截断返回值或改用 `std::format`，"
                    "并为新增 `std::thread` 线程体补充 `try { ... } catch (...)` 异常兜底。"
                ),
            )
        return CheckResult(
            rule_id="high-risk-code-patterns",
            title="高危 C++ 代码模式静态扫描",
            passed=True,
            summary=f"[WARN] 检测到 {len(warning_hits)} 项高危告警（默认不阻塞合入，可用 --strict-high-risk-patterns 升级拦截）",
            details=warning_hits,
            remediation=(
                "建议检查 `snprintf` 返回值截断或优先改用 `std::format`，"
                "并在新增 `std::thread` 线程体中补充 `try { ... } catch (...)` 异常兜底。"
            ),
        )

    return CheckResult(
        rule_id="high-risk-code-patterns",
        title="高危 C++ 代码模式静态扫描",
        passed=True,
        summary="未在 Cpp/ 非测试文件新增行中检测到高危代码模式",
    )


PROTECTED_GATE_PATHS: frozenset[str] = frozenset(
    {
        ".github/CODEOWNERS",
        "GATE.md",
        "tools/pr_gate.py",
        "tools/gate.py",
        "scripts/gate.ps1",
    }
)
PROTECTED_GATE_PREFIXES: tuple[str, ...] = (".github/workflows/",)

PYTHON_WEAKENING_PATTERNS: tuple[tuple[str, re.Pattern[str]], ...] = (
    ("@unittest.skip", re.compile(r"@unittest\.skip\b")),
    ("@unittest.skipIf", re.compile(r"@unittest\.skipIf\b")),
    ("@unittest.skipUnless", re.compile(r"@unittest\.skipUnless\b")),
    ("skipTest(", re.compile(r"\bskipTest\s*\(")),
    ("@pytest.mark.skip", re.compile(r"@pytest\.mark\.skip\b")),
    ("@pytest.mark.xfail", re.compile(r"@pytest\.mark\.xfail\b")),
)

GO_WEAKENING_PATTERNS: tuple[tuple[str, re.Pattern[str]], ...] = (
    ("t.Skip(", re.compile(r"\bt\.Skip\s*\(")),
    ("t.Skipf(", re.compile(r"\bt\.Skipf\s*\(")),
    ("t.SkipNow(", re.compile(r"\bt\.SkipNow\s*\(")),
)

CPP_WEAKENING_PATTERNS: tuple[tuple[str, re.Pattern[str]], ...] = (
    ("GTEST_SKIP", re.compile(r"\bGTEST_SKIP\b")),
    ("SKIP_RETURN_CODE", re.compile(r"\bSKIP_RETURN_CODE\b")),
)

CI_CONTINUE_ON_ERROR_RE = re.compile(r"continue-on-error\s*:\s*true\b", re.IGNORECASE)
CI_COMMENTED_GATE_CMD_RE = re.compile(
    r"^\s*#.*\b(ctest|go\s+test|unittest|gate\.py|qa_full_e2e_gate\.py)\b",
    re.IGNORECASE,
)
CI_GATE_CMD_TOKENS: tuple[tuple[str, re.Pattern[str]], ...] = (
    ("ctest", re.compile(r"\bctest\b", re.IGNORECASE)),
    ("go test", re.compile(r"\bgo\s+test\b", re.IGNORECASE)),
    ("unittest", re.compile(r"\bunittest\b", re.IGNORECASE)),
    ("gate.py", re.compile(r"\bgate\.py\b", re.IGNORECASE)),
    ("qa_full_e2e_gate.py", re.compile(r"\bqa_full_e2e_gate\.py\b", re.IGNORECASE)),
)


def _is_protected_gate_file(path: str) -> bool:
    norm = normalize_repo_path(path)
    if norm in PROTECTED_GATE_PATHS:
        return True
    return any(norm.startswith(prefix) for prefix in PROTECTED_GATE_PREFIXES)


def _is_test_file_for_deletion_guard(path: str) -> bool:
    norm = normalize_repo_path(path)
    filename = norm.rsplit("/", 1)[-1]
    if norm.startswith(("tests/", "sdk/python/tests/", "Cpp/island-core/tests/")):
        return True
    if filename.endswith(("_test.go", "_test.cpp", "_test.cc", "_test.py")):
        return True
    if filename.startswith("test_") and filename.endswith(".py"):
        return True
    return False


def _is_python_test_or_gate_file(path: str) -> bool:
    norm = normalize_repo_path(path)
    filename = norm.rsplit("/", 1)[-1]
    if not filename.endswith(".py"):
        return False
    if norm == "tools/pr_gate.py":
        return False
    return (
        norm.startswith(("tests/", "sdk/python/tests/", "e2e/"))
        or filename.startswith("test_")
        or filename.endswith("_test.py")
    )


def _is_go_test_file(path: str) -> bool:
    return normalize_repo_path(path).endswith("_test.go")


def _is_cpp_test_or_cmake_file(path: str) -> bool:
    norm = normalize_repo_path(path)
    filename = norm.rsplit("/", 1)[-1]
    if filename == "CMakeLists.txt":
        return True
    if CPP_TEST_DIR_RE.match(norm):
        return True
    return bool(CPP_TEST_FILENAME_RE.match(filename))


def _is_workflow_file(path: str) -> bool:
    norm = normalize_repo_path(path)
    return norm.startswith(".github/workflows/") and norm.endswith((".yml", ".yaml"))


def _strip_python_strings_and_comments(line: str) -> str:
    """将 Python 字符串字面量内容置空并移除 # 注释，用于对 tests/test_pr_gate.py 做精准豁免。"""
    out: list[str] = []
    i = 0
    n = len(line)
    quote: str | None = None
    escaped = False

    while i < n:
        ch = line[i]
        if quote is not None:
            if escaped:
                escaped = False
            elif ch == "\\":
                escaped = True
            elif ch == quote:
                quote = None
                out.append(ch)
            i += 1
            continue
        if ch == "#":
            break
        if ch in ("'", '"'):
            quote = ch
            out.append(ch)
            i += 1
            continue
        out.append(ch)
        i += 1
    return "".join(out)


def check_protected_files_and_no_weakening(entries: list[DiffEntry], diff_text: str) -> CheckResult:
    """受保护文件变更标注与防测试削弱硬守卫。

    - 测试削弱模式（skip/xfail/continue-on-error/移除或注释 CI 测试命令）与删除测试文件：一律 FAIL 硬阻断；
    - 触及受保护门禁/CI 文件：明确输出 `PROTECTED_FILES_TOUCHED` 审查标记（由人工审核，禁止自动合入）。
    """
    blocking_violations: list[str] = []
    protected_touched: list[str] = []
    seen_protected: set[str] = set()

    for entry in entries:
        touched_paths = [entry.path]
        if entry.old_path:
            touched_paths.append(entry.old_path)
        for p in touched_paths:
            if _is_protected_gate_file(p) and p not in seen_protected:
                seen_protected.add(p)
                protected_touched.append(p)

        if entry.status_code == "D" and _is_test_file_for_deletion_guard(entry.path):
            blocking_violations.append(
                f"[FAIL] 禁止删除现有测试文件：`{entry.path}`（如需清理废弃测试，必须经人工专项审批）。"
            )

    current_file: str | None = None
    workflow_removed_lines: dict[str, list[tuple[int, str]]] = {}
    workflow_added_lines: dict[str, list[str]] = {}

    for line_no, raw_line in enumerate(diff_text.splitlines(), start=1):
        if raw_line.startswith("diff --git "):
            current_file = None
            continue
        if raw_line.startswith("+++ "):
            target = raw_line[4:].strip()
            if target == "/dev/null":
                current_file = None
            elif target.startswith("b/"):
                current_file = normalize_repo_path(target[2:])
            else:
                current_file = normalize_repo_path(target)
            continue
        if raw_line.startswith("--- "):
            continue
        if current_file is None:
            continue

        if raw_line.startswith("-") and not raw_line.startswith("---"):
            if _is_workflow_file(current_file):
                workflow_removed_lines.setdefault(current_file, []).append((line_no, raw_line[1:]))
            continue

        if not raw_line.startswith("+") or raw_line.startswith("+++"):
            continue

        added = raw_line[1:]

        if _is_workflow_file(current_file):
            workflow_added_lines.setdefault(current_file, []).append(added)
            if CI_CONTINUE_ON_ERROR_RE.search(added):
                blocking_violations.append(
                    f"[FAIL] CI 工作流禁止新增 `continue-on-error: true`：{current_file}（diff 第 {line_no} 行）：`{added.strip()[:100]}`"
                )
            comment_match = CI_COMMENTED_GATE_CMD_RE.search(added)
            if comment_match:
                blocking_violations.append(
                    f"[FAIL] CI 工作流禁止注释门禁/测试命令 `{comment_match.group(1)}`：{current_file}（diff 第 {line_no} 行）：`{added.strip()[:100]}`"
                )
            continue

        if _is_python_test_or_gate_file(current_file):
            scan_line = _strip_python_strings_and_comments(added) if current_file == "tests/test_pr_gate.py" else added
            if not scan_line.lstrip().startswith("#"):
                for label, pattern in PYTHON_WEAKENING_PATTERNS:
                    if pattern.search(scan_line):
                        blocking_violations.append(
                            f"[FAIL] Python 测试禁止新增削弱模式 `{label}`：{current_file}（diff 第 {line_no} 行）：`{added.strip()[:100]}`"
                        )
            continue

        if _is_go_test_file(current_file):
            stripped_go = added.lstrip()
            if not stripped_go.startswith("//"):
                for label, pattern in GO_WEAKENING_PATTERNS:
                    if pattern.search(added):
                        blocking_violations.append(
                            f"[FAIL] Go 测试禁止新增削弱模式 `{label}`：{current_file}（diff 第 {line_no} 行）：`{added.strip()[:100]}`"
                        )
            continue

        if _is_cpp_test_or_cmake_file(current_file):
            stripped_cpp = added.lstrip()
            if not stripped_cpp.startswith(("//", "#")):
                for label, pattern in CPP_WEAKENING_PATTERNS:
                    if pattern.search(added):
                        blocking_violations.append(
                            f"[FAIL] C++ 测试/CMake 禁止新增削弱模式 `{label}`：{current_file}（diff 第 {line_no} 行）：`{added.strip()[:100]}`"
                        )

    # 检查 CI workflow 中是否移除了核心测试/门禁命令且未在同一文件中保留或升级为统一门禁 tools/gate.py
    for wf_path, removed_items in workflow_removed_lines.items():
        added_joined = "\n".join(workflow_added_lines.get(wf_path, []))
        for line_no, rem_content in removed_items:
            if rem_content.lstrip().startswith("#"):
                continue
            for token_label, token_re in CI_GATE_CMD_TOKENS:
                if not token_re.search(rem_content):
                    continue
                still_present = bool(token_re.search(added_joined))
                upgraded_to_unified_gate = token_label == "qa_full_e2e_gate.py" and bool(
                    re.search(r"\btools/gate\.py\b", added_joined, re.IGNORECASE)
                )
                if not still_present and not upgraded_to_unified_gate:
                    blocking_violations.append(
                        f"[FAIL] CI 工作流移除了关键测试/门禁命令 `{token_label}`：{wf_path}（diff 第 {line_no} 行）：`{rem_content.strip()[:100]}`"
                    )

    protected_details = [f"[PROTECTED_FILES_TOUCHED] `{p}`" for p in sorted(protected_touched)]

    if blocking_violations:
        return CheckResult(
            rule_id="protected-files-and-no-weakening",
            title="受保护文件变更标注与防测试削弱硬守卫",
            passed=False,
            summary=f"命中 {len(blocking_violations)} 项测试削弱或删测试违规",
            details=[*blocking_violations, *protected_details],
            remediation=(
                "严禁通过 skip/xfail/GTEST_SKIP/t.Skip/continue-on-error 或删除/注释测试来绕过门禁；"
                "请恢复被删除或被削弱的测试与 CI 检查后重新提交。"
            ),
        )

    if protected_touched:
        return CheckResult(
            rule_id="protected-files-and-no-weakening",
            title="受保护文件变更标注与防测试削弱硬守卫",
            passed=True,
            summary=f"[PROTECTED_FILES_TOUCHED] 触及 {len(protected_touched)} 个受保护门禁/CI 文件（必须人工审核，禁止自动合入）",
            details=protected_details,
            remediation="本 PR 修改了受保护的门禁/CI/CODEOWNERS/GATE.md 文件，已触发人工审阅标记，严禁自动合入。",
        )

    return CheckResult(
        rule_id="protected-files-and-no-weakening",
        title="受保护文件变更标注与防测试削弱硬守卫",
        passed=True,
        summary="未检测到测试削弱、测试文件删除或受保护门禁文件变更",
    )


def evaluate_pr_gate(
    *,
    title: str,
    body: str,
    name_status_text: str,
    diff_text: str,
    strict_high_risk_patterns: bool = False,
) -> GateReport:
    entries = parse_name_status(name_status_text)
    checks = [
        check_chinese_content(title, body),
        check_report_sections(body),
        check_placeholders(title, body),
        check_diff_compliance(entries, diff_text),
        check_diff_claims_consistency(body, entries),
        check_high_risk_code_patterns(diff_text, strict=strict_high_risk_patterns),
        check_protected_files_and_no_weakening(entries, diff_text),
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
        if not check.passed:
            icon = "FAIL"
        elif check.details:
            icon = "PASS (WARN)"
        else:
            icon = "PASS"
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

    warn_checks = [c for c in report.checks if c.passed and c.details]
    if warn_checks:
        lines.extend(["", "### 告警提示与优化建议（不阻塞合入）", ""])
        for check in warn_checks:
            lines.append(f"#### {check.title} (`{check.rule_id}`)")
            for detail in check.details:
                lines.append(f"- {detail}")
            if check.remediation:
                lines.append(f"- **建议指引**: {check.remediation}")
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
    parser.add_argument(
        "--strict-high-risk-patterns",
        action="store_true",
        default=False,
        help="将高危 C++ 代码模式扫描中的告警级（WARN）命中升级为阻断级（FAIL）",
    )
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
        strict_high_risk_patterns=args.strict_high_risk_patterns,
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
