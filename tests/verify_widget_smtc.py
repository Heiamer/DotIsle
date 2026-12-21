"""[Category B · 已退役历史脚本] 原 Rust `verify_smtc.exe` 桌面微件媒体验证脚本已彻底失效并退役。

失效原因：
- 强依赖随旧 Rust 工程一起删除的外部发布器 `verify_smtc.exe`、已移除的 `debugSnapshot`
  IPC 命令、已移除的状态字段 `desktopWidgetError` 以及 Pillow 截屏差分。

现行自动化门禁替代覆盖（每 PR `full-e2e-gate`）：
- `tests/verify_unified_center.py` (`legacy-verify-unified-center`)
- `tests/verify_center_tray_lifecycle.py` (`legacy-verify-center-tray-lifecycle`)
- `tests/qa_full_e2e_gate.py`
"""

from __future__ import annotations

if __name__ == "__main__":
    raise SystemExit(
        "tests/verify_widget_smtc.py 已退役（Category B）：请使用 full-e2e-gate 中的 "
        "legacy-verify-unified-center / legacy-verify-center-tray-lifecycle。"
    )
