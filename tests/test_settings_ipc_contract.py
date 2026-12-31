"""Go/C++ 跨语言 settings 默认值、范围校验与 IPC 契约一致性自动化测试。"""

from __future__ import annotations

import json
import re
import unittest
from pathlib import Path

REPO_ROOT = Path(__file__).resolve().parent.parent
CPP_MERGE_H = REPO_ROOT / "Cpp" / "island-core" / "src" / "settings_merge.h"
CPP_MODEL_CPP = REPO_ROOT / "Cpp" / "island-core" / "src" / "model.cpp"
CPP_SETTINGS_CPP = REPO_ROOT / "Cpp" / "island-core" / "src" / "settings.cpp"
CPP_UPDATER_H = REPO_ROOT / "Cpp" / "island-core" / "src" / "updater.h"
CPP_UPDATER_CPP = REPO_ROOT / "Cpp" / "island-core" / "src" / "updater.cpp"
GO_BACKUP_GO = REPO_ROOT / "Go" / "settings-center" / "prefs" / "backup_migration.go"
GO_COMMANDS_GO = REPO_ROOT / "Go" / "settings-center" / "localapi" / "commands.go"
GO_UI_DIR = REPO_ROOT / "Go" / "settings-center" / "ui"


def load_cpp_canonical_defaults() -> dict[str, object]:
    text = CPP_MERGE_H.read_text(encoding="utf-8")
    match = re.search(r'canonicalCoreDefaultsJson\(\).*?return R"\((.*?)\)";', text, re.DOTALL)
    if not match:
        raise AssertionError("无法在 settings_merge.h 中找到 canonicalCoreDefaultsJson()")
    return json.loads(match.group(1))


def load_go_canonical_defaults() -> dict[str, object]:
    text = GO_BACKUP_GO.read_text(encoding="utf-8")
    match = re.search(r"const coreDefaultsJSON = `(.*?)`", text, re.DOTALL)
    if not match:
        raise AssertionError("无法在 backup_migration.go 中找到 coreDefaultsJSON")
    return json.loads(match.group(1))


def flatten_canonical_defaults(canonical: dict[str, object]) -> dict[str, object]:
    flat = dict(canonical)
    motion = canonical.get("Motion")
    if isinstance(motion, dict):
        for k in ("Radius", "Duration", "CollapseDuration", "Gap"):
            if k in motion:
                flat[f"Motion{k}"] = motion[k]
        spring = motion.get("Spring")
        if isinstance(spring, dict):
            for k in ("Stiffness", "Damping", "Mass"):
                if k in spring:
                    flat[f"Spring{k}"] = spring[k]
    return flat


class SettingsAndIpcContractTests(unittest.TestCase):
    def test_cpp_and_go_canonical_defaults_100_percent_identical(self) -> None:
        cpp_defaults = load_cpp_canonical_defaults()
        go_defaults = load_go_canonical_defaults()
        self.assertGreaterEqual(len(cpp_defaults), 148)
        self.assertEqual(set(cpp_defaults.keys()), set(go_defaults.keys()))
        mismatches = [
            (k, cpp_defaults[k], go_defaults[k])
            for k in sorted(cpp_defaults)
            if cpp_defaults[k] != go_defaults[k]
        ]
        self.assertEqual(mismatches, [], f"C++/Go canonical 默认值存在漂移: {mismatches}")

        # Verify Motion.Gap is present in both
        self.assertEqual(cpp_defaults["Motion"]["Gap"], 8)
        self.assertEqual(go_defaults["Motion"]["Gap"], 8)

    def test_go_ui_defaults_match_cpp_canonical_defaults(self) -> None:
        flat_cpp = flatten_canonical_defaults(load_cpp_canonical_defaults())
        mismatches: list[tuple[str, str, str, object, object]] = []

        for path in sorted(GO_UI_DIR.glob("*.go")):
            if path.name.endswith("_test.go"):
                continue
            txt = path.read_text(encoding="utf-8")

            for m in re.finditer(
                r'islandColorRow\([^,]+,[^,]+,[^,]+,[^,]+,[^,]+,\s*"[^"]*",\s*"([^"]+)",\s*"([^"]*)"\)',
                txt,
            ):
                k, v = m.group(1), m.group(2)
                if k in flat_cpp and flat_cpp[k] != v:
                    mismatches.append((path.name, "islandColorRow", k, flat_cpp[k], v))

            for m in re.finditer(
                r'\{\s*"[^"]*"\s*,\s*"[^"]*"\s*,\s*"([A-Z][A-Za-z0-9_]+)"\s*,\s*(true|false)\s*\}',
                txt,
                re.DOTALL,
            ):
                k, v = m.group(1), m.group(2) == "true"
                if k in flat_cpp and flat_cpp[k] != v:
                    mismatches.append((path.name, "toggleRow", k, flat_cpp[k], v))

            for m in re.finditer(r'islandBool\("([^"]+)",\s*(true|false)\)', txt):
                k, v = m.group(1), m.group(2) == "true"
                if k in flat_cpp and flat_cpp[k] != v:
                    mismatches.append((path.name, "islandBool", k, flat_cpp[k], v))

            for m in re.finditer(r'islandFloat\("([^"]+)",\s*([-0-9.]+)\)', txt):
                k, v = m.group(1), float(m.group(2))
                if k in flat_cpp and isinstance(flat_cpp[k], (int, float)) and abs(float(flat_cpp[k]) - v) > 1e-9:
                    mismatches.append((path.name, "islandFloat", k, flat_cpp[k], v))

            for m in re.finditer(
                r'islandRange\([^,]+,[^,]+,[^,]+,[^,]+,[^,]+,\s*"[^"]*",\s*"([^"]+)",\s*([-0-9.]+),\s*([-0-9.]+),\s*([-0-9.]+)',
                txt,
            ):
                k, v = m.group(1), float(m.group(2))
                if k in flat_cpp and isinstance(flat_cpp[k], (int, float)) and abs(float(flat_cpp[k]) - v) > 1e-9:
                    mismatches.append((path.name, "islandRange", k, flat_cpp[k], v))

        self.assertEqual(mismatches, [], f"Go UI 默认值与 C++ canonical 默认值不一致: {mismatches}")

    def test_numeric_bounds_and_motion_gap_aligned(self) -> None:
        pages_island = (GO_UI_DIR / "pages_island.go").read_text(encoding="utf-8")
        settings_sync = (REPO_ROOT / "Go" / "settings-center" / "prefs" / "settings_sync.go").read_text(encoding="utf-8")
        model_cpp = CPP_MODEL_CPP.read_text(encoding="utf-8")

        # CapsuleCornerRadius: 21, [8, 32]（Go UI 通过 prefs.CanonicalNumericBounds 单一真相源绑定）
        self.assertRegex(
            settings_sync,
            r'"CapsuleCornerRadius"\s*:\s*\{Min:\s*8,\s*Max:\s*32,\s*Fallback:\s*21\}',
        )
        self.assertIn('capRadius := prefs.CanonicalNumericBounds["CapsuleCornerRadius"]', pages_island)
        self.assertIn('"CapsuleCornerRadius", capRadius.Fallback, capRadius.Min, capRadius.Max', pages_island)
        self.assertIn('L"CapsuleCornerRadius"', model_cpp)
        self.assertIn("data.GetNumber()>=8 && data.GetNumber()<=32", model_cpp)

        # MotionGap: accepted in C++ configure() and bound to prefs.CanonicalMotionBounds in Go UI
        self.assertRegex(
            settings_sync,
            r'"Gap"\s*:\s*\{Min:\s*0,\s*Max:\s*24,\s*Fallback:\s*8\}',
        )
        self.assertIn('motionGap := prefs.CanonicalMotionBounds["Gap"]', pages_island)
        self.assertIn('"MotionGap", motionGap.Fallback, motionGap.Min, motionGap.Max', pages_island)
        self.assertIn('{L"MotionGap",0,24}', model_cpp)

        # SpringMass: fractional step commit helper used in islandRange
        self.assertIn("islandRangeCommitValue(min, max, f)", pages_island)

        # OffsetMilliseconds: [-10000, 10000] aligned across settings_merge, prefs, and model.cpp
        self.assertIn("std::abs(data.GetNumber())<=10000", model_cpp)

    def test_history_open_sends_structured_object_in_both_views(self) -> None:
        notif_go = (GO_UI_DIR / "pages_notifications.go").read_text(encoding="utf-8")
        home_go = (GO_UI_DIR / "pages_home_cards.go").read_text(encoding="utf-8")
        model_cpp = CPP_MODEL_CPP.read_text(encoding="utf-8")

        self.assertNotIn('a.command("historyOpen", e.ID)', notif_go)
        self.assertNotIn('a.command("historyOpen", id)', home_go)
        self.assertIn('a.command("historyOpen", historyOpenPayload(e.ID, e.SourceID))', notif_go)
        self.assertIn('a.command("historyOpen", historyOpenPayload(id, sourceID))', home_go)
        # C++ supports both structured object and backward-compatible bare string
        self.assertIn('payload.ValueType()==JsonValueType::String', model_cpp)

    def test_update_unskip_contract_aligned_end_to_end(self) -> None:
        model_cpp = CPP_MODEL_CPP.read_text(encoding="utf-8")
        updater_h = CPP_UPDATER_H.read_text(encoding="utf-8")
        updater_cpp = CPP_UPDATER_CPP.read_text(encoding="utf-8")
        commands_go = GO_COMMANDS_GO.read_text(encoding="utf-8")

        self.assertIn('command==L"updateUnskip"', model_cpp)
        self.assertIn("bool unskip();", updater_h)
        self.assertIn("bool UpdaterService::unskip()", updater_cpp)
        self.assertIn('"updateUnskip"', commands_go)

    def test_named_pipe_framing_and_acl_preserved(self) -> None:
        settings_cpp = CPP_SETTINGS_CPP.read_text(encoding="utf-8")
        self.assertIn('#include "pipe_framing.h"', settings_cpp)
        self.assertIn('#include "pipe_security_win32.h"', settings_cpp)
        self.assertIn("pipe_framing::writeAllChunks", settings_cpp)
        self.assertIn("pipe_framing::PipeRequestFrameReader", settings_cpp)
        self.assertIn("pipe_framing::oversizedRequestErrorJson()", settings_cpp)

    def test_clipboard_image_path_and_backup_export_options_contract(self) -> None:
        clip_core_h = (REPO_ROOT / "Cpp" / "island-core" / "src" / "clipboard_history_core.h").read_text(encoding="utf-8")
        clip_h = (REPO_ROOT / "Cpp" / "island-core" / "src" / "clipboard_history.h").read_text(encoding="utf-8")
        clip_cpp = (REPO_ROOT / "Cpp" / "island-core" / "src" / "clipboard_history.cpp").read_text(encoding="utf-8")
        backup_h = (REPO_ROOT / "Cpp" / "island-core" / "src" / "config_backup.h").read_text(encoding="utf-8")
        model_cpp = CPP_MODEL_CPP.read_text(encoding="utf-8")
        settings_cpp = CPP_SETTINGS_CPP.read_text(encoding="utf-8")

        self.assertIn("sanitizeClipboardImagePathWide", clip_core_h)
        self.assertIn("Text imagePath;", clip_h)
        self.assertIn('#include "clipboard_history_core.h"', clip_cpp)
        self.assertIn("sanitizeClipboardImagePathWide", clip_cpp)
        self.assertIn("inline ExportOptions resolveExportOptions(", backup_h)
        self.assertIn("backup::resolveExportOptions(", model_cpp)
        self.assertIn("backup::resolveExportOptions(", settings_cpp)

    def test_history_open_and_updater_skipped_version_persistence_contract(self) -> None:
        pipe_h = (REPO_ROOT / "Cpp" / "island-core" / "src" / "pipe_framing.h").read_text(encoding="utf-8")
        updater_core_h = (REPO_ROOT / "Cpp" / "island-core" / "src" / "updater_core.h").read_text(encoding="utf-8")
        updater_h = CPP_UPDATER_H.read_text(encoding="utf-8")
        updater_cpp = CPP_UPDATER_CPP.read_text(encoding="utf-8")
        model_cpp = CPP_MODEL_CPP.read_text(encoding="utf-8")

        self.assertIn("std::string appId", pipe_h)
        self.assertIn("trimAsciiWhitespace", pipe_h)
        self.assertIn("pipe_framing::resolveHistoryOpenSource(", model_cpp)

        self.assertIn("updater_state.json", updater_core_h)
        self.assertIn("loadPersistedUpdaterState", updater_core_h)
        self.assertIn("savePersistedUpdaterState", updater_core_h)
        self.assertIn("bool reloadPersistedState();", updater_h)
        self.assertIn("updater_core::loadPersistedUpdaterState", updater_cpp)
        self.assertIn("updater_core::savePersistedUpdaterState", updater_cpp)
        self.assertIn("updater.reloadPersistedState();", model_cpp)

    def test_widget_deck_apply_cross_language_contract(self) -> None:
        widget_studio_go = (GO_UI_DIR / "widget_studio.go").read_text(encoding="utf-8")
        commands_go = GO_COMMANDS_GO.read_text(encoding="utf-8")
        model_cpp = CPP_MODEL_CPP.read_text(encoding="utf-8")
        deck_core_h = (REPO_ROOT / "Cpp" / "island-core" / "src" / "widget_deck_apply_core.h").read_text(
            encoding="utf-8"
        )
        py_sdk = (REPO_ROOT / "sdk" / "python" / "dotisle" / "__init__.py").read_text(encoding="utf-8")
        ps_sdk = (REPO_ROOT / "sdk" / "powershell" / "DotIsle" / "DotIsle.psm1").read_text(encoding="utf-8-sig")

        # 1. Go applyWidgetDeck must send canonical "mode" ("replace" | "append"), "widgets", optional "glass",
        #    and must NOT send legacy boolean "replace": replace.
        m_apply = re.search(
            r"func\s+\(a\s+\*App\)\s+applyWidgetDeck\([^)]*\)\s*\{(.*?)^}",
            widget_studio_go,
            re.DOTALL | re.MULTILINE,
        )
        self.assertIsNotNone(m_apply, "无法在 widget_studio.go 中定位 applyWidgetDeck")
        apply_body = m_apply.group(1)
        self.assertIn('"widgetDeckApply"', apply_body)
        self.assertIn('"mode":', apply_body)
        self.assertIn('"replace"', apply_body)
        self.assertIn('"append"', apply_body)
        self.assertIn('"widgets":', apply_body)
        self.assertIn('payload["glass"]', apply_body)
        self.assertNotRegex(apply_body, r'"replace"\s*:\s*replace')

        # 2. C++ model.cpp must read L"mode", defensively support L"replace", L"widgets", L"glass",
        #    and delegate mode resolution & batch validation to widget_deck_apply_core.h.
        m_cpp = re.search(
            r'command==L"widgetDeckApply"\)\s*\{(.*?)\}\s*else if\s*\(command==L"widgetPeekToggle"\)',
            model_cpp,
            re.DOTALL,
        )
        self.assertIsNotNone(m_cpp, "无法在 model.cpp 中定位 widgetDeckApply 分支")
        cpp_body = m_cpp.group(1)
        self.assertIn('L"mode"', cpp_body)
        self.assertIn('L"replace"', cpp_body)
        self.assertIn('L"widgets"', cpp_body)
        self.assertIn('L"glass"', cpp_body)
        self.assertIn("widget_deck::resolveDeckApplyMode(", cpp_body)
        self.assertIn("widget_deck::validateDeckApplyBatch(", cpp_body)
        self.assertIn("resolveDeckApplyMode(", deck_core_h)

        # 3. LocalAPI whitelist and Python / PowerShell SDKs are aligned on widgetDeckApply + mode contract.
        self.assertIn('"widgetDeckApply"', commands_go)
        self.assertIn('"widgetDeckApply"', py_sdk)
        self.assertIn("def widget_deck_apply(", py_sdk)
        self.assertIn("'widgetDeckApply'", ps_sdk)
        self.assertIn("function DotIsle-ApplyWidgetDeck", ps_sdk)


if __name__ == "__main__":
    unittest.main()
