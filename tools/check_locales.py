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


def load_catalog(path: Path) -> tuple[dict[str, str], list[str]]:
    errors: list[str] = []
    try:
        raw = json.loads(path.read_text(encoding="utf-8"))
    except Exception as exc:
        return {}, [f"{path.name}: invalid JSON ({exc})"]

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
                    f"Placeholder mismatch for key {key!r}: "
                    f"{base_name}={dict(p_base)} vs {name}={dict(p_other)}"
                )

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
