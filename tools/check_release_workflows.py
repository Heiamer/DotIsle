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
CONTINUE_ON_ERROR_TRUE_RE = re.compile(
    r"""^\s*["']?\s*(?:true|\$\{\{[^}\n]*\btrue\b[^}\n]*\}\})\s*["']?\s*$""",
    re.IGNORECASE,
)
IF_FALSE_RE = re.compile(
    r"""^\s*["']?\s*(?:false|\$\{\{[^}\n]*\bfalse\b[^}\n]*\}\})\s*["']?\s*$""",
    re.IGNORECASE,
)
SHELL_SWALLOW_RE = re.compile(
    r"\|\|\s*(?:(?:/usr)?(?:/bin/)?true\b|:(?=\s|$|[;&)])|exit\s+0\b)"
    r"|(?:^\s*|[;&|]\s*)exit\s+0\b"
    r"|(?:^\s*|[;&|]\s*)set\s+(?:\+[A-Za-z]*e[A-Za-z]*\b|\+o\s+errexit\b)",
    re.IGNORECASE,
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


def validate_release_env_hardening(
    workflow_name: str, data: dict[str, Any]
) -> list[str]:
    """Verify release workflows pass untrusted values via `env:` and validate with `\\A...\\z`."""
    errors: list[str] = []
    if workflow_name == "windows-cpp-release.yml":
        for job_id in ("build", "release"):
            ver_step = _find_step(
                data, job_id, "Resolve release version and mirror availability"
            )
            if ver_step is None:
                errors.append(
                    f"windows-cpp-release.yml [{job_id}]: missing 'Resolve release version and mirror availability' step"
                )
            else:
                env = ver_step.get("env") or {}
                run_script = str(ver_step.get("run") or "")
                if env.get("RELEASE_INPUT_VERSION") != "${{ inputs.version }}":
                    errors.append(
                        f"windows-cpp-release.yml [{job_id}]: version step must bind RELEASE_INPUT_VERSION via env"
                    )
                if env.get("RELEASE_REF_NAME") != "${{ github.ref_name }}":
                    errors.append(
                        f"windows-cpp-release.yml [{job_id}]: version step must bind RELEASE_REF_NAME via env"
                    )
                if r"\A\d+\.\d+\.\d+(-rc[1-9]\d*)?\z" not in run_script:
                    errors.append(
                        f"windows-cpp-release.yml [{job_id}]: version step must validate input version with \\A...\\z regex"
                    )
                if r"\Av\d+\.\d+\.\d+(-rc[1-9]\d*)?\z" not in run_script:
                    errors.append(
                        f"windows-cpp-release.yml [{job_id}]: version step must validate tag ref with \\Av...\\z regex"
                    )

        for step_name in (
            "Create or refresh GitHub draft release and upload public assets",
            "Publish to GitCode and Gitee mirrors (Three-Mirror Convention)",
        ):
            step = _find_step(data, "release", step_name)
            if step is None:
                errors.append(f"windows-cpp-release.yml: missing '{step_name}' step")
                continue
            env = step.get("env") or {}
            run_script = str(step.get("run") or "")
            if env.get("REPLACE_EXISTING") != "${{ inputs.replace_existing }}":
                errors.append(
                    f"windows-cpp-release.yml [{step_name}]: must bind REPLACE_EXISTING via env"
                )
            if r"\A(|true|false)\z" not in run_script:
                errors.append(
                    f"windows-cpp-release.yml [{step_name}]: must validate REPLACE_EXISTING with \\A(|true|false)\\z"
                )

    elif workflow_name == "publish-release-mirrors.yml":
        ver_step = _find_step(data, "mirrors", "Resolve release version")
        if ver_step is None:
            errors.append(
                "publish-release-mirrors.yml: missing 'Resolve release version' step"
            )
        else:
            env = ver_step.get("env") or {}
            run_script = str(ver_step.get("run") or "")
            if env.get("RELEASE_INPUT_VERSION") != "${{ inputs.version }}":
                errors.append(
                    "publish-release-mirrors.yml: version step must bind RELEASE_INPUT_VERSION via env"
                )
            if r"\A\d+\.\d+\.\d+(-rc[1-9]\d*)?\z" not in run_script:
                errors.append(
                    "publish-release-mirrors.yml: version step must validate input version with \\A...\\z regex"
                )

        pub_step = _find_step(data, "mirrors", "Publish to Gitee and GitCode mirrors")
        if pub_step is None:
            errors.append(
                "publish-release-mirrors.yml: missing 'Publish to Gitee and GitCode mirrors' step"
            )
        else:
            env = pub_step.get("env") or {}
            run_script = str(pub_step.get("run") or "")
            if env.get("RELEASE_CHANNELS") != "${{ inputs.channels }}":
                errors.append(
                    "publish-release-mirrors.yml: publish step must bind RELEASE_CHANNELS via env"
                )
            if env.get("REPLACE_EXISTING") != "${{ inputs.replace }}":
                errors.append(
                    "publish-release-mirrors.yml: publish step must bind REPLACE_EXISTING via env"
                )
            if r"\A(gitee|gitcode)(,(gitee|gitcode))*\z" not in run_script:
                errors.append(
                    "publish-release-mirrors.yml: publish step must validate RELEASE_CHANNELS with strict whitelist"
                )
            if r"\A(|true|false)\z" not in run_script:
                errors.append(
                    "publish-release-mirrors.yml: publish step must validate REPLACE_EXISTING with \\A(|true|false)\\z"
                )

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
    """Verify `publish-release-mirrors.yml` guards against publishing `-rc` builds as production."""
    if workflow_name != "publish-release-mirrors.yml":
        return []

    errors: list[str] = []
    ver_step = _find_step(data, "mirrors", "Resolve release version")
    if ver_step is None:
        errors.append("publish-release-mirrors.yml: missing 'Resolve release version' step")
    else:
        ver_run = str(ver_step.get("run") or "")
        if "PRERELEASE=" not in ver_run or "-rc" not in ver_run:
            errors.append(
                "publish-release-mirrors.yml [Resolve release version]: must export PRERELEASE based on '-rc'"
            )

    pub_step = _find_step(data, "mirrors", "Publish to Gitee and GitCode mirrors")
    if pub_step is None:
        errors.append(
            "publish-release-mirrors.yml: missing 'Publish to Gitee and GitCode mirrors' step"
        )
    else:
        pub_run = str(pub_step.get("run") or "")
        rc_guard_match = re.search(
            r"if\s*\([^)]*-rc[^)]*\)\s*\{[^}]*throw\b",
            pub_run,
            re.IGNORECASE | re.DOTALL,
        )
        invoke_idx = pub_run.find("build/publish_release_channels.py")
        if rc_guard_match is None:
            errors.append(
                "publish-release-mirrors.yml [Publish to Gitee and GitCode mirrors]: "
                "must refuse '-rc' prerelease versions with `throw`"
            )
        elif invoke_idx != -1 and rc_guard_match.start() > invoke_idx:
            errors.append(
                "publish-release-mirrors.yml [Publish to Gitee and GitCode mirrors]: "
                "'-rc' refusal guard must run before build/publish_release_channels.py"
            )

    gh_step = _find_step(
        data, "mirrors", "Publish the GitHub release when it is still a draft"
    )
    if gh_step is None:
        errors.append(
            "publish-release-mirrors.yml: missing 'Publish the GitHub release when it is still a draft' step"
        )
    else:
        gh_run = str(gh_step.get("run") or "")
        if "--prerelease=true --latest=false" not in gh_run:
            errors.append(
                "publish-release-mirrors.yml [Publish the GitHub release when it is still a draft]: "
                "must set `--prerelease=true --latest=false` for '-rc' releases"
            )
        if "-rc" not in gh_run and "PRERELEASE" not in gh_run:
            errors.append(
                "publish-release-mirrors.yml [Publish the GitHub release when it is still a draft]: "
                "must branch on PRERELEASE / '-rc' before editing GitHub release"
            )

    return errors


def validate_inno_setup_checksum(
    workflow_name: str, data: dict[str, Any]
) -> list[str]:
    """Verify `windows-cpp-release.yml` validates Inno Setup SHA-256 and binds it into cache key."""
    if workflow_name != "windows-cpp-release.yml":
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
    """Verify `windows-cpp-release.yml` configures OIDC permissions and SLSA build provenance."""
    if workflow_name != "windows-cpp-release.yml":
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


def validate_workflow_anti_weakening(
    workflow_name: str, data: dict[str, Any]
) -> list[str]:
    """Reject continue-on-error: true, if: false, and shell error-swallowing across workflow jobs/steps."""
    errors: list[str] = []
    jobs = data.get("jobs") or {}
    if not isinstance(jobs, dict):
        return [f"{workflow_name}: invalid jobs section"]

    for job_id, job in jobs.items():
        if not isinstance(job, dict):
            continue
        job_coe = job.get("continue-on-error")
        if job_coe is True or (isinstance(job_coe, str) and CONTINUE_ON_ERROR_TRUE_RE.fullmatch(job_coe)):
            errors.append(
                f"{workflow_name} [{job_id}]: forbidden job-level `continue-on-error: {job_coe!r}`"
            )
        job_if = job.get("if")
        if job_if is False or (isinstance(job_if, str) and IF_FALSE_RE.fullmatch(job_if)):
            errors.append(
                f"{workflow_name} [{job_id}]: forbidden job-level `if: {job_if!r}` disabling checks"
            )

        steps = job.get("steps") or []
        if not isinstance(steps, list):
            continue
        for idx, step in enumerate(steps, start=1):
            if not isinstance(step, dict):
                continue
            step_name = step.get("name") or f"step #{idx}"
            step_coe = step.get("continue-on-error")
            if step_coe is True or (isinstance(step_coe, str) and CONTINUE_ON_ERROR_TRUE_RE.fullmatch(step_coe)):
                errors.append(
                    f"{workflow_name} [{job_id} / {step_name}]: forbidden `continue-on-error: {step_coe!r}`"
                )
            step_if = step.get("if")
            if step_if is False or (isinstance(step_if, str) and IF_FALSE_RE.fullmatch(step_if)):
                errors.append(
                    f"{workflow_name} [{job_id} / {step_name}]: forbidden `if: {step_if!r}` disabling step"
                )
            run_script = step.get("run")
            if isinstance(run_script, str):
                for line in run_script.splitlines():
                    stripped = line.strip()
                    if not stripped or stripped.startswith("#"):
                        continue
                    if SHELL_SWALLOW_RE.search(line):
                        errors.append(
                            f"{workflow_name} [{job_id} / {step_name}]: forbidden shell error-swallowing "
                            f"pattern in `run:`: {stripped[:100]}"
                        )
    return errors


def validate_mirror_workflow_permissions(
    workflow_name: str, data: dict[str, Any]
) -> list[str]:
    """Audit `publish-release-mirrors.yml` so `contents: write` is isolated from mirror secret steps."""
    if workflow_name != "publish-release-mirrors.yml":
        return []

    findings: list[str] = []
    top_perms = data.get("permissions")
    if isinstance(top_perms, dict) and top_perms.get("contents") == "write":
        findings.append(
            "publish-release-mirrors.yml: top-level permissions must not grant `contents: write`"
        )

    jobs = data.get("jobs") or {}
    if not isinstance(jobs, dict):
        return findings

    for job_id, job in jobs.items():
        if not isinstance(job, dict):
            continue
        perms = job.get("permissions") or {}
        if not isinstance(perms, dict) or perms.get("contents") != "write":
            continue
        steps = job.get("steps") or []
        uses_mirror_secrets = False
        for step in steps:
            if not isinstance(step, dict):
                continue
            env = step.get("env") or {}
            run_script = str(step.get("run") or "")
            if (
                (isinstance(env, dict) and ("GITEE_TOKEN" in env or "GITCODE_TOKEN" in env))
                or "publish_release_channels.py" in run_script
            ):
                uses_mirror_secrets = True
                break
        if uses_mirror_secrets:
            findings.append(
                f"publish-release-mirrors.yml [{job_id}]: job mixes `permissions.contents: write` "
                "with external mirror publishing (GITEE_TOKEN/GITCODE_TOKEN); isolate `contents: write` "
                "to a dedicated GitHub release publish job"
            )
    return findings


def validate_slsa_manifest_coverage(
    workflow_name: str, data: dict[str, Any]
) -> list[str]:
    """Audit `windows-cpp-release.yml` SLSA provenance subject-path for SHA-256 manifest coverage."""
    if workflow_name != "windows-cpp-release.yml":
        return []

    findings: list[str] = []
    jobs = data.get("jobs") or {}
    build_job = jobs.get("build") if isinstance(jobs, dict) else None
    if not isinstance(build_job, dict):
        return findings

    attest_steps = [
        step
        for step in (build_job.get("steps") or [])
        if isinstance(step, dict)
        and str(step.get("uses") or "").startswith("actions/attest-build-provenance@")
    ]
    if not attest_steps:
        return findings

    subject_path = str((attest_steps[0].get("with") or {}).get("subject-path") or "")
    has_manifest_glob = any(
        pat in subject_path
        for pat in (
            "publish/public-release/*-SHA256.txt",
            "publish/public-release/*.txt",
        )
    )
    if not has_manifest_glob:
        findings.append(
            "windows-cpp-release.yml [build]: attest-build-provenance subject-path does not cover "
            "SHA-256 manifests (`publish/public-release/*-SHA256.txt`)"
        )
    return findings


def validate_release_toolchain_pinning(
    workflow_name: str, data: dict[str, Any]
) -> list[str]:
    """Audit `windows-cpp-release.yml` for unpinned runner-preinstalled toolchains (Inno Setup / 7-Zip)."""
    if workflow_name != "windows-cpp-release.yml":
        return []

    findings: list[str] = []
    prep_step = _find_step(data, "build", "Prepare Inno Setup 6/7 and 7-Zip")
    if prep_step is None:
        return findings

    prep_run = str(prep_step.get("run") or "")
    if re.search(r"Program Files \(x86\)\\Inno Setup\s*6\\ISCC\.exe", prep_run, re.IGNORECASE):
        findings.append(
            "windows-cpp-release.yml [Prepare Inno Setup 6/7 and 7-Zip]: prefers unpinned runner-preinstalled "
            "Inno Setup 6 (`C:\\Program Files (x86)\\Inno Setup 6\\ISCC.exe`) over SHA-256-verified Inno Setup 7.1.0"
        )

    uses_preinstalled_7z = bool(
        re.search(r"Get-Command\s+7z\.exe|Program Files\\7-Zip\\7z\.exe", prep_run, re.IGNORECASE)
    )
    verifies_7z_hash = bool(
        re.search(r"Get-FileHash[^\n]*7z|7z[^\n]*Get-FileHash", prep_run, re.IGNORECASE)
    )
    if uses_preinstalled_7z and not verifies_7z_hash:
        findings.append(
            "windows-cpp-release.yml [Prepare Inno Setup 6/7 and 7-Zip]: uses unpinned runner-preinstalled "
            "`7z.exe` without version pinning or SHA-256 verification"
        )
    return findings


def run_audit(
    repo_root: Path, *, strict_supply_chain: bool = False
) -> tuple[bool, list[str], list[str]]:
    """Run all hard gates and supply-chain audits, returning `(passed, errors, warnings)`."""
    errors: list[str] = []
    warnings: list[str] = []
    workflows_dir = repo_root / ".github" / "workflows"
    cmake_path = repo_root / "Cpp" / "island-core" / "CMakeLists.txt"

    if not workflows_dir.is_dir():
        return False, [f"Missing workflows directory: {workflows_dir}"], []
    if not cmake_path.is_file():
        return False, [f"Missing CMakeLists.txt: {cmake_path}"], []

    cmake_info = parse_cmake_ctest_targets(cmake_path.read_text(encoding="utf-8"))
    workflow_files = sorted(
        {
            p
            for pattern in ("*.yml", "*.yaml")
            for p in workflows_dir.glob(pattern)
            if p.is_file()
        }
    )
    if not workflow_files:
        return False, [f"No workflow YAML files found in {workflows_dir}"], []

    for wf_path in workflow_files:
        try:
            data = load_workflow_yaml(wf_path)
        except (OSError, TypeError, ValueError, yaml.YAMLError) as exc:
            errors.append(f"{wf_path.name}: failed to parse YAML: {exc}")
            continue
        errors.extend(scan_workflow_run_interpolations(wf_path.name, data))
        errors.extend(validate_workflow_anti_weakening(wf_path.name, data))
        errors.extend(validate_action_sha_pinning(wf_path.name, data))
        errors.extend(validate_release_env_hardening(wf_path.name, data))
        errors.extend(validate_release_rc_guard(wf_path.name, data))
        errors.extend(validate_inno_setup_checksum(wf_path.name, data))
        errors.extend(validate_release_provenance(wf_path.name, data))
        errors.extend(verify_workflow_script_references(wf_path.name, data, repo_root))
        errors.extend(verify_workflow_ctest_coverage(wf_path.name, data, cmake_info))

        supply_chain_findings: list[str] = []
        supply_chain_findings.extend(validate_mirror_workflow_permissions(wf_path.name, data))
        supply_chain_findings.extend(validate_slsa_manifest_coverage(wf_path.name, data))
        supply_chain_findings.extend(validate_release_toolchain_pinning(wf_path.name, data))
        if strict_supply_chain:
            errors.extend(supply_chain_findings)
        else:
            warnings.extend(supply_chain_findings)

    return (len(errors) == 0), errors, warnings


def run_all_checks(
    repo_root: Path, *, strict_supply_chain: bool = False
) -> tuple[bool, list[str]]:
    passed, errors, _ = run_audit(repo_root, strict_supply_chain=strict_supply_chain)
    return passed, errors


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
    parser.add_argument(
        "--strict-supply-chain",
        action="store_true",
        help="Treat supply-chain & least-privilege audit findings as hard failures instead of warnings.",
    )
    args = parser.parse_args(argv)
    passed, errors, warnings = run_audit(
        args.repo_root.resolve(), strict_supply_chain=args.strict_supply_chain
    )
    if warnings:
        print(f"Supply-chain & least-privilege audit warnings ({len(warnings)}):")
        for warn in warnings:
            print(f"  [SUPPLY-CHAIN WARN] {warn}")
    if passed:
        print("Release workflow security & CTest coverage gate: PASS")
        return 0
    print("Release workflow security & CTest coverage gate: FAIL")
    for err in errors:
        print(f"  - {err}")
    return 1


if __name__ == "__main__":
    raise SystemExit(main())
