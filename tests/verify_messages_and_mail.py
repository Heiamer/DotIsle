"""Exercise mailOtp privacy/gating, notification pause/preview, and WeChat warning consent."""

from __future__ import annotations

import argparse
import json
import uuid
from pathlib import Path

from verify_pomodoro import Runtime
from verify_unified_center import stop, wait


def run(runtime: Path, scratch: Path) -> dict:
    fixture = scratch.resolve() / ("fixture-" + uuid.uuid4().hex)
    fixture.mkdir(parents=True, exist_ok=True)
    app = Runtime(runtime, fixture / "data")
    report: dict = {"success": False, "synthetic": True, "checks": []}

    try:
        app.data.mkdir(parents=True, exist_ok=True)
        app.write_settings()
        path = app.data / "settings.json"
        settings = json.loads(path.read_text(encoding="utf-8"))
        settings.update(
            NotificationsEnabled=True,
            PauseNotifications=False,
            VerificationCodeEnabled=True,
            MailExtensionEnabled=True,
            WeChatMessageHintsEnabled=False,
            StartupSignatureEnabled=False,
            StartupGreetingEnabled=False,
            Animation=False,
            AllowedSources=["LyricIsland.VerifyMail"],
        )
        path.write_text(json.dumps(settings), encoding="utf-8")
        app.launch()

        state = lambda: app.request("state")

        # 1. mailOtp shows a live notification card without persisting the OTP code to disk or settings state.
        otp_code = "452316"
        reply = app.request("mailOtp", {"code": otp_code, "from": "邮箱登录安全验证"})
        assert reply.get("success"), reply
        wait(lambda: state().get("notificationVisible") and state().get("islandVisible"), "mailOtp visible", 8)
        snap = state()
        assert otp_code not in json.dumps(snap, ensure_ascii=False), "OTP code leaked into state JSON"
        for file_path in app.data.rglob("*"):
            if file_path.is_file() and file_path.suffix.lower() in {".txt", ".json", ".log"}:
                assert otp_code.encode("utf-8") not in file_path.read_bytes(), f"OTP code persisted in {file_path.name}"
        report["checks"].append("mailOtp displays live card without leaking or persisting OTP code")

        # 2. Dismiss active notice, verify PauseNotifications suppresses notificationPreview and resume restores it.
        assert app.request("dismissNotice")["success"]
        wait(lambda: not state().get("notificationVisible"), "notice dismissed", 8)

        assert app.request("update", {"key": "PauseNotifications", "value": True})["success"]
        assert not app.request("notificationPreview")["success"], "paused notifications must reject preview"
        assert not state().get("notificationVisible"), "paused notifications must not show preview"

        assert app.request("update", {"key": "PauseNotifications", "value": False})["success"]
        assert app.request("notificationPreview")["success"]
        wait(lambda: state().get("notificationVisible"), "resumed notificationPreview visible", 8)
        assert app.request("dismissNotice")["success"]
        wait(lambda: not state().get("notificationVisible"), "resumed preview dismissed", 8)
        report["checks"].append("PauseNotifications suppresses notificationPreview and resume restores it")

        # 3. mailOtp respects MailExtensionEnabled=False gating.
        assert app.request("update", {"key": "MailExtensionEnabled", "value": False})["success"]
        assert app.request("mailOtp", {"code": "987654", "from": "Disabled Mail"})["success"]
        assert not state().get("notificationVisible"), "mailOtp must not show when MailExtensionEnabled is False"
        report["checks"].append("mailOtp gated off when MailExtensionEnabled=False")

        # 4. WeChat warning open/cancel/confirm flow & persistence across clean restart.
        token = uuid.uuid4().hex
        assert app.request("wechatWarningOpen", token)["success"]
        assert app.request("wechatWarningCancel", token)["success"]
        assert state()["settings"]["WeChatMessageHintsEnabled"] is False

        assert app.request("wechatWarningOpen", token)["success"]
        assert app.request("wechatWarningConfirm", token)["success"]
        after_confirm = state()["settings"]
        assert after_confirm["WeChatMessageHintsEnabled"] is True
        assert after_confirm["WeChatTaskbarWarningAccepted"] is True
        report["checks"].append("wechatWarningOpen/Cancel/Confirm updates WeChatMessageHintsEnabled")

        app.request_exit()
        app.stop()
        restarted = app.launch()["settings"]
        assert restarted["WeChatMessageHintsEnabled"] is True
        assert restarted["WeChatTaskbarWarningAccepted"] is True
        app.request_exit()
        report["checks"].append("WeChat consent state persisted across clean restart")
        report["success"] = True
        return report
    except Exception as exc:
        report["error"] = str(exc)
        raise
    finally:
        stop(app)


if __name__ == "__main__":
    parser = argparse.ArgumentParser()
    parser.add_argument("--runtime", type=Path, required=True)
    parser.add_argument("--report", type=Path)
    parser.add_argument("--output", type=Path)
    args = parser.parse_args()
    if args.report is None and args.output is None:
        parser.error("either --report or --output is required")
    scratch_root = (args.output or args.report.parent).resolve()
    scratch_root.mkdir(parents=True, exist_ok=True)
    result = run(args.runtime.resolve(), scratch_root)
    target = args.report.resolve() if args.report is not None else (args.output.resolve() / "report.json")
    target.parent.mkdir(parents=True, exist_ok=True)
    target.write_text(json.dumps(result, ensure_ascii=False, indent=2) + "\n", encoding="utf-8")
    print(json.dumps(result, ensure_ascii=False))
