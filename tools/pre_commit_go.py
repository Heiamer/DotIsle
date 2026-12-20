"""Cross-platform Go format and vet checks for Go/settings-center.

Keeps pre-commit hooks and CI aligned with Go/settings-center/build.cmd by
scoping gofmt to explicit module package directories plus root *.go files
(excluding untracked A/B render directories such as text-super, font-ab, and
text-macos-ab) and running go vet with the patched MyGo modfile.
"""

from __future__ import annotations

import os
import subprocess
import sys
import tempfile
from pathlib import Path

REPO_ROOT = Path(__file__).resolve().parents[1]
GO_DIR = REPO_ROOT / "Go" / "settings-center"
FMT_DIRS = (
    "applog",
    "cmd",
    "consent",
    "couimotion",
    "desktop",
    "diagnostics",
    "docs",
    "i18n",
    "island",
    "localapi",
    "lyrics",
    "mailbox",
    "prefs",
    "themes",
    "ui",
)


def run_gofmt() -> int:
    root_files = sorted(p.name for p in GO_DIR.glob("*.go") if p.is_file())
    targets = [*root_files, *FMT_DIRS]
    result = subprocess.run(
        ["gofmt", "-l", *targets],
        cwd=GO_DIR,
        capture_output=True,
        text=True,
        check=False,
    )
    if result.returncode != 0:
        sys.stderr.write(result.stderr)
        return result.returncode
    unformatted = [line.strip() for line in result.stdout.splitlines() if line.strip()]
    if unformatted:
        sys.stderr.write("gofmt would rewrite:\n" + "\n".join(unformatted) + "\n")
        return 1
    return 0


def run_govet() -> int:
    env = os.environ.copy()
    if sys.platform != "win32":
        env.setdefault("GOOS", "windows")
        env.setdefault("GOARCH", "amd64")

    with tempfile.TemporaryDirectory(prefix="dotisle-mygo-") as tmp_dir:
        mod_file = Path(tmp_dir) / "center.mod"
        patch = subprocess.run(
            ["go", "run", "./cmd/mygo-patch", "-out", str(mod_file)],
            cwd=GO_DIR,
            check=False,
        )
        if patch.returncode != 0:
            return patch.returncode

        vet = subprocess.run(
            ["go", "vet", f"-modfile={mod_file}", "-tags=dotisle_mygo_fontfile", "./..."],
            cwd=GO_DIR,
            env=env,
            check=False,
        )
        return vet.returncode


def main(argv: list[str]) -> int:
    if len(argv) != 2 or argv[1] not in ("gofmt", "vet"):
        sys.stderr.write("Usage: pre_commit_go.py <gofmt|vet>\n")
        return 2
    if argv[1] == "gofmt":
        return run_gofmt()
    return run_govet()


if __name__ == "__main__":
    raise SystemExit(main(sys.argv))
