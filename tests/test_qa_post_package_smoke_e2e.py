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

    def test_desktop_dll_pe_export_parser_and_abi_verification(self) -> None:
        import struct

        def _build_minimal_pe64_with_exports(names: tuple[str, ...]) -> bytes:
            # 最小合法 PE32+（单节 .edata，RVA=0x1000, RawPtr=0x200）
            dos = bytearray(0x80)
            dos[0:2] = b"MZ"
            struct.pack_into("<I", dos, 0x3C, 0x80)

            pe_sig = b"PE\x00\x00"
            coff = struct.pack("<HHIIIHH", 0x8664, 1, 0, 0, 0, 0xF0, 0x2022)
            opt = bytearray(0xF0)
            struct.pack_into("<H", opt, 0, 0x20B)  # PE32+
            struct.pack_into("<I", opt, 108, 16)  # NumberOfRvaAndSizes
            struct.pack_into("<II", opt, 112, 0x1000, 0x400)  # Export Table RVA & Size

            sec = bytearray(40)
            sec[0:6] = b".edata"
            struct.pack_into("<IIII", sec, 8, 0x400, 0x1000, 0x400, 0x200)

            headers = bytes(dos) + pe_sig + coff + bytes(opt) + bytes(sec)
            headers = headers.ljust(0x200, b"\x00")

            # Export Directory (40 bytes) + NamePointerTable + strings
            edata = bytearray(0x400)
            name_ptrs_rva = 0x1000 + 40
            strings_offset = 40 + 4 * len(names)
            struct.pack_into("<I", edata, 24, len(names))  # NumberOfNames
            struct.pack_into("<I", edata, 32, name_ptrs_rva)  # AddressOfNames
            cursor = strings_offset
            for idx, sym in enumerate(names):
                struct.pack_into("<I", edata, 40 + idx * 4, 0x1000 + cursor)
                raw = sym.encode("ascii") + b"\x00"
                edata[cursor : cursor + len(raw)] = raw
                cursor += len(raw)
            return headers + bytes(edata)

        with tempfile.TemporaryDirectory() as tmp:
            tmp_dir = Path(tmp)
            good_dll = tmp_dir / "dotisle_desktop.dll"
            good_dll.write_bytes(_build_minimal_pe64_with_exports(smoke_e2e.REQUIRED_DESKTOP_DLL_EXPORTS))

            parsed = smoke_e2e.parse_pe_export_names(good_dll.read_bytes())
            self.assertEqual(set(parsed), set(smoke_e2e.REQUIRED_DESKTOP_DLL_EXPORTS))

            class _FakeDesktopDll:
                def dotisle_desktop_run(self) -> int:
                    return 0

                def dotisle_desktop_snapshot(self) -> int:
                    return 0

                def dotisle_desktop_stop(self) -> int:
                    return 0

                def dotisle_desktop_layout(self) -> int:
                    return 0

                def dotisle_desktop_verify(self) -> int:
                    return 0

                def dotisle_desktop_abi(self) -> int:
                    return 1

                def dotisle_desktop_preview(self) -> int:
                    return 0

            ok, detail = smoke_e2e.verify_desktop_dll_abi(
                good_dll,
                is_windows=True,
                dll_loader=lambda _p: _FakeDesktopDll(),
            )
            self.assertTrue(ok, detail)
            self.assertIn("abi=1", detail)

            # 缺失必需符号 -> FAIL
            missing_dll = tmp_dir / "missing_sym.dll"
            missing_dll.write_bytes(_build_minimal_pe64_with_exports(("dotisle_desktop_run",)))
            ok_miss, detail_miss = smoke_e2e.verify_desktop_dll_abi(missing_dll, is_windows=False)
            self.assertFalse(ok_miss)
            self.assertIn("PE 导出表缺少必需 C ABI 符号", detail_miss)

            # Windows WinDLL 加载失败（如缺失 VCRUNTIME140.dll）-> FAIL
            def _failing_loader(_p: str) -> Any:
                raise OSError("Could not find module or one of its dependencies")

            ok_load, detail_load = smoke_e2e.verify_desktop_dll_abi(
                good_dll,
                is_windows=True,
                dll_loader=_failing_loader,
            )
            self.assertFalse(ok_load)
            self.assertIn("WinDLL", detail_load)

    def test_verify_desktop_dll_abi_uses_isolated_subprocess_on_windows_default(self) -> None:
        import struct

        def _build_minimal_pe64_with_exports(names: tuple[str, ...]) -> bytes:
            dos = bytearray(0x80)
            dos[0:2] = b"MZ"
            struct.pack_into("<I", dos, 0x3C, 0x80)
            pe_sig = b"PE\x00\x00"
            coff = struct.pack("<HHIIIHH", 0x8664, 1, 0, 0, 0, 0xF0, 0x2022)
            opt = bytearray(0xF0)
            struct.pack_into("<H", opt, 0, 0x20B)
            struct.pack_into("<I", opt, 108, 16)
            struct.pack_into("<II", opt, 112, 0x1000, 0x400)
            sec = bytearray(40)
            sec[0:6] = b".edata"
            struct.pack_into("<IIII", sec, 8, 0x400, 0x1000, 0x400, 0x200)
            headers = (bytes(dos) + pe_sig + coff + bytes(opt) + bytes(sec)).ljust(0x200, b"\x00")
            edata = bytearray(0x400)
            name_ptrs_rva = 0x1000 + 40
            strings_offset = 40 + 4 * len(names)
            struct.pack_into("<I", edata, 24, len(names))
            struct.pack_into("<I", edata, 32, name_ptrs_rva)
            cursor = strings_offset
            for idx, sym in enumerate(names):
                struct.pack_into("<I", edata, 40 + idx * 4, 0x1000 + cursor)
                raw = sym.encode("ascii") + b"\x00"
                edata[cursor : cursor + len(raw)] = raw
                cursor += len(raw)
            return headers + bytes(edata)

        with tempfile.TemporaryDirectory() as tmp:
            good_dll = Path(tmp) / "dotisle_desktop.dll"
            good_dll.write_bytes(_build_minimal_pe64_with_exports(smoke_e2e.REQUIRED_DESKTOP_DLL_EXPORTS))

            captured_cmds: list[list[str]] = []

            def _ok_runner(cmd: list[str], **_kwargs: Any) -> subprocess.CompletedProcess[str]:
                captured_cmds.append(list(cmd))
                return subprocess.CompletedProcess(
                    args=cmd,
                    returncode=0,
                    stdout=json.dumps({"ok": True, "abi": 2}) + "\n",
                    stderr="",
                )

            ok, detail = smoke_e2e.verify_desktop_dll_abi(
                good_dll,
                is_windows=True,
                subprocess_runner=_ok_runner,
            )
            self.assertTrue(ok, detail)
            self.assertIn("abi=2", detail)
            self.assertEqual(len(captured_cmds), 1)
            self.assertEqual(captured_cmds[0][0], sys.executable)
            self.assertEqual(captured_cmds[0][1], "-c")
            self.assertIn("FreeLibrary", captured_cmds[0][2])
            self.assertEqual(captured_cmds[0][3], str(good_dll))
            self.assertEqual(
                json.loads(captured_cmds[0][4]),
                list(smoke_e2e.REQUIRED_DESKTOP_DLL_EXPORTS),
            )

            # abi <= 0 必须硬阻断
            def _zero_abi_runner(cmd: list[str], **_kwargs: Any) -> subprocess.CompletedProcess[str]:
                return subprocess.CompletedProcess(
                    args=cmd,
                    returncode=0,
                    stdout=json.dumps({"ok": True, "abi": 0}) + "\n",
                    stderr="",
                )

            ok_zero, detail_zero = smoke_e2e.verify_desktop_dll_abi(
                good_dll,
                is_windows=True,
                subprocess_runner=_zero_abi_runner,
            )
            self.assertFalse(ok_zero)
            self.assertIn("非法版本号", detail_zero)

            # 子进程非 0 退出码必须硬阻断
            def _fail_exit_runner(cmd: list[str], **_kwargs: Any) -> subprocess.CompletedProcess[str]:
                return subprocess.CompletedProcess(
                    args=cmd,
                    returncode=2,
                    stdout=json.dumps({"ok": False, "stage": "load", "error": "missing VCRUNTIME140.dll"}) + "\n",
                    stderr="",
                )

            ok_fail, detail_fail = smoke_e2e.verify_desktop_dll_abi(
                good_dll,
                is_windows=True,
                subprocess_runner=_fail_exit_runner,
            )
            self.assertFalse(ok_fail)
            self.assertIn("WinDLL", detail_fail)
            self.assertIn("VCRUNTIME140.dll", detail_fail)

            # 子进程崩溃（无 JSON 输出且非 0 退出码）同样硬阻断
            def _crash_runner(cmd: list[str], **_kwargs: Any) -> subprocess.CompletedProcess[str]:
                return subprocess.CompletedProcess(
                    args=cmd,
                    returncode=3221225477,
                    stdout="",
                    stderr="access violation",
                )

            ok_crash, detail_crash = smoke_e2e.verify_desktop_dll_abi(
                good_dll,
                is_windows=True,
                subprocess_runner=_crash_runner,
            )
            self.assertFalse(ok_crash)
            self.assertIn("exit=3221225477", detail_crash)


if __name__ == "__main__":
    unittest.main()
