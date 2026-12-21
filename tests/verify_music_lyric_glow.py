"""[Category B · 已退役历史脚本] 原 Rust `testCompactFrame`/`debugSnapshot` 歌词发光脚本已彻底失效并退役。

失效原因：
- 强依赖已移除的 `testCompactFrame` / `debugSnapshot` IPC 命令、`LYRICISLAND_FONT_PROBE`
  环境变量以及 Pillow 帧差像素比对。

现行自动化门禁替代覆盖（每 PR `full-e2e-gate`）：
- `tests/verify_visual_regressions.py` (`legacy-verify-visual-regressions`)
- `tests/verify_progress_preview.py` (`legacy-verify-progress-preview`)
"""

from __future__ import annotations

if __name__ == "__main__":
    raise SystemExit(
        "tests/verify_music_lyric_glow.py 已退役（Category B）：请使用 full-e2e-gate 中的 "
        "legacy-verify-visual-regressions 与 legacy-verify-progress-preview。"
    )
