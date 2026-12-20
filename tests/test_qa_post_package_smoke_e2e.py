"""tests/qa_post_package_smoke_e2e.py 跨平台（Linux + Windows）单元测试。"""

from __future__ import annotations

import json
import subprocess
import sys
import tempfile
import unittest
import zipfile
from pathlib import Path
from typing import Any

TESTS_DIR = Path(__file__).resolve().parent
if str(TESTS_DIR) not in sys.path:
    sys.path.insert(0, str(TESTS_DIR))
import qa_post_package_smoke_e2e as smoke_e2e  # noqa: E402


class FakeProcess:
    def __init__(self, *, pid: int = 2000, early_exit_code: int | None = None) -> None:
        self.pid = pid
        self._rc = early_exit_code
        self.terminated = False
        self.killed = False

    def poll(self) -> int | None:
        return self._rc

    def terminate(self) -> None:
        self.terminated = True
        if self._rc is None:
            self._rc = 0

    def kill(self) -> None:
        self.killed = True
        if self._rc is None:
            self._rc = -9

    def wait(self, timeout: float | None = None) -> int:
        if self._rc is None:
            raise subprocess.TimeoutExpired(cmd="fake", timeout=timeout or 0.1)
        return self._rc


def _make_runtime_dir(root: Path, *, include_center: bool = True, include_updater: bool = True) -> Path:
    root.mkdir(parents=True, exist_ok=True)
    for name in ("LyricIsland.exe", "dotisle_core.dll", "dotisle_desktop.dll"):
        (root / name).write_bytes(f"MZ-bin-{name}".encode("ascii"))
    if include_center:
        (root / "LyricIsland.Center.exe").write_bytes(b"MZ-bin-center")
    if include_updater:
        (root / "DotIsle.Updater.exe").write_bytes(b"MZ-bin-updater")
    locales = root / "Assets" / "Locales"
    locales.mkdir(parents=True, exist_ok=True)
    (locales / "zh-CN.json").write_text(json.dumps({"app.name": "点屿"}, ensure_ascii=False), encoding="utf-8")
    (locales / "en-US.json").write_text(json.dumps({"app.name": "DotIsle"}), encoding="utf-8")
    fonts = root / "Assets" / "Fonts"
    fonts.mkdir(parents=True, exist_ok=True)
    (fonts / "Inter.ttf").write_bytes(b"TTF-FAKE")
    (root / "Assets" / "LyricIsland-v3.ico").write_bytes(b"ICO-FAKE")
    return root


class QaPostPackageSmokeE2eTests(unittest.TestCase):
    def test_package_and_verify_release_zip_passes_for_clean_bundle(self) -> None:
        with tempfile.TemporaryDirectory() as tmp:
            tmp_dir = Path(tmp)
            runtime = _make_runtime_dir(tmp_dir / "runtime")
            zip_path = tmp_dir / "LyricIsland-5.8.0-Portable.zip"

            out_zip, file_count = smoke_e2e.package_release_zip(runtime, zip_path, version="5.8.0")
            self.assertEqual(out_zip, zip_path)
            self.assertGreater(file_count, 5)

            res = smoke_e2e.verify_release_zip(
                zip_path,
                require_center=True,
                expect_updater=True,
            )
            self.assertTrue(res.ok, res.errors)
            self.assertEqual(res.top_dir, "LyricIsland-5.8.0")
            self.assertEqual(res.errors, [])

    def test_verify_release_zip_rejects_yoga_license_and_missing_files(self) -> None:
        with tempfile.TemporaryDirectory() as tmp:
            tmp_dir = Path(tmp)
            runtime = _make_runtime_dir(tmp_dir / "runtime")
            (runtime / "licenses").mkdir(parents=True, exist_ok=True)
            (runtime / "licenses" / "Yoga-MIT.txt").write_text("MIT", encoding="utf-8")
            (runtime / "yogacore.dll").write_bytes(b"forbidden")

            zip_path = tmp_dir / "bad.zip"
            smoke_e2e.package_release_zip(runtime, zip_path, version="5.8.0")
            res = smoke_e2e.verify_release_zip(
                zip_path,
                require_center=True,
                expect_updater=True,
            )
            self.assertFalse(res.ok)
            joined = "; ".join(res.errors)
            self.assertIn("Yoga-MIT.txt", joined)
            self.assertIn("yogacore.dll", joined)

            # 缺少核心二进制时必须拦截
            missing_dir = _make_runtime_dir(tmp_dir / "missing", include_center=False)
            missing_zip = tmp_dir / "missing.zip"
            smoke_e2e.package_release_zip(missing_dir, missing_zip, version="5.8.0")
            res_missing = smoke_e2e.verify_release_zip(
                missing_zip,
                require_center=True,
                expect_updater=True,
            )
            self.assertFalse(res_missing.ok)
            self.assertIn("LyricIsland.Center.exe", "; ".join(res_missing.errors))

    def test_extract_zip_safely_blocks_path_traversal(self) -> None:
        with tempfile.TemporaryDirectory() as tmp:
            tmp_dir = Path(tmp)
            evil_zip = tmp_dir / "evil.zip"
            with zipfile.ZipFile(evil_zip, "w") as zf:
                zf.writestr("../escape.txt", "boom")
            with self.assertRaises(ValueError):
                smoke_e2e.extract_zip_safely(evil_zip, tmp_dir / "dest")

    def test_full_post_package_smoke_suite_extracts_launches_and_detects_dialogs(self) -> None:
        with tempfile.TemporaryDirectory() as tmp:
            tmp_dir = Path(tmp)
            runtime = _make_runtime_dir(tmp_dir / "runtime")
            launched_cmds: list[list[str]] = []
            pipe_state: dict[str, Any] = {"SettingsTheme": "System"}

            def fake_launcher(cmd: list[str], env: dict[str, str], cwd: Path | None) -> FakeProcess:
                launched_cmds.append(cmd)
                # 确认是从全新解压目录启动，而非原 runtime 目录
                self.assertIn("unpacked", cmd[0])
                self.assertNotIn(str(runtime), cmd[0])
                # 确认环境变量完全隔离
                self.assertIn("appdata", env["APPDATA"].lower())
                self.assertIn("localappdata", env["LOCALAPPDATA"].lower())
                self.assertIn("data", env["LYRICISLAND_NATIVE_DATA"].lower())
                return FakeProcess(pid=3100 + len(launched_cmds))

            def fake_pipe(pipe_path: str, command: str, value: Any, timeout_s: float) -> dict[str, Any]:
                self.assertIn(".PostPkg.", pipe_path)
                if command == "state":
                    return {"success": True, "settings": dict(pipe_state)}
                if command == "update":
                    pipe_state[value["key"]] = value["value"]
                    return {"success": True}
                return {"success": False}

            outcomes = smoke_e2e.run_post_package_smoke_suite(
                artifact_dir=runtime,
                work_dir=tmp_dir / "work",
                pipe_prefix="LyricIsland.Test.Pipe",
                version="5.8.0",
                require_center=True,
                expect_center_gui=True,
                run_live_launch=True,
                hold_s=0.05,
                launcher=fake_launcher,
                pipe_requester=fake_pipe,
                dialog_checker=lambda _pid: [],
                sleep_fn=lambda _s: None,
            )
            self.assertEqual(len(outcomes), 2)
            self.assertTrue(all(o.passed for o in outcomes), outcomes)
            self.assertEqual(outcomes[0].case_id, "post-package-zip-integrity")
            self.assertEqual(outcomes[1].case_id, "post-package-clean-extract-smoke")
            self.assertIn("空白隔离目录解压即跑通过", outcomes[1].detail)

            # 注入 #32770 缺失依赖弹窗 -> 必须硬阻断 FAIL
            bad_outcomes = smoke_e2e.run_post_package_smoke_suite(
                artifact_dir=runtime,
                work_dir=tmp_dir / "work_dialog",
                pipe_prefix="LyricIsland.Test.Pipe",
                version="5.8.0",
                require_center=True,
                expect_center_gui=True,
                run_live_launch=True,
                hold_s=0.05,
                launcher=fake_launcher,
                pipe_requester=fake_pipe,
                dialog_checker=lambda pid: [f"hwnd=0x1234(#32770, title='缺失 VCRUNTIME140.dll', pid={pid})"],
                sleep_fn=lambda _s: None,
            )
            live_res = next(o for o in bad_outcomes if o.case_id == "post-package-clean-extract-smoke")
            self.assertFalse(live_res.passed)
            self.assertIn("#32770", live_res.detail)


if __name__ == "__main__":
    unittest.main()
