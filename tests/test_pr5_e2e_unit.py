#!/usr/bin/env python3
"""PR 5 进程级 E2E 校验逻辑与双语词条完整性单元测试。"""

from __future__ import annotations

import json
import sys
import tempfile
import unittest
from pathlib import Path
from typing import Any

REPO_ROOT = Path(__file__).resolve().parent.parent
sys.path.insert(0, str(REPO_ROOT / "tests"))

import qa_pr5_multimonitor_plugins_e2e as pr5_e2e
from qa_process_e2e import CORRUPTED_SETTINGS_BYTES, sha256_file


class InMemoryPipeTransport:
    """测试双端协议断言逻辑的内存管道模拟器（仅用于单元测试断言路径）。"""

    def __init__(self, *, corrupted: bool = False, legacy: bool = False) -> None:
        self.corrupted = corrupted
        self.settings: dict[str, Any] = {
            "SettingsTheme": "Dark" if legacy else "System",
            "MultiMonitor": {
                "enabled": False,
                "routingMode": "Mirror",
                "perMonitorFullscreenHide": True,
                "enabledDisplays": [],
            },
            "PluginCards": {
                "enabled": True,
                "directory": "",
                "maxCards": 8,
                "refreshIntervalMs": 2000,
            },
        }
        self.plugin_cards: dict[str, Any] = {
            "enabled": True,
            "directory": "",
            "validPlugins": 0,
            "rejectedPlugins": 0,
            "cards": [],
            "diagnostics": [],
        }

    def request(self, command: str, value: Any = None, timeout_s: float = 8.0) -> dict[str, Any]:
        _ = timeout_s
        if command == "state":
            resp: dict[str, Any] = {
                "success": True,
                "settings": self.settings,
                "pluginCards": self.plugin_cards,
            }
            if self.corrupted:
                resp["error"] = "settings.json 读取失败，原文件已保留"
            return resp
        if command == "update":
            if self.corrupted:
                return {"success": False, "message": "settings.json 损坏，拒绝写入"}
            key = value.get("key")
            data = value.get("value")
            if key == "MultiMonitor":
                if data.get("routingMode") not in ("Mirror", "PrimaryOnly", "ActiveMonitor"):
                    return {"success": False, "message": "多屏路由模式无效"}
                self.settings["MultiMonitor"] = data
                return {"success": True}
            if key == "PluginCards":
                directory = str(data.get("directory", ""))
                if ".." in directory:
                    return {"success": False, "message": "插件卡片目录路径不安全"}
                self.settings["PluginCards"] = data
                return {"success": True}
            return {"success": False}
        if command == "pluginCardsRefresh":
            self.plugin_cards = {
                "enabled": True,
                "validPlugins": 2,
                "rejectedPlugins": 2,
                "cards": [
                    {
                        "pluginId": "ci-status",
                        "title": "Build Gate",
                        "value": "GREEN",
                        "lines": ["CTest passed", "Go test passed"],
                    }
                ],
                "diagnostics": [
                    {"pluginId": "evil-traversal", "code": "UNSAFE_DATA_FILE"},
                    {"pluginId": "broken-json", "code": "MANIFEST_INVALID_JSON"},
                ],
            }
            return {"success": True, "pluginCards": self.plugin_cards}
        return {"success": True}


class TestPR5E2EAndLocales(unittest.TestCase):
    def test_clean_upgrade_corrupted_verifiers(self) -> None:
        with tempfile.TemporaryDirectory() as tmp:
            root = Path(tmp)
            clean_res = pr5_e2e.verify_pr5_clean_install(InMemoryPipeTransport(), root / "clean")
            self.assertTrue(clean_res.passed, msg=str(clean_res.checks))

            upgrade_res = pr5_e2e.verify_pr5_upgrade(InMemoryPipeTransport(legacy=True))
            self.assertTrue(upgrade_res.passed, msg=str(upgrade_res.checks))

            corrupted_file = root / "corrupted" / "settings.json"
            corrupted_file.parent.mkdir(parents=True, exist_ok=True)
            corrupted_file.write_bytes(CORRUPTED_SETTINGS_BYTES)
            orig_sha = sha256_file(corrupted_file)
            corrupted_res = pr5_e2e.verify_pr5_corrupted(
                InMemoryPipeTransport(corrupted=True), corrupted_file, orig_sha
            )
            self.assertTrue(corrupted_res.passed, msg=str(corrupted_res.checks))

    def test_bilingual_locale_files_aligned(self) -> None:
        zh = json.loads((REPO_ROOT / "Assets" / "Locales" / "zh-CN.json").read_text(encoding="utf-8"))
        en = json.loads((REPO_ROOT / "Assets" / "Locales" / "en-US.json").read_text(encoding="utf-8"))
        self.assertEqual(set(zh.keys()), set(en.keys()))
        self.assertGreaterEqual(len(zh), 20)
        for key in zh:
            self.assertTrue(zh[key].strip(), msg=f"empty zh-CN value for {key}")
            self.assertTrue(en[key].strip(), msg=f"empty en-US value for {key}")


if __name__ == "__main__":
    unittest.main()
