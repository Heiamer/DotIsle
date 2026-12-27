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
import posixpath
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
WORKFLOW_BYPASS_PATTERNS: list[tuple[str, re.Pattern[str]]] = [
    (
        "CI/发布工作流禁止设置 continue-on-error: true",
        re.compile(
            r"""continue-on-error\s*:\s*["']?\s*(?:true\b|\$\{\{[^}\n]*\btrue\b[^}\n]*\}\})\s*["']?""",
            re.IGNORECASE,
        ),
    ),
    (
        "CI/发布工作流禁止使用 if: false 禁用校验",
        re.compile(
            r"""^\s*(?:-\s+)?if\s*:\s*["']?\s*(?:false\b|\$\{\{[^}\n]*\bfalse\b[^}\n]*\}\})\s*["']?""",
            re.IGNORECASE,
        ),
    ),
    (
        "CI/发布工作流禁止通过 || true、|| :、set +e 或强制 exit 0 掩盖失败",
        re.compile(
            r"\|\|\s*(?:(?:/usr)?(?:/bin/)?true\b|:(?=\s|$|[;&)])|exit\s+0\b)"
            r"|(?:^\s*|[;&|]\s*)exit\s+0\b"
            r"|(?:^\s*|[;&|]\s*)set\s+(?:\+[A-Za-z]*e[A-Za-z]*\b|\+o\s+errexit\b)",
            re.IGNORECASE,
        ),
    ),
]
PR_GATE_BYPASS_PATTERNS = WORKFLOW_BYPASS_PATTERNS

CODE_EXTENSIONS = {".c", ".cc", ".cpp", ".cxx", ".h", ".hh", ".hpp", ".go", ".py"}
CPP_EXTENSIONS = {".c", ".cc", ".cpp", ".cxx", ".h", ".hh", ".hpp"}
SCRIPT_VERIFICATION_EXTENSIONS = {".py", ".ps1", ".cmd", ".bat", ".sh"}
DOC_EXTENSIONS = {".md", ".txt"}
TEXT_SCAN_EXTENSIONS = CODE_EXTENSIONS | DOC_EXTENSIONS | {".yml", ".yaml", ".json", ".ps1", ".cmd", ".bat", ".sh"}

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

# 真实 GitHub Actions 运行链接校验（严格限定 Heiamer/DotIsle）与 CI 占位文本拦截（不受否定词豁免）
GITHUB_ACTIONS_RUN_URL_RE = re.compile(
    r"https://github\.com/(?i:Heiamer/DotIsle)/actions/runs/\d{6,}(?:/job/\d+)?(?:/|\b)"
)
CI_PLACEHOLDER_PATTERNS: list[tuple[str, re.Pattern[str]]] = [
    ("CI 链接占位文本（待 PR 触发/打开后运行）", re.compile(r"(待\s*PR\s*(触发|打开|创建)|将在\s*PR\s*(打开|提交|触发)后|待核对.*运行链接|CI\s*链接待补)")),
    (
        "伪造或未填写的 GitHub Actions 运行链接",
        re.compile(r"github\.com/[^\s)]+/actions/runs/(?:<[^>]+>|TBD|TODO|XXX|xxx|0{6,}|12345\b)", re.IGNORECASE),
    ),
    ("CI 运行 ID 占位符（<run_id>）", re.compile(r"<run[_-]?id>", re.IGNORECASE)),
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
        "E2E/验证脚本中盲目强杀进程（taskkill /F 或 cmd /c taskkill）掩盖退出崩溃",
        re.compile(
            r"(?:[A-Za-z]:[/\\]{1,2}(?:[^\s\"'`]+[/\\]{1,2})*)?\btaskkill(?:\.exe)?\b[^\n]*(?:/F\b|-F\b|/Force\b)"
            r"|\bcmd(?:\.exe)?\s+/[ck]\s+[^\n]*\btaskkill(?:\.exe)?\b",
            re.IGNORECASE,
        ),
    ),
    (
        "E2E/验证脚本中强杀进程（Stop-Process/spps/kill -Force / SIGKILL / .Kill()）掩盖退出崩溃",
        re.compile(
            r"(?:Microsoft\.PowerShell\.Management\\)?\b(?:Stop-Process|spps|kill)\b[^\n]*-Fo(?:r(?:ce?)?)?(?:\s*:\s*\$true)?\b"
            r"|\bkill\s+-9\b|signal\.SIGKILL\b"
            r"|(?:\$_\.|Get-Process[^\n]*\.)Kill\s*\(",
            re.IGNORECASE,
        ),
    ),
    (
        "E2E/验证脚本中强杀或静默强制退出（os._exit / TerminateProcess）掩盖退出崩溃",
        re.compile(r"\bos\._exit\s*\(|\bTerminateProcess\s*\("),
    ),
    (
        "E2E/验证脚本中无条件静默吞掉异常（except ...: pass/continue/...）",
        re.compile(r"except(?:\s+[^:\n]+)?\s*:\s*(?:(?:pass|continue)\b|\.\.\.(?=\s*(?:#|$)))"),
    ),
    (
        "E2E/验证脚本中静默跳过校验（skipped / pytest.skip / skipTest / @unittest.skip）",
        re.compile(r"""["']skipped["']\s*:|\bpytest\.skip\s*\(|\bskipTest\s*\(|@unittest\.skip\b"""),
    ),
]

CPP_CATCH_HEADER_RE = re.compile(r"\bcatch\s*\([^)]*\)\s*\{")
CPP_VOID_CAST_RE = re.compile(
    r"^(?:\(\s*void\s*\)\s*(?:[A-Za-z0-9_().]+)|static_cast\s*<\s*void\s*>\s*\([^)]*\))$"
)
MULTILINE_PY_EXCEPT_HEADER_RE = re.compile(r"^([ \t]*)except(?:\s+[^:\n]+)?\s*:\s*(?:#.*)?$")
INLINE_PY_EXCEPT_RE = re.compile(r"^[ \t]*except(?:\s+[^:\n]+)?\s*:\s*([^#\n]+?)(?:\s*#.*)?$")
MULTILINE_PY_EMPTY_BODY_RE = re.compile(r"^([ \t]*)(?:pass|continue|\.\.\.)\s*(?:#.*)?$")
MULTILINE_E2E_FORCE_KILL_RULES: list[tuple[str, re.Pattern[str]]] = [
    (
        "E2E/验证脚本中跨行强杀进程（taskkill /F）掩盖退出崩溃",
        re.compile(r"\btaskkill(?:\.exe)?\b[\s\S]{0,160}?(?:/F\b|-F\b)", re.IGNORECASE),
    ),
    (
        "E2E/验证脚本中跨行强杀进程（Stop-Process/spps/kill -Force）掩盖退出崩溃",
        re.compile(
            r"\b(?:Stop-Process|spps|kill)\b[\s\S]{0,160}?-Fo(?:r(?:ce?)?)?(?:\s*:\s*\$true)?\b",
            re.IGNORECASE,
        ),
    ),
]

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
PASS_COUNT_RE = re.compile(
    r"(?:通过\s*(\d+)\s*项|PASS\s*[=:]\s*(\d+)|(\d+)\s*passed|通过[：:]\s*(\d+))",
    re.IGNORECASE,
)
FAIL_COUNT_RE = re.compile(
    r"(?:失败\s*(\d+)\s*项|FAIL\s*[=:]\s*(\d+)|(\d+)\s*failed|失败[：:]\s*(\d+))",
    re.IGNORECASE,
)
ZERO_TOTAL_COUNT_RE = re.compile(r"总计\s*0\s*项")
NEGATIVE_DOC_PREFIX_RE = re.compile(r"(禁止|严禁|不得|不包含|拦截|清除|剔除|未引入|无\s*auto-merge|NO\s+AUTO-MERGE)")
PLACEHOLDER_EXEMPTION_RE = re.compile(r"(?:无|不含|不包含|禁止|严禁|拦截)\s*(?:空洞|伪造)?\s*(?:占位符|TODO|TBD|FIXME|待补充)")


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
    cleaned = path.strip().strip("`'\"*_()[]<>,;:").rstrip(".")
    if not cleaned:
        return ""
    if cleaned.startswith(("http://", "https://")):
        return cleaned
    cleaned = cleaned.replace("\\", "/")
    had_trailing_slash = cleaned.endswith("/") and cleaned != "/"
    norm = posixpath.normpath(cleaned)
    if norm == ".":
        return ""
    norm = norm.removeprefix("./")
    if had_trailing_slash and norm and not norm.endswith("/"):
        return norm + "/"
    return norm


def module_of(path: str) -> str:
    norm = normalize_path(path)
    for prefix in KNOWN_MODULE_PREFIXES:
        if norm == prefix or norm.startswith(prefix + "/"):
            return prefix
    if "/" in norm:
        return norm.split("/", 1)[0]
    return norm


def is_protected_governance_file(path: str) -> bool:
    norm = normalize_path(path).lower()
    if norm in {p.lower() for p in PROTECTED_GOVERNANCE_EXACT_FILES}:
        return True
    return any(norm.startswith(prefix.lower()) for prefix in PROTECTED_GOVERNANCE_PREFIXES)


def is_ci_or_release_workflow(path: str) -> bool:
    norm = normalize_path(path).lower()
    return (
        norm.startswith((".github/workflows/", "tools/ci-templates/"))
        and Path(norm).suffix == ".yml"
        or norm.startswith((".github/workflows/", "tools/ci-templates/"))
        and Path(norm).suffix == ".yaml"
    )


def is_e2e_or_verification_script(file_path: str) -> bool:
    norm = normalize_path(file_path)
    if norm in GATE_RULE_SELF_FILES:
        return False
    p = Path(norm)
    suffix = p.suffix.lower()
    if suffix not in SCRIPT_VERIFICATION_EXTENSIONS:
        return False
    name = p.name.lower()
    if norm.startswith("tests/"):
        if suffix == ".py":
            return (not name.startswith("test_")) or ("e2e" in name)
        return True
    if norm.startswith("build/"):
        return name.startswith(("e2e_", "verify_"))
    return norm.startswith("e2e/")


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


def _strip_markdown_emphasis(text: str) -> str:
    return re.sub(r"(\*\*|__|~~|\*)", "", text)


def _has_non_empty_coverage_matrix_row(body: str) -> bool:
    """检查『覆盖矩阵』章节中是否包含至少一行非空 Markdown 表格数据行。"""
    matrix_match = re.search(
        r"(?:^|\n)#{1,4}\s*[^\n]*(?:覆盖矩阵|测试矩阵)[^\n]*\n(.*?)(?=\n#{1,4}\s|\Z)",
        body,
        re.DOTALL,
    )
    if not matrix_match:
        return True
    section = matrix_match.group(1)
    table_lines = [ln.strip() for ln in section.splitlines() if ln.strip().startswith("|") and ln.strip().endswith("|")]
    if not table_lines:
        return False
    separator_seen = False
    for ln in table_lines:
        cells = [c.strip() for c in ln.strip("|").split("|")]
        if all(re.fullmatch(r":?-{2,}:?", c) for c in cells if c) and any(cells):
            separator_seen = True
            continue
        if separator_seen:
            meaningful = [
                c
                for c in cells
                if _strip_markdown_emphasis(c).strip() not in {"", "-", "--", "—", "N/A", "n/a", "无", "待补充", "TBD", "TODO"}
            ]
            if meaningful:
                return True
    return False


CHECKLIST_SECTION_RE = re.compile(
    r"^#{1,3}\s*门禁自检清单[^\n]*(?:\n(?!#{1,3}\s+).*)*",
    re.MULTILINE,
)


def _strip_checklist_section(text: str) -> str:
    """仅剥离『门禁自检清单』这一节本身，保留行数与前后所有其余章节。"""
    return CHECKLIST_SECTION_RE.sub(lambda m: "\n" * m.group(0).count("\n"), text)


def check_chinese_title_and_report(pr_title: str, pr_body: str) -> CheckResult:
    errors: list[str] = []
    title = pr_title.strip()
    body = pr_body.replace("\r\n", "\n").replace("\r", "\n").strip()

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

    # 剥离 HTML 注释与代码块用于统计与链接校验
    body_no_comments = re.sub(r"<!--.*?-->", "", body, flags=re.DOTALL)
    body_no_code = re.sub(r"```.*?```", lambda m: "\n" * m.group(0).count("\n"), body_no_comments, flags=re.DOTALL)
    body_no_code = re.sub(r"`[^`\n]*`", "", body_no_code)
    body_plain = _strip_markdown_emphasis(body_no_code)

    pass_matches = list(PASS_COUNT_RE.finditer(body_plain))
    fail_matches = list(FAIL_COUNT_RE.finditer(body_plain))
    if not pass_matches or not fail_matches:
        errors.append("测试报告缺少明确的通过/失败数量统计（例如：通过 X 项，失败 0 项 或 PASS=X FAIL=0）")
    else:
        pass_counts = [
            int(next(g for g in m.groups() if g is not None))
            for m in pass_matches
        ]
        if max(pass_counts) <= 0 or ZERO_TOTAL_COUNT_RE.search(body_plain):
            errors.append("测试报告宣称 0 用例通过或总计 0 项，拒绝注水/空测试报告")

    if not _has_non_empty_coverage_matrix_row(body_no_comments):
        errors.append("测试报告的『覆盖矩阵』表格为空或不含有效数据行")

    # 逐行检查占位符（仅剥离『门禁自检清单』节本身，完整保留前后所有其余章节，防止章节调序截断绕过）
    body_without_checklist = _strip_checklist_section(body_no_comments)
    for label, pattern in PLACEHOLDER_PATTERNS:
        for idx, line in enumerate(body_without_checklist.splitlines(), start=1):
            if PLACEHOLDER_EXEMPTION_RE.search(line):
                continue
            if pattern.search(line):
                errors.append(f"PR 正文第 {idx} 行命中{label}: {line.strip()[:100]}")

    # 校验真实 GitHub Actions CI 运行链接，且拒绝 CI 占位文本（忽略代码块/行内代码引用，不受否定词豁免）
    for label, pattern in CI_PLACEHOLDER_PATTERNS:
        for idx, line in enumerate(body_no_code.splitlines(), start=1):
            if pattern.search(line):
                errors.append(f"PR 正文第 {idx} 行命中{label}: {line.strip()[:100]}")

    if not GITHUB_ACTIONS_RUN_URL_RE.search(body_no_code):
        errors.append(
            "测试报告缺少真实的 Heiamer/DotIsle GitHub Actions CI 运行链接"
            "（需包含 https://github.com/Heiamer/DotIsle/actions/runs/<run_id>）"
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


def _group_contiguous_added_lines(
    lines: list[tuple[int, str]],
) -> list[list[tuple[int, str]]]:
    """将按行号递增的 diff 新增行分组为连续行块，避免跨 hunk 误拼接。"""
    groups: list[list[tuple[int, str]]] = []
    for line_no, text in lines:
        if not groups or line_no != groups[-1][-1][0] + 1:
            groups.append([(line_no, text)])
        else:
            groups[-1].append((line_no, text))
    return groups


def _strip_cpp_comments(body: str) -> str:
    """线性时间 O(n) 剥离 C/C++ 行注释与块注释，彻底避免正则回溯 ReDoS。"""
    out: list[str] = []
    i = 0
    n = len(body)
    in_str: str | None = None
    while i < n:
        ch = body[i]
        if in_str is not None:
            out.append(ch)
            if ch == "\\" and i + 1 < n:
                out.append(body[i + 1])
                i += 2
                continue
            if ch == in_str:
                in_str = None
            i += 1
            continue
        if ch in ('"', "'"):
            in_str = ch
            out.append(ch)
            i += 1
            continue
        if ch == "/" and i + 1 < n and body[i + 1] == "/":
            i += 2
            while i < n and body[i] != "\n":
                i += 1
            continue
        if ch == "/" and i + 1 < n and body[i + 1] == "*":
            i += 2
            while i + 1 < n and not (body[i] == "*" and body[i + 1] == "/"):
                i += 1
            i = min(n, i + 2)
            out.append(" ")
            continue
        out.append(ch)
        i += 1
    return "".join(out)


def _is_cpp_catch_body_disguised_empty(body: str) -> bool:
    """判断 C++ catch 块体是否为空或仅包含空语句、(void)0 / (void)e、裸 return; 等伪装吞错。"""
    cleaned = _strip_cpp_comments(body).strip()
    if not cleaned:
        return True
    statements = [s.strip() for s in cleaned.split(";")]
    for stmt in statements:
        if not stmt:
            continue
        if stmt in {"return", "continue"}:
            continue
        if CPP_VOID_CAST_RE.fullmatch(stmt):
            continue
        return False
    return True


def _find_cpp_catch_blocks(block: str) -> list[tuple[int, str]]:
    """线性扫描 block 中的 C++ catch (...) { ... } 块，返回 [(start_offset, inner_body), ...]。"""
    results: list[tuple[int, str]] = []
    n = len(block)
    for match in CPP_CATCH_HEADER_RE.finditer(block):
        open_brace = match.end() - 1
        depth = 1
        i = open_brace + 1
        in_str: str | None = None
        while i < n and depth > 0:
            ch = block[i]
            if in_str is not None:
                if ch == "\\" and i + 1 < n:
                    i += 2
                    continue
                if ch == in_str:
                    in_str = None
                i += 1
                continue
            if ch in ('"', "'"):
                in_str = ch
                i += 1
                continue
            if ch == "/" and i + 1 < n and block[i + 1] == "/":
                i += 2
                while i < n and block[i] != "\n":
                    i += 1
                continue
            if ch == "/" and i + 1 < n and block[i + 1] == "*":
                i += 2
                while i + 1 < n and not (block[i] == "*" and block[i + 1] == "/"):
                    i += 1
                i = min(n, i + 2)
                continue
            if ch == "{":
                depth += 1
            elif ch == "}":
                depth -= 1
                if depth == 0:
                    results.append((match.start(), block[open_brace + 1 : i]))
                    break
            i += 1
    return results


def _is_py_ast_noop_stmt(node: ast.stmt) -> bool:
    if isinstance(node, (ast.Pass, ast.Continue)):
        return True
    if isinstance(node, ast.Return):
        return node.value is None
    if isinstance(node, ast.Expr):
        return isinstance(node.value, ast.Constant)
    if isinstance(node, ast.Assign):
        return bool(node.targets) and all(isinstance(t, ast.Name) and t.id == "_" for t in node.targets)
    if isinstance(node, ast.AnnAssign):
        return isinstance(node.target, ast.Name) and node.target.id == "_"
    return False


def _is_py_body_disguised_empty(body_code: str) -> bool:
    """判断 Python except 块体是否仅由 pass/continue/.../字面量/_ = .../裸 return 构成。"""
    stripped = body_code.strip()
    if not stripped:
        return False
    try:
        tree = ast.parse(body_code)
    except SyntaxError:
        parts = [p.strip() for p in stripped.split(";") if p.strip()]
        if not parts:
            return False
        return all(
            p in {"pass", "continue", "...", "return"}
            or bool(re.fullmatch(r"_\s*=\s*.+", p))
            or bool(re.fullmatch(r"""["'][^"']*["']""", p))
            for p in parts
        )
    if not tree.body:
        return False
    return all(_is_py_ast_noop_stmt(stmt) for stmt in tree.body)


def _scan_multiline_empty_exceptions(
    file_path: str,
    lines: list[tuple[int, str]],
    *,
    suffix: str,
    is_e2e_file: bool,
) -> list[str]:
    errors: list[str] = []
    groups = _group_contiguous_added_lines(lines)

    if suffix in CPP_EXTENSIONS:
        for group in groups:
            block = "\n".join(text for _, text in group)
            for start_offset, body in _find_cpp_catch_blocks(block):
                if _is_cpp_catch_body_disguised_empty(body):
                    rel_line = block[:start_offset].count("\n")
                    line_no, src_line = group[rel_line]
                    errors.append(
                        f"{file_path}:{line_no} 命中空或伪装静默异常处理块（catch (...) {{ }}）: {src_line.strip()[:100]}"
                    )

    if is_e2e_file and suffix == ".py":
        for group in groups:
            n = len(group)
            for idx, (line_no, text) in enumerate(group):
                inline_match = INLINE_PY_EXCEPT_RE.match(text)
                if inline_match:
                    inline_body = inline_match.group(1).strip()
                    # 单行 pass/continue/... 已由 E2E_LAZINESS_RULES 报出，避免重复；此处拦截 _ = None / "..." / 裸 return 等变形
                    if not re.fullmatch(r"(?:pass|continue|\.\.\.)", inline_body) and _is_py_body_disguised_empty(inline_body):
                        errors.append(
                            f"{file_path}:{line_no} 命中E2E/验证脚本中伪装静默吞掉异常（except ...: {inline_body[:40]}）: "
                            f"{text.strip()[:100]}"
                        )
                    continue

                hdr = MULTILINE_PY_EXCEPT_HEADER_RE.match(text)
                if not hdr:
                    continue
                exc_indent = len(hdr.group(1).expandtabs(4))
                body_lines: list[str] = []
                min_body_indent: int | None = None
                for next_idx in range(idx + 1, n):
                    _, next_text = group[next_idx]
                    stripped = next_text.strip()
                    if not stripped or stripped.startswith("#"):
                        continue
                    body_indent = len(next_text[: len(next_text) - len(next_text.lstrip(" \t"))].expandtabs(4))
                    if body_indent <= exc_indent:
                        break
                    if min_body_indent is None or body_indent < min_body_indent:
                        min_body_indent = body_indent
                    body_lines.append(next_text)

                if body_lines and min_body_indent is not None:
                    dedented = "\n".join(
                        ln.expandtabs(4)[min_body_indent:] for ln in body_lines
                    )
                    if _is_py_body_disguised_empty(dedented):
                        first_stmt = body_lines[0].strip()[:40]
                        errors.append(
                            f"{file_path}:{line_no} 命中E2E/验证脚本中跨行无条件静默吞掉异常（except ...: pass/continue/.../伪装空体）: "
                            f"{text.strip()[:80]} -> {first_stmt}"
                        )

    return errors


def _scan_multiline_e2e_force_kill(
    file_path: str,
    lines: list[tuple[int, str]],
    single_line_hit_lines: set[int],
) -> list[str]:
    errors: list[str] = []
    for group in _group_contiguous_added_lines(lines):
        if len(group) < 2:
            continue
        block = "\n".join(text for _, text in group)
        for label, pattern in MULTILINE_E2E_FORCE_KILL_RULES:
            for match in pattern.finditer(block):
                if "\n" not in match.group(0):
                    continue
                rel_line = block[: match.start()].count("\n")
                line_no, src_line = group[rel_line]
                if line_no in single_line_hit_lines:
                    continue
                errors.append(f"{file_path}:{line_no} 命中{label}: {src_line.strip()[:100]}")
    return errors


def check_fake_degradation(added_by_file: dict[str, list[tuple[int, str]]]) -> CheckResult:
    errors: list[str] = []
    for file_path, lines in sorted(added_by_file.items()):
        if file_path in GATE_RULE_SELF_FILES:
            continue
        suffix = Path(file_path).suffix.lower()
        is_e2e_file = is_e2e_or_verification_script(file_path)
        single_line_kill_hits: set[int] = set()

        for line_no, text in lines:
            for label, pattern, exts in FAKE_DEGRADATION_RULES:
                if (exts is None or suffix in exts) and pattern.search(text):
                    errors.append(f"{file_path}:{line_no} 命中{label}: {text.strip()[:100]}")

            if is_e2e_file:
                for label, pattern in E2E_LAZINESS_RULES:
                    if pattern.search(text):
                        errors.append(f"{file_path}:{line_no} 命中{label}: {text.strip()[:100]}")
                        if "强杀进程" in label:
                            single_line_kill_hits.add(line_no)

        errors.extend(
            _scan_multiline_empty_exceptions(
                file_path, lines, suffix=suffix, is_e2e_file=is_e2e_file
            )
        )
        if is_e2e_file:
            errors.extend(_scan_multiline_e2e_force_kill(file_path, lines, single_line_kill_hits))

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

    # 1. 核心着色器红线与 SHA-256 锁（消费单一权威契约，大小写不敏感匹配防 Windows 混淆）
    if any(f.lower() == CRYSTAL_SHADER_PATH.lower() for f in actual_files):
        errors.append(f"禁止修改受保护的核心着色器: {CRYSTAL_SHADER_PATH}")
    if repo_root is not None:
        shader_check = verify_crystal_shader(repo_root, VERIFICATION_CONTRACT)
        if not shader_check["ok"] and (repo_root / CRYSTAL_SHADER_PATH).exists():
            errors.extend(shader_check["errors"])

    # 2. 受保护关键工作流 / 门禁红线文件防静默修改
    claimed_files_lower = {cf.lower() for cf in claimed_files}
    for f in actual_files:
        if is_protected_governance_file(f) and f.lower() not in claimed_files_lower:
            errors.append(
                f"受保护工作流/门禁红线文件 `{f}` 被修改，但未在『变更文件与模块』中精确声明完整路径（禁止静默修改）"
            )

    for wf_path in sorted(p for p in added_by_file if is_ci_or_release_workflow(p)):
        for line_no, text in added_by_file.get(wf_path, []):
            for label, pattern in WORKFLOW_BYPASS_PATTERNS:
                if pattern.search(text):
                    errors.append(f"{wf_path}:{line_no} 命中{label}: {text.strip()[:100]}")

    actual_files_lower = {f.lower() for f in actual_files}
    for wf_path in sorted(PR_GATE_WORKFLOW_FILES):
        if repo_root is not None and wf_path.lower() in actual_files_lower:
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
        check_fake_degradation(added_by_file),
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
    payload = json.loads(event_path.read_text(encoding="utf-8", errors="replace"))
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
        pr_body = args.pr_body_file.read_text(encoding="utf-8", errors="replace")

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
