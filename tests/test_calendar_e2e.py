#!/usr/bin/env python3
"""verify_calendar_e2e.py 的确定性单元测试（跨平台运行，验证 clean / upgrade / corrupted 三态断言逻辑）。"""

from __future__ import annotations

import json
import sys
import tempfile
import unittest
from pathlib import Path
from typing import Any

_TESTS_DIR = Path(__file__).resolve().parent
if str(_TESTS_DIR) not in sys.path:
    sys.path.insert(0, str(_TESTS_DIR))

from qa_process_e2e import (
    CORRUPTED_SETTINGS_BYTES,
    build_legacy_upgrade_settings,
    sha256_bytes,
)
from verify_calendar_e2e import (
    run_clean_install_calendar_checks,
    run_corrupted_calendar_checks,
    run_upgrade_calendar_checks,
    verify_clean_restart_persistence,
)


class _InMemoryCalendarIsland:
    """严格镜像 C++ Model 日历契约的内存 Named Pipe 模拟器（仅用于单测校验 E2E 断言逻辑）。"""

    def __init__(self, data_dir: Path, corrupted: bool = False) -> None:
        self.data_dir = data_dir
        self.settings_path = data_dir / "settings.json"
        self.corrupted = corrupted
        self.settings: dict[str, Any] = {
            "SettingsTheme": "System",
            "CalendarSync": {"enabled": False, "refreshMinutes": 15, "leadMinutes": 15},
            "CalendarSources": [],
        }
        if not corrupted and self.settings_path.is_file():
            loaded = json.loads(self.settings_path.read_text(encoding="utf-8"))
            self.settings.update(loaded)
            if "CalendarSync" not in self.settings:
                self.settings["CalendarSync"] = {
                    "enabled": False,
                    "refreshMinutes": 15,
                    "leadMinutes": 15,
                }
            if "CalendarSources" not in self.settings:
                self.settings["CalendarSources"] = []

    def _save(self) -> None:
        self.data_dir.mkdir(parents=True, exist_ok=True)
        self.settings_path.write_text(
            json.dumps(self.settings, ensure_ascii=False, indent=2), encoding="utf-8"
        )

    def request(
        self, command: str, value: Any = None, timeout_s: float = 8.0
    ) -> dict[str, Any]:
        del timeout_s
        val = value if isinstance(value, dict) else {}
        if command == "state":
            return {
                "ok": True,
                "state": {
                    "settings": dict(self.settings),
                    "components": ["music"],
                    "calendarSync": {
                        "settings": dict(self.settings["CalendarSync"]),
                        "sources": list(self.settings["CalendarSources"]),
                        "statuses": [],
                        "pending": False,
                        "lastSyncSec": 0,
                        "lastError": "",
                        "activeEvent": None,
                        "upcomingEvents": [],
                    },
                },
            }
        if self.corrupted:
            return {"ok": False, "error": "设置文件异常，原文件已保留"}
        if command == "calendarConfigure":
            cfg = dict(self.settings["CalendarSync"])
            for k in ("enabled", "refreshMinutes", "leadMinutes"):
                if k in val:
                    cfg[k] = val[k]
            self.settings["CalendarSync"] = cfg
            self._save()
            return {"ok": True}
        if command == "calendarSourceAdd":
            url = str(val.get("url") or "")
            if not url.startswith("https://") or "127.0.0.1" in url:
                return {"ok": False, "error": "日历地址不安全或无效"}
            entry = {
                "id": val["id"],
                "name": val["name"],
                "kind": val.get("kind", "ics"),
                "url": url,
                "username": val.get("username", ""),
                "enabled": bool(val.get("enabled", True)),
            }
            sources = [
                s
                for s in self.settings["CalendarSources"]
                if s.get("id") != entry["id"]
            ]
            sources.append(entry)
            self.settings["CalendarSources"] = sources
            self._save()
            return {"ok": True}
        if command == "calendarSourceRemove":
            sid = str(val.get("id") or "")
            self.settings["CalendarSources"] = [
                s for s in self.settings["CalendarSources"] if s.get("id") != sid
            ]
            self._save()
            return {"ok": True}
        return {"ok": False, "error": f"unknown command {command}"}


class TestCalendarE2ELogic(unittest.TestCase):
    def test_clean_install_and_restart(self) -> None:
        with tempfile.TemporaryDirectory() as td:
            data_dir = Path(td)
            t1 = _InMemoryCalendarIsland(data_dir)
            # 先执行配置与写入（保留 work-ics），再创建重启实例回读验证 CalendarSync 与 CalendarSources 均跨重启持久化
            res = run_clean_install_calendar_checks(
                t1, data_dir, restart_transport=None, remove_source=False
            )
            self.assertTrue(res.passed, res.to_dict())

            t2 = _InMemoryCalendarIsland(data_dir)
            verify_clean_restart_persistence(t2, res)
            self.assertTrue(res.passed, res.to_dict())
            check_names = {c.name for c in res.checks}
            self.assertIn("restart_reloaded_calendar_config", check_names)
            self.assertIn("restart_reloaded_calendar_sources", check_names)
            self.assertIn("calendar_source_removed_from_state", check_names)

            # 再次重启后确认已移除的源不会复现
            t3 = _InMemoryCalendarIsland(data_dir)
            st3 = t3.request("state")["state"]["calendarSync"]
            self.assertTrue(st3["settings"]["enabled"])
            self.assertEqual(len(st3["sources"]), 0)
            self.assertIsNone(st3["activeEvent"])

    def test_upgrade_migration(self) -> None:
        with tempfile.TemporaryDirectory() as td:
            data_dir = Path(td)
            (data_dir / "settings.json").write_text(
                json.dumps(build_legacy_upgrade_settings(), ensure_ascii=False),
                encoding="utf-8",
            )
            t = _InMemoryCalendarIsland(data_dir)
            res = run_upgrade_calendar_checks(t, data_dir)
            self.assertTrue(res.passed, res.to_dict())

    def test_corrupted_settings_preserved(self) -> None:
        with tempfile.TemporaryDirectory() as td:
            data_dir = Path(td)
            settings_path = data_dir / "settings.json"
            settings_path.write_bytes(CORRUPTED_SETTINGS_BYTES)
            orig_sha = sha256_bytes(CORRUPTED_SETTINGS_BYTES)
            t = _InMemoryCalendarIsland(data_dir, corrupted=True)
            res = run_corrupted_calendar_checks(t, settings_path, orig_sha)
            self.assertTrue(res.passed, res.to_dict())


if __name__ == "__main__":
    unittest.main()
