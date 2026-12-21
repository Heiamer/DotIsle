#!/usr/bin/env python3
"""Validate DotIsle shared JSON localization catalogs under Assets/Locales/.

Checks:
1. Required base catalogs (zh-CN.json, en-US.json) exist and parse as flat JSON objects
   mapping non-empty string keys to non-empty string values.
2. 100% bidirectional key parity between zh-CN.json and en-US.json (and any additional
   locale catalogs in Assets/Locales/*.json compared against zh-CN.json).
3. Placeholder parity for printf-style tokens (%s, %d, %v, %.1f, etc.) and braced
   placeholders ({0}, {version}, etc.).
"""

from __future__ import annotations

import json
import re
import sys
from collections import Counter
from pathlib import Path

PLACEHOLDER_RE = re.compile(
    r"%(?:\d+\$)?[-+#0 ]*(?:\d+|\*)?(?:\.(?:\d+|\*))?[hlL]?[bcdeEfFgGosuxXv]"
    r"|\{[a-zA-Z0-9_]+\}"
)

REQUIRED_LOCALES = ("zh-CN", "en-US")


CJK_RE = re.compile(r"[\u4e00-\u9fff]")
GO_UI_CALL_RE = re.compile(
    r"\b(heading60|label60|pushToast|i18n\.Tr|i18n\.Trf)\s*\(\s*"
    r"(?:[a-zA-Z_][a-zA-Z0-9_]*\s*,\s*)?"
    r'"((?:[^"\\]|\\.)*)"'
)
GO_UI_KEY_RE = re.compile(r'\bi18n\.(?:T|Tf)\s*\(\s*"([^"]+)"')
CPP_TR_KEY_RE = re.compile(r'\bi18n::tr(?:Format)?\s*\(\s*"([^"]+)"')


def _strip_line_comments(text: str) -> str:
    cleaned: list[str] = []
    for line in text.splitlines():
        in_str = False
        esc = False
        cut = len(line)
        for i, ch in enumerate(line):
            if esc:
                esc = False
                continue
            if ch == "\\" and in_str:
                esc = True
                continue
            if ch == '"':
                in_str = not in_str
            elif not in_str and ch == "/" and i + 1 < len(line) and line[i + 1] == "/":
                cut = i
                break
        cleaned.append(line[:cut])
    return "\n".join(cleaned)


def load_catalog(path: Path) -> tuple[dict[str, str], list[str]]:
    errors: list[str] = []
    dup_keys: list[str] = []

    def detect_duplicates(pairs: list[tuple[str, object]]) -> dict[str, object]:
        obj: dict[str, object] = {}
        for k, v in pairs:
            if k in obj:
                dup_keys.append(k)
            obj[k] = v
        return obj

    try:
        raw = json.loads(path.read_text(encoding="utf-8"), object_pairs_hook=detect_duplicates)
    except Exception as exc:
        return {}, [f"{path.name}: invalid JSON ({exc})"]

    for dup in dup_keys:
        errors.append(f"{path.name}: duplicate key {dup!r}")

    if not isinstance(raw, dict):
        return {}, [f"{path.name}: root must be a JSON object"]

    catalog: dict[str, str] = {}
    for k, v in raw.items():
        if not isinstance(k, str) or not k.strip():
            errors.append(f"{path.name}: invalid empty or non-string key {k!r}")
            continue
        if not isinstance(v, str):
            errors.append(f"{path.name}: key {k!r} must map to a string, got {type(v).__name__}")
            continue
        if not v.strip():
            errors.append(f"{path.name}: key {k!r} has an empty translation")
            continue
        catalog[k] = v
    return catalog, errors


def check_source_mappings(repo_root: Path, base: dict[str, str]) -> list[str]:
    errors: list[str] = []
    base_keys = set(base.keys())
    base_values = set(base.values())

    go_ui_dir = repo_root / "Go" / "settings-center" / "ui"
    if go_ui_dir.is_dir():
        for path in sorted(go_ui_dir.glob("*.go")):
            if path.name.endswith("_test.go"):
                continue
            cleaned = _strip_line_comments(path.read_text(encoding="utf-8"))
            for m in GO_UI_KEY_RE.finditer(cleaned):
                key = m.group(1)
                if key not in base_keys:
                    line_no = cleaned[: m.start()].count("\n") + 1
                    errors.append(f"{path.relative_to(repo_root)}:{line_no}: missing i18n key {key!r}")
            for m in GO_UI_CALL_RE.finditer(cleaned):
                fn, lit = m.group(1), m.group(2)
                try:
                    val = json.loads(f'"{lit}"')
                except Exception:
                    val = lit
                if CJK_RE.search(val) and val not in base_values:
                    line_no = cleaned[: m.start()].count("\n") + 1
                    errors.append(f"{path.relative_to(repo_root)}:{line_no}: unmapped CJK literal in {fn}: {val!r}")

    cpp_src_dir = repo_root / "Cpp" / "island-core" / "src"
    if cpp_src_dir.is_dir():
        for path in sorted(cpp_src_dir.rglob("*")):
            if path.suffix not in (".cpp", ".h", ".hpp"):
                continue
            cleaned = _strip_line_comments(path.read_text(encoding="utf-8", errors="ignore"))
            for m in CPP_TR_KEY_RE.finditer(cleaned):
                key = m.group(1)
                if key not in base_keys:
                    line_no = cleaned[: m.start()].count("\n") + 1
                    errors.append(f"{path.relative_to(repo_root)}:{line_no}: missing C++ i18n key {key!r}")

    return errors


def extract_placeholders(value: str) -> Counter[str]:
    # Ignore escaped literal percent signs (%%).
    cleaned = value.replace("%%", "")
    return Counter(PLACEHOLDER_RE.findall(cleaned))


def main() -> int:
    repo_root = Path(__file__).resolve().parent.parent
    locales_dir = repo_root / "Assets" / "Locales"
    if not locales_dir.is_dir():
        print(f"ERROR: locales directory not found: {locales_dir}", file=sys.stderr)
        return 1

    errors: list[str] = []
    catalogs: dict[str, dict[str, str]] = {}

    for req in REQUIRED_LOCALES:
        p = locales_dir / f"{req}.json"
        if not p.is_file():
            errors.append(f"Missing required locale catalog: {p}")

    for path in sorted(locales_dir.glob("*.json")):
        cat, cat_errors = load_catalog(path)
        errors.extend(cat_errors)
        catalogs[path.stem] = cat

    if "zh-CN" not in catalogs or "en-US" not in catalogs:
        for err in errors:
            print(f"ERROR: {err}", file=sys.stderr)
        return 1

    base_name = "zh-CN"
    base = catalogs[base_name]
    base_keys = set(base.keys())

    for name, cat in sorted(catalogs.items()):
        if name == base_name:
            continue
        other_keys = set(cat.keys())
        missing = sorted(base_keys - other_keys)
        extra = sorted(other_keys - base_keys)
        if missing:
            errors.append(
                f"{name}.json is missing {len(missing)} key(s) present in {base_name}.json: "
                + ", ".join(missing[:20])
                + (" ..." if len(missing) > 20 else "")
            )
        if extra:
            errors.append(
                f"{name}.json has {len(extra)} extra key(s) not in {base_name}.json: "
                + ", ".join(extra[:20])
                + (" ..." if len(extra) > 20 else "")
            )
        for key in sorted(base_keys & other_keys):
            p_base = extract_placeholders(base[key])
            p_other = extract_placeholders(cat[key])
            if p_base != p_other:
                errors.append(
                    f"Placeholder mismatch for key {key!r}: {base_name}={dict(p_base)} vs {name}={dict(p_other)}"
                )

    errors.extend(check_source_mappings(repo_root, base))

    if errors:
        for err in errors:
            print(f"ERROR: {err}", file=sys.stderr)
        return 1

    print(
        f"OK: verified {len(catalogs)} locale catalog(s) "
        f"({', '.join(sorted(catalogs.keys()))}) with {len(base_keys)} keys each."
    )
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
