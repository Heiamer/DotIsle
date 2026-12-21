#!/usr/bin/env python3
"""verify_config_backup.py 的三态逻辑与协议断言单元测试（跨平台可运行）。"""

from __future__ import annotations

import json
import tempfile
import unittest
from pathlib import Path
from typing import Any

from tests import verify_config_backup as vcb


class MockBackupPipeServer:
    """模拟 C++ island-core Named Pipe v1 备份/导入/恢复出厂行为，用于验证 E2E 状态机。"""

    def __init__(self, data_dir: Path) -> None:
        self.data_dir = data_dir
        self.settings_path = data_dir / "settings.json"
        self.generation = 1
        self.settings: dict[str, Any] = {
            "Language": "zh-CN",
            "CompactWidth": 260,
            "FontSize": 14,
            "SettingsTheme": "System",
            "TaskbarPosition": 0,
            "TaskbarWidth": 340,
            "CapsuleCornerRadius": 21,
            "TaskbarStyle": "Transparent",
            "HiddenDisplay": "Strip",
        }

    def _save(self) -> None:
        self.settings_path.parent.mkdir(parents=True, exist_ok=True)
        self.settings_path.write_text(
            json.dumps(self.settings, ensure_ascii=False, indent=2) + "\n", encoding="utf-8"
        )

    def request(self, command: str, value: Any = None, timeout_s: float = 8.0) -> dict[str, Any]:
        _ = timeout_s
        val = value if isinstance(value, dict) else {}
        if command == "ping":
            return {"success": True}
        if command == "state":
            return {"success": True, "settings": dict(self.settings), "stateGeneration": self.generation}
        if command == "update":
            self.settings[val["key"]] = val["value"]
            self._save()
            self.generation += 1
            return {"success": True}
        if command == "exportConfigBackup":
            cs = vcb.compute_payload_checksum(self.settings)
            bundle = {
                "schemaVersion": 1,
                "appVersion": "5.6.2",
                "exportedAt": "2026-12-20T21:30:00Z",
                "checksum": cs,
                "settings": dict(self.settings),
            }
            if val.get("path"):
                Path(val["path"]).write_text(json.dumps(bundle, ensure_ascii=False, indent=2) + "\n", encoding="utf-8")
            return {
                "success": True,
                "schemaVersion": 1,
                "appVersion": "5.6.2",
                "exportedAt": bundle["exportedAt"],
                "checksum": cs,
                "strippedCount": 0,
                "backup": bundle,
            }
        if command == "importConfigBackup":
            raw_bytes: bytes
            if val.get("path"):
                raw_bytes = Path(val["path"]).read_bytes()
            else:
                raw_bytes = str(val.get("json", "")).encode("utf-8")
            if raw_bytes.startswith(b"\xef\xbb\xbf"):
                raw_bytes = raw_bytes[3:]
            try:
                parsed = json.loads(raw_bytes.decode("utf-8"))
            except json.JSONDecodeError:
                return {"success": False, "errorCode": "INVALID_JSON"}
            if not isinstance(parsed, dict):
                return {"success": False, "errorCode": "ROOT_NOT_OBJECT"}
            sv = parsed.get("schemaVersion")
            if not isinstance(sv, int) or sv > 1:
                return {"success": False, "errorCode": "UNSUPPORTED_SCHEMA_VERSION"}
            s = parsed.get("settings")
            if not isinstance(s, dict):
                return {"success": False, "errorCode": "MISSING_SETTINGS"}
            expected = vcb.compute_payload_checksum(s, parsed.get("preferences"))
            if str(parsed.get("checksum", "")).lower() != expected:
                return {"success": False, "errorCode": "CHECKSUM_MISMATCH"}

            # 留存回滚点并归一化写入
            rollback = self.data_dir / "backups" / "auto-backup-test.json"
            rollback.parent.mkdir(parents=True, exist_ok=True)
            rollback.write_text("{}", encoding="utf-8")

            merged = {
                "Language": "zh-CN",
                "CompactWidth": 260,
                "FontSize": 14,
                "SettingsTheme": "System",
                "TaskbarPosition": 0,
                "TaskbarWidth": 340,
                "CapsuleCornerRadius": 21,
                "TaskbarStyle": "Transparent",
                "HiddenDisplay": "Strip",
            }
            merged.update(s)
            merged["CompactWidth"] = max(180, min(420, merged["CompactWidth"]))
            merged["FontSize"] = max(10, min(28, merged["FontSize"]))
            merged["TaskbarPosition"] = max(0, min(100, merged["TaskbarPosition"]))
            merged["TaskbarWidth"] = max(220, min(640, merged["TaskbarWidth"]))
            r = merged["CapsuleCornerRadius"]
            merged["CapsuleCornerRadius"] = 21 if r <= 0 else max(8, min(32, r))
            if merged["TaskbarStyle"] not in ("Transparent", "Pill"):
                merged["TaskbarStyle"] = "Transparent"
            if merged["HiddenDisplay"] not in ("None", "Strip", "Mini"):
                merged["HiddenDisplay"] = "Strip"
            self.settings = merged
            self._save()
            self.generation += 1
            return {
                "success": True,
                "reloaded": True,
                "language": self.settings["Language"],
                "rollbackPath": str(rollback),
                "stateGeneration": self.generation,
            }
        if command == "factoryResetConfig":
            if not val.get("confirmed"):
                return {"success": False, "errorCode": "CONFIRMATION_REQUIRED"}
            rollback = self.data_dir / "backups" / "auto-backup-reset.json"
            rollback.parent.mkdir(parents=True, exist_ok=True)
            rollback.write_text("{}", encoding="utf-8")
            self.settings = {
                "Language": "zh-CN",
                "CompactWidth": 260,
                "FontSize": 14,
                "SettingsTheme": "System",
                "TaskbarPosition": 0,
                "TaskbarWidth": 340,
                "CapsuleCornerRadius": 21,
                "TaskbarStyle": "Transparent",
                "HiddenDisplay": "Strip",
            }
            self._save()
            self.generation += 1
            return {
                "success": True,
                "reset": True,
                "language": "zh-CN",
                "rollbackPath": str(rollback),
                "stateGeneration": self.generation,
            }
        return {"success": False, "errorCode": "UNKNOWN_COMMAND"}


class TestVerifyConfigBackupE2E(unittest.TestCase):
    def test_three_state_scenarios(self) -> None:
        with tempfile.TemporaryDirectory() as tmp:
            data_dir = Path(tmp) / "Data"
            data_dir.mkdir(parents=True, exist_ok=True)
            server = MockBackupPipeServer(data_dir)

            r_clean = vcb.verify_clean_install_scenario(server, data_dir)
            self.assertTrue(r_clean.passed, r_clean.checks)

            r_upgrade = vcb.verify_upgrade_legacy_scenario(server, data_dir)
            self.assertTrue(r_upgrade.passed, r_upgrade.checks)

            r_corrupted = vcb.verify_corrupted_scenario(server, data_dir)
            self.assertTrue(r_corrupted.passed, r_corrupted.checks)


if __name__ == "__main__":
    unittest.main()
