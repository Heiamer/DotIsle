"""tests/qa_windows_uia_e2e.py 及 qa_full_e2e_gate UIA 集成的跨平台（Linux + Windows）单元测试。"""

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

import qa_full_e2e_gate as full_e2e  # noqa: E402
import qa_windows_uia_e2e as uia_e2e  # noqa: E402


class FakeGuiProcess:
    """跨平台模拟 GUI 子进程。"""

    def __init__(self, *, pid: int = 8000, early_exit_code: int | None = None) -> None:
        self.pid = pid
        self._returncode = early_exit_code
        self.terminated = False
        self.killed = False

    def poll(self) -> int | None:
        return self._returncode

    def terminate(self) -> None:
        self.terminated = True
        if self._returncode is None:
            self._returncode = 0

    def kill(self) -> None:
        self.killed = True
        if self._returncode is None:
            self._returncode = -9

    def wait(self, timeout: float | None = None) -> int:
        if self._returncode is None:
            raise subprocess.TimeoutExpired(cmd="fake-gui", timeout=timeout or 0.1)
        return self._returncode


def _make_center_window_payload(
    *,
    hwnd: int = 0x10A20,
    pid: int = 8001,
    title: str = "点屿 · 控制中心",
    class_name: str = "MyGoWindowClass",
    visible: bool = True,
    minimized: bool = False,
    ex_style: int = 0,
    left: int = 120,
    top: int = 80,
    width: int = 1220,
    height: int = 760,
    responsive_before: bool = True,
    responsive_after: bool = True,
    uia_nodes: list[dict[str, Any]] | None = None,
    uia_error: str = "",
    uia_root: dict[str, Any] | None = None,
    omit_uia_root: bool = False,
    interaction_performed: bool = True,
    post_wm_null_responsive: bool | None = None,
) -> dict[str, Any]:
    post_ok = responsive_after if post_wm_null_responsive is None else post_wm_null_responsive
    root_obj = None
    if not omit_uia_root:
        root_obj = (
            uia_root
            if uia_root is not None
            else {
                "name": title,
                "control_type": "ControlType.Window",
                "automation_id": "",
                "class_name": class_name,
                "bounding_rect": {
                    "left": left,
                    "top": top,
                    "right": left + width,
                    "bottom": top + height,
                    "width": width,
                    "height": height,
                    "empty": width == 0 and height == 0,
                },
                "is_enabled": True,
                "is_offscreen": False,
                "depth": 0,
            }
        )
    nodes = uia_nodes if uia_nodes is not None else []
    return {
        "hwnd": hwnd,
        "hwnd_hex": f"0x{hwnd:X}",
        "pid": pid,
        "class_name": class_name,
        "title": title,
        "visible": visible,
        "minimized": minimized,
        "ex_style": ex_style,
        "is_transparent": bool(ex_style & uia_e2e.WS_EX_TRANSPARENT),
        "is_dialog_32770": class_name == "#32770",
        "rect": {
            "left": left,
            "top": top,
            "right": left + width,
            "bottom": top + height,
            "width": width,
            "height": height,
            "empty": width == 0 and height == 0,
        },
        "responsive_before": responsive_before,
        "responsive_after": responsive_after,
        "uia_root": root_obj,
        "uia_nodes": nodes,
        "uia_max_depth": max((int(n.get("depth", 0)) for n in nodes), default=0),
        "uia_error": uia_error,
        "interaction": {
            "performed": interaction_performed,
            "foreground_succeeded": True,
            "focus_attempted": True,
            "cursor_x": left + width // 2,
            "cursor_y": top + height // 2,
            "cursor_moved": True,
            "mouse_move_posted": True,
            "key_nav_posted": True,
            "nchittest_responded": True,
            "post_wm_null_responsive": post_ok,
            "notes": f"foreground=True, cursor=({left + width // 2},{top + height // 2}), tab_nav=True, wm_null_after={post_ok}",
        },
    }


def _make_island_window_payload(
    *,
    hwnd: int = 0x20B40,
    pid: int = 8100,
    class_name: str = "LyricIslandHostWindow",
    title: str = "点屿 · DotIsle",
    visible: bool = True,
    responsive: bool = True,
    uia_error: str = "",
) -> dict[str, Any]:
    return {
        "hwnd": hwnd,
        "hwnd_hex": f"0x{hwnd:X}",
        "pid": pid,
        "class_name": class_name,
        "title": title,
        "visible": visible,
        "minimized": False,
        "ex_style": 0x00080088,
        "is_transparent": False,
        "is_dialog_32770": class_name == "#32770",
        "rect": {
            "left": 760,
            "top": 12,
            "right": 1160,
            "bottom": 52,
            "width": 400,
            "height": 40,
            "empty": False,
        },
        "responsive_before": responsive,
        "responsive_after": responsive,
        "uia_root": {
            "name": title,
            "control_type": "ControlType.Window",
            "automation_id": "DotIsleIslandRoot",
            "class_name": class_name,
            "bounding_rect": {
                "left": 760,
                "top": 12,
                "right": 1160,
                "bottom": 52,
                "width": 400,
                "height": 40,
                "empty": False,
            },
            "is_enabled": True,
            "is_offscreen": False,
            "depth": 0,
        },
        "uia_nodes": [
            {
                "name": "灵动岛胶囊",
                "control_type": "ControlType.Pane",
                "automation_id": "IslandCapsule",
                "class_name": "IslandPill",
                "bounding_rect": {
                    "left": 760,
                    "top": 12,
                    "right": 1160,
                    "bottom": 52,
                    "width": 400,
                    "height": 40,
                    "empty": False,
                },
                "is_enabled": True,
                "is_offscreen": False,
                "depth": 1,
            }
        ],
        "uia_max_depth": 1,
        "uia_error": uia_error,
        "interaction": {"performed": False, "post_wm_null_responsive": responsive},
    }


class QaWindowsUiaE2eTests(unittest.TestCase):
    def test_parse_uia_probe_json_valid_tree_and_chinese_nodes(self) -> None:
        raw = json.dumps(
            {
                "pid": 4321,
                "probe_error": "",
                "windows": [
                    _make_center_window_payload(
                        pid=4321,
                        uia_nodes=[
                            {
                                "name": "外观与几何",
                                "control_type": "ControlType.Button",
                                "automation_id": "nav-appearance",
                                "class_name": "",
                                "bounding_rect": {
                                    "left": 140,
                                    "top": 160,
                                    "right": 320,
                                    "bottom": 200,
                                    "width": 180,
                                    "height": 40,
                                    "empty": False,
                                },
                                "is_enabled": True,
                                "is_offscreen": False,
                                "depth": 1,
                            },
                            {
                                "name": "深色模式开关",
                                "control_type": "ControlType.CheckBox",
                                "automation_id": "toggle-dark",
                                "class_name": "",
                                "bounding_rect": {"empty": True},
                                "is_enabled": True,
                                "is_offscreen": False,
                                "depth": 2,
                            },
                        ],
                    )
                ],
            },
            ensure_ascii=False,
        )
        res = uia_e2e.parse_uia_probe_json(raw, pid=4321)
        self.assertEqual(res.probe_error, "")
        self.assertEqual(res.pid, 4321)
        self.assertEqual(len(res.windows), 1)
        win = res.windows[0]
        self.assertEqual(win.title, "点屿 · 控制中心")
        self.assertEqual(win.uia_max_depth, 2)
        self.assertEqual(len(win.uia_nodes), 2)
        self.assertEqual(win.uia_nodes[0].name, "外观与几何")
        self.assertTrue(win.uia_nodes[1].bounding_rect.empty)

        ok, detail = uia_e2e.evaluate_center_uia_probe("home", res)
        self.assertTrue(ok, detail)
        self.assertIn("树深=2", detail)
        self.assertIn("子节点=2", detail)
        self.assertIn("外观与几何", detail)

    def test_parse_uia_probe_json_handles_malformed_and_empty_outputs(self) -> None:
        empty_res = uia_e2e.parse_uia_probe_json("   ", pid=100, raw_stderr="powershell error")
        self.assertIn("未返回任何 JSON", empty_res.probe_error)
        ok_empty, detail_empty = uia_e2e.evaluate_center_uia_probe("home", empty_res)
        self.assertFalse(ok_empty)
        self.assertIn("UIA 探测异常", detail_empty)

        broken_res = uia_e2e.parse_uia_probe_json("{not valid json", pid=101)
        self.assertIn("JSON 解析失败", broken_res.probe_error)
        ok_broken, _ = uia_e2e.evaluate_island_uia_probe(broken_res)
        self.assertFalse(ok_broken)

        list_res = uia_e2e.parse_uia_probe_json("[1, 2, 3]", pid=102)
        self.assertIn("不是 JSON 对象", list_res.probe_error)

        # 前置诊断行包裹合法 JSON 时应可容错提取
        wrapped = 'WARNING: benign trace\n{"pid": 103, "windows": [], "probe_error": ""}\n'
        wrapped_res = uia_e2e.parse_uia_probe_json(wrapped, pid=103)
        self.assertEqual(wrapped_res.probe_error, "")
        self.assertEqual(wrapped_res.pid, 103)

    def test_center_multi_route_traversal_and_custom_canvas_reporting(self) -> None:
        with tempfile.TemporaryDirectory() as tmp:
            tmp_dir = Path(tmp)
            center_exe = tmp_dir / "LyricIsland.Center.exe"
            center_exe.write_bytes(b"fake-center")
            launched_cmds: list[list[str]] = []
            seen_envs: list[dict[str, str]] = []

            def fake_launcher(cmd: list[str], env: dict[str, str], cwd: Path | None) -> FakeGuiProcess:
                launched_cmds.append(cmd)
                seen_envs.append(env)
                return FakeGuiProcess(pid=8200 + len(launched_cmds))

            def fake_probe(pid: int, **kwargs: Any) -> uia_e2e.ProcessUiaProbeResult:
                self.assertEqual(kwargs.get("mode"), "center")
                self.assertTrue(kwargs.get("interact"))
                # 模拟 MyGo 硬件画布：顶层窗口有效但 0 个深层子控件，必须如实记录且通过
                payload = {
                    "pid": pid,
                    "probe_error": "",
                    "windows": [
                        {
                            "hwnd": 0x9001,
                            "hwnd_hex": "0x9001",
                            "pid": pid,
                            "class_name": "IME",
                            "title": "Default IME",
                            "visible": False,
                            "minimized": False,
                            "ex_style": 0,
                            "rect": {"left": 0, "top": 0, "right": 0, "bottom": 0, "width": 0, "height": 0},
                            "responsive_before": True,
                            "responsive_after": True,
                        },
                        _make_center_window_payload(pid=pid, uia_nodes=[]),
                    ],
                }
                return uia_e2e.parse_uia_probe_json(json.dumps(payload, ensure_ascii=False), pid=pid)

            outcomes = uia_e2e.run_windows_uia_suite(
                island_exe=None,
                center_exe=center_exe,
                work_dir=tmp_dir / "work",
                pipe_prefix="DotIsle.Test",
                center_routes=uia_e2e.DEFAULT_UIA_CENTER_ROUTES,
                launcher=fake_launcher,
                probe_runner=fake_probe,
            )

            self.assertEqual(len(outcomes), 9)
            self.assertTrue(all(o.passed for o in outcomes), outcomes)
            self.assertEqual(
                [o.case_id for o in outcomes],
                [
                    "uia-center-page-overview",
                    "uia-center-page-island",
                    "uia-center-page-focus_todos",
                    "uia-center-page-widgets",
                    "uia-center-page-settings",
                    "uia-center-page-ai_quota",
                    "uia-center-page-mail",
                    "uia-center-page-hydration",
                    "uia-center-page-sedentary",
                ],
            )
            for idx, route in enumerate(uia_e2e.DEFAULT_UIA_CENTER_ROUTES):
                self.assertIn(f"--page={route}", launched_cmds[idx])
                self.assertIn("自定义硬件渲染画布", outcomes[idx].detail)
                self.assertIn("1220x760", outcomes[idx].detail)
                # 校验 APPDATA / LOCALAPPDATA / LYRICISLAND_NATIVE_DATA 均已隔离且预写 consent.json
                env = seen_envs[idx]
                self.assertTrue(Path(env["APPDATA"]).is_dir())
                self.assertTrue(Path(env["LOCALAPPDATA"]).is_dir())
                self.assertTrue((Path(env["LYRICISLAND_NATIVE_DATA"]) / "consent.json").is_file())

    def test_center_zero_size_minimized_offscreen_transparent_and_bad_title_fail(self) -> None:
        cases = [
            ("zero-size", {"width": 0, "height": 0}, "尺寸异常过小或为零"),
            ("too-small", {"width": 320, "height": 200}, "要求>=400x300"),
            ("minimized", {"minimized": True}, "最小化状态"),
            ("offscreen-parked", {"left": -21333, "top": -21333}, "离屏停靠"),
            ("transparent-ghost", {"ex_style": uia_e2e.WS_EX_TRANSPARENT}, "透明幽灵窗"),
            ("unexpected-title", {"title": "Untitled Broken Window"}, "标题不符合预期"),
            ("missing-uia-root", {"omit_uia_root": True}, "无法获取主窗口 UIA"),
            ("uia-com-error", {"uia_error": "COMException 0x80040201"}, "抛出异常"),
        ]
        for label, overrides, expected_msg in cases:
            with self.subTest(case=label):
                payload = {"pid": 9001, "probe_error": "", "windows": [_make_center_window_payload(**overrides)]}
                probe = uia_e2e.parse_uia_probe_json(json.dumps(payload, ensure_ascii=False), pid=9001)
                ok, detail = uia_e2e.evaluate_center_uia_probe("home", probe)
                self.assertFalse(ok, f"{label} should fail but passed: {detail}")
                self.assertIn(expected_msg, detail)

    def test_unexpected_32770_dialog_fails_center_and_island(self) -> None:
        dialog_win = {
            "hwnd": 0xDEAD,
            "hwnd_hex": "0xDEAD",
            "pid": 9100,
            "class_name": "#32770",
            "title": "控制中心硬件渲染初始化失败",
            "visible": True,
            "minimized": False,
            "ex_style": 0,
            "is_dialog_32770": True,
            "rect": {"left": 300, "top": 200, "right": 700, "bottom": 420, "width": 400, "height": 220},
            "responsive_before": True,
            "responsive_after": True,
        }
        center_probe = uia_e2e.parse_uia_probe_json(
            json.dumps(
                {"pid": 9100, "probe_error": "", "windows": [_make_center_window_payload(pid=9100), dialog_win]},
                ensure_ascii=False,
            ),
            pid=9100,
        )
        ok_c, detail_c = uia_e2e.evaluate_center_uia_probe("widgets", center_probe)
        self.assertFalse(ok_c)
        self.assertIn("#32770", detail_c)
        self.assertIn("0xDEAD", detail_c)

        island_probe = uia_e2e.parse_uia_probe_json(
            json.dumps(
                {"pid": 9101, "probe_error": "", "windows": [_make_island_window_payload(pid=9101), dialog_win]},
                ensure_ascii=False,
            ),
            pid=9101,
        )
        ok_i, detail_i = uia_e2e.evaluate_island_uia_probe(island_probe)
        self.assertFalse(ok_i)
        self.assertIn("#32770", detail_i)

    def test_wm_null_hung_window_fails_before_or_after_interaction(self) -> None:
        hung_before = uia_e2e.parse_uia_probe_json(
            json.dumps(
                {
                    "pid": 9200,
                    "probe_error": "",
                    "windows": [_make_center_window_payload(pid=9200, responsive_before=False)],
                },
                ensure_ascii=False,
            ),
            pid=9200,
        )
        ok_b, detail_b = uia_e2e.evaluate_center_uia_probe("system", hung_before)
        self.assertFalse(ok_b)
        self.assertIn("WM_NULL 超时无响应", detail_b)

        hung_after = uia_e2e.parse_uia_probe_json(
            json.dumps(
                {
                    "pid": 9201,
                    "probe_error": "",
                    "windows": [
                        _make_center_window_payload(
                            pid=9201,
                            responsive_before=True,
                            responsive_after=False,
                            post_wm_null_responsive=False,
                        )
                    ],
                },
                ensure_ascii=False,
            ),
            pid=9201,
        )
        ok_a, detail_a = uia_e2e.evaluate_center_uia_probe("notifications", hung_after)
        self.assertFalse(ok_a)
        self.assertIn("交互后主窗口 WM_NULL 超时无响应", detail_a)

        hung_island = uia_e2e.parse_uia_probe_json(
            json.dumps(
                {
                    "pid": 9202,
                    "probe_error": "",
                    "windows": [_make_island_window_payload(pid=9202, responsive=False)],
                },
                ensure_ascii=False,
            ),
            pid=9202,
        )
        ok_i, detail_i = uia_e2e.evaluate_island_uia_probe(hung_island)
        self.assertFalse(ok_i)
        self.assertIn("WM_NULL 超时无响应", detail_i)

    def test_unexpected_process_exit_fails_immediately(self) -> None:
        probe = uia_e2e.parse_uia_probe_json(
            json.dumps({"pid": 9300, "probe_error": "", "windows": [_make_center_window_payload(pid=9300)]}),
            pid=9300,
        )
        ok, detail = uia_e2e.evaluate_center_uia_probe("home", probe, process_exit_code=0xC0000005)
        self.assertFalse(ok)
        self.assertIn("非预期退出", detail)

    def test_island_uia_passes_when_responsive_and_uia_root_present(self) -> None:
        probe = uia_e2e.parse_uia_probe_json(
            json.dumps(
                {"pid": 9400, "probe_error": "", "windows": [_make_island_window_payload(pid=9400)]},
                ensure_ascii=False,
            ),
            pid=9400,
        )
        ok, detail = uia_e2e.evaluate_island_uia_probe(probe)
        self.assertTrue(ok, detail)
        self.assertIn("全部 WM_NULL=活跃", detail)
        self.assertIn("零 #32770 弹窗", detail)
        self.assertIn("UIA根节点=1", detail)

    def test_full_e2e_suite_integrates_windows_uia_and_renders_chinese_report(self) -> None:
        with tempfile.TemporaryDirectory() as tmp:
            tmp_dir = Path(tmp)
            island_exe = tmp_dir / "LyricIsland.exe"
            center_exe = tmp_dir / "LyricIsland.Center.exe"
            island_exe.write_bytes(b"fake-island")
            center_exe.write_bytes(b"fake-center")

            pipe_state: dict[str, Any] = {"SettingsTheme": "System"}

            def fake_launcher(cmd: list[str], env: dict[str, str], cwd: Path | None) -> FakeGuiProcess:
                return FakeGuiProcess(pid=9500)

            def fake_pipe(pipe_path: str, command: str, value: Any, timeout_s: float) -> dict[str, Any]:
                if command == "state":
                    return {"success": True, "settings": dict(pipe_state)}
                if command == "update":
                    pipe_state[value["key"]] = value["value"]
                    return {"success": True}
                return {"success": False}

            def fake_uia_probe(pid: int, **kwargs: Any) -> uia_e2e.ProcessUiaProbeResult:
                if kwargs.get("mode") == "island":
                    payload = {"pid": pid, "probe_error": "", "windows": [_make_island_window_payload(pid=pid)]}
                else:
                    payload = {"pid": pid, "probe_error": "", "windows": [_make_center_window_payload(pid=pid)]}
                return uia_e2e.parse_uia_probe_json(json.dumps(payload, ensure_ascii=False), pid=pid)

            config = full_e2e.GateConfig(
                island_exe=island_exe,
                center_exe=center_exe,
                require_center=True,
                expect_center_gui=True,
                center_routes=("general",),
                uia_center_routes=("home", "widgets"),
                startup_hold_s=0.01,
                shutdown_timeout_s=1.0,
                work_dir=tmp_dir / "work",
            )
            report = full_e2e.run_full_e2e_suite(
                config,
                launcher=fake_launcher,
                pipe_requester=fake_pipe,
                sleep_fn=lambda _s: None,
                uia_probe=fake_uia_probe,
            )
            self.assertTrue(report.passed, report.results)
            case_ids = {r.case_id for r in report.results}
            self.assertIn("uia-center-page-home", case_ids)
            self.assertIn("uia-center-page-widgets", case_ids)
            self.assertIn("uia-island-window-and-tree", case_ids)

            md = full_e2e.render_markdown_summary(report)
            self.assertIn("Windows UIA 真实 GUI 交互", md)
            self.assertIn("`uia-center-page-home`", md)
            self.assertIn("`uia-island-window-and-tree`", md)
            self.assertIn("PASSED", md)

            # 模拟 UIA 捕获 #32770 弹窗 -> 整个 SuiteReport 必须判 FAIL
            def failing_uia_probe(pid: int, **kwargs: Any) -> uia_e2e.ProcessUiaProbeResult:
                return uia_e2e.parse_uia_probe_json(
                    json.dumps(
                        {
                            "pid": pid,
                            "probe_error": "",
                            "windows": [
                                {
                                    "hwnd": 0xBEEF,
                                    "hwnd_hex": "0xBEEF",
                                    "pid": pid,
                                    "class_name": "#32770",
                                    "title": "Fatal Error",
                                    "visible": True,
                                    "is_dialog_32770": True,
                                    "rect": {
                                        "left": 0,
                                        "top": 0,
                                        "right": 300,
                                        "bottom": 150,
                                        "width": 300,
                                        "height": 150,
                                    },
                                    "responsive_before": True,
                                }
                            ],
                        }
                    ),
                    pid=pid,
                )

            fail_report = full_e2e.run_full_e2e_suite(
                config,
                launcher=fake_launcher,
                pipe_requester=fake_pipe,
                sleep_fn=lambda _s: None,
                uia_probe=failing_uia_probe,
            )
            self.assertFalse(fail_report.passed)
            self.assertGreaterEqual(fail_report.failed_count, 3)

    def test_uia_geometry_invariants_detect_zero_size_oob_and_overlap(self) -> None:
        def _build_probe(nodes: list[dict[str, Any]]) -> uia_e2e.ProcessUiaProbeResult:
            return uia_e2e.parse_uia_probe_json(
                json.dumps(
                    {
                        "pid": 8001,
                        "probe_error": "",
                        "windows": [_make_center_window_payload(pid=8001, uia_nodes=nodes)],
                    },
                    ensure_ascii=False,
                ),
                pid=8001,
            )

        # 1) 合法布局（含 2px 边框容差与非交互容器重叠）-> PASS
        valid_nodes = [
            {
                "name": "外层分组容器",
                "control_type": "ControlType.Group",
                "automation_id": "group-root",
                "bounding_rect": {"left": 100, "top": 80, "right": 1060, "bottom": 760, "width": 960, "height": 680},
                "is_enabled": True,
                "is_offscreen": False,
                "depth": 1,
                "parent_index": -1,
            },
            {
                "name": "按钮A",
                "control_type": "ControlType.Button",
                "automation_id": "btn-a",
                # left=119 在窗口 left=120 左侧 1px，处于 2px 边框容差内
                "bounding_rect": {"left": 119, "top": 120, "right": 260, "bottom": 160, "width": 141, "height": 40},
                "is_enabled": True,
                "is_offscreen": False,
                "depth": 2,
                "parent_index": 0,
            },
            {
                "name": "按钮B",
                "control_type": "ControlType.Button",
                "automation_id": "btn-b",
                "bounding_rect": {"left": 270, "top": 120, "right": 430, "bottom": 160, "width": 160, "height": 40},
                "is_enabled": True,
                "is_offscreen": False,
                "depth": 2,
                "parent_index": 0,
            },
        ]
        ok_valid, detail_valid = uia_e2e.evaluate_center_uia_probe("home", _build_probe(valid_nodes))
        self.assertTrue(ok_valid, detail_valid)
        self.assertIn("几何不变量通过", detail_valid)

        # 2) 零尺寸崩塌控件（width=0, empty=False）-> FAIL
        zero_size_nodes = [
            {
                "name": "崩塌按钮",
                "control_type": "ControlType.Button",
                "automation_id": "btn-zero",
                "bounding_rect": {
                    "left": 150,
                    "top": 150,
                    "right": 150,
                    "bottom": 190,
                    "width": 0,
                    "height": 40,
                    "empty": False,
                },
                "is_enabled": True,
                "is_offscreen": False,
                "depth": 1,
                "parent_index": -1,
            }
        ]
        ok_zero, detail_zero = uia_e2e.evaluate_center_uia_probe("home", _build_probe(zero_size_nodes))
        self.assertFalse(ok_zero)
        self.assertIn("宽高非正", detail_zero)

        # 3) 越出顶层窗口边界（超出 2px 容差）-> FAIL
        oob_nodes = [
            {
                "name": "越界滑块",
                "control_type": "ControlType.Slider",
                "automation_id": "slider-oob",
                "bounding_rect": {
                    "left": 1200,
                    "top": 150,
                    "right": 1420,
                    "bottom": 180,
                    "width": 220,
                    "height": 30,
                },
                "is_enabled": True,
                "is_offscreen": False,
                "depth": 1,
                "parent_index": -1,
            }
        ]
        ok_oob, detail_oob = uia_e2e.evaluate_center_uia_probe("home", _build_probe(oob_nodes))
        self.assertFalse(ok_oob)
        self.assertIn("越出顶层窗口边界", detail_oob)

        # 4) 同级可交互控件交集面积 > 0（按钮重叠）-> FAIL
        overlap_nodes = [
            {
                "name": "确定",
                "control_type": "ControlType.Button",
                "automation_id": "btn-ok",
                "bounding_rect": {"left": 200, "top": 200, "right": 340, "bottom": 240, "width": 140, "height": 40},
                "is_enabled": True,
                "is_offscreen": False,
                "depth": 1,
                "parent_index": -1,
            },
            {
                "name": "取消",
                "control_type": "ControlType.Button",
                "automation_id": "btn-cancel",
                "bounding_rect": {"left": 300, "top": 210, "right": 440, "bottom": 250, "width": 140, "height": 40},
                "is_enabled": True,
                "is_offscreen": False,
                "depth": 1,
                "parent_index": -1,
            },
        ]
        ok_ov, detail_ov = uia_e2e.evaluate_center_uia_probe("home", _build_probe(overlap_nodes))
        self.assertFalse(ok_ov)
        self.assertIn("同级重叠", detail_ov)

    def test_uia_geometry_invariants_vertical_scroll_fold_clipping_and_strict_oob(self) -> None:
        def _build_widgets_probe(nodes: list[dict[str, Any]]) -> uia_e2e.ProcessUiaProbeResult:
            return uia_e2e.parse_uia_probe_json(
                json.dumps(
                    {
                        "pid": 8010,
                        "probe_error": "",
                        "windows": [
                            _make_center_window_payload(
                                pid=8010,
                                left=-98,
                                top=-20,
                                width=1044,
                                height=760,
                                uia_nodes=nodes,
                            )
                        ],
                    },
                    ensure_ascii=False,
                ),
                pid=8010,
            )

        # 1) 垂直滚动折叠处底部/顶部部分裁剪节点（水平完全在窗口内且垂直有效重叠）-> PASS
        # 复现实机 widgets 页面窗口 1044x760@(-98,-20)（bottom=740）中 742x184@(153,601) 卡片按钮
        scroll_fold_nodes = [
            {
                "name": "顶部滚动裁剪卡片",
                "control_type": "ControlType.Button",
                "automation_id": "card-top-fold",
                "bounding_rect": {
                    "left": 153,
                    "top": -60,
                    "right": 895,
                    "bottom": 80,
                    "width": 742,
                    "height": 140,
                },
                "is_enabled": True,
                "is_offscreen": False,
                "depth": 2,
                "parent_index": 0,
            },
            {
                "name": "",
                "control_type": "ControlType.Button",
                "automation_id": "",
                "bounding_rect": {
                    "left": 153,
                    "top": 601,
                    "right": 895,
                    "bottom": 785,
                    "width": 742,
                    "height": 184,
                },
                "is_enabled": True,
                "is_offscreen": False,
                "depth": 2,
                "parent_index": 0,
            },
        ]
        ok_fold, detail_fold = uia_e2e.evaluate_center_uia_probe("widgets", _build_widgets_probe(scroll_fold_nodes))
        self.assertTrue(ok_fold, detail_fold)
        self.assertIn("几何不变量通过", detail_fold)
        self.assertIn("垂直滚动折叠裁剪", detail_fold)

        # 2) 水平越界节点（即便垂直在滚动折叠处）仍必须 FAIL
        horiz_oob_nodes = [
            {
                "name": "水平越界卡片",
                "control_type": "ControlType.Button",
                "automation_id": "card-horiz-oob",
                "bounding_rect": {
                    "left": 300,
                    "top": 601,
                    "right": 960,  # right=960 > bounds.right(946) + 2
                    "bottom": 785,
                    "width": 660,
                    "height": 184,
                },
                "is_enabled": True,
                "is_offscreen": False,
                "depth": 2,
                "parent_index": 0,
            }
        ]
        ok_hoob, detail_hoob = uia_e2e.evaluate_center_uia_probe("widgets", _build_widgets_probe(horiz_oob_nodes))
        self.assertFalse(ok_hoob)
        self.assertIn("水平越出顶层窗口边界", detail_hoob)

        # 3) is_offscreen=False 但垂直完全在窗口下方外（top >= bounds.bottom - tol）仍必须 FAIL
        below_window_nodes = [
            {
                "name": "窗外下方按钮",
                "control_type": "ControlType.Button",
                "automation_id": "btn-below",
                "bounding_rect": {
                    "left": 153,
                    "top": 740,
                    "right": 895,
                    "bottom": 900,
                    "width": 742,
                    "height": 160,
                },
                "is_enabled": True,
                "is_offscreen": False,
                "depth": 2,
                "parent_index": 0,
            }
        ]
        ok_below, detail_below = uia_e2e.evaluate_center_uia_probe("widgets", _build_widgets_probe(below_window_nodes))
        self.assertFalse(ok_below)
        self.assertIn("垂直完全越出顶层窗口边界", detail_below)

        # 4) is_offscreen=False 但垂直完全在窗口上方外（bottom <= bounds.top + tol）仍必须 FAIL
        above_window_nodes = [
            {
                "name": "窗外上方按钮",
                "control_type": "ControlType.Button",
                "automation_id": "btn-above",
                "bounding_rect": {
                    "left": 153,
                    "top": -180,
                    "right": 895,
                    "bottom": -20,
                    "width": 742,
                    "height": 160,
                },
                "is_enabled": True,
                "is_offscreen": False,
                "depth": 2,
                "parent_index": 0,
            }
        ]
        ok_above, detail_above = uia_e2e.evaluate_center_uia_probe("widgets", _build_widgets_probe(above_window_nodes))
        self.assertFalse(ok_above)
        self.assertIn("垂直完全越出顶层窗口边界", detail_above)

        # 5) 垂直滚动折叠处部分裁剪节点若与同级节点重叠仍必须 FAIL
        fold_overlap_nodes = [
            {
                "name": "折叠卡片A",
                "control_type": "ControlType.Button",
                "automation_id": "card-a",
                "bounding_rect": {
                    "left": 153,
                    "top": 601,
                    "right": 895,
                    "bottom": 785,
                    "width": 742,
                    "height": 184,
                },
                "is_enabled": True,
                "is_offscreen": False,
                "depth": 2,
                "parent_index": 0,
            },
            {
                "name": "折叠卡片B",
                "control_type": "ControlType.Button",
                "automation_id": "card-b",
                "bounding_rect": {
                    "left": 200,
                    "top": 650,
                    "right": 800,
                    "bottom": 820,
                    "width": 600,
                    "height": 170,
                },
                "is_enabled": True,
                "is_offscreen": False,
                "depth": 2,
                "parent_index": 0,
            },
        ]
        ok_fov, detail_fov = uia_e2e.evaluate_center_uia_probe("widgets", _build_widgets_probe(fold_overlap_nodes))
        self.assertFalse(ok_fov)
        self.assertIn("同级重叠", detail_fov)

    def test_png_screenshot_analysis_and_anomaly_detection(self) -> None:
        import struct
        import zlib

        def _encode_rgba_png(width: int, height: int, pixel_fn: Any) -> bytes:
            raw = bytearray()
            for y in range(height):
                raw.append(0)  # filter type 0 (None)
                for x in range(width):
                    r, g, b, a = pixel_fn(x, y)
                    raw.extend((r, g, b, a))

            def _chunk(tag: bytes, payload: bytes) -> bytes:
                crc = zlib.crc32(tag + payload) & 0xFFFFFFFF
                return struct.pack(">I", len(payload)) + tag + payload + struct.pack(">I", crc)

            ihdr = struct.pack(">IIBBBBB", width, height, 8, 6, 0, 0, 0)
            return (
                b"\x89PNG\r\n\x1a\n"
                + _chunk(b"IHDR", ihdr)
                + _chunk(b"IDAT", zlib.compress(bytes(raw)))
                + _chunk(b"IEND", b"")
            )

        # 1) 正常多彩控制中心 UI PNG -> PASS
        normal_png = _encode_rgba_png(
            32,
            24,
            lambda x, y: (30 + (x * 6) % 180, 40 + (y * 8) % 170, 90 + ((x + y) * 5) % 150, 255),
        )
        normal_metrics = uia_e2e.analyze_png_bytes(normal_png, path="center-home.png")
        ok_norm, detail_norm = uia_e2e.evaluate_screenshot_metrics(normal_metrics, mode="center")
        self.assertTrue(ok_norm, detail_norm)
        self.assertEqual(len(normal_metrics.perceptual_hash), 16)
        self.assertIn("dHash=", detail_norm)

        # 2) 全黑屏 PNG -> FAIL
        black_png = _encode_rgba_png(24, 24, lambda _x, _y: (0, 0, 0, 255))
        black_metrics = uia_e2e.analyze_png_bytes(black_png, path="black.png")
        ok_black, detail_black = uia_e2e.evaluate_screenshot_metrics(black_metrics, mode="center")
        self.assertFalse(ok_black)
        self.assertIn("黑屏", detail_black)

        # 3) 全白屏 PNG -> FAIL
        white_png = _encode_rgba_png(24, 24, lambda _x, _y: (255, 255, 255, 255))
        white_metrics = uia_e2e.analyze_png_bytes(white_png, path="white.png")
        ok_white, detail_white = uia_e2e.evaluate_screenshot_metrics(white_metrics, mode="center")
        self.assertFalse(ok_white)
        self.assertIn("全白屏", detail_white)

        # 4) 全透明 PNG -> FAIL
        trans_png = _encode_rgba_png(24, 24, lambda _x, _y: (120, 120, 120, 0))
        trans_metrics = uia_e2e.analyze_png_bytes(trans_png, path="transparent.png")
        ok_trans, detail_trans = uia_e2e.evaluate_screenshot_metrics(trans_metrics, mode="center")
        self.assertFalse(ok_trans)
        self.assertIn("全透明", detail_trans)

        # 5) 单色纯灰死屏 PNG -> FAIL
        solid_png = _encode_rgba_png(24, 24, lambda _x, _y: (128, 128, 128, 255))
        solid_metrics = uia_e2e.analyze_png_bytes(solid_png, path="solid.png")
        ok_solid, detail_solid = uia_e2e.evaluate_screenshot_metrics(solid_metrics, mode="center")
        self.assertFalse(ok_solid)
        self.assertIn("单色", detail_solid)

        # 6) 灵动岛深色药丸（带高亮文字与边框）-> island 角色 PASS
        island_png = _encode_rgba_png(
            32,
            16,
            lambda x, y: (240, 245, 255, 255) if (10 <= x <= 22 and 6 <= y <= 10) else (18, 22, 28, 255),
        )
        island_metrics = uia_e2e.analyze_png_bytes(island_png, path="island.png")
        ok_island, detail_island = uia_e2e.evaluate_screenshot_metrics(island_metrics, mode="island")
        self.assertTrue(ok_island, detail_island)

    def test_parse_and_evaluate_uia_toggle_selection_and_invoke_patterns(self) -> None:
        cases = [
            (
                "toggle",
                {
                    "attempted": True,
                    "succeeded": True,
                    "probe_kind": "uia_toggle",
                    "pattern": "TogglePattern",
                    "control_name": "深色模式开关",
                    "control_type": "ControlType.CheckBox",
                    "automation_id": "toggle-dark-mode",
                    "state_before": "Off",
                    "state_after": "On",
                    "fallback_used": False,
                    "error": "",
                },
                "TogglePattern",
                "Off->On",
            ),
            (
                "selection",
                {
                    "attempted": True,
                    "succeeded": True,
                    "probe_kind": "uia_selection_item",
                    "pattern": "SelectionItemPattern",
                    "control_name": "深色主题",
                    "control_type": "ControlType.RadioButton",
                    "automation_id": "theme-dark",
                    "state_before": "IsSelected=False",
                    "state_after": "IsSelected=True",
                    "fallback_used": False,
                    "error": "",
                },
                "SelectionItemPattern",
                "IsSelected=False->IsSelected=True",
            ),
            (
                "invoke",
                {
                    "attempted": True,
                    "succeeded": True,
                    "probe_kind": "uia_invoke",
                    "pattern": "InvokePattern",
                    "control_name": "应用外观",
                    "control_type": "ControlType.Button",
                    "automation_id": "apply-appearance",
                    "state_before": "ready",
                    "state_after": "invoked",
                    "fallback_used": False,
                    "error": "",
                },
                "InvokePattern",
                "ready->invoked",
            ),
        ]
        for label, action_payload, expected_pattern, expected_state in cases:
            with self.subTest(pattern=label):
                win_payload = _make_center_window_payload(
                    pid=9600,
                    uia_nodes=[
                        {
                            "name": action_payload["control_name"],
                            "control_type": action_payload["control_type"],
                            "automation_id": action_payload["automation_id"],
                            "class_name": "",
                            "bounding_rect": {
                                "left": 200,
                                "top": 200,
                                "right": 320,
                                "bottom": 240,
                                "width": 120,
                                "height": 40,
                                "empty": False,
                            },
                            "is_enabled": True,
                            "is_offscreen": False,
                            "depth": 1,
                            "supported_patterns": expected_pattern,
                        }
                    ],
                )
                win_payload["interaction"]["control_action"] = action_payload
                probe = uia_e2e.parse_uia_probe_json(
                    json.dumps({"pid": 9600, "probe_error": "", "windows": [win_payload]}, ensure_ascii=False),
                    pid=9600,
                )
                self.assertEqual(probe.windows[0].uia_nodes[0].supported_patterns, [expected_pattern])
                ok, detail = uia_e2e.evaluate_center_uia_probe("appearance", probe)
                self.assertTrue(ok, detail)
                self.assertIn(expected_pattern, detail)
                self.assertIn(expected_state, detail)
                self.assertIn("UIA[", detail)

    def test_win32_click_and_space_fallback_reported_truthfully(self) -> None:
        win_payload = _make_center_window_payload(pid=9610, uia_nodes=[])
        win_payload["interaction"]["click_posted"] = True
        win_payload["interaction"]["space_key_posted"] = True
        win_payload["interaction"]["control_action"] = {
            "attempted": True,
            "succeeded": True,
            "probe_kind": "win32_click_key_fallback",
            "pattern": "WM_LBUTTONDOWN/WM_LBUTTONUP+VK_SPACE",
            "control_name": "点屿 · 控制中心",
            "control_type": "Win32WindowSafeArea",
            "automation_id": "",
            "state_before": "no_uia_pattern_exposed",
            "state_after": "win32_click=True,space_key=True",
            "fallback_used": True,
            "error": "",
        }
        probe = uia_e2e.parse_uia_probe_json(
            json.dumps({"pid": 9610, "probe_error": "", "windows": [win_payload]}, ensure_ascii=False),
            pid=9610,
        )
        interaction = probe.windows[0].interaction
        self.assertTrue(interaction.click_posted)
        self.assertTrue(interaction.space_key_posted)
        self.assertTrue(interaction.control_action.fallback_used)

        ok, detail = uia_e2e.evaluate_center_uia_probe("appearance", probe)
        self.assertTrue(ok, detail)
        self.assertIn("回退[win32_click_key_fallback:WM_LBUTTONDOWN/WM_LBUTTONUP+VK_SPACE]", detail)
        self.assertNotIn("控件交互=UIA[", detail)

    def test_control_action_failure_and_fabricated_uia_claim_rejected(self) -> None:
        bad_actions = [
            (
                "failed-action",
                {
                    "attempted": True,
                    "succeeded": False,
                    "probe_kind": "win32_click_key_fallback",
                    "pattern": "WM_LBUTTONDOWN/WM_LBUTTONUP+VK_SPACE",
                    "fallback_used": True,
                    "error": "PostMessageW returned false",
                },
                "触发失败",
            ),
            (
                "contradictory-uia-fallback",
                {
                    "attempted": True,
                    "succeeded": True,
                    "probe_kind": "uia_toggle",
                    "pattern": "TogglePattern",
                    "control_type": "ControlType.CheckBox",
                    "fallback_used": True,
                },
                "自相矛盾",
            ),
            (
                "contradictory-fallback-flag",
                {
                    "attempted": True,
                    "succeeded": True,
                    "probe_kind": "win32_click_key_fallback",
                    "pattern": "WM_LBUTTONDOWN/WM_LBUTTONUP+VK_SPACE",
                    "fallback_used": False,
                },
                "自相矛盾",
            ),
            (
                "missing-uia-pattern",
                {
                    "attempted": True,
                    "succeeded": True,
                    "probe_kind": "uia_invoke",
                    "pattern": "",
                    "control_type": "ControlType.Button",
                    "fallback_used": False,
                },
                "缺少 pattern",
            ),
        ]
        for label, action_payload, expected_err in bad_actions:
            with self.subTest(case=label):
                win_payload = _make_center_window_payload(pid=9620)
                win_payload["interaction"]["control_action"] = action_payload
                probe = uia_e2e.parse_uia_probe_json(
                    json.dumps({"pid": 9620, "probe_error": "", "windows": [win_payload]}, ensure_ascii=False),
                    pid=9620,
                )
                ok, detail = uia_e2e.evaluate_center_uia_probe("appearance", probe)
                self.assertFalse(ok, f"{label} should fail: {detail}")
                self.assertIn(expected_err, detail)

    def test_evaluate_center_uia_probe_discovery_only_mode_and_ps_script_markers(self) -> None:
        win_payload = _make_center_window_payload(pid=9630, interaction_performed=False)
        probe = uia_e2e.parse_uia_probe_json(
            json.dumps({"pid": 9630, "probe_error": "", "windows": [win_payload]}, ensure_ascii=False),
            pid=9630,
        )
        ok_strict, _ = uia_e2e.evaluate_center_uia_probe("appearance", probe, require_interaction=True)
        self.assertFalse(ok_strict)

        ok_discover, detail_discover = uia_e2e.evaluate_center_uia_probe("appearance", probe, require_interaction=False)
        self.assertTrue(ok_discover, detail_discover)
        self.assertIn("仅窗口发现校验", detail_discover)

        for marker in (
            "TogglePattern",
            "SelectionItemPattern",
            "InvokePattern",
            "WM_LBUTTONDOWN",
            "WM_LBUTTONUP",
            "VK_SPACE",
            "win32_click_key_fallback",
        ):
            self.assertIn(marker, uia_e2e._POWERSHELL_UIA_PROBE_SCRIPT)

    def test_powershell_probe_script_is_ps51_compatible(self) -> None:
        script = uia_e2e._POWERSHELL_UIA_PROBE_SCRIPT
        # Windows PowerShell 5.1 中 Split-Path 的 -LiteralPath 与 -Parent 属于互斥参数集
        self.assertNotIn("Split-Path -LiteralPath", script)
        self.assertIn("[System.IO.Path]::GetDirectoryName($OutPath)", script)
        # Windows PowerShell 5.1 中 [uint64] 位移在最高位置 1 时会因有符号 int64 溢出报错
        self.assertNotIn("[uint64]$hashBits", script)
        self.assertIn('[int]$rowByte = 0', script)


if __name__ == "__main__":
    unittest.main()
