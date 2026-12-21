import json
import re
import unittest
from pathlib import Path

REPO_ROOT = Path(__file__).resolve().parent.parent
LOCALES_DIR = REPO_ROOT / "Assets" / "Locales"

# Guard against accidental printf-like sequences (e.g. "% u", "% le")
BAD_PRINTF_RE = re.compile(r"%\s+[a-zA-Z]")


class TestAiLocalesParity(unittest.TestCase):
    def test_zh_and_en_locales_exist_and_match_keys(self) -> None:
        zh_path = LOCALES_DIR / "zh-CN.json"
        en_path = LOCALES_DIR / "en-US.json"
        self.assertTrue(zh_path.is_file(), f"Missing {zh_path}")
        self.assertTrue(en_path.is_file(), f"Missing {en_path}")

        zh = json.loads(zh_path.read_text(encoding="utf-8"))
        en = json.loads(en_path.read_text(encoding="utf-8"))

        self.assertIsInstance(zh, dict)
        self.assertIsInstance(en, dict)
        self.assertEqual(set(zh.keys()), set(en.keys()), "zh-CN and en-US locale keys must match 100%")
        self.assertGreaterEqual(len(zh), 20)

        for key, zh_val in zh.items():
            en_val = en[key]
            self.assertIsInstance(zh_val, str)
            self.assertIsInstance(en_val, str)
            self.assertTrue(zh_val.strip(), f"Empty zh-CN value for {key}")
            self.assertTrue(en_val.strip(), f"Empty en-US value for {key}")
            self.assertNotEqual(zh_val, key, f"Raw key leaked in zh-CN: {key}")
            self.assertNotEqual(en_val, key, f"Raw key leaked in en-US: {key}")
            self.assertIsNone(BAD_PRINTF_RE.search(zh_val), f"Suspicious printf pattern in zh-CN[{key}]: {zh_val}")
            self.assertIsNone(BAD_PRINTF_RE.search(en_val), f"Suspicious printf pattern in en-US[{key}]: {en_val}")


if __name__ == "__main__":
    unittest.main()
