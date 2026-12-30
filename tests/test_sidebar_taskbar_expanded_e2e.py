"""跨平台单元测试：验证侧边栏/任务栏展开卡片 E2E 校验脚本的配置互斥与几何/HRGN 断言。"""

from __future__ import annotations

import unittest

from tests.verify_sidebar_taskbar_expanded_e2e import (
    WindowBounds,
    build_dock_test_config,
    main,
    validate_region_covers_card,
    validate_window_within_bounds,
)


class SidebarTaskbarExpandedE2ETests(unittest.TestCase):
    def test_config_mutual_exclusion(self) -> None:
        side = build_dock_test_config("Side", side_edge="Right", music_card_mode="LyricsOnly")
        self.assertEqual(side["dockMode"], "Side")
        self.assertFalse(side["TaskbarModeEnabled"])
        self.assertEqual(side["sideDock"]["edge"], "Right")
        self.assertEqual(side["MusicCardMode"], "LyricsOnly")

        tb = build_dock_test_config("Taskbar", music_card_mode="PlayerOnly", expand_trigger="Hover")
        self.assertEqual(tb["dockMode"], "Taskbar")
        self.assertTrue(tb["TaskbarModeEnabled"])
        self.assertEqual(tb["taskbar"]["expandTrigger"], "Hover")

        top = build_dock_test_config("Top")
        self.assertEqual(top["dockMode"], "Top")
        self.assertFalse(top["TaskbarModeEnabled"])

    def test_window_bounds_validation_catches_overflow(self) -> None:
        work = WindowBounds(0, 0, 1080, 1880)
        self.assertEqual(validate_window_within_bounds(WindowBounds(0, 100, 1080, 1020), work), [])
        overflow = validate_window_within_bounds(WindowBounds(0, 100, 1192, 1020), work)
        self.assertTrue(any("overflows container right" in msg for msg in overflow))

    def test_region_covers_expanded_card_catches_stale_hrgn(self) -> None:
        stale_timer_rgn = WindowBounds(156, 132, 564, 304)  # 408x172
        errors = validate_region_covers_card(stale_timer_rgn, 560, 192)
        self.assertEqual(len(errors), 2)

        refreshed_music_rgn = WindowBounds(78, 108, 642, 304)  # 564x196
        self.assertEqual(validate_region_covers_card(refreshed_music_rgn, 560, 192), [])

    def test_self_check_cli(self) -> None:
        self.assertEqual(main(["--self-check"]), 0)


if __name__ == "__main__":
    unittest.main()
