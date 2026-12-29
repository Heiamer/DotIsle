"""Static security, provenance & CTest build-coverage gate for DotIsle GitHub Actions workflows.

Verifies:
1. No `.github/workflows/*.yml` step interpolates `${{ ... }}` directly inside a `run:` script.
2. Release workflows (`windows-cpp-release.yml`, `publish-release-mirrors.yml`) pass untrusted
   inputs/refs through `env:` and validate them with strict `\\A...\\z` whitelist regexes.
3. `publish-release-mirrors.yml` enforces `-rc` prerelease protection (refuses pushing RC
   packages to domestic mirrors and sets `--prerelease=true --latest=false` on GitHub releases).
4. All third-party/GitHub `uses:` action references across `.github/workflows/*.yml` are pinned
   to immutable 40-character lowercase commit SHAs.
5. `windows-cpp-release.yml` configures least-privilege OIDC permissions, SLSA build provenance
   attestations (`actions/attest-build-provenance`), and SHA-256 checksum verification + cache
   key binding for `innosetup-7.1.0-x64.exe`.
6. Every `python <script.py>` referenced by `.github/workflows/*.yml` exists in the repository.
7. Release and PR workflows that invoke `ctest` build 100% of the `add_test` targets registered
   in `Cpp/island-core/CMakeLists.txt` (zero omissions).
"""

from __future__ import annotations

import argparse
import re
import shlex
import sys
from dataclasses import dataclass, field
from pathlib import Path
from typing import Any

import yaml

TOOLS_DIR = Path(__file__).resolve().parent
if str(TOOLS_DIR) not in sys.path:
    sys.path.insert(0, str(TOOLS_DIR))

from verification_contract import configure_utf8_io

EXPR_RE = re.compile(r"\$\{\{\s*([^}]+?)\s*\}\}")
ACTION_SHA_PIN_RE = re.compile(r"\A[^@\s]+@[0-9a-f]{40}\Z")
SHA256_HEX_RE = re.compile(r"'([0-9a-f]{64})'")
VERSION_RE = re.compile(r"\A\d+\.\d+\.\d+(?:-rc[1-9]\d*)?\Z")
TAG_RE = re.compile(r"\Av\d+\.\d+\.\d+(?:-rc[1-9]\d*)?\Z")
CHANNELS_RE = re.compile(r"\A(?:gitee|gitcode)(?:,(?:gitee|gitcode))*\Z")
BOOL_INPUT_RE = re.compile(r"\A(?:|true|false)\Z")

ADD_TEST_RE = re.compile(
    r"add_test\(\s*NAME\s+([A-Za-z0-9_.-]+)\s+COMMAND\s+([A-Za-z0-9_.-]+)\b"
)
ADD_EXECUTABLE_RE = re.compile(
    r"add_executable\(\s*([A-Za-z0-9_.-]+)\s+([^)]*)\)",
    re.DOTALL,
)
ADD_DEPENDENCIES_RE = re.compile(
    r"add_dependencies\(\s*([A-Za-z0-9_.-]+)\s+([^)]+)\)",
    re.DOTALL,
)

CMAKE_BUILD_VALUE_FLAGS = frozenset({"--build", "--config", "--preset", "-j"})
PYTHON_SCRIPT_REF_RE = re.compile(
    r"(?:^|[;&|]\s*|\s)(?:python3?|py)\s+(?:-[A-Za-z]+\s+)*([A-Za-z0-9_./-]+\.py)\b",
    re.MULTILINE,
)


@dataclass
class CMakeCTestInfo:
    test_targets: dict[str, str] = field(default_factory=dict)
    excluded_from_all: set[str] = field(default_factory=set)
    dependencies: dict[str, set[str]] = field(default_factory=dict)


def is_valid_release_version(value: str) -> bool:
    return bool(VERSION_RE.fullmatch(value))


def is_valid_release_tag(value: str) -> bool:
    return bool(TAG_RE.fullmatch(value))


def is_valid_release_channels(value: str) -> bool:
    return bool(CHANNELS_RE.fullmatch(value))


def is_valid_bool_input(value: str) -> bool:
    return bool(BOOL_INPUT_RE.fullmatch(value))


def _iter_yaml_files(directory: Path) -> list[Path]:
    """Return sorted `.yml` and `.yaml` files (case-insensitive) directly inside `directory`."""
    return sorted(
        (
            path
            for path in directory.iterdir()
            if path.is_file() and path.suffix.lower() in (".yml", ".yaml")
        ),
        key=lambda p: p.name.lower(),
    )


def load_workflow_yaml(path: Path) -> dict[str, Any]:
    loaded = yaml.safe_load(path.read_text(encoding="utf-8"))
    if not isinstance(loaded, dict):
        raise TypeError(f"Workflow YAML must be a mapping: {path}")
    return loaded


def scan_workflow_run_interpolations(
    workflow_name: str, data: dict[str, Any]
) -> list[str]:
    """Return errors if any job step `run:` block contains `${{ ... }}` interpolation."""
    errors: list[str] = []
    jobs = data.get("jobs") or {}
    if not isinstance(jobs, dict):
        return [f"{workflow_name}: invalid jobs section"]

    for job_id, job in jobs.items():
        if not isinstance(job, dict):
            continue
        steps = job.get("steps") or []
        if not isinstance(steps, list):
            continue
        for idx, step in enumerate(steps, start=1):
            if not isinstance(step, dict):
                continue
            run_script = step.get("run")
            if not isinstance(run_script, str):
                continue
            step_name = step.get("name") or f"step #{idx}"
            for match in EXPR_RE.finditer(run_script):
                expr = match.group(1).strip()
                errors.append(
                    f"{workflow_name} [{job_id} / {step_name}]: "
                    f"forbidden inline expression `${{{{ {expr} }}}}` inside `run:` script"
                )
    return errors


def _find_step(data: dict[str, Any], job_id: str, step_name: str) -> dict[str, Any] | None:
    jobs = data.get("jobs") or {}
    job = jobs.get(job_id) if isinstance(jobs, dict) else None
    if not isinstance(job, dict):
        return None
    for step in job.get("steps") or []:
        if isinstance(step, dict) and step.get("name") == step_name:
            return step
    return None


def _eval_gha_concurrency_expr(
    expr: str, *, input_version: str, ref_name: str
) -> str:
    """Evaluate a restricted GitHub Actions expression used in concurrency.group."""
    env_vars = {
        "inputs.version": input_version,
        "github.ref_name": ref_name,
    }

    def eval_node(raw: str) -> Any:
        s = raw.strip()
        # Strip outer balanced parentheses.
        while s.startswith("(") and s.endswith(")"):
            depth = 0
            in_str = False
            balanced = True
            for idx, ch in enumerate(s):
                if ch == "'" and (idx == 0 or s[idx - 1] != "\\"):
                    in_str = not in_str
                elif not in_str:
                    if ch == "(":
                        depth += 1
                    elif ch == ")":
                        depth -= 1
                        if depth == 0 and idx < len(s) - 1:
                            balanced = False
                            break
            if balanced and depth == 0:
                s = s[1:-1].strip()
            else:
                break

        def split_top_level(text: str, op: str) -> list[str]:
            parts: list[str] = []
            depth = 0
            in_str = False
            start = 0
            i = 0
            op_len = len(op)
            while i < len(text):
                ch = text[i]
                if ch == "'" and (i == 0 or text[i - 1] != "\\"):
                    in_str = not in_str
                    i += 1
                    continue
                if not in_str:
                    if ch == "(":
                        depth += 1
                    elif ch == ")":
                        depth -= 1
                    elif depth == 0 and text[i : i + op_len] == op:
                        parts.append(text[start:i])
                        start = i + op_len
                        i += op_len
                        continue
                i += 1
            parts.append(text[start:])
            return parts

        # Lowest precedence: ||
        or_parts = split_top_level(s, "||")
        if len(or_parts) > 1:
            result: Any = ""
            for part in or_parts:
                result = eval_node(part)
                if result:
                    return result
            return result

        # Next precedence: &&
        and_parts = split_top_level(s, "&&")
        if len(and_parts) > 1:
            result = True
            for part in and_parts:
                result = eval_node(part)
                if not result:
                    return result
            return result

        # Function calls: startsWith(a, b) / format(fmt, a)
        func_match = re.fullmatch(r"([A-Za-z_][A-Za-z0-9_]*)\((.*)\)", s, re.DOTALL)
        if func_match:
            func_name = func_match.group(1)
            arg_parts = split_top_level(func_match.group(2), ",")
            args = [eval_node(a) for a in arg_parts]
            if func_name == "startsWith" and len(args) == 2:
                return str(args[0]).startswith(str(args[1]))
            if func_name == "format" and len(args) >= 1:
                fmt = str(args[0])
                for idx, val in enumerate(args[1:]):
                    fmt = fmt.replace(f"{{{idx}}}", str(val))
                return fmt
            raise ValueError(f"Unsupported GHA expression function: {func_name}")

        if len(s) >= 2 and s[0] == "'" and s[-1] == "'":
            return s[1:-1].replace("''", "'")
        if s in env_vars:
            return env_vars[s]
        raise ValueError(f"Unsupported GHA expression token: {s}")

    def replace_expr(match: re.Match[str]) -> str:
        return str(eval_node(match.group(1)))

    return re.sub(r"\$\{\{\s*(.*?)\s*\}\}", replace_expr, expr, flags=re.DOTALL)


def validate_release_concurrency(
    workflow_name: str, data: dict[str, Any]
) -> list[str]:
    """Verify `windows-cpp-release` normalizes `v` prefix in top-level concurrency.group."""
    if Path(workflow_name).stem != "windows-cpp-release":
        return []

    errors: list[str] = []
    concurrency = data.get("concurrency")
    if not isinstance(concurrency, dict):
        return [f"{workflow_name}: missing top-level `concurrency` configuration"]

    if concurrency.get("cancel-in-progress") is not False:
        errors.append(
            f"{workflow_name}: concurrency.cancel-in-progress must be explicitly false"
        )

    group = concurrency.get("group")
    if not isinstance(group, str) or not group.strip():
        errors.append(f"{workflow_name}: missing concurrency.group expression")
        return errors

    if re.search(r"\binputs\.version\s*\|\|\s*github\.ref_name\b", group):
        errors.append(
            f"{workflow_name}: concurrency.group uses unnormalized `inputs.version || github.ref_name`"
        )

    test_vectors = [
        ("6.0.1", "main", "windows-cpp-release-v6.0.1"),
        ("v6.0.1", "main", "windows-cpp-release-v6.0.1"),
        ("", "v6.0.1", "windows-cpp-release-v6.0.1"),
        ("6.0.1-rc1", "main", "windows-cpp-release-v6.0.1-rc1"),
        ("v6.0.1-rc1", "main", "windows-cpp-release-v6.0.1-rc1"),
        ("", "v6.0.1-rc1", "windows-cpp-release-v6.0.1-rc1"),
    ]
    for input_ver, ref_name, expected in test_vectors:
        try:
            actual = _eval_gha_concurrency_expr(
                group, input_version=input_ver, ref_name=ref_name
            )
        except ValueError as exc:
            errors.append(
                f"{workflow_name}: failed to evaluate concurrency.group ({exc})"
            )
            break
        if actual != expected:
            errors.append(
                f"{workflow_name}: concurrency.group mismatch for "
                f"(inputs.version={input_ver!r}, github.ref_name={ref_name!r}): "
                f"expected {expected!r}, got {actual!r}"
            )
    return errors


def _validate_bounded_timeout_env(
    workflow_name: str,
    job_id: str,
    step_name: str,
    env: dict[str, Any],
    key: str,
    max_seconds: int,
) -> list[str]:
    val = env.get(key)
    try:
        parsed = int(str(val).strip())
    except (TypeError, ValueError):
        return [
            f"{workflow_name} [{job_id} / {step_name}]: must set bounded integer {key} via env"
        ]
    if parsed <= 0 or parsed > max_seconds:
        return [
            f"{workflow_name} [{job_id} / {step_name}]: {key}={parsed} must be within 1..{max_seconds}"
        ]
    return []


def validate_release_env_hardening(
    workflow_name: str, data: dict[str, Any]
) -> list[str]:
    """Verify release workflows pass untrusted values via `env:` and validate with `\\A...\\z`."""
    errors: list[str] = []
    stem = Path(workflow_name).stem
    jobs = data.get("jobs") or {}

    if stem == "windows-cpp-release":
        ver_step = _find_step(
            data, "release", "Resolve release version and mirror availability"
        )
        if ver_step is None:
            errors.append(
                f"{workflow_name}: missing 'Resolve release version and mirror availability' step"
            )
        else:
            env = ver_step.get("env") or {}
            run_script = str(ver_step.get("run") or "")
            if env.get("RELEASE_INPUT_VERSION") != "${{ inputs.version }}":
                errors.append(
                    f"{workflow_name}: version step must bind RELEASE_INPUT_VERSION via env"
                )
            if env.get("RELEASE_REF_NAME") != "${{ github.ref_name }}":
                errors.append(
                    f"{workflow_name}: version step must bind RELEASE_REF_NAME via env"
                )
            if r"\A\d+\.\d+\.\d+(-rc[1-9]\d*)?\z" not in run_script:
                errors.append(
                    f"{workflow_name}: version step must validate input version with \\A...\\z regex"
                )
            if r"\Av\d+\.\d+\.\d+(-rc[1-9]\d*)?\z" not in run_script:
                errors.append(
                    f"{workflow_name}: version step must validate tag ref with \\Av...\\z regex"
                )

        gh_step_name = "Create or refresh GitHub draft release and upload public assets"
        gh_step = _find_step(data, "release", gh_step_name)
        if gh_step is None:
            errors.append(f"{workflow_name}: missing '{gh_step_name}' step")
        else:
            env = gh_step.get("env") or {}
            run_script = str(gh_step.get("run") or "")
            if env.get("REPLACE_EXISTING") != "${{ inputs.replace_existing }}":
                errors.append(
                    f"{workflow_name} [{gh_step_name}]: must bind REPLACE_EXISTING via env"
                )
            if r"\A(|true|false)\z" not in run_script:
                errors.append(
                    f"{workflow_name} [{gh_step_name}]: must validate REPLACE_EXISTING with \\A(|true|false)\\z"
                )

        for job_id, step_name in (
            ("mirror-gitee", "Publish to Gitee mirror"),
            ("mirror-gitcode", "Publish to GitCode mirror"),
        ):
            job = jobs.get(job_id) if isinstance(jobs, dict) else None
            if not isinstance(job, dict):
                errors.append(f"{workflow_name}: missing parallel mirror job '{job_id}'")
                continue
            timeout_min = job.get("timeout-minutes")
            if not isinstance(timeout_min, int) or timeout_min <= 0 or timeout_min > 30:
                errors.append(
                    f"{workflow_name} [{job_id}]: timeout-minutes must be an integer in 1..30"
                )
            if job.get("continue-on-error") is True:
                errors.append(f"{workflow_name} [{job_id}]: forbidden continue-on-error: true")
            step = _find_step(data, job_id, step_name)
            if step is None:
                errors.append(f"{workflow_name} [{job_id}]: missing '{step_name}' step")
                continue
            env = step.get("env") or {}
            run_script = str(step.get("run") or "")
            if env.get("REPLACE_EXISTING") != "${{ inputs.replace_existing }}":
                errors.append(
                    f"{workflow_name} [{job_id} / {step_name}]: must bind REPLACE_EXISTING via env"
                )
            if r"\A(|true|false)\z" not in run_script:
                errors.append(
                    f"{workflow_name} [{job_id} / {step_name}]: must validate REPLACE_EXISTING with \\A(|true|false)\\z"
                )
            errors.extend(
                _validate_bounded_timeout_env(
                    workflow_name, job_id, step_name, env, "DOTISLE_PUBLISH_TIMEOUT", 300
                )
            )
            errors.extend(
                _validate_bounded_timeout_env(
                    workflow_name, job_id, step_name, env, "DOTISLE_TAG_SYNC_TIMEOUT", 300
                )
            )

        if not isinstance(jobs.get("release-summary"), dict):
            errors.append(f"{workflow_name}: missing fail-closed 'release-summary' gate job")

    elif stem == "publish-release-mirrors":
        ver_step = _find_step(data, "prepare", "Resolve release version")
        if ver_step is None:
            errors.append(
                f"{workflow_name}: missing 'Resolve release version' step in 'prepare' job"
            )
        else:
            env = ver_step.get("env") or {}
            run_script = str(ver_step.get("run") or "")
            if env.get("RELEASE_INPUT_VERSION") != "${{ inputs.version }}":
                errors.append(
                    f"{workflow_name}: version step must bind RELEASE_INPUT_VERSION via env"
                )
            if env.get("RELEASE_CHANNELS") != "${{ inputs.channels }}":
                errors.append(
                    f"{workflow_name}: version step must bind RELEASE_CHANNELS via env"
                )
            if env.get("REPLACE_EXISTING") != "${{ inputs.replace }}":
                errors.append(
                    f"{workflow_name}: version step must bind REPLACE_EXISTING via env"
                )
            if r"\A\d+\.\d+\.\d+(-rc[1-9]\d*)?\z" not in run_script:
                errors.append(
                    f"{workflow_name}: version step must validate input version with \\A...\\z regex"
                )
            if r"\A(gitee|gitcode)(,(gitee|gitcode))*\z" not in run_script:
                errors.append(
                    f"{workflow_name}: version step must validate RELEASE_CHANNELS with strict whitelist"
                )
            if r"\A(|true|false)\z" not in run_script:
                errors.append(
                    f"{workflow_name}: version step must validate REPLACE_EXISTING with \\A(|true|false)\\z"
                )

        for job_id, step_name in (
            ("mirror-gitee", "Publish to Gitee mirror"),
            ("mirror-gitcode", "Publish to GitCode mirror"),
        ):
            job = jobs.get(job_id) if isinstance(jobs, dict) else None
            if not isinstance(job, dict):
                errors.append(f"{workflow_name}: missing parallel mirror job '{job_id}'")
                continue
            timeout_min = job.get("timeout-minutes")
            if not isinstance(timeout_min, int) or timeout_min <= 0 or timeout_min > 30:
                errors.append(
                    f"{workflow_name} [{job_id}]: timeout-minutes must be an integer in 1..30"
                )
            if job.get("continue-on-error") is True:
                errors.append(f"{workflow_name} [{job_id}]: forbidden continue-on-error: true")
            step = _find_step(data, job_id, step_name)
            if step is None:
                errors.append(f"{workflow_name} [{job_id}]: missing '{step_name}' step")
                continue
            env = step.get("env") or {}
            run_script = str(step.get("run") or "")
            if env.get("REPLACE_EXISTING") != "${{ inputs.replace }}":
                errors.append(
                    f"{workflow_name} [{job_id} / {step_name}]: must bind REPLACE_EXISTING via env"
                )
            if r"\A(|true|false)\z" not in run_script:
                errors.append(
                    f"{workflow_name} [{job_id} / {step_name}]: must validate REPLACE_EXISTING with \\A(|true|false)\\z"
                )
            errors.extend(
                _validate_bounded_timeout_env(
                    workflow_name, job_id, step_name, env, "DOTISLE_PUBLISH_TIMEOUT", 300
                )
            )
            errors.extend(
                _validate_bounded_timeout_env(
                    workflow_name, job_id, step_name, env, "DOTISLE_TAG_SYNC_TIMEOUT", 300
                )
            )

        if not isinstance(jobs.get("mirrors-summary"), dict):
            errors.append(f"{workflow_name}: missing fail-closed 'mirrors-summary' gate job")

    return errors


def validate_action_sha_pinning(
    workflow_name: str, data: dict[str, Any]
) -> list[str]:
    """Verify every remote `uses:` reference is pinned to a 40-char lowercase commit SHA."""
    errors: list[str] = []
    jobs = data.get("jobs") or {}
    if not isinstance(jobs, dict):
        return [f"{workflow_name}: invalid jobs section"]

    for job_id, job in jobs.items():
        if not isinstance(job, dict):
            continue
        job_uses = job.get("uses")
        if isinstance(job_uses, str):
            ref = job_uses.strip()
            if not ref.startswith("./") and not ACTION_SHA_PIN_RE.fullmatch(ref):
                errors.append(
                    f"{workflow_name} [{job_id}]: reusable workflow `{ref}` must be pinned to a 40-character lowercase commit SHA"
                )
        steps = job.get("steps") or []
        if not isinstance(steps, list):
            continue
        for idx, step in enumerate(steps, start=1):
            if not isinstance(step, dict):
                continue
            uses = step.get("uses")
            if not isinstance(uses, str):
                continue
            ref = uses.strip()
            if ref.startswith("./") or ref.startswith("docker://"):
                continue
            if not ACTION_SHA_PIN_RE.fullmatch(ref):
                step_name = step.get("name") or f"step #{idx}"
                errors.append(
                    f"{workflow_name} [{job_id} / {step_name}]: "
                    f"action `{ref}` must be pinned to a 40-character lowercase commit SHA"
                )
    return errors


def validate_release_rc_guard(
    workflow_name: str, data: dict[str, Any]
) -> list[str]:
    """Verify `publish-release-mirrors` guards against publishing `-rc` builds as production."""
    if Path(workflow_name).stem != "publish-release-mirrors":
        return []

    errors: list[str] = []
    ver_step = _find_step(data, "prepare", "Resolve release version")
    if ver_step is None:
        errors.append(f"{workflow_name}: missing 'Resolve release version' step in 'prepare' job")
    else:
        ver_run = str(ver_step.get("run") or "")
        if "PRERELEASE=" not in ver_run or "-rc" not in ver_run:
            errors.append(
                f"{workflow_name} [prepare / Resolve release version]: must export PRERELEASE based on '-rc'"
            )

    guard_step = _find_step(
        data, "prepare", "Enforce RC prerelease guard for domestic mirrors"
    )
    if guard_step is None:
        errors.append(
            f"{workflow_name}: missing 'Enforce RC prerelease guard for domestic mirrors' step"
        )
    else:
        guard_run = str(guard_step.get("run") or "")
        if not re.search(
            r"if\s*\([^)]*-rc[^)]*\)\s*\{[^}]*throw\b",
            guard_run,
            re.IGNORECASE | re.DOTALL,
        ):
            errors.append(
                f"{workflow_name} [prepare / Enforce RC prerelease guard for domestic mirrors]: "
                "must refuse '-rc' prerelease versions with `throw`"
            )

    for job_id, step_name in (
        ("mirror-gitee", "Publish to Gitee mirror"),
        ("mirror-gitcode", "Publish to GitCode mirror"),
    ):
        pub_step = _find_step(data, job_id, step_name)
        if pub_step is None:
            errors.append(f"{workflow_name}: missing '{step_name}' step in '{job_id}' job")
            continue
        pub_run = str(pub_step.get("run") or "")
        rc_guard_match = re.search(
            r"if\s*\([^)]*-rc[^)]*\)\s*\{[^}]*throw\b",
            pub_run,
            re.IGNORECASE | re.DOTALL,
        )
        invoke_idx = pub_run.find("build/publish_release_channels.py")
        if rc_guard_match is None:
            errors.append(
                f"{workflow_name} [{job_id} / {step_name}]: "
                "must refuse '-rc' prerelease versions with `throw`"
            )
        elif invoke_idx != -1 and rc_guard_match.start() > invoke_idx:
            errors.append(
                f"{workflow_name} [{job_id} / {step_name}]: "
                "'-rc' refusal guard must run before build/publish_release_channels.py"
            )

    gh_step = _find_step(
        data, "prepare", "Publish the GitHub release when it is still a draft"
    )
    if gh_step is None:
        errors.append(
            f"{workflow_name}: missing 'Publish the GitHub release when it is still a draft' step"
        )
    else:
        gh_run = str(gh_step.get("run") or "")
        if "--prerelease=true --latest=false" not in gh_run:
            errors.append(
                f"{workflow_name} [prepare / Publish the GitHub release when it is still a draft]: "
                "must set `--prerelease=true --latest=false` for '-rc' releases"
            )
        if "-rc" not in gh_run and "PRERELEASE" not in gh_run:
            errors.append(
                f"{workflow_name} [prepare / Publish the GitHub release when it is still a draft]: "
                "must branch on PRERELEASE / '-rc' before editing GitHub release"
            )

    return errors


def validate_inno_setup_checksum(
    workflow_name: str, data: dict[str, Any]
) -> list[str]:
    """Verify `windows-cpp-release` validates Inno Setup SHA-256 and binds it into cache key."""
    if Path(workflow_name).stem != "windows-cpp-release":
        return []

    errors: list[str] = []
    cache_step = _find_step(data, "build", "Cache Inno Setup 7.1.0")
    prep_step = _find_step(data, "build", "Prepare Inno Setup 6/7 and 7-Zip")

    if prep_step is None:
        return [
            "windows-cpp-release.yml [build]: missing 'Prepare Inno Setup 6/7 and 7-Zip' step"
        ]

    prep_run = str(prep_step.get("run") or "")
    if "Get-FileHash" not in prep_run or "SHA256" not in prep_run:
        errors.append(
            "windows-cpp-release.yml [Prepare Inno Setup 6/7 and 7-Zip]: "
            "must verify downloaded innosetup-7.1.0-x64.exe with Get-FileHash -Algorithm SHA256"
        )
    hash_match = SHA256_HEX_RE.search(prep_run)
    if hash_match is None:
        errors.append(
            "windows-cpp-release.yml [Prepare Inno Setup 6/7 and 7-Zip]: "
            "missing pinned 64-character lowercase SHA-256 digest for innosetup-7.1.0-x64.exe"
        )

    if cache_step is None:
        errors.append(
            "windows-cpp-release.yml [build]: missing 'Cache Inno Setup 7.1.0' step"
        )
    else:
        cache_key = str((cache_step.get("with") or {}).get("key") or "")
        if hash_match is not None:
            expected_prefix = hash_match.group(1)[:16]
            if expected_prefix not in cache_key:
                errors.append(
                    "windows-cpp-release.yml [Cache Inno Setup 7.1.0]: "
                    f"cache key `{cache_key}` must include SHA-256 prefix `{expected_prefix}`"
                )
        elif not re.search(r"-[0-9a-f]{16}\b", cache_key):
            errors.append(
                "windows-cpp-release.yml [Cache Inno Setup 7.1.0]: "
                f"cache key `{cache_key}` must include a 16-char SHA-256 prefix"
            )

    return errors


def validate_release_provenance(
    workflow_name: str, data: dict[str, Any]
) -> list[str]:
    """Verify `windows-cpp-release` configures OIDC permissions and SLSA build provenance."""
    if Path(workflow_name).stem != "windows-cpp-release":
        return []

    errors: list[str] = []
    jobs = data.get("jobs") or {}
    build_job = jobs.get("build") if isinstance(jobs, dict) else None
    if not isinstance(build_job, dict):
        return ["windows-cpp-release.yml: missing 'build' job for provenance attestation"]

    perms = build_job.get("permissions") or {}
    if not isinstance(perms, dict):
        perms = {}
    if perms.get("contents") != "read":
        errors.append("windows-cpp-release.yml [build]: permissions.contents must remain 'read'")
    if perms.get("id-token") != "write":
        errors.append("windows-cpp-release.yml [build]: missing permissions.id-token: write for OIDC attestation")
    if perms.get("attestations") != "write":
        errors.append("windows-cpp-release.yml [build]: missing permissions.attestations: write for provenance")

    attest_steps = [
        step
        for step in (build_job.get("steps") or [])
        if isinstance(step, dict)
        and str(step.get("uses") or "").startswith("actions/attest-build-provenance@")
    ]
    if not attest_steps:
        errors.append(
            "windows-cpp-release.yml [build]: missing `actions/attest-build-provenance` step"
        )
        return errors

    subject_path = str((attest_steps[0].get("with") or {}).get("subject-path") or "")
    for required_glob in (
        "publish/public-release/*.7z",
        "publish/public-release/*.zip",
        "publish/public-release/*.exe",
    ):
        if required_glob not in subject_path:
            errors.append(
                f"windows-cpp-release.yml [build]: attest-build-provenance subject-path missing `{required_glob}`"
            )
    return errors


def verify_workflow_script_references(
    workflow_name: str, data: dict[str, Any], repo_root: Path
) -> list[str]:
    """Verify every `python <path.py>` referenced in workflow steps exists in the repository."""
    errors: list[str] = []
    jobs = data.get("jobs") or {}
    if not isinstance(jobs, dict):
        return [f"{workflow_name}: invalid jobs section"]

    for job_id, job in jobs.items():
        if not isinstance(job, dict):
            continue
        for idx, step in enumerate(job.get("steps") or [], start=1):
            if not isinstance(step, dict):
                continue
            run_script = step.get("run")
            if not isinstance(run_script, str):
                continue
            step_name = step.get("name") or f"step #{idx}"
            for match in PYTHON_SCRIPT_REF_RE.finditer(run_script):
                script_rel = match.group(1).strip()
                if not (repo_root / script_rel).is_file():
                    errors.append(
                        f"{workflow_name} [{job_id} / {step_name}]: "
                        f"referenced Python script does not exist: `{script_rel}`"
                    )
    return errors


def parse_cmake_ctest_targets(cmake_text: str) -> CMakeCTestInfo:
    """Parse `add_test`, `add_executable(..., EXCLUDE_FROM_ALL)`, and `add_dependencies`."""
    # Strip `#` comments line by line so commented-out lines are ignored.
    cleaned_lines = [line.split("#", 1)[0] for line in cmake_text.splitlines()]
    cleaned = "\n".join(cleaned_lines)

    info = CMakeCTestInfo()
    for match in ADD_TEST_RE.finditer(cleaned):
        test_name, target = match.group(1), match.group(2)
        info.test_targets[test_name] = target

    for match in ADD_EXECUTABLE_RE.finditer(cleaned):
        target, args = match.group(1), match.group(2)
        tokens = args.split()
        if "EXCLUDE_FROM_ALL" in tokens:
            info.excluded_from_all.add(target)

    for match in ADD_DEPENDENCIES_RE.finditer(cleaned):
        target = match.group(1)
        deps = [tok for tok in match.group(2).split() if tok]
        info.dependencies.setdefault(target, set()).update(deps)

    return info


def _parse_cmake_build_targets(command_line: str) -> tuple[bool, set[str]]:
    """Return `(builds_all_default_targets, explicit_targets)` for a `cmake --build` line."""
    tokens = shlex.split(command_line, posix=True)
    explicit_targets: set[str] = set()
    has_target_flag = False
    i = 0
    while i < len(tokens):
        tok = tokens[i]
        if tok in ("--target", "-t"):
            has_target_flag = True
            i += 1
            while i < len(tokens) and not tokens[i].startswith("-"):
                explicit_targets.add(tokens[i])
                i += 1
            continue
        if tok.startswith("--target="):
            has_target_flag = True
            val = tok.split("=", 1)[1]
            if val:
                explicit_targets.add(val)
            i += 1
            continue
        if tok in CMAKE_BUILD_VALUE_FLAGS:
            i += 2
            continue
        i += 1
    return (not has_target_flag), explicit_targets


def _expand_dependencies(
    roots: set[str], dependencies: dict[str, set[str]]
) -> set[str]:
    visited = set(roots)
    stack = list(roots)
    while stack:
        cur = stack.pop()
        for dep in dependencies.get(cur, ()):
            if dep not in visited:
                visited.add(dep)
                stack.append(dep)
    return visited


def verify_workflow_ctest_coverage(
    workflow_name: str, data: dict[str, Any], cmake_info: CMakeCTestInfo
) -> list[str]:
    """Verify every step running `ctest` builds 100% of registered CMake CTest targets."""
    errors: list[str] = []
    if not cmake_info.test_targets:
        return [f"{workflow_name}: no add_test targets parsed from CMakeLists.txt"]

    required_targets = set(cmake_info.test_targets.values())
    jobs = data.get("jobs") or {}
    if not isinstance(jobs, dict):
        return [f"{workflow_name}: invalid jobs section"]

    for job_id, job in jobs.items():
        if not isinstance(job, dict):
            continue
        for idx, step in enumerate(job.get("steps") or [], start=1):
            if not isinstance(step, dict):
                continue
            run_script = step.get("run")
            if not isinstance(run_script, str):
                continue
            if not re.search(r"(?m)^\s*ctest\b", run_script):
                continue

            step_name = step.get("name") or f"step #{idx}"
            # Join PowerShell backtick line continuations before scanning `cmake --build`.
            joined = re.sub(r"`\r?\n\s*", " ", run_script)
            build_lines = [
                line.strip()
                for line in joined.splitlines()
                if re.match(r"^\s*cmake\s+--build\b", line)
            ]
            if not build_lines:
                errors.append(
                    f"{workflow_name} [{job_id} / {step_name}]: runs `ctest` without `cmake --build`"
                )
                continue

            builds_all = False
            explicit_targets: set[str] = set()
            for bline in build_lines:
                is_all, targets = _parse_cmake_build_targets(bline)
                if is_all:
                    builds_all = True
                else:
                    explicit_targets.update(targets)

            if builds_all:
                excluded = sorted(required_targets & cmake_info.excluded_from_all)
                if excluded:
                    errors.append(
                        f"{workflow_name} [{job_id} / {step_name}]: full build omits EXCLUDE_FROM_ALL CTest targets: {', '.join(excluded)}"
                    )
            else:
                covered = _expand_dependencies(explicit_targets, cmake_info.dependencies)
                missing = sorted(required_targets - covered)
                if missing:
                    errors.append(
                        f"{workflow_name} [{job_id} / {step_name}]: `--target` build omits {len(missing)} CTest target(s): {', '.join(missing)}"
                    )
    return errors


def validate_workflow_template_sync(repo_root: Path) -> list[str]:
    """Verify `.github/workflows/*.{yml,yaml}` stay byte-synchronized with `tools/ci-templates/`."""
    errors: list[str] = []
    workflows_dir = repo_root / ".github" / "workflows"
    templates_dir = repo_root / "tools" / "ci-templates"
    if not templates_dir.is_dir():
        return errors

    for tpl_path in _iter_yaml_files(templates_dir):
        wf_path = workflows_dir / tpl_path.name
        if not wf_path.is_file():
            continue
        wf_norm = wf_path.read_text(encoding="utf-8", errors="replace").replace("\r\n", "\n")
        tpl_norm = tpl_path.read_text(encoding="utf-8", errors="replace").replace("\r\n", "\n")
        if wf_norm != tpl_norm:
            errors.append(
                f"workflow/template drift: `.github/workflows/{tpl_path.name}` != `tools/ci-templates/{tpl_path.name}`"
            )
    return errors


def run_all_checks(repo_root: Path) -> tuple[bool, list[str]]:
    errors: list[str] = []
    workflows_dir = repo_root / ".github" / "workflows"
    cmake_path = repo_root / "Cpp" / "island-core" / "CMakeLists.txt"

    if not workflows_dir.is_dir():
        return False, [f"Missing workflows directory: {workflows_dir}"]
    if not cmake_path.is_file():
        return False, [f"Missing CMakeLists.txt: {cmake_path}"]

    cmake_info = parse_cmake_ctest_targets(cmake_path.read_text(encoding="utf-8"))
    workflow_files = _iter_yaml_files(workflows_dir)
    if not workflow_files:
        return False, [f"No workflow YAML files found in {workflows_dir}"]

    for wf_path in workflow_files:
        try:
            data = load_workflow_yaml(wf_path)
        except (OSError, TypeError, ValueError, yaml.YAMLError) as exc:
            errors.append(f"{wf_path.name}: failed to parse YAML: {exc}")
            continue
        errors.extend(scan_workflow_run_interpolations(wf_path.name, data))
        errors.extend(validate_action_sha_pinning(wf_path.name, data))
        errors.extend(validate_release_concurrency(wf_path.name, data))
        errors.extend(validate_release_env_hardening(wf_path.name, data))
        errors.extend(validate_release_rc_guard(wf_path.name, data))
        errors.extend(validate_inno_setup_checksum(wf_path.name, data))
        errors.extend(validate_release_provenance(wf_path.name, data))
        errors.extend(verify_workflow_script_references(wf_path.name, data, repo_root))
        errors.extend(verify_workflow_ctest_coverage(wf_path.name, data, cmake_info))

    errors.extend(validate_workflow_template_sync(repo_root))
    return (len(errors) == 0), errors


def main(argv: list[str] | None = None) -> int:
    configure_utf8_io()
    parser = argparse.ArgumentParser(
        description="Validate GitHub Actions release workflow security and CTest target coverage."
    )
    parser.add_argument(
        "--repo-root",
        type=Path,
        default=Path(__file__).resolve().parent.parent,
        help="Repository root path (defaults to parent of tools/).",
    )
    args = parser.parse_args(argv)
    passed, errors = run_all_checks(args.repo_root.resolve())
    if passed:
        print("Release workflow security & CTest coverage gate: PASS")
        return 0
    print("Release workflow security & CTest coverage gate: FAIL")
    for err in errors:
        print(f"  - {err}")
    return 1


if __name__ == "__main__":
    raise SystemExit(main())
