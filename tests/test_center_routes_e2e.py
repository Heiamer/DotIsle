"""控制中心 11 主页面与 19 路由 E2E 门禁的契约、死窗像素分析与 panic 扫描单元测试。"""

from __future__ import annotations

import re
import tempfile
import unittest
from pathlib import Path

from tests import verify_center_routes_e2e as center_e2e

ROOT = Path(__file__).resolve().parents[1]
ROOT_GO = ROOT / "Go" / "settings-center" / "ui" / "root.go"
PENDING_PAGE_GO = ROOT / "Go" / "settings-center" / "localapi" / "pending_page.go"
CI_WORKFLOW = ROOT / ".github" / "workflows" / "ci.yml"
CI_TEMPLATE = ROOT / "tools" / "ci-templates" / "ci.yml"


class CenterRoutesContractAndDetectorTests(unittest.TestCase):
    def test_pages60_and_pending_page_routes_match_go_sources_100_percent(self):
        root_text = ROOT_GO.read_text(encoding="utf-8")
        pages_match = re.search(
            r"var\s+Pages60\s*=\s*\[\]string\{([^}]+)\}", root_text
        )
        self.assertIsNotNone(pages_match, "未在 Go/settings-center/ui/root.go 找到 Pages60")
        go_pages = tuple(re.findall(r'"([^"]+)"', pages_match.group(1)))
        self.assertEqual(len(go_pages), 11)
        self.assertEqual(center_e2e.PAGES60_MAIN_PAGES, go_pages)
        self.assertEqual(set(center_e2e.MAIN_PAGE_TO_ROUTE.keys()), set(go_pages))

        pending_text = PENDING_PAGE_GO.read_text(encoding="utf-8")
        canonical_routes = re.findall(r'PendingPage\w+\s*=\s*"([^"]+)"', pending_text)
        self.assertEqual(len(canonical_routes), 18)
        expected_19 = set(canonical_routes) | {"timers"}
        self.assertEqual(len(center_e2e.PENDING_PAGE_ROUTES), 19)
        self.assertEqual(set(center_e2e.PENDING_PAGE_ROUTES), expected_19)

        plan = center_e2e.build_route_plan()
        self.assertEqual(len(plan), 19)
        covered_pages = {p for item in plan for p in item["main_pages"]}
        self.assertEqual(covered_pages, set(go_pages))

    def test_analyze_bgra_frame_rejects_black_blank_and_accepts_rendered_ui(self):
        width, height = 64, 64
        # 全黑帧必须判定为死窗
        all_black = bytes([0, 0, 0, 255] * (width * height))
        res_black = center_e2e.analyze_bgra_frame(all_black, width, height)
        self.assertFalse(res_black["passed"])

        # 全透明帧必须判定为死窗
        all_transparent = bytes([0, 0, 0, 0] * (width * height))
        res_trans = center_e2e.analyze_bgra_frame(all_transparent, width, height)
        self.assertFalse(res_trans["passed"])

        # 单一纯色无内容帧必须判定为死窗
        solid_gray = bytes([180, 180, 180, 255] * (width * height))
        res_solid = center_e2e.analyze_bgra_frame(solid_gray, width, height)
        self.assertFalse(res_solid["passed"])

        # 含多色块 UI 元素的正常渲染帧必须通过
        half = (width * height) // 2
        rendered_ui = bytes([245, 245, 248, 255] * half + [42, 118, 210, 255] * half)
        res_ok = center_e2e.analyze_bgra_frame(rendered_ui, width, height)
        self.assertTrue(res_ok["passed"])
        self.assertGreaterEqual(res_ok["distinct_color_buckets"], 2)

    def test_scan_logs_for_panic_detects_go_crash_and_accepts_clean_logs(self):
        with tempfile.TemporaryDirectory() as tmp:
            clean_log = Path(tmp) / "center.log"
            clean_log.write_text("2026-12-29 INFO center started ok\n", encoding="utf-8")
            self.assertEqual(center_e2e.scan_logs_for_panic([clean_log]), [])

            crash_log = Path(tmp) / "crash.log"
            crash_log.write_text(
                "2026-12-29 INFO navigating\npanic: runtime error: invalid memory address\n",
                encoding="utf-8",
            )
            hits = center_e2e.scan_logs_for_panic([crash_log])
            self.assertEqual(len(hits), 1)
            self.assertIn("panic:", hits[0])

    def test_ci_workflow_and_template_wire_center_routes_e2e_gate(self):
        ci_text = CI_WORKFLOW.read_text(encoding="utf-8")
        tpl_text = CI_TEMPLATE.read_text(encoding="utf-8")
        self.assertEqual(ci_text, tpl_text)
        self.assertIn("tests/verify_center_routes_e2e.py", ci_text)
        self.assertIn("validation/verify-center-routes-report.json", ci_text)


if __name__ == "__main__":
    unittest.main()
