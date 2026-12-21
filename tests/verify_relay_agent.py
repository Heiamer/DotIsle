"""[Category B · 已退役历史脚本] 原外部进程扫描式 Relay Agent 触发脚本已彻底失效并退役。

失效原因：
- 强依赖外部预编译 `--fixture` 占位可执行文件伪装 `Claude.exe`/`Cursor.exe`，且依赖旧版
  Rust 状态字段 `aiQuota.activeRelayTiles` 与进程扫描触发文案（`等待 Cursor 启动`），
  当前 `Cpp/island-core/src/ai_quota.cpp` 已重构架构。

现行自动化门禁替代覆盖（每 PR `full-e2e-gate`）：
- `tests/verify_relay_balance.py` (`legacy-verify-relay-balance`)
- `tests/verify_antigravity_quota.py` (`legacy-verify-antigravity-quota`)
"""

from __future__ import annotations

if __name__ == "__main__":
    raise SystemExit(
        "tests/verify_relay_agent.py 已退役（Category B）：请使用 full-e2e-gate 中的 "
        "legacy-verify-relay-balance 与 legacy-verify-antigravity-quota。"
    )
