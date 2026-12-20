import re
import subprocess
import sys
import unittest
from pathlib import Path

REPO_ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(REPO_ROOT / "tools"))
import pre_commit_go  # noqa: E402

EXCLUDED_AB_DIRS = {"text-super", "font-ab", "text-macos-ab"}


def _tracked_go_package_dirs() -> set[str]:
    output = subprocess.check_output(
        ["git", "ls-files", "Go/settings-center"],
        cwd=REPO_ROOT,
        text=True,
    )
    dirs: set[str] = set()
    for rel in output.splitlines():
        rel = rel.strip()
        if not rel.endswith(".go"):
            continue
        parts = rel.split("/")
        if len(parts) >= 4:
            dirs.add(parts[2])
    return dirs


def _parse_build_cmd_fmt_dirs(path: Path) -> tuple[str, ...]:
    text = path.read_text(encoding="utf-8")
    match = re.search(r'^set\s+"FMT_DIRS=([^"]+)"', text, flags=re.M)
    if not match:
        raise AssertionError(f"FMT_DIRS not found in {path}")
    return tuple(match.group(1).split())


def _parse_agents_layout_dirs(path: Path) -> tuple[str, ...]:
    text = path.read_text(encoding="utf-8")
    match = re.search(
        r"Module package directories are\s+(.+?)\s+plus root `\*\.go` files\.",
        text,
    )
    if not match:
        raise AssertionError(f"Repository layout Go package list not found in {path}")
    return tuple(re.findall(r"`([a-zA-Z0-9_-]+)`", match.group(1)))


def _parse_agents_ps_fmt_dirs(path: Path) -> tuple[str, ...]:
    text = path.read_text(encoding="utf-8")
    match = re.search(r"^\$fmtDirs\s*=\s*@\(([^)]+)\)", text, flags=re.M)
    if not match:
        raise AssertionError(f"PowerShell $fmtDirs not found in {path}")
    return tuple(re.findall(r"'([^']+)'", match.group(1)))


class PreCommitGoFmtDirsSyncTests(unittest.TestCase):
    def test_all_tracked_go_package_dirs_are_in_fmt_dirs(self):
        tracked = _tracked_go_package_dirs()
        self.assertTrue(tracked, "Expected tracked Go packages under Go/settings-center")
        missing = sorted(tracked - set(pre_commit_go.FMT_DIRS))
        self.assertEqual(missing, [], f"Tracked Go package directories missing from FMT_DIRS: {missing}")

    def test_fmt_dirs_excludes_untracked_ab_render_dirs(self):
        overlap = sorted(EXCLUDED_AB_DIRS & set(pre_commit_go.FMT_DIRS))
        self.assertEqual(overlap, [], f"Untracked A/B render directories must not be in FMT_DIRS: {overlap}")

    def test_fmt_dirs_matches_across_script_build_cmd_and_agents_md(self):
        expected = pre_commit_go.FMT_DIRS
        self.assertEqual(expected, tuple(sorted(expected)), "FMT_DIRS should stay sorted alphabetically")

        build_cmd_dirs = _parse_build_cmd_fmt_dirs(REPO_ROOT / "Go" / "settings-center" / "build.cmd")
        agents_layout_dirs = _parse_agents_layout_dirs(REPO_ROOT / "AGENTS.md")
        agents_ps_dirs = _parse_agents_ps_fmt_dirs(REPO_ROOT / "AGENTS.md")

        self.assertEqual(build_cmd_dirs, expected)
        self.assertEqual(agents_layout_dirs, expected)
        self.assertEqual(agents_ps_dirs, expected)


if __name__ == "__main__":
    unittest.main()
