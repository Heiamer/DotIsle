"""tests/qa_ota_upgrade_e2e.py 跨平台（Linux + Windows）单元测试。"""

from __future__ import annotations

import json
import subprocess
import sys
import tempfile
import unittest
from pathlib import Path
from typing import Any

TESTS_DIR = Path(__file__).resolve().parent
if str(TESTS_DIR) not in sys.path:
    sys.path.insert(0, str(TESTS_DIR))
import qa_ota_upgrade_e2e as ota_e2e  # noqa: E402


class FakeProcess:
    def __init__(self, *, pid: int = 5000, early_exit_code: int | None = None, on_start: Any = None) -> None:
        self.pid = pid
        self._rc = early_exit_code
        self.terminated = False
        self.killed = False
        if on_start is not None:
            on_start()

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


def _make_runtime_dir(root: Path) -> Path:
    root.mkdir(parents=True, exist_ok=True)
    for name in (
        "LyricIsland.exe",
        "LyricIsland.Center.exe",
        "DotIsle.Updater.exe",
        "dotisle_core.dll",
        "dotisle_desktop.dll",
    ):
        (root / name).write_bytes(f"MZ-real-{name}".encode("ascii"))
    locales = root / "Assets" / "Locales"
    locales.mkdir(parents=True, exist_ok=True)
    (locales / "zh-CN.json").write_text(json.dumps({"app.name": "点屿"}, ensure_ascii=False), encoding="utf-8")
    fonts = root / "Assets" / "Fonts"
    fonts.mkdir(parents=True, exist_ok=True)
    (fonts / "Inter.ttf").write_bytes(b"TTF-DATA")
    (root / "Assets" / "LyricIsland-v3.ico").write_bytes(b"ICO-DATA")
    return root


class QaOtaUpgradeE2eTests(unittest.TestCase):
    def test_verify_ota_package_and_manifest_passes_and_rejects_tampering(self) -> None:
        with tempfile.TemporaryDirectory() as tmp:
            tmp_dir = Path(tmp)
            runtime = _make_runtime_dir(tmp_dir / "runtime")
            fixture = ota_e2e.prepare_ota_upgrade_fixture(artifact_dir=runtime, work_dir=tmp_dir / "ota")

            # 1. 合法包 + 合法清单 + 合法 ECDSA P-256 签名 -> PASS
            ok, msg = ota_e2e.verify_ota_package_and_manifest(
                package_zip=fixture["pkg_zip"],
                version=ota_e2e.NEW_VERSION,
                manifest_bytes=fixture["manifest_bytes"],
                sig_text=fixture["sig_text"],
                pubkey_xy_hex=fixture["pubkey_xy_hex"],
            )
            self.assertTrue(ok, msg)

            # 2. 篡改清单 -> 必须被签名校验硬拒绝
            bad_ok, bad_msg = ota_e2e.verify_ota_package_and_manifest(
                package_zip=fixture["pkg_zip"],
                version=ota_e2e.NEW_VERSION,
                manifest_bytes=fixture["tampered_manifest_bytes"],
                sig_text=fixture["sig_text"],
                pubkey_xy_hex=fixture["pubkey_xy_hex"],
            )
            self.assertFalse(bad_ok)
            self.assertIn("签名校验失败", bad_msg)

            # 3. 非法版本号（路径穿越）-> 必须硬拒绝
            trav_ok, trav_msg = ota_e2e.verify_ota_package_and_manifest(
                package_zip=fixture["pkg_zip"],
                version="../evil",
                manifest_bytes=fixture["manifest_bytes"],
                sig_text=fixture["sig_text"],
                pubkey_xy_hex=fixture["pubkey_xy_hex"],
            )
            self.assertFalse(trav_ok)
            self.assertIn("清单中未找到合法 SHA-256 条目", trav_msg)

    def test_apply_verified_inplace_upgrade_preserves_data_and_cleans_obsolete_files(self) -> None:
        with tempfile.TemporaryDirectory() as tmp:
            tmp_dir = Path(tmp)
            runtime = _make_runtime_dir(tmp_dir / "runtime")
            fixture = ota_e2e.prepare_ota_upgrade_fixture(artifact_dir=runtime, work_dir=tmp_dir / "ota")
            old_dir: Path = fixture["old_dir"]

            self.assertTrue((old_dir / ota_e2e.OBSOLETE_OLD_FILE_REL).is_file())
            self.assertEqual(
                (old_dir / ota_e2e.VERSION_MARKER_REL).read_text(encoding="utf-8"), ota_e2e.OLD_MARKER_TEXT
            )

            ok_apply, apply_detail = ota_e2e.apply_verified_inplace_upgrade(
                target_dir=old_dir,
                package_zip=fixture["pkg_zip"],
                version=ota_e2e.NEW_VERSION,
                manifest_bytes=fixture["manifest_bytes"],
                sig_text=fixture["sig_text"],
                pubkey_xy_hex=fixture["pubkey_xy_hex"],
            )
            self.assertTrue(ok_apply, apply_detail)
            self.assertIn("原地替换完成", apply_detail)
            self.assertFalse((old_dir / ota_e2e.OBSOLETE_OLD_FILE_REL).exists())
            self.assertEqual(
                (old_dir / ota_e2e.VERSION_MARKER_REL).read_text(encoding="utf-8"), ota_e2e.NEW_MARKER_TEXT
            )
            self.assertEqual(
                (old_dir / "Data" / "settings.json").read_text(encoding="utf-8"),
                fixture["user_settings_content"],
            )

    def test_run_ota_upgrade_e2e_suite_production_hardened_path(self) -> None:
        """模拟生产加固构建（DOTISLE_ENABLE_TEST_HOOKS=OFF）：真 Updater 拒绝测试公钥 + 闭环替换 + 新版启动。"""
        with tempfile.TemporaryDirectory() as tmp:
            tmp_dir = Path(tmp)
            runtime = _make_runtime_dir(tmp_dir / "runtime")
            launched: list[list[str]] = []

            def fake_launcher(cmd: list[str], env: dict[str, str], cwd: Path | None) -> FakeProcess:
                launched.append(cmd)
                if "DotIsle.Updater.run.exe" in cmd[0]:
                    # 定位 --target 并模拟真实生产加固 Updater 写中文诊断日志
                    target_idx = cmd.index("--target") + 1
                    target_dir = Path(cmd[target_idx])
                    ver_idx = cmd.index("--version") + 1
                    ver = cmd[ver_idx]
                    log_dir = target_dir / "Logs" / "Update"
                    log_dir.mkdir(parents=True, exist_ok=True)
                    if ".." in ver:
                        (log_dir / f"updater-{ver.replace('/', '_')}-1.log").write_text(
                            "非法版本号\n", encoding="utf-8"
                        )
                        return FakeProcess(pid=6001, early_exit_code=1)
                    if "tampered" in cmd[cmd.index("--manifest") + 1]:
                        (log_dir / f"updater-{ver}-2.log").write_text("更新清单签名校验失败\n", encoding="utf-8")
                        return FakeProcess(pid=6002, early_exit_code=1)
                    # 生产加固构建忽略测试公钥，对测试签名返回签名校验失败
                    (log_dir / f"updater-{ver}-3.log").write_text("更新清单签名校验失败\n", encoding="utf-8")
                    return FakeProcess(pid=6003, early_exit_code=1)
                # 升级后的新版 LyricIsland.exe 正常驻留
                return FakeProcess(pid=6100)

            def fake_pipe(pipe_path: str, command: str, value: Any, timeout_s: float) -> dict[str, Any]:
                self.assertIn(".OtaNew.", pipe_path)
                if command == "state":
                    return {"success": True, "settings": {"SettingsTheme": "Dark"}}
                return {"success": False}

            outcomes = ota_e2e.run_ota_upgrade_e2e_suite(
                artifact_dir=runtime,
                work_dir=tmp_dir / "work",
                pipe_prefix="LyricIsland.Test.Pipe",
                launcher=fake_launcher,
                pipe_requester=fake_pipe,
                sleep_fn=lambda _s: None,
                is_windows=True,
            )
            self.assertEqual(len(outcomes), 2)
            self.assertTrue(all(o.passed for o in outcomes), outcomes)
            self.assertEqual(outcomes[0].case_id, "ota-updater-negative-security")
            self.assertEqual(outcomes[1].case_id, "ota-updater-inplace-upgrade")
            self.assertIn("强验签零削弱", outcomes[1].detail)
            self.assertIn("新版 LyricIsland.exe 实机启动与 Named Pipe 握手通过", outcomes[1].detail)

    def test_run_ota_upgrade_e2e_suite_missing_updater_fails(self) -> None:
        with tempfile.TemporaryDirectory() as tmp:
            tmp_dir = Path(tmp)
            runtime = _make_runtime_dir(tmp_dir / "runtime")
            (runtime / "DotIsle.Updater.exe").unlink()
            outcomes = ota_e2e.run_ota_upgrade_e2e_suite(
                artifact_dir=runtime,
                work_dir=tmp_dir / "work",
                pipe_prefix="LyricIsland.Test.Pipe",
                is_windows=True,
            )
            self.assertEqual(len(outcomes), 1)
            self.assertFalse(outcomes[0].passed)
            self.assertIn("DotIsle.Updater.exe", outcomes[0].detail)


if __name__ == "__main__":
    unittest.main()
