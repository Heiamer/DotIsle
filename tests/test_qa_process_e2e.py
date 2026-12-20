import json
import subprocess
import tempfile
import unittest
from pathlib import Path
from typing import Any

import qa_process_e2e as qa

REPO_ROOT = Path(__file__).resolve().parents[1]


def _make_build_dir(
    root: Path,
    *,
    include_center: bool = True,
    include_demo_cover: bool = True,
    include_locales: bool = True,
    include_legacy_cc: bool = False,
    legacy_files: tuple[str, ...] = (),
    omit_files: set[str] | None = None,
) -> Path:
    omit = omit_files or set()
    build_dir = root / "Release"
    build_dir.mkdir(parents=True, exist_ok=True)
    binaries = qa.OFFICIAL_RELEASE_BINARIES if include_center else qa.REQUIRED_CORE_FILES
    for name in binaries:
        if name not in omit:
            (build_dir / name).write_bytes(b"MZ" + b"\x00" * 64)
    if "Assets/Fonts" not in omit:
        fonts = build_dir / "Assets" / "Fonts"
        fonts.mkdir(parents=True, exist_ok=True)
        (fonts / "NotoSansSC.ttf").write_bytes(b"\x00\x01\x00\x00fontdata")
    if include_demo_cover:
        (build_dir / "Assets").mkdir(parents=True, exist_ok=True)
        (build_dir / "Assets" / "DemoCover.png").write_bytes(b"\x89PNG\r\n\x1a\n")
    if include_locales:
        locales = build_dir / "Locales"
        locales.mkdir(parents=True, exist_ok=True)
        (locales / "zh-CN.json").write_text('{"app.name": "点屿"}\n', encoding="utf-8")
    if include_legacy_cc:
        deprecated_native = ".".join(("DotIsle", "Center", "Native", "exe"))
        (build_dir / deprecated_native).write_bytes(b"MZlegacy")
        (build_dir / "DotIsle.ControlCenter.exe").write_bytes(b"MZlegacy")
        (build_dir / "yoga.dll").write_bytes(b"MZlegacy")
    for fname in legacy_files:
        (build_dir / fname).write_bytes(b"MZlegacy")
    return build_dir


class _FakeManagedProcess:
    """模拟 ManagedProcess，验证生命周期与 finally 清理保障。"""

    def __init__(
        self,
        *,
        stage: str,
        pipe_name: str,
        data_dir: Path,
        pid: int = 4242,
        exit_code: int = 0,
        stdout_text: str = "fake stdout line",
        stderr_text: str = "fake stderr diagnostic",
    ) -> None:
        self.stage = stage
        self.pipe_name = pipe_name
        self.data_dir = data_dir
        self.pid = pid
        self._exit_code = exit_code
        self._exited = False
        self.cleaned_up = False
        self._stdout_text = stdout_text
        self._stderr_text = stderr_text

    def mark_exited(self, code: int | None = None) -> None:
        self._exited = True
        if code is not None:
            self._exit_code = code

    def poll(self) -> int | None:
        return self._exit_code if self._exited else None

    def wait(self, timeout: float) -> int:
        if not self._exited:
            raise subprocess.TimeoutExpired(cmd="LyricIsland.exe", timeout=timeout)
        return self._exit_code

    def terminate_and_cleanup(self, grace_timeout: float = 3.0) -> None:
        self.cleaned_up = True
        self._exited = True

    def diagnostics(self) -> qa.ProcessDiagnostics:
        return qa.ProcessDiagnostics(
            stage=self.stage,
            pid=self.pid,
            pipe_name=self.pipe_name,
            data_dir=str(self.data_dir),
            returncode=self.poll(),
            stdout_tail=self._stdout_text,
            stderr_tail=self._stderr_text,
        )


class _FakeIslandBackend:
    """有状态的假 LyricIsland IPC 后端，用于跨平台完整验证 6 阶段逻辑。"""

    VALID_SOUND_CATEGORIES: frozenset[str] = frozenset({"Notification", "Todo", "Device"})
    VALID_BUILTIN_SOUNDS: frozenset[str] = frozenset(
        {
            "Soft",
            "Glass",
            "Bell",
            "Connect",
            "Bubble",
            "Bloom",
            "Ripple",
            "Breeze",
            "Wood",
            "Rise",
            "Drop",
            "Finish",
        }
    )

    def __init__(
        self,
        *,
        fresh_keep_visible: bool = False,
        corrupt_overwrite_bug: bool = False,
    ) -> None:
        self.fresh_keep_visible = fresh_keep_visible
        self.corrupt_overwrite_bug = corrupt_overwrite_bug
        self.processes: list[_FakeManagedProcess] = []
        self._instances: dict[str, dict[str, Any]] = {}

    def launcher(
        self,
        exe_path: Path,
        *,
        stage: str,
        data_dir: Path,
        pipe_name: str,
        log_dir: Path,
        **kwargs: Any,
    ) -> _FakeManagedProcess:
        data_dir.mkdir(parents=True, exist_ok=True)
        proc = _FakeManagedProcess(
            stage=stage,
            pipe_name=pipe_name,
            data_dir=data_dir,
            pid=5000 + len(self.processes),
        )
        self.processes.append(proc)

        settings_path = data_dir / "settings.json"
        settings: dict[str, Any] = {
            "IslandKeepVisibleEnabled": self.fresh_keep_visible,
            "SettingsTheme": "System",
            "Language": "auto",
            "QuickReminderHotkey": "Ctrl+Shift+Space",
            "CompactWidth": 300,
            "FontSize": 15.0,
            "NotificationSound": "Soft",
            "NotificationSoundSource": "Builtin",
        }
        invalid_settings = False
        if settings_path.is_file():
            try:
                loaded = json.loads(settings_path.read_text(encoding="utf-8"))
                if isinstance(loaded, dict):
                    settings.update(loaded)
            except Exception:
                invalid_settings = True

        self._instances[pipe_name] = {
            "proc": proc,
            "data_dir": data_dir,
            "settings_path": settings_path,
            "settings": settings,
            "invalid_settings": invalid_settings,
            "todos": [],
            "timers": [],
            "appRules": [],
            "desktopWidgets": [],
            "seq": 0,
        }
        return proc

    def pipe_factory(self, pipe_name: str) -> Any:
        inst = self._instances[pipe_name]
        backend = self

        class _Client:
            def request(self, command: str, value: Any = None, **kwargs: Any) -> dict[str, Any]:
                if command == "exit":
                    if not inst["invalid_settings"] or backend.corrupt_overwrite_bug:
                        inst["settings_path"].write_text(
                            json.dumps(inst["settings"], ensure_ascii=False, indent=2),
                            encoding="utf-8",
                        )
                    inst["proc"].mark_exited(0)
                    return {"success": True}

                if command == "state":
                    return {
                        "success": True,
                        "settings": dict(inst["settings"]),
                        "persistent": {"enabled": bool(inst["settings"].get("IslandKeepVisibleEnabled"))},
                        "islandGeometry": {"mini": False, "satellite": False, "horizontalGestures": False},
                        "activeComponent": "",
                        "active": False,
                        "visible": False,
                        "lastError": "settings.json 读取失败，原文件已保留" if inst["invalid_settings"] else None,
                        "todos": list(inst["todos"]),
                        "timers": list(inst["timers"]),
                        "appRules": list(inst["appRules"]),
                        "desktopWidgets": list(inst["desktopWidgets"]),
                    }

                if command == "update" and isinstance(value, dict):
                    key = value["key"]
                    val = value["value"]
                    if key in {"NotificationSound", "TodoSound", "DeviceSound"}:
                        if val not in backend.VALID_BUILTIN_SOUNDS:
                            return {"success": False, "message": "内置音效无效"}
                    inst["settings"][key] = val
                    if not inst["invalid_settings"] or backend.corrupt_overwrite_bug:
                        inst["settings_path"].write_text(
                            json.dumps(inst["settings"], ensure_ascii=False, indent=2),
                            encoding="utf-8",
                        )
                    return {"success": True}

                if command == "soundSelect" and isinstance(value, dict):
                    category = value.get("category")
                    source = value.get("source", "Builtin")
                    if category not in backend.VALID_SOUND_CATEGORIES:
                        return {"success": False, "message": "音效类别无效"}
                    if source == "Builtin":
                        kind = value.get("kind")
                        if kind not in backend.VALID_BUILTIN_SOUNDS:
                            return {"success": False, "message": "内置音效无效"}
                        inst["settings"][f"{category}Sound"] = kind
                    elif source != "Custom":
                        return {"success": False, "message": "音效来源无效"}
                    inst["settings"][f"{category}SoundSource"] = source
                    if not inst["invalid_settings"] or backend.corrupt_overwrite_bug:
                        inst["settings_path"].write_text(
                            json.dumps(inst["settings"], ensure_ascii=False, indent=2),
                            encoding="utf-8",
                        )
                    return {"success": True}

                if command == "todoSave" and isinstance(value, dict):
                    inst["seq"] += 1
                    tid = f"todo-{inst['seq']}"
                    item = dict(value, id=tid, completed=False)
                    inst["todos"].append(item)
                    return {"success": True, "id": tid}

                if command == "todoComplete" and isinstance(value, dict):
                    for t in inst["todos"]:
                        if t["id"] == value.get("id"):
                            t["completed"] = True
                    return {"success": True}

                if command == "todoDelete" and isinstance(value, dict):
                    inst["todos"] = [t for t in inst["todos"] if t["id"] != value.get("id")]
                    return {"success": True}

                if command == "timerCreate":
                    inst["seq"] += 1
                    tid = f"timer-{inst['seq']}"
                    inst["timers"].append({"id": tid, "revision": 1})
                    return {"success": True, "id": tid}

                if command == "timerAction" and isinstance(value, dict):
                    if value.get("action") == "delete":
                        inst["timers"] = [t for t in inst["timers"] if t["id"] != value.get("id")]
                    return {"success": True}

                if command == "quickReminderPreview":
                    return {"success": True, "previewToken": "tok-123"}

                if command == "quickReminderCommit":
                    return {"success": True}

                if command == "appRuleSave" and isinstance(value, dict):
                    inst["seq"] += 1
                    rid = f"rule-{inst['seq']}"
                    inst["appRules"].append(dict(value, id=rid, revision=1))
                    return {"success": True, "id": rid}

                if command == "appRuleAction" and isinstance(value, dict):
                    if value.get("action") == "disable":
                        for r in inst["appRules"]:
                            if r["id"] == value.get("id"):
                                r["enabled"] = False
                                r["revision"] += 1
                    elif value.get("action") == "delete":
                        inst["appRules"] = [r for r in inst["appRules"] if r["id"] != value.get("id")]
                    return {"success": True}

                if command == "widgetAdd" and isinstance(value, dict):
                    inst["seq"] += 1
                    wid = f"wd-{inst['seq']}"
                    inst["desktopWidgets"].append({"id": wid, "kind": value["kind"], "size": value["size"]})
                    return {"success": True, "id": wid}

                if command == "widgetUpdate" and isinstance(value, dict):
                    for w in inst["desktopWidgets"]:
                        if w["id"] == value.get("id"):
                            w["size"] = value.get("size", w["size"])
                    return {"success": True}

                if command == "widgetRemove" and isinstance(value, dict):
                    inst["desktopWidgets"] = [w for w in inst["desktopWidgets"] if w["id"] != value.get("id")]
                    return {"success": True}

                return {"success": True}

        return _Client()


class ArgParsingTests(unittest.TestCase):
    def test_parse_args_defaults_and_custom_values(self):
        args = qa.parse_args(
            [
                "--exe",
                "out/LyricIsland.exe",
                "--build-dir",
                "out",
                "--report-md",
                "rep/out.md",
                "--report-json",
                "rep/out.json",
                "--timeout",
                "45",
                "--require-center",
                "--allow-legacy-cc",
            ]
        )
        self.assertEqual(args.exe, "out/LyricIsland.exe")
        self.assertEqual(args.build_dir, "out")
        self.assertEqual(args.report_md, "rep/out.md")
        self.assertEqual(args.report_json, "rep/out.json")
        self.assertEqual(args.timeout, 45.0)
        self.assertTrue(args.require_center)
        self.assertTrue(args.allow_legacy_cc)

    def test_resolve_paths_variants_and_missing_error(self):
        with tempfile.TemporaryDirectory() as tmp:
            root = Path(tmp)
            exe_p, dir_p = qa.resolve_paths(str(root / "LyricIsland.exe"), None)
            self.assertEqual(exe_p, (root / "LyricIsland.exe").resolve())
            self.assertEqual(dir_p, root.resolve())

            exe_p2, dir_p2 = qa.resolve_paths(None, str(root))
            self.assertEqual(exe_p2, (root / "LyricIsland.exe").resolve())
            self.assertEqual(dir_p2, root.resolve())

        with self.assertRaises(ValueError):
            qa.resolve_paths(None, None)


class ArtifactIntegrityTests(unittest.TestCase):
    def test_real_repo_crystal_hlsl_matches_locked_sha256(self):
        shader = REPO_ROOT / "Cpp" / "island-core" / "shaders" / "crystal.hlsl"
        self.assertTrue(shader.is_file())
        locked = qa.load_locked_crystal_sha256(REPO_ROOT)
        self.assertEqual(qa.sha256_file(shader), locked)

    def test_stage_1_passes_for_complete_build_dir(self):
        with tempfile.TemporaryDirectory() as tmp:
            build_dir = _make_build_dir(Path(tmp), include_center=True)
            exe_path = build_dir / "LyricIsland.exe"
            stage = qa.stage_1_artifact_integrity(
                exe_path,
                build_dir,
                repo_root=REPO_ROOT,
                require_center=True,
                run_module_check=lambda *_: subprocess.CompletedProcess(
                    args=["LyricIsland.exe", "--module-check"],
                    returncode=0,
                    stdout="module ready\n",
                    stderr="",
                ),
            )
            self.assertTrue(stage.passed, [c for c in stage.checks if not c.passed])
            self.assertEqual(set(stage.metadata["core_binary_sizes"].keys()), set(qa.OFFICIAL_RELEASE_BINARIES))

    def test_stage_1_cpp_only_build_dir_compat_and_require_center_enforcement(self):
        with tempfile.TemporaryDirectory() as tmp:
            build_dir = _make_build_dir(Path(tmp), include_center=False)
            mc = lambda *_: subprocess.CompletedProcess([], 0, "module ready", "")

            # 默认不要求 Go 产物：仅含 4 个 C++ 核心产物应通过（兼容 cpp-build-test）
            cpp_only_stage = qa.stage_1_artifact_integrity(
                build_dir / "LyricIsland.exe",
                build_dir,
                repo_root=None,
                require_center=False,
                run_module_check=mc,
            )
            self.assertTrue(cpp_only_stage.passed, [c for c in cpp_only_stage.checks if not c.passed])
            self.assertEqual(set(cpp_only_stage.metadata["core_binary_sizes"].keys()), set(qa.REQUIRED_CORE_FILES))

            # 开启 --require-center 后缺少 LyricIsland.Center.exe 必须失败
            strict_center_stage = qa.stage_1_artifact_integrity(
                build_dir / "LyricIsland.exe",
                build_dir,
                repo_root=None,
                require_center=True,
                run_module_check=mc,
            )
            self.assertFalse(strict_center_stage.passed)
            core_check = next(c for c in strict_center_stage.checks if c.name == "核心运行产物清单校验")
            self.assertFalse(core_check.passed)
            self.assertIn("LyricIsland.Center.exe", core_check.detail)

    def test_stage_1_rejects_deprecated_native_and_controlcenter_residues(self):
        deprecated_native = ".".join(("DotIsle", "Center", "Native", "exe"))
        for residue in (deprecated_native, "dotisle.controlcenter.exe"):
            with self.subTest(residue=residue), tempfile.TemporaryDirectory() as tmp:
                build_dir = _make_build_dir(Path(tmp), include_center=True, legacy_files=(residue,))
                stage = qa.stage_1_artifact_integrity(
                    build_dir / "LyricIsland.exe",
                    build_dir,
                    repo_root=None,
                    require_center=True,
                    allow_legacy_cc=False,
                    run_module_check=lambda *_: subprocess.CompletedProcess([], 0, "ok", ""),
                )
                self.assertFalse(stage.passed)
                legacy_check = next(c for c in stage.checks if c.name == "旧版控制中心残留排查")
                self.assertFalse(legacy_check.passed)
                self.assertIn(residue, legacy_check.detail)

    def test_stage_1_detects_missing_core_binary_and_fonts(self):
        with tempfile.TemporaryDirectory() as tmp:
            build_dir = _make_build_dir(Path(tmp), omit_files={"dotisle_desktop.dll", "Assets/Fonts"})
            stage = qa.stage_1_artifact_integrity(
                build_dir / "LyricIsland.exe",
                build_dir,
                repo_root=None,
                run_module_check=lambda *_: subprocess.CompletedProcess([], 0, "", ""),
            )
            self.assertFalse(stage.passed)
            failed_names = {c.name for c in stage.checks if not c.passed}
            self.assertIn("核心运行产物清单校验", failed_names)
            self.assertIn("Assets/Fonts 字体资源校验", failed_names)

    def test_stage_1_rejects_legacy_cc_by_default_and_allows_with_flag(self):
        with tempfile.TemporaryDirectory() as tmp:
            build_dir = _make_build_dir(Path(tmp), include_legacy_cc=True)
            mc = lambda *_: subprocess.CompletedProcess([], 0, "ok", "")

            strict_stage = qa.stage_1_artifact_integrity(
                build_dir / "LyricIsland.exe",
                build_dir,
                repo_root=None,
                allow_legacy_cc=False,
                run_module_check=mc,
            )
            self.assertFalse(strict_stage.passed)
            self.assertTrue(any(c.name == "旧版控制中心残留排查" and not c.passed for c in strict_stage.checks))

            relaxed_stage = qa.stage_1_artifact_integrity(
                build_dir / "LyricIsland.exe",
                build_dir,
                repo_root=None,
                allow_legacy_cc=True,
                run_module_check=mc,
            )
            self.assertTrue(relaxed_stage.passed)

    def test_stage_1_detects_shader_mismatch_and_module_check_failure(self):
        with tempfile.TemporaryDirectory() as tmp:
            root = Path(tmp)
            build_dir = _make_build_dir(root)
            fake_repo = root / "repo"
            shader = fake_repo / "Cpp" / "island-core" / "shaders" / "crystal.hlsl"
            shader.parent.mkdir(parents=True, exist_ok=True)
            shader.write_text("// tampered shader\n", encoding="utf-8")

            stage = qa.stage_1_artifact_integrity(
                build_dir / "LyricIsland.exe",
                build_dir,
                repo_root=fake_repo,
                run_module_check=lambda *_: subprocess.CompletedProcess([], 1, "", "load failed"),
            )
            self.assertFalse(stage.passed)
            failed_names = {c.name for c in stage.checks if not c.passed}
            self.assertIn("crystal.hlsl 锁定 SHA-256 校验", failed_names)
            self.assertIn("LyricIsland.exe --module-check", failed_names)


class WindowEvaluationTests(unittest.TestCase):
    def test_compact_responsive_and_transparent_signature_passes(self):
        windows = [
            qa.WindowInfo(
                hwnd=0x1001,
                pid=100,
                class_name="DotIsle.Core.Host",
                title="DotIsle",
                visible=True,
                left=800,
                top=12,
                right=1120,
                bottom=56,
                ex_style=0x00080088,
                responsive=True,
            ),
            qa.WindowInfo(
                hwnd=0x1002,
                pid=100,
                class_name="DotIsle.Core.StartupSignature",
                title="点屿 · DotIsle",
                visible=True,
                left=760,
                top=440,
                right=1160,
                bottom=580,
                ex_style=qa.WS_EX_TRANSPARENT | 0x00080088,
                responsive=True,
            ),
        ]
        results = qa.evaluate_process_windows(windows, 1920, 1080)
        self.assertTrue(all(ok for _, ok, _ in results), results)

    def test_fullscreen_overlay_and_non_transparent_signature_fail(self):
        windows = [
            qa.WindowInfo(
                hwnd=0x2001,
                pid=100,
                class_name="DotIsle.Core.StartupSignature",
                title="点屿 · DotIsle",
                visible=True,
                left=0,
                top=0,
                right=1920,
                bottom=1080,
                ex_style=0x00000008,  # 缺少 WS_EX_TRANSPARENT 且全屏
                responsive=True,
            )
        ]
        results = dict((name, ok) for name, ok, _ in qa.evaluate_process_windows(windows, 1920, 1080))
        self.assertFalse(results["禁止全屏遮罩窗口 (<90% 主屏)"])
        self.assertFalse(results["StartupSignature 开屏浮层紧凑且鼠标穿透"])

    def test_unresponsive_or_empty_windows_fail(self):
        empty_res = dict((name, ok) for name, ok, _ in qa.evaluate_process_windows([], 1920, 1080))
        self.assertFalse(empty_res["Win32 顶层窗口存在性"])
        self.assertFalse(empty_res["Win32 消息循环响应 (WM_NULL)"])

        hung = [
            qa.WindowInfo(
                hwnd=0x3001,
                pid=100,
                class_name="DotIsle.Core.Host",
                title="DotIsle",
                visible=True,
                left=100,
                top=10,
                right=400,
                bottom=60,
                ex_style=0,
                responsive=False,
            )
        ]
        hung_res = dict((name, ok) for name, ok, _ in qa.evaluate_process_windows(hung, 1920, 1080))
        self.assertFalse(hung_res["Win32 消息循环响应 (WM_NULL)"])


class FullSuiteAndReportTests(unittest.TestCase):
    def test_full_6_stage_suite_passes_and_writes_reports(self):
        with tempfile.TemporaryDirectory() as tmp:
            root = Path(tmp)
            build_dir = _make_build_dir(root)
            report_md = root / "reports" / "qa-report.md"
            report_json = root / "reports" / "qa-report.json"

            backend = _FakeIslandBackend()
            args = qa.parse_args(
                [
                    "--exe",
                    str(build_dir / "LyricIsland.exe"),
                    "--build-dir",
                    str(build_dir),
                    "--report-md",
                    str(report_md),
                    "--report-json",
                    str(report_json),
                    "--repo",
                    str(REPO_ROOT),
                    "--timeout",
                    "10",
                ]
            )

            exit_code, payload = qa.run_qa_suite(
                args,
                launcher=backend.launcher,
                pipe_factory=backend.pipe_factory,
                window_enumerator=lambda pid: (
                    [
                        qa.WindowInfo(
                            hwnd=0x5001,
                            pid=pid,
                            class_name="DotIsle.Core.Host",
                            title="DotIsle",
                            visible=True,
                            left=800,
                            top=12,
                            right=1120,
                            bottom=56,
                            ex_style=0x00080088,
                            responsive=True,
                        )
                    ],
                    1920,
                    1080,
                ),
                run_module_check=lambda *_: subprocess.CompletedProcess([], 0, "module ready", ""),
            )

            self.assertEqual(exit_code, 0, payload)
            self.assertTrue(payload["passed"])
            self.assertEqual(len(payload["stages"]), 5)
            self.assertTrue(all(p.cleaned_up for p in backend.processes))

            # 验证 JSON 与中文 Markdown 报告落盘与内容
            self.assertTrue(report_json.is_file())
            self.assertTrue(report_md.is_file())
            parsed = json.loads(report_json.read_text(encoding="utf-8"))
            self.assertEqual(parsed["schema_version"], 1)
            self.assertTrue(parsed["passed"])
            md_text = report_md.read_text(encoding="utf-8")
            self.assertIn("点屿 DotIsle 进程级实机 E2E 与三态启动验收报告", md_text)
            self.assertIn("Win32 顶层窗口枚举摘要", md_text)
            self.assertIn("阶段 4：三态启动 —— 状态 C：畸形/损坏 settings.json 容错启动", md_text)

    def test_corrupt_settings_overwrite_and_unsafe_default_cause_nonzero_exit_and_diagnostics(self):
        with tempfile.TemporaryDirectory() as tmp:
            root = Path(tmp)
            build_dir = _make_build_dir(root)
            report_md = root / "fail.md"
            report_json = root / "fail.json"

            backend = _FakeIslandBackend(fresh_keep_visible=True, corrupt_overwrite_bug=True)
            args = qa.parse_args(
                [
                    "--build-dir",
                    str(build_dir),
                    "--report-md",
                    str(report_md),
                    "--report-json",
                    str(report_json),
                    "--repo",
                    str(REPO_ROOT),
                ]
            )

            exit_code, payload = qa.run_qa_suite(
                args,
                launcher=backend.launcher,
                pipe_factory=backend.pipe_factory,
                window_enumerator=lambda pid: (
                    [
                        qa.WindowInfo(
                            hwnd=0x6001,
                            pid=pid,
                            class_name="DotIsle.Core.Host",
                            title="DotIsle",
                            visible=True,
                            left=800,
                            top=12,
                            right=1120,
                            bottom=56,
                            ex_style=0,
                            responsive=True,
                        )
                    ],
                    1920,
                    1080,
                ),
                run_module_check=lambda *_: subprocess.CompletedProcess([], 0, "", ""),
            )

            self.assertEqual(exit_code, 1)
            self.assertFalse(payload["passed"])
            stage_map = {s["stage_id"]: s for s in payload["stages"]}
            self.assertFalse(stage_map["stage_2"]["passed"])
            self.assertFalse(stage_map["stage_4"]["passed"])
            self.assertTrue(all(p.cleaned_up for p in backend.processes))

            md_text = report_md.read_text(encoding="utf-8")
            self.assertIn("失败诊断日志片段", md_text)
            self.assertIn("fake stderr diagnostic", md_text)

    def test_sound_select_protocol_strict_validation(self):
        with tempfile.TemporaryDirectory() as tmp:
            root = Path(tmp)
            backend = _FakeIslandBackend()
            pipe_name = "LyricIsland.Settings.qa.sound.test"
            backend.launcher(
                root / "LyricIsland.exe",
                stage="stage_5_ipc",
                data_dir=root / "data",
                pipe_name=pipe_name,
                log_dir=root / "logs",
            )
            client = backend.pipe_factory(pipe_name)

            # 验证非法类别与非法内置音效会被严格拒绝（与 Cpp/island-core/src/sound.cpp 一致）
            bad_cat = client.request("soundSelect", {"category": "notification", "source": "Builtin", "kind": "Soft"})
            self.assertFalse(bad_cat["success"])
            self.assertEqual(bad_cat["message"], "音效类别无效")

            bad_kind = client.request(
                "soundSelect", {"category": "Notification", "source": "Builtin", "kind": "SoftChime"}
            )
            self.assertFalse(bad_kind["success"])
            self.assertEqual(bad_kind["message"], "内置音效无效")

            bad_upd = client.request("update", {"key": "NotificationSound", "value": "SoftChime"})
            self.assertFalse(bad_upd["success"])
            self.assertEqual(bad_upd["message"], "内置音效无效")

            # 验证 run_ipc_business_matrix 发送的参数与真实协议 100% 对齐且完整通过
            report = qa.StageReport(stage_id="stage_5", title="sound check")
            qa.run_ipc_business_matrix(client, report)
            sound_checks = [c for c in report.checks if "soundSelect" in c.name]
            self.assertEqual(len(sound_checks), 1)
            self.assertTrue(sound_checks[0].passed, sound_checks[0].detail)
            self.assertEqual(client.request("state")["settings"]["NotificationSound"], "Soft")
            self.assertEqual(client.request("state")["settings"]["NotificationSoundSource"], "Builtin")

    def test_sound_select_failure_fails_ipc_check(self):
        with tempfile.TemporaryDirectory() as tmp:
            root = Path(tmp)
            backend = _FakeIslandBackend()
            pipe_name = "LyricIsland.Settings.qa.sound.fail"
            backend.launcher(
                root / "LyricIsland.exe",
                stage="stage_5_ipc",
                data_dir=root / "data",
                pipe_name=pipe_name,
                log_dir=root / "logs",
            )
            real_client = backend.pipe_factory(pipe_name)

            class _RejectSoundSelectClient:
                def request(self, command: str, value: Any = None, **kwargs: Any) -> dict[str, Any]:
                    if command == "soundSelect":
                        return {"success": False, "message": "音效类别无效"}
                    return real_client.request(command, value, **kwargs)

            report = qa.StageReport(stage_id="stage_5", title="sound fail check")
            qa.run_ipc_business_matrix(_RejectSoundSelectClient(), report)
            sound_checks = [c for c in report.checks if "soundSelect" in c.name]
            self.assertEqual(len(sound_checks), 1)
            self.assertFalse(sound_checks[0].passed)

    def test_stage_1_fails_closed_when_demo_cover_or_locales_missing(self):
        with tempfile.TemporaryDirectory() as tmp:
            build_dir = _make_build_dir(Path(tmp), include_demo_cover=False, include_locales=False)
            stage = qa.stage_1_artifact_integrity(
                build_dir / "LyricIsland.exe",
                build_dir,
                repo_root=None,
                run_module_check=lambda *_: subprocess.CompletedProcess([], 0, "ok", ""),
            )
            self.assertFalse(stage.passed)
            demo_check = next(c for c in stage.checks if c.name == "Assets/DemoCover.png 资源校验")
            locale_check = next(c for c in stage.checks if c.name == "Locales 语言包目录校验")
            self.assertFalse(demo_check.skipped)
            self.assertFalse(demo_check.passed)
            self.assertFalse(locale_check.skipped)
            self.assertFalse(locale_check.passed)

    def test_verify_temp_dir_removable_detects_handle_lock_and_cleans_unlocked_dir(self):
        with tempfile.TemporaryDirectory() as tmp:
            target = Path(tmp) / "locked_data"
            target.mkdir()
            (target / "settings.json").write_text("{}", encoding="utf-8")

            def _locked_rmtree(_p: Path) -> None:
                raise PermissionError("WinError 32: file in use")

            ok_locked, detail_locked = qa.verify_temp_dir_removable(
                target,
                timeout_s=0.05,
                sleep_fn=lambda _s: None,
                rmtree_fn=_locked_rmtree,
            )
            self.assertFalse(ok_locked)
            self.assertIn("句柄泄漏", detail_locked)

            ok_clean, detail_clean = qa.verify_temp_dir_removable(target, timeout_s=0.5, sleep_fn=lambda _s: None)
            self.assertTrue(ok_clean, detail_clean)
            self.assertFalse(target.exists())


if __name__ == "__main__":
    unittest.main()
