"""[Category B · 已退役历史脚本] 原 v5.1.1 专项热修验证脚本已彻底失效并退役。

失效原因：
- 强依赖已废弃的 v5.1.1 版本标记、已移除的状态字段 `moduleReady`、外部编译的
  `DotIsle-browser-fixture.exe`、Pillow 以及公网天气接口。

现行自动化门禁替代覆盖（每 PR `full-e2e-gate`）：
- `tests/verify_unified_center.py` (`legacy-verify-unified-center`)
- `tests/verify_center_tray_lifecycle.py` (`legacy-verify-center-tray-lifecycle`)
- `tests/qa_full_e2e_gate.py` 与 `tests/qa_windows_uia_e2e.py`
"""

from __future__ import annotations

if __name__ == "__main__":
    raise SystemExit(
        "tests/verify_511_hotfix.py 已退役（Category B）：请使用 full-e2e-gate 中的 "
        "legacy-verify-unified-center / legacy-verify-center-tray-lifecycle / qa_windows_uia_e2e.py。"
    )
