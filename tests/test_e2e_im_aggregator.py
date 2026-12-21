#!/usr/bin/env python3
"""tests/e2e_im_aggregator.py 跨平台单元测试。"""

from __future__ import annotations

import json
import sys
import tempfile
import unittest
from pathlib import Path
from typing import Any

REPO_ROOT = Path(__file__).resolve().parent.parent
TESTS_DIR = REPO_ROOT / "tests"
if str(TESTS_DIR) not in sys.path:
    sys.path.insert(0, str(TESTS_DIR))

import e2e_im_aggregator


class MockCleanImPipe:
    def __init__(self, settings_path: Path) -> None:
        self.settings_path = settings_path
        self.cfg: dict[str, Any] = {
            "enabled": True,
            "uiaReadBody": False,
            "wechat": True,
            "qq": True,
            "discord": True,
            "telegram": True,
            "dingtalk": True,
            "feishu": True,
            "wecom": True,
            "dedupeWindowSeconds": 8,
            "uiaTimeoutMs": 350,
        }
        self.conversations: list[dict[str, Any]] = []

    def _snapshot(self) -> dict[str, Any]:
        return {
            "settings": dict(self.cfg),
            "totalUnread": sum(int(c.get("unreadCount", 0)) for c in self.conversations),
            "uiaStatus": "uia_disabled" if not self.cfg["uiaReadBody"] else "uia_unavailable",
            "uiaReason": "UIA 正文读取已关闭" if not self.cfg["uiaReadBody"] else "UIA 接口或目标窗口不可用",
            "conversations": list(self.conversations),
        }

    def request(self, command: str, value: Any = None, timeout_s: float = 8.0) -> dict[str, Any]:
        if command == "state":
            return {"success": True, "version": "5.6.2", "imMessages": self._snapshot()}
        if command == "imConfigure" and isinstance(value, dict):
            self.cfg.update(value)
            self.settings_path.write_text(
                json.dumps({"ImAggregator": self.cfg}, ensure_ascii=False), encoding="utf-8"
            )
            return {"success": True, "imMessages": self._snapshot()}
        if command == "imRefresh":
            return {"success": True, "imMessages": self._snapshot()}
        if command == "imFocus":
            return {"success": False, "focused": False, "message": "未找到目标会话", "imMessages": self._snapshot()}
        if command == "imDismiss":
            self.conversations.clear()
            return {"success": True, "imMessages": self._snapshot()}
        return {"success": True}


class MockUpgradeImPipe:
    def request(self, command: str, value: Any = None, timeout_s: float = 8.0) -> dict[str, Any]:
        if command == "state":
            return {
                "success": True,
                "version": "5.6.2",
                "imMessages": {
                    "settings": {
                        "enabled": True,
                        "uiaReadBody": False,
                        "wechat": False,
                        "qq": True,
                        "discord": True,
                        "telegram": True,
                        "dingtalk": False,
                        "feishu": True,
                        "wecom": False,
                    },
                    "totalUnread": 0,
                    "uiaStatus": "uia_disabled",
                    "uiaReason": "UIA 正文读取已关闭",
                    "conversations": [],
                },
            }
        return {"success": True}


class MockCorruptedImPipe:
    def request(self, command: str, value: Any = None, timeout_s: float = 8.0) -> dict[str, Any]:
        if command == "state":
            return {
                "success": True,
                "version": "5.6.2",
                "error": "settings.json 读取失败，原文件已保留",
                "imMessages": {"settings": {"enabled": True, "uiaReadBody": False}, "conversations": []},
            }
        if command == "imConfigure":
            return {"success": False, "message": "设置文件异常，原文件已保留"}
        return {"success": True}


class E2eImAggregatorTests(unittest.TestCase):
    def test_isolated_env_and_pipe_prefix(self) -> None:
        pipe = e2e_im_aggregator.make_test_pipe_name("smoke")
        self.assertTrue(pipe.startswith(e2e_im_aggregator.TEST_PIPE_PREFIX))
        env = e2e_im_aggregator.build_isolated_env(Path("/tmp/dotisle-im"), pipe, base_env={})
        self.assertEqual(env["DOTISLE_POC_MEDIA"], "0")
        self.assertEqual(env["DOTISLE_TEST_STORE"], "1")
        self.assertEqual(env["LYRICISLAND_TEST_PIPE"], pipe)
        with self.assertRaises(ValueError):
            e2e_im_aggregator.build_isolated_env(Path("/tmp/dotisle-im"), "bad-pipe-name", base_env={})

    def test_clean_flow_contract(self) -> None:
        with tempfile.TemporaryDirectory() as tmp:
            settings_path = Path(tmp) / "settings.json"
            pipe = MockCleanImPipe(settings_path)
            e2e_im_aggregator.verify_clean_im_flow(pipe, settings_path)

    def test_upgrade_562_flow_contract(self) -> None:
        e2e_im_aggregator.verify_upgrade_562_flow(MockUpgradeImPipe())

    def test_corrupted_flow_preserves_bytes(self) -> None:
        with tempfile.TemporaryDirectory() as tmp:
            settings_path = Path(tmp) / "settings.json"
            settings_path.write_bytes(e2e_im_aggregator.CORRUPTED_SETTINGS_BYTES)
            expected_sha = e2e_im_aggregator.sha256_bytes(e2e_im_aggregator.CORRUPTED_SETTINGS_BYTES)
            e2e_im_aggregator.verify_corrupted_flow(MockCorruptedImPipe(), settings_path, expected_sha)

    def test_uia_honest_degradation_rejects_fabricated_body(self) -> None:
        fabricated = {
            "settings": {"enabled": True, "uiaReadBody": True},
            "uiaStatus": "uia_timeout",
            "conversations": [
                {
                    "id": "wechat:alice",
                    "uiaStatus": "uia_timeout",
                    "bodySource": "none",
                    "body": "FAKE_BODY_SHOULD_FAIL",
                }
            ],
        }
        with self.assertRaises(AssertionError):
            e2e_im_aggregator.verify_uia_honest_degradation(fabricated)


if __name__ == "__main__":
    unittest.main()
