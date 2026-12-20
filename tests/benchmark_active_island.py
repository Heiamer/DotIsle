"""[Category B · 已退役历史脚本] 原 Rust LightField 活跃灵动岛 A/B 基准脚本已彻底失效并退役。

失效原因：
- 强依赖已移除的 `DOTISLE_TRACE_GPU`、`LYRICISLAND_FONT_PROBE`、`debugSnapshot` 钩子，
  以及针对已移除 Rust `LightField` 渲染管线的手工 `--baseline`/`--candidate` 对比流程。

现行自动化门禁替代覆盖（每 PR `full-e2e-gate`）：
- `tests/benchmark_idle_reminders.py` (`legacy-benchmark-idle-reminders`)
- `tests/verify_memory_budget.py` (`legacy-verify-memory-budget`)
- `tests/qa_full_e2e_gate.py`（30s Soak CPU/内存资源门禁）
"""

from __future__ import annotations

if __name__ == "__main__":
    raise SystemExit(
        "tests/benchmark_active_island.py 已退役（Category B）：请使用 full-e2e-gate 中的 "
        "legacy-benchmark-idle-reminders / legacy-verify-memory-budget / soak-resource-gate。"
    )
