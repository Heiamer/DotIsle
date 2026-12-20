import hashlib
import json
import pathlib
import re
import subprocess
import sys
import unittest

REPO_ROOT = pathlib.Path(__file__).resolve().parent.parent
TOKENS_JSON = REPO_ROOT / "Go" / "settings-center" / "themes" / "tokens60.json"
TOKENS_HEADER = REPO_ROOT / "Cpp" / "island-core" / "include" / "tokens60.h"
GENERATOR = REPO_ROOT / "tools" / "generate_tokens60.py"
CRYSTAL_HLSL = REPO_ROOT / "Cpp" / "island-core" / "shaders" / "crystal.hlsl"
CRYSTAL_SHA256 = "2d0dc9b2387c940df35f32347c308656ce0d9f73c07cb6891137b86d896c82f3"


class DesignTokensUnificationTests(unittest.TestCase):
    def test_tokens60_header_in_sync(self) -> None:
        result = subprocess.run(
            [sys.executable, str(GENERATOR), "--check"],
            cwd=str(REPO_ROOT),
            capture_output=True,
            text=True,
            check=False,
        )
        self.assertEqual(
            result.returncode,
            0,
            msg=f"tokens60.h out of sync with tokens60.json:\n{result.stdout}\n{result.stderr}",
        )

    def test_tokens60_json_contract(self) -> None:
        data = json.loads(TOKENS_JSON.read_text(encoding="utf-8"))
        self.assertGreaterEqual(data["minFontSize60"], 12)
        font_stack = data["fonts"]["uiStack"]
        self.assertIn("Segoe UI Variable", font_stack)
        self.assertIn("Noto Sans SC", font_stack)
        self.assertNotIn("Microsoft YaHei UI", font_stack)

        required_color_keys = {
            "bgSidebar",
            "bgCanvas",
            "bgSurface",
            "bgInset",
            "bgControl",
            "bgControlSelected",
            "switchTrackOff",
            "textPrimary",
            "textSecondary",
            "textTertiary",
            "accent",
            "accentTextOn",
            "semFocus",
            "semWater",
            "semHealth",
            "semWarning",
            "semCritical",
            "semMusic",
        }
        for mode in ("light", "dark"):
            palette = data[mode]
            missing = required_color_keys - set(palette.keys())
            self.assertFalse(missing, msg=f"{mode} palette missing keys: {sorted(missing)}")

    def test_native_cpp_dialogs_use_tokens60_and_no_yahei(self) -> None:
        updater_src = (REPO_ROOT / "Cpp/island-core/src/updater_app.cpp").read_text(encoding="utf-8")
        self.assertIn('#include "tokens60.h"', updater_src, msg="updater_app.cpp missing tokens60.h include")
        self.assertIn("dotisle::tokens60::palette", updater_src, msg="updater_app.cpp not using Tokens60 palette")
        self.assertIn("resolveFontFamily", updater_src, msg="updater_app.cpp not using shared font fallback stack")
        self.assertIn("clampFontSize", updater_src, msg="updater_app.cpp not clamping font size")
        self.assertIn("isSystemLightTheme", updater_src, msg="updater_app.cpp missing system theme check")
        self.assertIn("pal.highContrast", updater_src, msg="updater_app.cpp missing High Contrast support")
        self.assertNotIn("Microsoft YaHei UI", updater_src, msg="updater_app.cpp still hardcodes Microsoft YaHei UI")
        hex_colors = re.findall(r"D2D1::ColorF\(\s*0x[0-9a-fA-F]+u?", updater_src)
        self.assertEqual(hex_colors, [], msg=f"updater_app.cpp still has hardcoded hex ColorF literals: {hex_colors}")

        consent_src = (REPO_ROOT / "Cpp/island-core/src/consent.cpp").read_text(encoding="utf-8")
        self.assertIn("isSystemLightTheme", consent_src, msg="consent.cpp missing system theme check")
        self.assertIn("DWMWA_USE_IMMERSIVE_DARK_MODE", consent_src, msg="consent.cpp missing immersive dark mode")
        self.assertNotIn("Microsoft YaHei UI", consent_src, msg="consent.cpp still hardcodes Microsoft YaHei UI")
        consent_hex = re.findall(r"D2D1::ColorF\(\s*0x[0-9a-fA-F]+u?", consent_src)
        self.assertEqual(consent_hex, [], msg=f"consent.cpp still has hardcoded hex ColorF literals: {consent_hex}")

    def test_crystal_hlsl_untouched(self) -> None:
        digest = hashlib.sha256(CRYSTAL_HLSL.read_bytes()).hexdigest()
        self.assertEqual(digest, CRYSTAL_SHA256)


if __name__ == "__main__":
    unittest.main()
