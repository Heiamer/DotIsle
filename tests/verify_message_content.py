"""[Category B · 已退役历史脚本] 原旧通知库消息体拦截与任务栏闪烁脚本已彻底失效并退役。

失效原因：
- 强依赖已移除的 `LYRICISLAND_NOTIFICATION_DB` / `LYRICISLAND_DESKTOP_TOAST_FIXTURE` 钩子、
  已移除的状态字段 `testMessageAlert` / `notificationContent` 以及外部 C# `fixtures/taskbar_flash.cs`。

现行自动化门禁替代覆盖（每 PR `full-e2e-gate` 与 `cpp-build-test`）：
- `tests/verify_messages_and_mail.py` (`legacy-verify-messages-and-mail`)
- `Cpp/island-core` CTest `im_aggregator_test`
"""

from __future__ import annotations

if __name__ == "__main__":
    raise SystemExit(
        "tests/verify_message_content.py 已退役（Category B）：请使用 full-e2e-gate 中的 "
        "legacy-verify-messages-and-mail 与 C++ im_aggregator_test。"
    )
