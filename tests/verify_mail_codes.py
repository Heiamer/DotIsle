"""[Category B · 已退役历史脚本] 原 Rust 通知库注入式邮件验证码脚本已彻底失效并退役。

失效原因：
- 强依赖已移除的 Rust 时代环境变量 `LYRICISLAND_NOTIFICATION_DB`（SQLite 注入钩子）以及
  已移除的状态字段 `verificationAlertVisible`、`verificationCodeLength`、`backgroundOpacity`。

现行自动化门禁替代覆盖（每 PR `full-e2e-gate`）：
- `tests/verify_messages_and_mail.py` (`legacy-verify-messages-and-mail`)
- `Cpp/island-core/tests/` C++ 通知与验证码解析单元测试
"""

from __future__ import annotations

if __name__ == "__main__":
    raise SystemExit(
        "tests/verify_mail_codes.py 已退役（Category B）：请使用 full-e2e-gate 中的 "
        "legacy-verify-messages-and-mail（tests/verify_messages_and_mail.py）。"
    )
