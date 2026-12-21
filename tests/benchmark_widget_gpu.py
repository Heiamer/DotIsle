"""[Category B · 已退役历史脚本] 原 Rust 桌面微件 GPU 适配器隔离基准脚本已彻底失效并退役。

失效原因：
- 强依赖已移除的 `DOTISLE_TRACE_GPU` 与 `DOTISLE_TEST_WIDGET_GPU` 适配器切换钩子以及
  已移除的状态字段 `desktopWidgetError`，且需手工指定物理 GPU 对比档位。

现行自动化门禁替代覆盖（每 PR `full-e2e-gate`）：
- `tests/benchmark_center.py` (`legacy-benchmark-center`)
- `tests/verify_unified_center.py` (`legacy-verify-unified-center`)
- `tests/verify_memory_budget.py` (`legacy-verify-memory-budget`)
"""

from __future__ import annotations

if __name__ == "__main__":
    raise SystemExit(
        "tests/benchmark_widget_gpu.py 已退役（Category B）：请使用 full-e2e-gate 中的 "
        "legacy-benchmark-center / legacy-verify-unified-center / legacy-verify-memory-budget。"
    )
