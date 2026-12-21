"""[Category B · 已退役历史脚本] 原 Rust SQLite 通知头像像素比对脚本已彻底失效并退役。

失效原因：
- 强依赖已移除的 `LYRICISLAND_NOTIFICATION_DB` SQLite 注入钩子、已移除的 `debugSnapshot`
  IPC 命令以及 Pillow 像素颜色统计。

现行自动化门禁替代覆盖（每 PR `full-e2e-gate`）：
- `tests/verify_data_sources.py` (`legacy-verify-data-sources`)
- `tests/verify_messages_and_mail.py` (`legacy-verify-messages-and-mail`)
"""

from __future__ import annotations

if __name__ == "__main__":
    raise SystemExit(
        "tests/verify_notification_avatars.py 已退役（Category B）：请使用 full-e2e-gate 中的 "
        "legacy-verify-data-sources 与 legacy-verify-messages-and-mail。"
    )
