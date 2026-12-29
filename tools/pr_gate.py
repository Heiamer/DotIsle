#!/usr/bin/env python3
"""DotIsle PR 门禁校验脚本（UTF-8 兼容，支持 CI 与本地 CLI 模式）。

核心校验维度：
1. 中文标题与结构化测试报告完整性校验（拒绝英文标题、缺失章节、占位符、伪造声明与缺失真实 CI 运行链接）；
2. Diff 与 PR 描述一致性校验（防止局部提交漏传或静默越界改动，覆盖根目录文件与 validation/）；
3. 零偷懒与伪降级静态扫描（拦截 fallbackNowSec、假 active 兜底、build/tests/e2e 验证脚本静默跳过与强杀进程等）；
4. 红线路径、关键工作流/门禁文件防静默篡改、着色器锁、禁止功能关键词（代码/配置行不受否定词豁免）、过时架构引用与严禁自动合并检查。
"""

from __future__ import annotations

import argparse
import ast
import json
import os
import re
import subprocess
import sys
from dataclasses import dataclass, field
from pathlib import Path
from typing import Any

TOOLS_DIR = Path(__file__).resolve().parent
if str(TOOLS_DIR) not in sys.path:
    sys.path.insert(0, str(TOOLS_DIR))

from verification_contract import (
    configure_utf8_io,
    load_verification_contract,
    verify_crystal_shader,
)

configure_utf8_io()

VERIFICATION_CONTRACT = load_verification_contract()
CRYSTAL_SHADER_PATH = VERIFICATION_CONTRACT.crystal_shader_path
CRYSTAL_SHADER_SHA256 = VERIFICATION_CONTRACT.crystal_shader_sha256

# 门禁脚本自身及其单测文件包含规则字面量，仅跳过字面量正则自触发扫描，仍受受保护路径、着色器锁、Diff 一致性等全部规则约束
GATE_RULE_SELF_FILES = {
    "tools/pr_gate.py",
    "tests/test_pr_gate.py",
}

# 受保护的关键治理 / 工作流 / 门禁红线文件：修改时必须在「变更文件与模块」中精确列出完整路径
PROTECTED_GOVERNANCE_EXACT_FILES = {
    ".pre-commit-config.yaml",
    "ruff.toml",
    "tools/pr_gate.py",
    "tools/local_check.py",
    "tools/generate_package_manifests.py",
    "tools/check_release_workflows.py",
    "tools/verification_contract.py",
    "tools/verification_contract.json",
}
PROTECTED_GOVERNANCE_PREFIXES = (
    ".github/workflows/",
    "tools/ci-templates/",
)
WORKFLOW_TEMPLATE_SYNC_PAIRS = (
    (".github/workflows/ci.yml", "tools/ci-templates/ci.yml"),
    (".github/workflows/pr-gate.yml", "tools/ci-templates/pr-gate.yml"),
)
PR_GATE_WORKFLOW_FILES = {
    ".github/workflows/pr-gate.yml",
    "tools/ci-templates/pr-gate.yml",
}
WORKFLOW_SCAN_PREFIXES = (
    ".github/workflows/",
    "tools/ci-templates/",
)
WORKFLOW_BYPASS_PATTERNS: list[tuple[str, re.Pattern[str]]] = [
    (
        "CI/发布/PR 门禁工作流禁止设置 continue-on-error: true",
        re.compile(r"continue-on-error\s*:\s*(?:true\b|\$\{\{[^}\n]*\btrue\b[^}\n]*\}\})", re.IGNORECASE),
    ),
    (
        "CI/发布/PR 门禁工作流禁止使用 if: false 禁用校验",
        re.compile(r"^\s*if\s*:\s*(?:false\b|\$\{\{[^}\n]*\bfalse\b[^}\n]*\}\})", re.IGNORECASE),
    ),
    (
        "CI/发布/PR 门禁工作流禁止通过 || true 或强制 exit 0 掩盖失败",
        re.compile(r"\|\|\s*true\b|(?:^|[;&|])\s*exit\s+0\b", re.IGNORECASE),
    ),
    (
        "CI/发布/PR 门禁工作流禁止在 PowerShell 中直接覆写 $LASTEXITCODE 掩盖失败",
        re.compile(
            r"\$(?:(?:global|script|local|private)\s*:\s*)?LASTEXITCODE\s*=|\b(?:Set-Variable|sv)\b[^\n]*\bLASTEXITCODE\b",
            re.IGNORECASE,
        ),
    ),
]
# 兼容外部单测与旧引用别名
PR_GATE_BYPASS_PATTERNS = WORKFLOW_BYPASS_PATTERNS

CODE_EXTENSIONS = {".c", ".cc", ".cpp", ".cxx", ".h", ".hh", ".hpp", ".go", ".py"}
DOC_EXTENSIONS = {".md", ".txt"}
TEXT_SCAN_EXTENSIONS = CODE_EXTENSIONS | DOC_EXTENSIONS | {".yml", ".yaml", ".json", ".ps1", ".cmd"}

ROOT_FILE_EXTENSIONS = {
    ".md",
    ".txt",
    ".json",
    ".toml",
    ".yaml",
    ".yml",
    ".ini",
    ".cfg",
    ".py",
    ".sh",
    ".ps1",
    ".cmd",
    ".bat",
    ".iss",
    ".cjs",
    ".mjs",
}
ROOT_FILE_EXACT_NAMES = {"LICENSE", "Makefile", "Dockerfile"}

# 仓库真实顶级模块映射
KNOWN_MODULE_PREFIXES = (
    "Cpp/island-core",
    "Go/settings-center",
    "tools",
    "tests",
    "build",
    "docs",
    "Assets",
    "sdk",
    "examples",
    "e2e",
    "packaging",
    "release-notes",
    "validation",
    "licenses",
    ".github",
)

# 必备 PR 正文章节（与 .github/PULL_REQUEST_TEMPLATE.md 对齐）
REQUIRED_SECTION_PATTERNS: list[tuple[str, re.Pattern[str]]] = [
    ("变更摘要", re.compile(r"^#{1,3}\s*(变更摘要|变更说明)", re.MULTILINE)),
    ("变更文件与模块", re.compile(r"^#{1,3}\s*(变更文件与模块|涉及文件与模块|修改文件)", re.MULTILINE)),
    ("测试报告", re.compile(r"^#{1,3}\s*测试报告", re.MULTILINE)),
    ("测试环境与执行命令", re.compile(r"(测试环境与执行命令|测试环境|执行命令)")),
    ("覆盖矩阵", re.compile(r"(覆盖矩阵|测试矩阵)")),
    ("逐项用例结果与通过/失败统计", re.compile(r"(逐项用例结果|通过/失败统计|统计汇总)")),
    ("边界与异常状态验证", re.compile(r"(边界与异常状态验证|边界情况|异常状态)")),
    ("CI 与实机验证状态", re.compile(r"(CI\s*与实机验证|CI\s*验证|GitHub Actions|CI\s*链接)")),
    ("门禁自检清单", re.compile(r"^#{1,3}\s*门禁自检清单", re.MULTILINE)),
]

# 拒绝的空洞/占位符/伪造测试声明模式
PLACEHOLDER_PATTERNS: list[tuple[str, re.Pattern[str]]] = [
    ("未填写占位符 TODO/TBD/FIXME", re.compile(r"\b(TODO|TBD|FIXME|XXX)\b", re.IGNORECASE)),
    ("中文占位符 待补充/待填写/暂略/无测试/未运行", re.compile(r"(待补充|待填写|暂略|无测试|未运行|未执行测试|跳过所有测试)")),
    ("示例占位链接", re.compile(r"https?://(example\.com|placeholder\.invalid)", re.IGNORECASE)),
    ("伪造统计占位（通过 X 项）", re.compile(r"通过\s*[Xx?？]\s*项|总计\s*[Xx?？]\s*项")),
]

# 真实 GitHub Actions 运行链接校验与 CI 占位文本拦截（不受否定词豁免）
GITHUB_ACTIONS_RUN_URL_RE = re.compile(
    r"https://github\.com/[A-Za-z0-9_.-]+/[A-Za-z0-9_.-]+/actions/runs/\d{6,}(?:/job/\d+)?(?:/|\b)"
)
CI_PLACEHOLDER_PATTERNS: list[tuple[str, re.Pattern[str]]] = [
    ("CI 链接占位文本（待 PR 触发/打开后运行）", re.compile(r"(待\s*PR\s*(触发|打开|创建)|将在\s*PR\s*(打开|提交|触发)后|待核对.*运行链接|CI\s*链接待补)")),
    (
        "伪造或未填写的 GitHub Actions 运行链接",
        re.compile(r"github\.com/[^\s)]+/actions/runs/(?:<[^>]+>|TBD|TODO|XXX|xxx|0{6,}|12345\b)", re.IGNORECASE),
    ),
]

# 零偷懒 / 伪降级静态扫描规则（仅扫描变更文件的“新增行”）
FAKE_DEGRADATION_RULES: list[tuple[str, re.Pattern[str], set[str] | None]] = [
    ("疑似伪降级时间兜底 fallbackNowSec", re.compile(r"\bfallbackNowSec\b"), CODE_EXTENSIONS),
    (
        "疑似假 active 兜底（未校验真实状态）",
        re.compile(r"\b(fakeActive|dummyActive|mockActive)\b|isActive\s*=\s*true\s*//\s*fallback", re.IGNORECASE),
        CODE_EXTENSIONS,
    ),
    (
        "疑似假成功兜底（mockSuccess / fakePass）",
        re.compile(r"\b(mockSuccess|fakePass|softPass)\b", re.IGNORECASE),
        CODE_EXTENSIONS,
    ),
]

E2E_LAZINESS_RULES: list[tuple[str, re.Pattern[str]]] = [
    ("E2E/验证脚本中使用 ignore_errors=True 掩盖资源泄漏或清理失败", re.compile(r"ignore_errors\s*=\s*True")),
    (
        "E2E/验证脚本中盲目强杀进程（taskkill /F）掩盖退出崩溃",
        re.compile(r"taskkill\b[^\n]*(?:/F\b|-F\b)", re.IGNORECASE),
    ),
    (
        "E2E/验证脚本中强杀进程（Stop-Process -Force / SIGKILL）掩盖退出崩溃",
        re.compile(r"Stop-Process\b[^\n]*-Force\b|signal\.SIGKILL\b", re.IGNORECASE),
    ),
    (
        "E2E/验证脚本中静默跳过校验（skipped / pytest.skip / skipTest / @unittest.skip）",
        re.compile(r"""["']skipped["']\s*:|\bpytest\.skip\s*\(|\bskipTest\s*\(|@unittest\.skip\b"""),
    ),
]

SILENT_EXCEPT_LABEL = "E2E/验证脚本中无条件静默吞掉异常（except ...: pass/continue/...）"

# 禁止功能关键词（红线功能）
FORBIDDEN_FEATURE_RULES: list[tuple[str, re.Pattern[str]]] = [
    ("禁止功能: Brightness HUD / 亮度浮窗", re.compile(r"brightness\s*hud|亮度浮窗|亮度\s*HUD", re.IGNORECASE)),
    (
        "禁止功能: Per-App Volume Mixer / 单应用音量混音器",
        re.compile(r"per[\s-]*app\s*volume\s*mixer|单应用音量混音器|应用音量混合器", re.IGNORECASE),
    ),
    ("禁止功能: 隐私隐藏 / Privacy Hide / Boss Key", re.compile(r"隐私隐藏|privacy\s*hide|boss\s*key", re.IGNORECASE)),
    (
        "禁止功能: 摄像头/麦克风占用检测",
        re.compile(
            r"(摄像头|麦克风)\s*占用检测|camera\s*/\s*mic\s*privacy|camera\s*occupancy|microphone\s*occupancy",
            re.IGNORECASE,
        ),
    ),
]

# 已删除架构过时引用（使用片段拼接避免误伤自身 grep，逻辑完全等价）
_OBSOLETE_CC = "Cpp/" + "control-center"
_OBSOLETE_COUI = "co" + "ui"
OBSOLETE_ARCH_RULES: list[tuple[str, re.Pattern[str]]] = [
    (f"过时架构引用: {_OBSOLETE_CC}", re.compile(re.escape(_OBSOLETE_CC), re.IGNORECASE)),
    (f"过时架构引用: {_OBSOLETE_COUI}", re.compile(rf"\b{re.escape(_OBSOLETE_COUI)}\b", re.IGNORECASE)),
]

# 严禁自动合并规则
AUTO_MERGE_PATTERNS: list[tuple[str, re.Pattern[str]]] = [
    ("严禁添加 auto-merge workflow 或自动合并命令", re.compile(r"gh\s+pr\s+merge\s+[^\n]*--auto", re.IGNORECASE)),
    ("严禁调用 enablePullRequestAutoMerge", re.compile(r"enablePullRequestAutoMerge", re.IGNORECASE)),
    ("严禁创建 auto-merge workflow 文件", re.compile(r"auto-merge[^\s]*\.ya?ml", re.IGNORECASE)),
]

CJK_RE = re.compile(r"[\u4e00-\u9fff]")
PASS_COUNT_RE = re.compile(r"(通过\s*\d+\s*项|PASS\s*[=:]\s*\d+|\d+\s*passed|通过[：:]\s*\d+)", re.IGNORECASE)
FAIL_COUNT_RE = re.compile(r"(失败\s*\d+\s*项|FAIL\s*[=:]\s*\d+|\d+\s*failed|失败[：:]\s*\d+)", re.IGNORECASE)
NEGATIVE_DOC_PREFIX_RE = re.compile(r"(禁止|严禁|不得|不包含|拦截|清除|剔除|未引入|无\s*auto-merge|NO\s+AUTO-MERGE)")


@dataclass
class CheckResult:
    name: str
    passed: bool
    details: list[str] = field(default_factory=list)


@dataclass
class GateReport:
    passed: bool
    checks: list[CheckResult] = field(default_factory=list)
    changed_files: list[str] = field(default_factory=list)

    def to_dict(self) -> dict[str, Any]:
        return {
            "passed": self.passed,
            "changed_files": self.changed_files,
            "summary": {
                "total": len(self.checks),
                "passed": sum(1 for c in self.checks if c.passed),
                "failed": sum(1 for c in self.checks if not c.passed),
            },
            "checks": [
                {"name": c.name, "passed": c.passed, "details": c.details}
                for c in self.checks
            ],
        }


def normalize_path(path: str) -> str:
    cleaned = path.strip().strip("`'\"()[]<>,;:").rstrip(".")
    cleaned = cleaned.replace("\\", "/")
    return cleaned.removeprefix("./")


def module_of(path: str) -> str:
    norm = normalize_path(path)
    for prefix in KNOWN_MODULE_PREFIXES:
        if norm == prefix or norm.startswith(prefix + "/"):
            return prefix
    if "/" in norm:
        return norm.split("/", 1)[0]
    return norm


def is_protected_governance_file(path: str) -> bool:
    norm = normalize_path(path)
    if norm in PROTECTED_GOVERNANCE_EXACT_FILES:
        return True
    return any(norm.startswith(prefix) for prefix in PROTECTED_GOVERNANCE_PREFIXES)


def is_workflow_file(path: str) -> bool:
    norm = normalize_path(path)
    suffix = Path(norm).suffix.lower()
    if suffix not in {".yml", ".yaml"}:
        return False
    return any(norm.startswith(prefix) for prefix in WORKFLOW_SCAN_PREFIXES)


def _strip_py_comment(line: str) -> str:
    in_single = False
    in_double = False
    escaped = False
    for idx, ch in enumerate(line):
        if escaped:
            escaped = False
            continue
        if ch == "\\" and (in_single or in_double):
            escaped = True
            continue
        if ch == "'" and not in_double:
            in_single = not in_single
        elif ch == '"' and not in_single:
            in_double = not in_double
        elif ch == "#" and not in_single and not in_double:
            return line[:idx]
    return line


def _is_silent_stmt_text(stmt: str) -> bool:
    parts = [p.strip() for p in _strip_py_comment(stmt).split(";") if p.strip()]
    return bool(parts) and all(p in {"pass", "continue", "..."} for p in parts)


def _is_silent_except_ast_body(body: list[ast.stmt]) -> bool:
    if not body:
        return False
    for node in body:
        if isinstance(node, (ast.Pass, ast.Continue)):
            continue
        if isinstance(node, ast.Expr) and isinstance(node.value, ast.Constant) and node.value.value is Ellipsis:
            continue
        return False
    return True


def _find_silent_except_handlers_via_ast(
    source_text: str,
    added_line_nos: set[int],
) -> list[tuple[int, str]] | None:
    try:
        tree = ast.parse(source_text)
    except SyntaxError:
        return None
    source_lines = source_text.splitlines()
    hits: list[tuple[int, str]] = []
    for node in ast.walk(tree):
        if not isinstance(node, ast.ExceptHandler):
            continue
        if not _is_silent_except_ast_body(node.body):
            continue
        start_line = node.lineno
        end_line = node.end_lineno or start_line
        if any(ln in added_line_nos for ln in range(start_line, end_line + 1)):
            snippet = source_lines[start_line - 1].strip() if 1 <= start_line <= len(source_lines) else "except:"
            hits.append((start_line, snippet))
    hits.sort(key=lambda item: item[0])
    return hits


def _find_silent_except_handlers_from_added_lines(
    lines: list[tuple[int, str]],
) -> list[tuple[int, str]]:
    """多行状态机：在仅提供 unified diff 新增行时精确识别单行与多行静默吞异常。"""
    hits: list[tuple[int, str]] = []
    ordered = sorted(lines, key=lambda item: item[0])

    # 状态 1: 正在拼接跨行的 except (...) 头部
    header_start_line: int | None = None
    header_indent = 0
    header_snippet = ""
    header_last_line = -1

    # 状态 2: 已进入 except ...: 块体，收集缩进更深的语句
    pending_line: int | None = None
    pending_indent = 0
    pending_snippet = ""
    pending_last_line = -1
    pending_body: list[str] = []

    def flush_pending() -> None:
        nonlocal pending_line, pending_indent, pending_snippet, pending_last_line, pending_body
        if pending_line is not None and pending_body and all(_is_silent_stmt_text(s) for s in pending_body):
            hits.append((pending_line, pending_snippet))
        pending_line = None
        pending_indent = 0
        pending_snippet = ""
        pending_last_line = -1
        pending_body = []

    for line_no, raw_text in ordered:
        expanded = raw_text.expandtabs(4)
        code = _strip_py_comment(expanded)
        stripped = code.strip()
        indent = len(expanded) - len(expanded.lstrip(" "))

        if header_start_line is not None:
            if line_no > header_last_line + 1:
                header_start_line = None
            else:
                header_last_line = line_no
                if ":" in stripped:
                    _, after_colon = stripped.rsplit(":", 1)
                    after_clean = after_colon.strip()
                    if after_clean:
                        if _is_silent_stmt_text(after_clean):
                            hits.append((header_start_line, header_snippet))
                    else:
                        pending_line = header_start_line
                        pending_indent = header_indent
                        pending_snippet = header_snippet
                        pending_last_line = line_no
                        pending_body = []
                    header_start_line = None
                continue

        if pending_line is not None:
            if line_no > pending_last_line + 1:
                flush_pending()
            elif not stripped:
                pending_last_line = line_no
                continue
            elif indent > pending_indent:
                pending_body.append(stripped)
                pending_last_line = line_no
                continue
            else:
                flush_pending()

        if not stripped:
            continue

        if re.match(r"^except(?:\s*\*|\s+|:|$)", stripped):
            if ":" in stripped:
                _, after_colon = stripped.split(":", 1)
                after_clean = after_colon.strip()
                if after_clean:
                    if _is_silent_stmt_text(after_clean):
                        hits.append((line_no, raw_text.strip()))
                else:
                    pending_line = line_no
                    pending_indent = indent
                    pending_snippet = raw_text.strip()
                    pending_last_line = line_no
                    pending_body = []
            else:
                header_start_line = line_no
                header_indent = indent
                header_snippet = raw_text.strip()
                header_last_line = line_no

    flush_pending()
    return hits


VERIFICATION_SCRIPT_EXTENSIONS = frozenset({".py", ".ps1", ".cmd", ".bat", ".sh"})


def is_e2e_or_verification_script(file_path: str) -> bool:
    norm = normalize_path(file_path)
    if norm in GATE_RULE_SELF_FILES:
        return False
    p = Path(norm)
    if p.suffix.lower() not in VERIFICATION_SCRIPT_EXTENSIONS:
        return False
    name = p.name.lower()
    if norm.startswith(("tests/", "sdk/python/tests/", "e2e/")):
        return True
    if norm.startswith("build/"):
        return name.startswith(("e2e_", "verify_"))
    return False


def _is_likely_root_filename(token: str) -> bool:
    if "/" in token or not token:
        return False
    if any(ch in token for ch in (" ", "*", "(", ")", "=", "$", "{", "}", ":")):
        return False
    if token.startswith(("--", "-")):
        return False
    if token in ROOT_FILE_EXACT_NAMES:
        return True
    if token.startswith("."):
        return token.lower() not in (ROOT_FILE_EXTENSIONS | CODE_EXTENSIONS) and len(token) >= 4
    return Path(token).suffix.lower() in ROOT_FILE_EXTENSIONS


def extract_claimed_paths(pr_body: str) -> tuple[set[str], set[str]]:
    """从 PR 正文中提取声称变更的文件路径与模块目录。

    返回 (explicit_files, claimed_modules)。
    仅分析“变更文件与模块”章节（若存在）以及反引号中明显的仓库相对路径，
    避免把测试报告或自检清单中的受保护红线路径误判为“声称修改的文件”。
    """
    explicit_files: set[str] = set()
    claimed_modules: set[str] = set()

    # 优先定位“变更文件与模块”章节
    section_match = re.search(
        r"^#{1,3}\s*(变更文件与模块|涉及文件与模块|修改文件)\s*$(.*?)(?=^#{1,2}\s|\Z)",
        pr_body,
        re.MULTILINE | re.DOTALL,
    )
    scope_lines = [
        line
        for line in (section_match.group(2) if section_match else pr_body).splitlines()
        if not re.search(r"(未修改|未改动|未触碰|不涉及|严禁修改)", line)
    ]
    scope_text = "\n".join(scope_lines)

    # 匹配反引号包裹的路径、模块目录或根目录文件名
    candidates = re.findall(r"`([^`\n]+)`", scope_text)
    for raw in candidates:
        token = normalize_path(raw)
        if not token or " " in token or "*" in token or token.startswith(("http://", "https://", "--", "-")):
            continue
        if token.endswith("/"):
            mod = module_of(token.rstrip("/"))
            if mod:
                claimed_modules.add(mod)
            continue
        mod = module_of(token)
        if mod in KNOWN_MODULE_PREFIXES or "/" in token:
            if "." in Path(token).name or token.startswith("."):
                explicit_files.add(token)
            claimed_modules.add(mod)
        elif _is_likely_root_filename(token):
            explicit_files.add(token)
            claimed_modules.add(token)

    # 同时扫描无反引号的模块前缀提及（仅在变更文件与模块章节中）
    if section_match:
        for prefix in KNOWN_MODULE_PREFIXES:
            if re.search(rf"(?<![\w/.-]){re.escape(prefix)}(?:/|(?![\w.-]))", scope_text):
                claimed_modules.add(prefix)

    return explicit_files, claimed_modules


def parse_added_lines_from_diff(diff_text: str) -> dict[str, list[tuple[int, str]]]:
    """解析 unified diff，返回 {file_path: [(line_no, added_line_text), ...]}。"""
    added: dict[str, list[tuple[int, str]]] = {}
    current_file: str | None = None
    current_line = 0

    for raw_line in diff_text.splitlines():
        if raw_line.startswith("+++ b/"):
            current_file = normalize_path(raw_line[6:])
            added.setdefault(current_file, [])
            continue
        if raw_line.startswith("+++ /dev/null"):
            current_file = None
            continue
        if raw_line.startswith("@@ "):
            m = re.search(r"\+(\d+)", raw_line)
            if m:
                current_line = int(m.group(1))
            continue
        if current_file is None:
            continue
        if raw_line.startswith("+") and not raw_line.startswith("+++"):
            added[current_file].append((current_line, raw_line[1:]))
            current_line += 1
        elif not raw_line.startswith("-"):
            current_line += 1

    return added


def check_chinese_title_and_report(pr_title: str, pr_body: str) -> CheckResult:
    errors: list[str] = []
    title = pr_title.strip()
    body = pr_body.strip()

    if not title:
        errors.append("PR 标题为空")
    elif len(CJK_RE.findall(title)) < 4:
        errors.append(f"PR 标题必须使用中文（当前仅检测到 {len(CJK_RE.findall(title))} 个中文字符）: {title!r}")

    if not body:
        errors.append("PR 正文为空")
        return CheckResult("中文标题与结构化测试报告", False, errors)

    if len(CJK_RE.findall(body)) < 40:
        errors.append("PR 正文中文描述过于简略，请提供完整中文说明与测试报告")

    for label, pattern in REQUIRED_SECTION_PATTERNS:
        if not pattern.search(body):
            errors.append(f"PR 正文缺少必备章节或字段: {label}")

    if "```" not in body:
        errors.append("测试报告缺少实际执行命令的代码块（```）")

    if not PASS_COUNT_RE.search(body) or not FAIL_COUNT_RE.search(body):
        errors.append("测试报告缺少明确的通过/失败数量统计（例如：通过 X 项，失败 0 项 或 PASS=X FAIL=0）")

    # 逐行检查占位符（忽略 HTML 注释）
    body_no_comments = re.sub(r"<!--.*?-->", "", body, flags=re.DOTALL)
    for label, pattern in PLACEHOLDER_PATTERNS:
        for idx, line in enumerate(body_no_comments.splitlines(), start=1):
            if NEGATIVE_DOC_PREFIX_RE.search(line):
                continue
            if pattern.search(line):
                errors.append(f"PR 正文第 {idx} 行命中{label}: {line.strip()[:100]}")

    # 校验真实 GitHub Actions CI 运行链接，且拒绝 CI 占位文本（忽略代码块/行内代码引用，不受否定词豁免）
    body_no_code = re.sub(r"```.*?```", lambda m: "\n" * m.group(0).count("\n"), body_no_comments, flags=re.DOTALL)
    body_no_code = re.sub(r"`[^`\n]*`", "", body_no_code)
    for label, pattern in CI_PLACEHOLDER_PATTERNS:
        for idx, line in enumerate(body_no_code.splitlines(), start=1):
            if pattern.search(line):
                errors.append(f"PR 正文第 {idx} 行命中{label}: {line.strip()[:100]}")

    if not GITHUB_ACTIONS_RUN_URL_RE.search(body_no_comments):
        errors.append(
            "测试报告缺少真实的 GitHub Actions CI 运行链接（需包含 https://github.com/<owner>/<repo>/actions/runs/<run_id>）"
        )

    return CheckResult("中文标题与结构化测试报告", not errors, errors)


def check_diff_consistency(pr_body: str, changed_files: list[str]) -> CheckResult:
    errors: list[str] = []
    actual_files = {normalize_path(f) for f in changed_files if normalize_path(f)}
    if not actual_files:
        errors.append("未检测到任何变更文件（git diff 为空）")
        return CheckResult("Diff 与 PR 描述一致性", False, errors)

    actual_modules = {module_of(f) for f in actual_files}
    claimed_files, claimed_modules = extract_claimed_paths(pr_body)

    if not claimed_files and not claimed_modules:
        errors.append("PR 正文的『变更文件与模块』章节未声明任何具体文件或模块路径")
        return CheckResult("Diff 与 PR 描述一致性", False, errors)

    # 1. 防止局部提交（PR 声称修改了某文件/模块，但实际 diff 中缺失）
    for cf in sorted(claimed_files):
        if cf not in actual_files:
            errors.append(f"PR 描述声称修改了文件 `{cf}`，但实际 git diff 中不存在该文件（疑似局部提交漏传）")

    for cm in sorted(claimed_modules):
        if cm not in actual_modules:
            errors.append(f"PR 描述声称涉及模块 `{cm}`，但实际 git diff 未包含该模块的任何改动")

    # 2. 防止静默越界改动（覆盖全部顶级模块、validation/ 以及仓库根目录文件）
    root_actual_files = {af for af in actual_files if "/" not in af}
    for am in sorted(actual_modules):
        if am in root_actual_files:
            continue
        if am not in claimed_modules and not any(module_of(cf) == am for cf in claimed_files):
            errors.append(f"实际 git diff 修改了模块或根目录文件 `{am}`，但 PR 描述的变更列表中未提及")

    for af in sorted(root_actual_files):
        if af not in claimed_files:
            errors.append(f"实际 git diff 修改了根目录文件 `{af}`，但 PR 描述的变更列表中未显式列出该文件")

    return CheckResult("Diff 与 PR 描述一致性", not errors, errors)


def check_fake_degradation(
    added_by_file: dict[str, list[tuple[int, str]]],
    repo_root: Path | None = None,
) -> CheckResult:
    errors: list[str] = []
    for file_path, lines in sorted(added_by_file.items()):
        if file_path in GATE_RULE_SELF_FILES:
            continue
        suffix = Path(file_path).suffix.lower()
        is_e2e_file = is_e2e_or_verification_script(file_path)

        for line_no, text in lines:
            for label, pattern, exts in FAKE_DEGRADATION_RULES:
                if (exts is None or suffix in exts) and pattern.search(text):
                    errors.append(f"{file_path}:{line_no} 命中{label}: {text.strip()[:100]}")

            if is_e2e_file:
                for label, pattern in E2E_LAZINESS_RULES:
                    if pattern.search(text):
                        errors.append(f"{file_path}:{line_no} 命中{label}: {text.strip()[:100]}")

        if is_e2e_file and suffix == ".py" and lines:
            added_line_nos = {line_no for line_no, _ in lines}
            silent_hits: list[tuple[int, str]] | None = None
            if repo_root is not None:
                disk_file = repo_root / file_path
                if disk_file.is_file():
                    source_text = disk_file.read_text(encoding="utf-8", errors="replace")
                    silent_hits = _find_silent_except_handlers_via_ast(source_text, added_line_nos)
            if silent_hits is None:
                silent_hits = _find_silent_except_handlers_from_added_lines(lines)
            for hit_line, snippet in silent_hits:
                errors.append(f"{file_path}:{hit_line} 命中{SILENT_EXCEPT_LABEL}: {snippet[:100]}")

    return CheckResult("零偷懒与伪降级静态扫描", not errors, errors)


def check_redlines_and_forbidden(
    pr_title: str,
    pr_body: str,
    changed_files: list[str],
    added_by_file: dict[str, list[tuple[int, str]]],
    repo_root: Path | None,
) -> CheckResult:
    errors: list[str] = []
    actual_files = [normalize_path(f) for f in changed_files if normalize_path(f)]
    claimed_files, _ = extract_claimed_paths(pr_body)

    # 1. 核心着色器红线与 SHA-256 锁（消费单一权威契约）
    if CRYSTAL_SHADER_PATH in actual_files:
        errors.append(f"禁止修改受保护的核心着色器: {CRYSTAL_SHADER_PATH}")
    if repo_root is not None:
        shader_check = verify_crystal_shader(repo_root, VERIFICATION_CONTRACT)
        if not shader_check["ok"] and (repo_root / CRYSTAL_SHADER_PATH).exists():
            errors.extend(shader_check["errors"])

    # 2. 受保护关键工作流 / 门禁红线文件防静默修改
    for f in actual_files:
        if is_protected_governance_file(f) and f not in claimed_files:
            errors.append(
                f"受保护工作流/门禁红线文件 `{f}` 被修改，但未在『变更文件与模块』中精确声明完整路径（禁止静默修改）"
            )

    for wf_path in sorted(added_by_file.keys()):
        if not is_workflow_file(wf_path):
            continue
        for line_no, text in added_by_file.get(wf_path, []):
            for label, pattern in WORKFLOW_BYPASS_PATTERNS:
                if pattern.search(text):
                    errors.append(f"{wf_path}:{line_no} 命中{label}: {text.strip()[:100]}")

    for wf_path in sorted(PR_GATE_WORKFLOW_FILES):
        if repo_root is not None and wf_path in actual_files:
            disk_wf = repo_root / wf_path
            if disk_wf.is_file():
                wf_text = disk_wf.read_text(encoding="utf-8", errors="replace")
                if "tools/pr_gate.py" not in wf_text:
                    errors.append(f"受保护门禁工作流 `{wf_path}` 缺失 `tools/pr_gate.py` 调用，禁止移除门禁检查")

    if repo_root is not None:
        for wf_rel, tpl_rel in WORKFLOW_TEMPLATE_SYNC_PAIRS:
            wf_file = repo_root / wf_rel
            tpl_file = repo_root / tpl_rel
            if wf_file.is_file() and tpl_file.is_file():
                wf_norm = wf_file.read_text(encoding="utf-8", errors="replace").replace("\r\n", "\n")
                tpl_norm = tpl_file.read_text(encoding="utf-8", errors="replace").replace("\r\n", "\n")
                if wf_norm != tpl_norm:
                    errors.append(f"受保护工作流与模板漂移: `{wf_rel}` 与 `{tpl_rel}` 内容不一致")

    # 3. 严禁自动合并 workflow 或逻辑
    for f in actual_files:
        if "auto-merge" in f.lower():
            errors.append(f"禁止新增或修改自动合并相关文件: {f}")

    # 4. 新增行扫描：代码/配置/工作流文件严禁通过否定词豁免（仅 .md/.txt 文档允许否定语境说明）
    for file_path, lines in sorted(added_by_file.items()):
        if file_path in GATE_RULE_SELF_FILES:
            continue
        suffix = Path(file_path).suffix.lower()
        if suffix not in TEXT_SCAN_EXTENSIONS:
            continue
        allow_negative_exemption = suffix in DOC_EXTENSIONS

        for line_no, text in lines:
            if allow_negative_exemption and NEGATIVE_DOC_PREFIX_RE.search(text):
                continue

            for label, pattern in AUTO_MERGE_PATTERNS:
                if pattern.search(text):
                    errors.append(f"{file_path}:{line_no} 命中{label}: {text.strip()[:100]}")

            for label, pattern in FORBIDDEN_FEATURE_RULES:
                if pattern.search(text):
                    errors.append(f"{file_path}:{line_no} 命中{label}: {text.strip()[:100]}")

            for label, pattern in OBSOLETE_ARCH_RULES:
                if pattern.search(text):
                    errors.append(f"{file_path}:{line_no} 命中{label}: {text.strip()[:100]}")

    # 5. PR 标题检查禁止功能与过时架构词
    for label, pattern in FORBIDDEN_FEATURE_RULES + OBSOLETE_ARCH_RULES:
        if pattern.search(pr_title) and not NEGATIVE_DOC_PREFIX_RE.search(pr_title):
            errors.append(f"PR 标题命中{label}: {pr_title}")

    # 6. PR 正文非自检/非否定语境中检查禁止功能与过时架构词
    body_without_checklist = re.split(r"^#{1,3}\s*门禁自检清单", pr_body, maxsplit=1, flags=re.MULTILINE)[0]
    for idx, line in enumerate(body_without_checklist.splitlines(), start=1):
        if NEGATIVE_DOC_PREFIX_RE.search(line):
            continue
        for label, pattern in FORBIDDEN_FEATURE_RULES + OBSOLETE_ARCH_RULES:
            if pattern.search(line):
                errors.append(f"PR 正文第 {idx} 行命中{label}: {line.strip()[:100]}")

    return CheckResult("红线路径、着色器锁与禁止项检查", not errors, errors)


def evaluate_pr_gate(
    *,
    pr_title: str,
    pr_body: str,
    changed_files: list[str],
    diff_text: str,
    repo_root: Path | None = None,
) -> GateReport:
    added_by_file = parse_added_lines_from_diff(diff_text)
    checks = [
        check_chinese_title_and_report(pr_title, pr_body),
        check_diff_consistency(pr_body, changed_files),
        check_fake_degradation(added_by_file, repo_root=repo_root),
        check_redlines_and_forbidden(pr_title, pr_body, changed_files, added_by_file, repo_root),
    ]
    return GateReport(
        passed=all(c.passed for c in checks),
        checks=checks,
        changed_files=[normalize_path(f) for f in changed_files if normalize_path(f)],
    )


def git_diff_info(repo_root: Path, base_ref: str, head_ref: str) -> tuple[list[str], str]:
    files_cmd = ["git", "diff", "--name-only", f"{base_ref}...{head_ref}"]
    diff_cmd = ["git", "diff", "--unified=0", f"{base_ref}...{head_ref}"]
    files_out = subprocess.check_output(files_cmd, cwd=repo_root, text=True, encoding="utf-8", errors="replace")
    diff_out = subprocess.check_output(diff_cmd, cwd=repo_root, text=True, encoding="utf-8", errors="replace")
    changed = [line.strip() for line in files_out.splitlines() if line.strip()]
    return changed, diff_out


def load_pr_metadata_from_event(event_path: Path) -> tuple[str, str]:
    payload = json.loads(event_path.read_text(encoding="utf-8"))
    pr = payload.get("pull_request") or {}
    return str(pr.get("title") or ""), str(pr.get("body") or "")


def print_report(report: GateReport) -> None:
    print("=== DotIsle PR 门禁校验报告 ===")
    print(f"变更文件数: {len(report.changed_files)}")
    for c in report.checks:
        status = "PASS" if c.passed else "FAIL"
        print(f"[{status}] {c.name}")
        for detail in c.details:
            print(f"       - {detail}")
    passed_cnt = sum(1 for c in report.checks if c.passed)
    failed_cnt = sum(1 for c in report.checks if not c.passed)
    print(f"汇总: 通过 {passed_cnt} 项，失败 {failed_cnt} 项")
    print(f"最终结论: {'PASS' if report.passed else 'FAIL'}")


def build_arg_parser() -> argparse.ArgumentParser:
    parser = argparse.ArgumentParser(description="DotIsle PR 门禁校验工具")
    parser.add_argument("--event-path", type=Path, help="GitHub Actions GITHUB_EVENT_PATH JSON 路径")
    parser.add_argument("--pr-title", default=os.environ.get("PR_TITLE", ""), help="PR 标题")
    parser.add_argument("--pr-body-file", type=Path, help="PR 正文 Markdown 文件路径")
    parser.add_argument("--base-ref", default="origin/main", help="Git 对比基准分支或提交（默认 origin/main）")
    parser.add_argument("--head-ref", default="HEAD", help="Git 对比目标提交（默认 HEAD）")
    parser.add_argument("--diff-file", type=Path, help="离线 unified diff 文件路径（提供后跳过 git diff）")
    parser.add_argument("--changed-files", nargs="*", help="离线变更文件列表（与 --diff-file 配合用于本地测试）")
    parser.add_argument("--repo-root", type=Path, default=Path("."), help="仓库根目录")
    parser.add_argument("--json-out", type=Path, help="将结构化 JSON 报告写入指定路径")
    return parser


def main(argv: list[str] | None = None) -> int:
    args = build_arg_parser().parse_args(argv)
    pr_title = args.pr_title
    pr_body = ""

    if args.event_path:
        ev_title, ev_body = load_pr_metadata_from_event(args.event_path)
        if not pr_title:
            pr_title = ev_title
        pr_body = ev_body

    if args.pr_body_file:
        pr_body = args.pr_body_file.read_text(encoding="utf-8")

    repo_root = args.repo_root.resolve()

    if args.diff_file is not None:
        diff_text = args.diff_file.read_text(encoding="utf-8", errors="replace")
        if args.changed_files is not None:
            changed_files = list(args.changed_files)
        else:
            changed_files = sorted(parse_added_lines_from_diff(diff_text).keys())
    elif args.changed_files is not None:
        changed_files = list(args.changed_files)
        diff_text = ""
    else:
        changed_files, diff_text = git_diff_info(repo_root, args.base_ref, args.head_ref)

    report = evaluate_pr_gate(
        pr_title=pr_title,
        pr_body=pr_body,
        changed_files=changed_files,
        diff_text=diff_text,
        repo_root=repo_root,
    )
    print_report(report)

    if args.json_out:
        args.json_out.parent.mkdir(parents=True, exist_ok=True)
        args.json_out.write_text(json.dumps(report.to_dict(), ensure_ascii=False, indent=2) + "\n", encoding="utf-8")

    return 0 if report.passed else 1


if __name__ == "__main__":
    raise SystemExit(main())
