"""[Category B · 已退役历史脚本] 原 `debugSnapshot` + `ImageGrab` 布局编辑器像素比对脚本已彻底失效并退役。

失效原因：
- 强依赖已移除的 `debugSnapshot` IPC 命令、`LYRICISLAND_FONT_PROBE`、`islandGeometry.card`
  旧结构以及 Pillow `ImageGrab.grab(window=hwnd)` 桌面截屏。

现行自动化门禁替代覆盖（每 PR `full-e2e-gate`）：
- `tests/verify_visual_regressions.py` (`legacy-verify-visual-regressions`)
- `tests/qa_windows_uia_e2e.py`（控制中心多路由实机 GUI 校验）
"""

from __future__ import annotations

if __name__ == "__main__":
    raise SystemExit(
        "tests/verify_layout_preview.py 已退役（Category B）：请使用 full-e2e-gate 中的 "
        "legacy-verify-visual-regressions 与 qa_windows_uia_e2e.py。"
    )
