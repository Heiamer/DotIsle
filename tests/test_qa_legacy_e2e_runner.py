"""tests/qa_legacy_e2e_runner.py 跨平台单元测试（Batch 1 命令构造、故障归因矩阵、日志落盘）。"""

from __future__ import annotations

import struct
import sys
import tempfile
import unittest
import zlib
from pathlib import Path

TESTS_DIR = Path(__file__).resolve().parent
if str(TESTS_DIR) not in sys.path:
    sys.path.insert(0, str(TESTS_DIR))

import qa_legacy_e2e_runner as runner  # noqa: E402
import verify_visual_regressions as visual_regressions  # noqa: E402


def _png_chunk(chunk_type: bytes, data: bytes) -> bytes:
    crc = zlib.crc32(chunk_type + data) & 0xFFFFFFFF
    return struct.pack(">I4s", len(data), chunk_type) + data + struct.pack(">I", crc)


def _encode_png(
    width: int,
    height: int,
    pixels: bytes,
    *,
    channels: int = 4,
    row_filters: tuple[int, ...] | None = None,
    split_idat: bool = False,
) -> bytes:
    color_type = 6 if channels == 4 else 2
    row_bytes = width * channels
    assert len(pixels) == height * row_bytes
    if row_filters is None:
        row_filters = (0,) * height
    assert len(row_filters) == height

    raw = bytearray()
    prev = bytes(row_bytes)
    for y in range(height):
        row = pixels[y * row_bytes : (y + 1) * row_bytes]
        ftype = row_filters[y]
        raw.append(ftype)
        if ftype == 0:
            raw.extend(row)
        elif ftype == 1:
            for i in range(row_bytes):
                left = row[i - channels] if i >= channels else 0
                raw.append((row[i] - left) & 0xFF)
        elif ftype == 2:
            for i in range(row_bytes):
                raw.append((row[i] - prev[i]) & 0xFF)
        elif ftype == 3:
            for i in range(row_bytes):
                left = row[i - channels] if i >= channels else 0
                raw.append((row[i] - ((left + prev[i]) >> 1)) & 0xFF)
        elif ftype == 4:
            for i in range(row_bytes):
                left = row[i - channels] if i >= channels else 0
                up = prev[i]
                up_left = prev[i - channels] if i >= channels else 0
                pred = visual_regressions._paeth_predictor(left, up, up_left)
                raw.append((row[i] - pred) & 0xFF)
        else:
            raise ValueError(ftype)
        prev = row

    compressed = zlib.compress(bytes(raw))
    ihdr = struct.pack(">IIBBBBB", width, height, 8, color_type, 0, 0, 0)
    parts = [visual_regressions.PNG_SIGNATURE, _png_chunk(b"IHDR", ihdr)]
    if split_idat and len(compressed) > 4:
        mid = len(compressed) // 2
        parts.append(_png_chunk(b"IDAT", compressed[:mid]))
        parts.append(_png_chunk(b"IDAT", compressed[mid:]))
    else:
        parts.append(_png_chunk(b"IDAT", compressed))
    parts.append(_png_chunk(b"IEND", b""))
    return b"".join(parts)


class QaLegacyE2eRunnerTests(unittest.TestCase):
    def test_batch1_contains_all_10_category_a_scripts(self) -> None:
        self.assertEqual(len(runner.BATCH1_LEGACY_CASES), 10)
        scripts = [Path(spec.script_rel).name for spec in runner.BATCH1_LEGACY_CASES]
        self.assertEqual(
            scripts,
            [
                "verify_update_sources.py",
                "verify_pomodoro.py",
                "verify_fullscreen_auto_hide.py",
                "verify_center_tray_lifecycle.py",
                "verify_unified_center.py",
                "verify_relay_balance.py",
                "verify_data_sources.py",
                "verify_antigravity_quota.py",
                "benchmark_center.py",
                "benchmark_idle_reminders.py",
            ],
        )

    def test_batch2_contains_all_7_category_a_scripts_and_all_legacy_has_17(self) -> None:
        self.assertEqual(len(runner.BATCH2_LEGACY_CASES), 7)
        self.assertEqual(len(runner.ALL_LEGACY_CASES), 17)
        scripts = [Path(spec.script_rel).name for spec in runner.BATCH2_LEGACY_CASES]
        self.assertEqual(
            scripts,
            [
                "verify_progress_preview.py",
                "verify_gesture_practice.py",
                "verify_visual_regressions.py",
                "verify_reminder_plugins.py",
                "verify_resident.py",
                "verify_memory_budget.py",
                "verify_messages_and_mail.py",
            ],
        )
        for spec in runner.ALL_LEGACY_CASES:
            self.assertTrue(
                (runner.REPO_ROOT / spec.script_rel).is_file(), f"Missing registered script: {spec.script_rel}"
            )

    def test_classify_failure_distinguishes_script_adaptation_vs_app_defect(self) -> None:
        # 1. 脚本/适配错误
        for case_name, rc, stderr, stdout in [
            ("syntax_error", 1, "Traceback (most recent call last):\nSyntaxError: invalid syntax", ""),
            ("import_error", 1, "Traceback (most recent call last):\nModuleNotFoundError: No module named 'foo'", ""),
            ("argparse_error", 2, "usage: verify_x.py\nerror: unrecognized arguments: --foo", ""),
            (
                "missing_runtime_files",
                1,
                "Traceback (most recent call last):\nFileNotFoundError: [Errno 2] No such file: 'Assets/RuntimeFiles.json'",
                "",
            ),
            ("missing_node", 127, "node.exe not found in PATH", ""),
        ]:
            with self.subTest(case=case_name):
                attr = runner.classify_failure(rc, stdout, stderr)
                self.assertEqual(attr.category, runner.ATTRIBUTION_SCRIPT_ERROR, f"{case_name}: {attr}")
                self.assertEqual(attr.tag, "[SCRIPT/ADAPTATION_ERROR]")

        # 2. 应用缺陷
        for case_name, rc, stderr, stdout in [
            ("assertion_error", 1, "AssertionError: expected visible=True", ""),
            ("pipe_timeout", 1, "TimeoutError: Pipe response timed out: state", ""),
            ("access_violation", 0xC0000005, "Native process exited with 0xC0000005", ""),
            ("app_timeout", 124, "", ""),
            ("generic_nonzero", 1, "balance mismatch", ""),
        ]:
            with self.subTest(case=case_name):
                attr = runner.classify_failure(rc, stdout, stderr, timed_out=(case_name == "app_timeout"))
                self.assertEqual(attr.category, runner.ATTRIBUTION_APP_DEFECT, f"{case_name}: {attr}")
                self.assertEqual(attr.tag, "[APP_DEFECT]")

    def test_build_case_command_handles_antigravity_and_single_runtime_benchmarks(self) -> None:
        with tempfile.TemporaryDirectory() as tmp:
            root = Path(tmp)
            runtime = root / "runtime"
            runtime.mkdir()
            scratch = root / "scratch"
            scratch.mkdir()
            report = root / "report.json"

            # antigravity_quota：定位 node 与 holder
            ag_spec = next(s for s in runner.BATCH1_LEGACY_CASES if s.case_id == "legacy-verify-antigravity-quota")
            cmd, pre_err = runner.build_case_command(
                ag_spec,
                runtime_dir=runtime,
                scratch_dir=scratch,
                report_path=report,
                node_exe="/usr/bin/node",
                holder_exe="/usr/bin/python3",
            )
            self.assertEqual(pre_err, "")
            self.assertIn("--node", cmd)
            self.assertIn("/usr/bin/node", cmd)
            self.assertIn("--holder", cmd)
            self.assertIn("/usr/bin/python3", cmd)

            # antigravity_quota 缺失 node -> 返回前置缺失依赖说明，绝不静默跳过
            _, missing_node_err = runner.build_case_command(
                ag_spec,
                runtime_dir=runtime,
                scratch_dir=scratch,
                report_path=report,
                node_exe="",
                holder_exe="/usr/bin/python3",
            )
            self.assertIn("node", missing_node_err)

            # benchmark_center 单产物预算模式
            bc_spec = next(s for s in runner.BATCH1_LEGACY_CASES if s.case_id == "legacy-benchmark-center")
            bc_cmd, bc_err = runner.build_case_command(
                bc_spec,
                runtime_dir=runtime,
                scratch_dir=scratch,
                report_path=report,
            )
            self.assertEqual(bc_err, "")
            self.assertIn("--runs", bc_cmd)
            self.assertIn("--max-first-window-ms", bc_cmd)

            # benchmark_idle_reminders 单产物 CI 窗口稳态模式
            bi_spec = next(s for s in runner.BATCH1_LEGACY_CASES if s.case_id == "legacy-benchmark-idle-reminders")
            bi_cmd, bi_err = runner.build_case_command(
                bi_spec,
                runtime_dir=runtime,
                scratch_dir=scratch,
                report_path=report,
            )
            self.assertEqual(bi_err, "")
            self.assertIn("--runtime", bi_cmd)
            self.assertIn("--warmup-seconds", bi_cmd)
            self.assertIn("--post-wait-seconds", bi_cmd)

            # Batch 2: progress_preview 需要 --scratch，memory_budget 带 --enforce 与 --pages
            pp_spec = next(s for s in runner.BATCH2_LEGACY_CASES if s.case_id == "legacy-verify-progress-preview")
            pp_cmd, pp_err = runner.build_case_command(
                pp_spec,
                runtime_dir=runtime,
                scratch_dir=scratch,
                report_path=report,
            )
            self.assertEqual(pp_err, "")
            self.assertIn("--scratch", pp_cmd)
            self.assertIn("--report", pp_cmd)

            mb_spec = next(s for s in runner.BATCH2_LEGACY_CASES if s.case_id == "legacy-verify-memory-budget")
            mb_cmd, mb_err = runner.build_case_command(
                mb_spec,
                runtime_dir=runtime,
                scratch_dir=scratch,
                report_path=report,
            )
            self.assertEqual(mb_err, "")
            self.assertIn("--enforce", mb_cmd)
            self.assertIn("--pages", mb_cmd)
            self.assertIn("--sample-seconds", mb_cmd)

            for spec in runner.BATCH2_LEGACY_CASES:
                cmd, err = runner.build_case_command(
                    spec,
                    runtime_dir=runtime,
                    scratch_dir=scratch,
                    report_path=report,
                )
                self.assertEqual(err, "", f"{spec.case_id} unexpected pre_err: {err}")
                self.assertIn("--runtime", cmd)
                self.assertIn("--report", cmd)

    def test_run_legacy_e2e_batch_persists_logs_and_attributes_failures(self) -> None:
        with tempfile.TemporaryDirectory() as tmp:
            root = Path(tmp)
            runtime = root / "runtime"
            runtime.mkdir()
            work_dir = root / "work"
            evidence = root / "evidence"

            def fake_executor(
                cmd: list[str], env: dict[str, str], cwd: Path, timeout_s: float
            ) -> runner.SubprocessOutcome:
                script_name = Path(cmd[1]).name
                if script_name == "verify_pomodoro.py":
                    return runner.SubprocessOutcome(
                        returncode=1,
                        stdout="pomodoro state=idle\n",
                        stderr="AssertionError: pomodoro countdown did not tick\n",
                        duration_s=1.25,
                    )
                if script_name == "verify_relay_balance.py":
                    return runner.SubprocessOutcome(
                        returncode=2,
                        stdout="",
                        stderr="usage: verify_relay_balance.py\nerror: unrecognized arguments: --bogus\n",
                        duration_s=0.12,
                    )
                return runner.SubprocessOutcome(
                    returncode=0,
                    stdout=f'{{"ok": true, "script": "{script_name}"}}\n',
                    stderr="",
                    duration_s=0.5,
                )

            outcomes = runner.run_legacy_e2e_batch(
                runtime_dir=runtime,
                work_dir=work_dir,
                evidence_dir=evidence,
                executor=fake_executor,
                node_exe="/usr/bin/node",
                holder_exe=sys.executable,
            )
            self.assertEqual(len(outcomes), 17)
            by_id = {o.case_id: o for o in outcomes}

            self.assertTrue(by_id["legacy-verify-update-sources"].passed)
            self.assertTrue(by_id["legacy-verify-progress-preview"].passed)
            self.assertTrue(by_id["legacy-verify-memory-budget"].passed)
            self.assertFalse(by_id["legacy-verify-pomodoro"].passed)
            self.assertEqual(by_id["legacy-verify-pomodoro"].attribution.category, runner.ATTRIBUTION_APP_DEFECT)
            self.assertIn("[APP_DEFECT]", by_id["legacy-verify-pomodoro"].detail)

            self.assertFalse(by_id["legacy-verify-relay-balance"].passed)
            self.assertEqual(by_id["legacy-verify-relay-balance"].attribution.category, runner.ATTRIBUTION_SCRIPT_ERROR)
            self.assertIn("[SCRIPT/ADAPTATION_ERROR]", by_id["legacy-verify-relay-balance"].detail)

            # 校验 17 个用例的完整日志文件均已落盘到 <evidence_dir>/legacy-e2e/<case_id>.log
            for o in outcomes:
                self.assertIsNotNone(o.log_path)
                assert o.log_path is not None
                self.assertTrue(o.log_path.is_file(), f"缺少日志: {o.log_path}")
                self.assertEqual(o.log_path.parent, evidence / "legacy-e2e")
                content = o.log_path.read_text(encoding="utf-8")
                self.assertIn("--- STDOUT ---", content)
                self.assertIn("--- STDERR ---", content)
                self.assertIn(f"EXIT_CODE: {o.returncode}", content)


class PngDecoderAndTopRegionTests(unittest.TestCase):
    def _sample_pixels(self, width: int, height: int, channels: int) -> bytes:
        data = bytearray()
        for y in range(height):
            for x in range(width):
                r = (x * 37 + y * 53 + 11) & 0xFF
                g = (x * 91 + y * 19 + 137) & 0xFF
                b = (x * 13 + y * 71 + 223) & 0xFF
                if channels == 4:
                    a = (255 - ((x + y) * 17)) & 0xFF
                    data.extend((r, g, b, a))
                else:
                    data.extend((r, g, b))
        return bytes(data)

    def test_decode_png_pixels_all_five_filters_rgba_and_rgb(self) -> None:
        width, height = 7, 10
        mixed_filters = (0, 1, 2, 3, 4, 4, 3, 2, 1, 0)
        for channels in (4, 3):
            expected = self._sample_pixels(width, height, channels)
            for label, filters, split_idat in [
                ("all-none", (0,) * height, False),
                ("all-sub", (1,) * height, False),
                ("all-up", (2,) * height, False),
                ("all-average", (3,) * height, False),
                ("all-paeth", (4,) * height, True),
                ("mixed-5-filters", mixed_filters, True),
            ]:
                with self.subTest(channels=channels, label=label):
                    blob = _encode_png(
                        width,
                        height,
                        expected,
                        channels=channels,
                        row_filters=filters,
                        split_idat=split_idat,
                    )
                    w, h, ch, decoded = visual_regressions.decode_png_pixels(blob)
                    self.assertEqual((w, h, ch), (width, height, channels))
                    self.assertEqual(decoded, expected)

    def test_compare_png_top_region_ignores_bottom_40_percent_and_filter_differences(self) -> None:
        width, height = 6, 10  # top 60% = rows 0..5, bottom 40% = rows 6..9
        channels = 4
        base_pixels = bytearray(self._sample_pixels(width, height, channels))
        modified_bottom = bytearray(base_pixels)
        # Mutate rows 6..9 (bottom 40% progress bar / animation region)
        for y in range(6, height):
            for x in range(width):
                idx = (y * width + x) * channels
                modified_bottom[idx] = (modified_bottom[idx] + 99) & 0xFF

        # Encode with different PNG row filters so raw PNG bytes & raw scanlines differ
        left_png = _encode_png(
            width,
            height,
            bytes(base_pixels),
            channels=channels,
            row_filters=(0, 1, 2, 3, 4, 0, 1, 2, 3, 4),
        )
        right_png = _encode_png(
            width,
            height,
            bytes(modified_bottom),
            channels=channels,
            row_filters=(4, 3, 2, 1, 0, 4, 3, 2, 1, 0),
        )
        self.assertNotEqual(left_png, right_png)
        diff_pixels, first_diff = visual_regressions.compare_png_top_region(left_png, right_png, 0.6)
        self.assertEqual(diff_pixels, 0)
        self.assertIsNone(first_diff)

    def test_compare_png_top_region_detects_top_60_percent_pixel_regression(self) -> None:
        width, height = 6, 10
        channels = 4
        base_pixels = bytearray(self._sample_pixels(width, height, channels))
        regressed = bytearray(base_pixels)
        # Mutate 2 pixels inside top 60% at (x=2, y=1) and (x=4, y=5)
        for x, y in ((2, 1), (4, 5)):
            idx = (y * width + x) * channels
            regressed[idx + 1] = (regressed[idx + 1] ^ 0xFF) & 0xFF

        left_png = _encode_png(width, height, bytes(base_pixels), channels=channels, row_filters=(1,) * height)
        right_png = _encode_png(width, height, bytes(regressed), channels=channels, row_filters=(4,) * height)
        diff_pixels, first_diff = visual_regressions.compare_png_top_region(left_png, right_png, 0.6)
        self.assertEqual(diff_pixels, 2)
        self.assertEqual(first_diff, (2, 1))


if __name__ == "__main__":
    unittest.main()
