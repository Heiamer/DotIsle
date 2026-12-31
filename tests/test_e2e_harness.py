"""Unit tests for shared tests/e2e_harness/, obsolete Rust cleanup, and expanded IPC E2E contracts."""

from __future__ import annotations

import hashlib
import json
import re
import sys
import tempfile
import unittest
from pathlib import Path
from typing import Any
from urllib.request import urlopen

REPO_ROOT = Path(__file__).resolve().parent.parent
TESTS_DIR = REPO_ROOT / "tests"
if str(TESTS_DIR) not in sys.path:
    sys.path.insert(0, str(TESTS_DIR))

import qa_process_e2e
from e2e_harness import (
    CONSENT_REVISION,
    MockUpdateFeed,
    build_consent_payload,
    detect_runtime_version,
    sha256_bytes,
    sha256_file,
    strict_rmtree,
    wait_until,
    write_consent_json,
    write_isolated_settings,
)


class MockExpandedIpcPipe:
    """Strict mock Named Pipe server implementing the 39 expanded IPC commands + negative checks."""

    def __init__(self, data_dir: Path) -> None:
        self.data_dir = data_dir
        self.called_commands: set[str] = set()
        self.raw_payloads: list[bytes] = []
        self.shelf_enabled = True
        self.shelf: dict[str, str] = {}
        self.clip_enabled = False
        self.clips: dict[str, dict[str, Any]] = {}
        self.cal_sources: dict[str, dict[str, Any]] = {}
        self.next_id = 1

    def _new_id(self, prefix: str) -> str:
        val = f"{prefix}-{self.next_id}"
        self.next_id += 1
        return val

    def send_raw_line(
        self,
        payload: bytes,
        timeout_s: float = 8.0,
        chunk_size: int | None = None,
    ) -> dict[str, Any]:
        self.raw_payloads.append(payload)
        try:
            obj = json.loads(payload.decode("utf-8"))
        except ValueError:
            return {"success": False, "error": "invalid v1 request"}
        if not isinstance(obj, dict) or obj.get("version") != 1:
            return {"success": False, "error": "invalid v1 request"}
        return self.request(str(obj.get("command") or ""), obj.get("value"), timeout_s=timeout_s)

    def request(self, command: str, value: Any = None, timeout_s: float = 8.0) -> dict[str, Any]:
        self.called_commands.add(command)
        val = value if isinstance(value, dict) else {}

        if command == "ping":
            return {"success": True}
        if command == "update":
            if val.get("key") == "FileShelfEnabled":
                self.shelf_enabled = bool(val.get("value"))
            elif val.get("key") == "ClipboardHistoryEnabled":
                self.clip_enabled = bool(val.get("value"))
            elif val.get("key") == "IslandModuleOrder":
                order_val = val.get("value")
                if order_val is not None and not (
                    isinstance(order_val, list) and all(isinstance(item, str) for item in order_val)
                ):
                    return {"success": False, "message": "IslandModuleOrder 参数类型无效"}
            return {"success": True}
        if command == "pluginCardsRefresh":
            return {"success": True, "pluginCards": {"items": []}}
        if command == "shelfAdd":
            if not self.shelf_enabled:
                return {"success": False, "message": "文件暂存架已关闭"}
            p = Path(str(val.get("path") or ""))
            if not p.is_file():
                return {"success": False, "message": "文件不存在"}
            sid = self._new_id("shelf")
            self.shelf[sid] = str(p)
            return {"success": True, "id": sid, "fileShelf": {"items": [{"id": k} for k in self.shelf]}}
        if command == "shelfRemove":
            sid = str(val.get("id") or "")
            if sid not in self.shelf:
                return {"success": False, "message": "未找到对应的暂存文件"}
            del self.shelf[sid]
            return {"success": True, "fileShelf": {"items": [{"id": k} for k in self.shelf]}}
        if command == "shelfClear":
            self.shelf.clear()
            return {"success": True, "fileShelf": {"items": []}}
        if command in ("shelfOpen", "shelfReveal", "shelfDragOut"):
            sid = str(val.get("id") or "")
            if sid not in self.shelf:
                return {"success": False, "message": "未找到对应的暂存文件"}
            return {"success": True}
        if command == "clipboardCapture":
            if not self.clip_enabled:
                return {"success": False, "message": "剪贴板历史已关闭"}
            if "sensitive" in val and not isinstance(val["sensitive"], bool):
                return {"success": False, "message": "sensitive 参数类型无效"}
            if val.get("sensitive") is True:
                return {
                    "success": True,
                    "captured": False,
                    "excludedForPrivacy": True,
                    "duplicate": False,
                    "clipboardHistory": {"items": list(self.clips.values())},
                }
            cid = self._new_id("clip")
            self.clips[cid] = {"id": cid, "text": str(val.get("text") or ""), "pinned": False}
            return {
                "success": True,
                "captured": True,
                "excludedForPrivacy": False,
                "duplicate": False,
                "id": cid,
                "clipboardHistory": {"items": list(self.clips.values())},
            }
        if command == "clipboardPin":
            if "pinned" in val and not isinstance(val["pinned"], bool):
                return {"success": False, "message": "pinned 参数类型无效"}
            cid = str(val.get("id") or "")
            if cid not in self.clips:
                return {"success": False, "message": "未找到对应的剪贴板记录"}
            self.clips[cid]["pinned"] = bool(val.get("pinned", True))
            return {"success": True, "clipboardHistory": {"items": list(self.clips.values())}}
        if command == "clipboardCopy":
            cid = str(val.get("id") or "")
            if cid not in self.clips:
                return {"success": False, "message": "剪贴板回写失败"}
            return {"success": True}
        if command == "clipboardRemove":
            cid = str(val.get("id") or "")
            if cid not in self.clips:
                return {"success": False, "message": "未找到对应的剪贴板记录"}
            del self.clips[cid]
            return {"success": True, "clipboardHistory": {"items": list(self.clips.values())}}
        if command == "clipboardClear":
            if "includePinned" in val and not isinstance(val["includePinned"], bool):
                return {"success": False, "message": "includePinned 参数类型无效"}
            self.clips.clear()
            return {"success": True, "clipboardHistory": {"items": []}}
        if command in ("inboxRefresh", "inboxMarkAllRead", "inboxClear"):
            return {"success": True, "notificationInbox": {"items": []}}
        if command == "inboxMarkRead":
            if "read" in val and not isinstance(val["read"], bool):
                return {"success": False, "message": "read 参数类型无效"}
            return {"success": False, "message": "未找到对应的通知条目"}
        if command in ("inboxRemove", "inboxAction"):
            return {"success": False, "message": "未找到对应的通知条目"}
        if command == "imConfigure":
            for k in ("enabled", "wechat", "feishu", "dingtalk"):
                if k in val and not isinstance(val[k], bool):
                    return {"success": False, "message": "IM 聚合参数类型无效"}
            for k in ("dedupeWindowSeconds", "uiaTimeoutMs"):
                if k in val and (isinstance(val[k], bool) or not isinstance(val[k], (int, float))):
                    return {"success": False, "message": "IM 聚合数值参数无效"}
            return {"success": True, "imMessages": {"conversations": []}}
        if command == "imRefresh":
            return {"success": True, "imMessages": {"conversations": []}}
        if command == "imFocus":
            cid = str(val.get("id") or "")
            plat = str(val.get("platform") or "")
            if not cid and not plat:
                return {"success": False, "message": "缺少目标会话或平台标识"}
            if cid:
                return {"success": False, "focused": False, "message": "未找到目标会话"}
            return {"success": True, "focused": False, "skippedForTest": True, "imMessages": {"conversations": []}}
        if command == "imDismiss":
            if "all" in val and not isinstance(val["all"], bool):
                return {"success": False, "message": "all 参数类型无效"}
            return {"success": True, "imMessages": {"conversations": []}}
        if command == "aiSessionConfigure":
            active_w = max(30.0, min(3600.0, float(val.get("activeWindowSec", 600))))
            timeout_s_val = max(5.0, min(3600.0, float(val.get("approvalTimeoutSec", 300))))
            return {
                "success": True,
                "aiSessions": {
                    "settings": {
                        "enabled": bool(val.get("enabled", True)),
                        "activeWindowSec": active_w,
                        "approvalTimeoutSec": timeout_s_val,
                    },
                    "sessions": [],
                },
            }
        if command == "aiSessionRefresh":
            return {"success": True, "aiSessions": {"settings": {"enabled": True}, "sessions": []}}
        if command == "aiSessionRespond":
            return {"success": False, "message": "未找到对应会话"}
        if command == "aiSessionFocus":
            return {"success": False, "focused": False, "targetPid": 0}
        if command == "calendarConfigure":
            if "refreshMinutes" in val and not (1 <= float(val["refreshMinutes"]) <= 1440):
                return {"success": False, "message": "刷新间隔超界"}
            if "leadMinutes" in val and not (1 <= float(val["leadMinutes"]) <= 180):
                return {"success": False, "message": "提前提醒超界"}
            return {"success": True, "calendarSync": {"sources": []}}
        if command == "calendarRefresh":
            return {"success": True, "calendarSync": {"sources": []}}
        if command == "calendarSourceAdd":
            cid = str(val.get("id") or "")
            kind = str(val.get("kind") or "ics")
            url = str(val.get("url") or "")
            if not re.fullmatch(r"[A-Za-z0-9_.-]+", cid) or ".." in cid:
                return {"success": False, "message": "日历源 ID 无效"}
            if kind not in ("ics", "caldav", "file"):
                return {"success": False, "message": "日历源类型无效"}
            if kind == "file":
                if not Path(url).is_file():
                    return {"success": False, "message": "本地文件不存在"}
            elif not url.startswith("https://"):
                return {"success": False, "message": "仅允许公网 https"}
            self.cal_sources[cid] = dict(val)
            return {"success": True, "calendarSync": {"sources": list(self.cal_sources.values())}}
        if command == "calendarSourceRemove":
            cid = str(val.get("id") or "")
            if not cid:
                return {"success": False, "message": "缺少日历源 ID"}
            self.cal_sources.pop(cid, None)
            return {"success": True, "calendarSync": {"sources": list(self.cal_sources.values())}}
        if command == "calendarOpenMeeting":
            url = str(val.get("url") or "")
            if not url.startswith("https://"):
                return {"success": False, "message": "会议链接不安全"}
            return {"success": True}
        if command == "mailNotify":
            return {"success": True}
        if command == "reloadSettings":
            return {"success": True, "reloaded": True, "stateGeneration": 2}
        if command == "exportConfigBackup":
            bundle = {"schemaVersion": 1, "appVersion": "5.6.4", "settings": {}}
            dest = str(val.get("path") or "")
            if dest:
                Path(dest).write_text(json.dumps(bundle), encoding="utf-8")
                return {"success": True, "checksum": "ABC123", "path": dest}
            return {"success": True, "checksum": "ABC123", "backup": bundle}
        if command == "importConfigBackup":
            if not val.get("path") and not val.get("json") and not isinstance(val.get("backup"), dict):
                return {"success": False, "errorCode": "MISSING_INPUT"}
            if val.get("json"):
                try:
                    json.loads(str(val["json"]))
                except ValueError:
                    return {"success": False, "errorCode": "INVALID_JSON"}
            return {"success": True, "reloaded": True}
        if command == "factoryResetConfig":
            if val.get("confirmed") is not True:
                return {"success": False, "errorCode": "CONFIRMATION_REQUIRED"}
            return {"success": True, "reset": True}
        if command == "updateSkip":
            return dict(success=True, skipped=True)
        if command == "updateUnskip":
            return {"success": True, "unskipped": True}
        if command == "perfDiagnostics":
            return {"success": True, "snapshotFullHits": 1}
        if command == "widgetPeekToggle":
            return {"success": True, "widgetPeekPulse": 1}
        return {"success": False, "message": "当前原生版不支持该命令"}


class E2eHarnessTests(unittest.TestCase):
    def test_consent_payload_and_file_have_canonical_schema(self) -> None:
        with tempfile.TemporaryDirectory(prefix="e2e-consent-") as tmp:
            root = Path(tmp)
            runtime = root / "runtime"
            (runtime / "Assets").mkdir(parents=True)
            (runtime / "Assets" / "RuntimeFiles.json").write_text(
                json.dumps({"version": "5.6.4"}),
                encoding="utf-8",
            )
            self.assertEqual(detect_runtime_version(runtime), "5.6.4")

            data_dir = root / "data"
            consent_path = write_consent_json(data_dir, runtime=runtime, accepted_at_unix=1700000000)
            payload = json.loads(consent_path.read_text(encoding="utf-8"))
            self.assertEqual(payload["appVersion"], "5.6.4")
            self.assertEqual(payload["revision"], CONSENT_REVISION)
            self.assertTrue(payload["accepted"])
            self.assertEqual(payload["acceptedAtUnix"], 1700000000)
            self.assertEqual(len(payload["sha256"]), 64)

            custom = build_consent_payload("5.6.4", disclaimer_text="hello")
            self.assertEqual(custom["sha256"], hashlib.sha256(b"hello").hexdigest())

            settings_path = write_isolated_settings(data_dir, UpdateGlowEnabled=True)
            settings = json.loads(settings_path.read_text(encoding="utf-8"))
            self.assertFalse(settings["AutoStart"])
            self.assertTrue(settings["UpdateGlowEnabled"])

    def test_mock_update_feed_immediate_and_fail_hash_modes(self) -> None:
        raw_pkg = b"PK\x03\x04dotisle-e2e-zip-payload" * 64
        with MockUpdateFeed("5.6.5", package_bytes=raw_pkg) as feed:
            with urlopen(feed.endpoint, timeout=5) as resp:
                releases = json.loads(resp.read().decode("utf-8"))
            self.assertEqual(releases[0]["tag_name"], "v5.6.5")
            with urlopen(feed.base + "/sha", timeout=5) as resp:
                sha_line = resp.read().decode("ascii")
            self.assertTrue(sha_line.startswith(hashlib.sha256(raw_pkg).hexdigest()))

            feed.fail_hash = True
            with urlopen(feed.base + "/sha", timeout=5) as resp:
                bad_sha = resp.read().decode("ascii")
            self.assertTrue(bad_sha.startswith("0" * 64))

            with urlopen(feed.base + "/package", timeout=5) as resp:
                self.assertEqual(resp.read(), raw_pkg)

    def test_wait_until_and_strict_rmtree_and_sha256(self) -> None:
        counter = {"n": 0}

        def ready() -> int:
            counter["n"] += 1
            return counter["n"] if counter["n"] >= 3 else 0

        self.assertEqual(wait_until(ready, timeout=2.0, interval=0.01, label="counter"), 3)
        with self.assertRaises(TimeoutError):
            wait_until(lambda: False, timeout=0.05, interval=0.01, label="never")

        with tempfile.TemporaryDirectory(prefix="e2e-rm-") as tmp:
            target = Path(tmp) / "nested"
            target.mkdir()
            f = target / "sample.bin"
            f.write_bytes(b"dotisle")
            self.assertEqual(sha256_file(f, uppercase=True), sha256_bytes(b"dotisle", uppercase=True))
            strict_rmtree(target)
            self.assertFalse(target.exists())

            from e2e_harness import Runtime

            rt = Runtime(Path(tmp) / "rt", Path(tmp) / "data")
            self.assertTrue(rt.pipe.startswith("\\\\.\\pipe\\LyricIsland.Settings.test."))
            self.assertFalse(rt.pipe.startswith("\\\\.\\pipe\\\\"))

    def test_expanded_ipc_commands_contract_covers_all_new_commands(self) -> None:
        with tempfile.TemporaryDirectory(prefix="e2e-ipc-contract-") as tmp:
            data_dir = Path(tmp)
            mock_pipe = MockExpandedIpcPipe(data_dir)
            result = qa_process_e2e.ScenarioResult(scenario="ipc_and_shell_regression", passed=True)
            qa_process_e2e.verify_expanded_ipc_commands_contract(mock_pipe, data_dir, result)
            self.assertTrue(result.passed, msg=str(result.to_dict()))
            missing = set(qa_process_e2e.EXPANDED_IPC_COMMANDS) - mock_pipe.called_commands
            self.assertEqual(missing, set(), msg=f"存在未覆盖的扩展 IPC 命令: {sorted(missing)}")
            self.assertGreaterEqual(len(mock_pipe.raw_payloads), 3)

    def test_expanded_ipc_contract_fails_when_negative_guard_is_bypassed(self) -> None:
        class PermissiveBrokenPipe(MockExpandedIpcPipe):
            def request(self, command: str, value: Any = None, timeout_s: float = 8.0) -> dict[str, Any]:
                if command == "factoryResetConfig":
                    return {"success": True, "reset": True}
                return super().request(command, value, timeout_s=timeout_s)

        with tempfile.TemporaryDirectory(prefix="e2e-ipc-broken-") as tmp:
            data_dir = Path(tmp)
            result = qa_process_e2e.ScenarioResult(scenario="ipc_and_shell_regression", passed=True)
            qa_process_e2e.verify_expanded_ipc_commands_contract(PermissiveBrokenPipe(data_dir), data_dir, result)
            self.assertFalse(result.passed, msg="未确认 factoryResetConfig 放行时 E2E 断言必须失败")

    def test_obsolete_rust_assets_and_reverse_imports_are_cleaned_up(self) -> None:
        obsolete_paths = [
            "build/package_release.py",
            "build/package_preflight.py",
            "build/verify_release_source.py",
            "build/source-policy.json",
            "build/installer.iss",
            "build/ktmw32",
            "build/shlwapi",
            "Assets/LyricIsland-v2.ico",
            "Assets/LyricIsland-v2.png",
            "Assets/ShaderCache/Hybrid29",
            "e2e",
            "tests/test_runtime_package.py",
            "tests/test_module_packages.py",
            "tests/test_prebuilt_release.py",
            "tests/test_public_release.py",
            "tests/test_release_transfer.py",
        ]
        for rel in obsolete_paths:
            self.assertFalse((REPO_ROOT / rel).exists(), msg=f"废弃 Rust 资产仍残留: {rel}")

        reverse_import_re = re.compile(r"^\s*(from|import)\s+(verify_pomodoro|verify_unified_center)\b", re.MULTILINE)
        offenders: list[str] = []
        for py_file in sorted(TESTS_DIR.glob("*.py")):
            if py_file.name in ("verify_pomodoro.py", "verify_unified_center.py"):
                continue
            if reverse_import_re.search(py_file.read_text(encoding="utf-8")):
                offenders.append(py_file.name)
        self.assertEqual(offenders, [], msg=f"以下测试脚本仍反向导入单功能验证文件: {offenders}")


if __name__ == "__main__":
    unittest.main()
