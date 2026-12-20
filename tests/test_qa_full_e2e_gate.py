"""tests/qa_full_e2e_gate.py 跨平台（Linux + Windows）单元测试。"""

from __future__ import annotations

import json
import os
import subprocess
import sys
import tempfile
import unittest
from pathlib import Path
from typing import Any

TESTS_DIR = Path(__file__).resolve().parent
if str(TESTS_DIR) not in sys.path:
    sys.path.insert(0, str(TESTS_DIR))
import qa_full_e2e_gate as e2e  # noqa: E402


class FakeProcess:
    """跨平台模拟子进程，用于确定性验证启动存活、崩溃退出与优雅退出逻辑。"""

    def __init__(
        self,
        *,
        pid: int = 1000,
        early_exit_code: int | None = None,
        ignore_terminate: bool = False,
        on_start: Any = None,
        stderr_text: str = "",
    ) -> None:
        self.pid = pid
        self._returncode: int | None = early_exit_code
        self._ignore_terminate = ignore_terminate
        self.terminated = False
        self.killed = False
        self.stderr_text = stderr_text
        if on_start is not None:
            on_start()

    def poll(self) -> int | None:
        return self._returncode

    def terminate(self) -> None:
        self.terminated = True
        if not self._ignore_terminate and self._returncode is None:
            self._returncode = 0

    def kill(self) -> None:
        self.killed = True
        if self._returncode is None:
            self._returncode = -9

    def wait(self, timeout: float | None = None) -> int:
        if self._returncode is None:
            raise subprocess.TimeoutExpired(cmd="fake", timeout=timeout or 0.1)
        return self._returncode


def _create_valid_artifact_bundle(
    root: Path,
    *,
    include_center: bool = True,
    omit_binaries: set[str] | None = None,
) -> Path:
    omit = omit_binaries or set()
    root.mkdir(parents=True, exist_ok=True)
    for name in e2e.REQUIRED_CORE_BINARIES:
        if name not in omit:
            (root / name).write_bytes(f"MZ-fake-{name}".encode("utf-8"))
    if include_center and e2e.CENTER_BINARY_NAME not in omit:
        (root / e2e.CENTER_BINARY_NAME).write_bytes(b"MZ-fake-center-binary")

    locales = root / "Assets" / "Locales"
    locales.mkdir(parents=True, exist_ok=True)
    (locales / "zh-CN.json").write_text(json.dumps({"app.title": "灵动岛"}, ensure_ascii=False), encoding="utf-8")
    (locales / "en-US.json").write_text(json.dumps({"app.title": "DotIsle"}), encoding="utf-8")

    fonts = root / "Assets" / "Fonts"
    fonts.mkdir(parents=True, exist_ok=True)
    (fonts / "Inter.ttf").write_bytes(b"fake-ttf-bytes")
    (root / "Assets" / "LyricIsland-v3.ico").write_bytes(b"fake-ico-bytes")
    return root


class QaFullE2eGateTests(unittest.TestCase):
    def test_three_state_startup_passes_and_preserves_corrupt_sha256(self) -> None:
        with tempfile.TemporaryDirectory() as tmp:
            tmp_dir = Path(tmp)
            island_exe = tmp_dir / "LyricIsland.exe"
            island_exe.write_bytes(b"fake-exe")
            launched_cmds: list[list[str]] = []

            def fake_launcher(cmd: list[str], env: dict[str, str], cwd: Path | None) -> FakeProcess:
                launched_cmds.append(cmd)
                return FakeProcess(pid=2000 + len(launched_cmds))

            config = e2e.GateConfig(
                island_exe=island_exe,
                startup_hold_s=0.01,
                shutdown_timeout_s=1.0,
                work_dir=tmp_dir / "work",
            )
            results = e2e.run_three_state_startup_checks(
                config,
                tmp_dir / "work",
                launcher=fake_launcher,
                sleep_fn=lambda _s: None,
            )
            self.assertEqual(len(results), 3)
            self.assertTrue(all(r.status == "PASS" for r in results), results)
            self.assertEqual(len(launched_cmds), 3)

            # 校验三态目录均已预写合法 consent.json，且状态 A 不创建 settings.json
            work = tmp_dir / "work"
            self.assertFalse((work / "state_a_zero_config" / "settings.json").exists())
            for dirname in ("state_a_zero_config", "state_b_legacy_upgrade", "state_c_corrupt_settings"):
                consent_file = work / dirname / "consent.json"
                self.assertTrue(consent_file.is_file(), f"缺少 consent.json: {consent_file}")
                consent_data = json.loads(consent_file.read_text(encoding="utf-8"))
                self.assertIs(consent_data.get("accepted"), True)
                self.assertGreater(consent_data.get("acceptedAtUnix", 0), 0)

            # 校验状态 C 文件 SHA-256 与原始字节严格一致
            corrupt_path = work / "state_c_corrupt_settings" / "settings.json"
            self.assertEqual(corrupt_path.read_bytes(), e2e.CORRUPT_SETTINGS_BYTES)
            self.assertEqual(e2e.sha256_file(corrupt_path), e2e.sha256_bytes(e2e.CORRUPT_SETTINGS_BYTES))

    def test_state_c_corrupt_file_mutation_fails_gate(self) -> None:
        with tempfile.TemporaryDirectory() as tmp:
            tmp_dir = Path(tmp)
            island_exe = tmp_dir / "LyricIsland.exe"
            island_exe.write_bytes(b"fake-exe")

            def mutating_launcher(cmd: list[str], env: dict[str, str], cwd: Path | None) -> FakeProcess:
                data_dir = Path(env["LYRICISLAND_NATIVE_DATA"])
                if data_dir.name == "state_c_corrupt_settings":
                    # 模拟有缺陷的程序覆写了损坏配置文件
                    (data_dir / "settings.json").write_text('{"reset": true}', encoding="utf-8")
                return FakeProcess(pid=3001)

            config = e2e.GateConfig(
                island_exe=island_exe,
                startup_hold_s=0.01,
                shutdown_timeout_s=1.0,
            )
            results = e2e.run_three_state_startup_checks(
                config,
                tmp_dir / "work",
                launcher=mutating_launcher,
                sleep_fn=lambda _s: None,
            )
            state_c = next(r for r in results if r.case_id == "startup-state-c-corrupt-immutable")
            self.assertEqual(state_c.status, "FAIL")
            self.assertIn("SHA-256", state_c.detail)

    def test_state_b_legacy_settings_wiped_fails_gate(self) -> None:
        with tempfile.TemporaryDirectory() as tmp:
            tmp_dir = Path(tmp)
            island_exe = tmp_dir / "LyricIsland.exe"
            island_exe.write_bytes(b"fake-exe")

            def wiping_launcher(cmd: list[str], env: dict[str, str], cwd: Path | None) -> FakeProcess:
                data_dir = Path(env["LYRICISLAND_NATIVE_DATA"])
                if data_dir.name == "state_b_legacy_upgrade":
                    (data_dir / "settings.json").write_text(json.dumps({"SettingsTheme": "Light"}), encoding="utf-8")
                return FakeProcess(pid=3002)

            config = e2e.GateConfig(island_exe=island_exe, startup_hold_s=0.01, shutdown_timeout_s=1.0)
            results = e2e.run_three_state_startup_checks(
                config,
                tmp_dir / "work",
                launcher=wiping_launcher,
                sleep_fn=lambda _s: None,
            )
            state_b = next(r for r in results if r.case_id == "startup-state-b-legacy-upgrade")
            self.assertEqual(state_b.status, "FAIL")
            self.assertIn("未保留", state_b.detail)

    def test_dual_process_orchestration_and_named_pipe_sync(self) -> None:
        with tempfile.TemporaryDirectory() as tmp:
            tmp_dir = Path(tmp)
            island_exe = tmp_dir / "LyricIsland.exe"
            center_exe = tmp_dir / "LyricIsland.Center.exe"
            island_exe.write_bytes(b"fake-island")
            center_exe.write_bytes(b"fake-center")

            launched: list[list[str]] = []
            pipe_state: dict[str, Any] = {"SettingsTheme": "System"}

            def fake_launcher(cmd: list[str], env: dict[str, str], cwd: Path | None) -> FakeProcess:
                launched.append(cmd)
                return FakeProcess(pid=4000 + len(launched))

            def fake_pipe(pipe_path: str, command: str, value: Any, timeout_s: float) -> dict[str, Any]:
                self.assertTrue(pipe_path.startswith("\\\\.\\pipe\\"))
                if command == "state":
                    return {"success": True, "settings": dict(pipe_state)}
                if command == "update":
                    pipe_state[value["key"]] = value["value"]
                    return {"success": True}
                return {"success": False}

            config = e2e.GateConfig(
                island_exe=island_exe,
                center_exe=center_exe,
                require_center=True,
                center_routes=("general", "lyrics"),
                startup_hold_s=0.01,
                shutdown_timeout_s=1.0,
            )
            results = e2e.run_dual_process_checks(
                config,
                tmp_dir / "work",
                launcher=fake_launcher,
                pipe_requester=fake_pipe,
                sleep_fn=lambda _s: None,
            )
            self.assertTrue(all(r.status == "PASS" for r in results), results)
            case_ids = [r.case_id for r in results]
            self.assertEqual(
                case_ids,
                [
                    "center-lyrics-worker",
                    "center-page-general",
                    "center-page-lyrics",
                    "dual-process-named-pipe-sync",
                ],
            )
            self.assertIn("--lyrics-worker", launched[0])
            self.assertIn("--page=general", launched[1])
            self.assertIn("--page=lyrics", launched[2])

            # 校验双进程联调目录均已预写合法 consent.json
            work = tmp_dir / "work"
            for dirname in ("center_lyrics_worker", "center_page_general", "center_page_lyrics", "dual_process_ipc"):
                consent_file = work / dirname / "consent.json"
                self.assertTrue(consent_file.is_file(), f"缺少 consent.json: {consent_file}")
                consent_data = json.loads(consent_file.read_text(encoding="utf-8"))
                self.assertIs(consent_data.get("accepted"), True)
                self.assertGreater(consent_data.get("acceptedAtUnix", 0), 0)

    def test_lyrics_worker_accepts_clean_eof_exit_and_rejects_crash(self) -> None:
        with tempfile.TemporaryDirectory() as tmp:
            tmp_dir = Path(tmp)
            center_exe = tmp_dir / "LyricIsland.Center.exe"
            center_exe.write_bytes(b"fake-center")

            # 模拟 --lyrics-worker 收到空 stdin/EOF 后以 exit=0 立即正常退出 -> 必须 PASS
            ok_clean, detail_clean = e2e._run_lyrics_worker_check(
                cmd=[str(center_exe), "--lyrics-worker"],
                env={},
                cwd=tmp_dir,
                hold_s=0.05,
                shutdown_timeout_s=1.0,
                launcher=lambda _c, _e, _w: FakeProcess(pid=4101, early_exit_code=0),
                sleep_fn=lambda _s: None,
            )
            self.assertTrue(ok_clean, detail_clean)
            self.assertIn("exit=0", detail_clean)

            # 模拟 --lyrics-worker 非零崩溃退出（0xC0000005 / 1）-> 必须 FAIL
            for crash_code in (1, 0xC0000005):
                with self.subTest(crash_code=crash_code):
                    ok_crash, detail_crash = e2e._run_lyrics_worker_check(
                        cmd=[str(center_exe), "--lyrics-worker"],
                        env={},
                        cwd=tmp_dir,
                        hold_s=0.05,
                        shutdown_timeout_s=1.0,
                        launcher=lambda _c, _e, _w, rc=crash_code: FakeProcess(pid=4102, early_exit_code=rc),
                        sleep_fn=lambda _s: None,
                    )
                    self.assertFalse(ok_crash)
                    self.assertIn(str(crash_code), detail_crash)

            # 真实子进程验证：挂载 stdin PIPE，保持打开期间存活，关闭 stdin (EOF) 后 exit=0 通过
            ok_real, detail_real = e2e._run_lyrics_worker_check(
                cmd=[sys.executable, "-c", "import sys; sys.stdin.read()"],
                env=dict(os.environ),
                cwd=tmp_dir,
                hold_s=0.05,
                shutdown_timeout_s=3.0,
                launcher=e2e.default_process_launcher,
            )
            self.assertTrue(ok_real, detail_real)

            # 真实子进程验证：进程返回非零退出码 -> 必须拦截 FAIL
            ok_real_fail, detail_real_fail = e2e._run_lyrics_worker_check(
                cmd=[sys.executable, "-c", "import sys; sys.exit(2)"],
                env=dict(os.environ),
                cwd=tmp_dir,
                hold_s=0.05,
                shutdown_timeout_s=3.0,
                launcher=e2e.default_process_launcher,
            )
            self.assertFalse(ok_real_fail, detail_real_fail)

    def test_expect_center_gui_false_shim_mode_vs_true_residency_mode(self) -> None:
        with tempfile.TemporaryDirectory() as tmp:
            tmp_dir = Path(tmp)
            island_exe = tmp_dir / "LyricIsland.exe"
            center_exe = tmp_dir / "LyricIsland.Center.exe"
            island_exe.write_bytes(b"fake-island")
            center_exe.write_bytes(b"fake-center")

            def shim_launcher(cmd: list[str], env: dict[str, str], cwd: Path | None) -> FakeProcess:
                # 模拟当前 main 垫片行为：LyricIsland.exe 持续存活，Center --page/--lyrics-worker 以 exit=0 短时退出
                if cmd[0] == str(center_exe):
                    return FakeProcess(pid=5001, early_exit_code=0)
                return FakeProcess(pid=5000)

            pipe_state: dict[str, Any] = {"SettingsTheme": "System"}

            def fake_pipe(pipe_path: str, command: str, value: Any, timeout_s: float) -> dict[str, Any]:
                if command == "state":
                    return {"success": True, "settings": dict(pipe_state)}
                if command == "update":
                    pipe_state[value["key"]] = value["value"]
                    return {"success": True}
                return {"success": False}

            # 1) expect_center_gui=False（默认垫片模式）：--page=general 以 exit=0 正常退出应全部通过
            shim_cfg = e2e.GateConfig(
                island_exe=island_exe,
                center_exe=center_exe,
                require_center=True,
                expect_center_gui=False,
                center_routes=("general",),
                startup_hold_s=0.01,
                shutdown_timeout_s=1.0,
            )
            shim_results = e2e.run_dual_process_checks(
                shim_cfg,
                tmp_dir / "work_shim",
                launcher=shim_launcher,
                pipe_requester=fake_pipe,
                sleep_fn=lambda _s: None,
            )
            self.assertTrue(all(r.status == "PASS" for r in shim_results), shim_results)

            # 2) expect_center_gui=False 但 Center 崩溃（0xC0000005）：必须严格拦截 FAIL
            def crashing_center_launcher(cmd: list[str], env: dict[str, str], cwd: Path | None) -> FakeProcess:
                if cmd[0] == str(center_exe):
                    return FakeProcess(pid=5002, early_exit_code=0xC0000005)
                return FakeProcess(pid=5000)

            crash_results = e2e.run_dual_process_checks(
                shim_cfg,
                tmp_dir / "work_crash",
                launcher=crashing_center_launcher,
                pipe_requester=fake_pipe,
                sleep_fn=lambda _s: None,
            )
            self.assertTrue(all(r.status == "FAIL" for r in crash_results), crash_results)

            # 3) expect_center_gui=True（MyGo GUI 驻留模式）：--page=general 提前 exit=0 必须 FAIL
            gui_cfg = e2e.GateConfig(
                island_exe=island_exe,
                center_exe=center_exe,
                require_center=True,
                expect_center_gui=True,
                center_routes=("general",),
                startup_hold_s=0.01,
                shutdown_timeout_s=1.0,
            )
            gui_fail_results = e2e.run_dual_process_checks(
                gui_cfg,
                tmp_dir / "work_gui_fail",
                launcher=shim_launcher,
                pipe_requester=fake_pipe,
                sleep_fn=lambda _s: None,
            )
            by_id = {r.case_id: r for r in gui_fail_results}
            self.assertEqual(by_id["center-lyrics-worker"].status, "PASS")
            self.assertEqual(by_id["center-page-general"].status, "FAIL")
            self.assertEqual(by_id["dual-process-named-pipe-sync"].status, "FAIL")

            # 4) expect_center_gui=True 且 Center 持续驻留再优雅退出：全部 PASS
            gui_pass_results = e2e.run_dual_process_checks(
                gui_cfg,
                tmp_dir / "work_gui_pass",
                launcher=lambda _c, _e, _w: FakeProcess(pid=5010),
                pipe_requester=fake_pipe,
                sleep_fn=lambda _s: None,
            )
            self.assertTrue(all(r.status == "PASS" for r in gui_pass_results), gui_pass_results)

    def test_center_shim_diagnostic_exit_code_1_handling(self) -> None:
        with tempfile.TemporaryDirectory() as tmp:
            tmp_dir = Path(tmp)
            island_exe = tmp_dir / "LyricIsland.exe"
            center_exe = tmp_dir / "LyricIsland.Center.exe"
            island_exe.write_bytes(b"fake-island")
            center_exe.write_bytes(b"fake-center")

            shim_diag = (
                "LyricIsland.Center.exe: interactive GUI is not enabled in this build; "
                "pass --lyrics-worker for headless lyrics mode\n"
            )
            pipe_state: dict[str, Any] = {"SettingsTheme": "System"}

            def fake_pipe(pipe_path: str, command: str, value: Any, timeout_s: float) -> dict[str, Any]:
                if command == "state":
                    return {"success": True, "settings": dict(pipe_state)}
                if command == "update":
                    pipe_state[value["key"]] = value["value"]
                    return {"success": True}
                return {"success": False}

            def diag_launcher(cmd: list[str], env: dict[str, str], cwd: Path | None) -> FakeProcess:
                if cmd[0] == str(center_exe):
                    if "--lyrics-worker" in cmd:
                        return FakeProcess(pid=5101, early_exit_code=0)
                    return FakeProcess(pid=5102, early_exit_code=1, stderr_text=shim_diag)
                return FakeProcess(pid=5100)

            # 1) expect_center_gui=False 且 stderr 明确命中无 GUI 垫片诊断 -> 全部 PASS
            shim_cfg = e2e.GateConfig(
                island_exe=island_exe,
                center_exe=center_exe,
                require_center=True,
                expect_center_gui=False,
                center_routes=("general",),
                startup_hold_s=0.01,
                shutdown_timeout_s=1.0,
            )
            pass_results = e2e.run_dual_process_checks(
                shim_cfg,
                tmp_dir / "work_diag_pass",
                launcher=diag_launcher,
                pipe_requester=fake_pipe,
                sleep_fn=lambda _s: None,
            )
            self.assertTrue(all(r.status == "PASS" for r in pass_results), pass_results)

            # 2) expect_center_gui=True 时即便是垫片诊断退出也必须 FAIL
            gui_cfg = e2e.GateConfig(
                island_exe=island_exe,
                center_exe=center_exe,
                require_center=True,
                expect_center_gui=True,
                center_routes=("general",),
                startup_hold_s=0.01,
                shutdown_timeout_s=1.0,
            )
            gui_fail = e2e.run_dual_process_checks(
                gui_cfg,
                tmp_dir / "work_diag_gui_fail",
                launcher=diag_launcher,
                pipe_requester=fake_pipe,
                sleep_fn=lambda _s: None,
            )
            by_id = {r.case_id: r for r in gui_fail}
            self.assertEqual(by_id["center-lyrics-worker"].status, "PASS")
            self.assertEqual(by_id["center-page-general"].status, "FAIL")
            self.assertEqual(by_id["dual-process-named-pipe-sync"].status, "FAIL")

            # 3) expect_center_gui=False 但 exit=1 未输出垫片诊断文本（普通故障退出）-> 必须 FAIL
            def generic_err_launcher(cmd: list[str], env: dict[str, str], cwd: Path | None) -> FakeProcess:
                if cmd[0] == str(center_exe):
                    if "--lyrics-worker" in cmd:
                        return FakeProcess(pid=5103, early_exit_code=0)
                    return FakeProcess(pid=5104, early_exit_code=1, stderr_text="fatal: unexpected panic\n")
                return FakeProcess(pid=5100)

            generic_fail = e2e.run_dual_process_checks(
                shim_cfg,
                tmp_dir / "work_generic_fail",
                launcher=generic_err_launcher,
                pipe_requester=fake_pipe,
                sleep_fn=lambda _s: None,
            )
            generic_by_id = {r.case_id: r for r in generic_fail}
            self.assertEqual(generic_by_id["center-page-general"].status, "FAIL")
            self.assertEqual(generic_by_id["dual-process-named-pipe-sync"].status, "FAIL")

            # 4) 真实子进程验证：_run_process_lifecycle 捕获 stderr 识别垫片诊断 exit=1
            ok_real_shim, detail_real_shim = e2e._run_process_lifecycle(
                cmd=[
                    sys.executable,
                    "-c",
                    f"import sys; sys.stderr.write({shim_diag!r}); sys.exit(1)",
                ],
                env=dict(os.environ),
                cwd=tmp_dir,
                hold_s=0.1,
                shutdown_timeout_s=2.0,
                launcher=e2e.default_process_launcher,
                allow_clean_early_exit=True,
                allow_shim_diagnostic_exit=True,
            )
            self.assertTrue(ok_real_shim, detail_real_shim)

            ok_real_strict, detail_real_strict = e2e._run_process_lifecycle(
                cmd=[
                    sys.executable,
                    "-c",
                    f"import sys; sys.stderr.write({shim_diag!r}); sys.exit(1)",
                ],
                env=dict(os.environ),
                cwd=tmp_dir,
                hold_s=0.1,
                shutdown_timeout_s=2.0,
                launcher=e2e.default_process_launcher,
                allow_clean_early_exit=False,
                allow_shim_diagnostic_exit=False,
            )
            self.assertFalse(ok_real_strict, detail_real_strict)

    def test_artifact_integrity_and_zero_residue_detection(self) -> None:
        with tempfile.TemporaryDirectory() as tmp:
            tmp_dir = Path(tmp)
            bundle = _create_valid_artifact_bundle(tmp_dir / "dist", include_center=True)

            # 完整 5 二进制产物应全部通过
            ok_results = e2e.run_artifact_integrity_checks(e2e.GateConfig(artifact_dir=bundle, require_center=True))
            self.assertTrue(all(r.status == "PASS" for r in ok_results), ok_results)
            req_bin_case = next(r for r in ok_results if r.case_id == "artifact-required-binaries")
            for bin_name in e2e.OFFICIAL_RELEASE_BINARIES:
                self.assertIn(bin_name, req_bin_case.detail)

            # 缺少任一 C++ 核心产物（如 dotisle_desktop.dll / DotIsle.Updater.exe）-> 必须阻断
            missing_core = _create_valid_artifact_bundle(
                tmp_dir / "dist_missing_core",
                include_center=True,
                omit_binaries={"DotIsle.Updater.exe", "dotisle_desktop.dll"},
            )
            missing_core_results = e2e.run_artifact_integrity_checks(
                e2e.GateConfig(artifact_dir=missing_core, require_center=False)
            )
            missing_core_case = next(r for r in missing_core_results if r.case_id == "artifact-required-binaries")
            self.assertEqual(missing_core_case.status, "FAIL")
            self.assertIn("DotIsle.Updater.exe", missing_core_case.detail)
            self.assertIn("dotisle_desktop.dll", missing_core_case.detail)

            # 仅 4 个 C++ 核心产物：require_center=False 通过，require_center=True 失败
            cpp_only = _create_valid_artifact_bundle(tmp_dir / "dist_cpp_only", include_center=False)
            cpp_ok = e2e.run_artifact_integrity_checks(e2e.GateConfig(artifact_dir=cpp_only, require_center=False))
            self.assertTrue(all(r.status == "PASS" for r in cpp_ok), cpp_ok)
            cpp_strict = e2e.run_artifact_integrity_checks(e2e.GateConfig(artifact_dir=cpp_only, require_center=True))
            cpp_strict_bin = next(r for r in cpp_strict if r.case_id == "artifact-required-binaries")
            self.assertEqual(cpp_strict_bin.status, "FAIL")
            self.assertIn("LyricIsland.Center.exe", cpp_strict_bin.detail)

            # 注入禁止残留文件 DotIsle.Center.Native.exe、dotisle.controlcenter.exe 与 yogacore.dll -> 必须阻断
            (bundle / "DotIsle.Center.Native.exe").write_bytes(b"legacy")
            (bundle / "dotisle.controlcenter.exe").write_bytes(b"legacy")
            (bundle / "yogacore.dll").write_bytes(b"yoga")
            bad_results = e2e.run_artifact_integrity_checks(e2e.GateConfig(artifact_dir=bundle, require_center=True))
            residue_case = next(r for r in bad_results if r.case_id == "artifact-zero-residue")
            self.assertEqual(residue_case.status, "FAIL")
            self.assertIn("DotIsle.Center.Native.exe", residue_case.detail)
            self.assertIn("dotisle.controlcenter.exe", residue_case.detail)
            self.assertIn("yogacore.dll", residue_case.detail)

            # 破坏语言包 JSON -> 必须阻断
            (bundle / "Assets" / "Locales" / "zh-CN.json").write_text("{invalid json", encoding="utf-8")
            bad_locale_results = e2e.run_artifact_integrity_checks(
                e2e.GateConfig(artifact_dir=bundle, require_center=True)
            )
            locale_case = next(r for r in bad_locale_results if r.case_id == "artifact-locales-json")
            self.assertEqual(locale_case.status, "FAIL")

    def test_repo_zero_residue_flag_default_off_and_detects_residue_when_enabled(self) -> None:
        with tempfile.TemporaryDirectory() as tmp:
            fake_repo = Path(tmp) / "repo"
            (fake_repo / "Cpp" / "island-core").mkdir(parents=True)
            (fake_repo / "Cpp" / "island-core" / "CMakeLists.txt").write_text(
                "project(LyricIsland LANGUAGES CXX)\n", encoding="utf-8"
            )

            # 默认关闭 -> SKIP
            res_skip = e2e.run_repo_zero_residue_check(
                e2e.GateConfig(repo_root=fake_repo, check_repo_zero_residue=False)
            )
            self.assertEqual(res_skip.status, "SKIP")

            # 干净仓库开启 -> PASS
            res_clean = e2e.run_repo_zero_residue_check(
                e2e.GateConfig(repo_root=fake_repo, check_repo_zero_residue=True)
            )
            self.assertEqual(res_clean.status, "PASS", res_clean.detail)

            # 注入残留 -> FAIL
            (fake_repo / "Cpp" / "island-core" / "CMakeLists.txt").write_text(
                "find_package(yoga REQUIRED)\ntarget_link_libraries(app PRIVATE yoga::yogacore)\n",
                encoding="utf-8",
            )
            res_dirty = e2e.run_repo_zero_residue_check(
                e2e.GateConfig(repo_root=fake_repo, check_repo_zero_residue=True)
            )
            self.assertEqual(res_dirty.status, "FAIL")
            self.assertIn("CMakeLists.txt", res_dirty.detail)

    def test_markdown_summary_generation_and_step_summary_output(self) -> None:
        with tempfile.TemporaryDirectory() as tmp:
            tmp_dir = Path(tmp)
            bundle = _create_valid_artifact_bundle(tmp_dir / "dist", include_center=True)
            summary_out = tmp_dir / "reports" / "e2e_summary.md"
            step_summary = tmp_dir / "github_step_summary.md"

            old_env = os.environ.get("GITHUB_STEP_SUMMARY")
            os.environ["GITHUB_STEP_SUMMARY"] = str(step_summary)
            try:
                rc = e2e.main(
                    [
                        "--artifact-dir",
                        str(bundle),
                        "--summary-out",
                        str(summary_out),
                    ]
                )
            finally:
                if old_env is None:
                    os.environ.pop("GITHUB_STEP_SUMMARY", None)
                else:
                    os.environ["GITHUB_STEP_SUMMARY"] = old_env

            self.assertEqual(rc, 0)
            self.assertTrue(summary_out.is_file())
            self.assertTrue(step_summary.is_file())
            md = summary_out.read_text(encoding="utf-8")
            step_md = step_summary.read_text(encoding="utf-8")
            self.assertEqual(md, step_md)
            self.assertIn("DotIsle 全链路实机 E2E 校验报告", md)
            self.assertIn("逐项用例矩阵", md)
            self.assertIn("`artifact-zero-residue`", md)
            self.assertIn("PASSED", md)

    def test_cli_artifact_only_passes_cross_platform(self) -> None:
        with tempfile.TemporaryDirectory() as tmp:
            tmp_dir = Path(tmp)
            bundle = _create_valid_artifact_bundle(tmp_dir / "dist", include_center=False)
            summary_out = tmp_dir / "summary.md"
            rc = e2e.main(["--artifact-dir", str(bundle), "--summary-out", str(summary_out)])
            self.assertEqual(rc, 0)
            md = summary_out.read_text(encoding="utf-8")
            self.assertIn("PASSED", md)

    def test_kill_process_tree_and_graceful_stop_on_windows_invoke_taskkill_tree(self) -> None:
        taskkill_cmds: list[list[str]] = []

        class TreeAwareFakeProcess(FakeProcess):
            def __init__(self, *, pid: int, ignore_terminate: bool = False) -> None:
                super().__init__(pid=pid, ignore_terminate=ignore_terminate)
                self.wait_called = False

            def wait(self, timeout: float | None = None) -> int:
                self.wait_called = True
                return super().wait(timeout=timeout)

        # 1) _kill_process_tree 在 Windows 上必须调用 taskkill /PID <pid> /T /F 并 wait()
        proc1 = TreeAwareFakeProcess(pid=7788, ignore_terminate=True)

        def fake_taskkill_ok(cmd: list[str]) -> int:
            taskkill_cmds.append(cmd)
            proc1._returncode = 1
            return 0

        rc = e2e._kill_process_tree(proc1, wait_timeout_s=2.0, is_windows=True, taskkill_runner=fake_taskkill_ok)
        self.assertEqual(rc, 1)
        self.assertTrue(proc1.wait_called)
        self.assertEqual(taskkill_cmds, [["taskkill", "/PID", "7788", "/T", "/F"]])

        # 2) _graceful_stop 在 Windows 上直接通过 taskkill /PID <pid> /T /F 回收整棵进程树并 wait()
        taskkill_cmds.clear()
        proc2 = TreeAwareFakeProcess(pid=8899)

        def fake_taskkill_proc2(cmd: list[str]) -> int:
            taskkill_cmds.append(cmd)
            proc2._returncode = 1
            return 0

        ok_stop, stop_rc, note = e2e._graceful_stop(proc2, 2.0, is_windows=True, taskkill_runner=fake_taskkill_proc2)
        self.assertTrue(ok_stop, note)
        self.assertEqual(stop_rc, 1)
        self.assertTrue(proc2.wait_called)
        self.assertEqual(taskkill_cmds, [["taskkill", "/PID", "8899", "/T", "/F"]])

        # 3) 非 Windows 上 terminate 超时时，fallback 调用 _kill_process_tree 并返回 False
        proc3 = TreeAwareFakeProcess(pid=9900, ignore_terminate=True)
        ok_timeout, timeout_rc, timeout_note = e2e._graceful_stop(proc3, 0.1, is_windows=False)
        self.assertFalse(ok_timeout)
        self.assertEqual(timeout_rc, -9)
        self.assertTrue(proc3.killed)
        self.assertIn("强制 kill", timeout_note)

    def test_dual_process_finally_kills_process_tree_when_pipe_fails(self) -> None:
        with tempfile.TemporaryDirectory() as tmp:
            tmp_dir = Path(tmp)
            island_exe = tmp_dir / "LyricIsland.exe"
            center_exe = tmp_dir / "LyricIsland.Center.exe"
            island_exe.write_bytes(b"fake-island")
            center_exe.write_bytes(b"fake-center")

            created: list[FakeProcess] = []

            def fake_launcher(cmd: list[str], env: dict[str, str], cwd: Path | None) -> FakeProcess:
                p = FakeProcess(pid=6100 + len(created))
                created.append(p)
                return p

            pipe_calls = 0

            def failing_pipe(pipe_path: str, command: str, value: Any, timeout_s: float) -> dict[str, Any]:
                nonlocal pipe_calls
                pipe_calls += 1
                if pipe_calls == 1:
                    return {"success": True, "settings": {"SettingsTheme": "System"}}
                raise TimeoutError("simulated pipe failure")

            config = e2e.GateConfig(
                island_exe=island_exe,
                center_exe=center_exe,
                require_center=True,
                expect_center_gui=True,
                center_routes=(),
                startup_hold_s=0.01,
                shutdown_timeout_s=1.0,
            )
            results = e2e.run_dual_process_checks(
                config,
                tmp_dir / "work",
                launcher=fake_launcher,
                pipe_requester=failing_pipe,
                sleep_fn=lambda _s: None,
            )
            dual_res = next(r for r in results if r.case_id == "dual-process-named-pipe-sync")
            self.assertEqual(dual_res.status, "FAIL")
            # 最后两个进程为 dual_process_ipc 的 island_proc 和 center_proc，均必须在 finally 中被彻底回收
            self.assertGreaterEqual(len(created), 2)
            for p in created[-2:]:
                self.assertIsNotNone(p.poll(), f"进程 pid={p.pid} 在 finally 回收后仍未退出")
                self.assertTrue(p.killed, f"进程 pid={p.pid} 必须在异常 finally 中被强制终止")

    def test_wait_for_dir_unlocked_handles_files_without_swallowing_cleanup(self) -> None:
        with tempfile.TemporaryDirectory() as tmp:
            log_dir = Path(tmp) / "logs"
            log_dir.mkdir(parents=True)
            log_file = log_dir / "settings-center.log"
            log_file.write_text("ok\n", encoding="utf-8")
            sleeps: list[float] = []
            # 未锁定文件在 Windows 检查模式下应立即返回，无需等待
            e2e._wait_for_dir_unlocked(Path(tmp), timeout_s=1.0, is_windows=True, sleep_fn=sleeps.append)
            self.assertEqual(sleeps, [])

    def test_dual_process_waits_for_island_pipe_before_launching_center_and_uses_isolated_pipe(self) -> None:
        with tempfile.TemporaryDirectory() as tmp:
            tmp_dir = Path(tmp)
            island_exe = tmp_dir / "LyricIsland.exe"
            center_exe = tmp_dir / "LyricIsland.Center.exe"
            island_exe.write_bytes(b"fake-island")
            center_exe.write_bytes(b"fake-center")

            timeline: list[str] = []
            seen_pipes: list[str] = []
            pipe_state: dict[str, Any] = {"SettingsTheme": "System"}
            dual_dir = tmp_dir / "work" / "dual_process_ipc"

            def fake_launcher(cmd: list[str], env: dict[str, str], cwd: Path | None) -> FakeProcess:
                if cmd[0] == str(island_exe):
                    timeline.append("launch:island")
                    seen_pipes.append(env["LYRICISLAND_TEST_PIPE"])
                elif "--lyrics-worker" in cmd:
                    timeline.append("launch:worker")
                else:
                    timeline.append("launch:center:" + cmd[1])
                    seen_pipes.append(env["LYRICISLAND_TEST_PIPE"])
                return FakeProcess(pid=7100 + len(timeline))

            def fake_pipe(pipe_path: str, command: str, value: Any, timeout_s: float) -> dict[str, Any]:
                timeline.append(f"pipe:{command}")
                self.assertIn(".Dual.", pipe_path)
                if command == "state":
                    return {"success": True, "settings": dict(pipe_state)}
                if command == "update":
                    pipe_state[value["key"]] = value["value"]
                    (dual_dir / "settings.json").write_text(json.dumps(pipe_state), encoding="utf-8")
                    return {"success": True}
                return {"success": False}

            config = e2e.GateConfig(
                island_exe=island_exe,
                center_exe=center_exe,
                require_center=True,
                expect_center_gui=True,
                pipe_name="LyricIsland.Settings.test.unit",
                center_routes=(),
                startup_hold_s=0.01,
                shutdown_timeout_s=1.0,
            )
            results = e2e.run_dual_process_checks(
                config,
                tmp_dir / "work",
                launcher=fake_launcher,
                pipe_requester=fake_pipe,
                sleep_fn=lambda _s: None,
            )
            dual_res = next(r for r in results if r.case_id == "dual-process-named-pipe-sync")
            self.assertEqual(dual_res.status, "PASS", dual_res.detail)
            # 必须先启动 island -> 首次 pipe:state 就绪 -> 再启动 center -> 双进程共存下 state/update/state
            self.assertEqual(
                timeline[1:],
                [
                    "launch:island",
                    "pipe:state",
                    "launch:center:--page=settings",
                    "pipe:state",
                    "pipe:update",
                    "pipe:state",
                ],
            )
            self.assertEqual(len(seen_pipes), 2)
            self.assertEqual(seen_pipes[0], seen_pipes[1])
            self.assertTrue(seen_pipes[0].startswith("LyricIsland.Settings.test.unit.Dual."))

    def test_dual_process_failure_detail_includes_poll_codes_and_stderr_diagnostics(self) -> None:
        with tempfile.TemporaryDirectory() as tmp:
            tmp_dir = Path(tmp)
            island_exe = tmp_dir / "LyricIsland.exe"
            center_exe = tmp_dir / "LyricIsland.Center.exe"
            island_exe.write_bytes(b"fake-island")
            center_exe.write_bytes(b"fake-center")

            call_count = 0

            def fake_launcher(cmd: list[str], env: dict[str, str], cwd: Path | None) -> FakeProcess:
                if cmd[0] == str(island_exe):
                    return FakeProcess(pid=7201, stderr_text="island-err-trace")
                if "--lyrics-worker" in cmd:
                    return FakeProcess(pid=7200, early_exit_code=0)
                return FakeProcess(pid=7202, stderr_text="center-err-trace")

            def flaky_pipe(pipe_path: str, command: str, value: Any, timeout_s: float) -> dict[str, Any]:
                nonlocal call_count
                call_count += 1
                if call_count == 1:
                    return {"success": True, "settings": {"SettingsTheme": "System"}}
                raise TimeoutError("simulated coexistence pipe timeout")

            config = e2e.GateConfig(
                island_exe=island_exe,
                center_exe=center_exe,
                require_center=True,
                expect_center_gui=True,
                center_routes=(),
                startup_hold_s=0.01,
                shutdown_timeout_s=1.0,
            )
            results = e2e.run_dual_process_checks(
                config,
                tmp_dir / "work",
                launcher=fake_launcher,
                pipe_requester=flaky_pipe,
                sleep_fn=lambda _s: None,
            )
            dual_res = next(r for r in results if r.case_id == "dual-process-named-pipe-sync")
            self.assertEqual(dual_res.status, "FAIL")
            self.assertIn("island_rc=None", dual_res.detail)
            self.assertIn("center_rc=None", dual_res.detail)
            self.assertIn("island-err-trace", dual_res.detail)
            self.assertIn("center-err-trace", dual_res.detail)

    def test_soak_linear_regression_and_warmup_evaluation(self) -> None:
        # 线性增长：每秒 +0.5 MB -> +30.0 MB/min
        slope = e2e.compute_linear_regression_slope_mb_per_min([(0.0, 50.0), (10.0, 55.0), (20.0, 60.0), (30.0, 65.0)])
        self.assertAlmostEqual(slope, 30.0, places=3)

        # 1) 冷启动前 5s 高 CPU（25%），稳态 5s~30s 低空闲 CPU（1.0%）且内存平稳 -> PASS
        steady_samples = [
            e2e.ProcessResourceSample(elapsed_s=0.0, cpu_time_s=0.0, working_set_mb=40.0, private_bytes_mb=30.0),
            e2e.ProcessResourceSample(elapsed_s=2.5, cpu_time_s=2.5, working_set_mb=62.0, private_bytes_mb=48.0),
            e2e.ProcessResourceSample(elapsed_s=5.0, cpu_time_s=5.0, working_set_mb=65.0, private_bytes_mb=50.0),
            e2e.ProcessResourceSample(elapsed_s=10.0, cpu_time_s=5.2, working_set_mb=65.2, private_bytes_mb=50.1),
            e2e.ProcessResourceSample(elapsed_s=15.0, cpu_time_s=5.4, working_set_mb=65.4, private_bytes_mb=50.2),
            e2e.ProcessResourceSample(elapsed_s=20.0, cpu_time_s=5.6, working_set_mb=65.5, private_bytes_mb=50.3),
            e2e.ProcessResourceSample(elapsed_s=25.0, cpu_time_s=5.8, working_set_mb=65.6, private_bytes_mb=50.3),
            e2e.ProcessResourceSample(elapsed_s=30.0, cpu_time_s=6.0, working_set_mb=65.7, private_bytes_mb=50.4),
        ]
        ok_pass, summary_pass, errs_pass = e2e.evaluate_soak_resource_samples(steady_samples, warmup_s=5.0, cpu_count=4)
        self.assertTrue(ok_pass, errs_pass)
        self.assertLessEqual(summary_pass.avg_cpu_pct, 5.0)
        self.assertLessEqual(summary_pass.ws_slope_mb_per_min, 15.0)
        self.assertLessEqual(summary_pass.private_slope_mb_per_min, 15.0)

        # 2) 稳态 CPU 异常飙升（> 5%）-> FAIL
        high_cpu_samples = [
            e2e.ProcessResourceSample(elapsed_s=0.0, cpu_time_s=0.0, working_set_mb=50.0, private_bytes_mb=40.0),
            e2e.ProcessResourceSample(elapsed_s=5.0, cpu_time_s=1.0, working_set_mb=50.0, private_bytes_mb=40.0),
            e2e.ProcessResourceSample(elapsed_s=15.0, cpu_time_s=5.0, working_set_mb=50.5, private_bytes_mb=40.2),
            e2e.ProcessResourceSample(elapsed_s=25.0, cpu_time_s=9.0, working_set_mb=51.0, private_bytes_mb=40.4),
            e2e.ProcessResourceSample(elapsed_s=30.0, cpu_time_s=11.0, working_set_mb=51.2, private_bytes_mb=40.5),
        ]
        ok_cpu, _, errs_cpu = e2e.evaluate_soak_resource_samples(high_cpu_samples, warmup_s=5.0, cpu_count=4)
        self.assertFalse(ok_cpu)
        self.assertIn("CPU", "; ".join(errs_cpu))

        # 3) 内存持续泄漏（斜率 > 15 MB/min）-> FAIL
        leak_samples = [
            e2e.ProcessResourceSample(elapsed_s=0.0, cpu_time_s=0.0, working_set_mb=50.0, private_bytes_mb=40.0),
            e2e.ProcessResourceSample(elapsed_s=5.0, cpu_time_s=0.1, working_set_mb=52.0, private_bytes_mb=42.0),
            e2e.ProcessResourceSample(elapsed_s=15.0, cpu_time_s=0.2, working_set_mb=62.0, private_bytes_mb=52.0),
            e2e.ProcessResourceSample(elapsed_s=25.0, cpu_time_s=0.3, working_set_mb=72.0, private_bytes_mb=62.0),
            e2e.ProcessResourceSample(elapsed_s=30.0, cpu_time_s=0.35, working_set_mb=77.0, private_bytes_mb=67.0),
        ]
        ok_leak, summary_leak, errs_leak = e2e.evaluate_soak_resource_samples(leak_samples, warmup_s=5.0, cpu_count=4)
        self.assertFalse(ok_leak)
        self.assertGreater(summary_leak.ws_slope_mb_per_min, 15.0)
        self.assertIn("斜率", "; ".join(errs_leak))

    def test_run_soak_resource_checks_with_mock_clock_and_sampler(self) -> None:
        with tempfile.TemporaryDirectory() as tmp:
            tmp_dir = Path(tmp)
            island_exe = tmp_dir / "LyricIsland.exe"
            island_exe.write_bytes(b"fake-island")

            now = [0.0]
            sample_idx = [0]

            def fake_clock() -> float:
                return now[0]

            def fake_sleep(sec: float) -> None:
                now[0] += sec

            def fake_sampler(_pid: int) -> tuple[float, float, float]:
                idx = sample_idx[0]
                sample_idx[0] += 1
                # 平稳空闲：每次采样仅增加极小 CPU 时间，内存稳定在 55 MB
                return (idx * 0.02, 55.0 + idx * 0.05, 42.0 + idx * 0.03)

            config = e2e.GateConfig(
                island_exe=island_exe,
                soak_seconds=30.0,
                soak_sample_interval_s=5.0,
                soak_warmup_s=5.0,
                shutdown_timeout_s=1.0,
            )
            results = e2e.run_soak_resource_checks(
                config,
                tmp_dir / "work",
                launcher=lambda _c, _e, _w: FakeProcess(pid=8100),
                pipe_requester=lambda _p, _cmd, _v, _t: {"success": True, "settings": {}},
                resource_sampler=fake_sampler,
                sleep_fn=fake_sleep,
                clock_fn=fake_clock,
                is_windows=True,
            )
            self.assertEqual(len(results), 1)
            self.assertEqual(results[0].status, "PASS", results[0].detail)
            self.assertIn("空闲CPU均值=", results[0].detail)
            self.assertIn("斜率=", results[0].detail)

    def test_dual_process_persist_sync_restart_retention_full_closed_loop(self) -> None:
        with tempfile.TemporaryDirectory() as tmp:
            tmp_dir = Path(tmp)
            island_exe = tmp_dir / "LyricIsland.exe"
            center_exe = tmp_dir / "LyricIsland.Center.exe"
            island_exe.write_bytes(b"fake-island")
            center_exe.write_bytes(b"fake-center")

            launched_procs: list[FakeProcess] = []
            seen_data_dirs: list[str] = []
            seen_cmds: list[list[str]] = []
            pipe_runtime_state: dict[str, dict[str, Any]] = {}
            probe_calls: list[tuple[str, bool]] = []

            def fake_launcher(cmd: list[str], env: dict[str, str], cwd: Path | None) -> FakeProcess:
                data_dir = Path(env["LYRICISLAND_NATIVE_DATA"])
                pipe_name = env["LYRICISLAND_TEST_PIPE"]
                seen_data_dirs.append(str(data_dir))
                seen_cmds.append(list(cmd))
                if cmd[0] == str(island_exe):
                    # 模拟真实 LyricIsland.exe 启动时从同沙箱 settings.json 加载配置
                    settings_file = data_dir / "settings.json"
                    if settings_file.is_file():
                        loaded = json.loads(settings_file.read_text(encoding="utf-8"))
                    else:
                        loaded = {"SettingsTheme": "System"}
                    pipe_runtime_state[pipe_name] = loaded
                proc = FakeProcess(pid=7300 + len(launched_procs))
                launched_procs.append(proc)
                return proc

            def fake_pipe(pipe_path: str, command: str, value: Any, timeout_s: float) -> dict[str, Any]:
                pipe_name = pipe_path.rsplit("\\", 1)[-1]
                state = pipe_runtime_state.setdefault(pipe_name, {"SettingsTheme": "System"})
                if command == "state":
                    return {"success": True, "settings": dict(state)}
                if command == "update":
                    state[value["key"]] = value["value"]
                    # 模拟真实控制中心/Island 将变更落盘到沙箱 settings.json
                    data_dir = Path(seen_data_dirs[-1])
                    (data_dir / "settings.json").write_text(json.dumps(state, ensure_ascii=False), encoding="utf-8")
                    return {"success": True}
                return {"success": False}

            def fake_uia_probe(pid: int, **kwargs: Any) -> e2e.uia_e2e.ProcessUiaProbeResult:
                mode = str(kwargs.get("mode", "center"))
                interact = bool(kwargs.get("interact", False))
                probe_calls.append((mode, interact))
                if mode == "island":
                    payload = {
                        "pid": pid,
                        "probe_error": "",
                        "windows": [
                            {
                                "hwnd": 0x3010,
                                "hwnd_hex": "0x3010",
                                "pid": pid,
                                "class_name": "LyricIslandHostWindow",
                                "title": "点屿 · DotIsle",
                                "visible": True,
                                "minimized": False,
                                "ex_style": 0,
                                "rect": {
                                    "left": 700,
                                    "top": 12,
                                    "right": 1100,
                                    "bottom": 52,
                                    "width": 400,
                                    "height": 40,
                                },
                                "responsive_before": True,
                                "responsive_after": True,
                                "uia_root": {
                                    "name": "点屿 · DotIsle",
                                    "control_type": "ControlType.Window",
                                    "bounding_rect": {
                                        "left": 700,
                                        "top": 12,
                                        "right": 1100,
                                        "bottom": 52,
                                        "width": 400,
                                        "height": 40,
                                    },
                                    "depth": 0,
                                },
                                "uia_nodes": [],
                            }
                        ],
                    }
                else:
                    payload = {
                        "pid": pid,
                        "probe_error": "",
                        "windows": [
                            {
                                "hwnd": 0x4010,
                                "hwnd_hex": "0x4010",
                                "pid": pid,
                                "class_name": "MyGoWindowClass",
                                "title": "点屿 · 控制中心",
                                "visible": True,
                                "minimized": False,
                                "ex_style": 0,
                                "rect": {
                                    "left": 120,
                                    "top": 80,
                                    "right": 1340,
                                    "bottom": 840,
                                    "width": 1220,
                                    "height": 760,
                                },
                                "responsive_before": True,
                                "responsive_after": True,
                                "uia_root": {
                                    "name": "点屿 · 控制中心",
                                    "control_type": "ControlType.Window",
                                    "bounding_rect": {
                                        "left": 120,
                                        "top": 80,
                                        "right": 1340,
                                        "bottom": 840,
                                        "width": 1220,
                                        "height": 760,
                                    },
                                    "depth": 0,
                                },
                                "uia_nodes": [],
                                "interaction": {
                                    "performed": interact,
                                    "foreground_succeeded": interact,
                                    "focus_attempted": interact,
                                    "post_wm_null_responsive": True,
                                    "control_action": {
                                        "attempted": interact,
                                        "succeeded": interact,
                                        "probe_kind": "uia_toggle" if interact else "",
                                        "pattern": "TogglePattern" if interact else "",
                                        "control_name": "深色模式" if interact else "",
                                        "control_type": "ControlType.CheckBox" if interact else "",
                                        "state_before": "Off" if interact else "",
                                        "state_after": "On" if interact else "",
                                        "fallback_used": False,
                                    },
                                    "notes": "control_probe=uia_toggle" if interact else "",
                                },
                            }
                        ],
                    }
                return e2e.uia_e2e.parse_uia_probe_json(json.dumps(payload, ensure_ascii=False), pid=pid)

            config = e2e.GateConfig(
                island_exe=island_exe,
                center_exe=center_exe,
                require_center=True,
                expect_center_gui=True,
                startup_hold_s=0.01,
                shutdown_timeout_s=1.0,
            )
            res = e2e.run_dual_process_persist_sync_restart_check(
                config,
                tmp_dir / "work",
                launcher=fake_launcher,
                pipe_requester=fake_pipe,
                sleep_fn=lambda _s: None,
                uia_probe=fake_uia_probe,
                is_windows=True,
            )
            self.assertEqual(res.case_id, "dual-process-persist-sync-restart-retention")
            self.assertEqual(res.status, "PASS", res.detail)
            self.assertIn("TogglePattern", res.detail)
            self.assertIn("SettingsTheme='Dark'", res.detail)
            self.assertIn("零 #32770 弹窗", res.detail)

            # 4 次拉起（首次 Island + Center，重启后 Island + Center）全部绑定同一沙箱目录且退出零残留
            self.assertEqual(len(launched_procs), 4)
            self.assertEqual(len(set(seen_data_dirs)), 1)
            self.assertEqual(
                [cmd[1] for cmd in seen_cmds],
                ["--startup", "--page=settings", "--startup", "--page=settings"],
            )
            self.assertEqual(
                probe_calls,
                [("center", True), ("island", False), ("center", False), ("island", False)],
            )
            for p in launched_procs:
                self.assertIsNotNone(p.poll(), f"进程 pid={p.pid} 未退出")

            # 校验 JSON 与 Markdown 汇总报告均清晰记录该用例并正确返回退出码
            report = e2e.SuiteReport(results=[res], total_duration_s=res.duration_s, environment={"平台": "Test"})
            json_data = json.loads(e2e.render_json_summary(report))
            self.assertTrue(json_data["passed"])
            self.assertEqual(json_data["results"][0]["case_id"], "dual-process-persist-sync-restart-retention")
            self.assertEqual(json_data["results"][0]["status"], "PASS")

            md = e2e.render_markdown_summary(report)
            self.assertIn("`dual-process-persist-sync-restart-retention`", md)

            # CLI --json-out 实测写出有效 JSON
            bundle = _create_valid_artifact_bundle(tmp_dir / "dist", include_center=False)
            json_out = tmp_dir / "reports" / "summary.json"
            rc = e2e.main(["--artifact-dir", str(bundle), "--json-out", str(json_out)])
            self.assertEqual(rc, 0)
            cli_json = json.loads(json_out.read_text(encoding="utf-8"))
            self.assertTrue(cli_json["passed"])

    def test_dual_process_persist_sync_restart_fails_on_disk_loss_revert_or_dialog(self) -> None:
        scenarios = (
            "missing-first-disk-write",
            "pipe-sync-mismatch",
            "reverted-disk-after-restart",
            "reverted-pipe-after-restart",
            "restart-32770-dialog",
        )
        for scenario in scenarios:
            with self.subTest(scenario=scenario), tempfile.TemporaryDirectory() as tmp:
                tmp_dir = Path(tmp)
                island_exe = tmp_dir / "LyricIsland.exe"
                center_exe = tmp_dir / "LyricIsland.Center.exe"
                island_exe.write_bytes(b"fake-island")
                center_exe.write_bytes(b"fake-center")

                procs: list[FakeProcess] = []
                data_dir_ref: list[Path] = []
                island_starts = 0
                pipe_state: dict[str, Any] = {"SettingsTheme": "System"}

                def fake_launcher(cmd: list[str], env: dict[str, str], cwd: Path | None) -> FakeProcess:
                    nonlocal island_starts
                    data_dir = Path(env["LYRICISLAND_NATIVE_DATA"])
                    data_dir_ref.append(data_dir)
                    if cmd[0] == str(island_exe):
                        island_starts += 1
                        if island_starts == 2 and scenario == "reverted-disk-after-restart":
                            (data_dir / "settings.json").write_text(
                                json.dumps({"SettingsTheme": "System"}), encoding="utf-8"
                            )
                        if island_starts == 2 and scenario == "reverted-pipe-after-restart":
                            pipe_state["SettingsTheme"] = "System"
                    p = FakeProcess(pid=7400 + len(procs))
                    procs.append(p)
                    return p

                def fake_pipe(pipe_path: str, command: str, value: Any, timeout_s: float) -> dict[str, Any]:
                    if command == "state":
                        return {"success": True, "settings": dict(pipe_state)}
                    if command == "update":
                        if scenario != "pipe-sync-mismatch":
                            pipe_state[value["key"]] = value["value"]
                        if scenario != "missing-first-disk-write":
                            (data_dir_ref[-1] / "settings.json").write_text(
                                json.dumps({"SettingsTheme": value["value"]}), encoding="utf-8"
                            )
                        return {"success": True}
                    return {"success": False}

                center_probe_calls = 0

                def fake_uia_probe(pid: int, **kwargs: Any) -> e2e.uia_e2e.ProcessUiaProbeResult:
                    nonlocal center_probe_calls
                    mode = str(kwargs.get("mode", "center"))
                    interact = bool(kwargs.get("interact", False))
                    if mode == "center":
                        center_probe_calls += 1
                        if center_probe_calls == 2 and scenario == "restart-32770-dialog":
                            return e2e.uia_e2e.parse_uia_probe_json(
                                json.dumps(
                                    {
                                        "pid": pid,
                                        "probe_error": "",
                                        "windows": [
                                            {
                                                "hwnd": 0xDEAD,
                                                "hwnd_hex": "0xDEAD",
                                                "pid": pid,
                                                "class_name": "#32770",
                                                "title": "Crash Dialog",
                                                "visible": True,
                                                "is_dialog_32770": True,
                                                "rect": {
                                                    "left": 0,
                                                    "top": 0,
                                                    "right": 300,
                                                    "bottom": 200,
                                                    "width": 300,
                                                    "height": 200,
                                                },
                                                "responsive_before": True,
                                            }
                                        ],
                                    }
                                ),
                                pid=pid,
                            )
                        payload = {
                            "pid": pid,
                            "probe_error": "",
                            "windows": [
                                {
                                    "hwnd": 0x4100,
                                    "hwnd_hex": "0x4100",
                                    "pid": pid,
                                    "class_name": "MyGoWindowClass",
                                    "title": "点屿 · 控制中心",
                                    "visible": True,
                                    "minimized": False,
                                    "ex_style": 0,
                                    "rect": {
                                        "left": 100,
                                        "top": 80,
                                        "right": 1300,
                                        "bottom": 840,
                                        "width": 1200,
                                        "height": 760,
                                    },
                                    "responsive_before": True,
                                    "responsive_after": True,
                                    "uia_root": {
                                        "name": "点屿 · 控制中心",
                                        "control_type": "ControlType.Window",
                                        "depth": 0,
                                    },
                                    "uia_nodes": [],
                                    "interaction": {
                                        "performed": interact,
                                        "post_wm_null_responsive": True,
                                        "control_action": {
                                            "attempted": interact,
                                            "succeeded": interact,
                                            "probe_kind": "win32_click_key_fallback" if interact else "",
                                            "pattern": "WM_LBUTTONDOWN/WM_LBUTTONUP+VK_SPACE" if interact else "",
                                            "fallback_used": interact,
                                        },
                                    },
                                }
                            ],
                        }
                    else:
                        payload = {
                            "pid": pid,
                            "probe_error": "",
                            "windows": [
                                {
                                    "hwnd": 0x3100,
                                    "hwnd_hex": "0x3100",
                                    "pid": pid,
                                    "class_name": "LyricIslandHostWindow",
                                    "title": "点屿 · DotIsle",
                                    "visible": True,
                                    "rect": {
                                        "left": 700,
                                        "top": 12,
                                        "right": 1100,
                                        "bottom": 52,
                                        "width": 400,
                                        "height": 40,
                                    },
                                    "responsive_before": True,
                                    "uia_root": {
                                        "name": "点屿 · DotIsle",
                                        "control_type": "ControlType.Window",
                                        "depth": 0,
                                    },
                                    "uia_nodes": [],
                                }
                            ],
                        }
                    return e2e.uia_e2e.parse_uia_probe_json(json.dumps(payload, ensure_ascii=False), pid=pid)

                config = e2e.GateConfig(
                    island_exe=island_exe,
                    center_exe=center_exe,
                    require_center=True,
                    expect_center_gui=True,
                    startup_hold_s=0.01,
                    shutdown_timeout_s=1.0,
                )
                res = e2e.run_dual_process_persist_sync_restart_check(
                    config,
                    tmp_dir / "work",
                    launcher=fake_launcher,
                    pipe_requester=fake_pipe,
                    sleep_fn=lambda _s: None,
                    uia_probe=fake_uia_probe,
                    is_windows=True,
                )
                self.assertEqual(res.status, "FAIL", f"{scenario} unexpectedly passed: {res.detail}")
                for p in procs:
                    self.assertIsNotNone(p.poll(), f"场景 {scenario} 失败后进程 pid={p.pid} 存在残留")

    def test_default_center_routes_match_all_9_canonical_pages60_routes(self) -> None:
        self.assertEqual(
            e2e.DEFAULT_CENTER_ROUTES,
            ("overview", "island", "focus_todos", "widgets", "settings", "ai_quota", "mail", "hydration", "sedentary"),
        )

    def test_graceful_stop_tries_pipe_exit_first_and_catches_exit_time_crash(self) -> None:
        # 1. Named Pipe exit 正常以 exit=0 退出
        proc_ok = FakeProcess(pid=7101)
        seen_cmds: list[str] = []

        def pipe_clean(pipe_path: str, cmd: str, val: Any, timeout_s: float) -> dict[str, Any]:
            seen_cmds.append(cmd)
            proc_ok._returncode = 0
            return {"success": True}

        ok, rc, note = e2e._graceful_stop(
            proc_ok,
            2.0,
            is_windows=True,
            pipe_path=r"\\.\pipe\DotIsle.Test",
            pipe_requester=pipe_clean,
        )
        self.assertTrue(ok, note)
        self.assertEqual(rc, 0)
        self.assertEqual(seen_cmds, ["exit"])
        self.assertIn("Named Pipe exit", note)

        # 2. Named Pipe exit 触发退出期崩溃（0xC0000005）-> 必须捕获并判 FAIL
        proc_crash = FakeProcess(pid=7102)

        def pipe_crash(pipe_path: str, cmd: str, val: Any, timeout_s: float) -> dict[str, Any]:
            proc_crash._returncode = 0xC0000005
            return {"success": True}

        ok_c, rc_c, note_c = e2e._graceful_stop(
            proc_crash,
            2.0,
            is_windows=True,
            pipe_path=r"\\.\pipe\DotIsle.Test",
            pipe_requester=pipe_crash,
        )
        self.assertFalse(ok_c)
        self.assertEqual(rc_c, 0xC0000005)
        self.assertIn("崩溃", note_c)

        # 3. Win32 WM_CLOSE 路径优先且同样捕获退出期崩溃
        proc_wm = FakeProcess(pid=7103)

        def wm_close_crash(_pid: int) -> int:
            proc_wm._returncode = 0xC0000409
            return 1

        ok_w, rc_w, note_w = e2e._graceful_stop(proc_wm, 2.0, is_windows=True, wm_close_fn=wm_close_crash)
        self.assertFalse(ok_w)
        self.assertEqual(rc_w, 0xC0000409)
        self.assertIn("WM_CLOSE", note_w)

        # 4. 托盘常驻模式（LyricIsland.Center.exe）：WM_CLOSE 隐藏后进程仍存活 -> 视为预期并安全终止进程树（PASS）
        proc_tray = FakeProcess(pid=7104, ignore_terminate=True)
        taskkill_cmds: list[list[str]] = []

        def fake_taskkill_tray(cmd: list[str]) -> int:
            taskkill_cmds.append(cmd)
            proc_tray._returncode = 1
            return 0

        ok_t, rc_t, note_t = e2e._graceful_stop(
            proc_tray,
            0.05,
            is_windows=True,
            wm_close_fn=lambda _pid: 1,
            taskkill_runner=fake_taskkill_tray,
            tray_resident_on_wm_close=True,
        )
        self.assertTrue(ok_t, note_t)
        self.assertEqual(rc_t, 1)
        self.assertIn("托盘常驻", note_t)
        self.assertEqual(taskkill_cmds, [["taskkill", "/PID", "7104", "/T", "/F"]])

        # 5. 托盘常驻模式下若收到 WM_CLOSE 发生崩溃退出（0xC0000005），仍必须判 FAIL
        proc_tray_crash = FakeProcess(pid=7105)

        def wm_close_tray_crash(_pid: int) -> int:
            proc_tray_crash._returncode = 0xC0000005
            return 1

        ok_tc, rc_tc, note_tc = e2e._graceful_stop(
            proc_tray_crash,
            2.0,
            is_windows=True,
            wm_close_fn=wm_close_tray_crash,
            tray_resident_on_wm_close=True,
        )
        self.assertFalse(ok_tc)
        self.assertEqual(rc_tc, 0xC0000005)
        self.assertIn("崩溃", note_tc)

    def test_enforce_fail_closed_gate_blocks_silent_skips_and_missing_required_checks(self) -> None:
        with tempfile.TemporaryDirectory() as tmp:
            root = Path(tmp)
            island = root / "LyricIsland.exe"
            center = root / "LyricIsland.Center.exe"
            island.write_bytes(b"MZ")
            center.write_bytes(b"MZ")
            config = e2e.GateConfig(
                island_exe=island,
                center_exe=center,
                require_center=True,
                expect_center_gui=True,
                artifact_dir=root,
            )
            results = [
                e2e.CaseResult("startup-state-a-zero-config", "三态启动 E2E", "PASS", 0.1, "ok"),
                e2e.CaseResult("legacy-e2e-batch1", "Batch 1", "SKIP", 0.0, "skipped silently"),
            ]
            audit = e2e.enforce_fail_closed_gate(results, config, is_windows=True)
            self.assertEqual(audit.status, "FAIL")
            self.assertIn("禁止静默 SKIP", audit.detail)
            self.assertIn("缺少", audit.detail)

            # 补齐除 OTA 两项外的全部必检用例时，必须精准报错缺少 ota-updater-negative-security 与 ota-updater-inplace-upgrade
            base_required = [
                "artifact-required-binaries",
                "artifact-locales-json",
                "artifact-fonts-and-icons",
                "artifact-zero-residue",
                "post-package-zip-integrity",
                "startup-state-a-zero-config",
                "startup-state-b-legacy-upgrade",
                "startup-state-c-corrupt-immutable",
                "center-lyrics-worker",
                "dual-process-named-pipe-sync",
                *(f"center-page-{route}" for route in config.center_routes),
                "uia-island-window-and-tree",
                "dual-process-persist-sync-restart-retention",
                *(f"uia-center-page-{route}" for route in config.uia_center_routes),
                "soak-resource-gate",
                *(spec.case_id for spec in e2e.legacy_runner.ALL_LEGACY_CASES),
            ]
            without_ota = [e2e.CaseResult(cid, "cat", "PASS", 0.1, "ok") for cid in base_required]
            audit_missing_ota = e2e.enforce_fail_closed_gate(without_ota, config, is_windows=True)
            self.assertEqual(audit_missing_ota.status, "FAIL")
            self.assertIn("ota-updater-negative-security", audit_missing_ota.detail)
            self.assertIn("ota-updater-inplace-upgrade", audit_missing_ota.detail)
            self.assertNotIn("ota-upgrade-live-self-update", audit_missing_ota.detail)

            with_ota = without_ota + [
                e2e.CaseResult("ota-updater-negative-security", "OTA", "PASS", 0.1, "ok"),
                e2e.CaseResult("ota-updater-inplace-upgrade", "OTA", "PASS", 0.1, "ok"),
            ]
            audit_ok = e2e.enforce_fail_closed_gate(with_ota, config, is_windows=True)
            self.assertEqual(audit_ok.status, "PASS", audit_ok.detail)

    def test_run_legacy_batch1_e2e_checks_blocks_on_failure_and_preserves_attribution(self) -> None:
        with tempfile.TemporaryDirectory() as tmp:
            root = Path(tmp)
            runtime = _create_valid_artifact_bundle(root / "runtime")
            config = e2e.GateConfig(
                island_exe=runtime / "LyricIsland.exe",
                artifact_dir=runtime,
                legacy_e2e_evidence_dir=root / "evidence",
            )

            def fake_exec(
                cmd: list[str], env: dict[str, str], cwd: Path, timeout_s: float
            ) -> e2e.legacy_runner.SubprocessOutcome:
                if Path(cmd[1]).name == "verify_unified_center.py":
                    return e2e.legacy_runner.SubprocessOutcome(
                        returncode=1,
                        stdout="",
                        stderr="AssertionError: unified center pipe unresponsive",
                        duration_s=0.4,
                    )
                return e2e.legacy_runner.SubprocessOutcome(returncode=0, stdout="ok", stderr="", duration_s=0.2)

            cases = e2e.run_legacy_batch1_e2e_checks(
                config,
                root / "work",
                legacy_executor=fake_exec,
                is_windows=True,
                node_exe="/usr/bin/node",
                holder_exe=sys.executable,
            )
            self.assertEqual(len(cases), 17)
            failed = [c for c in cases if c.status == "FAIL"]
            self.assertEqual(len(failed), 1)
            self.assertEqual(failed[0].case_id, "legacy-verify-unified-center")
            self.assertIn("[APP_DEFECT]", failed[0].detail)
            case_ids = {c.case_id for c in cases}
            for spec in e2e.legacy_runner.BATCH2_LEGACY_CASES:
                self.assertIn(spec.case_id, case_ids)

    def test_full_e2e_suite_detects_temp_dir_handle_leak(self) -> None:
        with tempfile.TemporaryDirectory() as tmp:
            runtime = _create_valid_artifact_bundle(Path(tmp) / "runtime")
            config = e2e.GateConfig(artifact_dir=runtime)

            def locked_cleanup(_path: Path) -> None:
                raise PermissionError("WinError 32: file locked by leaked handle")

            report = e2e.run_full_e2e_suite(
                config,
                dir_cleanup_fn=locked_cleanup,
                sleep_fn=lambda _s: None,
            )
            self.assertFalse(report.passed)
            leak_case = next(r for r in report.results if r.case_id == "temp-dir-handle-leak-check")
            self.assertEqual(leak_case.status, "FAIL")
            self.assertIn("句柄泄漏", leak_case.detail)

    def test_dual_process_persist_sync_restart_splash_wait_and_single_retry(self) -> None:
        scenarios = (
            ("transient-splash-passes-on-retry", "PASS", 3),
            ("persistent-splash-fails-after-one-retry", "FAIL", 3),
            ("non-splash-overlap-fails-without-retry", "FAIL", 2),
        )
        for scenario, expected_status, expected_center_probes in scenarios:
            with self.subTest(scenario=scenario), tempfile.TemporaryDirectory() as tmp:
                tmp_dir = Path(tmp)
                island_exe = tmp_dir / "LyricIsland.exe"
                center_exe = tmp_dir / "LyricIsland.Center.exe"
                island_exe.write_bytes(b"fake-island")
                center_exe.write_bytes(b"fake-center")

                procs: list[FakeProcess] = []
                data_dir_ref: list[Path] = []
                pipe_state: dict[str, Any] = {"SettingsTheme": "System"}
                sleep_calls: list[float] = []

                def fake_launcher(cmd: list[str], env: dict[str, str], cwd: Path | None) -> FakeProcess:
                    data_dir_ref.append(Path(env["LYRICISLAND_NATIVE_DATA"]))
                    p = FakeProcess(pid=7600 + len(procs))
                    procs.append(p)
                    return p

                def fake_pipe(pipe_path: str, command: str, value: Any, timeout_s: float) -> dict[str, Any]:
                    if command == "state":
                        return {"success": True, "settings": dict(pipe_state)}
                    if command == "update":
                        pipe_state[value["key"]] = value["value"]
                        (data_dir_ref[-1] / "settings.json").write_text(
                            json.dumps({"SettingsTheme": value["value"]}), encoding="utf-8"
                        )
                        return {"success": True}
                    if command == "exit":
                        for proc in procs:
                            if proc.poll() is None:
                                proc._returncode = 0
                        return {"success": True}
                    return {"success": False}

                center_probe_calls = 0

                def make_overlap_nodes(second_name: str) -> list[dict[str, Any]]:
                    return [
                        {
                            "name": "上手引导",
                            "automation_id": "guide",
                            "control_type": "ControlType.Button",
                            "depth": 1,
                            "parent_index": 0,
                            "offscreen": False,
                            "bounding_rect": {
                                "left": 120,
                                "top": 120,
                                "right": 320,
                                "bottom": 180,
                                "width": 200,
                                "height": 60,
                            },
                        },
                        {
                            "name": second_name,
                            "automation_id": "overlay",
                            "control_type": "ControlType.Button",
                            "depth": 1,
                            "parent_index": 0,
                            "offscreen": False,
                            "bounding_rect": {
                                "left": 100,
                                "top": 80,
                                "right": 1100,
                                "bottom": 800,
                                "width": 1000,
                                "height": 720,
                            },
                        },
                    ]

                def fake_uia_probe(pid: int, **kwargs: Any) -> e2e.uia_e2e.ProcessUiaProbeResult:
                    nonlocal center_probe_calls
                    mode = str(kwargs.get("mode", "center"))
                    interact = bool(kwargs.get("interact", False))
                    if mode == "center":
                        center_probe_calls += 1
                        uia_nodes: list[dict[str, Any]] = []
                        if center_probe_calls == 2:
                            if scenario in (
                                "transient-splash-passes-on-retry",
                                "persistent-splash-fails-after-one-retry",
                            ):
                                uia_nodes = make_overlap_nodes("跳过开屏动画")
                            else:
                                uia_nodes = make_overlap_nodes("常规按钮")
                        elif center_probe_calls == 3 and scenario == "persistent-splash-fails-after-one-retry":
                            uia_nodes = make_overlap_nodes("跳过开屏动画")
                        payload = {
                            "pid": pid,
                            "probe_error": "",
                            "windows": [
                                {
                                    "hwnd": 0x4200,
                                    "hwnd_hex": "0x4200",
                                    "pid": pid,
                                    "class_name": "MyGoWindowClass",
                                    "title": "点屿 · 控制中心",
                                    "visible": True,
                                    "minimized": False,
                                    "ex_style": 0,
                                    "rect": {
                                        "left": 100,
                                        "top": 80,
                                        "right": 1300,
                                        "bottom": 840,
                                        "width": 1200,
                                        "height": 760,
                                    },
                                    "responsive_before": True,
                                    "responsive_after": True,
                                    "uia_root": {
                                        "name": "点屿 · 控制中心",
                                        "control_type": "ControlType.Window",
                                        "depth": 0,
                                    },
                                    "uia_nodes": uia_nodes,
                                    "interaction": {
                                        "performed": interact,
                                        "post_wm_null_responsive": True,
                                        "control_action": {
                                            "attempted": interact,
                                            "succeeded": interact,
                                            "probe_kind": "uia_toggle" if interact else "",
                                            "pattern": "TogglePattern" if interact else "",
                                            "control_name": "深色模式" if interact else "",
                                            "control_type": "ControlType.CheckBox" if interact else "",
                                            "state_before": "Off" if interact else "",
                                            "state_after": "On" if interact else "",
                                            "fallback_used": False,
                                        },
                                    },
                                }
                            ],
                        }
                    else:
                        payload = {
                            "pid": pid,
                            "probe_error": "",
                            "windows": [
                                {
                                    "hwnd": 0x3200,
                                    "hwnd_hex": "0x3200",
                                    "pid": pid,
                                    "class_name": "LyricIslandHostWindow",
                                    "title": "点屿 · DotIsle",
                                    "visible": True,
                                    "rect": {
                                        "left": 700,
                                        "top": 12,
                                        "right": 1100,
                                        "bottom": 52,
                                        "width": 400,
                                        "height": 40,
                                    },
                                    "responsive_before": True,
                                    "uia_root": {
                                        "name": "点屿 · DotIsle",
                                        "control_type": "ControlType.Window",
                                        "depth": 0,
                                    },
                                    "uia_nodes": [],
                                }
                            ],
                        }
                    return e2e.uia_e2e.parse_uia_probe_json(json.dumps(payload, ensure_ascii=False), pid=pid)

                config = e2e.GateConfig(
                    island_exe=island_exe,
                    center_exe=center_exe,
                    require_center=True,
                    expect_center_gui=True,
                    startup_hold_s=0.01,
                    shutdown_timeout_s=1.0,
                )
                res = e2e.run_dual_process_persist_sync_restart_check(
                    config,
                    tmp_dir / "work",
                    launcher=fake_launcher,
                    pipe_requester=fake_pipe,
                    sleep_fn=sleep_calls.append,
                    uia_probe=fake_uia_probe,
                    is_windows=True,
                )
                self.assertEqual(res.status, expected_status, res.detail)
                self.assertEqual(center_probe_calls, expected_center_probes)
                self.assertIn(2.2, sleep_calls)
                if expected_center_probes == 3:
                    self.assertIn(1.0, sleep_calls)
                else:
                    self.assertNotIn(1.0, sleep_calls)
                for p in procs:
                    self.assertIsNotNone(p.poll(), f"场景 {scenario} 后进程 pid={p.pid} 存在残留")


if __name__ == "__main__":
    unittest.main()
