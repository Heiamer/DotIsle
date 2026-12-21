import json
import sys
import tempfile
import unittest
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
if str(ROOT / "tests") not in sys.path:
    sys.path.insert(0, str(ROOT / "tests"))

import qa_pr4_shelf_clipboard_inbox_e2e as pr4_e2e  # noqa: E402
from qa_process_e2e import CORRUPTED_SETTINGS_BYTES, sha256_file  # noqa: E402


class FakePr4PipeClient:
    def __init__(self, *, corrupted: bool = False, upgraded: bool = False, data_dir: Path | None = None):
        self.corrupted = corrupted
        self.data_dir = data_dir
        self.settings = {
            "FileShelfMaxItems": 100 if upgraded else 24,
            "ClipboardMaxItems": 5 if upgraded else 50,
            "ClipboardMaxItemBytes": 1024 if upgraded else 65536,
            "NotificationInboxMaxItems": 10 if upgraded else 80,
        }
        self.shelf_items: list[dict] = []
        self.clip_items: list[dict] = []

    def request(self, command: str, value=None, timeout_s: float = 8.0) -> dict:
        _ = timeout_s
        value = value or {}
        if command == "state":
            return {
                "success": True,
                "settings": dict(self.settings),
                "fileShelf": {"count": len(self.shelf_items), "items": self.shelf_items},
                "clipboardHistory": {"count": len(self.clip_items), "items": self.clip_items},
                "notificationInbox": {"count": 0, "unreadCount": 0, "access": "off"},
            }
        if command == "shelfAdd":
            path = str(value.get("path", ""))
            if path.startswith("\\\\") or path.startswith("//"):
                return {"success": False, "error": "UNC blocked"}
            item_id = f"sh-{len(self.shelf_items) + 1}"
            self.shelf_items.append({"id": item_id, "path": path})
            return {"success": True, "id": item_id}
        if command == "clipboardCapture":
            if value.get("sensitive"):
                return {"success": True, "captured": False, "excludedForPrivacy": True}
            text = str(value.get("text", ""))
            for existing in self.clip_items:
                if existing["text"] == text:
                    return {"success": True, "captured": True, "duplicate": True, "id": existing["id"]}
            cid = f"cb-{len(self.clip_items) + 1}"
            self.clip_items.append({"id": cid, "text": text, "pinned": False})
            return {"success": True, "captured": True, "duplicate": False, "id": cid}
        if command == "clipboardPin":
            return {"success": True}
        if command == "inboxRefresh":
            return {"success": True, "notificationInbox": {"count": 0, "access": "off"}}
        if command == "update":
            if self.corrupted:
                return {"success": False, "error": "settings.json 读取失败，原文件已保留"}
            self.settings[value["key"]] = value["value"]
            if self.data_dir is not None:
                (self.data_dir / "settings.json").write_text(
                    json.dumps(self.settings, ensure_ascii=False, indent=2), encoding="utf-8"
                )
            return {"success": True}
        return {"success": True}


class Pr4E2eContractTests(unittest.TestCase):
    def test_clean_install_contract(self):
        with tempfile.TemporaryDirectory() as td:
            data_dir = Path(td) / "Data"
            data_dir.mkdir()
            sample = Path(td) / "demo.txt"
            sample.write_text("hello", encoding="utf-8")
            client = FakePr4PipeClient(data_dir=data_dir)
            details = pr4_e2e.verify_pr4_clean_install_contract(client, data_dir, sample)
            self.assertTrue(details["shelf_id"].startswith("sh-"))
            self.assertTrue(details["clip_id"].startswith("cb-"))

    def test_upgrade_bom_fixture_and_contract(self):
        raw = pr4_e2e.build_pr4_upgrade_settings_with_bom()
        self.assertTrue(raw.startswith(b"\xef\xbb\xbf"))
        parsed = json.loads(raw.decode("utf-8-sig"))
        self.assertEqual(parsed["FileShelfMaxItems"], 999)
        client = FakePr4PipeClient(upgraded=True)
        res = pr4_e2e.verify_pr4_upgrade_contract(client)
        self.assertEqual(res["normalized"]["FileShelfMaxItems"], 100)

    def test_corrupted_contract_preserves_bytes(self):
        with tempfile.TemporaryDirectory() as td:
            settings_file = Path(td) / "settings.json"
            settings_file.write_bytes(CORRUPTED_SETTINGS_BYTES)
            before = sha256_file(settings_file)
            client = FakePr4PipeClient(corrupted=True)
            res = pr4_e2e.verify_pr4_corrupted_contract(client, settings_file, before)
            self.assertEqual(res["before_sha256"], res["after_sha256"])

    def test_non_windows_fails_explicitly(self):
        if sys.platform == "win32":
            self.skipTest("non-Windows failure guard test")
        with self.assertRaises(RuntimeError):
            pr4_e2e.run_all(Path("/nonexistent/LyricIsland.exe"))

    def test_bilingual_locales_exist_and_match(self):
        zh_path = ROOT / "Assets" / "Locales" / "zh-CN.json"
        en_path = ROOT / "Assets" / "Locales" / "en-US.json"
        zh_bytes = zh_path.read_bytes()
        en_bytes = en_path.read_bytes()
        self.assertFalse(zh_bytes.startswith(b"\xef\xbb\xbf"))
        self.assertFalse(en_bytes.startswith(b"\xef\xbb\xbf"))
        zh = json.loads(zh_bytes.decode("utf-8"))
        en = json.loads(en_bytes.decode("utf-8"))
        self.assertEqual(set(zh.keys()), set(en.keys()))
        self.assertGreaterEqual(len(zh), 30)
        for k, v in zh.items():
            self.assertTrue(v.strip(), f"empty zh value for {k}")
            self.assertTrue(en[k].strip(), f"empty en value for {k}")


if __name__ == "__main__":
    unittest.main()
